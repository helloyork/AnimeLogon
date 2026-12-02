// manifest.json: what a format 2 component package (.alcomp, package.h) says of the component inside,
// for whatever shows packages without reading components -- a store, a web page, the Workshop. The
// parser writes it when it packs a component (alc::PackageManifest); nobody writes one by hand, and a
// folder being packed that holds one is refused. An import reads the component in full all the same
// and refuses a package whose manifest is missing or says anything other than what it read, so a
// manifest cannot misstate what the component may do.
//
// The file is UTF-8 JSON, one object:
//   {
//     "manifest": 1,                   the version of this file's layout
//     "format": 2,                     <meta format>
//     "lang": "zh-CN",                 <meta lang>: the language the component is written in; "" when
//                                      it says none
//     "text": [                        its name and description in every language it has: the
//       {"lang": "zh-CN", "name": "问候", "description": "按一天中的时段问候。"},
//       {"lang": "en", "name": "Greeting", "description": "Greets you for the time of day."}
//     ],                               language it is written in first, then each <strings> table's,
//                                      in the order written; each as that language sees it, words
//                                      missing from a table taken as AnimeLogon would take them
//     "author": "AnimeLogon",          <meta author>, "" for none
//     "category": "text",              <meta category>, "" for none
//     "preview": "assets/preview.png", <meta preview>, "" for none
//     "permissions": [                 what the install confirmation lists of it, in its order: each
//       {"id": "network", "of": ["https://api.met.no/*"]},   line's id (res/locales capability.<id>)
//       {"id": "backend", "of": []}    and what it is about where that is an address, a key or a name
//     ],
//     "sha256": "…"                    the SHA-256 of component.alc, 64 lowercase hex digits
//   }
// Members a later version adds are passed over by this reader; a later "manifest" version is refused.
//
// This reader and writer need nothing of the component format: a store links them alone.
#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace animelogon::manifest {

constexpr int kVersion = 1;
constexpr size_t kMaxBytes = 256 * 1024;  // the most a manifest.json may hold
constexpr const char *kFileName = "manifest.json";

struct Text {
    std::wstring lang, name, description;
};

struct Permission {
    std::wstring id;
    std::vector<std::wstring> of;
};

struct Manifest {
    int version = kVersion;
    int format = 2;
    std::wstring lang;
    std::vector<Text> text;
    std::wstring author, category, preview;
    std::vector<Permission> permissions;
    std::wstring sha256;

    // The text for `tag` (a language): the same tag, else the same language, else the first.
    const Text *TextFor(std::wstring_view tag) const;
};

// The file's bytes for `m`: UTF-8 JSON, indented, members in the order above, ending in a newline.
// The same manifest always gives the same bytes.
std::string Write(const Manifest &m);
// Reads a manifest.json strictly: RFC 8259 JSON without a byte order mark, at most kMaxBytes, every
// member above present and of its type. False, with `why`, for anything else.
bool Read(std::string_view utf8, Manifest *out, std::wstring *why);
// Whether `got` (a package's) says what `expected` (worked out from the component) says. `why` names
// the first thing that differs.
bool Same(const Manifest &got, const Manifest &expected, std::wstring *why);

}  // namespace animelogon::manifest
