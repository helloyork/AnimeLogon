// The service's side of format 2 components' backends (animelogon/backendhost.h).
//
// The lock screen (the overlay) tells it, over backend::kScreenPipe, which placements of components
// with a backend it shows while it is up, and passes on their buttons' calls. The service decides
// whose screen it is -- nobody signed in at the console: the start-up screen; the console's person
// with their computer locked: their lock screen -- and runs the backends accordingly:
//   start-up screen   itself, from its own (SYSTEM) token, in a zero-capability sandbox
//   lock screen       through that person's agent (backend::kAgentPipe), which starts them from the
//                     person's token in the same sandbox
// Every call is checked before it goes on: the screen is up, it is still that identity's screen (the
// console locked by that person, or nobody signed in), and the component is one running there.
//
// What backends write to their component's data goes through ComponentData, the one writer, checked
// against the component's Feed modules. A change to the store reaches the lock screen on its own
// pipe before the answer to the call that made it. Writes from the Feed page go to the running
// backends (onChange). A program's call of a component's <namespace> (namespaces.h) goes to its
// backend while it runs, checked as the screen's calls are, and the events backends send go to the
// namespaces' queue, as the start-up screen's or the locked person's. A backend that crashes or runs
// too long three times in a row is not started again until its component.alc changes
// (backend-health.ini).
//
// The network: on a lock screen, while settings.ini's component_network is on, the service tells the
// agent each component's policy (backend/netpolicy.h: its network list with the Feed addresses put
// in) before its backend starts, and again when a Feed address changes; the agent's network process
// alone uses it. The start-up screen's backends never get the network.
//
// Secrets: a backend is given its component's secrets filled in, with their values, which only the
// service can read (Secret.<id>), when it starts and again when one changes.
#pragma once

#include <windows.h>

#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

#include "animelogon/backendhost.h"
#include "animelogon/channels.h"
#include "animelogon/backendlink.h"
#include "animelogon/componentdata.h"

class ComponentData;

class BackendService {
public:
    ~BackendService() { Stop(); }

    // Starts the pipes and the thread that keeps the backends; `data` writes their components' data.
    bool Start(ComponentData *data);
    void Stop();

    // A write the Feed page made (ComponentData::Observe). Any thread.
    void Changed(const std::wstring &component, const animelogon::componentdata::Write &write, const animelogon::expr::Value &after);
    // The Feed page changed one of component's secrets (ComponentData::ObserveSecrets). Any thread.
    void SecretsChanged(const std::wstring &component);

    // Namespaces: where an event a backend sends goes (Namespaces::Emit), from the lock screen of
    // `user` (a SID) or the start-up screen (empty), false with why when it is refused. Set before
    // Start.
    using EmitFn = std::function<bool(const std::wstring &component, const std::wstring &event, const std::wstring &text,
                                      const std::wstring &user, std::wstring *why)>;
    void UseNamespaces(EmitFn emit) { emit_ = std::move(emit); }
    // A program's call of the function Service.<handler> of `component`'s backend, with `text`
    // (animelogon.exe call): passed on while that backend runs for the screen shown now, and answered
    // once it answers; answered at once when it does not run. Any thread; waits a little longer than
    // a call of the screen's may take.
    animelogon::channels::CallAnswer CallFromOutside(const std::wstring &component, const std::wstring &handler, const std::wstring &text);

private:
    enum class Identity { None, Startup, Locked };
    // A call passed on: from which overlay connection, with the overlay's id.
    struct Passed {
        unsigned connection = 0;
        uint64_t id = 0;
        std::wstring component;
        ULONGLONG since = 0;
        bool agent = false;
    };

    void ServeScreen();
    void ServeAgent();
    void Run();
    void TakeScreen(animelogon::backend::Message &m);
    void TakeAgent(animelogon::backend::Message &m);
    void TakeStartup(const animelogon::backend::Message &m);
    // The identity the console's screen has now, and its person's SID while locked.
    Identity Now(std::vector<unsigned char> *sid, DWORD *session) const;
    void Begin();
    // What the screen shows, as the runs a Manager takes: each component once, with its blocks.
    std::vector<animelogon::backend::Run> Runs() const;
    void SendRuns();
    void Write(const animelogon::backend::Message &m, bool fromAgent);
    // A frontend script's write the lock screen hands on (servicecalls.h Write).
    void ScreenWrite(const animelogon::backend::Message &m);
    // A picture a backend made: checked and kept beside the component's store (componentdata.h).
    void Picture(const animelogon::backend::Message &m, bool fromAgent);
    void Reply(const animelogon::backend::Message &m);
    // A backend's signal, passed to the lock screen for the component's frontend scripts.
    void Signal(const animelogon::backend::Message &m);
    void Ready(const std::wstring &component, bool ready);
    // A crash or timeout of a component's backend, counted; `startup`: the start-up screen's, whose
    // log the service keeps (the agent writes a lock screen's into the person's own).
    void Strike(const std::wstring &component, const std::wstring &why, bool startup);
    void Clean(const std::wstring &component);
    void Log(const std::wstring &component, const std::wstring &line, bool startup);
    // An event a backend sent (Kind::Emit), to the namespaces' queue.
    void Emitted(const animelogon::backend::Message &m, bool fromAgent);
    std::wstring HashOf(const std::wstring &component) const;
    bool Disabled(const std::wstring &component);
    // Tells the agent component's network policy (backend/netpolicy.h): its network list with the
    // Feed addresses of store put in, and its secrets. Only while components may use the network.
    void SendPolicy(const std::wstring &component, const animelogon::expr::Value &store);
    void TakeSecrets(const std::wstring &component);

    ComponentData *data_ = nullptr;
    HANDLE stop_ = nullptr, screenPipe_ = INVALID_HANDLE_VALUE, agentPipe_ = INVALID_HANDLE_VALUE;
    std::thread screenThread_, agentThread_, worker_;
    animelogon::backend::Link screen_, agent_;
    std::mutex lock_;  // what the pipe threads and Changed hand the worker
    unsigned screenConnection_ = 0, agentConnection_ = 0;  // counted up as each connects
    std::vector<unsigned char> agentSid_;                  // the person the connected agent runs as
    std::deque<std::tuple<std::wstring, animelogon::componentdata::Write, animelogon::expr::Value>> changes_;
    std::deque<std::wstring> secretChanges_;
    // A program's call, handed to the worker, and its answer, which the caller waits for.
    struct OutsideAnswer {
        OutsideAnswer() : done(CreateEventW(nullptr, TRUE, FALSE, nullptr)) {}
        ~OutsideAnswer() {
            if (done) CloseHandle(done);
        }
        void Set(animelogon::channels::CallStatus status, const std::wstring &text) {
            std::lock_guard<std::mutex> hold(lock);
            answer.status = status;
            answer.text = text;
            SetEvent(done);
        }
        HANDLE done;
        std::mutex lock;
        animelogon::channels::CallAnswer answer;
    };
    struct Outside {
        std::wstring component, handler, text;
        std::shared_ptr<OutsideAnswer> answer;
    };
    std::deque<Outside> outsideQueue_;
    EmitFn emit_;
    // Passes a program's call on to the backend that runs for it, or answers it now.
    void PassOutside(Outside &call);

    // The worker's own.
    bool covered_ = false;                 // the overlay has said what is on the screen
    bool dirty_ = false;                   // what runs has to be told again
    unsigned coveredBy_ = 0;               // which overlay connection
    std::vector<animelogon::backend::Instance> instances_;  // with a backend, on the screen
    Identity identity_ = Identity::None;   // whose screen the backends run for
    std::vector<unsigned char> sid_;       // that person's, while Locked
    bool agentRuns_ = false;               // the agent has been told to run them
    unsigned agentToldOn_ = 0;             // on which agent connection
    std::set<std::wstring> agentHas_;      // components the agent may write for
    std::map<uint64_t, Passed> passed_;    // by the service's own id
    struct OutsidePassed {
        std::shared_ptr<OutsideAnswer> answer;
        ULONGLONG since = 0;
        bool agent = false;
    };
    std::map<uint64_t, OutsidePassed> outside_;  // programs' calls passed on, by the same ids
    uint64_t nextId_ = 0;
    std::map<std::wstring, bool> ready_;   // what the overlay was told
    std::unique_ptr<animelogon::backend::Health> health_;
    std::unique_ptr<animelogon::backend::Manager> startup_;
    bool networkOn_ = false;               // components may use the network (settings.ini), as last read
};
