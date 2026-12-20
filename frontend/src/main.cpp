// frontend.exe: the frontend scripts of one format 2 component's placements on the lock screen or the
// start-up screen (frontruntime.h), each in a Lua state of its own, started by the overlay in the
// sandbox (animelogon/sandbox.h) from SYSTEM's token. Its command line is the two pipe handles it
// inherits: what the overlay sends, then where it answers. It refuses to run outside an AppContainer.
//
// Exit codes: 0 stopped or the overlay went away, 1 a wrong command line, 2 not in a sandbox, 3 a
// handler ran too long and could not be stopped, 4 the overlay broke the protocol, 10 no placement's
// script could start.
#include <windows.h>

#include <cstdlib>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <thread>

#include "animelogon/backendwire.h"
#include "animelogon/frontruntime.h"
#include "animelogon/frontwire.h"

using namespace animelogon;
using namespace animelogon::front;

namespace {

constexpr int kExitArguments = 1, kExitNotSandboxed = 2, kExitTimeout = 3, kExitProtocol = 4, kExitFailed = 10;
// How long a handler may run before it is stopped, and how long after that before the process ends
// itself (one stuck inside a single call into the Lua library never reaches the instruction check).
// Shorter than a backend's: a frontend answers presses.
constexpr ULONGLONG kRunMs = 2000, kGraceMs = 1000;
constexpr DWORD kStartMs = 30000;  // the overlay's first message
constexpr size_t kMostPlacements = 32;

bool Sandboxed() {
    HANDLE token = nullptr;
    DWORD container = 0, restricted = 0, n = 0;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
    GetTokenInformation(token, TokenIsAppContainer, &container, sizeof(container), &n);
    GetTokenInformation(token, TokenHasRestrictions, &restricted, sizeof(restricted), &n);
    CloseHandle(token);
    return container && restricted;
}

// What the overlay sent, read on a thread of its own so the scripts' timers keep their time.
class Inbox {
public:
    explicit Inbox(HANDLE in) : in_(in) {
        ready_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        std::thread([this] { Read(); }).detach();  // it ends with the process
    }
    bool Wait(DWORD ms, std::deque<Message> *out) {
        WaitForSingleObject(ready_, ms);
        std::lock_guard<std::mutex> hold(lock_);
        out->swap(queue_);
        return !(closed_ && out->empty());
    }

private:
    void Read() {
        std::string payload;
        while (backend::ReadFrame(in_, &payload, kMaxToHost)) {
            Message m;
            if (!Decode(payload, &m) || FromHost(m.kind)) ExitProcess(kExitProtocol);
            std::lock_guard<std::mutex> hold(lock_);
            queue_.push_back(std::move(m));
            SetEvent(ready_);
        }
        std::lock_guard<std::mutex> hold(lock_);
        closed_ = true;
        SetEvent(ready_);
    }

    HANDLE in_, ready_;
    std::mutex lock_;
    std::deque<Message> queue_;
    bool closed_ = false;
};

}  // namespace

int wmain(int argc, wchar_t **argv) {
    // A bad argument to the C library fails that call instead of ending the process, and Windows
    // shows no dialog for anything.
    _set_invalid_parameter_handler([](const wchar_t *, const wchar_t *, const wchar_t *, unsigned, uintptr_t) {});
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    if (argc != 3) return kExitArguments;
    if (!Sandboxed()) return kExitNotSandboxed;
    HANDLE in = reinterpret_cast<HANDLE>(_wcstoui64(argv[1], nullptr, 10));
    HANDLE out = reinterpret_cast<HANDLE>(_wcstoui64(argv[2], nullptr, 10));
    std::mutex writing;
    auto send = [&](const Message &m) {
        std::lock_guard<std::mutex> hold(writing);
        if (!backend::WriteFrame(out, Encode(m))) ExitProcess(0);  // the overlay has gone
    };
    Inbox inbox(in);
    std::deque<Message> messages;
    const ULONGLONG waited = GetTickCount64();
    while (messages.empty()) {
        if (!inbox.Wait(1000, &messages)) return 0;
        if (GetTickCount64() - waited > kStartMs) return kExitProtocol;
    }
    if (messages.front().kind != Kind::Start) return kExitProtocol;
    // Stops a handler that runs too long, and ends the process if that does not work.
    static Watch watch;
    std::thread([] {
        for (;;) {
            Sleep(100);
            const ULONGLONG since = watch.since.load();
            if (!since) continue;
            const ULONGLONG ran = GetTickCount64() - since;
            if (luaenv::State *s = watch.state.load(); ran > kRunMs && s) s->Interrupt();
            if (ran > kRunMs + kGraceMs) TerminateProcess(GetCurrentProcess(), kExitTimeout);
        }
    }).detach();
    // The shared parts of Start stay for the placements Add brings later.
    Message start = std::move(messages.front());
    messages.pop_front();
    std::map<uint32_t, std::unique_ptr<Runtime>> runtimes;
    auto add = [&](const PlacementScript &p) {
        if (runtimes.size() >= kMostPlacements || runtimes.count(p.instance)) return;
        auto r = std::make_unique<Runtime>(p.instance, send, std::function<double()>{}, &watch);
        if (r->Start(start, p)) runtimes[p.instance] = std::move(r);
    };
    for (const PlacementScript &p : start.placements) add(p);
    if (runtimes.empty()) return kExitFailed;
    Message up;
    up.kind = Kind::Up;
    send(up);
    for (;;) {
        for (Message &m : messages) {
            switch (m.kind) {
                case Kind::Stop: {
                    Message stopped;
                    stopped.kind = Kind::Stopped;
                    send(stopped);
                    return 0;
                }
                case Kind::Start: return kExitProtocol;
                case Kind::Add:
                    for (const PlacementScript &p : m.placements) add(p);
                    break;
                // Whatever it kept or wrote was sent as each run of it ended, so before this.
                case Kind::Remove: {
                    runtimes.erase(m.instance);
                    Message removed;
                    removed.kind = Kind::Removed;
                    removed.instance = m.instance;
                    send(removed);
                    break;
                }
                // What concerns every placement: the component's store, the data, the session, the backend.
                case Kind::Store:
                    start.store = m.store;
                    for (auto &[i, r] : runtimes) r->Take(m);
                    break;
                case Kind::Data:
                    start.data = m.data;
                    for (auto &[i, r] : runtimes) r->Take(m);
                    break;
                case Kind::Session:
                    start.locked = m.locked;
                    start.user = m.user;
                    for (auto &[i, r] : runtimes) r->Take(m);
                    break;
                case Kind::Ready:
                    start.ready = m.ready;
                    for (auto &[i, r] : runtimes) r->Take(m);
                    break;
                case Kind::Signal:
                    if (m.all) {
                        for (auto &[i, r] : runtimes) r->Take(m);
                        break;
                    }
                    [[fallthrough]];
                default:
                    if (const auto it = runtimes.find(m.instance); it != runtimes.end()) it->second->Take(m);
                    break;
            }
        }
        messages.clear();
        double due = -1;
        for (auto &[i, r] : runtimes) {
            r->Advance();
            const double d = r->Due();
            if (d >= 0 && (due < 0 || d < due)) due = d;
        }
        const DWORD ms = due < 0 ? 1000 : (DWORD)std::min(1000.0, due * 1000.0 + 1.0);
        if (!inbox.Wait(ms, &messages)) return 0;
    }
}
