#include "animelogon/timeformat.h"

#include <algorithm>
#include <cwctype>
#include <iterator>

namespace animelogon::timeformat {

namespace {

enum class Field { None, Year, Year2, MonthName, MonthShort, Month2, Month, Day2, Day, DayName, DayShort, Hour24_2, Hour24, Hour12_2, Hour12, Minute2, Minute, Second2, Second, Half };

const struct {
    const wchar_t *written;
    Field field;
} kFields[] = {
    {L"yyyy", Field::Year},      {L"YYYY", Field::Year},    {L"yy", Field::Year2},      {L"YY", Field::Year2},    {L"MMMM", Field::MonthName}, {L"MMM", Field::MonthShort},
    {L"MM", Field::Month2},      {L"M", Field::Month},      {L"dd", Field::Day2},       {L"DD", Field::Day2},     {L"d", Field::Day},          {L"D", Field::Day},
    {L"EEEE", Field::DayName},   {L"dddd", Field::DayName}, {L"EEE", Field::DayShort},  {L"ddd", Field::DayShort}, {L"HH", Field::Hour24_2},   {L"H", Field::Hour24},
    {L"hh", Field::Hour12_2},    {L"h", Field::Hour12},     {L"mm", Field::Minute2},    {L"m", Field::Minute},    {L"ss", Field::Second2},     {L"s", Field::Second},
    {L"a", Field::Half},         {L"tt", Field::Half},
};

bool Letter(wchar_t c) { return (c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z'); }

// Calls `field` for each run of one letter, with what it stands for (None for no field), and `words` for what is
// written as it is.
template <class OnField, class OnWords>
void Walk(std::wstring_view pattern, OnField field, OnWords words) {
    for (size_t i = 0; i < pattern.size();) {
        if (pattern[i] == L'\'') {
            if (i + 1 < pattern.size() && pattern[i + 1] == L'\'') {
                words(std::wstring_view(L"'"));
                i += 2;
                continue;
            }
            // To the quote that ends it, or the end of the pattern.
            size_t end = i + 1;
            while (end < pattern.size() && (pattern[end] != L'\'' || (end + 1 < pattern.size() && pattern[end + 1] == L'\''))) {
                const bool quote = pattern[end] == L'\'';
                words(pattern.substr(end, 1));
                end += quote ? 2 : 1;
            }
            i = end + 1;
            continue;
        }
        size_t end = i + 1;
        if (!Letter(pattern[i])) {
            words(pattern.substr(i, 1));
            i = end;
            continue;
        }
        while (end < pattern.size() && pattern[end] == pattern[i]) ++end;
        const std::wstring_view run = pattern.substr(i, end - i);
        const auto known = std::find_if(std::begin(kFields), std::end(kFields), [&](const auto &f) { return run == f.written; });
        field(run, known == std::end(kFields) ? Field::None : known->field);
        i = end;
    }
}

struct Names {
    const wchar_t *months[12], *shortMonths[12];
    const wchar_t *days[7], *shortDays[7];  // from Sunday, as SYSTEMTIME counts
    const wchar_t *am, *pm;
};

const Names kEnglish = {{L"January", L"February", L"March", L"April", L"May", L"June", L"July", L"August", L"September", L"October", L"November", L"December"},
                        {L"Jan", L"Feb", L"Mar", L"Apr", L"May", L"Jun", L"Jul", L"Aug", L"Sep", L"Oct", L"Nov", L"Dec"},
                        {L"Sunday", L"Monday", L"Tuesday", L"Wednesday", L"Thursday", L"Friday", L"Saturday"},
                        {L"Sun", L"Mon", L"Tue", L"Wed", L"Thu", L"Fri", L"Sat"},
                        L"AM",
                        L"PM"};
const Names kSimplified = {{L"一月", L"二月", L"三月", L"四月", L"五月", L"六月", L"七月", L"八月", L"九月", L"十月", L"十一月", L"十二月"},
                           {L"1月", L"2月", L"3月", L"4月", L"5月", L"6月", L"7月", L"8月", L"9月", L"10月", L"11月", L"12月"},
                           {L"星期日", L"星期一", L"星期二", L"星期三", L"星期四", L"星期五", L"星期六"},
                           {L"周日", L"周一", L"周二", L"周三", L"周四", L"周五", L"周六"},
                           L"上午",
                           L"下午"};
const Names kTraditional = {{L"一月", L"二月", L"三月", L"四月", L"五月", L"六月", L"七月", L"八月", L"九月", L"十月", L"十一月", L"十二月"},
                            {L"1月", L"2月", L"3月", L"4月", L"5月", L"6月", L"7月", L"8月", L"9月", L"10月", L"11月", L"12月"},
                            {L"星期日", L"星期一", L"星期二", L"星期三", L"星期四", L"星期五", L"星期六"},
                            {L"週日", L"週一", L"週二", L"週三", L"週四", L"週五", L"週六"},
                            L"上午",
                            L"下午"};
const Names kJapanese = {{L"1月", L"2月", L"3月", L"4月", L"5月", L"6月", L"7月", L"8月", L"9月", L"10月", L"11月", L"12月"},
                         {L"1月", L"2月", L"3月", L"4月", L"5月", L"6月", L"7月", L"8月", L"9月", L"10月", L"11月", L"12月"},
                         {L"日曜日", L"月曜日", L"火曜日", L"水曜日", L"木曜日", L"金曜日", L"土曜日"},
                         {L"日", L"月", L"火", L"水", L"木", L"金", L"土"},
                         L"午前",
                         L"午後"};

// Null for a language whose names are Windows'.
const Names *NamesOf(const std::wstring &language) {
    std::wstring tag = language;
    for (wchar_t &c : tag) c = c == L'_' ? L'-' : (wchar_t)std::towlower(c);
    const std::wstring first = tag.substr(0, tag.find(L'-'));
    if (first == L"en" || first.empty()) return &kEnglish;
    if (first == L"ja") return &kJapanese;
    if (first != L"zh") return nullptr;
    auto has = [&](const wchar_t *part) { return (tag + L"-").find(std::wstring(L"-") + part + L"-") != std::wstring::npos; };
    if (has(L"hans")) return &kSimplified;
    return has(L"hant") || has(L"tw") || has(L"hk") || has(L"mo") ? &kTraditional : &kSimplified;
}

std::wstring Standard(const std::wstring &language, LCTYPE what) {
    wchar_t name[80] = L"";
    return GetLocaleInfoEx(language.c_str(), what | LOCALE_NOUSEROVERRIDE, name, ARRAYSIZE(name)) ? name : L"";
}

std::wstring Digits(int value, int least) {
    std::wstring s = std::to_wstring(value);
    while ((int)s.size() < least) s.insert(s.begin(), L'0');
    return s;
}

// 0 for Sunday to 6, from the date alone (Sakamoto's method): a SYSTEMTIME's own may not be filled in.
int WeekdayOf(const SYSTEMTIME &t) {
    static const int kOffsets[] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
    const int month = std::clamp<int>(t.wMonth, 1, 12), year = t.wYear - (month < 3 ? 1 : 0);
    return (year + year / 4 - year / 100 + year / 400 + kOffsets[month - 1] + t.wDay) % 7;
}

}  // namespace

std::wstring Format(std::wstring_view pattern, const std::wstring &language, const SYSTEMTIME &t) {
    pattern = pattern.substr(0, kMaxPattern);
    const Names *names = NamesOf(language);
    const int month = std::clamp<int>(t.wMonth, 1, 12) - 1, day = WeekdayOf(t), hour12 = (t.wHour + 11) % 12 + 1;
    // Windows counts its days from Monday.
    const int monday = (day + 6) % 7;
    std::wstring out;
    Walk(
        pattern,
        [&](std::wstring_view run, Field f) {
            switch (f) {
            case Field::Year: out += Digits(t.wYear, 4); break;
            case Field::Year2: out += Digits(t.wYear % 100, 2); break;
            case Field::MonthName: out += names ? names->months[month] : Standard(language, LOCALE_SMONTHNAME1 + month); break;
            case Field::MonthShort: out += names ? names->shortMonths[month] : Standard(language, LOCALE_SABBREVMONTHNAME1 + month); break;
            case Field::Month2: out += Digits(month + 1, 2); break;
            case Field::Month: out += Digits(month + 1, 1); break;
            case Field::Day2: out += Digits(t.wDay, 2); break;
            case Field::Day: out += Digits(t.wDay, 1); break;
            case Field::DayName: out += names ? names->days[day] : Standard(language, LOCALE_SDAYNAME1 + monday); break;
            case Field::DayShort: out += names ? names->shortDays[day] : Standard(language, LOCALE_SABBREVDAYNAME1 + monday); break;
            case Field::Hour24_2: out += Digits(t.wHour, 2); break;
            case Field::Hour24: out += Digits(t.wHour, 1); break;
            case Field::Hour12_2: out += Digits(hour12, 2); break;
            case Field::Hour12: out += Digits(hour12, 1); break;
            case Field::Minute2: out += Digits(t.wMinute, 2); break;
            case Field::Minute: out += Digits(t.wMinute, 1); break;
            case Field::Second2: out += Digits(t.wSecond, 2); break;
            case Field::Second: out += Digits(t.wSecond, 1); break;
            case Field::Half: out += names ? (t.wHour < 12 ? names->am : names->pm) : Standard(language, t.wHour < 12 ? LOCALE_SAM : LOCALE_SPM); break;
            case Field::None: out += run; break;
            }
        },
        [&](std::wstring_view words) { out += words; });
    return out;
}

std::vector<std::wstring> Unknown(std::wstring_view pattern) {
    std::vector<std::wstring> out;
    Walk(
        pattern,
        [&](std::wstring_view run, Field f) {
            if (f == Field::None && std::find(out.begin(), out.end(), run) == out.end()) out.emplace_back(run);
        },
        [](std::wstring_view) {});
    return out;
}

bool HasSeconds(std::wstring_view pattern) {
    bool has = false;
    Walk(
        pattern, [&](std::wstring_view, Field f) { has = has || f == Field::Second || f == Field::Second2; }, [](std::wstring_view) {});
    return has;
}

}  // namespace animelogon::timeformat
