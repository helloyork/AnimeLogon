// Components: what a theme places over its wallpaper. A component is a file in the skin format
// (skin.h) whose root element is <component>, or a format 2 component (alc.h). An imported one
// lives in %ProgramData%\AnimeLogon\components\<id>\, as component.xml or component.alc beside
// its assets, normalised and written only by the settings app's elevated helper.
//
// Built-in components have lowercase word ids: "clock" is the clock that comes with AnimeLogon
// (skin::Default()); "battery", "media" and "countdown" show the battery, what is playing and
// the days to a date; "spectrum" the sound the output device plays. Imported ones have 16
// lowercase hex digits.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "animelogon/skin.h"

namespace animelogon {

constexpr const wchar_t *kClockComponent = L"clock";

// One of the built-in components' ids.
bool IsBuiltInComponent(const std::wstring &id);
// The built-in components' ids, the clock first.
const std::vector<std::wstring> &BuiltInComponents();
// A built-in component, as it comes with AnimeLogon. False for any other id.
bool BuiltInComponent(const std::wstring &id, skin::Skin *component);

// A built-in id or 16 lowercase hex digits: what a theme's component may name once installed.
bool IsComponentId(const std::wstring &id);
std::wstring NewComponentId();

std::wstring ComponentsDir();
std::wstring ComponentDir(const std::wstring &id);
std::wstring ComponentFilePath(const std::wstring &id);  // component.xml
std::wstring ComponentAlcPath(const std::wstring &id);   // component.alc: a format 2 component (alc.h)

// The component `id` names: a built-in one, or an entry of components\ that is an
// administrators-only file (secure::IsTrusted) and parses. `why` says what was wrong.
bool LoadComponent(const std::wstring &id, skin::Skin *component, std::wstring *why = nullptr);

// The files of a format 2 component's folder besides component.alc and the bitmaps decoded from
// its assets: the .alc files beside it (alc::IsImportName), assets/... (alc::IsAssetPath) and
// lib/<name>.lua, as names with '/', sorted. Links and any other file are passed over. False when
// there are more than `maxFiles`.
bool Format2Files(const std::wstring &dir, std::vector<std::wstring> *names, size_t maxFiles = 1024);

// What tells copies of a format 2 component apart when a theme package is installed: "format 2 "
// and a SHA-256 over component.alc and each of its Format2Files with its name. `files` are
// (name with '/', bytes) in any order. Empty when the hash fails.
std::string Format2Key(const std::vector<uint8_t> &source, std::vector<std::pair<std::wstring, std::vector<uint8_t>>> files);
// The same, read from the folder `dir` without trust checks: for guessing what an install will
// use again. Empty when it cannot be read.
std::string Format2KeyOf(const std::wstring &dir);

// The kinds the component library sorts components into, as format 2's <meta category> names
// them. Published words: one is never renamed, or components that say it would be shown as other.
inline constexpr const wchar_t *kComponentCategories[] = {L"time", L"weather", L"media", L"tasks",
                                                          L"system", L"text", L"picture", L"control"};
// Whether `word` is one of them.
bool IsComponentCategory(const std::wstring &word);

struct ComponentEntry {
    std::wstring id, name, author;
    bool builtIn = false;
    // One of kComponentCategories, or empty for a component that says none the library knows.
    std::wstring category;
    // The image asset the component library shows for it (alc::Component::preview), empty for none.
    std::wstring preview;
    // When it was installed, as a FILETIME in UTC: its folder's creation. 0 for a built-in one.
    uint64_t installed = 0;
};
// The built-in components first, then the entries of components\ that load.
std::vector<ComponentEntry> ListComponents();

}  // namespace animelogon
