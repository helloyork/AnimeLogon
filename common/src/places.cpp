#include "animelogon/places.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <mutex>

#include "animelogon/paths.h"
#include "animelogon/text.h"

namespace animelogon::places {

const wchar_t *const kLanguageTags[kLanguages] = {L"zh-Hans", L"zh-Hant", L"ja", L"en"};

namespace {

// The file's first line; the text after it, up to a NUL byte, says where the data is from
// (tools/places/places.py HEADER).
constexpr char kSignature[] = "AnimeLogon places 1\n";
constexpr size_t kMostFile = 16u << 20;      // bytes of places.bin read at most
constexpr size_t kMostData = 64u << 20;      // bytes it may unpack to
constexpr DWORD kLzms = 5;                   // COMPRESS_ALGORITHM_LZMS (compressapi.h)
constexpr double kScale = 1e4;               // coordinates are kept as degrees x 10^4
constexpr double kNearEnough = 5;            // km farther than the nearest place a larger one may be (Nearest)

// The text fields of each place, in the file's order.
enum Field : size_t { kEnglish, kOwn, kAscii, kSimplified, kTraditional, kJapanese, kFields };

bool ReadAll(const std::wstring &file, std::string *out) {
    HANDLE h = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size{};
    bool ok = GetFileSizeEx(h, &size) && size.QuadPart > 0 && (uint64_t)size.QuadPart <= kMostFile;
    if (ok) {
        out->resize((size_t)size.QuadPart);
        DWORD read = 0;
        ok = ReadFile(h, out->data(), (DWORD)out->size(), &read, nullptr) && read == out->size();
    }
    CloseHandle(h);
    return ok;
}

// LZMS in the Compression API's buffer mode, through cabinet.dll from System32, loaded the first time
// it is needed rather than linked: most programs never read a place.
bool Unpack(std::string_view packed, size_t size, std::string *out) {
    using Create = BOOL(WINAPI *)(DWORD, void *, void **);
    using Decompress = BOOL(WINAPI *)(void *, const void *, SIZE_T, void *, SIZE_T, SIZE_T *);
    using Close = BOOL(WINAPI *)(void *);
    static const HMODULE cabinet = LoadLibraryExW(L"cabinet.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!cabinet) return false;
    const auto create = reinterpret_cast<Create>(GetProcAddress(cabinet, "CreateDecompressor"));
    const auto decompress = reinterpret_cast<Decompress>(GetProcAddress(cabinet, "Decompress"));
    const auto close = reinterpret_cast<Close>(GetProcAddress(cabinet, "CloseDecompressor"));
    void *handle = nullptr;
    if (!create || !decompress || !close || !create(kLzms, nullptr, &handle)) return false;
    out->resize(size);
    SIZE_T made = 0;
    const bool ok = decompress(handle, packed.data(), packed.size(), out->data(), out->size(), &made) && made == size;
    close(handle);
    return ok;
}

// Reads the data's numbers and strings in turn; `ok` turns false, and stays so, at anything that runs
// past its end.
struct Cursor {
    const char *base, *p, *end;
    bool ok = true;

    uint64_t Number() {
        uint64_t value = 0;
        for (int shift = 0; shift < 64; shift += 7) {
            if (p >= end) break;
            const uint8_t b = (uint8_t)*p++;
            value |= uint64_t(b & 0x7F) << shift;
            if (!(b & 0x80)) return value;
        }
        ok = false;
        return 0;
    }
    // A zigzagged number: 0, 1, 2, 3 for 0, -1, 1, -2.
    int64_t Signed() {
        const uint64_t n = Number();
        return n & 1 ? -(int64_t)(n >> 1) - 1 : (int64_t)(n >> 1);
    }
    // Where a string starts in the data; it ends at its NUL.
    uint32_t String() {
        const void *nul = p < end ? std::memchr(p, 0, end - p) : nullptr;
        if (!nul) {
            ok = false;
            return 0;
        }
        const uint32_t at = (uint32_t)(p - base);
        p = (const char *)nul + 1;
        return at;
    }
};

std::wstring Map(std::wstring_view text, const wchar_t *locale, DWORD flags) {
    if (text.empty()) return {};
    const int n = LCMapStringEx(locale, flags, text.data(), (int)text.size(), nullptr, 0, nullptr, nullptr, 0);
    if (n <= 0) return std::wstring(text);
    std::wstring out(n, L'\0');
    LCMapStringEx(locale, flags, text.data(), (int)text.size(), out.data(), n, nullptr, nullptr, 0);
    return out;
}

// How a name and what is typed are compared: full-width letters as plain ones and half-width katakana
// as full-width ones, accents left off (Köln as Koln, São as Sao), in lower case.
std::wstring Fold(std::wstring_view text) {
    if (text.empty()) return {};
    constexpr DWORD kFlags = MAP_FOLDCZONE | MAP_COMPOSITE;
    const int n = FoldStringW(kFlags, text.data(), (int)text.size(), nullptr, 0);
    std::wstring folded(std::max(n, 0), L'\0');
    if (n <= 0 || FoldStringW(kFlags, text.data(), (int)text.size(), folded.data(), n) != n) folded.assign(text);
    folded.erase(std::remove_if(folded.begin(), folded.end(), [](wchar_t c) { return c >= 0x0300 && c <= 0x036F; }), folded.end());
    return Map(folded, LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE);
}

}  // namespace

Language LanguageOf(std::wstring_view tag) {
    std::wstring t(tag);
    for (wchar_t &c : t) c = c == L'_' ? L'-' : (wchar_t)towlower(c);
    if (t == L"ja" || t.rfind(L"ja-", 0) == 0) return kJa;
    if (t != L"zh" && t.rfind(L"zh-", 0) != 0) return kEn;
    // zh-Hant, zh-Hant-*, zh-TW, zh-HK, zh-MO: Traditional; any other Chinese: Simplified.
    size_t at = 0;
    while (at < t.size()) {
        const size_t end = std::min(t.find(L'-', at), t.size());
        const std::wstring_view part(t.data() + at, end - at);
        if (part == L"hant" || part == L"tw" || part == L"hk" || part == L"mo") return kHant;
        if (part == L"hans") return kHans;
        at = end + 1;
    }
    return kHans;
}

std::wstring InstalledFile() { return paths::ModuleDir() + L"places.bin"; }

struct List::Data {
    std::string data;  // the data unpacked; strings are offsets into it
    std::vector<uint32_t> zones;
    struct Country {
        uint32_t code = 0;
        std::array<uint32_t, kLanguages> names{};
    };
    std::vector<Country> countries;
    struct Region {
        uint32_t country = 0;
        std::array<uint32_t, kLanguages> names{};
    };
    std::vector<Region> regions;
    std::vector<int32_t> lat, lon;
    std::vector<uint32_t> population;
    std::vector<uint16_t> zone, region;
    std::array<std::vector<uint32_t>, kFields> text;

    // What Search compares, made the first time it is asked: each place's names folded, one after the
    // other, each by where it starts and how long it is.
    struct Key {
        uint32_t at, length, place;
    };
    mutable std::once_flag indexed;
    mutable std::wstring keys;
    mutable std::vector<Key> index;
    // The places Nearest found lately, by the point asked for (in degrees x 10^6).
    mutable std::mutex nearLock;
    mutable std::map<std::pair<int64_t, int64_t>, uint32_t> recent;

    std::string_view At(uint32_t at) const { return std::string_view(data.c_str() + at); }
    std::wstring Wide(uint32_t at) const { return FromUtf8(At(at)); }

    bool Read(const std::string &file);
    Names NamesOf(uint32_t hans, uint32_t hant, uint32_t ja, uint32_t en) const;
    Place PlaceAt(uint32_t i) const;
    void Index() const;
};

bool List::Data::Read(const std::string &file) {
    // The text that says what the file is, then the size the data unpacks to, then the data packed.
    const size_t header = file.compare(0, sizeof kSignature - 1, kSignature) == 0 ? file.find('\0') : std::string::npos;
    if (header == std::string::npos || header > 4096 || file.size() < header + 5) return false;
    uint32_t size = 0;
    std::memcpy(&size, file.data() + header + 1, 4);
    if (size < 4 || size > kMostData || !Unpack(std::string_view(file).substr(header + 5), size, &data)) return false;
    if (data.compare(0, 4, "ALPL") != 0) return false;

    Cursor c{data.data(), data.data() + 4, data.data() + data.size()};
    if (c.Number() != 1) return false;  // a later version of the file, which this cannot read
    const uint64_t zoneCount = c.Number(), countryCount = c.Number(), regionCount = c.Number(), placeCount = c.Number();
    if (!c.ok || zoneCount >= 0xFFFF || countryCount >= 0xFFFF || regionCount >= 0xFFFF || placeCount > data.size()) return false;
    zones.resize((size_t)zoneCount);
    for (uint32_t &z : zones) z = c.String();
    countries.resize((size_t)countryCount);
    for (Country &country : countries) {
        country.code = c.String();
        for (uint32_t &n : country.names) n = c.String();
    }
    regions.resize((size_t)regionCount);
    std::vector<uint64_t> sizes(regions.size());
    uint64_t counted = 0;
    for (size_t r = 0; r < regions.size(); ++r) {
        regions[r].country = (uint32_t)c.Number();
        sizes[r] = c.Number();
        counted += sizes[r];
        if (regions[r].country >= countries.size()) return false;
    }
    if (!c.ok || counted != placeCount) return false;
    for (Region &r : regions)
        for (uint32_t &n : r.names) n = c.String();

    const size_t n = (size_t)placeCount;
    lat.resize(n), lon.resize(n), population.resize(n), zone.resize(n), region.resize(n);
    for (size_t r = 0, i = 0; r < regions.size(); ++r)
        for (uint64_t k = 0; k < sizes[r]; ++k) region[i++] = (uint16_t)r;
    int64_t y = 0, x = 0;
    for (size_t i = 0; i < n; ++i) {
        y += c.Signed();
        x += c.Signed();
        if (y < -90 * kScale || y > 90 * kScale || x < -180 * kScale || x > 180 * kScale) return false;
        lat[i] = (int32_t)y, lon[i] = (int32_t)x;
    }
    // A region's first place's population, then each one's difference from the place before it.
    for (size_t i = 0; i < n; ++i) {
        const uint64_t v = c.Number();
        const bool first = i == 0 || region[i] != region[i - 1];
        const uint64_t people = first ? v : population[i - 1] - std::min<uint64_t>(v, population[i - 1]);
        population[i] = (uint32_t)std::min<uint64_t>(people, UINT32_MAX);
    }
    for (size_t i = 0; i < n; ++i) {
        const uint64_t z = c.Number();
        if (z >= zones.size()) return false;
        zone[i] = (uint16_t)z;
    }
    for (std::vector<uint32_t> &field : text) {
        field.resize(n);
        for (uint32_t &t : field) t = c.String();
    }
    return c.ok && c.p == c.end;
}

Names List::Data::NamesOf(uint32_t hans, uint32_t hant, uint32_t ja, uint32_t en) const {
    Names names;
    names[kEn] = Wide(en);
    names[kHans] = Wide(hans);
    names[kHant] = Wide(hant);
    names[kJa] = Wide(ja);
    // An empty Traditional name is the same as the Simplified one; a language the place has no name in
    // shows the English one.
    if (names[kHant].empty()) names[kHant] = names[kHans];
    if (names[kHans].empty()) names[kHans] = names[kHant];
    for (Language l : {kHans, kHant, kJa})
        if (names[l].empty()) names[l] = names[kEn];
    return names;
}

Place List::Data::PlaceAt(uint32_t i) const {
    Place p;
    p.lat = lat[i] / kScale;
    p.lon = lon[i] / kScale;
    p.population = population[i];
    p.zone = Wide(zones[zone[i]]);
    const Region &r = regions[region[i]];
    const Country &country = countries[r.country];
    p.country = Wide(country.code);
    p.names = NamesOf(text[kSimplified][i], text[kTraditional][i], text[kJapanese][i], text[kEnglish][i]);
    p.region = NamesOf(r.names[kHans], r.names[kHant], r.names[kJa], r.names[kEn]);
    p.countryNames = NamesOf(country.names[kHans], country.names[kHant], country.names[kJa], country.names[kEn]);
    return p;
}

void List::Data::Index() const {
    // Every name of every place, one to a line, folded all at once: folding may change a name's length
    // (half-width katakana), so the lines are found again afterwards.
    std::wstring all;
    std::vector<uint32_t> owners;
    for (uint32_t i = 0; i < (uint32_t)lat.size(); ++i)
        for (Field f : {kEnglish, kOwn, kAscii, kSimplified, kTraditional, kJapanese}) {
            const std::string_view name = At(text[f][i]);
            if (name.empty()) continue;
            all += FromUtf8(name);
            all += L'\n';
            owners.push_back(i);
        }
    keys = Fold(all);
    size_t at = 0;
    for (uint32_t owner : owners) {
        const size_t end = keys.find(L'\n', at);
        if (end == std::wstring::npos) break;
        index.push_back({(uint32_t)at, (uint32_t)(end - at), owner});
        at = end + 1;
    }
}

const List &List::Installed() {
    static const List list(InstalledFile());
    return list;
}

List::List(const std::wstring &file) : d_(std::make_unique<Data>()) {
    std::string bytes;
    if (!ReadAll(file, &bytes) || !d_->Read(bytes)) d_ = std::make_unique<Data>();
}

List::~List() = default;

bool List::empty() const { return d_->lat.empty(); }
size_t List::size() const { return d_->lat.size(); }

std::vector<Place> List::Search(std::wstring_view text, size_t most) const {
    const size_t first = text.find_first_not_of(L" \t　"), last = text.find_last_not_of(L" \t　");
    if (empty() || most == 0 || first == std::wstring_view::npos) return {};
    const std::wstring typed(text.substr(first, last - first + 1));
    std::call_once(d_->indexed, [this] { d_->Index(); });

    // What is typed as typed, and in Simplified and in Traditional Chinese; and each without a trailing
    // 「市」 or 「区」, which the names drop.
    std::vector<std::wstring> wanted;
    for (const std::wstring &w : {typed, Map(typed, L"zh-CN", LCMAP_SIMPLIFIED_CHINESE), Map(typed, L"zh-TW", LCMAP_TRADITIONAL_CHINESE)}) {
        const std::wstring folded = Fold(w);
        if (std::find(wanted.begin(), wanted.end(), folded) == wanted.end()) wanted.push_back(folded);
    }
    for (size_t i = 0, n = wanted.size(); i < n; ++i) {
        const std::wstring &w = wanted[i];
        if (w.size() > 2 && (w.back() == L'市' || w.back() == L'区' || w.back() == L'區')) wanted.push_back(w.substr(0, w.size() - 1));
    }

    std::vector<uint32_t> found;
    uint32_t previous = UINT32_MAX;
    for (const Data::Key &k : d_->index) {
        if (k.place == previous) continue;
        const std::wstring_view key(d_->keys.data() + k.at, k.length);
        for (const std::wstring &w : wanted)
            if (key.size() >= w.size() && key.compare(0, w.size(), w) == 0) {
                found.push_back(previous = k.place);
                break;
            }
    }
    const auto larger = [this](uint32_t a, uint32_t b) {
        return d_->population[a] != d_->population[b] ? d_->population[a] > d_->population[b] : a < b;
    };
    const size_t shown = std::min(most, found.size());
    std::partial_sort(found.begin(), found.begin() + shown, found.end(), larger);
    std::vector<Place> places;
    for (size_t i = 0; i < shown; ++i) places.push_back(d_->PlaceAt(found[i]));
    return places;
}

std::optional<Place> List::Nearest(double lat, double lon) const {
    if (empty() || !std::isfinite(lat) || !std::isfinite(lon)) return std::nullopt;
    const std::pair<int64_t, int64_t> asked(std::llround(lat * 1e6), std::llround(lon * 1e6));
    {
        std::lock_guard<std::mutex> hold(d_->nearLock);
        if (const auto it = d_->recent.find(asked); it != d_->recent.end()) return d_->PlaceAt(it->second);
    }
    // Each place's distance, by the haversine formula, in kilometres.
    constexpr double kRadians = 3.14159265358979323846 / 180, kEarth = 6371.0088;
    const double phi = lat * kRadians, cosPhi = std::cos(phi);
    const uint32_t n = (uint32_t)d_->lat.size();
    std::vector<double> km(n);
    uint32_t nearest = 0;
    for (uint32_t i = 0; i < n; ++i) {
        const double p = d_->lat[i] / kScale * kRadians, l = d_->lon[i] / kScale * kRadians;
        const double a = std::sin((p - phi) / 2), b = std::sin((l - lon * kRadians) / 2);
        km[i] = 2 * kEarth * std::asin(std::min(1.0, std::sqrt(a * a + cosPhi * std::cos(p) * b * b)));
        if (km[i] < km[nearest] || (km[i] == km[nearest] && d_->population[i] > d_->population[nearest])) nearest = i;
    }
    // A point that is not a place's own is named by the most populous place hardly farther than the
    // nearest: a city's coordinates typed to two places fall nearer some district of it than its own
    // point (31.23,121.47 is 1.2 km from Huangpu and 1.4 km from Shanghai), and it is the city that is
    // meant, as a suburb is where it is the nearest by more than that.
    uint32_t best = nearest;
    if (km[nearest] > 0.001)
        for (uint32_t i = 0; i < n; ++i)
            if (km[i] <= km[nearest] + kNearEnough && d_->population[i] > d_->population[best]) best = i;
    std::lock_guard<std::mutex> hold(d_->nearLock);
    if (d_->recent.size() >= 256) d_->recent.clear();
    d_->recent[asked] = best;
    return d_->PlaceAt(best);
}

}  // namespace animelogon::places
