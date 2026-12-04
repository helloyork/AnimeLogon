#include "devconsole.h"

#include <windows.h>

#include <atomic>
#include <list>
#include <map>
#include <memory>
#include <thread>

#include "animelogon/text.h"
#include "console.h"
#include "lineedit.h"
#include "project.h"
#include "session.h"

namespace fs = std::filesystem;
using animelogon::Format;
using animelogon::FromUtf8;

namespace alc {

namespace {

const std::vector<std::wstring> kCommands = {L"feed", L"secret", L"call", L"listen", L"unlisten", L"reload", L"shot", L"clear", L"help", L"quit", L"exit"};

// How each command is written in the console, for help and for a line that is not one.
const std::map<std::wstring, std::wstring> kWritten = {
    {L"feed", L"feed get [<key>] | feed set <key> <json> | feed remove <key> | feed samples"},
    {L"secret", L"secret <module> <value> | secret <module> --clear"},
    {L"call", L"call <namespace> <action> [<text>]"},
    {L"listen", L"listen <namespace> <event> [--once]"},
    {L"shot", L"shot [<out.png>]"},
};

const wchar_t *kHelp =
    L"Commands for this session, as alc dev takes them from another terminal, without \"alc dev\":\n"
    L"  feed get [<key>] | set <key> <json> | remove <key> | samples\n"
    L"                       Reads or fills in the component's Feed, as the Component data page does.\n"
    L"  secret <module> <value> | <module> --clear\n"
    L"                       Fills in a token for one of its modules.\n"
    L"  call <namespace> <action> [<text>]\n"
    L"                       Calls one of its actions and prints the answer.\n"
    L"  listen <namespace> <event> [--once]\n"
    L"                       Prints each such event it sends, here, until unlisten.\n"
    L"  unlisten             Stops printing events.\n"
    L"  reload               Loads it again, as saving a file does.\n"
    L"  shot [<out.png>]     Saves what the window shows (.alc\\build\\shot.png by default).\n"
    L"  clear                Empties the screen.\n"
    L"  quit                 Ends the session, as closing its window does; so do exit and Ctrl+C.\n"
    L"After feed set, call and secret <module>, the rest of the line is taken as typed: no quotes needed.\n"
    L"Up and Down bring back the lines typed before, Tab completes a command, Esc empties the line.";

// A pipe the parser writes to and alc reads; its write end handed to the parser.
struct OutputPipe {
    HANDLE read = nullptr, write = nullptr;
    bool Make() {
        SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
        if (!CreatePipe(&read, &write, &sa, 0)) return false;
        SetHandleInformation(read, HANDLE_FLAG_INHERIT, 0);
        return true;
    }
    ~OutputPipe() {
        if (read) CloseHandle(read);
        if (write) CloseHandle(write);
    }
};

// What the parser prints, a line at a time, to `say` (UTF-8, as the parser writes).
void Relay(HANDLE from, const std::function<void(const std::wstring &)> &say) {
    std::string pending;
    char chunk[4096];
    DWORD got = 0;
    while (ReadFile(from, chunk, sizeof(chunk), &got, nullptr) && got) {
        pending.append(chunk, got);
        for (size_t end; (end = pending.find('\n')) != std::string::npos;) {
            std::string line = pending.substr(0, end);
            pending.erase(0, end + 1);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            say(FromUtf8(line));
        }
    }
    if (!pending.empty()) say(FromUtf8(pending));
}

// Ctrl+Break reaches every program on the console: the session closes itself, and alc waits for it
// rather than ending first and leaving the console as the line editor set it.
BOOL WINAPI Stay(DWORD type) { return type == CTRL_C_EVENT || type == CTRL_BREAK_EVENT; }

// One `listen` typed: its own connection to the session, read on a thread of its own.
struct Listener {
    std::atomic<bool> stop{false};
    std::thread thread;
};

class Run {
public:
    Run(const fs::path &root, Console *console) : root_(root), console_(console) {
        out_.print = [this](const std::wstring &s) { console_->Print(s); };
        out_.complain = [this](const std::wstring &s) { console_->Complain(s); };
    }

    bool Start(const fs::path &parser, const std::vector<std::wstring> &command, std::wstring *why);
    void Loop();
    int Finish();

private:
    bool Connected();
    void Listen(const std::vector<std::wstring> &args);
    void Unlisten();
    void Do(const std::wstring &line, bool *quit);

    fs::path root_;
    Console *console_;
    Out out_;
    PROCESS_INFORMATION child_{};
    OutputPipe stdout_, stderr_;
    std::thread readOut_, readErr_, watch_;
    std::atomic<bool> ended_{false};
    Session session_;
    bool connected_ = false;
    std::list<std::unique_ptr<Listener>> listeners_;
};

bool Run::Start(const fs::path &parser, const std::vector<std::wstring> &command, std::wstring *why) {
    if (!stdout_.Make() || !stderr_.Make()) {
        *why = L"no pipe for the parser's output";
        return false;
    }
    // The parser reads nothing: the console's keys are alc's.
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    const HANDLE nothing = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
    // Only these three handles go to the parser, and so on to nothing it starts.
    HANDLE handed[] = {nothing, stdout_.write, stderr_.write};
    SIZE_T size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
    std::vector<uint8_t> list(size);
    auto *attributes = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(list.data());
    bool ok = InitializeProcThreadAttributeList(attributes, 1, 0, &size) &&
              UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, handed, sizeof(handed), nullptr, nullptr);
    STARTUPINFOEXW si{};
    si.StartupInfo.cb = sizeof(si);
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    si.StartupInfo.hStdInput = nothing;
    si.StartupInfo.hStdOutput = stdout_.write;
    si.StartupInfo.hStdError = stderr_.write;
    si.lpAttributeList = attributes;
    std::wstring line = CommandLine(parser, command);
    ok = ok && CreateProcessW(parser.c_str(), line.data(), nullptr, nullptr, TRUE, EXTENDED_STARTUPINFO_PRESENT, nullptr, nullptr, &si.StartupInfo, &child_);
    const DWORD error = GetLastError();
    DeleteProcThreadAttributeList(attributes);
    if (nothing != INVALID_HANDLE_VALUE) CloseHandle(nothing);
    // The parser holds the write ends now: alc's reads end when it does.
    CloseHandle(stdout_.write);
    CloseHandle(stderr_.write);
    stdout_.write = stderr_.write = nullptr;
    if (!ok) {
        *why = Format(L"%s could not be started (%lu)", parser.c_str(), error);
        return false;
    }
    CloseHandle(child_.hThread);
    child_.hThread = nullptr;
    SetConsoleCtrlHandler(Stay, TRUE);
    readOut_ = std::thread([this] { Relay(stdout_.read, out_.print); });
    readErr_ = std::thread([this] { Relay(stderr_.read, out_.complain); });
    watch_ = std::thread([this] {
        WaitForSingleObject(child_.hProcess, INFINITE);
        ended_ = true;
        console_->Stop();
    });
    return true;
}

// The session's pipe, opened the first time a command needs it: the session makes it as it starts.
bool Run::Connected() {
    if (connected_) return true;
    for (int i = 0; i < 100 && !ended_; ++i) {
        if (session_.OpenServedBy(root_, child_.dwProcessId, out_)) {
            connected_ = true;
            return true;
        }
        Sleep(100);
    }
    console_->Complain(ended_ ? L"The session has ended." : L"The session has not opened its pipe; try again in a moment.");
    return false;
}

void Run::Listen(const std::vector<std::wstring> &args) {
    std::vector<std::wstring> words = args;
    bool once = false;
    for (auto it = words.begin(); it != words.end();)
        if (*it == L"--once") {
            once = true;
            it = words.erase(it);
        } else {
            ++it;
        }
    if (words.size() != 2) {
        console_->Complain(L"usage: " + kWritten.at(L"listen"));
        return;
    }
    auto l = std::make_unique<Listener>();
    Listener *mine = l.get();
    const std::wstring params = ListenParams(words[0], words[1]);
    const DWORD server = child_.dwProcessId;
    mine->thread = std::thread([this, mine, params, once, server] {
        Session s;
        Out out = out_;
        if (!s.OpenServedBy(root_, server, out)) {
            out.complain(L"The session's pipe could not be opened to listen.");
            return;
        }
        if (s.Ask(L"listen", params) != kOk) return;
        while (!mine->stop && !ended_) {
            std::string body;
            if (!s.client().Receive(&body, 200)) continue;
            std::wstring text, event;
            if (!EventLine(body, false, &text, &event)) continue;
            out.print(event + L": " + text);
            if (once) return;
        }
    });
    listeners_.push_back(std::move(l));
}

void Run::Unlisten() {
    for (auto &l : listeners_) l->stop = true;
    for (auto &l : listeners_)
        if (l->thread.joinable()) l->thread.join();
    listeners_.clear();
}

void Run::Do(const std::wstring &line, bool *quit) {
    const std::vector<std::wstring> words = SplitLine(line, WordsBeforeRest(line));
    if (words.empty()) return;
    const std::wstring &command = words[0];
    const std::vector<std::wstring> args(words.begin() + 1, words.end());
    auto usage = [&](int code) {
        if (code == kUsage) console_->Complain(L"usage: " + kWritten.at(command));
    };
    if (command == L"quit" || command == L"exit") {
        *quit = true;
    } else if (command == L"help" || command == L"?") {
        console_->Print(kHelp);
    } else if (command == L"clear" || command == L"cls") {
        console_->Clear();
    } else if (command == L"feed") {
        if (Connected()) usage(Feed(session_, args, out_, true));
    } else if (command == L"secret") {
        if (Connected()) usage(Secret(session_, args, out_, true));
    } else if (command == L"call") {
        if (Connected()) usage(Call(session_, args, out_, true));
    } else if (command == L"listen") {
        Listen(args);
    } else if (command == L"unlisten") {
        Unlisten();
    } else if (command == L"reload") {
        if (!args.empty()) return console_->Complain(L"usage: reload");
        if (Connected()) session_.Ask(L"reload", L"{}");
    } else if (command == L"shot") {
        if (args.size() > 1) return usage(kUsage);
        const fs::path out = args.empty() ? WorkFolder(root_, L"build") / L"shot.png" : fs::absolute(args[0]);
        json::Value r;
        if (Connected() && session_.Ask(L"shot", L"{\"out\":" + JsonString(out.wstring()) + L"}", &r) == kOk)
            console_->Print(L"The picture is in " + r[L"out"].Str() + L".");
    } else if (command == L"alc" || (command == L"dev" && !args.empty())) {
        // alc's own command line typed here (alc dev feed ...): the same command.
        Do(line.substr(line.find(command) + command.size()), quit);
    } else {
        console_->Complain(L"There is no command \"" + command + L"\" here; help lists them.");
    }
}

void Run::Loop() {
    console_->Print(L"Type help for the commands; quit or Ctrl+C ends the session.");
    std::wstring line;
    bool quit = false;
    while (!quit && !ended_ && console_->Read(&line)) Do(line, &quit);
}

int Run::Finish() {
    // Closed as the window's close button closes it, the scripts getting their on_stop; ended outright
    // when it does not close in time.
    if (!ended_) {
        if (Connected()) {
            json::Value ignored;
            session_.Ask(L"close", L"{}", &ignored);
        }
        if (WaitForSingleObject(child_.hProcess, 15000) == WAIT_TIMEOUT) {
            console_->Complain(L"The session did not close within 15 seconds: it was ended.");
            TerminateProcess(child_.hProcess, kRefused);
        }
    }
    watch_.join();
    Unlisten();
    // The parser has ended; what it started might still hold its output's write ends.
    for (std::thread *t : {&readOut_, &readErr_}) {
        if (WaitForSingleObject(t->native_handle(), 3000) == WAIT_TIMEOUT) CancelSynchronousIo(t->native_handle());
        t->join();
    }
    SetConsoleCtrlHandler(Stay, FALSE);
    DWORD code = 1;
    GetExitCodeProcess(child_.hProcess, &code);
    CloseHandle(child_.hProcess);
    return (int)code;
}

}  // namespace

int DevConsole(const fs::path &parser, const std::vector<std::wstring> &command, const fs::path &root) {
    Console console;
    if (!console.Open(root.filename().wstring() + L"> ", kCommands)) return -1;
    Run run(root, &console);
    std::wstring why;
    if (!run.Start(parser, command, &why)) {
        console.Close();
        std::fwprintf(stderr, L"%s\n", why.c_str());
        return kNoParser;
    }
    run.Loop();
    const int code = run.Finish();
    console.Close();
    return code;
}

}  // namespace alc
