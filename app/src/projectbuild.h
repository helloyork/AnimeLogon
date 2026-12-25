// A project (projectfolder.h) made into a theme: written to an .altheme, or built, which is the same package
// taken through the importer's staging and the elevated helper's --commit-package into the library. Each
// building makes a new theme, as nothing in the library is ever changed; it takes the place of the one
// built before, which then goes.
#pragma once

#include <atomic>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "animelogon/package.h"
#include "animelogon/scenedraft.h"
#include "animelogon/settings.h"
#include "staging.h"

#include "library.h"
#include "projectfolder.h"

namespace app::projectbuild {

// The pixels of a picture file the person chose, its transparency kept, at most scenedraft::kMaxSide on
// its longer side. Null, with a sentence for the person, when it cannot be read.
animelogon::scenedraft::PixelsRef ReadPicture(const std::wstring &file, std::wstring *why);
// The pixels of a picture wallpaper. Null when it is none, or cannot be read.
animelogon::scenedraft::PixelsRef ReadWallpaper(const animelogon::WallpaperInfo &wallpaper);

// A project as it is at one moment, for a thread of its own: what it names stays while this lasts.
struct Snapshot {
    project::Info info;
    project::Moment moment;
    std::unique_ptr<project::Folder> folder;  // opened once more, for its pixels and its files
    animelogon::Settings settings;            // with the author's changes as those to theme `info.id`
};
// Of the project `folder` as `moment` has it; `settings` gives what is not the theme's own. Null when the
// folder cannot be opened again.
std::unique_ptr<Snapshot> Take(const project::Folder &folder, const project::Moment &moment, animelogon::Settings settings);

// What follows takes long and needs COM: for a thread other than the window's. `error` is a sentence for
// the person, empty when cancelled.

// The .altheme's items: theme.xml with the author's changes made its own values, the wallpaper -- the
// scene, when the project has one, as wallpaper.alscene with its pictures as PNG -- and the components,
// fonts and sounds it uses. The scene's layers are the theme's, but for the hidden ones, which go with what is
// hidden in the scene. A scene a picture can stand for (scenestill.h) is built as that picture, as fine as its
// own pictures, with each layer by itself beside it (theme.h), so that showing it takes no renderer. `pictures`: also the pictures chosen for its components. Files they are read
// from may be in `workDir`, an existing directory the caller removes afterwards.
bool Items(const Snapshot &project, const std::wstring &workDir, bool pictures, const std::atomic<bool> &cancel,
           std::vector<animelogon::package::Item> *items, std::wstring *error);
// `path` is replaced only by a package that was read back as an importer reads it. That takes as long as importing it, and
// room for what it holds unpacked, in the temporary directory, until it is done. A file of the project's that is a link
// is not packed, by this or by what is below.
bool WriteTheme(const Snapshot &project, const std::wstring &path, bool pictures, const std::atomic<bool> &cancel, std::wstring *error);

// Whether a project is built with a scene for its wallpaper, and why: its picture was animated, and no picture
// can stand for it. Quick enough for the window's thread.
enum class AsScene {
    No,
    Moves,  // something in it moves
    Other,  // it can be set, places something by the display, or has more layers apart than a picture may
};
AsScene BuiltAsScene(const project::Folder &folder, const project::Moment &moment);
// The project's scene as its theme gets it: without what is hidden, and with only the settings something takes
// (sceneedit::Built).
animelogon::scenedraft::State BuiltScene(const project::Folder &folder, const project::Animation &animation);

// The project's theme as whoever gets it has it, for the Workshop. The person's library has nothing of it.
struct Packed {
    bool ok = false;
    std::wstring error;          // a sentence for the person, empty when cancelled
    std::wstring package;        // the .altheme
    bool ownComponents = false;  // it carries components (steam_workshop::CarriesOwnComponents)
    // A library it alone was imported into, laid out as a sandbox's (paths.h), and the id it has there.
    std::wstring root, theme;
};
// Everything goes into `dir`, which is made anew. What could not be imported is not packed, so that nothing is
// published that nobody can install.
Packed Pack(const Snapshot &project, const std::wstring &dir, bool pictures, const std::atomic<bool> &cancel);
// The stores under Packed::root.
std::wstring DataIn(const std::wstring &root);

// The same package staged in `dir`, an import directory (staging::NewImportDir), for --commit-package.
// The project's own scene is staged beside the rest of its theme, whether or not the importer takes
// an .altheme that holds one (staging::kTakesScenes).
staging::Result Stage(const Snapshot &project, const std::wstring &dir, const std::atomic<bool> &cancel, const staging::Progress &progress);

enum class Outcome {
    Done,
    Declined,  // at the administrator's prompt
    Failed,    // nothing went into the library, or what did cannot be told from another theme that did
    NotSaved,  // settings.ini could not be written: what went into the library was taken out again
};
struct Window {
    std::function<int(const std::wstring &)> elevated;  // commit::RunElevated
    std::function<bool()> save;                         // the library, as the window saves it
    std::wstring replaces;  // what FromAnotherFolder said, once the person agreed to its being replaced
};
// The theme that building the project in `dir` again would replace, when that was built from a project of its id in another
// folder: from where this one was before it was moved, or from one it only passes for. The person is asked about it
// first. Empty when there is none.
std::wstring FromAnotherFolder(const std::wstring &dir);
// Puts what Stage left in `dir` into the library as the theme `folder`, writable, is built as, and
// `theme` (optional) receives its id. Where the theme built before was on the logon screen, in the theme
// list or on a display, the new one is, with what the person adjusted on it; the old one goes, with what
// only it used. Unless it is Done, the library, settings.ini and the project are as they were.
// The theme built before is the one the folder names, but only when it was built from this project on this computer
// (builtthemes.h), in the folder it is in now or with Window::replaces: any other theme it names is left alone, and named no more. `replaced` (optional) receives its id,
// empty when there was none, and whether or not it is still in the library.
Outcome Commit(Library &library, project::Folder &folder, const std::wstring &dir, const Window &window, std::wstring *theme = nullptr,
               std::wstring *replaced = nullptr);

}  // namespace app::projectbuild
