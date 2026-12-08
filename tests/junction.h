// A junction, for tests of paths that lead through one.
#pragma once

#include <windows.h>
#include <winioctl.h>

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

// A junction at `link` pointing at the directory `target`. Unprivileged accounts may make these.
inline bool MakeJunction(const std::wstring &link, const std::wstring &target) {
    if (!CreateDirectoryW(link.c_str(), nullptr)) return false;
    HANDLE h = CreateFileW(link.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                           FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    const std::wstring sub = L"\\??\\" + target;
    const std::wstring print = target;
    std::vector<uint8_t> buf(8 + 8 + (sub.size() + 1 + print.size() + 1) * 2);
    auto put16 = [&](size_t at, size_t v) { buf[at] = (uint8_t)v, buf[at + 1] = (uint8_t)(v >> 8); };
    const DWORD tag = IO_REPARSE_TAG_MOUNT_POINT;
    std::memcpy(buf.data(), &tag, 4);
    put16(4, buf.size() - 8);
    put16(8, 0);
    put16(10, sub.size() * 2);
    put16(12, (sub.size() + 1) * 2);
    put16(14, print.size() * 2);
    std::memcpy(buf.data() + 16, sub.c_str(), (sub.size() + 1) * 2);
    std::memcpy(buf.data() + 16 + (sub.size() + 1) * 2, print.c_str(), (print.size() + 1) * 2);
    DWORD got = 0;
    const bool ok = DeviceIoControl(h, FSCTL_SET_REPARSE_POINT, buf.data(), (DWORD)buf.size(), nullptr, 0, &got, nullptr);
    CloseHandle(h);
    return ok;
}
