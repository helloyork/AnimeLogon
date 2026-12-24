// Which themes of this computer's library were built from which project, and which Steam Workshop items were published
// from it, each with the folder the project was in then, as this person's Editor built and published them:
// %LOCALAPPDATA%\AnimeLogon\built.ini, or the sandbox's own (paths.h). A project's folder says it too
// (projectfolder.h Info::built), but a folder may come from somebody else, who can write there what they like. So of the
// themes a folder names, only those that are here under the id the folder has are replaced or removed when it is built.
// The id is the folder's word too, so one built from a project of that id in another folder is replaced only once the
// person has said so, and an item published from there is updated only when they choose it. The settings app's own file,
// not a public format.
#pragma once

#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace app::builtthemes {

// More than anybody has: what is past them is left out, the oldest themes of a project first.
constexpr size_t kMaxProjects = 1000, kMaxThemes = 16, kMaxItems = 1000, kMaxBytes = 512 * 1024;

// Where `dir` really is, whatever it is written like: links followed, names as they are on the disk, and its volume by
// its own id rather than by the drive letter it has at the moment; a folder on a server by the server's name. Empty when
// that cannot be told.
std::wstring RealFolder(const std::wstring &dir);
bool SameFolder(const std::wstring &a, const std::wstring &b);  // two of those; false for empty ones

struct Record {
    struct Item {
        std::wstring project, folder;
        bool operator==(const Item &o) const { return project == o.project && folder == o.folder; }
    };
    std::map<std::wstring, std::vector<std::wstring>> themes;  // by the project's id, the last built last
    // Where a project was, as RealFolder says it, when a theme was built from it, by the ids of the two; and the items
    // published from projects, by their ids.
    std::map<std::pair<std::wstring, std::wstring>, std::wstring> folders;
    std::map<std::wstring, Item> items;
    // Where each project itself is, by its id: where the first of those was, until the person says it was moved (Moved).
    // One of that id anywhere else is a copy of it.
    std::map<std::wstring, std::wstring> homes;

    bool Has(const std::wstring &project, const std::wstring &theme) const;
    // Whether the theme was built from the project while it was in `folder`, or the item published from it there.
    bool BuiltIn(const std::wstring &project, const std::wstring &theme, const std::wstring &folder) const;
    bool PublishedIn(const std::wstring &project, const std::wstring &item, const std::wstring &folder) const;
    void Add(const std::wstring &project, const std::wstring &theme, const std::wstring &folder = {});
    void Publish(const std::wstring &project, const std::wstring &item, const std::wstring &folder);
    // The person said that `theme`, built from the project in another folder, is replaced by one built in `folder`. The
    // items published as that theme are now from there, those among `items` that were from where it was built; and the
    // project itself is there, if that was its home.
    void Moved(const std::wstring &project, const std::wstring &theme, const std::vector<std::wstring> &items, const std::wstring &folder);
    // Leaves out the themes `there` is false for, and the projects left without anything.
    void Prune(const std::function<bool(const std::wstring &theme)> &there);
    bool operator==(const Record &o) const { return themes == o.themes && folders == o.folders && items == o.items && homes == o.homes; }
};

// A line for each project: its id, `=` and its themes' ids. Then a line for each folder: `<project> <theme> = <folder>`,
// `item <item> <project> = <folder>` or `home <project> = <folder>`; those that do not fit into kMaxBytes are left out. Lines that do not read so are
// passed over.
Record Parse(std::wstring_view text);
std::wstring Format(const Record &record);

std::wstring Path();
// Where there is no file yet, writes one of what the projects in `folders` say they were built as: those this person
// opened here before the file was kept, whose word is taken this once. Only themes the library has are taken, and nothing
// from a project with an installed theme's id, or with an id that another folder has too. Written even when that is
// nothing, so that it is done once. The items are those workshop.ini has as published from such a project, or that its
// folder names and workshop.ini has as one of its themes. False when there was no file and none could be written: whatever
// is opened then must not be among `folders` when it is tried again. A file that is there is left as it is, whether or not it can be read.
bool FillOnce(const std::vector<std::wstring> &folders);
// Empty when there is none, or it cannot be read or is larger than kMaxBytes.
Record Load();
// Makes `change` in the file as it is now, not as it was when it was last loaded: another window may have built a
// project since. False, and logged, when it could not be written; or when it is there and could not be read, which
// leaves it as it is.
bool Change(const std::function<void(Record *record)> &change);

}  // namespace app::builtthemes
