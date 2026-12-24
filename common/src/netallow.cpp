#include "animelogon/netallow.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include <cwctype>
#include <vector>

#include "animelogon/text.h"

namespace animelogon::netallow {
namespace {

bool Fail(std::wstring *why, const std::wstring &what) {
    if (why) *why = what;
    return false;
}

bool IsAsciiDigit(wchar_t c) { return c >= L'0' && c <= L'9'; }
bool IsAsciiAlpha(wchar_t c) { return (c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z'); }

std::wstring Lower(std::wstring_view s) {
    std::wstring out(s);
    for (wchar_t &c : out)
        if (c >= L'A' && c <= L'Z') c = (wchar_t)(c - L'A' + L'a');
    return out;
}

bool SchemeOf(std::wstring_view text, Scheme *out) {
    const std::wstring s = Lower(text);
    if (s == L"https") *out = Scheme::Https;
    else if (s == L"http") *out = Scheme::Http;
    else if (s == L"wss") *out = Scheme::Wss;
    else if (s == L"ws") *out = Scheme::Ws;
    else return false;
    return true;
}

// Four decimal parts of 0..255 without leading zeros.
bool ParseIpv4(std::wstring_view s) {
    int parts = 0;
    size_t i = 0;
    while (i <= s.size()) {
        size_t j = i;
        while (j < s.size() && IsAsciiDigit(s[j])) ++j;
        if (j == i || j - i > 3 || (j - i > 1 && s[i] == L'0')) return false;
        const int v = std::stoi(std::wstring(s.substr(i, j - i)));
        if (v > 255) return false;
        ++parts;
        if (j == s.size()) break;
        if (s[j] != L'.' || parts == 4) return false;
        i = j + 1;
    }
    return parts == 4;
}

// An IPv6 address without brackets, as its canonical text; false for anything else, a zone too.
bool ParseIpv6(std::wstring_view s, std::wstring *canonical) {
    if (s.empty() || s.size() > 45 || s.find(L'%') != std::wstring_view::npos) return false;
    for (wchar_t c : s)
        if (!(IsAsciiDigit(c) || (c >= L'a' && c <= L'f') || (c >= L'A' && c <= L'F') || c == L':' || c == L'.')) return false;
    IN6_ADDR a{};
    const std::wstring text(s);
    if (InetPtonW(AF_INET6, text.c_str(), &a) != 1) return false;
    wchar_t out[64]{};
    if (!InetNtopW(AF_INET6, &a, out, ARRAYSIZE(out))) return false;
    *canonical = out;
    return true;
}

// A name: labels of letters, digits, '-' and '_' (not starting or ending with '-'), 63 characters
// at most each, 253 in all, no trailing dot; an IDN as its ASCII form. Lowercased.
bool ParseName(std::wstring_view raw, std::wstring *out, std::wstring *why) {
    if (raw.empty()) return Fail(why, L"the address has no host");
    std::wstring name(raw);
    bool ascii = true;
    for (wchar_t c : name)
        if (c >= 0x80) ascii = false;
    if (!ascii) {
        wchar_t buffer[512];
        const int n = IdnToAscii(IDN_USE_STD3_ASCII_RULES, name.c_str(), (int)name.size(), buffer, ARRAYSIZE(buffer));
        if (n <= 0) return Fail(why, L"the host " + name + L" is not a name");
        name.assign(buffer, (size_t)n);
    }
    name = Lower(name);
    if (name.size() > 253) return Fail(why, L"the host is longer than 253 characters");
    size_t start = 0;
    std::wstring last;
    while (true) {
        const size_t dot = name.find(L'.', start);
        const std::wstring label = name.substr(start, dot == std::wstring::npos ? std::wstring::npos : dot - start);
        if (label.empty() || label.size() > 63) return Fail(why, L"the host " + name + L" is not a name");
        for (wchar_t c : label)
            if (!(IsAsciiAlpha(c) || IsAsciiDigit(c) || c == L'-' || c == L'_')) return Fail(why, L"the host " + name + L" is not a name");
        if (label.front() == L'-' || label.back() == L'-') return Fail(why, L"the host " + name + L" is not a name");
        last = label;
        if (dot == std::wstring::npos) break;
        start = dot + 1;
    }
    // "2130706433" or "127.1" would be read as addresses by some: written so, they are refused.
    bool digits = true;
    for (wchar_t c : last)
        if (!IsAsciiDigit(c)) digits = false;
    if (digits) return Fail(why, L"the host " + name + L" is neither a name nor an address written in full");
    *out = name;
    return true;
}

// The host and port of an authority (no user info): out gets the host as Url keeps it.
bool ParseAuthority(std::wstring_view authority, bool wildcardAllowed, std::wstring *host, bool *wildcard, bool *ip, bool *ipv6,
                    int *port, bool *hasPort, std::wstring *why) {
    *wildcard = *ip = *ipv6 = *hasPort = false;
    if (authority.find(L'@') != std::wstring_view::npos) return Fail(why, L"an address may not hold a user name or password");
    std::wstring_view h = authority, p;
    if (!authority.empty() && authority[0] == L'[') {
        const size_t close = authority.find(L']');
        if (close == std::wstring_view::npos) return Fail(why, L"an IPv6 address is not closed with ]");
        h = authority.substr(1, close - 1);
        std::wstring_view rest = authority.substr(close + 1);
        if (!rest.empty()) {
            if (rest[0] != L':') return Fail(why, L"something follows the IPv6 address");
            p = rest.substr(1);
            *hasPort = true;
        }
        if (!ParseIpv6(h, host)) return Fail(why, L"the host is not an IPv6 address");
        *ip = *ipv6 = true;
    } else {
        const size_t colon = authority.rfind(L':');
        if (colon != std::wstring_view::npos) {
            h = authority.substr(0, colon);
            p = authority.substr(colon + 1);
            *hasPort = true;
        }
        if (h.size() >= 2 && h[0] == L'*' && h[1] == L'.') {
            if (!wildcardAllowed) return Fail(why, L"an address has no wildcard");
            *wildcard = true;
            h = h.substr(2);
        }
        if (h.find(L'*') != std::wstring_view::npos)
            return Fail(why, L"'*' may only be the whole leftmost label of a host, as in *.example.com");
        if (ParseIpv4(h)) {
            if (*wildcard) return Fail(why, L"an IP address is written whole, without a wildcard");
            *host = std::wstring(h);
            *ip = true;
        } else if (!ParseName(h, host, why)) {
            return false;
        }
    }
    if (*hasPort) {
        if (p.empty() || p.size() > 5) return Fail(why, L"the port is not a number from 1 to 65535");
        int v = 0;
        for (wchar_t c : p) {
            if (!IsAsciiDigit(c)) return Fail(why, L"the port is not a number from 1 to 65535");
            v = v * 10 + (c - L'0');
        }
        if (v < 1 || v > 65535 || (p.size() > 1 && p[0] == L'0')) return Fail(why, L"the port is not a number from 1 to 65535");
        *port = v;
    }
    return true;
}

bool IsHex(wchar_t c) { return IsAsciiDigit(c) || (c >= L'a' && c <= L'f') || (c >= L'A' && c <= L'F'); }

// A path from '/' of printable ASCII without '\\', and no "." or ".." segment, escaped or not.
// `star`: '*' may stand in it (a pattern's).
bool CheckPath(std::wstring_view path, std::wstring *why) {
    if (path.empty() || path[0] != L'/') return Fail(why, L"a path starts with /");
    for (size_t i = 0; i < path.size(); ++i) {
        const wchar_t c = path[i];
        if (c <= 0x20 || c >= 0x7F || c == L'\\' || c == L'"' || c == L'<' || c == L'>' || c == L'^' || c == L'`' || c == L'{' ||
            c == L'|' || c == L'}')
            return Fail(why, L"the path holds a character an address does not");
        if (c == L'%' && (i + 2 >= path.size() || !IsHex(path[i + 1]) || !IsHex(path[i + 2])))
            return Fail(why, L"the path holds a % that is not an escape");
    }
    size_t start = 1;
    while (start <= path.size()) {
        size_t end = path.find(L'/', start);
        if (end == std::wstring_view::npos) end = path.size();
        std::wstring seg = Lower(path.substr(start, end - start));
        // %2e is a dot as far as the server is concerned.
        for (size_t at; (at = seg.find(L"%2e")) != std::wstring::npos;) seg.replace(at, 3, L".");
        if (seg == L"." || seg == L"..") return Fail(why, L"the path holds a . or .. segment");
        start = end + 1;
    }
    return true;
}

// Whether `path` matches `pattern`, where '*' stands for any characters.
bool Glob(std::wstring_view pattern, std::wstring_view path) {
    size_t p = 0, s = 0, star = std::wstring_view::npos, mark = 0;
    while (s < path.size()) {
        if (p < pattern.size() && pattern[p] == L'*') {
            star = p++;
            mark = s;
        } else if (p < pattern.size() && pattern[p] == path[s]) {
            ++p;
            ++s;
        } else if (star != std::wstring_view::npos) {
            p = star + 1;
            s = ++mark;
        } else {
            return false;
        }
    }
    while (p < pattern.size() && pattern[p] == L'*') ++p;
    return p == pattern.size();
}

std::wstring HostText(const std::wstring &host, bool ipv6) { return ipv6 ? L"[" + host + L"]" : host; }

}  // namespace

const wchar_t *SchemeName(Scheme s) {
    switch (s) {
    case Scheme::Https: return L"https";
    case Scheme::Http: return L"http";
    case Scheme::Wss: return L"wss";
    case Scheme::Ws: return L"ws";
    }
    return L"https";
}

int DefaultPort(Scheme s) { return s == Scheme::Https || s == Scheme::Wss ? 443 : 80; }

std::wstring Url::Text() const {
    std::wstring out = std::wstring(SchemeName(scheme)) + L"://" + HostText(host, ipv6);
    if (port != DefaultPort(scheme)) out += L":" + std::to_wstring(port);
    out += path;
    if (!query.empty()) out += L"?" + query;
    return out;
}

std::wstring Pattern::Text() const {
    std::wstring out = std::wstring(SchemeName(scheme)) + L"://" + (wildcard ? L"*." : L"") + HostText(host, ipv6);
    if (port != DefaultPort(scheme)) out += L":" + std::to_wstring(port);
    return out + path;
}

bool ParseUrl(std::wstring_view text, Url *out, std::wstring *why) {
    if (text.empty() || text.size() > kMaxUrl) return Fail(why, L"an address is 1 to 8192 characters");
    const size_t sep = text.find(L"://");
    if (sep == std::wstring_view::npos) return Fail(why, L"an address starts with https://, http://, wss:// or ws://");
    Url u;
    if (!SchemeOf(text.substr(0, sep), &u.scheme)) return Fail(why, L"an address starts with https://, http://, wss:// or ws://");
    std::wstring_view rest = text.substr(sep + 3);
    const size_t hash = rest.find(L'#');
    if (hash != std::wstring_view::npos) rest = rest.substr(0, hash);
    const size_t end = rest.find_first_of(L"/?");
    const std::wstring_view authority = rest.substr(0, end);
    std::wstring_view tail = end == std::wstring_view::npos ? std::wstring_view() : rest.substr(end);
    for (wchar_t c : authority)
        if (c <= 0x20 || c == 0x7F || c == L'\\') return Fail(why, L"the host holds a character an address does not");
    bool wildcard = false, hasPort = false;
    u.port = DefaultPort(u.scheme);
    if (!ParseAuthority(authority, false, &u.host, &wildcard, &u.ip, &u.ipv6, &u.port, &hasPort, why)) return false;
    const size_t q = tail.find(L'?');
    std::wstring_view path = tail.substr(0, q);
    if (q != std::wstring_view::npos) {
        u.query = std::wstring(tail.substr(q + 1));
        for (wchar_t c : u.query)
            if (c <= 0x20 || c >= 0x7F || c == L'\\' || c == L'"' || c == L'<' || c == L'>' || c == L'`' || c == L'{' || c == L'}' || c == L'|' || c == L'^')
                return Fail(why, L"the query holds a character an address does not; escape it");
    }
    if (path.empty()) path = L"/";
    if (!CheckPath(path, why)) return false;
    u.path = std::wstring(path);
    *out = std::move(u);
    return true;
}

bool ParsePattern(std::wstring_view text, Pattern *out, std::wstring *why) {
    if (text.empty() || text.size() > kMaxEntryText) return Fail(why, L"an entry is 1 to 512 characters");
    const size_t sep = text.find(L"://");
    Pattern p;
    if (sep == std::wstring_view::npos || !SchemeOf(text.substr(0, sep), &p.scheme))
        return Fail(why, L"an entry starts with https://, http://, wss:// or ws://");
    std::wstring_view rest = text.substr(sep + 3);
    if (rest.find_first_of(L"?#") != std::wstring_view::npos) return Fail(why, L"an entry holds no query or fragment: its path is matched alone");
    const size_t slash = rest.find(L'/');
    const std::wstring_view authority = rest.substr(0, slash);
    for (wchar_t c : authority)
        if (c <= 0x20 || c == 0x7F || c == L'\\') return Fail(why, L"the host holds a character an address does not");
    bool hasPort = false;
    p.port = DefaultPort(p.scheme);
    if (!ParseAuthority(authority, true, &p.host, &p.wildcard, &p.ip, &p.ipv6, &p.port, &hasPort, why)) return false;
    if (slash != std::wstring_view::npos) {
        const std::wstring_view path = rest.substr(slash);
        if (!CheckPath(path, why)) return false;
        p.path = std::wstring(path);
    }
    p.lan = IsLocalHost(p.host, p.ip, p.ipv6);
    p.loopback = IsLoopbackHost(p.host, p.ip);
    *out = std::move(p);
    return true;
}

bool Matches(const Pattern &p, const Url &u) {
    if (p.scheme != u.scheme || p.port != u.port || p.ip != u.ip) return false;
    if (p.wildcard) {
        if (u.host.size() <= p.host.size() + 1) return false;
        if (u.host.compare(u.host.size() - p.host.size(), p.host.size(), p.host) != 0) return false;
        if (u.host[u.host.size() - p.host.size() - 1] != L'.') return false;
    } else if (p.host != u.host) {
        return false;
    }
    return Glob(p.path, u.path);
}

bool ParseOrigin(std::wstring_view text, Pattern *web, Pattern *socket, std::wstring *why) {
    std::wstring_view t = text;
    if (!t.empty() && t.back() == L'/') t.remove_suffix(1);
    const size_t sep = t.find(L"://");
    Scheme scheme = Scheme::Https;
    if (sep == std::wstring_view::npos || !SchemeOf(t.substr(0, sep), &scheme) || !IsWeb(scheme))
        return Fail(why, L"the address starts with http:// or https://");
    const std::wstring_view authority = t.substr(sep + 3);
    if (authority.empty() || authority.find_first_of(L"/?#") != std::wstring_view::npos)
        return Fail(why, L"the address is a host and an optional port, with nothing after them");
    Pattern p;
    p.scheme = scheme;
    p.port = DefaultPort(scheme);
    bool hasPort = false;
    for (wchar_t c : authority)
        if (c <= 0x20 || c == 0x7F || c == L'\\') return Fail(why, L"the host holds a character an address does not");
    if (!ParseAuthority(authority, false, &p.host, &p.wildcard, &p.ip, &p.ipv6, &p.port, &hasPort, why)) return false;
    p.path = L"/*";
    p.lan = IsLocalHost(p.host, p.ip, p.ipv6);
    p.loopback = IsLoopbackHost(p.host, p.ip);
    if (web) *web = p;
    if (socket) {
        *socket = p;
        socket->scheme = scheme == Scheme::Https ? Scheme::Wss : Scheme::Ws;
    }
    return true;
}

bool IsLocalAddress(const std::wstring &address) {
    IN_ADDR v4{};
    if (InetPtonW(AF_INET, address.c_str(), &v4) == 1) {
        const uint8_t *b = reinterpret_cast<const uint8_t *>(&v4);
        return b[0] == 10 || b[0] == 127 || b[0] == 0 || (b[0] == 172 && (b[1] & 0xF0) == 16) || (b[0] == 192 && b[1] == 168) ||
               (b[0] == 169 && b[1] == 254) || (b[0] == 100 && (b[1] & 0xC0) == 64);
    }
    IN6_ADDR v6{};
    if (InetPtonW(AF_INET6, address.c_str(), &v6) == 1) {
        const uint8_t *b = v6.u.Byte;
        bool zero = true;
        for (int i = 0; i < 15; ++i)
            if (b[i]) zero = false;
        if (zero && (b[15] == 0 || b[15] == 1)) return true;  // :: and ::1
        if ((b[0] & 0xFE) == 0xFC) return true;                // fc00::/7
        if (b[0] == 0xFE && (b[1] & 0xC0) == 0x80) return true;  // fe80::/10
        // An IPv4 address mapped into IPv6 is as local as the address.
        bool mapped = b[10] == 0xFF && b[11] == 0xFF;
        for (int i = 0; i < 10; ++i)
            if (b[i]) mapped = false;
        if (mapped) return IsLocalAddress(Format(L"%u.%u.%u.%u", b[12], b[13], b[14], b[15]));
        return false;
    }
    return false;
}

bool LeadsIntoLocalNetwork(const std::wstring &address, int reached, int port) { return reached == port && IsLocalAddress(address); }

bool IsLoopbackAddress(const std::wstring &address) {
    IN_ADDR v4{};
    if (InetPtonW(AF_INET, address.c_str(), &v4) == 1) return reinterpret_cast<const uint8_t *>(&v4)[0] == 127;
    IN6_ADDR v6{};
    if (InetPtonW(AF_INET6, address.c_str(), &v6) != 1) return false;
    const uint8_t *b = v6.u.Byte;
    bool zero = true;
    for (int i = 0; i < 15; ++i)
        if (b[i]) zero = false;
    if (zero) return b[15] == 1;
    bool mapped = b[10] == 0xFF && b[11] == 0xFF;
    for (int i = 0; i < 10; ++i)
        if (b[i]) mapped = false;
    return mapped && b[12] == 127;
}

bool IsLoopbackHost(const std::wstring &host, bool ip) {
    if (!ip) return host == L"localhost";
    IN_ADDR v4{};
    if (InetPtonW(AF_INET, host.c_str(), &v4) == 1) {
        const uint8_t *b = reinterpret_cast<const uint8_t *>(&v4);
        return b[0] == 127 && b[1] == 0 && b[2] == 0 && b[3] == 1;
    }
    IN6_ADDR v6{};
    if (InetPtonW(AF_INET6, host.c_str(), &v6) != 1) return false;
    for (int i = 0; i < 15; ++i)
        if (v6.u.Byte[i]) return false;
    return v6.u.Byte[15] == 1;
}

bool IsLocalHost(const std::wstring &host, bool ip, bool) {
    if (ip) return IsLocalAddress(host);
    if (host.find(L'.') == std::wstring::npos) return true;  // one label: a machine's name on the network
    for (const wchar_t *suffix : {L".local", L".lan", L".home.arpa", L".internal", L".localhost"}) {
        const size_t n = wcslen(suffix);
        if (host.size() > n && host.compare(host.size() - n, n, suffix) == 0) return true;
    }
    return false;
}

}  // namespace animelogon::netallow
