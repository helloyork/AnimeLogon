// One placement's frontend script as it runs inside frontend.exe: the component's <script lang="lua">
// in a luaenv State of its own, with the API the script gets, driven by the messages the overlay
// sends (frontwire.h) and the clock. It has no window, no files and no network; it only answers the
// overlay, which draws the markup with what it says.
//
// What the script gets (beside luaenv.h's libraries), AnimeLogon's names reserved (alc::IsReserved):
//   its own globals      the markup reads the ones it names (PlacementScript::watch). At the end of every
//                        run of the script -- its first, a handler finishing or waiting -- those
//                        that changed go to the overlay (Vars), which draws them
//   its variables        each of the component's <var> entries, read and set by its name alone, a
//                        write checked against the entry; kept across lock screens (Keep)
//   Feed, Store          the component's store block: the Feed modules' keys and what its <store>
//                        declares, each write checked as it is made and the run's writes sent to the
//                        overlay at its end (Write), which hands them to the service
//   Settings, Session, Battery, Power, Media, System, Network, Keyboard, Wallpaper, User
//                        read-only: this placement's settings; the data parts it reads (alc::DataOf),
//                        the tables the markup reads under those names; Session.state and .user
//   Locale, t(key[, args])   read-only: the lock screen's language and its regional ways, and the
//                        component's words in that language from its <strings> tables (luaenv.h)
//   Service.name(...)    calls the backend and waits: what it returns, or nil, why (unavailable,
//                        timeout, undefined, error or the backend's own reason). Service.ready
//   Media.pause(), System.setVolume(0.4), Component.nextPage() ...
//                        AnimeLogon's methods (alc::MethodNames): the lock screen's action each stands
//                        for, sent to the overlay (Act), which carries it out; one <permissions> does
//                        not declare fails where it is called
//   a <signal>'s handler    the function it names, handler(value), when the backend sends
//                        Signals.<name>(value) to this placement or to all
//   a <fetch>'s handler     the function it names, handler(result), with this placement's result:
//                        once the script's first run ends (the result kept from before, if there is
//                        one), then once for each new result
//   a <fetch> in <var>   the variable it is, read by its id, which the script cannot set; Fetch.<id>
//                        says how fetching went, for every <fetch>
//   onChange(fn)         fn(object) when "Feed", "Store", "Session" or a data part ("Battery") changed
//   every(s, fn), after(s, fn)   fn every s seconds, or once after s seconds (s at least 1)
//   json.decode/encode; xml.decode, rss.decode, ics.decode (luaenv.h)
// The markup's on:press={name(...)} runs the global function `name`; a <slider> bound to a variable
// sets it.
//
// Every handler runs in a coroutine of its own with its own instruction budget, so one waiting for
// the backend holds nothing else up. A handler over its budget is abandoned (Timeout); one that fails
// is logged.
#pragma once

#include <windows.h>

#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "animelogon/alc.h"
#include "animelogon/frontwire.h"
#include "animelogon/luaenv.h"

namespace animelogon::front {

constexpr size_t kMaxTimers = 64;
constexpr size_t kMaxHandlers = 16;     // onChange's functions
constexpr size_t kMaxKept = 16;         // names one placement keeps
constexpr size_t kMaxNameLength = 64;   // characters of a kept or signalled name
constexpr size_t kMaxWaiting = 64;      // handlers waiting at once
constexpr size_t kMaxActsPerRun = 16;
constexpr double kShortestTimer = 1.0;
constexpr int kMaxLogLines = 50;        // lines one run may print
constexpr size_t kDefaultMemory = 16ull * 1024 * 1024;
constexpr long long kDefaultInstructions = 5'000'000;

// Who is running a script right now, for a watchdog on another thread: GetTickCount64 when the run
// began (0 while none runs) and the state, to Interrupt it.
struct Watch {
    std::atomic<ULONGLONG> since{0};
    std::atomic<luaenv::State *> state{nullptr};
};

class Runtime {
public:
    // `send` gets every message for the overlay, in order; each says which placement it is. `clock`
    // gives seconds from any start (tests give their own); by default the steady clock. `watch` may
    // be null.
    Runtime(uint32_t instance, std::function<void(const Message &)> send, std::function<double()> clock = {}, Watch *watch = nullptr);
    ~Runtime();
    Runtime(const Runtime &) = delete;
    Runtime &operator=(const Runtime &) = delete;

    // Makes the state from Start's shared parts and this placement's own, and runs the script once.
    // False, having sent Failed, when it does not compile or its first run fails.
    bool Start(const Message &start, const PlacementScript &placement);
    // Event, Key, Bind, Store, Data, Session, Ready, Reply or Signal.
    void Take(const Message &message);
    // Runs what is due: timers, and handlers whose wait is over.
    void Advance();
    // Seconds until the next timer is due; negative when none is.
    double Due() const;

    bool started() const { return started_; }
    uint32_t instance() const { return instance_; }
    luaenv::State *state() { return state_.get(); }
    // The globals the markup reads as last sent, by name (tests).
    const std::map<std::wstring, expr::Value> &Shown() const { return shown_; }

private:
    struct Task;
    struct Timer {
        uint64_t id = 0;
        double due = 0, period = 0;  // period 0: once
        int ref = 0;
    };
    struct Answer {
        bool ok = false;
        std::vector<expr::Value> values;
        std::wstring why;
    };

    // Starts a handler: `push` pushes the function and its arguments and says how many arguments,
    // or -1 when there is nothing to run.
    bool Run(const std::function<int(lua_State *)> &push);
    void Step(Task *task, int args);
    void End(Task *task);
    void Flush();
    // The keys of the Feed and the Store the run set, sent to the overlay as one Write.
    void FlushWrites();
    // The Feed's and the Store's tables take `block` ({Feed, Store}), in place.
    void SetTables(const expr::Value &block);
    // Whether the script may set `key` of the Feed (`feed`) or of the Store to `value` (null: nil).
    bool CheckWrite(bool feed, const std::wstring &key, const expr::Value *value, std::wstring *why) const;
    // Whether `name` is one of the placement's variables (<var>).
    bool IsVar(const std::wstring &name) const;
    void FlushNames(const std::vector<std::wstring> &names, std::map<std::wstring, expr::Value> *sent, Kind kind);
    void Log(const std::string &line);
    void OpenApi();
    // A read-only table standing for `backing` (store, settings, data, session): reads go through to
    // it, writes fail with words that say whose it is. Made once as global `name`; Back replaces what
    // it stands for.
    void Proxy(const char *name, const expr::Value &backing);
    void Back(const char *name, const expr::Value &backing);
    void Handlers(const std::vector<int> &list, const std::function<int(lua_State *)> &push);
    // The value at `index` as the overlay can take it; one of the read-only tables as what it stands
    // for. False with `why`.
    bool Convert(lua_State *L, int index, expr::Value *out, std::wstring *why);

    static Runtime *Of(lua_State *L);
    static int OnChange(lua_State *L);
    static int Every(lua_State *L);
    static int After(lua_State *L);
    int AddTimer(lua_State *L, bool repeat);
    static int ServiceIndex(lua_State *L);
    static int ServiceCall(lua_State *L);
    static int ReadOnly(lua_State *L);
    static int ProxyIndex(lua_State *L);
    // Sets Fetch and the variables of the <fetch>es in <var>, each by its id, from this placement's
    // entries of the store block.
    void SetFetches();
    // Calls each <fetch>'s handler with this placement's result, once for each result (handled_),
    // once the script has started.
    void FetchHandlers();
    static int MethodCall(lua_State *L);
    static int Pairs(lua_State *L);
    static int Length(lua_State *L);

    uint32_t instance_;
    std::function<void(const Message &)> send_;
    std::function<double()> clock_;
    Watch *watch_;
    std::unique_ptr<luaenv::State> state_;
    int64_t instructions_ = kDefaultInstructions;
    bool started_ = false;
    std::wstring mainError_;
    std::vector<std::wstring> watched_;
    std::map<std::wstring, expr::Value> shown_;        // the watched globals as last sent
    std::map<std::wstring, std::wstring> unshown_;     // ones that could not be sent, and why (logged once)
    std::vector<std::wstring> keepNames_;
    expr::Value kept_;                                 // what was kept last time, a table
    std::map<std::wstring, expr::Value> keptSent_;     // the kept globals as last sent
    std::vector<int> onChange_;
    // The component as its component.alc reads (when Start carried it); the Feed's, the Store's and
    // the variables' tables (registry references) and the checks of their writes.
    std::optional<alc::Component> decl_;
    int feedRef_ = -2, storeRef_ = -2, varsRef_ = -2;  // LUA_NOREF
    luaenv::WriteCheck feedCheck_, storeCheck_, varCheck_;
    expr::Value data_, store_;  // the data and the store block as last given, to see what changed
    expr::Value settings_;      // the placement's settings, which pick its entry of a fetch made per setting
    expr::Value fetched_;       // this placement's entry of each <fetch>, by id: {value, updated, checked, error}
    std::map<std::wstring, expr::Value> handled_;  // by <fetch> id, `updated` of the result its handler last had
    bool ready_ = false;
    std::map<std::string, int> proxies_;               // global name -> the proxy, by reference
    std::vector<Timer> timers_;
    uint64_t timerId_ = 0;
    std::map<lua_State *, std::unique_ptr<Task>> tasks_;
    std::map<uint64_t, Task *> waiting_;
    std::map<uint64_t, Answer> answered_;
    uint64_t token_ = 0;
    int logged_ = 0;
    size_t acted_ = 0;  // actions in the run going on
};

}  // namespace animelogon::front
