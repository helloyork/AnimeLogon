// Making a process without waiting for it.
//
// CreateProcess answers within milliseconds, except while Windows is starting: then it has been seen
// to hold a program on another drive than Windows' own for ten seconds and more, and so has making a
// sandbox's container (sandbox.cpp), wherever the program is. A lock screen that waited would neither
// draw nor answer a key meanwhile, so a plugin's engine, web.exe and scene.exe are made on a thread of
// their own.
//
// The process is made suspended: nothing of it runs before its owner has taken it and resumed it, and
// one nobody takes is ended without having run. Whatever `make` uses -- handles the process inherits,
// the attribute list, the job -- has to stay as it is until Pending() is false.
#pragma once

#include <windows.h>

#include <atomic>
#include <functional>
#include <thread>

namespace animelogon {

class Making {
public:
    // Makes the process, suspended. False when it could not be, with the reason in GetLastError.
    using Make = std::function<bool(PROCESS_INFORMATION *)>;

    Making() = default;
    ~Making() { End(); }
    Making(const Making &) = delete;
    Making &operator=(const Making &) = delete;

    // Runs `make`: `aside`, on a thread of its own, and this returns at once; otherwise here. Once.
    void Begin(Make make, bool aside);
    // Still being made.
    bool Pending() const { return begun_ && !done_.load(std::memory_order_acquire); }
    // Waits until it is made, and hands it over with its handles: true once, when there is a process.
    // False, with `error`, when it could not be made.
    bool Take(PROCESS_INFORMATION *process, DWORD *error);
    // Waits for a process still being made, and ends one that was never taken.
    void End();

private:
    void Run(const Make &make);

    std::thread thread_;
    std::atomic<bool> done_{false};
    bool begun_ = false;
    PROCESS_INFORMATION process_{};
    DWORD error_ = 0;
};

}  // namespace animelogon
