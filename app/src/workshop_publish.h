// Publishing a theme or component to the Steam Workshop, up to what Steam is given: the answers of the publish
// dialog, checked again here, what it says about itself for its tags, and the folder an item is
// uploaded from (steam/WORKSHOP.md). Nothing here talks to Steam; host_publish.cpp does.
#pragma once

#include <atomic>
#include <string>
#include <vector>

#include "animelogon/resolve.h"
#include "animelogon/settings.h"

#include "builtthemes.h"
#include "json.h"
#include "projectbuild.h"
#include "steam_workshop.h"
#include "workshop_item.h"

namespace app::workshop_publish {

// The preview picture an item gets: the theme's lock screen drawn for it, a picture of the author's, or
// with an update, the one it has.
enum class Preview { Drawn, Own, Kept };

// What the author said in the publish dialog.
struct Form {
    steam_workshop::Kind kind = steam_workshop::Kind::Theme;
    std::wstring item;  // the item of theirs to update, or empty for a new one
    std::wstring title;
    std::wstring description;
    std::wstring changeNote;  // of an update; empty for none
    std::wstring visibility;  // by the helper's names (steam/PROTOCOL.md)
    std::wstring genre;       // one of steam_workshop::kGenres; a component has none
    bool rated = true;        // the two questions were answered; otherwise the item keeps its age rating
    steam_workshop::Sexual sexual = steam_workshop::Sexual::None;
    steam_workshop::Violence violence = steam_workshop::Violence::None;
    Preview preview = Preview::Drawn;
    bool pictures = false;    // the pictures the person chose for its components go with it
};

// Whether `item` was published on this computer from the project while it was in `folder` (builtthemes::RealFolder): as
// itself, or as a theme built from it there. The project's folder says which item it is too, but it may come from somebody
// else, with the id of a project of the person's, and anybody can look up an item's id.
bool PublishedFrom(const project::Info &project, const std::wstring &folder, const std::wstring &item, const steam_workshop::Records &records,
                   const builtthemes::Record &built);
// The item the project is published as again; or with `copied` one the person is asked about: that its folder names, as
// the folder of a copy names the first one's, or one published from a project of its id in another folder. Empty when
// there is neither.
struct ProjectItem {
    std::wstring item;
    bool copied = false;
};
ProjectItem ItemOfProject(const project::Info &project, const std::wstring &folder, const steam_workshop::Records &records, const builtthemes::Record &built);

// The project in `folder` was built as `theme`, in place of `replaced` where that is not empty: the items of both are the
// new theme's. False when there were none.
bool MoveItems(const std::wstring &project, const std::wstring &folder, const std::wstring &replaced, const std::wstring &theme,
               const builtthemes::Record &built, steam_workshop::Records *records);

// Reads the dialog's answers from the page's message. False when one is missing or not one the
// Workshop takes, or when the author did not say that they may share what the theme holds (`rights`).
bool ParseForm(const json::Value &m, Form *out, steam_workshop::Kind kind = steam_workshop::Kind::Theme);
// The same for an item of the author's that keeps its files (`item` says which): nothing is said about
// rights, its preview is not drawn, and it is rated again only when the author said so (`rerate`).
bool ParseDetails(const json::Value &m, Form *out, steam_workshop::Kind kind = steam_workshop::Kind::Theme);
// An item's `tags` with the genre, and the age rating when it is rated again, of the form. The others
// say what is in its files, and stay.
std::vector<std::wstring> Retagged(const std::vector<std::wstring> &tags, const Form &form);

// What theme `id` says about itself, as `settings` has it: everything TagsFor needs but the genre, the
// rating and whether the package carries components of its own.
steam_workshop::ThemeFacts FactsOf(const std::wstring &id, const animelogon::Settings &settings, const animelogon::ThemeStore &store);

struct Made {
    bool ok = false;
    std::wstring error;  // one sentence for the person; empty when cancelled
    std::wstring folder;  // what to upload
    workshop_item::Description item;  // what its workshop.json says
};

// Makes the folder of theme `id`'s item in `workDir`, an existing directory of the caller's: its package
// with the fonts it uses, `cover` (a JPEG, PNG or GIF, by its name; empty for none) as its preview, and
// its workshop.json. Once `cancel` is set
// it stops before packing and returns neither ok nor an error. Call with COM initialised.
Made MakeFolder(const std::wstring &id, const Form &form, const animelogon::Settings &settings, const animelogon::ThemeStore &store,
                const std::wstring &cover, const std::wstring &workDir, const std::atomic<bool> &cancel);
// The same for a project, from its theme as it was packed, whose package is moved from there.
Made MakeProjectFolder(const projectbuild::Packed &packed, const Form &form, const animelogon::Settings &settings, const std::wstring &cover,
                       const std::wstring &workDir);
// The same for the format 2 component `id`: its own archive, tagged by its category.
Made MakeComponentFolder(const std::wstring &id, const Form &form, const animelogon::ThemeStore &store, const std::wstring &cover,
                         const std::wstring &workDir);

}  // namespace app::workshop_publish
