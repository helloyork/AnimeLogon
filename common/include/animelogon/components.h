// Components: what a theme places over its wallpaper. A component is a file in the skin format
// (skin.h) whose root element is <component>, or a format 2 component (alc.h). An imported one
// lives in %ProgramData%\AnimeLogon\components\<id>\, as component.xml or component.alc beside
// its assets, normalised and written only by the settings app's elevated helper.
//
// Built-in components have lowercase word ids: "clock" is the clock that comes with AnimeLogon;
// "battery", "media" and "countdown" show the battery, what is playing and the days to a date;
// "spectrum" the sound the output device plays. Each is a format 2 component written in
// common/components/<id>.alc. Imported ones have 16 lowercase hex digits.
//
// A built-in component keeps its own data (componentdata.h: its store, its backend's private block,
// its scripts' keep, its secrets, its pictures) as an imported one does, in components\<id>\ under its
// word id, which no imported component can have. That folder holds the data alone, never a
// component.alc: it is made when the data is first written, nothing lists it as an installed component,
// and it goes when AnimeLogon is uninstalled.
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "animelogon/skin.h"

namespace animelogon {

constexpr const wchar_t *kClockComponent = L"clock";

// One of the built-in components' ids.
bool IsBuiltInComponent(const std::wstring &id);
// The built-in components' ids, the clock first.
const std::vector<std::wstring> &BuiltInComponents();
// Where a component stands in the library's default order: a built-in one's place in
// BuiltInComponents() (the clock 0), -1 for any other, which that order puts after them, by name.
int DefaultLibraryRank(const std::wstring &id);
// A built-in component, as it comes with AnimeLogon. False for any other id.
bool BuiltInComponent(const std::wstring &id, skin::Skin *component);
// A built-in component's source: its component.alc as it is built in (common/components/). False for
// any other id.
bool BuiltInSource(const std::wstring &id, std::string *utf8);
// For tests alone, never called by the programs: makes `id` one more built-in component, after those
// built in, with `source` as its component.alc, until RemoveBuiltInForTests -- so that a test can run a
// built-in component with scripts and data through the same paths as the real ones, whatever those are.
// Call both while nothing reads the built-in components on another thread. False when `id` is a
// component id already (a built-in one's, or 16 hex digits).
bool AddBuiltInForTests(const std::wstring &id, std::string source);
// Takes away a built-in component AddBuiltInForTests made; any other id is left alone.
void RemoveBuiltInForTests(const std::wstring &id);

// The keys a built-in component's values were kept under before it was written in format 2, or
// before its settings moved to another group, each with the key that value is kept under now: (old,
// new), in the order they are moved. Empty for a component that has not changed. The spectrum's format 1 settings, its element-by-element
// adjustments (p1.l1.a1.*), its shadow (p1.s1.*) and how it came in (p1.enter*) are its format 2
// settings, groups and ready-made groups now.
const std::vector<std::pair<std::wstring, std::wstring>> &BuiltInMigration(const std::wstring &id);
// `values` for the component `id` with what each old key keeps moved to its new key, said as the new one
// says it where that differs: a solid dial plate is the material `color` without an edge or a shadow. A value kept
// under an old key wins over one under its new key, as an adjustment won over the setting that fed
// it -- but for the panel's old settings `position` and `size`, which p1.anchor and p1.size, adjustments
// in 1.0 as well, won over: those stay. Whoever writes the new key takes the old one away (OldKeys).
skin::Values Migrated(const std::wstring &id, const skin::Values &values);
// The old keys whose values Migrated moves to `key`, for the component `id`.
std::vector<std::wstring> OldKeys(const std::wstring &id, const std::wstring &key);

// The values the settings app gives the component `id` when it is added to a theme on `today` (the
// local date), over its defaults. The countdown counts down to the next 1 January after `today`: its
// default date is fixed and passes, and a countdown whose date has passed shows nothing. The component
// library's pictures draw a component with these too, as it will look once added. Empty for every
// other component. Placements that rely on the default keep it.
skin::Values StartingValues(const std::wstring &id, const SYSTEMTIME &today);

// A built-in id or 16 lowercase hex digits: what a theme's component may name once installed.
bool IsComponentId(const std::wstring &id);
std::wstring NewComponentId();
// The id the component a plugin brings to the library as components/<name>.alcomp (plugin.h) is
// installed under: the same for every version of plugin `plugin`, so that an update replaces the copy
// an earlier version installed rather than adding another. 16 lowercase hex digits, from a SHA-256.
std::wstring PluginComponentId(const std::wstring &plugin, const std::wstring &name);

std::wstring ComponentsDir();
// An imported component's folder; a built-in one's data folder (see above).
std::wstring ComponentDir(const std::wstring &id);
std::wstring ComponentFilePath(const std::wstring &id);  // component.xml
std::wstring ComponentAlcPath(const std::wstring &id);   // component.alc: a format 2 component (alc.h)

// The component `id` names: a built-in one, or an entry of components\ that is an
// administrators-only file (secure::IsTrusted) and parses. `why` says what was wrong.
bool LoadComponent(const std::wstring &id, skin::Skin *component, std::wstring *why = nullptr);

// The component.alc of the format 2 component `id` as the programs that run its scripts read it:
// `expanded` gets it with every file it imports in place (alc::Parse), whose hash the counts of its
// scripts' crashes are kept against; `parsed` (optional) the component. A built-in component's is its
// source as built in, which imports nothing; an imported one's is the file in its folder, it and the
// files it imports administrators' files when `trusted`. False, with `why`, when there is none or it
// cannot be read.
bool ComponentSource(const std::wstring &id, bool trusted, std::string *expanded, alc::Component *parsed = nullptr,
                     std::wstring *why = nullptr);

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
    // A format 2 component as read, for its words in the settings app's language (alctext.h
    // InterfaceText: its name, its description); null for format 1. `name` is as written.
    std::shared_ptr<const alc::Component> format2;
};
// The built-in components first, then the entries of components\ that load.
std::vector<ComponentEntry> ListComponents();

}  // namespace animelogon
