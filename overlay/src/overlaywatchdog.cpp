// The watchdog that ends the process when its main thread stops moving while a screen is being
// prepared, is up, or is being taken down (watchdog.h), what it says on the way out, the stall that
// tests it (--stall), and the crash handling that ends the process at once rather than waiting for an
// error report.

#include "overlay.h"

#include <d3d11.h>
#include <wrl/client.h>

#include <stdlib.h>

#include <atomic>
#include <thread>

#include "animelogon/log.h"

#include "events.h"
#include "screenoff.h"

namespace overlay {

// The watchdog's view of the main thread (watchdog.h): whether it is timing it -- from the moment
// an appearance starts being prepared, while its screen is up, and while its videos are being
// closed -- when it last moved on, how long it may go without moving, and what it is doing.
// A main thread stuck anywhere in there could hold the password box hostage, or stop every later
// lock; the process is ended instead and Windows' own screen shows.
std::atomic<bool> g_watched{false};
std::atomic<ULONGLONG> g_heartbeat{0};
std::atomic<ULONGLONG> g_limit{watchdog::kLiveMs};
std::atomic<const wchar_t *> g_phase{L""};

void Beat() { g_heartbeat.store(GetTickCount64()); }

// Starts (or goes on) timing the main thread: `limit` without a beat while it is `phase`.
void Watch(ULONGLONG limit, const wchar_t *phase) {
    Beat();
    g_limit.store(limit);
    g_phase.store(phase);
    g_watched.store(true);
}

// The frame loop stops here for good and never beats again, for testing what the watchdog does then
// (--stall, --stall-gpu). With `gpu`, the graphics card is first given copies without end, more than
// it can make, as one far behind would be: the thread then waits on the driver, and the card holds
// work of this process's when it is ended.
[[noreturn]] void Stall(Presenter &presenter, bool gpu) {
    ALOG(L"test: the frame loop stops here%s", gpu ? L", giving the graphics card copies to make without end" : L"");
    if (ID3D11Device *device = gpu ? presenter.device() : nullptr) {
        Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;
        device->GetImmediateContext(&context);
        D3D11_TEXTURE2D_DESC d{};
        d.Width = d.Height = 4096;
        d.MipLevels = d.ArraySize = 1;
        d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        d.SampleDesc.Count = 1;
        d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        Microsoft::WRL::ComPtr<ID3D11Texture2D> a, b;
        if (SUCCEEDED(device->CreateTexture2D(&d, nullptr, &a)) && SUCCEEDED(device->CreateTexture2D(&d, nullptr, &b)))
            for (;;) {
                for (int i = 0; i < 32; ++i) {
                    context->CopyResource(b.Get(), a.Get());
                    context->CopyResource(a.Get(), b.Get());
                }
                context->Flush();
            }
    }
    for (;;) Sleep(INFINITE);
}

// How long the watchdog waits for its last words and for the screen to be taken off. Both take a
// millisecond or two; a log file on a disk that does not answer, or a window manager that does not,
// is not waited for.
constexpr DWORD kLastWordsMs = 500;

// The watchdog takes the screen off before it ends the process (screenoff.h), from a thread of its
// own: whatever it calls is not to hold up the ending.
std::atomic<bool> g_screenOff{false};
screenoff::Result g_screenOffResult;
DWORD WINAPI TakeScreenOff(void *) {
    g_screenOffResult = screenoff::Now();
    g_screenOff.store(true);
    return 0;
}

// Writes a line without waiting for another thread's write, trying again for a moment: a main thread
// stuck while it writes would hold the log for good.
template <class... Args> void SayAsTheWatchdog(const wchar_t *format, Args... args) {
    for (int i = 0; i < 40 && !animelogon::log::TryWrite(format, args...); ++i) Sleep(5);
}

// The watchdog's last words, from a thread of its own: the main thread may be stuck holding
// whatever writing a line needs, and the process is ended whether or not this got through. Then how
// taking the screen off went, which it waits for a little.
DWORD WINAPI SayStuck(void *) {
    const ULONGLONG now = GetTickCount64(), beat = g_heartbeat.load();
    SayAsTheWatchdog(L"watchdog: nothing has moved for %llu ms while %s (%llu s allowed) -- ending the process "
                     L"with exit code %d, so Windows' sign-in shows and the next overlay starts dismissed",
                     now > beat ? now - beat : 0ull, g_phase.load(), g_limit.load() / 1000, kExitDismissed);
    for (int i = 0; i < 200 && !g_screenOff.load(); ++i) Sleep(1);
    if (!g_screenOff.load()) {
        SayAsTheWatchdog(L"watchdog: the screen was not off yet");
        return 0;
    }
    const screenoff::Result &r = g_screenOffResult;
    if (r.failed)
        SayAsTheWatchdog(L"watchdog: the screen taken off in %.1f ms -- %d window(s) cloaked, %d the window manager refused; "
                         L"the processes of %d job(s) ended",
                         r.ms, r.windows, r.failed, r.jobs);
    else
        SayAsTheWatchdog(L"watchdog: the screen taken off in %.1f ms -- %d window(s) cloaked, the processes of %d job(s) ended",
                         r.ms, r.windows, r.jobs);
    return 0;
}

// A development run (--windowed) on a machine where AnimeLogon is installed leaves its launcher alone.
bool g_development = false;

// Ends the process if preparing a screen, a live screen's loop, or closing its videos stops
// moving (watchdog.h). The launcher then starts a parked overlay, dismissed, and Windows' own
// screen is back within seconds. A long gap between its own rounds is the machine having slept:
// the count starts again then, rather than ending an overlay that was only asleep.
//
// Nothing else is done on the way out, by design: everything this process holds -- its windows, the
// graphics device and the memory the card holds for it, the videos, the sound, the keyboard hook, the
// child processes' jobs -- Windows lets go of as the process ends, and none of it can be let go of
// here, since the main thread, which is stuck, holds it. Only taking the screen off does not wait for
// Windows: how soon a process being ended leaves the glass is up to Windows -- about half a second in
// a virtual machine, with its main thread waiting on the graphics driver -- and the whole ending has
// taken it tens of seconds on a card far behind (endingwatch.h).
void StartWatchdog() {
    std::thread([] {
        watchdog::Rule rule;
        for (;;) {
            Sleep((DWORD)watchdog::kRoundMs);
            const bool watched = g_watched.load();
            ULONGLONG gap = 0;
            const watchdog::Verdict v = rule.Round(GetTickCount64(), g_heartbeat.load(), g_limit.load(), &gap);
            if (v == watchdog::Verdict::AfterGap && watched) {
                animelogon::log::TryWrite(L"watchdog: %llu ms passed between two of its rounds (the machine slept) -- "
                                          L"the count starts again", gap);
            } else if (v == watchdog::Verdict::Stuck && watched && g_watched.load()) {
                HANDLE waits[2];
                DWORD n = 0;
                if (HANDLE off = CreateThread(nullptr, 0, TakeScreenOff, nullptr, 0, nullptr)) waits[n++] = off;
                if (HANDLE said = CreateThread(nullptr, 0, SayStuck, nullptr, 0, nullptr)) waits[n++] = said;
                if (n) WaitForMultipleObjects(n, waits, TRUE, kLastWordsMs);
                for (DWORD i = 0; i < n; ++i) CloseHandle(waits[i]);
                // From here the launcher watches the process go (endingwatch.h).
                if (!g_development) events::Signal(events::kEnding, true);
                TerminateProcess(GetCurrentProcess(), kExitDismissed);
            }
        }
    }).detach();
}

// A crash ends the process at once. Windows Error Reporting would otherwise hold it -- and its
// topmost windows, over the password box -- while it collected a report. The exception's code is
// the exit code, so the launcher's log says what happened; the launcher counts any such ending
// as dismissed (overlayexit.h).
LONG WINAPI EndAtOnce(EXCEPTION_POINTERS *e) {
    const DWORD code = e && e->ExceptionRecord ? e->ExceptionRecord->ExceptionCode : overlayexit::kDismissed;
    TerminateProcess(GetCurrentProcess(), code);
    return EXCEPTION_EXECUTE_HANDLER;
}

// The C runtime's own way out for a bad argument goes straight to error reporting.
void BadArgument(const wchar_t *, const wchar_t *, const wchar_t *, unsigned, uintptr_t) {
    constexpr DWORD kInvalidCRuntimeParameter = 0xC0000417;
    TerminateProcess(GetCurrentProcess(), kInvalidCRuntimeParameter);
}

void EndOnCrash() {
    SetErrorMode(GetErrorMode() | SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    SetUnhandledExceptionFilter(EndAtOnce);
    _set_invalid_parameter_handler(BadArgument);
    // abort() -- std::terminate's end too -- exits with code 3 without asking for a report.
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
}

}  // namespace overlay
