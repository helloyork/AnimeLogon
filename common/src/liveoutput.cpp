#include "animelogon/liveoutput.h"

#include <set>

#include "animelogon/paths.h"

namespace animelogon::live {
namespace {

constexpr std::string_view kHeader = "output=1\n";

bool Digits(std::string_view s, unsigned long long max, unsigned long long *out) {
    if (s.empty() || s.size() > 20 || (s.size() > 1 && s[0] == '0')) return false;
    unsigned long long v = 0;
    for (char c : s) {
        if (c < '0' || c > '9') return false;
        const unsigned long long d = (unsigned long long)(c - '0');
        if (v > (max - d) / 10) return false;
        v = v * 10 + d;
    }
    *out = v;
    return true;
}

bool EndpointChar(wchar_t c) {
    return (c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f') || (c >= L'A' && c <= L'F') || c == L'{' || c == L'}' ||
           c == L'.' || c == L'-';
}

}  // namespace

bool IsOutputMessage(std::string_view message) { return message.substr(0, kHeader.size()) == kHeader; }

bool IsEndpointId(std::wstring_view id) {
    if (id.empty() || id.size() > kMaxEndpointId) return false;
    for (wchar_t c : id)
        if (!EndpointChar(c)) return false;
    return true;
}

std::string SerializeOutput(const Output &output, bool withSession) {
    std::string out(kHeader);
    if (withSession) out += "session=" + std::to_string(output.session) + "\n";
    if (IsEndpointId(output.device)) {
        out += "device=";
        // Only the characters IsEndpointId allows, all of them ASCII, so each is one byte as it is.
        for (wchar_t c : output.device) out += static_cast<char>(c);
        out += "\n";
    }
    return out;
}

bool ParseOutput(std::string_view text, Output *out, std::wstring *why) {
    auto fail = [&](const wchar_t *what) {
        if (why) *why = what;
        return false;
    };
    if (text.size() > kMaxOutputBytes) return fail(L"too long");
    if (!IsOutputMessage(text)) return fail(L"not an output");
    Output o;
    std::set<std::string> seen;
    size_t i = kHeader.size();
    while (i < text.size()) {
        const size_t end = text.find('\n', i);
        if (end == std::string_view::npos) return fail(L"the last line has no end");
        const std::string_view line = text.substr(i, end - i);
        i = end + 1;
        const size_t eq = line.find('=');
        if (eq == std::string_view::npos) return fail(L"a line is not key=value");
        const std::string key(line.substr(0, eq));
        const std::string_view value = line.substr(eq + 1);
        if (!seen.insert(key).second) return fail(L"a key is repeated");
        if (key == "session") {
            unsigned long long n = 0;
            if (!Digits(value, 0xFFFFFFFEull, &n)) return fail(L"a bad session");
            o.session = (DWORD)n;
        } else if (key == "device") {
            // Read byte by byte: a byte beyond ASCII becomes no character an endpoint id has.
            std::wstring id;
            for (char c : value) id += static_cast<wchar_t>(static_cast<unsigned char>(c) < 0x80 ? c : 0xFFFD);
            if (!IsEndpointId(id)) return fail(L"the device is not an endpoint id");
            o.device = id;
        } else {
            return fail(L"an unknown key");
        }
    }
    *out = std::move(o);
    return true;
}

std::wstring OutputPath(DWORD session) { return paths::DataDir() + L"\\live-output-" + std::to_wstring(session) + L".ini"; }

std::vector<std::wstring> OutputFiles() {
    std::vector<std::wstring> out;
    WIN32_FIND_DATAW found{};
    HANDLE h = FindFirstFileW((paths::DataDir() + L"\\live-output-*.ini").c_str(), &found);
    if (h == INVALID_HANDLE_VALUE) return out;
    do {
        if (!(found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) out.push_back(paths::DataDir() + L"\\" + found.cFileName);
    } while (FindNextFileW(h, &found));
    FindClose(h);
    return out;
}

}  // namespace animelogon::live
