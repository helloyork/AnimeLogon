// Format 2 components' frontend scripts: what reading the script finds (luascan), what the markup
// takes from it (variables, handlers, sliders), the messages between the lock screen and the script's
// sandbox, the script's API run in this process, the backend's signals, and frontend.exe in its
// sandbox on this machine with the screen's side around it.
#include "check.h"

#include <windows.h>

#include <algorithm>
#include <memory>
#include <string>
#include <vector>

#include "animelogon/alc.h"
#include "animelogon/alcrender.h"
#include "animelogon/backendruntime.h"
#include "animelogon/backendwire.h"
#include "animelogon/capabilities.h"
#include "animelogon/componentdata.h"
#include "animelogon/fronthost.h"
#include "animelogon/frontruntime.h"
#include "animelogon/frontwire.h"
#include "animelogon/luascan.h"
#include "animelogon/paths.h"
#include "animelogon/text.h"

using namespace animelogon;

namespace {

const std::wstring kMeta = L"<meta format=\"2\" name=\"Front\" author=\"t\" pages=\"3\"/>\n";

// A store block as the screen sends it to a script: no Feed modules, everything in Store.
expr::Value ForScript(const expr::Value &store) {
    auto t = std::make_shared<expr::Table>();
    t->fields[L"Feed"] = expr::Value::Of(std::make_shared<expr::Table>());
    t->fields[L"Store"] = store.table() ? store : expr::Value::Of(std::make_shared<expr::Table>());
    return expr::Value::Of(t);
}

std::shared_ptr<alc::Component> Parse(const std::wstring &text, std::wstring *error = nullptr) {
    auto c = std::make_shared<alc::Component>();
    std::wstring why;
    if (!alc::Parse(ToUtf8(text), c.get(), &why)) {
        if (error) *error = why;
        return nullptr;
    }
    return c;
}

bool Refused(const std::wstring &text, const wchar_t *expected) {
    std::wstring why;
    if (Parse(text, &why)) return false;
    if (why.find(expected) != std::wstring::npos) return true;
    std::printf("  refused, but for: %ls\n", why.c_str());
    return false;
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

// One placement's script driven by hand: what it sends, and a clock the test moves.
struct Bench {
    std::vector<front::Message> sent;
    double now = 100.0;
    front::Runtime runtime{7, [this](const front::Message &m) { sent.push_back(m); }, [this] { return now; }};

    std::string alc;  // the component.alc the script's Start carries, if any
    bool Start(const std::string &source, std::vector<std::wstring> watch, expr::Value store = {}, expr::Value kept = {},
               expr::Value settings = {}, bool ready = false) {
        front::Message m;
        m.kind = front::Kind::Start;
        m.component = L"c1";
        m.source = source;
        m.line = 1;
        m.store = ForScript(store);
        m.alc = alc;
        m.instructions = 2'000'000;
        m.memory = 16ull * 1024 * 1024;
        m.locked = true;
        m.user = L"alt";
        m.ready = ready;
        front::PlacementScript p;
        p.instance = 7;
        p.watch = std::move(watch);
        p.settings = settings;
        p.kept = kept;
        return runtime.Start(m, p);
    }
    void Send(front::Kind kind, const wchar_t *text = L"", std::vector<expr::Value> values = {}) {
        front::Message m;
        m.kind = kind;
        m.instance = 7;
        m.text = text;
        m.values = std::move(values);
        runtime.Take(m);
        runtime.Advance();
    }
    std::vector<front::Message> Of(front::Kind kind) const {
        std::vector<front::Message> out;
        for (const front::Message &m : sent)
            if (m.kind == kind) out.push_back(m);
        return out;
    }
    bool Logged(const std::wstring &words) const {
        for (const front::Message &m : sent)
            if (m.kind == front::Kind::Log && m.text.find(words) != std::wstring::npos) return true;
        return false;
    }
    // A watched global as last sent.
    expr::Value Shown(const wchar_t *name) const {
        const auto it = runtime.Shown().find(name);
        return it == runtime.Shown().end() ? expr::Value() : it->second;
    }
};

std::wstring Scratch(const wchar_t *name) {
    wchar_t temp[MAX_PATH], longer[MAX_PATH];
    GetTempPathW(MAX_PATH, temp);
    const DWORD n = GetLongPathNameW(temp, longer, ARRAYSIZE(longer));
    std::wstring dir = std::wstring(n ? longer : temp) + L"animelogon-frontend-" + name + L"-" + std::to_wstring(GetCurrentProcessId());
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir;
}

void WriteText(const std::wstring &path, const std::string &text) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    DWORD wrote = 0;
    WriteFile(h, text.data(), (DWORD)text.size(), &wrote, nullptr);
    CloseHandle(h);
}

void RemoveTree(const std::wstring &dir) {
    WIN32_FIND_DATAW f{};
    HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &f);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            const std::wstring name = f.cFileName;
            if (name == L"." || name == L"..") continue;
            const std::wstring path = dir + L"\\" + name;
            if (f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) RemoveTree(path);
            else DeleteFileW(path.c_str());
        } while (FindNextFileW(h, &f));
        FindClose(h);
    }
    RemoveDirectoryW(dir.c_str());
}

bool SandboxMissing(const std::wstring &why) {
    for (const wchar_t *part : {L"creating the", L"restricting the", L"setting the", L"starting frontend.exe", L"selecting the private",
                                L"isolated renderer could not start"})
        if (why.find(part) != std::wstring::npos) return true;
    return false;
}

}  // namespace

// --- reading the script ---------------------------------------------------------------------------

TEST(FrontendScriptReadingFindsWhatItSaysInSoManyWords) {
    const std::wstring s = L"page = 1\n"
                           L"local open, shut = false, true\n"
                           L"local function helper() end\n"
                           L"function next() page = page % 3 + 1 end\n"
                           L"-- act(\"theme.next\") in a comment is not a call\n"
                           L"--[[ act(\"wake\") nor in a long one ]]\n"
                           L"local t = { time = 5, label = 'act(\"wake\")' }\n"
                           L"for i = 1, 3 do x = i end\n"
                           L"if a then counter = 2 end\n"
                           L"obj.field = 3\n"
                           L"act(\"component.page.next\")\n"
                           L"act \"system.volume.set\"\n"
                           L"act(\"media.seek\", -10)\n"
                           L"on_key(\"space\", function() end)\n"
                           L"local b = data.battery.percent + data['media'] .. [[multi\nline]]\n";
    const std::set<std::wstring> globals = luascan::Globals(s);
    CHECK(globals.count(L"page") && globals.count(L"next") && globals.count(L"x") && globals.count(L"counter"));
    CHECK(!globals.count(L"open") && !globals.count(L"helper") && !globals.count(L"time") && !globals.count(L"label") && !globals.count(L"i") &&
          !globals.count(L"field") && !globals.count(L"t"));
    const std::set<std::wstring> locals = luascan::Locals(s);
    CHECK(locals.count(L"open") && locals.count(L"shut") && locals.count(L"helper") && locals.count(L"t") && locals.count(L"b"));
    CHECK((luascan::LiteralCalls(s, L"act") == std::vector<std::wstring>{L"component.page.next", L"system.volume.set", L"media.seek"}));
    CHECK((luascan::LiteralCalls(s, L"on_key") == std::vector<std::wstring>{L"space"}));
    bool whole = false;
    const std::set<std::wstring> parts = luascan::FieldsOf(s, L"data", &whole);
    CHECK(parts == std::set<std::wstring>{L"battery"} && whole);  // data['media'] reads it some other way
    CHECK(luascan::FieldsOf(L"local x = data.media.title", L"data", &whole) == std::set<std::wstring>{L"media"} && !whole);
}

// --- what the component is to the rest ------------------------------------------------------------

TEST(FrontendComponentNamesItsVariablesActionsAndKeys) {
    const auto c = Parse(kMeta + L"<actions allow=\"system.volume.set wake  component.page.set\"/>\n"
                                 L"<script lang=\"lua\">\n"
                                 L"page = 1\nlevel = 0.5\n"
                                 L"function turn(n) page = n end\n"
                                 L"function quiet() act(\"system.volume.set\", 10) act(\"wake\") act(\"component.page.set:2\") end\n"
                                 L"on_key(\"space\", function() page = 2 end)\non_key(\"f5\", function() end)\n"
                                 L"local b = Battery\n"
                                 L"</script>\n"
                                 L"<panel><line><button on:press={turn(2)}><text>{page}</text></button><slider bind:value={level}/>"
                                 L"{#each items as it}<text>{it}</text>{/each}</line></panel>");
    CHECK(c != nullptr);
    if (!c) return;
    CHECK((std::set<std::wstring>(c->variables.begin(), c->variables.end()) == std::set<std::wstring>{L"page", L"items", L"level"}));
    CHECK((c->scriptActions == std::vector<std::wstring>{L"system.volume.set", L"wake", L"component.page.set"}));
    CHECK((c->scriptKeys == std::vector<std::wstring>{L"space", L"f5"}));
    CHECK(alc::ScriptMayAct(*c, L"system.volume.set:40") && alc::ScriptMayAct(*c, L"wake") && alc::ScriptMayAct(*c, L"component.page.set:3"));
    CHECK(!alc::ScriptMayAct(*c, L"system.volume.set:400") && !alc::ScriptMayAct(*c, L"theme.next") && !alc::ScriptMayAct(*c, L"display.off"));
    CHECK((alc::ScriptData(*c) == std::vector<std::wstring>{L"Battery"}));
    std::wstring name;
    double value = 0;
    CHECK(alc::ScriptBind(L"level.set:25", {}, &name, &value) && name == L"level" && value == 0.25);
    CHECK(alc::ScriptBind(L"level.step:-10", Num(0.05), &name, &value) && value == 0.0);
    CHECK(alc::ScriptBind(L"level.step:+2", Num(0.5), &name, &value) && std::abs(value - 0.52) < 1e-9);
    CHECK(!alc::ScriptBind(L"system.volume.set:25", {}, &name, &value) && !alc::ScriptBind(L"level.set:101", {}, &name, &value) &&
          !alc::ScriptBind(L"level.step:0", {}, &name, &value) && !alc::ScriptBind(L"level.set:07", {}, &name, &value));
    // Its capabilities: the frontend itself, the volume its act() sets, the keys its on_key() takes.
    std::vector<std::string> ids;
    std::vector<std::wstring> keys;
    for (const alc::Capability &cap : alc::CapabilitiesOf(*c)) {
        ids.push_back(cap.id);
        if (cap.id == "keys") keys = cap.details;
    }
    CHECK((ids == std::vector<std::string>{"volume", "keys", "frontend"}));
    CHECK((keys == std::vector<std::wstring>{L"space", L"f5"}));
    CHECK(alc::ReadsOf(*c).system && alc::ReadsOf(*c).script);

    // What a frontend script may not say, refused as the component is read.
    const std::wstring tail = L"</script><panel><text>x</text></panel>";
    // Names that are not reserved are the script's; setting a reserved one fails as it runs.
    CHECK(Parse(kMeta + L"<script lang=\"lua\">\nstore = {}\nfunction time() end\n" + tail) != nullptr);
    CHECK(Parse(kMeta + L"<script lang=\"lua\">\nlocal time = 1\nlocal t = { media = 2 }\n" + tail) != nullptr);
    // What its act() may ask for is what <actions> allows, whatever the script writes or computes.
    const auto unlisted = Parse(kMeta + L"<script lang=\"lua\">\nact(\"launch.notepad\")\nact(\"theme.next\")\n" + tail);
    CHECK(unlisted != nullptr && unlisted->scriptActions.empty());
    if (unlisted) CHECK(!alc::ScriptMayAct(*unlisted, L"theme.next"));
    const std::wstring script = L"<script lang=\"lua\">\nlocal a = 'media' .. '.seek'\nfunction go() act(a, -10) end\n" + tail;
    const auto computed = Parse(kMeta + L"<actions allow=\"media.seek theme.next\"/>" + script);
    CHECK(computed != nullptr);
    if (computed) {
        CHECK(alc::ScriptMayAct(*computed, L"media.seek:-10") && alc::ScriptMayAct(*computed, L"theme.next"));
        CHECK(!alc::ScriptMayAct(*computed, L"theme.previous") && !alc::ScriptMayAct(*computed, L"media.seek:0"));
        bool media = false;
        for (const alc::Capability &cap : alc::CapabilitiesOf(*computed)) media = media || cap.id == "media_control";
        CHECK(media);
    }
    CHECK(Refused(kMeta + L"<actions allow=\"launch.notepad\"/>" + script, L"not an action a <button> may name"));
    CHECK(Refused(kMeta + L"<actions allow=\"system.volume.set:40\"/>" + script, L"names system.volume.set without its number"));
    CHECK(Refused(kMeta + L"<actions allow=\"wake wake\"/>" + script, L"names wake twice"));
    CHECK(Refused(kMeta + L"<actions allow=\" \"/>" + script, L"at least one action"));
    CHECK(Refused(kMeta + L"<actions allow=\"{x}\"/>" + script, L"written out, not computed"));
    CHECK(Refused(kMeta + L"<actions allow={x}/>" + script, L"is written out, not computed"));
    CHECK(Refused(kMeta + L"<actions allow=\"wake\" deny=\"theme.next\"/>" + script, L"has no attribute deny"));
    CHECK(Refused(kMeta + L"<actions allow=\"wake\"/><actions allow=\"theme.next\"/>" + script, L"written twice"));
    CHECK(Refused(kMeta + L"<actions allow=\"wake\"/><panel><text>x</text></panel>", L"it needs <script lang=\"lua\">"));
    CHECK(Refused(kMeta + L"<panel><actions allow=\"wake\"/><text>x</text></panel>", L"belongs at the top of the file"));
    CHECK(Refused(kMeta + L"<script lang=\"lua\">\non_key(\"esc\", print)\n" + tail, L"always wakes the screen"));
    CHECK(Refused(kMeta + L"<script lang=\"lua\">\non_key(\"volumeup\", print)\n" + tail, L"does not name a key"));
    // A slider on a name alone needs a frontend script to own it.
    CHECK(Refused(kMeta + L"<panel><line><slider bind:value={level}/></line></panel>", L"unknown name level"));
    CHECK(Refused(kMeta + L"<script lang=\"lua\">x = 1</script><panel><line><slider bind:value={a.b}/></line></panel>", L"a <slider> sets"));
}

TEST(FrontendVariablesHandlersAndSlidersReachTheMarkup) {
    const auto c = Parse(kMeta + L"<script lang=\"lua\">page = 1 level = 0.5 function turn(n) page = n end</script>\n"
                                 L"<panel><line><button on:press={turn(page + 1)}><text>page {page}</text></button>"
                                 L"<slider bind:value={level}/></line></panel>");
    CHECK(c != nullptr);
    if (!c) return;
    alc::Instance instance(c, {});
    alc::Moment m;
    GetLocalTime(&m.local);
    const expr::Value vars = Record({{L"page", Num(2)}, {L"level", Num(0.75)}});
    m.script = &vars;
    const skin::Resolved r = instance.Render(m);
    CHECK(r.panels.size() == 1 && !r.panels[0].lines.empty() && r.panels[0].lines[0].texts[0].value == L"page 2");
    CHECK(r.buttons.size() == 2);
    if (r.buttons.size() == 2) {
        CHECK(r.buttons[0].callPress.script && r.buttons[0].callPress.function == L"turn" && r.buttons[0].callPress.args.size() == 1 &&
              r.buttons[0].callPress.args[0].number() == 3);
        CHECK(r.buttons[1].binds == L"level");
    }
    // Without its script's word yet, the variables read nil.
    alc::Moment bare;
    GetLocalTime(&bare.local);
    const skin::Resolved r2 = instance.Render(bare);
    CHECK(!r2.panels.empty() && r2.panels[0].lines[0].texts[0].value == L"page ");
    // What a frontend script reads as data.
    data::Snapshot snapshot;
    snapshot.battery.state = data::BatteryState::Discharging;
    snapshot.battery.percent = 42;
    alc::Moment dm;
    dm.data = &snapshot;
    const expr::Value d = alc::DataOf(dm, {L"Battery"});
    CHECK(d.table() && d.table()->fields.size() == 1 && d.table()->Field(L"Battery").table() &&
          d.table()->Field(L"Battery").table()->Field(L"percent").number() == 42);
}

// --- the messages -----------------------------------------------------------------------------------

TEST(FrontendMessagesReadBackExactly) {
    front::Message m;
    m.kind = front::Kind::Start;
    m.instance = 3;
    m.component = L"0123456789abcdef";
    m.name = L"日历";
    m.source = "page = 1";
    m.line = 12;
    m.modules = {{"util", "return {}"}};
    m.memory = 1 << 20;
    m.instructions = 5000;
    m.placements = {front::PlacementScript{3, {L"page", L"items"}, Record({{L"rows", Num(4)}}), Record({{L"page", Num(2)}})}};
    m.store = Record({{L"tasks", List({Str(L"a"), Str(L"b")})}});
    m.data = Record({{L"battery", Record({{L"percent", Num(50)}})}});
    m.locked = true;
    m.user = L"alt";
    m.ready = true;
    m.text = L"words";
    m.token = 9;
    m.ok = true;
    m.values = {Num(1), Str(L"x"), expr::Value()};
    m.changes = {{L"page", false, Num(2)}, {L"gone", true, {}}};
    m.names = {L"space", L"1"};
    front::Message back;
    std::wstring why;
    CHECK(front::Decode(front::Encode(m), &back, &why));
    CHECK(back.kind == m.kind && back.instance == 3 && back.component == m.component && back.name == m.name && back.source == m.source &&
          back.line == 12 && back.modules == m.modules && back.memory == m.memory && back.instructions == 5000 && back.locked && back.user == L"alt" &&
          back.ready && back.text == L"words" && back.token == 9 && back.ok && back.values.size() == 3 && back.changes.size() == 2 &&
          back.changes[1].remove && back.names == m.names && back.placements.size() == 1 && back.placements[0].watch == m.placements[0].watch &&
          expr::Equal(back.store, m.store) && expr::Equal(back.data, m.data) && expr::Equal(back.placements[0].kept, m.placements[0].kept));
    // Anything else is refused: a byte more, a kind that is not one, a name that is not a Lua name.
    std::string bytes = front::Encode(m);
    CHECK(!front::Decode(bytes + "x", &back));
    bytes[0] = (char)99;
    CHECK(!front::Decode(bytes, &back));
    front::Message bad;
    bad.kind = front::Kind::Vars;
    bad.changes = {{L"not a name", false, Num(1)}};
    CHECK(!front::Decode(front::Encode(bad), &back, &why));
    // Values nested deeper than the screen reads.
    expr::Value deep = Num(1);
    for (int i = 0; i < front::kMaxValueDepth + 2; ++i) deep = List({deep});
    bad.changes = {{L"x", false, deep}};
    CHECK(!front::Decode(front::Encode(bad), &back, &why) && why.find(L"deep") != std::wstring::npos);
    CHECK(front::FromHost(front::Kind::Vars) && front::FromHost(front::Kind::Act) && !front::FromHost(front::Kind::Start) &&
          !front::FromHost(front::Kind::Event));
}

// --- the script's API -------------------------------------------------------------------------------

TEST(FrontendScriptsShowTheirVariablesAfterEachRun) {
    Bench b;
    CHECK(b.Start("page = 1\nhidden = 'not read'\nbad = function() end\n"
                  "function turn(n) page = n end\n",
                  {L"page", L"bad", L"items"}));
    CHECK(b.Shown(L"page").number() == 1 && b.Shown(L"items").nil());
    CHECK(b.Logged(L"bad cannot be shown"));
    for (const front::Message &m : b.Of(front::Kind::Vars))
        for (const front::Change &c : m.changes) CHECK(c.name != L"hidden");
    const size_t before = b.Of(front::Kind::Vars).size();
    b.Send(front::Kind::Event, L"turn", {Num(3)});
    CHECK(b.Shown(L"page").number() == 3 && b.Of(front::Kind::Vars).size() == before + 1);
    // Nothing changed: nothing sent.
    b.Send(front::Kind::Event, L"turn", {Num(3)});
    CHECK(b.Of(front::Kind::Vars).size() == before + 1);
    b.Send(front::Kind::Event, L"nosuch");
    CHECK(b.Logged(L"the markup calls nosuch, which is not a function"));
    // A slider on a variable sets it.
    b.Send(front::Kind::Bind, L"page", {Num(0.4)});
    CHECK(b.Shown(L"page").number() == 0.4);
    b.Send(front::Kind::Bind, L"hidden", {Num(0.4)});
    CHECK(b.Shown(L"hidden").nil());
}

TEST(FrontendVariablesAreReadByNameCheckedAndKept) {
    Bench b;
    b.alc = ToUtf8(kMeta + L"<var><number id=\"page\" default=\"1\" min=\"1\"/><toggle id=\"open\" default=\"false\"/>"
                           L"<text id=\"label\" max=\"5\"/></var>\n<script lang=\"lua\">\n</script>\n<panel><text>{page}</text></panel>");
    CHECK(b.Start("function turn() page = page + 1 end\n"
                  "bad = pcall(function() page = 'two' end)\nlow = pcall(function() page = 0 end)\n"
                  "long = pcall(function() label = 'too long' end)\nstarted = open\nnone = label == nil\n",
                  {L"page", L"bad", L"low", L"long", L"started", L"none"}, {},
                  Record({{L"page", Num(3)}, {L"open", Str(L"not a toggle")}})));
    // Kept last time: it starts there, and the screen already has it. What was kept that its entry
    // does not take starts at the entry's default; a write its entry does not take fails.
    CHECK(b.Shown(L"page").number() == 3);
    CHECK(!b.Shown(L"bad").boolean() && !b.Shown(L"low").boolean() && !b.Shown(L"long").boolean());
    CHECK(b.Shown(L"started").type() == expr::Value::Type::Boolean && !b.Shown(L"started").boolean() && b.Shown(L"none").boolean());
    const std::vector<front::Message> first = b.Of(front::Kind::Keep);
    CHECK(first.size() == 1 && first[0].changes.size() == 1 && first[0].changes[0].name == L"open");
    b.Send(front::Kind::Event, L"turn");
    const std::vector<front::Message> keeps = b.Of(front::Kind::Keep);
    CHECK(!keeps.empty() && keeps.back().changes.size() == 1 && keeps.back().changes[0].name == L"page" &&
          keeps.back().changes[0].value.number() == 4);
    // A variable is the script's alone: <var> needs a frontend script, names no reserved name, and
    // holds at most kMaxVars.
    std::wstring many;
    for (size_t i = 0; i <= alc::kMaxVars; ++i) many += L"<number id=\"v" + std::to_wstring(i) + L"\"/>";
    const std::wstring script = L"<script lang=\"lua\">\n</script><panel><text>x</text></panel>";
    CHECK(Refused(kMeta + L"<var>" + many + L"</var>" + script, L"declares at most 16 keys"));
    CHECK(Refused(kMeta + L"<var><number id=\"page\"/></var><panel><text>x</text></panel>", L"needs <script lang=\"lua\">"));
    CHECK(Refused(kMeta + L"<var><number id=\"every\"/></var>" + script, L"every is a reserved name"));
}

TEST(FrontendScriptsReadTheirDataAndWriteTheStore) {
    Bench b;
    CHECK(b.Start("n = #Store.tasks\nfirst = Store.tasks[1].title\ncount = 0\n"
                  "for k, v in pairs(Store) do count = count + 1 end\n"
                  "rows = Settings.rows\nwho = Session.state .. '/' .. Session.user\n"
                  "ok, err = pcall(function() Store.tasks = {} end)\n"
                  "ok2 = pcall(function() Settings.rows = 1 end)\n"
                  "changes = 0\nonChange(function(what) changes = changes + 1 last = what n = #Store.tasks end)\n"
                  "percent = Battery and Battery.percent\n",
                  {L"n", L"first", L"count", L"rows", L"who", L"ok", L"err", L"ok2", L"changes", L"last", L"percent"},
                  Record({{L"tasks", List({Record({{L"title", Str(L"milk")}})})}}), {}, Record({{L"rows", Num(4)}})));
    CHECK(b.Shown(L"n").number() == 1 && b.Shown(L"first").string() == L"milk" && b.Shown(L"count").number() == 1);
    CHECK(b.Shown(L"rows").number() == 4 && b.Shown(L"who").string() == L"locked/alt");
    // The Store is the script's to write, and goes to the overlay; Settings is the person's.
    CHECK(b.Shown(L"ok").type() == expr::Value::Type::Boolean && b.Shown(L"ok").boolean() && !b.Shown(L"ok2").boolean());
    const std::vector<front::Message> wrote = b.Of(front::Kind::Write);
    CHECK(wrote.size() == 1 && wrote[0].changes.size() == 1 && wrote[0].changes[0].name == L"tasks");
    front::Message store;
    store.kind = front::Kind::Store;
    store.store = ForScript(Record({{L"tasks", List({Num(1), Num(2), Num(3)})}}));
    b.runtime.Take(store);
    CHECK(b.Shown(L"changes").number() == 1 && b.Shown(L"last").string() == L"Store" && b.Shown(L"n").number() == 3);
    front::Message d;
    d.kind = front::Kind::Data;
    d.data = Record({{L"Battery", Record({{L"percent", Num(61)}})}});
    b.runtime.Take(d);
    CHECK(b.Shown(L"last").string() == L"Battery");
    // A reserved name is AnimeLogon's: setting it fails, to nil too, and every other name stays the
    // script's, whatever its case.
    Bench reserved;
    CHECK(reserved.Start("a = pcall(function() Store = 1 end)\nb = pcall(function() every = nil end)\n"
                         "c = pcall(function() Vector = {} end)\nkind = type(Store)\n",
                         {L"a", L"b", L"c", L"kind"}));
    CHECK(!reserved.Shown(L"a").boolean() && !reserved.Shown(L"b").boolean() && reserved.Shown(L"c").boolean() &&
          reserved.Shown(L"kind").string() == L"table");
}

TEST(FrontendScriptsAskForActionsAndTakeKeys) {
    Bench b;
    CHECK(b.Start("act('component.page.next')\nact('system.volume.set', 40)\nact('system.volume.step', 5)\n"
                  "act('media.seek', -10)\npressed = nil\n"
                  "on_key('space', function(k) pressed = k end)\n"
                  "bad = pcall(on_key, 'esc', print)\n",
                  {L"pressed", L"bad"}));
    std::vector<std::wstring> acts;
    for (const front::Message &m : b.Of(front::Kind::Act)) acts.push_back(m.text);
    CHECK((acts == std::vector<std::wstring>{L"component.page.next", L"system.volume.set:40", L"system.volume.step:+5", L"media.seek:-10"}));
    CHECK(b.Of(front::Kind::Keys).size() == 1 && b.Of(front::Kind::Keys)[0].names == std::vector<std::wstring>{L"space"});
    CHECK(!b.Shown(L"bad").boolean());
    b.Send(front::Kind::Key, L"space");
    CHECK(b.Shown(L"pressed").string() == L"space");
    Bench flood;
    CHECK(!flood.Start("for i = 1, 100 do act('wake') end", {}));
    CHECK(flood.Of(front::Kind::Act).size() == front::kMaxActsPerRun);
}

TEST(FrontendScriptsCallTheBackendAndWait) {
    Bench b;
    CHECK(b.Start("result = nil\nwhy = nil\n"
                  "function go(n) local r, e = Service.add(n, { k = 1 }) result = r why = e end\n"
                  "ready = Service.ready\n"
                  "outside = pcall(function() return coroutine.wrap(function() return Service.add(1) end)() end)\n",
                  {L"result", L"why", L"ready", L"outside"}, {}, {}, {}, true));
    CHECK(b.Shown(L"ready").boolean() && !b.Shown(L"outside").boolean());
    b.Send(front::Kind::Event, L"go", {Num(2)});
    const std::vector<front::Message> calls = b.Of(front::Kind::Call);
    CHECK(calls.size() == 1 && calls[0].text == L"add" && calls[0].values.size() == 2 && calls[0].values[0].number() == 2);
    if (calls.empty()) return;
    // It waits; the answer comes back as what it returns.
    CHECK(b.Shown(L"result").nil());
    front::Message reply;
    reply.kind = front::Kind::Reply;
    reply.instance = 7;
    reply.token = calls[0].token;
    reply.ok = true;
    reply.values = {Num(5)};
    b.runtime.Take(reply);
    b.runtime.Advance();
    CHECK(b.Shown(L"result").number() == 5 && b.Shown(L"why").nil());
    b.Send(front::Kind::Event, L"go", {Num(3)});
    reply.token = b.Of(front::Kind::Call).back().token;
    reply.ok = false;
    reply.values = {};
    reply.text = L"unavailable";
    b.runtime.Take(reply);
    b.runtime.Advance();
    CHECK(b.Shown(L"result").nil() && b.Shown(L"why").string() == L"unavailable");
}

TEST(FrontendScriptsHearSignalsSessionsAndTime) {
    Bench b;
    CHECK(b.Start("got = nil\nwho = nil\nticks = 0\n"
                  "on_signal('ping', function(v) got = v end)\n"
                  "onChange(function(what) if what == 'Session' then who = Session.state end end)\n"
                  "every(1, function() ticks = ticks + 1 end)\n",
                  {L"got", L"who", L"ticks"}));
    b.Send(front::Kind::Signal, L"ping", {Record({{L"n", Num(4)}})});
    CHECK(b.Shown(L"got").table() && b.Shown(L"got").table()->Field(L"n").number() == 4);
    b.Send(front::Kind::Signal, L"other", {Num(1)});
    CHECK(b.Shown(L"got").table());
    front::Message s;
    s.kind = front::Kind::Session;
    s.locked = false;
    b.runtime.Take(s);
    CHECK(b.Shown(L"who").string() == L"startup");
    b.now += 1.0;
    b.runtime.Advance();
    b.now += 1.0;
    b.runtime.Advance();
    CHECK(b.Shown(L"ticks").number() == 2);
}

TEST(FrontendScriptsStopAtTheirBudget) {
    Bench b;
    CHECK(b.Start("function spin() while true do end end\nx = 1\n", {L"x"}));
    b.Send(front::Kind::Event, L"spin");
    CHECK(!b.Of(front::Kind::Timeout).empty());
    Bench broken;
    CHECK(!broken.Start("error('boom')", {}));
    CHECK(!broken.Of(front::Kind::Failed).empty() && broken.Of(front::Kind::Failed)[0].text.find(L"boom") != std::wstring::npos);
}

// --- the backend's signals ---------------------------------------------------------------------------

TEST(BackendSignalsGoToItsFrontendScripts) {
    std::vector<backend::Message> sent;
    double now = 100;
    backend::Runtime runtime([&](const backend::Message &m) { sent.push_back(m); }, [&] { return now; });
    backend::Message start;
    start.kind = backend::Kind::Start;
    start.component = L"c1";
    start.source = "signal('hello', { n = 1 }, Instances[1])\nsignal('all', 2)\nsignal('byid', 3, 'i2')\n"
                   "for i = 1, 30 do signal('flood', i) end\n"
                   "bad = pcall(signal, 'not a name', 1)\n";
    start.instructions = 2'000'000;
    start.memory = 32ull * 1024 * 1024;
    start.instances = {{L"c1", L"i1", L"t1", L"d1", {}, {}}};
    CHECK(runtime.Start(start));
    std::vector<backend::Message> signals;
    for (const backend::Message &m : sent)
        if (m.kind == backend::Kind::Signal) signals.push_back(m);
    CHECK(signals.size() == (size_t)backend::kMaxSignalsPerSecond);
    if (signals.size() >= 3) {
        CHECK(signals[0].function == L"hello" && signals[0].caller == L"i1" && signals[0].text == L"t1" && signals[0].values.size() == 1 &&
              signals[0].values[0].table());
        CHECK(signals[1].function == L"all" && signals[1].caller.empty() && signals[1].values[0].number() == 2);
        CHECK(signals[2].caller == L"i2");
    }
    backend::Message back;
    CHECK(backend::Decode(backend::Encode(signals[0]), &back) && back.kind == backend::Kind::Signal && back.function == L"hello");
}

// --- frontend.exe in its sandbox ---------------------------------------------------------------------

TEST(FrontendRefusesToRunOutsideItsSandbox) {
    const std::wstring exe = paths::ModuleDir() + L"frontend.exe";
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

TEST(FrontendRunsSandboxedForTheScreen) {
    const std::wstring dir = Scratch(L"screen");
    CreateDirectoryW((dir + L"\\lib").c_str(), nullptr);
    WriteText(dir + L"\\lib\\pages.lua", "return { after = function(p, n) return p % n + 1 end }");
    const std::string alc = ToUtf8(kMeta + L"<settings><number id=\"rows\" label=\"Rows\" default=\"6\" min=\"1\" max=\"20\"/></settings>\n"
                                           L"<actions allow=\"system.volume.set media.seek\"/>\n"
                                           L"<var><number id=\"page\" default=\"1\"/></var>\n"
                                           L"<script lang=\"lua\">\n"
                                           L"local pages = require 'pages'\n"
                                           L"open = false\nwhy = nil\nrows = Settings.rows\n"
                                           L"function turn() page = pages.after(page, 3) end\n"
                                           L"function ask() local r, e = Service.nothing() why = e end\n"
                                           L"function loud() act('system.volume.set', 50) end\n"
                                           L"function sneaky() local name = 'theme' .. '.next' act(name) end\n"
                                           L"function back() local name = 'media' .. '.seek' act(name, -5) end\n"
                                           L"on_key('space', function() open = not open end)\n"
                                           L"</script>\n"
                                           L"<panel><line><button on:press={turn()}><text>{page} {open} {why} {rows}</text></button></line></panel>");
    WriteText(dir + L"\\component.alc", alc);
    std::wstring why;
    auto c = std::make_shared<alc::Component>();
    CHECK(alc::Parse(alc, c.get(), &why));
    if (!c->frontend) return;
    auto instance = std::make_shared<alc::Instance>(c, std::map<std::wstring, std::wstring>{{L"rows", L"4"}});
    std::vector<std::wstring> lines;
    front::Screen::Options o;
    o.trusted = false;
    o.keepDir = dir;
    o.health = dir + L"\\health.ini";
    o.log = [&](const std::wstring &, const std::wstring &line, bool) { lines.push_back(line); };
    const front::Placement placement{4, L"c1", dir, L"i1", L"t1", instance, {{L"rows", L"4"}}};
    auto pump = [&](front::Screen &screen, const std::function<bool(const front::Out &)> &done, double seconds) {
        const ULONGLONG until = GetTickCount64() + (ULONGLONG)(seconds * 1000);
        front::Out all;
        while (GetTickCount64() < until) {
            front::Out out = screen.Tick();
            all.vars.insert(all.vars.end(), out.vars.begin(), out.vars.end());
            all.acts.insert(all.acts.end(), out.acts.begin(), out.acts.end());
            all.keys = all.keys || out.keys;
            for (auto &call : out.calls) all.calls.push_back(call);
            if (done(all)) return true;
            Sleep(10);
        }
        return false;
    };
    auto var = [](front::Screen &screen, const wchar_t *name) {
        const expr::Value v = screen.Variables(4);
        return v.table() ? v.table()->Field(name) : expr::Value();
    };
    {
        front::Screen screen(o);
        screen.Cover(false, L"", {placement});
        const bool started = pump(screen, [&](const front::Out &out) { return out.keys && var(screen, L"page").number() == 1; }, 20);
        for (const std::wstring &line : lines)
            if (SandboxMissing(line)) {
                std::printf("  skipped: the frontend's sandbox cannot start here (%ls)\n", line.c_str());
                RemoveTree(dir);
                return;
            }
        CHECK(started);
        CHECK(var(screen, L"rows").number() == 4);
        CHECK((screen.Keys(4) == std::vector<std::pair<unsigned, std::wstring>>{{0x20, L"space"}}));
        screen.Event(4, L"turn", {});
        CHECK(pump(screen, [&](const front::Out &) { return var(screen, L"page").number() == 2; }, 10));
        screen.Key(4, L"space");
        CHECK(pump(screen, [&](const front::Out &) { return var(screen, L"open").type() == expr::Value::Type::Boolean && var(screen, L"open").boolean(); },
                   10));
        // No backend: its call is answered at once.
        screen.Event(4, L"ask", {});
        CHECK(pump(screen, [&](const front::Out &) { return var(screen, L"why").type() == expr::Value::Type::String; }, 10));
        CHECK(var(screen, L"why").string() == L"unavailable");
        // An action <actions> allows is carried out, a name the script computes too; any other is not.
        screen.Event(4, L"loud", {});
        CHECK(pump(screen, [&](const front::Out &out) { return !out.acts.empty(); }, 10));
        screen.Event(4, L"back", {});
        CHECK(pump(screen, [&](const front::Out &out) {
            return std::any_of(out.acts.begin(), out.acts.end(), [](const front::Out::Act &a) { return a.action == L"media.seek:-5"; });
        }, 10));
        screen.Event(4, L"sneaky", {});
        front::Out after;
        pump(screen, [&](const front::Out &out) { after = out; return false; }, 1);
        for (const front::Out::Act &a : after.acts) CHECK(a.action != L"theme.next");
        CHECK(std::any_of(lines.begin(), lines.end(), [](const std::wstring &l) {
            return l.find(L"asked for theme.next, which its <actions> does not allow") != std::wstring::npos;
        }));
        screen.End();
    }
    // What it kept is there next time, before its script says anything.
    {
        front::Screen again(o);
        again.Cover(true, L"alt", {placement});
        CHECK(var(again, L"page").number() == 2);
        again.End();
    }
    expr::Value kept;
    std::vector<uint8_t> bytes;
    HANDLE h = CreateFileW((dir + L"\\c1.keep").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    CHECK(h != INVALID_HANDLE_VALUE);
    if (h != INVALID_HANDLE_VALUE) {
        char buffer[65536];
        DWORD got = 0;
        ReadFile(h, buffer, sizeof(buffer), &got, nullptr);
        CloseHandle(h);
        CHECK(componentdata::Deserialize(std::string_view(buffer, got), &kept));
        const expr::Value mine = kept.table() ? kept.table()->Field(L"t1/i1") : expr::Value();
        CHECK(mine.table() && mine.table()->Field(L"page").number() == 2);
    }
    RemoveTree(dir);
}
