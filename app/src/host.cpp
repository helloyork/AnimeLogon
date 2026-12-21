#include "host.h"
#include "sceneimport.h"
#include "webimport.h"

#include <commctrl.h>
#include <commdlg.h>
#include <mfapi.h>
#include <sddl.h>
#define SECURITY_WIN32
#include <security.h>
#include <shellapi.h>
#include <shellscalingapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <wrl.h>

#include "WebView2EnvironmentOptions.h"

#include <algorithm>
#include <cstring>
#include <cwchar>
#include <optional>
#include <set>
#include <cmath>
#include <system_error>
#include <thread>
#include <utility>

#include "animelogon/autocolor.h"
#include "animelogon/background.h"
#include "animelogon/beside.h"
#include "animelogon/bitmap.h"
#include "animelogon/blur.h"
#include "animelogon/clock.h"
#include "animelogon/alc.h"
#include "animelogon/alcrender.h"
#include "animelogon/components.h"
#include "animelogon/files.h"
#include "animelogon/gpu.h"
#include "animelogon/i18n.h"
#include "animelogon/library.h"
#include "animelogon/log.h"
#include "animelogon/machine.h"
#include "animelogon/others.h"
#include "animelogon/package.h"
#include "animelogon/paths.h"
#include "animelogon/plugin.h"
#include "animelogon/previewdevice.h"
#include "animelogon/rotation.h"
#include "animelogon/secure.h"
#include "animelogon/text.h"
#include "animelogon/theme.h"
#include "animelogon/version.h"

#include "bodystream.h"
#include "commit.h"
#include "componentlogs.h"
#include "devices.h"
#include "diagnostics.h"
#include "examples.h"
#include "exporter.h"
#include "fonts.h"
#include "framepixels.h"
#include "kWebView2LoaderDigest.h"
#include "lockscreen.h"
#include "machinefeed.h"
#include "placesearch.h"
#include "resources.h"
#include "stagedcapabilities.h"
#include "steam_authors.h"
#include "tray.h"
#include "traymenu.h"

// TaskDialogIndirect, for the question asked when the window is closed during an import or an export. The
// program's manifest asks for version 6 of the common controls, which has it.
#pragma comment(lib, "comctl32.lib")

using Microsoft::WRL::Callback;
using Microsoft::WRL::ComPtr;
using namespace animelogon;

namespace app {

namespace {

constexpr wchar_t kOrigin[] = L"https://animelogon.invalid/";
// The wallpaper store, read-only, so the page can play a video wallpaper itself.
constexpr wchar_t kWallpaperHost[] = L"wallpapers.animelogon.invalid";
constexpr UINT kImportProgress = WM_APP + 10;
constexpr UINT kImportDone = WM_APP + 11;
constexpr UINT kPageMessage = WM_APP + 12;
constexpr UINT kWorkshopFound = WM_APP + 13;
constexpr UINT kReveal = WM_APP + 14;  // the icon asked: the window comes forward
constexpr UINT kReread = WM_APP + 15;  // the icon changed settings.ini
constexpr UINT kExportDone = WM_APP + 17;
constexpr UINT kOpen = WM_APP + 18;  // a later start of the program asked to import a theme package
constexpr UINT kDiagnosticsDone = WM_APP + 22;
constexpr UINT kEnergySaver = WM_APP + 23;  // Windows' energy saver went on or off (data::WatchEnergySaver)
constexpr UINT kWarm = WM_APP + 24;  // the browser is starting: time to get the renderer ready
constexpr UINT kUpdateDone = WM_APP + 25;  // the check for a newer version has its answer (updates.h)
constexpr UINT kDiscoverDone = WM_APP + 26;  // discover.json has been read, or could not be (updates.h)
// How many theme packages may wait for the page at once; later starts of the program asking for more
// are not answered, and bring the window forward without them.
constexpr size_t kMaxOpening = 64;
// The window's timers: the one that lets go of idle scene previews, the one that reads the
// displays again once a change of them has settled (Windows says so several times in a row), and
// the one that posts held messages again once no change waits for its prompt (Host::Hold), and
// the one that closes the window when the page has not answered that it may close (WM_CLOSE), and the
// one that starts the browser again when the app's last one was still closing (StartBrowser).
constexpr UINT_PTR kIdleTimer = 1, kDisplaysTimer = 2, kHeldTimer = 3, kCloseTimer = 4, kBrowserTimer = 5;
// How long that one may take to close.
constexpr ULONGLONG kBrowserWaitMs = 10000;

// A folder of Wallpaper Engine's wallpapers, read-only, so the page can show their previews and
// play their videos before they are imported: r0.workshop.animelogon.invalid for the first.
std::wstring WorkshopHost(size_t folder) { return L"r" + std::to_wstring(folder) + L".workshop.animelogon.invalid"; }

// A command line for the elevated helper is kept short; installing more packages than fit on one
// takes another line, on the same helper and with no further prompt.
constexpr size_t kMaxElevatedArgs = 2000;

// A file dialog's list of filters, as OPENFILENAME takes it: each name, then its patterns.
std::wstring Filters(std::initializer_list<std::pair<std::wstring, const wchar_t *>> entries) {
    std::wstring out;
    for (const auto &[name, patterns] : entries) {
        out += name;
        out += L'\0';
        out += patterns;
        out += L'\0';
    }
    out += L'\0';
    return out;
}

// The same, for the types of what is imported (importable.h), named in the page's language.
std::wstring FiltersOf(const std::vector<importable::Filter> &entries) {
    std::wstring out;
    for (const importable::Filter &f : entries) {
        out += i18n::Tr(f.name);
        out += L'\0';
        out += f.patterns;
        out += L'\0';
    }
    out += L'\0';
    return out;
}

// What each kind takes, as the page lists it: extensions without the dot.
template <size_t N>
void Extensions(json::Writer &w, const wchar_t *key, const wchar_t *const (&extensions)[N]) {
    w.Key(key).BeginArray();
    for (const wchar_t *e : extensions) w.String(e);
    w.EndArray();
}

std::wstring PickFile(HWND owner, const wchar_t *filter, const wchar_t *extension, bool save,
                      const std::wstring &suggested) {
    wchar_t buf[MAX_PATH * 4] = L"";
    wcsncpy_s(buf, suggested.c_str(), _TRUNCATE);
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = owner;
    ofn.lpstrFilter = filter;
    ofn.lpstrFile = buf;
    ofn.nMaxFile = ARRAYSIZE(buf);
    ofn.lpstrDefExt = extension;
    ofn.Flags = OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | (save ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
    return (save ? GetSaveFileNameW(&ofn) : GetOpenFileNameW(&ofn)) ? std::wstring(buf) : std::wstring();
}

// Files picked to open, any number at once: each one's full path, none when nothing was picked.
std::vector<std::wstring> PickFiles(HWND owner, const wchar_t *filter) {
    std::vector<wchar_t> buf(32768, L'\0');
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = owner;
    ofn.lpstrFilter = filter;
    ofn.lpstrFile = buf.data();
    ofn.nMaxFile = (DWORD)buf.size();
    ofn.Flags = OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_FILEMUSTEXIST | OFN_ALLOWMULTISELECT | OFN_EXPLORER;
    std::vector<std::wstring> paths;
    if (!GetOpenFileNameW(&ofn)) return paths;
    // One file: its path. Several: the folder, then each name, each ending in a NUL, then another.
    const std::wstring first = buf.data();
    const wchar_t *name = buf.data() + first.size() + 1;
    if (!*name) return {first};
    for (; *name; name += wcslen(name) + 1) paths.push_back(first + (first.back() == L'\\' ? L"" : L"\\") + name);
    return paths;
}

// A name as a file name: the characters Windows does not allow become underscores.
std::wstring FileNameFor(const std::wstring &name) {
    std::wstring out;
    for (wchar_t c : name) out += (c < 0x20 || wcschr(L"\\/:*?\"<>|", c)) ? L'_' : c;
    return out.empty() ? i18n::Tr("theme.file_name") : out;
}

std::wstring FileStem(const std::wstring &path) {
    const size_t slash = path.find_last_of(L"\\/");
    std::wstring name = slash == std::wstring::npos ? path : path.substr(slash + 1);
    const size_t dot = name.find_last_of(L'.');
    return dot == std::wstring::npos ? name : name.substr(0, dot);
}

bool EndsWith(const std::wstring &text, const wchar_t *suffix) {
    const size_t n = wcslen(suffix);
    return text.size() >= n && _wcsicmp(text.c_str() + text.size() - n, suffix) == 0;
}

// The entries of themes\ by id, loadable or not.
std::set<std::wstring> InstalledThemeIds() {
    std::set<std::wstring> ids;
    WIN32_FIND_DATAW fd;
    HANDLE find = FindFirstFileW((ThemesDir() + L"\\*").c_str(), &fd);
    if (find == INVALID_HANDLE_VALUE) return ids;
    do {
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && IsWallpaperId(fd.cFileName)) ids.insert(fd.cFileName);
    } while (FindNextFileW(find, &fd));
    FindClose(find);
    return ids;
}

bool WriteBytes(const std::wstring &path, const std::string &bytes) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD wrote = 0;
    const bool ok = WriteFile(h, bytes.data(), (DWORD)bytes.size(), &wrote, nullptr) && wrote == bytes.size();
    return CloseHandle(h) && ok;
}

// Whether apps are set to dark in Settings > Personalisation > Colours.
bool AppsDark() {
    DWORD light = 1, size = sizeof(light);
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                 L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &light, &size);
    return light == 0;
}

// One query parameter of a request's URI, or empty.
std::wstring Param(const std::wstring &query, const wchar_t *name) {
    const std::wstring key = std::wstring(name) + L"=";
    size_t at = 0;
    while (at < query.size()) {
        size_t end = query.find(L'&', at);
        if (end == std::wstring::npos) end = query.size();
        if (query.compare(at, key.size(), key) == 0) return query.substr(at + key.size(), end - at - key.size());
        at = end + 1;
    }
    return L"";
}

UINT ParamSize(const std::wstring &query, const wchar_t *name, UINT fallback, UINT most) {
    const UINT v = (UINT)wcstoul(Param(query, name).c_str(), nullptr, 10);
    return v ? std::min(v, most) : fallback;
}

// Whether `ref` names an installed video wallpaper.
bool IsVideo(const Library &library, const std::wstring &ref) {
    for (const WallpaperInfo &w : library.wallpapers())
        if (w.id == ref && !w.builtIn) return w.kind == WallpaperKind::Video;
    return false;
}

bool IsPlugin(const Library &library, const std::wstring &ref) {
    for (const WallpaperInfo &w : library.wallpapers())
        if (w.id == ref) return w.kind == WallpaperKind::Plugin;
    return false;
}

bool IsWeb(const Library &library, const std::wstring &ref) {
    for (const WallpaperInfo &w : library.wallpapers())
        if (w.id == ref) return w.kind == WallpaperKind::Web;
    return false;
}

// What the clock says now, in the words the logon screen will use.
std::wstring ClockNow(const ClockStyle &style) {
    SYSTEMTIME now{};
    GetLocalTime(&now);
    const RegionalFormat format = FormatFor(UserFormat(), style.locale);
    std::wstring text = FillText(L"{time}", format, style, now);
    const std::wstring ampm = FillText(L"{ampm}", format, style, now), date = FillText(L"{date}", format, style, now);
    if (!ampm.empty()) text += L" " + ampm;
    if (!date.empty()) text += L" · " + date;
    return text;
}

// The name Windows' sign-in screen shows for the person running this window: their full name
// when the account has one, else the account name.
std::wstring AccountName() {
    wchar_t name[256];
    ULONG size = ARRAYSIZE(name);
    if (GetUserNameExW(NameDisplay, name, &size) && name[0]) return name;
    DWORD plain = ARRAYSIZE(name);
    return GetUserNameW(name, &plain) ? name : L"";
}

// The file of their account picture as the sign-in screen draws it (192 px), or empty when they
// have none and Windows draws its default one.
std::wstring AccountPicture() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return L"";
    BYTE buffer[256];
    DWORD size = 0;
    std::wstring sid;
    if (GetTokenInformation(token, TokenUser, buffer, sizeof(buffer), &size)) {
        wchar_t *text = nullptr;
        if (ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER *>(buffer)->User.Sid, &text)) {
            sid = text;
            LocalFree(text);
        }
    }
    CloseHandle(token);
    if (sid.empty()) return L"";
    wchar_t file[MAX_PATH];
    DWORD bytes = sizeof(file);
    const std::wstring key = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\AccountPicture\\Users\\" + sid;
    if (RegGetValueW(HKEY_LOCAL_MACHINE, key.c_str(), L"Image192", RRF_RT_REG_SZ, nullptr, file, &bytes) != ERROR_SUCCESS)
        return L"";
    return GetFileAttributesW(file) == INVALID_FILE_ATTRIBUTES ? L"" : file;
}

// Where the window was when it was last closed, so that it opens there again: per person, and apart
// for a sandbox window and for the Editor. HKCU\Software\AnimeLogon, beside the person's language.
const wchar_t *PlacementValue(bool editor) {
    return paths::Sandbox().empty() ? (editor ? L"EditorWindow" : L"Window") : (editor ? L"SandboxEditorWindow" : L"SandboxWindow");
}

// When something was last added to or taken from the themes, wallpapers, components and files here.
uint64_t StoresStamp() {
    uint64_t stamp = 0;
    for (const wchar_t *store : {L"\\themes", L"\\wallpapers", L"\\components", L"\\files"}) {
        WIN32_FILE_ATTRIBUTE_DATA a{};
        if (GetFileAttributesExW((library::Dir() + store).c_str(), GetFileExInfoStandard, &a))
            stamp = stamp * 31 + (((uint64_t)a.ftLastWriteTime.dwHighDateTime << 32) | a.ftLastWriteTime.dwLowDateTime);
    }
    return stamp;
}

bool LoadPlacement(bool editor, WINDOWPLACEMENT *wp) {
    DWORD size = sizeof(*wp);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\AnimeLogon", PlacementValue(editor), RRF_RT_REG_BINARY, nullptr, wp, &size) !=
            ERROR_SUCCESS ||
        size != sizeof(*wp) || wp->length != sizeof(*wp))
        return false;
    // Only onto a display that is still there, and at a size that is still a window.
    const RECT &r = wp->rcNormalPosition;
    return r.right - r.left >= 400 && r.bottom - r.top >= 300 && MonitorFromRect(&r, MONITOR_DEFAULTTONULL) != nullptr;
}

void SavePlacement(bool editor, HWND hwnd) {
    WINDOWPLACEMENT wp{sizeof(wp)};
    if (!GetWindowPlacement(hwnd, &wp)) return;
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\AnimeLogon", 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) != ERROR_SUCCESS)
        return;
    RegSetValueExW(key, PlacementValue(editor), 0, REG_BINARY, reinterpret_cast<const BYTE *>(&wp), sizeof(wp));
    RegCloseKey(key);
}

// The program's icon at `px` pixels as a PNG, for the page's title bar: the icon file's own
// drawing for that size (res/animelogon.ico redraws the small ones), with its transparency.
std::vector<uint8_t> IconPng(int px) {
    HICON icon = (HICON)LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(ANIMELOGON_ICON_ID), IMAGE_ICON, px, px, 0);
    if (!icon) return {};
    ICONINFO info{};
    std::vector<uint8_t> png;
    if (GetIconInfo(icon, &info) && info.hbmColor) {
        Picture p;
        p.width = p.height = px;
        p.bgra.resize((size_t)px * px * 4);
        BITMAPINFO bi{};
        bi.bmiHeader = {sizeof(BITMAPINFOHEADER), px, -px, 1, 32, BI_RGB};
        HDC dc = GetDC(nullptr);
        const int rows = GetDIBits(dc, info.hbmColor, 0, px, p.bgra.data(), &bi, DIB_RGB_COLORS);
        ReleaseDC(nullptr, dc);
        if (rows == px) {
            for (size_t i = 0; i < p.bgra.size(); i += 4)
                for (int c = 0; c < 3; ++c) p.bgra[i + c] = (uint8_t)(p.bgra[i + c] * p.bgra[i + 3] / 255);
            png = Png(p);
        }
    }
    if (info.hbmColor) DeleteObject(info.hbmColor);
    if (info.hbmMask) DeleteObject(info.hbmMask);
    DestroyIcon(icon);
    return png;
}

// Same displays, in the same places, with the same names: nothing the page shows of them changed.
bool SameDisplays(const std::vector<MonitorInfo> &a, const std::vector<MonitorInfo> &b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](const MonitorInfo &x, const MonitorInfo &y) {
               return x.key == y.key && x.name == y.name && x.gdiName == y.gdiName && x.primary == y.primary &&
                      EqualRect(&x.rect, &y.rect);
           });
}

// A sandbox's made-up displays: displays.txt in its folder, a line for each display,
// "left,top,width,height,primary,name" in physical pixels, primary 1 or 0 (# starts a comment).
// Empty when there is no such file or nothing in it can be read.
std::vector<MonitorInfo> SandboxDisplays() {
    std::vector<MonitorInfo> list;
    std::vector<uint8_t> bytes;
    if (paths::Sandbox().empty() || !secure::ReadFileBytes(paths::Sandbox() + L"\\displays.txt", &bytes, 64 * 1024))
        return list;
    const std::wstring text = FromUtf8(std::string(bytes.begin(), bytes.end()));
    for (size_t at = !text.empty() && text[0] == 0xFEFF ? 1 : 0; at < text.size();) {
        size_t end = text.find(L'\n', at);
        if (end == std::wstring::npos) end = text.size();
        std::wstring line = text.substr(at, end - at);
        at = end + 1;
        if (!line.empty() && line.back() == L'\r') line.pop_back();
        if (line.empty() || line[0] == L'#') continue;
        long v[5]{};
        size_t from = 0;
        bool ok = true;
        for (long &n : v) {
            const size_t comma = line.find(L',', from);
            if (comma == std::wstring::npos) { ok = false; break; }
            n = wcstol(line.c_str() + from, nullptr, 10);
            from = comma + 1;
        }
        if (!ok || v[2] < 16 || v[3] < 16 || list.size() >= 8) continue;
        MonitorInfo m;
        m.name = line.substr(from);
        m.rect = {v[0], v[1], v[0] + v[2], v[1] + v[3]};
        m.primary = v[4] != 0;
        m.gdiName = L"\\\\.\\DISPLAY" + std::to_wstring(list.size() + 1);
        m.key = HashKey(L"sandbox display " + std::to_wstring(list.size() + 1) + L" " + m.name);
        list.push_back(std::move(m));
    }
    // In EnumerateMonitors' order: the main one first.
    std::stable_sort(list.begin(), list.end(), [](const MonitorInfo &a, const MonitorInfo &b) { return a.primary && !b.primary; });
    return list;
}

// How a tilted panel is seen (tilt.h View), in the picture's pixels: its plane (a, b, d, e, g, h), the middle
// that is told about, how far it is moved.
void WriteTilt(json::Writer &w, const std::optional<tilt::View> &tilt) {
    if (!tilt) return;
    w.Key(L"tilt").BeginArray();
    const tilt::Plane &p = tilt->plane;
    for (const double v : {p.a, p.b, p.d, p.e, p.g, p.h, tilt->middle.x, tilt->middle.y, tilt->shift.x, tilt->shift.y}) w.Number(v);
    w.EndArray();
}

// One piece of a component's glass for the page (pictures.h Glass), in the picture's pixels: its
// instance, its box and corners, how visible it is, its filter as CSS, and its bevel's width, bend and split.
void WriteGlass(json::Writer &w, const Glass &g) {
    w.BeginObject().Member(L"instance", g.instance).Member(L"screen", (int)g.screen);
    w.Member(L"left", (double)g.rect.left).Member(L"top", (double)g.rect.top);
    w.Member(L"right", (double)g.rect.right).Member(L"bottom", (double)g.rect.bottom);
    w.Member(L"rx", (double)g.rx).Member(L"ry", (double)g.ry).Member(L"opacity", (double)g.opacity);
    if (g.rotate != 0.0f) w.Member(L"rotate", (double)g.rotate);  // degrees clockwise about its middle
    WriteTilt(w, g.tilt);
    if (g.lens) w.Key(L"lens").BeginArray().Number((double)g.lens.width).Number((double)g.lens.bend).Number((double)g.lens.split).EndArray();
    w.Member(L"filter", g.filter).EndObject();
}

// What covers the components the page draws itself, by instance (Host::Covers); nothing when nothing does.
void WriteCovers(json::Writer &w, const std::map<std::wstring, std::wstring> &covers) {
    if (covers.empty()) return;
    w.Key(L"covers").BeginObject();
    for (const auto &[instance, address] : covers) w.Member(instance, address);
    w.EndObject();
}

// Where the wallpaper is divided at its layers (parts.h): into how many `pieces` over the lowest part, and how many of
// them lie under each component that is shown, its place in `levels`.
void WriteLevels(json::Writer &w, const Division &division, const theme::Theme &t) {
    w.Member(L"pieces", (int)division.cuts.size()).Key(L"levels").BeginObject();
    for (size_t n = 0; division.any() && n < t.components.size(); ++n)
        if (t.components[n].visible) w.Member(t.components[n].id, (int)division.LevelOf(n));
    w.EndObject();
}

// What a picture of one component over nothing is to be laid over the page's wallpaper with, as a header
// (X-Part-Blend: CSS's mix-blend-mode), where that is not as any picture is.
std::wstring BlendHeader(skin::Blend blend) {
    return blend == skin::Blend::Normal ? L"" : std::wstring(L"\r\nX-Part-Blend: ") + skin::CssName(blend);
}

// A picture's glass as a header for the page (X-Part-Glass): the picture's size and the glass, as JSON,
// and what covers the glass that is under a layer.
std::wstring GlassHeader(const std::vector<Glass> &glasses, UINT width, UINT height, const std::map<std::wstring, std::wstring> &covers = {}) {
    if (glasses.empty()) return L"";
    json::Writer w;
    w.BeginObject().Member(L"width", (int)width).Member(L"height", (int)height);
    WriteCovers(w, covers);
    w.Key(L"glass").BeginArray();
    for (const Glass &g : glasses) WriteGlass(w, g);
    w.EndArray().EndObject();
    return w.text();
}

}  // namespace

std::vector<MonitorInfo> Host::Displays() {
    std::vector<MonitorInfo> made = SandboxDisplays();
    if (!made.empty()) {
        ALOG(L"displays: %zu made up by the sandbox's displays.txt", made.size());
        return made;
    }
    return EnumerateMonitors();
}

void Host::DisplaysChanged() {
    const bool card = FollowCard(true);
    std::vector<MonitorInfo> now = Displays();
    if (SameDisplays(now, monitors_)) {
        // The performance settings name the card in use.
        if (card && ready_) SendEnvironment();
        return;
    }
    ALOG(L"displays: %zu now, was %zu; the page is told", now.size(), monitors_.size());
    monitors_ = std::move(now);
    if (!ready_) return;
    // The page asks for its pictures again once it sees the displays changed (store.ts).
    SendEnvironment();
}

std::wstring PickPicture(HWND owner) {
    return PickFile(owner, Filters({{i18n::Tr("filter.pictures"), L"*.jpg;*.jpeg;*.png;*.gif"}}).c_str(), nullptr, false, L"");
}

std::wstring PickPresets(HWND owner, bool save, const std::wstring &name) {
    const std::wstring pattern = std::wstring(L"*") + presets::kExtension;
    return PickFile(owner, Filters({{i18n::Tr("filter.presets"), pattern.c_str()}}).c_str(), presets::kExtension + 1, save, save ? FileNameFor(name) + presets::kExtension : L"");
}

Host::Host(bool editor) : editor_(editor), library_(projects_), pictures_(library_) {
    storesStamp_ = StoresStamp();
    monitors_ = Displays();
    card_ = library_.settings().render.gpu;
    gpu::MainDisplayAdapter(&cardDisplay_);
    live_.DrawAside([this](std::function<void()> job) {
        Panels().Run(0, [job = std::move(job)] {
            job();
            return std::vector<uint8_t>();
        });
    });
    // The library shows every theme's picture as soon as the page is there: their wallpapers' stills
    // are read meanwhile, the one in use first, while the browser starts. A video's first frame is kept
    // in this person's own directory for the next start -- but not by a window run as an administrator,
    // which writes nothing there (log.cpp).
    pictures_.Preload(library_.Current(), machine::IsElevated() ? L"" : paths::UserDataDir() + L"\\cache\\stills");
}

Host::~Host() {
    // The pictures of themes being drawn read what pictures_ keeps, and the components' data (UsePreviewStores).
    drawing_.reset();
    if (worker_.joinable()) {
        // Closed during an import: the worker stops, and what it staged goes with it.
        cancel_ = true;
        worker_.join();
        for (const ImportJob &j : importJobs_) secure::RemoveTree(j.dir);
    }
    if (exporter_.joinable()) {
        // Closed during an export: the worker stops where it can, and what it wrote goes.
        exportCancel_ = true;
        exporter_.join();
        DropExport();
    }
    if (previewer_.joinable()) {
        // Closed while a preview was being made: the child stops, and nothing of it is left.
        exportCancel_ = true;
        previewer_.join();
    }
    StopPublish();
    StopProject();
    // Closed with the plugin warning open: what waited for it is dropped, nothing installed. So with
    // the confirmation of what components can do.
    for (const PendingPlugin &p : pendingPlugins_) secure::RemoveTree(p.dir);
    if (!pendingComponent_.dir.empty()) secure::RemoveTree(pendingComponent_.dir);
    if (pendingThemes_)
        for (const ImportJob &j : importJobs_) secure::RemoveTree(j.dir);
    // Closed while the diagnostics are written: they are finished, which takes moments.
    if (diagnoser_.joinable()) diagnoser_.join();
    if (scanner_.joinable()) scanner_.join();
    // Previews made after this window are not its to give data to.
    skin::UsePreviewStores(nullptr);
}

bool Host::Create(int show, const std::wstring &reveal, const std::wstring &open) {
    show_ = show;
    reveal_ = reveal;
    if (!open.empty()) opening_.push_back(open);
    // The previews draw format 2 components with their own data, as the service keeps it.
    UseFeedStores();
    dark_ = AppsDark();
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = Proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(wc.hInstance, MAKEINTRESOURCEW(ANIMELOGON_ICON_ID));
    wc.hbrBackground = CreateSolidBrush(Frame::Background(dark_));
    wc.lpszClassName = editor_ ? kEditorClass : kAppClass;
    if (!RegisterClassExW(&wc)) return false;

    // Sized for the theme page: a preview beside a list. CW_USEDEFAULT keeps the position the
    // shell asks for. The window keeps the styles of one with a caption, so Windows still treats
    // it as one (snapping, the system menu, the animations); Frame takes the caption itself away.
    const UINT dpi = GetDpiForSystem();
    const int w = MulDiv(1240, dpi, 96), h = MulDiv(800, dpi, 96);
    hwnd_ = CreateWindowExW(0, wc.lpszClassName, (editor_ ? EditorTitle() : WindowTitle()).c_str(), WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, w, h,
                            nullptr, nullptr, wc.hInstance, this);
    if (!hwnd_) return false;
    // The icon, and the program started again with a file or a page to show, ask by WM_COPYDATA.
    // They run as this window does, which Windows lets through by default. A window that runs
    // elevated after all (main.cpp) lets them through from below its own level too, and so from any
    // program the person runs, even one with less than the person's own rights: what they ask it to
    // import is confirmed in it first (OpenPackages). An unelevated window takes them from nothing
    // below its level: what its elevated helper would install without asking must come from the
    // person's own programs.
    if (machine::IsElevated()) ChangeWindowMessageFilterEx(hwnd_, WM_COPYDATA, MSGFLT_ALLOW, nullptr);
    // Windows 11's energy saver switched raises no PBT_APMPOWERSTATUSCHANGE: it is watched apart.
    data::WatchEnergySaver(hwnd_, kEnergySaver);
    SetIcons();
    frame_.Attach(hwnd_, dark_);
    // Where it was left, maximised or not; otherwise where the shell puts a new window. Whoever
    // started the program with a position of its own (STARTUPINFO) has the last word.
    STARTUPINFOW started{sizeof(started)};
    GetStartupInfoW(&started);
    WINDOWPLACEMENT placement{sizeof(placement)};
    if (!(started.dwFlags & STARTF_USEPOSITION) && LoadPlacement(editor_, &placement)) {
        const bool maximised = placement.showCmd == SW_SHOWMAXIMIZED || (placement.flags & WPF_RESTORETOMAXIMIZED);
        placement.showCmd = SW_HIDE;
        SetWindowPlacement(hwnd_, &placement);
        if (maximised && (show_ == SW_SHOWNORMAL || show_ == SW_SHOWDEFAULT || show_ == SW_SHOW)) show_ = SW_SHOWMAXIMIZED;
    }
    ShowWindow(hwnd_, show_);
    UpdateWindow(hwnd_);
    StartSteam();
    StartWebView();
    SetTimer(hwnd_, kIdleTimer, 500, nullptr);
    // Opening the app brings the icon back, after "退出" in its menu too.
    if (!editor_ && library_.settings().tray) StartTray();
    return true;
}

int Host::Run() {
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return (int)msg.wParam;
}

LRESULT CALLBACK Host::Proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        auto *self = static_cast<Host *>(reinterpret_cast<CREATESTRUCTW *>(lp)->lpCreateParams);
        self->hwnd_ = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)self);
    }
    auto *self = reinterpret_cast<Host *>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    return self ? self->Handle(msg, wp, lp) : DefWindowProcW(hwnd, msg, wp, lp);
}

// Gives the window icons loaded at the sizes its monitor's DPI calls for, so the title bar and the
// taskbar use the drawing made for that size (the .ico has separate ones for 16 to 32 px) instead of
// scaling the class icon. Runs again when the window moves to a monitor with another DPI; the icons it
// replaces are its own, so it destroys them.
void Host::SetIcons() {
    const UINT dpi = GetDpiForWindow(hwnd_);
    const HINSTANCE instance = GetModuleHandleW(nullptr);
    auto set = [&](WPARAM which, int metric) {
        const int size = GetSystemMetricsForDpi(metric, dpi);
        auto *icon = static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(ANIMELOGON_ICON_ID), IMAGE_ICON,
                                                   size, size, LR_DEFAULTCOLOR));
        if (!icon) return;
        auto *old = reinterpret_cast<HICON>(SendMessageW(hwnd_, WM_SETICON, which, reinterpret_cast<LPARAM>(icon)));
        if (old) DestroyIcon(old);
    };
    set(ICON_SMALL, SM_CXSMICON);
    set(ICON_BIG, SM_CXICON);
}

void Host::PageBackground() {
    ComPtr<ICoreWebView2Controller2> c2;
    if (!controller_ || FAILED(controller_.As(&c2))) return;
    const COLORREF c = Frame::Background(dark_);
    c2->put_DefaultBackgroundColor(COREWEBVIEW2_COLOR{255, GetRValue(c), GetGValue(c), GetBValue(c)});
}

LRESULT Host::Handle(UINT msg, WPARAM wp, LPARAM lp) {
    LRESULT answer = 0;
    if (frame_.Handle(msg, wp, lp, &answer)) return answer;
    switch (msg) {
    case WM_SETTINGCHANGE:
        // Light or dark switched in Windows' colour settings: the page follows by itself, the
        // frame and what shows before the page draws follow here.
        if (lp && CompareStringOrdinal(reinterpret_cast<LPCWSTR>(lp), -1, L"ImmersiveColorSet", -1, TRUE) == CSTR_EQUAL &&
            AppsDark() != dark_) {
            dark_ = !dark_;
            frame_.Colours(dark_);
            PageBackground();
        }
        break;
    case WM_SIZE:
        if (wp == SIZE_MINIMIZED) {
            scenePreviews_.clear();
            stage_.Rest();
        }
        Fit();
        return 0;
    case WM_TIMER:
        if (wp == kBrowserTimer) {
            KillTimer(hwnd_, kBrowserTimer);
            if (controller_) {
                // The browser there was has ended (BrowserEnded): the page comes back with what is kept here.
                StopStage();
                solo_.clear();
                scenePreviews_.clear();
                view_.Reset();
                controller_.Reset();
                env_.Reset();
                ready_ = false;
                browserAsked_ = 0;
            }
            StartBrowser();
            return 0;
        }
        if (wp == kDisplaysTimer) {
            KillTimer(hwnd_, kDisplaysTimer);
            DisplaysChanged();
            return 0;
        }
        if (wp == kHeldTimer) {
            ReleaseHeld();
            return 0;
        }
        if (wp == kCloseTimer) {
            // The page did not answer in time. Not while a prompt is up: the timer comes again.
            if (!commit::Elevating()) CloseNow();
            return 0;
        }
        live_.Idle();
        for (auto it = panelMemory_.begin(); it != panelMemory_.end();)
            it = GetTickCount64() - it->second.used > 5000 ? panelMemory_.erase(it) : std::next(it);
        // The lock-screen preview's music gives way to other programs' sound, as the logon screen's
        // does, and so do a web wallpaper's and a plugin's sound there (WebFrame, the plugin's
        // frames). Told to the page as it changes: its music fades, and it says why it is silent.
        if (lockMusic_ && library_.settings().audio.musicYields) previewYield_.Want();
        {
            const bool yields = previewYield_.Wanted(1000) && previewYield_.Yielding();
            if (yields != previewYields_) {
                previewYields_ = yields;
                json::Writer w;
                w.BeginObject().Member(L"type", L"yield").Member(L"on", yields).EndObject();
                Send(w);
            }
        }
        previewYield_.Idle();
        // A web wallpaper's preview nobody has asked a frame of for a second -- the window hidden, the
        // page elsewhere, a still preview drawn -- is paused, as the logon screen pauses a page on a
        // dark display; the next frame asked for goes on with it (WebFrame).
        for (auto &[key, entry] : scenePreviews_)
            if (entry.web && GetTickCount64() - entry.used > 1000) entry.web->SetPaused(true);
        // The lock-screen preview's live components, once nothing has asked for them in a while.
        if (lock_ && GetTickCount64() - lockUsed_ > 30000) {
            lock_.reset();
            lockKey_.clear();
        }
        // Its reading of the machine likewise.
        if (machineFeed_ && GetTickCount64() - lockAsked_ > 30000) LockReads(false, false, false);
        {
            bool reread = false;
            // The logon screen moved on through the theme list: the library shows the theme it is at.
            if (paths::Sandbox().empty()) {
                WIN32_FILE_ATTRIBUTE_DATA a{};
                const uint64_t stamp = GetFileAttributesExW(rotation::Path().c_str(), GetFileExInfoStandard, &a)
                                           ? (((uint64_t)a.ftLastWriteTime.dwHighDateTime << 32) | a.ftLastWriteTime.dwLowDateTime) ^ a.nFileSizeLow
                                           : 0;
                if (stamp != rotationStamp_) {
                    const bool first = rotationStamp_ == 0;
                    rotationStamp_ = stamp;
                    reread = !first;
                }
            }
            // settings.ini written by something else -- a window or the icon in another session, the
            // installer -- is read again, so that what this window saves next keeps what they saved
            // rather than putting back what it read before. One that could not be read is tried again
            // every few seconds: until it is, nothing here is saved (Library::Save).
            if (library_.SettingsChanged()) {
                reread = true;
            } else if (!library_.settingsRead() && GetTickCount64() - settingsTried_ > 5000) {
                settingsTried_ = GetTickCount64();
                library_.RereadSettings();
                reread = library_.settingsRead();
            }
            // The other window, or one in another session, brought something into the stores or took
            // something out. Not while this one waits for a prompt to do so itself: it reads them after.
            if (!commit::Elevating()) {
                const uint64_t stores = StoresStamp();
                reread = reread || stores != storesStamp_;
                storesStamp_ = stores;
            }
            if (reread) Reread();
        }
        for (auto it=scenePreviews_.begin();it!=scenePreviews_.end();) {
            // A scene shown still is asked for nothing until something changes, and draws nothing: it is
            // kept a while, so that the next change does not wait for its renderer to start.
            if (GetTickCount64()-it->second.used > (it->second.still ? 30000u : 1500u)) it=scenePreviews_.erase(it); else ++it;
        }
        if (stage_.Running() && GetTickCount64() - stageFrames_.used > (stageFrames_.still ? 30000u : 1500u)) stage_.Rest();
        // A scene theme's still with its values, drawn by the lock screen after the theme's pictures
        // were drawn from still.bmp: those pictures are fetched again.
        if (const std::vector<std::wstring> drawn = pictures_.Drawn(); !drawn.empty()) {
            for (const std::wstring &id : drawn) library_.Redraw(id);
            SendState();
        }
        return 0;
    case WM_POWERBROADCAST:
        // Plugged in, unplugged, or energy saver switched: the performance settings mark another row.
        if (wp == PBT_APMPOWERSTATUSCHANGE) SendEnvironment();
        return TRUE;
    case kEnergySaver:
        SendEnvironment();
        return 0;
    case kWarm:
        if (library_.settings().components) {
            const theme::Theme t = library_.Edited(library_.Current());
            if (!drawing_) drawing_ = std::make_unique<Answering>(hwnd_, kDrawn, kDrawingThreads);
            // This thread's graphics device is made on one of the threads the library's pictures are drawn on (DrawLater):
            // a tenth to a third of a second, more under load, for which the window did not answer. Once it is there,
            // the rest is got ready here.
            auto device = std::make_shared<std::shared_ptr<PreviewDevice>>();
            const uint64_t id = ++asked_;
            drawnThen_[id] = [this, device, t] {
                AdoptPreviewDevice(*device);
                if (library_.settings().components) pictures_.Warm(t);
            };
            drawing_->Run(id, [device] {
                *device = MakePreviewDevice();
                return std::vector<uint8_t>();
            });
            // Those threads get ready too, each its own renderer and graphics device, which took them a tenth of a
            // second or more on their first picture.
            for (int n = 0; n < kDrawingThreads; ++n)
                if (std::function<bool(Picture *)> drawing = pictures_.ThemeAside(t, 320, 180, Draw::ComponentsOnly, {}, L"", {}))
                    drawing_->Run(++asked_, [drawing = std::move(drawing)] {
                        Picture drawn;
                        drawing(&drawn);
                        return std::vector<uint8_t>();
                    });
        }
        return 0;
    case WM_DISPLAYCHANGE:
        // A display plugged in or taken away, moved, made the main one or set to another resolution.
        // Read again once Windows has finished saying so.
        SetTimer(hwnd_, kDisplaysTimer, 300, nullptr);
        return 0;
    case WM_DPICHANGED: {
        const RECT *r = reinterpret_cast<const RECT *>(lp);
        SetWindowPos(hwnd_, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        SetIcons();
        // A display's scale changed (or the window moved to one with another): Windows may have
        // moved the displays beside it.
        SetTimer(hwnd_, kDisplaysTimer, 300, nullptr);
        return 0;
    }
    case WM_GETMINMAXINFO: {
        auto *mm = reinterpret_cast<MINMAXINFO *>(lp);
        const UINT dpi = GetDpiForWindow(hwnd_);
        mm->ptMinTrackSize = {MulDiv(560, dpi, 96), MulDiv(480, dpi, 96)};
        return 0;
    }
    case kImportProgress:
        if (importing_) Busy(ImportLabel(), importPermille_.load() / 10);
        return 0;
    case kImportDone:
        if (Hold(msg)) return 0;
        ImportStaged();
        return 0;
    case kExportDone:
        FinishExport();
        return 0;
    case kPreviewProgress:
        if (previewing_) Busy(PreviewLabel(), previewPermille_.load() / 10);
        return 0;
    case kPreviewDone:
        FinishPreview();
        return 0;
    case kCoverDone:
        CoverDone(wp != 0, (int)lp);
        return 0;
    case kPublishPacked:
        PublishPacked();
        return 0;
    case kProjectProgress:
        if (importing_ && !projectOp_.empty()) Busy(projectLabel_, (int)wp);
        return 0;
    case kProjectDone:
        if (Hold(msg)) return 0;
        ProjectDone();
        return 0;
    case kRigDone:
        if (Hold(msg)) return 0;
        // One held back comes without its number.
        if (!wp || wp == rigNumber_) FinishRig();
        return 0;
    case kAreaDone:
        if (Hold(msg)) return 0;
        if (!wp || wp == areaNumber_) FinishArea();
        return 0;
    case kDiagnosticsDone:
        FinishDiagnostics();
        return 0;
    case kUpdateDone:
        if (updateCheck_) update_ = updateCheck_->answer();
        SendEnvironment();
        return 0;
    case kDiscoverDone:
        if (discoverCheck_) discover_ = discoverCheck_->answer();
        SendDiscover();
        return 0;
    case WM_COPYDATA:
        return OnAsked(*reinterpret_cast<const COPYDATASTRUCT *>(lp));
    case kReveal:
        Reveal();
        return 0;
    case kOpen:
        if (Hold(msg)) return 0;
        // Comes forward; the import starts now, or once the page is there.
        Reveal();
        if (ready_) OpenPackages();
        return 0;
    case kReread:
        Reread();
        return 0;
    case kWorkshopFound:
        FoundWorkshop();
        return 0;
    case kSteamLines:
        OnSteamLines();
        return 0;
    case kAnswered:
        Answered(answering_.get());
        return 0;
    case kDrawn:
        Answered(drawing_.get());
        return 0;
    case kFramed:
        Answered(framing_.get());
        return 0;
    case kPaneled:
        Answered(paneling_.get());
        return 0;
    case kEffectThumbs:
        EffectThumbsMade();
        return 0;
    case kPresetsRead:
        PresetsRead();
        return 0;
    case kCopied:
        Copied();
        return 0;
    case kSaveFailed:
        // A project's state written aside (Projects::SaveAside): it is as it was on the disk, and as it is here.
        Problem(i18n::Tr("project.refused.disk"));
        return 0;
    case kWeighed:
        Weighed();
        return 0;
    case kPageMessage:
        if (Hold(msg)) return 0;
        if (!inbox_.empty()) {
            const json::Value m = std::move(inbox_.front());
            inbox_.pop_front();
            if (!frame_.OnPage(m)) OnMessage(m);
        }
        return 0;
    case WM_CLOSE:
        // Already waiting for the page: once is enough.
        if (closing_) return 0;
        // Closing cancels an import under way, which may have been converting a video for
        // minutes, or an export or upload: that is asked first. The question is asked once, however often
        // the window is asked to close while it is up (the installer asks too).
        if (importing_ || exporting_) {
            if (askingToClose_ || !CloseCancels()) return 0;
            // Either may have finished while the question was up.
            if (importing_) cancel_ = true;
            if (exporting_) exportCancel_ = true;
        }
        // Words typed into a field and not written yet (the field still has the focus, or the
        // Feed page's pause has not passed) are written first: the page is told, writes them and
        // answers canClose, and its messages are taken in order. A page that does not answer within
        // a second is not waited for.
        if (ready_ && controller_) {
            closing_ = true;
            {
                json::Writer w;
                w.BeginObject().Member(L"type", L"closing").EndObject();
                Send(w);
            }
            SetTimer(hwnd_, kCloseTimer, 1000, nullptr);
            return 0;
        }
        CloseNow();
        return 0;
    case WM_DESTROY:
        // So that the log tells a window that was closed from a program that ended.
        ALOG(L"app: the window is closed");
        StopStage();
        scenePreviews_.clear(); KillTimer(hwnd_, kIdleTimer); KillTimer(hwnd_, kDisplaysTimer); KillTimer(hwnd_, kBrowserTimer);
        StopSteam();
        if (controller_) controller_->Close();
        // The panels' views go on the thread that draws them, or here once it has ended.
        live_.Forget();
        paneling_.reset();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd_, msg, wp, lp);
}

void Host::Fit() {
    if (!controller_) return;
    RECT r{};
    GetClientRect(hwnd_, &r);
    controller_->put_Bounds(r);
}

void Host::StartWebView() {
    // Delay-loaded, so the elevated helper runs without it; it ships beside the program, and only the
    // one it ships with is loaded (beside.h).
    if (std::wstring why; !beside::Load(L"WebView2Loader.dll", kWebView2LoaderDigest, &why)) {
        ALOG(L"app: %s", why.c_str());
        MessageBoxW(hwnd_, i18n::Tr("app.error.loader").c_str(), L"AnimeLogon", MB_OK | MB_ICONWARNING);
        DestroyWindow(hwnd_);
        return;
    }
    LPWSTR version = nullptr;
    if (FAILED(GetAvailableCoreWebView2BrowserVersionString(nullptr, &version)) || !version) {
        MessageBoxW(hwnd_, i18n::Tr("app.error.webview2").c_str(), L"AnimeLogon", MB_OK | MB_ICONWARNING);
        DestroyWindow(hwnd_);
        return;
    }
    CoTaskMemFree(version);
    // The browser's profile lives with the app's own files, not beside the program.
    paths::CreateDirectories(paths::UserDataDir());
    StartBrowser();
}

void Host::PageEnded() {
    if (pageRestarts_.Again(GetTickCount64())) view_->Reload();
    else ALOG(L"WebView2: the page is not loaded again: it ended more than %d times within a minute", Restarts::kMost);
}

void Host::BrowserEnded() {
    if (!browserRestarts_.Again(GetTickCount64())) {
        ALOG(L"WebView2: the browser is not started again: it ended more than %d times within a minute", Restarts::kMost);
        return;
    }
    // Everything made by it goes, outside its own call.
    SetTimer(hwnd_, kBrowserTimer, 300, nullptr);
}

void Host::StartBrowser() {
    pixelsUnshared_ = false;
    if (!browserAsked_) browserAsked_ = GetTickCount64();
    // The Editor's browser is its own: one profile's windows all have the language and the card the first
    // of them was started with, which the settings may have changed since.
    const std::wstring profile = paths::UserDataDir() + (editor_ ? L"\\WebView2-Editor" : L"\\WebView2");
    // The browser's own words -- a date field's placeholders and its calendar, a time field's AM and
    // PM -- in the language the app is shown in, not in Windows' display language: an English
    // interface on a Chinese Windows otherwise shows a date field as "yyyy/mm/日". The browser takes
    // its language once, as it starts, so a language chosen in the settings reaches those words at
    // the app's next start.
    const ComPtr<CoreWebView2EnvironmentOptions> options = Microsoft::WRL::Make<CoreWebView2EnvironmentOptions>();
    if (options) {
        options->put_Language(i18n::Locale(i18n::Current()));
        // On the graphics card the previews are drawn on (gpu.h), which the page plays the wallpaper's
        // video on and lays them over it: the browser would take Windows' default card, whatever was
        // chosen for AnimeLogon, and every frame of the theme page keep both cards at work. It too takes
        // its card once, as it starts.
        const std::wstring card = gpu::BrowserArgument(gpu::ForThisPerson().Get());
        if (!card.empty()) options->put_AdditionalBrowserArguments(card.c_str());
    }
    const HRESULT hr = CreateCoreWebView2EnvironmentWithOptions(
        nullptr, profile.c_str(), options.Get(),
        Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(
            [this](HRESULT result, ICoreWebView2Environment *env) -> HRESULT {
                if (FAILED(result) || !env) {
                    ALOG(L"WebView2 environment failed: 0x%08X", (unsigned)result);
                    return S_OK;
                }
                env_ = env;
                // While the browser makes its view, which takes a moment, this thread has nothing to
                // do: the renderer gets ready for the first pictures meanwhile.
                PostMessageW(hwnd_, kWarm, 0, 0);
                return env_->CreateCoreWebView2Controller(
                    hwnd_, Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
                               [this](HRESULT result, ICoreWebView2Controller *controller) -> HRESULT {
                                   // The browser of the app's last start, still closing, holds the
                                   // profile and refuses a view in another language or on another card
                                   // than it was started with: it is gone in a moment.
                                   if ((result == HRESULT_FROM_WIN32(ERROR_INVALID_STATE) ||
                                        result == HRESULT_FROM_WIN32(ERROR_BUSY)) &&
                                       GetTickCount64() - browserAsked_ < kBrowserWaitMs) {
                                       env_.Reset();
                                       SetTimer(hwnd_, kBrowserTimer, 150, nullptr);
                                       return S_OK;
                                   }
                                   if (FAILED(result) || !controller) {
                                       ALOG(L"WebView2 controller failed: 0x%08X", (unsigned)result);
                                       return S_OK;
                                   }
                                   controller_ = controller;
                                   controller_->get_CoreWebView2(&view_);
                                   ComPtr<ICoreWebView2Settings> settings;
                                   if (SUCCEEDED(view_->get_Settings(&settings))) {
                                       settings->put_AreDefaultContextMenusEnabled(FALSE);
                                       settings->put_IsStatusBarEnabled(FALSE);
                                       settings->put_IsZoomControlEnabled(FALSE);
                                       ComPtr<ICoreWebView2Settings3> s3;
                                       if (SUCCEEDED(settings.As(&s3))) s3->put_AreBrowserAcceleratorKeysEnabled(FALSE);
                                       // The page's bar is the window's title bar: where its CSS
                                       // says `app-region: drag`, WebView2 drags the window,
                                       // maximises it on a double click and opens the system menu
                                       // on a right click, as a caption does.
                                       ComPtr<ICoreWebView2Settings9> s9;
                                       if (SUCCEEDED(settings.As(&s9))) s9->put_IsNonClientRegionSupportEnabled(TRUE);
                                       else ALOG(L"WebView2: no drag regions; the window moves only from the keyboard (Alt+Space, Win+arrows)");
                                   }
                                   PageBackground();
                                   // Media only: the page's own origin may play these files but
                                   // not read them.
                                   ComPtr<ICoreWebView2_3> view3;
                                   if (SUCCEEDED(view_.As(&view3)) &&
                                       FAILED(view3->SetVirtualHostNameToFolderMapping(
                                           kWallpaperHost, WallpapersDir().c_str(),
                                           COREWEBVIEW2_HOST_RESOURCE_ACCESS_KIND_DENY_CORS)))
                                       ALOG(L"WebView2: the wallpaper store cannot be mapped; videos show as stills");
                                   // Wallpaper Engine's folders likewise, for their previews and
                                   // videos before they are imported. Found once, here: a
                                   // mapping made after the page has loaded does not reach it.
                                   workshopFolders_ = workshop::Folders();
                                   for (size_t i = 0; view3 && i < workshopFolders_.size(); ++i)
                                       if (FAILED(view3->SetVirtualHostNameToFolderMapping(
                                               WorkshopHost(i).c_str(), workshopFolders_[i].path.c_str(),
                                               COREWEBVIEW2_HOST_RESOURCE_ACCESS_KIND_DENY_CORS)))
                                           ALOG(L"WebView2: %s cannot be mapped; its wallpapers show without previews",
                                                workshopFolders_[i].path.c_str());
                                   MapSteamFixture(view_.Get());
                                   EventRegistrationToken token{};
                                   view_->AddWebResourceRequestedFilter((std::wstring(kOrigin) + L"*").c_str(),
                                                                        COREWEBVIEW2_WEB_RESOURCE_CONTEXT_ALL);
                                   view_->add_WebResourceRequested(
                                       Callback<ICoreWebView2WebResourceRequestedEventHandler>(
                                           [this](ICoreWebView2 *, ICoreWebView2WebResourceRequestedEventArgs *args) {
                                               OnResource(args);
                                               return S_OK;
                                           })
                                           .Get(),
                                       &token);
                                   view_->add_WebMessageReceived(
                                       Callback<ICoreWebView2WebMessageReceivedEventHandler>(
                                           [this](ICoreWebView2 *, ICoreWebView2WebMessageReceivedEventArgs *args) {
                                               LPWSTR source = nullptr, text = nullptr;
                                               // Only the app's own page may ask for anything.
                                               if (SUCCEEDED(args->get_Source(&source)) && source &&
                                                   wcsncmp(source, kOrigin, wcslen(kOrigin)) == 0 &&
                                                   SUCCEEDED(args->get_WebMessageAsJson(&text)) && text) {
                                                   json::Value m;
                                                   // Answered from the window's message loop, not
                                                   // inside this event: while WebView2 is
                                                   // delivering it, ShellExecuteEx cannot start the
                                                   // elevated helper and shows an error box instead.
                                                   if (json::Parse(text, &m)) {
                                                       inbox_.push_back(std::move(m));
                                                       PostMessageW(hwnd_, kPageMessage, 0, 0);
                                                   }
                                               }
                                               CoTaskMemFree(source);
                                               CoTaskMemFree(text);
                                               return S_OK;
                                           })
                                           .Get(),
                                       &token);
                                   // A process of the browser's that ends by itself is written down. The one that runs the
                                   // page takes the page with it, which is loaded again: what it showed is kept here. So does
                                   // the browser itself, which is started again.
                                   view_->add_ProcessFailed(
                                       Callback<ICoreWebView2ProcessFailedEventHandler>(
                                           [this](ICoreWebView2 *, ICoreWebView2ProcessFailedEventArgs *args) {
                                               COREWEBVIEW2_PROCESS_FAILED_KIND kind{};
                                               COREWEBVIEW2_PROCESS_FAILED_REASON reason{};
                                               int code = 0;
                                               args->get_ProcessFailedKind(&kind);
                                               ComPtr<ICoreWebView2ProcessFailedEventArgs2> more;
                                               if (SUCCEEDED(args->QueryInterface(IID_PPV_ARGS(&more)))) {
                                                   more->get_Reason(&reason);
                                                   more->get_ExitCode(&code);
                                               }
                                               ALOG(L"WebView2: a process ended by itself: kind %d, reason %d, code 0x%08X", (int)kind, (int)reason, (unsigned)code);
                                               if (kind == COREWEBVIEW2_PROCESS_FAILED_KIND_RENDER_PROCESS_EXITED) PageEnded();
                                               if (kind == COREWEBVIEW2_PROCESS_FAILED_KIND_BROWSER_PROCESS_EXITED) BrowserEnded();
                                               return S_OK;
                                           })
                                           .Get(),
                                       &token);
                                   view_->add_NavigationStarting(
                                       Callback<ICoreWebView2NavigationStartingEventHandler>(
                                           [](ICoreWebView2 *, ICoreWebView2NavigationStartingEventArgs *args) {
                                               LPWSTR uri = nullptr;
                                               if (SUCCEEDED(args->get_Uri(&uri)) &&
                                                   (!uri || wcsncmp(uri, kOrigin, wcslen(kOrigin)) != 0))
                                                   args->put_Cancel(TRUE);
                                               CoTaskMemFree(uri);
                                               return S_OK;
                                           })
                                           .Get(),
                                       &token);
                                   view_->add_NewWindowRequested(
                                       Callback<ICoreWebView2NewWindowRequestedEventHandler>(
                                           [](ICoreWebView2 *, ICoreWebView2NewWindowRequestedEventArgs *args) {
                                               args->put_Handled(TRUE);
                                               return S_OK;
                                           })
                                           .Get(),
                                       &token);
                                   Fit();
                                   frame_.Raise();
                                   view_->Navigate((std::wstring(kOrigin) + (editor_ ? L"index.html?window=editor" : L"index.html")).c_str());
                                   return S_OK;
                               })
                               .Get());
            })
            .Get());
    if (FAILED(hr)) ALOG(L"WebView2 could not start: 0x%08X", (unsigned)hr);
}

// --- talking to the page -------------------------------------------------------------------

void Host::Send(const json::Writer &message) {
    if (view_) view_->PostWebMessageAsJson(message.text().c_str());
}

void Host::Snapshot(int seq) {
    const auto reply = [this, seq](bool ok) {
        json::Writer w;
        w.BeginObject().Member(L"type", L"snapshot").Member(L"seq", seq).Member(L"ok", ok).EndObject();
        Send(w);
    };
    snapshot_.clear();
    ComPtr<IStream> stream;
    if (!view_ || FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &stream))) return reply(false);
    const HRESULT hr = view_->CapturePreview(
        COREWEBVIEW2_CAPTURE_PREVIEW_IMAGE_FORMAT_PNG, stream.Get(),
        Callback<ICoreWebView2CapturePreviewCompletedHandler>([this, stream, reply](HRESULT result) -> HRESULT {
            STATSTG stat{};
            HGLOBAL global = nullptr;
            if (SUCCEEDED(result) && SUCCEEDED(stream->Stat(&stat, STATFLAG_NONAME)) &&
                SUCCEEDED(GetHGlobalFromStream(stream.Get(), &global)) && stat.cbSize.QuadPart > 0 &&
                stat.cbSize.QuadPart <= GlobalSize(global)) {
                if (const auto *data = static_cast<const uint8_t *>(GlobalLock(global))) {
                    snapshot_.assign(data, data + (size_t)stat.cbSize.QuadPart);
                    GlobalUnlock(global);
                }
            }
            if (snapshot_.empty()) ALOG(L"WebView2: the window could not be captured for the eyedropper: 0x%08X", (unsigned)result);
            reply(!snapshot_.empty());
            return S_OK;
        }).Get());
    if (FAILED(hr)) {
        ALOG(L"WebView2: CapturePreview failed: 0x%08X", (unsigned)hr);
        reply(false);
    }
}

void Host::SendState() {
    named_ = library_.NamedFiles();
    namedKnown_ = true;
    json::Writer w;
    w.BeginObject().Member(L"type", L"state").Member(L"shown", shown_).Member(L"clock", ClockNow(library_.settings().clock));
    w.Key(L"library").BeginObject();
    library_.WriteLibrary(w);
    // The themes a project may be made of, which the library's menus offer.
    w.Key(L"forProjects").BeginArray();
    {
        const steam_workshop::Records records = steam_workshop::LoadRecords(steam_workshop::RecordsPath());
        for (const ThemeEntry &e : library_.themes())
            if (ForProject(e.id, records)) w.String(e.id);
    }
    w.EndArray();
    w.EndObject();
    w.Key(L"open");
    library_.WriteOpen(w);
    w.EndObject();
    Send(w);
    SendProject();
}

// Answered at once, since the icon waits for the answer; what it asks for is done from the
// message loop.
bool Host::OnAsked(const COPYDATASTRUCT &cd) {
    if (cd.dwData == kAskReread && cd.cbData == 0) {
        PostMessageW(hwnd_, kReread, 0, 0);
        return true;
    }
    if (cd.dwData == kAskEdit || cd.dwData == kAskShow) {
        // Each only of the window it is for: projects are made in the Editor, everything else is the other's.
        if ((cd.dwData == kAskEdit) != editor_ || cd.cbData % sizeof(wchar_t) || cd.cbData > 160 * sizeof(wchar_t) || (cd.cbData && !cd.lpData))
            return false;
        const std::wstring what(static_cast<const wchar_t *>(cd.lpData), cd.cbData / sizeof(wchar_t));
        if (editor_ ? !what.empty() && !IsPlainId(what) : !IsShowTarget(what)) return false;
        reveal_ = what;
        PostMessageW(hwnd_, kReveal, 0, 0);
        return true;
    }
    if (cd.dwData == kAskOpen && !editor_) {
        // A path, as main.cpp sends it: whole characters, no longer than Windows allows, no NUL.
        if (!cd.cbData || !cd.lpData || cd.cbData % sizeof(wchar_t) || cd.cbData > 32767 * sizeof(wchar_t) ||
            opening_.size() >= kMaxOpening)
            return false;
        std::wstring path(static_cast<const wchar_t *>(cd.lpData), cd.cbData / sizeof(wchar_t));
        if (path.find(L'\0') != std::wstring::npos) return false;
        opening_.push_back(std::move(path));
        openAsked_ = true;
        PostMessageW(hwnd_, kOpen, 0, 0);
        return true;
    }
    return false;
}

// Comes forward, and has the page show what the icon asked for once it is there to.
void Host::Reveal() {
    if (IsIconic(hwnd_)) ShowWindow(hwnd_, SW_RESTORE);
    SetForegroundWindow(hwnd_);
    if (!ready_ || reveal_.empty()) return;
    const std::wstring what = std::exchange(reveal_, L"");
    // A theme made a moment ago in the other window may not have been read here yet.
    if (editor_ && !library_.Entry(what)) Reread();
    if (editor_ && !library_.Entry(what)) return;
    if (editor_) return Edit(what);
    // Nor one the Editor built.
    if (what.rfind(L"theme:", 0) == 0 && !library_.Entry(what.substr(6))) Reread();
    json::Writer w;
    w.BeginObject().Member(L"type", L"show").Member(L"what", what).EndObject();
    Send(w);
}

void Host::Edit(const std::wstring &id) {
    json::Writer w;
    w.BeginObject().Member(L"type", L"edit").Member(L"theme", id).EndObject();
    Send(w);
}

// settings.ini changed under the window (the icon put another theme on the logon screen).
void Host::Reread() {
    library_.Reload();
    FollowCard();
    // Another language, chosen in the other window.
    if (const i18n::Lang lang = i18n::Preferred(); lang != i18n::Current()) {
        i18n::Use(lang);
        if (ready_) SendEnvironment();
    }
    Reshow();
    // The library's Workshop items name the themes installed from them, which may have been given
    // another name, and so another id, in the Editor.
    if (!steamShown_.empty()) SendSteamItems();
}

void Host::Reshow() {
    if (!ready_) return;
    const bool open = !library_.open().empty();
    if (open) RenderPreview();
    SendState();
    if (open) SendPreview(0);
}

void Host::SendEnvironment() {
    json::Writer w;
    w.BeginObject().Member(L"type", L"environment");
    // A sandbox (paths.h) stands for an installed AnimeLogon that is on, whatever this machine has.
    const bool sandbox = !paths::Sandbox().empty();
    w.Member(L"on", sandbox || machine::IsOn()).Member(L"installed", sandbox || !machine::InstallDir().empty());
    // Installed without being switched on (Steam's install script): the page shows only its setup
    // wizard until the person has switched AnimeLogon on there.
    w.Member(L"setupPending", !sandbox && machine::SetupPending());
    // Other programs that draw the logon screen, which switching AnimeLogon on switches off.
    w.Key(L"others").BeginArray();
    if (!sandbox)
        for (const others::Program &p : others::Installed())
            w.BeginObject().Member(L"name", p.name).Member(L"on", p.on).EndObject();
    w.EndArray();
    w.Member(L"version", L"" ANIMELOGON_VERSION);
    // Whether a newer version is out, and whether a link to it answered (updates.h); the page opens
    // the links by name, through "link".
    {
        const bool on = updates::Enabled();
        const wchar_t *state = !on ? L"off"
                             : update_.outcome == updates::Outcome::Current ? L"current"
                             : update_.outcome == updates::Outcome::Newer   ? L"newer"
                             : update_.outcome == updates::Outcome::Failed  ? L"failed"
                                                                            : L"checking";
        w.Key(L"update").BeginObject().Member(L"state", state).Member(L"version", update_.version)
            .Member(L"host", update_.host).Member(L"link", !update_.download.empty()).EndObject();
    }
    // Whether the Feed page is locked, and whether this window may open it without asking (host_feed.cpp).
    w.Member(L"feedLocked", FeedLocked()).Member(L"elevated", FeedElevated());
    // Whether this build takes scenes: the import of a scene and the settings that only scenes use
    // are shown when it does.
    w.Member(L"scenes", staging::kTakesScenes);
    // Whether this build takes web wallpapers: Wallpaper Engine's are offered with its videos when it does.
    w.Member(L"web", staging::kTakesWeb);
    // Whether the machine has a battery, and which of the frame rate rows is in force now: energy
    // saver's, the battery's or mains power's. Sent again whenever the power changes.
    {
        const data::Battery b = data::ReadBattery();
        w.Member(L"battery", b.state != data::BatteryState::None);
        w.Member(L"power", b.saver ? L"saver" : b.state == data::BatteryState::Discharging ? L"battery" : L"mains");
        // The previews' moving panels keep to the components' cap for it, as the logon screen does.
        onBattery_ = b.state == data::BatteryState::Discharging;
        energySaver_ = b.saver;
        live_.SetPower(onBattery_, energySaver_);
    }
    // The language the page is shown in, and the one its language list shows as chosen: the person's,
    // else the installer's for the machine (the one in use), else none, for following Windows.
    w.Member(L"lang", i18n::Tag(i18n::Current()))
        .Member(L"langChoice", i18n::ShownChoice(i18n::UserChoice(), i18n::MachineChoice()));
    // Who the sign-in screen would greet, for the lock-screen preview.
    w.Member(L"user", AccountName()).Member(L"accountPicture", !AccountPicture().empty());
    // Where the themes are (library.h), and whether that is a drive of its own that is not there just
    // now: the logon screen then shows the default wallpaper, and the page says why.
    {
        std::wstring why;
        const bool away = library::Elsewhere() && !library::Verify(&why);
        if (away) ALOG(L"library: %s", why.c_str());
        w.Key(L"library").BeginObject().Member(L"dir", library::Dir()).Member(L"away", away).EndObject();
    }
    // Whether there are Wallpaper Engine wallpapers to offer; the page asks for them when it shows them.
    w.Member(L"wallpaperEngine", !workshopFolders_.empty());
    // The Steam edition, with the Steam Workshop: the discover page and the Workshop's themes.
    w.Member(L"steam", steam_ != nullptr);
    // What the Editor offers to begin with, each with its picture at example/<id>.jpg.
    static const std::vector<examples::Example> kExamples = examples::Installed(examples::Dir());
    w.Key(L"examples").BeginArray();
    for (const examples::Example &e : kExamples) w.BeginObject().Member(L"id", e.id).Member(L"photographer", e.photographer).EndObject();
    w.EndArray();
    // The file types each kind of import takes, which the page lists where it asks for the kind.
    w.Key(L"importable").BeginObject();
    Extensions(w, L"video", importable::kVideos);
    Extensions(w, L"picture", importable::kPictures);
    Extensions(w, L"scene", importable::kScenes);
    Extensions(w, L"package", importable::kPackages);
    Extensions(w, L"component", importable::kComponents);
    w.EndObject();
    // Each display by the name Windows has for it and where it is beside the main one, which tell
    // two displays apart where their names do not (traymenu.h).
    w.Key(L"monitors").BeginArray();
    for (size_t n = 0; n < monitors_.size(); ++n) {
        const MonitorInfo &m = monitors_[n];
        w.BeginObject().Member(L"key", m.key).Member(L"name", DisplayName(m, n)).Member(L"model", m.name);
        w.Member(L"place", PlaceName(PlaceOf(m, monitors_)));
        w.Member(L"left", (int)m.rect.left).Member(L"top", (int)m.rect.top);
        w.Member(L"width", (int)(m.rect.right - m.rect.left)).Member(L"height", (int)(m.rect.bottom - m.rect.top));
        w.Member(L"primary", m.primary).EndObject();
    }
    w.EndArray();
    w.Key(L"fonts").BeginArray();
    for (const fonts::Family &f : fonts::MachineFamilies())
        w.BeginObject().Member(L"name", f.name).Member(L"stored", f.stored).EndObject();
    w.EndArray();
    // The graphics cards `render_gpu` may name (gpu.h), and the one automatic gives this person now:
    // its name, and what Windows' graphics settings ask for AnimeLogon (`none` when they leave it to
    // Windows, and the main display's card is taken).
    w.Key(L"gpus").BeginArray();
    for (const gpu::Card &c : gpu::Cards()) w.BeginObject().Member(L"id", c.id).Member(L"name", c.name).EndObject();
    w.EndArray();
    {
        const gpu::Preference preference = gpu::WindowsPreference(HKEY_CURRENT_USER);
        const Microsoft::WRL::ComPtr<IDXGIAdapter1> card = gpu::Pick(L"", preference);
        w.Member(L"gpuAuto", gpu::NameOf(card.Get())).Member(L"gpuWindows", gpu::ToString(preference));
    }
    w.Key(L"devices").BeginArray();
    for (const devices::Output &d : devices::ListOutputs())
        w.BeginObject().Member(L"id", d.id).Member(L"name", d.name).EndObject();
    w.EndArray();
    w.EndObject();
    Send(w);
}

void Host::SendPreview(int seq) {
    json::Writer w;
    w.BeginObject().Member(L"type", L"preview").Key(L"rev").Int(previewRev_).Key(L"seq").Int(seq);
    w.Member(L"width", (int)drawnW_).Member(L"height", (int)drawnH_).Member(L"layer", previewLayer_).Member(L"animated", previewAnimated_);
    // Drawn smaller than the page asked, for a live edit (RenderPreview): only this picture is.
    w.Member(L"reduced", drawnW_ < previewW_);
    // The panels left out of the picture, for the page to draw from frames (livepanels.h).
    w.Key(L"moving").BeginArray();
    for (const std::wstring &part : previewMoving_) w.String(part);
    w.EndArray();
    w.Key(L"bounds").BeginArray();
    for (const Bound &b : bounds_) {
        w.BeginObject().Member(L"instance", b.instance).Member(L"key", b.key).Member(L"screen", (int)b.screen);
        w.Member(L"left", (double)b.rect.left).Member(L"top", (double)b.rect.top);
        w.Member(L"right", (double)b.rect.right).Member(L"bottom", (double)b.rect.bottom);
        if (b.holds) {
            w.Key(L"hold").BeginArray();
            for (float x : b.holdX) w.Number(x);
            for (float y : b.holdY) w.Number(y);
            w.EndArray();
            w.Member(L"em", (double)b.em);
            w.Key(L"around").BeginArray();
            for (float v : {b.around.left, b.around.top, b.around.right, b.around.bottom}) w.Number(v);
            w.EndArray();
        }
        // A turned panel: its box as if it were not turned, and how far it is turned about its middle;
        // left, top, right and bottom are then all it covers.
        // A tilted one, the same of it drawn flat, and how that is seen.
        if (b.rotate != 0.0f || b.tilt) {
            w.Key(L"frame").BeginArray().Number(b.frame.left).Number(b.frame.top).Number(b.frame.right).Number(b.frame.bottom).EndArray();
            w.Member(L"rotate", (double)b.rotate);
            WriteTilt(w, b.tilt);
        }
        // Where its reflection is: from where, which way along the edge and out from it, how long and how far
        // out, and how it lies (tilt.h Lie).
        if (b.mirrored) {
            const SkinView::Bound::Mirrored &m = *b.mirrored;
            w.Key(L"mirror").BeginArray();
            for (const double v : {m.from.x, m.from.y, m.along.x, m.along.y, m.outward.x, m.outward.y, m.length, m.across, m.lie.s, m.lie.b, m.lie.c}) w.Number(v);
            w.EndArray();
        }
        w.EndObject();
    }
    w.EndArray();
    // The components' glass, in the picture's pixels: drawn by the page where the picture is a layer
    // over a wallpaper it plays, and over the wallpaper under a component it moves (Canvas.tsx).
    w.Key(L"glass").BeginArray();
    for (const Glass &g : glasses_) WriteGlass(w, g);
    w.EndArray();
    // The components that blend with what is under them, and how (CSS's mix-blend-mode): the page blends one
    // it moves itself.
    w.Key(L"blends").BeginObject();
    std::set<std::wstring> blending;
    for (const Bound &b : bounds_)
        if (b.blend != skin::Blend::Normal && blending.insert(b.instance).second) w.Member(b.instance, skin::CssName(b.blend));
    w.EndObject();
    // What covers the components it draws itself, the glass included (Covers).
    WriteCovers(w, previewCovers_);
    WriteLevels(w, previewDivision_, library_.open().empty() ? theme::Theme{} : library_.Edited(library_.open()));
    // Several only when spanning: the displays, in the picture's pixels.
    w.Key(L"screens").BeginArray();
    for (const Screen &s : screens_) {
        w.BeginObject().Member(L"left", (int)s.rect.left).Member(L"top", (int)s.rect.top);
        w.Member(L"right", (int)s.rect.right).Member(L"bottom", (int)s.rect.bottom).Member(L"components", s.components);
        w.EndObject();
    }
    w.EndArray().EndObject();
    Send(w);
}

void Host::Toast(const std::wstring &text) {
    json::Writer w;
    w.BeginObject().Member(L"type", L"toast").Member(L"text", text).EndObject();
    Send(w);
}

void Host::Toast(const std::wstring &text, const std::wstring &label, const wchar_t *op) {
    json::Writer w;
    w.BeginObject().Member(L"type", L"toast").Member(L"text", text);
    w.Key(L"action").BeginObject().Member(L"label", label).Member(L"op", op).EndObject();
    w.EndObject();
    Send(w);
}

void Host::Problem(const std::wstring &text, const std::wstring &title) {
    json::Writer w;
    w.BeginObject().Member(L"type", L"problem").Member(L"text", text).Member(L"title", title).EndObject();
    Send(w);
}

void Host::Busy(const std::wstring &label, int percent, bool cancellable) {
    json::Writer w;
    w.BeginObject().Member(L"type", L"busy");
    if (label.empty()) w.Key(L"label").Null();
    else w.Member(L"label", label).Member(L"percent", percent).Member(L"cancellable", cancellable);
    w.EndObject();
    Send(w);
}

bool Host::FollowCard(bool displays) {
    LUID display = cardDisplay_;
    if (displays) gpu::MainDisplayAdapter(&display);
    const bool same = display.LowPart == cardDisplay_.LowPart && display.HighPart == cardDisplay_.HighPart;
    if (same && library_.settings().render.gpu == card_) return false;
    card_ = library_.settings().render.gpu;
    cardDisplay_ = display;
    ChooseCardAgain();
    scenePreviews_.clear();
    stage_.Rest();
    lock_.reset();
    lockKey_.clear();
    return true;
}

bool Host::Save() {
    if (library_.Save()) {
        saveFailed_ = false;
        FollowCard();
        return true;
    }
    switch (library_.refusal()) {
    case Library::Refusal::Unreadable: Problem(i18n::Tr("msg.settings_unreadable")); break;
    case Library::Refusal::TooLarge: Problem(i18n::Tr("msg.settings_too_large")); break;
    case Library::Refusal::None:
        if (!saveFailed_) Problem(i18n::Tr("msg.save_failed"));
        saveFailed_ = true;
        return false;
    }
    // Refused, the edit was undone: the page shows the settings as they are again.
    Reshow();
    return false;
}

// A live edit (a slider or a key still moving something) is drawn no wider than this: a large
// window's picture takes several times as long to draw and encode, and would trail the control.
// The page scales it to the stage; the full size is drawn once the gesture ends.
constexpr UINT kLiveWidth = 1280;

void Host::RenderPreview(bool live) {
    bounds_.clear();
    glasses_.clear();
    previewCovers_.clear();
    previewBytes_.clear();
    previewDivision_ = {};
    screens_.clear();
    previewLayer_ = previewAnimated_ = false;
    drawnW_ = previewW_;
    drawnH_ = previewH_;
    if (live && drawnW_ > kLiveWidth) {
        drawnH_ = std::max(16u, (UINT)std::lround((double)previewH_ * kLiveWidth / previewW_));
        drawnW_ = kLiveWidth;
    }
    previewMoving_.clear();
    if (library_.open().empty() || drawnW_ < 16 || drawnH_ < 16) return;
    theme::Theme t = library_.Edited(library_.open());
    // A video wallpaper plays in the page itself, under the components drawn here.
    scenegraph::Document sceneDoc;
    // So does a scene's or a plugin's, drawn by its own program (SceneFrame).
    previewAnimated_ = ProjectAnimated(library_.open());
    previewDivision_ = Divided(library_.open(), t);
    // So does one that is divided for the components to lie in (StillFrame).
    previewLayer_ = previewDivision_.any() || previewAnimated_ || library_.LoadScene(library_.open(),&sceneDoc) || IsPlugin(library_, t.wallpaper) || IsWeb(library_, t.wallpaper) ||
                    (previewMotion_ && IsVideo(library_, t.wallpaper));
    screens_ = Wall(drawnW_, drawnH_);
    // While the page may move things, the panels that hold a spectrum or move on their own are left
    // out of the picture and the page draws them from frames, as the logon screen draws them
    // (livepanels.h); and over a wallpaper the page plays, those that blend with it; and whatever lies
    // over any of them. Not on a wall of displays, where one component can be drawn on several of them.
    if (screens_.empty() && library_.settings().components) previewMoving_ = live_.Panels(t, previewMotion_, previewLayer_, &previewDivision_);
    Picture p;
    // The stage: a <picture> with none chosen shows the sample picture.
    for (size_t level = 0; level <= previewDivision_.cuts.size(); ++level) {
        previewBytes_.emplace_back();
        bool any = level == 0;
        for (size_t n = 0; n < t.components.size(); ++n) any = any || (t.components[n].visible && previewDivision_.LevelOf(n) == level);
        // Each level has the components the page is told are there (WriteLevels), by the division drawn here.
        if (any && pictures_.Theme(t, drawnW_, drawnH_, previewLayer_ ? Draw::ComponentsOnly : Draw::Everything, &p, &bounds_, &screens_, L"", nullptr,
                                   library_.open(), &previewMoving_, &glasses_, true, previewDivision_.any() ? &level : nullptr,
                                   &previewDivision_))
            previewBytes_.back() = previewLayer_ ? Png(p) : Bmp(p);
    }
    // As large as the stage, whatever this picture is reduced to: the page keeps them from one to the next.
    if (library_.settings().components) previewCovers_ = Covers(library_.open(), t, previewW_, previewH_, true);
    ++previewRev_;
}

std::vector<std::wstring> Host::LivePanelsAsked(const std::wstring &id, const theme::Theme &t, const std::wstring &query) const {
    const bool moving = Param(query, L"moving") == L"1", blending = Param(query, L"blending") == L"1";
    if (!moving && !blending) return {};
    const Division division = Divided(id, t);
    return live_.Panels(t, moving, blending, &division);
}

Division Host::Divided(const std::wstring &id, const theme::Theme &t) const {
    if (!library_.settings().components) return {};
    // With nothing under the lowest layer yet, divided as if there were: one more component under every layer, which
    // the pieces count as their `over` does, then back to the components there are.
    if (addingUnder_ && id == library_.open() && !t.layers.empty() && t.layers.front().over == 0) {
        theme::Theme under = t;
        for (theme::Layer &l : under.layers) ++l.over;
        Division d = DivisionOf(library_, id, under);
        for (Division::Cut &c : d.cuts) c.over = c.over ? c.over - 1 : 0;
        return d;
    }
    return DivisionOf(library_, id, t);
}

std::map<std::wstring, std::wstring> Host::Covers(const std::wstring &themeId, const theme::Theme &t, UINT width, UINT height, bool wall) {
    std::map<std::wstring, std::wstring> covers;
    if (t.layers.empty()) return covers;
    const std::wstring size = Format(L".png?w=%u&h=%u%s&k=", width, height, wall ? L"&wall=1" : L"") + Pictures::CoverKey(t);
    for (const auto &[instance, lowest] : pictures_.Covered(t))
        covers[instance] = L"cover/" + themeId + L"/" + std::to_wstring(lowest) + size;
    return covers;
}

void Host::Edited(bool ok, bool live, int seq) {
    // The page's controls show the state, so it goes before the picture, which takes longer.
    if (!ok || !live) {
        // Only once settings.ini says so: a refused save names the pictures it did before.
        // What a project no longer names is not the library's to lose: the project may take it back.
        if (ok && Save() && (!projects_.open() || library_.open() != projects_.id())) MovePictures();
        SendState();
    }
    if (ok) RenderPreview(live);
    SendPreview(seq);
}

void Host::Shape(const std::wstring &themeId, UINT width, UINT *height) const {
    // The display the theme is on in per-monitor mode, otherwise the main one.
    const MonitorInfo *shown = nullptr;
    for (const MonitorInfo &m : monitors_) {
        if (!shown && m.primary) shown = &m;
        const auto it = library_.settings().screens.find(m.key);
        if (library_.settings().monitorMode == MonitorMode::PerMonitor && it != library_.settings().screens.end() &&
            it->second == themeId) {
            shown = &m;
            break;
        }
    }
    *height = PictureHeight(library_.settings(), monitors_, shown, width);
}

std::wstring Host::SceneKey(const std::wstring &id, UINT *width, UINT *height, bool lock, bool audio, const WallpaperInfo **plugin,
                            std::wstring *family) {
    const std::wstring signature = library_.Edited(id).wallpaper;
    const WallpaperInfo *plugged = nullptr;
    bool web = false;
    for (const WallpaperInfo &w : library_.wallpapers()) {
        if (w.id == signature && w.kind == WallpaperKind::Plugin) plugged = &w;
        if (w.id == signature && w.kind == WallpaperKind::Web) web = true;
    }
    if (plugin) *plugin = plugged;
    // A plugin's program draws at one of a few widths, which the page scales to its own: one that
    // loads its whole room is not started again for every size the window passes through. So do a
    // web wallpaper's page and a scene's renderer.
    if (*width) {
        static constexpr UINT kWidths[] = {640, 960, 1280, 1600, 1920, 2560};
        UINT drawn = kWidths[std::size(kWidths) - 1];
        for (UINT w : kWidths)
            if (w >= *width) { drawn = w; break; }
        // In fours, so that the page's sizes of one shape, a pixel apart in height, come out the same.
        *height = std::max<UINT>(16, 4 * (UINT)std::lround((double)*height * drawn / *width / 4));
        *width = drawn;
    }
    // Only a plugin's program has a sign-in screen to show; it and a web wallpaper's page have sound to
    // play, and one that plays it is a preview of its own.
    lock = lock && plugged;
    audio = audio && (lock || web);
    const std::wstring before = id + (plugged ? L"/plugin/" : web ? L"/web/" : L"/"), after = std::wstring(lock ? L"/lock" : L"") + (audio ? L"/audio" : L"");
    if (family) *family = plugged || web ? before + L"*" + after : std::wstring();
    return before + std::to_wstring(*width) + L"x" + std::to_wstring(*height) + after;
}

void Host::LetGoAside::operator()(scene::Preview *preview) const {
    if (!preview) return;
    // The preview has a graphics device of its own, which nothing else uses once it is let go; its video's
    // Media Foundation objects are free-threaded, let go in the multithreaded apartment.
    try {
        std::thread([preview] {
            const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            delete preview;
            if (SUCCEEDED(com)) CoUninitialize();
        }).detach();
        return;
    } catch (const std::system_error &) {
        // No thread to be had: it is waited for here.
    }
    delete preview;
}

bool Host::SceneFrame(const std::wstring &id, UINT width, UINT height, const std::wstring &query, std::vector<uint8_t> *bytes,
                     std::wstring *bounds, std::wstring *headers, size_t *pictureBytes) {
    if (width < 16 || height < 16 || height > 2400) return false;
    const double time = wcstod(Param(query, L"t").c_str(), nullptr) / 1000;
    if (!std::isfinite(time) || time < 0 || time > 86400) return false;
    const bool motion = Param(query, L"motion") == L"1";
    const bool audio = Param(query, L"audio") == L"1";
    const auto signature=library_.Edited(id).wallpaper;
    const WallpaperInfo *plugged = nullptr;
    const UINT asked = width;
    std::wstring family;
    const auto key = SceneKey(id, &width, &height, Param(query, L"for") == L"lock", audio, &plugged, &family);
    // The open project's, whose picture has become a scene: the one being edited, not one of the library's.
    if (ProjectAnimated(id)) {
        *bounds = L"[]";
        return ProjectFrame(width, height, query, time, motion, bytes, headers, pictureBytes);
    }
    // The page was resized from the size `was` says: a plugin's program or a web wallpaper's page goes on as
    // it is, rather than starting again from nothing at this size, as long as the preview keeps its shape.
    if (const std::wstring was = Param(query, L"was"); !family.empty() && !was.empty() && !scenePreviews_.count(key)) {
        // "width,height", the height 0 where the page left it to the theme's shape.
        wchar_t *end = nullptr;
        const unsigned long w0 = wcstoul(was.c_str(), &end, 10), h0 = *end == L',' ? wcstoul(end + 1, nullptr, 10) : 0;
        UINT wasWidth = w0 ? (UINT)std::min<unsigned long>(w0, 3840) : 960, wasHeight = (UINT)std::min<unsigned long>(h0, 2400);
        if (!wasHeight) Shape(id, wasWidth, &wasHeight);
        const auto it = scenePreviews_.find(SceneKey(id, &wasWidth, &wasHeight, Param(query, L"for") == L"lock", audio));
        if (it != scenePreviews_.end() && it->second.family == family && it->second.width && it->second.height &&
            std::abs((double)it->second.height / it->second.width - (double)height / width) <= 0.01) {
            auto moved = scenePreviews_.extract(it);
            moved.key() = key;
            scenePreviews_.insert(std::move(moved));
        }
    }
    if (!scenePreviews_.count(key) && scenePreviews_.size() >= 2) {
        auto oldest=scenePreviews_.begin();
        for (auto it=scenePreviews_.begin();it!=scenePreviews_.end();++it) if (it->second.used < oldest->second.used) oldest=it;
        scenePreviews_.erase(oldest);
    }
    auto &entry=scenePreviews_[key]; entry.used=GetTickCount64();
    // It draws at the size it was started at; the page scales its frames to its own.
    if (!family.empty()) {
        entry.family = family;
        if (entry.width && entry.height) width = entry.width, height = entry.height;
    }
    std::wstring why;
    *pictureBytes = 0;
    // A picture with layers by themselves; and a plugin's still, where its engine is not to be started (still=1).
    if (const Division d = Divided(id, library_.Edited(id)); d.any() && !d.scene && (!d.plugin || Param(query, L"still") == L"1"))
        return StillFrame(id, width, height, query, &entry, bytes, headers);
    if (plugged)
        return PluginFrame(id, *plugged, width, height, asked, query, audio && EndsWith(key, L"/audio"), &entry, bytes, bounds,
                           headers, pictureBytes);
    for (const WallpaperInfo &w : library_.wallpapers())
        if (w.id == signature && w.kind == WallpaperKind::Web)
            return WebFrame(id, w, width, height, query, audio && EndsWith(key, L"/audio"), &entry, bytes, bounds, headers, pictureBytes);
    *pictureBytes = 0;
    if (entry.signature != signature) {
        if (!library_.stores().Store().LoadWallpaper(signature,&entry.wallpaper,nullptr) || entry.wallpaper.kind != WallpaperKind::Scene) return false;
        entry.plugin.reset();
        entry.preview.reset(new scene::Preview()); entry.signature=signature; entry.sent=false;
        // Its renderer's process is made aside: what the page asks meanwhile is answered, and the page's
        // still stays until the renderer has drawn.
        const ULONGLONG opening = GetTickCount64();
        entry.failed=!entry.preview->Open(entry.wallpaper,width,height,library_.settings().OverridesFor(id).wallpaperValues,&why,false,
                                          library_.settings().render.quality, scene::PiecesFor((int)width, (int)height, scene::kMaxPieces), true);
        if (entry.failed) ALOG(L"preview: scene %s could not start (%s)",signature.c_str(),why.c_str());
        else if (entry.preview->Arriving()) {
            entry.opened = opening;
            ALOG(L"preview: scene %s starts at %ux%u (%llu ms on this thread)", signature.c_str(), width, height, GetTickCount64() - opening);
        }
        scenegraph::Document document;
        entry.hears = library_.LoadScene(id, &document) && scenegraph::ReadsSound(document);
    }
    const auto &wallpaper=entry.wallpaper;
    const bool tooSlow = wallpaper.sceneFps == 0 && library_.settings().render.quality == RenderQuality::Auto;
    if (entry.failed || tooSlow || wallpaper.sceneLegacy || entry.preview->Still()) {
        if (StillFrame(id, width, height, query, &entry, bytes, headers)) return true;
        Picture still; const auto look=library_.Edited(id);
        if (pictures_.Wallpaper(wallpaper.id,look.fit,width,height,&still,id,look.focus,ParamSize(query, L"h", 0, 2400) == 0 ? Wall(width, height) : std::vector<Screen>())) *bytes=Bmp(still);
        *pictureBytes = bytes->size();
        return !bytes->empty();
    }
    return ScenePicture(id, query, time, motion, &entry, bytes, bounds, headers, pictureBytes);
}

namespace {

// The primary display's DPI, scaled to a preview `height` pixels high of it: what a plugin's program
// lays its own drawing out by.
unsigned PreviewDpi(const std::vector<MonitorInfo> &monitors, UINT height) {
    for (const MonitorInfo &m : monitors) {
        const LONG h = m.rect.bottom - m.rect.top;
        UINT x = 96, y = 96;
        if (!m.primary || h <= 0) continue;
        if (FAILED(GetDpiForMonitor(m.handle, MDT_EFFECTIVE_DPI, &x, &y))) y = 96;
        return std::max(24u, (unsigned)std::lround((double)y * height / h));
    }
    return std::max(24u, (unsigned)std::lround(96.0 * height / 1080));
}

// Up to `most` comma-separated whole numbers from `text`, each held within -1 and 10000, as the page
// writes them; how many there were.
int Numbers(const std::wstring &text, int *out, int most) {
    int n = 0;
    const wchar_t *p = text.c_str();
    while (n < most && *p) {
        wchar_t *end = nullptr;
        const long v = wcstol(p, &end, 10);
        if (end == p) break;
        out[n++] = (int)std::clamp<long>(v, -1, 10000);
        p = end;
        if (*p != L',') break;
        ++p;
    }
    return n;
}

// A length in ten-thousandths of `whole` pixels, in pixels.
int Part(int tenThousandths, UINT whole) { return (int)((int64_t)tenThousandths * whole / 10000); }

// SharedFrame's: the body is JSON saying where in the shared memory the frame is.
constexpr const wchar_t *kSharedFrame = L"X-Scene-Shared: 1";

// The header a request for a picture carries when the page takes a large body through shared memory
// (Host::ShareMemory), and how large a body goes so: below it, a response's body passes quickly enough.
constexpr const wchar_t *kShareBodyHeader = L"X-Share-Body";
constexpr size_t kSharedBodyBytes = 1u << 20;
// A body made here and copied into that memory is copied here when it is smaller than this, about a millisecond's
// copy, and handed to the page at once; a larger one on a thread of its own, handed over once this thread is free.
constexpr size_t kCopiedHereBytes = 4u << 20;

}  // namespace

bool Host::PluginFrame(const std::wstring &id, const WallpaperInfo &w, UINT width, UINT height, UINT asked, const std::wstring &query,
                       bool audio, SceneEntry *entry, std::vector<uint8_t> *bytes, std::wstring *bounds, std::wstring *headers,
                       size_t *pictureBytes) {
    *pictureBytes = 0;
    // Started again for another version of the plugin, which installs over the same wallpaper, and
    // not at all while it is turned off (settings.h `disabled_plugins`): its still shows then.
    const auto &off = library_.settings().disabledPlugins;
    const bool disabled = std::find(off.begin(), off.end(), w.id) != off.end();
    const std::wstring signature = w.id + L"|" + w.pluginVersion + (disabled ? L"|off" : L"");
    const skin::Values &given = library_.settings().OverridesFor(id).wallpaperValues;
    std::wstring why;
    if (entry->signature != signature) {
        const ULONGLONG used = entry->used;
        const std::wstring family = entry->family;
        *entry = SceneEntry{};
        entry->used = used;
        entry->family = family;
        entry->width = width;
        entry->height = height;
        entry->signature = signature;
        entry->wallpaper = w;
        entry->given = given;
        entry->plugin = std::make_unique<plugin::Preview>();
        if (disabled) {
            why = L"it is turned off";
            entry->failed = true;
        } else if (!library_.LoadPlugin(id, &entry->manifest)) {
            why = L"its plugin.xml cannot be read";
            entry->failed = true;
        } else {
            const std::wstring log = paths::UserDataDir() + L"\\plugin-" + w.id + L"-preview.log";
            entry->failed = !entry->plugin->Open(w, (int)width, (int)height, PreviewDpi(monitors_, height),
                                                 plugin::EngineValues(entry->manifest, given, nullptr, plugin::LibraryFilePath), log,
                                                 audio, &why);
        }
        if (entry->failed) ALOG(L"preview: plugin %s %s could not start (%s)", w.id.c_str(), w.pluginVersion.c_str(), why.c_str());
        else ALOG(L"preview: plugin %s %s draws %ux%u%s", w.id.c_str(), w.pluginVersion.c_str(), width, height, audio ? L" with sound" : L"");
    } else if (!entry->failed && entry->given != given) {
        entry->given = given;
        entry->plugin->SetValues(plugin::EngineValues(entry->manifest, given, nullptr, plugin::LibraryFilePath));
    }
    // Where the theme puts its parts, which the page moves them by; unchanged, nothing is written.
    // One slot per instance, in the order the program reports where it drew them (below).
    const std::vector<pluginipc::Part> slots = plugin::EngineParts(entry->manifest, given, (int)width, (int)height);
    if (!entry->failed) entry->plugin->SetParts(slots);
    // What the page shows: the lock screen, or the sign-in screen with its stand-in controls where the
    // page drew them (pluginipc.h kMock* in order, "x,y,w,h" apart by "_", in ten-thousandths of the
    // frame); and the pointer over it ("x,y,down", x -1 when it is outside).
    const bool credential = Param(query, L"phase") == L"credential";
    const std::wstring mock = credential ? Param(query, L"mock") : std::wstring();
    if (!entry->failed && (credential != entry->credential || mock != entry->mock)) {
        if (credential != entry->credential)
            ALOG(L"preview: plugin %s shows the %s", w.id.c_str(), credential ? L"sign-in screen" : L"lock screen");
        entry->credential = credential;
        entry->mock = mock;
        pluginipc::Rect rects[pluginipc::kMockSlots]{};
        uint32_t count = 0;
        for (size_t at = 0; count < pluginipc::kMockSlots && at < mock.size(); ++count) {
            size_t end = mock.find(L'_', at);
            if (end == std::wstring::npos) end = mock.size();
            int v[4] = {};
            if (Numbers(mock.substr(at, end - at), v, 4) == 4 && v[0] >= 0 && v[1] >= 0 && v[2] > 0 && v[3] > 0)
                rects[count] = {Part(v[0], width), Part(v[1], height), Part(v[2], width), Part(v[3], height)};
            at = end + 1;
        }
        entry->plugin->SetPhase(credential ? pluginipc::Phase::Credential : pluginipc::Phase::Lock, rects, count);
    }
    const std::wstring point = Param(query, L"point");
    if (!entry->failed && !point.empty() && point != entry->point) {
        entry->point = point;
        int v[3] = {-1, -1, 0};
        Numbers(point, v, 3);
        const bool in = v[0] >= 0 && v[1] >= 0;
        entry->plugin->Point(in ? Part(v[0], width) : -1, in ? Part(v[1], height) : -1, v[2] != 0);
    }
    // Its music, when heard, falls silent while another program makes sound, as on the logon screen
    // (previewyield.h, pluginipc.h Command::soundLevel); its voice goes on (Command::voiceLevel).
    if (!entry->failed && audio && library_.settings().audio.musicYields) {
        previewYield_.Want();
        entry->plugin->SetSoundLevel(previewYield_.Level());
    }
    if (!entry->failed && entry->plugin->Failed(&why)) {
        entry->failed = true;
        ALOG(L"preview: plugin %s stopped (%s)", w.id.c_str(), why.c_str());
    }
    // What the logon screen shows when the program cannot draw: the theme's still. On the sign-in
    // screen, the page's sketch alone, as Windows' own screen would show without the program.
    if (entry->failed) {
        if (credential) return false;
        // In its pieces, where components lie between its layers.
        if (StillFrame(id, width, height, query, entry, bytes, headers)) return true;
        Picture still;
        const theme::Theme look = library_.Edited(id);
        if (pictures_.Wallpaper(w.id, look.fit, width, height, &still, id, look.focus)) *bytes = Bmp(still);
        *pictureBytes = bytes->size();
        return !bytes->empty();
    }
    // A frame drawn before the program was told what the page now shows is not shown in its place.
    bool fresh = false;
    const plugin::Layers *f = entry->plugin->Frame(&fresh, &why);
    if (!f || !f->current || f->back.empty()) return false;
    // Where the program drew the theme's parts, in the page's pixels, for it to mark and move them as
    // a scene's layers: the wallpaper's, by the instance in each slot -- a part held more than once
    // has a slot for each, and the page selects and moves them by instance.
    {
        json::Writer b;
        b.BeginArray();
        const double k = f->width > 0 && asked > 0 ? (double)asked / f->width : 1.0;
        for (size_t i = 0; i < slots.size() && i < pluginipc::kPartSlots; ++i) {
            const pluginipc::Rect &r = f->drawn[i];
            if (r.w <= 0 || r.h <= 0) continue;
            const std::wstring instance = FromUtf8(std::string(slots[i].id, strnlen(slots[i].id, sizeof(slots[i].id))));
            b.BeginObject().Member(L"instance", L"wallpaper").Member(L"key", instance).Member(L"screen", 0);
            b.Member(L"left", r.x * k).Member(L"top", r.y * k).Member(L"right", (r.x + r.w) * k).Member(L"bottom", (r.y + r.h) * k);
            b.EndObject();
        }
        b.EndArray();
        *bounds = b.text();
    }
    // The page asks more often than the program draws: a frame already sent is not sent again, and
    // the page asks again shortly (X-Scene-Same, with nothing else).
    if (!fresh && entry->sent) {
        *headers = kSameFrame;
        return true;
    }
    entry->sent = true;
    // Its memory is the program's own until the next call, and is read before this returns.
    if (SharedFrame(id, query, std::shared_ptr<const plugin::Layers>(std::shared_ptr<void>(), f), credential, entry, headers)) {
        *bytes = std::exchange(frameAside_, {}).make();
        return true;
    }
    const UINT fw = (UINT)f->width, fh = (UINT)f->height;
    const auto box = [&](const RECT &r) {
        return Format(L"%.5f,%.5f,%.5f,%.5f", (double)r.left / fw, (double)r.top / fh, (double)r.right / fw, (double)r.bottom / fh);
    };
    if (credential) {
        // The characters over nothing, cut to where they are, for the page to lay over its sketch.
        const RECT r = Visible(f->back.data(), fw, fh);
        *bytes = AlphaBmp(f->back.data(), fw, fh, r);
        *headers = L"X-Scene-Box: " + box(r);
        return true;
    }
    // The characters again, alone, for the page to lay over the components: as dark as the theme's
    // brightness makes the frame under them, and not blurred (presenter.cpp). After the frame in the
    // same response, so that the two are always of one frame.
    std::vector<uint8_t> front;
    RECT r{};
    if (!f->front.empty()) {
        r = Visible(f->front.data(), fw, fh);
        front = AlphaBmp(f->front.data(), fw, fh, r);
        const size_t at = sizeof(BITMAPFILEHEADER) + sizeof(BITMAPV5HEADER);
        if (front.size() > at) ApplyBrightness(front.data() + at, (front.size() - at) / 4, 4, library_.Edited(id).brightness);
    }
    // The frame as a canonical bitmap, its header put before the pixels as they were read back,
    // copied once: at the lock screen preview's size each frame is fifteen megabytes.
    uint8_t header[bitmap::kHeaderBytes];
    if (!bitmap::MakeHeader(f->width, f->height, header)) return false;
    bytes->clear();
    bytes->reserve(sizeof(header) + f->back.size() + front.size());
    bytes->insert(bytes->end(), header, header + sizeof(header));
    bytes->insert(bytes->end(), f->back.begin(), f->back.end());
    *pictureBytes = bytes->size();
    if (!front.empty()) {
        *headers = Format(L"X-Scene-Front: %zu ", bytes->size()) + box(r);
        bytes->insert(bytes->end(), front.begin(), front.end());
    }
    return true;
}

bool Host::WebFrame(const std::wstring &id, const WallpaperInfo &w, UINT width, UINT height, const std::wstring &query, bool audio,
                    SceneEntry *entry, std::vector<uint8_t> *bytes, std::wstring *bounds, std::wstring *headers,
                    size_t *pictureBytes) {
    *pictureBytes = 0;
    *bounds = L"[]";
    // Started again for another version of the wallpaper, which installs over the same id.
    const std::wstring signature = w.id + L"|" + w.sha256;
    const skin::Values &given = library_.settings().OverridesFor(id).wallpaperValues;
    std::wstring why;
    if (entry->signature != signature) {
        const ULONGLONG used = entry->used;
        const std::wstring family = entry->family;
        *entry = SceneEntry{};
        entry->used = used;
        entry->family = family;
        entry->width = width;
        entry->height = height;
        entry->signature = signature;
        entry->wallpaper = w;
        entry->given = given;
        entry->web = std::make_unique<WebPreview>();
        // Laid out as on the main display, at the preview's size; a small preview of a large display,
        // which would be laid out below half a pixel to a CSS pixel and could not start (web::Host::Start),
        // as on a display of half the preview's size in CSS pixels.
        const float scale = std::max(0.5f, (float)PreviewDpi(monitors_, height) / 96.0f);
        if (!library_.LoadWeb(id, &entry->webDocument)) {
            why = L"its settings.xml cannot be read";
            entry->failed = true;
        } else {
            entry->failed = !entry->web->Open(w, entry->webDocument, given, (int)width, (int)height, scale, &why);
        }
        if (entry->failed) ALOG(L"preview: web wallpaper %s could not start (%s)", w.id.c_str(), why.c_str());
        else ALOG(L"preview: web wallpaper %s starts at %ux%u", w.id.c_str(), width, height);
    } else if (!entry->failed && entry->given != given) {
        entry->given = given;
        // Other files than web.exe was handed: it starts again with them, from the next frame asked for.
        if (!entry->web->SetValues(given)) {
            entry->signature.clear();
            *headers = kSameFrame;
            return true;
        }
    }
    // The pointer over the frame, "x,y,down" in ten-thousandths of it, x -1 outside it: what the page
    // passes on of it, which the lock-screen preview does.
    const std::wstring point = Param(query, L"point");
    if (!entry->failed && !point.empty() && point != entry->point) {
        entry->point = point;
        int v[3] = {-1, -1, 0};
        Numbers(point, v, 3);
        const bool in = v[0] >= 0 && v[1] >= 0;
        entry->web->Point(in ? v[0] / 10000.0f : -1.0f, in ? v[1] / 10000.0f : -1.0f, v[2] != 0);
    }
    if (!entry->failed && entry->web->Failed(&why)) {
        entry->failed = true;
        ALOG(L"preview: web wallpaper %s stopped (%s)", w.id.c_str(), why.c_str());
    }
    // Looked at again: a page paused while nobody looked (WM_TIMER) goes on.
    if (!entry->failed) entry->web->SetPaused(false);
    // A page that listens to what plays hears what this computer plays, as the spectra in the
    // previews do and as the logon screen gives it what it hears.
    if (!entry->failed && entry->web->Listens()) {
        float rate = 0.0f;
        if (!live_.Channels(web::kHearingSamples, &heardLeft_, &heardRight_, &rate)) heardLeft_.clear(), heardRight_.clear();
        entry->web->Listen(heardLeft_.data(), heardRight_.data(), heardLeft_.size(), rate);
    }
    // What plays, for its media listeners: in the lock-screen preview (`for=lock`) as the logon
    // screen tells it, while the settings' Media switch is on; not given in the theme page's.
    if (!entry->failed) {
        data::Picture cover;
        bool read = true;
        const bool lock = Param(query, L"for") == L"lock" && library_.settings().media;
        const data::Media media = lock ? previewMedia_.Get(true, &read, &cover) : data::Media{};
        FILETIME utc{};
        GetSystemTimeAsFileTime(&utc);
        entry->web->SetMedia(playing_.Json(lock, media, cover, (uint64_t)utc.dwHighDateTime << 32 | utc.dwLowDateTime));
    }
    // Its sound, when the theme's music is the wallpaper's own: at the theme's music volume under the
    // settings' volumes, whether or not the logon screen's sound is on, which the preview's own switch
    // stands in for. Once the lock-screen preview has been woken (`woke`) it stops, as the logon
    // screen's fades out over the wake and the page ends.
    if (audio) {
        const music::Music m = library_.Music(id);
        AudioSettings heard = library_.settings().audio;
        heard.enabled = true;
        const bool woke = Param(query, L"woke") == L"1";
        float gain = !entry->failed && !woke && m.source == music::Source::Video ? MusicGain(heard, m.volume) : 0.0f;
        // Silent while another program makes sound, as the logon screen's is (previewyield.h).
        if (gain > 0.0f && heard.musicYields) {
            previewYield_.Want();
            gain *= previewYield_.Level();
        }
        if (!entry->web->Hear(gain, &why) && !entry->unheard) {
            entry->unheard = true;
            ALOG(L"preview: web wallpaper %s cannot be heard (%s)", w.id.c_str(), why.c_str());
        }
    }
    // What the logon screen shows when the page cannot draw: the theme's still.
    if (entry->failed) {
        Picture still;
        const theme::Theme look = library_.Edited(id);
        if (pictures_.Wallpaper(w.id, look.fit, width, height, &still, id, look.focus)) *bytes = Bmp(still);
        *pictureBytes = bytes->size();
        return !bytes->empty();
    }
    // Until the page has drawn, and between its frames, the page asks again shortly; the still shows.
    bool fresh = false;
    const auto taken = std::make_shared<plugin::Layers>();
    plugin::Layers &frame = *taken;
    if (!entry->web->Pixels(&frame.back, &frame.width, &frame.height, &fresh, &why) || !fresh) {
        bytes->clear();
        *headers = kSameFrame;
        return true;
    }
    // Where the page takes clicks, for the lock-screen preview to give it those there and wake elsewhere.
    std::wstring regionsHeader;
    const std::vector<float> regions = entry->web->Regions();
    if (!regions.empty()) {
        std::wstring list;
        for (size_t i = 0; i + 3 < regions.size(); i += 4)
            list += (list.empty() ? L"" : L",") + Format(L"[%.5f,%.5f,%.5f,%.5f]", regions[i], regions[i + 1], regions[i + 2], regions[i + 3]);
        regionsHeader = L"X-Web-Regions: [" + list + L"]";
    }
    // Through memory shared with the page, as a plugin's frames go (SharedFrame says why): a frame of a
    // large window's lock-screen preview is some fifteen megabytes, which a resource response and a
    // bitmap's decoding would take several frames' time over.
    if (SharedFrame(id, query, taken, false, entry, headers)) {
        if (!regionsHeader.empty()) *headers += L"\r\n" + regionsHeader;
        return true;
    }
    *bytes = bitmap::Build(frame.width, frame.height, frame.back.data(), frame.back.size());
    *pictureBytes = bytes->size();
    *headers = regionsHeader;
    return true;
}

// Tens of megabytes a second do not go well through a resource response, whose stream WebView2
// reads at a fraction of that rate (a 2560 x 1440 frame and its front took about 70 ms), and a
// bitmap is then decoded again on the page's side. So a plugin's frames, a web wallpaper's and a
// scene's go through memory the page shares, made once for the entry and handed to the page with a
// token; the response only says where in it the frame is, and the page puts the pixels on a canvas as
// they are. It holds the frame's pixels and after them its front's (a plugin's characters) or a scene's pieces, which
// the page lays its components between (media.tsx ScenePiece). The page
// reads it while it handles the response and asks for the next frame only after, and this writes into
// it only while answering one.
// What is put there is made of the frame on a thread of its own (framepixels.h), from which the answer comes: at the
// size of a display it takes some ten milliseconds, sixty times a second, which the window and the components'
// pictures would wait for.
bool Host::SharedFrame(const std::wstring &id, const std::wstring &query, const std::shared_ptr<const plugin::Layers> &f, bool credential, SceneEntry *entry,
                       std::wstring *headers, bool looked) {
    if (entry->unshared || f->width <= 0 || f->height <= 0) return false;
    const theme::Theme t = library_.Edited(id);
    FrameLook look;
    look.brightness = t.brightness;
    look.blur = t.blur;
    if (ParamSize(query, L"h", 0, 2400) == 0) look.wall = Wall((UINT)f->width, (UINT)f->height);
    look.has = looked;
    look.characters = credential;
    // A plugin's picture comes whole, and with it how far each of its layers covers it.
    if (!credential && !f->cover[0].empty()) look.coverings = Divided(id, t).Coverings();
    const size_t wanted = FrameRoom(*f, look);
    // Pieces grow and shrink as what is in them moves: in steps, so that this is seldom.
    if (entry->shared.size < wanted && !SharePixels(wanted, (size_t)f->width * f->height * 4, &entry->shared)) {
        entry->unshared = true;
        return false;
    }
    if (!entry->pace || !entry->pace->Of((UINT)f->width, (UINT)f->height)) entry->pace = std::make_shared<Pace>(L"the wallpaper of " + id);
    frameAside_.pace = entry->pace;
    frameAside_.width = (UINT)f->width, frameAside_.height = (UINT)f->height;
    frameAside_.memory = entry->shared;
    frameAside_.make = [f, look = std::move(look), at = entry->shared.at, token = entry->shared.token] {
        const std::string said = LayFrame(*f, look, token, at);
        return std::vector<uint8_t>(said.begin(), said.end());
    };
    *headers = kSharedFrame;
    return true;
}

bool Host::SharePixels(size_t size, size_t step, SharedBody *out) {
    if (pixelsUnshared_ || !env_ || !view_) return false;
    size = (size + step - 1) / step * step;
    ComPtr<ICoreWebView2Environment12> env;
    ComPtr<ICoreWebView2_17> view;
    SharedBody made;
    made.token = ++sharedTokens_;
    made.size = size;
    const std::wstring said = Format(L"{\"sceneFrames\":%d}", made.token);
    if (FAILED(env_.As(&env)) || FAILED(view_.As(&view)) || FAILED(env->CreateSharedBuffer(size, &made.buffer)) ||
        FAILED(made.buffer->get_Buffer(&made.at)) || !made.at ||
        FAILED(view->PostSharedBufferToScript(made.buffer.Get(), COREWEBVIEW2_SHARED_BUFFER_ACCESS_READ_ONLY, said.c_str()))) {
        pixelsUnshared_ = true;
        ALOG(L"preview: memory cannot be shared with the page -- frames go as bitmaps");
        return false;
    }
    *out = std::move(made);
    return true;
}

bool Host::StillFrame(const std::wstring &id, UINT width, UINT height, const std::wstring &query, SceneEntry *entry, std::vector<uint8_t> *bytes,
                      std::wstring *headers) {
    const theme::Theme t = library_.Edited(id);
    const Division division = Divided(id, t);
    if (!division.any()) return false;
    entry->still = true;
    const std::shared_ptr<const Parts> parts =
        pictures_.PlacedParts(t, id, division, width, height, ParamSize(query, L"h", 0, 2400) == 0 ? Wall(width, height) : std::vector<Screen>());
    if (!parts) return false;
    // The page has it: each change of a component asks for it again.
    if (entry->stillSent == parts && entry->shared.at && Param(query, L"fresh") != L"1") {
        const std::string same = "{\"same\":true}";
        bytes->assign(same.begin(), same.end());
        *headers = kSharedFrame;
        return true;
    }
    const auto given = std::make_shared<plugin::Layers>();
    plugin::Layers &f = *given;
    f.width = (int)width;
    f.height = (int)height;
    f.back = parts->back.bgra;
    for (const Picture &p : parts->pieces) {
        scene::PiecePixels piece;
        // Light alone has no cover to be seen by.
        Picture seen = p;
        for (size_t i = 0; i < seen.bgra.size(); i += 4) seen.bgra[i + 3] = *std::max_element(&seen.bgra[i], &seen.bgra[i] + 4);
        piece.area = Visible(seen.bgra.data(), width, height);
        const size_t row = (size_t)(piece.area.right - piece.area.left) * 4;
        for (LONG y = piece.area.top; y < piece.area.bottom; ++y) {
            const uint8_t *from = &p.bgra[((size_t)y * width + piece.area.left) * 4];
            piece.bgra.insert(piece.bgra.end(), from, from + row);
        }
        f.pieces.push_back(std::move(piece));
    }
    if (!SharedFrame(id, query, given, false, entry, headers, true)) return false;
    entry->stillSent = parts;
    return true;
}

bool Host::SceneInputs(const std::wstring &id, double time, SceneEntry *entry, scene::Inputs *input) {
    // What plays is read anew after a while in which nothing asked; until it is known, the scene goes on
    // with what was known before, and one that has drawn nothing yet waits for it.
    bool known = false;
    data::Snapshot snapshot;
    snapshot.media = previewMedia_.Get(library_.settings().media, &known);
    if (known) entry->media = snapshot.media;
    else if (entry->sent) snapshot.media = entry->media;
    else return false;
    snapshot.battery = data::ReadBattery();
    FILETIME utc{};
    GetSystemTimeAsFileTime(&utc);
    scene::SetData(&input->data, snapshot, ((uint64_t)utc.dwHighDateTime << 32) | utc.dwLowDateTime);
    input->data.time = time;
    const theme::Theme t = library_.Edited(id);
    input->framing = {t.fit, t.focus};
    input->pieces = Divided(id, t).Layers();
    return true;
}

bool Host::ScenePicture(const std::wstring &id, const std::wstring &query, double time, bool motion, SceneEntry *entry,
                        std::vector<uint8_t> *bytes, std::wstring *bounds, std::wstring *headers, size_t *pictureBytes) {
    entry->still = !motion;
    entry->preview->SetValues(library_.settings().OverridesFor(id).wallpaperValues);
    scene::Inputs input;
    if (!SceneInputs(id, time, entry, &input)) {
        *headers = kSameFrame;
        return true;
    }
    // A picture of the whole wall holds what the scene places by the display on its displays.
    if (ParamSize(query, L"h", 0, 2400) == 0) input.framing.displays = WallAreas();
    if (entry->hears && motion) SceneSound(entry, time, false, &input.data);
    std::wstring why;
    bool fresh = false;
    const std::shared_ptr<const plugin::Layers> f = entry->preview->Newest(input, motion, &fresh, &why);
    // Said once it has drawn: a renderer whose process was made but stopped at once says only that it stopped.
    if (entry->opened && f) {
        ALOG(L"preview: scene %s's renderer runs, its first frame %llu ms after it was asked for", entry->wallpaper.id.c_str(),
             GetTickCount64() - entry->opened);
        entry->opened = 0;
    }
    if (!f) {
        if (entry->preview->Failed(&why)) {
            entry->failed = true;
            ALOG(L"preview: scene %s stopped (%s)", entry->wallpaper.id.c_str(), why.c_str());
            return false;
        }
        // Starting: the page asks again shortly, its still showing meanwhile.
        *headers = kSameFrame;
        return true;
    }
    // One sent already is sent again only to a page that asks for a single picture and has it whole.
    if (!fresh && entry->sent && (motion || !f->current)) {
        *headers = kSameFrame;
        return true;
    }
    entry->sent = true;
    // A scene has no parts to drag: its settings are all the user changes.
    *bounds = L"[]";
    if (!SharedFrame(id, query, f, false, entry, headers)) {
        *bytes = WholeBitmap(*f);
        *pictureBytes = bytes->size();
    }
    // A single picture drawn before the change it was asked for after: the next is on its way.
    if (!motion && !f->current) *headers += (headers->empty() ? L"" : L"\r\n") + std::wstring(kMoreFrames);
    return true;
}

data::Snapshot Host::LockData(bool *ready) {
    lockAsked_ = GetTickCount64();
    data::Snapshot s;
    unsigned known = data::kBatteryPart | data::kMediaPart | data::kCoverPart | data::kKeyboardPart | data::kPicturePart;
    s.battery = data::ReadBattery();
    bool mediaRead = true;
    s.media = previewMedia_.Get(library_.settings().media, &mediaRead, &s.cover);
    // The keyboard as typing in this window would find it: Caps Lock, and its input language (the
    // logon screen reads that of the box the password is typed into).
    s.keyboard.caps = (GetKeyState(VK_CAPITAL) & 1) ? 1 : 0;
    wchar_t language[LOCALE_NAME_MAX_LENGTH] = L"";
    if (const HKL layout = GetKeyboardLayout(0);
        layout && LCIDToLocaleName(MAKELCID(LOWORD((UINT_PTR)layout), SORT_DEFAULT), language, ARRAYSIZE(language), 0) > 0)
        s.keyboard.language = language;
    // The person's own account picture, as their lock screen has it (user.picture), read again when
    // its file changes.
    const userpictures::Stamp stamp = userpictures::AccountPicture();
    if (!(stamp == accountStamp_)) {
        accountStamp_ = stamp;
        accountPicture_ = userpictures::ReadAccountPicture(stamp, nullptr);
    }
    s.picture = accountPicture_;
    // The machine's counters, when Windows started and the network, as the theme reads them, once
    // each has been read: the first processor reading needs a second one to compare with.
    if (machineFeed_) {
        machineFeed_->Read(&s.machine, &s.network);
        if (readsMachine_ && s.machine.cpu >= 0.0f) machineKnown_ |= data::kMachinePart;
        if ((readsMachine_ || readsBoot_) && s.machine.bootAt) machineKnown_ |= data::kBootPart;
        if (readsNetwork_ && machineFeed_->NetworkRead()) machineKnown_ |= data::kNetworkPart;
        known |= machineKnown_;
    }
    if (ready) {
        unsigned wanted = 0;
        if (readsMachine_) wanted |= data::kMachinePart | data::kBootPart;
        if (readsBoot_) wanted |= data::kBootPart;
        if (readsNetwork_) wanted |= data::kNetworkPart;
        *ready = mediaRead && (machineKnown_ & wanted) == wanted;
    }
    // The rest -- the volume, the brightness and the wallpaper's music, a picture of a slider; the
    // notifications, the calendar and focus -- as the samples have them (host.h).
    FILETIME utc{};
    GetSystemTimeAsFileTime(&utc);
    return LockSnapshot(s, known, (uint64_t)utc.dwHighDateTime << 32 | utc.dwLowDateTime);
}

void Host::LockReads(bool machine, bool network, bool boot) {
    if (machineFeed_ && machine == readsMachine_ && network == readsNetwork_ && boot == readsBoot_) return;
    // A feed only ever adds to what it reads: one that reads something else starts again.
    machineFeed_.reset();
    machineKnown_ = 0;
    readsMachine_ = machine, readsNetwork_ = network, readsBoot_ = boot;
    if (!machine && !network && !boot) return;
    machineFeed_ = std::make_unique<MachineFeed>();
    machineFeed_->Want(machine, network, boot);
}

LockSession *Host::LockFor(const std::wstring &id, const std::wstring &query) {
    if (!library_.Entry(id) || !library_.settings().components || !library_.settings().componentInput) return nullptr;
    const UINT w = ParamSize(query, L"w", 960, 3840);
    UINT h = ParamSize(query, L"h", 0, 3840);
    const bool shaped = h == 0;
    if (shaped) Shape(id, w, &h);
    const std::wstring key = id + L"|" + std::to_wstring(w) + L"x" + std::to_wstring(h) + (shaped ? L"|wall|" : L"|one|") + Param(query, L"r");
    const ULONGLONG now = GetTickCount64();
    if (!lock_ || key != lockKey_) {
        lock_.reset();
        lockKey_.clear();
        // Each visible placement of a component that takes input, with the values it takes, as the
        // logon screen sets it up; the others stay pictures.
        std::vector<LivePlacement> placements;
        for (const theme::Instance &i : library_.Edited(id).components) {
            skin::Skin skin;
            if (!i.visible || !library_.LoadSkin(i.ref, &skin) || !skin.format2 || !TakesInput(*skin.format2)) continue;
            skin::Values values;
            for (const auto &[k, v] : i.sets)
                if (skin::Accepts(skin, k, v)) values[k] = v;
            LivePlacement placed;
            placed.instance = i.id;
            placed.component = i.ref;
            placed.drawing = std::make_shared<const alc::Instance>(skin.format2, values,
                                                                   skin.folder.empty() ? nullptr : alc::FolderImages(skin.folder));
            if (placed.drawing->reads().store && !skin.folder.empty()) placed.store = feedCache_.ForFolder(skin.folder);
            placements.push_back(std::move(placed));
        }
        auto session = std::make_unique<LockSession>();
        if (!session->Open(std::move(placements), w, h, shaped ? Wall(w, h) : std::vector<Screen>(), library_.settings().clock,
                           UserFormat(), AccountName()))
            return nullptr;
        lock_ = std::move(session);
        lockKey_ = key;
        lockDataAt_ = 0;
    }
    lockUsed_ = now;
    if (now - lockDataAt_ >= 500) {
        lockDataAt_ = now;
        lock_->SetData(LockData(nullptr));
    }
    lock_->SetRates([this](alc::Paused paused) {
        return ComponentFrameRateNow(library_.settings().render, onBattery_, energySaver_, paused);
    });
    return lock_.get();
}

void Host::LockInput(const json::Value &m) {
    const std::wstring id = m[L"theme"].Str(), kind = m[L"kind"].Str();
    LockSession *session = LockFor(id, m[L"query"].Str());
    LockSession::Answer a;
    if (!session) {
        // Nothing takes input: a press or a key wakes the screen.
        a.wake = kind == L"down" || kind == L"key";
    } else if (kind == L"key") {
        a = session->Key((unsigned)m[L"vk"].Num());
    } else {
        using Input = LockSession::Input;
        const Input input = kind == L"down"    ? Input::Down
                            : kind == L"up"    ? Input::Up
                            : kind == L"wheel" ? Input::Wheel
                            : kind == L"leave" ? Input::Leave
                            : kind == L"cancel" ? Input::Cancel
                                               : Input::Move;
        const std::wstring device = m[L"device"].Str();
        a = session->Pointer(input,
                             device == L"pen" ? LockSession::Device::Pen : device == L"touch" ? LockSession::Device::Touch : LockSession::Device::Mouse,
                             (float)(m[L"x"].Num() * session->width()), (float)(m[L"y"].Num() * session->height()), (int)m[L"wheel"].Num());
    }
    json::Writer w;
    w.BeginObject().Member(L"type", L"lockInput").Member(L"seq", m[L"seq"].Num()).Member(L"wake", a.wake);
    w.Member(L"took", a.took).EndObject();
    Send(w);
}

void Host::OnResource(ICoreWebView2WebResourceRequestedEventArgs *args) {
    ComPtr<ICoreWebView2WebResourceRequest> request;
    LPWSTR raw = nullptr;
    if (FAILED(args->get_Request(&request)) || FAILED(request->get_Uri(&raw)) || !raw) return;
    std::wstring uri = raw;
    CoTaskMemFree(raw);
    if (uri.compare(0, wcslen(kOrigin), kOrigin) != 0) return;
    std::wstring path = uri.substr(wcslen(kOrigin)), query;
    const size_t q = path.find(L'?');
    if (q != std::wstring::npos) {
        query = path.substr(q + 1);
        path.resize(q);
    }

    // The page asks for a large picture to come through shared memory (ShareBody) with this header.
    const auto shareable = [&request] {
        ComPtr<ICoreWebView2HttpRequestHeaders> asked;
        BOOL there = FALSE;
        return SUCCEEDED(request->get_Headers(&asked)) && SUCCEEDED(asked->Contains(kShareBodyHeader, &there)) && there;
    };
    std::vector<uint8_t> body;
    std::wstring streamed;  // a file sent as it is read, rather than read into `body` first
    std::function<std::vector<uint8_t>()> later;  // makes the body on a thread of its own instead (AnswerLater)
    size_t laterBytes = 0;                         // and how large it will be, when that is known
    std::function<std::vector<uint8_t>()> drawLater;  // a picture of a theme to be drawn aside (DrawLater)
    std::wstring drawKey;                             // and which picture it is
    const Picture *bmp = nullptr;                  // a picture to go as a BMP file, made once it is known how (below)
    std::wstring type;
    std::wstring sceneBounds;
    std::wstring sceneHeaders;  // a plugin's frame's own (PluginFrame)
    std::wstring partBox;  // X-Part-Box: where a lone panel is, in fractions of the picture
    std::wstring glassHeader;  // X-Part-Glass: the glass of a picture of components over nothing (GlassHeader)
    std::wstring liveHeaders;  // a live component's (lock/<theme>/live/...)
    bool liveSame = false;     // and it is as it was last sent: 204
    Picture p;
    if (WebFile(path, &body, &type)) {
        // One of the page's own files. The page itself goes out in the language chosen, so that
        // its first paint is in it (app/web/src/i18n.ts reads data-lang).
        if (type.rfind(L"text/html", 0) == 0) {
            std::string html(body.begin(), body.end());
            const std::string from = "<html lang=\"zh-CN\">";
            const size_t at = html.find(from);
            if (at != std::string::npos) {
                const i18n::Lang lang = i18n::Current();
                html.replace(at, from.size(), "<html lang=\"" + ToUtf8(i18n::Locale(lang)) + "\" data-lang=\"" + ToUtf8(i18n::Tag(lang)) + "\">");
                body.assign(html.begin(), html.end());
            }
        }
    } else if (path.rfind(L"scene/",0) == 0 && EndsWith(path,L".bmp") && !IsIconic(hwnd_)) {
        const auto id=path.substr(6,path.size()-10);
        if (library_.Entry(id)) {
            const UINT width=ParamSize(query,L"w",960,3840); UINT height=ParamSize(query,L"h",0,2400);
            const bool shaped = height == 0;
            if (shaped) Shape(id,width,&height);
            int frameW = 0, frameH = 0;
            size_t picture = 0;
            if (SceneFrame(id, width, height, query, &body, &sceneBounds, &sceneHeaders, &picture) && picture <= body.size() &&
                bitmap::ReadSize(body.data(), picture, picture, &frameW, &frameH)) {
                // At the theme's brightness and blur, as the logon screen draws the scene, each display
                // of a wall on its own; the frame's own size is the one its header gives.
                const theme::Theme t = library_.Edited(id);
                uint8_t *pixels = body.data() + bitmap::kHeaderBytes;
                ApplyBrightness(pixels, (size_t)frameW * frameH, 4, t.brightness);
                BlurWallpaper(pixels, (UINT)frameW, (UINT)frameH, t.blur,
                              shaped ? Wall((UINT)frameW, (UINT)frameH) : std::vector<Screen>());
            }
        }
        type = sceneHeaders.rfind(kSharedFrame, 0) == 0 ? L"application/json" : L"image/bmp";
    } else if (path == L"places" || path == L"places/near") {
        // A <place> control's search as the person types, and the place typed coordinates are at
        // (placesearch.h), named in the interface language.
        std::string text;
        if (PlacesAnswer(places::List::Installed(), path, query, i18n::Tag(i18n::Current()), &text)) body.assign(text.begin(), text.end());
        type = L"application/json";
    } else if (path == L"preview") {
        // preview?r=&level=: of the components on that level, where the wallpaper is divided.
        if (const size_t level = (size_t)wcstoul(Param(query, L"level").c_str(), nullptr, 10); level < previewBytes_.size()) body = previewBytes_[level];
        type = previewLayer_ ? L"image/png" : L"image/bmp";
    } else if (path == L"snapshot") {
        // Handed over once: the page keeps what it fetched, and the memory goes with it.
        body.swap(snapshot_);
        snapshot_.clear();
        type = L"image/png";
    } else if (path.rfind(L"lift/", 0) == 0) {
        // A component lifted out of the open theme's picture, so that a drag on the page can move
        // its pixels at once (app/web/src/preview.ts):
        //   lift/without/<instance>  the picture as the stage shows it, without that component
        //   lift/only/<instance>     the component alone over nothing
        //   lift/below/<instance>    the picture with only the components drawn under it
        //   lift/above/<instance>    the components drawn over it, alone over nothing
        // The page lays them over each other -- the component between the two last where others are
        // drawn over it -- until the drag ends and the picture is drawn again.
        const std::wstring rest = path.substr(5);
        const size_t slash = rest.find(L'/');
        const std::wstring what = slash == std::wstring::npos ? L"" : rest.substr(0, slash);
        const std::wstring id = slash == std::wstring::npos ? L"" : rest.substr(slash + 1);
        const bool alone = what == L"only" || what == L"above";
        const bool layer = alone || previewLayer_;
        const bool known = what == L"without" || what == L"only" || what == L"below" || what == L"above";
        if (known && !library_.open().empty() && previewW_ >= 16 && previewH_ >= 16) {
            theme::Theme t = library_.Edited(library_.open());
            size_t at = t.components.size();
            for (size_t n = 0; n < t.components.size(); ++n)
                if (t.components[n].id == id && t.components[n].visible) at = n;
            for (size_t n = 0; n < t.components.size(); ++n) {
                const bool kept = what == L"only" ? n == at : what == L"without" ? n != at : what == L"below" ? n < at : n > at;
                if (!kept) t.components[n].visible = false;
            }
            const std::vector<Screen> wall = Wall(previewW_, previewH_);
            // Where the wallpaper is divided, of those on its level: the others stay as they are.
            const Division division = Divided(library_.open(), t);
            const size_t level = division.LevelOf(at);
            // The component itself whole: the page covers it where it moves to (cover/, below).
            if (what == L"only" && !division.any()) t.layers.clear();
            // As the stage shows it: without the panels the page draws moving (RenderPreview).
            if (at < t.components.size() &&
                pictures_.Theme(t, previewW_, previewH_, layer ? Draw::ComponentsOnly : Draw::Everything, &p, nullptr, &wall,
                                L"", nullptr, library_.open(), what == L"only" ? nullptr : &previewMoving_, nullptr, true, division.any() ? &level : nullptr)) {
                if (layer) body = Png(p);
                else bmp = &p;
            }
        }
        type = layer ? L"image/png" : L"image/bmp";
    } else if (path.rfind(L"component/", 0) == 0) {
        // The component library's pictures of a component:
        //   component/<id>.bmp?w=       it alone with its samples on a display w wide (16:9), cut to
        //                               what it draws, its transparency kept
        //   component/<id>/layer.png?w=&h=  it alone over nothing where it places itself on a display
        //                               that size: the theme page's stage, before it is added
        //   component/<id>/preview.bmp  the picture its author gave (<meta preview>)
        const std::wstring rest = path.substr(10);
        const size_t slash = rest.find(L'/');
        const std::wstring id = slash == std::wstring::npos ? (EndsWith(rest, L".bmp") ? rest.substr(0, rest.size() - 4) : L"")
                                                            : rest.substr(0, slash);
        const std::wstring what = slash == std::wstring::npos ? L"" : rest.substr(slash + 1);
        const auto entry = std::find_if(library_.components().begin(), library_.components().end(),
                                        [&](const ComponentEntry &c) { return c.id == id; });
        type = L"image/bmp";
        if (entry == library_.components().end()) {
        } else if (what == L"preview.bmp") {
            const std::wstring file = entry->preview.empty() ? L"" : alc::ImageFile(ComponentDir(id), entry->preview);
            std::wstring why;
            if (!file.empty() && secure::IsTrusted(file, &why)) streamed = file;
        } else if (what == L"layer.png") {
            const UINT w = ParamSize(query, L"w", 960, 3840), h = ParamSize(query, L"h", 540, 3840);
            if (pictures_.Component(id, w, h, &p)) body = Png(p);
            type = L"image/png";
        } else if (what.empty()) {
            const UINT w = ParamSize(query, L"w", 1280, 2560), h = std::max(1u, w * 9 / 16);
            if (pictures_.Component(id, w, h, &p)) {
                RECT box = Visible(p.bgra.data(), w, h);
                // A little room round what it draws, so that a shadow or a glow is not cut.
                const LONG pad = (LONG)(h / 60);
                if (!IsRectEmpty(&box)) box = {std::max(0L, box.left - pad), std::max(0L, box.top - pad),
                                               std::min((LONG)w, box.right + pad), std::min((LONG)h, box.bottom + pad)};
                body = AlphaBmp(p.bgra.data(), w, h, box);
            }
        }
    } else if (path.rfind(L"thumb/", 0) == 0 && EndsWith(path, L".bmp")) {
        const std::wstring id = path.substr(6, path.size() - 10);
        if (library_.Entry(id)) {
            const UINT w = ParamSize(query, L"w", 384, 1920);
            UINT h = 0;
            Shape(id, w, &h);
            const std::vector<Screen> wall = Wall(w, h);
            const theme::Theme t = library_.Edited(id);
            // With moving=1 or blending=1, without the panels the page draws from frames over it
            // (moving/<theme>.json).
            std::vector<std::wstring> unseen;
            if (wall.empty() && library_.settings().components) unseen = LivePanelsAsked(id, t, query);
            const Draw draw = library_.settings().components ? Draw::Everything : Draw::WallpaperOnly;
            // Drawn on a thread of its own (DrawLater); the same picture asked for again meanwhile, as it is at each new
            // minute, or with the theme changed again, is drawn once, as it is then.
            if (std::function<bool(Picture *)> drawing = pictures_.ThemeAside(t, w, h, draw, wall, id, unseen)) {
                drawLater = [drawing = std::move(drawing)] {
                    Picture drawn;
                    return drawing(&drawn) ? Bmp(drawn) : std::vector<uint8_t>();
                };
                drawKey = path + L"?w=" + std::to_wstring(w) + (unseen.empty() ? L"" : L"&moving=" + Param(query, L"moving") + L"&blending=" + Param(query, L"blending"));
            } else if (pictures_.Theme(t, w, h, draw, &p, nullptr, &wall, L"", nullptr, id, &unseen)) {
                bmp = &p;
            }
        }
        type = L"image/bmp";
    } else if (path.rfind(L"layer/", 0) == 0 && EndsWith(path, L".png")) {
        // A theme's components alone, to lay over its video wallpaper playing in the page.
        const std::wstring id = path.substr(6, path.size() - 10);
        if (library_.Entry(id) && library_.settings().components) {
            const UINT w = ParamSize(query, L"w", 960, 3840);
            UINT h = ParamSize(query, L"h", 0, 3840);
            const bool shaped = h == 0;
            if (shaped) Shape(id, w, &h);
            const std::vector<Screen> wall = shaped ? Wall(w, h) : std::vector<Screen>();
            const theme::Theme t = library_.Edited(id);
            // With moving=1 or blending=1, as thumb/ leaves them out.
            std::vector<std::wstring> unseen;
            if (wall.empty()) unseen = LivePanelsAsked(id, t, query);
            std::vector<Glass> glasses;
            // With level=, those alone with so many of a divided wallpaper's pieces under them.
            const std::wstring said = Param(query, L"level");
            const size_t level = (size_t)wcstoul(said.c_str(), nullptr, 10);
            const Division levels = Divided(id, t);
            if (pictures_.Theme(t, w, h, Draw::ComponentsOnly, &p, nullptr, &wall, L"", nullptr, id, &unseen, &glasses, false, said.empty() ? nullptr : &level,
                                &levels)) {
                body = Png(p);
                glassHeader = GlassHeader(glasses, w, h, glasses.empty() ? std::map<std::wstring, std::wstring>() : Covers(id, t, w, h, shaped));
            }
        }
        type = L"image/png";
    } else if (path.rfind(L"fx/", 0) == 0 && EndsWith(path, L".jpg")) {
        // fx/<key>.jpg: a moving thumbnail of the effect browser, once it is drawn (host_effects.cpp).
        if (const auto kept = effectThumbs_ ? effectThumbs_->Kept(path.substr(3, path.size() - 7)) : nullptr) body = *kept;
        type = L"image/jpeg";
    } else if (path.rfind(L"pixels/", 0) == 0 && EndsWith(path, L".png")) {
        // pixels/<name>.png: a picture or a mask of the open project's scene, small, for the list of layers.
        body = ProjectThumb(path.substr(7, path.size() - 11));
        type = L"image/png";
    } else if (path.rfind(L"pixels/", 0) == 0 && projects_.open()) {
        // pixels/<name>: the same as it is, four bytes a pixel, B G R A, or one.
        if (const scenedraft::PixelsRef pixels = projects_.folder()->Get(path.substr(7))) body = pixels->bytes;
        type = L"application/octet-stream";
    } else if (path == L"area.bin") {
        body = AreaBytes(query);
        type = L"application/octet-stream";
    } else if (path.rfind(L"recent/", 0) == 0 && EndsWith(path, L".png")) {
        // The picture a project of the Editor's list keeps of itself: recent/<its place in the list last
        // sent>.png (host_project.cpp projectRecent).
        const size_t n = (size_t)wcstoul(path.c_str() + 7, nullptr, 10);
        if (n < recent_.size() && !secure::ReadFileBytes(recent_[n] + kProjectPicture, &body, 8 * 1024 * 1024)) body.clear();
        type = L"image/png";
    } else if (path.rfind(L"example/", 0) == 0 && EndsWith(path, L".jpg")) {
        // example/<id>.jpg: the small picture of an installed example (examples.h), and nothing else of its folder.
        body = examples::Card(examples::Dir(), path.substr(8, path.size() - 12));
        type = L"image/jpeg";
    } else if (path.rfind(L"cover/", 0) == 0 && EndsWith(path, L".png")) {
        // What the layers over a component leave to be seen of it, for the page to cover a component it
        // draws itself: cover/<theme>/<the lowest layer>.png?w=&h=, as Covers names it (`wall`: the
        // displays the theme spans lie on it as on the stage; `k` is for the page alone).
        const size_t slash = path.find(L'/', 6);
        const std::wstring id = slash == std::wstring::npos ? L"" : path.substr(6, slash - 6);
        if (library_.Entry(id)) {
            const UINT w = ParamSize(query, L"w", 960, 3840), h = ParamSize(query, L"h", 540, 3840);
            const std::vector<Screen> wall = Param(query, L"wall") == L"1" ? Wall(w, h) : std::vector<Screen>();
            if (pictures_.Cover(library_.Edited(id), (size_t)_wtoi(path.c_str() + slash + 1), w, h, wall, &p)) body = Png(p);
        }
        type = L"image/png";
    } else if (path.rfind(L"shape/", 0) == 0 && EndsWith(path, L".png")) {
        // The shape of one of a theme's layers, as Library::WriteOpen names it: shape/<theme>/<layer>/
        // <the start of its shape's id>.png?h=<pixels>, white with the shape as its alpha.
        const size_t a = path.find(L'/', 6), b = a == std::wstring::npos ? a : path.find(L'/', a + 1);
        const std::wstring id = a == std::wstring::npos ? L"" : path.substr(6, a - 6);
        if (b != std::wstring::npos && library_.Entry(id)) {
            const theme::Theme t = library_.Edited(id);
            const theme::Layer *l = t.FindLayer(path.substr(a + 1, b - a - 1));
            if (l && pictures_.LayerShape(l->shape, ParamSize(query, L"h", 96, 1080), &p)) body = Png(p);
        }
        type = L"image/png";
    } else if (path.rfind(L"greeting/", 0) == 0 && EndsWith(path, L".wav")) {
        // One of a theme's greeting sounds, for the page to play: greeting/<theme>/<ref>.wav, only
        // those the theme's greeting plays or its scene offers, read from the library.
        const size_t slash = path.find(L'/', 9);
        const std::wstring id = slash == std::wstring::npos ? L"" : path.substr(9, slash - 9);
        const std::wstring ref = slash == std::wstring::npos ? L"" : path.substr(slash + 1, path.size() - slash - 5);
        if (library_.Entry(id) && IsGreetingSoundRef(ref)) {
            const greeting::Greeting g = library_.Greeting(id);
            std::wstring wav;
            for (const auto *list : {&g.sounds, &g.offered})
                for (const greeting::Sound &s : *list)
                    if (s.ref == ref) wav = s.path;
            std::wstring why;
            if (!wav.empty() && secure::IsTrusted(wav, &why)) secure::ReadFileBytes(wav, &body, 64ull * 1024 * 1024);
        }
        type = L"audio/wav";
    } else if (path.rfind(L"music/", 0) == 0 && EndsWith(path, L".wav")) {
        // A theme's background music as it plays now, for the page to listen to: music/<theme>.wav, its
        // file `m` names when that is one of its files, else its first or its wallpaper's sound track. It
        // may last minutes, so it goes out as it is read.
        const std::wstring id = path.substr(6, path.size() - 10);
        if (library_.Entry(id)) {
            const music::Music m = library_.Music(id);
            const music::Track *named = m.Find(Param(query, L"m"));
            const std::wstring wav = m.source == music::Source::Video ? m.path
                                     : named                          ? named->path
                                     : m.tracks.empty()               ? std::wstring()
                                                                      : m.tracks.front().path;
            std::wstring why;
            if (!wav.empty() && secure::IsTrusted(wav, &why)) streamed = wav;
        }
        type = L"audio/wav";
    } else if (path.rfind(L"plugin-image/", 0) == 0) {
        // A plugin setting's picture (plugin.h <toggle image>), for the theme page's tiles:
        // plugin-image/<theme>/<setting>, only a picture the theme's installed plugin lists for it.
        const size_t slash = path.find(L'/', 13);
        const std::wstring theme = slash == std::wstring::npos ? L"" : path.substr(13, slash - 13);
        const std::wstring id = slash == std::wstring::npos ? L"" : path.substr(slash + 1);
        plugin::Manifest m;
        WallpaperInfo info;
        const plugin::Setting *s = nullptr;
        if (library_.Entry(theme) && library_.LoadPlugin(theme, &m, &info)) s = m.FindSetting(id);
        if (s && !s->image.empty() && m.Find(s->image)) {
            std::wstring file = info.pluginPath.substr(0, info.pluginPath.find_last_of(L'\\') + 1) + FromUtf8(s->image);
            for (wchar_t &c : file)
                if (c == L'/') c = L'\\';
            std::wstring why;
            if (secure::IsTrusted(file, &why)) streamed = file;
        }
        type = s && EndsWith(FromUtf8(s->image), L".png") ? L"image/png" : L"image/jpeg";
    } else if (path.rfind(L"font/", 0) == 0) {
        // A font file the library keeps, for the page to show its family in: font/<id>.
        files::File f;
        if (library_.stores().LoadFont(path.substr(5), &f)) streamed = f.path;
        type = f.format == L"otf" ? L"font/otf" : f.format == L"ttc" ? L"font/collection" : L"font/ttf";
    } else if (path.rfind(L"photo/", 0) == 0 && EndsWith(path, L".png")) {
        // A picture the library keeps for a component's <picture> setting, small, for that setting's row
        // on the page: photo/<id>.png. The page asks for it by URL rather than finding it in the state it
        // is sent, which goes out whole after every edit: the row loads its picture once, when it shows
        // it, and the messages stay the size they were. The page never reads the library itself.
        body = PictureThumbnail(path.substr(6, path.size() - 10));
        type = L"image/png";
    } else if (path == L"publish/cover-0.jpg" || path == L"publish/cover-1.jpg") {
        // The preview picture a theme is to be published with (host_publish.cpp).
        const bool pictures = path == L"publish/cover-1.jpg";
        if (covers_[pictures] == Cover::Made) streamed = CoverPath(pictures);
        type = L"image/jpeg";
    } else if (path == L"publish/own") {
        streamed = ownPreview_;
        type = EndsWith(ownPreview_, L".gif") ? L"image/gif" : EndsWith(ownPreview_, L".png") ? L"image/png" : L"image/jpeg";
    } else if (path.rfind(L"workshop/", 0) == 0) {
        // The preview picture among the files of a Workshop item the page was last shown.
        const auto it = std::find_if(steamShown_.begin(), steamShown_.end(), [&](const SteamShown &s) { return s.item.id == path.substr(9); });
        if (it != steamShown_.end()) streamed = it->folder.preview;
        type = EndsWith(streamed, L".gif") ? L"image/gif" : EndsWith(streamed, L".png") ? L"image/png" : L"image/jpeg";
    } else if (path.rfind(L"wallpaper/", 0) == 0 && EndsWith(path, L".bmp")) {
        const std::wstring ref = path.substr(10, path.size() - 14);
        if (IsWallpaperRef(ref) && pictures_.Wallpaper(ref, Scaling::Fill, 256, 144, &p)) body = Bmp(p);
        type = L"image/bmp";
    } else if (path.rfind(L"lock/", 0) == 0 && EndsWith(path, L"/entrance.json")) {
        // How each panel of a theme's visible components comes in, for the lock-screen preview
        // to play with one picture per panel (below): the same values the logon screen reads.
        // `ready` is false until what is playing, and what the components read of the machine,
        // have been read, and the pictures would not yet show them: the page asks again. A panel of
        // a component that shows what is playing, or reads the machine, its network or the keyboard,
        // is `live`: the page draws it again every second, as the logon screen moves its progress
        // bar, follows a song starting, changing or stopping, and reads the rest again. A panel of
        // a component that takes input (locksession.h) `takes` it: once in, the page shows that
        // component live instead (lock/<theme>/live/<instance>.bmp, below), and sends it the pointer
        // and keys -- unless the settings say components take no input.
        const std::wstring id = path.substr(5, path.size() - 5 - 14);
        bool machine = false, network = false, boot = false;
        Division division;
        json::Writer w;
        w.BeginObject().Key(L"parts").BeginArray();
        if (library_.Entry(id) && library_.settings().components) {
            const theme::Theme t = library_.Edited(id);
            // With the clock settings, as the pictures of its panels are drawn (Pictures::Theme).
            const RegionalFormat format = UserFormat();
            // What covers each, as large as its pictures (below).
            const UINT width = ParamSize(query, L"w", 960, 3840);
            UINT height = ParamSize(query, L"h", 0, 3840);
            const bool shaped = height == 0;
            if (shaped) Shape(id, width, &height);
            const std::map<std::wstring, std::wstring> covers = Covers(id, t, width, height, shaped);
            division = Divided(id, t);
            for (const theme::Instance &i : t.components) {
                skin::Skin skin;
                if (!i.visible || !library_.LoadSkin(i.ref, &skin)) continue;
                const auto cover = covers.find(i.id);
                skin::Values values;
                for (const auto &[key, value] : i.sets)
                    if (skin::Accepts(skin, key, value)) values[key] = value;
                const skin::Resolved r = skin::Resolve(skin, values, library_.settings().clock, format);
                const std::vector<data::Source> sources = skin::SourcesOf(skin);
                auto reads = [&](data::Source s) { return std::find(sources.begin(), sources.end(), s) != sources.end(); };
                const bool live = reads(data::Source::Media) || reads(data::Source::Machine) || reads(data::Source::Network) ||
                                  reads(data::Source::Keyboard);
                const bool takes = skin.format2 && TakesInput(*skin.format2);
                if (skin.format2) {
                    // What LockData reads of the machine for it.
                    const alc::Reads of = alc::Instance(skin.format2, values).reads();
                    machine = machine || of.machine;
                    network = network || of.network;
                    boot = boot || of.restart || of.uptime;
                }
                for (size_t k = 0; k < r.panels.size(); ++k) {
                    const skin::Panel &panel = r.panels[k];
                    // A panel that holds a spectrum, or moves on its own, the page draws from frames
                    // (moving/..., below), rather than from one picture.
                    const bool audio = skin::Listens(panel), moving = skin::MovesOnItsOwn(panel);
                    const wchar_t *how = panel.enter == skin::Enter::Rise   ? L"rise"
                                         : panel.enter == skin::Enter::Zoom ? L"zoom"
                                         : panel.enter == skin::Enter::None ? L"none"
                                                                        : L"fade";
                    w.BeginObject().Member(L"part", i.id + L".p" + std::to_wstring(k + 1)).Member(L"enter", how);
                    // Its entrance waits for the person's delay, then for its own (SkinView's Arrived).
                    w.Member(L"delay", (double)(panel.delay + panel.enterDelay)).Member(L"duration", (double)panel.enterDuration);
                    w.Member(L"size", (double)panel.size).Member(L"live", live).Member(L"audio", audio).Member(L"moving", moving);
                    w.Member(L"instance", i.id).Member(L"takes", takes);
                    if (cover != covers.end()) w.Member(L"cover", cover->second);
                    // How many of a divided wallpaper's `pieces` lie under it.
                    w.Member(L"level", (int)division.LevelOf((size_t)(&i - t.components.data())));
                    w.EndObject();
                }
            }
        }
        LockReads(machine, network, boot);
        bool ready = false;
        LockData(&ready);
        w.EndArray().Member(L"ready", ready).Member(L"pieces", (int)division.cuts.size()).EndObject();
        const std::string text = ToUtf8(w.text());
        body.assign(text.begin(), text.end());
        type = L"application/json";
    } else if (path.rfind(L"lock/", 0) == 0 && path.find(L"/part/") != std::wstring::npos && EndsWith(path, L".png")) {
        // One panel of one component, alone over nothing: lock/<theme>/part/<instance>.<panel>.png.
        const size_t at = path.find(L"/part/");
        const std::wstring id = path.substr(5, at - 5), part = path.substr(at + 6, path.size() - at - 6 - 4);
        if (library_.Entry(id) && library_.settings().components) {
            const UINT w = ParamSize(query, L"w", 960, 3840);
            UINT h = ParamSize(query, L"h", 0, 3840);
            const bool shaped = h == 0;
            if (shaped) Shape(id, w, &h);
            const std::vector<Screen> wall = shaped ? Wall(w, h) : std::vector<Screen>();
            std::vector<Bound> placed;
            std::vector<Glass> glasses;
            const LockMoment now{LockData(nullptr), AccountName()};
            if (pictures_.Theme(library_.Edited(id), w, h, Draw::ComponentsOnly, &p, &placed, &wall, part, &now, L"", nullptr, &glasses)) {
                // Encoded on a thread of its own: a picture of the whole display, though it is mostly
                // transparent, took 20 ms and more to encode.
                later = [drawn = std::move(p)] { return Png(drawn); };
                glassHeader = GlassHeader(glasses, w, h);
                if (!placed.empty()) liveHeaders = BlendHeader(placed.front().blend);
                for (const Bound &b : placed)
                    if (b.holds) {
                        wchar_t box[96];
                        swprintf_s(box, L"%.5f,%.5f,%.5f,%.5f", b.rect.left / w, b.rect.top / h, b.rect.right / w,
                                   b.rect.bottom / h);
                        partBox = box;
                        break;
                    }
            }
        }
        type = L"image/png";
    } else if (path.rfind(L"lock/", 0) == 0 && path.find(L"/live/") != std::wstring::npos && EndsWith(path, L".bmp")) {
        // A component of the lock-screen preview that takes input, as it is this moment, cut to what it
        // touches: lock/<theme>/live/<instance>.bmp, X-Part-Box saying where. 204 when it is as last
        // sent. X-Live-Moving: it moves on its own, worth asking again soon. What a button held long
        // enough did comes with it: X-Live-Wake.
        const size_t at = path.find(L"/live/");
        const std::wstring id = path.substr(5, at - 5), instance = path.substr(at + 6, path.size() - at - 6 - 4);
        if (LockSession *session = !IsIconic(hwnd_) ? LockFor(id, query) : nullptr) {
            const LockSession::Answer a = session->Tick();
            if (a.wake) liveHeaders += L"\r\nX-Live-Wake: 1";
            RECT where{};
            bool same = false, moving = false;
            int rate = kFpsDisplay;
            std::vector<SkinView::Glass> glass;
            skin::Blend blend = skin::Blend::Normal;
            if (session->Frame(instance, &p, &where, &same, &moving, &rate, &glass, &blend)) {
                liveHeaders += BlendHeader(blend);
                liveHeaders += moving ? L"\r\nX-Live-Moving: 1" : L"\r\nX-Live-Moving: 0";
                // A step of its cap while it moves; the page asks again sooner after an input.
                if (moving) liveHeaders += L"\r\nX-Live-Next: " + std::to_wstring(rate > 0 ? std::max(1, 1000 / rate) : 0);
                liveSame = same;
                if (!same) {
                    body = AlphaBmp(p.bgra.data(), p.width, p.height, RECT{0, 0, (LONG)p.width, (LONG)p.height});
                    const double w = session->width(), h = session->height();
                    partBox = Format(L"%.5f,%.5f,%.5f,%.5f", where.left / w, where.top / h, where.right / w, where.bottom / h);
                    std::vector<Glass> glasses;
                    for (const SkinView::Glass &g : glass)
                        glasses.push_back({instance, g.area.rect, g.area.radiusX, g.area.radiusY, g.opacity, 0, g.filter, g.rotate, g.tilt, g.lens});
                    glassHeader = GlassHeader(glasses, session->width(), session->height());
                }
            }
        }
        type = L"image/bmp";
    } else if (path.rfind(L"moving/", 0) == 0 && EndsWith(path, L".json")) {
        // The panels of a theme the page draws from frames over a picture that leaves them out: with
        // moving=1 those that move, with blending=1 those that blend with the wallpaper, for one the page
        // plays (moving/<theme>.json, the pictures asked for with the same), and with either those over
        // them: {"panels": ["<instance>.p<n>"]}, from the bottom up.
        // None on a wall of displays, nor where components are not shown. `covers`: what covers those that
        // have a layer over them (Covers); `pieces` and `levels`: where they lie in a divided wallpaper (WriteLevels).
        const std::wstring id = path.substr(7, path.size() - 7 - 5);
        json::Writer w;
        std::map<std::wstring, std::wstring> covers;
        Division division;
        theme::Theme t;
        w.BeginObject().Key(L"panels").BeginArray();
        if (library_.Entry(id) && library_.settings().components) {
            const UINT width = ParamSize(query, L"w", 384, 3840);
            UINT height = 0;
            Shape(id, width, &height);
            t = library_.Edited(id);
            division = Divided(id, t);
            if (Wall(width, height).empty()) {
                const std::vector<std::wstring> panels = LivePanelsAsked(id, t, query);
                for (const std::wstring &part : panels) w.String(part);
                if (!panels.empty()) covers = Covers(id, t, width, height, false);
            }
        }
        w.EndArray();
        WriteCovers(w, covers);
        WriteLevels(w, division, t);
        w.EndObject();
        const std::string text = ToUtf8(w.text());
        body.assign(text.begin(), text.end());
        type = L"application/json";
    } else if (path.rfind(L"moving/", 0) == 0 && EndsWith(path, L".bmp")) {
        // One panel that moves -- a spectrum, or something moving on its own -- as it is this moment
        // (livepanels.h), cut to what it can touch: moving/<theme>/<instance>.p<n>.bmp, X-Part-Box
        // saying where the picture goes. The theme page asks for it, the lock-screen preview (`lock=1`,
        // with this computer's data and person) and the library's picture of the current theme
        // (`library=1`). X-Live-Next: in how many milliseconds the next frame is worth asking for. 204
        // when it is as last sent, unless `fresh=1` (a page's first frame of it), and while the window
        // is minimized, when it is not drawn at all. X-Part-Glass: its glass, which the page draws under it.
        // X-Part-Blend: what it is laid over the wallpaper with, also with a 204.
        // X-Part-Patch: "left,top,right,bottom" in the frame's pixels, when the picture is only the part
        // of the frame that changed since the last one sent, to be put there over it.
        // With `shared=1` its pixels go through memory the page keeps, `memory` being the one it has (0: none
        // yet), and X-Part-Shared says "token,width,height": rows of straight R G B A (PanelLater).
        const size_t slash = path.find(L'/', 7);
        const std::wstring part = slash == std::wstring::npos ? L"" : path.substr(slash + 1, path.size() - slash - 1 - 4);
        const size_t dot = part.rfind(L".p");
        if (IsIconic(hwnd_)) {
            liveHeaders = L"\r\nX-Live-Next: 1000";
            liveSame = true;
        } else if (slash != std::wstring::npos && dot != std::wstring::npos) {
            const std::wstring id = path.substr(7, slash - 7), instance = part.substr(0, dot);
            const size_t panel = (size_t)_wtoi(part.c_str() + dot + 2);
            if (library_.Entry(id) && library_.settings().components) {
                const UINT w = ParamSize(query, L"w", 384, 3840);
                UINT h = ParamSize(query, L"h", 0, 3840);
                if (!h) Shape(id, w, &h);
                const bool lock = Param(query, L"lock") == L"1", library = Param(query, L"library") == L"1";
                std::optional<LockMoment> moment;
                if (lock) {
                    if (!liveLockAt_ || GetTickCount64() - liveLockAt_ >= (ULONGLONG)kLiveIdleMs) {
                        liveLockData_ = LockData(nullptr);
                        liveLockAt_ = GetTickCount64();
                    }
                    moment = LockMoment{liveLockData_, AccountName()};
                }
                const std::wstring stream = lock ? L"lock" : library ? L"library" : L"stage";
                if (h >= 16) {
                    PanelAsk ask;
                    ask.draw = live_.Ask(stream, library_.Edited(id), instance, panel, w, h, moment ? &*moment : nullptr, !lock && !library,
                                         Param(query, L"fresh") == L"1");
                    ask.instance = instance;
                    ask.key = stream + L"/" + part;
                    ask.width = w, ask.height = h;
                    ask.shared = Param(query, L"shared") == L"1";
                    ask.body = shareable();
                    ask.token = _wtoi(Param(query, L"memory").c_str());
                    if (ask.draw) return PanelLater(args, std::move(ask));
                }
            }
        }
        type = L"image/bmp";
    } else if (path == L"icon") {
        body = IconPng((int)ParamSize(query, L"px", 16, 256));
        type = L"image/png";
    } else if (path == L"account") {
        // The person's account picture, for the lock-screen preview's sketch of the sign-in screen.
        const std::wstring file = AccountPicture();
        if (!file.empty() && secure::ReadFileBytes(file, &body, 8 * 1024 * 1024))
            type = EndsWith(file, L".png") || EndsWith(file, L".PNG") ? L"image/png" : L"image/jpeg";
        else
            body.clear();
    } else if (path.rfind(L"lock/", 0) == 0 && (EndsWith(path, L"/still.bmp") || EndsWith(path, L"/full.bmp"))) {
        // The lock-screen preview: the wallpaper first, then the components over it.
        const bool full = EndsWith(path, L"/full.bmp");
        const std::wstring id = path.substr(5, path.size() - 5 - (full ? 9 : 10));
        if (library_.Entry(id)) {
            // As the theme's display (or wall of displays) shows it, or as one display of another
            // shape would.
            const UINT w = ParamSize(query, L"w", 1920, 3840);
            UINT h = ParamSize(query, L"h", 0, 3840);
            const bool shaped = h == 0;
            if (shaped) Shape(id, w, &h);
            const std::vector<Screen> wall = shaped ? Wall(w, h) : std::vector<Screen>();
            const theme::Theme t = library_.Edited(id);
            const LockMoment now{LockData(nullptr), AccountName()};
            const Draw draw = full && library_.settings().components ? Draw::Everything : Draw::WallpaperOnly;
            // The wallpaper alone, which the preview opens with, is placed, darkened and blurred on a
            // thread of its own: a picture of the whole display held the window for 20 to 60 ms.
            if (std::function<bool(Picture *)> place = draw == Draw::WallpaperOnly ? pictures_.WallpaperAside(t, w, h, wall, id) : nullptr) {
                later = [place = std::move(place)] {
                    Picture placed;
                    return place(&placed) ? Bmp(placed) : std::vector<uint8_t>();
                };
                laterBytes = bitmap::kHeaderBytes + (size_t)w * h * 4;
            } else if (pictures_.Theme(t, w, h, draw, &p, nullptr, &wall, L"", &now, id)) {
                bmp = &p;
            }
        }
        type = L"image/bmp";
    }

    Heading heading;
    heading.type = type;
    heading.more = L"\r\nCache-Control: no-store" +
        (sceneBounds.empty() ? L"" : L"\r\nX-Scene-Bounds: "+sceneBounds) +
        (sceneHeaders.empty() ? L"" : L"\r\n" + sceneHeaders) +
        (partBox.empty() ? L"" : L"\r\nX-Part-Box: " + partBox) +
        (glassHeader.empty() ? L"" : L"\r\nX-Part-Glass: " + glassHeader) + liveHeaders;
    heading.shared = shareable();
    if (frameAside_.make) return FrameLater(args, heading, std::exchange(frameAside_, {}));
    if (later) return AnswerLater(args, heading, std::move(later), laterBytes);
    if (drawLater) return DrawLater(args, heading, std::move(drawLater), drawKey);
    if (bmp) {
        // Written straight into memory shared with the page where it goes so, and handed over at once: no copy of it
        // is made after it is drawn.
        SharedBody shared;
        const size_t bytes = BmpBytes(*bmp);
        if (heading.shared && bytes >= kSharedBodyBytes && ShareMemory(bytes, &shared)) {
            BmpInto(*bmp, shared.at);
            if (const ComPtr<ICoreWebView2WebResourceResponse> response = SharedResponse(heading, shared)) args->put_Response(response.Get());
            return HandOver(shared);
        }
        body = Bmp(*bmp);
    }
    if (!body.empty()) return Answer(args, heading, std::make_shared<const std::vector<uint8_t>>(std::move(body)));
    const std::wstring headers = L"Content-Type: " + type + heading.more;
    ComPtr<IStream> stream;
    ComPtr<ICoreWebView2WebResourceResponse> response;
    if (!streamed.empty())
        SHCreateStreamOnFileEx(streamed.c_str(), STGM_READ | STGM_SHARE_DENY_NONE, FILE_ATTRIBUTE_NORMAL, FALSE, nullptr, &stream);
    if (stream) env_->CreateWebResourceResponse(stream.Get(), 200, L"OK", headers.c_str(), &response);
    else if (sceneHeaders == kSameFrame || liveSame) env_->CreateWebResourceResponse(nullptr, 204, L"No Content", headers.c_str(), &response);
    else env_->CreateWebResourceResponse(nullptr, 404, L"Not Found", L"", &response);
    if (response) args->put_Response(response.Get());
}

void Host::Answer(ICoreWebView2WebResourceRequestedEventArgs *args, const Heading &heading, std::shared_ptr<const std::vector<uint8_t>> body) {
    if (!env_) return;
    ComPtr<ICoreWebView2WebResourceResponse> response;
    SharedBody shared;
    if (!body || body->empty()) {
        env_->CreateWebResourceResponse(nullptr, 404, L"Not Found", L"", &response);
    } else if (heading.shared && body->size() >= kSharedBodyBytes && body->size() < kCopiedHereBytes && ShareMemory(body->size(), &shared)) {
        std::memcpy(shared.at, body->data(), body->size());
        response = SharedResponse(heading, shared);
        HandOver(shared);
    } else if (heading.shared && body->size() >= kSharedBodyBytes && ShareMemory(body->size(), &shared)) {
        // Copied into the memory on a thread of its own, which goes to the page once it is full: the page waits
        // for it, whichever of the two comes first. The body is let go of there too.
        response = SharedResponse(heading, shared);
        if (!copier_) copier_ = std::make_unique<Answering>(hwnd_, kCopied);
        const uint64_t id = ++copies_;
        copying_[id] = shared;
        copier_->Run(id, [at = shared.at, body = std::move(body)]() mutable {
            std::memcpy(at, body->data(), body->size());
            body.reset();
            return std::vector<uint8_t>();
        });
    } else {
        const std::wstring headers = L"Content-Type: " + heading.type + heading.more;
        env_->CreateWebResourceResponse(Microsoft::WRL::Make<BodyStream>(std::move(body)).Get(), 200, L"OK", headers.c_str(), &response);
    }
    if (response) args->put_Response(response.Get());
}

// A body of several megabytes given as a response's body held the window's thread while WebView2 passed it
// on to the page, in its own handling of the response on this thread (whatever thread reads the stream):
// some 30 to 60 ms for a picture of the display. Through memory shared with the page it takes a copy, made
// on another thread. The page asks for it (native.ts fetchBody), takes the memory by the token the response
// names, which may come before or after the response, and lets go of it once it has made its own copy; this
// side lets go of it once it is handed over.
bool Host::ShareMemory(size_t size, SharedBody *out) {
    if (bodiesUnshared_ || !env_ || !view_) return false;
    ComPtr<ICoreWebView2Environment12> env;
    BYTE *at = nullptr;
    if (FAILED(env_.As(&env)) || FAILED(env->CreateSharedBuffer(size, &out->buffer)) || FAILED(out->buffer->get_Buffer(&at)) || !at) {
        *out = {};
        bodiesUnshared_ = true;
        ALOG(L"page: memory cannot be shared with the page -- large pictures go as responses' bodies");
        return false;
    }
    out->at = at;
    out->size = size;
    out->token = ++sharedTokens_;
    return true;
}

ComPtr<ICoreWebView2WebResourceResponse> Host::SharedResponse(const Heading &heading, const SharedBody &body) {
    // The body is in the memory numbered `token`; the response says so, and what it is.
    ComPtr<ICoreWebView2WebResourceResponse> response;
    const std::string said = std::to_string(body.token);
    const std::wstring headers = L"Content-Type: text/plain" + heading.more + Format(L"\r\nX-Shared-Body: %d %zu", body.token, body.size) +
                                 L"\r\nX-Shared-Type: " + heading.type;
    env_->CreateWebResourceResponse(Microsoft::WRL::Make<BodyStream>(std::make_shared<const std::vector<uint8_t>>(said.begin(), said.end())).Get(),
                                    200, L"OK", headers.c_str(), &response);
    return response;
}

void Host::HandOver(const SharedBody &body) {
    ComPtr<ICoreWebView2_17> view;
    const std::wstring said = Format(L"{\"body\":%d}", body.token);
    if (!view_ || FAILED(view_.As(&view)) ||
        FAILED(view->PostSharedBufferToScript(body.buffer.Get(), COREWEBVIEW2_SHARED_BUFFER_ACCESS_READ_ONLY, said.c_str()))) {
        // The page gives up waiting for it, and shows the picture by its address then.
        bodiesUnshared_ = true;
        ALOG(L"page: memory cannot be handed to the page -- large pictures go as responses' bodies");
    }
}

void Host::Copied() {
    if (!copier_) return;
    for (const auto &[id, done] : copier_->Take()) {
        const auto it = copying_.find(id);
        if (it == copying_.end()) continue;
        HandOver(it->second);
        copying_.erase(it);
    }
}

void Host::AnswerLater(ICoreWebView2WebResourceRequestedEventArgs *args, const Heading &heading,
                       std::function<std::vector<uint8_t>()> make, size_t bytes) {
    Waiting w;
    w.args = args;
    w.heading = heading;
    if (FAILED(args->GetDeferral(&w.deferral))) {
        // Answered here, as it was before there was a thread for it.
        return Answer(args, heading, std::make_shared<const std::vector<uint8_t>>(make()));
    }
    // The thread that makes the body writes it into memory shared with the page, made here beforehand, when it is
    // of the size said; one of another size is answered as any other.
    if (heading.shared && bytes >= kSharedBodyBytes && ShareMemory(bytes, &w.shared)) {
        w.written = std::make_shared<bool>(false);
        make = [make = std::move(make), at = w.shared.at, bytes, written = w.written] {
            std::vector<uint8_t> body = make();
            if (body.size() != bytes) return body;
            std::memcpy(at, body.data(), bytes);
            *written = true;
            return std::vector<uint8_t>();
        };
    }
    if (!answering_) answering_ = std::make_unique<Answering>(hwnd_, kAnswered);
    const uint64_t id = ++asked_;
    waiting_[id] = std::move(w);
    answering_->Run(id, std::move(make));
}

void Host::FrameLater(ICoreWebView2WebResourceRequestedEventArgs *args, const Heading &heading, FrameAside frame) {
    Waiting w;
    w.args = args;
    w.heading = heading;
    w.frame = std::move(frame.memory);
    if (FAILED(args->GetDeferral(&w.deferral))) return Answer(args, heading, std::make_shared<const std::vector<uint8_t>>(frame.make()));
    if (!framing_) framing_ = std::make_unique<Answering>(hwnd_, kFramed);
    const uint64_t id = ++asked_;
    const auto took = std::make_shared<double>(0);
    w.then = [pace = frame.pace, took, asked = Pace::Now(), width = frame.width, height = frame.height] { pace->Frame(width, height, asked, *took); };
    waiting_[id] = std::move(w);
    framing_->Run(id, [make = std::move(frame.make), took] {
        const double from = Pace::Now();
        std::vector<uint8_t> said = make();
        *took = Pace::Now() - from;
        return said;
    });
}

// A panel that moves may be as large as the display, sixty times a second: as a response's body each of its frames
// held the window's thread for some 40 to 100 ms, and the wallpaper's frames with it. It is drawn on a thread of its
// own and goes through memory shared with the page, which keeps it, as a wallpaper's frames do (SharedFrame); the
// response says where the frame goes and what it is, and the page puts it on a canvas before it asks for the next.
void Host::PanelLater(ICoreWebView2WebResourceRequestedEventArgs *args, PanelAsk ask) {
    struct Made {
        LivePanels::Drawn drawn;
        UINT width = 0, height = 0;   // of what is sent: the whole panel, or the part that changed
        bool written = false;         // into the memory
        std::vector<uint8_t> pixels;  // what is sent, as the memory takes it or as a bitmap, when it is not
        double took = 0;
    };
    const auto made = std::make_shared<Made>();
    PanelMemory &kept = panelMemory_[ask.key];
    kept.used = GetTickCount64();
    // The page has none, or another: it was opened again, or its process ended.
    if (ask.shared && kept.memory.token != ask.token) kept.memory = {};
    if (!kept.pace) kept.pace = std::make_shared<Pace>(L"panel " + ask.key);
    const SharedBody memory = kept.memory;
    const double asked = Pace::Now();
    const bool shared = ask.shared && !pixelsUnshared_;
    std::function<void()> draw = [made, draw = std::move(ask.draw), at = memory.at, size = memory.size, shared] {
        const double from = Pace::Now();
        made->drawn = draw();
        const LivePanels::Drawn &d = made->drawn;
        if (!d.drawn || d.same) return;
        const Picture &whole = *d.picture;
        const RECT part = IsRectEmpty(&d.patch) ? RECT{0, 0, (LONG)whole.width, (LONG)whole.height} : d.patch;
        made->width = (UINT)(part.right - part.left);
        made->height = (UINT)(part.bottom - part.top);
        if (!shared) {
            made->pixels = AlphaBmp(whole.bgra.data(), whole.width, whole.height, part);
            made->took = Pace::Now() - from;
            return;
        }
        const size_t bytes = (size_t)made->width * made->height * 4;
        if (!bytes) return;  // nothing of it shows: sent as a bitmap of nothing
        made->written = at && bytes <= size;
        // The memory is made by the window's thread, which copies this one frame into it.
        if (!made->written) made->pixels.resize(bytes);
        Straight(whole.bgra.data(), whole.width, part, made->written ? at : made->pixels.data(), 1.0f, false);
        made->took = Pace::Now() - from;
    };
    ComPtr<ICoreWebView2Deferral> deferral;
    // Without one it cannot be answered later: the page asks again.
    if (FAILED(args->GetDeferral(&deferral))) return;
    ComPtr<ICoreWebView2WebResourceRequestedEventArgs> request = args;
    auto answer = [this, request, deferral, made, memory, key = ask.key, instance = ask.instance, width = ask.width, height = ask.height, shared, body = ask.body,
                   pace = kept.pace, asked] {
        const LivePanels::Drawn &d = made->drawn;
        ComPtr<ICoreWebView2WebResourceResponse> response;
        Heading heading;
        heading.type = L"image/bmp";
        heading.shared = body;
        heading.more = L"\r\nCache-Control: no-store\r\nX-Live-Next: " +
                       std::to_wstring(d.rate > 0 ? Pace::Next(asked, Pace::Now(), d.rate) : d.next) + BlendHeader(d.blend);
        if (!env_) {
        } else if (!d.drawn) {
            env_->CreateWebResourceResponse(nullptr, 404, L"Not Found", L"", &response);
        } else if (d.same) {
            env_->CreateWebResourceResponse(nullptr, 204, L"No Content", (L"Content-Type: " + heading.type + heading.more).c_str(), &response);
        } else {
            // Only the part that changed, where it goes in the frame given last.
            if (!IsRectEmpty(&d.patch)) heading.more += Format(L"\r\nX-Part-Patch: %ld,%ld,%ld,%ld", d.patch.left, d.patch.top, d.patch.right, d.patch.bottom);
            heading.more += Format(L"\r\nX-Part-Box: %.5f,%.5f,%.5f,%.5f", (double)d.where.left / width, (double)d.where.top / height,
                                   (double)d.where.right / width, (double)d.where.bottom / height);
            std::vector<Glass> glasses;
            for (const SkinView::Glass &g : d.glasses)
                glasses.push_back({instance, g.area.rect, g.area.radiusX, g.area.radiusY, g.opacity, 0, g.filter, g.rotate, g.tilt, g.lens});
            if (const std::wstring glass = GlassHeader(glasses, width, height); !glass.empty()) heading.more += L"\r\nX-Part-Glass: " + glass;
            SharedBody in = memory;
            if (shared && !made->written && !made->pixels.empty()) {
                // A panel's reach changes a little as it moves: in steps, so that this is seldom.
                if (SharePixels(made->pixels.size() + made->pixels.size() / 8, 64 * 1024, &in)) {
                    std::memcpy(in.at, made->pixels.data(), made->pixels.size());
                    panelMemory_[key].memory = in;
                    made->written = true;
                } else {
                    // As a bitmap then, this one and those after it, which no longer find memory to be had.
                    made->drawn.drawn = false;
                }
            }
            if (made->written) {
                heading.type = L"text/plain";
                heading.more += Format(L"\r\nX-Part-Shared: %d,%u,%u", in.token, made->width, made->height);
                made->pixels.assign(1, '1');
                heading.shared = false;
            }
            if (made->drawn.drawn) {
                if (made->pixels.empty()) made->pixels = AlphaBmp(nullptr, 0, 0, RECT{});
                Answer(request.Get(), heading, std::make_shared<const std::vector<uint8_t>>(std::move(made->pixels)));
            } else {
                env_->CreateWebResourceResponse(nullptr, 503, L"Not Shared", L"", &response);
            }
        }
        if (response) request->put_Response(response.Get());
        deferral->Complete();
        if (d.drawn && !d.same) pace->Frame(made->width, made->height, asked, made->took);
    };
    const uint64_t id = ++asked_;
    drawnThen_[id] = std::move(answer);
    Panels().Run(id, [draw = std::move(draw)] {
        draw();
        return std::vector<uint8_t>();
    });
}

Answering &Host::Panels() {
    if (!paneling_) paneling_ = std::make_unique<Answering>(hwnd_, kPaneled);
    return *paneling_;
}

void Host::DrawLater(ICoreWebView2WebResourceRequestedEventArgs *args, const Heading &heading, std::function<std::vector<uint8_t>()> make,
                     const std::wstring &key) {
    Waiting w;
    w.args = args;
    w.heading = heading;
    if (FAILED(args->GetDeferral(&w.deferral))) return Answer(args, heading, std::make_shared<const std::vector<uint8_t>>(make()));
    // One body may answer several requests: it is shared with the page for each (Answer) once it is made.
    if (!drawing_) drawing_ = std::make_unique<Answering>(hwnd_, kDrawn, kDrawingThreads);
    const uint64_t id = ++asked_;
    waiting_[id] = std::move(w);
    drawing_->Run(id, std::move(make), key);
}

void Host::Answered(Answering *from) {
    if (!from) return;
    for (auto &[id, body] : from->Take()) {
        if (const auto then = drawnThen_.find(id); then != drawnThen_.end()) {
            const std::function<void()> next = std::move(then->second);
            drawnThen_.erase(then);
            next();
            continue;
        }
        const auto it = waiting_.find(id);
        if (it == waiting_.end()) continue;
        Waiting w = std::move(it->second);
        waiting_.erase(it);
        if (w.written && *w.written && env_) {
            if (const ComPtr<ICoreWebView2WebResourceResponse> response = SharedResponse(w.heading, w.shared)) w.args->put_Response(response.Get());
            HandOver(w.shared);
        } else {
            Answer(w.args.Get(), w.heading, body);
        }
        w.deferral->Complete();
        if (w.then) w.then();
    }
}

void Host::OnMessage(const json::Value &m) {
    if (m[L"op"].Str() == L"sceneStop") {
        // The entry the same page's frames came from, their size taken as OnResource takes it.
        const auto id=m[L"theme"].Str();
        if (!library_.Entry(id)) return;
        // Going on at another size, the same renderer is kept until the first frame is asked for at it.
        if (ProjectAnimated(id)) {
            if (!m[L"resized"].Bool()) StopStage();
            return;
        }
        UINT width = (UINT)m[L"width"].Num(), height = std::min<UINT>((UINT)m[L"height"].Num(), 2400);
        width = width ? std::min<UINT>(width, 3840) : 960;
        if (!height) Shape(id, width, &height);
        const auto entry = scenePreviews_.find(SceneKey(id, &width, &height, m[L"lock"].Bool(), m[L"audio"].Bool()));
        // The page goes on at another size, which the same scene most often draws, and which a plugin's
        // program or a web wallpaper's page goes on drawing at its own size for (SceneFrame); one that is
        // not asked for a frame again is let go of once nothing has asked it for one in a while (WM_TIMER).
        if (entry != scenePreviews_.end() && !(m[L"resized"].Bool() && (entry->second.preview || !entry->second.family.empty())))
            scenePreviews_.erase(entry);
        return;
    }
    const std::wstring op = m[L"op"].Str();
    // What the other window saved a moment ago is read before anything here changes it.
    if (ready_ && library_.SettingsChanged()) Reread();
    if (op == L"effectThumbs") return EffectThumbs(m);
    if (op.rfind(L"preset", 0) == 0) return OnPresetMessage(op, m);
    if (OnProjectMessage(op, m)) return;
    if (op.rfind(L"steam", 0) == 0 && OnSteamMessage(op, m)) return;
    if (op.rfind(L"feed", 0) == 0 && OnFeedMessage(op, m)) return;
    if (op == L"lockInput") return LockInput(m);
    if (op == L"previewMusic") {
        // The lock-screen preview's music started or stopped (lock/LockPreview.tsx).
        lockMusic_ = m[L"on"].Bool();
        if (lockMusic_ && library_.settings().audio.musicYields) previewYield_.Want();
        return;
    }
    if (op == L"musicNext") return NextPreviewMusic(m[L"theme"].Str());
    if (op == L"lockEnd") {
        // The lock-screen preview closed: its live components go. Its reading of the machine stops
        // once nothing has asked for it in a while (WM_TIMER): a preview opened next may already
        // have asked for it again, as this message and its requests come apart.
        lock_.reset();
        lockKey_.clear();
        return;
    }
    const int seq = (int)m[L"seq"].Num();
    const int gesture = (int)m[L"gesture"].Num();
    const bool live = m[L"live"].Bool();
    const std::wstring instance = m[L"instance"].Str();

    if (op == L"ready") {
        // A page loaded again knows of no project yet.
        projectSent_.clear();
        SendEnvironment();
        SendState();
        ready_ = true;
        if (!editor_ && !updateCheck_) CheckForUpdate();
        if (!reveal_.empty()) Reveal();
        if (!opening_.empty()) OpenPackages();
    } else if (op == L"canClose") {
        // The page has written what its fields held (WM_CLOSE).
        if (closing_ && !commit::Elevating()) CloseNow();
    } else if (op == L"editor") {
        // The Editor, to make a new project of a theme, or as it is.
        const std::wstring id = m[L"theme"].Str();
        if (!editor_ && (id.empty() || (IsPlainId(id) && library_.Entry(id)))) ShowEditor(id);
    } else if (op == L"showMain") {
        // From the Editor: a page of the app's first window.
        if (const std::wstring what = m[L"what"].Str(); editor_ && IsShowTarget(what)) ShowApp(what);
    } else if (op == L"refresh") {
        SendState();
    } else if (op == L"open") {
        library_.Open(m[L"theme"].Str());
        RenderPreview();
        SendState();
        SendPreview(seq);
    } else if (op == L"close") {
        library_.Close();
        SendState();
    } else if (op == L"apply") {
        const std::wstring id = m[L"theme"].Str();
        if (library_.Apply(id, m[L"monitor"].Str()) && Save())
            if (const ThemeEntry *e = library_.Entry(id)) Toast(i18n::Tr("msg.applied", {{L"name", e->name}}));
        SendState();
    } else if (op == L"preview") {
        previewW_ = (UINT)std::clamp(m[L"width"].Num(), 0.0, 3840.0);
        previewH_ = (UINT)std::clamp(m[L"height"].Num(), 0.0, 2400.0);
        previewMotion_ = m[L"motion"].Bool();
        RenderPreview();
        SendPreview(seq);
    } else if (op == L"addingUnder") {
        // The page lists components to add under every layer, or no longer does (Divided).
        if (const bool on = m[L"on"].Bool(); on != addingUnder_) {
            addingUnder_ = on;
            RenderPreview();
        }
        SendPreview(seq);
    } else if (op == L"snapshot") {
        Snapshot(seq);
    } else if (op == L"set") {
        Edited(library_.SetValue(instance, m[L"key"].Str(), m[L"value"].Str(), gesture), live, seq);
    } else if (op == L"setMany") {
        // Values set together are one step to undo, also outside a drag.
        static int together = 0;
        const int step = gesture ? gesture : --together;
        bool ok = true;
        for (const auto &[key, value] : m[L"values"].Members())
            ok = library_.SetValue(instance, key, value.Str(), step) && ok;
        Edited(ok, live, seq);
    } else if (op == L"clear") {
        std::vector<std::wstring> keys;
        for (const json::Value &k : m[L"keys"].Items()) keys.push_back(k.Str());
        Edited(library_.ClearValues(instance, keys), false, seq);
    } else if (op == L"visible") {
        Edited(library_.SetVisible(instance, m[L"on"].Bool()), false, seq);
    } else if (op == L"add") {
        // On top of the stack, or at place `to` of it from the bottom: one step to undo either way.
        std::optional<size_t> to;
        if (!m[L"to"].IsNull()) to = (size_t)std::clamp(m[L"to"].Num(), 0.0, 1000.0);
        const std::wstring id = library_.AddInstance(m[L"component"].Str(), to);
        if (!id.empty()) {
            json::Writer w;
            w.BeginObject().Member(L"type", L"added").Member(L"instance", id).EndObject();
            Send(w);
        }
        Edited(!id.empty(), false, seq);
    } else if (op == L"removeInstance") {
        Edited(library_.RemoveInstance(instance), false, seq);
    } else if (op == L"addPart") {
        // Another instance of a plugin's part (plugin.h Instance); the page selects it.
        const std::wstring id = library_.AddPart(m[L"part"].Str());
        if (!id.empty()) {
            json::Writer w;
            w.BeginObject().Member(L"type", L"partAdded").Member(L"instance", id).EndObject();
            Send(w);
        }
        Edited(!id.empty(), false, seq);
    } else if (op == L"removePart") {
        Edited(library_.RemovePart(instance), false, seq);
    } else if (op == L"move") {
        // An item of the open theme's stack, a component or a layer, to place `to` of it from the bottom,
        // or as near as it may go. The stack it comes to is answered before the state.
        const std::wstring item = m[L"item"].Str();
        const size_t to = (size_t)std::clamp(m[L"to"].Num(), 0.0, 1000.0);
        // A layer of the project's scene is moved there, past others too.
        const bool scenes = library_.stores().LayersPass(library_.open()) && library_.Edited(library_.open()).FindLayer(item);
        const bool moved = scenes ? projects_.MoveTo(library_, item, to) : library_.MoveTo(item, to);
        if (scenes && moved && projects_.StackChanged()) ShowStage();
        const std::vector<std::wstring> stack =
            library_.open().empty() ? std::vector<std::wstring>() : library_.Edited(library_.open()).Stack();
        const auto at = std::find(stack.begin(), stack.end(), item);
        json::Writer w;
        w.BeginObject().Member(L"type", L"moved").Member(L"item", item);
        w.Member(L"to", at == stack.end() ? -1 : (int)(at - stack.begin())).Member(L"seq", seq);
        w.Key(L"stack").BeginArray();
        for (const std::wstring &id : stack) w.String(id);
        w.EndArray().EndObject();
        Send(w);
        Edited(moved, false, seq);
    } else if (op == L"copyComponents") {
        // The open theme is unchanged, so its picture stays; the targets' pictures follow their
        // revisions in the state.
        std::vector<std::wstring> targets;
        for (const json::Value &t : m[L"themes"].Items()) targets.push_back(t.Str());
        const int copied = library_.CopyComponents(targets);
        if (copied < 0) Problem(i18n::Tr("msg.components_too_large"));
        else if (copied > 0 && Save()) {
            const ThemeEntry *one = nullptr;
            for (const std::wstring &t : targets)
                if (copied == 1 && t != library_.open() && (one = library_.Entry(t))) break;
            Toast(one ? i18n::Tr("msg.components_copied_one", {{L"name", one->name}})
                      : i18n::Tr("msg.components_copied", {{L"n", std::to_wstring(copied)}}));
        }
        SendState();
    } else if (op == L"wallpaper") {
        // The components' colours chosen for the old wallpaper follow the new one.
        const Rechosen rechosen = Rechoose(m[L"ref"].Str());
        Edited(library_.SetWallpaper(m[L"ref"].Str(), &rechosen), false, seq);
    } else if (op == L"wake") {
        WakeStyle style = WakeStyle::Fade;
        Edited(Parse(m[L"value"].Str(), &style) && library_.SetWake(style), false, seq);
    } else if (op == L"wakeSeconds") {
        Edited(library_.SetWakeSeconds((float)m[L"value"].Num(), gesture), false, seq);
    } else if (op == L"fit") {
        Scaling fit;
        Edited(Parse(m[L"value"].Str(), &fit) && library_.SetFit(fit), false, seq);
    } else if (op == L"focus") {
        Focus focus;
        Edited(ParseFocus(m[L"value"].Str(), &focus) && library_.SetFocus(focus, gesture), live, seq);
    } else if (op == L"brightness") {
        Edited(library_.SetBrightness((float)m[L"value"].Num(), gesture), false, seq);
    } else if (op == L"blur") {
        Edited(library_.SetBlur((float)m[L"value"].Num(), gesture), false, seq);
    } else if (op == L"crossfade") {
        Edited(library_.SetCrossfade((float)m[L"value"].Num(), gesture), false, seq);
    } else if (op == L"material") {
        Edited(library_.SetMaterial(m[L"value"].Str()), false, seq);
    } else if (op == L"interactive") {
        Edited(library_.SetInteractive(m[L"on"].Bool()), false, seq);
    } else if (op == L"stillTake") {
        ChooseStill();
    } else if (op == L"stillReset") {
        Edited(library_.SetStill(L""), false, seq);
    } else if (op == L"greeting") {
        Edited(library_.SetGreeting(m[L"on"].Bool()), false, seq);
    } else if (op == L"greetingVolume") {
        Edited(library_.SetGreetingVolume((float)m[L"value"].Num(), gesture), false, seq);
    } else if (op == L"greetingSounds") {
        std::vector<std::wstring> refs;
        for (const json::Value &r : m[L"sounds"].Items()) refs.push_back(r.Str());
        Edited(library_.SetGreetingSounds(refs), false, seq);
    } else if (op == L"greetingAdd") {
        Edited(library_.AddGreetingSound(m[L"ref"].Str()), false, seq);
    } else if (op == L"greetingReset") {
        Edited(library_.ResetGreeting(), false, seq);
    } else if (op == L"greetingImport") {
        ImportSound(false);
    } else if (op == L"music") {
        Edited(library_.SetMusic(m[L"ref"].Str()), false, seq);
    } else if (op == L"musicVolume") {
        Edited(library_.SetMusicVolume((float)m[L"value"].Num(), gesture), false, seq);
    } else if (op == L"musicCrossfade") {
        Edited(library_.SetMusicCrossfade((float)m[L"value"].Num(), gesture), false, seq);
    } else if (op == L"musicReset") {
        Edited(library_.ResetMusic(), false, seq);
    } else if (op == L"musicImport") {
        ImportSound(true);
    } else if (op == L"importPageFile") {
        ImportPageFile(m[L"key"].Str());
    } else if (op == L"importSound") {
        // A plugin's sound setting (plugin.h).
        if (!m[L"key"].Str().empty()) ImportSound(true, m[L"key"].Str());
    } else if (op == L"importFont") {
        ImportFont(instance, m[L"key"].Str());
    } else if (op == L"importPicture") {
        ImportPicture(instance, m[L"key"].Str());
    } else if (op == L"removeFont") {
        RemoveFont(m[L"id"].Str());
    } else if (op == L"retryWallpaper") {
        RetryWallpaper(m[L"id"].Str());
    } else if (op == L"reset") {
        Edited(library_.Reset(), false, seq);
    } else if (op == L"undo") {
        Edited(library_.Undo(), false, seq);
    } else if (op == L"redo") {
        Edited(library_.Redo(), false, seq);
    } else if (op == L"cancel") {
        library_.Cancel((int)m[L"gesture"].Num());
        Edited(true, false, seq);
    } else if (op == L"commit") {
        Edited(true, false, seq);
    } else if (op == L"global") {
        const std::wstring key = m[L"key"].Str();
        if (const int shown = (int)m[L"shown"].Num()) shown_ = shown;
        if (library_.SetGlobal(key, m[L"value"].Str()) && Save() && key == L"tray") {
            if (library_.settings().tray) StartTray();
            else CloseTray();
        }
        if (!library_.open().empty()) RenderPreview();
        SendState();
        if (!library_.open().empty()) SendPreview(seq);
    } else if (op == L"import") {
        // The kind chosen on the page; a message without one gets every kind, as before.
        Import(false, importable::KindNamed(m[L"kind"].Str()));
    } else if (op == L"importWallpaper") {
        Import(true);
    } else if (op == L"importWeb") {
        ImportWebFolder(m[L"interactive"].Bool());
    } else if (op == L"installPlugin") {
        PickPlugin();
    } else if (op == L"updatePlugin") {
        PickPlugin(m[L"id"].Str());
    } else if (op == L"pluginWarning") {
        // The warning before a plugin's program comes in: confirmed, or not.
        ConfirmPlugins(m[L"accept"].Bool());
    } else if (op == L"capabilities") {
        // What the components coming in can do: confirmed, or not.
        ConfirmCapabilities(m[L"accept"].Bool());
    } else if (op == L"removePlugin") {
        RemovePlugin(m[L"id"].Str());
    } else if (op == L"pluginLog") {
        ShowPluginLog(m[L"id"].Str());
    } else if (op == L"cancelImport") {
        // The busy bar's Cancel, for whichever of the two is under way.
        if (importing_) cancel_ = true;
        if (exporting_) exportCancel_ = true;
    } else if (op == L"workshop") {
        FindWorkshop();
    } else if (op == L"importWorkshop") {
        ImportWorkshop(m[L"items"], m[L"wallpaper"].Bool(), m[L"interactive"].Bool());
    } else if (op == L"importComponent") {
        ImportComponent(m[L"add"].Bool());
    } else if (op == L"removeComponent") {
        RemoveComponent(m[L"component"].Str());
    } else if (op == L"addComponentTo") {
        AddComponentTo(m[L"component"].Str(), m[L"theme"].Str());
    } else if (op == L"componentLog") {
        SendComponentLog(m[L"component"].Str());
    } else if (op == L"copy") {
        CopyTheme(m[L"theme"].Str(), m[L"name"].Str());
    } else if (op == L"rename") {
        RenameTheme(m[L"theme"].Str(), m[L"name"].Str());
    } else if (op == L"credit") {
        CreditTheme(m[L"theme"].Str(), m[L"author"].Str(), {m[L"name"].Str(), m[L"workshop"].Str()});
    } else if (op == L"remove") {
        RemoveTheme(m[L"theme"].Str());
    } else if (op == L"export") {
        // With `pictures` and `fonts` once the person has said whether the theme's pictures go with it, and
        // its font files beside it.
        ExportTheme(m[L"theme"].Str(), m[L"pictures"], m[L"fonts"].Bool());
    } else if (op == L"exportPreview") {
        ExportPreview(m[L"theme"].Str());
    } else if (op == L"switch") {
        Switch(m[L"on"].Bool());
    } else if (op == L"logs") {
        ShellExecuteW(hwnd_, L"open", paths::LogDir().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    } else if (op == L"exportDiagnostics") {
        ExportDiagnostics();
    } else if (op == L"showDiagnostics") {
        ShowDiagnostics();
    } else if (op == L"language") {
        // The person's own choice, or none to follow Windows, which is stored as a choice of its own so
        // that it outranks the installer's language; everything is said again in it.
        const std::wstring tag = m[L"tag"].Str();
        i18n::Lang lang;
        if (!tag.empty() && !i18n::FromTag(tag, &lang)) return;
        const DWORD e = i18n::SetUserChoice(tag.empty() ? std::wstring(i18n::kFollowWindows) : tag);
        if (e != ERROR_SUCCESS) ALOG(L"language: not stored (%lu)", e);
        i18n::Use(i18n::Preferred());
        if (!paths::Sandbox().empty()) {
            SetWindowTextW(hwnd_, paths::SandboxTitle().c_str());
            frame_.Tell();
        }
        SendEnvironment();
        SendState();
    } else if (op == L"link") {
        // The project's pages and the licences, by name: the page cannot open anything else.
        const std::wstring to = m[L"to"].Str(), dir = machine::InstallDir();
        const std::wstring project = L"https://github.com/helloyork/AnimeLogon";
        std::wstring target;
        if (to == L"home") target = project;
        else if (to == L"issues") target = project + L"/issues";
        // The site's list of the Editor's tutorials. The site is in Chinese, and in English under /en.
        else if (to == L"tutorials") {
            const i18n::Lang lang = i18n::Current();
            const bool chinese = lang == i18n::Lang::ZhHans || lang == i18n::Lang::ZhHant;
            target = std::wstring(L"https://animelogon.com") + (chinese ? L"" : L"/en") + L"/docs/create/editor#tutorials";
        }
        // Every release, where the last check found them answering (GitCode's mirror or GitHub); before
        // any answer, the mirror for Chinese, which is where people GitHub is closed to read.
        else if (to == L"releases") {
            const i18n::Lang lang = i18n::Current();
            const bool mirror = lang == i18n::Lang::ZhHans || lang == i18n::Lang::ZhHant;
            target = update_.place ? update_.place->releases : (mirror ? updates::kGitCode : updates::kGitHub).releases;
        }
        // The newer version's setup program, and its release page, at the place that sent it just now.
        else if (to == L"update") target = update_.download;
        else if (to == L"updatePage") target = update_.page;
        // The Discover page's button: the link discover.json named (checked again: nothing else opens).
        else if (to == L"discover" && updates::IsDiscoverLink(discover_.content.link)) target = discover_.content.link;
        else if (to == L"license")
            target = !dir.empty() && GetFileAttributesW((dir + L"\\LICENSE.txt").c_str()) != INVALID_FILE_ATTRIBUTES
                         ? dir + L"\\LICENSE.txt" : project + L"/blob/master/LICENSE";
        else if (to == L"notices")
            target = !dir.empty() && GetFileAttributesW((dir + L"\\licenses").c_str()) != INVALID_FILE_ATTRIBUTES
                         ? dir + L"\\licenses" : project + L"/tree/master/vendor";
        else if (to == L"geonames") target = L"https://www.geonames.org/";  // where the place list comes from (places.h)
        else if (to == L"graphics") target = L"ms-settings:display-advancedgraphics";  // Windows' graphics settings (gpu.h)
        // A theme's credit's Steam Workshop item, by its id alone (theme.h), on Steam's site.
        else if (to == L"workshop" && theme::IsWorkshopId(m[L"item"].Str()))
            target = L"https://steamcommunity.com/sharedfiles/filedetails/?id=" + m[L"item"].Str();
        if (!target.empty()) ShellExecuteW(hwnd_, L"open", target.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    } else if (op == L"checkUpdates") {
        // The person's switch for the check; turned on, it asks now.
        const bool on = m[L"on"].Bool();
        const DWORD e = updates::SetEnabled(on);
        if (e != ERROR_SUCCESS) ALOG(L"update: the switch was not stored (%lu)", e);
        if (on) CheckForUpdate();
        SendEnvironment();
    } else if (op == L"discover") {
        // The Discover page without Steam: discover.json is read the first time, then its answer is
        // kept for the run. The Steam edition shows the Workshop there instead.
        if (steam_ || editor_) return;
        if (discover_.done) SendDiscover();
        else if (!discoverCheck_) {
            // In the sandbox, ANIMELOGON_FAKE_DISCOVER may name a file read instead, to try out its states.
            std::wstring file;
            wchar_t named[MAX_PATH * 2] = L"";
            const DWORD n = GetEnvironmentVariableW(L"ANIMELOGON_FAKE_DISCOVER", named, ARRAYSIZE(named));
            if (!paths::Sandbox().empty() && n && n < ARRAYSIZE(named)) file = named;
            // GitCode's copy first in Chinese, as the update check asks (CheckForUpdate).
            const i18n::Lang lang = i18n::Current();
            const bool mirrorFirst = lang == i18n::Lang::ZhHans || lang == i18n::Lang::ZhHant;
            discoverCheck_ = std::make_unique<updates::DiscoverCheck>(L"" ANIMELOGON_VERSION, mirrorFirst, file, hwnd_, kDiscoverDone);
        }
    } else if (op == L"uninstall") {
        if (!paths::Sandbox().empty()) {
            Problem(i18n::Tr("msg.sandbox.uninstall"));
            return;
        }
        const std::wstring dir = machine::InstallDir();
        if (!dir.empty()) ShellExecuteW(hwnd_, L"runas", (dir + L"\\uninstall.exe").c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }
}

// Asks whether a newer version is out (updates.h), unless the person turned that off; a check
// still running is stopped first. The answer arrives as kUpdateDone.
void Host::CheckForUpdate() {
    if (!updates::Enabled()) return;
    updateCheck_.reset();
    update_ = {};
    const i18n::Lang lang = i18n::Current();
    const bool mirrorFirst = lang == i18n::Lang::ZhHans || lang == i18n::Lang::ZhHant;
    updateCheck_ = std::make_unique<updates::Check>(L"" ANIMELOGON_VERSION, mirrorFirst, hwnd_, kUpdateDone);
}

// Tells the Discover page what discover.json said: its line and its button's label by language, and
// whether it has a link and whether that is Steam's store; the link itself stays here (op "link").
void Host::SendDiscover() {
    const updates::DiscoverContent &c = discover_.content;
    json::Writer w;
    w.BeginObject().Member(L"type", L"discoverState").Member(L"host", discover_.host);
    const auto lines = [&](const wchar_t *key, const std::vector<std::pair<std::wstring, std::wstring>> &of) {
        w.Key(key).BeginObject();
        for (const auto &[tag, line] : of) w.Member(tag, line);
        w.EndObject();
    };
    lines(L"text", c.text);
    lines(L"button", c.button);
    w.Member(L"link", !c.link.empty()).Member(L"steam", updates::IsStoreLink(c.link)).EndObject();
    Send(w);
}

// --- what needs the elevated helper ----------------------------------------------------------

bool Host::Hold(UINT msg) {
    if (!commit::Elevating()) return false;
    held_.push_back(msg);
    SetTimer(hwnd_, kHeldTimer, 100, nullptr);
    return true;
}

void Host::ReleaseHeld() {
    if (commit::Elevating()) return;
    KillTimer(hwnd_, kHeldTimer);
    // A page message's own message stays at the front of inbox_ until its post comes round again.
    for (UINT msg : held_) PostMessageW(hwnd_, msg, 0, 0);
    held_.clear();
}

bool Host::RefuseWhileBusy() {
    // A plugin waiting for its warning to be answered is an import not yet over, as is a component
    // waiting for what it can do to be confirmed.
    if (!pendingPlugins_.empty() || !pendingComponent_.dir.empty()) {
        Toast(i18n::Tr("msg.import_busy"));
        return true;
    }
    if (!importing_ && !exporting_) return false;
    Toast(i18n::Tr(importing_ ? "msg.import_busy" : previewing_ ? "msg.preview_busy" : publishing_ ? "msg.publish_busy" : "msg.export_busy"));
    return true;
}

void Host::CloseNow() {
    KillTimer(hwnd_, kCloseTimer);
    SavePlacement(editor_, hwnd_);
    DestroyWindow(hwnd_);
}

bool Host::CloseCancels() {
    const std::string what = importing_ ? "app.close_importing" : publishing_ ? "app.close_publishing" : "app.close_exporting";
    const std::wstring instruction = i18n::Tr(what), detail = i18n::Tr(what + ".detail");
    const std::wstring close = i18n::Tr(what + ".close"), keep = i18n::Tr(what + ".keep");
    constexpr int kClose = 100, kKeep = 101;
    const TASKDIALOG_BUTTON buttons[] = {{kClose, close.c_str()}, {kKeep, keep.c_str()}};
    TASKDIALOGCONFIG config{};
    config.cbSize = sizeof config;
    config.hwndParent = hwnd_;
    // Esc and the title bar's close button keep the window, as Keep importing (exporting, uploading) does.
    config.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_POSITION_RELATIVE_TO_WINDOW;
    config.pszWindowTitle = L"AnimeLogon";
    config.pszMainIcon = TD_WARNING_ICON;
    config.pszMainInstruction = instruction.c_str();
    config.pszContent = detail.c_str();
    config.cButtons = ARRAYSIZE(buttons);
    config.pButtons = buttons;
    config.nDefaultButton = kKeep;
    int pressed = kKeep;
    askingToClose_ = true;
    const HRESULT hr = TaskDialogIndirect(&config, &pressed, nullptr, nullptr);
    askingToClose_ = false;
    if (FAILED(hr)) ALOG(L"close: the question could not be asked (0x%08lX)", (unsigned long)hr);
    return SUCCEEDED(hr) && pressed == kClose;
}

void Host::Import(bool wallpaper, importable::Kind kind) {
    if (RefuseWhileBusy()) return;
    const std::vector<importable::Filter> filters = wallpaper ? importable::WallpaperFilters() : importable::ThemeFilters(kind);
    ALOG(L"import: %s, file dialog opens on %s", wallpaper ? L"wallpaper" : importable::NameOf(kind), filters[0].patterns.c_str());
    const std::wstring source = PickFile(hwnd_, FiltersOf(filters).c_str(), nullptr, false, L"");
    if (source.empty()) return;
    StartImport({{source, L"", L""}}, wallpaper);
}

void Host::ImportWebFolder(bool interactive) {
    if (RefuseWhileBusy()) return;
    // Its own memory of where it was last, apart from the program's other file dialogs.
    static constexpr GUID kWebFolder = {0x3b8e6a41, 0x27d4, 0x4f19, {0x8c, 0x52, 0x6e, 0x0d, 0x93, 0xa7, 0x1f, 0x48}};
    const std::wstring folder = PickFolder(hwnd_, i18n::Tr("web_import.pick_folder"), kWebFolder, FOLDERID_Downloads);
    if (folder.empty()) return;
    ALOG(L"import: %s, picked as a web wallpaper%s", folder.c_str(), interactive ? L" that takes clicks" : L"");
    ImportJob j{folder, L"", L""};
    j.web = true;
    j.interactive = interactive;
    StartImport({std::move(j)}, false);
}

void Host::OpenPackages() {
    std::vector<std::wstring> given = std::move(opening_);
    opening_.clear();
    const bool asked = std::exchange(openAsked_, false);
    if (given.empty()) return;
    for (const std::wstring &p : given) ALOG(L"import: %s, from the command line", p.c_str());
    if (RefuseWhileBusy()) return;
    // The library, where an imported theme shows up, put in use, as after the library's own import;
    // when only plugins are given, the settings page, where they are installed from and listed; when
    // only component packages are, the component library, where they are listed.
    const auto only = [&](bool (*is)(std::wstring_view)) { return std::all_of(given.begin(), given.end(), [&](const std::wstring &p) { return is(p); }); };
    const bool onlyPlugins = only(IsPluginPath), onlyComponents = only(IsComponentPackagePath);
    json::Writer w;
    w.BeginObject().Member(L"type", L"show").Member(L"what", onlyPlugins ? L"plugins" : onlyComponents ? L"components" : L"library").EndObject();
    Send(w);
    // A file not named as a theme package, a plugin or a component package is refused unread, with
    // the message the import gives a file that is not a theme package. A component is confirmed and
    // installed on its own, one at a time: a double click opens one file, and any other component
    // given with it, or with themes, is left as an import still running leaves what it is given.
    std::vector<ImportJob> jobs;
    std::wstring component, problems;
    const std::wstring invalid = i18n::Tr("package.error.invalid");
    const auto refuse = [&](const std::wstring &p, const std::wstring &why) {
        if (given.size() == 1) problems = why;
        else problems += L"\n" + i18n::Tr("msg.not_imported.item", {{L"name", p.substr(p.find_last_of(L"\\/") + 1)}, {L"why", why}});
    };
    for (const std::wstring &p : given) {
        if (IsPackagePath(p)) jobs.push_back({p, L"", L""});
        else if (IsPluginPath(p)) {
            ImportJob j{p, L"", L""};
            j.plugin = true;
            jobs.push_back(std::move(j));
        } else if (!IsComponentPackagePath(p)) refuse(p, invalid);
    }
    for (const std::wstring &p : given)
        if (IsComponentPackagePath(p)) {
            if (component.empty() && jobs.empty()) component = p;
            else refuse(p, i18n::Tr("msg.import_busy"));
        }
    const size_t taken = jobs.size() + (component.empty() ? 0 : 1);
    if (!problems.empty())
        Problem(given.size() == 1 ? problems : i18n::Tr("msg.not_imported", {{L"n", std::to_wstring(given.size() - taken)}}) + problems);
    if (!taken) return;
    // Running as an administrator (a window that could not start itself again without, main.cpp),
    // the import asks nothing, and the window takes requests from programs running with less (Create):
    // what another program asked for is confirmed here instead, in this window, which programs
    // running with less cannot click.
    if (asked && paths::Sandbox().empty() && machine::IsElevated()) {
        std::vector<std::wstring> files;
        for (const ImportJob &j : jobs) files.push_back(j.source);
        if (!component.empty()) files.push_back(component);
        if (!ConfirmOpen(files)) {
            ALOG(L"import: declined");
            return;
        }
    }
    if (!component.empty()) return ImportComponentFile(component, false);
    StartImport(std::move(jobs), false);
}

bool Host::ConfirmOpen(const std::vector<std::wstring> &files) {
    std::wstring list;
    for (const std::wstring &f : files) list += (list.empty() ? L"" : L"\n") + f;
    const std::wstring instruction = i18n::Tr("app.open_asked"), detail = i18n::Tr("app.open_asked.detail", {{L"files", list}});
    const std::wstring import = i18n::Tr("dialog.import.title"), cancel = i18n::Tr("button.cancel");
    constexpr int kImport = 100, kCancel = 101;
    const TASKDIALOG_BUTTON buttons[] = {{kImport, import.c_str()}, {kCancel, cancel.c_str()}};
    TASKDIALOGCONFIG config{};
    config.cbSize = sizeof config;
    config.hwndParent = hwnd_;
    // Esc and the title bar's close button cancel, as Cancel does, which is also the default.
    config.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_POSITION_RELATIVE_TO_WINDOW;
    config.pszWindowTitle = L"AnimeLogon";
    config.pszMainIcon = TD_SHIELD_ICON;
    config.pszMainInstruction = instruction.c_str();
    config.pszContent = detail.c_str();
    config.cButtons = ARRAYSIZE(buttons);
    config.pButtons = buttons;
    config.nDefaultButton = kCancel;
    int pressed = kCancel;
    const HRESULT hr = TaskDialogIndirect(&config, &pressed, nullptr, nullptr);
    if (FAILED(hr)) ALOG(L"import: the question could not be asked (0x%08lX)", (unsigned long)hr);
    return SUCCEEDED(hr) && pressed == kImport;
}

void Host::PickPlugin(const std::wstring &expect) {
    if (RefuseWhileBusy()) return;
    if (!expect.empty() && !library_.IsPlugin(expect)) return;
    // Only plugins are listed: whatever is picked here is installed as one.
    const std::wstring source = PickFile(hwnd_, Filters({{i18n::Tr("filter.plugins"), L"*.alplugin"}}).c_str(), nullptr, false, L"");
    if (source.empty()) return;
    ALOG(L"import: %s, picked as a plugin%s%s", source.c_str(), expect.empty() ? L"" : L" to update ", expect.c_str());
    ImportJob j{source, L"", L""};
    j.plugin = true;
    expectPlugin_ = expect;
    StartImport({std::move(j)}, false);
}

void Host::StartImport(std::vector<ImportJob> jobs, bool wallpaper) {
    if (jobs.empty() || RefuseWhileBusy()) return;
    for (ImportJob &j : jobs) {
        // A web wallpaper's staging is as large as its folder, and a theme package may hold one (its
        // wallpaper.alweb is known only once the package is open): on the install drive where it can be.
        j.dir = staging::NewImportDir(j.web || IsPackagePath(j.source));
        if (j.dir.empty()) {
            for (const ImportJob &made : jobs)
                if (!made.dir.empty()) secure::RemoveTree(made.dir);
            Problem(i18n::Tr("msg.temp_dir", {{L"path", paths::UserDataDir() + L"\\import"}}));
            return;
        }
    }
    // A scene brought in for a theme's wallpaper comes as a theme of its own.
    // So does a web wallpaper.
    importWallpaper_ = wallpaper && jobs.size() == 1 && !EndsWith(jobs[0].source, L".alscene") && !jobs[0].web;
    importJobs_ = jobs;
    importResults_.clear();
    cancel_ = false;
    importing_ = true;
    importPermille_ = 0;
    importIndex_ = 0;
    Busy(ImportLabel(), 0);
    worker_ = std::thread([this, jobs = std::move(jobs), wallpaper]() mutable {
        const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        std::vector<staging::Result> results(jobs.size());
        // Who made the Workshop items among them, asked of Steam once for all: a theme of one names its
        // author, and goes in without the name when Steam does not say it in time.
        std::vector<std::wstring> items;
        for (const ImportJob &j : jobs)
            if (!j.origin.credit.workshop.empty()) items.push_back(j.origin.credit.workshop);
        if (!items.empty() && !wallpaper && !cancel_) {
            importAsking_ = true;
            PostMessageW(hwnd_, kImportProgress, 0, 0);
            const std::map<std::wstring, std::wstring> names = steam_authors::Names(items, cancel_);
            for (ImportJob &j : jobs) {
                const auto name = names.find(j.origin.credit.workshop);
                if (name != names.end()) j.origin.author = name->second;
            }
            importAsking_ = false;
        }
        for (size_t i = 0; i < jobs.size() && !cancel_; ++i) {
            const ImportJob &j = jobs[i];
            importIndex_ = (int)i;
            // The bar goes once across for all of them.
            auto progressed = [this, i, n = jobs.size()](double f) {
                importPermille_ = (int)((i + std::clamp(f, 0.0, 1.0)) * 1000 / n);
                PostMessageW(hwnd_, kImportProgress, 0, 0);
            };
            progressed(0);
            if (FAILED(co)) {
                results[i].error = i18n::Tr("msg.com");
                continue;
            }
            const bool scene = EndsWith(j.source, L".alscene");
            const bool package = !wallpaper && EndsWith(j.source, L".altheme");
            results[i] = j.plugin    ? staging::Plugin(j.source, j.dir)
                         : j.component ? staging::Component(j.source, j.dir, j.replaces)
                         : j.web     ? staging::Web(j.source, j.wallpaperEngine, j.dir, cancel_, progressed, j.name, j.origin)
                         : scene     ? staging::Scene(j.source, j.dir, cancel_, progressed)
                         : package   ? staging::Package(j.source, j.dir, cancel_, progressed, j.name)
                         : wallpaper ? staging::Wallpaper(j.source, j.dir, cancel_, progressed, j.name)
                                     : staging::Media(j.source, j.dir, cancel_, progressed, j.name, j.origin);
            // The page shows the message; the log keeps it, with the transcoder's lines before it.
            if (!results[i].ok && !cancel_)
                ALOG(L"import: %s was not staged: %s", j.source.c_str(), results[i].error.c_str());
        }
        if (SUCCEEDED(co)) CoUninitialize();
        importResults_ = std::move(results);
        PostMessageW(hwnd_, kImportDone, 0, 0);
    });
}

// What the busy bar says: the file being staged now, and which of how many when there are several.
std::wstring Host::ImportLabel() const {
    if (importJobs_.empty()) return L"";
    if (importAsking_) return i18n::Tr("busy.asking_steam");
    const size_t i = std::min<size_t>((size_t)importIndex_.load(), importJobs_.size() - 1);
    const ImportJob &j = importJobs_[i];
    const std::wstring name = j.name.empty() ? FileStem(j.source) : j.name;
    std::wstring label = i18n::Tr(j.plugin                                             ? "busy.checking_plugin"
                                  : j.component || (!importWallpaper_ && EndsWith(j.source, L".altheme")) ? "busy.reading"
                                  : j.web || EndsWith(j.source, L".alscene") || staging::LooksLikePicture(j.source) ? "busy.processing"
                                                                                       : "busy.transcoding",
                                  {{L"name", name}});
    if (importJobs_.size() > 1)
        label += i18n::Tr("busy.count", {{L"i", std::to_wstring(i + 1)}, {L"n", std::to_wstring(importJobs_.size())}});
    return label;
}

void Host::ImportStaged() {
    if (worker_.joinable()) worker_.join();
    if (!cancel_.load() && !importWallpaper_) {
        // The themes staged, plugins aside: the components they bring are what may need confirming.
        std::vector<std::wstring> dirs;
        bool components = true;  // nothing but components, from the Workshop
        for (size_t i = 0; i < importJobs_.size() && i < importResults_.size(); ++i)
            if (importResults_[i].ok && !importJobs_[i].plugin) {
                dirs.push_back(importJobs_[i].dir);
                components = components && importJobs_[i].component;
            }
        if (!dirs.empty() && AskCapabilities(dirs, components ? L"component" : L"theme", (int)dirs.size())) {
            // Still an import under way, so nothing else starts; the bar goes while the page asks.
            pendingThemes_ = true;
            Busy(L"", 0);
            ALOG(L"import: %zu package(s) wait for what their components can do to be confirmed", dirs.size());
            return;
        }
    }
    FinishImport();
}

int Host::RunGroups(const std::vector<std::wstring> &groups) {
    int code = commit::kOk;
    std::wstring args;
    size_t commands = 0, runs = 0;
    for (size_t k = 0; k < groups.size() && code == commit::kOk; ++k) {
        args += (args.empty() ? L"" : L" ") + groups[k];
        ++commands;
        const bool last = k + 1 == groups.size();
        if (last || args.size() + 1 + groups[k + 1].size() > kMaxElevatedArgs) {
            ALOG(L"import: %zu package(s) on elevated command line %zu", commands, ++runs);
            code = commit::RunElevated(hwnd_, args);
            args.clear();
            commands = 0;
        }
    }
    return code;
}

void Host::FinishImport() {
    if (worker_.joinable()) worker_.join();
    importing_ = false;
    Busy(L"", 0);
    std::vector<staging::Result> results = std::move(importResults_);
    results.resize(importJobs_.size());
    bool edited = false;
    if (cancel_.load()) {
        // Stopped from the busy bar: nothing staged so far is installed.
        Toast(i18n::Tr("msg.import_cancelled"));
    } else if (importWallpaper_) {
        const staging::Result &r = results[0];
        if (r.ok) {
            const std::wstring id = NewWallpaperId();
            const int code = commit::RunElevated(hwnd_, L"--commit-wallpaper " + id + L" " + commit::Quote(importJobs_[0].dir));
            if (code == commit::kOk) {
                library_.Reload();
                pictures_.Forget();
                // Brought in from a theme's page, for that theme.
                if (!library_.open().empty()) {
                    const Rechosen rechosen = Rechoose(id);
                    edited = library_.SetWallpaper(id, &rechosen);
                }
                Toast(i18n::Tr("msg.imported_wallpaper", {{L"name", r.name}}));
            } else if (code == commit::kDeclined) {
                Toast(i18n::Tr("msg.import_cancelled"));
            } else {
                Problem(i18n::Tr("msg.import_write.wallpaper", {{L"log", paths::LogPath(L"config.log")}}));
            }
        } else {
            Problem(r.error.empty() ? i18n::Tr("msg.import_failed") : r.error);
        }
    } else {
        std::vector<size_t> staged, plugins, components;
        std::wstring problems;  // what could not be staged, a line each
        for (size_t i = 0; i < results.size(); ++i) {
            if (results[i].ok) {
                (importJobs_[i].plugin ? plugins : importJobs_[i].component ? components : staged).push_back(i);
                continue;
            }
            const std::wstring why = results[i].error.empty() ? i18n::Tr("msg.import_failed") : results[i].error;
            // A Workshop item's card says it too, until it is tried again.
            if (!importJobs_[i].item.empty() && !cancel_.load()) steamProblems_[importJobs_[i].item] = why;
            if (results.size() == 1) problems = why;
            else {
                const ImportJob &j = importJobs_[i];
                problems += L"\n" + i18n::Tr("msg.not_imported.item", {{L"name", j.name.empty() ? FileStem(j.source) : j.name}, {L"why", why}});
            }
        }
        if (!plugins.empty()) InstallPlugins(plugins, results);
        if (!components.empty()) InstallComponents(components, results);
        if (!staged.empty()) {
            const std::set<std::wstring> before = InstalledThemeIds();
            // All of them on one prompt, unless they are more than one command line holds. An
            // update goes in together with taking away the theme it replaces, on the same line.
            std::vector<std::wstring> groups;
            const steam_workshop::Reuse reuse = StagedReuse(staged);
            for (size_t k = 0; k < staged.size(); ++k) {
                const ImportJob &j = importJobs_[staged[k]];
                groups.push_back(L"--commit-package " + commit::Quote(j.dir) + ReplaceCommands(j, reuse));
            }
            const int code = RunGroups(groups);
            // The new themes are the entries that were not there before.
            std::vector<std::wstring> added;
            for (const std::wstring &id : InstalledThemeIds())
                if (!before.count(id)) added.push_back(id);
            library_.Reload();
            pictures_.Forget();
            // A web wallpaper brought in to take clicks: each new theme of one does. One import
            // asks once, for all it brings in.
            if (std::any_of(staged.begin(), staged.end(), [&](size_t k) { return importJobs_[k].web && importJobs_[k].interactive; })) {
                for (const std::wstring &id : added)
                    if (IsWeb(library_, library_.Edited(id).wallpaper)) library_.MakeInteractive(id);
                Save();
            }
            const bool fromSteam = !importJobs_[staged[0]].item.empty();
            const int updates = fromSteam ? RecordSteamInstalls(staged, added, results) : 0;
            if (fromSteam) {
                // Brought in from the Workshop, many or one: what is shown stays as it is, but for an
                // update of a theme in use, which has taken its place.
                if (added.size() == 1) {
                    const ThemeEntry *e = library_.Entry(added[0]);
                    Toast(i18n::Tr(updates ? "msg.steam.updated" : "msg.steam.installed", {{L"name", e ? e->name : results[staged[0]].name}}));
                } else if (!added.empty())
                    Toast(i18n::Tr("msg.imported_many", {{L"n", std::to_wstring(added.size())}}));
            } else if (importJobs_.size() == 1) {
                // What was just imported is what the person wants to see next.
                if (code == commit::kOk) {
                    // One theme is put in use at once.
                    const bool applied = added.size() == 1 && library_.Apply(added[0], L"all");
                    if (applied) Save();
                    Toast(i18n::Tr(applied ? "msg.imported_applied" : "msg.imported", {{L"name", results[staged[0]].name}}));
                }
            } else if (!added.empty()) {
                Toast(i18n::Tr("msg.imported_many", {{L"n", std::to_wstring(added.size())}}));
            }
            // What the person should know about what came in, which did not keep it out (a web
            // wallpaper's video it cannot play, say).
            if (code == commit::kOk) {
                std::wstring notes;
                for (size_t k : staged)
                    if (!results[k].warning.empty())
                        notes += (notes.empty() ? L"" : L"\n") + (staged.size() > 1 ? results[k].name + L": " : L"") + results[k].warning;
                if (!notes.empty()) Problem(notes);
            }
            if (code == commit::kDeclined) {
                if (added.empty()) Toast(i18n::Tr("msg.import_cancelled"));
            } else if (code != commit::kOk) {
                Problem(i18n::Tr("msg.import_write.theme", {{L"log", paths::LogPath(L"config.log")}}));
            }
        }
        if (!problems.empty())
            Problem(results.size() == 1 ? problems : i18n::Tr("msg.not_imported", {{L"n", std::to_wstring(results.size() - staged.size() - components.size())}}) + problems);
    }
    // Best effort; each holds only its own staging. A plugin waiting for its warning keeps its own.
    for (const ImportJob &j : importJobs_)
        if (!j.dir.empty()) secure::RemoveTree(j.dir);
    importJobs_.clear();
    expectPlugin_.clear();
    if (steam_ && !steamShown_.empty()) SendSteamItems();
    if (edited) Edited(true, false, 0);
    else SendState();
}

// The installed wallpaper of `id`, or null.
static const WallpaperInfo *InstalledWallpaper(const Library &library, const std::wstring &id) {
    for (const WallpaperInfo &w : library.wallpapers())
        if (w.id == id) return &w;
    return nullptr;
}

void Host::InstallPlugins(const std::vector<size_t> &which, const std::vector<staging::Result> &results) {
    std::vector<std::wstring> notes;
    std::wstring problems;
    auto problem = [&](const std::wstring &text) { problems += (problems.empty() ? L"" : L"\n") + text; };
    for (size_t i : which) {
        const staging::Result &r = results[i];
        // Picked as the update of one installed plugin: a file of another is not taken for it.
        if (!expectPlugin_.empty() && r.plugin != expectPlugin_) {
            ALOG(L"import: plugin %s is not %s, whose update was picked", r.plugin.c_str(), expectPlugin_.c_str());
            problem(i18n::Tr("msg.plugin.not_this", {{L"name", r.name}, {L"expected", library_.WallpaperName(expectPlugin_)}}));
            continue;
        }
        // Each plugin is installed once, as the wallpaper of its own id: a newer version replaces
        // it, the same version is left as it is, and an older one is not taken. The elevated helper
        // decides the same again; this spares the warning and the prompt where nothing would be written.
        const WallpaperInfo *have = InstalledWallpaper(library_, r.plugin);
        if (have && have->kind != WallpaperKind::Plugin) {
            ALOG(L"import: plugin %s: the id is another wallpaper's", r.plugin.c_str());
            problem(i18n::Tr("plugin.error.invalid"));
            continue;
        }
        if (have) {
            const int order = plugin::CompareVersions(r.version, have->pluginVersion);
            if (order == 0) {
                ALOG(L"import: plugin %s %s is installed already", r.plugin.c_str(), r.version.c_str());
                notes.push_back(i18n::Tr("msg.plugin.same", {{L"name", r.name}, {L"version", r.version}}));
                continue;
            }
            if (order < 0) {
                ALOG(L"import: plugin %s %s is older than the installed %s", r.plugin.c_str(), r.version.c_str(), have->pluginVersion.c_str());
                problem(i18n::Tr("msg.plugin.older", {{L"name", r.name}, {L"version", r.version}, {L"installed", have->pluginVersion}}));
                continue;
            }
        }
        // Kept staged for the warning: FinishImport leaves a job whose directory is taken.
        pendingPlugins_.push_back({importJobs_[i].dir, r, have ? have->pluginVersion : L""});
        importJobs_[i].dir.clear();
    }
    pendingAlone_ = importJobs_.size() == 1;
    std::wstring said;
    for (const std::wstring &n : notes) said += (said.empty() ? L"" : L"\n") + n;
    if (!said.empty()) Toast(said);
    if (!problems.empty()) Problem(problems);
    if (pendingPlugins_.empty()) return;
    // Whatever brings a plugin's program in is warned of first, every time -- a new install and an
    // update alike -- with what the plugin says of itself, and whether AnimeLogon's maintainer signed
    // it. Signed or not, it is the same confirmation, so that confirming one does not become a habit.
    // The administrator's prompt comes only once the person has confirmed it.
    json::Writer w;
    w.BeginObject().Member(L"type", L"pluginWarning").Key(L"plugins").BeginArray();
    for (const PendingPlugin &p : pendingPlugins_) {
        w.BeginObject().Member(L"id", p.result.plugin).Member(L"name", p.result.name).Member(L"version", p.result.version);
        w.Member(L"author", p.result.author).Member(L"previous", p.previous).Member(L"verified", p.result.vouched).EndObject();
    }
    w.EndArray().EndObject();
    Send(w);
    ALOG(L"import: %zu plugin(s) wait for the warning to be confirmed", pendingPlugins_.size());
}

namespace {

// `from`, a folder of a staging, moved to be an import directory of its own, which is what one
// elevated command takes (store.h); added to `dirs`. Empty when it cannot be.
std::wstring OwnImportDir(const std::wstring &from, std::vector<std::wstring> *dirs) {
    const std::wstring dir = staging::NewImportDir();
    if (dir.empty()) return L"";
    if (!RemoveDirectoryW(dir.c_str()) || !MoveFileExW(from.c_str(), dir.c_str(), 0)) {
        ALOG(L"import: %s could not be moved to %s (%lu)", from.c_str(), dir.c_str(), GetLastError());
        secure::RemoveTree(dir);
        return L"";
    }
    dirs->push_back(dir);
    return dir;
}

// A --commit-file command for each font file a staging left in stage\fonts\<id>\, each moved to an
// import directory of its own (added to `dirs`), added to `args`; `count` receives how many. False,
// with `bad` the one, when a font cannot be moved.
bool StagedFontArgs(const std::wstring &stage, std::vector<std::wstring> *dirs, std::wstring *args, size_t *count,
                    std::wstring *bad) {
    *count = 0;
    WIN32_FIND_DATAW found{};
    const HANDLE h = FindFirstFileW((stage + L"\\fonts\\*").c_str(), &found);
    if (h == INVALID_HANDLE_VALUE) return true;
    std::vector<std::wstring> names;
    do
        if ((found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && files::IsFileId(found.cFileName)) names.push_back(found.cFileName);
    while (FindNextFileW(h, &found));
    FindClose(h);
    for (const std::wstring &id : names) {
        const std::wstring dir = OwnImportDir(stage + L"\\fonts\\" + id, dirs);
        if (dir.empty()) return *bad = id, false;
        *args += L" --commit-file " + commit::Quote(dir) + L" font";
        ++*count;
    }
    return true;
}

// The elevated commands that put the components a plugin brings to the library (plugin.h,
// staging::PluginComponents) there, on its first install and on each update: each under its
// PluginComponentId, after removing the copy an earlier version put there, so that themes using it go
// on using it; then the font files their font settings default to. The import directories they read
// are added to `dirs`, and `ids` receives the components' ids. Empty when it brings none, or they do not
// stage: the plugin is installed all the same, without them.
std::wstring PluginComponentArgs(const std::wstring &pluginDir, const staging::Result &r, std::vector<std::wstring> *dirs,
                                 std::vector<std::wstring> *ids) {
    ids->clear();
    const std::wstring stage = staging::NewImportDir();
    if (stage.empty()) return L"";
    dirs->push_back(stage);
    bool has = false;
    std::vector<std::wstring> names;
    const staging::Result s = staging::PluginComponents(pluginDir + L"\\plugin.alplugin", stage, &names, &has);
    if (!has) return L"";
    auto none = [&](const std::wstring &why) {
        ALOG(L"import: plugin %s: the components it brings are not installed (%s)", r.plugin.c_str(), why.c_str());
        ids->clear();
        return std::wstring();
    };
    if (!s.ok) return none(s.error);
    std::wstring args;
    size_t replaced = 0;
    for (const std::wstring &name : names) {
        const std::wstring dir = OwnImportDir(stage + L"\\components\\" + name, dirs);
        if (dir.empty()) return none(L"components/" + name + L".alcomp could not be staged apart");
        const std::wstring id = PluginComponentId(r.plugin, name);
        if (GetFileAttributesW(ComponentDir(id).c_str()) != INVALID_FILE_ATTRIBUTES) {
            args += L" --remove-component " + id;
            ++replaced;
        }
        args += L" --commit-component " + id + L" " + commit::Quote(dir);
        ids->push_back(id);
    }
    size_t fonts = 0;
    std::wstring bad;
    if (!StagedFontArgs(stage, dirs, &args, &fonts, &bad)) return none(L"font " + bad + L" could not be staged apart");
    ALOG(L"import: plugin %s brings %zu component(s) to the library, %zu in place of an earlier version's, and %zu font file(s)",
         r.plugin.c_str(), ids->size(), replaced, fonts);
    return args;
}

// The elevated commands that make a newly installed plugin's theme `themeId` from the one it comes
// with (plugin.h, staging::PluginTheme): each of its components and font files, then the theme, with
// the plugin as its wallpaper and the plugin's name. The import directories they read are added to
// `dirs`, and `made` receives the theme's id. Empty when the plugin comes with no theme, or the one it
// comes with does not stage, so that it gets the theme with the clock instead.
std::wstring PluginThemeArgs(const std::wstring &pluginDir, const staging::Result &r, const std::wstring &themeId,
                             std::vector<std::wstring> *dirs, std::wstring *made) {
    const std::wstring stage = staging::NewImportDir();
    if (stage.empty()) return L"";
    dirs->push_back(stage);
    bool has = false;
    const staging::Result s = staging::PluginTheme(pluginDir + L"\\plugin.alplugin", stage, r.name, &has);
    if (!has) return L"";
    auto none = [&](const std::wstring &why) {
        ALOG(L"import: plugin %s: the theme it comes with is not used (%s) -- it gets the clock", r.plugin.c_str(), why.c_str());
        return std::wstring();
    };
    if (!s.ok) return none(s.error);
    std::vector<uint8_t> bytes;
    theme::Theme t;
    std::wstring why;
    if (!secure::ReadFileBytes(stage + L"\\theme.xml", &bytes, theme::kMaxBytes) ||
        !theme::Parse(std::string_view((const char *)bytes.data(), bytes.size()), theme::Form::Package, &t, &why))
        return none(L"its staged theme.xml does not read: " + why);
    std::wstring args;
    std::map<std::wstring, std::wstring> ids;
    for (const std::wstring &file : theme::PackageFiles(t)) {
        if (!theme::IsPackageComponentRef(file) || ids.count(file)) continue;
        const std::wstring leaf = file.substr(file.find(L'/') + 1), name = leaf.substr(0, leaf.rfind(L'.'));
        std::wstring dir;
        if (theme::IsPackageFormat2Ref(file)) {
            dir = OwnImportDir(stage + L"\\components\\" + name, dirs);
        } else {
            dir = staging::NewImportDir();
            if (!dir.empty()) {
                dirs->push_back(dir);
                if (!MoveFileExW((stage + L"\\components\\" + leaf).c_str(), (dir + L"\\component.xml").c_str(), 0)) dir.clear();
            }
        }
        if (dir.empty()) return none(file + L" could not be staged apart");
        ids[file] = NewComponentId();
        args += L" --commit-component " + ids[file] + L" " + commit::Quote(dir);
    }
    size_t fonts = 0;
    std::wstring bad;
    if (!StagedFontArgs(stage, dirs, &args, &fonts, &bad)) return none(L"font " + bad + L" could not be staged apart");
    if (!theme::ToInstalled(&t, L"", ids, &why)) return none(why);
    t.wallpaper = r.plugin;
    t.name = r.name.substr(0, 40);
    const std::string text = theme::Normalize(t);
    theme::Theme check;
    const std::wstring dir = staging::NewImportDir();
    if (dir.empty()) return none(L"no import directory");
    dirs->push_back(dir);
    if (!theme::Parse(text, theme::Form::Installed, &check, &why) || !WriteBytes(dir + L"\\theme.xml", text)) return none(why);
    ALOG(L"import: plugin %s comes with a theme: %zu component(s), %zu font file(s)", r.plugin.c_str(), ids.size(), fonts);
    *made = themeId;
    return args + L" --commit-theme " + themeId + L" " + commit::Quote(dir);
}

}  // namespace

void Host::ConfirmPlugins(bool accepted) {
    const std::vector<PendingPlugin> pending = std::move(pendingPlugins_);
    pendingPlugins_.clear();
    if (pending.empty()) return;
    if (!accepted) {
        ALOG(L"import: the plugin warning was not confirmed -- nothing installed");
        for (const PendingPlugin &p : pending) secure::RemoveTree(p.dir);
        Toast(i18n::Tr("msg.plugin.not_installed"));
        return;
    }
    ALOG(L"import: the plugin warning was confirmed for %zu plugin(s)", pending.size());
    struct Planned {
        size_t at;           // in `pending`
        std::wstring theme;  // the id of the theme that comes with it, if one does
        std::vector<std::wstring> components;  // the ids of the components it brings to the library
    };
    std::vector<Planned> planned;
    std::vector<std::wstring> themeDirs, notes;
    std::wstring args, problems;
    auto problem = [&](const std::wstring &text) { problems += (problems.empty() ? L"" : L"\n") + text; };
    for (size_t k = 0; k < pending.size(); ++k) {
        const staging::Result &r = pending[k].result;
        Planned p{k, L"", {}};
        args += (args.empty() ? L"" : L" ") + std::wstring(L"--commit-plugin ") + commit::Quote(pending[k].dir);
        // A theme to put it to use, unless one does already (an update keeps the person's themes).
        bool used = false;
        for (const ThemeEntry &e : library_.themes())
            if (library_.PluginOf(e.id) == r.plugin) used = true;
        // The theme the plugin comes with, when it brings one that stages; otherwise the clock.
        const std::wstring own = used ? L"" : PluginThemeArgs(pending[k].dir, r, NewThemeId(), &themeDirs, &p.theme);
        if (!own.empty()) {
            args += own;
        } else if (!used) {
            theme::Theme t;
            t.name = r.name.substr(0, 40);
            t.wallpaper = r.plugin;
            t.components.push_back({kClockComponent, kClockComponent, true, {}});
            const std::string text = theme::Normalize(t);
            theme::Theme check;
            std::wstring error;
            const std::wstring dir = staging::NewImportDir();
            if (theme::Parse(text, theme::Form::Installed, &check, &error) && !dir.empty() && WriteBytes(dir + L"\\theme.xml", text)) {
                themeDirs.push_back(dir);
                p.theme = NewThemeId();
                args += L" --commit-theme " + p.theme + L" " + commit::Quote(dir);
            } else {
                ALOG(L"import: plugin %s: no theme staged for it (%s)", r.plugin.c_str(), error.c_str());
                if (!dir.empty()) secure::RemoveTree(dir);
            }
        }
        // The components it brings to the library, on an update as on the first install.
        args += PluginComponentArgs(pending[k].dir, r, &themeDirs, &p.components);
        planned.push_back(std::move(p));
    }
    ALOG(L"import: %zu plugin(s) on an elevated command line", planned.size());
    const int code = commit::RunElevated(hwnd_, args);
    for (const std::wstring &dir : themeDirs) secure::RemoveTree(dir);
    for (const PendingPlugin &p : pending) secure::RemoveTree(p.dir);
    library_.Reload();
    pictures_.Forget();
    // The components plugins brought are the library's own, as one imported on its own is: deleting a
    // theme -- the plugin's own, which uninstalls it, included -- never takes them.
    bool marked = false;
    for (const Planned &p : planned)
        for (const std::wstring &id : p.components)
            if (GetFileAttributesW(ComponentDir(id).c_str()) != INVALID_FILE_ATTRIBUTES && library_.MarkStandalone(id)) marked = true;
    if (marked) Save();
    // What is installed now says how it went, whatever the helper's code.
    for (const Planned &p : planned) {
        const staging::Result &r = pending[p.at].result;
        const WallpaperInfo *now = InstalledWallpaper(library_, r.plugin);
        if (!now || now->kind != WallpaperKind::Plugin || now->pluginVersion != r.version) continue;
        if (!pending[p.at].previous.empty()) {
            notes.push_back(i18n::Tr("msg.plugin.updated", {{L"name", r.name}, {L"version", r.version}, {L"previous", pending[p.at].previous}}));
            continue;
        }
        // Brought in alone, it is what the person wants to see next, as an imported theme is.
        const bool applied = !p.theme.empty() && ThemeExists(p.theme) && pendingAlone_ && library_.Apply(p.theme, L"all");
        if (applied) Save();
        notes.push_back(i18n::Tr(applied ? "msg.plugin.installed_applied" : "msg.plugin.installed", {{L"name", r.name}, {L"version", r.version}}));
    }
    if (code == commit::kDeclined) notes.push_back(i18n::Tr("msg.import_cancelled"));
    else if (code != commit::kOk) problem(i18n::Tr("msg.import_write.plugin", {{L"log", paths::LogPath(L"config.log")}}));
    std::wstring said;
    for (const std::wstring &n : notes) said += (said.empty() ? L"" : L"\n") + n;
    if (!said.empty()) Toast(said);
    if (!problems.empty()) Problem(problems);
    SendState();
}

void Host::RemovePlugin(const std::wstring &id) {
    if (!library_.IsPlugin(id)) return;
    // Bound to a theme, it goes with that theme, as deleting the theme takes it.
    for (const ThemeEntry &e : library_.themes())
        if (library_.PluginOf(e.id) == id) return RemoveTheme(e.id);
    const std::wstring name = library_.WallpaperName(id);
    // The components it brought to the library go with it, those a theme uses excepted.
    const std::vector<std::wstring> components = library_.PluginComponentsUnused(id);
    std::wstring args = L"--remove-wallpaper " + id;
    for (const std::wstring &c : components) args += L" --remove-component " + c;
    const int code = commit::RunElevated(hwnd_, args);
    library_.Reload();
    pictures_.Forget();
    bool changed = library_.DropRemovedPlugins();
    for (const std::wstring &c : components)
        if (GetFileAttributesW(ComponentDir(c).c_str()) == INVALID_FILE_ATTRIBUTES && library_.ForgetComponent(c)) changed = true;
    if (changed) Save();
    if (code == commit::kOk) Toast(i18n::Tr("msg.plugin.removed", {{L"name", name}}));
    else if (code == commit::kDeclined) Toast(i18n::Tr("msg.cancelled"));
    else Problem(i18n::Tr("msg.delete_failed"));
    SendState();
}

void Host::ShowPluginLog(const std::wstring &id) {
    if (!IsWallpaperId(id)) return;
    // Written by the program itself, where the logon screen told it to (overlay/src/plugins.cpp).
    const std::wstring log = paths::LogPath((L"plugin-" + id + L".log").c_str());
    if (GetFileAttributesW(log.c_str()) == INVALID_FILE_ATTRIBUTES) {
        Toast(i18n::Tr("msg.plugin.no_log"));
        return;
    }
    ShellExecuteW(hwnd_, L"open", log.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

void Host::SendComponentLog(const std::wstring &id) {
    // A megabyte or two of reading at most: on this thread, as the page asks for it.
    const componentlogs::Report r = componentlogs::Read(id);
    json::Writer w;
    w.BeginObject().Member(L"type", L"componentLog").Member(L"component", id);
    w.Key(L"logs").BeginArray();
    for (const componentlogs::Log &log : r.logs) {
        w.BeginObject().Member(L"side", componentlogs::NameOf(log.side)).Member(L"path", log.path);
        w.Member(L"trimmed", log.trimmed).Member(L"unreadable", log.unreadable);
        w.Key(L"lines").BeginArray();
        for (const std::wstring &line : log.lines) w.String(line);
        w.EndArray().EndObject();
    }
    w.EndArray();
    w.Key(L"crash");
    if (r.crashed)
        w.BeginObject()
            .Member(L"side", componentlogs::NameOf(r.crashSide))
            .Member(L"when", r.crash.when.substr(0, 16))
            .Member(L"why", r.crash.why)
            .EndObject();
    else
        w.Null();
    w.Key(L"backend").BeginObject().Member(L"strikes", r.backend.strikes).Member(L"disabled", r.backend.disabled).EndObject();
    w.Key(L"frontend").BeginObject().Member(L"strikes", r.frontend.strikes).Member(L"disabled", r.frontend.disabled).EndObject();
    w.EndObject();
    Send(w);
}

void Host::FindWorkshop() {
    if (scanning_) return;
    scanning_ = true;
    scanner_ = std::thread([this, folders = workshopFolders_] {
        scanned_ = workshop::Scan(folders);
        PostMessageW(hwnd_, kWorkshopFound, 0, 0);
    });
}

void Host::FoundWorkshop() {
    if (scanner_.joinable()) scanner_.join();
    scanning_ = false;
    workshop_ = std::move(scanned_);
    json::Writer w;
    w.BeginObject().Member(L"type", L"workshop").Member(L"folders", (int)workshop_.folders.size());
    // Web wallpapers are among those that cannot be imported until this build takes them.
    w.Member(L"others", workshop_.others + (staging::kTakesWeb ? 0 : (int)workshop_.webs.size())).Key(L"items").BeginArray();
    auto item = [&](const workshop::Item &v) {
        w.BeginObject().Member(L"id", v.id).Member(L"title", v.title).Member(L"kind", v.web ? L"web" : L"video");
        w.Member(L"base", L"https://" + WorkshopHost(v.folder) + L"/").Member(L"dir", v.dir);
        w.Member(L"video", v.video).Member(L"preview", v.preview).Member(L"bytes", (double)v.bytes);
        if (v.web) w.Member(L"page", v.page);
        w.Member(L"source", workshop_.folders[v.folder].source == workshop::Source::Mine ? L"mine" : L"workshop");
        w.EndObject();
    };
    // Videos and web wallpapers together, in title order as each of them is.
    std::vector<const workshop::Item *> all;
    for (const workshop::Item &v : workshop_.videos) all.push_back(&v);
    if (staging::kTakesWeb)
        for (const workshop::Item &v : workshop_.webs) all.push_back(&v);
    std::stable_sort(all.begin(), all.end(), [](const workshop::Item *a, const workshop::Item *b) {
        return CompareStringEx(LOCALE_NAME_USER_DEFAULT, LINGUISTIC_IGNORECASE, a->title.c_str(), -1, b->title.c_str(), -1, nullptr,
                               nullptr, 0) == CSTR_LESS_THAN;
    });
    for (const workshop::Item *v : all) item(*v);
    w.EndArray().EndObject();
    Send(w);
}

void Host::ImportWorkshop(const json::Value &ids, bool wallpaper, bool interactive) {
    // Only what the last look found: the page names wallpapers, never paths.
    std::vector<ImportJob> jobs;
    for (const json::Value &id : ids.Items()) {
        bool found = false;
        // Its title and Workshop item go into the theme's credit, as it was named there.
        for (const workshop::Item &v : workshop_.videos)
            if (v.id == id.Str()) {
                ImportJob j{workshop_.folders[v.folder].path + L"\\" + v.dir + L"\\" + v.video, v.title, L""};
                j.origin.credit = {v.title, v.workshop};
                jobs.push_back(std::move(j));
                found = true;
                break;
            }
        // A web wallpaper: its whole folder.
        for (const workshop::Item &v : workshop_.webs)
            if (!found && staging::kTakesWeb && v.id == id.Str()) {
                ImportJob j{workshop_.folders[v.folder].path + L"\\" + v.dir, v.title, L""};
                j.web = j.wallpaperEngine = true;
                j.interactive = interactive;
                j.origin.credit = {v.title, v.workshop};
                jobs.push_back(std::move(j));
                break;
            }
        if (wallpaper && !jobs.empty()) break;
    }
    if (jobs.empty()) {
        Problem(i18n::Tr("msg.workshop_missing"));
        return;
    }
    StartImport(std::move(jobs), wallpaper);
}

void Host::ImportComponent(bool add) {
    if (RefuseWhileBusy()) return;
    const std::wstring path = PickFile(hwnd_, FiltersOf(importable::ComponentFilters()).c_str(), L"xml", false, L"");
    if (path.empty()) return;
    ImportComponentFile(path, add);
}

void Host::ImportComponentFile(const std::wstring &path, bool add) {
    if (RefuseWhileBusy()) return;
    ALOG(L"import: component %s", path.c_str());
    const std::wstring dir = staging::NewImportDir();
    if (dir.empty()) {
        Problem(i18n::Tr("msg.temp_dir", {{L"path", paths::UserDataDir() + L"\\import"}}));
        return;
    }
    const staging::Result r = staging::Component(path, dir);
    if (!r.ok) {
        secure::RemoveTree(dir);
        Problem(i18n::Tr("msg.component_invalid", {{L"why", r.error}}));
        return;
    }
    // What it can do beyond showing things is confirmed first, while it waits staged.
    if (AskCapabilities({dir}, L"component", 1)) {
        pendingComponent_ = {dir, r.name, add};
        ALOG(L"import: component %s waits for what it can do to be confirmed", r.name.c_str());
        return;
    }
    CommitComponent({dir, r.name, add});
}

bool Host::AskCapabilities(const std::vector<std::wstring> &dirs, const std::wstring &what, int count) {
    const std::vector<ComponentCapabilities> list = StagedCapabilities(dirs);
    if (list.empty()) return false;
    json::Writer w;
    WriteCapabilities(w, what, count, list);
    Send(w);
    return true;
}

void Host::ConfirmCapabilities(bool accepted) {
    if (!pendingComponent_.dir.empty()) {
        const PendingComponent pending = std::move(pendingComponent_);
        pendingComponent_ = {};
        if (accepted) return CommitComponent(pending);
        ALOG(L"import: what component %s can do was not confirmed -- nothing installed", pending.name.c_str());
        secure::RemoveTree(pending.dir);
        Toast(i18n::Tr("msg.import_cancelled"));
        SendState();
        return;
    }
    if (!pendingThemes_) return;
    pendingThemes_ = false;
    // Not confirmed: the import ends as the busy bar's Cancel ends it, with nothing installed.
    if (!accepted) {
        ALOG(L"import: what the themes' components can do was not confirmed -- nothing installed");
        cancel_ = true;
    }
    FinishImport();
}

void Host::CommitComponent(const PendingComponent &pending) {
    const std::wstring &dir = pending.dir;
    const bool add = pending.add;
    const std::wstring id = NewComponentId();
    const int code = commit::RunElevated(hwnd_, L"--commit-component " + id + L" " + commit::Quote(dir));
    secure::RemoveTree(dir);
    if (code == commit::kOk) {
        library_.Reload();
        // Installed on its own: deleting a theme never takes it (settings.h standalone_components).
        if (library_.MarkStandalone(id)) Save();
        Toast(i18n::Tr("msg.imported_component", {{L"name", pending.name}}));
        if (add && !library_.open().empty()) {
            const std::wstring instance = library_.AddInstance(id);
            if (!instance.empty()) {
                json::Writer w;
                w.BeginObject().Member(L"type", L"added").Member(L"instance", instance).EndObject();
                Send(w);
            }
            Edited(!instance.empty(), false, 0);
            return;
        }
    } else if (code == commit::kDeclined) {
        Toast(i18n::Tr("msg.import_cancelled"));
    } else {
        Problem(i18n::Tr("msg.import_write.component"));
    }
    SendState();
}

void Host::RemoveComponent(const std::wstring &id) {
    if (RefuseWhileBusy() || IsBuiltInComponent(id)) return;
    const auto entry = std::find_if(library_.components().begin(), library_.components().end(),
                                    [&](const ComponentEntry &c) { return c.id == id; });
    if (entry == library_.components().end()) return;
    const std::wstring name = entry->name;
    const int code = commit::RunElevated(hwnd_, L"--remove-component " + id);
    library_.Reload();
    const bool gone = std::none_of(library_.components().begin(), library_.components().end(),
                                   [&](const ComponentEntry &c) { return c.id == id; });
    // The themes that showed it show it as missing until it is installed again; it is no longer
    // one the person installed on their own.
    if (gone && library_.ForgetComponent(id)) Save();
    pictures_.Forget();
    if (code == commit::kOk && gone) Toast(i18n::Tr("msg.component_deleted", {{L"name", name}}));
    else if (code == commit::kDeclined) Toast(i18n::Tr("msg.cancelled"));
    else Problem(i18n::Tr("msg.component_delete_failed", {{L"name", name}}));
    if (!library_.open().empty()) RenderPreview();
    SendState();
    if (!library_.open().empty()) SendPreview(0);
}

void Host::AddComponentTo(const std::wstring &component, const std::wstring &theme) {
    const ThemeEntry *e = library_.Entry(theme);
    if (!e) return;
    const std::wstring name = e->builtIn ? i18n::Label(e->name) : e->name;
    if (library_.AddInstanceTo(theme, component).empty()) {
        Problem(i18n::Tr("msg.component_no_room", {{L"name", name}}));
        return;
    }
    Save();
    Toast(i18n::Tr("msg.component_added", {{L"name", name}}));
    if (library_.open() == theme) RenderPreview();
    SendState();
    if (library_.open() == theme) SendPreview(0);
}

void Host::ImportSound(bool music, const std::wstring &setting) {
    if (RefuseWhileBusy() || library_.open().empty()) return;
    if (!setting.empty()) music = true;  // as long as music may be
    const std::wstring filter =
        Filters({{i18n::Tr("filter.sounds"), L"*.wav;*.mp3;*.m4a;*.aac;*.flac;*.wma;*.ogg;*.opus"}, {i18n::Tr("filter.all"), L"*.*"}});
    // The theme's music takes several files at once, added after those it plays.
    const bool several = music && setting.empty();
    std::vector<std::wstring> picked;
    if (several) picked = PickFiles(hwnd_, filter.c_str());
    else if (std::wstring one = PickFile(hwnd_, filter.c_str(), nullptr, false, L""); !one.empty()) picked.push_back(std::move(one));
    if (picked.empty()) return;
    std::vector<std::wstring> kept;  // the library files they are now, in the order picked
    std::wstring keptName;            // the name of the last of them
    int code = commit::kOk;
    for (const std::wstring &path : picked) {
        const std::wstring dir = staging::NewImportDir();
        if (dir.empty()) {
            Problem(i18n::Tr("msg.temp_dir", {{L"path", paths::UserDataDir() + L"\\import"}}));
            break;
        }
        std::wstring id;
        double seconds = 0;
        // A greeting is a short sound; music may last as long as the library keeps any (files.h).
        // Decoding minutes of it takes a moment, during which the window waits.
        const HCURSOR was = SetCursor(LoadCursorW(nullptr, IDC_WAIT));
        const staging::Result r =
            staging::Sound(path, dir, music ? files::kMaxSoundSeconds : scenegraph::kMaxSoundSeconds, &id, &seconds);
        SetCursor(was);
        if (!r.ok) {
            secure::RemoveTree(dir);
            Problem(r.error);
            continue;  // the others still come in
        }
        // Kept by its content: a file the library has already needs no prompt.
        files::File known;
        code = library_.stores().LoadFile(id, &known) ? commit::kOk
                                                       : commit::RunElevated(hwnd_, L"--commit-file " + commit::Quote(dir) + L" audio");
        secure::RemoveTree(dir);
        if (code != commit::kOk) break;
        kept.push_back(id);
        keptName = r.name;
    }
    if (!kept.empty() && !setting.empty()) {
        Toast(i18n::Tr("msg.sound_set", {{L"name", keptName}}));
        Edited(library_.SetValue(L"wallpaper", setting, kept.front(), 0), false, 0);
        return;
    }
    if (!kept.empty() && music) {
        // Those that came in before one was declined or could not be written are added all the same.
        Toast(kept.size() == 1 ? i18n::Tr("msg.music_added", {{L"name", keptName}})
                               : i18n::Tr("msg.music_added_several", {{L"n", std::to_wstring(kept.size())}}));
        Edited(library_.AddMusic(kept), false, 0);
        if (code == commit::kDeclined) Toast(i18n::Tr("msg.import_cancelled"));
        else if (code != commit::kOk) Problem(i18n::Tr("msg.import_write.sound"));
        return;
    }
    if (!kept.empty()) {
        Toast(i18n::Tr("msg.greeting_added", {{L"name", keptName}}));
        Edited(library_.AddGreetingSound(kept.front()), false, 0);
        return;
    }
    if (code == commit::kDeclined) Toast(i18n::Tr("msg.import_cancelled"));
    else if (code != commit::kOk) Problem(i18n::Tr("msg.import_write.sound"));
    SendState();  // nothing came in; a file that could not be read has said why already
}

void Host::NextPreviewMusic(const std::wstring &theme) {
    // The next of the theme's music files for its lock-screen preview, drawn as the logon screen draws
    // (overlay.cpp DrawMusicFiles) from what this person's previews have drawn of it before, kept
    // beside the app's own data: never the one just played while there are two or more.
    if (!library_.Entry(theme)) return;
    const music::Music m = library_.Music(theme);
    if (m.source != music::Source::File || m.tracks.empty()) return;
    std::vector<std::wstring> ids;
    for (const music::Track &t : m.tracks) ids.push_back(t.file);
    const std::wstring path = paths::UserDataDir() + L"\\music-preview.txt";
    std::vector<uint8_t> bytes;
    draw::Memory memory;
    if (secure::ReadFileBytes(path, &bytes, 256 * 1024))
        memory = draw::Memory::Parse(FromUtf8(std::string_view((const char *)bytes.data(), bytes.size())));
    static draw::Source source = draw::Source::Fresh();
    const std::wstring drawn = memory.Next(theme, ids, source);
    const std::string text = ToUtf8(memory.Serialize());
    HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f != INVALID_HANDLE_VALUE) {
        DWORD wrote = 0;
        WriteFile(f, text.data(), (DWORD)text.size(), &wrote, nullptr);
        CloseHandle(f);
    }
    json::Writer w;
    w.BeginObject().Member(L"type", L"musicNext").Member(L"theme", theme).Member(L"file", drawn).EndObject();
    Send(w);
}

void Host::ChooseStill() {
    if (RefuseWhileBusy() || library_.open().empty()) return;
    // The preview of the open theme's web wallpaper looked at last: the theme page's, or the lock
    // screen preview's, at whatever size it is drawn.
    const std::wstring prefix = library_.open() + L"/web/";
    SceneEntry *seen = nullptr;
    for (auto &[key, entry] : scenePreviews_)
        if (key.compare(0, prefix.size(), prefix) == 0 && entry.web && !entry.failed && (!seen || entry.used > seen->used)) seen = &entry;
    std::vector<uint8_t> still;
    std::wstring why;
    if (!seen || !seen->web->Still(&still, &why)) {
        Problem(i18n::Tr("msg.still_none"));
        return;
    }
    // Staged as a picture for a page is (staging.h PageFile), from a file of its own beside it.
    const std::wstring source = staging::NewImportDir(), dir = staging::NewImportDir();
    if (source.empty() || dir.empty()) {
        if (!source.empty()) secure::RemoveTree(source);
        if (!dir.empty()) secure::RemoveTree(dir);
        Problem(i18n::Tr("msg.temp_dir", {{L"path", paths::UserDataDir() + L"\\import"}}));
        return;
    }
    std::wstring id, kind;
    staging::Result r;
    const std::wstring file = source + L"\\still.bmp";
    const HANDLE h = CreateFileW(file.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    DWORD wrote = 0;
    const bool written = h != INVALID_HANDLE_VALUE && WriteFile(h, still.data(), (DWORD)still.size(), &wrote, nullptr) && wrote == still.size();
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    if (written) r = staging::PageFile(file, dir, true, false, &id, &kind);
    else r.error = i18n::Tr("error.temp_file");
    secure::RemoveTree(source);
    if (!r.ok) {
        secure::RemoveTree(dir);
        Problem(r.error);
        return;
    }
    files::File known;
    const int code = library_.stores().LoadMedia(id, &known) ? commit::kOk
                                                             : commit::RunElevated(hwnd_, L"--commit-file " + commit::Quote(dir) + L" image");
    secure::RemoveTree(dir);
    if (code == commit::kOk) {
        ALOG(L"web wallpaper: the preview's frame is %s's still", library_.open().c_str());
        Toast(i18n::Tr("msg.still_set"));
        Edited(library_.SetStill(id), false, 0);
        return;
    }
    if (code == commit::kDeclined) Toast(i18n::Tr("msg.import_cancelled"));
    else Problem(i18n::Tr("msg.import_write.still"));
    SendState();
}

void Host::ImportPageFile(const std::wstring &key) {
    if (RefuseWhileBusy() || library_.open().empty()) return;
    websettings::Document d;
    const websettings::Setting *s = library_.LoadWeb(library_.open(), &d) ? d.Find(key) : nullptr;
    if (!s || s->kind != websettings::Kind::File) return;
    // A setting for a video takes a sound as well: pages play their music through one.
    const bool images = s->accept != L"video", videos = s->accept != L"image";
    constexpr const wchar_t *kPictures = L"*.png;*.jpg;*.jpeg;*.gif;*.webp;*.bmp";
    constexpr const wchar_t *kVideos = L"*.mp4;*.webm;*.wav;*.mp3;*.m4a;*.aac;*.flac;*.wma;*.ogg;*.opus";
    const std::wstring both = std::wstring(kPictures) + L";" + kVideos;
    const std::wstring filters = images && videos ? Filters({{i18n::Tr("filter.page_files"), both.c_str()},
                                                             {i18n::Tr("filter.pictures"), kPictures},
                                                             {i18n::Tr("filter.videos_sounds"), kVideos},
                                                             {i18n::Tr("filter.all"), L"*.*"}})
                                 : images ? Filters({{i18n::Tr("filter.pictures"), kPictures}, {i18n::Tr("filter.all"), L"*.*"}})
                                          : Filters({{i18n::Tr("filter.videos_sounds"), kVideos}, {i18n::Tr("filter.all"), L"*.*"}});
    const std::wstring path = PickFile(hwnd_, filters.c_str(), nullptr, false, L"");
    if (path.empty()) return;
    // A video may be large: staged on the install drive where it can be, as a web wallpaper is.
    const std::wstring dir = staging::NewImportDir(videos);
    if (dir.empty()) {
        Problem(i18n::Tr("msg.temp_dir", {{L"path", paths::UserDataDir() + L"\\import"}}));
        return;
    }
    // A sound is kept as the library keeps every sound; a picture or a video as it is.
    std::wstring id, kind;
    std::wstring ext = path.substr(path.find_last_of(L'.') + 1);
    std::transform(ext.begin(), ext.end(), ext.begin(), [](wchar_t c) { return (wchar_t)towlower(c); });
    const bool sound = videos && (ext == L"wav" || ext == L"mp3" || ext == L"m4a" || ext == L"aac" || ext == L"flac" || ext == L"wma" ||
                                  ext == L"ogg" || ext == L"opus");
    const HCURSOR was = SetCursor(LoadCursorW(nullptr, IDC_WAIT));
    double seconds = 0;
    const staging::Result r = sound ? staging::Sound(path, dir, files::kMaxSoundSeconds, &id, &seconds)
                                    : staging::PageFile(path, dir, images, videos, &id, &kind);
    SetCursor(was);
    if (sound) kind = L"audio";
    if (!r.ok) {
        secure::RemoveTree(dir);
        Problem(r.error);
        return;
    }
    // Kept by its content: a file the library has already needs no prompt.
    files::File known;
    const bool have = sound ? library_.stores().LoadFile(id, &known) : library_.stores().LoadMedia(id, &known);
    const int code = have ? commit::kOk : commit::RunElevated(hwnd_, L"--commit-file " + commit::Quote(dir) + L" " + kind);
    secure::RemoveTree(dir);
    if (code == commit::kOk) {
        ALOG(L"web wallpaper: %s is setting %s's %s", r.name.c_str(), library_.open().c_str(), key.c_str());
        Toast(i18n::Tr("msg.page_file_set", {{L"name", r.name}}));
        Edited(library_.SetValue(L"wallpaper", key, id, 0), false, 0);
        return;
    }
    if (code == commit::kDeclined) Toast(i18n::Tr("msg.import_cancelled"));
    else Problem(i18n::Tr("msg.import_write.page_file"));
    SendState();
}

void Host::ImportFont(const std::wstring &instance, const std::wstring &key) {
    if (RefuseWhileBusy() || (!instance.empty() && library_.open().empty())) return;
    const std::wstring path =
        PickFile(hwnd_, Filters({{i18n::Tr("filter.fonts"), L"*.ttf;*.otf;*.ttc"}, {i18n::Tr("filter.all"), L"*.*"}}).c_str(),
                 nullptr, false, L"");
    if (path.empty()) return;
    const std::wstring dir = staging::NewImportDir();
    if (dir.empty()) {
        Problem(i18n::Tr("msg.temp_dir", {{L"path", paths::UserDataDir() + L"\\import"}}));
        return;
    }
    std::wstring id, family;
    const staging::Result r = staging::Font(path, dir, &id, &family);
    if (!r.ok) {
        secure::RemoveTree(dir);
        Problem(r.error);
        return;
    }
    // Kept by its content: a file the library has already needs no prompt.
    files::File known;
    const int code = library_.stores().LoadFont(id, &known) ? commit::kOk
                                                           : commit::RunElevated(hwnd_, L"--commit-file " + commit::Quote(dir) + L" font");
    secure::RemoveTree(dir);
    if (code == commit::kOk) {
        Toast(i18n::Tr("msg.font_set", {{L"name", family}}));
        // Themes may have named it before it was here, imported without the font files exported beside
        // them: what was drawn of those in the default font is drawn again.
        pictures_.ForgetFonts();
        live_.Forget();
        const std::map<std::wstring, std::vector<std::wstring>> users = library_.FileUsers();
        if (const auto named = users.find(id); named != users.end())
            for (const std::wstring &theme : named->second) library_.Redraw(theme);
        // The state that follows lists the new font beside the value that names it.
        if (!instance.empty()) {
            Edited(library_.SetValue(instance, key, id, 0), false, 0);
            return;
        }
        if (!library_.open().empty()) {
            RenderPreview(false);
            SendPreview(0);
        }
        SendState();
        return;
    }
    if (code == commit::kDeclined) Toast(i18n::Tr("msg.import_cancelled"));
    else Problem(i18n::Tr("msg.import_write.font"));
    SendState();
}

void Host::ImportPicture(const std::wstring &instance, const std::wstring &key) {
    if (RefuseWhileBusy() || library_.open().empty()) return;
    // Only a <picture> setting of one of the open theme's instances.
    const theme::Theme shown = library_.Edited(library_.open());
    const theme::Instance *placed = shown.Find(instance);
    skin::Skin skin;
    const skin::Setting *setting = placed && library_.LoadSkin(placed->ref, &skin) ? skin.Find(key) : nullptr;
    if (!setting || setting->kind != skin::SettingKind::Picture) return;
    // The types the wallpaper import takes as pictures (importable.h).
    const std::wstring path = PickFile(
        hwnd_,
        Filters({{i18n::Tr("filter.pictures"), importable::Patterns(importable::kPictures).c_str()}, {i18n::Tr("filter.all"), L"*.*"}}).c_str(),
        nullptr, false, L"");
    if (path.empty()) return;
    const std::wstring dir = staging::NewImportDir();
    if (dir.empty()) {
        Problem(i18n::Tr("msg.temp_dir", {{L"path", paths::UserDataDir() + L"\\import"}}));
        return;
    }
    // Decoded here, as the person: a large photo takes a moment, during which the window waits.
    std::wstring id;
    const HCURSOR was = SetCursor(LoadCursorW(nullptr, IDC_WAIT));
    const staging::Result r = staging::Picture(path, dir, &id);
    SetCursor(was);
    if (!r.ok) {
        secure::RemoveTree(dir);
        Problem(r.error);
        return;
    }
    if (!library_.RoomForPicture(instance, key, id)) {
        secure::RemoveTree(dir);
        ALOG(L"picture: %s would be theme %s's picture number %zu -- refused", r.name.c_str(), library_.open().c_str(),
             package::kMaxPictures + 1);
        Problem(i18n::Tr("msg.picture_limit", {{L"n", std::to_wstring(package::kMaxPictures)}}));
        return;
    }
    // Kept by its content: a picture the library has already needs no prompt.
    files::File known;
    const int code = library_.stores().LoadPicture(id, &known) ? commit::kOk
                                                              : commit::RunElevated(hwnd_, L"--commit-file " + commit::Quote(dir) + L" picture");
    secure::RemoveTree(dir);
    if (code == commit::kOk) {
        ALOG(L"picture: %s is setting %s's %s.%s", r.name.c_str(), library_.open().c_str(), instance.c_str(), key.c_str());
        Toast(i18n::Tr("msg.picture_set", {{L"name", r.name}}));
        Edited(library_.SetValue(instance, key, id, 0), false, 0);
        return;
    }
    if (code == commit::kDeclined) Toast(i18n::Tr("msg.import_cancelled"));
    else Problem(i18n::Tr("msg.import_write.picture"));
    SendState();
}

const std::vector<uint8_t> &Host::PictureThumbnail(const std::wstring &id) {
    static const std::vector<uint8_t> none;
    if (!files::IsFileId(id)) return none;
    if (const auto it = thumbnails_.find(id); it != thumbnails_.end()) return it->second;
    data::Picture whole;
    Picture shrunk;  // not `small`, which rpcndr.h defines as a macro
    if (!files::LoadPicture(id, &whole) || !Thumbnail(whole, kThumbnailSide, &shrunk)) return none;
    if (thumbnails_.size() >= 64) thumbnails_.clear();
    return thumbnails_[id] = Png(shrunk);
}

void Host::MovePictures() {
    const std::set<std::wstring> now = library_.NamedFiles();
    if (!namedKnown_) {
        named_ = now;
        namedKnown_ = true;
        return;
    }
    const PictureMoves moves = PicturesMoved(named_, now, [this](const std::wstring &id) {
        files::File f;
        return library_.stores().LoadPicture(id, &f);
    }, bin_);
    named_ = now;
    // Put back first: an undo that brings one picture back often lets go of the one chosen after it.
    for (const std::wstring &id : moves.restore) {
        const std::wstring dir = staging::NewImportDir();
        const int code = !dir.empty() && bin_.Stage(id, dir) ? commit::RunElevated(hwnd_, L"--commit-file " + commit::Quote(dir) + L" picture")
                                                              : commit::kFailed;
        if (!dir.empty()) secure::RemoveTree(dir);
        if (code == commit::kOk) bin_.Drop(id);
        ALOG(L"picture: %s, named again, %s", id.c_str(), code == commit::kOk ? L"is back in the library" : L"could not be put back");
    }
    for (const std::wstring &id : moves.remove) {
        if (!bin_.Keep(id)) ALOG(L"picture: %s could not be read before it goes -- undoing will not bring it back", id.c_str());
        const int code = commit::RunElevated(hwnd_, L"--remove-file " + id);
        if (code == commit::kOk) thumbnails_.erase(id);
        else bin_.Drop(id);
        ALOG(L"picture: %s, which nothing names any more, %s", id.c_str(),
             code == commit::kOk          ? L"is removed from the library"
             : code == commit::kDeclined ? L"stays: the prompt was declined"
                                         : L"could not be removed");
    }
}

void Host::RemoveFont(const std::wstring &id) {
    files::File font;
    if (RefuseWhileBusy() || !library_.stores().LoadFont(id, &font)) return;
    // The file goes first: were the prompt declined, nothing would have changed. The previews let go
    // of the font they drew with, so that the file is not held open while it is removed.
    pictures_.Forget();
    const int code = commit::RunElevated(hwnd_, L"--remove-file " + id);
    files::File left;
    if (code == commit::kDeclined) {
        Toast(i18n::Tr("msg.cancelled"));
    } else if (library_.stores().LoadFont(id, &left)) {
        Problem(i18n::Tr("msg.font_remove_failed", {{L"name", font.family}}));
    } else {
        // Gone, whatever the code said: the themes that showed it show the default font now.
        if (library_.ForgetFont(id) > 0) Save();
        Toast(i18n::Tr("msg.font_removed", {{L"name", font.family}}));
        if (!library_.open().empty()) {
            RenderPreview(false);
            SendPreview(0);
        }
    }
    SendState();
}

// A scene, web wallpaper or plugin the logon screen stopped after failing there: its failures are forgotten,
// and the next lock tries it again.
void Host::RetryWallpaper(const std::wstring &id) {
    if (RefuseWhileBusy() || !IsWallpaperId(id)) return;
    const int code = commit::RunElevated(hwnd_, L"--retry-wallpaper " + id);
    if (code == commit::kDeclined) Toast(i18n::Tr("msg.cancelled"));
    else if (code == commit::kOk) Toast(i18n::Tr("msg.wallpaper_retry"));
    else Problem(i18n::Tr("msg.wallpaper_retry_failed"));
    SendState();
}

std::wstring Host::CommitTheme(const theme::Theme &t, const std::wstring &then) {
    // Written and read back as the elevated helper will read it.
    const std::string text = theme::Normalize(t);
    theme::Theme check;
    std::wstring error;
    if (!theme::Parse(text, theme::Form::Installed, &check, &error)) {
        Problem(i18n::Tr("msg.save_theme_failed", {{L"why", error}}));
        return L"";
    }
    const std::wstring dir = staging::NewImportDir();
    if (dir.empty() || !WriteBytes(dir + L"\\theme.xml", text)) {
        if (!dir.empty()) secure::RemoveTree(dir);
        Problem(i18n::Tr("msg.temp_dir", {{L"path", paths::UserDataDir() + L"\\import"}}));
        return L"";
    }
    const std::wstring id = NewThemeId();
    const int code = commit::RunElevated(hwnd_, L"--commit-theme " + id + L" " + commit::Quote(dir) + then);
    secure::RemoveTree(dir);
    if (code == commit::kDeclined) Toast(i18n::Tr("msg.cancelled"));
    else if (code != commit::kOk && !ThemeExists(id)) Problem(i18n::Tr("msg.write_failed"));
    return ThemeExists(id) ? id : L"";
}

const std::vector<Picture> &Host::FramesOf(const std::wstring &ref) {
    for (const auto &[id, frames] : frames_)
        if (id == ref) return frames;
    std::vector<Picture> frames;
    if (ref == kDefaultWallpaper) {
        Picture p;
        p.width = 480;
        p.height = 270;
        p.bgra = background::Pixels((int)p.width, (int)p.height);
        frames.push_back(std::move(p));
    } else if (ref != kNoWallpaper) {
        for (const WallpaperInfo &w : library_.wallpapers())
            if (w.id == ref && !w.builtIn)
                frames = w.kind == WallpaperKind::Video ? staging::WallpaperFrames(w.videoPath, true)
                                                        : staging::WallpaperFrames(w.imagePath, false);
    }
    if (frames_.size() >= 4) frames_.erase(frames_.begin());
    frames_.emplace_back(ref, std::move(frames));
    return frames_.back().second;
}

Rechosen Host::Rechoose(const std::wstring &ref) {
    Rechosen out;
    const std::wstring id = library_.open();
    if (id.empty()) return out;
    const theme::Theme edited = library_.Edited(id), own = library_.Own(id);
    const std::vector<Picture> mine = FramesOf(own.wallpaper), was = FramesOf(edited.wallpaper), now = FramesOf(ref);
    // The new wallpaper's focal point, as SetWallpaper gives it.
    const Focus focus = ref == own.wallpaper ? own.focus : Focus{};
    const autocolor::Shape shape = autocolor::PrimaryShape();
    SkinPreview preview;
    for (const theme::Instance &i : edited.components) {
        skin::Skin skin;
        if (!i.visible || !library_.LoadSkin(i.ref, &skin)) continue;
        skin::Values values;
        for (const auto &[key, value] : i.sets)
            if (skin::Accepts(skin, key, value)) values[key] = value;
        // Chosen from what the choice does not touch, as when the theme was made.
        const skin::Values base = autocolor::Untouched(skin, values);
        out.instances[i.id] = {autocolor::ForComponent(preview, skin, base, mine, shape, own.fit, own.focus),
                               autocolor::ForComponent(preview, skin, base, was, shape, edited.fit, edited.focus),
                               autocolor::ForComponent(preview, skin, base, now, shape, edited.fit, focus)};
    }
    return out;
}

void Host::CopyTheme(const std::wstring &id, const std::wstring &name) {
    // A plugin's theme is the plugin's one theme (Library::PluginOf).
    if (!library_.Entry(id) || !library_.PluginOf(id).empty()) return;
    // The copy is the theme as it shows now, with its edits made part of it.
    theme::Theme t = library_.Edited(id);
    const ThemeOverrides edits = library_.settings().OverridesFor(id);
    t.name = name;
    const std::wstring added = CommitTheme(t);
    if (added.empty()) return;
    // Read again before it is saved: other windows may have saved while the prompt was up.
    library_.Reload();
    // The edits theme.xml has no place for -- the greeting, the wallpaper's values and whether it takes
    // clicks -- stay in settings.ini, for the copy as for the theme.
    if (library_.CarrySettingsOnly(edits, added)) Save();
    Toast(i18n::Tr("msg.created", {{L"name", name}}));
    SendState();
}

void Host::RenameTheme(const std::wstring &id, const std::wstring &name) {
    const ThemeEntry *e = library_.Entry(id);
    if (!e || e->builtIn) return;
    theme::Theme t = library_.Own(id);
    t.name = name;
    Rewrite(id, t, i18n::Tr("msg.renamed", {{L"name", name}}));
}

void Host::CreditTheme(const std::wstring &id, const std::wstring &author, const theme::Credit &credit) {
    const ThemeEntry *e = library_.Entry(id);
    if (!e || e->builtIn) return;
    // What the page sends is the person's to say, but must still be what theme.xml holds.
    const std::wstring who(Trim(author));
    const theme::Credit where{std::wstring(Trim(credit.name)), std::wstring(Trim(credit.workshop))};
    if ((!who.empty() && !theme::IsLabel(who)) || !theme::IsCredit(where)) return;
    theme::Theme t = library_.Own(id);
    if (t.author == who && t.credit == where) return;
    t.author = who;
    t.credit = where;
    Rewrite(id, t, i18n::Tr("msg.credited", {{L"name", t.name}}));
}

void Host::Rewrite(const std::wstring &id, const theme::Theme &t, const std::wstring &done) {
    // What theme.xml says is in the protected file, and installed entries are never written over:
    // the theme goes in again under a new id, and the old entry goes, on one prompt.
    const std::wstring added = CommitTheme(t, L" --remove-theme " + id);
    if (added.empty()) return;
    // What other windows saved while the prompt was up is read before the overrides move, so that
    // saving them does not put back what this window read before.
    library_.RereadSettings();
    if (!ThemeExists(id)) {
        library_.Move(id, added);
        // The Workshop item it was installed from, or published as, is the new entry's.
        steam_workshop::Records records = steam_workshop::LoadRecords(steam_workshop::RecordsPath());
        if (records.Move(steam_workshop::Kind::Theme, id, added) && !steam_workshop::SaveRecords(steam_workshop::RecordsPath(), records))
            ALOG(L"steam: %s could not be written", steam_workshop::RecordsPath().c_str());
    }
    Save();
    library_.Reload();
    Toast(done);
    if (library_.open() == added) RenderPreview();
    SendState();
    if (library_.open() == added) SendPreview(0);
}

void Host::RemoveTheme(const std::wstring &id) {
    const ThemeEntry *e = library_.Entry(id);
    if (!e || e->builtIn) return;
    const std::wstring name = e->name;
    std::vector<std::wstring> wallpapers, components;
    library_.OnlyUsedBy(id, &wallpapers, &components);
    // One prompt for all of it; the theme goes first, so nothing is left naming what goes after.
    std::wstring args = L"--remove-theme " + id;
    for (const std::wstring &w : wallpapers) args += L" --remove-wallpaper " + w;
    for (const std::wstring &c : components) args += L" --remove-component " + c;
    const int code = commit::RunElevated(hwnd_, args);
    const bool gone = code != commit::kDeclined && !ThemeExists(id);
    if (gone) {
        // As when a theme is renamed: what others saved meanwhile is read first.
        library_.RereadSettings();
        library_.Forget(id);
        // A component that went is no longer one installed on its own (a plugin's, which went with it).
        for (const std::wstring &c : components)
            if (GetFileAttributesW(ComponentDir(c).c_str()) == INVALID_FILE_ATTRIBUTES) library_.ForgetComponent(c);
        Save();
    }
    library_.Reload();
    pictures_.Forget();
    // A plugin that went with it is no longer listed as turned off.
    if (library_.DropRemovedPlugins()) Save();
    if (code == commit::kOk) Toast(i18n::Tr("msg.deleted", {{L"name", name}}));
    else if (code == commit::kDeclined) Toast(i18n::Tr("msg.cancelled"));
    else if (gone) Problem(i18n::Tr("msg.deleted_partly", {{L"name", name}}));
    else Problem(i18n::Tr("msg.delete_failed"));
    SendState();
    // A theme from the Workshop that goes is no longer installed there.
    if (gone && steam_ && !steamShown_.empty()) SendSteamItems();
}

void Host::ExportTheme(const std::wstring &id, const json::Value &pictures, bool fonts) {
    if (RefuseWhileBusy()) return;
    const ThemeEntry *e = library_.Entry(id);
    // A package cannot carry a plugin, which comes only as the .alplugin file it was installed from.
    if (!e || !library_.PluginOf(id).empty()) return;
    // The pictures the person chose for its components may be their own photos, or someone else's:
    // whether they go with it is asked each time, and only when the library has any to carry. Without
    // them their settings go empty in the package (exporter.h). In the same dialog, whether the font
    // files it uses are copied beside it.
    const std::vector<files::File> used = exporter::FontsOf(id, library_.settings(), DiskStore());
    if (!pictures.IsBool()) {
        const size_t kept = library_.PicturesKept(id);
        if (kept || !used.empty()) {
            json::Writer w;
            w.BeginObject().Member(L"type", L"export").Member(L"theme", id).Member(L"pictures", (int)kept);
            w.Member(L"fonts", !used.empty()).EndObject();
            Send(w);
            return;
        }
    }
    const bool withPictures = pictures.Bool();
    const std::wstring name = e->builtIn ? i18n::Label(e->name) : e->name;
    const std::wstring path = PickFile(hwnd_, Filters({{i18n::Tr("filter.theme_export"), L"*.altheme"}, {i18n::Tr("filter.all"), L"*.*"}}).c_str(), L"altheme",
                                       true, FileNameFor(name) + L".altheme");
    if (path.empty() || RefuseWhileBusy()) return;
    // Putting the sound back into a video and packing it can take a while for a long one, which
    // the window does not wait for. The exporter says nothing of how far it is, so the bar only
    // says that it is under way.
    exportPath_ = path;
    exportError_.clear();
    exportFonts_ = {};
    exportOk_ = false;
    exportCancel_ = false;
    exporting_ = true;
    Busy(i18n::Tr("busy.exporting", {{L"name", name}}), -1);
    ALOG(L"export: %s to %s%s%s", id.c_str(), path.c_str(), withPictures ? L", with its pictures" : L"", fonts ? L", its fonts beside it" : L"");
    // The theme as it is now: the settings are copied, and the stores are only read.
    exporter_ = std::thread([this, id, path, withPictures, fonts, used, settings = library_.settings()] {
        const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        std::wstring error;
        // A cancel stops it between gathering the files (the sound encoded into the video) and packing them.
        const bool ok = exporter::Export(id, settings, DiskStore(), path, &error, withPictures, exportCancel_);
        if (ok && fonts) exportFonts_ = exporter::CopyFonts(used, path, exportCancel_);
        if (SUCCEEDED(co)) CoUninitialize();
        exportError_ = error;
        exportOk_ = ok;
        PostMessageW(hwnd_, kExportDone, 0, 0);
    });
}

void Host::FinishExport() {
    if (exporter_.joinable()) exporter_.join();
    exporting_ = false;
    Busy(L"", 0);
    if (exportCancel_.load()) {
        // Cancelled from the busy bar, perhaps after the archive was written: nothing is left there.
        DropExport();
        ALOG(L"export: cancelled");
        Toast(i18n::Tr("msg.export_cancelled"));
    } else if (exportOk_) {
        const exporter::FontsCopied &f = exportFonts_;
        ALOG(L"export: done; fonts: %zu copied, %zu failed", f.count, f.failed.size());
        std::wstring text = i18n::Tr("msg.exported", {{L"path", exportPath_}});
        if (f.count) {
            std::wstring folder = exportPath_.substr(0, exportPath_.find_last_of(L"\\/") + 1);
            if (folder.size() > 3) folder.pop_back();  // C:\ keeps its backslash
            text = i18n::Tr(f.count == 1 ? "msg.exported_fonts.one" : "msg.exported_fonts", {{L"n", std::to_wstring(f.count)}, {L"folder", folder}});
        }
        if (f.failed.empty()) {
            Toast(text);
            return;
        }
        // Files that could not be written are named in a dialog, which stays until it is read.
        std::wstring names;
        for (const std::wstring &n : f.failed) names += (names.empty() ? L"" : i18n::Tr("list.join")) + n;
        Problem(text + L"\n\n" + i18n::Tr("msg.fonts_failed", {{L"names", names}}), i18n::Tr("msg.exported.title"));
    } else {
        Problem(exportError_.empty() ? i18n::Tr("export.error.failed") : exportError_);
    }
}

void Host::DropExport() {
    if (!exportOk_) return;
    DeleteFileW(exportPath_.c_str());
    exporter::TakeBack(exportFonts_);
    exportFonts_ = {};
    exportOk_ = false;
}

void Host::ExportDiagnostics() {
    if (diagnosing_) return;
    SYSTEMTIME now{};
    GetLocalTime(&now);
    const std::wstring suggested = Format(L"AnimeLogon-diagnostics-%04u%02u%02u-%02u%02u%02u.zip", now.wYear, now.wMonth, now.wDay,
                                          now.wHour, now.wMinute, now.wSecond);
    const std::wstring path = PickFile(hwnd_, Filters({{i18n::Tr("filter.zip"), L"*.zip"}, {i18n::Tr("filter.all"), L"*.*"}}).c_str(),
                                       L"zip", true, suggested);
    if (path.empty() || diagnosing_) return;
    // What the page shows, as it is now: each theme with the person's changes, and which are on the
    // logon screen. The worker reads everything else itself.
    diagnostics::Inputs inputs;
    const Settings &set = library_.settings();
    const std::wstring current = library_.Current();
    for (const ThemeEntry &e : library_.themes()) {
        diagnostics::ThemeRow row;
        row.id = e.id;
        row.builtIn = e.builtIn;
        row.plugin = !library_.PluginOf(e.id).empty();
        row.inUse = e.id == current;
        if (set.monitorMode == MonitorMode::PerMonitor)
            for (const auto &[monitor, theme] : set.screens) row.inUse = row.inUse || theme == e.id;
        const theme::Theme shown = library_.Edited(e.id);
        row.wallpaper = shown.wallpaper;
        row.components = (size_t)std::count_if(shown.components.begin(), shown.components.end(),
                                               [](const theme::Instance &i) { return i.visible; });
        inputs.themes.push_back(std::move(row));
    }
    inputs.wallpapers = library_.wallpapers();
    if (diagnoser_.joinable()) diagnoser_.join();
    diagnosticsPath_ = path;
    diagnosticsError_.clear();
    diagnosticsOk_ = false;
    diagnosing_ = true;
    SendDiagnosing();
    ALOG(L"diagnostics: to %s", path.c_str());
    diagnoser_ = std::thread([this, path, inputs = std::move(inputs)] {
        const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        const bool mf = SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_LITE));
        std::wstring why;
        const bool ok = diagnostics::Write(inputs, path, &why);
        if (mf) MFShutdown();
        if (SUCCEEDED(co)) CoUninitialize();
        diagnosticsError_ = why;
        diagnosticsOk_ = ok;
        PostMessageW(hwnd_, kDiagnosticsDone, 0, 0);
    });
}

void Host::FinishDiagnostics() {
    if (diagnoser_.joinable()) diagnoser_.join();
    diagnosing_ = false;
    SendDiagnosing();
    if (diagnosticsOk_) {
        ALOG(L"diagnostics: written");
        Toast(i18n::Tr("msg.diagnostics_saved", {{L"path", diagnosticsPath_}}), i18n::Tr("msg.diagnostics_show"), L"showDiagnostics");
    } else {
        ALOG(L"diagnostics: not written: %s", diagnosticsError_.c_str());
        Problem(i18n::Tr("msg.diagnostics_failed", {{L"path", diagnosticsPath_}}));
    }
}

// File Explorer, open at the diagnostics last written with the file selected.
void Host::ShowDiagnostics() {
    if (diagnosticsPath_.empty() || GetFileAttributesW(diagnosticsPath_.c_str()) == INVALID_FILE_ATTRIBUTES) return;
    PIDLIST_ABSOLUTE item = ILCreateFromPathW(diagnosticsPath_.c_str());
    if (!item) return;
    const HRESULT hr = SHOpenFolderAndSelectItems(item, 0, nullptr, 0);
    if (FAILED(hr)) ALOG(L"diagnostics: File Explorer did not open (0x%08lX)", (unsigned long)hr);
    ILFree(item);
}

void Host::SendDiagnosing() {
    json::Writer w;
    w.BeginObject().Member(L"type", L"diagnostics").Member(L"busy", diagnosing_.load()).EndObject();
    Send(w);
}

void Host::Switch(bool on) {
    if (!paths::Sandbox().empty()) {
        Problem(i18n::Tr("msg.sandbox.switch"));
        SendEnvironment();
        return;
    }
    // Switching on switches these off (others.h).
    std::wstring stopping;
    for (const others::Program &p : others::Installed())
        if (on && p.on) stopping += (stopping.empty() ? L"" : i18n::Tr("list.join")) + p.name;
    const int code = commit::RunElevated(hwnd_, on ? L"--switch-on" : L"--switch-off");
    // The service puts back the lock screen picture of the person at the console as it goes; this
    // window's person may be another (an administrator approving for them is not this person).
    if (code == commit::kOk && !on && lockscreen::RestorePending()) lockscreen::Restore();
    if (code == commit::kOk && !on) Toast(i18n::Tr("msg.off"));
    else if (code == commit::kOk) Toast(stopping.empty() ? i18n::Tr("msg.on") : i18n::Tr("msg.on_others", {{L"names", stopping}}));
    else if (code == commit::kDeclined) Toast(i18n::Tr("msg.cancelled"));
    else Problem(i18n::Tr("msg.switch_failed"));
    SendEnvironment();
}

}  // namespace app
