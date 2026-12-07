#include "lockgpu.h"

#include <vector>

#include "animelogon/log.h"
#include "animelogon/paths.h"
#include "animelogon/secure.h"
#include "animelogon/settings.h"
#include "clocktext.h"

namespace gpu = animelogon::gpu;

namespace lockgpu {
namespace {

std::wstring RememberedPath() { return animelogon::paths::DataDir() + L"\\gpu-preference"; }

bool Remembered(gpu::Preference *p) {
    std::wstring why;
    std::vector<uint8_t> bytes;
    if (!animelogon::secure::IsTrusted(RememberedPath(), &why) ||
        !animelogon::secure::ReadFileBytes(RememberedPath(), &bytes, 64))
        return false;
    const std::wstring text(bytes.begin(), bytes.end());
    return gpu::Parse(text, p);
}

void Remember(gpu::Preference p) {
    gpu::Preference old = gpu::Preference::None;
    if (Remembered(&old) && old == p) return;
    std::string bytes;  // ASCII
    for (const wchar_t *c = gpu::ToString(p); *c; ++c) bytes.push_back((char)*c);
    animelogon::secure::WriteBytes(RememberedPath(), bytes.data(), bytes.size());
}

// What Windows' graphics settings give AnimeLogon for the person at the console, whose SID goes to
// `sid` (empty with nobody signed in); with nobody, as they stood for the last person who was.
gpu::Preference Preference(std::wstring *sid, const wchar_t **source) {
    sid->clear();
    gpu::Preference p = gpu::Preference::None;
    if (clocktext::ConsoleUserSid(sid)) {
        HKEY hive = nullptr;
        if (RegOpenKeyExW(HKEY_USERS, sid->c_str(), 0, KEY_READ, &hive) == ERROR_SUCCESS) {
            p = gpu::WindowsPreference(hive);
            RegCloseKey(hive);
        }
        *source = L"the signed-in person's";
        return p;
    }
    *source = Remembered(&p) ? L"the last signed-in person's" : L"nobody's";
    return p;
}

}  // namespace

bool SameCard(const LUID &a, const LUID &b) { return a.LowPart == b.LowPart && a.HighPart == b.HighPart; }

Pick Now(const std::wstring &choice) {
    std::wstring sid;
    const wchar_t *source = L"";
    const gpu::Preference preference = Preference(&sid, &source);
    if (!sid.empty()) Remember(preference);
    Pick out;
    std::wstring why;
    out.adapter = gpu::Pick(choice, preference, &why);
    out.luid = gpu::LuidOf(out.adapter.Get());
    out.why = why + L"; Windows' graphics settings for AnimeLogon, " + source + L": " + gpu::ToString(preference);
    return out;
}

bool Watch::Changed(const LUID &asked, std::wstring *why) {
    // settings.ini, read again only when it was written.
    WIN32_FILE_ATTRIBUTE_DATA a{};
    FILETIME at{};
    if (GetFileAttributesExW(animelogon::paths::SettingsPath().c_str(), GetFileExInfoStandard, &a)) at = a.ftLastWriteTime;
    if (!read_ || CompareFileTime(&at, &settingsAt_) != 0) {
        settingsAt_ = at;
        const std::wstring choice = animelogon::LoadSettings(false).render.gpu;
        due_ = due_ || choice != choice_;
        choice_ = choice;
    }
    std::wstring sid;
    const wchar_t *source = L"";
    const gpu::Preference preference = Preference(&sid, &source);
    LUID display = display_;
    const bool shown = gpu::MainDisplayAdapter(&display);
    due_ = due_ || sid != sid_ || preference != preference_ || !SameCard(display, display_);
    sid_ = sid;
    preference_ = preference;
    display_ = display;
    read_ = true;
    // With no display on (a closed lid, every display asleep) nothing says which card is automatic's:
    // the one in use stays until one is back.
    if (!due_ || (!shown && choice_.empty() && preference == gpu::Preference::None)) return false;
    due_ = false;
    const Pick now = Now(choice_);
    if (SameCard(now.luid, asked)) return false;
    if (why) *why = now.why;
    return true;
}

}  // namespace lockgpu
