// Which themes of this computer's library were built from which project, as this person's Editor built them:
// %LOCALAPPDATA%\AnimeLogon\built.ini, or the sandbox's own (paths.h). A project's folder says it too
// (projectfolder.h Info::built), but a folder may come from somebody else, who can write there what they like. So of the
// themes a folder names, only those that are here under the id the folder has are replaced or removed when it is built,
// or lend it their Workshop item when it is published. The id is the folder's word too: Projects::Open gives it another
// where it is that of an installed theme or of another project known here, but a folder with the id of a project whose
// own folder cannot be read then passes for that one. The settings app's own file, not a public format.
#pragma once

#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace app::builtthemes {

// More than anybody has: what is past them is left out, the oldest themes of a project first.
constexpr size_t kMaxProjects = 1000, kMaxThemes = 16, kMaxBytes = 512 * 1024;

struct Record {
    std::map<std::wstring, std::vector<std::wstring>> themes;  // by the project's id, the last built last

    bool Has(const std::wstring &project, const std::wstring &theme) const;
    void Add(const std::wstring &project, const std::wstring &theme);
    // Leaves out the themes `there` is false for, and the projects left without any.
    void Prune(const std::function<bool(const std::wstring &theme)> &there);
    bool operator==(const Record &o) const { return themes == o.themes; }
};

// A line for each project: its id, `=` and its themes' ids. Lines that do not read so are passed over.
Record Parse(std::wstring_view text);
std::wstring Format(const Record &record);

std::wstring Path();
// Where there is no file yet, writes one of what the projects in `folders` say they were built as: those this person
// opened here before the file was kept, whose word is taken this once. Only themes the library has are taken, and nothing
// from a project with an installed theme's id, or with an id that another folder has too. Written even when that is
// nothing, so that it is done once; a file that is there is left as it is, whether or not it can be read.
void FillOnce(const std::vector<std::wstring> &folders);
// Empty when there is none, or it cannot be read or is larger than kMaxBytes.
Record Load();
// Makes `change` in the file as it is now, not as it was when it was last loaded: another window may have built a
// project since. False, and logged, when it could not be written; or when it is there and could not be read, which
// leaves it as it is.
bool Change(const std::function<void(Record *record)> &change);

}  // namespace app::builtthemes
