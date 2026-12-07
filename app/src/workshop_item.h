// A Steam Workshop item of AnimeLogon's, as its folder holds it (steam/WORKSHOP.md): workshop.json,
// which describes it, the one package it is there for, and its preview picture.
//
// The folder of an item someone else published holds whatever they uploaded, with the settings app
// or without it. workshop.json says what to show of the item when Steam does not and which package
// to look for; it never vouches for the package, which is imported like any file from a stranger.
// Nothing here talks to Steam.
#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace app::workshop_item {

inline constexpr wchar_t kFileName[] = L"workshop.json";
constexpr int kVersion = 1;               // the layout of workshop.json this program reads and writes
constexpr size_t kMaxBytes = 128 * 1024;  // the most a workshop.json may hold

// Steam's own limits, in bytes of UTF-8.
constexpr size_t kMaxTitleBytes = 128;
constexpr size_t kMaxDescriptionBytes = 7999;
constexpr size_t kMaxTagBytes = 255;
constexpr size_t kMaxTags = 32;

// What an item is: a theme (.altheme), for the theme library, or a component (.alcomp), for the
// component library. A plug-in is never an item: its program runs as SYSTEM.
enum class Kind { Theme, Component };
const wchar_t *NameOf(Kind kind);         // in workshop.json: "theme", "component"
const wchar_t *TagOf(Kind kind);          // on Steam: "Theme", "Component"
const wchar_t *PackageName(Kind kind);    // in the folder: "theme.altheme", "component.alcomp"
// The kind that `tags` say, in any case. False when they say neither, or both.
bool KindOf(const std::vector<std::wstring> &tags, Kind *kind);

// A preview's name in the folder: preview.jpg, preview.png or preview.gif.
bool IsPreviewName(std::wstring_view name);

struct Description {
    Kind kind = Kind::Theme;
    std::wstring title;                     // 1 to kMaxTitleBytes, on one line
    std::wstring description;               // up to kMaxDescriptionBytes, with Steam's BBCode
    std::wstring preview;                   // the preview's name in the folder, or empty for none
    std::vector<std::wstring> tags;         // every tag the item was published with, kind and rating among them
    std::vector<std::wstring> descriptors;  // its content descriptors, by the helper's names (steam/PROTOCOL.md)
    std::wstring app;                       // the AnimeLogon version that published it, for example "1.3.0"
};

// The item's age rating by its tags and descriptors (steam/src/rating.h): what the library goes by
// when Steam is not there to say.
const wchar_t *RatingOf(const Description &d);

// workshop.json's bytes for `d`: UTF-8 JSON, the same for the same description. Empty when `d` is not
// one Read would take.
std::string Write(const Description &d);

enum class Reading {
    Ok,
    Damaged,  // not JSON, a member missing or of the wrong type, a value outside its limits
    Newer,    // a later layout, or a kind of item this version does not know
};
// Reads a workshop.json. Members it does not know are passed over. `out` is whole only when Ok.
Reading Read(std::string_view utf8, Description *out);

}  // namespace app::workshop_item
