#include "scenes.h"
#include <algorithm>
#include <set>
#include "animelogon/data.h"
#include "animelogon/log.h"
#include "animelogon/paths.h"
#include "animelogon/secure.h"
#include "animelogon/text.h"
#include "animelogon/wallpaper.h"
using namespace animelogon;
namespace {
std::wstring Key(const plan::Wallpaper &w, const RECT &canvas) {
    // Shapes a pixel or two apart are one, which no one can tell from the other.
    const double shape = (double)(canvas.right-canvas.left)/std::max(1L,canvas.bottom-canvas.top);
    std::wstring key = w.id + Format(L"\n%.0f %d",std::log(shape)*2000,(int)w.fit);
    if (w.fit == Scaling::Fill) key += L" " + FocusText(w.focus);
    for (const auto &[name,value] : w.values) key += L"\n"+name+L"="+value;
    for (const auto &piece : w.Pieces()) key += L"\npiece "+piece;
    return key;
}
}
void Scenes::Prepare(Presenter &presenter, const plan::Plan &plan) {
    health_.Keep(plan);
    render_ = plan.render;
    std::map<std::wstring, std::pair<int,int>> wanted;
    std::map<std::wstring, const plan::Wallpaper *> wallpapers;
    for (const auto &d : plan.displays) if (d.wallpaper.source == plan::Source::Scene) {
        const std::wstring key = Key(d.wallpaper,d.canvas);
        auto &size = wanted[key];
        const int w = d.canvas.right-d.canvas.left, h = d.canvas.bottom-d.canvas.top;
        if ((int64_t)w*h > (int64_t)size.first*size.second) size = {w,h};
        wallpapers[key] = &d.wallpaper;
        if (d.wallpaper.hasStillParts) for (const auto &part : d.wallpaper.stillParts) presenter.RequestImage(part,part);
        else presenter.RequestImage(d.wallpaper.path,d.wallpaper.path);
    }
    for (auto it = entries_.begin(); it != entries_.end();) {
        if (!wanted.count(it->first)) { it = entries_.erase(it); } else ++it;
    }
    for (const auto &[id, size] : wanted) {
        auto [it, added] = entries_.try_emplace(id); auto &e = it->second;
        if (added) { e.id = wallpapers[id]->id; e.values = wallpapers[id]->values; e.framing = wallpapers[id]->Framing(); e.pieces = wallpapers[id]->Pieces(); e.failures = health_.Failures(e.id); e.blocked = health_.Blocked(e.id); }
        const bool sameSettings = e.quality == (int)render_.quality && e.videoMemory == render_.videoMemory && e.particles == render_.particles;
        if (e.host && e.width == size.first && e.height == size.second && sameSettings && !e.blocked) continue;
        e.host.reset(); e.width = size.first; e.height = size.second;
        e.quality = (int)render_.quality; e.videoMemory = render_.videoMemory; e.particles = render_.particles;
        // The import trial's verdict that the PC is too slow belongs to the automatic quality; a
        // quality the user fixed plays the scene and drops frames instead.
        e.staticOnly = wallpapers[id]->sceneFps == 0 && render_.quality == RenderQuality::Auto;
        if (e.staticOnly) {
            if (added) ALOG(L"scene: %s uses its static image because the import trial exceeded the frame budget at half resolution",e.id.c_str());
            continue;
        }
        if (e.failures >= 3) {
            if (added) ALOG(L"scene: %s disabled after three consecutive failed locks, until another wallpaper takes its place or it is tried again",e.id.c_str());
            continue;
        }
        if (e.blocked) continue;
        scene::Files files; scenegraph::Document document; std::wstring why;
        auto host = std::make_unique<scene::Host>();
        const auto &w = *wallpapers[id];
        scene::Options options;
        options.tier = {w.sceneTrialWidth > 0,w.sceneFps,w.sceneScale/100.f};
        if (options.tier.calibrated) {
            const double ratio = std::sqrt((double)w.sceneTrialWidth*w.sceneTrialHeight/((double)e.width*e.height));
            options.tier.scale = std::clamp((float)(options.tier.scale*ratio),.5f,1.f);
        }
        options.quality = render_.quality; options.videoMemory = render_.videoMemory; options.particles = render_.particles;
        options.initial.framing = e.framing;
        options.initial.pieces = e.pieces; options.room = e.pieces.size();
        options.aside = true;
        // The user's values become the scene's defaults, so the renderer needs nothing else. A scene with highlights
        // hands its light over whole, for each display to show as far as it goes.
        const bool loaded = scene::LoadWithValues(wallpapers[id]->sceneDir,e.values,&files,&document,&why);
        e.light = loaded ? scenegraph::Brightest(document,e.values) : 1;
        options.light = e.light > 1 ? e.light : 0;
        if (loaded && host->Start(presenter.device(),files,e.width,e.height,options,&why)) {
            e.host = std::move(host); e.last = e.asked = GetTickCount64(); e.everReady = false; e.starting = true;
            e.hears = scenegraph::ReadsSound(document);
            e.failed = false;
            if (e.light > 1) ALOG(L"scene: %s has highlights up to %.1f times SDR white; its frames come in half floats",e.id.c_str(),e.light);
        } else {
            ALOG(L"scene: %s could not be prepared (%s); its static image remains available",e.id.c_str(),why.c_str());
            e.failed = true;
        }
    }
}
void Scenes::Power(bool onBattery, bool saver) {
    stillThisLock_ = FrameRateNow(render_, onBattery, saver) == kFpsStill;
    if (stillThisLock_ && !entries_.empty()) ALOG(L"scene: the still picture for this lock, as the frame rate setting for this power state asks");
}
void Scenes::Begin() {
    live_ = true;
    DropSketches();
    looks_.Forget();
    for (auto &[id,e] : entries_) Enter(e,0);
}
void Scenes::Enter(Entry &e, double at) {
    e.active = e.failures < 3 && !e.blocked && !e.staticOnly && !stillThisLock_; e.fade = 0; e.last = GetTickCount64(); e.frames = 0; e.from = at;
    if (e.active && e.failed) { e.failed = false; Fail(e.id,L"renderer could not be prepared"); }
    else if (e.host && !e.failed) Arrived(e,e.last);
}
void Scenes::Turn(Presenter &presenter, const plan::Plan &plan, double at) {
    std::map<std::wstring, const scene::Host *> before;
    std::set<std::wstring> stay;
    for (const auto &d : plan.displays) if (d.wallpaper.source == plan::Source::Scene) stay.insert(Key(d.wallpaper,d.canvas));
    for (auto &[key,e] : entries_) {
        if (stay.count(key)) before[key] = e.host.get();
        else Leave(e);
    }
    Prepare(presenter,plan);
    for (auto &[key,e] : entries_)
        if (const auto was = before.find(key); was == before.end() || was->second != e.host.get()) Enter(e,at);
}
bool Scenes::Arrived(Entry &e, ULONGLONG now) {
    if (!e.starting) return true;
    std::wstring why;
    const auto arrival = e.host->Arrive(&why);
    e.last = now;
    if (arrival == scene::Host::Arrival::Waiting) return false;
    e.starting = false;
    if (arrival == scene::Host::Arrival::Here) {
        ALOG(L"scene: %s: scene.exe runs, %llu ms after it was asked for",e.id.c_str(),now-e.asked);
        return true;
    }
    if (live_ && e.active) Fail(e.id,L"scene.exe could not start: "+why);
    else {
        ALOG(L"scene: %s could not be prepared (%s); its static image remains available",e.id.c_str(),why.c_str());
        e.host.reset(); e.failed = true;
    }
    return false;
}
void Scenes::Fail(const std::wstring &id, const std::wstring &why) {
    if (health_.Blocked(id)) return;
    bool active = false;
    for (const auto &[key,e] : entries_) if (e.id == id && e.active && !e.failed) active = true;
    if (!active) return;
    const int failures = health_.Fail(id, why);
    for (auto &[key,e] : entries_) if (e.id == id) {
        e.failed = true; e.active = false; e.blocked = true; e.host.reset(); e.failures = failures;
    }
    ALOG(L"scene: %s stopped (%s); static image for this lock, consecutive failures %d",id.c_str(),why.c_str(),failures);
    if (failures == 3) ALOG(L"scene: %s disabled after three consecutive failed locks, until another wallpaper takes its place or it is tried again",id.c_str());
}
void Scenes::FailAll(const std::wstring &why) { for (const auto &[id,e] : entries_) Fail(e.id,why); }
bool Scenes::Listens() const {
    for (const auto &[id,e] : entries_) if (e.active && e.hears && e.host) return true;
    return false;
}
bool Scenes::Static(const std::wstring &id) const {
    for (const auto &[key,e] : entries_) if (e.id == id && (e.staticOnly || e.failed || e.blocked || e.failures >= 3 || stillThisLock_)) return true;
    return false;
}
bool Scenes::Tick(const scene::Inputs &inputs, bool draw, float refresh, int fps) {
    bool changed = false; const ULONGLONG now = GetTickCount64();
    // Drawing faster than the display shows frames gains nothing.
    const float rate = fps == kFpsStill ? 0.f : fps == kFpsDisplay ? refresh : std::min((float)fps, refresh);
    const bool moving = moving_ = draw && rate > 0;
    // Seconds since the turn before: the whole machine was stopped, the scenes with it, and the time
    // without a new frame each is allowed starts again from now rather than counting against them.
    ULONGLONG gap = 0;
    if (!live_ || !moving) looks_.Forget();
    else if (looks_.After(now,&gap)) {
        bool running = false;
        for (auto &[id,e] : entries_) if (e.host && e.active && !e.failed) { e.last = now; running = true; }
        if (running) ALOG(L"scene: %llu ms passed between two turns of the loop (the machine or this process stopped) -- the scenes' time without a new frame starts again",gap);
    }
    for (auto &[id,e] : entries_) {
        if (!e.host || e.failed) continue;
        if (!Arrived(e,now)) { changed = changed || e.failed; continue; }
        // The values are already the scene's defaults (Bake), so none go with the inputs.
        scene::Inputs own = inputs;
        own.framing = e.framing; own.pieces = e.pieces;
        own.data.time = std::max(0.0,inputs.data.time-e.from);
        e.host->SetRunning(live_ && e.active && moving,own,rate > 0 ? rate : 1.f);
        if (e.host->Poll()) { e.last = now; changed = live_ || changed; if (live_) ++e.frames; }
        if (e.host->Ready()) {
            if (!e.everReady) ALOG(L"scene: %s ready, trial p95 %.2f ms, %llu of its %llu MiB used",e.id.c_str(),e.host->Milliseconds(),e.host->PeakMemory()>>20,e.host->MemoryLimit()>>20);
            e.everReady = true;
            if (live_ && !e.fade) { e.fade = now; changed = true; }
        }
        // A running scene that shows no new frame for two seconds has stalled. Until it is ready its
        // process is still starting, reading its textures and timing its trial, which a slow PC can
        // take longer over while the static image covers the screen; that gets ten seconds, and more
        // while Windows starts.
        std::wstring why;
        const bool ready = e.host->Ready();
        const ULONGLONG most = ready ? 2000 : e.last < kWindowsStartsMs ? kPrepareStartingMs : 10000;
        if (live_ && e.active && (e.host->Failed(&why) || (moving && now-e.last > most))) {
            if (why.empty()) why = Format(ready ? L"no new frame for %llu seconds" : L"not ready within %llu seconds",most/1000);
            Fail(e.id,why); changed = true;
        }
        if (!moving) e.last = now;
        // The components under its layers may come in after it (Picture).
        if (e.fade && now-e.fade < (e.pieces.empty() ? 400u : 800u)) changed = true;
    }
    return changed;
}
void Scenes::Pause() {
    live_ = false;
    DropSketches();
    looks_.Forget();
    for (auto &[id,e] : entries_) if (e.host) {
        scene::Inputs own;
        own.framing = e.framing; own.pieces = e.pieces;
        e.host->SetRunning(false,own);
    }
}
void Scenes::Leave(Entry &e) {
    if (!e.active || !e.everReady) return;
    ALOG(L"scene: %s drew %u frames this lock, with at most %llu of its %llu MiB",e.id.c_str(),e.frames,e.host?e.host->PeakMemory()>>20:0,e.host?e.host->MemoryLimit()>>20:0);
    if (!e.failed && !health_.Blocked(e.id)) { health_.Played(e.id); e.failures = 0; }
}
void Scenes::End() {
    Pause();
    for (auto &[key,e] : entries_) Leave(e);
}
void Scenes::Unlocked() {
    health_.Unlocked();
    for (auto &[id,e] : entries_) if (e.blocked) { e.blocked = false; e.failed = false; }
}
Presenter::Picture Scenes::Picture(const plan::Wallpaper &w, const RECT &canvas) const {
    Presenter::Picture p; p.kind = Presenter::Picture::Kind::Scene;
    const auto it = entries_.find(Key(w,canvas));
    if (it == entries_.end()) return p;
    const auto &e = it->second;
    if (!live_ || !e.host || !e.active || e.failed) return p;
    p.covered = 0;
    if (e.host->Ready() && e.fade && e.host->Pieces() == e.pieces.size()) {
        const float since = (GetTickCount64()-e.fade)/400.f;
        p.scene = e.host->View(); p.sceneW = e.width; p.sceneH = e.height; p.sceneFramed = true;
        p.sceneLight = e.light > 1 ? (float)e.light : 0.f;
        p.sceneMix = std::min(1.f,since);
        p.covered = std::clamp(since-1.f,0.f,1.f);
        for (size_t i = 0; i < e.pieces.size(); ++i) {
            Presenter::Picture::Piece piece;
            piece.view = e.host->Piece(i,&piece.reach);
            p.pieces.push_back(piece);
        }
    }
    return p;
}
bool Scenes::Keeps(const plan::Wallpaper &w, const RECT &canvas) const {
    const auto it = entries_.find(Key(w,canvas));
    return it != entries_.end() && it->second.host && !it->second.failed;
}
bool Scenes::Sketch(const plan::Wallpaper &w, const RECT &canvas, const scenegraph::Inputs &data) {
    const auto it = entries_.find(Key(w,canvas));
    if (it == entries_.end() || !it->second.host || it->second.failed || it->second.starting) return false;
    auto &e = it->second;
    // The fade over the still, with the pieces' components after it (Picture).
    if (live_ && (!e.active || !moving_ || !e.fade || GetTickCount64()-e.fade < 800)) return false;
    scene::Inputs own;
    own.data = data; own.framing = e.framing; own.pieces = e.pieces;
    return e.host->Sketch(own);
}
scene::Host::Sketched Scenes::TakeSketch(const plan::Wallpaper &w, const RECT &canvas, std::vector<std::vector<uint8_t>> *parts, int *width, int *height) {
    const auto it = entries_.find(Key(w,canvas));
    if (it == entries_.end() || !it->second.host) return scene::Host::Sketched::None;
    *width = it->second.width; *height = it->second.height;
    return it->second.host->TakeSketch(parts);
}
void Scenes::DropSketches() {
    for (auto &[key,e] : entries_) if (e.host) e.host->DropSketch();
}
void Scenes::Video(const std::wstring &id, Presenter &presenter, const VideoPlayer::Frame &frame, int width, int height) {
    for (auto &[key,e] : entries_) if (e.id == id && e.host && e.active) {
        e.host->UpdateVideo([&](ID3D11Texture2D *texture) { presenter.DrawVideo(frame,width,height,e.fit,texture); });
    }
}
