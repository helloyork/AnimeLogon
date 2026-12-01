#include "animelogon/psl.h"

#include <windows.h>

#include <algorithm>
#include <mutex>
#include <string>
#include <unordered_set>
#include <vector>

#include "animelogon/alc.h"
#include "animelogon/netallow.h"
#include "animelogon/text.h"

namespace animelogon::psl {
namespace {

// The list's rules as written, one string each (common/CMakeLists.txt makes the file from
// vendor/psl/public_suffix_list.dat, without its comments).
const char *const kRules[] = {
#include "animelogon/psl_rules.inc"
};

struct Rules {
    std::unordered_set<std::wstring> exact;      // "com", "co.uk"
    std::unordered_set<std::wstring> wildcards;  // "*.ck" kept as "ck"
    std::unordered_set<std::wstring> exceptions; // "!www.ck" kept as "www.ck"
};

// A rule's name as hosts are compared: lowercase ASCII, an IDN in its punycode form.
std::wstring Ascii(const std::wstring &name) {
    bool ascii = true;
    for (wchar_t c : name)
        if (c >= 0x80) ascii = false;
    std::wstring out = name;
    if (!ascii) {
        wchar_t buffer[512];
        const int n = IdnToAscii(0, name.c_str(), (int)name.size(), buffer, ARRAYSIZE(buffer));
        if (n <= 0) return {};
        out.assign(buffer, (size_t)n);
    }
    for (wchar_t &c : out)
        if (c >= L'A' && c <= L'Z') c = (wchar_t)(c - L'A' + L'a');
    return out;
}

const Rules &TheRules() {
    static Rules rules;
    static std::once_flag made;
    std::call_once(made, [] {
        for (const char *rule : kRules) {
            std::wstring r = FromUtf8(rule);
            std::unordered_set<std::wstring> *into = &rules.exact;
            if (r.rfind(L"!", 0) == 0) {
                into = &rules.exceptions;
                r = r.substr(1);
            } else if (r.rfind(L"*.", 0) == 0) {
                into = &rules.wildcards;
                r = r.substr(2);
            }
            r = Ascii(r);
            if (!r.empty()) into->insert(r);
        }
    });
    return rules;
}

}  // namespace

bool IsPublicSuffix(std::wstring_view host) {
    if (host.empty()) return false;
    const Rules &rules = TheRules();
    // The labels from the right: suffixes[c] is the last c labels.
    std::vector<size_t> starts{0};
    for (size_t i = 0; i < host.size(); ++i)
        if (host[i] == L'.') starts.push_back(i + 1);
    const size_t labels = starts.size();
    size_t prevailing = 1;  // the default rule "*"
    size_t exception = 0;
    for (size_t at = 0; at < labels; ++at) {
        const size_t count = labels - at;
        const std::wstring suffix(host.substr(starts[at]));
        if (rules.exceptions.count(suffix)) exception = std::max(exception, count);
        if (rules.exact.count(suffix)) prevailing = std::max(prevailing, count);
        if (count >= 2 && rules.wildcards.count(std::wstring(host.substr(starts[at + 1])))) prevailing = std::max(prevailing, count);
    }
    const size_t publicLabels = exception ? exception - 1 : prevailing;
    return publicLabels == labels;
}

}  // namespace animelogon::psl

namespace animelogon::netallow {

namespace {
bool Fail(std::wstring *why, const std::wstring &what) {
    if (why) *why = what;
    return false;
}
}  // namespace

bool Admissible(const Pattern &pattern, std::wstring *why) {
    if (!pattern.wildcard) return true;
    if (psl::IsPublicSuffix(pattern.host))
        return Fail(why, L"*." + pattern.host + L" would cover a whole public suffix, where anybody may register a name: "
                         L"a wildcard stands for the subdomains of one registrable domain, as *.example.com");
    return true;
}

bool CheckComponent(const alc::Component &component, std::wstring *why) {
    for (const alc::Allow &a : component.network) {
        if (a.url.empty()) continue;  // a <host> module's, which the reader checked is there
        Pattern p;
        std::wstring inner;
        if (!ParsePattern(a.url, &p, &inner) || !Admissible(p, &inner)) return Fail(why, (a.socket ? L"<websocket url=\"" : L"<http url=\"") + a.url + L"\">: " + inner);
    }
    for (const alc::FeedModule &m : component.feed) {
        if (m.kind != alc::ModuleKind::Secret) continue;
        if (component.network.empty()) return Fail(why, L"the secret " + m.id + L" goes with the addresses <permissions> declares, where requests may go");
        if (m.bind.rfind(L"feed.", 0) == 0) continue;
        Pattern p;
        std::wstring inner;
        if (!ParsePattern(m.bind, &p, &inner) || !Admissible(p, &inner)) return Fail(why, L"the bind of the secret " + m.id + L": " + inner);
    }
    return true;
}

}  // namespace animelogon::netallow
