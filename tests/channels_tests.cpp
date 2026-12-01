// Push channels: the <channel> declarations, the JSON a push reads and the JSON a listener prints,
// the pipe's messages, the push's way into components' stores (and never their private blocks),
// the limits on pushes and events, the events waiting for listeners, the command line, and the
// whole path from animelogon.exe push and listen to the service and back over a real pipe, here on
// a sandbox's components.
#include <windows.h>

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
#include "pushchannels.h"
#include "pushcli.h"

using namespace animelogon;
using expr::Value;
namespace ch = animelogon::channels;

namespace {

const std::wstring kMeta = L"<meta format=\"2\" name=\"t\"/>\n";
const std::wstring kPanel = L"<panel><line><text>x</text></line></panel>\n";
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

// JSON read back; the reason it was refused, or empty.
std::wstring JsonError(const std::string &json, Value *out = nullptr) {
    Value v;
    std::wstring why;
    const bool ok = ch::DecodeJson(json, out ? out : &v, &why);
    return ok ? std::wstring() : (why.empty() ? L"?" : why);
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

// Tasks pushed by a sync tool into a list the Feed page shows and does not change; a backend that
// takes a channel without a key; one that emits; one that has nothing to do with channels.
const wchar_t *const kTasks = LR"(<meta format="2" name="Tasks"/>
<feed>
  <list id="tasks" label="Tasks" max="5" readonly="true" required="true">
    <text id="title" label="Title" max="40" required="true"/>
    <toggle id="done" label="Done"/>
  </list>
</feed>
<channel listen="todo" into="tasks" label="Tasks your sync tool pushes"/>
<channel emit="todo.done" label="A task ticked on the lock screen"/>
<store><number id="last"/><number id="pushed"/></store>
<script lang="lua" context="service">
function Service.finish(i) emit("todo.done", { title = Feed.tasks[i].title }) return true end
</script>
<panel>{#each Feed.tasks as t}<line><text>{t.title}</text></line>{/each}</panel>
)";
const wchar_t *const kCounter = LR"(<meta format="2" name="Counter"/>
<channel listen="todo" label="Counts what is pushed"/>
<store><number id="n"/></store>
<script lang="lua" context="service">
on_push("todo", function(v) Store.n = (Store.n or 0) + 1 end)
</script>
<panel><line><text>{Store.n}</text></line></panel>
)";
const wchar_t *const kPlain = LR"(<meta format="2" name="Plain"/>
<panel><line><text>{Time.text}</text></line></panel>
)";
const std::wstring kTasksId = L"00000000000000a1", kCounterId = L"00000000000000a2", kPlainId = L"00000000000000a3";

Value Task(const std::wstring &title, bool done = false) { return Map({{L"title", Str(title)}, {L"done", Value::Boolean(done)}}); }

}  // namespace

// --- declarations ----------------------------------------------------------------------------

TEST(ChannelNamesAreLowercaseWordsWithDots) {
    for (const wchar_t *ok : {L"todo", L"todo.done", L"com.example.sync", L"a", L"counter-2", L"x_y.z9"}) CHECK(alc::IsChannelName(ok));
    for (const wchar_t *bad : {L"", L"Todo", L"1todo", L".todo", L"todo.", L"todo..done", L"todo done", L"to/do", L"-x", L"t\u00e9"})
        CHECK(!alc::IsChannelName(bad));
    CHECK(alc::IsChannelName(std::wstring(64, L'a')));
    CHECK(!alc::IsChannelName(std::wstring(65, L'a')));
}

TEST(ChannelsAreReadFromTheComponent) {
    alc::Component c;
    CHECK(ReadError(kTasks, &c).empty());
    CHECK(c.channels.size() == 2);
    const alc::Channel *listen = c.FindChannel(alc::Channel::Kind::Listen, L"todo");
    CHECK(listen && listen->into == L"tasks" && listen->label == L"Tasks your sync tool pushes");
    const alc::Channel *emit = c.FindChannel(alc::Channel::Kind::Emit, L"todo.done");
    CHECK(emit && emit->into.empty());
    CHECK(!c.FindChannel(alc::Channel::Kind::Emit, L"todo"));
    // A backend that takes a channel needs no key; a key needs no backend.
    CHECK(ReadError(kCounter).empty());
    CHECK(ReadError(kMeta + L"<channel listen=\"todo\" into=\"tasks\" label=\"Tasks\"/>\n" + kPanel).empty());
    // A component may listen and emit on one name.
    CHECK(ReadError(kMeta + L"<channel listen=\"a\" label=\"x\"/><channel emit=\"a\" label=\"y\"/>\n" + kBackend + kPanel).empty());
}

TEST(ChannelsRefuseWhatTheyDoNotTake) {
    const std::wstring l = L"<channel listen=\"todo\" into=\"tasks\" label=\"T\"";
    CHECK(Refused(kMeta + L"<channel listen=\"a\" emit=\"b\" label=\"x\"/>" + kPanel, L"listens or emits"));
    CHECK(Refused(kMeta + L"<channel listen=\"a\"/>" + kPanel, L"listens or emits"));
    CHECK(Refused(kMeta + L"<channel emit=\"a\" into=\"b\" label=\"x\"/>" + kBackend + kPanel, L"into goes with listen"));
    CHECK(Refused(kMeta + L"<channel listen=\"a\" into=\"b\" label=\"x\" every=\"1\"/>" + kPanel, L"every"));
    CHECK(Refused(kMeta + L"<channel listen=\"To-do\" into=\"b\" label=\"x\"/>" + kPanel, L"a channel's name"));
    CHECK(Refused(kMeta + L"<channel listen=\"a..b\" into=\"b\" label=\"x\"/>" + kPanel, L"a channel's name"));
    CHECK(Refused(kMeta + L"<channel listen=\"a\" into=\"Tasks\" label=\"x\"/>" + kPanel, L"into names a key"));
    CHECK(Refused(kMeta + L"<channel listen=\"a\" into=\"b.c\" label=\"x\"/>" + kPanel, L"into names a key"));
    CHECK(Refused(kMeta + L"<channel listen=\"a\" into=\"b\" label=\"" + std::wstring(81, L'x') + L"\"/>" + kPanel, L"at most 80"));
    CHECK(Refused(kMeta + l + L"/>" + l + L"/>" + kPanel, L"listens on todo twice"));
    CHECK(Refused(kMeta + L"<channel emit=\"e\" label=\"x\"/><channel emit=\"e\" label=\"y\"/>" + kBackend + kPanel, L"emits on e twice"));
    // What depends on the rest of the file, whichever comes first.
    CHECK(Refused(kMeta + L"<settings><number id=\"tasks\" label=\"T\" default=\"1\"/></settings>" + l + L"/>" + kPanel, L"which is a setting"));
    CHECK(Refused(kMeta + l + L"/><settings><number id=\"tasks\" label=\"T\" default=\"1\"/></settings>" + kPanel, L"which is a setting"));
    CHECK(Refused(kMeta + L"<channel emit=\"e\" label=\"x\"/>" + kPanel, L"emitted by a backend"));
    CHECK(Refused(kMeta + L"<channel listen=\"a\" label=\"x\"/>" + kPanel, L"goes into no key"));
    CHECK(Refused(kMeta + L"<channel listen=\"a\" into=\"k\" label=\"x\"/><channel listen=\"b\" into=\"k\" label=\"y\"/>" + kPanel, L"both go into k"));
    std::wstring many = kMeta;
    for (int i = 0; i < 17; ++i) many += L"<channel listen=\"c" + std::to_wstring(i) + L"\" into=\"k" + std::to_wstring(i) + L"\" label=\"x\"/>";
    CHECK(Refused(many + kPanel, L"at most 16 channels"));
    CHECK(Refused(kMeta + L"<panel><channel listen=\"a\" into=\"b\" label=\"x\"/></panel>", L"belongs at the top"));
}

TEST(TheInstallConfirmationListsChannels) {
    alc::Component c;
    CHECK(ReadError(kTasks, &c).empty());
    bool push = false, emit = false;
    for (const alc::Capability &cap : alc::CapabilitiesOf(c)) {
        if (cap.id == "push") push = cap.details == std::vector<std::wstring>{L"todo"};
        if (cap.id == "emit") emit = cap.details == std::vector<std::wstring>{L"todo.done"};
    }
    CHECK(push && emit);
    CHECK(ReadError(kPlain, &c).empty());
    for (const alc::Capability &cap : alc::CapabilitiesOf(c)) CHECK(cap.id != "push" && cap.id != "emit");
}

// --- JSON ------------------------------------------------------------------------------------

TEST(PushedJsonIsReadIntoStoreValues) {
    Value v;
    CHECK(JsonError(R"([{"title":"Milk","done":false},{"title":"\u725b\u5976 \ud83e\udd5b","n":-1.5e2}])", &v).empty());
    CHECK(v.table() && v.table()->list.size() == 2);
    CHECK(v.table()->list[0].table()->Field(L"title").string() == L"Milk");
    CHECK(v.table()->list[0].table()->Field(L"done").type() == Value::Type::Boolean && !v.table()->list[0].table()->Field(L"done").boolean());
    CHECK(v.table()->list[1].table()->Field(L"title").string() == L"\u725b\u5976 \U0001F95B");
    CHECK(v.table()->list[1].table()->Field(L"n").number() == -150);
    // A byte order mark, white space, any scalar alone; an empty object is an empty list.
    CHECK(JsonError("\xEF\xBB\xBF \r\n\t 42 \n", &v).empty() && v.number() == 42);
    CHECK(JsonError("\"a/b\\/c\\n\"", &v).empty() && v.string() == L"a/b/c\n");
    CHECK(JsonError("{}", &v).empty() && v.table() && v.table()->list.empty() && v.table()->fields.empty());
    CHECK(JsonError("-0", &v).empty() && v.number() == 0 && !std::signbit(v.number()));
    // null alone removes the key: it reads as nil.
    CHECK(JsonError("null", &v).empty() && v.nil());
}

TEST(PushedJsonIsRefusedBeyondItsRules) {
    for (const char *bad : {"", "   ", "[1,]", "{\"a\":1,}", "[1 2]", "{'a':1}", "{\"a\" 1}", "tru", "01", "1.", ".5", "1e", "+1",
                            "NaN", "Infinity", "1e999", "-1e999", "[1]x", "{\"a\":1}{}", "\"\\x\"", "\"\\u12\"", "\"tab\there\"",
                            "\"\\u0000\"", "\"\\ud800\"", "\"\\udc00\"", "\"\\ud800\\u0041\"", "[null]", "{\"a\":null}"})
        CHECK(!JsonError(bad).empty());
    CHECK(JsonError("{\"a\":1,\"a\":2}").find(L"twice") != std::wstring::npos);
    CHECK(JsonError("[null]").find(L"null") != std::wstring::npos);
    CHECK(!JsonError("\"\xC3\x28\"").empty());       // not UTF-8
    CHECK(!JsonError("\"\xED\xA0\x80\"").empty());   // a surrogate written in UTF-8
    CHECK(!JsonError("\"\xC0\xAF\"").empty());       // an overlong form
    // Depth: a store key's value nests one less than the store's 16.
    std::string deep(15, '['), close(15, ']');
    CHECK(JsonError(deep + close).empty());
    CHECK(!JsonError("[" + deep + close + "]").empty());
    // Sizes: 1 MB of JSON, 10000 items, 64 KB strings, 128-character keys, 100000 values.
    CHECK(!JsonError(std::string(ch::kMaxJsonBytes + 1, ' ')).empty());
    std::string items = "[";
    for (int i = 0; i < 10001; ++i) items += i ? ",1" : "1";
    CHECK(!JsonError(items + "]").empty());
    CHECK(JsonError("\"" + std::string(65536, 'a') + "\"").empty());
    CHECK(!JsonError("\"" + std::string(65537, 'a') + "\"").empty());
    CHECK(JsonError("{\"" + std::string(128, 'k') + "\":1}").empty());
    CHECK(!JsonError("{\"" + std::string(129, 'k') + "\":1}").empty());
    CHECK(!JsonError("{\"\\n\":1}").empty());
    std::string wide = "[";
    for (int i = 0; i < 11; ++i) {
        wide += i ? ",[" : "[";
        for (int j = 0; j < 9999; ++j) wide += j ? ",0" : "0";
        wide += "]";
    }
    CHECK(JsonError(wide + "]").find(L"100000") != std::wstring::npos);
    // Problems say where they are.
    CHECK(JsonError("[1,\n2,\n]").find(L"line 3") != std::wstring::npos);
}

TEST(EventsArePrintedAsAsciiJson) {
    CHECK(ch::EncodeJson(Value()) == "null");
    CHECK(ch::EncodeJson(Num(3)) == "3");
    CHECK(ch::EncodeJson(Num(-2.5)) == "-2.5");
    CHECK(ch::EncodeJson(Num(0.1)) == "0.1");
    CHECK(ch::EncodeJson(Num(1e300)) == "1e+300");
    CHECK(ch::EncodeJson(Value::Boolean(true)) == "true");
    CHECK(ch::EncodeJson(Str(L"a\"b\\c\n\u00e9\u725b\U0001F95B\x01")) == "\"a\\\"b\\\\c\\n\\u00e9\\u725b\\ud83e\\udd5b\\u0001\"");
    CHECK(ch::EncodeJson(Map({{L"b", Num(1)}, {L"a", List({Str(L"x"), Value::Boolean(false)})}})) == "{\"a\":[\"x\",false],\"b\":1}");
    CHECK(ch::EncodeJson(List({})) == "[]");
    // What a listener prints reads back as what was emitted.
    const Value v = Map({{L"title", Str(L"\u725b\u5976")}, {L"n", Num(1.25)}, {L"tags", List({Str(L"a"), Num(-7)})}});
    Value back;
    CHECK(JsonError(ch::EncodeJson(v), &back).empty() && ch::EncodeJson(back) == ch::EncodeJson(v));
    for (char c : ch::EncodeJson(v)) CHECK((unsigned char)c < 0x80);
}

// --- the pipe's messages ---------------------------------------------------------------------

TEST(PushMessagesAreReadAsStrictlyAsTheStore) {
    ch::Request q;
    q.kind = ch::Request::Kind::Push;
    q.push.channel = L"todo";
    q.push.value = List({Task(L"Milk")});
    const std::string bytes = ch::EncodeRequest(q);
    ch::Request back;
    CHECK(ch::DecodeRequest(bytes, &back) && back.kind == ch::Request::Kind::Push && back.push.channel == L"todo" &&
          back.push.value.table()->list[0].table()->Field(L"title").string() == L"Milk");
    // Every shorter message, and one longer, is refused.
    for (size_t n = 0; n < bytes.size(); ++n) CHECK(!ch::DecodeRequest(bytes.substr(0, n), &back));
    CHECK(!ch::DecodeRequest(bytes + "x", &back));
    // A nil value: the empty block.
    q.push.value = Value();
    CHECK(ch::DecodeRequest(ch::EncodeRequest(q), &back) && back.push.value.nil());
    // A channel that is not one.
    q.push.channel = L"Bad Name";
    CHECK(!ch::DecodeRequest(ch::EncodeRequest(q), &back));
    ch::Request l;
    l.kind = ch::Request::Kind::Listen;
    l.listen.channel = L"todo.done";
    l.listen.once = true;
    CHECK(ch::DecodeRequest(ch::EncodeRequest(l), &back) && back.kind == ch::Request::Kind::Listen && back.listen.once &&
          back.listen.channel == L"todo.done");
    std::string tampered = ch::EncodeRequest(l);
    tampered.back() = 2;
    CHECK(!ch::DecodeRequest(tampered, &back));

    ch::PushAnswer a;
    a.status = ch::PushStatus::Delivered;
    a.deliveries = {{L"00000000000000a1", L"Tasks", true, L""}, {L"00000000000000a2", L"Other", false, L"not a list"}};
    ch::PushAnswer ab;
    const std::string ans = ch::EncodePushAnswer(a);
    CHECK(ch::DecodePushAnswer(ans, &ab) && ab.deliveries.size() == 2 && ab.deliveries[1].why == L"not a list" && !ab.deliveries[1].ok);
    for (size_t n = 0; n < ans.size(); ++n) CHECK(!ch::DecodePushAnswer(ans.substr(0, n), &ab));
    ch::ServiceMessage m;
    m.kind = ch::ServiceMessage::Kind::Event;
    m.seq = 300;
    m.value = Map({{L"title", Str(L"Milk")}});
    ch::ServiceMessage mb;
    CHECK(ch::DecodeServiceMessage(ch::EncodeServiceMessage(m), &mb) && mb.seq == 300 && mb.value.table()->Field(L"title").string() == L"Milk");
    uint64_t seq = 0;
    CHECK(ch::DecodeAck(ch::EncodeAck(300), &seq) && seq == 300);
    CHECK(!ch::DecodeAck(ch::EncodeAck(300) + "x", &seq));
}

TEST(APushsExitCodeSaysWhatBecameOfIt) {
    ch::PushAnswer a;
    a.status = ch::PushStatus::Delivered;
    a.deliveries = {{L"a", L"A", true, L""}};
    CHECK(ch::ExitCodeOf(a) == 0);
    a.deliveries.push_back({L"b", L"B", false, L"no"});
    CHECK(ch::ExitCodeOf(a) == 6);
    a.deliveries.erase(a.deliveries.begin());
    CHECK(ch::ExitCodeOf(a) == 5);
    a.status = ch::PushStatus::Nobody;
    CHECK(ch::ExitCodeOf(a) == 4);
    a.status = ch::PushStatus::TooMany;
    CHECK(ch::ExitCodeOf(a) == 7);
    a.status = ch::PushStatus::Refused;
    CHECK(ch::ExitCodeOf(a) == 1);
}

// --- into the store --------------------------------------------------------------------------

TEST(APushGoesIntoTheStoresOfTheComponentsListening) {
    Sandbox box(L"push-deliver");
    box.Install(kTasksId, kTasks);
    box.Install(kCounterId, kCounter);
    box.Install(kPlainId, kPlain);
    ch::Directory dir;
    dir.Refresh();
    CHECK(dir.Declaring(alc::Channel::Kind::Listen, L"todo").size() == 2);
    CHECK(dir.Declaring(alc::Channel::Kind::Emit, L"todo.done").size() == 1);
    CHECK(dir.Find(kPlainId) && dir.Find(kPlainId)->channels.empty());
    std::vector<std::wstring> told;
    auto write = [](const std::wstring &id, const componentdata::Write &w, std::wstring *why) {
        // A push only ever writes the store, as a push.
        CHECK(w.source == componentdata::Source::Push && w.block == componentdata::Block::Store);
        return componentdata::Commit(id, w, false, nullptr, why);
    };
    auto tell = [&](const std::wstring &id, const std::wstring &channel, const Value &) { told.push_back(id + L"/" + channel); };
    ch::Push push{L"todo", List({Task(L"Milk"), Task(L"Bread", true)})};
    ch::PushAnswer a = ch::Deliver(dir, push, write, tell);
    CHECK(a.status == ch::PushStatus::Delivered && a.deliveries.size() == 2 && ch::ExitCodeOf(a) == 0);
    CHECK(told.size() == 2);
    Value kept;
    CHECK(componentdata::ReadBlock(componentdata::StorePath(kTasksId), &kept) && kept.table()->Field(L"tasks").table()->list.size() == 2);
    // The counter has no key: nothing is written for it.
    CHECK(GetFileAttributesW(componentdata::StorePath(kCounterId).c_str()) == INVALID_FILE_ATTRIBUTES);
    // What the Feed module does not take is refused for that component alone, and nothing changes.
    told.clear();
    a = ch::Deliver(dir, {L"todo", Str(L"Milk")}, write, tell);
    CHECK(ch::ExitCodeOf(a) == 6 && told.size() == 1 && told[0] == kCounterId + L"/todo");
    for (const ch::Delivery &d : a.deliveries)
        if (d.component == kTasksId) CHECK(!d.ok && !d.why.empty() && d.name == L"Tasks");
    a = ch::Deliver(dir, {L"todo", List({Task(L"1"), Task(L"2"), Task(L"3"), Task(L"4"), Task(L"5"), Task(L"6")})}, write, tell);
    CHECK(ch::ExitCodeOf(a) == 6);
    a = ch::Deliver(dir, {L"todo", List({Map({{L"done", Value::Boolean(true)}})})}, write, tell);
    CHECK(ch::ExitCodeOf(a) == 6);
    // Removing a required module's key is refused; nobody listening on a channel says so.
    a = ch::Deliver(dir, {L"todo", Value()}, write, tell);
    CHECK(ch::ExitCodeOf(a) == 6);
    CHECK(componentdata::ReadBlock(componentdata::StorePath(kTasksId), &kept) && kept.table()->Field(L"tasks").table()->list.size() == 2);
    CHECK(ch::Deliver(dir, {L"nobody", Num(1)}, write, tell).status == ch::PushStatus::Nobody);
    // A push never reaches a private block, whoever passes it on.
    componentdata::Write w;
    w.source = componentdata::Source::Push;
    w.block = componentdata::Block::Private;
    w.changes = {{L"cursor", false, Str(L"x")}};
    std::wstring why;
    CHECK(!componentdata::Commit(kTasksId, w, false, nullptr, &why) && !why.empty());
    CHECK(GetFileAttributesW(componentdata::PrivatePath(kTasksId).c_str()) == INVALID_FILE_ATTRIBUTES);
    // A component changed or removed is read again.
    box.Install(kPlainId, std::wstring(kPlain).replace(std::wstring(kPlain).find(L"<panel>"), 0, L"<channel listen=\"todo\" into=\"x\" label=\"x\"/>\n"));
    dir.Refresh();
    CHECK(dir.Declaring(alc::Channel::Kind::Listen, L"todo").size() == 3);
    secure::RemoveTree(ComponentDir(kPlainId));
    dir.Refresh();
    CHECK(dir.Declaring(alc::Channel::Kind::Listen, L"todo").size() == 2 && !dir.Find(kPlainId));
}

// --- limits ----------------------------------------------------------------------------------

TEST(PushesAndEventsAreRateLimited) {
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

TEST(TheLastValuePushedIsKeptForEachPerson) {
    ch::LastValues last;
    last.Keep(L"S-1-5-21-1", L"todo", Num(1));
    last.Keep(L"S-1-5-21-2", L"todo", Num(2));
    CHECK(last.Last(L"S-1-5-21-1", L"todo").number() == 1);
    CHECK(last.Last(L"S-1-5-21-2", L"todo").number() == 2);
    CHECK(last.Last(L"S-1-5-21-3", L"todo").nil());
    // The start-up screen's backend reads the last anybody pushed.
    CHECK(last.Last(L"", L"todo").number() == 2);
    last.Keep(L"S-1-5-21-1", L"todo", Num(3));
    CHECK(last.Last(L"", L"todo").number() == 3);
    last.Keep(L"S-1-5-21-1", L"todo", Value());
    CHECK(last.Last(L"S-1-5-21-1", L"todo").nil() && last.Last(L"", L"todo").number() == 2);
    for (int i = 0; i < 300; ++i) last.Keep(L"S-1-5-21-9", L"c" + std::to_wstring(i), Num(i));
    CHECK(last.Last(L"S-1-5-21-2", L"todo").nil());  // the oldest went
    CHECK(last.Last(L"S-1-5-21-9", L"c299").number() == 299);
}

TEST(EventsWaitForAListenerOfTheirPerson) {
    ch::EventQueue q;
    auto event = [](const std::wstring &user, const std::wstring &channel, Value v = Value()) {
        ch::Event e;
        e.user = user;
        e.channel = channel;
        e.component = L"00000000000000a1";
        e.value = std::move(v);
        e.at = 133000000000000000ull;
        return e;
    };
    CHECK(q.Add(event(L"S-1-5-21-1", L"todo.done", Str(L"a"))));
    CHECK(q.Add(event(L"S-1-5-21-2", L"todo.done", Str(L"b"))));
    CHECK(q.Add(event(L"", L"todo.done", Str(L"c"))));  // from the start-up screen
    CHECK(q.Add(event(L"S-1-5-21-1", L"other")));
    std::set<uint64_t> busy;
    const ch::Event *e = q.Next(L"S-1-5-21-1", L"todo.done", busy);
    CHECK(e && e->value.string() == L"a");
    busy.insert(e->seq);
    e = q.Next(L"S-1-5-21-1", L"todo.done", busy);
    CHECK(e && e->value.string() == L"c");  // the start-up screen's is anybody's
    busy.insert(e->seq);
    CHECK(!q.Next(L"S-1-5-21-1", L"todo.done", busy));
    CHECK(q.Next(L"S-1-5-21-2", L"todo.done", busy)->value.string() == L"b");
    const ch::Event *other = q.Next(L"S-1-5-21-1", L"other", {});
    CHECK(other && other->value.nil());
    // Kept between runs of the service, exactly.
    ch::EventQueue back;
    CHECK(ch::EventQueue::FromBlock(q.ToBlock(), &back) && back.size() == 4);
    CHECK(componentdata::Serialize(back.ToBlock()) == componentdata::Serialize(q.ToBlock()));
    CHECK(back.events()[0].at == 133000000000000000ull && back.events()[2].user.empty());
    CHECK(q.Remove(q.events()[0].seq) && q.size() == 3 && !q.Remove(999));
    // A later event gets a later number, even after a reload.
    ch::Event later = event(L"S-1-5-21-1", L"x");
    CHECK(back.Add(later) && back.events().back().seq > q.events().back().seq);
    // Malformed blocks are refused.
    std::wstring why;
    CHECK(!ch::EventQueue::FromBlock(Map({{L"next", Num(0)}}), &back, &why));
    CHECK(!ch::EventQueue::FromBlock(Map({{L"next", Num(5)}, {L"extra", Num(1)}}), &back, &why));
    CHECK(!ch::EventQueue::FromBlock(Map({{L"next", Num(5)}, {L"events", List({Map({{L"seq", Num(9)}})})}}), &back, &why));
    Value bad = Map({{L"next", Num(5)},
                     {L"events", List({Map({{L"seq", Num(1)}, {L"user", Str(L"nobody")}, {L"channel", Str(L"a")},
                                            {L"component", Str(L"00000000000000a1")}, {L"at", Num(1)}})})}});
    CHECK(!ch::EventQueue::FromBlock(bad, &back, &why));
    CHECK(ch::EventQueue::FromBlock(componentdata::EmptyBlock(), &back) && back.size() == 0);
}

TEST(EventsKeepToTheirLimits) {
    ch::EventQueue q;
    ch::Event e;
    e.user = L"S-1-5-21-1";
    e.channel = L"todo.done";
    e.component = L"00000000000000a1";
    e.value = Str(std::wstring(17 * 1024, L'x'));
    std::wstring why;
    CHECK(!q.Add(e, &why) && !why.empty());
    e.value = Num(0);
    for (int i = 0; i < 300; ++i) {
        e.value = Num(i);
        CHECK(q.Add(e));
    }
    CHECK(q.size() == ch::kMaxQueued && q.events().front().value.number() == 300 - ch::kMaxQueued);
    // Another person's are kept apart, but all together they stay under the byte limit.
    e.user = L"S-1-5-21-2";
    e.value = Str(std::wstring(15 * 1024, L'y'));
    for (int i = 0; i < 100; ++i) CHECK(q.Add(e));
    CHECK(componentdata::Serialize(q.ToBlock()).size() <= ch::kMaxQueuedBytes + 64 * 1024);
}

// --- the command line ------------------------------------------------------------------------

TEST(PushAndListenReadTheirCommandLines) {
    app::pushcli::Command c;
    std::wstring why;
    CHECK(app::pushcli::ParseCommand({L"push", L"todo", L"C:\\t.json"}, &c, &why) && c.verb == app::pushcli::Command::Verb::Push &&
          c.channel == L"todo" && c.file == L"C:\\t.json");
    CHECK(app::pushcli::ParseCommand({L"push", L"todo", L"-"}, &c, &why) && c.file == L"-");
    CHECK(app::pushcli::ParseCommand({L"listen", L"todo.done"}, &c, &why) && c.verb == app::pushcli::Command::Verb::Listen && !c.once);
    CHECK(app::pushcli::ParseCommand({L"listen", L"todo.done", L"--once"}, &c, &why) && c.once);
    CHECK(app::pushcli::ParseCommand({L"listen", L"--once", L"todo.done"}, &c, &why) && c.once && c.channel == L"todo.done");
    for (std::vector<std::wstring> bad : std::vector<std::vector<std::wstring>>{
             {L"push"}, {L"push", L"todo"}, {L"push", L"todo", L"a", L"b"}, {L"push", L"Todo", L"a"}, {L"push", L"todo", L""},
             {L"listen"}, {L"listen", L"--once"}, {L"listen", L"a", L"b"}, {L"listen", L"a", L"--once", L"--once"}, {L"listen", L"a", L"--all"},
             {L"pull", L"todo"}})
        CHECK(!app::pushcli::ParseCommand(bad, &c, &why));
    // animelogon.exe's roles: push and listen first, or after a sandbox.
    app::Arguments a;
    CHECK(app::ReadArguments({L"push", L"todo", L"t.json"}, &a) == app::Role::Command && a.command.size() == 3 && !a.sandbox);
    a = {};
    CHECK(app::ReadArguments({L"--sandbox", L"D:\\box", L"push", L"todo", L"-"}, &a) == app::Role::Command && a.sandbox &&
          a.dir == L"D:\\box" && a.command[0] == L"push");
    a = {};
    CHECK(app::ReadArguments({L"listen", L"todo.done", L"--once"}, &a) == app::Role::Command && a.command.size() == 3);
    a = {};
    CHECK(app::ReadArguments({L"C:\\themes\\push"}, &a) == app::Role::App && a.open == L"C:\\themes\\push");
}

// --- the whole path --------------------------------------------------------------------------

namespace {

struct Captured {
    std::vector<std::string> out;
    std::vector<std::wstring> say, err;
    std::mutex lock;
    app::pushcli::Io Io() {
        app::pushcli::Io io;
        io.out = [this](const std::string &s) {
            std::lock_guard<std::mutex> hold(lock);
            out.push_back(s);
            return true;
        };
        io.say = [this](const std::wstring &s) {
            std::lock_guard<std::mutex> hold(lock);
            say.push_back(s);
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

}  // namespace

TEST(AProgramPushesToTheServiceAndListensToItOverThePipe) {
    Sandbox box(L"push-pipe");
    box.Install(kTasksId, kTasks);
    box.Install(kCounterId, kCounter);
    const std::wstring name = TestPipe(L"push");
    app::pushcli::Link link;
    link.pipe = name.c_str();
    link.serviceOnly = false;
    link.reconnectSeconds = 2;
    std::vector<std::wstring> pushedTo;
    auto commit = [](const std::wstring &id, const componentdata::Write &w, std::wstring *why) { return componentdata::Commit(id, w, false, nullptr, why); };
    {
        // No service: the command says so.
        Captured c;
        CHECK(app::pushcli::Push(L"todo", "[]", L"t.json", c.Io(), link) == ch::kExitFailed && c.err.size() == 1);
        CHECK(app::pushcli::Listen(L"todo.done", true, c.Io(), link) == ch::kExitFailed);
    }
    PushChannels service(commit, false);
    service.OnPush([&](const std::wstring &component, const std::wstring &channel, const Value &, const std::wstring &user) {
        CHECK(!user.empty() && user.compare(0, 4, L"S-1-") == 0);
        pushedTo.push_back(component + L"/" + channel);
    });
    CHECK(service.Start(name.c_str()));
    // A second service on the same name is refused: nobody else answers in its place.
    {
        PushChannels other(commit, false);
        CHECK(!other.Start(name.c_str()));
    }
    {
        Captured c;
        CHECK(app::pushcli::Push(L"todo", "[{\"title\":\"Milk\"},{\"title\":\"\\u725b\\u5976\",\"done\":true}]", L"t.json", c.Io(), link) == 0);
        CHECK(c.say.size() == 2 && c.err.empty());
        CHECK(pushedTo.size() == 2);
        Value kept;
        CHECK(componentdata::ReadBlock(componentdata::StorePath(kTasksId), &kept));
        CHECK(kept.table()->Field(L"tasks").table()->list[1].table()->Field(L"title").string() == L"\u725b\u5976");
    }
    {
        // Refused by one, taken by the other; not JSON; nobody listening.
        Captured c;
        CHECK(app::pushcli::Push(L"todo", "\"Milk\"", L"t.json", c.Io(), link) == ch::kExitPartly && c.say.size() == 1 && c.err.size() == 1);
        CHECK(app::pushcli::Push(L"todo", "[1,", L"t.json", c.Io(), link) == ch::kExitBadJson);
        CHECK(app::pushcli::Push(L"nobody", "1", L"t.json", c.Io(), link) == ch::kExitNobody);
    }
    {
        // Ten pushes on one channel at once, then one a second.
        Captured c;
        int tooMany = 0;
        for (int i = 0; i < 12; ++i) tooMany += app::pushcli::Push(L"todo", "[]", L"t.json", c.Io(), link) == ch::kExitTooMany;
        CHECK(tooMany >= 1);
    }
    // The counter's backend reads the last value its person pushed when it starts.
    const Value last = service.Last(kCounterId, L"");
    CHECK(last.table() && last.table()->Field(L"todo").table());
    CHECK(service.Last(kPlainId, L"").table() && service.Last(kPlainId, L"").table()->fields.empty());

    // Events: only on a channel the component declares; one waiting is printed to a listener that
    // comes later, then gone.
    std::wstring why;
    CHECK(!service.Emit(kTasksId, L"todo", Str(L"x"), L"", &why) && !why.empty());
    CHECK(!service.Emit(kCounterId, L"todo.done", Str(L"x"), L"", &why));
    CHECK(service.Emit(kTasksId, L"todo.done", Map({{L"title", Str(L"\u725b\u5976")}}), L"", &why));
    CHECK(service.Waiting() == 1);
    {
        Captured c;
        CHECK(app::pushcli::Listen(L"todo.done", true, c.Io(), link) == 0);
        CHECK(c.out.size() == 1 && c.out[0] == "{\"title\":\"\\u725b\\u5976\"}");
        // The service takes the listener's word that it printed it a moment after the command ends.
        for (int i = 0; i < 100 && service.Waiting() > 0; ++i) Sleep(20);
        CHECK(service.Waiting() == 0);
    }
    // A listener already there gets an event as it is emitted, and the start-up screen's go to
    // anybody's listener.
    {
        Captured c;
        std::atomic<int> code{-1};
        std::thread listener([&] { code = app::pushcli::Listen(L"todo.done", false, c.Io(), link); });
        Sleep(300);
        CHECK(service.Emit(kTasksId, L"todo.done", Num(1), L"", &why));
        CHECK(service.Emit(kTasksId, L"todo.done", Num(2), L"", &why));
        for (int i = 0; i < 100 && service.Waiting() > 0; ++i) Sleep(20);
        CHECK(service.Waiting() == 0);
        service.Stop();  // the listener loses the service, tries for two seconds, then gives up
        listener.join();
        CHECK(code == ch::kExitFailed);
        CHECK(c.out.size() == 2 && c.out[0] == "1" && c.out[1] == "2");
    }
    // Events wait in their file across runs of the service, and an event from another person's
    // lock screen is not this one's.
    {
        PushChannels again(commit, false);
        CHECK(again.Start(name.c_str()));
        CHECK(again.Emit(kTasksId, L"todo.done", Num(3), L"S-1-5-21-0-0-0-1", &why));
        CHECK(again.Emit(kTasksId, L"todo.done", Num(4), L"", &why));
        again.Stop();
    }
    {
        PushChannels third(commit, false);
        CHECK(third.Start(name.c_str()));
        CHECK(third.Waiting() == 2);
        Captured c;
        CHECK(app::pushcli::Listen(L"todo.done", true, c.Io(), link) == 0);
        CHECK(c.out.size() == 1 && c.out[0] == "4");
        for (int i = 0; i < 100 && third.Waiting() > 1; ++i) Sleep(20);
        CHECK(third.Waiting() == 1);
        third.Stop();
    }
}

// --- the backend's side ----------------------------------------------------------------------

namespace {

// A runtime driven by hand, as the backend's tests drive one, started with channels.
struct ChannelBench {
    std::vector<backend::Message> sent;
    backend::Runtime runtime{[this](const backend::Message &m) { sent.push_back(m); }, [] { return 100.0; }};

    bool Start(const std::string &source, expr::Value channels) {
        backend::Message m;
        m.kind = backend::Kind::Start;
        m.component = kTasksId;
        m.source = source;
        m.line = 1;
        m.instructions = 2'000'000;
        m.memory = 32ull * 1024 * 1024;
        m.locked = true;
        m.user = L"alt";
        m.channels = std::move(channels);
        return runtime.Start(m);
    }
    void Push(const wchar_t *channel, Value value) {
        backend::Message m;
        m.kind = backend::Kind::Push;
        m.function = channel;
        m.values = {std::move(value)};
        runtime.Take(m);
    }
    std::vector<backend::Message> Of(backend::Kind kind) const {
        std::vector<backend::Message> out;
        for (const backend::Message &m : sent)
            if (m.kind == kind) out.push_back(m);
        return out;
    }
    bool Logged(const std::wstring &words) const {
        for (const backend::Message &m : sent)
            if (m.kind == backend::Kind::Log && m.text.find(words) != std::wstring::npos) return true;
        return false;
    }
    Value Stored(const wchar_t *key) const {
        const expr::Table *t = runtime.Snapshot(backend::Block::Store).table();
        return t ? t->Field(key) : Value();
    }
};

Value Channels(Value last, std::vector<std::wstring> listen, std::vector<std::wstring> emit) {
    std::vector<Value> l, e;
    for (const std::wstring &n : listen) l.push_back(Str(n));
    for (const std::wstring &n : emit) e.push_back(Str(n));
    return Map({{L"last", std::move(last)}, {L"listen", List(std::move(l))}, {L"emit", List(std::move(e))}});
}

}  // namespace

TEST(ABackendTakesPushesAndEmitsEvents) {
    ChannelBench b;
    CHECK(b.Start(R"(
        Store.started = channels.todo and #channels.todo or 0
        on_push("todo", function(value, name)
            Store.pushes = (Store.pushes or 0) + 1
            Store.seen = name .. ":" .. #value .. ":" .. #channels.todo
        end)
        function Service.finish(i)
            Store.ticked = i
            emit("todo.done", { title = "Milk", done = true })
            return true
        end
        function Service.nothing() return emit("todo.done") end
        function Service.undeclared() emit("todo") end
        function Service.listen_undeclared() on_push("other", function() end) end
    )",
                  Channels(Map({{L"todo", List({Str(L"a"), Str(L"b")})}}), {L"todo"}, {L"todo.done"})));
    CHECK(b.Stored(L"started").number() == 2);
    // A push: channels follows it, and on_push runs with it.
    b.sent.clear();
    b.Push(L"todo", List({Str(L"x"), Str(L"y"), Str(L"z")}));
    CHECK(b.Stored(L"pushes").number() == 1 && b.Stored(L"seen").string() == L"todo:3:3");
    // A channel it does not listen on is not taken.
    b.Push(L"todo.done", List({Str(L"x")}));
    CHECK(b.Stored(L"pushes").number() == 1);
    // An emitted event goes out after the run's writes, then the answer.
    b.sent.clear();
    backend::Message call;
    call.kind = backend::Kind::Call;
    call.id = 5;
    call.function = L"finish";
    call.values = {Num(2)};
    b.runtime.Take(call);
    int write = -1, emit = -1, reply = -1;
    for (size_t i = 0; i < b.sent.size(); ++i) {
        if (b.sent[i].kind == backend::Kind::Write && write < 0) write = (int)i;
        if (b.sent[i].kind == backend::Kind::Emit && emit < 0) emit = (int)i;
        if (b.sent[i].kind == backend::Kind::Reply && reply < 0) reply = (int)i;
    }
    CHECK(write >= 0 && emit > write && reply > emit);
    const auto emits = b.Of(backend::Kind::Emit);
    CHECK(emits.size() == 1 && emits[0].component == kTasksId && emits[0].function == L"todo.done" && emits[0].values.size() == 1 &&
          emits[0].values[0].table()->Field(L"title").string() == L"Milk");
    // An event with no value; one on a channel it does not declare; listening on one it does not.
    b.sent.clear();
    call.function = L"nothing";
    b.runtime.Take(call);
    CHECK(b.Of(backend::Kind::Emit).size() == 1 && b.Of(backend::Kind::Emit)[0].values[0].nil());
    b.sent.clear();
    call.function = L"undeclared";
    b.runtime.Take(call);
    CHECK(b.Of(backend::Kind::Emit).empty() && b.Logged(L"does not emit on the channel todo"));
    call.function = L"listen_undeclared";
    b.runtime.Take(call);
    CHECK(b.Logged(L"does not listen on the channel other"));
    // A push and an event cross the wire as they are.
    backend::Message m;
    m.kind = backend::Kind::Push;
    m.component = kTasksId;
    m.function = L"todo";
    m.values = {List({Str(L"x")})};
    m.channels = Channels(Map({{L"todo", Num(1)}}), {L"todo"}, {});
    backend::Message back;
    CHECK(backend::Decode(backend::Encode(m), &back) && back.kind == backend::Kind::Push && back.function == L"todo" &&
          back.channels.table()->Field(L"last").table()->Field(L"todo").number() == 1);
    m.kind = backend::Kind::Emit;
    CHECK(backend::Decode(backend::Encode(m), &back) && back.kind == backend::Kind::Emit);
}

TEST(ABackendStartsWithoutChannels) {
    // A component that declares none: channels is an empty table, and neither on_push nor emit takes
    // any name.
    ChannelBench b;
    CHECK(b.Start(R"(
        Store.empty = next(channels) == nil
        Store.listen = pcall(on_push, "todo", function() end)
        Store.emit = pcall(emit, "todo.done", 1)
    )",
                  Value()));
    CHECK(b.Stored(L"empty").boolean() && !b.Stored(L"listen").boolean() && !b.Stored(L"emit").boolean());
}

// The same through backend.exe in its sandbox: the manager tells the backend its channels as it
// starts it, hands it pushes, and passes on what it emits.
TEST(ASandboxedBackendTakesPushesAndEmits) {
    wchar_t temp[MAX_PATH], longer[MAX_PATH];
    GetTempPathW(MAX_PATH, temp);
    const DWORD n = GetLongPathNameW(temp, longer, ARRAYSIZE(longer));
    const std::wstring dir = std::wstring(n ? longer : temp) + L"animelogon-push-host-" + std::to_wstring(GetCurrentProcessId());
    CreateDirectoryW(dir.c_str(), nullptr);
    struct Leave {
        std::wstring dir;
        ~Leave() { secure::RemoveTree(dir); }
    } leave{dir};
    const std::string alc = ToUtf8(kTasks).replace(ToUtf8(kTasks).find("function Service.finish"), 0,
                                                    "Store.last = channels.todo and #channels.todo or 0\n"
                                                    "on_push('todo', function(v) Store.pushed = #v end)\n");
    HANDLE h = CreateFileW((dir + L"\\component.alc").c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    DWORD wrote = 0;
    CHECK(h != INVALID_HANDLE_VALUE && WriteFile(h, alc.data(), (DWORD)alc.size(), &wrote, nullptr));
    CloseHandle(h);
    std::vector<backend::Message> got;
    backend::Manager::Options o;
    o.locked = true;
    o.user = L"alt";
    o.trusted = false;
    o.linger = 0.3;
    backend::Manager m(o, [&](const backend::Message &x) { got.push_back(x); });
    backend::Run run;
    run.component = kTasksId;
    run.directory = dir;
    run.store = Map({{L"tasks", List({Task(L"Milk")})}});
    run.instances = {{kTasksId, L"i1", L"t1", L"d1", {}, {}}};
    run.channels = Map({{L"todo", List({Task(L"a"), Task(L"b"), Task(L"c")})}});
    m.Cover({run});
    for (const backend::Message &x : got)
        if (x.kind == backend::Kind::Log && (x.text.find(L"starting backend.exe") != std::wstring::npos ||
                                             x.text.find(L"isolated renderer could not start") != std::wstring::npos ||
                                             x.text.find(L"creating the") != std::wstring::npos)) {
            std::printf("  skipped: the backend's sandbox cannot start here (%ls)\n", x.text.c_str());
            return;
        }
    auto pump = [&](const std::function<bool()> &until, double seconds) {
        const ULONGLONG end = GetTickCount64() + (ULONGLONG)(seconds * 1000);
        while (GetTickCount64() < end) {
            m.Tick();
            if (until()) return true;
            Sleep(10);
        }
        return false;
    };
    auto wrote_ = [&](const wchar_t *key, double value) {
        for (const backend::Message &x : got)
            if (x.kind == backend::Kind::Write)
                for (const backend::Change &c : x.changes)
                    if (c.key == key && c.value.type() == Value::Type::Number && c.value.number() == value) return true;
        return false;
    };
    CHECK(pump([&] { return wrote_(L"last", 3); }, 20));
    m.Push(kTasksId, L"todo", List({Task(L"x"), Task(L"y")}));
    CHECK(pump([&] { return wrote_(L"pushed", 2); }, 10));
    m.Call(1, kTasksId, L"finish", {Num(1)}, L"i1");
    CHECK(pump([&] {
        for (const backend::Message &x : got)
            if (x.kind == backend::Kind::Reply && x.id == 1) return true;
        return false;
    }, 10));
    bool emitted = false;
    for (const backend::Message &x : got)
        emitted = emitted || (x.kind == backend::Kind::Emit && x.component == kTasksId && x.function == L"todo.done" && !x.values.empty() &&
                              x.values[0].table() && x.values[0].table()->Field(L"title").string() == L"Milk");
    CHECK(emitted);
    m.StopAll();
    pump([&] { return !m.Any(); }, 10);
}
