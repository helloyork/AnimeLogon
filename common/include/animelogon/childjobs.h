// The job objects this process keeps its child processes in, listed so that a process about to be
// ended in a hurry can end them first.
//
// Every child -- a sandboxed renderer, a web page's browser, a plugin's engine -- runs in a job of
// its own that kills it when the job's last handle closes. A process ended from outside (its
// watchdog, TerminateProcess) closes its handles only at the very end, after Windows has let go of
// its threads and its memory, which on a graphics driver catching up can take many seconds: until
// then a page keeps drawing and an engine's window keeps showing. The overlay's watchdog ends them
// at once instead (EndAll), before it ends itself.
#pragma once

#include <windows.h>

namespace animelogon::childjobs {

// Lists `job` from when it is made. Let it go again before closing the handle.
void Hold(HANDLE job);
void Let(HANDLE job);

// Ends the processes of every listed job, without waiting for them to go. Never waits for a thread
// that is changing the list beyond `budgetMs`: one stuck there leaves the jobs to close with this
// process. Returns how many jobs were ended.
int EndAll(DWORD budgetMs);

}  // namespace animelogon::childjobs
