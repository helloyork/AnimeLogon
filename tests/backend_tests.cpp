// Format 2 components' backends: the trimmed Lua they run in, the script's API (store diffs, calls,
// timers, waits, budgets), the messages around them, the import's compile check, the markup's calls
// and pending:, and backend.exe in its sandbox on this machine.
#include "boxes.h"
#include "check.h"

#include <windows.h>
#include <psapi.h>

#include <chrono>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#include "lauxlib.h"
#include "lua.h"

#include "animelogon/alc.h"
#include "animelogon/alcrender.h"
#include "animelogon/backendhost.h"
#include "animelogon/backendlink.h"
#include "animelogon/backendruntime.h"
#include "animelogon/backendwire.h"
#include "animelogon/capabilities.h"
#include "animelogon/luaenv.h"
#include "animelogon/paths.h"
#include "animelogon/scriptcheck.h"
#include "animelogon/text.h"
#include "press.h"

using namespace animelogon;
using backend::Kind;
using backend::Message;

namespace {

// Runs `code` in `state` as one budgeted run: "" when it ran, otherwise the error. `result` gets
// what it returned, as text.
std::string Run(luaenv::State &state, const std::string &code, std::string *result = nullptr, long long budget = 2'000'000) {
    std::string error;
    if (!state.Load(code, "test", 1, &error)) return "compile: " + error;
    state.Arm(budget);
    lua_State *L = state.L();
    const int status = lua_pcall(L, 0, 1, 0);
    state.Disarm();
    if (status != LUA_OK) {
        error = lua_type(L, -1) == LUA_TSTRING ? lua_tostring(L, -1) : "?";
        lua_pop(L, 1);
        return error.empty() ? "?" : error;
    }
    if (result) {
        size_t n = 0;
        const char *s = luaL_tolstring(L, -1, &n);
        result->assign(s, n);
        lua_pop(L, 1);
    }
    lua_pop(L, 1);
    return "";
}

std::string Value(luaenv::State &state, const std::string &expression) {
    std::string out;
    const std::string error = Run(state, "return " + expression, &out);
    return error.empty() ? out : "error: " + error;
}

expr::Value Num(double n) { return expr::Value::Number(n); }
expr::Value Str(const wchar_t *s) { return expr::Value::String(s); }
expr::Value Record(std::initializer_list<std::pair<const wchar_t *, expr::Value>> fields) {
    auto t = std::make_shared<expr::Table>();
    for (const auto &[k, v] : fields) t->fields[k] = v;
    return expr::Value::Of(std::move(t));
}
expr::Value List(std::initializer_list<expr::Value> items) {
    auto t = std::make_shared<expr::Table>();
    t->list.assign(items.begin(), items.end());
    return expr::Value::Of(std::move(t));
}

// A runtime driven by hand: what it sends, and a clock the test moves.
struct Bench {
    std::vector<Message> sent;
    double now = 100.0;
    backend::Runtime runtime{[this](const Message &m) { sent.push_back(m); }, [this] { return now; }};

    bool Start(const std::string &source, expr::Value store = {}, std::vector<backend::Instance> instances = {}) {
        Message m;
        m.kind = Kind::Start;
        m.component = L"c1";
        m.source = source;
        m.line = 1;
        m.store = store;
        m.instances = std::move(instances);
        m.instructions = 2'000'000;
        m.memory = 32ull * 1024 * 1024;
        m.locked = true;
        m.user = L"alt";
        return runtime.Start(m);
    }
    void Call(uint64_t id, const wchar_t *function, std::vector<expr::Value> args = {}, const wchar_t *caller = L"i1") {
        Message m;
        m.kind = Kind::Call;
        m.id = id;
        m.function = function;
        m.values = std::move(args);
        m.caller = caller;
        runtime.Take(m);
    }
    std::vector<Message> Of(Kind kind) const {
        std::vector<Message> out;
        for (const Message &m : sent)
            if (m.kind == kind) out.push_back(m);
        return out;
    }
    bool Logged(const std::wstring &words) const {
        for (const Message &m : sent)
            if (m.kind == Kind::Log && m.text.find(words) != std::wstring::npos) return true;
        return false;
    }
    // The place in `sent` of the first message of `kind` (with `id` for a Reply), -1 for none.
    int Where(Kind kind, uint64_t id = 0) const {
        for (size_t i = 0; i < sent.size(); ++i)
            if (sent[i].kind == kind && (kind != Kind::Reply || sent[i].id == id)) return (int)i;
        return -1;
    }
};

std::wstring Scratch(const wchar_t *name) {
    wchar_t temp[MAX_PATH], longer[MAX_PATH];
    GetTempPathW(MAX_PATH, temp);
    const DWORD n = GetLongPathNameW(temp, longer, ARRAYSIZE(longer));
    std::wstring dir = std::wstring(n ? longer : temp) + L"animelogon-backend-" + name + L"-" + std::to_wstring(GetCurrentProcessId());
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir;
}

void WriteText(const std::wstring &path, const std::string &text) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    DWORD wrote = 0;
    WriteFile(h, text.data(), (DWORD)text.size(), &wrote, nullptr);
    CloseHandle(h);
}

std::shared_ptr<alc::Component> Parse(const std::wstring &markup, std::wstring *error = nullptr) {
    auto c = std::make_shared<alc::Component>();
    std::wstring why;
    if (!alc::Parse(ToUtf8(L"<meta format=\"2\" name=\"t\" author=\"t\"/>\n" + markup), c.get(), &why)) {
        if (error) *error = why;
        return nullptr;
    }
    return c;
}

bool SandboxMissing(const std::wstring &why) {
    for (const wchar_t *part : {L"isolated renderer could not start", L"creating the", L"restricting the", L"setting the",
                                L"starting backend.exe", L"selecting the private"})
        if (why.find(part) != std::wstring::npos) return true;
    return false;
}

}  // namespace

// --- the trimmed Lua ----------------------------------------------------------------------------

TEST(BackendLuaHasOnlyWhatAScriptMayUse) {
    luaenv::State s;
    CHECK(s.ok());
    for (const char *gone : {"io", "debug", "package", "dofile", "loadfile", "string.dump", "os.execute", "os.remove", "os.rename",
                             "os.getenv", "os.exit", "os.tmpname", "os.setlocale", "require ~= nil and package"})
        CHECK(Value(s, std::string("type(") + gone + ")") == "nil");
    for (const char *there : {"os.time", "os.date", "os.clock", "coroutine.create", "utf8.char", "math.floor", "table.concat",
                              "string.format", "json.decode", "json.encode", "require", "load", "pcall", "print"})
        CHECK(Value(s, std::string("type(") + there + ")") == "function");
    CHECK(Value(s, "('x'):rep(3)") == "xxx");
    CHECK(Value(s, "type(('x').dump)") == "nil");
    CHECK(Value(s, "os.date('!%Y', 0)") == "1970");
    CHECK(Value(s, "select(2, pcall(os.date, '%c', -5))").find("1970 to the year 3000") != std::string::npos);
    // A conversion Windows' C library would end the process for is refused by Lua first.
    CHECK(Value(s, "select(2, pcall(os.date, '%Q'))").find("invalid conversion") != std::string::npos);
}

TEST(BackendLuaRefusesBytecode) {
    luaenv::State s;
    // A precompiled chunk starts with ESC "Lua"; load and the script's own text both refuse it.
    CHECK(Value(s, "select(2, load('\\27Lua\\84\\0'))").find("binary chunk") != std::string::npos);
    CHECK(Value(s, "select(2, load('\\27Lua', 'x', 'b'))").find("binary chunk") != std::string::npos);
    std::string error;
    CHECK(!s.Load(std::string("\x1bLua\x54", 4), "x", 1, &error) && error.find("binary chunk") != std::string::npos);
    // Text still loads, with or without an environment.
    CHECK(Value(s, "load('return 1 + 1')()") == "2");
    CHECK(Value(s, "load('return x', 'c', 't', {x = 5})()") == "5");
}

TEST(BackendRequireReadsTheComponentsOwnLibAlone) {
    luaenv::State s;
    s.SetModules({{"util", "local M = {} function M.twice(x) return x * 2 end return M"},
                  {"loop", "return require 'loop'"},
                  {"broken", "error('nope')"}});
    CHECK(Value(s, "require('util').twice(21)") == "42");
    CHECK(Value(s, "require('util') == require('util')") == "true");
    CHECK(Value(s, "select(2, pcall(require, '../secret'))").find("not a module name") != std::string::npos);
    CHECK(Value(s, "select(2, pcall(require, 'io'))").find("no lib/io.lua") != std::string::npos);
    CHECK(Value(s, "select(2, pcall(require, 'Util'))").find("not a module name") != std::string::npos);
    CHECK(Value(s, "select(2, pcall(require, 'loop'))").find("requires itself") != std::string::npos);
    CHECK(Value(s, "select(2, pcall(require, 'broken'))").find("nope") != std::string::npos);
    CHECK(luaenv::ModulePath("ui_list") == "lib/ui_list.lua");
    CHECK(luaenv::ModulePath("a.b").empty() && luaenv::ModulePath("").empty() && luaenv::ModulePath(std::string(33, 'a')).empty());
}

TEST(BackendRunsStopAtTheirBudget) {
    luaenv::State s;
    CHECK(Run(s, "while true do end", nullptr, 1'000'000).find(luaenv::kOverBudget) != std::string::npos);
    // A pcall that catches it cannot carry on: every instruction after it fails again.
    CHECK(Run(s, "while true do pcall(function() while true do end end) end", nullptr, 1'000'000).find(luaenv::kOverBudget) !=
          std::string::npos);
    CHECK(Run(s, "for i = 1, 3 do coroutine.resume(coroutine.create(function() while true do end end)) end while true do end", nullptr,
              1'000'000)
              .find(luaenv::kOverBudget) != std::string::npos);
    // The next run has its budget again.
    CHECK(Value(s, "1 + 1") == "2");
    s.Arm(1'000'000'000);
    s.Interrupt();
    std::string error;
    CHECK(s.Load("while true do end", "x", 1, &error));
    CHECK(lua_pcall(s.L(), 0, 0, 0) != LUA_OK);
    CHECK(std::string(lua_tostring(s.L(), -1)).find(luaenv::kStopped) != std::string::npos);
    lua_pop(s.L(), 1);
    s.Disarm();
}

TEST(BackendScriptsStayWithinTheirMemory) {
    luaenv::State s(8ull * 1024 * 1024);
    CHECK(Run(s, "local t = {} for i = 1, 1e7 do t[i] = string.rep('x', 1000) .. i end").find("not enough memory") != std::string::npos);
    CHECK(Run(s, "return string.rep('x', 64 * 1024 * 1024)").find("not enough memory") != std::string::npos);
    CHECK(s.used() <= s.limit());
    // Still usable afterwards.
    lua_gc(s.L(), LUA_GCCOLLECT);
    CHECK(Value(s, "#string.rep('y', 1000)") == "1000");
}

TEST(BackendScriptCompileErrorsSayTheLine) {
    std::wstring why;
    CHECK(luaenv::Check("local x = 1\nreturn x", 5, &why));
    CHECK(!luaenv::Check("local x = = 1", 12, &why) && why.compare(0, 8, L"line 12:") == 0);
    CHECK(!luaenv::Check("\x1bLua", 1, &why));
    // The import's check names which script.
    std::wstring error;
    auto c = Parse(L"<script lang=\"lua\" context=\"service\">\nfunction Service.go(\nend\n</script>\n<div><span>a</span></div>", &error);
    CHECK(c != nullptr);
    if (c) {
        CHECK(!scriptcheck::Compiles(*c, {}, &why));
        CHECK(why.find(L"backend script does not compile: line 4:") != std::wstring::npos);
    }
    auto ok = Parse(L"<script lang=\"lua\" context=\"service\">\nfunction Service.go() return 1 end\n</script>\n<div><span>a</span></div>");
    CHECK(ok && scriptcheck::Compiles(*ok, {{L"lib/util.lua", "return {}"}}, &why));
    CHECK(ok && !scriptcheck::Compiles(*ok, {{L"lib/util.lua", "return {"}}, &why) && why.find(L"lib/util.lua does not compile: line 1:") == 0);
    auto front = Parse(L"<script lang=\"lua\">\nlocal = 1\n</script>\n<div><span>a</span></div>", &error);
    if (!front) std::printf("  %ls\n", error.c_str());
    CHECK(front && !scriptcheck::Compiles(*front, {}, &why));
    CHECK(why.find(L"frontend script does not compile: line 3:") != std::wstring::npos);
}

TEST(BackendScriptsServiceFunctionsAreFoundForAWarning) {
    const auto defined = scriptcheck::Defined(L"function Service.finish(i) end\nService.add = function() end\nlocal x = Service.read\n"
                                              L"if Service.a == 1 then end\nfunction  Service.spaced() end\nmyservice.no = 1");
    CHECK(defined.count(L"finish") && defined.count(L"add") && defined.count(L"spaced"));
    CHECK(!defined.count(L"read") && !defined.count(L"a") && !defined.count(L"no"));
    auto c = Parse(L"<script lang=\"lua\" context=\"service\">\nfunction Service.finish() end\n</script>\n"
                   L"<div><p><button on:click={Service.finish(1)} on:longpress={Service.other()}><span>a</span></button></p></div>");
    CHECK(c != nullptr);
    if (c) {
        const auto called = scriptcheck::Called(*c);
        CHECK(called.size() == 2 && called.count(L"finish") && called.count(L"other"));
        bool listed = false;
        for (const alc::Capability &cap : alc::CapabilitiesOf(*c)) listed = listed || cap.id == "backend";
        CHECK(listed);
    }
}

TEST(BackendJsonReadsAndWritesStrictly) {
    luaenv::State s;
    CHECK(Value(s, "json.decode('{\"a\":[1,2.5,true,null,\"x\\\\u00e9\\\\ud83d\\\\ude00\"]}').a[2]") == "2.5");
    CHECK(Value(s, "math.type(json.decode('[3]')[1])") == "integer");
    CHECK(Value(s, "json.decode('\"\\\\u00e9\"')") == "\xc3\xa9");
    CHECK(Value(s, "json.decode('\"\\\\ud83d\\\\ude00\"')") == "\xf0\x9f\x98\x80");
    CHECK(Value(s, "select(2, json.decode('[1,]'))").find("byte") != std::string::npos);
    CHECK(Value(s, "select(2, json.decode('{\"a\":1} x'))").find("text after") != std::string::npos);
    CHECK(Value(s, "select(2, json.decode('\"\\\\ud800\"'))").find("lone surrogate") != std::string::npos);
    CHECK(Value(s, "select(2, json.decode(string.rep('[', 100) .. string.rep(']', 100)))").find("too deep") != std::string::npos);
    CHECK(Value(s, "json.encode({a = {1, 2}, b = 'q\"'})").find("\"a\":[1,2]") != std::string::npos);
    CHECK(Value(s, "json.encode({})") == "[]");
    CHECK(Value(s, "select(2, json.encode({1, x = 2}))").find("neither a list") != std::string::npos);
    CHECK(Value(s, "select(2, (function() local t = {} t.t = t return json.encode(t) end)())").find("holds itself") != std::string::npos);
    CHECK(Value(s, "select(2, json.encode(0/0))").find("not finite") != std::string::npos);
}

TEST(BackendValuesCrossBetweenLuaAndAnimeLogon) {
    luaenv::State s;
    lua_State *L = s.L();
    expr::Value v;
    std::wstring why;
    auto convert = [&](const std::string &code) {
        std::string error;
        CHECK(s.Load("return " + code, "x", 1, &error));
        lua_pcall(L, 0, 1, 0);
        const bool ok = luaenv::ToValue(L, -1, &v, &why);
        lua_pop(L, 1);
        return ok;
    };
    CHECK(convert("{1, 'a', true, {x = 2}}") && v.table() && v.table()->list.size() == 4);
    CHECK(convert("{}") && v.table() && v.table()->list.empty() && v.table()->fields.empty());
    CHECK(!convert("{1, x = 2}") && why.find(L"neither a list") != std::wstring::npos);
    CHECK(!convert("{[1] = 1, [3] = 3}"));
    CHECK(!convert("print") && why.find(L"function") != std::wstring::npos);
    CHECK(!convert("'\\255'") && why.find(L"UTF-8") != std::wstring::npos);
    CHECK(!convert("0/0"));
    CHECK(!convert("(function() local t = {} t[1] = t return t end)()") && why.find(L"holds itself") != std::wstring::npos);
    const expr::Value round = Record({{L"list", List({Num(1), Str(L"é")})}, {L"n", Num(2.5)}});
    luaenv::Push(L, round);
    CHECK(luaenv::ToValue(L, -1, &v, &why) && luaenv::Same(v, round) && expr::Equal(v, round));
    lua_pop(L, 1);
}

// --- the messages -------------------------------------------------------------------------------

TEST(BackendMessagesReadBackExactly) {
    Message m;
    m.kind = Kind::Start;
    m.component = L"0123456789abcdef";
    m.name = L"Today ✓";
    m.locked = true;
    m.user = L"alt";
    m.source = "print('hi')";
    m.line = 7;
    m.modules = {{"util", "return 1"}};
    m.memory = 1234;
    m.instructions = 5678;
    m.store = Record({{L"tasks", List({Record({{L"title", Str(L"a")}, {L"done", expr::Value::Boolean(false)}})})}});
    m.priv = Record({{L"cursor", Num(3)}});
    m.instances = {{L"c", L"i1", L"theme1", L"\\\\.\\DISPLAY1", {{L"rows", L"6"}}, Record({{L"rows", Num(6)}})}};
    m.id = 99;
    m.function = L"finish";
    m.caller = L"i1";
    m.values = {Num(1), expr::Value(), Str(L"x")};
    m.ok = true;
    m.text = L"why";
    m.block = backend::Block::Private;
    m.from = backend::Source::Screen;
    m.changes = {{L"a", false, Num(1)}, {L"b", true, {}}};
    m.whole = Record({{L"a", Num(1)}});
    const std::string bytes = backend::Encode(m);
    Message back;
    CHECK(backend::Decode(bytes, &back));
    CHECK(back.kind == m.kind && back.component == m.component && back.name == m.name && back.locked && back.user == m.user);
    CHECK(back.source == m.source && back.line == 7 && back.modules == m.modules && back.memory == 1234 && back.instructions == 5678);
    CHECK(expr::Equal(back.store, m.store) && expr::Equal(back.priv, m.priv) && expr::Equal(back.whole, m.whole));
    CHECK(back.instances.size() == 1 && back.instances[0].display == L"\\\\.\\DISPLAY1" && back.instances[0].values.at(L"rows") == L"6");
    CHECK(back.id == 99 && back.function == L"finish" && back.values.size() == 3 && back.values[1].nil() && back.ok && back.text == L"why");
    CHECK(back.block == backend::Block::Private && back.from == backend::Source::Screen && back.changes.size() == 2 && back.changes[1].remove);
    std::wstring why;
    CHECK(!backend::Decode(bytes.substr(0, bytes.size() - 1), &back, &why));
    CHECK(!backend::Decode(bytes + "x", &back, &why) && why.find(L"after") != std::wstring::npos);
    std::string wrongKind = bytes;
    wrongKind[0] = 99;
    CHECK(!backend::Decode(wrongKind, &back, &why));
    CHECK(!backend::Decode("", &back, &why));
    // A table's keys out of order, a number not finite, a number written longer than it needs.
    Message t;
    t.kind = Kind::Store;
    t.whole = Record({{L"a", Num(1)}, {L"b", Num(2)}});
    std::string swapped = backend::Encode(t);
    const size_t a = swapped.rfind("\x01" "a"), b = swapped.rfind("\x01" "b");
    CHECK(a != std::string::npos && b != std::string::npos);
    std::swap(swapped[a + 1], swapped[b + 1]);
    CHECK(!backend::Decode(swapped, &back, &why) && why.find(L"order") != std::wstring::npos);
}

TEST(BackendLinksCarryMessagesBothWaysInOrder) {
    // The service's and the overlay's ends of a pipe, as they make and open it.
    const std::wstring name = L"\\\\.\\pipe\\AnimeLogon.Test.Link." + std::to_wstring(GetCurrentProcessId());
    HANDLE server = CreateNamedPipeW(name.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
                                     PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, 1 << 16, 1 << 16, 0, nullptr);
    CHECK(server != INVALID_HANDLE_VALUE);
    if (server == INVALID_HANDLE_VALUE) return;
    OVERLAPPED ov{};
    ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    ConnectNamedPipe(server, &ov);
    HANDLE client = CreateFileW(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
    CHECK(client != INVALID_HANDLE_VALUE);
    CHECK(WaitForSingleObject(ov.hEvent, 2000) == WAIT_OBJECT_0);
    backend::Link a, b;
    a.Start(server);
    b.Start(client);
    // Many small messages, and one far larger than the pipe's buffer, in order.
    auto big = std::make_shared<expr::Table>();
    for (int i = 0; i < 50000; ++i) big->list.push_back(Str(L"a fairly long string to fill the store with"));
    for (uint64_t i = 1; i <= 100; ++i) {
        Message m;
        m.kind = i == 50 ? Kind::Store : Kind::Reply;
        m.id = i;
        if (i == 50) m.whole = expr::Value::Of(big);
        a.Send(m);
    }
    Message back;
    back.kind = Kind::Call;
    back.function = L"finish";
    b.Send(back);
    std::vector<Message> atB, atA;
    const ULONGLONG until = GetTickCount64() + 10000;
    while ((atB.size() < 100 || atA.empty()) && GetTickCount64() < until) {
        for (Message &m : b.Take()) atB.push_back(std::move(m));
        for (Message &m : a.Take()) atA.push_back(std::move(m));
        Sleep(5);
    }
    CHECK(atB.size() == 100 && atA.size() == 1 && atA[0].function == L"finish");
    bool ordered = atB.size() == 100;
    for (size_t i = 0; ordered && i < atB.size(); ++i) ordered = atB[i].id == i + 1;
    CHECK(ordered);
    CHECK(atB.size() == 100 && atB[49].kind == Kind::Store && atB[49].whole.table() && atB[49].whole.table()->list.size() == 50000);
    // One end going away closes the other.
    b.Stop();
    CloseHandle(client);
    const ULONGLONG closing = GetTickCount64() + 5000;
    while (a.Open() && GetTickCount64() < closing) Sleep(5);
    CHECK(!a.Open());
    a.Stop();
    CloseHandle(ov.hEvent);
    CloseHandle(server);
}

TEST(BackendLinkClosesWhenWhatArrivesIsNotTaken) {
    const std::wstring name = L"\\\\.\\pipe\\AnimeLogon.Test.Inbox." + std::to_wstring(GetCurrentProcessId());
    HANDLE server = CreateNamedPipeW(name.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
                                     PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, 1 << 16, 1 << 16, 0, nullptr);
    CHECK(server != INVALID_HANDLE_VALUE);
    if (server == INVALID_HANDLE_VALUE) return;
    OVERLAPPED ov{};
    ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    ConnectNamedPipe(server, &ov);
    HANDLE client = CreateFileW(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
    CHECK(client != INVALID_HANDLE_VALUE);
    CHECK(WaitForSingleObject(ov.hEvent, 2000) == WAIT_OBJECT_0);
    backend::Link a, b;
    a.Start(server);
    b.Start(client);
    // One message more than may wait to be taken, none of them taken: the link closes, the ones it
    // kept still there to take.
    for (uint64_t i = 1; i <= backend::Link::kMaxInbox + 1; ++i) {
        Message m;
        m.kind = Kind::Reply;
        m.id = i;
        a.Send(m);
    }
    const ULONGLONG until = GetTickCount64() + 10000;
    while (b.Open() && GetTickCount64() < until) Sleep(5);
    CHECK(!b.Open());
    const std::vector<Message> kept = b.Take();
    CHECK(kept.size() == backend::Link::kMaxInbox && !kept.empty() && kept.back().id == backend::Link::kMaxInbox);
    a.Stop();
    b.Stop();
    CloseHandle(client);
    CloseHandle(ov.hEvent);
    CloseHandle(server);
}

namespace {

// The bytes a 7-bit varint of `v` takes, as the wire writes it.
size_t VarintBytes(uint64_t v) {
    size_t n = 1;
    while (v >>= 7) ++n;
    return n;
}

// `head`, then `levels` tables, each the first value of the one before and each saying it holds one
// value fewer than there are bytes after its count, then nils to make `size` bytes: what a reader
// that sizes a list from its count before reading would take for 64 bytes a value at every level.
std::string NestedCounts(const std::string &head, size_t size, int levels) {
    std::string s = head;
    for (int i = 0; i < levels; ++i) {
        s += 'X';
        const uint64_t count = size - s.size() - 4;  // three bytes of count, then one byte spare
        CHECK(VarintBytes(count) == 3);
        uint64_t v = count;
        do {
            uint8_t byte = v & 0x7F;
            v >>= 7;
            if (v) byte |= 0x80;
            s += (char)byte;
        } while (v);
    }
    s.resize(size, '0');
    return s;
}

// The most this process has committed at once so far, in bytes.
size_t PeakCommitted() {
    PROCESS_MEMORY_COUNTERS_EX c{};
    c.cb = sizeof(c);
    return GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS *>(&c), sizeof(c)) ? c.PeakPagefileUsage : 0;
}

}  // namespace

// A count is only what the sender says: a message of tables nested as deep as may be, each claiming
// as many values as the message has bytes, is refused at once rather than asking for a list of that
// many values at every level (64 KiB would ask for some 270 MB; 960 KiB for 4 GB).
TEST(BackendMessagesDoNotTakeACountsWordForWhatToHold) {
    Message plain;
    plain.kind = Kind::Write;
    const std::string encoded = backend::Encode(plain);
    const std::string head = encoded.substr(0, 11);  // the kind and the empty fields before the store
    CHECK(encoded.size() > 11 && encoded[11] == '0');
    // 65 tables: the innermost one's first value is too deep. 64: the innermost one's values are all
    // read, nils that are really there, and then the message ends early. What may be committed for it
    // is what the values read take, not what the counts said (before: 270 MB, 4 GB and 4 GB).
    struct Case {
        size_t size;
        int levels;
        size_t most;  // bytes the decoding may raise the peak by
    };
    for (const Case &c : {Case{64 * 1024, backend::kMaxValueDepth + 1, 32ull << 20}, Case{960 * 1024, backend::kMaxValueDepth + 1, 32ull << 20},
                          Case{960 * 1024, backend::kMaxValueDepth, 256ull << 20}}) {
        const std::string bytes = NestedCounts(head, c.size, c.levels);
        const size_t peakBefore = PeakCommitted();
        const auto started = std::chrono::steady_clock::now();
        Message back;
        std::wstring why;
        const bool read = backend::Decode(bytes, &back, &why);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
        const size_t raised = PeakCommitted() - peakBefore;
        CHECK(!read);
        CHECK(ms < 1000.0);
        CHECK(raised < c.most);
        std::printf("  %zu KiB, %d tables deep: refused in %.1f ms, the peak raised %zu KB (%ls)\n", c.size / 1024, c.levels, ms, raised / 1024,
                    why.c_str());
    }
    // More values than a message may hold, said in one count: refused before any is read.
    std::string many = head + "00" + std::string(1, '\0');  // store, private, no instances
    many += std::string(1, '\0') + std::string(1, '\0') + std::string(1, '\0');  // id, function, caller
    uint64_t v = backend::kMaxValues + 1;
    do {
        uint8_t byte = v & 0x7F;
        v >>= 7;
        if (v) byte |= 0x80;
        many += (char)byte;
    } while (v);
    many.resize(many.size() + backend::kMaxValues + 8, '0');
    Message back;
    std::wstring why;
    CHECK(!backend::Decode(many, &back, &why) && why.find(L"too many values") != std::wstring::npos);
}

// What a backend prints is written down at a pace of the parent's: the rest of a second's lines past
// the pace are left out, with one line saying so; a line is cut at its length.
TEST(BackendLogLinesAreWrittenAtAPace) {
    backend::LogPace pace;
    int written = 0, said = 0, dropped = 0;
    for (int i = 0; i < 1000; ++i) {
        switch (pace.Next(100.0 + i * 0.0005)) {
            case backend::LogPace::Verdict::Write: ++written; break;
            case backend::LogPace::Verdict::Say: ++said; break;
            case backend::LogPace::Verdict::Drop: ++dropped; break;
        }
    }
    CHECK(written == backend::LogPace::kLinesPerSecond && said == 1 && dropped == 1000 - backend::LogPace::kLinesPerSecond - 1);
    // The next second has its lines again.
    CHECK(pace.Next(101.5) == backend::LogPace::Verdict::Write);
    std::wstring line(backend::LogPace::kMaxLine + 100, L'a');
    backend::LogPace::Cut(&line);
    CHECK(line.size() == backend::LogPace::kMaxLine);
    std::wstring pair(backend::LogPace::kMaxLine - 1, L'a');
    pair += L"\U0001F600 and more";
    backend::LogPace::Cut(&pair);
    CHECK(pair.size() == backend::LogPace::kMaxLine - 1);  // the pair that would be cut in half goes whole
    std::wstring shortLine = L"short";
    backend::LogPace::Cut(&shortLine);
    CHECK(shortLine == L"short");
}

// --- the script's API, in this process ------------------------------------------------------------

TEST(BackendStoreChangesGoOutBeforeTheAnswer) {
    Bench b;
    const expr::Value store = Record({{L"tasks", List({Record({{L"title", Str(L"a")}, {L"done", expr::Value::Boolean(false)}})})}});
    CHECK(b.Start(R"(
        local function count()
          local left = 0
          for _, t in ipairs(Store.tasks or {}) do if not t.done then left = left + 1 end end
          Store.left = left
        end
        function Service.finish(i, caller)
          local t = Store.tasks and Store.tasks[i]
          if not t then return nil, "gone" end
          t.done = not t.done
          count()
          Private.last = caller and caller.id
          return true, i
        end
        count()
    )", store, {{L"c1", L"i1", L"t1", L"d1", {}, Record({})}}));
    CHECK(b.Where(Kind::Ready) >= 0);
    // The first run's own write, then the call's.
    CHECK(b.Of(Kind::Write).size() == 1 && b.Of(Kind::Write)[0].changes.size() == 1 && b.Of(Kind::Write)[0].changes[0].key == L"left");
    b.sent.clear();
    b.Call(7, L"finish", {Num(1)});
    const int write = b.Where(Kind::Write), reply = b.Where(Kind::Reply, 7);
    CHECK(write >= 0 && reply > write);
    if (write >= 0 && reply >= 0) {
        const Message &w = b.sent[write];
        CHECK(w.block == backend::Block::Store && w.changes.size() == 2);  // tasks and left, by key
        CHECK(b.sent[reply].ok && b.sent[reply].values.size() == 2 && b.sent[reply].values[1].number() == 1);
    }
    CHECK(b.Of(Kind::Write).size() == 2 && b.Of(Kind::Write)[1].block == backend::Block::Private);
    CHECK(luaenv::Same(b.runtime.Snapshot(backend::Block::Store).table()->fields.at(L"left"), Num(0)));
    // A failure the function returns, and an index out of range.
    b.sent.clear();
    b.Call(8, L"finish", {Num(5)});
    CHECK(b.Of(Kind::Reply).size() == 1 && !b.Of(Kind::Reply)[0].ok && b.Of(Kind::Reply)[0].text == L"gone");
    CHECK(b.Of(Kind::Write).empty());
}

TEST(BackendStoreKeysThatCannotBeKeptAreLeftAndSaidOnce) {
    Bench b;
    // What the Store cannot hold fails where it is written; the rest is kept.
    CHECK(b.Start("local f = pcall(function() Store.f = print end)\n"
                  "local m, why = pcall(function() Store.mixed = {1, x = 2} end)\n"
                  "Store.ok = (not f and not m and why:find('Store.mixed') ~= nil) and 1 or 0\n"
                  "function Service.noop() end"));
    const auto writes = b.Of(Kind::Write);
    CHECK(writes.size() == 1 && writes[0].changes.size() == 1 && writes[0].changes[0].key == L"ok" &&
          writes[0].changes[0].value.number() == 1);
    // A value changed inside a table after it was written is seen as the run ends, and said once.
    Bench inner;
    CHECK(inner.Start("Store.t = {} ; Store.t.f = print; function Service.noop() end"));
    CHECK(inner.Logged(L"Store.t cannot be kept"));
    inner.sent.clear();
    inner.Call(1, L"noop");
    CHECK(inner.Of(Kind::Log).empty() && inner.Of(Kind::Write).empty());
    // Removing a key, and replacing the whole table.
    Bench c;
    CHECK(c.Start("Store.gone = nil; function Service.drop() Store.x = nil end; function Service.swap() Store = 5 end",
                  Record({{L"x", Num(1)}, {L"y", Num(2)}})));
    c.Call(1, L"drop");
    const auto drops = c.Of(Kind::Write);
    CHECK(drops.size() == 1 && drops[0].changes.size() == 1 && drops[0].changes[0].key == L"x" && drops[0].changes[0].remove);
    c.sent.clear();
    c.Call(2, L"swap");
    CHECK(c.Of(Kind::Write).empty() && c.Logged(L"Store is a reserved name"));
    CHECK(luaenv::Same(c.runtime.Snapshot(backend::Block::Store), Record({{L"y", Num(2)}})));
}

TEST(BackendTimersRunAtTheirTimes) {
    Bench b;
    CHECK(b.Start(R"(
        ticks, once, fast = 0, 0, 0
        every(2, function() ticks = ticks + 1; Store.ticks = ticks end)
        after(1, function() once = once + 1; Store.once = once end)
        every(0.1, function() fast = fast + 1; Store.fast = fast end)
    )"));
    CHECK(b.runtime.Due() > 0.9 && b.runtime.Due() <= 1.0);
    b.sent.clear();
    b.now += 0.5;
    b.runtime.Advance();
    CHECK(b.Of(Kind::Write).empty());
    b.now += 0.6;  // 1.1 s: the once and the one held to a second
    b.runtime.Advance();
    CHECK(b.Of(Kind::Write).size() == 2);
    b.now += 1.0;  // 2.1 s: every(2) once, every(1) again; after(1) never again
    b.runtime.Advance();
    b.now += 10.0;  // a long wait catches up once, not ten times
    b.runtime.Advance();
    expr::Value ticks;
    const expr::Value &store = b.runtime.Snapshot(backend::Block::Store);
    CHECK(store.table() && store.table()->fields.at(L"once").number() == 1);
    CHECK(store.table() && store.table()->fields.at(L"ticks").number() == 2);
    CHECK(store.table() && store.table()->fields.at(L"fast").number() == 3);
    CHECK(Bench().runtime.Due() < 0);
}

TEST(BackendHandlersWaitWithoutHoldingOthersUp) {
    Bench b;
    std::vector<uint64_t> tokens;
    CHECK(b.Start(R"(
        function Service.slow(x) local a, b = wait_test(x) Store.got = a .. b return a end
        function Service.quick() Store.quick = true return 1 end
        function Service.inside() return coroutine.wrap(function() return wait_test(1) end)() end
    )"));
    b.runtime.AddWaiting("wait_test", [&](uint64_t token, const std::vector<expr::Value> &args) {
        tokens.push_back(token);
        CHECK(args.size() == 1);
    });
    b.sent.clear();
    b.Call(1, L"slow", {Str(L"x")});
    CHECK(tokens.size() == 1 && b.Of(Kind::Reply).empty());
    b.Call(2, L"quick");
    CHECK(b.Where(Kind::Reply, 2) >= 0);
    b.runtime.Finish(tokens[0], {Str(L"a"), Str(L"b")});
    CHECK(b.runtime.Due() == 0);
    b.runtime.Advance();
    const int reply = b.Where(Kind::Reply, 1);
    CHECK(reply >= 0 && b.sent[reply].ok && b.sent[reply].values[0].string() == L"a");
    CHECK(luaenv::Same(b.runtime.Snapshot(backend::Block::Store).table()->fields.at(L"got"), Str(L"ab")));
    // Not from a coroutine of the script's own.
    b.Call(3, L"inside");
    const int inside = b.Where(Kind::Reply, 3);
    CHECK(inside >= 0 && !b.sent[inside].ok && b.sent[inside].text == L"error");
    CHECK(b.Logged(L"called from a handler"));
}

TEST(BackendFailuresAreAnsweredAndCounted) {
    Bench b;
    CHECK(b.Start(R"(
        function Service.oops() local t = nil return t.x end
        function Service.spin() while true do end end
        function Service.catches() while true do pcall(function() while true do end end) end end
    )"));
    b.Call(1, L"nothing");
    b.Call(2, L"oops");
    b.Call(3, L"spin");
    b.Call(4, L"catches");
    auto reply = [&](uint64_t id) { return b.sent[b.Where(Kind::Reply, id)]; };
    CHECK(b.Where(Kind::Reply, 1) >= 0 && reply(1).text == L"undefined");
    CHECK(b.Where(Kind::Reply, 2) >= 0 && reply(2).text == L"error" && b.Logged(L"attempt to index a nil value"));
    CHECK(b.Where(Kind::Reply, 3) >= 0 && reply(3).text == L"timeout");
    CHECK(b.Where(Kind::Reply, 4) >= 0 && reply(4).text == L"timeout");
    CHECK(b.Of(Kind::Timeout).size() == 2);
    // It still answers afterwards.
    b.Call(5, L"oops");
    CHECK(b.Where(Kind::Reply, 5) >= 0);
    // A script that fails its first run does not start.
    Bench c;
    CHECK(!c.Start("error('boom')"));
    CHECK(c.Of(Kind::Failed).size() == 1 && c.Of(Kind::Failed)[0].text.find(L"boom") != std::wstring::npos);
    CHECK(c.Where(Kind::Ready) < 0);
    Bench d;
    CHECK(!d.Start("local x = = 1"));
    CHECK(d.Of(Kind::Failed).size() == 1 && d.Of(Kind::Failed)[0].text.find(L"component.alc:1:") != std::wstring::npos);
}

TEST(BackendScriptsHearOfChangesAndPlacements) {
    Bench b;
    backend::Instance i1{L"c1", L"i1", L"t1", L"\\\\.\\DISPLAY1", {}, Record({{L"rows", Num(3)}})};
    CHECK(b.Start(R"(
        heard = {}
        onChange(function(object, keys, from) Store.heard = from .. ":" .. table.concat(keys, ",") .. ":" .. tostring(Store.tasks) end)
        onInstances(function(list) Store.placed = #list .. ":" .. list[#list].settings.rows end)
        Store.first = #Instances .. ":" .. Instances[1].theme .. ":" .. Session.state .. ":" .. Session.user
        Store.offline = select(2, fetch("https://example.com")) .. "," .. select(2, ws.connect("wss://example.com")) .. "," ..
                        xml.decode("<a/>").name
    )",
                  {}, {i1}));
    const expr::Value *store = &b.runtime.Snapshot(backend::Block::Store);
    CHECK(store->table()->fields.at(L"first").string() == L"1:t1:locked:alt");
    CHECK(store->table()->fields.at(L"offline").string() == L"offline,offline,a");
    Message changed;
    changed.kind = Kind::Changed;
    changed.block = backend::Block::Store;
    changed.from = backend::Source::Feed;
    changed.changes = {{L"tasks", false, Str(L"new")}};
    b.runtime.Take(changed);
    store = &b.runtime.Snapshot(backend::Block::Store);
    CHECK(store->table()->fields.at(L"heard").string() == L"page:tasks:new");
    // Another backend's write is taken quietly.
    changed.from = backend::Source::Backend;
    changed.changes = {{L"tasks", false, Str(L"newer")}};
    b.sent.clear();
    b.runtime.Take(changed);
    CHECK(b.Of(Kind::Write).empty());
    backend::Instance i2 = i1;
    i2.id = L"i2";
    i2.settings = Record({{L"rows", Num(9)}});
    Message placed;
    placed.kind = Kind::Instances;
    placed.instances = {i1, i2};
    b.runtime.Take(placed);
    CHECK(b.runtime.Snapshot(backend::Block::Store).table()->fields.at(L"placed").string() == L"2:9");
    // A write the service refused: the store is set back to what it has.
    Message refused;
    refused.kind = Kind::Refused;
    refused.block = backend::Block::Store;
    refused.whole = Record({{L"only", Num(1)}});
    refused.text = L"tasks: not a list";
    b.runtime.Take(refused);
    CHECK(luaenv::Same(b.runtime.Snapshot(backend::Block::Store), Record({{L"only", Num(1)}})));
    CHECK(b.Logged(L"did not keep a write"));
}

// Each placement's settings reach the script as its markup reads them (backend::SettingsOf): a group
// as a table of its settings, and a default that follows another setting with that setting's value.
TEST(BackendScriptsReadSettingsAsTheMarkupDoes) {
    const auto c = Parse(LR"(<settings>
  <color id="color" label="Colour" default="#FFFFFF"/>
  <color id="accent" label="Accent" default={Settings.color}/>
  <group id="layout" label="Layout">
    <number id="rows" label="Rows" default="3" min="1" max="9"/>
    <color id="ink" label="Ink" default={Settings.accent}/>
  </group>
</settings>
<div><p><span>{Settings.layout.rows} {Settings.layout.ink} {Settings.accent}</span></p></div>)");
    CHECK(c != nullptr);
    if (!c) return;
    const std::map<std::wstring, std::wstring> values = {{L"color", L"#102030"}, {L"layout.rows", L"7"}};
    const backend::Instance placed{L"c1", L"i1", L"t1", L"d1", values, backend::SettingsOf(*c, values)};
    Bench b;
    CHECK(b.Start(R"(
        local s = Instances[1].settings
        Store.read = s.layout.rows .. " " .. s.layout.ink .. " " .. s.accent .. " " .. tostring(s["layout.rows"])
        function Service.mine(caller) return caller.settings.layout.rows, caller.settings.layout.ink end
    )",
                  {}, {placed}));
    CHECK(b.runtime.Snapshot(backend::Block::Store).table()->Field(L"read").string() == L"7 #102030 #102030 nil");
    b.Call(1, L"mine", {}, L"i1");
    const std::vector<Message> replies = b.Of(Kind::Reply);
    CHECK(replies.size() == 1 && replies[0].ok && replies[0].values.size() == 2 && replies[0].values[0].number() == 7 &&
          replies[0].values[1].string() == L"#102030");
    // The markup reads the same.
    const alc::Instance instance(c, values);
    CHECK(boxes::Words(instance.Render(alc::Moment{})) == L"7 #102030 #102030");
}

// A <picture> setting reaches a script as its words alone, "file#<library id>": nothing a script can
// call gives it the picture's pixels, and picture() takes it for bytes that are no picture.
TEST(BackendScriptsSeeAPictureSettingAsItsWordsAlone) {
    const auto c = Parse(LR"(<settings>
  <picture id="photo" label="Photo"/>
  <group id="more" label="More"><picture id="second" label="Second"/></group>
</settings>
<div>{#if Settings.photo}<img src={Settings.photo}/>{/if}</div>)");
    CHECK(c != nullptr);
    if (!c) return;
    const std::wstring id(64, L'a');
    const std::map<std::wstring, std::wstring> values = {{L"photo", id}};
    const expr::Value settings = backend::SettingsOf(*c, values);
    CHECK(settings.table() && settings.table()->Field(L"photo").string() == L"file#" + id);
    CHECK(settings.table() && settings.table()->Field(L"more").table() && settings.table()->Field(L"more").table()->Field(L"second").nil());
    const backend::Instance placed{L"c1", L"i1", L"t1", L"d1", values, settings};
    Bench b;
    CHECK(b.Start(R"(
        local s = Instances[1].settings
        local made, why = picture(s.photo)
        Store.read = type(s.photo) .. " " .. s.photo .. " " .. tostring(s.more.second) .. " " .. tostring(made) .. " " .. tostring(why ~= nil)
    )",
                  {}, {placed}));
    CHECK(b.runtime.Snapshot(backend::Block::Store).table()->Field(L"read").string() ==
          L"string file#" + id + L" nil nil true");
    CHECK(b.Of(Kind::Picture).empty());
}

TEST(BackendPrintingIsCutShortEachRun) {
    Bench b;
    CHECK(b.Start("function Service.chatty() for i = 1, 500 do print('line', i) end end"));
    b.sent.clear();
    b.Call(1, L"chatty");
    CHECK(b.Of(Kind::Log).size() == (size_t)backend::kMaxLogLines + 1 && b.Logged(L"left out"));
    b.sent.clear();
    b.Call(2, L"chatty");  // the next run has its lines again
    CHECK(b.Of(Kind::Log).size() == (size_t)backend::kMaxLogLines + 1);
}

TEST(BackendStopRunsOnStop) {
    Bench b;
    CHECK(b.Start("onStop(function() Store.stopped = true end)"));
    b.sent.clear();
    b.runtime.Stop();
    CHECK(b.Where(Kind::Write) >= 0 && b.Where(Kind::Stopped) > b.Where(Kind::Write));
}

// --- how backends fared -----------------------------------------------------------------------

TEST(BackendThreeStrikesInARowStopAComponentUntilItChanges) {
    const std::wstring dir = Scratch(L"health"), file = dir + L"\\backend-health.ini";
    DeleteFileW(file.c_str());
    {
        backend::Health h(file, false);
        h.Load();
        CHECK(h.Strike(L"c1", L"hash1") == 1);
        CHECK(h.Strike(L"c1", L"hash1") == 2);
        CHECK(!h.Disabled(L"c1", L"hash1"));
        h.Clean(L"c1");
        CHECK(h.Strike(L"c1", L"hash1") == 1);
        CHECK(h.Strike(L"c1", L"hash1") == 2 && h.Strike(L"c1", L"hash1") == 3 && h.Strike(L"c1", L"hash1") == 3);
        CHECK(h.Disabled(L"c1", L"hash1"));
    }
    {
        // Kept across the service's restarts...
        backend::Health h(file, false);
        h.Load();
        CHECK(h.Disabled(L"c1", L"hash1"));
        CHECK(!h.Disabled(L"c2", L"x"));
        // ...until the component changes.
        CHECK(!h.Disabled(L"c1", L"hash2"));
    }
    backend::Health h(file, false);
    h.Load();
    CHECK(!h.Disabled(L"c1", L"hash1"));
    DeleteFileW(file.c_str());
    RemoveDirectoryW(dir.c_str());
}

// --- the markup's calls -------------------------------------------------------------------------

TEST(BackendButtonsCallWithTheirItemsAndShowPending) {
    std::wstring error;
    auto c = Parse(LR"(<store><list id="tasks"><text id="title"/></list></store>
<script lang="lua" context="service">
function Service.finish(i) end
</script>
<div>
  {#each Store.tasks as t, i}
    <p><button on:click={Service.finish(i)} on:longpress={Service.finish(t.title, i)}><span>{t.title}</span></button></p>
  {/each}
  <p><span>{Service.ready and "up" or "down"}</span></p>
</div>
<style>
  button:state(pending) { opacity: 0.4 }
  button:state(pending) span { scale: 0.9 }
</style>)",
                   &error);
    CHECK(c != nullptr);
    if (!c) {
        std::printf("  %ls\n", error.c_str());
        return;
    }
    CHECK(alc::ReadsOf(*c).service);
    alc::Instance instance(c, {});
    const expr::Value store = Record({{L"tasks", List({Record({{L"title", Str(L"a")}}), Record({{L"title", Str(L"b")}})})}});
    alc::Moment m;
    GetLocalTime(&m.local);
    m.store = &store;
    skin::Resolved r = instance.Render(m);
    CHECK(r.buttons.size() == 2);
    if (r.buttons.size() != 2) return;
    CHECK(r.buttons[1].callPress.function == L"finish" && r.buttons[1].callPress.args.size() == 1 && r.buttons[1].callPress.args[0].number() == 2);
    CHECK(r.buttons[0].callLongpress.args.size() == 2 && r.buttons[0].callLongpress.args[0].string() == L"a");
    CHECK(r.buttons[0].action.empty());
    CHECK(boxes::Words(r).find(L"down") != std::wstring::npos);
    m.ready = true;
    m.pending = {r.buttons[1].key};
    const skin::Resolved waiting = instance.Render(m);
    CHECK(boxes::Words(waiting).find(L"up") != std::wstring::npos);
    // The second item's button matches :state(pending), the first's does not.
    float first = -1, second = -1;
    for (const skin::Box *s : boxes::All(waiting, L"span")) {
        const float scale = s->style.scale ? s->style.scale->first : 1.0f;
        if (boxes::TextOf(*s) == L"a") first = scale;
        if (boxes::TextOf(*s) == L"b") second = scale;
    }
    CHECK(first == 1.0f && second == 0.9f);
    const std::vector<const skin::Box *> buttons = boxes::All(waiting, L"button");
    CHECK(buttons.size() == 2 && buttons[0]->style.opacity == 1.0f && buttons[1]->style.opacity == 0.4f);
    CHECK(!(waiting == r));
}

TEST(BackendHandlersAreCheckedWhereTheyAreWritten) {
    const std::wstring script = L"<script lang=\"lua\" context=\"service\">\nfunction Service.go() end\n</script>\n";
    std::wstring error;
    CHECK(!Parse(script + L"<div><p><span on:click={Service.go()}>a</span></p></div>", &error) &&
          error.find(L"works on a <button>") != std::wstring::npos);
    CHECK(!Parse(script + L"<div><p><button on:hover={Service.go()}><span>a</span></button></p></div>", &error) &&
          error.find(L"on:click, on:longpress, on:wheel-up and on:wheel-down") != std::wstring::npos);
    CHECK(!Parse(script + L"<div><p><button on:click={Screen.wake()} on:click={Service.go()}><span>a</span></button></p></div>", &error) &&
          error.find(L"the attribute on:click is written twice") != std::wstring::npos);
    CHECK(Parse(script + L"<div><p><button on:click={Screen.wake()} on:longpress={Service.go()}><span>a</span></button></p></div>"));
    // The look while it waits is the sheet's: button:state(pending).
    CHECK(!Parse(script + L"<div><p><button on:click={Service.go()} pending:opacity=\"0.5\"><span>a</span></button></p></div>", &error) &&
          error.find(L"button:state(pending)") != std::wstring::npos);
    CHECK(Parse(script + L"<div><p><button on:wheel-up={Service.go()} on:wheel-down={Service.go()}><span>a</span></button></p></div>"
                         L"<style>button:state(pending) { opacity: 0.5 }</style>"));
}

TEST(BackendPressesCallTheBackend) {
    press::Router r;
    press::Hit h;
    h.instance = 2;
    h.button.key = L"e5/1";
    h.button.callPress = {L"finish", {Num(1)}};
    h.button.callLongpress = {L"hold", {}};
    h.button.callWheelUp = {L"up", {}};
    const RECT display{0, 0, 1000, 800};
    CHECK(r.Down(press::Device::Mouse, {10, 10}, h, display, 0.0) == press::Outcome{});
    const press::Outcome up = r.Up(press::Device::Mouse, {10, 10}, h);
    CHECK(!up.wake && up.action.empty() && up.call.function == L"finish" && up.button == L"e5/1" && up.instance == 2);
    r.Down(press::Device::Mouse, {10, 10}, h, display, 0.0);
    const press::Outcome held = r.Tick(1.0);
    CHECK(held.call.function == L"hold");
    CHECK(r.Up(press::Device::Mouse, {10, 10}, h) == press::Outcome{});
    CHECK(r.Wheel(h, 120).call.function == L"up");
    CHECK(r.Wheel(h, -120) == press::Outcome{});
}

// --- backend.exe in its sandbox -----------------------------------------------------------------

TEST(BackendRefusesToRunOutsideItsSandbox) {
    const std::wstring exe = paths::ModuleDir() + L"backend.exe";
    std::wstring cmd = L"\"" + exe + L"\" 0 0";
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    CHECK(CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi));
    if (!pi.hProcess) return;
    WaitForSingleObject(pi.hProcess, 10000);
    DWORD code = 0;
    GetExitCodeProcess(pi.hProcess, &code);
    CHECK(code == 2);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
}

TEST(BackendScriptsInImportedFilesKeepTheirOwnLines) {
    const std::wstring dir = Scratch(L"imports");
    WriteText(dir + L"\\component.alc", "<meta format=\"2\" name=\"Imports\" author=\"t\"/>\n<import file=\"service.alc\"/>\n"
                                        "<div><p><span>x</span></p></div>\n");
    WriteText(dir + L"\\service.alc", "<store><number id=\"n\"/></store>\n<script lang=\"lua\" context=\"service\">\nStore.n = 1\n</script>\n");
    backend::Script s;
    std::wstring why;
    CHECK(backend::LoadScript(dir, false, &s, &why));
    if (!why.empty()) std::printf("  %ls\n", why.c_str());
    // What the backend reads again is the whole of it, without the files.
    CHECK(s.file == L"service.alc" && s.line == 2 && s.alc.find("<import") == std::string::npos && s.alc.find("<store>") != std::string::npos);
    // An error in it names that file and its line.
    Bench b;
    Message m;
    m.kind = Kind::Start;
    m.component = L"c1";
    m.source = "\nlocal x = = 1\n";
    m.line = 2;
    m.file = L"service.alc";
    m.instructions = 2'000'000;
    m.memory = 32ull * 1024 * 1024;
    CHECK(!b.runtime.Start(m));
    CHECK(b.Of(Kind::Failed).size() == 1 && b.Of(Kind::Failed)[0].text.find(L"service.alc:3:") != std::wstring::npos);
    // Through the wire too; a name that is no file a component imports is not taken.
    Message read;
    CHECK(backend::Decode(backend::Encode(m), &read) && read.file == L"service.alc");
    m.file = L"..\\x.alc";
    CHECK(!backend::Decode(backend::Encode(m), &read));
    DeleteFileW((dir + L"\\component.alc").c_str());
    DeleteFileW((dir + L"\\service.alc").c_str());
    RemoveDirectoryW(dir.c_str());
}

TEST(BackendRunsSandboxedAndAnswersInOrder) {
    const std::wstring dir = Scratch(L"host");
    CreateDirectoryW((dir + L"\\lib").c_str(), nullptr);
    WriteText(dir + L"\\lib\\util.lua", "return { add = function(a, b) return a + b end }");
    WriteText(dir + L"\\component.alc", R"(<meta format="2" name="Host test" author="t"/>
<settings><number id="rows" label="Rows" default="6" min="1" max="20"/><color id="color" label="Colour" default="#FFFFFF"/>
<group id="layout" label="Layout"><number id="gap" label="Gap" default="1" min="0" max="9"/><color id="ink" label="Ink" default={Settings.color}/></group></settings>
<store><number id="count"/></store>
<script lang="lua" context="service">
local util = require "util"
function Service.add(n) Store.count = util.add(Store.count or 0, n) return Store.count end
function Service.spin() while true do end end
function Service.slow() local x = 0 for i = 1, 3000000 do x = x + i end return x end
function Service.where(caller)
  return caller and caller.settings.rows, Session.state, io == nil, os.execute == nil, caller.settings.layout.gap, caller.settings.layout.ink
end
onStop(function() print("stopping now") end)
print("hello from the " .. Session.state .. " screen")
</script>
<div><p><span>{Store.count}</span></p></div>
)");
    std::vector<Message> got;
    backend::Manager::Options o;
    o.locked = false;
    o.trusted = false;
    o.linger = 0.3;
    // backend.exe runs below normal priority: on a machine whose processors are all busy it has taken
    // longer to start than the three seconds a call waits for it on a lock screen, and longer than the
    // waits below once were. A call made meanwhile waits for it here as long as the test does.
    o.queue = 60;
    backend::Manager m(o, [&](const Message &x) { got.push_back(x); });
    backend::Run run;
    run.component = L"c1";
    run.directory = dir;
    run.instances = {{L"c1", L"i1", L"t1", L"d1", {{L"rows", L"4"}, {L"color", L"#102030"}, {L"layout.gap", L"3"}}, {}}};
    m.Cover({run});
    for (const Message &x : got)
        if (x.kind == Kind::Log && SandboxMissing(x.text)) {
            std::printf("  skipped: the backend's sandbox cannot start here (%ls)\n", x.text.c_str());
            return;
        }
    // Queued while it starts, then answered after its write.
    m.Call(1, L"c1", L"add", {Num(2)}, L"i1");
    m.Call(2, L"other", L"add", {Num(1)}, L"i1");
    auto pump = [&](uint64_t id, double seconds) {
        const ULONGLONG until = GetTickCount64() + (ULONGLONG)(seconds * 1000);
        while (GetTickCount64() < until) {
            m.Tick();
            for (const Message &x : got)
                if (x.kind == Kind::Reply && x.id == id) return true;
            Sleep(10);
        }
        return false;
    };
    auto where = [&](Kind kind, uint64_t id = 0) {
        for (size_t i = 0; i < got.size(); ++i)
            if (got[i].kind == kind && (kind != Kind::Reply || got[i].id == id)) return (int)i;
        return -1;
    };
    CHECK(pump(1, 60));
    const int ready = where(Kind::Ready), write = where(Kind::Write), reply = where(Kind::Reply, 1);
    CHECK(ready >= 0 && write > ready && reply > write);
    if (!(ready >= 0 && write > ready && reply > write))  // what came instead, for the log
        for (const Message &x : got) std::printf("    came: kind %d, id %llu, %ls\n", (int)x.kind, (unsigned long long)x.id, x.text.c_str());
    if (reply >= 0) CHECK(got[reply].ok && got[reply].values.size() == 1 && got[reply].values[0].number() == 2);
    CHECK(where(Kind::Reply, 2) >= 0 && got[where(Kind::Reply, 2)].text == L"unavailable");
    bool hello = false;
    for (const Message &x : got) hello = hello || (x.kind == Kind::Log && x.text == L"hello from the startup screen");
    CHECK(hello);
    m.Call(3, L"c1", L"where", {}, L"i1");
    CHECK(pump(3, 30));
    if (where(Kind::Reply, 3) >= 0) {
        const Message &r = got[where(Kind::Reply, 3)];
        CHECK(r.ok && r.values.size() == 6 && r.values[0].number() == 4 && r.values[1].string() == L"startup" && r.values[2].boolean() &&
              r.values[3].boolean());
        // Its settings as the markup reads them: a group's in its table, a default that follows another
        // setting with that setting's value.
        if (r.values.size() == 6) CHECK(r.values[4].number() == 3 && r.values[5].string() == L"#102030");
    }
    m.Call(4, L"c1", L"nope", {}, L"i1");
    CHECK(pump(4, 30) && got[where(Kind::Reply, 4)].text == L"undefined");
    m.Call(5, L"c1", L"spin", {}, L"i1");
    CHECK(pump(5, 30) && got[where(Kind::Reply, 5)].text == L"timeout");
    CHECK(where(Kind::Strike) >= 0);
    // It ends a while after its screen does, and has its on_stop first.
    m.Uncover();
    const ULONGLONG until = GetTickCount64() + 30000;
    while (m.Any() && GetTickCount64() < until) {
        m.Tick();
        Sleep(10);
    }
    CHECK(!m.Any());
    bool stopping = false;
    for (const Message &x : got) stopping = stopping || (x.kind == Kind::Log && x.text == L"stopping now");
    CHECK(stopping);
    CHECK(where(Kind::Clean) < 0);  // it had a strike in its life

    // One that fails its first run is a strike, and never up.
    WriteText(dir + L"\\component.alc", "<meta format=\"2\" name=\"x\" author=\"t\"/>\n<script lang=\"lua\" context=\"service\">\nerror('boom')\n"
                                        "</script>\n<div><span>a</span></div>\n");
    got.clear();
    backend::Manager crashing(o, [&](const Message &x) { got.push_back(x); });
    crashing.Cover({run});
    const ULONGLONG crashUntil = GetTickCount64() + 60000;
    while (where(Kind::Strike) < 0 && GetTickCount64() < crashUntil) {
        crashing.Tick();
        Sleep(10);
    }
    CHECK(where(Kind::Strike) >= 0 && got[where(Kind::Strike)].text.find(L"boom") != std::wstring::npos);
    CHECK(where(Kind::Ready) < 0);
    crashing.Call(9, L"c1", L"add", {}, L"i1");
    CHECK(where(Kind::Reply, 9) >= 0 && got[where(Kind::Reply, 9)].text == L"unavailable");

    // A call not answered in time is answered "timeout" here, and the late answer is let go.
    WriteText(dir + L"\\component.alc", "<meta format=\"2\" name=\"x\" author=\"t\"/>\n<script lang=\"lua\" context=\"service\">\n"
                                        "function Service.slow() local x = 0 for i = 1, 20000000 do x = x + i end return x end\n"
                                        "</script>\n<div><span>a</span></div>\n");
    got.clear();
    o.timeout = 0.02;
    o.limits.instructions = 400'000'000;
    backend::Manager slow(o, [&](const Message &x) { got.push_back(x); });
    slow.Cover({run});
    const ULONGLONG readyUntil = GetTickCount64() + 60000;
    while (where(Kind::Ready) < 0 && GetTickCount64() < readyUntil) {
        slow.Tick();
        Sleep(10);
    }
    slow.Call(11, L"c1", L"slow", {}, L"i1");
    Sleep(40);
    slow.Tick();
    for (int i = 0; i < 300; ++i) {
        Sleep(10);
        slow.Tick();
    }
    int replies = 0;
    for (const Message &x : got) replies += x.kind == Kind::Reply && x.id == 11;
    CHECK(replies == 1 && got[where(Kind::Reply, 11)].text == L"timeout");
    for (const std::wstring &f : {dir + L"\\lib\\util.lua", dir + L"\\component.alc"}) DeleteFileW(f.c_str());
    RemoveDirectoryW((dir + L"\\lib").c_str());
    RemoveDirectoryW(dir.c_str());
}
