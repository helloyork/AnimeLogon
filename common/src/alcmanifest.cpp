#include "animelogon/alcmanifest.h"

#include <algorithm>

#include "animelogon/alctext.h"
#include "animelogon/capabilities.h"
#include "animelogon/sha256.h"
#include "animelogon/text.h"

namespace animelogon::alc {

manifest::Manifest ManifestOf(const Component &component, std::string_view componentAlc) {
    manifest::Manifest m;
    m.format = component.format;
    m.lang = component.lang;
    std::vector<std::wstring> languages;
    languages.push_back(component.lang);
    for (const StringTable &t : component.strings)
        if (std::none_of(languages.begin(), languages.end(), [&](const std::wstring &l) { return SameLanguageTag(l, t.lang); }))
            languages.push_back(t.lang);
    for (const std::wstring &lang : languages) {
        const std::vector<int> order = TableOrder(component, lang);
        auto said = [&](const std::wstring &text) {
            Found found;
            return text.empty() || !FindText(component, order, text, &found) ? text : found.entry->text;
        };
        m.text.push_back(manifest::Text{lang, said(component.name), said(component.description)});
    }
    m.author = component.author;
    m.category = component.category;
    m.preview = component.preview;
    // What the install confirmation lists, each with what it is about: the part of a detail before
    // its tab (an address, a key, a namespace's call); the author's words after it are left out.
    for (const Capability &cap : CapabilitiesOf(component)) {
        manifest::Permission p;
        p.id = FromUtf8(cap.id);
        for (const std::wstring &d : cap.details)
            if (const size_t tab = d.find(L'\t'); tab != std::wstring::npos) p.of.push_back(d.substr(0, tab));
        m.permissions.push_back(std::move(p));
    }
    m.sha256 = Sha256Of(componentAlc.data(), componentAlc.size());
    return m;
}

std::string PackageManifest(const Component &component, std::string_view componentAlc) {
    return manifest::Write(ManifestOf(component, componentAlc));
}

bool CheckManifest(const Component &component, std::string_view componentAlc, std::string_view manifestJson, std::wstring *why) {
    manifest::Manifest got;
    if (!manifest::Read(manifestJson, &got, why)) return false;
    return manifest::Same(got, ManifestOf(component, componentAlc), why);
}

}  // namespace animelogon::alc
