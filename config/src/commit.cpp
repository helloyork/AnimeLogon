#include "commit.h"

#include <windows.h>
#include <aclapi.h>
#include <sddl.h>
#include <shellapi.h>
#include <tlhelp32.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <new>
#include <system_error>

#include "animelogon/files.h"
#include "animelogon/log.h"
#include "animelogon/machine.h"
#include "animelogon/others.h"
#include "animelogon/paths.h"
#include "animelogon/secure.h"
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
    {L"--update-component", {Arg::ImportedId, Arg::Dir}},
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
    case Arg::FileKind: return value == L"audio" || value == L"font" || value == L"image" || value == L"video" || value == L"picture" || value == L"shape";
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
constexpr const wchar_t *kCommitPlugin = L"--commit-plugin";

// The arguments a command line holds, after the program name it lacks.
std::vector<std::wstring> ArgsOf(const std::wstring &line) {
    int argc = 0;
    wchar_t **argv = CommandLineToArgvW((L"animelogon.exe " + line).c_str(), &argc);
    if (!argv) return {};
    std::vector<std::wstring> list(argv + 1, argv + argc);
    LocalFree(argv);
    return list;
}

// The import directories a parsed command names.
std::vector<std::wstring> DirsOf(const Command &c) {
    std::vector<std::wstring> dirs;
    for (const Spec &s : kSpecs)
        if (c.name == s.name)
            for (size_t i = 0; i < s.args.size() && i < c.args.size(); ++i)
                if (s.args[i] == Arg::Dir) dirs.push_back(c.args[i]);
    return dirs;
}

// Runs parsed commands in order against `target`, each logged after `label`; the first failure
// stops the rest. Before any runs, every import directory they name must be one the account that
// asked made (`accounts`, StagedBy): what it holds is read here with rights that account may not
// have, such as to another account's profile. Empty `accounts`: who asked could not be read (a
// standard user's window, whose helper runs as the administrator who typed a password, may not be
// opened by it), and that is said in the log instead.
int RunCommands(const std::vector<Command> &commands, const store::Target &target, const std::vector<std::wstring> &accounts,
                const wchar_t *label) {
    for (const Command &c : commands)
        for (const std::wstring &dir : DirsOf(c)) {
            std::wstring why;
            if (accounts.empty()) {
                ALOG(L"%s: %s %s -- the account that asked cannot be read, so whose directory it is is not checked", label,
                     c.name.c_str(), dir.c_str());
            } else if (!StagedBy(dir, accounts, &why)) {
                ALOG(L"%s: %s %s -- refused: %s", label, c.name.c_str(), dir.c_str(), why.c_str());
                return kBadArgs;
            }
        }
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
    if (n == L"--update-component") return store::UpdateComponent(t, c.args.at(0), c.args.at(1));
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

// Whether `process` began before this one did. The window that started this helper did; a process
// that was given the window's id after the window ended did not.
static bool StartedBeforeThis(HANDLE process) {
    FILETIME theirs{}, mine{}, ended{}, kernel{}, user{};
    return GetProcessTimes(process, &theirs, &ended, &kernel, &user) && GetProcessTimes(GetCurrentProcess(), &mine, &ended, &kernel, &user) &&
           CompareFileTime(&theirs, &mine) <= 0;
}

// The helper that stays for its window (--serve): runs what the window that started it sends, until
// the window closes the pipe or its process ends, whichever comes first. For a window of another
// account it runs one command line and leaves.
static int Serve(const std::wstring &token, DWORD window) {
    HANDLE pipe = wire::Dial(token);
    if (pipe == INVALID_HANDLE_VALUE) {
        ALOG(L"commit: the window's pipe cannot be opened (%lu)", GetLastError());
        return kFailed;
    }
    // Opened before the pipe's other end is checked and held while this helper serves, so that the
    // id the pipe gives stays the window's, and waited on with the pipe: another program of the
    // window's account that took a copy of the window's end of the pipe has no helper once the window
    // has ended. A window of another account may not be opened at all.
    HANDLE process = window ? OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, window) : nullptr;
    // The pipe is taken from no one else: the process at its other end must be the window that
    // asked for this helper.
    ULONG server = 0;
    if (!window || !GetNamedPipeServerProcessId(pipe, &server) || server != window) {
        ALOG(L"commit: the pipe is not the window's that started this helper (%lu, not %lu)", server, window);
        if (process) CloseHandle(process);
        CloseHandle(pipe);
        return kFailed;
    }
    // Staying for a window of another account would let whatever runs as that account have this
    // one's rights, unasked, for as long as the window is open.
    const std::wstring mine = secure::ProcessUser(GetCurrentProcess());
    const std::wstring theirs = process && StartedBeforeThis(process) ? secure::ProcessUser(process) : std::wstring();
    const bool stays = StaysFor(mine, theirs);
    if (stays)
        ALOG(L"commit: serving window %lu", window);
    else
        ALOG(L"commit: window %lu runs as %s, this helper as %s -- one command line, then this helper leaves", window,
             theirs.empty() ? L"an account this helper cannot read" : theirs.c_str(), mine.c_str());
    // Whose the import directories it names must be: the window's.
    const std::vector<std::wstring> accounts = process && StartedBeforeThis(process) ? AccountsOf(process) : std::vector<std::wstring>();
    if (wire::Greet(pipe, stays))
        wire::Answer(pipe, [&accounts](const std::wstring &line) { return ServeLine(line, store::Disk(), accounts); }, stays ? 0 : 1,
                     process);
    const bool ended = process && WaitForSingleObject(process, 0) == WAIT_OBJECT_0;
    if (process) CloseHandle(process);
    CloseHandle(pipe);
    if (!stays) ALOG(L"commit: answered window %lu, and leaves", window);
    else ALOG(ended ? L"commit: window %lu has ended" : L"commit: window %lu has closed", window);
    return kOk;
}

static int RunHelper(const std::vector<std::wstring> &args) {
    // Whatever this runs as, it should not keep the folder it was started in from being removed or
    // ejected while it runs (the helper that stays lasts as long as its window), nor find anything
    // there: everything it opens is named by a full path.
    wchar_t system[MAX_PATH];
    if (GetSystemDirectoryW(system, ARRAYSIZE(system))) SetCurrentDirectoryW(system);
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
    if (!serve) {
        // The import directories named must be the account's that asked: the program that started
        // this one, while it runs. One that has ended, or whose id another process has since, cannot
        // be read (RunCommands).
        std::vector<std::wstring> accounts;
        if (HANDLE asker = parent ? OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, parent) : nullptr) {
            if (StartedBeforeThis(asker)) accounts = AccountsOf(asker);
            CloseHandle(asker);
        }
        return RunCommands(commands, store::Disk(), accounts, L"commit");
    }
    return Serve(args[1], parent);
}

int Contained(const std::function<int()> &helper) {
    try {
        return helper();
    } catch (const std::bad_alloc &) {
        ALOG(L"commit: there is not the memory to finish -- this helper leaves");
    } catch (const std::system_error &e) {
        ALOG(L"commit: a thread cannot be started (%s) -- this helper leaves", FromUtf8(e.what()).c_str());
    }
    return kFailed;
}

int Run(const std::vector<std::wstring> &args) {
    return Contained([&] { return RunHelper(args); });
}

int RunLine(const std::wstring &line, const store::Target &target, const std::vector<std::wstring> &accounts) {
    std::vector<Command> commands;
    if (Parse(ArgsOf(line), &commands) != kOk) {
        ALOG(L"commit: bad arguments");
        return kBadArgs;
    }
    return RunCommands(commands, target, accounts, L"commit");
}

bool InstallsPlugin(const std::wstring &line) {
    // Read word by word rather than parsed, so that a line that would not parse counts too.
    for (const std::wstring &word : ArgsOf(line))
        if (word == kCommitPlugin) return true;
    return false;
}

int ServeLine(const std::wstring &line, const store::Target &target, const std::vector<std::wstring> &accounts) {
    if (InstallsPlugin(line)) {
        ALOG(L"commit: %s came down the window's pipe -- refused, a plugin is installed only on a prompt of its own", kCommitPlugin);
        return kBadArgs;
    }
    return RunLine(line, target, accounts);
}

bool StaysFor(const std::wstring &helperAccount, const std::wstring &windowAccount) {
    return !helperAccount.empty() && helperAccount == windowAccount;
}

std::vector<std::wstring> AccountsOf(HANDLE process) {
    std::vector<std::wstring> accounts;
    HANDLE token = nullptr;
    if (!process || !OpenProcessToken(process, TOKEN_QUERY, &token)) return accounts;
    // Its user first, then the owner it gives what it makes, when that is another.
    for (const TOKEN_INFORMATION_CLASS which : {TokenUser, TokenOwner}) {
        DWORD size = 0;
        GetTokenInformation(token, which, nullptr, 0, &size);
        std::vector<uint8_t> info(size);
        PSID sid = nullptr;
        if (size && GetTokenInformation(token, which, info.data(), size, &size))
            sid = which == TokenUser ? reinterpret_cast<TOKEN_USER *>(info.data())->User.Sid : reinterpret_cast<TOKEN_OWNER *>(info.data())->Owner;
        wchar_t *text = nullptr;
        if (!sid || !ConvertSidToStringSidW(sid, &text)) break;
        if (std::find(accounts.begin(), accounts.end(), text) == accounts.end()) accounts.push_back(text);
        LocalFree(text);
    }
    CloseHandle(token);
    return accounts;
}

bool StagedBy(const std::wstring &dir, const std::vector<std::wstring> &accounts, std::wstring *why) {
    std::wstring local;
    if (!why) why = &local;
    // The directory itself: a link in its place is not followed, and is refused below.
    const HANDLE h = CreateFileW(dir.c_str(), READ_CONTROL | FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                 nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        *why = Format(L"it cannot be opened (%lu)", GetLastError());
        return false;
    }
    BY_HANDLE_FILE_INFORMATION fi{};
    PSID owner = nullptr;
    PSECURITY_DESCRIPTOR sd = nullptr;
    wchar_t *text = nullptr;
    bool ok = false;
    if (!GetFileInformationByHandle(h, &fi))
        *why = Format(L"its attributes cannot be read (%lu)", GetLastError());
    else if (!(fi.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || (fi.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
        *why = L"it is not a directory";
    else if (GetSecurityInfo(h, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION, &owner, nullptr, nullptr, nullptr, &sd) != ERROR_SUCCESS ||
             !owner || !ConvertSidToStringSidW(owner, &text))
        *why = L"its owner cannot be read";
    else if (std::find(accounts.begin(), accounts.end(), text) == accounts.end())
        *why = std::wstring(L"it is owned by ") + text + L", not by the account that asked";
    else
        ok = true;
    if (text) LocalFree(text);
    if (sd) LocalFree(sd);
    CloseHandle(h);
    return ok;
}

Route RouteFor(const std::wstring &args, bool helperRefused) {
    return helperRefused || InstallsPlugin(args) ? Route::OneTime : Route::Helper;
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
    return RunCommands(commands, scratch::PlainTarget(paths::DataDir()), AccountsOf(GetCurrentProcess()), L"commit (sandbox)");
}

namespace {

// How long a helper just started has to open its end of the pipe.
constexpr DWORD kHelperStartMs = 30000;

// The elevated helper this process started, while it lasts.
struct Helper {
    HANDLE pipe = INVALID_HANDLE_VALUE;  // the window's end
    HANDLE process = nullptr;
    bool stays = false;  // what it said as it came on: false, it answers one command line and leaves
    void End() {
        // Closing the window's end is what makes the helper leave.
        if (pipe != INVALID_HANDLE_VALUE) CloseHandle(pipe);
        if (process) CloseHandle(process);
        pipe = INVALID_HANDLE_VALUE;
        process = nullptr;
        stays = false;
    }
};

std::mutex g_helperLock;
Helper g_helper;
// A helper has said it runs as another account than this process: from then on, for as long as this
// process runs, each command line takes a one-time elevated child and a prompt of its own.
bool g_helperRefused = false;
// RunElevated under way: on any thread, and on this one.
std::atomic<int> g_elevating{0};
thread_local bool t_elevating = false;

// Waits for the helper just started to open the other end of `pipe`, makes sure that end is that
// very process, and hears whether it stays. ERROR_SUCCESS, or why not.
DWORD AwaitHelper(HANDLE pipe, HANDLE process, bool *stays) {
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
    // A helper that leaves before it says anything (not elevated after all, say) leaves its exit code.
    if (e == ERROR_SUCCESS && !wire::AwaitGreeting(pipe, process, kHelperStartMs, stays)) e = ERROR_INVALID_DATA;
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
    bool stays = false;
    const DWORD e = AwaitHelper(pipe, ei.hProcess, &stays);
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
    ALOG(L"commit: elevated helper %lu started%s", GetProcessId(ei.hProcess), stays ? L"" : L", for one command line");
    h->pipe = pipe;
    h->process = ei.hProcess;
    h->stays = stays;
    return kOk;
}

// Runs `args` as the one-time elevated child (the command line itself, without --serve) on a prompt
// of its own, and waits for it: its exit code, or kDeclined.
int RunOnce(HWND owner, const std::wstring &args) {
    // The prompt takes the foreground, and gives it to the child; the window that asked takes it
    // back afterwards, if it had it to begin with.
    const bool front = owner && GetForegroundWindow() == owner;
    const auto comeBack = [&] {
        if (front && GetForegroundWindow() != owner) SetForegroundWindow(owner);
    };
    wchar_t self[MAX_PATH * 2];
    GetModuleFileNameW(nullptr, self, ARRAYSIZE(self));
    SHELLEXECUTEINFOW ei{};
    ei.cbSize = sizeof(ei);
    ei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
    ei.hwnd = owner;
    ei.lpVerb = L"runas";
    ei.lpFile = self;
    ei.lpParameters = args.c_str();
    ei.nShow = SW_HIDE;
    if (!ShellExecuteExW(&ei) || !ei.hProcess) {
        const int code = GetLastError() == ERROR_CANCELLED ? kDeclined : kFailed;
        comeBack();
        ALOG(L"commit: the one-time elevated child did not start (%d)", code);
        return code;
    }
    const DWORD child = GetProcessId(ei.hProcess);
    ALOG(L"commit: one-time elevated child %lu started", child);
    WaitForSingleObject(ei.hProcess, INFINITE);
    DWORD code = kFailed;
    GetExitCodeProcess(ei.hProcess, &code);
    CloseHandle(ei.hProcess);
    comeBack();
    ALOG(L"commit: one-time elevated child %lu left with %lu", child, code);
    return (int)code;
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
    // A plugin's program runs as SYSTEM on the logon screen: its installing is approved on a prompt
    // of its own, whatever helper is there. A window whose helper runs as another account asks
    // each time, as the one-time child always did.
    if (RouteFor(args, g_helperRefused) == Route::OneTime) {
        ALOG(g_helperRefused ? L"commit: a prompt of its own, as this window's helper runs as another account"
                             : L"commit: a prompt of its own, to install a plugin");
        return RunOnce(owner, args);
    }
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
    if (!g_helper.stays) {
        // It runs as another account (a standard user typed an administrator's password): it took
        // this one command line and leaves, and none is started again for this window.
        ALOG(L"commit: elevated helper %lu runs as another account than this window -- each change from now on takes a prompt of its own",
             GetProcessId(g_helper.process));
        g_helper.End();
        g_helperRefused = true;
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
    // The window gets its own end as it makes the pipe, whatever this says. The pipe's owner is the
    // window's account, which Windows would otherwise let read and change this list whatever it says:
    // an entry for OWNER RIGHTS that grants nothing takes that away, so that no other program of the
    // account can open the pipe to rewrite it.
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(kPipeSddl, SDDL_REVISION_1, &sd, nullptr))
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
    // Overlapped, so that the helper can wait for a command line and for its window's end at once.
    HANDLE pipe = CreateFileW(PipeName(token).c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                              FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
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

namespace {

// The helper's first four bytes: "STAY", it stays for the window's command lines until the window
// closes; "ONCE", it answers one and leaves.
constexpr int32_t kStays = 0x59415453;
constexpr int32_t kOnce = 0x45434E4F;

// Waits for what was just started on `pipe` with `ov` (`started`: what the call returned) to finish,
// for at most `ms`, unless `other` is signalled first: then it is cancelled. `other` is the process
// at the far end, the helper for the window and the window for the helper, or none. True when it
// finished, with the bytes it moved in `n`; finished after all, though the other process went, it
// counts.
bool Finish(HANDLE pipe, OVERLAPPED *ov, HANDLE other, DWORD ms, BOOL started, DWORD *n) {
    if (!started && GetLastError() != ERROR_IO_PENDING) return false;
    HANDLE both[] = {ov->hEvent, other};
    if (WaitForMultipleObjects(other ? 2 : 1, both, FALSE, ms) != WAIT_OBJECT_0) CancelIoEx(pipe, ov);
    return GetOverlappedResult(pipe, ov, n, TRUE) != FALSE;
}

}  // namespace

bool Greet(HANDLE pipe, bool stays) {
    const int32_t words = stays ? kStays : kOnce;
    OVERLAPPED ov{};
    ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!ov.hEvent) return false;
    DWORD wrote = 0;
    const bool said = Finish(pipe, &ov, nullptr, INFINITE, WriteFile(pipe, &words, sizeof(words), nullptr, &ov), &wrote) && wrote == sizeof(words);
    CloseHandle(ov.hEvent);
    return said;
}

bool AwaitGreeting(HANDLE pipe, HANDLE helper, unsigned long ms, bool *stays) {
    OVERLAPPED ov{};
    ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!ov.hEvent) return false;
    int32_t words = 0;
    DWORD n = 0;
    const bool heard = Finish(pipe, &ov, helper, ms, ReadFile(pipe, &words, sizeof(words), nullptr, &ov), &n) && n == sizeof(words);
    CloseHandle(ov.hEvent);
    if (!heard || (words != kStays && words != kOnce)) return false;
    *stays = words == kStays;
    return true;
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
    DWORD n = 0;
    bool ok = Finish(pipe, &ov, helper, INFINITE, WriteFile(pipe, line.data(), (DWORD)bytes, nullptr, &ov), &n) && n == bytes;
    int32_t answer = kFailed;
    if (ok) {
        ResetEvent(ov.hEvent);
        ok = Finish(pipe, &ov, helper, INFINITE, ReadFile(pipe, &answer, sizeof(answer), nullptr, &ov), &n) && n == sizeof(answer);
    }
    CloseHandle(ov.hEvent);
    if (ok) *code = answer;
    return ok;
}

void Answer(HANDLE pipe, const std::function<int(const std::wstring &)> &run, unsigned most, HANDLE window) {
    std::vector<wchar_t> text(kMaxLineBytes / sizeof(wchar_t));
    OVERLAPPED ov{};
    ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!ov.hEvent) return;
    // Each transfer waits for the window too: once it has ended, one still under way is cancelled
    // and nothing more is read, whoever else holds the window's end of the pipe.
    const auto read = [&](void *into, DWORD size, DWORD *got) {
        ResetEvent(ov.hEvent);
        return Finish(pipe, &ov, window, INFINITE, ReadFile(pipe, into, size, nullptr, &ov), got);
    };
    const auto ended = [window] { return window && WaitForSingleObject(window, 0) != WAIT_TIMEOUT; };
    for (unsigned answered = 0; most == 0 || answered < most; ++answered) {
        DWORD got = 0;
        int32_t code = kBadArgs;
        if (read(text.data(), kMaxLineBytes, &got)) {
            // A line that came as the window ended, or after, is not the window's to have run.
            if (ended()) break;
            if (got % sizeof(wchar_t) == 0) code = run(std::wstring(text.data(), got / sizeof(wchar_t)));
        } else if (GetLastError() == ERROR_MORE_DATA) {
            // Longer than a command line may be: the rest of it is read and passed over.
            char rest[4096];
            while (!read(rest, sizeof(rest), &got) && GetLastError() == ERROR_MORE_DATA) {
            }
        } else {
            break;  // the window has closed its end, or has ended
        }
        DWORD wrote = 0;
        ResetEvent(ov.hEvent);
        if (!Finish(pipe, &ov, window, INFINITE, WriteFile(pipe, &code, sizeof(code), nullptr, &ov), &wrote) || wrote != sizeof(code)) break;
    }
    CloseHandle(ov.hEvent);
}

}  // namespace wire

}  // namespace commit
