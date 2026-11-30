// The service's side of push channels (animelogon/channels.h): it serves channels::kPipeName, where
// any program in a signed-in person's session pushes data (animelogon.exe push) or listens for
// events (animelogon.exe listen), and it keeps the events components' backends emit until a
// listener takes them.
//
// A push is checked here, whoever sends it: its value arrives in the store's strict binary form
// (never as JSON), the channel must be one an installed component listens on, and each component
// with `into` gets the value written into that key of its store through the store's one write path
// (componentdata::Apply, as Source::Push, so a key that is a Feed module takes only what the module
// takes, and nothing reaches a component's private block). One person may push on one channel ten
// times at once and then once a second (channels::RateLimiter). The last value each person pushed
// on each channel is kept while the service runs, for a backend that starts later.
//
// Events wait in channels::EventsPath(), readable by SYSTEM alone, so that they outlast the backend
// (which runs only while the screen is up), the listener (a script started now and then) and the
// service itself. Each goes to one listener of the person whose lock screen emitted it -- an event
// from the start-up screen to a listener of anybody -- and is removed once that listener says it has
// printed it; a listener that goes away before then leaves it for the next.
//
// What a person pushes or a component emits is not logged, only that it was.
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

class PushChannels {
public:
    // `write` keeps a push's write to a component's store (the service's ComponentData::Write).
    // `systemOnly`: the events file is the service's own, readable by SYSTEM alone; otherwise a
    // plain file, for tests.
    explicit PushChannels(animelogon::channels::WriteFn write, bool systemOnly = true)
        : write_(std::move(write)), systemOnly_(systemOnly) {}
    ~PushChannels() { Stop(); }

    // Called after each push a component listening on its channel took -- its store already
    // written where it has `into` -- with the person's SID: a backend running for it gets on_push.
    // Set before Start.
    using PushFn = std::function<void(const std::wstring &component, const std::wstring &channel,
                                      const animelogon::expr::Value &value, const std::wstring &user)>;
    void OnPush(PushFn f) { onPush_ = std::move(f); }

    // Reads the waiting events and starts serving `pipe`. False if the pipe could not be made.
    bool Start(const wchar_t *pipe = animelogon::channels::kPipeName);
    void Stop();

    // A push from the person `user` (a SID), as the pipe takes it.
    animelogon::channels::PushAnswer Take(const animelogon::channels::Push &push, const std::wstring &user);

    // An event the backend of `component` emitted on `channel`, on the lock screen of `user` (a SID)
    // or on the start-up screen (empty); nil for an event with no value. False, with why, when the
    // component declares no <channel emit> of that name, the value is too large, or it emits too
    // often.
    bool Emit(const std::wstring &component, const std::wstring &channel, const animelogon::expr::Value &value,
              const std::wstring &user, std::wstring *why);

    // The last values pushed on the channels `component` listens on, as its backend starting for
    // `user` (a SID; empty for the start-up screen) reads them: a table by channel name.
    animelogon::expr::Value Last(const std::wstring &component, const std::wstring &user);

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

    animelogon::channels::WriteFn write_;
    bool systemOnly_ = true;
    PushFn onPush_;
    std::wstring pipeName_;
    HANDLE stop_ = nullptr;  // manual reset: every thread leaves
    std::thread accept_;
    struct Worker {
        std::thread thread;
        std::shared_ptr<std::atomic<bool>> done;
    };
    std::mutex workersLock_;
    std::vector<Worker> workers_;

    std::mutex dirLock_;  // the directory, and pushes one at a time
    animelogon::channels::Directory directory_;

    std::mutex stateLock_;  // everything below
    animelogon::channels::RateLimiter pushes_, emits_;
    animelogon::channels::LastValues last_;
    animelogon::channels::EventQueue queue_;
    std::set<uint64_t> busy_;  // events handed to a listener that has not printed them yet
    std::map<uint64_t, Listener> listeners_;
    uint64_t nextListener_ = 1;
};
