#include "animelogon/wallhealth.h"

#include <windows.h>

#include <algorithm>
#include <vector>

#include "animelogon/paths.h"
#include "animelogon/secure.h"
#include "animelogon/text.h"
#include "animelogon/wallpaper.h"

namespace animelogon::wallhealth {
namespace {

constexpr size_t kMaxFileBytes = 64 * 1024;

// One line of printable text, at most `limit` characters: control characters become spaces.
std::wstring Line(std::wstring_view text, size_t limit) {
    std::wstring out;
    for (wchar_t c : text) {
        if (out.size() >= limit) break;
        out += c < 0x20 || c == 0x7F ? L' ' : c;
    }
    return out;
}

bool IsWhen(std::wstring_view when) {
    if (when.size() != 19) return false;
    for (size_t i = 0; i < when.size(); ++i) {
        const wchar_t c = when[i];
        const bool fits = i == 4 || i == 7 ? c == L'-' : i == 10 ? c == L'T' : i == 13 || i == 16 ? c == L':' : c >= L'0' && c <= L'9';
        if (!fits) return false;
    }
    return true;
}

}  // namespace

std::wstring Path() { return paths::DataDir() + L"\\scene-health.ini"; }

std::map<std::wstring, Entry> Parse(std::string_view utf8) {
    std::map<std::wstring, Entry> entries;
    const std::wstring text = FromUtf8(utf8);
    size_t start = 0;
    while (start < text.size() && entries.size() < kMaxEntries) {
        size_t end = text.find(L'\n', start);
        if (end == std::wstring::npos) end = text.size();
        std::wstring_view line = std::wstring_view(text).substr(start, end - start);
        start = end + 1;
        if (!line.empty() && line.back() == L'\r') line.remove_suffix(1);
        const size_t eq = line.find(L'=');
        if (eq == std::wstring_view::npos) continue;
        const std::wstring id(line.substr(0, eq));
        if (!IsWallpaperId(id)) continue;
        // failures , blocked [, when , why]: the reason is last and may hold commas of its own.
        std::wstring_view rest = line.substr(eq + 1);
        std::wstring_view fields[3];
        for (int i = 0; i < 3; ++i) {
            const size_t comma = rest.find(L',');
            fields[i] = rest.substr(0, comma);
            rest = comma == std::wstring_view::npos ? std::wstring_view() : rest.substr(comma + 1);
            if (comma == std::wstring_view::npos) break;
        }
        long long n = 0;
        if (!ParseInt(fields[0], &n) || n < 0 || n > kMaxFailures) continue;
        Entry e;
        e.failures = (int)n;
        e.blocked = fields[1] == L"1";
        if (IsWhen(fields[2])) e.when = std::wstring(fields[2]);
        e.why = Line(rest, kMaxWhy);
        entries[id] = std::move(e);
    }
    return entries;
}

std::string Serialize(const std::map<std::wstring, Entry> &entries) {
    std::wstring out;
    size_t n = 0;
    for (const auto &[id, e] : entries) {
        if (++n > kMaxEntries) break;
        out += id + L"=" + std::to_wstring(std::clamp(e.failures, 0, kMaxFailures)) + (e.blocked ? L",1," : L",0,") +
               (IsWhen(e.when) ? e.when : std::wstring()) + L"," + Line(e.why, kMaxWhy) + L"\n";
    }
    return ToUtf8(out);
}

std::map<std::wstring, Entry> Read() {
    std::wstring why;
    std::vector<uint8_t> bytes;
    if (!secure::IsTrusted(Path(), &why) || !secure::ReadFileBytes(Path(), &bytes, kMaxFileBytes)) return {};
    return Parse(std::string_view((const char *)bytes.data(), bytes.size()));
}

std::wstring Now() {
    SYSTEMTIME st;
    GetLocalTime(&st);
    return Format(L"%04u-%02u-%02uT%02u:%02u:%02u", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
}

}  // namespace animelogon::wallhealth
