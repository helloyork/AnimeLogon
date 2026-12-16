#include "animelogon/rotation.h"

#include <algorithm>
#include <set>

#include "animelogon/log.h"
#include "animelogon/paths.h"
#include "animelogon/secure.h"
#include "animelogon/text.h"
#include "animelogon/theme.h"

namespace animelogon::rotation {
namespace {

constexpr size_t kMaxLine = 4096;
constexpr uint64_t kMinutesPerDay = 1440;
// How far back and ahead the periods' rounds are looked for: a period may begin on one day a week.
constexpr uint64_t kWeekDays = 8;

bool Contains(const std::vector<std::wstring> &ids, const std::wstring &id) {
    return std::find(ids.begin(), ids.end(), id) != ids.end();
}

bool InAny(const Lists &lists, const std::wstring &id) {
    return std::any_of(lists.begin(), lists.end(), [&](const std::vector<std::wstring> &l) { return Contains(l, id); });
}

std::string Join(const std::vector<std::wstring> &ids) {
    std::string out;
    for (size_t i = 0; i < ids.size(); ++i) out += (i ? "," : "") + ToUtf8(ids[i]);
    return out;
}

bool Ticks(std::string_view s, uint64_t *out) {
    if (s.empty() || s.size() > 20) return false;
    uint64_t v = 0;
    for (char c : s) {
        if (c < '0' || c > '9') return false;
        const uint64_t d = (uint64_t)(c - '0');
        if (v > (UINT64_MAX - d) / 10) return false;
        v = v * 10 + d;
    }
    *out = v;
    return true;
}

// A list's number: 0 for the main list, up to kRotationPeriodMax.
bool Index(std::string_view s, size_t *out) {
    uint64_t v = 0;
    if (s.size() > 2 || !Ticks(s, &v) || v > kRotationPeriodMax) return false;
    *out = (size_t)v;
    return true;
}

bool Id(std::string_view s, std::wstring *out) {
    const std::wstring id = FromUtf8(s);
    if (!IsThemeId(id)) return false;
    *out = id;
    return true;
}

// Theme ids, comma-separated, without repeats; empty is none.
bool Ids(std::string_view s, std::vector<std::wstring> *out) {
    out->clear();
    if (s.empty()) return true;
    size_t at = 0;
    while (at <= s.size()) {
        size_t comma = s.find(',', at);
        if (comma == std::string_view::npos) comma = s.size();
        std::wstring id;
        if (!Id(s.substr(at, comma - at), &id) || Contains(*out, id) || out->size() >= kRotationMax) return false;
        out->push_back(id);
        at = comma + 1;
    }
    return true;
}

// How a list moves on: the main list by the rotation_* keys, a period by its own.
struct Rule {
    RotationTrigger trigger;
    int minutes;
    RotationOrder order;
};
Rule RuleOf(const Settings &s, size_t list) {
    if (list == 0 || list > s.rotationPeriods.size()) return {s.rotationTrigger, s.rotationMinutes, s.rotationOrder};
    const RotationPeriod &p = s.rotationPeriods[list - 1];
    return {p.trigger, p.minutes, p.order};
}

// A period's length in minutes: an end at or before the start runs past midnight, equal is a day.
uint64_t Length(const RotationPeriod &p) {
    return (uint64_t)(p.end > p.start ? p.end - p.start : p.end + (int)kMinutesPerDay - p.start);
}

// Whether `p` begins on day `day`, counted from 1 January 1601 -- a Monday -- on the local clock.
bool BeginsOn(const RotationPeriod &p, uint64_t day) { return (p.days >> (day % 7)) & 1; }

// The round of `p` that holds minute `at` (counted like the days): true, with its first minute.
// A round is at most a day long, so only the one begun that day or the day before can hold it.
bool RoundAt(const RotationPeriod &p, uint64_t at, uint64_t *begin) {
    const uint64_t day = at / kMinutesPerDay;
    for (uint64_t d = day + 1; d-- > 0 && d + 1 >= day;) {
        if (!BeginsOn(p, d)) continue;
        const uint64_t b = d * kMinutesPerDay + (uint64_t)p.start;
        if (b <= at && at < b + Length(p)) {
            *begin = b;
            return true;
        }
    }
    return false;
}

// A period with no themes holds no time: it is still being made.
bool Counts(const RotationPeriod &p) { return !p.themes.empty() && p.days; }

// The theme after `from` in `list`. In the list's order: the next one round, or the first when
// `from` is not in it. Shuffled: the next of the round in `bag`; a new round holds every theme once
// in a random order, and begins with any but `from` and `avoid` -- the theme shown just now -- when
// there are others.
std::wstring NextOf(RotationOrder order, const std::vector<std::wstring> &list, const std::wstring &from,
                    const std::wstring &avoid, std::vector<std::wstring> *bag, const std::function<size_t(size_t)> &pick) {
    if (order == RotationOrder::Sequential) {
        const auto it = std::find(list.begin(), list.end(), from);
        if (it == list.end()) return list.front();
        return *(it + 1 == list.end() ? list.begin() : it + 1);
    }
    bag->erase(std::remove_if(bag->begin(), bag->end(),
                              [&](const std::wstring &id) { return id == from || id == avoid || !Contains(list, id); }),
               bag->end());
    if (bag->empty()) {
        for (const std::wstring &id : list)
            if (id != from && id != avoid) bag->push_back(id);
        if (bag->empty())
            for (const std::wstring &id : list)
                if (id != from) bag->push_back(id);
        if (bag->empty()) *bag = list;
        for (size_t i = bag->size(); i > 1; --i) std::swap((*bag)[i - 1], (*bag)[std::min(pick(i), i - 1)]);
    }
    const std::wstring next = bag->front();
    bag->erase(bag->begin());
    return next;
}

// The list in force goes out of force: what it showed and the rest of its round are kept for when it
// comes back.
void Leave(State *s, const Lists &lists) {
    if (s->period >= 0 && (size_t)s->period < lists.size()) {
        Mark m;
        if (Contains(lists[(size_t)s->period], s->current)) m.last = s->current;
        m.bag = std::move(s->bag);
        if (!m.last.empty() || !m.bag.empty()) s->marks[(size_t)s->period] = std::move(m);
    }
    s->bag.clear();
}

// Takes what list `n` left off with, if anything.
Mark Resume(State *s, size_t n, const std::vector<std::wstring> &list) {
    Mark m;
    const auto it = s->marks.find(n);
    if (it != s->marks.end()) {
        m = std::move(it->second);
        s->marks.erase(it);
    }
    m.bag.erase(std::remove_if(m.bag.begin(), m.bag.end(), [&](const std::wstring &id) { return !Contains(list, id); }),
                m.bag.end());
    return m;
}

// List `n` comes into force: its next theme comes up. An empty list leaves the theme chosen by hand.
void Enter(State *s, size_t n, const std::vector<std::wstring> &list, const Rule &rule, uint64_t now,
           const std::function<size_t(size_t)> &pick) {
    const std::wstring shown = s->current;
    Mark m = Resume(s, n, list);
    s->period = (int)n;
    s->themes = list;
    s->since = now;
    s->bag = std::move(m.bag);
    s->current = list.empty() ? std::wstring() : NextOf(rule.order, list, m.last, shown, &s->bag, pick);
}

// Another list is in force at `clock` than the one `s` was last brought up to, or a new round of its
// period has begun since the theme came up: list `n`, which is in force now, comes in. True when it did.
bool Turn(const Settings &settings, const Lists &lists, const Clock &clock, size_t n, State *s,
          const std::function<size_t(size_t)> &pick) {
    const uint64_t opened = OpenedAt(settings, clock.local);
    const int64_t offset = (int64_t)clock.local - (int64_t)clock.utc;
    const uint64_t openedUtc = opened ? (uint64_t)std::max<int64_t>(0, (int64_t)opened - offset) : 0;
    if ((size_t)s->period == n && openedUtc <= s->since) return false;
    static const std::vector<std::wstring> kNone;
    Leave(s, lists);
    Enter(s, n, n < lists.size() ? lists[n] : kNone, RuleOf(settings, n), clock.utc, pick);
    return true;
}

}  // namespace

std::wstring Path() { return paths::DataDir() + L"\\rotation.ini"; }

std::string Serialize(const State &state) {
    std::string out = "format=1\n";
    out += "themes=" + Join(state.themes) + "\n";
    if (!state.current.empty()) out += "current=" + ToUtf8(state.current) + "\n";
    if (!state.chosen.empty()) out += "chosen=" + ToUtf8(state.chosen) + "\n";
    if (state.choice) out += "choice=" + std::to_string(state.choice) + "\n";
    out += "since=" + std::to_string(state.since) + "\n";
    if (state.screen) out += "screen=" + std::to_string(state.screen) + "\n";
    if (!state.bag.empty()) out += "bag=" + Join(state.bag) + "\n";
    if (state.period >= 0) out += "period=" + std::to_string(state.period) + "\n";
    for (const auto &[n, m] : state.marks) {
        if (!m.last.empty()) out += "last." + std::to_string(n) + "=" + ToUtf8(m.last) + "\n";
        if (!m.bag.empty()) out += "bag." + std::to_string(n) + "=" + Join(m.bag) + "\n";
    }
    return out;
}

bool Parse(std::string_view text, State *out, std::wstring *why) {
    auto fail = [&](const wchar_t *what) {
        if (why) *why = what;
        return false;
    };
    if (text.size() > kMaxBytes) return fail(L"too long");
    State state;
    std::set<std::string> seen;
    bool format = false;
    size_t i = 0;
    while (i < text.size()) {
        size_t end = text.find('\n', i);
        if (end == std::string_view::npos) end = text.size();
        std::string_view line = text.substr(i, end - i);
        i = end + 1;
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        if (line.empty()) continue;
        if (line.size() > kMaxLine) return fail(L"a line is too long");
        const size_t eq = line.find('=');
        if (eq == std::string_view::npos) return fail(L"a line is not key=value");
        const std::string key(line.substr(0, eq));
        const std::string_view value = line.substr(eq + 1);
        if (!seen.insert(key).second) return fail(L"a key is given twice");
        bool ok = true;
        size_t n = 0;
        if (key == "format") ok = format = value == "1";
        else if (key == "themes") ok = Ids(value, &state.themes);
        else if (key == "current") ok = Id(value, &state.current);
        else if (key == "chosen") ok = Id(value, &state.chosen);
        else if (key == "choice") ok = Ticks(value, &state.choice);
        else if (key == "since") ok = Ticks(value, &state.since);
        else if (key == "screen") ok = Ticks(value, &state.screen);
        else if (key == "bag") ok = Ids(value, &state.bag);
        else if (key == "period") {
            ok = Index(value, &n);
            state.period = (int)n;
        } else if (key.compare(0, 5, "last.") == 0) ok = Index(key.substr(5), &n) && Id(value, &state.marks[n].last);
        else if (key.compare(0, 4, "bag.") == 0) ok = Index(key.substr(4), &n) && Ids(value, &state.marks[n].bag);
        else return fail(L"an unknown key");
        if (!ok) return fail(L"a value out of shape");
    }
    if (!format) return fail(L"no format=1");
    *out = std::move(state);
    return true;
}

bool Load(State *out, std::wstring *why) {
    *out = State{};
    const std::wstring path = Path();
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) {
        if (why) *why = L"no rotation.ini";
        return false;
    }
    std::wstring reason;
    std::vector<uint8_t> bytes;
    if (!secure::IsTrusted(path, &reason)) {
        if (why) *why = L"rotation.ini " + reason;
        return false;
    }
    if (!secure::ReadFileBytes(path, &bytes, kMaxBytes)) {
        if (why) *why = L"rotation.ini could not be read";
        return false;
    }
    return Parse(std::string_view((const char *)bytes.data(), bytes.size()), out, why);
}

DWORD Save(const State &state) {
    const std::string bytes = Serialize(state);
    return secure::WriteBytes(Path(), bytes.data(), bytes.size());
}

uint64_t Now() {
    FILETIME ft{};
    GetSystemTimeAsFileTime(&ft);
    return (uint64_t)ft.dwHighDateTime << 32 | ft.dwLowDateTime;
}

Clock ClockNow() {
    Clock c;
    c.utc = c.local = Now();
    const FILETIME utc{(DWORD)c.utc, (DWORD)(c.utc >> 32)};
    SYSTEMTIME su{}, sl{};
    FILETIME lf{};
    // The time zone in force now, daylight saving included.
    if (FileTimeToSystemTime(&utc, &su) && SystemTimeToTzSpecificLocalTime(nullptr, &su, &sl) &&
        SystemTimeToFileTime(&sl, &lf))
        c.local = (uint64_t)lf.dwHighDateTime << 32 | lf.dwLowDateTime;
    return c;
}

size_t InForce(const Settings &settings, uint64_t local) {
    if (!settings.rotationPeriodsOn) return 0;
    const uint64_t at = local / kTicksPerMinute;
    uint64_t begin = 0;
    for (size_t i = 0; i < settings.rotationPeriods.size(); ++i)
        if (Counts(settings.rotationPeriods[i]) && RoundAt(settings.rotationPeriods[i], at, &begin)) return i + 1;
    return 0;
}

uint64_t OpenedAt(const Settings &settings, uint64_t local) {
    if (!settings.rotationPeriodsOn) return 0;
    const uint64_t at = local / kTicksPerMinute;
    const size_t n = InForce(settings, local);
    uint64_t begin = 0;
    if (n) return RoundAt(settings.rotationPeriods[n - 1], at, &begin) ? begin * kTicksPerMinute : 0;
    // The main list came into force when the last round to end did.
    uint64_t latest = 0;
    const uint64_t day = at / kMinutesPerDay;
    for (const RotationPeriod &p : settings.rotationPeriods) {
        if (!Counts(p)) continue;
        for (uint64_t d = day >= kWeekDays ? day - kWeekDays : 0; d <= day; ++d) {
            if (!BeginsOn(p, d)) continue;
            const uint64_t end = d * kMinutesPerDay + (uint64_t)p.start + Length(p);
            if (end <= at) latest = std::max(latest, end);
        }
    }
    return latest * kTicksPerMinute;
}

uint64_t NextChange(const Settings &settings, uint64_t local, size_t *list) {
    if (!settings.rotationPeriodsOn) return 0;
    const uint64_t at = local / kTicksPerMinute;
    const uint64_t day = at / kMinutesPerDay;
    // Only where a round begins or ends can anything change.
    std::vector<uint64_t> edges;
    for (const RotationPeriod &p : settings.rotationPeriods) {
        if (!Counts(p)) continue;
        for (uint64_t d = day ? day - 1 : 0; d <= day + kWeekDays; ++d) {
            if (!BeginsOn(p, d)) continue;
            const uint64_t begin = d * kMinutesPerDay + (uint64_t)p.start;
            for (uint64_t edge : {begin, begin + Length(p)})
                if (edge > at && edge <= at + kWeekDays * kMinutesPerDay) edges.push_back(edge);
        }
    }
    std::sort(edges.begin(), edges.end());
    edges.erase(std::unique(edges.begin(), edges.end()), edges.end());
    const size_t now = InForce(settings, local);
    const uint64_t opened = OpenedAt(settings, local);
    for (uint64_t edge : edges) {
        const uint64_t when = edge * kTicksPerMinute;
        const size_t then = InForce(settings, when);
        if (then != now || OpenedAt(settings, when) != opened) {
            if (list) *list = then;
            return when;
        }
    }
    return 0;
}

bool Holds(const Settings &settings, const std::wstring &id) {
    if (Contains(settings.rotationThemes, id)) return true;
    return settings.rotationPeriodsOn && std::any_of(settings.rotationPeriods.begin(), settings.rotationPeriods.end(),
                       [&](const RotationPeriod &p) { return Contains(p.themes, id); });
}

bool Moves(const Settings &settings) {
    return settings.rotationThemes.size() >= 2 ||
           (settings.rotationPeriodsOn && std::any_of(settings.rotationPeriods.begin(), settings.rotationPeriods.end(), Counts));
}

namespace {

// Whether a theme has been chosen by hand since the rotation last noted one: another theme, or the
// same theme chosen again, which only the count of choices tells apart.
bool ChosenSince(const Settings &settings, const State &state) {
    return state.chosen != settings.theme || state.choice != settings.themeChosen;
}

void NoteChoice(const Settings &settings, State *state) {
    state->chosen = settings.theme;
    state->choice = settings.themeChosen;
}

}  // namespace

std::wstring Shown(const Settings &settings, const State &state) {
    if (!settings.rotation || state.current.empty() || !Holds(settings, state.current)) return settings.theme;
    // A theme chosen by hand since the rotation last looked is shown at once.
    if (ChosenSince(settings, state)) return settings.theme;
    return state.current;
}

Settings WithShown(Settings settings, const State &state) {
    settings.theme = Shown(settings, state);
    return settings;
}

Settings WithShown(Settings settings) {
    if (!settings.rotation) return settings;
    State state;
    Load(&state);
    return WithShown(std::move(settings), state);
}

Settings LoadShown(std::wstring *why) { return WithShown(LoadSettings(false, why)); }

Lists Playable(const Settings &settings, const std::function<bool(const std::wstring &)> &installed) {
    // Each theme is asked about once, however many lists name it.
    std::map<std::wstring, bool> known;
    auto keep = [&](const std::vector<std::wstring> &ids) {
        std::vector<std::wstring> out;
        for (const std::wstring &id : ids) {
            if (Contains(out, id)) continue;
            auto it = known.find(id);
            if (it == known.end()) it = known.emplace(id, installed(id)).first;
            if (it->second) out.push_back(id);
        }
        return out;
    };
    Lists lists{keep(settings.rotationThemes)};
    for (const RotationPeriod &p : settings.rotationPeriods) lists.push_back(keep(p.themes));
    return lists;
}

bool Advance(const Settings &settings, const Lists &lists, const Clock &clock, State *state, bool *moved,
             const std::function<size_t(size_t)> &pick) {
    *moved = false;
    if (!settings.rotation || lists.empty() ||
        std::all_of(lists.begin(), lists.end(), [](const std::vector<std::wstring> &l) { return l.empty(); }))
        return false;
    const uint64_t now = clock.utc;
    const size_t n = InForce(settings, clock.local);
    static const std::vector<std::wstring> kNone;
    const std::vector<std::wstring> &list = n < lists.size() ? lists[n] : kNone;
    const Rule rule = RuleOf(settings, n);
    const std::wstring before = Shown(settings, *state);
    const State old = *state;

    // Lists that are gone leave nothing to remember.
    for (auto it = state->marks.begin(); it != state->marks.end();)
        it = it->first >= lists.size() ? state->marks.erase(it) : std::next(it);
    // A clock set back would hold the rotation for as long: it counts from now instead.
    if (!state->since || state->since > now) state->since = now;

    if (state->period < 0) {
        // The first look, or the first since the rotation was turned on: a theme chosen by hand since
        // it last looked stays when the list in force holds it, and so does the theme it had got to.
        Mark m = Resume(state, n, list);
        state->period = (int)n;
        state->bag = std::move(m.bag);
        if (ChosenSince(settings, *state)) {
            NoteChoice(settings, state);
            if (Contains(list, settings.theme) && state->current != settings.theme) {
                state->current = settings.theme;
                state->since = now;
            }
        }
        if (!Contains(list, state->current)) {
            state->current = list.empty()                      ? std::wstring()
                             : Contains(list, settings.theme) ? settings.theme
                                                               : NextOf(rule.order, list, m.last, state->current, &state->bag, pick);
            state->since = now;
        }
        state->themes = list;
    } else {
        // Another list came into force, or a new round of its period began after the theme came up.
        Turn(settings, lists, clock, n, state, pick);
        // A theme chosen by hand since: shown until the next move, from which the list goes on.
        if (ChosenSince(settings, *state)) {
            NoteChoice(settings, state);
            if (InAny(lists, settings.theme) && state->current != settings.theme) {
                state->current = settings.theme;
                state->since = now;
            }
        }
        // The list changed: a theme the rotation still holds stays.
        if (state->themes != list) {
            if (!InAny(lists, state->current)) {
                state->current = list.empty()                      ? std::wstring()
                                 : Contains(list, settings.theme) ? settings.theme
                                                                   : list.front();
                state->since = now;
            }
            state->bag.erase(std::remove_if(state->bag.begin(), state->bag.end(),
                                            [&](const std::wstring &id) { return !Contains(list, id); }),
                             state->bag.end());
            state->themes = list;
        }
    }

    if (list.size() >= 2 && rule.trigger != RotationTrigger::Start) {
        const bool due = rule.trigger == RotationTrigger::Interval
                             ? now - state->since >= (uint64_t)rule.minutes * kTicksPerMinute
                             : state->screen > state->since;
        if (due) {
            state->current = NextOf(rule.order, list, state->current, state->current, &state->bag, pick);
            state->since = now;
        }
    }
    *moved = Shown(settings, *state) != before;
    return state->themes != old.themes || state->current != old.current || state->chosen != old.chosen || state->choice != old.choice ||
           state->since != old.since || state->screen != old.screen || state->bag != old.bag ||
           state->period != old.period || state->marks != old.marks;
}

bool TurnPeriod(const Settings &settings, const Lists &lists, const Clock &clock, State *state, bool *moved,
                const std::function<size_t(size_t)> &pick) {
    *moved = false;
    if (!settings.rotation || !settings.rotationPeriodsOn || state->period < 0 || ChosenSince(settings, *state) ||
        std::all_of(lists.begin(), lists.end(), [](const std::vector<std::wstring> &l) { return l.empty(); }))
        return false;
    // A clock set back would have the round seem to begin long after the theme came up, or never.
    if (!state->since || state->since > clock.utc) state->since = clock.utc;
    const std::wstring before = Shown(settings, *state);
    if (!Turn(settings, lists, clock, InForce(settings, clock.local), state, pick)) return false;
    // It is on the logon screen already, so a list that moves after each logon screen moves on from it.
    state->screen = state->since + 1;
    *moved = Shown(settings, *state) != before;
    return true;
}

bool Pause(State *state) {
    if (state->period < 0) return false;
    state->period = -1;
    return true;
}

std::vector<std::wstring> Upcoming(const Settings &settings, const Lists &lists, const State &state) {
    std::vector<std::wstring> out;
    const size_t n = state.period > 0 ? (size_t)state.period : 0;
    if (!settings.rotation || n >= lists.size()) return out;
    const std::vector<std::wstring> &list = lists[n];
    const Rule rule = RuleOf(settings, n);
    if (list.size() < 2 || rule.trigger == RotationTrigger::Start) return out;
    const std::wstring shown = Shown(settings, state);
    if (rule.order == RotationOrder::Sequential) {
        // A theme shown that is not in the list gives way to the list's first at the next move.
        const auto it = std::find(list.begin(), list.end(), shown);
        const size_t from = it == list.end() ? 0 : (size_t)(it - list.begin()) + 1;
        for (size_t i = 0; i < list.size(); ++i) {
            const std::wstring &id = list[(from + i) % list.size()];
            if (id != shown) out.push_back(id);
        }
        return out;
    }
    // NextOf() takes the bag's themes in turn, passing over any no longer listed.
    for (const std::wstring &id : state.bag)
        if (id != shown && Contains(list, id) && !Contains(out, id)) out.push_back(id);
    return out;
}

std::wstring NextIn(const Settings &settings, const Lists &lists, const State &state, size_t list) {
    if (list >= lists.size() || lists[list].empty()) return {};
    const std::vector<std::wstring> &ids = lists[list];
    if (ids.size() == 1) return ids.front();
    if (RuleOf(settings, list).order == RotationOrder::Shuffle) return {};
    std::wstring from;
    if (state.period >= 0 && (size_t)state.period == list) from = state.current;
    else if (const auto it = state.marks.find(list); it != state.marks.end()) from = it->second.last;
    const auto it = std::find(ids.begin(), ids.end(), from);
    return it == ids.end() || it + 1 == ids.end() ? ids.front() : *(it + 1);
}

void NoteScreen(const Settings &settings) {
    if (!settings.rotation) return;
    const bool counts = settings.rotationTrigger == RotationTrigger::Lock ||
                        (settings.rotationPeriodsOn && std::any_of(settings.rotationPeriods.begin(), settings.rotationPeriods.end(),
                                    [](const RotationPeriod &p) { return p.trigger == RotationTrigger::Lock; }));
    if (!counts) return;
    State state;
    Load(&state);
    state.screen = Now();
    const DWORD e = Save(state);
    if (e != ERROR_SUCCESS) ALOG(L"rotation: the logon screen could not be noted (%lu)", e);
}

uint64_t NextAt(const Settings &settings, const State &state) {
    if (!settings.rotation || state.themes.size() < 2 || !state.since) return 0;
    const Rule rule = RuleOf(settings, state.period > 0 ? (size_t)state.period : 0);
    if (rule.trigger != RotationTrigger::Interval) return 0;
    return state.since + (uint64_t)rule.minutes * kTicksPerMinute;
}

}  // namespace animelogon::rotation
