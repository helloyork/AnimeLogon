// The places AnimeLogon knows by name, so that a component's <place> can be chosen by searching for a
// city and knows its time zone: about 40,000 of them -- every place of 15,000 people or more, and every
// seat of government -- each with its names in Simplified Chinese, Traditional Chinese, Japanese and
// English, coordinates, population, first-level region, country and IANA time zone.
//
// The data is GeoNames' (https://www.geonames.org/, CC BY 4.0), chosen and named by
// tools/places/places.py into res/places/places.bin; that script's notes say how the names are chosen
// and how the file is laid out. The build copies the file beside the programs, and install.exe puts it
// beside them in the install directory, so that it costs no program anything until one asks for a
// place: then it is read once (about 0.8 MB, about 3.5 MB once unpacked) and kept.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace animelogon::places {

// The languages a place is named in, in the order Names keeps them, and their tags.
enum Language : size_t { kHans, kHant, kJa, kEn, kLanguages };
extern const wchar_t *const kLanguageTags[kLanguages];  // zh-Hans, zh-Hant, ja, en
using Names = std::array<std::wstring, kLanguages>;

// Which of a place's names a language takes, by its tag (zh-CN, ja-JP): Simplified Chinese for zh-CN,
// zh-SG and zh-Hans, Traditional for zh-TW, zh-HK, zh-MO and zh-Hant, Japanese for ja, English for any
// other language.
Language LanguageOf(std::wstring_view tag);

// The file a program reads: places.bin in its own directory.
std::wstring InstalledFile();

struct Place {
    double lat = 0, lon = 0;  // degrees, to four places
    uint32_t population = 0;
    std::wstring zone;     // its IANA time zone, such as Asia/Shanghai
    std::wstring country;  // its country's ISO 3166 code, such as CN
    // Its names, each language's. One it has no name in has its English name instead (and Simplified
    // and Traditional Chinese each have the other's first).
    Names names;
    // Its first-level region's and its country's names the same way; the region's are all empty where
    // the place is in none GeoNames knows.
    Names region;
    Names countryNames;
};

class List {
public:
    // The list beside the running program (InstalledFile), read the first time any part of the program
    // asks for it, and kept; empty where it is missing or cannot be read.
    static const List &Installed();
    // The list in `file`, read now; empty where it cannot be read.
    explicit List(const std::wstring &file);
    ~List();
    List(const List &) = delete;
    List &operator=(const List &) = delete;

    bool empty() const;
    size_t size() const;

    // The places one of whose names starts with `text`, the most populous first, at most `most`: any of
    // its four names, GeoNames' own name for it (Köln) and that name's ASCII form (Koeln). Letters match
    // in either case, with or without accents, full-width or not (「koln」 finds Köln), and Chinese in
    // either script, so that 「台北」 finds 臺北 and
    // 「东京」 東京; a trailing 「市」 or 「区」 is not needed to match, nor in the way where the place's
    // name has none (「昆山市」 finds 昆山). Empty for empty text.
    std::vector<Place> Search(std::wstring_view text, size_t most) const;
    // The place a point is in or near: the place at those coordinates where there is one (as a place
    // chosen from Search is kept: by its coordinates); else the nearest, unless one more populous is no
    // more than 5 km farther, as a city's own point often is from coordinates typed for it (then the
    // most populous of those). None where the list is empty.
    std::optional<Place> Nearest(double lat, double lon) const;

private:
    struct Data;
    std::unique_ptr<Data> d_;
};

}  // namespace animelogon::places
