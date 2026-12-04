// Who made Steam Workshop items (app/src/steam_authors.h): the form GetPublishedFileDetails is asked
// with, and what its answer and a community profile say. With ANIMELOGON_NETWORK_TESTS=1 it also asks
// Steam about a Wallpaper Engine wallpaper.
#include "check.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <string>

#include "steam_authors.h"

using namespace app::steam_authors;

TEST(SteamAuthorsAskForEachItemByIndex) {
    CHECK(DetailsForm({L"884307090", L"3756621387"}) ==
          "itemcount=2&publishedfileids%5B0%5D=884307090&publishedfileids%5B1%5D=3756621387");
}

TEST(SteamAuthorsReadWhoPublishedEachItem) {
    // As Steam answers: an item it has, one it does not (result 9, no creator), and one whose creator
    // is not an account's id.
    const wchar_t *answer = LR"({"response":{"result":1,"resultcount":3,"publishedfiledetails":[
        {"publishedfileid":"3756621387","result":1,"creator":"76561199381378210","creator_app_id":431960,"title":"x"},
        {"publishedfileid":"1","result":9},
        {"publishedfileid":"2","result":1,"creator":"not an id"}]}})";
    const auto publishers = ReadPublishers(answer);
    CHECK(publishers.size() == 1 && publishers.count(L"3756621387") && publishers.at(L"3756621387") == L"76561199381378210");
    CHECK(ReadPublishers(L"").empty() && ReadPublishers(L"[]").empty() && ReadPublishers(LR"({"response":{}})").empty());
}

TEST(SteamAuthorsReadTheNameAProfileGoesBy) {
    // A profile names its owner in a CDATA section, which may hold what XML would escape.
    CHECK(ReadProfileName("<?xml version=\"1.0\"?><profile><steamID64>76561199381378210</steamID64>"
                          "<steamID><![CDATA[\xE5\x8D\xA1\xE5\xB0\x94\xE8\x8E\xAB\xE9\x92\xA6]]></steamID></profile>") == L"卡尔莫钦");
    CHECK(ReadProfileName("<profile><steamID>\n\t<![CDATA[ a <b> & c\n]]></steamID></profile>") == L"a <b> & c");
    // Plain text, entities and all.
    CHECK(ReadProfileName("<profile><steamID>Tom &amp; Jerry &#x263A;</steamID></profile>") == L"Tom & Jerry ☺");
    // A profile that does not exist, or a page that is not one.
    CHECK(ReadProfileName("<response><error><![CDATA[The specified profile could not be found.]]></error></response>").empty());
    CHECK(ReadProfileName("<html><body>Sign in</body></html>").empty());
    CHECK(ReadProfileName("<profile><steamID><![CDATA[unfinished</steamID>").empty());
    CHECK(ReadProfileName("<profile><steamID><![CDATA[   ]]></steamID></profile>").empty());
}

TEST(SteamAuthorsAskNothingForNoItems) {
    std::atomic<bool> cancel{false};
    CHECK(Names({}, cancel).empty());
    CHECK(Names({L"0", L"not an id"}, cancel).empty());
    std::atomic<bool> cancelled{true};
    CHECK(Names({L"3756621387"}, cancelled).empty());
}

TEST(SteamAuthorsAskSteam) {
    const char *network = std::getenv("ANIMELOGON_NETWORK_TESTS");
    if (!network || std::string(network) != "1") return;
    std::atomic<bool> cancel{false};
    // Two Wallpaper Engine wallpapers by the same author, and an item that is not there.
    const auto names = Names({L"3650874083", L"3845711611", L"1"}, cancel, 15);
    std::printf("  3650874083: %ls\n", names.count(L"3650874083") ? names.at(L"3650874083").c_str() : L"(none)");
    CHECK(names.size() == 2 && names.count(L"3650874083") && !names.at(L"3650874083").empty() &&
          names.at(L"3650874083") == names.at(L"3845711611"));
}
