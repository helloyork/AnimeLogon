// alc update: replaces alc.exe with the newest release, downloaded from the rolling release
// alc-latest (https://github.com/helloyork/AnimeLogon/releases/download/alc-latest/), or only from a
// mirror when one is given (--mirror, else the ALC_MIRROR environment variable): a base address under
// which the same files are found by the same names (alc-x64.exe, alc-arm64.exe, SHA256SUMS.txt,
// install.ps1). The file is checked against that source's SHA256SUMS.txt before anything is replaced,
// and an alc that carries a signature takes only a file signed under the same name (signer.h).
#pragma once

#include <string>

namespace alc {

constexpr const wchar_t *kReleaseBase = L"https://github.com/helloyork/AnimeLogon/releases/download/alc-latest/";

// Where alc update downloads from: `given` (--mirror), else ALC_MIRROR, else kReleaseBase; always
// ending in '/'. `mirror` says whether it is a mirror. Empty, with `why`, for a mirror that is not
// an https:// address.
std::wstring UpdateSource(const std::wstring &given, bool *mirror, std::wstring *why);

// The exit code: 0 updated or already the newest, 1 not.
int Update(const std::wstring &mirror);

// What an update left beside alc.exe (alc.exe.old, the program that ran it), taken away.
void CleanUpAfterUpdate();

}  // namespace alc
