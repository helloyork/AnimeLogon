// A format 2 component's words in more than one language (alc.h): its <strings> tables, the table
// each language reads, what t(key, args) gives, Locale, and the texts the settings app shows of it.
//
// An author writes the component in one language, <meta lang>, and gives each other language a table:
//   <meta format="2" lang="zh-CN" name="问候" description="按一天中的时段问候。"/>
//   <strings lang="en">
//     <string key="问候">Greeting</string>
//     <string key="还有 {count} 天" one="{count} day to go">{count} days to go</string>
//   </strings>
// The key is the text as written; {name} is a placeholder t()'s arguments fill; the attributes zero,
// one, two, few and many give the plural forms besides the body, which is the form "other", chosen by
// the argument count under the CLDR rules of the table's language (Windows' own ICU).
//
// Two kinds of words, two languages: what the settings app shows of a component (its name, its
// description, its settings' labels and details, options, groups, Feed modules, the words of its
// permissions) is looked up in the settings app's language; what the component draws (t()) in the
// lock screen's language, the clock's (settings.ini clock_language).
#pragma once

#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "animelogon/alc.h"
#include "animelogon/clock.h"
#include "animelogon/expr.h"

namespace animelogon::alc {

// --- language tags ------------------------------------------------------------------------------

// Whether `tag` is a BCP 47 language tag as <meta lang> and <strings lang> take one: a language of 2
// or 3 letters, then optionally a script of 4 letters, a region of 2 letters or 3 digits, and
// variants (5 to 8 letters and digits, or a digit and 3 more), joined by '-'. Case does not matter.
bool IsLanguageTag(std::wstring_view tag);
// Whether two tags name the same language, script and region, case aside (zh-TW and zh-Hant-TW do).
bool SameLanguageTag(std::wstring_view a, std::wstring_view b);

// --- choosing a table -----------------------------------------------------------------------------

// The text as written, which counts as the table of <meta lang>, in TableOrder.
constexpr int kWritten = -1;

// Where the words for `language` (a tag, or a Windows locale name such as en-GB or zh-TW) are looked
// for, in order: indices into component.strings, and kWritten for the text as written.
//   1. a table of the same language and script: the same tag first, then one without a region, then
//      any; zh-TW, zh-HK and zh-MO are written in Hant, zh-CN, zh-SG and zh alone in Hans;
//   2. any table of the same language (Hans where Hant is asked for and there is none);
//   3. an en table;
//   4. the text as written.
// A word missing from the table chosen is looked for down the same list, one word at a time.
std::vector<int> TableOrder(const Component &component, std::wstring_view language);
// The language the words for `language` are in: the first table's of TableOrder, <meta lang> where
// that is the text as written. Empty for a component that says neither.
std::wstring ResolvedLanguage(const Component &component, std::wstring_view language);

// Where a text was found: its entry and its table's language; no entry where the walk came to the
// text as written first.
struct Found {
    const StringEntry *entry = nullptr;
    std::wstring lang;
};
// Looks `key` up for `language` down TableOrder. False when the text as written comes first, which
// has every key as it is (`out->lang` is then <meta lang>).
bool FindText(const Component &component, std::wstring_view language, const std::wstring &key, Found *out);
// The same down an `order` TableOrder gave, for whoever looks up many keys for one language.
bool FindText(const Component &component, const std::vector<int> &order, const std::wstring &key, Found *out);

// What t(key, args) gives for `language`: the entry found (FindText), in its plural form for
// args.count, or the key itself, with each {name} replaced by args' field of that name (left as it is
// where args has none). `args` is a table or nil.
std::wstring Words(const Component &component, std::wstring_view language, const std::wstring &key, const expr::Value &args);
std::wstring Words(const Component &component, const std::vector<int> &order, const std::wstring &key, const expr::Value &args);
// The same, as t() returns it: nil for a key that is neither text nor a number, and for words longer
// than expr::kMaxString, as every string an expression makes.
expr::Value Translate(const Component &component, std::wstring_view language, const expr::Value &key, const expr::Value &args);
expr::Value Translate(const Component &component, const std::vector<int> &order, const expr::Value &key, const expr::Value &args);

// A text of the component as the settings app shows it, in the settings app's language now
// (i18n::Current): from the component's tables (FindText), else -- where the walk comes to the text
// as written -- AnimeLogon's own translation of the words (i18n::Label, which knows the Simplified
// Chinese words of the built-in components and of many settings), else as written.
std::wstring InterfaceText(const Component &component, const std::wstring &text);

// --- placeholders and plurals ---------------------------------------------------------------------

// The placeholders of a text, {name} with name a letter or _ then letters, digits and _, each once
// in the order first written. Braces around anything else are words.
std::vector<std::wstring> Placeholders(std::wstring_view text);
// `text` with each placeholder replaced by args' field of that name, as text (expr::ToText); one args
// has no such field for is left as written.
std::wstring Fill(std::wstring_view text, const expr::Value &args);
// The same into `out`; false, as soon as it is known, when it would be longer than `most` characters.
bool Fill(std::wstring_view text, const expr::Value &args, size_t most, std::wstring *out);

// The CLDR plural categories, in their order: zero one two few many other.
bool IsPluralCategory(std::wstring_view word);
// Whether Windows' ICU (icu.dll in System32, Windows 10 1903 and later) is there to choose plural forms.
bool HasPluralRules();
// The category `count` takes in `language`; "other" without ICU or for a language it does not know.
std::wstring PluralCategory(std::wstring_view language, double count);
// The categories `language` has, other among them; empty without ICU.
std::vector<std::wstring> PluralCategories(std::wstring_view language);

// The Windows time zone id Windows' ICU gives an IANA time zone name ("Asia/Tokyo" -> "Tokyo
// Standard Time"), as zones.h turns a component's zone into one; empty where it gives none, or
// without ICU.
std::wstring WindowsZoneOf(std::wstring_view iana);

// --- Locale ----------------------------------------------------------------------------------------

// What a component reads as Locale besides `resolved` (ResolvedLanguage): the lock screen's language
// and the regional format's ways, worked out from the clock's language and style.
struct LocaleInfo {
    std::wstring language;  // the clock's language as a locale name: en-GB, zh-CN
    std::wstring region;    // GB, CN: the language's own, else the one Windows gives it; empty for none
    bool hour12 = false;    // whether the clock shows 12 hours, as it does (clock_hours, else the format)
    int firstWeekday = 1;   // 1 Monday .. 7 Sunday, as the language's regional format starts a week
    std::wstring units = L"metric";  // metric, or us where the format measures in inches and pounds
};
// For `format` (already in the clock's language, FormatFor) and `style`. hour12 is the clock's own:
// clock_hours where it says 12 or 24, else whether the format's short time counts 12 hours. The first
// weekday and the units are the language's standard ones (Windows' locale data, without the person's
// own changes to them, which the logon screen does not know).
LocaleInfo LocaleOf(const RegionalFormat &format, const ClockStyle &style);
// The Locale table a component reads: the fields of `info`, and resolved for `component` (left out
// without one, or where it says no language). Fields: language, resolved, region, hour12,
// firstWeekday, units.
expr::Value LocaleValue(const LocaleInfo &info, const Component *component);
// A Locale table read back (what LocaleValue gave, through a sandbox's messages); what it lacks is
// LocaleInfo's default.
LocaleInfo LocaleFrom(const expr::Value &table);

// --- what the settings app translates -------------------------------------------------------------

// Every text of the component's own that the settings app shows (and so looks up, InterfaceText),
// each once, in the order written: its name and description; its settings' labels, details and
// options; its groups' labels (a ready-made group's only where the author wrote one: the settings of
// a ready-made group are AnimeLogon's own words); its panels' labels; its Feed modules' labels,
// details, notes and options, and those of a list's fields; and the words of its permissions, its
// keys, its addresses and its namespace's actions and events.
std::vector<std::wstring> Texts(const Component &component);

}  // namespace animelogon::alc
