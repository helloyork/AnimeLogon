// The library's files: sound files a user chose for AnimeLogon to play, in the library's files\
// (library.h), administrators-only like the rest of it.
//
// Each is kept under the SHA-256 of its bytes, so the same file is kept once however often it is
// chosen: files\<sha256>.wav, the sound as AnimeLogon plays every sound (48 kHz 16-bit stereo PCM,
// wallpaper.h IsCanonicalWav), and beside it files\<sha256>.ini, what the settings app shows of it:
//   kind = audio
//   name = <the chosen file's name, without its folder>
//   seconds = <how long it plays>
// The settings app turns the user's file into this form as the user; the elevated helper checks it
// again and writes it (`--commit-file`, config/src/commit.h). Nothing that runs as SYSTEM ever reads
// the user's own file. A file no theme names any more is removed by a later commit or theme removal.
#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace animelogon::files {

// The longest sound file the library keeps.
constexpr double kMaxSoundSeconds = 20 * 60;
constexpr size_t kMaxInfoBytes = 4096;

struct File {
    std::wstring id;    // 64 lowercase hex digits
    std::wstring name;  // what the user chose it as
    double seconds = 0;
    std::wstring path;  // the .wav, filled in when loaded
};

bool IsFileId(std::wstring_view id);

std::wstring Dir();                               // <library>\files
std::wstring SoundPath(const std::wstring &id);  // files\<id>.wav
std::wstring InfoPath(const std::wstring &id);   // files\<id>.ini

std::string Serialize(const File &file);
bool Parse(std::string_view text, File *out, std::wstring *why = nullptr);

// The sound file `id` names, when it is there, administrators-only and well formed.
bool LoadSound(const std::wstring &id, File *out, std::wstring *why = nullptr);

}  // namespace animelogon::files
