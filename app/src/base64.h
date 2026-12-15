// Bytes as the page sends them and is sent them: base64, which is all messages can carry.
#pragma once

#include <windows.h>

#include <wincrypt.h>

#include <cstdint>
#include <string>
#include <vector>

namespace app {

// False for anything else, for nothing, and for more than 100 MB of text.
inline bool FromBase64(const std::wstring &text, std::vector<uint8_t> *out) {
    DWORD size = 0;
    if (text.empty() || text.size() > 100u * 1024 * 1024 ||
        !CryptStringToBinaryW(text.c_str(), (DWORD)text.size(), CRYPT_STRING_BASE64, nullptr, &size, nullptr, nullptr))
        return false;
    out->resize(size);
    return CryptStringToBinaryW(text.c_str(), (DWORD)text.size(), CRYPT_STRING_BASE64, out->data(), &size, nullptr, nullptr) != FALSE;
}

inline std::wstring ToBase64(const std::vector<uint8_t> &bytes) {
    DWORD size = 0;
    if (bytes.empty() || !CryptBinaryToStringW(bytes.data(), (DWORD)bytes.size(), CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, nullptr, &size)) return {};
    std::wstring text(size, L'\0');
    if (!CryptBinaryToStringW(bytes.data(), (DWORD)bytes.size(), CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, text.data(), &size)) return {};
    text.resize(size);
    return text;
}

}  // namespace app
