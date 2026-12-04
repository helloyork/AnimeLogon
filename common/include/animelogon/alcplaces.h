// A format 2 <place>'s value as components read it: the coordinates a setting or a Feed module keeps,
// with the time zone and the names of the place they are in or near (places.h), and its name in the
// lock screen's language.
//
//   a <place> setting       {lat, lon, id, tz, names, name}   settings.ini keeps "lat,lon" alone
//   a Feed <place> module   {lat, lon, name, tz, names}       as the Feed page writes it
//
// tz is the place's IANA time zone (Asia/Shanghai); names its names by language tag, a table
// {"zh-Hans", "zh-Hant", "ja", "en"}; name the one of them in the lock screen's language. A Feed
// value's name the person gave it themselves (one that is none of its names, "Home") stays as given.
// A value without tz or names -- typed as coordinates, a component's default, one kept before places
// had them -- takes those of the place nearest its coordinates (places::List::Nearest). Where the
// place list is missing a value has only what it keeps.
#pragma once

#include <string>
#include <string_view>

#include "animelogon/alc.h"

namespace animelogon::alc {

constexpr size_t kMaxTimeZone = 64;  // characters of a place's tz

// Puts the tz and names of the place at or nearest `lat`,`lon` into `place` (a value's table), and its
// name in `language` (a locale name such as zh-CN, places::LanguageOf) where `place` has no name.
// False, and nothing put, where there is no place list.
bool AddPlace(expr::Table *place, double lat, double lon, std::wstring_view language);

// `settings` (a table as SettingsTable makes it) with each <place> setting's name in `language`.
// The same value where the component has none.
expr::Value NamedPlaces(const Component &component, const expr::Value &settings, std::wstring_view language);
// `feed` (the Feed's values by module id, as SplitStore gives them) with each place in it -- a <place>
// module's value, and each item's place fields in a list -- given what it lacks of tz and names, and
// its name in `language` unless the person named it. The same value where the component has none.
expr::Value NamedFeedPlaces(const Component &component, const expr::Value &feed, std::wstring_view language);

// Whether a Feed place's tz and names, either of them nil for none, are ones it may keep: tz an IANA
// time zone's name (letters, digits, '/', '_', '+', '-'; at most kMaxTimeZone), names a table of
// words by the four language tags alone, each a line of at most kMaxPlaceName characters. `why` says
// what is wrong.
bool IsPlaceDetail(const expr::Value &tz, const expr::Value &names, std::wstring *why);

}  // namespace animelogon::alc
