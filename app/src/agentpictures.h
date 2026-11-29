// The pictures the agent sends for its person's lock screen (animelogon/livepicture.h), decoded here,
// in that person's own session and as them, so that the logon screen only ever gets pixels: the
// cover of what plays, from the bytes Windows' media controls hand over (agent.cpp reads them), and
// the person's account picture, from the file Windows keeps it in.
#pragma once

#include <windows.h>

#include <cstdint>
#include <string>

#include "animelogon/data.h"

namespace app::userpictures {

// The most bytes a picture's file or stream may have to be decoded.
constexpr size_t kMaxSourceBytes = 16u * 1024 * 1024;

// `bytes` decoded with WIC -- its transparency kept, made at most data::kMaxPictureSide on its longer
// side, never larger -- as the picture sent; none, with `why` saying so, when it is not a picture.
animelogon::data::Picture Decode(const uint8_t *bytes, size_t size, std::wstring *why);

// Where the account picture of the person running this is, as Windows' sign-in screen finds it:
// the file HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\AccountPicture\Users\<their SID> names,
// the largest size there up to 448 pixels (else the next larger), with when it was last written.
// No path when they have none and Windows draws its default.
struct Stamp {
    std::wstring path;
    FILETIME written{};
    uint64_t bytes = 0;
    bool operator==(const Stamp &o) const {
        return path == o.path && written.dwLowDateTime == o.written.dwLowDateTime &&
               written.dwHighDateTime == o.written.dwHighDateTime && bytes == o.bytes;
    }
};
Stamp AccountPicture();

// The picture `stamp` names, decoded; none when it names none or it cannot be read.
animelogon::data::Picture ReadAccountPicture(const Stamp &stamp, std::wstring *why);

}  // namespace app::userpictures
