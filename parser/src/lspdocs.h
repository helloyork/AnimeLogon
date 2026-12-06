// The words the language server (lsp.cpp) shows when it completes or describes something: those of
// the component skill's own reference (skills/animelogon-components/reference/format-2.md and css.md,
// which the parser carries), read out of its tables. Which names exist comes from the readers
// (alc.h, css.h); the reference only says what each is.
#pragma once

#include <map>
#include <string>
#include <vector>

namespace animelogon::lsp {

struct ElementDoc {
    std::wstring name;     // "slider", "div"
    std::wstring written;  // as the table writes it: "<script lang=\"lua\" context=\"service\">"
    std::wstring summary;  // the table's second column
    std::wstring detail;   // its third, when it has one (a setting's attributes, a feed module's)
};

struct FieldDoc {
    std::wstring name;     // "hour", "at"
    std::wstring written;  // "at(zone)"
    std::wstring summary;
};

struct CssDoc {
    bool inherited = false, eases = false;
    std::wstring notes;
    std::vector<std::wstring> values;  // the keywords the notes name, such as display's block, flex...
};

struct Docs {
    // The reference's tables of elements, by the anchor of the section each is in: "index-parts" (what
    // component.alc holds at the top level), "markup-elements", "settings-kinds", "settings-ready-made",
    // "data-feed", "data-store", "permissions-permissions".
    std::map<std::wstring, std::vector<ElementDoc>> elements;
    // Runtime data: each object's fields ("Time" to hour, minute...), and the words before its table.
    std::map<std::wstring, std::vector<FieldDoc>> fields;
    std::map<std::wstring, std::wstring> objects;
    std::map<std::wstring, CssDoc> css;
};

// Reads the reference (UTF-8 Markdown, as the skill has it).
Docs ReadDocs(const std::string &format2, const std::string &css);

// The table a section of component.alc (lspsource.h Section) takes its elements from: "settings" to
// "settings-kinds", "" (the top level) to "index-parts"...
std::wstring TableOf(const std::wstring &section);
const ElementDoc *FindElement(const Docs &docs, const std::wstring &table, const std::wstring &name);
// Markdown made plain for an editor: links to the reference's sections become their words.
std::wstring Plain(const std::wstring &markdown);

}  // namespace animelogon::lsp
