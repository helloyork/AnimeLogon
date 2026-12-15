// Time.format(pattern, language, zone) of a format 2 component: a date and time written by a pattern such as
// "MM.dd" or "d MMMM", in a language. The names of months and days are AnimeLogon's own for Chinese, Japanese
// and English, so that they are the same on every computer; another language's are Windows' standard ones for it,
// never as the person changed them.
#pragma once

#include <windows.h>

#include <string>
#include <string_view>
#include <vector>

namespace animelogon::timeformat {

// A pattern is fields and what stands between them. The fields:
//   yyyy 2026   yy 26
//   MMMM December   MMM Dec   MM 12 (two digits)   M 12
//   dd 07   d 7
//   EEEE Monday   EEE Mon
//   HH 09, H 9 (0 to 23)   hh 09, h 9 (1 to 12)   mm ss (two digits)   m s
//   a AM or PM
// YYYY, YY, DD, D, dddd, ddd and tt are taken too, as others write them. Words in single quotes are as they
// are written, '' is a quote, and so is everything that is not an unquoted letter from A to Z.
constexpr size_t kMaxPattern = 128;  // characters

// `t` written by `pattern` in `language`, a language tag (en, zh-Hant, ja-JP). Letters that are no field are
// written as they are.
std::wstring Format(std::wstring_view pattern, const std::wstring &language, const SYSTEMTIME &t);

// The runs of letters in `pattern` that are no field, as written; each once.
std::vector<std::wstring> Unknown(std::wstring_view pattern);
// Whether `pattern` writes the seconds, and so changes with them.
bool HasSeconds(std::wstring_view pattern);

}  // namespace animelogon::timeformat
