#include "animelogon/alcplaces.h"

#include <algorithm>
#include <map>
#include <vector>

#include "animelogon/places.h"

namespace animelogon::alc {

namespace {

using expr::Value;

// The four names of a place, by language tag.
Value NamesTable(const places::Names &names) {
    auto t = std::make_shared<expr::Table>();
    for (size_t l = 0; l < places::kLanguages; ++l) t->fields[places::kLanguageTags[l]] = Value::String(names[l]);
    return Value::Of(std::move(t));
}

// The name a table of a place's names gives `language`: its own, else the English one; nil where it
// has neither.
Value NameIn(const Value &names, std::wstring_view language) {
    const expr::Table *t = names.table();
    if (!t) return {};
    for (const wchar_t *tag : {places::kLanguageTags[places::LanguageOf(language)], places::kLanguageTags[places::kEn]}) {
        const Value named = t->Field(tag);
        if (named.type() == Value::Type::String && !named.string().empty()) return named;
    }
    return {};
}

// Whether `name` is none of the person's own: no name at all, or one of the place's names (as the
// Feed page writes the name of a place chosen from the list, in the language it was chosen in).
bool IsPlaceName(const Value &name, const Value &names) {
    if (name.nil()) return true;
    const expr::Table *t = names.table();
    if (!t || name.type() != Value::Type::String) return false;
    return std::any_of(t->fields.begin(), t->fields.end(), [&](const auto &field) {
        return field.second.type() == Value::Type::String && field.second.string() == name.string();
    });
}

// A place's value as `language` names it: the tz and names it lacks from the place it is at or near,
// and its name in that language unless the person named it. The same value where it is no place.
Value Named(const Value &v, std::wstring_view language) {
    const expr::Table *t = v.table();
    if (!t) return v;
    const Value lat = t->Field(L"lat"), lon = t->Field(L"lon");
    if (lat.type() != Value::Type::Number || lon.type() != Value::Type::Number) return v;
    auto out = std::make_shared<expr::Table>(*t);
    // Both from the same place: a value that has one of them only takes the other's place's too.
    if (out->Field(L"tz").nil() || out->Field(L"names").nil()) AddPlace(out.get(), lat.number(), lon.number(), language);
    const Value names = out->Field(L"names");
    if (IsPlaceName(out->Field(L"name"), names)) {
        const Value named = NameIn(names, language);
        if (!named.nil()) out->fields[L"name"] = named;
    }
    return Value::Of(std::move(out));
}

// `table` with each of `keys` that holds a place named as Named names it; the same table where it is
// none.
Value WithNamed(const Value &table, const std::vector<std::wstring> &keys, std::wstring_view language) {
    const expr::Table *t = table.table();
    if (!t || keys.empty()) return table;
    auto out = std::make_shared<expr::Table>(*t);
    for (const std::wstring &key : keys)
        if (const auto it = out->fields.find(key); it != out->fields.end()) it->second = Named(it->second, language);
    return Value::Of(std::move(out));
}

bool Refuse(std::wstring *why, const std::wstring &what) {
    if (why) *why = what;
    return false;
}

bool IsLine(const std::wstring &text) {
    return std::none_of(text.begin(), text.end(), [](wchar_t c) { return c < 0x20 || c == 0x7F; });
}

}  // namespace

bool AddPlace(expr::Table *place, double lat, double lon, std::wstring_view language) {
    const std::optional<places::Place> p = places::List::Installed().Nearest(lat, lon);
    if (!p) return false;
    place->fields[L"tz"] = Value::String(p->zone);
    place->fields[L"names"] = NamesTable(p->names);
    if (place->Field(L"name").nil()) place->fields[L"name"] = Value::String(p->names[places::LanguageOf(language)]);
    return true;
}

Value NamedPlaces(const Component &component, const Value &settings, std::wstring_view language) {
    // The place settings at the top level, and in each group, by the name they are read by.
    std::vector<std::wstring> top;
    std::map<std::wstring, std::vector<std::wstring>> grouped;
    for (const Setting &s : component.settings)
        if (s.kind == SettingKind::Place) (s.group.empty() ? top : grouped[s.group]).push_back(s.name);
    if (top.empty() && grouped.empty()) return settings;
    Value out = WithNamed(settings, top, language);
    if (grouped.empty() || !out.table()) return out;
    auto t = std::make_shared<expr::Table>(*out.table());
    for (const auto &[group, names] : grouped)
        if (const auto it = t->fields.find(group); it != t->fields.end()) it->second = WithNamed(it->second, names, language);
    return Value::Of(std::move(t));
}

Value NamedFeedPlaces(const Component &component, const Value &feed, std::wstring_view language) {
    std::vector<std::wstring> modules;
    std::vector<const FeedModule *> lists;
    for (const FeedModule &m : component.feed) {
        if (m.kind == ModuleKind::Place) modules.push_back(m.id);
        if (m.kind == ModuleKind::List &&
            std::any_of(m.fields.begin(), m.fields.end(), [](const FeedModule &f) { return f.kind == ModuleKind::Place; }))
            lists.push_back(&m);
    }
    if (modules.empty() && lists.empty()) return feed;
    Value out = WithNamed(feed, modules, language);
    if (lists.empty() || !out.table()) return out;
    // A list's items, each with its place fields named.
    auto t = std::make_shared<expr::Table>(*out.table());
    for (const FeedModule *list : lists) {
        const auto it = t->fields.find(list->id);
        const expr::Table *items = it == t->fields.end() ? nullptr : it->second.table();
        if (!items) continue;
        std::vector<std::wstring> fields;
        for (const FeedModule &f : list->fields)
            if (f.kind == ModuleKind::Place) fields.push_back(f.id);
        auto named = std::make_shared<expr::Table>(*items);
        for (Value &item : named->list) item = WithNamed(item, fields, language);
        it->second = Value::Of(std::move(named));
    }
    return Value::Of(std::move(t));
}

bool IsPlaceDetail(const Value &tz, const Value &names, std::wstring *why) {
    if (!tz.nil()) {
        const bool shaped = tz.type() == Value::Type::String && !tz.string().empty() && tz.string().size() <= kMaxTimeZone &&
                            std::all_of(tz.string().begin(), tz.string().end(), [](wchar_t c) {
                                return (c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z') || (c >= L'0' && c <= L'9') || c == L'/' ||
                                       c == L'_' || c == L'+' || c == L'-';
                            });
        if (!shaped) return Refuse(why, L"tz is a time zone's IANA name, such as Asia/Shanghai");
    }
    if (!names.nil()) {
        const expr::Table *t = names.table();
        if (!t || !t->list.empty()) return Refuse(why, L"names is a table of names by language: zh-Hans, zh-Hant, ja, en");
        for (const auto &[tag, name] : t->fields) {
            const bool known = std::any_of(std::begin(places::kLanguageTags), std::end(places::kLanguageTags),
                                           [&](const wchar_t *k) { return tag == k; });
            if (!known) return Refuse(why, L"names has no " + tag + L": its languages are zh-Hans, zh-Hant, ja and en");
            if (name.type() != Value::Type::String || name.string().size() > kMaxPlaceName || !IsLine(name.string()))
                return Refuse(why, L"each of names is a line of at most 128 characters");
        }
    }
    return true;
}

}  // namespace animelogon::alc
