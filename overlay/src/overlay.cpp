// overlay.exe: shows each display's theme -- its wallpaper, a video or a picture, and the
// components over it -- on the Winlogon desktop until a key or click, then fades out and hands
// the screen back to Windows. Started as SYSTEM by the service, one per logon screen. It parks
// between appearances: once dismissed it stays out of the way until the session is used and
// locked again, so it never fights somebody signing in. `--windowed` runs it on the ordinary
// desktop, showing the primary display's theme in a window, for looking at a change without a
// lock screen.

#include <windows.h>
#include <mfapi.h>
#include <shellscalingapi.h>

#include <wtsapi32.h>

#include <algorithm>
#include <string>

#include "animelogon/data.h"
#include "animelogon/instance.h"
#include "animelogon/log.h"
#include "animelogon/paths.h"
#include "animelogon/settings.h"

#include "bake.h"
#include "lockgpu.h"
#include "otherdisplays.h"
#include "overlay.h"

namespace overlay {

constexpr wchar_t kDismissedFlag[] = L"--dismissed";
// Input this recent when the screen has been taken down to lay it out again for a display change
// means somebody is at the PC -- the key that lit a dark panel, or typing into the password box
// the screen uncovered -- so it is not covered again.
constexpr DWORD kStillThereMs = 3000;

// Whether anybody gave any input (a key, a click, a touch, the mouse moving) within `ms`.
static bool InputWithin(DWORD ms) {
    LASTINPUTINFO li{sizeof(li)};
    return GetLastInputInfo(&li) && GetTickCount() - li.dwTime < ms;
}

Options ParseOptions(int argc, wchar_t **argv) {
    Options o;
    for (int i = 1; i < argc; ++i) {
        const std::wstring a = argv[i];
        if (a == L"--windowed") o.windowed = true;
        else if (a == L"--now") o.now = true;
        else if (a == kDismissedFlag) o.dismissed = true;
        else if (a == L"--still") o.still = true;
        else if (a == L"--had-user") o.hadUser = true;
        else if (a == L"--bake-preview" && i + 1 < argc) o.bakePreview = argv[++i];
        else if (a == L"--stills-preview" && i + 1 < argc) o.stillsPreview = argv[++i];
        else if (a == L"--seconds" && i + 1 < argc) o.seconds = _wtoi(argv[++i]);
        else if ((a == L"--stall" || a == L"--stall-gpu") && i + 1 < argc) {
            o.stallGpu = a == L"--stall-gpu";
            o.stallAfter = std::max(1, _wtoi(argv[++i]));
        }
        else if (a == L"--sandbox" && i + 1 < argc) o.sandbox = argv[++i];
    }
    return o;
}

void DeclareDpi() {
    if (HMODULE user32 = GetModuleHandleW(L"user32.dll")) {
        using Fn = BOOL(WINAPI *)(DPI_AWARENESS_CONTEXT);
        if (auto set = reinterpret_cast<Fn>(GetProcAddress(user32, "SetProcessDpiAwarenessContext")))
            if (set(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)) return;
    }
    SetProcessDPIAware();
}

// The device, on the graphics card to draw on now (lockgpu.h): settings.ini's `render_gpu`, else
// what Windows' graphics settings give AnimeLogon, else the main display's.
bool MakeDevice(Presenter &presenter) {
    const lockgpu::Pick pick = lockgpu::Now(animelogon::LoadSettings(false).render.gpu);
    ALOG(L"present: graphics card: %s", pick.why.c_str());
    g_overlay.card = pick.luid;
    return presenter.CreateDevice(pick.adapter.Get());
}

}  // namespace overlay

using namespace overlay;

int wmain(int argc, wchar_t **argv) {
    EndOnCrash();
    const Options opt = ParseOptions(argc, argv);
    g_still = opt.windowed && opt.still;
    g_development = opt.windowed;
    // A development run beside an installed AnimeLogon keeps out of its settings and its log.
    if (opt.windowed && !opt.sandbox.empty()) animelogon::paths::UseSandbox(opt.sandbox);
    if (!opt.bakePreview.empty()) {
        DeclareDpi();
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        MFStartup(MF_VERSION, MFSTARTUP_LITE);
        const bool ok = bake::Refresh(opt.bakePreview);
        MFShutdown();
        return ok ? 0 : 1;
    }
    if (!opt.stillsPreview.empty()) {
        DeclareDpi();
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        MFStartup(MF_VERSION, MFSTARTUP_LITE);
        const bool ok = OtherDisplays::Preview(opt.stillsPreview);
        MFShutdown();
        return ok ? 0 : 1;
    }
    animelogon::log::Open(animelogon::paths::LogPath(L"overlay.log"));
    // Windows tells energy saver's state shortly after asking: asked now, it is known by the time
    // the first lock screen reads the battery for its frame rates.
    animelogon::data::WatchEnergySaver();
    DeclareDpi();
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const HRESULT mfStart = MFStartup(MF_VERSION, MFSTARTUP_LITE);
    if (FAILED(mfStart)) ALOG(L"overlay: MFStartup failed (0x%08X)", mfStart);
    ProcessIdToSessionId(GetCurrentProcessId(), &g_overlay.session);
    g_overlay.hadUser = opt.hadUser;

    animelogon::instance::Guard guard;
    if (!opt.windowed && guard.Acquire(animelogon::instance::OverlayName(), true) != animelogon::instance::Result::Acquired) {
        ALOG(L"overlay: another overlay already owns this desktop -- exiting");
        return 0;
    }

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kWindowClass;
    RegisterClassExW(&wc);

    // Session lock and unlock notifications arrive at a window that is never shown.
    HWND notify = CreateWindowExW(0, kWindowClass, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, wc.hInstance, nullptr);
    g_overlay.notify = notify;
    if (!opt.windowed && (!notify || !WTSRegisterSessionNotification(notify, NOTIFY_FOR_THIS_SESSION)))
        ALOG(L"overlay: no session notifications (%lu) -- relying on the session state", GetLastError());
    // So do the display's power changes, between appearances too: music a wake left playing pauses
    // while the sign-in screen's panel is dark (TendMusic).
    if (!opt.windowed && notify && !RegisterPowerSettingNotification(notify, &kConsoleDisplayState, DEVICE_NOTIFY_WINDOW_HANDLE))
        ALOG(L"overlay: no display power notifications between appearances (%lu)", GetLastError());

    Presenter presenter;
    // How scenes and web wallpapers have fared, which both count failures in.
    WallpaperHealth health;
    Scenes scenes(health);
    WebWalls webs(health);
    Plugins plugins;
    if (!MakeDevice(presenter)) return (int)overlayexit::kNoDevice;
    if (!opt.windowed) LoadStill(presenter);
    g_overlay.seenAt = GetTickCount64();
    StartWatchdog();

    // Park, appear, hand back, park again. Once dismissed, the parked wait holds the video off
    // the screen until the session is used and locked afresh.
    bool dismissed = opt.dismissed;
    for (;;) {
        if (!opt.windowed && !opt.now && !WaitForLogonScreen(presenter, scenes, plugins, &dismissed)) break;

        LiveEnd end = GoLiveOnce(presenter, scenes, plugins, webs, opt, wc.hInstance);
        while (end == LiveEnd::Rebuild) {
            Sleep(300);  // let the mode change settle
            // A display change can come in the middle of a shutdown (drivers unloading), so the
            // screen is covered again only if the gate would cover it now.
            if (!opt.windowed && !opt.now && !LogonScreenNow()) {
                ALOG(L"overlay: the displays changed, and this is no longer a screen to cover -- staying off");
                end = LiveEnd::Dismissed;
                break;
            }
            // The screen was down while it was laid out again. Somebody giving input meanwhile, or
            // just before, may be typing into the password box it uncovered: rather than cover them
            // again and take their next key as a wake, it is left to them.
            if (!opt.windowed && !opt.now && g_overlay.rebuildForDisplays && InputWithin(kStillThereMs)) {
                ALOG(L"overlay: the displays changed while somebody is at the PC -- not covering it again");
                end = LiveEnd::Dismissed;
                break;
            }
            end = GoLiveOnce(presenter, scenes, plugins, webs, opt, wc.hInstance);
        }

        if (opt.windowed || opt.now) break;  // development runs are one-shot
        if (end == LiveEnd::Dismissed) {
            if (presenter.DeviceLost()) {
                presenter.ReleaseDevice();
                if (!MakeDevice(presenter)) break;
                LoadStill(presenter);
            }
            dismissed = true;
            continue;
        }
        if (end == LiveEnd::NoDisplays) continue;  // parked, not dismissed: covered once a display is back
        if (end == LiveEnd::LogonGone) {
            if (presenter.DeviceLost()) {
                presenter.ReleaseDevice();
                if (!MakeDevice(presenter)) break;
                LoadStill(presenter);
            }
            dismissed = false;
            continue;
        }
        // Leaving: a screen somebody already waved away must stay away in the next process.
        dismissed = dismissed || g_overlay.woke;
        break;
    }

    HoldReturnKey(false, false, false);
    if (notify) {
        WTSUnRegisterSessionNotification(notify);
        DestroyWindow(notify);
    }
    // A theme being made ready, or the sign-in background being baked, on a thread of its own: both use
    // Media Foundation, which goes with this one. Not waited for long: the process can end under them.
    const ULONGLONG until = GetTickCount64() + 2000;
    while ((g_comings.load() || RecordingTurn()) && GetTickCount64() < until) Sleep(10);
    const bool busy = g_comings.load() || RecordingTurn();
    if (!busy) MFShutdown();
    ALOG(L"overlay: gone");
    if (busy) TerminateProcess(GetCurrentProcess(), dismissed ? kExitDismissed : 0);
    return dismissed ? kExitDismissed : 0;
}
