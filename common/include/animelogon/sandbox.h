// The shell AnimeLogon runs untrusted work in: the scene renderer (scene.exe), Lottie drawing at
// import, and a format 2 component's backend (backend.exe). A child is started from a restricted
// copy of the caller's own token -- privileges removed, Administrators made deny-only, low
// integrity -- inside a fresh AppContainer (by default with no capabilities: no network, no
// files or registry the container is not granted), on a private window station and desktop, in a
// job object that holds it to one process, a memory limit and optionally a share of the processor.
// It gets exactly the handles it is given and a plain environment.
//
// Whose token it is decides whose sandbox it is: the overlay and the service start children from
// SYSTEM's, the settings app and the signed-in person's agent from that person's.
//
// A child that is several processes (web.exe, which is Chromium's) is given a larger job: the
// processes it starts are in the same container, desktop and job, and the memory limit can hold
// the whole job rather than each process. What happens in the job -- a process ending with a
// crash, a limit reached -- is reported to the parent (Process::Events).
//
// One child cannot be in an AppContainer: the process that sends components' requests to this
// computer's own addresses (127.0.0.1, ::1, localhost), since Windows closes the loopback to every
// AppContainer. It runs without one (Options::container false), held by the token alone: besides
// the restrictions above, its token is restricted to Everyone, Users, Authenticated Users and
// RESTRICTED, so that what only the person's account may open -- their profile, their documents --
// stays shut to it. It is still on its own station and desktop, in its own job, at low integrity.
#pragma once

#include <windows.h>

#include <atomic>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace animelogon::sandbox {

// A security descriptor (SDDL) for what a parent shares with its sandboxed child -- file mappings,
// shared textures -- that SYSTEM, the parent's own account and AppContainers may use, the child
// only at low integrity.
std::wstring SharedSddl();

// Capabilities a container may be given (well-known SIDs). Only the probe tool and, later, the
// network process give any; a backend never has one.
constexpr const wchar_t *kInternetClient = L"S-1-15-3-1";
constexpr const wchar_t *kPrivateNetwork = L"S-1-15-3-3";  // privateNetworkClientServer

struct Options {
    std::wstring program;          // the executable's full path
    std::wstring arguments;        // after the quoted program on the command line
    std::vector<HANDLE> inherit;   // inheritable handles the child gets; it gets no others
    unsigned long long memory = 0; // the job's memory limit in bytes; 0: none
    int processes = 1;             // how many processes the job may hold at once
    bool memoryForWholeJob = false;  // `memory` holds all the job's processes together, not each
    int cpuPercent = 0;            // the most of the whole processor it may use, 1..100; 0: no cap
    // Directories the container may write in (and read). It is given them alone, for as long as it
    // runs; the parent removes them afterwards.
    std::vector<std::wstring> writable;
    std::vector<std::wstring> capabilities;  // SIDs as SDDL strings; empty: none
    // False: no AppContainer, a restricted token instead (see the top of this file). `capabilities`
    // and `writable` are then not taken.
    bool container = true;
    // The AppContainer profile is named <profile>.<pid>.<serial> and deleted again (SweepLeftovers
    // reads the maker's id from that name); the window station and desktop are named the same way
    // after their prefixes.
    std::wstring profile = L"AnimeLogon.Sandbox";
    std::wstring displayName = L"AnimeLogon", description = L"Isolated AnimeLogon process";
    std::wstring stationPrefix = L"AnimeLogonSandbox", desktopPrefix = L"Sandbox";
    DWORD priorityClass = 0;       // a creation flag such as BELOW_NORMAL_PRIORITY_CLASS; 0: normal
    // The child and its container are made on a thread of their own (making.h), and Process::Arrive says
    // when it is there: for a parent that must not wait.
    bool aside = false;
};

// The id of the process that made a profile of AnimeLogon's own form, AnimeLogon.<kind>.<pid>.<serial>
// in any case (Options::profile); 0 for any other name.
DWORD MakerOf(const std::wstring &profile);

// Making and deleting a profile needs services of Windows that start with it. Until they answer,
// Windows 11 has been seen to wait, and Windows 10 to refuse at once. This makes `call` again every tenth
// of a second while it says nobody answers, until the tick count `until` or until `*given` is set, and
// returns what it said last.
HRESULT OnceAnswered(const std::function<HRESULT()> &call, ULONGLONG until, const std::atomic<bool> *given = nullptr);

// Deletes the AppContainer profiles this account's processes left behind, and returns how many it
// deleted. A Process deletes its profile when it goes, but a process ended from outside -- the
// launcher ending an overlay or an agent when the console moves to another session, the watchdog,
// a crash, a shutdown -- never gets there, and each sandbox it had leaves its profile (a registry
// entry and a folder in the account's Packages) for good. Only names of AnimeLogon's own form whose
// maker no longer runs are deleted, so the sandboxes of processes still running keep theirs.
int SweepLeftovers();

// What the job has reported since it started.
struct JobEvents {
    int crashed = 0;          // processes that ended with an exception code (a crash, a failed CHECK)
    DWORD crashCode = 0;      // the last such exit code
    int processLimit = 0;     // a process could not start: the job holds as many as it may
    int memoryLimit = 0;      // memory refused: the limit was reached
};

class Process {
public:
    Process();
    ~Process();
    Process(const Process &) = delete;
    Process &operator=(const Process &) = delete;

    // Starts the child; false with `why` (which stage failed, and the error) when it could not be.
    // A Process starts one child once. With Options::aside, true means only that the child is being
    // made; the handles it inherits stay open until it has arrived, or the Process has ended.
    bool Start(const Options &options, std::wstring *why);
    // Non-blocking. A child made aside does not run until this has said once that it is here; false
    // ones that could not be made say why, as Start does.
    enum class Arrival { Waiting, Here, Failed };
    Arrival Arrive(std::wstring *why);
    bool Arriving() const { return birth_ != nullptr; }
    // Waits up to `ms` for the child to end, ends it if it has not, and lets go of it and its job. One
    // still being made is waited for, however long that takes, and ended without having run.
    // The station, desktop and profile go when the Process does.
    void End(DWORD ms);

    HANDLE process() const { return process_; }
    DWORD id() const { return id_; }
    bool Running() const;
    // Its exit code once it has ended; STILL_ACTIVE while it runs or never ran.
    DWORD ExitCode() const;
    // The most memory (commit) the child, or the whole job, has held at once so far; 0 when unknown.
    unsigned long long PeakMemory() const;
    // What the job has reported so far (non-blocking).
    JobEvents Events();
    // Suspends every process the job holds -- the child and those it started -- or resumes them:
    // nothing in them runs, not a timer, until they are resumed. False when one could not be.
    bool Suspend(bool suspend);

private:
    struct Birth;  // what making the child uses, until it has arrived
    std::unique_ptr<Birth> birth_;
    HANDLE process_ = nullptr, job_ = nullptr, port_ = nullptr;
    JobEvents events_;
    bool started_ = false;
    DWORD id_ = 0;
    HDESK desktop_ = nullptr;
    HWINSTA station_ = nullptr;
    std::wstring profile_;
};

}  // namespace animelogon::sandbox
