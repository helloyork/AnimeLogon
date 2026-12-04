// The parent's side of format 2 components' backends: reading a component's backend script from the
// library, starting backend.exe for it in the sandbox (Host), and keeping the backends of one screen
// -- one identity -- running for as long as they should (Manager).
//
// Two parents run backends, each from its own token, so each backend is sandboxed as whoever started
// it (sandbox.h):
//   the start-up screen   the service (SYSTEM): nobody is signed in at the console; no network ever
//   a lock screen         the signed-in person's agent: their computer is locked
// One process per component, whatever number of placements it has. A screen's backends start as
// the screen comes up, end kLinger seconds after it goes away and are used again if it comes back
// before; a screen of another identity never uses them. A backend that crashes or runs too long
// three times in a row is not started again until the component changes (the service counts).
#pragma once

#include <windows.h>

#include <condition_variable>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "animelogon/alc.h"
#include "animelogon/backendwire.h"
#include "animelogon/luaenv.h"
#include "animelogon/sandbox.h"

namespace animelogon::backend {

// --- the script -------------------------------------------------------------------------------

constexpr size_t kMaxModules = 64;
constexpr size_t kMaxModuleBytes = 512 * 1024;     // a lib\ module
constexpr size_t kMaxScriptBytes = 4 * 1024 * 1024;  // the script and its modules together

struct Script {
    alc::Component component;     // as parsed, for its settings
    std::string source;           // the backend script, UTF-8
    int line = 1;                 // the file's line it starts on
    std::wstring file;            // that file: empty for component.alc, or one it imports
    luaenv::Modules modules;      // lib\<name>.lua by name
    std::wstring hash;            // of component.alc as read, imports in place, so a component that changed is known
    std::string alc;              // component.alc as read, every import in place, which the backend reads again
};

// Reads the backend of the component in `directory`: its component.alc and lib\ modules, each an
// administrator's file (secure::IsTrusted) when `trusted`. False with `why` when it has no backend: no
// script of its own and no <fetch> (alc::HasBackend).
bool LoadScript(const std::wstring &directory, bool trusted, Script *out, std::wstring *why);
// Adds a line to a backend's log `file`, with the time; past `cap` bytes the file moves to <file>.old
// (replacing the one before) and a new one starts.
constexpr size_t kLogCap = 256 * 1024;
void AppendLog(const std::wstring &file, const std::wstring &line, size_t cap = kLogCap);
// How fast what one backend prints is written down by its parent -- the service on the start-up
// screen, to its own disk. The script's runtime cuts a run short after kMaxLogLines, but a sandbox
// broken into sends what it likes, so the parent keeps a pace of its own: past kLinesPerSecond in one
// second the rest of that second's lines are left out, with one line saying so in their place; and a
// line is cut at kMaxLine characters (what a script prints is at most 4096 bytes, luaenv.cpp).
class LogPace {
public:
    static constexpr int kLinesPerSecond = 200;
    static constexpr size_t kMaxLine = 4096;
    enum class Verdict {
        Write,  // the line
        Say,    // the line that says the rest of this second's are left out, instead of this one
        Drop,   // nothing
    };
    // One more line at `now`, in seconds.
    Verdict Next(double now);
    // `line` cut to kMaxLine characters, a surrogate pair kept whole.
    static void Cut(std::wstring *line);

private:
    double since_ = -1e300;  // the second lines are counted in
    int lines_ = 0;
};
// The line a component's log gets when its backend or its frontend scripts fail -- crash, or run or
// wait too long: what the health files count (Health). `side` is "backend" or "frontend"; `inRow` how
// many in a row that makes, 0 where the writer does not count them (the agent: the service counts).
//   backend failure (2 in a row): a call was not answered within 10 seconds
// The settings app finds a component's last crash by these lines (ReadFailureLine).
std::wstring FailureLine(const std::wstring &side, int inRow, const std::wstring &why);
struct LoggedFailure {
    std::wstring when;  // the line's time as AppendLog writes it, 2026-11-30 10:12:03.456
    std::wstring side;  // backend, frontend
    int inRow = 0;      // 0 when the line does not say
    std::wstring why;
};
// One whole line of a log AppendLog wrote, read as a FailureLine; false for any other line. A script's
// own output is never mistaken for one unless it starts with the same words.
bool ReadFailureLine(std::wstring_view line, LoggedFailure *out);
// The placement's settings as its markup reads them, from the values settings.ini keeps: what its
// scripts read as Settings and as Instances[i].settings, and what fetch addresses take their values
// from. A setting at the top level by its id, a group as a table of its settings by their own ids
// (Settings.layout.rows), a default that follows another setting with that setting's value in effect
// (alc::SettingsTable), and a place named in `language` (alcplaces.h NamedPlaces; a locale name, as
// Locale.language says it; English where empty).
expr::Value SettingsOf(const alc::Component &component, const std::map<std::wstring, std::wstring> &values,
                       std::wstring_view language = {});

// --- how a component's backend has fared --------------------------------------------------------

// Crashes and timeouts in a row, by component, kept in a file (the service's backend-health.ini:
// "<id>=<count>,<hash>" a line) so that they count across screens and restarts. At kStrikes the
// component's backend is not started again until its component.alc changes (another hash).
class Health {
public:
    static constexpr int kStrikes = 3;
    // `trusted`: the file must be an administrator's (the service's own); tests use a plain one.
    Health(std::wstring file, bool trusted) : file_(std::move(file)), trusted_(trusted) {}
    void Load();
    // One more strike for `component` as it is now (`hash`); how many in a row now.
    int Strike(const std::wstring &component, const std::wstring &hash);
    // It ran and ended without one: the count starts again.
    void Clean(const std::wstring &component);
    // Whether it is not to be started: kStrikes of the component as it is now.
    bool Disabled(const std::wstring &component, const std::wstring &hash);
    // How many in a row the file holds for `component` (0 for none), and of which component.alc.
    int Strikes(const std::wstring &component, std::wstring *hash = nullptr) const;

private:
    void Save();
    struct Entry {
        int strikes = 0;
        std::wstring hash;
    };
    std::wstring file_;
    bool trusted_ = true;
    std::map<std::wstring, Entry> entries_;
    std::wstring saved_;
};

// --- one backend process ----------------------------------------------------------------------

struct Limits {
    uint64_t memory = 64ull * 1024 * 1024;       // the script's own allocations
    uint64_t job = 192ull * 1024 * 1024;         // the whole process
    int64_t instructions = luaenv::kDefaultInstructions;
    int cpuPercent = 25;
};

class Host {
public:
    Host() = default;
    ~Host();
    Host(const Host &) = delete;
    Host &operator=(const Host &) = delete;

    // Starts `program` (backend.exe) in the sandbox and sends it `start`.
    bool Start(const std::wstring &program, const Message &start, const Limits &limits, std::wstring *why);
    // Queued and written on a thread of its own: a backend that stops reading holds nothing up.
    void Send(const Message &message);
    // What it has sent since this was last asked, in order.
    std::vector<Message> Take();
    bool Running() const { return process_.Running(); }
    DWORD ExitCode() const { return process_.ExitCode(); }
    DWORD id() const { return process_.id(); }
    // It sent something that is not a message, or too much: it has been ended.
    bool Broken() const;
    // Ends it now (waiting up to `ms` for it to end by itself), and its threads.
    void End(DWORD ms);

private:
    void Read();
    void Write();

    sandbox::Process process_;
    HANDLE read_ = nullptr, write_ = nullptr;  // our ends
    std::thread reader_, writer_;
    mutable std::mutex lock_;
    std::condition_variable wake_;
    std::deque<Message> inbox_;
    std::deque<std::string> outbox_;
    size_t queued_ = 0;
    bool stopping_ = false, broken_ = false;
};

// --- one screen's backends --------------------------------------------------------------------

// What a screen asks to run: a component, its blocks as they are, its placements there.
struct Run {
    std::wstring component;
    std::wstring directory;  // where it is installed; for a built-in component, its data folder
    expr::Value store, priv;
    std::vector<Instance> instances;
    bool network = false;               // its backend may use the network (a lock screen's only)
    SecretValues secrets;               // its secrets filled in, with their values (Secret.<id>)
    expr::Value locale;                 // what its script reads as Locale (Message::locale)
    expr::Value clock;                  // the clock's format and style, for Time.at (Message::clock)
};

// The backend of the component a screen runs: a built-in component's from its source as built in
// (components.h BuiltInSource), which imports nothing and has no lib modules; any other's from
// `run.directory`, as LoadScript reads it.
bool LoadScript(const Run &run, bool trusted, Script *out, std::wstring *why);

class Manager {
public:
    struct Options {
        bool locked = false;           // a person's lock screen, or the start-up screen
        std::wstring user;             // session.user while locked
        std::wstring program;          // backend.exe; by default beside this program
        bool trusted = true;           // the library's files must be administrators'
        Limits limits;
        double linger = 60;            // seconds a backend outlives its screen
        double queue = 3;              // seconds a call waits for a backend that is starting
        double timeout = 10;           // seconds a call waits for its answer
        double stop = 5;               // seconds on_stop has
        std::function<double()> clock; // seconds; the steady clock by default
        // Where a backend's network requests go (Fetch, WsOpen, WsSend, WsClose), with the component
        // it is for; also told, as a Stopped, when a component's backend has ended, so that its
        // sockets close. Without it -- the start-up screen's -- every request is answered nil,
        // "offline" here and no backend is told it may use the network.
        std::function<void(const std::wstring &component, const Message &)> net;
    };
    // `report` gets, in order: Picture (one a backend made, before the Write that names it), Write (a
    // backend's), Reply (to a call), Signal (for its frontend scripts),
    // Ready (whether a component's
    // backend is up), Strike (it crashed or ran too long), Clean (it ended having done neither), Log
    // (`ok`: the manager's own words about a backend starting or ending; otherwise what it printed),
    // Emit (an event it emitted on a channel, for the service to keep for listeners).
    Manager(Options options, std::function<void(const Message &)> report);
    ~Manager();

    // The screen is up with these components on it: those not running start, those running get
    // their placements again; any other running one is no longer on the screen and lingers.
    void Cover(const std::vector<Run> &runs);
    // The screen went away: every backend lingers.
    void Uncover();
    // Ends every backend now (each still gets its on_stop), or only `component`'s.
    void StopAll();
    void StopOne(const std::wstring &component);
    // A call from a placement; the answer comes as a Reply with `id`.
    void Call(uint64_t id, const std::wstring &component, const std::wstring &function, const std::vector<expr::Value> &args,
              const std::wstring &caller);
    // A block of `component` changed elsewhere, or the service refused its backend's write.
    void Changed(const std::wstring &component, Block block, const std::vector<Change> &changes, Source from);
    void Refused(const std::wstring &component, Block block, const expr::Value &whole, const std::wstring &why);
    // Takes what the backends sent and keeps the times: as often as one likes.
    void Tick();
    // Hands `component`'s backend what the network answered (Fetched, WsMessage, WsClosed), if it
    // still runs.
    void Deliver(const std::wstring &component, const Message &message);
    // The component's secrets filled in now, with their values, for Secret.<id>.
    void Secrets(const std::wstring &component, const SecretValues &secrets);
    // Whether any backend runs, and whether `component`'s is up.
    bool Any() const { return !entries_.empty(); }
    bool Ready(const std::wstring &component) const;

private:
    struct Waiting {
        uint64_t id = 0;
        std::wstring function, caller;
        std::vector<expr::Value> args;
        double since = 0;
    };
    struct Entry {
        enum class State { Starting, Ready, Stopping, Dead } state = State::Starting;
        std::unique_ptr<Host> host;
        alc::Component component;
        std::vector<Instance> instances;
        double lingerUntil = 0;  // 0: on the screen
        double stopBy = 0;
        std::deque<Waiting> queued;          // until it is ready
        std::map<uint64_t, double> sent;     // calls it has, since when
        bool struck = false, said = false;   // a strike in its life; its failure already reported
        double writesSince = 0;              // the second its writes are counted in
        int writes = 0;
        SecretValues secrets;                // its secrets, as it was last told
        double signalsSince = 0;             // and its signals
        int signals = 0;
        double picturesSince = 0;            // and the pictures it made
        int pictures = 0;
        LogPace logs;                        // and the lines it printed
    };

    void Start(const Run &run);
    void Report(Kind kind, const std::wstring &component, const std::wstring &text = {});
    void Answer(uint64_t id, const std::wstring &component, const std::wstring &why);
    void Fail(const std::wstring &component, Entry &e, const std::wstring &why);
    void Strike(const std::wstring &component, Entry &e, const std::wstring &why);
    void Stop(Entry &e);
    void Gone(const std::wstring &component);
    double Now() const;

    Options options_;
    std::function<void(const Message &)> report_;
    std::map<std::wstring, Entry> entries_;
};

}  // namespace animelogon::backend
