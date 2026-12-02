#include "backendservice.h"

#include <sddl.h>
#include <wtsapi32.h>

#include <algorithm>

#include "clocktext.h"
#include "componentdata.h"
#include "animelogon/alctext.h"
#include "animelogon/components.h"
#include "animelogon/log.h"
#include "animelogon/netpolicy.h"
#include "animelogon/paths.h"
#include "animelogon/settings.h"
#include "animelogon/skin.h"
#include "animelogon/secure.h"
#include "animelogon/sha256.h"
#include "animelogon/text.h"
#include "animelogon/zones.h"

namespace {

using namespace animelogon;
using backend::Kind;
using backend::Message;

constexpr ULONGLONG kPassedMs = 12000;   // a call passed on and not answered is given up after this
constexpr DWORD kTickMs = 50;

std::wstring HealthPath() { return paths::DataDir() + L"\\backend-health.ini"; }

std::vector<unsigned char> SidOf(HANDLE token) {
    std::vector<unsigned char> buffer(256);
    DWORD need = 0;
    if (!GetTokenInformation(token, TokenUser, buffer.data(), (DWORD)buffer.size(), &need)) {
        if (GetLastError() != ERROR_INSUFFICIENT_BUFFER) return {};
        buffer.resize(need);
        if (!GetTokenInformation(token, TokenUser, buffer.data(), (DWORD)buffer.size(), &need)) return {};
    }
    PSID sid = reinterpret_cast<TOKEN_USER *>(buffer.data())->User.Sid;
    const auto *bytes = static_cast<const unsigned char *>(sid);
    return {bytes, bytes + GetLengthSid(sid)};
}

// A SID as text (S-1-5-21-...), empty for none.
std::wstring SidText(const std::vector<unsigned char> &sid) {
    if (sid.empty() || !IsValidSid((PSID)sid.data())) return {};
    wchar_t *text = nullptr;
    if (!ConvertSidToStringSidW((PSID)sid.data(), &text)) return {};
    std::wstring out = text;
    LocalFree(text);
    return out;
}

bool Locked(DWORD session) {
    WTSINFOEXW *info = nullptr;
    DWORD bytes = 0;
    if (!WTSQuerySessionInformationW(WTS_CURRENT_SERVER_HANDLE, session, WTSSessionInfoEx, reinterpret_cast<LPWSTR *>(&info), &bytes))
        return false;
    const bool locked = bytes >= sizeof(WTSINFOEXW) && info->Level == 1 && info->Data.WTSInfoExLevel1.SessionFlags == WTS_SESSIONSTATE_LOCK;
    WTSFreeMemory(info);
    return locked;
}

// The console session's signed-in person, empty when nobody is.
std::vector<unsigned char> ConsoleUser(DWORD session) {
    HANDLE token = nullptr;
    if (session == 0xFFFFFFFF || !WTSQueryUserToken(session, &token)) return {};
    std::vector<unsigned char> sid = SidOf(token);
    CloseHandle(token);
    return sid;
}

// The client of `pipe`: its image, session and account.
bool ClientOf(HANDLE pipe, std::wstring *image, ULONG *session, std::vector<unsigned char> *sid) {
    ULONG pid = 0;
    if (!GetNamedPipeClientProcessId(pipe, &pid) || !GetNamedPipeClientSessionId(pipe, session)) return false;
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return false;
    wchar_t path[MAX_PATH * 2];
    DWORD length = ARRAYSIZE(path);
    HANDLE token = nullptr;
    const bool ok = QueryFullProcessImageNameW(process, 0, path, &length) && OpenProcessToken(process, TOKEN_QUERY, &token);
    if (ok) {
        *image = path;
        *sid = SidOf(token);
    }
    if (token) CloseHandle(token);
    CloseHandle(process);
    return ok && !sid->empty();
}

HANDLE MakePipe(const wchar_t *name, const wchar_t *sddl) {
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl, SDDL_REVISION_1, &sd, nullptr)) return INVALID_HANDLE_VALUE;
    SECURITY_ATTRIBUTES sa{sizeof(sa), sd, FALSE};
    HANDLE h = CreateNamedPipeW(name, PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
                                PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, 1 << 20, 1 << 20, 0, &sa);
    LocalFree(sd);
    return h;
}

// Waits for a client of `pipe`; false when stopping.
bool Connect(HANDLE pipe, HANDLE stop) {
    OVERLAPPED ov{};
    ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    bool ok = false;
    for (;;) {
        ResetEvent(ov.hEvent);
        BOOL done = ConnectNamedPipe(pipe, &ov);
        DWORD e = done ? ERROR_SUCCESS : GetLastError();
        if (e == ERROR_IO_PENDING) {
            HANDLE both[] = {ov.hEvent, stop};
            if (WaitForMultipleObjects(2, both, FALSE, INFINITE) != WAIT_OBJECT_0) {
                CancelIoEx(pipe, &ov);
                DWORD ignored = 0;
                GetOverlappedResult(pipe, &ov, &ignored, TRUE);
                break;
            }
            DWORD ignored = 0;
            e = GetOverlappedResult(pipe, &ov, &ignored, FALSE) ? ERROR_SUCCESS : GetLastError();
        }
        if (e == ERROR_SUCCESS || e == ERROR_PIPE_CONNECTED) {
            ok = true;
            break;
        }
        DisconnectNamedPipe(pipe);
        if (WaitForSingleObject(stop, 1000) == WAIT_OBJECT_0) break;
    }
    CloseHandle(ov.hEvent);
    return ok;
}

expr::Value FieldOf(const expr::Value &block, const std::wstring &key) {
    const expr::Table *t = block.table();
    if (!t) return {};
    const auto it = t->fields.find(key);
    return it == t->fields.end() ? expr::Value() : it->second;
}

componentdata::Block ToBlock(backend::Block b) { return b == backend::Block::Store ? componentdata::Block::Store : componentdata::Block::Private; }

// The component's secrets filled in, with their values, for its backend's Secret.<id>.
backend::SecretValues SecretsOf(const std::wstring &component) {
    std::wstring why;
    backend::SecretValues secrets = componentdata::FilledSecretValues(component, &why);
    if (!why.empty()) ALOG(L"backends: %s's secrets cannot be read -- its backend goes without them (%s)", component.c_str(), why.c_str());
    return secrets;
}

}  // namespace

bool BackendService::Start(ComponentData *data) {
    data_ = data;
    stop_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    screenPipe_ = MakePipe(backend::kScreenPipe, backend::kScreenPipeSddl);
    agentPipe_ = MakePipe(backend::kAgentPipe, backend::kAgentPipeSddl);
    if (screenPipe_ == INVALID_HANDLE_VALUE || agentPipe_ == INVALID_HANDLE_VALUE) {
        ALOG(L"backends: cannot make the pipes (%lu) -- no component's backend runs", GetLastError());
        Stop();
        return false;
    }
    screenThread_ = std::thread([this] { ServeScreen(); });
    agentThread_ = std::thread([this] { ServeAgent(); });
    worker_ = std::thread([this] { Run(); });
    return true;
}

void BackendService::Stop() {
    if (stop_) SetEvent(stop_);
    for (std::thread *t : {&screenThread_, &agentThread_, &worker_})
        if (t->joinable()) t->join();
    screen_.Stop();
    agent_.Stop();
    for (HANDLE *h : {&screenPipe_, &agentPipe_}) {
        if (*h != INVALID_HANDLE_VALUE) CloseHandle(*h);
        *h = INVALID_HANDLE_VALUE;
    }
    if (stop_) CloseHandle(stop_);
    stop_ = nullptr;
}

void BackendService::Changed(const std::wstring &component, const componentdata::Write &write, const expr::Value &after) {
    std::lock_guard<std::mutex> hold(lock_);
    changes_.emplace_back(component, write, after);
}

void BackendService::SecretsChanged(const std::wstring &component) {
    std::lock_guard<std::mutex> hold(lock_);
    secretChanges_.push_back(component);
}

void BackendService::SendPolicy(const std::wstring &component, const expr::Value &store) {
    if (!networkOn_ || identity_ != Identity::Locked || !agent_.Open()) return;
    // Only to the agent of the person whose lock screen it is, on the connection told what to run.
    {
        std::lock_guard<std::mutex> hold(lock_);
        if (agentSid_ != sid_ || agentToldOn_ != agentConnection_) return;
    }
    skin::Skin s;
    std::wstring why;
    if (!LoadComponent(component, &s, &why) || !s.format2 || s.format2->network.empty()) return;
    Message m;
    m.kind = Kind::Policy;
    m.component = component;
    m.policy = backend::net::MakePolicy(*s.format2, store);
    agent_.Send(m);
}

void BackendService::TakeSecrets(const std::wstring &component) {
    const backend::SecretValues secrets = SecretsOf(component);
    if (startup_) startup_->Secrets(component, secrets);
    if (!agent_.Open() || !agentHas_.count(component)) return;
    // Only to the agent of the person whose lock screen it is, on the connection told what to run.
    {
        std::lock_guard<std::mutex> hold(lock_);
        if (agentSid_ != sid_ || agentToldOn_ != agentConnection_) return;
    }
    Message m;
    m.kind = Kind::Secrets;
    m.component = component;
    m.secrets = secrets;
    agent_.Send(m);
}

channels::CallAnswer BackendService::CallFromOutside(const std::wstring &component, const std::wstring &handler, const std::wstring &text) {
    auto answer = std::make_shared<OutsideAnswer>();
    {
        std::lock_guard<std::mutex> hold(lock_);
        outsideQueue_.push_back({component, handler, text, answer});
    }
    channels::CallAnswer a;
    if (!answer->done || WaitForSingleObject(answer->done, (DWORD)kPassedMs + 3000) != WAIT_OBJECT_0) {
        a.status = channels::CallStatus::Timeout;
        return a;
    }
    std::lock_guard<std::mutex> hold(answer->lock);
    return answer->answer;
}

void BackendService::PassOutside(Outside &call) {
    std::vector<unsigned char> sid;
    const Identity now = Now(&sid, nullptr);
    const bool shown = covered_ && std::any_of(instances_.begin(), instances_.end(), [&](const backend::Instance &i) { return i.component == call.component; });
    if (!shown || now == Identity::None || now != identity_ || (now == Identity::Locked && sid != sid_))
        return call.answer->Set(channels::CallStatus::NotRunning, L"");
    const uint64_t id = ++nextId_;
    if (now == Identity::Startup) {
        if (!startup_) return call.answer->Set(channels::CallStatus::NotRunning, L"");
        outside_[id] = {call.answer, GetTickCount64(), false};
        startup_->Call(id, call.component, call.handler, {expr::Value::String(call.text)}, L"");
        return;
    }
    if (!agentRuns_ || !agent_.Open() || !agentHas_.count(call.component)) return call.answer->Set(channels::CallStatus::NotRunning, L"");
    outside_[id] = {call.answer, GetTickCount64(), true};
    Message c;
    c.kind = Kind::Call;
    c.component = call.component;
    c.id = id;
    c.function = call.handler;
    c.values = {expr::Value::String(call.text)};
    agent_.Send(c);
}

void BackendService::Emitted(const Message &m, bool fromAgent) {
    if (fromAgent && !agentHas_.count(m.component)) return;
    // The agent runs backends only for the locked person: their events are theirs.
    const std::wstring user = fromAgent ? SidText(sid_) : std::wstring();
    std::wstring why = L"namespaces are not running";
    const bool text = m.values.size() == 1 && m.values[0].type() == expr::Value::Type::String;
    if (!text) why = L"an event is text";
    if (!text || !emit_ || !emit_(m.component, m.function, m.values[0].string(), user, &why)) {
        ALOG(L"backends: the event %s of %s was not kept -- %s", m.function.c_str(), m.component.c_str(), why.c_str());
        Log(m.component, L"the event " + m.function + L" was not kept: " + why, !fromAgent);
    }
}

void BackendService::ServeScreen() {
    while (Connect(screenPipe_, stop_)) {
        std::wstring image;
        ULONG session = 0;
        std::vector<unsigned char> sid;
        // Only this installation's overlay, as SYSTEM, on the console's session.
        const bool trusted = ClientOf(screenPipe_, &image, &session, &sid) && _wcsicmp(image.c_str(), (paths::ModuleDir() + L"overlay.exe").c_str()) == 0 &&
                             IsWellKnownSid((PSID)sid.data(), WinLocalSystemSid) && session == WTSGetActiveConsoleSessionId();
        if (!trusted) {
            ALOG(L"backends: a connection that is not the lock screen was refused");
            DisconnectNamedPipe(screenPipe_);
            continue;
        }
        {
            std::lock_guard<std::mutex> hold(lock_);
            ++screenConnection_;
        }
        screen_.Start(screenPipe_);
        while (screen_.Open() && WaitForSingleObject(stop_, 100) == WAIT_TIMEOUT) {
        }
        screen_.Stop();
        DisconnectNamedPipe(screenPipe_);
    }
}

void BackendService::ServeAgent() {
    while (Connect(agentPipe_, stop_)) {
        std::wstring image;
        ULONG session = 0;
        std::vector<unsigned char> sid;
        // Only this installation's agent, run by the person signed in at the console, in their session.
        const DWORD console = WTSGetActiveConsoleSessionId();
        const bool trusted = ClientOf(agentPipe_, &image, &session, &sid) &&
                             _wcsicmp(image.c_str(), (paths::ModuleDir() + L"animelogon.exe").c_str()) == 0 && session == console &&
                             sid == ConsoleUser(console);
        if (!trusted) {
            ALOG(L"backends: a connection that is not the console's agent was refused");
            DisconnectNamedPipe(agentPipe_);
            continue;
        }
        {
            std::lock_guard<std::mutex> hold(lock_);
            ++agentConnection_;
            agentSid_ = sid;
        }
        agent_.Start(agentPipe_);
        ALOG(L"backends: the agent in session %lu is connected", session);
        // Until it goes, or the console is somebody else's.
        while (agent_.Open() && WaitForSingleObject(stop_, 250) == WAIT_TIMEOUT)
            if (ConsoleUser(WTSGetActiveConsoleSessionId()) != sid) break;
        agent_.Stop();
        DisconnectNamedPipe(agentPipe_);
        ALOG(L"backends: the agent's link ended");
    }
}

BackendService::Identity BackendService::Now(std::vector<unsigned char> *sid, DWORD *session) const {
    const DWORD console = WTSGetActiveConsoleSessionId();
    if (session) *session = console;
    if (console == 0xFFFFFFFF) return Identity::None;
    *sid = ConsoleUser(console);
    if (sid->empty()) return Identity::Startup;
    // Signed in and not locked is the person's own desktop: no backend starts there.
    return Locked(console) ? Identity::Locked : Identity::None;
}

void BackendService::Log(const std::wstring &component, const std::wstring &line, bool startup) {
    if (!startup) return;
    const std::wstring dir = paths::LogDir() + L"\\backends";
    if (paths::CreateDirectories(dir)) backend::AppendLog(dir + L"\\" + component + L".log", line);
}

std::wstring BackendService::HashOf(const std::wstring &component) const {
    const std::wstring path = ComponentAlcPath(component);
    std::vector<uint8_t> bytes;
    std::wstring why;
    if (!secure::IsTrusted(path, &why) || !secure::ReadFileBytes(path, &bytes, alc::kMaxBytes)) return {};
    // As the backend reads it, the files it imports in place: a change to one of them is a change too.
    alc::Component c;
    std::string text;
    if (!alc::Parse(std::string_view((const char *)bytes.data(), bytes.size()), &c, &why, alc::ImportsFrom(ComponentDir(component), true), &text))
        text.assign(bytes.begin(), bytes.end());
    return Sha256Of(text.data(), text.size()).substr(0, 16);
}

bool BackendService::Disabled(const std::wstring &component) { return health_->Disabled(component, HashOf(component)); }

void BackendService::Strike(const std::wstring &component, const std::wstring &why, bool startup) {
    const int strikes = health_->Strike(component, HashOf(component));
    ALOG(L"backends: %s -- %s (%d in a row)", component.c_str(), why.c_str(), strikes);
    Log(component, backend::FailureLine(L"backend", strikes, why), startup);
    if (strikes < backend::Health::kStrikes) return;
    ALOG(L"backends: %s is not started again after three crashes or timeouts in a row, until the component changes", component.c_str());
    Log(component, L"backend not started again after three crashes or timeouts in a row, until the component changes", startup);
    if (startup_) startup_->StopOne(component);
    if (agent_.Open()) {
        Message m;
        m.kind = Kind::StopAll;
        m.component = component;
        agent_.Send(m);
    }
    Ready(component, false);
}

void BackendService::Clean(const std::wstring &component) { health_->Clean(component); }

void BackendService::Ready(const std::wstring &component, bool ready) {
    if (!covered_) return;
    const auto it = ready_.find(component);
    if (it != ready_.end() && it->second == ready) return;
    ready_[component] = ready;
    Message m;
    m.kind = Kind::Ready;
    m.component = component;
    m.ok = ready;
    screen_.Send(m);
}

void BackendService::Signal(const Message &m) {
    // To the lock screen, for the component's frontend scripts: its name, its value, which placement.
    if (!covered_ || !screen_.Open() || !expr::IsName(m.function) || m.values.size() != 1) return;
    Message s;
    s.kind = Kind::Signal;
    s.component = m.component;
    s.function = m.function;
    s.values = m.values;
    s.caller = m.caller;
    s.text = m.text;
    screen_.Send(s);
}

void BackendService::Reply(const Message &m) {
    // A program's call: its answer, text alone; a backend that could not take it, as not running.
    if (const auto o = outside_.find(m.id); o != outside_.end()) {
        const std::shared_ptr<OutsideAnswer> answer = o->second.answer;
        outside_.erase(o);
        const expr::Value said = m.values.empty() ? expr::Value() : m.values[0];
        if (m.ok && (said.nil() || said.type() == expr::Value::Type::String)) answer->Set(channels::CallStatus::Answered, said.nil() ? L"" : said.string());
        else if (m.ok) answer->Set(channels::CallStatus::Failed, L"the handler answered something that is not text");
        else if (m.text == L"unavailable") answer->Set(channels::CallStatus::NotRunning, L"");
        else if (m.text == L"timeout") answer->Set(channels::CallStatus::Timeout, L"");
        else answer->Set(channels::CallStatus::Failed, m.text);
        return;
    }
    const auto it = passed_.find(m.id);
    if (it == passed_.end()) return;
    const Passed p = it->second;
    passed_.erase(it);
    unsigned connection = 0;
    {
        std::lock_guard<std::mutex> hold(lock_);
        connection = screenConnection_;
    }
    if (p.connection != connection || !screen_.Open()) return;
    Message r;
    r.kind = Kind::Reply;
    r.component = p.component;
    r.id = p.id;
    r.ok = m.ok;
    r.values = m.values;
    r.text = m.text;
    screen_.Send(r);
}

void BackendService::Write(const Message &m, bool fromAgent) {
    if (fromAgent && !agentHas_.count(m.component)) return;
    componentdata::Write w;
    w.source = componentdata::Source::Backend;
    w.block = ToBlock(m.block);
    for (const backend::Change &c : m.changes) w.changes.push_back({c.key, c.remove, c.value});
    expr::Value after;
    std::wstring why;
    if (!data_ || !data_->Write(m.component, w, &after, &why)) {
        ALOG(L"backends: %s wrote %zu key(s) of its %s that were not kept -- %s", m.component.c_str(), m.changes.size(),
             m.block == backend::Block::Store ? L"store" : L"private block", why.c_str());
        Message r;
        r.kind = Kind::Refused;
        r.component = m.component;
        r.block = m.block;
        r.text = why;
        componentdata::ReadBlock(m.block == backend::Block::Store ? componentdata::StorePath(m.component) : componentdata::PrivatePath(m.component),
                                 &r.whole);
        if (fromAgent) agent_.Send(r);
        else if (startup_) startup_->Refused(m.component, m.block, r.whole, why);
        return;
    }
    // Pictures neither block names any more go, once they are old enough not to be waiting for a
    // write that names them.
    {
        expr::Value store, priv;
        componentdata::ReadBlock(componentdata::StorePath(m.component), &store);
        componentdata::ReadBlock(componentdata::PrivatePath(m.component), &priv);
        componentdata::CollectPictures(m.component, store, priv);
    }
    // The lock screen has it before any answer that follows: the same pipe, in order.
    if (m.block == backend::Block::Store && covered_) {
        Message s;
        s.kind = Kind::Store;
        s.component = m.component;
        s.whole = after;
        screen_.Send(s);
    }
    // A backend of the other identity, still running for a while, keeps up quietly. The agent hears
    // only of the components it runs: the others' private blocks are not the person's to read.
    if (fromAgent && startup_) startup_->Changed(m.component, m.block, m.changes, backend::Source::Backend);
    if (!fromAgent && agent_.Open() && agentHas_.count(m.component)) {
        Message c;
        c.kind = Kind::Changed;
        c.component = m.component;
        c.block = m.block;
        c.changes = m.changes;
        c.from = backend::Source::Backend;
        agent_.Send(c);
    }
}

void BackendService::ScreenWrite(const Message &m) {
    // A frontend script's write, from the lock screen while it is up: into the store alone, checked as
    // every write is (componentdata::Apply, Source::Screen). The screen has the store back either way,
    // so that what the script set and the service did not keep goes back to what is kept.
    if (!covered_ || m.block != backend::Block::Store || !IsComponentId(m.component)) return;
    componentdata::Write w;
    w.source = componentdata::Source::Screen;
    w.block = componentdata::Block::Store;
    for (const backend::Change &c : m.changes) w.changes.push_back({c.key, c.remove, c.value});
    expr::Value after;
    std::wstring why;
    const bool kept = data_ && data_->Write(m.component, w, &after, &why);
    if (!kept) {
        ALOG(L"backends: %s's frontend wrote %zu key(s) that were not kept -- %s", m.component.c_str(), m.changes.size(), why.c_str());
        componentdata::ReadBlock(componentdata::StorePath(m.component), &after);
    }
    Message s;
    s.kind = Kind::Store;
    s.component = m.component;
    s.whole = after;
    screen_.Send(s);
    if (!kept) return;
    // Its backends, running for either identity, hear of it as written on the screen.
    if (startup_) startup_->Changed(m.component, backend::Block::Store, m.changes, backend::Source::Screen);
    if (agent_.Open() && agentHas_.count(m.component)) {
        Message c;
        c.kind = Kind::Changed;
        c.component = m.component;
        c.block = backend::Block::Store;
        c.changes = m.changes;
        c.from = backend::Source::Screen;
        agent_.Send(c);
    }
}

void BackendService::Picture(const Message &m, bool fromAgent) {
    if (fromAgent && !agentHas_.count(m.component)) return;
    // Pixels alone, read with our own strict reader before they are kept (componentdata.h).
    uint64_t id = 0;
    std::wstring why;
    const bool named = m.text.size() == 16 && m.text.find_first_not_of(L"0123456789abcdef") == std::wstring::npos;
    if (named) id = _wcstoui64(m.text.c_str(), nullptr, 16);
    if (!named || !componentdata::KeepPicture(m.component, m.bytes, id, true, &why)) {
        if (why.empty()) why = L"it is not named by its id";
        ALOG(L"backends: a picture %s made was not kept -- %s", m.component.c_str(), why.c_str());
        Log(m.component, L"a picture was not kept: " + why, !fromAgent);
    }
}

void BackendService::TakeStartup(const Message &m) {
    switch (m.kind) {
        case Kind::Picture: Picture(m, false); break;
        case Kind::Write: Write(m, false); break;
        case Kind::Reply: Reply(m); break;
        case Kind::Ready:
            if (identity_ == Identity::Startup) Ready(m.component, m.ok);
            break;
        case Kind::Strike: Strike(m.component, m.text, true); break;
        case Kind::Clean: Clean(m.component); break;
        case Kind::Signal: Signal(m); break;
        case Kind::Log:
            if (m.ok) ALOG(L"backends: %s on the start-up screen: %s", m.component.c_str(), m.text.c_str());
            Log(m.component, m.text, true);
            break;
        case Kind::Emit: Emitted(m, false); break;
        default: break;
    }
}

void BackendService::TakeAgent(Message &m) {
    switch (m.kind) {
        case Kind::Picture: Picture(m, true); break;
        case Kind::Write: Write(m, true); break;
        case Kind::Reply: Reply(m); break;
        case Kind::Ready:
            if (identity_ == Identity::Locked && agentHas_.count(m.component)) Ready(m.component, m.ok);
            break;
        case Kind::Strike:
            if (agentHas_.count(m.component)) Strike(m.component, m.text, false);
            break;
        case Kind::Clean:
            if (agentHas_.count(m.component)) Clean(m.component);
            break;
        case Kind::Signal:
            if (identity_ == Identity::Locked && agentHas_.count(m.component)) Signal(m);
            break;
        case Kind::Emit: Emitted(m, true); break;
        default: break;
    }
}

void BackendService::TakeScreen(Message &m) {
    unsigned connection = 0;
    {
        std::lock_guard<std::mutex> hold(lock_);
        connection = screenConnection_;
    }
    if (m.kind == Kind::Cover) {
        covered_ = true;
        coveredBy_ = connection;
        instances_.clear();
        std::set<std::wstring> components;
        for (backend::Instance &i : m.instances) {
            if (!IsComponentId(i.component) || Disabled(i.component)) continue;
            components.insert(i.component);
            instances_.push_back(std::move(i));
        }
        dirty_ = true;
        ALOG(L"backends: the screen shows %zu placement(s) of %zu component(s) with a backend", instances_.size(), components.size());
        return;
    }
    if (m.kind == Kind::Write) return ScreenWrite(m);
    if (m.kind != Kind::Call) return;
    auto refuse = [&](const wchar_t *why) {
        Message r;
        r.kind = Kind::Reply;
        r.component = m.component;
        r.id = m.id;
        r.ok = false;
        r.text = L"unavailable";
        screen_.Send(r);
        ALOG(L"backends: a call of %s.%s was not passed on -- %s", m.component.c_str(), m.function.c_str(), why);
    };
    std::vector<unsigned char> sid;
    const Identity now = Now(&sid, nullptr);
    if (!covered_ || coveredBy_ != connection) return refuse(L"the screen has not said what it shows");
    if (now == Identity::None || now != identity_ || (now == Identity::Locked && sid != sid_))
        return refuse(L"the screen is no longer the one the backends run for");
    if (std::none_of(instances_.begin(), instances_.end(), [&](const backend::Instance &i) { return i.component == m.component; }))
        return refuse(L"no backend of that component runs on this screen");
    const uint64_t id = ++nextId_;
    passed_[id] = {connection, m.id, m.component, GetTickCount64(), now == Identity::Locked};
    if (now == Identity::Startup) {
        if (startup_) startup_->Call(id, m.component, m.function, m.values, m.caller);
        return;
    }
    if (!agentRuns_ || !agent_.Open()) {
        passed_.erase(id);
        return refuse(L"the person's agent is not connected");
    }
    Message c;
    c.kind = Kind::Call;
    c.component = m.component;
    c.id = id;
    c.function = m.function;
    c.caller = m.caller;
    c.values = std::move(m.values);
    agent_.Send(c);
}

std::vector<backend::Run> BackendService::Runs() const {
    std::vector<backend::Run> runs;
    // What the scripts read as Locale: the lock screen's language, the clock's, as the overlay gives
    // it to the frontend scripts.
    expr::Value locale, clock;
    if (!instances_.empty()) {
        const Settings settings = LoadSettings(false);
        const RegionalFormat format = FormatFor(clocktext::UserFormat(), settings.clock.locale);
        locale = alc::LocaleValue(alc::LocaleOf(format, settings.clock), nullptr);
        clock = zones::ClockValue(format, settings.clock);
    }
    for (const backend::Instance &i : instances_) {
        auto it = std::find_if(runs.begin(), runs.end(), [&](const backend::Run &r) { return r.component == i.component; });
        if (it == runs.end()) {
            backend::Run r;
            r.component = i.component;
            r.directory = ComponentDir(i.component);
            std::wstring why;
            if (!componentdata::ReadBlock(componentdata::StorePath(i.component), &r.store, &why))
                ALOG(L"backends: %s's store cannot be read -- it starts empty (%s)", i.component.c_str(), why.c_str());
            componentdata::ReadBlock(componentdata::PrivatePath(i.component), &r.priv, &why);
            r.secrets = SecretsOf(i.component);
            r.locale = locale;
            r.clock = clock;
            runs.push_back(std::move(r));
            it = runs.end() - 1;
        }
        it->instances.push_back(i);
    }
    return runs;
}

void BackendService::SendRuns() {
    agentHas_.clear();
    Message cover;
    cover.kind = Kind::Cover;
    cover.locked = true;
    // Components may use the network on this lock screen while the setting says so.
    networkOn_ = LoadSettings(false).componentNetwork;
    {
        // The connection told what runs: what follows goes to it alone.
        std::lock_guard<std::mutex> hold(lock_);
        agentToldOn_ = agentConnection_;
    }
    for (backend::Run &r : Runs()) {
        Message m;
        m.kind = Kind::Run;
        m.component = r.component;
        m.secrets = r.secrets;
        m.locale = r.locale;
        m.clock = r.clock;
        m.network = networkOn_;
        // Its list reaches the agent before its backend can ask for anything.
        SendPolicy(r.component, r.store);
        m.store = std::move(r.store);
        m.priv = std::move(r.priv);
        m.instances = r.instances;
        agent_.Send(m);
        agentHas_.insert(r.component);
        cover.instances.insert(cover.instances.end(), r.instances.begin(), r.instances.end());
    }
    agent_.Send(cover);
    agentRuns_ = true;
}

void BackendService::Begin() {
    std::vector<unsigned char> sid;
    const Identity now = Now(&sid, nullptr);
    if (now == Identity::None) return;  // the desktop, or a moment before the lock is known: wait
    if (now != identity_ || (now == Identity::Locked && sid != sid_)) {
        // Another identity's screen: the backends of the one before end (each gets its on_stop).
        if (identity_ == Identity::Startup && startup_) startup_->StopAll();
        if (identity_ == Identity::Locked && agent_.Open()) {
            Message m;
            m.kind = Kind::StopAll;
            agent_.Send(m);
        }
        for (auto &[component, ready] : ready_)
            if (ready) Ready(component, false);
        ALOG(L"backends: the screen is %s now", now == Identity::Startup ? L"the start-up screen" : L"a locked person's lock screen");
        identity_ = now;
        sid_ = sid;
        agentRuns_ = false;
        agentHas_.clear();
        dirty_ = true;
    }
    unsigned agentConnection = 0;
    std::vector<unsigned char> agentSid;
    {
        std::lock_guard<std::mutex> hold(lock_);
        agentConnection = agentConnection_;
        agentSid = agentSid_;
    }
    if (now == Identity::Locked && agentRuns_ && (agentToldOn_ != agentConnection || !agent_.Open())) {
        // The agent went away with what it ran: whatever it was asked is not coming back.
        agentRuns_ = false;
        for (auto it = passed_.begin(); it != passed_.end();) {
            if (!it->second.agent) {
                ++it;
                continue;
            }
            Message r;
            r.id = it->first;
            r.ok = false;
            r.text = L"unavailable";
            ++it;
            Reply(r);
        }
        for (auto it = outside_.begin(); it != outside_.end();) {
            if (!it->second.agent) {
                ++it;
                continue;
            }
            it->second.answer->Set(channels::CallStatus::NotRunning, L"");
            it = outside_.erase(it);
        }
        for (auto &[component, ready] : ready_)
            if (ready) Ready(component, false);
        dirty_ = true;
    }
    if (!dirty_) return;
    if (now == Identity::Startup) {
        if (!startup_) {
            backend::Manager::Options o;
            o.locked = false;
            startup_ = std::make_unique<backend::Manager>(o, [this](const Message &m) { TakeStartup(m); });
        }
        startup_->Cover(Runs());
        dirty_ = false;
    } else if (agent_.Open() && agentSid == sid_) {
        SendRuns();
        dirty_ = false;
    }
}

void BackendService::Run() {
    health_ = std::make_unique<backend::Health>(HealthPath(), true);
    health_->Load();
    while (WaitForSingleObject(stop_, 0) != WAIT_OBJECT_0) {
        HANDLE waits[] = {stop_, screen_.Arrived(), agent_.Arrived()};
        if (WaitForMultipleObjects(3, waits, FALSE, kTickMs) == WAIT_OBJECT_0) break;
        unsigned connection = 0;
        std::deque<std::tuple<std::wstring, componentdata::Write, expr::Value>> changes;
        std::deque<std::wstring> secretChanges;
        std::deque<Outside> outside;
        {
            std::lock_guard<std::mutex> hold(lock_);
            connection = screenConnection_;
            changes.swap(changes_);
            secretChanges.swap(secretChanges_);
            outside.swap(outsideQueue_);
        }
        for (const std::wstring &component : secretChanges) TakeSecrets(component);
        // The screen went away: its backends linger, for a screen that comes back soon.
        if (covered_ && (coveredBy_ != connection || !screen_.Open())) {
            covered_ = false;
            ready_.clear();
            passed_.clear();
            if (startup_) startup_->Uncover();
            if (agent_.Open()) {
                Message m;
                m.kind = Kind::Uncover;
                agent_.Send(m);
            }
            ALOG(L"backends: the screen went away -- its backends end in a minute unless it comes back");
        }
        for (Message &m : screen_.Take()) TakeScreen(m);
        for (Message &m : agent_.Take()) TakeAgent(m);
        // What the Feed page wrote, for the backends running and the screen.
        for (auto &[component, write, after] : changes) {
            std::vector<backend::Change> list;
            for (const componentdata::Change &c : write.changes)
                list.push_back({c.key, c.remove, c.remove ? expr::Value() : FieldOf(after, c.key)});
            const backend::Source from = backend::Source::Feed;
            const backend::Block block = write.block == componentdata::Block::Store ? backend::Block::Store : backend::Block::Private;
            if (startup_) startup_->Changed(component, block, list, from);
            // A Feed address the component declares may have changed.
            if (agentHas_.count(component) && block == backend::Block::Store) SendPolicy(component, after);
            if (agent_.Open() && agentHas_.count(component)) {
                Message m;
                m.kind = Kind::Changed;
                m.component = component;
                m.block = block;
                m.from = from;
                m.changes = std::move(list);
                agent_.Send(m);
            }
        }
        // Programs' calls, after the screen's word on what it shows and the store changes before them.
        for (Outside &call : outside) PassOutside(call);
        if (covered_) Begin();
        if (startup_) startup_->Tick();
        // Calls whose answer never came: the lock screen, or the program, hears so instead of waiting
        // for ever.
        const ULONGLONG now = GetTickCount64();
        for (auto it = outside_.begin(); it != outside_.end();) {
            if (now - it->second.since < kPassedMs) {
                ++it;
                continue;
            }
            it->second.answer->Set(channels::CallStatus::Timeout, L"");
            it = outside_.erase(it);
        }
        for (auto it = passed_.begin(); it != passed_.end();) {
            if (now - it->second.since < kPassedMs) {
                ++it;
                continue;
            }
            Message r;
            r.id = it->first;
            r.ok = false;
            r.text = L"timeout";
            ++it;
            Reply(r);
        }
    }
    // Stopping: whoever still waits hears the backend is not running.
    for (auto &[id, o] : outside_) o.answer->Set(channels::CallStatus::NotRunning, L"");
    outside_.clear();
    startup_.reset();
}
