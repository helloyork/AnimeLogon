// Gathers what the diagnostics archive describes and writes it (diagnostics.h). Everything is read
// as the person: files and registry values they may read, Windows' display configuration, DXGI's
// adapters and Media Foundation's view of each video wallpaper.
#include "diagnostics.h"

#include <windows.h>
#include <dxgi.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <sddl.h>
#include <shellscalingapi.h>
#include <shlobj.h>
#define SECURITY_WIN32
#include <security.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cwctype>
#include <map>

#include "animelogon/i18n.h"
#include "animelogon/library.h"
#include "animelogon/machine.h"
#include "animelogon/monitors.h"
#include "animelogon/others.h"
#include "animelogon/package.h"
#include "animelogon/paths.h"
#include "animelogon/signin.h"
#include "animelogon/text.h"
#include "animelogon/version.h"

#include "lockscreen.h"
#include "steam_client.h"

using Microsoft::WRL::ComPtr;
using namespace animelogon;

namespace app::diagnostics {

namespace {

// The end of each log, and of all logs together: enough for the last few lock screens, and an
// archive small enough to attach anywhere.
constexpr size_t kLogCap = 512 * 1024;
constexpr size_t kLogsCap = 3 * 1024 * 1024;
// A log with less room than this left is not cut down to it, but left out.
constexpr size_t kLeastLog = 16 * 1024;
constexpr size_t kExitsShown = 10;
// Of the launcher's log, read whole for the lines saying how lock screens ended: a generation holds
// at most 20,000 lines (log.h).
constexpr size_t kLauncherLogCap = 8 * 1024 * 1024;

void Add(std::wstring &out, const std::wstring &line) {
    out += line;
    out += L"\r\n";
}

void Heading(std::wstring &out, const wchar_t *title) {
    out += L"\r\n";
    Add(out, std::wstring(L"== ") + title + L" ==");
}

const wchar_t *YesNo(bool yes) { return yes ? L"yes" : L"no"; }

std::wstring Size(unsigned long long bytes) {
    if (bytes < 1024) return Format(L"%llu bytes", bytes);
    if (bytes < 1024 * 1024) return Format(L"%llu KB", (bytes + 512) / 1024);
    if (bytes < 1024ull * 1024 * 1024) return Format(L"%.1f MB", bytes / (1024.0 * 1024.0));
    return Format(L"%.1f GB", bytes / (1024.0 * 1024.0 * 1024.0));
}

std::wstring RegString(HKEY root, const wchar_t *key, const wchar_t *value) {
    wchar_t buffer[2048];
    DWORD size = sizeof(buffer);
    if (RegGetValueW(root, key, value, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | RRF_NOEXPAND | RRF_SUBKEY_WOW6464KEY, nullptr,
                     buffer, &size) != ERROR_SUCCESS)
        return L"";
    return buffer;
}

bool RegDword(HKEY root, const wchar_t *key, const wchar_t *value, DWORD *out) {
    DWORD size = sizeof(*out);
    return RegGetValueW(root, key, value, RRF_RT_REG_DWORD | RRF_SUBKEY_WOW6464KEY, nullptr, out, &size) == ERROR_SUCCESS;
}

bool KeyExists(HKEY root, const wchar_t *key) {
    HKEY h = nullptr;
    if (RegOpenKeyExW(root, key, 0, KEY_QUERY_VALUE | KEY_WOW64_64KEY, &h) != ERROR_SUCCESS) return false;
    RegCloseKey(h);
    return true;
}

bool FileExists(const std::wstring &path) {
    const DWORD a = GetFileAttributesW(path.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

std::wstring KnownFolder(REFKNOWNFOLDERID id) {
    wchar_t *path = nullptr;
    std::wstring out;
    if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &path)) && path) out = path;
    CoTaskMemFree(path);
    return out;
}

// The end of a file another process may be writing: its last `cap` bytes, how many came before
// them, and its size. An error code when it cannot be opened or read.
DWORD ReadEnd(const std::wstring &path, size_t cap, std::string *bytes, unsigned long long *skipped,
              unsigned long long *size) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return GetLastError();
    LARGE_INTEGER length{};
    DWORD e = ERROR_SUCCESS;
    if (!GetFileSizeEx(h, &length)) e = GetLastError();
    const unsigned long long total = (unsigned long long)length.QuadPart;
    const unsigned long long from = total > cap ? total - cap : 0;
    LARGE_INTEGER at{};
    at.QuadPart = (LONGLONG)from;
    if (e == ERROR_SUCCESS && !SetFilePointerEx(h, at, nullptr, FILE_BEGIN)) e = GetLastError();
    bytes->assign((size_t)(total - from), '\0');
    size_t got = 0;
    while (e == ERROR_SUCCESS && got < bytes->size()) {
        DWORD n = 0;
        if (!ReadFile(h, bytes->data() + got, (DWORD)std::min<size_t>(bytes->size() - got, 1 << 20), &n, nullptr)) e = GetLastError();
        else if (!n) break;  // shorter than it was a moment ago
        got += n;
    }
    CloseHandle(h);
    bytes->resize(got);
    *skipped = from;
    *size = total;
    return e;
}

std::wstring Unreadable(DWORD e) {
    return e == ERROR_ACCESS_DENIED ? L"only administrators can read it" : Format(L"it cannot be read (error %lu)", e);
}

std::wstring Wide(const char *text) { return FromUtf8(text); }

// --- AnimeLogon --------------------------------------------------------------------------------

const wchar_t *MachineName(USHORT machine) {
    switch (machine) {
    case IMAGE_FILE_MACHINE_AMD64: return L"x64";
    case IMAGE_FILE_MACHINE_ARM64: return L"ARM64";
    case IMAGE_FILE_MACHINE_I386: return L"x86";
    }
    return L"unknown";
}

void AnimeLogon(std::wstring &out) {
    Heading(out, L"AnimeLogon");
#if defined(_M_ARM64)
    const wchar_t *built = L"ARM64";
#elif defined(_M_X64)
    const wchar_t *built = L"x64";
#else
    const wchar_t *built = L"x86";
#endif
    USHORT process = 0, native = 0;
    const std::wstring runsOn = IsWow64Process2(GetCurrentProcess(), &process, &native) ? MachineName(native) : L"unknown";
    Add(out, L"Version: " + Wide(ANIMELOGON_VERSION) + L" (" + built + L" programs; Windows runs on " + runsOn + L")");
    const bool steam = !steam::HelperIn(paths::ModuleDir()).empty();
    Add(out, steam ? L"Edition: Steam (steam\\animelogon-steam.exe is beside the settings app)"
                   : L"Edition: GitHub (no Steam helper beside the settings app)");
    Add(out, L"This settings app: " + paths::ModuleDir());

    wchar_t windows[MAX_PATH] = L"";
    GetSystemWindowsDirectoryW(windows, MAX_PATH);
    const auto driveOf = [&](const std::wstring &path) {
        if (path.size() < 2 || path[1] != L':') return std::wstring();
        const wchar_t letter = (wchar_t)std::towupper(path[0]);
        return Format(L"drive %c:%s", letter, letter == std::towupper(windows[0]) ? L", the drive Windows is on" : L"");
    };
    const std::wstring dir = machine::InstallDir();
    Add(out, dir.empty() ? L"Installed in: not installed (no InstallDir under HKLM\\SOFTWARE\\AnimeLogon)"
                         : L"Installed in: " + dir + L" (" + driveOf(dir) + L")");
    const std::wstring library = library::Dir();
    std::wstring where = L"Theme library: " + library + L" (" + driveOf(library);
    if (library::Elsewhere()) {
        std::wstring why;
        where += library::Verify(&why) ? L"; pinned in the registry, and it checks out" : L"; pinned in the registry, but " + why;
    }
    Add(out, where + L")");
    Add(out, paths::Sandbox().empty() ? L"Sandbox: no" : L"Sandbox: yes, " + paths::Sandbox() + L" (the settings, themes and logs here are the sandbox's)");
    const std::wstring user = i18n::UserChoice(), installer = i18n::MachineChoice();
    Add(out, std::wstring(L"Language of the settings app: ") + i18n::Tag(i18n::Current()) + L" (chosen by this user: " +
                 (user.empty() ? L"none" : user) + L"; by the installer: " + (installer.empty() ? L"none" : installer) + L")");
}

// --- Windows -----------------------------------------------------------------------------------

std::wstring EditionName(const std::wstring &id) {
    static const std::pair<const wchar_t *, const wchar_t *> names[] = {
        {L"Core", L"Home"},
        {L"CoreN", L"Home N"},
        {L"CoreSingleLanguage", L"Home Single Language"},
        {L"CoreCountrySpecific", L"Home China"},
        {L"Professional", L"Pro"},
        {L"ProfessionalN", L"Pro N"},
        {L"ProfessionalWorkstation", L"Pro for Workstations"},
        {L"ProfessionalEducation", L"Pro Education"},
        {L"Education", L"Education"},
        {L"Enterprise", L"Enterprise"},
        {L"EnterpriseS", L"Enterprise LTSC"},
        {L"IoTEnterprise", L"IoT Enterprise"},
        {L"IoTEnterpriseS", L"IoT Enterprise LTSC"},
    };
    for (const auto &[edition, name] : names)
        if (EqualsNoCase(id, edition)) return name;
    return id.empty() ? L"unknown" : id;
}

void Windows(std::wstring &out) {
    Heading(out, L"Windows");
    const wchar_t *nt = L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion";
    std::wstring product = RegString(HKEY_LOCAL_MACHINE, nt, L"ProductName");
    const std::wstring display = RegString(HKEY_LOCAL_MACHINE, nt, L"DisplayVersion");
    const std::wstring build = RegString(HKEY_LOCAL_MACHINE, nt, L"CurrentBuildNumber");
    const std::wstring edition = RegString(HKEY_LOCAL_MACHINE, nt, L"EditionID");
    DWORD ubr = 0;
    const bool hasUbr = RegDword(HKEY_LOCAL_MACHINE, nt, L"UBR", &ubr);
    // Windows 11 still names itself Windows 10 there; its builds start at 22000.
    long long number = 0;
    if (ParseInt(build, &number) && number >= 22000 && product.rfind(L"Windows 10", 0) == 0) product.replace(0, 10, L"Windows 11");
    Add(out, L"Windows: " + (product.empty() ? std::wstring(L"unknown") : product) + (display.empty() ? L"" : L", version " + display) +
                 L", build " + build + (hasUbr ? Format(L".%lu", ubr) : L""));
    Add(out, L"Edition: " + EditionName(edition) + L" (EditionID " + (edition.empty() ? L"not set" : edition) + L")");

    wchar_t name[LOCALE_NAME_MAX_LENGTH] = L"";
    LCIDToLocaleName(MAKELCID(GetUserDefaultUILanguage(), SORT_DEFAULT), name, LOCALE_NAME_MAX_LENGTH, 0);
    std::wstring preferred;
    ULONG count = 0, length = 0;
    if (GetUserPreferredUILanguages(MUI_LANGUAGE_NAME, &count, nullptr, &length) && length) {
        std::wstring list(length, L'\0');
        if (GetUserPreferredUILanguages(MUI_LANGUAGE_NAME, &count, list.data(), &length))
            for (const wchar_t *p = list.c_str(); *p; p += wcslen(p) + 1) preferred += (preferred.empty() ? L"" : L", ") + std::wstring(p);
    }
    Add(out, std::wstring(L"Display language: ") + (name[0] ? name : L"unknown") + (preferred.empty() ? L"" : L" (preferred: " + preferred + L")"));
    wchar_t region[LOCALE_NAME_MAX_LENGTH] = L"";
    GetUserDefaultLocaleName(region, LOCALE_NAME_MAX_LENGTH);
    Add(out, std::wstring(L"Regional format: ") + (region[0] ? region : L"unknown"));
}

// --- Displays and graphics adapters ------------------------------------------------------------

// What Windows' display configuration says of each active display, by its GDI name (\\.\DISPLAYn).
struct Target {
    UINT32 refreshNum = 0, refreshDen = 0;
    bool colourKnown = false, hdrSupported = false, advancedColour = false, wideColourForced = false;
    UINT32 bitsPerChannel = 0;
};

std::map<std::wstring, Target> Targets() {
    std::map<std::wstring, Target> out;
    UINT32 paths = 0, modes = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &paths, &modes) != ERROR_SUCCESS) return out;
    std::vector<DISPLAYCONFIG_PATH_INFO> pathInfo(paths);
    std::vector<DISPLAYCONFIG_MODE_INFO> modeInfo(modes);
    if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &paths, pathInfo.data(), &modes, modeInfo.data(), nullptr) != ERROR_SUCCESS)
        return out;
    pathInfo.resize(paths);
    for (const DISPLAYCONFIG_PATH_INFO &p : pathInfo) {
        DISPLAYCONFIG_SOURCE_DEVICE_NAME source{};
        source.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
        source.header.size = sizeof(source);
        source.header.adapterId = p.sourceInfo.adapterId;
        source.header.id = p.sourceInfo.id;
        if (DisplayConfigGetDeviceInfo(&source.header) != ERROR_SUCCESS) continue;
        if (out.count(source.viewGdiDeviceName)) continue;  // a clone: its first display stands for it
        Target t;
        t.refreshNum = p.targetInfo.refreshRate.Numerator;
        t.refreshDen = p.targetInfo.refreshRate.Denominator;
        DISPLAYCONFIG_GET_ADVANCED_COLOR_INFO colour{};
        colour.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_ADVANCED_COLOR_INFO;
        colour.header.size = sizeof(colour);
        colour.header.adapterId = p.targetInfo.adapterId;
        colour.header.id = p.targetInfo.id;
        if (DisplayConfigGetDeviceInfo(&colour.header) == ERROR_SUCCESS) {
            t.colourKnown = true;
            t.hdrSupported = colour.advancedColorSupported;
            t.advancedColour = colour.advancedColorEnabled;
            t.wideColourForced = colour.wideColorEnforced;
            t.bitsPerChannel = colour.bitsPerColorChannel;
        }
        out[source.viewGdiDeviceName] = t;
    }
    return out;
}

struct Adapter {
    DXGI_ADAPTER_DESC1 desc{};
    std::wstring driver;
    std::vector<std::wstring> outputs;  // GDI names of the displays it drives
};

std::vector<Adapter> Adapters() {
    std::vector<Adapter> out;
    ComPtr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return out;
    for (UINT i = 0;; ++i) {
        ComPtr<IDXGIAdapter1> adapter;
        if (factory->EnumAdapters1(i, &adapter) == DXGI_ERROR_NOT_FOUND) break;
        Adapter a;
        if (FAILED(adapter->GetDesc1(&a.desc))) continue;
        // The user-mode driver's version, which is what Device Manager calls the driver version.
        LARGE_INTEGER umd{};
        if (SUCCEEDED(adapter->CheckInterfaceSupport(__uuidof(IDXGIDevice), &umd)))
            a.driver = Format(L"%u.%u.%u.%u", HIWORD(umd.HighPart), LOWORD(umd.HighPart), HIWORD(umd.LowPart), LOWORD(umd.LowPart));
        for (UINT j = 0;; ++j) {
            ComPtr<IDXGIOutput> output;
            if (adapter->EnumOutputs(j, &output) == DXGI_ERROR_NOT_FOUND) break;
            DXGI_OUTPUT_DESC od{};
            if (SUCCEEDED(output->GetDesc(&od))) a.outputs.push_back(od.DeviceName);
        }
        out.push_back(std::move(a));
    }
    return out;
}

std::wstring Hertz(UINT32 num, UINT32 den) {
    if (!num || !den) return L"refresh rate unknown";
    std::wstring text = Format(L"%.2f", (double)num / den);
    while (text.back() == L'0') text.pop_back();
    if (text.back() == L'.') text.pop_back();
    return text + L" Hz";
}

void Displays(std::wstring &out, const std::vector<Adapter> &adapters) {
    const std::vector<MonitorInfo> monitors = EnumerateMonitors();
    const std::map<std::wstring, Target> targets = Targets();
    Heading(out, L"Displays");
    if (monitors.empty()) Add(out, L"none");
    int n = 0;
    for (const MonitorInfo &m : monitors) {
        std::wstring line = Format(L"%d. %s (%s): %ldx%ld at (%ld, %ld)", ++n, m.name.empty() ? L"no name" : m.name.c_str(),
                                   m.gdiName.c_str(), m.rect.right - m.rect.left, m.rect.bottom - m.rect.top, m.rect.left, m.rect.top);
        UINT dpiX = 0, dpiY = 0;
        if (m.handle && SUCCEEDED(GetDpiForMonitor(m.handle, MDT_EFFECTIVE_DPI, &dpiX, &dpiY)) && dpiX)
            line += Format(L", scale %u%%", (dpiX * 100 + 48) / 96);
        const auto t = targets.find(m.gdiName);
        if (t != targets.end()) {
            line += L", " + Hertz(t->second.refreshNum, t->second.refreshDen);
        } else {
            DEVMODEW mode{};
            mode.dmSize = sizeof(mode);
            if (EnumDisplaySettingsW(m.gdiName.c_str(), ENUM_CURRENT_SETTINGS, &mode) && mode.dmDisplayFrequency > 1)
                line += Format(L", %lu Hz", mode.dmDisplayFrequency);
        }
        if (m.primary) line += L", primary";
        if (t == targets.end() || !t->second.colourKnown) {
            line += L", HDR unknown";
        } else {
            const Target &c = t->second;
            // Advanced colour is on for HDR, and for automatic colour management on an SDR display,
            // which is what Windows enforcing wide colour means.
            const bool hdr = c.advancedColour && !c.wideColourForced;
            line += hdr ? L", HDR on" : c.hdrSupported ? L", HDR off" : L", HDR not supported";
            if (c.advancedColour && c.wideColourForced) line += L" (automatic colour management on)";
            if (c.bitsPerChannel) line += Format(L", %u bits per channel", c.bitsPerChannel);
        }
        for (size_t i = 0; i < adapters.size(); ++i)
            if (std::find(adapters[i].outputs.begin(), adapters[i].outputs.end(), m.gdiName) != adapters[i].outputs.end())
                line += Format(L", graphics adapter %zu", i + 1);
        Add(out, line);
    }
}

void GraphicsAdapters(std::wstring &out, const std::vector<Adapter> &adapters) {
    Heading(out, L"Graphics adapters");
    if (adapters.empty()) Add(out, L"none found");
    for (size_t i = 0; i < adapters.size(); ++i) {
        const DXGI_ADAPTER_DESC1 &d = adapters[i].desc;
        std::wstring line = Format(L"%zu. %s (vendor %04X, device %04X), driver %s", i + 1, d.Description, d.VendorId, d.DeviceId,
                                   adapters[i].driver.empty() ? L"version unknown" : adapters[i].driver.c_str());
        if (d.DedicatedVideoMemory) line += L", " + Size(d.DedicatedVideoMemory) + L" of its own memory";
        if (d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) line += L", software";
        // A virtual display's adapter takes the name of the one that draws for it: the LUID and the
        // displays each drives tell them apart.
        line += Format(L", LUID %08lX:%08lX, ", (unsigned long)d.AdapterLuid.HighPart, d.AdapterLuid.LowPart);
        std::wstring drives;
        for (const std::wstring &o : adapters[i].outputs) drives += (drives.empty() ? L"" : L", ") + o;
        line += drives.empty() ? L"drives no display" : L"drives " + drives;
        Add(out, line);
    }
}

// --- The service and Windows' settings ---------------------------------------------------------

void Service(std::wstring &out) {
    Heading(out, L"Lock screen service");
    const DWORD state = machine::ServiceState();
    const wchar_t *said = L"in another state";
    switch (state) {
    case 0: said = L"not installed, or not readable"; break;
    case SERVICE_STOPPED: said = L"stopped"; break;
    case SERVICE_START_PENDING: said = L"starting"; break;
    case SERVICE_STOP_PENDING: said = L"stopping"; break;
    case SERVICE_RUNNING: said = L"running"; break;
    case SERVICE_PAUSED: said = L"paused"; break;
    }
    Add(out, std::wstring(L"Service AnimeLogon: ") + said + (state ? (machine::ServiceAutoStart() ? L", starts automatically" : L", starts manually") : L""));
    Add(out, std::wstring(L"Enable AnimeLogon is on: ") + YesNo(machine::IsOn()));
    Add(out, std::wstring(L"Paused from the logon screen (Ctrl+Alt+F11): ") + YesNo(machine::Paused()));
    Add(out, std::wstring(L"Installed without being switched on yet (setup pending): ") + YesNo(machine::SetupPending()));
}

std::wstring CurrentSid() {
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
    return sid;
}

// A file type the installer registers: whether its ProgID is there, and whether it is the type's default.
std::wstring FileType(const wchar_t *extension, const wchar_t *progId) {
    const std::wstring classes = L"SOFTWARE\\Classes\\";
    if (!KeyExists(HKEY_LOCAL_MACHINE, (classes + progId).c_str())) return L"not registered";
    const std::wstring chosen = RegString(HKEY_LOCAL_MACHINE, (classes + extension).c_str(), L"");
    return std::wstring(L"registered (") + progId + L"), " +
           (EqualsNoCase(chosen, progId) ? L"opened with AnimeLogon by default" : L"another program is the default");
}

void Changes(std::wstring &out) {
    Heading(out, L"Changes to Windows");
    Add(out, std::wstring(L"Windows lock screen turned off (policy NoLockScreen = 1): ") + YesNo(machine::WindowsLockScreenApplied()));
    const std::wstring sid = CurrentSid();
    DWORD hidden = 0;
    const std::wstring key = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\SystemProtectedUserData\\" + sid + L"\\AnyoneRead\\LockScreen";
    const bool set = !sid.empty() && RegDword(HKEY_LOCAL_MACHINE, key.c_str(), L"HideLogonBackgroundImage", &hidden);
    Add(out, std::wstring(L"Sign-in screen shows this account's lock screen picture: ") +
                 (!set ? L"yes (HideLogonBackgroundImage not set)" : hidden ? L"no (HideLogonBackgroundImage = 1)" : L"yes (HideLogonBackgroundImage = 0)"));
    Add(out, std::wstring(L"Group policy hiding the sign-in background (DisableLogonBackgroundImage): ") +
                 (machine::LogonBackgroundDisabledByPolicy() ? L"set" : L"not set"));
    Add(out, std::wstring(L"This account's lock screen picture: ") +
                 (lockscreen::RestorePending() ? L"set by AnimeLogon, the original kept to put back" : L"not set by AnimeLogon"));
    const std::wstring machinePicture = RegString(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\PersonalizationCSP", L"LockScreenImagePath");
    Add(out, L"Lock screen picture for the whole computer (PersonalizationCSP): " + (machinePicture.empty() ? std::wstring(L"not set") : machinePicture));
    signin::Want want;
    std::wstring why;
    Add(out, signin::Load(&want, &why) ? L"Sign-in background last made from theme " + want.theme : L"Sign-in background made by the lock screen: none (" + why + L")");
    const std::wstring run = RegString(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Run", L"AnimeLogon");
    Add(out, L"Startup entry for the system tray icon: " + (run.empty() ? std::wstring(L"missing") : run));
    Add(out, L".altheme files: " + FileType(L".altheme", L"AnimeLogon.Theme"));
    Add(out, L".alplugin files: " + FileType(L".alplugin", L"AnimeLogon.Plugin"));
    Add(out, L".alcomp files: " + FileType(L".alcomp", L"AnimeLogon.Component"));
    Add(out, std::wstring(L"Start menu shortcut: ") + (FileExists(KnownFolder(FOLDERID_CommonPrograms) + L"\\AnimeLogon.lnk") ? L"present" : L"missing"));
    const std::wstring uninstall = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\AnimeLogon";
    Add(out, KeyExists(HKEY_LOCAL_MACHINE, uninstall.c_str())
                 ? L"Entry in Installed apps: present, version " + RegString(HKEY_LOCAL_MACHINE, uninstall.c_str(), L"DisplayVersion")
                 : L"Entry in Installed apps: missing");
    std::wstring others;
    for (const others::Program &p : others::Installed()) others += (others.empty() ? L"" : L", ") + p.name + (p.on ? L" (on)" : L" (off)");
    Add(out, L"Other programs that replace the logon screen: " + (others.empty() ? std::wstring(L"none installed") : others));
}

// The most recent ways the lock screen ended, from the launcher's log and the generation before it.
void Ends(std::wstring &out) {
    Heading(out, L"How the lock screen ended recently");
    std::string text, part;
    std::wstring problems;
    for (const wchar_t *name : {L"launcher.log.1", L"launcher.log"}) {
        unsigned long long skipped = 0, size = 0;
        const DWORD e = ReadEnd(paths::LogPath(name), kLauncherLogCap, &part, &skipped, &size);
        if (e == ERROR_SUCCESS) text += Tail(part, kLauncherLogCap, skipped);
        else if (e != ERROR_FILE_NOT_FOUND) problems += std::wstring(L"; ") + name + L": " + Unreadable(e);
    }
    const std::vector<std::string> exits = diagnostics::Exits(text, kExitsShown);
    Add(out, L"The launcher logs each end of the overlay with its exit code. 0: not dismissed; 2: no graphics device at start; "
             L"3: dismissed (also the watchdog and aborts); any other code is a crash, and counts as dismissed.");
    if (exits.empty()) Add(out, L"None recorded" + problems);
    else if (!problems.empty()) Add(out, L"Not read" + problems);
    for (const std::string &line : exits) Add(out, FromUtf8(line));
}

// --- Themes ------------------------------------------------------------------------------------

std::wstring H264Profile(UINT32 profile) {
    switch (profile) {
    case 66: return L"Baseline";
    case 77: return L"Main";
    case 88: return L"Extended";
    case 100: return L"High";
    case 110: return L"High 10";
    case 122: return L"High 4:2:2";
    case 244: return L"High 4:4:4";
    }
    return Format(L"profile %u", profile);
}

// What Media Foundation says of a video's picture: codec, profile and level, range, matrix, bit rate.
std::wstring VideoFormat(const std::wstring &path) {
    ComPtr<IMFSourceReader> reader;
    HRESULT hr = MFCreateSourceReaderFromURL(path.c_str(), nullptr, &reader);
    ComPtr<IMFMediaType> type;
    if (SUCCEEDED(hr)) hr = reader->GetNativeMediaType((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, &type);
    if (FAILED(hr)) return Format(L"its format cannot be read (0x%08lX)", (unsigned long)hr);
    GUID subtype{};
    type->GetGUID(MF_MT_SUBTYPE, &subtype);
    const UINT32 profile = MFGetAttributeUINT32(type.Get(), MF_MT_MPEG2_PROFILE, 0);
    const UINT32 level = MFGetAttributeUINT32(type.Get(), MF_MT_MPEG2_LEVEL, 0);
    std::wstring text;
    if (subtype == MFVideoFormat_H264) {
        text = L"H.264";
        if (profile) text += L" " + H264Profile(profile);
        if (level) text += Format(L", level %u.%u", level / 10, level % 10);
    } else {
        const DWORD c = subtype.Data1;
        text = subtype == MFVideoFormat_HEVC ? L"HEVC" : Format(L"%c%c%c%c", (wchar_t)(c & 0xFF), (wchar_t)((c >> 8) & 0xFF), (wchar_t)((c >> 16) & 0xFF), (wchar_t)(c >> 24));
        if (profile) text += Format(L", profile %u", profile);
        if (level) text += Format(L", level %u", level);
    }
    switch (MFGetAttributeUINT32(type.Get(), MF_MT_VIDEO_NOMINAL_RANGE, 0)) {
    case MFNominalRange_0_255: text += L", full range"; break;
    case MFNominalRange_16_235: text += L", limited range"; break;
    }
    switch (MFGetAttributeUINT32(type.Get(), MF_MT_YUV_MATRIX, 0)) {
    case MFVideoTransferMatrix_BT709: text += L", BT.709"; break;
    case MFVideoTransferMatrix_BT601: text += L", BT.601"; break;
    case MFVideoTransferMatrix_SMPTE240M: text += L", SMPTE 240M"; break;
    case MFVideoTransferMatrix_BT2020_10:
    case MFVideoTransferMatrix_BT2020_12: text += L", BT.2020"; break;
    }
    // Fields only: an H.264 stream is "mixed" to Media Foundation whether or not it holds any.
    switch (MFGetAttributeUINT32(type.Get(), MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive)) {
    case MFVideoInterlace_FieldInterleavedUpperFirst:
    case MFVideoInterlace_FieldInterleavedLowerFirst:
    case MFVideoInterlace_FieldSingleUpper:
    case MFVideoInterlace_FieldSingleLower: text += L", interlaced"; break;
    }
    if (const UINT32 bits = MFGetAttributeUINT32(type.Get(), MF_MT_AVG_BITRATE, 0)) text += Format(L", %.1f Mbit/s", bits / 1e6);
    return text;
}

std::wstring Wallpaper(const std::wstring &ref, const std::vector<WallpaperInfo> &wallpapers) {
    if (ref == kDefaultWallpaper) return L"the built-in gradient";
    if (ref == kNoWallpaper) return L"none";
    const auto w = std::find_if(wallpapers.begin(), wallpapers.end(), [&](const WallpaperInfo &i) { return i.id == ref; });
    if (w == wallpapers.end()) return ref + L", not installed";
    std::wstring text = ref + (ref == kBundledWallpaper ? L" (the bundled wallpaper): " : L": ");
    switch (w->kind) {
    case WallpaperKind::Image:
        text += Format(L"picture, %dx%d", w->width, w->height);
        break;
    case WallpaperKind::Video: {
        const double fps = w->frameRateDen ? (double)w->frameRateNum / w->frameRateDen : 0;
        text += Format(L"video, %dx%d, %.3g fps, %.1f s, %s", w->width, w->height, fps, w->durationMs / 1000.0,
                       w->hasAudio ? L"with sound" : L"no sound");
        if (!w->videoPath.empty()) text += L", " + VideoFormat(w->videoPath);
        if (HdrVideoOf(*w) != HdrTransfer::None)
            text += Format(L", HDR (%s, %s), %s, %s", HdrVideoOf(*w) == HdrTransfer::Hlg ? L"HLG" : L"PQ", w->codec == HdrCodec::Av1 ? L"AV1" : L"VP9",
                           w->fallbackPath.empty() ? L"no SDR copy" : L"with an SDR copy", w->stillPath.empty() ? L"no still" : L"with a still");
        break;
    }
    case WallpaperKind::Scene:
        text += Format(L"scene, %dx%d", w->width, w->height);
        if (w->sceneLegacy) text += L", first scene format (only its still is shown)";
        if (w->sceneVideo) text += L", drawn as a video";
        break;
    case WallpaperKind::Plugin:
        text += L"plugin, version " + w->pluginVersion + Format(L", contract %d", w->pluginContract);
        break;
    case WallpaperKind::Web:
        text += Format(L"web page %s, %u files, still %dx%d, from %s", w->webEntry.c_str(), w->webFiles, w->width, w->height,
                       w->webOrigin.c_str());
        break;
    }
    if (w->bytes) text += L", " + Size(w->bytes);
    return text;
}

std::wstring Themes(const Inputs &inputs) {
    std::wstring out;
    Add(out, Format(L"%zu themes. Kind: built-in, imported or plugin (a theme bound to a plugin, its wallpaper). "
                    L"In use: on the logon screen, on any display.",
                    inputs.themes.size()));
    for (const ThemeRow &t : inputs.themes) {
        out += L"\r\n";
        Add(out, t.id + L"  " + (t.builtIn ? L"built-in" : t.plugin ? L"plugin" : L"imported") + (t.inUse ? L", in use" : L"") +
                     Format(L", %zu component(s) shown", t.components));
        Add(out, L"    wallpaper " + Wallpaper(t.wallpaper, inputs.wallpapers));
    }
    return out;
}

// --- Logs --------------------------------------------------------------------------------------

struct Log {
    std::wstring path;
    std::string entry;  // its name in the archive
    bool previous = false;  // <name>.log.1, the generation before
    int rank = 0;
};

// The order logs are taken in, until there is no room: the lock screen first, then the settings app.
int Rank(const std::wstring &name) {
    static const wchar_t *order[] = {L"overlay", L"launcher", L"app", L"agent", L"tray", L"config", L"install", L"uninstall"};
    const std::wstring base = name.substr(0, name.find(L'.'));
    for (int i = 0; i < (int)ARRAYSIZE(order); ++i)
        if (EqualsNoCase(base, order[i])) return i;
    return (int)ARRAYSIZE(order);
}

void FindLogs(const std::wstring &dir, const char *folder, std::vector<Log> *logs) {
    WIN32_FIND_DATAW fd;
    HANDLE find = FindFirstFileW((dir + L"\\*").c_str(), &fd);
    if (find == INVALID_HANDLE_VALUE) return;
    do {
        if (fd.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) continue;
        const std::wstring name = fd.cFileName;
        const auto ends = [&](const wchar_t *suffix) {
            const size_t n = wcslen(suffix);
            return name.size() > n && _wcsicmp(name.c_str() + name.size() - n, suffix) == 0;
        };
        const bool previous = ends(L".log.1");
        if (!previous && !ends(L".log")) continue;
        logs->push_back({dir + L"\\" + name, std::string(folder) + ToUtf8(name), previous, Rank(name)});
    } while (FindNextFileW(find, &fd));
    FindClose(find);
}

}  // namespace

Person Mine() {
    Person p;
    std::vector<std::wstring> bases;
    if (const std::wstring profile = KnownFolder(FOLDERID_Profile); !profile.empty()) bases.push_back(profile);
    wchar_t env[MAX_PATH] = L"";
    const DWORD n = GetEnvironmentVariableW(L"USERPROFILE", env, MAX_PATH);
    if (n && n < MAX_PATH) bases.push_back(env);
    for (const std::wstring &base : std::vector<std::wstring>(bases)) {
        wchar_t shortPath[MAX_PATH] = L"";
        const DWORD s = GetShortPathNameW(base.c_str(), shortPath, MAX_PATH);
        if (s && s < MAX_PATH) bases.push_back(shortPath);
    }
    for (const std::wstring &base : bases) {
        p.profiles.push_back(base);
        std::wstring forward = base, doubled;
        std::replace(forward.begin(), forward.end(), L'\\', L'/');
        for (wchar_t c : base) doubled += c == L'\\' ? std::wstring(L"\\\\") : std::wstring(1, c);
        p.profiles.push_back(forward);
        p.profiles.push_back(doubled);
        // The profile folder's own name, which is usually the account's.
        const size_t slash = base.find_last_of(L"\\/");
        if (slash != std::wstring::npos) p.names.push_back(base.substr(slash + 1));
    }
    wchar_t name[256];
    DWORD size = ARRAYSIZE(name);
    if (GetUserNameW(name, &size)) p.names.push_back(name);
    ULONG full = ARRAYSIZE(name);
    if (GetUserNameExW(NameDisplay, name, &full) && name[0]) p.names.push_back(name);
    // A name of one letter would take that letter out of every word standing alone.
    p.names.erase(std::remove_if(p.names.begin(), p.names.end(), [](const std::wstring &s) { return s.size() < 2; }), p.names.end());
    return p;
}

bool Write(const Inputs &inputs, const std::wstring &zip, std::wstring *why) {
    const Person person = Mine();
    std::vector<package::Item> items;
    const auto text = [&](const char *name, const std::string &utf8) { items.push_back({name, L"", std::vector<uint8_t>(utf8.begin(), utf8.end())}); };

    // settings.ini, and the theme list.
    std::wstring notes;
    {
        std::string bytes;
        unsigned long long skipped = 0, size = 0;
        const DWORD e = ReadEnd(paths::SettingsPath(), 1024 * 1024, &bytes, &skipped, &size);
        if (e == ERROR_SUCCESS) text("settings.ini", ScrubUtf8(Tail(bytes, bytes.size(), skipped), person));
        else notes = L"settings.ini: not included, " + (e == ERROR_FILE_NOT_FOUND ? std::wstring(L"there is none") : Unreadable(e));
    }
    text("themes.txt", ToUtf8(Scrub(Themes(inputs), person)));

    // The logs, newest generation first, each cut to its end, until there is no more room.
    std::vector<Log> logs;
    FindLogs(paths::LogDir(), "logs/machine/", &logs);
    FindLogs(paths::UserDataDir(), "logs/user/", &logs);
    std::stable_sort(logs.begin(), logs.end(), [](const Log &a, const Log &b) {
        return a.previous != b.previous ? !a.previous : a.rank != b.rank ? a.rank < b.rank : a.entry < b.entry;
    });
    std::wstring included, left;
    size_t used = 0;
    for (const Log &log : logs) {
        const std::wstring name = FromUtf8(log.entry);
        const size_t room = kLogsCap - std::min(used, kLogsCap);
        if (room < kLeastLog) {
            left += L"\r\n  " + name + L": left out to keep the archive small";
            continue;
        }
        std::string bytes;
        unsigned long long skipped = 0, size = 0;
        const DWORD e = ReadEnd(log.path, std::min(kLogCap, room), &bytes, &skipped, &size);
        if (e != ERROR_SUCCESS) {
            left += L"\r\n  " + name + L": " + Unreadable(e);
            continue;
        }
        const std::string kept = ScrubUtf8(Tail(bytes, bytes.size(), skipped), person);
        used += kept.size();
        items.push_back({log.entry, L"", std::vector<uint8_t>(kept.begin(), kept.end())});
        included += L"\r\n  " + name + (skipped ? L": the last " + Size(size - skipped) + L" of " + Size(size) : L": all of it, " + Size(size));
    }

    // The summary, first in the archive.
    std::wstring s;
    SYSTEMTIME now{};
    GetLocalTime(&now);
    TIME_ZONE_INFORMATION zone{};
    const DWORD z = GetTimeZoneInformation(&zone);
    const long bias = -(zone.Bias + (z == TIME_ZONE_ID_DAYLIGHT ? zone.DaylightBias : z == TIME_ZONE_ID_STANDARD ? zone.StandardBias : 0));
    Add(s, L"AnimeLogon diagnostics");
    Add(s, Format(L"Written %04u-%02u-%02u %02u:%02u:%02u (UTC%c%02ld:%02ld)", now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute,
                  now.wSecond, bias < 0 ? L'-' : L'+', std::labs(bias) / 60, std::labs(bias) % 60));
    Add(s, L"This archive was written on this computer and has not been sent anywhere. In every file in it, paths inside the "
           L"user's profile read %USERPROFILE%, and the user's account names read %USERNAME%.");
    AnimeLogon(s);
    Windows(s);
    const std::vector<Adapter> adapters = Adapters();
    Displays(s, adapters);
    GraphicsAdapters(s, adapters);
    Service(s);
    Changes(s);
    Ends(s);
    Heading(s, L"Logs");
    Add(s, L"Each log is cut to its most recent part, and logs are left out once the archive holds " + Size(kLogsCap) + L" of them.");
    Add(s, L"Included:" + (included.empty() ? std::wstring(L" none") : included));
    Add(s, L"Not included:" + (left.empty() ? std::wstring(L" none") : left));
    Add(s, L"The Steam helper (animelogon-steam.exe) keeps no log of its own: the settings app's log, app.log, records when it "
           L"starts and exits, in lines that begin \"steam:\".");
    if (!notes.empty()) Add(s, notes);
    Heading(s, L"Files in this archive");
    Add(s, L"summary.txt");
    for (const package::Item &item : items) Add(s, FromUtf8(item.name));
    const std::string summary = ToUtf8(Scrub(s, person));
    items.insert(items.begin(), package::Item{"summary.txt", L"", std::vector<uint8_t>(summary.begin(), summary.end())});

    std::wstring local;
    if (!why) why = &local;
    return package::WriteLoose(items, zip, why);
}

}  // namespace app::diagnostics
