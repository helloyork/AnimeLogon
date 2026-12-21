// The Steam Workshop items a person subscribes to, as the library shows them: each item's folder
// holds one package (workshop_item.h), which the person installs like any package of its kind, with
// one administrator's approval for as many items as they chose. Nothing here talks to Steam: what
// Steam says comes in as the helper's answers (steam_client.h), and without Steam the items are
// found from the folders Steam downloaded them to (steam_library.h).
//
// What was installed from which item, and what the person published as which, is kept per person in
// workshop.ini (RecordsPath): the settings app's own file, not a public format.
#pragma once

#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "animelogon/package.h"

#include "json.h"
#include "rating.h"
#include "staging.h"
#include "workshop_item.h"

namespace app::steam_workshop {

using workshop_item::Kind;

// --- workshop.ini --------------------------------------------------------------------------------

// What was installed from an item: the theme or component it became, by its id in the library,
// Steam's time of the item's last update when it was installed (0 when Steam was not there to say),
// the time the package's file was last written then (for telling a newer download apart without
// Steam), and the item's title.
struct Record {
    std::wstring id;
    std::wstring title;
    long long updated = 0;
    long long file = 0;
    Kind kind = Kind::Theme;
};
// What the person published as an item: the theme or component of theirs it was made from, so that
// publishing that again updates the item instead of making another.
struct Published {
    std::wstring id;
    long long time = 0;  // when it was last published from this computer
    Kind kind = Kind::Theme;
};
struct Records {
    std::map<std::wstring, Record> installed;     // by item id
    std::map<std::wstring, Published> published;  // by item id
    // The item that the theme or component `id` was published as, the latest when there are several,
    // or empty.
    std::wstring ItemOf(Kind kind, const std::wstring &id) const;
    // The theme or component `from` is `to` from now on: installed again under another id, as a theme
    // is when its name or credit changes. False when no item was about it.
    bool Move(Kind kind, const std::wstring &from, const std::wstring &to);
};

// %LOCALAPPDATA%\AnimeLogon\workshop.ini, or the sandbox's own (paths.h).
std::wstring RecordsPath();
// One [installed <item id>] section per item installed, with theme or component (the id in the
// library), updated, file and title; and one [published <item id>] per item published, with theme or
// component, and time. Sections and keys it does not know are passed over; an item without a
// well-formed theme or component id is left out.
Records ParseRecords(std::wstring_view text);
std::wstring FormatRecords(const Records &records);
Records LoadRecords(const std::wstring &path);
// Replaces the file whole. False when it could not be written.
bool SaveRecords(const std::wstring &path, const Records &records);

// --- an item's folder ----------------------------------------------------------------------------

enum class Contents {
    Ok,           // a workshop.json, and the package of the kind it says, a plain file
    Missing,      // the folder is not there (not downloaded, or removed by Steam)
    Undescribed,  // no workshop.json in it, or one that cannot be read
    Newer,        // its workshop.json is for a later AnimeLogon
    None,         // no package of the kind workshop.json says
    NotPlain,     // the package is a link or not a file
};

struct Folder {
    Contents contents = Contents::Missing;
    workshop_item::Description item;  // what workshop.json says, when Ok, None or NotPlain
    std::wstring preview;             // the preview picture's full path, when it names one that is there
    std::wstring package;             // the package's full path, when Ok
    long long time = 0;               // when it was last written, seconds since 1970 (UTC)
    unsigned long long size = 0;
};

// Looks into an item's folder for an item's files, by the names they have there; any others are
// passed over.
Folder Inspect(const std::wstring &dir);

// The page's key for what is wrong with a folder of a `kind` item that is not Ok (res/locales).
const char *ProblemKey(Contents contents, Kind kind = Kind::Theme);

// --- the items -----------------------------------------------------------------------------------

struct Item {
    std::wstring id;
    std::wstring title;          // empty when Steam's servers did not say
    std::wstring preview;        // the main preview's URL on Steam's servers, or empty
    std::wstring folder;         // where its files are on this computer, or empty
    bool subscribed = false;
    bool installed = false;      // its files are on this computer
    bool needsUpdate = false;    // Steam has a newer version than the files on this computer
    bool downloading = false;    // Steam is downloading it, or is to
    long long timeUpdated = 0;   // Steam's time of its last update; 0 when unknown
    unsigned long long sizeOnDisk = 0;
    std::vector<std::wstring> tags;  // empty when Steam's servers did not say
    std::vector<std::wstring> descriptors;
    std::wstring rating;         // its age rating as the helper decides it, or empty when unknown
};
// What an item is: by its folder when that says, otherwise by its tags, and a theme when neither does.
Kind KindOf(const Item &item, const Folder &folder);

// The items of a `subscribed` answer (steam/PROTOCOL.md).
std::vector<Item> FromSubscribed(const json::Value &answer);

// Without Steam: an item for each folder named by an item id in these Workshop content folders
// (steam_library::WorkshopContent). Steam removes an unsubscribed item's folder, so each is taken
// as subscribed; what Steam's servers would say about it is unknown.
std::vector<Item> FromFolders(const std::vector<std::wstring> &contentDirs);

enum class State {
    Downloading,    // being downloaded, as a new item or as an update of an installed one
    NotDownloaded,  // subscribed, with no files on this computer and no download under way
    Unreadable,     // its folder is not an item's (Folder::contents says why)
    NotInstalled,   // ready to install
    Installed,
    Update,         // installed, and a newer version is on this computer, ready to install
    Unsubscribed,   // installed, and no longer subscribed to: the theme stays until it is deleted
};
const wchar_t *NameOf(State state);

// What the library says about an item: `record` is what workshop.ini has for it (or null), and
// `stillThere` whether that record's theme or component is still in the library.
State StateOf(const Item &item, const Folder &folder, const Record *record, bool stillThere);

// Whether an item in `state` can be installed now, as a new theme or over its installed one.
inline bool Installable(State state) { return state == State::NotInstalled || state == State::Update; }

// --- replacing a theme with its update -------------------------------------------------------------

// The SHA-256 the elevated helper computes for the wallpaper staged in `dir` (store.cpp): of
// image.bmp (an HDR still's image.dds), or of video.mp4 then audio.wav. Empty when it is neither (a scene) or cannot be read.
// The helper installs a package's wallpaper as an installed one with the same SHA-256 rather than
// as a new one, so an update can only take the old wallpaper away when this differs from it.
std::wstring StagedWallpaperHash(const std::wstring &dir);

// The component as the elevated helper compares it with installed ones: parsed and written again
// (skin::Normalize). Empty when the file cannot be read or parsed.
std::string NormalizedComponent(const std::wstring &file);
// An installed component as the elevated helper compares it: format 1's normalised text, or a
// format 2 component's key (components.h Format2Key). Empty when it cannot be read.
std::string InstalledComponentKey(const std::wstring &id);

// What packages staged for --commit-package would use again of what is installed: wallpapers by
// SHA-256 and components by their normalised text or format 2 key, as store.cpp's CommitPackage
// finds them.
// `...Known` is false when a staged one could not be looked at: then any installed one might be.
struct Reuse {
    std::set<std::wstring> wallpapers;
    std::set<std::string> components;
    bool wallpapersKnown = true, componentsKnown = true;
    bool MayRemoveWallpaper(const std::wstring &sha256) const {
        return wallpapersKnown && !sha256.empty() && !wallpapers.count(sha256);
    }
    bool MayRemoveComponent(const std::string &text) const {
        return componentsKnown && !text.empty() && !components.count(text);
    }
};
Reuse StagedReuse(const std::vector<std::wstring> &dirs);

// --- publishing ------------------------------------------------------------------------------------

// One of the Workshop's age ratings (steam/src/rating.h), as it is written.
bool IsRating(std::wstring_view name);

// The two questions an author answers about what an item shows, mildest answer first, and the age
// rating and content descriptors that follow from the answers. The author does not choose the rating
// itself, so that the same content is rated the same whoever publishes it.
enum class Sexual { None, Suggestive, Nudity, Explicit };
enum class Violence { None, Mild, Severe };
struct Rated {
    std::wstring rating;                    // one of the Workshop's
    std::vector<std::wstring> descriptors;  // by the helper's names (steam/PROTOCOL.md)
};
Rated RatingFor(Sexual sexual, Violence violence);

// A theme's genre, as its author chooses one when publishing.
inline constexpr const wchar_t *kGenres[] = {
    L"Abstract",  L"Animals", L"Anime", L"Cartoon",   L"Cyberpunk", L"Fantasy", L"Film and television",
    L"Game",      L"Landscape", L"Minimal", L"Music", L"People",    L"Pixel art", L"Relaxing",
    L"Retro",     L"Science fiction", L"Sports", L"Technology", L"Vehicles", L"Other"};
bool IsGenre(std::wstring_view name);

// What a theme is, for the tags it is published with. Only the genre and the rating come from the
// author; the rest is read from the theme and its package.
enum class Wallpaper { None, Picture, Video, Web, Scene };
struct ThemeFacts {
    Wallpaper wallpaper = Wallpaper::None;
    int width = 0, height = 0;      // a picture's or video's size in pixels; a scene's still's, which has its stage's shape
    bool sound = false;             // it plays sound on the logon screen: its wallpaper's, or music
    bool greeting = false;          // it brings a greeting
    bool components = false;        // it shows at least one component
    bool customComponents = false;  // the package carries components of its own (CarriesOwnComponents)
    bool customizable = false;      // its web wallpaper or scene has settings
    std::wstring genre;             // one of kGenres
    std::wstring rating;            // as RatingFor gave it
};
// Every tag of steam/tags.json the theme has, in the list's order. A genre or rating that is not one
// of the Workshop's is left out.
std::vector<std::wstring> TagsFor(const ThemeFacts &facts);

// The same for a component, by its category (components.h kComponentCategories, or anything else for
// none) and its rating.
std::vector<std::wstring> ComponentTagsFor(const std::wstring &category, const std::wstring &rating);

// Whether an .altheme made of `items` carries components of its own (components/<name>.xml or
// .alcomp), rather than using only the built-in ones, which theme.xml names by id.
bool CarriesOwnComponents(const std::vector<animelogon::package::Item> &items);

// Why a theme or component cannot be published, or None: the Workshop takes what its author made.
enum class Refusal {
    None,
    BuiltIn,     // it came with AnimeLogon
    Plugin,      // a plug-in draws the theme, which no item carries, or brought the component
    Scene,       // its wallpaper is a scene and the importer takes none (staging.h kTakesScenes), so nobody could install it
    Subscribed,  // it was installed from someone's Workshop item
    Credited,    // its <credit> names the Workshop item its wallpaper comes from, as Wallpaper Engine's do
    Brought,     // the component came inside a theme, not on its own
    OldFormat,   // the component is format 1, which has no package of its own
};
struct ThemeSource {
    std::wstring id;        // the theme's, in the library
    bool builtIn = false;
    bool plugin = false;
    bool scene = false;
    std::wstring workshop;  // theme::Credit::workshop
};
Refusal RefusalFor(const ThemeSource &theme, const Records &records, bool takesScenes = staging::kTakesScenes);
struct ComponentSource {
    std::wstring id;       // the component's, in the library
    bool builtIn = false;
    bool plugin = false;
    bool brought = false;  // by a theme
    bool format2 = false;
};
Refusal RefusalFor(const ComponentSource &component, const Records &records);

}  // namespace app::steam_workshop
