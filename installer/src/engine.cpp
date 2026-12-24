#include "engine.h"

#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <exdisp.h>
#include <shldisp.h>
#include <shlguid.h>
#include <wrl/client.h>
#include <aclapi.h>
#include <tlhelp32.h>

#include <algorithm>
#include <functional>
#include <iterator>
#include <map>
#include <vector>

#include "animelogon/background.h"
#include "animelogon/components.h"
#include "animelogon/i18n.h"
#include "animelogon/library.h"
#include "animelogon/live.h"
#include "animelogon/liveoutput.h"
#include "animelogon/livepicture.h"
#include "animelogon/lockrestore.h"
#include "animelogon/log.h"
#include "animelogon/machine.h"
#include "animelogon/others.h"
#include "animelogon/paths.h"
#include "animelogon/plugin.h"
#include "animelogon/secure.h"
#include "animelogon/sessiondata.h"
#include "animelogon/settings.h"
#include "animelogon/sha256.h"
#include "animelogon/text.h"
#include "animelogon/theme.h"
#include "animelogon/version.h"
#include "animelogon/wallpaper.h"

#include "assoc.h"
#include "drives.h"
#include "payload.h"
#include "restart.h"
#include "webview2.h"

#pragma comment(lib, "mfuuid.lib")

using Microsoft::WRL::ComPtr;
using namespace animelogon;

namespace engine {

namespace {

using i18n::Tr;

// What is installed is listed once, in installer/CMakeLists.txt (payload.h): the programs --
// WebView2Loader.dll is the settings app's, which finds the Edge WebView2 runtime its page runs in --
// and the licences of AnimeLogon and of the code it carries, beside them. Only install.exe as built
// carries the licences; a build run from its own folder installs the programs beside it, without.

DWORD SceneReadAccess(const std::wstring &path, bool directory) {
    BYTE sid[SECURITY_MAX_SID_SIZE]; DWORD size = sizeof(sid);
    if (!CreateWellKnownSid(WinBuiltinAnyPackageSid,nullptr,sid,&size)) return GetLastError();
    PACL oldAcl = nullptr, newAcl = nullptr; PSECURITY_DESCRIPTOR sd = nullptr;
    DWORD e = GetNamedSecurityInfoW(path.c_str(),SE_FILE_OBJECT,DACL_SECURITY_INFORMATION,nullptr,nullptr,&oldAcl,nullptr,&sd);
    if (e != ERROR_SUCCESS) return e;
    EXPLICIT_ACCESSW access{};
    access.grfAccessPermissions = directory ? FILE_TRAVERSE | FILE_READ_ATTRIBUTES | READ_CONTROL : FILE_GENERIC_READ | FILE_GENERIC_EXECUTE;
    access.grfAccessMode = GRANT_ACCESS; access.grfInheritance = NO_INHERITANCE;
    access.Trustee.TrusteeForm = TRUSTEE_IS_SID; access.Trustee.ptstrName = reinterpret_cast<LPWSTR>(sid);
    // A protected DACL stays protected: <drive>:\AnimeLogon must not start inheriting from the
    // drive's root, which lets Authenticated Users change what is made in it.
    SECURITY_DESCRIPTOR_CONTROL control = 0; DWORD revision = 0;
    const bool isProtected = GetSecurityDescriptorControl(sd,&control,&revision) && (control & SE_DACL_PROTECTED);
    const SECURITY_INFORMATION what = DACL_SECURITY_INFORMATION | (isProtected ? PROTECTED_DACL_SECURITY_INFORMATION : 0);
    e = SetEntriesInAclW(1,&access,oldAcl,&newAcl);
    if (e == ERROR_SUCCESS) e = SetNamedSecurityInfoW(const_cast<LPWSTR>(path.c_str()),SE_FILE_OBJECT,what,nullptr,nullptr,newAcl,nullptr);
    if (newAcl) LocalFree(newAcl); LocalFree(sd); return e;
}

// The same for the web wallpaper runtime's folder, whole: every AppContainer may read and run
// what is in it and in what is made in it later. web.exe runs in a zero-capability one and loads
// libcef.dll and the rest from beside itself. Program Files grants this already; <drive>:\AnimeLogon
// does not.
DWORD ContainersReadTree(const std::wstring &dir) {
    BYTE sid[SECURITY_MAX_SID_SIZE]; DWORD size = sizeof(sid);
    if (!CreateWellKnownSid(WinBuiltinAnyPackageSid,nullptr,sid,&size)) return GetLastError();
    PACL oldAcl = nullptr, newAcl = nullptr; PSECURITY_DESCRIPTOR sd = nullptr;
    DWORD e = GetNamedSecurityInfoW(dir.c_str(),SE_FILE_OBJECT,DACL_SECURITY_INFORMATION,nullptr,nullptr,&oldAcl,nullptr,&sd);
    if (e != ERROR_SUCCESS) return e;
    EXPLICIT_ACCESSW access{};
    access.grfAccessPermissions = FILE_GENERIC_READ | FILE_GENERIC_EXECUTE;
    access.grfAccessMode = GRANT_ACCESS; access.grfInheritance = SUB_CONTAINERS_AND_OBJECTS_INHERIT;
    access.Trustee.TrusteeForm = TRUSTEE_IS_SID; access.Trustee.ptstrName = reinterpret_cast<LPWSTR>(sid);
    // Set by name, which passes the new entry on to what the folder already holds (an update's files).
    e = SetEntriesInAclW(1,&access,oldAcl,&newAcl);
    if (e == ERROR_SUCCESS) e = SetNamedSecurityInfoW(const_cast<LPWSTR>(dir.c_str()),SE_FILE_OBJECT,DACL_SECURITY_INFORMATION,nullptr,nullptr,newAcl,nullptr);
    if (newAcl) LocalFree(newAcl); LocalFree(sd); return e;
}

// Installed by earlier versions and no longer: config.exe was the settings app before
// animelogon.exe. Deleted by install and by uninstall.
const wchar_t *const kRetired[] = {L"config.exe"};

constexpr const wchar_t *kDisplayName = L"AnimeLogon";
constexpr const wchar_t *kUninstallKey =
    L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\AnimeLogon";
// The app is the theme library as well as the settings, so its shortcut carries its own name, the
// same in every language. Version 0.1.0 named it after the settings.
constexpr const wchar_t *kShortcut = L"AnimeLogon.lnk";
constexpr const wchar_t *kOldShortcut = L"AnimeLogon \u8bbe\u7f6e.lnk";
constexpr const wchar_t *kProjectUrl = L"https://github.com/helloyork/AnimeLogon";
// Windows starts the icon in the notification area at every sign-in, for every account, from here;
// it ends at once where settings.ini's `tray` is off.
constexpr const wchar_t *kRunKey = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr const wchar_t *kRunValue = L"AnimeLogon";
// How long the settings app and the icon are given to close before their file is replaced.
constexpr DWORD kCloseWaitMs = 5000;

std::wstring KnownFolder(REFKNOWNFOLDERID id) {
    wchar_t *base = nullptr;
    std::wstring dir;
    if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &base)) && base) dir = base;
    CoTaskMemFree(base);
    return dir;
}

std::wstring SourceDir() { return paths::ModuleDir(); }
std::wstring LauncherPath(const std::wstring &dir) { return dir + L"\\launcher.exe"; }
std::wstring AppPath(const std::wstring &dir) { return dir + L"\\animelogon.exe"; }

std::wstring Shortcut(REFKNOWNFOLDERID folder, const wchar_t *name) {
    const std::wstring dir = KnownFolder(folder);
    return dir.empty() ? std::wstring() : dir + L"\\" + name;
}

std::wstring WithError(const std::wstring &text, DWORD e) {
    return Tr("error.with_code", {{L"text", text}, {L"code", std::to_wstring(e)}});
}

DWORD WriteRegString(HKEY key, const wchar_t *name, const std::wstring &value) {
    return RegSetValueExW(key, name, 0, REG_SZ, reinterpret_cast<const BYTE *>(value.c_str()),
                          (DWORD)((value.size() + 1) * sizeof(wchar_t)));
}

DWORD WriteRegDword(HKEY key, const wchar_t *name, DWORD value) {
    return RegSetValueExW(key, name, 0, REG_DWORD, reinterpret_cast<const BYTE *>(&value), sizeof(value));
}

HRESULT CreateShortcut(const std::wstring &linkPath, const std::wstring &target, const std::wstring &icon) {
    ComPtr<IShellLinkW> link;
    HRESULT hr = CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link));
    if (FAILED(hr)) return hr;
    link->SetPath(target.c_str());
    link->SetIconLocation(icon.c_str(), 0);
    ComPtr<IPersistFile> file;
    hr = link.As(&file);
    return SUCCEEDED(hr) ? file->Save(linkPath.c_str(), TRUE) : hr;
}

DWORD WriteRunEntry(const std::wstring &targetDir) {
    HKEY key = nullptr;
    DWORD e = RegCreateKeyExW(HKEY_LOCAL_MACHINE, kRunKey, 0, nullptr, 0, KEY_SET_VALUE | KEY_WOW64_64KEY, nullptr, &key,
                              nullptr);
    if (e != ERROR_SUCCESS) return e;
    e = WriteRegString(key, kRunValue, L"\"" + AppPath(targetDir) + L"\" --tray");
    RegCloseKey(key);
    return e;
}

DWORD RemoveRunEntry() {
    HKEY key = nullptr;
    DWORD e = RegOpenKeyExW(HKEY_LOCAL_MACHINE, kRunKey, 0, KEY_SET_VALUE | KEY_WOW64_64KEY, &key);
    if (e == ERROR_SUCCESS) {
        e = RegDeleteValueW(key, kRunValue);
        RegCloseKey(key);
    }
    return e == ERROR_FILE_NOT_FOUND ? ERROR_SUCCESS : e;
}

// The settings app, its Editor and the icon in the notification area run animelogon.exe, which cannot be
// replaced or deleted while they do. Those on this desktop are asked to close, as at sign-out,
// and waited for; a sandbox's are not AnimeLogon's own (their title names the sandbox, and they
// run another copy). Another account's, signed in at the same time, are out of reach
// (WriteOver moves their file aside). Returns whether the icon was among them.
bool CloseRunningApp() {
    std::vector<HWND> windows;
    EnumWindows(
        [](HWND hwnd, LPARAM lp) -> BOOL {
            wchar_t name[32] = {}, title[32] = {};
            GetClassNameW(hwnd, name, ARRAYSIZE(name));
            GetWindowTextW(hwnd, title, ARRAYSIZE(title));
            const bool main = (wcscmp(name, L"AnimeLogonApp") == 0 || wcscmp(name, L"AnimeLogonTray") == 0) && wcscmp(title, kDisplayName) == 0;
            if (main || (wcscmp(name, L"AnimeLogonEditor") == 0 && wcscmp(title, L"AnimeLogon Editor") == 0))
                reinterpret_cast<std::vector<HWND> *>(lp)->push_back(hwnd);
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&windows));
    bool tray = false;
    std::vector<HANDLE> processes;
    for (HWND w : windows) {
        wchar_t name[32] = {};
        GetClassNameW(w, name, ARRAYSIZE(name));
        tray = tray || wcscmp(name, L"AnimeLogonTray") == 0;
        DWORD pid = 0;
        GetWindowThreadProcessId(w, &pid);
        if (HANDLE p = OpenProcess(SYNCHRONIZE, FALSE, pid)) processes.push_back(p);
        PostMessageW(w, WM_CLOSE, 0, 0);
    }
    if (!processes.empty() &&
        WaitForMultipleObjects((DWORD)processes.size(), processes.data(), TRUE, kCloseWaitMs) == WAIT_TIMEOUT)
        ALOG(L"AnimeLogon's windows did not all close");
    else if (!windows.empty())
        ALOG(L"closed %zu of AnimeLogon's windows", windows.size());
    for (HANDLE p : processes) CloseHandle(p);
    return tray;
}

// Starts the icon in the notification area as the person whose desktop this is, not elevated as
// the installer is: through Explorer's own ShellExecute, the way the shell starts what is
// double-clicked.
// Nothing is started where this desktop has no shell (a scripted install as SYSTEM, a service's
// session): asking COM for the shell's windows there would start a server just to find none.
HRESULT StartTrayOnDesktop(const std::wstring &targetDir) {
    if (!GetShellWindow()) return S_FALSE;
    ComPtr<IShellWindows> windows;
    HRESULT hr = CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_LOCAL_SERVER, IID_PPV_ARGS(&windows));
    if (FAILED(hr)) return hr;
    VARIANT desktop{}, empty{};
    desktop.vt = VT_I4;
    desktop.lVal = CSIDL_DESKTOP;
    long hwnd = 0;
    ComPtr<IDispatch> found;
    hr = windows->FindWindowSW(&desktop, &empty, SWC_DESKTOP, &hwnd, SWFO_NEEDDISPATCH, &found);
    if (hr != S_OK || !found) return FAILED(hr) ? hr : E_FAIL;  // S_FALSE: no desktop window
    ComPtr<IServiceProvider> provider;
    ComPtr<IShellBrowser> browser;
    ComPtr<IShellView> view;
    ComPtr<IDispatch> background, application;
    ComPtr<IShellFolderViewDual> folder;
    ComPtr<IShellDispatch2> shell;
    if (FAILED(hr = found.As(&provider)) || FAILED(hr = provider->QueryService(SID_STopLevelBrowser, IID_PPV_ARGS(&browser))) ||
        FAILED(hr = browser->QueryActiveShellView(&view)) ||
        FAILED(hr = view->GetItemObject(SVGIO_BACKGROUND, IID_PPV_ARGS(&background))) || FAILED(hr = background.As(&folder)) ||
        FAILED(hr = folder->get_Application(&application)) || FAILED(hr = application.As(&shell)))
        return hr;
    BSTR file = SysAllocString(AppPath(targetDir).c_str());
    VARIANT args{}, dir{}, verb{}, show{};
    args.vt = dir.vt = verb.vt = VT_BSTR;
    args.bstrVal = SysAllocString(L"--tray");
    dir.bstrVal = SysAllocString(targetDir.c_str());
    verb.bstrVal = SysAllocString(L"open");
    show.vt = VT_I4;
    show.lVal = SW_SHOWNORMAL;
    hr = shell->ShellExecute(file, args, dir, verb, show);
    SysFreeString(file);
    VariantClear(&args);
    VariantClear(&dir);
    VariantClear(&verb);
    return hr;
}

// A quick size of the programs, for the uninstall entry's EstimatedSize: the files in the install
// directory and in the web wallpaper runtime's folders, the largest part.
DWORD SizeKb(const Target &target) {
    uint64_t total = 0;
    const std::wstring runtime = target.Runtime() + L"\\" + payload::kRuntimeDir;
    for (const std::wstring &d : {target.programs, runtime, runtime + L"\\locales"}) {
        WIN32_FIND_DATAW fd;
        HANDLE f = FindFirstFileW((d + L"\\*").c_str(), &fd);
        if (f == INVALID_HANDLE_VALUE) continue;
        do {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
                total += ((uint64_t)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
        } while (FindNextFileW(f, &fd));
        FindClose(f);
    }
    return (DWORD)(total / 1024);
}

DWORD WriteUninstallEntry(const Target &target) {
    const std::wstring &targetDir = target.programs;
    HKEY key = nullptr;
    DWORD e = RegCreateKeyExW(HKEY_LOCAL_MACHINE, kUninstallKey, 0, nullptr, 0, KEY_SET_VALUE | KEY_WOW64_64KEY,
                              nullptr, &key, nullptr);
    if (e != ERROR_SUCCESS) return e;
    const std::wstring uninstall = L"\"" + targetDir + L"\\uninstall.exe\"";
    const DWORD results[] = {
        WriteRegString(key, L"DisplayName", kDisplayName),
        WriteRegString(key, L"DisplayVersion", FromUtf8(ANIMELOGON_VERSION)),
        WriteRegString(key, L"Publisher", FromUtf8(ANIMELOGON_COMPANY)),
        WriteRegString(key, L"URLInfoAbout", kProjectUrl),
        WriteRegString(key, L"HelpLink", std::wstring(kProjectUrl) + L"/issues"),
        WriteRegString(key, L"InstallLocation", targetDir),
        WriteRegString(key, L"DisplayIcon", AppPath(targetDir)),
        WriteRegString(key, L"UninstallString", uninstall),
        WriteRegString(key, L"QuietUninstallString", uninstall + L" --quiet"),
        WriteRegDword(key, L"NoModify", 1),
        WriteRegDword(key, L"NoRepair", 1),
        WriteRegDword(key, L"EstimatedSize", SizeKb(target)),
    };
    RegCloseKey(key);
    for (DWORD r : results)
        if (r != ERROR_SUCCESS) return r;
    return ERROR_SUCCESS;
}

// <drive>:\AnimeLogon for a library on a drive other than Windows' own, and the library in it,
// pinned in the registry (library.h). The directory is made here with administrators-only
// permissions, or is one administrators already hold: an earlier install's, or what an uninstall
// that kept the themes left. One that anybody else made or could change is left alone -- it may
// be somebody's own folder -- and the install stops, saying so in `why`.
DWORD PrepareFolder(const std::wstring &dir, std::wstring *why) {
    std::wstring w;
    if (secure::RootIsOpen(dir.substr(0, 3), &w)) {
        ALOG(L"install: %s lets %s remove what is in it", dir.substr(0, 3).c_str(), w.c_str());
        *why = Tr("install.error.open_root", {{L"root", dir.substr(0, 3)}});
        return ERROR_ACCESS_DENIED;
    }
    if (GetFileAttributesW(dir.c_str()) == INVALID_FILE_ATTRIBUTES) {
        const DWORD gone = GetLastError();
        if (gone != ERROR_FILE_NOT_FOUND && gone != ERROR_PATH_NOT_FOUND) return gone;
        const DWORD e = secure::SecureDirectory(dir);
        if (e != ERROR_SUCCESS) return e;
    } else if (!secure::IsTrustedDirectory(dir, &w)) {
        ALOG(L"install: %s %s", dir.c_str(), w.c_str());
        *why = Tr("install.error.taken", {{L"dir", dir}});
        return ERROR_ALREADY_EXISTS;
    }
    const std::wstring kept = library::LibraryIn(dir);
    const DWORD e = secure::SecureDirectory(kept);
    return e == ERROR_SUCCESS ? library::Pin(kept) : e;
}

// %ProgramData%\AnimeLogon and the directories in it, taken back and emptied if anyone but
// an administrator could have prepared them: the logs, and the stores themes are made of (which
// are in the library, on another drive when one was chosen for it).
DWORD PrepareDataDir() {
    for (const std::wstring &dir : {paths::DataDir(), paths::LogDir(), WallpapersDir(), ComponentsDir(), ThemesDir()}) {
        const DWORD e = secure::SecureDirectory(dir);
        if (e != ERROR_SUCCESS) return e;
    }
    return ERROR_SUCCESS;
}

// The video install.exe carries for the bundled wallpaper (installer/CMakeLists.txt).
constexpr const wchar_t *kBundledVideo = L"soft-hills.mp4";

// The bundled wallpaper, the default theme's, written into the wallpaper store from install.exe
// itself and the way the settings app's elevated helper writes an imported one: administrators-
// only, wallpaper.ini written afresh, the sha256 computed from the video. An entry already there
// with the same video is kept -- the overlay may be showing it -- and anything else under the id
// is replaced.
DWORD PlaceBundledWallpaper() {
    const void *data = nullptr;
    DWORD size = 0;
    if (!payload::Bytes(kBundledVideo, 0, &data, &size)) return ERROR_FILE_NOT_FOUND;
    const std::wstring sha256 = Sha256Of(data, size);
    if (sha256.empty()) return ERROR_INVALID_DATA;
    WallpaperInfo have;
    if (LoadWallpaper(kBundledWallpaper, &have) && have.kind == WallpaperKind::Video && have.sha256 == sha256)
        return ERROR_SUCCESS;
    const std::wstring dir = WallpaperDir(kBundledWallpaper);
    DWORD e = secure::RemoveTree(dir);
    if (e == ERROR_SUCCESS) e = secure::SecureDirectory(dir);
    if (e == ERROR_SUCCESS) e = secure::WriteBytes(WallpaperVideoPath(kBundledWallpaper), data, size);
    if (e == ERROR_SUCCESS) {
        const std::string ini = ToUtf8(SerializeWallpaperInfo(BundledWallpaperInfo(sha256)));
        e = secure::WriteBytes(WallpaperInfoPath(kBundledWallpaper), ini.data(), ini.size());
    }
    if (e != ERROR_SUCCESS) secure::RemoveTree(dir);
    return e;
}

// The stores from before themes, videos\ and skins\. Nothing reads them, and nothing in them
// carries over: themes replaced them without a migration.
void RemoveOldStores() {
    for (const std::wstring &dir : {paths::DataDir() + L"\\videos", paths::DataDir() + L"\\skins"}) {
        const DWORD e = secure::RemoveTree(dir);
        if (e != ERROR_SUCCESS) ALOG(L"%s cannot be removed (%lu)", dir.c_str(), e);
    }
}

// How long settings.ini is waited for while another program holds it: a settings window or the icon
// in another session rewriting it holds it for a moment.
constexpr int kSettingsReadAttempts = 20;
constexpr DWORD kSettingsRetryMs = 100;

// What settings.ini, an administrator's, holds.
enum class SettingsText {
    Themes,      // it names a theme
    BeforeThem,  // it names none: one from before themes, whose keys mean nothing to this version
    Unreadable,  // it could not be read -- held by another program past the wait, larger than
                 // kMaxSettingsBytes -- and what it holds is not known: it is not written over
};

SettingsText ReadSettingsText(std::wstring *why) {
    std::vector<uint8_t> bytes;
    DWORD e = ERROR_SUCCESS;
    for (int attempt = 0; attempt < kSettingsReadAttempts; ++attempt) {
        if (secure::ReadFileBytes(paths::SettingsPath(), &bytes, kMaxSettingsBytes)) {
            const size_t skip = (bytes.size() >= 3 && bytes[0] == 0xEF && bytes[1] == 0xBB && bytes[2] == 0xBF) ? 3 : 0;
            return NamesATheme(FromUtf8(std::string_view((const char *)bytes.data() + skip, bytes.size() - skip)))
                       ? SettingsText::Themes
                       : SettingsText::BeforeThem;
        }
        e = GetLastError();
        if (e != ERROR_SHARING_VIOLATION) break;
        Sleep(kSettingsRetryMs);
    }
    // ReadFileBytes reads no more than the limit, and fails on a larger file without an error of its own.
    WIN32_FILE_ATTRIBUTE_DATA a{};
    if (GetFileAttributesExW(paths::SettingsPath().c_str(), GetFileExInfoStandard, &a) &&
        (a.nFileSizeHigh || a.nFileSizeLow > kMaxSettingsBytes))
        *why = L"is larger than " + std::to_wstring(kMaxSettingsBytes) + L" bytes";
    else
        *why = L"could not be read (" + std::to_wstring(e) + L")";
    return SettingsText::Unreadable;
}

// Deletes an installed file now, or queues it for the next restart if it is in use.
DWORD RemoveFileOrQueue(const std::wstring &path) {
    if (DeleteFileW(path.c_str())) return ERROR_SUCCESS;
    DWORD e = GetLastError();
    if (e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND) return ERROR_SUCCESS;
    if (MoveFileExW(path.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT)) {
        ALOG(L"%s is in use (%lu); deleted at the next restart", path.c_str(), e);
        return ERROR_SUCCESS;
    }
    e = GetLastError();
    ALOG(L"cannot delete %s (%lu)", path.c_str(), e);
    return e;
}

// Whether the settings app will find the Edge WebView2 runtime, asked of the loader it ships
// with, the copy just installed. Windows 11 has the runtime built in; Windows 10 may not.
// The ARM64 loader cannot be loaded into this x64 program; for ARM64 (Windows 11 only), the
// runtime's own registration answers instead.
bool WebView2RuntimePresent(const std::wstring &targetDir, USHORT arch) {
    if (arch != payload::OwnMachine()) return WebView2Installed();
    HMODULE loader = LoadLibraryExW((targetDir + L"\\WebView2Loader.dll").c_str(), nullptr,
                                    LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!loader) return false;
    using Find = HRESULT(STDAPICALLTYPE *)(PCWSTR, LPWSTR *);
    const auto find = reinterpret_cast<Find>(GetProcAddress(loader, "GetAvailableCoreWebView2BrowserVersionString"));
    LPWSTR version = nullptr;
    const bool present = find && SUCCEEDED(find(nullptr, &version)) && version;
    if (present) ALOG(L"install: WebView2 runtime %s", version);
    CoTaskMemFree(version);
    FreeLibrary(loader);
    return present;
}

// Writes an installed file with `write`. One still running -- the settings app or the tray icon in
// another account's session, which CloseRunningApp cannot reach -- is moved aside first (a running
// program's file can be renamed, not replaced) and deleted at the next restart; it goes on running
// until it ends, and the next start is the new one.
DWORD WriteOver(const std::wstring &to, const std::function<DWORD()> &write) {
    const DWORD e = write();
    if (e != ERROR_SHARING_VIOLATION && e != ERROR_ACCESS_DENIED) return e;
    const std::wstring aside = to + L"." + std::to_wstring(GetTickCount64()) + L".old";
    if (!MoveFileExW(to.c_str(), aside.c_str(), 0)) return e;
    const DWORD again = write();
    if (again != ERROR_SUCCESS) {
        MoveFileExW(aside.c_str(), to.c_str(), 0);
        return again;
    }
    MoveFileExW(aside.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
    ALOG(L"%s was in use: the old copy goes at the next restart", to.c_str());
    return ERROR_SUCCESS;
}

// Writes one program (the one for `arch`) or document into the install directory: from inside install.exe,
// or from beside it when this build carries none. A copy loses the mark of a download
// (Zone.Identifier) that CopyFileW carries over from files unpacked from a downloaded zip. The folder it
// goes into is made when it is not there.
DWORD Place(const wchar_t *name, USHORT arch, const std::wstring &to, bool required) {
    const bool carried = payload::Has(name, arch);
    const std::wstring from = SourceDir() + L"\\" + name;
    if (!carried && GetFileAttributesW(from.c_str()) == INVALID_FILE_ATTRIBUTES) return required ? ERROR_FILE_NOT_FOUND : ERROR_SUCCESS;
    paths::CreateDirectories(to.substr(0, to.find_last_of(L'\\')));
    return WriteOver(to, [&]() -> DWORD {
        if (carried) return payload::Write(name, arch, to);
        if (!CopyFileW(from.c_str(), to.c_str(), FALSE)) return GetLastError();
        DeleteFileW((to + L":Zone.Identifier").c_str());
        return ERROR_SUCCESS;
    });
}

// Deletes what is in `dir` and below but the files `keep` names (full paths), and with `keep`
// empty `dir` itself: each file now, or at the next restart if it is in use. A link is deleted,
// never followed. For folders in the install directory and in the library's drive's folder, which only
// administrators can change.
// `queued` is set when anything waits for the restart; returns the first failure.
DWORD RemoveInstalled(const std::wstring &dir, const std::vector<std::wstring> &keep, bool *queued) {
    WIN32_FIND_DATAW fd;
    HANDLE f = FindFirstFileW((dir + L"\\*").c_str(), &fd);
    if (f == INVALID_HANDLE_VALUE) {
        const DWORD e = GetLastError();
        return e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND ? ERROR_SUCCESS : e;
    }
    DWORD first = ERROR_SUCCESS;
    do {
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
        const std::wstring path = dir + L"\\" + fd.cFileName;
        DWORD e = ERROR_SUCCESS;
        const bool folder = fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY, link = fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT;
        if (folder && !link) {
            e = RemoveInstalled(path, keep, queued);
            if (e == ERROR_SUCCESS && keep.empty()) continue;
            // Emptied of what is not kept; gone once empty.
            if (e == ERROR_SUCCESS) RemoveDirectoryW(path.c_str());
        } else if (folder) {
            e = RemoveDirectoryW(path.c_str()) ? ERROR_SUCCESS : GetLastError();
        } else if (std::none_of(keep.begin(), keep.end(), [&](const std::wstring &k) { return EqualsNoCase(k, path); })) {
            e = RemoveFileOrQueue(path);
            if (e == ERROR_SUCCESS && GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES) *queued = true;
        }
        if (e != ERROR_SUCCESS && first == ERROR_SUCCESS) first = e;
    } while (FindNextFileW(f, &fd));
    FindClose(f);
    if (!keep.empty()) return first;
    if (!RemoveDirectoryW(dir.c_str())) {
        const DWORD e = GetLastError();
        if (MoveFileExW(dir.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT)) *queued = true;
        else if (first == ERROR_SUCCESS) first = e;
    }
    return first;
}

// Deletes the programs and the documents in `dir`, of this version and of earlier ones, and the folders
// of the licences and of the examples whole; nothing else there. `queued` is set when anything waits for
// the restart; returns the first failure.
DWORD RemovePrograms(const std::wstring &dir, bool *queued) {
    DWORD first = ERROR_SUCCESS;
    std::vector<const wchar_t *> files = payload::Names(payload::Kind::Program);
    files.insert(files.end(), std::begin(kRetired), std::end(kRetired));
    const std::vector<const wchar_t *> documents = payload::Names(payload::Kind::Document);
    files.insert(files.end(), documents.begin(), documents.end());
    for (const wchar_t *file : files) {
        const std::wstring path = dir + L"\\" + file;
        const bool there = GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
        const DWORD e = RemoveFileOrQueue(path);
        if (e != ERROR_SUCCESS && first == ERROR_SUCCESS) first = e;
        // Still there after a successful delete: queued for the next restart.
        if (e == ERROR_SUCCESS && there && GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES) *queued = true;
    }
    // Whatever version put what in it; and video.exe's folder, emptied above.
    for (const wchar_t *folder : {L"\\licenses", L"\\examples", L"\\video"}) {
        const DWORD e = RemoveInstalled(dir + folder, {}, queued);
        if (e != ERROR_SUCCESS && first == ERROR_SUCCESS) first = e;
    }
    return first;
}

// Deletes `dir` if it is empty; otherwise after the restart that removes what is still in use in it,
// which is queued before it, so that it is empty by then.
DWORD RemoveEmptied(const std::wstring &dir, bool *queued) {
    if (RemoveDirectoryW(dir.c_str())) return ERROR_SUCCESS;
    const DWORD e = GetLastError();
    if (e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND) return ERROR_SUCCESS;
    if (!MoveFileExW(dir.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT)) return GetLastError();
    *queued = true;
    return ERROR_SUCCESS;
}

// The web wallpaper runtime for `arch` into `home`\web\ (Target::Runtime), when this setup program carries it:
// web.exe and the CEF files beside it, unpacked, which every AppContainer may read. What an earlier
// version had there and this one does not goes; so does a whole runtime this setup program carries
// none of (a build made without it), so that no web.exe of another version is left to be started.
// `moved` gets the share done. Returns the name of a file that could not be written in `failed`.
DWORD PlaceRuntime(const std::wstring &home, USHORT arch, const std::function<void(double)> &moved, std::wstring *failed) {
    const std::wstring dir = home + L"\\" + payload::kRuntimeDir;
    const std::vector<const payload::File *> files = payload::Runtime(arch);
    bool queued = false;
    if (files.empty()) {
        ALOG(L"install: no web wallpaper runtime for %s in this setup program", payload::MachineName(arch).c_str());
        const DWORD e = RemoveInstalled(dir, {}, &queued);
        if (e != ERROR_SUCCESS) ALOG(L"install: the earlier web wallpaper runtime not removed (%lu)", e);
        return ERROR_SUCCESS;
    }
    std::vector<std::wstring> written;
    for (const payload::File *f : files) {
        const std::wstring to = home + L"\\" + f->name;
        if (!paths::CreateDirectories(to.substr(0, to.find_last_of(L'\\')))) {
            *failed = f->name;
            return GetLastError();
        }
        // Before the first file is written, so that each new one takes the folder's permissions.
        if (written.empty()) {
            const DWORD e = ContainersReadTree(dir);
            if (e != ERROR_SUCCESS) return e;
        }
        const DWORD e = WriteOver(to, [&]() -> DWORD { return payload::Write(f->name, arch, to); });
        if (e != ERROR_SUCCESS) {
            *failed = f->name;
            return e;
        }
        written.push_back(to);
        if (moved) moved((double)written.size() / files.size());
    }
    // Files moved aside because they were in use stay until the restart deletes them.
    std::vector<std::wstring> keep = written;
    WIN32_FIND_DATAW fd;
    for (const std::wstring &d : {dir, dir + L"\\locales"}) {
        HANDLE f = FindFirstFileW((d + L"\\*.old").c_str(), &fd);
        if (f == INVALID_HANDLE_VALUE) continue;
        do keep.push_back(d + L"\\" + fd.cFileName);
        while (FindNextFileW(f, &fd));
        FindClose(f);
    }
    const DWORD e = RemoveInstalled(dir, keep, &queued);
    if (e != ERROR_SUCCESS) ALOG(L"install: files an earlier web wallpaper runtime had not removed (%lu)", e);
    ALOG(L"install: web wallpaper runtime for %s, %zu files", payload::MachineName(arch).c_str(), written.size());
    return ERROR_SUCCESS;
}

// How long the installer and the uninstaller wait for the runtime's processes to end.
constexpr DWORD kRuntimeEndWaitMs = 10000;

// Waits for every process running `home`\web\web.exe to end, up to kRuntimeEndWaitMs. The
// lock screen's web wallpapers end with the service, their sandbox's processes with them; Chromium's
// take a moment longer to go, and until they have, their files can be neither replaced nor deleted.
// A settings app's preview in another account's session goes on, and its files are moved aside.
void WaitForRuntimeToEnd(const std::wstring &home) {
    const std::wstring exe = home + L"\\" + payload::kRuntimeDir + L"\\web.exe";
    std::vector<HANDLE> running;
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return;
    PROCESSENTRY32W entry{sizeof(entry)};
    for (BOOL more = Process32FirstW(snapshot, &entry); more; more = Process32NextW(snapshot, &entry)) {
        if (_wcsicmp(entry.szExeFile, L"web.exe") != 0) continue;
        HANDLE p = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ProcessID);
        if (!p) continue;
        wchar_t path[MAX_PATH];
        DWORD length = MAX_PATH;
        if (QueryFullProcessImageNameW(p, 0, path, &length) && EqualsNoCase(path, exe)) running.push_back(p);
        else CloseHandle(p);
    }
    CloseHandle(snapshot);
    if (running.empty()) return;
    const ULONGLONG start = GetTickCount64();
    size_t ended = 0;
    for (HANDLE p : running) {
        const ULONGLONG spent = GetTickCount64() - start;
        if (WaitForSingleObject(p, spent >= kRuntimeEndWaitMs ? 0 : (DWORD)(kRuntimeEndWaitMs - spent)) == WAIT_OBJECT_0) ++ended;
        CloseHandle(p);
    }
    ALOG(L"%zu of %zu web.exe process(es) of the runtime ended within %llu ms", ended, running.size(), GetTickCount64() - start);
}

// How long the installer waits for web.exe --warm. It ends by itself; one still at it is left to.
constexpr DWORD kWarmWaitMs = 120000;

// Runs web.exe --warm once (web/src/main.cpp): it reads every file of the runtime and maps its
// libraries as Windows does to run them, without running any. The first such mapping of libcef.dll
// takes seconds -- 8-10 s in a virtual machine, where the first web wallpaper after an install
// waited that long and every later one half a second -- and is better spent here than on the logon
// screen.
void WarmRuntime(const std::wstring &home) {
    const std::wstring dir = home + L"\\" + payload::kRuntimeDir, exe = dir + L"\\web.exe";
    if (GetFileAttributesW(exe.c_str()) == INVALID_FILE_ATTRIBUTES) return;
    std::wstring line = L"\"" + exe + L"\" --warm";
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    const ULONGLONG start = GetTickCount64();
    if (!CreateProcessW(exe.c_str(), line.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, dir.c_str(), &si, &pi)) {
        ALOG(L"install: web.exe --warm did not start (%lu)", GetLastError());
        return;
    }
    CloseHandle(pi.hThread);
    const DWORD waited = WaitForSingleObject(pi.hProcess, kWarmWaitMs);
    DWORD code = 0;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    if (waited == WAIT_TIMEOUT) ALOG(L"install: web.exe --warm still running after %lu s; left to finish", kWarmWaitMs / 1000);
    else ALOG(L"install: web.exe --warm took %llu ms (exit %lu)", GetTickCount64() - start, code);
}

}  // namespace

std::wstring ProgramFilesDir() {
    const std::wstring dir = KnownFolder(FOLDERID_ProgramFiles);
    return dir.empty() ? std::wstring(L"C:\\Program Files") : dir;
}

std::wstring RefusalText(library::Refusal why) {
    switch (why) {
    case library::Refusal::None: return L"";
    case library::Refusal::NotLocal: return Tr("drive.refusal.not_local");
    case library::Refusal::Removable: return Tr("drive.refusal.removable");
    case library::Refusal::Locked: return Tr("drive.refusal.locked");
    case library::Refusal::NoPermissions: return Tr("drive.refusal.no_permissions");
    case library::Refusal::LockedAtBoot: return Tr("drive.refusal.locked_at_boot");
    case library::Refusal::OpenRoot: return Tr("drive.refusal.open_root");
    }
    return L"";
}

Target DefaultTarget() { return {ProgramFilesDir() + L"\\AnimeLogon", L""}; }

Target InstalledTarget() {
    Target p = DefaultTarget();
    const std::wstring installed = machine::InstallDir();
    if (installed.empty()) return p;
    p.folder = library::Folder();
    if (!library::IsDriveFolder(installed)) p.programs = installed;
    else if (p.folder.empty()) p.folder = installed;
    return p;
}

// The SYSTEM service runs from the install directory, so every directory on the way must already be
// closed to everyone but administrators, as Program Files is. An arbitrary --dir may not be: a folder
// somebody made can be renamed away and replaced, contents and all. <drive>:\AnimeLogon is as closed
// on a drive whose root nobody else may delete from (library::Judge), the installer making it itself.
std::wstring TargetRefusal(const Target &target) {
    const std::wstring root = ProgramFilesDir();
    if (!paths::IsPlainAbsolute(target.programs) || !paths::IsWithin(target.programs, root) || target.programs.size() <= root.size() ||
        (!target.folder.empty() && (!library::IsDriveFolder(target.folder) || target.folder[0] == drives::SystemLetter())))
        return Tr("check.folder.detail", {{L"root", root}});
    // Being inside Program Files is not enough when a directory between it and the install directory
    // was made by somebody else (--dir names any folder in it): each one already there, the install
    // directory included, must be administrators' alone and not a link, as a fresh AnimeLogon folder
    // in Program Files is. One not there yet is made by the installer inside the last one that is.
    for (std::wstring at = target.programs; at.size() > root.size(); at.erase(at.find_last_of(L'\\'))) {
        const DWORD attributes = GetFileAttributesW(at.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES && (GetLastError() == ERROR_FILE_NOT_FOUND || GetLastError() == ERROR_PATH_NOT_FOUND))
            continue;
        std::wstring why;
        if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
            ALOG(L"install: %s is a link", at.c_str());
            return Tr("check.folder.link", {{L"dir", at}});
        }
        if (!secure::IsTrustedDirectory(at, &why)) {
            ALOG(L"install: %s %s", at.c_str(), why.c_str());
            return Tr("check.folder.open", {{L"dir", at}});
        }
    }
    return target.folder.empty() ? L"" : RefusalText(library::Judge(drives::Probe(target.folder[0])));
}

std::wstring MoveRefusal(const Target &target) {
    // Carrying the library to another drive is not an update's to do.
    if (machine::InstallDir().empty() || EqualsNoCase(InstalledTarget().folder, target.folder)) return L"";
    return Tr("install.error.move", {{L"dir", library::Dir()}});
}

bool WebView2Installed() {
    // Microsoft's documented check: the runtime's EdgeUpdate client key has a version in "pv",
    // per machine (under the 32-bit view) or per user.
    const std::wstring client = L"Microsoft\\EdgeUpdate\\Clients\\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}";
    const std::pair<HKEY, std::wstring> places[] = {{HKEY_LOCAL_MACHINE, L"SOFTWARE\\WOW6432Node\\" + client},
                                                    {HKEY_CURRENT_USER, L"Software\\" + client}};
    for (const auto &[root, key] : places) {
        wchar_t version[64] = {};
        DWORD size = sizeof(version) - sizeof(wchar_t);
        if (RegGetValueW(root, key.c_str(), L"pv", RRF_RT_REG_SZ, nullptr, version, &size) == ERROR_SUCCESS && version[0] &&
            wcscmp(version, L"0.0.0.0") != 0)
            return true;
    }
    return false;
}

std::wstring InstalledVersion() {
    if (machine::InstallDir().empty()) return L"";
    wchar_t version[64] = {};
    DWORD size = sizeof(version) - sizeof(wchar_t);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, kUninstallKey, L"DisplayVersion", RRF_RT_REG_SZ | RRF_SUBKEY_WOW6464KEY, nullptr,
                     version, &size) != ERROR_SUCCESS)
        return L"?";
    return version;
}

std::vector<Short> ShortOfRoom(const Target &target) {
    const USHORT machine = payload::InstallMachine();
    const auto there = [](const std::wstring &file) { return GetFileAttributesW(file.c_str()) != INVALID_FILE_ATTRIBUTES; };
    // What goes on each volume, by its letter.
    std::map<wchar_t, unsigned long long> needs;
    if (!there(AppPath(target.programs))) {
        // The programs and licences, and room for the logs and the sign-in background. A build without
        // a payload counts the files beside it.
        unsigned long long programs = payload::TotalBytes(machine, payload::Kind::Program);
        if (!programs)
            for (const wchar_t *c : payload::Names(payload::Kind::Program)) {
                WIN32_FILE_ATTRIBUTE_DATA a{};
                if (GetFileAttributesExW((SourceDir() + L"\\" + c).c_str(), GetFileExInfoStandard, &a))
                    programs += ((unsigned long long)a.nFileSizeHigh << 32) | a.nFileSizeLow;
            }
        needs[target.programs[0]] += programs + payload::TotalBytes(machine, payload::Kind::Document) + 1024 * 1024;
    }
    if (!there(target.Runtime() + L"\\" + payload::kRuntimeDir + L"\\web.exe"))
        needs[target.Runtime()[0]] +=
            payload::TotalBytes(machine, payload::Kind::Runtime) + payload::TotalBytes(machine, payload::Kind::Wallpaper);
    std::vector<Short> out;
    for (const auto &[letter, need] : needs) {
        const std::wstring drive = std::wstring(1, letter) + L":";
        ULARGE_INTEGER free{};
        if (GetDiskFreeSpaceExW((drive + L"\\").c_str(), &free, nullptr, nullptr) && free.QuadPart < need)
            out.push_back({drive, need, free.QuadPart});
    }
    return out;
}

std::vector<Blocker> CheckBeforeInstall(const Target &target) {
    std::vector<Blocker> found;
    if (!payload::InstallMachine())
        found.push_back({Tr("check.machine.title"),
                         Tr("check.machine.detail", {{L"machine", payload::MachineName(payload::NativeMachine())}})});
    if (!H264Available()) found.push_back({Tr("check.h264.title"), Tr("check.h264.detail")});
    const std::wstring refused = TargetRefusal(target), moved = refused.empty() ? MoveRefusal(target) : L"";
    if (!refused.empty() || !moved.empty()) {
        found.push_back({Tr("check.folder.title"), refused.empty() ? moved : refused});
    } else {
        auto mb = [](unsigned long long bytes) { return std::to_wstring((bytes + 1024 * 1024 - 1) / (1024 * 1024)) + L" MB"; };
        for (const Short &s : ShortOfRoom(target))
            found.push_back({Tr("check.space.title"),
                             Tr("check.space.detail", {{L"drive", s.drive}, {L"need", mb(s.need)}, {L"free", mb(s.free)}})});
    }
    return found;
}

bool H264Available() {
    // Loaded by hand from System32: Windows N without the Media Feature Pack has no
    // mfplat.dll, and a static import would stop install.exe before it could say so.
    HMODULE mf = LoadLibraryExW(L"mfplat.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!mf) return false;
    const auto startup = reinterpret_cast<decltype(&MFStartup)>(GetProcAddress(mf, "MFStartup"));
    const auto shutdown = reinterpret_cast<decltype(&MFShutdown)>(GetProcAddress(mf, "MFShutdown"));
    const auto enumerate = reinterpret_cast<decltype(&MFTEnumEx)>(GetProcAddress(mf, "MFTEnumEx"));
    UINT32 count = 0;
    if (startup && shutdown && enumerate && SUCCEEDED(startup(MF_VERSION, MFSTARTUP_LITE))) {
        MFT_REGISTER_TYPE_INFO input{MFMediaType_Video, MFVideoFormat_H264};
        IMFActivate **activates = nullptr;
        const HRESULT hr = enumerate(MFT_CATEGORY_VIDEO_DECODER,
                                     MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_ASYNCMFT | MFT_ENUM_FLAG_HARDWARE |
                                         MFT_ENUM_FLAG_SORTANDFILTER,
                                     &input, nullptr, &activates, &count);
        if (FAILED(hr)) count = 0;
        if (activates) {
            for (UINT32 i = 0; i < count; ++i)
                if (activates[i]) activates[i]->Release();
            CoTaskMemFree(activates);
        }
        shutdown();
    }
    FreeLibrary(mf);
    return count > 0;
}

Report Install(const Target &target, const InstallOptions &options) {
    const std::wstring &targetDir = target.programs;
    Report r;
    // Each step moves the bar as it starts, so that it moves before the slow ones.
    auto at = [&](double fraction, const char *key) {
        const std::wstring text = Tr(key);
        r.steps.push_back(text);
        ALOG(L"install: %s", text.c_str());
        if (options.progress) options.progress(fraction, text);
    };
    // An update that fails before its own service is installed starts the previous one again, if
    // it was running: until then the previous install is registered as it was, and it is better
    // that its logon screen runs than that Windows' lock screen stays off with nothing drawing it.
    bool restartOnFailure = false;
    // The programs of the version being updated are on the library's drive, and the new ones go into
    // Program Files. Until the new ones are registered the old ones are the install, and what was
    // written of the new ones goes again if that fails.
    bool moving = library::IsDriveFolder(machine::InstallDir());
    auto fail = [&](const std::wstring &message) {
        r.message = message;
        ALOG(L"install: %s", message.c_str());
        if (moving) {
            RemovePrograms(targetDir, &r.restartPending);
            RemoveEmptied(targetDir, &r.restartPending);
        }
        if (restartOnFailure) {
            const DWORD started = machine::StartLauncherService();
            ALOG(L"install: the previous service %s (%lu)", started == ERROR_SUCCESS ? L"started again" : L"did not start again", started);
        }
        return r;
    };

    // The programs for the processor Windows runs on; a setup program without them installs nothing.
    const USHORT arch = payload::InstallMachine();
    if (!arch) {
        r.message = Tr("install.error.machine", {{L"machine", payload::MachineName(payload::NativeMachine())}});
        return r;
    }
    if (!H264Available()) {
        r.message = Tr("install.error.h264");
        return r;
    }
    if (const std::wstring refused = TargetRefusal(target); !refused.empty()) {
        r.message = Tr("install.error.dir", {{L"dir", target.Runtime()}, {L"why", refused}});
        return r;
    }
    if (const std::wstring moved = MoveRefusal(target); !moved.empty()) {
        r.message = moved;
        return r;
    }

    // What there was before, for an install that leaves switching on to the person.
    const bool fresh = machine::InstallDir().empty();
    const bool wasOn = !fresh && machine::IsOn();

    // Stop any previous install before touching its files.
    if (options.progress) options.progress(0.02, Tr("install.step.stop"));
    const DWORD before = machine::ServiceState();
    const DWORD stopped = machine::StopLauncherService();
    restartOnFailure = before == SERVICE_RUNNING || before == SERVICE_START_PENDING;

    // With a drive chosen for the library, <drive>:\AnimeLogon and the library in it first: the
    // stores below are made in the library. Without, the library is ProgramData's.
    std::wstring why;
    DWORD e = target.folder.empty() ? library::Unpin() : PrepareFolder(target.folder, &why);
    if (e != ERROR_SUCCESS) return fail(why.empty() ? WithError(Tr("install.error.library"), e) : why);

    // The data directory before anything is written into it, the log included.
    e = PrepareDataDir();
    if (e != ERROR_SUCCESS) return fail(WithError(Tr("install.error.data"), e));
    log::Open(paths::LogPath(L"install.log"));
    ALOG(L"install: version %S for %s into %s, the library in %s (Windows runs on %s; this setup program is %s and carries %s)", ANIMELOGON_VERSION,
         payload::MachineName(arch).c_str(), targetDir.c_str(), library::Dir().c_str(),
         payload::MachineName(payload::NativeMachine()).c_str(),
         payload::MachineName(payload::OwnMachine()).c_str(), [] {
             std::wstring list;
             for (USHORT m : payload::Carried()) list += (list.empty() ? L"" : L", ") + payload::MachineName(m);
             return list.empty() ? std::wstring(L"nothing, installing the files beside it") : list;
         }().c_str());
    if (stopped != ERROR_SUCCESS) ALOG(L"install: stopping the service failed (%lu)", stopped);
    if (restartOnFailure) ALOG(L"install: the previous service was running");
    if (moving) ALOG(L"install: the programs move here from %s", machine::InstallDir().c_str());
    at(0.10, "install.step.data");
    RemoveOldStores();

    at(0.15, "install.step.close_app");
    CloseRunningApp();

    at(0.20, "install.step.copy");
    if (!paths::CreateDirectories(targetDir)) return fail(Tr("install.error.mkdir", {{L"dir", targetDir}}));
    // An uninstall with no restart since left what it could not delete, uninstall.exe and the
    // directory at least, to be deleted at the next restart: that would now take the new copy.
    restart::KeepInstalled(targetDir);
    if (!target.folder.empty()) restart::KeepInstalled(target.folder);
    const std::vector<const wchar_t *> programs = payload::Names(payload::Kind::Program);
    size_t placed = 0;
    for (const wchar_t *program : programs) {
        e = Place(program, arch, targetDir + L"\\" + program, true);
        if (e == ERROR_FILE_NOT_FOUND) return fail(Tr("install.error.missing", {{L"name", program}}));
        if (e != ERROR_SUCCESS) return fail(WithError(Tr("install.error.copy", {{L"name", program}}), e));
        if (options.progress) options.progress(0.20 + 0.20 * ++placed / programs.size(), r.steps.back());
    }
    // The web wallpaper runtime, some 355 MB unpacked: most of the time this step takes.
    at(0.40, "install.step.web");
    WaitForRuntimeToEnd(target.Runtime());
    std::wstring failed;
    e = PlaceRuntime(target.Runtime(), arch, [&](double done) { if (options.progress) options.progress(0.40 + 0.16 * done, r.steps.back()); }, &failed);
    if (e != ERROR_SUCCESS) return fail(WithError(Tr("install.error.copy", {{L"name", failed.empty() ? std::wstring(payload::kRuntimeDir) : failed}}), e));
    for (const wchar_t *document : payload::Names(payload::Kind::Document)) {
        e = Place(document, arch, targetDir + L"\\" + document, false);
        if (e != ERROR_SUCCESS) ALOG(L"install: %s not written (%lu)", document, e);
    }
    for (const wchar_t *retired : kRetired) RemoveFileOrQueue(targetDir + L"\\" + retired);
    e = SceneReadAccess(targetDir,true);
    if (e == ERROR_SUCCESS) e = SceneReadAccess(targetDir+L"\\scene.exe",false);
    // Components' backends run from it in the same zero-capability sandbox.
    if (e == ERROR_SUCCESS) e = SceneReadAccess(targetDir+L"\\backend.exe",false);
    // So does the network process that sends their requests, in a sandbox of its own.
    if (e == ERROR_SUCCESS) e = SceneReadAccess(targetDir+L"\\fetcher.exe",false);
    // So do their frontend scripts, beside the lock screen.
    if (e == ERROR_SUCCESS) e = SceneReadAccess(targetDir+L"\\frontend.exe",false);
    // And web.exe, from the library's drive's folder when there is one.
    if (e == ERROR_SUCCESS && !target.folder.empty()) e = SceneReadAccess(target.folder,true);
    // video.exe, which decodes HDR video wallpapers in a zero-capability sandbox and loads FFmpeg's
    // libraries from beside itself.
    if (e == ERROR_SUCCESS) e = ContainersReadTree(targetDir + L"\\video");
    if (e != ERROR_SUCCESS) return fail(WithError(Tr("install.error.scene_acl"),e));

    // The runtime's libraries mapped once now, the slow first time, rather than on the logon screen.
    at(0.57, "install.step.warm");
    WarmRuntime(target.Runtime());
    // With the library on another drive, where each account prepares a web wallpaper's import there
    // (staging.h, NewImportDir). Without it they do so in their profiles, so a failure is logged.
    // Each install empties it: what is left there is only imports that never finished.
    if (!target.folder.empty()) {
        const std::wstring imports = library::ImportIn(target.folder);
        e = secure::SecureDirectory(imports, secure::kImportDirSddl);
        if (e != ERROR_SUCCESS) ALOG(L"install: no %s; web wallpapers are imported in the profile (%lu)", imports.c_str(), e);
    }

    // The still the logon screen covers itself with until the overlay has baked the theme's. One
    // already in place is kept: the overlay may have baked it from the wallpaper.
    at(0.62, "install.step.background");
    const std::vector<uint8_t> png = background::Render();
    if (!secure::IsTrusted(paths::BackgroundPath(), &why)) {
        e = secure::WriteBytes(paths::BackgroundPath(), png.data(), png.size());
        if (e != ERROR_SUCCESS) return fail(WithError(Tr("install.error.background"), e));
    }

    // The default theme's wallpaper. Without it the default theme shows the built-in gradient,
    // so a failure is logged and the install goes on.
    at(0.66, "install.step.wallpaper");
    e = PlaceBundledWallpaper();
    if (e != ERROR_SUCCESS) ALOG(L"install: the bundled wallpaper not written (%lu)", e);

    // settings.ini holds only ids and enums, so Users may rewrite it. One an administrator did
    // not create is replaced with the defaults, and so is one from before themes: the default
    // theme, with nothing changed about it. One that cannot be read is left as it is: the person's
    // themes and choices may be in it, and the logon screen shows the default theme until it is
    // readable again.
    at(0.70, "install.step.settings");
    bool defaults = !secure::IsAdminOwnedFile(paths::SettingsPath(), &why);
    if (defaults) {
        ALOG(L"install: settings.ini %s -- writing defaults", why.c_str());
    } else {
        switch (ReadSettingsText(&why)) {
        case SettingsText::Themes: break;
        case SettingsText::BeforeThem:
            ALOG(L"install: settings.ini names no theme -- writing defaults");
            defaults = true;
            break;
        case SettingsText::Unreadable: ALOG(L"install: settings.ini %s -- kept as it is", why.c_str()); break;
        }
    }
    if (defaults) {
        const std::string text = ToUtf8(SerializeSettings(Settings{}));
        // Put in place by renaming over the file, which fails while another program has it open.
        for (int attempt = 0; attempt < kSettingsReadAttempts; ++attempt) {
            e = secure::WriteBytes(paths::SettingsPath(), text.data(), text.size());
            if (e != ERROR_SHARING_VIOLATION && e != ERROR_ACCESS_DENIED) break;
            Sleep(kSettingsRetryMs);
        }
        if (e != ERROR_SUCCESS) return fail(WithError(Tr("install.error.settings"), e));
    }
    e = secure::GrantUsersWrite(paths::SettingsPath());
    if (e != ERROR_SUCCESS) ALOG(L"install: settings.ini stays administrators-only (%lu)", e);

    // Recorded before Windows is touched, so that from here on a failure can be uninstalled.
    at(0.75, "install.step.register");
    e = machine::WriteInstallRecord(targetDir);
    if (e == ERROR_SUCCESS) {
        moving = false;
        e = WriteUninstallEntry(target);
    }
    if (e != ERROR_SUCCESS) return fail(WithError(Tr("install.error.register"), e));
    // The language the installer was shown in becomes the machine's: the settings app starts in it
    // until someone picks another, and uninstall.exe speaks it. A quiet install shows no wizard: it
    // takes back the one an uninstall that kept the data kept, if there is one.
    const std::wstring language = !options.language.empty() ? options.language : i18n::KeptMachineChoice();
    if (!language.empty()) {
        e = i18n::SetMachineChoice(language);
        if (e != ERROR_SUCCESS) ALOG(L"install: language not recorded (%lu)", e);
        else if (options.language.empty()) ALOG(L"install: the language kept by the last uninstall, %s, is the machine's again", language.c_str());
    }
    DeleteFileW(i18n::KeptMachineChoicePath().c_str());
    // Theme packages, component packages and plugins open in the settings app, which imports or
    // installs them (assoc.h). Without it they are still imported from the library and the component
    // library and installed from the settings page, so a failure is logged and the install goes on.
    {
        const std::unique_ptr<assoc::Classes> classes = assoc::MachineClasses();
        const std::pair<assoc::Type, const char *> types[] = {{assoc::kTheme, "install.file_type"},
                                                              {assoc::kPlugin, "install.file_type.plugin"},
                                                              {assoc::kComponent, "install.file_type.component"}};
        for (const auto &[type, name] : types) {
            e = assoc::Register(*classes, targetDir, Tr(name), type);
            if (e != ERROR_SUCCESS) ALOG(L"install: %s files not registered (%lu)", type.extension, e);
            else if (!assoc::IsDefault(*classes, type))
                ALOG(L"install: another program opens %s files; AnimeLogon is offered under Open with", type.extension);
        }
        assoc::Notify();
    }

    // From here on the service is this install's: each failure below removes it and undoes what
    // was done to Windows, rather than starting it again.
    restartOnFailure = false;
    at(0.80, "install.step.service");
    e = machine::InstallService(LauncherPath(targetDir));
    if (e != ERROR_SUCCESS) {
        machine::RemoveService();
        return fail(WithError(Tr("install.error.service"), e));
    }

    std::wstring switchedOff;
    if (options.setupInApp) {
        // Windows and other programs stay as they are: the settings app switches AnimeLogon on
        // with the person, saying first what that changes. InstallService made the service start
        // with Windows, which only an AnimeLogon that is on does.
        if (wasOn) {
            e = machine::StartLauncherService();
            if (e != ERROR_SUCCESS) ALOG(L"install: the service did not start again (%lu)", e);
        } else {
            e = machine::SetServiceAutoStart(false);
            if (e != ERROR_SUCCESS) {
                machine::RemoveService();
                return fail(WithError(Tr("install.error.service"), e));
            }
            if (fresh) {
                e = machine::MarkSetupPending();
                if (e != ERROR_SUCCESS) ALOG(L"install: setup not marked pending (%lu)", e);
            }
        }
    } else {
        // Another program drawing the logon screen goes off before TurnOn records what Windows had.
        // One already off can still fail here, putting back Windows values it left (others.h).
        std::wstring failing;
        for (const others::Program &p : others::Installed()) {
            if (p.on) switchedOff = p.name;
            if (failing.empty() || p.on) failing = p.name;
        }
        if (!switchedOff.empty()) at(0.85, "install.step.others");
        e = others::TurnOff(paths::BackgroundPath());
        if (e != ERROR_SUCCESS) {
            machine::TurnOff();
            machine::RemoveService();
            return fail(WithError(Tr("install.error.others", {{L"name", failing}}), e));
        }
        r.switchedOff = switchedOff;

        at(0.88, "install.step.turn_on");
        e = machine::TurnOn(LauncherPath(targetDir));
        if (e != ERROR_SUCCESS) {
            // TurnOn has already put Windows' lock screen back; the service goes with it.
            machine::RemoveService();
            return fail(WithError(Tr("install.error.turn_on"), e));
        }
    }

    at(0.95, "install.step.shortcuts");
    const std::wstring old = Shortcut(FOLDERID_CommonPrograms, kOldShortcut);
    if (!old.empty()) DeleteFileW(old.c_str());
    const std::wstring link = Shortcut(FOLDERID_CommonPrograms, kShortcut);
    HRESULT hr = link.empty() ? E_FAIL : CreateShortcut(link, AppPath(targetDir), AppPath(targetDir));
    if (FAILED(hr)) ALOG(L"install: no Start menu shortcut (0x%08lx)", (unsigned long)hr);
    const std::wstring desktop = Shortcut(FOLDERID_PublicDesktop, kShortcut);
    // One an earlier install made is written again: the programs may have moved.
    const bool hasDesktop = !desktop.empty() && GetFileAttributesW(desktop.c_str()) != INVALID_FILE_ATTRIBUTES;
    if ((options.desktopShortcut && !desktop.empty()) || hasDesktop) {
        hr = CreateShortcut(desktop, AppPath(targetDir), AppPath(targetDir));
        if (FAILED(hr)) ALOG(L"install: no desktop shortcut (0x%08lx)", (unsigned long)hr);
    }

    e = WriteRunEntry(targetDir);
    if (e != ERROR_SUCCESS) ALOG(L"install: no Run entry for the icon (%lu)", e);
    // Now too, for whoever is signed in here.
    const HRESULT tray = StartTrayOnDesktop(targetDir);
    if (tray == S_FALSE) ALOG(L"install: no shell on this desktop to start the icon in");
    else if (FAILED(tray)) ALOG(L"install: the icon was not started (0x%08lx)", (unsigned long)tray);

    // The programs an earlier version had on the library's drive: nothing names them any more. Those
    // another account's session still runs go at the next restart.
    if (!target.folder.empty()) {
        bool queued = false;
        e = RemovePrograms(target.folder, &queued);
        if (e != ERROR_SUCCESS) ALOG(L"install: programs of an earlier version left in %s (%lu)", target.folder.c_str(), e);
    }

    // The logon screen works without it; only the settings app needs it. Where Windows has none,
    // Microsoft's bootstrapper installs it for the machine (webview2.h), which takes the network.
    bool webView2 = WebView2RuntimePresent(targetDir, arch);
    if (!webView2) {
        at(0.97, "install.step.webview2");
        std::wstring notInstalled;
        e = webview2::Install(paths::DataDir() + L"\\webview2-setup", 10 * 60 * 1000, &notInstalled);
        if (e == ERROR_SUCCESS) ALOG(L"install: Microsoft's bootstrapper installed the WebView2 runtime");
        else ALOG(L"install: the WebView2 runtime was not installed: %s", notInstalled.c_str());
        webView2 = WebView2RuntimePresent(targetDir, arch);
    }

    r.ok = true;
    r.message = Tr(options.setupInApp && machine::SetupPending() ? "install.done_setup_in_app" : "install.done");
    if (!switchedOff.empty()) r.message += L"\n\n" + Tr("install.others_off", {{L"name", switchedOff}});
    if (options.progress) options.progress(1.0, Tr("install.step.done"));
    if (!webView2) {
        ALOG(L"install: no WebView2 runtime");
        r.webView2Missing = true;
        r.message += L"\n\n" + Tr("install.no_webview2");
    }
    return r;
}

Report Uninstall(bool keepData, const Progress &progress) {
    Report r;
    auto at = [&](double fraction, const char *key) {
        const std::wstring text = Tr(key);
        r.steps.push_back(text);
        ALOG(L"uninstall: %s", text.c_str());
        if (progress) progress(fraction, text);
    };
    std::vector<std::wstring> &problems = r.problems;
    auto problem = [&](const char *what, DWORD e) {
        problems.push_back(WithError(Tr(what), e));
        ALOG(L"uninstall: %S failed (%lu)", what, e);
    };

    const std::wstring dir = machine::InstallDir();
    // Read before the install record, which pins the library, goes. On a drive that is not the one
    // installed on, or is not there, nothing is AnimeLogon's to delete.
    const std::wstring folder = library::Folder(), libraryDir = library::Dir();
    std::wstring away;
    const bool folderHeld = !folder.empty() && library::VerifyFolder(&away);
    if (!folder.empty() && !folderHeld) ALOG(L"uninstall: what is in %s is left: %s", folder.c_str(), away.c_str());

    at(0.05, "uninstall.step.close_app");
    CloseRunningApp();

    at(0.15, "uninstall.step.entry");
    const std::pair<REFKNOWNFOLDERID, const wchar_t *> links[] = {
        {FOLDERID_CommonPrograms, kShortcut}, {FOLDERID_CommonPrograms, kOldShortcut}, {FOLDERID_PublicDesktop, kShortcut}};
    for (const auto &[parent, name] : links) {
        const std::wstring link = Shortcut(parent, name);
        if (!link.empty() && !DeleteFileW(link.c_str())) {
            const DWORD e = GetLastError();
            if (e != ERROR_FILE_NOT_FOUND && e != ERROR_PATH_NOT_FOUND) problem("uninstall.problem.shortcut", e);
        }
    }
    DWORD e = RegDeleteKeyExW(HKEY_LOCAL_MACHINE, kUninstallKey, KEY_WOW64_64KEY, 0);
    if (e != ERROR_SUCCESS && e != ERROR_FILE_NOT_FOUND) problem("uninstall.problem.entry", e);
    e = RemoveRunEntry();
    if (e != ERROR_SUCCESS) problem("uninstall.problem.run", e);
    e = assoc::Unregister(*assoc::MachineClasses());
    if (e != ERROR_SUCCESS) problem("uninstall.problem.file_type", e);
    e = assoc::Unregister(*assoc::MachineClasses(), assoc::kPlugin);
    if (e != ERROR_SUCCESS) problem("uninstall.problem.file_type.plugin", e);
    e = assoc::Unregister(*assoc::MachineClasses(), assoc::kComponent);
    if (e != ERROR_SUCCESS) problem("uninstall.problem.file_type.component", e);
    assoc::Notify();

    // Only the service can write these back, so before it goes.
    at(0.30, "uninstall.step.service");
    const DWORD signIn = machine::AskServiceToRestore();
    if (signIn != ERROR_SUCCESS) problem("uninstall.problem.sign_in", signIn);
    // The service put back the lock screen picture of everyone signed in; every other account that
    // still has one of AnimeLogon's gets its own back at its next sign-in (lockrestore.h). With the
    // data going too, so does what AnimeLogon left in each account: its settings at once, its folder
    // at that account's next sign-in, deleted by the account itself.
    int unreachable = 0;
    const int scheduled = lockrestore::ScheduleForAccounts(&unreachable, !keepData);
    if (scheduled || unreachable)
        ALOG(L"uninstall: %d account(s) get a one-time step at their next sign-in, %d could not be reached", scheduled, unreachable);

    e = machine::RemoveService();
    if (e != ERROR_SUCCESS) problem("uninstall.problem.service", e);
    // The web wallpapers the lock screen ran end with it, a moment later: before what they hold goes.
    const std::wstring runtimeHome = folder.empty() ? dir : folder;
    if (!runtimeHome.empty()) WaitForRuntimeToEnd(runtimeHome);
    // A plugin may run a program outside the lock screen's job, which ended with the service: a
    // desktop cover waiting on a session's desktop for its next sign-in or unlock, started through
    // Task Scheduler. Nothing of AnimeLogon goes on running once it is uninstalled, and such a
    // program would hold its plugin's files open, so that the library could not be removed.
    if (!libraryDir.empty()) {
        int ended = 0;
        const bool all = plugin::EndProcessesIn(libraryDir + L"\\wallpapers", 5000, &ended);
        if (ended || !all)
            ALOG(L"uninstall: %d program(s) running from plugins ended%s", ended, all ? L"" : L"; one or more would not end");
    }

    // Restore what Windows draws before removing files, so nothing points at a deleted file.
    at(0.55, "uninstall.step.lock_screen");
    const DWORD restored = machine::RestoreWindowsLockScreen();
    if (restored != ERROR_SUCCESS) problem("uninstall.problem.lock_screen", restored);
    const DWORD restart = machine::ApplyRestartSignIn(false);
    if (restart != ERROR_SUCCESS) problem("uninstall.problem.lock_screen", restart);

    // A data folder set aside in place of this one and not deleted then (secure::SecureDirectory).
    secure::RemoveSetAside(paths::DataDir());
    if (!keepData) {
        at(0.70, "uninstall.step.data");
        e = secure::RemoveTree(paths::DataDir());
        if (e == ERROR_SUCCESS && folderHeld) e = secure::RemoveTree(libraryDir);
        if (e != ERROR_SUCCESS) problem("uninstall.problem.data", e);
    } else {
        r.keptAt = libraryDir;
        // The themes, their wallpapers and components, and settings.ini stay for a later install.
        // What somebody's session last reported is not kept -- what plays, its cover and the
        // person's picture, their notifications, calendar and focus, their default output; the
        // service deletes it when it stops, and this covers a service that could not.
        secure::RemoveTree(paths::LogDir());
        RemoveOldStores();
        machine::ClearPausedMarker();
        DeleteFileW(live::Path().c_str());
        for (const std::wstring &file : live::PictureFiles()) DeleteFileW(file.c_str());
        for (const std::wstring &file : sessiondata::Files()) DeleteFileW(file.c_str());
        for (const std::wstring &file : live::OutputFiles()) DeleteFileW(file.c_str());
        // What web wallpapers wrote while they ran, which their runs remove themselves; this
        // covers a lock screen that ended without.
        e = folder.empty() || folderHeld ? secure::RemoveTree(libraryDir + L"\\web-runs") : ERROR_SUCCESS;
        if (e != ERROR_SUCCESS) ALOG(L"uninstall: web-runs not removed (%lu)", e);
    }
    // Keeping the data keeps the language the installer was shown in with it, which goes from the
    // registry with the install record: a quiet install later, which shows no wizard to pick it
    // again, takes it back (i18n.h KeptMachineChoice).
    if (keepData) {
        const std::string tag = ToUtf8(i18n::MachineChoice());
        if (!tag.empty()) {
            e = secure::WriteBytes(i18n::KeptMachineChoicePath(), tag.data(), tag.size());
            if (e != ERROR_SUCCESS) ALOG(L"uninstall: the installer's language not kept (%lu)", e);
        }
    }
    // A failed restore keeps its recorded originals for the next uninstall.
    e = machine::RemoveInstallRecord(restored != ERROR_SUCCESS || restart != ERROR_SUCCESS || signIn != ERROR_SUCCESS);
    if (e != ERROR_SUCCESS) problem("uninstall.problem.record", e);

    if (!dir.empty()) {
        at(0.85, "uninstall.step.files");
        CloseRunningApp();
        DWORD first = ERROR_SUCCESS;
        auto removed = [&](DWORD result) {
            if (result != ERROR_SUCCESS && first == ERROR_SUCCESS) first = result;
        };
        // The programs, and the web wallpaper runtime's folder whole, whatever version put what in it
        // (this uninstall.exe may come from a build without the runtime). On the library's drive, also
        // the programs an update that moved them could not delete.
        removed(RemovePrograms(dir, &r.restartPending));
        removed(RemoveInstalled(dir + L"\\" + payload::kRuntimeDir, {}, &r.restartPending));
        if (folderHeld) {
            removed(RemovePrograms(folder, &r.restartPending));
            removed(RemoveInstalled(folder + L"\\" + payload::kRuntimeDir, {}, &r.restartPending));
            // Where each account prepared a web wallpaper's import: nothing in it outlives an import.
            removed(secure::RemoveTree(library::ImportIn(folder)));
            // What was set aside in place of the folders made in it, and of the folder itself, and could
            // not be deleted then (secure::SecureDirectory): it would keep the folder from going.
            for (const std::wstring &made : {library::ImportIn(folder), libraryDir, folder}) secure::RemoveSetAside(made);
            // A library that is kept keeps its folder.
            if (!keepData) removed(RemoveEmptied(folder, &r.restartPending));
        }
        // uninstall.exe itself is usually still in use in it.
        removed(RemoveEmptied(dir, &r.restartPending));
        if (first != ERROR_SUCCESS) problem("uninstall.problem.files", first);
    }
    if (progress) progress(1.0, Tr("uninstall.step.done"));

    // Another program drawing the logon screen stays off: say where it comes back on.
    std::wstring stillOff;
    for (const others::Program &p : others::Installed())
        if (!p.on) {
            r.othersOff.push_back(p.name);
            stillOff += L"\n\n" + Tr("uninstall.others_off", {{L"name", p.name}});
        }

    if (problems.empty()) {
        r.ok = true;
        r.message = Tr("uninstall.done") + stillOff;
        return r;
    }
    std::wstring list;
    for (size_t i = 0; i < problems.size(); ++i) list += (i ? Tr("list.separator") : L"") + problems[i];
    r.message = Tr("uninstall.partial", {{L"list", list}});
    if (restored != ERROR_SUCCESS) r.message += Tr("sentence.separator") + Tr("uninstall.partial.restore");
    r.message += stillOff;
    return r;
}

}  // namespace engine
