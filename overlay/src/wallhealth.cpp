#include "wallhealth.h"

#include <algorithm>

#include "animelogon/paths.h"
#include "animelogon/secure.h"
#include "animelogon/text.h"
#include "animelogon/wallpaper.h"

using namespace animelogon;

namespace {
std::wstring File() { return paths::DataDir() + L"\\scene-health.ini"; }
}  // namespace

void WallpaperHealth::Read() {
    if (read_) return;
    read_ = true;
    std::vector<uint8_t> bytes;
    std::wstring why;
    if (!secure::IsTrusted(File(), &why) || !secure::ReadFileBytes(File(), &bytes, 4096)) return;
    savedText_.assign((const char *)bytes.data(), bytes.size());
    const std::wstring text = FromUtf8(std::string_view((const char *)bytes.data(), bytes.size()));
    size_t start = 0;
    while (start < text.size()) {
        const size_t end = text.find(L'\n', start), eq = text.find(L'=', start);
        if (end == std::wstring::npos) break;
        long long n = 0;
        const size_t comma = text.find(L',', eq < end ? eq : end);
        const size_t valueEnd = std::min(end, comma);
        if (eq < end && IsWallpaperId(text.substr(start, eq - start)) &&
            ParseInt(std::wstring_view(text).substr(eq + 1, valueEnd - eq - 1), &n) && n >= 0 && n <= kMaxFailures) {
            const std::wstring id = text.substr(start, eq - start);
            failures_[id] = (int)n;
            if (comma < end && text.substr(comma + 1, end - comma - 1) == L"1") blocked_.insert(id);
        }
        start = end + 1;
    }
}

void WallpaperHealth::Save() {
    std::string text;
    for (const auto &[id, n] : failures_) text += ToUtf8(id) + "=" + std::to_string(n) + (blocked_.count(id) ? ",1\n" : ",0\n");
    std::wstring why;
    if (text != savedText_ && secure::IsTrustedDirectory(paths::DataDir(), &why) &&
        secure::WriteBytes(File(), text.data(), text.size()) == ERROR_SUCCESS)
        savedText_ = std::move(text);
}

void WallpaperHealth::Keep(const plan::Plan &plan) {
    Read();
    std::set<std::wstring> shown;
    for (const plan::Display &d : plan.displays)
        if (d.wallpaper.source == plan::Source::Scene || d.wallpaper.source == plan::Source::Web) shown.insert(d.wallpaper.id);
    for (auto it = failures_.begin(); it != failures_.end();) {
        if (shown.count(it->first)) {
            ++it;
            continue;
        }
        blocked_.erase(it->first);
        it = failures_.erase(it);
    }
    Save();
}

int WallpaperHealth::Failures(const std::wstring &id) {
    Read();
    const auto it = failures_.find(id);
    return it == failures_.end() ? 0 : it->second;
}

bool WallpaperHealth::Blocked(const std::wstring &id) {
    Read();
    return blocked_.count(id) != 0;
}

int WallpaperHealth::Fail(const std::wstring &id) {
    Read();
    int &n = failures_[id];
    n = std::min(kMaxFailures, n + 1);
    blocked_.insert(id);
    Save();
    return n;
}

void WallpaperHealth::Played(const std::wstring &id) {
    Read();
    if (blocked_.count(id)) return;
    const auto it = failures_.find(id);
    if (it == failures_.end() || it->second == 0) return;
    it->second = 0;
    Save();
}

bool WallpaperHealth::Unlocked() {
    Read();
    if (blocked_.empty()) return false;
    blocked_.clear();
    Save();
    return true;
}
