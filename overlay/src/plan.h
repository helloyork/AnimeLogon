// What each display shows, from the settings and the attached displays: the theme
// ResolveTheme gives the display, turned into a wallpaper to draw and the components to draw
// over it.
//
// The three monitor modes:
// - Duplicate: each display shows the theme it resolves to (the same one, as only per-monitor
//   mode gives a display a theme of its own).
// - Span: the primary display's wallpaper is fitted to the bounds of all the displays; the
//   components are still placed on each display by itself.
// - Per-monitor: each display shows the theme `screen.<monitor>` names, or `theme`.
//
// Every display is covered: a theme that cannot be shown gives way to the built-in one.
#pragma once

#include <windows.h>

#include <memory>
#include <set>
#include <string>
#include <vector>

#include "animelogon/alcrender.h"
#include "animelogon/blur.h"
#include "animelogon/monitors.h"
#include "animelogon/resolve.h"
#include "animelogon/scenestage.h"
#include "animelogon/settings.h"
#include "animelogon/skin.h"

namespace plan {

// What fills a display.
enum class Source {
    None,      // nothing: the display is black
    Video,     // video.mp4, decoded as it plays; or an HDR video's hdr.mp4, decoded by video.exe (Wallpaper::hdr)
    Image,     // image.bmp, read once
    Scene,     // its still (still.bmp, or the theme's own), then isolated scene frames
    Gradient,  // the built-in wallpaper, drawn by AnimeLogon itself
    // A plugin (animelogon/plugin.h): its still (still.bmp, or the one its engine drew for the
    // room it queued), then its engine's frames (plugins.h). Woken, the engine takes the primary
    // display over itself.
    Plugin,
    // A web wallpaper: its still (still.bmp, or the one drawn with the theme's values), then the
    // page's frames from web.exe in the sandbox (webwalls.h) once it shows something.
    Web,
};

// A piece of the wallpaper that covers the components under it (animelogon/layers.h). Of a scene's own layers
// these are the ones it is divided at: each stands for what is drawn from it up to the next. A plugin's are the
// layers of its engine's picture (plugin.h <layers>), likewise.
struct Layer {
    // Its shape's file, empty for a scene's own layer. Of layers by themselves, what names them together.
    std::wstring shape;
    size_t over = 0;     // how many of Display::components lie under it, from the first
    std::wstring node;   // a scene's own layer: its id there; a plugin's: its id in plugin.xml
    int channel = -1;    // a plugin's: the channel of its picture's cover that is its own (pluginipc.h Command::layerCount)
    std::vector<std::wstring> own;  // layers by themselves: their files, from the bottom, laid over as one
};

struct Wallpaper {
    Source source = Source::None;
    std::wstring id;         // the wallpaper's id; "default" for the gradient
    // video.mp4 or image.bmp, found administrators-only by LoadWallpaper; a scene's still: still.bmp,
    // or `ownStill` once the overlay has drawn it. Images are held on the device by it.
    std::wstring path;
    // An HDR still's image.dds (hdrstill.h), which a display in HDR draws in the place of `path`, its SDR picture;
    // and the brightest it holds, nits. Empty and 0 for any other wallpaper.
    std::wstring hdrPath;
    int hdrPeak = 0;
    int width = 0, height = 0;  // the picture's own size, as wallpaper.ini has it
    std::wstring audioPath;  // a video's audio.wav, when it has sound
    std::wstring sceneDir, videoPath;
    animelogon::skin::Values values;
    int sceneTrialWidth = 0, sceneTrialHeight = 0, sceneFps = 60, sceneScale = 100;
    int sceneWidth = 0, sceneHeight = 0;  // the scene's own size, still.bmp's; a plugin's, as plugin.xml says
    // The size a scene's own still and its still in parts are drawn at: the scene's own, or for a scene that places
    // something by the display (scenegraph::PlacesByScreen) or follows the moment (`momentStill`) the display's shape
    // with as many pixels, drawn fitted as the theme says (`stillFramed`), as the scene itself is on the display.
    int stillWidth = 0, stillHeight = 0;
    bool stillFramed = false;
    std::wstring pluginDir, pluginVersion;  // a plugin's installed directory, and its version
    // A web wallpaper's web.pak, the page in it, and its settings.xml; whether the theme lets it take
    // clicks (resolve.h ResolvedTheme::wallpaperInteractive).
    std::wstring webPak, webEntry, webSettings;
    bool interactive = false;
    // A plugin's still in the light its engine's first frame starts at (plugin.h <scene cover>): the
    // light the screen is covered with it in, here and on the other displays, as its engine draws it.
    float coverGain = 1.0f, coverOffset = 0.0f;
    // A plugin's picture has layers: how many plugin.xml lists, how far they cover the still that shows
    // (wallpaper.h PluginStillCovers), and whether that is there.
    int pluginLayers = 0;
    std::vector<std::wstring> stillCovers;
    bool hasStillCover = false;
    // A scene whose theme gives its settings values: its still drawn with them (wallpaper.h
    // SceneStillPath), which scenestills.h draws. Empty while the scene is shown as it comes. A web
    // wallpaper's: its page drawn with them (WebStillPath), which webstills.h draws. A
    // plugin's: the still its engine draws for the room it has queued for the theme's next screen
    // (PluginStillPath), which pluginstills.h has drawn.
    std::wstring ownStill;
    bool hasOwnStill = false;  // a scene's: it is there
    // A scene that follows the time of day, the date or the battery (scenegraph::FollowsMoment): its still as the scene
    // looks now, with the theme's values, at the display's shape (`stillFramed`), kept so by momentstills.h. It is what
    // `path` and `stillParts` name once it is there; `ownStill` is then only for the library, which shows the scene at the
    // moment its author chose, and stands in until it is. Empty for any other scene.
    std::wstring momentStill;
    animelogon::scenegraph::Moment follows;
    animelogon::Scaling fit = animelogon::Scaling::Fill;
    animelogon::Focus focus;  // what fill keeps in view (placement.h)
    // Spanning a wall whose displays leave a corner of it that nobody sees, where they are on it
    // (scenegraph::WallDisplays): what a scene places by the display there is held on a display.
    std::vector<animelogon::scenegraph::Area> wall;
    // How bright it is drawn (settings.h kBrightness): the theme's, whatever stands in for it.
    float brightness = animelogon::kBrightness;
    float blur = 0.0f;  // as a percentage of the display's height (blur.h)
    // The height `blur` is a percentage of: 0 for the display's own. When spanning, the primary
    // display's, on every display of the wall, so that the displays match each other -- and the
    // settings app's pictures of the wall (app/src/wall.h WallSigma), which measure it the same way.
    int blurHeight = 0;
    // A video's crossfade back to its start, in seconds (looping.h); 0 for a cut. Scenes loop their
    // video as they say.
    float crossfade = 0.0f;
    // An HDR video (wallpaper.h WallpaperInfo::hdr): how its light is encoded (VideoPlayer::Frame::hdr; 0 for
    // any other wallpaper), and the files of this machine it gives way to where video.exe cannot play `path`:
    // fallback.mp4, played as any video is, then still.bmp, shown as an image is. Either may be empty.
    int hdr = 0;
    std::wstring fallbackVideo, hdrStill;
    std::vector<Layer> layers;  // cut out of it, those that cover any component, from the bottom up
    // A scene divided at its own layers: its still divided so (wallpaper.h SceneStillParts), which scenestills.h
    // draws, and whether it is there.
    std::vector<std::wstring> stillParts;
    bool hasStillParts = false;

    // Whether it is drawn in pieces, the components between them: a scene, or a picture whose layers are there
    // by themselves.
    bool Divided() const { return DividedScene() || OwnLayers(); }
    bool DividedScene() const { return source == Source::Scene && !layers.empty() && !layers.front().node.empty(); }
    // A plugin's, shown again over the components where its layers cover them.
    bool Covering() const { return source == Source::Plugin && !layers.empty(); }
    bool OwnLayers() const { return source == Source::Image && !layers.empty() && !layers.front().own.empty(); }
    // How a scene lies on its canvas.
    animelogon::scenegraph::Framing Framing() const { return {fit, focus, wall}; }
    std::vector<std::wstring> Pieces() const {
        std::vector<std::wstring> ids;
        if (DividedScene()) for (const Layer &l : layers) ids.push_back(l.node);
        return ids;
    }
};

// The blur's standard deviation in pixels on a display `displayHeight` tall (blur.h).
inline float BlurSigma(const Wallpaper &w, int displayHeight) {
    return animelogon::blur::Sigma(w.blur, w.blurHeight > 0 ? w.blurHeight : displayHeight);
}

struct Component {
    // Instances with the same key are drawn alike wherever they appear: one theme's instance.
    std::wstring key;
    std::wstring instance;   // its id within the theme
    std::wstring component;  // the component it places
    animelogon::skin::Resolved drawing;
    // A format 2 component's placement, evaluated on the screen as its data changes; `drawing`
    // is then empty.
    std::shared_ptr<const animelogon::alc::Instance> format2;
    // Its values as settings.ini and the theme keep them (a format 2 component's backend reads them).
    animelogon::skin::Values values;
};

struct Display {
    std::wstring monitorKey;
    RECT rect{};    // the display, in desktop pixels
    RECT canvas{};  // what the wallpaper is fitted to: the display, or all of them when spanning
    bool primary = false;
    std::wstring themeId;
    Wallpaper wallpaper;
    std::vector<Component> components;  // in the theme's order
    // The components are drawn here. Auto starts on the primary display; the overlay moves
    // them to wherever Windows puts its password box.
    bool showComponents = false;
};

// The background music (animelogon/music.h): only one plays, the primary display's theme's. None
// when that theme's wallpaper is a plugin, which plays its own.
struct Music {
    struct File {
        std::wstring id;    // the library file's
        std::wstring path;  // its WAV
        bool operator==(const File &o) const { return id == o.id && path == o.path; }
        bool operator!=(const File &o) const { return !(*this == o); }
    };
    std::wstring themeId;  // whose music it is
    // Whether it is the primary display's wallpaper's sound track, which plays in step with the
    // video; otherwise music files, which keep their own time.
    bool soundTrack = false;
    std::wstring path;         // the sound track's WAV (or web.pak); empty for none and for files
    std::vector<File> tracks;  // the music files, in the order chosen: one loops, several are drawn from
    float volume = 1.0f;       // the theme's own volume for it, 0..1
    // The music files' crossfade back to their start, or into the next, in seconds; 0 for a cut. The
    // sound track takes its video's instead.
    float crossfade = 0.0f;

    bool Plays() const { return !path.empty() || !tracks.empty(); }
};

struct Plan {
    std::vector<Display> displays;  // in EnumerateMonitors' order, the primary display first
    Music music;
    animelogon::ComponentDisplays componentDisplays = animelogon::ComponentDisplays::Auto;
    // How every display gives way when woken: as the primary display's theme says, since a wake
    // anywhere takes all of them away together.
    animelogon::WakeStyle wake = animelogon::WakeStyle::Fade;
    float wakeSeconds = animelogon::kWakeSeconds;
    // How scenes are drawn: quality, frame rate caps per power state, video memory.
    animelogon::RenderSettings render;
    std::vector<std::wstring> problems;  // what ResolveTheme replaced or dropped, for the log
};

Plan Build(const animelogon::Settings &settings, const std::vector<animelogon::MonitorInfo> &monitors,
           const animelogon::ThemeStore &store);

// The size a still of a scene that places something by the display is drawn at for `canvas`: the canvas's shape,
// with about as many pixels as the scene's own size has (Wallpaper::stillWidth).
void StillShape(const RECT &canvas, int sceneWidth, int sceneHeight, int *width, int *height);

// One line for the log: the display, its theme, the wallpaper's kind and id, and how many
// components it has.
std::wstring Describe(const Display &display);

// What the overlay does when wallpaper `id` -- a video or an image -- turns out not to be
// showable after all: every one of `shown` that is that wallpaper becomes the built-in one,
// keeping its fit, so the displays stay covered. An HDR video with a still (Wallpaper::hdrStill) becomes
// that still first, as an image, which gives way to the built-in one in turn. Returns the indices it changed.
std::vector<size_t> ShowBuiltInInstead(std::vector<Wallpaper> *shown, const std::wstring &id);

// What a picture of wallpaper `w` that does not move -- the sign-in background, another display's still -- is
// made from. An HDR video's is its still.bmp, as an image wallpaper's image is; without one, this machine's SDR
// copy's first frame; without either, the built-in wallpaper. Media Foundation cannot read hdr.mp4. Any other
// wallpaper is its own.
Wallpaper StillOf(const Wallpaper &w);

// The instances (Component::key) that go as `next` takes the place of `now`: those on a display that shows
// another theme in `next`, and on none of its displays. A display that is only not there in `next` gives up
// none: it may come back, and they are still its own then.
std::set<std::wstring> Replaced(const Plan &now, const Plan &next);

}  // namespace plan
