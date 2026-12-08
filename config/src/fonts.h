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
    // Whether the file may be given to someone else to keep, by the embedding permissions of every font in
    // it (MayPassOn); a font without an OS/2 table forbids nothing.
    bool mayPassOn = true;
};

// What a font file's bytes say of it, with nothing installed; no family when DirectWrite cannot read them.
FileInfo Describe(const void *bytes, size_t size);

// What an OS/2 table's fsType allows. Only 0 in its usage bits (1 to 3), "installable embedding", lets
// whoever receives the font install it and keep it. Restricted (2) allows nothing without its owner's
// leave; preview and print (4) and editable (8) allow a document to carry it, loaded while the document is
// open, and not the font on its own. Bitmap embedding only (0x200) does not allow the outlines, which the
// file has. Bit 0 has no meaning, and no subsetting (0x100) is kept to by copying the whole file.
constexpr bool MayPassOn(unsigned fsType) { return (fsType & (0x000E | 0x0200)) == 0; }

// Of `families`, those installed on this PC that Windows did not bring, as the list of fonts names them:
// none of the family's files is one Windows protects as its own. A family not installed here is left out.
std::vector<std::wstring> NotFromWindows(const std::vector<std::wstring> &families);

}  // namespace fonts
