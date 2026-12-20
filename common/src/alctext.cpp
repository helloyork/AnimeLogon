#include "animelogon/alctext.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cwchar>
#include <cwctype>
#include <map>
#include <mutex>

#include "animelogon/i18n.h"
#include "animelogon/material.h"
#include "animelogon/text.h"

namespace animelogon::alc {
namespace {

// --- language tags ------------------------------------------------------------------------------

bool IsAsciiLetter(wchar_t c) { return (c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z'); }
bool IsAsciiDigit(wchar_t c) { return c >= L'0' && c <= L'9'; }
bool AllOf(std::wstring_view s, bool (*f)(wchar_t)) { return std::all_of(s.begin(), s.end(), f); }
bool IsAlnum(wchar_t c) { return IsAsciiLetter(c) || IsAsciiDigit(c); }

std::wstring Lower(std::wstring_view s) {
    std::wstring out(s);
    for (wchar_t &c : out)
        if (c >= L'A' && c <= L'Z') c = (wchar_t)(c - L'A' + L'a');
    return out;
}

std::wstring Upper(std::wstring_view s) {
    std::wstring out(s);
    for (wchar_t &c : out)
        if (c >= L'a' && c <= L'z') c = (wchar_t)(c - L'a' + L'A');
    return out;
}

// A tag's language, script and region, in their usual case (en, Hant, GB); `script` is the one the
// language is written in where the tag implies it (zh-TW is Hant, zh and zh-CN Hans).
struct Tag {
    bool ok = false;
    std::wstring lang, script, region;
};

// `strict`: as <meta lang> and <strings lang> must be written; otherwise as Windows and settings.ini
// name a locale (en_GB too), whatever follows the region passed over.
Tag ParseTag(std::wstring_view text, bool strict) {
    Tag tag;
    std::vector<std::wstring_view> parts;
    size_t start = 0;
    for (size_t i = 0; i <= text.size(); ++i) {
        if (i == text.size() || text[i] == L'-' || (!strict && text[i] == L'_')) {
            parts.push_back(text.substr(start, i - start));
            start = i + 1;
        }
    }
    if (parts.empty() || parts[0].size() < 2 || parts[0].size() > 3 || !AllOf(parts[0], IsAsciiLetter)) return tag;
    tag.lang = Lower(parts[0]);
    size_t i = 1;
    if (i < parts.size() && parts[i].size() == 4 && AllOf(parts[i], IsAsciiLetter)) {
        tag.script = Lower(parts[i]);
        tag.script[0] = (wchar_t)towupper(tag.script[0]);
        ++i;
    }
    if (i < parts.size() && ((parts[i].size() == 2 && AllOf(parts[i], IsAsciiLetter)) || (parts[i].size() == 3 && AllOf(parts[i], IsAsciiDigit)))) {
        tag.region = Upper(parts[i]);
        ++i;
    }
    for (; strict && i < parts.size(); ++i) {
        const std::wstring_view v = parts[i];
        const bool variant = (v.size() >= 5 && v.size() <= 8 && AllOf(v, IsAlnum)) || (v.size() == 4 && IsAsciiDigit(v[0]) && AllOf(v, IsAlnum));
        if (!variant) return tag;
    }
    // Chinese is written in one of two scripts, which its regions imply.
    if (tag.lang == L"zh" && tag.script.empty())
        tag.script = tag.region == L"TW" || tag.region == L"HK" || tag.region == L"MO" ? L"Hant" : L"Hans";
    tag.ok = true;
    return tag;
}

bool Same(const Tag &a, const Tag &b) { return a.ok && b.ok && a.lang == b.lang && a.script == b.script && a.region == b.region; }

// --- plural rules and time zone names: Windows' own ICU (icu.dll, Windows 10 1903 and later) ----

using UErrorCode = int;  // ICU's: 0 success, above 0 failure
struct UPluralRules;
struct UEnumeration;

class Icu {
public:
    static Icu &Get() {
        static Icu icu;
        return icu;
    }

    bool ok() const { return open_ && select_ && close_; }

    // The category of `count` in `language`; empty where ICU cannot say.
    std::wstring Select(std::wstring_view language, double count) {
        std::lock_guard<std::mutex> hold(lock_);
        UPluralRules *rules = RulesFor(language);
        if (!rules) return {};
        wchar_t keyword[32] = {};
        UErrorCode status = 0;
        const int n = select_(rules, count, keyword, 31, &status);
        if (status > 0 || n <= 0 || n >= 32) return {};
        return std::wstring(keyword, (size_t)n);
    }

    // The categories `language` has; empty where ICU cannot say.
    std::vector<std::wstring> Keywords(std::wstring_view language) {
        std::lock_guard<std::mutex> hold(lock_);
        std::vector<std::wstring> out;
        UPluralRules *rules = RulesFor(language);
        if (!rules || !keywords_ || !next_ || !enumClose_) return out;
        UErrorCode status = 0;
        UEnumeration *e = keywords_(rules, &status);
        if (!e || status > 0) return out;
        while (out.size() < 8) {
            int length = 0;
            status = 0;
            const char *word = next_(e, &length, &status);
            if (!word || status > 0 || length <= 0) break;
            out.push_back(FromUtf8(std::string_view(word, (size_t)length)));
        }
        enumClose_(e);
        return out;
    }

    // The Windows id ICU maps an IANA time zone name to; empty where it maps none.
    std::wstring WindowsZone(std::wstring_view iana) {
        if (!windowsZone_ || iana.empty() || iana.size() > 128) return {};
        wchar_t id[128] = {};
        UErrorCode status = 0;
        const int n = windowsZone_(iana.data(), (int)iana.size(), id, 127, &status);
        if (status > 0 || n <= 0 || n >= 128) return {};
        return std::wstring(id, (size_t)n);
    }

private:
    Icu() {
        HMODULE icu = LoadLibraryExW(L"icu.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!icu) return;
        open_ = reinterpret_cast<Open>(GetProcAddress(icu, "uplrules_open"));
        select_ = reinterpret_cast<SelectFn>(GetProcAddress(icu, "uplrules_select"));
        close_ = reinterpret_cast<Close>(GetProcAddress(icu, "uplrules_close"));
        keywords_ = reinterpret_cast<KeywordsFn>(GetProcAddress(icu, "uplrules_getKeywords"));
        next_ = reinterpret_cast<Next>(GetProcAddress(icu, "uenum_next"));
        enumClose_ = reinterpret_cast<EnumClose>(GetProcAddress(icu, "uenum_close"));
        windowsZone_ = reinterpret_cast<WindowsZoneFn>(GetProcAddress(icu, "ucal_getWindowsTimeZoneID"));
    }

    // The rules for a language, opened once: ICU's locale id is the language, its script and its
    // region joined by '_'.
    UPluralRules *RulesFor(std::wstring_view language) {
        if (!ok()) return nullptr;
        const Tag tag = ParseTag(language, false);
        if (!tag.ok) return nullptr;
        std::string id = ToUtf8(tag.lang);
        if (!tag.region.empty()) id += "_" + ToUtf8(tag.region);
        const auto it = rules_.find(id);
        if (it != rules_.end()) return it->second;
        if (rules_.size() >= 64) return nullptr;  // a component names a few languages; nobody names more
        UErrorCode status = 0;
        UPluralRules *rules = open_(id.c_str(), &status);
        if (status > 0) {
            if (rules) close_(rules);
            rules = nullptr;
        }
        rules_[id] = rules;
        return rules;
    }

    using Open = UPluralRules *(__cdecl *)(const char *, UErrorCode *);
    using SelectFn = int(__cdecl *)(const UPluralRules *, double, wchar_t *, int, UErrorCode *);
    using Close = void(__cdecl *)(UPluralRules *);
    using KeywordsFn = UEnumeration *(__cdecl *)(const UPluralRules *, UErrorCode *);
    using Next = const char *(__cdecl *)(UEnumeration *, int *, UErrorCode *);
    using EnumClose = void(__cdecl *)(UEnumeration *);
    // ICU's UChar is UTF-16, as wchar_t is here.
    using WindowsZoneFn = int(__cdecl *)(const wchar_t *, int, wchar_t *, int, UErrorCode *);
    Open open_ = nullptr;
    SelectFn select_ = nullptr;
    Close close_ = nullptr;
    KeywordsFn keywords_ = nullptr;
    Next next_ = nullptr;
    EnumClose enumClose_ = nullptr;
    WindowsZoneFn windowsZone_ = nullptr;
    std::mutex lock_;
    std::map<std::string, UPluralRules *> rules_;
};

const wchar_t *const kPluralCategories[] = {L"zero", L"one", L"two", L"few", L"many", L"other"};

bool IsNameStart(wchar_t c) { return IsAsciiLetter(c) || c == L'_'; }
bool IsNameChar(wchar_t c) { return IsAlnum(c) || c == L'_'; }

// The placeholder at `i` of `text`, {name}: its name, and the index past its '}'. False for braces
// around anything else.
bool PlaceholderAt(std::wstring_view text, size_t i, std::wstring_view *name, size_t *end) {
    if (text[i] != L'{' || i + 2 >= text.size() || !IsNameStart(text[i + 1])) return false;
    size_t k = i + 2;
    while (k < text.size() && IsNameChar(text[k])) ++k;
    if (k >= text.size() || text[k] != L'}') return false;
    *name = text.substr(i + 1, k - i - 1);
    *end = k + 1;
    return true;
}

// args.count as a number: a number, or text that reads as one.
bool CountOf(const expr::Value &args, double *count) {
    const expr::Table *t = args.table();
    if (!t) return false;
    const expr::Value c = t->Field(L"count");
    if (c.type() == expr::Value::Type::Number) {
        *count = c.number();
        return std::isfinite(*count);
    }
    if (c.type() != expr::Value::Type::String || c.string().empty()) return false;
    wchar_t *end = nullptr;
    *count = wcstod(c.string().c_str(), &end);
    return end && *end == L'\0' && std::isfinite(*count);
}

// A number Windows' locale data gives for `locale` (LOCALE_IFIRSTDAYOFWEEK ...), as the language has it
// rather than as anybody changed it; `fallback` without one.
int LocaleNumber(const std::wstring &locale, LCTYPE type, int fallback) {
    if (locale.empty()) return fallback;
    DWORD value = 0;
    if (!GetLocaleInfoEx(locale.c_str(), type | LOCALE_RETURN_NUMBER | LOCALE_NOUSEROVERRIDE, reinterpret_cast<LPWSTR>(&value),
                         sizeof(value) / sizeof(wchar_t)))
        return fallback;
    return (int)value;
}

void Put(expr::Table &t, const wchar_t *name, expr::Value v) {
    if (!v.nil()) t.fields[name] = std::move(v);
}

void AddText(std::vector<std::wstring> *out, const std::wstring &text) {
    if (!text.empty() && std::find(out->begin(), out->end(), text) == out->end()) out->push_back(text);
}

void ModuleTexts(const FeedModule &m, std::vector<std::wstring> *out) {
    AddText(out, m.label);
    AddText(out, m.detail);
    AddText(out, m.text);
    for (const Option &o : m.options) AddText(out, o.label);
    for (const FeedModule &f : m.fields) ModuleTexts(f, out);
}

}  // namespace

// --- language tags ------------------------------------------------------------------------------

bool IsLanguageTag(std::wstring_view tag) { return tag.size() <= 64 && ParseTag(tag, true).ok; }

bool SameLanguageTag(std::wstring_view a, std::wstring_view b) { return Same(ParseTag(a, false), ParseTag(b, false)); }

// --- choosing a table -----------------------------------------------------------------------------

const StringEntry *StringTable::Find(std::wstring_view key) const {
    const auto it = index.find(key);
    return it == index.end() || it->second >= entries.size() ? nullptr : &entries[it->second];
}

std::vector<int> TableOrder(const Component &component, std::wstring_view language) {
    std::vector<Tag> tags;
    for (const StringTable &t : component.strings) tags.push_back(ParseTag(t.lang, false));
    const Tag source = ParseTag(component.lang, false);
    const Tag want = ParseTag(language, false);
    std::vector<int> order;
    auto add = [&](int index) {
        if (std::find(order.begin(), order.end(), index) == order.end()) order.push_back(index);
    };
    // The text as written, after any table in the same language (which gives it plural forms, or
    // words for keys that are not the text itself).
    auto written = [&] {
        for (size_t i = 0; i < tags.size(); ++i)
            if (Same(tags[i], source)) add((int)i);
        add(kWritten);
    };
    auto step = [&](const std::function<bool(const Tag &)> &fits) {
        for (size_t i = 0; i < tags.size(); ++i)
            if (tags[i].ok && fits(tags[i])) add((int)i);
        if (source.ok && fits(source)) written();
    };
    if (want.ok) {
        auto same = [&](const Tag &t) { return t.lang == want.lang && t.script == want.script; };
        step([&](const Tag &t) { return same(t) && t.region == want.region; });
        step([&](const Tag &t) { return same(t) && t.region.empty(); });
        step(same);
        step([&](const Tag &t) { return t.lang == want.lang && t.region.empty(); });
        step([&](const Tag &t) { return t.lang == want.lang; });
    }
    step([](const Tag &t) { return t.lang == L"en" && t.region.empty(); });
    step([](const Tag &t) { return t.lang == L"en"; });
    written();
    return order;
}

std::wstring ResolvedLanguage(const Component &component, std::wstring_view language) {
    const std::vector<int> order = TableOrder(component, language);
    if (order.empty() || order[0] == kWritten) return component.lang;
    return component.strings[(size_t)order[0]].lang;
}

bool FindText(const Component &component, const std::vector<int> &order, const std::wstring &key, Found *out) {
    for (int i : order) {
        if (i == kWritten) break;
        const StringTable &table = component.strings[(size_t)i];
        if (const StringEntry *e = table.Find(key)) {
            out->entry = e;
            out->lang = table.lang;
            return true;
        }
    }
    out->entry = nullptr;
    out->lang = component.lang;
    return false;
}

bool FindText(const Component &component, std::wstring_view language, const std::wstring &key, Found *out) {
    return FindText(component, TableOrder(component, language), key, out);
}

namespace {

// The words Words gives, filled in by Fill with `most` as its limit.
bool WordsAtMost(const Component &component, const std::vector<int> &order, const std::wstring &key, const expr::Value &args, size_t most,
                 std::wstring *out) {
    Found found;
    if (!FindText(component, order, key, &found)) return Fill(key, args, most, out);
    const std::wstring *form = &found.entry->text;
    double count = 0;
    if (!found.entry->forms.empty() && CountOf(args, &count)) {
        const auto it = found.entry->forms.find(PluralCategory(found.lang, count));
        if (it != found.entry->forms.end()) form = &it->second;
    }
    return Fill(*form, args, most, out);
}

}  // namespace

std::wstring Words(const Component &component, const std::vector<int> &order, const std::wstring &key, const expr::Value &args) {
    std::wstring out;
    WordsAtMost(component, order, key, args, std::wstring::npos, &out);
    return out;
}

std::wstring Words(const Component &component, std::wstring_view language, const std::wstring &key, const expr::Value &args) {
    return Words(component, TableOrder(component, language), key, args);
}

expr::Value Translate(const Component &component, const std::vector<int> &order, const expr::Value &key, const expr::Value &args) {
    if (key.type() != expr::Value::Type::String && key.type() != expr::Value::Type::Number) return {};
    // As every string an expression makes: nil past expr::kMaxString, found out while it is being
    // filled in, so that placeholders filled with long values (t() inside t()) never build more.
    std::wstring words;
    if (!WordsAtMost(component, order, expr::ToText(key), args, expr::kMaxString, &words)) return {};
    return expr::Value::String(std::move(words));
}

expr::Value Translate(const Component &component, std::wstring_view language, const expr::Value &key, const expr::Value &args) {
    return Translate(component, TableOrder(component, language), key, args);
}

std::wstring InterfaceText(const Component &component, const std::wstring &text) {
    if (text.empty()) return text;
    Found found;
    if (FindText(component, i18n::Tag(i18n::Current()), text, &found)) return found.entry->text;
    return i18n::Label(text);
}

// --- placeholders and plurals ---------------------------------------------------------------------

std::vector<std::wstring> Placeholders(std::wstring_view text) {
    std::vector<std::wstring> out;
    for (size_t i = 0; i < text.size();) {
        std::wstring_view name;
        size_t end = 0;
        if (PlaceholderAt(text, i, &name, &end)) {
            if (std::find(out.begin(), out.end(), name) == out.end()) out.emplace_back(name);
            i = end;
        } else {
            ++i;
        }
    }
    return out;
}

std::wstring Fill(std::wstring_view text, const expr::Value &args) {
    std::wstring out;
    Fill(text, args, std::wstring::npos, &out);
    return out;
}

bool Fill(std::wstring_view text, const expr::Value &args, size_t most, std::wstring *out) {
    const expr::Table *t = args.table();
    out->clear();
    out->reserve(std::min(text.size(), most));
    for (size_t i = 0; i < text.size();) {
        std::wstring_view name;
        size_t end = 0;
        if (t && PlaceholderAt(text, i, &name, &end)) {
            const expr::Value v = t->Field(name);
            if (v.type() == expr::Value::Type::String || v.type() == expr::Value::Type::Number || v.type() == expr::Value::Type::Boolean) {
                const std::wstring value = expr::ToText(v);
                if (value.size() > most - out->size()) return false;
                *out += value;
                i = end;
                continue;
            }
        }
        if (out->size() >= most) return false;
        out->push_back(text[i++]);
    }
    return true;
}

bool IsPluralCategory(std::wstring_view word) {
    return std::any_of(std::begin(kPluralCategories), std::end(kPluralCategories), [&](const wchar_t *c) { return word == c; });
}

bool HasPluralRules() { return Icu::Get().ok(); }

std::wstring PluralCategory(std::wstring_view language, double count) {
    std::wstring c = Icu::Get().Select(language, count);
    return IsPluralCategory(c) ? c : L"other";
}

std::vector<std::wstring> PluralCategories(std::wstring_view language) {
    std::vector<std::wstring> got = Icu::Get().Keywords(language), out;
    // In CLDR's order, each once.
    for (const wchar_t *c : kPluralCategories)
        if (std::find(got.begin(), got.end(), c) != got.end()) out.emplace_back(c);
    if (!out.empty() && std::find(out.begin(), out.end(), L"other") == out.end()) out.emplace_back(L"other");
    return out;
}

std::wstring WindowsZoneOf(std::wstring_view iana) { return Icu::Get().WindowsZone(iana); }

// --- Locale ----------------------------------------------------------------------------------------

LocaleInfo LocaleOf(const RegionalFormat &format, const ClockStyle &style) {
    LocaleInfo info;
    info.language = format.locale;
    info.region = ParseTag(format.locale, false).region;
    if (info.region.empty() && !format.locale.empty()) {
        wchar_t region[16] = {};
        if (GetLocaleInfoEx(format.locale.c_str(), LOCALE_SISO3166CTRYNAME | LOCALE_NOUSEROVERRIDE, region, 16) > 1) info.region = region;
    }
    // As the clock shows the time: the setting where it says, else whether the short time counts
    // 12 hours (h, rather than H, which the 24-hour picture turns it into).
    info.hour12 = style.hours == ClockHours::H12 ||
                  (style.hours == ClockHours::Auto && To24HourPicture(format.shortTime) != WithoutMarkerPicture(format.shortTime));
    // Windows counts Monday 0 to Sunday 6.
    info.firstWeekday = std::clamp(LocaleNumber(format.locale, LOCALE_IFIRSTDAYOFWEEK, 0), 0, 6) + 1;
    info.units = LocaleNumber(format.locale, LOCALE_IMEASURE, 0) == 1 ? L"us" : L"metric";
    return info;
}

expr::Value LocaleValue(const LocaleInfo &info, const Component *component) {
    expr::Table t;
    Put(t, L"language", expr::Value::String(info.language));
    if (component) {
        const std::wstring resolved = ResolvedLanguage(*component, info.language);
        if (!resolved.empty()) Put(t, L"resolved", expr::Value::String(resolved));
    }
    if (!info.region.empty()) Put(t, L"region", expr::Value::String(info.region));
    Put(t, L"hour12", expr::Value::Boolean(info.hour12));
    Put(t, L"firstWeekday", expr::Value::Number(info.firstWeekday));
    Put(t, L"units", expr::Value::String(info.units));
    return expr::Value::Of(std::make_shared<const expr::Table>(std::move(t)));
}

LocaleInfo LocaleFrom(const expr::Value &table) {
    LocaleInfo info;
    const expr::Table *t = table.table();
    if (!t) return info;
    auto text = [&](const wchar_t *name, size_t most) {
        const expr::Value v = t->Field(name);
        return v.type() == expr::Value::Type::String && v.string().size() <= most ? v.string() : std::wstring();
    };
    info.language = text(L"language", LOCALE_NAME_MAX_LENGTH);
    info.region = text(L"region", 8);
    const expr::Value hour12 = t->Field(L"hour12");
    info.hour12 = hour12.type() == expr::Value::Type::Boolean && hour12.boolean();
    const expr::Value first = t->Field(L"firstWeekday");
    if (first.type() == expr::Value::Type::Number && first.number() >= 1 && first.number() <= 7) info.firstWeekday = (int)first.number();
    if (text(L"units", 8) == L"us") info.units = L"us";
    return info;
}

// --- what the settings app translates -------------------------------------------------------------

std::vector<std::wstring> Texts(const Component &component) {
    std::vector<std::wstring> out;
    AddText(&out, component.name);
    AddText(&out, component.description);
    for (const Setting &s : component.settings) {
        if (s.readyMade) {
            // Its words are AnimeLogon's, but for the materials a component adds to its backdrop's.
            const Group *in = component.FindGroup(s.group);
            if (in && in->preset == Preset::Backdrop && s.name == L"fill")
                for (const Option &o : s.options)
                    if (!material::Find(o.value)) AddText(&out, o.label);
            continue;
        }
        AddText(&out, s.label);
        AddText(&out, s.detail);
        for (const Option &o : s.options) AddText(&out, o.label);
    }
    for (const Group &g : component.groups) AddText(&out, g.label);
    for (const PanelInfo &p : component.panels) AddText(&out, p.label);
    for (const FeedModule &m : component.feed) ModuleTexts(m, &out);
    for (const auto &[name, description] : component.permissions.descriptions) AddText(&out, description);
    for (const KeyTake &k : component.keys) AddText(&out, k.description);
    for (const Allow &a : component.network) AddText(&out, a.label);
    for (const Namespace::Action &a : component.space.actions) AddText(&out, a.description);
    for (const Namespace::Event &e : component.space.events) AddText(&out, e.description);
    return out;
}

}  // namespace animelogon::alc
