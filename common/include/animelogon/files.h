// The library's files: sound files a user chose for AnimeLogon to play, font files a user chose for it
// to draw with, and pictures and videos a user chose for a web wallpaper's page to show, in the
// library's files\ (library.h), administrators-only like the rest of it.
//
// Each is kept under the SHA-256 of its bytes, so the same file is kept once however often it is
// chosen, with files\<sha256>.ini beside it, what the settings app shows of it:
//   files\<sha256>.wav: a sound as AnimeLogon plays every sound (48 kHz 16-bit stereo PCM,
//   wallpaper.h IsCanonicalWav), and its .ini:
//     kind = audio
//     name = <the chosen file's name, without its folder>
//     seconds = <how long it plays>
//   files\<sha256>.ttf, .otf or .ttc: a font file byte for byte as it was chosen (TrueType,
//   OpenType with PostScript outlines, or a collection of either), and its .ini:
//     kind = font
//     name = <the chosen file's name, without its folder>
//     family = <the font family it holds, as DirectWrite names it in English; a collection's first>
//     format = ttf | otf | ttc
//   files\<sha256>.png, .jpg, .gif, .webp or .bmp: a picture byte for byte as it was chosen, and its .ini:
//     kind = image
//     name = <the chosen file's name, without its folder>
//     format = png | jpg | gif | webp | bmp
//   files\<sha256>.mp4 or .webm: a video byte for byte as it was chosen, and its .ini likewise, with
//   kind = video and format = mp4 | webm.
// A component's font setting names a kept font file by its id where it would name a family. A web
// wallpaper's file setting (websettings.h) names a picture, a video or a sound; only the page reads
// it, in its sandbox (webhost.h), and nothing else ever opens a picture or a video of the library.
// The settings app turns the user's file into this form as the user; the elevated helper checks it
// again and writes it (`--commit-file`, config/src/commit.h). Nothing that runs as SYSTEM ever reads
// the user's own file. A sound file no theme names any more is removed by a later commit or theme
// removal; a font file stays, for any theme to use, until it is removed (`--remove-file`), which the
// settings page's list of fonts does.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace animelogon::files {

// The longest sound file the library keeps.
constexpr double kMaxSoundSeconds = 20 * 60;
// The largest font file the library keeps.
constexpr uint64_t kMaxFontBytes = 32ull * 1024 * 1024;
// The largest picture and video it keeps.
constexpr uint64_t kMaxImageBytes = 64ull * 1024 * 1024;
constexpr uint64_t kMaxVideoBytes = 1ull << 30;
constexpr size_t kMaxInfoBytes = 4096;

enum class Kind { Audio, Font, Image, Video };

struct File {
    std::wstring id;    // 64 lowercase hex digits
    Kind kind = Kind::Audio;
    std::wstring name;  // what the user chose it as
    double seconds = 0;   // a sound's
    std::wstring family;  // a font's
    std::wstring format;  // a font's: ttf, otf or ttc; a picture's or a video's (MediaFormat)
    std::wstring path;    // the .wav, the font file, the picture or the video, filled in when loaded
    uint64_t bytes = 0;   // that file's size, filled in when loaded
};

bool IsFileId(std::wstring_view id);

std::wstring Dir();                                                   // <library>\files
std::wstring SoundPath(const std::wstring &id);                       // files\<id>.wav
std::wstring FontPath(const std::wstring &id, const std::wstring &format);  // files\<id>.<format>
std::wstring InfoPath(const std::wstring &id);                        // files\<id>.ini
std::wstring MediaPath(const std::wstring &id, const std::wstring &format);  // files\<id>.<format>

// What a font file's first bytes say it is: ttf (TrueType outlines), otf (PostScript outlines) or
// ttc (a collection); empty for anything else, WOFF and Type 1 among them.
std::wstring FontFormat(const uint8_t *head, size_t size);
// What a picture's or a video's first bytes (at least 12 of them) say it is: png, jpg, gif, webp or
// bmp, or mp4 or webm; empty for anything else.
std::wstring MediaFormat(const uint8_t *head, size_t size);
bool IsImageFormat(const std::wstring &format);
bool IsVideoFormat(const std::wstring &format);

std::string Serialize(const File &file);
bool Parse(std::string_view text, File *out, std::wstring *why = nullptr);

// The sound file `id` names, when it is there, administrators-only and well formed.
bool LoadSound(const std::wstring &id, File *out, std::wstring *why = nullptr);
// The font file `id` names, likewise.
bool LoadFont(const std::wstring &id, File *out, std::wstring *why = nullptr);
// The picture or video `id` names, likewise.
bool LoadMedia(const std::wstring &id, File *out, std::wstring *why = nullptr);
// What a web wallpaper's page may be given `id` as: a picture, a video or a sound the library keeps,
// likewise; empty when it keeps none. Its name there is PageName.
bool LoadForPage(const std::wstring &id, File *out, std::wstring *why = nullptr);
// The name a page knows a file it was given by: "<id>.<its extension>".
std::wstring PageName(const File &file);
// Every font file the library keeps that loads, in no particular order.
std::vector<File> Fonts();

}  // namespace animelogon::files
