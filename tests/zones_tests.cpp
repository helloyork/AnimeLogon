// Time zones (zones.h): the time in a zone at a moment, daylight saving included, by Windows id and
// by IANA name; Time.at and Time.offset as a component's markup reads them, and as its scripts do.
#include <windows.h>

#include <memory>
#include <string>

#include "lauxlib.h"
#include "lua.h"

#include "animelogon/alcrender.h"
#include "animelogon/luaenv.h"
#include "animelogon/text.h"
#include "animelogon/zones.h"
#include "boxes.h"
#include "check.h"

using namespace animelogon;

namespace {

const RegionalFormat kUs{L"en-US", L"h:mm tt", L"dddd, MMMM d, yyyy"};

// The moment y-m-d h:m:s UTC, as FILETIME ticks.
uint64_t Utc(int y, int mo, int d, int h, int mi, int s = 0) {
    SYSTEMTIME t{};
    t.wYear = (WORD)y, t.wMonth = (WORD)mo, t.wDay = (WORD)d, t.wHour = (WORD)h, t.wMinute = (WORD)mi, t.wSecond = (WORD)s;
    FILETIME f{};
    SystemTimeToFileTime(&t, &f);
    return (uint64_t)f.dwHighDateTime << 32 | f.dwLowDateTime;
}

// This computer's clock at the moment `utc`, as its own time zone has it.
SYSTEMTIME Here(uint64_t utc) {
    const FILETIME f{(DWORD)(utc & 0xFFFFFFFFu), (DWORD)(utc >> 32)};
    SYSTEMTIME u{}, here{};
    DYNAMIC_TIME_ZONE_INFORMATION d{};
    GetDynamicTimeZoneInformation(&d);
    FileTimeToSystemTime(&f, &u);
    SystemTimeToTzSpecificLocalTimeEx(&d, &u, &here);
    return here;
}

// Days between two dates, b after a positive.
int DaysBetween(const SYSTEMTIME &a, const SYSTEMTIME &b) {
    auto day = [](const SYSTEMTIME &t) {
        SYSTEMTIME midnight{};
        midnight.wYear = t.wYear, midnight.wMonth = t.wMonth, midnight.wDay = t.wDay;
        FILETIME f{};
        SystemTimeToFileTime(&midnight, &f);
        return (long long)(((uint64_t)f.dwHighDateTime << 32 | f.dwLowDateTime) / 864000000000ull);
    };
    return (int)(day(b) - day(a));
}

std::shared_ptr<const alc::Component> Compile(const std::wstring &markup) {
    auto c = std::make_shared<alc::Component>();
    std::wstring error;
    if (!alc::Parse(ToUtf8(L"<meta format=\"2\" name=\"Test\"/>\n" + markup), c.get(), &error)) {
        std::printf("  %ls\n", error.c_str());
        return nullptr;
    }
    return c;
}

alc::Moment MomentAt(uint64_t utc) {
    alc::Moment m;
    m.local = Here(utc);
    m.utc = utc;
    m.format = kUs;
    m.locked = true;
    return m;
}

std::wstring Words(const std::wstring &markup, const alc::Moment &m, alc::Reads *read = nullptr) {
    const auto c = Compile(markup);
    if (!c) return L"(no component)";
    return boxes::Words(alc::Instance(c, {}).Render(m, read));
}

}  // namespace

TEST(zones_give_the_time_in_a_zone_with_its_daylight_saving) {
    SYSTEMTIME t{};
    int offset = 0;
    // New York keeps daylight saving: 5 hours behind UTC in January, 4 in July.
    CHECK(zones::TimeIn(L"Eastern Standard Time", Utc(2026, 1, 15, 12, 0), &t, &offset));
    CHECK(t.wDay == 15 && t.wHour == 7 && t.wMinute == 0 && offset == -300);
    CHECK(zones::TimeIn(L"Eastern Standard Time", Utc(2026, 7, 15, 12, 0), &t, &offset));
    CHECK(t.wHour == 8 && offset == -240);
    // Tokyo keeps none: 9 hours ahead all year. A Windows id is found in any case.
    CHECK(zones::TimeIn(L"Tokyo Standard Time", Utc(2026, 7, 15, 12, 0), &t, &offset) && t.wHour == 21 && offset == 540);
    CHECK(zones::TimeIn(L"tokyo standard time", Utc(2026, 1, 15, 12, 0), &t, &offset) && t.wHour == 21 && offset == 540);
    CHECK(zones::WindowsId(L"TOKYO STANDARD TIME") == L"Tokyo Standard Time");
    // India is half an hour off the hour.
    CHECK(zones::TimeIn(L"India Standard Time", Utc(2026, 1, 15, 12, 0, 15), &t, &offset));
    CHECK(t.wHour == 17 && t.wMinute == 30 && t.wSecond == 15 && offset == 330);
    // Kiritimati, 14 hours ahead, is already in tomorrow; Baker Island, 12 behind, still in today.
    CHECK(zones::TimeIn(L"Line Islands Standard Time", Utc(2026, 1, 15, 12, 30), &t, &offset));
    CHECK(t.wDay == 16 && t.wHour == 2 && t.wMinute == 30 && offset == 840);
    CHECK(zones::TimeIn(L"Dateline Standard Time", Utc(2026, 1, 15, 3, 0), &t, &offset) && t.wDay == 14 && t.wHour == 15 && offset == -720);
    // Zones Windows does not know.
    CHECK(!zones::TimeIn(L"Mars Standard Time", Utc(2026, 1, 15, 12, 0), &t, &offset));
    CHECK(!zones::TimeIn(L"", Utc(2026, 1, 15, 12, 0), &t, &offset));
    CHECK(zones::WindowsId(L"Nowhere/Atlantis").empty() && zones::WindowsId(std::wstring(300, L'x')).empty());
    // This computer's own offset is its zone's at that moment.
    const uint64_t at = Utc(2026, 7, 15, 12, 0);
    CHECK(zones::LocalOffset(at) == zones::OffsetOf(Here(at), at));
}

TEST(zones_take_iana_names_through_windows_icu) {
    CHECK(zones::WindowsId(L"Asia/Tokyo") == L"Tokyo Standard Time");
    CHECK(zones::WindowsId(L"America/New_York") == L"Eastern Standard Time");
    CHECK(zones::WindowsId(L"Asia/Kolkata") == L"India Standard Time");
    CHECK(zones::WindowsId(L"Asia/Calcutta") == L"India Standard Time");  // its older name
    CHECK(zones::WindowsId(L"Asia/Shanghai") == L"China Standard Time");
    CHECK(zones::WindowsId(L"Etc/UTC") == L"UTC");
    SYSTEMTIME t{};
    int offset = 0;
    // London: an hour ahead of UTC in summer, on it in winter.
    CHECK(zones::TimeIn(L"Europe/London", Utc(2026, 7, 1, 12, 0), &t, &offset) && t.wHour == 13 && offset == 60);
    CHECK(zones::TimeIn(L"Europe/London", Utc(2026, 1, 1, 12, 0), &t, &offset) && t.wHour == 12 && offset == 0);
    CHECK(zones::TimeIn(L"Asia/Kolkata", Utc(2026, 1, 15, 12, 0), &t, &offset) && offset == 330);
}

TEST(zones_time_at_reads_the_time_in_a_zone_in_the_markup) {
    // 2026-01-15, a Thursday, 12:30:15 UTC: 21:30 in Tokyo, 18:00 in India, 07:30 in New York, and
    // already 02:30 on Friday in Kiritimati.
    const uint64_t utc = Utc(2026, 1, 15, 12, 30, 15);
    const alc::Moment m = MomentAt(utc);
    const std::wstring markup =
        L"<div>"
        L"<p>{Time.at('Tokyo Standard Time').hour}:{Time.at('Asia/Tokyo').minute}:{Time.at('Asia/Tokyo').second}</p>"
        L"<p>{Time.at('India Standard Time').text} {Time.at('India Standard Time').ampm} {Time.at('Asia/Kolkata').offset}</p>"
        L"<p>{Time.at('America/New_York').dayname} {Time.at('America/New_York').offset}</p>"
        L"<p>{Time.at('Line Islands Standard Time').dayname}</p>"
        L"<p>{Time.at('Mars') == nil} {Time.at(5) == nil} {Time.at('Nowhere/Atlantis') == nil}</p>"
        L"<p>{Time.offset}</p>"
        L"</div>";
    SYSTEMTIME india{}, kiritimati{}, newYork{};
    zones::TimeIn(L"India Standard Time", utc, &india, nullptr);
    zones::TimeIn(L"Line Islands Standard Time", utc, &kiritimati, nullptr);
    zones::TimeIn(L"Eastern Standard Time", utc, &newYork, nullptr);
    const std::wstring expected = L"21:30:15|" + FillText(L"{time}", kUs, ClockStyle{}, india) + L" PM 330|Thursday -300|Friday|true true true|" +
                                  std::to_wstring(zones::LocalOffset(utc));
    CHECK(Words(markup, m) == expected);
    CHECK(FillText(L"{time}", kUs, ClockStyle{}, india) == L"6:00");
    // Its date against this computer's.
    const std::wstring days = L"<div><p>{Time.at('Line Islands Standard Time').day} {Time.at('Dateline Standard Time').day} "
                              L"{Time.at('UTC').day}</p></div>";
    SYSTEMTIME baker{}, zulu{};
    zones::TimeIn(L"Dateline Standard Time", utc, &baker, nullptr);
    zones::TimeIn(L"UTC", utc, &zulu, nullptr);
    CHECK(Words(days, m) == std::to_wstring(DaysBetween(m.local, kiritimati)) + L" " + std::to_wstring(DaysBetween(m.local, baker)) + L" " +
                                std::to_wstring(DaysBetween(m.local, zulu)));
    // Its words as the clock's style writes them: 24 hours, no AM/PM.
    alc::Moment h24 = m;
    h24.style.hours = ClockHours::H24;
    CHECK(Words(L"<div><p>{Time.at('India Standard Time').text}{Time.at('India Standard Time').ampm}</p></div>", h24) == L"18:00");
    // A moment drawn at a time of its own (a preview): the zone's time follows the clock's, not the
    // system's moment.
    alc::Moment preview = m;
    preview.utc = Utc(2030, 6, 1, 0, 0);
    CHECK(Words(L"<div><p>{Time.at('Tokyo Standard Time').hour}:{Time.at('Tokyo Standard Time').minute}</p></div>", preview) == L"21:30");
}

TEST(zones_time_at_is_evaluated_each_second_only_when_it_reads_seconds) {
    const alc::Moment m = MomentAt(Utc(2026, 1, 15, 12, 30, 15));
    alc::Reads r;
    Words(L"<div><p>{Time.at('Asia/Tokyo').hour}:{Time.at('Asia/Tokyo').minute}</p></div>", m, &r);
    CHECK(!r.seconds);
    Words(L"<div><p>{Time.at('Asia/Tokyo').second}</p></div>", m, &r);
    CHECK(r.seconds);
    Words(L"<div><p>{Time.at('UTC').text} {Time.at('UTC').day} {Time.at('UTC').offset}</p></div>", m, &r);
    CHECK(!r.seconds);
    // Read whole -- kept by a {@const}, as Time is, or walked -- it may read the seconds.
    Words(L"<div><p>{@const z = Time.at('UTC')}{z.text}</p></div>", m, &r);
    CHECK(r.seconds);
    Words(L"<div><p>{#each Time.at('UTC') as x}{x}{/each}</p></div>", m, &r);
    CHECK(r.seconds);
    // A zone Windows does not know reads nothing.
    Words(L"<div><p>{Time.at('Mars') and Time.at('Mars').second}</p></div>", m, &r);
    CHECK(!r.seconds);
}

TEST(zones_time_at_and_time_offset_in_a_script) {
    luaenv::State s;
    CHECK(s.ok());
    lua_State *L = s.L();
    std::string error;
    CHECK(s.Protected([&](lua_State *L2) {
        luaenv::SetTime(L2, zones::ClockValue(kUs, ClockStyle{}), expr::Value());
    }, &error));
    auto value = [&](const std::string &expression) {
        std::string out;
        if (!s.Load("return " + expression, "test", 1, &error)) return "compile: " + error;
        if (lua_pcall(L, 0, 1, 0) != LUA_OK) {
            out = std::string("error: ") + (lua_tostring(L, -1) ? lua_tostring(L, -1) : "?");
            lua_pop(L, 1);
            return out;
        }
        size_t n = 0;
        const char *text = luaL_tolstring(L, -1, &n);
        out.assign(text, n);
        lua_pop(L, 2);
        return out;
    };
    CHECK(value("Time.at('Tokyo Standard Time').offset") == "540");
    CHECK(value("Time.at('Asia/Kolkata').offset") == "330");
    CHECK(value("Time.at('Asia/Tokyo').hour == (os.date('!*t').hour + 9) % 24 or os.date('!*t').min == 59") == "true");
    CHECK(value("type(Time.at('Asia/Tokyo').text) == 'string' and type(Time.at('Asia/Tokyo').dayname) == 'string'") == "true");
    CHECK(value("Time.at('Mars')") == "nil");
    CHECK(value("select(2, pcall(Time.at, 5))").find("time zone's name") != std::string::npos);
    SYSTEMTIME local{};
    GetLocalTime(&local);
    FILETIME f{};
    GetSystemTimeAsFileTime(&f);
    CHECK(value("Time.offset") == std::to_string(zones::LocalOffset((uint64_t)f.dwHighDateTime << 32 | f.dwLowDateTime)));
    CHECK(value("select(2, pcall(function() Time.offset = 1 end))").find("read-only") != std::string::npos);
    CHECK(value("Time.year") == "nil");
}
