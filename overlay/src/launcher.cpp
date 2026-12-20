// launcher.exe: the AnimeLogon service. Runs as SYSTEM in session 0 and keeps one overlay
// process on the console session's WinSta0\Winlogon desktop, where the logon screen is. The
// overlay parks itself there until a logon screen is actually up, so a lock costs only a
// little composition rather than starting a process from cold.
//
// Run with --console to supervise from a command window instead of as a service.

#include <windows.h>
#include <tlhelp32.h>
#include <userenv.h>
#include <wtsapi32.h>

#include <atomic>
#include <mutex>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

#include "animelogon/beside.h"
#include "animelogon/instance.h"
#include "animelogon/log.h"
#include "animelogon/machine.h"
#include "animelogon/paths.h"
#include "animelogon/sandbox.h"

#include "backendservice.h"
#include "componentdata.h"
#include "endingwatch.h"
#include "events.h"
#include "kOverlayDigest.h"
#include "livedata.h"
#include "namespaces.h"
#include "overlayexit.h"
#include "sessionrecord.h"
#include "winlogonwatch.h"

namespace {

SERVICE_STATUS_HANDLE g_statusHandle = nullptr;
SERVICE_STATUS g_status{};
std::atomic<bool> g_stop{false};
HANDLE g_stopEvent = nullptr;
// Raised while Windows shuts down or restarts (events.h); overlays stay off the screen.
HANDLE g_goingDownEvent = nullptr;
// Raised by an overlay parked dismissed (events.h), read when the console moves to another session.
HANDLE g_dismissedEvent = nullptr;
// Raised by an overlay whose watchdog is ending it (events.h): its ending is watched (endingwatch.h).
HANDLE g_endingEvent = nullptr;
// Set by the service handler after a resume from sleep or hibernation, handled by Supervise.
std::atomic<bool> g_resumed{false};
// Set once the settings app or uninstaller has asked for the sign-in background back.
std::atomic<bool> g_restored{false};
// The handler's request to put it back, carried out by Supervise (which owns the agent), and its
// answer. Manual reset.
HANDLE g_restoreAsked = nullptr;
HANDLE g_restoreDone = nullptr;
// How long the handler waits for that, and how long the person's own restore is given.
constexpr DWORD kRestoreWaitMs = 25000;
constexpr DWORD kPersonRestoreMs = 15000;
constexpr ULONGLONG kSignInCheckMs = 60000;
// How often Windows' own lock screen is looked at, and how often the log may say it was turned off again.
constexpr ULONGLONG kLockScreenCheckMs = 5000, kLockScreenSayMs = 60000;
// More time passed by the clock than the machine was awake: it slept or hibernated in between.
constexpr ULONGLONG kAsleepMs = 5000;
// The longest the going-down flag stays up without the pre-shutdown phase following. Pre-shutdown
// came 1 to 2 minutes after Winlogon's request on every update shutdown measured; Windows
// Update's own servicing runs after it, with the service already stopped. While the flag is up,
// the gate's other rules still apply when it is lowered: a session Windows signed out in place,
// or one not at its logon screen, is not covered either way.
constexpr ULONGLONG kGoingDownMaxMs = 10 * 60 * 1000;

std::wstring OverlayPath() { return animelogon::paths::ModuleDir() + L"overlay.exe"; }

// The overlay of the session being left was parked dismissed (events::kDismissed).
bool OverlayDismissed() { return g_dismissedEvent && WaitForSingleObject(g_dismissedEvent, 0) == WAIT_OBJECT_0; }

// Creates the overlays' events afresh: nothing is going down, nothing has been waved away. The
// first logon screen after the service starts shows the video.
void CreateEvents() {
    g_stopEvent = events::Create(events::kStop);
    ResetEvent(g_stopEvent);
    g_goingDownEvent = events::Create(events::kGoingDown);
    ResetEvent(g_goingDownEvent);
    g_dismissedEvent = events::Create(events::kDismissed);
    ResetEvent(g_dismissedEvent);
    g_endingEvent = events::Create(events::kEnding);
    ResetEvent(g_endingEvent);
}

void SetState(DWORD state, DWORD wait = 0) {
    g_status.dwCurrentState = state;
    // Pre-shutdown comes once the signed-in user is gone and while Windows Update installs, so the
    // overlay is off the screen before Windows' progress screen comes up; plain shutdown comes only
    // after that phase is over, minutes later.
    g_status.dwControlsAccepted = state == SERVICE_RUNNING ? SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN |
                                                                SERVICE_ACCEPT_PRESHUTDOWN | SERVICE_ACCEPT_POWEREVENT
                                                          : 0;
    g_status.dwWaitHint = wait;
    g_status.dwCheckPoint = (state == SERVICE_START_PENDING || state == SERVICE_STOP_PENDING)
                                ? g_status.dwCheckPoint + 1
                                : 0;
    if (g_statusHandle) SetServiceStatus(g_statusHandle, &g_status);
}

// The process called `name` in `session`, 0 when there is none.
DWORD FindInSession(const wchar_t *name, DWORD session) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    DWORD found = 0;
    if (Process32FirstW(snap, &pe)) {
        do {
            if (_wcsicmp(pe.szExeFile, name) != 0) continue;
            DWORD sid = 0;
            if (ProcessIdToSessionId(pe.th32ProcessID, &sid) && sid == session) {
                found = pe.th32ProcessID;
                break;
            }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return found;
}

DWORD FindWinlogon(DWORD session) { return FindInSession(L"winlogon.exe", session); }

// Logs how long Windows had been up, and its logon screen with it, when this process started. Windows
// puts the logon screen up without waiting for services, and nothing covers it before this one starts.
void LogStart() {
    FILETIME started{}, ended{}, kernel{}, user{};
    if (!GetProcessTimes(GetCurrentProcess(), &started, &ended, &kernel, &user)) return;
    const auto ticks = [](const FILETIME &t) { return (LONGLONG)(((ULONGLONG)t.dwHighDateTime << 32) | t.dwLowDateTime); };
    FILETIME now{};
    GetSystemTimeAsFileTime(&now);
    const double up = GetTickCount64() / 1000.0 - (ticks(now) - ticks(started)) / 1e7;
    const DWORD session = WTSGetActiveConsoleSessionId();
    const DWORD pid = session != 0xFFFFFFFF ? FindInSession(L"LogonUI.exe", session) : 0;
    HANDLE logon = pid ? OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid) : nullptr;
    FILETIME shown{};
    if (logon && GetProcessTimes(logon, &shown, &ended, &kernel, &user))
        ALOG(L"launcher: started %.1f s after Windows, %.1f s after its logon screen (LogonUI.exe) in session %lu", up,
             (ticks(started) - ticks(shown)) / 1e7, session);
    else
        ALOG(L"launcher: started %.1f s after Windows, with no logon screen up", up);
    if (logon) CloseHandle(logon);
}

// Puts back the lock screen picture of everyone signed in -- at the console or not -- which only
// each of them can do: animelogon.exe --restore-lock-screen in their own session
// (app/src/lockscreen.h), all at once, waited for. Accounts not signed in come back when they next
// sign in: the icon does it after AnimeLogon is switched off, a one-time step after it is removed
// (animelogon/lockrestore.h).
void RestorePersonLockScreen() {
    struct Started {
        DWORD session;
        HANDLE process;
    };
    std::vector<Started> started;
    PWTS_SESSION_INFOW sessions = nullptr;
    DWORD count = 0;
    if (WTSEnumerateSessionsW(WTS_CURRENT_SERVER_HANDLE, 0, 1, &sessions, &count)) {
        for (DWORD i = 0; i < count; ++i) {
            const DWORD session = sessions[i].SessionId;
            HANDLE token = nullptr;
            if (session == 0 || !WTSQueryUserToken(session, &token)) continue;  // nobody signed in to it
            LPVOID env = nullptr;
            CreateEnvironmentBlock(&env, token, FALSE);
            STARTUPINFOW si{};
            si.cb = sizeof(si);
            si.lpDesktop = const_cast<wchar_t *>(L"WinSta0\\Default");
            std::wstring cmd = L"\"" + animelogon::paths::ModuleDir() + L"animelogon.exe\" --restore-lock-screen";
            PROCESS_INFORMATION pi{};
            if (CreateProcessAsUserW(token, nullptr, cmd.data(), nullptr, nullptr, FALSE,
                                     CREATE_UNICODE_ENVIRONMENT | CREATE_NO_WINDOW, env, nullptr, &si, &pi)) {
                CloseHandle(pi.hThread);
                started.push_back({session, pi.hProcess});
            } else {
                ALOG(L"launcher: cannot start the lock screen picture's restore in session %lu (%lu)", session, GetLastError());
            }
            if (env) DestroyEnvironmentBlock(env);
            CloseHandle(token);
        }
        WTSFreeMemory(sessions);
    }
    const ULONGLONG until = GetTickCount64() + kPersonRestoreMs;
    for (const Started &s : started) {
        const ULONGLONG now = GetTickCount64();
        DWORD code = STILL_ACTIVE;
        if (WaitForSingleObject(s.process, now < until ? (DWORD)(until - now) : 0) == WAIT_OBJECT_0)
            GetExitCodeProcess(s.process, &code);
        ALOG(L"launcher: the lock screen picture of the person in session %lu %s (%lu)", s.session,
             code == 0 ? L"is put back" : code == STILL_ACTIVE ? L"was still being put back" : L"could not be put back", code);
        CloseHandle(s.process);
    }
}

// Everything the sign-in background took from Windows and from the person at the console.
void RestoreSignIn() {
    const DWORD e = animelogon::machine::RestoreSignInBackground();
    ALOG(L"launcher: sign-in background setting restored (%lu)", e);
    RestorePersonLockScreen();
}

// Somebody is signed in to `session`.
bool SignedIn(DWORD session) {
    if (session == 0xFFFFFFFF) return false;
    LPWSTR user = nullptr;
    DWORD n = 0;
    if (!WTSQuerySessionInformationW(WTS_CURRENT_SERVER_HANDLE, session, WTSUserName, &user, &n)) return false;
    const bool in = user && user[0];
    WTSFreeMemory(user);
    return in;
}

// Whether this launcher is signed. A signed one starts only the overlay it was built with: started
// as a service from a folder of somebody else's, it would otherwise put whatever is called
// overlay.exe there on the screen the password is typed into, under AnimeLogon's signature. An
// unsigned build starts any, so that one of its programs can be replaced alone while developing.
bool Signed() {
    static const bool is = [] {
        wchar_t self[MAX_PATH * 2]{};
        return GetModuleFileNameW(nullptr, self, ARRAYSIZE(self)) && animelogon::beside::CarriesSignature(self);
    }();
    return is;
}

// Spawns overlay.exe onto WinSta0\Winlogon in `session`, by borrowing winlogon's token.
// `hadUser`: somebody has been signed in to the session (sessionrecord.h).
HANDLE SpawnOverlay(DWORD session, bool dismissed, bool hadUser) {
    animelogon::beside::Held built;  // nobody writes to it from the check until it has started
    if (std::wstring why; Signed() && !built.Open(OverlayPath(), kOverlayDigest, &why)) {
        ALOG(L"launcher: %s -- not started", why.c_str());
        return nullptr;
    }
    const DWORD winlogon = FindWinlogon(session);
    if (!winlogon) return nullptr;
    HANDLE proc = OpenProcess(PROCESS_QUERY_INFORMATION, FALSE, winlogon);
    if (!proc) return nullptr;
    HANDLE token = nullptr, primary = nullptr, child = nullptr;
    if (OpenProcessToken(proc, TOKEN_DUPLICATE | TOKEN_QUERY, &token) &&
        DuplicateTokenEx(token, MAXIMUM_ALLOWED, nullptr, SecurityImpersonation, TokenPrimary, &primary)) {
        SetTokenInformation(primary, TokenSessionId, &session, sizeof(session));
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        si.lpDesktop = const_cast<wchar_t *>(L"WinSta0\\Winlogon");
        std::wstring cmd = L"\"" + OverlayPath() + L"\"";
        if (dismissed) cmd += L" --dismissed";
        if (hadUser) cmd += L" --had-user";
        LPVOID env = nullptr;
        CreateEnvironmentBlock(&env, primary, FALSE);
        PROCESS_INFORMATION pi{};
        if (CreateProcessAsUserW(primary, nullptr, cmd.data(), nullptr, nullptr, FALSE,
                                 CREATE_UNICODE_ENVIRONMENT | CREATE_NO_WINDOW, env, nullptr, &si, &pi)) {
            ALOG(L"launcher: overlay pid %lu on WinSta0\\Winlogon in session %lu", pi.dwProcessId, session);
            CloseHandle(pi.hThread);
            child = pi.hProcess;
        } else {
            ALOG(L"launcher: CreateProcessAsUser failed (%lu)", GetLastError());
        }
        if (env) DestroyEnvironmentBlock(env);
    }
    if (primary) CloseHandle(primary);
    if (token) CloseHandle(token);
    CloseHandle(proc);
    return child;
}

// Deletes the sandbox profiles SYSTEM's processes left behind (sandbox::SweepLeftovers): an overlay
// ended from outside -- here when the console moves, by its watchdog or a crash, by a shutdown --
// leaves those of its components' and wallpapers' sandboxes. Profiles of processes still running
// (this service's own backends, a new overlay) stay.
void SweepSandboxes(const wchar_t *when) {
    static std::mutex one;
    std::lock_guard<std::mutex> hold(one);
    if (const int n = animelogon::sandbox::SweepLeftovers()) ALOG(L"launcher: %d sandbox profiles left behind deleted %s", n, when);
}

// The same without waiting: while Windows starts, deleting one profile has been seen to take twenty
// seconds, which no overlay may wait for.
void SweepSandboxesAside(const wchar_t *when) {
    try {
        std::thread(SweepSandboxes, when).detach();
    } catch (const std::system_error &) {
        // No thread to be had: the next sweep finds them.
    }
}

// Keeps one overlay alive in the console session. Returns when the stop event is set.
void Supervise() {
    animelogon::instance::Guard guard;
    if (guard.Acquire(animelogon::instance::kSupervisor, true) == animelogon::instance::Result::AlreadyRunning) {
        ALOG(L"launcher: another supervisor is already running -- exiting");
        return;
    }
    LogStart();
    SweepSandboxesAside(L"at start");
    HANDLE child = nullptr;
    DWORD childSession = 0xFFFFFFFF;
    ULONGLONG nextTry = 0;
    DWORD backoff = 0;
    ULONGLONG spawnedAt = 0;
    bool dismissed = false;  // the next overlay starts parked until the screen is used
    bool saidPaused = false;
    ULONGLONG signInCheckedAt = 0;
    ULONGLONG lockScreenCheckedAt = 0, lockScreenSaidAt = 0;
    // What the signed-in person's session reports for the components: what is playing.
    LiveData live;
    live.Start();
    // The components' own data: the one place that writes it, for the Feed page and later the rest.
    ComponentData componentData;
    // Format 2 components' backends: on the start-up screen run here, on a lock screen through the
    // locked person's agent. They hear of what the Feed page writes.
    BackendService backends;
    componentData.Observe([&backends](const std::wstring &component, const animelogon::componentdata::Write &write,
                                      const animelogon::expr::Value &after) { backends.Changed(component, write, after); });
    componentData.ObserveSecrets([&backends](const std::wstring &component) { backends.SecretsChanged(component); });
    componentData.Start();
    // Namespaces: programs in signed-in sessions calling components' backends and listening to them
    // (animelogon.exe call / listen). A call goes to the component's backend while it runs; the events
    // backends send wait here for listeners.
    Namespaces namespaces([&backends](const std::wstring &component, const std::wstring &handler, const std::wstring &text) {
        return backends.CallFromOutside(component, handler, text);
    });
    backends.UseNamespaces([&namespaces](const std::wstring &component, const std::wstring &event, const std::wstring &text,
                                         const std::wstring &user, std::wstring *why) { return namespaces.Emit(component, event, text, user, why); });
    backends.Start(&componentData);
    namespaces.Start();

    // Winlogon's word that the machine is going down (winlogonwatch.h).
    winlogonwatch::Watch winlogon;
    winlogon.Start([](DWORD) {
        if (g_goingDownEvent && WaitForSingleObject(g_goingDownEvent, 0) != WAIT_OBJECT_0) {
            SetEvent(g_goingDownEvent);
            ALOG(L"launcher: Windows is going down -- overlays stay off the screen");
        }
    });
    // The console session's history, and a handle to its winlogon.exe, which is signalled when the
    // session ends: session ids are handed out again.
    sessionrecord::Record record;
    HANDLE sessionWinlogon = nullptr;
    ULONGLONG flushedAt = 0;
    // A resume is also seen without the power event: the tick count runs on through sleep and
    // hibernation, the unbiased interrupt time does not. Fast startup is such a resume: the
    // service is hibernated with the kernel instead of being stopped, so whatever it believed
    // about the shutdown it was in the middle of has to be dropped when it wakes.
    ULONGLONG lastTick = GetTickCount64(), lastUnbiased = 0;
    QueryUnbiasedInterruptTime(&lastUnbiased);
    // When the going-down flag went up, to lower one the pre-shutdown phase never followed.
    ULONGLONG goingDownSince = 0;
    // An overlay its watchdog is ending, looked at until it has gone, and when it last was.
    endingwatch::Watch ending;
    ULONGLONG endingLookedAt = 0;

    while (WaitForSingleObject(g_stopEvent, 0) != WAIT_OBJECT_0) {
        const DWORD session = WTSGetActiveConsoleSessionId();
        const ULONGLONG now = GetTickCount64();

        ULONGLONG unbiased = 0;
        QueryUnbiasedInterruptTime(&unbiased);
        const ULONGLONG awake = (unbiased - lastUnbiased) / 10000, passed = now - lastTick;
        lastTick = now;
        lastUnbiased = unbiased;
        if (passed > awake + kAsleepMs && !g_resumed.exchange(true))
            ALOG(L"launcher: %llu s passed while the machine was asleep or hibernated", (passed - awake) / 1000);

        if (g_resumed.exchange(false)) {
            record.Forget();
            if (g_goingDownEvent) ResetEvent(g_goingDownEvent);
            // One resume arrives as several notices (the power events and the gap in the clock).
            static ULONGLONG resumeSaidAt = 0;
            if (!resumeSaidAt || now - resumeSaidAt > 10000)
                ALOG(L"launcher: resumed from sleep or hibernation -- the session history is cleared");
            resumeSaidAt = now;
        }
        // A shutdown that never reached the pre-shutdown phase (cancelled, or a fast-startup
        // shutdown the resume was not noticed after) must not keep the video away for good.
        const bool goingDown = g_goingDownEvent && WaitForSingleObject(g_goingDownEvent, 0) == WAIT_OBJECT_0;
        if (!goingDown) {
            goingDownSince = 0;
        } else if (!goingDownSince) {
            goingDownSince = now;
        } else if (now - goingDownSince > kGoingDownMaxMs) {
            ResetEvent(g_goingDownEvent);
            goingDownSince = 0;
            ALOG(L"launcher: Windows said it was going down %llu min ago and is still here -- the flag is lowered",
                 kGoingDownMaxMs / 60000);
        }
        const bool ended = sessionWinlogon && WaitForSingleObject(sessionWinlogon, 0) == WAIT_OBJECT_0;
        // The session the console is leaving, read before the record moves on: "Switch user"
        // leaves it signed in, a sign-out does not.
        const DWORD leaving = record.Session();
        const bool leavingKeepsItsUser = leaving != 0xFFFFFFFF && leaving != session && !ended && SignedIn(leaving);
        switch (record.Update(session, SignedIn(session), ended)) {
        case sessionrecord::Record::Change::NewSession: {
            if (sessionWinlogon) CloseHandle(sessionWinlogon);
            sessionWinlogon = nullptr;
            if (const DWORD pid = session != 0xFFFFFFFF ? FindWinlogon(session) : 0)
                sessionWinlogon = OpenProcess(SYNCHRONIZE, FALSE, pid);
            // The overlay of the new session starts dismissed only after "Switch user" from a
            // screen somebody had waved away (overlayexit.h).
            const bool carried = overlayexit::SwitchStartsDismissed(OverlayDismissed(), leavingKeepsItsUser);
            if (leaving != 0xFFFFFFFF && session != 0xFFFFFFFF)
                ALOG(L"launcher: the console moved from session %lu to %lu (%s) -- the overlay there starts %s", leaving,
                     session, leavingKeepsItsUser ? L"the one before still signed in: switch user" : L"the one before signed out or ended",
                     carried ? L"dismissed, as the screen before had been waved away" : L"ready to cover the screen");
            dismissed = carried;
            break;
        }
        case sessionrecord::Record::Change::EmptiedInPlace:
            ALOG(L"launcher: session %lu's user was signed out and the session has not ended -- a shutdown "
                 L"or restart; no overlay is started in it",
                 session);
            break;
        default:
            break;
        }

        // Windows hides the background behind the credential screen for any account whose
        // setting says so; accounts appear and settings change, so this is checked again.
        if (!g_restored.load() && (!signInCheckedAt || now - signInCheckedAt > kSignInCheckMs)) {
            signInCheckedAt = now;
            const DWORD e = animelogon::machine::ShowSignInBackground();
            if (e != ERROR_SUCCESS) ALOG(L"launcher: the sign-in background setting could not be changed (%lu)", e);
        }

        // Windows' own lock screen, turned back on by something else, would come up in front of
        // AnimeLogon's at the next lock. Paused, AnimeLogon shows nothing and leaves it alone.
        if (!g_restored.load() && now - lockScreenCheckedAt >= kLockScreenCheckMs && !animelogon::machine::Paused()) {
            lockScreenCheckedAt = now;
            DWORD e = ERROR_SUCCESS;
            const bool again = animelogon::machine::KeepWindowsLockScreenOff(&e);
            if ((again || e != ERROR_SUCCESS) && (!lockScreenSaidAt || now - lockScreenSaidAt >= kLockScreenSayMs)) {
                lockScreenSaidAt = now;
                if (again) ALOG(L"launcher: Windows' own lock screen had been turned back on -- turned off again");
                else ALOG(L"launcher: Windows' own lock screen was turned back on and could not be turned off (%lu)", e);
            }
        }

        // The console moved: the overlay of the session left behind goes (whether the next starts
        // dismissed was decided above, as the record saw the new session).
        if (child && session != 0xFFFFFFFF && session != childSession && childSession != 0xFFFFFFFF) {
            TerminateProcess(child, 0);
            WaitForSingleObject(child, 2000);
            CloseHandle(child);
            child = nullptr;
            nextTry = 0;
            if (ending.Ending()) ALOG(L"%s", ending.Ended(GetTickCount64()).c_str());
            SweepSandboxesAside(L"after the overlay of the session left behind was ended");
        }
        // The overlay's watchdog is ending it. Nothing of it is left to say how that goes, and Windows
        // may take long over it: it is looked at until it has gone (endingwatch.h).
        if (child && g_endingEvent && WaitForSingleObject(g_endingEvent, 0) == WAIT_OBJECT_0) {
            ResetEvent(g_endingEvent);
            if (!ending.Ending()) {
                const DWORD pid = GetProcessId(child);
                ALOG(L"%s", ending.Begin(pid, now, endingwatch::LookAt(pid)).c_str());
                endingLookedAt = now;
            }
        }
        if (child && ending.Ending() && now - endingLookedAt >= endingwatch::Watch::kLookMs &&
            WaitForSingleObject(child, 0) != WAIT_OBJECT_0) {
            endingLookedAt = now;
            const std::wstring line = ending.Observe(now, endingwatch::LookAt(ending.Pid()));
            if (!line.empty()) ALOG(L"%s", line.c_str());
        }
        if (child && WaitForSingleObject(child, 0) == WAIT_OBJECT_0) {
            const ULONGLONG lived = now - spawnedAt;
            DWORD code = 0;
            GetExitCodeProcess(child, &code);
            // Anything but the endings the overlay chooses -- a crash, the watchdog, a code nobody
            // planned for -- counts as dismissed, so the next overlay never covers a password box
            // being typed into; the next lock shows the video again.
            const overlayexit::Verdict verdict = overlayexit::Judge(code);
            dismissed = overlayexit::StartsDismissed(code, dismissed);
            ALOG(L"launcher: overlay exited (%lu, 0x%08lX) after %llu ms -- %s", code, code, lived,
                 overlayexit::Describe(verdict));
            if (ending.Ending()) ALOG(L"%s", ending.Ended(now).c_str());
            CloseHandle(child);
            child = nullptr;
            SweepSandboxesAside(L"after the overlay exited");
            // A child that exits quickly and repeatedly is a broken build: back off.
            backoff = lived < 3000 ? (backoff ? (backoff * 2 > 30000 ? 30000 : backoff * 2) : 1000) : 0;
            nextTry = now + backoff;
        }
        // Paused from the logon screen: nothing runs until the settings app resumes it.
        const bool paused = !child && animelogon::machine::Paused();
        if (paused != saidPaused) {
            saidPaused = paused;
            if (paused) ALOG(L"launcher: paused -- not starting the overlay");
        }
        if (!child && !paused && session != 0xFFFFFFFF && now >= nextTry && !record.EmptiedInPlace()) {
            if (g_endingEvent) ResetEvent(g_endingEvent);
            child = SpawnOverlay(session, dismissed, record.HadUser());
            childSession = child ? session : 0xFFFFFFFF;
            spawnedAt = now;
            if (!child) nextTry = now + (backoff = backoff ? (backoff * 2 > 30000 ? 30000 : backoff * 2) : 2000);
        }
        // Asked to put the sign-in background back: the agent goes first, or it would set its
        // picture again.
        if (g_restoreAsked && WaitForSingleObject(g_restoreAsked, 0) == WAIT_OBJECT_0) {
            ResetEvent(g_restoreAsked);
            live.Hold();
            RestoreSignIn();
            SetEvent(g_restoreDone);
        }
        live.Tick(session);
        if (now - flushedAt >= 250) {
            winlogon.Flush();
            flushedAt = now;
        }
        WaitForSingleObject(g_stopEvent, 100);
    }
    live.Stop();
    namespaces.Stop();
    backends.Stop();
    componentData.Stop();
    winlogon.Stop();
    if (sessionWinlogon) CloseHandle(sessionWinlogon);

    if (child) {
        // Ask the overlay to leave, then wait briefly before ending it.
        WaitForSingleObject(child, 2000);
        if (WaitForSingleObject(child, 0) != WAIT_OBJECT_0) TerminateProcess(child, 0);
        WaitForSingleObject(child, 2000);
        CloseHandle(child);
    }
    SweepSandboxes(L"at stop");
}

DWORD WINAPI HandlerEx(DWORD control, DWORD eventType, LPVOID, LPVOID) {
    switch (control) {
    case SERVICE_CONTROL_PRESHUTDOWN:
        // Windows Update installs in this phase, behind its own progress screen. Take the overlay
        // off the screen and stop now; a service that accepts pre-shutdown and does not stop holds
        // the shutdown up for the service manager's whole pre-shutdown timeout.
        ALOG(L"launcher: pre-shutdown -- taking the overlay off the screen and stopping");
        if (g_goingDownEvent) SetEvent(g_goingDownEvent);
        SetState(SERVICE_STOP_PENDING, 5000);
        g_stop = true;
        if (g_stopEvent) SetEvent(g_stopEvent);
        return NO_ERROR;
    case SERVICE_CONTROL_STOP:
    case SERVICE_CONTROL_SHUTDOWN:
        SetState(SERVICE_STOP_PENDING, 5000);
        g_stop = true;
        if (g_stopEvent) SetEvent(g_stopEvent);
        return NO_ERROR;
    case SERVICE_CONTROL_POWEREVENT:
        if (eventType == PBT_APMRESUMEAUTOMATIC || eventType == PBT_APMRESUMESUSPEND) g_resumed = true;
        return NO_ERROR;
    case SERVICE_CONTROL_INTERROGATE:
        return NO_ERROR;
    case animelogon::machine::kServiceControlRestore: {
        g_restored = true;
        if (!g_restoreAsked || !g_restoreDone) {
            RestoreSignIn();
            return NO_ERROR;
        }
        ResetEvent(g_restoreDone);
        SetEvent(g_restoreAsked);
        if (WaitForSingleObject(g_restoreDone, kRestoreWaitMs) != WAIT_OBJECT_0)
            ALOG(L"launcher: the sign-in background was not put back within %lu s", kRestoreWaitMs / 1000);
        return NO_ERROR;
    }
    default:
        return ERROR_CALL_NOT_IMPLEMENTED;
    }
}

void WINAPI ServiceMain(DWORD argc, LPWSTR *argv) {
    g_statusHandle = RegisterServiceCtrlHandlerExW(animelogon::paths::kServiceName, HandlerEx, nullptr);
    if (!g_statusHandle) return;
    g_status.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
    // Started only to put the sign-in background setting back, which needs SYSTEM.
    if (argc >= 2 && _wcsicmp(argv[1], animelogon::machine::kServiceRestoreArg) == 0) {
        SetState(SERVICE_START_PENDING, kPersonRestoreMs + 5000);
        ALOG(L"launcher: started to restore the sign-in background");
        RestoreSignIn();
        SetState(SERVICE_STOPPED);
        return;
    }
    SetState(SERVICE_START_PENDING, 3000);
    CreateEvents();
    g_restoreAsked = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    g_restoreDone = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    SetState(SERVICE_RUNNING);
    Supervise();
    if (g_stopEvent) {
        CloseHandle(g_stopEvent);
        g_stopEvent = nullptr;
    }
    if (g_goingDownEvent) {
        CloseHandle(g_goingDownEvent);
        g_goingDownEvent = nullptr;
    }
    if (g_dismissedEvent) {
        CloseHandle(g_dismissedEvent);
        g_dismissedEvent = nullptr;
    }
    if (g_endingEvent) {
        CloseHandle(g_endingEvent);
        g_endingEvent = nullptr;
    }
    SetState(SERVICE_STOPPED);
}

}  // namespace

int wmain(int argc, wchar_t **argv) {
    animelogon::log::Open(animelogon::paths::LogPath(L"launcher.log"));
    for (int i = 1; i < argc; ++i) {
        if (_wcsicmp(argv[i], L"--console") == 0) {
            ALOG(L"launcher: supervising from the console (Ctrl+C to stop)");
            CreateEvents();
            Supervise();
            return 0;
        }
    }
    SERVICE_TABLE_ENTRYW table[] = {{const_cast<wchar_t *>(animelogon::paths::kServiceName), ServiceMain}, {nullptr, nullptr}};
    if (!StartServiceCtrlDispatcherW(table)) {
        const DWORD e = GetLastError();
        if (e == ERROR_FAILED_SERVICE_CONTROLLER_CONNECT)
            ALOG(L"launcher: not started as a service; run with --console to supervise here");
        else
            ALOG(L"launcher: StartServiceCtrlDispatcher failed (%lu)", e);
        return (int)e;
    }
    return 0;
}
