#include "animelogon/luaenv.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <vector>

// Lua is compiled as C++ here (vendor/lua), so its headers are included as they are, not through
// lua.hpp, which would declare its functions extern "C".
#include "lauxlib.h"
#include "lua.h"
#include "lualib.h"

#include "animelogon/alctext.h"
#include "animelogon/text.h"
#include "animelogon/zones.h"

namespace animelogon::luaenv {
namespace {

// The hook runs every this many instructions; the budget is spent in steps of it.
constexpr int kHookCount = 1000;
constexpr size_t kMaxPrint = 4096;  // bytes of one printed line
// The largest time os.date takes: the year 3000, past which Windows' C library gives up.
constexpr lua_Integer kLatestTime = 32503680000;
// Values one conversion may hold together, against a script handing over something enormous.
constexpr size_t kMaxConverted = 200000;
// The mark a module carries while require runs it, so that one requiring itself is caught.
char loading = 0;
const char *const kModules = "animelogon.modules";

// Whether `s` is UTF-8 as Unicode has it: no overlong forms, no surrogates, nothing past U+10FFFF.
bool ValidUtf8(std::string_view s) {
    for (size_t i = 0; i < s.size();) {
        const unsigned char c = (unsigned char)s[i];
        if (c < 0x80) {
            ++i;
            continue;
        }
        int more = 0;
        unsigned long cp = 0;
        if (c >= 0xC2 && c <= 0xDF) more = 1, cp = c & 0x1F;
        else if (c >= 0xE0 && c <= 0xEF) more = 2, cp = c & 0x0F;
        else if (c >= 0xF0 && c <= 0xF4) more = 3, cp = c & 0x07;
        else return false;
        for (int k = 1; k <= more; ++k) {
            if (i + k >= s.size()) return false;
            const unsigned char d = (unsigned char)s[i + k];
            if ((d & 0xC0) != 0x80) return false;
            cp = cp << 6 | (d & 0x3F);
        }
        if ((more == 2 && (cp < 0x800 || (cp >= 0xD800 && cp <= 0xDFFF))) || (more == 3 && (cp < 0x10000 || cp > 0x10FFFF)))
            return false;
        i += more + 1;
    }
    return true;
}

int Trampoline(lua_State *L) {
    const auto *f = static_cast<const std::function<void(lua_State *)> *>(lua_touserdata(L, 1));
    lua_remove(L, 1);
    (*f)(L);
    return lua_gettop(L);  // what `f` left, for the caller
}

}  // namespace

State *Of(lua_State *L) { return *static_cast<State **>(lua_getextraspace(L)); }

bool State::IsVariable(std::string_view name) const {
    return vars_ >= 0 && std::find(varNames_.begin(), varNames_.end(), name) != varNames_.end();
}

namespace {

// Converts the value at `index` and asks `check`: a Lua error, with its words, when it says no.
void Checked(lua_State *L, const WriteCheck *check, const char *where, std::string_view key, int index) {
    if (!check) return;
    expr::Value v;
    std::wstring why;
    const bool removed = lua_isnil(L, index);
    if (!removed && !ToValue(L, index, &v, &why)) {
        luaL_error(L, "%s%s%s cannot hold that: %s", where, *where ? "." : "", std::string(key).c_str(), ToUtf8(why).c_str());
        return;
    }
    if (!(*check)(FromUtf8(key), removed ? nullptr : &v, &why)) luaL_error(L, "%s", ToUtf8(why).c_str());
}

}  // namespace

int State::SetGuarded(lua_State *L) {
    // (globals, key, value): a reserved name is refused, a variable checked and kept apart, anything
    // else set as it would be.
    State *self = Of(L);
    if (lua_type(L, 2) == LUA_TSTRING) {
        size_t n = 0;
        const char *name = lua_tolstring(L, 2, &n);
        if (self->reserved_ && self->reserved_(std::string_view(name, n))) {
            const std::string why = self->said_ ? self->said_(std::string_view(name, n)) : std::string();
            if (!why.empty()) return luaL_error(L, "%s", why.c_str());
            return luaL_error(L, "%s is a reserved name: it is AnimeLogon's", name);
        }
        if (self->IsVariable(std::string_view(name, n))) {
            Checked(L, self->varCheck_, "", std::string_view(name, n), 3);
            lua_rawgeti(L, LUA_REGISTRYINDEX, self->vars_);
            lua_pushvalue(L, 2);
            lua_pushvalue(L, 3);
            lua_rawset(L, -3);
            return 0;
        }
    }
    lua_rawset(L, 1);
    return 0;
}

int State::GetGuarded(lua_State *L) {
    // (globals, key): a variable from its table, else a reserved name from the builtins.
    State *self = Of(L);
    if (lua_type(L, 2) == LUA_TSTRING) {
        size_t n = 0;
        const char *name = lua_tolstring(L, 2, &n);
        if (self->IsVariable(std::string_view(name, n))) {
            lua_rawgeti(L, LUA_REGISTRYINDEX, self->vars_);
            lua_pushvalue(L, 2);
            lua_rawget(L, -2);
            return 1;
        }
    }
    lua_rawgeti(L, LUA_REGISTRYINDEX, self->builtins_);
    lua_pushvalue(L, 2);
    lua_rawget(L, -2);
    return 1;
}

void UseVariables(lua_State *L, int vars, std::vector<std::string> names, const WriteCheck *check) {
    State *self = Of(L);
    self->vars_ = vars;
    self->varNames_ = std::move(names);
    self->varCheck_ = check;
}

namespace {

int CheckedSet(lua_State *L) {
    // (proxy, key, value), upvalues: the backing table, the check, the name.
    if (lua_type(L, 2) != LUA_TSTRING) return luaL_error(L, "%s's keys are names", lua_tostring(L, lua_upvalueindex(3)));
    size_t n = 0;
    const char *key = lua_tolstring(L, 2, &n);
    Checked(L, static_cast<const WriteCheck *>(lua_touserdata(L, lua_upvalueindex(2))), lua_tostring(L, lua_upvalueindex(3)),
            std::string_view(key, n), 3);
    lua_pushvalue(L, 2);
    lua_pushvalue(L, 3);
    lua_rawset(L, lua_upvalueindex(1));
    return 0;
}

int CheckedPairs(lua_State *L) {
    // pairs(proxy): next over the backing table.
    lua_getglobal(L, "next");
    lua_pushvalue(L, lua_upvalueindex(1));
    lua_pushnil(L);
    return 3;
}

int CheckedLength(lua_State *L) {
    lua_pushinteger(L, (lua_Integer)lua_rawlen(L, lua_upvalueindex(1)));
    return 1;
}

}  // namespace

void PushChecked(lua_State *L, int backing, const WriteCheck *check, const char *name) {
    lua_newtable(L);           // the proxy
    lua_createtable(L, 0, 5);  // its metatable
    lua_rawgeti(L, LUA_REGISTRYINDEX, backing);
    lua_setfield(L, -2, "__index");
    lua_rawgeti(L, LUA_REGISTRYINDEX, backing);
    lua_pushlightuserdata(L, const_cast<WriteCheck *>(check));
    lua_pushstring(L, name);
    lua_pushcclosure(L, &CheckedSet, 3);
    lua_setfield(L, -2, "__newindex");
    lua_rawgeti(L, LUA_REGISTRYINDEX, backing);
    lua_pushcclosure(L, &CheckedPairs, 1);
    lua_setfield(L, -2, "__pairs");
    lua_rawgeti(L, LUA_REGISTRYINDEX, backing);
    lua_pushcclosure(L, &CheckedLength, 1);
    lua_setfield(L, -2, "__len");
    lua_pushstring(L, name);  // getmetatable gives this, and setmetatable refuses to change it
    lua_setfield(L, -2, "__metatable");
    lua_setmetatable(L, -2);
}

void GuardGlobals(lua_State *L, std::function<bool(std::string_view)> reserved, std::function<std::string(std::string_view)> said) {
    State *self = Of(L);
    self->reserved_ = std::move(reserved);
    self->said_ = std::move(said);
    lua_newtable(L);
    const int builtins = lua_gettop(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, LUA_RIDX_GLOBALS);
    const int globals = lua_gettop(L);
    // Those set already move behind the guard.
    std::vector<std::string> names;
    lua_pushnil(L);
    while (lua_next(L, globals)) {
        lua_pop(L, 1);
        if (lua_type(L, -1) == LUA_TSTRING) {
            size_t n = 0;
            const char *name = lua_tolstring(L, -1, &n);
            if (self->reserved_(std::string_view(name, n))) names.emplace_back(name, n);
        }
    }
    for (const std::string &name : names) {
        lua_pushlstring(L, name.data(), name.size());
        lua_pushvalue(L, -1);
        lua_rawget(L, globals);
        lua_rawset(L, builtins);
        lua_pushlstring(L, name.data(), name.size());
        lua_pushnil(L);
        lua_rawset(L, globals);
    }
    lua_createtable(L, 0, 2);
    lua_pushcfunction(L, &State::GetGuarded);
    lua_setfield(L, -2, "__index");
    lua_pushcfunction(L, &State::SetGuarded);
    lua_setfield(L, -2, "__newindex");
    lua_setmetatable(L, globals);
    lua_pushvalue(L, builtins);
    self->builtins_ = luaL_ref(L, LUA_REGISTRYINDEX);
    lua_pop(L, 2);
}

void SetGlobal(lua_State *L, const char *name) {
    State *self = Of(L);
    if (self->builtins_ >= 0 && self->reserved_ && self->reserved_(name)) {
        lua_rawgeti(L, LUA_REGISTRYINDEX, self->builtins_);
        lua_insert(L, -2);
        lua_setfield(L, -2, name);
        lua_pop(L, 1);
        return;
    }
    lua_setglobal(L, name);
}

namespace {

// t(key[, args]): upvalue 1 the component (light userdata, or null), 2 the language.
int SayWords(lua_State *L) {
    const int keyType = lua_type(L, 1);
    if (keyType != LUA_TSTRING && keyType != LUA_TNUMBER) return luaL_argerror(L, 1, "t takes the words to look up: t(\"words\"[, {count = n}])");
    if (!lua_isnoneornil(L, 2) && lua_type(L, 2) != LUA_TTABLE) return luaL_argerror(L, 2, "t's arguments are a table: t(\"{n} left\", {n = 3})");
    std::string failed;
    {
        const auto *component = static_cast<const alc::Component *>(lua_touserdata(L, lua_upvalueindex(1)));
        size_t n = 0;
        const char *language = lua_tolstring(L, lua_upvalueindex(2), &n);
        std::wstring key;
        if (keyType == LUA_TNUMBER) {
            key = expr::ToText(expr::Value::Number(lua_tonumber(L, 1)));
        } else {
            size_t k = 0;
            const char *s = lua_tolstring(L, 1, &k);
            key = FromUtf8(std::string_view(s, k));
        }
        expr::Value args;
        std::wstring why;
        if (lua_type(L, 2) == LUA_TTABLE && !ToValue(L, 2, &args, &why)) {
            failed = "t's arguments: " + ToUtf8(why);
        } else {
            const std::wstring words = component ? alc::Words(*component, FromUtf8(std::string_view(language, n)), key, args) : alc::Fill(key, args);
            const std::string utf8 = ToUtf8(words);
            lua_pushlstring(L, utf8.data(), utf8.size());
            return 1;
        }
    }
    lua_pushlstring(L, failed.data(), failed.size());
    return lua_error(L);
}

int LocaleWrite(lua_State *L) {
    return luaL_error(L, "Locale is read-only: it is the lock screen's language and its regional ways, which the person sets");
}

}  // namespace

void SetWords(lua_State *L, const alc::Component *component, const expr::Value &locale) {
    const alc::LocaleInfo info = alc::LocaleFrom(locale);
    Push(L, alc::LocaleValue(info, component));
    const int data = lua_gettop(L);
    lua_newtable(L);           // the table the script sees
    lua_createtable(L, 0, 4);  // its metatable
    lua_pushvalue(L, data);
    lua_setfield(L, -2, "__index");
    lua_pushcfunction(L, &LocaleWrite);
    lua_setfield(L, -2, "__newindex");
    lua_pushvalue(L, data);
    lua_pushcclosure(L, &CheckedPairs, 1);
    lua_setfield(L, -2, "__pairs");
    lua_pushstring(L, "Locale");  // getmetatable gives this, and setmetatable refuses to change it
    lua_setfield(L, -2, "__metatable");
    lua_setmetatable(L, -2);
    SetGlobal(L, "Locale");
    lua_pop(L, 1);  // the data
    lua_pushlightuserdata(L, const_cast<alc::Component *>(component));
    const std::string language = ToUtf8(info.language);
    lua_pushlstring(L, language.data(), language.size());
    lua_pushcclosure(L, &SayWords, 2);
    SetGlobal(L, "t");
}

namespace {

// The moment it is now, and this computer's time then.
uint64_t Now(SYSTEMTIME *local) {
    GetLocalTime(local);
    FILETIME f{};
    GetSystemTimeAsFileTime(&f);
    return zones::MomentOf(*local, (uint64_t)f.dwHighDateTime << 32 | f.dwLowDateTime);
}

// Time.at(zone): upvalue 1 the clock's format and style (zones::ClockValue).
int ZoneTime(lua_State *L) {
    if (lua_type(L, 1) != LUA_TSTRING)
        return luaL_argerror(L, 1, "Time.at takes a time zone's name: Time.at(\"Asia/Tokyo\") or Time.at(\"Tokyo Standard Time\")");
    size_t n = 0;
    const char *name = lua_tolstring(L, 1, &n);
    expr::Value clock;
    ToValue(L, lua_upvalueindex(1), &clock);
    RegionalFormat format;
    ClockStyle style;
    zones::ClockFrom(clock, &format, &style);
    SYSTEMTIME local{};
    const uint64_t now = Now(&local);
    Push(L, zones::At(expr::Value::String(FromUtf8(std::string_view(name, n))), now, local, format, style));
    return 1;
}

// Time's fields: upvalue 1 Time.at.
int TimeField(lua_State *L) {
    const char *key = lua_tostring(L, 2);
    if (key && std::strcmp(key, "at") == 0) {
        lua_pushvalue(L, lua_upvalueindex(1));
    } else if (key && std::strcmp(key, "offset") == 0) {
        SYSTEMTIME local{};
        lua_pushinteger(L, zones::LocalOffset(Now(&local)));
    } else {
        lua_pushnil(L);
    }
    return 1;
}

int TimeWrite(lua_State *L) {
    return luaL_error(L, "Time is read-only: Time.at(zone) gives the time in a time zone, Time.offset this computer's offset from UTC");
}

}  // namespace

void SetTime(lua_State *L, const expr::Value &clock, const expr::Value &locale) {
    expr::Value c = clock;
    if (!c.table()) {
        const alc::LocaleInfo info = alc::LocaleFrom(locale);
        ClockStyle style;
        style.hours = info.hour12 ? ClockHours::H12 : ClockHours::H24;
        c = zones::ClockValue(StandardFormat(info.language.empty() ? L"en-US" : info.language), style);
    }
    lua_newtable(L);           // the table the script sees: everything is read through __index
    lua_createtable(L, 0, 3);  // its metatable
    Push(L, c);
    lua_pushcclosure(L, &ZoneTime, 1);
    lua_pushcclosure(L, &TimeField, 1);
    lua_setfield(L, -2, "__index");
    lua_pushcfunction(L, &TimeWrite);
    lua_setfield(L, -2, "__newindex");
    lua_pushstring(L, "Time");  // getmetatable gives this, and setmetatable refuses to change it
    lua_setfield(L, -2, "__metatable");
    lua_setmetatable(L, -2);
    SetGlobal(L, "Time");
}

void SetSecrets(lua_State *L, const std::map<std::wstring, std::wstring> &secrets) {
    if (lua_getglobal(L, "Secret") != LUA_TTABLE) {
        lua_pop(L, 1);
        lua_newtable(L);
        lua_pushvalue(L, -1);
        SetGlobal(L, "Secret");
    }
    const int t = lua_gettop(L);
    lua_pushnil(L);
    while (lua_next(L, t)) {
        lua_pop(L, 1);
        lua_pushvalue(L, -1);
        lua_pushnil(L);
        lua_rawset(L, t);
    }
    for (const auto &[id, value] : secrets) {
        const std::string name = ToUtf8(id), text = ToUtf8(value), shown = "<secret " + name + ">";
        lua_pushlstring(L, name.data(), name.size());
        lua_newtable(L);  // the object
        lua_newtable(L);  // its metatable
        lua_newtable(L);  // its methods
        lua_pushlstring(L, text.data(), text.size());
        lua_pushcclosure(L, [](lua_State *L) {
            lua_pushvalue(L, lua_upvalueindex(1));
            return 1;
        }, 1);
        lua_setfield(L, -2, "read");
        lua_setfield(L, -2, "__index");
        lua_pushlstring(L, shown.data(), shown.size());
        lua_pushcclosure(L, [](lua_State *L) {
            lua_pushvalue(L, lua_upvalueindex(1));
            return 1;
        }, 1);
        lua_setfield(L, -2, "__tostring");
        lua_setmetatable(L, -2);
        lua_rawset(L, t);
    }
    lua_pop(L, 1);
}

State::State(size_t memoryLimit) : limit_(memoryLimit) {
    L_ = lua_newstate(&State::Allocate, this);
    if (!L_) return;
    *static_cast<State **>(lua_getextraspace(L_)) = this;
    // A Lua error outside any protected call would end the process; everything here runs
    // protected, so this only ever stops one that slipped through.
    lua_atpanic(L_, [](lua_State *) -> int { std::abort(); });
    if (!Protected([this](lua_State *) {
            if (!Open()) luaL_error(L_, "the libraries could not be opened");
        })) {
        lua_close(L_);
        L_ = nullptr;
    }
}

State::~State() {
    if (L_) lua_close(L_);
}

void *State::Allocate(void *ud, void *p, size_t osize, size_t nsize) {
    auto *s = static_cast<State *>(ud);
    // Without a block, osize says what kind of object is made, not a size.
    const size_t old = p ? osize : 0;
    if (nsize == 0) {
        std::free(p);
        s->used_ -= old;
        return nullptr;
    }
    if (nsize > old && s->used_ - old + nsize > s->limit_) return nullptr;
    void *q = std::realloc(p, nsize);
    if (!q) return nullptr;
    s->used_ = s->used_ - old + nsize;
    return q;
}

void State::Hook(lua_State *L, lua_Debug *) {
    State *s = Of(L);
    if (s->interrupt_) {
        lua_sethook(L, &State::Hook, LUA_MASKCOUNT, 1);
        luaL_error(L, "%s", kStopped);
    }
    if (!s->armed_) return;
    s->budget_ -= kHookCount;
    if (s->budget_ <= 0 || s->over_) {
        // From now every instruction fails, so a pcall that caught this cannot carry on.
        s->over_ = true;
        lua_sethook(L, &State::Hook, LUA_MASKCOUNT, 1);
        luaL_error(L, "%s", kOverBudget);
    }
}

void State::Arm(long long instructions) {
    armed_ = instructions > 0;
    budget_ = instructions;
    over_ = false;
    interrupt_ = 0;
    if (L_) lua_sethook(L_, &State::Hook, LUA_MASKCOUNT, kHookCount);
}

bool State::Protected(const std::function<void(lua_State *)> &f, std::string *error) {
    if (!L_) {
        if (error) *error = "no Lua state";
        return false;
    }
    const int top = lua_gettop(L_);
    if (!lua_checkstack(L_, 4)) {
        if (error) *error = "the Lua stack is full";
        return false;
    }
    lua_pushcfunction(L_, &Trampoline);
    lua_pushlightuserdata(L_, const_cast<std::function<void(lua_State *)> *>(&f));
    const int status = lua_pcall(L_, 1, LUA_MULTRET, 0);
    if (status == LUA_OK) return true;
    if (error) {
        const char *message = lua_type(L_, -1) == LUA_TSTRING ? lua_tostring(L_, -1) : nullptr;
        *error = message ? message : status == LUA_ERRMEM ? "not enough memory" : "an error that is not a message";
    }
    lua_settop(L_, top);
    return false;
}

bool State::Load(std::string_view source, const std::string &chunk, int firstLine, std::string *error, int *ref) {
    std::string text;
    // The lines before the script's first, so that Lua counts the file's lines.
    if (firstLine > 1) text.assign((size_t)std::min(firstLine - 1, 1000000), '\n');
    text.append(source);
    bool loaded = false;
    std::string why;
    const int top = lua_gettop(L_);
    const bool ok = Protected(
        [&](lua_State *L) {
            if (luaL_loadbufferx(L, text.data(), text.size(), ("@" + chunk).c_str(), "t") == LUA_OK) {
                loaded = true;
                if (ref) *ref = luaL_ref(L, LUA_REGISTRYINDEX);
                return;  // otherwise the function stays on the stack
            }
            why = lua_type(L, -1) == LUA_TSTRING ? lua_tostring(L, -1) : "it does not compile";
            lua_pop(L, 1);
        },
        &why);
    if (ok && loaded && lua_gettop(L_) == top + (ref ? 0 : 1)) return true;
    lua_settop(L_, top);
    if (error) *error = why;
    return false;
}

int State::Print(lua_State *L) {
    State *s = Of(L);
    std::string line;
    const int n = lua_gettop(L);
    for (int i = 1; i <= n && line.size() < kMaxPrint; ++i) {
        size_t length = 0;
        const char *text = luaL_tolstring(L, i, &length);
        if (i > 1) line += '\t';
        line.append(text, std::min(length, kMaxPrint));
        lua_pop(L, 1);
    }
    if (line.size() > kMaxPrint) line.resize(kMaxPrint);
    if (s->print_) s->print_(line);
    return 0;
}

int State::LoadText(lua_State *L) {
    // load(chunk [, chunkname [, mode [, env]]]) with the mode made "t", keeping whether env was
    // given at all: load treats a missing env and a nil one differently.
    while (lua_gettop(L) < 2) lua_pushnil(L);
    if (lua_gettop(L) < 3) {
        lua_pushliteral(L, "t");
    } else {
        lua_pushliteral(L, "t");
        lua_replace(L, 3);
    }
    lua_pushvalue(L, lua_upvalueindex(1));
    lua_insert(L, 1);
    lua_call(L, lua_gettop(L) - 1, LUA_MULTRET);
    return lua_gettop(L);
}

int State::Date(lua_State *L) {
    if (!lua_isnoneornil(L, 2)) {
        int isInteger = 0;
        const lua_Integer t = lua_tointegerx(L, 2, &isInteger);
        if (!isInteger || t < 0 || t > kLatestTime) return luaL_argerror(L, 2, "a time from 1970 to the year 3000");
    }
    const int n = lua_gettop(L);
    lua_pushvalue(L, lua_upvalueindex(1));
    lua_insert(L, 1);
    lua_call(L, n, LUA_MULTRET);
    return lua_gettop(L);
}

int State::Require(lua_State *L) {
    size_t length = 0;
    const char *name = luaL_checklstring(L, 1, &length);
    const std::string path = ModulePath(std::string_view(name, length));
    if (path.empty()) return luaL_error(L, "require: \"%s\" is not a module name", name);
    lua_settop(L, 1);
    if (lua_getfield(L, LUA_REGISTRYINDEX, kModules) != LUA_TTABLE) {
        lua_pop(L, 1);
        lua_newtable(L);
        lua_pushvalue(L, -1);
        lua_setfield(L, LUA_REGISTRYINDEX, kModules);
    }
    // 2: the modules loaded so far
    lua_getfield(L, 2, name);
    if (lua_touserdata(L, -1) == &loading) return luaL_error(L, "require: %s requires itself", path.c_str());
    if (!lua_isnil(L, -1)) return 1;
    lua_pop(L, 1);
    State *s = Of(L);
    const auto it = s->modules_.find(std::string(name, length));
    if (it == s->modules_.end()) return luaL_error(L, "require: there is no %s in this component", path.c_str());
    lua_pushlightuserdata(L, &loading);
    lua_setfield(L, 2, name);
    if (luaL_loadbufferx(L, it->second.data(), it->second.size(), ("@" + path).c_str(), "t") != LUA_OK) {
        lua_pushnil(L);
        lua_setfield(L, 2, name);
        return lua_error(L);
    }
    lua_pushvalue(L, 1);
    if (lua_pcall(L, 1, 1, 0) != LUA_OK) {
        lua_pushnil(L);
        lua_setfield(L, 2, name);
        return lua_error(L);
    }
    if (lua_isnil(L, -1)) {
        lua_pop(L, 1);
        lua_pushboolean(L, 1);
    }
    lua_pushvalue(L, -1);
    lua_setfield(L, 2, name);
    return 1;
}

bool State::Open() {
    lua_State *L = L_;
    luaL_requiref(L, LUA_GNAME, luaopen_base, 1);
    lua_pop(L, 1);
    for (const char *gone : {"dofile", "loadfile"}) {
        lua_pushnil(L);
        lua_setglobal(L, gone);
    }
    lua_getglobal(L, "load");
    lua_pushcclosure(L, &State::LoadText, 1);
    lua_setglobal(L, "load");
    lua_pushcfunction(L, &State::Print);
    lua_setglobal(L, "print");
    luaL_requiref(L, LUA_COLIBNAME, luaopen_coroutine, 1);
    luaL_requiref(L, LUA_TABLIBNAME, luaopen_table, 1);
    luaL_requiref(L, LUA_MATHLIBNAME, luaopen_math, 1);
    luaL_requiref(L, LUA_UTF8LIBNAME, luaopen_utf8, 1);
    luaL_requiref(L, LUA_STRLIBNAME, luaopen_string, 1);
    lua_pushnil(L);
    lua_setfield(L, -2, "dump");  // strings have the same table as their methods
    lua_pop(L, 5);
    // os: the clock and the calendar, nothing that touches the machine.
    luaopen_os(L);
    lua_newtable(L);
    lua_getfield(L, -2, "time");
    lua_setfield(L, -2, "time");
    lua_getfield(L, -2, "clock");
    lua_setfield(L, -2, "clock");
    lua_getfield(L, -2, "date");
    lua_pushcclosure(L, &State::Date, 1);
    lua_setfield(L, -2, "date");
    lua_setglobal(L, "os");
    lua_pop(L, 1);
    lua_pushcfunction(L, &State::Require);
    lua_setglobal(L, "require");
    OpenJson(L);
    OpenDecoders(L);
    lua_sethook(L, &State::Hook, LUA_MASKCOUNT, kHookCount);
    return true;
}

bool Check(std::string_view source, int firstLine, std::wstring *error) {
    State state(16ull * 1024 * 1024);
    if (!state.ok()) {
        if (error) *error = L"the script could not be checked";
        return false;
    }
    std::string why;
    if (state.Load(source, "script", firstLine, &why)) return true;
    // "script:12: unexpected symbol near 'x'" reads as "line 12: unexpected symbol near 'x'".
    std::wstring text = FromUtf8(why);
    if (text.compare(0, 7, L"script:") == 0) text = L"line " + text.substr(7);
    if (error) *error = text;
    return false;
}

// --- values ---------------------------------------------------------------------------------

void Push(lua_State *L, const expr::Value &v) {
    luaL_checkstack(L, 4, "the value is too deep");
    switch (v.type()) {
        case expr::Value::Type::Nil: lua_pushnil(L); return;
        case expr::Value::Type::Boolean: lua_pushboolean(L, v.boolean()); return;
        case expr::Value::Type::Number: {
            const double n = v.number();
            if (std::isfinite(n) && n == std::floor(n) && std::fabs(n) < 9007199254740992.0) lua_pushinteger(L, (lua_Integer)n);
            else lua_pushnumber(L, n);
            return;
        }
        case expr::Value::Type::String: {
            const std::string s = ToUtf8(v.string());
            lua_pushlstring(L, s.data(), s.size());
            return;
        }
        case expr::Value::Type::Table: {
            const expr::Table *t = v.table();
            lua_createtable(L, (int)std::min<size_t>(t->list.size(), 1 << 20), (int)std::min<size_t>(t->fields.size(), 1 << 20));
            for (size_t i = 0; i < t->list.size(); ++i) {
                Push(L, t->list[i]);
                lua_rawseti(L, -2, (lua_Integer)(i + 1));
            }
            for (const auto &[key, value] : t->fields) {
                const std::string k = ToUtf8(key);
                lua_pushlstring(L, k.data(), k.size());
                Push(L, value);
                lua_rawset(L, -3);
            }
            return;
        }
    }
    lua_pushnil(L);
}

namespace {

struct Converter {
    lua_State *L;
    std::vector<const void *> open;  // the tables being converted, to catch one holding itself
    size_t count = 0;
    std::wstring why;

    bool Fail(const std::wstring &w) {
        if (why.empty()) why = w;
        return false;
    }

    bool Key(int index, std::wstring *out) {
        size_t length = 0;
        const char *s = lua_tolstring(L, index, &length);
        if (!ValidUtf8(std::string_view(s, length))) return Fail(L"a table has a key that is not UTF-8 text");
        *out = FromUtf8(std::string_view(s, length));
        return true;
    }

    bool Convert(int index, expr::Value *out, int depth) {
        index = lua_absindex(L, index);
        if (++count > kMaxConverted) return Fail(L"the value holds too many values");
        switch (lua_type(L, index)) {
            case LUA_TNIL: *out = expr::Value(); return true;
            case LUA_TBOOLEAN: *out = expr::Value::Boolean(lua_toboolean(L, index) != 0); return true;
            case LUA_TNUMBER: {
                const double n = lua_isinteger(L, index) ? (double)lua_tointeger(L, index) : (double)lua_tonumber(L, index);
                if (!std::isfinite(n)) return Fail(L"a number is not finite");
                *out = expr::Value::Number(n);
                return true;
            }
            case LUA_TSTRING: {
                size_t length = 0;
                const char *s = lua_tolstring(L, index, &length);
                if (!ValidUtf8(std::string_view(s, length))) return Fail(L"a string is not UTF-8 text");
                *out = expr::Value::String(FromUtf8(std::string_view(s, length)));
                return true;
            }
            case LUA_TTABLE: break;
            default: return Fail(std::wstring(L"a ") + FromUtf8(luaL_typename(L, index)) + L" cannot be kept");
        }
        if (depth >= kMaxDepth) return Fail(L"tables are nested too deep");
        const void *self = lua_topointer(L, index);
        if (std::find(open.begin(), open.end(), self) != open.end()) return Fail(L"a table holds itself");
        if (!lua_checkstack(L, 6)) return Fail(L"tables are nested too deep");
        open.push_back(self);
        // What kind of keys it has: 1..n alone make a list, strings alone a record.
        size_t entries = 0, strings = 0;
        lua_Integer largest = 0;
        bool integers = true;
        lua_pushnil(L);
        while (lua_next(L, index)) {
            ++entries;
            if (lua_type(L, -2) == LUA_TSTRING) {
                ++strings;
                integers = false;
            } else if (lua_isinteger(L, -2) && lua_tointeger(L, -2) >= 1) {
                largest = std::max(largest, lua_tointeger(L, -2));
            } else {
                integers = false;
            }
            lua_pop(L, 1);
            if (entries > kMaxConverted) {
                lua_pop(L, 1);
                open.pop_back();
                return Fail(L"a table holds too many values");
            }
        }
        auto table = std::make_shared<expr::Table>();
        if (entries == 0) {
            // An empty table is an empty list.
        } else if (integers && (size_t)largest == entries) {
            table->list.resize(entries);
            for (size_t i = 1; i <= entries; ++i) {
                lua_rawgeti(L, index, (lua_Integer)i);
                const bool ok = Convert(-1, &table->list[i - 1], depth + 1);
                lua_pop(L, 1);
                if (!ok) return open.pop_back(), false;
            }
        } else if (strings == entries) {
            lua_pushnil(L);
            while (lua_next(L, index)) {
                std::wstring key;
                expr::Value value;
                if (!Key(-2, &key) || !Convert(-1, &value, depth + 1)) {
                    lua_pop(L, 2);
                    open.pop_back();
                    return false;
                }
                lua_pop(L, 1);
                table->fields.emplace(std::move(key), std::move(value));
            }
        } else {
            open.pop_back();
            return Fail(L"a table is neither a list (keys 1 to n) nor a record (keys that are strings)");
        }
        open.pop_back();
        *out = expr::Value::Of(std::move(table));
        return true;
    }
};

}  // namespace

bool ToValue(lua_State *L, int index, expr::Value *out, std::wstring *why) {
    Converter c{L};
    expr::Value v;
    if (!c.Convert(index, &v, 0)) {
        if (why) *why = c.why;
        return false;
    }
    *out = std::move(v);
    return true;
}

bool Same(const expr::Value &a, const expr::Value &b) {
    if (a.type() != b.type()) return false;
    if (a.type() != expr::Value::Type::Table) return a == b;
    const expr::Table *x = a.table(), *y = b.table();
    if (x == y) return true;
    if (!x || !y || x->list.size() != y->list.size() || x->fields.size() != y->fields.size()) return false;
    for (size_t i = 0; i < x->list.size(); ++i)
        if (!Same(x->list[i], y->list[i])) return false;
    auto i = x->fields.begin();
    auto j = y->fields.begin();
    for (; i != x->fields.end(); ++i, ++j)
        if (i->first != j->first || !Same(i->second, j->second)) return false;
    return true;
}

}  // namespace animelogon::luaenv
