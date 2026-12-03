#include "animelogon/webpak.h"

#include <algorithm>
#include <cstring>
#include <memory>

namespace animelogon::webpak {
namespace {

bool Fail(std::wstring *why, const std::wstring &what) {
    if (why) *why = what;
    return false;
}

std::wstring Wide(std::string_view s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n > 0 ? n : 0, L'\0');
    if (n > 0) MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), (int)s.size(), w.data(), n);
    return w;
}

std::string Narrow(std::wstring_view w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n > 0 ? n : 0, '\0');
    if (n > 0) WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}

// A name Windows keeps for a device, with or without an extension.
bool IsDeviceName(std::string_view name) {
    const std::string_view stem = name.substr(0, name.find('.'));
    if (stem.size() != 3 && stem.size() != 4) return false;
    std::string upper(stem);
    for (char &c : upper) c = (char)toupper((unsigned char)c);
    if (upper == "CON" || upper == "PRN" || upper == "AUX" || upper == "NUL") return true;
    return upper.size() == 4 && (upper.compare(0, 3, "COM") == 0 || upper.compare(0, 3, "LPT") == 0) && upper[3] >= '1' &&
           upper[3] <= '9';
}

bool Read(HANDLE file, uint64_t offset, void *buffer, uint32_t bytes) {
    uint32_t got = 0;
    return ReadAt(file, offset, buffer, bytes, &got) && got == bytes;
}

bool WriteAll(HANDLE file, const void *data, size_t bytes) {
    const auto *p = static_cast<const uint8_t *>(data);
    while (bytes) {
        DWORD n = 0;
        const DWORD chunk = (DWORD)std::min<size_t>(bytes, 1u << 20);
        if (!WriteFile(file, p, chunk, &n, nullptr) || n != chunk) return false;
        p += n;
        bytes -= n;
    }
    return true;
}

struct Found {
    std::string path, key;
    std::wstring full;
    uint64_t size = 0;
};

// Every file under `dir` (whose path in the pack starts with `prefix`), refusing links.
bool Walk(const std::wstring &dir, const std::string &prefix, std::vector<Found> *out, std::wstring *why, int depth = 0) {
    if (depth > kMaxDepth) return Fail(why, L"the folder holds folders deeper than a web wallpaper may: " + Wide(prefix));
    WIN32_FIND_DATAW d{};
    HANDLE find = FindFirstFileExW((dir + L"\\*").c_str(), FindExInfoBasic, &d, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
    if (find == INVALID_HANDLE_VALUE) return Fail(why, L"the folder cannot be read: " + dir);
    bool ok = true;
    do {
        const std::wstring name = d.cFileName;
        if (name == L"." || name == L"..") continue;
        const std::string path = prefix + Narrow(name);
        if (d.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) {
            ok = Fail(why, L"the folder holds a link, which a web wallpaper may not: " + Wide(path));
            break;
        }
        if (d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            ok = Walk(dir + L"\\" + name, path + "/", out, why, depth + 1);
        } else if (!IsPath(path)) {
            ok = Fail(why, L"a file name cannot be kept in a web wallpaper: " + name);
        } else if (out->size() >= kMaxFiles) {
            ok = Fail(why, L"the folder holds more files than a web wallpaper may");
        } else {
            const uint64_t size = (uint64_t(d.nFileSizeHigh) << 32) | d.nFileSizeLow;
            if (size > kMaxFileBytes) ok = Fail(why, L"a file is larger than a web wallpaper may hold: " + Wide(path));
            else out->push_back({path, Key(path), dir + L"\\" + name, size});
        }
    } while (ok && FindNextFileW(find, &d));
    FindClose(find);
    return ok;
}

}  // namespace

bool IsPath(std::string_view path) {
    if (path.empty() || path.size() > kMaxPathBytes) return false;
    if (Wide(path).empty()) return false;  // not UTF-8
    size_t start = 0;
    while (start <= path.size()) {
        size_t end = path.find('/', start);
        if (end == std::string_view::npos) end = path.size();
        const std::string_view name = path.substr(start, end - start);
        if (name.empty() || name == "." || name == ".." || name.back() == '.' || name.back() == ' ' || IsDeviceName(name))
            return false;
        for (const char c : name)
            if ((unsigned char)c < 0x20 || strchr("\\:*?\"<>|", c)) return false;
        start = end + 1;
    }
    return true;
}

std::string Key(std::string_view path) {
    if (!IsPath(path)) return {};
    const std::wstring w = Wide(path);
    const int n = LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr, 0);
    std::wstring lower(n > 0 ? n : 0, L'\0');
    if (n > 0) LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE, w.c_str(), (int)w.size(), lower.data(), n, nullptr, nullptr, 0);
    return Narrow(lower);
}

bool ReadAt(HANDLE file, uint64_t offset, void *buffer, uint32_t bytes, uint32_t *got) {
    *got = 0;
    OVERLAPPED at{};
    at.Offset = (DWORD)offset;
    at.OffsetHigh = (DWORD)(offset >> 32);
    DWORD n = 0;
    if (!ReadFile(file, buffer, bytes, &n, &at)) return GetLastError() == ERROR_HANDLE_EOF;
    *got = n;
    return true;
}

bool ReadIndex(HANDLE file, Index *index, std::wstring *why) {
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(file, &size)) return Fail(why, L"web.pak cannot be read");
    const uint64_t bytes = (uint64_t)size.QuadPart;
    if (bytes < kHeaderBytes || bytes > kMaxBytes) return Fail(why, L"web.pak is not a web wallpaper's size");
    uint8_t header[kHeaderBytes];
    if (!Read(file, 0, header, kHeaderBytes)) return Fail(why, L"web.pak cannot be read");
    uint32_t version = 0, count = 0;
    uint64_t indexBytes = 0, reserved = 0;
    memcpy(&version, header + 8, 4);
    memcpy(&count, header + 12, 4);
    memcpy(&indexBytes, header + 16, 8);
    memcpy(&reserved, header + 24, 8);
    if (memcmp(header, kMagic, sizeof(kMagic)) || version != kVersion || reserved) return Fail(why, L"web.pak is not a web wallpaper pack");
    if (!count || count > kMaxFiles || indexBytes > (uint64_t)count * (2 + kMaxPathBytes + 8) || indexBytes > bytes - kHeaderBytes)
        return Fail(why, L"web.pak has an index of the wrong size");
    std::vector<uint8_t> raw((size_t)indexBytes);
    if (!Read(file, kHeaderBytes, raw.data(), (uint32_t)raw.size())) return Fail(why, L"web.pak cannot be read");
    Index out;
    out.entries.reserve(count);
    size_t at = 0;
    uint64_t offset = kHeaderBytes + indexBytes;
    std::string previous;
    for (uint32_t i = 0; i < count; ++i) {
        uint16_t n = 0;
        if (raw.size() - at < 2) return Fail(why, L"web.pak has a cut index");
        memcpy(&n, raw.data() + at, 2);
        at += 2;
        if (!n || n > kMaxPathBytes || raw.size() - at < (size_t)n + 8) return Fail(why, L"web.pak has a cut index");
        Entry e;
        e.path.assign((const char *)raw.data() + at, n);
        at += n;
        memcpy(&e.size, raw.data() + at, 8);
        at += 8;
        const std::string key = Key(e.path);
        if (key.empty()) return Fail(why, L"web.pak names a file no web wallpaper may have");
        if (i && key <= previous) return Fail(why, L"web.pak names files out of order or twice");
        if (e.size > kMaxFileBytes || e.size > bytes - offset) return Fail(why, L"web.pak holds a file of the wrong size");
        e.offset = offset;
        offset += e.size;
        previous = key;
        out.entries.push_back(std::move(e));
    }
    if (at != raw.size() || offset != bytes) return Fail(why, L"web.pak is not as long as its index says");
    out.bytes = bytes;
    *index = std::move(out);
    return true;
}

const Entry *Find(const Index &index, std::string_view path) {
    const std::string key = Key(path);
    if (key.empty()) return nullptr;
    // The entries are in key order; their keys are made again here as the pack holds only paths.
    size_t lo = 0, hi = index.entries.size();
    while (lo < hi) {
        const size_t mid = (lo + hi) / 2;
        const std::string k = Key(index.entries[mid].path);
        if (k == key) return &index.entries[mid];
        if (k < key) lo = mid + 1;
        else hi = mid;
    }
    return nullptr;
}

bool Pack(const std::wstring &folder, const std::wstring &out, Index *index, std::wstring *why) {
    std::vector<Found> files;
    if (!Walk(folder, "", &files, why)) return false;
    if (files.empty()) return Fail(why, L"the folder holds no files");
    std::sort(files.begin(), files.end(), [](const Found &a, const Found &b) { return a.key < b.key; });
    for (size_t i = 1; i < files.size(); ++i)
        if (files[i].key == files[i - 1].key) return Fail(why, L"two files in the folder have the same name: " + Wide(files[i].path));
    std::vector<uint8_t> table;
    uint64_t total = 0;
    for (const Found &f : files) {
        const uint16_t n = (uint16_t)f.path.size();
        table.insert(table.end(), (const uint8_t *)&n, (const uint8_t *)&n + 2);
        table.insert(table.end(), f.path.begin(), f.path.end());
        table.insert(table.end(), (const uint8_t *)&f.size, (const uint8_t *)&f.size + 8);
        total += f.size;
    }
    const uint64_t bytes = kHeaderBytes + table.size() + total;
    if (bytes > kMaxBytes) return Fail(why, L"the folder is larger than a web wallpaper may be");
    uint8_t header[kHeaderBytes]{};
    const uint32_t version = kVersion, count = (uint32_t)files.size();
    const uint64_t indexBytes = table.size();
    memcpy(header, kMagic, sizeof(kMagic));
    memcpy(header + 8, &version, 4);
    memcpy(header + 12, &count, 4);
    memcpy(header + 16, &indexBytes, 8);
    HANDLE file = CreateFileW(out.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (file == INVALID_HANDLE_VALUE) return Fail(why, L"web.pak cannot be written");
    bool ok = WriteAll(file, header, sizeof(header)) && WriteAll(file, table.data(), table.size());
    std::unique_ptr<uint8_t[]> buffer(new uint8_t[1u << 20]);
    for (const Found &f : files) {
        if (!ok) break;
        HANDLE in = CreateFileW(f.full.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                FILE_FLAG_SEQUENTIAL_SCAN | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (in == INVALID_HANDLE_VALUE) {
            ok = Fail(why, L"a file cannot be read: " + Wide(f.path));
            break;
        }
        // Exactly the size the index says: a file that changed meanwhile spoils the pack.
        uint64_t left = f.size;
        LARGE_INTEGER now{};
        ok = GetFileSizeEx(in, &now) && (uint64_t)now.QuadPart == f.size;
        while (ok && left) {
            DWORD n = 0;
            const DWORD want = (DWORD)std::min<uint64_t>(left, 1u << 20);
            ok = ReadFile(in, buffer.get(), want, &n, nullptr) && n == want && WriteAll(file, buffer.get(), n);
            left -= n;
        }
        CloseHandle(in);
        if (!ok && why && why->empty()) *why = L"a file changed while it was packed: " + Wide(f.path);
    }
    CloseHandle(file);
    if (!ok) {
        DeleteFileW(out.c_str());
        return why && !why->empty() ? false : Fail(why, L"web.pak cannot be written");
    }
    if (index) {
        Index made;
        uint64_t offset = kHeaderBytes + indexBytes;
        for (const Found &f : files) {
            made.entries.push_back({f.path, offset, f.size});
            offset += f.size;
        }
        made.bytes = bytes;
        *index = std::move(made);
    }
    return true;
}

}  // namespace animelogon::webpak
