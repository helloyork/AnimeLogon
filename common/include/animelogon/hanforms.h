// Which language's forms Han characters are drawn in.
//
// Chinese, Japanese and Korean write many of the same characters, each with glyphs of its own shape
// (门, 终, 骨). Where the font a text asks for has no Han characters -- the Latin fonts components are
// drawn in by default have none -- DirectWrite picks a font for them by the language the text is laid
// out in, and a font with forms for several languages picks among them by it too. Components are laid
// out in the lock screen's language; for a language that writes no Han characters (English) Windows
// falls back to its Japanese fonts first, so a Chinese person's note on an English lock screen would
// be drawn in Japanese forms. So in such text the Han characters, and the CJK punctuation and
// full-width forms written among them, are laid out in a Chinese, Japanese or Korean language of the
// person's own instead: the first in their Windows language list, or Simplified Chinese, which most
// of AnimeLogon's users write. Text in Chinese, Japanese or Korean keeps its own language's forms.
#pragma once

#include <windows.h>

#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace animelogon::han {

// The forms used when no Chinese, Japanese or Korean language is known: Simplified Chinese.
inline constexpr wchar_t kDefault[] = L"zh-CN";

// Whether `locale` (zh-CN, zh-Hant-TW, ja-JP, ko-KR ...) is Chinese, Japanese or Korean: a language
// that writes Han characters in forms of its own.
bool WritesHan(std::wstring_view locale);
// `tag`, a language as Windows lists it (zh-Hans-CN, zh-TW, zh-Hant-HK, ja, ko-KR ...), as the locale
// DirectWrite picks Han glyphs by: zh-CN, zh-TW, zh-HK, ja-JP or ko-KR; empty when it is not Chinese,
// Japanese or Korean.
std::wstring FormsOf(std::wstring_view tag);
// The forms of the first Chinese, Japanese or Korean language among `languages`; empty when none is.
std::wstring FirstOf(const std::vector<std::wstring> &languages);

// A Windows user's language list, as Settings shows it under "Preferred languages", first first: the
// Languages value of Control Panel\International\User Profile in the hive `user` (HKEY_CURRENT_USER,
// or a user's key under HKEY_USERS). Empty when it cannot be read.
std::vector<std::wstring> ProfileLanguages(HKEY user);
// The machine's preferred UI languages (GetSystemPreferredUILanguages), first first.
std::vector<std::wstring> SystemLanguages();

// The forms this process draws Han characters in where a text's own language writes none: as Use
// last said, else the first Chinese, Japanese or Korean language in the list of the user running it
// (ProfileLanguages(HKEY_CURRENT_USER), read once), else kDefault. Safe from any thread.
std::wstring Language();
// Makes `forms` (one of FormsOf's, or a tag it takes) what Language says; empty, or a tag that is not
// Chinese, Japanese or Korean, goes back to the user running the process.
void Use(const std::wstring &forms);
// The forms Han characters take in text laid out in `locale`: none (empty) when `locale` writes Han
// characters itself, which then keep its own forms; Language() otherwise.
std::wstring FormsFor(std::wstring_view locale);

// Whether the code point `c` takes the forms: a Han character (the CJK ideographs and their
// extensions, compatibility ideographs, radicals, strokes, 々 〇), or the CJK punctuation and
// full-width forms written among them (、。「」，：！￥).
bool TakesForms(char32_t c);
// Where in UTF-16 `text` the runs of characters that take the forms are, as (start, length) in code
// units; a variation selector after one of them belongs to its run.
std::vector<std::pair<size_t, size_t>> Runs(std::wstring_view text);

}  // namespace animelogon::han
