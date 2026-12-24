#include "animelogon/files.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <new>
#include <set>

#include "animelogon/alc.h"
#include "animelogon/bitmap.h"
#include "animelogon/data.h"
#include "animelogon/library.h"
#include "animelogon/paths.h"
#include "animelogon/secure.h"
#include "animelogon/text.h"
#include "animelogon/wallpaper.h"

namespace animelogon::files {

static_assert(kMaxPictureSide == alc::kMaxImageSide, "a picture for a component is kept as large as a component's own images");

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
std::wstring PicturePath(const std::wstring &id) { return Dir() + L"\\" + id + L".picture"; }
std::wstring ShapePath(const std::wstring &id) { return Dir() + L"\\" + id + L".shape"; }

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

bool IsShownChar(wchar_t c) { return c >= 32 && c != 127 && c != L'\\' && c != L'/'; }

// Shown as text, never used as a path.
bool IsShownText(const std::wstring &value) {
    if (value.empty() || value.size() > kMaxNameChars) return false;
    for (wchar_t c : value)
        if (!IsShownChar(c)) return false;
    return true;
}

}  // namespace

std::wstring ShownName(const std::wstring &text, const std::wstring &otherwise) {
    std::wstring name;
    for (wchar_t c : text)
        if (IsShownChar(c)) name += c;
    name = std::wstring(Trim(name));
    if (name.size() > kMaxNameChars) {
        name.resize(IS_HIGH_SURROGATE(name[kMaxNameChars - 1]) ? kMaxNameChars - 1 : kMaxNameChars);
        name = std::wstring(Trim(name));
    }
    return name.empty() ? otherwise : name;
}

std::string Serialize(const File &f) {
    std::string out = f.kind == Kind::Font      ? "kind = font\r\n"
                      : f.kind == Kind::Image   ? "kind = image\r\n"
                      : f.kind == Kind::Video   ? "kind = video\r\n"
                      : f.kind == Kind::Picture ? "kind = picture\r\n"
                      : f.kind == Kind::Shape    ? "kind = shape\r\n"
                                                : "kind = audio\r\n";
    out += "name = " + ToUtf8(f.name) + "\r\n";
    if (f.kind == Kind::Picture || f.kind == Kind::Shape) {
        out += "width = " + std::to_string(f.width) + "\r\n";
        out += "height = " + std::to_string(f.height) + "\r\n";
        return out;
    }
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
    // A picture's or a shape's sides: a whole number from 1 to the larger of their limits, written in
    // digits alone; a picture's own limit is asked once its kind is known.
    auto side = [](const std::wstring &value, int *out) {
        if (value.empty() || value.size() > 4 || value[0] == L'0') return false;
        int n = 0;
        for (wchar_t c : value) {
            if (c < L'0' || c > L'9') return false;
            n = n * 10 + (c - L'0');
        }
        if (n < 1 || n > kMaxShapeSide) return false;
        *out = n;
        return true;
    };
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
            else if (value == L"picture") f.kind = Kind::Picture;
            else if (value == L"shape") f.kind = Kind::Shape;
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
        } else if (key == L"width") {
            if (!side(value, &f.width)) return fail(L"width out of range");
        } else if (key == L"height") {
            if (!side(value, &f.height)) return fail(L"height out of range");
        }
        // Unknown keys are left for later versions.
    }
    if (!kind || f.name.empty()) return fail(L"a key is missing");
    if (f.kind == Kind::Picture || f.kind == Kind::Shape) {
        if (!f.width || !f.height) return fail(L"a key is missing");
        if (f.kind == Kind::Picture && f.width > kMaxPictureSide) return fail(L"width out of range");
        if (f.kind == Kind::Picture && f.height > kMaxPictureSide) return fail(L"height out of range");
        if (!f.format.empty()) return fail(L"a format of another kind");
    } else if (f.kind == Kind::Image || f.kind == Kind::Video) {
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
        if (why)
            *why = L"file " + id +
                   (kind == Kind::Font      ? L" is not a font"
                    : kind == Kind::Audio   ? L" is not a sound"
                    : kind == Kind::Picture ? L" is not a picture for a component"
                    : kind == Kind::Shape    ? L" is not a shape"
                                            : L" is not a picture or a video");
        return false;
    }
    const std::wstring path = f.kind == Kind::Audio     ? SoundPath(id)
                              : f.kind == Kind::Picture ? PicturePath(id)
                              : f.kind == Kind::Shape    ? ShapePath(id)
                                                        : MediaPath(id, f.format);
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

bool LoadPictureInfo(const std::wstring &id, File *out, std::wstring *why) { return Load(id, Kind::Picture, out, why); }

bool LoadForPage(const std::wstring &id, File *out, std::wstring *why) {
    std::wstring media;
    if (LoadMedia(id, out, &media)) return true;
    if (LoadSound(id, out, why)) return true;
    if (why && !media.empty()) *why = media;
    return false;
}

std::wstring PageName(const File &f) { return f.id + L"." + (f.kind == Kind::Audio ? std::wstring(L"wav") : f.format); }

namespace {

// A picture's header, the first bitmap::kHeaderBytes of a file `size` bytes long: the canonical layout
// of that size (bitmap.h), each side 1 to kMaxPictureSide.
bool PictureHeader(const uint8_t *header, uint64_t size, int *w, int *h, std::wstring *why) {
    if (size > kMaxPictureFileBytes) return *why = L"the picture is larger than the library keeps", false;
    if (!bitmap::ReadSize(header, bitmap::kHeaderBytes, size, w, h)) return *why = L"the picture is not a canonical bitmap of its size", false;
    if (*w < 1 || *h < 1 || *w > kMaxPictureSide || *h > kMaxPictureSide) return *why = L"the picture is larger than the library keeps", false;
    return true;
}

// Whether every colour of `count` bytes of B G R A pixels is at most its alpha.
bool Premultiplied(const uint8_t *pixels, size_t count, std::wstring *why) {
    for (size_t at = 0; at + 3 < count; at += 4)
        if (pixels[at] > pixels[at + 3] || pixels[at + 1] > pixels[at + 3] || pixels[at + 2] > pixels[at + 3])
            return *why = L"the picture's colours are not premultiplied", false;
    return true;
}

}  // namespace

bool IsPictureFile(const uint8_t *bytes, size_t size, int *width, int *height, std::wstring *why) {
    std::wstring reason;
    int w = 0, h = 0;
    if (!bytes || size < bitmap::kHeaderBytes) reason = L"the picture is not a canonical bitmap of its size";
    else if (PictureHeader(bytes, size, &w, &h, &reason) && Premultiplied(bytes + bitmap::kHeaderBytes, size - bitmap::kHeaderBytes, &reason)) {
        if (width) *width = w;
        if (height) *height = h;
        return true;
    }
    if (why) *why = reason;
    return false;
}

bool LoadPicture(const std::wstring &id, data::Picture *out, std::wstring *why) {
    File f;
    if (!Load(id, Kind::Picture, &f, why)) return false;
    std::wstring reason;
    auto fail = [&](const std::wstring &what) {
        if (why) *why = L"file " + id + L": " + what;
        return false;
    };
    // Opened once, refusing links and keeping writers out until it is closed, so the bytes read are
    // the bytes whose size was checked: the header, then the pixels, as many as its .ini says.
    const HANDLE file = secure::OpenPlainFile(f.path, &reason);
    if (file == INVALID_HANDLE_VALUE) return fail(L"the picture " + reason);
    auto read = [&](uint8_t *to, size_t size) {
        for (size_t done = 0; done < size;) {
            DWORD got = 0;
            if (!ReadFile(file, to + done, (DWORD)(std::min)(size - done, (size_t)1 << 24), &got, nullptr) || !got) return false;
            done += got;
        }
        return true;
    };
    LARGE_INTEGER size{};
    uint8_t header[bitmap::kHeaderBytes];
    int w = 0, h = 0;
    std::vector<uint8_t> pixels;
    bool ok = GetFileSizeEx(file, &size) && read(header, sizeof(header));
    if (!ok) reason = L"the picture cannot be read";
    else ok = PictureHeader(header, (uint64_t)size.QuadPart, &w, &h, &reason);
    if (ok && (w != f.width || h != f.height)) ok = false, reason = L"the picture is not of the size its .ini says";
    if (ok) {
        // Up to 16 MB: without the memory for it the picture is not read, and the file is still closed.
        try {
            pixels.resize((size_t)w * h * 4);
        } catch (const std::bad_alloc &) {
            ok = false, reason = L"there is not the memory to read the picture";
        }
        if (ok) {
            ok = read(pixels.data(), pixels.size());
            if (!ok) reason = L"the picture cannot be read";
        }
    }
    CloseHandle(file);
    if (!ok || !Premultiplied(pixels.data(), pixels.size(), &reason)) return fail(reason);
    if (out) {
        out->width = w;
        out->height = h;
        out->id = data::PictureId(w, h, pixels.data(), pixels.size());
        out->bgra = std::make_shared<const std::vector<uint8_t>>(std::move(pixels));
    }
    return true;
}

namespace {

uint32_t U32(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

// Whether the sides of `m` are a shape's, or a layer's by itself with its part inside it.
bool Sized(const Shape &m) {
    if (m.width < 1 || m.height < 1 || m.width > kMaxShapeSide || m.height > kMaxShapeSide) return false;
    return !m.own || (m.left >= 0 && m.top >= 0 && m.areaWidth >= 1 && m.areaHeight >= 1 && m.areaWidth <= m.width && m.areaHeight <= m.height &&
                      m.left <= m.width - m.areaWidth && m.top <= m.height - m.areaHeight);
}
size_t HeaderBytes(const Shape &m) { return m.own ? kOwnHeaderBytes : kShapeHeaderBytes; }
size_t PixelBytes(const Shape &m) { return m.own ? (size_t)m.areaWidth * m.areaHeight * 4 : (size_t)m.width * m.height; }

// The header of a file `size` bytes long, of which `header` has the first kOwnHeaderBytes, zeros past its end:
// all of `m` but its pixels.
bool ShapeHeader(const uint8_t *header, uint64_t size, Shape *m, std::wstring *why) {
    if (size > kMaxShapeFileBytes) return *why = L"the shape is larger than the library keeps", false;
    m->own = std::memcmp(header, kOwnMagic, sizeof(kOwnMagic)) == 0;
    if (!m->own && std::memcmp(header, kShapeMagic, sizeof(kShapeMagic)) != 0) return *why = L"the file is not a shape", false;
    // None of them is so large that it would come out negative.
    const auto side = [&](size_t at) { return (int)std::min(U32(header + at), (uint32_t)kMaxShapeSide + 1); };
    m->width = side(8);
    m->height = side(12);
    if (m->own) m->left = side(16), m->top = side(20), m->areaWidth = side(24), m->areaHeight = side(28);
    if (!Sized(*m)) return *why = L"the shape's size is out of range", false;
    if (size != HeaderBytes(*m) + (uint64_t)PixelBytes(*m)) return *why = L"the shape is not as long as its size says", false;
    return true;
}

// Opens the shape at `path` and reads its header, and its pixels too when `pixels` is said. In the library
// nothing on the way to it may be a link. A project's folder is where its author put it, also behind a
// junction, a short name or a drive letter that stands for a folder: there the file is opened as it is named.
bool OpenShape(const std::wstring &path, Shape *m, bool pixels, std::wstring *why) {
    std::wstring reason;
    const bool kept = paths::IsWithin(path, Dir());
    const HANDLE file = kept ? secure::OpenPlainFile(path, &reason)
                             : CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (file == INVALID_HANDLE_VALUE) return *why = L"the shape " + (kept ? reason : L"cannot be opened (" + std::to_wstring(GetLastError()) + L")"), false;
    LARGE_INTEGER size{};
    uint8_t header[kOwnHeaderBytes]{};
    DWORD got = 0;
    bool ok = GetFileSizeEx(file, &size) && ReadFile(file, header, sizeof(header), &got, nullptr) && got >= kShapeHeaderBytes;
    if (!ok) *why = L"the shape cannot be read";
    else ok = ShapeHeader(header, (uint64_t)size.QuadPart, m, why);
    if (ok && pixels) {
        // Up to 64 MB, the length the header was just held to.
        const size_t bytes = PixelBytes(*m);
        LARGE_INTEGER from{};
        from.QuadPart = (LONGLONG)HeaderBytes(*m);
        try {
            m->pixels.resize(bytes);
        } catch (const std::bad_alloc &) {
            ok = false, *why = L"there is not the memory to read the shape";
        }
        if (ok) {
            ok = SetFilePointerEx(file, from, nullptr, FILE_BEGIN) && ReadFile(file, m->pixels.data(), (DWORD)bytes, &got, nullptr) && got == bytes;
            if (!ok) *why = L"the shape cannot be read";
        }
    }
    CloseHandle(file);
    return ok;
}

}  // namespace

Shape OwnLayer(int width, int height, const std::vector<uint8_t> &bgra) {
    Shape m;
    m.own = true;
    m.width = width;
    m.height = height;
    m.areaWidth = m.areaHeight = 1;
    if (width < 1 || height < 1 || bgra.size() != (size_t)width * height * 4) return m;
    int left = width, right = 0, top = height, bottom = 0;
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x) {
            const uint8_t *p = &bgra[((size_t)y * width + x) * 4];
            if (!(p[0] | p[1] | p[2] | p[3])) continue;
            left = std::min(left, x), right = std::max(right, x + 1);
            top = std::min(top, y), bottom = y + 1;
        }
    if (right > left) m.left = left, m.top = top, m.areaWidth = right - left, m.areaHeight = bottom - top;
    const size_t row = (size_t)m.areaWidth * 4;
    m.pixels.resize(row * m.areaHeight);
    for (int y = 0; y < m.areaHeight; ++y) std::memcpy(&m.pixels[row * y], &bgra[((size_t)(m.top + y) * width + m.left) * 4], row);
    return m;
}

std::vector<uint8_t> BuildShape(const Shape &m) {
    if (!Sized(m) || m.pixels.size() != PixelBytes(m)) return {};
    std::vector<uint8_t> out;
    out.reserve(HeaderBytes(m) + m.pixels.size());
    const uint8_t *magic = m.own ? kOwnMagic : kShapeMagic;
    out.assign(magic, magic + sizeof(kShapeMagic));
    const int sides[]{m.width, m.height, m.left, m.top, m.areaWidth, m.areaHeight};
    for (size_t i = 0; i < (m.own ? 6u : 2u); ++i)
        for (int shift = 0; shift < 32; shift += 8) out.push_back((uint8_t)((uint32_t)sides[i] >> shift));
    out.insert(out.end(), m.pixels.begin(), m.pixels.end());
    return out;
}

bool IsShapeFile(const uint8_t *bytes, size_t size, int *width, int *height, std::wstring *why) {
    std::wstring reason;
    Shape m;
    uint8_t header[kOwnHeaderBytes]{};
    if (bytes) std::memcpy(header, bytes, std::min(size, sizeof(header)));
    if (!bytes || size < kShapeHeaderBytes) reason = L"the file is not a shape";
    else if (ShapeHeader(header, size, &m, &reason)) {
        if (width) *width = m.width;
        if (height) *height = m.height;
        return true;
    }
    if (why) *why = reason;
    return false;
}

bool LoadShapeInfo(const std::wstring &id, File *out, std::wstring *why) {
    File f;
    if (!Load(id, Kind::Shape, &f, why)) return false;
    std::wstring reason;
    Shape m;
    bool ok = OpenShape(f.path, &m, false, &reason);
    f.own = m.own;
    if (ok && (m.width != f.width || m.height != f.height)) ok = false, reason = L"the shape is not of the size its .ini says";
    if (!ok) {
        if (why) *why = L"file " + id + L": " + reason;
        return false;
    }
    if (out) *out = std::move(f);
    return true;
}

bool ReadShape(const std::wstring &path, Shape *out, std::wstring *why, bool pixels) {
    std::wstring reason;
    Shape m;
    if (!OpenShape(path, &m, pixels, &reason)) {
        if (why) *why = reason;
        return false;
    }
    *out = std::move(m);
    return true;
}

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
