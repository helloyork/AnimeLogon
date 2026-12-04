#include "agentpictures.h"

#include <sddl.h>

#include <algorithm>
#include <vector>

#include "animelogon/image.h"
#include "animelogon/secure.h"

namespace app::userpictures {

using namespace animelogon;

data::Picture Decode(const uint8_t *bytes, size_t size, std::wstring *why) {
    data::Picture out;
    if (!bytes || size == 0 || size > kMaxSourceBytes) {
        if (why) *why = size ? L"is too large" : L"is empty";
        return out;
    }
    image::Picture decoded;
    std::wstring reason;
    if (image::DecodeImage(bytes, size, data::kMaxPictureSide, &decoded, &reason) != image::Status::Ok || decoded.width < 1 ||
        decoded.height < 1 || decoded.width > data::kMaxPictureSide || decoded.height > data::kMaxPictureSide ||
        decoded.bgra.size() != (size_t)decoded.width * decoded.height * 4) {
        if (why) *why = reason.empty() ? L"could not be decoded" : reason;
        return out;
    }
    // Each colour held at most its alpha, as the service requires of what it is sent.
    for (size_t at = 0; at + 3 < decoded.bgra.size(); at += 4)
        for (int c = 0; c < 3; ++c) decoded.bgra[at + c] = std::min(decoded.bgra[at + c], decoded.bgra[at + 3]);
    out.width = decoded.width;
    out.height = decoded.height;
    out.id = data::PictureId(out.width, out.height, decoded.bgra.data(), decoded.bgra.size());
    out.bgra = std::make_shared<const std::vector<uint8_t>>(std::move(decoded.bgra));
    return out;
}

Stamp AccountPicture() {
    Stamp stamp;
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return stamp;
    std::vector<BYTE> buffer(256);
    DWORD need = 0;
    std::wstring sid;
    if (!GetTokenInformation(token, TokenUser, buffer.data(), (DWORD)buffer.size(), &need) && GetLastError() == ERROR_INSUFFICIENT_BUFFER) {
        buffer.resize(need);
        GetTokenInformation(token, TokenUser, buffer.data(), (DWORD)buffer.size(), &need);
    }
    wchar_t *text = nullptr;
    if (need <= buffer.size() && ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER *>(buffer.data())->User.Sid, &text)) {
        sid = text;
        LocalFree(text);
    }
    CloseHandle(token);
    if (sid.empty()) return stamp;
    const std::wstring key = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\AccountPicture\\Users\\" + sid;
    // The size nearest the largest the lock screen keeps, without making a large one smaller twice.
    for (const wchar_t *value : {L"Image448", L"Image424", L"Image1080", L"Image240", L"Image208", L"Image192", L"Image96"}) {
        wchar_t file[MAX_PATH];
        DWORD bytes = sizeof(file);
        if (RegGetValueW(HKEY_LOCAL_MACHINE, key.c_str(), value, RRF_RT_REG_SZ, nullptr, file, &bytes) != ERROR_SUCCESS) continue;
        WIN32_FILE_ATTRIBUTE_DATA a{};
        if (!GetFileAttributesExW(file, GetFileExInfoStandard, &a) || (a.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
        stamp.path = file;
        stamp.written = a.ftLastWriteTime;
        stamp.bytes = (uint64_t)a.nFileSizeHigh << 32 | a.nFileSizeLow;
        break;
    }
    return stamp;
}

data::Picture ReadAccountPicture(const Stamp &stamp, std::wstring *why) {
    if (stamp.path.empty()) {
        if (why) *why = L"there is none";
        return {};
    }
    std::vector<uint8_t> bytes;
    if (!secure::ReadFileBytes(stamp.path, &bytes, kMaxSourceBytes)) {
        if (why) *why = L"its file could not be read";
        return {};
    }
    return Decode(bytes.data(), bytes.size(), why);
}

}  // namespace app::userpictures
