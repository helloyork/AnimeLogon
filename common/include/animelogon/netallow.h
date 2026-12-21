// The addresses a format 2 component's backend may reach (alc.h <permissions>), and the addresses its
// requests go to, as AnimeLogon reads both: at import, where a list that breaks the rules keeps the
// component out, and in the network process (backend/src/fetcher.cpp), which checks every request
// and every redirect against the list before anything is sent.
//
// An entry of the list is written <http url="https://api.example.com/v1/*" description="..."/> (or
// <websocket url="wss://...">) in <permissions>:
//   scheme   https, http (fetch) or wss, ws (ws.connect), always written
//   host     a name, or *. and a name: the name's subdomains at any depth, never the name itself.
//            The name after *. may not be a public suffix (psl.h): *.example.com, *.api.example.com
//            are entries; *.com, *.co.uk, *.github.io, *.local are not. An IPv4 address in four
//            decimal parts, or an IPv6 address in brackets, written whole; no wildcard in either.
//   port     optional; without it the scheme's own (443, 80)
//   path     optional, from '/'; '*' in it stands for any characters, '/' included. Without a path
//            the entry covers every path of the host.
// No user name or password, query or fragment. A request matches when its scheme, host and port are
// the entry's and its path matches the entry's path; its query is not looked at.
//
// The local network: an entry whose host is a private, loopback or link-local address, a name of
// one label, or a name under .local, .lan, .home.arpa, .internal or .localhost, is a local-network
// entry; the install confirmation lists those apart. A request to an entry that is not one may not
// end up at such an address (a name on the internet that leads into the local network).
//
// This computer: an entry whose host is localhost, 127.0.0.1 or [::1] reaches a program on this
// computer. It is a local-network entry too, but the install confirmation lists it apart again, and
// its requests leave from a process of their own (backend/src/netclient.cpp), since the sandbox the
// others leave from cannot reach this computer's own addresses.
#pragma once

#include <string>
#include <string_view>

namespace animelogon::alc {
struct Component;
}

namespace animelogon::netallow {

enum class Scheme { Https, Http, Wss, Ws };
const wchar_t *SchemeName(Scheme s);
int DefaultPort(Scheme s);
// Whether a scheme is fetch's (http, https) rather than ws.connect's (ws, wss).
inline bool IsWeb(Scheme s) { return s == Scheme::Https || s == Scheme::Http; }

constexpr size_t kMaxUrl = 8192;       // characters of an address a request goes to
constexpr size_t kMaxEntries = 32;     // <allow> entries of one component
constexpr size_t kMaxEntryText = 512;  // characters of one entry's url

// An address a request goes to, after the checks below.
struct Url {
    Scheme scheme = Scheme::Https;
    std::wstring host;  // lowercase; an IDN as its ASCII (punycode) form; an IPv6 address without brackets
    bool ip = false;    // the host is an address
    bool ipv6 = false;
    int port = 443;
    std::wstring path;   // from '/', as written (percent-escapes kept)
    std::wstring query;  // after '?', without it; empty for none
    // The address to send: scheme://host[:port]path[?query], the port only when it is not the
    // scheme's own; never a fragment.
    std::wstring Text() const;
};

// Reads an absolute address: one of the four schemes, a host as above (a name with no wildcard),
// an optional port, a path. Refused: a user name or password, a host that is not a name or an
// address (a name whose last label is all digits is taken for a mangled address and refused),
// characters that are not printable ASCII outside the host, a backslash, and "." or ".." segments
// in the path, escaped or not. A fragment is dropped.
bool ParseUrl(std::wstring_view text, Url *out, std::wstring *why = nullptr);

// One entry of the list.
struct Pattern {
    Scheme scheme = Scheme::Https;
    std::wstring host;      // as Url::host; for a wildcard, the name after "*."
    bool wildcard = false;
    bool ip = false, ipv6 = false;
    int port = 443;
    std::wstring path = L"/*";
    bool lan = false;       // a local-network entry
    bool loopback = false;  // an entry of this computer's: localhost, 127.0.0.1, [::1]
    std::wstring Text() const;  // as it would be written, the port only when not the scheme's own
};

// Reads an entry as written in url="...": the rules above but the public suffixes (Admissible).
bool ParsePattern(std::wstring_view text, Pattern *out, std::wstring *why = nullptr);
// Whether a wildcard entry stands for the subdomains of one registrable domain: the name after "*."
// is not a public suffix (psl.h). Entries without a wildcard always are. In psl.cpp, so that only
// the programs that check lists carry the list of suffixes.
bool Admissible(const Pattern &pattern, std::wstring *why = nullptr);
bool Matches(const Pattern &pattern, const Url &url);

// The address a person writes in a Feed <host> module: scheme://host[:port], the scheme http or
// https, a name (no wildcard) or an address, nothing after the port but an optional '/'. As an entry
// it covers every path of that host and port, over its scheme and the WebSocket scheme beside it
// (http and ws, https and wss): `web` and `socket` get both entries.
bool ParseOrigin(std::wstring_view text, Pattern *web, Pattern *socket, std::wstring *why = nullptr);

// Whether a host as read above is in the local network: see the top of this file.
bool IsLocalHost(const std::wstring &host, bool ip, bool ipv6);
// Whether an address, as text (four decimal parts, or IPv6 without brackets), is private, loopback,
// link-local, shared (100.64.0.0/10) or unspecified.
bool IsLocalAddress(const std::wstring &address);
// Whether the connection a request for a name of the internet at `port` goes over leads into the local
// network instead: `address` and `reached` are its far end. A name's addresses are its owner's to change
// from one moment to the next, so what it led to when it was looked up says nothing of where the
// connection is then made. A connection to another port is not to the name at all but to the person's
// proxy, which may well stand in the local network, and is not this.
bool LeadsIntoLocalNetwork(const std::wstring &address, int reached, int port);
// Whether a host as read above is this computer: localhost, or the address 127.0.0.1 or ::1 however
// it is spelt. No other name is, whatever it leads to.
bool IsLoopbackHost(const std::wstring &host, bool ip);
// Whether an address, as text, is a loopback address: 127.0.0.0/8, ::1, or 127.x mapped into IPv6.
bool IsLoopbackAddress(const std::wstring &address);

// The whole of the addresses a component declares as the import checks them (in psl.cpp): every url
// entry reads and is admissible, and every host entry names one of its Feed <host> modules. A
// component with <secret> modules declares addresses.
bool CheckComponent(const alc::Component &component, std::wstring *why = nullptr);

}  // namespace animelogon::netallow
