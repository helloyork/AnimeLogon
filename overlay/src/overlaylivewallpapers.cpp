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
// An HDR video is played by video.exe; where it cannot be -- no hardware decoder for it, no FFmpeg, a crash --
// this machine's SDR copy, fallback.mp4, is played instead when there is one. Failing both, the caller shows
// the still or the built-in wallpaper (plan::ShowBuiltInInstead).
bool OpenVideo(VideoPlayer &player, const plan::Wallpaper &w, ID3D11Device *device, IMFDXGIDeviceManager *manager) {
    const bool scene = w.source == plan::Source::Scene;
    if (!scene && w.hdr) {
        // video.exe is there and has read the file's headers and its first frame in some 250 ms. Past this
        // something is wrong, or Windows, still starting, has not made it yet: the screen waits no longer for
        // either, and shows the SDR copy or the still this time.
        constexpr DWORD kHdrOpenMs = 3000;
        std::wstring why;
        if (player.OpenHdr(w.path, device, w.crossfade, w.hdr, kHdrOpenMs, &why)) return true;
        if (!w.fallbackVideo.empty() && player.Open(w.fallbackVideo, device, manager, w.crossfade)) {
            ALOG(L"overlay: HDR video %s cannot be played here (%s) -- playing this machine's SDR copy of it", w.id.c_str(), why.c_str());
            return true;
        }
        ALOG(L"overlay: HDR video %s cannot be played here (%s)%s", w.id.c_str(), why.c_str(),
             w.fallbackVideo.empty() ? L", and this machine has no SDR copy of it" : L", nor can this machine's SDR copy of it");
        return false;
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
    return HasVideo(w) && !(w.source == plan::Source::Scene && scenes.Static(w.id)) && !players.count(w.id) && !unplayable.count(w.id);
}

void Appearance::openPlayers() {
    for (const Presenter::Target &t : targets) {
        const plan::Wallpaper &w = t.wallpaper;
        if (!wantsPlayer(w)) continue;
        Beat();  // opening reads the first frame, which a stuck decoder may never hand over
        auto player = std::make_shared<VideoPlayer>();
        if (OpenVideo(*player, w, presenter.device(), presenter.videoManager())) {
            players[w.id] = player;
        } else {
            ALOG(L"overlay: %s could not be opened", w.id.c_str());
            unplayable.insert(w.id);
        }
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
            } else if (it != players.end()) {
                *ready = false;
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
    if (plan.music.soundTrack && first.source == plan::Source::Web) {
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
