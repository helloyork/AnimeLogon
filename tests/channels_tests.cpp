// Namespaces: the <namespace> declarations, the JSON a listener prints, the pipe's messages, the
// limits on calls and events, the events waiting for listeners, the command line, the whole path
// from animelogon.exe call and listen to the service and back over a real pipe (here on a sandbox's
// components), and the backend's side: a call's text in, its answer out, and Events.<name>(text).
#include <windows.h>
#include <sddl.h>

#include <atomic>
#include <functional>
#include <mutex>
#include <set>
#include <cmath>
#include <string>
#include <thread>

#include "animelogon/alc.h"
#include "animelogon/backendhost.h"
#include "animelogon/backendruntime.h"
#include "animelogon/backendwire.h"
#include "animelogon/capabilities.h"
#include "animelogon/channels.h"
#include "animelogon/componentdata.h"
#include "animelogon/components.h"
#include "animelogon/paths.h"
#include "animelogon/secure.h"
#include "animelogon/text.h"
#include "arguments.h"
#include "check.h"
#include "callcli.h"
#include "namespaces.h"

using namespace animelogon;
using expr::Value;
namespace ch = animelogon::channels;

namespace {

const std::wstring kMeta = L"<meta format=\"2\" name=\"t\"/>\n";
const std::wstring kPanel = L"<div><p><span>x</span></p></div>\n";
const std::wstring kBackend = L"<script lang=\"lua\" context=\"service\">\nprint(1)\n</script>\n";

std::wstring ReadError(const std::wstring &text, alc::Component *out = nullptr) {
    alc::Component c;
    std::wstring error;
    const bool ok = alc::Parse(ToUtf8(text), out ? out : &c, &error);
    return ok ? std::wstring() : error;
}

bool Refused(const std::wstring &text, const wchar_t *expected) {
    const std::wstring error = ReadError(text);
    if (!error.empty() && error.find(expected) != std::wstring::npos) return true;
    std::printf("  expected \"%ls\", got \"%ls\"\n", expected, error.c_str());
    return false;
}

Value Str(const std::wstring &s) { return Value::String(s); }
Value Num(double n) { return Value::Number(n); }
Value List(std::vector<Value> items) {
    expr::Table t;
    t.list = std::move(items);
    return Value::Of(std::make_shared<const expr::Table>(std::move(t)));
}
Value Map(std::vector<std::pair<std::wstring, Value>> fields) {
    expr::Table t;
    for (auto &[k, v] : fields) t.fields.emplace(k, std::move(v));
    return Value::Of(std::make_shared<const expr::Table>(std::move(t)));
}

// A folder of its own under %TEMP%, by its long name, emptied as the test ends, used as a sandbox.
struct Sandbox {
    std::wstring dir;
    explicit Sandbox(const wchar_t *name) {
        wchar_t temp[MAX_PATH + 1], longer[32768];
        GetTempPathW(ARRAYSIZE(temp), temp);
        const DWORD n = GetLongPathNameW(temp, longer, ARRAYSIZE(longer));
        dir = n && n < ARRAYSIZE(longer) ? longer : temp;
        while (!dir.empty() && dir.back() == L'\\') dir.pop_back();
        dir += std::wstring(L"\\animelogon-") + name + L"-" + std::to_wstring(GetCurrentProcessId());
        secure::RemoveTree(dir);
        paths::UseSandbox(dir + L"\\");
        paths::CreateDirectories(ComponentsDir());
    }
    ~Sandbox() {
        paths::UseSandbox(L"");
        secure::RemoveTree(dir);
    }
    void Install(const std::wstring &id, const std::wstring &alc) const {
        paths::CreateDirectories(ComponentDir(id));
        const std::string bytes = ToUtf8(alc);
        HANDLE h = CreateFileW(ComponentAlcPath(id).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
        DWORD wrote = 0;
        CHECK(h != INVALID_HANDLE_VALUE && WriteFile(h, bytes.data(), (DWORD)bytes.size(), &wrote, nullptr));
        CloseHandle(h);
    }
};

// Tasks a sync tool sets through the namespace, which sends an event when one is ticked on the lock
// screen; a component with no namespace.
const wchar_t *const kTasks = LR"(<meta format="2" name="Tasks"/>
<feed>
  <list id="tasks" label="Tasks" max="5" readonly="true">
    <text id="title" label="Title" max="40" required="true"/>
    <toggle id="done" label="Done"/>
  </list>
</feed>
<namespace name="you.today">
  <action name="set-tasks" handler={Service.setTasks} description="Your sync tool replaces the task list"/>
  <action name="count" handler={Service.count} description="Says how many tasks there are"/>
  <event name="ticked" description="A task was ticked on the lock screen"/>
</namespace>
<script lang="lua" context="service">
function Service.setTasks(text)
  local tasks, why = json.decode(text)
  if not tasks then return nil, why end
  Feed.tasks = tasks
  return "ok"
end
function Service.count() return tostring(#(Feed.tasks or {})) end
function Service.finish(i) Events.ticked(Feed.tasks[i].title) return true end
</script>
<div>{#each Feed.tasks as t}<p><span>{t.title}</span></p>{/each}</div>
)";
const wchar_t *const kPlain = LR"(<meta format="2" name="Plain"/>
<div><p><span>{Time.text}</span></p></div>
)";
const std::wstring kTasksId = L"00000000000000a1", kPlainId = L"00000000000000a3";

Value Task(const std::wstring &title, bool done = false) { return Map({{L"title", Str(title)}, {L"done", Value::Boolean(done)}}); }

}  // namespace

// --- declarations ----------------------------------------------------------------------------

TEST(NamespaceNamesArePartsOfLowercaseWords) {
    for (const wchar_t *ok : {L"todo", L"you.today", L"com.example.sync-2", L"a"}) CHECK(alc::IsNamespaceName(ok));
    for (const wchar_t *no : {L"", L"Todo", L"2do", L"you..today", L"you.", L".you", L"you.2day", L"you_today", L"you today"})
        CHECK(!alc::IsNamespaceName(no));
    CHECK(!alc::IsNamespaceName(std::wstring(65, L'a')) && alc::IsNamespaceName(std::wstring(64, L'a')));
    for (const wchar_t *ok : {L"set-tasks", L"go", L"a1"}) CHECK(alc::IsActionName(ok));
    for (const wchar_t *no : {L"", L"Set", L"1a", L"set_tasks", L"set.tasks"}) CHECK(!alc::IsActionName(no));
    CHECK(ch::ChannelOf(L"you.today", L"ticked") == L"you.today.ticked" && ch::IsChannel(L"you.today.ticked"));
    for (const wchar_t *no : {L"ticked", L"you.today.", L"You.ticked", L"you.today.2x"}) CHECK(!ch::IsChannel(no));
}

TEST(NamespacesAreReadFromTheComponent) {
    alc::Component c;
    CHECK(ReadError(kTasks, &c).empty());
    CHECK(c.space.name == L"you.today" && c.space.actions.size() == 2 && c.space.events.size() == 1);
    const alc::Namespace::Action *set = c.space.FindAction(L"set-tasks");
    CHECK(set && set->handler == L"setTasks" && set->description == L"Your sync tool replaces the task list");
    CHECK(!c.space.FindAction(L"setTasks") && c.space.HasEvent(L"ticked") && !c.space.HasEvent(L"done"));
    alc::Component plain;
    CHECK(ReadError(kPlain, &plain).empty() && plain.space.name.empty());
}

TEST(NamespacesRefuseWhatTheyDoNotTake) {
    auto ns = [](const std::wstring &inside, const std::wstring &attributes = L"name=\"you.today\"") {
        return kMeta + L"<namespace " + attributes + L">" + inside + L"</namespace>" + kBackend + kPanel;
    };
    const std::wstring action = L"<action name=\"go\" handler={Service.go} description=\"Goes\"/>";
    CHECK(ReadError(ns(action)).empty());
    CHECK(Refused(ns(action, L"name=\"You\""), L"a namespace's name is parts of lowercase letters"));
    CHECK(Refused(ns(action, L"name={x}"), L"<namespace name> is written out, not computed"));
    CHECK(Refused(ns(action, L"name=\"a\" deny=\"b\""), L"<namespace> has no attribute deny"));
    CHECK(Refused(ns(L""), L"<namespace> holds at least one <action> or <event>"));
    CHECK(Refused(ns(L"<action name=\"Go\" handler={Service.go} description=\"x\"/>"), L"an action's name is a lowercase letter"));
    CHECK(Refused(ns(L"<action name=\"go\" handler=\"Service.go\" description=\"x\"/>"), L"handler={Service.<name>}"));
    CHECK(Refused(ns(L"<action name=\"go\" handler={go} description=\"x\"/>"), L"handler={Service.<name>}"));
    CHECK(Refused(ns(L"<action name=\"go\" handler={Service.go}/>"), L"<action> needs a description"));
    CHECK(Refused(ns(action + action), L"two actions called go"));
    CHECK(Refused(ns(L"<event name=\"task-done\" description=\"x\"/>"), L"an event's name is a name the backend calls it by"));
    CHECK(Refused(ns(L"<event name=\"done\" description=\"x\"/><event name=\"done\" description=\"y\"/>"), L"two events called done"));
    CHECK(Refused(ns(L"<signal name=\"x\"/>"), L"<namespace> holds <action>s and <event>s, not <signal>"));
    CHECK(Refused(ns(action) + L"<namespace name=\"b\">" + action + L"</namespace>", L"<namespace> is written twice"));
    CHECK(Refused(kMeta + L"<namespace name=\"a\">" + action + L"</namespace>" + kPanel, L"the component needs <script lang=\"lua\" context=\"service\">"));
    CHECK(Refused(kMeta + L"<channel listen=\"todo\" label=\"x\"/>" + kBackend + kPanel, L"declared in <namespace name="));
    std::wstring many;
    for (int i = 0; i < 17; ++i) many += L"<action name=\"a" + std::to_wstring(i) + L"\" handler={Service.go} description=\"x\"/>";
    CHECK(Refused(ns(many), L"at most 16 actions"));
}

TEST(TheInstallConfirmationListsTheNamespace) {
    alc::Component c;
    CHECK(ReadError(kTasks, &c).empty());
    std::vector<std::wstring> calls, events;
    for (const alc::Capability &cap : alc::CapabilitiesOf(c)) {
        if (cap.id == "call") calls = cap.details;
        if (cap.id == "events") events = cap.details;
    }
    CHECK((calls == std::vector<std::wstring>{L"you.today set-tasks\tYour sync tool replaces the task list", L"you.today count\tSays how many tasks there are"}));
    CHECK((events == std::vector<std::wstring>{L"you.today ticked\tA task was ticked on the lock screen"}));
}

// --- what goes over the pipe -----------------------------------------------------------------

TEST(EventsArePrintedAsAsciiJson) {
    CHECK(ch::EncodeJson(Str(L"Milk")) == "\"Milk\"");
    CHECK(ch::EncodeJson(Str(L"\u725b\u5976\n\"x\"")) == "\"\\u725b\\u5976\\n\\\"x\\\"\"");
    CHECK(ch::EncodeJson(Value()) == "null");
    CHECK(ch::EncodeJson(Map({{L"b", Num(1)}, {L"a", List({Num(1.5), Value::Boolean(true)})}})) == "{\"a\":[1.5,true],\"b\":1}");
}

TEST(CallMessagesAreReadStrictly) {
    ch::Request q;
    q.kind = ch::Request::Kind::Call;
    q.call = {L"you.today", L"set-tasks", L"[{\"title\":\"\u725b\u5976\"}]"};
    ch::Request back;
    std::wstring why;
    CHECK(ch::DecodeRequest(ch::EncodeRequest(q), &back, &why) && back.kind == ch::Request::Kind::Call && back.call.space == L"you.today" &&
          back.call.action == L"set-tasks" && back.call.text == q.call.text);
    q.kind = ch::Request::Kind::Listen;
    q.listen = {L"you.today.ticked", true};
    CHECK(ch::DecodeRequest(ch::EncodeRequest(q), &back, &why) && back.kind == ch::Request::Kind::Listen && back.listen.once &&
          back.listen.channel == L"you.today.ticked");
    // What is not one: a name that is not one, a text too long, a byte more.
    q.kind = ch::Request::Kind::Call;
    q.call = {L"You", L"go", L""};
    CHECK(!ch::DecodeRequest(ch::EncodeRequest(q), &back, &why) && why == L"the request names no namespace");
    q.call = {L"you", L"Go", L""};
    CHECK(!ch::DecodeRequest(ch::EncodeRequest(q), &back, &why));
    q.call = {L"you", L"go", std::wstring(ch::kMaxText + 1, L'x')};
    CHECK(!ch::DecodeRequest(ch::EncodeRequest(q), &back, &why));
    q.call = {L"you", L"go", L"x"};
    CHECK(!ch::DecodeRequest(ch::EncodeRequest(q) + "x", &back, &why) && why == L"the request goes on after its end");
    CHECK(!ch::DecodeRequest("ALPCP", &back, &why));
    // The answer, each status.
    for (int st = 0; st <= (int)ch::CallStatus::Refused; ++st) {
        ch::CallAnswer a{(ch::CallStatus)st, L"answer \u725b"};
        ch::CallAnswer got;
        CHECK(ch::DecodeCallAnswer(ch::EncodeCallAnswer(a), &got, &why) && got.status == a.status && got.text == a.text);
    }
    std::string bad = ch::EncodeCallAnswer({ch::CallStatus::Answered, L""});
    bad[1] = 9;
    ch::CallAnswer got;
    CHECK(!ch::DecodeCallAnswer(bad, &got, &why));
}

TEST(ACallsExitCodeSaysWhatBecameOfIt) {
    CHECK(ch::ExitCodeOf({ch::CallStatus::Answered, L"ok"}) == ch::kExitDone);
    CHECK(ch::ExitCodeOf({ch::CallStatus::Failed, L"why"}) == ch::kExitHandler);
    CHECK(ch::ExitCodeOf({ch::CallStatus::NotRunning, L""}) == ch::kExitNotRunning);
    CHECK(ch::ExitCodeOf({ch::CallStatus::Nobody, L""}) == ch::kExitNobody);
    CHECK(ch::ExitCodeOf({ch::CallStatus::TooMany, L""}) == ch::kExitTooMany);
    CHECK(ch::ExitCodeOf({ch::CallStatus::Timeout, L""}) == ch::kExitTimeout);
    CHECK(ch::ExitCodeOf({ch::CallStatus::Refused, L""}) == ch::kExitFailed);
}

TEST(CallsAndEventsAreRateLimited) {
    ch::RateLimiter r;
    for (int i = 0; i < 10; ++i) CHECK(r.Take(L"u|todo", 100.0));
    CHECK(!r.Take(L"u|todo", 100.0));
    CHECK(r.Take(L"v|todo", 100.0));  // another person's own
    CHECK(r.Take(L"u|other", 100.0));
    CHECK(!r.Take(L"u|todo", 100.5));
    CHECK(r.Take(L"u|todo", 101.0));
    CHECK(!r.Take(L"u|todo", 101.0));
    CHECK(r.Take(L"u|todo", 200.0));
}

TEST(EventsWaitForAListenerOfTheirPerson) {
    ch::EventQueue q;
    auto event = [](const std::wstring &user, const std::wstring &channel, const std::wstring &text) {
        ch::Event e;
        e.user = user;
        e.channel = channel;
        e.component = L"00000000000000a1";
        e.value = Str(text);
        e.at = 133000000000000000ull;
        return e;
    };
    CHECK(q.Add(event(L"S-1-5-21-1", L"you.today.ticked", L"a")));
    CHECK(q.Add(event(L"S-1-5-21-2", L"you.today.ticked", L"b")));
    CHECK(q.Add(event(L"", L"you.today.ticked", L"c")));  // from the start-up screen
    CHECK(q.Add(event(L"S-1-5-21-1", L"you.today.other", L"d")));
    std::set<uint64_t> busy;
    const ch::Event *e = q.Next(L"S-1-5-21-1", L"you.today.ticked", busy);
    CHECK(e && e->value.string() == L"a");
    busy.insert(e->seq);
    e = q.Next(L"S-1-5-21-1", L"you.today.ticked", busy);
    CHECK(e && e->value.string() == L"c");  // the start-up screen's is anybody's
    busy.insert(e->seq);
    CHECK(!q.Next(L"S-1-5-21-1", L"you.today.ticked", busy));
    CHECK(q.Next(L"S-1-5-21-2", L"you.today.ticked", busy)->value.string() == L"b");
    const ch::Event *other = q.Next(L"S-1-5-21-1", L"you.today.other", {});
    CHECK(other && other->value.string() == L"d");
    // Kept between runs of the service, exactly.
    ch::EventQueue back;
    CHECK(ch::EventQueue::FromBlock(q.ToBlock(), &back) && back.size() == 4);
    CHECK(componentdata::Serialize(back.ToBlock()) == componentdata::Serialize(q.ToBlock()));
    CHECK(back.events()[0].at == 133000000000000000ull && back.events()[2].user.empty());
    CHECK(q.Remove(q.events()[0].seq) && q.size() == 3 && !q.Remove(999));
    // A later event gets a later number, even after a reload.
    CHECK(back.Add(event(L"S-1-5-21-1", L"you.today.x", L"e")) && back.events().back().seq > q.events().back().seq);
    // Malformed blocks are refused.
    std::wstring why;
    CHECK(!ch::EventQueue::FromBlock(Map({{L"next", Num(0)}}), &back, &why));
    CHECK(!ch::EventQueue::FromBlock(Map({{L"next", Num(5)}, {L"extra", Num(1)}}), &back, &why));
    CHECK(!ch::EventQueue::FromBlock(Map({{L"next", Num(5)}, {L"events", List({Map({{L"seq", Num(9)}})})}}), &back, &why));
    Value bad = Map({{L"next", Num(5)},
                     {L"events", List({Map({{L"seq", Num(1)}, {L"user", Str(L"S-1-5-21-1")}, {L"channel", Str(L"ticked")},
                                            {L"component", Str(L"00000000000000a1")}, {L"at", Num(1)}})})}});
    CHECK(!ch::EventQueue::FromBlock(bad, &back, &why));
    CHECK(ch::EventQueue::FromBlock(componentdata::EmptyBlock(), &back) && back.size() == 0);
}

TEST(EventsKeepToTheirLimits) {
    ch::EventQueue q;
    ch::Event e;
    e.user = L"S-1-5-21-1";
    e.channel = L"you.today.ticked";
    e.component = L"00000000000000a1";
    e.value = Str(std::wstring(17 * 1024, L'x'));
    std::wstring why;
    CHECK(!q.Add(e, &why) && !why.empty());
    for (int i = 0; i < 300; ++i) {
        e.value = Str(std::to_wstring(i));
        CHECK(q.Add(e));
    }
    CHECK(q.size() == ch::kMaxQueued && q.events().front().value.string() == std::to_wstring(300 - ch::kMaxQueued));
    // Another person's are kept apart, but all together they stay under the byte limit.
    e.user = L"S-1-5-21-2";
    e.value = Str(std::wstring(15 * 1024, L'y'));
    for (int i = 0; i < 100; ++i) CHECK(q.Add(e));
    CHECK(componentdata::Serialize(q.ToBlock()).size() <= ch::kMaxQueuedBytes + 64 * 1024);
}

// --- the command line ------------------------------------------------------------------------

TEST(CallAndListenReadTheirCommandLines) {
    using app::callcli::Command;
    Command c;
    std::wstring why;
    CHECK(app::callcli::ParseCommand({L"call", L"you.today", L"set-tasks", L"[]"}, &c, &why) && c.verb == Command::Verb::Call &&
          c.space == L"you.today" && c.name == L"set-tasks" && c.text == L"[]");
    CHECK(app::callcli::ParseCommand({L"call", L"you.today", L"count", L""}, &c, &why) && c.text.empty());
    CHECK(app::callcli::ParseCommand({L"call", L"you.today", L"count", L"-"}, &c, &why) && c.text == L"-");
    CHECK(app::callcli::ParseCommand({L"listen", L"you.today", L"ticked"}, &c, &why) && c.verb == Command::Verb::Listen && !c.once &&
          c.space == L"you.today" && c.name == L"ticked");
    CHECK(app::callcli::ParseCommand({L"listen", L"--once", L"you.today", L"ticked"}, &c, &why) && c.once);
    for (std::vector<std::wstring> bad : std::vector<std::vector<std::wstring>>{
             {L"call"}, {L"call", L"you.today"}, {L"call", L"you.today", L"go"}, {L"call", L"you.today", L"go", L"a", L"b"},
             {L"call", L"You", L"go", L"a"}, {L"call", L"you", L"Go", L"a"}, {L"listen"}, {L"listen", L"you.today"},
             {L"listen", L"you", L"ticked", L"x"}, {L"listen", L"you", L"tick-ed"}, {L"listen", L"you", L"a", L"--once", L"--once"},
             {L"push", L"todo", L"t.json"}})
        CHECK(!app::callcli::ParseCommand(bad, &c, &why));
    // animelogon.exe's roles: call and listen first, or after a sandbox.
    app::Arguments a;
    CHECK(app::ReadArguments({L"call", L"you.today", L"count", L""}, &a) == app::Role::Command && a.command.size() == 4 && !a.sandbox);
    a = {};
    CHECK(app::ReadArguments({L"--sandbox", L"D:\\box", L"call", L"you", L"go", L"-"}, &a) == app::Role::Command && a.sandbox &&
          a.dir == L"D:\\box" && a.command[0] == L"call");
    a = {};
    CHECK(app::ReadArguments({L"listen", L"you.today", L"ticked", L"--once"}, &a) == app::Role::Command && a.command.size() == 4);
    a = {};
    CHECK(app::ReadArguments({L"C:\\themes\\call"}, &a) == app::Role::App && a.open == L"C:\\themes\\call");
}

// --- the whole path --------------------------------------------------------------------------

namespace {

struct Captured {
    std::vector<std::string> out;
    std::vector<std::wstring> err;
    std::mutex lock;
    app::callcli::Io Io() {
        app::callcli::Io io;
        io.out = [this](const std::string &s) {
            std::lock_guard<std::mutex> hold(lock);
            out.push_back(s);
            return true;
        };
        io.err = [this](const std::wstring &s) {
            std::lock_guard<std::mutex> hold(lock);
            err.push_back(s);
            return true;
        };
        return io;
    }
};

std::wstring TestPipe(const wchar_t *what) { return Format(L"\\\\.\\pipe\\AnimeLogon.Test.%s.%lu", what, GetCurrentProcessId()); }

// The pipe's security as the service gives it, and this process, which is not SYSTEM, allowed as well
// to make the further instances the service makes as programs connect.
std::wstring TestSddl() { return std::wstring(ch::kPipeSddl) + L"(A;;GA;;;" + secure::ProcessUser(GetCurrentProcess()) + L")"; }

}  // namespace

TEST(AProgramCallsTheServiceAndListensToItOverThePipe) {
    Sandbox box(L"call-pipe");
    box.Install(kTasksId, kTasks);
    box.Install(kPlainId, kPlain);
    const std::wstring name = TestPipe(L"call"), sddl = TestSddl();
    app::callcli::Link link;
    link.pipe = name.c_str();
    link.serviceOnly = false;
    link.reconnectSeconds = 2;
    {
        // No service: the command says so.
        Captured c;
        CHECK(app::callcli::Call(L"you.today", L"count", L"", c.Io(), link) == ch::kExitFailed && c.err.size() == 1);
        CHECK(app::callcli::Listen(L"you.today", L"ticked", true, c.Io(), link) == ch::kExitFailed);
    }
    // The backend as the service would reach it: running, then not.
    std::atomic<bool> running{true};
    std::vector<std::wstring> handled;
    std::mutex handledLock;
    Namespaces service(
        [&](const std::wstring &component, const std::wstring &handler, const std::wstring &text) {
            std::lock_guard<std::mutex> hold(handledLock);
            handled.push_back(component + L"/" + handler + L"/" + text);
            if (!running) return ch::CallAnswer{ch::CallStatus::NotRunning, L""};
            if (text == L"bad") return ch::CallAnswer{ch::CallStatus::Failed, L"not JSON"};
            return ch::CallAnswer{ch::CallStatus::Answered, L"answer to " + text};
        },
        false);
    CHECK(service.Start(name.c_str(), sddl.c_str()));
    // A second service on the same name is refused: nobody else answers in its place.
    {
        Namespaces other(nullptr, false);
        CHECK(!other.Start(name.c_str(), sddl.c_str()));
    }
    {
        Captured c;
        CHECK(app::callcli::Call(L"you.today", L"set-tasks", L"[{\"title\":\"\u725b\u5976\"}]", c.Io(), link) == ch::kExitDone);
        CHECK(c.out.size() == 1 && c.out[0] == ToUtf8(L"answer to [{\"title\":\"\u725b\u5976\"}]") && c.err.empty());
        CHECK(handled.size() == 1 && handled[0] == kTasksId + L"/setTasks/[{\"title\":\"\u725b\u5976\"}]");
    }
    {
        // The handler's failure; an action the namespace does not have; a namespace nobody has; not running.
        Captured c;
        CHECK(app::callcli::Call(L"you.today", L"count", L"bad", c.Io(), link) == ch::kExitHandler && c.err.size() == 1 &&
              c.err[0].find(L"not JSON") != std::wstring::npos);
        CHECK(app::callcli::Call(L"you.today", L"nothing", L"x", c.Io(), link) == ch::kExitNobody);
        CHECK(app::callcli::Call(L"nobody.here", L"count", L"x", c.Io(), link) == ch::kExitNobody);
        running = false;
        CHECK(app::callcli::Call(L"you.today", L"count", L"x", c.Io(), link) == ch::kExitNotRunning);
        running = true;
        CHECK(handled.size() == 3);  // those two that named nothing went nowhere
    }
    {
        // Ten calls of one namespace at once, then one a second.
        Captured c;
        int tooMany = 0;
        for (int i = 0; i < 12; ++i) tooMany += app::callcli::Call(L"you.today", L"count", L"", c.Io(), link) == ch::kExitTooMany;
        CHECK(tooMany >= 1);
    }

    // Events: only one the component's namespace has; one waiting is printed to a listener that
    // comes later, then gone.
    std::wstring why;
    CHECK(!service.Emit(kTasksId, L"done", L"x", L"", &why) && !why.empty());
    CHECK(!service.Emit(kPlainId, L"ticked", L"x", L"", &why));
    CHECK(service.Emit(kTasksId, L"ticked", L"\u725b\u5976", L"", &why));
    CHECK(service.Waiting() == 1);
    {
        Captured c;
        CHECK(app::callcli::Listen(L"you.today", L"ticked", true, c.Io(), link) == 0);
        CHECK(c.out.size() == 1 && c.out[0] == "\"\\u725b\\u5976\"");
        // The service takes the listener's word that it printed it a moment after the command ends.
        for (int i = 0; i < 100 && service.Waiting() > 0; ++i) Sleep(20);
        CHECK(service.Waiting() == 0);
    }
    // A listener already there gets an event as it is sent, and the start-up screen's go to
    // anybody's listener; a text with a line break of its own stays one line.
    {
        Captured c;
        std::atomic<int> code{-1};
        std::thread listener([&] { code = app::callcli::Listen(L"you.today", L"ticked", false, c.Io(), link); });
        Sleep(300);
        CHECK(service.Emit(kTasksId, L"ticked", L"1", L"", &why));
        CHECK(service.Emit(kTasksId, L"ticked", L"two\nlines", L"", &why));
        for (int i = 0; i < 100 && service.Waiting() > 0; ++i) Sleep(20);
        CHECK(service.Waiting() == 0);
        service.Stop();  // the listener loses the service, tries for two seconds, then gives up
        listener.join();
        CHECK(code == ch::kExitFailed);
        CHECK(c.out.size() == 2 && c.out[0] == "\"1\"" && c.out[1] == "\"two\\nlines\"");
    }
    // Events wait in their file across runs of the service, and an event from another person's
    // lock screen is not this one's.
    {
        Namespaces again(nullptr, false);
        CHECK(again.Start(name.c_str(), sddl.c_str()));
        CHECK(again.Emit(kTasksId, L"ticked", L"3", L"S-1-5-21-0-0-0-1", &why));
        CHECK(again.Emit(kTasksId, L"ticked", L"4", L"", &why));
        // With no backend to reach, a call says it is not running.
        Captured c;
        CHECK(app::callcli::Call(L"you.today", L"count", L"", c.Io(), link) == ch::kExitNotRunning);
        again.Stop();
    }
    {
        Namespaces third(nullptr, false);
        CHECK(third.Start(name.c_str(), sddl.c_str()));
        CHECK(third.Waiting() == 2);
        Captured c;
        CHECK(app::callcli::Listen(L"you.today", L"ticked", true, c.Io(), link) == 0);
        CHECK(c.out.size() == 1 && c.out[0] == "\"4\"");
        for (int i = 0; i < 100 && third.Waiting() > 1; ++i) Sleep(20);
        CHECK(third.Waiting() == 1);
        third.Stop();
    }
}

// Under the pipe's own security, somebody signed in connects as animelogon.exe call does, reads and
// writes, but cannot make an instance of the pipe beside the service's, which another person's call
// could reach in its place.
TEST(OnlyTheServiceMakesInstancesOfTheCallsPipe) {
    const std::wstring name = TestPipe(L"instances");
    PSECURITY_DESCRIPTOR sd = nullptr;
    CHECK(ConvertStringSecurityDescriptorToSecurityDescriptorW(ch::kPipeSddl, SDDL_REVISION_1, &sd, nullptr));
    SECURITY_ATTRIBUTES sa{sizeof(sa), sd, FALSE};
    const DWORD type = PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS;
    // The first instance is this process's, as on a running machine the service's is the service's.
    HANDLE first = CreateNamedPipeW(name.c_str(), PIPE_ACCESS_DUPLEX, type, ch::kMaxConnections, 4096, 4096, 0, &sa);
    CHECK(first != INVALID_HANDLE_VALUE);
    HANDLE second = CreateNamedPipeW(name.c_str(), PIPE_ACCESS_DUPLEX, type, ch::kMaxConnections, 4096, 4096, 0, &sa);
    const DWORD refused = GetLastError();
    CHECK(second == INVALID_HANDLE_VALUE && refused == ERROR_ACCESS_DENIED);
    if (second != INVALID_HANDLE_VALUE) CloseHandle(second);
    // A program connects asking for GENERIC_WRITE, which includes that right, as animelogon.exe call does.
    HANDLE client = CreateFileW(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                                SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
    CHECK(client != INVALID_HANDLE_VALUE);
    if (client != INVALID_HANDLE_VALUE) {
        DWORD mode = PIPE_READMODE_MESSAGE;
        CHECK(SetNamedPipeHandleState(client, &mode, nullptr, nullptr));
        DWORD n = 0;
        CHECK(WriteFile(client, "ask", 3, &n, nullptr) && n == 3);
        char got[8] = {};
        CHECK(ReadFile(first, got, sizeof(got), &n, nullptr) && n == 3 && std::string(got, n) == "ask");
        CHECK(WriteFile(first, "answer", 6, &n, nullptr) && n == 6);
        CHECK(ReadFile(client, got, sizeof(got), &n, nullptr) && n == 6 && std::string(got, n) == "answer");
        CloseHandle(client);
    }
    if (first != INVALID_HANDLE_VALUE) CloseHandle(first);
    LocalFree(sd);
}

// --- the backend's side ----------------------------------------------------------------------

namespace {

// A runtime driven by hand, as the backend's tests drive one, started with kTasks's component.alc.
struct NamespaceBench {
    std::vector<backend::Message> sent;
    backend::Runtime runtime{[this](const backend::Message &m) { sent.push_back(m); }, [] { return 100.0; }};

    bool Start(const std::wstring &alc) {
        alc::Component c;
        std::wstring why;
        alc::Parse(ToUtf8(alc), &c, &why);
        backend::Message m;
        m.kind = backend::Kind::Start;
        m.component = kTasksId;
        m.source = ToUtf8(c.backend ? c.backend->source : L"");
        m.line = c.backend ? c.backend->line : 1;
        m.bytes = ToUtf8(alc);
        m.instructions = 2'000'000;
        m.memory = 32ull * 1024 * 1024;
        m.locked = true;
        m.user = L"alt";
        m.store = Map({{L"tasks", List({Task(L"Milk")})}});
        return runtime.Start(m);
    }
    void Call(uint64_t id, const wchar_t *function, std::vector<Value> values) {
        backend::Message m;
        m.kind = backend::Kind::Call;
        m.id = id;
        m.function = function;
        m.values = std::move(values);
        runtime.Take(m);
    }
    std::vector<backend::Message> Of(backend::Kind kind) const {
        std::vector<backend::Message> out;
        for (const backend::Message &m : sent)
            if (m.kind == kind) out.push_back(m);
        return out;
    }
};

}  // namespace

TEST(ABackendAnswersCallsAndSendsEvents) {
    NamespaceBench b;
    CHECK(b.Start(std::wstring(kTasks).replace(std::wstring(kTasks).find(L"</script>"), 0,
                                                L"function Service.two() Events.ticked('a\\nb') Events.ticked('c') end\n"
                                                L"function Service.wrong() Events.ticked({}) end\n"
                                                L"function Service.other() Events.done('x') end\n")));
    // A call's text in, its answer out (what animelogon.exe call prints).
    b.sent.clear();
    b.Call(1, L"setTasks", {Str(L"[{\"title\":\"Eggs\"},{\"title\":\"Tea\"}]")});
    auto replies = b.Of(backend::Kind::Reply);
    CHECK(replies.size() == 1 && replies[0].ok && replies[0].values.size() == 1 && replies[0].values[0].string() == L"ok");
    b.sent.clear();
    b.Call(2, L"count", {Str(L"")});
    replies = b.Of(backend::Kind::Reply);
    CHECK(replies.size() == 1 && replies[0].values[0].string() == L"2");
    b.sent.clear();
    b.Call(3, L"setTasks", {Str(L"[1,")});
    replies = b.Of(backend::Kind::Reply);
    CHECK(replies.size() == 1 && !replies[0].ok && !replies[0].text.empty());
    // An event goes out after the run's writes, then the answer.
    b.sent.clear();
    b.Call(4, L"finish", {Num(1)});
    int emit = -1, reply = -1;
    for (size_t i = 0; i < b.sent.size(); ++i) {
        if (b.sent[i].kind == backend::Kind::Emit && emit < 0) emit = (int)i;
        if (b.sent[i].kind == backend::Kind::Reply && reply < 0) reply = (int)i;
    }
    CHECK(emit >= 0 && reply > emit);
    auto emits = b.Of(backend::Kind::Emit);
    CHECK(emits.size() == 1 && emits[0].component == kTasksId && emits[0].function == L"ticked" && emits[0].values.size() == 1 &&
          emits[0].values[0].string() == L"Eggs");
    b.sent.clear();
    b.Call(5, L"two", {});
    emits = b.Of(backend::Kind::Emit);
    CHECK(emits.size() == 2 && emits[0].values[0].string() == L"a\nb" && emits[1].values[0].string() == L"c");
    // Text alone, and only the events its namespace has.
    b.sent.clear();
    b.Call(6, L"wrong", {});
    CHECK(b.Of(backend::Kind::Emit).empty() && !b.Of(backend::Kind::Reply)[0].ok);
    b.sent.clear();
    b.Call(7, L"other", {});
    CHECK(b.Of(backend::Kind::Emit).empty() && !b.Of(backend::Kind::Reply)[0].ok);
    // An event crosses the wire as it is.
    backend::Message m;
    m.kind = backend::Kind::Emit;
    m.component = kTasksId;
    m.function = L"ticked";
    m.values = {Str(L"Milk")};
    backend::Message back;
    CHECK(backend::Decode(backend::Encode(m), &back) && back.kind == backend::Kind::Emit && back.function == L"ticked" &&
          back.values[0].string() == L"Milk");
}

TEST(ABackendWithoutANamespaceSendsNothing) {
    NamespaceBench b;
    CHECK(b.Start(kMeta + L"<script lang=\"lua\" context=\"service\">\n"
                          L"function Service.go() Events.ticked('x') end\n"
                          L"function Service.empty() return tostring(next(Events) == nil) end\n</script>\n" + kPanel));
    b.Call(1, L"empty", {});
    CHECK(b.Of(backend::Kind::Reply).size() == 1 && b.Of(backend::Kind::Reply)[0].values[0].string() == L"true");
    b.sent.clear();
    b.Call(2, L"go", {});
    CHECK(b.Of(backend::Kind::Emit).empty() && !b.Of(backend::Kind::Reply)[0].ok);
}

// --- signals: from the backend to the frontend scripts -------------------------------------------

TEST(SignalsAreDeclaredWithTheirHandlers) {
    const std::wstring scripts = L"<script lang=\"lua\" context=\"service\">\nprint(1)\n</script>\n<script lang=\"lua\">\nfunction onRefresh(v) end\n</script>\n";
    alc::Component c;
    CHECK(ReadError(kMeta + L"<signal name=\"refresh\" handler={onRefresh}/><signal name=\"failed\" handler={onRefresh}/>" + scripts + kPanel, &c).empty());
    CHECK(c.signals.size() == 2 && c.signals[0].name == L"refresh" && c.signals[0].handler == L"onRefresh");
    CHECK(Refused(kMeta + L"<signal name=\"refresh\" handler={onRefresh}/>" + kBackend + kPanel, L"needs both"));
    CHECK(Refused(kMeta + L"<signal name=\"re-fresh\" handler={onRefresh}/>" + scripts + kPanel, L"a signal's name is a name"));
    CHECK(Refused(kMeta + L"<signal name=\"refresh\" handler=\"onRefresh\"/>" + scripts + kPanel, L"handler={onRefresh}"));
    CHECK(Refused(kMeta + L"<signal name=\"refresh\" handler={Service.go}/>" + scripts + kPanel, L"handler={onRefresh}"));
    CHECK(Refused(kMeta + L"<signal name=\"refresh\" handler={Store}/>" + scripts + kPanel, L"handler={onRefresh}"));
    CHECK(Refused(kMeta + L"<signal name=\"a\" handler={f}/><signal name=\"a\" handler={g}/>" + scripts + kPanel, L"two signals are called a"));
    CHECK(Refused(kMeta + L"<signal name=\"a\" handler={f}><x/></signal>" + scripts + kPanel, L"a <signal> holds nothing"));
}
