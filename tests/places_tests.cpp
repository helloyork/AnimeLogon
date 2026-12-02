// The place list as committed (res/places/places.bin, places.h): what it holds, searching it in each
// script as a person types, and the place a point is in or near.
#include "check.h"

#include <windows.h>

#include <cmath>
#include <string>
#include <tuple>
#include <vector>

#include "animelogon/places.h"

using namespace animelogon;
using places::Place;

namespace {

const places::List &Committed() {
    static const places::List list(ANIMELOGON_PLACES_FILE);
    return list;
}

// The first place found for `text`, or an empty one.
Place First(std::wstring_view text) {
    const std::vector<Place> found = Committed().Search(text, 5);
    return found.empty() ? Place() : found[0];
}

}  // namespace

TEST(PlaceListHoldsTheCitiesOfFifteenThousandAndTheSeatsOfGovernment) {
    const places::List &list = Committed();
    CHECK(!list.empty());
    CHECK(list.size() > 39000 && list.size() < 42000);
    // The build copies it beside the programs, where they read it.
    CHECK(places::List::Installed().size() == list.size());
    CHECK(places::InstalledFile().size() > 11 && places::InstalledFile().substr(places::InstalledFile().size() - 11) == L"\\places.bin");
    // A file that is not one is no list, and nothing in it is found.
    const places::List none(L"C:\\Windows\\win.ini");
    CHECK(none.empty() && none.size() == 0 && none.Search(L"Lo", 5).empty() && !none.Nearest(31.23, 121.47));
    CHECK(places::List(L"C:\\nowhere\\places.bin").empty());
}

TEST(PlacesAreNamedInEachLanguage) {
    const Place beijing = First(L"北京");
    CHECK(beijing.names[places::kEn] == L"Beijing" && beijing.names[places::kHans] == L"北京" && beijing.names[places::kHant] == L"北京" &&
          beijing.names[places::kJa] == L"北京");
    CHECK(beijing.zone == L"Asia/Shanghai" && beijing.country == L"CN" && beijing.countryNames[places::kHans] == L"中国" &&
          beijing.countryNames[places::kEn] == L"China");
    CHECK(beijing.population > 10000000 && beijing.lat > 39.8 && beijing.lat < 40.0 && beijing.lon > 116.3 && beijing.lon < 116.5);

    const Place taipei = First(L"台北");
    CHECK(taipei.names[places::kEn] == L"Taipei" && taipei.names[places::kHans] == L"台北" && taipei.names[places::kHant] == L"臺北" &&
          taipei.zone == L"Asia/Taipei" && taipei.country == L"TW");
    // Taiwan, Hong Kong and Macao as GeoNames names them, in every language.
    CHECK(taipei.countryNames[places::kHans] == L"台湾" && taipei.countryNames[places::kHant] == L"臺灣" && taipei.countryNames[places::kEn] == L"Taiwan");

    const Place tokyo = First(L"東京");
    CHECK(tokyo.names[places::kEn] == L"Tokyo" && tokyo.names[places::kJa] == L"東京" && tokyo.names[places::kHans] == L"东京" &&
          tokyo.names[places::kHant] == L"東京" && tokyo.zone == L"Asia/Tokyo" && tokyo.region[places::kJa] == L"東京都");

    const Place newYork = First(L"New York");
    CHECK(newYork.names[places::kEn] == L"New York" && newYork.names[places::kHans] == L"纽约" && newYork.names[places::kHant] == L"紐約" &&
          newYork.names[places::kJa] == L"ニューヨーク" && newYork.zone == L"America/New_York" && newYork.country == L"US" &&
          newYork.region[places::kEn] == L"New York");

    const Place london = First(L"London");
    CHECK(london.names[places::kHans] == L"伦敦" && london.names[places::kHant] == L"倫敦" && london.names[places::kJa] == L"ロンドン" &&
          london.zone == L"Europe/London" && london.country == L"GB" && london.region[places::kEn] == L"England");

    const Place mumbai = First(L"Mumbai");
    CHECK(mumbai.names[places::kHans] == L"孟买" && mumbai.names[places::kHant] == L"孟買" && mumbai.names[places::kJa] == L"ムンバイ" &&
          mumbai.zone == L"Asia/Kolkata");

    // Corrected: GeoNames has 「玉山」 among Kunshan's names, and 「崑山」 as Simplified; the provinces of
    // China drop their suffixes.
    const Place kunshan = First(L"Kunshan");
    CHECK(kunshan.names[places::kHans] == L"昆山" && kunshan.names[places::kHant] == L"崑山" && kunshan.region[places::kHans] == L"江苏" &&
          kunshan.region[places::kHant] == L"江蘇");
    // A place without a name in a language shows its English one there.
    const Place giza = First(L"ギーザ");
    CHECK(giza.names[places::kEn] == L"Giza");
}

TEST(PlacesAreFoundByTheStartOfAnyOfTheirNames) {
    const places::List &list = Committed();
    // In either Chinese script, whichever the place's name is written in.
    for (const wchar_t *typed : {L"台北", L"臺北", L"台北市", L"臺北市", L"Taip", L"taipei", L"ＴＡＩＰＥＩ"})
        CHECK(First(typed).names[places::kEn] == L"Taipei");
    for (const wchar_t *typed : {L"东京", L"東京"}) CHECK(First(typed).names[places::kEn] == L"Tokyo");
    CHECK(First(L"ニューヨ").names[places::kEn] == L"New York");
    CHECK(First(L"纽").names[places::kEn] == L"New York" && First(L"紐約").names[places::kEn] == L"New York");
    CHECK(First(L"new york").names[places::kEn] == L"New York" && First(L"NEW Y").names[places::kEn] == L"New York");
    // GeoNames' own name and its ASCII form, besides the English one.
    for (const wchar_t *typed : {L"Cologne", L"Köln", L"koln", L"KÖLN"})
        CHECK(First(typed).names[places::kEn] == L"Cologne");
    CHECK(First(L"Sao Paulo").names[places::kEn] == L"São Paulo" && First(L"são").names[places::kEn] == L"São Paulo");
    CHECK(First(L"昆山市").names[places::kHans] == L"昆山" && First(L"崑山").names[places::kHans] == L"昆山");
    CHECK(First(L"  Mumbai ").names[places::kEn] == L"Mumbai" && First(L"孟買").names[places::kEn] == L"Mumbai");

    // The most populous first, as many as asked for; each place once, though several of its names match.
    const std::vector<Place> londons = list.Search(L"London", 10);
    CHECK(londons.size() >= 2 && londons[0].country == L"GB" && londons[1].country == L"CA");
    const std::vector<Place> sans = list.Search(L"San", 8);
    CHECK(sans.size() == 8);
    for (size_t i = 1; i < sans.size(); ++i) CHECK(sans[i - 1].population >= sans[i].population);
    const std::vector<Place> shanghais = list.Search(L"上海", 20);
    size_t shanghai = 0;
    for (const Place &p : shanghais) shanghai += p.names[places::kEn] == L"Shanghai";
    CHECK(shanghai == 1);
    CHECK(list.Search(L"", 5).empty() && list.Search(L"   ", 5).empty() && list.Search(L"Lo", 0).empty());
    CHECK(list.Search(L"qqqqzz", 5).empty());
}

TEST(APointIsNamedByThePlaceItIsInOrNear) {
    const places::List &list = Committed();
    // A place's own coordinates give it, even where a larger place is near (as kept when it is chosen).
    const Place huangpu = First(L"黄浦");
    CHECK(huangpu.names[places::kEn] == L"Huangpu");
    const auto again = list.Nearest(huangpu.lat, huangpu.lon);
    CHECK(again && again->names[places::kEn] == L"Huangpu");
    // A city's coordinates typed to two places: the city, not the district nearer to them.
    const auto shanghai = list.Nearest(31.23, 121.47);
    CHECK(shanghai && shanghai->names[places::kEn] == L"Shanghai" && shanghai->zone == L"Asia/Shanghai");
    for (const auto &[lat, lon, name] : {std::tuple{35.68, 139.69, L"Tokyo"}, std::tuple{40.71, -74.01, L"New York"},
                                         std::tuple{51.51, -0.13, L"London"}, std::tuple{39.90, 116.40, L"Beijing"},
                                         std::tuple{25.03, 121.56, L"Taipei"}, std::tuple{19.08, 72.88, L"Mumbai"},
                                         std::tuple{31.38, 120.95, L"Kunshan"}}) {
        const auto p = list.Nearest(lat, lon);
        CHECK(p && p->names[places::kEn] == name);
    }
    // Asked again, the same (it remembers what it found lately).
    CHECK(list.Nearest(31.23, 121.47)->names[places::kEn] == L"Shanghai");
    // Out at sea, the nearest place there is, however far.
    const auto sea = list.Nearest(0, -160);
    CHECK(sea && !sea->zone.empty());
    CHECK(!list.Nearest(NAN, 0));
}

TEST(LanguageTagsTakeTheirNames) {
    CHECK(places::LanguageOf(L"zh-CN") == places::kHans && places::LanguageOf(L"zh-SG") == places::kHans && places::LanguageOf(L"zh") == places::kHans);
    CHECK(places::LanguageOf(L"zh-Hans") == places::kHans && places::LanguageOf(L"zh_cn") == places::kHans);
    CHECK(places::LanguageOf(L"zh-TW") == places::kHant && places::LanguageOf(L"zh-HK") == places::kHant && places::LanguageOf(L"zh-MO") == places::kHant);
    CHECK(places::LanguageOf(L"zh-Hant") == places::kHant && places::LanguageOf(L"zh-Hant-CN") == places::kHant);
    CHECK(places::LanguageOf(L"ja") == places::kJa && places::LanguageOf(L"ja-JP") == places::kJa);
    for (const wchar_t *other : {L"en-US", L"en", L"ko-KR", L"fr-FR", L"", L"jav"}) CHECK(places::LanguageOf(other) == places::kEn);
    CHECK(std::wstring(places::kLanguageTags[places::kHant]) == L"zh-Hant");
}
