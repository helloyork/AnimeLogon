// Font families the logon screen can use: installed for all users. Fonts installed for one
// account only live in that account's profile, where the logon screen cannot see them. And what a
// font file says of itself.
#pragma once

#include <string>
#include <vector>

namespace fonts {

struct Family {
    std::wstring name;    // in the user's language, for the list
    std::wstring stored;  // the name settings.ini keeps; matched by any localised name
};

std::vector<Family> MachineFamilies();

// The font family a font file's bytes hold, by its English name where it has one (a collection's
// first family); empty when DirectWrite cannot read them as a font. The bytes are read from memory,
// so what is checked is exactly what is kept.
std::wstring FamilyOf(const void *bytes, size_t size);

struct FileInfo {
    std::wstring family;  // as FamilyOf gives it
    // The face's name in English ("Regular", "Bold Italic"), where every font in the file has the same:
    // a collection of one weight's families has one, a collection of several weights and a variable font
    // have none.
    std::wstring style;
};

// What a font file's bytes say of it, with nothing installed; no family when DirectWrite cannot read them.
FileInfo Describe(const void *bytes, size_t size);

}  // namespace fonts
