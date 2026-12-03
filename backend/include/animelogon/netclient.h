// The agent's side of the network process (fetcher.exe): while the signed-in person's computer is
// locked and components may use the network, the agent starts it from the person's token in the
// sandbox with the internetClient and privateNetworkClientServer capabilities, hands it what the
// service says of each component (its policy: its network list) and passes the backends'
// requests on, naming the component each comes from itself -- a backend cannot speak for another.
// Answers go back the same way. Whatever happens on the other side, every request is answered:
// "offline" while there is no network process, "timeout" once kDeadline has passed.
//
// The two never meet: a backend writes to its own pipe to the agent, the network process reads its
// own pipe from the agent, and only messages this class checked and renumbered cross.
#pragma once

#include <windows.h>

#include <condition_variable>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "animelogon/backendwire.h"
#include "animelogon/sandbox.h"

namespace animelogon::backend {

class NetworkClient {
public:
    struct Options {
        std::wstring program;                       // fetcher.exe; by default beside this program
        double deadline = 9.0;                      // seconds before a request is answered "timeout" here
        uint64_t memory = 256ull * 1024 * 1024;     // the job's limit
        int cpuPercent = 50;
        std::function<double()> clock;              // seconds; the steady clock by default
    };
    explicit NetworkClient(Options options);
    ~NetworkClient();
    NetworkClient(const NetworkClient &) = delete;
    NetworkClient &operator=(const NetworkClient &) = delete;

    // Starts the network process (again) and sends it every policy held; false with `why`.
    bool Start(std::wstring *why);
    // Ends it: every request waiting is answered "offline", every socket is told it closed.
    void Stop();
    bool Running() const;

    // What the service says of `component`: kept, and sent while the process runs.
    void Policy(const std::wstring &component, const expr::Value &policy);
    // A backend's Fetch, WsOpen, WsSend or WsClose for `component`, or Stopped: its backend ended
    // and its sockets close.
    void Request(const std::wstring &component, const Message &message);
    // What goes back: the component and the message for its backend (Fetched, WsMessage, WsClosed,
    // with the backend's own numbers), or Log lines the network process wrote about a component --
    // only one this client was told of (a policy, or a request it passed on), by its id; any other
    // line is left out. A Log with no component is the client's own (the process ended).
    std::vector<std::pair<std::wstring, Message>> Take();
    // Answers what ran out of time, notices a process that ended.
    void Tick();
    // Signalled when there is something to Take.
    HANDLE Arrived() const { return arrived_; }
    // A message as if the network process had sent it, for Take to read: what tests hand in, having
    // no network process that misbehaves.
    void Receive(Message m);

private:
    enum class Kind { Fetch, Opening, Socket };
    struct Route {
        std::wstring component;
        uint64_t id = 0;  // the backend's number
        Kind kind = Kind::Fetch;
        double since = 0;
    };

    void Send(const Message &m);
    void Read();
    void Write();
    void Answer(const std::wstring &component, uint64_t id, const wchar_t *why, const std::wstring &detail);
    void Fail(const wchar_t *why, const std::wstring &detail);
    void EndProcess();
    double Now() const;
    // Whether `component` is a component id this client was told of: a policy, or a request it passed on.
    bool Knows(const std::wstring &component) const;

    Options options_;
    // A new one each time the network process starts, since a sandbox starts one process: one lock
    // screen after another in the same session each get their own. Kept after it ends for Tick.
    std::unique_ptr<sandbox::Process> process_;
    HANDLE read_ = nullptr, write_ = nullptr, arrived_ = nullptr;
    std::thread reader_, writer_;
    mutable std::mutex lock_;
    std::condition_variable wake_;
    std::deque<std::string> outbox_;
    std::deque<Message> inbox_;
    bool stopping_ = false, running_ = false;

    // The agent thread's own.
    std::map<std::wstring, expr::Value> policies_;
    std::set<std::wstring> asked_;      // components whose requests were passed on
    std::map<uint64_t, Route> routes_;  // by the network process's number
    uint64_t next_ = 0;
    std::vector<std::pair<std::wstring, Message>> out_;
};

}  // namespace animelogon::backend
