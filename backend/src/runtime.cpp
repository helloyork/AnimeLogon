#include "animelogon/backendruntime.h"

#include <tuple>
#include <algorithm>
#include <set>

#include "lauxlib.h"
#include "lua.h"

#include "animelogon/bitmap.h"
#include "animelogon/componentdata.h"
#include "animelogon/data.h"
#include "animelogon/image.h"
#include "animelogon/text.h"

namespace animelogon::backend {

// AnimeLogon's own program for what a component fetches (sources.cpp).
extern const char *const kSourcesScript;

namespace {

const char *const kRuntimeKey = "animelogon.runtime";
constexpr size_t kMaxReason = 200;  // characters of the reason a service function fails with

double SteadySeconds() {
    static LARGE_INTEGER frequency = [] {
        LARGE_INTEGER f{};
        QueryPerformanceFrequency(&f);
        return f;
    }();
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    return (double)now.QuadPart / (double)frequency.QuadPart;
}

const char *BlockName(Block b) { return b == Block::Store ? "the store" : "Private"; }

expr::Value EmptyTable() { return expr::Value::Of(std::make_shared<expr::Table>()); }

// The block's field `key`, nil when it has none.
expr::Value FieldOf(const expr::Value &block, const std::wstring &key) {
    const expr::Table *t = block.table();
    if (!t) return {};
    const auto it = t->fields.find(key);
    return it == t->fields.end() ? expr::Value() : it->second;
}

// `block` with `changes` made.
expr::Value Applied(const expr::Value &block, const std::vector<Change> &changes) {
    auto t = std::make_shared<expr::Table>();
    if (block.table()) t->fields = block.table()->fields;
    for (const Change &c : changes) {
        if (c.remove) t->fields.erase(c.key);
        else t->fields[c.key] = c.value;
    }
    return expr::Value::Of(std::move(t));
}

}  // namespace

struct Runtime::Task {
    What what = What::Main;
    uint64_t call = 0;
    lua_State *co = nullptr;
    int ref = LUA_NOREF;
    uint64_t token = 0;  // what it waits for; 0 while it runs or has never waited
};

Runtime::Runtime(std::function<void(const Message &)> send, std::function<double()> clock)
    : send_(std::move(send)), clock_(clock ? std::move(clock) : std::function<double()>(SteadySeconds)) {}

Runtime::~Runtime() {
    // The tasks' threads and the functions held by reference go with the state.
    tasks_.clear();
    waiting_.clear();
    state_.reset();
}

Runtime *Runtime::Of(lua_State *L) {
    lua_getfield(L, LUA_REGISTRYINDEX, kRuntimeKey);
    auto *r = static_cast<Runtime *>(lua_touserdata(L, -1));
    lua_pop(L, 1);
    return r;
}

void Runtime::Log(const std::string &line) {
    // A run that prints without end is cut short: its first lines are enough to see what it does.
    if (++logged_ > kMaxLogLines) {
        if (logged_ != kMaxLogLines + 1) return;
        Message cut;
        cut.kind = Kind::Log;
        cut.component = component_;
        cut.text = L"(more lines from this run are left out)";
        send_(cut);
        return;
    }
    Message m;
    m.kind = Kind::Log;
    m.component = component_;
    m.text = FromUtf8(line);
    send_(m);
}

void Runtime::PushInstance(lua_State *L, const Instance &i) {
    lua_createtable(L, 0, 4);
    const std::string id = ToUtf8(i.id), theme = ToUtf8(i.theme), display = ToUtf8(i.display);
    lua_pushlstring(L, id.data(), id.size());
    lua_setfield(L, -2, "id");
    lua_pushlstring(L, theme.data(), theme.size());
    lua_setfield(L, -2, "theme");
    lua_pushlstring(L, display.data(), display.size());
    lua_setfield(L, -2, "display");
    luaenv::Push(L, i.settings.table() ? i.settings : EmptyTable());
    lua_setfield(L, -2, "settings");
}

void Runtime::OpenApi() {
    state_->Protected([this](lua_State *L) {
        lua_pushlightuserdata(L, this);
        lua_setfield(L, LUA_REGISTRYINDEX, kRuntimeKey);
        // AnimeLogon's names are reserved: the script reads them and cannot set them; so are the
        // names its <fetch>es' results are read by.
        luaenv::GuardGlobals(
            L,
            [this](std::string_view name) {
                const std::wstring n = FromUtf8(name);
                return alc::IsReserved(n) || (decl_ && alc::FindSource(*decl_, n));
            },
            [this](std::string_view name) {
                const std::wstring n = FromUtf8(name);
                return decl_ && alc::FindSource(*decl_, n) ? ToUtf8(n + L" is what <fetch id=\"" + n + L"\"> fetched: a script reads it and cannot set it")
                                                          : std::string();
            });
        // Feed and Store stand for tables of their own, which every write reaches only once it is
        // checked against what the component declares (CheckWrite); Private is a plain table. What
        // the fetches keep is a table of its own too, which only AnimeLogon's program for them gets.
        for (auto [name, ref, check] : {std::tuple{"Feed", &feedRef_, &feedCheck_}, std::tuple{"Store", &storeRef_, &storeCheck_}}) {
            lua_newtable(L);
            *ref = luaL_ref(L, LUA_REGISTRYINDEX);
            luaenv::PushChecked(L, *ref, check, name);
            luaenv::SetGlobal(L, name);
        }
        lua_newtable(L);
        fetchRef_ = luaL_ref(L, LUA_REGISTRYINDEX);
        lua_newtable(L);
        luaenv::SetGlobal(L, "Private");
        lua_newtable(L);
        luaenv::SetGlobal(L, "Service");
        lua_createtable(L, 0, 2);
        lua_pushstring(L, locked_ ? "locked" : "startup");
        lua_setfield(L, -2, "state");
        if (locked_ && !user_.empty()) {
            const std::string user = ToUtf8(user_);
            lua_pushlstring(L, user.data(), user.size());
            lua_setfield(L, -2, "user");
        }
        luaenv::SetGlobal(L, "Session");
        // A one-time word to the frontend scripts.
        lua_pushcfunction(L, &Runtime::Signal);
        luaenv::SetGlobal(L, "signal");
        const struct {
            const char *name;
            lua_CFunction f;
        } functions[] = {{"every", &Runtime::Every},         {"after", &Runtime::After},       {"onChange", &Runtime::OnChange},
                         {"onInstances", &Runtime::OnInstances}, {"onStop", &Runtime::OnStop}, {"fetch", &Runtime::Offline},
                         {"on_push", &Runtime::OnPush},        {"emit", &Runtime::Emit}};
        for (const auto &f : functions) {
            lua_pushcfunction(L, f.f);
            luaenv::SetGlobal(L, f.name);
        }
        lua_newtable(L);
        lua_pushcfunction(L, &Runtime::Offline);
        lua_setfield(L, -2, "connect");
        luaenv::SetGlobal(L, "ws");
        // Pictures from bytes (a fetch's binary body), for the markup to show.
        lua_pushcfunction(L, &Runtime::Picture);
        luaenv::SetGlobal(L, "picture");
    });
}

bool Runtime::Start(const Message &start) {
    component_ = start.component;
    locked_ = start.locked;
    user_ = start.user;
    // The network only ever on a lock screen, whatever a parent says.
    network_ = start.network && start.locked;
    secrets_ = start.secrets;
    instructions_ = start.instructions > 0 ? start.instructions : luaenv::kDefaultInstructions;
    store_ = start.store.table() ? start.store : EmptyTable();
    priv_ = start.priv.table() ? start.priv : EmptyTable();
    auto fail = [&](const std::wstring &why) {
        Message m;
        m.kind = Kind::Failed;
        m.component = component_;
        m.text = why;
        send_(m);
        return false;
    };
    // Its <fetch>es and its Feed modules (which keys are the Feed's), from component.alc as
    // installed: read again here, in the sandbox.
    if (!start.bytes.empty()) {
        alc::Component c;
        std::wstring error;
        if (!alc::Parse(start.bytes, &c, &error)) return fail(L"component.alc: " + error);
        sources_ = c.sources;
        decl_ = std::move(c);
    }
    feedCheck_ = [this](const std::wstring &key, const expr::Value *value, std::wstring *why) { return CheckWrite(Part::Feed, key, value, why); };
    storeCheck_ = [this](const std::wstring &key, const expr::Value *value, std::wstring *why) { return CheckWrite(Part::Store, key, value, why); };
    fetchCheck_ = [this](const std::wstring &key, const expr::Value *value, std::wstring *why) { return CheckWrite(Part::Fetch, key, value, why); };
    state_ = std::make_unique<luaenv::State>(start.memory ? (size_t)start.memory : luaenv::kDefaultMemory);
    if (!state_->ok()) return fail(L"the script's Lua state could not be made");
    state_->SetModules(start.modules);
    state_->SetPrint([this](const std::string &line) { Log(line); });
    OpenApi();
    SetBlock(Block::Store, store_);
    SetBlock(Block::Private, priv_);
    SetSecrets(secrets_);
    if (network_) OpenNetwork();
    SetInstances(start.instances);
    // Its push channels: those it declares, and the last value pushed on each it listens on.
    expr::Value last;
    if (const expr::Table *c = start.channels.table()) {
        for (const auto &[key, set] : {std::pair<const wchar_t *, std::set<std::string> *>{L"listen", &listens_}, {L"emit", &emits_}})
            if (const expr::Table *names = c->Field(key).table())
                for (const expr::Value &n : names->list)
                    if (n.type() == expr::Value::Type::String) set->insert(ToUtf8(n.string()));
        last = c->Field(L"last");
    }
    state_->Protected([&](lua_State *L) {
        luaenv::Push(L, last.table() ? last : EmptyTable());
        luaenv::SetGlobal(L, "channels");
    });
    // AnimeLogon's program for the sources first, so it has the functions as they are given; then
    // the component's own script, when it has one.
    mainError_.clear();
    if (!sources_.empty() && !StartSources()) return fail(L"its sources could not be set up: " + mainError_);
    if (!start.source.empty()) {
        std::string why;
        int main = LUA_NOREF;
        if (!state_->Load(start.source, "component.alc", start.line, &why, &main)) return fail(FromUtf8(why));
        Run(What::Main, 0, [main](lua_State *L) {
            lua_rawgeti(L, LUA_REGISTRYINDEX, main);
            return 0;
        });
        state_->Protected([main](lua_State *L) { luaL_unref(L, LUA_REGISTRYINDEX, main); });
        if (!mainError_.empty()) return fail(mainError_);
    }
    started_ = true;
    Message ready;
    ready.kind = Kind::Ready;
    ready.component = component_;
    ready.ok = true;
    send_(ready);
    return true;
}

bool Runtime::Run(What what, uint64_t call, const std::function<int(lua_State *)> &push) {
    if (tasks_.size() >= kMaxWaiting) {
        Log("too many handlers are waiting -- this one is not run");
        return false;
    }
    lua_State *co = nullptr;
    int ref = LUA_NOREF, args = -1;
    std::string why;
    const bool made = state_->Protected(
        [&](lua_State *L) {
            co = lua_newthread(L);
            ref = luaL_ref(L, LUA_REGISTRYINDEX);
            const int top = lua_gettop(L);
            args = push(L);
            if (args < 0) {
                lua_settop(L, top);
                return;
            }
            if (!lua_checkstack(co, args + 1)) luaL_error(L, "the handler's stack is full");
            lua_xmove(L, co, args + 1);
        },
        &why);
    if (!made || args < 0) {
        if (ref != LUA_NOREF) state_->Protected([ref](lua_State *L) { luaL_unref(L, LUA_REGISTRYINDEX, ref); });
        if (!made) Log("a handler could not be started: " + why);
        return false;
    }
    auto task = std::make_unique<Task>();
    task->what = what;
    task->call = call;
    task->co = co;
    task->ref = ref;
    Task *t = task.get();
    tasks_[co] = std::move(task);
    Step(t, args);
    return true;
}

void Runtime::Step(Task *task, int args) {
    busy_ = GetTickCount64();
    logged_ = 0;
    madePictures_ = 0;
    state_->Arm(instructions_);
    int results = 0;
    const int status = lua_resume(task->co, state_->L(), args, &results);
    const bool over = state_->OverBudget();
    state_->Disarm();
    busy_ = 0;
    // What it changed goes out before anything else it says: an answer arrives after its writes,
    // and so do the events it emitted and its signals. The pictures it made go before the writes
    // that name them.
    for (Message &m : pictures_) send_(m);
    pictures_.clear();
    Flush();
    for (Message &m : emitted_) send_(m);
    emitted_.clear();
    for (Message &m : signals_) send_(m);
    signals_.clear();
    auto reply = [&](bool ok, std::vector<expr::Value> values, const std::wstring &why) {
        if (task->what != What::Call) return;
        Message m;
        m.kind = Kind::Reply;
        m.component = component_;
        m.id = task->call;
        m.ok = ok;
        m.values = std::move(values);
        m.text = why;
        send_(m);
    };
    if (status == LUA_YIELD) {
        lua_pop(task->co, results);
        if (task->token) return;  // waiting
        Log("a handler yielded without waiting for anything -- it is ended");
        reply(false, {}, L"error");
        return End(task);
    }
    if (status == LUA_OK) {
        if (task->what == What::Call) {
            lua_State *co = task->co;
            const int base = lua_gettop(co) - results + 1;
            if (results >= 2 && lua_isnil(co, base) && lua_type(co, base + 1) == LUA_TSTRING) {
                std::wstring why = FromUtf8(lua_tostring(co, base + 1));
                if (why.size() > kMaxReason) why.resize(kMaxReason);
                reply(false, {}, why);
            } else {
                std::vector<expr::Value> values;
                for (int i = 0; i < std::min<int>(results, (int)kMaxReturns); ++i) {
                    expr::Value v;
                    std::wstring why;
                    if (!luaenv::ToValue(co, base + i, &v, &why)) Log("service answer " + std::to_string(i + 1) + " cannot be sent: " + ToUtf8(why));
                    values.push_back(std::move(v));
                }
                reply(true, std::move(values), L"");
            }
        }
        return End(task);
    }
    // It failed: why, with where it was.
    std::string message = lua_type(task->co, -1) == LUA_TSTRING ? lua_tostring(task->co, -1) : "an error that is not a message";
    std::string trace;
    state_->Protected([&](lua_State *L) {
        luaL_traceback(L, task->co, nullptr, 0);
        trace = lua_tostring(L, -1) ? lua_tostring(L, -1) : "";
        lua_pop(L, 1);
    });
    const bool stopped = message.find(luaenv::kStopped) != std::string::npos;
    if (over || stopped) {
        Message m;
        m.kind = Kind::Timeout;
        m.component = component_;
        m.text = FromUtf8(message);
        send_(m);
    }
    Log("error: " + message + (trace.empty() ? "" : "\n" + trace));
    reply(false, {}, over || stopped ? L"timeout" : L"error");
    if (task->what == What::Main) mainError_ = FromUtf8(message);
    End(task);
}

void Runtime::End(Task *task) {
    lua_State *co = task->co;
    const int ref = task->ref;
    if (task->token) waiting_.erase(task->token);
    lua_closethread(co, state_->L());
    state_->Protected([ref](lua_State *L) { luaL_unref(L, LUA_REGISTRYINDEX, ref); });
    tasks_.erase(co);
}

void Runtime::Flush() {
    FlushBlock(Block::Store);
    FlushBlock(Block::Private);
}

void Runtime::FlushBlock(Block block) {
    expr::Value &snapshot = block == Block::Store ? store_ : priv_;
    // What the script was given: the store block as Feed and Store read it (defaults and all).
    const expr::Value given = block == Block::Store ? View(snapshot) : snapshot;
    std::vector<Change> changes;
    std::vector<std::pair<std::wstring, std::wstring>> problems;
    std::vector<std::pair<int, std::wstring>> putBack;  // (table, key) of changes that cannot be kept
    bool replaced = false;
    state_->Protected([&](lua_State *L) {
        std::set<std::wstring> seen;
        for (const auto &[ref, part] : Tables(block)) {
            if (ref == LUA_NOREF) {
                if (lua_getglobal(L, "Private") != LUA_TTABLE) {
                    lua_pop(L, 1);
                    replaced = true;
                    return;
                }
            } else {
                lua_rawgeti(L, LUA_REGISTRYINDEX, ref);
            }
            const int t = lua_gettop(L);
            lua_pushnil(L);
            while (lua_next(L, t)) {
                if (lua_type(L, -2) != LUA_TSTRING) {
                    problems.emplace_back(L"?", L"its keys are strings");
                    lua_pop(L, 1);
                    continue;
                }
                size_t n = 0;
                const char *k = lua_tolstring(L, -2, &n);
                const std::wstring key = FromUtf8(std::string_view(k, n));
                expr::Value v;
                std::wstring why;
                seen.insert(key);
                if (ToUtf8(key) != std::string(k, n)) {
                    problems.emplace_back(key, L"its keys are UTF-8 text");
                } else if (!luaenv::ToValue(L, -1, &v, &why)) {
                    problems.emplace_back(key, why);
                } else if (v.type() != expr::Value::Type::Nil && !luaenv::Same(FieldOf(given, key), v)) {
                    // Changed inside, after the write that set it was checked: checked again now.
                    if (block == Block::Store && !CheckWrite(part, key, &v, &why)) {
                        problems.emplace_back(key, why);
                        putBack.emplace_back(ref, key);
                    } else {
                        changes.push_back({key, false, std::move(v)});
                        unkept_.erase(key);
                    }
                }
                lua_pop(L, 1);
            }
            lua_pop(L, 1);
        }
        if (const expr::Table *was = given.table())
            for (const auto &[key, value] : was->fields)
                if (!seen.count(key)) changes.push_back({key, true, {}});
        // What could not be kept goes back to what it was.
        for (const auto &[ref, key] : putBack) {
            lua_rawgeti(L, LUA_REGISTRYINDEX, ref);
            const std::string k = ToUtf8(key);
            lua_pushlstring(L, k.data(), k.size());
            luaenv::Push(L, FieldOf(given, key));
            lua_rawset(L, -3);
            lua_pop(L, 1);
        }
    });
    if (replaced) {
        Log("Private stays a table -- set back to what was kept");
        SetBlock(block, snapshot);
        return;
    }
    for (const auto &[key, why] : problems) {
        const Part part = PartOf(key);
        const std::wstring said = std::wstring(block == Block::Private ? L"Private." : part == Part::Feed ? L"Feed." : part == Part::Store ? L"Store." : L"") + key;
        if (unkept_[said] == why) continue;
        unkept_[said] = why;
        Log(ToUtf8(said) + " cannot be kept: " + ToUtf8(why));
    }
    if (changes.empty()) return;
    snapshot = Applied(snapshot, changes);
    if (block == Block::Store && std::any_of(changes.begin(), changes.end(), [&](const Change &c) { return PartOf(c.key) == Part::Fetch; }))
        SetFetches();
    Message m;
    m.kind = Kind::Write;
    m.component = component_;
    m.block = block;
    m.changes = std::move(changes);
    send_(m);
}

std::vector<std::pair<int, Runtime::Part>> Runtime::Tables(Block block) const {
    if (block == Block::Store) return {{feedRef_, Part::Feed}, {storeRef_, Part::Store}, {fetchRef_, Part::Fetch}};
    return {{LUA_NOREF, Part::Store}};
}

Runtime::Part Runtime::PartOf(const std::wstring &key) const {
    if (decl_ && alc::FindModule(decl_->feed, key)) return Part::Feed;
    if (decl_ && alc::FindSource(*decl_, key)) return Part::Fetch;
    return Part::Store;
}

expr::Value Runtime::View(const expr::Value &block) const {
    if (!decl_) return block.table() ? block : EmptyTable();
    expr::Value feed, store;
    alc::SplitStore(*decl_, block, &feed, &store);
    auto t = std::make_shared<expr::Table>();
    for (const expr::Value *part : {&feed, &store})
        if (const expr::Table *p = part->table())
            for (const auto &[key, value] : p->fields) t->fields[key] = value;
    for (const alc::Source &src : decl_->sources) {
        const expr::Value entry = FieldOf(block, src.id);
        if (entry.table()) t->fields[src.id] = entry;
    }
    return expr::Value::Of(t);
}

bool Runtime::CheckWrite(Part part, const std::wstring &key, const expr::Value *value, std::wstring *why) const {
    // Without its component.alc (tests that start a script alone) nothing is checked here.
    if (!decl_) return true;
    if (part == Part::Fetch) {
        if (!alc::FindSource(*decl_, key)) return *why = L"there is no <fetch id=\"" + key + L"\">", false;
        return !value || value->table() ? true : (*why = key + L" is kept as a table", false);
    }
    if (part == Part::Feed) {
        const alc::FeedModule *m = alc::FindModule(decl_->feed, key);
        if (!m || m->kind == alc::ModuleKind::Note) return *why = L"the Feed has no module " + key, false;
        if (m->kind == alc::ModuleKind::Secret) return *why = L"Feed." + key + L" is a secret: read it as Secret." + key, false;
        if (m->kind == alc::ModuleKind::Host) return *why = L"Feed." + key + L" is filled in by the person on the Feed page alone", false;
        if (!value) return m->required ? (*why = L"Feed." + key + L" cannot be empty", false) : true;
        return alc::IsModuleValue(*m, *value, why);
    }
    if (const alc::Entry *e = alc::FindEntry(decl_->store, key)) return !value || alc::IsEntryValue(*e, *value, L"Store." + key, why);
    if (alc::FindSource(*decl_, key)) return *why = L"Store has no key " + key + L": " + key + L" is what <fetch id=\"" + key + L"\"> fetched, read as " + key, false;
    if (alc::FindModule(decl_->feed, key)) return *why = key + L" is a Feed module: write it as Feed." + key, false;
    return *why = L"Store has no key " + key + L": the component declares its keys in <store>", false;
}

void Runtime::SetBlock(Block block, const expr::Value &whole) {
    (block == Block::Store ? store_ : priv_) = whole.table() ? whole : EmptyTable();
    const expr::Value now = block == Block::Store ? View(store_) : priv_;
    state_->Protected([&](lua_State *L) {
        for (const auto &[ref, part] : Tables(block)) {
            if (ref == LUA_NOREF) {
                if (lua_getglobal(L, "Private") != LUA_TTABLE) {
                    lua_pop(L, 1);
                    lua_newtable(L);
                    lua_pushvalue(L, -1);
                    luaenv::SetGlobal(L, "Private");
                }
            } else {
                lua_rawgeti(L, LUA_REGISTRYINDEX, ref);
            }
            // Changed in place, so a script that holds the table sees it too.
            const int t = lua_gettop(L);
            std::vector<std::string> gone;
            lua_pushnil(L);
            while (lua_next(L, t)) {
                lua_pop(L, 1);
                if (lua_type(L, -1) != LUA_TSTRING || FieldOf(now, FromUtf8(lua_tostring(L, -1))).nil())
                    gone.push_back(lua_type(L, -1) == LUA_TSTRING ? lua_tostring(L, -1) : "");
            }
            for (const std::string &k : gone) {
                lua_pushlstring(L, k.data(), k.size());
                lua_pushnil(L);
                lua_rawset(L, t);
            }
            for (const auto &[key, value] : now.table()->fields) {
                if (block == Block::Store && part != PartOf(key)) continue;
                const std::string k = ToUtf8(key);
                lua_pushlstring(L, k.data(), k.size());
                luaenv::Push(L, value);
                lua_rawset(L, t);
            }
            lua_pop(L, 1);
        }
    });
    if (block == Block::Store) SetFetches();
}

void Runtime::SetFetches() {
    if (!decl_ || decl_->sources.empty()) return;
    expr::Value results, status;
    alc::FetchView(*decl_, store_, &results, &status);
    state_->Protected([&](lua_State *L) {
        // Fetch.<id>: how fetching went, and of(instance), one placement's result.
        lua_createtable(L, 0, (int)decl_->sources.size());
        for (const alc::Source &src : decl_->sources) {
            const std::string id = ToUtf8(src.id);
            luaenv::Push(L, FieldOf(status, src.id).table() ? FieldOf(status, src.id) : EmptyTable());
            lua_pushlstring(L, id.data(), id.size());
            lua_pushcclosure(L, &Runtime::FetchOf, 1);
            lua_setfield(L, -2, "of");
            lua_setfield(L, -2, id.c_str());
            // The result by its id; nil for one made once per setting, which is each placement's.
            luaenv::Push(L, FieldOf(results, src.id));
            luaenv::SetGlobal(L, id.c_str());
        }
        luaenv::SetGlobal(L, "Fetch");
    });
}

void Runtime::SetInstances(const std::vector<Instance> &instances) {
    instances_ = instances;
    state_->Protected([this](lua_State *L) {
        lua_createtable(L, (int)instances_.size(), 0);
        for (size_t i = 0; i < instances_.size(); ++i) {
            PushInstance(L, instances_[i]);
            lua_rawseti(L, -2, (lua_Integer)(i + 1));
        }
        luaenv::SetGlobal(L, "Instances");
    });
}

void Runtime::Handlers(std::vector<int> &list, What what, const std::function<int(lua_State *)> &push) {
    const std::vector<int> refs = list;
    for (int ref : refs)
        Run(what, 0, [&](lua_State *L) {
            lua_rawgeti(L, LUA_REGISTRYINDEX, ref);
            return push(L);
        });
}

void Runtime::Take(const Message &m) {
    if (!started_) return;
    switch (m.kind) {
        case Kind::Instances:
            SetInstances(m.instances);
            Handlers(onInstances_, What::Instances, [](lua_State *L) {
                lua_getglobal(L, "Instances");
                return 1;
            });
            break;
        case Kind::Call: {
            const std::string name = ToUtf8(m.function);
            const bool started = Run(What::Call, m.id, [&](lua_State *L) -> int {
                if (lua_getglobal(L, "Service") != LUA_TTABLE) return -1;
                lua_getfield(L, -1, name.c_str());
                lua_remove(L, -2);
                if (!lua_isfunction(L, -1)) return -1;
                for (const expr::Value &v : m.values) luaenv::Push(L, v);
                const auto caller = std::find_if(instances_.begin(), instances_.end(), [&](const Instance &i) { return i.id == m.caller; });
                if (caller != instances_.end()) PushInstance(L, *caller);
                else lua_pushnil(L);
                return (int)m.values.size() + 1;
            });
            if (!started) {
                Log("service." + name + " is not a function of this backend");
                Message r;
                r.kind = Kind::Reply;
                r.component = component_;
                r.id = m.id;
                r.ok = false;
                r.text = L"undefined";
                send_(r);
            }
            break;
        }
        case Kind::Changed: {
            expr::Value &snapshot = m.block == Block::Store ? store_ : priv_;
            snapshot = Applied(snapshot, m.changes);
            SetBlock(m.block, snapshot);
            if (m.from == Source::Backend || m.block != Block::Store || m.changes.empty()) break;
            std::vector<std::string> keys;
            for (const Change &c : m.changes) keys.push_back(ToUtf8(c.key));
            const char *from = m.from == Source::Feed ? "page" : m.from == Source::Screen ? "screen" : "push";
            Handlers(onChange_, What::Change, [&](lua_State *L) {
                lua_createtable(L, (int)keys.size(), 0);
                for (size_t i = 0; i < keys.size(); ++i) {
                    lua_pushlstring(L, keys[i].data(), keys[i].size());
                    lua_rawseti(L, -2, (lua_Integer)(i + 1));
                }
                lua_pushstring(L, from);
                return 2;
            });
            break;
        }
        case Kind::Push: {
            const std::string name = ToUtf8(m.function);
            const expr::Value value = m.values.empty() ? expr::Value() : m.values[0];
            if (!listens_.count(name)) break;
            // channels.<name> follows, whether or not anything listens to it.
            state_->Protected([&](lua_State *L) {
                if (lua_getglobal(L, "channels") == LUA_TTABLE) {
                    luaenv::Push(L, value);
                    lua_setfield(L, -2, name.c_str());
                }
                lua_pop(L, 1);
            });
            const auto it = onPush_.find(name);
            if (it == onPush_.end()) break;
            Handlers(it->second, What::Push, [&](lua_State *L) {
                luaenv::Push(L, value);
                lua_pushlstring(L, name.data(), name.size());
                return 2;
            });
            break;
        }
        case Kind::Refused:
            Log(std::string("the service did not keep a write to ") + BlockName(m.block) + ": " + ToUtf8(m.text));
            SetBlock(m.block, m.whole);
            break;
        case Kind::Fetched:
        case Kind::WsMessage:
        case Kind::WsClosed:
        case Kind::Secrets: TakeNetwork(m); break;
        default: break;
    }
}

void Runtime::Advance() {
    if (!started_) return;
    Deliver();
    // Handlers whose wait is over, in the order their waits ended.
    while (!finished_.empty()) {
        const auto first = finished_.begin();
        const uint64_t token = first->first;
        const std::vector<expr::Value> results = std::move(first->second);
        finished_.erase(first);
        const auto it = waiting_.find(token);
        if (it == waiting_.end()) continue;
        Task *task = it->second;
        waiting_.erase(it);
        task->token = 0;
        const auto body = bodies_.find(token);
        bool pushed = state_->Protected([&](lua_State *L) {
            for (const expr::Value &v : results) luaenv::Push(L, v);
            // A binary body goes in as the bytes it is, which no value of AnimeLogon's holds.
            if (body != bodies_.end() && !results.empty() && results[0].table()) {
                const int first = lua_gettop(L) - (int)results.size() + 1;
                lua_pushlstring(L, body->second.data(), body->second.size());
                lua_setfield(L, first, "body");
            }
            if (!lua_checkstack(task->co, (int)results.size() + 1)) luaL_error(L, "the handler's stack is full");
            lua_xmove(L, task->co, (int)results.size());
        });
        if (body != bodies_.end()) bodies_.erase(body);
        if (!pushed) {
            Log("a handler's wait ended with more than it could take -- it is ended");
            End(task);
            continue;
        }
        Step(task, (int)results.size());
    }
    const double now = clock_();
    std::vector<uint64_t> due;
    for (const Timer &t : timers_)
        if (t.due <= now) due.push_back(t.id);
    for (uint64_t id : due) {
        const auto it = std::find_if(timers_.begin(), timers_.end(), [&](const Timer &t) { return t.id == id; });
        if (it == timers_.end()) continue;
        const int ref = it->ref;
        const bool once = it->period <= 0;
        if (once) {
            timers_.erase(it);
        } else {
            it->due += it->period;
            if (it->due <= now) it->due = now + it->period;  // fallen behind: not caught up all at once
        }
        Run(What::Timer, 0, [ref](lua_State *L) {
            lua_rawgeti(L, LUA_REGISTRYINDEX, ref);
            return 0;
        });
        if (once) state_->Protected([ref](lua_State *L) { luaL_unref(L, LUA_REGISTRYINDEX, ref); });
    }
}

double Runtime::Due() const {
    if (!finished_.empty()) return 0;
    for (const auto &[id, s] : sockets_)
        if (s.onMessage && !s.backlog.empty()) return 0;
    double soonest = -1;
    const double now = clock_();
    for (const Timer &t : timers_) {
        const double in = std::max(0.0, t.due - now);
        if (soonest < 0 || in < soonest) soonest = in;
    }
    return soonest;
}

void Runtime::Stop() {
    if (started_) Handlers(onStop_, What::Stop, [](lua_State *) { return 0; });
    Message m;
    m.kind = Kind::Stopped;
    m.component = component_;
    send_(m);
}

void Runtime::AddWaiting(const char *name, std::function<void(uint64_t, const std::vector<expr::Value> &)> begin) {
    waits_.push_back(std::make_unique<std::function<void(uint64_t, const std::vector<expr::Value> &)>>(std::move(begin)));
    void *function = waits_.back().get();
    state_->Protected([&](lua_State *L) {
        lua_pushlightuserdata(L, function);
        lua_pushcclosure(L, &Runtime::Waiting, 1);
        luaenv::SetGlobal(L, name);
    });
}

void Runtime::Finish(uint64_t token, const std::vector<expr::Value> &results) {
    if (waiting_.count(token)) finished_[token] = results;
}

int Runtime::Waiting(lua_State *L) {
    Runtime *r = Of(L);
    const auto it = r->tasks_.find(L);
    if (it == r->tasks_.end() || !lua_isyieldable(L))
        return luaL_error(L, "this waits, so it is called from a handler, not from a coroutine of the script's own");
    if (r->waiting_.size() >= kMaxWaiting) return luaL_error(L, "too many handlers are waiting");
    std::vector<expr::Value> args;
    for (int i = 1; i <= lua_gettop(L); ++i) {
        expr::Value v;
        std::wstring why;
        if (!luaenv::ToValue(L, i, &v, &why)) return luaL_error(L, "argument %d: %s", i, ToUtf8(why).c_str());
        args.push_back(std::move(v));
    }
    const uint64_t token = ++r->token_;
    it->second->token = token;
    r->waiting_[token] = it->second.get();
    const auto *begin = static_cast<const std::function<void(uint64_t, const std::vector<expr::Value> &)> *>(lua_touserdata(L, lua_upvalueindex(1)));
    (*begin)(token, args);
    return lua_yield(L, 0);
}

int Runtime::Every(lua_State *L) { return Of(L)->AddTimerFrom(L, true); }
int Runtime::After(lua_State *L) { return Of(L)->AddTimerFrom(L, false); }

int Runtime::AddTimerFrom(lua_State *L, bool repeat) {
    const double asked = luaL_checknumber(L, 1);
    luaL_checktype(L, 2, LUA_TFUNCTION);
    if (!(asked == asked)) return luaL_argerror(L, 1, "a number of seconds");
    if (timers_.size() >= kMaxTimers) return luaL_error(L, "a backend has at most %d timers", (int)kMaxTimers);
    const double seconds = std::max(kShortestTimer, asked);
    lua_settop(L, 2);
    Timer t;
    t.id = ++timerId_;
    t.ref = luaL_ref(L, LUA_REGISTRYINDEX);
    t.due = clock_() + seconds;
    t.period = repeat ? seconds : 0;
    timers_.push_back(t);
    return 0;
}

int Runtime::AddHandler(lua_State *L, std::vector<int> &list, const char *name) {
    luaL_checktype(L, 1, LUA_TFUNCTION);
    if (list.size() >= kMaxHandlers) return luaL_error(L, "%s takes at most %d functions", name, (int)kMaxHandlers);
    lua_settop(L, 1);
    list.push_back(luaL_ref(L, LUA_REGISTRYINDEX));
    return 0;
}

int Runtime::OnChange(lua_State *L) {
    Runtime *r = Of(L);
    return r->AddHandler(L, r->onChange_, "onChange");
}
int Runtime::OnInstances(lua_State *L) {
    Runtime *r = Of(L);
    return r->AddHandler(L, r->onInstances_, "onInstances");
}
int Runtime::OnStop(lua_State *L) {
    Runtime *r = Of(L);
    return r->AddHandler(L, r->onStop_, "onStop");
}

int Runtime::Signal(lua_State *L) {
    Runtime *r = Of(L);
    size_t length = 0;
    const char *text = luaL_checklstring(L, 1, &length);
    const std::wstring name = FromUtf8(std::string_view(text, length));
    if (!expr::IsName(name) || name.size() > 64) return luaL_argerror(L, 1, "a signal's name: a Lua name");
    expr::Value value;
    std::wstring why;
    if (!luaenv::ToValue(L, 2, &value, &why)) return luaL_argerror(L, 2, ToUtf8(why).c_str());
    // For one placement (a table of instances, or its id), or for all of them.
    std::wstring id, theme;
    if (lua_type(L, 3) == LUA_TTABLE) {
        if (lua_getfield(L, 3, "id") == LUA_TSTRING) id = FromUtf8(lua_tostring(L, -1));
        if (lua_getfield(L, 3, "theme") == LUA_TSTRING) theme = FromUtf8(lua_tostring(L, -1));
        lua_pop(L, 2);
        if (id.empty()) return luaL_argerror(L, 3, "a placement, as instances has them");
    } else if (lua_type(L, 3) == LUA_TSTRING) {
        id = FromUtf8(lua_tostring(L, 3));
    } else if (!lua_isnoneornil(L, 3)) {
        return luaL_argerror(L, 3, "a placement, its id, or nil for every placement");
    }
    // Held to a pace: the lock screen is not flooded.
    const double now = r->clock_();
    if (now - r->signalsSince_ >= 1.0) {
        r->signalsSince_ = now;
        r->signalled_ = 0;
    }
    if (++r->signalled_ > kMaxSignalsPerSecond) {
        if (r->signalled_ == kMaxSignalsPerSecond + 1) r->Log("more signals than 20 in a second are left out");
        return 0;
    }
    Message m;
    m.kind = Kind::Signal;
    m.component = r->component_;
    m.function = name;
    m.values = {std::move(value)};
    m.caller = id;
    m.text = theme;
    if (Encode(m).size() > kMaxSignalBytes) return luaL_argerror(L, 2, "too large for a signal");
    // Sent at the end of the run, after what it wrote: a frontend hearing it sees the store as new.
    r->signals_.push_back(std::move(m));
    return 0;
}

int Runtime::OnPush(lua_State *L) {
    Runtime *r = Of(L);
    const std::string name = luaL_checkstring(L, 1);
    luaL_checktype(L, 2, LUA_TFUNCTION);
    if (!r->listens_.count(name))
        return luaL_error(L, "the component does not listen on the channel %s: declare <channel listen=\"%s\">", name.c_str(), name.c_str());
    if (r->pushHandlers_ >= kMaxHandlers) return luaL_error(L, "on_push takes at most %d functions", (int)kMaxHandlers);
    lua_settop(L, 2);
    r->onPush_[name].push_back(luaL_ref(L, LUA_REGISTRYINDEX));
    ++r->pushHandlers_;
    return 0;
}

int Runtime::Emit(lua_State *L) {
    Runtime *r = Of(L);
    const std::string name = luaL_checkstring(L, 1);
    if (!r->emits_.count(name))
        return luaL_error(L, "the component does not emit on the channel %s: declare <channel emit=\"%s\">", name.c_str(), name.c_str());
    expr::Value value;
    std::wstring why;
    if (!lua_isnoneornil(L, 2) && !luaenv::ToValue(L, 2, &value, &why))
        return luaL_error(L, "an event's value is data: %s", ToUtf8(why).c_str());
    if (r->emitted_.size() >= kMaxEmits) return luaL_error(L, "a backend emits at most %d events at a time", (int)kMaxEmits);
    Message m;
    m.kind = Kind::Emit;
    m.component = r->component_;
    m.function = FromUtf8(name);
    m.values = {value};
    r->emitted_.push_back(std::move(m));
    lua_pushboolean(L, 1);
    return 1;
}

int Runtime::Offline(lua_State *L) {
    lua_pushnil(L);
    lua_pushliteral(L, "offline");
    return 2;
}

int Runtime::Picture(lua_State *L) {
    Runtime *r = Of(L);
    size_t n = 0;
    const char *bytes = luaL_checklstring(L, 1, &n);
    lua_Integer side = alc::kDefaultPictureSide;
    if (!lua_isnoneornil(L, 2)) {
        side = luaL_checkinteger(L, 2);
        if (side < 16 || side > alc::kMaxPictureSide) return luaL_argerror(L, 2, "the longer side, from 16 to 1024 pixels");
    }
    auto refuse = [L](const std::string &why) {
        lua_pushnil(L);
        lua_pushlstring(L, why.data(), why.size());
        return 2;
    };
    if (r->madePictures_ >= kMaxPicturesPerRun) return refuse("more than 24 pictures in one run");
    // Decoded here, in the sandbox, by the decoder an imported image goes through; what leaves is
    // pixels.
    image::Picture p;
    std::wstring why;
    if (image::DecodeImage(reinterpret_cast<const uint8_t *>(bytes), n, (int)side, &p, &why, kMaxPictureSourcePixels) != image::Status::Ok)
        return refuse("not a picture it can read: the image " + ToUtf8(why));
    const std::vector<uint8_t> file = bitmap::BuildPremultiplied(p.width, p.height, p.bgra.data(), p.bgra.size());
    if (file.size() != bitmap::kHeaderBytes + p.bgra.size()) return refuse("the picture could not be kept");
    // Its id from the pixels as kept (each colour held at most its alpha), as the service reads them.
    const uint64_t id = data::PictureId(p.width, p.height, file.data() + bitmap::kHeaderBytes, p.bgra.size());
    ++r->madePictures_;
    Message m;
    m.kind = Kind::Picture;
    m.component = r->component_;
    m.text = Format(L"%016llx", (unsigned long long)id);
    m.bytes.assign(file.begin(), file.end());
    r->pictures_.push_back(std::move(m));
    const std::string value = ToUtf8(alc::DataPictureValue(L"picture", id));
    lua_pushlstring(L, value.data(), value.size());
    lua_pushinteger(L, p.width);
    lua_pushinteger(L, p.height);
    return 3;
}

// The sources as AnimeLogon's program for them fetches them now: for each, what it is, the fields it
// keeps, and its fetches -- one, or one for each different value its placements' settings put in --
// each with its address and headers, or why it cannot be fetched.
int Runtime::Requests(lua_State *L) {
    Runtime *r = Of(L);
    static const char *const kKinds[] = {"json", "text", "xml", "rss", "ics", "image"};
    auto text = [L](const std::wstring &s) {
        const std::string u = ToUtf8(s);
        lua_pushlstring(L, u.data(), u.size());
    };
    lua_createtable(L, (int)r->sources_.size(), 0);
    for (size_t i = 0; i < r->sources_.size(); ++i) {
        const alc::Source &s = r->sources_[i];
        lua_createtable(L, 0, 10);
        text(s.id);
        lua_setfield(L, -2, "id");
        lua_pushstring(L, kKinds[(int)s.kind]);
        lua_setfield(L, -2, "kind");
        lua_pushnumber(L, s.every);
        lua_setfield(L, -2, "every");
        lua_pushinteger(L, (lua_Integer)s.items);
        lua_setfield(L, -2, "items");
        lua_pushinteger(L, (lua_Integer)s.chars);
        lua_setfield(L, -2, "chars");
        lua_pushinteger(L, s.days);
        lua_setfield(L, -2, "days");
        lua_pushinteger(L, s.size);
        lua_setfield(L, -2, "size");
        lua_pushboolean(L, alc::UsesSettings(s));
        lua_setfield(L, -2, "keyed");
        // The Feed modules its address and headers read, so that a change of one fetches it again.
        std::set<std::wstring> feeds;
        for (const alc::SourcePart &p : s.address)
            if (p.kind == alc::SourcePart::Kind::Feed) feeds.insert(p.text);
        for (const auto &[name, value] : s.headers)
            for (const alc::SourcePart &p : value)
                if (p.kind == alc::SourcePart::Kind::Feed) feeds.insert(p.text);
        lua_createtable(L, 0, (int)feeds.size());
        for (const std::wstring &f : feeds) {
            text(f);
            lua_pushboolean(L, 1);
            lua_rawset(L, -3);
        }
        lua_setfield(L, -2, "feeds");
        // Its fetches: one for each key among the placements, or a single one.
        std::vector<std::pair<std::wstring, expr::Value>> wanted;
        if (alc::UsesSettings(s)) {
            for (const Instance &inst : r->instances_) {
                const std::wstring key = alc::SourceKey(s, inst.settings);
                if (std::none_of(wanted.begin(), wanted.end(), [&](const auto &w) { return w.first == key; })) wanted.emplace_back(key, inst.settings);
            }
        } else {
            wanted.emplace_back(L"", r->instances_.empty() ? EmptyTable() : r->instances_.front().settings);
        }
        lua_createtable(L, (int)wanted.size(), 0);
        for (size_t v = 0; v < wanted.size(); ++v) {
            lua_createtable(L, 0, 4);
            if (!wanted[v].first.empty()) {
                text(wanted[v].first);
                lua_setfield(L, -2, "key");
            }
            std::wstring url, why;
            std::vector<std::pair<std::wstring, std::wstring>> headers;
            if (alc::ExpandSource(s, wanted[v].second, r->store_, &url, &headers, &why)) {
                text(url);
                lua_setfield(L, -2, "url");
                lua_createtable(L, 0, (int)headers.size());
                for (const auto &[name, value] : headers) {
                    text(name);
                    text(value);
                    lua_rawset(L, -3);
                }
                lua_setfield(L, -2, "headers");
            } else {
                text(why);
                lua_setfield(L, -2, "error");
            }
            lua_rawseti(L, -2, (lua_Integer)(v + 1));
        }
        lua_setfield(L, -2, "fetches");
        lua_rawseti(L, -2, (lua_Integer)(i + 1));
    }
    return 1;
}

// fits(value): whether a fetch's result fits what the store keeps (componentdata.h), with why not.
int Runtime::Fits(lua_State *L) {
    expr::Value v;
    std::wstring why;
    if (!luaenv::ToValue(L, 1, &v, &why) || !componentdata::IsValue(v, &why)) {
        lua_pushboolean(L, 0);
        const std::string w = ToUtf8(why);
        lua_pushlstring(L, w.data(), w.size());
        return 2;
    }
    auto t = std::make_shared<expr::Table>();
    t->fields[L"value"] = v;
    if (componentdata::Serialize(expr::Value::Of(t)).empty()) {
        lua_pushboolean(L, 0);
        lua_pushstring(L, "it is larger than the store keeps");
        return 2;
    }
    lua_pushboolean(L, 1);
    return 1;
}

// Fetch.<id>.of(instance) (upvalue: the id): the result the placement reads -- an entry of Instances,
// or its id; nil while there is none.
int Runtime::FetchOf(lua_State *L) {
    Runtime *r = Of(L);
    const std::wstring id = FromUtf8(lua_tostring(L, lua_upvalueindex(1)));
    std::wstring which;
    if (lua_type(L, 1) == LUA_TTABLE) {
        lua_getfield(L, 1, "id");
        if (lua_type(L, -1) == LUA_TSTRING) which = FromUtf8(lua_tostring(L, -1));
        lua_pop(L, 1);
    } else if (lua_type(L, 1) == LUA_TSTRING) {
        which = FromUtf8(lua_tostring(L, 1));
    } else {
        return luaL_argerror(L, 1, "an instance, as Instances lists them, or its id");
    }
    const alc::Source *src = r->decl_ ? alc::FindSource(*r->decl_, id) : nullptr;
    const auto inst = std::find_if(r->instances_.begin(), r->instances_.end(), [&](const Instance &i) { return i.id == which; });
    if (!src || inst == r->instances_.end()) {
        lua_pushnil(L);
        return 1;
    }
    expr::Value entry = FieldOf(r->store_, id);
    if (alc::UsesSettings(*src)) entry = FieldOf(entry, alc::SourceKey(*src, inst->settings));
    luaenv::Push(L, FieldOf(entry, L"value"));
    return 1;
}

bool Runtime::StartSources() {
    std::string why;
    int chunk = LUA_NOREF;
    if (!state_->Load(kSourcesScript, "=sources", 1, &why, &chunk)) {
        mainError_ = FromUtf8(why);
        return false;
    }
    Run(What::Main, 0, [this, chunk](lua_State *L) {
        lua_rawgeti(L, LUA_REGISTRYINDEX, chunk);
        lua_pushcfunction(L, &Runtime::Requests);
        lua_pushcfunction(L, &Runtime::Picture);
        luaenv::PushChecked(L, fetchRef_, &fetchCheck_, "the fetches");
        lua_pushcfunction(L, &Runtime::Fits);
        return 4;
    });
    state_->Protected([chunk](lua_State *L) { luaL_unref(L, LUA_REGISTRYINDEX, chunk); });
    return mainError_.empty();
}

// --- the network (fetch, ws.connect) -------------------------------------------------------------

namespace {

// What a request that never left answers: nil, why, detail.
std::vector<expr::Value> Failure(const wchar_t *why, const std::wstring &detail) {
    return {expr::Value(), expr::Value::String(why), expr::Value::String(detail)};
}

constexpr size_t kMaxSent = 1024 * 1024;  // characters a socket's :send takes at once

// ws.connect as the script sees it, around the functions the runtime gives it: the connection is a
// plain table whose methods name the socket by its number.
const char kSocketScript[] = R"lua(
local open, send, close, on = ...
ws.connect = function(url, options)
  local id, why, detail = open(url, options)
  if not id then return nil, why, detail end
  local c = {}
  function c:send(text) return send(id, text) end
  function c:close() return close(id) end
  function c:on_message(fn) return on(id, "message", fn) end
  function c:on_close(fn) return on(id, "close", fn) end
  return c
end
)lua";

}  // namespace

void Runtime::PushWaiting(lua_State *L, std::function<void(uint64_t, const std::vector<expr::Value> &)> begin) {
    waits_.push_back(std::make_unique<std::function<void(uint64_t, const std::vector<expr::Value> &)>>(std::move(begin)));
    lua_pushlightuserdata(L, waits_.back().get());
    lua_pushcclosure(L, &Runtime::Waiting, 1);
}

void Runtime::SetSecrets(const std::vector<std::wstring> &names) {
    secrets_ = names;
    state_->Protected([&](lua_State *L) {
        if (lua_getglobal(L, "secret") != LUA_TTABLE) {
            lua_pop(L, 1);
            lua_newtable(L);
            lua_pushvalue(L, -1);
            luaenv::SetGlobal(L, "secret");
        }
        // In place, so a script that holds the table sees it change.
        const int t = lua_gettop(L);
        lua_pushnil(L);
        while (lua_next(L, t)) {
            lua_pop(L, 1);
            lua_pushvalue(L, -1);
            lua_pushnil(L);
            lua_rawset(L, t);
        }
        for (const std::wstring &name : names) {
            const std::string n = ToUtf8(name);
            lua_pushlstring(L, n.data(), n.size());
            lua_pushboolean(L, 1);
            lua_rawset(L, t);
        }
        lua_pop(L, 1);
    });
}

void Runtime::OpenNetwork() {
    // The arguments' shape; the rest is the network process's to check.
    auto shaped = [](const std::vector<expr::Value> &args, const wchar_t *what, std::wstring *why) {
        if (args.empty() || args[0].type() != expr::Value::Type::String) {
            *why = std::wstring(what) + L" takes an address";
            return false;
        }
        if (args.size() > 1 && !args[1].nil() && !args[1].table()) {
            *why = std::wstring(what) + L"'s options are a table";
            return false;
        }
        if (args.size() > 2) {
            *why = std::wstring(what) + L" takes an address and options";
            return false;
        }
        return true;
    };
    std::string why;
    if (!state_->Protected(
            [&](lua_State *L) {
                PushWaiting(L, [this, shaped](uint64_t token, const std::vector<expr::Value> &args) {
                    std::wstring problem;
                    if (!shaped(args, L"fetch", &problem)) return Finish(token, Failure(L"invalid", problem));
                    Message m;
                    m.kind = Kind::Fetch;
                    m.component = component_;
                    m.id = token;
                    m.text = args[0].string();
                    if (args.size() > 1 && args[1].table()) {
                        m.values.push_back(args[1]);
                        const expr::Value binary = args[1].table()->Field(L"binary");
                        if (binary.type() == expr::Value::Type::Boolean && binary.boolean()) binary_.insert(token);
                    }
                    send_(m);
                });
                luaenv::SetGlobal(L, "fetch");
            },
            &why))
        Log("fetch could not be set up: " + why);
    // ws.connect: the wrapper script, run once with the four functions it closes over.
    int chunk = LUA_NOREF;
    if (!state_->Load(kSocketScript, "=ws", 1, &why, &chunk)) {
        Log("ws.connect could not be set up: " + why);
        return;
    }
    if (!state_->Protected(
            [&](lua_State *L) {
                lua_rawgeti(L, LUA_REGISTRYINDEX, chunk);
                PushWaiting(L, [this, shaped](uint64_t token, const std::vector<expr::Value> &args) {
                    std::wstring problem;
                    if (!shaped(args, L"ws.connect", &problem)) return Finish(token, Failure(L"invalid", problem));
                    if (sockets_.size() >= kMaxSockets) return Finish(token, Failure(L"busy", L"a backend has at most 8 sockets"));
                    sockets_[token] = Socket{};
                    Message m;
                    m.kind = Kind::WsOpen;
                    m.component = component_;
                    m.id = token;
                    m.text = args[0].string();
                    if (args.size() > 1 && args[1].table()) m.values.push_back(args[1]);
                    send_(m);
                });
                lua_pushcfunction(L, &Runtime::SocketSend);
                lua_pushcfunction(L, &Runtime::SocketClose);
                lua_pushcfunction(L, &Runtime::SocketOn);
                lua_call(L, 4, 0);
            },
            &why))
        Log("ws.connect could not be set up: " + why);
    state_->Protected([chunk](lua_State *L) { luaL_unref(L, LUA_REGISTRYINDEX, chunk); });
}

void Runtime::TakeNetwork(const Message &m) {
    switch (m.kind) {
        case Kind::Fetched: {
            const auto s = sockets_.find(m.id);
            if (s != sockets_.end() && !s->second.open) {
                // The answer to ws.connect: the socket's number for the script's wrapper to keep.
                const bool ok = !m.values.empty() && !m.values[0].nil();
                if (!ok) {
                    sockets_.erase(s);
                    Finish(m.id, m.values);
                } else if (!waiting_.count(m.id)) {
                    // Whoever waited for it is gone (it ran past its budget): nobody will use it.
                    Forget(m.id);
                } else {
                    s->second.open = true;
                    Finish(m.id, {expr::Value::Number((double)m.id)});
                }
                break;
            }
            // The body of a binary fetch came apart, as bytes.
            if (binary_.erase(m.id) && !m.values.empty() && m.values[0].table() && waiting_.count(m.id)) bodies_[m.id] = m.bytes;
            Finish(m.id, m.values);
            break;
        }
        case Kind::WsMessage: {
            const auto s = sockets_.find(m.id);
            if (s == sockets_.end() || !s->second.open) break;
            if (s->second.backlog.size() < kMaxSocketBacklog) s->second.backlog.push_back(m.text);
            Deliver();
            break;
        }
        case Kind::WsClosed: {
            const auto s = sockets_.find(m.id);
            if (s == sockets_.end() || !s->second.open) break;
            Deliver();
            // Closed on the other side: nothing more goes to it, and nobody needs telling it closed.
            const auto still = sockets_.find(m.id);
            if (still == sockets_.end()) break;
            still->second.open = false;
            const int handler = still->second.onClose;
            const std::string why = ToUtf8(m.text);
            if (handler)
                Run(What::Socket, 0, [&](lua_State *L) {
                    lua_rawgeti(L, LUA_REGISTRYINDEX, handler);
                    lua_pushlstring(L, why.data(), why.size());
                    return 1;
                });
            // Run may have closed it already, from the handler.
            if (sockets_.count(m.id)) Forget(m.id);
            break;
        }
        case Kind::Secrets: SetSecrets(m.secrets); break;
        default: break;
    }
}

void Runtime::Deliver() {
    std::vector<uint64_t> ids;
    for (const auto &[id, s] : sockets_)
        if (s.open && s.onMessage && !s.backlog.empty()) ids.push_back(id);
    for (uint64_t id : ids) {
        for (;;) {
            const auto s = sockets_.find(id);
            if (s == sockets_.end() || !s->second.onMessage || s->second.backlog.empty()) break;
            const std::string text = ToUtf8(s->second.backlog.front());
            s->second.backlog.erase(s->second.backlog.begin());
            const int handler = s->second.onMessage;
            Run(What::Socket, 0, [&](lua_State *L) {
                lua_rawgeti(L, LUA_REGISTRYINDEX, handler);
                lua_pushlstring(L, text.data(), text.size());
                return 1;
            });
        }
    }
}

void Runtime::Forget(uint64_t socket) {
    const auto s = sockets_.find(socket);
    if (s == sockets_.end()) return;
    const int refs[] = {s->second.onMessage, s->second.onClose};
    const bool open = s->second.open;
    sockets_.erase(s);
    state_->Protected([&](lua_State *L) {
        for (int ref : refs)
            if (ref) luaL_unref(L, LUA_REGISTRYINDEX, ref);
    });
    if (!open) return;
    Message m;
    m.kind = Kind::WsClose;
    m.component = component_;
    m.id = socket;
    send_(m);
}

int Runtime::SocketSend(lua_State *L) {
    Runtime *r = Of(L);
    const uint64_t id = (uint64_t)luaL_checkinteger(L, 1);
    size_t n = 0;
    const char *text = luaL_checklstring(L, 2, &n);
    const auto s = r->sockets_.find(id);
    if (s == r->sockets_.end() || !s->second.open) {
        lua_pushnil(L);
        lua_pushliteral(L, "closed");
        return 2;
    }
    if (n > kMaxSent) return luaL_argerror(L, 2, "at most 1 MiB at once");
    const std::wstring wide = FromUtf8(std::string_view(text, n));
    if (ToUtf8(wide) != std::string(text, n)) return luaL_argerror(L, 2, "text in UTF-8");
    Message m;
    m.kind = Kind::WsSend;
    m.component = r->component_;
    m.id = id;
    m.text = wide;
    r->send_(m);
    lua_pushboolean(L, 1);
    return 1;
}

int Runtime::SocketClose(lua_State *L) {
    Runtime *r = Of(L);
    r->Forget((uint64_t)luaL_checkinteger(L, 1));
    return 0;
}

int Runtime::SocketOn(lua_State *L) {
    Runtime *r = Of(L);
    const uint64_t id = (uint64_t)luaL_checkinteger(L, 1);
    const std::string kind = luaL_checkstring(L, 2);
    luaL_checktype(L, 3, LUA_TFUNCTION);
    if (kind != "message" && kind != "close") return luaL_argerror(L, 2, "\"message\" or \"close\"");
    const auto s = r->sockets_.find(id);
    if (s == r->sockets_.end()) return 0;  // closed: nothing more will come
    lua_settop(L, 3);
    const int ref = luaL_ref(L, LUA_REGISTRYINDEX);
    int &slot = kind == "message" ? s->second.onMessage : s->second.onClose;
    if (slot) luaL_unref(L, LUA_REGISTRYINDEX, slot);
    slot = ref;
    // What came before it had a handler goes to it once this run is over (Advance), not inside it.
    return 0;
}

}  // namespace animelogon::backend
