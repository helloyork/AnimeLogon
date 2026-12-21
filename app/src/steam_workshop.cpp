#include "steam_workshop.h"

#include <windows.h>

#include <algorithm>
#include <cwchar>

#include "animelogon/components.h"
#include "animelogon/paths.h"
#include "animelogon/secure.h"
#include "animelogon/sha256.h"
#include "animelogon/skin.h"
#include "animelogon/text.h"
#include "animelogon/wallpaper.h"

#include "staging.h"
#include "steam_client.h"

using namespace animelogon;

namespace app::steam_workshop {

namespace {

constexpr wchar_t kInstalled[] = L"installed ", kPublished[] = L"published ";
constexpr size_t kMaxRecordsBytes = 1024 * 1024;

// Seconds since 1970 (UTC) of a file time.
long long UnixTime(const FILETIME &ft) {
    const unsigned long long ticks = ((unsigned long long)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
    constexpr unsigned long long k1970 = 116444736000000000ull;  // 100 ns ticks from 1601 to 1970
    return ticks < k1970 ? 0 : (long long)((ticks - k1970) / 10000000ull);
}

// One line of the file: what is between its start and a newline, a '\r' before it dropped.
std::wstring_view LineAt(std::wstring_view text, size_t *at) {
    const size_t end = text.find(L'\n', *at);
    std::wstring_view line = text.substr(*at, end == std::wstring_view::npos ? std::wstring_view::npos : end - *at);
    *at = end == std::wstring_view::npos ? text.size() : end + 1;
    if (!line.empty() && line.back() == L'\r') line.remove_suffix(1);
    return line;
}

// A title kept on one line of the file.
std::wstring OneLine(const std::wstring &text) {
    std::wstring out;
    for (wchar_t c : text) out += (c == L'\r' || c == L'\n' || c == L'\t') ? L' ' : c;
    return std::wstring(Trim(out));
}

bool HashFile(Sha256 *hash, const std::wstring &path) {
    std::wstring why;
    HANDLE h = secure::OpenPlainFile(path, &why);
    if (h == INVALID_HANDLE_VALUE || !h) return false;
    const bool ok = hash->UpdateFromHandle(h);
    CloseHandle(h);
    return ok;
}

bool Exists(const std::wstring &path) { return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES; }

// The item a section named "<word><item id>" is about, or empty when `name` is not one.
std::wstring SectionItem(std::wstring_view name, const wchar_t *word) {
    const size_t n = wcslen(word);
    if (name.size() <= n || name.compare(0, n, word) != 0) return L"";
    const std::wstring_view id = Trim(name.substr(n));
    return steam::IsItemId(id) ? std::wstring(id) : L"";
}

// "theme = <id>" or "component = <id>".
std::wstring IdLine(Kind kind, const std::wstring &id) { return std::wstring(workshop_item::NameOf(kind)) + L" = " + id + L"\r\n"; }

}  // namespace

// --- workshop.ini --------------------------------------------------------------------------------

std::wstring RecordsPath() { return paths::UserDataDir() + L"\\workshop.ini"; }

Records ParseRecords(std::wstring_view text) {
    if (!text.empty() && text[0] == 0xFEFF) text.remove_prefix(1);
    Records out;
    std::wstring installed, published;  // the item whose section is being read, in one of them; or neither
    Record record;
    long long time = 0;
    auto finish = [&] {
        // Installed themes and imported components have ids of one shape.
        if (!installed.empty() && IsWallpaperId(record.id)) out.installed[installed] = record;
        if (!published.empty() && IsWallpaperId(record.id)) out.published[published] = {record.id, time, record.kind};
        installed.clear();
        published.clear();
        record = Record();
        time = 0;
    };
    size_t at = 0;
    while (at < text.size()) {
        const std::wstring_view line = Trim(LineAt(text, &at));
        if (line.empty() || line[0] == L';' || line[0] == L'#') continue;
        if (line.front() == L'[') {
            finish();
            if (line.back() != L']') continue;
            const std::wstring_view name = Trim(line.substr(1, line.size() - 2));
            installed = SectionItem(name, kInstalled);
            published = SectionItem(name, kPublished);
            continue;
        }
        if (installed.empty() && published.empty()) continue;
        const size_t eq = line.find(L'=');
        if (eq == std::wstring_view::npos) continue;
        const std::wstring_view key = Trim(line.substr(0, eq)), value = Trim(line.substr(eq + 1));
        long long n = 0;
        if (key == L"theme" || key == L"component") {
            record.id = std::wstring(value);
            record.kind = key == L"theme" ? Kind::Theme : Kind::Component;
        } else if (key == L"time" && ParseInt(value, &n) && n >= 0) time = n;
        else if (key == L"title") record.title = std::wstring(value);
        else if (key == L"updated" && ParseInt(value, &n) && n >= 0) record.updated = n;
        else if (key == L"file" && ParseInt(value, &n) && n >= 0) record.file = n;
    }
    finish();
    return out;
}

std::wstring FormatRecords(const Records &records) {
    std::wstring out =
        L"; The Steam Workshop items this person published and installed, written by the AnimeLogon\r\n"
        L"; settings app. time: when it was last published from this computer; updated: Steam's time of\r\n"
        L"; the item's last update when it was installed; file: when its package was last written then\r\n"
        L"; (seconds since 1970, UTC).\r\n";
    for (const auto &[item, p] : records.published) {
        if (!steam::IsItemId(item) || !IsWallpaperId(p.id)) continue;
        out += L"\r\n[" + std::wstring(kPublished) + item + L"]\r\n" + IdLine(p.kind, p.id);
        out += L"time = " + std::to_wstring(p.time) + L"\r\n";
    }
    for (const auto &[item, r] : records.installed) {
        if (!steam::IsItemId(item) || !IsWallpaperId(r.id)) continue;
        out += L"\r\n[" + std::wstring(kInstalled) + item + L"]\r\n" + IdLine(r.kind, r.id);
        out += L"updated = " + std::to_wstring(r.updated) + L"\r\n";
        out += L"file = " + std::to_wstring(r.file) + L"\r\n";
        const std::wstring title = OneLine(r.title);
        if (!title.empty()) out += L"title = " + title + L"\r\n";
    }
    return out;
}

std::wstring Records::ItemOf(Kind kind, const std::wstring &id) const {
    std::wstring item;
    long long latest = -1;
    for (const auto &[itemId, p] : published)
        if (p.kind == kind && p.id == id && p.time > latest) {
            item = itemId;
            latest = p.time;
        }
    return item;
}

bool Records::Move(Kind kind, const std::wstring &from, const std::wstring &to) {
    bool moved = false;
    auto move = [&](auto &records) {
        for (auto &[item, r] : records)
            if (r.kind == kind && r.id == from) {
                r.id = to;
                moved = true;
            }
    };
    move(installed);
    move(published);
    return moved;
}

Records LoadRecords(const std::wstring &path) {
    std::vector<uint8_t> bytes;
    if (!secure::ReadFileBytes(path, &bytes, kMaxRecordsBytes)) return {};
    return ParseRecords(FromUtf8(std::string_view((const char *)bytes.data(), bytes.size())));
}

bool SaveRecords(const std::wstring &path, const Records &records) {
    const size_t slash = path.find_last_of(L'\\');
    if (slash != std::wstring::npos) paths::CreateDirectories(path.substr(0, slash));
    const std::string text = ToUtf8(FormatRecords(records));
    // Written beside it, then put in its place, so that a failure leaves the old file whole.
    const std::wstring temp = path + L".new";
    HANDLE h = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD wrote = 0;
    const bool written = WriteFile(h, text.data(), (DWORD)text.size(), &wrote, nullptr) && wrote == text.size();
    if (!CloseHandle(h) || !written || !MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        DeleteFileW(temp.c_str());
        return false;
    }
    return true;
}

// --- an item's folder ----------------------------------------------------------------------------

Folder Inspect(const std::wstring &dir) {
    Folder f;
    if (dir.empty()) return f;
    const DWORD attributes = GetFileAttributesW(dir.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES || !(attributes & FILE_ATTRIBUTE_DIRECTORY)) return f;
    f.contents = Contents::Undescribed;
    std::vector<uint8_t> bytes;
    if (!secure::ReadFileBytes(dir + L"\\" + workshop_item::kFileName, &bytes, workshop_item::kMaxBytes)) return f;
    const workshop_item::Reading reading = workshop_item::Read(std::string_view((const char *)bytes.data(), bytes.size()), &f.item);
    if (reading == workshop_item::Reading::Newer) f.contents = Contents::Newer;
    if (reading != workshop_item::Reading::Ok) return f;
    const std::wstring package = dir + L"\\" + workshop_item::PackageName(f.item.kind);
    constexpr DWORD kNotAFile = FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DEVICE;
    WIN32_FILE_ATTRIBUTE_DATA data{};
    // Steam takes none larger: one that is was not put there by Steam.
    const std::wstring preview = dir + L"\\" + f.item.preview;
    if (!f.item.preview.empty() && GetFileAttributesExW(preview.c_str(), GetFileExInfoStandard, &data) && !(data.dwFileAttributes & kNotAFile) &&
        !data.nFileSizeHigh && data.nFileSizeLow <= 1024 * 1024)
        f.preview = preview;
    f.contents = Contents::None;
    if (!GetFileAttributesExW(package.c_str(), GetFileExInfoStandard, &data)) return f;
    f.contents = Contents::NotPlain;
    if (data.dwFileAttributes & kNotAFile) return f;
    f.contents = Contents::Ok;
    f.package = package;
    f.time = UnixTime(data.ftLastWriteTime);
    f.size = ((unsigned long long)data.nFileSizeHigh << 32) | data.nFileSizeLow;
    return f;
}

const char *ProblemKey(Contents contents, Kind kind) {
    switch (contents) {
    case Contents::Missing: return "steam.problem.missing";
    case Contents::Undescribed: return "steam.problem.undescribed";
    case Contents::Newer: return "steam.problem.newer";
    case Contents::None: return kind == Kind::Component ? "steam.problem.none_component" : "steam.problem.none";
    case Contents::NotPlain: return kind == Kind::Component ? "steam.problem.not_plain_component" : "steam.problem.not_plain";
    default: return "";
    }
}

// --- the items -----------------------------------------------------------------------------------

std::vector<Item> FromSubscribed(const json::Value &answer) {
    std::vector<Item> out;
    for (const json::Value &v : answer[L"items"].Items()) {
        Item item;
        item.id = v[L"id"].Str();
        if (!steam::IsItemId(item.id)) continue;
        const json::Value &state = v[L"state"];
        item.subscribed = state[L"subscribed"].Bool(true);
        item.installed = state[L"installed"].Bool();
        item.needsUpdate = state[L"needsUpdate"].Bool();
        item.downloading = state[L"downloading"].Bool() || state[L"downloadPending"].Bool();
        item.folder = v[L"folder"].Str();
        item.sizeOnDisk = (unsigned long long)std::max(0.0, v[L"sizeOnDisk"].Num());
        item.title = v[L"title"].Str();
        item.preview = v[L"preview"].Str();
        item.timeUpdated = (long long)std::max(0.0, v[L"timeUpdated"].Num());
        for (const json::Value &t : v[L"tags"].Items())
            if (t.IsString()) item.tags.push_back(t.Str());
        for (const json::Value &d : v[L"descriptors"].Items())
            if (d.IsString()) item.descriptors.push_back(d.Str());
        if (IsRating(v[L"rating"].Str())) item.rating = v[L"rating"].Str();
        out.push_back(std::move(item));
    }
    return out;
}

std::vector<Item> FromFolders(const std::vector<std::wstring> &contentDirs) {
    std::vector<Item> out;
    std::set<std::wstring> seen;
    for (const std::wstring &dir : contentDirs) {
        WIN32_FIND_DATAW fd;
        HANDLE find = FindFirstFileW((dir + L"\\*").c_str(), &fd);
        if (find == INVALID_HANDLE_VALUE) continue;
        do {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) continue;
            const std::wstring id = fd.cFileName;
            if (!steam::IsItemId(id) || !seen.insert(id).second) continue;
            Item item;
            item.id = id;
            item.folder = dir + L"\\" + id;
            item.subscribed = true;
            item.installed = true;
            out.push_back(std::move(item));
        } while (FindNextFileW(find, &fd));
        FindClose(find);
    }
    std::sort(out.begin(), out.end(), [](const Item &a, const Item &b) {
        return a.id.size() != b.id.size() ? a.id.size() < b.id.size() : a.id < b.id;
    });
    return out;
}

Kind KindOf(const Item &item, const Folder &folder) {
    if (!folder.item.title.empty()) return folder.item.kind;
    Kind kind = Kind::Theme;
    return workshop_item::KindOf(item.tags, &kind) ? kind : Kind::Theme;
}

const wchar_t *NameOf(State state) {
    switch (state) {
    case State::Downloading: return L"downloading";
    case State::NotDownloaded: return L"notDownloaded";
    case State::Unreadable: return L"unreadable";
    case State::NotInstalled: return L"notInstalled";
    case State::Installed: return L"installed";
    case State::Update: return L"update";
    case State::Unsubscribed: return L"unsubscribed";
    }
    return L"";
}

State StateOf(const Item &item, const Folder &folder, const Record *record, bool stillThere) {
    const bool installed = record && stillThere;
    if (installed && !item.subscribed) return State::Unsubscribed;
    // Steam is to download it: as a new item, or a newer version of the files on this computer.
    if (item.downloading || (item.needsUpdate && item.installed)) return State::Downloading;
    if (!installed) {
        if (!item.installed || folder.contents == Contents::Missing) return State::NotDownloaded;
        return folder.contents == Contents::Ok ? State::NotInstalled : State::Unreadable;
    }
    // Newer than what was installed: by Steam's word when both times are known, otherwise by the
    // package on this computer having been written since.
    bool newer = false;
    if (item.timeUpdated > 0 && record->updated > 0) newer = item.timeUpdated > record->updated;
    else if (folder.contents == Contents::Ok && record->file > 0) newer = folder.time != record->file;
    if (!newer || !item.installed || folder.contents == Contents::Missing) return State::Installed;
    return folder.contents == Contents::Ok ? State::Update : State::Unreadable;
}

// --- replacing a theme with its update -------------------------------------------------------------

std::wstring StagedWallpaperHash(const std::wstring &dir) {
    Sha256 hash;
    if (Exists(dir + L"\\scene.xml")) return L"";
    if (Exists(dir + L"\\image.dds")) {
        if (!HashFile(&hash, dir + L"\\image.dds")) return L"";
    } else if (Exists(dir + L"\\image.bmp")) {
        if (!HashFile(&hash, dir + L"\\image.bmp")) return L"";
    } else if (Exists(dir + L"\\video.mp4")) {
        if (!HashFile(&hash, dir + L"\\video.mp4")) return L"";
        if (Exists(dir + L"\\audio.wav") && !HashFile(&hash, dir + L"\\audio.wav")) return L"";
    } else {
        return L"";
    }
    return hash.Finish();
}

std::string NormalizedComponent(const std::wstring &file) {
    std::vector<uint8_t> bytes;
    if (!secure::ReadFileBytes(file, &bytes, 256 * 1024)) return "";
    skin::Skin parsed;
    std::wstring why;
    if (!skin::Parse(std::string_view((const char *)bytes.data(), bytes.size()), &parsed, &why)) return "";
    return skin::Normalize(parsed);
}

std::string InstalledComponentKey(const std::wstring &id) {
    if (GetFileAttributesW(ComponentAlcPath(id).c_str()) != INVALID_FILE_ATTRIBUTES) return Format2KeyOf(ComponentDir(id));
    return NormalizedComponent(ComponentFilePath(id));
}

Reuse StagedReuse(const std::vector<std::wstring> &dirs) {
    Reuse r;
    for (const std::wstring &dir : dirs) {
        if (Exists(dir + L"\\wallpaper")) {
            const std::wstring hash = StagedWallpaperHash(dir + L"\\wallpaper");
            if (hash.empty()) r.wallpapersKnown = false;
            else r.wallpapers.insert(hash);
        }
        WIN32_FIND_DATAW fd;
        // Format 2 components, each staged as a folder components\<name>\.
        HANDLE folders = FindFirstFileW((dir + L"\\components\\*").c_str(), &fd);
        if (folders != INVALID_HANDLE_VALUE) {
            do {
                const std::wstring name = fd.cFileName;
                if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || name == L"." || name == L"..") continue;
                const std::string key = Format2KeyOf(dir + L"\\components\\" + name);
                if (key.empty()) r.componentsKnown = false;
                else r.components.insert(key);
            } while (FindNextFileW(folders, &fd));
            FindClose(folders);
        }
        HANDLE find = FindFirstFileW((dir + L"\\components\\*.xml").c_str(), &fd);
        if (find == INVALID_HANDLE_VALUE) continue;
        do {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            const std::string text = NormalizedComponent(dir + L"\\components\\" + fd.cFileName);
            if (text.empty()) r.componentsKnown = false;
            else r.components.insert(text);
        } while (FindNextFileW(find, &fd));
        FindClose(find);
    }
    return r;
}

// --- publishing ------------------------------------------------------------------------------------

bool IsRating(std::wstring_view name) {
    return std::any_of(std::begin(steamhelper::kRatingNames), std::end(steamhelper::kRatingNames), [&](const wchar_t *r) { return name == r; });
}

Rated RatingFor(Sexual sexual, Violence violence) {
    Rated r;
    if (sexual == Sexual::Nudity) r.descriptors.push_back(L"nuditySexual");
    if (sexual == Sexual::Explicit) r.descriptors.push_back(L"adultOnlySexual");
    if (violence == Violence::Severe) r.descriptors.push_back(L"violenceGore");
    const bool mild = sexual == Sexual::Suggestive || violence == Violence::Mild;
    r.rating = steamhelper::kRatingNames[!r.descriptors.empty() ? steamhelper::kMature : mild ? steamhelper::kQuestionable : steamhelper::kEveryone];
    return r;
}

bool IsGenre(std::wstring_view name) {
    return std::any_of(std::begin(kGenres), std::end(kGenres), [&](const wchar_t *g) { return name == g; });
}

std::vector<std::wstring> TagsFor(const ThemeFacts &facts) {
    std::vector<std::wstring> tags{workshop_item::TagOf(Kind::Theme)};
    if (facts.wallpaper == Wallpaper::Video) tags.push_back(L"Video");
    if (facts.wallpaper == Wallpaper::Picture) tags.push_back(L"Picture");
    if (facts.wallpaper == Wallpaper::Web) tags.push_back(L"Web");
    if (facts.wallpaper == Wallpaper::Scene) tags.push_back(L"Scene");
    if (IsGenre(facts.genre)) tags.push_back(facts.genre);
    // A scene is drawn at the display's own resolution, so only its stage's shape counts: it is laid
    // on the display by the theme's fit, as a picture is.
    const bool sized = facts.wallpaper == Wallpaper::Video || facts.wallpaper == Wallpaper::Picture || facts.wallpaper == Wallpaper::Scene;
    if (sized && facts.width > 0 && facts.height > 0) {
        // By the shorter side, so that a wallpaper for an upright display counts as it would lying.
        const int shorter = facts.wallpaper == Wallpaper::Scene ? 0 : std::min(facts.width, facts.height);
        if (shorter >= 2160) tags.push_back(L"4K");
        else if (shorter >= 1440) tags.push_back(L"1440p");
        else if (shorter >= 1080) tags.push_back(L"1080p");
        // At least 2.2 times as wide as high, in whole numbers: width * 5 >= height * 11.
        if ((long long)facts.width * 5 >= (long long)facts.height * 11) tags.push_back(L"Ultrawide");
        if (facts.height > facts.width) tags.push_back(L"Portrait");
    }
    // A page lays itself out for whatever display it is on.
    if (facts.wallpaper == Wallpaper::Web) tags.push_back(L"Dynamic resolution");
    if (facts.sound) tags.push_back(L"Sound");
    if (facts.greeting) tags.push_back(L"Greeting");
    if (facts.components) tags.push_back(L"Components");
    if (facts.customComponents) tags.push_back(L"Custom components");
    if (facts.customizable) tags.push_back(L"Customizable");
    if (IsRating(facts.rating)) tags.push_back(facts.rating);
    return tags;
}

std::vector<std::wstring> ComponentTagsFor(const std::wstring &category, const std::wstring &rating) {
    // components.h kComponentCategories, as the Workshop words them.
    static constexpr struct { const wchar_t *category, *tag; } kCategories[] = {
        {L"time", L"Time and date"},       {L"weather", L"Weather"},      {L"media", L"Media and music"},
        {L"tasks", L"Schedule and tasks"}, {L"system", L"System status"}, {L"text", L"Text and greetings"},
        {L"picture", L"Pictures and decoration"}, {L"control", L"Controls"}};
    static_assert(std::size(kCategories) == std::size(kComponentCategories), "a component category without a Workshop tag");
    std::wstring tag = L"Uncategorized";
    for (const auto &c : kCategories)
        if (category == c.category) tag = c.tag;
    std::vector<std::wstring> tags{workshop_item::TagOf(Kind::Component), tag};
    if (IsRating(rating)) tags.push_back(rating);
    return tags;
}

bool CarriesOwnComponents(const std::vector<package::Item> &items) {
    return std::any_of(items.begin(), items.end(), [](const package::Item &i) { return i.name.rfind("components/", 0) == 0; });
}

// Whether `id` was installed from someone's item. One's own, installed back from the Workshop, is still
// one's own.
static bool FromSomeone(Kind kind, const std::wstring &id, const Records &records) {
    return std::any_of(records.installed.begin(), records.installed.end(),
                       [&](const auto &r) { return r.second.kind == kind && r.second.id == id && !records.published.count(r.first); });
}

Refusal RefusalFor(const ThemeSource &theme, const Records &records, bool takesScenes) {
    if (theme.builtIn) return Refusal::BuiltIn;
    if (theme.plugin) return Refusal::Plugin;
    if (theme.scene && !takesScenes) return Refusal::Scene;
    if (FromSomeone(Kind::Theme, theme.id, records)) return Refusal::Subscribed;
    if (!theme.workshop.empty()) return Refusal::Credited;
    return Refusal::None;
}

Refusal RefusalFor(const ComponentSource &component, const Records &records) {
    if (component.builtIn) return Refusal::BuiltIn;
    if (component.plugin) return Refusal::Plugin;
    if (FromSomeone(Kind::Component, component.id, records)) return Refusal::Subscribed;
    if (component.brought) return Refusal::Brought;
    if (!component.format2) return Refusal::OldFormat;
    return Refusal::None;
}

}  // namespace app::steam_workshop
