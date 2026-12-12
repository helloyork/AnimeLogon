// Built-in components with data and scripts of their own (components.h), through the same paths as
// imported ones: built-in components made for the tests (AddBuiltInForTests) keep their store, private
// block, pictures and frontend keep in a data folder under their id, which nothing takes for an
// installed component; their backend and frontend scripts run from their sources as built in, and
// their crashes are counted against them; their namespace is found; the Component data page and the
// settings app's previews have their data; and parser builtin --check refuses one that would use the
// network.
#include "check.h"

#include <windows.h>

#include <algorithm>
#include <functional>
#include <string>
#include <vector>

#include "animelogon/alc.h"
#include "animelogon/backendhost.h"
#include "animelogon/backendwire.h"
#include "animelogon/bitmap.h"
#include "animelogon/channels.h"
#include "animelogon/componentdata.h"
#include "animelogon/components.h"
#include "animelogon/data.h"
#include "animelogon/fronthost.h"
#include "animelogon/paths.h"
#include "animelogon/secure.h"
#include "animelogon/sha256.h"
#include "animelogon/skin.h"
#include "animelogon/text.h"
#include "boxes.h"
#include "checker.h"
#include "componentlogs.h"

using namespace animelogon;
using expr::Value;

namespace {

// A built-in component with a Feed list, a store, a <var>, a namespace, a backend and a frontend
// script: what a built-in to-do list would have.
const wchar_t *const kNotes = LR"(<meta format="2" name="Test notes" author="AnimeLogon" category="tasks"/>
<feed>
  <note text="Notes for the tests."/>
  <list id="tasks" label="Tasks" max="10">
    <text id="title" label="Task" max="40" required="true"/>
    <toggle id="done" label="Done"/>
    <item title="Sample task"/>
  </list>
</feed>
<store><number id="count"/></store>
<var><number id="page" default="1"/></var>
<namespace name="test.notes">
  <action name="count" handler={Service.count} description="Says how many tasks there are"/>
</namespace>
<script lang="lua" context="service">
function Service.add(n) Store.count = (Store.count or 0) + n return Store.count end
function Service.count() return tostring(#(Feed.tasks or {})) end
</script>
<script lang="lua">
page = 7
</script>
<div>
  {#each Feed.tasks as t}
    <p><span>{t.title}</span></p>
  {:else}
    <p><span>nothing</span></p>
  {/each}
  <p><span>page {page}</span></p>
</div>
)";

// The same without a namespace: what parser builtin --check lets a built-in component have.
const wchar_t *const kQuiet = LR"(<meta format="2" name="Test quiet" author="AnimeLogon" category="tasks"/>
<feed>
  <list id="tasks" label="Tasks" max="10">
    <text id="title" label="Task" max="40" required="true"/>
    <item title="Sample task"/>
  </list>
</feed>
<store><number id="count"/></store>
<var><number id="page" default="1"/></var>
<script lang="lua" context="service">
function Service.add(n) Store.count = (Store.count or 0) + n return Store.count end
</script>
<script lang="lua">
page = 2
</script>
<div><p><span>{#each Feed.tasks as t}{t.title}{/each} {Store.count} {page}</span></p></div>
)";

// One that would reach the network.
const wchar_t *const kNetworked = LR"(<meta format="2" name="Test weather" author="AnimeLogon" category="weather"/>
<permissions>
  <http url="https://api.example.com/*" description="Fetches the forecast"/>
</permissions>
<var><fetch id="wx" type="json" every="1h" url="https://api.example.com/forecast"/></var>
<div><p><span>{wx.value.now}</span></p></div>
)";

// A built-in component of the tests' own while it lives.
struct TestBuiltIn {
    std::wstring id;
    TestBuiltIn(std::wstring name, const wchar_t *source) : id(std::move(name)) { CHECK(AddBuiltInForTests(id, ToUtf8(source))); }
    ~TestBuiltIn() { RemoveBuiltInForTests(id); }
};

// A folder of its own under %TEMP%, by its long name, emptied as the test ends, used as a sandbox (whose
// files count as administrators-only).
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
    }
    ~Sandbox() {
        paths::UseSandbox(L"");
        secure::RemoveTree(dir);
    }
};

bool Exists(const std::wstring &path) { return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES; }

Value Str(const std::wstring &s) { return Value::String(s); }
Value Num(double n) { return Value::Number(n); }
Value Tasks(std::vector<std::wstring> titles) {
    expr::Table list;
    for (const std::wstring &t : titles) {
        expr::Table task;
        task.fields.emplace(L"title", Str(t));
        list.list.push_back(Value::Of(std::make_shared<const expr::Table>(std::move(task))));
    }
    return Value::Of(std::make_shared<const expr::Table>(std::move(list)));
}

bool SandboxMissing(const std::wstring &why) {
    for (const wchar_t *part : {L"isolated renderer could not start", L"creating the", L"restricting the", L"setting the",
                                L"starting backend.exe", L"starting frontend.exe", L"selecting the private"})
        if (why.find(part) != std::wstring::npos) return true;
    return false;
}

void WriteText(const std::wstring &path, const std::string &text) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    DWORD wrote = 0;
    WriteFile(h, text.data(), (DWORD)text.size(), &wrote, nullptr);
    CloseHandle(h);
}

}  // namespace

// The service's write path, the Feed page's pipe and the pictures, for a built-in component: its data
// folder is made when its data is first written, holds its data alone, and is listed as having data,
// never as an installed component.
TEST(BuiltInComponentsKeepTheirDataInAFolderOfTheirOwn) {
    Sandbox box(L"builtin-data");
    TestBuiltIn notes(L"testnotes", kNotes);
    const std::wstring &id = notes.id;
    CHECK(IsBuiltInComponent(id) && IsComponentId(id));
    // Nothing is there until something is written; reading finds an empty store.
    componentdata::Request read;
    read.op = componentdata::Request::Op::Read;
    read.component = id;
    componentdata::Answer a = componentdata::Serve(read, false);
    CHECK(a.ok && a.block.table() && a.block.table()->fields.empty());
    CHECK(!Exists(ComponentDir(id)));
    // The Feed page writes its list.
    componentdata::Request write;
    write.op = componentdata::Request::Op::Write;
    write.component = id;
    write.changes = {{L"tasks", false, Tasks({L"Milk", L"Bread"})}};
    const std::string request = componentdata::EncodeRequest(write);
    componentdata::Request decoded;
    CHECK(componentdata::DecodeRequest(request, &decoded) && decoded.component == id);
    a = componentdata::Serve(decoded, false);
    CHECK(a.ok);
    CHECK(Exists(componentdata::StorePath(id)) && !Exists(ComponentAlcPath(id)) && !Exists(ComponentFilePath(id)));
    a = componentdata::Serve(read, false);
    CHECK(a.ok && a.block.table()->Field(L"tasks").table() && a.block.table()->Field(L"tasks").table()->list.size() == 2);
    // The Feed writes only its modules; its backend writes the store and its private block, by the
    // same rules as any component's.
    write.changes = {{L"count", false, Num(3)}};
    CHECK(!componentdata::Serve(write, false).ok);
    componentdata::Write w;
    w.source = componentdata::Source::Backend;
    w.changes = {{L"count", false, Num(3)}};
    CHECK(componentdata::Commit(id, w, false, nullptr, nullptr));
    w.block = componentdata::Block::Private;
    w.changes = {{L"cursor", false, Str(L"77")}};
    CHECK(componentdata::Commit(id, w, false, nullptr, nullptr) && Exists(componentdata::PrivatePath(id)));
    // A picture its backend made.
    std::vector<uint8_t> pixels(4 * 4 * 4, 255);
    const std::vector<uint8_t> file = bitmap::Build(4, 4, pixels.data(), pixels.size());
    const uint64_t picture = data::PictureId(4, 4, file.data() + bitmap::kHeaderBytes, file.size() - bitmap::kHeaderBytes);
    std::wstring why;
    CHECK(componentdata::KeepPicture(id, std::string(file.begin(), file.end()), picture, false, &why));
    CHECK(Exists(componentdata::PicturePath(id, picture)));
    // Listed as having data, with the installed components that have some.
    componentdata::Request list;
    list.op = componentdata::Request::Op::List;
    a = componentdata::Serve(list, false);
    CHECK(a.ok && std::count(a.components.begin(), a.components.end(), id) == 1);
    // Never taken for an installed component: the library lists it once, as built in.
    const std::vector<ComponentEntry> entries = ListComponents();
    CHECK(std::count_if(entries.begin(), entries.end(), [&](const ComponentEntry &e) { return e.id == id; }) == 1);
    CHECK(std::any_of(entries.begin(), entries.end(), [&](const ComponentEntry &e) { return e.id == id && e.builtIn; }));
    // The folder of an installed component that is gone is not made again.
    CHECK(componentdata::MakeDataFolder(L"0123456789abcdef", false) == ERROR_PATH_NOT_FOUND && !Exists(ComponentDir(L"0123456789abcdef")));
    // Events its backend sent are kept between runs of the service, as any component's.
    channels::EventQueue q;
    channels::Event e;
    e.channel = L"test.notes.ticked";
    e.component = id;
    e.value = Str(L"x");
    CHECK(q.Add(e));
    channels::EventQueue back;
    CHECK(channels::EventQueue::FromBlock(q.ToBlock(), &back) && back.Next(L"", L"test.notes.ticked", {}));
    // Its namespace is found as an installed component's is.
    channels::Directory directory;
    directory.Refresh();
    const channels::Directory::Entry *owner = directory.Owner(L"test.notes");
    CHECK(owner && owner->id == id && owner->space.FindAction(L"count"));
    CHECK(directory.Find(id) && directory.Find(L"clock"));
}

// The settings app's previews read a built-in component's data where they read an imported one's: by
// its folder, which is its data folder; the component library draws it with its Feed modules' samples.
TEST(PreviewsShowABuiltInComponentsData) {
    Sandbox box(L"builtin-preview");
    TestBuiltIn notes(L"testpreview", kNotes);
    skin::Skin s;
    CHECK(LoadComponent(notes.id, &s) && s.format2 && s.folder == ComponentDir(notes.id));
    const Value store = Value::Of(std::make_shared<const expr::Table>([] {
        expr::Table t;
        t.fields.emplace(L"tasks", Tasks({L"Kept"}));
        return t;
    }()));
    skin::UsePreviewStores([&](const std::wstring &folder) {
        return folder == ComponentDir(L"testpreview") ? std::make_shared<const Value>(store) : nullptr;
    });
    CHECK(boxes::Words(skin::Resolve(s, {})).find(L"Kept") != std::wstring::npos);
    skin::UsePreviewStores(nullptr);
    CHECK(boxes::Words(skin::Resolve(s, {})).find(L"nothing") != std::wstring::npos);
    s.sampled = true;
    CHECK(boxes::Words(skin::Resolve(s, {})).find(L"Sample task") != std::wstring::npos);
}

// Its backend and frontend scripts come from its source as built in, with nothing beside it, and the
// counts of their crashes are kept against that source.
TEST(BuiltInComponentsRunTheirScriptsFromTheirSources) {
    Sandbox box(L"builtin-scripts");
    TestBuiltIn notes(L"testscripts", kNotes);
    const std::wstring &id = notes.id;
    std::string text;
    alc::Component c;
    std::wstring why;
    CHECK(ComponentSource(id, true, &text, &c, &why) && c.backend && c.frontend);
    std::string source;
    CHECK(BuiltInSource(id, &source) && text == source);
    const std::wstring hash = Sha256Of(text.data(), text.size()).substr(0, 16);
    backend::Run run;
    run.component = id;
    run.directory = ComponentDir(id);
    backend::Script script;
    CHECK(backend::LoadScript(run, true, &script, &why) && script.alc == text && script.modules.empty() && script.hash == hash);
    const front::Script front = front::ReadScript(c, id, ComponentDir(id), true);
    CHECK(front.problem.empty() && front.alc == text && front.modules.empty());
    // The settings app's logs page finds what the service and the lock screen count.
    paths::CreateDirectories(paths::DataDir());
    WriteText(paths::DataDir() + L"\\backend-health.ini", ToUtf8(id + L"=3," + hash + L"\n"));
    WriteText(paths::DataDir() + L"\\frontend-health.ini", ToUtf8(id + L"=3," + front.hash + L"\n"));
    const app::componentlogs::Report r = app::componentlogs::Read(id);
    CHECK(r.backend.disabled && r.backend.strikes == 3 && r.frontend.disabled && r.frontend.strikes == 3);
    // An installed component's are read from its folder as before.
    const std::wstring installed = L"00000000000000ab";
    paths::CreateDirectories(ComponentDir(installed));
    WriteText(ComponentAlcPath(installed), ToUtf8(kNotes));
    std::string installedText;
    CHECK(ComponentSource(installed, true, &installedText) && installedText == source);
    CHECK(!ComponentSource(L"00000000000000ac", true, &installedText));
}

// Its backend runs in its sandbox from its source, and what it writes is kept in its data folder.
TEST(ABuiltInComponentsBackendRunsAndKeepsItsStore) {
    Sandbox box(L"builtin-backend");
    TestBuiltIn notes(L"testbackend", kNotes);
    const std::wstring &id = notes.id;
    std::vector<backend::Message> got;
    backend::Manager::Options o;
    o.locked = false;
    o.trusted = true;
    o.linger = 0.3;
    // A call made while backend.exe starts, below normal priority and slowly where every processor is
    // busy, waits for it here as long as the test does (backend_tests.cpp).
    o.queue = 60;
    backend::Manager m(o, [&](const backend::Message &x) { got.push_back(x); });
    backend::Run run;
    run.component = id;
    run.directory = ComponentDir(id);
    run.instances = {{id, L"i1", L"t1", L"d1", {}, {}}};
    m.Cover({run});
    for (const backend::Message &x : got)
        if (x.kind == backend::Kind::Log && SandboxMissing(x.text)) {
            std::printf("  skipped: the backend's sandbox cannot start here (%ls)\n", x.text.c_str());
            return;
        }
    m.Call(1, id, L"add", {Num(2)}, L"i1");
    const ULONGLONG until = GetTickCount64() + 60000;
    const backend::Message *reply = nullptr;
    while (!reply && GetTickCount64() < until) {
        m.Tick();
        for (const backend::Message &x : got)
            if (x.kind == backend::Kind::Reply && x.id == 1) reply = &x;
        if (!reply) Sleep(10);
    }
    CHECK(reply && reply->ok && reply->values.size() == 1 && reply->values[0].number() == 2);
    // The write that came before the answer, taken as the service takes a backend's.
    const auto write = std::find_if(got.begin(), got.end(), [](const backend::Message &x) { return x.kind == backend::Kind::Write; });
    CHECK(write != got.end());
    if (write != got.end()) {
        componentdata::Write w;
        w.source = componentdata::Source::Backend;
        w.block = write->block == backend::Block::Store ? componentdata::Block::Store : componentdata::Block::Private;
        for (const backend::Change &c : write->changes) w.changes.push_back({c.key, c.remove, c.value});
        Value after;
        CHECK(componentdata::Commit(id, w, false, &after, nullptr) && after.table()->Field(L"count").number() == 2);
        Value kept;
        CHECK(componentdata::ReadBlock(componentdata::StorePath(id), &kept) && kept.table()->Field(L"count").number() == 2);
    }
    m.StopAll();
    const ULONGLONG stop = GetTickCount64() + 10000;
    while (m.Any() && GetTickCount64() < stop) {
        m.Tick();
        Sleep(10);
    }
}

// Its frontend script runs in its sandbox from its source, and what it keeps goes into its data
// folder, made for it.
TEST(ABuiltInComponentsFrontendRunsAndKeepsItsVariables) {
    Sandbox box(L"builtin-frontend");
    TestBuiltIn notes(L"testfrontend", kNotes);
    const std::wstring &id = notes.id;
    skin::Skin s;
    CHECK(LoadComponent(id, &s) && s.format2);
    if (!s.format2) return;
    auto instance = std::make_shared<alc::Instance>(s.format2, std::map<std::wstring, std::wstring>{});
    std::vector<std::wstring> lines;
    front::Screen::Options o;
    o.trusted = false;
    o.log = [&](const std::wstring &, const std::wstring &line, bool) { lines.push_back(line); };
    const front::Placement placement{2, id, ComponentDir(id), L"i1", L"t1", instance, {}};
    CHECK(!Exists(ComponentDir(id)));
    {
        front::Screen screen(o);
        screen.Cover(false, L"", {placement});
        const ULONGLONG until = GetTickCount64() + 20000;
        bool started = false;
        while (!started && GetTickCount64() < until) {
            screen.Tick();
            const Value v = screen.Variables(2);
            started = v.table() && v.table()->Field(L"page").type() == Value::Type::Number && v.table()->Field(L"page").number() == 7;
            if (!started) Sleep(10);
        }
        for (const std::wstring &line : lines)
            if (SandboxMissing(line)) {
                std::printf("  skipped: the frontend's sandbox cannot start here (%ls)\n", line.c_str());
                return;
            }
        CHECK(started);
        screen.End();
    }
    CHECK(Exists(ComponentDir(id) + L"\\keep.data"));
    // The next screen starts from it.
    front::Screen again(o);
    again.Cover(true, L"alt", {placement});
    const Value v = again.Variables(2);
    CHECK(v.table() && v.table()->Field(L"page").number() == 7);
    again.End();
}

// parser builtin --check: a built-in component may keep data and have scripts, but not use the network.
TEST(TheBuiltInCheckRefusesABuiltInComponentThatUsesTheNetwork) {
    TestBuiltIn quiet(L"testquiet", kQuiet);
    TestBuiltIn networked(L"testnetworked", kNetworked);
    bool sawQuiet = false, sawNetworked = false;
    for (const checker::Result &r : checker::CheckBuiltIns()) {
        if (r.path == quiet.id) {
            sawQuiet = true;
            if (!checker::BuiltInIsClean(r))
                for (const checker::Diagnostic &d : r.report.items()) std::printf("  %ls: %ls\n", r.path.c_str(), d.message.c_str());
            CHECK(r.ok() && checker::BuiltInIsClean(r));
        } else if (r.path == networked.id) {
            sawNetworked = true;
            CHECK(!r.ok());
            CHECK(std::any_of(r.report.items().begin(), r.report.items().end(), [](const checker::Diagnostic &d) {
                return d.message.find(L"a built-in component may not use the network yet") != std::wstring::npos &&
                       d.message.find(L"<http> or <websocket>") != std::wstring::npos;
            }));
        } else {
            // The real ones stay clean.
            CHECK(r.ok() && checker::BuiltInIsClean(r));
        }
    }
    CHECK(sawQuiet && sawNetworked);
}
