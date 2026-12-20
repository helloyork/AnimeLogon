// Format 2 components' frontend scripts: what reading the script finds (luascan), what the markup
// takes from it (variables, handlers, sliders), the messages between the lock screen and the script's
// sandbox, the script's API run in this process, the backend's signals, and frontend.exe in its
// sandbox on this machine with the screen's side around it.
#include "boxes.h"
#include "check.h"

#include <windows.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#include "animelogon/alc.h"
#include "animelogon/alcrender.h"
#include "animelogon/backendhost.h"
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
#include "heldfile.h"

using namespace animelogon;

namespace {

const std::wstring kMeta = L"<meta format=\"2\" name=\"Front\" author=\"t\" pages=\"3\"/>\n";

// A store block as the screen sends it to a script: no Feed modules, everything in Store.
expr::Value ForScript(const expr::Value &store, const expr::Value &fetches = {}, const std::vector<std::wstring> &secrets = {}) {
    auto t = std::make_shared<expr::Table>();
    t->fields[L"Feed"] = expr::Value::Of(std::make_shared<expr::Table>());
    t->fields[L"Store"] = store.table() ? store : expr::Value::Of(std::make_shared<expr::Table>());
    if (fetches.table()) t->fields[L"Fetch"] = fetches;
    if (!secrets.empty()) {
        auto filled = std::make_shared<expr::Table>();
        for (const std::wstring &id : secrets) filled->list.push_back(expr::Value::String(id));
        t->fields[L"Secret"] = expr::Value::Of(filled);
    }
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

    std::string alc;      // the component.alc the script's Start carries, if any
    expr::Value fetches;  // the <fetch>es' entries of the store block, by id
    std::vector<std::wstring> secrets;  // the ids of the secrets filled in
    bool Start(const std::string &source, std::vector<std::wstring> watch, expr::Value store = {}, expr::Value kept = {},
               expr::Value settings = {}, bool ready = false) {
        front::Message m;
        m.kind = front::Kind::Start;
        m.component = L"c1";
        m.source = source;
        m.line = 1;
        m.store = ForScript(store, fetches, secrets);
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
                           L"go(\"component\")\n"
                           L"go \"system\"\n"
                           L"go(\"media\", -10)\n"
                           L"hold(\"space\", function() end)\n"
                           L"local b = data.battery.percent + data['media'] .. [[multi\nline]]\n";
    const std::set<std::wstring> globals = luascan::Globals(s);
    CHECK(globals.count(L"page") && globals.count(L"next") && globals.count(L"x") && globals.count(L"counter"));
    CHECK(!globals.count(L"open") && !globals.count(L"helper") && !globals.count(L"time") && !globals.count(L"label") && !globals.count(L"i") &&
          !globals.count(L"field") && !globals.count(L"t"));
    const std::set<std::wstring> locals = luascan::Locals(s);
    CHECK(locals.count(L"open") && locals.count(L"shut") && locals.count(L"helper") && locals.count(L"t") && locals.count(L"b"));
    CHECK(luascan::DottedCalls(L"Media.next()\nSystem.setVolume(0.4)\nlocal x = Media.state\nlog.write \"a\"\nt.f{1}\n"
                               L"a.b.c()\nobj:go()\n-- Theme.next()\nlocal s = 'Screen.wake()'\n") ==
          std::set<std::wstring>({L"Media.next", L"System.setVolume", L"log.write", L"t.f"}));
    bool whole = false;
    const std::set<std::wstring> parts = luascan::FieldsOf(s, L"data", &whole);
    CHECK(parts == std::set<std::wstring>{L"battery"} && whole);  // data['media'] reads it some other way
    CHECK(luascan::FieldsOf(L"local x = data.media.title", L"data", &whole) == std::set<std::wstring>{L"media"} && !whole);
}

// --- what the component is to the rest ------------------------------------------------------------

TEST(FrontendComponentNamesItsVariablesMethodsAndKeys) {
    const auto c = Parse(kMeta + L"<permissions>\n"
                                 L"<system allow=\"volume\" description=\"Quiets the machine at night\"/>\n"
                                 L"<keys key=\"space\" action={turn(2)} description=\"Turns to the second page\"/>\n"
                                 L"<keys key=\"f5\" action={Component.nextPage()} description=\"Shows the next page\"/>\n"
                                 L"</permissions>\n"
                                 L"<script lang=\"lua\">\n"
                                 L"page = 1\nlevel = 0.5\n"
                                 L"function turn(n) page = n end\n"
                                 L"function quiet() System.setVolume(0.1) Screen.wake() Component.setPage(2) end\n"
                                 L"local b = Battery\n"
                                 L"</script>\n"
                                 L"<div><p><button on:click={turn(2)}><span>{page}</span></button><input type=\"range\" bind:value={level}>"
                                 L"{#each items as it}<span>{it}</span>{/each}</p></div>");
    CHECK(c != nullptr);
    if (!c) return;
    CHECK((std::set<std::wstring>(c->variables.begin(), c->variables.end()) == std::set<std::wstring>{L"page", L"items", L"level"}));
    // What it may call: what <permissions> declares, and what needs nothing declared.
    std::wstring why;
    CHECK(alc::MayCall(*c, L"System.setVolume", &why) && alc::MayCall(*c, L"Screen.wake", &why) &&
          alc::MayCall(*c, L"Wallpaper.toggleMute", &why));
    CHECK(!alc::MayCall(*c, L"Theme.next", &why) && why == L"Theme.next is not a method AnimeLogon has");
    CHECK(!alc::MayCall(*c, L"Media.next", &why) && why == L"Media.next is not declared: add next to <media allow>");
    CHECK(!alc::MayCall(*c, L"System.setBrightness", &why) && why == L"System.setBrightness is not declared: add brightness to <system allow>");
    CHECK(!alc::MayCall(*c, L"System.launch", &why) && why == L"System.launch is not a method AnimeLogon has");
    CHECK(alc::MayAct(*c, L"system.volume.set:40") && alc::MayAct(*c, L"wake") && alc::MayAct(*c, L"component.page.set:3"));
    CHECK(!alc::MayAct(*c, L"system.volume.set:400") && !alc::MayAct(*c, L"media.next") && !alc::MayAct(*c, L"launch.notepad"));
    // Its keys: a function of its frontend script, and a built-in method as the action it stands for.
    CHECK(c->keys.size() == 2);
    if (c->keys.size() == 2) {
        CHECK(c->keys[0].key == L"space" && c->keys[0].script && c->keys[0].function == L"turn" && c->keys[0].action.empty());
        CHECK(c->keys[0].args.size() == 1 && c->keys[0].args[0].number() == 2);
        CHECK(c->keys[1].key == L"f5" && c->keys[1].action == L"component.page.next" && c->keys[1].function.empty());
    }
    // The data it reads: all but the signed-in person's own, which <permissions> would declare.
    CHECK((alc::ScriptData(*c) == std::vector<std::wstring>{L"Battery", L"Power", L"System", L"Network", L"Keyboard", L"Wallpaper"}));
    std::wstring name;
    double value = 0;
    CHECK(alc::ScriptBind(L"level.set:25", {}, &name, &value) && name == L"level" && value == 0.25);
    CHECK(alc::ScriptBind(L"level.step:-10", Num(0.05), &name, &value) && value == 0.0);
    CHECK(alc::ScriptBind(L"level.step:+2", Num(0.5), &name, &value) && std::abs(value - 0.52) < 1e-9);
    CHECK(!alc::ScriptBind(L"system.volume.set:25", {}, &name, &value) && !alc::ScriptBind(L"level.set:101", {}, &name, &value) &&
          !alc::ScriptBind(L"level.step:0", {}, &name, &value) && !alc::ScriptBind(L"level.set:07", {}, &name, &value));
    // Its capabilities: the volume and the keys <permissions> declares, each with its description.
    std::vector<std::string> ids;
    std::vector<std::wstring> keys, volume;
    for (const alc::Capability &cap : alc::CapabilitiesOf(*c)) {
        ids.push_back(cap.id);
        if (cap.id == "keys") keys = cap.details;
        if (cap.id == "volume") volume = cap.details;
    }
    CHECK((ids == std::vector<std::string>{"volume", "keys", "frontend"}));
    CHECK((keys == std::vector<std::wstring>{L"space\tTurns to the second page", L"f5\tShows the next page"}));
    CHECK((volume == std::vector<std::wstring>{L"Quiets the machine at night"}));
    CHECK(alc::ReadsOf(*c).system && alc::ReadsOf(*c).script);

    // What a frontend script may not say, refused as the component is read.
    const std::wstring tail = L"</script><div><span>x</span></div>";
    // Names that are not reserved are the script's; setting a reserved one fails as it runs.
    CHECK(Parse(kMeta + L"<script lang=\"lua\">\nstore = {}\nfunction time() end\n" + tail) != nullptr);
    CHECK(Parse(kMeta + L"<script lang=\"lua\">\nlocal time = 1\nlocal t = { media = 2 }\n" + tail) != nullptr);
    // A method its <permissions> does not declare fails where the script calls it, not as it is read.
    const auto undeclared = Parse(kMeta + L"<script lang=\"lua\">\nfunction go() Media.next() end\n" + tail);
    CHECK(undeclared != nullptr);
    if (undeclared) CHECK(!alc::MayCall(*undeclared, L"Media.next", &why) && !alc::MayAct(*undeclared, L"media.next"));
    const std::wstring script = L"<script lang=\"lua\">\nfunction go() end\n" + tail;
    const auto media = Parse(kMeta + L"<permissions><media allow=\"seek next\" description=\"Skips through what plays\"/></permissions>" + script);
    CHECK(media != nullptr);
    if (media) {
        CHECK(alc::MayAct(*media, L"media.seek:-10") && alc::MayAct(*media, L"media.next"));
        CHECK(!alc::MayAct(*media, L"media.previous") && !alc::MayAct(*media, L"media.seek:0"));
        bool control = false, reads = false;
        for (const alc::Capability &cap : alc::CapabilitiesOf(*media)) control = control || cap.id == "media_control", reads = reads || cap.id == "media";
        CHECK(control && !reads);
    }
    // What came before <permissions>.
    CHECK(Refused(kMeta + L"<actions allow=\"wake\"/>" + script, L"declared in <permissions>: <system allow=\"...\"/>"));
    CHECK(Refused(kMeta + L"<keys><take key=\"space\" action=\"wake\"/></keys>" + script, L"keys are declared in <permissions>"));
    CHECK(Refused(kMeta + L"<network><allow url=\"https://a.example/\" label=\"x\"/></network>" + script, L"addresses are declared in <permissions>"));
    // <permissions> itself.
    const std::wstring open = kMeta + L"<permissions>";
    const std::wstring shut = L"</permissions>" + script;
    CHECK(Refused(open + L"<system allow=\"volume launch\" description=\"x\"/>" + shut, L"<system allow> takes volume, brightness, not launch"));
    CHECK(Refused(open + L"<system allow=\"volume volume\" description=\"x\"/>" + shut, L"<system allow> says volume twice"));
    CHECK(Refused(open + L"<system allow=\" \" description=\"x\"/>" + shut, L"<system allow> names at least one"));
    CHECK(Refused(open + L"<system allow={x} description=\"x\"/>" + shut, L"<system allow> is written out, not computed"));
    CHECK(Refused(open + L"<system allow=\"volume\"/>" + shut, L"<system> needs a description"));
    CHECK(Refused(open + L"<system allow=\"volume\" description=\"a\"/><system allow=\"brightness\" description=\"b\"/>" + shut,
                  L"<system> is declared twice"));
    CHECK(Refused(open + L"<media allow=\"read stop\" description=\"x\"/>" + shut, L"not stop"));
    CHECK(Refused(open + L"<launch app=\"notepad\" description=\"x\"/>" + shut, L"not <launch>"));
    CHECK(Refused(kMeta + L"<permissions deny=\"all\"></permissions>" + script, L"<permissions> has no attributes"));
    CHECK(Refused(kMeta + L"<div><permissions></permissions><span>x</span></div>", L"belongs at the top of the file"));
    // Written more than once, it is one declaration.
    const auto twice = Parse(open + L"<system allow=\"volume\" description=\"a\"/>" + L"</permissions><permissions>" +
                             L"<user allow=\"picture\" description=\"b\"/>" + shut);
    CHECK(twice != nullptr && twice->permissions.volume && twice->permissions.picture);
    // Its keys.
    CHECK(Refused(open + L"<keys key=\"esc\" action={go()} description=\"x\"/>" + shut, L"always wake the lock screen"));
    CHECK(Refused(open + L"<keys key=\"volumeup\" action={go()} description=\"x\"/>" + shut, L"<keys key> names a key"));
    CHECK(Refused(open + L"<keys key=\"space\" action=\"go\" description=\"x\"/>" + shut, L"<keys action> calls something"));
    CHECK(Refused(open + L"<keys key=\"space\" action={go(page)} description=\"x\"/>" + shut, L"written out, not computed"));
    CHECK(Refused(open + L"<keys key=\"space\" action={Media.seek()} description=\"x\"/>" + shut, L"Media.seek takes one value"));
    CHECK(Refused(open + L"<keys key=\"space\" action={Media.next()} description=\"x\"/>" + shut,
                  L"the key space: Media.next is not declared: add next to <media allow>"));
    CHECK(Refused(open + L"<keys key=\"space\" action={go()} description=\"x\"/><keys key=\"space\" action={go()} description=\"y\"/>" + shut,
                  L"the key space is taken twice"));
    CHECK(Refused(open + L"<keys key=\"space\" action={go()} description=\"x\"/></permissions><div><span>x</span></div>",
                  L"go needs a frontend script"));
    CHECK(Refused(open + L"<keys key=\"space\" action={Service.go()} description=\"x\"/>" + shut, L"Service.go needs a backend script"));
    CHECK(Refused(open + L"<keys key=\"space\" action={Time.now()} description=\"x\"/>" + shut, L"not Time.now"));
    // A slider on a name alone needs a frontend script to own it.
    CHECK(Refused(kMeta + L"<div><p><input type=\"range\" bind:value={level}></p></div>", L"unknown name level"));
    CHECK(Refused(kMeta + L"<script lang=\"lua\">x = 1</script><div><p><input type=\"range\" bind:value={a.b}></p></div>", L"a slider sets"));
}

TEST(FrontendVariablesHandlersAndSlidersReachTheMarkup) {
    const auto c = Parse(kMeta + L"<script lang=\"lua\">page = 1 level = 0.5 function turn(n) page = n end</script>\n"
                                 L"<div><p><button on:click={turn(page + 1)}><span>page {page}</span></button>"
                                 L"<input type=\"range\" bind:value={level}></p></div>");
    CHECK(c != nullptr);
    if (!c) return;
    alc::Instance instance(c, {});
    alc::Moment m;
    GetLocalTime(&m.local);
    const expr::Value vars = Record({{L"page", Num(2)}, {L"level", Num(0.75)}});
    m.script = &vars;
    const skin::Resolved r = instance.Render(m);
    CHECK(r.panels.size() == 1 && boxes::Words(r) == L"page 2");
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
    CHECK(!r2.panels.empty() && boxes::Words(r2) == L"page");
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
    front::Message back;
    std::wstring why;
    CHECK(front::Decode(front::Encode(m), &back, &why));
    CHECK(back.kind == m.kind && back.instance == 3 && back.component == m.component && back.name == m.name && back.source == m.source &&
          back.line == 12 && back.modules == m.modules && back.memory == m.memory && back.instructions == 5000 && back.locked && back.user == L"alt" &&
          back.ready && back.text == L"words" && back.token == 9 && back.ok && back.values.size() == 3 && back.changes.size() == 2 &&
          back.changes[1].remove && back.placements.size() == 1 && back.placements[0].watch == m.placements[0].watch &&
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
    CHECK(front::FromHost(front::Kind::Removed) && !front::FromHost(front::Kind::Remove));
    for (const front::Kind kind : {front::Kind::Remove, front::Kind::Removed}) {
        front::Message leaves;
        leaves.kind = kind;
        leaves.instance = 5;
        CHECK(front::Decode(front::Encode(leaves), &back, &why) && back.kind == kind && back.instance == 5);
    }
}

// A count is only what the frontend sandbox says: tables nested as deep as may be, each claiming
// nearly as many values as a message may hold, are refused without a list of that many values made at
// every level first (about 270 MB in the SYSTEM overlay before).
TEST(FrontendMessagesDoNotTakeACountsWordForWhatToHold) {
    front::Message plain;
    plain.kind = front::Kind::Vars;
    const std::string encoded = front::Encode(plain);
    const size_t at = 13;  // the kind and the empty fields before the store
    CHECK(encoded.size() > at && encoded[at] == '0');
    const size_t size = 190 * 1024;  // each count below what a message may hold, as the reader asked before
    front::Message back;
    std::wstring why;
    // One table more than may be nested, so the innermost one's first value is too deep; and as many
    // as may be, so the innermost one's values -- nils really there -- are read before the end.
    for (const int levels : {front::kMaxValueDepth + 1, front::kMaxValueDepth}) {
        std::string bytes = encoded.substr(0, at);
        for (int i = 0; i < levels; ++i) {
            bytes += 'X';
            uint64_t v = size - bytes.size() - 4;  // three bytes of count, then one byte spare
            do {
                uint8_t byte = v & 0x7F;
                v >>= 7;
                if (v) byte |= 0x80;
                bytes += (char)byte;
            } while (v);
        }
        bytes.resize(size, '0');
        const auto started = std::chrono::steady_clock::now();
        CHECK(!front::Decode(bytes, &back, &why));
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
        CHECK(ms < 1000.0);
        std::printf("  %zu KiB, %d tables deep: refused in %.1f ms (%ls)\n", size / 1024, levels, ms, why.c_str());
    }
    // A count past the values a message has left is refused as it is read.
    std::string over = encoded.substr(0, at) + 'X';
    uint64_t v = front::kMaxValues;  // the store itself is one already
    do {
        uint8_t byte = v & 0x7F;
        v >>= 7;
        if (v) byte |= 0x80;
        over += (char)byte;
    } while (v);
    over.resize(over.size() + front::kMaxValues + 8, '0');
    CHECK(!front::Decode(over, &back, &why) && why.find(L"too many") != std::wstring::npos);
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
                           L"<text id=\"label\" max=\"5\"/></var>\n<script lang=\"lua\">\n</script>\n<div><span>{page}</span></div>");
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
    const std::wstring script = L"<script lang=\"lua\">\n</script><div><span>x</span></div>";
    CHECK(Refused(kMeta + L"<var>" + many + L"</var>" + script, L"declares at most 16 keys"));
    CHECK(Refused(kMeta + L"<var><number id=\"page\"/></var><div><span>x</span></div>", L"needs <script lang=\"lua\">"));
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

// A placement's settings reach its script as its markup reads them (backend::SettingsOf, what the
// screen gives it): a group as a table of its settings, and a default that follows another setting
// with that setting's value.
TEST(FrontendScriptsReadSettingsAsTheMarkupDoes) {
    const auto c = Parse(kMeta + L"<settings><color id=\"color\" label=\"Colour\" default=\"#FFFFFF\"/>"
                                 L"<color id=\"accent\" label=\"Accent\" default={Settings.color}/>"
                                 L"<group id=\"layout\" label=\"Layout\"><number id=\"rows\" label=\"Rows\" default=\"3\" min=\"1\" max=\"9\"/>"
                                 L"<color id=\"ink\" label=\"Ink\" default={Settings.accent}/></group></settings>\n"
                                 L"<script lang=\"lua\">\n</script>"
                                 L"<div><p><span>{Settings.layout.rows} {Settings.layout.ink} {Settings.accent}</span></p></div>");
    CHECK(c != nullptr);
    if (!c) return;
    const std::map<std::wstring, std::wstring> values = {{L"color", L"#102030"}, {L"layout.rows", L"7"}};
    Bench b;
    CHECK(b.Start("rows = Settings.layout.rows\nink = Settings.layout.ink\naccent = Settings.accent\nflat = Settings['layout.rows']\n",
                  {L"rows", L"ink", L"accent", L"flat"}, {}, {}, backend::SettingsOf(*c, values)));
    CHECK(b.Shown(L"rows").number() == 7 && b.Shown(L"ink").string() == L"#102030" && b.Shown(L"accent").string() == L"#102030");
    CHECK(b.Shown(L"flat").nil());
    // The markup reads the same.
    const alc::Instance instance(c, values);
    CHECK(boxes::Words(instance.Render(alc::Moment{})) == L"7 #102030 #102030");
}

// A <picture> setting reaches the script as its words alone, "file#<library id>", never its pixels.
TEST(FrontendScriptsSeeAPictureSettingAsItsWordsAlone) {
    const auto c = Parse(kMeta + L"<settings><picture id=\"photo\" label=\"Photo\"/></settings>\n"
                                 L"<script lang=\"lua\">\n</script>"
                                 L"<div>{#if Settings.photo}<img src={Settings.photo}/>{/if}</div>");
    CHECK(c != nullptr);
    if (!c) return;
    const std::wstring id(64, L'b');
    Bench b;
    CHECK(b.Start("photo = Settings.photo\nkind = type(Settings.photo)\n", {L"photo", L"kind"}, {}, {},
                  backend::SettingsOf(*c, {{L"photo", id}})));
    CHECK(b.Shown(L"photo").string() == L"file#" + id && b.Shown(L"kind").string() == L"string");
    Bench none;
    CHECK(none.Start("photo = Settings.photo\n", {L"photo"}, {}, {}, backend::SettingsOf(*c, {})));
    CHECK(none.Shown(L"photo").nil());
}

TEST(FrontendScriptsCallAnimeLogonsMethods) {
    // Each method is the action it stands for, sent to the overlay, which carries it out.
    Bench b;
    CHECK(b.Start("Component.nextPage()\nSystem.setVolume(0.4)\nSystem.stepVolume(0.05)\nMedia.seek(-10)\n"
                  "wrong = pcall(System.setVolume, 4)\nnone = pcall(System.setVolume)\n"
                  "same = Media.pause == Media.pause\nkind = type(Media.pause)\n",
                  {L"wrong", L"none", L"same", L"kind"}));
    std::vector<std::wstring> acts;
    for (const front::Message &m : b.Of(front::Kind::Act)) acts.push_back(m.text);
    CHECK((acts == std::vector<std::wstring>{L"component.page.next", L"system.volume.set:40", L"system.volume.step:+5", L"media.seek:-10"}));
    CHECK(!b.Shown(L"wrong").boolean() && !b.Shown(L"none").boolean() && b.Shown(L"same").boolean() && b.Shown(L"kind").string() == L"function");
    Bench flood;
    CHECK(!flood.Start("for i = 1, 100 do Screen.wake() end", {}));
    CHECK(flood.Of(front::Kind::Act).size() == front::kMaxActsPerRun);
    // With its component.alc, one <permissions> does not declare fails where it is called.
    Bench declared;
    declared.alc = ToUtf8(kMeta + L"<permissions><media allow=\"pause\" description=\"Pauses what plays\"/></permissions>\n"
                                  L"<script lang=\"lua\">\n</script><div><span>x</span></div>");
    CHECK(declared.Start("paused = pcall(Media.pause)\nok, why = pcall(Media.next)\n", {L"paused", L"ok", L"why"}));
    CHECK(declared.Shown(L"paused").boolean() && !declared.Shown(L"ok").boolean());
    CHECK(declared.Shown(L"why").string().find(L"Media.next is not declared: add next to <media allow>") != std::wstring::npos);
    CHECK(declared.Of(front::Kind::Act).size() == 1);
}

TEST(FrontendScriptsReadWhatTheComponentFetches) {
    const std::wstring text = kMeta + L"<settings><text id=\"city\" label=\"City\" default=\"a\"/></settings>"
                                      L"<permissions><http url=\"https://api.example.com/*\" description=\"x\"/></permissions>"
                                      L"<var><fetch id=\"wx\" type=\"json\" url=\"https://api.example.com/now\"/></var>"
                                      L"<fetch id=\"per\" type=\"text\" url=\"https://api.example.com/{Settings.city}\" handler={onPer}/>"
                                      L"<script lang=\"lua\">\n</script><div><span>x</span></div>";
    const auto c = Parse(text);
    CHECK(c != nullptr);
    if (!c) return;
    // A fetch made per setting keeps an entry for each; this placement reads its own.
    const expr::Value settings = Record({{L"city", Str(L"b")}});
    const std::wstring key = alc::SourceKey(c->sources[1], settings);
    auto entries = [&](double t, double perUpdated, const wchar_t *mine) {
        return Record({{L"wx", Record({{L"value", Record({{L"t", Num(t)}})}, {L"updated", Num(5)}, {L"checked", Num(6)}})},
                       {L"per", Record({{key.c_str(), Record({{L"value", Str(mine)}, {L"updated", Num(perUpdated)}, {L"checked", Num(t)}})},
                                        {L"0123456789abcdef", Record({{L"value", Str(L"theirs")}, {L"updated", Num(t)}, {L"checked", Num(6)}})}})}});
    };
    Bench b;
    b.alc = ToUtf8(text);
    b.fetches = entries(7, 7, L"mine");
    // The <fetch> in <var> is a variable the script reads and cannot set; the other's id is no name,
    // and its handler has this placement's result once the first run ends.
    CHECK(b.Start("calls = 0\nfunction onPer(v) mine = v; calls = calls + 1 end\ntemp = wx.t\nwhen = Fetch.wx.updated\n"
                  "plain = per\nset = select(2, pcall(function() wx = 1 end))\n"
                  "store = select(2, pcall(function() Store.wx = 1 end))\nfunction again() temp = wx.t end\n",
                  {L"temp", L"when", L"mine", L"calls", L"plain", L"set", L"store"}, {}, {}, settings));
    CHECK(b.Shown(L"temp").number() == 7 && b.Shown(L"when").number() == 5);
    CHECK(b.Shown(L"mine").string() == L"mine" && b.Shown(L"calls").number() == 1 && b.Shown(L"plain").nil());
    CHECK(b.Shown(L"set").string().find(L"wx is what <fetch id=\"wx\"> fetched: a script reads it and cannot set it") != std::wstring::npos);
    CHECK(b.Shown(L"store").string().find(L"Store has no key wx: wx is a <fetch>'s id") != std::wstring::npos);
    // A new answer reaches the script with the store: the variable has it, and the handler is called
    // with this placement's new result, once.
    auto give = [&](const expr::Value &fetches) {
        front::Message store;
        store.kind = front::Kind::Store;
        store.store = ForScript({}, fetches);
        b.runtime.Take(store);
    };
    give(entries(8, 8, L"mine again"));
    b.Send(front::Kind::Event, L"again");
    CHECK(b.Shown(L"temp").number() == 8);
    CHECK(b.Shown(L"mine").string() == L"mine again" && b.Shown(L"calls").number() == 2);
    give(entries(8, 8, L"mine again"));
    // A failed try keeps the result and its `updated`, and calls nothing; another placement's new
    // result does not reach this one.
    give(entries(9, 8, L"mine again"));
    b.Send(front::Kind::Event, L"again");
    CHECK(b.Shown(L"calls").number() == 2 && b.Shown(L"temp").number() == 9);
}

TEST(FrontendAndMarkupSeeWhichSecretsAreFilledInNeverAValue) {
    const std::wstring text = kMeta + L"<feed><secret id=\"token\" label=\"Token\"/><secret id=\"other\" label=\"Other\"/></feed>"
                                      L"<permissions><http url=\"https://api.example.com/*\" description=\"x\"/></permissions>"
                                      L"<script lang=\"lua\">\n</script>"
                                      L"<div><p><span>{Secret.token and \"Connected\" or \"Fill in the token\"}</span> <span>{Secret.token}</span>"
                                      L"<span>{Secret.other and \"yes\" or \"no\"}</span></p></div>";
    const auto c = Parse(text);
    CHECK(c != nullptr);
    if (!c) return;
    // The markup: "<secret id>" for one filled in, nil for the rest; read as the store is.
    alc::Instance instance(c, {});
    CHECK(instance.reads().store);
    const std::vector<std::wstring> filled = {L"token", L"nothing"};
    alc::Moment m;
    GetLocalTime(&m.local);
    m.secrets = &filled;
    const skin::Resolved r = instance.Render(m);
    const std::vector<const skin::Box *> spans = boxes::All(r, L"span");
    CHECK(spans.size() == 3 && boxes::TextOf(*spans[0]) == L"Connected" && boxes::TextOf(*spans[1]) == L"<secret token>" &&
          boxes::TextOf(*spans[2]) == L"no");
    alc::Moment none;
    GetLocalTime(&none.local);
    const skin::Resolved r2 = instance.Render(none);
    CHECK(!boxes::All(r2, L"span").empty() && boxes::TextOf(*boxes::All(r2, L"span")[0]) == L"Fill in the token");
    // Only the component's secrets, and only whole.
    std::wstring why;
    CHECK(!Parse(kMeta + L"<div><span>{Secret.token}</span></div>", &why) && why.find(L"there is no <secret id=\"token\">") != std::wstring::npos);
    CHECK(!Parse(kMeta + L"<feed><secret id=\"token\" label=\"T\"/></feed><div><span>{Secret.token.value}</span></div>", &why) &&
          why.find(L"read whole") != std::wstring::npos);
    // The frontend script: the object, whose :read() gives "" and which shows as "<secret token>".
    Bench b;
    b.alc = ToUtf8(text);
    b.secrets = {L"token"};
    CHECK(b.Start("filled = Secret.token ~= nil\nread = Secret.token and Secret.token:read()\nshown = tostring(Secret.token)\n"
                  "none = Secret.other == nil\nfunction again() filled = Secret.token ~= nil end\n",
                  {L"filled", L"read", L"shown", L"none"}));
    CHECK(b.Shown(L"filled").boolean() && b.Shown(L"read").string().empty() && b.Shown(L"shown").string() == L"<secret token>" &&
          b.Shown(L"none").boolean());
    // Cleared on the Feed page: the next store says so.
    front::Message store;
    store.kind = front::Kind::Store;
    store.store = ForScript({});
    b.runtime.Take(store);
    b.Send(front::Kind::Event, L"again");
    CHECK(!b.Shown(L"filled").boolean());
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
    b.alc = ToUtf8(kMeta + L"<signal name=\"ping\" handler={onPing}/>\n<script lang=\"lua\" context=\"service\">\n</script>\n"
                           L"<script lang=\"lua\">\n</script>\n<div><span>x</span></div>");
    CHECK(b.Start("got = nil\nwho = nil\nticks = 0\n"
                  "function onPing(v) got = v end\n"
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
    start.source = "Signals.hello({ n = 1 }, Instances[1])\nSignals.all(2)\nSignals.byid(3, 'i2')\n"
                   "for i = 1, 30 do Signals.flood(i) end\n"
                   "none = Signals.nothing == nil\n";
    start.bytes = ToUtf8(kMeta + L"<signal name=\"hello\" handler={a}/><signal name=\"all\" handler={a}/><signal name=\"byid\" handler={a}/>"
                                 L"<signal name=\"flood\" handler={a}/>\n<script lang=\"lua\" context=\"service\">\n</script>\n"
                                 L"<script lang=\"lua\">\n</script>\n<div><span>x</span></div>");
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

// Windows takes its time over frontend.exe, as it may while it starts: a screen that ends meanwhile does
// not wait for it.
TEST(FrontendStillBeingMadeDoesNotHoldTheScreensEnd) {
    const std::wstring dir = Scratch(L"held");
    const std::string alc = ToUtf8(kMeta + L"<script lang=\"lua\">\nopen = false\n</script>\n<div><p>{open}</p></div>");
    WriteText(dir + L"\\component.alc", alc);
    std::wstring why;
    auto c = std::make_shared<alc::Component>();
    CHECK(alc::Parse(alc, c.get(), &why) && c->frontend);
    front::Screen::Options o;
    o.trusted = false;
    o.keepDir = dir;
    o.program = dir + L"\\frontend.exe";
    CHECK(CopyFileW((paths::ModuleDir() + L"frontend.exe").c_str(), o.program.c_str(), FALSE));
    {
        HeldFile held(o.program);
        CHECK(held.held());
        front::Screen screen(o);
        screen.Cover(false, L"", {{4, L"c1", dir, L"i1", L"t1", std::make_shared<alc::Instance>(c, std::map<std::wstring, std::wstring>{}), {}}});
        CHECK(held.Wanted(10000));
        const ULONGLONG before = GetTickCount64();
        screen.End();
        CHECK(GetTickCount64() - before < 3000);
        CHECK(held.held());
    }
    for (int i = 0; i < 100 && GetFileAttributesW(dir.c_str()) != INVALID_FILE_ATTRIBUTES; ++i, Sleep(50)) RemoveTree(dir);
}

TEST(FrontendRunsSandboxedForTheScreen) {
    const std::wstring dir = Scratch(L"screen");
    CreateDirectoryW((dir + L"\\lib").c_str(), nullptr);
    WriteText(dir + L"\\lib\\pages.lua", "return { after = function(p, n) return p % n + 1 end }");
    const std::string alc = ToUtf8(kMeta + L"<settings><number id=\"rows\" label=\"Rows\" default=\"6\" min=\"1\" max=\"20\"/>"
                                           L"<color id=\"color\" label=\"Colour\" default=\"#FFFFFF\"/>"
                                           L"<group id=\"layout\" label=\"Layout\"><number id=\"gap\" label=\"Gap\" default=\"1\" min=\"0\" max=\"9\"/>"
                                           L"<color id=\"ink\" label=\"Ink\" default={Settings.color}/></group></settings>\n"
                                           L"<permissions><system allow=\"volume\" description=\"Turns it up\"/>"
                                           L"<media allow=\"seek\" description=\"Skips back\"/>"
                                           L"<keys key=\"space\" action={toggle()} description=\"Opens it\"/></permissions>\n"
                                           L"<var><number id=\"page\" default=\"1\"/></var>\n"
                                           L"<script lang=\"lua\">\n"
                                           L"local pages = require 'pages'\n"
                                           L"open = false\nwhy = nil\nrows = Settings.rows\n"
                                           L"gap = Settings.layout.gap\nink = Settings.layout.ink\n"
                                           L"zone = Time.at('Asia/Tokyo') and Time.at('Asia/Tokyo').offset\n"
                                           L"india = Time.at('India Standard Time') and Time.at('India Standard Time').offset\n"
                                           L"function turn() page = pages.after(page, 3) end\n"
                                           L"function ask() local r, e = Service.nothing() why = e end\n"
                                           L"function loud() System.setVolume(0.5) end\n"
                                           L"function sneaky() Media.next() end\n"
                                           L"function back() local m = Media m.seek(-5) end\n"
                                           L"function toggle() open = not open end\n"
                                           L"</script>\n"
                                           L"<div><p><button on:click={turn()}><span>{page} {open} {why} {rows} {zone} {india} {gap} {ink}</span></button></p></div>");
    WriteText(dir + L"\\component.alc", alc);
    std::wstring why;
    auto c = std::make_shared<alc::Component>();
    CHECK(alc::Parse(alc, c.get(), &why));
    if (!c->frontend) return;
    const std::map<std::wstring, std::wstring> values = {{L"rows", L"4"}, {L"color", L"#102030"}, {L"layout.gap", L"3"}};
    auto instance = std::make_shared<alc::Instance>(c, values);
    std::vector<std::wstring> lines;
    front::Screen::Options o;
    o.trusted = false;
    o.keepDir = dir;
    o.health = dir + L"\\health.ini";
    o.log = [&](const std::wstring &, const std::wstring &line, bool) { lines.push_back(line); };
    const front::Placement placement{4, L"c1", dir, L"i1", L"t1", instance, values};
    auto pump = [&](front::Screen &screen, const std::function<bool(const front::Out &)> &done, double seconds) {
        const ULONGLONG until = GetTickCount64() + (ULONGLONG)(seconds * 1000);
        front::Out all;
        while (GetTickCount64() < until) {
            front::Out out = screen.Tick();
            all.vars.insert(all.vars.end(), out.vars.begin(), out.vars.end());
            all.acts.insert(all.acts.end(), out.acts.begin(), out.acts.end());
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
        const bool started = pump(screen, [&](const front::Out &) { return var(screen, L"open").type() == expr::Value::Type::Boolean; }, 20);
        for (const std::wstring &line : lines)
            if (SandboxMissing(line)) {
                std::printf("  skipped: the frontend's sandbox cannot start here (%ls)\n", line.c_str());
                RemoveTree(dir);
                return;
            }
        CHECK(started);
        CHECK(var(screen, L"rows").number() == 4);
        // Settings as the markup reads them: a group's in its table, a default that follows another
        // setting with that setting's value.
        CHECK(var(screen, L"gap").number() == 3 && var(screen, L"ink").string() == L"#102030");
        // Windows' time zones and its ICU are there inside the sandbox.
        CHECK(var(screen, L"zone").number() == 540 && var(screen, L"india").number() == 330);
        CHECK(var(screen, L"page").number() == 1);
        screen.Event(4, L"turn", {});
        CHECK(pump(screen, [&](const front::Out &) { return var(screen, L"page").number() == 2; }, 10));
        screen.Event(4, L"toggle", {});  // what its key calls, as the overlay calls it
        CHECK(pump(screen, [&](const front::Out &) { return var(screen, L"open").type() == expr::Value::Type::Boolean && var(screen, L"open").boolean(); },
                   10));
        // No backend: its call is answered at once.
        screen.Event(4, L"ask", {});
        CHECK(pump(screen, [&](const front::Out &) { return var(screen, L"why").type() == expr::Value::Type::String; }, 10));
        CHECK(var(screen, L"why").string() == L"unavailable");
        // A method <permissions> declares is carried out, however the script reaches it; any other is not.
        screen.Event(4, L"loud", {});
        CHECK(pump(screen, [&](const front::Out &out) { return !out.acts.empty(); }, 10));
        screen.Event(4, L"back", {});
        CHECK(pump(screen, [&](const front::Out &out) {
            return std::any_of(out.acts.begin(), out.acts.end(), [](const front::Out::Act &a) { return a.action == L"media.seek:-5"; });
        }, 10));
        screen.Event(4, L"sneaky", {});
        front::Out after;
        pump(screen, [&](const front::Out &out) { after = out; return false; }, 1);
        for (const front::Out::Act &a : after.acts) CHECK(a.action != L"media.next");
        CHECK(std::any_of(lines.begin(), lines.end(), [](const std::wstring &l) {
            return l.find(L"Media.next is not declared: add next to <media allow>") != std::wstring::npos;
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

// The theme of one display gives way to another while the screen stays up: its placements leave with what
// they kept, those of the other displays go on as they are, and nothing one of those that left says is done.
TEST(FrontendPlacementsLeaveWhileTheScreenStaysUp) {
    const std::wstring dir = Scratch(L"leave");
    const std::string alc = ToUtf8(kMeta + L"<permissions><system allow=\"volume\" description=\"Turns it up\"/></permissions>\n"
                                           L"<var><number id=\"page\" default=\"1\"/></var>\n"
                                           L"<script lang=\"lua\">\nran = 0\n"
                                           L"every(1, function() ran = ran + 1 System.setVolume(0.5) end)\n"
                                           L"function turn() page = page + 1 end\n</script>\n"
                                           L"<div><p>{page} {ran}</p></div>");
    WriteText(dir + L"\\component.alc", alc);
    std::wstring why;
    auto c = std::make_shared<alc::Component>();
    CHECK(alc::Parse(alc, c.get(), &why) && c->frontend);
    if (!c->frontend) return;
    const auto instance = std::make_shared<alc::Instance>(c, std::map<std::wstring, std::wstring>{});
    std::vector<std::wstring> lines;
    front::Screen::Options o;
    o.trusted = false;
    o.keepDir = dir;
    o.health = dir + L"\\health.ini";
    o.log = [&](const std::wstring &, const std::wstring &line, bool) { lines.push_back(line); };
    const auto placed = [&](size_t view, const wchar_t *theme) { return front::Placement{view, L"c1", dir, L"i1", theme, instance, {}}; };
    const auto number = [](front::Screen &screen, size_t view, const wchar_t *name) {
        const expr::Value v = screen.Variables(view);
        return v.table() ? v.table()->Field(name).number() : -1.0;
    };
    const auto said = [&](const wchar_t *what) {
        return std::count_if(lines.begin(), lines.end(), [&](const std::wstring &l) { return l.find(what) != std::wstring::npos; });
    };
    std::vector<size_t> acted;
    const auto pump = [&](front::Screen &screen, const std::function<bool()> &done, double seconds) {
        for (const ULONGLONG until = GetTickCount64() + (ULONGLONG)(seconds * 1000); GetTickCount64() < until; Sleep(10)) {
            for (const front::Out::Act &a : screen.Tick().acts) acted.push_back(a.view);
            if (done()) return true;
        }
        return false;
    };
    {
        front::Screen screen(o);
        CHECK(!screen.Starting({1, 2}));
        screen.Cover(true, L"alt", {placed(1, L"day"), placed(2, L"other")});
        const bool starting = screen.Starting({1, 2});
        const bool started = pump(screen, [&] { return number(screen, 1, L"ran") >= 1 && number(screen, 2, L"ran") >= 1; }, 20);
        for (const std::wstring &line : lines)
            if (SandboxMissing(line)) {
                std::printf("  skipped: the frontend's sandbox cannot start here (%ls)\n", line.c_str());
                RemoveTree(dir);
                return;
            }
        CHECK(starting && started && !screen.Starting({1, 2}));
        screen.Event(1, L"turn", {});
        CHECK(pump(screen, [&] { return number(screen, 1, L"page") == 2; }, 10));

        // One of two leaves, and the theme that comes shows the component too.
        screen.Event(2, L"turn", {});
        CHECK(pump(screen, [&] { return number(screen, 2, L"page") == 2; }, 10));
        const double ran = number(screen, 2, L"ran");
        screen.Leave({1});
        acted.clear();
        screen.Event(1, L"turn", {});  // nothing reaches it any more
        screen.Cover(true, L"alt", {placed(2, L"other"), placed(3, L"night")});
        CHECK(pump(screen, [&] { return number(screen, 3, L"ran") >= 1 && screen.Variables(1).nil(); }, 10));
        CHECK(number(screen, 3, L"page") == 1);
        // The other display's script went on: it counts on from where it was, in the same process.
        CHECK(pump(screen, [&] { return number(screen, 2, L"ran") > ran; }, 10));
        CHECK(number(screen, 2, L"page") == 2 && said(L"frontend started") == 1);
        CHECK(std::find(acted.begin(), acted.end(), 1u) == acted.end() && std::find(acted.begin(), acted.end(), 2u) != acted.end());

        // All of them leave for a theme with the component: its process goes, and another starts for the new one,
        // which shows what it kept when it was last there.
        screen.Event(3, L"turn", {});
        screen.Event(3, L"turn", {});
        CHECK(pump(screen, [&] { return number(screen, 3, L"page") == 3; }, 10));
        screen.Leave({2, 3});
        screen.Cover(true, L"alt", {placed(4, L"day")});
        CHECK(number(screen, 4, L"page") == 2);
        CHECK(pump(screen, [&] { return number(screen, 4, L"ran") >= 1; }, 20));
        CHECK(said(L"frontend started") == 2 && said(L"frontend ended") == 1);
        CHECK(screen.Variables(2).nil() && screen.Variables(3).nil());

        // One kept just before it left, with no look in between: it is there when it comes back.
        screen.Event(4, L"turn", {});
        Sleep(300);
        screen.Leave({4});
        CHECK(pump(screen, [&] { return screen.Variables(4).nil(); }, 10));
        CHECK(!screen.Any());
        screen.Cover(true, L"alt", {placed(5, L"day"), placed(6, L"night")});
        CHECK(number(screen, 5, L"page") == 3 && number(screen, 6, L"page") == 3);
        screen.End();
    }
    // Nothing that left was counted as a crash.
    CHECK(GetFileAttributesW((dir + L"\\health.ini").c_str()) == INVALID_FILE_ATTRIBUTES || said(L"crash") == 0);
    RemoveTree(dir);
}
