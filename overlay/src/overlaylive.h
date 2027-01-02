// One appearance of the lock screen (GoLiveOnce): resolving each display's theme, covering the screen,
// and showing the wallpapers and their components until somebody arrives or the screen is handed back.
// Private to overlay.exe.
//
// Its parts are in five files: overlaylive.cpp runs it from start to end and lays it out again when the
// displays change under it, overlaylivewallpapers.cpp shows the wallpapers and plays the music,
// overlaylivecomponents.cpp sets up the components, overlayliveturn.cpp brings in another time period's
// theme, and overlayliveframe.cpp is one turn of the frame loop.
#pragma once

#include <windows.h>

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "animelogon/audiocapture.h"
#include "animelogon/fronthost.h"
#include "animelogon/scenehost.h"
#include "animelogon/spectrum.h"
#include "animelogon/webhost.h"

#include "componentlayer.h"
#include "datafeed.h"
#include "displayhold.h"
#include "keyhook.h"
#include "machinefeed.h"
#include "mediacontrol.h"
#include "overlay.h"
#include "servicecalls.h"
#include "staticcover.h"
#include "stillfade.h"
#include "storefeed.h"
#include "systemcontrol.h"
#include "trackfollow.h"
#include "videocap.h"
#include "wayout.h"

namespace overlay {

constexpr float kFadeSeconds = 0.5f;
// How long after the compositor's frame the next picture is drawn: right after one frame
// leaves nearly a whole frame of slack for the next, which a late wake-up would not.
constexpr double kAfterComposeSeconds = 0.001;
// How long after it was last drawn the screen counts as standing still.
constexpr double kQuietSeconds = 0.15;
// How often the frame loop turns while the display is off.
constexpr double kRestingSeconds = 0.25;
// How often the frame loop reads whether the machine runs on its battery, for `keep_display_on`.
constexpr ULONGLONG kPowerReadMs = 500;
// How often the frame loop looks at which desktop is in front, while a plugin's engine runs.
constexpr ULONGLONG kGlassCheckMs = 100;
// How long what was beneath a screen that came back stays after it is whole: until that frame is on the glass.
constexpr ULONGLONG kBeneathMs = 60;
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

// One appearance, from preparing it to taking it down. Its members are what the appearance keeps for as
// long as it lasts, declared in the order it comes to them: as it ends they are let go of in the reverse,
// what the components use before the videos and the windows, and the web wallpapers' pages and a
// plugin's engine (EndWebs, EndPlugins) after all of that. The data feed, the link to the backends and
// the frontend scripts are made where the appearance comes to them (std::optional).
class Appearance {
public:
    Appearance(Presenter &presenter, Scenes &scenes, Plugins &plugins, WebWalls &webs, const Options &opt,
               HINSTANCE instance);
    Appearance(const Appearance &) = delete;
    Appearance &operator=(const Appearance &) = delete;

    // Runs the appearance from start to end, once, and returns why it ended.
    LiveEnd Run();

private:
    using Kind = Presenter::Picture::Kind;
    // How laying the screen out again for the displays went (relayOut).
    enum class Relaid { Done, NoDisplays, Fallback, DeviceLost };
    // What the frame loop does after a part of a turn: the rest of the turn, the next turn, or no more.
    enum class Flow { Go, Next, Stop };

    // --- overlaylive.cpp: the appearance from start to end ---------------------------------------
    // Fresh state, the settings, and each display's theme; an ending if the device was lost.
    std::optional<LiveEnd> Prepare();
    // Covers the screen, takes the input, and starts the scenes, web wallpapers and a plugin's engine.
    std::optional<LiveEnd> Cover();
    // The components, what they read, their frontend scripts and their backends.
    void StartComponents();
    // The display's power notifications, the videos, the background music, the output listened to.
    void StartPlaying();
    // Keeps the still up until every display has its wallpaper, then shows the screen.
    void FirstFrame();
    // The frame loop, until the appearance ends.
    void FrameLoop();
    // How often the screen and its wake were drawn, for the log.
    void Report();
    // Takes the screen down; returns why the appearance ended.
    LiveEnd TearDown();
    void bindInput(HWND window);
    static bool anyScene(const plan::Plan &p);
    Relaid relayOut(double t);

    // --- overlaylivewallpapers.cpp: the wallpapers and the music ---------------------------------
    static Presenter::Target targetOf(const plan::Display &d);
    void targetPlan();
    void fallBack(std::wstring id, const std::wstring &reason);
    double startOf(const std::wstring &id);
    bool wantsPlayer(const plan::Wallpaper &w);
    void openPlayers();
    void tendArriving(double t);
    void fadeStills(double shownAt);
    void replaceUnplayable();
    std::set<std::wstring> requestImagesOf(const std::vector<Presenter::Target> &of);
    void requestImages();
    std::vector<Presenter::Picture> compose(double t, bool *ready, bool *changed, bool *firstFresh, bool hold = false,
                                            bool *moved = nullptr);
    void rendered(const std::vector<Presenter::Picture> &pictures);
    int engineRate();
    void giveMedia();
    void lookAtWallpapers();
    animelogon::scene::Inputs sceneInputsAt(double t);
    void startMusic(double position);
    bool hasMusic();
    bool replaceFailed();
    bool staticAfterReset();

    // --- overlaylivecomponents.cpp: the components -----------------------------------------------
    void takeKeys();
    void retireComponents(const std::set<std::wstring> &keys);
    void setUpComponents();
    void componentsStart();
    void placeComponents();

    // --- overlayliveturn.cpp: another time period's theme ----------------------------------------
    bool periodDue(animelogon::rotation::State *then);
    bool mayTurn(const std::set<std::wstring> &themes);
    void letComingGo(const wchar_t *why);
    bool imagesSettled();
    static bool sameMusic(const plan::Music &a, const plan::Wallpaper &wa, const plan::Music &b, const plan::Wallpaper &wb);
    void turnTo(double t, bool lit);
    void tendTurn(ULONGLONG now, double t);

    // --- overlayliveframe.cpp: one turn of the frame loop ----------------------------------------
    Flow Turn();
    void WaitForTurn();
    void HoldDisplay(ULONGLONG now);
    void TendComponents();
    void Listen(ULONGLONG now, bool draw);
    void HandOver();
    float GoneNow(double shownAt);
    void Returned();
    void BeginPlugin(bool replaces);
    Flow Draw(double shownAt, double t, bool lit, bool componentsChanged, bool draw, bool wallpaperHeld, int fpsCap,
              float opacity);
    Flow WatchLogon(ULONGLONG now);
    Flow TendLayout(ULONGLONG now, double t);

    // What the appearance was given (GoLiveOnce).
    Presenter &presenter;
    Scenes &scenes;
    Plugins &plugins;
    WebWalls &webs;
    const Options &opt;
    HINSTANCE instance;

    // However the appearance ends, the main thread is untimed once all of it is let go of (Prepare).
    struct Unwatch {
        ~Unwatch() { g_watched.store(false); }
    } unwatch;
    animelogon::Settings settings;
    // The rotation's lists and periods as the file has them (Prepare).
    animelogon::Settings listed;
    parkedplan::Stamp listedFor;
    plan::Plan plan;
    // The displays the windows are made for, to notice a change that posts no WM_DISPLAYCHANGE.
    std::vector<RECT> madeFor;
    // However the appearance ends, no page runs on, once the web wallpapers are prepared (armed).
    struct EndWebs {
        WebWalls &webs;
        bool armed = false;
        ~EndWebs() {
            if (armed) webs.End();
        }
    } endWebs{webs};
    // However the appearance ends, an engine that did not take the screen over does not stay, once the
    // plugins are prepared (armed).
    struct EndPlugins {
        Plugins &plugins;
        bool armed = false;
        ~EndPlugins() {
            if (armed) plugins.End();
        }
    } endPlugins{plugins};

    // One window per display. `shown[i]` is what targets[i] came from.
    std::vector<Presenter::Target> targets;
    std::vector<const plan::Display *> shown;
    StaticCover staticCover;
    bool emergency = false;  // the graphics device was reset: the static cover is up (staticAfterReset)

    // Videos by wallpaper id, each opened once however many displays show it.
    std::map<std::wstring, std::shared_ptr<VideoPlayer>> players;
    std::set<std::wstring> unplayable;
    // HDR videos video.exe is still opening, by wallpaper id: not waited for, so that the screen is up and
    // answers meanwhile. Each becomes one of `players` when it is open, or gives way to this machine's SDR copy
    // of it or to its still (tendArriving). `stoodFor`: those whose still is read and shown in their place,
    // from when video.exe is started until the video itself is drawn without it. `soundWaits`: the
    // sound track is such a video's, and begins with its picture.
    std::map<std::wstring, std::shared_ptr<VideoPlayer>> arriving;
    std::set<std::wstring> stoodFor;
    bool soundWaits = false;
    // A video that comes in where a display has shown its still does not cut in: the still stays over the
    // video's first frames and fades out (stillfade.h), so the highlights a display in HDR gives the video
    // come up rather than jump. By wallpaper id, from the video's first frame (compose) until the still has
    // faded out (fadeStills); `stillsSeenAt` is the moment the picture being drawn is first seen.
    std::map<std::wstring, stillfade::Fade> stillFades;
    double stillsSeenAt = -1.0;
    // Where on the videos' clock one starts that came while the screen was up; the others start at 0.
    std::map<std::wstring, double> playsFrom;

    // The screen is covered with the baked still; it is covered first, before the videos are opened.
    bool withStill = false;
    bool coverFirst = false;
    // The screen comes back over the password screen, as its wake transition played backwards (wayout.h): from
    // the first frame on, which is its wallpaper's, until it is whole. `gone` is how far off it still is.
    // Meanwhile what was on the displays stays beneath: a plugin's engine that has the password screen
    // (`pluginWaits`), and the other displays' stills. Woken before it is whole, it leaves from where it is
    // and they stay (`turnedBack`).
    bool returning = false, pluginWaits = false, turnedBack = false;
    double returnStart = 0.0;
    ULONGLONG returnedAt = 0;  // it is whole since then, and what was beneath is still to go
    float gone = 0.0f;
    // How the way back went, for the log: the frames drawn and the longest wait for one.
    int returnFrames = 0;
    double returnDrawnAt = 0.0, returnGap = 0.0;
    // What each window shows now: its wallpaper when that is ready, else the still if the
    // screen was covered with it, else black. `ready` turns false while a video has no frame yet
    // or an image is still being read; `changed` turns true when any window's picture is new.
    std::vector<VideoPlayer::Frame> held;
    std::vector<Kind> drawn;

    // The components are drawn into the wallpaper's own frames, so they fade out with it. They
    // are set up after the cover and fade in once the wallpaper is up, so the cover never waits
    // for them. Instances drawn alike on several displays share one view, with a cache per window.
    ComponentLayer layer;
    // Started once a component reads or sets the volume or brightness; it outlives the feed.
    std::unique_ptr<SystemControl> system;
    // Started once a component reads how busy the machine is or its network; it outlives the feed.
    std::unique_ptr<MachineFeed> machine;
    MediaControl mediaControl;
    std::optional<DataFeed> feed;  // made once the screen is covered
    // What plays, for a web wallpaper's media listeners, and when it was last given; whether it is given.
    animelogon::web::Playing playing;
    ULONGLONG playingAt = 0;
    bool mediaGiven = false;
    // The components' own data, read as they come up and again as the service changes it.
    StoreFeed stores;
    // The components' backends, run by the service while the screen is up; made once it is covered.
    std::optional<ServiceCalls> calls;
    animelogon::RegionalFormat format;
    // The components' frontend scripts (fronthost.h); made once the screen is covered.
    std::optional<animelogon::front::Screen> fronts;
    animelogon::data::Snapshot snapshot;
    bool withComponents = false;
    // Every instance set up so far, by key; kept when the displays change, so an instance on the
    // new layout that was on the old is the same view, already laid out and in.
    static constexpr size_t kNone = (size_t)-1;
    std::map<std::wstring, size_t> byKey;
    int layerReady = 0;  // 1 the layer is up, -1 it could not be, 0 not tried
    // The instances drawn on some display now, whose <sound>s are heard.
    std::vector<size_t> drawnInstances;
    // The components' buttons, never past this appearance, which the layer outlives (armed once they
    // are set up).
    struct PressScope {
        bool armed = false;
        ~PressScope() {
            if (!armed) return;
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
    // setting; never past this appearance (armed once that is given).
    struct WebInput {
        bool armed = false;
        ~WebInput() {
            if (!armed) return;
            g_webs = nullptr;
            g_webPointer = 0;
            g_webThemes.clear();
        }
    } webInput;
    // A scene that follows the battery reads it without any components too.
    bool scenesFollow = false;
    // By default the components go where Windows puts its password box, which LogonUI may not
    // have drawn yet; it is looked for again until found (placeComponents).
    bool componentsPlaced = false;
    // The display's power notifications, at the primary window (bindInput moves them).
    HPOWERNOTIFY power = nullptr;
    // Raw input could not be moved to new windows (bindInput).
    bool inputLost = false;
    bool done = false;
    LiveEnd end = LiveEnd::Leave;
    // The background music (overlay.h g_music), and the wallpaper whose sound track plays as it, if any.
    AudioSystem &audio = g_music;
    std::wstring &track = g_musicTrack;  // the wallpaper whose sound track plays as the music, if any
    bool musicOn = false;  // music still playing from before, which goes on as it is
    bool wokeAway = false;  // ended because a wake took the screen away
    // `keep_display_on` (displayhold.h): held on the frame loop's ticks, let go at the wake and,
    // whatever ends the appearance, when this goes out of scope.
    displayhold::Request displayHold;
    bool onBattery = false;
    ULONGLONG powerReadAt = 0;
    // A scene, a component's spectrum or a web wallpaper's page follows the sound (StartPlaying).
    bool scenesListen = false;
    bool listening = false;
    animelogon::AudioCapture capture;
    animelogon::spectrum::Analyzer analyzer;
    animelogon::spectrum::Frame heard;
    animelogon::spectrum::Sound sceneSound;
    std::vector<float> samples, ownSound, ownLeft, ownRight;
    std::vector<float> heardLeft, heardRight;  // what a web wallpaper's page hears, the channels apart
    bool readingTrack = false;  // the spectrum has read the wallpaper's own sound: said once in the log
    // The output device chosen in the settings while it is there, else the signed-in person's.
    std::function<std::wstring()> listenTo;
    double refresh = 0.0;  // the display's refresh period, in seconds

    // The frame loop's (FrameLoop, Turn).
    HANDLE timer = nullptr;
    ULONGLONG start = 0;
    double entranceStart = 0.0;  // what the components' entrances count from
    // A plugin's components come in with the picture its engine draws, its first frame, not with the
    // still before it; within Plugins::kEntranceWaitMs whatever the engine does (plugins.h).
    bool entranceHeld = false;
    bool componentsFading = false;
    videocap::VideoPace videoPace;   // when a video moves on to a newer frame, under the wallpaper's cap
    videocap::Gate componentGate;    // when components moving on their own are drawn, under theirs
    int capNow = animelogon::kFpsDisplay;  // the wallpaper's cap the last tick kept to, for the log
    // The video's clock stands still while the panel is dark or the machine sleeps.
    double clockStart = 0.0;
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
    std::vector<RECT> layoutSeen;
    // No display was attached at the last look: the screen is still laid out for those before.
    bool displaysGone = false;

    // --- another time period's theme, while the screen is up ---------------------------------
    // A period of the rotation begins or ends (rotation::TurnPeriod): its theme takes the place of the one
    // before on this very screen, once that is in nobody's way (lockedturn.h). It is made ready first, off
    // this thread, and then comes in from one frame to the next, under the picture there was, which fades
    // out. The windows, the keyboard hook and raw input stay as they are throughout, and so does every
    // display whose theme does not change: its wallpaper, its components and what their scripts hold.
    bool turns = false;  // a development run writes only in a sandbox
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
};

}  // namespace overlay
