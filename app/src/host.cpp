// The settings window (host.h): its life cycle and its window messages, and what the icon asks of it.
// The rest of Host is in host_*.cpp; what those files share is in host_shared.h.
#include "host.h"
#include "host_shared.h"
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

// How many theme packages may wait for the page at once; later starts of the program asking for more
// are not answered, and bring the window forward without them.
constexpr size_t kMaxOpening = 64;

// A command line for the elevated helper is kept short; installing more packages than fit on one
// takes another line, on the same helper and with no further prompt.
constexpr size_t kMaxElevatedArgs = 2000;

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

std::wstring FileStem(const std::wstring &path) {
    const size_t slash = path.find_last_of(L"\\/");
    std::wstring name = slash == std::wstring::npos ? path : path.substr(slash + 1);
    const size_t dot = name.find_last_of(L'.');
    return dot == std::wstring::npos ? name : name.substr(0, dot);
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

// Whether apps are set to dark in Settings > Personalisation > Colours.
bool AppsDark() {
    DWORD light = 1, size = sizeof(light);
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                 L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &light, &size);
    return light == 0;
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

}  // namespace

// Declared in host_shared.h, which says what each does.
namespace hostshared {

std::wstring WorkshopHost(size_t folder) { return L"r" + std::to_wstring(folder) + L".workshop.animelogon.invalid"; }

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

std::wstring FileNameFor(const std::wstring &name) {
    std::wstring out;
    for (wchar_t c : name) out += (c < 0x20 || wcschr(L"\\/:*?\"<>|", c)) ? L'_' : c;
    return out.empty() ? i18n::Tr("theme.file_name") : out;
}

bool EndsWith(const std::wstring &text, const wchar_t *suffix) {
    const size_t n = wcslen(suffix);
    return text.size() >= n && _wcsicmp(text.c_str() + text.size() - n, suffix) == 0;
}

bool WriteBytes(const std::wstring &path, const std::string &bytes) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD wrote = 0;
    const bool ok = WriteFile(h, bytes.data(), (DWORD)bytes.size(), &wrote, nullptr) && wrote == bytes.size();
    return CloseHandle(h) && ok;
}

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

bool IsWeb(const Library &library, const std::wstring &ref) {
    for (const WallpaperInfo &w : library.wallpapers())
        if (w.id == ref) return w.kind == WallpaperKind::Web;
    return false;
}

std::wstring AccountName() {
    wchar_t name[256];
    ULONG size = ARRAYSIZE(name);
    if (GetUserNameExW(NameDisplay, name, &size) && name[0]) return name;
    DWORD plain = ARRAYSIZE(name);
    return GetUserNameW(name, &plain) ? name : L"";
}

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

void WriteTilt(json::Writer &w, const std::optional<tilt::View> &tilt) {
    if (!tilt) return;
    w.Key(L"tilt").BeginArray();
    const tilt::Plane &p = tilt->plane;
    for (const double v : {p.a, p.b, p.d, p.e, p.g, p.h, tilt->middle.x, tilt->middle.y, tilt->shift.x, tilt->shift.y}) w.Number(v);
    w.EndArray();
}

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

void WriteCovers(json::Writer &w, const std::map<std::wstring, std::wstring> &covers) {
    if (covers.empty()) return;
    w.Key(L"covers").BeginObject();
    for (const auto &[instance, address] : covers) w.Member(instance, address);
    w.EndObject();
}

void WriteLevels(json::Writer &w, const Division &division, const theme::Theme &t) {
    w.Member(L"pieces", (int)division.cuts.size()).Key(L"levels").BeginObject();
    for (size_t n = 0; division.any() && n < t.components.size(); ++n)
        if (t.components[n].visible) w.Member(t.components[n].id, (int)division.LevelOf(n));
    w.EndObject();
}

}  // namespace hostshared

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
