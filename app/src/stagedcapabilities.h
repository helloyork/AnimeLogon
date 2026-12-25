// What the format 2 components an import has staged can do (animelogon/capabilities.h), for the
// confirmation the settings app shows before the administrator's prompt: a component's import keeps
// its component.alc at the top of its directory, a theme package's keeps each of its components in
// components\<name>\component.alc (config/src/staging.h).
#pragma once

#include <atomic>
#include <functional>
#include <string>
#include <vector>

#include "animelogon/capabilities.h"
#include "json.h"

namespace app {

// Its name and description in the settings app's language (alctext.h InterfaceText), and the author's
// words in its capabilities likewise.
struct ComponentCapabilities {
    std::wstring name;         // the component's own name (<meta name>), else its folder's
    std::wstring description;  // <meta description>; empty for none
    std::vector<animelogon::alc::Capability> capabilities;
};

// Adds to `list` the components staged in the import directory `dir` that can do something listed, each
// once however many of the directories asked about bring it; those that can do nothing listed are left out.
// False, with `list` as it was, when one of them cannot be read: what it can do would go unsaid, so
// whoever asks imports nothing of `dir`. `known` (optional) is asked about each that can do something, by its folder,
// and leaves out those it is true for.
bool StagedCapabilities(const std::wstring &dir, std::vector<ComponentCapabilities> *list,
                        const std::function<bool(const std::wstring &folder)> &known = nullptr);

// The same of a project staged to be built (projectbuild.h), without the components the library has already: whoever
// builds a project again, or uses their own components in one, is not asked about them. The library has one when it
// holds the same files, whatever id it has there, which is when --commit-package installs none for it: a project's
// own component gets another id in the library than the project knows it by. Reads the library's components when
// there is something to ask about: for a thread other than the window's. `cancel` is looked at before each of them:
// false, with `list` as it was, once it is set.
bool BuildCapabilities(const std::wstring &dir, std::vector<ComponentCapabilities> *list, const std::atomic<bool> &cancel);

// The page's `capabilities` message (app/web/src/dialogs/Capabilities.tsx): `what` is "component"
// or "theme" (a project being built is one), `count` how many components or themes it is for.
void WriteCapabilities(json::Writer &w, const std::wstring &what, int count, const std::vector<ComponentCapabilities> &list);

}  // namespace app
