// settings.ini: the machine-wide configuration. Written by the settings app (Users may rewrite
// the file but never create it), read by the overlay. One `key = value` per line; unknown keys
// are ignored. It holds only ids, enums and typed values, never a path or free text.
//
// The global keys say what the person wants whatever the theme: which theme, the multi-monitor
// mode, where components are drawn, how the clock reads, the audio. Everything the person changes
// about a theme is an override, `theme.<theme id>.<...>`: editing never needs the elevated helper,
// and putting a theme back as it came is removing its overrides.
#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "animelogon/clock.h"

namespace animelogon {

namespace alc {
enum class Paused;  // alc.h
}

enum class MonitorMode {
    Duplicate,  // the same theme on every display
    Span,       // one wallpaper across all displays
    PerMonitor, // each display shows its own theme
};

// How a wallpaper fills its display: a theme's fit.
enum class Scaling {
    Fill,     // cover the display, cropping the edges
    Fit,      // show the whole wallpaper, with bars
    Stretch,  // fill the display, ignoring the aspect ratio
};

// A point on a theme's wallpaper, as fractions of its width and height from its top-left corner:
// the focal point. Where fill crops the wallpaper to a display of another shape, the crop keeps
// this point in view, as near the middle of the display as the picture allows (placement.h). Fit
// and stretch crop nothing and ignore it. The default, the middle, crops evenly around the centre.
struct Focus {
    float x = 0.5f, y = 0.5f;
    bool operator==(const Focus &o) const { return x == o.x && y == o.y; }
    bool operator!=(const Focus &o) const { return !(*this == o); }
};

// How the logon screen gives way to Windows' sign-in screen when it is woken: a theme's wake
// transition, over its duration in seconds (kWakeSeconds, between kWakeSecondsMin and Max).
enum class WakeStyle {
    Fade,   // fades out
    Zoom,   // grows a little as it fades
    Slide,  // slides up off the display, as Windows' own lock screen does
    Cut,    // goes at once
};
constexpr float kWakeSeconds = 0.5f, kWakeSecondsMin = 0.1f, kWakeSecondsMax = 2.0f;

// How bright a theme's wallpaper is drawn on the logon screen, as a fraction of its own
// brightness: 1 as it is, down to kBrightnessMin. Darkening a light wallpaper keeps the
// components over it readable. Each colour channel is scaled by it.
constexpr float kBrightness = 1.0f, kBrightnessMin = 0.1f;

// How much a theme's wallpaper is blurred on the logon screen: a Gaussian whose standard deviation
// is this percentage of the display's height (blur.h), 0 for none. Windows blurs its own sign-in
// background by about 2.8.
constexpr float kBlurMax = 5.0f;

// How a looping video wallpaper, or a looping music file, goes back to its start: over this many
// seconds the end of one time round fades out while the start of the next fades in, the picture
// blended and the sound mixed at equal power; 0 cuts straight back, as a video that loops seamlessly
// wants. The overlap shortens each time round by as much. A loop never spends more than a third of
// itself crossfading, however long this is (overlay/src/looping.h).
constexpr float kCrossfadeMax = 5.0f;
// A theme that says nothing of it crossfades over this long, a video's loop and a music file's alike;
// one that loops seamlessly says 0.
constexpr float kCrossfadeDefault = 1.0f;

// Which displays components are drawn on. Auto is the display Windows puts its password box on.
enum class ComponentDisplays { Auto, Primary, All };

// What the displays other than the primary show from the wake until sign-in. Windows draws
// nothing there while it asks for the password, so without a picture of ours they are black.
enum class OtherDisplays {
    Blur,     // a blurred, slightly darkened still of the display's own wallpaper
    Picture,  // the same still, as it is
    Black,    // nothing: black, as Windows leaves them
};

// `keep_display_on`: whether the display is held on while the lock screen is shown. Otherwise a
// locked console goes dark on Windows' own timeout (about a minute; it is not the power plan's).
enum class KeepDisplayOn {
    Off,        // Windows' timeout decides, as without AnimeLogon
    Always,     // held on, on the battery too
    PluggedIn,  // held on only while the machine runs on mains power
};

// `password_return`: after a wake, the lock screen covers the password screen again once nobody
// has touched the keyboard, mouse, pen or screen for this many seconds. 0 leaves Windows' password
// screen up until the session is used, as before.
constexpr int kPasswordReturnMin = 5, kPasswordReturnMax = 3600;

// `password_return_key`: a key that covers Windows' password screen with the lock screen again at once.
// While that screen is up after a wake, Windows does not get the key.
enum class PasswordReturnKey {
    None,
    Esc,
};

// The icon in the notification area (animelogon.exe --tray) offers the themes most recently put on
// the logon screen: `tray_recent` of them, between kTrayRecentMin and Max. settings.ini remembers
// up to kRecentMax.
constexpr int kTrayRecent = 5, kTrayRecentMin = 1, kTrayRecentMax = 10;
constexpr size_t kRecentMax = kTrayRecentMax;

// The themes marked as favourites come first wherever themes are chosen from; settings.ini
// remembers up to kFavoritesMax of them.
constexpr size_t kFavoritesMax = 1024;
// The theme library lists the themes in the order the person arranged them in; settings.ini remembers
// the places of up to kThemeOrderMax of them.
constexpr size_t kThemeOrderMax = 1024;

// The plugins (plugin.h) whose program is not to be started; settings.ini remembers up to
// kDisabledPluginsMax of them.
constexpr size_t kDisabledPluginsMax = 256;
// The settings app remembers up to kStandaloneComponentsMax components installed on their own.
constexpr size_t kStandaloneComponentsMax = 4096;

// The logon screen can move through a list of themes (rotation.h). When it moves on:
enum class RotationTrigger {
    Interval,  // every `rotation_minutes`, counted while somebody is signed in
    Lock,      // after each logon screen: the next lock or boot shows the next theme
    Start,     // only as its time period begins: each time the period comes round, the next theme
};
// In which order it moves through them.
enum class RotationOrder {
    Sequential,  // as listed, starting again after the last
    Shuffle,     // every theme once in a random order, then a new order
};

// How scenes are drawn (and web wallpapers, once there are any): what the user trades between
// looks and cost. Every scene shares these.
enum class RenderQuality {
    Auto,     // adapts: lowers the frame rate, then the inner resolution, then stops on the still picture
    Highest,  // always full resolution with full-resolution effects; never lowered, frames are dropped instead
    High,     // full resolution, soft effects (blur, glow, rays) at half resolution
    Medium,   // three quarters of the resolution, soft effects at a quarter
    Low,      // half the resolution, soft effects at a quarter, half the particles
};
// A frame rate cap is kRenderFpsMin to kRenderFpsMax frames a second, or one of these. The wallpaper
// and the components each have their own caps, one for each power state.
//   The wallpaper's (`render_fps*`): video wallpapers, scenes and a plugin's engine. `still` pauses
//   the wallpaper: a video holds its frame, a scene and a plugin show their still picture, and the
//   background music pauses with it.
//   The components' (`render_component_fps*`): what components draw moving on their own (easing,
//   transitions, <animate>, animated images, scrolling words, spectra). Only energy saver's may be
//   `still`, pause animation, and what each component then does is its own (alc.h <meta paused>).
constexpr int kFpsDisplay = 0;  // `display`: the display's own refresh rate
constexpr int kFpsStill = -1;   // `still`: the wallpaper paused, or the components' animation
constexpr int kRenderFps = 60, kRenderFpsBattery = 30, kRenderFpsMin = 15, kRenderFpsMax = 240;
constexpr int kVideoMemoryMin = 128, kVideoMemoryMax = 16384;  // MB
constexpr int kParticlesMin = 10, kParticlesMax = 100;         // percent
struct RenderSettings {
    RenderQuality quality = RenderQuality::Auto;  // `render_quality`
    // Each power state has its own cap. Energy saver wins over the battery, which wins over mains.
    int fps = kRenderFps;                  // `render_fps`: the wallpaper on mains power
    int fpsOnBattery = kRenderFpsBattery;  // `render_fps_battery`: the wallpaper on the battery
    int fpsOnSaver = kFpsStill;            // `render_fps_saver`: the wallpaper while Windows saves energy, plugged in or not
    int videoMemory = 0;                   // `render_video_memory` in MB; 0 is `auto`
    int particles = kParticlesMax;         // `render_particles`: percent of each emitter's particles
    int componentFps = kRenderFps;                  // `render_component_fps`: never `still`
    int componentFpsOnBattery = kRenderFpsBattery;  // `render_component_fps_battery`: never `still`
    int componentFpsOnSaver = kFpsStill;            // `render_component_fps_saver`
    // `render_gpu`: the graphics card the lock screen, the start-up screen and the settings app's
    // previews draw on, by its ids (gpu.h); empty is `auto`, the card Windows' graphics settings give
    // AnimeLogon for the person at the console, else the one the main display is connected to. A card
    // the computer no longer has counts as `auto` until it is back.
    std::wstring gpu;
};
// The wallpaper's cap in the given power state.
int FrameRateNow(const RenderSettings &render, bool onBattery, bool energySaver);
// The cap a component keeps to in the given power state, by its <meta paused> (alc.h): kFpsStill
// when it holds still. While energy saver's cap is `still`, `none` keeps the cap of the power source
// (mains or battery), `pause` holds still, `use-battery-fps` keeps the battery's.
int ComponentFrameRateNow(const RenderSettings &render, bool onBattery, bool energySaver, alc::Paused paused);
// A frame rate cap as settings.ini writes it (a number, `display` or `still`), and back.
bool ParseRenderFps(std::wstring_view text, int *fps);
std::wstring RenderFpsText(int fps);
// A components' cap for mains power or the battery: as ParseRenderFps, but never `still`.
bool ParseComponentFps(std::wstring_view text, int *fps);
// `rotation_minutes`, between kRotationMinutesMin and Max. Every move to a theme not shown lately
// has Windows prepare its sign-in picture again, so the shortest interval is a few minutes.
constexpr int kRotationMinutes = 30, kRotationMinutesMin = 5, kRotationMinutesMax = 1440;
// The most themes `rotation_themes` may list.
constexpr size_t kRotationMax = 64;

// A time period of the rotation, `rotation_period.<n>.*` with n from 1: while it holds the local
// time, the logon screen moves through the period's own themes, in its own way, instead of
// `rotation_themes`. Where periods overlap, the one listed first holds. One that begins or ends while
// the lock screen is up takes over there (rotation.h TurnPeriod); nothing else moves until unlocked.
//   time    = HH:MM-HH:MM  local wall-clock time. An end before the start runs past midnight into
//                          the next day; an end equal to the start is a whole day.
//   days    = mon,tue,...  the days it begins on (a period running past midnight goes on into the
//                          next day whatever that day is)
//   themes  = <id>,<id>    one theme to show it all the time, more to move through
//   trigger = start | interval | lock     (start: the next theme each time the period begins)
//   minutes = 5..1440      for trigger = interval
//   order   = sequential | shuffle
constexpr uint8_t kEveryDay = 0x7F;  // `days`: bit 0 Monday to bit 6 Sunday
constexpr size_t kRotationPeriodMax = 24;
struct RotationPeriod {
    int start = 0, end = 0;  // minutes after midnight, 0 to 1439
    uint8_t days = kEveryDay;
    std::vector<std::wstring> themes;
    RotationTrigger trigger = RotationTrigger::Start;
    int minutes = kRotationMinutes;
    RotationOrder order = RotationOrder::Sequential;
    bool operator==(const RotationPeriod &o) const {
        return start == o.start && end == o.end && days == o.days && themes == o.themes && trigger == o.trigger &&
               minutes == o.minutes && order == o.order;
    }
    bool operator!=(const RotationPeriod &o) const { return !(*this == o); }
};
// A period's `time` (HH:MM-HH:MM) and `days`, as settings.ini writes them, and back. Times are
// 00:00 to 23:59 with two digits each; days are the three-letter English names, each once.
bool ParsePeriodTime(std::wstring_view text, int *start, int *end);
std::wstring PeriodTimeText(int start, int end);
bool ParsePeriodDays(std::wstring_view text, uint8_t *days);
std::wstring PeriodDaysText(uint8_t days);

struct AudioSource {
    bool enabled = true;
    int volume = 100;  // 0..100
};

// The audio system: one switch, one device and one volume for every sound AnimeLogon plays, and each
// source's own switch and volume under them. What reaches the speakers is volume x the source's
// volume x the theme's own volume for it, and then Windows' own volumes; Windows muting the device
// silences all of it.
struct AudioSettings {
    bool enabled = false;
    std::wstring device;  // empty: follow the signed-in user's default device
    int volume = 80;      // 0..100
    // `video_audio`, `video_audio_volume`: the background music the logon screen plays (music.h) --
    // the theme's own music, the user's in its place, or its wallpaper's sound track. The keys keep
    // the names they had when a video's sound track was the only music there was.
    AudioSource music;
    // `greeting_audio`, `greeting_audio_volume`: the themes' greetings, played once the person reaches
    // their desktop (greeting.h) by their own session's agent, not by the logon screen.
    AudioSource greeting;
    // `component_audio`, `component_audio_volume`: the sounds format 2 components play on the logon
    // screen (alc.h <sound>, a button's sound). Off until switched on.
    AudioSource components{false, 100};
    // `video_audio_yield`: the background music is silent while another program makes sound on the
    // same device, and comes back once it has been quiet for a while.
    bool musicYields = true;
};
// How loud a theme's background music plays before Windows' own volumes, 0..1: AnimeLogon's volume x
// the music's x the theme's own music volume (0..1). 0 when the audio system or the music is off.
float MusicGain(const AudioSettings &audio, double themeVolume);

// What a theme's background music is (theme.h <music>, settings.ini theme.<id>.music): its
// wallpaper's sound track, none at all, or 1 to kMusicTracksMax sound files of the library (64
// lowercase hex digits each, files.h), each once, comma-separated. With two or more, the logon screen
// plays them one after another, drawn at random (music.h).
constexpr const wchar_t *kMusicVideo = L"video";
constexpr const wchar_t *kMusicNone = L"none";
constexpr size_t kMusicTracksMax = 32;
bool IsMusicRef(std::wstring_view ref);
// The library files a music ref names, in its order: none for "video", "none" or a ref that is not one.
std::vector<std::wstring> MusicFiles(std::wstring_view ref);
// The music ref that names `files`, in their order: "none" when there are none.
std::wstring MusicRefOf(const std::vector<std::wstring> &files);
// How loud a theme's greeting plays before Windows' own volumes, 0..1: AnimeLogon's volume x the
// greetings' x the theme's own greeting volume (0..1). 0 when the audio system or greetings are off.
float GreetingGain(const AudioSettings &audio, double themeVolume);

// The most sounds one theme's greeting holds.
constexpr size_t kGreetingSoundsMax = 16;
// A sound a greeting may name: a <sound> asset id of the theme's scene, or a sound file of the
// library (64 lowercase hex digits, files.h).
bool IsGreetingSoundRef(std::wstring_view ref);

// What settings.ini changes about one component instance of a theme:
// theme.<theme id>.<instance>.ref / .visible / .<setting id> / .<element>.<attribute>.
struct InstanceOverrides {
    std::optional<std::wstring> ref;  // a component id: adds the instance, or swaps its component
    std::optional<bool> visible;      // false hides the instance
    skin::Values values;              // by setting id or adjustment key, e.g. p1.l1.t1.weight
};

// What settings.ini changes about one theme: theme.<theme id>.wallpaper / .fit / .focus / .wake /
// .wake-duration / .brightness / .blur / .crossfade / .material / .greeting / .greeting-volume / .greeting-sounds /
// .music / .music-volume / .music-crossfade / .order / .<instance>.*.
struct ThemeOverrides {
    std::optional<std::wstring> wallpaper;  // a wallpaper id, "default" or "none"
    std::optional<Scaling> fit;
    std::optional<Focus> focus;  // theme.<theme id>.focus = x,y (ParseFocus)
    std::optional<WakeStyle> wake;     // theme.<theme id>.wake
    std::optional<float> wakeSeconds;  // theme.<theme id>.wake-duration
    std::optional<float> brightness;   // theme.<theme id>.brightness
    std::optional<float> blur;         // theme.<theme id>.blur
    std::optional<float> crossfade;    // theme.<theme id>.crossfade: the video wallpaper's loop, seconds
    // theme.<theme id>.material: what the plates of its components are made of, where a component's own is not
    // set: a material's name (theme.h <material>), or "none", empty here, for each component's own.
    std::optional<std::wstring> material;
    // The theme's greeting (greeting.h), each in place of what its scene suggests:
    std::optional<bool> greeting;                       // theme.<theme id>.greeting: on or off
    std::optional<float> greetingVolume;                // theme.<theme id>.greeting-volume, 0..1
    std::optional<std::vector<std::wstring>> greetingSounds;  // theme.<theme id>.greeting-sounds, comma-separated
    // The theme's background music (music.h), in place of the theme's own:
    std::optional<std::wstring> music;  // theme.<theme id>.music: "video", "none" or library file ids (IsMusicRef)
    std::optional<float> musicVolume;   // theme.<theme id>.music-volume, 0..1
    std::optional<float> musicCrossfade;  // theme.<theme id>.music-crossfade: a music file's loop, seconds
    // theme.<theme id>.order: the order the theme's component instances and its layers (theme.h <layer>)
    // are drawn in, the one at the bottom first, comma-separated ids, each once, at most 128
    // (theme::kMaxInstances and kMaxSceneLayers). An instance it leaves out is drawn over those it names, in
    // the theme's own order; a layer it leaves out, directly over the topmost instance it names that the
    // theme has under that layer, or at the bottom when it names none of them. The layers keep their own
    // order among themselves: where this has them otherwise, they take the places it gives layers in
    // their own order. An id that names neither is passed over (theme::Edited).
    std::optional<std::vector<std::wstring>> order;
    // theme.<theme id>.wallpaper_interactive: whether a web wallpaper takes clicks on the logon screen
    // -- in the regions it declares, or anywhere on it when it declares none -- instead of being woken
    // by them. Off unless set; `component_input` off turns it off for every theme.
    std::optional<bool> wallpaperInteractive;
    // theme.<theme id>.still: a library file id (files.h), the still the person chose for the theme's
    // web wallpaper from its preview, a canonical bitmap (bitmap.h), in place of the page's first frame.
    std::optional<std::wstring> still;
    skin::Values wallpaperValues;  // scene settings and pN layer adjustments
    std::map<std::wstring, InstanceOverrides> instances;  // by instance id
};

// Every global key has a value; a key that is missing or malformed in the file keeps the
// default given here.
struct Settings {
    // --- Global --------------------------------------------------------------------------
    std::wstring theme = L"default";  // `theme`: a theme id, or the built-in "default"
    uint64_t themeChosen = 0;         // `theme_chosen`: how many times a theme has been chosen by hand
    MonitorMode monitorMode = MonitorMode::Duplicate;
    // `screen.<monitor>`: monitor key -> the theme that display shows in PerMonitor mode. A
    // display without one shows `theme`.
    std::map<std::wstring, std::wstring> screens;
    bool components = true;  // `components`: false hides every component of every theme
    ComponentDisplays componentDisplays = ComponentDisplays::Auto;  // `component_displays`
    OtherDisplays otherDisplays = OtherDisplays::Blur;              // `other_displays`
    // `media`: whether components may show what is playing (titles and artists, from the
    // signed-in person's own session, on their own lock screen only).
    bool media = true;
    // `component_input`: whether components take presses on the logon screen -- a press on one of
    // their buttons does what the button says rather than waking the screen. False: every press
    // wakes it.
    bool componentInput = true;
    // `component_network`: whether components' backends may connect to the addresses their network
    // lists name, while a signed-in person's computer is locked. False: fetch and ws.connect give
    // nil, "offline" and the network process is not started.
    bool componentNetwork = true;
    // `restart_sign_in`: after a restart -- a Windows update's, say -- the sign-in screen comes up
    // rather than Windows signing the last person in and locking by itself, so that the first screen
    // after a restart is a sign-in, as after any start. It is the policy DisableAutomaticRestartSignOn,
    // which only SYSTEM or an administrator may write: turning AnimeLogon on applies it, the logon
    // screen follows a change to it, and turning AnimeLogon off or uninstalling it puts back what was
    // there (machine.h ApplyRestartSignIn).
    bool restartSignIn = true;
    // `sign_in_background_for_all`: the sign-in background is also named for the whole computer, through
    // PersonalizationCSP, which Windows shows before any account's own lock screen picture. For a computer
    // whose first sign-in screen after a start shows Windows' default picture although the account's own is
    // set. The overlay follows it while somebody is at the desktop; turning AnimeLogon off or uninstalling
    // it puts back what was there (machine.h ApplyMachinePicture).
    bool signInBackgroundForAll = false;
    KeepDisplayOn keepDisplayOn = KeepDisplayOn::Off;  // `keep_display_on`
    int passwordReturn = 0;                            // `password_return`: seconds, 0 for never
    PasswordReturnKey passwordReturnKey = PasswordReturnKey::None;  // `password_return_key`
    // `clock_hours`, `clock_ampm`, `clock_date`, `clock_language`: what the clock says,
    // whichever theme and component show it.
    ClockStyle clock;
    AudioSettings audio;
    // `tray`: whether AnimeLogon shows its icon in the notification area while someone is signed in.
    bool tray = true;
    int trayRecent = kTrayRecent;  // `tray_recent`: how many recent themes the icon's menu offers
    // `recent`: the themes most recently put on the logon screen, newest first and comma-separated,
    // at most kRecentMax. Nothing on the logon screen reads it.
    std::vector<std::wstring> recent;
    // `favorites`: the themes marked as favourites, comma-separated, in the order they were marked,
    // at most kFavoritesMax. Only the settings app reads it.
    std::vector<std::wstring> favorites;
    // `theme_order`: the installed themes as the person arranged them in the theme library,
    // comma-separated, at most kThemeOrderMax. A theme it does not name comes after those it does; empty,
    // the themes are in the order they are found in. Only the settings app reads it.
    std::vector<std::wstring> themeOrder;
    // `disabled_plugins`: the installed plugins whose program is not started, by their ids,
    // comma-separated, at most kDisabledPluginsMax. A theme of one shows the plugin's still picture,
    // with its components, and gives way when woken as any theme does; nothing of the plugin's runs,
    // on the logon screen, before it or in the settings app's preview.
    std::vector<std::wstring> disabledPlugins;
    // `standalone_components`: the imported components the person installed on their own, from a
    // component file rather than with a theme, by their ids, comma-separated, at most
    // kStandaloneComponentsMax. Deleting a theme never takes these with it; a component that came
    // with a theme goes with the last theme that names it. Only the settings app reads it.
    std::vector<std::wstring> standaloneComponents;
    // `rotation`: whether the logon screen moves through `rotation_themes` (comma-separated theme
    // ids, at most kRotationMax) instead of always showing `theme`; `rotation_trigger` (interval or
    // lock), `rotation_minutes` and `rotation_order` (sequential or shuffle) say how. `theme` is then
    // the theme last chosen by hand: choosing one that is in the list moves the rotation to it.
    // `theme_chosen` counts those choices, so that choosing again the theme the rotation has since
    // moved on from is a choice too, though `theme` stays the same.
    // `rotation_period.<n>.*`: time periods with lists of their own (RotationPeriod), in order; the
    // list above holds the rest of the time. `rotation_periods`: whether the periods are in force;
    // false keeps them as they are and lets the list above hold all day.
    bool rotation = false;
    std::vector<std::wstring> rotationThemes;
    RotationTrigger rotationTrigger = RotationTrigger::Interval;
    int rotationMinutes = kRotationMinutes;
    RotationOrder rotationOrder = RotationOrder::Sequential;
    std::vector<RotationPeriod> rotationPeriods;
    bool rotationPeriodsOn = true;
    // `render_quality`, `render_fps`, `render_fps_battery`, `render_fps_saver`, `render_component_fps`,
    // `render_component_fps_battery`, `render_component_fps_saver`, `render_video_memory`,
    // `render_particles`, `render_gpu`: how every scene is drawn, the frame rate caps of the wallpaper
    // and the components, and the graphics card that draws them.
    RenderSettings render;

    // --- Themes --------------------------------------------------------------------------
    std::map<std::wstring, ThemeOverrides> themeOverrides;  // by theme id

    // Empty when the theme has none.
    const ThemeOverrides &OverridesFor(const std::wstring &themeId) const;
};

// Parses the file's text. Malformed lines are reported in `problems` and ignored, and so is a
// file with no well-formed `theme` line: it shows the built-in theme.
Settings ParseSettings(const std::wstring &text, std::vector<std::wstring> *problems = nullptr);
// Every global key, then the overrides.
std::wstring SerializeSettings(const Settings &settings);
// Whether the text has a well-formed `theme` line. A settings.ini from before themes has none;
// the installer replaces such a file with the defaults.
bool NamesATheme(const std::wstring &text);

// The most settings.ini may hold, in bytes as written (UTF-8). A larger file is not read at all,
// so the logon screen would show the built-in theme: whoever writes it keeps within this.
constexpr size_t kMaxSettingsBytes = 256 * 1024;

// Reads settings.ini. Returns defaults if it is missing, and refuses a file that is not
// administrators-only when `requireTrusted` is set.
Settings LoadSettings(bool requireTrusted, std::wstring *why = nullptr);

// How TryLoadSettings found settings.ini.
enum class SettingsFile {
    Read,        // read, and parsed into the settings
    Missing,     // not there: the defaults stand for it
    Unreadable,  // there, but not read -- larger than kMaxSettingsBytes, held by another program past the
                 // retries, refused as untrusted, or not readable at all -- and the defaults given instead
                 // of what it holds, which whoever writes the file must then not write over
};
// LoadSettings, saying which of these it was.
SettingsFile TryLoadSettings(bool requireTrusted, Settings *out, std::wstring *why = nullptr);

// A typed value as settings.ini and theme.xml carry it: at most 128 characters, none of them
// control characters. Whether it suits what it is for is checked where it is used.
bool IsTypedValueText(std::wstring_view value);

const wchar_t *ToString(MonitorMode mode);
const wchar_t *ToString(Scaling scaling);
bool Parse(std::wstring_view text, Scaling *out);  // fill, fit or stretch
// A focal point as theme.xml and settings.ini write it: "x,y", each from 0 to 1, at most eight
// characters, no spaces; and back, in thousandths.
bool ParseFocus(std::wstring_view text, Focus *out);
std::wstring FocusText(Focus focus);
const wchar_t *ToString(WakeStyle style);
bool Parse(std::wstring_view text, WakeStyle *out);  // fade, zoom, slide or cut
// A wake transition's duration in seconds, within its range.
bool ParseWakeSeconds(std::wstring_view text, float *out);
// A wallpaper's brightness, from kBrightnessMin to 1.
bool ParseBrightness(std::wstring_view text, float *out);
// A wallpaper's blur, from 0 to kBlurMax.
bool ParseBlur(std::wstring_view text, float *out);
// A loop's crossfade in seconds, from 0 to kCrossfadeMax.
bool ParseCrossfade(std::wstring_view text, float *out);
// A volume a theme gives its music or greeting, 0 to 1.
bool ParseThemeVolume(std::wstring_view text, float *out);
// Scales the colour of `count` pixels `stride` bytes apart (3 for B G R, 4 for B G R A, whose
// fourth byte is left alone) by `brightness`, rounding to nearest: as the logon screen's shader
// draws a wallpaper of that brightness. Nothing happens at 1.
void ApplyBrightness(uint8_t *pixels, size_t count, int stride, float brightness);
const wchar_t *ToString(ComponentDisplays displays);
bool Parse(std::wstring_view text, ComponentDisplays *out);  // auto, primary or all
const wchar_t *ToString(OtherDisplays displays);
bool Parse(std::wstring_view text, OtherDisplays *out);  // blur, picture or black
const wchar_t *ToString(KeepDisplayOn keep);
bool Parse(std::wstring_view text, KeepDisplayOn *out);  // off, always or plugged_in
const wchar_t *ToString(PasswordReturnKey key);
bool Parse(std::wstring_view text, PasswordReturnKey *out);  // none or esc
const wchar_t *ToString(RotationTrigger trigger);
bool Parse(std::wstring_view text, RotationTrigger *out);  // interval, lock or start
const wchar_t *ToString(RotationOrder order);
bool Parse(std::wstring_view text, RotationOrder *out);  // sequential or shuffle
const wchar_t *ToString(RenderQuality quality);
bool Parse(std::wstring_view text, RenderQuality *out);  // auto, highest, high, medium or low

}  // namespace animelogon
