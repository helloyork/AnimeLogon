// What install.exe carries and which of it a machine takes: the table the build writes against the
// resources the same build put into install.exe, and the choice of architecture.
#include "check.h"

#include <windows.h>

#include <algorithm>
#include <string>
#include <vector>

#include "payload.h"

namespace {

bool Contains(const std::vector<USHORT> &v, USHORT m) { return std::find(v.begin(), v.end(), m) != v.end(); }

// The machine a PE image is for, from its COFF header; 0 if it is not one.
USHORT ImageMachine(const void *data, DWORD size) {
    const auto *bytes = static_cast<const BYTE *>(data);
    if (size < 0x40 || bytes[0] != 'M' || bytes[1] != 'Z') return 0;
    const DWORD at = *reinterpret_cast<const DWORD *>(bytes + 0x3C);
    if ((unsigned long long)at + 6 > size || memcmp(bytes + at, "PE\0\0", 4) != 0) return 0;
    return *reinterpret_cast<const USHORT *>(bytes + at + 4);
}

std::vector<BYTE> ReadFileAll(const std::wstring &path) {
    std::vector<BYTE> bytes;
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return bytes;
    LARGE_INTEGER size{};
    if (GetFileSizeEx(h, &size) && size.QuadPart < (1ll << 30)) {
        bytes.resize((size_t)size.QuadPart);
        DWORD got = 0;
        if (!ReadFile(h, bytes.data(), (DWORD)bytes.size(), &got, nullptr) || got != bytes.size()) bytes.clear();
    }
    CloseHandle(h);
    return bytes;
}

BOOL CALLBACK CollectId(HMODULE, LPCWSTR, LPWSTR name, LONG_PTR into) {
    if (IS_INTRESOURCE(name)) reinterpret_cast<std::vector<int> *>(into)->push_back((int)(ULONG_PTR)name);
    else reinterpret_cast<std::vector<int> *>(into)->push_back(-1);  // a named one: not the build's
    return TRUE;
}

}  // namespace

TEST(PayloadMachineIsTheOneWindowsRunsOnWhenCarried) {
    constexpr USHORT x64 = IMAGE_FILE_MACHINE_AMD64, arm64 = IMAGE_FILE_MACHINE_ARM64;
    // The release's install.exe: x64, with both sets.
    CHECK(payload::Choose(x64, x64, {x64, arm64}) == x64);
    CHECK(payload::Choose(arm64, x64, {x64, arm64}) == arm64);
    // An x64 build without the ARM64 set, run on ARM64 under emulation: nothing to install.
    CHECK(payload::Choose(arm64, x64, {x64}) == 0);
    // An ARM64 build's own install.exe on ARM64.
    CHECK(payload::Choose(arm64, arm64, {arm64}) == arm64);
    // Any other processor.
    CHECK(payload::Choose(IMAGE_FILE_MACHINE_I386, x64, {x64, arm64}) == 0);
    // A build run from its own folder carries nothing and installs the programs beside it, which
    // are its own architecture's.
    CHECK(payload::Choose(x64, x64, {}) == x64);
    CHECK(payload::Choose(arm64, x64, {}) == 0);
    // This machine is one of the two, and this program is built for one of them.
    CHECK(payload::NativeMachine() == x64 || payload::NativeMachine() == arm64);
    CHECK(payload::MachineName(payload::OwnMachine()) == (payload::OwnMachine() == x64 ? L"x64" : L"ARM64"));
    // The tests carry no payload.
    CHECK(payload::Carried().empty());
}

TEST(PayloadTableNamesEachFileOncePerMachine) {
    const std::vector<payload::File> &files = payload::Files();
    std::vector<int> ids;
    std::vector<USHORT> machines;
    for (const payload::File &f : files) {
        CHECK(std::find(ids.begin(), ids.end(), f.id) == ids.end());
        ids.push_back(f.id);
        if (f.kind == payload::Kind::Program && !Contains(machines, f.machine)) machines.push_back(f.machine);
        if (f.kind == payload::Kind::Program || f.kind == payload::Kind::Runtime) CHECK(f.machine != 0);
        else CHECK(f.machine == 0);
        // The bundled video is compressed already; the rest is packed where the build could.
        if (f.kind == payload::Kind::Wallpaper) CHECK(!f.packed);
        for (const payload::File &g : files)
            if (&g != &f && g.kind == f.kind && g.machine == f.machine) CHECK(_wcsicmp(g.name, f.name) != 0);
    }
    CHECK(Contains(machines, payload::OwnMachine()));
    // Every machine's set has the same programs, the ones the engine relies on among them.
    const std::vector<const wchar_t *> programs = payload::Names(payload::Kind::Program);
    for (USHORT m : machines)
        for (const wchar_t *name : programs) {
            const bool listed = std::any_of(files.begin(), files.end(), [&](const payload::File &f) {
                return f.kind == payload::Kind::Program && f.machine == m && _wcsicmp(f.name, name) == 0;
            });
            CHECK(listed);
        }
    for (const wchar_t *needed : {L"overlay.exe", L"launcher.exe", L"animelogon.exe", L"scene.exe", L"backend.exe", L"WebView2Loader.dll",
                                  L"uninstall.exe", L"video\\video.exe", L"video\\avcodec-63.dll", L"video\\avformat-63.dll", L"video\\avutil-61.dll"})
        CHECK(std::any_of(programs.begin(), programs.end(), [&](const wchar_t *n) { return _wcsicmp(n, needed) == 0; }));
    const std::vector<const wchar_t *> documents = payload::Names(payload::Kind::Document);
    // The notice of every library built into the programs (vendor/), and the place list beside the
    // programs, which components' places are read from, with its notice; the Editor's examples with theirs.
    for (const wchar_t *needed : {L"LICENSE.txt", L"licenses\\npm.txt", L"licenses\\WebView2.txt", L"licenses\\WebView2-NOTICE.txt",
                                  L"licenses\\ThorVG.txt", L"licenses\\RapidJSON.txt", L"licenses\\DirectXTex.txt", L"licenses\\Lua.txt",
                                  L"licenses\\Yoga.txt", L"licenses\\liquid-glass.txt", L"licenses\\PublicSuffixList.txt", L"places.bin", L"licenses\\GeoNames.txt",
                                  L"licenses\\Examples.txt", L"licenses\\FFmpeg.txt", L"examples\\lake\\scene.xml", L"examples\\aurora\\scene.xml", L"examples\\snow\\scene.xml"})
        CHECK(std::any_of(documents.begin(), documents.end(), [&](const wchar_t *n) { return _wcsicmp(n, needed) == 0; }));
    // The bundled wallpaper's video, which the engine writes into the wallpaper store.
    const std::vector<const wchar_t *> wallpapers = payload::Names(payload::Kind::Wallpaper);
    CHECK(wallpapers.size() == 1 && _wcsicmp(wallpapers[0], L"soft-hills.mp4") == 0);

    // The web wallpaper runtime, in a build that fetched it: the same files for every machine that
    // has it, all in web\, every machine with programs among them, and Chromium's notices with it.
    const std::vector<const wchar_t *> runtime = payload::Names(payload::Kind::Runtime);
    if (runtime.empty()) {
        std::printf("  skipped: no web wallpaper runtime in this build (configure with -DANIMELOGON_WEB_RUNTIME=ON)\n");
        return;
    }
    for (const wchar_t *needed : {L"web\\web.exe", L"web\\libcef.dll", L"web\\icudtl.dat", L"web\\locales\\zh-CN.pak"})
        CHECK(std::any_of(runtime.begin(), runtime.end(), [&](const wchar_t *n) { return _wcsicmp(n, needed) == 0; }));
    for (const wchar_t *name : runtime) {
        CHECK(_wcsnicmp(name, L"web\\", 4) == 0);
        for (USHORT m : machines)
            CHECK(std::any_of(files.begin(), files.end(), [&](const payload::File &f) {
                return f.kind == payload::Kind::Runtime && f.machine == m && _wcsicmp(f.name, name) == 0;
            }));
    }
    for (const wchar_t *needed : {L"licenses\\CEF.txt", L"licenses\\CREDITS.html"})
        CHECK(std::any_of(documents.begin(), documents.end(), [&](const wchar_t *n) { return _wcsicmp(n, needed) == 0; }));
}

// install.exe as this build made it carries exactly what the table lists, each program for the
// machine the table says, the build's own programs byte for byte; and the licences of the npm
// packages in the settings app.
TEST(InstallExeCarriesWhatTheTableLists) {
    // CMake writes the path with forward slashes, which LoadLibraryEx does not take.
    std::wstring exe = L"" ANIMELOGON_INSTALL_EXE;
    std::replace(exe.begin(), exe.end(), L'/', L'\\');
    HMODULE m = LoadLibraryExW(exe.c_str(), nullptr, LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE);
    CHECK(m != nullptr);
    if (!m) return;
    std::vector<int> carried;
    EnumResourceNamesW(m, L"PAYLOAD", CollectId, reinterpret_cast<LONG_PTR>(&carried));
    std::vector<int> listed;
    for (const payload::File &f : payload::Files()) listed.push_back(f.id);
    std::sort(carried.begin(), carried.end());
    std::sort(listed.begin(), listed.end());
    CHECK(carried == listed);

    const std::wstring bin = exe.substr(0, exe.find_last_of(L"\\/"));
    for (const payload::File &f : payload::Files()) {
        const void *data = nullptr;
        DWORD size = 0;
        const USHORT machine = f.machine ? f.machine : payload::OwnMachine();
        CHECK(payload::Bytes(f.name, machine, &data, &size, m));
        if (!data) continue;
        // As installed: unpacked, to the size the packed header gives, where the build packed it.
        std::vector<BYTE> bytes;
        CHECK(payload::Unpacked(f.name, machine, &bytes, m));
        CHECK(f.packed ? payload::UnpackedSize(data, size) == bytes.size() : bytes.size() == size && payload::UnpackedSize(data, size) == 0);
        const std::wstring name = f.name;
        const bool image = name.size() > 4 && (_wcsicmp(name.c_str() + name.size() - 4, L".exe") == 0 ||
                                               _wcsicmp(name.c_str() + name.size() - 4, L".dll") == 0);
        if (f.kind == payload::Kind::Program || (f.kind == payload::Kind::Runtime && image)) {
            CHECK(ImageMachine(bytes.data(), (DWORD)bytes.size()) == f.machine);
        }
        // This build's own programs and runtime, byte for byte as built.
        if ((f.kind == payload::Kind::Program || f.kind == payload::Kind::Runtime) && f.machine == payload::OwnMachine())
            CHECK(ReadFileAll(bin + L"\\" + f.name) == bytes);
        if (_wcsicmp(f.name, L"licenses\\npm.txt") == 0) {
            const std::string text(bytes.begin(), bytes.end());
            for (const char *package : {"\r\nreact 19.", "\r\nreact-dom 19.", "\r\n@fluentui/react-icons ", "\r\ntabster "})
                CHECK(text.find(package) != std::string::npos);
            CHECK(text.find("Copyright (c) 2020 Microsoft Corporation") != std::string::npos);
        }
    }
    // Every set it has a program of, it has whole; its own among them. So is each runtime it has.
    const std::vector<USHORT> sets = payload::Carried(m);
    CHECK(Contains(sets, payload::OwnMachine()));
    for (const payload::File &f : payload::Files()) {
        if (f.kind == payload::Kind::Program) CHECK(Contains(sets, f.machine));
        if (f.kind == payload::Kind::Runtime) CHECK(!payload::Runtime(f.machine, m).empty());
    }
    FreeLibrary(m);
}
