// web.pak: a web wallpaper's folder as one file, so that the library holds one file the overlay can
// check and hand to the sandboxed renderer as a read-only handle, and the renderer needs no access
// to any directory.
//
// Layout, little-endian:
//   header   "ALWEBPAK", uint32 version (1), uint32 file count, uint64 index bytes, uint64 zero
//   index    per file: uint16 path bytes, the path (UTF-8, '/' between folders), uint64 size
//   data     the files' bytes, one after another in the index's order, nothing between
// so where a file starts follows from the sizes before it, and the pack is exactly as long as its
// header, index and files together. Paths are in the order of Key and no two share a key.
//
// Everything here reads a pack as untrusted: the elevated helper and the renderer check it the same.
#pragma once

#include <windows.h>

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace animelogon::webpak {

constexpr char kMagic[8] = {'A', 'L', 'W', 'E', 'B', 'P', 'A', 'K'};
constexpr uint32_t kVersion = 1;
constexpr uint32_t kHeaderBytes = 32;
constexpr uint64_t kMaxBytes = 2ull << 30;      // a whole pack
constexpr uint64_t kMaxFileBytes = 1ull << 30;  // one file in it
constexpr uint32_t kMaxFiles = 20000;
constexpr size_t kMaxPathBytes = 512;
constexpr int kMaxDepth = 32;  // folders within folders that Pack goes into

struct Entry {
    std::string path;     // as stored
    uint64_t offset = 0;  // from the start of the pack
    uint64_t size = 0;
};

struct Index {
    std::vector<Entry> entries;  // in the order of Key
    uint64_t bytes = 0;          // the whole pack
};

// Whether `path` may name a file in a pack: UTF-8, '/' between non-empty names, none of them "."
// or "..", none a Windows device name or ending in a dot or space, no control characters and none
// of \ : * ? " < > |, at most kMaxPathBytes.
bool IsPath(std::string_view path);
// The form two paths share when Windows would take them for the same file: lower case, by the
// invariant locale. Empty for what is not a path.
std::string Key(std::string_view path);

// Reads and checks the index of the pack `file` is open on (read access). Like ReadAt, it leaves the
// handle's file position wherever its last read ended: rewind before reading the handle in order.
bool ReadIndex(HANDLE file, Index *index, std::wstring *why);
// The entry `path` names, compared by Key; null when there is none.
const Entry *Find(const Index &index, std::string_view path);
// Reads `bytes` at `offset` of the pack (any thread; the handle's file position is not used, but on a
// handle opened for synchronous reads it is moved).
bool ReadAt(HANDLE file, uint64_t offset, void *buffer, uint32_t bytes, uint32_t *got);

// Packs every file under `folder` into `out` (made afresh). A folder or file that is a link or
// mount point, a name that is no path, or more than the limits allow is refused with `why`.
bool Pack(const std::wstring &folder, const std::wstring &out, Index *index, std::wstring *why);

}  // namespace animelogon::webpak
