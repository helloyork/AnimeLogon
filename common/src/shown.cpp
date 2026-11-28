#include "animelogon/shown.h"

#include <set>

#include "animelogon/paths.h"
#include "animelogon/secure.h"
#include "animelogon/text.h"
#include "animelogon/theme.h"

namespace animelogon::shown {
namespace {

bool Number(std::string_view s, uint64_t most, uint64_t *out) {
    if (s.empty() || s.size() > 20) return false;
    uint64_t v = 0;
    for (char c : s) {
        if (c < '0' || c > '9') return false;
        const uint64_t d = (uint64_t)(c - '0');
        if (v > (most - d) / 10) return false;
        v = v * 10 + d;
    }
    *out = v;
    return true;
}

}  // namespace

std::wstring Path() { return paths::DataDir() + L"\\shown.ini"; }

std::string Serialize(const Shown &s) {
    std::string out = "format=1\n";
    out += "session=" + std::to_string(s.session) + "\n";
    out += "at=" + std::to_string(s.at) + "\n";
    out += "theme=" + ToUtf8(s.theme) + "\n";
    return out;
}

bool Parse(std::string_view text, Shown *out, std::wstring *why) {
    auto fail = [&](const wchar_t *what) {
        if (why) *why = what;
        return false;
    };
    if (text.size() > kMaxBytes) return fail(L"too long");
    Shown s;
    std::set<std::string> seen;
    bool format = false;
    size_t i = 0;
    while (i < text.size()) {
        size_t end = text.find('\n', i);
        if (end == std::string_view::npos) end = text.size();
        std::string_view line = text.substr(i, end - i);
        i = end + 1;
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        if (line.empty()) continue;
        const size_t eq = line.find('=');
        if (eq == std::string_view::npos) return fail(L"a line is not key=value");
        const std::string key(line.substr(0, eq));
        const std::string_view value = line.substr(eq + 1);
        if (!seen.insert(key).second) return fail(L"a key is given twice");
        uint64_t n = 0;
        bool ok = true;
        if (key == "format") ok = format = value == "1";
        else if (key == "session") ok = Number(value, 0xFFFFFFFE, &n) && (s.session = (DWORD)n, true);
        else if (key == "at") ok = Number(value, UINT64_MAX, &s.at);
        else if (key == "theme") ok = IsThemeId(s.theme = FromUtf8(value));
        else return fail(L"an unknown key");
        if (!ok) return fail(L"a value out of shape");
    }
    if (!format || s.session == 0xFFFFFFFF || !s.at || s.theme.empty()) return fail(L"a key is missing");
    *out = std::move(s);
    return true;
}

bool Load(Shown *out, std::wstring *why) {
    *out = Shown{};
    const std::wstring path = Path();
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) {
        if (why) *why = L"no shown.ini";
        return false;
    }
    std::wstring reason;
    std::vector<uint8_t> bytes;
    if (!secure::IsTrusted(path, &reason)) {
        if (why) *why = L"shown.ini " + reason;
        return false;
    }
    if (!secure::ReadFileBytes(path, &bytes, kMaxBytes)) {
        if (why) *why = L"shown.ini could not be read";
        return false;
    }
    return Parse(std::string_view((const char *)bytes.data(), bytes.size()), out, why);
}

DWORD Save(const Shown &s) {
    const std::string bytes = Serialize(s);
    return secure::WriteBytes(Path(), bytes.data(), bytes.size());
}

}  // namespace animelogon::shown
