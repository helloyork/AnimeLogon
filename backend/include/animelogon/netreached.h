// Where the connection of a WinHTTP request goes, and a watch on a request for a name of the internet that
// keeps it out of the local network. The network process (backend/src/fetcher.cpp) looks up where such a name
// leads before it asks WinHTTP for it, but WinHTTP looks the name up again when it connects, and whoever owns
// the name may give the two different answers. So the far end of the connection itself is asked for: just
// before the request is written to it, and again once it has answered (netallow.h, LeadsIntoLocalNetwork).
#pragma once

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <winhttp.h>

#include <string>

#include "animelogon/netallow.h"

namespace animelogon::backend::net {

// The far end of the connection `request` goes over: the address as text (an IPv4 one may come mapped into
// IPv6, ::ffff:1.2.3.4) and the port. False when WinHTTP does not say: it says nothing before there is a
// connection, and does once the request has been answered. Its documentation promises no more than that; in
// fact it also says from the moment the request is about to be sent, on Windows 10 (22H2) and Windows 11
// alike, which is what BeforeSending goes by.
inline bool Reached(HINTERNET request, std::wstring *address, int *port) {
    WINHTTP_CONNECTION_INFO info{};
    info.cbSize = sizeof(info);
    DWORD size = sizeof(info);
    if (!WinHttpQueryOption(request, WINHTTP_OPTION_CONNECTION_INFO, &info, &size)) return false;
    wchar_t text[64]{};
    const SOCKADDR_STORAGE &end = info.RemoteAddress;
    if (end.ss_family == AF_INET) {
        const sockaddr_in *a = reinterpret_cast<const sockaddr_in *>(&end);
        if (!InetNtopW(AF_INET, &a->sin_addr, text, ARRAYSIZE(text))) return false;
        *port = ntohs(a->sin_port);
    } else if (end.ss_family == AF_INET6) {
        const sockaddr_in6 *a = reinterpret_cast<const sockaddr_in6 *>(&end);
        if (!InetNtopW(AF_INET6, &a->sin6_addr, text, ARRAYSIZE(text))) return false;
        *port = ntohs(a->sin6_port);
    } else {
        return false;
    }
    *address = text;
    return true;
}

// A request for a name of the internet, watched from just before it is sent.
struct Sending {
    int port = 0;         // of the address the request is for
    bool inside = false;  // set once the request was let go of unsent, for where its connection led
    // Lets go of the request: closes its handle, once, whoever else may be about to. Whoever sends gives it.
    void (*let)(void *whose, HINTERNET request) = nullptr;
    void *whose = nullptr;
};

// The status callback that keeps the watch. Set on the request with
//   WinHttpSetStatusCallback(request, BeforeSending, WINHTTP_CALLBACK_STATUS_SENDING_REQUEST, 0)
// and given its Sending as the context of WinHttpSendRequest; the Sending outlives the request handle. WinHTTP
// calls it on the thread that sends, inside the call that sends, each time it is about to write the request
// to a connection, a new one or one it kept. A connection that leads into the local network is not written
// to: the request's handle is closed, which ends the call with ERROR_WINHTTP_OPERATION_CANCELLED, and nothing
// but the connection itself has reached whatever is there. Where WinHTTP does not yet say where the
// connection goes, the request is sent, and looked at again once it is answered.
inline void CALLBACK BeforeSending(HINTERNET request, DWORD_PTR context, DWORD status, LPVOID, DWORD) {
    Sending *sending = reinterpret_cast<Sending *>(context);
    if (status != WINHTTP_CALLBACK_STATUS_SENDING_REQUEST || !sending || sending->inside) return;
    std::wstring address;
    int port = 0;
    if (!Reached(request, &address, &port) || !netallow::LeadsIntoLocalNetwork(address, port, sending->port)) return;
    sending->inside = true;
    if (sending->let) sending->let(sending->whose, request);
}

}  // namespace animelogon::backend::net
