// backend.exe: one format 2 component's backend (backendruntime.h), started by the signed-in
// person's agent while their screen is locked, or by the service on the start-up screen, always in
// the sandbox (animelogon/sandbox.h). Its command line is the two pipe handles it inherits: what its
// parent sends, then where it answers. It refuses to run outside an AppContainer.
//
// Exit codes: 0 stopped or its parent went away, 1 a wrong command line, 2 not in a sandbox,
// 3 a handler ran too long and could not be stopped, 4 its parent broke the protocol, 10 the script
// could not start.
#include <windows.h>

#include <cstdlib>
#include <deque>
#include <mutex>
#include <thread>

#include "animelogon/backendruntime.h"
#include "animelogon/backendwire.h"

using namespace animelogon;
using namespace animelogon::backend;

namespace {

constexpr int kExitArguments = 1, kExitNotSandboxed = 2, kExitTimeout = 3, kExitProtocol = 4, kExitFailed = 10;
// How long a handler may run before it is stopped, and how long after that before the process
// ends itself (a handler stuck inside one call into the Lua library, a pattern match say, never
// reaches the instruction check).
constexpr ULONGLONG kRunMs = 5000, kGraceMs = 2000;
constexpr DWORD kStartMs = 30000;  // the parent's first message

bool Sandboxed() {
    HANDLE token = nullptr;
    DWORD container = 0, restricted = 0, n = 0;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
    GetTokenInformation(token, TokenIsAppContainer, &container, sizeof(container), &n);
    GetTokenInformation(token, TokenHasRestrictions, &restricted, sizeof(restricted), &n);
    CloseHandle(token);
    return container && restricted;
}

// What the parent sent, read on a thread of its own so the script's timers keep their time.
class Inbox {
public:
    explicit Inbox(HANDLE in) : in_(in) {
        ready_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        thread_ = std::thread([this] { Read(); });
        thread_.detach();  // it ends with the process
    }
    // Waits up to `ms` for messages; false when the parent has gone and nothing is left.
    bool Wait(DWORD ms, std::deque<Message> *out) {
        WaitForSingleObject(ready_, ms);
        std::lock_guard<std::mutex> hold(lock_);
        out->swap(queue_);
        return !(closed_ && out->empty());
    }

private:
    void Read() {
        std::string payload;
        while (ReadFrame(in_, &payload)) {
            Message m;
            if (!Decode(payload, &m)) ExitProcess(kExitProtocol);
            std::lock_guard<std::mutex> hold(lock_);
            queue_.push_back(std::move(m));
            SetEvent(ready_);
        }
        std::lock_guard<std::mutex> hold(lock_);
        closed_ = true;
        SetEvent(ready_);
    }

    HANDLE in_, ready_;
    std::thread thread_;
    std::mutex lock_;
    std::deque<Message> queue_;
    bool closed_ = false;
};

}  // namespace

int wmain(int argc, wchar_t **argv) {
    // A bad argument to the C library (os.date's, say) fails that call instead of ending the
    // process, and Windows shows no dialog for anything.
    _set_invalid_parameter_handler([](const wchar_t *, const wchar_t *, const wchar_t *, unsigned, uintptr_t) {});
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    if (argc != 3) return kExitArguments;
    if (!Sandboxed()) return kExitNotSandboxed;
    HANDLE in = reinterpret_cast<HANDLE>(_wcstoui64(argv[1], nullptr, 10));
    HANDLE out = reinterpret_cast<HANDLE>(_wcstoui64(argv[2], nullptr, 10));
    std::mutex writing;
    auto send = [&](const Message &m) {
        std::lock_guard<std::mutex> hold(writing);
        if (!WriteFrame(out, Encode(m))) ExitProcess(0);  // the parent has gone
    };
    Inbox inbox(in);
    std::deque<Message> messages;
    // The first message starts it.
    ULONGLONG waited = GetTickCount64();
    while (messages.empty()) {
        if (!inbox.Wait(1000, &messages)) return 0;
        if (GetTickCount64() - waited > kStartMs) return kExitProtocol;
    }
    if (messages.front().kind != Kind::Start) return kExitProtocol;
    Runtime runtime(send);
    // Stops a handler that runs too long, and ends the process if that does not work.
    std::thread([&runtime] {
        for (;;) {
            Sleep(250);
            const ULONGLONG since = runtime.busy().load();
            if (!since) continue;
            const ULONGLONG ran = GetTickCount64() - since;
            if (ran > kRunMs && runtime.state()) runtime.state()->Interrupt();
            if (ran > kRunMs + kGraceMs) TerminateProcess(GetCurrentProcess(), kExitTimeout);
        }
    }).detach();
    const Message start = std::move(messages.front());
    messages.pop_front();
    if (!runtime.Start(start)) return kExitFailed;
    for (;;) {
        for (Message &m : messages) {
            if (m.kind == Kind::Stop) {
                runtime.Stop();
                return 0;
            }
            if (m.kind == Kind::Start) return kExitProtocol;
            runtime.Take(m);
        }
        messages.clear();
        runtime.Advance();
        const double due = runtime.Due();
        const DWORD ms = due < 0 ? 1000 : (DWORD)std::min(1000.0, due * 1000.0 + 1.0);
        if (!inbox.Wait(ms, &messages)) return 0;
    }
}
