// What the format 2 components an import has staged can do (animelogon/capabilities.h), for the
// confirmation the settings app shows before the administrator's prompt: a component's import keeps
// its component.alc at the top of its directory, a theme package's keeps each of its components in
// components\<name>\component.alc (config/src/staging.h).
#pragma once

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
// whoever asks imports nothing of `dir`.
bool StagedCapabilities(const std::wstring &dir, std::vector<ComponentCapabilities> *list);

// The page's `capabilities` message (app/web/src/dialogs/Capabilities.tsx): `what` is "component"
// or "theme", `count` how many components or themes it is for.
void WriteCapabilities(json::Writer &w, const std::wstring &what, int count, const std::vector<ComponentCapabilities> &list);

}  // namespace app
