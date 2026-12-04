#include "callcli.h"

#include <windows.h>

#include "animelogon/channels.h"
#include "animelogon/i18n.h"
#include "animelogon/text.h"

namespace app::callcli {
namespace {

using namespace animelogon;
namespace ch = animelogon::channels;

// --- the pipe --------------------------------------------------------------------------------

struct Pipe {
    HANDLE h = INVALID_HANDLE_VALUE;
    ~Pipe() {
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    }
};

// Connects to the service. False, with the Windows error, when there is none to connect to.
bool Connect(const Link &link, Pipe *pipe, DWORD *error) {
    const wchar_t *name = link.pipe ? link.pipe : ch::kPipeName;
    for (int tries = 0; tries < 20; ++tries) {
        // The service needs to know who is calling, nothing more: it may identify the caller, not
        // act as it.
        pipe->h = CreateFileW(name, GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION,
                              nullptr);
        if (pipe->h != INVALID_HANDLE_VALUE) break;
        *error = GetLastError();
        if (*error != ERROR_PIPE_BUSY) return false;
        WaitNamedPipeW(name, 1000);
    }
    if (pipe->h == INVALID_HANDLE_VALUE) return false;
    // Only a service runs in session 0: a program that made a pipe of the same name first is not
    // told what is sent.
    ULONG server = 0;
    DWORD mode = PIPE_READMODE_MESSAGE;
    if ((link.serviceOnly && (!GetNamedPipeServerSessionId(pipe->h, &server) || server != 0)) ||
        !SetNamedPipeHandleState(pipe->h, &mode, nullptr, nullptr)) {
        *error = ERROR_ACCESS_DENIED;
        CloseHandle(pipe->h);
        pipe->h = INVALID_HANDLE_VALUE;
        return false;
    }
    return true;
}

bool Send(HANDLE h, const std::string &message) {
    DWORD wrote = 0;
    return WriteFile(h, message.data(), (DWORD)message.size(), &wrote, nullptr) && wrote == message.size();
}

bool Receive(HANDLE h, std::string *out) {
    out->clear();
    char chunk[16 * 1024];
    while (out->size() <= ch::kMaxMessage) {
        DWORD got = 0;
        const BOOL ok = ReadFile(h, chunk, sizeof(chunk), &got, nullptr);
        if (!ok && GetLastError() != ERROR_MORE_DATA) return false;
        out->append(chunk, got);
        if (ok) return true;
    }
    return false;
}

std::wstring NotRunning(DWORD error) {
    return error == ERROR_FILE_NOT_FOUND || error == ERROR_ACCESS_DENIED ? i18n::Tr("cli.not_running")
                                                                         : i18n::Tr("cli.failed", {{L"why", Format(L"%lu", error)}});
}

// --- standard handles ------------------------------------------------------------------------

bool Usable(HANDLE h) { return h && h != INVALID_HANDLE_VALUE && GetFileType(h) != FILE_TYPE_UNKNOWN; }
bool IsConsole(HANDLE h) {
    DWORD mode = 0;
    return GetConsoleMode(h, &mode) != 0;
}

// Standard output and error as given, or the console of the program that started this one.
class Console {
public:
    Console() {
        out_ = GetStdHandle(STD_OUTPUT_HANDLE);
        err_ = GetStdHandle(STD_ERROR_HANDLE);
        if ((!Usable(out_) || !Usable(err_)) && AttachConsole(ATTACH_PARENT_PROCESS)) {
            if (!Usable(out_)) out_ = Own(CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr));
            if (!Usable(err_)) err_ = Own(CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr));
        }
    }
    ~Console() {
        for (HANDLE h : owned_) CloseHandle(h);
    }
    bool Line(bool error, const std::wstring &line) {
        HANDLE h = error ? err_ : out_;
        if (!Usable(h)) return false;
        const std::wstring text = line + L"\n";
        if (IsConsole(h)) {
            DWORD wrote = 0;
            return WriteConsoleW(h, text.data(), (DWORD)text.size(), &wrote, nullptr) != 0;
        }
        const std::string bytes = ToUtf8(text);
        DWORD wrote = 0;
        return WriteFile(h, bytes.data(), (DWORD)bytes.size(), &wrote, nullptr) && wrote == bytes.size();
    }
    // A line of UTF-8 on standard output: to a console as the text it is, elsewhere as its bytes.
    bool Out(const std::string &line) {
        if (!Usable(out_)) return false;
        DWORD wrote = 0;
        if (IsConsole(out_)) {
            const std::wstring wide = FromUtf8(line) + L"\n";
            return WriteConsoleW(out_, wide.data(), (DWORD)wide.size(), &wrote, nullptr) != 0;
        }
        const std::string text = line + "\n";
        return WriteFile(out_, text.data(), (DWORD)text.size(), &wrote, nullptr) && wrote == text.size();
    }

private:
    HANDLE Own(HANDLE h) {
        if (h != INVALID_HANDLE_VALUE) owned_.push_back(h);
        return h;
    }
    HANDLE out_ = nullptr, err_ = nullptr;
    std::vector<HANDLE> owned_;
};

// The text a call sends: as given, or standard input's for "-". 0, or the exit code with what to say.
int ReadText(const std::wstring &given, std::wstring *out, std::wstring *say) {
    if (given != L"-") {
        *out = given;
    } else {
        HANDLE h = GetStdHandle(STD_INPUT_HANDLE);
        // Standard input at a console would wait on what the person types, in a console whose
        // shell has already moved on: only a pipe or a file is read.
        if (!Usable(h) || IsConsole(h)) {
            *say = i18n::Tr("cli.stdin");
            return ch::kExitUsage;
        }
        std::string bytes;
        char chunk[16 * 1024];
        while (bytes.size() <= ch::kMaxText) {
            DWORD got = 0;
            if (!ReadFile(h, chunk, sizeof(chunk), &got, nullptr)) {
                if (GetLastError() == ERROR_BROKEN_PIPE) break;  // the end of a pipe
                *say = i18n::Tr("cli.unreadable");
                return ch::kExitBadText;
            }
            if (!got) break;
            bytes.append(chunk, got);
        }
        // A byte order mark is not the text's, and a pipe's last line break seldom is.
        if (bytes.size() >= 3 && (uint8_t)bytes[0] == 0xEF && (uint8_t)bytes[1] == 0xBB && (uint8_t)bytes[2] == 0xBF) bytes.erase(0, 3);
        if (bytes.size() <= ch::kMaxText) {
            const std::wstring text = FromUtf8(bytes);
            if (ToUtf8(text) != bytes) {
                *say = i18n::Tr("cli.unreadable");
                return ch::kExitBadText;
            }
            *out = text;
            while (!out->empty() && (out->back() == L'\n' || out->back() == L'\r')) out->pop_back();
        }
    }
    if (ToUtf8(*out).size() > ch::kMaxText) {
        *say = i18n::Tr("cli.too_long");
        return ch::kExitBadText;
    }
    return 0;
}

}  // namespace

bool ParseCommand(const std::vector<std::wstring> &args, Command *out, std::wstring *why) {
    auto fail = [&](const wchar_t *what) {
        if (why) *why = what;
        return false;
    };
    if (args.empty()) return fail(L"no command");
    Command c;
    if (args[0] == L"call") {
        c.verb = Command::Verb::Call;
        if (args.size() != 4) return fail(L"call takes a namespace, an action and a text, or - for standard input");
        c.space = args[1];
        c.name = args[2];
        c.text = args[3];
        if (!alc::IsActionName(c.name)) return fail(L"that is not an action's name");
    } else if (args[0] == L"listen") {
        c.verb = Command::Verb::Listen;
        std::vector<std::wstring> names;
        for (size_t i = 1; i < args.size(); ++i) {
            if (args[i] == L"--once" && !c.once) c.once = true;
            else if (names.size() < 2 && !args[i].empty() && args[i][0] != L'-') names.push_back(args[i]);
            else return fail(L"listen takes a namespace, an event and --once");
        }
        if (names.size() != 2) return fail(L"listen takes a namespace and an event");
        c.space = names[0];
        c.name = names[1];
        if (!ch::IsChannel(ch::ChannelOf(c.space, c.name))) return fail(L"that is not an event's name");
    } else {
        return fail(L"the command is call or listen");
    }
    if (!alc::IsNamespaceName(c.space)) return fail(L"that is not a namespace's name");
    *out = std::move(c);
    return true;
}

int Call(const std::wstring &space, const std::wstring &action, const std::wstring &text, const Io &io, const Link &link) {
    ch::Request q;
    q.kind = ch::Request::Kind::Call;
    q.call.space = space;
    q.call.action = action;
    q.call.text = text;
    Pipe pipe;
    DWORD error = 0;
    if (!Connect(link, &pipe, &error)) {
        io.err(NotRunning(error));
        return ch::kExitFailed;
    }
    std::string bytes;
    std::wstring why;
    ch::CallAnswer a;
    if (!Send(pipe.h, ch::EncodeRequest(q)) || !Receive(pipe.h, &bytes) || !ch::DecodeCallAnswer(bytes, &a, &why)) {
        io.err(i18n::Tr("cli.lost"));
        return ch::kExitFailed;
    }
    switch (a.status) {
    case ch::CallStatus::Answered:
        if (!a.text.empty() && !io.out(ToUtf8(a.text))) return ch::kExitFailed;
        break;
    case ch::CallStatus::Failed: io.err(i18n::Tr("cli.call_failed", {{L"why", a.text}})); break;
    case ch::CallStatus::NotRunning: io.err(i18n::Tr("cli.not_shown")); break;
    case ch::CallStatus::Nobody: io.err(i18n::Tr("cli.nobody", {{L"namespace", space}, {L"action", action}})); break;
    case ch::CallStatus::TooMany: io.err(i18n::Tr("cli.too_many", {{L"namespace", space}})); break;
    case ch::CallStatus::Timeout: io.err(i18n::Tr("cli.timeout")); break;
    case ch::CallStatus::Refused: io.err(i18n::Tr("cli.failed", {{L"why", a.text}})); break;
    }
    return ch::ExitCodeOf(a);
}

int Listen(const std::wstring &space, const std::wstring &event, bool once, const Io &io, const Link &link) {
    ch::Request q;
    q.kind = ch::Request::Kind::Listen;
    q.listen.channel = ch::ChannelOf(space, event);
    q.listen.once = once;
    bool everConnected = false;
    ULONGLONG lostAt = 0;
    while (true) {
        Pipe pipe;
        DWORD error = 0;
        if (!Connect(link, &pipe, &error)) {
            if (!everConnected) {
                io.err(NotRunning(error));
                return ch::kExitFailed;
            }
            // The service went away after it was there: restarted or updated. Try again a while.
            if (GetTickCount64() - lostAt > (ULONGLONG)link.reconnectSeconds * 1000) {
                io.err(i18n::Tr("cli.lost"));
                return ch::kExitFailed;
            }
            Sleep(1000);
            continue;
        }
        std::string bytes;
        ch::ServiceMessage m;
        std::wstring why;
        if (!Send(pipe.h, ch::EncodeRequest(q)) || !Receive(pipe.h, &bytes) || !ch::DecodeServiceMessage(bytes, &m, &why)) {
            if (!everConnected) {
                io.err(i18n::Tr("cli.lost"));
                return ch::kExitFailed;
            }
            Sleep(1000);
            continue;
        }
        if (m.kind == ch::ServiceMessage::Kind::Refused) {
            io.err(i18n::Tr("cli.failed", {{L"why", m.why}}));
            return ch::kExitFailed;
        }
        if (m.kind == ch::ServiceMessage::Kind::Hello && !m.emitters && !everConnected)
            io.err(i18n::Tr("cli.no_event", {{L"namespace", space}, {L"event", event}}));
        everConnected = true;
        // Events, each printed before it is acknowledged: one the output could not take stays in
        // the service for the next listener. One JSON string a line, whatever line breaks the text has.
        while (Receive(pipe.h, &bytes)) {
            if (!ch::DecodeServiceMessage(bytes, &m, &why) || m.kind != ch::ServiceMessage::Kind::Event) break;
            if (!io.out(ch::EncodeJson(m.value))) return ch::kExitFailed;
            if (!Send(pipe.h, ch::EncodeAck(m.seq))) break;
            if (once) return ch::kExitDone;
        }
        lostAt = GetTickCount64();
    }
}

int Run(const std::vector<std::wstring> &args, const std::wstring &sandbox) {
    i18n::Use(i18n::Preferred());
    Console console;
    Io io;
    io.out = [&](const std::string &line) { return console.Out(line); };
    io.err = [&](const std::wstring &line) { return console.Line(true, line); };
    Command c;
    std::wstring why;
    if (!ParseCommand(args, &c, &why)) {
        io.err(i18n::Tr("cli.usage"));
        return ch::kExitUsage;
    }
    // A sandbox has no service and no backend running for it to call or hear from.
    if (!sandbox.empty()) {
        io.err(i18n::Tr("cli.sandbox"));
        return ch::kExitUsage;
    }
    if (c.verb == Command::Verb::Listen) return Listen(c.space, c.name, c.once, io, Link{});
    std::wstring text, say;
    if (const int code = ReadText(c.text, &text, &say)) {
        io.err(say);
        return code;
    }
    return Call(c.space, c.name, text, io, Link{});
}

}  // namespace app::callcli
