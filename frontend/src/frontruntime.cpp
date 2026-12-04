#include "animelogon/frontruntime.h"

#include <algorithm>
#include <cmath>
#include <set>
#include <tuple>

#include "lauxlib.h"
#include "lua.h"

#include "animelogon/alc.h"
#include "animelogon/text.h"

namespace animelogon::front {
namespace {

const char *const kRuntimeKey = "animelogon.frontend";
const char *const kNextKey = "animelogon.next";
constexpr size_t kMaxReason = 200;   // characters of a failed call's reason
// Room a Vars or Keep leaves in a message for everything around its values.
constexpr size_t kMessageRoom = 4096;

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

expr::Value EmptyTable() { return expr::Value::Of(std::make_shared<expr::Table>()); }

expr::Value SessionValue(bool locked, const std::wstring &user) {
    auto t = std::make_shared<expr::Table>();
    t->fields[L"state"] = expr::Value::String(locked ? L"locked" : L"startup");
    if (locked && !user.empty()) t->fields[L"user"] = expr::Value::String(user);
    return expr::Value::Of(std::move(t));
}

expr::Value FieldOf(const expr::Value &table, const std::wstring &name) {
    const expr::Table *t = table.table();
    if (!t) return {};
    const auto it = t->fields.find(name);
    return it == t->fields.end() ? expr::Value() : it->second;
}

// The words a read-only table's writes fail with.
std::string ReadOnlyWords(const std::string &name) {
    if (name == "Feed" || name == "Store")
        return name + " is read-only in the frontend script: call the backend (Service.name) to change it";
    if (name == "Settings") return "Settings is read-only: the person sets them on the theme page";
    if (name == "Service") return "Service holds the backend's functions: the frontend script calls them, it does not set them";
    return name + " is read-only: it is what AnimeLogon reads";
}

}  // namespace

struct Runtime::Task {
    lua_State *co = nullptr;
    int ref = LUA_NOREF;
    bool main = false;
    uint64_t token = 0;  // the call it waits for; 0 while it runs
};

Runtime::Runtime(uint32_t instance, std::function<void(const Message &)> send, std::function<double()> clock, Watch *watch)
    : instance_(instance), send_(std::move(send)), clock_(clock ? std::move(clock) : std::function<double()>(SteadySeconds)), watch_(watch) {}

Runtime::~Runtime() {
    if (watch_ && watch_->state.load() == state_.get()) watch_->state = nullptr;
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
        cut.instance = instance_;
        cut.text = L"(more lines from this run are left out)";
        send_(cut);
        return;
    }
    Message m;
    m.kind = Kind::Log;
    m.instance = instance_;
    m.text = FromUtf8(line);
    if (m.text.size() > kMaxText) m.text.resize(kMaxText);
    send_(m);
}

void Runtime::Proxy(const char *name, const expr::Value &backing) {
    state_->Protected([&](lua_State *L) {
        lua_newtable(L);                    // the table the script sees
        lua_createtable(L, 0, 6);           // its metatable
        luaenv::Push(L, backing.table() ? backing : EmptyTable());
        lua_setfield(L, -2, "__data");
        // AnimeLogon's methods of this object (Media.pause), where it has any; then its data.
        const std::wstring prefix = FromUtf8(name) + L".";
        bool methods = false;
        lua_newtable(L);
        for (const std::wstring &method : alc::MethodNames()) {
            if (method.compare(0, prefix.size(), prefix) != 0) continue;
            methods = true;
            const std::string full = ToUtf8(method);
            lua_pushstring(L, full.c_str() + prefix.size());
            lua_pushlstring(L, full.data(), full.size());
            lua_pushcclosure(L, &Runtime::MethodCall, 1);
            lua_rawset(L, -3);
        }
        if (!methods) {
            lua_pop(L, 1);
            lua_pushnil(L);
        }
        lua_pushcclosure(L, &Runtime::ProxyIndex, 1);
        lua_setfield(L, -2, "__index");
        lua_pushstring(L, name);
        lua_pushcclosure(L, &Runtime::ReadOnly, 1);
        lua_setfield(L, -2, "__newindex");
        lua_pushcfunction(L, &Runtime::Pairs);
        lua_setfield(L, -2, "__pairs");
        lua_pushcfunction(L, &Runtime::Length);
        lua_setfield(L, -2, "__len");
        lua_pushstring(L, name);  // getmetatable gives this, and setmetatable refuses to change it
        lua_setfield(L, -2, "__metatable");
        lua_setmetatable(L, -2);
        lua_pushvalue(L, -1);
        proxies_[name] = luaL_ref(L, LUA_REGISTRYINDEX);
        luaenv::SetGlobal(L, name);
    });
}

void Runtime::Back(const char *name, const expr::Value &backing) {
    const auto it = proxies_.find(name);
    if (it == proxies_.end()) return;
    const int ref = it->second;
    state_->Protected([&](lua_State *L) {
        lua_rawgeti(L, LUA_REGISTRYINDEX, ref);
        if (!lua_getmetatable(L, -1)) return;
        luaenv::Push(L, backing.table() ? backing : EmptyTable());
        lua_setfield(L, -2, "__data");
        lua_pop(L, 2);
    });
}

void Runtime::OpenApi() {
    state_->Protected([this](lua_State *L) {
        lua_pushlightuserdata(L, this);
        lua_setfield(L, LUA_REGISTRYINDEX, kRuntimeKey);
        // pairs() of a read-only table walks what it stands for with the base library's next,
        // whatever the script makes of the global.
        lua_getglobal(L, "next");
        lua_setfield(L, LUA_REGISTRYINDEX, kNextKey);
        // AnimeLogon's names are reserved: the script reads them and cannot set them; so are the
        // variables of the <fetch>es in <var>, which hold what those fetched.
        auto filled = [this](const std::wstring &n) {
            const alc::Source *src = decl_ ? alc::FindSource(*decl_, n) : nullptr;
            return src && src->variable;
        };
        luaenv::GuardGlobals(
            L,
            [filled](std::string_view name) {
                const std::wstring n = FromUtf8(name);
                return alc::IsReserved(n) || filled(n);
            },
            [filled](std::string_view name) {
                const std::wstring n = FromUtf8(name);
                return filled(n) ? ToUtf8(n + L" is what <fetch id=\"" + n + L"\"> fetched: a script reads it and cannot set it") : std::string();
            });
        // Service: the backend's functions by name, and ready.
        lua_newtable(L);
        lua_createtable(L, 0, 3);
        lua_pushcfunction(L, &Runtime::ServiceIndex);
        lua_setfield(L, -2, "__index");
        lua_pushstring(L, "Service");
        lua_pushcclosure(L, &Runtime::ReadOnly, 1);
        lua_setfield(L, -2, "__newindex");
        lua_pushstring(L, "Service");
        lua_setfield(L, -2, "__metatable");
        lua_setmetatable(L, -2);
        luaenv::SetGlobal(L, "Service");
        const struct {
            const char *name;
            lua_CFunction f;
        } functions[] = {{"onChange", &Runtime::OnChange},
                         {"every", &Runtime::Every},         {"after", &Runtime::After}};
        for (const auto &f : functions) {
            lua_pushcfunction(L, f.f);
            luaenv::SetGlobal(L, f.name);
        }
    });
}

bool Runtime::Start(const Message &start, const PlacementScript &placement) {
    instructions_ = start.instructions > 0 ? start.instructions : kDefaultInstructions;
    watched_ = placement.watch;
    kept_ = placement.kept.table() ? placement.kept : EmptyTable();
    ready_ = start.ready;
    auto fail = [&](const std::wstring &why) {
        Message m;
        m.kind = Kind::Failed;
        m.instance = instance_;
        m.text = why.size() > kMaxText ? why.substr(0, kMaxText) : why;
        send_(m);
        return false;
    };
    state_ = std::make_unique<luaenv::State>(start.memory ? (size_t)start.memory : kDefaultMemory);
    if (!state_->ok()) return fail(L"the script's Lua state could not be made");
    state_->SetModules(start.modules);
    state_->SetPrint([this](const std::string &line) { Log(line); });
    // The component as its component.alc reads, read again here in the sandbox: what its Feed, its
    // Store and its variables take.
    if (!start.alc.empty()) {
        alc::Component c;
        std::wstring error;
        if (!alc::Parse(start.alc, &c, &error)) return fail(L"component.alc: " + error);
        decl_ = std::move(c);
    }
    feedCheck_ = [this](const std::wstring &key, const expr::Value *value, std::wstring *why) { return CheckWrite(true, key, value, why); };
    storeCheck_ = [this](const std::wstring &key, const expr::Value *value, std::wstring *why) { return CheckWrite(false, key, value, why); };
    varCheck_ = [this](const std::wstring &key, const expr::Value *value, std::wstring *why) {
        const alc::Entry *e = decl_ ? alc::FindEntry(decl_->vars, key) : nullptr;
        return !e || !value || alc::IsEntryValue(*e, *value, key, why);
    };
    OpenApi();
    // Locale and t(): the component's words in the lock screen's language, from its own tables.
    state_->Protected([&](lua_State *L) { luaenv::SetWords(L, decl_ ? &*decl_ : nullptr, start.locale); });
    // Time.at and Time.offset: the time in other time zones, its words as the clock's.
    state_->Protected([&](lua_State *L) { luaenv::SetTime(L, start.clock, start.locale); });
    // The overlay sends the store block as the script reads it, {Feed = ..., Store = ...}: each a
    // table of its own that a write reaches once it is checked (CheckWrite) and that goes to the
    // service at the end of the run (FlushWrites).
    store_ = start.store;
    state_->Protected([&](lua_State *L) {
        for (auto [name, ref, check] : {std::tuple{"Feed", &feedRef_, &feedCheck_}, std::tuple{"Store", &storeRef_, &storeCheck_}}) {
            lua_newtable(L);
            *ref = luaL_ref(L, LUA_REGISTRYINDEX);
            luaenv::PushChecked(L, *ref, check, name);
            luaenv::SetGlobal(L, name);
        }
        // Its variables (<var>): read and set by their names alone, kept across lock screens.
        std::vector<std::string> names;
        if (decl_)
            for (const alc::Entry &e : decl_->vars) {
                names.push_back(ToUtf8(e.id));
                keepNames_.push_back(e.id);
            }
        luaenv::Push(L, decl_ ? alc::VarsOf(*decl_, placement.kept) : EmptyTable());
        varsRef_ = luaL_ref(L, LUA_REGISTRYINDEX);
        luaenv::UseVariables(L, varsRef_, std::move(names), &varCheck_);
    });
    SetTables(start.store);
    // What was kept is with the overlay already.
    if (decl_)
        for (const alc::Entry &e : decl_->vars) {
            const expr::Value kept = FieldOf(placement.kept, e.id);
            if (!kept.nil()) keptSent_[e.id] = kept;
        }
    Proxy("Settings", placement.settings);
    settings_ = placement.settings;
    Proxy("Fetch", EmptyTable());
    SetFetches();
    // The parts of AnimeLogon's data it reads, each a global of its own (Battery, Media ...).
    for (const std::wstring &part : alc::DataParts()) Proxy(ToUtf8(part).c_str(), FieldOf(start.data, part));
    data_ = start.data;
    for (const char *object : {"Screen", "Component", "Theme"}) Proxy(object, EmptyTable());
    Proxy("Session", SessionValue(start.locked, start.user));
    std::string why;
    int main = LUA_NOREF;
    if (!state_->Load(start.source, start.file.empty() ? "component.alc" : ToUtf8(start.file), start.line, &why, &main)) return fail(FromUtf8(why));
    mainError_.clear();
    Run([main](lua_State *L) {
        lua_rawgeti(L, LUA_REGISTRYINDEX, main);
        return 0;
    });
    state_->Protected([main](lua_State *L) { luaL_unref(L, LUA_REGISTRYINDEX, main); });
    if (!mainError_.empty()) return fail(mainError_);
    started_ = true;
    // What was fetched before, kept in the store block, goes to the handlers now that they are there.
    FetchHandlers();
    return true;
}

bool Runtime::Run(const std::function<int(lua_State *)> &push) {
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
    task->co = co;
    task->ref = ref;
    task->main = !started_;
    Task *t = task.get();
    tasks_[co] = std::move(task);
    Step(t, args);
    return true;
}

void Runtime::Step(Task *task, int args) {
    if (watch_) {
        watch_->state = state_.get();
        watch_->since = GetTickCount64();
    }
    logged_ = 0;
    acted_ = 0;
    state_->Arm(instructions_);
    int results = 0;
    const int status = lua_resume(task->co, state_->L(), args, &results);
    const bool over = state_->OverBudget();
    state_->Disarm();
    if (watch_) watch_->since = 0;
    // What the markup reads goes to the overlay at the end of every run.
    Flush();
    if (status == LUA_YIELD) {
        lua_pop(task->co, results);
        if (task->token) return;  // waiting for the backend
        Log("a handler yielded without waiting for anything -- it is ended");
        return End(task);
    }
    if (status == LUA_OK) return End(task);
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
        m.instance = instance_;
        m.text = FromUtf8(message);
        if (m.text.size() > kMaxText) m.text.resize(kMaxText);
        send_(m);
    }
    Log("error: " + message + (trace.empty() ? "" : "\n" + trace));
    if (task->main) mainError_ = FromUtf8(message);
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

bool Runtime::Convert(lua_State *L, int index, expr::Value *out, std::wstring *why) {
    index = lua_absindex(L, index);
    // One of the read-only tables: what it stands for.
    if (lua_type(L, index) == LUA_TTABLE)
        for (const auto &[name, ref] : proxies_) {
            lua_rawgeti(L, LUA_REGISTRYINDEX, ref);
            const bool same = lua_rawequal(L, -1, index);
            lua_pop(L, 1);
            if (!same) continue;
            lua_getmetatable(L, index);
            lua_getfield(L, -1, "__index");
            const bool ok = luaenv::ToValue(L, -1, out, why);
            lua_pop(L, 2);
            return ok;
        }
    return luaenv::ToValue(L, index, out, why);
}

bool Runtime::IsVar(const std::wstring &name) const { return decl_ && alc::FindEntry(decl_->vars, name) != nullptr; }

bool Runtime::CheckWrite(bool feed, const std::wstring &key, const expr::Value *value, std::wstring *why) const {
    // Without its component.alc (tests that start a script alone) nothing is checked here.
    if (!decl_) return true;
    if (feed) {
        const alc::FeedModule *m = alc::FindModule(decl_->feed, key);
        if (!m || m->kind == alc::ModuleKind::Note) return *why = L"the Feed has no module " + key, false;
        if (m->kind == alc::ModuleKind::Secret) return *why = L"Feed." + key + L" is a secret: read it as Secret." + key, false;
        if (m->kind == alc::ModuleKind::Host) return *why = L"Feed." + key + L" is filled in by the person on the Feed page alone", false;
        if (!value) return m->required ? (*why = L"Feed." + key + L" cannot be empty", false) : true;
        return alc::IsModuleValue(*m, *value, why);
    }
    if (const alc::Entry *e = alc::FindEntry(decl_->store, key)) return !value || alc::IsEntryValue(*e, *value, L"Store." + key, why);
    if (alc::FindSource(*decl_, key)) return *why = L"Store has no key " + key + L": " + key + L" is a <fetch>'s id; declare the Store's keys in <store>", false;
    if (alc::FindModule(decl_->feed, key)) return *why = key + L" is a Feed module: write it as Feed." + key, false;
    return *why = L"Store has no key " + key + L": the component declares its keys in <store>", false;
}

void Runtime::SetTables(const expr::Value &block) {
    store_ = block;
    state_->Protected([&](lua_State *L) {
        for (auto [ref, part] : {std::pair{feedRef_, L"Feed"}, std::pair{storeRef_, L"Store"}}) {
            const expr::Value now = FieldOf(block, part);
            lua_rawgeti(L, LUA_REGISTRYINDEX, ref);
            const int t = lua_gettop(L);
            // In place, so a script that holds the table sees it change.
            std::vector<std::string> keys;
            lua_pushnil(L);
            while (lua_next(L, t)) {
                lua_pop(L, 1);
                if (lua_type(L, -1) == LUA_TSTRING) keys.push_back(lua_tostring(L, -1));
            }
            for (const std::string &k : keys) {
                lua_pushlstring(L, k.data(), k.size());
                lua_pushnil(L);
                lua_rawset(L, t);
            }
            if (const expr::Table *fields = now.table())
                for (const auto &[key, value] : fields->fields) {
                    const std::string k = ToUtf8(key);
                    lua_pushlstring(L, k.data(), k.size());
                    luaenv::Push(L, value);
                    lua_rawset(L, t);
                }
            lua_pop(L, 1);
        }
        // The secrets filled in: objects whose :read() gives "" here, as no value reaches a frontend.
        std::map<std::wstring, std::wstring> secrets;
        if (const expr::Table *filled = FieldOf(block, L"Secret").table())
            for (const expr::Value &id : filled->list)
                if (id.type() == expr::Value::Type::String && decl_)
                    if (const alc::FeedModule *m = alc::FindModule(decl_->feed, id.string()); m && m->kind == alc::ModuleKind::Secret)
                        secrets[id.string()] = L"";
        luaenv::SetSecrets(L, secrets);
    });
    SetFetches();
    FetchHandlers();
}

void Runtime::SetFetches() {
    if (!decl_ || decl_->sources.empty() || !state_) return;
    // This placement's entry of each fetch: one made once per setting keeps one for each.
    auto mine = std::make_shared<expr::Table>();
    const expr::Value all = FieldOf(store_, L"Fetch");
    for (const alc::Source &src : decl_->sources) {
        expr::Value entry = FieldOf(all, src.id);
        if (alc::UsesSettings(src)) entry = FieldOf(entry, alc::SourceKey(src, settings_));
        if (entry.table()) mine->fields[src.id] = entry;
    }
    fetched_ = expr::Value::Of(mine);
    expr::Value results, status;
    alc::FetchView(*decl_, fetched_, &results, &status);
    Back("Fetch", status);
    state_->Protected([&](lua_State *L) {
        for (const alc::Source &src : decl_->sources) {
            if (!src.variable) continue;
            luaenv::Push(L, FieldOf(results, src.id));
            luaenv::SetGlobal(L, ToUtf8(src.id).c_str());
        }
    });
}

void Runtime::FetchHandlers() {
    if (!decl_ || !started_ || !state_) return;
    for (const alc::Source &src : decl_->sources) {
        if (src.handler.empty()) continue;
        const expr::Value entry = FieldOf(fetched_, src.id);
        const expr::Value value = FieldOf(entry, L"value"), updated = FieldOf(entry, L"updated");
        if (value.nil()) continue;
        // Once for each result: the one kept from before as the script starts, then each new one. A
        // failed try leaves the result and its `updated` as they were, and calls nothing.
        const auto seen = handled_.find(src.id);
        if (seen != handled_.end() && luaenv::Same(seen->second, updated)) continue;
        handled_[src.id] = updated;
        const std::string name = ToUtf8(src.handler);
        const bool ran = Run([&](lua_State *L) -> int {
            lua_rawgeti(L, LUA_REGISTRYINDEX, LUA_RIDX_GLOBALS);
            lua_pushlstring(L, name.data(), name.size());
            lua_rawget(L, -2);
            lua_remove(L, -2);
            if (!lua_isfunction(L, -1)) return -1;
            luaenv::Push(L, value);
            return 1;
        });
        if (!ran) Log("the <fetch> " + ToUtf8(src.id) + "'s handler " + name + " is not a function of the frontend script");
    }
}

void Runtime::FlushWrites() {
    std::vector<Change> changes;
    std::vector<std::pair<std::wstring, std::wstring>> problems;
    expr::Value next = store_;
    state_->Protected([&](lua_State *L) {
        auto table = std::make_shared<expr::Table>();
        if (const expr::Table *t = store_.table()) table->fields = t->fields;
        for (auto [ref, part, feed] : {std::tuple{feedRef_, L"Feed", true}, std::tuple{storeRef_, L"Store", false}}) {
            const expr::Value given = FieldOf(store_, part);
            auto now = std::make_shared<expr::Table>();
            if (const expr::Table *g = given.table()) now->fields = g->fields;
            lua_rawgeti(L, LUA_REGISTRYINDEX, ref);
            const int t = lua_gettop(L);
            std::set<std::wstring> seen;
            lua_pushnil(L);
            while (lua_next(L, t)) {
                if (lua_type(L, -2) != LUA_TSTRING) {
                    lua_pop(L, 1);
                    continue;
                }
                const std::wstring key = FromUtf8(lua_tostring(L, -2));
                seen.insert(key);
                expr::Value v;
                std::wstring why;
                if (!luaenv::ToValue(L, -1, &v, &why)) {
                    problems.emplace_back(std::wstring(part) + L"." + key, why);
                } else if (!luaenv::Same(FieldOf(given, key), v)) {
                    // Changed inside, after the write that set it was checked: checked again now.
                    if (!CheckWrite(feed, key, &v, &why)) {
                        problems.emplace_back(std::wstring(part) + L"." + key, why);
                    } else {
                        changes.push_back({key, false, v});
                        now->fields[key] = v;
                    }
                }
                lua_pop(L, 1);
            }
            lua_pop(L, 1);
            if (const expr::Table *g = given.table())
                for (const auto &[key, value] : g->fields)
                    if (!seen.count(key)) {
                        changes.push_back({key, true, {}});
                        now->fields.erase(key);
                    }
            table->fields[part] = expr::Value::Of(now);
        }
        next = expr::Value::Of(table);
    });
    for (const auto &[name, why] : problems) Log(ToUtf8(name) + " cannot be kept: " + ToUtf8(why));
    // What could not be kept goes back to what the screen gave.
    if (!problems.empty()) SetTables(next);
    if (changes.empty()) return;
    store_ = next;
    Message m;
    m.kind = Kind::Write;
    m.instance = instance_;
    m.changes = std::move(changes);
    send_(m);
}

void Runtime::Flush() {
    FlushWrites();
    FlushNames(watched_, &shown_, Kind::Vars);
    FlushNames(keepNames_, &keptSent_, Kind::Keep);
}

void Runtime::FlushNames(const std::vector<std::wstring> &names, std::map<std::wstring, expr::Value> *sent, Kind kind) {
    if (names.empty()) return;
    std::vector<Change> changes;
    std::vector<std::pair<std::wstring, std::wstring>> problems;
    state_->Protected([&](lua_State *L) {
        // Read raw: a script's metatable on its globals runs nothing here. A variable is in its own
        // table.
        lua_rawgeti(L, LUA_REGISTRYINDEX, LUA_RIDX_GLOBALS);
        const int globals = lua_gettop(L);
        lua_rawgeti(L, LUA_REGISTRYINDEX, varsRef_);
        const int vars = lua_gettop(L);
        for (const std::wstring &name : names) {
            const std::string key = ToUtf8(name);
            lua_pushlstring(L, key.data(), key.size());
            lua_rawget(L, IsVar(name) ? vars : globals);
            expr::Value v;
            std::wstring why;
            if (!Convert(L, -1, &v, &why)) {
                problems.emplace_back(name, why);
                v = expr::Value();
            }
            lua_pop(L, 1);
            const auto was = sent->find(name);
            const expr::Value before = was == sent->end() ? expr::Value() : was->second;
            if (luaenv::Same(before, v)) continue;
            changes.push_back({name, v.nil(), v});
        }
        lua_pop(L, 2);
    });
    for (const auto &[name, why] : problems) {
        if (unshown_[name] == why) continue;
        unshown_[name] = why;
        Log(ToUtf8(name) + " cannot be shown: " + ToUtf8(why));
    }
    if (changes.empty()) return;
    Message m;
    m.kind = kind;
    m.instance = instance_;
    m.changes = changes;
    if (Encode(m).size() + kMessageRoom <= kMaxFromHost) {
        for (const Change &c : changes) (*sent)[c.name] = c.value;
        send_(m);
        return;
    }
    // Too much for one message: each on its own, and one too large for a message is left out.
    for (const Change &c : changes) {
        Message one;
        one.kind = kind;
        one.instance = instance_;
        one.changes = {c};
        if (Encode(one).size() + kMessageRoom > kMaxFromHost) {
            if (unshown_[c.name] != L"too large") {
                unshown_[c.name] = L"too large";
                Log(ToUtf8(c.name) + " cannot be shown: it is too large");
            }
            continue;
        }
        (*sent)[c.name] = c.value;
        send_(one);
    }
}

void Runtime::Handlers(const std::vector<int> &list, const std::function<int(lua_State *)> &push) {
    const std::vector<int> refs = list;
    for (int ref : refs)
        Run([&](lua_State *L) {
            lua_rawgeti(L, LUA_REGISTRYINDEX, ref);
            return push(L);
        });
}

void Runtime::Take(const Message &m) {
    if (!started_) return;
    switch (m.kind) {
        case Kind::Event: {
            const std::string name = ToUtf8(m.text);
            const bool ran = expr::IsName(m.text) && Run([&](lua_State *L) -> int {
                lua_rawgeti(L, LUA_REGISTRYINDEX, LUA_RIDX_GLOBALS);
                lua_pushlstring(L, name.data(), name.size());
                lua_rawget(L, -2);  // raw: a metatable the script gave its globals runs nothing here
                lua_remove(L, -2);
                if (!lua_isfunction(L, -1)) return -1;
                for (const expr::Value &v : m.values) luaenv::Push(L, v);
                return (int)m.values.size();
            });
            if (!ran) Log("the markup calls " + name + ", which is not a function of the frontend script");
            break;
        }
        case Kind::Bind: {
            // A slider on one of the variables the markup reads: it is set, and goes back as any change.
            if (std::find(watched_.begin(), watched_.end(), m.text) == watched_.end() || m.values.size() != 1 ||
                m.values[0].type() != expr::Value::Type::Number)
                break;
            const std::string name = ToUtf8(m.text);
            const double to = std::clamp(m.values[0].number(), 0.0, 1.0);
            std::wstring why;
            const expr::Value v = expr::Value::Number(to);
            if (IsVar(m.text) && !varCheck_(m.text, &v, &why)) {
                Log("a slider cannot set " + name + ": " + ToUtf8(why));
                break;
            }
            state_->Protected([&](lua_State *L) {
                lua_rawgeti(L, LUA_REGISTRYINDEX, IsVar(m.text) ? varsRef_ : LUA_RIDX_GLOBALS);
                lua_pushlstring(L, name.data(), name.size());
                lua_pushnumber(L, to);
                lua_rawset(L, -3);
                lua_pop(L, 1);
            });
            Flush();
            break;
        }
        case Kind::Store:
            // The service's word on the block, the script's own writes in it or not: the tables take
            // it, and onChange("Feed") and onChange("Store") are heard for the one that changed.
        {
            const expr::Value before = store_;
            SetTables(m.store);
            for (const wchar_t *part : {L"Feed", L"Store"}) {
                const expr::Value now = FieldOf(m.store, part), was = FieldOf(before, part);
                if (luaenv::Same(now, was)) continue;
                const std::string name = ToUtf8(part);
                Handlers(onChange_, [&](lua_State *L) {
                    lua_pushlstring(L, name.data(), name.size());
                    return 1;
                });
            }
            break;
        }
        case Kind::Data:
            for (const std::wstring &part : alc::DataParts()) {
                const expr::Value now = FieldOf(m.data, part), was = FieldOf(data_, part);
                const std::string name = ToUtf8(part);
                Back(name.c_str(), now);
                if (luaenv::Same(now, was)) continue;
                Handlers(onChange_, [&](lua_State *L) {
                    lua_pushlstring(L, name.data(), name.size());
                    return 1;
                });
            }
            data_ = m.data;
            break;
        case Kind::Session:
            Back("Session", SessionValue(m.locked, m.user));
            Handlers(onChange_, [](lua_State *L) {
                lua_pushliteral(L, "Session");
                return 1;
            });
            break;
        case Kind::Ready: ready_ = m.ready; break;
        case Kind::Reply:
            if (waiting_.count(m.token)) {
                std::wstring why = m.text;
                if (why.size() > kMaxReason) why.resize(kMaxReason);
                answered_[m.token] = {m.ok, m.values, why.empty() && !m.ok ? L"error" : why};
            }
            break;
        case Kind::Signal: {
            // The handler the component declares for it, a global function of the script.
            const alc::Signal *sig = nullptr;
            if (decl_)
                for (const alc::Signal &s : decl_->signals)
                    if (s.name == m.text) sig = &s;
            if (!sig) break;
            const std::string name = ToUtf8(sig->handler);
            const expr::Value value = m.values.empty() ? expr::Value() : m.values[0];
            const bool ran = Run([&](lua_State *L) -> int {
                lua_rawgeti(L, LUA_REGISTRYINDEX, LUA_RIDX_GLOBALS);
                lua_pushlstring(L, name.data(), name.size());
                lua_rawget(L, -2);
                lua_remove(L, -2);
                if (!lua_isfunction(L, -1)) return -1;
                luaenv::Push(L, value);
                return 1;
            });
            if (!ran) Log("the signal " + ToUtf8(sig->name) + "'s handler " + name + " is not a function of the frontend script");
            break;
        }
        default: break;
    }
}

void Runtime::Advance() {
    if (!started_) return;
    while (!answered_.empty()) {
        const auto first = answered_.begin();
        const uint64_t token = first->first;
        const Answer answer = std::move(first->second);
        answered_.erase(first);
        const auto it = waiting_.find(token);
        if (it == waiting_.end()) continue;
        Task *task = it->second;
        waiting_.erase(it);
        task->token = 0;
        int n = 0;
        const bool pushed = state_->Protected([&](lua_State *L) {
            if (answer.ok) {
                for (const expr::Value &v : answer.values) luaenv::Push(L, v);
                n = (int)answer.values.size();
            } else {
                lua_pushnil(L);
                const std::string why = ToUtf8(answer.why);
                lua_pushlstring(L, why.data(), why.size());
                n = 2;
            }
            if (!lua_checkstack(task->co, n + 1)) luaL_error(L, "the handler's stack is full");
            lua_xmove(L, task->co, n);
        });
        if (!pushed) {
            Log("a handler's wait ended with more than it could take -- it is ended");
            End(task);
            continue;
        }
        Step(task, n);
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
        Run([ref](lua_State *L) {
            lua_rawgeti(L, LUA_REGISTRYINDEX, ref);
            return 0;
        });
        if (once) state_->Protected([ref](lua_State *L) { luaL_unref(L, LUA_REGISTRYINDEX, ref); });
    }
}

double Runtime::Due() const {
    if (!answered_.empty()) return 0;
    double soonest = -1;
    const double now = clock_();
    for (const Timer &t : timers_) {
        const double in = std::max(0.0, t.due - now);
        if (soonest < 0 || in < soonest) soonest = in;
    }
    return soonest;
}

// --- the API ------------------------------------------------------------------------------------

int Runtime::OnChange(lua_State *L) {
    Runtime *r = Of(L);
    luaL_checktype(L, 1, LUA_TFUNCTION);
    if (r->onChange_.size() >= kMaxHandlers) return luaL_error(L, "onChange takes at most %d functions", (int)kMaxHandlers);
    lua_settop(L, 1);
    r->onChange_.push_back(luaL_ref(L, LUA_REGISTRYINDEX));
    return 0;
}

int Runtime::Every(lua_State *L) { return Of(L)->AddTimer(L, true); }
int Runtime::After(lua_State *L) { return Of(L)->AddTimer(L, false); }

int Runtime::AddTimer(lua_State *L, bool repeat) {
    const double asked = luaL_checknumber(L, 1);
    luaL_checktype(L, 2, LUA_TFUNCTION);
    if (!(asked == asked)) return luaL_argerror(L, 1, "a number of seconds");
    if (timers_.size() >= kMaxTimers) return luaL_error(L, "a frontend script has at most %d timers", (int)kMaxTimers);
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

int Runtime::ServiceIndex(lua_State *L) {
    Runtime *r = Of(L);
    if (lua_type(L, 2) != LUA_TSTRING) return 0;
    size_t length = 0;
    const char *name = lua_tolstring(L, 2, &length);
    if (std::string_view(name, length) == "ready") {
        lua_pushboolean(L, r->ready_);
        return 1;
    }
    if (!expr::IsName(FromUtf8(std::string_view(name, length)))) return 0;
    lua_pushvalue(L, 2);
    lua_pushcclosure(L, &Runtime::ServiceCall, 1);
    return 1;
}

int Runtime::ServiceCall(lua_State *L) {
    Runtime *r = Of(L);
    const auto it = r->tasks_.find(L);
    if (it == r->tasks_.end() || !lua_isyieldable(L))
        return luaL_error(L, "a call of the backend waits for its answer, so it is made from a handler, not from a coroutine of the script's own");
    if (r->waiting_.size() >= kMaxWaiting) return luaL_error(L, "too many handlers are waiting");
    std::vector<expr::Value> args;
    for (int i = 1; i <= lua_gettop(L); ++i) {
        expr::Value v;
        std::wstring why;
        if (!r->Convert(L, i, &v, &why)) return luaL_error(L, "argument %d: %s", i, ToUtf8(why).c_str());
        args.push_back(std::move(v));
    }
    const uint64_t token = ++r->token_;
    it->second->token = token;
    r->waiting_[token] = it->second.get();
    Message m;
    m.kind = Kind::Call;
    m.instance = r->instance_;
    m.token = token;
    m.text = FromUtf8(lua_tostring(L, lua_upvalueindex(1)));
    m.values = std::move(args);
    r->send_(m);
    return lua_yield(L, 0);
}

int Runtime::ReadOnly(lua_State *L) { return luaL_error(L, "%s", ReadOnlyWords(lua_tostring(L, lua_upvalueindex(1))).c_str()); }

int Runtime::Pairs(lua_State *L) {
    if (!lua_getmetatable(L, 1)) return luaL_error(L, "not a read-only table");
    lua_getfield(L, LUA_REGISTRYINDEX, kNextKey);
    lua_getfield(L, -2, "__data");
    lua_pushnil(L);
    return 3;
}

int Runtime::Length(lua_State *L) {
    if (!lua_getmetatable(L, 1)) return luaL_error(L, "not a read-only table");
    lua_getfield(L, -1, "__data");
    lua_pushinteger(L, (lua_Integer)lua_rawlen(L, -1));
    return 1;
}

int Runtime::ProxyIndex(lua_State *L) {
    // (proxy, key), upvalue: the object's methods (or nil): a method first, else its data.
    if (lua_istable(L, lua_upvalueindex(1))) {
        lua_pushvalue(L, 2);
        lua_rawget(L, lua_upvalueindex(1));
        if (!lua_isnil(L, -1)) return 1;
        lua_pop(L, 1);
    }
    if (!lua_getmetatable(L, 1)) return 0;
    lua_getfield(L, -1, "__data");
    lua_pushvalue(L, 2);
    lua_rawget(L, -2);
    return 1;
}

int Runtime::MethodCall(lua_State *L) {
    // A built-in method (upvalue: its name, Media.pause): the lock screen's action it stands for, as
    // the overlay carries it out (Act), when the component may call it.
    Runtime *r = Of(L);
    const std::wstring callee = FromUtf8(lua_tostring(L, lua_upvalueindex(1)));
    std::wstring why;
    if (r->decl_ && !alc::MayCall(*r->decl_, callee, &why)) return luaL_error(L, "%s", ToUtf8(why).c_str());
    std::vector<expr::Value> args;
    for (int i = 1; i <= lua_gettop(L); ++i) {
        expr::Value v;
        if (!luaenv::ToValue(L, i, &v, &why)) return luaL_argerror(L, i, ToUtf8(why).c_str());
        args.push_back(std::move(v));
    }
    std::wstring action;
    if (!alc::MethodAction(callee, args, r->decl_ ? r->decl_->pages : 1, &action)) {
        const int n = alc::MethodArgs(callee);
        return luaL_error(L, "%s takes %s", ToUtf8(callee).c_str(), n ? "one value it can carry out" : "no arguments");
    }
    if (++r->acted_ > kMaxActsPerRun) return luaL_error(L, "at most %d actions in one run", (int)kMaxActsPerRun);
    Message m;
    m.kind = Kind::Act;
    m.instance = r->instance_;
    m.text = action;
    r->send_(m);
    return 0;
}

}  // namespace animelogon::front
