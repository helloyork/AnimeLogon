// Themes: what one display looks like -- one wallpaper and up to 64 components placed over it, with up to
// 8 layers cut out of the wallpaper standing among them, or the layers of its scene.
// theme.xml declares a theme in the strict XML subset components use (xml.h):
//
//   <theme format="2" name="Seaside" author="Nomen">
//     <credit name="Seaside at Dusk [4K]" workshop="3012345678"/>
//     <wallpaper ref="3f2a9c0d11e4b7a8" fit="fill" focus="0.3,0.4" brightness="0.7" blur="1.5" crossfade="1"/>
//     <wake style="slide" duration="0.8"/>
//     <music ref="9f86d081884c7d659a2feaa0c55ad015a3bf4f1b2b0b822cd15d6c15b0f00a08" volume="0.6" crossfade="2"/>
//     <material ref="liquid"/>
//     <greeting volume="0.8">
//       <sound ref="5d41402abc4b2a76b9719d911017c592ae2b9c1f5b4d8e1a3c5d7e9f0a1b2c3d"/>
//     </greeting>
//     <component id="clock" ref="clock">
//       <set key="p1.anchor" value="bottom-left"/>
//       <set key="p1.l1.t1.weight" value="600"/>
//     </component>
//     <layer id="girl" name="Girl" shape="b94d27b9934d3e08a52e52d7da7dabfac484efe37a5380ee9088f7ace2efcde9"/>
//   </theme>
//
// - <credit name? workshop?>, at most once, with at least one of them: where the theme's wallpaper
//   comes from, as its author put it out. `name`, 1 to 128 characters, what the work is called there
//   (a Steam Workshop title is at most 128); `workshop`, the Steam Workshop item it is, by its id (a
//   whole number from 1 to 18446744073709551615, without leading zeros), which names one item whatever
//   app it is for. The theme's `author` is then the work's author's name. Wallpaper Engine's
//   wallpapers come in with all three; the person may change or clear them, as the theme's name, so
//   none of it is checked against Steam. Only in format 2.
// - <wallpaper ref fit focus? brightness? blur? crossfade?>, exactly once. `fit` is fill, fit or
//   stretch; `focus`, "x,y" with each from 0 to 1, the point of the wallpaper that fill keeps in
//   view (settings.h Focus, placement.h), its middle without it; only in format 2. `brightness`,
//   from 0.1 to 1, how bright the wallpaper is drawn (settings.h kBrightness), 1 without it; `blur`,
//   from 0 to 5, how much it is blurred (a percentage of the display's height, blur.h), 0 without
//   it; `crossfade`, from 0 to 5 seconds, how a video wallpaper goes back to its start (settings.h
//   kCrossfadeMax), its sound track with it, 0 for a cut; 1 without it (kCrossfadeDefault). Only in
//   format 2.
// - <wake style? duration?>, at most once: how the logon screen gives way to the sign-in screen
//   when woken (settings.h WakeStyle: fade, zoom, slide or cut) and over how many seconds
//   (0.1 to 2). Without it, a fade over 0.5 s.
// - <music ref? volume? crossfade?>, at most once: the background music the logon screen plays while
//   it shows the theme (music.h). `ref` is "video", the wallpaper's own sound track; "none", silence;
//   or a sound file -- installed, a library file id (files.h); in a package, music.wav, .mp3, .m4a or
//   .flac. Instead of `ref` it may hold 1 to 32 <sound ref name?>, sound files played one after
//   another, drawn at random and never the same twice in a row: each `ref` a library file id
//   installed, music/<name>.wav, .mp3, .m4a or .flac in a package (<name> matching
//   [a-z0-9][a-z0-9_-]{0,31}), each once; `name`, only in a package, what the track is shown as once
//   imported (1 to 128 characters; the file's name without it). `volume`, from 0 to 1, how loud it
//   plays, 1 without it. `crossfade`, from 0 to 5 seconds, how a sound file goes back to its start,
//   or into the next, 0 for a cut, 1 without it; the wallpaper's sound track loops as its picture does
//   instead. Without <music>, the wallpaper's sound track at full volume.
// - <greeting on? volume?>, at most once, holding 1 to 16 <sound ref name?>: the greeting AnimeLogon
//   plays at the desktop after each sign-in and unlock (greeting.h), drawing one of these sounds each
//   time. `on`, true or false, whether it plays until the person says otherwise; true without it. `ref` names a sound file -- installed, a library file id (files.h); in a package,
//   greeting/<name>.wav, .mp3, .m4a or .flac, <name> matching [a-z0-9][a-z0-9_-]{0,31} -- each once.
//   `name`, only in a package, is what the sound is shown as once imported (1 to 128 characters; the
//   file's name without it). `volume`, from 0 to 1, 1 without it. Without <greeting>, the theme's
//   scene's suggestion, or no greeting. Only in format 2.
// - <material ref>, at most once: what the plates of the theme's components are made of, where neither the
//   theme nor the person has set a component's own: a material's name (material.h), a lowercase letter and
//   then up to 31 lowercase letters, digits and -. One this version does not have, or one that is chosen for
//   each plate (a gradient, a picture), changes nothing. Without it each component's plates are of its own
//   default. Only in format 4.
// - <component id ref visible?>, at most 64, or 8 in format 1. `id` names the instance,
//   [a-z][a-z0-9-]{0,15}, unique and neither "wallpaper" nor "fit"; one component may be placed
//   twice. They are drawn in the order written, so a later one covers an earlier one.
// - <layer id name shape>, at most 8, among the components and not counted with them: an irregular piece cut out of the wallpaper
//   that covers the components written before it, as far as its shape reaches (layers.h). What it shows
//   is the wallpaper itself at that moment; the theme holds only its shape. `id` as a component's, and
//   unique among both. `name`, 1 to 40 characters, what whoever arranges the theme sees it as. `shape`, the picture of its shape: installed, a library
//   file id (files.h Shape); in a package, layers/<name>.png, <name> matching [a-z0-9][a-z0-9_-]{0,31},
//   a greyscale picture (image.h DecodeShape). Two layers may have one shape. The built-in wallpaper and none
//   take no layers: theirs are not drawn. Nor does a plugin's wallpaper, whose own the plugin says (plugin.h
//   <layers>). Only in format 3.
//   `own`, true or false without it, for a picture wallpaper alone: the file is no shape but the layer by
//   itself, what it covers and the light it gives (files.h Shape), for edges that are exact and for light that
//   lies over the components without covering them.
// - <layer id name>, without a shape, in a theme whose wallpaper is a scene: a layer of the scene itself, the
//   one at its top level with that id, above the lowest. It covers as the scene draws it at that moment, and it
//   lies in the stack where the scene has it, so these are written in the scene's order. At most 64. One the
//   scene does not have is passed over.
//   The layers of a theme are all of one kind: with a shape, `own`, or of the scene.
// - <set key value>, at most 128 per instance. `key` is a setting id or an adjustment key of
//   the component (skin.h); `value` is a typed value with no free text (IsTypedValueText).
//   Whether the component takes it is checked when the theme is resolved, not here.
// - `format` is 5 for a theme package whose wallpaper is HDR content -- an HDR still (kHdrStillWallpaper) or an HDR
//   video (kHdrVideoWallpaper) --, which AnimeLogon 1.4 and earlier do not show and say needs a newer AnimeLogon;
//   installed, the same theme names its wallpaper by id and says what the rest of it says. Otherwise 4 for a theme
//   with a <material>, which AnimeLogon 1.3 and earlier do not read and say needs a newer
//   AnimeLogon; otherwise 3 for a theme with a <layer>, which AnimeLogon 1.2 and earlier do not read and say needs a
//   newer AnimeLogon; otherwise 1, or 2 for a theme with <credit>, <music>, <greeting>, a focal point, a wallpaper crossfade other than 1 or
//   more than 8 components: a theme written with any of them says 2, so that an AnimeLogon from before them
//   calls it a theme for a newer AnimeLogon rather than a damaged one; one without says 1, which every AnimeLogon reads.
//   Normalize also writes 2 for anything else AnimeLogon 1.0 cannot read: a web wallpaper, a format 2
//   component, a built-in component other than its five (clock, battery, media, countdown, spectrum),
//   or a <set> key that is neither a setting id nor an adjustment key of a format 1 component as 1.0
//   knew them. Parse takes either format with any of these. `name` (1 to 40 characters), `author` (0 to
//   40) and <credit> are shown only in the settings app, never on the logon screen.
// - The file is at most 64 KB, and so is its normalised form; unknown elements and attributes
//   are refused.
//
// An installed theme lives in %ProgramData%\AnimeLogon\themes\<id>\theme.xml, written only by
// the settings app's elevated helper, and its refs name ids: a wallpaper id, "default" or
// "none"; a component id; a library file id for the music, each greeting sound and each shape. In a theme
// package (.altheme) the refs name the package's files instead: wallpaper.mp4, .png, .jpg or .webp
// (or wallpaper.jxr, an HDR still; wallpaper.hdr.mp4, an HDR video; wallpaper.alscene, a scene; or wallpaper.alweb,
// a web wallpaper), components/<name>.xml,
// music.wav, .mp3, .m4a or .flac (or music/<name>.<extension> for each of several), and
// greeting/<name>.<extension>, and layers/<name>.png; built-in ids ("default", "none",
// "clock", "video") mean the same in both. ToInstalled and ToPackage rewrite them.
//
// What the person changes is never written into theme.xml: it is kept as overrides in
// settings.ini (settings.h) and applied over the theme by Edited, and by ResolveTheme
// (resolve.h).
#pragma once

#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "animelogon/settings.h"
#include "animelogon/skin.h"

namespace animelogon::theme {

constexpr size_t kMaxBytes = 64 * 1024;
constexpr size_t kMaxInstances = 64;
// AnimeLogon before format 2 took at most 8, so a theme with more says format 2.
constexpr size_t kMaxFormat1Instances = 8;
constexpr size_t kMaxSets = 128;  // per instance
constexpr size_t kMaxLayers = 8;        // with shapes
constexpr size_t kMaxSceneLayers = 64;
// What a theme package names its wallpaper when that is an HDR still: a JPEG XR of its light in scRGB, half floats.
constexpr const wchar_t *kHdrStillWallpaper = L"wallpaper.jxr";
// And when that is an HDR video: its hdr.mp4 as the elevated helper takes it (wallpaper.h), AV1 or VP9.
constexpr const wchar_t *kHdrVideoWallpaper = L"wallpaper.hdr.mp4";  // of the wallpaper's scene, without: as many as it can have (scenegraph.h)

enum class Form { Installed, Package };

struct Instance {
    std::wstring id;    // the instance's name within the theme
    std::wstring ref;   // the component it places
    bool visible = true;
    skin::Values sets;  // by setting id or adjustment key
};

// A piece of the wallpaper that stands in front of the components under it (layers.h).
struct Layer {
    std::wstring id;     // its name within the theme, unique among the instances' ids too
    std::wstring name;   // what whoever arranges the theme sees it as
    std::wstring shape;  // its shape's library file id; in a package, layers/<name>.png; empty for a scene's own
    size_t over = 0;     // how many of Theme::components lie under it, from the first
    bool own = false;    // the file is the layer by itself rather than its shape
    bool plugins = false;  // one of the picture its plugin's engine draws (TakePluginLayers)
    bool behind = false;   // a plugin's that starts under the components rather than over them

    // Of the wallpaper itself, its scene's or its plugin's, and without a file.
    bool OfScene() const { return shape.empty(); }
};
// Layer::over of a plugin's layer that nobody has put anywhere yet (TakePluginLayers).
constexpr size_t kOverUnsaid = (size_t)-1;

struct GreetingSound {
    std::wstring ref;   // a library file id; in a package, greeting/<name>.<extension>
    std::wstring name;  // in a package only, what it is shown as once imported; may be empty
};

// What <greeting> says. `declared` is false for a theme without it.
struct Greeting {
    bool declared = false;
    bool on = true;  // false: the theme has these sounds for a greeting, which it leaves off
    float volume = 1.0f;
    std::vector<GreetingSound> sounds;  // 1 to kMaxGreetingSounds when declared
};
constexpr size_t kMaxGreetingSounds = kGreetingSoundsMax;
constexpr size_t kMaxGreetingName = 128;

// What <credit> says: both empty for a theme without it.
struct Credit {
    std::wstring name;      // what the work is called where it comes from, 0 to kMaxCreditName characters
    std::wstring workshop;  // its Steam Workshop item id in decimal, or empty
    bool Empty() const { return name.empty() && workshop.empty(); }
    bool operator==(const Credit &o) const { return name == o.name && workshop == o.workshop; }
    bool operator!=(const Credit &o) const { return !(*this == o); }
};
constexpr size_t kMaxLabel = 40;         // a theme's name, and its author's
constexpr size_t kMaxCreditName = 128;  // a Steam Workshop title's longest
// A theme's name or author: 1 to kMaxLabel characters, none of them control characters.
bool IsLabel(const std::wstring &text);
// A credit's name: 1 to kMaxCreditName characters, none of them control characters.
bool IsCreditName(const std::wstring &text);
// A Steam Workshop item id: a whole number from 1 to 2^64 - 1 in decimal, without leading zeros.
bool IsWorkshopId(const std::wstring &text);
// Whether `credit` can be written: empty, or each part of it that is given as the above say.
bool IsCredit(const Credit &credit);

struct Theme {
    std::wstring name, author;
    Credit credit;  // where its wallpaper comes from, with `author` naming who made it there
    std::wstring wallpaper = L"default";  // the wallpaper's ref
    Scaling fit = Scaling::Fill;
    Focus focus;  // what fill keeps in view; the middle unless the theme says otherwise
    WakeStyle wake = WakeStyle::Fade;
    float wakeSeconds = kWakeSeconds;
    float brightness = kBrightness;
    float blur = 0.0f;
    float crossfade = kCrossfadeDefault;  // seconds the video wallpaper's loop crossfades over, 0 for a cut
    // The music's ref: settings.h kMusicVideo, kMusicNone, or its files, comma-separated (MusicTracks).
    std::wstring music = L"video";
    // In a package only, what each of the music's files is shown as once imported, in the order
    // `music` names them, "" for the file's own name; empty for none.
    std::vector<std::wstring> musicNames;
    float musicVolume = 1.0f;
    float musicCrossfade = kCrossfadeDefault;  // seconds a music file's loop crossfades over, 0 for a cut
    std::wstring material;  // what its components' plates are made of (<material>); empty for each component's own
    Greeting greeting;  // the theme's own; settings.ini's greeting overrides are applied by greeting.h, not Edited
    // The stack over the wallpaper, from the bottom up: the components, and the layers among them, each
    // where its `over` says, never lower than the layer before it.
    std::vector<Instance> components;
    std::vector<Layer> layers;
    // The wallpaper's value that says, where it is "off", that its plugin's layers stand under the components
    // until the person puts them elsewhere (plugin.h <layers replaces>).
    std::wstring layersReplace;

    const Instance *Find(const std::wstring &instanceId) const;
    const Layer *FindLayer(const std::wstring &layerId) const;
    // The ids of both in the order they are drawn in.
    std::vector<std::wstring> Stack() const;
};

// `newer` is set when the file is refused only because its format is newer than 5, so the
// settings app can say that this theme needs a newer AnimeLogon.
bool Parse(std::string_view utf8, Form form, Theme *theme, std::wstring *error, bool *newer = nullptr);
// The theme as it is stored or packed: written afresh, so nothing unchecked survives. Sets are
// written in key order. The caller makes sure the theme is one Parse accepts; a theme with
// edits applied may not be (see Edited).
std::string Normalize(const Theme &theme);

bool IsInstanceId(const std::wstring &id);
// A material's name by its shape alone, whether this version has it or not.
bool IsMaterialName(const std::wstring &name);
// A setting id or an adjustment key, by shape alone: also a format 2 panel's own placements, which
// format 1's panels do not have (p<n>.width, .height, .rotate, .rotate-x,
// .rotate-y, .perspective, .plane, .reflection-plane and .delay; alc::IsPlacement).
bool IsSetKey(const std::wstring &key);
bool IsPackageWallpaperRef(const std::wstring &ref);  // wallpaper.mp4, .hdr.mp4, .png, .jpg, .webp, .jxr, .alscene, .alweb
// components/<name>.xml, or components/<name>.alcomp for a format 2 component; name
// [a-z0-9][a-z0-9_-]{0,31}.
bool IsPackageComponentRef(const std::wstring &ref);
bool IsPackageFormat2Ref(const std::wstring &ref);  // components/<name>.alcomp
bool IsPackageMusicRef(const std::wstring &ref);      // music.wav, .mp3, .m4a, .flac
// music/<name>.wav, .mp3, .m4a or .flac; name [a-z0-9][a-z0-9_-]{0,31}: one of several music files.
bool IsPackageTrackRef(const std::wstring &ref);
// The files a theme's music ref names, in order, in either form: none for "video" and "none".
std::vector<std::wstring> MusicTracks(const std::wstring &ref);
// greeting/<name>.wav, .mp3, .m4a or .flac; name [a-z0-9][a-z0-9_-]{0,31}.
bool IsPackageGreetingRef(const std::wstring &ref);
// layers/<name>.png; name [a-z0-9][a-z0-9_-]{0,31}.
bool IsPackageShapeRef(const std::wstring &ref);

// The files a package-form theme names: its wallpaper file, if it names one, then each
// component file once, then its music files, if it names any, then its greeting's sounds, then each
// layer's shape once. Built-in refs name no file.
std::vector<std::wstring> PackageFiles(const Theme &theme);
// Package form to installed form, for the importer. `wallpaperId` is what the wallpaper file
// was installed as; `componentIds` maps each component file to the id it was installed as;
// `musicIds` maps each music file to the library file it was kept as; `greetingIds` maps each
// greeting sound file to the library file it was kept as; `shapeIds` maps each shape's file to the
// library file it was kept as. Two sound files kept as the same library
// file become one track or sound, and their names are dropped: the library keeps them. Built-in refs
// are kept. Fails, leaving `theme` alone, when a file has no id.
bool ToInstalled(Theme *theme, const std::wstring &wallpaperId, const std::map<std::wstring, std::wstring> &componentIds,
                 std::wstring *error, const std::map<std::wstring, std::wstring> &musicIds = {},
                 const std::map<std::wstring, std::wstring> &greetingIds = {},
                 const std::map<std::wstring, std::wstring> &shapeIds = {});
// Installed form to package form, for export: the reverse, with `wallpaperFile` (one of the
// package wallpaper names), `componentFiles` mapping each component id to its file, and
// `musicFiles` mapping each music file's library id to its package file: music.<ext> when it is the
// only one, music/<name>.<ext> for each of several. The music's names, if any, are the caller's to
// set (musicNames). A greeting must be in package form already: the exporter writes it from what
// plays (greeting.h), not from theme.xml alone. `shapeFiles` maps each shape's library id to its package
// file.
bool ToPackage(Theme *theme, const std::wstring &wallpaperFile, const std::map<std::wstring, std::wstring> &componentFiles,
               std::wstring *error, const std::map<std::wstring, std::wstring> &musicFiles = {},
               const std::map<std::wstring, std::wstring> &shapeFiles = {});

// The theme with settings.ini's overrides for it applied, as the settings app shows and exports
// it: the wallpaper, fit, focal point and music replaced; instances hidden, shown, added (an override with a `ref`
// for an instance the theme does not have, after the theme's own, in id order) or given another
// component (whose sets then start empty); override values placed over the sets; the stack put in the
// overrides' `order` (settings.h): the instances it does not name after it, a layer it does not name
// directly over the topmost instance it names that the theme has under that layer, or at the bottom, and
// the layers then filling the places layers have in their own order, which nothing changes. A plugin's
// layers, which no order names yet, stand over every component, the person's additions among them, or under
// every one where the setting they replaced is off or the plugin has them start there; one that an update brought beside others an order names
// goes directly over the layer before it, so that it covers no component that one does not. With another
// wallpaper in place of the theme's own it has no layers, which were cut out of that one. Values are not checked against the components
// here (ResolveTheme does that), and the result may exceed kMaxSets: check it with Parse before
// exporting. A theme with a material has it among each instance's sets (skin::kThemeMaterial), which Normalize
// leaves out. Overrides that cannot apply, or instances past kMaxInstances, are reported in
// `problems` and left out.
Theme Edited(const Theme &theme, const ThemeOverrides &overrides, std::vector<std::wstring> *problems = nullptr);

// Gives a plugin's theme the layers of the picture its engine draws, `layers` by id from the bottom
// (wallpaper.h WallpaperInfo::pluginLayers), their names left to whoever shows them: theme.xml does not name
// them, and neither does Normalize, as they come and go with the plugin's versions. The first `behind` of
// them start under the theme's components, the others over them. `replaces` as Theme::layersReplace. One with
// the id of an instance of the theme is left out.
void TakePluginLayers(Theme *theme, const std::vector<std::wstring> &layers, size_t behind, const std::wstring &replaces);

// Where one item of a theme's stack, a component or a layer by its id, may be moved to: the places from
// `lowest` to `highest` in Theme::Stack(), its own among them. A component may go anywhere: under the
// lowest layer, between two, over the topmost. A layer may pass components but no other layer. False when
// the stack has no such item.
bool MoveRange(const Theme &theme, const std::wstring &id, size_t *lowest, size_t *highest);
// The stack with that item moved to place `to`, held to where it may go: the ids from the bottom up, all
// of them, which is the `order` that keeps it so (settings.h): Edited makes exactly this stack of it. Empty
// when the stack has no such item.
std::vector<std::wstring> Moved(const Theme &theme, const std::wstring &id, size_t to);

// The theme that comes with AnimeLogon: the built-in wallpaper, and the clock.
const Theme &Default();
std::string DefaultText();

}  // namespace animelogon::theme

namespace animelogon {

constexpr const wchar_t *kDefaultTheme = L"default";

// "default" or 16 lowercase hex digits: what `theme`, `screen.<monitor>` and the overrides'
// `theme.<id>.` may name.
bool IsThemeId(const std::wstring &id);
std::wstring NewThemeId();

std::wstring ThemesDir();
std::wstring ThemeDir(const std::wstring &id);
std::wstring ThemeFilePath(const std::wstring &id);  // theme.xml

// Whether `id` names a theme: "default", or an entry of themes\, loadable or not.
bool ThemeExists(const std::wstring &id);
// The theme `id` names: the built-in "default", or an entry of themes\ that is an
// administrators-only file (secure::IsTrusted) and parses in installed form.
bool LoadTheme(const std::wstring &id, theme::Theme *theme, std::wstring *why = nullptr);

struct ThemeEntry {
    std::wstring id, name, author;
    bool builtIn = false;
};
// The built-in theme first, then the entries of themes\ that load.
std::vector<ThemeEntry> ListThemes();

}  // namespace animelogon
