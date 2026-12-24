// animelogon.exe: the settings app. Runs as the user; whatever needs administrator rights runs in
// an elevated child of itself, with the command line commit.h describes, which the window starts on
// the first prompt and keeps until it closes. With --editor it is the app's second window, where themes
// are made and managed: a process of its own over the same settings.ini and stores. With --agent it is
// instead the service's agent in the signed-in person's session (agent.h); with --tray, the icon
// in the notification area (tray.h); with call or listen, a namespace's command line
// (callcli.h). The settings app's own arguments are in arguments.h.

#include <windows.h>
#include <shellapi.h>

#include <atomic>
#include <string>
#include <thread>
#include <vector>

#include "animelogon/i18n.h"
#include "animelogon/instance.h"
#include "animelogon/log.h"
#include "animelogon/machine.h"
#include "animelogon/paths.h"
#include "animelogon/settings.h"
#include "animelogon/text.h"

#include "agent.h"
#include "arguments.h"
#include "commit.h"
#include "host.h"
#include "leftimports.h"
#include "lockscreen.h"
#include "callcli.h"
#include "staging.h"
#include "themepreview.h"
#include "tray.h"
#include "transcode.h"
#include "unelevated.h"
#include "webpreview.h"

using namespace animelogon;

namespace {

// A file given on the command line, by its full path: the window that imports it may have been
// started from another folder.
std::wstring FullPath(const std::wstring &path) {
    const DWORD n = GetFullPathNameW(path.c_str(), 0, nullptr, nullptr);
    if (!n) return path;
    std::wstring full(n, L'\0');
    const DWORD wrote = GetFullPathNameW(path.c_str(), n, full.data(), nullptr);
    if (!wrote || wrote >= n) return path;
    full.resize(wrote);
    return full;
}

// An empty sandbox starts as a fresh installation would: its stores and default settings.
bool PrepareSandbox(const std::wstring &dir) {
    if (!paths::IsPlainAbsolute(dir) || !paths::CreateDirectories(dir)) {
        i18n::Use(i18n::Preferred());
        MessageBoxW(nullptr, i18n::Tr("app.error.sandbox_arg").c_str(), L"AnimeLogon", MB_OK | MB_ICONWARNING);
        return false;
    }
    paths::UseSandbox(dir);
    for (const wchar_t *store : {L"\\themes", L"\\wallpapers", L"\\components"}) paths::CreateDirectories(paths::DataDir() + store);
    if (GetFileAttributesW(paths::SettingsPath().c_str()) == INVALID_FILE_ATTRIBUTES) {
        const std::string text = ToUtf8(SerializeSettings(Settings{}));
        const HANDLE h = CreateFileW(paths::SettingsPath().c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        DWORD wrote = 0;
        if (h != INVALID_HANDLE_VALUE) {
            WriteFile(h, text.data(), (DWORD)text.size(), &wrote, nullptr);
            CloseHandle(h);
        }
    }
    return true;
}

}  // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, wchar_t *, int show) {
    // Every role, the elevated helper's among them, loads what it loads later by name from System32
    // only, never from the folder it runs from or the current one. The DLLs it imports already come
    // from there (/DEPENDENTLOADFLAG, cmake/AnimeLogon.cmake); the one it loads from its own folder,
    // WebView2Loader.dll, is loaded by its full path (beside.h).
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);
    int argc = 0;
    wchar_t **argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    const std::vector<std::wstring> args = argv ? std::vector<std::wstring>(argv + 1, argv + argc) : std::vector<std::wstring>();
    if (argv) LocalFree(argv);

    // A video being converted for the window, in a process of its own (transcode.h).
    if (!args.empty() && args[0] == transcode::kChildSwitch)
        return transcode::RunChild(std::vector<std::wstring>(args.begin() + 1, args.end()));
    // A theme's preview being made for the window, in a process of its own (themepreview.h).
    if (!args.empty() && args[0] == app::themepreview::kChildSwitch)
        return app::themepreview::RunChild(std::vector<std::wstring>(args.begin() + 1, args.end()));

    app::Arguments a;
    switch (app::ReadArguments(args, &a)) {
    case app::Role::Agent:
        return app::RunAgent();
    case app::Role::RestoreLockScreen:
        // Started by the service in the person's own session, as AnimeLogon is switched off or removed.
        if (paths::CreateDirectories(paths::UserDataDir())) log::Open(paths::UserDataDir() + L"\\agent.log");
        return app::lockscreen::Restore() ? 0 : 1;
    case app::Role::Helper:
        return commit::Run(args);
    case app::Role::Command:
        // A namespace's command line, from any program in the person's session (callcli.h).
        return app::callcli::Run(a.command, a.sandbox ? a.dir : std::wstring());
    case app::Role::Unrecognized:
        i18n::Use(i18n::Preferred());
        MessageBoxW(nullptr, i18n::Tr("app.error.args").c_str(), L"AnimeLogon", MB_OK | MB_ICONWARNING);
        return 2;
    case app::Role::App:
        break;
    }
    // The window, or the Editor, started with an administrator's rights: it starts again as the person
    // at the desktop, with the same arguments, and leaves (unelevated.h). Once started that way
    // (--after), or with nothing to start it again through, it goes on elevated, but without the
    // WEBVIEW2_* variables of its environment, which would otherwise choose its browser and the
    // arguments it runs with. The icon has no browser.
    if (!a.tray && machine::IsElevated()) {
        wchar_t self[MAX_PATH * 2];
        const DWORD n = GetModuleFileNameW(nullptr, self, ARRAYSIZE(self));
        if (!a.after && n && n < ARRAYSIZE(self) && !app::unelevated::ShellIsElevated() &&
            app::unelevated::StartAsDesktopUser(self, app::StartAgainLine(args, GetCurrentProcessId())))
            return 0;
        app::unelevated::ForgetBrowserVariables();
    }
    if (a.sandbox && !PrepareSandbox(a.dir)) return 2;
    // The language of the window or the icon and of everything they say: the person's choice, the
    // machine's, or Windows'. After the sandbox is known, which keeps a choice of its own.
    i18n::Use(i18n::Preferred());
    if (a.tray) return app::RunTray();
    if (!a.open.empty()) a.open = FullPath(a.open);

    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 1;
    // The elevated process that started this one again leaves as it does; this one comes up once it is gone.
    if (a.after) {
        if (HANDLE before = OpenProcess(SYNCHRONIZE, FALSE, a.after)) {
            WaitForSingleObject(before, 15000);
            CloseHandle(before);
        }
    }
    instance::Guard only;
    const std::wstring name = (a.sandbox ? paths::SandboxMutex() : std::wstring(L"Local\\AnimeLogon.App")) + (a.editor ? L".Editor" : L"");
    bool running = only.Acquire(name) == instance::Result::AlreadyRunning;
    // One that is running and has no window has either been started a moment before (several files opened at once),
    // or been closed a moment before, and a busy machine takes seconds to end it: then this one takes its place.
    HWND existing = nullptr;
    for (int tries = 0; running && !(existing = a.editor ? app::FindEditorWindow() : app::FindAppWindow()) && tries < 150; ++tries) {
        Sleep(100);
        running = only.Acquire(name) == instance::Result::AlreadyRunning;
    }
    if (running && a.editor) {
        if (existing) app::AskEditor(existing, a.theme);
        CoUninitialize();
        return 0;
    }
    if (running) {
        // The window already open shows what was asked, or imports the file, instead of a second one.
        if (existing) {
            const bool asked = a.open.empty() ? app::AskApp(existing, a.show) : app::AskAppToOpen(existing, a.open);
            if (!asked) {
                if (IsIconic(existing)) ShowWindow(existing, SW_RESTORE);
                SetForegroundWindow(existing);
            }
        }
        CoUninitialize();
        return 0;
    }
    // The window's own log, beside its import directories.
    if (paths::CreateDirectories(paths::UserDataDir())) log::Open(paths::UserDataDir() + (a.editor ? L"\\editor.log" : L"\\app.log"));
    staging::ConvertVideosApart();
    app::WebPreview::ForgetRemoved();

    // What imports that were cut short left behind goes, aside, while the window comes up. Only the settings window does
    // this, of which there is one, and not while the Editor is open: it may have been for days, over an import directory
    // of its own. A sandbox is left as it is, and a window with administrator rights (one is started without them where
    // it can be, above) removes nothing from a place that programs without them can change. Closing the window waits for
    // the sweep, which looks at `closing` before each directory: for one directory at most, whose removal is not cut
    // short, as nothing may run on once this function returns.
    std::atomic<bool> closing{false};
    std::thread sweep;
    if (!a.editor && !a.sandbox && !machine::IsElevated()) {
        const HANDLE editor = OpenMutexW(SYNCHRONIZE, FALSE, (name + L".Editor").c_str());
        const bool open = editor || GetLastError() != ERROR_FILE_NOT_FOUND;
        if (editor) CloseHandle(editor);
        if (!open) sweep = std::thread([&closing] { leftimports::Remove(leftimports::Bases(), closing); });
    }

    int code = 1;
    {
        app::Host host(a.editor);
        if (host.Create(show, a.editor ? a.theme : a.show, a.open)) code = host.Run();
    }
    closing = true;
    if (sweep.joinable()) sweep.join();
    CoUninitialize();
    return code;
}
