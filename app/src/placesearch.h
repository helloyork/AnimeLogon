// The place search the settings page asks as a person types into a <place> (app/web/src/ui/places.tsx),
// answered from the place list beside the program (common/include/animelogon/places.h):
//   places?q=<text>&n=<count>        the places one of whose names starts with the text, the most populous first
//   places/near?lat=<lat>&lon=<lon>  the place a point is at or near (a place typed as coordinates)
#pragma once

#include <string>
#include <string_view>

#include "animelogon/places.h"

namespace app {

// The answer to the page's request for `path` (what follows the page's origin, without the query) with
// `query` (as the URI has it, %XX escapes and all), as JSON: for "places" an array of at most 20
// places; for "places/near" one place, or null. Each place is {name, region, country, lat, lon, tz,
// names, value}: its name, its first-level region's and its country's names in `language` (an
// interface language's tag, places::LanguageOf; the region empty where it has none or is named as the
// country is), its IANA time zone, its four names by language tag, and "lat,lon" as a <place> setting
// keeps it. False for any other path.
bool PlacesAnswer(const animelogon::places::List &list, const std::wstring &path, const std::wstring &query,
                  std::wstring_view language, std::string *json);

}  // namespace app
