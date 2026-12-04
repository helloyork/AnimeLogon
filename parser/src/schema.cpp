// The schema: what an editor needs to know of the formats this parser reads, to complete and
// describe what an author writes. Everything here is read from the readers themselves, so the schema
// says what the installed AnimeLogon accepts. As the formats grow, an item may carry the version of
// AnimeLogon it came in ("since"); everything listed now is in the first version with a parser.
#include "checker.h"

#include "animelogon/alc.h"
#include "animelogon/components.h"
#include "animelogon/css.h"
#include "animelogon/data.h"
#include "animelogon/skin.h"

#include "json.h"

namespace animelogon::checker {
namespace {

void Strings(json::Writer *w, const std::vector<std::wstring> &items) {
    w->BeginArray();
    for (const std::wstring &s : items) w->String(s);
    w->EndArray();
}

// Format 1: <component> and its elements, each attribute with its values, and the data in braces.
void Format1(json::Writer *w) {
    w->BeginObject();
    w->Key(L"elements").BeginArray();
    std::wstring element;
    bool open = false;
    for (const skin::AttributeInfo &a : skin::Attributes()) {
        if (a.element != element) {
            if (open) w->EndArray().EndObject();
            element = a.element;
            w->BeginObject().Member(L"name", element).Key(L"attributes").BeginArray();
            open = true;
        }
        w->BeginObject().Member(L"name", a.name).Member(L"type", a.type);
        if (a.type == L"number" || a.type == L"count" || a.type == L"weight") w->Member(L"min", a.min).Member(L"max", a.max);
        if (!a.words.empty()) Strings(&w->Key(L"values"), a.words);
        if (a.fallback.empty()) w->Key(L"default").Null();
        else w->Member(L"default", a.fallback);
        w->Member(L"adjustable", a.adjustable).EndObject();
    }
    if (open) w->EndArray().EndObject();
    w->EndArray();
    w->Key(L"data").BeginArray();
    for (const data::Variable &v : data::Variables()) {
        const wchar_t *kind = v.kind == data::Kind::Text ? L"text" : v.kind == data::Kind::Fraction ? L"fraction" : L"state";
        w->BeginObject().Member(L"name", v.name).Member(L"kind", kind);
        Strings(&w->Key(L"states"), v.states);
        w->EndObject();
    }
    w->EndArray();
    w->EndObject();
}

// Format 2: the markup's elements, the panel's own attributes, pointer events, CSS, the names the
// markup and scripts read, and the built-in methods with what each needs declared.
void Format2(json::Writer *w) {
    w->BeginObject();
    Strings(&w->Key(L"elements"), alc::MarkupElements());
    Strings(&w->Key(L"panelAttributes"), alc::PanelAttributes());
    w->Key(L"pointer").BeginObject();
    Strings(&w->Key(L"elements"), alc::PointerElements());
    Strings(&w->Key(L"events"), alc::PointerEvents());
    w->EndObject();
    w->Key(L"css").BeginObject();
    w->Key(L"properties").BeginArray();
    for (const std::wstring &p : css::PropertyNames())
        w->BeginObject().Member(L"name", p).Member(L"inherited", css::IsInherited(p)).Member(L"eases", css::IsAnimatable(p)).EndObject();
    w->EndArray();
    w->Key(L"refused").BeginArray();
    for (const auto &[name, instead] : css::RefusedProperties()) w->BeginObject().Member(L"name", name).Member(L"instead", instead).EndObject();
    w->EndArray();
    w->EndObject();
    Strings(&w->Key(L"dataRoots"), alc::DataRoots());
    Strings(&w->Key(L"scriptData"), alc::DataParts());
    Strings(&w->Key(L"reserved"), alc::ReservedNames());
    w->Key(L"methods").BeginArray();
    const auto component = std::make_shared<alc::Component>();
    for (const std::wstring &m : alc::MethodNames()) {
        std::wstring declare;
        alc::MayCall(*component, m, &declare);
        w->BeginObject().Member(L"name", m).Member(L"arguments", alc::MethodArgs(m));
        if (component->permissions.Needs(m)) w->Member(L"declare", declare);
        w->EndObject();
    }
    w->EndArray();
    Strings(&w->Key(L"categories"), {std::begin(kComponentCategories), std::end(kComponentCategories)});
    w->EndObject();
}

}  // namespace

std::wstring Schema() {
    json::Writer w;
    w.BeginObject();
    w.Key(L"component").BeginObject();
    Format1(&w.Key(L"1"));
    Format2(&w.Key(L"2"));
    w.EndObject();
    Strings(&w.Key(L"builtins"), BuiltInComponents());
    w.EndObject();
    return w.text();
}

}  // namespace animelogon::checker
