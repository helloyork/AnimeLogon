// Pictures from the signed-in person's own session for their lock screen: the cover of what plays
// (media.cover) and their account picture (user.picture).
//
// That session's agent (animelogon.exe --agent) reads each as that person -- the media controls'
// thumbnail, the account picture Windows keeps -- decodes it there with WIC, makes it at most
// kMaxPictureSide on its longer side, and sends the raw pixels down the agent's pipe
// (live::kPipeName) as one message of their own, only when they have changed:
//   "picture=media.cover\n" or "picture=user.picture\n", then
//   the picture as a canonical bitmap with its transparency (bitmap::BuildPremultiplied), or nothing
//   at all when there is no such picture now.
// The service tells these from the text messages (live.h, which start "format=") by their start,
// checks them here with its own reader -- the exact header, the byte count, each side 1 to
// kMaxPictureSide, every colour at most its alpha -- and keeps what it accepted in PicturePath,
// readable by SYSTEM and administrators only, beside live.ini and under the same rules: written
// only for the console session's own user, deleted as soon as it no longer belongs to them. The
// logon screen reads that file with the same reader and shows it only on that session's lock
// screen. No image decoder runs as SYSTEM: what crosses is pixels in one fixed layout.
#pragma once

#include <windows.h>

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "animelogon/bitmap.h"
#include "animelogon/data.h"

namespace animelogon::live {

enum class PictureKind { Cover, User };

// The longest a picture's file may be, and the longest picture message.
constexpr size_t kMaxPictureFileBytes = bitmap::kHeaderBytes + (size_t)data::kMaxPictureSide * data::kMaxPictureSide * 4;
constexpr size_t kMaxPictureMessageBytes = 32 + kMaxPictureFileBytes;

// Whether a message down the agent's pipe is a picture rather than live.h's text.
bool IsPictureMessage(std::string_view message);

// The message that sends `picture` as `kind`; one without pixels says there is none now.
std::string PictureMessage(PictureKind kind, const data::Picture &picture);

// The service's reader of a picture message. True for one in exactly the shape above: `kind` is set
// and `file` is the canonical bitmap that follows the first line -- empty when there is no picture
// now. `why` says what was wrong otherwise.
bool ParsePictureMessage(std::string_view message, PictureKind *kind, std::string_view *file, std::wstring *why = nullptr);

// Whether `bytes` are a picture as the service keeps it: the canonical layout (bitmap.h) exactly,
// each side from 1 to kMaxPictureSide, every colour at most its alpha. On success `out` (optional)
// has its pixels and their id.
bool ReadPicture(const uint8_t *bytes, size_t size, data::Picture *out, std::wstring *why = nullptr);

// The file the service keeps the picture of `kind` in, as `session`'s agent sent it:
// %ProgramData%\AnimeLogon\live-cover-<session>.bmp or live-picture-<session>.bmp.
std::wstring PicturePath(PictureKind kind, DWORD session);
// Every such file there is now, whichever session's, for the service to delete.
std::vector<std::wstring> PictureFiles();

// "media.cover" or "user.picture", for the logs.
const wchar_t *PictureName(PictureKind kind);

}  // namespace animelogon::live
