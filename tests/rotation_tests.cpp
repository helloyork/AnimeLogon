// The theme list the logon screen moves through (rotation.h), its keys in settings.ini, and the
// file that hands the sign-in picture to the agent (signin.h).
#include "check.h"

#include <windows.h>
#include <aclapi.h>
#include <sddl.h>
#include <wincrypt.h>

#include <cstdio>
#include <cstring>
#include <map>
#include <set>

#include "animelogon/lockrestore.h"
#include "animelogon/machine.h"
#include "animelogon/paths.h"
#include "animelogon/rotation.h"
#include "animelogon/secure.h"
#include "animelogon/settings.h"
#include "animelogon/signin.h"
#include "animelogon/text.h"
#include "junction.h"

using namespace animelogon;

namespace {

const std::wstring kA = L"aaaaaaaaaaaaaaaa", kB = L"bbbbbbbbbbbbbbbb", kC = L"cccccccccccccccc",
                   kD = L"dddddddddddddddd";
constexpr uint64_t kMinute = 60 * rotation::kTicksPerSecond;
constexpr uint64_t kT0 = 133'000'000'000'000'000ull;

Settings Rotating(std::vector<std::wstring> themes, RotationOrder order = RotationOrder::Sequential) {
    Settings s;
    s.theme = themes.empty() ? std::wstring(L"default") : themes.front();
    s.rotation = true;
    s.rotationThemes = std::move(themes);
    s.rotationMinutes = 10;
    s.rotationOrder = order;
    return s;
}

size_t First(size_t) { return 0; }

// The main list alone; a clock in UTC.
rotation::Lists Main(std::vector<std::wstring> ids) { return {std::move(ids)}; }
rotation::Lists Main(rotation::Lists lists) { return lists; }
rotation::Clock At(uint64_t t) { return {t, t}; }

}  // namespace

TEST(RotationKeysRoundTrip) {
    const Settings d;
    CHECK(!d.rotation && d.rotationThemes.empty() && d.rotationTrigger == RotationTrigger::Interval &&
          d.rotationMinutes == kRotationMinutes && d.rotationOrder == RotationOrder::Sequential && d.themeChosen == 0);
    Settings s;
    s.themeChosen = 12;
    s.rotation = true;
    s.rotationThemes = {kA, L"default", kB};
    s.rotationTrigger = RotationTrigger::Lock;
    s.rotationMinutes = 45;
    s.rotationOrder = RotationOrder::Shuffle;
    std::vector<std::wstring> problems;
    const Settings t = ParseSettings(SerializeSettings(s), &problems);
    CHECK(problems.empty());
    CHECK(t.rotation && t.rotationThemes == s.rotationThemes && t.rotationTrigger == RotationTrigger::Lock &&
          t.rotationMinutes == 45 && t.rotationOrder == RotationOrder::Shuffle && t.themeChosen == 12);
    CHECK(ParseSettings(L"theme = default\r\ntheme_chosen = -1\r\n").themeChosen == 0);
    CHECK(ParseSettings(L"theme = default\r\ntheme_chosen = x\r\n").themeChosen == 0);
}

TEST(RotationKeysAreChecked) {
    std::vector<std::wstring> problems;
    // Too short an interval, an unknown trigger and order keep their defaults; a bad id is left out.
    const Settings s = ParseSettings(L"theme = default\r\nrotation_minutes = 4\r\nrotation_trigger = hourly\r\n"
                                     L"rotation_order = random\r\nrotation_themes = " + kA + L",../x," + kA + L"," + kB + L"\r\n",
                                     &problems);
    CHECK(s.rotationMinutes == kRotationMinutes && s.rotationTrigger == RotationTrigger::Interval &&
          s.rotationOrder == RotationOrder::Sequential);
    CHECK(s.rotationThemes == (std::vector<std::wstring>{kA, kB}));
    CHECK(problems.size() == 4);
    CHECK(ParseSettings(L"theme = default\r\nrotation_minutes = 1441\r\n").rotationMinutes == kRotationMinutes);
    CHECK(ParseSettings(L"theme = default\r\nrotation_minutes = 5\r\n").rotationMinutes == 5);
}

TEST(RotationStateRoundTrips) {
    rotation::State s;
    s.themes = {kA, kB, L"default"};
    s.current = kB;
    s.chosen = kA;
    s.choice = 7;
    s.since = kT0;
    s.screen = kT0 + 5;
    s.bag = {L"default"};
    rotation::State t;
    CHECK(rotation::Parse(rotation::Serialize(s), &t));
    CHECK(t.themes == s.themes && t.current == kB && t.chosen == kA && t.choice == 7 && t.since == kT0 &&
          t.screen == kT0 + 5 && t.bag == s.bag);
    CHECK(!rotation::Parse("format=1\nchoice=-1\n", &t));
    // Refused: no format, a key twice, an id out of shape, a repeated id, an unknown key.
    CHECK(!rotation::Parse("themes=\nsince=1\n", &t));
    CHECK(!rotation::Parse("format=1\nsince=1\nsince=2\n", &t));
    CHECK(!rotation::Parse("format=1\ncurrent=..\\x\n", &t));
    CHECK(!rotation::Parse("format=1\nthemes=aaaaaaaaaaaaaaaa,aaaaaaaaaaaaaaaa\n", &t));
    CHECK(!rotation::Parse("format=1\npath=C:\\x\n", &t));
}

TEST(RotationShowsWhatItHasGotTo) {
    Settings s = Rotating({kA, kB, kC});
    rotation::State st;
    // Nothing looked at yet: the theme chosen.
    CHECK(rotation::Shown(s, st) == kA);
    st.current = kB;
    st.chosen = kA;
    CHECK(rotation::Shown(s, st) == kB);
    CHECK(rotation::WithShown(s, st).theme == kB);
    // Chosen by hand since: shown at once.
    s.theme = kC;
    CHECK(rotation::Shown(s, st) == kC);
    // Off, or the theme it got to taken out of the list: the theme chosen.
    s.theme = kA;
    s.rotation = false;
    CHECK(rotation::Shown(s, st) == kA);
    s.rotation = true;
    s.rotationThemes = {kA, kC};
    CHECK(rotation::Shown(s, st) == kA);
}

TEST(RotationMovesOnEveryInterval) {
    const Settings s = Rotating({kA, kB, kC});
    const std::vector<std::wstring> playable = s.rotationThemes;
    rotation::State st;
    bool moved = true;
    // The first look starts at the theme chosen and counts from then.
    CHECK(rotation::Advance(s, Main(playable), At(kT0), &st, &moved, First));
    CHECK(!moved && st.current == kA && st.chosen == kA && st.since == kT0 && st.themes == playable);
    CHECK(!rotation::Advance(s, Main(playable), At(kT0 + 9 * kMinute), &st, &moved, First) && !moved);
    CHECK(rotation::NextAt(s, st) == kT0 + 10 * kMinute);
    CHECK(rotation::Advance(s, Main(playable), At(kT0 + 10 * kMinute), &st, &moved, First) && moved && st.current == kB);
    CHECK(rotation::Shown(s, st) == kB && st.since == kT0 + 10 * kMinute);
    // Long away: one step, not several.
    CHECK(rotation::Advance(s, Main(playable), At(kT0 + 500 * kMinute), &st, &moved, First) && st.current == kC);
    CHECK(rotation::Advance(s, Main(playable), At(kT0 + 510 * kMinute), &st, &moved, First) && st.current == kA);
    // A clock set back counts from now.
    CHECK(rotation::Advance(s, Main(playable), At(kT0), &st, &moved, First) && !moved && st.since == kT0);
}

TEST(RotationMovesAfterEachLogonScreen) {
    Settings s = Rotating({kA, kB});
    s.rotationTrigger = RotationTrigger::Lock;
    rotation::State st;
    bool moved = false;
    st.screen = kT0 - 100;  // the boot's logon screen, before anyone signed in
    rotation::Advance(s, Main(s.rotationThemes), At(kT0), &st, &moved, First);
    CHECK(st.current == kA && rotation::NextAt(s, st) == 0);
    CHECK(!rotation::Advance(s, Main(s.rotationThemes), At(kT0 + 1000 * kMinute), &st, &moved, First));
    st.screen = kT0 + 1000 * kMinute + 1;
    CHECK(rotation::Advance(s, Main(s.rotationThemes), At(kT0 + 1000 * kMinute + 2), &st, &moved, First) && moved);
    CHECK(st.current == kB);
}

TEST(RotationShuffleShowsEachThemeOnceARound) {
    const Settings s = Rotating({kA, kB, kC, kD}, RotationOrder::Shuffle);
    const std::vector<std::wstring> playable = s.rotationThemes;
    rotation::State st;
    bool moved = false;
    unsigned seed = 7;
    auto pick = [&](size_t n) { seed = seed * 1103515245u + 12345u; return (size_t)(seed >> 8) % n; };
    rotation::Advance(s, Main(playable), At(kT0), &st, &moved, pick);
    uint64_t now = kT0;
    // The first round is the other three themes, each once.
    std::set<std::wstring> seen;
    for (int i = 0; i < 3; ++i) {
        now += 10 * kMinute;
        rotation::Advance(s, Main(playable), At(now), &st, &moved, pick);
        CHECK(moved && st.current != kA);
        seen.insert(st.current);
    }
    CHECK(seen.size() == 3);
    // Never the same theme twice running, and in the long run each about as often.
    std::map<std::wstring, int> count;
    std::wstring last = st.current;
    for (int i = 0; i < 400; ++i) {
        now += 10 * kMinute;
        rotation::Advance(s, Main(playable), At(now), &st, &moved, pick);
        CHECK(moved && st.current != last);
        last = st.current;
        ++count[st.current];
    }
    CHECK(count.size() == 4);
    for (const auto &[id, n] : count) CHECK(n >= 70 && n <= 130);
}

TEST(RotationFollowsTheListAndTheHand) {
    Settings s = Rotating({kA, kB, kC});
    rotation::State st;
    bool moved = false;
    rotation::Advance(s, Main(s.rotationThemes), At(kT0), &st, &moved, First);
    rotation::Advance(s, Main(s.rotationThemes), At(kT0 + 10 * kMinute), &st, &moved, First);
    CHECK(st.current == kB);
    // A theme added: the one shown stays, the time counted goes on.
    s.rotationThemes = {kA, kB, kC, kD};
    CHECK(rotation::Advance(s, Main(s.rotationThemes), At(kT0 + 11 * kMinute), &st, &moved, First) && !moved);
    CHECK(st.current == kB && st.since == kT0 + 10 * kMinute && st.themes.size() == 4);
    // The one shown taken out: the theme chosen when it is in the list, else the first.
    s.rotationThemes = {kC, kD};
    CHECK(rotation::Advance(s, Main(s.rotationThemes), At(kT0 + 12 * kMinute), &st, &moved, First) && moved && st.current == kC);
    // A listed theme chosen by hand: shown at once, and the rotation goes on from it.
    s.theme = kD;
    CHECK(rotation::Shown(s, st) == kD);
    CHECK(rotation::Advance(s, Main(s.rotationThemes), At(kT0 + 13 * kMinute), &st, &moved, First) && !moved);
    CHECK(st.current == kD && st.chosen == kD && st.since == kT0 + 13 * kMinute);
    // Uninstalled themes are not played; one theme left never moves.
    const auto playable = rotation::Playable(s, [&](const std::wstring &id) { return id == kC; });
    CHECK(playable == (rotation::Lists{{kC}}));
    CHECK(rotation::Advance(s, Main(playable), At(kT0 + 900 * kMinute), &st, &moved, First) && st.current == kC);
    CHECK(!rotation::Advance(s, Main(playable), At(kT0 + 2000 * kMinute), &st, &moved, First));
    // Off: nothing changes.
    s.rotation = false;
    CHECK(!rotation::Advance(s, Main(s.rotationThemes), At(kT0 + 3000 * kMinute), &st, &moved, First));
}

TEST(RotationShowsTheThemeChosenAgainAfterItMovedOn) {
    Settings s = Rotating({kA, kB, kC});
    rotation::State st;
    bool moved = false;
    rotation::Advance(s, Main(s.rotationThemes), At(kT0), &st, &moved, First);
    rotation::Advance(s, Main(s.rotationThemes), At(kT0 + 10 * kMinute), &st, &moved, First);
    CHECK(st.current == kB && rotation::Shown(s, st) == kB);
    // The theme chosen last, chosen again: `theme` stays the same, the count of choices does not.
    // Shown at once, and the list goes on from it.
    s.themeChosen++;
    CHECK(rotation::Shown(s, st) == kA);
    CHECK(rotation::Advance(s, Main(s.rotationThemes), At(kT0 + 11 * kMinute), &st, &moved, First) && !moved);
    CHECK(st.current == kA && st.chosen == kA && st.choice == s.themeChosen && st.since == kT0 + 11 * kMinute);
    CHECK(!rotation::Advance(s, Main(s.rotationThemes), At(kT0 + 12 * kMinute), &st, &moved, First));
    CHECK(rotation::Advance(s, Main(s.rotationThemes), At(kT0 + 21 * kMinute), &st, &moved, First) && moved && st.current == kB);
    // Paused and then started again by choosing that theme once more: it starts from that theme.
    s.rotation = false;
    CHECK(rotation::Pause(&st));
    s.rotation = true;
    s.themeChosen++;
    CHECK(rotation::Shown(s, st) == kA);
    CHECK(rotation::Advance(s, Main(s.rotationThemes), At(kT0 + 22 * kMinute), &st, &moved, First) && st.current == kA);
    // A rotation.ini from before the count, with a settings.ini from before it too: nothing new chosen.
    rotation::State old;
    old.themes = {kA, kB, kC};
    old.current = kC;
    old.chosen = kA;
    Settings before = Rotating({kA, kB, kC});
    CHECK(rotation::Shown(before, old) == kC);
}

TEST(RotationTellsWhatComesNext) {
    using Ids = std::vector<std::wstring>;
    Settings s = Rotating({kA, kB, kC, kD});
    rotation::State st;
    bool moved = false;
    rotation::Advance(s, Main(s.rotationThemes), At(kT0), &st, &moved, First);
    CHECK(rotation::Upcoming(s, Main(s.rotationThemes), st) == (Ids{kB, kC, kD}));
    // Round the end of the list.
    rotation::Advance(s, Main(s.rotationThemes), At(kT0 + 20 * kMinute), &st, &moved, First);
    rotation::Advance(s, Main(s.rotationThemes), At(kT0 + 40 * kMinute), &st, &moved, First);
    CHECK(st.current == kC && rotation::Upcoming(s, Main(s.rotationThemes), st) == (Ids{kD, kA, kB}));
    // A theme chosen by hand counts at once, before the logon screen has looked.
    s.theme = kB;
    CHECK(rotation::Upcoming(s, Main(s.rotationThemes), st) == (Ids{kC, kD, kA}));
    // Uninstalled themes are passed over; with one theme, or off, nothing comes next.
    CHECK(rotation::Upcoming(s, Main({kA, kB, kD}), st) == (Ids{kD, kA}));
    CHECK(rotation::Upcoming(s, Main({kB}), st).empty());
    s.rotation = false;
    CHECK(rotation::Upcoming(s, Main(s.rotationThemes), st).empty());

    // Shuffled: the rest of the round, which is exactly what Advance will show.
    Settings r = Rotating({kA, kB, kC, kD}, RotationOrder::Shuffle);
    rotation::State sh;
    unsigned seed = 3;
    auto pick = [&](size_t n) { seed = seed * 1103515245u + 12345u; return (size_t)(seed >> 8) % n; };
    rotation::Advance(r, Main(r.rotationThemes), At(kT0), &sh, &moved, pick);
    CHECK(rotation::Upcoming(r, Main(r.rotationThemes), sh).empty());  // no round drawn yet
    rotation::Advance(r, Main(r.rotationThemes), At(kT0 + 10 * kMinute), &sh, &moved, pick);
    const Ids next = rotation::Upcoming(r, Main(r.rotationThemes), sh);
    CHECK(next.size() == 2);
    uint64_t now = kT0 + 10 * kMinute;
    for (const std::wstring &id : next) {
        now += 10 * kMinute;
        rotation::Advance(r, Main(r.rotationThemes), At(now), &sh, &moved, pick);
        CHECK(sh.current == id);
    }
    // A theme taken out of the list drops out of the round.
    rotation::Advance(r, Main(r.rotationThemes), At(now + 10 * kMinute), &sh, &moved, pick);
    const Ids round = rotation::Upcoming(r, Main(r.rotationThemes), sh);
    CHECK(round.size() == 2);
    CHECK(rotation::Upcoming(r, Main({sh.current, round[1]}), sh) == (Ids{round[1]}));
}

namespace {

// A moment on the local wall clock, in FILETIME ticks.
uint64_t Local(int day, int hour, int minute = 0, int month = 11, int year = 2026) {
    SYSTEMTIME st{};
    st.wYear = (WORD)year;
    st.wMonth = (WORD)month;
    st.wDay = (WORD)day;
    st.wHour = (WORD)hour;
    st.wMinute = (WORD)minute;
    FILETIME ft{};
    SystemTimeToFileTime(&st, &ft);
    return (uint64_t)ft.dwHighDateTime << 32 | ft.dwLowDateTime;
}
// November 2026: the 23rd is a Monday, the 27th a Friday.
constexpr int kMon = 23, kFri = 27, kSat = 28, kSun = 29;

RotationPeriod Period(const wchar_t *time, std::vector<std::wstring> themes, uint8_t days = kEveryDay,
                      RotationTrigger trigger = RotationTrigger::Start) {
    RotationPeriod p;
    CHECK(ParsePeriodTime(time, &p.start, &p.end));
    p.themes = std::move(themes);
    p.days = days;
    p.trigger = trigger;
    return p;
}

// The rotation's lists as the overlay hands them over: every theme installed.
rotation::Lists All(const Settings &s) {
    return rotation::Playable(s, [](const std::wstring &) { return true; });
}

}  // namespace

TEST(RotationPeriodKeysRoundTrip) {
    Settings s;
    s.rotationPeriods = {Period(L"22:00-06:00", {kB, kC}, 1 << 4, RotationTrigger::Interval),
                         Period(L"00:00-00:00", {kD}, 1 << 5 | 1 << 6)};
    s.rotationPeriods[0].minutes = 90;
    s.rotationPeriods[0].order = RotationOrder::Shuffle;
    const std::wstring text = SerializeSettings(s);
    CHECK(text.find(L"rotation_period.1.time = 22:00-06:00\r\nrotation_period.1.days = fri\r\n") != std::wstring::npos);
    CHECK(text.find(L"rotation_period.2.days = sat,sun\r\n") != std::wstring::npos);
    std::vector<std::wstring> problems;
    const Settings t = ParseSettings(text, &problems);
    CHECK(problems.empty());
    CHECK(t.rotationPeriods == s.rotationPeriods);
    // The trigger that waits for a period to begin is a value of the main list's key too.
    CHECK(ParseSettings(L"theme = default\r\nrotation_trigger = start\r\n").rotationTrigger == RotationTrigger::Start);
}

TEST(RotationPeriodKeysAreChecked) {
    int a = 0, b = 0;
    uint8_t days = 0;
    CHECK(ParsePeriodTime(L"06:30 - 23:59", &a, &b) && a == 390 && b == 1439);
    CHECK(!ParsePeriodTime(L"24:00-06:00", &a, &b) && !ParsePeriodTime(L"6:00-07:00", &a, &b) &&
          !ParsePeriodTime(L"06:00", &a, &b) && !ParsePeriodTime(L"06:60-07:00", &a, &b));
    CHECK(ParsePeriodDays(L"Sun, mon", &days) && days == (1 | 1 << 6) && PeriodDaysText(days) == L"mon,sun");
    CHECK(!ParsePeriodDays(L"mon,mon", &days) && !ParsePeriodDays(L"monday", &days) && !ParsePeriodDays(L"", &days));
    std::vector<std::wstring> problems;
    const Settings s = ParseSettings(L"theme = default\r\n"
                                     L"rotation_period.1.time = 18:00-06:00\r\n"
                                     L"rotation_period.1.minutes = 4\r\n"         // too short: kept at its default
                                     L"rotation_period.1.colour = red\r\n"        // no such field
                                     L"rotation_period.0.time = 08:00-09:00\r\n"  // numbers start at 1
                                     L"rotation_period.25.time = 08:00-09:00\r\n" // too many
                                     L"rotation_period.3.themes = " + kA + L"\r\n", // no time: left out
                                     &problems);
    CHECK(s.rotationPeriods.size() == 1 && s.rotationPeriods[0].start == 1080 && s.rotationPeriods[0].minutes == kRotationMinutes &&
          s.rotationPeriods[0].trigger == RotationTrigger::Start && s.rotationPeriods[0].days == kEveryDay);
    CHECK(problems.size() == 5);
}

TEST(RotationPeriodsFollowTheLocalWeekday) {
    for (int i = 0; i < 7; ++i) {
        // Windows agrees on the day: Sunday is its 0.
        SYSTEMTIME st{};
        const uint64_t noon = Local(kMon + i, 12);
        const FILETIME ft{(DWORD)noon, (DWORD)(noon >> 32)};
        CHECK(FileTimeToSystemTime(&ft, &st) && st.wDayOfWeek == (i + 1) % 7);
        Settings s = Rotating({kA});
        s.rotationPeriods = {Period(L"10:00-14:00", {kB}, (uint8_t)(1 << i))};
        for (int j = 0; j < 7; ++j) CHECK((rotation::InForce(s, Local(kMon + j, 12)) == 1) == (i == j));
    }
}

TEST(RotationPeriodsHoldTheirTimes) {
    Settings s = Rotating({kA});
    // Begun on a Friday evening, it runs into Saturday morning.
    s.rotationPeriods = {Period(L"22:00-06:00", {kB}, 1 << 4)};
    CHECK(rotation::InForce(s, Local(kFri, 21, 59)) == 0 && rotation::InForce(s, Local(kFri, 22)) == 1);
    CHECK(rotation::InForce(s, Local(kSat, 5, 59)) == 1 && rotation::InForce(s, Local(kSat, 6)) == 0);
    CHECK(rotation::InForce(s, Local(kSat, 23)) == 0);
    // A start and end alike: a whole day.
    s.rotationPeriods = {Period(L"06:00-06:00", {kB}, 1)};
    CHECK(rotation::InForce(s, Local(kMon, 6)) == 1 && rotation::InForce(s, Local(kMon + 1, 5, 59)) == 1 &&
          rotation::InForce(s, Local(kMon + 1, 6)) == 0 && rotation::InForce(s, Local(kMon, 5, 59)) == 0);
    // Overlapping, the first listed holds.
    s.rotationPeriods = {Period(L"12:00-13:00", {kB}), Period(L"08:00-20:00", {kC})};
    CHECK(rotation::InForce(s, Local(kFri, 12, 30)) == 1 && rotation::InForce(s, Local(kFri, 13, 30)) == 2);
    std::swap(s.rotationPeriods[0], s.rotationPeriods[1]);
    CHECK(rotation::InForce(s, Local(kFri, 12, 30)) == 1);
    // A period with no themes yet holds no time.
    s.rotationPeriods[0].themes.clear();
    CHECK(rotation::InForce(s, Local(kFri, 9)) == 0 && rotation::InForce(s, Local(kFri, 12, 30)) == 2);
}

TEST(RotationKnowsWhenListsComeIntoForce) {
    Settings s = Rotating({kA});
    s.rotationPeriods = {Period(L"08:00-20:00", {kB})};
    CHECK(rotation::OpenedAt(s, Local(kFri, 12, 30)) == Local(kFri, 8));
    CHECK(rotation::OpenedAt(s, Local(kFri, 21)) == Local(kFri, 20));
    CHECK(rotation::OpenedAt(s, Local(kSat, 7)) == Local(kFri, 20));
    size_t list = 99;
    CHECK(rotation::NextChange(s, Local(kFri, 7), &list) == Local(kFri, 8) && list == 1);
    CHECK(rotation::NextChange(s, Local(kFri, 9), &list) == Local(kFri, 20) && list == 0);
    // Day and night with nothing between: the night's end is the next change.
    s.rotationPeriods = {Period(L"06:00-18:00", {kA}), Period(L"18:00-06:00", {kB})};
    CHECK(rotation::NextChange(s, Local(kFri, 19), &list) == Local(kSat, 6) && list == 1);
    // A whole day every day: each new round is a change.
    s.rotationPeriods = {Period(L"06:00-06:00", {kB})};
    CHECK(rotation::NextChange(s, Local(kFri, 10), &list) == Local(kSat, 6) && list == 1);
    // Without periods nothing changes.
    s.rotationPeriods.clear();
    CHECK(rotation::NextChange(s, Local(kFri, 10), &list) == 0 && rotation::OpenedAt(s, Local(kFri, 10)) == 0);
}

TEST(RotationSwitchesWithThePeriods) {
    // Day and night, a theme each; nothing else in the rotation.
    Settings s = Rotating({});
    s.theme = kA;
    s.rotationPeriods = {Period(L"06:00-18:00", {kA}), Period(L"18:00-06:00", {kB})};
    const rotation::Lists lists = All(s);
    rotation::State st;
    bool moved = false;
    CHECK(rotation::Advance(s, lists, At(Local(kFri, 10)), &st, &moved, First) && !moved);
    CHECK(st.period == 1 && rotation::Shown(s, st) == kA);
    CHECK(!rotation::Advance(s, lists, At(Local(kFri, 17, 59)), &st, &moved, First));
    CHECK(rotation::Advance(s, lists, At(Local(kFri, 18)), &st, &moved, First) && moved);
    CHECK(st.period == 2 && rotation::Shown(s, st) == kB);
    CHECK(!rotation::Advance(s, lists, At(Local(kSat, 5)), &st, &moved, First));
    CHECK(rotation::Advance(s, lists, At(Local(kSat, 6, 1)), &st, &moved, First) && moved && rotation::Shown(s, st) == kA);
    // The rest of the time, with an empty main list, shows the theme chosen by hand.
    s.rotationPeriods[1] = Period(L"18:00-22:00", {kB});
    s.theme = kC;
    st.chosen = kC;
    CHECK(rotation::Advance(s, All(s), At(Local(kSat, 23)), &st, &moved, First) && st.period == 0 && st.current.empty());
    CHECK(rotation::Shown(s, st) == kC);
}

TEST(RotationPeriodsSwitchedOffAreKeptAndHoldNoTime) {
    Settings s = Rotating({kA, kB});
    s.rotationPeriods = {Period(L"08:00-20:00", {kC})};
    CHECK(s.rotationPeriodsOn && ParseSettings(L"theme = default\r\n").rotationPeriodsOn);
    s.rotationPeriodsOn = false;
    const std::wstring text = SerializeSettings(s);
    CHECK(text.find(L"rotation_periods = false\r\n") != std::wstring::npos);
    std::vector<std::wstring> problems;
    const Settings t = ParseSettings(text, &problems);
    CHECK(problems.empty() && !t.rotationPeriodsOn && t.rotationPeriods == s.rotationPeriods);
    // Off, the main list holds all day and nothing changes.
    size_t list = 99;
    CHECK(rotation::InForce(s, Local(kFri, 12)) == 0 && rotation::OpenedAt(s, Local(kFri, 21)) == 0 &&
          rotation::NextChange(s, Local(kFri, 7), &list) == 0);
    // A theme only a period names is not in the rotation while they are off.
    CHECK(rotation::Holds(s, kA) && !rotation::Holds(s, kC));
    // The periods leave the rotation with nothing to move through when the main list has one theme.
    CHECK(rotation::Moves(s));
    s.rotationThemes = {kA};
    CHECK(!rotation::Moves(s));
    s.rotationPeriodsOn = true;
    CHECK(rotation::Moves(s) && rotation::Holds(s, kC));
    // Switched off while a period holds: its theme is no longer shown, and the main list takes over at
    // the next look.
    s.rotationThemes = {kA, kB};
    rotation::State st;
    bool moved = false;
    CHECK(rotation::Advance(s, All(s), At(Local(kFri, 12)), &st, &moved, First) && st.period == 1 && rotation::Shown(s, st) == kC);
    s.rotationPeriodsOn = false;
    CHECK(rotation::Shown(s, st) == kA);
    CHECK(rotation::Advance(s, All(s), At(Local(kFri, 12, 1)), &st, &moved, First) && st.period == 0 && st.current == kA);
}

TEST(RotationPeriodShowsItsNextThemeEachTimeItComesRound) {
    Settings s = Rotating({});
    s.theme = kA;
    s.rotationPeriods = {Period(L"06:00-18:00", {kA}), Period(L"18:00-06:00", {kB, kC, kD})};
    const rotation::Lists lists = All(s);
    rotation::State st;
    bool moved = false;
    rotation::Advance(s, lists, At(Local(kFri, 19)), &st, &moved, First);
    CHECK(st.current == kB);
    // It moves on only as the period begins.
    CHECK(!rotation::Advance(s, lists, At(Local(kFri, 23)), &st, &moved, First));
    CHECK(rotation::Upcoming(s, lists, st).empty() && rotation::NextAt(s, st) == 0);
    rotation::Advance(s, lists, At(Local(kSat, 7)), &st, &moved, First);
    CHECK(st.current == kA && st.marks[2].last == kB);
    CHECK(rotation::NextIn(s, lists, st, 2) == kC);
    rotation::Advance(s, lists, At(Local(kSat, 19)), &st, &moved, First);
    CHECK(st.current == kC);
    // Not looked at all day: the night's new round is still the next theme.
    rotation::Advance(s, lists, At(Local(kSun, 19)), &st, &moved, First);
    CHECK(st.current == kD);
    rotation::Advance(s, lists, At(Local(kSun + 1, 19)), &st, &moved, First);
    CHECK(st.current == kB);
    // What is remembered survives the file.
    rotation::State back;
    CHECK(rotation::Parse(rotation::Serialize(st), &back) && back.period == st.period && back.marks == st.marks);
}

TEST(RotationPeriodShuffleShowsEachThemeOnceARound) {
    Settings s = Rotating({});
    s.theme = kA;
    s.rotationPeriods = {Period(L"06:00-18:00", {kA}), Period(L"18:00-06:00", {kB, kC, kD})};
    s.rotationPeriods[1].order = RotationOrder::Shuffle;
    const rotation::Lists lists = All(s);
    rotation::State st;
    bool moved = false;
    std::set<std::wstring> nights;
    for (int d = 0; d < 3; ++d) {
        rotation::Advance(s, lists, At(Local(kMon + d, 10)), &st, &moved, First);
        CHECK(st.current == kA);
        rotation::Advance(s, lists, At(Local(kMon + d, 19)), &st, &moved, First);
        nights.insert(st.current);
    }
    CHECK(nights == (std::set<std::wstring>{kB, kC, kD}));
}

TEST(RotationPeriodMovesWithinItself) {
    Settings s = Rotating({kA});
    s.rotationPeriods = {Period(L"18:00-06:00", {kB, kC}, kEveryDay, RotationTrigger::Interval)};
    s.rotationPeriods[0].minutes = 30;
    const rotation::Lists lists = All(s);
    rotation::State st;
    bool moved = false;
    rotation::Advance(s, lists, At(Local(kFri, 17)), &st, &moved, First);
    CHECK(st.current == kA);
    // The main list's own interval does not hold the period back, nor does the period use it.
    rotation::Advance(s, lists, At(Local(kFri, 18)), &st, &moved, First);
    CHECK(st.current == kB && rotation::NextAt(s, st) == Local(kFri, 18, 30));
    CHECK(!rotation::Advance(s, lists, At(Local(kFri, 18, 29)), &st, &moved, First));
    rotation::Advance(s, lists, At(Local(kFri, 18, 30)), &st, &moved, First);
    CHECK(st.current == kC && rotation::Upcoming(s, lists, st) == (std::vector<std::wstring>{kB}));
}

TEST(RotationHandChosenThemeHoldsUntilTheNextMove) {
    Settings s = Rotating({});
    s.theme = kA;
    s.rotationPeriods = {Period(L"06:00-18:00", {kA}), Period(L"18:00-06:00", {kC, kB})};
    const rotation::Lists lists = All(s);
    rotation::State st;
    bool moved = false;
    rotation::Advance(s, lists, At(Local(kFri, 10)), &st, &moved, First);
    // Another period's theme, chosen by hand in the day: shown at once and kept until the night.
    s.theme = kB;
    CHECK(rotation::Shown(s, st) == kB);
    CHECK(rotation::Advance(s, lists, At(Local(kFri, 10, 1)), &st, &moved, First) && !moved && st.current == kB);
    CHECK(!rotation::Advance(s, lists, At(Local(kFri, 17)), &st, &moved, First));
    CHECK(rotation::Advance(s, lists, At(Local(kFri, 18)), &st, &moved, First) && moved && st.current == kC);
    CHECK(rotation::Advance(s, lists, At(Local(kSat, 6)), &st, &moved, First) && st.current == kA);
    // A theme in no list is taken back at the next look: whoever chooses one turns the rotation off.
    s.theme = kD;
    CHECK(rotation::Advance(s, lists, At(Local(kSat, 7)), &st, &moved, First) && moved && rotation::Shown(s, st) == kA);
    CHECK(rotation::Holds(s, kB) && !rotation::Holds(s, kD));
}

TEST(RotationStartsFromTheThemeInUseWhenTurnedOnAgain) {
    Settings s = Rotating({kA, kB, kC});
    const rotation::Lists lists = All(s);
    rotation::State st;
    bool moved = false;
    rotation::Advance(s, lists, At(kT0), &st, &moved, First);
    CHECK(st.current == kA);
    // Off; a theme of the list chosen meanwhile; on again.
    s.rotation = false;
    CHECK(rotation::Pause(&st) && !rotation::Pause(&st) && st.period == -1);
    s.theme = kC;
    s.rotation = true;
    CHECK(rotation::Advance(s, lists, At(kT0 + kMinute), &st, &moved, First) && st.current == kC && st.period == 0);
    // Off at night, on again in the day: the day's list takes over at once.
    s.rotationPeriods = {Period(L"18:00-06:00", {kD})};
    rotation::Advance(s, All(s), At(Local(kFri, 19)), &st, &moved, First);
    CHECK(st.current == kD);
    rotation::Pause(&st);
    s.theme = kD;  // what the settings app keeps when the rotation is turned off
    rotation::Advance(s, All(s), At(Local(kSat, 10)), &st, &moved, First);
    CHECK(st.period == 0 && st.current == kA);
}

TEST(RotationFromBeforePeriodsGoesOnWithoutMoving) {
    Settings s = Rotating({kA, kB});
    rotation::State st;
    CHECK(rotation::Parse("format=1\nthemes=" + ToUtf8(kA) + "," + ToUtf8(kB) + "\ncurrent=" + ToUtf8(kB) + "\nchosen=" +
                              ToUtf8(kA) + "\nsince=" + std::to_string(kT0) + "\n",
                          &st));
    CHECK(st.period == -1);
    bool moved = false;
    CHECK(rotation::Advance(s, All(s), At(kT0 + kMinute), &st, &moved, First) && !moved);
    CHECK(st.current == kB && st.since == kT0 && st.period == 0);
}

TEST(RotationPeriodsGoByTheLocalClock) {
    Settings s = Rotating({kA});
    s.rotationPeriods = {Period(L"18:00-06:00", {kB})};
    // Eight hours ahead of UTC: 19:00 here is 11:00 in UTC.
    constexpr uint64_t kEight = 8 * 60 * kMinute;
    const rotation::Clock evening{Local(kFri, 19) - kEight, Local(kFri, 19)};
    rotation::State st;
    bool moved = false;
    rotation::Advance(s, All(s), {Local(kFri, 17) - kEight, Local(kFri, 17)}, &st, &moved, First);
    CHECK(st.current == kA);
    CHECK(rotation::Advance(s, All(s), evening, &st, &moved, First) && moved && st.current == kB && st.since == evening.utc);
    CHECK(!rotation::Advance(s, All(s), {evening.utc + kMinute, evening.local + kMinute}, &st, &moved, First));
}

TEST(RotationTurnsOnlyWithThePeriodsWhileLocked) {
    // Days 18:00 to 06:00: B, then C. The rest of the time: A, D, moving on every 10 minutes.
    Settings s = Rotating({kA, kD});
    s.rotationPeriodsOn = true;
    RotationPeriod night;
    night.start = 18 * 60;
    night.end = 6 * 60;
    night.days = 0x7f;
    night.themes = {kB, kC};
    night.trigger = RotationTrigger::Lock;
    s.rotationPeriods = {night};
    const rotation::Lists lists = {{kA, kD}, {kB, kC}};
    constexpr uint64_t kDay = 24 * 60 * kMinute;
    const uint64_t day = kT0 / kDay * kDay;
    const auto at = [&](int hour, int minute) { return At(day + (uint64_t)(hour * 60 + minute) * kMinute); };
    bool moved = false;

    // Nothing before a desktop has looked.
    rotation::State state;
    CHECK(!rotation::TurnPeriod(s, lists, at(18, 30), &state, &moved, First) && !moved && state.period < 0);

    CHECK(rotation::Advance(s, lists, at(17, 0), &state, &moved, First));
    CHECK(state.current == kA);
    // The main list's interval is long over, but only a period moves it on now.
    CHECK(!rotation::TurnPeriod(s, lists, at(17, 59), &state, &moved, First) && !moved && state.current == kA);
    CHECK(rotation::TurnPeriod(s, lists, at(18, 0), &state, &moved, First) && moved);
    CHECK(rotation::Shown(s, state) == kB && state.period == 1);
    // Once: the same period goes on, past midnight too.
    CHECK(!rotation::TurnPeriod(s, lists, at(18, 0), &state, &moved, First) && !moved);
    CHECK(!rotation::TurnPeriod(s, lists, at(24 + 5, 59), &state, &moved, First) && state.current == kB);
    // It has been on a logon screen: a list that moves after each moves on at the desktop.
    rotation::State unlocked = state;
    CHECK(rotation::Advance(s, lists, at(23, 0), &unlocked, &moved, First) && moved && unlocked.current == kC);
    // The period ends: the main list goes on from the theme it showed last.
    CHECK(rotation::TurnPeriod(s, lists, at(24 + 6, 0), &state, &moved, First) && moved);
    CHECK(rotation::Shown(s, state) == kD && state.period == 0);
    // Straight into the next evening's round, and through a whole one nobody looked at.
    CHECK(rotation::TurnPeriod(s, lists, at(24 + 18, 1), &state, &moved, First) && state.current == kC);
    CHECK(rotation::TurnPeriod(s, lists, at(3 * 24 + 19, 0), &state, &moved, First) && state.current == kB);

    // The state written while locked reads back.
    rotation::State read;
    CHECK(rotation::Parse(rotation::Serialize(state), &read, nullptr) && read.current == kB && read.screen == state.screen);
}

TEST(RotationTurnWhileLockedLeavesTheHandAndTheSwitchesAlone) {
    Settings s = Rotating({kA});
    s.rotationPeriodsOn = true;
    RotationPeriod night;
    night.start = 18 * 60;
    night.end = 6 * 60;
    night.days = 0x7f;
    night.themes = {kB};
    s.rotationPeriods = {night};
    const rotation::Lists lists = {{kA}, {kB}};
    constexpr uint64_t kDay = 24 * 60 * kMinute;
    const uint64_t day = kT0 / kDay * kDay;
    const auto at = [&](int hour) { return At(day + (uint64_t)hour * 60 * kMinute); };
    bool moved = false;
    rotation::State start;
    CHECK(rotation::Advance(s, lists, at(17), &start, &moved, First));

    // Chosen by hand and locked before a desktop's look took it in: it stays.
    Settings chosen = s;
    chosen.theme = kC;
    ++chosen.themeChosen;
    rotation::State state = start;
    CHECK(!rotation::TurnPeriod(chosen, lists, at(18), &state, &moved, First) && rotation::Shown(chosen, state) == kC);

    // The rotation off, or the periods.
    Settings off = s;
    off.rotation = false;
    CHECK(!rotation::TurnPeriod(off, lists, at(18), &state, &moved, First));
    off = s;
    off.rotationPeriodsOn = false;
    CHECK(!rotation::TurnPeriod(off, lists, at(18), &state, &moved, First));

    // Both lists show the same theme: the period is noted, and nothing is to be seen.
    const rotation::Lists same = {{kA}, {kA}};
    Settings alike = s;
    alike.rotationPeriods[0].themes = {kA};
    state = start;
    CHECK(rotation::TurnPeriod(alike, same, at(18), &state, &moved, First) && !moved && state.period == 1);

    // No theme of the period is installed: the one chosen by hand shows, as from a desktop.
    const rotation::Lists gone = {{kA}, {}};
    state = start;
    CHECK(rotation::TurnPeriod(s, gone, at(18), &state, &moved, First) && rotation::Shown(s, state) == s.theme);
    // None at all is: nothing moves.
    const rotation::Lists none = {{}, {}};
    state = start;
    CHECK(!rotation::TurnPeriod(s, none, at(18), &state, &moved, First));

    // The clock was set back behind when the theme came up.
    state = start;
    state.since = at(40).utc;
    CHECK(rotation::TurnPeriod(s, lists, at(18), &state, &moved, First) && moved && state.since == at(18).utc);
}

TEST(RotationStateWithPeriodsIsChecked) {
    rotation::State st;
    CHECK(!rotation::Parse("format=1\nperiod=25\n", &st));
    CHECK(!rotation::Parse("format=1\nlast.x=" + ToUtf8(kA) + "\n", &st));
    CHECK(!rotation::Parse("format=1\nbag.1=" + ToUtf8(kA) + "," + ToUtf8(kA) + "\n", &st));
    CHECK(rotation::Parse("format=1\nperiod=3\nlast.0=" + ToUtf8(kA) + "\nbag.2=" + ToUtf8(kB) + "\n", &st));
    CHECK(st.period == 3 && st.marks[0].last == kA && st.marks[2].bag == (std::vector<std::wstring>{kB}));
}

TEST(SignInHandOffIsCheckedAndNamedByKey) {
    const std::wstring key = L"2|0000000000000001|fill|0,0,1920,1080|1920x1080";
    const std::wstring image = signin::ImageFor(key);
    CHECK(image == signin::ImageFor(key) && image != signin::ImageFor(key + L"|blur 1"));
    CHECK(image.size() == signin::Dir().size() + 1 + 20 && image.compare(0, signin::Dir().size(), signin::Dir()) == 0);
    signin::Want w{key, kA, image}, back;
    const std::string text = signin::Serialize(w);
    CHECK(text.find("\\") == std::string::npos);  // the file name only
    CHECK(signin::Parse(text, &back) && back.key == key && back.theme == kA && back.image == image);
    // Refused: a path, a name of another shape, a missing key, an unknown key.
    CHECK(!signin::Parse("format=1\nkey=k\nimage=..\\x.png\n", &back));
    CHECK(!signin::Parse("format=1\nkey=k\nimage=0123456789ABCDEF.png\n", &back));
    CHECK(!signin::Parse("format=1\nimage=0123456789abcdef.png\n", &back));
    CHECK(!signin::Parse("format=1\nkey=k\nimage=0123456789abcdef.png\nurl=x\n", &back));
    CHECK(signin::Parse("format=1\nkey=k\nimage=0123456789abcdef.png\n", &back) && back.theme.empty());
}

TEST(LockScreenRestoreScriptIsAPlainFileThatGoesFirst) {
    // The script every account still holding one of AnimeLogon's pictures runs once at sign-in.
    const std::string script = lockrestore::Script();
    bool ascii = true;
    for (unsigned char c : script) ascii = ascii && (c == '\n' || (c >= 0x20 && c < 0x7F));
    CHECK(ascii);
    CHECK(script.find("SetImageFileAsync") != std::string::npos);
    CHECK(script.find("HKLM:\\SOFTWARE\\AnimeLogon") != std::string::npos);  // left alone when installed again
    // A script file taking -Purge: nothing but comments before its param block, which PowerShell requires first.
    const size_t param = script.find("param([switch] $Purge)\n");
    CHECK(param != std::string::npos);
    for (size_t at = 0; at < param; at = script.find('\n', at) + 1) CHECK(script[at] == '#');
    CHECK(script.find(lockrestore::RemoveEntryFunction()) == param + std::strlen("param([switch] $Purge)\n"));
    // Nothing is read from the registry to run: no copy of it is kept anywhere but the file.
    CHECK(script.find("RestoreStep") == std::string::npos && script.find("iex") == std::string::npos &&
          script.find("Invoke-Expression") == std::string::npos);
    // The file goes before anything else it does.
    const size_t own = script.find("Remove-Entry $PSCommandPath");
    CHECK(own != std::string::npos && own < script.find("$record ="));
    // With -Purge it also takes AnimeLogon's sandboxes, settings and folder out of the account, and
    // only while AnimeLogon is not installed again.
    CHECK(script.find("DeleteAppContainerProfile") != std::string::npos);
    CHECK(script.find("-like 'animelogon.*'") != std::string::npos);
    CHECK(script.find("if ($Purge -and -not $installed)") != std::string::npos);
    // The folder is the one the file was in, deleted by Remove-Entry, which never follows a link.
    CHECK(script.find("$dir = Split-Path -Parent $PSCommandPath") != std::string::npos);
    CHECK(script.find("Remove-Entry $dir") != std::string::npos && script.find("Remove-Item -LiteralPath $dir") == std::string::npos);
    // The folder and the copy to keep are compared spelled out in full, whatever spelling each came in.
    CHECK(script.find("$dir = (Get-Item -LiteralPath (Split-Path -Parent $PSCommandPath) -Force).FullName") != std::string::npos);
    CHECK(script.find("$kept = $k.FullName") != std::string::npos);
    // The RunOnce command: the same as up to version 1.4.0.
    const std::wstring path = L"C:\\Users\\someone\\AppData\\Local\\AnimeLogon\\restore-lock-screen.ps1";
    wchar_t system[MAX_PATH] = {};
    GetSystemDirectoryW(system, MAX_PATH);
    const std::wstring command = L"\"" + std::wstring(system) +
                                 L"\\WindowsPowerShell\\v1.0\\powershell.exe\" -NoProfile -NonInteractive -WindowStyle Hidden "
                                 L"-ExecutionPolicy Bypass -File \"" + path + L"\"";
    CHECK(lockrestore::CommandFor(path) == command);
    CHECK(lockrestore::CommandFor(path, true) == command + L" -Purge");
    CHECK(command.size() < 260);  // what RunOnce takes
}

namespace {

bool PutSmall(const std::wstring &path, const char *text) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD wrote = 0;
    const bool ok = WriteFile(h, text, (DWORD)strlen(text), &wrote, nullptr) != FALSE;
    CloseHandle(h);
    return ok;
}

// Runs `script` in Windows PowerShell as this account (-EncodedCommand: nothing to quote); its exit code.
DWORD RunPowerShell(const std::wstring &script) {
    std::vector<BYTE> bytes(reinterpret_cast<const BYTE *>(script.data()), reinterpret_cast<const BYTE *>(script.data() + script.size()));
    DWORD size = 0;
    CryptBinaryToStringW(bytes.data(), (DWORD)bytes.size(), CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, nullptr, &size);
    std::wstring encoded(size, L'\0');
    if (!size || !CryptBinaryToStringW(bytes.data(), (DWORD)bytes.size(), CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, encoded.data(), &size))
        return (DWORD)-1;
    encoded.resize(size);
    wchar_t system[MAX_PATH] = {};
    GetSystemDirectoryW(system, MAX_PATH);
    std::wstring line = L"\"" + std::wstring(system) + L"\\WindowsPowerShell\\v1.0\\powershell.exe\" -NoProfile -NonInteractive -EncodedCommand " + encoded;
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, line.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) return (DWORD)-1;
    DWORD code = (DWORD)-1;
    if (WaitForSingleObject(pi.hProcess, 120000) == WAIT_OBJECT_0) GetExitCodeProcess(pi.hProcess, &code);
    else TerminateProcess(pi.hProcess, 1);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return code;
}

std::string Text(const std::wstring &file) {
    std::vector<uint8_t> bytes;
    return secure::ReadFileBytes(file, &bytes, 1 << 20) ? std::string(bytes.begin(), bytes.end()) : std::string("[unreadable]");
}

bool Missing(const std::wstring &path) { return GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES; }

// The names in `dir`, but "." and "..".
std::set<std::wstring> Names(const std::wstring &dir) {
    std::set<std::wstring> names;
    WIN32_FIND_DATAW f;
    HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &f);
    if (h == INVALID_HANDLE_VALUE) return names;
    do {
        if (wcscmp(f.cFileName, L".") && wcscmp(f.cFileName, L"..")) names.insert(f.cFileName);
    } while (FindNextFileW(h, &f));
    FindClose(h);
    return names;
}

DWORD LinkCount(const std::wstring &file) {
    HANDLE h = CreateFileW(file.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                           FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    BY_HANDLE_FILE_INFORMATION fi{};
    const bool ok = h != INVALID_HANDLE_VALUE && GetFileInformationByHandle(h, &fi);
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    return ok ? fi.nNumberOfLinks : 0;
}

}  // namespace

// How the one-time step deletes an account's folder at its next sign-in, run here on a scratch folder
// as this account, in full language mode and in the constrained language mode WDAC or AppLocker script
// rules put it in: links in it -- and the folder itself, when it is one -- go as links, and what they
// lead to stays; read-only files and nested folders go; a copy the record still names is kept, with
// the folder it is in. The constrained run proves it is constrained: a .NET call there must fail.
// Each runs twice: under a folder named in full, and under the same folder by its short (8.3) name,
// which PowerShell spells out in full in what it lists (%TEMP% on GitHub's runners is RUNNER~1).
TEST(TheRestoreStepDeletesAFolderWithoutFollowingLinks) {
    wchar_t temp[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, temp);
    const std::wstring root = std::wstring(temp) + L"restore step with a long name " + std::to_wstring(GetCurrentProcessId());
    CHECK(paths::CreateDirectories(root));
    wchar_t shortRoot[MAX_PATH] = {};
    const DWORD shortLength = GetShortPathNameW(root.c_str(), shortRoot, MAX_PATH);
    const bool hasShort = shortLength && shortLength < MAX_PATH && root != shortRoot;
    if (!hasShort) std::printf("  (no short name for %ls here: only the full spelling is tried)\n", root.c_str());
    for (const std::wstring &base : hasShort ? std::vector<std::wstring>{root, shortRoot} : std::vector<std::wstring>{root})
    for (const wchar_t *mode : {L"FullLanguage", L"ConstrainedLanguage"}) {
        const std::wstring box = base + L"\\box";
        const std::wstring folder = box + L"\\AnimeLogon", outside = box + L"\\outside", canary = outside + L"\\canary.txt";
        CHECK(paths::CreateDirectories(folder + L"\\backends\\deep") && paths::CreateDirectories(outside + L"\\inner"));
        CHECK(PutSmall(canary, "still here") && PutSmall(outside + L"\\inner\\deep.txt", "deep"));
        CHECK(PutSmall(folder + L"\\agent.log", "log") && PutSmall(folder + L"\\backends\\deep\\b.log", "b"));
        CHECK(PutSmall(folder + L"\\greeting.txt", "g"));
        SetFileAttributesW((folder + L"\\greeting.txt").c_str(), FILE_ATTRIBUTE_READONLY);
        CHECK(MakeJunction(folder + L"\\junction", outside) && MakeJunction(folder + L"\\backends\\deep\\junction", outside));
        // A name cmd would read as syntax, were the path given to it as such.
        CHECK(MakeJunction(folder + L"\\odd & %USERNAME% name", outside));
        CHECK(CreateHardLinkW((folder + L"\\second-name").c_str(), canary.c_str(), nullptr));
        const bool fileLink =
            CreateSymbolicLinkW((folder + L"\\file-link").c_str(), canary.c_str(), SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE) != 0;
        const bool dirLink = CreateSymbolicLinkW((folder + L"\\dir-link").c_str(), outside.c_str(),
                                                 SYMBOLIC_LINK_FLAG_DIRECTORY | SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE) != 0;
        // A second account folder that is a junction itself; a third with a copy still to be kept.
        const std::wstring linked = box + L"\\linked", keeping = box + L"\\keeping", kept = keeping + L"\\lock-screen-original.jpg";
        CHECK(MakeJunction(linked, outside));
        CHECK(paths::CreateDirectories(keeping + L"\\logs") && PutSmall(kept, "jpg") && PutSmall(keeping + L"\\logs\\x.log", "x"));
        CHECK(MakeJunction(keeping + L"\\junction", outside));
        std::wstring script = std::wstring(mode) == L"FullLanguage" ? L""
                                                                    : L"$ExecutionContext.SessionState.LanguageMode = 'ConstrainedLanguage'\n"
                                                                      L"try { [IO.File]::Exists('x') | Out-Null; exit 4 } catch {}\n";
        script += L"if ($ExecutionContext.SessionState.LanguageMode -ne '" + std::wstring(mode) + L"') { exit 3 }\n";
        script += FromUtf8(lockrestore::RemoveEntryFunction()) + L"Remove-Entry '" + folder + L"'\nRemove-Entry '" + linked +
                  L"'\nRemove-Entry '" + keeping + L"' '" + kept + L"'\nexit 0\n";
        CHECK(box.find(L'\'') == std::wstring::npos);
        CHECK(RunPowerShell(script) == 0);
        CHECK(GetFileAttributesW(folder.c_str()) == INVALID_FILE_ATTRIBUTES);
        CHECK(GetFileAttributesW(linked.c_str()) == INVALID_FILE_ATTRIBUTES);
        CHECK(Names(keeping) == std::set<std::wstring>{L"lock-screen-original.jpg"});
        std::vector<uint8_t> bytes;
        CHECK(secure::ReadFileBytes(canary, &bytes, 64) && std::string(bytes.begin(), bytes.end()) == "still here");
        CHECK(LinkCount(canary) == 1);
        CHECK(GetFileAttributesW((outside + L"\\inner\\deep.txt").c_str()) != INVALID_FILE_ATTRIBUTES);
        if (!fileLink || !dirLink) std::printf("  (%ls: symbolic links not made here: the junctions stood in)\n", mode);
        CHECK(secure::RemoveTree(box) == ERROR_SUCCESS);
    }
    CHECK(secure::RemoveTree(root) == ERROR_SUCCESS);
}

namespace {

// A scratch profile folder for PlaceStep: <box>\profile\AppData\Local, and <box>\outside with a canary in
// it, which no link may lead the script into.
struct ScratchProfile {
    std::wstring box, profile, local, folder, script, outside, canary;
    ScratchProfile() {
        wchar_t temp[MAX_PATH] = {};
        GetTempPathW(MAX_PATH, temp);
        box = std::wstring(temp) + L"place-step-" + std::to_wstring(GetCurrentProcessId());
        secure::RemoveTree(box);
        profile = box + L"\\profile";
        local = profile + L"\\AppData\\Local";
        folder = local + L"\\AnimeLogon";
        script = folder + L"\\" + lockrestore::kScriptName;
        outside = box + L"\\outside";
        canary = outside + L"\\canary.txt";
        paths::CreateDirectories(local);
        paths::CreateDirectories(outside);
        PutSmall(canary, "still here");
    }
    ~ScratchProfile() { secure::RemoveTree(box); }
};

// The owner of `path` (not followed if it is a link) and its DACL, as SDDL; whether every entry of the
// DACL was inherited from the folder above (and the DACL is not protected from that).
std::wstring SecurityText(const std::wstring &path, bool *inherited) {
    HANDLE h = CreateFileW(path.c_str(), READ_CONTROL, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                           FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    *inherited = false;
    if (h == INVALID_HANDLE_VALUE) return L"?";
    PSECURITY_DESCRIPTOR sd = nullptr;
    PACL dacl = nullptr;
    std::wstring out = L"?";
    if (GetSecurityInfo(h, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION, nullptr, nullptr, &dacl, nullptr, &sd) ==
        ERROR_SUCCESS) {
        wchar_t *text = nullptr;
        if (ConvertSecurityDescriptorToStringSecurityDescriptorW(sd, SDDL_REVISION_1, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
                                                                 &text, nullptr) && text) {
            out = text;
            LocalFree(text);
        }
        SECURITY_DESCRIPTOR_CONTROL control = 0;
        DWORD revision = 0;
        ACL_SIZE_INFORMATION info{};
        *inherited = dacl && GetSecurityDescriptorControl(sd, &control, &revision) && !(control & SE_DACL_PROTECTED) &&
                     GetAclInformation(dacl, &info, sizeof(info), AclSizeInformation) && info.AceCount > 0;
        for (DWORD i = 0; *inherited && i < info.AceCount; ++i) {
            ACE_HEADER *ace = nullptr;
            *inherited = GetAce(dacl, i, reinterpret_cast<void **>(&ace)) && (ace->AceFlags & INHERITED_ACE);
        }
        LocalFree(sd);
    }
    CloseHandle(h);
    return out;
}

// The owner this process gives what it makes, as "O:<sid>".
std::wstring DefaultOwnerText() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return L"?";
    std::vector<uint8_t> buffer(256);
    DWORD size = 0;
    std::wstring out = L"?";
    wchar_t *text = nullptr;
    if (GetTokenInformation(token, TokenOwner, buffer.data(), (DWORD)buffer.size(), &size) &&
        ConvertSidToStringSidW(reinterpret_cast<TOKEN_OWNER *>(buffer.data())->Owner, &text) && text) {
        out = L"O:" + std::wstring(text);
        LocalFree(text);
    }
    CloseHandle(token);
    return out;
}

// SDDL writes well-known SIDs by their letters.
bool OwnedAs(const std::wstring &sddl, const std::wstring &owner) {
    if (sddl.rfind(owner, 0) == 0) return true;
    return owner == L"O:S-1-5-32-544" ? sddl.rfind(L"O:BA", 0) == 0 : owner == L"O:S-1-5-18" && sddl.rfind(L"O:SY", 0) == 0;
}

}  // namespace

// The one-time step is written as a file into the account's %LOCALAPPDATA%\AnimeLogon, made when it is
// missing, and handed to `schedule` while every folder on the way is held: none of them can be renamed
// away meanwhile. It is owned as this process makes things and takes the folder's own permissions, so
// the account can read it and delete it, and the folder, as the scripts up to version 1.4.0 let it. An earlier
// script there is replaced. A step whose RunOnce value cannot be written leaves nothing behind.
TEST(RestoreScriptIsPlacedInTheAccountsOwnFolder) {
    const ScratchProfile p;
    const std::string script = lockrestore::Script();
    int calls = 0;
    std::wstring given, why;
    bool renamed = false;
    DWORD e = lockrestore::PlaceStep(p.profile, false, [&](const std::wstring &command) {
        ++calls;
        given = command;
        // Written and there while the RunOnce value is, held so that nobody else can open it meanwhile.
        CHECK(!Missing(p.script) && Text(p.script) == "[unreadable]");
        // Held: nobody can open a folder on the way to rename it.
        for (const std::wstring &dir : {p.folder, p.local, p.profile + L"\\AppData", p.profile}) {
            renamed = renamed || MoveFileW(dir.c_str(), (dir + L".away").c_str());
            CHECK(GetLastError() == ERROR_SHARING_VIOLATION);
        }
        return (DWORD)ERROR_SUCCESS;
    }, &why);
    CHECK(e == ERROR_SUCCESS && calls == 1 && !renamed);
    CHECK(given == lockrestore::CommandFor(p.script, false));
    CHECK(Text(p.script) == script && LinkCount(p.script) == 1);
    bool inherited = false;
    const std::wstring folderSecurity = SecurityText(p.folder, &inherited);
    CHECK(OwnedAs(folderSecurity, DefaultOwnerText()) && inherited);
    const std::wstring fileSecurity = SecurityText(p.script, &inherited);
    CHECK(OwnedAs(fileSecurity, DefaultOwnerText()) && inherited);
    if (machine::IsElevated()) std::printf("  (elevated: folder made %ls, script %ls)\n", folderSecurity.c_str(), fileSecurity.c_str());

    // Again, with the purge: the earlier script goes and a new one takes its place.
    CHECK(PutSmall(p.folder + L"\\agent.log", "the account's own"));
    e = lockrestore::PlaceStep(p.profile, true, [&](const std::wstring &command) {
        given = command;
        return (DWORD)ERROR_SUCCESS;
    }, &why);
    CHECK(e == ERROR_SUCCESS && given == lockrestore::CommandFor(p.script, true) && Text(p.script) == script);

    // The RunOnce value cannot be written: the script goes, the folder that was there stays as it was.
    e = lockrestore::PlaceStep(p.profile, false, [&](const std::wstring &) { return (DWORD)ERROR_ACCESS_DENIED; }, &why);
    CHECK(e == ERROR_ACCESS_DENIED && !why.empty());
    CHECK(Missing(p.script) && Names(p.folder) == std::set<std::wstring>{L"agent.log"});

    // ... and a folder made for the script goes with it.
    CHECK(secure::RemoveTree(p.folder) == ERROR_SUCCESS);
    e = lockrestore::PlaceStep(p.profile, false, [&](const std::wstring &) {
        CHECK(!Missing(p.script));
        return (DWORD)ERROR_WRITE_FAULT;
    }, &why);
    CHECK(e == ERROR_WRITE_FAULT && Missing(p.folder) && Names(p.local).empty());
}

// A link the account made anywhere on the way -- its profile folder, AppData, Local or AnimeLogon -- or a
// file where a folder belongs, or a folder somebody holds open to rename: nothing is written, through the
// link or anywhere, and the step is not scheduled. A link or a second name where the script goes is
// deleted as it is, and the script made new: what the link led to is not written.
TEST(RestoreScriptIsNeverWrittenThroughALink) {
    const ScratchProfile p;
    const std::string script = lockrestore::Script();
    const std::set<std::wstring> outsideBefore = Names(p.outside);
    int calls = 0;
    std::wstring why;
    auto place = [&] {
        why.clear();
        return lockrestore::PlaceStep(p.profile, false, [&](const std::wstring &) {
            ++calls;
            return (DWORD)ERROR_SUCCESS;
        }, &why);
    };
    auto untouched = [&] { return Names(p.outside) == outsideBefore && Text(p.canary) == "still here" && LinkCount(p.canary) == 1; };

    // AnimeLogon is a junction.
    CHECK(MakeJunction(p.folder, p.outside));
    CHECK(place() == ERROR_REPARSE_POINT_ENCOUNTERED && calls == 0 && untouched() && why.find(p.folder) == 0);
    CHECK(!Missing(p.folder));  // the account's link is left alone
    CHECK(RemoveDirectoryW(p.folder.c_str()));
    // AnimeLogon is a file.
    CHECK(PutSmall(p.folder, "not a folder"));
    CHECK(place() == ERROR_DIRECTORY && calls == 0 && untouched() && Text(p.folder) == "not a folder");
    CHECK(DeleteFileW(p.folder.c_str()));
    // AnimeLogon is a symbolic link to a folder, where this account may make one.
    if (CreateSymbolicLinkW(p.folder.c_str(), p.outside.c_str(), SYMBOLIC_LINK_FLAG_DIRECTORY | SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE)) {
        CHECK(place() == ERROR_REPARSE_POINT_ENCOUNTERED && calls == 0 && untouched());
        CHECK(RemoveDirectoryW(p.folder.c_str()));
    }

    // Local is a junction (the real one moved aside); then AppData; then the profile folder itself.
    const std::wstring appData = p.profile + L"\\AppData";
    for (const std::wstring &dir : {p.local, appData, p.profile}) {
        CHECK(MoveFileW(dir.c_str(), (dir + L".real").c_str()) && MakeJunction(dir, p.outside));
        CHECK(place() == ERROR_REPARSE_POINT_ENCOUNTERED && calls == 0 && untouched() && why.find(dir) == 0);
        CHECK(RemoveDirectoryW(dir.c_str()) && MoveFileW((dir + L".real").c_str(), dir.c_str()));
    }
    CHECK(Missing(p.folder));  // made nowhere

    // Local held open by somebody who could rename it: it is not used.
    HANDLE renaming = CreateFileW(p.local.c_str(), DELETE | FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                  OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    CHECK(renaming != INVALID_HANDLE_VALUE);
    CHECK(place() == ERROR_SHARING_VIOLATION && calls == 0 && Missing(p.folder));
    if (renaming != INVALID_HANDLE_VALUE) CloseHandle(renaming);

    // Where the script goes: a second name of the canary, a junction, a symbolic link to the canary.
    CHECK(CreateDirectoryW(p.folder.c_str(), nullptr));
    CHECK(CreateHardLinkW(p.script.c_str(), p.canary.c_str(), nullptr) && LinkCount(p.canary) == 2);
    CHECK(place() == ERROR_SUCCESS && calls == 1 && untouched());
    CHECK(Text(p.script) == script && LinkCount(p.script) == 1);
    CHECK(DeleteFileW(p.script.c_str()) && MakeJunction(p.script, p.outside));
    CHECK(place() == ERROR_SUCCESS && calls == 2 && untouched());
    CHECK(Text(p.script) == script && !(GetFileAttributesW(p.script.c_str()) & FILE_ATTRIBUTE_REPARSE_POINT));
    CHECK(DeleteFileW(p.script.c_str()));
    int expected = 2;
    if (CreateSymbolicLinkW(p.script.c_str(), p.canary.c_str(), SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE)) {
        CHECK(place() == ERROR_SUCCESS && calls == ++expected && untouched() && Text(p.script) == script);
        CHECK(DeleteFileW(p.script.c_str()));
    } else {
        std::printf("  (symbolic links not made here: the junction and the hard link stood in)\n");
    }
    // A real folder where the script goes is the account's: left, and no step.
    CHECK(CreateDirectoryW(p.script.c_str(), nullptr) && PutSmall(p.script + L"\\inside.txt", "x"));
    CHECK(place() == ERROR_DIRECTORY_NOT_SUPPORTED && calls == expected && Text(p.script + L"\\inside.txt") == "x");
}
