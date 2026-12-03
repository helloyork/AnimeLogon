#include "commit.h"

#include <windows.h>
#include <sddl.h>
#include <shellapi.h>
#include <tlhelp32.h>

#include <atomic>
#include <cstdint>
#include <mutex>

#include "animelogon/files.h"
#include "animelogon/log.h"
#include "animelogon/machine.h"
#include "animelogon/others.h"
#include "animelogon/paths.h"
#include "animelogon/text.h"
#include "animelogon/wallpaper.h"

#include "scratch.h"
#include "store.h"

using namespace animelogon;

namespace commit {
namespace {

enum class Arg { WallpaperId, ImportedId, Dir, FileKind, FileId };

struct Spec {
    const wchar_t *name;
    std::vector<Arg> args;
};

const Spec kSpecs[] = {
    {L"--commit-wallpaper", {Arg::WallpaperId, Arg::Dir}},
    {L"--remove-wallpaper", {Arg::WallpaperId}},
    {L"--commit-component", {Arg::ImportedId, Arg::Dir}},
    {L"--remove-component", {Arg::ImportedId}},
    {L"--commit-theme", {Arg::ImportedId, Arg::Dir}},
    {L"--remove-theme", {Arg::ImportedId}},
    {L"--commit-package", {Arg::Dir}},
    {L"--commit-file", {Arg::Dir, Arg::FileKind}},
    {L"--remove-file", {Arg::FileId}},
    {L"--commit-plugin", {Arg::Dir}},
    {L"--switch-on", {}},
    {L"--switch-off", {}},
    {L"--lock-feed", {}},
    {L"--unlock-feed", {}},
    {L"--retry-wallpaper", {Arg::WallpaperId}},
};

// Component and theme ids an import gets: 16 lowercase hex digits, never a built-in's name.
bool IsImportedId(const std::wstring &id) { return IsWallpaperId(id); }

bool Fits(Arg kind, const std::wstring &value) {
    switch (kind) {
    case Arg::WallpaperId: return IsWallpaperId(value);
    case Arg::ImportedId: return IsImportedId(value);
    case Arg::Dir: return store::IsImportDir(value);
    case Arg::FileKind: return value == L"audio" || value == L"font" || value == L"image" || value == L"video" || value == L"picture";
    case Arg::FileId: return files::IsFileId(value);
    }
    return false;
}

// The logon screen and the installer's switch, which need nothing staged. Another program drawing
// the logon screen goes off before TurnOn records what Windows had.
int SwitchOn() {
    const std::wstring dir = machine::InstallDir();
    if (dir.empty()) return kFailed;
    if (others::TurnOff(paths::BackgroundPath()) != ERROR_SUCCESS) return kFailed;
    return machine::TurnOn(dir + L"\\launcher.exe") == ERROR_SUCCESS ? kOk : kFailed;
}

int SwitchOff() { return machine::TurnOff() == ERROR_SUCCESS ? kOk : kFailed; }

// Administrators enabled in the token: an elevated administrator, or SYSTEM.
bool IsElevated() {
    SID_IDENTIFIER_AUTHORITY nt = SECURITY_NT_AUTHORITY;
    PSID admins = nullptr;
    if (!AllocateAndInitializeSid(&nt, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0, 0, 0, &admins))
        return false;
    BOOL member = FALSE;
    const bool ok = CheckTokenMembership(nullptr, admins, &member) && member;
    FreeSid(admins);
    return ok;
}

constexpr const wchar_t *kServe = L"--serve";

// The arguments a command line holds, after the program name it lacks.
std::vector<std::wstring> ArgsOf(const std::wstring &line) {
    int argc = 0;
    wchar_t **argv = CommandLineToArgvW((L"animelogon.exe " + line).c_str(), &argc);
    if (!argv) return {};
    std::vector<std::wstring> list(argv + 1, argv + argc);
    LocalFree(argv);
    return list;
}

// Runs parsed commands in order against `target`, each logged after `label`; the first failure
// stops the rest.
int RunCommands(const std::vector<Command> &commands, const store::Target &target, const wchar_t *label) {
    for (const Command &c : commands) {
        const int code = Execute(c, target);
        ALOG(L"%s: %s -> %d", label, c.name.c_str(), code);
        if (code != kOk) return code;
    }
    return kOk;
}

}  // namespace

int Parse(const std::vector<std::wstring> &args, std::vector<Command> *out) {
    out->clear();
    std::vector<Command> commands;
    for (size_t at = 0; at < args.size();) {
        const Spec *spec = nullptr;
        for (const Spec &s : kSpecs)
            if (args[at] == s.name) spec = &s;
        if (!spec || args.size() - at - 1 < spec->args.size()) return kBadArgs;
        Command c{args[at], {}};
        for (size_t i = 0; i < spec->args.size(); ++i) {
            const std::wstring &value = args[at + 1 + i];
            if (!Fits(spec->args[i], value)) return kBadArgs;
            c.args.push_back(value);
        }
        at += 1 + spec->args.size();
        commands.push_back(std::move(c));
    }
    if (commands.empty()) return kBadArgs;
    *out = std::move(commands);
    return kOk;
}

int Execute(const Command &c, const store::Target &t) {
    const std::wstring &n = c.name;
    if (n == L"--commit-wallpaper") return store::CommitWallpaper(t, c.args.at(0), c.args.at(1));
    if (n == L"--remove-wallpaper") return store::RemoveWallpaper(t, c.args.at(0));
    if (n == L"--commit-component") return store::CommitComponent(t, c.args.at(0), c.args.at(1));
    if (n == L"--remove-component") return store::RemoveComponent(t, c.args.at(0));
    if (n == L"--commit-theme") return store::CommitTheme(t, c.args.at(0), c.args.at(1));
    if (n == L"--remove-theme") return store::RemoveTheme(t, c.args.at(0));
    if (n == L"--commit-package") return store::CommitPackage(t, c.args.at(0));
    if (n == L"--commit-file") return store::CommitFile(t, c.args.at(0), c.args.at(1));
    if (n == L"--remove-file") return store::RemoveFile(t, c.args.at(0));
    if (n == L"--commit-plugin") return store::CommitPlugin(t, c.args.at(0));
    if (n == L"--switch-on") return SwitchOn();
    if (n == L"--switch-off") return SwitchOff();
    if (n == L"--lock-feed" || n == L"--unlock-feed") return store::SetFeedLock(t, n == L"--lock-feed");
    if (n == L"--retry-wallpaper") return store::RetryWallpaper(t, c.args.at(0));
    return kBadArgs;
}

// The process that started this one. For a process started through the UAC prompt, Windows
// records the program that asked for it, not the service that created it.
static DWORD ParentProcessId() {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    const DWORD self = GetCurrentProcessId();
    DWORD parent = 0;
    PROCESSENTRY32W e{};
    e.dwSize = sizeof(e);
    for (BOOL more = Process32FirstW(snap, &e); more; more = Process32NextW(snap, &e))
        if (e.th32ProcessID == self) {
            parent = e.th32ParentProcessID;
            break;
        }
    CloseHandle(snap);
    return parent;
}

// The helper that stays for its window (--serve): runs what the window that started it sends, until
// the window closes the pipe.
static int Serve(const std::wstring &token, DWORD window) {
    HANDLE pipe = wire::Dial(token);
    if (pipe == INVALID_HANDLE_VALUE) {
        ALOG(L"commit: the window's pipe cannot be opened (%lu)", GetLastError());
        return kFailed;
    }
    // The pipe is taken from no one else: the process at its other end must be the window that
    // asked for this helper.
    ULONG server = 0;
    if (!window || !GetNamedPipeServerProcessId(pipe, &server) || server != window) {
        ALOG(L"commit: the pipe is not the window's that started this helper (%lu, not %lu)", server, window);
        CloseHandle(pipe);
        return kFailed;
    }
    ALOG(L"commit: serving window %lu", window);
    wire::Answer(pipe, [](const std::wstring &line) { return RunLine(line, store::Disk()); });
    CloseHandle(pipe);
    ALOG(L"commit: window %lu has closed", window);
    return kOk;
}

int Run(const std::vector<std::wstring> &args) {
    // The elevated helper has no window; what goes wrong is in config.log.
    log::Open(paths::LogPath(L"config.log"));
    // Once the prompt is answered, Windows hands the foreground to this process, which has no
    // window to show. Passing that right on lets the window that asked come back to the front;
    // without it the window it covered is left behind whatever is next in line.
    const DWORD parent = ParentProcessId();
    if (parent) AllowSetForegroundWindow(parent);
    const bool serve = !args.empty() && args[0] == kServe;
    std::vector<Command> commands;
    if (serve ? (args.size() != 2 || !wire::IsToken(args[1])) : (Parse(args, &commands) != kOk)) {
        ALOG(L"commit: bad arguments");
        return kBadArgs;
    }
    if (!IsElevated()) {
        ALOG(L"commit: not running with administrator rights");
        return kNotElevated;
    }
    if (!serve) return RunCommands(commands, store::Disk(), L"commit");
    // It stays as long as the window does, and should not keep the folder the window was started
    // in from being removed or ejected meanwhile.
    wchar_t system[MAX_PATH];
    if (GetSystemDirectoryW(system, ARRAYSIZE(system))) SetCurrentDirectoryW(system);
    return Serve(args[1], parent);
}

int RunLine(const std::wstring &line, const store::Target &target) {
    std::vector<Command> commands;
    if (Parse(ArgsOf(line), &commands) != kOk) {
        ALOG(L"commit: bad arguments");
        return kBadArgs;
    }
    return RunCommands(commands, target, L"commit");
}

std::wstring Quote(const std::wstring &arg) {
    if (!arg.empty() && arg.find_first_of(L" \t\"") == std::wstring::npos) return arg;
    std::wstring out = L"\"";
    size_t slashes = 0;
    for (wchar_t c : arg) {
        if (c == L'\\') {
            ++slashes;
            continue;
        }
        // Backslashes count only before a quote: there they are doubled, and the quote escaped.
        out.append(c == L'"' ? slashes * 2 + 1 : slashes, L'\\');
        slashes = 0;
        out += c;
    }
    out.append(slashes * 2, L'\\');
    return out + L"\"";
}

// A sandboxed window (paths.h) has no administrator to ask and no installation to change: what the
// helper would do to the machine's stores is done here to the sandbox's copy, and what would change
// the machine itself, switching AnimeLogon on or off, is refused.
static int RunInSandbox(const std::wstring &args) {
    std::vector<Command> commands;
    if (Parse(ArgsOf(args), &commands) != kOk) return kBadArgs;
    for (const Command &c : commands)
        if (c.name == L"--switch-on" || c.name == L"--switch-off") return kFailed;
    return RunCommands(commands, scratch::PlainTarget(paths::DataDir()), L"commit (sandbox)");
}

namespace {

// How long a helper just started has to open its end of the pipe.
constexpr DWORD kHelperStartMs = 30000;

// The elevated helper this process started, while it lasts.
struct Helper {
    HANDLE pipe = INVALID_HANDLE_VALUE;  // the window's end
    HANDLE process = nullptr;
    void End() {
        // Closing the window's end is what makes the helper leave.
        if (pipe != INVALID_HANDLE_VALUE) CloseHandle(pipe);
        if (process) CloseHandle(process);
        pipe = INVALID_HANDLE_VALUE;
        process = nullptr;
    }
};

std::mutex g_helperLock;
Helper g_helper;
// RunElevated under way: on any thread, and on this one.
std::atomic<int> g_elevating{0};
thread_local bool t_elevating = false;

// Waits for the helper just started to open the other end of `pipe`, and makes sure that end is
// that very process. ERROR_SUCCESS, or why not.
DWORD AwaitHelper(HANDLE pipe, HANDLE process) {
    OVERLAPPED ov{};
    ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!ov.hEvent) return GetLastError();
    DWORD e = ConnectNamedPipe(pipe, &ov) ? ERROR_SUCCESS : GetLastError();
    if (e == ERROR_PIPE_CONNECTED) {
        e = ERROR_SUCCESS;  // it opened its end before this began to wait
    } else if (e == ERROR_IO_PENDING) {
        HANDLE both[] = {ov.hEvent, process};
        const DWORD w = WaitForMultipleObjects(2, both, FALSE, kHelperStartMs);
        if (w != WAIT_OBJECT_0) CancelIoEx(pipe, &ov);
        DWORD n = 0;
        e = GetOverlappedResult(pipe, &ov, &n, TRUE) ? ERROR_SUCCESS : GetLastError();
        if (e == ERROR_OPERATION_ABORTED) e = w == WAIT_TIMEOUT ? ERROR_TIMEOUT : ERROR_PROCESS_ABORTED;
    }
    CloseHandle(ov.hEvent);
    ULONG client = 0;
    if (e == ERROR_SUCCESS && (!GetNamedPipeClientProcessId(pipe, &client) || client != GetProcessId(process)))
        e = ERROR_ACCESS_DENIED;
    return e;
}

// Starts the helper for this window, on the one prompt: kOk with `h` filled in, kDeclined, or why
// it did not come on (kFailed, or the code it left with, such as kNotElevated).
int StartHelper(HWND owner, Helper *h) {
    std::wstring token;
    HANDLE pipe = INVALID_HANDLE_VALUE;
    for (int tries = 0; tries < 3 && pipe == INVALID_HANDLE_VALUE; ++tries) pipe = wire::Listen(token = RandomHex(16));
    if (pipe == INVALID_HANDLE_VALUE) {
        ALOG(L"commit: no pipe for the elevated helper (%lu)", GetLastError());
        return kFailed;
    }
    // The prompt takes the foreground, and gives it to the helper; the window that asked takes it
    // back once the helper is there, if it had it to begin with.
    const bool front = owner && GetForegroundWindow() == owner;
    const auto comeBack = [&] {
        if (front && GetForegroundWindow() != owner) SetForegroundWindow(owner);
    };
    wchar_t self[MAX_PATH * 2];
    GetModuleFileNameW(nullptr, self, ARRAYSIZE(self));
    const std::wstring args = std::wstring(kServe) + L" " + token;
    SHELLEXECUTEINFOW ei{};
    ei.cbSize = sizeof(ei);
    ei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
    ei.hwnd = owner;
    ei.lpVerb = L"runas";
    ei.lpFile = self;
    ei.lpParameters = args.c_str();
    ei.nShow = SW_HIDE;
    if (!ShellExecuteExW(&ei) || !ei.hProcess) {
        const DWORD e = GetLastError();
        CloseHandle(pipe);
        comeBack();
        return e == ERROR_CANCELLED ? kDeclined : kFailed;
    }
    const DWORD e = AwaitHelper(pipe, ei.hProcess);
    comeBack();
    if (e != ERROR_SUCCESS) {
        // Without the window's end, a helper still on its way finds nothing to open, and leaves.
        CloseHandle(pipe);
        DWORD left = kFailed;
        if (WaitForSingleObject(ei.hProcess, 0) != WAIT_OBJECT_0 || !GetExitCodeProcess(ei.hProcess, &left) || left == kOk)
            left = kFailed;
        CloseHandle(ei.hProcess);
        ALOG(L"commit: the elevated helper did not come on (%lu, exit %lu)", e, left);
        return (int)left;
    }
    ALOG(L"commit: elevated helper %lu started", GetProcessId(ei.hProcess));
    h->pipe = pipe;
    h->process = ei.hProcess;
    return kOk;
}

}  // namespace

int RunElevated(HWND owner, const std::wstring &args) {
    if (!paths::Sandbox().empty()) return RunInSandbox(args);
    // Deliberately does not pump messages while it waits: the click that started this must not
    // start it again before it finishes. ShellExecuteEx does let this thread's messages through
    // while the prompt is up, though; one of them asking again here cannot wait for the call it
    // interrupted, and is refused rather than left to deadlock. (The settings window holds such
    // messages back until this returns: Elevating.)
    if (t_elevating) {
        ALOG(L"commit: asked for administrator rights again while the prompt was up -- refused");
        return kFailed;
    }
    struct Under {
        Under() {
            t_elevating = true;
            ++g_elevating;
        }
        ~Under() {
            --g_elevating;
            t_elevating = false;
        }
    } under;
    std::lock_guard<std::mutex> hold(g_helperLock);
    if (g_helper.process && WaitForSingleObject(g_helper.process, 0) != WAIT_TIMEOUT) {
        ALOG(L"commit: the elevated helper has gone");
        g_helper.End();
    }
    if (!g_helper.process) {
        const int code = StartHelper(owner, &g_helper);
        if (code != kOk) return code;
    }
    int code = kFailed;
    if (!wire::Ask(g_helper.pipe, g_helper.process, args, &code)) {
        // Gone while it ran them, or before it could be asked: what was done is not known here.
        ALOG(L"commit: the elevated helper did not answer");
        g_helper.End();
        return kFailed;
    }
    return code;
}

bool Elevating() { return g_elevating.load() > 0; }

namespace wire {

bool IsToken(const std::wstring &token) {
    if (token.size() != 32) return false;
    for (wchar_t c : token)
        if (!((c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f'))) return false;
    return true;
}

std::wstring PipeName(const std::wstring &token) { return L"\\\\.\\pipe\\AnimeLogon.Elevated." + token; }

HANDLE Listen(const std::wstring &token) {
    if (!IsToken(token)) return INVALID_HANDLE_VALUE;
    // SYSTEM and administrators, and only where the token has them enabled: an elevated process.
    // The window gets its own end as it makes the pipe, whatever this says.
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;;GA;;;SY)(A;;GA;;;BA)", SDDL_REVISION_1, &sd, nullptr))
        return INVALID_HANDLE_VALUE;
    SECURITY_ATTRIBUTES sa{sizeof(sa), sd, FALSE};
    // One instance, and only if no other process has the name: nobody can be listening in its place.
    HANDLE pipe = CreateNamedPipeW(PipeName(token).c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE | FILE_FLAG_OVERLAPPED,
                                   PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1,
                                   kMaxLineBytes, kMaxLineBytes, 0, &sa);
    const DWORD e = GetLastError();
    LocalFree(sd);
    SetLastError(e);
    return pipe;
}

HANDLE Dial(const std::wstring &token) {
    if (!IsToken(token)) return INVALID_HANDLE_VALUE;
    // Identification only: the window may learn who is at this end, but can never act as it.
    HANDLE pipe = CreateFileW(PipeName(token).c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                              SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
    if (pipe == INVALID_HANDLE_VALUE) return pipe;
    DWORD mode = PIPE_READMODE_MESSAGE;
    if (!SetNamedPipeHandleState(pipe, &mode, nullptr, nullptr)) {
        const DWORD e = GetLastError();
        CloseHandle(pipe);
        SetLastError(e);
        return INVALID_HANDLE_VALUE;
    }
    return pipe;
}

bool Ask(HANDLE pipe, HANDLE helper, const std::wstring &line, int *code) {
    const size_t bytes = line.size() * sizeof(wchar_t);
    if (bytes > kMaxLineBytes) {
        // Never sent: the helper would refuse it.
        *code = kBadArgs;
        return true;
    }
    OVERLAPPED ov{};
    ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!ov.hEvent) return false;
    // Waits for what was just started on the pipe to finish, unless the helper goes first.
    const auto finish = [&](BOOL done, DWORD *n) {
        if (!done && GetLastError() != ERROR_IO_PENDING) return false;
        HANDLE both[] = {ov.hEvent, helper};
        if (WaitForMultipleObjects(helper ? 2 : 1, both, FALSE, INFINITE) != WAIT_OBJECT_0) CancelIoEx(pipe, &ov);
        // Finished after all, though the helper went, it counts.
        return GetOverlappedResult(pipe, &ov, n, TRUE) != FALSE;
    };
    DWORD n = 0;
    bool ok = finish(WriteFile(pipe, line.data(), (DWORD)bytes, nullptr, &ov), &n) && n == bytes;
    int32_t answer = kFailed;
    if (ok) {
        ResetEvent(ov.hEvent);
        ok = finish(ReadFile(pipe, &answer, sizeof(answer), nullptr, &ov), &n) && n == sizeof(answer);
    }
    CloseHandle(ov.hEvent);
    if (ok) *code = answer;
    return ok;
}

void Answer(HANDLE pipe, const std::function<int(const std::wstring &)> &run) {
    std::vector<wchar_t> text(kMaxLineBytes / sizeof(wchar_t));
    for (;;) {
        DWORD got = 0;
        int32_t code = kBadArgs;
        if (ReadFile(pipe, text.data(), kMaxLineBytes, &got, nullptr)) {
            if (got % sizeof(wchar_t) == 0) code = run(std::wstring(text.data(), got / sizeof(wchar_t)));
        } else if (GetLastError() == ERROR_MORE_DATA) {
            // Longer than a command line may be: the rest of it is read and passed over.
            char rest[4096];
            while (!ReadFile(pipe, rest, sizeof(rest), &got, nullptr) && GetLastError() == ERROR_MORE_DATA) {
            }
        } else {
            return;  // the window has closed its end
        }
        DWORD wrote = 0;
        if (!WriteFile(pipe, &code, sizeof(code), &wrote, nullptr) || wrote != sizeof(code)) return;
    }
}

}  // namespace wire

}  // namespace commit
