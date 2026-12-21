// The theme rotation as the overlay turns it: the theme list moved on from the parked wait while the
// session is in use, which theme a logon screen shows and was shown (shown.ini), and the theme of
// another time period, made ready off the main thread for a screen that is up.

#include "overlay.h"

#include <mutex>
#include <random>
#include <system_error>
#include <thread>

#include "animelogon/log.h"
#include "animelogon/monitors.h"
#include "animelogon/paths.h"
#include "animelogon/resolve.h"
#include "animelogon/theme.h"

#include "bake.h"

namespace overlay {

// The theme list the logon screen moves through (rotation.h): one look, from the parked wait while
// the session at the console is in use. A move made here comes before the next logon screen, and
// the bake that follows it gives the agent the new sign-in picture to set while the desktop is up.
// The lists of `settings` with the themes that are installed.
animelogon::rotation::Lists InstalledOf(const animelogon::Settings &settings) {
    return animelogon::rotation::Playable(settings, [](const std::wstring &id) {
        if (id == L"default") return true;
        animelogon::theme::Theme theme;
        std::wstring why;
        return animelogon::DiskStore().LoadTheme(id, &theme, &why);
    });
}

// The same, looked at again once a minute or when settings.ini changes: reading every theme.xml at each
// look would be most of the work.
const animelogon::rotation::Lists &PlayableNow(const animelogon::Settings &settings) {
    static animelogon::rotation::Lists playable;
    static parkedplan::Stamp playableFor;
    static ULONGLONG playableAt = 0;
    const parkedplan::Stamp stamp = parkedplan::StampOf(animelogon::paths::SettingsPath());
    if (!playableAt || stamp != playableFor || GetTickCount64() - playableAt > 60000) {
        playable = InstalledOf(settings);
        playableFor = stamp;
        playableAt = GetTickCount64();
    }
    return playable;
}

// A number below `n`, for the shuffle. On any thread.
size_t RandomBelow(size_t n) {
    static std::mutex one;
    static std::mt19937 random{std::random_device{}()};
    std::lock_guard<std::mutex> hold(one);
    return (size_t)(random() % n);
}

void TurnRotation() {
    const animelogon::Settings settings = animelogon::LoadSettings(false);
    // Turned on again, it starts from the theme in use (rotation.h): noted once when it is off.
    static bool paused = false;
    if (!settings.rotation) {
        animelogon::rotation::State state;
        if (!paused && animelogon::rotation::Load(&state) && animelogon::rotation::Pause(&state)) {
            const DWORD e = animelogon::rotation::Save(state);
            if (e != ERROR_SUCCESS) ALOG(L"rotation: rotation.ini could not be written (%lu)", e);
        }
        paused = true;
        return;
    }
    paused = false;
    animelogon::rotation::State state;
    animelogon::rotation::Load(&state);
    bool moved = false;
    if (!animelogon::rotation::Advance(settings, PlayableNow(settings), animelogon::rotation::ClockNow(), &state, &moved, RandomBelow))
        return;
    const DWORD e = animelogon::rotation::Save(state);
    if (e != ERROR_SUCCESS) ALOG(L"rotation: rotation.ini could not be written (%lu)", e);
    else if (moved) ALOG(L"rotation: the logon screen now shows theme %s", animelogon::rotation::Shown(settings, state).c_str());
}

// Which theme this logon screen shows, for the greeting the signed-in person's agent plays once they
// reach their desktop: the theme seen here last, whatever the rotation does after. Noted in shown.ini.
animelogon::shown::Shown ShownBy(const plan::Plan &plan) {
    animelogon::shown::Shown s;
    s.session = g_overlay.session;
    s.at = animelogon::rotation::Now();
    for (const plan::Display &d : plan.displays)
        if (d.primary || s.theme.empty()) s.theme = d.themeId;
    return s;
}

void NoteShown(const animelogon::shown::Shown &s) {
    if (s.theme.empty()) return;
    const DWORD e = animelogon::shown::Save(s);
    if (e != ERROR_SUCCESS) ALOG(L"overlay: shown.ini could not be written (%lu)", e);
}

std::shared_ptr<TurnRecord> g_turnRecord;

bool RecordingTurn() { return g_turnRecord && g_turnRecord->done && WaitForSingleObject(g_turnRecord->done, 0) == WAIT_TIMEOUT; }

void RecordTurn(const animelogon::rotation::State &state, const animelogon::shown::Shown &shown, bool bakes) {
    const auto record = g_turnRecord = std::make_shared<TurnRecord>();
    const auto write = [record, state, shown, bakes] {
        const ULONGLONG began = GetTickCount64();
        const DWORD e = animelogon::rotation::Save(state);
        if (e != ERROR_SUCCESS) ALOG(L"rotation: rotation.ini could not be written (%lu)", e);
        SetEvent(record->saved);
        NoteShown(shown);
        if (bakes) {
            const bool baked = bake::Refresh();
            ALOG(L"rotation: the sign-in background %s, %llu ms after the theme came up", baked ? L"follows" : L"was already the theme's",
                 GetTickCount64() - began);
        }
        SetEvent(record->done);
    };
    try {
        std::thread([write] {
            SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
            const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            write();
            if (SUCCEEDED(com)) CoUninitialize();
        }).detach();
    } catch (const std::system_error &) {
        write();
    }
}

// What settings.ini and rotation.ini look like together: the theme shown changes with either.
parkedplan::Stamp ShownStamp() {
    const parkedplan::Stamp s = parkedplan::StampOf(animelogon::paths::SettingsPath());
    const parkedplan::Stamp r = parkedplan::StampOf(animelogon::rotation::Path());
    parkedplan::Stamp both;
    both.exists = s.exists || r.exists;
    both.written = s.written ^ (r.written * 0x9E3779B97F4A7C15ull);
    both.bytes = s.bytes + (r.bytes << 32);
    return both;
}

std::atomic<int> g_comings{0};

void MakeReady(Coming &c) {
    const animelogon::Settings settings = animelogon::LoadSettings(false);
    animelogon::rotation::Load(&c.state);
    bool moved = false;
    if (!animelogon::rotation::TurnPeriod(settings, InstalledOf(settings), animelogon::rotation::ClockNow(), &c.state, &moved, RandomBelow))
        return;
    c.turned = true;
    c.others = settings.otherDisplays;
    c.plan = plan::Build(animelogon::rotation::WithShown(settings, c.state), animelogon::EnumerateMonitors(), animelogon::DiskStore());
    if (c.windowed) c.plan = WindowedPlan(std::move(c.plan));
    c.fits = c.plan.displays.size() == c.on.size();
    for (size_t i = 0; c.fits && i < c.on.size(); ++i)
        c.fits = c.plan.displays[i].monitorKey == c.on[i].monitor && EqualRect(&c.plan.displays[i].rect, &c.on[i].rect);
    if (!c.fits) return;
    for (size_t i = 0; i < c.on.size(); ++i)
        if (c.plan.displays[i].themeId != c.on[i].theme || !EqualRect(&c.plan.displays[i].canvas, &c.on[i].canvas)) c.changes.push_back(i);
    for (size_t i : c.changes) {
        const plan::Wallpaper &w = c.plan.displays[i].wallpaper;
        if (!HasVideo(w) || c.playing.count(w.id) || c.videos.count(w.id) || c.unplayable.count(w.id)) continue;
        auto player = std::make_shared<VideoPlayer>();
        if (!OpenVideo(*player, w, c.device.Get(), c.manager.Get())) {
            c.unplayable.insert(w.id);
            continue;
        }
        // Starting a decoder can keep the graphics card busy for a moment, which is not to fall into the fade.
        player->Settle();
        c.videos[w.id] = std::move(player);
    }
}

// False when there is no thread for it.
bool StartMaking(const std::shared_ptr<Coming> &coming) {
    ++g_comings;
    try {
        std::thread([c = coming]() mutable {
            SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
            const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            MakeReady(*c);
            c->made.store(true);
            c.reset();  // the last to hold it closes its videos, here too before COM goes
            if (SUCCEEDED(com)) CoUninitialize();
            --g_comings;
        }).detach();
        return true;
    } catch (const std::system_error &) {
        --g_comings;
        return false;
    }
}

}  // namespace overlay
