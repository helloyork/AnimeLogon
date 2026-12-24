// The service's side of namespaces (animelogon/channels.h): it serves channels::kPipeName, where any
// program in a signed-in person's session calls a component's backend (animelogon.exe call) or
// listens for its events (animelogon.exe listen), and it keeps the events backends send until a
// listener takes them.
//
// A call is checked here, whoever makes it: the namespace must be an installed component's and have
// the action, and its text at most 64 KB. It goes to the component's backend only while that runs
// (BackendService::CallFromOutside); otherwise it is answered so at once, and nothing is kept for
// later. One person may call one namespace ten times at once and then once a second
// (channels::RateLimiter).
//
// Events wait in channels::EventsPath(), readable by SYSTEM alone, so that they outlast the backend
// (which runs only while the screen is up), the listener (a script started now and then) and the
// service itself. Each goes to one listener of the person whose lock screen sent it -- an event from
// the start-up screen to a listener of anybody -- and is removed once that listener says it has
// printed it; a listener that goes away before then leaves it for the next.
//
// What a call carries, what it answers and what an event says are not logged, only that they were.
#pragma once

#include <windows.h>

#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "animelogon/channels.h"

class Namespaces {
public:
    // `call` hands a call to the backend of `component`, its handler the function Service.<handler>,
    // and waits for the answer (BackendService::CallFromOutside). `systemOnly`: the events file is the
    // service's own, readable by SYSTEM alone; otherwise a plain file, for tests.
    using CallFn = std::function<animelogon::channels::CallAnswer(const std::wstring &component, const std::wstring &handler,
                                                                  const std::wstring &text)>;
    explicit Namespaces(CallFn call, bool systemOnly = true) : call_(std::move(call)), systemOnly_(systemOnly) {}
    ~Namespaces() { Stop(); }

    // Reads the waiting events and starts serving `pipe`, with the security `sddl` on every instance it
    // makes. False if the pipe could not be made. Tests, which do not run as SYSTEM, add themselves to
    // `sddl` so that they may make the further instances the service makes as programs connect.
    bool Start(const wchar_t *pipe = animelogon::channels::kPipeName, const wchar_t *sddl = animelogon::channels::kPipeSddl);
    void Stop();

    // A call from the person `user` (a SID), as the pipe takes it.
    animelogon::channels::CallAnswer Take(const animelogon::channels::Call &call, const std::wstring &user);

    // The event `event` the backend of `component` sent with `text`, on the lock screen of `user` (a
    // SID) or on the start-up screen (empty). False, with why, when the component's namespace has no
    // such event, the text is too large, or it sends too often.
    bool Emit(const std::wstring &component, const std::wstring &event, const std::wstring &text, const std::wstring &user,
              std::wstring *why);

    // The events waiting (tests).
    size_t Waiting();

private:
    struct Listener {
        std::wstring user, channel;
        HANDLE wake = nullptr;  // auto-reset: an event for it may be waiting
    };

    void Accept();
    void Serve(HANDLE pipe);
    void ServeListen(HANDLE pipe, OVERLAPPED *ov, const std::wstring &user, const animelogon::channels::Listen &listen, ULONG session);
    void Persist();  // with stateLock_ held

    CallFn call_;
    bool systemOnly_ = true;
    std::wstring pipeName_, sddl_;
    HANDLE stop_ = nullptr;  // manual reset: every thread leaves
    std::thread accept_;
    struct Worker {
        std::thread thread;
        std::shared_ptr<std::atomic<bool>> done;
    };
    std::mutex workersLock_;
    std::vector<Worker> workers_;

    std::mutex dirLock_;  // the directory
    animelogon::channels::Directory directory_;

    std::mutex stateLock_;  // everything below
    animelogon::channels::RateLimiter calls_, emits_;
    animelogon::channels::EventQueue queue_;
    std::set<uint64_t> busy_;  // events handed to a listener that has not printed them yet
    std::map<uint64_t, Listener> listeners_;
    uint64_t nextListener_ = 1;
};
