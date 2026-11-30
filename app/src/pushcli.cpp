#include "pushcli.h"

#include <windows.h>

#include "animelogon/channels.h"
#include "animelogon/componentdata.h"
#include "animelogon/i18n.h"
#include "animelogon/paths.h"
#include "animelogon/text.h"

namespace app::pushcli {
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
        // The service needs to know who is pushing, nothing more: it may identify the caller, not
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
    // told what is pushed.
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
    bool Ascii(const std::string &line) {
        if (!Usable(out_)) return false;
        const std::string text = line + "\n";
        DWORD wrote = 0;
        if (IsConsole(out_)) {
            const std::wstring wide(text.begin(), text.end());
            return WriteConsoleW(out_, wide.data(), (DWORD)wide.size(), &wrote, nullptr) != 0;
        }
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

// The bytes of `file`, or of standard input for "-": 0, or the exit code with what to say.
int ReadInput(const std::wstring &file, std::string *out, std::wstring *say) {
    out->clear();
    HANDLE h = INVALID_HANDLE_VALUE;
    bool own = false;
    if (file == L"-") {
        h = GetStdHandle(STD_INPUT_HANDLE);
        // Standard input at a console would wait on what the person types, in a console whose
        // shell has already moved on: only a pipe or a file is read.
        if (!Usable(h) || IsConsole(h)) {
            *say = i18n::Tr("cli.stdin");
            return ch::kExitUsage;
        }
    } else {
        h = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                        FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE) {
            *say = i18n::Tr("cli.unreadable", {{L"file", file}});
            return ch::kExitBadJson;
        }
        own = true;
    }
    char chunk[64 * 1024];
    bool ok = true;
    while (true) {
        DWORD got = 0;
        if (!ReadFile(h, chunk, sizeof(chunk), &got, nullptr)) {
            ok = GetLastError() == ERROR_BROKEN_PIPE;  // the end of a pipe
            break;
        }
        if (!got) break;
        out->append(chunk, got);
        if (out->size() > ch::kMaxJsonBytes) break;
    }
    if (own) CloseHandle(h);
    if (!ok) {
        *say = i18n::Tr("cli.unreadable", {{L"file", file}});
        return ch::kExitBadJson;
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
    if (args[0] == L"push") {
        c.verb = Command::Verb::Push;
        if (args.size() != 3) return fail(L"push takes a channel and a file, or - for standard input");
        c.channel = args[1];
        c.file = args[2];
        if (c.file.empty()) return fail(L"push takes a file, or - for standard input");
    } else if (args[0] == L"listen") {
        c.verb = Command::Verb::Listen;
        for (size_t i = 1; i < args.size(); ++i) {
            if (args[i] == L"--once" && !c.once) c.once = true;
            else if (c.channel.empty() && !args[i].empty() && args[i][0] != L'-') c.channel = args[i];
            else return fail(L"listen takes a channel and --once");
        }
        if (c.channel.empty()) return fail(L"listen takes a channel");
    } else {
        return fail(L"the command is push or listen");
    }
    if (!alc::IsChannelName(c.channel)) return fail(L"that is not a channel's name");
    *out = std::move(c);
    return true;
}

int Push(const std::wstring &channel, const std::string &json, const std::wstring &source, const Io &io, const Link &link) {
    ch::Request q;
    q.kind = ch::Request::Kind::Push;
    q.push.channel = channel;
    std::wstring why;
    if (!ch::DecodeJson(json, &q.push.value, &why)) {
        io.err(i18n::Tr("cli.bad_json", {{L"file", source}, {L"why", why}}));
        return ch::kExitBadJson;
    }
    Pipe pipe;
    DWORD error = 0;
    if (!Connect(link, &pipe, &error)) {
        io.err(NotRunning(error));
        return ch::kExitFailed;
    }
    std::string bytes;
    ch::PushAnswer a;
    if (!Send(pipe.h, ch::EncodeRequest(q)) || !Receive(pipe.h, &bytes) || !ch::DecodePushAnswer(bytes, &a, &why)) {
        io.err(i18n::Tr("cli.lost"));
        return ch::kExitFailed;
    }
    switch (a.status) {
    case ch::PushStatus::Delivered:
        for (const ch::Delivery &d : a.deliveries) {
            if (d.ok) io.say(i18n::Tr("cli.pushed", {{L"name", d.name}}));
            else io.err(i18n::Tr("cli.refused", {{L"name", d.name}, {L"why", d.why}}));
        }
        break;
    case ch::PushStatus::Nobody: io.err(i18n::Tr("cli.nobody", {{L"channel", channel}})); break;
    case ch::PushStatus::TooMany: io.err(i18n::Tr("cli.too_many", {{L"channel", channel}})); break;
    case ch::PushStatus::Refused: io.err(i18n::Tr("cli.failed", {{L"why", a.why}})); break;
    }
    return ch::ExitCodeOf(a);
}

int Listen(const std::wstring &channel, bool once, const Io &io, const Link &link) {
    ch::Request q;
    q.kind = ch::Request::Kind::Listen;
    q.listen.channel = channel;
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
        if (m.kind == ch::ServiceMessage::Kind::Hello && !m.emitters && !everConnected) io.err(i18n::Tr("cli.no_emitters", {{L"channel", channel}}));
        everConnected = true;
        // Events, each printed before it is acknowledged: one the output could not take stays in
        // the service for the next listener.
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
    io.out = [&](const std::string &line) { return console.Ascii(line); };
    io.say = [&](const std::wstring &line) { return console.Line(false, line); };
    io.err = [&](const std::wstring &line) { return console.Line(true, line); };
    Command c;
    std::wstring why;
    if (!ParseCommand(args, &c, &why)) {
        io.err(i18n::Tr("cli.usage"));
        return ch::kExitUsage;
    }
    if (c.verb == Command::Verb::Listen) {
        if (!sandbox.empty()) {
            io.err(i18n::Tr("cli.listen_sandbox"));
            return ch::kExitUsage;
        }
        return Listen(c.channel, c.once, io, Link{});
    }
    std::string json;
    std::wstring say;
    if (const int code = ReadInput(c.file, &json, &say)) {
        io.err(say);
        return code;
    }
    if (sandbox.empty()) return Push(c.channel, json, c.file, io, Link{});
    // A sandbox's components take the push here, as the service would take it for installed ones.
    if (!paths::IsPlainAbsolute(sandbox)) {
        io.err(i18n::Tr("app.error.sandbox_arg"));
        return ch::kExitUsage;
    }
    paths::UseSandbox(sandbox);
    ch::Push push;
    push.channel = c.channel;
    if (!ch::DecodeJson(json, &push.value, &why)) {
        io.err(i18n::Tr("cli.bad_json", {{L"file", c.file}, {L"why", why}}));
        return ch::kExitBadJson;
    }
    ch::Directory directory;
    directory.Refresh();
    const ch::PushAnswer a = ch::Deliver(
        directory, push,
        [](const std::wstring &id, const componentdata::Write &w, std::wstring *reason) { return componentdata::Commit(id, w, false, nullptr, reason); },
        nullptr);
    if (a.status == ch::PushStatus::Nobody) io.err(i18n::Tr("cli.nobody", {{L"channel", c.channel}}));
    for (const ch::Delivery &d : a.deliveries) {
        if (d.ok) io.say(i18n::Tr("cli.pushed", {{L"name", d.name}}));
        else io.err(i18n::Tr("cli.refused", {{L"name", d.name}, {L"why", d.why}}));
    }
    return ch::ExitCodeOf(a);
}

}  // namespace app::pushcli
