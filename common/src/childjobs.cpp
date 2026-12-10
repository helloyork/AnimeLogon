#include "animelogon/childjobs.h"

#include <algorithm>
#include <vector>

namespace animelogon::childjobs {
namespace {
// Held only to add or remove a handle, and while EndAll goes through the list: never across a wait.
SRWLOCK g_lock = SRWLOCK_INIT;
std::vector<HANDLE> &Jobs() {
    static std::vector<HANDLE> jobs;
    return jobs;
}
}  // namespace

void Hold(HANDLE job) {
    if (!job) return;
    AcquireSRWLockExclusive(&g_lock);
    Jobs().push_back(job);
    ReleaseSRWLockExclusive(&g_lock);
}

void Let(HANDLE job) {
    if (!job) return;
    AcquireSRWLockExclusive(&g_lock);
    auto &jobs = Jobs();
    jobs.erase(std::remove(jobs.begin(), jobs.end(), job), jobs.end());
    ReleaseSRWLockExclusive(&g_lock);
}

int EndAll(DWORD budgetMs) {
    // Shared: a handle in the list stays open while this holds it, since Let comes before CloseHandle.
    const ULONGLONG until = GetTickCount64() + budgetMs;
    while (!TryAcquireSRWLockShared(&g_lock)) {
        if (GetTickCount64() >= until) return 0;
        Sleep(1);
    }
    int ended = 0;
    for (HANDLE job : Jobs())
        if (TerminateJobObject(job, 0)) ++ended;
    ReleaseSRWLockShared(&g_lock);
    return ended;
}

}  // namespace animelogon::childjobs
