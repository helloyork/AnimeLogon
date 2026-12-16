#include "webwalls.h"

#include <algorithm>
#include <cmath>
#include <set>
#include <thread>

#include "animelogon/library.h"
#include "animelogon/log.h"
#include "animelogon/secure.h"
#include "animelogon/text.h"
#include "animelogon/wallpaper.h"
#include "animelogon/websettings.h"
#include "layout.h"

using namespace animelogon;

namespace {

// Displays showing the same wallpaper with the same values share one run.
std::wstring Key(const plan::Wallpaper &w) {
    std::wstring key = w.id;
    for (const auto &[name, value] : w.values) key += L"\n" + name + L"=" + value;
    return key;
}

// The page drawn smaller than the display at a lower quality, and scaled up (render_quality).
float QualityScale(RenderQuality q) {
    switch (q) {
    case RenderQuality::Medium: return 0.75f;
    case RenderQuality::Low: return 0.5f;
    default: return 1.0f;
    }
}

// Where the runs keep what Chromium writes while they run: in the library, on the drive AnimeLogon
// is installed on, each run in a directory of its own that ends with it.
std::wstring Scratch() { return library::Dir() + L"\\web-runs"; }

// Ends a run, and keeps what its page stored as it closed.
void EndRun(web::Host &host, web::PageStorage *storage) {
    host.Stop();
    if (!storage) return;
    storage->Tend(host, GetTickCount64());
    storage->Flush();
}

// Ending a run gives Chromium up to two seconds to close the page; the screen does not wait for it.
void EndAside(std::unique_ptr<web::Host> host, std::unique_ptr<web::PageStorage> storage) {
    if (!host) return;
    std::thread([h = std::move(host), s = std::move(storage)]() mutable { EndRun(*h, s.get()); }).detach();
}

}  // namespace

WebWalls::~WebWalls() {
    for (Run &r : runs_)
        if (r.host) EndRun(*r.host, r.storage.get());
}

void WebWalls::Prepare(const plan::Plan &plan) {
    End();
    Lay(plan);
}

void WebWalls::Lay(const plan::Plan &plan) {
    runs_.clear();
    byKey_.clear();
    shown_.clear();
    health_.Keep(plan);
    render_ = plan.render;
    for (const plan::Display &d : plan.displays) {
        if (d.wallpaper.source != plan::Source::Web) continue;
        const std::wstring key = Key(d.wallpaper);
        auto [it, added] = byKey_.try_emplace(key, runs_.size());
        if (added) {
            Run r;
            r.id = d.wallpaper.id;
            r.wallpaper = d.wallpaper;
            r.failures = health_.Failures(r.id);
            r.blocked = health_.Blocked(r.id);
            runs_.push_back(std::move(r));
        }
        Run &r = runs_[it->second];
        const int w = d.canvas.right - d.canvas.left, h = d.canvas.bottom - d.canvas.top;
        if ((int64_t)w * h > (int64_t)r.canvasW * r.canvasH) r.canvasW = w, r.canvasH = h;
        shown_.push_back({it->second, d.rect, d.canvas, d.wallpaper.fit, d.wallpaper.focus});
    }
    for (Run &r : runs_) {
        // The page at the canvas's size, as far as a 4K screen, then lowered as the quality says;
        // laid out as on a display of the system's scaling at the canvas's size.
        const double fit = std::min({1.0, (double)kMaxWidth / std::max(r.canvasW, 1), (double)kMaxHeight / std::max(r.canvasH, 1)});
        const double size = fit * QualityScale(render_.quality);
        r.width = std::max(1, (int)std::lround(r.canvasW * size));
        r.height = std::max(1, (int)std::lround(r.canvasH * size));
        r.scale = std::clamp((float)(std::max(1u, GetDpiForSystem()) / 96.0 * size), 0.5f, 4.0f);
        if (r.failures >= WallpaperHealth::kMaxFailures)
            ALOG(L"web: %s disabled after three consecutive failed locks, until another wallpaper takes its place or it is tried again", r.id.c_str());
    }
}

void WebWalls::Power(bool onBattery, bool saver) {
    stillThisLock_ = FrameRateNow(render_, onBattery, saver) == kFpsStill;
    if (stillThisLock_ && !runs_.empty()) ALOG(L"web: the still picture for this lock, as the frame rate setting for this power state asks");
}

void WebWalls::Begin(ID3D11Device *device, const std::string &locale, const std::string &language) {
    live_ = true;
    device_ = device;
    locale_ = locale;
    language_ = language;
    for (Run &r : runs_) Start(r);
}

void WebWalls::Turn(const plan::Plan &plan) {
    std::set<std::wstring> stay;
    for (const plan::Display &d : plan.displays)
        if (d.wallpaper.source == plan::Source::Web) stay.insert(Key(d.wallpaper));
    std::map<std::wstring, Run> before;
    for (const auto &[key, i] : byKey_) {
        if (stay.count(key)) before.emplace(key, std::move(runs_[i]));
        else Leave(runs_[i]);
    }
    held_ = -1;
    Lay(plan);
    for (const auto &[key, i] : byKey_) {
        Run &r = runs_[i];
        const auto was = before.find(key);
        if (was != before.end() && was->second.width == r.width && was->second.height == r.height && was->second.scale == r.scale) {
            // The same page at the same size: it goes on, for the theme it is in now.
            const plan::Wallpaper wallpaper = r.wallpaper;
            const int canvasW = r.canvasW, canvasH = r.canvasH;
            r = std::move(was->second);
            r.wallpaper = wallpaper;
            r.canvasW = canvasW;
            r.canvasH = canvasH;
            continue;
        }
        if (was != before.end()) Leave(was->second);
        Start(r);
    }
}

void WebWalls::Start(Run &r) {
    const std::wstring scratch = Scratch();
    // Directories a run could not remove -- an overlay that ended without ending its runs -- go now:
    // no other run is under way.
    if (!swept_) {
        swept_ = true;
        secure::RemoveTree(scratch);
    }
    CreateDirectoryW(scratch.c_str(), nullptr);
    r.active = device_ && r.failures < WallpaperHealth::kMaxFailures && !r.blocked && !stillThisLock_;
    if (!r.active) return;
    r.fade = 0;
    r.frames = 0;
    r.fps = -1;
    r.paused = false;
    r.frozen = false;
    r.inside = false;
    r.sight = web::Sight();
    const ULONGLONG began = GetTickCount64();
    std::wstring why;
    std::vector<uint8_t> bytes;
    websettings::Document doc;
    if (!secure::ReadFileBytes(r.wallpaper.webSettings, &bytes, websettings::kMaxBytes) ||
        !websettings::Parse(std::string_view((const char *)bytes.data(), bytes.size()), &doc, &why)) {
        if (why.empty()) why = L"settings.xml cannot be read";
        Fail(r.id, why);
        return;
    }
    web::Options o;
    o.pak = r.wallpaper.webPak;
    o.page = ToUtf8(r.wallpaper.webEntry);
    // A file property's value names a file of the library, which the run is handed, open for reading.
    o.properties = websettings::Properties(doc, r.wallpaper.values, web::PageFileUrl);
    o.files = web::PageFiles(doc, r.wallpaper.values);
    o.scratch = scratch;
    o.width = r.width;
    o.height = r.height;
    o.scale = r.scale;
    o.locale = locale_;
    o.language = language_;
    // What the page stored on the lock and logon screens before, kept in the library.
    r.storage = std::make_unique<web::PageStorage>(PageStoragePath(r.id), true);
    o.storage = r.storage->Load();
    o.aside = true;
    auto host = std::make_unique<web::Host>();
    if (!host->Start(device_.Get(), o, &why)) {
        Fail(r.id, L"web.exe could not start: " + why);
        return;
    }
    r.host = std::move(host);
    r.host->SetMedia(media_);
    r.starting = true;
    r.started = GetTickCount64();
    ALOG(L"web: %s starts at %dx%d, %.2f pixels a CSS pixel, asked for in %llu ms", r.id.c_str(), r.width, r.height, r.scale,
         r.started - began);
}

bool WebWalls::Tick(bool draw, int fps) {
    bool changed = false;
    const ULONGLONG now = GetTickCount64();
    const bool hold = !draw || fps == kFpsStill;
    const int cap = fps == kFpsDisplay ? web::kMaxFps : std::clamp(fps, 1, web::kMaxFps);
    for (Run &r : runs_) {
        if (!r.host || !r.active || r.failed) continue;
        if (r.starting) {
            std::wstring why;
            const web::Host::Arrival arrival = r.host->Arrive(&why);
            if (arrival == web::Host::Arrival::Waiting) continue;
            r.starting = false;
            if (arrival == web::Host::Arrival::Failed) {
                Fail(r.id, L"web.exe could not start: " + why);
                changed = true;
                continue;
            }
            ALOG(L"web: %s: web.exe runs, %llu ms after it was asked for", r.id.c_str(), now - r.started);
            r.started = now;
        }
        // A dark display, or the cap held still: the page is told it is paused, and draws nothing;
        // half a second on, its processes are frozen, so that it does nothing at all -- no timers,
        // no sound or video going on unheard -- until it is shown again, from where it stopped.
        if (hold != r.paused) {
            r.host->SetPaused(hold);
            r.paused = hold;
        }
        r.host->Tend(now);
        if (r.host->Frozen() != r.frozen) {
            r.frozen = !r.frozen;
            ALOG(r.frozen ? L"web: %s is frozen while it is held" : L"web: %s goes on", r.id.c_str());
        }
        if (!hold && cap != r.fps) {
            r.host->SetFps(cap);
            r.fps = cap;
        }
        if (r.host->Poll()) {
            ++r.frames;
            if (r.fade) changed = true;
        }
        if (r.storage) r.storage->Tend(*r.host, now);
        if (!r.fade) {
            r.sight.Look(*r.host, now);
            if (r.sight.Shows(now)) {
                r.fade = now;
                changed = true;
                ALOG(L"web: %s shows %s %llu ms after it started, %ld frame(s)%s", r.id.c_str(),
                     r.sight.content() ? L"its page" : L"one colour all over", now - r.started, r.host->Frames(),
                     r.host->SoftwareFrames() ? L", drawn without the graphics card" : L"");
            } else if (hold) {
                r.started = now;  // the time to show something counts while it may draw
            }
        }
        if (r.fade && now - r.fade <= kFadeMs) changed = true;
        // Chromium's first start on a machine takes a while to answer; once the page shows, two seconds.
        std::wstring why;
        if (r.host->Failed(&why, r.fade ? (unsigned)kHeartbeatMs : 5000u) != web::Failure::None) {
            Fail(r.id, why);
            changed = true;
        } else if (const ULONGLONG most = r.started < kWindowsStartsMs ? kPrepareStartingMs : kPrepareMs; !r.fade && now - r.started > most) {
            const std::wstring said = r.host->Said();
            Fail(r.id, Format(L"the page showed nothing within %llu seconds", most / 1000) + (said.empty() ? std::wstring() : L" (" + said + L")"));
            changed = true;
        }
    }
    return changed;
}

Presenter::Picture WebWalls::Picture(const plan::Wallpaper &w) const {
    Presenter::Picture p;
    p.kind = Presenter::Picture::Kind::Scene;
    const auto it = byKey_.find(Key(w));
    if (it == byKey_.end()) return p;
    const Run &r = runs_[it->second];
    if (live_ && r.host && r.active && !r.failed && r.fade && r.host->View()) {
        p.scene = r.host->View();
        p.sceneW = r.width;
        p.sceneH = r.height;
        p.sceneMix = std::min(1.0f, (float)(GetTickCount64() - r.fade) / (float)kFadeMs);
    }
    return p;
}

void WebWalls::Fail(const std::wstring &id, const std::wstring &why) {
    bool active = false;
    for (const Run &r : runs_)
        if (r.id == id && r.active && !r.failed) active = true;
    if (!active) return;
    // Counted once a lock, whichever of its runs fails first.
    const int failures = health_.Blocked(id) ? health_.Failures(id) : health_.Fail(id, why);
    for (size_t i = 0; i < runs_.size(); ++i) {
        Run &r = runs_[i];
        if (r.id != id) continue;
        r.failed = true;
        r.active = false;
        r.blocked = true;
        r.failures = failures;
        if (held_ == (int)i) held_ = -1;
        EndAside(std::move(r.host), std::move(r.storage));
    }
    ALOG(L"web: %s stopped (%s); its still for this lock, consecutive failures %d", id.c_str(), why.c_str(), failures);
    if (failures >= WallpaperHealth::kMaxFailures)
        ALOG(L"web: %s disabled after three consecutive failed locks, until another wallpaper takes its place or it is tried again", id.c_str());
}

void WebWalls::FailAll(const std::wstring &why) {
    std::vector<std::wstring> ids;
    for (const Run &r : runs_) ids.push_back(r.id);
    for (const std::wstring &id : ids) Fail(id, why);
}

bool WebWalls::Static(const std::wstring &id) const {
    for (const Run &r : runs_)
        if (r.id == id && (r.failed || r.blocked || r.failures >= WallpaperHealth::kMaxFailures || stillThisLock_ ||
                           (live_ && !r.active)))
            return true;
    return false;
}

void WebWalls::Leave(Run &r) {
    if (r.active && !r.failed && r.fade) {
        ALOG(L"web: %s drew %u frame(s) this lock", r.id.c_str(), r.frames);
        health_.Played(r.id);
        r.failures = 0;
    } else if (r.active && !r.failed && r.host) {
        ALOG(r.starting ? L"web: %s ended before web.exe ran" : L"web: %s ended before its page showed anything", r.id.c_str());
    }
    r.starting = false;
    r.active = false;
    EndAside(std::move(r.host), std::move(r.storage));
}

void WebWalls::End() {
    for (Run &r : runs_) Leave(r);
    live_ = false;
    device_.Reset();
    held_ = -1;
}

bool WebWalls::Running() const {
    return std::any_of(runs_.begin(), runs_.end(), [](const Run &r) { return r.host && r.active && !r.failed; });
}

bool WebWalls::Sounds(const std::wstring &id) const {
    for (const Run &r : runs_)
        if (r.id == id && r.host && r.active && !r.failed) return true;
    return false;
}

size_t WebWalls::Audio(const std::wstring &id, float *out, size_t frames) {
    for (Run &r : runs_)
        if (r.id == id && r.host && r.active && !r.failed) {
            // Chromium mixes at 48 kHz, as the audio system plays; anything else is not played.
            if (r.host->Rate() != 48000) {
                r.host->Discard();
                return 0;
            }
            return r.host->Audio(out, frames);
        }
    return 0;
}

bool WebWalls::Listens() const {
    return std::any_of(runs_.begin(), runs_.end(), [](const Run &r) { return r.host && r.active && !r.failed && r.host->Listens(); });
}

void WebWalls::Hear(const float *left, const float *right, size_t count, float rate) {
    float levels[web::kSpectrumBands];
    if (!hearing_.Hear(left, right, count, rate, GetTickCount64(), levels)) return;
    for (Run &r : runs_)
        if (r.host && r.active && !r.failed && r.host->Listens()) r.host->Spectrum(levels);
}

void WebWalls::SetMedia(const std::string &json) {
    media_ = json;
    for (Run &r : runs_)
        if (r.host && r.active && !r.failed) r.host->SetMedia(json);
}

int WebWalls::At(POINT at, float *x, float *y) const {
    for (const Shown &s : shown_) {
        if (!PtInRect(&s.rect, at)) continue;
        const Run &r = runs_[s.run];
        // A page not yet shown, or gone, takes nothing: the still is what is there.
        if (!r.host || !r.active || r.failed || !r.fade) return -1;
        const layout::Mapping m = layout::Map(r.width, r.height, s.canvas, s.rect, s.fit, s.focus);
        const float u = ((float)(at.x - s.rect.left) + 0.5f) * m.scaleX + m.offsetX;
        const float v = ((float)(at.y - s.rect.top) + 0.5f) * m.scaleY + m.offsetY;
        if (u < 0 || u > 1 || v < 0 || v > 1) return -1;
        *x = u * (float)r.width / r.scale;
        *y = v * (float)r.height / r.scale;
        return (int)s.run;
    }
    return -1;
}

bool WebWalls::Clickable(const Run &r, float x, float y) const {
    if (!r.wallpaper.interactive) return false;
    const std::vector<web::Region> regions = r.host->Regions();
    if (regions.empty()) return true;
    return std::any_of(regions.begin(), regions.end(), [&](const web::Region &g) {
        return x >= g.x && y >= g.y && x < g.x + g.width && y < g.y + g.height;
    });
}

void WebWalls::Move(const POINT *at) {
    if (!input_) return;
    float x = 0, y = 0;
    const int hit = at ? At(*at, &x, &y) : -1;
    // A page holding a press has the pointer wherever it goes until it is let go.
    if (held_ >= 0) {
        if (hit == held_) runs_[held_].host->Pointer(web::kPointerMove, x, y);
        return;
    }
    for (size_t i = 0; i < runs_.size(); ++i) {
        Run &r = runs_[i];
        if (!r.host || r.failed) continue;
        if ((int)i == hit) {
            r.host->Pointer(web::kPointerMove, x, y);
            r.inside = true;
        } else if (r.inside) {
            r.host->Pointer(web::kPointerLeave, 0, 0);
            r.inside = false;
        }
    }
}

bool WebWalls::Down(POINT at) {
    if (!input_ || held_ >= 0) return false;
    float x = 0, y = 0;
    const int hit = At(at, &x, &y);
    if (hit < 0 || !Clickable(runs_[hit], x, y)) return false;
    Run &r = runs_[hit];
    r.host->Pointer(web::kPointerMove, x, y);
    r.host->Pointer(web::kPointerDown, x, y);
    r.inside = true;
    held_ = hit;
    return true;
}

void WebWalls::Up(POINT at) {
    if (held_ < 0) return;
    Run &r = runs_[held_];
    held_ = -1;
    if (!r.host) return;
    float x = 0, y = 0;
    // Let go off its page, the release is where the pointer last was on it.
    if (At(at, &x, &y) < 0) x = y = -1;
    r.host->Pointer(web::kPointerUp, x, y);
}

bool WebWalls::Wheel(POINT at, float notches) {
    if (!input_ || held_ >= 0) return false;
    float x = 0, y = 0;
    const int hit = At(at, &x, &y);
    if (hit < 0 || !Clickable(runs_[hit], x, y)) return false;
    runs_[hit].host->Pointer(web::kPointerWheel, x, y, notches);
    return true;
}
