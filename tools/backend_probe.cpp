// backend_probe: what a sandbox started from the signed-in person's token can reach, run on a test
// machine while that person's computer is locked. It starts two children of itself in the same
// sandbox shell backends run in (animelogon/sandbox.h):
//   a  no capabilities, as backend.exe: can it talk to its parent over an inherited pipe and a named
//      pipe the parent makes for it, and is every network path closed to it?
//   b  internetClient and privateNetworkClientServer: can it resolve names, fetch an internet URL and
//      reach an address on the local network? (A network process for backends would be such a child.)
// and does the same network checks itself, as the person, for comparison. Every line is a result;
// nothing is judged here.
//
//   backend_probe [--out <file>] [--url <https url>] [--lan <ipv4>[:port]] [--ip <ipv4>[:port]]
//
// --lan defaults to the default gateway, port 80; --ip, an internet address reached without a name,
// defaults to 1.1.1.1:443; --url to http://www.msftconnecttest.com/connecttest.txt (what Windows
// itself fetches to see whether it is online).
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <sddl.h>
#include <winhttp.h>
#include <wtsapi32.h>

#include <cstdio>
#include <string>
#include <vector>

#include "animelogon/sandbox.h"
#include "animelogon/text.h"

using namespace animelogon;

namespace {

std::string Narrow(const std::wstring &s) { return ToUtf8(s); }

std::string Code(const char *what, long code) { return std::string(what) + "(" + std::to_string(code) + ")"; }

// A TCP connection to `host`:`port`, at most 4 seconds.
std::string Tcp(const std::string &host, const std::string &port) {
    addrinfo hints{}, *found = nullptr;
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    if (int e = getaddrinfo(host.c_str(), port.c_str(), &hints, &found)) return Code("unresolved", e);
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) {
        freeaddrinfo(found);
        return Code("socket", WSAGetLastError());
    }
    u_long nonblocking = 1;
    ioctlsocket(s, FIONBIO, &nonblocking);
    std::string result;
    if (connect(s, found->ai_addr, (int)found->ai_addrlen) == 0) {
        result = "ok";
    } else if (WSAGetLastError() != WSAEWOULDBLOCK) {
        result = Code("failed", WSAGetLastError());
    } else {
        fd_set writable, failed;
        FD_ZERO(&writable);
        FD_ZERO(&failed);
        FD_SET(s, &writable);
        FD_SET(s, &failed);
        timeval wait{4, 0};
        const int n = select(0, nullptr, &writable, &failed, &wait);
        if (n == 0) {
            result = "timeout";
        } else if (FD_ISSET(s, &writable)) {
            result = "ok";
        } else {
            int error = 0, length = sizeof(error);
            getsockopt(s, SOL_SOCKET, SO_ERROR, (char *)&error, &length);
            result = Code(error == WSAECONNREFUSED ? "refused" : "failed", error);
        }
    }
    closesocket(s);
    freeaddrinfo(found);
    return result;
}

std::string Dns(const std::string &host) {
    addrinfo hints{}, *found = nullptr;
    hints.ai_family = AF_UNSPEC;
    if (int e = getaddrinfo(host.c_str(), nullptr, &hints, &found)) return Code("failed", e);
    freeaddrinfo(found);
    return "ok";
}

// An HTTP GET of `url`: its status, or the error.
std::string Http(const std::wstring &url) {
    URL_COMPONENTS parts{sizeof(parts)};
    wchar_t host[256]{}, path[2048]{};
    parts.lpszHostName = host;
    parts.dwHostNameLength = ARRAYSIZE(host);
    parts.lpszUrlPath = path;
    parts.dwUrlPathLength = ARRAYSIZE(path);
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &parts)) return Code("badurl", GetLastError());
    HINTERNET session = WinHttpOpen(L"AnimeLogon probe", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) return Code("open", GetLastError());
    WinHttpSetTimeouts(session, 5000, 5000, 5000, 5000);
    std::string result;
    HINTERNET connection = WinHttpConnect(session, host, parts.nPort, 0);
    HINTERNET request = connection ? WinHttpOpenRequest(connection, L"GET", path, nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                                        parts.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0)
                                   : nullptr;
    if (request && WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
        WinHttpReceiveResponse(request, nullptr)) {
        DWORD status = 0, size = sizeof(status);
        WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &size,
                            WINHTTP_NO_HEADER_INDEX);
        result = "status(" + std::to_string(status) + ")";
    } else {
        result = Code("failed", GetLastError());
    }
    if (request) WinHttpCloseHandle(request);
    if (connection) WinHttpCloseHandle(connection);
    WinHttpCloseHandle(session);
    return result;
}

struct Targets {
    std::wstring url = L"http://www.msftconnecttest.com/connecttest.txt";
    std::string lanHost, lanPort = "80", ipHost = "1.1.1.1", ipPort = "443";
};

std::string Network(const Targets &t) {
    URL_COMPONENTS parts{sizeof(parts)};
    wchar_t host[256]{};
    parts.lpszHostName = host;
    parts.dwHostNameLength = ARRAYSIZE(host);
    WinHttpCrackUrl(t.url.c_str(), 0, 0, &parts);
    return "dns=" + Dns(Narrow(host)) + " tcp-internet=" + Tcp(t.ipHost, t.ipPort) + " http=" + Http(t.url) +
           " lan=" + (t.lanHost.empty() ? std::string("none") : Tcp(t.lanHost, t.lanPort));
}

std::string Gateway() {
    ULONG size = 16 * 1024;
    std::vector<BYTE> buffer(size);
    auto *a = reinterpret_cast<IP_ADAPTER_ADDRESSES *>(buffer.data());
    if (GetAdaptersAddresses(AF_INET, GAA_FLAG_INCLUDE_GATEWAYS, nullptr, a, &size) != NO_ERROR) return {};
    for (; a; a = a->Next) {
        if (a->OperStatus != IfOperStatusUp) continue;
        for (auto *g = a->FirstGatewayAddress; g; g = g->Next) {
            char text[64]{};
            const auto *in = reinterpret_cast<sockaddr_in *>(g->Address.lpSockaddr);
            if (in->sin_family == AF_INET && inet_ntop(AF_INET, &in->sin_addr, text, sizeof(text))) return text;
        }
    }
    return {};
}

void Split(const std::string &value, std::string *host, std::string *port) {
    const size_t colon = value.find(':');
    *host = value.substr(0, colon);
    if (colon != std::string::npos) *port = value.substr(colon + 1);
}

// The child: what it can reach, written to its parent through the inherited pipe.
int Child(HANDLE out, const std::wstring &pipe, const Targets &t) {
    auto say = [&](const std::string &line) {
        DWORD wrote = 0;
        WriteFile(out, line.data(), (DWORD)line.size(), &wrote, nullptr);
    };
    HANDLE token = nullptr;
    DWORD container = 0, n = 0, count = 0;
    OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token);
    GetTokenInformation(token, TokenIsAppContainer, &container, sizeof(container), &n);
    std::vector<BYTE> caps(4096);
    if (GetTokenInformation(token, TokenCapabilities, caps.data(), (DWORD)caps.size(), &n))
        count = reinterpret_cast<TOKEN_GROUPS *>(caps.data())->GroupCount;
    CloseHandle(token);
    say("started=yes appcontainer=" + std::string(container ? "yes" : "no") + " capabilities=" + std::to_string(count) + " inherited-pipe=ok");
    HANDLE named = CreateFileW(pipe.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    if (named == INVALID_HANDLE_VALUE) {
        say(" named-pipe=" + Code("failed", GetLastError()));
    } else {
        DWORD wrote = 0;
        const bool ok = WriteFile(named, "hello", 5, &wrote, nullptr) && wrote == 5;
        say(std::string(" named-pipe=") + (ok ? "ok" : Code("write", GetLastError())));
        CloseHandle(named);
    }
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
    say(" " + Network(t));
    return 0;
}

// Starts a child in the sandbox with `capabilities` and gives back what it said.
std::string Probe(const std::wstring &self, const std::vector<std::wstring> &capabilities, const Targets &t, const wchar_t *tag) {
    SECURITY_ATTRIBUTES inherit{sizeof(inherit), nullptr, TRUE};
    HANDLE read = nullptr, write = nullptr;
    if (!CreatePipe(&read, &write, &inherit, 64 * 1024)) return Code("started=no pipe", GetLastError());
    SetHandleInformation(read, HANDLE_FLAG_INHERIT, 0);
    // A named pipe the child may open: the person and any AppContainer, at low integrity.
    const std::wstring name = L"\\\\.\\pipe\\AnimeLogon.Probe." + std::to_wstring(GetCurrentProcessId()) + L"." + tag;
    PSECURITY_DESCRIPTOR sd = nullptr;
    ConvertStringSecurityDescriptorToSecurityDescriptorW(sandbox::SharedSddl().c_str(), SDDL_REVISION_1, &sd, nullptr);
    SECURITY_ATTRIBUTES sa{sizeof(sa), sd, FALSE};
    HANDLE server = CreateNamedPipeW(name.c_str(), PIPE_ACCESS_INBOUND | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
                                     PIPE_TYPE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, 0, 4096, 0, &sa);
    if (sd) LocalFree(sd);
    OVERLAPPED ov{};
    ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (server != INVALID_HANDLE_VALUE) ConnectNamedPipe(server, &ov);
    auto quote = [](const std::wstring &s) { return L"\"" + s + L"\""; };
    sandbox::Options o;
    o.program = self;
    o.arguments = L"--child " + std::to_wstring(reinterpret_cast<uintptr_t>(write)) + L" " + quote(name) + L" " + quote(t.url) + L" " +
                  quote(FromUtf8(t.lanHost) + L":" + FromUtf8(t.lanPort)) + L" " + quote(FromUtf8(t.ipHost) + L":" + FromUtf8(t.ipPort));
    o.inherit = {write};
    o.memory = 256ull * 1024 * 1024;
    o.capabilities = capabilities;
    o.profile = L"AnimeLogon.Probe";
    std::wstring why;
    sandbox::Process child;
    const bool started = child.Start(o, &why);
    CloseHandle(write);
    std::string said;
    if (!started) {
        said = "started=no why=" + Narrow(why);
    } else {
        WaitForSingleObject(child.process(), 60000);
        char buffer[4096];
        DWORD got = 0;
        while (ReadFile(read, buffer, sizeof(buffer), &got, nullptr) && got) said.append(buffer, got);
        said += " exit=" + std::to_string(child.ExitCode());
        if (server != INVALID_HANDLE_VALUE) {
            DWORD connected = 0;
            const bool came = WaitForSingleObject(ov.hEvent, 0) == WAIT_OBJECT_0 && GetOverlappedResult(server, &ov, &connected, FALSE);
            char hello[8]{};
            DWORD n = 0;
            OVERLAPPED rov{};
            rov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            bool heard = false;
            if (came && (ReadFile(server, hello, 5, &n, &rov) || GetLastError() == ERROR_IO_PENDING) &&
                WaitForSingleObject(rov.hEvent, 2000) == WAIT_OBJECT_0 && GetOverlappedResult(server, &rov, &n, FALSE))
                heard = n == 5 && std::string(hello, 5) == "hello";
            CloseHandle(rov.hEvent);
            said += std::string(" parent-read-named=") + (heard ? "hello" : "nothing");
        }
    }
    if (server != INVALID_HANDLE_VALUE) {
        CancelIoEx(server, &ov);
        CloseHandle(server);
    }
    CloseHandle(ov.hEvent);
    CloseHandle(read);
    return said;
}

}  // namespace

int wmain(int argc, wchar_t **argv) {
    Targets t;
    if (argc == 7 && std::wstring(argv[1]) == L"--child") {
        t.url = argv[4];
        Split(Narrow(argv[5]), &t.lanHost, &t.lanPort);
        Split(Narrow(argv[6]), &t.ipHost, &t.ipPort);
        if (t.lanHost.empty()) t.lanHost.clear();
        return Child(reinterpret_cast<HANDLE>(_wcstoui64(argv[2], nullptr, 10)), argv[3], t);
    }
    std::wstring outPath;
    std::string lan;
    for (int i = 1; i + 1 < argc; i += 2) {
        const std::wstring k = argv[i];
        if (k == L"--out") outPath = argv[i + 1];
        else if (k == L"--url") t.url = argv[i + 1];
        else if (k == L"--lan") lan = Narrow(argv[i + 1]);
        else if (k == L"--ip") Split(Narrow(argv[i + 1]), &t.ipHost, &t.ipPort);
    }
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
    if (lan.empty()) lan = Gateway();
    Split(lan, &t.lanHost, &t.lanPort);
    std::string report;
    auto line = [&](const std::string &s) {
        report += s + "\r\n";
        std::printf("%s\n", s.c_str());
    };
    wchar_t user[256]{};
    DWORD n = ARRAYSIZE(user);
    GetUserNameW(user, &n);
    DWORD session = 0;
    ProcessIdToSessionId(GetCurrentProcessId(), &session);
    bool locked = false;
    WTSINFOEXW *info = nullptr;
    DWORD bytes = 0;
    if (WTSQuerySessionInformationW(WTS_CURRENT_SERVER_HANDLE, session, WTSSessionInfoEx, reinterpret_cast<LPWSTR *>(&info), &bytes)) {
        locked = info->Level == 1 && info->Data.WTSInfoExLevel1.SessionFlags == WTS_SESSIONSTATE_LOCK;
        WTSFreeMemory(info);
    }
    HANDLE token = nullptr;
    TOKEN_ELEVATION elevation{};
    OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token);
    GetTokenInformation(token, TokenElevation, &elevation, sizeof(elevation), &n);
    CloseHandle(token);
    line("probe: user=" + Narrow(user) + " session=" + std::to_string(session) + " console=" + std::to_string(WTSGetActiveConsoleSessionId()) +
         " locked=" + (locked ? "yes" : "no") + " elevated=" + (elevation.TokenIsElevated ? "yes" : "no"));
    line("probe: url=" + Narrow(t.url) + " ip=" + t.ipHost + ":" + t.ipPort + " lan=" + (t.lanHost.empty() ? "none" : t.lanHost + ":" + t.lanPort));
    line("parent: " + Network(t));
    wchar_t self[MAX_PATH * 2]{};
    GetModuleFileNameW(nullptr, self, ARRAYSIZE(self));
    line("a: " + Probe(self, {}, t, L"a"));
    line("b: " + Probe(self, {sandbox::kInternetClient, sandbox::kPrivateNetwork}, t, L"b"));
    if (!outPath.empty()) {
        HANDLE f = CreateFileW(outPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        DWORD wrote = 0;
        if (f != INVALID_HANDLE_VALUE) WriteFile(f, report.data(), (DWORD)report.size(), &wrote, nullptr), CloseHandle(f);
    }
    return 0;
}
