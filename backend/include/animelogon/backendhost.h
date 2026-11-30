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
    luaenv::Modules modules;      // lib\<name>.lua by name
    std::wstring hash;            // of component.alc, so a component that changed is known
};

// Reads the backend of the component in `directory`: its component.alc and lib\ modules, each an
// administrator's file (secure::IsTrusted) when `trusted`. False with `why` when it has no backend.
bool LoadScript(const std::wstring &directory, bool trusted, Script *out, std::wstring *why);
// The placement's settings as its markup reads them (alc::ValueOf), from the values settings.ini
// keeps.
expr::Value SettingsOf(const alc::Component &component, const std::map<std::wstring, std::wstring> &values);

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
    std::wstring directory;  // where it is installed
    expr::Value store, priv;
    std::vector<Instance> instances;
};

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
    };
    // `report` gets, in order: Write (a backend's), Reply (to a call), Ready (whether a component's
    // backend is up), Strike (it crashed or ran too long), Clean (it ended having done neither), Log.
    Manager(Options options, std::function<void(const Message &)> report);
    ~Manager();

    // The screen is up with these components on it: those not running start, those running get
    // their placements again; any other running one is no longer on the screen and lingers.
    void Cover(const std::vector<Run> &runs);
    // The screen went away: every backend lingers.
    void Uncover();
    // Ends every backend now (each still gets its on_stop).
    void StopAll();
    // A call from a placement; the answer comes as a Reply with `id`.
    void Call(uint64_t id, const std::wstring &component, const std::wstring &function, const std::vector<expr::Value> &args,
              const std::wstring &caller);
    // A block of `component` changed elsewhere, or the service refused its backend's write.
    void Changed(const std::wstring &component, Block block, const std::vector<Change> &changes, Source from);
    void Refused(const std::wstring &component, Block block, const expr::Value &whole, const std::wstring &why);
    // Takes what the backends sent and keeps the times: as often as one likes.
    void Tick();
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
    };

    void Start(const Run &run);
    void Report(Kind kind, const std::wstring &component, const std::wstring &text = {});
    void Answer(uint64_t id, const std::wstring &component, const std::wstring &why);
    void Fail(const std::wstring &component, Entry &e, const std::wstring &why);
    void Strike(const std::wstring &component, Entry &e, const std::wstring &why);
    void Stop(Entry &e);
    double Now() const;

    Options options_;
    std::function<void(const Message &)> report_;
    std::map<std::wstring, Entry> entries_;
};

}  // namespace animelogon::backend
