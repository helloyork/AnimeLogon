// Slips: what a component's author wrote that the reader takes and that then shows nothing, or not what
// was meant, without a word about it. The lock screen leaves out what it cannot draw, so the checks are
// the only place an author can learn of:
//   - a declaration in a style that no value of its expressions makes one CSS takes, such as a length
//     without its unit (font-size: {Settings.size}): the whole style="..." it is in is left out;
//   - an expression in a style="..." that may have no value (nil), or be true or false: likewise;
//   - a font family without quotes, which is left out for a font whose name CSS takes only in quotes,
//     as that of every imported font file is;
//   - a field one of AnimeLogon's objects does not have ({Time.txt}): it is always nil;
//   - a <number> whose slider moves in steps too large for its default;
//   - a picture in assets/ that the markup or a style names and the component does not have.
//
// Nothing is evaluated: each expression is worked out to what it may be (Shape), from what the settings,
// the Feed, the Store and AnimeLogon's objects hold, and from the {#if}s, `and`s and `or`s around it. Where
// that cannot be told, nothing is said: a warning is something to change.
#pragma once

#include <functional>
#include <string>
#include <vector>

#include "animelogon/alc.h"
#include "checker.h"

namespace animelogon::checker {

// Warns of the slips in `c`, which was read with `written` (alc::Parse) and has the files `has` says it has
// ("assets/sun.png").
void FindSlips(const alc::Component &c, const alc::Written &written, const std::function<bool(const std::wstring &)> &has, Report *r);

// How far apart two words are: the fewest characters put in, taken out or changed to make one the other.
size_t WordDistance(const std::wstring &a, const std::wstring &b);

// The fields of AnimeLogon's objects, as the markup reads them: "Time" to hour, minute... and "Time.at()"
// to those of what Time.at(zone) gives. For the tests, which hold them against the reference and
// against what the lock screen gives.
std::vector<std::wstring> ObjectNames();
std::vector<std::wstring> FieldsOf(const std::wstring &object);

}  // namespace animelogon::checker
