#include "builtthemes.h"

#include <windows.h>

#include <algorithm>

#include "animelogon/log.h"
#include "animelogon/paths.h"
#include "animelogon/secure.h"
#include "animelogon/text.h"
#include "animelogon/theme.h"
#include "animelogon/wallpaper.h"

#include "projectfolder.h"
#include "steam_client.h"
#include "steam_workshop.h"

using namespace animelogon;

namespace app::builtthemes {

std::wstring RealFolder(const std::wstring &dir) {
    const HANDLE h = CreateFileW(dir.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                                 FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (h == INVALID_HANDLE_VALUE) return {};
    std::wstring real(32768, L'\0');
    DWORD n = 0;
    // A folder on a server is on no volume with an id, and some file systems cannot tell a name but as it was opened.
    for (const DWORD how : {FILE_NAME_NORMALIZED | VOLUME_NAME_GUID, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS, FILE_NAME_OPENED | VOLUME_NAME_GUID,
                            FILE_NAME_OPENED | VOLUME_NAME_DOS}) {
        n = GetFinalPathNameByHandleW(h, real.data(), (DWORD)real.size(), how);
        if (n && n < real.size()) break;
    }
    CloseHandle(h);
    real.resize(n < real.size() ? n : 0);
    return real;
}

bool SameFolder(const std::wstring &a, const std::wstring &b) {
    return !a.empty() && CompareStringOrdinal(a.c_str(), (int)a.size(), b.c_str(), (int)b.size(), TRUE) == CSTR_EQUAL;
}

bool Record::Has(const std::wstring &project, const std::wstring &theme) const {
    const auto it = themes.find(project);
    return it != themes.end() && std::find(it->second.begin(), it->second.end(), theme) != it->second.end();
}

bool Record::BuiltIn(const std::wstring &project, const std::wstring &theme, const std::wstring &folder) const {
    const auto it = folders.find({project, theme});
    return Has(project, theme) && it != folders.end() && SameFolder(it->second, folder);
}

bool Record::PublishedIn(const std::wstring &project, const std::wstring &item, const std::wstring &folder) const {
    const auto it = items.find(item);
    return it != items.end() && it->second.project == project && SameFolder(it->second.folder, folder);
}

void Record::Moved(const std::wstring &project, const std::wstring &theme, const std::vector<std::wstring> &published, const std::wstring &folder) {
    const auto was = folders.find({project, theme});
    if (was == folders.end() || folder.empty()) return;
    for (const std::wstring &item : published)
        if (const auto i = items.find(item); i != items.end() && i->second.project == project && SameFolder(i->second.folder, was->second)) i->second.folder = folder;
    const auto home = homes.emplace(project, folder).first;
    if (SameFolder(home->second, was->second)) home->second = folder;
}

void Record::Publish(const std::wstring &project, const std::wstring &item, const std::wstring &folder) {
    if (!IsWallpaperId(project) || !steam::IsItemId(item) || folder.empty()) return;
    if (!items.count(item) && items.size() >= kMaxItems) items.erase(items.begin());
    items[item] = {project, folder};
    homes.emplace(project, folder);
}

void Record::Add(const std::wstring &project, const std::wstring &theme, const std::wstring &folder) {
    // Projects and themes have ids of one shape, which wallpapers have too.
    if (!IsWallpaperId(project) || !IsWallpaperId(theme)) return;
    const auto forget = [this](const std::wstring &p, const std::wstring &t) { folders.erase({p, t}); };
    if (!themes.count(project) && themes.size() >= kMaxProjects) {
        for (const std::wstring &t : themes.begin()->second) forget(themes.begin()->first, t);
        themes.erase(themes.begin());
    }
    std::vector<std::wstring> &built = themes[project];
    built.erase(std::remove(built.begin(), built.end(), theme), built.end());
    built.push_back(theme);
    if (built.size() > kMaxThemes) {
        forget(project, built.front());
        built.erase(built.begin());
    }
    if (folder.empty()) forget(project, theme);
    else {
        folders[{project, theme}] = folder;
        homes.emplace(project, folder);
    }
}

void Record::Prune(const std::function<bool(const std::wstring &)> &there) {
    for (auto it = themes.begin(); it != themes.end();) {
        std::vector<std::wstring> &built = it->second;
        built.erase(std::remove_if(built.begin(), built.end(), [&](const std::wstring &id) { return !there(id); }), built.end());
        it = built.empty() ? themes.erase(it) : std::next(it);
    }
    for (auto it = folders.begin(); it != folders.end();) it = Has(it->first.first, it->first.second) ? std::next(it) : folders.erase(it);
    for (auto it = homes.begin(); it != homes.end();)
        it = themes.count(it->first) || std::any_of(items.begin(), items.end(), [&](const auto &i) { return i.second.project == it->first; }) ? std::next(it)
                                                                                                                                        : homes.erase(it);
}

Record Parse(std::wstring_view text) {
    Record out;
    std::map<std::wstring, std::wstring> homes;
    while (!text.empty()) {
        const size_t end = std::min(text.find(L'\n'), text.size());
        const std::wstring_view line = text.substr(0, end);
        text.remove_prefix(std::min(end + 1, text.size()));
        const size_t eq = line.find(L'=');
        if (eq == std::wstring_view::npos) continue;
        const std::wstring project(Trim(line.substr(0, eq)));
        std::wstring_view rest = Trim(line.substr(eq + 1));
        if (const size_t space = project.rfind(L' '); space != std::wstring::npos) {
            // After the lines of the themes, so what these are about is known already.
            const std::wstring first = project.substr(0, space), last = project.substr(space + 1);
            if (first == L"home") {
                if (IsWallpaperId(last) && !rest.empty()) homes[last] = rest;
            } else if (first.rfind(L"item ", 0) == 0) out.Publish(last, first.substr(5), std::wstring(rest));
            else if (out.Has(first, last) && !rest.empty()) {
                out.folders[{first, last}] = rest;
                out.homes.emplace(first, rest);
            }
            continue;
        }
        while (!rest.empty()) {
            const size_t n = std::min(rest.find(L' '), rest.size());
            out.Add(project, std::wstring(rest.substr(0, n)));
            rest = Trim(rest.substr(n));
        }
    }
    // One whose own line did not fit is where the first of its lines says.
    for (auto &[project, folder] : homes) out.homes[project] = std::move(folder);
    return out;
}

std::wstring Format(const Record &record) {
    std::wstring out =
        L"; The themes this person's projects were built as, by the project's id, written by the AnimeLogon Editor:\r\n"
        L"; building a project again replaces only these. Then the folders they were built in, and those the Steam Workshop\r\n"
        L"; items published from projects were published in.\r\n";
    for (const auto &[project, built] : record.themes) {
        out += project + L" =";
        for (const std::wstring &theme : built) out += L" " + theme;
        out += L"\r\n";
    }
    size_t size = ToUtf8(out).size();
    const auto add = [&](const std::wstring &line) {
        const size_t more = ToUtf8(line).size();
        if (size + more > kMaxBytes) return;
        size += more;
        out += line;
    };
    for (const auto &[project, folder] : record.homes) add(L"home " + project + L" = " + folder + L"\r\n");
    for (const auto &[of, folder] : record.folders) add(of.first + L" " + of.second + L" = " + folder + L"\r\n");
    for (const auto &[item, i] : record.items) add(L"item " + item + L" " + i.project + L" = " + i.folder + L"\r\n");
    return out;
}

std::wstring Path() { return paths::UserDataDir() + L"\\built.ini"; }

namespace {
// False when the file is there and cannot be read. One that is not there is an empty record, and `none`.
bool Read(Record *out, bool *none = nullptr) {
    *out = {};
    if (none) *none = false;
    std::vector<uint8_t> bytes;
    if (secure::ReadFileBytes(Path(), &bytes, kMaxBytes)) {
        *out = Parse(FromUtf8(std::string_view((const char *)bytes.data(), bytes.size())));
        return true;
    }
    if (GetFileAttributesW(Path().c_str()) == INVALID_FILE_ATTRIBUTES) {
        const DWORD e = GetLastError();
        if (e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND) {
            if (none) *none = true;
            return true;
        }
    }
    ALOG(L"project: %s could not be read", Path().c_str());
    return false;
}

bool Save(const Record &record) {
    const std::string text = ToUtf8(Format(record));
    // Written beside it, then put in its place, so that a failure leaves the old file whole.
    const std::wstring path = Path(), temp = path + L".new";
    if (!paths::CreateDirectories(paths::UserDataDir())) return false;
    const HANDLE h = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD wrote = 0;
    const bool written = WriteFile(h, text.data(), (DWORD)text.size(), &wrote, nullptr) && wrote == text.size();
    if (CloseHandle(h) && written && MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) return true;
    DeleteFileW(temp.c_str());
    return false;
}
}  // namespace

bool FillOnce(const std::vector<std::wstring> &folders) {
    Record r;
    bool none = false;
    if (!Read(&r, &none) || !none) return true;
    std::vector<std::pair<project::Info, std::wstring>> projects;
    for (const std::wstring &dir : folders)
        if (project::Info info; project::ReadInfo(dir, &info)) {
            // Listed twice, written in two ways, it is one.
            const std::wstring real = RealFolder(dir);
            if (std::none_of(projects.begin(), projects.end(), [&](const auto &p) { return SameFolder(p.second, real); })) projects.emplace_back(std::move(info), real);
        }
    const steam_workshop::Records records = steam_workshop::LoadRecords(steam_workshop::RecordsPath());
    for (const auto &[p, folder] : projects) {
        if (ThemeExists(p.id) || std::count_if(projects.begin(), projects.end(), [&p = p](const auto &o) { return o.first.id == p.id; }) != 1) continue;
        for (const std::wstring &old : p.old)
            if (ThemeExists(old)) r.Add(p.id, old, folder);
        if (ThemeExists(p.built)) r.Add(p.id, p.built, folder);
        for (const auto &[item, published] : records.published)
            if (published.kind == steam_workshop::Kind::Theme &&
                (published.id == p.id || (p.OwnItem() && p.item == item && r.Has(p.id, published.id))))
                r.Publish(p.id, item, folder);
    }
    ALOG(L"project: %zu of %zu projects opened before were built here", r.themes.size(), projects.size());
    if (Save(r)) return true;
    ALOG(L"project: %s could not be written", Path().c_str());
    return false;
}

Record Load() {
    Record r;
    Read(&r);
    return r;
}

bool Change(const std::function<void(Record *)> &change) {
    Record r;
    if (!Read(&r)) return false;
    const Record was = r;
    change(&r);
    if (r == was || Save(r)) return true;
    ALOG(L"project: %s could not be written", Path().c_str());
    return false;
}

}  // namespace app::builtthemes
