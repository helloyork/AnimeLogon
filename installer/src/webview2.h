// The Edge WebView2 runtime, which the settings app's page runs in, installed where Windows has none.
//
// Windows 11 carries the runtime. Windows 10 gets it from Edge's updater, usually but not always: a
// machine kept offline, or an image that left Edge out, has none, and the settings app then cannot
// open (the lock screen does not need it). The installer then fetches Microsoft's Evergreen
// bootstrapper -- the small program Microsoft offers installers for this, which downloads the runtime
// for the whole machine and keeps it updated -- from Microsoft's fixed link, checks that Microsoft
// signed it, and runs it quietly. The runtime is Windows' shared one: uninstalling AnimeLogon leaves
// it, as it leaves Edge.
#pragma once

#include <windows.h>

#include <string>

namespace webview2 {

// Microsoft's link to the bootstrapper, as its WebView2 distribution guide gives it.
constexpr const wchar_t *kBootstrapperHost = L"go.microsoft.com";
constexpr const wchar_t *kBootstrapperPath = L"/fwlink/p/?LinkId=2124703";

// Whether `file` carries an Authenticode signature Windows trusts, made with a certificate issued to
// Microsoft Corporation under one of Microsoft's own roots: what tells Microsoft's bootstrapper from
// anything else served at its link. `why` says what failed. `file` may be an open handle's path; the
// handle, when given, is what is checked.
bool SignedByMicrosoft(const std::wstring &file, HANDLE handle, std::wstring *why);

// Downloads the bootstrapper into `dir`, made administrators-only first, checks it, runs it with
// /silent /install and waits up to `timeoutMs` for it to end. ERROR_SUCCESS when it ended with 0;
// otherwise `why` says what went wrong. Removes what it downloaded unless the bootstrapper is still
// running. Elevated callers only.
DWORD Install(const std::wstring &dir, DWORD timeoutMs, std::wstring *why);

}  // namespace webview2
