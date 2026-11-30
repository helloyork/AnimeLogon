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
#pragma once

#include <windows.h>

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
    int cpuPercent = 0;            // the most of the whole processor it may use, 1..100; 0: no cap
    std::vector<std::wstring> capabilities;  // SIDs as SDDL strings; empty: none
    // The AppContainer profile is named <profile>.<pid>.<serial> and deleted again; the window
    // station and desktop are named the same way after their prefixes.
    std::wstring profile = L"AnimeLogon.Sandbox";
    std::wstring displayName = L"AnimeLogon", description = L"Isolated AnimeLogon process";
    std::wstring stationPrefix = L"AnimeLogonSandbox", desktopPrefix = L"Sandbox";
    DWORD priorityClass = 0;       // a creation flag such as BELOW_NORMAL_PRIORITY_CLASS; 0: normal
};

class Process {
public:
    Process() = default;
    ~Process();
    Process(const Process &) = delete;
    Process &operator=(const Process &) = delete;

    // Starts the child; false with `why` (which stage failed, and the error) when it could not be.
    // A Process starts one child once.
    bool Start(const Options &options, std::wstring *why);
    // Waits up to `ms` for the child to end, ends it if it has not, and lets go of it and its job.
    // The station, desktop and profile go when the Process does.
    void End(DWORD ms);

    HANDLE process() const { return process_; }
    DWORD id() const { return id_; }
    bool Running() const;
    // Its exit code once it has ended; STILL_ACTIVE while it runs or never ran.
    DWORD ExitCode() const;

private:
    HANDLE process_ = nullptr, job_ = nullptr;
    DWORD id_ = 0;
    HDESK desktop_ = nullptr;
    HWINSTA station_ = nullptr;
    std::wstring profile_;
};

}  // namespace animelogon::sandbox
