// What a format 2 component can do that the person is told before it is installed: the AnimeLogon
// app lists it on the confirmation it shows before the administrator's prompt, for a component and
// for a theme that brings components, grouped by component. It is worked out from the compiled
// component -- the data it reads, the actions it names, the keys it takes, the sounds it plays --
// never from anything the component says of itself. What every component may do without being
// listed (the time, the battery, how busy the machine is, buttons that turn its own pages) is not
// on it, so a component that does nothing listed shows nothing.
#pragma once

#include <functional>
#include <string>
#include <vector>

#include "animelogon/alc.h"

namespace animelogon::alc {

// One line of the list. `id` names it, and its words in res/locales: capability.<id> and
// capability.<id>.detail. `details` say what it is about where that varies, such as the keys taken.
struct Capability {
    std::string id;
    std::vector<std::wstring> details;
};

// The lines for `component`, in the order capabilities.cpp's table gives them.
std::vector<Capability> CapabilitiesOf(const Component &component);
// The same with the author's words in the details -- what a declaration, an address, a key or a call
// is for, and a Feed module's label -- as `said` gives them (the settings app's alctext.h
// InterfaceText); addresses, keys and names stay as they are.
std::vector<Capability> CapabilitiesOf(const Component &component, const std::function<std::wstring(const std::wstring &)> &said);

}  // namespace animelogon::alc
