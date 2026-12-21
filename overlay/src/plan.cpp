#include "plan.h"

#include "animelogon/components.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <utility>

#include "animelogon/scenepieces.h"
#include "animelogon/text.h"

namespace plan {
namespace {

using animelogon::ResolvedTheme;

}  // namespace

void StillShape(const RECT &canvas, int sceneWidth, int sceneHeight, int *width, int *height) {
    const LONG cw = std::max(1L, canvas.right - canvas.left), ch = std::max(1L, canvas.bottom - canvas.top);
    // Shapes a pixel or two apart are one, as the renderers take them (scenes.cpp Key), so that they share a still.
    const double shape = std::exp(std::round(std::log((double)cw / ch) * 2000) / 2000);
    const double area = (double)std::max(1, sceneWidth) * std::max(1, sceneHeight);
    *height = std::max(1, (int)std::lround(std::sqrt(area / shape)));
    *width = std::max(1, (int)std::lround(*height * shape));
}

namespace {

// `canvas` is what the wallpaper is fitted to; `wall`, spanning, the displays on it that leave part of it uncovered.
Wallpaper WallpaperOf(const ResolvedTheme &theme, const RECT &canvas, const animelogon::ThemeStore &store,
                      const std::vector<animelogon::scenegraph::Area> &wall = {}) {
    Wallpaper w;
    w.fit = theme.fit;
    w.focus = theme.focus;
    w.brightness = theme.brightness;
    w.blur = theme.blur;
    if (!theme.wallpaper) return w;
    const animelogon::WallpaperInfo &info = *theme.wallpaper;
    w.id = info.id;
    w.width = info.width;
    w.height = info.height;
    for (const animelogon::ResolvedLayer &l : theme.layers) {
        Layer layer;
        layer.shape = l.shape;
        layer.over = l.over;
        if (l.shape.empty() && l.own.empty()) layer.node = l.id;
        layer.own = l.own;
        for (const std::wstring &file : l.own) layer.shape += (layer.shape.empty() ? L"" : L"|") + file;
        w.layers.push_back(std::move(layer));
    }
    if (info.builtIn) {
        w.source = Source::Gradient;
    } else if (info.kind == animelogon::WallpaperKind::Scene && info.sceneLegacy) {
        // A scene in the first format is shown as its still picture, like an image wallpaper.
        w.source = Source::Image;
        w.path = info.imagePath;
    } else if (info.kind == animelogon::WallpaperKind::Scene) {
        w.source = Source::Scene;
        w.values = theme.wallpaperValues;
        w.path = info.imagePath;
        w.sceneWidth = info.width; w.sceneHeight = info.height;
        w.stillWidth = info.width; w.stillHeight = info.height;
        // What is placed by the display lands where the display's shape puts it, which still.bmp, drawn at the
        // scene's own shape, cannot show at any other: such a scene's still is drawn for the display's shape. So is
        // one of the scene as it is now, which is a frame of the scene on the display.
        w.follows = theme.wallpaperFollows;
        std::wstring shape;
        if (theme.wallpaperByScreen || w.follows) {
            StillShape(canvas, info.width, info.height, &w.stillWidth, &w.stillHeight);
            w.stillFramed = true;
            shape = animelogon::Format(L"%dx%d %s", w.stillWidth, w.stillHeight, animelogon::ToString(theme.fit));
            if (theme.fit == animelogon::Scaling::Fill) shape += L" " + animelogon::FocusText(theme.focus);
        }
        if (theme.wallpaperByScreen) {
            // On a wall with a corner nobody sees, what is placed by the display moves off that corner.
            w.wall = wall;
            for (const animelogon::scenegraph::Area &a : wall) shape += animelogon::Format(L" %.4f,%.4f,%.4f,%.4f", a.left, a.top, a.right, a.bottom);
        }
        if (w.follows) {
            shape += L" now";
            w.momentStill = animelogon::SceneStillPath(theme.themeId, info.id, w.values, shape);
        }
        // still.bmp has the scene's defaults; with the theme's values it is another picture. Of a scene that is also
        // placed by the display the library draws its own, for the shape it shows it at.
        if (!w.follows || !theme.wallpaperByScreen)
            w.ownStill = animelogon::SceneStillPath(theme.themeId, info.id, w.values, w.follows ? std::wstring() : shape);
        w.hasOwnStill = !w.ownStill.empty() && store.HasPicture(w.ownStill);
        if (w.hasOwnStill) w.path = w.ownStill;
        if (!w.momentStill.empty() && store.HasPicture(w.momentStill)) w.path = w.momentStill;
        if (w.DividedScene()) {
            // As often as both the display and the still have room for; the topmost stay (layers.h Divided).
            const size_t room = animelogon::scene::PiecesFor(w.stillWidth, w.stillHeight,
                                                             animelogon::scene::PiecesFor(canvas.right - canvas.left, canvas.bottom - canvas.top, w.layers.size()));
            w.layers.erase(w.layers.begin(), w.layers.end() - (ptrdiff_t)room);
            // Where every component between two of them is hidden, they are one piece.
            size_t under = 0;
            w.layers.erase(std::remove_if(w.layers.begin(), w.layers.end(), [&under](const Layer &l) { return l.over <= std::exchange(under, l.over); }), w.layers.end());
        }
        w.stillParts = animelogon::SceneStillParts(theme.themeId, info.id, w.values, w.Pieces(), shape);
        w.hasStillParts = !w.stillParts.empty() && std::all_of(w.stillParts.begin(), w.stillParts.end(), [&](const std::wstring &p) { return store.HasPicture(p); });
        w.sceneDir = info.scenePath.substr(0, info.scenePath.find_last_of(L'\\'));
        w.videoPath = info.videoPath;
        w.audioPath = info.audioPath;
        w.sceneTrialWidth = info.sceneTrialWidth; w.sceneTrialHeight = info.sceneTrialHeight;
        w.sceneFps = info.sceneFps; w.sceneScale = info.sceneScale;
    } else if (info.kind == animelogon::WallpaperKind::Image) {
        w.source = Source::Image;
        w.path = info.imagePath;
        w.hdrPath = info.hdrPath;
        w.hdrPeak = info.hdrPeak;
    } else if (info.kind == animelogon::WallpaperKind::Web) {
        w.source = Source::Web;
        w.path = info.imagePath;
        w.values = theme.wallpaperValues;
        w.webPak = info.webPakPath;
        w.webEntry = info.webEntry;
        w.webSettings = info.webSettingsPath;
        w.interactive = theme.wallpaperInteractive;
        w.sceneWidth = info.width;
        w.sceneHeight = info.height;
        // still.bmp shows the page with its properties as they come; with the theme's values it is
        // another picture, drawn at the desktop (webstills.h).
        w.ownStill = animelogon::WebStillPath(theme.themeId, info.id, w.values);
        if (!w.ownStill.empty() && store.HasPicture(w.ownStill)) w.path = w.ownStill;
        // A still the person chose from the preview stands for both, and none is drawn.
        if (!theme.still.empty() && store.HasPicture(theme.still)) w.path = w.ownStill = theme.still;
    } else if (info.kind == animelogon::WallpaperKind::Plugin) {
        // The still is what shows until the engine draws, and wherever it does not: the sign-in
        // background, the other displays after a wake, a lock whose engine failed.
        w.source = Source::Plugin;
        w.path = info.imagePath;
        w.values = theme.wallpaperValues;
        w.pluginDir = info.pluginPath.substr(0, info.pluginPath.find_last_of(L'\\'));
        w.pluginVersion = info.pluginVersion;
        w.coverGain = info.pluginCoverGain;
        w.coverOffset = info.pluginCoverOffset;
        w.sceneWidth = info.width;
        w.sceneHeight = info.height;
        // Its engine draws the room it has queued for the theme's next screen (pluginstills.h); until
        // it has, still.bmp shows its first room.
        long revision = 0;
        store.PluginRoom(info.id, theme.themeId, &revision);
        w.ownStill = animelogon::PluginStillPath(theme.themeId, info.id, info.pluginVersion, revision, w.values);
        if (!w.ownStill.empty() && store.HasPicture(w.ownStill)) w.path = w.ownStill;
        w.pluginLayers = (int)info.pluginLayers.size();
        for (Layer &l : w.layers)
            l.channel = (int)(std::find(info.pluginLayers.begin(), info.pluginLayers.end(), l.node) - info.pluginLayers.begin());
        // A layer of a node the plug-in has not is none of this wallpaper's. Whoever draws takes a channel as
        // an index among the plug-in's layers, so one past them does not leave here, whatever let it in.
        w.layers.erase(std::remove_if(w.layers.begin(), w.layers.end(), [&](const Layer &l) { return l.channel < 0 || l.channel >= w.pluginLayers; }),
                       w.layers.end());
        // The still the plugin came with has none: the components wait for the engine's frames then.
        if (w.path == w.ownStill) w.stillCovers = animelogon::PluginStillCovers(w.path, info.pluginLayers.size());
        w.hasStillCover = !w.stillCovers.empty() && std::all_of(w.stillCovers.begin(), w.stillCovers.end(), [&](const std::wstring &c) { return store.HasPicture(c); });
    } else {
        w.source = Source::Video;
        w.path = info.videoPath;
        if (info.hasAudio) w.audioPath = info.audioPath;
        w.crossfade = theme.crossfade;
        if (HdrVideoOf(info) != animelogon::HdrTransfer::None) {
            w.path = info.hdrVideoPath;
            w.hdr = HdrVideoOf(info) == animelogon::HdrTransfer::Hlg ? 2 : 1;
            w.fallbackVideo = info.fallbackPath;
            w.hdrStill = info.stillPath;
        }
    }
    return w;
}

// A display's theme, with its components ready to draw.
struct Resolution {
    ResolvedTheme theme;
    std::vector<Component> components;
};

}  // namespace

Plan Build(const animelogon::Settings &settings, const std::vector<animelogon::MonitorInfo> &monitors,
           const animelogon::ThemeStore &store) {
    Plan plan;
    plan.render = settings.render;
    if (monitors.empty()) return plan;

    // ResolveTheme sees a display only through its screen.<monitor> key, and only in per-monitor
    // mode, so displays it would see alike are resolved once and share the result.
    std::map<std::wstring, Resolution> resolved;
    auto resolve = [&](const animelogon::MonitorInfo &m) -> const Resolution & {
        std::wstring alike;
        if (settings.monitorMode == animelogon::MonitorMode::PerMonitor) {
            const auto it = settings.screens.find(m.key);
            if (it != settings.screens.end()) alike = L"screen " + it->second;
        }
        const auto found = resolved.find(alike);
        if (found != resolved.end()) return found->second;
        Resolution &r = resolved[alike];
        r.theme = animelogon::ResolveTheme(settings, m.key, store, &plan.problems);
        for (const animelogon::ResolvedComponent &c : r.theme.components) {
            plan::Component placed{L"theme " + r.theme.themeId + L"/" + c.instance, c.instance, c.component, {}, nullptr, c.values};
            // A format 2 component's images are the canonical bitmaps its import wrote beside it.
            if (c.skin.format2)
                placed.format2 = std::make_shared<animelogon::alc::Instance>(
                    c.skin.format2, c.values, animelogon::alc::FolderImages(animelogon::ComponentDir(c.component)));
            else placed.drawing = animelogon::skin::Resolve(c.skin, c.values);
            r.components.push_back(std::move(placed));
        }
        return r;
    };

    const Resolution &first = resolve(monitors.front());
    plan.componentDisplays = first.theme.componentDisplays;
    plan.wake = first.theme.wake;
    plan.wakeSeconds = first.theme.wakeSeconds;
    const animelogon::music::Music &music = first.theme.music;
    const bool plugin = first.theme.wallpaper && first.theme.wallpaper->kind == animelogon::WallpaperKind::Plugin &&
                        !first.theme.wallpaper->builtIn;
    if (plugin && music.Plays()) plan.problems.push_back(L"theme " + first.theme.themeId + L": its wallpaper is a plugin, which plays its own sound -- no background music");
    if (music.Plays() && !plugin) {
        plan.music.themeId = first.theme.themeId;
        plan.music.volume = music.volume;
        plan.music.soundTrack = music.source == animelogon::music::Source::Video;
        if (plan.music.soundTrack) plan.music.path = music.path;
        if (music.source == animelogon::music::Source::File) {
            for (const animelogon::music::Track &t : music.tracks) plan.music.tracks.push_back({t.file, t.path});
            plan.music.crossfade = music.crossfade;
        }
    }
    const bool span = settings.monitorMode == animelogon::MonitorMode::Span;
    const RECT bounds = animelogon::VirtualBounds(monitors);
    // Spanning, every display's part of the wall is blurred by the primary display's height.
    const animelogon::MonitorInfo *main = &monitors.front();
    for (const animelogon::MonitorInfo &m : monitors)
        if (m.primary) {
            main = &m;
            break;
        }
    const int mainHeight = main->rect.bottom - main->rect.top;
    // The displays of a wall that leaves part of its bounds uncovered, the primary first.
    std::vector<animelogon::scenegraph::Area> wall;
    if (span) {
        std::vector<animelogon::scenegraph::Area> rects{{(double)main->rect.left, (double)main->rect.top, (double)main->rect.right, (double)main->rect.bottom}};
        for (const animelogon::MonitorInfo &m : monitors)
            if (&m != main) rects.push_back({(double)m.rect.left, (double)m.rect.top, (double)m.rect.right, (double)m.rect.bottom});
        wall = animelogon::scenegraph::WallDisplays(rects);
    }
    for (const animelogon::MonitorInfo &m : monitors) {
        const Resolution &r = resolve(m);
        Display d;
        d.monitorKey = m.key;
        d.rect = m.rect;
        d.primary = m.primary;
        d.themeId = r.theme.themeId;
        // Spanning shows one wallpaper across the wall: the primary display's.
        d.canvas = span ? bounds : m.rect;
        d.wallpaper = WallpaperOf(span ? first.theme : r.theme, d.canvas, store, span ? wall : std::vector<animelogon::scenegraph::Area>());
        if (span && monitors.size() > 1) d.wallpaper.blurHeight = mainHeight;
        d.components = r.components;
        switch (plan.componentDisplays) {
        case animelogon::ComponentDisplays::Auto:
        case animelogon::ComponentDisplays::Primary: d.showComponents = m.primary; break;
        case animelogon::ComponentDisplays::All: d.showComponents = true; break;
        }
        plan.displays.push_back(std::move(d));
    }
    return plan;
}

std::wstring Describe(const Display &d) {
    std::wstring wallpaper;
    switch (d.wallpaper.source) {
    case Source::None: wallpaper = L"no wallpaper (black)"; break;
    case Source::Video: wallpaper = (d.wallpaper.hdr ? d.wallpaper.hdr == 2 ? L"HDR video (HLG) " : L"HDR video (PQ) " : L"video ") + d.wallpaper.id; break;
    case Source::Image:
        wallpaper = (d.wallpaper.hdrPath.empty() ? L"image " : L"HDR image ") + d.wallpaper.id +
                    (d.wallpaper.hdrPath.empty() ? std::wstring() : animelogon::Format(L" (peak %d nits)", d.wallpaper.hdrPeak));
        break;
    case Source::Scene: wallpaper = L"scene " + d.wallpaper.id; break;
    case Source::Plugin: wallpaper = L"plugin " + d.wallpaper.id; break;
    case Source::Web:
        wallpaper = L"web wallpaper " + d.wallpaper.id + (d.wallpaper.interactive ? L" taking clicks" : L"");
        break;
    case Source::Gradient: wallpaper = L"the built-in wallpaper"; break;
    }
    std::wstring brightness = d.wallpaper.brightness < animelogon::kBrightness
                                  ? animelogon::Format(L" at %g brightness", d.wallpaper.brightness)
                                  : std::wstring();
    if (d.wallpaper.fit == animelogon::Scaling::Fill && d.wallpaper.focus != animelogon::Focus{})
        brightness = L" around " + animelogon::FocusText(d.wallpaper.focus) + brightness;
    if (d.wallpaper.blur > 0.0f) brightness += animelogon::Format(L", blurred by %g%%", d.wallpaper.blur);
    if (d.wallpaper.crossfade > 0.0f)
        brightness += animelogon::Format(L", looping with a %g s crossfade", d.wallpaper.crossfade);
    const std::wstring layers =
        d.wallpaper.layers.empty() ? std::wstring() : animelogon::Format(L", %zu layer(s) over them", d.wallpaper.layers.size());
    return animelogon::Format(L"display %s%s %ldx%ld: theme %s, %s, %s%s, %zu component(s)%s%s", d.monitorKey.c_str(),
                              d.primary ? L" (primary)" : L"", d.rect.right - d.rect.left, d.rect.bottom - d.rect.top,
                              d.themeId.c_str(), wallpaper.c_str(),
                              animelogon::ToString(d.wallpaper.fit), brightness.c_str(), d.components.size(), layers.c_str(),
                              d.components.empty() ? L"" : d.showComponents ? L", drawn here" : L", not drawn here");
}

std::set<std::wstring> Replaced(const Plan &now, const Plan &next) {
    std::set<std::wstring> gone;
    for (const Display &d : now.displays) {
        const auto then = std::find_if(next.displays.begin(), next.displays.end(), [&](const Display &n) { return n.monitorKey == d.monitorKey; });
        if (then == next.displays.end() || then->themeId == d.themeId) continue;
        for (const Component &c : d.components) gone.insert(c.key);
    }
    for (const Display &d : next.displays)
        for (const Component &c : d.components) gone.erase(c.key);
    return gone;
}

Wallpaper StillOf(const Wallpaper &w) {
    if (w.source != Source::Video || !w.hdr) return w;
    Wallpaper still = w;
    if (!w.hdrStill.empty()) {
        still.source = Source::Image;
        still.path = w.hdrStill;
    } else if (!w.fallbackVideo.empty()) {
        still.path = w.fallbackVideo;
    } else {
        // Nothing this machine can read: the built-in wallpaper, as the screen gives way to.
        still.source = Source::Gradient;
        still.id = animelogon::kDefaultWallpaper;
        still.path.clear();
    }
    still.hdr = 0;
    still.hdrStill.clear();
    still.fallbackVideo.clear();
    return still;
}

std::vector<size_t> ShowBuiltInInstead(std::vector<Wallpaper> *shown, const std::wstring &id) {
    std::vector<size_t> changed;
    for (size_t i = 0; i < shown->size(); ++i) {
        Wallpaper &w = (*shown)[i];
        if ((w.source != Source::Video && w.source != Source::Image) || w.id != id) continue;
        if (w.source == Source::Video && w.hdr && !w.hdrStill.empty()) {
            // Its still, as an image of the same id: should that not show either, the built-in one follows.
            w.source = Source::Image;
            w.path = w.hdrStill;
            w.hdr = 0;
            w.hdrStill.clear();
            w.fallbackVideo.clear();
            w.audioPath.clear();
            w.crossfade = 0.0f;
            changed.push_back(i);
            continue;
        }
        Wallpaper builtIn;
        builtIn.source = Source::Gradient;
        builtIn.id = animelogon::kDefaultWallpaper;
        builtIn.fit = w.fit;
        builtIn.focus = w.focus;
        builtIn.brightness = w.brightness;
        builtIn.blur = w.blur;
        builtIn.blurHeight = w.blurHeight;
        w = builtIn;
        changed.push_back(i);
    }
    return changed;
}

}  // namespace plan
