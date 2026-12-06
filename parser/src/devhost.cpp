#include "devhost.h"

#include <shlobj.h>
#include <wincrypt.h>

#include <algorithm>
#include <cmath>
#include <cwctype>

#include <filesystem>

#include "animelogon/alc.h"
#include "animelogon/alctext.h"
#include "animelogon/clock.h"
#include "animelogon/files.h"
#include "animelogon/image.h"
#include "animelogon/netpolicy.h"
#include "animelogon/paths.h"
#include "animelogon/secure.h"
#include "animelogon/sha256.h"
#include "animelogon/text.h"
#include "json.h"
#include "storejson.h"

namespace animelogon::devtool {
namespace {

// What the scripts read as Locale here: the language of this Windows account's regional format, in
// which the tool's window draws the clock too (dev.cpp), with the clock's settings as they come.
expr::Value ScriptLocale() {
    wchar_t locale[LOCALE_NAME_MAX_LENGTH] = L"en-US";
    GetUserDefaultLocaleName(locale, ARRAYSIZE(locale));
    return alc::LocaleValue(alc::LocaleOf(StandardFormat(locale), ClockStyle{}), nullptr);
}

double Seconds() {
    static LARGE_INTEGER frequency = [] {
        LARGE_INTEGER f{};
        QueryPerformanceFrequency(&f);
        return f;
    }();
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    return (double)now.QuadPart / (double)frequency.QuadPart;
}

uint64_t UtcNow() {
    FILETIME ft{};
    GetSystemTimeAsFileTime(&ft);
    return (uint64_t)ft.dwHighDateTime << 32 | ft.dwLowDateTime;
}

std::wstring AccountName() {
    wchar_t name[257]{};
    DWORD n = ARRAYSIZE(name);
    return GetUserNameW(name, &n) ? std::wstring(name) : std::wstring();
}

// A block kept in the tool's folder: componentdata's strict form, as a plain file of the author's.
expr::Value ReadPlainBlock(const std::wstring &file) {
    std::vector<uint8_t> bytes;
    expr::Value block;
    if (GetFileAttributesW(file.c_str()) == INVALID_FILE_ATTRIBUTES || !secure::ReadFileBytes(file, &bytes, componentdata::kMaxBlockBytes) ||
        !componentdata::Deserialize(std::string_view((const char *)bytes.data(), bytes.size()), &block))
        return componentdata::EmptyBlock();
    return block;
}

// The keys of `after` that differ from `before`'s, as changes: removed, or set to their new value.
std::vector<componentdata::Change> Difference(const expr::Value &before, const expr::Value &after) {
    std::vector<componentdata::Change> out;
    const expr::Table *a = before.table(), *b = after.table();
    if (a)
        for (const auto &[key, value] : a->fields)
            if (!b || !b->fields.count(key)) out.push_back({key, true, {}});
    if (b)
        for (const auto &[key, value] : b->fields) {
            const expr::Value old = a ? a->Field(key) : expr::Value();
            if (old.nil() || !expr::Equal(old, value)) out.push_back({key, false, value});
        }
    return out;
}

std::vector<backend::Change> ToWire(const std::vector<componentdata::Change> &changes) {
    std::vector<backend::Change> out;
    for (const componentdata::Change &c : changes) out.push_back({c.key, c.remove, c.value});
    return out;
}

backend::Block ToWire(componentdata::Block b) { return b == componentdata::Block::Store ? backend::Block::Store : backend::Block::Private; }
componentdata::Block FromWire(backend::Block b) { return b == backend::Block::Store ? componentdata::Block::Store : componentdata::Block::Private; }

}  // namespace

// One identity's backend, as AnimeLogon keeps one: a Manager of its own, which is let go once the
// screen has moved on and its backend has ended. Each is named to its Manager and to the network
// process as <id>.<n>, so that a backend still ending and its successor never share a number.
struct DevHost::Generation {
    std::wstring name;
    bool current = true;
    std::unique_ptr<backend::Manager> manager;
};

std::wstring DevDir() {
    PWSTR local = nullptr;
    std::wstring base;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local)) && local) base = local;
    CoTaskMemFree(local);
    return base + L"\\AnimeLogon\\dev";
}

DevHost::DevHost(Options options)
    : options_(std::move(options)), health_(options_.scratch + L"\\backend-health.ini", false) {
    started_ = Seconds();
    situation_ = options_.situation;
    values_ = options_.values;
    user_ = options_.user.empty() ? AccountName() : options_.user;
    if (options_.programs.empty()) options_.programs = paths::ModuleDir();
    if (!options_.programs.empty() && options_.programs.back() != L'\\') options_.programs += L'\\';
    paths::CreateDirectories(options_.scratch);
    // The component's id here: it is not installed, so the folder's path stands for one.
    std::wstring lower = options_.folder;
    for (wchar_t &c : lower) c = (wchar_t)towlower(c);
    const std::string utf8 = ToUtf8(lower);
    id_ = Sha256Of(utf8.data(), utf8.size()).substr(0, 16);
    store_ = ReadPlainBlock(options_.scratch + L"\\store.data");
    private_ = ReadPlainBlock(options_.scratch + L"\\private.data");
    health_.Load();
    LoadSecrets();
    pictures_ = options_.scratch + L"\\pictures";
    data_ = data::Sample(UtcNow());
    if (situation_.networkOff) data_.network = {};
}

DevHost::~DevHost() { Stop(); }

double DevHost::Now() const { return Seconds(); }

void DevHost::Log(const std::wstring &source, const std::wstring &text, bool notable) {
    LogLine line;
    line.seq = ++seq_;
    line.at = Now() - started_;
    line.source = source;
    line.text = text;
    line.notable = notable;
    if (options_.echo) options_.echo(line);
    logs_.push_back(std::move(line));
    while (logs_.size() > kMaxLog) logs_.pop_front();
    ++revision_;
}

void DevHost::ClearLog() {
    logs_.clear();
    calls_.clear();
    requests_.clear();
    ++revision_;
}

std::wstring DevHost::Json(const expr::Value &v) const {
    json::Writer w;
    app::WriteStoreValue(w, v);
    return w.text();
}

CallRecord *DevHost::CallOf(uint64_t seq) {
    for (auto it = calls_.rbegin(); it != calls_.rend(); ++it)
        if (it->seq == seq) return &*it;
    return nullptr;
}

RequestRecord *DevHost::RequestOf(uint64_t seq) {
    for (auto it = requests_.rbegin(); it != requests_.rend(); ++it)
        if (it->seq == seq) return &*it;
    return nullptr;
}

// --- the component ------------------------------------------------------------------------------

bool DevHost::Load(std::wstring *why) {
    std::vector<uint8_t> bytes;
    std::wstring error;
    auto c = std::make_shared<alc::Component>();
    if (!secure::ReadFileBytes(options_.folder + L"\\component.alc", &bytes, alc::kMaxBytes)) {
        error = L"component.alc cannot be read";
    } else if (!alc::Parse(std::string_view((const char *)bytes.data(), bytes.size()), c.get(), &error, alc::ImportsFrom(options_.folder, false))) {
        error = L"component.alc: " + error;
    }
    if (!error.empty()) {
        problem_ = error;
        if (why) *why = error;
        Log(L"tool", L"not loaded: " + error, true);
        return false;
    }
    problem_.clear();
    hash_ = Sha256Of(bytes.data(), bytes.size()).substr(0, 16);
    // Values a setting cannot take fall back to its default (alc::Instance), but are kept for later.
    component_ = c;
    // An image file given for a <picture> setting: the picture it decodes to, by its id.
    for (const alc::Setting &s : component_->settings) {
        const auto it = s.kind == alc::SettingKind::Picture ? values_.find(s.id) : values_.end();
        if (it == values_.end()) continue;
        std::wstring value = it->second, wrong;
        if (PictureValue(s, &value, &wrong)) it->second = value;
        else Log(L"tool", L"setting " + s.id + L": " + wrong, true);
    }
    images_ = SourceImages(options_.folder, options_.lottie);
    instance_ = std::make_shared<alc::Instance>(component_, values_, images_);
    Log(L"tool", L"loaded " + component_->name + L" (component.alc " + hash_ + L")", true);
    Cover();
    return true;
}

void DevHost::Restart(bool forget) {
    if (!component_) return;
    if (forget) {
        DeleteFileW((options_.scratch + L"\\backend-health.ini").c_str());
        DeleteFileW((options_.scratch + L"\\frontend-health.ini").c_str());
        health_.Load();
    }
    Cover();
}

// The screen comes up with the component as it is now: whatever ran for it before is let go.
void DevHost::Cover() {
    Retire();
    if (fronts_) {
        fronts_->End();
        fronts_.reset();
    }
    // Calls still waiting are answered: their backend is going.
    for (auto it = waiting_.begin(); it != waiting_.end();) {
        const uint64_t id = it->first;
        ++it;
        Answered(id, false, {}, L"unavailable");
    }
    keySpent_ = false;
    turns_.clear();
    ready_ = false;
    coveredAt_ = Now();
    ++instanceVersion_;
    ++pendingVersion_;
    ++revision_;
    if (!component_) return;
    Log(L"tool", situation_.locked ? L"the screen is up: a lock screen, " + user_ + L" signed in" : L"the screen is up: the sign-in screen at startup", true);
    // The network process, as the agent starts it: for a backend on a lock screen that may use the network.
    if (situation_.locked && !situation_.networkOff && alc::HasBackend(*component_)) StartNetwork();
    StartBackend();
    StartFrontend();
}

void DevHost::Retire() {
    for (auto &g : generations_)
        if (g->current) {
            g->current = false;
            g->manager->StopAll();
        }
    if (ready_) {
        ready_ = false;
        if (fronts_) fronts_->Ready(id_, false);
    }
}

DevHost::Generation *DevHost::Current() {
    for (auto &g : generations_)
        if (g->current) return g.get();
    return nullptr;
}

DevHost::Generation *DevHost::Named(const std::wstring &name) {
    for (auto &g : generations_)
        if (g->name == name) return g.get();
    return nullptr;
}

backend::Run DevHost::RunFor(const Generation &g) const {
    backend::Run run;
    run.component = g.name;
    run.directory = options_.folder;
    run.store = store_;
    run.priv = private_;
    backend::Instance i;
    i.component = g.name;
    i.id = kInstance;
    i.theme = kTheme;
    i.display = kDisplay;
    i.values = values_;
    run.instances = {i};
    // The setting that lets components use the network is on here; the start-up screen never has it.
    run.network = situation_.locked;
    run.secrets = secrets_;
    run.locale = ScriptLocale();
    return run;
}

void DevHost::StartBackend() {
    // A script of its own or a <fetch>: one backend runs both (alc::HasBackend).
    if (!alc::HasBackend(*component_)) return;
    if (!situation_.locked && !component_->backend) {
        // As the service does: the start-up screen never has the network, so nothing runs sources there.
        Log(L"tool", L"no backend on the start-up screen: <fetch> alone runs only on a lock screen, which has the network", true);
        return;
    }
    if (situation_.backendDown) {
        Log(L"tool", L"the backend is not started: the screen is told it is down", true);
        return;
    }
    if (health_.Disabled(id_, hash_)) {
        Log(L"tool", L"the backend is not started: it crashed or ran too long three times in a row, as AnimeLogon counts, and component.alc has "
                     L"not changed since (Restart forgets the count)",
            true);
        return;
    }
    auto g = std::make_unique<Generation>();
    g->name = id_ + L"." + std::to_wstring(++generationCount_);
    Generation *gp = g.get();
    backend::Manager::Options o;
    o.locked = situation_.locked;
    o.user = user_;
    o.program = options_.programs + L"backend.exe";
    o.trusted = false;
    if (situation_.locked) o.net = [this, gp](const std::wstring &name, const backend::Message &m) { Relay(*gp, name, m); };
    g->manager = std::make_unique<backend::Manager>(o, [this, gp](const backend::Message &m) { Reported(*gp, m); });
    generations_.push_back(std::move(g));
    SendPolicies();
    gp->manager->Cover({RunFor(*gp)});
}

void DevHost::StartFrontend() {
    if (!component_->frontend) return;
    front::Screen::Options o;
    o.program = options_.programs + L"frontend.exe";
    o.trusted = false;
    o.keep = true;
    o.keepDir = options_.scratch;
    o.health = options_.scratch + L"\\frontend-health.ini";
    o.log = [this](const std::wstring &, const std::wstring &line, bool notable) { Log(L"frontend", line, notable); };
    o.locale = ScriptLocale();
    fronts_ = std::make_unique<front::Screen>(o);
    fronts_->Store(id_, store_);
    fronts_->Secrets(id_, FilledSecrets());
    fronts_->Data(data_);
    fronts_->Ready(id_, ready_);
    fronts_->Cover(situation_.locked, user_, {front::Placement{0, id_, options_.folder, kInstance, kTheme, instance_, values_}});
    ++variablesVersion_;
}

void DevHost::StartNetwork() {
    if (options_.network) return;
    if (net_ && net_->Running()) return;
    if (!net_) {
        backend::NetworkClient::Options o;
        o.program = options_.programs + L"fetcher.exe";
        net_ = std::make_unique<backend::NetworkClient>(o);
    }
    std::wstring why;
    if (!net_->Start(&why)) Log(L"network", L"the network process could not be started: " + why + L" -- every request is answered offline", true);
    else Log(L"network", L"the network process started (sandboxed, internetClient and privateNetworkClientServer)", true);
    SendPolicies();
}

void DevHost::SendPolicies() {
    if (!net_ || !component_) return;
    const expr::Value policy = backend::net::MakePolicy(*component_, store_);
    for (auto &g : generations_) net_->Policy(g->name, policy);
}

void DevHost::Stop() {
    Retire();
    if (fronts_) {
        fronts_->End();
        fronts_.reset();
    }
    for (int k = 0; k < 120 && !generations_.empty(); ++k) {
        Tick();
        if (!generations_.empty()) Sleep(50);
    }
    generations_.clear();
    if (net_) net_->Stop();
    net_.reset();
}

// --- what comes back -----------------------------------------------------------------------------

void DevHost::Tick() {
    for (size_t i = 0; i < generations_.size(); ++i) generations_[i]->manager->Tick();
    generations_.erase(std::remove_if(generations_.begin(), generations_.end(),
                                      [](const std::unique_ptr<Generation> &g) { return !g->current && !g->manager->Any(); }),
                       generations_.end());
    if (net_) {
        net_->Tick();
        for (auto &[name, m] : net_->Take()) {
            if (m.kind == backend::Kind::Log) Log(L"network", m.text, true);
            else Delivered(name, m);
        }
    }
    if (fronts_) {
        front::Out out = fronts_->Tick();
        if (!out.vars.empty()) {
            ++variablesVersion_;
            ++revision_;
        }
        for (front::Out::Call &c : out.calls) Call(c.function, c.args, L"", true, c.id);
        for (const front::Out::Act &a : out.acts) Act(a.action, L"the frontend script");
    }
}

void DevHost::Reported(Generation &g, const backend::Message &m) {
    using backend::Kind;
    switch (m.kind) {
        case Kind::Write: BackendWrote(g, m); break;
        case Kind::Reply: Answered(m.id, m.ok, m.values, m.text); break;
        case Kind::Ready:
            if (!g.current || ready_ == m.ok) break;
            ready_ = m.ok;
            if (fronts_) fronts_->Ready(id_, ready_);
            ++revision_;
            break;
        case Kind::Signal:
            if (g.current && fronts_)
                fronts_->Signal(id_, m.caller, m.text, m.function, m.values.empty() ? expr::Value() : m.values[0]);
            break;
        case Kind::Strike: {
            // Counted as the service counts them, in the tool's own file.
            const int strikes = health_.Strike(id_, hash_);
            Log(L"backend", backend::FailureLine(L"backend", strikes, m.text), true);
            if (strikes >= backend::Health::kStrikes && g.current) {
                Log(L"tool", L"AnimeLogon would not start this backend again until component.alc changes: it is stopped (Restart forgets the count)",
                    true);
                g.manager->StopOne(g.name);
            }
            break;
        }
        case Kind::Clean: health_.Clean(id_); break;
        case Kind::Log: Log(L"backend", m.text, m.ok); break;
        case Kind::Picture: KeepPicture(m); break;
        case Kind::Emit: {
            const std::wstring json = Json(m.values.empty() ? expr::Value() : m.values[0]);
            Log(L"namespace", L"sent " + m.function + L": " + json, true);
            if (options_.emitted) options_.emitted(m.function, json);
            break;
        }
        default: break;
    }
}

void DevHost::BackendWrote(Generation &g, const backend::Message &m) {
    componentdata::Write w;
    w.source = componentdata::Source::Backend;
    w.block = FromWire(m.block);
    for (const backend::Change &c : m.changes) w.changes.push_back({c.key, c.remove, c.value});
    expr::Value &block = w.block == componentdata::Block::Store ? store_ : private_;
    expr::Value next;
    std::vector<std::wstring> changed;
    std::wstring why;
    if (!componentdata::Apply(component_ ? *component_ : alc::Component{}, block, w, &next, &changed, &why)) {
        Log(L"tool", Format(L"the backend wrote %zu key(s) of its %s that were not kept: %s", m.changes.size(),
                            w.block == componentdata::Block::Store ? L"store" : L"private block", why.c_str()),
            true);
        g.manager->Refused(g.name, m.block, block, why);
        return;
    }
    if (changed.empty()) return;
    block = next;
    SaveBlocks();
    componentdata::CollectPicturesIn(pictures_, store_, private_);
    if (w.block == componentdata::Block::Store) {
        ++storeVersion_;
        if (fronts_) fronts_->Store(id_, store_);
        SendPolicies();
    }
    ++revision_;
}

void DevHost::Answered(uint64_t id, bool ok, const std::vector<expr::Value> &values, const std::wstring &why) {
    const auto it = waiting_.find(id);
    if (it == waiting_.end()) return;
    const Waiting w = it->second;
    waiting_.erase(it);
    if (CallRecord *r = CallOf(w.record)) {
        r->ended = Now() - started_;
        r->ok = ok;
        if (ok) {
            std::wstring answer;
            for (const expr::Value &v : values) answer += (answer.empty() ? L"" : L", ") + Json(v);
            r->answer = answer;
        } else {
            r->answer = why.empty() ? L"nil" : why;
        }
        r->rev = ++revision_;
    }
    if (w.script) {
        if (fronts_) fronts_->Reply(w.frontId, ok, values, why);
    } else {
        ++pendingVersion_;
    }
}

void DevHost::Call(const std::wstring &function, const std::vector<expr::Value> &args, const std::wstring &button, bool script, uint64_t frontId) {
    const uint64_t id = ++nextCall_;
    CallRecord r;
    r.seq = ++seq_;
    r.function = function;
    r.from = script ? L"frontend script" : L"button";
    std::wstring shown;
    for (const expr::Value &a : args) shown += (shown.empty() ? L"" : L", ") + Json(a);
    r.args = shown;
    r.started = Now() - started_;
    r.rev = ++revision_;
    calls_.push_back(r);
    while (calls_.size() > kMaxRecords) calls_.pop_front();
    waiting_[id] = {r.seq, button, script, frontId};
    if (!button.empty()) ++pendingVersion_;
    Generation *g = Current();
    if (!g) return Answered(id, false, {}, L"unavailable");
    g->manager->Call(id, g->name, function, args, kInstance);
}

std::vector<std::wstring> DevHost::pending() const {
    std::vector<std::wstring> keys;
    for (const auto &[id, w] : waiting_)
        if (!w.button.empty()) keys.push_back(w.button);
    return keys;
}

expr::Value DevHost::variables() const { return fronts_ ? fronts_->Variables(0) : expr::Value(); }

// --- the network ---------------------------------------------------------------------------------

void DevHost::Relay(Generation &g, const std::wstring &name, const backend::Message &m) {
    using backend::Kind;
    uint64_t record = 0;
    if (m.kind == Kind::Fetch || m.kind == Kind::WsOpen) {
        RequestRecord r;
        r.seq = ++seq_;
        r.kind = m.kind == Kind::Fetch ? L"fetch" : L"socket";
        r.method = L"GET";
        if (!m.values.empty() && m.values[0].table()) {
            const expr::Value method = m.values[0].table()->Field(L"method");
            if (method.type() == expr::Value::Type::String) r.method = method.string();
            const expr::Value binary = m.values[0].table()->Field(L"binary");
            r.binary = binary.type() == expr::Value::Type::Boolean && binary.boolean();
        }
        r.url = m.text;
        // A <fetch>'s, when it is the address one of them comes to for this placement.
        if (component_ && !component_->sources.empty()) {
            const expr::Value settings = backend::SettingsOf(*component_, values_);
            for (const alc::Source &source : component_->sources) {
                std::wstring url, why;
                std::vector<std::pair<std::wstring, std::wstring>> headers;
                if (alc::ExpandSource(source, settings, store_, secrets_, &url, &headers, &why) && url == m.text) {
                    r.source = source.id;
                    break;
                }
            }
        }
        r.started = Now() - started_;
        r.rev = ++revision_;
        record = r.seq;
        requests_.push_back(r);
        while (requests_.size() > kMaxRecords) requests_.pop_front();
        openRequests_[{name, m.id}] = record;
    }
    if (m.kind == Kind::Fetch || m.kind == Kind::WsOpen) {
        if (situation_.networkOff) {
            // What a machine without a network answers: the request goes nowhere.
            backend::Message r;
            r.kind = Kind::Fetched;
            r.id = m.id;
            r.values = {expr::Value(), expr::Value::String(L"failed"), expr::Value::String(L"the network is off (alc dev)")};
            Delivered(name, r);
            return;
        }
    } else if (situation_.networkOff && m.kind != Kind::Stopped) {
        return;  // no socket is open
    }
    if (options_.network && (m.kind == Kind::Fetch || m.kind == Kind::WsOpen)) {
        backend::Message answer;
        if (!options_.network(m, &answer)) {
            answer = {};
            answer.kind = Kind::Fetched;
            answer.values = {expr::Value(), expr::Value::String(L"failed"), expr::Value::String(L"nothing answers here")};
        }
        answer.id = m.id;
        Delivered(name, answer);
        return;
    }
    if (options_.network) return;
    if (net_) net_->Request(name, m);
    else if (m.kind == Kind::Fetch || m.kind == Kind::WsOpen) {
        backend::Message r;
        r.kind = Kind::Fetched;
        r.id = m.id;
        r.values = {expr::Value(), expr::Value::String(L"offline"), expr::Value::String(L"there is no network process")};
        Delivered(name, r);
    }
    (void)g;
}

void DevHost::Delivered(const std::wstring &name, const backend::Message &m) {
    if (m.kind == backend::Kind::Fetched) {
        const auto it = openRequests_.find({name, m.id});
        if (it != openRequests_.end()) {
            if (RequestRecord *r = RequestOf(it->second)) {
                r->ended = Now() - started_;
                if (!m.values.empty() && m.values[0].table()) {
                    const expr::Table *res = m.values[0].table();
                    r->outcome = L"ok";
                    r->status = (int)res->Field(L"status").number();
                    const expr::Value body = res->Field(L"body");
                    r->bytes = r->binary ? m.bytes.size() : body.type() == expr::Value::Type::String ? ToUtf8(body.string()).size() : 0;
                } else {
                    r->outcome = m.values.size() > 1 && m.values[1].type() == expr::Value::Type::String ? m.values[1].string() : L"failed";
                    r->detail = m.values.size() > 2 && m.values[2].type() == expr::Value::Type::String ? m.values[2].string() : L"";
                    if (r->kind == L"socket" && r->outcome.empty()) r->outcome = L"failed";
                }
                // An open socket answers nil, why, detail too, or the connection: "ok" with no status.
                r->rev = ++revision_;
            }
            openRequests_.erase(it);
        }
    }
    if (Generation *g = Named(name)) g->manager->Deliver(name, m);
}

// --- what happens on the screen ------------------------------------------------------------------

std::wstring DevHost::Press(const press::Outcome &o) {
    if (o.wake) {
        Log(L"screen", L"wake: a press that is not on a button -- the lock screen would give way to the sign-in screen", true);
        return {};
    }
    if (o.call.script && !o.call.function.empty()) {
        Log(L"screen", L"button: the frontend script's " + o.call.function, true);
        if (fronts_) fronts_->Event(0, o.call.function, o.call.args);
        return {};
    }
    if (!o.action.empty() && fronts_ && fronts_->Bind(0, o.action)) {
        ++variablesVersion_;
        ++revision_;
        return {};
    }
    if (!o.call.function.empty()) {
        Call(o.call.function, o.call.args, o.button, false, 0);
        return {};
    }
    if (!o.action.empty()) {
        if (o.action.rfind(L"component.page.", 0) == 0) return o.action;
        Act(o.action, L"a button");
    }
    return {};
}

std::vector<std::wstring> DevHost::TakeTurns() {
    std::vector<std::wstring> out;
    out.swap(turns_);
    return out;
}

// An action for the lock screen to carry out: what it does to the machine is played out on the sample
// data instead, so that what shows it moves; the rest is only said.
void DevHost::Act(const std::wstring &action, const wchar_t *who) {
    if (action.rfind(L"component.page.", 0) == 0) {
        turns_.push_back(action);
        return;
    }
    alc::SystemAction system;
    alc::MediaAction media;
    alc::WallpaperAction wallpaper;
    std::wstring said = std::wstring(who) + L" asks for " + action + L": ";
    bool moved = false;
    if (action == L"wake") {
        said += L"the lock screen would give way to the sign-in screen";
    } else if (alc::ParseSystemAction(action, &system)) {
        using What = alc::SystemAction::What;
        using How = alc::SystemAction::How;
        float *level = system.what == What::Volume ? &data_.system.volume : system.what == What::Brightness ? &data_.system.brightness : nullptr;
        if (system.what == What::Mute) {
            data_.system.mute = !data_.system.mute;
            said += L"shown on the sample data; the lock screen sets the machine's";
            moved = true;
        } else if (level) {
            *level = std::clamp(system.how == How::Set ? system.amount / 100.0f : *level + system.amount / 100.0f, 0.0f, 1.0f);
            if (system.what == What::Volume) data_.system.mute = false;
            said += L"shown on the sample data; the lock screen sets the machine's";
            moved = true;
        }
    } else if (alc::ParseMediaAction(action, &media)) {
        using What = alc::MediaAction::What;
        const double now = (double)(UtcNow() - data_.media.at) / 1e7;
        const double position = data_.media.state == data::MediaState::Playing ? data_.media.position + now * data_.media.rate : data_.media.position;
        if (media.what == What::Toggle || media.what == What::Play || media.what == What::Pause) {
            const bool play = media.what == What::Play || (media.what == What::Toggle && data_.media.state != data::MediaState::Playing);
            data_.media.state = play ? data::MediaState::Playing : data::MediaState::Paused;
            data_.media.position = position;
            data_.media.at = UtcNow();
            moved = true;
        } else if (media.what == What::Seek || media.what == What::Progress) {
            const double to = alc::SeekTo(media, position, data_.media.duration);
            if (to >= 0) {
                data_.media.position = to;
                data_.media.at = UtcNow();
                moved = true;
            }
        }
        said += moved ? L"shown on the sample data; the lock screen asks the person's session" : L"the lock screen would ask the person's session";
    } else if (alc::ParseWallpaperAction(action, &wallpaper)) {
        using What = alc::WallpaperAction::What;
        if (wallpaper.what == What::Volume) {
            data_.wallpaper.volume = std::clamp(wallpaper.set ? wallpaper.amount / 100.0f : data_.wallpaper.volume + wallpaper.amount / 100.0f, 0.0f, 1.0f);
            data_.wallpaper.mute = false;
        } else if (wallpaper.what == What::Mute) {
            data_.wallpaper.mute = !data_.wallpaper.mute;
        }
        moved = true;
        said += L"shown on the sample data; the lock screen changes its wallpaper";
    } else if (action == L"theme.next" || action == L"theme.previous") {
        said += L"the lock screen would show another installed theme";
    } else {
        said += L"the lock screen would carry it out";
    }
    Log(L"screen", said, true);
    if (moved) {
        ++dataVersion_;
        if (fronts_) fronts_->Data(data_);
        ++revision_;
    }
}

std::vector<std::pair<unsigned, std::wstring>> DevHost::Keys() const {
    std::vector<std::pair<unsigned, std::wstring>> keys;
    if (component_)
        for (const alc::KeyTake &k : component_->keys) keys.emplace_back(k.code, k.key);
    return keys;
}

void DevHost::Key(unsigned vk) {
    // As the keyboard hook gives them: one press each time the screen comes up, to the first
    // that takes the key; every other key wakes the screen.
    if (!keySpent_ && component_) {
        for (const alc::KeyTake &k : component_->keys)
            if (k.code == vk) {
                keySpent_ = true;
                ++revision_;
                // What it calls, as a button's handler would: a built-in method's action, or a function.
                press::Outcome o{false, k.action, 0};
                if (k.action.empty()) {
                    o.call.function = k.function;
                    o.call.args = k.args;
                    o.call.script = k.script;
                }
                const std::wstring what = !k.action.empty() ? k.action : (k.script ? L"" : L"Service.") + k.function + L"()";
                Log(L"screen", L"key " + k.key + L": taken by the component (" + what + L") -- the one key this time", true);
                const std::wstring turn = Press(o);
                if (!turn.empty()) turns_.push_back(turn);
                return;
            }
    }
    Log(L"screen", keySpent_ ? L"a key after the one a component took: the lock screen would wake" : L"a key no component takes: the lock screen would wake",
        true);
}

// --- what the author changes ---------------------------------------------------------------------

void DevHost::StoreChanged(componentdata::Block block, const std::vector<componentdata::Change> &changes, backend::Source from) {
    SaveBlocks();
    componentdata::CollectPicturesIn(pictures_, store_, private_);
    if (block == componentdata::Block::Store) {
        ++storeVersion_;
        if (fronts_) fronts_->Store(id_, store_);
        SendPolicies();
    }
    ++revision_;
    if (!changes.empty())
        for (auto &g : generations_) g->manager->Changed(g->name, ToWire(block), ToWire(changes), from);
}

bool DevHost::SetBlock(componentdata::Block block, const expr::Value &value, std::wstring *why) {
    if (!value.table() || !value.table()->list.empty()) {
        if (why) *why = L"a block is an object of keys";
        return false;
    }
    expr::Value &current = block == componentdata::Block::Store ? store_ : private_;
    componentdata::Write w;
    w.source = componentdata::Source::Backend;
    w.block = block;
    w.changes = Difference(current, value);
    expr::Value next;
    std::vector<std::wstring> changed;
    if (!componentdata::Apply(component_ ? *component_ : alc::Component{}, current, w, &next, &changed, why)) return false;
    current = next;
    Log(L"tool", Format(L"the %s was edited: %zu key(s) changed", block == componentdata::Block::Store ? L"store" : L"private block", changed.size()),
        true);
    StoreChanged(block, w.changes, backend::Source::Feed);
    return true;
}

bool DevHost::WriteFeed(const std::wstring &module, const std::optional<expr::Value> &value, std::wstring *why) {
    if (!component_) return false;
    componentdata::Write w;
    w.source = componentdata::Source::Feed;
    w.block = componentdata::Block::Store;
    w.changes.push_back({module, !value.has_value(), value ? *value : expr::Value()});
    expr::Value next;
    std::vector<std::wstring> changed;
    if (!componentdata::Apply(*component_, store_, w, &next, &changed, why)) return false;
    store_ = next;
    Log(L"tool", L"the Feed page wrote " + module, true);
    StoreChanged(componentdata::Block::Store, changed.empty() ? std::vector<componentdata::Change>{} : w.changes, backend::Source::Feed);
    return true;
}

bool DevHost::SetSecret(const std::wstring &module, const std::wstring &value, std::wstring *why) {
    if (!component_) return false;
    const auto it = std::find_if(component_->feed.begin(), component_->feed.end(),
                                 [&](const alc::FeedModule &m) { return m.kind == alc::ModuleKind::Secret && m.id == module; });
    if (it == component_->feed.end()) {
        if (why) *why = L"the component has no secret module " + module;
        return false;
    }
    if (value.size() > alc::kMaxSecret) {
        if (why) *why = L"a secret holds at most 4096 characters";
        return false;
    }
    if (value.empty()) secrets_.erase(module);
    else secrets_[module] = value;
    SaveSecrets();
    Log(L"tool", value.empty() ? L"secret " + module + L" cleared" : L"secret " + module + L" set (kept in the tool's folder only)", true);
    for (auto &g : generations_) g->manager->Secrets(g->name, secrets_);
    if (fronts_) fronts_->Secrets(id_, FilledSecrets());
    ++storeVersion_;
    ++revision_;
    return true;
}

void DevHost::KeepPicture(const backend::Message &m) {
    // As the service keeps one (componentdata::KeepPicture): named by its id, read with the strict
    // reader, within the same limits; here in the tool's own folder, as the author's plain files.
    std::wstring why;
    const bool named = m.text.size() == 16 && m.text.find_first_not_of(L"0123456789abcdef") == std::wstring::npos;
    const uint64_t id = named ? _wcstoui64(m.text.c_str(), nullptr, 16) : 0;
    if (!named) why = L"it is not named by its id";
    if (!named || !componentdata::KeepPictureIn(pictures_, m.bytes, id, store_, private_, &why)) {
        Log(L"backend", L"a picture was not kept: " + why, true);
        return;
    }
    data::Picture p;
    if (componentdata::ReadPictureFile((const uint8_t *)m.bytes.data(), m.bytes.size(), &p))
        Log(L"tool", Format(L"a picture was kept: picture#%s, %d x %d", m.text.c_str(), p.width, p.height), true);
    ++revision_;
}

void DevHost::PictureStats(size_t *count, uint64_t *pixels) const { componentdata::PicturesKeptIn(pictures_, count, pixels); }

std::vector<std::pair<std::wstring, std::wstring>> DevHost::PlacementKeys() const {
    if (!component_) return {};
    return alc::SourceKeys(component_->sources, backend::SettingsOf(*component_, values_));
}

bool DevHost::FirstFetchesDone(std::vector<std::wstring> *waiting, double *since) const {
    waiting->clear();
    *since = 1e9;
    if (!component_ || component_->sources.empty()) return true;
    const expr::Value settings = backend::SettingsOf(*component_, values_);
    double last = -1;
    for (const alc::Source &source : component_->sources) {
        // One whose address does not come to anything yet (a setting or secret not filled in) makes
        // no request, and is not waited for.
        std::wstring url, why;
        std::vector<std::pair<std::wstring, std::wstring>> headers;
        if (!alc::ExpandSource(source, settings, store_, secrets_, &url, &headers, &why)) continue;
        // At the address it comes to now: another value of a setting it names is another first request.
        double ended = -1;
        for (const RequestRecord &r : requests_)
            if (r.source == source.id && r.url == url && r.ended >= 0) {
                ended = r.ended;
                break;  // the first, the records being in the order they were made
            }
        if (ended < 0) waiting->push_back(source.id);
        else last = std::max(last, ended);
    }
    if (last >= 0) *since = (Now() - started_) - last;
    else if (!waiting->empty()) *since = 0;
    return waiting->empty();
}

std::vector<std::wstring> DevHost::FilledSecrets() const {
    std::vector<std::wstring> ids;
    for (const auto &[id, value] : secrets_) ids.push_back(id);
    return ids;
}

bool DevHost::CallAction(const std::wstring &action, const std::wstring &text, std::wstring *why) {
    if (!component_) return false;
    const alc::Namespace::Action *a = component_->space.FindAction(action);
    if (!a) {
        if (why) *why = L"the namespace has no action " + action;
        return false;
    }
    if (ToUtf8(text).size() > 64 * 1024) {
        if (why) *why = L"the text is longer than 64 KB";
        return false;
    }
    Log(L"namespace", L"call " + component_->space.name + L" " + action + L" (Service." + a->handler + L")", true);
    Call(a->handler, {expr::Value::String(text)}, L"", false, 0);
    return true;
}

void DevHost::EmptyStore() {
    store_ = componentdata::EmptyBlock();
    private_ = componentdata::EmptyBlock();
    SaveBlocks();
    secure::RemoveTree(pictures_);
    ++storeVersion_;
    Log(L"tool", L"the store and the private block were emptied, as for a component just installed", true);
    Cover();
}

bool DevHost::FillSamples(std::wstring *why) {
    if (!component_) return false;
    const expr::Value samples = alc::SampleStore(component_->feed);
    const expr::Table *t = samples.table();
    if (!t || t->fields.empty()) {
        if (why) *why = L"the component's Feed modules give no samples";
        return false;
    }
    auto merged = std::make_shared<expr::Table>(store_.table() ? *store_.table() : expr::Table{});
    for (const auto &[key, value] : t->fields) merged->fields[key] = value;
    return SetBlock(componentdata::Block::Store, expr::Value::Of(std::move(merged)), why);
}

bool DevHost::SetValue(const std::wstring &setting, const std::wstring &value, std::wstring *why) {
    if (!component_) return false;
    const auto it = std::find_if(component_->settings.begin(), component_->settings.end(), [&](const alc::Setting &s) { return s.id == setting; });
    if (it == component_->settings.end()) {
        if (why) *why = L"the component has no setting " + setting;
        return false;
    }
    std::wstring given = value;
    if (it->kind == alc::SettingKind::Picture && !PictureValue(*it, &given, why)) return false;
    return SetValueOf(*it, given, why);
}

bool DevHost::PictureValue(const alc::Setting &setting, std::wstring *value, std::wstring *why) {
    if (setting.kind != alc::SettingKind::Picture || value->empty() || files::IsFileId(*value)) return true;
    const std::wstring path = std::filesystem::absolute(*value).wstring();
    if (const auto known = chosenFiles_.find(path); known != chosenFiles_.end()) return *value = known->second, true;
    std::vector<uint8_t> bytes, file;
    std::wstring id, problem;
    image::Picture p;
    if (!secure::ReadFileBytes(path, &bytes, (size_t)image::kMaxSourceBytes) ||
        image::DecodeChosenPicture(bytes.data(), bytes.size(), &file, &id, &p, &problem) != image::Status::Ok) {
        if (why) *why = path + L" is not a picture Windows decodes" + (problem.empty() ? L"" : L": " + problem);
        return false;
    }
    data::Picture picture;
    picture.width = p.width;
    picture.height = p.height;
    picture.id = data::PictureId(p.width, p.height, p.bgra.data(), p.bgra.size());
    picture.bgra = std::make_shared<const std::vector<uint8_t>>(std::move(p.bgra));
    chosen_[id] = std::move(picture);
    chosenFiles_[path] = id;
    Log(L"tool", L"picture " + path + Format(L": %dx%d, as ", p.width, p.height) + id.substr(0, 8), true);
    *value = id;
    return true;
}

bool DevHost::ChosenPicture(const std::wstring &id, data::Picture *out, std::wstring *why) const {
    const auto it = chosen_.find(id);
    if (it == chosen_.end()) {
        if (why) *why = L"no image file was given for it";
        return false;
    }
    *out = it->second;
    return true;
}

bool DevHost::SetValueOf(const alc::Setting &s, const std::wstring &value, std::wstring *why) {
    const std::wstring setting = s.id;
    if (!value.empty() && !alc::IsValue(s, value)) {
        if (why) *why = L"not a value of " + setting;
        return false;
    }
    if (value.empty()) values_.erase(setting);
    else values_[setting] = value;
    instance_ = std::make_shared<alc::Instance>(component_, values_, images_);
    ++instanceVersion_;
    ++revision_;
    Log(L"tool", L"setting " + setting + L" = " + (value.empty() ? L"(its default)" : value), true);
    if (Generation *g = Current()) g->manager->Cover({RunFor(*g)});
    if (fronts_) {
        fronts_->End();
        fronts_.reset();
        StartFrontend();
    }
    return true;
}

void DevHost::SetSituation(const Situation &s) {
    if (s == situation_) return;
    const Situation was = situation_;
    situation_ = s;
    if (s.networkOff != was.networkOff) {
        data_.network = s.networkOff ? data::Network{} : data::Sample(UtcNow()).network;
        ++dataVersion_;
        if (fronts_) fronts_->Data(data_);
        Log(L"tool", s.networkOff ? L"the network is off: every request fails" : L"the network is on again", true);
        if (s.networkOff && net_) net_->Stop();
        if (!s.networkOff && s.locked && component_ && alc::HasBackend(*component_)) StartNetwork();
    }
    // Another identity, or the backend down or back: the screen comes up again, as AnimeLogon starts
    // another backend for another identity.
    if (s.locked != was.locked || s.backendDown != was.backendDown) {
        if (!s.locked && net_) net_->Stop();
        Cover();
    }
    ++revision_;
}

// --- the tool's own files ------------------------------------------------------------------------

void DevHost::SaveBlocks() {
    componentdata::WriteBlock(options_.scratch + L"\\store.data", store_, false);
    componentdata::WriteBlock(options_.scratch + L"\\private.data", private_, false);
}

// Secrets entered for development: the tool's folder alone, protected for this Windows account
// (DPAPI, the user's scope) so that the file says nothing elsewhere. Never AnimeLogon's secret.data.
void DevHost::LoadSecrets() {
    secrets_.clear();
    std::vector<uint8_t> bytes;
    const std::wstring file = options_.scratch + L"\\secrets.data";
    if (GetFileAttributesW(file.c_str()) == INVALID_FILE_ATTRIBUTES || !secure::ReadFileBytes(file, &bytes, 1024 * 1024)) return;
    DATA_BLOB in{(DWORD)bytes.size(), bytes.data()}, out{};
    if (!CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)) return;
    expr::Value block;
    if (componentdata::Deserialize(std::string_view((const char *)out.pbData, out.cbData), &block) && block.table())
        for (const auto &[id, value] : block.table()->fields)
            if (value.type() == expr::Value::Type::String) secrets_[id] = value.string();
    SecureZeroMemory(out.pbData, out.cbData);
    LocalFree(out.pbData);
}

void DevHost::SaveSecrets() {
    const std::wstring file = options_.scratch + L"\\secrets.data";
    if (secrets_.empty()) {
        DeleteFileW(file.c_str());
        return;
    }
    auto t = std::make_shared<expr::Table>();
    for (const auto &[id, value] : secrets_) t->fields[id] = expr::Value::String(value);
    std::string bytes = componentdata::Serialize(expr::Value::Of(std::move(t)));
    DATA_BLOB in{(DWORD)bytes.size(), (BYTE *)bytes.data()}, out{};
    const bool ok = CryptProtectData(&in, L"alc dev secrets", nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out) != FALSE;
    SecureZeroMemory(bytes.data(), bytes.size());
    if (!ok) return;
    HANDLE h = CreateFileW(file.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
        DWORD wrote = 0;
        WriteFile(h, out.pbData, out.cbData, &wrote, nullptr);
        CloseHandle(h);
    }
    LocalFree(out.pbData);
}

}  // namespace animelogon::devtool
