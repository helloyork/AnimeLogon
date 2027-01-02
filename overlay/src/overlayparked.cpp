// The parked wait between appearances: what the overlay does while there is no logon screen to cover --
// turning the theme list, baking the sign-in background and the stills it is baked from, tending the
// music a wake left playing -- and the gate that says when there is one.

#include "overlay.h"

#include <algorithm>

#include "animelogon/log.h"
#include "animelogon/machine.h"
#include "animelogon/monitors.h"
#include "animelogon/resolve.h"

#include "bake.h"
#include "displaylayout.h"
#include "events.h"
#include "lockgpu.h"
#include "passwordreturn.h"
#include "screen.h"

namespace overlay {

// How often a parked overlay looks at whether the sign-in background needs baking again.
constexpr ULONGLONG kBakeCheckMs = 5000;
// How often a parked overlay looks at whether settings.ini or the displays changed (parkedplan.h).
constexpr ULONGLONG kPlanCheckMs = 2000;
// How often a parked overlay away from the logon desktop reads its session's state.
constexpr ULONGLONG kSessionReadMs = 500;
// How long one round of the parked wait's own work -- turning the theme list, baking the sign-in
// background -- may go without a step before the watchdog ends the process. Baking from a long
// video on a slow disk takes a while.
constexpr ULONGLONG kParkedWorkMs = 60000;

// The sign-in background named for the whole computer as well while the settings ask for it (bake.h ForComputer), and
// what was there put back once they no longer do (settings.h sign_in_background_for_all).
void FollowMachinePicture(const plan::Plan &shown) {
    static DWORD failed = ERROR_SUCCESS;  // the last error said, so that one is not said at every look
    const bool on = animelogon::LoadSettings(false).signInBackgroundForAll;
    std::wstring image;
    if (on) image = shown.displays.empty() ? std::wstring() : bake::ForComputer(shown.displays.front());  // the primary is first
    if (on && image.empty()) return;  // nothing baked yet
    bool changed = false;
    const DWORD e = animelogon::machine::ApplyMachinePicture(image, &changed);
    if (e == ERROR_SUCCESS) bake::KeepForComputer(image);
    if (e != ERROR_SUCCESS) {
        if (e != failed) ALOG(L"sign-in background: the picture for the whole computer could not be %s (%lu)", on ? L"named" : L"put back", e);
    } else if (changed) {
        ALOG(L"sign-in background: the picture for the whole computer is %s", on ? image.c_str() : L"as it was before AnimeLogon");
    }
    failed = e;
}

// The parked wait: return when a logon screen is the desktop on the glass, or the service is
// stopping. `dismissed` is true after somebody has waved the video away; while it is, the wait
// holds -- without re-covering the screen -- until the session is actually used (signed in and
// unlocked, or the secure desktop is gone), so the video never fights somebody signing in. It is
// cleared there, and the next genuine lock brings the video back. Returns false to exit.
bool WaitForLogonScreen(Presenter &presenter, Scenes &scenes, Plugins &plugins, bool *dismissed) {
    ULONGLONG bakedAt = 0;
    ULONGLONG planCheck = 0;
    parkedplan::Watch replan;
    screen::CancelWatch cancel;
    screen::Gate said = screen::Gate::Hold;  // the last reason to stay parked that was logged
    screen::Session s;
    ULONGLONG sessionAt = 0;
    int returnAfter = -1;  // `password_return` once read; -1 not yet
    bool returnKey = false;  // `password_return_key` is set, read with it
    g_overlay.returning = false;
    lockgpu::Watch card;
    // What was drawn over while the screen was up is ready for the next one.
    if (!g_momentStills.Empty()) {
        LoadStill(presenter);
        g_momentStills.Load(presenter);
    }
    for (;;) {
        Beat();
        if (events::IsSet(events::kStop) || animelogon::machine::Paused()) return false;
        if (!PumpMessages()) return false;
        // Scene wallpapers' renderers are made ready ahead of the lock: planned again only when
        // settings.ini or the displays change, and handed to the scenes only when there is a scene
        // to get ready (or one left from before to let go of).
        if (GetTickCount64() - planCheck > kPlanCheckMs) {
            planCheck = GetTickCount64();
            // A display mode change at the desktop can reset the graphics device. Found only at the
            // next lock, the fresh process the launcher then starts would take a moment to cover the
            // screen, and Windows' own sign-in would show meanwhile; ending now, away from any logon
            // screen, lets the new one be ready well before then.
            if (!screen::InputDesktopIsSecure() && presenter.DeviceLost()) {
                ALOG(L"overlay: the graphics device was lost while parked at the desktop -- exiting now so a fresh "
                     L"one is ready before the next lock");
                return false;
            }
            // Another graphics card to draw on (render_gpu, another person signed in, Windows' graphics
            // settings changed, or the main display is on another card): the same, so that the fresh process makes its device, and
            // every scene and web wallpaper, on that card before the next lock.
            std::wstring why;
            if (!screen::InputDesktopIsSecure() && card.Changed(g_overlay.card, &why)) {
                ALOG(L"overlay: another graphics card to draw on, %s -- exiting now so a fresh one starts on it", why.c_str());
                return false;
            }
            if (replan.Due(ShownStamp(), displaylayout::Current(), planCheck)) {
                // Another theme chosen: its sign-in background is baked on the next turn rather than
                // when the bake's own wait runs out, so that a lock soon after shows it behind the
                // credential screen.
                bakedAt = 0;
                const plan::Plan next =
                    plan::Build(animelogon::rotation::LoadShown(), animelogon::EnumerateMonitors(), animelogon::DiskStore());
                const bool scene = std::any_of(next.displays.begin(), next.displays.end(),
                                               [](const plan::Display &d) { return d.wallpaper.source == plan::Source::Scene; });
                if (scene || replan.Scene()) scenes.Prepare(presenter, next);
                replan.Planned(scene);
            }
        }
        scenes.Tick({},false,60,animelogon::kFpsDisplay);
        const bool secure = screen::InputDesktopIsSecure();
        // On the logon desktop the session's state decides at once. Away from it, it only feeds
        // the slower checks below, so it is read twice a second rather than every turn.
        if (secure || GetTickCount64() - sessionAt >= kSessionReadMs) {
            s = screen::ReadSession(g_overlay.session);
            sessionAt = GetTickCount64();
        }
        if (!secure && s.console && s.signedIn && !s.locked && !g_overlay.lockNotified) scenes.Unlocked();
        if (s.signedIn) g_overlay.hadUser = true;

        // A shutdown that was cancelled leaves somebody at their unlocked desktop.
        const bool atDesktop = !secure && s.console && s.signedIn && !s.locked && !g_overlay.lockNotified;
        bool goingDown = GoingDown();
        if (cancel.Update(goingDown, atDesktop, GetTickCount64())) {
            ALOG(L"shutdown: somebody has been at an unlocked desktop for %llu s -- the shutdown was cancelled",
                 screen::CancelWatch::kCancelledMs / 1000);
            g_overlay.endingSession = false;
            events::Signal(events::kGoingDown, false);
            goingDown = false;
        }

        // The theme list moves, and the sign-in background is baked, only while somebody is using
        // the session at the console. A scene whose theme gives its settings values has its still
        // drawn with them first (scenestills.h), and a plugin's engine draws the room its theme's next
        // screen shows (pluginstills.h); the background waits for them. With the display dark, or only
        // just back on, no still is begun (stillpace.h Display): the background is baked from the one
        // there is, which is what a lock would come up on, and again once the new one is drawn.
        g_stillsDisplay.Seen(g_overlay.displayOn || InputSinceDark(), GetTickCount64());
        // Nor while a still is being written, which bakes the background itself.
        if (atDesktop && !g_momentStills.Busy() && !RecordingTurn() && GetTickCount64() - bakedAt > kBakeCheckMs) {
            // A step here that never returned would leave this process parked for good and no later
            // lock covered: it is timed, and the launcher starts a fresh overlay in its place.
            Watch(kParkedWorkMs, L"baking the sign-in background");
            TurnRotation();
            const plan::Plan shown = plan::Build(animelogon::rotation::LoadShown(), animelogon::EnumerateMonitors(),
                                                 animelogon::DiskStore());
            const bool stills = g_stillsDisplay.Ready(GetTickCount64());
            g_momentStills.Keep(shown);
            const bool scene = stills && g_sceneStills.Want(shown, presenter.device(), g_momentStills.Stale());
            const bool plugin = stills && g_pluginStills.Want(shown, presenter.device(), plugins.Watching());
            const bool web = stills && g_webStills.Want(shown, presenter.device());
            if (!scene && !plugin && !web) {
                bake::Refresh();
                LoadStill(presenter);
            }
            FollowMachinePicture(shown);
            g_watched.store(false);
            bakedAt = GetTickCount64();
        }
        if (g_sceneStills.Tick(atDesktop)) bakedAt = 0;  // drawn: the background follows it now
        if (g_pluginStills.Tick(atDesktop)) bakedAt = 0;
        if (g_webStills.Tick(atDesktop)) bakedAt = 0;
        if (g_momentStills.Tick(scenes, &presenter, atDesktop && g_stillsDisplay.Ready(GetTickCount64()))) {
            LoadStill(presenter);
            g_momentStills.Load(presenter);
        }

        // The screen is used: somebody is at their desktop, or the logon desktop is gone. The music a
        // wake left playing goes on until then (or until Windows shuts down), and fades out there.
        const bool used = !secure || (s.signedIn && !s.locked && !g_overlay.lockNotified);
        TendMusic(used || goingDown);
        // A plugin's engine that took the screen over at the wake has the password screen now. Back
        // at its idle picture with nobody there, it has the screen covered again as a new logon
        // screen is (plugins.h).
        plugins.Tend(used);
        if (*dismissed && !used && plugins.Idle()) {
            ALOG(L"overlay: the plugin's engine went back to its idle picture -- the logon screen is covered again");
            *dismissed = false;
            PublishDismissed(false);
        }

        // A wake that went nowhere: with `password_return` set, the password screen is covered again
        // once nobody has given any input for that long (passwordreturn.h). The setting is read once
        // per parked wait. So is the key that does the same at once.
        if (*dismissed && !used) {
            if (returnAfter < 0) {
                const animelogon::Settings now = animelogon::LoadSettings(false);
                returnAfter = now.passwordReturn;
                returnKey = now.passwordReturnKey == animelogon::PasswordReturnKey::Esc;
            }
            LASTINPUTINFO li{sizeof(li), 0};
            passwordreturn::Input back;
            back.seconds = returnAfter;
            back.woke = g_overlay.woke;
            back.used = used;
            back.pluginHasScreen = plugins.Watching();
            back.idleMs = GetLastInputInfo(&li) ? GetTickCount() - li.dwTime : 0;
            if (passwordreturn::Due(back)) {
                ALOG(L"overlay: nobody used the password screen for %d s (password_return) -- the logon screen is covered again",
                     returnAfter);
                g_overlay.returning = true;
            } else if (g_overlay.returnAsked && !goingDown) {
                ALOG(L"overlay: Esc on the password screen (password_return_key) -- the logon screen is covered again");
                g_overlay.returning = true;
            }
            if (g_overlay.returning) {
                *dismissed = false;
                PublishDismissed(false);
            }
        }
        g_overlay.returnAsked = false;
        HoldReturnKey(returnKey, *dismissed, used);

        // A dismissed appearance stays dismissed until the screen is used again.
        if (*dismissed) {
            PublishDismissed(true);
            if (used) {
                *dismissed = false;
                PublishDismissed(false);
            } else {
                // Woken by any message too, so that a still whose display goes is dealt with at
                // once (otherdisplays.h), not after the rest of the wait. Music playing is fed
                // more often than that: it holds three quarters of a second.
                MsgWaitForMultipleObjectsEx(0, nullptr, g_music.Sounding() ? 50 : g_otherDisplays.Parked() ? 16 : 200, QS_ALLINPUT,
                                            MWMO_INPUTAVAILABLE);
                continue;
            }
        }
        // The password screen is over. The stills on the other displays stay under a screen that comes back
        // over it until it is whole again (Appearance::Returned).
        if (!g_overlay.returning) g_otherDisplays.Clear();
        PublishDismissed(false);

        screen::GateInput in;
        in.secure = secure;
        in.session = s;
        in.hadUser = g_overlay.hadUser;
        in.shutdown = screen::ShutdownUnderway();
        in.goingDown = goingDown;
        in.lockNotified = g_overlay.lockNotified;
        // A DisplayPort monitor that powers down leaves no display at all for a while.
        in.noDisplays = GetSystemMetrics(SM_CMONITORS) == 0;
        const screen::Gate gate = screen::Decide(in);
        if (g_overlay.returning && gate != screen::Gate::GoLive) {
            g_overlay.returning = false;
            g_otherDisplays.Clear();
        }
        if (gate == screen::Gate::GoLive) {
            g_overlay.seenAt = GetTickCount64();
            ALOG(L"overlay: logon screen (signed in %d, locked %d, lock notified %d, had a user %d, session state %d) "
                 L"over %s",
                 s.signedIn, s.locked, g_overlay.lockNotified, g_overlay.hadUser, s.state,
                 screen::DescribeDesktop().c_str());
            return true;
        }
        if (gate != said && gate != screen::Gate::Hold) {
            const wchar_t *why = gate == screen::Gate::GoingDown ? L"Windows is shutting down or restarting"
                                 : gate == screen::Gate::SignedOutInPlace
                                     ? L"this session's user was signed out in place (a shutdown or restart)"
                                 : gate == screen::Gate::NoDisplays
                                     ? L"no display is attached -- waiting for one"
                                     : L"the session is not at its logon screen (an update screen)";
            ALOG(L"overlay: the logon desktop is up but %s -- staying parked; session state %d; on it: %s", why,
                 s.state, screen::DescribeDesktop().c_str());
        }
        said = gate;
        Sleep(32);
    }
}

// The parked wait's gate, asked once: is the logon desktop up with a screen the video may cover?
bool LogonScreenNow() {
    screen::GateInput in;
    in.secure = screen::InputDesktopIsSecure();
    in.session = screen::ReadSession(g_overlay.session);
    in.hadUser = g_overlay.hadUser || in.session.signedIn;
    in.shutdown = screen::ShutdownUnderway();
    in.goingDown = GoingDown();
    in.lockNotified = g_overlay.lockNotified;
    return screen::Decide(in) == screen::Gate::GoLive;
}

}  // namespace overlay
