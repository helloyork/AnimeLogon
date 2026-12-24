// Another time period's theme on a live screen (overlaylive.h): seeing that a period of the rotation has
// begun or ended, making its theme ready off the main thread (Coming), and turning to it once that is in
// nobody's way (lockedturn.h).

#include "overlaylive.h"

#include <algorithm>

#include "animelogon/log.h"
#include "animelogon/paths.h"

#include "lockedturn.h"
#include "screen.h"

namespace overlay {

// Whether another period's theme is due: cheap enough for the frame loop, no theme being read.
bool Appearance::periodDue(animelogon::rotation::State *then) {
    if (!rotated) {
        rotated.emplace();
        animelogon::rotation::Load(&*rotated);
    }
    if (const parkedplan::Stamp stamp = parkedplan::StampOf(animelogon::paths::SettingsPath()); stamp != listedFor) {
        listed = animelogon::LoadSettings(false);
        listedFor = stamp;
    }
    *then = *rotated;
    bool moved = false;
    return animelogon::rotation::TurnPeriod(listed, animelogon::rotation::Playable(listed, [](const std::wstring &) { return true; }),
                                            animelogon::rotation::ClockNow(), then, &moved, [](size_t) { return (size_t)0; });
}

bool Appearance::mayTurn(const std::set<std::wstring> &themes) {
    lockedturn::Input in;
    const screen::Session s = screen::ReadSession(g_overlay.session);
    in.locked = opt.windowed || (s.console && s.signedIn && s.locked);
    in.woke = g_overlay.woke;
    in.busy = relayoutAt || displaysGone || g_overlay.displaysChanged || GoingDown() || g_momentStills.Busy() || plugins.TakingStill() ||
              RecordingTurn() || presenter.Covered() || !parting.empty();
    in.lit = g_overlay.displayOn;
    LASTINPUTINFO li{sizeof(li), 0};
    in.idleMs = GetLastInputInfo(&li) ? GetTickCount() - li.dwTime : 0;
    in.upMs = GetTickCount64() - start;
    in.holding = g_press.Holding() || webs.Holding();
    in.waiting = calls->Waiting();
    for (const std::wstring &theme : themes)
        if (const auto it = g_touched.find(theme); it != g_touched.end()) {
            const uint64_t ago = GetTickCount64() - it->second;
            in.touchedMs = in.touchedMs ? std::min(*in.touchedMs, ago) : ago;
        }
    return lockedturn::May(in);
}

void Appearance::letComingGo(const wchar_t *why) {
    if (!coming) return;
    ALOG(L"rotation: the theme made ready for this screen is let go of -- %s", why);
    Beat();
    coming.reset();
    if (!comingTargets.empty()) requestImages();
    comingTargets.clear();
    comingReadyAt = 0;
}

// Whether every picture the new targets draw has been read, or cannot be.
bool Appearance::imagesSettled() {
    const auto reading = [&](const std::wstring &id) { return presenter.ImageStatus(id) == Presenter::ImageState::Reading; };
    for (const Presenter::Target &x : comingTargets) {
        const plan::Wallpaper &w = x.wallpaper;
        const bool still = w.source == plan::Source::Image || w.source == plan::Source::Scene || w.source == plan::Source::Plugin ||
                           w.source == plan::Source::Web;
        if (still && !presenter.HasStillParts(w) && reading(w.path)) return false;
        if (w.source == plan::Source::Image && !w.hdrPath.empty() && presenter.MayShowHdr(comingTargets) && reading(w.hdrPath)) return false;
        for (const plan::Layer &l : w.layers)
            if (!l.shape.empty() && reading(l.shape)) return false;
        if (w.hasStillParts && std::any_of(w.stillParts.begin(), w.stillParts.end(), reading)) return false;
        if (w.Covering() && w.hasStillCover && std::any_of(w.stillCovers.begin(), w.stillCovers.end(), reading)) return false;
    }
    return true;
}

// The music plays on when the new theme has the same.
bool Appearance::sameMusic(const plan::Music &a, const plan::Wallpaper &wa, const plan::Music &b, const plan::Wallpaper &wb) {
    if (!a.Plays() || !b.Plays()) return a.Plays() == b.Plays();
    if (a.soundTrack != b.soundTrack || a.volume != b.volume) return false;
    return a.soundTrack ? wa.id == wb.id && wa.values == wb.values : a.tracks == b.tracks && a.crossfade == b.crossfade;
}

// `coming` comes in, `t` on the videos' clock. With the display lit, the pictures it replaces are kept
// first, as they are at this moment, to fade out over it.
void Appearance::turnTo(double t, bool lit) {
    const ULONGLONG began = GetTickCount64();
    // A scene's file and a plug-in's engine are read and checked here, as they are when a screen is
    // prepared, and are given as long: hundreds of megabytes of them may come from a slow disk.
    Watch(watchdog::kPrepareMs, L"turning to another theme");
    const std::shared_ptr<Coming> next = std::move(coming);
    coming.reset();
    comingTargets.clear();
    comingReadyAt = 0;
    plan::Plan &after = next->plan;
    std::vector<char> changes(targets.size(), 0);
    for (size_t i : next->changes) changes[i] = 1;
    // The primary display's theme says which displays the components are on, the others' included.
    const bool moves = after.componentDisplays != plan.componentDisplays;
    // Found already, the password box is where it was.
    const bool placed = componentsPlaced && !moves;
    if (lit) {
        std::vector<size_t> which;
        for (size_t i = 0; i < targets.size(); ++i)
            if (changes[i] || moves) which.push_back(i);
        bool ready = true, changed = false;
        const std::vector<Presenter::Picture> pictures = compose(t, &ready, &changed, nullptr, true);
        if (!presenter.Hold(which, pictures)) ALOG(L"rotation: the picture before could not be kept -- it gives way with a cut");
        turnedAt = PreciseSeconds();
        fadeAt = -1.0;
        faded = 0.0;
        coverDrawnAt = turnedAt;
        coverGap = 0.0;
    }
    for (const std::wstring &p : after.problems) ALOG(L"theme: %s", p.c_str());
    for (size_t i : next->changes) ALOG(L"theme: %s", plan::Describe(after.displays[i]).c_str());

    const std::set<std::wstring> replaced = plan::Replaced(plan, after);
    const plan::Music musicBefore = plan.music;
    const plan::Wallpaper firstBefore = plan.displays.front().wallpaper;
    std::vector<Presenter::Target> nextTargets;
    for (size_t i = 0; i < targets.size(); ++i) {
        plan::Display &d = after.displays[i];
        const bool shows = placed ? presenter.TakesComponents(i) : d.showComponents;
        if (!changes[i]) d = std::move(plan.displays[i]);
        d.showComponents = shows;
        nextTargets.push_back(changes[i] ? targetOf(d) : targets[i]);
        nextTargets.back().showComponents = shows;
    }
    plan = std::move(after);
    targets = std::move(nextTargets);
    shown.clear();
    for (const plan::Display &d : plan.displays) shown.push_back(&d);
    for (size_t i = 0; i < targets.size(); ++i)
        if (changes[i]) {
            held[i] = VideoPlayer::Frame{};
            drawn[i] = Kind::Black;
        }
    presenter.SetTargets(targets);

    // The wallpapers: each new one begins at its own beginning, each still shown goes on.
    for (auto &[id, player] : next->videos) {
        // One that failed earlier on this screen has been opened again since, and is given another chance.
        unplayable.erase(id);
        if (players.emplace(id, player).second) playsFrom[id] = t;
    }
    unplayable.insert(next->unplayable.begin(), next->unplayable.end());
    // An HDR video video.exe is still opening goes on being opened while a display shows it; one that no
    // display shows any longer is closed with the videos that went.
    for (auto it = arriving.begin(); it != arriving.end();) {
        const bool used = std::any_of(targets.begin(), targets.end(), [&](const Presenter::Target &x) {
            return x.wallpaper.id == it->first && x.wallpaper.source == plan::Source::Video;
        });
        if (used && !players.count(it->first)) {
            ++it;
            continue;
        }
        parting.push_back(std::move(it->second));
        it = arriving.erase(it);
    }
    scenes.Turn(presenter, plan, t);
    Beat();
    webs.Turn(plan);
    Beat();
    for (auto it = players.begin(); it != players.end();) {
        const bool used = std::any_of(targets.begin(), targets.end(), [&](const Presenter::Target &x) {
            return x.wallpaper.id == it->first && HasVideo(x.wallpaper) &&
                   !(x.wallpaper.source == plan::Source::Scene && scenes.Static(it->first));
        });
        if (used) {
            ++it;
            continue;
        }
        // Closing one waits for its decoder: once the fade is over.
        parting.push_back(std::move(it->second));
        playsFrom.erase(it->first);
        it = players.erase(it);
    }
    replaceUnplayable();
    requestImages();
    if (!opt.windowed) {
        if (std::any_of(targets.begin(), targets.end(), [](const auto &x) { return x.wallpaper.source == plan::Source::Plugin; }))
            audio.ExpectEngineSounds();
        plugins.Turn(plan, presenter.device(), presenter.primary(), engineRate(), plan.render.quality, settings.audio.device);
        g_pluginStills.Shown(plan);
    }
    Beat();

    // The components: those of the theme that went are over, those that came start, and all are in at
    // once, the fade being their way in.
    retireComponents(replaced);
    setUpComponents();
    componentsFading = withComponents;
    entranceHeld = false;
    if (!placed) {
        componentsStart();
        placeComponents();
    }
    lookAtWallpapers();
    if (!webs.Empty() && mediaGiven) feed->ReadPictures(true, false);
    if (withComponents || !webs.Empty() || scenesFollow) {
        if (feed->Poll(&snapshot) && withComponents) fronts->Data(snapshot);
        if (withComponents) layer.SetData(snapshot);
        if (!webs.Empty()) giveMedia();
    }
    Beat();

    // The sound.
    scenesListen = scenes.Listens();
    if (scenesListen && !listening) {
        listening = true;
        capture.Start(listenTo);
        ALOG(L"scene: a scene follows the sound, so the output device is listened to");
    }
    listenLookAt = GetTickCount64() + kListenOnMs;
    if (!opt.windowed && !sameMusic(musicBefore, firstBefore, plan.music, targets.front().wallpaper)) {
        audio.FadeOut(kFadeSeconds);
        track.clear();
        soundWaits = false;
        musicDue = plan.music.Plays();
    }

    // What somebody did on a theme that is gone went with it.
    for (auto it = g_touched.begin(); it != g_touched.end();) {
        const bool there = std::any_of(plan.displays.begin(), plan.displays.end(), [&](const plan::Display &d) { return d.themeId == it->first; });
        it = there ? std::next(it) : g_touched.erase(it);
    }
    if (!opt.windowed) {
        g_otherDisplays.Prepare(plan, next->others, WakeSeconds(plan));
        g_momentStills.Keep(plan);
    }
    rotated = next->state;
    RecordTurn(next->state, ShownBy(plan), !opt.windowed);
    ALOG(L"rotation: another time period's theme took its place on %zu of %zu display(s) in %llu ms, %s", next->changes.size(),
         targets.size(), GetTickCount64() - began, lit ? L"fading in" : L"in the dark");
    Watch(watchdog::kLiveMs, L"showing the screen");
}

// Once a turn of the frame loop, after its picture was drawn.
void Appearance::tendTurn(ULONGLONG now, double t) {
    if (!turns || now < turnLookAt) return;
    if (!coming) {
        turnLookAt = now + kTurnCheckMs;
        animelogon::rotation::State then;
        if (!periodDue(&then)) return;
        std::set<std::wstring> themes = givingWay;
        if (themes.empty() && std::all_of(plan.displays.begin(), plan.displays.end(),
                                          [&](const plan::Display &d) { return d.themeId == plan.displays.front().themeId; }))
            themes.insert(plan.displays.front().themeId);
        if (!mayTurn(themes)) return;
        auto c = std::make_shared<Coming>();
        for (const plan::Display &d : plan.displays) c->on.push_back({d.monitorKey, d.themeId, d.rect, d.canvas});
        for (const auto &[id, player] : players) c->playing.insert(id);
        // One video.exe is still opening is not opened a second time for the coming theme.
        for (const auto &[id, player] : arriving) c->playing.insert(id);
        c->windowed = opt.windowed;
        c->device = presenter.device();
        c->manager = presenter.videoManager();
        if (!StartMaking(c)) {
            turnLookAt = now + kTurnAgainMs;
            return;
        }
        coming = std::move(c);
        turnLookAt = 0;
        ALOG(L"rotation: time period %d is in force now, %d before -- its theme is made ready for this screen", then.period, rotated->period);
        return;
    }
    if (!coming->made.load()) return;
    if (!coming->turned) {
        letComingGo(L"none of the themes its time period names is installed");
        turnLookAt = now + kTurnAgainMs;
        return;
    }
    if (!coming->fits) {
        // The screen is laid out for those first.
        letComingGo(L"the displays are others now");
        turnLookAt = now + kTurnCheckMs;
        return;
    }
    if (coming->changes.empty()) {
        // The same theme, or one no display takes from the rotation: only where the rotation is is noted.
        ALOG(L"rotation: time period %d shows what is on the screen already", coming->state.period);
        rotated = coming->state;
        RecordTurn(coming->state, ShownBy(plan), false);
        coming.reset();
        return;
    }
    if (comingTargets.empty()) {
        givingWay.clear();
        for (size_t i : coming->changes) {
            givingWay.insert(plan.displays[i].themeId);
            comingTargets.push_back(targetOf(coming->plan.displays[i]));
        }
        requestImagesOf(comingTargets);
        comingCheckAt = now;
        return;
    }
    if (!imagesSettled()) return;
    if (!comingReadyAt) comingReadyAt = now;
    if (now - comingCheckAt >= kTurnCheckMs) {
        comingCheckAt = now;
        animelogon::rotation::State then;
        if (!periodDue(&then) || then.period != coming->state.period) {
            letComingGo(L"its time period is over");
            return;
        }
    }
    if (!mayTurn(givingWay)) {
        if (now - comingReadyAt > lockedturn::kReadyMs) {
            letComingGo(L"the screen is being used");
            turnLookAt = now + kTurnCheckMs;
        }
        return;
    }
    turnTo(t, g_overlay.displayOn);
    turnLookAt = now + kTurnCheckMs;
}

}  // namespace overlay
