#include "wallhealth.h"

#include <algorithm>
#include <set>
#include <vector>

#include "animelogon/paths.h"
#include "animelogon/secure.h"

using namespace animelogon;

// The file is read once, and again (`again`) only when it is no longer what this overlay last read
// or wrote there. One that cannot be written keeps what it read, so the counts in memory stand.
void WallpaperHealth::Read(bool again) {
    if (read_ && !again) return;
    std::vector<uint8_t> bytes;
    std::wstring why;
    const std::wstring file = wallhealth::Path();
    std::string text;
    if (secure::IsTrusted(file, &why) && secure::ReadFileBytes(file, &bytes, 64 * 1024)) text.assign((const char *)bytes.data(), bytes.size());
    if (read_ && text == savedText_) return;
    read_ = true;
    savedText_ = std::move(text);
    entries_ = wallhealth::Parse(savedText_);
}

void WallpaperHealth::Save() {
    std::string text = wallhealth::Serialize(entries_);
    std::wstring why;
    if (text != savedText_ && secure::IsTrustedDirectory(paths::DataDir(), &why) &&
        secure::WriteBytes(wallhealth::Path(), text.data(), text.size()) == ERROR_SUCCESS)
        savedText_ = std::move(text);
}

void WallpaperHealth::Keep(const plan::Plan &plan) {
    Read(true);
    std::set<std::wstring> shown;
    for (const plan::Display &d : plan.displays)
        if (d.wallpaper.source == plan::Source::Scene || d.wallpaper.source == plan::Source::Web) shown.insert(d.wallpaper.id);
    for (auto it = entries_.begin(); it != entries_.end();) it = shown.count(it->first) ? std::next(it) : entries_.erase(it);
    Save();
}

int WallpaperHealth::Failures(const std::wstring &id) {
    Read(false);
    const auto it = entries_.find(id);
    return it == entries_.end() ? 0 : it->second.failures;
}

bool WallpaperHealth::Blocked(const std::wstring &id) {
    Read(false);
    const auto it = entries_.find(id);
    return it != entries_.end() && it->second.blocked;
}

int WallpaperHealth::Fail(const std::wstring &id, const std::wstring &why) {
    Read(false);
    wallhealth::Entry &e = entries_[id];
    e.failures = std::min(kMaxFailures, e.failures + 1);
    e.blocked = true;
    e.when = wallhealth::Now();
    e.why = why;
    Save();
    return e.failures;
}

void WallpaperHealth::Played(const std::wstring &id) {
    Read(false);
    const auto it = entries_.find(id);
    if (it == entries_.end() || it->second.blocked || it->second.failures == 0) return;
    entries_.erase(it);
    Save();
}

bool WallpaperHealth::Unlocked() {
    Read(false);
    bool any = false;
    for (auto &[id, e] : entries_) {
        any = any || e.blocked;
        e.blocked = false;
    }
    if (any) Save();
    return any;
}
