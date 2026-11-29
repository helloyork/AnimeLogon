#include "animelogon/livepicture.h"

#include "animelogon/paths.h"

namespace animelogon::live {
namespace {

constexpr std::string_view kStart = "picture=";
constexpr std::string_view kCoverLine = "picture=media.cover\n";
constexpr std::string_view kUserLine = "picture=user.picture\n";

}  // namespace

bool IsPictureMessage(std::string_view message) { return message.substr(0, kStart.size()) == kStart; }

std::string PictureMessage(PictureKind kind, const data::Picture &picture) {
    std::string out(kind == PictureKind::Cover ? kCoverLine : kUserLine);
    if (!picture.has() || picture.bgra->size() != (size_t)picture.width * picture.height * 4) return out;
    const std::vector<uint8_t> file =
        bitmap::BuildPremultiplied(picture.width, picture.height, picture.bgra->data(), picture.bgra->size());
    out.append((const char *)file.data(), file.size());
    return out;
}

bool ParsePictureMessage(std::string_view message, PictureKind *kind, std::string_view *file, std::wstring *why) {
    auto fail = [&](const wchar_t *what) {
        if (why) *why = what;
        return false;
    };
    if (message.size() > kMaxPictureMessageBytes) return fail(L"too long");
    PictureKind k;
    if (message.substr(0, kCoverLine.size()) == kCoverLine) k = PictureKind::Cover;
    else if (message.substr(0, kUserLine.size()) == kUserLine) k = PictureKind::User;
    else return fail(L"not a picture the lock screen takes");
    const std::string_view rest = message.substr(k == PictureKind::Cover ? kCoverLine.size() : kUserLine.size());
    if (!rest.empty() && !ReadPicture((const uint8_t *)rest.data(), rest.size(), nullptr, why)) return false;
    *kind = k;
    *file = rest;
    return true;
}

bool ReadPicture(const uint8_t *bytes, size_t size, data::Picture *out, std::wstring *why) {
    auto fail = [&](const wchar_t *what) {
        if (why) *why = what;
        return false;
    };
    if (!bytes || size > kMaxPictureFileBytes) return fail(L"the picture is too large");
    int w = 0, h = 0;
    if (!bitmap::ReadSize(bytes, size, size, &w, &h)) return fail(L"the picture is not a canonical bitmap of its size");
    if (w > data::kMaxPictureSide || h > data::kMaxPictureSide) return fail(L"the picture is too large");
    const uint8_t *pixels = bytes + bitmap::kHeaderBytes;
    const size_t count = (size_t)w * h * 4;
    for (size_t at = 0; at < count; at += 4)
        if (pixels[at] > pixels[at + 3] || pixels[at + 1] > pixels[at + 3] || pixels[at + 2] > pixels[at + 3])
            return fail(L"the picture's colours are not premultiplied");
    if (out) {
        out->width = w;
        out->height = h;
        out->bgra = std::make_shared<const std::vector<uint8_t>>(pixels, pixels + count);
        out->id = data::PictureId(w, h, pixels, count);
    }
    return true;
}

std::wstring PicturePath(PictureKind kind, DWORD session) {
    return paths::DataDir() + (kind == PictureKind::Cover ? L"\\live-cover-" : L"\\live-picture-") + std::to_wstring(session) + L".bmp";
}

std::vector<std::wstring> PictureFiles() {
    std::vector<std::wstring> out;
    for (const wchar_t *pattern : {L"\\live-cover-*.bmp", L"\\live-picture-*.bmp"}) {
        WIN32_FIND_DATAW found{};
        HANDLE h = FindFirstFileW((paths::DataDir() + pattern).c_str(), &found);
        if (h == INVALID_HANDLE_VALUE) continue;
        do {
            if (!(found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) out.push_back(paths::DataDir() + L"\\" + found.cFileName);
        } while (FindNextFileW(h, &found));
        FindClose(h);
    }
    return out;
}

const wchar_t *PictureName(PictureKind kind) { return kind == PictureKind::Cover ? L"media.cover" : L"user.picture"; }

}  // namespace animelogon::live
