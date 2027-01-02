// What overlay.exe's own source files share: the options it was started with, how an appearance ended,
// the state it keeps between and during appearances, and what each of its files offers the others.
// Everything here is in namespace `overlay`; wmain (overlay.cpp) is the way in.
#pragma once

#include <windows.h>
#include <d3d11.h>
#include <mfobjects.h>
#include <wrl/client.h>

#include <atomic>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "animelogon/rotation.h"
#include "animelogon/settings.h"
#include "animelogon/shown.h"

#include "audio.h"
#include "componentlayer.h"
#include "mediacontrol.h"
#include "momentstills.h"
#include "otherdisplays.h"
#include "overlayexit.h"
#include "parkedplan.h"
#include "plan.h"
#include "player.h"
#include "plugins.h"
#include "pluginstills.h"
#include "presenter.h"
#include "press.h"
#include "scenes.h"
#include "scenestills.h"
#include "servicecalls.h"
#include "stillpace.h"
#include "systemcontrol.h"
#include "wake.h"
#include "watchdog.h"
#include "webstills.h"
#include "webwalls.h"

namespace animelogon::front {
class Screen;
}

namespace overlay {

constexpr wchar_t kWindowClass[] = L"AnimeLogonOverlay";
constexpr int kRescueHotkeyId = 0xA10E;  // Ctrl+Alt+F11
constexpr int kReturnHotkeyId = 0xA10F;  // `password_return_key` (passwordreturn.h)
// Exit code telling the launcher to start the next overlay parked (see kDismissedFlag); the
// watchdog's too (overlayexit.h).
constexpr int kExitDismissed = (int)overlayexit::kDismissed;

struct Options {
    bool windowed = false;   // run on the ordinary desktop, for development
    bool now = false;        // skip the parked wait for a logon screen
    bool dismissed = false;  // the previous overlay was waved away: wait for the screen to be used
    bool still = false;      // with --windowed: input does not wake it, for screenshots
    bool hadUser = false;    // the launcher has seen somebody signed in to this session
    int seconds = 0;         // exit after this many seconds, for testing; 0 is forever
    // For testing the watchdog: the frame loop stops for good this many seconds after the screen is
    // up (0: never), with the graphics card given more than it can do if `stallGpu` (Stall).
    int stallAfter = 0;
    bool stallGpu = false;
    std::wstring sandbox;    // with --windowed: the folder that stands for ProgramData and LocalAppData (paths::UseSandbox)
    std::wstring bakePreview;  // write the sign-in background this would bake there, and exit
    std::wstring stillsPreview;  // write the other displays' stills into this directory, and exit
};

// Why a live appearance ended, and so what to do next.
enum class LiveEnd {
    Leave,      // the service is stopping, shutting down, paused, or the device was lost: exit
    Dismissed,  // somebody arrived (or there was nothing to show): park until the screen is used
    LogonGone,  // the logon screen went away on its own: park for the next lock
    Rebuild,    // the displays changed under it and could not be laid out in place: go live again
    NoDisplays, // no display to cover: park, not dismissed, until one comes back
};

struct Overlay {
    HWND inputWindow = nullptr;  // the primary window, which owns raw input and the hotkey
    wake::Intent intent;
    bool woke = false;
    bool keyhookOn = false;
    double fadeStart = 0.0;  // when it was woken, in PreciseSeconds()
    // Woken, but the wake transition waits: a plugin's engine is being handed the screen (plugins.h).
    bool holdFade = false;
    // The password screen is covered again after a wake, by its key or by nobody using it
    // (passwordreturn.h): the next appearance comes in as the theme's wake transition played backwards.
    bool returning = false;
    bool returnAsked = false;  // the key was pressed
    HWND notify = nullptr;     // the window that is there between appearances too, never shown
    bool displayOn = true;
    ULONGLONG displayOffAt = 0;
    DWORD displayOffInput = 0;
    bool leaving = false;        // the service stopping or the rescue key asked us to go
    bool endingSession = false;  // WM_ENDSESSION for a shutdown arrived (see GoingDown)
    bool displaysChanged = false; // a resolution, scale or monitor change while live
    // The appearance ended to be laid out again from the start for a display change (not for
    // another theme components asked for): see kStillThereMs.
    bool rebuildForDisplays = false;
    DWORD session = 0xFFFFFFFF;
    bool lockNotified = false;   // WTS_SESSION_LOCK seen, and no unlock or logon since
    bool hadUser = false;        // somebody has been signed in to this session
    ULONGLONG seenAt = 0;        // when the parked wait saw the logon screen
    // What components asked of the wallpaper for as long as this screen is up (alc::WallpaperAction):
    // the music's level and whether it is muted.
    float wallpaperLevel = 1.0f;
    bool wallpaperMute = false;
    LUID card{};  // the graphics card the device was asked for (lockgpu.h); zero for Windows' default
};

// The display's power state (GUID_CONSOLE_DISPLAY_STATE), as WM_POWERBROADCAST reports it.
const GUID kConsoleDisplayState = {0x6fe69556, 0x704a, 0x47a0, {0x8f, 0x24, 0xc2, 0x8d, 0x93, 0x6f, 0xda, 0x47}};

// --- overlaystate.cpp: the state kept between and during appearances ------------------------------
extern Overlay g_overlay;
extern OtherDisplays g_otherDisplays;
extern SceneStills g_sceneStills;
extern MomentStills g_momentStills;
extern PluginStills g_pluginStills;
extern WebStills g_webStills;
extern stillpace::Display g_stillsDisplay;
extern AudioSystem g_music;
extern std::wstring g_musicTrack;
extern bool g_musicToDesktop;
extern bool g_still;  // --windowed --still: input does not wake it

void PublishDismissed(bool on);
double PreciseSeconds();
bool GoingDown();
void Wake(const wchar_t *how);
float WakeSeconds(const plan::Plan &plan);
void HoldReturnKey(bool wanted, bool dismissed, bool used);
float WakeProgress(const plan::Plan &plan, double at);
bool InputSinceDark();
bool PumpMessages();
bool LoadStill(Presenter &presenter);
double RefreshSeconds();

// --- overlaywatchdog.cpp: the watchdog, its test stall, and ending the process on a crash ----------
extern std::atomic<bool> g_watched;
extern bool g_development;  // --windowed: the launcher is left alone
void Beat();
void Watch(ULONGLONG limit, const wchar_t *phase);
[[noreturn]] void Stall(Presenter &presenter, bool gpu);
void StartWatchdog();
void EndOnCrash();

// --- overlayinput.cpp: the input of a live screen, and the window procedure ------------------------
// For each instance (ComponentLayer's index) the component it places, its id in its theme, and that
// theme (g_pressCallers).
struct PressCaller {
    std::wstring component, instance, theme;
};
extern press::Router g_press;
extern Presenter *g_pressPresenter;
extern ComponentLayer *g_pressLayer;
extern UINT32 g_pressPointer;
extern SystemControl *g_pressSystem;
extern MediaControl *g_pressMedia;
extern ServiceCalls *g_pressCalls;
extern std::vector<PressCaller> g_pressCallers;
extern std::map<DWORD, press::Outcome> g_pressKeys;
extern animelogon::front::Screen *g_pressFronts;
extern WebWalls *g_webs;
extern UINT32 g_webPointer;
extern std::vector<std::pair<RECT, std::wstring>> g_webThemes;
extern std::map<std::wstring, ULONGLONG> g_touched;
bool Pressing();
void Act(const press::Outcome &o, const wchar_t *what, bool key = false, bool script = false, bool event = false);
bool RouteRaw(RAWINPUT &input, DWORD tick);
void SettlePointer();
LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

// --- overlayrotation.cpp: the theme list, what was shown, and the theme a screen turns to ----------
// What is written once the logon screen shows another time period's theme: where the rotation has got to,
// then shown.ini and the sign-in background, which the agent has Windows draw behind the password box
// within a second or two. On a thread of its own: the screen is fading from one theme to the other.
struct TurnRecord {
    HANDLE saved = CreateEventW(nullptr, TRUE, FALSE, nullptr);  // rotation.ini is
    HANDLE done = CreateEventW(nullptr, TRUE, FALSE, nullptr);   // all of it is
    TurnRecord() = default;
    TurnRecord(const TurnRecord &) = delete;
    TurnRecord &operator=(const TurnRecord &) = delete;
    ~TurnRecord() {
        if (saved) CloseHandle(saved);
        if (done) CloseHandle(done);
    }
};
extern std::shared_ptr<TurnRecord> g_turnRecord;  // the latest

// The theme of the time period now in force, made ready for a logon screen that shows another: which it
// is, what the displays show then, and the videos of that. All of it takes a while -- every file is
// checked, a video is opened up to its first frame -- and the screen goes on meanwhile, so it is done on a
// thread of its own.
struct Coming {
    // What the screen shows as it is asked for: each display's place and theme, and the videos it has open.
    struct On {
        std::wstring monitor, theme;
        RECT rect{}, canvas{};
    };
    std::vector<On> on;
    std::set<std::wstring> playing;
    bool windowed = false;
    Microsoft::WRL::ComPtr<ID3D11Device> device;
    Microsoft::WRL::ComPtr<IMFDXGIDeviceManager> manager;

    // What came of it, once `made`.
    std::atomic<bool> made{false};
    bool turned = false;  // a period has begun or ended: rotation.ini as it is then, and what the displays show
    animelogon::rotation::State state;
    plan::Plan plan;
    animelogon::OtherDisplays others{};
    bool fits = false;            // `plan` is for the displays the screen is on
    std::vector<size_t> changes;  // those that show another theme in it
    std::map<std::wstring, std::shared_ptr<VideoPlayer>> videos;
    std::set<std::wstring> unplayable;
};
extern std::atomic<int> g_comings;  // threads at it

void TurnRotation();
animelogon::shown::Shown ShownBy(const plan::Plan &plan);
void NoteShown(const animelogon::shown::Shown &s);
bool RecordingTurn();
void RecordTurn(const animelogon::rotation::State &state, const animelogon::shown::Shown &shown, bool bakes);
parkedplan::Stamp ShownStamp();
bool StartMaking(const std::shared_ptr<Coming> &coming);

// --- overlaymusic.cpp: the background music between appearances ------------------------------------
AudioSystem::NextFile DrawMusicFiles(const plan::Music &music);
void TendMusic(bool over);

// --- overlayparked.cpp: the parked wait for a logon screen -----------------------------------------
bool WaitForLogonScreen(Presenter &presenter, Scenes &scenes, Plugins &plugins, bool *dismissed);
bool LogonScreenNow();

// --- overlaylive*.cpp: one appearance of the lock screen (overlaylive.h) ---------------------------
plan::Plan WindowedPlan(plan::Plan plan);
bool HasVideo(const plan::Wallpaper &w);
bool OpenVideo(VideoPlayer &player, const plan::Wallpaper &w, ID3D11Device *device, IMFDXGIDeviceManager *manager);
LiveEnd GoLiveOnce(Presenter &presenter, Scenes &scenes, Plugins &plugins, WebWalls &webs, const Options &opt,
                   HINSTANCE instance);

}  // namespace overlay
