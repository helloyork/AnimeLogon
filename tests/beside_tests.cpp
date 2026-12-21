// What a program takes from its own folder (beside.h): the digest that signing leaves alone, the file
// held while it is used, and that no program of AnimeLogon's takes a system library from there. And what
// each is linked with against being misused: Control Flow Guard.
#include "check.h"

#include <windows.h>

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "animelogon/beside.h"
#include "animelogon/paths.h"
#include "kOverlayDigest.h"
#include "kWebView2LoaderDigest.h"

namespace beside = animelogon::beside;
namespace fs = std::filesystem;

namespace {

using Bytes = std::vector<char>;

std::wstring Program(const wchar_t *name) { return animelogon::paths::ModuleDir() + name; }

Bytes ReadAll(const fs::path &path) {
    std::ifstream in(path, std::ios::binary);
    return Bytes(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

void WriteAll(const fs::path &path, const Bytes &bytes) {
    std::ofstream(path, std::ios::binary | std::ios::trunc).write(bytes.data(), (std::streamsize)bytes.size());
}

std::wstring DigestOf(const fs::path &path) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return L"(not opened)";
    const std::wstring digest = beside::Digest(h);
    CloseHandle(h);
    return digest;
}

IMAGE_NT_HEADERS64 *Headers(Bytes &program) {
    return reinterpret_cast<IMAGE_NT_HEADERS64 *>(program.data() + reinterpret_cast<IMAGE_DOS_HEADER *>(program.data())->e_lfanew);
}

// What a signer changes in a file: a signature at its end, its place in the headers, and the checksum.
Bytes Signed(Bytes program, size_t signature) {
    IMAGE_OPTIONAL_HEADER64 &o = Headers(program)->OptionalHeader;
    o.DataDirectory[IMAGE_DIRECTORY_ENTRY_SECURITY] = {(DWORD)program.size(), (DWORD)signature};
    o.CheckSum ^= 0x5a5a5a5a;
    program.insert(program.end(), signature, 's');
    return program;
}

// The flags `program` says its imports are loaded with, or ~0 when it cannot be read. `guarded`: whether
// it lists its functions for Control Flow Guard.
DWORD ImportFlags(const std::wstring &program, bool *guarded) {
    HMODULE m = LoadLibraryExW(program.c_str(), nullptr, LOAD_LIBRARY_AS_IMAGE_RESOURCE);
    if (!m) return ~0u;
    const BYTE *base = reinterpret_cast<const BYTE *>((ULONG_PTR)m & ~(ULONG_PTR)3);
    const auto *nt = reinterpret_cast<const IMAGE_NT_HEADERS64 *>(base + reinterpret_cast<const IMAGE_DOS_HEADER *>(base)->e_lfanew);
    const IMAGE_DATA_DIRECTORY &d = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_LOAD_CONFIG];
    const auto *config = d.VirtualAddress ? reinterpret_cast<const IMAGE_LOAD_CONFIG_DIRECTORY64 *>(base + d.VirtualAddress) : nullptr;
    const DWORD flags = config ? config->DependentLoadFlags : 0;
    *guarded = config && (nt->OptionalHeader.DllCharacteristics & IMAGE_DLLCHARACTERISTICS_GUARD_CF) && config->GuardCFFunctionCount;
    FreeLibrary(m);
    return flags;
}

// Runs `program` without arguments and gives its exit code.
DWORD ExitCodeOf(const std::wstring &program) {
    std::wstring line = L"\"" + program + L"\"";
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    // A library that cannot be loaded ends the program without a message box, which it would otherwise show.
    const UINT mode = SetErrorMode(SEM_FAILCRITICALERRORS);
    const BOOL made = CreateProcessW(program.c_str(), line.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    SetErrorMode(mode);
    if (!made) return ~0u;
    DWORD code = ~0u;
    if (WaitForSingleObject(pi.hProcess, 30000) == WAIT_OBJECT_0) GetExitCodeProcess(pi.hProcess, &code);
    else TerminateProcess(pi.hProcess, 99);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return code;
}

struct Folder {
    fs::path path;
    explicit Folder(const wchar_t *name) : path(fs::temp_directory_path() / (std::wstring(name) + std::to_wstring(GetCurrentProcessId()))) {
        std::error_code ec;
        fs::remove_all(path, ec);
        fs::create_directories(path, ec);
    }
    ~Folder() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

}  // namespace

TEST(AProgramsDigestStaysWhenItIsSigned) {
    const Folder dir(L"al-beside-");
    const fs::path file = dir.path / L"program.exe";
    const Bytes plain = ReadAll(Program(L"backend.exe"));
    CHECK(plain.size() > 4096);
    WriteAll(file, plain);
    const std::wstring digest = DigestOf(file);
    CHECK(digest.size() == 64);
    CHECK(!beside::CarriesSignature(file));

    WriteAll(file, Signed(plain, 4096));
    CHECK(DigestOf(file) == digest);
    CHECK(beside::CarriesSignature(file));

    // Another program: one byte of its code.
    Bytes other = plain;
    other[other.size() / 2] ^= 1;
    WriteAll(file, other);
    CHECK(DigestOf(file).size() == 64 && DigestOf(file) != digest);
    // Something after the signature, which the digest would not see.
    Bytes longer = Signed(plain, 4096);
    longer.insert(longer.end(), 64, 'x');
    WriteAll(file, longer);
    CHECK(DigestOf(file).empty());
    // A signature said to be over the headers, or beyond the end.
    Bytes over = plain;
    Headers(over)->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_SECURITY] = {0x40, (DWORD)over.size() - 0x40};
    WriteAll(file, over);
    CHECK(DigestOf(file).empty());
    Headers(over)->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_SECURITY] = {0xfffffff0, 0x20};
    WriteAll(file, over);
    CHECK(DigestOf(file).empty());
    // No program at all, and one cut short.
    WriteAll(file, Bytes{'M', 'Z'});
    CHECK(DigestOf(file).empty() && !beside::CarriesSignature(file));
    Bytes distant = Bytes(plain.begin(), plain.begin() + 128);
    reinterpret_cast<IMAGE_DOS_HEADER *>(distant.data())->e_lfanew = 0x7ffffff0;
    WriteAll(file, distant);
    CHECK(DigestOf(file).empty());
    WriteAll(file, {});
    CHECK(DigestOf(file).empty());
}

// The digests written while building (cmake/program-digest.mjs) are of the files that were built: one
// unsigned, one with Microsoft's signature.
TEST(TheBuildAndAProgramAgreeOnDigests) {
    CHECK(DigestOf(Program(L"overlay.exe")) == kOverlayDigest);
    CHECK(DigestOf(Program(L"WebView2Loader.dll")) == kWebView2LoaderDigest);
    CHECK(beside::CarriesSignature(Program(L"WebView2Loader.dll")));
}

TEST(AFileTakenFromTheFolderIsHeldAndIsTheOneExpected) {
    const Folder dir(L"al-held-");
    const fs::path file = dir.path / L"program.exe";
    WriteAll(file, ReadAll(Program(L"backend.exe")));
    const std::wstring digest = DigestOf(file);
    std::wstring why;
    {
        beside::Held held;
        CHECK(held.Open(file, digest, &why));
        // Nobody writes to it meanwhile; an upgrade can still move it aside.
        HANDLE writer = CreateFileW(file.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        CHECK(writer == INVALID_HANDLE_VALUE && GetLastError() == ERROR_SHARING_VIOLATION);
        if (writer != INVALID_HANDLE_VALUE) CloseHandle(writer);
        CHECK(MoveFileW(file.c_str(), (dir.path / L"aside.exe").c_str()));
        CHECK(MoveFileW((dir.path / L"aside.exe").c_str(), file.c_str()));
    }
    beside::Held held;
    CHECK(!held.Open(file, kOverlayDigest, &why) && !why.empty());
    CHECK(!held.Open(file, L"", &why));
    CHECK(!held.Open(dir.path / L"none.exe", digest, &why));
    CHECK(!beside::Load(L"none.dll", digest, &why));
    // A program's file is no library of that digest either.
    CHECK(!beside::Load(L"backend.exe", kWebView2LoaderDigest, &why));
}

TEST(EveryProgramTakesSystemLibrariesFromSystem32) {
    for (const wchar_t *name : {L"launcher.exe", L"overlay.exe", L"animelogon.exe", L"scene.exe", L"backend.exe", L"fetcher.exe",
                                L"frontend.exe", L"parser.exe", L"uninstall.exe", L"install.exe", L"web\\web.exe",
                                L"video\\video.exe"}) {
        bool guarded = false;
        const DWORD flags = ImportFlags(Program(name), &guarded);
        if (flags != LOAD_LIBRARY_SEARCH_SYSTEM32 || !guarded) std::printf("  %ls: %lx, %s\n", name, flags, guarded ? "guarded" : "not guarded");
        CHECK(flags == LOAD_LIBRARY_SEARCH_SYSTEM32);
        CHECK(guarded);
    }
    // A file called d3d11.dll beside scene.exe, which imports it, is left alone: the program starts, and
    // ends because it was given nothing to draw.
    const Folder dir(L"al-planted-");
    std::error_code ec;
    fs::copy_file(Program(L"scene.exe"), dir.path / L"scene.exe", ec);
    CHECK(!ec);
    const std::string text = "not a library";
    WriteAll(dir.path / L"d3d11.dll", Bytes(text.begin(), text.end()));
    CHECK(ExitCodeOf((dir.path / L"scene.exe").wstring()) == 1);
}

// Outside its parent's sandbox web.exe ends before it loads the libcef.dll beside it, whatever that is.
TEST(WebExeLoadsNothingOutsideTheSandbox) {
    const Folder dir(L"al-web-");
    std::error_code ec;
    fs::copy_file(Program(L"web\\web.exe"), dir.path / L"web.exe", ec);
    CHECK(!ec);
    CHECK(ExitCodeOf((dir.path / L"web.exe").wstring()) == 7);
    const std::string text = "not a library";
    WriteAll(dir.path / L"libcef.dll", Bytes(text.begin(), text.end()));
    CHECK(ExitCodeOf((dir.path / L"web.exe").wstring()) == 7);
}

// Outside its parent's sandbox video.exe ends before it loads FFmpeg's libraries beside it, whatever they are.
TEST(VideoExeLoadsNothingOutsideTheSandbox) {
    const Folder dir(L"al-video-");
    std::error_code ec;
    fs::copy_file(Program(L"video\\video.exe"), dir.path / L"video.exe", ec);
    CHECK(!ec);
    CHECK(ExitCodeOf((dir.path / L"video.exe").wstring()) == 5);
    const std::string text = "not a library";
    for (const wchar_t *name : {L"avutil-61.dll", L"avcodec-63.dll", L"avformat-63.dll"}) WriteAll(dir.path / name, Bytes(text.begin(), text.end()));
    CHECK(ExitCodeOf((dir.path / L"video.exe").wstring()) == 5);
}