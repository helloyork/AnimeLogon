#include "animelogon/netclient.h"

#include <algorithm>

#include "animelogon/components.h"
#include "animelogon/log.h"
#include "animelogon/netallow.h"
#include "animelogon/paths.h"
#include "animelogon/text.h"

namespace animelogon::backend {
namespace {

constexpr size_t kMaxQueued = 64ull * 1024 * 1024;  // waiting to be written to a network process
constexpr size_t kMaxInbox = 8192;                  // read from them and not taken yet

double SteadySeconds() { return (double)GetTickCount64() / 1000.0; }

// Whether a request's address is this computer's own, which only the loopback process reaches. An
// address that does not read goes to the other process, which says why.
bool ToThisComputer(const std::wstring &written) {
    netallow::Url url;
    return netallow::ParseUrl(written, &url) && netallow::IsLoopbackHost(url.host, url.ip);
}

}  // namespace

NetworkClient::NetworkClient(Options options) : options_(std::move(options)) {
    if (options_.program.empty()) options_.program = paths::ModuleDir() + L"fetcher.exe";
    arrived_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    loop_.loopback = true;
}

NetworkClient::~NetworkClient() {
    EndProcess();
    if (arrived_) CloseHandle(arrived_);
}

double NetworkClient::Now() const { return options_.clock ? options_.clock() : SteadySeconds(); }

bool NetworkClient::ChannelRunning(const Channel &c) const {
    std::lock_guard<std::mutex> hold(lock_);
    return c.running;
}

bool NetworkClient::Running() const { return ChannelRunning(main_); }

bool NetworkClient::LoopbackRunning() const { return ChannelRunning(loop_); }

bool NetworkClient::Start(std::wstring *why) {
    EndProcess();
    loop_.failed.clear();
    return StartChannel(main_, why);
}

bool NetworkClient::StartChannel(Channel &c, std::wstring *why) {
    EndChannel(c);
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE childRead = nullptr, childWrite = nullptr;
    if (!CreatePipe(&childRead, &c.write, &sa, 64 * 1024) || !CreatePipe(&c.read, &childWrite, &sa, 64 * 1024)) {
        if (childRead) CloseHandle(childRead);
        if (childWrite) CloseHandle(childWrite);
        if (c.write) CloseHandle(c.write);
        c.write = nullptr;
        if (why) *why = Format(L"the network process's pipes could not be made (%lu)", GetLastError());
        return false;
    }
    SetHandleInformation(c.read, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(c.write, HANDLE_FLAG_INHERIT, 0);
    sandbox::Options o;
    o.program = options_.program;
    o.arguments = std::to_wstring(reinterpret_cast<uintptr_t>(childRead)) + L" " + std::to_wstring(reinterpret_cast<uintptr_t>(childWrite));
    o.inherit = {childRead, childWrite};
    o.memory = options_.memory;
    o.cpuPercent = options_.cpuPercent;
    o.priorityClass = BELOW_NORMAL_PRIORITY_CLASS;
    if (c.loopback) {
        // No AppContainer can reach this computer's own addresses: this one runs without a
        // container, from the restricted token alone.
        o.arguments += L" loopback";
        o.container = false;
        o.stationPrefix = L"AnimeLogonLoopback";
        o.desktopPrefix = L"Loopback";
    } else {
        o.capabilities = {sandbox::kInternetClient, sandbox::kPrivateNetwork};
        o.profile = L"AnimeLogon.Network";
        o.displayName = L"AnimeLogon Network";
        o.description = L"Sends the network requests of components' backends";
        o.stationPrefix = L"AnimeLogonNetwork";
        o.desktopPrefix = L"Network";
    }
    c.process = std::make_unique<sandbox::Process>();
    const bool started = c.process->Start(o, why);
    CloseHandle(childRead);
    CloseHandle(childWrite);
    if (!started) {
        CloseHandle(c.read);
        CloseHandle(c.write);
        c.read = c.write = nullptr;
        return false;
    }
    {
        std::lock_guard<std::mutex> hold(lock_);
        c.stopping = false;
        c.running = true;
    }
    c.reader = std::thread([this, &c] { Read(c); });
    c.writer = std::thread([this, &c] { Write(c); });
    for (const auto &[component, policy] : policies_) {
        Message m;
        m.kind = backend::Kind::Policy;
        m.component = component;
        m.policy = policy;
        Send(c, m);
    }
    return true;
}

void NetworkClient::EndChannel(Channel &c) {
    {
        std::lock_guard<std::mutex> hold(lock_);
        c.stopping = true;
        c.running = false;
        c.outbox.clear();
        wake_.notify_all();
    }
    if (c.process) c.process->End(0);
    if (c.reader.joinable()) c.reader.join();
    if (c.writer.joinable()) c.writer.join();
    if (c.read) CloseHandle(c.read);
    if (c.write) CloseHandle(c.write);
    c.read = c.write = nullptr;
}

void NetworkClient::EndProcess() {
    EndChannel(main_);
    EndChannel(loop_);
    std::lock_guard<std::mutex> hold(lock_);
    inbox_.clear();
}

void NetworkClient::Stop() {
    EndProcess();
    Fail(true, false, L"offline", L"the computer is no longer locked, or components may no longer use the network");
}

void NetworkClient::Fail(bool all, bool loopback, const wchar_t *why, const std::wstring &detail) {
    for (auto it = routes_.begin(); it != routes_.end();) {
        const Route &r = it->second;
        if (!all && r.loopback != loopback) {
            ++it;
            continue;
        }
        if (r.kind == Kind::Socket) {
            Message m;
            m.kind = backend::Kind::WsClosed;
            m.id = r.id;
            m.text = detail;
            out_.emplace_back(r.component, std::move(m));
        } else {
            Answer(r.component, r.id, why, detail);
        }
        it = routes_.erase(it);
    }
    SetEvent(arrived_);
}

void NetworkClient::Answer(const std::wstring &component, uint64_t id, const wchar_t *why, const std::wstring &detail) {
    Message m;
    m.kind = backend::Kind::Fetched;
    m.id = id;
    m.values = {expr::Value(), expr::Value::String(why), expr::Value::String(detail)};
    out_.emplace_back(component, std::move(m));
    SetEvent(arrived_);
}

void NetworkClient::Send(Channel &c, const Message &m) {
    std::string payload = Encode(m);
    std::lock_guard<std::mutex> hold(lock_);
    if (!c.running || c.stopping) return;
    size_t queued = payload.size();
    for (const std::string &s : c.outbox) queued += s.size();
    if (payload.size() > kMaxMessage || queued > kMaxQueued) {
        // It is not reading: it ends, and Tick answers for what it had.
        TerminateProcess(c.process->process(), 0);
        return;
    }
    c.outbox.push_back(std::move(payload));
    wake_.notify_all();
}

void NetworkClient::Write(Channel &c) {
    for (;;) {
        std::string payload;
        {
            std::unique_lock<std::mutex> hold(lock_);
            wake_.wait(hold, [&c] { return c.stopping || !c.outbox.empty(); });
            if (c.stopping) return;
            payload = std::move(c.outbox.front());
            c.outbox.pop_front();
        }
        if (!WriteFrame(c.write, payload)) return;
    }
}

void NetworkClient::Read(Channel &c) {
    std::string payload;
    while (ReadFrame(c.read, &payload, kMaxMessage)) {
        Message m;
        if (!Decode(payload, &m) ||
            (m.kind != backend::Kind::Fetched && m.kind != backend::Kind::WsMessage && m.kind != backend::Kind::WsClosed && m.kind != backend::Kind::Log)) {
            TerminateProcess(c.process->process(), 0);
            break;
        }
        std::lock_guard<std::mutex> hold(lock_);
        if (inbox_.size() >= kMaxInbox) {
            TerminateProcess(c.process->process(), 0);
            break;
        }
        inbox_.emplace_back(c.loopback, std::move(m));
        SetEvent(arrived_);
    }
}

void NetworkClient::Receive(Message m, bool loopback) {
    std::lock_guard<std::mutex> hold(lock_);
    inbox_.emplace_back(loopback, std::move(m));
    SetEvent(arrived_);
}

bool NetworkClient::Knows(const std::wstring &component) const {
    return IsComponentId(component) && (policies_.count(component) || asked_.count(component));
}

void NetworkClient::Policy(const std::wstring &component, const expr::Value &policy) {
    policies_[component] = policy;
    Message m;
    m.kind = backend::Kind::Policy;
    m.component = component;
    m.policy = policy;
    Send(main_, m);
    Send(loop_, m);
}

void NetworkClient::Request(const std::wstring &component, const Message &in) {
    auto socketOf = [&](uint64_t id) -> uint64_t {
        for (const auto &[n, r] : routes_)
            if (r.kind == Kind::Socket && r.component == component && r.id == id) return n;
        return 0;
    };
    switch (in.kind) {
        case backend::Kind::Fetch:
        case backend::Kind::WsOpen: {
            if (!Running()) return Answer(component, in.id, L"offline", L"there is no network process");
            const bool here = ToThisComputer(in.text);
            if (here && !LoopbackRunning()) {
                // The first request to this computer's own addresses on this lock screen starts the
                // process for them; one that could not start, or ended, is not started again.
                if (!loop_.failed.empty()) return Answer(component, in.id, L"offline", loop_.failed);
                std::wstring why;
                if (!StartChannel(loop_, &why)) {
                    loop_.failed = L"the process for this computer's addresses could not start: " + why;
                    ALOG(L"network: %s", loop_.failed.c_str());
                    return Answer(component, in.id, L"offline", loop_.failed);
                }
                ALOG(L"network: the process for this computer's addresses started");
            }
            asked_.insert(component);  // what the network process says of it may be logged, even once answered
            const uint64_t n = ++next_;
            routes_[n] = {component, in.id, in.kind == backend::Kind::Fetch ? Kind::Fetch : Kind::Opening, Now(), here};
            Message m;
            m.kind = in.kind;
            m.component = component;
            m.id = n;
            m.text = in.text;
            m.values = in.values;
            Send(here ? loop_ : main_, m);
            break;
        }
        case backend::Kind::WsSend:
        case backend::Kind::WsClose: {
            const uint64_t n = socketOf(in.id);
            if (!n) return;
            const bool here = routes_[n].loopback;
            if (in.kind == backend::Kind::WsClose) routes_.erase(n);
            Message m;
            m.kind = in.kind;
            m.component = component;
            m.id = n;
            m.text = in.text;
            Send(here ? loop_ : main_, m);
            break;
        }
        case backend::Kind::Stopped: {
            // Its backend ended: nothing of it waits any more, and its sockets close.
            for (auto it = routes_.begin(); it != routes_.end();) it = it->second.component == component ? routes_.erase(it) : std::next(it);
            Message m;
            m.kind = backend::Kind::StopAll;
            m.component = component;
            Send(main_, m);
            Send(loop_, m);
            break;
        }
        default: break;
    }
}

std::vector<std::pair<std::wstring, Message>> NetworkClient::Take() {
    std::deque<std::pair<bool, Message>> came;
    {
        std::lock_guard<std::mutex> hold(lock_);
        came.swap(inbox_);
    }
    for (auto &[fromLoopback, m] : came) {
        if (m.kind == backend::Kind::Log) {
            // A line about a component goes to that component's log, a file the agent names after it:
            // only a component id this client was told of passes, so a network process broken into
            // cannot name a file anywhere else (..\..\) or speak for a component it does not serve.
            if (Knows(m.component)) out_.emplace_back(m.component, std::move(m));
            continue;
        }
        const auto it = routes_.find(m.id);
        // An answer counts only from the process the request went to.
        if (it == routes_.end() || it->second.loopback != fromLoopback) {
            // An answer to what is no longer waited for: a socket opened for nobody is closed again.
            if (it == routes_.end() && m.kind == backend::Kind::Fetched && !m.values.empty() && !m.values[0].nil()) {
                Message close;
                close.kind = backend::Kind::WsClose;
                close.id = m.id;
                Send(fromLoopback ? loop_ : main_, close);
            }
            continue;
        }
        Route &r = it->second;
        const std::wstring component = r.component;
        Message back = std::move(m);
        back.id = r.id;
        back.component.clear();
        if (back.kind == backend::Kind::Fetched) {
            if (r.kind == Kind::Opening && !back.values.empty() && !back.values[0].nil()) r.kind = Kind::Socket;
            else routes_.erase(it);
        } else if (back.kind == backend::Kind::WsClosed) {
            routes_.erase(it);
        } else if (r.kind != Kind::Socket) {
            continue;  // a message for a socket that is not open: not passed on
        }
        out_.emplace_back(component, std::move(back));
    }
    std::vector<std::pair<std::wstring, Message>> out;
    out.swap(out_);
    return out;
}

void NetworkClient::Tick() {
    auto ended = [&](Channel &c) {
        std::lock_guard<std::mutex> hold(lock_);
        const bool gone = c.running && c.process && !c.process->Running();
        if (gone) c.running = false;
        return gone;
    };
    auto note = [&](const std::wstring &text) {
        Message log;
        log.kind = backend::Kind::Log;
        log.text = text;
        out_.emplace_back(L"", std::move(log));
    };
    if (ended(main_)) {
        // The network process went: everything waits for the next lock screen, this computer's
        // addresses too.
        const DWORD code = main_.process->ExitCode();
        EndProcess();
        Fail(true, false, L"offline", Format(L"the network process ended (0x%08lX)", code));
        note(Format(L"network: the network process ended (0x%08lX)", code));
    } else if (ended(loop_)) {
        const DWORD code = loop_.process->ExitCode();
        EndChannel(loop_);
        loop_.failed = Format(L"the process for this computer's addresses ended (0x%08lX)", code);
        Fail(false, true, L"offline", loop_.failed);
        note(L"network: " + loop_.failed);
    }
    const double now = Now();
    for (auto it = routes_.begin(); it != routes_.end();) {
        if (it->second.kind != Kind::Socket && now - it->second.since > options_.deadline) {
            Answer(it->second.component, it->second.id, L"timeout", L"no answer within the time a request has");
            it = routes_.erase(it);
        } else {
            ++it;
        }
    }
}

}  // namespace animelogon::backend
