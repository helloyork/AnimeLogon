#include "animelogon/beside.h"

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <vector>

#include "animelogon/paths.h"
#include "animelogon/sha256.h"
#include "animelogon/text.h"

namespace animelogon::beside {
namespace {

// More than any program of AnimeLogon's has.
constexpr LONGLONG kMostBytes = 256ll << 20;

// Where Digest leaves bytes out, all offsets into the file.
struct Layout {
    size_t checksum = 0;       // 4 bytes
    size_t entry = 0;          // 8 bytes: where the signature is and how long
    size_t signature = 0;      // the signature's start, or the end of the file without one
    bool carries = false;
};

// Reads the headers of a 64-bit image out of its first `size` bytes; `whole` is the file's length.
bool Read(const uint8_t *bytes, size_t size, ULONGLONG whole, Layout *out) {
    IMAGE_DOS_HEADER dos;
    if (size < sizeof(dos)) return false;
    memcpy(&dos, bytes, sizeof(dos));
    if (dos.e_magic != IMAGE_DOS_SIGNATURE || dos.e_lfanew < 0 || (size_t)dos.e_lfanew > size ||
        size - (size_t)dos.e_lfanew < sizeof(IMAGE_NT_HEADERS64))
        return false;
    const size_t at = (size_t)dos.e_lfanew;
    IMAGE_NT_HEADERS64 nt;
    memcpy(&nt, bytes + at, sizeof(nt));
    if (nt.Signature != IMAGE_NT_SIGNATURE || nt.OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC ||
        nt.OptionalHeader.NumberOfRvaAndSizes <= IMAGE_DIRECTORY_ENTRY_SECURITY)
        return false;
    const size_t optional = at + offsetof(IMAGE_NT_HEADERS64, OptionalHeader);
    out->checksum = optional + offsetof(IMAGE_OPTIONAL_HEADER64, CheckSum);
    out->entry = optional + offsetof(IMAGE_OPTIONAL_HEADER64, DataDirectory) +
                 IMAGE_DIRECTORY_ENTRY_SECURITY * sizeof(IMAGE_DATA_DIRECTORY);
    // The one entry that is an offset into the file rather than an address in memory.
    const IMAGE_DATA_DIRECTORY &s = nt.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_SECURITY];
    out->carries = s.Size != 0;
    if (!s.Size && !s.VirtualAddress) {
        out->signature = (size_t)whole;
        return true;
    }
    // A signature is the last thing in a file: anything after it would go unseen.
    if (s.VirtualAddress < out->entry + sizeof(IMAGE_DATA_DIRECTORY) || (ULONGLONG)s.VirtualAddress + s.Size != whole) return false;
    out->signature = s.VirtualAddress;
    return true;
}

HANDLE OpenToRead(const std::wstring &path) {
    return CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                       FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
}

}  // namespace

std::wstring Digest(HANDLE file) {
    LARGE_INTEGER size{}, start{};
    if (!GetFileSizeEx(file, &size) || size.QuadPart <= 0 || size.QuadPart > kMostBytes || !SetFilePointerEx(file, start, nullptr, FILE_BEGIN))
        return {};
    std::vector<uint8_t> bytes((size_t)size.QuadPart);
    for (size_t at = 0; at < bytes.size();) {
        DWORD got = 0;
        if (!ReadFile(file, bytes.data() + at, (DWORD)std::min<size_t>(bytes.size() - at, 8u << 20), &got, nullptr) || !got) return {};
        at += got;
    }
    Layout l;
    if (!Read(bytes.data(), bytes.size(), bytes.size(), &l)) return {};
    Sha256 hash;
    const size_t afterChecksum = l.checksum + 4, afterEntry = l.entry + sizeof(IMAGE_DATA_DIRECTORY);
    hash.Update(bytes.data(), l.checksum);
    hash.Update(bytes.data() + afterChecksum, l.entry - afterChecksum);
    hash.Update(bytes.data() + afterEntry, l.signature - afterEntry);
    return hash.Finish();
}

bool CarriesSignature(const std::wstring &path) {
    HANDLE file = OpenToRead(path);
    if (file == INVALID_HANDLE_VALUE) return false;
    uint8_t head[4096];
    DWORD got = 0;
    LARGE_INTEGER size{};
    Layout l;
    const bool read = GetFileSizeEx(file, &size) && ReadFile(file, head, sizeof(head), &got, nullptr) &&
                      Read(head, got, (ULONGLONG)size.QuadPart, &l);
    CloseHandle(file);
    return read && l.carries;
}

bool MayCarrySignature(const std::wstring &path) {
    HANDLE file = OpenToRead(path);
    if (file == INVALID_HANDLE_VALUE) return true;
    uint8_t head[4096];
    DWORD got = 0;
    LARGE_INTEGER size{};
    Layout l;
    const bool read = GetFileSizeEx(file, &size) && ReadFile(file, head, sizeof(head), &got, nullptr) &&
                      Read(head, got, (ULONGLONG)size.QuadPart, &l);
    CloseHandle(file);
    return !read || l.carries;
}

Held::~Held() {
    if (file_ != INVALID_HANDLE_VALUE) CloseHandle(file_);
}

bool Held::Open(const std::wstring &path, const std::wstring &digest, std::wstring *why) {
    if (file_ != INVALID_HANDLE_VALUE) CloseHandle(file_);
    file_ = OpenToRead(path);
    if (file_ == INVALID_HANDLE_VALUE) {
        *why = Format(L"%s could not be opened (%lu)", path.c_str(), GetLastError());
        return false;
    }
    const std::wstring found = Digest(file_);
    if (!digest.empty() && found == digest) return true;
    *why = path + (found.empty() ? L" could not be read as a program" : L" is not the file this program was built with");
    CloseHandle(file_);
    file_ = INVALID_HANDLE_VALUE;
    return false;
}

HMODULE Load(const wchar_t *name, const std::wstring &digest, std::wstring *why) {
    const std::wstring path = paths::ModuleDir() + name;
    Held held;
    if (!held.Open(path, digest, why)) return nullptr;
    HMODULE module = LoadLibraryExW(path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!module) *why = Format(L"%s could not be loaded (%lu)", path.c_str(), GetLastError());
    return module;
}

}  // namespace animelogon::beside
