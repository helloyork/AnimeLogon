// Import directories (staging.h NewImportDir) that nothing will remove any more: an import removes its own when it
// ends, but not when the program was ended in the middle of it, and one may be gigabytes.
#pragma once

#include <atomic>
#include <cstddef>
#include <string>
#include <vector>

namespace leftimports {

// How long ago an import directory must have last been written to for it to count as left behind.
constexpr unsigned kHours = 24;

// Where NewImportDir makes them: under the person's profile, and beside the library when that is on a drive of its
// own and the installer made a place for them there.
std::vector<std::wstring> Bases();

// Removes, directly under each of `bases`, every directory that has a name as NewImportDir gives one, is no link, was
// made by the account this runs as, and was last written to more than kHours ago; and says in the log how many. A
// program that is still at work may hold one that long (the Editor's preview of a web wallpaper): whoever calls this
// makes sure that no other window of AnimeLogon is open. `stop` is looked at before each
// directory, not within one: whoever sets it waits for one directory at most, however large. Returns how many were removed.
size_t Remove(const std::vector<std::wstring> &bases, const std::atomic<bool> &stop);

}  // namespace leftimports
