// Components' requests to this computer's own addresses (localhost, 127.0.0.1, ::1): which addresses
// those are, the install confirmation's row for them, and the process that reaches them -- fetcher.exe
// run without a container from a restricted token -- against a small server on 127.0.0.1: what it
// reaches, what it refuses, and that its token keeps it from what only the person's account may open.
#include <winsock2.h>
#include <ws2tcpip.h>

#include "check.h"

#include <windows.h>
#include <bcrypt.h>
#include <wincrypt.h>
#include <winhttp.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <mutex>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "animelogon/alc.h"
#include "animelogon/backendwire.h"
#include "animelogon/capabilities.h"
#include "animelogon/netallow.h"
#include "animelogon/netclient.h"
#include "animelogon/netreached.h"
#include "animelogon/paths.h"
#include "animelogon/sandbox.h"
#include "animelogon/text.h"

#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "bcrypt.lib")
#pragma comment(lib, "crypt32.lib")

using namespace animelogon;
using backend::Kind;
using backend::Message;
namespace na = animelogon::netallow;

namespace {

expr::Value Str(const std::wstring &s) { return expr::Value::String(s); }

// A policy as the service makes one: the component's entries, written out.
expr::Value PolicyOf(const std::vector<std::wstring> &entries) {
    auto list = std::make_shared<expr::Table>();
    for (const std::wstring &e : entries) list->list.push_back(Str(e));
    auto t = std::make_shared<expr::Table>();
    t->fields[L"allow"] = expr::Value::Of(std::move(list));
    return expr::Value::Of(std::move(t));
}

// A server on 127.0.0.1 at a port Windows picks, answering one request a connection:
//   /hello  200, "hello"
//   /here   302 to /hello on its own port
//   /away   302 to /hello on another port
//   /ws     a WebSocket that sends back each text message it is sent
//   else    404
class LocalServer {
public:
    LocalServer() {
        WSADATA wsa{};
        WSAStartup(MAKEWORD(2, 2), &wsa);
        listener_ = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        sockaddr_in at{};
        at.sin_family = AF_INET;
        at.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        int size = sizeof(at);
        if (listener_ == INVALID_SOCKET || bind(listener_, (sockaddr *)&at, sizeof(at)) != 0 || listen(listener_, 8) != 0 ||
            getsockname(listener_, (sockaddr *)&at, &size) != 0)
            return;
        port_ = ntohs(at.sin_port);
        thread_ = std::thread([this] { Serve(); });
    }
    ~LocalServer() {
        stop_ = true;
        if (listener_ != INVALID_SOCKET) closesocket(listener_);
        if (thread_.joinable()) thread_.join();
        {
            std::lock_guard<std::mutex> hold(lock_);
            for (SOCKET s : open_) closesocket(s);
        }
        for (std::thread &t : sockets_) t.join();
        WSACleanup();
    }
    int port() const { return port_; }
    int served() const { return served_; }
    int asked() const { return asked_; }  // requests read whole: a connection nothing was said over is not one

private:
    void Serve() {
        while (!stop_) {
            SOCKET s = accept(listener_, nullptr, nullptr);
            if (s == INVALID_SOCKET) return;
            std::string request;
            char buffer[2048];
            while (request.find("\r\n\r\n") == std::string::npos) {
                const int n = recv(s, buffer, sizeof(buffer), 0);
                if (n <= 0) break;
                request.append(buffer, n);
            }
            const size_t from = request.find(' ') + 1, to = request.find(' ', from);
            const std::string path = from && to != std::string::npos ? request.substr(from, to - from) : std::string();
            if (request.find("\r\n\r\n") != std::string::npos) ++asked_;
            std::string answer;
            if (path == "/ws") {
                std::lock_guard<std::mutex> hold(lock_);
                open_.push_back(s);
                sockets_.emplace_back([this, s, request] { Echo(s, request); });
                continue;
            }
            if (path == "/hello") {
                answer = "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nContent-Length: 5\r\nConnection: close\r\n\r\nhello";
            } else if (path == "/here" || path == "/away") {
                const int target = path == "/here" ? port_ : (port_ == 65535 ? 1024 : port_ + 1);
                answer = "HTTP/1.1 302 Found\r\nLocation: http://127.0.0.1:" + std::to_string(target) +
                         "/hello\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
            } else {
                answer = "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
            }
            send(s, answer.data(), (int)answer.size(), 0);
            shutdown(s, SD_SEND);
            closesocket(s);
            ++served_;
        }
    }

    static bool Receive(SOCKET s, char *into, size_t n) {
        while (n) {
            const int got = recv(s, into, (int)n, 0);
            if (got <= 0) return false;
            into += got;
            n -= (size_t)got;
        }
        return true;
    }

    // The WebSocket handshake (RFC 6455), then each text message sent back as it came.
    void Echo(SOCKET s, const std::string &request) {
        std::string lower = request;
        for (char &c : lower) c = (char)std::tolower((unsigned char)c);
        const size_t at = lower.find("sec-websocket-key:");
        if (at != std::string::npos) {
            size_t from = at + 18, to = request.find("\r\n", from);
            while (from < to && request[from] == ' ') ++from;
            const std::string key = request.substr(from, to - from) + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
            BYTE digest[20]{};
            BCryptHash(BCRYPT_SHA1_ALG_HANDLE, nullptr, 0, (PUCHAR)key.data(), (ULONG)key.size(), digest, sizeof(digest));
            char accept[64]{};
            DWORD n = sizeof(accept);
            CryptBinaryToStringA(digest, sizeof(digest), CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, accept, &n);
            const std::string answer = std::string("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n") +
                                       "Sec-WebSocket-Accept: " + accept + "\r\n\r\n";
            send(s, answer.data(), (int)answer.size(), 0);
            for (;;) {
                unsigned char head[2];
                if (!Receive(s, (char *)head, 2)) break;
                const int op = head[0] & 0x0F;
                size_t length = head[1] & 0x7F;
                if (length == 127) break;
                if (length == 126) {
                    unsigned char more[2];
                    if (!Receive(s, (char *)more, 2)) break;
                    length = (size_t)more[0] << 8 | more[1];
                }
                unsigned char mask[4]{};
                if ((head[1] & 0x80) && !Receive(s, (char *)mask, 4)) break;
                std::string payload(length, '\0');
                if (length && !Receive(s, payload.data(), length)) break;
                for (size_t i = 0; i < length; ++i) payload[i] = (char)(payload[i] ^ mask[i % 4]);
                if (op == 8) {
                    const unsigned char close[2] = {0x88, 0};
                    send(s, (const char *)close, 2, 0);
                    break;
                }
                if (op == 1 && length < 126) {
                    const unsigned char text[2] = {0x81, (unsigned char)length};  // a final text frame, unmasked
                    std::string frame((const char *)text, 2);
                    frame += payload;
                    send(s, frame.data(), (int)frame.size(), 0);
                }
            }
        }
        std::lock_guard<std::mutex> hold(lock_);
        const auto it = std::find(open_.begin(), open_.end(), s);
        if (it != open_.end()) {
            open_.erase(it);
            closesocket(s);
        }
    }

    SOCKET listener_ = INVALID_SOCKET;
    std::mutex lock_;
    std::vector<SOCKET> open_;           // WebSockets open now
    std::vector<std::thread> sockets_;   // one a WebSocket
    int port_ = 0;
    std::atomic<bool> stop_{false};
    std::atomic<int> served_{0}, asked_{0};
    std::thread thread_;
};

// What came back for a request: whether it answered, and its status, body or why.
struct Got {
    bool answered = false, ok = false;
    double status = 0;
    std::wstring body, why, detail;
};

// Asks `net` to fetch `url` for `component`, as a backend would, and waits up to 10 seconds.
Got Fetch(backend::NetworkClient &net, const std::wstring &component, uint64_t id, const std::wstring &url) {
    Message m;
    m.kind = Kind::Fetch;
    m.id = id;
    m.text = url;
    net.Request(component, m);
    Got got;
    const ULONGLONG until = GetTickCount64() + 10000;
    while (!got.answered && GetTickCount64() < until) {
        for (auto &[c, back] : net.Take()) {
            if (c != component || back.kind != Kind::Fetched || back.id != id) continue;
            got.answered = true;
            if (!back.values.empty() && back.values[0].table()) {
                const expr::Table *t = back.values[0].table();
                got.ok = t->Field(L"ok").boolean();
                got.status = t->Field(L"status").number();
                got.body = t->Field(L"body").string();
            } else if (back.values.size() >= 3) {
                got.why = back.values[1].string();
                got.detail = back.values[2].string();
            }
        }
        if (!got.answered) {
            WaitForSingleObject(net.Arrived(), 100);
            net.Tick();
        }
    }
    if (got.answered && !got.why.empty()) std::printf("  %ls: %ls (%ls)\n", url.c_str(), got.why.c_str(), got.detail.c_str());
    return got;
}

// Waits up to 10 seconds for a message of `kind` about `id` for `component`, and gives it.
bool WaitFor(backend::NetworkClient &net, const std::wstring &component, Kind kind, uint64_t id, Message *out) {
    const ULONGLONG until = GetTickCount64() + 10000;
    while (GetTickCount64() < until) {
        for (auto &[c, m] : net.Take())
            if (c == component && m.kind == kind && m.id == id) {
                *out = std::move(m);
                return true;
            }
        WaitForSingleObject(net.Arrived(), 100);
        net.Tick();
    }
    return false;
}

// The exit code of `command` run by cmd.exe in a sandbox without a container; -1 if it did not run.
long RunWithoutContainer(const std::wstring &command) {
    wchar_t system[MAX_PATH]{};
    GetSystemDirectoryW(system, MAX_PATH);
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE given = CreateEventW(&sa, TRUE, FALSE, nullptr);  // the sandbox hands a child at least one handle
    sandbox::Options o;
    o.program = std::wstring(system) + L"\\cmd.exe";
    o.arguments = L"/d /c " + command;
    o.inherit = {given};
    o.container = false;
    o.stationPrefix = L"AnimeLogonTest";
    o.desktopPrefix = L"Test";
    sandbox::Process p;
    std::wstring why;
    long code = -1;
    if (p.Start(o, &why)) {
        WaitForSingleObject(p.process(), 10000);
        code = (long)p.ExitCode();
        p.End(0);
    } else {
        std::printf("  the sandbox did not start: %ls\n", why.c_str());
    }
    CloseHandle(given);
    return code;
}

}  // namespace

// --- which addresses are this computer's ---------------------------------------------------------

TEST(NetworkThisComputersAddressesAreTheirOwn) {
    CHECK(na::IsLoopbackHost(L"localhost", false) && na::IsLoopbackHost(L"127.0.0.1", true) && na::IsLoopbackHost(L"::1", true) &&
          na::IsLoopbackHost(L"0:0::1", true));
    CHECK(!na::IsLoopbackHost(L"127.0.0.2", true) && !na::IsLoopbackHost(L"192.168.1.2", true) && !na::IsLoopbackHost(L"foo.localhost", false) &&
          !na::IsLoopbackHost(L"localhost.example.com", false) && !na::IsLoopbackHost(L"127.0.0.1.nip.io", false));
    CHECK(na::IsLoopbackAddress(L"127.0.0.1") && na::IsLoopbackAddress(L"127.8.9.10") && na::IsLoopbackAddress(L"::1") &&
          na::IsLoopbackAddress(L"::ffff:127.0.0.1") && !na::IsLoopbackAddress(L"10.0.0.1") && !na::IsLoopbackAddress(L"::"));
    na::Pattern p, web, socket;
    CHECK(na::ParsePattern(L"http://localhost:8085/*", &p) && p.loopback && p.lan);
    CHECK(na::ParsePattern(L"ws://[::1]:4455", &p) && p.loopback);
    CHECK(na::ParsePattern(L"http://192.168.1.20:8080/*", &p) && !p.loopback && p.lan);
    CHECK(na::ParsePattern(L"https://api.example.com/*", &p) && !p.loopback && !p.lan);
    // An address the person fills in on the Feed page may be one too.
    CHECK(na::ParseOrigin(L"http://127.0.0.1:8123", &web, &socket) && web.loopback && socket.loopback);
}

// A name of the internet may lead into the local network by the time a connection is made, whatever it led
// to when it was looked up: WinHTTP says where a request's connection goes, and one to a local address at the
// port the request is for is not sent. One to another port is the person's proxy.
TEST(NetworkARequestIsNotSentIntoTheLocalNetwork) {
    CHECK(na::LeadsIntoLocalNetwork(L"192.168.1.1", 80, 80) && na::LeadsIntoLocalNetwork(L"127.0.0.1", 8080, 8080) &&
          na::LeadsIntoLocalNetwork(L"::ffff:10.0.0.7", 443, 443) && na::LeadsIntoLocalNetwork(L"fe80::1", 80, 80) &&
          na::LeadsIntoLocalNetwork(L"::1", 80, 80));
    CHECK(!na::LeadsIntoLocalNetwork(L"93.184.216.34", 80, 80) && !na::LeadsIntoLocalNetwork(L"2606:2800:220:1::1", 443, 443));
    CHECK(!na::LeadsIntoLocalNetwork(L"127.0.0.1", 7890, 443) && !na::LeadsIntoLocalNetwork(L"10.0.0.1", 8080, 80));
    CHECK(!na::LeadsIntoLocalNetwork(L"", 80, 80) && !na::LeadsIntoLocalNetwork(L"not an address", 80, 80));

    // A name that leads to this computer, asked the way the network process asks: nothing is known of the
    // request until it is answered, and then the address and the port it reached are.
    LocalServer server;
    HINTERNET session = WinHttpOpen(L"AnimeLogon tests", WINHTTP_ACCESS_TYPE_NO_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    HINTERNET connect = session ? WinHttpConnect(session, L"localhost", (INTERNET_PORT)server.port(), 0) : nullptr;
    HINTERNET request = connect ? WinHttpOpenRequest(connect, L"GET", L"/hello", nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, 0) : nullptr;
    CHECK(request != nullptr);
    std::wstring address;
    int port = 0;
    if (request) {
        CHECK(!backend::net::Reached(request, &address, &port));
        CHECK(WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
              WinHttpReceiveResponse(request, nullptr));
        CHECK(backend::net::Reached(request, &address, &port));
        std::printf("  answered from %ls at port %d\n", address.c_str(), port);
        CHECK(port == server.port() && na::IsLoopbackAddress(address));
        CHECK(na::LeadsIntoLocalNetwork(address, port, server.port()) && !na::LeadsIntoLocalNetwork(address, port, 80));
    }
    if (request) WinHttpCloseHandle(request);
    if (connect) WinHttpCloseHandle(connect);

    // The watch the network process keeps on such a request: `watched` is for the port the server listens at,
    // so its connection is found to lead into the local network, and it is let go of with nothing sent, a
    // body included. The same request for another port goes on, as one through a proxy does.
    struct Held {
        HINTERNET request = nullptr;
        static void Let(void *whose, HINTERNET request) {
            Held *h = static_cast<Held *>(whose);
            if (h->request != request) return;
            WinHttpCloseHandle(request);
            h->request = nullptr;
        }
    };
    const std::string body = "name=value";
    for (const bool watched : {true, false})
        for (const wchar_t *method : {L"GET", L"POST"}) {
            const int before = server.asked();
            Held held;
            connect = session ? WinHttpConnect(session, L"localhost", (INTERNET_PORT)server.port(), 0) : nullptr;
            held.request = connect ? WinHttpOpenRequest(connect, method, L"/hello", nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, 0) : nullptr;
            CHECK(held.request != nullptr);
            if (!held.request) continue;
            backend::net::Sending sending;
            sending.port = watched ? server.port() : 80;
            sending.let = &Held::Let;
            sending.whose = &held;
            WinHttpSetStatusCallback(held.request, &backend::net::BeforeSending, WINHTTP_CALLBACK_STATUS_SENDING_REQUEST, 0);
            const bool post = method[0] == L'P';
            const bool sent = WinHttpSendRequest(held.request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, post ? (LPVOID)body.data() : WINHTTP_NO_REQUEST_DATA,
                                                 post ? (DWORD)body.size() : 0, post ? (DWORD)body.size() : 0, (DWORD_PTR)&sending) &&
                              WinHttpReceiveResponse(held.request, nullptr);
            const DWORD error = sent ? 0 : GetLastError();
            if (watched) {
                CHECK(!sent && error == ERROR_WINHTTP_OPERATION_CANCELLED && sending.inside && !held.request);
                Sleep(200);  // what was written would have been read by now
                CHECK(server.asked() == before);
            } else {
                CHECK(sent && !sending.inside && held.request);
                CHECK(server.asked() == before + 1);
            }
            if (held.request) WinHttpCloseHandle(held.request);
            WinHttpCloseHandle(connect);
        }
    if (session) WinHttpCloseHandle(session);
}

// The install confirmation lists programs on this computer on a row of their own, apart from the
// local network.
TEST(NetworkThisComputerHasItsOwnInstallRow) {
    const char *source = R"(<meta format="2" name="Local" author="t"/>
<permissions>
  <http url="http://127.0.0.1:8085/data.json" description="The hardware monitor's readings"/>
  <websocket url="ws://localhost:4455/*" description="The streaming program's scenes"/>
  <http url="http://192.168.1.20:8080/*" description="The printer"/>
  <http url="https://api.example.com/v1/*" description="The forecast"/>
</permissions>
<script lang="lua" context="service">
</script>
<div><p><span>x</span></p></div>
)";
    alc::Component c;
    std::wstring why;
    CHECK(alc::Parse(source, &c, &why));
    if (!why.empty()) std::printf("  %ls\n", why.c_str());
    std::map<std::string, std::vector<std::wstring>> rows;
    for (const alc::Capability &cap : alc::CapabilitiesOf(c)) rows[cap.id] = cap.details;
    const auto &here = rows[std::string("network_loopback")];
    CHECK(here.size() == 2 && here[0] == L"http://127.0.0.1:8085/data.json\tThe hardware monitor's readings" &&
          here[1] == L"ws://localhost:4455/*\tThe streaming program's scenes");
    CHECK(rows[std::string("network_lan")].size() == 1 && rows[std::string("network_lan")][0].rfind(L"http://192.168.1.20:8080/*\t", 0) == 0);
    CHECK(rows[std::string("network")].size() == 1);
}

// --- the process that reaches them -------------------------------------------------------------

TEST(NetworkThisComputerIsReachedByAProcessOfItsOwn) {
    LocalServer server;
    if (!server.port()) {
        std::printf("  skipped: no server could listen on 127.0.0.1 here\n");
        return;
    }
    backend::NetworkClient net({});
    std::wstring why;
    if (!net.Start(&why)) {
        std::printf("  skipped: no sandbox can start here (%ls)\n", why.c_str());
        return;
    }
    const std::wstring port = std::to_wstring(server.port()), other = std::to_wstring(server.port() == 65535 ? 1024 : server.port() + 1);
    const std::wstring component = L"0123456789abcdef";
    net.Policy(component, PolicyOf({L"http://127.0.0.1:" + port + L"/hello", L"http://127.0.0.1:" + port + L"/here",
                                    L"http://127.0.0.1:" + port + L"/away", L"http://localhost:" + port + L"/*",
                                    L"http://127.0.0.1:" + other + L"/*", L"ws://127.0.0.1:" + port + L"/ws"}));
    // It waits for a request to this computer.
    CHECK(!net.LoopbackRunning());
    Got got = Fetch(net, component, 1, L"http://127.0.0.1:" + port + L"/hello");
    CHECK(got.answered && got.ok && got.status == 200 && got.body == L"hello");
    CHECK(net.LoopbackRunning());
    got = Fetch(net, component, 2, L"http://localhost:" + port + L"/hello");
    CHECK(got.answered && got.ok && got.body == L"hello");
    // A redirect to the same port is followed; to another port, even one the component declares, not.
    got = Fetch(net, component, 3, L"http://127.0.0.1:" + port + L"/here");
    CHECK(got.answered && got.ok && got.body == L"hello");
    got = Fetch(net, component, 4, L"http://127.0.0.1:" + port + L"/away");
    CHECK(got.answered && got.why == L"blocked");
    // What the component does not declare is not sent: a path, a port, another component.
    const int before = server.served();
    got = Fetch(net, component, 5, L"http://127.0.0.1:" + port + L"/secret");
    CHECK(got.answered && got.why == L"blocked");
    got = Fetch(net, L"fedcba9876543210", 6, L"http://127.0.0.1:" + port + L"/hello");
    CHECK(got.answered && got.why == L"offline");
    CHECK(server.served() == before);
    // A WebSocket: opened, a message there and back, closed.
    Message open;
    open.kind = Kind::WsOpen;
    open.id = 10;
    open.text = L"ws://127.0.0.1:" + port + L"/ws";
    net.Request(component, open);
    Message back;
    CHECK(WaitFor(net, component, Kind::Fetched, 10, &back) && !back.values.empty() && back.values[0].type() == expr::Value::Type::Boolean &&
          back.values[0].boolean());
    Message say;
    say.kind = Kind::WsSend;
    say.id = 10;
    say.text = L"ping";
    net.Request(component, say);
    CHECK(WaitFor(net, component, Kind::WsMessage, 10, &back) && back.text == L"ping");
    Message close;
    close.kind = Kind::WsClose;
    close.id = 10;
    net.Request(component, close);
    // A lock screen that goes takes it with it.
    net.Stop();
    CHECK(!net.Running() && !net.LoopbackRunning());
}

// fetcher.exe will not be the loopback process with any more than a restricted low-integrity token:
// started plainly, as the person, it refuses.
TEST(NetworkLoopbackProcessRefusesToRunAsThePerson) {
    const std::wstring exe = paths::ModuleDir() + L"fetcher.exe";
    std::wstring cmd = L"\"" + exe + L"\" 0 0 loopback";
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

// Without a container, the token alone keeps a child from what only the person's account may open:
// a file in their own temporary folder is shut to it, one every user may read is not, and it writes
// nowhere the person can.
TEST(SandboxWithoutAContainerKeepsToItsToken) {
    wchar_t temp[MAX_PATH + 1]{};
    GetTempPathW(ARRAYSIZE(temp), temp);
    const std::wstring mine = std::wstring(temp) + L"animelogon-restricted-" + std::to_wstring(GetCurrentProcessId()) + L".txt";
    HANDLE h = CreateFileW(mine.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    DWORD wrote = 0;
    CHECK(h != INVALID_HANDLE_VALUE && WriteFile(h, "mine", 4, &wrote, nullptr));
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    wchar_t windows[MAX_PATH]{};
    GetWindowsDirectoryW(windows, MAX_PATH);
    const long everybodys = RunWithoutContainer(L"type \"" + std::wstring(windows) + L"\\win.ini\" > nul");
    const long persons = RunWithoutContainer(L"type \"" + mine + L"\" > nul");
    const std::wstring made = std::wstring(temp) + L"animelogon-restricted-made-" + std::to_wstring(GetCurrentProcessId()) + L".txt";
    const long writes = RunWithoutContainer(L"echo x > \"" + made + L"\"");
    CHECK(everybodys == 0);
    CHECK(persons != 0 && persons != -1);
    CHECK(writes != 0 && GetFileAttributesW(made.c_str()) == INVALID_FILE_ATTRIBUTES);
    DeleteFileW(mine.c_str());
    DeleteFileW(made.c_str());
}

