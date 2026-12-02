// alc self-update: replaces alc.exe with the newest release, from the rolling release alc-latest
// (https://github.com/helloyork/AnimeLogon/releases/download/alc-latest/). An alc that npm or the
// VS Code extension put in place is updated by them instead.
#pragma once

#include <string>

namespace alc {

// Who updates an alc.exe at `path`: empty for alc itself, otherwise what to run instead.
std::wstring UpdatedBy(const std::wstring &path);

// The exit code: 0 updated or already the newest, 1 not.
int SelfUpdate();

}  // namespace alc
