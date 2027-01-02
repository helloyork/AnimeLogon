// One appearance of the lock screen from start to end (overlaylive.h): preparing it, covering the
// screen, starting what is on it, the frame loop, and taking it down; and laying the screen out again
// in place when the displays change under it.

#include "overlaylive.h"

#include <algorithm>
#include <utility>

#include "animelogon/alctext.h"
#include "animelogon/backendhost.h"
#include "animelogon/gpulost.h"
#include "animelogon/hanforms.h"
#include "animelogon/i18n.h"
#include "animelogon/log.h"
#include "animelogon/machine.h"
#include "animelogon/monitors.h"
#include "animelogon/paths.h"
#include "animelogon/resolve.h"
#include "animelogon/zones.h"

#include "clocktext.h"
#include "displaylayout.h"
#include "inputsink.h"
#include "keyhook.h"
#include "screen.h"

namespace overlay {


// One appearance: resolve each display's theme, cover the screen, and show the wallpapers and
// their components until somebody arrives or the screen is handed back. Returns why it ended.
LiveEnd GoLiveOnce(Presenter &presenter, Scenes &scenes, Plugins &plugins, WebWalls &webs, const Options &opt,
                   HINSTANCE instance) {
    Appearance appearance(presenter, scenes, plugins, webs, opt, instance);
    return appearance.Run();
}

Appearance::Appearance(Presenter &presenter, Scenes &scenes, Plugins &plugins, WebWalls &webs, const Options &opt,
                       HINSTANCE instance)
    : presenter(presenter), scenes(scenes), plugins(plugins), webs(webs), opt(opt), instance(instance) {}

// The phases in order. One that cannot go on ends the appearance there; what it made so far is let go of
// with the appearance.
LiveEnd Appearance::Run() {
    if (const std::optional<LiveEnd> ended = Prepare()) return *ended;
    if (const std::optional<LiveEnd> ended = Cover()) return *ended;
    StartComponents();
    StartPlaying();
    FirstFrame();
    FrameLoop();
    Report();
    return TearDown();
}

std::optional<LiveEnd> Appearance::Prepare() {
    // Fresh state for this appearance.
    g_overlay.inputWindow = nullptr;
    g_overlay.woke = false;
    g_overlay.holdFade = false;
    g_overlay.keyhookOn = false;
    g_overlay.fadeStart = 0.0;
    g_overlay.returnAsked = false;
    g_overlay.displayOn = true;
    g_overlay.displayOffAt = 0;
    g_overlay.displayOffInput = 0;
    g_overlay.leaving = false;
    g_overlay.displaysChanged = false;
    // What components asked of the wallpaper last time is over: the settings hold again.
    g_overlay.wallpaperLevel = 1.0f;
    g_overlay.wallpaperMute = false;
    g_music.SetLevel(1.0f);
    g_touched.clear();

    // Timed from here: covering the screen, opening the videos and setting up the components may
    // take a while, but a step that never returns -- a decoder that never hands over its first
    // frame -- must not leave the cover over the password box, nor the process stuck so that no
    // later lock shows anything. Untimed again however this returns.
    Watch(watchdog::kPrepareMs, L"preparing the screen");
    ALOG(L"watchdog: timing the preparation of the screen (%llu s without a step ends it)", watchdog::kPrepareMs / 1000);

    // A device lost while parked is replaced by starting a fresh process.
    if (presenter.DeviceLost()) {
        scenes.Begin();
        scenes.FailAll(L"graphics device was reset while preparing this lock (" +
                       animelogon::gpu::RemovedReasonCode(presenter.RemovedReason()) + L")");
        scenes.End();
        ALOG(L"overlay: the graphics device was lost while parked -- exiting so a fresh one starts");
        return LiveEnd::Leave;
    }

    // The screen before may have turned to another theme as it went: rotation.ini is to say so by now.
    if (g_turnRecord && g_turnRecord->saved) WaitForSingleObject(g_turnRecord->saved, 2000);
    // settings.ini holds only ids and enums, never a path, so it is loaded without a trust
    // check. Resolving the themes checks every file they lead to -- theme.xml, wallpaper.ini,
    // the video, the image, component.xml -- before the SYSTEM decoder or reader touches it.
    std::wstring why;
    settings = animelogon::LoadSettings(false, &why);
    if (!why.empty()) ALOG(L"settings: %s -- using defaults", why.c_str());
    // The restart sign-in policy follows the setting from the next logon screen on (settings.h); only
    // here, as SYSTEM on a real one. It writes only on a change, and a value someone else set stays.
    if (!opt.windowed) {
        const bool before = animelogon::machine::RestartSignInApplied();
        const DWORD e = animelogon::machine::ApplyRestartSignIn(settings.restartSignIn);
        if (e != ERROR_SUCCESS)
            ALOG(L"settings: restart_sign_in %s -- the policy could not be changed (%lu)", settings.restartSignIn ? L"on" : L"off", e);
        else if (animelogon::machine::RestartSignInApplied() != before)
            ALOG(L"settings: restart_sign_in %s -- the policy follows it", settings.restartSignIn ? L"on" : L"off");
    }
    // The rotation's lists and periods as the file has them, to see when another period comes into force.
    listed = settings;
    listedFor = parkedplan::StampOf(animelogon::paths::SettingsPath());
    // A theme list that moves after each logon screen counts this one -- noted once the screen is
    // covered, below.
    settings = animelogon::rotation::WithShown(std::move(settings));

    plan = plan::Build(settings, animelogon::EnumerateMonitors(), animelogon::DiskStore());
    // The displays the windows are made for, to notice a change that posts no WM_DISPLAYCHANGE.
    madeFor = displaylayout::Current();
    if (opt.windowed) plan = WindowedPlan(std::move(plan));
    // A cut back is the ordinary cover: there at once.
    returning = std::exchange(g_overlay.returning, false) && WakeSeconds(plan) > 0.0f;
    gone = returning ? 1.0f : 0.0f;
    scenes.Prepare(presenter,plan);
    webs.Prepare(plan);
    // However this returns, no page runs on.
    endWebs.armed = true;
    plugins.Prepare(plan);
    g_pluginStills.Shown(plan);  // its next screen shows another room
    // However this returns, an engine that did not take the screen over does not stay.
    endPlugins.armed = true;
    {
        // Which frame rate cap applies (render_fps, render_fps_battery, render_fps_saver) is read
        // once as the lock starts.
        const animelogon::data::Battery battery = animelogon::data::ReadBattery();
        scenes.Power(battery.state == animelogon::data::BatteryState::Discharging, battery.saver);
        webs.Power(battery.state == animelogon::data::BatteryState::Discharging, battery.saver);
    }
    for (const std::wstring &p : plan.problems) ALOG(L"theme: %s", p.c_str());
    for (const plan::Display &d : plan.displays) ALOG(L"theme: %s", plan::Describe(d).c_str());
    if (!plan.music.Plays()) ALOG(L"theme: no background music");
    else if (plan.music.soundTrack) ALOG(L"theme: background music the wallpaper's sound track at %g", plan.music.volume);
    else if (plan.music.tracks.size() == 1)
        ALOG(L"theme: background music %s at %g", plan.music.tracks.front().path.c_str(), plan.music.volume);
    else
        ALOG(L"theme: background music %zu files drawn at random at %g", plan.music.tracks.size(), plan.music.volume);
    return std::nullopt;
}

std::optional<LiveEnd> Appearance::Cover() {
    targetPlan();
    requestImages();

    // The screen is covered first, so that Windows' credential screen is never seen. A
    // wallpaper that is ready at once -- an image already read, the built-in one, black -- is
    // the cover itself. Otherwise the baked still is: the picture Windows is already showing,
    // which the wallpaper replaces when it is ready. Without a still, nothing is shown until
    // there is a wallpaper to show.
    bool allReady = !targets.empty();
    for (const auto &target : targets)
        if (target.wallpaper.source == plan::Source::Scene || target.wallpaper.source == plan::Source::Plugin ||
            target.wallpaper.source == plan::Source::Web)
        if (!presenter.HasStillParts(target.wallpaper)) presenter.LoadImageNow(target.wallpaper.path, target.wallpaper.path, target.wallpaper.coverGain, target.wallpaper.coverOffset);
    for (const Presenter::Target &t : targets) {
        const plan::Source s = t.wallpaper.source;
        allReady = allReady && s != plan::Source::Video &&
                   (s != plan::Source::Image ||
                    presenter.WallpaperStatus(t.wallpaper) == Presenter::ImageState::Ready);
    }
    withStill = !opt.windowed && !targets.empty() && !allReady && LoadStill(presenter);
    // Coming back, there is no hurry to hide the password screen, which has been in view: the windows stay
    // hidden until there is the wallpaper to come in with.
    coverFirst = !returning && !opt.windowed && !targets.empty() && (allReady || withStill);
    if (!coverFirst) {
        openPlayers();
        // A display whose video cannot be opened gets the built-in wallpaper.
        if (!opt.windowed) replaceUnplayable();
    }
    if (presenter.DeviceLost()) {
        ALOG(L"overlay: the graphics device was lost -- exiting so a fresh one starts");
        return LiveEnd::Leave;
    }
    if (targets.empty()) {
        ALOG(L"overlay: no displays to cover -- parked until one comes back");
        return LiveEnd::NoDisplays;
    }

    if (!presenter.CreateWindows(targets, kWindowClass, instance)) {
        ALOG(L"overlay: could not create the windows");
        return LiveEnd::Leave;
    }
    g_overlay.inputWindow = presenter.primary();

    held = std::vector<VideoPlayer::Frame>(targets.size());
    drawn = std::vector<Kind>(targets.size(), Kind::Black);

    if (coverFirst) {
        bool ready = true, changed = false;
        const std::vector<Presenter::Picture> pictures = compose(0.0, &ready, &changed, nullptr);
        presenter.Render(pictures, 0.0f, 1.0f);
        rendered(pictures);
        plugins.ComeBackOver(true);
        presenter.Show();
        ALOG(L"cover: %s is up, %llu ms after the logon screen", withStill ? L"the sign-in background" : L"the wallpaper",
             GetTickCount64() - g_overlay.seenAt);
    }
    // Without raw input nothing could wake the screen, so it is never covered. Raw input and the
    // keyboard hook go in as soon as the screen is covered, before the engines and components start
    // (which can take a few hundred milliseconds): a key pressed meanwhile wakes the screen instead
    // of reaching the password box beneath it unseen.
    Beat();
    if (!inputsink::Register(g_overlay.inputWindow)) {
        ALOG(L"overlay: raw input could not be registered (%lu) -- leaving the screen to Windows", GetLastError());
        presenter.DestroyWindows();
        g_overlay.inputWindow = nullptr;
        return LiveEnd::Dismissed;
    }
    g_overlay.intent.Prime(wake::CaptureKeys(), GetTickCount());
    if (!RegisterHotKey(g_overlay.inputWindow, kRescueHotkeyId, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, VK_F11))
        ALOG(L"overlay: the rescue hotkey could not be registered (%lu)", GetLastError());
    if (!opt.windowed) {
        keyhook::ResetLatch();
        keyhook::State().notify.store(g_overlay.inputWindow);
        keyhook::State().displayOff.store(false);
        keyhook::State().armed.store(true);
        g_overlay.keyhookOn = keyhook::Install();
    }
    // Two notes about this logon screen, each written through to the disk (secure::WriteBytes flushes),
    // which on a busy disk takes long enough to be seen: they wait until the cover is up. Neither
    // changes what this screen shows -- the theme was read above, rotation.ini's time of the last
    // logon screen counts only when the list next moves, and shown.ini is read by the agent once the
    // desktop is reached, for the greeting.
    Beat();
    animelogon::rotation::NoteScreen(settings);
    if (!opt.windowed) NoteShown(ShownBy(plan));
    Beat();
    scenes.Begin();
    replaceUnplayable();
    // A web wallpaper's page starts once the screen is covered with its still, in the language the
    // machine's AnimeLogon speaks.
    {
        const animelogon::i18n::Lang lang = animelogon::i18n::Preferred();
        webs.Begin(presenter.device(),
                   lang == animelogon::i18n::Lang::ZhHans || lang == animelogon::i18n::Lang::ZhHant ? animelogon::web::kChinese
                                                                                                    : animelogon::web::kEnglish,
                   animelogon::web::PageLanguage(lang));
        Beat();
    }
    // A plugin's engine starts once the screen is covered: its first frame can be a while coming, and
    // its still stays up until then. On the ordinary desktop (--windowed) it would draw nothing.
    // Coming back over an engine that has the password screen, it waits: that engine's picture is beneath.
    pluginWaits = returning && plugins.Watching();
    if (!opt.windowed && !pluginWaits) {
        BeginPlugin(false);
        Beat();
    }
    return std::nullopt;
}

// Starts a plugin's engine, or has the one from the password screen leave first (`replaces`).
void Appearance::BeginPlugin(bool replaces) {
    if (replaces) plugins.Replace(presenter.device(), presenter.primary(), engineRate(), plan.render.quality, settings.audio.device);
    else plugins.Begin(presenter.device(), presenter.primary(), engineRate(), plan.render.quality, settings.audio.device);
}

// Raw input, the rescue hotkey, the display's power state and the keyboard hook's word all go
// to the primary window; when the windows are made again they move to the new one. A press
// still queued for the old window is read first, so none is lost in between. Raw input that
// cannot move would leave a screen a click cannot wake: `inputLost`, and the screen is laid out
// again from the start, where raw input that cannot be registered leaves the screen to Windows.
void Appearance::bindInput(HWND window) {
    if (!window || window == g_overlay.inputWindow) return;
    const HWND old = g_overlay.inputWindow;
    if (inputsink::Drain(old, g_overlay.intent, RouteRaw)) Wake(L"a press seen by raw input");
    UnregisterHotKey(old, kRescueHotkeyId);
    if (power) UnregisterPowerSettingNotification(power);
    g_overlay.inputWindow = window;
    if (!inputsink::Register(window)) {
        ALOG(L"overlay: raw input could not be moved to the new window (%lu)", GetLastError());
        inputLost = true;
    }
    if (!RegisterHotKey(window, kRescueHotkeyId, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, VK_F11))
        ALOG(L"overlay: the rescue hotkey could not be moved to the new window (%lu)", GetLastError());
    keyhook::State().notify.store(window);
    power = RegisterPowerSettingNotification(window, &kConsoleDisplayState, DEVICE_NOTIFY_WINDOW_HANDLE);
}

void Appearance::StartComponents() {
    feed.emplace(g_overlay.session, settings.media);
    feed->SetMediaControl(&mediaControl);
    // What plays, for a web wallpaper's media listeners (web::Playing): while the settings' Media
    // switch is on and someone is signed in -- the boot screen has nobody, and gives none -- with the
    // cover of what plays.
    mediaGiven = settings.media && [] (DWORD session) {
        HANDLE token = nullptr;
        if (!WTSQueryUserToken(session, &token)) return false;
        CloseHandle(token);
        return true;
    }(g_overlay.session);
    if (!webs.Empty() && mediaGiven) feed->ReadPictures(true, false);
    // The components' backends, run by the service while the screen is up.
    calls.emplace();
    format = clocktext::UserFormat();
    // Where the clock's language writes no Han characters, the components' Han characters are drawn in
    // the forms of the signed-in person's own Chinese, Japanese or Korean language (hanforms.h).
    animelogon::han::Use(clocktext::HanLanguage());
    // Their frontend scripts, run here in the sandbox while the screen is up (fronthost.h). What they
    // keep is written only on the logon screen, as SYSTEM, never from the ordinary desktop. They read
    // the lock screen's language, the clock's, as Locale.
    animelogon::front::Screen::Options frontOptions;
    frontOptions.locale = animelogon::alc::LocaleValue(
        animelogon::alc::LocaleOf(animelogon::FormatFor(format, settings.clock.locale), settings.clock), nullptr);
    frontOptions.clockFormat = animelogon::zones::ClockValue(animelogon::FormatFor(format, settings.clock.locale), settings.clock);
    frontOptions.keep = !opt.windowed;
    if (!opt.windowed) frontOptions.health = animelogon::paths::DataDir() + L"\\frontend-health.ini";
    frontOptions.log = [](const std::wstring &component, const std::wstring &line, bool notable) {
        if (notable) ALOG(L"frontends: %s -- %s", component.c_str(), line.c_str());
        const std::wstring logs = animelogon::paths::LogDir() + L"\\frontends";
        if (animelogon::paths::CreateDirectories(logs)) animelogon::backend::AppendLog(logs + L"\\" + component + L".log", line);
    };
    fronts.emplace(frontOptions);
    Beat();
    setUpComponents();
    pressScope.armed = true;
    webInput.armed = true;
    webs.SetInput(settings.componentInput);
    if (settings.componentInput) g_webs = &webs;
    lookAtWallpapers();
    if ((withComponents || !webs.Empty() || scenesFollow) && feed->Poll(&snapshot)) {
        if (withComponents) layer.SetData(snapshot);
    }
    if (!webs.Empty()) giveMedia();
    if (withComponents) {
        presenter.SetComponentOpacity(0.0f);
        ALOG(L"components: %zu instance(s) set up", layer.size());
    }
    componentsStart();
    placeComponents();
}

void Appearance::StartPlaying() {
    power =
        RegisterPowerSettingNotification(g_overlay.inputWindow, &kConsoleDisplayState, DEVICE_NOTIFY_WINDOW_HANDLE);

    if (coverFirst) {
        openPlayers();
        replaceUnplayable();
    }
    Beat();

    // The audio configuration is global (the audio system's own); what plays is the primary
    // display's theme's background music (plan.h Music): its wallpaper's sound track, in step with
    // the video, or a music file in its own time. Music still playing from before -- the displays
    // changed and the screen is laid out again -- goes on as it is.
    musicOn = audio.Playing();
    if (!musicOn) {
        // A plugin's engine plays its own sound, which gives way to other programs' as the music does.
        bool engineSounds = false;
        for (const auto &target : targets) engineSounds = engineSounds || target.wallpaper.source == plan::Source::Plugin;
        audio.Open(settings.audio, engineSounds);
        track.clear();
    }
    g_musicToDesktop = false;

    // A spectrum listens to the output device while the screen is up, and is drawn every frame
    // while its bands move (animelogon/audiocapture.h). It listens where the music plays: the output
    // chosen in the settings while it is there, else the signed-in person's.
    // A scene that follows the sound (audio.*) hears the same, as four smoothed measures.
    scenesListen = scenes.Listens();
    // The components' spectra and a web wallpaper's page ask to hear what plays later, in the frame
    // loop (below).
    listening = scenesListen;
    if (scenesListen) ALOG(L"scene: a scene follows the sound, so the output device is listened to");
    // The output device chosen in the settings while it is there, else the signed-in person's.
    listenTo = [chosen = settings.audio.device] { return AudioSystem::ListeningDevice(chosen); };
    if (listening) capture.Start(listenTo);
    refresh = RefreshSeconds();
    Beat();
    if (!opt.windowed && !done) AudioSystem::RememberConsoleDefault();
    if (!opt.windowed && !done && !musicOn) startMusic(0.0);
    if (presenter.DeviceLost() && !staticAfterReset()) {
        ALOG(L"overlay: the graphics device was lost -- exiting so a fresh one starts");
        done = true;
    }
}

void Appearance::FirstFrame() {
    // Until every display has its wallpaper -- a video's first frame, an image read -- the still
    // stays up (or, without one, the windows stay hidden), so the change from Windows'
    // background -- that same picture, baked -- to the wallpaper is not a change at all. An HDR video
    // video.exe has not opened by the end of the wait comes in later, in the frame loop, over its own still.
    for (const ULONGLONG until = GetTickCount64() + kFirstFrameWaitMs; !done && !emergency;) {
        Beat();
        tendArriving(0.0);
        if (!replaceFailed()) {
            if (staticAfterReset()) break;
            ALOG(L"overlay: the graphics device was lost -- exiting so a fresh one starts");
            done = true;
            break;
        }
        bool ready = true, changed = false;
        scenes.Tick(sceneInputsAt(0),true,(float)(1/refresh),animelogon::kFpsDisplay);
        plugins.Tick(true, true);
        webs.Tick(true, animelogon::kFpsDisplay);
        const std::vector<Presenter::Picture> pictures = compose(0.0, &ready, &changed, nullptr);
        if (ready || GetTickCount64() >= until) {
            const wayout::Look look = wayout::At(plan.wake, gone);
            presenter.SetLeave(look.scale, look.rise);
            if (!presenter.Render(pictures, 0.0f, look.opacity) && presenter.DeviceLost() && !staticAfterReset()) done = true;
            rendered(pictures);
            break;
        }
        Sleep(5);
    }
    Beat();
    if (!done) {
        plugins.ComeBackOver(true);
        if (!emergency) presenter.Show();
        Watch(watchdog::kLiveMs, L"showing the screen");
        ALOG(L"overlay: live on %zu display(s), %llu ms after the logon screen; the watchdog allows the frame loop %llu s",
             targets.size(), GetTickCount64() - g_overlay.seenAt, watchdog::kLiveMs / 1000);
    }
    if (!done && !opt.windowed && !returning) {
        g_otherDisplays.Prepare(plan, settings.otherDisplays, WakeSeconds(plan));
        g_momentStills.Keep(plan);
    }
}

void Appearance::FrameLoop() {
    // --- frame loop --------------------------------------------------------------------
    timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    start = GetTickCount64();
    returnStart = PreciseSeconds();
    entranceStart = PreciseSeconds();  // what the components' entrances count from
    entranceHeld = withComponents && plugins.FirstFrameDue();
    componentsFading = withComponents;
    clockStart = screen::AwakeSeconds();
    layoutSeen = madeFor;
    turns = !opt.windowed || !opt.sandbox.empty();  // a development run writes only in a sandbox

    while (!done)
        if (Turn() == Flow::Stop) break;
}

void Appearance::Report() {
    if (shownFrames > 1 && lastT > firstT) {
        const auto it = players.find(targets.front().wallpaper.id);
        const double videoFps = it != players.end() ? 1.0 / it->second->frameSeconds() : 0.0;
        ALOG(L"overlay: %d frames in %.1f s of video before the wake, %.1f fps shown of %.1f under the wallpaper's cap %s; the compositor runs at %.1f Hz",
             shownFrames, lastT - firstT, (shownFrames - 1) / (lastT - firstT), videoFps,
             animelogon::RenderFpsText(capNow).c_str(), presenter.CompositionRate());
    }
    if (drawsBeforeWake > 1 && lastDraw > firstDraw)
        ALOG(L"overlay: the screen was drawn %d times in %.1f s before the wake, %.1f a second", drawsBeforeWake,
             lastDraw - firstDraw, (drawsBeforeWake - 1) / (lastDraw - firstDraw));
    if (wakeFrames > 1)
        ALOG(L"wake: %s over %.2f s -- %d frames drawn, %d of them moved it on, longest gap %.1f ms",
             animelogon::ToString(plan.wake), WakeSeconds(plan), wakeFrames, wakeSteps, wakeGap * 1000.0);
}

LiveEnd Appearance::TearDown() {
    // --- tear the appearance down ------------------------------------------------------
    scenes.End();
    webs.End();
    presenter.Hide();
    // After the windows: an engine that took the screen over is beneath them, and is kept.
    plugins.End(end == LiveEnd::LogonGone);
    // Still timed from here to the end: a step that never returns would leave this process alive
    // and parked nowhere, so that no later lock showed anything.
    Watch(watchdog::kLiveMs, L"taking the screen down");
    // Somebody waved the screen away: the launcher is told, for "Switch user" (overlayexit.h).
    if (g_overlay.woke) PublishDismissed(true);
    if (power) UnregisterPowerSettingNotification(power);
    if (g_overlay.keyhookOn) {
        keyhook::Uninstall();
        ALOG(L"keyhook: %ld key event(s) withheld this time", keyhook::State().withheld.exchange(0));
    }
    UnregisterHotKey(g_overlay.inputWindow, kRescueHotkeyId);
    inputsink::Unregister();
    capture.Stop();
    // The music plays on after a wake, through the sign-in screen, until the desktop is reached
    // (TendMusic), and while the screen is laid out again; otherwise it fades out with the screen.
    // Not music the frame rate's still picture held silent through the wake: the sign-in screen,
    // which resumes what it carries, would sound it there for the first time.
    const bool carried = wokeAway ? capNow != animelogon::kFpsStill : end == LiveEnd::Rebuild;
    if (!opt.windowed && audio.Sounding() && carried) {
        if (wokeAway) {
            g_musicToDesktop = true;
            ALOG(L"audio: the music plays on until the desktop is reached");
        }
    } else {
        audio.FadeOut(0.2f);
        for (int i = 0; i < 12; ++i) {
            audio.Tick(0.0);  // fading out: nothing is waiting to start
            Sleep(16);
        }
        audio.Close();
        track.clear();
    }
    // Closing a video waits for its decoding thread, and a decoder that stopped handing out frames
    // without failing may never let that thread go. The process would then sit here, alive, and
    // the launcher would start no other, so no later lock would show anything. Under the watchdog
    // it ends instead, and the launcher starts a parked overlay in its place.
    Watch(watchdog::kLiveMs, L"closing the videos");
    players.clear();
    arriving.clear();
    parting.clear();
    coming.reset();
    // What the components used -- the volume and brightness control, the machine and media feeds,
    // their front ends and calls -- goes as this returns, joining threads that may be waiting on
    // Windows (WMI, media sessions). Timed until then (Unwatch, above), more loosely.
    Watch(watchdog::kPrepareMs, L"letting go of what the screen used");
    presenter.DestroyWindows();
    g_overlay.inputWindow = nullptr;
    if (timer) CloseHandle(timer);
    return end;
}

// A scene's renderer and a plugin's engine are made for the layout they started with.
bool Appearance::anyScene(const plan::Plan &p) {
    return std::any_of(p.displays.begin(), p.displays.end(), [](const plan::Display &d) {
        return d.wallpaper.source == plan::Source::Scene || d.wallpaper.source == plan::Source::Plugin ||
               d.wallpaper.source == plan::Source::Web;
    });
}

// Lays the screen out again for the displays as they are now, without uncovering it even for a
// frame: the new windows are made, drawn and shown over the old ones, which go only then. The
// keyboard hook stays in, the videos keep playing where they were and the sound track with
// them. `t` is the videos' clock. Fallback when only the long way will do: tearing the
// appearance down and going live afresh, as a layout with a scene wallpaper needs.
Appearance::Relaid Appearance::relayOut(double t) {
    const ULONGLONG began = GetTickCount64();
    Beat();
    std::wstring why;
    // rotation.ini says which theme is up once the turn to it has been written.
    if (g_turnRecord && g_turnRecord->saved) WaitForSingleObject(g_turnRecord->saved, 2000);
    const animelogon::Settings fresh = animelogon::rotation::LoadShown(&why);
    plan::Plan next = plan::Build(fresh, animelogon::EnumerateMonitors(), animelogon::DiskStore());
    // With no display at all the screen stays laid out for the displays it was made for, so
    // that the same displays coming back (a panel that powered down and dropped off its port)
    // are no change at all.
    if (next.displays.empty()) return Relaid::NoDisplays;
    madeFor = displaylayout::Current();
    if (anyScene(plan) || anyScene(next)) return Relaid::Fallback;
    ALOG(L"overlay: the displays changed -- laying the screen out again in place: %zu display(s), %zu before",
         next.displays.size(), targets.size());
    for (const std::wstring &p : next.problems) ALOG(L"theme: %s", p.c_str());
    for (const plan::Display &d : next.displays) ALOG(L"theme: %s", plan::Describe(d).c_str());
    const std::set<std::wstring> replaced = plan::Replaced(plan, next);
    plan = std::move(next);
    targetPlan();
    requestImages();
    // The videos still shown play on, new ones open, the rest close (closing waits for their
    // decoding threads: a beat first).
    openPlayers();
    for (auto it = players.begin(); it != players.end();) {
        const bool used = std::any_of(targets.begin(), targets.end(),
                                      [&](const Presenter::Target &x) { return x.wallpaper.id == it->first; });
        if (used) {
            ++it;
            continue;
        }
        if (it->first == track) {
            audio.FadeOut(0.2f);
            track.clear();
            ALOG(L"overlay: the sound track's wallpaper is on no display now -- its sound fades out");
        }
        Beat();
        playsFrom.erase(it->first);
        it = players.erase(it);
    }
    // Nor is one that was still being opened waited for any longer.
    for (auto it = arriving.begin(); it != arriving.end();) {
        const bool used = std::any_of(targets.begin(), targets.end(),
                                      [&](const Presenter::Target &x) { return x.wallpaper.id == it->first; });
        if (!used) Beat();
        it = used ? std::next(it) : arriving.erase(it);
    }
    held.assign(targets.size(), VideoPlayer::Frame{});
    drawn.assign(targets.size(), Kind::Black);
    // The new windows begin with what each display shows from now on: no still goes on fading out on them.
    stillFades.clear();
    Beat();
    if (!presenter.CreateWindows(targets, kWindowClass, instance, true)) {
        if (presenter.DeviceLost()) return Relaid::DeviceLost;
        ALOG(L"overlay: the windows for the new layout could not be made");
        return Relaid::Fallback;
    }
    replaceUnplayable();
    bindInput(presenter.primary());
    if (inputLost) return Relaid::Fallback;
    retireComponents(replaced);
    setUpComponents();
    // Instances new to this layout come in at once, as those already up did long ago.
    componentsFading = withComponents;
    componentsStart();
    placeComponents();
    bool ready = true, changed = false;
    const std::vector<Presenter::Picture> pictures = compose(t, &ready, &changed, nullptr);
    if (!presenter.Render(pictures, 0.0f, 1.0f) && presenter.DeviceLost()) return Relaid::DeviceLost;
    rendered(pictures);
    presenter.Show();
    // The new windows reach the glass before the old ones go: a couple of the compositor's
    // frames. Anything posted to the old windows meanwhile -- the keyboard hook's wake -- is
    // handled before they are destroyed.
    Sleep((DWORD)std::min(50.0, 2000.0 * refresh) + 1);
    Beat();
    if (!PumpMessages()) PostQuitMessage(0);
    presenter.RetireOld();
    g_otherDisplays.Prepare(plan, fresh.otherDisplays, WakeSeconds(plan));
    g_overlay.displaysChanged = false;
    ALOG(L"overlay: laid out again in place on %zu display(s) in %llu ms -- the screen stayed covered", targets.size(),
         GetTickCount64() - began);
    return Relaid::Done;
}

}  // namespace overlay
