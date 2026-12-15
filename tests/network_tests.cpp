// Components' network: the list of addresses and its rules (netallow.h, the Public Suffix List), the
// Feed's secret and host modules, the secrets the service keeps and gives a backend (Secret.<id>), the
// policy the network process is given and what it checks of a request before sending it, fetch and
// ws.connect in a backend, and the network process refusing to run outside its sandbox.
#include "check.h"

#include <windows.h>

#include <memory>
#include <set>
#include <string>
#include <vector>

#include "animelogon/alc.h"
#include "animelogon/backendruntime.h"
#include "animelogon/backendwire.h"
#include "animelogon/capabilities.h"
#include "animelogon/componentdata.h"
#include "animelogon/components.h"
#include "animelogon/netallow.h"
#include "animelogon/netclient.h"
#include "animelogon/netpolicy.h"
#include "animelogon/paths.h"
#include "animelogon/psl.h"
#include "animelogon/secure.h"
#include "animelogon/settings.h"
#include "animelogon/text.h"

using namespace animelogon;
using backend::Kind;
using backend::Message;
namespace na = animelogon::netallow;
namespace net = animelogon::backend::net;

namespace {

expr::Value Str(const wchar_t *s) { return expr::Value::String(s); }
expr::Value Record(std::initializer_list<std::pair<const wchar_t *, expr::Value>> fields) {
    auto t = std::make_shared<expr::Table>();
    for (const auto &[k, v] : fields) t->fields[k] = v;
    return expr::Value::Of(std::move(t));
}

bool Entry(const wchar_t *text, na::Pattern *out = nullptr) {
    na::Pattern p;
    return na::ParsePattern(text, &p) && na::Admissible(p) && (!out || (*out = p, true));
}
bool Refused(const wchar_t *text, const wchar_t *words) {
    na::Pattern p;
    std::wstring why;
    const bool ok = na::ParsePattern(text, &p, &why) && na::Admissible(p, &why);
    if (!ok && why.find(words) == std::wstring::npos) std::printf("  %ls: %ls\n", text, why.c_str());
    return !ok && why.find(words) != std::wstring::npos;
}
bool Hits(const wchar_t *pattern, const wchar_t *url) {
    na::Pattern p;
    na::Url u;
    return na::ParsePattern(pattern, &p) && na::ParseUrl(url, &u) && na::Matches(p, u);
}

const std::wstring kMeta = L"<meta format=\"2\" name=\"Net\" author=\"t\"/>\n";

bool Read(const std::wstring &text, alc::Component *c, std::wstring *why) { return alc::Parse(ToUtf8(text), c, why); }

const wchar_t kHome[] = LR"(<meta format="2" name="Home" author="t"/>
<feed>
  <host id="ha" label="Home Assistant address" schemes="http https"/>
  <secret id="token" label="Access token"/>
  <secret id="key" label="Weather key" pattern="[a-z0-9]+"/>
</feed>
<permissions>
  <http url="https://api.weather.example/v2/*" description="The forecast"/>
  <http url="https://*.cdn.example/*" description="Pictures"/>
  <http url="http://192.168.1.20:8080/*" description="The printer"/>
  <http host={Feed.ha} description="Your Home Assistant"/>
</permissions>
<script lang="lua" context="service">
</script>
<div><p><span>x</span></p></div>
)";

// A runtime driven by hand, as backend_tests.cpp drives one.
struct Bench {
    std::vector<Message> sent;
    double now = 100.0;
    backend::Runtime runtime{[this](const Message &m) { sent.push_back(m); }, [this] { return now; }};

    bool Start(const std::string &source, bool network, bool locked = true, backend::SecretValues secrets = {}) {
        Message m;
        m.kind = Kind::Start;
        m.component = L"c1";
        m.source = source;
        m.line = 1;
        m.instructions = 2'000'000;
        m.memory = 32ull * 1024 * 1024;
        m.locked = locked;
        m.network = network;
        m.secrets = std::move(secrets);
        return runtime.Start(m);
    }
    void Call(uint64_t id, const wchar_t *function) {
        Message m;
        m.kind = Kind::Call;
        m.id = id;
        m.function = function;
        runtime.Take(m);
    }
    std::vector<Message> Of(Kind kind) const {
        std::vector<Message> out;
        for (const Message &m : sent)
            if (m.kind == kind) out.push_back(m);
        return out;
    }
    const Message *Reply(uint64_t id) const {
        for (const Message &m : sent)
            if (m.kind == Kind::Reply && m.id == id) return &m;
        return nullptr;
    }
    std::wstring Stored(const wchar_t *key) const {
        const expr::Table *t = runtime.Snapshot(backend::Block::Store).table();
        const auto it = t ? t->fields.find(key) : decltype(t->fields.end()){};
        if (!t || it == t->fields.end()) return L"<nil>";
        return it->second.type() == expr::Value::Type::String ? it->second.string() : expr::ToText(it->second);
    }
};

}  // namespace

// --- the Public Suffix List and the list's rules ------------------------------------------------

TEST(NetworkPublicSuffixesAreTheListsOwn) {
    CHECK(psl::IsPublicSuffix(L"com") && psl::IsPublicSuffix(L"co.uk") && psl::IsPublicSuffix(L"github.io"));
    CHECK(!psl::IsPublicSuffix(L"example.com") && !psl::IsPublicSuffix(L"foo.github.io") && !psl::IsPublicSuffix(L"api.example.com"));
    // A name no rule names is one by the default rule; a wildcard rule and its exception.
    CHECK(psl::IsPublicSuffix(L"local") && !psl::IsPublicSuffix(L"homeassistant.local"));
    CHECK(psl::IsPublicSuffix(L"ck") && psl::IsPublicSuffix(L"anything.ck") && !psl::IsPublicSuffix(L"www.ck"));
    // A rule written in Unicode is matched in its ASCII form.
    CHECK(psl::IsPublicSuffix(L"xn--55qx5d.cn"));  // 公司.cn
}

TEST(NetworkEntriesKeepToTheRules) {
    na::Pattern p;
    CHECK(Entry(L"https://*.example.com/*", &p) && p.wildcard && p.host == L"example.com" && !p.lan);
    CHECK(Entry(L"https://*.api.example.com/v1/*") && Entry(L"https://*.foo.github.io/*") && Entry(L"wss://stream.example.com/socket"));
    CHECK(Entry(L"https://api.example.com", &p) && p.path == L"/*");
    CHECK(Refused(L"https://*.com/*", L"public suffix") && Refused(L"https://*.co.uk/*", L"public suffix"));
    CHECK(Refused(L"https://*.github.io/*", L"public suffix") && Refused(L"http://*.local/*", L"public suffix"));
    CHECK(Refused(L"https://a*.example.com/*", L"leftmost label") && Refused(L"https://api.*.example.com/*", L"leftmost label"));
    CHECK(Refused(L"https://*/*", L"leftmost label") && Refused(L"https://*.1.2.3.4/*", L"without a wildcard"));
    CHECK(Refused(L"ftp://example.com/*", L"starts with") && Refused(L"example.com/*", L"starts with"));
    CHECK(Refused(L"https://example.com/a?b=1", L"no query") && Refused(L"https://user:pw@example.com/", L"user name"));
    CHECK(Refused(L"https://example.com/a/../b", L". or ..") && Refused(L"https://example.com:99999/", L"port"));
    // The local network, written whole.
    CHECK(Entry(L"http://homeassistant.local:8123/*", &p) && p.lan && p.port == 8123);
    CHECK(Entry(L"http://192.168.1.10/*", &p) && p.lan && p.ip && Entry(L"https://8.8.8.8/*", &p) && !p.lan);
    CHECK(Entry(L"http://[fe80::1]:80/*", &p) && p.lan && p.ipv6 && Entry(L"http://nas/*", &p) && p.lan);
}

TEST(NetworkRequestsMatchTheirEntries) {
    CHECK(Hits(L"https://*.example.com/*", L"https://a.example.com/x") && Hits(L"https://*.example.com/*", L"https://a.b.example.com/"));
    CHECK(!Hits(L"https://*.example.com/*", L"https://example.com/x") && !Hits(L"https://*.example.com/*", L"https://badexample.com/"));
    CHECK(Hits(L"https://api.example.com/v1/*", L"https://API.Example.com/v1/forecast?lat=1&lon=2"));
    CHECK(!Hits(L"https://api.example.com/v1/*", L"https://api.example.com/v2/forecast"));
    CHECK(!Hits(L"https://api.example.com/*", L"http://api.example.com/") && !Hits(L"https://api.example.com/*", L"https://api.example.com:8443/"));
    CHECK(Hits(L"https://api.example.com:443/*", L"https://api.example.com/") && Hits(L"wss://s.example.com/ws", L"wss://s.example.com/ws"));
    CHECK(!Hits(L"https://s.example.com/*", L"wss://s.example.com/ws"));
    CHECK(Hits(L"https://a.example.com/*/data", L"https://a.example.com/x/y/data"));
    na::Url u;
    CHECK(!na::ParseUrl(L"https://a.example.com/v1/%2e%2e/admin", &u) && !na::ParseUrl(L"https://a.example.com\\v1", &u));
    CHECK(!na::ParseUrl(L"http://2130706433/", &u) && !na::ParseUrl(L"https://u@a.example.com/", &u));
    CHECK(na::ParseUrl(L"https://bücher.example/x#top", &u) && u.host == L"xn--bcher-kva.example" && u.Text() == L"https://xn--bcher-kva.example/x");
    na::Pattern web, socket;
    CHECK(na::ParseOrigin(L"http://192.168.1.10:8123/", &web, &socket) && web.Text() == L"http://192.168.1.10:8123/*" &&
          socket.Text() == L"ws://192.168.1.10:8123/*" && web.lan);
    CHECK(!na::ParseOrigin(L"http://ha.local/api", &web, &socket) && !na::ParseOrigin(L"ftp://ha.local", &web, &socket));
    CHECK(na::IsLocalAddress(L"10.1.2.3") && na::IsLocalAddress(L"::ffff:192.168.0.1") && !na::IsLocalAddress(L"93.184.216.34"));
}

// --- the component file and the Feed ------------------------------------------------------------

TEST(NetworkListsAndTheirModulesAreRead) {
    alc::Component c;
    std::wstring why;
    CHECK(Read(kHome, &c, &why));
    if (!why.empty()) std::printf("  %ls\n", why.c_str());
    CHECK(c.network.size() == 4 && c.network[3].module == L"ha" && c.network[3].url.empty());
    const alc::FeedModule *ha = alc::FindModule(c.feed, L"ha"), *token = alc::FindModule(c.feed, L"token");
    CHECK(ha && ha->kind == alc::ModuleKind::Host && token && token->kind == alc::ModuleKind::Secret);
    CHECK(na::CheckComponent(c, &why));
    CHECK(alc::IsModuleValue(*ha, Str(L"http://192.168.1.10:8123"), nullptr) && !alc::IsModuleValue(*ha, Str(L"192.168.1.10"), nullptr));
    const alc::FeedModule *key = alc::FindModule(c.feed, L"key");
    CHECK(alc::IsModuleValue(*key, Str(L"abc123"), nullptr) && !alc::IsModuleValue(*key, Str(L"ABC"), nullptr) && !alc::IsModuleValue(*key, Str(L""), nullptr));
    auto refused = [&](const std::wstring &text, const wchar_t *words) {
        alc::Component x;
        std::wstring w;
        bool ok = Read(kMeta + text, &x, &w);
        if (ok) ok = na::CheckComponent(x, &w);
        if (!ok && w.find(words) == std::wstring::npos) std::printf("  %ls\n", w.c_str());
        return !ok && w.find(words) != std::wstring::npos;
    };
    CHECK(refused(L"<permissions><http url=\"https://*.com/*\" description=\"x\"/></permissions>", L"public suffix"));
    CHECK(refused(L"<permissions><http url=\"https://a.example/*\"/></permissions>", L"<http> needs a description"));
    CHECK(refused(L"<permissions><http host={Feed.nas} description=\"x\"/></permissions>", L"names no <host> module"));
    CHECK(refused(L"<permissions><http host=\"nas.local\" description=\"x\"/></permissions>", L"host={Feed.<id>}"));
    CHECK(refused(L"<feed><text id=\"nas\" label=\"n\"/></feed><permissions><http host={Feed.nas} description=\"x\"/></permissions>", L"names no <host> module"));
    // A secret goes to the backend, which may send it to any address declared: there is no bind.
    CHECK(refused(L"<feed><secret id=\"t\" label=\"t\" bind=\"https://a.example/*\"/></feed><permissions><http url=\"https://a.example/*\" description=\"a\"/></permissions>", L"has no attribute bind"));
    CHECK(refused(L"<feed><secret id=\"t\" label=\"t\"/></feed>", L"goes with the addresses <permissions> declares"));
    CHECK(refused(L"<feed><host id=\"h\" label=\"h\" schemes=\"ftp\"/></feed>", L"http, https or both"));
    CHECK(refused(L"<permissions><http url=\"https://a.example/*\" description=\"a\"/><http url=\"https://a.example/*\" description=\"b\"/></permissions>", L"is declared twice"));
}

TEST(NetworkHostsAreThePersonsAndSecretsStayOutOfTheStore) {
    alc::Component c;
    CHECK(Read(kHome, &c, nullptr));
    auto apply = [&](componentdata::Source source, const wchar_t *key, const expr::Value &v) {
        componentdata::Write w;
        w.source = source;
        w.changes = {{key, false, v}};
        expr::Value next;
        return componentdata::Apply(c, componentdata::EmptyBlock(), w, &next, nullptr, nullptr);
    };
    CHECK(apply(componentdata::Source::Feed, L"ha", Str(L"http://ha.local:8123")));
    CHECK(!apply(componentdata::Source::Backend, L"ha", Str(L"http://evil.example")));
    CHECK(!apply(componentdata::Source::Screen, L"ha", Str(L"http://evil.example")));
    for (auto source : {componentdata::Source::Feed, componentdata::Source::Backend, componentdata::Source::Screen})
        CHECK(!apply(source, L"token", Str(L"abcd")));
}

TEST(NetworkCapabilitiesListEveryAddress) {
    alc::Component c;
    CHECK(Read(kHome, &c, nullptr));
    std::map<std::string, std::vector<std::wstring>> rows;
    for (const alc::Capability &cap : alc::CapabilitiesOf(c)) rows[cap.id] = cap.details;
    CHECK(rows[std::string("network")].size() == 2 && rows[std::string("network")][0] == L"https://api.weather.example/v2/*\tThe forecast");
    CHECK(rows[std::string("network_lan")].size() == 1 && rows[std::string("network_lan")][0].rfind(L"http://192.168.1.20:8080/*\t", 0) == 0);
    CHECK(rows[std::string("network_feed")].size() == 1 && rows[std::string("network_feed")][0] == L"Home Assistant address\tYour Home Assistant");
    CHECK(rows[std::string("secret")].size() == 2 && rows[std::string("secret")][0] == L"Access token" && rows[std::string("secret")][1] == L"Weather key");
}

TEST(NetworkSwitchIsKeptInSettings) {
    Settings s;
    CHECK(s.componentNetwork);
    s.componentNetwork = false;
    std::vector<std::wstring> problems;
    const Settings t = ParseSettings(SerializeSettings(s), &problems);
    CHECK(!t.componentNetwork && problems.empty());
}

// The service's secrets, on a sandbox's copy: kept encrypted beside the store, never in it, the
// Feed page learning only which are filled in.
TEST(NetworkSecretsAreKeptApartAndEncrypted) {
    wchar_t temp[MAX_PATH + 1], longer[32768];
    GetTempPathW(ARRAYSIZE(temp), temp);
    const DWORD n = GetLongPathNameW(temp, longer, ARRAYSIZE(longer));
    std::wstring box = n && n < ARRAYSIZE(longer) ? longer : temp;
    while (!box.empty() && box.back() == L'\\') box.pop_back();
    box += L"\\animelogon-secrets-" + std::to_wstring(GetCurrentProcessId());
    paths::UseSandbox(box + L"\\");
    struct Leave {
        std::wstring dir;
        ~Leave() {
            paths::UseSandbox(L"");
            secure::RemoveTree(dir);
        }
    } leave{box};
    const std::wstring id = L"00112233445566aa";
    CHECK(paths::CreateDirectories(ComponentDir(id)));
    const std::string alc = ToUtf8(kHome);
    HANDLE h = CreateFileW(ComponentAlcPath(id).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    DWORD wrote = 0;
    CHECK(h != INVALID_HANDLE_VALUE && WriteFile(h, alc.data(), (DWORD)alc.size(), &wrote, nullptr));
    CloseHandle(h);

    componentdata::Request q;
    q.op = componentdata::Request::Op::Secret;
    q.component = id;
    q.changes = {{L"key", false, Str(L"s3cretvalue42")}};
    componentdata::Answer a = componentdata::Serve(q, false);
    CHECK(a.ok && a.components == std::vector<std::wstring>{L"key"});
    // Not a value the module takes; not a secret at all.
    q.changes = {{L"key", false, Str(L"NOT LOWER")}};
    CHECK(!componentdata::Serve(q, false).ok);
    q.changes = {{L"ha", false, Str(L"http://x.local")}};
    CHECK(!componentdata::Serve(q, false).ok);
    // The file holds no trace of the value.
    std::vector<uint8_t> bytes;
    CHECK(secure::ReadFileBytes(componentdata::SecretPath(id), &bytes, 1 << 20));
    const std::string raw(bytes.begin(), bytes.end());
    CHECK(!bytes.empty() && raw.find("s3cretvalue42") == std::string::npos && raw.find("ALS1") == std::string::npos);
    componentdata::Secrets kept;
    CHECK(componentdata::ReadSecrets(id, &kept) && kept[L"key"] == L"s3cretvalue42");
    componentdata::Request which;
    which.op = componentdata::Request::Op::Secrets;
    which.component = id;
    a = componentdata::Serve(which, false);
    CHECK(a.ok && a.components.size() == 1);
    // The answer carries the ids, never a value, through the pipe's form too.
    componentdata::Answer back;
    CHECK(componentdata::DecodeAnswer(componentdata::EncodeAnswer(which.op, a), which.op, &back) && back.components == a.components);
    componentdata::Request decoded;
    CHECK(componentdata::DecodeRequest(componentdata::EncodeRequest(q), &decoded) && decoded.op == componentdata::Request::Op::Secret &&
          decoded.changes.size() == 1 && decoded.changes[0].value.string() == L"http://x.local");
    // Emptied, the file goes.
    q.changes = {{L"key", true, {}}};
    a = componentdata::Serve(q, false);
    CHECK(a.ok && a.components.empty() && GetFileAttributesW(componentdata::SecretPath(id).c_str()) == INVALID_FILE_ATTRIBUTES);
}

// --- the policy and a request -----------------------------------------------------------------

TEST(NetworkPoliciesCarryTheListAndAreReadAgain) {
    alc::Component c;
    CHECK(Read(kHome, &c, nullptr));
    const expr::Value store = Record({{L"ha", Str(L"http://192.168.1.10:8123")}});
    const expr::Value made = net::MakePolicy(c, store);
    // Through the agent's message and back.
    Message m;
    m.kind = Kind::Policy;
    m.component = L"c1";
    m.policy = made;
    Message read;
    CHECK(backend::Decode(backend::Encode(m), &read));
    net::Policy p;
    std::wstring why;
    CHECK(net::ReadPolicy(read.policy, &p, &why));
    CHECK(p.allow.size() == 5);
    na::Url u;
    CHECK(na::ParseUrl(L"http://192.168.1.10:8123/api/states", &u) && net::Allowed(p, u));
    CHECK(na::ParseUrl(L"ws://192.168.1.10:8123/api/websocket", &u) && net::Allowed(p, u));
    CHECK(na::ParseUrl(L"https://evil.example/", &u) && !net::Allowed(p, u));
    // A Feed address not filled in: not its entries.
    net::Policy empty;
    CHECK(net::ReadPolicy(net::MakePolicy(c, componentdata::EmptyBlock()), &empty) && empty.allow.size() == 3);
    // A list that breaks the rules is not taken, whoever wrote it; nor a policy holding anything else.
    const expr::Value wild = expr::Value::Of(std::make_shared<expr::Table>(expr::Table{{Str(L"https://*.com/*")}, {}}));
    CHECK(!net::ReadPolicy(Record({{L"allow", wild}}), &empty, &why));
    CHECK(!net::ReadPolicy(Record({{L"allow", expr::Value::Of(std::make_shared<expr::Table>())}, {L"secrets", componentdata::EmptyBlock()}}), &empty, &why));
}

TEST(NetworkRequestOptionsAndRedirectsAreChecked) {
    net::Options o;
    std::wstring why;
    CHECK(net::ReadOptions(Record({{L"method", Str(L"post")}, {L"body", Str(L"{}")}, {L"headers", Record({{L"Content-Type", Str(L"application/json")}})}}),
                           false, &o, &why) &&
          o.method == L"POST" && o.hasBody && o.headers.size() == 1);
    CHECK(!net::ReadOptions(Record({{L"method", Str(L"TRACE")}}), false, &o, &why));
    CHECK(!net::ReadOptions(Record({{L"headers", Record({{L"Host", Str(L"evil.example")}})}}), false, &o, &why));
    CHECK(!net::ReadOptions(Record({{L"headers", Record({{L"X-A", Str(L"a\r\nX-B: b")}})}}), false, &o, &why));
    CHECK(!net::ReadOptions(Record({{L"body", Str(L"x")}}), false, &o, &why));  // a GET has no body
    CHECK(!net::ReadOptions(Record({{L"timeout", expr::Value::Number(30)}}), false, &o, &why));
    CHECK(!net::ReadOptions(Record({{L"body", Str(L"x")}}), true, &o, &why));  // a socket has none
    CHECK(net::ReadOptions(expr::Value(), true, &o, &why) && o.timeout == net::kDeadline && net::kDeadline < 10);
    na::Url base, next;
    CHECK(na::ParseUrl(L"https://a.example.com/v1/items?page=2", &base));
    CHECK(net::Resolve(base, L"/v2/items", &next, &why) && next.Text() == L"https://a.example.com/v2/items");
    CHECK(net::Resolve(base, L"other", &next, &why) && next.Text() == L"https://a.example.com/v1/other");
    CHECK(net::Resolve(base, L"//b.example.com/x", &next, &why) && next.Text() == L"https://b.example.com/x");
    CHECK(net::Resolve(base, L"http://c.example.com/", &next, &why) && next.scheme == na::Scheme::Http);
    CHECK(!net::Resolve(base, L"../../etc", &next, &why));
}

TEST(NetworkMessagesReadBackExactly) {
    Message m;
    m.kind = Kind::Start;
    m.network = true;
    m.secrets = {{L"token", L"t0ken"}, {L"key", L"k3y"}};
    m.policy = Record({{L"allow", Str(L"x")}});
    Message back;
    CHECK(backend::Decode(backend::Encode(m), &back) && back.network && back.secrets == m.secrets && back.policy.table());
    for (Kind k : {Kind::Fetch, Kind::Fetched, Kind::WsOpen, Kind::WsSend, Kind::WsClose, Kind::WsMessage, Kind::WsClosed, Kind::Policy, Kind::Secrets}) {
        Message one;
        one.kind = k;
        one.id = 7;
        one.text = L"wss://s.example/ws";
        Message read;
        CHECK(backend::Decode(backend::Encode(one), &read) && read.kind == k && read.id == 7);
    }
}

// --- fetch and ws.connect in a backend --------------------------------------------------------

TEST(NetworkFetchIsOfflineWithoutTheNetwork) {
    for (const bool locked : {true, false}) {
        Bench b;
        // On the start-up screen even a parent that says otherwise gives no network.
        CHECK(b.Start("function Service.go() local r, why = fetch('https://a.example/') Store.why = why return true end", !locked ? true : false, locked));
        b.Call(1, L"go");
        CHECK(b.Reply(1) && b.Reply(1)->ok && b.Stored(L"why") == L"offline" && b.Of(Kind::Fetch).empty());
    }
}

TEST(NetworkFetchWaitsForTheNetworkProcess) {
    Bench b;
    CHECK(b.Start(R"(
        function Service.go()
            local res, why = fetch("https://api.example.com/v1/x", { method = "POST", body = "{}", headers = { ["X-Key"] = Secret.key:read() } })
            if not res then Store.why = why return nil, why end
            Store.status = res.status
            Store.body = res.body
            return res.ok
        end
        function Service.bad() local r, why = fetch(42) Store.bad = why return true end
        function Service.has()
            return Secret.key ~= nil and Secret.key:read() == "k3y" and tostring(Secret.key) == "<secret key>", Secret.other == nil
        end
        function Service.shown() print(Secret.key) Store.shown = "<" .. tostring(Secret.key) .. ">" return true end
    )", true, true, {{L"key", L"k3y"}}));
    b.Call(1, L"go");
    const std::vector<Message> asked = b.Of(Kind::Fetch);
    CHECK(asked.size() == 1 && asked[0].text == L"https://api.example.com/v1/x" && asked[0].values.size() == 1);
    // The backend reads the value and puts it in itself: it goes to the network process as written.
    CHECK(asked[0].values[0].table() && asked[0].values[0].table()->Field(L"headers").table() &&
          asked[0].values[0].table()->Field(L"headers").table()->Field(L"X-Key").string() == L"k3y");
    CHECK(!b.Reply(1));  // it waits
    Message answer;
    answer.kind = Kind::Fetched;
    answer.id = asked[0].id;
    answer.values = {Record({{L"ok", expr::Value::Boolean(true)}, {L"status", expr::Value::Number(201)}, {L"body", Str(L"done")}})};
    b.runtime.Take(answer);
    b.runtime.Advance();
    CHECK(b.Reply(1) && b.Reply(1)->ok && b.Stored(L"status") == L"201" && b.Stored(L"body") == L"done");
    b.Call(2, L"bad");
    b.runtime.Advance();
    CHECK(b.Reply(2) && b.Stored(L"bad") == L"invalid" && b.Of(Kind::Fetch).size() == 1);
    b.Call(3, L"has");
    CHECK(b.Reply(3) && b.Reply(3)->values.size() == 2 && b.Reply(3)->values[0].boolean() && b.Reply(3)->values[1].boolean());
    // Turned into text, by tostring, print or a log line, it shows as "<secret key>".
    b.Call(5, L"shown");
    CHECK(b.Reply(5) && b.Stored(L"shown") == L"<<secret key>>");
    for (const Message &m : b.sent) CHECK(m.text.find(L"k3y") == std::wstring::npos);
    // The secrets change: Secret.key with them.
    Message secrets;
    secrets.kind = Kind::Secrets;
    b.runtime.Take(secrets);
    b.Call(4, L"has");
    CHECK(b.Reply(4) && !b.Reply(4)->values[0].boolean());
}

TEST(NetworkSocketsOpenTalkAndClose) {
    Bench b;
    CHECK(b.Start(R"(
        local c
        function Service.open()
            local why
            c, why = ws.connect("wss://s.example.com/ws", { headers = { Authorization = "Bearer t0ken" } })
            if not c then Store.why = why return false end
            c:onMessage(function(text) Store.got = (Store.got or "") .. text c:send("ack " .. text) end)
            c:onClose(function(why) Store.closed = why end)
            return true
        end
        function Service.close() c:close() return true end
    )", true));
    b.Call(1, L"open");
    const std::vector<Message> opened = b.Of(Kind::WsOpen);
    CHECK(opened.size() == 1 && opened[0].text == L"wss://s.example.com/ws" && !b.Reply(1));
    // A message may come before the script has its handler: it waits for it.
    Message ok;
    ok.kind = Kind::Fetched;
    ok.id = opened[0].id;
    ok.values = {expr::Value::Boolean(true)};
    Message early;
    early.kind = Kind::WsMessage;
    early.id = opened[0].id;
    early.text = L"hello";
    b.runtime.Take(ok);
    b.runtime.Take(early);
    b.runtime.Advance();
    CHECK(b.Reply(1) && b.Reply(1)->ok);
    b.runtime.Advance();
    CHECK(b.Stored(L"got") == L"hello");
    const std::vector<Message> sent = b.Of(Kind::WsSend);
    CHECK(sent.size() == 1 && sent[0].text == L"ack hello" && sent[0].id == opened[0].id);
    Message closed;
    closed.kind = Kind::WsClosed;
    closed.id = opened[0].id;
    closed.text = L"closed by the server (1000)";
    b.runtime.Take(closed);
    CHECK(b.Stored(L"closed") == L"closed by the server (1000)");
    // Closed: sending says so, and closing again sends nothing more.
    b.Call(2, L"close");
    CHECK(b.Reply(2) && b.Of(Kind::WsClose).empty());
    // A socket the server refuses is nil, why.
    b.Call(3, L"open");
    const std::vector<Message> again = b.Of(Kind::WsOpen);
    Message no;
    no.kind = Kind::Fetched;
    no.id = again.back().id;
    no.values = {expr::Value(), Str(L"blocked"), Str(L"not on the list")};
    b.runtime.Take(no);
    b.runtime.Advance();
    CHECK(b.Reply(3) && b.Stored(L"why") == L"blocked");
}

// --- the network process --------------------------------------------------------------------------

TEST(NetworkProcessRefusesToRunOutsideItsSandbox) {
    const std::wstring exe = paths::ModuleDir() + L"fetcher.exe";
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

// One lock screen after another in the same session: the agent stops the network process when a
// lock screen goes and starts it when the next comes, with the same NetworkClient each time.
TEST(NetworkProcessStartsAgainAfterItStopped) {
    backend::NetworkClient net({});
    std::wstring why;
    if (!net.Start(&why)) {
        std::printf("  skipped: no sandbox can start here (%ls)\n", why.c_str());
        return;
    }
    CHECK(net.Running());
    net.Stop();
    CHECK(!net.Running());
    why.clear();
    const bool again = net.Start(&why);
    if (!again) std::printf("  the second start: %ls\n", why.c_str());
    CHECK(again);
    CHECK(net.Running());
    net.Stop();
    CHECK(!net.Running());
}

// The agent writes what the network process logs about a component into the log named after it: the
// network process cannot name a file anywhere else, nor a component the agent did not tell it of.
TEST(NetworkLogLinesNameOnlyComponentsTheAgentKnows) {
    backend::NetworkClient net({});
    const std::wstring known = L"0123456789abcdef";
    net.Policy(known, Record({}));  // no process to send it to: kept
    auto log = [](const std::wstring &component, const wchar_t *text) {
        Message m;
        m.kind = Kind::Log;
        m.component = component;
        m.text = text;
        return m;
    };
    net.Receive(log(known, L"network: GET https://example.org/ -- 200"));
    net.Receive(log(L"..\\..\\..\\Users\\Public\\x", L"network: anywhere"));
    net.Receive(log(L"C:\\Windows\\Temp\\x", L"network: anywhere"));
    net.Receive(log(L"fedcba9876543210", L"network: a component it was not told of"));
    net.Receive(log(L"", L"network: no component"));
    const auto out = net.Take();
    CHECK(out.size() == 1 && out[0].first == known && out[0].second.text == L"network: GET https://example.org/ -- 200");
}

// The same with the network process itself: a list it cannot take is logged for the component it was
// given for, and a name that is no component's is not passed on to be written.
TEST(NetworkProcessLogsReachOnlyComponentLogs) {
    backend::NetworkClient net({});
    std::wstring why;
    if (!net.Start(&why)) {
        std::printf("  skipped: no sandbox can start here (%ls)\n", why.c_str());
        return;
    }
    const std::wstring known = L"0123456789abcdef", escape = L"..\\..\\..\\escape";
    net.Policy(escape, Str(L"not a list"));  // the network process logs that it was not taken, under that name
    net.Policy(known, Str(L"not a list"));
    std::vector<std::pair<std::wstring, Message>> got;
    // The lines come as soon as the sandboxed process is there, which on a busy machine has taken more
    // than the ten seconds this once waited.
    const ULONGLONG until = GetTickCount64() + 60000;
    auto loggedFor = [&](const std::wstring &c) {
        for (const auto &[component, m] : got)
            if (component == c && m.kind == Kind::Log) return true;
        return false;
    };
    while (!loggedFor(known) && GetTickCount64() < until) {
        WaitForSingleObject(net.Arrived(), 100);
        for (auto &x : net.Take()) got.push_back(std::move(x));
    }
    CHECK(loggedFor(known));      // the second list's line came, so the first's had come before it
    CHECK(!loggedFor(escape));
    for (const auto &[component, m] : got) CHECK(component == known);
    net.Stop();
}