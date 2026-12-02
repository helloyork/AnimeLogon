#include "placesearch.h"

#include <algorithm>
#include <cmath>
#include <cwchar>
#include <optional>

#include "animelogon/text.h"
#include "json.h"

using namespace animelogon;

namespace app {

namespace {

constexpr size_t kMostFound = 20;
constexpr size_t kMostTyped = 128;  // characters of what is searched for

// One parameter of the query with its %XX escapes undone (UTF-8, as encodeURIComponent writes them);
// empty where it is not there.
std::wstring Param(const std::wstring &query, const wchar_t *name) {
    const std::wstring key = std::wstring(name) + L"=";
    for (size_t at = 0; at < query.size();) {
        const size_t end = std::min(query.find(L'&', at), query.size());
        if (query.compare(at, key.size(), key) == 0) {
            std::string bytes;
            for (size_t i = at + key.size(); i < end; ++i) {
                const wchar_t c = query[i];
                if (c == L'%' && i + 2 < end && iswxdigit(query[i + 1]) && iswxdigit(query[i + 2])) {
                    bytes += (char)wcstoul(query.substr(i + 1, 2).c_str(), nullptr, 16);
                    i += 2;
                } else {
                    bytes += c == L'+' ? std::string(" ") : ToUtf8(std::wstring(1, c));
                }
            }
            return FromUtf8(bytes);
        }
        at = end + 1;
    }
    return L"";
}

// A number the whole of `text` is; none for anything else.
std::optional<double> NumberOf(const std::wstring &text) {
    if (text.empty() || text.size() > 32) return std::nullopt;
    wchar_t *end = nullptr;
    const double v = wcstod(text.c_str(), &end);
    if (*end != 0 || !std::isfinite(v)) return std::nullopt;
    return v;
}

// A coordinate as a <place> setting keeps it: to four places, without trailing zeros.
std::wstring Coordinate(double v) {
    wchar_t text[32];
    swprintf(text, 32, L"%.4f", v);
    std::wstring s = text;
    while (s.back() == L'0') s.pop_back();
    if (s.back() == L'.') s.pop_back();
    return s == L"-0" ? L"0" : s;
}

void Write(json::Writer &w, const places::Place &p, places::Language lang) {
    // A region named as its country is (Hong Kong in Hong Kong) is said once.
    const std::wstring &region = p.region[lang], &country = p.countryNames[lang];
    w.BeginObject();
    w.Member(L"name", p.names[lang]).Member(L"region", region == country ? std::wstring() : region).Member(L"country", country);
    w.Member(L"lat", p.lat).Member(L"lon", p.lon).Member(L"tz", p.zone);
    w.Key(L"names").BeginObject();
    for (size_t l = 0; l < places::kLanguages; ++l) w.Member(places::kLanguageTags[l], p.names[l]);
    w.EndObject();
    w.Member(L"value", Coordinate(p.lat) + L"," + Coordinate(p.lon));
    w.EndObject();
}

}  // namespace

bool PlacesAnswer(const places::List &list, const std::wstring &path, const std::wstring &query, std::wstring_view language,
                  std::string *out) {
    const places::Language lang = places::LanguageOf(language);
    json::Writer w;
    if (path == L"places") {
        std::wstring typed = Param(query, L"q");
        if (typed.size() > kMostTyped) typed.resize(kMostTyped);
        const unsigned long asked = wcstoul(Param(query, L"n").c_str(), nullptr, 10);
        const size_t most = std::clamp<size_t>(asked ? asked : 8, 1, kMostFound);
        w.BeginArray();
        for (const places::Place &p : list.Search(typed, most)) Write(w, p, lang);
        w.EndArray();
    } else if (path == L"places/near") {
        const std::optional<double> lat = NumberOf(Param(query, L"lat")), lon = NumberOf(Param(query, L"lon"));
        const std::optional<places::Place> p =
            lat && lon && std::fabs(*lat) <= 90 && std::fabs(*lon) <= 180 ? list.Nearest(*lat, *lon) : std::nullopt;
        if (p) Write(w, *p, lang);
        else w.Null();
    } else {
        return false;
    }
    *out = ToUtf8(w.text());
    return true;
}

}  // namespace app
