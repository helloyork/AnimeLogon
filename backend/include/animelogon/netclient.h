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
//
// This computer's own addresses (localhost, 127.0.0.1, ::1) are closed to every AppContainer, so a
// request to one goes to a second process: fetcher.exe again, run as "loopback" without a container
// from a restricted low-integrity token (sandbox.h), which reaches those addresses and nothing else.
// It starts with the first such request of a lock screen and ends with the other; one that could
// not start, or ended, is not started again until the next lock screen. Its answers are taken only
// for the requests that went to it.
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

    // Starts the network process (again) and sends it every policy held; false with `why`. The
    // process for this computer's addresses waits for a request to one.
    bool Start(std::wstring *why);
    // Ends both: every request waiting is answered "offline", every socket is told it closed.
    void Stop();
    // Whether the network process runs (the one for this computer's addresses is not asked).
    bool Running() const;
    // Whether the process for this computer's addresses runs: what tests and probes look at.
    bool LoopbackRunning() const;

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
    // A message as if the network process had sent it (or, `loopback`, the one for this computer's
    // addresses), for Take to read: what tests hand in, having no network process that misbehaves.
    void Receive(Message m, bool loopback = false);

private:
    enum class Kind { Fetch, Opening, Socket };
    struct Route {
        std::wstring component;
        uint64_t id = 0;  // the backend's number
        Kind kind = Kind::Fetch;
        double since = 0;
        bool loopback = false;  // sent to the process for this computer's addresses
    };
    // One process, and the pipes and threads that talk to it.
    struct Channel {
        bool loopback = false;
        // A new one each time it starts, since a sandbox starts one process: one lock screen after
        // another in the same session each get their own. Kept after it ends for Tick.
        std::unique_ptr<sandbox::Process> process;
        HANDLE read = nullptr, write = nullptr;
        std::thread reader, writer;
        std::deque<std::string> outbox;  // under lock_
        bool stopping = false, running = false;  // under lock_
        std::wstring failed;  // why it may not start again before the next Start (loopback only)
    };

    bool StartChannel(Channel &c, std::wstring *why);
    void EndChannel(Channel &c);
    void Send(Channel &c, const Message &m);
    void Read(Channel &c);
    void Write(Channel &c);
    bool ChannelRunning(const Channel &c) const;
    void Answer(const std::wstring &component, uint64_t id, const wchar_t *why, const std::wstring &detail);
    // Answers for every route of one process (`loopback`), or of both (`all`).
    void Fail(bool all, bool loopback, const wchar_t *why, const std::wstring &detail);
    void EndProcess();
    double Now() const;
    // Whether `component` is a component id this client was told of: a policy, or a request it passed on.
    bool Knows(const std::wstring &component) const;

    Options options_;
    Channel main_, loop_;
    HANDLE arrived_ = nullptr;
    mutable std::mutex lock_;
    std::condition_variable wake_;
    std::deque<std::pair<bool, Message>> inbox_;  // with whether it came from the loopback process

    // The agent thread's own.
    std::map<std::wstring, expr::Value> policies_;
    std::set<std::wstring> asked_;      // components whose requests were passed on
    std::map<uint64_t, Route> routes_;  // by the network process's number
    uint64_t next_ = 0;
    std::vector<std::pair<std::wstring, Message>> out_;
};

}  // namespace animelogon::backend
