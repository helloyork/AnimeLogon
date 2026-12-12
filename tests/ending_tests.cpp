// The overlay's watchdog ending the process: what takes the screen off without the stuck main thread
// (overlay/src/screenoff.h), the child processes' jobs it ends first (animelogon/childjobs.h), and how
// the launcher watches the process go (overlay/src/endingwatch.h).
#include <windows.h>
#include <dwmapi.h>

#include <string>

#include "animelogon/childjobs.h"
#include "check.h"
#include "endingwatch.h"
#include "screenoff.h"

namespace {

// A program of Windows' own that waits for input that never comes: started suspended, it runs
// nothing at all until ended.
PROCESS_INFORMATION StartSuspended() {
    wchar_t system[MAX_PATH]{};
    GetSystemDirectoryW(system, MAX_PATH);
    std::wstring line = L"\"" + std::wstring(system) + L"\\cmd.exe\" /c exit";
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    CreateProcessW(nullptr, line.data(), nullptr, nullptr, FALSE, CREATE_SUSPENDED | CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    return pi;
}

// A window of this process on a thread that never looks at its messages again, as the overlay's
// windows are while its main thread is stuck. Off every display, so that nobody sees it.
struct StuckWindow {
    HANDLE ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    HANDLE release = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    HANDLE thread = nullptr;
    HWND hwnd = nullptr;
    StuckWindow() {
        thread = CreateThread(nullptr, 0, Run, this, 0, nullptr);
        WaitForSingleObject(ready, 5000);
    }
    ~StuckWindow() {
        SetEvent(release);
        WaitForSingleObject(thread, 5000);
        CloseHandle(thread);
        CloseHandle(ready);
        CloseHandle(release);
    }
    static DWORD WINAPI Run(void *p) {
        auto *self = static_cast<StuckWindow *>(p);
        WNDCLASSW wc{};
        wc.lpfnWndProc = DefWindowProcW;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"AnimeLogonEndingTest";
        RegisterClassW(&wc);
        self->hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_NOREDIRECTIONBITMAP, wc.lpszClassName, L"", WS_POPUP,
                                     -30000, -30000, 64, 64, nullptr, nullptr, wc.hInstance, nullptr);
        if (self->hwnd) ShowWindow(self->hwnd, SW_SHOWNOACTIVATE);
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
        SetEvent(self->ready);
        WaitForSingleObject(self->release, INFINITE);  // stuck: no message is looked at from here
        if (self->hwnd) DestroyWindow(self->hwnd);
        return 0;
    }
};

}  // namespace

TEST(TheScreenComesOffWhileTheThreadThatOwnsItIsStuck) {
    StuckWindow stuck;
    CHECK(stuck.hwnd != nullptr);
    if (!stuck.hwnd) return;
    // It does not answer: anything that waits on it would wait for ever.
    DWORD_PTR answer = 0;
    CHECK(!SendMessageTimeoutW(stuck.hwnd, WM_NULL, 0, 0, SMTO_ABORTIFHUNG, 200, &answer));

    // A child process in a job this process holds, as a renderer's or an engine's is.
    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit{};
    limit.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limit, sizeof(limit));
    const PROCESS_INFORMATION child = StartSuspended();
    CHECK(child.hProcess != nullptr);
    if (child.hProcess) AssignProcessToJobObject(job, child.hProcess);
    animelogon::childjobs::Hold(job);

    const screenoff::Result r = screenoff::Now();
    CHECK(r.jobs >= 1);
    CHECK(r.ms < 200.0);
    // Its child goes without anybody waiting for it.
    if (child.hProcess) CHECK(WaitForSingleObject(child.hProcess, 2000) == WAIT_OBJECT_0);

    BOOL composing = FALSE;
    if (SUCCEEDED(DwmIsCompositionEnabled(&composing)) && composing && r.failed == 0) {
        CHECK(r.windows >= 1);
        DWORD cloaked = 0;
        CHECK(SUCCEEDED(DwmGetWindowAttribute(stuck.hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))));
        CHECK(cloaked & DWM_CLOAKED_APP);
    } else {
        std::printf("  no window manager composing here: the cloak is not checked\n");
    }

    animelogon::childjobs::Let(job);
    CloseHandle(job);
    if (child.hProcess) CloseHandle(child.hProcess);
    if (child.hThread) CloseHandle(child.hThread);
}

TEST(AJobLetGoIsNotEndedLater) {
    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit{};
    limit.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limit, sizeof(limit));
    const PROCESS_INFORMATION child = StartSuspended();
    if (child.hProcess) AssignProcessToJobObject(job, child.hProcess);
    animelogon::childjobs::Hold(job);
    animelogon::childjobs::Let(job);
    animelogon::childjobs::EndAll(50);
    if (child.hProcess) CHECK(WaitForSingleObject(child.hProcess, 200) == WAIT_TIMEOUT);
    CloseHandle(job);  // kill on close
    if (child.hProcess) {
        CHECK(WaitForSingleObject(child.hProcess, 2000) == WAIT_OBJECT_0);
        CloseHandle(child.hProcess);
        CloseHandle(child.hThread);
    }
}

TEST(TheLauncherSeesWhatAnEndingProcessStillHas) {
    const PROCESS_INFORMATION child = StartSuspended();
    CHECK(child.hProcess != nullptr);
    if (!child.hProcess) return;
    // A process started suspended has its main thread waiting (Suspended) once the system has run it
    // that far, which on a busy machine can be a moment after CreateProcess returns: look until it is,
    // for at most five seconds, and say what was seen last if it never was.
    endingwatch::Look look = endingwatch::LookAt(child.dwProcessId);
    for (int tries = 0; tries < 100 && !(look.mainState == 5 && look.mainWait == 5); ++tries) {
        Sleep(50);
        look = endingwatch::LookAt(child.dwProcessId);
    }
    if (look.mainState != 5 || look.mainWait != 5) std::printf("    main thread state %d, waiting for %d\n", (int)look.mainState, (int)look.mainWait);
    CHECK(look.listed);
    CHECK(look.threads == 1);
    CHECK(look.mainThere);
    CHECK(look.mainState == 5);  // waiting
    CHECK(look.mainWait == 5);   // Suspended
    CHECK(look.workingSet > 0);
    const std::wstring said = endingwatch::Describe(look);
    CHECK(said.find(L"1 thread(s) left, the main one waiting (Suspended)") == 0);

    TerminateProcess(child.hProcess, 3);
    CHECK(WaitForSingleObject(child.hProcess, 2000) == WAIT_OBJECT_0);
    // Still listed while a handle to it is open, with nothing left running. The last thread ends a little after its
    // process does, which on a busy machine is long enough to be seen: look until it has gone, for at most five seconds.
    endingwatch::Look after = endingwatch::LookAt(child.dwProcessId);
    for (int tries = 0; tries < 100 && after.threads; ++tries) {
        Sleep(50);
        after = endingwatch::LookAt(child.dwProcessId);
    }
    if (after.threads) std::printf("    %u thread(s) left, the main one in state %d, waiting for %d\n", (unsigned)after.threads, (int)after.mainState, (int)after.mainWait);
    CHECK(after.threads == 0);
    CloseHandle(child.hProcess);
    CloseHandle(child.hThread);
}

TEST(AnEndingIsToldInItsParts) {
    endingwatch::Watch w;
    CHECK(!w.Ending());
    endingwatch::Look stuck;
    stuck.listed = true;
    stuck.threads = 3;
    stuck.mainThere = true;
    stuck.mainState = 5;
    stuck.mainWait = 0;
    stuck.mainKernelSeconds = 1.24;
    stuck.workingSet = 1898ull << 20;
    stuck.privateBytes = 920ull << 20;
    stuck.handles = 812;
    const std::wstring began = w.Begin(764, 10000, stuck);
    CHECK(w.Ending());
    CHECK(w.Pid() == 764);
    CHECK(began == L"launcher: overlay 764 is ending, by its watchdog -- 3 thread(s) left, the main one waiting (Executive) with "
                   L"1.2 s in the kernel; 1898 MiB in memory, 920 MiB its own, 812 handles");
    // Quiet between the times it is said.
    CHECK(w.Observe(10250, stuck).empty());
    CHECK(w.Observe(11900, stuck).empty());
    const std::wstring still = w.Observe(12000, stuck);
    CHECK(still.find(L"launcher: overlay 764 still ending 2.0 s after its watchdog -- 3 thread(s) left") == 0);
    // The threads go: said at once.
    endingwatch::Look threadless = stuck;
    threadless.threads = 0;
    threadless.mainState = 4;
    threadless.workingSet = 120ull << 20;
    const std::wstring gone = w.Observe(25000, threadless);
    CHECK(gone.find(L"launcher: overlay 764 has no thread left 15.0 s after its watchdog") == 0);
    CHECK(gone.find(L"the main one terminated") != std::wstring::npos);
    CHECK(w.Observe(25250, threadless).empty());
    const std::wstring ended = w.Ended(38300);
    CHECK(ended == L"launcher: overlay 764 took 28.3 s to end after its watchdog: 15.0 s for its threads to go, 13.3 s more for "
                   L"Windows to let go of its memory (920 MiB its own) and handles");
    CHECK(!w.Ending());
    CHECK(w.Ended(40000).empty());

    // One that is gone before a look finds it without threads.
    endingwatch::Watch quick;
    quick.Begin(5400, 1000, stuck);
    CHECK(quick.Ended(1100) == L"launcher: overlay 5400 took 0.1 s to end after its watchdog (looked at every 250 ms)");
}

TEST(ThreadStatesHaveTheirWindowsNames) {
    CHECK(endingwatch::StateName(2, 0) == L"running");
    CHECK(endingwatch::StateName(5, 13) == L"waiting (WrUserRequest)");
    CHECK(endingwatch::StateName(5, 200) == L"waiting (reason 200)");
    CHECK(endingwatch::StateName(42, 0) == L"state 42");
}
