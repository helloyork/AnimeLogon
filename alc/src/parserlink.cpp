#include "parserlink.h"

#include <windows.h>

#include "animelogon/alcprotocol.h"
#include "animelogon/text.h"
#include "json.h"
#include "project.h"

namespace alc {
namespace fs = std::filesystem;
namespace protocol = animelogon::alcprotocol;

namespace {

std::wstring Environment(const wchar_t *name) {
    wchar_t value[2048]{};
    const DWORD n = GetEnvironmentVariableW(name, value, ARRAYSIZE(value));
    return n && n < ARRAYSIZE(value) ? std::wstring(value, n) : std::wstring();
}

bool Exists(const fs::path &p) {
    std::error_code ec;
    return fs::is_regular_file(p, ec);
}

Found Find(const std::wstring &given, const wchar_t *variable, const wchar_t *program) {
    Found f;
    const std::wstring dir = InstallDir();
    if (!dir.empty()) f.version = FileVersion(fs::path(dir) / L"animelogon.exe");
    if (!given.empty()) return f.path = given, f.from = L"the command line", f;
    if (const std::wstring v = Environment(variable); !v.empty()) return f.path = v, f.from = variable, f;
    if (dir.empty()) return f;
    f.from = L"AnimeLogon";
    if (Exists(fs::path(dir) / program)) f.path = fs::path(dir) / program;
    return f;
}

}  // namespace

std::wstring InstallDir() {
    wchar_t value[MAX_PATH]{};
    DWORD size = sizeof(value);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\AnimeLogon", L"InstallDir", RRF_RT_REG_SZ, nullptr, value, &size) != ERROR_SUCCESS)
        return L"";
    return value;
}

std::wstring FileVersion(const fs::path &program) {
    DWORD handle = 0;
    const DWORD size = GetFileVersionInfoSizeW(program.c_str(), &handle);
    if (!size) return L"";
    std::vector<uint8_t> info(size);
    if (!GetFileVersionInfoW(program.c_str(), 0, size, info.data())) return L"";
    VS_FIXEDFILEINFO *fixed = nullptr;
    UINT length = 0;
    if (!VerQueryValueW(info.data(), L"\\", reinterpret_cast<void **>(&fixed), &length) || !fixed) return L"";
    return animelogon::Format(L"%u.%u.%u", HIWORD(fixed->dwFileVersionMS), LOWORD(fixed->dwFileVersionMS), HIWORD(fixed->dwFileVersionLS));
}

Found FindParser(const std::wstring &given) { return Find(given, L"ALC_PARSER", L"parser.exe"); }
Found FindApp(const std::wstring &given) { return Find(given, L"ALC_APP", L"animelogon.exe"); }

Link Connect(const std::wstring &given) {
    Link link;
    link.parser = FindParser(given);
    if (link.parser.path.empty()) {
        if (link.parser.from.empty())
            link.problem = L"AnimeLogon is not installed. Get it from https://github.com/helloyork/AnimeLogon/releases/latest; "
                           L"to use a build of it, set ALC_PARSER to its parser.exe.";
        else
            link.problem = L"AnimeLogon " + (link.parser.version.empty() ? std::wstring(L"here") : link.parser.version) +
                           L" has no parser; alc needs AnimeLogon 1.1 or later.";
        return link;
    }
    if (!Exists(link.parser.path)) {
        link.problem = link.parser.path.wstring() + L" (from " + link.parser.from + L") is not there.";
        return link;
    }
    std::string out;
    std::wstring why;
    const int code = Capture(link.parser.path, {L"hello", L"--json"}, &out, &why);
    json::Value hello;
    if (code != 0 || !json::Parse(animelogon::FromUtf8(out), &hello) || !hello[L"protocol"].IsObject()) {
        link.problem = link.parser.path.wstring() + L" did not say which protocol it speaks" + (why.empty() ? L"" : L": " + why) + L".";
        return link;
    }
    link.hello.oldest = (int)hello[L"protocol"][L"oldest"].Num();
    link.hello.newest = (int)hello[L"protocol"][L"newest"].Num();
    link.hello.animelogon = hello[L"animelogon"].Str();
    link.hello.arch = hello[L"arch"].Str();
    link.hello.programs = hello[L"programs"].Str();
    link.hello.build = (int)hello[L"build"].Num();
    link.hello.plugins = hello[L"formats"][L"plugin"].IsArray() && !hello[L"formats"][L"plugin"].Items().empty();
    link.hello.lsp = hello[L"lsp"].Bool();
    int version = 0;
    switch (protocol::Meet(protocol::kAlcOldest, protocol::kAlcNewest, link.hello.oldest, link.hello.newest, &version)) {
        case protocol::Meeting::Agreed: link.protocol = version; break;
        case protocol::Meeting::AlcTooOld:
            link.problem = L"This alc is too old for AnimeLogon " + link.hello.animelogon +
                           L". Update it: alc update.";
            break;
        case protocol::Meeting::ParserTooOld:
            link.problem = L"AnimeLogon " + link.hello.animelogon + L" is too old for this alc. Update AnimeLogon, or install an older alc.";
            break;
    }
    return link;
}

std::vector<std::wstring> Command(const Link &link, const std::wstring &command, std::vector<std::wstring> arguments) {
    std::vector<std::wstring> all = {command, L"--protocol", std::to_wstring(link.protocol)};
    all.insert(all.end(), arguments.begin(), arguments.end());
    return all;
}

namespace {

// Ctrl+C and the console closing reach every program on the console: the parser ends itself (a
// session closes its window, its scripts getting their on_stop), and alc waits for it.
BOOL WINAPI Wait(DWORD) { return TRUE; }

HANDLE Inheritable(DWORD which) {
    const HANDLE h = GetStdHandle(which);
    if (h && h != INVALID_HANDLE_VALUE) SetHandleInformation(h, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);
    return h;
}

// Runs a program on alc's console (its output to `output` when given) and waits for it, or hands
// back its process to wait on.
int Spawn(const fs::path &program, const std::vector<std::wstring> &arguments, HANDLE output, std::wstring *why,
          HANDLE *process = nullptr) {
    STARTUPINFOW si{sizeof(si)};
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = Inheritable(STD_INPUT_HANDLE);
    si.hStdOutput = output ? output : Inheritable(STD_OUTPUT_HANDLE);
    si.hStdError = Inheritable(STD_ERROR_HANDLE);
    PROCESS_INFORMATION pi{};
    std::wstring line = CommandLine(program, arguments);
    if (!CreateProcessW(program.c_str(), line.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr, &si, &pi)) {
        if (why) *why = animelogon::Format(L"%s could not be started (%lu)", program.c_str(), GetLastError());
        return -1;
    }
    CloseHandle(pi.hThread);
    if (process) {
        *process = pi.hProcess;
        return 0;
    }
    SetConsoleCtrlHandler(Wait, TRUE);
    WaitForSingleObject(pi.hProcess, INFINITE);
    SetConsoleCtrlHandler(Wait, FALSE);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    return (int)code;
}

}  // namespace

int Run(const fs::path &program, const std::vector<std::wstring> &arguments, std::wstring *why) {
    return Spawn(program, arguments, nullptr, why);
}

// A program that outlives alc (the app) is given none of alc's handles: holding the write end of a
// pipe alc's output goes to, it would keep whatever reads that pipe (`$x = alc app`, an editor's
// task, CI) waiting until the app is closed.
bool Start(const fs::path &program, const std::vector<std::wstring> &arguments, std::wstring *why) {
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    std::wstring line = CommandLine(program, arguments);
    if (!CreateProcessW(program.c_str(), line.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        if (why) *why = animelogon::Format(L"%s could not be started (%lu)", program.c_str(), GetLastError());
        return false;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

int Capture(const fs::path &program, const std::vector<std::wstring> &arguments, std::string *out, std::wstring *why) {
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE readEnd = nullptr, writeEnd = nullptr;
    if (!CreatePipe(&readEnd, &writeEnd, &sa, 0)) {
        if (why) *why = L"no pipe for its output";
        return -1;
    }
    SetHandleInformation(readEnd, HANDLE_FLAG_INHERIT, 0);
    HANDLE process = nullptr;
    const int started = Spawn(program, arguments, writeEnd, why, &process);
    CloseHandle(writeEnd);
    if (started < 0) {
        CloseHandle(readEnd);
        return -1;
    }
    char buffer[8192];
    DWORD got = 0;
    while (ReadFile(readEnd, buffer, sizeof(buffer), &got, nullptr) && got) out->append(buffer, got);
    CloseHandle(readEnd);
    WaitForSingleObject(process, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(process, &code);
    CloseHandle(process);
    return (int)code;
}

}  // namespace alc
