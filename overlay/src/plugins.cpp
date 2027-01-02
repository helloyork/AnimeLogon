#include "plugins.h"

#include <shellscalingapi.h>

#include <algorithm>
#include <utility>
#include <vector>

#include "animelogon/log.h"
#include "animelogon/paths.h"
#include "animelogon/plugin.h"
#include "animelogon/secure.h"
#include "animelogon/settings.h"
#include "animelogon/text.h"
#include "bake.h"
#include "pluginstills.h"
#include "screen.h"
#include "stallclock.h"

using namespace animelogon;

namespace {

unsigned PrimaryDpi() {
    UINT x = 96, y = 96;
    const HMONITOR primary = MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY);
    if (FAILED(GetDpiForMonitor(primary, MDT_EFFECTIVE_DPI, &x, &y))) return 96;
    return x;
}

}  // namespace

Plugins::~Plugins() {
    JoinStill();
    engine_.Stop(500);
}

void Plugins::JoinStill() {
    if (stillWork_.joinable()) stillWork_.join();
}

void Plugins::TakeStill() {
    if (!chosen_ || stillOut_.empty() || woken_ || stillBusy_.load()) return;
    LONG sequence = 0, revision = 0;
    std::string room;
    if (!engine_.HostStill(&sequence, &revision, &room) || sequence == stillSeen_) return;
    // Another inside the gap waits for it to pass; the newest is taken then.
    const ULONGLONG now = GetTickCount64();
    if (stillAt_ && now - stillAt_ < kStillGapMs) return;
    JoinStill();
    stillSeen_ = sequence;
    stillAt_ = now;
    stillBusy_ = true;
    const Chosen c = *chosen_;
    const std::wstring out = stillOut_;
    const int width = engine_.width(), height = engine_.height();
    // Reading, writing and baking a still of the display's size takes a good part of a second: done
    // here, the lock screen would stop for it.
    stillWork_ = std::thread([this, c, out, width, height, revision, room] {
        const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        const ULONGLONG t0 = GetTickCount64();
        std::wstring path, why;
        if (!StorePluginStill(c.theme, c.id, c.version, c.values, out, width, height, revision, room, c.layers, &path, &why)) {
            ALOG(L"plugin: %s's still from the lock screen could not be taken (%s) -- the background stays", c.id.c_str(),
                 why.c_str());
        } else {
            ALOG(L"plugin: %s drew theme %s's room %S anew on the lock screen (revision %ld); its still is %s", c.id.c_str(),
                 c.theme.c_str(), room.c_str(), revision, path.substr(path.find_last_of(L'\\') + 1).c_str());
            const bool baked = bake::Refresh();
            ALOG(L"plugin: the sign-in background %s, %llu ms after the still came", baked ? L"is baked from it" : L"was already it",
                 GetTickCount64() - t0);
        }
        // The file stays: the engine may have renamed a newer still over it meanwhile, which the next
        // sequence brings. Begin deletes what is left of it before the next screen.
        if (SUCCEEDED(co)) CoUninitialize();
        stillBusy_ = false;
    });
}

void Plugins::Load() {
    std::vector<uint8_t> bytes;
    std::wstring why;
    std::string text;
    if (secure::IsTrusted(plugin::HealthPath(), &why) && secure::ReadFileBytes(plugin::HealthPath(), &bytes, 1024))
        text.assign((const char *)bytes.data(), bytes.size());
    if (healthRead_ && text == healthText_) return;
    if (healthRead_) ALOG(L"plugin: the failed locks were changed from outside -- taken as they are now");
    healthRead_ = true;
    healthText_ = std::move(text);
    plugin::Health h;
    plugin::ParseHealth(healthText_, &h);
    healthId_ = h.id;
    healthVersion_ = h.version;
    failures_ = h.failures;
}

void Plugins::Save() {
    if (!chosen_) return;
    healthId_ = chosen_->id;
    healthVersion_ = chosen_->version;
    std::string text = plugin::SerializeHealth({healthId_, healthVersion_, failures_});
    std::wstring why;
    // A development overlay is not elevated and cannot change the real store.
    if (secure::IsTrustedDirectory(paths::DataDir(), &why) &&
        secure::WriteBytes(plugin::HealthPath(), text.data(), text.size()) == ERROR_SUCCESS)
        healthText_ = std::move(text);
}

std::optional<Plugins::Chosen> Plugins::Choose(const plan::Plan &plan) {
    const plan::Display *at = nullptr;
    for (const plan::Display &d : plan.displays)
        if (d.wallpaper.source == plan::Source::Plugin && (!at || (d.primary && !at->primary))) at = &d;
    if (!at) return std::nullopt;
    Chosen c;
    c.id = at->wallpaper.id;
    c.theme = at->themeId;
    c.version = at->wallpaper.pluginVersion;
    c.dir = at->wallpaper.pluginDir;
    c.values = at->wallpaper.values;
    c.primary = at->primary;
    // The primary display's own size: the engine takes that display over at a wake. Elsewhere, what
    // the wallpaper is fitted to.
    const RECT r = at->primary ? at->rect : at->canvas;
    c.width = r.right - r.left;
    c.height = r.bottom - r.top;
    for (const plan::Display &d : plan.displays)
        if (d.wallpaper.Covering() && d.wallpaper.id == c.id) c.layers = (uint32_t)d.wallpaper.pluginLayers;
    if (at->wallpaper.Covering())
        for (const plan::Layer &l : at->wallpaper.layers) c.under |= 1u << l.channel;
    return c;
}

void Plugins::Prepare(const plan::Plan &plan) {
    Load();
    chosen_ = Choose(plan);
    if (!chosen_) {
        // A screen without it: a plugin that failed starts afresh when a theme shows it again.
        std::wstring why;
        if (!healthId_.empty() && secure::IsTrustedDirectory(paths::DataDir(), &why) && DeleteFileW(plugin::HealthPath().c_str()))
            healthText_.clear();
        healthId_.clear();
        healthVersion_.clear();
        failures_ = 0;
        return;
    }
    // Another plugin, or another version of it, starts with a clean slate.
    if (healthId_ != chosen_->id || healthVersion_ != chosen_->version) {
        failures_ = 0;
        Save();
    }
}

bool Plugins::Turn(const plan::Plan &plan, ID3D11Device *device, HWND insertAfter, int fps, RenderQuality quality,
                   const std::wstring &soundDevice) {
    const std::optional<Chosen> next = Choose(plan);
    if (!next && !chosen_) return false;
    if (next && chosen_ && next->id == chosen_->id && next->version == chosen_->version && next->dir == chosen_->dir &&
        next->theme == chosen_->theme && next->values == chosen_->values && next->primary == chosen_->primary && next->width == chosen_->width &&
        next->height == chosen_->height && next->layers == chosen_->layers && next->under == chosen_->under)
        return false;
    JoinStill();
    if (chosen_ && engine_.Started() && !partBy_) {
        if (frames_) ALOG(L"plugin: %s drew %u frames this lock", chosen_->id.c_str(), frames_);
        // It played its lock as far as that went: what ends it is not its doing.
        if (!failed_ && frames_) {
            Clear();
            Record(L"ended", L"another theme took its place");
        }
        if (starting_) {
            engine_.Stop(0);
        } else {
            engine_.AskToStop();
            partBy_ = GetTickCount64() + kPartMs;
        }
    }
    starting_ = failed_ = away_ = leftAway_ = false;
    fade_ = lastFrame_ = 0;
    frames_ = 0;
    Prepare(plan);
    after_ = nullptr;
    if (!chosen_) return true;
    const Microsoft::WRL::ComPtr<ID3D11Device> on = device;
    after_ = [this, on, insertAfter, fps, quality, soundDevice] { Begin(on.Get(), insertAfter, fps, quality, soundDevice); };
    if (!partBy_) std::exchange(after_, nullptr)();
    return true;
}

void Plugins::ComeBackOver(bool on) {
    if (watching_) engine_.ComeBackOver(on);
}

void Plugins::Replace(ID3D11Device *device, HWND insertAfter, int fps, RenderQuality quality, const std::wstring &soundDevice) {
    if (!engine_.Started()) {
        Begin(device, insertAfter, fps, quality, soundDevice);
        return;
    }
    // It had the password screen without failing there: that lock went well.
    if (watching_) Clear();
    ALOG(L"plugin: the screen is back over the password screen -- the engine beneath it is asked to leave");
    watching_ = idle_ = false;
    live_ = true;
    starting_ = failed_ = woken_ = tookOver_ = away_ = leftAway_ = false;
    fade_ = lastFrame_ = 0;
    frames_ = 0;
    engine_.AskToStop();
    partBy_ = GetTickCount64() + kPartMs;
    const Microsoft::WRL::ComPtr<ID3D11Device> on = device;
    after_ = [this, on, insertAfter, fps, quality, soundDevice] { Begin(on.Get(), insertAfter, fps, quality, soundDevice); };
}

void Plugins::Begin(ID3D11Device *device, HWND insertAfter, int fps, RenderQuality quality, const std::wstring &soundDevice) {
    JoinStill();
    partBy_ = 0;
    after_ = nullptr;
    live_ = true;
    failed_ = woken_ = tookOver_ = false;
    fade_ = lastFrame_ = wokeAt_ = 0;
    frames_ = 0;
    away_ = leftAway_ = starting_ = false;
    stillOut_.clear();
    stillSeen_ = 0;
    stillAt_ = 0;
    // An engine still watched from the screen before -- back at its idle picture, or locked again
    // before it left -- goes first. It had the password screen without failing there: that lock went
    // well. (Prepare has already reset the count if this screen shows another plugin or version.)
    if (engine_.Started()) {
        ALOG(L"plugin: the engine from the screen before is still there%s -- stopping it", idle_ ? L", at its idle picture" : L"");
        engine_.Stop(1000);
        if (watching_) Clear();
    }
    watching_ = idle_ = false;
    if (!chosen_) return;
    const Chosen &c = *chosen_;
    if (failures_ >= plugin::kMaxFailures) {
        ALOG(L"plugin: %s %s failed three locks in a row -- its still only, until it is tried again from the settings app, "
             L"or another version or theme", c.id.c_str(), c.version.c_str());
        failed_ = true;
        return;
    }
    if (fps == kFpsStill) {
        ALOG(L"plugin: %s shows its still, as the frame rate setting for this power state asks", c.id.c_str());
        failed_ = true;
        return;
    }
    // Turned off in the settings app's list of plugins: nothing of it runs.
    const std::vector<std::wstring> off = animelogon::LoadSettings(false).disabledPlugins;
    if (std::find(off.begin(), off.end(), c.id) != off.end()) {
        ALOG(L"plugin: %s is disabled -- its still shows", c.id.c_str());
        failed_ = true;
        return;
    }
    plugin::Manifest m;
    std::wstring why;
    // How long the check of the installed plugin takes, which the screen waits for: logged below.
    LARGE_INTEGER frequency{}, before{}, after{};
    QueryPerformanceFrequency(&frequency);
    QueryPerformanceCounter(&before);
    const bool whole = plugin::CheckInstalled(c.dir, &m, &why);
    QueryPerformanceCounter(&after);
    const double checkMs = frequency.QuadPart ? (after.QuadPart - before.QuadPart) * 1000.0 / frequency.QuadPart : 0.0;
    if (!whole) {
        ALOG(L"plugin: %s cannot be started (%s) -- its still shows", c.id.c_str(), why.c_str());
        failed_ = true;
        Record(L"refused", why);
        return;
    }
    if (m.id != c.id || m.version != c.version) {
        ALOG(L"plugin: %s changed under the theme (now %s %s) -- its still shows", c.id.c_str(), m.id.c_str(), m.version.c_str());
        failed_ = true;
        Record(L"refused", L"changed under the theme, now " + m.id + L" " + m.version);
        return;
    }
    std::vector<std::wstring> dropped;
    plugin::Launch l;
    l.values = plugin::EngineValues(m, c.values, &dropped, plugin::LibraryFilePath);
    for (const std::wstring &key : dropped)
        ALOG(L"plugin: %s: the theme's value for %s is not one it takes, or names a file the library does not have -- dropped",
             c.id.c_str(), key.c_str());
    l.exe = plugin::LocalPath(c.dir, m.engine);
    l.package = c.dir;
    l.state = plugin::StateDir(c.id, c.theme);  // with the room prepare mode queued (pluginstills.h)
    l.log = paths::LogPath((L"plugin-" + c.id + L".log").c_str());
    l.mode = pluginipc::Mode::Host;
    l.width = c.width;
    l.height = c.height;
    // Where the theme puts the plugin's parts, on the primary display it draws for.
    l.parts = plugin::EngineParts(m, c.values, l.width, l.height);
    for (const pluginipc::Part &p : l.parts)
        ALOG(L"plugin: %s: part %S %s", c.id.c_str(), p.id,
             p.flags & pluginipc::kPartPlaced ? Format(L"placed at %d,%d %dx%d", p.box.x, p.box.y, p.box.w, p.box.h).c_str()
                                              : L"placed by the engine");
    l.layers = c.layers;
    l.under = c.under;
    l.dpi = PrimaryDpi();
    l.fps = fps == kFpsDisplay ? 0.0f : (float)fps;
    l.quality = (uint32_t)quality;
    l.insertAfter = (uint64_t)(uintptr_t)insertAfter;
    l.soundDevice = soundDevice;
    if (!paths::CreateDirectories(l.state)) {
        ALOG(L"plugin: %s: its state directory cannot be made (%lu) -- its still shows", c.id.c_str(), GetLastError());
        failed_ = true;
        return;
    }
    // Where it may write a fresh still before the wake; one left from an earlier screen is not this one's.
    l.stillOut = l.state + L"\\" + kHostStillName;
    DeleteFileW(l.stillOut.c_str());
    for (const wchar_t *suffix : pluginipc::kCoverSuffixes) DeleteFileW((l.stillOut + suffix).c_str());
    l.aside = true;
    startedAt_ = lastTick_ = GetTickCount64();
    if (!engine_.Start(device, l, &why)) {
        Fail(L"failed", why, true);
        return;
    }
    starting_ = true;
    stillOut_ = l.stillOut;
    // The room prepare mode queued for this theme, which the still shows (pluginstills.h): the first
    // frame's room should be it.
    plugin::Room queued;
    const std::wstring room = plugin::ReadRoom(c.id, c.theme, &queued)
                                  ? Format(L"room %S queued, revision %ld", queued.name.c_str(), queued.revision)
                                  : std::wstring(L"no room prepared yet");
    ALOG(L"plugin: %s %s starts for theme %s (%dx%d at %u dpi, frame rate cap %s; %s; its sound %s; checked in %.1f ms)",
         c.id.c_str(), c.version.c_str(), c.theme.c_str(), c.width, c.height, l.dpi,
         l.fps > 0 ? Format(L"%g", l.fps).c_str() : L"the display's", room.c_str(),
         soundDevice.empty() ? L"where the engine picks" : L"to the output chosen in the settings while it is there", checkMs);
}

bool Plugins::Arrived(ULONGLONG now) {
    std::wstring why;
    switch (engine_.Arrive(&why)) {
    case plugin::Engine::Arrival::Waiting: return false;
    case plugin::Engine::Arrival::Failed: Fail(L"failed", why, true); return false;
    default: break;
    }
    starting_ = false;
    ALOG(L"plugin: engine %lu runs, %llu ms after it was asked for", engine_.pid(), now - startedAt_);
    startedAt_ = lastTick_ = now;
    return true;
}

void Plugins::Count() {
    failures_ = std::min(plugin::kMaxFailures, failures_ + 1);
    Save();
}

void Plugins::Clear() {
    if (!failures_) return;
    failures_ = 0;
    Save();
}

void Plugins::Fail(const wchar_t *how, const std::wstring &why, bool counted) {
    if (failed_ || !chosen_) return;
    failed_ = true;
    starting_ = false;
    after_ = nullptr;
    if (engine_.Started()) engine_.Stop(200);
    if (counted) Count();
    ALOG(L"plugin: %s stopped (%s) -- its still for the rest of this lock%s", chosen_->id.c_str(), why.c_str(),
         counted ? Format(L"; failed locks in a row %d", failures_).c_str() : L"; not counted");
    if (*how) Record(how, why);
}

void Plugins::Record(const wchar_t *how, const std::wstring &what) {
    if (!chosen_) return;
    plugin::Run run;
    run.version = chosen_->version;
    run.how = how;
    run.failures = failures_;
    run.what = what;
    // A development overlay is not elevated and cannot change the real store.
    if (!plugin::RecordRun(chosen_->id, run)) ALOG(L"plugin: how %s's run ended could not be recorded", chosen_->id.c_str());
}

// The graphics device going is not the plugin's doing: not recorded as its end, but counted, unless its
// engine did not run yet.
void Plugins::FailAll(const std::wstring &why) { Fail(L"", why, !starting_); }

bool Plugins::Tick(bool displayOn, bool onGlass) {
    if (live_ && partBy_) {
        if (!engine_.Exited(nullptr) && GetTickCount64() < partBy_) return false;
        engine_.Stop(0);
        partBy_ = 0;
        if (after_) std::exchange(after_, nullptr)();
    }
    if (!live_ || failed_ || !engine_.Started()) return false;
    const ULONGLONG now = GetTickCount64();
    if (starting_ && !Arrived(now)) return failed_;
    // The time the display is dark does not count towards the first frame: the engine draws nothing then.
    if (!displayOn) startedAt_ += now - lastTick_;
    // Nor does a turn of the loop seconds after the one before: the whole machine was stopped, the engine
    // with it (stallclock.h). The wait for its next frame starts again.
    else if (now - lastTick_ > stallclock::kAwayMs) {
        startedAt_ += now - lastTick_;
        if (fade_) {
            lastFrame_ = now;
            ALOG(L"plugin: %llu ms passed between two turns of the loop (the machine or this process stopped) -- the wait for "
                 L"the engine's next frame starts again", now - lastTick_);
        }
    }
    lastTick_ = now;
    bool changed = false;
    if (engine_.Poll()) {
        lastFrame_ = now;
        ++frames_;
        changed = true;
        if (!fade_) {
            fade_ = now;
            ALOG(L"plugin: first frame %llu ms after the engine started (room %S)", now - startedAt_, engine_.room().c_str());
        }
    }
    if (fade_ && now - fade_ < kFadeMs) changed = true;
    DWORD code = 0;
    if (engine_.Exited(&code)) {
        // Once it has taken the screen over the engine may leave whenever it likes, even while ours are
        // still fading out over its window: End deals with that, and the frame it gave last stays under
        // the fade until then. (Handing has not always seen the takeover yet within the same tick.)
        if (tookOver_ || (woken_ && engine_.TookOver())) return changed;
        // Read anew: `onGlass` may be from before the desktops changed.
        if (plugin::MayHaveLeftWithTheScreen(code, woken_, onGlass && screen::InputDesktopIsSecure())) {
            leftAway_ = failed_ = true;
            engine_.Stop(0);
            ALOG(L"plugin: the engine left with another desktop in front (exit %s) -- how this lock ends tells whether it failed",
                 plugin::DescribeExit(code).c_str());
            return true;
        }
        Fail(L"exited", L"the engine exited, " + plugin::DescribeExit(code), true);
        return true;
    }
    if (engine_.state() == pluginipc::kFailed) {
        const std::wstring error = engine_.error();
        Fail(L"failed", L"the engine failed: " + (error.empty() ? std::wstring(L"no reason given") : error), true);
        return true;
    }
    // Woken, the engine draws into its own window, not the textures: Handing() watches it then.
    if (woken_) return changed;
    TakeStill();
    if (fade_ && onGlass == away_) {
        away_ = !onGlass;
        ALOG(away_ ? L"plugin: another desktop is in front (Windows' own lock screen?) -- the engine's frames are not waited for"
                   : L"plugin: the logon desktop is in front again -- the engine's frames are waited for");
    }
    // An engine draws nothing that nobody can see: with the display dark, or with another desktop in
    // front of the logon screen's.
    if (!displayOn || !onGlass) {
        lastFrame_ = now;
        return changed;
    }
    if (!fade_ && now - startedAt_ > kFirstFrameMs) {
        Fail(L"stalled", Format(L"no first frame within %llu s", kFirstFrameMs / 1000), false);
        return true;
    }
    if (fade_ && now - lastFrame_ > kStallMs) {
        Fail(L"stalled", Format(L"no new frame for %llu s", kStallMs / 1000), true);
        return true;
    }
    return changed;
}

Presenter::Picture Plugins::Picture(const plan::Wallpaper &w) const {
    Presenter::Picture p;
    p.kind = Presenter::Picture::Kind::Scene;  // the still, with the frames over it
    if (!live_ || failed_ || !chosen_ || w.id != chosen_->id) return p;
    // Over a still without its layers' cover, the components under them come in with the frames, which have it.
    p.covered = fade_ ? std::min(1.0f, (float)(GetTickCount64() - fade_) / (float)kFadeMs) : 0.0f;
    if (!fade_) return p;
    p.scene = engine_.Back();
    p.front = engine_.Front();
    for (uint32_t n = 0; n < pluginipc::kCovers; ++n) p.cover[n] = engine_.Cover(n);
    p.sceneW = engine_.width();
    p.sceneH = engine_.height();
    p.sceneMix = p.covered;
    return p;
}

bool Plugins::HasComponents() const { return tookOver_ && engine_.HasFurniture(); }

DWORD Plugins::EnginePid() const { return engine_.Started() ? engine_.pid() : 0; }

void Plugins::SetSoundLevel(float level, float voice) {
    if (!engine_.Started()) return;
    engine_.SetSoundLevel(level);
    engine_.SetVoiceLevel(voice);
}

bool Plugins::FirstFrameDue() const { return live_ && !failed_ && !partBy_ && engine_.Started() && !fade_; }

bool Plugins::Drawing() const { return live_ && !failed_ && chosen_ && chosen_->primary && fade_ && engine_.Started(); }

bool Plugins::Wake(Presenter &presenter) {
    after_ = nullptr;  // none starts any more
    if (starting_) {
        starting_ = false;
        failed_ = true;  // the still, as far as the screen's own wake shows it
        engine_.Stop(0);
        ALOG(L"plugin: woken %llu ms after the engine was asked for, before it ran -- the screen gives way without it",
             GetTickCount64() - startedAt_);
    }
    if (!Drawing() || woken_) return false;
    woken_ = true;
    wokeAt_ = GetTickCount64();
    engine_.Wake([](IDXGISurface *surface, UINT width, UINT height, int under, void *context) {
        static_cast<Presenter *>(context)->DrawPrimaryComponents(surface, width, height, under);
    }, &presenter);
    ALOG(L"plugin: woken -- the engine takes the screen over");
    return true;
}

Plugins::Handover Plugins::Handing() {
    if (!woken_) return Handover::Failed;
    if (tookOver_ || engine_.TookOver()) {
        if (!tookOver_) ALOG(L"plugin: the engine took the screen over %llu ms after the wake", GetTickCount64() - wokeAt_);
        tookOver_ = true;
        return Handover::TookOver;
    }
    DWORD code = 0;
    if (failed_ || !engine_.Started()) return Handover::Failed;
    if (engine_.Exited(&code)) {
        Fail(L"exited", L"the engine exited before taking the screen over, " + plugin::DescribeExit(code), true);
        return Handover::Failed;
    }
    if (engine_.state() == pluginipc::kFailed) {
        Fail(L"failed", L"the engine failed at the wake: " + engine_.error(), true);
        return Handover::Failed;
    }
    if (GetTickCount64() - wokeAt_ > kHandoverMs) {
        Fail(L"handover", Format(L"the engine did not take the screen over within %llu ms", kHandoverMs), true);
        return Handover::Failed;
    }
    return Handover::Waiting;
}

void Plugins::End(bool logonGone) {
    if (!live_) return;
    live_ = false;
    if (partBy_) {
        // Its lock ended already.
        engine_.Stop(200);
        partBy_ = 0;
        after_ = nullptr;
    }
    // A still being taken goes on into the library and the background before the screen's end does.
    JoinStill();
    if (chosen_ && frames_) ALOG(L"plugin: %s drew %u frames this lock", chosen_->id.c_str(), frames_);
    if (starting_)
        ALOG(L"plugin: the screen ended %llu ms after the engine was asked for, before it ran", GetTickCount64() - startedAt_);
    starting_ = false;
    // Whether this lock ends the run of failures or adds to it: once the engine has stopped (here), or
    // left the password screen (Left, Tend). Failing there counts as failing before the wake does.
    DWORD code = 0;
    if (leftAway_ && logonGone) {
        ALOG(L"plugin: the engine had left because the logon screen went, as it may");
        if (frames_) {
            Clear();
            Record(L"ended", L"left with the logon screen");
        }
    } else if (leftAway_) {
        Count();
        ALOG(L"plugin: the engine had left a screen that was still locked -- counted as a failed lock; failed locks in a row %d",
             failures_);
        Record(L"exited", L"the engine exited, " + plugin::DescribeExit(pluginipc::kExitNotWoken));
    } else if (tookOver_ && !failed_ && engine_.Exited(&code)) {
        // It took the screen over and left again before ours had faded out over its window.
        Left(code, L"as the lock screen faded out");
    } else if (tookOver_ && !failed_ && engine_.Started()) {
        watching_ = true;
        idle_ = false;
        beat_ = engine_.heartbeat();
        beatAt_ = tendAt_ = GetTickCount64();
        usedAt_ = 0;
        ALOG(L"plugin: the engine has the password screen -- watching its heartbeat");
    } else if (engine_.Started()) {
        engine_.Stop(1000);
        // Stopped with the logon screen, as it should be.
        if (chosen_ && !failed_ && frames_) {
            Clear();
            Record(L"ended", L"stopped with the logon screen");
        }
    }
}

void Plugins::Left(DWORD code, const wchar_t *where) {
    const bool may = plugin::LeftAsItMay(code);
    if (may) Clear(); else Count();
    ALOG(L"plugin: the engine left %s (exit %s)%s", where, plugin::DescribeExit(code).c_str(),
         may ? L"" : Format(L" -- counted as a failed lock; failed locks in a row %d", failures_).c_str());
    engine_.Stop(0);
    watching_ = false;
    Record(may ? L"ended" : L"exited", std::wstring(L"left ") + where + L", " + plugin::DescribeExit(code));
}

void Plugins::Tend(bool used) {
    if (!watching_) return;
    const ULONGLONG now = GetTickCount64();
    // A long gap between two looks is the machine having slept, not the engine stuck.
    if (now - tendAt_ > 2000) beatAt_ = now;
    tendAt_ = now;
    DWORD code = 0;
    if (engine_.Exited(&code)) {
        Left(code, L"the password screen");
        return;
    }
    const LONG beat = engine_.heartbeat();
    if (beat != beat_) {
        beat_ = beat;
        beatAt_ = now;
    } else if (now - beatAt_ > kHeartbeatMs) {
        engine_.Kill();
        Count();
        ALOG(L"plugin: no heartbeat from the engine for %llu s -- ending it, so Windows' own sign-in shows; failed locks in a row %d",
             kHeartbeatMs / 1000, failures_);
        watching_ = false;
        Record(L"unresponsive", Format(L"no heartbeat for %llu s on the password screen", kHeartbeatMs / 1000));
        return;
    }
    if (!idle_ && !used && engine_.state() == pluginipc::kIdle) {
        idle_ = true;
        ALOG(L"plugin: nobody came to the password screen and the engine is back at its idle picture -- covering the screen again");
    }
    if (!used) {
        usedAt_ = 0;
    } else if (!usedAt_) {
        usedAt_ = now;
    } else if (now - usedAt_ > kAfterUseMs) {
        ALOG(L"plugin: the engine is still running %llu s after the screen was used -- stopping it", kAfterUseMs / 1000);
        engine_.Stop(1000);
        watching_ = false;
        Clear();
        Record(L"ended", Format(L"still running %llu s after the sign-in, stopped", kAfterUseMs / 1000));
    }
}
