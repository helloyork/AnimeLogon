#include "leftimports.h"

#include <windows.h>

#include "animelogon/library.h"
#include "animelogon/log.h"
#include "animelogon/paths.h"
#include "animelogon/secure.h"

#include "commit.h"
#include "store.h"

using namespace animelogon;

namespace leftimports {
namespace {

// Whether what is at `dir` itself, never what a link there leads to, is a directory last written to long enough ago.
bool Old(const std::wstring &dir) {
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (!GetFileAttributesExW(dir.c_str(), GetFileExInfoStandard, &data) || !(data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
        (data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
        return false;
    FILETIME now{};
    GetSystemTimeAsFileTime(&now);
    const auto ticks = [](const FILETIME &t) { return ((uint64_t)t.dwHighDateTime << 32) | t.dwLowDateTime; };
    constexpr uint64_t kAge = kHours * 3600ull * 10'000'000;
    return ticks(data.ftLastWriteTime) + kAge < ticks(now);
}

}  // namespace

std::vector<std::wstring> Bases() {
    std::vector<std::wstring> bases;
    const std::wstring profile = paths::UserDataDir();
    if (profile.size() > wcslen(L"\\AnimeLogon")) bases.push_back(profile + L"\\import");
    if (library::Elsewhere()) bases.push_back(library::ImportIn(library::Folder()));
    return bases;
}

size_t Remove(const std::vector<std::wstring> &bases, const std::atomic<bool> &stop) {
    // The place beside the library is every account's: what another made there is left to it.
    const std::vector<std::wstring> accounts = commit::AccountsOf(GetCurrentProcess());
    size_t removed = 0, kept = 0;
    for (const std::wstring &base : bases) {
        std::vector<std::wstring> found;
        WIN32_FIND_DATAW fd;
        const HANDLE find = FindFirstFileExW((base + L"\\*").c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, 0);
        if (find == INVALID_HANDLE_VALUE) continue;
        do {
            if (store::IsImportName(fd.cFileName)) found.push_back(base + L"\\" + fd.cFileName);
        } while (FindNextFileW(find, &fd));
        FindClose(find);
        for (const std::wstring &dir : found) {
            if (stop) break;
            if (!Old(dir) || !commit::StagedBy(dir, accounts)) continue;
            if (secure::RemoveTree(dir) == ERROR_SUCCESS) ++removed;
            else ++kept;
        }
    }
    if (removed || kept) ALOG(L"import: %zu director%s left by imports that were cut short removed, %zu could not be", removed, removed == 1 ? L"y" : L"ies", kept);
    return removed;
}

}  // namespace leftimports
