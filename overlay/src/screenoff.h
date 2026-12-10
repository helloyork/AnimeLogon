// Takes everything this process puts on the screen off it, without the threads that own it -- for
// the watchdog, which runs when the main thread is stuck (overlay.cpp).
//
// A process ended with TerminateProcess keeps its windows until each thread that owns some has
// gone, and a thread waiting inside the graphics driver goes only when that wait returns, however
// long a card far behind takes: the last frame would stay on the glass over the password box until
// then. Two things take the screen off at once instead:
// - Cloaking the process's windows (DWMWA_CLOAK): the desktop window manager stops showing a cloaked
//   window from its next frame on. Setting it needs no message to the window's thread, so a thread
//   that will never answer does not hold it up.
// - Ending the child processes (childjobs.h): a plugin's engine draws its own window beneath ours,
//   which would otherwise show until this process's handles close, last of all.
#pragma once

#include <windows.h>

namespace screenoff {

struct Result {
    int windows = 0;  // windows cloaked
    int failed = 0;   // visible windows the window manager would not cloak
    int jobs = 0;     // jobs whose processes were ended
    double ms = 0;    // how long it took
};

// Cloaks this process's visible top-level windows on the calling thread's desktop and ends the
// processes of its jobs. It waits for no other thread, but a few milliseconds for one changing the
// list of jobs.
Result Now();

}  // namespace screenoff
