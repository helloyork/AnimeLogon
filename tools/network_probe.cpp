// network_probe: the network process (fetcher.exe) as the agent drives it, from whoever runs this:
// started in its sandbox with the network capabilities, given a policy, asked for requests. For a
// test machine (locked or not) and for the developer's own; every line is a result, nothing is
// judged here.
//
//   network_probe [--out <file>] [--allow <url pattern>]... [--secret <id>=<value>@<bind pattern>]...
//                 [--fetch <url>]... [--header <name>=<value>] [--socket <url> --send <text>]
//   network_probe [--out <file>] --component <folder> [--feed <key>=<text>]... [--secret <id>=<value>@-]
//                 [--seconds <n>] [--setting <id>=<value>]... [--second <id>=<value>]...
//                 runs the component's backend as the agent would on a lock screen, for one placement
//                 with those settings, and with --second for another with those
//
// Without arguments it runs a fixed set against public test services: a request on the list
// (api.open-meteo.com), one off it (example.com, never sent), a secret put into a header and echoed
// back (httpbin.org/headers: the answer must read {secret.token}), the same secret toward an address
// it is not bound to, a redirect off the list, and a WebSocket echo.
#include <windows.h>

#include <cstdio>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "animelogon/backendhost.h"
#include "animelogon/netclient.h"
#include "animelogon/netpolicy.h"
#include "animelogon/text.h"

using namespace animelogon;
using backend::Kind;
using backend::Message;

namespace {

FILE *out = stdout;

void Say(const std::wstring &line) {
    std::fprintf(out, "%s\n", ToUtf8(line).c_str());
    std::fflush(out);
}

expr::Value List(const std::vector<std::wstring> &items) {
    auto t = std::make_shared<expr::Table>();
    for (const std::wstring &s : items) t->list.push_back(expr::Value::String(s));
    return expr::Value::Of(std::move(t));
}

// A value as words, tables written out.
std::wstring Written(const expr::Value &v, int depth = 0) {
    if (v.type() == expr::Value::Type::String) return L"\"" + v.string() + L"\"";
    if (!v.table()) return v.nil() ? L"nil" : expr::ToText(v);
    if (depth > 6) return L"{...}";
    std::wstring s = L"{";
    for (const expr::Value &item : v.table()->list) s += (s.size() > 1 ? L", " : L"") + Written(item, depth + 1);
    for (const auto &[key, item] : v.table()->fields) s += (s.size() > 1 ? L", " : L"") + key + L" = " + Written(item, depth + 1);
    return s + L"}";
}

std::wstring Shown(const expr::Value &v, size_t most = 160) {
    std::wstring s = v.type() == expr::Value::Type::String ? v.string() : v.table() ? Written(v) : expr::ToText(v);
    for (wchar_t &c : s)
        if (c == L'\r' || c == L'\n') c = L' ';
    return s.size() > most ? s.substr(0, most) + L"..." : s;
}

// Waits up to `seconds` for what the client hands back for `id` of kind `kind`.
bool Await(backend::NetworkClient &net, uint64_t id, Kind kind, double seconds, Message *got) {
    const ULONGLONG until = GetTickCount64() + (ULONGLONG)(seconds * 1000);
    while (GetTickCount64() < until) {
        WaitForSingleObject(net.Arrived(), 100);
        net.Tick();
        static std::vector<std::pair<std::wstring, Message>> backlog;  // what came after the one awaited
        for (auto &item : net.Take()) backlog.push_back(std::move(item));
        while (!backlog.empty()) {
            Message m = std::move(backlog.front().second);
            backlog.erase(backlog.begin());
            if (m.kind == Kind::Log) {
                Say(L"  log: " + m.text);
                continue;
            }
            if (m.id == id && m.kind == kind) {
                *got = m;
                return true;
            }
            Say(L"  (other: kind " + std::to_wstring((int)m.kind) + L" id " + std::to_wstring(m.id) + L")");
        }
    }
    return false;
}

void Fetch(backend::NetworkClient &net, uint64_t id, const std::wstring &url, const std::map<std::wstring, std::wstring> &headers) {
    Message m;
    m.kind = Kind::Fetch;
    m.id = id;
    m.text = url;
    if (!headers.empty()) {
        auto h = std::make_shared<expr::Table>();
        for (const auto &[k, v] : headers) h->fields[k] = expr::Value::String(v);
        auto o = std::make_shared<expr::Table>();
        o->fields[L"headers"] = expr::Value::Of(std::move(h));
        m.values.push_back(expr::Value::Of(std::move(o)));
    }
    const ULONGLONG began = GetTickCount64();
    net.Request(L"probe", m);
    Message got;
    if (!Await(net, id, Kind::Fetched, 12, &got)) return Say(L"fetch " + url + L" -> no answer at all");
    const unsigned ms = (unsigned)(GetTickCount64() - began);
    if (got.values.empty() || got.values[0].nil()) {
        Say(Format(L"fetch %s -> nil, %s, %s (%u ms)", url.c_str(), got.values.size() > 1 ? Shown(got.values[1]).c_str() : L"?",
                   got.values.size() > 2 ? Shown(got.values[2]).c_str() : L"", ms));
        return;
    }
    const expr::Table *res = got.values[0].table();
    Say(Format(L"fetch %s -> ok=%s status=%s bytes=%zu (%u ms) url=%s", url.c_str(), Shown(res->Field(L"ok")).c_str(), Shown(res->Field(L"status")).c_str(),
               res->Field(L"body").type() == expr::Value::Type::String ? res->Field(L"body").string().size() : 0, ms, Shown(res->Field(L"url")).c_str()));
    Say(L"  body: " + Shown(res->Field(L"body"), 400));
}

void Socket(backend::NetworkClient &net, uint64_t id, const std::wstring &url, const std::wstring &text) {
    Message open;
    open.kind = Kind::WsOpen;
    open.id = id;
    open.text = url;
    net.Request(L"probe", open);
    Message got;
    if (!Await(net, id, Kind::Fetched, 12, &got)) return Say(L"socket " + url + L" -> no answer at all");
    if (got.values.empty() || got.values[0].nil()) {
        Say(L"socket " + url + L" -> nil, " + (got.values.size() > 1 ? Shown(got.values[1]) : L"?") + L", " + (got.values.size() > 2 ? Shown(got.values[2]) : L""));
        return;
    }
    Say(L"socket " + url + L" -> open");
    Message send;
    send.kind = Kind::WsSend;
    send.id = id;
    send.text = text;
    net.Request(L"probe", send);
    // An echo server may greet first: up to three messages.
    for (int i = 0; i < 3; ++i) {
        if (!Await(net, id, Kind::WsMessage, 8, &got)) {
            Say(L"  no message");
            break;
        }
        Say(L"  message: " + Shown(expr::Value::String(got.text), 200));
        if (got.text.find(L"probe") != std::wstring::npos || got.text.find(L"{secret.") != std::wstring::npos) break;
    }
    Message close;
    close.kind = Kind::WsClose;
    close.id = id;
    net.Request(L"probe", close);
    Say(L"  closed");
}

// A component's real backend (backend.exe in its sandbox) driven the way the agent drives one on a
// lock screen: its policy made as the service makes it, its requests relayed to the network process.
// Prints what it writes and what it and the network process log, for `seconds`.
int RunComponent(const std::wstring &dir, const std::map<std::wstring, std::wstring> &feed,
                 const std::map<std::wstring, std::pair<std::wstring, std::wstring>> &secrets, int seconds,
                 const std::map<std::wstring, std::wstring> &first, const std::map<std::wstring, std::wstring> &second) {
    backend::Script script;
    std::wstring why;
    if (!backend::LoadScript(dir, false, &script, &why)) {
        Say(L"the component's backend cannot be read: " + why);
        return 1;
    }
    auto store = std::make_shared<expr::Table>();
    for (const auto &[k, v] : feed) store->fields[k] = expr::Value::String(v);
    const expr::Value block = expr::Value::Of(store);
    std::map<std::wstring, std::wstring> values;
    std::vector<std::wstring> filled;
    for (const auto &[id, s] : secrets) {
        values[id] = s.first;
        filled.push_back(id);
    }
    backend::NetworkClient net({});
    if (!net.Start(&why)) {
        Say(L"the network process could not be started: " + why);
        return 1;
    }
    net.Policy(L"probecomp", backend::net::MakePolicy(script.component, block, values));
    backend::Manager::Options o;
    o.locked = true;
    o.user = L"probe";
    o.trusted = false;
    o.net = [&](const std::wstring &component, const Message &m) { net.Request(component, m); };
    backend::Manager manager(o, [&](const Message &m) {
        if (m.kind == Kind::Write)
            for (const backend::Change &c : m.changes) Say(L"write " + c.key + L" = " + (c.remove ? L"(removed)" : Shown(c.value, 200)));
        else if (m.kind == Kind::Log) Say(L"backend log: " + m.text);
        else if (m.kind == Kind::Strike) Say(L"strike: " + m.text);
        else if (m.kind == Kind::Picture) Say(L"picture " + m.text + L": " + std::to_wstring(m.bytes.size()) + L" bytes of pixels");
    });
    backend::Run run;
    run.component = L"probecomp";
    run.directory = dir;
    run.store = block;
    run.network = true;
    run.secrets = filled;
    backend::Instance i;
    i.component = L"probecomp";
    i.id = L"p1";
    i.theme = L"probe";
    i.display = L"probe";
    i.values = first;
    run.instances = {i};
    if (!second.empty()) {
        i.id = L"p2";
        i.values = second;
        run.instances.push_back(i);
    }
    manager.Cover({run});
    const ULONGLONG until = GetTickCount64() + (ULONGLONG)seconds * 1000;
    while (GetTickCount64() < until) {
        WaitForSingleObject(net.Arrived(), 50);
        manager.Tick();
        net.Tick();
        for (auto &[component, m] : net.Take()) {
            if (m.kind == Kind::Log) Say(L"network log: " + m.text);
            else manager.Deliver(component, m);
        }
    }
    manager.StopAll();
    for (int k = 0; k < 40 && manager.Any(); ++k) {
        Sleep(50);
        manager.Tick();
        for (auto &[component, m] : net.Take())
            if (m.kind != Kind::Log) manager.Deliver(component, m);
    }
    net.Stop();
    Say(L"the backend and the network process ended");
    return 0;
}

}  // namespace
int wmain(int argc, wchar_t **argv) {
    std::vector<std::wstring> allow, fetches;
    std::map<std::wstring, std::pair<std::wstring, std::wstring>> secrets;  // id -> value, bind
    std::map<std::wstring, std::wstring> headers;
    std::wstring socket, sendText = L"probe";
    std::wstring component;
    std::map<std::wstring, std::wstring> feed, first, second;
    int seconds = 25;
    for (int i = 1; i < argc; ++i) {
        const std::wstring a = argv[i];
        const bool more = i + 1 < argc;
        if (a == L"--out" && more) {
            _wfopen_s(&out, argv[++i], L"w");
            if (!out) out = stdout;
        } else if (a == L"--allow" && more) {
            allow.push_back(argv[++i]);
        } else if (a == L"--secret" && more) {
            const std::wstring s = argv[++i];
            const size_t eq = s.find(L'='), at = s.rfind(L'@');
            if (eq != std::wstring::npos && at != std::wstring::npos && at > eq) secrets[s.substr(0, eq)] = {s.substr(eq + 1, at - eq - 1), s.substr(at + 1)};
        } else if (a == L"--fetch" && more) {
            fetches.push_back(argv[++i]);
        } else if (a == L"--header" && more) {
            const std::wstring h = argv[++i];
            const size_t eq = h.find(L'=');
            if (eq != std::wstring::npos) headers[h.substr(0, eq)] = h.substr(eq + 1);
        } else if (a == L"--socket" && more) {
            socket = argv[++i];
        } else if (a == L"--send" && more) {
            sendText = argv[++i];
        } else if (a == L"--component" && more) {
            component = argv[++i];
        } else if (a == L"--feed" && more) {
            const std::wstring s = argv[++i];
            const size_t eq = s.find(L'=');
            if (eq != std::wstring::npos) feed[s.substr(0, eq)] = s.substr(eq + 1);
        } else if (a == L"--seconds" && more) {
            seconds = _wtoi(argv[++i]);
        } else if ((a == L"--setting" || a == L"--second") && more) {
            const std::wstring s = argv[++i];
            const size_t eq = s.find(L'=');
            if (eq != std::wstring::npos) (a == L"--setting" ? first : second)[s.substr(0, eq)] = s.substr(eq + 1);
        }
    }
    if (!component.empty()) {
        const int code = RunComponent(component, feed, secrets, seconds > 0 ? seconds : 25, first, second);
        if (out != stdout) std::fclose(out);
        return code;
    }
    const bool fixed = allow.empty() && fetches.empty() && socket.empty();
    if (fixed) {
        allow = {L"https://api.open-meteo.com/v1/*", L"https://httpbin.org/*", L"wss://ws.postman-echo.com/*"};
        secrets[L"token"] = {L"probe-token-7c1e9d", L"https://httpbin.org/*"};
    }
    auto held = std::make_shared<expr::Table>();
    for (const auto &[id, s] : secrets) {
        auto one = std::make_shared<expr::Table>();
        one->fields[L"value"] = expr::Value::String(s.first);
        one->fields[L"bind"] = List({s.second});
        held->fields[id] = expr::Value::Of(std::move(one));
    }
    auto policy = std::make_shared<expr::Table>();
    policy->fields[L"allow"] = List(allow);
    policy->fields[L"secrets"] = expr::Value::Of(std::move(held));

    wchar_t user[257]{};
    DWORD n = ARRAYSIZE(user);
    GetUserNameW(user, &n);
    DWORD session = 0;
    ProcessIdToSessionId(GetCurrentProcessId(), &session);
    Say(Format(L"network_probe: as %s in session %lu", user, session));

    backend::NetworkClient net({});
    // Before it runs, a request is answered offline here.
    Fetch(net, 1, L"https://api.open-meteo.com/v1/forecast?latitude=31.23&longitude=121.47&current=temperature_2m", {});
    std::wstring why;
    if (!net.Start(&why)) {
        Say(L"the network process could not be started: " + why);
        return 1;
    }
    Say(L"the network process started (sandboxed, internetClient + privateNetworkClientServer)");
    net.Policy(L"probe", expr::Value::Of(std::move(policy)));
    uint64_t id = 10;
    if (fixed) {
        Fetch(net, ++id, L"https://api.open-meteo.com/v1/forecast?latitude=31.23&longitude=121.47&current=temperature_2m", {});
        Fetch(net, ++id, L"https://example.com/", {});
        Fetch(net, ++id, L"https://httpbin.org/headers", {{L"Authorization", L"Bearer {secret.token}"}});
        Fetch(net, ++id, L"https://api.open-meteo.com/v1/forecast?latitude=0&longitude=0&current=temperature_2m&k={secret.token}", {});
        Fetch(net, ++id, L"https://httpbin.org/redirect-to?url=https%3A%2F%2Fexample.com%2F", {});
        Fetch(net, ++id, L"https://httpbin.org/anything/{secret.missing}", {});
        Socket(net, ++id, L"wss://ws.postman-echo.com/raw", L"probe hello");
    } else {
        for (const std::wstring &url : fetches) Fetch(net, ++id, url, headers);
        if (!socket.empty()) Socket(net, ++id, socket, sendText);
    }
    // What it still has to say of the requests (its log lines carry the bytes as they came).
    Message none;
    Await(net, 0, Kind::Stopped, 2, &none);
    net.Stop();
    Say(L"the network process ended");
    if (out != stdout) std::fclose(out);
    return 0;
}
