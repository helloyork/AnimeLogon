#include "animelogon/netpolicy.h"

#include <algorithm>
#include <cwctype>

#include "animelogon/text.h"

namespace animelogon::backend::net {
namespace {

bool Fail(std::wstring *why, const std::wstring &what) {
    if (why) *why = what;
    return false;
}

std::wstring Lower(std::wstring s) {
    for (wchar_t &c : s)
        if (c >= L'A' && c <= L'Z') c = (wchar_t)(c - L'A' + L'a');
    return s;
}

bool Patterns(const expr::Value &list, std::vector<netallow::Pattern> *out, std::wstring *why) {
    const expr::Table *t = list.table();
    if (!t || !t->fields.empty()) return Fail(why, L"a policy's patterns are a list");
    if (t->list.size() > 2 * netallow::kMaxEntries) return Fail(why, L"a policy has too many patterns");
    for (const expr::Value &v : t->list) {
        if (v.type() != expr::Value::Type::String) return Fail(why, L"a pattern is a text");
        netallow::Pattern p;
        std::wstring inner;
        if (!netallow::ParsePattern(v.string(), &p, &inner) || !netallow::Admissible(p, &inner)) return Fail(why, v.string() + L": " + inner);
        out->push_back(std::move(p));
    }
    return true;
}

// RFC 9110 token characters.
bool IsToken(const std::wstring &s) {
    if (s.empty()) return false;
    for (wchar_t c : s)
        if (!((c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z') || (c >= L'0' && c <= L'9') || std::wcschr(L"!#$%&'*+-.^_`|~", c)))
            return false;
    return true;
}

bool Forbidden(const std::wstring &name) {
    const std::wstring n = Lower(name);
    for (const wchar_t *f : {L"host", L"content-length", L"transfer-encoding", L"connection", L"upgrade", L"keep-alive", L"te", L"trailer", L"expect", L"accept-encoding"})
        if (n == f) return true;
    return n.rfind(L"proxy-", 0) == 0 || n.rfind(L"sec-websocket-", 0) == 0;
}

}  // namespace

bool ReadPolicy(const expr::Value &value, Policy *out, std::wstring *why) {
    const expr::Table *t = value.table();
    if (!t || !t->list.empty()) return Fail(why, L"a policy is a table");
    Policy p;
    if (!Patterns(t->Field(L"allow"), &p.allow, why)) return false;
    const expr::Value secrets = t->Field(L"secrets");
    const expr::Table *s = secrets.table();
    if (!s || !s->list.empty()) return Fail(why, L"a policy's secrets are a table");
    for (const auto &[id, v] : s->fields) {
        const expr::Table *one = v.table();
        if (!alc::IsSettingId(id) || !one) return Fail(why, L"a secret is a table by its id");
        const expr::Value text = one->Field(L"value");
        if (text.type() != expr::Value::Type::String || text.string().empty() || text.string().size() > alc::kMaxSecret)
            return Fail(why, L"a secret's value is a text");
        Secret secret;
        secret.value = text.string();
        if (!Patterns(one->Field(L"bind"), &secret.bind, why)) return false;
        if (secret.bind.empty()) return Fail(why, L"a secret goes somewhere");
        p.secrets[id] = std::move(secret);
    }
    *out = std::move(p);
    return true;
}

const netallow::Pattern *Allowed(const Policy &policy, const netallow::Url &url) {
    for (const netallow::Pattern &p : policy.allow)
        if (netallow::Matches(p, url)) return &p;
    return nullptr;
}

bool Expand(const Policy &policy, const std::wstring &text, std::wstring *out, std::set<std::wstring> *used, std::wstring *why) {
    static const std::wstring kOpen = L"{secret.";
    std::wstring result;
    size_t at = 0;
    for (;;) {
        const size_t open = text.find(kOpen, at);
        if (open == std::wstring::npos) break;
        size_t end = open + kOpen.size();
        while (end < text.size() && ((text[end] >= L'a' && text[end] <= L'z') || (text[end] >= L'0' && text[end] <= L'9') || text[end] == L'_')) ++end;
        if (end >= text.size() || text[end] != L'}' || end == open + kOpen.size()) {
            // Not a placeholder: the words stay as they are.
            result.append(text, at, open + kOpen.size() - at);
            at = open + kOpen.size();
            continue;
        }
        const std::wstring id = text.substr(open + kOpen.size(), end - open - kOpen.size());
        const auto it = policy.secrets.find(id);
        if (it == policy.secrets.end()) return Fail(why, L"secret." + id + L" is not filled in, or is not one of the component's secrets");
        result.append(text, at, open - at);
        result += it->second.value;
        used->insert(id);
        at = end + 1;
    }
    result.append(text, at, std::wstring::npos);
    *out = std::move(result);
    return true;
}

bool MayCarry(const Policy &policy, const std::set<std::wstring> &used, const netallow::Url &url, std::wstring *why) {
    for (const std::wstring &id : used) {
        const auto it = policy.secrets.find(id);
        if (it == policy.secrets.end()) return Fail(why, L"secret." + id + L" is not filled in");
        if (std::none_of(it->second.bind.begin(), it->second.bind.end(), [&](const netallow::Pattern &p) { return netallow::Matches(p, url); }))
            return Fail(why, L"secret." + id + L" may only be sent to " + it->second.bind[0].Text() + (it->second.bind.size() > 1 ? L" and the like" : L""));
    }
    return true;
}

std::wstring Scrub(const Policy &policy, std::wstring text) {
    for (const auto &[id, secret] : policy.secrets) {
        // A value of a few characters would be found everywhere and stands for little.
        if (secret.value.size() < 4) continue;
        const std::wstring stand = L"{secret." + id + L"}";
        for (size_t at = 0; (at = text.find(secret.value, at)) != std::wstring::npos;) {
            text.replace(at, secret.value.size(), stand);
            at += stand.size();
        }
    }
    return text;
}

std::string ScrubBytes(const Policy &policy, std::string bytes) {
    for (const auto &[id, secret] : policy.secrets) {
        if (secret.value.size() < 4) continue;
        const std::string value = ToUtf8(secret.value), stand = "{secret." + ToUtf8(id) + "}";
        for (size_t at = 0; (at = bytes.find(value, at)) != std::string::npos;) {
            bytes.replace(at, value.size(), stand);
            at += stand.size();
        }
    }
    return bytes;
}

bool ReadOptions(const expr::Value &options, bool socket, Options *out, std::wstring *why) {
    Options o;
    if (options.nil()) {
        *out = o;
        return true;
    }
    const expr::Table *t = options.table();
    if (!t || !t->list.empty()) return Fail(why, L"the options are a table");
    for (const auto &[key, v] : t->fields) {
        if (key == L"method" && !socket) {
            if (v.type() != expr::Value::Type::String) return Fail(why, L"method is a text");
            std::wstring m = v.string();
            for (wchar_t &c : m)
                if (c >= L'a' && c <= L'z') c = (wchar_t)(c - L'a' + L'A');
            static const wchar_t *const kMethods[] = {L"GET", L"HEAD", L"POST", L"PUT", L"PATCH", L"DELETE", L"OPTIONS"};
            if (std::none_of(std::begin(kMethods), std::end(kMethods), [&](const wchar_t *x) { return m == x; }))
                return Fail(why, L"method is GET, HEAD, POST, PUT, PATCH, DELETE or OPTIONS");
            o.method = m;
        } else if (key == L"headers") {
            const expr::Table *h = v.table();
            if (!h || !h->list.empty()) return Fail(why, L"headers are a table of names and values");
            if (h->fields.size() > kMaxHeaders) return Fail(why, L"a request has at most 32 headers");
            for (const auto &[name, value] : h->fields) {
                if (!IsToken(name) || name.size() > kMaxHeaderName) return Fail(why, L"the header name " + name + L" is not one");
                if (Forbidden(name)) return Fail(why, L"the header " + name + L" is AnimeLogon's to send");
                if (value.type() != expr::Value::Type::String && value.type() != expr::Value::Type::Number)
                    return Fail(why, L"the header " + name + L" has a text for its value");
                const std::wstring text = value.type() == expr::Value::Type::String ? value.string() : expr::ToText(value);
                if (text.size() > kMaxHeaderValue) return Fail(why, L"the header " + name + L" is too long");
                for (wchar_t c : text)
                    if ((c < 0x20 && c != L'\t') || c == 0x7F) return Fail(why, L"the header " + name + L" is one line");
                o.headers.emplace_back(name, text);
            }
        } else if (key == L"body" && !socket) {
            if (v.type() != expr::Value::Type::String) return Fail(why, L"body is a text");
            if (v.string().size() > kMaxRequestBody) return Fail(why, L"body is at most 1 MiB");
            o.body = v.string();
            o.hasBody = true;
        } else if (key == L"binary" && !socket) {
            if (v.type() != expr::Value::Type::Boolean) return Fail(why, L"binary is true or false");
            o.binary = v.boolean();
        } else if (key == L"timeout") {
            if (v.type() != expr::Value::Type::Number || !(v.number() >= 1 && v.number() <= kDeadline))
                return Fail(why, Format(L"timeout is from 1 to %g seconds", kDeadline));
            o.timeout = v.number();
        } else {
            return Fail(why, (socket ? L"ws.connect has no option " : L"fetch has no option ") + key);
        }
    }
    if (o.hasBody && (o.method == L"GET" || o.method == L"HEAD")) return Fail(why, L"a GET or HEAD request has no body");
    *out = std::move(o);
    return true;
}

bool Resolve(const netallow::Url &base, const std::wstring &location, netallow::Url *out, std::wstring *why) {
    if (location.empty()) return Fail(why, L"the redirect leads nowhere");
    if (location.find(L"://") != std::wstring::npos) return netallow::ParseUrl(location, out, why);
    if (location.rfind(L"//", 0) == 0) return netallow::ParseUrl(std::wstring(netallow::SchemeName(base.scheme)) + L":" + location, out, why);
    netallow::Url origin = base;
    origin.query.clear();
    std::wstring path;
    if (location[0] == L'/') {
        path = location;
    } else {
        const size_t slash = base.path.rfind(L'/');
        path = base.path.substr(0, slash + 1) + location;
    }
    origin.path.clear();
    const std::wstring prefix = origin.Text();  // scheme://host[:port]
    return netallow::ParseUrl(prefix + path, out, why);
}

}  // namespace animelogon::backend::net
