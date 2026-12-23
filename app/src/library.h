// What the settings app shows and changes, apart from the page that shows it: the installed
// themes, the theme open on its page, the person's edits to it, and the settings every theme
// shares. Edits are overrides in settings.ini (settings.h), so none of this needs elevation.
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "animelogon/components.h"
#include "animelogon/files.h"
#include "animelogon/greeting.h"
#include "animelogon/music.h"
#include "animelogon/plugin.h"
#include "animelogon/resolve.h"
#include "animelogon/rotation.h"
#include "animelogon/settings.h"
#include "animelogon/scenegraph.h"
#include "animelogon/skin.h"
#include "animelogon/theme.h"
#include "animelogon/wallhealth.h"
#include "animelogon/wallpaper.h"
#include "animelogon/websettings.h"

#include "json.h"

namespace app {

// Where the library reads and writes. DiskStores() reads the stores in %ProgramData%\AnimeLogon
// and rewrites settings.ini there; the tests give their own.
class Stores {
public:
    virtual ~Stores() = default;
    virtual const animelogon::ThemeStore &Store() const = 0;
    virtual std::vector<animelogon::ThemeEntry> Themes() const = 0;
    virtual std::vector<animelogon::WallpaperInfo> Wallpapers() const = 0;
    virtual std::vector<animelogon::ComponentEntry> Components() const = 0;
    virtual animelogon::Settings ReadSettings() const = 0;
    // ReadSettings, and whether settings.ini could be read: false, with `why`, when it is there but was
    // not read (settings.h SettingsFile::Unreadable), and the defaults stand in for what it holds.
    virtual bool TryReadSettings(animelogon::Settings *out, std::wstring *why) const {
        (void)why;
        *out = ReadSettings();
        return true;
    }
    // Rewrites settings.ini, which users may rewrite but not create.
    virtual bool WriteSettings(const std::wstring &text) const = 0;
    // What tells one theme.xml of a theme from a later one. An installed theme's never changes; a project's
    // does whenever the layers of its picture do (projects.h).
    virtual uint64_t ThemeStamp(const std::wstring &theme) const {
        (void)theme;
        return 0;
    }
    // Whether the theme's layers may pass one another: the picture they are of is being made, and follows.
    virtual bool LayersPass(const std::wstring &theme) const {
        (void)theme;
        return false;
    }
    // What tells one writing of settings.ini from another: its last write time and size. 0 when there
    // is none, or nothing to tell.
    virtual uint64_t SettingsStamp() const { return 0; }
    // Where the theme list has got to (rotation.ini), which only the logon screen writes.
    virtual animelogon::rotation::State ReadRotation() const { return {}; }
    // A sound file of the library (files.h).
    virtual bool LoadFile(const std::wstring &id, animelogon::files::File *out) const { return animelogon::files::LoadSound(id, out); }
    // A font file of the library, and every one it keeps (files.h).
    virtual bool LoadFont(const std::wstring &id, animelogon::files::File *out) const { return animelogon::files::LoadFont(id, out); }
    // A picture or a video the library keeps for a web wallpaper's page.
    virtual bool LoadMedia(const std::wstring &id, animelogon::files::File *out) const { return animelogon::files::LoadMedia(id, out); }
    // What the library says of a picture it keeps for a component's <picture> setting: its name and
    // size, its pixels unread (files.h LoadPictureInfo).
    virtual bool LoadPicture(const std::wstring &id, animelogon::files::File *out) const { return animelogon::files::LoadPictureInfo(id, out); }
    virtual std::vector<animelogon::files::File> Fonts() const { return animelogon::files::Fonts(); }
    // How each plugin's program last ended on the logon screen (plugin.h ReadRuns).
    virtual std::map<std::wstring, animelogon::plugin::Run> PluginRuns() const { return animelogon::plugin::ReadRuns(); }
    // How scenes and web wallpapers have fared on the logon screen (wallhealth.h Read).
    virtual std::map<std::wstring, animelogon::wallhealth::Entry> WallpaperHealth() const { return animelogon::wallhealth::Read(); }
};
const Stores &DiskStores();

// Two values a setting or adjustment may take, compared as the logon screen reads them:
// numbers by value, everything else ignoring case.
bool SameValue(const std::wstring &a, const std::wstring &b);

// `settings` with every <picture> setting of theme `themeId`'s components given no picture, as the
// person's own values: the theme as it is shared without its pictures. A theme's preview
// (themepreview.h) draws whatever picture a value names, so a preview of a theme shared without its
// pictures is drawn from these settings, and shows none either.
animelogon::Settings WithoutPictures(const animelogon::Settings &settings, const std::wstring &themeId,
                                     const animelogon::ThemeStore &store);

// The colours, shadows and shades chosen for the open theme's components from a wallpaper (render
// autocolor.h), by instance: under the theme's own wallpaper, which tells the values its theme.xml
// had chosen from those its author gave; under the wallpaper it has now; and under the one it is
// being given.
struct Rechosen {
    struct Picks {
        animelogon::skin::Values own, was, now;
    };
    std::map<std::wstring, Picks> instances;
};

class Library {
public:
    explicit Library(const Stores &stores);

    // Reads settings.ini and the stores again. The open theme stays open while it is installed.
    void Reload();

    const animelogon::Settings &settings() const { return set_; }
    const std::vector<animelogon::ThemeEntry> &themes() const { return themes_; }
    // The same in the order the person arranged them in (settings.h `theme_order`), which is the one the
    // page is given them in; those they never placed come last, as they are in themes().
    std::vector<const animelogon::ThemeEntry *> Arranged() const;
    const std::vector<animelogon::WallpaperInfo> &wallpapers() const { return wallpapers_; }
    const std::vector<animelogon::ComponentEntry> &components() const { return components_; }
    const Stores &stores() const { return stores_; }

    const animelogon::ThemeEntry *Entry(const std::wstring &id) const;
    // The theme the logon screen shows: the one the theme list has got to while it moves, else
    // `theme`; the built-in one when that is not installed.
    std::wstring Current() const;
    const animelogon::rotation::State &rotation() const { return rotation_; }
    // The theme as installed, and as shown: with settings.ini's overrides applied.
    // A plugin's with the layers of its picture as installed (theme.h TakePluginLayers).
    animelogon::theme::Theme Own(const std::wstring &id) const;
    animelogon::theme::Theme Edited(const std::wstring &id) const;
    // The plugin a theme is bound to: the id of the plugin its theme.xml names as its wallpaper, or
    // empty. Each plugin has exactly one theme, made when it is installed: that theme keeps the
    // plugin as its wallpaper, is not copied or exported, no other theme takes the plugin, and
    // deleting the theme uninstalls the plugin (OnlyUsedBy).
    std::wstring PluginOf(const std::wstring &id) const;
    // Whether `ref` names an installed plugin.
    bool IsPlugin(const std::wstring &ref) const;
    // Takes the plugins no longer installed off the list of those turned off (settings.h
    // `disabled_plugins`). True when it changed, and settings.ini is to be saved.
    bool DropRemovedPlugins();
    // How many overrides settings.ini holds for the theme.
    int Modifications(const std::wstring &id) const;
    // Changes whenever anything a picture of the theme depends on changes.
    unsigned Revision(const std::wstring &id) const;
    bool LoadSkin(const std::wstring &component, animelogon::skin::Skin *out) const;
    // The theme's scene wallpaper as the library stores it; false for anything else, and for a scene
    // in the first format, which has no settings any more.
    bool LoadScene(const std::wstring &theme, animelogon::scenegraph::Document *out) const;
    // The theme's plugin wallpaper (plugin.h): its manifest as installed, and its wallpaper. False
    // for anything else. Only shown and checked against here; whatever starts the plugin's program
    // checks the whole plugin again.
    bool LoadPlugin(const std::wstring &theme, animelogon::plugin::Manifest *out, animelogon::WallpaperInfo *info = nullptr) const;
    // The theme's web wallpaper (wallpaper.h): its settings.xml as installed, and its wallpaper. False
    // for anything else.
    bool LoadWeb(const std::wstring &theme, animelogon::websettings::Document *out, animelogon::WallpaperInfo *info = nullptr) const;

    // Writes settings.ini. False when it did not. When it could not be written, the edits stay in memory.
    // It is refused (refusal()), and what changed since settings.ini was last read or written goes back
    // -- the edits on the open theme can no longer be undone or redone -- when the file was not read
    // (TryReadSettings), so that what is held here is not what it holds, or when it would grow past
    // kMaxSettingsBytes, which nothing would read.
    bool Save();
    enum class Refusal { None, Unreadable, TooLarge };
    // Why the last Save was refused; None after one that was not.
    Refusal refusal() const { return refusal_; }
    // Whether settings.ini was read when it was last read: false while what is held here stands in for
    // a file that could not be -- what it held when last read or written here, or, when it never was,
    // the defaults.
    bool settingsRead() const { return read_; }
    // Whether settings.ini has been written since it was last read or written here: by another
    // window, the icon in the notification area, the installer, or by hand.
    bool SettingsChanged() const;
    // Reads settings.ini again, and nothing else: what other programs saved while this one waited
    // (for a prompt to be answered), before it edits and saves. Edits not saved are lost.
    void RereadSettings();
    // Gives theme `to` what settings.ini alone keeps of `from`, overrides of another theme, that
    // Edited does not write into a theme.xml: the person's greeting choices (the copy keeps the theme's
    // own <greeting>), and the wallpaper's values and whether it takes clicks.
    // For a copy of a theme made with its edits (Edited): the rest of them are part of the copy. True
    // when anything was given, and settings.ini is to be saved.
    bool CarrySettingsOnly(const animelogon::ThemeOverrides &from, const std::wstring &to);

    // --- the library -----------------------------------------------------------------------
    // Puts theme `id` on the logon screen. In per-monitor mode, `monitor` names one display,
    // or is "all"; otherwise it is ignored. The theme becomes the first of the recent ones. A theme
    // the theme list does not hold stops the list moving; one it holds, it goes on from.
    bool Apply(const std::wstring &id, const std::wstring &monitor);
    // What the icon in the notification area offers: the installed themes among the recent ones,
    // at most `count`, those on the logon screen first and always; otherwise newest first.
    std::vector<std::wstring> Recent(size_t count) const;
    // After a theme is removed: drops its overrides and whatever pointed at it.
    void Forget(const std::wstring &id);
    // After a theme is installed again under a new id: its overrides and references follow it.
    void Move(const std::wstring &from, const std::wstring &to);
    // The imported wallpapers and components no theme but `id` uses. A plugin among those wallpapers
    // takes with it the components it brought to the library that no other theme uses.
    void OnlyUsedBy(const std::wstring &id, std::vector<std::wstring> *wallpapers,
                    std::vector<std::wstring> *components) const;
    // The components plugin `plugin` brought to the library that no theme uses: what goes with a
    // plugin removed without a theme.
    std::vector<std::wstring> PluginComponentsUnused(const std::wstring &plugin) const;
    // For each library file (files.h) a component value names, the installed themes that name it as
    // they are shown: with the theme's own value or the user's, in the order of the theme list.
    std::map<std::wstring, std::vector<std::wstring>> FileUsers() const;
    // After a font file is removed: every component value that showed it shows the default font
    // instead (the empty value), as the user's value. Returns how many themes changed; on the open
    // theme it is a step to undo.
    int ForgetFont(const std::wstring &id);
    // The pictures (files.h, by library id) theme `id`'s components' <picture> settings name, as the
    // theme is shown, hidden instances too: each once, in the order of the instances. The value that
    // `exceptInstance` gives its setting `exceptKey` is left out: the one a new picture is chosen for.
    std::vector<std::wstring> PicturesOf(const std::wstring &id, const std::wstring &exceptInstance = L"",
                                         const std::wstring &exceptKey = L"") const;
    // Whether picture `picture` may be chosen for setting `key` of the open theme's `instance`. A theme
    // shows at most package::kMaxPictures different pictures, as many as a theme package carries; the
    // same picture in several places counts once.
    bool RoomForPicture(const std::wstring &instance, const std::wstring &key, const std::wstring &picture) const;
    // How many of the pictures theme `id` names the library has: those an export with its pictures
    // carries (exporter.h).
    size_t PicturesKept(const std::wstring &id) const;
    // Every library file id (files.h) a theme or settings.ini names, as the elevated side's tidying
    // counts them (store.h RemoveUnnamedFiles): each installed theme's component values as it is
    // shown, its music and its own greeting's sounds, and every value settings.ini holds for any theme, installed or not, its
    // wallpaper's, greeting sounds and music included; and the shapes of each theme's layers.
    std::set<std::wstring> NamedFiles() const;

    // --- the theme open on its page ----------------------------------------------------------
    bool Open(const std::wstring &id);
    void Close();
    const std::wstring &open() const { return open_; }
    // A theme's pictures changed without the theme changing (the lock screen drew its still,
    // pictures.h Drawn): its revision moves on, so that the page fetches them again.
    void Redraw(const std::wstring &id) { Touched(id); }

    // Each edit changes the open theme's overrides, or returns false and changes nothing.
    // Edits passing the same nonzero `gesture` one after another are one step to undo.
    //
    // A value the theme already gives is not kept as an override; a setting's new value also
    // brings back what was adjusted by hand on the attributes it feeds.
    bool SetValue(const std::wstring &instance, const std::wstring &key, const std::wstring &value, int gesture = 0);
    bool ClearValues(const std::wstring &instance, const std::vector<std::wstring> &keys, int gesture = 0);
    bool SetVisible(const std::wstring &instance, bool visible);
    // Adds an instance of `component`, drawn over all the others and the theme's layers, or at place `to`
    // of the stack it is then in, as MoveTo counts and holds it; returns its id, or empty when the theme
    // has no room.
    std::wstring AddInstance(const std::wstring &component, std::optional<size_t> to = std::nullopt);
    // The open theme's plugin's parts (plugin.h Instance): adds the next instance of part `part`,
    // returning its id (empty when the part holds as many as it may), or removes an instance the
    // person added, with everything kept for it. Each a step to undo.
    std::wstring AddPart(const std::wstring &part);
    bool RemovePart(const std::wstring &instance);
    // The same on any installed theme, from the component library: a step to undo only when it
    // is the open theme. settings.ini is not saved here.
    std::wstring AddInstanceTo(const std::wstring &theme, const std::wstring &component, std::optional<size_t> to = std::nullopt);

    // --- the component library ----------------------------------------------------------------
    // Remembers an imported component as installed on its own (settings.h `standalone_components`),
    // so that deleting a theme never takes it. True when the list changed and is to be saved.
    bool MarkStandalone(const std::wstring &component);
    // Takes a removed component off that list. True when it changed.
    bool ForgetComponent(const std::wstring &component);
    bool IsStandalone(const std::wstring &component) const;
    // The installed themes that show `component`, as shown (Edited), in the theme list's order.
    std::vector<std::wstring> ComponentUsers(const std::wstring &component) const;
    // The theme an imported component came with: the first installed theme whose theme.xml names it,
    // unless the person installed it on their own. Empty for a built-in one and for one on its own.
    std::wstring BroughtBy(const std::wstring &component) const;
    // Whether an installed plugin brought it to the library, or the theme it came with is a plugin's.
    bool CameWithPlugin(const std::wstring &component) const;
    // Only instances that were added can be removed; the theme's own can be hidden.
    bool RemoveInstance(const std::wstring &instance);
    // Moves one item of the open theme's stack, a component or a layer by its id, to place `to` of it,
    // counted from the bottom and held to where the item may go (theme.h MoveRange, Moved), which
    // ThemeOverrides::order keeps (settings.h). False, and
    // nothing changes, when there is no such item or it is there already.
    bool MoveTo(const std::wstring &item, size_t to);
    // An item of a theme's stack (theme.h Theme::Stack), and where it may go: the places from `lowest` to
    // `highest`, and where one step takes it, which passes the next item that is drawn there and any hidden
    // ones on the way, or goes to that end where none is; its own place where it can go no further.
    struct StackItem {
        std::wstring id;
        bool layer = false;
        size_t lowest = 0, highest = 0, backward = 0, forward = 0;
    };
    std::vector<StackItem> StackOf(const animelogon::theme::Theme &edited) const;
    // Gives each theme of `targets` the open theme's components as they are now: the same
    // components, shown or hidden alike, with the same values, drawn in the same order. A target keeps its wallpaper, its fit
    // and focal point, its brightness and blur and its wake transition; the components and adjustments it had are replaced. The targets do
    // not follow later edits, and this is no step to undo on the open theme's page. Returns how
    // many themes changed, or -1, changing nothing, when settings.ini would grow past
    // kMaxSettingsBytes.
    int CopyComponents(const std::vector<std::wstring> &targets);
    // Another wallpaper starts with its focal point in the middle, or the theme's own on the theme's
    // own wallpaper: a focal point is a point of one picture. With `rechosen`, in the same step, the
    // values chosen for the wallpaper it had that the person has not changed become those chosen for
    // the new one; a value the person set stays, and so does one the theme's author gave it.
    bool SetWallpaper(const std::wstring &ref, const Rechosen *rechosen = nullptr);
    bool SetFit(animelogon::Scaling fit);
    // The point of the open theme's wallpaper that fill keeps in view (settings.h Focus), in
    // thousandths. Edits passing the same `gesture` are one step to undo.
    bool SetFocus(animelogon::Focus focus, int gesture);
    // How the open theme gives way to the sign-in screen when woken, and over how long.
    bool SetWake(animelogon::WakeStyle style);
    bool SetWakeSeconds(float seconds, int gesture);
    // How bright the open theme's wallpaper is drawn, kBrightnessMin to 1.
    bool SetBrightness(float brightness, int gesture);
    // How much the open theme's wallpaper is blurred, 0 to kBlurMax (a percentage of the height).
    bool SetBlur(float blur, int gesture);
    // How the open theme's video wallpaper goes back to its start: a crossfade of 0 (a cut) to
    // kCrossfadeMax seconds, in tenths.
    bool SetCrossfade(float seconds, int gesture);
    // What the open theme's components' plates are made of where a component's own is not set: a material
    // that a theme can have (material::ForThemes), or empty for each component's own.
    bool SetMaterial(const std::wstring &material);
    // Whether the open theme's web wallpaper takes clicks on the logon screen
    // (theme.<id>.wallpaper_interactive): kept only while on, off being what every theme starts with.
    bool SetInteractive(bool on);
    // The still the open theme's web wallpaper shows where it does not run (theme.<id>.still): a
    // library file the person chose from the preview, or, empty, the page's own first frame again.
    bool SetStill(const std::wstring &fileId);
    // The same for theme `id`, open or not, as one more edit of whatever step is being made: a web
    // wallpaper imported with clicks allowed.
    void MakeInteractive(const std::wstring &id);
    // The open theme's greeting (greeting.h): on or off, its volume (0 to 1) and its sounds, each kept
    // as an override only where it differs from what the theme's scene suggests. Adding a sound to a
    // greeting that is off with none turns it on, in the same step.
    bool SetGreeting(bool on);
    bool SetGreetingVolume(float volume, int gesture);
    bool SetGreetingSounds(const std::vector<std::wstring> &refs);
    bool AddGreetingSound(const std::wstring &ref);
    // Puts back what the theme's scene suggests.
    bool ResetGreeting();
    // Theme `id`'s greeting as it is now, with the library's files.
    animelogon::greeting::Greeting Greeting(const std::wstring &id) const;
    // The open theme's background music (music.h): "video" for its wallpaper's sound track, "none",
    // or library file ids (settings.h IsMusicRef), and its volume (0 to 1), each kept as an override
    // only where it differs from what the theme itself gives. Each file must be in the library.
    bool SetMusic(const std::wstring &ref);
    // `files` added to the music files the open theme plays, after them, each once, up to
    // kMusicTracksMax; in place of its wallpaper's sound track or none.
    bool AddMusic(const std::vector<std::wstring> &files);
    bool SetMusicVolume(float volume, int gesture);
    // How a music file goes back to its start, or into the next: a crossfade of 0 (a cut) to
    // kCrossfadeMax seconds.
    bool SetMusicCrossfade(float seconds, int gesture);
    // Puts back what the theme itself gives: the music, its volume and its crossfade.
    bool ResetMusic();
    // Theme `id`'s background music as it is now, with the library's files.
    animelogon::music::Music Music(const std::wstring &id) const;
    bool Reset();
    bool Undo();
    bool Redo();
    // Puts back what the edits of a gesture did, when they were the last: there is then no step of it, and what
    // could be redone before it still can. False when it did nothing.
    bool Cancel(int gesture);
    bool CanUndo() const { return !undo_.empty(); }
    bool CanRedo() const { return !redo_.empty(); }

    // --- what every theme shares ---------------------------------------------------------------
    // `key` as the page names it (clock.hours, audio.volume, screen.<monitor>, rotation.on ...).
    // Switching the theme list off leaves the theme it had got to on the logon screen.
    bool SetGlobal(const std::wstring &key, const std::wstring &value);

    // --- for the page ----------------------------------------------------------------------
    // The library: the shared settings, the themes, the wallpapers and the components.
    void WriteLibrary(json::Writer &w) const;
    // The open theme in detail, or null.
    void WriteOpen(json::Writer &w) const;
    // A scene's settings as the theme page shows them, with `values` the person's: `settings`, each in the window's
    // language, with its value, whether it was changed, and whether it is shown.
    void WriteSceneSettings(json::Writer &w, const animelogon::scenegraph::Document &doc, const animelogon::scenegraph::Values &values) const;
    // A wallpaper's name as the page shows it, in the window's language: a plugin's as its plugin.xml
    // gives it.
    std::wstring WallpaperName(const std::wstring &ref) const;
    // The file of video wallpaper `ref` that the page itself plays, as its name in that wallpaper's folder, which the
    // page is served for this (host_page.cpp): its video.mp4, or an HDR video's SDR copy, fallback.mp4, which is all
    // of one that a browser plays. Empty for what the page shows as a picture: a wallpaper that is no video, and an
    // HDR video this machine has made no copy of.
    std::wstring PageVideo(const std::wstring &ref) const;

private:
    animelogon::ThemeOverrides &Overrides();  // the open theme's
    void Used(const std::wstring &id);        // first among the recent themes
    std::vector<std::wstring> InUse() const;  // the themes the logon screen shows
    void Step(int gesture);
    void Tidy();
    void Tidy(const std::wstring &id);  // drops the theme's overrides that are left empty
    // Keeps `o.order` (for theme `id`) to the instances there are, all of them, or drops it where it is
    // the order they would be drawn in without it.
    void TidyOrder(const std::wstring &id, animelogon::ThemeOverrides *o) const;
    // The order (ThemeOverrides::order) that has `item` of theme `id` at place `to` of its stack, as MoveTo
    // moves it. Empty when it has no such item.
    std::vector<std::wstring> OrderWith(const std::wstring &id, const std::wstring &item, size_t to) const;
    void Touched(const std::wstring &id);
    // The overrides that give theme `target` the instances `from`, another theme's as edited, and the material of
    // that theme's plates, keeping the rest of its own.
    animelogon::ThemeOverrides ComponentsFor(const std::wstring &target,
                                             const std::vector<animelogon::theme::Instance> &from) const;
    std::wstring InstanceLabel(const animelogon::theme::Theme &edited, const animelogon::theme::Instance &i) const;
    std::wstring WallpaperMeta(const std::wstring &ref) const;
    const animelogon::WallpaperInfo *Wallpaper(const std::wstring &id) const;
    // What theme `t` names, in theme.xml and in its overrides: wallpapers into `w`, components into
    // `c`, and into `brought` (optional) the components its theme.xml names, which came with it.
    void NamedBy(const std::wstring &t, std::set<std::wstring> *w, std::set<std::wstring> *c,
                 std::set<std::wstring> *brought = nullptr) const;
    // The installed components plugin `plugin` brought to the library: the PluginComponentId of each
    // components/<name>.alcomp its installed plugin.xml lists (plugin.h).
    std::vector<std::wstring> PluginBrought(const std::wstring &plugin) const;

    const Stores &stores_;
    animelogon::Settings set_;
    // settings.ini as it was last read or written here, what a refused Save puts back; whether it was
    // read; its SettingsStamp then; why the last Save was refused.
    animelogon::Settings kept_;
    bool read_ = true;
    uint64_t stamp_ = 0;
    Refusal refusal_ = Refusal::None;
    animelogon::rotation::State rotation_;
    std::vector<animelogon::ThemeEntry> themes_;
    std::vector<animelogon::WallpaperInfo> wallpapers_;
    std::vector<animelogon::ComponentEntry> components_;
    // Read from the stores once per Reload.
    mutable std::map<std::wstring, std::pair<uint64_t, animelogon::theme::Theme>> owns_;  // with its ThemeStamp
    mutable std::map<std::wstring, animelogon::skin::Skin> skins_;
    // Revision: the version of the last change to a theme, or to what every theme shares.
    unsigned version_ = 0, sharedVersion_ = 0;
    std::map<std::wstring, unsigned> revisions_;

    std::wstring open_;
    std::vector<animelogon::ThemeOverrides> undo_, redo_;
    std::vector<animelogon::ThemeOverrides> dropped_;  // what could be redone before the last step
    int gesture_ = 0;
};

// The pictures for <picture> settings this window took out of the library (one that no theme or
// settings.ini names any more after an edit goes at once), as the library kept them, so that undoing
// the edit can put them back. At most kMaxKept, the oldest let go first.
class PictureBin {
public:
    static constexpr size_t kMaxKept = 16;
    // Reads picture `id` as the library keeps it (files::LoadPictureInfo, its bitmap checked again and
    // its bytes what its id says); false when it cannot.
    bool Keep(const std::wstring &id);
    bool Has(const std::wstring &id) const;
    // Stages it in `dir` as `--commit-file <dir> picture` takes it (config/src/store.h): picture.bmp
    // and file.ini. False when it is not kept here or cannot be written.
    bool Stage(const std::wstring &id, const std::wstring &dir) const;
    void Drop(const std::wstring &id);

private:
    struct Kept {
        std::wstring id;
        std::vector<uint8_t> bitmap;
        animelogon::files::File info;
    };
    std::vector<Kept> kept_;  // oldest first
};

// What an edit that took the library's names from `before` to `after` (Library::NamedFiles) asks of
// it: `remove`, the files no longer named that the library keeps as pictures for <picture>
// settings (`picture`); `restore`, those named again that it no longer keeps but `bin` does.
struct PictureMoves {
    std::vector<std::wstring> remove, restore;
};
PictureMoves PicturesMoved(const std::set<std::wstring> &before, const std::set<std::wstring> &after,
                           const std::function<bool(const std::wstring &)> &picture, const PictureBin &bin);

}  // namespace app
