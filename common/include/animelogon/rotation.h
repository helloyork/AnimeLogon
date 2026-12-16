// The logon screen moving through lists of themes. settings.ini's `rotation` keys say which themes
// and how (settings.h); rotation.ini says where it has got to.
//
// There is a list for each time period (`rotation_period.<n>`) and one for the rest of the time
// (`rotation_themes`). The list in force is the first period that holds the local time, or the main
// list when none does. Each list moves through its themes in its own way; when another list comes
// into force, or a new round of the same period begins, the logon screen goes on to that list's
// next theme -- the one after the theme it showed last time -- so a period that comes round every
// evening can show a different theme each evening. An empty list in force shows the theme last
// chosen by hand (settings.ini's `theme`).
//
// rotation.ini is written only by the overlay of the session at the console (SYSTEM). It moves on
// while that session is in use -- signed in and unlocked -- so that the new theme's sign-in picture
// is ready well before the next credential screen (signin.h). A period that begins or ends while
// the session is locked takes over there and then (TurnPeriod): somebody is signed in, whose agent
// changes the sign-in picture behind the lock screen. Nothing else moves while it is locked, and
// nothing at all while nobody is signed in: that waits for the next look from a desktop. Users may
// read the file: the settings app and the icon show which theme is up.
//
// The theme shown is the one the rotation has got to, unless a theme was chosen by hand since it
// last looked (settings.ini's `theme` differs from `chosen`): that one is shown at once. When it is
// in a list, the rotation shows it until the next move and goes on from there. Whoever chooses a
// theme that is in no list turns the rotation off in the same write, or the rotation would take the
// screen back.
//
// rotation.ini, one key=value per line, UTF-8, every key at most once:
//   format=1
//   themes=<id>,<id>,...  the list in force when it last looked, installed themes only
//   current=<id>          the theme the rotation has got to
//   chosen=<id>           settings.ini's `theme` when it last looked
//   since=<ticks>         when `current` came up, in UTC FILETIME ticks
//   screen=<ticks>        the latest logon screen (trigger = lock)
//   bag=<id>,<id>,...     order = shuffle: the themes of the list in force still to come this round
//   period=<n>            the list in force: 0 the main list, n rotation_period.<n>. Missing after
//                         the rotation was off, or before periods were known: the next look takes
//                         the theme in use when the list in force holds it.
//   last.<n>=<id>         for each list not in force: the theme it showed last
//   bag.<n>=<id>,...      for each list not in force: its shuffle's themes still to come
#pragma once

#include <windows.h>

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "animelogon/settings.h"

namespace animelogon::rotation {

constexpr uint64_t kTicksPerSecond = 10'000'000;
constexpr uint64_t kTicksPerMinute = 60 * kTicksPerSecond;
constexpr uint64_t kTicksPerDay = 1440 * kTicksPerMinute;
constexpr size_t kMaxBytes = 32 * 1024;

// Where a list not in force left off.
struct Mark {
    std::wstring last;
    std::vector<std::wstring> bag;
    bool operator==(const Mark &o) const { return last == o.last && bag == o.bag; }
    bool operator!=(const Mark &o) const { return !(*this == o); }
};

struct State {
    std::vector<std::wstring> themes;
    std::wstring current;
    std::wstring chosen;
    uint64_t choice = 0;  // settings.ini theme_chosen when `chosen` was noted
    uint64_t since = 0;
    uint64_t screen = 0;
    std::vector<std::wstring> bag;
    int period = -1;  // -1: not known
    std::map<size_t, Mark> marks;
};

// The moment, as UTC and as the wall clock of the machine's time zone, both in FILETIME ticks.
struct Clock {
    uint64_t utc = 0;
    uint64_t local = 0;
};

// The themes each list can show, in their order: [0] the main list, [n] rotation_period.<n>.
using Lists = std::vector<std::vector<std::wstring>>;

// %ProgramData%\AnimeLogon\rotation.ini
std::wstring Path();

std::string Serialize(const State &state);
bool Parse(std::string_view text, State *out, std::wstring *why = nullptr);
// Reads rotation.ini. False, leaving an empty state, when it is missing, could have been written by
// anyone but an administrator, or is malformed.
bool Load(State *out, std::wstring *why = nullptr);
// SYSTEM or elevated callers only.
DWORD Save(const State &state);

// The current time, in UTC FILETIME ticks.
uint64_t Now();
// The current time, in UTC and on the local wall clock.
Clock ClockNow();

// Which list is in force at `local`: 0 the main list, n rotation_periods[n - 1], the first period
// that holds that time. Always 0 while the periods are switched off (rotation_periods).
size_t InForce(const Settings &settings, uint64_t local);
// When the list in force at `local` came into force, in local ticks: the start of the period's round
// under way, or for the main list the end of the latest round of any period that has ended (0 when
// there are no periods, or none ended in the last week).
uint64_t OpenedAt(const Settings &settings, uint64_t local);
// The next time after `local` that another list comes into force, or a new round of the one in
// force begins, in local ticks; `list` says which list then. 0 when nothing changes in the next week.
uint64_t NextChange(const Settings &settings, uint64_t local, size_t *list);

// The theme the logon screen shows with these settings.
std::wstring Shown(const Settings &settings, const State &state);
// `settings` with `theme` set to Shown(): what the overlay draws, and what the agent and the
// settings app take as the theme in use.
Settings WithShown(Settings settings, const State &state);
// The same, reading rotation.ini when the rotation is on.
Settings WithShown(Settings settings);
// LoadSettings(false), and rotation.ini when the rotation is on.
Settings LoadShown(std::wstring *why = nullptr);

// Whether any list of the rotation names the theme (a period's only while the periods are in force).
bool Holds(const Settings &settings, const std::wstring &id);
// Whether there is anything to move through: two themes in the main list, or, while the periods are
// in force, a period with a theme on some day.
bool Moves(const Settings &settings);
// The themes of each list that can be shown, in their order; `installed` says whether one is.
Lists Playable(const Settings &settings, const std::function<bool(const std::wstring &)> &installed);

// Brings `state` up to date with the settings at `clock`, and moves on to the next theme when it is
// time. Returns true when `state` changed and is to be saved; `moved` says whether the theme shown
// changed. `pick(n)` gives a number below n, for the shuffle.
bool Advance(const Settings &settings, const Lists &lists, const Clock &clock, State *state, bool *moved,
             const std::function<size_t(size_t)> &pick);
// The look taken while the logon screen is up and locked: another list comes into force, as its period
// begins or ends, and nothing else does -- no interval, no logon screen counted, no change of the lists.
// What comes up counts as shown on this logon screen. Nothing before the first look from a desktop, nor
// while a theme chosen by hand has not been taken in by one. Returns and `moved` as Advance.
bool TurnPeriod(const Settings &settings, const Lists &lists, const Clock &clock, State *state, bool *moved,
                const std::function<size_t(size_t)> &pick);
// The rotation is off: the next look after it is turned on again starts from the theme in use.
// Returns true when `state` changed and is to be saved.
bool Pause(State *state);

// The themes that come after the one shown within the list in force, in the order they will come, as
// far as that is known: in the list's order, the rest of the list round to the one shown; shuffled,
// the rest of the round under way, since each new round's order is drawn as it begins. Empty when
// the rotation is off, or the list in force has fewer than two themes or moves on only as its
// period begins.
std::vector<std::wstring> Upcoming(const Settings &settings, const Lists &lists, const State &state);
// The theme `list` will show when it next comes into force: the one after the theme it showed last.
// Empty when that is drawn at random then, or the list is empty (the theme chosen by hand shows).
std::wstring NextIn(const Settings &settings, const Lists &lists, const State &state, size_t list);

// Notes in rotation.ini that a logon screen came up now, when a list moves on after each one.
// From the overlay as it covers a logon screen; SYSTEM only.
void NoteScreen(const Settings &settings);

// When the list in force moves on next by its interval, in UTC FILETIME ticks: 0 when it is not
// counting time (off, fewer than two themes, or moving after each logon screen or with its period).
uint64_t NextAt(const Settings &settings, const State &state);

}  // namespace animelogon::rotation
