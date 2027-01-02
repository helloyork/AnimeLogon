// One turn of a live screen's frame loop (overlaylive.h): waiting for the compositor's next frame, then
// the input, what the components and the scenes read, the sound, the wake transition and the drawing,
// and looking at whether the screen is to end or to be laid out again.

#include "overlaylive.h"

#include <algorithm>
#include <cmath>

#include "animelogon/log.h"
#include "animelogon/machine.h"
#include "animelogon/resolve.h"

#include "displaylayout.h"
#include "events.h"
#include "inputsink.h"
#include "keyhook.h"
#include "screen.h"

namespace overlay {

// One turn: waits for the next frame, then reads, feeds, draws and looks around. Stop ends the loop.
Appearance::Flow Appearance::Turn() {
    WaitForTurn();

    Beat();
    if (!PumpMessages()) {  // WM_QUIT: rescue hotkey or shutdown
        end = LiveEnd::Leave;
        return Flow::Stop;
    }
    // A mode change may remove the device before the next Present or decoder error.
    if (!emergency && presenter.DeviceLost() && !staticAfterReset()) {
        end = LiveEnd::Leave;
        return Flow::Stop;
    }

    const ULONGLONG now = GetTickCount64();
    if (opt.stallAfter && now - start > (ULONGLONG)opt.stallAfter * 1000) Stall(presenter, opt.stallGpu);
    HoldDisplay(now);
    // The moment the picture drawn on this turn is first seen: the compositor's next frame.
    // Transitions are drawn for that moment, so a movement steps on by one whole frame each
    // time whatever the timer's own jitter.
    double ahead = 0.0;
    const double shownAt = PreciseSeconds() + (!emergency && presenter.SecondsToNextComposition(&ahead) ? ahead : 0.0);

    if (inputsink::Drain(g_overlay.inputWindow, g_overlay.intent, RouteRaw) || g_overlay.intent.requested()) Wake(L"a press seen by raw input");
    SettlePointer();
    // A button held long enough does its long press.
    if (g_press.Holding()) Act(g_press.Tick(PreciseSeconds()), L"");
    mediaControl.Tick();

    if (!g_overlay.displayOn && InputSinceDark()) {
        g_overlay.displayOn = true;
        keyhook::State().displayOff.store(false);
    }
    g_stillsDisplay.Seen(g_overlay.displayOn, now);
    const bool draw = g_overlay.displayOn || g_overlay.woke;
    if (plugins.EnginePid() && now - glassAt >= kGlassCheckMs) {
        glassAt = now;
        onGlass = screen::InputDesktopIsSecure();
    }
    bool lit = false;
    if (draw != wasOn) {
        wasOn = draw;
        lit = draw;
    }
    // The frame rate caps for the power state the machine was in at the last feed. The
    // wallpaper's: a video wallpaper, a scene and a plugin's engine keep to it. The components':
    // each instance keeps to its own, by its <meta paused> (settings.h ComponentFrameRateNow).
    const bool discharging = snapshot.battery.state == animelogon::data::BatteryState::Discharging;
    const int fpsCap = animelogon::FrameRateNow(plan.render, discharging, snapshot.battery.saver);
    capNow = fpsCap;
    if (withComponents) {
        layer.SetRates([&](animelogon::alc::Paused paused) {
            return animelogon::ComponentFrameRateNow(plan.render, discharging, snapshot.battery.saver, paused);
        });
        if (std::wstring rates = layer.DescribeRates(); rates != componentRates) {
            componentRates = std::move(rates);
            ALOG(L"components: %s (%s)", componentRates.c_str(),
                 snapshot.battery.saver ? L"energy saver" : discharging ? L"on the battery" : L"on mains power");
        }
    }
    // The video's own clock stands still while the panel is dark, and, until the screen is
    // woken, while the cap pauses the wallpaper.
    const bool wallpaperHeld = fpsCap == animelogon::kFpsStill && !g_overlay.woke;
    const bool stopped = !draw || wallpaperHeld;
    // Read for the moment this turn's picture is seen, as the transitions are: from one turn to
    // the next it moves on by whole frames of the display, however late the turn itself is.
    const double awake = screen::AwakeSeconds() + (shownAt - PreciseSeconds());
    if (stopped != wasStopped) {
        wasStopped = stopped;
        if (stopped) darkSince = awake;
        else darkFor += awake - darkSince;
    }
    // The background music is silent in the dark, and with the wallpaper paused by its cap, a
    // sound track or a music file, the wake included.
    const bool hushed = !draw || fpsCap == animelogon::kFpsStill;
    if (hushed != wasHushed) {
        wasHushed = hushed;
        if (hushed) audio.Pause();
        else audio.Resume();
    }
    // With the panel dark, no stream is left open on the output either (AudioSystem::SetDark).
    audio.SetDark(!draw);
    // A sound track that starts late -- an output device that appears seconds into the boot
    // screen -- starts from where the clock is.
    const double pictureClock = std::max(0.0, awake - clockStart - (stopped ? darkFor + (awake - darkSince) : darkFor));
    audio.Tick(std::max(0.0, pictureClock - startOf(track)));
    TendComponents();
    // Once woken they are not evaluated again: they leave with the screen, whose way out is then
    // drawn at the display's rate however much they cost.
    const bool componentsChanged = withComponents && !emergency && !g_overlay.woke && layer.Tick();
    // The components' <sound>s that came in, heard while the screen is lit and nobody has woken it.
    if (withComponents && !emergency)
        for (const ComponentLayer::Sound &sound : layer.TakeSounds(drawnInstances))
            if (draw && !g_overlay.woke) audio.PlayEffect(sound.path, sound.volume);
    Listen(now, draw);

    // Once its sound track plays, the video follows the track's clock instead.
    double t = pictureClock, played = 0.0;
    if (audio.TrackClock(&played)) t = follow.At(pictureClock, startOf(track) + played);
    else follow.Let();
    // An HDR video that video.exe has opened since the last turn begins here, and its sound track with it.
    if (!done) tendArriving(t);
    // Another theme's music comes in where its picture is, after the one before has faded out.
    if (musicDue && !hushed && !g_overlay.woke && !emergency && !audio.Sounding()) {
        musicDue = false;
        startMusic(std::max(0.0, t - startOf(targets.front().wallpaper.id)));
    }

    // A web wallpaper's sound leaves with the screen: its page ends once the wake is over.
    if (g_overlay.woke && !track.empty() && webs.Sounds(track)) {
        audio.FadeOut(WakeSeconds(plan));
        track.clear();
    }
    HandOver();

    // Woken: the screen gives way to the sign-in screen as the primary display's theme says
    // (plan.h): fading, growing as it fades, sliding up off the display, or at once. Coming back over the
    // password screen, it does the same backwards (wayout.h).
    const bool moving = g_overlay.woke || returning;
    gone = GoneNow(shownAt);
    wayout::Look look = wayout::At(plan.wake, gone);
    if (g_overlay.woke) {
        wakeK = gone;
        if (plan.wake == animelogon::WakeStyle::Cut) look.opacity = 0.0f;
        if (gone >= 1.0f) {  // gone: hand the screen back and park
            look.opacity = 0.0f;
            done = true;
            end = LiveEnd::Dismissed;
            wokeAway = true;
        }
    }
    const float opacity = look.opacity;
    if (moving) presenter.SetLeave(look.scale, look.rise);
    // From the wake on the key that brings the lock screen back counts; pressed before the screen has gone, it
    // does so once it has (WaitForLogonScreen).
    if (!opt.windowed)
        HoldReturnKey(settings.passwordReturnKey == animelogon::PasswordReturnKey::Esc, g_overlay.woke, false);
    if (!opt.windowed && !returning && !turnedBack) g_otherDisplays.Live(g_overlay.woke, WakeProgress(plan, shownAt));

    // A video that stopped decoding is replaced before this tick's picture is composed, so
    // the built-in wallpaper is drawn in its place at once.
    if (!done && !replaceFailed()) {
        if (staticAfterReset()) return Flow::Next;
        ALOG(L"overlay: the graphics device was lost -- exiting so a fresh one starts");
        end = LiveEnd::Leave;
        return Flow::Stop;
    }

    if (draw && emergency) {
        staticCover.Opacity(opacity);
    } else if (draw) {
        if (const Flow f = Draw(shownAt, t, lit, componentsChanged, draw, wallpaperHeld, fpsCap, opacity); f != Flow::Go) return f;
    }
    if (!draw) {
        // Nobody sees it fade.
        if (presenter.Covered()) {
            presenter.Cover(0.0f);
            ALOG(L"rotation: the display went dark %.0f ms after the theme came up -- the picture before is gone with it",
                 (PreciseSeconds() - turnedAt) * 1000.0);
        }
        // Nor a video's still fade out over it: the video is there alone when the display is lit again.
        stillFades.clear();
        if (!parting.empty()) parting.pop_back();
        scenes.Tick({},false,(float)(1/refresh),animelogon::kFpsDisplay);
        plugins.Tick(false, onGlass);
        webs.Tick(false, animelogon::kFpsDisplay);
    }

    // The stills of scenes that follow the moment are kept as they look now while the screen is up, from the
    // scenes on it: they are behind the password screen, and what the next screen begins with.
    if (!opt.windowed && !g_momentStills.Empty()) {
        if (lit) g_momentStills.Soon();
        if (g_momentStills.Tick(scenes, nullptr, draw && !emergency && !done && !g_overlay.woke && !wallpaperHeld)) {
            plan::Plan renewed = plan;
            for (plan::Display &d : renewed.displays)
                if (!d.wallpaper.momentStill.empty() && animelogon::DiskStore().HasPicture(d.wallpaper.momentStill)) d.wallpaper.path = d.wallpaper.momentStill;
            g_otherDisplays.Renew(renewed);
        }
    }

    if (returnedAt && now - returnedAt >= kBeneathMs) {
        returnedAt = 0;
        if (pluginWaits && g_overlay.woke) plugins.ComeBackOver(false);
        else if (pluginWaits) BeginPlugin(true);
        if (!g_overlay.woke) {
            g_otherDisplays.Prepare(plan, settings.otherDisplays, WakeSeconds(plan));
            g_momentStills.Keep(plan);
        }
        pluginWaits = false;
    }

    // The engine beneath a screen that comes back may put its own window on top until it has left (Plugins::ComeBackOver).
    const bool contested = (pluginWaits && (returning || returnedAt)) || plugins.Leaving();
    if (contested || now - lastKeepTop > 500) {
        lastKeepTop = now;
        if (emergency) staticCover.KeepOnTop(); else presenter.KeepOnTop();
    }

    if (WatchLogon(now) == Flow::Stop) return Flow::Stop;

    if (emergency || g_overlay.woke) letComingGo(emergency ? L"the graphics device was reset" : L"the screen is woken");
    else if (!done) tendTurn(now, t);

    if (const Flow f = TendLayout(now, t); f != Flow::Go) return f;

    if (opt.seconds && now - start > (ULONGLONG)opt.seconds * 1000) {
        end = LiveEnd::Leave;
        return Flow::Stop;
    }
    return Flow::Next;
}

// Waits until just after the compositor's next frame, or until a message comes.
void Appearance::WaitForTurn() {
    double period = 1.0 / 30.0;
    for (auto &[id, player] : players) period = std::min(period, player->frameSeconds());
    period = std::max(period, 1.0 / 120.0);
    if (g_overlay.woke || returning) period = std::min(period, refresh);
    // A spectrum moves at the display's rate, up to 60 frames a second.
    if (listening && !emergency) period = std::min(period, std::max(refresh, 1.0 / 60.0));
    // Wake just after the compositor's next frame, so the picture drawn then is ready for
    // the one after; a fixed period drifts against the display and drops frames.
    // With the display off nothing is drawn: the loop only looks around a few times a second.
    // A press, the display coming back on, anything posted, wakes it at once all the same.
    const bool resting = !g_overlay.displayOn && !g_overlay.woke;
    if (resting) period = kRestingSeconds;
    double wait = period;
    if (!emergency && !resting && presenter.SecondsToNextComposition(&wait)) {
        wait += kAfterComposeSeconds;
        // While nothing moves -- a still wallpaper between the clock's minutes -- every other
        // frame is often enough to look around, for half the work; what starts to move is drawn
        // on every one from then on.
        if (!g_overlay.woke && !listening && PreciseSeconds() - drawnAt > kQuietSeconds) wait += refresh;
    }
    LARGE_INTEGER due;
    due.QuadPart = -(LONGLONG)(wait * 1e7);
    SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE);
    MsgWaitForMultipleObjectsEx(1, &timer, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
}

// `keep_display_on` (displayhold.h), from the battery's state read twice a second.
void Appearance::HoldDisplay(ULONGLONG now) {
    if (settings.keepDisplayOn != animelogon::KeepDisplayOn::Off) {
        if (!powerReadAt || now - powerReadAt >= kPowerReadMs) {
            powerReadAt = now;
            onBattery = animelogon::data::ReadBattery().state == animelogon::data::BatteryState::Discharging;
        }
        const bool hold = displayhold::Wanted(settings.keepDisplayOn, onBattery, !g_overlay.woke && g_overlay.displayOn);
        if (hold != displayHold.Holding() && !(hold && displayHold.Refused())) {
            if (!displayHold.Hold(hold))
                ALOG(L"power: Windows would not hold the display on (%lu) -- it goes dark on its own timeout", GetLastError());
            else if (hold)
                ALOG(L"power: holding the display on while the lock screen is up (keep_display_on = %s, battery %s)",
                     animelogon::ToString(settings.keepDisplayOn), onBattery ? L"yes" : L"no");
            else
                ALOG(L"power: let the display go -- it goes dark on Windows' own timeout again");
        }
    }
}

// The components' data, their stores, their backends' messages and their frontend scripts, and what plays for
// a web wallpaper.
void Appearance::TendComponents() {
    {
        animelogon::data::Wallpaper w;
        w.volume = hasMusic() ? g_overlay.wallpaperLevel : -1.0f;
        w.mute = g_overlay.wallpaperMute;
        feed->SetWallpaper(w);
    }
    if (!emergency && (withComponents || !webs.Empty() || scenesFollow) && feed->Poll(&snapshot)) {
        if (withComponents) {
            layer.SetData(snapshot);
            fronts->Data(snapshot);
        }
        if (!webs.Empty()) giveMedia();
    } else if (!emergency && !webs.Empty() && snapshot.media.state == animelogon::data::MediaState::Playing &&
               GetTickCount64() - playingAt >= 1000) {
        // Where what plays has got to, once a second while it plays.
        giveMedia();
    }
    // What the service wrote to a component's data while the screen is up shows at once.
    if (!emergency && withComponents) {
        std::map<std::wstring, animelogon::expr::Value> storesNow;
        if (stores.Poll(&storesNow))
            for (const auto &[component, block] : storesNow) {
                layer.SetStore(component, block);
                fronts->Store(component, block);
            }
        std::map<std::wstring, std::vector<std::wstring>> secretsNow;
        if (stores.Secrets(&secretsNow))
            for (const auto &[component, filled] : secretsNow) {
                layer.SetSecrets(component, filled);
                fronts->Secrets(component, filled);
            }
    }
    // The backends: whether each is up, what they wrote, then which buttons still wait -- so a
    // call's change is shown before its button lets go of pending:. The frontend scripts hear of
    // it all in the same order: a call's change comes before its answer.
    if (!emergency && withComponents) {
        using animelogon::backend::Kind;
        for (const animelogon::backend::Message &m : calls->Take()) {
            if (m.kind == Kind::Store) {
                layer.SetStore(m.component, m.whole);
                fronts->Store(m.component, m.whole);
            } else if (m.kind == Kind::Ready) {
                layer.SetReady(m.component, m.ok);
                fronts->Ready(m.component, m.ok);
            } else if (m.kind == Kind::Signal) {
                fronts->Signal(m.component, m.caller, m.text, m.function, m.values.empty() ? animelogon::expr::Value() : m.values[0]);
            } else if (m.kind == Kind::Reply) {
                fronts->Reply(m.id, m.ok, m.values, m.text);
            }
        }
        for (size_t i : calls->TakeChanged()) layer.SetPending(i, calls->Pending(i));
    }
    // The frontend scripts: what the markup reads of them, the calls of their backends, the
    // actions they ask for (checked against what each names), and the keys they take.
    if (!emergency && withComponents) {
        animelogon::front::Out said = fronts->Tick();
        for (size_t view : said.vars) layer.SetScript(view, fronts->Variables(view));
        for (animelogon::front::Out::Call &c : said.calls) calls->CallScript(c.id, c.component, c.caller, c.function, c.args);
        for (const animelogon::front::Out::Write &w : said.writes) calls->Write(w.component, w.changes);
        for (const animelogon::front::Out::Act &a : said.acts)
            if (Pressing()) Act(press::Outcome{false, a.action, a.view}, L"", false, true);
    }
}

// The output device listened to while anything on the screen follows the sound, and what it hears.
void Appearance::Listen(ULONGLONG now, bool draw) {
    // Whether an instance has a spectrum is known only once a Tick has evaluated it -- under the
    // budget, no instance is evaluated before the first Tick -- and a spectrum its markup shows by
    // what it reads appears only once that comes. The output device is listened to from the first
    // Tick after which one has a spectrum, until the screen goes.
    if (!listening && !emergency && withComponents && layer.Listens()) {
        listening = true;
        capture.Start(listenTo);
        ALOG(L"components: a spectrum is shown, so the output device is listened to");
    }
    if (!listening && !emergency && webs.Listens()) {
        listening = true;
        capture.Start(listenTo);
        ALOG(L"web: a page follows the sound, so the output device is listened to");
    }
    // The spectra take the latest sound while the screen is lit, each no more often than its
    // component's cap (ComponentLayer::SetAudio); until the device is open they hear silence.
    if (listenLookAt && now >= listenLookAt) {
        // What followed it may have left with its theme.
        listenLookAt = 0;
        if (listening && !emergency && !scenesListen && !(withComponents && layer.Listens()) && !webs.Listens()) {
            listening = false;
            capture.Stop();
            ALOG(L"spectrum: nothing on the screen follows the sound now -- the output device is let go of");
        }
    }
    if (listening && draw && !emergency) {
        float rate = 0.0f, ownRate = 0.0f;
        const bool device = capture.Latest(&samples, &rate);
        // While the wallpaper's sound plays and is what is heard, the spectrum follows it as the
        // track has it, however loud it is turned -- its volumes, 0 among them, and Windows' play
        // no part. While it gives way to another program's sound, that sound is what is heard and
        // what the spectrum follows, from the device. (Before anybody has signed in since the
        // machine started Windows hands a listener only silence anyway.)
        const size_t ownCount = std::max(animelogon::spectrum::Analyzer::SizeFor(48000.0f), animelogon::web::kHearingSamples);
        const bool own = audio.Recent(ownCount, &ownSound, webs.Listens() ? &ownLeft : nullptr,
                                      webs.Listens() ? &ownRight : nullptr, &ownRate);
        if (own) {
            if (!readingTrack) ALOG(L"spectrum: the wallpaper's sound plays -- the spectrum follows it as it is, however loud it is turned");
            readingTrack = true;
            const size_t take = std::min(ownSound.size(), animelogon::spectrum::Analyzer::SizeFor(ownRate));
            analyzer.Run(ownSound.data() + (ownSound.size() - take), take, ownRate, now / 1000.0, &heard);
        } else if (device) {
            analyzer.Run(samples.data(), samples.size(), rate, now / 1000.0, &heard);
        } else {
            heard = {{}, 0.0f, false, now / 1000.0};
        }
        // Only the instances with a spectrum now take it (ComponentLayer::SetAudio).
        if (withComponents) layer.SetAudio(heard);
        if (scenesListen) sceneSound.Follow(heard);
        // A page hears the channels apart, as Wallpaper Engine gives them (web::Hearing), the
        // wallpaper's own sound as the spectra do.
        if (webs.Listens()) {
            float channelsRate = 0.0f;
            if (own) {
                const size_t take = std::min(ownLeft.size(), animelogon::web::kHearingSamples);
                heardLeft.assign(ownLeft.end() - take, ownLeft.end());
                heardRight.assign(ownRight.end() - take, ownRight.end());
                channelsRate = ownRate;
            } else if (!device || !capture.Channels(animelogon::web::kHearingSamples, &heardLeft, &heardRight, &channelsRate)) {
                heardLeft.clear();
                heardRight.clear();
            }
            webs.Hear(heardLeft.data(), heardRight.data(), heardLeft.size(), channelsRate);
        }
    }
}

// How far gone the screen is at `shownAt`: on its way out after a wake, on its way back over the password
// screen (wayout.h), or not at all.
float Appearance::GoneNow(double shownAt) {
    if (returning && g_overlay.woke) {
        // It leaves from where it had got to, and what it was coming back over stays.
        returning = false;
        turnedBack = true;
        if (pluginWaits) plugins.ComeBackOver(false);
        g_overlay.fadeStart = PreciseSeconds() - gone * WakeSeconds(plan);
        ALOG(L"return: woken before the screen was back whole -- it leaves again from there");
    }
    if (g_overlay.woke) return WakeProgress(plan, shownAt);
    if (!returning) return 0.0f;
    const float left = wayout::Returning(shownAt - returnStart, WakeSeconds(plan));
    if (left <= 0.0f) Returned();
    return left;
}

// The screen is back whole over the password screen: what was beneath it goes, and what waited for that starts.
void Appearance::Returned() {
    returning = false;
    ALOG(L"return: the screen is back over the password screen, %s over %.2f s backwards -- %d frames drawn, longest gap %.1f ms",
         animelogon::ToString(plan.wake), WakeSeconds(plan), returnFrames, returnGap * 1000.0);
    // This is the turn whose frame is the first that covers the displays whole; what is beneath may be seen
    // until it is on them, a couple of the compositor's frames from now.
    returnedAt = GetTickCount64();
}

// A wake that goes to a plugin's engine first (plugins.h): the screen's own transition waits while it is handed over.
void Appearance::HandOver() {
    if (g_overlay.woke && handing == Handing::NotYet) {
        handing = Handing::Over;
        if (plugins.Wake(presenter)) {
            handing = Handing::Waiting;
            g_overlay.holdFade = true;
        }
    }
    if (handing == Handing::Waiting) {
        const Plugins::Handover h = plugins.Handing();
        if (h == Plugins::Handover::TookOver && plugins.HasComponents()) {
            // Its window is beneath ours, playing its own wake with our components in its picture
            // (pluginipc.h Command::furniture), where they stay while that picture does and leave
            // with it: the primary display's window goes at once, the others as the theme says.
            handing = Handing::Over;
            g_overlay.holdFade = false;
            g_overlay.fadeStart = PreciseSeconds();
            presenter.HidePrimary();
            ALOG(L"wake: the plugin took the screen over with our components in its picture -- ours go");
        } else if (h == Plugins::Handover::TookOver) {
            // Its window is beneath ours, playing its own wake: ours give way over it as the theme
            // says, components and all, from the frame it drew last.
            handing = Handing::Over;
            g_overlay.holdFade = false;
            g_overlay.fadeStart = PreciseSeconds();
            ALOG(L"wake: the plugin took the screen over -- ours give way over its window as the theme says");
        }
        if (h == Plugins::Handover::Failed) {
            handing = Handing::Over;
            g_overlay.holdFade = false;
            g_overlay.fadeStart = PreciseSeconds();
            ALOG(L"wake: the plugin did not take the screen over -- giving way as the theme says");
        }
    }
}

// Draws the screen when something on it changed. Next: the static cover took over; Stop: the device is lost.
Appearance::Flow Appearance::Draw(double shownAt, double t, bool lit, bool componentsChanged, bool draw, bool wallpaperHeld, int fpsCap,
                                  float opacity) {
    // Drawn only when something on it changed: a still wallpaper costs nothing between
    // the minutes, and a high refresh rate need not cost a full-screen draw per tick.
    bool fresh = lit || componentsChanged || g_overlay.woke || returning || returnedAt || componentsFading;
    animelogon::scene::Inputs sceneInputs = sceneInputsAt(t);
    // How far the screen has gone after a wake, which a scene can follow (`wake`).
    sceneInputs.data.wake = g_overlay.woke ? std::clamp((double)WakeProgress(plan, shownAt), 0.0, 1.0) : 0.0;
    if (scenesListen) {
        sceneInputs.data.audio = sceneSound.Levels();
        sceneInputs.data.audioSmoothed = sceneSound.Smoothed();
    }
    // A scene held still stops where it is.
    fresh = scenes.Tick(sceneInputs,draw,(float)(1/refresh),wallpaperHeld ? animelogon::kFpsStill : fpsCap) || fresh;
    // A plugin's engine plays its own sound as loud as AnimeLogon's sound settings and other
    // programs' sound leave it, and its voice as loud as the settings alone leave it; its own
    // sound is AnimeLogon's, never another program's.
    audio.SetOwnProcess(plugins.EnginePid());
    plugins.SetSoundLevel(audio.EngineLevel(), audio.EngineVoiceLevel());
    fresh = plugins.Tick(g_overlay.displayOn, onGlass) || fresh;
    fresh = webs.Tick(draw, wallpaperHeld ? animelogon::kFpsStill : fpsCap) || fresh;
    if (!track.empty() && (scenes.Static(track) || webs.Static(track))) { audio.FadeOut(.2f); track.clear(); }
    if (entranceHeld && (!plugins.FirstFrameDue() || shownAt - entranceStart >= Plugins::kEntranceWaitMs / 1000.0)) {
        ALOG(L"overlay: the components come in %.0f ms after the screen, with %s", (shownAt - entranceStart) * 1000.0,
             plugins.FirstFrameDue() ? L"the plugin's first frame still to come" : L"its picture");
        entranceHeld = false;
        entranceStart = shownAt;
    }
    if (componentsFading) {
        // Each panel comes in as its component says (enter, enter-delay, enter-duration),
        // counted from the first tick with the wallpaper up -- a plugin's picture, when it has one.
        layer.SetEntrance(entranceHeld ? 0.0f : (float)(shownAt - entranceStart));
        componentsFading = entranceHeld || layer.Entering();
        // A panel's entrance may wait for as long as the person set (skin::Panel::delay).
        if (!componentsFading)
            ALOG(L"overlay: every component is in, %.0f ms after they began to come in", (shownAt - entranceStart) * 1000.0);
        presenter.SetComponentOpacity(1.0f);
    }
    // A video moves on to a newer frame once a step of the wallpaper's cap, and through a
    // wake as its frames come; in between it holds its picture, so the screen drawn for
    // anything else does not move it on (videocap.h).
    bool ready = true, changed = false, firstFresh = false, moved = false;
    const bool videoOpen = g_overlay.woke || videoPace.Open(fpsCap, t);
    // The loop turns with the compositor, whose rate may change while the screen is up: in whole hertz, so that how it
    // is measured does not count as a change.
    if (!players.empty()) {
        const double compositions = presenter.CompositionRate();
        for (auto &[id, player] : players) player->SetTurns(std::round(compositions > 0 ? compositions : 1.0 / refresh));
    }
    // The still of an HDR video that came in while the screen was up fades out over it, a step with every
    // picture: drawn for every frame of the display until it is gone, whatever the video's own rate.
    fadeStills(shownAt);
    const std::vector<Presenter::Picture> pictures = compose(t, &ready, &changed, &firstFresh, !videoOpen, &moved);
    if (moved) videoPace.Shown(fpsCap, t);
    if (!stillFades.empty()) fresh = true;
    // Components moving on their own are drawn once a step of the fastest cap among them.
    const int componentRate = withComponents ? layer.MotionRate() : animelogon::kFpsStill;
    // The picture of the theme that gave way, over the new one: whole until that is all there, its
    // components laid out too and their scripts run, then fading out.
    if (presenter.Covered()) {
        if (fadeAt >= 0.0) {
            faded += std::clamp(shownAt - fadeAt, 0.0, kFadeStepMost);
            fadeAt = shownAt;
        } else if ((ready && !(withComponents && (layer.Unseen(drawnInstances) || fronts->Starting(drawnInstances)))) ||
                   shownAt - turnedAt >= kTurnWholeSeconds) {
            fadeAt = shownAt;
        }
        const float k = std::clamp((float)(faded / kFadeSeconds), 0.0f, 1.0f);
        presenter.Cover(1.0f - k * k * (3.0f - 2.0f * k));
        fresh = true;
        const double at = PreciseSeconds();
        if (coverDrawnAt > 0.0) coverGap = std::max(coverGap, at - coverDrawnAt);
        coverDrawnAt = at;
        if (!presenter.Covered())
            ALOG(L"rotation: the picture before had faded out %.0f ms after the theme came up, the longest gap between two frames %.1f ms",
                 (at - turnedAt) * 1000.0, coverGap * 1000.0);
    } else if (!parting.empty()) {
        Beat();
        parting.pop_back();
    }
    const double wall = PreciseSeconds();
    fresh = componentGate.Due(componentRate, shownAt, componentRate != animelogon::kFpsStill) || fresh || changed;
    if (fresh) {
        componentGate.Drawn(componentRate, shownAt);
        drawnAt = wall;
        // The frames and draws the log counts are those before a wake, whose transition is
        // drawn at the display's rate.
        if (!g_overlay.woke) {
            ++drawsBeforeWake;
            if (firstDraw < 0) firstDraw = wall;
            lastDraw = wall;
        }
        if (firstFresh && !g_overlay.woke) {
            ++shownFrames;
            if (firstT < 0) firstT = t;
            lastT = t;
        }
        if (presenter.Render(pictures, 0.0f, opacity)) {
            rendered(pictures);
            if (returning) {
                const double at = PreciseSeconds();
                ++returnFrames;
                if (returnDrawnAt > 0.0) returnGap = std::max(returnGap, at - returnDrawnAt);
                returnDrawnAt = at;
            }
            // Frames drawn while the screen is being handed to a plugin's engine are no part
            // of a transition.
            if (g_overlay.woke && !g_overlay.holdFade) {
                const double at = PreciseSeconds();
                ++wakeFrames;
                if (wakeK != wakeDrawnK) ++wakeSteps;
                if (wakeDrawnAt > 0.0) wakeGap = std::max(wakeGap, at - wakeDrawnAt);
                wakeDrawnK = wakeK;
                wakeDrawnAt = at;
            }
        } else if (presenter.DeviceLost()) {
            if (staticAfterReset()) return Flow::Next;
            ALOG(L"overlay: the graphics device was lost -- exiting so a fresh one starts");
            end = LiveEnd::Leave;
            return Flow::Stop;
        }
    }
    return Flow::Go;
}

// Twice a second: whether the logon screen is gone, the service is stopping, or Windows is going down.
Appearance::Flow Appearance::WatchLogon(ULONGLONG now) {
    // Leave when the logon screen does (real mode), after three readings.
    if (!opt.windowed && now - lastExitCheck > 500) {
        lastExitCheck = now;
        placeComponents();
        const screen::Session s = screen::ReadSession(g_overlay.session);
        const bool stillLogon = s.console && (!s.signedIn || s.locked);
        if (!screen::InputDesktopIsSecure() && !stillLogon) {
            if (++awayTicks >= 3) {
                ALOG(L"overlay: the logon screen is gone");
                end = LiveEnd::LogonGone;
                return Flow::Stop;
            }
        } else {
            awayTicks = 0;
        }
        if (events::IsSet(events::kStop) || animelogon::machine::Paused()) {
            g_overlay.leaving = true;
            end = LiveEnd::Leave;
            return Flow::Stop;
        }
        // A restart from a live lock or logon screen -- Windows Update's overnight restart, or
        // "Update and restart" from the power button -- keeps this desktop and this session,
        // so nothing above sees the screen go. Dismissed rather than left: the process stays,
        // so the launcher has nothing to replace.
        if (GoingDown()) {
            ALOG(L"overlay: Windows is shutting down or restarting -- off the screen");
            end = LiveEnd::Dismissed;
            return Flow::Stop;
        }
        if (g_overlay.hadUser && s.console && !s.signedIn) {
            ALOG(L"overlay: this session's user was signed out in place (a shutdown or restart) -- off the screen");
            end = LiveEnd::Dismissed;
            return Flow::Stop;
        }
        // Two readings a second apart, so a passing state never takes the video away.
        notLogonTicks = s.AtLogonStage() ? 0 : notLogonTicks + 1;
        if (notLogonTicks >= 2) {
            ALOG(L"overlay: the session left its logon screen (state %d) -- off the screen", s.state);
            end = LiveEnd::Dismissed;
            return Flow::Stop;
        }
    }
    return Flow::Go;
}

// The displays changing under the screen: seen, waited out, and the screen laid out again for them.
Appearance::Flow Appearance::TendLayout(ULONGLONG now, double t) {
    // The windows were laid out for displays that are no longer there.
    if (g_overlay.displaysChanged && emergency && !g_overlay.woke && !opt.windowed) {
        if (!staticAfterReset()) { end = LiveEnd::Leave; return Flow::Stop; }
        return Flow::Next;
    }
    // A change is seen by WM_DISPLAYCHANGE or, since some post none, by comparing the layout
    // every half second; it is acted on once the displays have held still for a moment.
    if (!emergency && !g_overlay.woke && !opt.windowed) {
        if (now - lastLayoutCheck >= kLayoutCheckMs) {
            lastLayoutCheck = now;
            // No display at all is waited out as it is (see relayOut); the displays coming back
            // as they were only need the windows put back where they were.
            const std::vector<RECT> layoutNow = displaylayout::Current();
            if (layoutNow.empty()) {
                displaysGone = true;
            } else if (!displaylayout::Same(layoutNow, madeFor)) {
                // A layout the windows were not made for is a change -- but not again once the
                // screen waits to be laid out for it. Taken for one at every look, it would put
                // the waiting off for as long as turns of this loop came half a second apart (an
                // engine that stops drawing when the displays change).
                if (!relayoutAt || !displaylayout::Same(layoutNow, layoutSeen)) g_overlay.displaysChanged = true;
            } else if (displaysGone) {
                displaysGone = false;
                ALOG(L"overlay: the displays are back as they were -- the windows are put back over them");
                presenter.PutBack();
            }
            layoutSeen = layoutNow;
        }
        if (g_overlay.displaysChanged) {
            g_overlay.displaysChanged = false;
            if (!relayoutAt) {
                ALOG(L"overlay: the displays are changing -- the screen stays covered");
                changingSince = now;
            }
            relayoutAt = std::min(now + kSettleMs, changingSince + kSettleAtMostMs);
        }
    }
    if (relayoutAt && now >= relayoutAt && !emergency && !g_overlay.woke && !opt.windowed) {
        relayoutAt = 0;
        // Covering the new layout passes the same gate as going live: a display change can come
        // in the middle of a shutdown (drivers unloading). No display at all is waited out.
        if (GetSystemMetrics(SM_CMONITORS) > 0 && !LogonScreenNow()) {
            ALOG(L"overlay: the displays changed, and this is no longer a screen to cover -- off the screen");
            end = LiveEnd::Dismissed;
            return Flow::Stop;
        }
        // A scene's renderer, a plugin's engine and a web wallpaper can only be laid out again
        // from the start, which takes the screen down for a moment. When the displays are the
        // ones the screen was laid out for -- they went away and came back -- they keep going.
        const std::vector<RECT> layoutNow = displaylayout::Current();
        const bool asBefore = !layoutNow.empty() && displaylayout::Same(layoutNow, madeFor);
        if (asBefore) displaysGone = false;
        const bool keep = asBefore && anyScene(plan);
        if (!keep) letComingGo(L"the displays changed");
        const Relaid relaid = keep ? Relaid::Done : relayOut(t);
        if (keep) {
            ALOG(L"overlay: the displays changed and are back as they were -- the wallpaper keeps going, the windows are put back over them");
            presenter.PutBack();
        } else if (relaid == Relaid::NoDisplays) {
            displaysGone = true;
            ALOG(L"overlay: the displays changed and none is attached now -- the screen stays as it is until one is");
        } else if (relaid == Relaid::DeviceLost) {
            ALOG(L"overlay: the graphics device was lost laying the screen out again -- exiting so a fresh one starts");
            end = LiveEnd::Leave;
            return Flow::Stop;
        } else if (relaid == Relaid::Fallback) {
            ALOG(L"overlay: the displays changed -- laying the screen out again from the start");
            g_overlay.rebuildForDisplays = true;
            end = LiveEnd::Rebuild;
            return Flow::Stop;
        }
    }
    return Flow::Go;
}

}  // namespace overlay
