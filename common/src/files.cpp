#include "animelogon/files.h"

#include <windows.h>

#include <cmath>
#include <set>

#include "animelogon/library.h"
#include "animelogon/secure.h"
#include "animelogon/text.h"
#include "animelogon/wallpaper.h"

namespace animelogon::files {

bool IsFileId(std::wstring_view id) {
    if (id.size() != 64) return false;
    for (wchar_t c : id)
        if (!((c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f'))) return false;
    return true;
}

std::wstring Dir() { return library::Dir() + L"\\files"; }
std::wstring SoundPath(const std::wstring &id) { return Dir() + L"\\" + id + L".wav"; }
std::wstring InfoPath(const std::wstring &id) { return Dir() + L"\\" + id + L".ini"; }

std::string Serialize(const File &f) {
    std::string out = "kind = audio\r\n";
    out += "name = " + ToUtf8(f.name) + "\r\n";
    char seconds[32];
    snprintf(seconds, sizeof(seconds), "%.3f", f.seconds);
    out += std::string("seconds = ") + seconds + "\r\n";
    return out;
}

bool Parse(std::string_view text, File *out, std::wstring *why) {
    auto fail = [&](const wchar_t *what) {
        if (why) *why = what;
        return false;
    };
    if (text.size() > kMaxInfoBytes) return fail(L"too long");
    if (text.size() >= 3 && text.substr(0, 3) == "\xEF\xBB\xBF") text.remove_prefix(3);
    File f;
    bool audio = false, seconds = false;
    std::set<std::wstring> seen;
    const std::wstring all = FromUtf8(text);
    for (size_t at = 0; at < all.size();) {
        size_t end = all.find(L'\n', at);
        if (end == std::wstring::npos) end = all.size();
        const std::wstring_view line = Trim(std::wstring_view(all).substr(at, end - at));
        at = end + 1;
        if (line.empty()) continue;
        const size_t eq = line.find(L'=');
        if (eq == std::wstring_view::npos) return fail(L"a line is not key = value");
        const std::wstring key(Trim(line.substr(0, eq)));
        const std::wstring value(Trim(line.substr(eq + 1)));
        if (!seen.insert(key).second) return fail(L"a key is given twice");
        if (key == L"kind") {
            if (value != L"audio") return fail(L"an unknown kind");
            audio = true;
        } else if (key == L"name") {
            // Shown as text, never used as a path.
            if (value.empty() || value.size() > 128) return fail(L"a name out of shape");
            for (wchar_t c : value)
                if (c < 32 || c == 127 || c == L'\\' || c == L'/') return fail(L"a name out of shape");
            f.name = value;
        } else if (key == L"seconds") {
            wchar_t *rest = nullptr;
            f.seconds = wcstod(value.c_str(), &rest);
            if (value.empty() || !rest || *rest || !std::isfinite(f.seconds) || f.seconds <= 0 || f.seconds > kMaxSoundSeconds)
                return fail(L"seconds out of range");
            seconds = true;
        }
        // Unknown keys are left for later versions.
    }
    if (!audio || f.name.empty() || !seconds) return fail(L"a key is missing");
    *out = std::move(f);
    return true;
}

bool LoadSound(const std::wstring &id, File *out, std::wstring *why) {
    if (!IsFileId(id)) {
        if (why) *why = L"not a file id";
        return false;
    }
    std::wstring reason;
    std::vector<uint8_t> bytes;
    const std::wstring info = InfoPath(id), sound = SoundPath(id);
    if (!secure::IsTrusted(info, &reason) || !secure::IsTrusted(sound, &reason)) {
        if (why) *why = L"file " + id + L" " + reason;
        return false;
    }
    if (!secure::ReadFileBytes(info, &bytes, kMaxInfoBytes) ||
        !Parse(std::string_view((const char *)bytes.data(), bytes.size()), out, &reason)) {
        if (why) *why = L"file " + id + L": " + (reason.empty() ? std::wstring(L"cannot be read") : reason);
        return false;
    }
    out->id = id;
    out->path = sound;
    return true;
}

}  // namespace animelogon::files
