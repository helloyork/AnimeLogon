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

using namespace animelogon;

namespace app::builtthemes {

bool Record::Has(const std::wstring &project, const std::wstring &theme) const {
    const auto it = themes.find(project);
    return it != themes.end() && std::find(it->second.begin(), it->second.end(), theme) != it->second.end();
}

void Record::Add(const std::wstring &project, const std::wstring &theme) {
    // Projects and themes have ids of one shape, which wallpapers have too.
    if (!IsWallpaperId(project) || !IsWallpaperId(theme)) return;
    if (!themes.count(project) && themes.size() >= kMaxProjects) themes.erase(themes.begin());
    std::vector<std::wstring> &built = themes[project];
    built.erase(std::remove(built.begin(), built.end(), theme), built.end());
    built.push_back(theme);
    if (built.size() > kMaxThemes) built.erase(built.begin());
}

void Record::Prune(const std::function<bool(const std::wstring &)> &there) {
    for (auto it = themes.begin(); it != themes.end();) {
        std::vector<std::wstring> &built = it->second;
        built.erase(std::remove_if(built.begin(), built.end(), [&](const std::wstring &id) { return !there(id); }), built.end());
        it = built.empty() ? themes.erase(it) : std::next(it);
    }
}

Record Parse(std::wstring_view text) {
    Record out;
    while (!text.empty()) {
        const size_t end = std::min(text.find(L'\n'), text.size());
        const std::wstring_view line = text.substr(0, end);
        text.remove_prefix(std::min(end + 1, text.size()));
        const size_t eq = line.find(L'=');
        if (eq == std::wstring_view::npos) continue;
        const std::wstring project(Trim(line.substr(0, eq)));
        std::wstring_view rest = Trim(line.substr(eq + 1));
        while (!rest.empty()) {
            const size_t n = std::min(rest.find(L' '), rest.size());
            out.Add(project, std::wstring(rest.substr(0, n)));
            rest = Trim(rest.substr(n));
        }
    }
    return out;
}

std::wstring Format(const Record &record) {
    std::wstring out =
        L"; The themes this person's projects were built as, by the project's id, written by the AnimeLogon Editor:\r\n"
        L"; building a project again replaces only these.\r\n";
    for (const auto &[project, built] : record.themes) {
        out += project + L" =";
        for (const std::wstring &theme : built) out += L" " + theme;
        out += L"\r\n";
    }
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

void FillOnce(const std::vector<std::wstring> &folders) {
    Record r;
    bool none = false;
    if (!Read(&r, &none) || !none) return;
    std::vector<project::Info> projects;
    for (const std::wstring &dir : folders)
        if (project::Info info; project::ReadInfo(dir, &info)) projects.push_back(std::move(info));
    for (const project::Info &p : projects) {
        if (ThemeExists(p.id) || std::count_if(projects.begin(), projects.end(), [&](const project::Info &o) { return o.id == p.id; }) != 1) continue;
        for (const std::wstring &old : p.old)
            if (ThemeExists(old)) r.Add(p.id, old);
        if (ThemeExists(p.built)) r.Add(p.id, p.built);
    }
    ALOG(L"project: %zu of %zu projects opened before were built here", r.themes.size(), projects.size());
    if (!Save(r)) ALOG(L"project: %s could not be written", Path().c_str());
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
