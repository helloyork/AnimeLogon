// The lock screen's side of format 2 components' frontend scripts: starting frontend.exe for a
// component in the sandbox (Host), and keeping the scripts of everything on one screen running for as
// long as the screen is up (Screen). The overlay, which runs as SYSTEM, starts them from its own
// token, as it starts the scene renderer: a zero-capability AppContainer on a private window station
// and desktop, in a job that holds it to one process, a memory limit and a share of the processor.
//
// One process per component on the screen, whatever number of placements it has there: each
// placement's script runs in a Lua state of its own inside it. The placements of one component are
// the same author's code and already share its store and its backend, so they share a process too;
// different components never do (no component reads another's). One process rather than one per
// placement also starts one sandbox, not several, as the screen comes up.
//
// What a script says comes back to the overlay as checked values only -- its variables, what it
// keeps, its calls of the backend, the actions it asks for -- decoded by
// frontwire.h's strict decoder, each message length, count and rate held to a limit; a script that
// breaks any of them is ended and counted against its component. Three crashes or timeouts in a row
// and a component's frontend is not started again until the component changes, as for a backend; its
// markup still draws, with what the script last kept.
//
// keep(): what a placement's script keeps is written by the overlay, and nothing else, into its
// component's folder in the library as keep.data (componentdata.h's strict form, SYSTEM's alone, like
// the store beside it): a table by placement (its theme and its id within it, "<theme>/<instance>")
// of the names kept. At most kMaxKeptNames names and kMaxKeptBytes for one placement, kMaxKeptPlacements
// placements for one component. It goes when the component does; a placement that moves to another id
// (the theme copied, say) starts afresh, as it is the placement's own state on the screen.
#pragma once

#include <windows.h>

#include <condition_variable>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "animelogon/alcrender.h"
#include "animelogon/data.h"
#include "animelogon/frontwire.h"
#include "animelogon/luaenv.h"
#include "animelogon/sandbox.h"
#include "animelogon/skin.h"

namespace animelogon::front {

constexpr size_t kMaxPlacements = 32;           // placements one frontend process runs
constexpr size_t kMaxKeptNames = 16;            // names one placement keeps
constexpr size_t kMaxKeptBytes = 16 * 1024;     // what one placement keeps, as keep.data writes it
constexpr size_t kMaxKeptPlacements = 64;       // placements one component's keep.data holds
constexpr int kMaxActsPerSecond = 10;           // actions one placement may ask for
constexpr int kMaxCallsPerSecond = 20;          // calls of the backend one placement may make
constexpr int kMaxWritesPerSecond = 10;         // runs that write the Feed or the Store, of one placement
constexpr size_t kMaxOutstanding = 32;          // of them waiting for an answer at once
constexpr int kMaxMessagesPerSecond = 400;      // from one frontend process
constexpr size_t kMaxBytesPerSecond = 8ull * 1024 * 1024;
constexpr size_t kMaxModules = 64;
constexpr size_t kMaxModuleBytes = 512 * 1024;
constexpr size_t kMaxScriptBytes = 4 * 1024 * 1024;  // the script and its modules together

struct Limits {
    uint64_t memory = 16ull * 1024 * 1024;   // each placement's Lua state
    uint64_t job = 64ull * 1024 * 1024;      // the process, besides its placements' states
    uint64_t jobMost = 512ull * 1024 * 1024;
    int64_t instructions = 5'000'000;        // one run of a handler
    int cpuPercent = 20;
};

// --- the script ---------------------------------------------------------------------------------

// The frontend script of `component` (as parsed: `parsed`), installed in `directory`, as the screen
// starts it: its text, the file's line it starts on, its lib\ modules (administrators' files when
// `trusted`) and the hash its crashes are counted against in the health file (a changed script or
// module starts afresh). A built-in component's comes from its source as built in (components.h
// BuiltInSource), which imports nothing and has no modules. `problem` says why it cannot be started,
// if it cannot.
struct Script {
    std::string source;
    std::string alc;  // component.alc as installed, the files it imports in place
    int line = 1;
    std::wstring file;  // the file the script is in: empty for component.alc
    luaenv::Modules modules;
    std::wstring hash;
    std::wstring problem;
};
Script ReadScript(const alc::Component &parsed, const std::wstring &component, const std::wstring &directory, bool trusted);

// --- one frontend process ---------------------------------------------------------------------

class Host {
public:
    Host() = default;
    ~Host();
    Host(const Host &) = delete;
    Host &operator=(const Host &) = delete;

    // Starts `program` (frontend.exe) in the sandbox on a thread of its own, so the screen does not
    // wait, and sends it `start` once it runs; what is sent before then waits for it. The job's memory
    // makes room for `placements` placements.
    void Begin(const std::wstring &program, const Message &start, const Limits &limits, size_t placements);
    void Send(const Message &message);
    // What it has sent since this was last asked, in order.
    std::vector<Message> Take();
    enum class State { Starting, Running, Failed, Ended };
    // Failed: it could not be started (why). Ended: it ran and ended (ExitCode).
    State state() const;
    std::wstring why() const;
    DWORD ExitCode() const;
    DWORD id() const;
    // It sent something that is not a message of its own, too large, or too much too fast: it has
    // been ended.
    bool Broken() const;
    // Ends it now (waiting up to `ms` for it to end by itself), and its threads.
    void End(DWORD ms);

private:
    void Read();
    void Write();
    void Break();

    sandbox::Process process_;
    HANDLE read_ = nullptr, write_ = nullptr;  // our ends
    std::thread starter_, reader_, writer_;
    mutable std::mutex lock_;
    std::condition_variable wake_;
    std::deque<Message> inbox_;
    std::deque<std::string> outbox_;
    size_t queued_ = 0;
    bool started_ = false, failed_ = false, stopping_ = false, broken_ = false;
    std::wstring why_;
};

// --- one screen's frontend scripts ------------------------------------------------------------

// A placement of a component that has a frontend script.
struct Placement {
    size_t view = 0;              // the overlay's index for it (ComponentLayer)
    std::wstring component;       // the component's id
    std::wstring directory;       // where it is installed; for a built-in component, its data folder
    std::wstring instance, theme; // its id within its theme, and the theme
    std::shared_ptr<const alc::Instance> format2;
    std::map<std::wstring, std::wstring> values;  // its settings as settings.ini keeps them
};

// What the overlay is to do after a Tick.
struct Out {
    std::vector<size_t> vars;  // placements whose variables changed (Variables)
    struct Act {
        size_t view = 0;
        std::wstring action;   // checked: <permissions> declares it (alc::MayAct), within the rate
    };
    std::vector<Act> acts;
    // A call of the component's backend, for the overlay to make (the service runs the backend); its
    // answer goes back with Reply(id, ...).
    struct Call {
        uint64_t id = 0;
        size_t view = 0;
        std::wstring component, caller, function;
        std::vector<expr::Value> args;
    };
    std::vector<Call> calls;
    // Keys of a component's Feed and Store a placement's script set, for the overlay to hand to the
    // service (the one writer, which checks them).
    struct Write {
        size_t view = 0;
        std::wstring component;
        std::vector<Change> changes;
    };
    std::vector<Write> writes;
};

class Screen {
public:
    struct Options {
        std::wstring program;    // frontend.exe; by default beside this program
        bool trusted = true;     // the component's files must be administrators', keep.data SYSTEM's
        bool keep = true;        // keep.data is read and written
        std::wstring keepDir;    // where keep files go; empty: each component's folder (keep.data)
        std::wstring health;     // the file crashes are counted in; empty: none are
        Limits limits;
        std::function<double()> clock;  // seconds; the steady clock by default
        // What the scripts read as Locale: alc::LocaleValue of the lock screen's language (the
        // clock's) without a component; nil leaves them the language-less defaults.
        expr::Value locale;
        // The clock's format and style (zones::ClockValue), which Time.at writes its words in; nil:
        // the standard format of the Locale's language.
        expr::Value clockFormat;
        // A line about `component`'s frontend: what its scripts print, and (`notable`) the screen's
        // own words about it starting, failing and ending.
        std::function<void(const std::wstring &component, const std::wstring &line, bool notable)> log;
    };
    explicit Screen(Options options);
    ~Screen();
    Screen(const Screen &) = delete;
    Screen &operator=(const Screen &) = delete;

    // The screen shows these placements, who is at it: those new start, in a process of their
    // component's (started now, or already running). Called again whenever the layout changes.
    void Cover(bool locked, const std::wstring &user, const std::vector<Placement> &placements);
    // These placements leave the screen while it stays up, as the theme they are in gives way to
    // another: nothing more reaches their scripts, nor is anything they ask for done. Each gets its
    // last words -- what it keeps, and what it wrote to its component's store -- as Tick goes on; a
    // process whose placements all leave ends then, and one with others on the screen runs on with
    // those. A placement shown again later is a new one, which starts from what this one kept.
    void Leave(const std::vector<size_t> &views);

    // What happens on the screen:
    // a <button> of `view` calls a script function (skin::Call::script)
    void Event(size_t view, const std::wstring &function, const std::vector<expr::Value> &args);
    // a <slider> of `view` asks for `action` (press.h: name.set:N, name.step:+N); true when it binds
    // one of the script's variables, which then holds its new value at once (Variables)
    bool Bind(size_t view, const std::wstring &action);
    // a component's store as it is now; the data the scripts read; whether its backend is up; the
    // answer to a call (Out::Call); a signal from its backend for one placement (by its id and theme)
    // or, with `instance` empty, for all
    void Store(const std::wstring &component, const expr::Value &block);
    // the ids of a component's secrets filled in (Secret.<id>, whose :read() gives "" here)
    void Secrets(const std::wstring &component, const std::vector<std::wstring> &filled);
    void Data(const data::Snapshot &snapshot);
    void Ready(const std::wstring &component, bool ready);
    void Reply(uint64_t id, bool ok, const std::vector<expr::Value> &values, const std::wstring &why);
    void Signal(const std::wstring &component, const std::wstring &instance, const std::wstring &theme, const std::wstring &name,
                const expr::Value &value);

    // Takes what the scripts sent and keeps the times: once a frame.
    Out Tick();
    // The variables `view`'s markup reads, as its script last gave them (or as it last kept them), a
    // table; nil for a placement without a script.
    expr::Value Variables(size_t view) const;
    // Whether one of `views` has a script whose variables its markup reads, and which has not run yet: until
    // then the markup shows them empty, or as they were last kept.
    bool Starting(const std::vector<size_t> &views) const;
    // Whether any frontend process runs or is starting.
    bool Any() const;
    // Stops every process (a moment for its last words), and writes what they kept.
    void End();

private:
    struct View;
    struct Entry;
    struct CallRef {
        std::wstring component;
        size_t view = 0;
        uint64_t token = 0;
    };

    void Start(Entry &e);
    void Drop(Entry &e, size_t view);
    bool Over(const Entry &e) const;
    void Finish(Entry &e, Out &out);
    void Take(Entry &e, Message &m, Out &out);
    void Fail(Entry &e, const std::wstring &why);
    void Strike(Entry &e, const std::wstring &why);
    void Say(const std::wstring &component, const std::wstring &line, bool notable);
    void LoadKept(const std::wstring &component);
    void WriteKept(Entry &e);
    std::wstring KeepFile(const std::wstring &component) const;
    void Answer(Entry &e, size_t view, uint64_t token, const std::wstring &why);
    double Now() const;
    expr::Value DataFor(const Entry &e) const;
    static bool Within(double now, double *since, int *count, int most);

    Options options_;
    std::map<size_t, std::unique_ptr<View>> views_;
    std::map<std::wstring, std::unique_ptr<Entry>> entries_;
    // Those whose placements all left, until their processes have ended.
    std::vector<std::unique_ptr<Entry>> leaving_;
    // Each component's keep.data: as read when its first placement came up, and as written since.
    std::map<std::wstring, expr::Value> keepFiles_;
    std::map<uint64_t, CallRef> calls_;
    uint64_t nextCall_ = 0;
    std::map<std::wstring, expr::Value> stores_;
    std::map<std::wstring, std::vector<std::wstring>> secrets_;
    std::map<std::wstring, bool> ready_;
    std::optional<data::Snapshot> data_;
    bool locked_ = false, covered_ = false;
    std::wstring user_;
};

}  // namespace animelogon::front
