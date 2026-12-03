// payload_packer <file> <packed>: compresses a file install.exe carries packed (installer/CMakeLists.txt)
// with LZMS, through Windows' own compression API, which payload.cpp unpacks it with at install
// time. The output is the API's buffer format, which records the unpacked size itself. Run by the
// build only.
#include <windows.h>
#include <compressapi.h>

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

#pragma comment(lib, "cabinet.lib")

namespace {

bool ReadAll(const wchar_t *path, std::vector<BYTE> *bytes) {
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size{};
    bool ok = GetFileSizeEx(h, &size) && size.QuadPart < (1ll << 31);
    if (ok) bytes->resize((size_t)size.QuadPart);
    size_t done = 0;
    while (ok && done < bytes->size()) {
        DWORD got = 0;
        const DWORD want = (DWORD)std::min<size_t>(bytes->size() - done, 1u << 24);
        ok = ReadFile(h, bytes->data() + done, want, &got, nullptr) && got == want;
        done += got;
    }
    CloseHandle(h);
    return ok;
}

bool WriteAll(const std::wstring &path, const BYTE *bytes, size_t size) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    size_t done = 0;
    bool ok = true;
    while (ok && done < size) {
        DWORD wrote = 0;
        const DWORD want = (DWORD)std::min<size_t>(size - done, 1u << 24);
        ok = WriteFile(h, bytes + done, want, &wrote, nullptr) && wrote == want;
        done += wrote;
    }
    CloseHandle(h);
    return ok;
}

}  // namespace

int wmain(int argc, wchar_t **argv) {
    if (argc != 3) {
        fwprintf(stderr, L"usage: payload_packer <file> <packed>\n");
        return 2;
    }
    std::vector<BYTE> in;
    if (!ReadAll(argv[1], &in)) {
        fwprintf(stderr, L"payload_packer: cannot read %s (%lu)\n", argv[1], GetLastError());
        return 1;
    }
    // The installer takes an unpacked size of 0 for data that is no packed file.
    if (in.empty()) {
        fwprintf(stderr, L"payload_packer: %s is empty\n", argv[1]);
        return 1;
    }
    COMPRESSOR_HANDLE c = nullptr;
    if (!CreateCompressor(COMPRESS_ALGORITHM_LZMS, nullptr, &c)) {
        fwprintf(stderr, L"payload_packer: no LZMS compressor (%lu)\n", GetLastError());
        return 1;
    }
    // Compressed data never grows by more than a little; the room for it is the input and a margin.
    std::vector<BYTE> out(in.size() + in.size() / 8 + 65536);
    SIZE_T packed = 0;
    const BOOL ok = Compress(c, in.data(), in.size(), out.data(), out.size(), &packed);
    const DWORD e = ok ? ERROR_SUCCESS : GetLastError();
    CloseCompressor(c);
    if (!ok) {
        fwprintf(stderr, L"payload_packer: %s did not compress (%lu)\n", argv[1], e);
        return 1;
    }
    // Through a temporary name, so that a build stopped half way leaves no output that looks done.
    const std::wstring to = argv[2], part = to + L".part";
    if (!WriteAll(part, out.data(), packed) || !MoveFileExW(part.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        fwprintf(stderr, L"payload_packer: cannot write %s (%lu)\n", to.c_str(), GetLastError());
        DeleteFileW(part.c_str());
        return 1;
    }
    wprintf(L"%s: %zu -> %zu bytes\n", argv[1], in.size(), (size_t)packed);
    return 0;
}
