#include "workshop_item.h"

#include <algorithm>
#include <cmath>

#include "animelogon/text.h"

#include "json.h"
#include "rating.h"

using namespace animelogon;

namespace app::workshop_item {

namespace {

constexpr Kind kKinds[] = {Kind::Theme, Kind::Component};

bool HasControl(std::wstring_view text, bool lines) {
    return std::any_of(text.begin(), text.end(), [lines](wchar_t c) {
        if (lines && (c == L'\n' || c == L'\r' || c == L'\t')) return false;
        return c < 0x20 || c == 0x7F;
    });
}

// A tag as Steam takes one: printable, without a comma, which separates tags.
bool IsTag(const std::wstring &tag) {
    return !tag.empty() && !HasControl(tag, false) && tag.find(L',') == std::wstring::npos && ToUtf8(tag).size() <= kMaxTagBytes;
}

bool AreTags(const std::vector<std::wstring> &tags) { return tags.size() <= kMaxTags && std::all_of(tags.begin(), tags.end(), IsTag); }

bool IsWhole(const Description &d) {
    return !Trim(d.title).empty() && !HasControl(d.title, false) && ToUtf8(d.title).size() <= kMaxTitleBytes &&
           !HasControl(d.description, true) && ToUtf8(d.description).size() <= kMaxDescriptionBytes &&
           (d.preview.empty() || IsPreviewName(d.preview)) && AreTags(d.tags) && AreTags(d.descriptors) && d.app.size() <= 32 &&
           !HasControl(d.app, false);
}

bool Strings(const json::Value &list, std::vector<std::wstring> *out) {
    if (!list.IsArray()) return false;
    for (const json::Value &v : list.Items()) {
        if (!v.IsString()) return false;
        out->push_back(v.Str());
    }
    return true;
}

}  // namespace

const wchar_t *NameOf(Kind kind) { return kind == Kind::Component ? L"component" : L"theme"; }
const wchar_t *TagOf(Kind kind) { return kind == Kind::Component ? L"Component" : L"Theme"; }
const wchar_t *PackageName(Kind kind) { return kind == Kind::Component ? L"component.alcomp" : L"theme.altheme"; }

bool KindOf(const std::vector<std::wstring> &tags, Kind *kind) {
    int said = 0;
    for (Kind k : kKinds)
        if (std::any_of(tags.begin(), tags.end(), [k](const std::wstring &t) { return EqualsNoCase(t, TagOf(k)); })) {
            *kind = k;
            ++said;
        }
    return said == 1;
}

bool IsPreviewName(std::wstring_view name) { return name == L"preview.jpg" || name == L"preview.png" || name == L"preview.gif"; }

const wchar_t *RatingOf(const Description &d) { return steamhelper::kRatingNames[steamhelper::RatingOf(d.tags, !d.descriptors.empty())]; }

std::string Write(const Description &d) {
    if (!IsWhole(d)) return "";
    json::Writer w;
    auto list = [&w](const wchar_t *key, const std::vector<std::wstring> &values) {
        w.Key(key).BeginArray();
        for (const std::wstring &v : values) w.String(v);
        w.EndArray();
    };
    w.BeginObject().Member(L"workshop", kVersion).Member(L"kind", NameOf(d.kind));
    w.Member(L"title", d.title).Member(L"description", d.description).Member(L"preview", d.preview);
    list(L"tags", d.tags);
    list(L"descriptors", d.descriptors);
    w.Member(L"app", d.app).EndObject();
    return ToUtf8(w.text()) + "\n";
}

Reading Read(std::string_view utf8, Description *out) {
    *out = Description();
    json::Value v;
    if (utf8.size() > kMaxBytes || !json::Parse(FromUtf8(utf8), &v) || !v.IsObject()) return Reading::Damaged;
    const double version = v[L"workshop"].Num();
    if (version < 1 || version != std::floor(version)) return Reading::Damaged;
    if (version > kVersion) return Reading::Newer;
    if (!v[L"kind"].IsString()) return Reading::Damaged;
    Description d;
    const std::wstring kind = v[L"kind"].Str();
    const auto known = std::find_if(std::begin(kKinds), std::end(kKinds), [&kind](Kind k) { return kind == NameOf(k); });
    if (known == std::end(kKinds)) return Reading::Newer;
    d.kind = *known;
    for (const auto &[key, member] : {std::pair{L"title", &d.title}, {L"description", &d.description}, {L"preview", &d.preview}, {L"app", &d.app}}) {
        if (!v[key].IsString()) return Reading::Damaged;
        *member = v[key].Str();
    }
    if (!Strings(v[L"tags"], &d.tags) || !Strings(v[L"descriptors"], &d.descriptors) || !IsWhole(d)) return Reading::Damaged;
    *out = std::move(d);
    return Reading::Ok;
}

}  // namespace app::workshop_item
