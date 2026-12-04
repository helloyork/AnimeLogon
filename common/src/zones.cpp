#include "animelogon/zones.h"

#include <cmath>
#include <memory>
#include <utility>
#include <vector>

#include "animelogon/alctext.h"

namespace animelogon::zones {
namespace {

using expr::Value;

// A Windows id (the registry key's name) is at most 127 characters; IANA names are far shorter.
constexpr size_t kMaxName = 128;

// Windows' time zones as EnumDynamicTimeZoneInformation lists them, read once for the process.
const std::vector<DYNAMIC_TIME_ZONE_INFORMATION> &Known() {
    static const std::vector<DYNAMIC_TIME_ZONE_INFORMATION> zones = [] {
        std::vector<DYNAMIC_TIME_ZONE_INFORMATION> out;
        for (DWORD i = 0; i < 1024; ++i) {
            DYNAMIC_TIME_ZONE_INFORMATION z{};
            if (EnumDynamicTimeZoneInformation(i, &z) != ERROR_SUCCESS) break;
            out.push_back(z);
        }
        return out;
    }();
    return zones;
}

// The zone whose Windows id is `id`, in any case; null for none.
const DYNAMIC_TIME_ZONE_INFORMATION *Find(std::wstring_view id) {
    if (id.empty() || id.size() >= kMaxName) return nullptr;
    for (const DYNAMIC_TIME_ZONE_INFORMATION &z : Known())
        if (CompareStringOrdinal(z.TimeZoneKeyName, -1, id.data(), (int)id.size(), TRUE) == CSTR_EQUAL) return &z;
    return nullptr;
}

// The zone `zone` names: a Windows id, else an IANA name ICU knows a Windows id for.
const DYNAMIC_TIME_ZONE_INFORMATION *Zone(std::wstring_view zone) {
    if (const DYNAMIC_TIME_ZONE_INFORMATION *z = Find(zone)) return z;
    if (zone.empty() || zone.size() >= kMaxName) return nullptr;
    const std::wstring id = alc::WindowsZoneOf(zone);
    return id.empty() ? nullptr : Find(id);
}

uint64_t Ticks(const FILETIME &f) { return (uint64_t)f.dwHighDateTime << 32 | f.dwLowDateTime; }

bool TicksOf(const SYSTEMTIME &t, uint64_t *out) {
    FILETIME f{};
    if (!SystemTimeToFileTime(&t, &f)) return false;
    *out = Ticks(f);
    return true;
}

bool SystemOf(uint64_t ticks, SYSTEMTIME *out) {
    const FILETIME f{(DWORD)(ticks & 0xFFFFFFFFu), (DWORD)(ticks >> 32)};
    return FileTimeToSystemTime(&f, out) != FALSE;
}

// Ticks (100 ns) as whole minutes, to the nearest.
int Minutes(int64_t ticks) { return (int)std::llround((double)ticks / 6e8); }

// The days from 1970-01-01 to a date of the proleptic Gregorian calendar.
long long DayNumber(const SYSTEMTIME &t) {
    long long y = t.wYear;
    const unsigned m = t.wMonth, d = t.wDay;
    y -= m <= 2;
    const long long era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = (unsigned)(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (long long)doe - 719468;
}

bool SameMinute(const SYSTEMTIME &a, const SYSTEMTIME &b) {
    return a.wYear == b.wYear && a.wMonth == b.wMonth && a.wDay == b.wDay && a.wHour == b.wHour && a.wMinute == b.wMinute;
}

void Put(expr::Table &t, const wchar_t *name, Value v) {
    if (!v.nil()) t.fields[name] = std::move(v);
}

Value Words(std::wstring words) { return words.empty() ? Value() : Value::String(std::move(words)); }

}  // namespace

std::wstring WindowsId(std::wstring_view zone) {
    const DYNAMIC_TIME_ZONE_INFORMATION *z = Zone(zone);
    return z ? std::wstring(z->TimeZoneKeyName) : std::wstring();
}

bool TimeIn(std::wstring_view zone, uint64_t utc, SYSTEMTIME *local, int *offset) {
    const DYNAMIC_TIME_ZONE_INFORMATION *z = Zone(zone);
    SYSTEMTIME u{}, there{};
    uint64_t ticks = 0;
    if (!z || !SystemOf(utc, &u) || !SystemTimeToTzSpecificLocalTimeEx(z, &u, &there) || !TicksOf(there, &ticks)) return false;
    if (local) *local = there;
    if (offset) *offset = Minutes((int64_t)(ticks - utc));
    return true;
}

int OffsetOf(const SYSTEMTIME &local, uint64_t utc) {
    uint64_t ticks = 0;
    return TicksOf(local, &ticks) ? Minutes((int64_t)(ticks - utc)) : 0;
}

int LocalOffset(uint64_t utc) {
    DYNAMIC_TIME_ZONE_INFORMATION d{};
    SYSTEMTIME u{}, here{};
    if (GetDynamicTimeZoneInformation(&d) == TIME_ZONE_ID_INVALID || !SystemOf(utc, &u) || !SystemTimeToTzSpecificLocalTimeEx(&d, &u, &here))
        return 0;
    return OffsetOf(here, utc);
}

uint64_t MomentOf(const SYSTEMTIME &local, uint64_t utc) {
    DYNAMIC_TIME_ZONE_INFORMATION d{};
    if (GetDynamicTimeZoneInformation(&d) == TIME_ZONE_ID_INVALID) return utc;
    SYSTEMTIME u{}, seen{};
    if (utc && SystemOf(utc, &u) && SystemTimeToTzSpecificLocalTimeEx(&d, &u, &seen) && SameMinute(seen, local)) return utc;
    uint64_t ticks = 0;
    if (TzSpecificLocalTimeToSystemTimeEx(&d, &local, &u) && TicksOf(u, &ticks)) return ticks;
    return utc;
}

Value At(const Value &zone, uint64_t utc, const SYSTEMTIME &local, const RegionalFormat &format, const ClockStyle &style) {
    if (zone.type() != Value::Type::String) return {};
    SYSTEMTIME there{};
    int offset = 0;
    if (!TimeIn(zone.string(), utc, &there, &offset)) return {};
    expr::Table t;
    Put(t, L"hour", Value::Number(there.wHour));
    Put(t, L"minute", Value::Number(there.wMinute));
    Put(t, L"second", Value::Number(there.wSecond));
    Put(t, L"text", Words(FillText(L"{time}", format, style, there)));
    Put(t, L"ampm", Words(FillText(L"{ampm}", format, style, there)));
    Put(t, L"dayname", Words(FillText(L"{weekday}", format, style, there)));
    Put(t, L"offset", Value::Number(offset));
    Put(t, L"day", Value::Number((double)(DayNumber(there) - DayNumber(local))));
    return Value::Of(std::make_shared<const expr::Table>(std::move(t)));
}

Value ClockValue(const RegionalFormat &format, const ClockStyle &style) {
    expr::Table t;
    Put(t, L"locale", Value::String(format.locale));
    Put(t, L"shortTime", Value::String(format.shortTime));
    Put(t, L"longDate", Value::String(format.longDate));
    Put(t, L"hours", Value::String(ToString(style.hours)));
    Put(t, L"ampm", Value::Boolean(style.ampm));
    Put(t, L"date", Value::String(ToString(style.date)));
    return Value::Of(std::make_shared<const expr::Table>(std::move(t)));
}

void ClockFrom(const Value &value, RegionalFormat *format, ClockStyle *style) {
    *format = RegionalFormat{};
    *style = ClockStyle{};
    const expr::Table *t = value.table();
    if (!t) return;
    // Text no longer than a format's pictures and a locale name ever are.
    auto text = [&](const wchar_t *name) {
        const Value v = t->Field(name);
        return v.type() == Value::Type::String && v.string().size() <= 256 ? v.string() : std::wstring();
    };
    format->locale = text(L"locale");
    format->shortTime = text(L"shortTime");
    format->longDate = text(L"longDate");
    Parse(text(L"hours"), &style->hours);
    Parse(text(L"date"), &style->date);
    const Value ampm = t->Field(L"ampm");
    if (ampm.type() == Value::Type::Boolean) style->ampm = ampm.boolean();
}

}  // namespace animelogon::zones
