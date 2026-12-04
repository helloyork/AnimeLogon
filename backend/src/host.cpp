#include "animelogon/backendhost.h"

#include <algorithm>

#include "animelogon/alcplaces.h"
#include "animelogon/alctext.h"
#include "animelogon/components.h"
#include "animelogon/log.h"
#include "animelogon/paths.h"
#include "animelogon/secure.h"
#include "animelogon/sha256.h"
#include "animelogon/text.h"

namespace animelogon::backend {
namespace {

// What a backend may have waiting to be written to it before it counts as not reading, and what it
// may have sent that has not been taken yet.
constexpr size_t kMaxQueued = 64ull * 1024 * 1024;
constexpr size_t kMaxInbox = 4096;
// Writes a second past which a backend is ended: a script writes at the end of each of its runs, and
// its runs are calls, timers of a second or more and changes, so a busy one stays far below this.
constexpr int kMaxWritesPerSecond = 50;
// Signals a second passed on to the lock screen; past it they are let go (the script itself sends
// fewer: backendruntime.h's kMaxSignalsPerSecond).
constexpr int kMaxSignalsPerSecond = 25;
// Pictures a second past which a backend is ended (a script makes at most 24 in one run).
constexpr int kMaxPicturesPerSecond = 50;

double SteadySeconds() { return (double)GetTickCount64() / 1000.0; }

bool Fail(std::wstring *why, const std::wstring &w) {
    if (why) *why = w;
    return false;
}

}  // namespace

// --- the script -------------------------------------------------------------------------------

namespace {

// The backend of the component.alc `bytes`, the files it imports read with `imports`, and the lib
// modules in `directory` (none when it is empty), each an administrator's file when `trusted`.
bool ScriptOf(std::string_view bytes, const alc::Imports &imports, const std::wstring &directory, bool trusted, Script *out,
              std::wstring *why) {
    Script s;
    std::wstring error;
    if (!alc::Parse(bytes, &s.component, &error, imports, &s.alc)) return Fail(why, L"component.alc: " + error);
    if (!alc::HasBackend(s.component)) return Fail(why, L"the component has no backend");
    if (s.component.backend) {
        s.source = ToUtf8(s.component.backend->source);
        s.line = s.component.backend->line;
        s.file = s.component.backend->file;
    }
    // The backend reads it again in the sandbox, as read here with the files it imports in place: its
    // sources, and which store keys are the Feed's.
    s.hash = Sha256Of(s.alc.data(), s.alc.size()).substr(0, 16);
    size_t total = s.source.size();
    WIN32_FIND_DATAW found{};
    HANDLE find = directory.empty() ? INVALID_HANDLE_VALUE : FindFirstFileW((directory + L"\\lib\\*.lua").c_str(), &found);
    if (find != INVALID_HANDLE_VALUE) {
        do {
            if (found.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) continue;
            const std::wstring file = found.cFileName;
            const std::string name = ToUtf8(file.substr(0, file.size() - 4));
            if (file.size() < 5 || luaenv::ModulePath(name) != "lib/" + ToUtf8(file)) continue;
            const std::wstring path = directory + L"\\lib\\" + file;
            std::vector<uint8_t> text;
            if (trusted && !secure::IsTrusted(path, why)) {
                FindClose(find);
                return false;
            }
            if (s.modules.size() >= kMaxModules || !secure::ReadFileBytes(path, &text, kMaxModuleBytes) ||
                (total += text.size()) > kMaxScriptBytes) {
                FindClose(find);
                return Fail(why, L"lib\\" + file + L" cannot be read, or the modules are too many or too large");
            }
            s.modules[name].assign(text.begin(), text.end());
        } while (FindNextFileW(find, &found));
        FindClose(find);
    }
    *out = std::move(s);
    return true;
}

}  // namespace

bool LoadScript(const std::wstring &directory, bool trusted, Script *out, std::wstring *why) {
    const std::wstring alcPath = directory + L"\\component.alc";
    if (trusted && !secure::IsTrusted(alcPath, why)) return false;
    std::vector<uint8_t> bytes;
    if (!secure::ReadFileBytes(alcPath, &bytes, alc::kMaxBytes)) return Fail(why, L"component.alc cannot be read");
    return ScriptOf(std::string_view((const char *)bytes.data(), bytes.size()), alc::ImportsFrom(directory, trusted), directory, trusted, out, why);
}

bool LoadScript(const Run &run, bool trusted, Script *out, std::wstring *why) {
    std::string source;
    if (!BuiltInSource(run.component, &source)) return LoadScript(run.directory, trusted, out, why);
    // Built into the program: nothing to import, no lib folder.
    return ScriptOf(source, {}, L"", trusted, out, why);
}

void AppendLog(const std::wstring &file, const std::wstring &line, size_t cap) {
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (GetFileAttributesExW(file.c_str(), GetFileExInfoStandard, &data) && (((uint64_t)data.nFileSizeHigh << 32) | data.nFileSizeLow) > cap)
        MoveFileExW(file.c_str(), (file + L".old").c_str(), MOVEFILE_REPLACE_EXISTING);
    SYSTEMTIME t{};
    GetLocalTime(&t);
    const std::string text = ToUtf8(Format(L"%04u-%02u-%02u %02u:%02u:%02u.%03u  ", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond,
                                           t.wMilliseconds) + line + L"\r\n");
    HANDLE h = CreateFileW(file.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD wrote = 0;
    WriteFile(h, text.data(), (DWORD)text.size(), &wrote, nullptr);
    CloseHandle(h);
}

LogPace::Verdict LogPace::Next(double now) {
    if (now - since_ >= 1.0) {
        since_ = now;
        lines_ = 0;
    }
    ++lines_;
    if (lines_ <= kLinesPerSecond) return Verdict::Write;
    return lines_ == kLinesPerSecond + 1 ? Verdict::Say : Verdict::Drop;
}

void LogPace::Cut(std::wstring *line) {
    if (line->size() <= kMaxLine) return;
    size_t keep = kMaxLine;
    if ((*line)[keep - 1] >= 0xD800 && (*line)[keep - 1] <= 0xDBFF) --keep;  // half a pair is not kept
    line->resize(keep);
}

expr::Value SettingsOf(const alc::Component &component, const std::map<std::wstring, std::wstring> &values, std::wstring_view language) {
    // The very table the markup's Settings is (alcrender.cpp, Roots): groups as tables, defaults that
    // follow another setting followed, places named.
    return alc::NamedPlaces(component, alc::SettingsTable(component, values), language);
}

// --- how a component's backend has fared --------------------------------------------------------

void Health::Load() {
    entries_.clear();
    std::vector<uint8_t> bytes;
    std::wstring why;
    if ((trusted_ && !secure::IsTrusted(file_, &why)) || !secure::ReadFileBytes(file_, &bytes, 64 * 1024)) return;
    saved_ = FromUtf8(std::string_view((const char *)bytes.data(), bytes.size()));
    size_t start = 0;
    while (start < saved_.size()) {
        const size_t end = std::min(saved_.find(L'\n', start), saved_.size());
        const std::wstring line = saved_.substr(start, end - start);
        const size_t eq = line.find(L'='), comma = line.find(L',');
        long long n = 0;
        if (eq != std::wstring::npos && comma != std::wstring::npos && comma > eq &&
            ParseInt(std::wstring_view(line).substr(eq + 1, comma - eq - 1), &n) && n > 0 && n <= kStrikes)
            entries_[line.substr(0, eq)] = {(int)n, line.substr(comma + 1)};
        start = end + 1;
    }
}

void Health::Save() {
    std::wstring text;
    for (const auto &[component, e] : entries_)
        if (e.strikes > 0) text += component + L"=" + std::to_wstring(e.strikes) + L"," + e.hash + L"\n";
    if (text == saved_) return;
    const std::string bytes = ToUtf8(text);
    bool ok = false;
    if (text.empty()) {
        ok = DeleteFileW(file_.c_str()) || GetLastError() == ERROR_FILE_NOT_FOUND;
    } else if (trusted_) {
        ok = secure::WriteBytes(file_, bytes.data(), bytes.size()) == ERROR_SUCCESS;
    } else {
        HANDLE h = CreateFileW(file_.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        DWORD wrote = 0;
        ok = h != INVALID_HANDLE_VALUE && WriteFile(h, bytes.data(), (DWORD)bytes.size(), &wrote, nullptr) && wrote == bytes.size();
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    }
    if (ok) saved_ = text;
}

int Health::Strike(const std::wstring &component, const std::wstring &hash) {
    Entry &e = entries_[component];
    if (e.hash != hash) e = {0, hash};
    e.strikes = std::min(kStrikes, e.strikes + 1);
    Save();
    return e.strikes;
}

void Health::Clean(const std::wstring &component) {
    if (!entries_.erase(component)) return;
    Save();
}

bool Health::Disabled(const std::wstring &component, const std::wstring &hash) {
    const auto it = entries_.find(component);
    if (it == entries_.end()) return false;
    if (it->second.hash != hash) {
        // The component changed since it last failed: it starts afresh.
        entries_.erase(it);
        Save();
        return false;
    }
    return it->second.strikes >= kStrikes;
}

int Health::Strikes(const std::wstring &component, std::wstring *hash) const {
    const auto it = entries_.find(component);
    if (hash) *hash = it == entries_.end() ? std::wstring() : it->second.hash;
    return it == entries_.end() ? 0 : it->second.strikes;
}

std::wstring FailureLine(const std::wstring &side, int inRow, const std::wstring &why) {
    return side + L" failure" + (inRow > 0 ? Format(L" (%d in a row)", inRow) : std::wstring()) + L": " + why;
}

bool ReadFailureLine(std::wstring_view line, LoggedFailure *out) {
    // "2026-11-30 10:12:03.456  " as AppendLog writes it, digit for digit.
    constexpr std::wstring_view kShape = L"0000-00-00 00:00:00.000  ";
    if (line.size() < kShape.size()) return false;
    for (size_t i = 0; i < kShape.size(); ++i) {
        const wchar_t c = line[i];
        if (kShape[i] == L'0' ? (c < L'0' || c > L'9') : c != kShape[i]) return false;
    }
    std::wstring_view rest = line.substr(kShape.size());
    LoggedFailure f;
    for (const wchar_t *side : {L"backend", L"frontend"}) {
        const std::wstring prefix = std::wstring(side) + L" failure";
        if (rest.substr(0, prefix.size()) == prefix) {
            f.side = side;
            rest.remove_prefix(prefix.size());
            break;
        }
    }
    if (f.side.empty()) return false;
    if (rest.substr(0, 2) == L" (") {
        const size_t close = rest.find(L" in a row)");
        long long n = 0;
        if (close == std::wstring_view::npos || !ParseInt(rest.substr(2, close - 2), &n) || n < 1 || n > 1000) return false;
        f.inRow = (int)n;
        rest.remove_prefix(close + 10);
    }
    if (rest.substr(0, 2) != L": ") return false;
    rest.remove_prefix(2);
    while (!rest.empty() && (rest.back() == L'\r' || rest.back() == L'\n')) rest.remove_suffix(1);
    f.when = std::wstring(line.substr(0, 23));
    f.why = std::wstring(rest);
    if (out) *out = std::move(f);
    return true;
}

// --- one backend process ----------------------------------------------------------------------

Host::~Host() { End(0); }

bool Host::Start(const std::wstring &program, const Message &start, const Limits &limits, std::wstring *why) {
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE childRead = nullptr, childWrite = nullptr;
    if (!CreatePipe(&childRead, &write_, &sa, 64 * 1024) || !CreatePipe(&read_, &childWrite, &sa, 64 * 1024)) {
        if (childRead) CloseHandle(childRead);
        if (childWrite) CloseHandle(childWrite);
        return Fail(why, Format(L"the backend's pipes could not be made (%lu)", GetLastError()));
    }
    // Only the child's ends go to the child.
    SetHandleInformation(read_, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(write_, HANDLE_FLAG_INHERIT, 0);
    sandbox::Options o;
    o.program = program;
    o.arguments = std::to_wstring(reinterpret_cast<uintptr_t>(childRead)) + L" " + std::to_wstring(reinterpret_cast<uintptr_t>(childWrite));
    o.inherit = {childRead, childWrite};
    o.memory = limits.job;
    o.cpuPercent = limits.cpuPercent;
    o.profile = L"AnimeLogon.Backend";
    o.displayName = L"AnimeLogon Backend";
    o.description = L"A component's isolated backend";
    o.stationPrefix = L"AnimeLogonBackend";
    o.desktopPrefix = L"Backend";
    o.priorityClass = BELOW_NORMAL_PRIORITY_CLASS;
    const bool started = process_.Start(o, why);
    // Ours closed, so the pipes break when the child ends.
    CloseHandle(childRead);
    CloseHandle(childWrite);
    if (!started) return false;
    reader_ = std::thread([this] { Read(); });
    writer_ = std::thread([this] { Write(); });
    Message first = start;
    first.memory = limits.memory;
    first.instructions = limits.instructions;
    Send(first);
    return true;
}

void Host::Send(const Message &message) {
    std::string payload = Encode(message);
    std::lock_guard<std::mutex> hold(lock_);
    if (stopping_ || broken_) return;
    if (payload.size() > kMaxMessage || queued_ + payload.size() > kMaxQueued) {
        // It is not reading, or what it is sent is too large: it ends.
        broken_ = true;
        TerminateProcess(process_.process(), 0);
        return;
    }
    queued_ += payload.size();
    outbox_.push_back(std::move(payload));
    wake_.notify_one();
}

std::vector<Message> Host::Take() {
    std::lock_guard<std::mutex> hold(lock_);
    std::vector<Message> out(std::make_move_iterator(inbox_.begin()), std::make_move_iterator(inbox_.end()));
    inbox_.clear();
    return out;
}

bool Host::Broken() const {
    std::lock_guard<std::mutex> hold(lock_);
    return broken_;
}

void Host::Read() {
    std::string payload;
    while (ReadFrame(read_, &payload, kMaxFromHost)) {
        Message m;
        std::wstring why;
        if (!Decode(payload, &m, &why) ||
            (m.kind != Kind::Ready && m.kind != Kind::Failed && m.kind != Kind::Write && m.kind != Kind::Reply && m.kind != Kind::Log &&
             m.kind != Kind::Timeout && m.kind != Kind::Emit && m.kind != Kind::Stopped && m.kind != Kind::Signal && m.kind != Kind::Fetch &&
             m.kind != Kind::WsOpen && m.kind != Kind::WsSend && m.kind != Kind::WsClose && m.kind != Kind::Picture)) {
            // Not ours to read: it ends.
            std::lock_guard<std::mutex> hold(lock_);
            broken_ = true;
            TerminateProcess(process_.process(), 0);
            break;
        }
        std::lock_guard<std::mutex> hold(lock_);
        if (inbox_.size() >= kMaxInbox) {
            broken_ = true;
            TerminateProcess(process_.process(), 0);
            break;
        }
        inbox_.push_back(std::move(m));
    }
}

void Host::Write() {
    for (;;) {
        std::string payload;
        {
            std::unique_lock<std::mutex> hold(lock_);
            wake_.wait(hold, [this] { return stopping_ || !outbox_.empty(); });
            if (stopping_) return;
            payload = std::move(outbox_.front());
            outbox_.pop_front();
            queued_ -= payload.size();
        }
        if (!WriteFrame(write_, payload)) return;
    }
}

void Host::End(DWORD ms) {
    {
        std::lock_guard<std::mutex> hold(lock_);
        stopping_ = true;
        wake_.notify_all();
    }
    // Its ends close as it ends, which lets both threads go.
    process_.End(ms);
    if (reader_.joinable()) reader_.join();
    if (writer_.joinable()) writer_.join();
    if (read_) CloseHandle(read_);
    if (write_) CloseHandle(write_);
    read_ = write_ = nullptr;
}

// --- one screen's backends --------------------------------------------------------------------

Manager::Manager(Options options, std::function<void(const Message &)> report) : options_(std::move(options)), report_(std::move(report)) {
    if (options_.program.empty()) options_.program = paths::ModuleDir() + L"backend.exe";
}

Manager::~Manager() {
    for (auto &[component, e] : entries_)
        if (e.host) e.host->End(0);
}

double Manager::Now() const { return options_.clock ? options_.clock() : SteadySeconds(); }

void Manager::Report(Kind kind, const std::wstring &component, const std::wstring &text) {
    Message m;
    m.kind = kind;
    m.component = component;
    m.text = text;
    // A Ready is up when it says nothing; a Log of the manager's own (its backends starting and
    // ending) is marked, beside what the scripts print.
    m.ok = kind == Kind::Ready ? text.empty() : kind == Kind::Log;
    report_(m);
}

void Manager::Answer(uint64_t id, const std::wstring &component, const std::wstring &why) {
    Message m;
    m.kind = Kind::Reply;
    m.component = component;
    m.id = id;
    m.ok = false;
    m.text = why;
    report_(m);
}

bool Manager::Ready(const std::wstring &component) const {
    const auto it = entries_.find(component);
    return it != entries_.end() && it->second.state == Entry::State::Ready;
}

void Manager::Start(const Run &run) {
    Entry e;
    Script script;
    std::wstring why;
    if (!LoadScript(run, options_.trusted, &script, &why)) {
        Report(Kind::Log, run.component, L"the backend was not started: " + why);
        return;
    }
    // Declared sources alone do nothing on the start-up screen, which never has the network: no
    // process is started for them there.
    if (!options_.locked && !script.component.backend) return;
    e.component = std::move(script.component);
    e.instances = run.instances;
    e.secrets = run.secrets;
    for (Instance &i : e.instances) i.settings = SettingsOf(e.component, i.values, alc::LocaleFrom(run.locale).language);
    Message start;
    start.kind = Kind::Start;
    start.component = run.component;
    start.name = e.component.name;
    start.locked = options_.locked;
    start.user = options_.locked ? options_.user : L"";
    start.source = std::move(script.source);
    start.line = script.line;
    start.file = script.file;
    start.modules = std::move(script.modules);
    start.bytes = std::move(script.alc);
    start.store = run.store;
    start.priv = run.priv;
    start.instances = e.instances;
    start.network = options_.locked && run.network && options_.net != nullptr;
    start.secrets = run.secrets;
    start.locale = run.locale;
    start.clock = run.clock;
    e.host = std::make_unique<Host>();
    if (!e.host->Start(options_.program, start, options_.limits, &why)) {
        e.host.reset();
        e.state = Entry::State::Dead;
        e.said = true;
        Report(Kind::Log, run.component, L"the backend could not be started: " + why);
        entries_[run.component] = std::move(e);
        return;
    }
    Report(Kind::Log, run.component,
           Format(L"backend started (pid %lu, %s, sandboxed, no capabilities)", e.host->id(), options_.locked ? L"lock screen" : L"start-up screen"));
    entries_[run.component] = std::move(e);
}

void Manager::Cover(const std::vector<Run> &runs) {
    for (const Run &run : runs) {
        auto it = entries_.find(run.component);
        if (it == entries_.end()) {
            Start(run);
            continue;
        }
        Entry &e = it->second;
        if (e.state == Entry::State::Stopping || e.state == Entry::State::Dead) continue;
        e.lingerUntil = 0;
        // Its placements again, if they changed.
        std::vector<Instance> instances = run.instances;
        for (Instance &i : instances) i.settings = SettingsOf(e.component, i.values, alc::LocaleFrom(run.locale).language);
        if (run.secrets != e.secrets) {
            e.secrets = run.secrets;
            Secrets(run.component, e.secrets);
        }
        bool same = instances.size() == e.instances.size();
        for (size_t i = 0; same && i < instances.size(); ++i)
            same = instances[i].id == e.instances[i].id && instances[i].theme == e.instances[i].theme &&
                   instances[i].display == e.instances[i].display && instances[i].values == e.instances[i].values;
        if (same) continue;
        e.instances = std::move(instances);
        Message m;
        m.kind = Kind::Instances;
        m.instances = e.instances;
        e.host->Send(m);
    }
    const double now = Now();
    for (auto &[component, e] : entries_) {
        const bool shown = std::any_of(runs.begin(), runs.end(), [&](const Run &r) { return r.component == component; });
        if (!shown && e.lingerUntil == 0) e.lingerUntil = now + options_.linger;
    }
}

void Manager::Uncover() {
    const double now = Now();
    for (auto it = entries_.begin(); it != entries_.end();) {
        // One that failed while the screen was up may start again the next time it comes up.
        if (it->second.state == Entry::State::Dead) {
            it = entries_.erase(it);
            continue;
        }
        if (it->second.lingerUntil == 0) it->second.lingerUntil = now + options_.linger;
        ++it;
    }
}

void Manager::Stop(Entry &e) {
    if (e.state != Entry::State::Starting && e.state != Entry::State::Ready) return;
    e.state = Entry::State::Stopping;
    e.stopBy = Now() + options_.stop;
    Message m;
    m.kind = Kind::Stop;
    e.host->Send(m);
}

void Manager::StopAll() {
    for (auto &[component, e] : entries_) {
        for (const Waiting &w : e.queued) Answer(w.id, component, L"unavailable");
        e.queued.clear();
        Stop(e);
    }
}

void Manager::StopOne(const std::wstring &component) {
    const auto it = entries_.find(component);
    if (it == entries_.end()) return;
    for (const Waiting &w : it->second.queued) Answer(w.id, component, L"unavailable");
    it->second.queued.clear();
    Stop(it->second);
}

void Manager::Call(uint64_t id, const std::wstring &component, const std::wstring &function, const std::vector<expr::Value> &args,
                   const std::wstring &caller) {
    const auto it = entries_.find(component);
    if (it == entries_.end() || it->second.lingerUntil != 0 ||
        (it->second.state != Entry::State::Starting && it->second.state != Entry::State::Ready))
        return Answer(id, component, L"unavailable");
    if (!expr::IsName(function)) return Answer(id, component, L"undefined");
    Entry &e = it->second;
    if (e.state == Entry::State::Starting) {
        e.queued.push_back({id, function, caller, args, Now()});
        return;
    }
    Message m;
    m.kind = Kind::Call;
    m.id = id;
    m.function = function;
    m.caller = caller;
    m.values = args;
    e.sent[id] = Now();
    e.host->Send(m);
}

void Manager::Changed(const std::wstring &component, Block block, const std::vector<Change> &changes, Source from) {
    const auto it = entries_.find(component);
    if (it == entries_.end() || !it->second.host || it->second.state == Entry::State::Dead) return;
    Message m;
    m.kind = Kind::Changed;
    m.block = block;
    m.changes = changes;
    m.from = from;
    it->second.host->Send(m);
}

void Manager::Refused(const std::wstring &component, Block block, const expr::Value &whole, const std::wstring &why) {
    const auto it = entries_.find(component);
    if (it == entries_.end() || !it->second.host || it->second.state == Entry::State::Dead) return;
    Message m;
    m.kind = Kind::Refused;
    m.block = block;
    m.whole = whole;
    m.text = why;
    it->second.host->Send(m);
}

void Manager::Deliver(const std::wstring &component, const Message &m) {
    const auto it = entries_.find(component);
    if (it == entries_.end() || !it->second.host || it->second.state == Entry::State::Dead) return;
    it->second.host->Send(m);
}

void Manager::Secrets(const std::wstring &component, const SecretValues &secrets) {
    Message m;
    m.kind = Kind::Secrets;
    m.secrets = secrets;
    Deliver(component, m);
}

void Manager::Gone(const std::wstring &component) {
    if (!options_.net) return;
    Message m;
    m.kind = Kind::Stopped;
    m.component = component;
    options_.net(component, m);
}

void Manager::Strike(const std::wstring &component, Entry &e, const std::wstring &why) {
    e.struck = true;
    Report(Kind::Strike, component, why);
}

void Manager::Fail(const std::wstring &component, Entry &e, const std::wstring &why) {
    if (!e.said) Strike(component, e, why);
    e.said = true;
    for (const Waiting &w : e.queued) Answer(w.id, component, L"unavailable");
    for (const auto &[id, since] : e.sent) Answer(id, component, L"unavailable");
    e.queued.clear();
    e.sent.clear();
    if (e.host) e.host->End(0);
    if (e.state == Entry::State::Ready) Report(Kind::Ready, component, L"down");
    e.state = Entry::State::Dead;
    Gone(component);
}

void Manager::Tick() {
    const double now = Now();
    for (auto it = entries_.begin(); it != entries_.end();) {
        const std::wstring &component = it->first;
        Entry &e = it->second;
        if (e.host) {
            for (Message &m : e.host->Take()) {
                m.component = component;
                switch (m.kind) {
                    case Kind::Ready:
                        if (e.state != Entry::State::Starting) break;
                        e.state = Entry::State::Ready;
                        Report(Kind::Ready, component);
                        for (Waiting &w : e.queued) {
                            Message call;
                            call.kind = Kind::Call;
                            call.id = w.id;
                            call.function = w.function;
                            call.caller = w.caller;
                            call.values = std::move(w.args);
                            e.sent[w.id] = now;
                            e.host->Send(call);
                        }
                        e.queued.clear();
                        break;
                    case Kind::Failed:
                        Report(Kind::Log, component, L"the backend could not start: " + m.text);
                        Fail(component, e, L"its script could not start: " + m.text);
                        break;
                    case Kind::Reply:
                        if (!e.sent.erase(m.id)) break;  // already answered (it took too long)
                        report_(m);
                        break;
                    case Kind::Timeout:
                        Strike(component, e, L"a handler ran past its budget: " + m.text);
                        break;
                    case Kind::Write:
                        // A backend that writes all the time is not let wear the disk out.
                        if (now - e.writesSince >= 1.0) {
                            e.writesSince = now;
                            e.writes = 0;
                        }
                        if (++e.writes > kMaxWritesPerSecond) {
                            if (e.state != Entry::State::Dead) Fail(component, e, L"it wrote to its data more than 50 times in a second");
                            break;
                        }
                        report_(m);
                        break;
                    case Kind::Log:
                        // What it printed: never the manager's own words (ok), and written down at a
                        // pace it cannot get round (LogPace).
                        m.ok = false;
                        switch (e.logs.Next(now)) {
                            case LogPace::Verdict::Write:
                                LogPace::Cut(&m.text);
                                report_(m);
                                break;
                            case LogPace::Verdict::Say:
                                m.text = Format(L"(it printed more than %d lines in a second: the rest of that second's are left out)",
                                                LogPace::kLinesPerSecond);
                                report_(m);
                                break;
                            case LogPace::Verdict::Drop: break;
                        }
                        break;
                    case Kind::Emit:
                        report_(m);
                        break;
                    case Kind::Fetch:
                    case Kind::WsOpen:
                    case Kind::WsSend:
                    case Kind::WsClose:
                        // The network is the parent's to give: without it, the answer is at once.
                        if (options_.net && e.state != Entry::State::Dead) {
                            options_.net(component, m);
                        } else if (m.kind == Kind::Fetch || m.kind == Kind::WsOpen) {
                            Message r;
                            r.kind = Kind::Fetched;
                            r.id = m.id;
                            r.values = {expr::Value(), expr::Value::String(L"offline"), expr::Value::String(L"there is no network here")};
                            e.host->Send(r);
                        }
                        break;
                    case Kind::Picture:
                        // Checked again where it is kept (componentdata.h KeepPicture).
                        if (now - e.picturesSince >= 1.0) {
                            e.picturesSince = now;
                            e.pictures = 0;
                        }
                        if (++e.pictures > kMaxPicturesPerSecond) {
                            if (e.state != Entry::State::Dead) Fail(component, e, L"it made more than 50 pictures in a second");
                            break;
                        }
                        report_(m);
                        break;
                    case Kind::Signal:
                        // A word for the frontend scripts, held to a pace a script cannot get round.
                        if (now - e.signalsSince >= 1.0) {
                            e.signalsSince = now;
                            e.signals = 0;
                        }
                        if (++e.signals > kMaxSignalsPerSecond) break;
                        report_(m);
                        break;
                    default: break;
                }
            }
        }
        if (e.state != Entry::State::Dead && e.host && !e.host->Running()) {
            const DWORD code = e.host->ExitCode();
            if (e.state == Entry::State::Stopping && code == 0 && !e.host->Broken()) {
                e.host->End(0);
                if (!e.struck) Report(Kind::Clean, component);
                Report(Kind::Log, component, L"backend ended");
                Gone(component);
                it = entries_.erase(it);
                continue;
            }
            const bool stopping = e.state == Entry::State::Stopping;
            Fail(component, e,
                 e.host->Broken() ? L"it broke the protocol"
                 : code == 3      ? L"a handler ran too long and could not be stopped"
                                  : Format(L"it ended (0x%08lX)", code));
            if (stopping) {
                it = entries_.erase(it);
                continue;
            }
        }
        if (e.state == Entry::State::Starting)
            while (!e.queued.empty() && now - e.queued.front().since > options_.queue) {
                Answer(e.queued.front().id, component, L"unavailable");
                e.queued.pop_front();
            }
        for (auto s = e.sent.begin(); s != e.sent.end();) {
            if (now - s->second <= options_.timeout) {
                ++s;
                continue;
            }
            Answer(s->first, component, L"timeout");
            Strike(component, e, L"a call was not answered within 10 seconds");
            s = e.sent.erase(s);
        }
        if (e.lingerUntil != 0 && now >= e.lingerUntil && (e.state == Entry::State::Starting || e.state == Entry::State::Ready)) {
            for (const Waiting &w : e.queued) Answer(w.id, component, L"unavailable");
            e.queued.clear();
            Stop(e);
        }
        if (e.state == Entry::State::Stopping && now >= e.stopBy) {
            Strike(component, e, L"on_stop took longer than 5 seconds");
            e.said = true;
            if (e.host) e.host->End(0);
            Gone(component);
            it = entries_.erase(it);
            continue;
        }
        if (e.state == Entry::State::Dead && e.lingerUntil != 0 && now >= e.lingerUntil) {
            it = entries_.erase(it);
            continue;
        }
        ++it;
    }
}

}  // namespace animelogon::backend
