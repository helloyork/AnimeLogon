// The parts of the diagnostics that only work on text (diagnostics.h): taking the person out of it,
// keeping the end of a log, and finding how the lock screen ended. Apart from the rest so that the
// tests build them without what gathers the facts.
#include "diagnostics.h"

#include <windows.h>

#include <algorithm>
#include <cwctype>
#include <deque>

#include "animelogon/text.h"

namespace app::diagnostics {

namespace {

std::wstring Lower(std::wstring_view text) {
    std::wstring out(text);
    if (!out.empty()) CharLowerBuffW(out.data(), (DWORD)out.size());
    return out;
}

bool WordChar(wchar_t c) { return std::iswalnum(c) != 0; }

// What may follow a profile folder's path for it to be that folder and not a longer name beside
// it (C:\Users\name2, C:\Users\name.DOMAIN): the end, a separator, or anything a name does not hold.
bool EndsFolder(wchar_t c) { return !WordChar(c) && c != L'.' && c != L'_' && c != L'-'; }

// Replaces each of `needles` (lowercase, longest first) where `fits` accepts the place it was found.
template <typename Fits>
std::wstring ReplaceAll(std::wstring_view text, const std::vector<std::wstring> &needles, const wchar_t *with, Fits fits) {
    if (needles.empty()) return std::wstring(text);
    const std::wstring lower = Lower(text);
    std::wstring out;
    out.reserve(text.size());
    for (size_t i = 0; i < text.size();) {
        bool hit = false;
        for (const std::wstring &n : needles) {
            if (lower[i] != n[0] || lower.compare(i, n.size(), n) != 0) continue;
            const wchar_t before = i ? text[i - 1] : 0, after = i + n.size() < text.size() ? text[i + n.size()] : 0;
            if (!fits(before, after)) continue;
            out += with;
            i += n.size();
            hit = true;
            break;
        }
        if (!hit) out += text[i++];
    }
    return out;
}

std::vector<std::wstring> Needles(const std::vector<std::wstring> &from) {
    std::vector<std::wstring> out;
    for (const std::wstring &f : from)
        if (!f.empty()) out.push_back(Lower(f));
    std::sort(out.begin(), out.end(), [](const std::wstring &a, const std::wstring &b) { return a.size() > b.size(); });
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

}  // namespace

std::wstring Scrub(std::wstring_view text, const Person &person) {
    const std::wstring paths = ReplaceAll(text, Needles(person.profiles), L"%USERPROFILE%",
                                          [](wchar_t, wchar_t after) { return !after || EndsFolder(after); });
    return ReplaceAll(paths, Needles(person.names), L"%USERNAME%",
                      [](wchar_t before, wchar_t after) { return !(before && WordChar(before)) && !(after && WordChar(after)); });
}

std::string ScrubUtf8(std::string_view utf8, const Person &person) {
    return animelogon::ToUtf8(Scrub(animelogon::FromUtf8(utf8), person));
}

std::string Tail(std::string_view bytes, size_t cap, unsigned long long skipped) {
    if (bytes.size() > cap) {
        skipped += bytes.size() - cap;
        bytes = bytes.substr(bytes.size() - cap);
    }
    if (!skipped) return std::string(bytes);
    // The bytes start inside a line: from the next one.
    const size_t end = bytes.find('\n');
    const size_t cut = end == std::string_view::npos ? bytes.size() : end + 1;
    skipped += cut;
    bytes = bytes.substr(cut);
    return animelogon::ToUtf8(animelogon::Format(L"(%llu bytes before this line are not included)\r\n", skipped)) +
           std::string(bytes);
}

std::vector<std::string> Exits(std::string_view log, size_t count) {
    std::deque<std::string> found;
    for (size_t at = 0; at < log.size();) {
        size_t end = log.find('\n', at);
        if (end == std::string_view::npos) end = log.size();
        std::string_view line = log.substr(at, end - at);
        at = end + 1;
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        if (line.find("launcher: overlay exited (") == std::string_view::npos) continue;
        found.emplace_back(line);
        if (found.size() > count) found.pop_front();
    }
    return {found.begin(), found.end()};
}

}  // namespace app::diagnostics
