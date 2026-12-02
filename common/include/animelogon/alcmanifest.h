// The manifest.json of a packed format 2 component (manifest.h) worked out from the component: what
// parser pack and every other writer of an .alcomp put in the package, and what an import compares the
// package's manifest with.
#pragma once

#include <string>
#include <string_view>

#include "animelogon/alc.h"
#include "animelogon/manifest.h"

namespace animelogon::alc {

// What the manifest.json of an .alcomp says, for `component` as parsed from `componentAlc`, the bytes
// of its component.alc. Its languages are <meta lang> and then each table's (one with the same tag as
// <meta lang> adds none), each with the name and the description as a reader in that language sees
// them (alctext.h FindText, without AnimeLogon's own translations). Its permissions are the install
// confirmation's lines (capabilities.h), each with what its details are about.
manifest::Manifest ManifestOf(const Component &component, std::string_view componentAlc);
// The file's bytes.
std::string PackageManifest(const Component &component, std::string_view componentAlc);
// Whether `manifestJson`, a package's manifest.json, says what ManifestOf says of the component it
// carries; `why` says what is wrong, for an import to refuse the package with.
bool CheckManifest(const Component &component, std::string_view componentAlc, std::string_view manifestJson, std::wstring *why);

}  // namespace animelogon::alc
