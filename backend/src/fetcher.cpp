// fetcher.exe: the network process. One runs in a signed-in person's session while their computer is
// locked and the setting "allow components to use the network" is on, started by their agent from
// their own token in the sandbox (animelogon/sandbox.h) with two capabilities, internetClient and
// privateNetworkClientServer -- the only AnimeLogon process a component's requests ever leave from,
// with the person's proxy and VPN. Its command line is the two pipe handles it inherits from the
// agent: what the agent sends, then where it answers. It refuses to run outside an AppContainer.
//
// Run with a third word, "loopback", it is the process for this computer's own addresses
// (localhost, 127.0.0.1, ::1), which no AppContainer can reach: the agent starts it without a
// container, from a restricted low-integrity token (animelogon/sandbox.h), and it refuses to run
// with any more than that. It reaches nothing but those addresses, only at the ports components
// declare for them, never through a proxy, and follows a redirect only to the same port of this
// computer. The other process refuses this computer's addresses, a redirect into them included.
//
// It does what components' backends ask through the agent (backendwire.h), and nothing else:
//   Policy    the addresses a component declares (netpolicy.h), read again from scratch
//   Fetch     an HTTP request; answered with Fetched {ok, status, headers, body, url} or nil, why, detail
//   WsOpen    a WebSocket; answered with Fetched {true} or nil, why, detail; then WsMessage, WsClosed
//   WsSend, WsClose, StopAll (a component's backend ended: its sockets close)
// Before anything is sent, and again at every redirect: the address is one the component declares,
// and it does not lead from an internet entry into the local network. A name of the internet may lead
// elsewhere by the time WinHTTP connects than it did when it was looked up. Over https and wss the
// certificate settles who answers. Over http and ws, where the connection itself goes is asked just
// before the request is written to it, and once more when it has answered (netreached.h): a request
// is not sent into the local network, and nothing from there is read.
//
// Why: offline (no list for the component), invalid (the address or options), blocked (not on the
// list, or into the local network), busy (too many at once or in a minute), timeout, too large,
// failed (the network, the server, TLS).
//
// Exit codes: 0 the agent went away, 1 a wrong command line, 2 not in a sandbox, 4 the agent broke
// the protocol.
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <winhttp.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "animelogon/backendwire.h"
#include "animelogon/netallow.h"
#include "animelogon/netpolicy.h"
#include "animelogon/netreached.h"
#include "animelogon/text.h"

using namespace animelogon;
using namespace animelogon::backend;
namespace na = animelogon::netallow;

namespace {

constexpr int kExitArguments = 1, kExitNotSandboxed = 2, kExitProtocol = 4;

double Now() { return (double)GetTickCount64() / 1000.0; }

// In an AppContainer; or, for the loopback process, outside one but from a restricted token at low
// integrity or below.
bool Sandboxed(bool loopback) {
    HANDLE token = nullptr;
    DWORD container = 0, n = 0;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
    GetTokenInformation(token, TokenIsAppContainer, &container, sizeof(container), &n);
    bool ok = container != 0;
    if (loopback) {
        DWORD level = SECURITY_MANDATORY_SYSTEM_RID;
        BYTE label[TOKEN_INTEGRITY_LEVEL_MAX_SIZE]{};
        if (GetTokenInformation(token, TokenIntegrityLevel, label, sizeof(label), &n)) {
            PSID sid = reinterpret_cast<TOKEN_MANDATORY_LABEL *>(label)->Label.Sid;
            level = *GetSidSubAuthority(sid, *GetSidSubAuthorityCount(sid) - 1);
        }
        ok = container == 0 && IsTokenRestricted(token) && level <= SECURITY_MANDATORY_LOW_RID;
    }
    CloseHandle(token);
    return ok;
}

std::wstring FromBytes(const std::string &bytes) {
    if (bytes.empty()) return {};
    // Bytes that are not UTF-8 become U+FFFD: what comes back is text.
    const int n = MultiByteToWideChar(CP_UTF8, 0, bytes.data(), (int)bytes.size(), nullptr, 0);
    std::wstring out((size_t)std::max(n, 0), L'\0');
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, bytes.data(), (int)bytes.size(), out.data(), n);
    return out;
}

std::vector<expr::Value> Failure(const wchar_t *why, const std::wstring &detail) {
    return {expr::Value(), expr::Value::String(why), expr::Value::String(detail)};
}

// --- what goes back to the agent -------------------------------------------------------------

class Out {
public:
    explicit Out(HANDLE h) : h_(h) {}
    void Send(const Message &m) {
        std::lock_guard<std::mutex> hold(lock_);
        if (!WriteFrame(h_, Encode(m))) ExitProcess(0);  // the agent has gone
    }
    void Answer(uint64_t id, std::vector<expr::Value> values, std::string bytes = {}) {
        Message m;
        m.kind = Kind::Fetched;
        m.id = id;
        m.values = std::move(values);
        m.bytes = std::move(bytes);
        Send(m);
    }
    void Log(const std::wstring &component, const std::wstring &text) {
        Message m;
        m.kind = Kind::Log;
        m.component = component;
        m.text = text;
        Send(m);
    }

private:
    HANDLE h_;
    std::mutex lock_;
};

// --- one request on its way ---------------------------------------------------------------------

// Shared by the worker that sends it and the watchdog that answers for it once its time is up:
// whichever answers first answers, and the watchdog closing the handle cancels what the worker
// waits for.
struct Pending {
    uint64_t id = 0;
    std::wstring component;
    double deadline = 0;
    std::mutex lock;
    bool answered = false;
    HINTERNET request = nullptr;  // while it is open
};

class Fetcher;

// A WebSocket that is open.
struct Socket {
    uint64_t id = 0;
    std::wstring component;
    na::Url url;
    HINTERNET ws = nullptr;
    std::mutex lock;
    std::condition_variable wake;
    std::deque<std::string> outbox;
    size_t queued = 0;
    bool closing = false;
    double tokens = net::kMessageBurst, filled = 0;  // the messages it may still pass on
};

class Fetcher {
public:
    Fetcher(Out *out, bool loopback) : out_(out), loopback_(loopback) {
        if (loopback_) {
            // This computer is reached directly: a proxy would take the request somewhere else.
            session_ = WinHttpOpen(L"AnimeLogon", WINHTTP_ACCESS_TYPE_NO_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        } else {
            session_ = WinHttpOpen(L"AnimeLogon", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
            if (!session_) session_ = WinHttpOpen(L"AnimeLogon", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        }
        // TLS as Windows has it set up (1.2, and 1.3 where Windows offers it): no older protocol is asked for.
        std::thread([this] { Watch(); }).detach();
    }

    void Take(Message &m) {
        switch (m.kind) {
            case Kind::Policy: {
                net::Policy p;
                std::wstring why;
                std::lock_guard<std::mutex> hold(lock_);
                if (net::ReadPolicy(m.policy, &p, &why)) {
                    components_[m.component].policy = std::move(p);
                    components_[m.component].has = true;
                } else {
                    components_[m.component].has = false;
                    out_->Log(m.component, L"network: its list was not taken: " + why);
                }
                break;
            }
            case Kind::Fetch: Begin(m, false); break;
            case Kind::WsOpen: Begin(m, true); break;
            case Kind::WsSend: SocketSend(m.id, m.text); break;
            case Kind::WsClose: CloseSocket(m.id, false, L""); break;
            case Kind::StopAll: {
                std::vector<uint64_t> ids;
                {
                    std::lock_guard<std::mutex> hold(lock_);
                    for (const auto &[id, s] : sockets_)
                        if (s->component == m.component) ids.push_back(id);
                }
                for (uint64_t id : ids) CloseSocket(id, false, L"");
                break;
            }
            default: break;
        }
    }

private:
    struct Component {
        net::Policy policy;
        bool has = false;
        size_t active = 0;
        std::deque<double> recent;  // when its requests began, the last minute's
    };

    // Checks what can be checked at once and starts the worker.
    void Begin(const Message &m, bool socket) {
        std::shared_ptr<Pending> p = std::make_shared<Pending>();
        p->id = m.id;
        p->component = m.component;
        net::Options options;
        std::wstring why;
        net::Policy policy;
        {
            std::lock_guard<std::mutex> hold(lock_);
            const auto c = components_.find(m.component);
            if (c == components_.end() || !c->second.has) return out_->Answer(m.id, Failure(L"offline", L"the component declares no addresses here"));
            policy = c->second.policy;
            if (!net::ReadOptions(m.values.empty() ? expr::Value() : m.values[0], socket, &options, &why))
                return out_->Answer(m.id, Failure(L"invalid", why));
            const double now = Now();
            Component &comp = c->second;
            while (!comp.recent.empty() && now - comp.recent.front() > 60) comp.recent.pop_front();
            if (comp.active >= net::kMaxActive || active_ >= net::kMaxActiveAll)
                return out_->Answer(m.id, Failure(L"busy", L"too many requests at once"));
            if (comp.recent.size() >= net::kMaxPerMinute) return out_->Answer(m.id, Failure(L"busy", L"more than 60 requests in a minute"));
            if (socket) {
                size_t mine = 0;
                for (const auto &[id, s] : sockets_) mine += s->component == m.component ? 1 : 0;
                if (sockets_.size() >= net::kMaxSocketsAll || mine >= 8) return out_->Answer(m.id, Failure(L"busy", L"too many sockets open"));
            }
            comp.recent.push_back(now);
            ++comp.active;
            ++active_;
            p->deadline = now + options.timeout;
            pending_.push_back(p);
        }
        std::thread([this, p, policy = std::move(policy), options = std::move(options), url = m.text, socket] {
            if (socket) OpenSocket(p, policy, options, url);
            else Fetch(p, policy, options, url);
            std::lock_guard<std::mutex> hold(lock_);
            const auto c = components_.find(p->component);
            if (c != components_.end() && c->second.active) --c->second.active;
            if (active_) --active_;
            pending_.erase(std::remove(pending_.begin(), pending_.end(), p), pending_.end());
        }).detach();
    }

    // Answers once: false when the watchdog answered already.
    bool Answer(const std::shared_ptr<Pending> &p, std::vector<expr::Value> values, std::string bytes = {}) {
        {
            std::lock_guard<std::mutex> hold(p->lock);
            if (p->answered) return false;
            p->answered = true;
        }
        out_->Answer(p->id, std::move(values), std::move(bytes));
        return true;
    }

    // Requests past their time are answered "timeout", and what they wait for is cancelled.
    void Watch() {
        for (;;) {
            Sleep(100);
            std::vector<std::shared_ptr<Pending>> late;
            {
                std::lock_guard<std::mutex> hold(lock_);
                const double now = Now();
                for (const auto &p : pending_)
                    if (now >= p->deadline) late.push_back(p);
            }
            for (const auto &p : late) {
                std::lock_guard<std::mutex> hold(p->lock);
                if (!p->answered) {
                    p->answered = true;
                    out_->Answer(p->id, Failure(L"timeout", Format(L"no answer within the time the request had")));
                    out_->Log(p->component, L"network: a request ran out of time");
                }
                if (p->request) {
                    WinHttpCloseHandle(p->request);
                    p->request = nullptr;
                }
            }
        }
    }

    // The checks every address goes through, the first and each redirect: on the list, and not from
    // an internet entry into the local network. `why` and `detail` when it may not. Where a name of the
    // internet leads is looked up here, and it may lead elsewhere by the time the connection is made.
    // Over https and wss the certificate says who answered, and nothing in the local network has the
    // name's. Over http and ws nothing does: `watched` says the address is such a one, and where its
    // connection goes is watched from then on (Send, FromInside).
    bool Check(const net::Policy &policy, const na::Url &url, std::wstring *why, std::wstring *detail, bool *watched) {
        *watched = false;
        const na::Pattern *entry = net::Allowed(policy, url);
        if (!entry) {
            *why = L"blocked";
            *detail = url.Text() + L" is not an address the component declares in <permissions>";
            return false;
        }
        const bool here = na::IsLoopbackHost(url.host, url.ip);
        if (loopback_ != here) {
            *why = L"blocked";
            *detail = loopback_ ? url.Text() + L" is not this computer's own address, the only kind this process reaches"
                                : url.Text() + L" is this computer's own address, which is not reached from here";
            return false;
        }
        if (loopback_) {
            // localhost is this computer for Windows itself; it is still read, and refused if it
            // leads anywhere else.
            if (url.ip) return true;
            ADDRINFOW hints{}, *found = nullptr;
            hints.ai_family = AF_UNSPEC;
            hints.ai_socktype = SOCK_STREAM;
            if (GetAddrInfoW(url.host.c_str(), nullptr, &hints, &found) != 0) {
                *why = L"failed";
                *detail = Format(L"%s could not be resolved (%d)", url.host.c_str(), WSAGetLastError());
                return false;
            }
            bool elsewhere = false;
            for (ADDRINFOW *a = found; a; a = a->ai_next) {
                wchar_t text[64]{};
                const void *address = a->ai_family == AF_INET    ? (const void *)&reinterpret_cast<const sockaddr_in *>(a->ai_addr)->sin_addr
                                      : a->ai_family == AF_INET6 ? (const void *)&reinterpret_cast<const sockaddr_in6 *>(a->ai_addr)->sin6_addr
                                                                 : nullptr;
                if (!address || !InetNtopW(a->ai_family, address, text, ARRAYSIZE(text)) || !na::IsLoopbackAddress(text)) elsewhere = true;
            }
            FreeAddrInfoW(found);
            if (elsewhere) {
                *why = L"blocked";
                *detail = url.host + L" leads somewhere other than this computer";
                return false;
            }
            return true;
        }
        if (!entry->lan && !url.ip) {
            // A name of the internet that leads into the local network is refused.
            *watched = url.scheme == na::Scheme::Http || url.scheme == na::Scheme::Ws;
            ADDRINFOW hints{}, *found = nullptr;
            hints.ai_family = AF_UNSPEC;
            hints.ai_socktype = SOCK_STREAM;
            if (GetAddrInfoW(url.host.c_str(), nullptr, &hints, &found) == 0) {
                bool local = false;
                for (ADDRINFOW *a = found; a; a = a->ai_next) {
                    wchar_t text[64]{};
                    const void *address = a->ai_family == AF_INET    ? (const void *)&reinterpret_cast<const sockaddr_in *>(a->ai_addr)->sin_addr
                                          : a->ai_family == AF_INET6 ? (const void *)&reinterpret_cast<const sockaddr_in6 *>(a->ai_addr)->sin6_addr
                                                                     : nullptr;
                    if (address && InetNtopW(a->ai_family, address, text, ARRAYSIZE(text)) && na::IsLocalAddress(text)) local = true;
                }
                FreeAddrInfoW(found);
                if (local) {
                    *why = L"blocked";
                    *detail = url.host + L" leads into the local network, and the entry it matches is not a local one";
                    return false;
                }
            }
        }
        return true;
    }

    // An open connection and request for `url`; null with `why` and `detail`.
    HINTERNET Open(const std::shared_ptr<Pending> &p, const na::Url &url, const std::wstring &method, bool upgrade, HINTERNET *connect,
                   std::wstring *detail) {
        const bool secure = url.scheme == na::Scheme::Https || url.scheme == na::Scheme::Wss;
        *connect = WinHttpConnect(session_, url.host.c_str(), (INTERNET_PORT)url.port, 0);
        if (!*connect) {
            *detail = Format(L"the connection could not be made (%lu)", GetLastError());
            return nullptr;
        }
        const std::wstring object = url.path + (url.query.empty() ? L"" : L"?" + url.query);
        HINTERNET r = WinHttpOpenRequest(*connect, method.c_str(), object.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                         (secure ? WINHTTP_FLAG_SECURE : 0) | WINHTTP_FLAG_ESCAPE_DISABLE | WINHTTP_FLAG_ESCAPE_DISABLE_QUERY);
        if (!r) {
            *detail = Format(L"the request could not be made (%lu)", GetLastError());
            return nullptr;
        }
        // No redirect, cookie, stored credential or sign-in of the person's goes anywhere by itself.
        DWORD v = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
        WinHttpSetOption(r, WINHTTP_OPTION_REDIRECT_POLICY, &v, sizeof(v));
        v = WINHTTP_AUTOLOGON_SECURITY_LEVEL_HIGH;
        WinHttpSetOption(r, WINHTTP_OPTION_AUTOLOGON_POLICY, &v, sizeof(v));
        v = WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_AUTHENTICATION | WINHTTP_DISABLE_REDIRECTS;
        WinHttpSetOption(r, WINHTTP_OPTION_DISABLE_FEATURE, &v, sizeof(v));
        if (!upgrade) {
            // gzip alone: WinHTTP's deflate fails on what some servers send (api.open-meteo.com).
            v = WINHTTP_DECOMPRESSION_FLAG_GZIP;
            WinHttpSetOption(r, WINHTTP_OPTION_DECOMPRESSION, &v, sizeof(v));
        } else {
            WinHttpSetOption(r, WINHTTP_OPTION_UPGRADE_TO_WEB_SOCKET, nullptr, 0);
        }
        const int left = (int)std::max(100.0, (p->deadline - Now()) * 1000.0);
        WinHttpSetTimeouts(r, left, left, left, left);
        std::lock_guard<std::mutex> hold(p->lock);
        if (p->answered) {
            WinHttpCloseHandle(r);
            return nullptr;
        }
        p->request = r;
        return r;
    }

    // Sends the request and waits for its response's headers. One for a name of the internet over http or ws
    // (`watched`) is watched as it goes: the name led nowhere local when Check looked it up, but whoever owns
    // a name says what it leads to, and may say one thing to that lookup and another a moment later to
    // WinHTTP's own. So just before the request is written to a connection, where that connection goes is
    // asked, and one into the local network is let go of unsent (`sending->inside`; net::BeforeSending). A
    // connection to another port than the address's is the person's proxy, wherever that stands.
    static bool Send(const std::shared_ptr<Pending> &p, HINTERNET r, bool watched, const na::Url &url, const std::wstring &headers,
                     const std::string *body, net::Sending *sending) {
        sending->port = url.port;
        sending->let = &LetFor;
        sending->whose = p.get();
        if (watched) WinHttpSetStatusCallback(r, &net::BeforeSending, WINHTTP_CALLBACK_STATUS_SENDING_REQUEST, 0);
        const DWORD size = body ? (DWORD)body->size() : 0;
        return WinHttpSendRequest(r, headers.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : headers.c_str(), (DWORD)-1L,
                                  body ? (LPVOID)body->data() : WINHTTP_NO_REQUEST_DATA, size, size, watched ? (DWORD_PTR)sending : 0) &&
               WinHttpReceiveResponse(r, nullptr);
    }

    // Lets go of `request` for the watch on it, if it is still the pending request's (the watchdog may have
    // let go of it already). Called inside WinHTTP's call that sends, on the thread that sends.
    static void LetFor(void *whose, HINTERNET request) {
        Pending *p = static_cast<Pending *>(whose);
        std::lock_guard<std::mutex> hold(p->lock);
        if (p->request != request) return;
        WinHttpCloseHandle(request);
        p->request = nullptr;
    }

    // The same asked once more when the response has come, before any of it is read: whether it came from
    // inside the local network. It is what stands where the far end of a connection is not known before the
    // request is sent. It is asked of watched requests alone, where no certificate says who answered, so not
    // knowing where the answer came from counts as from inside.
    static bool FromInside(HINTERNET r, const na::Url &url) {
        std::wstring address;
        int port = 0;
        return !net::Reached(r, &address, &port) || na::LeadsIntoLocalNetwork(address, port, url.port);
    }

    static std::wstring Inside(const na::Url &url) { return url.host + L" leads into the local network, and the entry it matches is not a local one"; }

    // Lets go of the request handle unless the watchdog did.
    static void Let(const std::shared_ptr<Pending> &p) {
        std::lock_guard<std::mutex> hold(p->lock);
        if (p->request) WinHttpCloseHandle(p->request);
        p->request = nullptr;
    }

    static const wchar_t *Reason(DWORD e) {
        switch (e) {
            case ERROR_WINHTTP_TIMEOUT: return L"timeout";
            case ERROR_WINHTTP_OPERATION_CANCELLED: return L"timeout";
            default: return L"failed";
        }
    }

    static std::wstring ErrorText(DWORD e) {
        switch (e) {
            case ERROR_WINHTTP_NAME_NOT_RESOLVED: return L"the name could not be resolved";
            case ERROR_WINHTTP_CANNOT_CONNECT: return L"the server could not be reached";
            case ERROR_WINHTTP_CONNECTION_ERROR: return L"the connection broke";
            case ERROR_WINHTTP_SECURE_FAILURE: return L"the server's certificate was not accepted";
            case ERROR_WINHTTP_TIMEOUT: return L"no answer in time";
            default: return Format(L"the request failed (%lu)", e);
        }
    }

    // The headers that came back: lowercase names, a name given twice joined by ", ".
    static expr::Value HeadersOf(HINTERNET r) {
        DWORD size = 0;
        WinHttpQueryHeaders(r, WINHTTP_QUERY_RAW_HEADERS_CRLF, WINHTTP_HEADER_NAME_BY_INDEX, nullptr, &size, WINHTTP_NO_HEADER_INDEX);
        auto t = std::make_shared<expr::Table>();
        if (size == 0 || size > 256 * 1024) return expr::Value::Of(std::move(t));
        std::wstring raw(size / sizeof(wchar_t), L'\0');
        if (!WinHttpQueryHeaders(r, WINHTTP_QUERY_RAW_HEADERS_CRLF, WINHTTP_HEADER_NAME_BY_INDEX, raw.data(), &size, WINHTTP_NO_HEADER_INDEX))
            return expr::Value::Of(std::move(t));
        raw.resize(size / sizeof(wchar_t));
        size_t at = raw.find(L"\r\n");  // past the status line
        while (at != std::wstring::npos && at + 2 < raw.size()) {
            const size_t start = at + 2, end = raw.find(L"\r\n", start);
            const std::wstring line = raw.substr(start, end == std::wstring::npos ? std::wstring::npos : end - start);
            at = end;
            const size_t colon = line.find(L':');
            if (colon == std::wstring::npos || colon == 0) continue;
            std::wstring name = line.substr(0, colon), value = line.substr(colon + 1);
            for (wchar_t &c : name)
                if (c >= L'A' && c <= L'Z') c = (wchar_t)(c - L'A' + L'a');
            while (!value.empty() && (value.front() == L' ' || value.front() == L'\t')) value.erase(value.begin());
            while (!value.empty() && (value.back() == L' ' || value.back() == L'\t')) value.pop_back();
            auto it = t->fields.find(name);
            if (it == t->fields.end()) t->fields[name] = expr::Value::String(value);
            else it->second = expr::Value::String(it->second.string() + L", " + value);
        }
        return expr::Value::Of(std::move(t));
    }

    void Fetch(const std::shared_ptr<Pending> &p, const net::Policy &policy, const net::Options &o, const std::wstring &written) {
        const double began = Now();
        auto fail = [&](const wchar_t *why, const std::wstring &detail) {
            if (Answer(p, Failure(why, detail))) out_->Log(p->component, L"network: " + o.method + L" " + written + L" -- " + why + L": " + detail);
        };
        std::wstring why, detail;
        na::Url url;
        if (!na::ParseUrl(written, &url, &detail)) return fail(L"invalid", detail);
        if (!na::IsWeb(url.scheme)) return fail(L"invalid", L"fetch goes to http:// and https:// addresses; ws.connect to ws:// and wss://");
        std::wstring headers;
        for (const auto &[name, value] : o.headers) headers += name + L": " + value + L"\r\n";
        std::string bodyBytes = o.hasBody ? ToUtf8(o.body) : std::string();
        std::wstring method = o.method;
        bool hasBody = o.hasBody;
        for (int hop = 0;; ++hop) {
            bool watched = false;
            if (!Check(policy, url, &why, &detail, &watched)) return fail(why.c_str(), detail);
            HINTERNET connect = nullptr;
            HINTERNET r = Open(p, url, method, false, &connect, &detail);
            if (!r) {
                if (connect) WinHttpCloseHandle(connect);
                return fail(L"failed", detail);
            }
            net::Sending sending;
            if (!Send(p, r, watched, url, headers, hasBody ? &bodyBytes : nullptr, &sending)) {
                const DWORD e = GetLastError();
                Let(p);
                WinHttpCloseHandle(connect);
                if (sending.inside) return fail(L"blocked", Inside(url));
                return fail(Reason(e), ErrorText(e));
            }
            if (watched && FromInside(r, url)) {
                Let(p);
                WinHttpCloseHandle(connect);
                return fail(L"blocked", Inside(url));
            }
            DWORD status = 0, size = sizeof(status);
            WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &size,
                                WINHTTP_NO_HEADER_INDEX);
            if (status == 301 || status == 302 || status == 303 || status == 307 || status == 308) {
                wchar_t location[na::kMaxUrl + 1]{};
                DWORD n = sizeof(location) - sizeof(wchar_t);
                const bool has = WinHttpQueryHeaders(r, WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX, location, &n, WINHTTP_NO_HEADER_INDEX);
                Let(p);
                WinHttpCloseHandle(connect);
                if (!has) return fail(L"failed", Format(L"a redirect (%lu) without a Location", status));
                if (hop >= net::kMaxRedirects) return fail(L"failed", L"more than 5 redirects");
                na::Url next;
                if (!net::Resolve(url, location, &next, &detail)) return fail(L"invalid", L"the redirect: " + detail);
                if (!na::IsWeb(next.scheme)) return fail(L"blocked", L"the redirect leaves http and https");
                // A program on this computer may send the request on only to itself.
                if (loopback_ && next.port != url.port) return fail(L"blocked", L"the redirect leaves the port the request was sent to");
                if (status == 303 || ((status == 301 || status == 302) && method == L"POST")) {
                    method = L"GET";
                    hasBody = false;
                }
                out_->Log(p->component, Format(L"network: %s %s -- redirected (%lu) to %s", o.method.c_str(), written.c_str(), status,
                                               next.Text().c_str()));
                url = next;
                continue;
            }
            // The body, up to the limit.
            std::string bytes;
            bool large = false;
            for (;;) {
                DWORD available = 0;
                if (!WinHttpQueryDataAvailable(r, &available)) {
                    const DWORD e = GetLastError();
                    Let(p);
                    WinHttpCloseHandle(connect);
                    return fail(Reason(e), ErrorText(e));
                }
                if (available == 0) break;
                if (bytes.size() + available > net::kMaxBody) {
                    large = true;
                    break;
                }
                const size_t at = bytes.size();
                bytes.resize(at + available);
                DWORD read = 0;
                if (!WinHttpReadData(r, bytes.data() + at, available, &read)) {
                    const DWORD e = GetLastError();
                    Let(p);
                    WinHttpCloseHandle(connect);
                    return fail(Reason(e), ErrorText(e));
                }
                bytes.resize(at + read);
                if (read == 0) break;
            }
            const expr::Value headersValue = HeadersOf(r);
            Let(p);
            WinHttpCloseHandle(connect);
            if (large) return fail(L"too large", L"the answer is larger than 4 MiB");
            auto res = std::make_shared<expr::Table>();
            res->fields[L"ok"] = expr::Value::Boolean(status >= 200 && status <= 299);
            res->fields[L"status"] = expr::Value::Number((double)status);
            res->fields[L"headers"] = headersValue;
            // Text, or for a binary fetch the bytes beside the answer (the backend puts them in as body).
            std::string raw;
            if (o.binary) raw = std::move(bytes);
            else res->fields[L"body"] = expr::Value::String(FromBytes(bytes));
            res->fields[L"url"] = expr::Value::String(url.Text());
            const size_t got = o.binary ? raw.size() : bytes.size();
            if (Answer(p, {expr::Value::Of(std::move(res))}, std::move(raw)))
                out_->Log(p->component, Format(L"network: %s %s -- %lu, %zu bytes, %.0f ms", o.method.c_str(), written.c_str(), status, got,
                                               (Now() - began) * 1000.0));
            return;
        }
    }

    void OpenSocket(const std::shared_ptr<Pending> &p, const net::Policy &policy, const net::Options &o, const std::wstring &written) {
        auto fail = [&](const wchar_t *why, const std::wstring &detail) {
            if (Answer(p, Failure(why, detail))) out_->Log(p->component, L"network: socket " + written + L" -- " + why + L": " + detail);
        };
        std::wstring why, detail;
        na::Url url;
        if (!na::ParseUrl(written, &url, &detail)) return fail(L"invalid", detail);
        if (na::IsWeb(url.scheme)) return fail(L"invalid", L"ws.connect goes to ws:// and wss:// addresses; fetch to http:// and https://");
        std::wstring headers;
        for (const auto &[name, value] : o.headers) headers += name + L": " + value + L"\r\n";
        bool watched = false;
        if (!Check(policy, url, &why, &detail, &watched)) return fail(why.c_str(), detail);
        HINTERNET connect = nullptr;
        HINTERNET r = Open(p, url, L"GET", true, &connect, &detail);
        if (!r) {
            if (connect) WinHttpCloseHandle(connect);
            return fail(L"failed", detail);
        }
        net::Sending sending;
        if (!Send(p, r, watched, url, headers, nullptr, &sending)) {
            const DWORD e = GetLastError();
            Let(p);
            WinHttpCloseHandle(connect);
            if (sending.inside) return fail(L"blocked", Inside(url));
            return fail(Reason(e), ErrorText(e));
        }
        if (watched && FromInside(r, url)) {
            Let(p);
            WinHttpCloseHandle(connect);
            return fail(L"blocked", Inside(url));
        }
        DWORD status = 0, size = sizeof(status);
        WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX);
        HINTERNET ws = status == 101 ? WinHttpWebSocketCompleteUpgrade(r, 0) : nullptr;
        Let(p);
        WinHttpCloseHandle(connect);
        if (!ws) return fail(L"failed", status == 101 ? L"the socket could not be opened" : Format(L"the server answered %lu, not a socket", status));
        auto s = std::make_shared<Socket>();
        s->id = p->id;
        s->component = p->component;
        s->url = url;
        s->ws = ws;
        s->filled = Now();
        {
            std::lock_guard<std::mutex> hold(lock_);
            sockets_[s->id] = s;
        }
        if (!Answer(p, {expr::Value::Boolean(true)})) {
            // Its time ran out while it opened: nobody waits for it.
            CloseSocket(s->id, false, L"");
            return;
        }
        out_->Log(p->component, L"network: socket " + written + L" -- open");
        std::thread([this, s] { Read(s); }).detach();
        std::thread([this, s] { Write(s); }).detach();
    }

    std::shared_ptr<Socket> Find(uint64_t id) {
        std::lock_guard<std::mutex> hold(lock_);
        const auto it = sockets_.find(id);
        return it == sockets_.end() ? nullptr : it->second;
    }

    net::Policy PolicyOf(const std::wstring &component) {
        std::lock_guard<std::mutex> hold(lock_);
        const auto it = components_.find(component);
        return it == components_.end() ? net::Policy{} : it->second.policy;
    }

    void SocketSend(uint64_t id, const std::wstring &text) {
        std::shared_ptr<Socket> s = Find(id);
        if (!s) return;
        std::string bytes = ToUtf8(text);
        if (bytes.size() > net::kMaxMessage) {
            out_->Log(s->component, L"network: a message larger than 1 MiB was not sent");
            return;
        }
        std::lock_guard<std::mutex> hold(s->lock);
        if (s->closing) return;
        if (s->queued + bytes.size() > 4 * net::kMaxMessage) {
            out_->Log(s->component, L"network: the socket is not taking what is sent to it -- a message was dropped");
            return;
        }
        s->queued += bytes.size();
        s->outbox.push_back(std::move(bytes));
        s->wake.notify_one();
    }

    void Write(std::shared_ptr<Socket> s) {
        for (;;) {
            std::string bytes;
            HINTERNET ws = nullptr;
            {
                std::unique_lock<std::mutex> hold(s->lock);
                s->wake.wait(hold, [&] { return s->closing || !s->outbox.empty(); });
                if (s->closing) return;
                bytes = std::move(s->outbox.front());
                s->outbox.pop_front();
                s->queued -= bytes.size();
                ws = s->ws;
            }
            const DWORD e = WinHttpWebSocketSend(ws, WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE, bytes.data(), (DWORD)bytes.size());
            if (e != ERROR_SUCCESS) return CloseSocket(s->id, true, Format(L"sending failed (%lu)", e));
        }
    }

    void Read(std::shared_ptr<Socket> s) {
        std::string message;
        std::vector<char> buffer(64 * 1024);
        bool binary = false;
        for (;;) {
            DWORD read = 0;
            WINHTTP_WEB_SOCKET_BUFFER_TYPE type{};
            const DWORD e = WinHttpWebSocketReceive(s->ws, buffer.data(), (DWORD)buffer.size(), &read, &type);
            if (e != ERROR_SUCCESS) return CloseSocket(s->id, true, Format(L"the connection broke (%lu)", e));
            if (type == WINHTTP_WEB_SOCKET_CLOSE_BUFFER_TYPE) {
                USHORT code = 0;
                BYTE reason[WINHTTP_WEB_SOCKET_MAX_CLOSE_REASON_LENGTH]{};
                DWORD n = 0;
                WinHttpWebSocketQueryCloseStatus(s->ws, &code, reason, sizeof(reason), &n);
                return CloseSocket(s->id, true, Format(L"closed by the server (%u) %s", code, FromBytes(std::string((const char *)reason, n)).c_str()));
            }
            const bool fragment = type == WINHTTP_WEB_SOCKET_UTF8_FRAGMENT_BUFFER_TYPE || type == WINHTTP_WEB_SOCKET_BINARY_FRAGMENT_BUFFER_TYPE;
            binary = type == WINHTTP_WEB_SOCKET_BINARY_MESSAGE_BUFFER_TYPE || type == WINHTTP_WEB_SOCKET_BINARY_FRAGMENT_BUFFER_TYPE;
            if (message.size() + read > net::kMaxMessage) {
                WinHttpWebSocketShutdown(s->ws, 1009, nullptr, 0);
                return CloseSocket(s->id, true, L"a message larger than 1 MiB came");
            }
            message.append(buffer.data(), read);
            if (fragment) continue;
            if (!binary) Pass(s, message);  // binary messages are not passed on
            message.clear();
        }
    }

    // Passes a message on, if the socket has not passed on too many lately.
    void Pass(const std::shared_ptr<Socket> &s, const std::string &bytes) {
        const double now = Now();
        s->tokens = std::min(net::kMessageBurst, s->tokens + (now - s->filled) * net::kMessagesPerSecond);
        s->filled = now;
        if (s->tokens < 1) return;
        s->tokens -= 1;
        Message m;
        m.kind = Kind::WsMessage;
        m.id = s->id;
        m.text = FromBytes(bytes);
        out_->Send(m);
    }

    // `tell`: the backend hears WsClosed with `why` (the server or the network closed it); a close the
    // backend asked for, or its ending, is not told back.
    void CloseSocket(uint64_t id, bool tell, const std::wstring &why) {
        std::shared_ptr<Socket> s;
        {
            std::lock_guard<std::mutex> hold(lock_);
            const auto it = sockets_.find(id);
            if (it == sockets_.end()) return;
            s = it->second;
            sockets_.erase(it);
        }
        HINTERNET ws = nullptr;
        {
            std::lock_guard<std::mutex> hold(s->lock);
            s->closing = true;
            ws = s->ws;
            s->ws = nullptr;
            s->wake.notify_all();
        }
        if (ws) {
            WinHttpWebSocketShutdown(ws, WINHTTP_WEB_SOCKET_SUCCESS_CLOSE_STATUS, nullptr, 0);
            WinHttpCloseHandle(ws);
        }
        if (tell) {
            Message m;
            m.kind = Kind::WsClosed;
            m.id = id;
            m.text = why;
            out_->Send(m);
            out_->Log(s->component, L"network: a socket closed -- " + why);
        }
    }

    Out *out_;
    const bool loopback_;  // the process for this computer's own addresses
    HINTERNET session_ = nullptr;
    std::mutex lock_;
    std::map<std::wstring, Component> components_;
    std::vector<std::shared_ptr<Pending>> pending_;
    size_t active_ = 0;
    std::map<uint64_t, std::shared_ptr<Socket>> sockets_;
};

}  // namespace

int wmain(int argc, wchar_t **argv) {
    _set_invalid_parameter_handler([](const wchar_t *, const wchar_t *, const wchar_t *, unsigned, uintptr_t) {});
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    if (argc != 3 && !(argc == 4 && !wcscmp(argv[3], L"loopback"))) return kExitArguments;
    const bool loopback = argc == 4;
    if (!Sandboxed(loopback)) return kExitNotSandboxed;
    WSADATA wsa{};
    WSAStartup(MAKEWORD(2, 2), &wsa);
    HANDLE in = reinterpret_cast<HANDLE>(_wcstoui64(argv[1], nullptr, 10));
    HANDLE out = reinterpret_cast<HANDLE>(_wcstoui64(argv[2], nullptr, 10));
    Out sender(out);
    Fetcher fetcher(&sender, loopback);
    std::string payload;
    while (ReadFrame(in, &payload, kMaxMessage)) {
        Message m;
        if (!Decode(payload, &m)) return kExitProtocol;
        fetcher.Take(m);
    }
    // The agent went away: everything goes with the process.
    ExitProcess(0);
}
