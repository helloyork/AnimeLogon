#include "namespaces.h"

#include <sddl.h>

#include <vector>

#include "animelogon/log.h"

namespace {

using namespace animelogon;
using expr::Value;

constexpr DWORD kReadMs = 5000;   // the longest a request may take to arrive once connected
constexpr DWORD kWriteMs = 5000;  // and an answer or an event to be taken

double Seconds() { return (double)GetTickCount64() / 1000.0; }

uint64_t NowTicks() {
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    return ((uint64_t)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
}

// The SID of the person on the other end of `pipe`, as text; it has sent a message already.
bool ClientUser(HANDLE pipe, std::wstring *sid) {
    if (!ImpersonateNamedPipeClient(pipe)) return false;
    HANDLE token = nullptr;
    const BOOL opened = OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &token);
    RevertToSelf();
    if (!opened) return false;
    BYTE buffer[512];
    DWORD need = 0;
    bool ok = false;
    if (GetTokenInformation(token, TokenUser, buffer, sizeof(buffer), &need)) {
        wchar_t *text = nullptr;
        if (ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER *>(buffer)->User.Sid, &text)) {
            *sid = text;
            LocalFree(text);
            ok = true;
        }
    }
    CloseHandle(token);
    return ok;
}

// Waits for the overlapped call on `ov`, at most `ms`; false when it did not finish (then
// cancelled) or the service is stopping.
bool Wait(HANDLE pipe, OVERLAPPED *ov, HANDLE stop, DWORD ms) {
    HANDLE both[] = {ov->hEvent, stop};
    const DWORD r = WaitForMultipleObjects(2, both, FALSE, ms);
    if (r == WAIT_OBJECT_0) return true;
    CancelIoEx(pipe, ov);
    DWORD ignored = 0;
    GetOverlappedResult(pipe, ov, &ignored, TRUE);
    return false;
}

// One whole message from `pipe`, however many reads it takes; false when it did not come in time,
// was larger than `most` or the pipe broke.
bool ReadMessage(HANDLE pipe, OVERLAPPED *ov, HANDLE stop, DWORD ms, size_t most, std::string *out) {
    out->clear();
    std::vector<char> chunk(64 * 1024);
    while (out->size() <= most) {
        ResetEvent(ov->hEvent);
        DWORD done = 0;
        BOOL ok = ReadFile(pipe, chunk.data(), (DWORD)chunk.size(), &done, ov);
        DWORD e = ok ? ERROR_SUCCESS : GetLastError();
        if (e == ERROR_IO_PENDING) {
            if (!Wait(pipe, ov, stop, ms)) return false;
            ok = GetOverlappedResult(pipe, ov, &done, FALSE);
            e = ok ? ERROR_SUCCESS : GetLastError();
        }
        if (e != ERROR_SUCCESS && e != ERROR_MORE_DATA) return false;
        out->append(chunk.data(), done);
        if (e == ERROR_SUCCESS) return out->size() <= most;
    }
    return false;
}

bool WriteMessage(HANDLE pipe, OVERLAPPED *ov, HANDLE stop, const std::string &message) {
    ResetEvent(ov->hEvent);
    DWORD done = 0;
    BOOL ok = WriteFile(pipe, message.data(), (DWORD)message.size(), &done, ov);
    DWORD e = ok ? ERROR_SUCCESS : GetLastError();
    if (e == ERROR_IO_PENDING) {
        if (!Wait(pipe, ov, stop, kWriteMs)) return false;
        ok = GetOverlappedResult(pipe, ov, &done, FALSE);
        e = ok ? ERROR_SUCCESS : GetLastError();
    }
    return e == ERROR_SUCCESS && done == message.size();
}

}  // namespace

bool Namespaces::Start(const wchar_t *pipe, const wchar_t *sddl) {
    pipeName_ = pipe;
    sddl_ = sddl;
    {
        std::lock_guard<std::mutex> hold(stateLock_);
        Value block;
        std::wstring why;
        if (componentdata::ReadBlock(channels::EventsPath(), &block, &why)) {
            if (!channels::EventQueue::FromBlock(block, &queue_, &why)) ALOG(L"namespaces: the waiting events could not be read -- %s; starting with none", why.c_str());
        } else {
            ALOG(L"namespaces: the waiting events could not be read -- %s; starting with none", why.c_str());
        }
    }
    stop_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    // The first instance, made here, so that a program that made the pipe before the service fails
    // this rather than being talked to.
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl_.c_str(), SDDL_REVISION_1, &sd, nullptr)) return false;
    SECURITY_ATTRIBUTES sa{sizeof(sa), sd, FALSE};
    HANDLE first = CreateNamedPipeW(pipeName_.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
                                    PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
                                    channels::kMaxConnections, 64 * 1024, 64 * 1024, 0, &sa);
    const DWORD e = GetLastError();
    LocalFree(sd);
    if (first == INVALID_HANDLE_VALUE) {
        ALOG(L"namespaces: cannot make the pipe (%lu) -- programs cannot call components or listen to them", e);
        CloseHandle(stop_);
        stop_ = nullptr;
        return false;
    }
    accept_ = std::thread([this, first] {
        HANDLE instance = first;
        while (WaitForSingleObject(stop_, 0) != WAIT_OBJECT_0) {
            if (instance == INVALID_HANDLE_VALUE) {
                PSECURITY_DESCRIPTOR d = nullptr;
                if (ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl_.c_str(), SDDL_REVISION_1, &d, nullptr)) {
                    SECURITY_ATTRIBUTES a{sizeof(a), d, FALSE};
                    instance = CreateNamedPipeW(pipeName_.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED,
                                                PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
                                                channels::kMaxConnections, 64 * 1024, 64 * 1024, 0, &a);
                    LocalFree(d);
                }
                // Every instance in use: wait for one to be let go.
                if (instance == INVALID_HANDLE_VALUE) {
                    if (WaitForSingleObject(stop_, 500) == WAIT_OBJECT_0) break;
                    continue;
                }
            }
            OVERLAPPED ov{};
            ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            BOOL ok = ConnectNamedPipe(instance, &ov);
            DWORD err = ok ? ERROR_SUCCESS : GetLastError();
            if (err == ERROR_IO_PENDING) {
                if (Wait(instance, &ov, stop_, INFINITE)) {
                    DWORD ignored = 0;
                    ok = GetOverlappedResult(instance, &ov, &ignored, FALSE);
                    err = ok ? ERROR_SUCCESS : GetLastError();
                } else {
                    err = ERROR_OPERATION_ABORTED;
                }
            }
            CloseHandle(ov.hEvent);
            if (err != ERROR_SUCCESS && err != ERROR_PIPE_CONNECTED) {
                DisconnectNamedPipe(instance);
                if (WaitForSingleObject(stop_, 0) == WAIT_OBJECT_0) break;
                continue;  // the same instance waits again
            }
            // The connection gets a thread of its own; finished ones are let go first.
            std::lock_guard<std::mutex> hold(workersLock_);
            for (auto it = workers_.begin(); it != workers_.end();) {
                if (it->done->load()) {
                    it->thread.join();
                    it = workers_.erase(it);
                } else {
                    ++it;
                }
            }
            auto done = std::make_shared<std::atomic<bool>>(false);
            HANDLE connected = instance;
            workers_.push_back({std::thread([this, connected, done] {
                                    Serve(connected);
                                    done->store(true);
                                }),
                                done});
            instance = INVALID_HANDLE_VALUE;
        }
        if (instance != INVALID_HANDLE_VALUE) CloseHandle(instance);
    });
    return true;
}

void Namespaces::Stop() {
    if (!stop_) return;
    SetEvent(stop_);
    if (accept_.joinable()) accept_.join();
    {
        std::lock_guard<std::mutex> hold(workersLock_);
        for (Worker &w : workers_)
            if (w.thread.joinable()) w.thread.join();
        workers_.clear();
    }
    CloseHandle(stop_);
    stop_ = nullptr;
}

void Namespaces::Persist() {
    const DWORD e = componentdata::WriteBlock(channels::EventsPath(), queue_.ToBlock(), systemOnly_);
    if (e != ERROR_SUCCESS) ALOG(L"namespaces: the waiting events could not be kept (%lu)", e);
}

size_t Namespaces::Waiting() {
    std::lock_guard<std::mutex> hold(stateLock_);
    return queue_.size();
}

channels::CallAnswer Namespaces::Take(const channels::Call &call, const std::wstring &user) {
    channels::CallAnswer answer;
    if (!alc::IsNamespaceName(call.space) || !alc::IsActionName(call.action)) {
        answer.text = L"that is not a namespace and an action";
        return answer;
    }
    {
        std::lock_guard<std::mutex> hold(stateLock_);
        if (!calls_.Take(user + L"|" + call.space, Seconds())) {
            answer.status = channels::CallStatus::TooMany;
            return answer;
        }
    }
    std::wstring component, handler;
    {
        std::lock_guard<std::mutex> hold(dirLock_);
        directory_.Refresh();
        const channels::Directory::Entry *owner = directory_.Owner(call.space);
        const alc::Namespace::Action *action = owner ? owner->space.FindAction(call.action) : nullptr;
        if (!action) {
            answer.status = channels::CallStatus::Nobody;
            answer.text = owner ? L"the namespace " + call.space + L" has no action " + call.action
                                : L"no installed component has the namespace " + call.space;
            return answer;
        }
        component = owner->id;
        handler = action->handler;
    }
    if (!call_) {
        answer.status = channels::CallStatus::NotRunning;
        return answer;
    }
    return call_(component, handler, call.text);
}

bool Namespaces::Emit(const std::wstring &component, const std::wstring &event, const std::wstring &text, const std::wstring &user,
                      std::wstring *why) {
    std::wstring channel;
    {
        std::lock_guard<std::mutex> hold(dirLock_);
        directory_.Refresh();
        const channels::Directory::Entry *entry = directory_.Find(component);
        if (!entry || !entry->space.HasEvent(event)) {
            if (why) *why = L"the component's <namespace> has no <event name=\"" + event + L"\">";
            return false;
        }
        channel = channels::ChannelOf(entry->space.name, event);
    }
    std::lock_guard<std::mutex> hold(stateLock_);
    if (!emits_.Take(component + L"|" + channel, Seconds())) {
        if (why) *why = L"the component sends " + event + L" too often";
        return false;
    }
    channels::Event e;
    e.user = user;
    e.channel = channel;
    e.component = component;
    e.value = Value::String(text);
    e.at = NowTicks();
    if (!queue_.Add(std::move(e), why)) return false;
    Persist();
    for (auto &[id, l] : listeners_)
        if (l.channel == channel && (user.empty() || l.user == user)) SetEvent(l.wake);
    ALOG(L"namespaces: %s sent %s; %zu event(s) wait for listeners", component.c_str(), channel.c_str(), queue_.size());
    return true;
}

void Namespaces::Serve(HANDLE pipe) {
    OVERLAPPED ov{};
    ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    ULONG session = 0;
    std::string bytes;
    if (ReadMessage(pipe, &ov, stop_, kReadMs, channels::kMaxMessage, &bytes)) {
        GetNamedPipeClientSessionId(pipe, &session);
        std::wstring user, why;
        channels::Request q;
        const bool known = ClientUser(pipe, &user);
        if (!known || !channels::DecodeRequest(bytes, &q, &why)) {
            if (known) why = L"the request is not one the service takes: " + why;
            else why = L"the person who sent it could not be told";
            ALOG(L"namespaces: a request from session %lu was refused -- %s", session, why.c_str());
            // A call expects a call's answer, a listener any service message.
            channels::CallAnswer refused;
            refused.text = why;
            WriteMessage(pipe, &ov, stop_, bytes.size() > 4 && bytes[4] == 'L' ? channels::EncodeServiceMessage({channels::ServiceMessage::Kind::Refused, 0, 0, Value(), why})
                                                                                : channels::EncodeCallAnswer(refused));
        } else if (q.kind == channels::Request::Kind::Call) {
            const channels::CallAnswer a = Take(q.call, user);
            static const wchar_t *const kOutcomes[] = {L"answered", L"failed", L"not running", L"no such namespace or action", L"too many calls",
                                                       L"not answered in time", L"refused"};
            ALOG(L"namespaces: a call of %s %s from session %lu -- %s", q.call.space.c_str(), q.call.action.c_str(), session,
                 kOutcomes[(int)a.status]);
            if (WriteMessage(pipe, &ov, stop_, channels::EncodeCallAnswer(a))) {
                // The client closes its end once it has the answer, which ends this read.
                std::string spare;
                ReadMessage(pipe, &ov, stop_, kWriteMs, 16, &spare);
            }
        } else {
            ServeListen(pipe, &ov, user, q.listen, session);
        }
    }
    DisconnectNamedPipe(pipe);
    CloseHandle(pipe);
    CloseHandle(ov.hEvent);
}

void Namespaces::ServeListen(HANDLE pipe, OVERLAPPED *ov, const std::wstring &user, const channels::Listen &listen, ULONG session) {
    size_t emitters = 0;
    {
        std::lock_guard<std::mutex> hold(dirLock_);
        directory_.Refresh();
        const size_t dot = listen.channel.rfind(L'.');
        const channels::Directory::Entry *owner = directory_.Owner(listen.channel.substr(0, dot));
        emitters = owner && owner->space.HasEvent(listen.channel.substr(dot + 1)) ? 1 : 0;
    }
    channels::ServiceMessage hello;
    hello.kind = channels::ServiceMessage::Kind::Hello;
    hello.emitters = emitters;
    if (!WriteMessage(pipe, ov, stop_, channels::EncodeServiceMessage(hello))) return;
    HANDLE wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    uint64_t me = 0;
    {
        std::lock_guard<std::mutex> hold(stateLock_);
        me = nextListener_++;
        listeners_[me] = {user, listen.channel, wake};
    }
    ALOG(L"namespaces: a program in session %lu listens to %s", session, listen.channel.c_str());
    // Acks arrive while events go out: a read stays pending on its own OVERLAPPED the whole time.
    OVERLAPPED rov{};
    rov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    char ack[64];
    DWORD got = 0;
    bool reading = false, broken = false;
    auto startRead = [&] {
        ResetEvent(rov.hEvent);
        const BOOL ok = ReadFile(pipe, ack, sizeof(ack), &got, &rov);
        const DWORD e = ok ? ERROR_SUCCESS : GetLastError();
        reading = e == ERROR_IO_PENDING || e == ERROR_SUCCESS;
        if (!reading) broken = true;
        // Done at once: the event is set all the same, and the loop below takes it.
    };
    startRead();
    uint64_t outstanding = 0;
    while (!broken) {
        if (!outstanding) {
            channels::ServiceMessage m;
            {
                std::lock_guard<std::mutex> hold(stateLock_);
                if (const channels::Event *e = queue_.Next(user, listen.channel, busy_)) {
                    outstanding = e->seq;
                    busy_.insert(e->seq);
                    m.kind = channels::ServiceMessage::Kind::Event;
                    m.seq = e->seq;
                    m.value = e->value;
                }
            }
            if (outstanding && !WriteMessage(pipe, ov, stop_, channels::EncodeServiceMessage(m))) break;
        }
        HANDLE waits[] = {rov.hEvent, wake, stop_};
        const DWORD r = WaitForMultipleObjects(3, waits, FALSE, INFINITE);
        if (r == WAIT_OBJECT_0 + 2) break;
        if (r == WAIT_OBJECT_0 + 1) continue;  // something for it may be waiting
        if (r != WAIT_OBJECT_0) break;
        if (!GetOverlappedResult(pipe, &rov, &got, FALSE)) break;  // the listener went away
        uint64_t seq = 0;
        if (!channels::DecodeAck(std::string_view(ack, got), &seq)) break;
        if (outstanding && seq == outstanding) {
            std::lock_guard<std::mutex> hold(stateLock_);
            busy_.erase(outstanding);
            if (queue_.Remove(outstanding)) Persist();
            outstanding = 0;
        }
        startRead();
    }
    if (reading) {
        CancelIoEx(pipe, &rov);
        GetOverlappedResult(pipe, &rov, &got, TRUE);
    }
    CloseHandle(rov.hEvent);
    {
        std::lock_guard<std::mutex> hold(stateLock_);
        if (outstanding) busy_.erase(outstanding);
        listeners_.erase(me);
    }
    CloseHandle(wake);
}
