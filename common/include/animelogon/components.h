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

struct ComponentEntry {
    std::wstring id, name, author;
    bool builtIn = false;
};
// The built-in components first, then the entries of components\ that load.
std::vector<ComponentEntry> ListComponents();

}  // namespace animelogon
