#include "animelogon/scriptcheck.h"

#include "animelogon/luaenv.h"
#include "animelogon/text.h"

namespace animelogon::scriptcheck {
namespace {

bool NameChar(wchar_t c) { return (c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z') || (c >= L'0' && c <= L'9') || c == L'_'; }

}  // namespace

bool Compiles(const alc::Component &component, const std::vector<std::pair<std::wstring, std::string>> &modules, std::wstring *why) {
    std::wstring error;
    // "line 3: ..." of a script in a file component.alc imports reads "feed.alc:3: ...".
    auto where = [](const alc::Script &s, const std::wstring &e) {
        return s.file.empty() || e.compare(0, 5, L"line ") != 0 ? e : s.file + L":" + e.substr(5);
    };
    if (component.backend && !luaenv::Check(ToUtf8(component.backend->source), component.backend->line, &error)) {
        if (why) *why = L"the backend script does not compile: " + where(*component.backend, error);
        return false;
    }
    if (component.frontend && !luaenv::Check(ToUtf8(component.frontend->source), component.frontend->line, &error)) {
        if (why) *why = L"the frontend script does not compile: " + where(*component.frontend, error);
        return false;
    }
    for (const auto &[name, text] : modules) {
        if (luaenv::Check(text, 1, &error)) continue;
        if (why) *why = name + L" does not compile: " + error;
        return false;
    }
    return true;
}

std::set<std::wstring> Defined(const std::wstring &source) {
    std::set<std::wstring> out;
    const std::wstring key = L"Service.";
    for (size_t at = source.find(key); at != std::wstring::npos; at = source.find(key, at + 1)) {
        if (at > 0 && (NameChar(source[at - 1]) || source[at - 1] == L'.')) continue;
        size_t end = at + key.size();
        while (end < source.size() && NameChar(source[end])) ++end;
        const std::wstring name = source.substr(at + key.size(), end - at - key.size());
        if (name.empty()) continue;
        // `function Service.name(`: the word before it.
        size_t before = at;
        while (before > 0 && (source[before - 1] == L' ' || source[before - 1] == L'\t')) --before;
        const bool function = before >= 8 && source.compare(before - 8, 8, L"function") == 0 && (before == 8 || !NameChar(source[before - 9]));
        // `Service.name =`, not `==`.
        size_t after = end;
        while (after < source.size() && (source[after] == L' ' || source[after] == L'\t')) ++after;
        const bool assigned = after < source.size() && source[after] == L'=' && (after + 1 >= source.size() || source[after + 1] != L'=');
        if (function || assigned) out.insert(name);
    }
    return out;
}

std::set<std::wstring> Called(const alc::Component &component) {
    std::set<std::wstring> out;
    for (const expr::Expression &e : component.expressions)
        if (e.mode() == expr::Mode::Action && e.callee().compare(0, 8, L"Service.") == 0) out.insert(e.callee().substr(8));
    return out;
}

}  // namespace animelogon::scriptcheck
