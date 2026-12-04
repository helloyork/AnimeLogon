// The place list as committed (res/places/places.bin, places.h): what it holds, searching it in each
// script as a person types, and the place a point is in or near; the values of <place> settings and
// Feed modules made from it (alcplaces.h); and the settings app's answers to its page's search
// (app/src/placesearch.h).
#include "check.h"

#include <windows.h>

#include <cmath>
#include <memory>
#include <string>
#include <tuple>
#include <vector>

#include "animelogon/alcplaces.h"
#include "animelogon/alcrender.h"
#include "animelogon/places.h"
#include "animelogon/text.h"
#include "boxes.h"
#include "json.h"
#include "placesearch.h"

using namespace animelogon;
using expr::Value;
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

namespace {

// A world clock of sorts: two place settings (one in a group), a Feed place and a list with places.
const wchar_t *const kWorld = LR"(<meta format="2" name="World"/>
<settings>
  <place id="city" label="City" default="51.51,-0.13"/>
  <group id="more" label="More">
    <place id="other" label="Other" default="35.68,139.69"/>
  </group>
</settings>
<feed>
  <place id="home" label="Home"/>
  <place id="office" label="Office"/>
  <list id="trips" label="Trips">
    <text id="title" label="Title"/>
    <place id="where" label="Where"/>
  </list>
</feed>
<div>
  <p>{Settings.city.name} {Settings.city.tz} {Settings.more.other.name} {Settings.city.names["zh-Hant"]}</p>
  <p>{Feed.home.name} {Feed.home.tz} {Feed.office.name} {Feed.office.tz}</p>
  <p>{Feed.trips[1].where.name} {Feed.trips[1].where.tz}</p>
</div>
)";

std::shared_ptr<const alc::Component> World() {
    auto c = std::make_shared<alc::Component>();
    std::wstring error;
    if (!alc::Parse(ToUtf8(kWorld), c.get(), &error)) std::printf("  %ls\n", error.c_str());
    return c;
}

Value Str(const std::wstring &s) { return Value::String(s); }
Value Num(double n) { return Value::Number(n); }
Value Map(std::map<std::wstring, Value, std::less<>> fields) {
    expr::Table t;
    t.fields = std::move(fields);
    return Value::Of(std::make_shared<const expr::Table>(std::move(t)));
}
Value List(std::vector<Value> items) {
    expr::Table t;
    t.list = std::move(items);
    return Value::Of(std::make_shared<const expr::Table>(std::move(t)));
}
Value NewYorkNames() {
    return Map({{L"zh-Hans", Str(L"纽约")}, {L"zh-Hant", Str(L"紐約")}, {L"ja", Str(L"ニューヨーク")}, {L"en", Str(L"New York")}});
}

// What the World component's markup reads, its lock screen's language `locale`, with New York chosen on
// the Feed page in Simplified Chinese, an office given by the person's own name and coordinates alone,
// and a trip to coordinates alone.
std::wstring WorldWords(const wchar_t *locale) {
    const Value store = Map({
        {L"home", Map({{L"lat", Num(40.7143)}, {L"lon", Num(-74.006)}, {L"name", Str(L"纽约")}, {L"tz", Str(L"America/New_York")},
                       {L"names", NewYorkNames()}})},
        {L"office", Map({{L"lat", Num(31.23)}, {L"lon", Num(121.47)}, {L"name", Str(L"Office")}})},
        {L"trips", List({Map({{L"title", Str(L"Spring")}, {L"where", Map({{L"lat", Num(35.68)}, {L"lon", Num(139.69)}})}})})},
    });
    alc::Moment m;
    m.format = RegionalFormat{locale, L"H:mm", L"yyyy-MM-dd"};
    m.store = &store;
    return boxes::Words(alc::Instance(World(), {}).Render(m));
}

}  // namespace

TEST(APlaceSettingHasItsPlacesTimeZoneAndNames) {
    const auto c = World();
    const alc::Setting *city = c->FindSetting(L"city");
    CHECK(city && city->kind == alc::SettingKind::Place);
    if (!city) return;
    // The default: London, by its coordinates as they were.
    const Value v = alc::ValueOf(*city, nullptr);
    const expr::Table *t = v.table();
    CHECK(t && t->Field(L"lat").number() == 51.51 && t->Field(L"lon").number() == -0.13 && t->Field(L"id").string() == L"51.51,-0.13");
    if (!t) return;
    CHECK(t->Field(L"tz").string() == L"Europe/London" && t->Field(L"name").string() == L"London");
    const expr::Table *names = t->Field(L"names").table();
    CHECK(names && names->fields.size() == 4 && names->Field(L"zh-Hans").string() == L"伦敦" && names->Field(L"zh-Hant").string() == L"倫敦" &&
          names->Field(L"ja").string() == L"ロンドン" && names->Field(L"en").string() == L"London");
    // Its name in the language asked for.
    CHECK(alc::ValueOf(*city, nullptr, L"zh-CN").table()->Field(L"name").string() == L"伦敦");
    CHECK(alc::ValueOf(*city, nullptr, L"zh-TW").table()->Field(L"name").string() == L"倫敦");
    // Coordinates typed near a city: the city's, as a place chosen by searching keeps its own.
    const std::wstring typed = L"40.71,-74.01";
    const Value newYork = alc::ValueOf(*city, &typed, L"ja-JP");
    CHECK(newYork.table()->Field(L"tz").string() == L"America/New_York" && newYork.table()->Field(L"name").string() == L"ニューヨーク");
    CHECK(newYork.table()->Field(L"id").string() == L"40.71,-74.01");
    const Place chosen = Committed().Search(L"Mumbai", 1)[0];
    const std::wstring kept = std::to_wstring(chosen.lat) + L"," + std::to_wstring(chosen.lon);
    CHECK(alc::ValueOf(*city, &kept, L"zh-CN").table()->Field(L"name").string() == L"孟买");
}

TEST(AFeedPlaceMayKeepItsTimeZoneAndNames) {
    const auto c = World();
    const alc::FeedModule *home = alc::FindModule(c->feed, L"home");
    CHECK(home != nullptr);
    if (!home) return;
    auto ok = [&](const Value &v) { return alc::IsModuleValue(*home, v, nullptr); };
    CHECK(ok(Map({{L"lat", Num(40.7143)}, {L"lon", Num(-74.006)}, {L"name", Str(L"纽约")}, {L"tz", Str(L"America/New_York")}, {L"names", NewYorkNames()}})));
    CHECK(ok(Map({{L"lat", Num(40.7143)}, {L"lon", Num(-74.006)}, {L"tz", Str(L"Etc/GMT+5")}})));
    CHECK(ok(Map({{L"lat", Num(40.7143)}, {L"lon", Num(-74.006)}, {L"names", Map({{L"en", Str(L"New York")}})}})));
    CHECK(ok(Map({{L"lat", Num(1)}, {L"lon", Num(2)}})));
    // A time zone is an IANA name.
    for (const Value &tz : {Str(L"America New York"), Str(L""), Num(5), Str(std::wstring(65, L'a')), Str(L"Asia/上海")})
        CHECK(!ok(Map({{L"lat", Num(1)}, {L"lon", Num(2)}, {L"tz", tz}})));
    // Names are by the four languages, each a line.
    for (const Value &names : {Map({{L"fr", Str(L"New York")}}), List({Str(L"New York")}), Map({{L"en", Num(1)}}),
                               Map({{L"en", Str(L"New\nYork")}}), Map({{L"ja", Str(std::wstring(129, L'a'))}}), Str(L"New York")})
        CHECK(!ok(Map({{L"lat", Num(1)}, {L"lon", Num(2)}, {L"names", names}})));
    CHECK(!ok(Map({{L"lat", Num(1)}, {L"lon", Num(2)}, {L"zoom", Num(3)}})));
    std::wstring why;
    alc::IsModuleValue(*home, Map({{L"lat", Num(1)}, {L"lon", Num(2)}, {L"tz", Num(5)}}), &why);
    CHECK(why.find(L"tz") != std::wstring::npos);
}

TEST(APlaceIsNamedInTheLockScreensLanguage) {
    // A place's own name follows the language, in Settings and in the Feed; a name of the person's own
    // stays; a place given by coordinates alone takes the time zone and names of the place there.
    CHECK(WorldWords(L"en-US") == L"London Europe/London Tokyo 倫敦|New York America/New_York Office Asia/Shanghai|Tokyo Asia/Tokyo");
    CHECK(WorldWords(L"ja-JP") == L"ロンドン Europe/London 東京 倫敦|ニューヨーク America/New_York Office Asia/Shanghai|東京 Asia/Tokyo");
    CHECK(WorldWords(L"zh-CN") == L"伦敦 Europe/London 东京 倫敦|纽约 America/New_York Office Asia/Shanghai|东京 Asia/Tokyo");
    CHECK(WorldWords(L"zh-TW") == L"倫敦 Europe/London 東京 倫敦|紐約 America/New_York Office Asia/Shanghai|東京 Asia/Tokyo");
    // A language with none of its own names: English.
    CHECK(WorldWords(L"ko-KR") == L"London Europe/London Tokyo 倫敦|New York America/New_York Office Asia/Shanghai|Tokyo Asia/Tokyo");

    // The same for the Feed alone, as a frontend script reads it.
    const auto c = World();
    const Value feed = Map({{L"home", Map({{L"lat", Num(40.7143)}, {L"lon", Num(-74.006)}, {L"name", Str(L"New York")}})}});
    const Value named = alc::NamedFeedPlaces(*c, feed, L"zh-TW");
    const expr::Table *home = named.table() ? named.table()->Field(L"home").table() : nullptr;
    CHECK(home && home->Field(L"name").string() == L"紐約" && home->Field(L"tz").string() == L"America/New_York" &&
          home->Field(L"names").table() && home->Field(L"lat").number() == 40.7143);
    // A component without places: its tables as they were.
    alc::Component plain;
    CHECK(alc::NamedFeedPlaces(plain, feed, L"ja").table() == feed.table() && alc::NamedPlaces(plain, feed, L"ja").table() == feed.table());
}

TEST(TheSettingsPageFindsPlacesInItsLanguage) {
    const places::List &list = Committed();
    std::string out;
    json::Value j;
    // 台北, as encodeURIComponent writes it, in English.
    CHECK(app::PlacesAnswer(list, L"places", L"q=%E5%8F%B0%E5%8C%97&n=3", L"en", &out));
    CHECK(json::Parse(FromUtf8(out), &j) && j.IsArray() && j.size() >= 1 && j.size() <= 3);
    const json::Value &taipei = j[size_t(0)];
    CHECK(taipei[L"name"].Str() == L"Taipei" && taipei[L"country"].Str() == L"Taiwan" && taipei[L"tz"].Str() == L"Asia/Taipei");
    CHECK(taipei[L"names"][L"zh-Hant"].Str() == L"臺北" && taipei[L"names"][L"zh-Hans"].Str() == L"台北" && taipei[L"names"].Members().size() == 4);
    CHECK(taipei[L"lat"].Num() > 25 && taipei[L"lat"].Num() < 25.1 && taipei[L"value"].Str().find(L',') != std::wstring::npos);
    // The value a setting keeps names the same place again.
    const std::wstring value = taipei[L"value"].Str();
    const auto again = list.Nearest(_wtof(value.substr(0, value.find(L',')).c_str()), _wtof(value.substr(value.find(L',') + 1).c_str()));
    CHECK(again && again->names[places::kEn] == L"Taipei");

    // In the page's language; at most 20.
    CHECK(app::PlacesAnswer(list, L"places", L"q=new%20york", L"ja", &out) && json::Parse(FromUtf8(out), &j));
    CHECK(j.size() >= 1 && j[size_t(0)][L"name"].Str() == L"ニューヨーク" && j[size_t(0)][L"region"].Str() == L"ニューヨーク州" &&
          j[size_t(0)][L"country"].Str() == L"アメリカ" && j[size_t(0)][L"value"].Str() == L"40.7143,-74.006");
    CHECK(app::PlacesAnswer(list, L"places", L"q=San&n=100", L"en", &out) && json::Parse(FromUtf8(out), &j) && j.size() == 20);
    CHECK(app::PlacesAnswer(list, L"places", L"q=San", L"en", &out) && json::Parse(FromUtf8(out), &j) && j.size() == 8);
    CHECK(app::PlacesAnswer(list, L"places", L"q=", L"en", &out) && out == "[]");

    // The place a point is at or near.
    CHECK(app::PlacesAnswer(list, L"places/near", L"lat=31.23&lon=121.47", L"zh-Hans", &out) && json::Parse(FromUtf8(out), &j));
    CHECK(j[L"name"].Str() == L"上海" && j[L"country"].Str() == L"中国" && j[L"tz"].Str() == L"Asia/Shanghai");
    CHECK(app::PlacesAnswer(list, L"places/near", L"lat=north&lon=1", L"en", &out) && out == "null");
    CHECK(app::PlacesAnswer(list, L"places/near", L"lat=91&lon=1", L"en", &out) && out == "null");
    CHECK(!app::PlacesAnswer(list, L"placesx", L"", L"en", &out));
}
