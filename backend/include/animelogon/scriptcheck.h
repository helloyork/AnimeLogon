// What the import and component_check ask of a format 2 component's scripts before it is installed:
// that its backend script, its frontend script and its lib\ modules compile as Lua 5.4 text. None of
// them runs here.
#pragma once

#include <set>
#include <string>
#include <utility>
#include <vector>

#include "animelogon/alc.h"

namespace animelogon::scriptcheck {

// False with `why` naming the script and the file's line when one does not compile. `modules` are
// the lib\ files by their names in the component ("lib/util.lua") and their text.
bool Compiles(const alc::Component &component, const std::vector<std::pair<std::wstring, std::string>> &modules, std::wstring *why);

// The service functions a backend script defines, as far as reading it shows: `function
// service.name(` and `service.name =`. For a warning only: a script can define them other ways.
std::set<std::wstring> Defined(const std::wstring &source);
// The service functions the markup's handlers call (on:press={service.name(...)}).
std::set<std::wstring> Called(const alc::Component &component);

}  // namespace animelogon::scriptcheck
