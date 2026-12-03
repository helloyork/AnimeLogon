#include "animelogon/netclient.h"

#include <algorithm>

#include "animelogon/components.h"
#include "animelogon/paths.h"
#include "animelogon/text.h"

namespace animelogon::backend {
namespace {

constexpr size_t kMaxQueued = 64ull * 1024 * 1024;  // waiting to be written to the network process
constexpr size_t kMaxInbox = 8192;                  // read from it and not taken yet

double SteadySeconds() { return (double)GetTickCount64() / 1000.0; }

}  // namespace

NetworkClient::NetworkClient(Options options) : options_(std::move(options)) {
    if (options_.program.empty()) options_.program = paths::ModuleDir() + L"fetcher.exe";
    arrived_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
}

NetworkClient::~NetworkClient() {
    EndProcess();
    if (arrived_) CloseHandle(arrived_);
}

double NetworkClient::Now() const { return options_.clock ? options_.clock() : SteadySeconds(); }

bool NetworkClient::Running() const {
    std::lock_guard<std::mutex> hold(lock_);
    return running_;
}

bool NetworkClient::Start(std::wstring *why) {
    EndProcess();
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE childRead = nullptr, childWrite = nullptr;
    if (!CreatePipe(&childRead, &write_, &sa, 64 * 1024) || !CreatePipe(&read_, &childWrite, &sa, 64 * 1024)) {
        if (childRead) CloseHandle(childRead);
        if (childWrite) CloseHandle(childWrite);
        if (why) *why = Format(L"the network process's pipes could not be made (%lu)", GetLastError());
        return false;
    }
    SetHandleInformation(read_, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(write_, HANDLE_FLAG_INHERIT, 0);
    sandbox::Options o;
    o.program = options_.program;
    o.arguments = std::to_wstring(reinterpret_cast<uintptr_t>(childRead)) + L" " + std::to_wstring(reinterpret_cast<uintptr_t>(childWrite));
    o.inherit = {childRead, childWrite};
    o.memory = options_.memory;
    o.cpuPercent = options_.cpuPercent;
    o.capabilities = {sandbox::kInternetClient, sandbox::kPrivateNetwork};
    o.profile = L"AnimeLogon.Network";
    o.displayName = L"AnimeLogon Network";
    o.description = L"Sends the network requests of components' backends";
    o.stationPrefix = L"AnimeLogonNetwork";
    o.desktopPrefix = L"Network";
    o.priorityClass = BELOW_NORMAL_PRIORITY_CLASS;
    process_.reset();
    process_ = std::make_unique<sandbox::Process>();
    const bool started = process_->Start(o, why);
    CloseHandle(childRead);
    CloseHandle(childWrite);
    if (!started) {
        CloseHandle(read_);
        CloseHandle(write_);
        read_ = write_ = nullptr;
        return false;
    }
    {
        std::lock_guard<std::mutex> hold(lock_);
        stopping_ = false;
        running_ = true;
    }
    reader_ = std::thread([this] { Read(); });
    writer_ = std::thread([this] { Write(); });
    for (const auto &[component, policy] : policies_) {
        Message m;
        m.kind = backend::Kind::Policy;
        m.component = component;
        m.policy = policy;
        Send(m);
    }
    return true;
}

void NetworkClient::EndProcess() {
    {
        std::lock_guard<std::mutex> hold(lock_);
        stopping_ = true;
        running_ = false;
        outbox_.clear();
        wake_.notify_all();
    }
    if (process_) process_->End(0);
    if (reader_.joinable()) reader_.join();
    if (writer_.joinable()) writer_.join();
    if (read_) CloseHandle(read_);
    if (write_) CloseHandle(write_);
    read_ = write_ = nullptr;
    std::lock_guard<std::mutex> hold(lock_);
    inbox_.clear();
}

void NetworkClient::Stop() {
    EndProcess();
    Fail(L"offline", L"the computer is no longer locked, or components may no longer use the network");
}

void NetworkClient::Fail(const wchar_t *why, const std::wstring &detail) {
    for (const auto &[n, r] : routes_) {
        if (r.kind == Kind::Socket) {
            Message m;
            m.kind = backend::Kind::WsClosed;
            m.id = r.id;
            m.text = detail;
            out_.emplace_back(r.component, std::move(m));
        } else {
            Answer(r.component, r.id, why, detail);
        }
    }
    routes_.clear();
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

void NetworkClient::Send(const Message &m) {
    std::string payload = Encode(m);
    std::lock_guard<std::mutex> hold(lock_);
    if (!running_ || stopping_) return;
    size_t queued = payload.size();
    for (const std::string &s : outbox_) queued += s.size();
    if (payload.size() > kMaxMessage || queued > kMaxQueued) {
        // It is not reading: it ends, and Tick answers for what it had.
        TerminateProcess(process_->process(), 0);
        return;
    }
    outbox_.push_back(std::move(payload));
    wake_.notify_one();
}

void NetworkClient::Write() {
    for (;;) {
        std::string payload;
        {
            std::unique_lock<std::mutex> hold(lock_);
            wake_.wait(hold, [this] { return stopping_ || !outbox_.empty(); });
            if (stopping_) return;
            payload = std::move(outbox_.front());
            outbox_.pop_front();
        }
        if (!WriteFrame(write_, payload)) return;
    }
}

void NetworkClient::Read() {
    std::string payload;
    while (ReadFrame(read_, &payload, kMaxMessage)) {
        Message m;
        if (!Decode(payload, &m) ||
            (m.kind != backend::Kind::Fetched && m.kind != backend::Kind::WsMessage && m.kind != backend::Kind::WsClosed && m.kind != backend::Kind::Log)) {
            TerminateProcess(process_->process(), 0);
            break;
        }
        std::lock_guard<std::mutex> hold(lock_);
        if (inbox_.size() >= kMaxInbox) {
            TerminateProcess(process_->process(), 0);
            break;
        }
        inbox_.push_back(std::move(m));
        SetEvent(arrived_);
    }
}

void NetworkClient::Receive(Message m) {
    std::lock_guard<std::mutex> hold(lock_);
    inbox_.push_back(std::move(m));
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
    Send(m);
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
            asked_.insert(component);  // what the network process says of it may be logged, even once answered
            const uint64_t n = ++next_;
            routes_[n] = {component, in.id, in.kind == backend::Kind::Fetch ? Kind::Fetch : Kind::Opening, Now()};
            Message m;
            m.kind = in.kind;
            m.component = component;
            m.id = n;
            m.text = in.text;
            m.values = in.values;
            Send(m);
            break;
        }
        case backend::Kind::WsSend:
        case backend::Kind::WsClose: {
            const uint64_t n = socketOf(in.id);
            if (!n) return;
            if (in.kind == backend::Kind::WsClose) routes_.erase(n);
            Message m;
            m.kind = in.kind;
            m.component = component;
            m.id = n;
            m.text = in.text;
            Send(m);
            break;
        }
        case backend::Kind::Stopped: {
            // Its backend ended: nothing of it waits any more, and its sockets close.
            for (auto it = routes_.begin(); it != routes_.end();) it = it->second.component == component ? routes_.erase(it) : std::next(it);
            Message m;
            m.kind = backend::Kind::StopAll;
            m.component = component;
            Send(m);
            break;
        }
        default: break;
    }
}

std::vector<std::pair<std::wstring, Message>> NetworkClient::Take() {
    std::deque<Message> came;
    {
        std::lock_guard<std::mutex> hold(lock_);
        came.swap(inbox_);
    }
    for (Message &m : came) {
        if (m.kind == backend::Kind::Log) {
            // A line about a component goes to that component's log, a file the agent names after it:
            // only a component id this client was told of passes, so a network process broken into
            // cannot name a file anywhere else (..\..\) or speak for a component it does not serve.
            if (Knows(m.component)) out_.emplace_back(m.component, std::move(m));
            continue;
        }
        const auto it = routes_.find(m.id);
        if (it == routes_.end()) {
            // An answer to what is no longer waited for: a socket opened for nobody is closed again.
            if (m.kind == backend::Kind::Fetched && !m.values.empty() && !m.values[0].nil()) {
                Message close;
                close.kind = backend::Kind::WsClose;
                close.id = m.id;
                Send(close);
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
    bool ended = false;
    {
        std::lock_guard<std::mutex> hold(lock_);
        ended = running_ && process_ && !process_->Running();
        if (ended) running_ = false;
    }
    if (ended) {
        const DWORD code = process_->ExitCode();
        EndProcess();
        Fail(L"offline", Format(L"the network process ended (0x%08lX)", code));
        Message log;
        log.kind = backend::Kind::Log;
        log.text = Format(L"network: the network process ended (0x%08lX)", code);
        out_.emplace_back(L"", std::move(log));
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
