#include "animelogon/fronthost.h"

#include <algorithm>
#include <set>
#include <system_error>

#include "animelogon/alcplaces.h"
#include "animelogon/alctext.h"
#include "animelogon/backendhost.h"
#include "animelogon/backendwire.h"
#include "animelogon/componentdata.h"
#include "animelogon/components.h"
#include "animelogon/luaenv.h"
#include "animelogon/paths.h"
#include "animelogon/secure.h"
#include "animelogon/sha256.h"
#include "animelogon/text.h"

namespace animelogon::front {
namespace {

// What a process may have waiting to be written to it before it counts as not reading, and what it
// may have sent that has not been taken yet.
constexpr size_t kMaxQueued = 32ull * 1024 * 1024;
constexpr size_t kMaxInbox = 2048;
// How long a process, or a placement that leaves one, is given to say its last words.
constexpr DWORD kStopMs = 500;
// The same for placements that leave while the screen stays up: nobody waits for them, and a busy
// machine may keep a script from its last words for longer.
constexpr DWORD kPartMs = 3000;
// A placement's kept values are written once nothing has changed them for this long, and as the
// screen goes.
constexpr double kKeepQuiet = 3.0;

double SteadySeconds() { return (double)GetTickCount64() / 1000.0; }

expr::Value TableOf(const std::map<std::wstring, expr::Value> &fields) {
    auto t = std::make_shared<expr::Table>();
    for (const auto &[k, v] : fields) t->fields[k] = v;
    return expr::Value::Of(std::move(t));
}

}  // namespace

// --- one frontend process ---------------------------------------------------------------------

Host::~Host() { End(0); }

void Host::Begin(const std::wstring &program, const Message &start, const Limits &limits, size_t placements) {
    Message first = start;
    first.memory = limits.memory;
    first.instructions = limits.instructions;
    Send(first);
    const uint64_t job = std::min<uint64_t>(limits.jobMost, limits.job + limits.memory * std::max<size_t>(placements, 1));
    const int cpu = limits.cpuPercent;
    starter_ = std::thread([this, program, job, cpu] {
        SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
        HANDLE childRead = nullptr, childWrite = nullptr, ourRead = nullptr, ourWrite = nullptr;
        std::wstring why;
        bool ok = CreatePipe(&childRead, &ourWrite, &sa, 64 * 1024) && CreatePipe(&ourRead, &childWrite, &sa, 64 * 1024);
        if (!ok) {
            why = Format(L"the frontend's pipes could not be made (%lu)", GetLastError());
        } else {
            // Only the child's ends go to the child.
            SetHandleInformation(ourRead, HANDLE_FLAG_INHERIT, 0);
            SetHandleInformation(ourWrite, HANDLE_FLAG_INHERIT, 0);
            sandbox::Options o;
            o.program = program;
            o.arguments = std::to_wstring(reinterpret_cast<uintptr_t>(childRead)) + L" " + std::to_wstring(reinterpret_cast<uintptr_t>(childWrite));
            o.inherit = {childRead, childWrite};
            o.memory = job;
            o.cpuPercent = cpu;
            o.profile = L"AnimeLogon.Frontend";
            o.displayName = L"AnimeLogon Frontend";
            o.description = L"A component's isolated frontend script";
            o.stationPrefix = L"AnimeLogonFrontend";
            o.desktopPrefix = L"Frontend";
            o.priorityClass = BELOW_NORMAL_PRIORITY_CLASS;
            ok = process_.Start(o, &why);
        }
        // Ours closed, so the pipes break when the child ends.
        if (childRead) CloseHandle(childRead);
        if (childWrite) CloseHandle(childWrite);
        std::lock_guard<std::mutex> hold(lock_);
        if (!ok || stopping_) {
            if (ok) TerminateProcess(process_.process(), 0);
            if (ourRead) CloseHandle(ourRead);
            if (ourWrite) CloseHandle(ourWrite);
            failed_ = !ok;
            why_ = ok ? L"stopped as it started" : why;
            return;
        }
        read_ = ourRead;
        write_ = ourWrite;
        started_ = true;
        reader_ = std::thread([this] { Read(); });
        writer_ = std::thread([this] { Write(); });
        wake_.notify_all();
    });
}

void Host::Send(const Message &message) {
    std::string payload = Encode(message);
    std::lock_guard<std::mutex> hold(lock_);
    if (stopping_ || broken_ || failed_) return;
    if (payload.size() > kMaxToHost || queued_ + payload.size() > kMaxQueued) {
        // It is not reading, or what it is sent is too large: it ends.
        broken_ = true;
        if (started_) TerminateProcess(process_.process(), 0);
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

Host::State Host::state() const {
    std::lock_guard<std::mutex> hold(lock_);
    if (failed_) return State::Failed;
    if (!started_) return State::Starting;
    return process_.Running() ? State::Running : State::Ended;
}

std::wstring Host::why() const {
    std::lock_guard<std::mutex> hold(lock_);
    return why_;
}

DWORD Host::ExitCode() const {
    std::lock_guard<std::mutex> hold(lock_);
    return started_ ? process_.ExitCode() : STILL_ACTIVE;
}

DWORD Host::id() const {
    std::lock_guard<std::mutex> hold(lock_);
    return started_ ? process_.id() : 0;
}

bool Host::Broken() const {
    std::lock_guard<std::mutex> hold(lock_);
    return broken_;
}

void Host::Break() {
    // With the lock held.
    broken_ = true;
    if (started_) TerminateProcess(process_.process(), 0);
}

void Host::Read() {
    std::string payload;
    ULONGLONG second = GetTickCount64();
    int messages = 0;
    size_t bytes = 0;
    while (backend::ReadFrame(read_, &payload, kMaxFromHost)) {
        // Held to a pace: a script that floods the lock screen with messages is ended.
        const ULONGLONG now = GetTickCount64();
        if (now - second >= 1000) {
            second = now;
            messages = 0;
            bytes = 0;
        }
        Message m;
        std::wstring why;
        const bool bad = ++messages > kMaxMessagesPerSecond || (bytes += payload.size()) > kMaxBytesPerSecond ||
                         !Decode(payload, &m, &why) || !FromHost(m.kind);
        std::lock_guard<std::mutex> hold(lock_);
        if (bad || inbox_.size() >= kMaxInbox) {
            Break();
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
        if (!backend::WriteFrame(write_, payload)) return;
    }
}

void Host::End(DWORD ms) {
    {
        std::lock_guard<std::mutex> hold(lock_);
        stopping_ = true;
        wake_.notify_all();
    }
    if (starter_.joinable()) starter_.join();
    // Its ends close as it ends, which lets both threads go.
    process_.End(ms);
    if (reader_.joinable()) reader_.join();
    if (writer_.joinable()) writer_.join();
    if (read_) CloseHandle(read_);
    if (write_) CloseHandle(write_);
    read_ = write_ = nullptr;
}

// --- one screen's frontend scripts ------------------------------------------------------------

struct Screen::View {
    Placement placement;
    expr::Value settings;
    std::vector<std::wstring> watch;               // the component's variables
    std::map<std::wstring, expr::Value> variables; // as the script last gave them
    expr::Value shown;                             // the same as a table, made again when they change
    std::map<std::wstring, expr::Value> kept;      // its <var> variables, as last kept
    double actsSince = 0, callsSince = 0, writesSince = 0;
    int acts = 0, calls = 0, writes = 0;
    size_t outstanding = 0;
    bool running = false;  // its script runs in its component's process
    bool heard = false;    // it has run once, and what it set has come
    ULONGLONG leaveBy = 0;  // it has left the screen: only its last words are taken, until then at the latest
    std::wstring key() const { return placement.theme + L"/" + placement.instance; }
};

struct Screen::Entry {
    std::wstring component, directory, hash;
    std::shared_ptr<const alc::Instance> format2;  // the component as the first placement has it
    std::unique_ptr<Host> host;
    std::vector<size_t> views;
    std::vector<std::wstring> dataParts;
    expr::Value dataSent;
    expr::Value storeSent;
    std::vector<std::wstring> secretsSent;
    bool readySent = false, sessionLocked = false;
    std::wstring sessionUser;
    bool disabled = false, dead = false, struck = false, said = false;
    std::string source, alc;
    std::wstring file;  // the file the script is in
    int line = 1;
    luaenv::Modules modules;
    // Whether what a placement keeps has changed since keep.data was last written.
    bool keepDirty = false;
    double keepChanged = 0;
    ULONGLONG endBy = 0;  // among leaving_: when its process is ended at the latest
};

Screen::Screen(Options options) : options_(std::move(options)) {
    if (options_.program.empty()) options_.program = paths::ModuleDir() + L"frontend.exe";
}

Screen::~Screen() { End(); }

double Screen::Now() const { return options_.clock ? options_.clock() : SteadySeconds(); }

void Screen::Say(const std::wstring &component, const std::wstring &line, bool notable) {
    if (options_.log) options_.log(component, line, notable);
}

bool Screen::Within(double now, double *since, int *count, int most) {
    if (now - *since >= 1.0) {
        *since = now;
        *count = 0;
    }
    return ++*count <= most;
}

std::wstring Screen::KeepFile(const std::wstring &component) const {
    return options_.keepDir.empty() ? ComponentDir(component) + L"\\keep.data" : options_.keepDir + L"\\" + component + L".keep";
}

void Screen::LoadKept(const std::wstring &component) {
    const auto [it, first] = keepFiles_.try_emplace(component, componentdata::EmptyBlock());
    if (!first || !options_.keep) return;
    const std::wstring file = KeepFile(component);
    expr::Value block;
    std::wstring why;
    bool ok = false;
    if (options_.trusted) {
        ok = componentdata::ReadBlock(file, &block, &why);
    } else if (GetFileAttributesW(file.c_str()) == INVALID_FILE_ATTRIBUTES) {
        block = componentdata::EmptyBlock();
        ok = true;
    } else {
        std::vector<uint8_t> bytes;
        ok = secure::ReadFileBytes(file, &bytes, componentdata::kMaxBlockBytes) &&
             componentdata::Deserialize(std::string_view((const char *)bytes.data(), bytes.size()), &block, &why);
    }
    if (!ok) {
        Say(component, L"what its scripts kept cannot be read, so they start afresh: " + why, true);
        return;
    }
    it->second = block;
}

void Screen::WriteKept(Entry &e) {
    if (!options_.keep || !e.keepDirty) return;
    e.keepDirty = false;
    auto t = std::make_shared<expr::Table>();
    if (const expr::Table *was = keepFiles_[e.component].table()) t->fields = was->fields;
    std::set<std::wstring> here;
    for (size_t v : e.views) {
        const auto it = views_.find(v);
        if (it == views_.end()) continue;
        const View &view = *it->second;
        here.insert(view.key());
        if (view.kept.empty()) t->fields.erase(view.key());
        else t->fields[view.key()] = TableOf(view.kept);
    }
    // Room for the placements here first: those of other screens go when there are too many.
    for (auto it = t->fields.begin(); t->fields.size() > kMaxKeptPlacements && it != t->fields.end();)
        it = here.count(it->first) ? std::next(it) : t->fields.erase(it);
    const bool empty = t->fields.empty();
    const expr::Value block = expr::Value::Of(std::move(t));
    // A built-in component's data folder is made when its data is first written (componentdata.h).
    DWORD error = options_.keepDir.empty() && !empty ? componentdata::MakeDataFolder(e.component, options_.trusted) : ERROR_SUCCESS;
    if (error == ERROR_SUCCESS) error = componentdata::WriteBlock(KeepFile(e.component), block, options_.trusted);
    if (error != ERROR_SUCCESS) {
        Say(e.component, Format(L"what its scripts keep could not be written (%lu)", error), true);
        return;
    }
    keepFiles_[e.component] = block;
}

// The store block as a script reads it, {Feed = ..., Store = ..., Fetch = ...} (alc::SplitStore;
// Fetch: each <fetch>'s entry as the block holds it, which each placement picks its own of). A place
// in the Feed is named in `locale`'s language, as the markup reads it (alcplaces.h).
static expr::Value ForScript(const alc::Instance &component, const expr::Value &block, const std::vector<std::wstring> &secrets,
                             const expr::Value &locale) {
    expr::Value feed, store;
    alc::SplitStore(component.component(), block, &feed, &store);
    feed = alc::NamedFeedPlaces(component.component(), feed, alc::LocaleFrom(locale).language);
    auto fetches = std::make_shared<expr::Table>();
    for (const alc::Source &src : component.component().sources) {
        const expr::Value entry = block.table() ? block.table()->Field(src.id) : expr::Value();
        if (entry.table()) fetches->fields[src.id] = entry;
    }
    auto t = std::make_shared<expr::Table>();
    t->fields[L"Feed"] = feed;
    t->fields[L"Store"] = store;
    t->fields[L"Fetch"] = expr::Value::Of(fetches);
    // The secrets filled in, by id alone: no value ever reaches a frontend script.
    auto filled = std::make_shared<expr::Table>();
    for (const std::wstring &id : secrets) filled->list.push_back(expr::Value::String(id));
    t->fields[L"Secret"] = expr::Value::Of(filled);
    return expr::Value::Of(t);
}

expr::Value Screen::DataFor(const Entry &e) const {
    if (e.dataParts.empty() || !data_) return expr::Value::Of(std::make_shared<expr::Table>());
    alc::Moment m;
    m.data = &*data_;
    m.locked = locked_;
    m.user = user_;
    return alc::DataOf(m, e.dataParts);
}

void Screen::Cover(bool locked, const std::wstring &user, const std::vector<Placement> &placements) {
    const bool sessionChanged = covered_ && (locked != locked_ || user != user_);
    covered_ = true;
    locked_ = locked;
    user_ = locked ? user : L"";
    std::vector<std::wstring> touched;
    for (const Placement &p : placements) {
        if (!p.format2 || !p.format2->component().frontend || views_.count(p.view)) continue;
        auto view = std::make_unique<View>();
        view->placement = p;
        view->settings = backend::SettingsOf(p.format2->component(), p.values, alc::LocaleFrom(options_.locale).language);
        view->watch = p.format2->component().variables;
        auto &slot = entries_[p.component];
        if (!slot) {
            slot = std::make_unique<Entry>();
            slot->component = p.component;
            slot->directory = p.directory;
            slot->format2 = p.format2;
            slot->dataParts = alc::ScriptData(p.format2->component());
            LoadKept(p.component);
        }
        Entry &e = *slot;
        // What it kept last time: its script starts from it, and so does what the markup shows
        // before the script has said anything.
        if (const expr::Table *file = keepFiles_[p.component].table()) {
            const auto it = file->fields.find(view->key());
            if (it != file->fields.end() && it->second.table())
                for (const auto &[name, value] : it->second.table()->fields)
                    if (expr::IsName(name) && view->kept.size() < kMaxKeptNames) view->kept[name] = value;
        }
        for (const auto &[name, value] : view->kept)
            if (std::find(view->watch.begin(), view->watch.end(), name) != view->watch.end()) view->variables[name] = value;
        view->shown = TableOf(view->variables);
        if (e.views.size() >= kMaxPlacements) {
            Say(e.component, Format(L"placement %s/%s has no script: one process runs %zu at most", p.theme.c_str(), p.instance.c_str(), kMaxPlacements),
                true);
        } else {
            e.views.push_back(p.view);
            if (std::find(touched.begin(), touched.end(), p.component) == touched.end()) touched.push_back(p.component);
        }
        views_[p.view] = std::move(view);
    }
    for (const std::wstring &component : touched) {
        Entry &e = *entries_[component];
        if (e.disabled || e.dead) continue;
        if (!e.host) {
            Start(e);
            continue;
        }
        // More placements for a process already running.
        Message add;
        add.kind = Kind::Add;
        for (size_t v : e.views) {
            View &view = *views_[v];
            if (view.running) continue;
            view.running = true;
            add.placements.push_back(PlacementScript{(uint32_t)v, view.watch, view.settings, TableOf(view.kept)});
        }
        if (!add.placements.empty()) e.host->Send(add);
    }
    if (sessionChanged)
        for (auto &[component, e] : entries_) {
            if (!e->host || e->dead) continue;
            Message m;
            m.kind = Kind::Session;
            m.locked = locked_;
            m.user = user_;
            e->host->Send(m);
        }
}

Script ReadScript(const alc::Component &c, const std::wstring &component, const std::wstring &directory, bool trusted) {
    Script s;
    if (!c.frontend) {
        s.problem = L"the component has no frontend script";
        return s;
    }
    s.source = ToUtf8(c.frontend->source);
    s.line = c.frontend->line;
    s.file = c.frontend->file;
    // The sandbox reads component.alc again for what the Feed, the Store and the variables take, as
    // read here, the files it imports in place; a built-in component's as built in.
    std::string builtIn;
    const bool built = BuiltInSource(component, &builtIn);
    {
        std::vector<uint8_t> bytes;
        std::wstring why;
        const std::wstring path = directory + L"\\component.alc";
        alc::Component again;
        if (built) {
            if (!alc::Parse(builtIn, &again, &why, {}, &s.alc)) {
                s.problem = L"its source cannot be read " + why;
                return s;
            }
        } else if ((trusted && !secure::IsTrusted(path, &why)) || !secure::ReadFileBytes(path, &bytes, alc::kMaxBytes) ||
                   !alc::Parse(std::string_view((const char *)bytes.data(), bytes.size()), &again, &why, alc::ImportsFrom(directory, trusted),
                               &s.alc)) {
            s.problem = L"component.alc cannot be read " + why;
            return s;
        }
    }
    // Its lib\ modules, as the backend reads them: administrators' files, within limits. A built-in
    // component has none.
    size_t total = s.source.size();
    WIN32_FIND_DATAW found{};
    HANDLE find = built ? INVALID_HANDLE_VALUE : FindFirstFileW((directory + L"\\lib\\*.lua").c_str(), &found);
    if (find != INVALID_HANDLE_VALUE) {
        do {
            if (found.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) continue;
            const std::wstring file = found.cFileName;
            if (file.size() < 5) continue;
            const std::string name = ToUtf8(file.substr(0, file.size() - 4));
            if (luaenv::ModulePath(name) != "lib/" + ToUtf8(file)) continue;
            const std::wstring path = directory + L"\\lib\\" + file;
            std::vector<uint8_t> text;
            std::wstring why;
            if ((trusted && !secure::IsTrusted(path, &why)) || s.modules.size() >= kMaxModules ||
                !secure::ReadFileBytes(path, &text, kMaxModuleBytes) || (total += text.size()) > kMaxScriptBytes) {
                s.problem = L"lib\\" + file + L" cannot be read, or the modules are too many or too large " + why;
                break;
            }
            s.modules[name].assign(text.begin(), text.end());
        } while (FindNextFileW(find, &found));
        FindClose(find);
    }
    std::string hashed = ToUtf8(s.file) + "\n" + s.source;
    for (const auto &[name, text] : s.modules) hashed += "\n--" + name + "\n" + text;
    s.hash = Sha256Of(hashed.data(), hashed.size()).substr(0, 16);
    return s;
}

void Screen::Start(Entry &e) {
    const alc::Component &c = e.format2->component();
    Script script = ReadScript(c, e.component, e.directory, options_.trusted);
    e.source = std::move(script.source);
    e.alc = std::move(script.alc);
    e.line = script.line;
    e.file = script.file;
    e.modules = std::move(script.modules);
    e.hash = script.hash;
    const std::wstring problem = script.problem;
    if (!options_.health.empty()) {
        backend::Health health(options_.health, options_.trusted);
        health.Load();
        if (health.Disabled(e.component, e.hash)) {
            e.disabled = true;
            Say(e.component, L"its frontend is not started: it crashed or ran too long three times in a row, and has not changed since", true);
            return;
        }
    }
    if (!problem.empty()) {
        e.dead = true;
        Say(e.component, L"its frontend is not started: " + problem, true);
        return;
    }
    Message start;
    start.kind = Kind::Start;
    start.component = e.component;
    start.name = c.name;
    start.source = e.source;
    start.alc = e.alc;
    start.line = e.line;
    start.file = e.file;
    start.modules = e.modules;
    const auto store = stores_.find(e.component);
    e.storeSent = store != stores_.end() ? store->second : componentdata::EmptyBlock();
    const auto secrets = secrets_.find(e.component);
    e.secretsSent = secrets != secrets_.end() ? secrets->second : std::vector<std::wstring>{};
    start.store = ForScript(*e.format2, e.storeSent, e.secretsSent, options_.locale);
    start.data = DataFor(e);
    e.dataSent = start.data;
    start.locked = locked_;
    start.user = user_;
    start.locale = options_.locale;
    start.clock = options_.clockFormat;
    const auto ready = ready_.find(e.component);
    start.ready = e.readySent = ready != ready_.end() && ready->second;
    for (size_t v : e.views) {
        View &view = *views_[v];
        view.running = true;
        start.placements.push_back(PlacementScript{(uint32_t)v, view.watch, view.settings, TableOf(view.kept)});
    }
    e.host = std::make_unique<Host>();
    e.host->Begin(options_.program, start, options_.limits, e.views.size());
    Say(e.component, Format(L"frontend starting for %zu placement(s) (sandboxed, no capabilities)", e.views.size()), true);
}

void Screen::Strike(Entry &e, const std::wstring &why) {
    e.struck = true;
    int strikes = 0;  // not counted without a health file
    if (!options_.health.empty()) {
        backend::Health health(options_.health, options_.trusted);
        health.Load();
        strikes = health.Strike(e.component, e.hash);
    }
    // The line the settings app's Last crash finds (backendhost.h FailureLine).
    Say(e.component, backend::FailureLine(L"frontend", strikes, why), true);
    if (strikes >= backend::Health::kStrikes)
        Say(e.component, L"its frontend is not started again after three crashes or timeouts in a row, until the component changes", true);
}

void Screen::Fail(Entry &e, const std::wstring &why) {
    if (!e.said) Strike(e, why);
    e.said = true;
    e.dead = true;
    if (e.host) e.host->End(0);
    // Nothing of its placements' goes on: their calls are let go.
    for (size_t v : e.views)
        if (const auto it = views_.find(v); it != views_.end()) it->second->running = false;
    for (auto it = calls_.begin(); it != calls_.end();) it = it->second.component == e.component ? calls_.erase(it) : std::next(it);
}

void Screen::Answer(Entry &e, size_t view, uint64_t token, const std::wstring &why) {
    if (!e.host) return;
    Message r;
    r.kind = Kind::Reply;
    r.instance = (uint32_t)view;
    r.token = token;
    r.ok = false;
    r.text = why;
    e.host->Send(r);
}

void Screen::Take(Entry &e, Message &m, Out &out) {
    // Every message about a placement names one of this process's own.
    View *view = nullptr;
    if (m.kind != Kind::Up && m.kind != Kind::Stopped) {
        const auto it = views_.find(m.instance);
        if (it == views_.end() || it->second->placement.component != e.component || !it->second->running) return;
        view = it->second.get();
        // Of one that has left, what outlives it: what it keeps and writes, and its words.
        if (view->leaveBy && m.kind != Kind::Keep && m.kind != Kind::Write && m.kind != Kind::Log && m.kind != Kind::Timeout &&
            m.kind != Kind::Removed)
            return;
    }
    const alc::Component &c = e.format2->component();
    const double now = Now();
    switch (m.kind) {
        case Kind::Up:
            Say(e.component, Format(L"frontend started (pid %lu)", e.host->id()), true);
            // Sent once every script it was started with has run.
            for (size_t v : e.views)
                if (const auto it = views_.find(v); it != views_.end()) it->second->heard = true;
            break;
        case Kind::Failed:
            Say(e.component, L"the script of placement " + view->key() + L" could not start: " + m.text, true);
            view->running = false;
            if (!e.said) Strike(e, L"script could not start: " + m.text);
            e.said = true;
            break;
        case Kind::Vars: {
            view->heard = true;
            bool changed = false;
            for (const Change &ch : m.changes) {
                if (std::find(view->watch.begin(), view->watch.end(), ch.name) == view->watch.end()) continue;  // not one the markup reads
                if (ch.remove) changed = view->variables.erase(ch.name) > 0 || changed;
                else if (!expr::Equal(view->variables[ch.name], ch.value)) view->variables[ch.name] = ch.value, changed = true;
            }
            if (changed) {
                view->shown = TableOf(view->variables);
                if (std::find(out.vars.begin(), out.vars.end(), m.instance) == out.vars.end()) out.vars.push_back(m.instance);
            }
            break;
        }
        case Kind::Keep: {
            std::map<std::wstring, expr::Value> next = view->kept;
            for (const Change &ch : m.changes) {
                if (ch.remove) next.erase(ch.name);
                else next[ch.name] = ch.value;
            }
            const expr::Value table = TableOf(next);
            std::wstring why;
            if (next.size() > kMaxKeptNames) why = Format(L"more than %zu names", kMaxKeptNames);
            else if (!componentdata::IsValue(table, &why)) {
            } else if (componentdata::Serialize(table).size() > kMaxKeptBytes) why = Format(L"more than %zu bytes", kMaxKeptBytes);
            if (!why.empty()) {
                Say(e.component, L"what placement " + view->key() + L" keeps is not kept: " + why, false);
                break;
            }
            view->kept = std::move(next);
            e.keepDirty = true;
            e.keepChanged = now;
            break;
        }
        case Kind::Call: {
            if (!expr::IsName(m.text)) return Answer(e, m.instance, m.token, L"undefined");
            if (!c.backend) return Answer(e, m.instance, m.token, L"unavailable");
            if (view->outstanding >= kMaxOutstanding || !Within(now, &view->callsSince, &view->calls, kMaxCallsPerSecond)) {
                Say(e.component, L"placement " + view->key() + L" calls its backend too often: a call is answered \"unavailable\"", false);
                return Answer(e, m.instance, m.token, L"unavailable");
            }
            const uint64_t id = ++nextCall_;
            calls_[id] = {e.component, m.instance, m.token};
            ++view->outstanding;
            out.calls.push_back({id, m.instance, e.component, view->placement.instance, m.text, std::move(m.values)});
            break;
        }
        case Kind::Act:
            if (!alc::MayAct(c, m.text)) {
                // Named for its author, on one line of the log whatever the script put in it.
                std::wstring asked = m.text;
                for (wchar_t &ch : asked)
                    if (ch < L' ') ch = L'?';
                Say(e.component, L"its script asked for " + asked + L", which its <permissions> does not declare: it is not done", false);
                break;
            }
            if (!Within(now, &view->actsSince, &view->acts, kMaxActsPerSecond)) break;
            out.acts.push_back({m.instance, m.text});
            break;
        case Kind::Write:
            // Keys of the Feed and the Store the script set: for the service, which checks and keeps
            // them as it does every write, at most kMaxWritesPerSecond a placement.
            if (!Within(now, &view->writesSince, &view->writes, kMaxWritesPerSecond)) {
                Say(e.component, L"placement " + view->key() + L" writes its data too often: a write is left out", false);
                break;
            }
            out.writes.push_back({m.instance, e.component, std::move(m.changes)});
            break;
        case Kind::Log: Say(e.component, view->key() + L": " + m.text, false); break;
        case Kind::Removed:
            if (view->leaveBy) Drop(e, m.instance);
            break;
        case Kind::Timeout: Strike(e, L"ran past its budget in placement " + view->key() + L": " + m.text); break;
        default: break;
    }
}

Out Screen::Tick() {
    Out out;
    const double now = Now();
    for (auto &[component, slot] : entries_) {
        Entry &e = *slot;
        if (!e.host || e.dead) {
            if (e.keepDirty && now - e.keepChanged >= kKeepQuiet) WriteKept(e);
            continue;
        }
        for (Message &m : e.host->Take()) Take(e, m, out);
        const Host::State state = e.host->state();
        if (e.host->Broken()) {
            Fail(e, L"broke the protocol or sent too much, and was ended");
        } else if (state == Host::State::Failed) {
            Fail(e, L"could not be started: " + e.host->why());
        } else if (state == Host::State::Ended) {
            const DWORD code = e.host->ExitCode();
            Fail(e, code == 3 ? L"ran a handler too long and could not be stopped"
                    : code == 10 ? L"had no placement whose script could start"
                                 : Format(L"ended (0x%08lX)", code));
        }
        // A placement that left a process busy for longer than it is given goes without its last words.
        const std::vector<size_t> there = e.views;
        for (const size_t v : there)
            if (const ULONGLONG by = views_[v]->leaveBy; by && GetTickCount64() >= by) Drop(e, v);
        if (e.keepDirty && now - e.keepChanged >= kKeepQuiet) WriteKept(e);
    }
    for (auto it = leaving_.begin(); it != leaving_.end();) {
        Entry &e = **it;
        if (e.host && !e.dead)
            for (Message &m : e.host->Take()) Take(e, m, out);
        if (!Over(e) && GetTickCount64() < e.endBy) {
            ++it;
            continue;
        }
        Finish(e, out);
        it = leaving_.erase(it);
    }
    return out;
}

// A placement that left its process: what it kept is written, and nothing of it is left here.
void Screen::Drop(Entry &e, size_t view) {
    if (e.keepDirty) WriteKept(e);
    e.views.erase(std::remove(e.views.begin(), e.views.end(), view), e.views.end());
    views_.erase(view);
}

void Screen::Leave(const std::vector<size_t> &views) {
    const ULONGLONG by = GetTickCount64() + kPartMs;
    const auto leaves = [&](size_t v) { return std::find(views.begin(), views.end(), v) != views.end(); };
    for (auto it = calls_.begin(); it != calls_.end();) it = leaves(it->second.view) ? calls_.erase(it) : std::next(it);
    for (auto slot = entries_.begin(); slot != entries_.end();) {
        Entry &e = *slot->second;
        std::vector<size_t> going;
        for (const size_t v : e.views)
            if (leaves(v) && !views_[v]->leaveBy) going.push_back(v);
        if (going.empty()) {
            ++slot;
            continue;
        }
        const bool alive = e.host && !e.dead;
        const bool all = std::all_of(e.views.begin(), e.views.end(), [&](size_t v) { return views_[v]->leaveBy || leaves(v); });
        Message m;
        m.kind = all ? Kind::Stop : Kind::Remove;
        for (const size_t v : going) {
            views_[v]->leaveBy = by;
            m.instance = (uint32_t)v;
            if (!all && alive && views_[v]->running) e.host->Send(m);
            else if (!all) Drop(e, v);
        }
        if (!all) {
            ++slot;
            continue;
        }
        if (alive) e.host->Send(m);
        e.endBy = by;
        leaving_.push_back(std::move(slot->second));
        slot = entries_.erase(slot);
    }
    // Those one process had no room for.
    for (const size_t v : views)
        if (const auto it = views_.find(v); it != views_.end() && !it->second->leaveBy) views_.erase(it);
}

void Screen::Event(size_t view, const std::wstring &function, const std::vector<expr::Value> &args) {
    const auto it = views_.find(view);
    if (it == views_.end() || !it->second->running || it->second->leaveBy) return;
    Entry &e = *entries_[it->second->placement.component];
    if (!e.host || e.dead) return;
    Message m;
    m.kind = Kind::Event;
    m.instance = (uint32_t)view;
    m.text = function;
    m.values = args;
    e.host->Send(m);
}

bool Screen::Bind(size_t view, const std::wstring &action) {
    const auto it = views_.find(view);
    if (it == views_.end() || it->second->leaveBy) return false;
    View &v = *it->second;
    std::wstring name;
    double value = 0;
    const auto current = [&](const std::wstring &n) {
        const auto at = v.variables.find(n);
        return at == v.variables.end() ? expr::Value() : at->second;
    };
    // The name first, to read what the variable holds now.
    const size_t dot = action.find(L'.');
    if (dot == std::wstring::npos || !alc::ScriptBind(action, current(action.substr(0, dot)), &name, &value)) return false;
    if (std::find(v.watch.begin(), v.watch.end(), name) == v.watch.end()) return false;
    // The slider follows the hand at once; the script hears of it, and its answer changes nothing more.
    v.variables[name] = expr::Value::Number(value);
    v.shown = TableOf(v.variables);
    Entry &e = *entries_[v.placement.component];
    if (v.running && e.host && !e.dead) {
        Message m;
        m.kind = Kind::Bind;
        m.instance = (uint32_t)view;
        m.text = name;
        m.values = {expr::Value::Number(value)};
        e.host->Send(m);
    }
    return true;
}

void Screen::Store(const std::wstring &component, const expr::Value &block) {
    stores_[component] = block;
    const auto it = entries_.find(component);
    if (it == entries_.end() || !it->second->host || it->second->dead) return;
    Entry &e = *it->second;
    if (block.table() == e.storeSent.table() || expr::Equal(block, e.storeSent)) return;
    e.storeSent = block;
    Message m;
    m.kind = Kind::Store;
    m.store = ForScript(*e.format2, block, e.secretsSent, options_.locale);
    e.host->Send(m);
}

void Screen::Secrets(const std::wstring &component, const std::vector<std::wstring> &filled) {
    secrets_[component] = filled;
    const auto it = entries_.find(component);
    if (it == entries_.end() || !it->second->host || it->second->dead) return;
    Entry &e = *it->second;
    if (filled == e.secretsSent) return;
    e.secretsSent = filled;
    Message m;
    m.kind = Kind::Store;
    m.store = ForScript(*e.format2, e.storeSent, filled, options_.locale);
    e.host->Send(m);
}

void Screen::Data(const data::Snapshot &snapshot) {
    data_ = snapshot;
    for (auto &[component, slot] : entries_) {
        Entry &e = *slot;
        if (!e.host || e.dead || e.dataParts.empty()) continue;
        const expr::Value now = DataFor(e);
        if (expr::Equal(now, e.dataSent)) continue;
        e.dataSent = now;
        Message m;
        m.kind = Kind::Data;
        m.data = now;
        e.host->Send(m);
    }
}

void Screen::Ready(const std::wstring &component, bool ready) {
    ready_[component] = ready;
    const auto it = entries_.find(component);
    if (it == entries_.end() || !it->second->host || it->second->dead || it->second->readySent == ready) return;
    it->second->readySent = ready;
    Message m;
    m.kind = Kind::Ready;
    m.ready = ready;
    it->second->host->Send(m);
}

void Screen::Reply(uint64_t id, bool ok, const std::vector<expr::Value> &values, const std::wstring &why) {
    const auto it = calls_.find(id);
    if (it == calls_.end()) return;
    const CallRef ref = it->second;
    calls_.erase(it);
    if (const auto v = views_.find(ref.view); v != views_.end() && v->second->outstanding) --v->second->outstanding;
    const auto e = entries_.find(ref.component);
    if (e == entries_.end() || !e->second->host || e->second->dead) return;
    Message r;
    r.kind = Kind::Reply;
    r.instance = (uint32_t)ref.view;
    r.token = ref.token;
    r.ok = ok;
    r.values = values;
    r.text = why;
    e->second->host->Send(r);
}

void Screen::Signal(const std::wstring &component, const std::wstring &instance, const std::wstring &theme, const std::wstring &name,
                    const expr::Value &value) {
    const auto it = entries_.find(component);
    if (it == entries_.end() || !it->second->host || it->second->dead || !expr::IsName(name)) return;
    Entry &e = *it->second;
    Message m;
    m.kind = Kind::Signal;
    m.text = name;
    m.values = {value};
    if (instance.empty()) {
        m.all = true;
        e.host->Send(m);
        return;
    }
    for (size_t v : e.views) {
        const View &view = *views_[v];
        if (!view.running || view.leaveBy || view.placement.instance != instance || (!theme.empty() && view.placement.theme != theme)) continue;
        m.instance = (uint32_t)v;
        e.host->Send(m);
    }
}

expr::Value Screen::Variables(size_t view) const {
    const auto it = views_.find(view);
    return it == views_.end() ? expr::Value() : it->second->shown;
}

bool Screen::Any() const {
    for (const auto &[component, e] : entries_)
        if (e->host && !e->dead) return true;
    return false;
}

// A process that is still being made is not waited for: while Windows starts, that has been seen to take
// ten seconds and more. A thread ends it once it is there.
static void EndOnceStarted(std::unique_ptr<Host> host) {
    try {
        std::thread([h = std::move(host)]() mutable { h.reset(); }).detach();
    } catch (const std::system_error &) {
        // No thread to be had: it has been waited for here.
    }
}

// Whether its process has nothing more to say: it ended, or never was.
bool Screen::Starting(const std::vector<size_t> &views) const {
    return std::any_of(views.begin(), views.end(), [&](size_t v) {
        const auto it = views_.find(v);
        return it != views_.end() && it->second->running && !it->second->heard && !it->second->watch.empty();
    });
}

bool Screen::Over(const Entry &e) const {
    if (!e.host || e.dead) return true;
    const Host::State state = e.host->state();
    return state != Host::State::Running && state != Host::State::Starting;
}

// A process that was told to stop has ended, or has had its time: it goes, with the last it said taken,
// and what its placements kept is written.
void Screen::Finish(Entry &e, Out &out) {
    if (e.host && e.host->state() == Host::State::Starting) EndOnceStarted(std::move(e.host));
    if (e.host) {
        const bool clean = !e.dead && e.host->state() == Host::State::Ended && e.host->ExitCode() == 0 && !e.host->Broken();
        e.host->End(0);
        if (!e.dead)
            for (Message &m : e.host->Take())
                if (m.kind == Kind::Keep || m.kind == Kind::Write) Take(e, m, out);
        if (clean && !e.struck && !options_.health.empty()) {
            backend::Health health(options_.health, options_.trusted);
            health.Load();
            health.Clean(e.component);
        }
        if (clean) Say(e.component, L"frontend ended", true);
    }
    WriteKept(e);
    for (const size_t v : e.views) views_.erase(v);
}

void Screen::End() {
    // Each process gets a moment for its last words (what it keeps), then goes.
    std::vector<size_t> all;
    for (const auto &[v, view] : views_) all.push_back(v);
    Leave(all);
    const ULONGLONG until = GetTickCount64() + kStopMs;
    Out ignored;
    for (;;) {
        bool running = false;
        for (auto &e : leaving_) {
            if (Over(*e)) continue;
            for (Message &m : e->host->Take())
                if (m.kind == Kind::Keep) Take(*e, m, ignored);
            running = true;
        }
        if (!running || GetTickCount64() >= until) break;
        Sleep(10);
    }
    for (auto &e : leaving_) Finish(*e, ignored);
    leaving_.clear();
    entries_.clear();
    views_.clear();
    calls_.clear();
    keepFiles_.clear();
    covered_ = false;
}

}  // namespace animelogon::front
