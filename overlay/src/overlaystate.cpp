// The state an overlay process keeps between and during appearances -- what the screen is doing, the
// other displays' stills and the stills baked from, the background music -- and small helpers over it:
// the clock transitions are timed by, a wake and how far it has gone, the thread's messages, the baked
// still, the display's refresh rate.
//
// The globals whose ending does something (windows, threads, the sound) are defined here together, in
// this order: they are made in it, and let go of in the reverse as the process exits.

#include "overlay.h"

#include <algorithm>

#include "animelogon/log.h"
#include "animelogon/paths.h"
#include "animelogon/secure.h"

#include "events.h"
#include "keyhook.h"
#include "passwordreturn.h"

namespace overlay {

Overlay g_overlay;
// The displays other than the primary, from a wake until sign-in. It outlives an appearance:
// the stills stay up through the parked wait that follows a wake.
OtherDisplays g_otherDisplays;
// Scenes' stills with their themes' settings, drawn while parked at the desktop.
SceneStills g_sceneStills;
// The stills of scenes that follow the time of day, the date or the battery, kept as the scenes look now.
MomentStills g_momentStills;
PluginStills g_pluginStills;
// Web wallpapers' stills with their themes' values, drawn while parked at the desktop.
WebStills g_webStills;
// The display, for when these stills may be begun; followed on the lock screen too.
stillpace::Display g_stillsDisplay;

// The background music (audio.h). It outlives an appearance: after a wake it plays on through the
// sign-in screen, and fades out once the session is used -- the desktop reached -- over
// kDesktopFadeSeconds. `g_musicTrack` is the wallpaper whose sound track it is, if it is one.
AudioSystem g_music;
std::wstring g_musicTrack;
bool g_musicToDesktop = false;  // playing on after a wake, until the desktop is reached

// Tells the launcher, once per change, whether this overlay is parked dismissed (events::kDismissed):
// it carries that over to the overlay of the next session after "Switch user".
void PublishDismissed(bool on) {
    static int said = -1;
    if (said == (int)on) return;
    if (!events::Signal(events::kDismissed, on)) return;  // no launcher: a development run
    said = on;
}

// Seconds on the performance counter, the clock the transitions are timed by. GetTickCount64
// moves in steps of 15.6 ms: timed by it, a transition stood still for two frames in three on a
// 180 Hz display and then jumped, which reads as a very low frame rate once the picture moves.
double PreciseSeconds() {
    static const double frequency = [] {
        LARGE_INTEGER f{};
        QueryPerformanceFrequency(&f);
        return (double)f.QuadPart;
    }();
    LARGE_INTEGER c{};
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart / frequency;
}

bool g_still = false;

// Windows is shutting down or restarting (events::kGoingDown, or this process's WM_ENDSESSION).
bool GoingDown() { return g_overlay.endingSession || events::IsSet(events::kGoingDown); }

// `how` says what woke it, for the log; which key is never recorded.
void Wake(const wchar_t *how) {
    if (g_overlay.woke || g_still) return;
    g_overlay.woke = true;
    g_overlay.fadeStart = PreciseSeconds();
    // A click wakes too; after any wake no further key is withheld.
    keyhook::State().armed.store(false);
    ALOG(L"wake: %s -- fading out", how);
}

// Holds `password_return_key` while the password screen is up after a dismissal, and lets go of it
// otherwise (passwordreturn.h). Called once a turn of both loops.
void HoldReturnKey(bool wanted, bool dismissed, bool used) {
    static bool held = false, refused = false;
    const bool down = wanted && dismissed && (GetAsyncKeyState(VK_ESCAPE) & 0x8000) != 0;
    const bool hold = g_overlay.notify && passwordreturn::HoldKey(wanted, dismissed, used, GoingDown(), held, down);
    if (!hold) refused = false;
    if (hold == held || (hold && refused)) return;
    if (!hold) {
        UnregisterHotKey(g_overlay.notify, kReturnHotkeyId);
        held = false;
        return;
    }
    g_overlay.returnAsked = false;
    held = RegisterHotKey(g_overlay.notify, kReturnHotkeyId, MOD_NOREPEAT, VK_ESCAPE) != FALSE;
    refused = !held;
    if (held) ALOG(L"return key: Esc brings the lock screen back while the password screen is up");
    else ALOG(L"return key: Esc could not be taken (%lu) -- it stays Windows'", GetLastError());
}

// How long the wake transition takes: the primary display's theme's (plan.h), none for a cut.
float WakeSeconds(const plan::Plan &plan) {
    return plan.wake == animelogon::WakeStyle::Cut ? 0.0f : plan.wakeSeconds;
}

// How far it has gone at `at` (PreciseSeconds()): 0 at the wake, 1 once it is over. The screen's
// own transition and the other displays' stills (otherdisplays.h) both go by this.
float WakeProgress(const plan::Plan &plan, double at) {
    if (!g_overlay.woke || g_overlay.holdFade) return 0.0f;
    const float seconds = WakeSeconds(plan);
    return seconds > 0.0f ? std::clamp((float)(at - g_overlay.fadeStart) / seconds, 0.0f, 1.0f) : 1.0f;
}

// Whether somebody has given input since the display was reported off. Nobody types at a dark screen:
// it is coming on, or is on already and Windows' word of it went missing.
bool InputSinceDark() {
    LASTINPUTINFO li{sizeof(li), 0};
    return GetLastInputInfo(&li) && (LONG)(li.dwTime - g_overlay.displayOffInput) > 0;
}

// Pumps the thread's messages. Returns false if a WM_QUIT was seen.
bool PumpMessages() {
    MSG msg;
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        if (msg.message == WM_QUIT) return false;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return true;
}

// The baked sign-in background, ready on the device. It is written by this process into the
// administrators-only data directory, and checked like everything else read as SYSTEM.
bool LoadStill(Presenter &presenter) {
    const std::wstring path = animelogon::paths::BackgroundPath();
    std::wstring why;
    if (!animelogon::secure::IsTrusted(path, &why)) return false;
    return presenter.LoadStill(path);
}

// The primary display's refresh period, in seconds: 1/60 when Windows does not say.
double RefreshSeconds() {
    DEVMODEW dm{};
    dm.dmSize = sizeof(dm);
    if (EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &dm) && dm.dmDisplayFrequency > 1)
        return 1.0 / dm.dmDisplayFrequency;
    return 1.0 / 60.0;
}

}  // namespace overlay
