#include "payload.h"

#include <compressapi.h>

#include <algorithm>

#pragma comment(lib, "cabinet.lib")

namespace payload {

const std::vector<File> &Files() {
    static const std::vector<File> files = {
#include "payload_files.inc"
    };
    return files;
}

std::vector<const wchar_t *> Names(Kind kind) {
    std::vector<const wchar_t *> names;
    for (const File &f : Files()) {
        if (f.kind != kind) continue;
        const bool seen = std::any_of(names.begin(), names.end(), [&](const wchar_t *n) { return _wcsicmp(n, f.name) == 0; });
        if (!seen) names.push_back(f.name);
    }
    return names;
}

USHORT OwnMachine() {
#if defined(_M_ARM64)
    return IMAGE_FILE_MACHINE_ARM64;
#elif defined(_M_X64)
    return IMAGE_FILE_MACHINE_AMD64;
#else
#error "AnimeLogon is built for x64 and ARM64 only."
#endif
}

USHORT NativeMachine() {
    // IsWow64Process2 reports the machine Windows itself runs on, also to an x64 program that
    // Windows 11 on ARM runs under emulation: such a process is not a WOW64 one, so its own machine
    // comes back IMAGE_FILE_MACHINE_UNKNOWN and the native one IMAGE_FILE_MACHINE_ARM64.
    // GetNativeSystemInfo would not do: under x64 emulation it reports an x64 processor.
    // (GetMachineTypeAttributes, which says whether a machine type can run at all, exists only from
    // Windows 11; this is needed on Windows 10 too.) Looked up rather than imported, since Windows 10
    // before version 1709 does not have it; no such Windows runs an x64 program on ARM, so there the
    // machine is this program's own.
    using Query = BOOL(WINAPI *)(HANDLE, USHORT *, USHORT *);
    const auto query = reinterpret_cast<Query>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "IsWow64Process2"));
    USHORT process = IMAGE_FILE_MACHINE_UNKNOWN, native = IMAGE_FILE_MACHINE_UNKNOWN;
    if (query && query(GetCurrentProcess(), &process, &native) && native != IMAGE_FILE_MACHINE_UNKNOWN) return native;
    return OwnMachine();
}

std::wstring MachineName(USHORT machine) {
    switch (machine) {
    case IMAGE_FILE_MACHINE_AMD64: return L"x64";
    case IMAGE_FILE_MACHINE_ARM64: return L"ARM64";
    case IMAGE_FILE_MACHINE_I386: return L"x86";
    default: {
        wchar_t text[16];
        swprintf_s(text, L"0x%04X", machine);
        return text;
    }
    }
}

namespace {

const File *Find(const wchar_t *name, USHORT machine) {
    for (const File &f : Files())
        if (_wcsicmp(f.name, name) == 0 && (f.machine == 0 || f.machine == machine)) return &f;
    return nullptr;
}

// Unpacks `packed` into exactly `room` bytes at `into`.
bool Unpack(const void *packed, DWORD size, void *into, unsigned long long room) {
    DECOMPRESSOR_HANDLE d = nullptr;
    if (!CreateDecompressor(COMPRESS_ALGORITHM_LZMS, nullptr, &d)) return false;
    SIZE_T got = 0;
    const bool ok = Decompress(d, packed, size, into, (SIZE_T)room, &got) && got == room;
    CloseDecompressor(d);
    return ok;
}

bool Resource(HMODULE module, int id, const void **data, DWORD *size) {
    if (!module) module = GetModuleHandleW(nullptr);
    HRSRC r = FindResourceW(module, MAKEINTRESOURCEW(id), L"PAYLOAD");
    HGLOBAL g = r ? LoadResource(module, r) : nullptr;
    *data = g ? LockResource(g) : nullptr;
    *size = r ? SizeofResource(module, r) : 0;
    return *data != nullptr;
}

}  // namespace

std::vector<USHORT> Carried(HMODULE module) {
    std::vector<USHORT> machines, incomplete;
    for (const File &f : Files()) {
        if (f.kind != Kind::Program) continue;
        const void *data = nullptr;
        DWORD size = 0;
        const bool there = Resource(module, f.id, &data, &size);
        auto &into = there ? machines : incomplete;
        if (std::find(into.begin(), into.end(), f.machine) == into.end()) into.push_back(f.machine);
    }
    // A set with a program missing is no set: those programs are not installed anywhere.
    machines.erase(std::remove_if(machines.begin(), machines.end(),
                                  [&](USHORT m) { return std::find(incomplete.begin(), incomplete.end(), m) != incomplete.end(); }),
                   machines.end());
    return machines;
}

USHORT Choose(USHORT native, USHORT own, const std::vector<USHORT> &carried) {
    if (carried.empty()) return native == own ? own : 0;
    return std::find(carried.begin(), carried.end(), native) != carried.end() ? native : 0;
}

USHORT InstallMachine() {
    static const USHORT machine = Choose(NativeMachine(), OwnMachine(), Carried());
    return machine;
}

bool Bytes(const wchar_t *name, USHORT machine, const void **data, DWORD *size, HMODULE module) {
    *data = nullptr;
    *size = 0;
    const File *f = Find(name, machine);
    return f && Resource(module, f->id, data, size);
}

bool Has(const wchar_t *name, USHORT machine) {
    const void *data = nullptr;
    DWORD size = 0;
    return Bytes(name, machine, &data, &size);
}

std::vector<const File *> Runtime(USHORT machine, HMODULE module) {
    std::vector<const File *> files;
    for (const File &f : Files()) {
        if (f.kind != Kind::Runtime || f.machine != machine) continue;
        const void *data = nullptr;
        DWORD size = 0;
        if (!Resource(module, f.id, &data, &size)) return {};
        files.push_back(&f);
    }
    return files;
}

unsigned long long UnpackedSize(const void *packed, DWORD size) {
    DECOMPRESSOR_HANDLE d = nullptr;
    if (!packed || !CreateDecompressor(COMPRESS_ALGORITHM_LZMS, nullptr, &d)) return 0;
    // Given no room, the API reports the size the data's own header gives.
    SIZE_T needed = 0;
    const BOOL ok = Decompress(d, packed, size, nullptr, 0, &needed);
    const DWORD e = GetLastError();
    CloseDecompressor(d);
    return !ok && e == ERROR_INSUFFICIENT_BUFFER ? needed : 0;
}

bool Unpacked(const wchar_t *name, USHORT machine, std::vector<BYTE> *bytes, HMODULE module) {
    bytes->clear();
    const File *f = Find(name, machine);
    const void *data = nullptr;
    DWORD size = 0;
    if (!f || !Resource(module, f->id, &data, &size)) return false;
    if (!f->packed) {
        bytes->assign(static_cast<const BYTE *>(data), static_cast<const BYTE *>(data) + size);
        return true;
    }
    const unsigned long long room = UnpackedSize(data, size);
    if (!room || room > (1ull << 31)) return false;
    bytes->resize((size_t)room);
    if (Unpack(data, size, bytes->data(), room)) return true;
    bytes->clear();
    return false;
}

DWORD Write(const wchar_t *name, USHORT machine, const std::wstring &path) {
    const File *f = Find(name, machine);
    const void *data = nullptr;
    DWORD size = 0;
    if (!f || !Resource(nullptr, f->id, &data, &size)) return ERROR_FILE_NOT_FOUND;
    const unsigned long long room = f->packed ? UnpackedSize(data, size) : size;
    if (f->packed && !room) return ERROR_INVALID_DATA;
    // Written fresh, so nothing comes along that a copy would carry over (the zone a download
    // was marked with, an old file's ACL).
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return GetLastError();
    DWORD e = ERROR_SUCCESS;
    if (!f->packed) {
        DWORD wrote = 0;
        if (!WriteFile(h, data, size, &wrote, nullptr) || wrote != size) e = GetLastError();
    } else {
        // Unpacked straight into the file through a mapping of its full size: libcef.dll alone is
        // some 280 MB, which need not be held in memory a second time.
        HANDLE map = CreateFileMappingW(h, nullptr, PAGE_READWRITE, (DWORD)(room >> 32), (DWORD)room, nullptr);
        void *view = map ? MapViewOfFile(map, FILE_MAP_WRITE, 0, 0, (SIZE_T)room) : nullptr;
        if (!view) e = GetLastError();
        else if (!Unpack(data, size, view, room)) e = ERROR_INVALID_DATA;
        if (view) UnmapViewOfFile(view);
        if (map) CloseHandle(map);
    }
    CloseHandle(h);
    if (e != ERROR_SUCCESS) DeleteFileW(path.c_str());
    return e;
}

unsigned long long TotalBytes(USHORT machine, Kind kind) {
    unsigned long long total = 0;
    for (const File &f : Files()) {
        if (f.kind != kind || (f.machine != 0 && f.machine != machine)) continue;
        const void *data = nullptr;
        DWORD size = 0;
        if (Resource(nullptr, f.id, &data, &size)) total += f.packed ? UnpackedSize(data, size) : size;
    }
    return total;
}

}  // namespace payload
