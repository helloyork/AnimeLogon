// What one display shows: the theme settings.ini picks for it, with the person's overrides
// applied and every value checked against the component it is for. The overlay resolves once
// per display.
//
// Which theme:
// - In PerMonitor mode, the theme the display's `screen.<monitor>` names, when it has one;
//   otherwise, and in the other modes, the theme `theme` names (ParseSettings leaves "default"
//   there when the file has no valid one).
// - A theme that is not installed or does not load is replaced by the built-in "default" (with
//   its own overrides). So every display has a theme, and the overlay covers every display.
//
// Within the theme:
// - a wallpaper that does not load is replaced by the built-in "default"; "none" gives none,
//   which the overlay draws as black;
// - a component that does not load leaves its instance out;
// - `components = false` leaves every instance out;
// - an instance's values are its sets in theme.xml, then its overrides in settings.ini; values
//   the component does not take are dropped.
// - a layer (theme.h) is kept when a component that is shown lies under it; one whose shape does not
//   load is left out of the stack. Of a scene's own layers, and a plugin's, those are kept that it is divided at
//   (layers.h Divided), also where every component between two of them is hidden; layers by themselves
//   are kept in as many pieces.
// Everything replaced or dropped is reported in `problems`.
#pragma once

#include <optional>
#include <string>
#include <vector>

#include "animelogon/files.h"
#include "animelogon/music.h"
#include "animelogon/scenegraph.h"
#include "animelogon/settings.h"
#include "animelogon/skin.h"
#include "animelogon/theme.h"
#include "animelogon/wallpaper.h"

namespace animelogon {

struct ResolvedComponent {
    std::wstring instance;   // the instance's id within the theme, e.g. "clock"
    std::wstring component;  // the component it places, e.g. "clock"
    skin::Skin skin;
    skin::Values values;  // for skin::Resolve: only values the component takes
};

// Whether layers can be cut out of this wallpaper: a picture, a video, a web wallpaper, or a scene, where
// shapes stand still and its own layers move with it. Or a plugin's that says what its picture is made of
// (plugin.h <layers>). The built-in one has nothing to cut.
bool TakesLayers(const WallpaperInfo &wallpaper);

// The layers of `theme` that its wallpaper, of this `kind`, is divided at for the components between them
// (layers.h Divided), from the bottom, by their places among its layers: those of a scene whose nodes at the top
// level are `nodes`, from the bottom, a plugin's, whose `nodes` are PluginNodes, or a picture's by themselves.
// `strange` gets the layers the wallpaper does not have in that place.
std::vector<size_t> DividedAt(const theme::Theme &theme, WallpaperKind kind, const std::vector<std::wstring> &nodes,
                              std::vector<size_t> *strange = nullptr);

// What a plugin's picture is made of, from the bottom, as DividedAt takes it: its lowest part, which has no id,
// then its layers (wallpaper.h WallpaperInfo::pluginLayers).
std::vector<std::wstring> PluginNodes(const WallpaperInfo &wallpaper);

struct ResolvedLayer {
    std::wstring id;
    std::wstring shape;  // its shape's file (files.h ReadShape); empty for a scene's own, the node `id`, and a plugin's
    size_t over = 0;     // how many of ResolvedTheme::components lie under it, from the first: at least one
    // Layers by themselves (theme.h Layer::own): the files of this one and of those over it up to the next that
    // is kept, from the bottom, to be laid over the components under it as one.
    std::vector<std::wstring> own;
};

struct ResolvedTheme {
    std::wstring themeId;  // the theme shown: the one named, or "default" in its place
    std::optional<WallpaperInfo> wallpaper;  // with its file paths; none: nothing behind the components
    Scaling fit = Scaling::Fill;
    Focus focus;  // what fill keeps in view (placement.h)
    WakeStyle wake = WakeStyle::Fade;
    float wakeSeconds = kWakeSeconds;
    float brightness = kBrightness;  // how bright the wallpaper is drawn
    float blur = 0.0f;               // how much it is blurred, a percentage of the display's height
    float crossfade = 0.0f;          // seconds a video wallpaper's loop crossfades over, 0 for a cut
    skin::Values wallpaperValues;
    // A scene that places something by the display (scenegraph::PlacesByScreen): its still is drawn for each shape of
    // display (wallpaper.h SceneStillPath).
    bool wallpaperByScreen = false;
    // A scene that follows the time of day, the date or the battery (scenegraph::FollowsMoment): where its still stands in
    // for it, it is one drawn for the moment (wallpaper.h SceneStillPath).
    scenegraph::Moment wallpaperFollows;
    // A web wallpaper takes clicks (ThemeOverrides::wallpaperInteractive); the overlay still asks
    // `component_input`.
    bool wallpaperInteractive = false;
    // A web wallpaper's still the person chose (ThemeOverrides::still): the library file's path, a
    // canonical bitmap; empty when there is none, it is not a web wallpaper or the file is not one.
    std::wstring still;
    // Its background music (music.h): the user's, the theme's own, or the wallpaper's sound track.
    music::Music music;
    std::vector<ResolvedComponent> components;  // the visible instances, in the theme's order
    std::vector<ResolvedLayer> layers;          // the layers that cover any of them, from the bottom up
    // The displays the components are drawn on. Which display Auto means is the overlay's to find.
    ComponentDisplays componentDisplays = ComponentDisplays::Auto;
};

// Where resolution finds themes, wallpapers and components. DiskStore() reads the stores on
// disk with LoadTheme, LoadWallpaper and LoadComponent; tests give their own.
class ThemeStore {
public:
    virtual ~ThemeStore() = default;
    virtual bool LoadTheme(const std::wstring &id, theme::Theme *theme, std::wstring *why) const = 0;
    virtual bool LoadWallpaper(const std::wstring &id, WallpaperInfo *info, std::wstring *why) const = 0;
    virtual bool LoadComponent(const std::wstring &id, skin::Skin *component, std::wstring *why) const = 0;
    // Whether a picture the overlay draws into the library (wallpaper.h SceneStillPath) is there,
    // administrators-only.
    virtual bool HasPicture(const std::wstring &path) const {
        (void)path;
        return false;
    }
    // The revision of the room a plugin's engine has queued for a theme's next screen (plugin.h
    // ReadRoom), which names the still drawn for it. False when it has not said yet.
    virtual bool PluginRoom(const std::wstring &pluginId, const std::wstring &themeId, long *revision) const {
        (void)pluginId, (void)themeId, (void)revision;
        return false;
    }
    // A sound file of the library (files.h LoadSound).
    virtual bool LoadSound(const std::wstring &id, files::File *file, std::wstring *why) const {
        (void)id, (void)file, (void)why;
        return false;
    }
    // A font file of the library (files.h LoadFont).
    virtual bool LoadFont(const std::wstring &id, files::File *file, std::wstring *why) const {
        (void)id, (void)file, (void)why;
        return false;
    }
    // The pixels of a picture the library keeps for a component's <picture> setting (files.h
    // LoadPicture).
    virtual bool LoadPicture(const std::wstring &id, data::Picture *picture, std::wstring *why) const {
        (void)id, (void)picture, (void)why;
        return false;
    }
    // A layer's shape of the library (files.h LoadShapeInfo).
    virtual bool LoadShape(const std::wstring &id, files::File *file, std::wstring *why) const {
        (void)id, (void)file, (void)why;
        return false;
    }
    // Where a still the library keeps is (ThemeOverrides::still): an image (files.h LoadMedia) that is a
    // canonical bitmap. False for anything else.
    virtual bool LoadStill(const std::wstring &id, std::wstring *path) const {
        (void)id, (void)path;
        return false;
    }
};
const ThemeStore &DiskStore();

ResolvedTheme ResolveTheme(const Settings &settings, const std::wstring &monitorKey,
                           std::vector<std::wstring> *problems = nullptr);
ResolvedTheme ResolveTheme(const Settings &settings, const std::wstring &monitorKey, const ThemeStore &store,
                           std::vector<std::wstring> *problems = nullptr);

}  // namespace animelogon
