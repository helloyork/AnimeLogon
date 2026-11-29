// Which theme theme.next and theme.previous show (overlay/src/themestep.h): favourites first, then the
// library's order, going round, past themes that cannot be shown in place.
#include "check.h"
#include "themestep.h"

namespace {

bool Any(const std::wstring &) { return true; }

}  // namespace

TEST(ThemeStepFavouritesComeFirst) {
    const std::vector<std::wstring> library = {L"default", L"a", L"b", L"c"};
    CHECK((themestep::Order({L"c", L"gone", L"a"}, library) == std::vector<std::wstring>{L"c", L"a", L"default", L"b"}));
    CHECK(themestep::Order({}, library) == library);
    CHECK(themestep::Order({L"x"}, {}).empty());
}

TEST(ThemeStepGoesRound) {
    const std::vector<std::wstring> order = {L"default", L"a", L"b"};
    CHECK(themestep::Next(order, L"default", true, Any) == L"a");
    CHECK(themestep::Next(order, L"b", true, Any) == L"default");
    CHECK(themestep::Next(order, L"default", false, Any) == L"b");
    CHECK(themestep::Next(order, L"a", false, Any) == L"default");
    // A theme since removed: on from just before the first, back from just after the last.
    CHECK(themestep::Next(order, L"gone", true, Any) == L"default");
    CHECK(themestep::Next(order, L"gone", false, Any) == L"b");
    // Nothing else to show.
    CHECK(themestep::Next({L"default"}, L"default", true, Any).empty());
    CHECK(themestep::Next({}, L"default", true, Any).empty());
}

TEST(ThemeStepPassesOverWhatCannotBeShown) {
    const std::vector<std::wstring> order = {L"default", L"scene", L"a", L"plugin"};
    auto inPlace = [](const std::wstring &id) { return id != L"scene" && id != L"plugin"; };
    CHECK(themestep::Next(order, L"default", true, inPlace) == L"a");
    CHECK(themestep::Next(order, L"a", true, inPlace) == L"default");
    CHECK(themestep::Next(order, L"default", false, inPlace) == L"a");
    // Back round to the theme shown: none.
    CHECK(themestep::Next(order, L"default", true, [](const std::wstring &) { return false; }).empty());
    // Each is asked about once at most.
    int asked = 0;
    CHECK(themestep::Next(order, L"gone", true, [&](const std::wstring &) { return ++asked, false; }).empty());
    CHECK(asked == 4);
}
