// The tools around a format 2 component's scripts: the failure lines its logs get and the settings
// app's reading of its logs and last crash (app/src/componentlogs.h), and the parser's development
// session without its window (parser/src/devhost.h) -- the real backend.exe and frontend.exe in their
// sandboxes, made to play the start-up screen, a backend that is down and a machine off the network;
// its <fetch>es, binary bodies and the pictures its backend makes, answered by a stand-in for the
// network, never the network itself.
#include <windows.h>

#include <functional>
#include <string>
#include <vector>

#include "animelogon/alcrender.h"
#include "animelogon/backendhost.h"
#include "animelogon/bitmap.h"
#include "animelogon/componentdata.h"
#include "animelogon/image.h"
#include "animelogon/components.h"
#include "animelogon/paths.h"
#include "animelogon/secure.h"
#include "animelogon/sha256.h"
#include "animelogon/text.h"
#include "boxes.h"
#include "check.h"
#include "componentlogs.h"
#include "devhost.h"
#include "storefeed.h"

using namespace animelogon;

namespace {

std::wstring TempDir(const wchar_t *name) {
    wchar_t temp[MAX_PATH], longer[MAX_PATH];
    GetTempPathW(MAX_PATH, temp);
    const DWORD n = GetLongPathNameW(temp, longer, ARRAYSIZE(longer));
    std::wstring dir = std::wstring(n ? longer : temp) + L"animelogon-devtools-" + name + L"-" + std::to_wstring(GetCurrentProcessId());
    secure::RemoveTree(dir);
    paths::CreateDirectories(dir);
    return dir;
}

void Put(const std::wstring &path, const std::string &text) {
    const size_t slash = path.find_last_of(L'\\');
    paths::CreateDirectories(path.substr(0, slash));
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    DWORD wrote = 0;
    WriteFile(h, text.data(), (DWORD)text.size(), &wrote, nullptr);
    CloseHandle(h);
}

std::string Get(const std::wstring &path) {
    std::vector<uint8_t> bytes;
    return secure::ReadFileBytes(path, &bytes, 1 << 20) ? std::string(bytes.begin(), bytes.end()) : std::string();
}

// --- the development session ---

const char *kServiceComponent = R"(<meta format="2" name="Dev test" author="tests"/>
<feed>
  <text id="name" label="Name" pattern="[a-z]+"/>
  <secret id="token" label="Token"/>
</feed>
<namespace name="dev.test">
  <action name="raw" handler={Service.raw} description="Takes a text"/>
  <event name="out" description="Says what came in"/>
</namespace>
<permissions><http url="https://example.invalid/*" description="Test"/></permissions>
<store>
  <number id="starts" default="0"/>
  <text id="session"/>
  <text id="secret"/>
  <text id="changed" max="200"/>
  <text id="raw"/>
  <toggle id="extra"/>
</store>
<script lang="lua" context="service">
  Store.starts = Store.starts + 1
  Store.session = Session.state
  Store.secret = Secret.token and (Secret.token:read() == "s3cret-value" and "read" or "wrong") or "empty"
  function Service.ping(x) return "pong " .. tostring(x) end
  function Service.get()
    local r, why, detail = fetch("https://example.invalid/data")
    return r and "ok" or why
  end
  onChange(function(object, keys, from) Store.changed = object .. ":" .. from .. ":" .. table.concat(keys, ",") end)
  function Service.raw(text) Store.raw = text; Events.out("got " .. text) return "took " .. text end
  print("started on the " .. Session.state)
</script>
<div><p><button on:click={Service.ping(1)}><span>{Store.starts}</span></button></p></div>
)";

const char *kFrontComponent = R"(<meta format="2" name="Dev front" author="tests"/>
<permissions>
  <system allow="volume" description="Turns the volume to 30%"/>
  <keys key="space" action={bump(10)} description="Counts ten"/>
</permissions>
<var><number id="count" default="0"/></var>
<script lang="lua">
  function bump(n) count = count + (n or 1) end
  function loud() System.setVolume(0.3) end
</script>
<div><p><button on:click={bump()}><span>{count}</span></button></p></div>
)";

const char *kFailingComponent = R"(<meta format="2" name="Dev crash" author="tests"/>
<script lang="lua" context="service">
  error("boom")
</script>
<div><p><span>x</span></p></div>
)";

using Network = std::function<bool(const backend::Message &request, backend::Message *answer)>;

struct Bench {
    std::wstring folder, scratch;
    std::unique_ptr<devtool::DevHost> host;
    Network network;       // answers the requests instead of the network process, when given
    bool missing = false;  // no sandbox can start on this machine

    Bench(const wchar_t *name, const char *alc, bool locked = true, Network stand_in = {}) : network(std::move(stand_in)) {
        folder = TempDir((std::wstring(name) + L"-component").c_str());
        scratch = TempDir((std::wstring(name) + L"-scratch").c_str());
        Put(folder + L"\\component.alc", alc);
        Start(locked);
    }
    void Start(bool locked) {
        devtool::DevHost::Options o;
        o.folder = folder;
        o.scratch = scratch;
        o.user = L"tester";
        o.situation.locked = locked;
        o.network = network;
        host = std::make_unique<devtool::DevHost>(o);
        std::wstring why;
        CHECK(host->Load(&why));
    }
    ~Bench() {
        host.reset();
        secure::RemoveTree(folder);
        secure::RemoveTree(scratch);
    }
    // Ticks until `done` or `seconds`; false when the time ran out (or the sandbox cannot start here).
    bool Until(const std::function<bool()> &done, double seconds = 20) {
        const ULONGLONG until = GetTickCount64() + (ULONGLONG)(seconds * 1000);
        while (GetTickCount64() < until) {
            host->Tick();
            for (const devtool::LogLine &l : host->logs())
                for (const wchar_t *part : {L"creating the", L"restricting the", L"setting the", L"selecting the private"})
                    if (l.text.find(L"could not be started") != std::wstring::npos && l.text.find(part) != std::wstring::npos) missing = true;
            if (missing) return false;
            if (done()) return true;
            Sleep(10);
        }
        return false;
    }
    expr::Value Store(const wchar_t *key) const { return host->store().table() ? host->store().table()->Field(key) : expr::Value(); }
    bool StoreSays(const wchar_t *key, const wchar_t *text) const {
        const expr::Value v = Store(key);
        return v.type() == expr::Value::Type::String && v.string() == text;
    }
    bool Logged(const std::wstring &words) const {
        for (const devtool::LogLine &l : host->logs())
            if (l.text.find(words) != std::wstring::npos) return true;
        return false;
    }
    // Presses a button that calls the backend; the call's record once it is answered.
    const devtool::CallRecord *Call(const wchar_t *function, std::vector<expr::Value> args = {}) {
        press::Outcome o;
        o.call.function = function;
        o.call.args = std::move(args);
        o.button = L"b1";
        host->Press(o);
        const uint64_t seq = host->calls().back().seq;
        Until([&] { return host->calls().back().seq == seq && host->calls().back().ended >= 0; }, 15);
        return host->calls().empty() ? nullptr : &host->calls().back();
    }
};

// A PNG of w x h, its colours running across it.
std::string Png(int w, int h) {
    std::vector<uint8_t> bgra((size_t)w * h * 4);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            uint8_t *px = &bgra[((size_t)y * w + x) * 4];
            px[0] = (uint8_t)(x * 255 / w), px[1] = (uint8_t)(y * 255 / h), px[2] = 128, px[3] = 255;
        }
    std::vector<uint8_t> png;
    std::wstring why;
    image::EncodePng(w, h, bgra.data(), bgra.size(), &png, &why);
    return std::string(png.begin(), png.end());
}

// A stand-in for the network, as fetcher.exe answers: the weather of the city the address names, and a
// picture, as bytes when it is asked for them.
Network StandIn(const std::string &png, std::vector<std::wstring> *asked) {
    return [png, asked](const backend::Message &request, backend::Message *answer) {
        if (asked) asked->push_back(request.text);
        bool binary = false;
        if (!request.values.empty() && request.values[0].table()) binary = request.values[0].table()->Field(L"binary").truthy();
        auto res = std::make_shared<expr::Table>();
        res->fields[L"ok"] = expr::Value::Boolean(true);
        res->fields[L"status"] = expr::Value::Number(200);
        res->fields[L"headers"] = expr::Value::Of(std::make_shared<expr::Table>());
        res->fields[L"url"] = expr::Value::String(request.text);
        std::string body;
        if (request.text.find(L"/pic.png") != std::wstring::npos) body = png;
        else if (request.text.find(L"city=b") != std::wstring::npos) body = R"({"current":{"t":22}})";
        else body = R"({"current":{"t":11}})";
        answer->kind = backend::Kind::Fetched;
        if (binary) answer->bytes = body;
        else res->fields[L"body"] = expr::Value::String(FromUtf8(body));
        answer->values = {expr::Value::Of(std::move(res))};
        return true;
    };
}

const char *kSourcesComponent = R"(<meta format="2" name="Dev sources" author="tests"/>
<settings><text id="city" label="City" default="a"/></settings>
<permissions><http url="https://example.invalid/*" description="Test"/></permissions>
<var>
  <fetch id="wx" type="json" every="5m" url="https://example.invalid/wx?city={Settings.city}"/>
  <fetch id="pic" type="image" every="5m" size="64" url="https://example.invalid/pic.png"/>
</var>
<div>
  <p><span>{wx and wx.current.t or "none"}</span></p>
  <p><img src={pic and pic.picture} style="height: 2em"/></p>
</div>
)";

const char *kBinaryComponent = R"(<meta format="2" name="Dev binary" author="tests"/>
<permissions><http url="https://example.invalid/*" description="Test"/></permissions>
<store><text id="cover"/></store>
<script lang="lua" context="service">
  function Service.get()
    local r, why = fetch("https://example.invalid/pic.png", {binary = true})
    if not r then return nil, why end
    Store.cover = picture(r.body, 32)
    return #r.body
  end
</script>
<div><img src={Store.cover} style="height: 2em"/></div>
)";

#define SKIP_WITHOUT_SANDBOX(b)                                                   \
    if ((b).missing) {                                                            \
        std::printf("  skipped: no sandbox can start here\n");                    \
        return;                                                                   \
    }

}  // namespace

// --- the lines the settings app reads back ----------------------------------------------------

TEST(FailureLinesAreWrittenAndReadBackAlike) {
    CHECK(backend::FailureLine(L"backend", 2, L"a call was not answered within 10 seconds") ==
          L"backend failure (2 in a row): a call was not answered within 10 seconds");
    CHECK(backend::FailureLine(L"frontend", 0, L"ended (0x00000001)") == L"frontend failure: ended (0x00000001)");
    backend::LoggedFailure f;
    CHECK(backend::ReadFailureLine(L"2026-11-30 10:12:03.456  backend failure (2 in a row): it ended (0xC0000005)\r", &f));
    CHECK(f.when == L"2026-11-30 10:12:03.456" && f.side == L"backend" && f.inRow == 2 && f.why == L"it ended (0xC0000005)");
    CHECK(backend::ReadFailureLine(L"2026-11-30 10:12:03.456  frontend failure: ran past its budget", &f));
    CHECK(f.side == L"frontend" && f.inRow == 0 && f.why == L"ran past its budget");
    // Anything else is not one: a script's own words, another shape, a count that is not one.
    CHECK(!backend::ReadFailureLine(L"2026-11-30 10:12:03.456  failure: printed by a script", &f));
    CHECK(!backend::ReadFailureLine(L"2026-11-30 10:12:03.456  backend failures: x", &f));
    CHECK(!backend::ReadFailureLine(L"2026-11-30 10:12:03.456  backend failure (two in a row): x", &f));
    CHECK(!backend::ReadFailureLine(L"backend failure: x", &f));
    CHECK(!backend::ReadFailureLine(L"2026-11-3x 10:12:03.456  backend failure: x", &f));
    CHECK(!backend::ReadFailureLine(L"2026-11-30 10:12:03.456 backend failure: x", &f));
}

TEST(ComponentLogsShowTheirNewestLines) {
    bool trimmed = true;
    CHECK(app::componentlogs::LastLines("", 5, &trimmed).empty() && !trimmed);
    CHECK((app::componentlogs::LastLines("a\r\nb\nc", 2, &trimmed) == std::vector<std::wstring>{L"b", L"c"}) && trimmed);
    CHECK((app::componentlogs::LastLines("a\r\nb\r\n", 5, &trimmed) == std::vector<std::wstring>{L"a", L"b"}) && !trimmed);
    CHECK((app::componentlogs::LastLines("\xe4\xbd\xa0\xe5\xa5\xbd\n", 5, nullptr) == std::vector<std::wstring>{L"\u4f60\u597d"}));
    std::vector<std::wstring> lines = {L"2026-11-30 09:00:00.000  backend failure: first", L"2026-11-30 09:00:01.000  print",
                                       L"2026-11-30 09:00:02.000  backend failure (2 in a row): second", L"2026-11-30 09:00:03.000  backend ended"};
    backend::LoggedFailure f;
    CHECK(app::componentlogs::LastFailure(lines, &f) && f.why == L"second" && f.inRow == 2);
    lines.erase(lines.begin(), lines.begin() + 3);
    CHECK(!app::componentlogs::LastFailure(lines, &f));
}

TEST(ComponentLogsReadTheOneBeforeAndStartAtALine) {
    const std::wstring dir = TempDir(L"logread");
    const std::wstring file = dir + L"\\c.log";
    bool unreadable = true, cut = true;
    CHECK(app::componentlogs::ReadLogBytes(file, 1024, &unreadable, &cut).empty() && !unreadable && !cut);
    Put(file + L".old", "old1\r\nold2\r\n");
    Put(file, "new1\r\n");
    CHECK(app::componentlogs::ReadLogBytes(file, 1024, &unreadable, &cut) == "old1\r\nold2\r\nnew1\r\n" && !cut);
    // Room for the newest file and the last line of the one before, exactly.
    CHECK(app::componentlogs::ReadLogBytes(file, 12, &unreadable, &cut) == "old2\r\nnew1\r\n" && cut);
    // Room that begins in the middle of a line leaves that line out.
    CHECK(app::componentlogs::ReadLogBytes(file, 10, &unreadable, &cut) == "new1\r\n" && cut);
    Put(file, "a long first line\r\nlast\r\n");
    CHECK(app::componentlogs::ReadLogBytes(file, 8, &unreadable, &cut) == "last\r\n" && cut);
    secure::RemoveTree(dir);
}

TEST(ComponentLogsFindTheLastCrashAndWhatTheHealthFilesCount) {
    const std::wstring box = TempDir(L"logsandbox");
    paths::UseSandbox(box + L"\\");
    struct Leave {
        std::wstring dir;
        ~Leave() {
            paths::UseSandbox(L"");
            secure::RemoveTree(dir);
        }
    } leave{box};
    const std::wstring id = L"0123456789abcdef";
    const std::string alc = R"(<meta format="2" name="Logged"/>
<script lang="lua" context="service">print("hi")</script>
<script lang="lua">x = 1</script>
<div><p><span>{x}</span></p></div>
)";
    Put(ComponentAlcPath(id), alc);
    Put(paths::UserDataDir() + L"\\backends\\" + id + L".log",
        "2026-11-30 09:00:00.000  backend started\r\n2026-11-30 09:00:05.000  backend failure: a call was not answered within 10 seconds\r\n");
    Put(paths::LogDir() + L"\\backends\\" + id + L".log",
        "2026-11-30 10:00:00.000  backend failure (3 in a row): it ended (0xC0000005)\r\n2026-11-30 10:00:01.000  failure: printed by the script\r\n");
    Put(paths::LogDir() + L"\\frontends\\" + id + L".log", "2026-11-30 08:00:00.000  frontend failure (1 in a row): ended (0x00000001)\r\n");
    const std::string hash = ToUtf8(Sha256Of(alc.data(), alc.size()).substr(0, 16));
    Put(paths::DataDir() + L"\\backend-health.ini", ToUtf8(id) + "=3," + hash + "\n");
    Put(paths::DataDir() + L"\\frontend-health.ini", ToUtf8(id) + "=3,0000000000000000\n");
    const app::componentlogs::Report r = app::componentlogs::Read(id);
    CHECK(r.logs.size() == 3);
    if (r.logs.size() == 3) {
        CHECK(r.logs[0].side == app::componentlogs::Side::Locked && r.logs[0].lines.size() == 2 && !r.logs[0].trimmed);
        CHECK(r.logs[1].side == app::componentlogs::Side::Startup && r.logs[2].side == app::componentlogs::Side::Frontend);
    }
    // The newest failure line of the three, never a script's line that only looks like one.
    CHECK(r.crashed && r.crashSide == app::componentlogs::Side::Startup && r.crash.why == L"it ended (0xC0000005)" && r.crash.inRow == 3);
    // Three in a row of the component as it is now keeps it from starting; three of an older one do not.
    CHECK(r.backend.strikes == 3 && r.backend.disabled);
    CHECK(r.frontend.strikes == 3 && !r.frontend.disabled);
    // Nothing for a built-in component, an id that is not one, or a component not there.
    CHECK(app::componentlogs::Read(L"clock").logs.empty());
    CHECK(app::componentlogs::Read(L"..\\x").logs.empty());
    CHECK(app::componentlogs::Read(L"fedcba9876543210").logs.empty());
}

TEST(HealthSaysHowManyInARow) {
    const std::wstring dir = TempDir(L"health");
    backend::Health h(dir + L"\\h.ini", false);
    h.Load();
    std::wstring hash;
    CHECK(h.Strikes(L"c", &hash) == 0 && hash.empty());
    h.Strike(L"c", L"abc");
    h.Strike(L"c", L"abc");
    CHECK(h.Strikes(L"c", &hash) == 2 && hash == L"abc");
    secure::RemoveTree(dir);
}

// --- the development session's screen ----------------------------------------------------------

TEST(DevSessionRunsTheBackendAndTimesItsCalls) {
    Bench b(L"calls", kServiceComponent);
    const bool up = b.Until([&] { return b.host->ready(); });
    SKIP_WITHOUT_SANDBOX(b);
    CHECK(up);
    CHECK(b.Until([&] { return b.StoreSays(L"session", L"locked"); }));
    CHECK(b.Store(L"starts").number() == 1);
    CHECK(b.Logged(L"started on the locked"));
    // A button's call: pending until it is answered, then its answer and how long it took.
    press::Outcome o;
    o.call.function = L"ping";
    o.call.args = {expr::Value::Number(7)};
    o.button = L"b1";
    b.host->Press(o);
    CHECK(b.host->pending() == std::vector<std::wstring>{L"b1"});
    CHECK(b.Until([&] { return b.host->calls().back().ended >= 0; }));
    const devtool::CallRecord &call = b.host->calls().back();
    CHECK(call.ok && call.answer == L"\"pong 7\"" && call.function == L"ping" && call.args == L"7" && call.ended >= call.started);
    CHECK(b.host->pending().empty());
    // The machine off the network: each request fails, and is listed with why.
    devtool::Situation s = b.host->situation();
    s.networkOff = true;
    b.host->SetSituation(s);
    CHECK(b.host->data().network.state == data::NetworkState::None);
    const devtool::CallRecord *got = b.Call(L"get");
    CHECK(got && got->ok && got->answer == L"\"failed\"");
    CHECK(!b.host->requests().empty());
    if (!b.host->requests().empty()) {
        const devtool::RequestRecord &r = b.host->requests().back();
        CHECK(r.kind == L"fetch" && r.method == L"GET" && r.url == L"https://example.invalid/data" && r.outcome == L"failed");
        CHECK(r.detail.find(L"network is off") != std::wstring::npos && r.ended >= r.started);
    }
}

TEST(DevSessionPlaysTheStartupScreenAndABackendThatIsDown) {
    Bench b(L"startup", kServiceComponent, false);
    b.Until([&] { return b.host->ready(); });
    SKIP_WITHOUT_SANDBOX(b);
    CHECK(b.Until([&] { return b.StoreSays(L"session", L"startup"); }));
    // On the start-up screen fetch answers offline at once, inside the backend: nothing is requested.
    const devtool::CallRecord *got = b.Call(L"get");
    CHECK(got && got->ok && got->answer == L"\"offline\"");
    CHECK(b.host->requests().empty());
    // The backend down: not run, service.ready false, a call answered at once.
    devtool::Situation s = b.host->situation();
    s.backendDown = true;
    b.host->SetSituation(s);
    CHECK(!b.host->ready());
    got = b.Call(L"ping");
    CHECK(got && !got->ok && got->answer == L"unavailable");
    // Back up, as another lock screen's: a backend of its own starts.
    s.backendDown = false;
    s.locked = true;
    b.host->SetSituation(s);
    CHECK(b.Until([&] { return b.host->ready() && b.StoreSays(L"session", L"locked"); }));
}

TEST(DevSessionFillsInTheFeedPushesAndKeepsItsOwnSecrets) {
    Bench b(L"feed", kServiceComponent);
    b.Until([&] { return b.host->ready(); });
    SKIP_WITHOUT_SANDBOX(b);
    CHECK(b.Until([&] { return b.StoreSays(L"secret", L"empty"); }));
    // The Feed page's rules: the module's pattern, and only modules.
    std::wstring why;
    CHECK(!b.host->WriteFeed(L"name", expr::Value::String(L"ABC"), &why) && !why.empty());
    CHECK(!b.host->WriteFeed(L"other", expr::Value::String(L"x"), &why));
    CHECK(b.host->WriteFeed(L"name", expr::Value::String(L"abc"), &why));
    CHECK(b.StoreSays(L"name", L"abc"));
    CHECK(b.Until([&] { return b.StoreSays(L"changed", L"Feed:page:name"); }));
    // An action of its namespace, called as a program would: its handler takes the text and sends an event.
    CHECK(b.host->CallAction(L"raw", L"hi", &why));
    CHECK(b.Until([&] { return b.StoreSays(L"raw", L"hi") && b.Logged(L"sent out: \"got hi\""); }));
    CHECK(!b.host->CallAction(L"out", L"x", &why));
    // A store edit as far as a backend could write one; the backend hears of it as a Feed change.
    auto edited = std::make_shared<expr::Table>(*b.host->store().table());
    edited->fields[L"extra"] = expr::Value::Boolean(true);
    CHECK(b.host->SetBlock(componentdata::Block::Store, expr::Value::Of(edited), &why));
    CHECK(b.Until([&] { return b.StoreSays(L"changed", L"Store:page:extra"); }));
    // A secret for development: in the tool's folder only, protected, and the backend reads its value.
    CHECK(b.host->SetSecret(L"token", L"s3cret-value", &why));
    CHECK(b.host->FilledSecrets() == std::vector<std::wstring>{L"token"});
    const std::string kept = Get(b.scratch + L"\\secrets.data");
    CHECK(!kept.empty() && kept.find("s3cret") == std::string::npos);
    CHECK(!b.host->SetSecret(L"nothing", L"x", &why));
    b.host->Restart(false);
    CHECK(b.Until([&] { return b.StoreSays(L"secret", L"read"); }));
    // Emptied, as for a component just installed: the backend starts again from nothing.
    b.host->EmptyStore();
    CHECK(b.host->store().table() && b.host->store().table()->fields.empty());
    CHECK(b.Until([&] { return b.host->ready() && b.Store(L"starts").number() == 1; }));
    // The store and the secret are there the next time the tool is started.
    b.Start(true);
    CHECK(b.host->FilledSecrets() == std::vector<std::wstring>{L"token"});
    CHECK(b.Store(L"starts").number() >= 1);
}

TEST(DevSessionCountsCrashesAsAnimeLogonDoes) {
    Bench b(L"crash", kFailingComponent);
    CHECK(b.Until([&] { return b.Logged(L"backend failure (1 in a row): its script could not start"); }));
    SKIP_WITHOUT_SANDBOX(b);
    b.host->Restart(false);
    CHECK(b.Until([&] { return b.Logged(L"backend failure (2 in a row)"); }));
    b.host->Restart(false);
    CHECK(b.Until([&] { return b.Logged(L"backend failure (3 in a row)"); }));
    b.host->Restart(false);
    CHECK(b.Logged(L"the backend is not started: it crashed or ran too long three times in a row"));
    // Restart, forgetting the count: it starts (and fails) again, the first in a row.
    b.host->Restart(true);
    const size_t before = b.host->logs().size();
    CHECK(b.Until([&] {
        for (size_t i = before; i < b.host->logs().size(); ++i)
            if (b.host->logs()[i].text.find(L"backend failure (1 in a row)") != std::wstring::npos) return true;
        return false;
    }));
}

TEST(DevSessionRunsTheFrontendAndGivesItTheOneKey) {
    Bench b(L"front", kFrontComponent);
    const auto count = [&] {
        const expr::Value v = b.host->variables();
        return v.table() ? v.table()->Field(L"count").number() : -1.0;
    };
    CHECK(b.Until([&] { return count() == 0 && !b.host->Keys().empty(); }));
    SKIP_WITHOUT_SANDBOX(b);
    press::Outcome o;
    o.call.function = L"bump";
    o.call.script = true;
    b.host->Press(o);
    CHECK(b.Until([&] { return count() == 1; }));
    // The one key this time goes to the script; the next would wake the screen.
    b.host->Key(VK_SPACE);
    CHECK(b.host->keySpent());
    CHECK(b.Until([&] { return count() == 11; }));
    b.host->Key(VK_SPACE);
    CHECK(b.Logged(L"a key after the one a component took"));
    // An action it names is played on the sample data.
    o.call.function = L"loud";
    b.host->Press(o);
    CHECK(b.Until([&] { return b.host->data().system.volume > 0.29f && b.host->data().system.volume < 0.31f; }));
    // Up again: the key is there to take again, and what it kept comes back.
    b.host->Restart(false);
    CHECK(!b.host->keySpent());
    CHECK(count() == 11);
}

TEST(DevSessionRunsItsFetchesAndDrawsTheirPictures) {
    // Under a sandbox of AnimeLogon's data, which nothing here may touch.
    const std::wstring box = TempDir(L"sources-box");
    secure::RemoveTree(box);
    paths::UseSandbox(box + L"\\");
    struct Leave {
        std::wstring dir;
        ~Leave() {
            paths::UseSandbox(L"");
            secure::RemoveTree(dir);
        }
    } leave{box};
    const std::string png = Png(120, 60);
    std::vector<std::wstring> asked;
    {
        Bench b(L"sources", kSourcesComponent, true, StandIn(png, &asked));
        // Fetches alone, no script: a backend all the same on a lock screen.
        const auto entry = [&](const wchar_t *source) {
            const expr::Value v = alc::StoreView(b.host->store(), b.host->PlacementKeys());
            return v.table() ? v.table()->Field(source) : expr::Value();
        };
        const auto temp = [&] {
            const expr::Value wx = entry(L"wx");
            const expr::Value current = wx.table() && wx.table()->Field(L"value").table() ? wx.table()->Field(L"value").table()->Field(L"current") : expr::Value();
            return current.table() ? current.table()->Field(L"t").number() : 0.0;
        };
        const auto pictureName = [&] {
            const expr::Value pic = b.Store(L"pic");
            const expr::Value value = pic.table() ? pic.table()->Field(L"value") : expr::Value();
            const expr::Value name = value.table() ? value.table()->Field(L"picture") : expr::Value();
            return name.type() == expr::Value::Type::String ? name.string() : std::wstring();
        };
        const bool fetched = b.Until([&] { return temp() == 11 && !pictureName().empty(); });
        SKIP_WITHOUT_SANDBOX(b);
        CHECK(fetched);
        CHECK(b.host->ready());
        // Each <fetch>'s request listed, with its size, the picture's as bytes.
        bool wx = false, pic = false;
        for (const devtool::RequestRecord &r : b.host->requests()) {
            if (r.source == L"wx")
                wx = r.outcome == L"ok" && r.status == 200 && !r.binary && r.bytes == 20 && r.url == L"https://example.invalid/wx?city=a";
            if (r.source == L"pic") pic = r.outcome == L"ok" && r.binary && r.bytes == png.size();
        }
        CHECK(wx && pic);
        // How the fetch went beside its value; the setting keeps an entry of its own.
        const expr::Value kept = entry(L"wx");
        CHECK(kept.table() && kept.table()->Field(L"updated").number() > 0 && kept.table()->Field(L"checked").number() > 0);
        CHECK(b.host->PlacementKeys().size() == 1);
        // What a picture of it waits for: the first request of each <fetch>, both ended now.
        std::vector<std::wstring> waiting;
        double since = -1;
        CHECK(b.host->FirstFetchesDone(&waiting, &since) && waiting.empty() && since >= 0 && since < 60);
        // The picture, kept in the tool's folder with the service's reader, and drawn from there.
        size_t count = 0;
        uint64_t pixels = 0;
        b.host->PictureStats(&count, &pixels);
        CHECK(count == 1 && pixels == 64ull * 32);
        const std::wstring name = pictureName();
        std::wstring pictureWhy;
        data::Picture loaded;
        CHECK(name.size() == 24 && componentdata::LoadPictureFrom(b.host->picturesDir(), _wcstoui64(name.c_str() + 8, nullptr, 16), &loaded, &pictureWhy));
        CHECK(loaded.width == 64 && loaded.height == 32);
        StorePictures files;
        files.SetLoader([dir = b.host->picturesDir()](const std::wstring &, uint64_t id, data::Picture *out, std::wstring *why) {
            return componentdata::LoadPictureFrom(dir, id, out, why);
        });
        const auto shown = files.For(b.host->id(), b.host->store());
        CHECK(shown && shown->count(name) == 1);
        const auto drawnWith = [&](const std::shared_ptr<const StorePictures::Map> &pictures) {
            alc::Moment m;
            m.locked = true;
            m.store = &b.host->store();
            m.pictures = pictures.get();
            return b.host->instance()->Render(m);
        };
        skin::Resolved drawn = drawnWith(shown);
        CHECK(drawn.pictures.count(name) == 1);
        CHECK(!boxes::All(drawn, L"span").empty() && boxes::TextOf(*boxes::All(drawn, L"span")[0]) == L"11");
        // Another value of the setting: its own entry, which this placement now shows.
        std::wstring why;
        CHECK(b.host->SetValue(L"city", L"b", &why));
        // Its address names the setting: the first request at the new address is waited for again.
        CHECK(!b.host->FirstFetchesDone(&waiting, &since) && waiting == std::vector<std::wstring>{L"wx"});
        CHECK(b.Until([&] { return temp() == 22; }));
        CHECK(b.Until([&] { return b.host->FirstFetchesDone(&waiting, &since); }));
        const expr::Value both = b.Store(L"wx");
        CHECK(both.table() && both.table()->fields.size() == 2);
        drawn = drawnWith(shown);
        CHECK(!boxes::All(drawn, L"span").empty() && boxes::TextOf(*boxes::All(drawn, L"span")[0]) == L"22");
        // The start-up screen starts nothing for fetches alone, and asks nothing.
        const size_t before = asked.size();
        devtool::Situation startup = b.host->situation();
        startup.locked = false;
        b.host->SetSituation(startup);
        CHECK(b.Logged(L"<fetch> alone runs only on a lock screen"));
        for (int i = 0; i < 100; ++i) {
            b.host->Tick();
            Sleep(10);
        }
        CHECK(!b.host->ready() && asked.size() == before);
    }
    // Nothing of AnimeLogon's own data was made.
    CHECK(GetFileAttributesW((box + L"\\ProgramData").c_str()) == INVALID_FILE_ATTRIBUTES);
    CHECK(GetFileAttributesW((box + L"\\LocalAppData").c_str()) == INVALID_FILE_ATTRIBUTES);
}

TEST(DevSessionRelaysBinaryBodiesAndKeepsWhatTheBackendMakes) {
    const std::string png = Png(80, 40);
    Bench b(L"binary", kBinaryComponent, true, StandIn(png, nullptr));
    const bool up = b.Until([&] { return b.host->ready(); });
    SKIP_WITHOUT_SANDBOX(b);
    CHECK(up);
    const devtool::CallRecord *got = b.Call(L"get");
    CHECK(got && got->ok && got->answer == std::to_wstring(png.size()));
    CHECK(!b.host->requests().empty());
    if (!b.host->requests().empty()) {
        const devtool::RequestRecord &r = b.host->requests().back();
        CHECK(r.binary && r.bytes == png.size() && r.outcome == L"ok" && r.source.empty());
    }
    CHECK(b.Until([&] { return b.Store(L"cover").type() == expr::Value::Type::String; }));
    size_t count = 0;
    b.host->PictureStats(&count, nullptr);
    CHECK(count == 1);
    // Emptied: the pictures go with the store.
    b.host->EmptyStore();
    b.host->PictureStats(&count, nullptr);
    CHECK(count == 0);
}

TEST(DevSessionKeepsPicturesWithinTheServicesLimits) {
    const std::wstring dir = TempDir(L"picture-limits");
    const auto picture = [](uint8_t shade, std::string *bytes) {
        std::vector<uint8_t> bgra = {shade, shade, shade, 255};
        const std::vector<uint8_t> file = bitmap::BuildPremultiplied(1, 1, bgra.data(), bgra.size());
        bytes->assign(file.begin(), file.end());
        return data::PictureId(1, 1, file.data() + bitmap::kHeaderBytes, 4);
    };
    const expr::Value none = componentdata::EmptyBlock();
    std::wstring why;
    std::string bytes;
    for (int i = 0; i < (int)componentdata::kMaxPictures; ++i) {
        const uint64_t id = picture((uint8_t)i, &bytes);
        CHECK(componentdata::KeepPictureIn(dir, bytes, id, none, none, &why));
    }
    // One more: those nothing names are too new to let go, so it is refused, as the service refuses it.
    const uint64_t extra = picture(200, &bytes);
    CHECK(!componentdata::KeepPictureIn(dir, bytes, extra, none, none, &why) && why.find(L"at most") != std::wstring::npos);
    // Not the id it says, or not a picture: refused.
    CHECK(!componentdata::KeepPictureIn(dir, bytes, extra + 1, none, none, &why));
    CHECK(!componentdata::KeepPictureIn(dir, bytes.substr(0, 40), extra, none, none, &why));
    size_t count = 0;
    componentdata::PicturesKeptIn(dir, &count, nullptr);
    CHECK(count == componentdata::kMaxPictures);
    // Let go once old enough, unless the store names it.
    const uint64_t first = picture(0, &bytes);
    auto named = std::make_shared<expr::Table>();
    named->fields[L"pic"] = expr::Value::String(alc::DataPictureValue(L"picture", first));
    componentdata::CollectPicturesIn(dir, expr::Value::Of(named), none, 0);
    componentdata::PicturesKeptIn(dir, &count, nullptr);
    CHECK(count == 1);
    data::Picture loaded;
    CHECK(componentdata::LoadPictureFrom(dir, first, &loaded, &why) && loaded.id == first);
    CHECK(!componentdata::LoadPictureFrom(dir, extra, &loaded, &why));
    secure::RemoveTree(dir);
}
