// How an overlay's ending went, as the launcher sees it from outside (launcher.cpp).
//
// The overlay's watchdog takes the screen off and ends its own process (overlaywatchdog.cpp, screenoff.h),
// after which nothing of the overlay runs to say what happens next. Windows still has to let its
// threads go -- one waiting inside the graphics driver goes only when that wait returns -- and then
// its memory and handles, which on a graphics card far behind took 10 and 29 s in a virtual machine.
// The launcher, told of the ending (events::kEnding), looks at the process a few times a second until
// it has gone and logs where it was: how many threads were left, what the main one was waiting for,
// how much memory and how many handles it still had.
#pragma once

#include <windows.h>

#include <cstdint>
#include <string>

namespace endingwatch {

// One look at a process.
struct Look {
    bool listed = false;  // Windows listed the process at all
    int threads = 0;      // threads not yet terminated
    // The main thread (the oldest one still listed): its scheduling state and what it waits for, as
    // Windows numbers them (KTHREAD_STATE, KWAIT_REASON), and its time in the kernel so far.
    bool mainThere = false;
    ULONG mainState = 0, mainWait = 0;
    double mainKernelSeconds = 0;
    uint64_t workingSet = 0, privateBytes = 0;
    ULONG handles = 0;
};

// Looks at process `pid` (one look at every process's threads, so a few milliseconds).
Look LookAt(DWORD pid);

// What a look says, for the log: "2 thread(s) left, the main one waiting (Executive) with 1.2 s in
// the kernel; 1898 MiB in memory, 920 MiB its own, 812 handles".
std::wstring Describe(const Look &look);

// The names Windows gives a thread's state and the reason it waits; a number for one not known.
std::wstring StateName(ULONG state, ULONG wait);

class Watch {
public:
    // Overlay `pid` said at `at` (ms) that it was ending.
    std::wstring Begin(DWORD pid, ULONGLONG at, const Look &look);
    bool Ending() const { return began_ != 0; }
    DWORD Pid() const { return pid_; }
    // A later look, at `at`: a line to log when the last thread has gone and every kSayMs while it
    // waits, else empty.
    std::wstring Observe(ULONGLONG at, const Look &look);
    // The process has gone, seen at `at`: how long each part of its ending took.
    std::wstring Ended(ULONGLONG at);

    static constexpr ULONGLONG kLookMs = 250;  // how often the launcher looks while it ends
    static constexpr ULONGLONG kSayMs = 2000;  // how often a long ending is logged

private:
    DWORD pid_ = 0;
    ULONGLONG began_ = 0, said_ = 0, noThreads_ = 0;
    uint64_t privateAtBegin_ = 0;
};

}  // namespace endingwatch
