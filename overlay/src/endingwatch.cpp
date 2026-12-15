#include "endingwatch.h"

#include <winternl.h>

#include <algorithm>
#include <iterator>
#include <vector>

#include "animelogon/text.h"

namespace endingwatch {
namespace {

// What NtQuerySystemInformation(SystemProcessInformation) returns for each process, followed by one
// of the second for each of its threads. winternl.h leaves most of the first unnamed.
struct ThreadInfo {
    LARGE_INTEGER kernelTime, userTime, createTime;
    ULONG waitTime;
    PVOID startAddress;
    struct {
        HANDLE process, thread;
    } clientId;
    LONG priority, basePriority;
    ULONG contextSwitches, threadState, waitReason;
};
struct ProcessInfo {
    ULONG nextEntryOffset, numberOfThreads;
    LARGE_INTEGER workingSetPrivateSize;
    ULONG hardFaultCount, numberOfThreadsHighWatermark;
    ULONGLONG cycleTime;
    LARGE_INTEGER createTime, userTime, kernelTime;
    UNICODE_STRING imageName;
    LONG basePriority;
    HANDLE uniqueProcessId, inheritedFromUniqueProcessId;
    ULONG handleCount, sessionId;
    ULONG_PTR uniqueProcessKey;
    SIZE_T peakVirtualSize, virtualSize;
    ULONG pageFaultCount;
    SIZE_T peakWorkingSetSize, workingSetSize, quotaPeakPagedPoolUsage, quotaPagedPoolUsage, quotaPeakNonPagedPoolUsage,
        quotaNonPagedPoolUsage, pagefileUsage, peakPagefileUsage, privatePageCount;
    LARGE_INTEGER readOperationCount, writeOperationCount, otherOperationCount, readTransferCount, writeTransferCount,
        otherTransferCount;
};
static_assert(sizeof(void *) != 8 || (sizeof(ProcessInfo) == 0x100 && sizeof(ThreadInfo) == 0x50),
              "the layouts Windows uses on 64-bit systems");

constexpr ULONG kTerminated = 4;  // KTHREAD_STATE Terminated
constexpr ULONG kWaiting = 5;     // KTHREAD_STATE Waiting
constexpr LONG kInfoLengthMismatch = (LONG)0xC0000004;

using Query = LONG(NTAPI *)(ULONG, PVOID, ULONG, PULONG);

uint64_t MiB(uint64_t bytes) { return bytes >> 20; }

}  // namespace

Look LookAt(DWORD pid) {
    Look look;
    static const Query query = [] {
        const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
        return ntdll ? reinterpret_cast<Query>(GetProcAddress(ntdll, "NtQuerySystemInformation")) : nullptr;
    }();
    if (!query) return look;
    constexpr ULONG kSystemProcessInformation = 5;
    std::vector<unsigned char> buffer(1 << 20);
    LONG status = 0;
    for (int i = 0; i < 4; ++i) {
        ULONG needed = 0;
        status = query(kSystemProcessInformation, buffer.data(), (ULONG)buffer.size(), &needed);
        if (status != kInfoLengthMismatch) break;
        buffer.resize(std::max<size_t>(buffer.size() * 2, needed + (64 << 10)));
    }
    if (status < 0) return look;
    for (size_t at = 0; at + sizeof(ProcessInfo) <= buffer.size();) {
        const auto *p = reinterpret_cast<const ProcessInfo *>(buffer.data() + at);
        if ((DWORD)(ULONG_PTR)p->uniqueProcessId == pid) {
            look.listed = true;
            look.workingSet = p->workingSetSize;
            look.privateBytes = p->privatePageCount;
            look.handles = p->handleCount;
            const auto *t = reinterpret_cast<const ThreadInfo *>(p + 1);
            const ThreadInfo *oldest = nullptr;
            for (ULONG i = 0; i < p->numberOfThreads; ++i) {
                if ((const unsigned char *)(t + i + 1) > buffer.data() + buffer.size()) break;
                if (t[i].threadState != kTerminated) ++look.threads;
                if (!oldest || t[i].createTime.QuadPart < oldest->createTime.QuadPart) oldest = &t[i];
            }
            if (oldest) {
                look.mainThere = true;
                look.mainState = oldest->threadState;
                look.mainWait = oldest->waitReason;
                look.mainKernelSeconds = (double)oldest->kernelTime.QuadPart / 1e7;
            }
            break;
        }
        if (!p->nextEntryOffset) break;
        at += p->nextEntryOffset;
    }
    return look;
}

std::wstring StateName(ULONG state, ULONG wait) {
    static const wchar_t *const kStates[] = {L"initialized", L"ready",      L"running",       L"standby",
                                             L"terminated",  L"waiting",    L"in transition", L"ready",
                                             L"waiting",     L"swapped out"};
    static const wchar_t *const kWaits[] = {
        L"Executive",      L"FreePage",       L"PageIn",          L"PoolAllocation", L"DelayExecution", L"Suspended",
        L"UserRequest",    L"WrExecutive",    L"WrFreePage",      L"WrPageIn",       L"WrPoolAllocation", L"WrDelayExecution",
        L"WrSuspended",    L"WrUserRequest",  L"WrEventPair",     L"WrQueue",        L"WrLpcReceive",   L"WrLpcReply",
        L"WrVirtualMemory", L"WrPageOut",     L"WrRendezvous",    L"WrKeyedEvent",   L"WrTerminated",   L"WrProcessInSwap",
        L"WrCpuRateControl", L"WrCalloutStack", L"WrKernel",      L"WrResource",     L"WrPushLock",     L"WrMutex",
        L"WrQuantumEnd",   L"WrDispatchInt",  L"WrPreempted",     L"WrYieldExecution", L"WrFastMutex",  L"WrGuardedMutex",
        L"WrRundown",      L"WrAlertByThreadId", L"WrDeferredPreempt", L"WrPhysicalFault", L"WrIoRing", L"WrMdlCache"};
    std::wstring s = state < std::size(kStates) ? kStates[state] : animelogon::Format(L"state %lu", state);
    if (state == kWaiting)
        s += L" (" + (wait < std::size(kWaits) ? std::wstring(kWaits[wait]) : animelogon::Format(L"reason %lu", wait)) + L")";
    return s;
}

std::wstring Describe(const Look &look) {
    if (!look.listed) return L"no longer listed by Windows";
    std::wstring s = animelogon::Format(L"%d thread(s) left", look.threads);
    if (look.mainThere)
        s += animelogon::Format(L", the main one %s with %.1f s in the kernel", StateName(look.mainState, look.mainWait).c_str(),
                                look.mainKernelSeconds);
    s += animelogon::Format(L"; %llu MiB in memory, %llu MiB its own, %lu handles", MiB(look.workingSet), MiB(look.privateBytes),
                            look.handles);
    return s;
}

std::wstring Watch::Begin(DWORD pid, ULONGLONG at, const Look &look) {
    pid_ = pid;
    began_ = said_ = at ? at : 1;
    noThreads_ = 0;
    privateAtBegin_ = look.privateBytes;
    return animelogon::Format(L"launcher: overlay %lu is ending, by its watchdog -- %s", pid, Describe(look).c_str());
}

std::wstring Watch::Observe(ULONGLONG at, const Look &look) {
    if (!began_) return L"";
    const double since = (double)(at - began_) / 1000.0;
    if (!noThreads_ && look.listed && look.threads == 0) {
        noThreads_ = at;
        said_ = at;
        return animelogon::Format(L"launcher: overlay %lu has no thread left %.1f s after its watchdog; Windows is letting go of "
                                  L"the rest -- %s",
                                  pid_, since, Describe(look).c_str());
    }
    if (at - said_ < kSayMs) return L"";
    said_ = at;
    return animelogon::Format(L"launcher: overlay %lu still ending %.1f s after its watchdog -- %s", pid_, since, Describe(look).c_str());
}

std::wstring Watch::Ended(ULONGLONG at) {
    if (!began_) return L"";
    const double whole = (double)(at - began_) / 1000.0;
    std::wstring s;
    if (noThreads_)
        s = animelogon::Format(L"launcher: overlay %lu took %.1f s to end after its watchdog: %.1f s for its threads to go, %.1f s "
                               L"more for Windows to let go of its memory (%llu MiB its own) and handles",
                               pid_, whole, (double)(noThreads_ - began_) / 1000.0, (double)(at - noThreads_) / 1000.0,
                               MiB(privateAtBegin_));
    else
        s = animelogon::Format(L"launcher: overlay %lu took %.1f s to end after its watchdog (looked at every %llu ms)", pid_, whole,
                               kLookMs);
    *this = Watch{};
    return s;
}

}  // namespace endingwatch
