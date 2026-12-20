// overlay.exe: shows each display's theme -- its wallpaper, a video or a picture, and the
// components over it -- on the Winlogon desktop until a key or click, then fades out and hands
// the screen back to Windows. Started as SYSTEM by the service, one per logon screen. It parks
// between appearances: once dismissed it stays out of the way until the session is used and
// locked again, so it never fights somebody signing in. `--windowed` runs it on the ordinary
// desktop, showing the primary display's theme in a window, for looking at a change without a
// lock screen.

#include <windows.h>
#include <dwmapi.h>
#include <mfapi.h>
#include <shellscalingapi.h>

#include <wtsapi32.h>

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <map>
#include <memory>
#include <random>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "animelogon/alctext.h"
#include "animelogon/zones.h"
#include "animelogon/backendhost.h"
#include "animelogon/components.h"
#include "animelogon/fronthost.h"
#include "animelogon/gpulost.h"
#include "animelogon/hanforms.h"
#include "animelogon/instance.h"
#include "animelogon/i18n.h"
#include "animelogon/log.h"
#include "animelogon/machine.h"
#include "animelogon/monitors.h"
#include "animelogon/paths.h"
#include "animelogon/resolve.h"
#include "animelogon/rotation.h"
#include "animelogon/shown.h"
#include "animelogon/secure.h"
#include "animelogon/audiocapture.h"
#include "animelogon/settings.h"
#include "animelogon/spectrum.h"
#include "animelogon/theme.h"

#include "audio.h"
#include "bake.h"
#include "clocktext.h"
#include "componentlayer.h"
#include "datafeed.h"
#include "displayhold.h"
#include "displaylayout.h"
#include "events.h"
#include "inputsink.h"
#include "keyhook.h"
#include "lockedturn.h"
#include "lockgpu.h"
#include "otherdisplays.h"
#include "overlayexit.h"
#include "parkedplan.h"
#include "passwordreturn.h"
#include "plan.h"
#include "player.h"
#include "plugins.h"
#include "pluginstills.h"
#include "presenter.h"
#include "scenes.h"
#include "scenestills.h"
#include "wallhealth.h"
#include "webstills.h"
#include "webwalls.h"
#include "staticcover.h"
#include "screen.h"
#include "screenoff.h"
#include "mediacontrol.h"
#include "momentstills.h"
#include "storefeed.h"
#include "servicecalls.h"
#include "systemcontrol.h"
#include "trackfollow.h"
#include "videocap.h"
#include "wake.h"
#include "watchdog.h"

namespace {

constexpr wchar_t kWindowClass[] = L"AnimeLogonOverlay";
constexpr int kRescueHotkeyId = 0xA10E;  // Ctrl+Alt+F11
constexpr float kFadeSeconds = 0.5f;
// How long after the compositor's frame the next picture is drawn: right after one frame
// leaves nearly a whole frame of slack for the next, which a late wake-up would not.
constexpr double kAfterComposeSeconds = 0.001;
// How long after it was last drawn the screen counts as standing still.
constexpr double kQuietSeconds = 0.15;
// How often the frame loop turns while the display is off.
constexpr double kRestingSeconds = 0.25;
// Exit code telling the launcher to start the next overlay parked (see kDismissedFlag); the
// watchdog's too (overlayexit.h).
constexpr int kExitDismissed = (int)overlayexit::kDismissed;
constexpr wchar_t kDismissedFlag[] = L"--dismissed";
// How often a parked overlay looks at whether the sign-in background needs baking again.
constexpr ULONGLONG kBakeCheckMs = 5000;
// How often a parked overlay looks at whether settings.ini or the displays changed (parkedplan.h).
constexpr ULONGLONG kPlanCheckMs = 2000;
// How often a parked overlay away from the logon desktop reads its session's state.
constexpr ULONGLONG kSessionReadMs = 500;
// How often the frame loop reads whether the machine runs on its battery, for `keep_display_on`.
constexpr ULONGLONG kPowerReadMs = 500;
// How often the frame loop looks at which desktop is in front, while a plugin's engine runs.
constexpr ULONGLONG kGlassCheckMs = 100;
// How long the windows stay hidden waiting for the first frame. Until they show, Windows'
// own background -- that same frame -- is what is on the screen.
constexpr ULONGLONG kFirstFrameWaitMs = 1500;
// A display change while the screen is up is acted on once the displays have held still this long:
// one change -- a monitor waking, a dock -- usually comes as several in a row.
constexpr ULONGLONG kSettleMs = 300;
// However long the changes keep coming, the screen is laid out again no later than this after the
// first of them.
constexpr ULONGLONG kSettleAtMostMs = 3000;
// How often the frame loop compares the displays with the layout its windows were made for.
constexpr ULONGLONG kLayoutCheckMs = 500;
// Input this recent when the screen has been taken down to lay it out again for a display change
// means somebody is at the PC -- the key that lit a dark panel, or typing into the password box
// the screen uncovered -- so it is not covered again.
constexpr DWORD kStillThereMs = 3000;
// How long one round of the parked wait's own work -- turning the theme list, baking the sign-in
// background -- may go without a step before the watchdog ends the process. Baking from a long
// video on a slow disk takes a while.
constexpr ULONGLONG kParkedWorkMs = 60000;
// How often the frame loop looks at whether a time period of the rotation has begun or ended.
constexpr ULONGLONG kTurnCheckMs = 5000;
// How long after another theme came up the screen goes on listening to the output device, for what is
// on it now to say whether it follows the sound.
constexpr ULONGLONG kListenOnMs = 3000;
// How long after nothing came of making another theme ready it is tried again.
constexpr ULONGLONG kTurnAgainMs = 60000;
// How long the picture that gives way stays whole, at most, for the new one to be there in full.
constexpr double kTurnWholeSeconds = 1.5;
// What one frame may move that fade on at most: after a frame that came late it goes on from where it was,
// rather than jumping to its end.
constexpr double kFadeStepMost = 0.05;

// Whether anybody gave any input (a key, a click, a touch, the mouse moving) within `ms`.
static bool InputWithin(DWORD ms) {
    LASTINPUTINFO li{sizeof(li)};
    return GetLastInputInfo(&li) && GetTickCount() - li.dwTime < ms;
}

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

Overlay g_overlay;
// The displays other than the primary, from a wake until sign-in. It outlives an appearance:
// the stills stay up through the parked wait that follows a wake.
OtherDisplays g_otherDisplays;
// Scenes' stills with their themes' settings, drawn while parked at the desktop.
SceneStills g_sceneStills;
// The stills of scenes that follow the time of day, the date or the battery, kept as the scenes look now.
MomentStills g_momentStills;
PluginStills g_pluginStills;
// Web wallpapers' stills with their themes' values, drawn while parked at the desktop.
WebStills g_webStills;
// The display, for when these stills may be begun; followed on the lock screen too.
stillpace::Display g_stillsDisplay;
const GUID kConsoleDisplayState = {0x6fe69556, 0x704a, 0x47a0, {0x8f, 0x24, 0xc2, 0x8d, 0x93, 0x6f, 0xda, 0x47}};

// The background music (audio.h). It outlives an appearance: after a wake it plays on through the
// sign-in screen, and fades out once the session is used -- the desktop reached -- over
// kDesktopFadeSeconds. `g_musicTrack` is the wallpaper whose sound track it is, if it is one.
AudioSystem g_music;
std::wstring g_musicTrack;
bool g_musicToDesktop = false;  // playing on after a wake, until the desktop is reached
constexpr float kDesktopFadeSeconds = 1.5f;

// The watchdog's view of the main thread (watchdog.h): whether it is timing it -- from the moment
// an appearance starts being prepared, while its screen is up, and while its videos are being
// closed -- when it last moved on, how long it may go without moving, and what it is doing.
// A main thread stuck anywhere in there could hold the password box hostage, or stop every later
// lock; the process is ended instead and Windows' own screen shows.
std::atomic<bool> g_watched{false};
std::atomic<ULONGLONG> g_heartbeat{0};
std::atomic<ULONGLONG> g_limit{watchdog::kLiveMs};
std::atomic<const wchar_t *> g_phase{L""};

void Beat() { g_heartbeat.store(GetTickCount64()); }

// Starts (or goes on) timing the main thread: `limit` without a beat while it is `phase`.
void Watch(ULONGLONG limit, const wchar_t *phase) {
    Beat();
    g_limit.store(limit);
    g_phase.store(phase);
    g_watched.store(true);
}

// Tells the launcher, once per change, whether this overlay is parked dismissed (events::kDismissed):
// it carries that over to the overlay of the next session after "Switch user".
void PublishDismissed(bool on) {
    static int said = -1;
    if (said == (int)on) return;
    if (!events::Signal(events::kDismissed, on)) return;  // no launcher: a development run
    said = on;
}

// Seconds on the performance counter, the clock the transitions are timed by. GetTickCount64
// moves in steps of 15.6 ms: timed by it, a transition stood still for two frames in three on a
// 180 Hz display and then jumped, which reads as a very low frame rate once the picture moves.
double PreciseSeconds() {
    static const double frequency = [] {
        LARGE_INTEGER f{};
        QueryPerformanceFrequency(&f);
        return (double)f.QuadPart;
    }();
    LARGE_INTEGER c{};
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart / frequency;
}

bool g_still = false;

// Windows is shutting down or restarting (events::kGoingDown, or this process's WM_ENDSESSION).
bool GoingDown() { return g_overlay.endingSession || events::IsSet(events::kGoingDown); }

// `how` says what woke it, for the log; which key is never recorded.
void Wake(const wchar_t *how) {
    if (g_overlay.woke || g_still) return;
    g_overlay.woke = true;
    g_overlay.fadeStart = PreciseSeconds();
    // A click wakes too; after any wake no further key is withheld.
    keyhook::State().armed.store(false);
    ALOG(L"wake: %s -- fading out", how);
}

// How long the wake transition takes: the primary display's theme's (plan.h), none for a cut.
float WakeSeconds(const plan::Plan &plan) {
    return plan.wake == animelogon::WakeStyle::Cut ? 0.0f : plan.wakeSeconds;
}

// How far it has gone at `at` (PreciseSeconds()): 0 at the wake, 1 once it is over. The screen's
// own transition and the other displays' stills (otherdisplays.h) both go by this.
float WakeProgress(const plan::Plan &plan, double at) {
    if (!g_overlay.woke || g_overlay.holdFade) return 0.0f;
    const float seconds = WakeSeconds(plan);
    return seconds > 0.0f ? std::clamp((float)(at - g_overlay.fadeStart) / seconds, 0.0f, 1.0f) : 1.0f;
}

// The components' buttons (press.h): the screen's presenter and components while it is up and
// they take presses (settings.ini `component_input`); null otherwise.
press::Router g_press;
Presenter *g_pressPresenter = nullptr;
ComponentLayer *g_pressLayer = nullptr;
// The pen or finger holding a button down, and what it is.
UINT32 g_pressPointer = 0;
press::Device g_pressDevice = press::Device::Mouse;
// The mouse moved by a packet without a position of its own: the cursor is asked again once a frame
// (SettlePointer), as it may not yet have reached where that packet takes it when the packet is read.
bool g_pointerUnsettled = false;
// What sets the volume and brightness for them, while a component reads or sets those, and what
// asks things of what plays.
SystemControl *g_pressSystem = nullptr;
MediaControl *g_pressMedia = nullptr;
// The link to the service for the components' backends while the screen is up, and for each instance
// (ComponentLayer's index) the component it places, its id in its theme, and that theme.
ServiceCalls *g_pressCalls = nullptr;
struct PressCaller {
    std::wstring component, instance, theme;
};
std::vector<PressCaller> g_pressCallers;
// What each key the components take does (<keys>), by virtual-key code: that of the first instance
// that takes it, the primary display's theme's in its order first. The keyboard hook gives one
// press of one of them to a component each time the screen comes up (keyhook.h).
std::map<DWORD, press::Outcome> g_pressKeys;
// The components' frontend scripts while the screen is up (fronthost.h): their buttons' handlers,
// keys and sliders go to them.
animelogon::front::Screen *g_pressFronts = nullptr;
// The web wallpapers while the screen is up and the settings let what is on it be used: the pointer
// reaches the page under it, and a press the page takes there goes to it (webwalls.h). The pen or
// finger a page has, until it lifts.
WebWalls *g_webs = nullptr;
UINT32 g_webPointer = 0;

// The displays with a web wallpaper, and the theme each shows.
std::vector<std::pair<RECT, std::wstring>> g_webThemes;
// When somebody last pressed a component that has a script, or a web wallpaper, of each theme on this
// screen: what they did there may be kept nowhere else (lockedturn.h).
std::map<std::wstring, ULONGLONG> g_touched;

WebWalls *Webs() { return g_overlay.woke ? nullptr : g_webs; }

void TouchedScript(size_t instance) {
    if (g_pressFronts && instance < g_pressCallers.size() && !g_pressFronts->Variables(instance).nil())
        g_touched[g_pressCallers[instance].theme] = GetTickCount64();
}

void TouchedPage(POINT at) {
    for (const auto &[display, theme] : g_webThemes)
        if (PtInRect(&display, at)) g_touched[theme] = GetTickCount64();
}

// Whether `at` is where a pen or finger starts the swipe up that wakes the screen whatever is under
// it: near the bottom edge of its display (press.h).
bool SwipeStartsAt(POINT at) {
    MONITORINFO mi{sizeof(mi)};
    if (!GetMonitorInfoW(MonitorFromPoint(at, MONITOR_DEFAULTTONEAREST), &mi)) return true;
    const LONG height = mi.rcMonitor.bottom - mi.rcMonitor.top;
    return at.y >= mi.rcMonitor.bottom - (LONG)(press::kSwipeStarts * height);
}

bool Pressing() { return g_pressPresenter && g_pressLayer && !g_overlay.woke; }

std::optional<press::Hit> PressableAt(POINT at, RECT *display) {
    return Pressing() ? g_pressPresenter->PressableAt(at, display) : std::nullopt;
}

// A wallpaper action (alc::WallpaperAction), for as long as the screen is up. Setting the music's
// level unmutes it, as the system volume does.
void DoWallpaper(const animelogon::alc::WallpaperAction &a) {
    using What = animelogon::alc::WallpaperAction::What;
    switch (a.what) {
    case What::Volume:
        g_overlay.wallpaperLevel =
            std::clamp(a.set ? (float)a.amount / 100.0f : g_overlay.wallpaperLevel + (float)a.amount / 100.0f, 0.0f, 1.0f);
        g_overlay.wallpaperMute = false;
        break;
    case What::Mute:
        g_overlay.wallpaperMute = !g_overlay.wallpaperMute;
        break;
    }
    g_music.SetLevel(g_overlay.wallpaperMute ? 0.0f : g_overlay.wallpaperLevel);
}

// What the log says of a key press a component took: not which function or action it led to, which a
// component with one for each of its keys would give the key away by.
constexpr const wchar_t *kKeyTaken = L"components: a key press went to a component -- the one this time";

// Carries out what pressing answered; `what` names, for the log, what woke the screen. `key`: it is
// a key press a component took, of which the log says no more than kKeyTaken.
// `script`: a frontend script asked for the action (a built-in method), already checked against its
// <permissions>. `event`: an element's pointer event (press::Router::TakeEvents), not logged, as the
// pointer moving about the screen makes them.
void Act(const press::Outcome &o, const wchar_t *what, bool key = false, bool script = false, bool event = false) {
    if (o.wake) {
        g_press.Cancel();
        Wake(what);
    } else if (o.call.script && !o.call.function.empty() && g_pressLayer) {
        // A function of the component's frontend script; its arguments may be someone's own words.
        if (key) ALOG(L"%s", kKeyTaken);
        else if (!event) ALOG(L"components: a button -- the frontend script's %s", o.call.function.c_str());
        if (!o.sound.empty()) g_music.PlayEffect(g_pressLayer->SoundPath(o.instance, o.sound), 1.0f);
        if (!event) TouchedScript(o.instance);
        if (g_pressFronts) g_pressFronts->Event(o.instance, o.call.function, o.call.args);
    } else if (!o.action.empty() && g_pressLayer && g_pressFronts && g_pressFronts->Bind(o.instance, o.action)) {
        // A slider on a variable of the frontend script: it shows the new value at once.
        TouchedScript(o.instance);
        g_pressLayer->SetScript(o.instance, g_pressFronts->Variables(o.instance));
    } else if (!o.call.function.empty() && g_pressLayer) {
        // A call of the component's backend: what it does comes back as the component's store, and
        // the button shows its pending: until the answer. Its arguments may be someone's own words:
        // not logged.
        if (key) ALOG(L"%s", kKeyTaken);
        else if (!event) ALOG(L"components: a button -- service.%s", o.call.function.c_str());
        if (!o.sound.empty()) g_music.PlayEffect(g_pressLayer->SoundPath(o.instance, o.sound), 1.0f);
        if (g_pressCalls && o.instance < g_pressCallers.size()) {
            g_pressCalls->Call(o.instance, o.button, g_pressCallers[o.instance].component, g_pressCallers[o.instance].instance, o.call);
            g_pressLayer->SetPending(o.instance, g_pressCalls->Pending(o.instance));
        }
    } else if (!o.action.empty() && g_pressLayer) {
        animelogon::alc::SystemAction system;
        animelogon::alc::MediaAction media;
        animelogon::alc::WallpaperAction wallpaper;
        const bool isSystem = animelogon::alc::ParseSystemAction(o.action, &system);
        const bool isMedia = !isSystem && animelogon::alc::ParseMediaAction(o.action, &media);
        const bool isWallpaper = !isSystem && !isMedia && animelogon::alc::ParseWallpaperAction(o.action, &wallpaper);
        // A slider sets its value at each whole percent it is dragged through: not logged one by one.
        const bool dragged = (isSystem && system.how == animelogon::alc::SystemAction::How::Set) ||
                             (isMedia && media.what == animelogon::alc::MediaAction::What::Progress && !media.relative) ||
                             (isWallpaper && wallpaper.what == animelogon::alc::WallpaperAction::What::Volume && wallpaper.set);
        if (key) ALOG(L"%s", kKeyTaken);
        else if (!dragged && !event) ALOG(L"components: %s -- %s", script ? L"a frontend script" : L"a button", o.action.c_str());
        // The button's sound, as it does what it says (heard only when the settings let components be).
        if (!o.sound.empty()) g_music.PlayEffect(g_pressLayer->SoundPath(o.instance, o.sound), 1.0f);
        if (o.action == L"wake") {
            g_press.Cancel();
            Wake(key ? L"a component's key" : script ? L"a component's script" : L"a component's button");
        } else if (isSystem) {
            if (g_pressSystem) g_pressSystem->Do(system);
        } else if (isMedia) {
            if (g_pressMedia) g_pressMedia->Do(o.action, media);
        } else if (isWallpaper) {
            DoWallpaper(wallpaper);
        } else {
            g_pressLayer->Turn(o.instance, o.action);
        }
    }
    if (g_pressLayer) g_pressLayer->SetPointer(g_press);
}

// Carries out the pointer events the router has made (press::Router::TakeEvents): elements'
// on:pointerdown, on:pointerup, on:pointerenter and on:pointerleave, in order. One that wakes the
// screen ends them.
void ActEvents() {
    for (const press::Outcome &e : g_press.TakeEvents()) {
        if (!Pressing()) return;
        Act(e, L"", false, false, true);
    }
}

// The pointer -- the mouse, or a pen or finger -- is at `at`: what it is over (press::Router::Hover)
// and where it is for the components' Pointer. Null: it has gone, a finger lifted or a pen out of
// range, and what it was over is left where it was last.
void PointTo(const POINT *at) {
    static POINT last{};
    if (!Pressing()) return;
    if (at) last = *at;
    g_press.Hover(at ? g_pressPresenter->HoversAt(*at) : std::vector<press::Hit>{}, last);
    g_pressPresenter->PointerAt(at, g_press.HoldingInstance());
    ActEvents();
    if (g_pressLayer) g_pressLayer->SetPointer(g_press);
}

// Whether somebody has given input since the display was reported off. Nobody types at a dark screen:
// it is coming on, or is on already and Windows' word of it went missing.
bool InputSinceDark() {
    LASTINPUTINFO li{sizeof(li), 0};
    return GetLastInputInfo(&li) && (LONG)(li.dwTime - g_overlay.displayOffInput) > 0;
}

// A raw packet before it is looked at for a wake (inputsink::Filter). The key press the keyboard
// hook gave a component is spent. Of the mouse's: a press at a dark display only lights it, and
// the left button pressed on a component's button goes to the button; the cursor says where.
// Everything else wakes the screen as it always did.
bool RouteRaw(RAWINPUT &input, DWORD tick) {
    if (input.header.dwType == RIM_TYPEKEYBOARD)
        return input.header.dwSize >= offsetof(RAWINPUT, data) + sizeof(RAWKEYBOARD) &&
               wake::OfGivenKey(keyhook::State().given.load(), keyhook::State().givenUp.load(), input.data.keyboard.VKey, tick);
    if (input.header.dwType != RIM_TYPEMOUSE || !g_overlay.intent.Fresh(tick)) return false;
    USHORT &flags = input.data.mouse.usButtonFlags;
    constexpr USHORT kDowns = RI_MOUSE_LEFT_BUTTON_DOWN | RI_MOUSE_RIGHT_BUTTON_DOWN | RI_MOUSE_MIDDLE_BUTTON_DOWN |
                              RI_MOUSE_BUTTON_4_DOWN | RI_MOUSE_BUTTON_5_DOWN;
    if (!g_overlay.displayOn) {
        flags &= ~kDowns;
        return false;
    }
    const bool pressing = Pressing();
    WebWalls *webs = Webs();
    if (!pressing && !webs) return false;
    POINT at{};
    if (input.data.mouse.usFlags & MOUSE_MOVE_ABSOLUTE) {
        const bool all = (input.data.mouse.usFlags & MOUSE_VIRTUAL_DESKTOP) != 0;
        RECT screen{};
        screen.left = all ? GetSystemMetrics(SM_XVIRTUALSCREEN) : 0;
        screen.top = all ? GetSystemMetrics(SM_YVIRTUALSCREEN) : 0;
        screen.right = screen.left + GetSystemMetrics(all ? SM_CXVIRTUALSCREEN : SM_CXSCREEN);
        screen.bottom = screen.top + GetSystemMetrics(all ? SM_CYVIRTUALSCREEN : SM_CYSCREEN);
        at = press::AbsolutePoint(input.data.mouse.lLastX, input.data.mouse.lLastY, screen);
    } else {
        if (!GetCursorPos(&at)) return false;
        g_pointerUnsettled = true;
    }
    RECT display{};
    const std::optional<press::Hit> hit = PressableAt(at, &display);
    if (pressing) {
        PointTo(&at);
        Act(g_press.Move(press::Device::Mouse, at, hit), L"");
    }
    // A component's element over the wallpaper has the pointer there: the page under it hears the
    // pointer leave.
    if (webs) webs->Move(hit ? nullptr : &at);
    if (pressing && (flags & RI_MOUSE_LEFT_BUTTON_DOWN) && !g_press.Holding()) {
        const press::Outcome o = g_press.Down(press::Device::Mouse, at, hit, display, PreciseSeconds());
        if (!o.wake) {
            flags &= ~RI_MOUSE_LEFT_BUTTON_DOWN;  // the button has it
            g_pressDevice = press::Device::Mouse;
            if (hit) TouchedScript(hit->instance);
            ActEvents();  // its on:pointerdown first
            Act(o, L"");
        }
    }
    // A press no component has goes to the web wallpaper under it, if it takes clicks there.
    if (webs && !hit && (flags & RI_MOUSE_LEFT_BUTTON_DOWN) && !g_press.Holding() && webs->Down(at)) {
        flags &= ~RI_MOUSE_LEFT_BUTTON_DOWN;  // the page has it
        TouchedPage(at);
    }
    if (flags & RI_MOUSE_LEFT_BUTTON_UP) {
        if (pressing) {
            const press::Outcome o = g_press.Up(press::Device::Mouse, at, hit);
            ActEvents();  // the on:pointerup of what was pressed, before the press counts
            Act(o, L"");
            PointTo(&at);  // nothing is held now: Pointer is only where the pointer is
        }
        if (webs && webs->Holding() && g_webPointer == 0) webs->Up(at);
    }
    if (flags & RI_MOUSE_WHEEL) {
        const SHORT turned = (SHORT)input.data.mouse.usButtonData;
        if (!hit && webs && webs->Wheel(at, (float)turned / WHEEL_DELTA)) TouchedPage(at);
        else if (pressing) Act(g_press.Wheel(hit, turned), L"");
    }
    if (pressing && (flags & (kDowns & ~RI_MOUSE_LEFT_BUTTON_DOWN))) g_press.Cancel();
    return false;
}

// Once a frame after the mouse moved by a relative packet: where the cursor has got to by now, so
// that what is hovered (and a slider being dragged) ends where the pointer did.
void SettlePointer() {
    if (!g_pointerUnsettled) return;
    g_pointerUnsettled = false;
    POINT at{};
    WebWalls *webs = Webs();
    if ((!Pressing() && !webs) || !GetCursorPos(&at)) return;
    RECT display{};
    const std::optional<press::Hit> hit = PressableAt(at, &display);
    if (Pressing()) {
        PointTo(&at);
        Act(g_press.Move(press::Device::Mouse, at, hit), L"");
    }
    if (webs) webs->Move(hit ? nullptr : &at);
}

// A pen or finger on the screen (WM_POINTERDOWN, -UPDATE, -UP): where it is, and which device.
bool PointerAt(WPARAM wp, POINT *at, press::Device *device) {
    POINTER_INFO info{};
    if (!GetPointerInfo(GET_POINTERID_WPARAM(wp), &info)) return false;
    *at = info.ptPixelLocation;
    *device = info.pointerType == PT_PEN ? press::Device::Pen : press::Device::Touch;
    return true;
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_WTSSESSION_CHANGE:
        if (wp == WTS_SESSION_LOCK) g_overlay.lockNotified = true;
        else if (wp == WTS_SESSION_UNLOCK || wp == WTS_SESSION_LOGON || wp == WTS_SESSION_LOGOFF)
            g_overlay.lockNotified = false;
        return 0;
    case WM_INPUT:
        if (hwnd == g_overlay.inputWindow) {
            if (inputsink::ReadMessage(reinterpret_cast<HRAWINPUT>(lp), g_overlay.intent, (DWORD)GetMessageTime(), RouteRaw))
                Wake(L"a press seen by raw input");
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    case WM_POINTERDOWN: {
        // A pen or a finger touching the screen wakes it as a click does, on whichever of the
        // windows it touched; nothing is withheld. A pen hovering or coming into range sends no
        // WM_POINTERDOWN. The mouse is left to raw input: without EnableMouseInPointer it sends
        // no pointer messages, and a touchpad's clicks are mouse clicks. At a dark display it
        // only lights it; on a component's button it presses the button.
        POINTER_INPUT_TYPE type = PT_POINTER;
        const bool penOrTouch = GetPointerType(GET_POINTERID_WPARAM(wp), &type) && (type == PT_PEN || type == PT_TOUCH);
        const DWORD tick = (DWORD)GetMessageTime();
        if (penOrTouch && g_overlay.intent.Fresh(tick)) {
            if (!g_overlay.displayOn) return DefWindowProcW(hwnd, msg, wp, lp);
            POINT at{};
            press::Device device = press::Device::Touch;
            RECT display{};
            if (Pressing() && !g_press.Holding() && PointerAt(wp, &at, &device))
                if (const std::optional<press::Hit> hit = PressableAt(at, &display)) {
                    g_pressPointer = GET_POINTERID_WPARAM(wp);
                    g_pressDevice = device;
                    PointTo(&at);  // what it touched is entered first, as on a web page
                    const press::Outcome o = g_press.Down(device, at, hit, display, PreciseSeconds());
                    if (!o.wake) TouchedScript(hit->instance);
                    ActEvents();
                    Act(o, L"");
                    return DefWindowProcW(hwnd, msg, wp, lp);
                }
            // On a web wallpaper that takes clicks there, away from the bottom edge where the swipe up
            // starts, the pen or finger is the page's until it lifts.
            WebWalls *webs = Webs();
            if (webs && !webs->Holding() && !g_press.Holding() && PointerAt(wp, &at, &device) && !SwipeStartsAt(at) &&
                !PressableAt(at, nullptr) && webs->Down(at)) {
                g_webPointer = GET_POINTERID_WPARAM(wp);
                TouchedPage(at);
                return DefWindowProcW(hwnd, msg, wp, lp);
            }
        }
        if (g_overlay.intent.ObservePointer(penOrTouch, tick))
            Wake(type == PT_PEN ? L"a pen touching the screen" : L"a touch on the screen");
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    case WM_POINTERUPDATE:
    case WM_POINTERUP: {
        // The pen or finger holding a button: it may slide off it, swipe up from the bottom edge,
        // or let go.
        POINT at{};
        press::Device device = press::Device::Touch;
        // The pen or finger a web wallpaper's page has goes on to it until it lifts.
        if (g_webPointer && GET_POINTERID_WPARAM(wp) == g_webPointer) {
            WebWalls *webs = Webs();
            if (webs && PointerAt(wp, &at, &device)) {
                webs->Move(&at);
                if (msg == WM_POINTERUP) webs->Up(at);
            }
            if (msg == WM_POINTERUP || !webs) g_webPointer = 0;
            return DefWindowProcW(hwnd, msg, wp, lp);
        }
        if (g_press.Holding() && g_pressDevice != press::Device::Mouse && GET_POINTERID_WPARAM(wp) == g_pressPointer &&
            PointerAt(wp, &at, &device)) {
            const std::optional<press::Hit> hit = PressableAt(at, nullptr);
            if (msg == WM_POINTERUP) {
                g_pressPointer = 0;
                const press::Outcome o = g_press.Up(g_pressDevice, at, hit);
                ActEvents();
                Act(o, L"");
                // A lifted finger is over nothing; a pen goes on hovering where it is.
                PointTo(g_pressDevice == press::Device::Touch ? nullptr : &at);
            } else {
                PointTo(&at);
                Act(g_press.Move(g_pressDevice, at, hit), L"a swipe up from the bottom edge");
            }
        } else if (msg == WM_POINTERUPDATE && !g_press.Holding() && (Pressing() || Webs())) {
            // A pen hovering over the screen, not touching it, hovers as the mouse does; it never wakes.
            POINTER_INFO info{};
            if (GetPointerInfo(GET_POINTERID_WPARAM(wp), &info) && info.pointerType == PT_PEN &&
                !(info.pointerFlags & POINTER_FLAG_INCONTACT)) {
                at = info.ptPixelLocation;
                if (Pressing()) PointTo(&at);
                if (WebWalls *webs = Webs()) webs->Move(PressableAt(at, nullptr) ? nullptr : &at);
            }
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    case WM_POINTERLEAVE: {
        // A hovering pen gone out of range is over nothing any more.
        POINTER_INPUT_TYPE type = PT_POINTER;
        if (!g_press.Holding() && Pressing() && GetPointerType(GET_POINTERID_WPARAM(wp), &type) && type == PT_PEN) PointTo(nullptr);
        if (WebWalls *webs = Webs(); webs && !g_webPointer && GetPointerType(GET_POINTERID_WPARAM(wp), &type) && type == PT_PEN)
            webs->Move(nullptr);
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    case keyhook::kWakeMessage:  // a withheld wake key, from the hook thread
        Wake(L"the wake key, withheld");
        return 0;
    case keyhook::kTakeMessage: {  // a key press the hook gave a component; the screen stays up
        const auto it = g_pressKeys.find((DWORD)wp);
        if (Pressing() && it != g_pressKeys.end()) Act(it->second, L"", true);
        return 0;
    }
    case WM_HOTKEY:
        if (wp == kRescueHotkeyId) {
            ALOG(L"rescue: Ctrl+Alt+F11 -- taking the video off and pausing it");
            g_overlay.leaving = true;
            animelogon::machine::WritePausedMarker(L"Ctrl+Alt+F11 on the logon screen");
            PostQuitMessage(0);
        }
        return 0;
    case WM_POWERBROADCAST:
        if (wp == PBT_POWERSETTINGCHANGE && lp) {
            const auto *s = reinterpret_cast<const POWERBROADCAST_SETTING *>(lp);
            if (IsEqualGUID(s->PowerSetting, kConsoleDisplayState) && s->DataLength >= sizeof(DWORD)) {
                const DWORD state = *reinterpret_cast<const DWORD *>(s->Data);
                const bool on = state != 0;  // 0 off, 1 on, 2 dimmed (on)
                if (on != g_overlay.displayOn) {
                    g_overlay.displayOn = on;
                    keyhook::State().displayOff.store(!on);
                    if (!on) {
                        LASTINPUTINFO li{sizeof(li), 0};
                        g_overlay.displayOffInput = GetLastInputInfo(&li) ? li.dwTime : 0;
                        g_overlay.displayOffAt = GetTickCount64();
                        keyhook::DarkenLatch();
                    } else {
                        ALOG(L"power: the display is on again after %llu ms",
                             g_overlay.displayOffAt ? GetTickCount64() - g_overlay.displayOffAt : 0ull);
                    }
                }
            }
        }
        return TRUE;
    case WM_DISPLAYCHANGE:
    case WM_DPICHANGED:
        g_overlay.displaysChanged = true;
        return msg == WM_DPICHANGED ? 0 : DefWindowProcW(hwnd, msg, wp, lp);
    case WM_ENDSESSION:
        // Off the screen, and alive: an overlay that exited here would be replaced by the
        // launcher, and the replacement, finding nobody signed in on the logon desktop, would
        // cover Windows' shutdown or update screen. The flag tells every overlay, this one's
        // successors included, until the shutdown is over or visibly cancelled.
        if (wp && !(lp & ENDSESSION_LOGOFF)) {
            ALOG(L"shutdown: WM_ENDSESSION -- off the screen until Windows is back");
            g_overlay.endingSession = true;
            events::Signal(events::kGoingDown, true);
        }
        return 0;
    default:
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

Options ParseOptions(int argc, wchar_t **argv) {
    Options o;
    for (int i = 1; i < argc; ++i) {
        const std::wstring a = argv[i];
        if (a == L"--windowed") o.windowed = true;
        else if (a == L"--now") o.now = true;
        else if (a == kDismissedFlag) o.dismissed = true;
        else if (a == L"--still") o.still = true;
        else if (a == L"--had-user") o.hadUser = true;
        else if (a == L"--bake-preview" && i + 1 < argc) o.bakePreview = argv[++i];
        else if (a == L"--stills-preview" && i + 1 < argc) o.stillsPreview = argv[++i];
        else if (a == L"--seconds" && i + 1 < argc) o.seconds = _wtoi(argv[++i]);
        else if ((a == L"--stall" || a == L"--stall-gpu") && i + 1 < argc) {
            o.stallGpu = a == L"--stall-gpu";
            o.stallAfter = std::max(1, _wtoi(argv[++i]));
        }
        else if (a == L"--sandbox" && i + 1 < argc) o.sandbox = argv[++i];
    }
    return o;
}

void DeclareDpi() {
    if (HMODULE user32 = GetModuleHandleW(L"user32.dll")) {
        using Fn = BOOL(WINAPI *)(DPI_AWARENESS_CONTEXT);
        if (auto set = reinterpret_cast<Fn>(GetProcAddress(user32, "SetProcessDpiAwarenessContext")))
            if (set(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)) return;
    }
    SetProcessDPIAware();
}

// Pumps the thread's messages. Returns false if a WM_QUIT was seen.
bool PumpMessages() {
    MSG msg;
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        if (msg.message == WM_QUIT) return false;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return true;
}

// The device, on the graphics card to draw on now (lockgpu.h): settings.ini's `render_gpu`, else
// what Windows' graphics settings give AnimeLogon, else the main display's.
bool MakeDevice(Presenter &presenter) {
    const lockgpu::Pick pick = lockgpu::Now(animelogon::LoadSettings(false).render.gpu);
    ALOG(L"present: graphics card: %s", pick.why.c_str());
    g_overlay.card = pick.luid;
    return presenter.CreateDevice(pick.adapter.Get());
}

// The baked sign-in background, ready on the device. It is written by this process into the
// administrators-only data directory, and checked like everything else read as SYSTEM.
bool LoadStill(Presenter &presenter) {
    const std::wstring path = animelogon::paths::BackgroundPath();
    std::wstring why;
    if (!animelogon::secure::IsTrusted(path, &why)) return false;
    return presenter.LoadStill(path);
}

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
std::shared_ptr<TurnRecord> g_turnRecord;  // the latest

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

// The music a wake left playing (g_music), from the parked wait: fed, paused while the panel is dark
// as on the logon screen itself, faded out once `over` (the desktop reached), and its output closed
// once it is silent.
// What names each next file of a plan's music files as it is due (AudioSystem::PlayMusic): the one
// file, again and again; of several, the next drawn at random (draw.h), never the one just played,
// each drawn once a round. What is drawn is remembered by theme (music.h DrawsPath), so that the next
// lock goes on with the round and never starts with the file this one played last.
AudioSystem::NextFile DrawMusicFiles(const plan::Music &music) {
    if (music.tracks.size() == 1) return [path = music.tracks.front().path] { return path; };
    struct Draw {
        std::vector<plan::Music::File> tracks;
        std::wstring theme;
        animelogon::draw::Source source = animelogon::draw::Source::Fresh();
    };
    auto d = std::make_shared<Draw>();
    d->tracks = music.tracks;
    d->theme = music.themeId;
    return [d]() -> std::wstring {
        std::vector<std::wstring> ids;
        for (const plan::Music::File &f : d->tracks) ids.push_back(f.id);
        // Read afresh each time: a screen laid out again for another theme may have drawn meanwhile.
        animelogon::draw::Memory memory = animelogon::music::LoadDraws();
        const std::wstring drawn = memory.Next(d->theme, ids, d->source);
        animelogon::music::SaveDraws(memory);
        for (const plan::Music::File &f : d->tracks)
            if (f.id == drawn) {
                ALOG(L"audio: drew music file %s of %zu for theme %s", drawn.c_str(), ids.size(), d->theme.c_str());
                return f.path;
            }
        return std::wstring();
    };
}

void TendMusic(bool over) {
    if (!g_music.Sounding()) {
        if (g_music.ready() || g_musicToDesktop) {
            g_music.Close();
            g_musicTrack.clear();
            g_musicToDesktop = false;
        }
        return;
    }
    // Music nothing waits for any more -- left by an appearance that ended other than by a wake --
    // goes at once, as it would have with the screen.
    if (g_music.Playing() && (over || !g_musicToDesktop)) {
        const float seconds = g_musicToDesktop ? kDesktopFadeSeconds : 0.2f;
        if (g_musicToDesktop) ALOG(L"audio: the desktop is reached -- the music fades out over %.1f s", seconds);
        g_musicToDesktop = false;
        g_music.FadeOut(seconds);
    }
    if (!g_overlay.displayOn && InputSinceDark()) g_overlay.displayOn = true;
    if (g_overlay.displayOn) g_music.Resume();
    else g_music.Pause();
    g_music.Tick(0.0);
}

// The parked wait: return when a logon screen is the desktop on the glass, or the service is
// stopping. `dismissed` is true after somebody has waved the video away; while it is, the wait
// holds -- without re-covering the screen -- until the session is actually used (signed in and
// unlocked, or the secure desktop is gone), so the video never fights somebody signing in. It is
// cleared there, and the next genuine lock brings the video back. Returns false to exit.
bool WaitForLogonScreen(Presenter &presenter, Scenes &scenes, Plugins &plugins, bool *dismissed) {
    ULONGLONG bakedAt = 0;
    ULONGLONG planCheck = 0;
    parkedplan::Watch replan;
    screen::CancelWatch cancel;
    screen::Gate said = screen::Gate::Hold;  // the last reason to stay parked that was logged
    screen::Session s;
    ULONGLONG sessionAt = 0;
    int returnAfter = -1;  // `password_return` once read; -1 not yet
    lockgpu::Watch card;
    // What was drawn over while the screen was up is ready for the next one.
    if (!g_momentStills.Empty()) {
        LoadStill(presenter);
        g_momentStills.Load(presenter);
    }
    for (;;) {
        Beat();
        if (events::IsSet(events::kStop) || animelogon::machine::Paused()) return false;
        if (!PumpMessages()) return false;
        // Scene wallpapers' renderers are made ready ahead of the lock: planned again only when
        // settings.ini or the displays change, and handed to the scenes only when there is a scene
        // to get ready (or one left from before to let go of).
        if (GetTickCount64() - planCheck > kPlanCheckMs) {
            planCheck = GetTickCount64();
            // A display mode change at the desktop can reset the graphics device. Found only at the
            // next lock, the fresh process the launcher then starts would take a moment to cover the
            // screen, and Windows' own sign-in would show meanwhile; ending now, away from any logon
            // screen, lets the new one be ready well before then.
            if (!screen::InputDesktopIsSecure() && presenter.DeviceLost()) {
                ALOG(L"overlay: the graphics device was lost while parked at the desktop -- exiting now so a fresh "
                     L"one is ready before the next lock");
                return false;
            }
            // Another graphics card to draw on (render_gpu, another person signed in, Windows' graphics
            // settings changed, or the main display is on another card): the same, so that the fresh process makes its device, and
            // every scene and web wallpaper, on that card before the next lock.
            std::wstring why;
            if (!screen::InputDesktopIsSecure() && card.Changed(g_overlay.card, &why)) {
                ALOG(L"overlay: another graphics card to draw on, %s -- exiting now so a fresh one starts on it", why.c_str());
                return false;
            }
            if (replan.Due(ShownStamp(), displaylayout::Current(), planCheck)) {
                // Another theme chosen: its sign-in background is baked on the next turn rather than
                // when the bake's own wait runs out, so that a lock soon after shows it behind the
                // credential screen.
                bakedAt = 0;
                const plan::Plan next =
                    plan::Build(animelogon::rotation::LoadShown(), animelogon::EnumerateMonitors(), animelogon::DiskStore());
                const bool scene = std::any_of(next.displays.begin(), next.displays.end(),
                                               [](const plan::Display &d) { return d.wallpaper.source == plan::Source::Scene; });
                if (scene || replan.Scene()) scenes.Prepare(presenter, next);
                replan.Planned(scene);
            }
        }
        scenes.Tick({},false,60,animelogon::kFpsDisplay);
        const bool secure = screen::InputDesktopIsSecure();
        // On the logon desktop the session's state decides at once. Away from it, it only feeds
        // the slower checks below, so it is read twice a second rather than every turn.
        if (secure || GetTickCount64() - sessionAt >= kSessionReadMs) {
            s = screen::ReadSession(g_overlay.session);
            sessionAt = GetTickCount64();
        }
        if (!secure && s.console && s.signedIn && !s.locked && !g_overlay.lockNotified) scenes.Unlocked();
        if (s.signedIn) g_overlay.hadUser = true;

        // A shutdown that was cancelled leaves somebody at their unlocked desktop.
        const bool atDesktop = !secure && s.console && s.signedIn && !s.locked && !g_overlay.lockNotified;
        bool goingDown = GoingDown();
        if (cancel.Update(goingDown, atDesktop, GetTickCount64())) {
            ALOG(L"shutdown: somebody has been at an unlocked desktop for %llu s -- the shutdown was cancelled",
                 screen::CancelWatch::kCancelledMs / 1000);
            g_overlay.endingSession = false;
            events::Signal(events::kGoingDown, false);
            goingDown = false;
        }

        // The theme list moves, and the sign-in background is baked, only while somebody is using
        // the session at the console. A scene whose theme gives its settings values has its still
        // drawn with them first (scenestills.h), and a plugin's engine draws the room its theme's next
        // screen shows (pluginstills.h); the background waits for them. With the display dark, or only
        // just back on, no still is begun (stillpace.h Display): the background is baked from the one
        // there is, which is what a lock would come up on, and again once the new one is drawn.
        g_stillsDisplay.Seen(g_overlay.displayOn || InputSinceDark(), GetTickCount64());
        // Nor while a still is being written, which bakes the background itself.
        if (atDesktop && !g_momentStills.Busy() && !RecordingTurn() && GetTickCount64() - bakedAt > kBakeCheckMs) {
            // A step here that never returned would leave this process parked for good and no later
            // lock covered: it is timed, and the launcher starts a fresh overlay in its place.
            Watch(kParkedWorkMs, L"baking the sign-in background");
            TurnRotation();
            const plan::Plan shown = plan::Build(animelogon::rotation::LoadShown(), animelogon::EnumerateMonitors(),
                                                 animelogon::DiskStore());
            const bool stills = g_stillsDisplay.Ready(GetTickCount64());
            g_momentStills.Keep(shown);
            const bool scene = stills && g_sceneStills.Want(shown, presenter.device(), g_momentStills.Stale());
            const bool plugin = stills && g_pluginStills.Want(shown, presenter.device(), plugins.Watching());
            const bool web = stills && g_webStills.Want(shown, presenter.device());
            if (!scene && !plugin && !web) {
                bake::Refresh();
                LoadStill(presenter);
            }
            g_watched.store(false);
            bakedAt = GetTickCount64();
        }
        if (g_sceneStills.Tick(atDesktop)) bakedAt = 0;  // drawn: the background follows it now
        if (g_pluginStills.Tick(atDesktop)) bakedAt = 0;
        if (g_webStills.Tick(atDesktop)) bakedAt = 0;
        if (g_momentStills.Tick(scenes, &presenter, atDesktop && g_stillsDisplay.Ready(GetTickCount64()))) {
            LoadStill(presenter);
            g_momentStills.Load(presenter);
        }

        // The screen is used: somebody is at their desktop, or the logon desktop is gone. The music a
        // wake left playing goes on until then (or until Windows shuts down), and fades out there.
        const bool used = !secure || (s.signedIn && !s.locked && !g_overlay.lockNotified);
        TendMusic(used || goingDown);
        // A plugin's engine that took the screen over at the wake has the password screen now. Back
        // at its idle picture with nobody there, it has the screen covered again as a new logon
        // screen is (plugins.h).
        plugins.Tend(used);
        if (*dismissed && !used && plugins.Idle()) {
            ALOG(L"overlay: the plugin's engine went back to its idle picture -- the logon screen is covered again");
            *dismissed = false;
            PublishDismissed(false);
        }

        // A wake that went nowhere: with `password_return` set, the password screen is covered again
        // once nobody has given any input for that long (passwordreturn.h). The setting is read once
        // per parked wait, and only after a wake in this process.
        if (*dismissed && !used) {
            if (returnAfter < 0) returnAfter = g_overlay.woke ? animelogon::LoadSettings(false).passwordReturn : 0;
            LASTINPUTINFO li{sizeof(li), 0};
            passwordreturn::Input back;
            back.seconds = returnAfter;
            back.woke = g_overlay.woke;
            back.used = used;
            back.pluginHasScreen = plugins.Watching();
            back.idleMs = GetLastInputInfo(&li) ? GetTickCount() - li.dwTime : 0;
            if (passwordreturn::Due(back)) {
                ALOG(L"overlay: nobody used the password screen for %d s (password_return) -- the logon screen is covered again",
                     returnAfter);
                *dismissed = false;
                PublishDismissed(false);
            }
        }

        // A dismissed appearance stays dismissed until the screen is used again.
        if (*dismissed) {
            PublishDismissed(true);
            if (used) {
                *dismissed = false;
                PublishDismissed(false);
            } else {
                // Woken by any message too, so that a still whose display goes is dealt with at
                // once (otherdisplays.h), not after the rest of the wait. Music playing is fed
                // more often than that: it holds three quarters of a second.
                MsgWaitForMultipleObjectsEx(0, nullptr, g_music.Sounding() ? 50 : g_otherDisplays.Parked() ? 16 : 200, QS_ALLINPUT,
                                            MWMO_INPUTAVAILABLE);
                continue;
            }
        }
        g_otherDisplays.Clear();  // the password screen is over
        PublishDismissed(false);

        screen::GateInput in;
        in.secure = secure;
        in.session = s;
        in.hadUser = g_overlay.hadUser;
        in.shutdown = screen::ShutdownUnderway();
        in.goingDown = goingDown;
        in.lockNotified = g_overlay.lockNotified;
        // A DisplayPort monitor that powers down leaves no display at all for a while.
        in.noDisplays = GetSystemMetrics(SM_CMONITORS) == 0;
        const screen::Gate gate = screen::Decide(in);
        if (gate == screen::Gate::GoLive) {
            g_overlay.seenAt = GetTickCount64();
            ALOG(L"overlay: logon screen (signed in %d, locked %d, lock notified %d, had a user %d, session state %d) "
                 L"over %s",
                 s.signedIn, s.locked, g_overlay.lockNotified, g_overlay.hadUser, s.state,
                 screen::DescribeDesktop().c_str());
            return true;
        }
        if (gate != said && gate != screen::Gate::Hold) {
            const wchar_t *why = gate == screen::Gate::GoingDown ? L"Windows is shutting down or restarting"
                                 : gate == screen::Gate::SignedOutInPlace
                                     ? L"this session's user was signed out in place (a shutdown or restart)"
                                 : gate == screen::Gate::NoDisplays
                                     ? L"no display is attached -- waiting for one"
                                     : L"the session is not at its logon screen (an update screen)";
            ALOG(L"overlay: the logon desktop is up but %s -- staying parked; session state %d; on it: %s", why,
                 s.state, screen::DescribeDesktop().c_str());
        }
        said = gate;
        Sleep(32);
    }
}

double RefreshSeconds() {
    DEVMODEW dm{};
    dm.dmSize = sizeof(dm);
    if (EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &dm) && dm.dmDisplayFrequency > 1)
        return 1.0 / dm.dmDisplayFrequency;
    return 1.0 / 60.0;
}

// The parked wait's gate, asked once: is the logon desktop up with a screen the video may cover?
bool LogonScreenNow() {
    screen::GateInput in;
    in.secure = screen::InputDesktopIsSecure();
    in.session = screen::ReadSession(g_overlay.session);
    in.hadUser = g_overlay.hadUser || in.session.signedIn;
    in.shutdown = screen::ShutdownUnderway();
    in.goingDown = GoingDown();
    in.lockNotified = g_overlay.lockNotified;
    return screen::Decide(in) == screen::Gate::GoLive;
}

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
bool OpenVideo(VideoPlayer &player, const plan::Wallpaper &w, ID3D11Device *device, IMFDXGIDeviceManager *manager) {
    const bool scene = w.source == plan::Source::Scene;
    return player.Open(scene ? w.videoPath : w.path, device, manager, scene ? 0.0 : w.crossfade);
}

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
std::atomic<int> g_comings{0};  // threads at it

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

// The frame loop stops here for good and never beats again, for testing what the watchdog does then
// (--stall, --stall-gpu). With `gpu`, the graphics card is first given copies without end, more than
// it can make, as one far behind would be: the thread then waits on the driver, and the card holds
// work of this process's when it is ended.
[[noreturn]] void Stall(Presenter &presenter, bool gpu) {
    ALOG(L"test: the frame loop stops here%s", gpu ? L", giving the graphics card copies to make without end" : L"");
    if (ID3D11Device *device = gpu ? presenter.device() : nullptr) {
        Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;
        device->GetImmediateContext(&context);
        D3D11_TEXTURE2D_DESC d{};
        d.Width = d.Height = 4096;
        d.MipLevels = d.ArraySize = 1;
        d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        d.SampleDesc.Count = 1;
        d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        Microsoft::WRL::ComPtr<ID3D11Texture2D> a, b;
        if (SUCCEEDED(device->CreateTexture2D(&d, nullptr, &a)) && SUCCEEDED(device->CreateTexture2D(&d, nullptr, &b)))
            for (;;) {
                for (int i = 0; i < 32; ++i) {
                    context->CopyResource(b.Get(), a.Get());
                    context->CopyResource(a.Get(), b.Get());
                }
                context->Flush();
            }
    }
    for (;;) Sleep(INFINITE);
}

// One appearance: resolve each display's theme, cover the screen, and show the wallpapers and
// their components until somebody arrives or the screen is handed back. Returns why it ended.
LiveEnd GoLiveOnce(Presenter &presenter, Scenes &scenes, Plugins &plugins, WebWalls &webs, const Options &opt,
                   HINSTANCE instance) {
    using Kind = Presenter::Picture::Kind;

    // Fresh state for this appearance.
    g_overlay.inputWindow = nullptr;
    g_overlay.woke = false;
    g_overlay.holdFade = false;
    g_overlay.keyhookOn = false;
    g_overlay.fadeStart = 0.0;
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
    struct Unwatch {
        ~Unwatch() { g_watched.store(false); }
    } unwatch;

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
    animelogon::Settings settings = animelogon::LoadSettings(false, &why);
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
    animelogon::Settings listed = settings;
    parkedplan::Stamp listedFor = parkedplan::StampOf(animelogon::paths::SettingsPath());
    // A theme list that moves after each logon screen counts this one -- noted once the screen is
    // covered, below.
    settings = animelogon::rotation::WithShown(std::move(settings));

    plan::Plan plan = plan::Build(settings, animelogon::EnumerateMonitors(), animelogon::DiskStore());
    // The displays the windows are made for, to notice a change that posts no WM_DISPLAYCHANGE.
    std::vector<RECT> madeFor = displaylayout::Current();
    if (opt.windowed) plan = WindowedPlan(std::move(plan));
    scenes.Prepare(presenter,plan);
    webs.Prepare(plan);
    // However this returns, no page runs on.
    struct EndWebs {
        WebWalls &webs;
        ~EndWebs() { webs.End(); }
    } endWebs{webs};
    plugins.Prepare(plan);
    g_pluginStills.Shown(plan);  // its next screen shows another room
    // However this returns, an engine that did not take the screen over does not stay.
    struct EndPlugins {
        Plugins &plugins;
        ~EndPlugins() { plugins.End(); }
    } endPlugins{plugins};
    {
        // Which frame rate cap applies (render_fps, render_fps_battery, render_fps_saver) is read
        // once as the lock starts.
        const animelogon::data::Battery power = animelogon::data::ReadBattery();
        scenes.Power(power.state == animelogon::data::BatteryState::Discharging, power.saver);
        webs.Power(power.state == animelogon::data::BatteryState::Discharging, power.saver);
    }
    for (const std::wstring &p : plan.problems) ALOG(L"theme: %s", p.c_str());
    for (const plan::Display &d : plan.displays) ALOG(L"theme: %s", plan::Describe(d).c_str());
    if (!plan.music.Plays()) ALOG(L"theme: no background music");
    else if (plan.music.soundTrack) ALOG(L"theme: background music the wallpaper's sound track at %g", plan.music.volume);
    else if (plan.music.tracks.size() == 1)
        ALOG(L"theme: background music %s at %g", plan.music.tracks.front().path.c_str(), plan.music.volume);
    else
        ALOG(L"theme: background music %zu files drawn at random at %g", plan.music.tracks.size(), plan.music.volume);

    // One window per display. `shown[i]` is what targets[i] came from.
    std::vector<Presenter::Target> targets;
    std::vector<const plan::Display *> shown;
    StaticCover staticCover;
    bool emergency = false;
    const auto targetOf = [](const plan::Display &d) {
        Presenter::Target t;
        t.rect = d.rect;
        t.canvas = d.canvas;
        t.wallpaper = d.wallpaper;
        t.showComponents = d.showComponents;
        return t;
    };
    auto targetPlan = [&] {
        targets.clear();
        shown.clear();
        for (const plan::Display &d : plan.displays) {
            targets.push_back(targetOf(d));
            shown.push_back(&d);
        }
    };
    targetPlan();

    // A wallpaper that cannot be shown after all -- a video that does not open or stops
    // decoding, an image that cannot be read -- gives way to the built-in one on every display
    // showing it, as ResolveTheme does for one that does not load, and the screen stays covered.
    // `id` is taken by value: it may be a target's own, which this replaces.
    auto fallBack = [&](std::wstring id, const std::wstring &reason) {
        std::vector<plan::Wallpaper> now(targets.size());
        for (size_t i = 0; i < targets.size(); ++i) now[i] = targets[i].wallpaper;
        const std::vector<size_t> changed = plan::ShowBuiltInInstead(&now, id);
        if (changed.empty()) return;
        ALOG(L"overlay: wallpaper %s cannot be shown (%s) -- showing the built-in wallpaper on %zu display(s)",
             id.c_str(), reason.c_str(), changed.size());
        for (size_t i : changed) {
            targets[i].wallpaper = now[i];
            presenter.SetWallpaper(i, now[i]);
        }
    };

    // Videos by wallpaper id, each opened once however many displays show it.
    std::map<std::wstring, std::shared_ptr<VideoPlayer>> players;
    std::set<std::wstring> unplayable;
    // Where on the videos' clock one starts that came while the screen was up; the others start at 0.
    std::map<std::wstring, double> playsFrom;
    const auto startOf = [&](const std::wstring &id) {
        const auto it = playsFrom.find(id);
        return it == playsFrom.end() ? 0.0 : it->second;
    };
    const auto wantsPlayer = [&](const plan::Wallpaper &w) {
        return HasVideo(w) && !(w.source == plan::Source::Scene && scenes.Static(w.id)) && !players.count(w.id) && !unplayable.count(w.id);
    };
    auto openPlayers = [&] {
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
    };
    auto replaceUnplayable = [&] {
        for (const std::wstring &id : unplayable) {
            const auto target = std::find_if(targets.begin(),targets.end(),[&](const auto &t) { return t.wallpaper.id == id; });
            if (target != targets.end() && target->wallpaper.source == plan::Source::Scene) scenes.Fail(id,L"video base could not be opened");
            else fallBack(id,L"it could not be opened");
        }
    };

    // Image wallpapers start reading at once, off this thread. One the device still holds from
    // an earlier appearance, its file unchanged, is ready now.
    auto requestImagesOf = [&](const std::vector<Presenter::Target> &targets) {
        std::set<std::wstring> images;
        for (const Presenter::Target &t : targets)
            if ((t.wallpaper.source == plan::Source::Image || t.wallpaper.source == plan::Source::Scene ||
                 t.wallpaper.source == plan::Source::Plugin || t.wallpaper.source == plan::Source::Web) &&
                !presenter.HasStillParts(t.wallpaper) && images.insert(t.wallpaper.path).second)
                presenter.RequestImage(t.wallpaper.path, t.wallpaper.path, t.wallpaper.coverGain, t.wallpaper.coverOffset);
        for (const Presenter::Target &t : targets)
            for (const plan::Layer &l : t.wallpaper.layers)
                if (!l.shape.empty() && images.insert(l.shape).second) presenter.RequestShape(l);
        for (const Presenter::Target &t : targets)
            if (t.wallpaper.hasStillParts)
                for (const std::wstring &part : t.wallpaper.stillParts)
                    if (images.insert(part).second) presenter.RequestImage(part, part);
        for (const Presenter::Target &t : targets)
            if (t.wallpaper.Covering() && t.wallpaper.hasStillCover)
                for (const std::wstring &cover : t.wallpaper.stillCovers)
                    if (images.insert(cover).second) presenter.RequestImage(cover, cover);
        return images;
    };
    auto requestImages = [&] { presenter.KeepImages(requestImagesOf(targets)); };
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
                    presenter.ImageStatus(t.wallpaper.path) == Presenter::ImageState::Ready);
    }
    const bool still = !opt.windowed && !targets.empty() && !allReady && LoadStill(presenter);
    const bool cover = !opt.windowed && !targets.empty() && (allReady || still);
    if (!cover) {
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

    // What each window shows now: its wallpaper when that is ready, else the still if the
    // screen was covered with it, else black. `ready` turns false while a video has no frame yet
    // or an image is still being read; `changed` turns true when any window's picture is new.
    std::vector<VideoPlayer::Frame> held(targets.size());
    std::vector<Kind> drawn(targets.size(), Kind::Black);
    // `hold`: the videos keep the picture they show (player.h FrameAt); `moved` is set when one moved
    // on to a newer frame.
    auto compose = [&](double t, bool *ready, bool *changed, bool *firstFresh, bool hold = false, bool *moved = nullptr) {
        std::vector<Presenter::Picture> pictures(targets.size());
        for (size_t i = 0; i < targets.size(); ++i) {
            Presenter::Picture &p = pictures[i];
            // The baked still is the primary display's picture: Windows shows it there alone, the
            // others stay black until their own wallpaper is ready.
            p.kind = still && shown[i]->primary ? Kind::Still : Kind::Black;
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
                const Presenter::ImageState state = presenter.ImageStatus(w.path, &failure);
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
    };
    auto rendered = [&](const std::vector<Presenter::Picture> &pictures) {
        for (size_t i = 0; i < pictures.size(); ++i) drawn[i] = pictures[i].kind;
    };

    if (cover) {
        bool ready = true, changed = false;
        const std::vector<Presenter::Picture> pictures = compose(0.0, &ready, &changed, nullptr);
        presenter.Render(pictures, 0.0f, 1.0f);
        rendered(pictures);
        presenter.Show();
        ALOG(L"cover: %s is up, %llu ms after the logon screen", still ? L"the sign-in background" : L"the wallpaper",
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
    const auto engineRate = [&] {
        const animelogon::data::Battery battery = animelogon::data::ReadBattery();
        return animelogon::FrameRateNow(plan.render, battery.state == animelogon::data::BatteryState::Discharging, battery.saver);
    };
    if (!opt.windowed) {
        plugins.Begin(presenter.device(), presenter.primary(), engineRate(), plan.render.quality, settings.audio.device);
        Beat();
    }

    // The components are drawn into the wallpaper's own frames, so they fade out with it. They
    // are set up after the cover and fade in once the wallpaper is up, so the cover never waits
    // for them. Instances drawn alike on several displays share one view, with a cache per window.
    ComponentLayer layer;
    // Started once a component reads or sets the volume or brightness; it outlives the feed.
    std::unique_ptr<SystemControl> system;
    // Started once a component reads how busy the machine is or its network; it outlives the feed.
    std::unique_ptr<MachineFeed> machine;
    MediaControl mediaControl;
    DataFeed feed(g_overlay.session, settings.media);
    feed.SetMediaControl(&mediaControl);
    // What plays, for a web wallpaper's media listeners (web::Playing): while the settings' Media
    // switch is on and someone is signed in -- the boot screen has nobody, and gives none -- with the
    // cover of what plays.
    animelogon::web::Playing playing;
    ULONGLONG playingAt = 0;
    const bool mediaGiven = settings.media && [] (DWORD session) {
        HANDLE token = nullptr;
        if (!WTSQueryUserToken(session, &token)) return false;
        CloseHandle(token);
        return true;
    }(g_overlay.session);
    if (!webs.Empty() && mediaGiven) feed.ReadPictures(true, false);
    // The components' own data, read as they come up and again as the service changes it.
    StoreFeed stores;
    // The components' backends, run by the service while the screen is up.
    ServiceCalls calls;
    const animelogon::RegionalFormat format = clocktext::UserFormat();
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
    animelogon::front::Screen fronts(frontOptions);
    animelogon::data::Snapshot snapshot;
    auto giveMedia = [&] {
        FILETIME utc{};
        GetSystemTimeAsFileTime(&utc);
        webs.SetMedia(playing.Json(mediaGiven, snapshot.media, snapshot.cover, (uint64_t)utc.dwHighDateTime << 32 | utc.dwLowDateTime));
        playingAt = GetTickCount64();
    };
    bool withComponents = false;
    // Every instance set up so far, by key; kept when the displays change, so an instance on the
    // new layout that was on the old is the same view, already laid out and in.
    constexpr size_t kNone = (size_t)-1;
    std::map<std::wstring, size_t> byKey;
    int layerReady = 0;  // 1 the layer is up, -1 it could not be, 0 not tried
    // The instances drawn on some display now, whose <sound>s are heard.
    std::vector<size_t> drawnInstances;
    // The keys the components take, unless the settings say every key wakes the screen: each
    // instance's <permissions><keys>, the primary display's theme's instances first; the first instance
    // to take a key has it.
    auto takeKeys = [&] {
        g_pressKeys.clear();
        wake::KeySet keys;
        if (settings.componentInput)
            for (size_t i = 0; i < shown.size(); ++i)
                for (const plan::Component &c : shown[i]->components) {
                    const auto it = byKey.find(c.key);
                    if (!c.format2 || it == byKey.end() || it->second == kNone) continue;
                    // Each key its <permissions> declares: a built-in method's action, or a call of a
                    // function of its frontend script or its backend, as a button's would be.
                    for (const animelogon::alc::KeyTake &k : c.format2->component().keys) {
                        press::Outcome o{false, k.action, it->second};
                        if (k.action.empty()) {
                            o.call.function = k.function;
                            o.call.args = k.args;
                            o.call.script = k.script;
                        }
                        if (g_pressKeys.emplace((DWORD)k.code, o).second) keys.set(k.code);
                    }
                }
        keyhook::Subscribe(keys);
        if (keys.any()) ALOG(L"components: %zu key(s) taken, one press each time the screen comes up", keys.count());
    };
    // The instances of a theme that has given way to another, and is on no display any more, are over: their
    // scripts get their last words, and the same theme coming back later starts them anew. Before
    // setUpComponents sets up those of the theme that came.
    auto retireComponents = [&](const std::set<std::wstring> &keys) {
        std::vector<size_t> instances;
        for (const std::wstring &key : keys) {
            const auto it = byKey.find(key);
            if (it == byKey.end()) continue;
            if (it->second != kNone) instances.push_back(it->second);
            byKey.erase(it);
        }
        if (instances.empty()) return;
        for (size_t i : instances) g_press.Forget(i);
        fronts.Leave(instances);
        layer.Retire(instances);
        ALOG(L"components: %zu instance(s) left the screen with their theme", instances.size());
    };
    auto setUpComponents = [&] {
        bool any = false;
        for (const plan::Display *d : shown) any = any || !d->components.empty();
        // With none to show, those there were are still to be taken off the displays.
        if (!any && layerReady <= 0) return;
        if (!layerReady) {
            layerReady = layer.Init(presenter.device()) ? 1 : -1;
            // The components share the frame loop with everything else on the screen, the watchdog's
            // heartbeat and a press that wakes it included: they keep to a budget (workbudget.h).
            if (layerReady > 0) layer.LimitWork();
            // Format 2 components show what they choose for the lock screen or the start-up screen.
            const screen::Session at = screen::ReadSession(g_overlay.session);
            layer.SetSession(at.signedIn, at.user);
        }
        if (layerReady < 0) return;
        // For each display the instances it shows, and which of its components each of them is.
        std::vector<std::vector<size_t>> perTarget(targets.size()), places(targets.size());
        for (size_t i = 0; i < shown.size(); ++i) {
            for (const plan::Component &c : shown[i]->components) {
                auto it = byKey.find(c.key);
                if (it == byKey.end()) {
                    size_t index = kNone;
                    if (c.format2 ? !layer.Add(c.format2, settings.clock, format, &index, c.component)
                                   : !layer.Add(c.drawing, settings.clock, format, &index)) {
                        ALOG(L"components: %s could not be set up -- left out", c.key.c_str());
                        index = kNone;
                    }
                    it = byKey.emplace(c.key, index).first;
                }
                if (it->second != kNone) {
                    perTarget[i].push_back(it->second);
                    places[i].push_back((size_t)(&c - shown[i]->components.data()));
                }
                if (it->second != kNone && c.format2 && c.format2->reads().system && !system) {
                    system = std::make_unique<SystemControl>();
                    system->Start();
                    feed.SetSystem(system.get());
                }
                // What runs follows all a component can read, not what its last evaluation did: a
                // counter switched on only when a branch first reads it would show nothing for its
                // first second, and its history would start over each time.
                const bool boot = c.format2 && (c.format2->reads().restart || c.format2->reads().uptime);
                if (it->second != kNone && c.format2 && (c.format2->reads().machine || c.format2->reads().network || boot)) {
                    if (!machine) {
                        machine = std::make_unique<MachineFeed>();
                        feed.SetMachine(machine.get());
                    }
                    machine->Want(c.format2->reads().machine, c.format2->reads().network, boot);
                }
                if (it->second != kNone && c.format2 && c.format2->reads().keyboard) feed.ReadKeyboard();
                if (it->second != kNone && c.format2 && c.format2->reads().store) stores.Want(c.component);
                if (it->second != kNone && c.format2) feed.ReadPictures(c.format2->reads().cover, c.format2->reads().picture);
                if (it->second != kNone && c.format2 && c.format2->reads().sessionData()) feed.ReadSessionData();
            }
        }
        // The stores are there before the components are first drawn: they show their data at once.
        std::map<std::wstring, animelogon::expr::Value> storesNow;
        stores.Poll(&storesNow, true);
        for (const auto &[component, block] : storesNow) {
            layer.SetStore(component, block);
            fronts.Store(component, block);
        }
        std::map<std::wstring, std::vector<std::wstring>> secretsNow;
        stores.Secrets(&secretsNow);
        for (const auto &[component, filled] : secretsNow) {
            layer.SetSecrets(component, filled);
            fronts.Secrets(component, filled);
        }
        withComponents = layer.size() > 0;
        if (withComponents) presenter.SetComponents(&layer, perTarget, places);
        drawnInstances.clear();
        for (const std::vector<size_t> &shownThere : perTarget)
            for (size_t index : shownThere)
                if (std::find(drawnInstances.begin(), drawnInstances.end(), index) == drawnInstances.end()) drawnInstances.push_back(index);
        g_pressSystem = system.get();
        g_pressMedia = &mediaControl;
        // Their frontend scripts: those new start, and what the markup reads of them is there before
        // the script has said anything (what it kept last time).
        {
            std::vector<animelogon::front::Placement> withScripts;
            for (size_t i = 0; i < shown.size(); ++i)
                for (const plan::Component &c : shown[i]->components) {
                    const auto it = byKey.find(c.key);
                    if (!c.format2 || it == byKey.end() || it->second == kNone || !c.format2->component().frontend) continue;
                    if (std::any_of(withScripts.begin(), withScripts.end(), [&](const auto &p) { return p.view == it->second; })) continue;
                    withScripts.push_back({it->second, c.component, animelogon::ComponentDir(c.component), c.instance, shown[i]->themeId,
                                           c.format2, c.values});
                }
            const screen::Session at = screen::ReadSession(g_overlay.session);
            fronts.Cover(at.signedIn, at.user, withScripts);
            for (const animelogon::front::Placement &p : withScripts) layer.SetScript(p.view, fronts.Variables(p.view));
        }
        takeKeys();
        // The placements of components with a backend, for the service, which runs their backends
        // while the screen is up; not on the ordinary desktop (--windowed).
        g_pressCallers.assign(layer.size(), {});
        std::vector<animelogon::backend::Instance> withBackends;
        for (size_t i = 0; i < shown.size(); ++i)
            for (const plan::Component &c : shown[i]->components) {
                const auto it = byKey.find(c.key);
                if (!c.format2 || it == byKey.end() || it->second == kNone) continue;
                g_pressCallers[it->second] = {c.component, c.instance, shown[i]->themeId};
                if (animelogon::alc::HasBackend(c.format2->component()))
                    withBackends.push_back({c.component, c.instance, shown[i]->themeId, shown[i]->monitorKey, c.values, {}});
            }
        if (!opt.windowed) {
            const screen::Session at = screen::ReadSession(g_overlay.session);
            calls.Cover(at.signedIn, at.user, std::move(withBackends));
        }
        g_pressCalls = &calls;
        // The components' buttons take presses while this screen is up, unless the settings say
        // every press wakes it.
        if (withComponents && settings.componentInput) {
            g_pressPresenter = &presenter;
            g_pressLayer = &layer;
            g_pressFronts = &fronts;
        }
    };
    Beat();
    setUpComponents();
    // Never past this scope, which the layer outlives.
    struct PressScope {
        ~PressScope() {
            g_pressPresenter = nullptr;
            g_pressLayer = nullptr;
            g_pressPointer = 0;
            g_pressSystem = nullptr;
            g_pressMedia = nullptr;
            g_pressCalls = nullptr;
            g_pressFronts = nullptr;
            g_pressCallers.clear();
            g_pressKeys.clear();
            keyhook::Subscribe({});
            g_press.Cancel();
        }
    } pressScope;
    // The web wallpapers have the pointer, and the clicks their themes let them take, under the same
    // setting; never past this scope.
    struct WebInput {
        ~WebInput() {
            g_webs = nullptr;
            g_webPointer = 0;
            g_webThemes.clear();
        }
    } webInput;
    webs.SetInput(settings.componentInput);
    if (settings.componentInput) g_webs = &webs;
    // A scene that follows the battery reads it without any components too.
    bool scenesFollow = false;
    auto lookAtWallpapers = [&] {
        scenesFollow = std::any_of(plan.displays.begin(), plan.displays.end(), [](const plan::Display &d) { return (bool)d.wallpaper.follows; });
        g_webThemes.clear();
        for (const plan::Display &d : plan.displays)
            if (d.wallpaper.source == plan::Source::Web) g_webThemes.emplace_back(d.rect, d.themeId);
    };
    lookAtWallpapers();
    if ((withComponents || !webs.Empty() || scenesFollow) && feed.Poll(&snapshot)) {
        if (withComponents) layer.SetData(snapshot);
    }
    // What the scenes follow, at time `t` of theirs.
    const auto sceneInputsAt = [&](double t) {
        animelogon::scene::Inputs in;
        FILETIME utc{};
        GetSystemTimeAsFileTime(&utc);
        animelogon::scene::SetData(&in.data, snapshot, ((uint64_t)utc.dwHighDateTime << 32) | utc.dwLowDateTime);
        in.data.time = t;
        return in;
    };
    if (!webs.Empty()) giveMedia();
    if (withComponents) {
        presenter.SetComponentOpacity(0.0f);
        ALOG(L"components: %zu instance(s) set up", layer.size());
    }
    // By default the components go where Windows puts its password box, which LogonUI may not
    // have drawn yet; it is looked for again below until found.
    bool componentsPlaced = false;
    auto componentsStart = [&] {
        componentsPlaced =
            !withComponents || opt.windowed || plan.componentDisplays != animelogon::ComponentDisplays::Auto;
    };
    componentsStart();
    auto placeComponents = [&] {
        RECT monitor{};
        const wchar_t *why = L"";
        if (componentsPlaced || !screen::CredentialMonitor(&monitor, &why) || !presenter.MoveComponentsTo(monitor)) return;
        componentsPlaced = true;
        std::wstring key = L"?";
        for (const plan::Display *d : shown)
            if (EqualRect(&d->rect, &monitor)) key = d->monitorKey;
        ALOG(L"components: the password box is on display %s %ldx%ld (%s) -- the components are drawn there", key.c_str(),
             monitor.right - monitor.left, monitor.bottom - monitor.top, why);
    };
    placeComponents();

    HPOWERNOTIFY power =
        RegisterPowerSettingNotification(g_overlay.inputWindow, &kConsoleDisplayState, DEVICE_NOTIFY_WINDOW_HANDLE);
    // Raw input, the rescue hotkey, the display's power state and the keyboard hook's word all go
    // to the primary window; when the windows are made again they move to the new one. A press
    // still queued for the old window is read first, so none is lost in between. Raw input that
    // cannot move would leave a screen a click cannot wake: `inputLost`, and the screen is laid out
    // again from the start, where raw input that cannot be registered leaves the screen to Windows.
    bool inputLost = false;
    auto bindInput = [&](HWND window) {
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
    };

    if (cover) {
        openPlayers();
        replaceUnplayable();
    }
    bool done = false;
    LiveEnd end = LiveEnd::Leave;
    Beat();

    // The audio configuration is global (the audio system's own); what plays is the primary
    // display's theme's background music (plan.h Music): its wallpaper's sound track, in step with
    // the video, or a music file in its own time. Music still playing from before -- the displays
    // changed and the screen is laid out again -- goes on as it is.
    AudioSystem &audio = g_music;
    std::wstring &track = g_musicTrack;  // the wallpaper whose sound track plays as the music, if any
    const bool musicOn = audio.Playing();
    if (!musicOn) {
        // A plugin's engine plays its own sound, which gives way to other programs' as the music does.
        bool engineSounds = false;
        for (const auto &target : targets) engineSounds = engineSounds || target.wallpaper.source == plan::Source::Plugin;
        audio.Open(settings.audio, engineSounds);
        track.clear();
    }
    g_musicToDesktop = false;
    bool wokeAway = false;  // ended because a wake took the screen away
    // `keep_display_on` (displayhold.h): held on the frame loop's ticks, let go at the wake and,
    // whatever ends the appearance, when this goes out of scope.
    displayhold::Request displayHold;
    bool onBattery = false;
    ULONGLONG powerReadAt = 0;

    // A spectrum listens to the output device while the screen is up, and is drawn every frame
    // while its bands move (animelogon/audiocapture.h). It listens where the music plays: the output
    // chosen in the settings while it is there, else the signed-in person's.
    // A scene that follows the sound (audio.*) hears the same, as four smoothed measures.
    bool scenesListen = scenes.Listens();
    // The components' spectra and a web wallpaper's page ask to hear what plays later, in the frame
    // loop (below).
    bool listening = scenesListen;
    if (scenesListen) ALOG(L"scene: a scene follows the sound, so the output device is listened to");
    animelogon::AudioCapture capture;
    animelogon::spectrum::Analyzer analyzer;
    animelogon::spectrum::Frame heard;
    animelogon::spectrum::Sound sceneSound;
    std::vector<float> samples, ownSound, ownLeft, ownRight;
    std::vector<float> heardLeft, heardRight;  // what a web wallpaper's page hears, the channels apart
    bool readingTrack = false;  // the spectrum has read the wallpaper's own sound: said once in the log
    // The output device chosen in the settings while it is there, else the signed-in person's.
    const auto listenTo = [chosen = settings.audio.device] { return AudioSystem::ListeningDevice(chosen); };
    if (listening) capture.Start(listenTo);
    const double refresh = RefreshSeconds();
    Beat();
    if (!opt.windowed && !done) AudioSystem::RememberConsoleDefault();
    // The plan's background music, a sound track from `position` seconds, where its video is.
    auto startMusic = [&](double position) {
        const plan::Wallpaper &first = targets.front().wallpaper;
        if (plan.music.soundTrack && first.source == plan::Source::Web) {
            // The page's own sound, as it makes it.
            if (webs.Sounds(first.id)) {
                const std::wstring id = first.id;
                audio.PlayStream([&webs, id](float *out, size_t frames) { return webs.Audio(id, out, frames); }, kFadeSeconds,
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
    };
    if (!opt.windowed && !done && !musicOn) startMusic(0.0);
    // Whether the plan has background music that can be heard, for wallpaper.volume.
    auto hasMusic = [&] {
        const animelogon::AudioSettings &a = settings.audio;
        return plan.music.Plays() && plan.music.volume > 0.0f && a.enabled && a.volume > 0 && a.music.enabled &&
               a.music.volume > 0;
    };

    // A video that stops decoding gives way to the built-in wallpaper, and its sound track
    // stops with it. Returns false when the cause was a lost device, which ends the appearance.
    auto replaceFailed = [&] {
        if (emergency) return true;
        for (auto it = players.begin(); it != players.end();) {
            if (!it->second->failed()) {
                ++it;
                continue;
            }
            if (presenter.DeviceLost()) return false;
            const std::wstring id = it->first, why = it->second->failure();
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
    };

    auto staticAfterReset = [&] {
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
    };
    if (presenter.DeviceLost() && !staticAfterReset()) {
        ALOG(L"overlay: the graphics device was lost -- exiting so a fresh one starts");
        done = true;
    }

    // Until every display has its wallpaper -- a video's first frame, an image read -- the still
    // stays up (or, without one, the windows stay hidden), so the change from Windows'
    // background -- that same picture, baked -- to the wallpaper is not a change at all.
    for (const ULONGLONG until = GetTickCount64() + kFirstFrameWaitMs; !done && !emergency;) {
        Beat();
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
            if (!presenter.Render(pictures, 0.0f, 1.0f) && presenter.DeviceLost() && !staticAfterReset()) done = true;
            rendered(pictures);
            break;
        }
        Sleep(5);
    }
    Beat();
    if (!done) {
        if (!emergency) presenter.Show();
        Watch(watchdog::kLiveMs, L"showing the screen");
        ALOG(L"overlay: live on %zu display(s), %llu ms after the logon screen; the watchdog allows the frame loop %llu s",
             targets.size(), GetTickCount64() - g_overlay.seenAt, watchdog::kLiveMs / 1000);
    }
    if (!done && !opt.windowed) {
        g_otherDisplays.Prepare(plan, settings.otherDisplays, WakeSeconds(plan));
        g_momentStills.Keep(plan);
    }

    // --- frame loop --------------------------------------------------------------------
    HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    const ULONGLONG start = GetTickCount64();
    double entranceStart = PreciseSeconds();  // what the components' entrances count from
    // A plugin's components come in with the picture its engine draws, its first frame, not with the
    // still before it; within Plugins::kEntranceWaitMs whatever the engine does (plugins.h).
    bool entranceHeld = withComponents && plugins.FirstFrameDue();
    bool componentsFading = withComponents;
    videocap::VideoPace videoPace;   // when a video moves on to a newer frame, under the wallpaper's cap
    videocap::Gate componentGate;    // when components moving on their own are drawn, under theirs
    int capNow = animelogon::kFpsDisplay;  // the wallpaper's cap the last tick kept to, for the log
    // The video's clock stands still while the panel is dark or the machine sleeps.
    const double clockStart = screen::AwakeSeconds();
    double darkFor = 0.0, darkSince = 0.0;
    trackfollow::Follow follow;  // the picture's time while it follows a sound track
    bool wasOn = true, wasStopped = false, wasHushed = false;
    int awayTicks = 0;
    int notLogonTicks = 0;  // exit checks in a row with the session not at its logon screen
    // When to lay the screen out again for the displays that changed under the windows, once they
    // hold still (0: no change waiting); when the first of those changes came; and when the layout
    // was last compared.
    ULONGLONG relayoutAt = 0, changingSince = 0, lastLayoutCheck = 0;
    // The layout the last comparison found: seeing the same new layout again is not another change.
    std::vector<RECT> layoutSeen = madeFor;
    // No display was attached at the last look: the screen is still laid out for those before.
    bool displaysGone = false;

    // A scene's renderer and a plugin's engine are made for the layout they started with.
    auto anyScene = [](const plan::Plan &p) {
        return std::any_of(p.displays.begin(), p.displays.end(), [](const plan::Display &d) {
            return d.wallpaper.source == plan::Source::Scene || d.wallpaper.source == plan::Source::Plugin ||
                   d.wallpaper.source == plan::Source::Web;
        });
    };

    // Lays the screen out again for the displays as they are now, without uncovering it even for a
    // frame: the new windows are made, drawn and shown over the old ones, which go only then. The
    // keyboard hook stays in, the videos keep playing where they were and the sound track with
    // them. `t` is the videos' clock. Fallback when only the long way will do: tearing the
    // appearance down and going live afresh, as a layout with a scene wallpaper needs.
    enum class Relaid { Done, NoDisplays, Fallback, DeviceLost };
    auto relayOut = [&](double t) -> Relaid {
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
        held.assign(targets.size(), VideoPlayer::Frame{});
        drawn.assign(targets.size(), Kind::Black);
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
    };

    // --- another time period's theme, while the screen is up ---------------------------------
    // A period of the rotation begins or ends (rotation::TurnPeriod): its theme takes the place of the one
    // before on this very screen, once that is in nobody's way (lockedturn.h). It is made ready first, off
    // this thread, and then comes in from one frame to the next, under the picture there was, which fades
    // out. The windows, the keyboard hook and raw input stay as they are throughout, and so does every
    // display whose theme does not change: its wallpaper, its components and what their scripts hold.
    const bool turns = !opt.windowed || !opt.sandbox.empty();  // a development run writes only in a sandbox
    std::shared_ptr<Coming> coming;
    std::vector<Presenter::Target> comingTargets;  // the displays that change, their images asked for
    ULONGLONG turnLookAt = 0, comingReadyAt = 0, comingCheckAt = 0;
    std::set<std::wstring> givingWay;                    // the themes the last one made ready was to replace
    std::optional<animelogon::rotation::State> rotated;  // rotation.ini as it is
    double turnedAt = 0.0, fadeAt = -1.0, faded = 0.0;   // when the theme came in; when the old picture's fade last moved, and how far it is
    double coverDrawnAt = 0.0, coverGap = 0.0;           // when a frame of it was last drawn, and the longest wait for one, for the log
    std::vector<std::shared_ptr<VideoPlayer>> parting;   // videos of the theme that went, still to be closed
    bool musicDue = false;                               // the new theme's music, once the old one's has faded out
    ULONGLONG listenLookAt = 0;                          // when to look whether anything still follows the sound

    // Whether another period's theme is due: cheap enough for the frame loop, no theme being read.
    auto periodDue = [&](animelogon::rotation::State *then) {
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
    };
    auto mayTurn = [&](const std::set<std::wstring> &themes) {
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
        in.waiting = calls.Waiting();
        for (const std::wstring &theme : themes)
            if (const auto it = g_touched.find(theme); it != g_touched.end()) {
                const uint64_t ago = GetTickCount64() - it->second;
                in.touchedMs = in.touchedMs ? std::min(*in.touchedMs, ago) : ago;
            }
        return lockedturn::May(in);
    };
    auto letComingGo = [&](const wchar_t *why) {
        if (!coming) return;
        ALOG(L"rotation: the theme made ready for this screen is let go of -- %s", why);
        Beat();
        coming.reset();
        if (!comingTargets.empty()) requestImages();
        comingTargets.clear();
        comingReadyAt = 0;
    };
    // Whether every picture the new targets draw has been read, or cannot be.
    auto imagesSettled = [&] {
        const auto reading = [&](const std::wstring &id) { return presenter.ImageStatus(id) == Presenter::ImageState::Reading; };
        for (const Presenter::Target &x : comingTargets) {
            const plan::Wallpaper &w = x.wallpaper;
            const bool still = w.source == plan::Source::Image || w.source == plan::Source::Scene || w.source == plan::Source::Plugin ||
                               w.source == plan::Source::Web;
            if (still && !presenter.HasStillParts(w) && reading(w.path)) return false;
            for (const plan::Layer &l : w.layers)
                if (!l.shape.empty() && reading(l.shape)) return false;
            if (w.hasStillParts && std::any_of(w.stillParts.begin(), w.stillParts.end(), reading)) return false;
            if (w.Covering() && w.hasStillCover && std::any_of(w.stillCovers.begin(), w.stillCovers.end(), reading)) return false;
        }
        return true;
    };
    // The music plays on when the new theme has the same.
    auto sameMusic = [](const plan::Music &a, const plan::Wallpaper &wa, const plan::Music &b, const plan::Wallpaper &wb) {
        if (!a.Plays() || !b.Plays()) return a.Plays() == b.Plays();
        if (a.soundTrack != b.soundTrack || a.volume != b.volume) return false;
        return a.soundTrack ? wa.id == wb.id && wa.values == wb.values : a.tracks == b.tracks && a.crossfade == b.crossfade;
    };
    // `coming` comes in, `t` on the videos' clock. With the display lit, the pictures it replaces are kept
    // first, as they are at this moment, to fade out over it.
    auto turnTo = [&](double t, bool lit) {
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
        if (!webs.Empty() && mediaGiven) feed.ReadPictures(true, false);
        if (withComponents || !webs.Empty() || scenesFollow) {
            if (feed.Poll(&snapshot) && withComponents) fronts.Data(snapshot);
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
    };
    // Once a turn of the frame loop, after its picture was drawn.
    auto tendTurn = [&](ULONGLONG now, double t) {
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
    };

    // What reached the glass on the first display, for the log.
    int shownFrames = 0;
    double firstT = -1.0, lastT = 0.0;
    // How often the screen was drawn before a wake, for anything, from the first draw to the last.
    int drawsBeforeWake = 0;
    double firstDraw = -1.0, lastDraw = 0.0;
    double drawnAt = 0.0;  // when the screen was last drawn, for anything
    std::wstring componentRates;  // what the components keep to (ComponentLayer::DescribeRates), logged as it changes
    ULONGLONG lastExitCheck = 0;
    ULONGLONG lastKeepTop = 0;
    // Whether the logon desktop is the one in front, which a plugin's engine draws for (plugins.h).
    ULONGLONG glassAt = 0;
    bool onGlass = true;
    // How the wake transition went, for the log: the frames drawn, how many of them moved it on,
    // and the longest wait between two of them.
    int wakeFrames = 0, wakeSteps = 0;
    float wakeK = 0.0f, wakeDrawnK = -1.0f;
    double wakeDrawnAt = 0.0, wakeGap = 0.0;
    // A wake goes to a plugin's engine first, when one is drawing on the primary display: the screen's
    // own transition waits while it is handed over, and runs only if it is not taken (plugins.h).
    enum class Handing { NotYet, Waiting, Over };
    Handing handing = Handing::NotYet;

    while (!done) {
        double period = 1.0 / 30.0;
        for (auto &[id, player] : players) period = std::min(period, player->frameSeconds());
        period = std::max(period, 1.0 / 120.0);
        if (g_overlay.woke) period = std::min(period, refresh);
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

        Beat();
        if (!PumpMessages()) {  // WM_QUIT: rescue hotkey or shutdown
            end = LiveEnd::Leave;
            break;
        }
        // A mode change may remove the device before the next Present or decoder error.
        if (!emergency && presenter.DeviceLost() && !staticAfterReset()) {
            end = LiveEnd::Leave;
            break;
        }

        const ULONGLONG now = GetTickCount64();
        if (opt.stallAfter && now - start > (ULONGLONG)opt.stallAfter * 1000) Stall(presenter, opt.stallGpu);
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
        {
            animelogon::data::Wallpaper w;
            w.volume = hasMusic() ? g_overlay.wallpaperLevel : -1.0f;
            w.mute = g_overlay.wallpaperMute;
            feed.SetWallpaper(w);
        }
        if (!emergency && (withComponents || !webs.Empty() || scenesFollow) && feed.Poll(&snapshot)) {
            if (withComponents) {
                layer.SetData(snapshot);
                fronts.Data(snapshot);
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
                    fronts.Store(component, block);
                }
            std::map<std::wstring, std::vector<std::wstring>> secretsNow;
            if (stores.Secrets(&secretsNow))
                for (const auto &[component, filled] : secretsNow) {
                    layer.SetSecrets(component, filled);
                    fronts.Secrets(component, filled);
                }
        }
        // The backends: whether each is up, what they wrote, then which buttons still wait -- so a
        // call's change is shown before its button lets go of pending:. The frontend scripts hear of
        // it all in the same order: a call's change comes before its answer.
        if (!emergency && withComponents) {
            using animelogon::backend::Kind;
            for (const animelogon::backend::Message &m : calls.Take()) {
                if (m.kind == Kind::Store) {
                    layer.SetStore(m.component, m.whole);
                    fronts.Store(m.component, m.whole);
                } else if (m.kind == Kind::Ready) {
                    layer.SetReady(m.component, m.ok);
                    fronts.Ready(m.component, m.ok);
                } else if (m.kind == Kind::Signal) {
                    fronts.Signal(m.component, m.caller, m.text, m.function, m.values.empty() ? animelogon::expr::Value() : m.values[0]);
                } else if (m.kind == Kind::Reply) {
                    fronts.Reply(m.id, m.ok, m.values, m.text);
                }
            }
            for (size_t i : calls.TakeChanged()) layer.SetPending(i, calls.Pending(i));
        }
        // The frontend scripts: what the markup reads of them, the calls of their backends, the
        // actions they ask for (checked against what each names), and the keys they take.
        if (!emergency && withComponents) {
            animelogon::front::Out said = fronts.Tick();
            for (size_t view : said.vars) layer.SetScript(view, fronts.Variables(view));
            for (animelogon::front::Out::Call &c : said.calls) calls.CallScript(c.id, c.component, c.caller, c.function, c.args);
            for (const animelogon::front::Out::Write &w : said.writes) calls.Write(w.component, w.changes);
            for (const animelogon::front::Out::Act &a : said.acts)
                if (Pressing()) Act(press::Outcome{false, a.action, a.view}, L"", false, true);
        }
        // Once woken they are not evaluated again: they leave with the screen, whose way out is then
        // drawn at the display's rate however much they cost.
        const bool componentsChanged = withComponents && !emergency && !g_overlay.woke && layer.Tick();
        // The components' <sound>s that came in, heard while the screen is lit and nobody has woken it.
        if (withComponents && !emergency)
            for (const ComponentLayer::Sound &sound : layer.TakeSounds(drawnInstances))
                if (draw && !g_overlay.woke) audio.PlayEffect(sound.path, sound.volume);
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

        // Once its sound track plays, the video follows the track's clock instead.
        double t = pictureClock, played = 0.0;
        if (audio.TrackClock(&played)) t = follow.At(pictureClock, startOf(track) + played);
        else follow.Let();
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

        // Woken: the screen gives way to the sign-in screen as the primary display's theme says
        // (plan.h): fading, growing as it fades, sliding up off the display, or at once.
        float opacity = 1.0f, leaveScale = 1.0f, leaveRise = 0.0f;
        if (g_overlay.woke) {
            const float k = wakeK = WakeProgress(plan, shownAt);
            const float c = std::min(k, 1.0f), smooth = c * c * (3.0f - 2.0f * c);
            switch (plan.wake) {
            case animelogon::WakeStyle::Zoom:
                opacity = 1.0f - smooth;
                leaveScale = 1.0f + 0.08f * (1.0f - (1.0f - c) * (1.0f - c) * (1.0f - c));
                break;
            case animelogon::WakeStyle::Slide: leaveRise = -smooth; break;
            case animelogon::WakeStyle::Cut: opacity = 0.0f; break;
            default: opacity = 1.0f - c; break;
            }
            if (k >= 1.0f) {  // gone: hand the screen back and park
                opacity = 0.0f;
                done = true;
                end = LiveEnd::Dismissed;
                wokeAway = true;
            }
            presenter.SetLeave(leaveScale, leaveRise);
        }
        if (!opt.windowed) g_otherDisplays.Live(g_overlay.woke, WakeProgress(plan, shownAt));

        // A video that stopped decoding is replaced before this tick's picture is composed, so
        // the built-in wallpaper is drawn in its place at once.
        if (!done && !replaceFailed()) {
            if (staticAfterReset()) continue;
            ALOG(L"overlay: the graphics device was lost -- exiting so a fresh one starts");
            end = LiveEnd::Leave;
            break;
        }

        if (draw && emergency) {
            staticCover.Opacity(opacity);
        } else if (draw) {
            // Drawn only when something on it changed: a still wallpaper costs nothing between
            // the minutes, and a high refresh rate need not cost a full-screen draw per tick.
            bool fresh = lit || componentsChanged || g_overlay.woke || componentsFading;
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
            const std::vector<Presenter::Picture> pictures = compose(t, &ready, &changed, &firstFresh, !videoOpen, &moved);
            if (moved) videoPace.Shown(fpsCap, t);
            // Components moving on their own are drawn once a step of the fastest cap among them.
            const int componentRate = withComponents ? layer.MotionRate() : animelogon::kFpsStill;
            // The picture of the theme that gave way, over the new one: whole until that is all there, its
            // components laid out too and their scripts run, then fading out.
            if (presenter.Covered()) {
                if (fadeAt >= 0.0) {
                    faded += std::clamp(shownAt - fadeAt, 0.0, kFadeStepMost);
                    fadeAt = shownAt;
                } else if ((ready && !(withComponents && (layer.Unseen(drawnInstances) || fronts.Starting(drawnInstances)))) ||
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
                    if (staticAfterReset()) continue;
                    ALOG(L"overlay: the graphics device was lost -- exiting so a fresh one starts");
                    end = LiveEnd::Leave;
                    break;
                }
            }
        }
        if (!draw) {
            // Nobody sees it fade.
            if (presenter.Covered()) {
                presenter.Cover(0.0f);
                ALOG(L"rotation: the display went dark %.0f ms after the theme came up -- the picture before is gone with it",
                     (PreciseSeconds() - turnedAt) * 1000.0);
            }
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

        if (now - lastKeepTop > 500) {
            lastKeepTop = now;
            if (emergency) staticCover.KeepOnTop(); else presenter.KeepOnTop();
        }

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
                    break;
                }
            } else {
                awayTicks = 0;
            }
            if (events::IsSet(events::kStop) || animelogon::machine::Paused()) {
                g_overlay.leaving = true;
                end = LiveEnd::Leave;
                break;
            }
            // A restart from a live lock or logon screen -- Windows Update's overnight restart, or
            // "Update and restart" from the power button -- keeps this desktop and this session,
            // so nothing above sees the screen go. Dismissed rather than left: the process stays,
            // so the launcher has nothing to replace.
            if (GoingDown()) {
                ALOG(L"overlay: Windows is shutting down or restarting -- off the screen");
                end = LiveEnd::Dismissed;
                break;
            }
            if (g_overlay.hadUser && s.console && !s.signedIn) {
                ALOG(L"overlay: this session's user was signed out in place (a shutdown or restart) -- off the screen");
                end = LiveEnd::Dismissed;
                break;
            }
            // Two readings a second apart, so a passing state never takes the video away.
            notLogonTicks = s.AtLogonStage() ? 0 : notLogonTicks + 1;
            if (notLogonTicks >= 2) {
                ALOG(L"overlay: the session left its logon screen (state %d) -- off the screen", s.state);
                end = LiveEnd::Dismissed;
                break;
            }
        }

        if (emergency || g_overlay.woke) letComingGo(emergency ? L"the graphics device was reset" : L"the screen is woken");
        else if (!done) tendTurn(now, t);

        // The windows were laid out for displays that are no longer there.
        if (g_overlay.displaysChanged && emergency && !g_overlay.woke && !opt.windowed) {
            if (!staticAfterReset()) { end = LiveEnd::Leave; break; }
            continue;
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
                break;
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
                break;
            } else if (relaid == Relaid::Fallback) {
                ALOG(L"overlay: the displays changed -- laying the screen out again from the start");
                g_overlay.rebuildForDisplays = true;
                end = LiveEnd::Rebuild;
                break;
            }
        }

        if (opt.seconds && now - start > (ULONGLONG)opt.seconds * 1000) {
            end = LiveEnd::Leave;
            break;
        }
    }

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

// How long the watchdog waits for its last words and for the screen to be taken off. Both take a
// millisecond or two; a log file on a disk that does not answer, or a window manager that does not,
// is not waited for.
constexpr DWORD kLastWordsMs = 500;

// The watchdog takes the screen off before it ends the process (screenoff.h), from a thread of its
// own: whatever it calls is not to hold up the ending.
std::atomic<bool> g_screenOff{false};
screenoff::Result g_screenOffResult;
DWORD WINAPI TakeScreenOff(void *) {
    g_screenOffResult = screenoff::Now();
    g_screenOff.store(true);
    return 0;
}

// Writes a line without waiting for another thread's write, trying again for a moment: a main thread
// stuck while it writes would hold the log for good.
template <class... Args> void SayAsTheWatchdog(const wchar_t *format, Args... args) {
    for (int i = 0; i < 40 && !animelogon::log::TryWrite(format, args...); ++i) Sleep(5);
}

// The watchdog's last words, from a thread of its own: the main thread may be stuck holding
// whatever writing a line needs, and the process is ended whether or not this got through. Then how
// taking the screen off went, which it waits for a little.
DWORD WINAPI SayStuck(void *) {
    const ULONGLONG now = GetTickCount64(), beat = g_heartbeat.load();
    SayAsTheWatchdog(L"watchdog: nothing has moved for %llu ms while %s (%llu s allowed) -- ending the process "
                     L"with exit code %d, so Windows' sign-in shows and the next overlay starts dismissed",
                     now > beat ? now - beat : 0ull, g_phase.load(), g_limit.load() / 1000, kExitDismissed);
    for (int i = 0; i < 200 && !g_screenOff.load(); ++i) Sleep(1);
    if (!g_screenOff.load()) {
        SayAsTheWatchdog(L"watchdog: the screen was not off yet");
        return 0;
    }
    const screenoff::Result &r = g_screenOffResult;
    if (r.failed)
        SayAsTheWatchdog(L"watchdog: the screen taken off in %.1f ms -- %d window(s) cloaked, %d the window manager refused; "
                         L"the processes of %d job(s) ended",
                         r.ms, r.windows, r.failed, r.jobs);
    else
        SayAsTheWatchdog(L"watchdog: the screen taken off in %.1f ms -- %d window(s) cloaked, the processes of %d job(s) ended",
                         r.ms, r.windows, r.jobs);
    return 0;
}

// A development run (--windowed) on a machine where AnimeLogon is installed leaves its launcher alone.
bool g_development = false;

// Ends the process if preparing a screen, a live screen's loop, or closing its videos stops
// moving (watchdog.h). The launcher then starts a parked overlay, dismissed, and Windows' own
// screen is back within seconds. A long gap between its own rounds is the machine having slept:
// the count starts again then, rather than ending an overlay that was only asleep.
//
// Nothing else is done on the way out, by design: everything this process holds -- its windows, the
// graphics device and the memory the card holds for it, the videos, the sound, the keyboard hook, the
// child processes' jobs -- Windows lets go of as the process ends, and none of it can be let go of
// here, since the main thread, which is stuck, holds it. Only taking the screen off does not wait for
// Windows: how soon a process being ended leaves the glass is up to Windows -- about half a second in
// a virtual machine, with its main thread waiting on the graphics driver -- and the whole ending has
// taken it tens of seconds on a card far behind (endingwatch.h).
void StartWatchdog() {
    std::thread([] {
        watchdog::Rule rule;
        for (;;) {
            Sleep((DWORD)watchdog::kRoundMs);
            const bool watched = g_watched.load();
            ULONGLONG gap = 0;
            const watchdog::Verdict v = rule.Round(GetTickCount64(), g_heartbeat.load(), g_limit.load(), &gap);
            if (v == watchdog::Verdict::AfterGap && watched) {
                animelogon::log::TryWrite(L"watchdog: %llu ms passed between two of its rounds (the machine slept) -- "
                                          L"the count starts again", gap);
            } else if (v == watchdog::Verdict::Stuck && watched && g_watched.load()) {
                HANDLE waits[2];
                DWORD n = 0;
                if (HANDLE off = CreateThread(nullptr, 0, TakeScreenOff, nullptr, 0, nullptr)) waits[n++] = off;
                if (HANDLE said = CreateThread(nullptr, 0, SayStuck, nullptr, 0, nullptr)) waits[n++] = said;
                if (n) WaitForMultipleObjects(n, waits, TRUE, kLastWordsMs);
                for (DWORD i = 0; i < n; ++i) CloseHandle(waits[i]);
                // From here the launcher watches the process go (endingwatch.h).
                if (!g_development) events::Signal(events::kEnding, true);
                TerminateProcess(GetCurrentProcess(), kExitDismissed);
            }
        }
    }).detach();
}

// A crash ends the process at once. Windows Error Reporting would otherwise hold it -- and its
// topmost windows, over the password box -- while it collected a report. The exception's code is
// the exit code, so the launcher's log says what happened; the launcher counts any such ending
// as dismissed (overlayexit.h).
LONG WINAPI EndAtOnce(EXCEPTION_POINTERS *e) {
    const DWORD code = e && e->ExceptionRecord ? e->ExceptionRecord->ExceptionCode : overlayexit::kDismissed;
    TerminateProcess(GetCurrentProcess(), code);
    return EXCEPTION_EXECUTE_HANDLER;
}

// The C runtime's own way out for a bad argument goes straight to error reporting.
void BadArgument(const wchar_t *, const wchar_t *, const wchar_t *, unsigned, uintptr_t) {
    constexpr DWORD kInvalidCRuntimeParameter = 0xC0000417;
    TerminateProcess(GetCurrentProcess(), kInvalidCRuntimeParameter);
}

void EndOnCrash() {
    SetErrorMode(GetErrorMode() | SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    SetUnhandledExceptionFilter(EndAtOnce);
    _set_invalid_parameter_handler(BadArgument);
    // abort() -- std::terminate's end too -- exits with code 3 without asking for a report.
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
}

}  // namespace

int wmain(int argc, wchar_t **argv) {
    EndOnCrash();
    const Options opt = ParseOptions(argc, argv);
    g_still = opt.windowed && opt.still;
    g_development = opt.windowed;
    // A development run beside an installed AnimeLogon keeps out of its settings and its log.
    if (opt.windowed && !opt.sandbox.empty()) animelogon::paths::UseSandbox(opt.sandbox);
    if (!opt.bakePreview.empty()) {
        DeclareDpi();
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        MFStartup(MF_VERSION, MFSTARTUP_LITE);
        const bool ok = bake::Refresh(opt.bakePreview);
        MFShutdown();
        return ok ? 0 : 1;
    }
    if (!opt.stillsPreview.empty()) {
        DeclareDpi();
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        MFStartup(MF_VERSION, MFSTARTUP_LITE);
        const bool ok = OtherDisplays::Preview(opt.stillsPreview);
        MFShutdown();
        return ok ? 0 : 1;
    }
    animelogon::log::Open(animelogon::paths::LogPath(L"overlay.log"));
    // Windows tells energy saver's state shortly after asking: asked now, it is known by the time
    // the first lock screen reads the battery for its frame rates.
    animelogon::data::WatchEnergySaver();
    DeclareDpi();
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const HRESULT mfStart = MFStartup(MF_VERSION, MFSTARTUP_LITE);
    if (FAILED(mfStart)) ALOG(L"overlay: MFStartup failed (0x%08X)", mfStart);
    ProcessIdToSessionId(GetCurrentProcessId(), &g_overlay.session);
    g_overlay.hadUser = opt.hadUser;

    animelogon::instance::Guard guard;
    if (!opt.windowed && guard.Acquire(animelogon::instance::OverlayName(), true) != animelogon::instance::Result::Acquired) {
        ALOG(L"overlay: another overlay already owns this desktop -- exiting");
        return 0;
    }

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kWindowClass;
    RegisterClassExW(&wc);

    // Session lock and unlock notifications arrive at a window that is never shown.
    HWND notify = CreateWindowExW(0, kWindowClass, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, wc.hInstance, nullptr);
    if (!opt.windowed && (!notify || !WTSRegisterSessionNotification(notify, NOTIFY_FOR_THIS_SESSION)))
        ALOG(L"overlay: no session notifications (%lu) -- relying on the session state", GetLastError());
    // So do the display's power changes, between appearances too: music a wake left playing pauses
    // while the sign-in screen's panel is dark (TendMusic).
    if (!opt.windowed && notify && !RegisterPowerSettingNotification(notify, &kConsoleDisplayState, DEVICE_NOTIFY_WINDOW_HANDLE))
        ALOG(L"overlay: no display power notifications between appearances (%lu)", GetLastError());

    Presenter presenter;
    // How scenes and web wallpapers have fared, which both count failures in.
    WallpaperHealth health;
    Scenes scenes(health);
    WebWalls webs(health);
    Plugins plugins;
    if (!MakeDevice(presenter)) return (int)overlayexit::kNoDevice;
    if (!opt.windowed) LoadStill(presenter);
    g_overlay.seenAt = GetTickCount64();
    StartWatchdog();

    // Park, appear, hand back, park again. Once dismissed, the parked wait holds the video off
    // the screen until the session is used and locked afresh.
    bool dismissed = opt.dismissed;
    for (;;) {
        if (!opt.windowed && !opt.now && !WaitForLogonScreen(presenter, scenes, plugins, &dismissed)) break;

        LiveEnd end = GoLiveOnce(presenter, scenes, plugins, webs, opt, wc.hInstance);
        while (end == LiveEnd::Rebuild) {
            Sleep(300);  // let the mode change settle
            // A display change can come in the middle of a shutdown (drivers unloading), so the
            // screen is covered again only if the gate would cover it now.
            if (!opt.windowed && !opt.now && !LogonScreenNow()) {
                ALOG(L"overlay: the displays changed, and this is no longer a screen to cover -- staying off");
                end = LiveEnd::Dismissed;
                break;
            }
            // The screen was down while it was laid out again. Somebody giving input meanwhile, or
            // just before, may be typing into the password box it uncovered: rather than cover them
            // again and take their next key as a wake, it is left to them.
            if (!opt.windowed && !opt.now && g_overlay.rebuildForDisplays && InputWithin(kStillThereMs)) {
                ALOG(L"overlay: the displays changed while somebody is at the PC -- not covering it again");
                end = LiveEnd::Dismissed;
                break;
            }
            end = GoLiveOnce(presenter, scenes, plugins, webs, opt, wc.hInstance);
        }

        if (opt.windowed || opt.now) break;  // development runs are one-shot
        if (end == LiveEnd::Dismissed) {
            if (presenter.DeviceLost()) {
                presenter.ReleaseDevice();
                if (!MakeDevice(presenter)) break;
                LoadStill(presenter);
            }
            dismissed = true;
            continue;
        }
        if (end == LiveEnd::NoDisplays) continue;  // parked, not dismissed: covered once a display is back
        if (end == LiveEnd::LogonGone) {
            if (presenter.DeviceLost()) {
                presenter.ReleaseDevice();
                if (!MakeDevice(presenter)) break;
                LoadStill(presenter);
            }
            dismissed = false;
            continue;
        }
        // Leaving: a screen somebody already waved away must stay away in the next process.
        dismissed = dismissed || g_overlay.woke;
        break;
    }

    if (notify) {
        WTSUnRegisterSessionNotification(notify);
        DestroyWindow(notify);
    }
    // A theme being made ready, or the sign-in background being baked, on a thread of its own: both use
    // Media Foundation, which goes with this one. Not waited for long: the process can end under them.
    const ULONGLONG until = GetTickCount64() + 2000;
    while ((g_comings.load() || RecordingTurn()) && GetTickCount64() < until) Sleep(10);
    const bool busy = g_comings.load() || RecordingTurn();
    if (!busy) MFShutdown();
    ALOG(L"overlay: gone");
    if (busy) TerminateProcess(GetCurrentProcess(), dismissed ? kExitDismissed : 0);
    return dismissed ? kExitDismissed : 0;
}
