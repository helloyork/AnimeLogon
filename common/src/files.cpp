#include "animelogon/files.h"

#include <windows.h>

#include <cmath>
#include <cstring>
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
std::wstring FontPath(const std::wstring &id, const std::wstring &format) { return Dir() + L"\\" + id + L"." + format; }
std::wstring InfoPath(const std::wstring &id) { return Dir() + L"\\" + id + L".ini"; }
std::wstring MediaPath(const std::wstring &id, const std::wstring &format) { return Dir() + L"\\" + id + L"." + format; }

std::wstring MediaFormat(const uint8_t *h, size_t size) {
    if (size < 12) return {};
    if (std::memcmp(h, "\x89PNG\r\n\x1a\n", 8) == 0) return L"png";
    if (h[0] == 0xFF && h[1] == 0xD8 && h[2] == 0xFF) return L"jpg";
    if (std::memcmp(h, "GIF87a", 6) == 0 || std::memcmp(h, "GIF89a", 6) == 0) return L"gif";
    if (std::memcmp(h, "RIFF", 4) == 0 && std::memcmp(h + 8, "WEBP", 4) == 0) return L"webp";
    if (h[0] == 'B' && h[1] == 'M') return L"bmp";
    // An ISO base media file starts with its ftyp box; Matroska and WebM with the EBML header.
    if (std::memcmp(h + 4, "ftyp", 4) == 0) return L"mp4";
    if (h[0] == 0x1A && h[1] == 0x45 && h[2] == 0xDF && h[3] == 0xA3) return L"webm";
    return {};
}

bool IsImageFormat(const std::wstring &f) { return f == L"png" || f == L"jpg" || f == L"gif" || f == L"webp" || f == L"bmp"; }
bool IsVideoFormat(const std::wstring &f) { return f == L"mp4" || f == L"webm"; }

std::wstring FontFormat(const uint8_t *head, size_t size) {
    if (size < 4) return {};
    // The sfnt version a font file starts with: 0x00010000 or 'true' for TrueType outlines, 'OTTO'
    // for PostScript (CFF) outlines, and 'ttcf' for a collection of either.
    if (std::memcmp(head, "\0\1\0\0", 4) == 0 || std::memcmp(head, "true", 4) == 0) return L"ttf";
    if (std::memcmp(head, "OTTO", 4) == 0) return L"otf";
    if (std::memcmp(head, "ttcf", 4) == 0) return L"ttc";
    return {};
}

namespace {

bool IsFontFormat(const std::wstring &f) { return f == L"ttf" || f == L"otf" || f == L"ttc"; }

// Shown as text, never used as a path.
bool IsShownText(const std::wstring &value) {
    if (value.empty() || value.size() > 128) return false;
    for (wchar_t c : value)
        if (c < 32 || c == 127 || c == L'\\' || c == L'/') return false;
    return true;
}

}  // namespace

std::string Serialize(const File &f) {
    std::string out = f.kind == Kind::Font    ? "kind = font\r\n"
                      : f.kind == Kind::Image ? "kind = image\r\n"
                      : f.kind == Kind::Video ? "kind = video\r\n"
                                              : "kind = audio\r\n";
    out += "name = " + ToUtf8(f.name) + "\r\n";
    if (f.kind == Kind::Image || f.kind == Kind::Video) {
        out += "format = " + ToUtf8(f.format) + "\r\n";
        return out;
    }
    if (f.kind == Kind::Font) {
        out += "family = " + ToUtf8(f.family) + "\r\n";
        out += "format = " + ToUtf8(f.format) + "\r\n";
        return out;
    }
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
    bool kind = false, seconds = false;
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
            if (value == L"audio") f.kind = Kind::Audio;
            else if (value == L"font") f.kind = Kind::Font;
            else if (value == L"image") f.kind = Kind::Image;
            else if (value == L"video") f.kind = Kind::Video;
            else return fail(L"an unknown kind");
            kind = true;
        } else if (key == L"name") {
            if (!IsShownText(value)) return fail(L"a name out of shape");
            f.name = value;
        } else if (key == L"seconds") {
            wchar_t *rest = nullptr;
            f.seconds = wcstod(value.c_str(), &rest);
            if (value.empty() || !rest || *rest || !std::isfinite(f.seconds) || f.seconds <= 0 || f.seconds > kMaxSoundSeconds)
                return fail(L"seconds out of range");
            seconds = true;
        } else if (key == L"family") {
            if (!IsShownText(value)) return fail(L"a family out of shape");
            f.family = value;
        } else if (key == L"format") {
            if (!IsFontFormat(value) && !IsImageFormat(value) && !IsVideoFormat(value)) return fail(L"an unknown format");
            f.format = value;
        }
        // Unknown keys are left for later versions.
    }
    if (!kind || f.name.empty()) return fail(L"a key is missing");
    if (f.kind == Kind::Image || f.kind == Kind::Video) {
        if (f.kind == Kind::Image ? !IsImageFormat(f.format) : !IsVideoFormat(f.format)) return fail(L"a format of another kind");
    } else if (f.kind == Kind::Audio ? !seconds : (f.family.empty() || !IsFontFormat(f.format))) {
        return fail(L"a key is missing");
    }
    *out = std::move(f);
    return true;
}

namespace {

// The file `id` names, of `kind`, when its .ini and the file it describes are there,
// administrators-only and well formed.
bool Load(const std::wstring &id, Kind kind, File *out, std::wstring *why) {
    if (!IsFileId(id)) {
        if (why) *why = L"not a file id";
        return false;
    }
    std::wstring reason;
    std::vector<uint8_t> bytes;
    const std::wstring info = InfoPath(id);
    File f;
    if (!secure::IsTrusted(info, &reason)) {
        if (why) *why = L"file " + id + L" " + reason;
        return false;
    }
    if (!secure::ReadFileBytes(info, &bytes, kMaxInfoBytes) ||
        !Parse(std::string_view((const char *)bytes.data(), bytes.size()), &f, &reason)) {
        if (why) *why = L"file " + id + L": " + (reason.empty() ? std::wstring(L"cannot be read") : reason);
        return false;
    }
    if (f.kind != kind && !(kind == Kind::Image && f.kind == Kind::Video)) {
        if (why) *why = L"file " + id + (kind == Kind::Font ? L" is not a font" : kind == Kind::Audio ? L" is not a sound" : L" is not a picture or a video");
        return false;
    }
    const std::wstring path = f.kind == Kind::Audio ? SoundPath(id) : MediaPath(id, f.format);
    if (!secure::IsTrusted(path, &reason)) {
        if (why) *why = L"file " + id + L" " + reason;
        return false;
    }
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data))
        f.bytes = ((uint64_t)data.nFileSizeHigh << 32) | data.nFileSizeLow;
    f.id = id;
    f.path = path;
    *out = std::move(f);
    return true;
}

}  // namespace

bool LoadSound(const std::wstring &id, File *out, std::wstring *why) { return Load(id, Kind::Audio, out, why); }
bool LoadFont(const std::wstring &id, File *out, std::wstring *why) { return Load(id, Kind::Font, out, why); }
// Kind::Image stands for either a picture or a video here (Load).
bool LoadMedia(const std::wstring &id, File *out, std::wstring *why) { return Load(id, Kind::Image, out, why); }

bool LoadForPage(const std::wstring &id, File *out, std::wstring *why) {
    std::wstring media;
    if (LoadMedia(id, out, &media)) return true;
    if (LoadSound(id, out, why)) return true;
    if (why && !media.empty()) *why = media;
    return false;
}

std::wstring PageName(const File &f) { return f.id + L"." + (f.kind == Kind::Audio ? std::wstring(L"wav") : f.format); }

std::vector<File> Fonts() {
    std::vector<File> out;
    WIN32_FIND_DATAW fd;
    HANDLE find = FindFirstFileExW((Dir() + L"\\*.ini").c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, 0);
    if (find == INVALID_HANDLE_VALUE) return out;
    do {
        const std::wstring name = fd.cFileName;
        if (fd.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT) || name.size() != 68) continue;
        File f;
        if (LoadFont(name.substr(0, 64), &f)) out.push_back(std::move(f));
    } while (FindNextFileW(find, &fd));
    FindClose(find);
    return out;
}

}  // namespace animelogon::files
