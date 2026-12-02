// The Lua that a format 2 component's scripts run in (Lua 5.4, vendor/lua): one state with only the
// parts a script may use, a memory limit and an instruction budget. Both script hosts use it -- the
// backend (backend.exe) now, the frontend sandbox later -- and the import uses Check alone, to refuse
// a script that does not compile.
//
// What a script gets:
//   base       without dofile and loadfile; load reads text only (mode "t"), never bytecode
//   coroutine, table, math, utf8
//   string     without string.dump
//   os         os.time, os.date and os.clock, nothing else
//   require    require "name" runs lib/name.lua of the component's own lib\ folder, as text, once;
//              nothing outside it
//   print      to the host's log
// Not there at all: io, package and loadlib, debug, os.execute and the rest of os. Those libraries
// are not even built (vendor/lua/CMakeLists.txt).
//
// Limits:
//   memory     every allocation the state makes counts; past the limit an allocation fails and the
//              script gets Lua's "not enough memory" error
//   budget     instructions one run may take (Arm); past it the run fails with kOverBudget, and
//              every instruction after that fails again, so no pcall can catch its way past it
#pragma once

#include <functional>
#include <map>
#include <string>
#include <string_view>

#include "animelogon/expr.h"

struct lua_State;
struct lua_Debug;

namespace animelogon::alc {
struct Component;
}

namespace animelogon::luaenv {

constexpr size_t kDefaultMemory = 64ull * 1024 * 1024;
constexpr long long kDefaultInstructions = 20'000'000;  // a run; some tenths of a second
// The error a run over its budget fails with, and the one a run stopped from outside fails with.
constexpr const char *kOverBudget = "the script ran past its instruction budget";
constexpr const char *kStopped = "the script was stopped";
// A component's library modules, by the name require takes ("util"); text.
using Modules = std::map<std::string, std::string>;
constexpr size_t kMaxModuleName = 32;
// Where require finds `name`: lib/<name>.lua; empty when `name` is not a module name: 1 to 32
// lowercase letters, digits and _, as an import keeps them (package::IsModuleName).
std::string ModulePath(std::string_view name);

// A write a script makes to a checked table, seen before it is made: `value` is null for a key
// set to nil. False, with `why`, refuses it, and the script fails where it wrote, with those words.
using WriteCheck = std::function<bool(const std::wstring &key, const expr::Value *value, std::wstring *why)>;

class State {
public:
    explicit State(size_t memoryLimit = kDefaultMemory);
    ~State();
    State(const State &) = delete;
    State &operator=(const State &) = delete;

    // False when the state could not be made or its libraries could not be opened.
    bool ok() const { return L_ != nullptr; }
    lua_State *L() const { return L_; }

    void SetModules(Modules modules) { modules_ = std::move(modules); }
    void SetPrint(std::function<void(const std::string &)> print) { print_ = std::move(print); }

    // The budget for the runs that follow, until Disarm; `instructions` <= 0 means none.
    void Arm(long long instructions);
    void Disarm() { Arm(0); }
    bool OverBudget() const { return over_; }
    // Asks the run in progress to fail with kStopped at its next instruction check. Safe from
    // another thread.
    void Interrupt() { interrupt_ = 1; }
    // How many bytes the state holds, and its limit.
    size_t used() const { return used_; }
    size_t limit() const { return limit_; }

    // Compiles `source` (text only) and pushes the function, or with `ref` keeps it in the registry
    // instead (luaL_ref); false with `error`, nothing pushed. `chunk` names it in errors
    // ("component.alc", "lib/util.lua"); its lines are counted from `firstLine`, so that errors give
    // the file's line numbers.
    bool Load(std::string_view source, const std::string &chunk, int firstLine, std::string *error, int *ref = nullptr);

    // Runs `f` in protected mode: a Lua error (out of memory among them) comes back as false with
    // `error`, instead of ending the process. `f` starts on an empty stack of its own and sees
    // nothing below it; what it leaves is pushed for the caller.
    bool Protected(const std::function<void(lua_State *)> &f, std::string *error = nullptr);

private:
    static void *Allocate(void *ud, void *p, size_t osize, size_t nsize);
    static void Hook(lua_State *L, ::lua_Debug *ar);
    static int Require(lua_State *L);
    static int Print(lua_State *L);
    static int LoadText(lua_State *L);
    static int Date(lua_State *L);
    bool Open();

    lua_State *L_ = nullptr;
    size_t limit_ = 0, used_ = 0;
    long long budget_ = 0;  // instructions left; armed when `armed_`
    bool armed_ = false, over_ = false;
    volatile long interrupt_ = 0;
    Modules modules_;
    std::function<void(const std::string &)> print_;
    // GuardGlobals: which names are reserved, and the table they live in (a registry reference);
    // UseVariables: the variables' table, their names and the check of a write.
    std::function<bool(std::string_view)> reserved_;
    std::function<std::string(std::string_view)> said_;
    int builtins_ = -2;  // LUA_NOREF
    int vars_ = -2;
    std::vector<std::string> varNames_;
    const WriteCheck *varCheck_ = nullptr;
    bool IsVariable(std::string_view name) const;

    friend void GuardGlobals(lua_State *L, std::function<bool(std::string_view)> reserved, std::function<std::string(std::string_view)> said);
    friend void SetGlobal(lua_State *L, const char *name);
    friend void UseVariables(lua_State *L, int vars, std::vector<std::string> names, const WriteCheck *check);
    static int SetGuarded(lua_State *L);
    static int GetGuarded(lua_State *L);
};

// The State a Lua function runs in (each state keeps a pointer to its State).
State *Of(lua_State *L);

// --- reserved names ----------------------------------------------------------------------------
//
// The names AnimeLogon gives a script (alc::ReservedNames) live in a table of their own behind the
// globals: a script reads Store or every as a global, but setting one -- to anything, nil too --
// fails with "<name> is a reserved name". GuardGlobals moves those already set there and puts the
// guard on the globals; from then on the host sets globals with SetGlobal, which goes past the guard
// for a reserved name. `said`, when given, says what setting a name is refused with (empty: the
// usual words).
void GuardGlobals(lua_State *L, std::function<bool(std::string_view)> reserved, std::function<std::string(std::string_view)> said = {});
// Sets the global `name` to the value on top of the stack, popping it.
void SetGlobal(lua_State *L, const char *name);

// --- the component's words (alctext.h) -----------------------------------------------------------
//
// Sets the globals Locale, a read-only table of `locale` (alc::LocaleValue's fields, as the host sent
// them) with `resolved` worked out for `component`, and t(key[, args]), the component's words for
// `key` in Locale.language, a plural form chosen by args.count and {name}s filled from args (a table).
// `component` (null: none, and t gives the key) must outlive the state. After GuardGlobals.
void SetWords(lua_State *L, const alc::Component *component, const expr::Value &locale);

// --- the time somewhere else (zones.h) -----------------------------------------------------------
//
// Sets the global Time, read-only: Time.at(zone), the time in a time zone now as the markup's
// Time.at gives it (zones::At), its words written as `clock` says the clock writes them
// (zones::ClockValue, as the host sent it; nil: the standard format of `locale`'s language, 12 or 24
// hours as `locale` says); and Time.offset, this computer's offset from UTC in minutes, as it is
// when read. The script reads the local time itself with os.date. After GuardGlobals.
void SetTime(lua_State *L, const expr::Value &clock, const expr::Value &locale);

// --- secrets ------------------------------------------------------------------------------------
//
// Sets the global Secret to an object for each of `secrets` (id -> value), changing the table in
// place when there is one, so that a script holding it sees the change. An object's :read() gives
// its value; tostring, print and anything else that turns it into text give "<secret id>". A secret
// not filled in has no object: Secret.<id> is nil. The frontend passes empty values, so that there
// :read() gives "".
void SetSecrets(lua_State *L, const std::map<std::wstring, std::wstring> &secrets);

// --- checked tables: the component's data and a placement's variables ------------------------------
//
// (WriteCheck: see the top of this file.)
// Pushes a table that stands for the plain table `backing` (a registry reference): reads go through to
// it, pairs() and # walk it, and a write goes to it only once `check` passes. `name` is what an error
// calls it (Store). `check` must outlive the state.
void PushChecked(lua_State *L, int backing, const WriteCheck *check, const char *name);
// The globals `names` become the plain table `vars` (a registry reference): a script reads and sets
// each by its name alone, a write going through `check` first. After GuardGlobals.
void UseVariables(lua_State *L, int vars, std::vector<std::string> names, const WriteCheck *check);

// Whether `source` compiles as Lua 5.4 text: false with `error` saying "line N: what", N counted
// from `firstLine`. Nothing runs.
bool Check(std::string_view source, int firstLine, std::wstring *error);

// --- values between Lua and AnimeLogon's own (expr.h) ------------------------------------------

// Pushes `v`: a table's list as 1..n and its fields by name.
void Push(lua_State *L, const expr::Value &v);
// The value at `index`: nil, a boolean, a finite number, a string of valid UTF-8, or a table that
// is a list (keys 1..n) or a record (string keys), at most kMaxDepth deep, not holding itself. False
// with `why` for anything else (a function, a table with mixed or other keys, a cycle, NaN).
constexpr int kMaxDepth = 16;
bool ToValue(lua_State *L, int index, expr::Value *out, std::wstring *why = nullptr);
// Whether two values hold the same: tables by what they hold, not by identity.
bool Same(const expr::Value &a, const expr::Value &b);

// --- json -------------------------------------------------------------------------------------

constexpr size_t kMaxJsonBytes = 8ull * 1024 * 1024;
constexpr int kMaxJsonDepth = 64;
// Opens json.decode and json.encode in the state's globals.
void OpenJson(lua_State *L);

// --- xml, rss, ics (luadecode.cpp) --------------------------------------------------------------
//
// xml.decode(text)          an XML document as its root element: {name, attr = {name = value},
//                           text = its own character data ("" when only white space), children =
//                           {elements...}}. UTF-8, or ISO 8859-1 / Windows-1252 when it says so;
//                           no DTD, no entities but XML's five and character references.
// rss.decode(text [, {max}])  an RSS (0.9x, 1.0, 2.0) or Atom feed: {title, link, description,
//                           updated, items = {{title, link, id, date, summary, image}...}}, at most
//                           `max` items (100; at most 1000) in the feed's order. Dates are Unix
//                           seconds; titles and summaries plain text, HTML taken out.
// ics.decode(text [, {from, to, max}])  an iCalendar file: {name, events = {{summary, location,
//                           description, uid, start, finish, allDay, recurring}...}} sorted by
//                           start. With from and to (Unix seconds, at most a year apart) each event's
//                           occurrences inside the window, recurring ones expanded (FREQ DAILY to
//                           YEARLY with INTERVAL, COUNT, UNTIL, BYDAY, BYMONTHDAY, BYMONTH, WKST;
//                           RDATE, EXDATE, changed and cancelled occurrences), at most `max` (200;
//                           at most 2000); without them each event once, as written. An all-day
//                           event starts at this computer's midnight of its day.
// Each gives nil and why for text it cannot read, and refuses more than kMaxDecodeBytes.
constexpr size_t kMaxDecodeBytes = 8ull * 1024 * 1024;
void OpenDecoders(lua_State *L);

}  // namespace animelogon::luaenv
