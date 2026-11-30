// The service's side of the components' own data (animelogon/componentdata.h): the one place that
// writes their stores. It serves the settings app's Feed page on componentdata::kPipeName -- a
// signed-in person reads a component's store, writes the keys its Feed modules name, or lists the
// components that have one -- and checks every write against the component's Feed modules before
// keeping it, readable by SYSTEM alone, in the component's folder. The lock screen reads the files
// itself as they change.
//
// Writes from elsewhere -- a component's backend, a push channel -- come in through Write, from
// whichever part of the service takes them, and are checked and kept the same way, one at a time
// with the Feed's. The Feed page's lock (settings app) is not looked at here: it only keeps the page
// from opening in a window without an administrator's rights.
#pragma once

#include <windows.h>

#include <functional>
#include <mutex>
#include <string>
#include <thread>

#include "animelogon/componentdata.h"

class ComponentData {
public:
    ~ComponentData() { Stop(); }

    // Starts serving the pipe. False if it could not be made: the Feed page cannot read or write.
    bool Start();
    void Stop();

    // Takes one write for the installed component `component`; false, with `why`, when it is
    // refused. `after` gets the block as it is now (null: not wanted).
    bool Write(const std::wstring &component, const animelogon::componentdata::Write &write,
               animelogon::expr::Value *after, std::wstring *why);
    // Told of each write the Feed page or a push channel made, once it is kept, with the block as it
    // is now: the components' running backends hear of it (on_change). Set before Start.
    using Observer = std::function<void(const std::wstring &component, const animelogon::componentdata::Write &write,
                                        const animelogon::expr::Value &after)>;
    void Observe(Observer observer) { observer_ = std::move(observer); }
    // Told when the Feed page has changed one of a component's secrets (componentdata.h SetSecret):
    // the network process and the running backend hear of it. Set before Start.
    void ObserveSecrets(std::function<void(const std::wstring &component)> observer) { secretsObserver_ = std::move(observer); }

private:
    void Serve();

    std::thread thread_;
    HANDLE pipe_ = INVALID_HANDLE_VALUE;
    HANDLE stop_ = nullptr;  // manual reset: the thread leaves
    std::mutex lock_;        // one write at a time, wherever it comes from
    Observer observer_;
    std::function<void(const std::wstring &)> secretsObserver_;
};
