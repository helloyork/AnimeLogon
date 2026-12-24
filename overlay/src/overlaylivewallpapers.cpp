// The wallpapers of a live screen (overlaylive.h): which display shows what, the videos and images they
// are drawn from, each window's picture, the built-in wallpaper when one cannot be shown, the static
// cover after the graphics device is reset, what the scenes and web wallpapers are given, and the
// background music.

#include "overlaylive.h"

#include <algorithm>

#include "animelogon/gpulost.h"
#include "animelogon/log.h"
#include "animelogon/monitors.h"

#include "inputsink.h"
#include "keyhook.h"

namespace overlay {

// Development: the primary display's theme, in a window on the ordinary desktop.
plan::Plan WindowedPlan(plan::Plan plan) {
    if (plan.displays.empty()) return plan;
    plan::Display d = plan.displays.front();
    d.rect = {d.rect.left + 80, d.rect.top + 80, d.rect.left + 80 + 960, d.rect.top + 80 + 540};
    d.canvas = d.rect;
    d.showComponents = true;
    plan.displays = {d};
    return plan;
}

// A video wallpaper loops as its theme says (looping.h); one that two themes show loops as the first
// display's does. A scene's video loops with a cut.
bool HasVideo(const plan::Wallpaper &w) {
    return w.source == plan::Source::Video || (w.source == plan::Source::Scene && !w.videoPath.empty());
}
namespace {

// How long a screen that is up goes on showing an HDR video's still while video.exe has not opened the video
// (Appearance::arriving). Nothing waits meanwhile, so this is only how late the video may still come in: while
// Windows starts, video.exe's sandbox alone can take several seconds to make. Past it something is wrong, and
// this machine's SDR copy of the video plays, where there is one.
constexpr DWORD kHdrArriveMs = 20000;

// In place of an HDR video video.exe cannot play -- `why` -- this machine's SDR copy of it, fallback.mp4, where
// there is one. Failing that, the caller shows the still or the built-in wallpaper (plan::ShowBuiltInInstead).
bool OpenSdrCopy(VideoPlayer &player, const plan::Wallpaper &w, ID3D11Device *device, IMFDXGIDeviceManager *manager,
                 const std::wstring &why) {
    if (!w.fallbackVideo.empty() && player.Open(w.fallbackVideo, device, manager, w.crossfade)) {
        ALOG(L"overlay: HDR video %s cannot be played here (%s) -- playing this machine's SDR copy of it", w.id.c_str(), why.c_str());
        return true;
    }
    ALOG(L"overlay: HDR video %s cannot be played here (%s)%s", w.id.c_str(), why.c_str(),
         w.fallbackVideo.empty() ? L", and this machine has no SDR copy of it" : L", nor can this machine's SDR copy of it");
    return false;
}

}  // namespace

// An HDR video is played by video.exe; where it cannot be -- no hardware decoder for it, no FFmpeg, a crash --
// this machine's SDR copy is played instead (OpenSdrCopy). This waits for video.exe, so it is for a thread
// nothing else waits for: a theme made ready for a screen that is up. The thread that draws the screen does
// not wait (Appearance::openPlayers).
bool OpenVideo(VideoPlayer &player, const plan::Wallpaper &w, ID3D11Device *device, IMFDXGIDeviceManager *manager) {
    const bool scene = w.source == plan::Source::Scene;
    if (!scene && w.hdr) {
        // video.exe is there and has read the file's headers and its first frame in some 250 ms. Past this
        // something is wrong.
        constexpr DWORD kHdrOpenMs = 3000;
        std::wstring why;
        if (player.OpenHdr(w.path, device, w.crossfade, {w.hdr, w.width, w.height}, kHdrOpenMs, &why)) return true;
        return OpenSdrCopy(player, w, device, manager, why);
    }
    return player.Open(scene ? w.videoPath : w.path, device, manager, scene ? 0.0 : w.crossfade);
}

Presenter::Target Appearance::targetOf(const plan::Display &d) {
    Presenter::Target t;
    t.rect = d.rect;
    t.canvas = d.canvas;
    t.wallpaper = d.wallpaper;
    t.showComponents = d.showComponents;
    return t;
}

void Appearance::targetPlan() {
    targets.clear();
    shown.clear();
    for (const plan::Display &d : plan.displays) {
        targets.push_back(targetOf(d));
        shown.push_back(&d);
    }
}

// A wallpaper that cannot be shown after all -- a video that does not open or stops
// decoding, an image that cannot be read -- gives way to the built-in one on every display
// showing it, as ResolveTheme does for one that does not load, and the screen stays covered.
// `id` is taken by value: it may be a target's own, which this replaces.
void Appearance::fallBack(std::wstring id, const std::wstring &reason) {
    std::vector<plan::Wallpaper> now(targets.size());
    for (size_t i = 0; i < targets.size(); ++i) now[i] = targets[i].wallpaper;
    const std::vector<size_t> changed = plan::ShowBuiltInInstead(&now, id);
    if (changed.empty()) return;
    const bool still = now[changed.front()].source == plan::Source::Image;
    ALOG(L"overlay: wallpaper %s cannot be shown (%s) -- showing %s on %zu display(s)", id.c_str(), reason.c_str(),
         still ? L"its still" : L"the built-in wallpaper", changed.size());
    for (size_t i : changed) {
        targets[i].wallpaper = now[i];
        presenter.SetWallpaper(i, now[i]);
    }
    // An HDR video's still is read as any image wallpaper is; should it fail, it gives way in turn.
    if (still) requestImages();
}

double Appearance::startOf(const std::wstring &id) {
    const auto it = playsFrom.find(id);
    return it == playsFrom.end() ? 0.0 : it->second;
}

bool Appearance::wantsPlayer(const plan::Wallpaper &w) {
    return HasVideo(w) && !(w.source == plan::Source::Scene && scenes.Static(w.id)) && !players.count(w.id) && !arriving.count(w.id) &&
           !unplayable.count(w.id);
}

void Appearance::openPlayers() {
    for (const Presenter::Target &t : targets) {
        const plan::Wallpaper &w = t.wallpaper;
        if (!wantsPlayer(w)) continue;
        Beat();  // opening reads the first frame, which a stuck decoder may never hand over
        auto player = std::make_shared<VideoPlayer>();
        bool opened = false;
        if (w.source == plan::Source::Video && w.hdr) {
            // An HDR video's video.exe is started and not waited for: this thread draws the screen and answers
            // its keys. The video is one of `players` once it is open (tendArriving), and its still, read
            // meanwhile, is what its displays show if the screen comes up before that (compose).
            std::wstring why;
            if (player->BeginHdr(w.path, presenter.device(), w.crossfade, {w.hdr, w.width, w.height}, kHdrArriveMs, &why)) {
                arriving[w.id] = player;
                if (!w.hdrStill.empty()) {
                    stoodFor.insert(w.id);
                    presenter.RequestImage(w.hdrStill, w.hdrStill, w.coverGain, w.coverOffset);
                }
                continue;
            }
            opened = OpenSdrCopy(*player, w, presenter.device(), presenter.videoManager(), why);
        } else {
            opened = OpenVideo(*player, w, presenter.device(), presenter.videoManager());
        }
        if (opened) {
            players[w.id] = player;
        } else {
            ALOG(L"overlay: %s could not be opened", w.id.c_str());
            unplayable.insert(w.id);
        }
    }
}

// The HDR videos video.exe was still opening when last looked at. One that is open plays from here on: `t`, on
// the videos' clock, is where it begins, and its sound track begins with it. One video.exe cannot play gives
// way as one that does not open does: to this machine's SDR copy of it, or to its still.
void Appearance::tendArriving(double t) {
    if (emergency) return;
    for (auto it = arriving.begin(); it != arriving.end();) {
        const VideoPlayer::Arrival state = it->second->Arrive();
        if (state == VideoPlayer::Arrival::Opening) {
            ++it;
            continue;
        }
        const std::wstring id = it->first;
        std::shared_ptr<VideoPlayer> player = std::move(it->second);
        it = arriving.erase(it);
        const auto shows = std::find_if(targets.begin(), targets.end(), [&](const auto &x) { return x.wallpaper.id == id; });
        if (shows == targets.end()) continue;
        const bool sounds = soundWaits && id == targets.front().wallpaper.id;
        if (sounds) soundWaits = false;
        bool plays = state == VideoPlayer::Arrival::Open;
        if (plays) {
            // Whether a display has shown its still meanwhile: a video's display is drawn as a wallpaper only then.
            bool stood = false;
            for (size_t i = 0; i < targets.size() && i < drawn.size(); ++i)
                stood = stood || (targets[i].wallpaper.id == id && drawn[i] == Kind::Wallpaper);
            ALOG(L"overlay: HDR video %s is open%s", id.c_str(),
                 stood ? L" -- it takes the place of its still, which the screen showed meanwhile" : L", before the screen showed its still");
        } else {
            const std::wstring why = player->failure();
            const plan::Wallpaper w = shows->wallpaper;  // fallBack changes the target's
            Beat();                                      // opening the copy reads its first frame
            player = std::make_shared<VideoPlayer>();
            plays = OpenSdrCopy(*player, w, presenter.device(), presenter.videoManager(), why);
            if (!plays) {
                unplayable.insert(id);
                fallBack(id, why);
            }
        }
        if (!plays) continue;
        players[id] = std::move(player);
        playsFrom[id] = t;
        // The sound track that waited for its picture comes in as another theme's music does: on the next turn
        // of the frame loop, from where the picture is.
        if (sounds) musicDue = true;
    }
    // A still stands for its video until a frame of the video itself is on every display that shows it -- the
    // first may be a moment behind video.exe's word, or the SDR copy's opening -- and has faded out over it
    // (fadeStills), and is let go of then. So is one whose video no display shows as a video any longer.
    bool letGo = false;
    for (auto it = stoodFor.begin(); it != stoodFor.end();) {
        bool stands = arriving.count(*it) > 0 || stillFades.count(*it) > 0;
        for (size_t i = 0; !stands && i < targets.size() && i < drawn.size(); ++i)
            stands = targets[i].wallpaper.id == *it && targets[i].wallpaper.source == plan::Source::Video && drawn[i] != Kind::Video;
        if (stands) {
            ++it;
            continue;
        }
        it = stoodFor.erase(it);
        letGo = true;
    }
    if (letGo) requestImages();
}

// The stills that are fading out over their videos (stillFades), for the picture first seen at `shownAt`: each
// moves on by the time since the picture before, and one that has faded out is over -- its video is drawn alone
// from this picture on, and the still is let go of (tendArriving).
void Appearance::fadeStills(double shownAt) {
    stillsSeenAt = shownAt;
    for (auto it = stillFades.begin(); it != stillFades.end();) {
        stillfade::Step(&it->second, shownAt, kFadeStepMost);
        if (!stillfade::Over(it->second)) {
            ++it;
            continue;
        }
        ALOG(L"overlay: the still of HDR video %s had faded out over it %.0f ms after the video's first frame", it->first.c_str(),
             (PreciseSeconds() - it->second.began) * 1000.0);
        it = stillFades.erase(it);
    }
}

void Appearance::replaceUnplayable() {
    for (const std::wstring &id : unplayable) {
        const auto target = std::find_if(targets.begin(),targets.end(),[&](const auto &t) { return t.wallpaper.id == id; });
        if (target != targets.end() && target->wallpaper.source == plan::Source::Scene) scenes.Fail(id,L"video base could not be opened");
        else fallBack(id,L"it could not be opened");
    }
}

// Image wallpapers start reading at once, off this thread. One the device still holds from
// an earlier appearance, its file unchanged, is ready now.
std::set<std::wstring> Appearance::requestImagesOf(const std::vector<Presenter::Target> &of) {
    std::set<std::wstring> images;
    for (const Presenter::Target &t : of)
        if ((t.wallpaper.source == plan::Source::Image || t.wallpaper.source == plan::Source::Scene ||
             t.wallpaper.source == plan::Source::Plugin || t.wallpaper.source == plan::Source::Web) &&
            !presenter.HasStillParts(t.wallpaper) && images.insert(t.wallpaper.path).second)
            presenter.RequestImage(t.wallpaper.path, t.wallpaper.path, t.wallpaper.coverGain, t.wallpaper.coverOffset);
    // An HDR still's own file, which displays in HDR draw: read with its SDR picture while one may be in HDR, and kept
    // with it in any case.
    for (const Presenter::Target &t : of)
        if (t.wallpaper.source == plan::Source::Image && !t.wallpaper.hdrPath.empty() && images.insert(t.wallpaper.hdrPath).second &&
            presenter.MayShowHdr(of))
            presenter.RequestHdr(t.wallpaper.hdrPath);
    // The still of an HDR video video.exe is still opening, which its displays show until the video is there.
    for (const Presenter::Target &t : of)
        if (t.wallpaper.source == plan::Source::Video && !t.wallpaper.hdrStill.empty() && stoodFor.count(t.wallpaper.id) &&
            images.insert(t.wallpaper.hdrStill).second)
            presenter.RequestImage(t.wallpaper.hdrStill, t.wallpaper.hdrStill, t.wallpaper.coverGain, t.wallpaper.coverOffset);
    for (const Presenter::Target &t : of)
        for (const plan::Layer &l : t.wallpaper.layers)
            if (!l.shape.empty() && images.insert(l.shape).second) presenter.RequestShape(l);
    for (const Presenter::Target &t : of)
        if (t.wallpaper.hasStillParts)
            for (const std::wstring &part : t.wallpaper.stillParts)
                if (images.insert(part).second) presenter.RequestImage(part, part);
    for (const Presenter::Target &t : of)
        if (t.wallpaper.Covering() && t.wallpaper.hasStillCover)
            for (const std::wstring &cover : t.wallpaper.stillCovers)
                if (images.insert(cover).second) presenter.RequestImage(cover, cover);
    return images;
}

void Appearance::requestImages() { presenter.KeepImages(requestImagesOf(targets)); }

// `hold`: the videos keep the picture they show (player.h FrameAt); `moved` is set when one moved
// on to a newer frame.
std::vector<Presenter::Picture> Appearance::compose(double t, bool *ready, bool *changed, bool *firstFresh, bool hold, bool *moved) {
    std::vector<Presenter::Picture> pictures(targets.size());
    for (size_t i = 0; i < targets.size(); ++i) {
        Presenter::Picture &p = pictures[i];
        // The baked still is the primary display's picture: Windows shows it there alone, the
        // others stay black until their own wallpaper is ready.
        p.kind = withStill && shown[i]->primary ? Kind::Still : Kind::Black;
        const plan::Wallpaper &w = targets[i].wallpaper;
        switch (w.source) {
        case plan::Source::Scene: {
            p = scenes.Picture(w,targets[i].canvas);
            const auto it = players.find(w.id);
            bool fresh = false;
            if (it != players.end() && it->second->FrameAt(std::max(0.0,t-startOf(w.id)),&held[i],&fresh,hold) && fresh) {
                scenes.Video(w.id,presenter,held[i],it->second->width(),it->second->height());
                if (moved) *moved = true;
            }
            break;
        }
        case plan::Source::Plugin:
            p = plugins.Picture(w);
            break;
        case plan::Source::Web:
            p = webs.Picture(w);
            break;
        case plan::Source::Video: {
            const auto it = players.find(w.id);
            bool fresh = false;
            if (it != players.end() && it->second->FrameAt(std::max(0.0, t - startOf(w.id)), &held[i], &fresh, hold)) {
                p.kind = Kind::Video;
                p.frame = &held[i];
                p.videoW = it->second->width();
                p.videoH = it->second->height();
                if (fresh) *changed = true;
                if (fresh && moved) *moved = true;
                if (fresh && i == 0 && firstFresh) *firstFresh = true;
                // Where the display has shown the video's still in its place, the still stays over the video and
                // fades out: all of it over this first frame, so that nothing jumps, and less with every picture
                // from the next on (fadeStills).
                if (drawn[i] == Kind::Wallpaper && stoodFor.count(w.id) && !stillFades.count(w.id)) {
                    stillfade::Fade &fade = stillFades[w.id];
                    fade.at = stillsSeenAt;
                    fade.began = PreciseSeconds();
                }
                if (const auto fade = stillFades.find(w.id); fade != stillFades.end()) p.stillOver = stillfade::Shows(fade->second);
            } else if (it != players.end() || arriving.count(w.id)) {
                // No frame yet. An HDR video video.exe is still opening is waited for as any wallpaper is; a
                // screen that comes up before it is there shows its still, drawn where the video will be, over
                // which the video comes in with its first frame (tendArriving).
                *ready = false;
                if (stoodFor.count(w.id) && presenter.ImageStatus(w.hdrStill) == Presenter::ImageState::Ready) {
                    p.kind = Kind::Wallpaper;
                    // The whole still again -- the video stopped as it came in, and its SDR copy has no frame
                    // yet: what comes next fades in from the start.
                    stillFades.erase(w.id);
                }
            }
            break;
        }
        case plan::Source::Image: {
            std::wstring failure;
            const Presenter::ImageState state = presenter.WallpaperStatus(w, &failure);
            if (state == Presenter::ImageState::Reading) {
                *ready = false;
            } else {
                if (state == Presenter::ImageState::Failed) fallBack(w.id, failure);
                p.kind = Kind::Wallpaper;
            }
            break;
        }
        case plan::Source::Gradient:
            p.kind = Kind::Wallpaper;
            break;
        case plan::Source::None:
            p.kind = Kind::Black;
            break;
        }
        if (p.kind != drawn[i]) *changed = true;
        // The components come in once the layers over them are there.
        for (const plan::Layer &l : targets[i].wallpaper.layers)
            if (!l.shape.empty() && presenter.ImageStatus(l.shape) == Presenter::ImageState::Reading) *ready = false;
        if (targets[i].wallpaper.hasStillParts)
            for (const std::wstring &part : targets[i].wallpaper.stillParts)
                if (presenter.ImageStatus(part) == Presenter::ImageState::Reading) *ready = false;
        if (targets[i].wallpaper.Covering() && targets[i].wallpaper.hasStillCover)
            for (const std::wstring &cover : targets[i].wallpaper.stillCovers)
                if (presenter.ImageStatus(cover) == Presenter::ImageState::Reading) *ready = false;
    }
    return pictures;
}

void Appearance::rendered(const std::vector<Presenter::Picture> &pictures) {
    for (size_t i = 0; i < pictures.size(); ++i) drawn[i] = pictures[i].kind;
}

int Appearance::engineRate() {
    const animelogon::data::Battery battery = animelogon::data::ReadBattery();
    return animelogon::FrameRateNow(plan.render, battery.state == animelogon::data::BatteryState::Discharging, battery.saver);
}

void Appearance::giveMedia() {
    FILETIME utc{};
    GetSystemTimeAsFileTime(&utc);
    webs.SetMedia(playing.Json(mediaGiven, snapshot.media, snapshot.cover, (uint64_t)utc.dwHighDateTime << 32 | utc.dwLowDateTime));
    playingAt = GetTickCount64();
}

void Appearance::lookAtWallpapers() {
    scenesFollow = std::any_of(plan.displays.begin(), plan.displays.end(), [](const plan::Display &d) { return (bool)d.wallpaper.follows; });
    g_webThemes.clear();
    for (const plan::Display &d : plan.displays)
        if (d.wallpaper.source == plan::Source::Web) g_webThemes.emplace_back(d.rect, d.themeId);
}

// What the scenes follow, at time `t` of theirs.
animelogon::scene::Inputs Appearance::sceneInputsAt(double t) {
    animelogon::scene::Inputs in;
    FILETIME utc{};
    GetSystemTimeAsFileTime(&utc);
    animelogon::scene::SetData(&in.data, snapshot, ((uint64_t)utc.dwHighDateTime << 32) | utc.dwLowDateTime);
    in.data.time = t;
    return in;
}

// The plan's background music, a sound track from `position` seconds, where its video is.
void Appearance::startMusic(double position) {
    const plan::Wallpaper &first = targets.front().wallpaper;
    soundWaits = false;
    if (plan.music.soundTrack && first.source == plan::Source::Video && arriving.count(first.id)) {
        // The sound track of an HDR video video.exe is still opening: it has no picture yet, and no length to
        // loop at. It begins when the picture does (tendArriving), or not at all if only the still is shown.
        soundWaits = !first.audioPath.empty();
    } else if (plan.music.soundTrack && first.source == plan::Source::Web) {
        // The page's own sound, as it makes it.
        if (webs.Sounds(first.id)) {
            const std::wstring id = first.id;
            audio.PlayStream([&webs = webs, id](float *out, size_t frames) { return webs.Audio(id, out, frames); }, kFadeSeconds,
                             plan.music.volume);
            track = first.id;
        }
    } else if (plan.music.soundTrack) {
        if ((first.source == plan::Source::Video || (first.source == plan::Source::Scene && !scenes.Static(first.id))) &&
            !first.audioPath.empty()) {
            // Looped at the video's own length and crossfaded as it is, so that sound and picture
            // stay together and meet at every seam together.
            const auto player = players.find(first.id);
            const double loop = player != players.end() ? player->second->durationSeconds() : 0.0;
            const double crossfade = player != players.end() ? player->second->crossfadeSeconds() : 0.0;
            audio.PlayVideoTrack(first.audioPath, position, kFadeSeconds, loop, crossfade, plan.music.volume);
            track = first.id;
        }
    } else if (!plan.music.tracks.empty()) {
        audio.PlayMusic(DrawMusicFiles(plan.music), kFadeSeconds, plan.music.crossfade, plan.music.volume);
    }
}

// Whether the plan has background music that can be heard, for wallpaper.volume.
bool Appearance::hasMusic() {
    const animelogon::AudioSettings &a = settings.audio;
    return plan.music.Plays() && plan.music.volume > 0.0f && a.enabled && a.volume > 0 && a.music.enabled &&
           a.music.volume > 0;
}

// A video that stops decoding gives way to the built-in wallpaper, and its sound track
// stops with it. Returns false when the cause was a lost device, which ends the appearance.
bool Appearance::replaceFailed() {
    if (emergency) return true;
    for (auto it = players.begin(); it != players.end();) {
        if (!it->second->failed()) {
            ++it;
            continue;
        }
        if (presenter.DeviceLost()) return false;
        const std::wstring id = it->first, why = it->second->failure();
        // An HDR video that stops: this machine's SDR copy of it, where there is one, plays on.
        const auto shows = std::find_if(targets.begin(), targets.end(), [&](const auto &t) { return t.wallpaper.id == id; });
        if (it->second->hdr() && shows != targets.end() && !shows->wallpaper.fallbackVideo.empty()) {
            auto copy = std::make_shared<VideoPlayer>();
            if (copy->Open(shows->wallpaper.fallbackVideo, presenter.device(), presenter.videoManager(), shows->wallpaper.crossfade)) {
                ALOG(L"overlay: HDR video %s stopped (%s) -- playing this machine's SDR copy of it", id.c_str(), why.c_str());
                it->second = std::move(copy);
                ++it;
                continue;
            }
        }
        it = players.erase(it);
        unplayable.insert(id);
        if (id == track) {
            audio.FadeOut(0.2f);
            track.clear();
        }
        const auto target = std::find_if(targets.begin(),targets.end(),[&](const auto &t) { return t.wallpaper.id == id; });
        if (target != targets.end() && target->wallpaper.source == plan::Source::Scene) scenes.Fail(id,why);
        else fallBack(id, why);
    }
    return true;
}

bool Appearance::staticAfterReset() {
    bool scene = false;
    for (const auto &target : targets)
        scene = scene || target.wallpaper.source == plan::Source::Scene || target.wallpaper.source == plan::Source::Plugin ||
                target.wallpaper.source == plan::Source::Web;
    if (!scene) return false;
    // With the device's removed reason, which tells a reset of the card over this program's own work
    // from one over something else's, or a driver that went (gpulost.h).
    const std::wstring reason = animelogon::gpu::RemovedReasonCode(presenter.RemovedReason());
    const std::wstring why = L"graphics device was reset (" + reason + L")";
    scenes.FailAll(why);
    webs.FailAll(why);
    plugins.FailAll(why);
    std::vector<Presenter::Target> cpuTargets;
    const auto monitors = animelogon::EnumerateMonitors();
    const RECT wall = animelogon::VirtualBounds(monitors);
    for (size_t i = 0; i < monitors.size(); ++i) {
        auto target = targets[std::min(i,targets.size()-1)];
        target.rect = monitors[i].rect;
        target.canvas = settings.monitorMode == animelogon::MonitorMode::Span ? wall : target.rect;
        cpuTargets.push_back(std::move(target));
    }
    if (!staticCover.Show(cpuTargets.empty() ? targets : cpuTargets,WndProc)) return false;
    presenter.Hide();
    UnregisterHotKey(g_overlay.inputWindow,kRescueHotkeyId);
    if (power) UnregisterPowerSettingNotification(power);
    g_overlay.inputWindow = staticCover.primary();
    // Without raw input a click could not wake the static cover: exit, as for a lost device,
    // so that a fresh overlay starts.
    if (!inputsink::Register(g_overlay.inputWindow)) {
        ALOG(L"overlay: raw input could not be moved to the static cover (%lu)", GetLastError());
        power = nullptr;  // unregistered above
        return false;
    }
    RegisterHotKey(g_overlay.inputWindow,kRescueHotkeyId,MOD_CONTROL|MOD_ALT|MOD_NOREPEAT,VK_F11);
    keyhook::State().notify.store(g_overlay.inputWindow);
    power = RegisterPowerSettingNotification(g_overlay.inputWindow,&kConsoleDisplayState,DEVICE_NOTIFY_WINDOW_HANDLE);
    audio.FadeOut(.2f); emergency = true;
    g_overlay.displaysChanged = false;
    ALOG(L"scene: graphics reset (%s) -- CPU static cover is up; input and fade remain active", reason.c_str());
    return true;
}

}  // namespace overlay
