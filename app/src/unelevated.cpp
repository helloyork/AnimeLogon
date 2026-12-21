#include "unelevated.h"

#include <windows.h>
#include <ole2.h>
#include <shlobj.h>
#include <exdisp.h>
#include <shldisp.h>
#include <wrl/client.h>

#include <cwchar>

#pragma comment(lib, "oleaut32.lib")

using Microsoft::WRL::ComPtr;

namespace app::unelevated {

bool ShellIsElevated() {
    const HWND shell = GetShellWindow();
    DWORD id = 0;
    if (!shell || !GetWindowThreadProcessId(shell, &id) || !id) return false;
    const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, id);
    if (!process) return false;
    HANDLE token = nullptr;
    TOKEN_ELEVATION elevation{};
    DWORD size = 0;
    const bool elevated = OpenProcessToken(process, TOKEN_QUERY, &token) &&
                          GetTokenInformation(token, TokenElevation, &elevation, sizeof(elevation), &size) && elevation.TokenIsElevated;
    if (token) CloseHandle(token);
    CloseHandle(process);
    return elevated;
}

namespace {

// The desktop's folder view belongs to Explorer, which runs as the signed-in person; its Application
// object starts programs as Explorer itself would (as the installer starts the app when it finishes).
bool StartThroughExplorer(const std::wstring &program, const std::wstring &args, const std::wstring &dir) {
    ComPtr<IShellWindows> windows;
    if (FAILED(CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_LOCAL_SERVER, IID_PPV_ARGS(&windows)))) return false;
    VARIANT empty{};
    long hwnd = 0;
    ComPtr<IDispatch> dispatch;
    if (windows->FindWindowSW(&empty, &empty, SWC_DESKTOP, &hwnd, SWFO_NEEDDISPATCH, &dispatch) != S_OK || !dispatch) return false;
    ComPtr<IServiceProvider> services;
    ComPtr<IShellBrowser> browser;
    ComPtr<IShellView> view;
    ComPtr<IDispatch> background;
    ComPtr<IShellFolderViewDual> folderView;
    ComPtr<IDispatch> application;
    ComPtr<IShellDispatch2> shell;
    if (FAILED(dispatch.As(&services)) || FAILED(services->QueryService(SID_STopLevelBrowser, IID_PPV_ARGS(&browser))) ||
        FAILED(browser->QueryActiveShellView(&view)) || FAILED(view->GetItemObject(SVGIO_BACKGROUND, IID_PPV_ARGS(&background))) ||
        FAILED(background.As(&folderView)) || FAILED(folderView->get_Application(&application)) || FAILED(application.As(&shell)))
        return false;
    BSTR file = SysAllocString(program.c_str());
    VARIANT vArgs{}, vDir{}, vOp{}, vShow{};
    vArgs.vt = VT_BSTR;
    vArgs.bstrVal = SysAllocString(args.c_str());
    if (!dir.empty()) {
        vDir.vt = VT_BSTR;
        vDir.bstrVal = SysAllocString(dir.c_str());
    }
    vShow.vt = VT_I4;
    vShow.lVal = SW_SHOWNORMAL;
    const bool made = file && vArgs.bstrVal && (dir.empty() || vDir.bstrVal);
    const HRESULT hr = made ? shell->ShellExecute(file, vArgs, vDir, vOp, vShow) : E_OUTOFMEMORY;
    SysFreeString(file);
    VariantClear(&vArgs);
    VariantClear(&vDir);
    return SUCCEEDED(hr);
}

}  // namespace

bool StartAsDesktopUser(const std::wstring &program, const std::wstring &args) {
    // A desktop without a shell (a service's session, a scheduled task's) has nobody to start it for.
    if (!GetShellWindow()) return false;
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    // The window that comes up is the one the person asked for: it may take the foreground this
    // process was given.
    AllowSetForegroundWindow(ASFW_ANY);
    // In this process's current folder, so that a file or a sandbox named relative to it is the same.
    wchar_t here[MAX_PATH * 2];
    const DWORD n = GetCurrentDirectoryW(ARRAYSIZE(here), here);
    const bool started = StartThroughExplorer(program, args, n && n < ARRAYSIZE(here) ? std::wstring(here, n) : std::wstring());
    if (SUCCEEDED(com)) CoUninitialize();
    return started;
}

std::vector<std::wstring> ForgetBrowserVariables() {
    constexpr wchar_t kPrefix[] = L"WEBVIEW2_";
    constexpr size_t kPrefixLength = ARRAYSIZE(kPrefix) - 1;
    std::vector<std::wstring> names;
    if (wchar_t *block = GetEnvironmentStringsW()) {
        for (const wchar_t *at = block; *at; at += wcslen(at) + 1) {
            // A name may not be empty; entries such as "=C:=C:\..." keep each drive's current
            // directory, and are never one of these.
            const wchar_t *equals = wcschr(at + 1, L'=');
            if (!equals) continue;
            const std::wstring name(at, equals);
            if (name.size() >= kPrefixLength && _wcsnicmp(name.c_str(), kPrefix, kPrefixLength) == 0) names.push_back(name);
        }
        FreeEnvironmentStringsW(block);
    }
    for (const std::wstring &name : names) SetEnvironmentVariableW(name.c_str(), nullptr);
    return names;
}

}  // namespace app::unelevated
