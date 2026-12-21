// The settings app's elevated commands (store.h, commit.h), its importer (staging.h) and its
// exporter (exporter.h), run against scratch directories: no elevation, nothing installed.
#include "check.h"

#include <windows.h>
#include <shellapi.h>
#include <winioctl.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "animelogon/alcmanifest.h"
#include "animelogon/bitmap.h"
#include "animelogon/components.h"
#include "animelogon/files.h"
#include "animelogon/i18n.h"
#include "animelogon/image.h"
#include "animelogon/machine.h"
#include "animelogon/package.h"
#include "animelogon/paths.h"
#include "animelogon/resolve.h"
#include "animelogon/plugin.h"
#include "animelogon/secure.h"
#include "animelogon/settings.h"
#include "animelogon/sha256.h"
#include "animelogon/skin.h"
#include "animelogon/text.h"
#include "animelogon/theme.h"
#include "animelogon/wallhealth.h"
#include "animelogon/wallpaper.h"
#include "animelogon/scenegraph.h"
#include "animelogon/texture.h"

#include "commit.h"
#include "exporter.h"
#include "format1_builtins.h"
#include "h264_fixture.h"
#include "junction.h"
#include "sceneimport.h"
#include "scratch.h"
#include "staging.h"
#include "store.h"

using namespace animelogon;

namespace {

// --- scratch space ------------------------------------------------------------------------

std::wstring ScratchDir() {
    wchar_t temp[MAX_PATH + 1], longer[32768];
    GetTempPathW(ARRAYSIZE(temp), temp);
    const DWORD n = GetLongPathNameW(temp, longer, ARRAYSIZE(longer));
    std::wstring dir = n && n < ARRAYSIZE(longer) ? longer : temp;
    while (!dir.empty() && dir.back() == L'\\') dir.pop_back();
    dir += L"\\animelogon-test-" + RandomHex(6);
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir;
}

// An import directory in the shape the elevated commands accept, under `scratch`.
std::wstring ImportDir(const std::wstring &scratch) {
    const std::wstring dir = scratch + L"\\AnimeLogon\\import\\" + RandomHex(6);
    paths::CreateDirectories(dir);
    return dir;
}

bool Exists(const std::wstring &path) { return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES; }

bool WriteAll(const std::wstring &path, const void *bytes, size_t size) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD wrote = 0;
    const bool ok = WriteFile(h, bytes, (DWORD)size, &wrote, nullptr) && wrote == size;
    CloseHandle(h);
    return ok;
}
bool WriteAll(const std::wstring &path, const std::vector<uint8_t> &bytes) { return WriteAll(path, bytes.data(), bytes.size()); }
bool WriteAll(const std::wstring &path, const std::string &text) { return WriteAll(path, text.data(), text.size()); }

std::vector<uint8_t> ReadAll(const std::wstring &path) {
    std::vector<uint8_t> bytes;
    secure::ReadFileBytes(path, &bytes, 256 * 1024 * 1024);
    return bytes;
}

std::string Text(const std::vector<uint8_t> &bytes) { return std::string(bytes.begin(), bytes.end()); }

size_t CountEntries(const std::wstring &dir) {
    size_t n = 0;
    WIN32_FIND_DATAW fd;
    HANDLE f = FindFirstFileW((dir + L"\\*").c_str(), &fd);
    if (f == INVALID_HANDLE_VALUE) return 0;
    do {
        if (wcscmp(fd.cFileName, L".") && wcscmp(fd.cFileName, L"..")) ++n;
    } while (FindNextFileW(f, &fd));
    FindClose(f);
    return n;
}

using scratch::PlainTarget;
using scratch::ScratchStore;

// --- content -------------------------------------------------------------------------------

// A w x h picture with every pixel different enough to notice a change.
image::Picture Pixels(int w, int h, uint8_t seed) {
    image::Picture p;
    p.width = w;
    p.height = h;
    p.bgra.resize((size_t)w * h * 4);
    for (size_t i = 0; i < p.bgra.size(); ++i) p.bgra[i] = (i % 4 == 3) ? 255 : (uint8_t)(i * 7 + seed);
    return p;
}

std::vector<uint8_t> Bmp(const image::Picture &p) { return bitmap::Build(p.width, p.height, p.bgra.data(), p.bgra.size()); }

// The manifest.json packing writes for a component.alc that imports `imports` (name, text).
package::Item ManifestFor(const std::string &alcText, const std::vector<std::pair<std::wstring, std::string>> &imports = {}) {
    alc::Component c;
    std::wstring why;
    alc::Parse(alcText, &c, &why, [&imports](const std::wstring &name, std::string *utf8, std::wstring *) {
        for (const auto &[file, text] : imports)
            if (file == name) return *utf8 = text, true;
        return false;
    });
    const std::string json = alc::PackageManifest(c, alcText);
    return {"manifest.json", L"", std::vector<uint8_t>(json.begin(), json.end())};
}

std::string ImageIni(int w, int h, const std::wstring &extra = L"") {
    WallpaperInfo info;
    info.kind = WallpaperKind::Image;
    info.name = L"Test picture";
    info.width = w;
    info.height = h;
    return ToUtf8(SerializeWallpaperInfo(info) + extra);
}

std::string VideoIni(bool audio) {
    WallpaperInfo info;
    info.kind = WallpaperKind::Video;
    info.name = L"Test video";
    info.width = 1920;
    info.height = 1080;
    info.frameRateNum = 30;
    info.frameRateDen = 1;
    info.durationMs = 1000;
    info.hasAudio = audio;
    return ToUtf8(SerializeWallpaperInfo(info));
}

// A 1920 x 1080 video.mp4 as the settings app writes one, which the elevated side checks in full.
std::vector<uint8_t> Mp4() {
    static const std::vector<uint8_t> bytes = [] {
        wchar_t temp[MAX_PATH] = {};
        GetTempPathW(MAX_PATH, temp);
        return h264fixture::VideoMp4(std::wstring(temp) + L"animelogon-video-" + RandomHex(6) + L".mp4");
    }();
    return bytes;
}

std::vector<uint8_t> Wav(uint32_t dataBytes) {
    std::vector<uint8_t> h(44 + dataBytes, 0);
    auto put32 = [&](size_t at, uint32_t v) { std::memcpy(&h[at], &v, 4); };
    auto put16 = [&](size_t at, uint16_t v) { std::memcpy(&h[at], &v, 2); };
    std::memcpy(&h[0], "RIFF", 4);
    put32(4, 36 + dataBytes);
    std::memcpy(&h[8], "WAVEfmt ", 8);
    put32(16, 16);
    put16(20, 1);
    put16(22, 2);
    put32(24, 48000);
    put32(28, 48000 * 4);
    put16(32, 4);
    put16(34, 16);
    std::memcpy(&h[36], "data", 4);
    put32(40, dataBytes);
    for (uint32_t i = 0; i < dataBytes; ++i) h[44 + i] = (uint8_t)(i * 13);
    return h;
}

// The clock with another name: a second, different component.
std::string ComponentText(const std::string &name) {
    std::string text = ToUtf8(kFormat1Clock);
    const std::string from = u8"name=\"时钟\"";
    text.replace(text.find(from), from.size(), "name=\"" + name + "\"");
    return text;
}

std::string Normalized(const std::string &text) {
    skin::Skin s;
    skin::Parse(text, &s, nullptr);
    return skin::Normalize(s);
}

theme::Theme PackageTheme(const std::wstring &wallpaper, std::vector<std::pair<std::wstring, std::wstring>> instances) {
    theme::Theme t;
    t.name = L"Seaside";
    t.author = L"Tester";
    t.wallpaper = wallpaper;
    for (const auto &[id, ref] : instances) t.components.push_back({id, ref, true, {}});
    return t;
}

void StageImageWallpaper(const std::wstring &dir, const image::Picture &p) {
    CreateDirectoryW(dir.c_str(), nullptr);
    WriteAll(dir + L"\\wallpaper.ini", ImageIni(p.width, p.height));
    WriteAll(dir + L"\\image.bmp", Bmp(p));
}

// A package staging with an image wallpaper, two different components and the clock.
std::wstring StagePackage(const std::wstring &scratch, const image::Picture &p) {
    const std::wstring dir = ImportDir(scratch);
    theme::Theme t = PackageTheme(L"wallpaper.png", {{L"clock", L"clock"}, {L"big", L"components/big.xml"},
                                                     {L"small", L"components/small.xml"}});
    t.components[1].sets[L"size"] = L"12";
    WriteAll(dir + L"\\theme.xml", theme::Normalize(t));
    StageImageWallpaper(dir + L"\\wallpaper", p);
    CreateDirectoryW((dir + L"\\components").c_str(), nullptr);
    WriteAll(dir + L"\\components\\big.xml", ComponentText("Big"));
    WriteAll(dir + L"\\components\\small.xml", ComponentText("Small"));
    return dir;
}

std::vector<std::wstring> Args(std::initializer_list<std::wstring> list) { return std::vector<std::wstring>(list); }

const std::wstring kIdA = L"0123456789abcdef";
const std::wstring kIdB = L"fedcba9876543210";

}  // namespace

// --- the command line -------------------------------------------------------------------------

TEST(CommitCommandLineIsChecked) {
    const std::wstring scratch = ScratchDir();
    const std::wstring dir = ImportDir(scratch);
    std::vector<commit::Command> c;
    CHECK(commit::Parse(Args({}), &c) == commit::kBadArgs);
    CHECK(commit::Parse(Args({L"--commit-package", dir}), &c) == commit::kOk && c.size() == 1 && c[0].args[0] == dir);
    CHECK(commit::Parse(Args({L"--commit-wallpaper", kIdA, dir}), &c) == commit::kOk);
    CHECK(commit::Parse(Args({L"--commit-component", kIdA, dir}), &c) == commit::kOk);
    CHECK(commit::Parse(Args({L"--commit-theme", kIdA, dir}), &c) == commit::kOk);
    CHECK(commit::Parse(Args({L"--switch-on"}), &c) == commit::kOk && c.size() == 1);
    CHECK(commit::Parse(Args({L"--remove-file", std::wstring(64, L'a')}), &c) == commit::kOk && c.size() == 1);
    CHECK(commit::Parse(Args({L"--remove-file", std::wstring(64, L'A')}), &c) == commit::kBadArgs);
    CHECK(commit::Parse(Args({L"--remove-file", L"settings.ini"}), &c) == commit::kBadArgs);
    // Several commands in one prompt, all checked before any runs.
    CHECK(commit::Parse(Args({L"--remove-theme", kIdA, L"--remove-wallpaper", kIdB, L"--remove-component", kIdA}), &c) ==
              commit::kOk &&
          c.size() == 3 && c[1].name == L"--remove-wallpaper" && c[1].args[0] == kIdB);
    CHECK(commit::Parse(Args({L"--remove-theme", kIdA, L"--remove-wallpaper", L"default"}), &c) == commit::kBadArgs &&
          c.empty());
    // Built-ins are never written or removed, and ids have one spelling.
    CHECK(commit::Parse(Args({L"--commit-wallpaper", L"default", dir}), &c) == commit::kBadArgs);
    CHECK(commit::Parse(Args({L"--remove-wallpaper", L"none"}), &c) == commit::kBadArgs);
    CHECK(commit::Parse(Args({L"--remove-component", L"clock"}), &c) == commit::kBadArgs);
    CHECK(commit::Parse(Args({L"--remove-theme", L"default"}), &c) == commit::kBadArgs);
    CHECK(commit::Parse(Args({L"--remove-theme", L"0123456789ABCDEF"}), &c) == commit::kBadArgs);
    CHECK(commit::Parse(Args({L"--remove-theme", L"0123456789abcde"}), &c) == commit::kBadArgs);
    // Only an import directory, and every argument present, and nothing left over.
    CHECK(commit::Parse(Args({L"--commit-package", L"C:\\Windows\\Temp"}), &c) == commit::kBadArgs);
    CHECK(commit::Parse(Args({L"--commit-package", scratch + L"\\AnimeLogon\\import\\..\\import\\0123456789ab"}), &c) ==
          commit::kBadArgs);
    CHECK(commit::Parse(Args({L"--commit-package", scratch + L"\\AnimeLogon\\import\\0123456789AB"}), &c) == commit::kBadArgs);
    CHECK(commit::Parse(Args({L"--commit-theme", kIdA}), &c) == commit::kBadArgs);
    CHECK(commit::Parse(Args({L"--switch-on", L"now"}), &c) == commit::kBadArgs);
    // The commands themes replaced are gone.
    CHECK(commit::Parse(Args({L"--commit-import", kIdA, dir}), &c) == commit::kBadArgs);
    CHECK(commit::Parse(Args({L"--commit-remove", kIdA}), &c) == commit::kBadArgs);
    CHECK(commit::Parse(Args({L"--remove", kIdA}), &c) == commit::kBadArgs);
    CHECK(commit::Parse(Args({L"--commit-skin", kIdA, dir}), &c) == commit::kBadArgs);
    CHECK(commit::Parse(Args({L"--remove-skin", kIdA}), &c) == commit::kBadArgs);
    // The functions check for themselves too.
    PlainTarget t(scratch + L"\\data");
    CHECK(store::CommitWallpaper(t, L"default", dir) == commit::kBadArgs);
    CHECK(store::CommitPackage(t, scratch) == commit::kBadArgs);
    CHECK(store::RemoveComponent(t, L"clock") == commit::kBadArgs);
    secure::RemoveTree(scratch);
}

TEST(CommitArgumentsQuoteForTheChild) {
    for (const std::wstring &arg : {std::wstring(L"C:\\Users\\A B\\AppData\\Local\\AnimeLogon\\import\\0123456789ab"),
                                    std::wstring(L"plain"), std::wstring(L"ends with\\"), std::wstring(L"say \"hi\"\\"),
                                    std::wstring()}) {
        int argc = 0;
        wchar_t **argv = CommandLineToArgvW((L"config.exe " + commit::Quote(arg)).c_str(), &argc);
        CHECK(argv && argc == 2 && arg == argv[1]);
        LocalFree(argv);
    }
}

// --- one entry at a time ----------------------------------------------------------------------

TEST(CommitWallpaperWritesItAfresh) {
    const std::wstring scratch = ScratchDir();
    PlainTarget t(scratch + L"\\data");
    const image::Picture p = Pixels(8, 6, 1);
    const std::wstring dir = ImportDir(scratch);
    // A sha256 in the staging is never believed.
    WriteAll(dir + L"\\wallpaper.ini",
             ImageIni(8, 6, L"sha256 = 0000000000000000000000000000000000000000000000000000000000000000\r\nbogus = 1\r\n"));
    WriteAll(dir + L"\\image.bmp", Bmp(p));
    CHECK(store::CommitWallpaper(t, kIdA, dir) == commit::kOk);
    WallpaperInfo w;
    CHECK(ParseWallpaperInfo(FromUtf8(Text(ReadAll(store::In(t, WallpaperInfoPath(kIdA))))), &w));
    CHECK(w.kind == WallpaperKind::Image && w.width == 8 && w.height == 6 && w.name == L"Test picture");
    const std::vector<uint8_t> bmp = Bmp(p);
    CHECK(w.sha256 == Sha256Of(bmp.data(), bmp.size()));
    CHECK(ReadAll(store::In(t, WallpaperImagePath(kIdA))) == bmp);
    CHECK(Text(ReadAll(store::In(t, WallpaperInfoPath(kIdA)))).find("bogus") == std::string::npos);
    // An id is never written over.
    CHECK(store::CommitWallpaper(t, kIdA, dir) == commit::kFailed);
    CHECK(store::RemoveWallpaper(t, kIdA) == commit::kOk && !Exists(store::In(t, WallpaperDir(kIdA))));

    // A video's hash covers the video, then the sound.
    const std::wstring vdir = ImportDir(scratch);
    const std::vector<uint8_t> mp4 = Mp4(), wav = Wav(4096);
    WriteAll(vdir + L"\\wallpaper.ini", VideoIni(true));
    WriteAll(vdir + L"\\video.mp4", mp4);
    WriteAll(vdir + L"\\audio.wav", wav);
    CHECK(store::CommitWallpaper(t, kIdB, vdir) == commit::kOk);
    CHECK(ParseWallpaperInfo(FromUtf8(Text(ReadAll(store::In(t, WallpaperInfoPath(kIdB))))), &w));
    std::vector<uint8_t> both = mp4;
    both.insert(both.end(), wav.begin(), wav.end());
    CHECK(w.kind == WallpaperKind::Video && w.hasAudio && w.sha256 == Sha256Of(both.data(), both.size()));
    CHECK(ReadAll(store::In(t, WallpaperVideoPath(kIdB))) == mp4 && ReadAll(store::In(t, WallpaperAudioPath(kIdB))) == wav);
    secure::RemoveTree(scratch);
}

// The bundled wallpaper's entry is install.exe's: nothing is committed under its id, and naming it
// for removal leaves it where it is without failing the command.
TEST(StoreLeavesTheBundledWallpaperAlone) {
    const std::wstring scratch = ScratchDir();
    PlainTarget t(scratch + L"\\data");
    const std::wstring dir = ImportDir(scratch);
    const std::vector<uint8_t> mp4 = Mp4();
    WriteAll(dir + L"\\wallpaper.ini", VideoIni(false));
    WriteAll(dir + L"\\video.mp4", mp4);
    CHECK(store::CommitWallpaper(t, kBundledWallpaper, dir) == commit::kBadArgs);
    CHECK(!Exists(store::In(t, WallpaperDir(kBundledWallpaper))));
    // As install.exe leaves it.
    const std::wstring bundled = store::In(t, WallpaperDir(kBundledWallpaper));
    CHECK(t.MakeDirectory(t.Root()) == ERROR_SUCCESS && t.MakeDirectory(store::In(t, WallpapersDir())) == ERROR_SUCCESS);
    CHECK(t.MakeDirectory(bundled) == ERROR_SUCCESS);
    CHECK(t.WriteBytes(bundled + L"\\video.mp4", mp4.data(), mp4.size()) == ERROR_SUCCESS);
    CHECK(store::RemoveWallpaper(t, kBundledWallpaper) == commit::kOk);
    CHECK(ReadAll(bundled + L"\\video.mp4") == mp4);
    for (int i = 0; i < 1000; ++i) CHECK(NewWallpaperId() != kBundledWallpaper);
    secure::RemoveTree(scratch);
}

TEST(CommitWallpaperRefusesHostileStaging) {
    const std::wstring scratch = ScratchDir();
    PlainTarget t(scratch + L"\\data");
    const image::Picture p = Pixels(8, 6, 2);
    auto refused = [&](const std::wstring &dir) {
        const bool failed = store::CommitWallpaper(t, kIdA, dir) == commit::kFailed;
        return failed && !Exists(store::In(t, WallpaperDir(kIdA)));
    };
    {  // the bitmap is not the size wallpaper.ini says
        const std::wstring dir = ImportDir(scratch);
        WriteAll(dir + L"\\wallpaper.ini", ImageIni(6, 8));
        WriteAll(dir + L"\\image.bmp", Bmp(p));
        CHECK(refused(dir));
    }
    {  // a bitmap one byte short of its header's size
        const std::wstring dir = ImportDir(scratch);
        std::vector<uint8_t> bmp = Bmp(p);
        bmp.pop_back();
        WriteAll(dir + L"\\wallpaper.ini", ImageIni(8, 6));
        WriteAll(dir + L"\\image.bmp", bmp);
        CHECK(refused(dir));
    }
    {  // a PNG where the bitmap should be
        const std::wstring dir = ImportDir(scratch);
        std::vector<uint8_t> png;
        image::EncodePng(p.width, p.height, p.bgra.data(), p.bgra.size(), &png, nullptr);
        WriteAll(dir + L"\\wallpaper.ini", ImageIni(8, 6));
        WriteAll(dir + L"\\image.bmp", png);
        CHECK(refused(dir));
    }
    {  // something else beside it
        const std::wstring dir = ImportDir(scratch);
        StageImageWallpaper(dir, p);
        WriteAll(dir + L"\\video.mp4", Mp4());
        CHECK(refused(dir));
    }
    {  // a file with a second name, which someone could change through the other
        const std::wstring dir = ImportDir(scratch);
        WriteAll(dir + L"\\wallpaper.ini", ImageIni(8, 6));
        WriteAll(scratch + L"\\elsewhere.bmp", Bmp(p));
        CHECK(CreateHardLinkW((dir + L"\\image.bmp").c_str(), (scratch + L"\\elsewhere.bmp").c_str(), nullptr));
        CHECK(refused(dir));
    }
    {  // the staging itself reached through a junction
        const std::wstring real = ImportDir(scratch);
        StageImageWallpaper(real, p);
        const std::wstring parent = scratch + L"\\AnimeLogon\\import";
        const std::wstring link = parent + L"\\" + RandomHex(6);
        CHECK(MakeJunction(link, real));
        CHECK(refused(link));
        // The same staging through its own path is fine.
        CHECK(store::CommitWallpaper(t, kIdB, real) == commit::kOk && store::RemoveWallpaper(t, kIdB) == commit::kOk);
    }
    {  // a video that is not an MP4
        const std::wstring dir = ImportDir(scratch);
        std::vector<uint8_t> mp4 = Mp4();
        mp4[4] = 'x';
        WriteAll(dir + L"\\wallpaper.ini", VideoIni(false));
        WriteAll(dir + L"\\video.mp4", mp4);
        CHECK(refused(dir));
    }
    {  // a video.mp4 whose decoder configuration disagrees with its parameter sets
        const std::wstring dir = ImportDir(scratch);
        std::vector<uint8_t> mp4 = Mp4();
        const std::string tag = "avcC";
        const auto at = std::search(mp4.begin(), mp4.end(), tag.begin(), tag.end());
        CHECK(at != mp4.end());
        if (at != mp4.end()) at[5] ^= 0x01;  // the profile
        WriteAll(dir + L"\\wallpaper.ini", VideoIni(false));
        WriteAll(dir + L"\\video.mp4", mp4);
        CHECK(refused(dir));
    }
    {  // a byte more at the end than the moov
        const std::wstring dir = ImportDir(scratch);
        std::vector<uint8_t> mp4 = Mp4();
        mp4.push_back(0);
        WriteAll(dir + L"\\wallpaper.ini", VideoIni(false));
        WriteAll(dir + L"\\video.mp4", mp4);
        CHECK(refused(dir));
    }
    {  // a picture of a size wallpaper.ini does not say
        const std::wstring dir = ImportDir(scratch);
        std::string ini = VideoIni(false);
        ini.replace(ini.find("width = 1920"), 12, "width = 1280");
        WriteAll(dir + L"\\wallpaper.ini", ini);
        WriteAll(dir + L"\\video.mp4", Mp4());
        CHECK(refused(dir));
    }
    {  // sound that wallpaper.ini does not mention, and sound it mentions that is missing
        const std::wstring dir = ImportDir(scratch), dir2 = ImportDir(scratch);
        WriteAll(dir + L"\\wallpaper.ini", VideoIni(false));
        WriteAll(dir + L"\\video.mp4", Mp4());
        WriteAll(dir + L"\\audio.wav", Wav(64));
        CHECK(refused(dir));
        WriteAll(dir2 + L"\\wallpaper.ini", VideoIni(true));
        WriteAll(dir2 + L"\\video.mp4", Mp4());
        CHECK(refused(dir2));
    }
    {  // sound that is not the canonical WAV
        const std::wstring dir = ImportDir(scratch);
        std::vector<uint8_t> wav = Wav(64);
        wav[24] = 0x44;  // 44.1 kHz-ish
        WriteAll(dir + L"\\wallpaper.ini", VideoIni(true));
        WriteAll(dir + L"\\video.mp4", Mp4());
        WriteAll(dir + L"\\audio.wav", wav);
        CHECK(refused(dir));
    }
    {  // a scene, which this version cannot show
        const std::wstring dir = ImportDir(scratch);
        WriteAll(dir + L"\\wallpaper.ini", std::string("type = scene\r\nwidth = 8\r\nheight = 6\r\n"));
        CHECK(refused(dir));
    }
    secure::RemoveTree(scratch);
}

TEST(CommitComponentAndTheme) {
    const std::wstring scratch = ScratchDir();
    PlainTarget t(scratch + L"\\data");
    const std::wstring dir = ImportDir(scratch);
    WriteAll(dir + L"\\component.xml", ComponentText("Big"));
    CHECK(store::CommitComponent(t, kIdA, dir) == commit::kOk);
    CHECK(Text(ReadAll(store::In(t, ComponentFilePath(kIdA)))) == Normalized(ComponentText("Big")));
    CHECK(store::CommitComponent(t, kIdA, dir) == commit::kFailed);  // never reused
    const std::wstring bad = ImportDir(scratch);
    WriteAll(bad + L"\\component.xml", std::string("<component format=\"1\" name=\"x\"><script/></component>"));
    CHECK(store::CommitComponent(t, kIdB, bad) == commit::kFailed && !Exists(store::In(t, ComponentDir(kIdB))));

    // A theme's refs must name what is there.
    const std::wstring themeDir = ImportDir(scratch);
    theme::Theme th = PackageTheme(L"default", {{L"clock", L"clock"}, {L"big", kIdA}});
    WriteAll(themeDir + L"\\theme.xml", theme::Normalize(th));
    CHECK(store::CommitTheme(t, kIdB, themeDir) == commit::kOk);
    theme::Theme back;
    CHECK(theme::Parse(Text(ReadAll(store::In(t, ThemeFilePath(kIdB)))), theme::Form::Installed, &back, nullptr));
    CHECK(back.components.size() == 2 && back.components[1].ref == kIdA);
    // Every built-in component is there to show, though components\ holds none of them: a theme
    // copied from one that shows the spectrum or the battery goes in.
    {
        const std::wstring builtIns = ImportDir(scratch);
        std::vector<std::pair<std::wstring, std::wstring>> all;
        for (const std::wstring &id : BuiltInComponents()) all.push_back({L"b" + std::to_wstring(all.size()), id});
        CHECK(all.size() > 5);
        WriteAll(builtIns + L"\\theme.xml", theme::Normalize(PackageTheme(L"default", all)));
        CHECK(store::CommitTheme(t, L"4444444444444444", builtIns) == commit::kOk);
        theme::Theme copied;
        CHECK(theme::Parse(Text(ReadAll(store::In(t, ThemeFilePath(L"4444444444444444")))), theme::Form::Installed, &copied, nullptr));
        CHECK(copied.components.size() == all.size());
    }
    const std::wstring missing = ImportDir(scratch);
    th.wallpaper = L"1111111111111111";  // no such wallpaper
    WriteAll(missing + L"\\theme.xml", theme::Normalize(th));
    CHECK(store::CommitTheme(t, L"2222222222222222", missing) == commit::kFailed);
    const std::wstring noComponent = ImportDir(scratch);
    th.wallpaper = L"none";
    th.components[1].ref = L"3333333333333333";
    WriteAll(noComponent + L"\\theme.xml", theme::Normalize(th));
    CHECK(store::CommitTheme(t, L"2222222222222222", noComponent) == commit::kFailed);
    const std::wstring packageForm = ImportDir(scratch);
    WriteAll(packageForm + L"\\theme.xml", theme::Normalize(PackageTheme(L"wallpaper.png", {})));
    CHECK(store::CommitTheme(t, L"2222222222222222", packageForm) == commit::kFailed);
    CHECK(!Exists(store::In(t, ThemeDir(L"2222222222222222"))));
    CHECK(store::RemoveTheme(t, kIdB) == commit::kOk && !Exists(store::In(t, ThemeDir(kIdB))));
    secure::RemoveTree(scratch);
}

// --- packages ---------------------------------------------------------------------------------

TEST(CommitPackageAssignsIdsAndRewritesRefs) {
    const std::wstring scratch = ScratchDir();
    PlainTarget t(scratch + L"\\data");
    const image::Picture p = Pixels(16, 9, 3);
    store::PackageResult r;
    CHECK(store::CommitPackage(t, StagePackage(scratch, p), &r) == commit::kOk);
    CHECK(IsWallpaperId(r.wallpaperId) && !r.wallpaperReused && r.componentsReused.empty());
    CHECK(r.components.size() == 2 && IsComponentId(r.components[L"components/big.xml"]) &&
          r.components[L"components/big.xml"] != r.components[L"components/small.xml"]);
    theme::Theme th;
    CHECK(theme::Parse(Text(ReadAll(store::In(t, ThemeFilePath(r.themeId)))), theme::Form::Installed, &th, nullptr));
    CHECK(th.name == L"Seaside" && th.wallpaper == r.wallpaperId && th.components.size() == 3);
    CHECK(th.components[0].ref == L"clock" && th.components[1].ref == r.components[L"components/big.xml"] &&
          th.components[2].ref == r.components[L"components/small.xml"] && th.components[1].sets.at(L"size") == L"12");
    CHECK(Text(ReadAll(store::In(t, ComponentFilePath(r.components[L"components/small.xml"])))) ==
          Normalized(ComponentText("Small")));
    const std::vector<uint8_t> bmp = Bmp(p);
    WallpaperInfo w;
    CHECK(ParseWallpaperInfo(FromUtf8(Text(ReadAll(store::In(t, WallpaperInfoPath(r.wallpaperId))))), &w));
    CHECK(w.sha256 == Sha256Of(bmp.data(), bmp.size()) && ReadAll(store::In(t, WallpaperImagePath(r.wallpaperId))) == bmp);

    // The same package again: a new theme, everything else found where it already is.
    store::PackageResult again;
    CHECK(store::CommitPackage(t, StagePackage(scratch, p), &again) == commit::kOk);
    CHECK(again.themeId != r.themeId && again.wallpaperId == r.wallpaperId && again.wallpaperReused);
    CHECK(again.components == r.components && again.componentsReused.size() == 2);
    CHECK(CountEntries(store::In(t, WallpapersDir())) == 1 && CountEntries(store::In(t, ComponentsDir())) == 2 &&
          CountEntries(store::In(t, ThemesDir())) == 2);

    // Another picture is another wallpaper; two files with the same component are one.
    const std::wstring dir = ImportDir(scratch);
    WriteAll(dir + L"\\theme.xml", theme::Normalize(PackageTheme(L"wallpaper.jpg", {{L"one", L"components/one.xml"},
                                                                                     {L"two", L"components/two.xml"}})));
    StageImageWallpaper(dir + L"\\wallpaper", Pixels(16, 9, 4));
    CreateDirectoryW((dir + L"\\components").c_str(), nullptr);
    WriteAll(dir + L"\\components\\one.xml", ComponentText("Twin"));
    WriteAll(dir + L"\\components\\two.xml", ComponentText("Twin"));
    store::PackageResult third;
    CHECK(store::CommitPackage(t, dir, &third) == commit::kOk);
    CHECK(third.wallpaperId != r.wallpaperId && !third.wallpaperReused);
    CHECK(third.components.size() == 2 && third.components[L"components/one.xml"] == third.components[L"components/two.xml"]);
    CHECK(third.componentsReused.empty() && CountEntries(store::In(t, ComponentsDir())) == 3);

    // A theme on the built-in wallpaper and the clock alone: nothing but the theme is written.
    const std::wstring bare = ImportDir(scratch);
    WriteAll(bare + L"\\theme.xml", theme::Normalize(PackageTheme(L"default", {{L"clock", L"clock"}})));
    store::PackageResult fourth;
    CHECK(store::CommitPackage(t, bare, &fourth) == commit::kOk && fourth.wallpaperId.empty() && fourth.components.empty());
    CHECK(CountEntries(store::In(t, WallpapersDir())) == 2 && CountEntries(store::In(t, ThemesDir())) == 4);
    secure::RemoveTree(scratch);
}

TEST(CommitPackageRefusesWhatTheThemeDoesNotName) {
    const std::wstring scratch = ScratchDir();
    PlainTarget t(scratch + L"\\data");
    const image::Picture p = Pixels(8, 6, 5);
    auto refused = [&](const std::wstring &dir) {
        const bool failed = store::CommitPackage(t, dir) == commit::kFailed;
        return failed && CountEntries(store::In(t, ThemesDir())) == 0 && CountEntries(store::In(t, WallpapersDir())) == 0 &&
               CountEntries(store::In(t, ComponentsDir())) == 0;
    };
    {  // theme.xml names a video, the staging holds a picture
        const std::wstring dir = ImportDir(scratch);
        WriteAll(dir + L"\\theme.xml", theme::Normalize(PackageTheme(L"wallpaper.mp4", {})));
        StageImageWallpaper(dir + L"\\wallpaper", p);
        CHECK(refused(dir));
    }
    {  // theme.xml names the built-in wallpaper, but one is staged
        const std::wstring dir = ImportDir(scratch);
        WriteAll(dir + L"\\theme.xml", theme::Normalize(PackageTheme(L"default", {})));
        StageImageWallpaper(dir + L"\\wallpaper", p);
        CHECK(refused(dir));
    }
    {  // theme.xml names a picture, none is staged
        const std::wstring dir = ImportDir(scratch);
        WriteAll(dir + L"\\theme.xml", theme::Normalize(PackageTheme(L"wallpaper.png", {})));
        CHECK(refused(dir));
    }
    {  // a component theme.xml names is missing; one it does not name is there
        const std::wstring dir = ImportDir(scratch), dir2 = ImportDir(scratch);
        WriteAll(dir + L"\\theme.xml", theme::Normalize(PackageTheme(L"none", {{L"a", L"components/a.xml"}})));
        CreateDirectoryW((dir + L"\\components").c_str(), nullptr);
        WriteAll(dir + L"\\components\\b.xml", ComponentText("B"));
        CHECK(refused(dir));
        WriteAll(dir2 + L"\\theme.xml", theme::Normalize(PackageTheme(L"none", {{L"a", L"components/a.xml"}})));
        CreateDirectoryW((dir2 + L"\\components").c_str(), nullptr);
        WriteAll(dir2 + L"\\components\\a.xml", ComponentText("A"));
        WriteAll(dir2 + L"\\components\\b.xml", ComponentText("B"));
        CHECK(refused(dir2));
    }
    {  // refs in installed form: a package names files, not ids
        const std::wstring dir = ImportDir(scratch);
        WriteAll(dir + L"\\theme.xml", theme::Normalize(PackageTheme(L"0123456789abcdef", {})));
        CHECK(refused(dir));
        const std::wstring dir2 = ImportDir(scratch);
        WriteAll(dir2 + L"\\theme.xml", theme::Normalize(PackageTheme(L"none", {{L"a", L"0123456789abcdef"}})));
        CHECK(refused(dir2));
    }
    {  // a component that does not parse
        const std::wstring dir = ImportDir(scratch);
        WriteAll(dir + L"\\theme.xml", theme::Normalize(PackageTheme(L"none", {{L"a", L"components/a.xml"}})));
        CreateDirectoryW((dir + L"\\components").c_str(), nullptr);
        WriteAll(dir + L"\\components\\a.xml", std::string("<component/>"));
        CHECK(refused(dir));
    }
    {  // the wallpaper directory is a junction to a good one
        const std::wstring good = ImportDir(scratch);
        StageImageWallpaper(good + L"\\wallpaper", p);
        const std::wstring dir = ImportDir(scratch);
        WriteAll(dir + L"\\theme.xml", theme::Normalize(PackageTheme(L"wallpaper.png", {})));
        CHECK(MakeJunction(dir + L"\\wallpaper", good + L"\\wallpaper"));
        CHECK(refused(dir));
    }
    {  // a wallpaper too large for its declared size
        const std::wstring dir = ImportDir(scratch);
        WriteAll(dir + L"\\theme.xml", theme::Normalize(PackageTheme(L"wallpaper.png", {})));
        CreateDirectoryW((dir + L"\\wallpaper").c_str(), nullptr);
        WriteAll(dir + L"\\wallpaper\\wallpaper.ini", ImageIni(8, 5));
        WriteAll(dir + L"\\wallpaper\\image.bmp", Bmp(p));
        CHECK(refused(dir));
    }
    secure::RemoveTree(scratch);
}

TEST(CommitPackageUndoesItselfOnFailure) {
    const std::wstring scratch = ScratchDir();
    PlainTarget t(scratch + L"\\data");
    t.FailWritesOf(L"theme.xml");
    CHECK(store::CommitPackage(t, StagePackage(scratch, Pixels(8, 6, 6))) == commit::kFailed);
    CHECK(CountEntries(store::In(t, ThemesDir())) == 0 && CountEntries(store::In(t, WallpapersDir())) == 0 &&
          CountEntries(store::In(t, ComponentsDir())) == 0);
    // An installed wallpaper the package found is not taken away by its failure.
    t.FailWritesOf(nullptr);
    store::PackageResult r;
    CHECK(store::CommitPackage(t, StagePackage(scratch, Pixels(8, 6, 6)), &r) == commit::kOk);
    t.FailWritesOf(L"theme.xml");
    CHECK(store::CommitPackage(t, StagePackage(scratch, Pixels(8, 6, 6))) == commit::kFailed);
    CHECK(Exists(store::In(t, WallpaperInfoPath(r.wallpaperId))) && CountEntries(store::In(t, WallpapersDir())) == 1);
    CHECK(CountEntries(store::In(t, ComponentsDir())) == 2 && CountEntries(store::In(t, ThemesDir())) == 1);
    secure::RemoveTree(scratch);
}

// --- the importer -------------------------------------------------------------------------------

TEST(ImportPictureStagesATheme) {
    const std::wstring scratch = ScratchDir();
    PlainTarget t(scratch + L"\\data");
    const image::Picture p = Pixels(40, 30, 7);
    std::vector<uint8_t> png;
    CHECK(image::EncodePng(p.width, p.height, p.bgra.data(), p.bgra.size(), &png, nullptr));
    const std::wstring source = scratch + L"\\Sunset over the harbour.png";
    WriteAll(source, png);
    const std::wstring dir = ImportDir(scratch);
    std::atomic<bool> cancel{false};
    const staging::Result s = staging::Media(source, dir, cancel, nullptr);
    CHECK(s.ok && s.name == L"Sunset over the harbour");
    store::PackageResult r;
    CHECK(store::CommitPackage(t, dir, &r) == commit::kOk);
    theme::Theme th;
    CHECK(theme::Parse(Text(ReadAll(store::In(t, ThemeFilePath(r.themeId)))), theme::Form::Installed, &th, nullptr));
    CHECK(th.name == L"Sunset over the harbour" && th.wallpaper == r.wallpaperId && th.components.size() == 1 &&
          th.components[0].id == L"clock" && th.components[0].ref == L"clock");
    CHECK(ReadAll(store::In(t, WallpaperImagePath(r.wallpaperId))) == Bmp(p));

    // A long name is cut to what a theme may be called.
    const std::wstring longSource = scratch + L"\\" + std::wstring(60, L'a') + L".png";
    WriteAll(longSource, png);
    const std::wstring dir2 = ImportDir(scratch);
    CHECK(staging::Media(longSource, dir2, cancel, nullptr).name == std::wstring(40, L'a'));
    // A name given with the file (a Wallpaper Engine title) is the theme's, cut and on one line
    // as a file's would be.
    const std::wstring dir3 = ImportDir(scratch);
    const staging::Result named = staging::Media(source, dir3, cancel, nullptr, L"【4K60】阿罗娜\n& 普拉娜");
    CHECK(named.ok && named.name == L"【4K60】阿罗娜 & 普拉娜");
    CHECK(theme::Parse(Text(ReadAll(dir3 + L"\\theme.xml")), theme::Form::Package, &th, nullptr) && th.name == named.name);
    CHECK(staging::Media(source, ImportDir(scratch), cancel, nullptr, std::wstring(50, L'b')).name == std::wstring(40, L'b'));
    // A Wallpaper Engine wallpaper's author, title and Workshop item become the theme's author and
    // credit, each made to fit, and go in with it; the title in full, though the name is cut.
    const std::wstring title = L"Perfect Wallpaper-完美壁纸【落樱粒子+多风格动态音频响应+自定义+幻灯片+视频壁纸】-steam独此一家";
    const std::wstring dir4 = ImportDir(scratch);
    const staging::Origin origin{L" 来杀我呀~\n", {title, L"884307090"}};
    CHECK(staging::Media(source, dir4, cancel, nullptr, title, origin).ok);
    CHECK(theme::Parse(Text(ReadAll(dir4 + L"\\theme.xml")), theme::Form::Package, &th, nullptr) && th.name.size() == 40 &&
          th.author == L"来杀我呀~" && th.credit.name == title && th.credit.workshop == L"884307090");
    store::PackageResult credited;
    CHECK(store::CommitPackage(t, dir4, &credited) == commit::kOk);
    CHECK(theme::Parse(Text(ReadAll(store::In(t, ThemeFilePath(credited.themeId)))), theme::Form::Installed, &th, nullptr) &&
          th.author == L"来杀我呀~" && th.credit.name == title && th.credit.workshop == L"884307090");
    // Too long is cut, and what is not an item id is left out.
    const std::wstring dir5 = ImportDir(scratch);
    CHECK(staging::Media(source, dir5, cancel, nullptr, L"", {std::wstring(50, L'c'), {std::wstring(140, L'd'), L"0123"}}).ok);
    CHECK(theme::Parse(Text(ReadAll(dir5 + L"\\theme.xml")), theme::Form::Package, &th, nullptr) && th.author == std::wstring(40, L'c') &&
          th.credit.name == std::wstring(128, L'd') && th.credit.workshop.empty());
    // Without one, as before: no author and no credit, and the theme says format 1.
    const std::string plain = Text(ReadAll(dir3 + L"\\theme.xml"));
    CHECK(plain.find("<credit") == std::string::npos && plain.find("author=") == std::string::npos);
    CHECK(staging::Wallpaper(source, ImportDir(scratch), cancel, nullptr, L"Harbour").name == L"Harbour");
    // Not a picture, by its extension and by its bytes.
    WriteAll(scratch + L"\\notes.png", std::string("hello"));
    const staging::Result bad = staging::Media(scratch + L"\\notes.png", ImportDir(scratch), cancel, nullptr);
    CHECK(!bad.ok && !bad.error.empty());
    secure::RemoveTree(scratch);
}

TEST(ImportPictureStagesAWallpaperAlone) {
    const std::wstring scratch = ScratchDir();
    PlainTarget t(scratch + L"\\data");
    const image::Picture p = Pixels(40, 30, 9);
    std::vector<uint8_t> png;
    CHECK(image::EncodePng(p.width, p.height, p.bgra.data(), p.bgra.size(), &png, nullptr));
    const std::wstring source = scratch + L"\\Harbour at night.png";
    WriteAll(source, png);
    const std::wstring dir = ImportDir(scratch);
    std::atomic<bool> cancel{false};
    const staging::Result s = staging::Wallpaper(source, dir, cancel, nullptr);
    CHECK(s.ok && s.name == L"Harbour at night");
    // Exactly what --commit-wallpaper takes, and no theme.
    CHECK(!Exists(dir + L"\\theme.xml") && !Exists(dir + L"\\wallpaper"));
    CHECK(store::CommitWallpaper(t, kIdA, dir) == commit::kOk);
    WallpaperInfo w;
    CHECK(ParseWallpaperInfo(FromUtf8(Text(ReadAll(store::In(t, WallpaperInfoPath(kIdA))))), &w));
    CHECK(w.kind == WallpaperKind::Image && w.width == 40 && w.height == 30 && w.name == L"Harbour at night");
    CHECK(ReadAll(store::In(t, WallpaperImagePath(kIdA))) == Bmp(p));
    // Not a picture: nothing is staged.
    WriteAll(scratch + L"\\notes.png", std::string("hello"));
    CHECK(!staging::Wallpaper(scratch + L"\\notes.png", ImportDir(scratch), cancel, nullptr).ok);
    secure::RemoveTree(scratch);
}

namespace {

// A zip with one entry stored as deflate (method 8), the way most zip tools write by default.
std::vector<uint8_t> DeflatedZip() {
    const std::string name = "theme.xml";
    const std::vector<uint8_t> data = {0x03, 0x00};  // an empty deflate stream
    std::vector<uint8_t> z;
    auto p16 = [&](uint32_t v) { z.push_back((uint8_t)v), z.push_back((uint8_t)(v >> 8)); };
    auto p32 = [&](uint32_t v) { p16(v & 0xFFFF), p16(v >> 16); };
    p32(0x04034b50), p16(20), p16(0), p16(8), p16(0), p16(0x21), p32(0), p32(2), p32(0), p16((uint32_t)name.size()), p16(0);
    z.insert(z.end(), name.begin(), name.end());
    z.insert(z.end(), data.begin(), data.end());
    const uint32_t central = (uint32_t)z.size();
    p32(0x02014b50), p16(20), p16(20), p16(0), p16(8), p16(0), p16(0x21), p32(0), p32(2), p32(0);
    p16((uint32_t)name.size()), p16(0), p16(0), p16(0), p16(0), p32(0), p32(0);
    z.insert(z.end(), name.begin(), name.end());
    const uint32_t centralSize = (uint32_t)z.size() - central;
    p32(0x06054b50), p16(0), p16(0), p16(1), p16(1), p32(centralSize), p32(central), p16(0);
    return z;
}

std::vector<uint8_t> Package(const theme::Theme &t, std::vector<package::Item> more) {
    std::vector<package::Item> items = {{"theme.xml", L"", [&] {
                                             const std::string s = theme::Normalize(t);
                                             return std::vector<uint8_t>(s.begin(), s.end());
                                         }()}};
    for (package::Item &i : more) items.push_back(std::move(i));
    std::vector<uint8_t> out;
    package::WriteToMemory(items, &out, nullptr);
    return out;
}

std::vector<uint8_t> Bytes(const std::string &s) { return std::vector<uint8_t>(s.begin(), s.end()); }

}  // namespace

TEST(ImportPackageChecksAndStages) {
    const std::wstring scratch = ScratchDir();
    PlainTarget t(scratch + L"\\data");
    std::atomic<bool> cancel{false};
    const image::Picture p = Pixels(32, 18, 8);
    std::vector<uint8_t> png;
    image::EncodePng(p.width, p.height, p.bgra.data(), p.bgra.size(), &png, nullptr);
    theme::Theme th = PackageTheme(L"wallpaper.png", {{L"clock", L"clock"}, {L"big", L"components/big.xml"}});
    th.components[0].sets[L"position"] = L"bottom-left";
    const std::wstring file = scratch + L"\\seaside.altheme";
    WriteAll(file, Package(th, {{"wallpaper.png", L"", png}, {"components/big.xml", L"", Bytes(ComponentText("Big"))}}));
    const std::wstring dir = ImportDir(scratch);
    const staging::Result s = staging::Package(file, dir, cancel, nullptr);
    CHECK(s.ok && s.name == L"Seaside");
    store::PackageResult r;
    CHECK(store::CommitPackage(t, dir, &r) == commit::kOk);
    theme::Theme installed;
    CHECK(theme::Parse(Text(ReadAll(store::In(t, ThemeFilePath(r.themeId)))), theme::Form::Installed, &installed, nullptr));
    CHECK(installed.components[0].sets.at(L"position") == L"bottom-left" &&
          installed.components[1].ref == r.components[L"components/big.xml"]);
    CHECK(ReadAll(store::In(t, WallpaperImagePath(r.wallpaperId))) == Bmp(p));

    auto error = [&](const std::vector<uint8_t> &archive) {
        const std::wstring f = scratch + L"\\" + RandomHex(4) + L".altheme";
        WriteAll(f, archive);
        const staging::Result x = staging::Package(f, ImportDir(scratch), cancel, nullptr);
        CHECK(!x.ok);
        return x.error;
    };
    // A deflated zip says how to make a stored one.
    const std::wstring deflated = error(DeflatedZip());
    CHECK(deflated.find(L"7-Zip") != std::wstring::npos && deflated.find(L"存储") != std::wstring::npos &&
          deflated.find(L"tar") != std::wstring::npos);
    // The wallpaper file must be the one theme.xml names, and no component may be left over.
    CHECK(error(Package(th, {{"wallpaper.jpg", L"", png}, {"components/big.xml", L"", Bytes(ComponentText("Big"))}}))
              .find(L"wallpaper.png") != std::wstring::npos);
    CHECK(!error(Package(th, {{"components/big.xml", L"", Bytes(ComponentText("Big"))}})).empty());
    CHECK(!error(Package(th, {{"wallpaper.png", L"", png},
                              {"components/big.xml", L"", Bytes(ComponentText("Big"))},
                              {"components/spare.xml", L"", Bytes(ComponentText("Spare"))}}))
               .empty());
    CHECK(!error(Package(PackageTheme(L"default", {}), {{"wallpaper.png", L"", png}})).empty());
    // A newer format asks for a newer AnimeLogon.
    std::vector<package::Item> newer = {{"theme.xml", L"", Bytes("<theme format=\"5\" name=\"Later\"/>")}};
    std::vector<uint8_t> newerZip;
    package::WriteToMemory(newer, &newerZip, nullptr);
    CHECK(error(newerZip).find(L"新版") != std::wstring::npos);
    secure::RemoveTree(scratch);
}

// While the importer does not take scenes, an .alscene file and a theme package whose wallpaper
// is a scene are both turned away with a message naming scenes, and nothing is staged.
TEST(ImportTurnsAwayScenesWhileTheyAreNotTaken) {
    if constexpr (!staging::kTakesScenes) {
        const std::wstring scratch = ScratchDir();
        std::atomic<bool> cancel{false};
        std::vector<uint8_t> scene;
        CHECK(package::WriteToMemory(
            {{"scene.xml", L"", Bytes("<scene format=\"2\" name=\"Sky\"><assets><shader id=\"sky\" kind=\"layer\" file=\"sky.hlsl\"/></assets>"
                                      "<layer source=\"sky\" full=\"true\"/></scene>")},
             {"sky.hlsl", L"", Bytes("float4 main(float2 uv : TEXCOORD0) : SV_Target { return float4(uv, 1, 1); }")}},
            &scene, nullptr));
        const std::wstring alscene = scratch + L"\\sky.alscene";
        CHECK(WriteAll(alscene, scene));
        const std::wstring dir = ImportDir(scratch);
        const staging::Result s = staging::Scene(alscene, dir, cancel, nullptr);
        CHECK(!s.ok && s.error.find(L"场景") != std::wstring::npos && CountEntries(dir) == 0);

        const std::wstring altheme = scratch + L"\\sky.altheme";
        CHECK(WriteAll(altheme, Package(PackageTheme(L"wallpaper.alscene", {{L"clock", L"clock"}}),
                                        {{"wallpaper.alscene", L"", scene}})));
        const std::wstring dir2 = ImportDir(scratch);
        const staging::Result p = staging::Package(altheme, dir2, cancel, nullptr);
        CHECK(!p.ok && p.error.find(L"场景") != std::wstring::npos && CountEntries(dir2) == 0);
        secure::RemoveTree(scratch);
    }
}

// --- the exporter -------------------------------------------------------------------------------

TEST(ExportBakesOverridesAndIsDeterministic) {
    const std::wstring scratch = ScratchDir();
    PlainTarget t(scratch + L"\\data");
    const image::Picture p = Pixels(24, 16, 9);
    store::PackageResult r;
    CHECK(store::CommitPackage(t, StagePackage(scratch, p), &r) == commit::kOk);
    const ScratchStore disk(t);

    Settings s;
    ThemeOverrides &o = s.themeOverrides[r.themeId];
    o.fit = Scaling::Stretch;
    o.instances[L"clock"].values[L"color"] = L"#FFD27F";
    o.instances[L"clock"].values[L"p1.l1.t1.weight"] = L"600";
    o.instances[L"clock"].values[L"no-such-setting"] = L"1";  // the clock does not take it
    o.instances[L"small"].visible = false;
    o.material = L"liquid";
    std::vector<package::Item> items, again;
    std::wstring error;
    CHECK(exporter::Build(r.themeId, s, disk, scratch, &items, &error));
    CHECK(exporter::Build(r.themeId, s, disk, scratch, &again, &error));
    std::vector<uint8_t> one, two;
    CHECK(package::WriteToMemory(items, &one, nullptr) && package::WriteToMemory(again, &two, nullptr) && one == two);

    package::Reader reader;
    CHECK(reader.OpenBytes(one, nullptr));
    CHECK(reader.Wallpaper() && reader.Wallpaper()->name == "wallpaper.png" && reader.Entries().size() == 4);
    std::vector<uint8_t> bytes;
    theme::Theme th;
    CHECK(reader.Read(reader.Theme(), package::kMaxXmlBytes, &bytes, nullptr));
    CHECK(theme::Parse(Text(bytes), theme::Form::Package, &th, nullptr));
    CHECK(th.fit == Scaling::Stretch && th.wallpaper == L"wallpaper.png");
    // What its plates are made of is the theme's, said once, in the format that has it.
    CHECK(th.material == L"liquid" && Text(bytes).find("format=\"4\"") != std::string::npos && Text(bytes).find('@') == std::string::npos);
    const theme::Instance *clock = th.Find(L"clock");
    // 1.0's key for the time's weight goes out as the clock's own.
    CHECK(clock && clock->ref == L"clock" && clock->sets == (skin::Values{{L"color", L"#FFD27F"}, {L"time.weight", L"600"}}));
    const theme::Instance *small = th.Find(L"small");
    CHECK(small && !small->visible && small->ref == L"components/" + r.components[L"components/small.xml"] + L".xml");
    // The picture comes back to exactly its pixels.
    CHECK(reader.Read(*reader.Wallpaper(), package::kMaxPictureBytes, &bytes, nullptr));
    image::Picture back;
    CHECK(image::NormalizeBytes(bytes.data(), bytes.size(), &back, nullptr) == image::Status::Ok);
    CHECK(back.width == p.width && back.height == p.height && back.bgra == p.bgra);

    // Imported again, it is the same wallpaper and the same components under a new theme.
    const std::wstring file = scratch + L"\\exported.altheme";
    CHECK(WriteAll(file, one));
    std::atomic<bool> cancel{false};
    const std::wstring dir = ImportDir(scratch);
    CHECK(staging::Package(file, dir, cancel, nullptr).ok);
    store::PackageResult back2;
    CHECK(store::CommitPackage(t, dir, &back2) == commit::kOk);
    CHECK(back2.wallpaperReused && back2.wallpaperId == r.wallpaperId && back2.componentsReused.size() == 2);
    theme::Theme installed;
    CHECK(disk.LoadTheme(back2.themeId, &installed, nullptr) && installed.material == L"liquid");

    // The built-in theme on the built-in wallpaper packs no files.
    Settings plain;
    plain.themeOverrides[L"default"].wallpaper = L"default";
    CHECK(exporter::Build(L"default", plain, disk, scratch, &items, &error) && items.size() == 1 && items[0].name == "theme.xml");
    // As it comes it names the bundled wallpaper, which these stores do not have.
    CHECK(!exporter::Build(L"default", Settings{}, disk, scratch, &items, &error) && !error.empty());
    // A theme whose wallpaper is gone says so.
    s.themeOverrides[r.themeId].wallpaper = L"5555555555555555";
    CHECK(!exporter::Build(r.themeId, s, disk, scratch, &items, &error) && !error.empty());
    secure::RemoveTree(scratch);
}

TEST(PngEncodingIsStable) {
    const image::Picture p = Pixels(33, 17, 10);
    std::vector<uint8_t> a, b;
    CHECK(image::EncodePng(p.width, p.height, p.bgra.data(), p.bgra.size(), &a, nullptr));
    CHECK(image::EncodePng(p.width, p.height, p.bgra.data(), p.bgra.size(), &b, nullptr));
    CHECK(!a.empty() && a == b && a[1] == 'P' && a[2] == 'N' && a[3] == 'G');
    CHECK(!image::EncodePng(p.width, p.height, p.bgra.data(), p.bgra.size() - 4, &a, nullptr) && a.empty());
}

// --- settings -------------------------------------------------------------------------------------

TEST(SettingsAppWritesEveryGlobalKey) {
    // What a settings.ini from before themes reads as: its old keys gone, its other keys kept.
    std::vector<std::wstring> problems;
    Settings s = ParseSettings(L"video = 1111111111111111\r\nscaling = fit\r\nclock = false\r\n"
                               L"skin = 2222222222222222\r\nskin.default.color = #123456\r\n"
                               L"clock_hours = 24\r\naudio_volume = 35\r\n",
                               &problems);
    CHECK(problems.size() == 6);  // five old keys, and no theme
    const std::wstring first = SerializeSettings(s);
    CHECK(first.find(L"theme = default\r\n") != std::wstring::npos);
    CHECK(first.find(L"components = true\r\n") != std::wstring::npos &&
          first.find(L"component_displays = auto\r\n") != std::wstring::npos);
    for (const wchar_t *old : {L"\nvideo =", L"\nscaling =", L"\nskin =", L"\nskin.", L"\nclock =", L"\nclock_displays ="})
        CHECK(first.find(old) == std::wstring::npos);
    CHECK(first.find(L"clock_hours = 24\r\n") != std::wstring::npos && first.find(L"audio_volume = 35\r\n") != std::wstring::npos);

    s.theme = L"0123456789abcdef";
    s.components = false;
    s.componentDisplays = ComponentDisplays::All;
    s.monitorMode = MonitorMode::PerMonitor;
    s.screens[L"aaaaaaaaaaaaaaaa"] = L"fedcba9876543210";
    s.themeOverrides[L"0123456789abcdef"].fit = Scaling::Stretch;
    s.themeOverrides[L"0123456789abcdef"].instances[L"clock"].ref = L"3333333333333333";
    s.themeOverrides[L"0123456789abcdef"].instances[L"clock"].values[L"p1.offset-x"] = L"4.5";
    problems.clear();
    const Settings back = ParseSettings(SerializeSettings(s), &problems);
    CHECK(problems.empty());
    CHECK(back.theme == L"0123456789abcdef" && !back.components && back.componentDisplays == ComponentDisplays::All);
    CHECK(back.monitorMode == MonitorMode::PerMonitor && back.screens.at(L"aaaaaaaaaaaaaaaa") == L"fedcba9876543210");
    const ThemeOverrides &o = back.OverridesFor(L"0123456789abcdef");
    CHECK(o.fit && *o.fit == Scaling::Stretch && o.instances.at(L"clock").ref == std::wstring(L"3333333333333333") &&
          o.instances.at(L"clock").values.at(L"p1.offset-x") == L"4.5");
    CHECK(back.clock.hours == ClockHours::H24 && back.audio.volume == 35);
    CHECK(SerializeSettings(back) == SerializeSettings(s));
}

TEST(CommitSceneRechecksEveryAssetAndWritesXmlAfresh) {
    const auto root = ScratchDir(), dir = ImportDir(root);
    const auto wallpaper = dir + L"\\wallpaper";
    CHECK(paths::CreateDirectories(wallpaper+L"\\textures"));
    const std::string sceneXml = "<scene format=\"2\" name=\"still\"><assets><image id=\"city\" file=\"textures/city.tex\"/></assets>"
                                 "<layer source=\"city\" full=\"true\"/></scene>";
    CHECK(WriteAll(wallpaper+L"\\scene.xml",sceneXml));
    // A texture is checked by its header and length alone; its blocks are never decoded here.
    texture::Info ti; ti.format = texture::Format::Bc7; ti.width = ti.height = ti.usedWidth = ti.usedHeight = 4;
    ti.levels = 1; ti.premultiplied = true;
    std::vector<uint8_t> tex = texture::Header(ti);
    tex.resize(texture::Layout(ti).back().offset + texture::Layout(ti).back().bytes, 0x5A);
    CHECK(WriteAll(wallpaper+L"\\textures\\city.tex",tex));
    const std::vector<uint8_t> pixels(2*2*4,255);
    const auto bmp = bitmap::Build(2,2,pixels.data(),pixels.size());
    CHECK(WriteAll(wallpaper+L"\\still.bmp",bmp));
    WallpaperInfo info; info.kind = WallpaperKind::Scene; info.name = L"scene"; info.width = info.height = 2;
    CHECK(WriteAll(wallpaper+L"\\wallpaper.ini",ToUtf8(SerializeWallpaperInfo(info))));
    theme::Theme t; t.name = L"scene"; t.wallpaper = L"wallpaper.alscene";
    CHECK(WriteAll(dir+L"\\theme.xml",theme::Normalize(t)));
    scratch::PlainTarget target(root+L"\\store"); store::PackageResult r;
    CHECK(store::CommitPackage(target,dir,&r) == commit::kOk);
    const auto installed = store::In(target,WallpaperDir(r.wallpaperId));
    scenegraph::Document d; std::wstring why;
    CHECK(scenegraph::Parse(Text(ReadAll(installed+L"\\scene.xml")),scenegraph::Mode::Stored,&d,&why));
    CHECK(Text(ReadAll(installed+L"\\scene.xml")) == scenegraph::Write(d));
    CHECK(ReadAll(installed+L"\\still.bmp") == bmp && ReadAll(installed+L"\\textures\\city.tex") == tex);
    store::PackageResult reused;
    CHECK(store::CommitPackage(target,dir,&reused) == commit::kOk && reused.wallpaperReused && reused.wallpaperId == r.wallpaperId);
    CHECK(WriteAll(wallpaper+L"\\textures\\unexpected.tex",tex));
    CHECK(store::CommitPackage(target,dir) == commit::kFailed);
    DeleteFileW((wallpaper+L"\\textures\\unexpected.tex").c_str());
    // Names the stored form does not derive from the asset ids, and a texture whose length does not
    // match its header, are refused.
    CHECK(WriteAll(wallpaper+L"\\scene.xml","<scene format=\"2\" name=\"bad\"><assets><image id=\"city\" file=\"../evil.tex\"/></assets></scene>"));
    CHECK(store::CommitPackage(target,dir) == commit::kFailed);
    CHECK(WriteAll(wallpaper+L"\\scene.xml",sceneXml));
    std::vector<uint8_t> longer = tex; longer.push_back(0);
    CHECK(WriteAll(wallpaper+L"\\textures\\city.tex",longer));
    CHECK(store::CommitPackage(target,dir) == commit::kFailed);
    CHECK(WriteAll(wallpaper+L"\\textures\\city.tex",tex));
    CHECK(WriteAll(wallpaper+L"\\still.bmp",std::string("BMbad")));
    CHECK(store::CommitPackage(target,dir) == commit::kFailed);
    secure::RemoveTree(root);
}
// A scene's sounds go into the library as the importer staged them, as canonical WAV files under
// sounds\; anything else there, or a WAV of another shape, is refused.
TEST(CommitSceneTakesItsSounds) {
    const auto root = ScratchDir(), dir = ImportDir(root);
    const auto wallpaper = dir + L"\\wallpaper";
    CHECK(paths::CreateDirectories(wallpaper+L"\\sounds"));
    CHECK(WriteAll(wallpaper+L"\\scene.xml",std::string("<scene format=\"2\" name=\"hi\"><assets><sound id=\"hello\" file=\"sounds/hello.wav\"/>"
                                                         "</assets><greeting sounds=\"hello\" volume=\"0.5\"/><fill/></scene>")));
    std::vector<uint8_t> samples(48000 * 4, 0);
    const std::vector<uint8_t> wav = CanonicalWav(samples.data(), samples.size());
    CHECK(WriteAll(wallpaper+L"\\sounds\\hello.wav",wav));
    const std::vector<uint8_t> pixels(2*2*4,255);
    CHECK(WriteAll(wallpaper+L"\\still.bmp",bitmap::Build(2,2,pixels.data(),pixels.size())));
    WallpaperInfo info; info.kind = WallpaperKind::Scene; info.name = L"hi"; info.width = info.height = 2;
    CHECK(WriteAll(wallpaper+L"\\wallpaper.ini",ToUtf8(SerializeWallpaperInfo(info))));
    theme::Theme t; t.name = L"hi"; t.wallpaper = L"wallpaper.alscene";
    CHECK(WriteAll(dir+L"\\theme.xml",theme::Normalize(t)));
    scratch::PlainTarget target(root+L"\\store"); store::PackageResult r;
    CHECK(store::CommitPackage(target,dir,&r) == commit::kOk);
    CHECK(ReadAll(store::In(target,WallpaperDir(r.wallpaperId))+L"\\sounds\\hello.wav") == wav);
    // A sound of another rate, or a file the scene does not name, is not taken.
    std::vector<uint8_t> other = wav; other[24] = 0x44; other[25] = 0xAC; other[26] = 0; other[27] = 0;  // 44100 Hz
    CHECK(WriteAll(wallpaper+L"\\sounds\\hello.wav",other));
    CHECK(store::CommitPackage(target,dir) == commit::kFailed);
    CHECK(WriteAll(wallpaper+L"\\sounds\\hello.wav",wav));
    CHECK(WriteAll(wallpaper+L"\\sounds\\extra.wav",wav));
    CHECK(store::CommitPackage(target,dir) == commit::kFailed);
    secure::RemoveTree(root);
}

// A scene's rigs go into the library under rigs\ once they have been read whole on this side too, with the
// bones the scene names.
TEST(CommitSceneChecksItsRigs) {
    const auto root = ScratchDir(), dir = ImportDir(root);
    const auto wallpaper = dir + L"\\wallpaper";
    CHECK(paths::CreateDirectories(wallpaper+L"\\rigs") && paths::CreateDirectories(wallpaper+L"\\textures"));
    const auto scene = [](const std::string &bone) {
        return "<scene format=\"2\" name=\"bent\"><assets><image id=\"a\" file=\"textures/a.tex\"/><rig id=\"r\" file=\"rigs/r.rig\"/></assets>"
               "<layer source=\"a\" rig=\"r\"><bone id=\"" + bone + "\"><sway/></bone></layer></scene>";
    };
    texture::Info ti; ti.format = texture::Format::Bc7; ti.width = ti.height = ti.usedWidth = ti.usedHeight = 4;
    ti.levels = 1; ti.premultiplied = true;
    std::vector<uint8_t> tex = texture::Header(ti);
    tex.resize(texture::Layout(ti).back().offset + texture::Layout(ti).back().bytes, 0x5A);
    CHECK(WriteAll(wallpaper+L"\\textures\\a.tex",tex) && WriteAll(wallpaper+L"\\scene.xml",scene("hair")));
    rig::Rig r;
    r.mesh = {rig::kUnits,rig::kUnits,{{0,0},{9000,0},{0,9000}},{0,1,2}};
    r.bones = {{L"hair",-1,0,0,100,100}};
    r.bindings.resize(3);
    for (auto &b : r.bindings) b.weight[0] = rig::kWholeWeight;
    const std::vector<uint8_t> file = rig::Write(r);
    CHECK(!file.empty() && WriteAll(wallpaper+L"\\rigs\\r.rig",file));
    const std::vector<uint8_t> pixels(2*2*4,255);
    CHECK(WriteAll(wallpaper+L"\\still.bmp",bitmap::Build(2,2,pixels.data(),pixels.size())));
    WallpaperInfo info; info.kind = WallpaperKind::Scene; info.name = L"bent"; info.width = info.height = 2;
    CHECK(WriteAll(wallpaper+L"\\wallpaper.ini",ToUtf8(SerializeWallpaperInfo(info))));
    theme::Theme t; t.name = L"bent"; t.wallpaper = L"wallpaper.alscene";
    CHECK(WriteAll(dir+L"\\theme.xml",theme::Normalize(t)));
    scratch::PlainTarget target(root+L"\\store"); store::PackageResult result;
    CHECK(store::CommitPackage(target,dir,&result) == commit::kOk);
    CHECK(ReadAll(store::In(target,WallpaperDir(result.wallpaperId))+L"\\rigs\\r.rig") == file);
    // A bone the rig does not have; a rig cut short, changed, missing; a file nobody names.
    CHECK(WriteAll(wallpaper+L"\\scene.xml",scene("tail")) && store::CommitPackage(target,dir) == commit::kFailed);
    CHECK(WriteAll(wallpaper+L"\\scene.xml",scene("hair")));
    CHECK(WriteAll(wallpaper+L"\\rigs\\r.rig",std::vector<uint8_t>(file.begin(),file.end()-1)) && store::CommitPackage(target,dir) == commit::kFailed);
    std::vector<uint8_t> other = file; other.back() = 0xFF;
    CHECK(WriteAll(wallpaper+L"\\rigs\\r.rig",other) && store::CommitPackage(target,dir) == commit::kFailed);
    DeleteFileW((wallpaper+L"\\rigs\\r.rig").c_str());
    CHECK(store::CommitPackage(target,dir) == commit::kFailed);
    CHECK(WriteAll(wallpaper+L"\\rigs\\r.rig",file) && WriteAll(wallpaper+L"\\rigs\\more.rig",file) && store::CommitPackage(target,dir) == commit::kFailed);
    secure::RemoveTree(root);
}

// A sound the user picks goes into the library's files\ under the SHA-256 of its bytes, once however
// often it comes; files settings.ini no longer names are removed later, but not young ones, and not
// at all when settings.ini has a line that could not be read.
TEST(CommitFileKeepsASoundOnceAndTidiesUnnamedOnes) {
    const auto root = ScratchDir(), dir = ImportDir(root);
    scratch::PlainTarget target(root + L"\\store");
    std::vector<uint8_t> samples(48000 * 4, 7);
    const std::vector<uint8_t> wav = CanonicalWav(samples.data(), samples.size());
    files::File f;
    f.name = L"hello.mp3";
    f.seconds = 99;  // worked out again from the sound
    CHECK(WriteAll(dir + L"\\sound.wav", wav) && WriteAll(dir + L"\\file.ini", files::Serialize(f)));
    std::wstring id;
    CHECK(store::CommitFile(target, dir, L"audio", &id) == commit::kOk);
    CHECK(id == Sha256Of(wav.data(), wav.size()) && files::IsFileId(id));
    const std::wstring kept = store::In(target, files::SoundPath(id));
    CHECK(ReadAll(kept) == wav);
    files::File back;
    CHECK(files::Parse(Text(ReadAll(store::In(target, files::InfoPath(id)))), &back) && back.name == L"hello.mp3" &&
          std::abs(back.seconds - 1.0) < 1e-6);
    // The same sound again is the same file.
    CHECK(store::CommitFile(target, dir, L"audio", &id) == commit::kOk && id == Sha256Of(wav.data(), wav.size()));
    // Only canonical WAV, a sound only as "audio", only exactly the two files.
    CHECK(store::CommitFile(target, dir, L"font") == commit::kFailed && store::CommitFile(target, dir, L"image") == commit::kFailed &&
          store::CommitFile(target, dir, L"picture") == commit::kFailed && store::CommitFile(target, dir, L"movie") == commit::kBadArgs);
    CHECK(WriteAll(dir + L"\\extra.txt", std::string("x")));
    CHECK(store::CommitFile(target, dir, L"audio") == commit::kFailed);
    DeleteFileW((dir + L"\\extra.txt").c_str());
    std::vector<uint8_t> odd = wav;
    odd[22] = 1;  // mono
    CHECK(WriteAll(dir + L"\\sound.wav", odd) && store::CommitFile(target, dir, L"audio") == commit::kFailed);
    // An old file nothing names goes; one a theme's greeting names stays.
    auto age = [&](const std::wstring &path) {
        HANDLE h = CreateFileW(path.c_str(), FILE_WRITE_ATTRIBUTES, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        FILETIME old{};
        old.dwHighDateTime = 0x01D00000;  // years ago
        SetFileTime(h, nullptr, nullptr, &old);
        CloseHandle(h);
    };
    age(kept);
    age(store::In(target, files::InfoPath(id)));
    CHECK(WriteAll(root + L"\\store\\settings.ini", std::string("theme = default\r\ntheme.0123456789abcdef.greeting-sounds = ") +
                                                        ToUtf8(id) + "\r\n"));
    store::RemoveUnnamedFiles(target);
    CHECK(Exists(kept));
    // A line it cannot read: nothing is removed.
    CHECK(WriteAll(root + L"\\store\\settings.ini", std::string("theme = default\r\ntheme.0123456789abcdef.greeting-sounds = ../x\r\n")));
    store::RemoveUnnamedFiles(target);
    CHECK(Exists(kept));
    CHECK(WriteAll(root + L"\\store\\settings.ini", std::string("theme = default\r\n")));
    store::RemoveUnnamedFiles(target);
    CHECK(!Exists(kept) && !Exists(store::In(target, files::InfoPath(id))));
    secure::RemoveTree(root);
}

// A font file the user picks goes into the library's files\ byte for byte under the SHA-256 of its
// bytes, once however often it comes, with its format and family worked out by the elevated side
// whatever file.ini says; a file that is no font DirectWrite reads is refused; and a font a
// component's value names is kept when files nothing names are removed.
TEST(CommitFileKeepsAFontUntilItIsRemoved) {
    wchar_t windows[MAX_PATH]{};
    GetWindowsDirectoryW(windows, MAX_PATH);
    const std::vector<uint8_t> arial = ReadAll(std::wstring(windows) + L"\\Fonts\\arial.ttf");
    CHECK(!arial.empty());
    if (arial.empty()) return;
    const auto root = ScratchDir(), dir = ImportDir(root);
    scratch::PlainTarget target(root + L"\\store");
    files::File f;
    f.kind = files::Kind::Font;
    f.name = L"arial.ttf";
    f.family = L"Something else";  // worked out again from the bytes
    f.format = L"otf";
    CHECK(WriteAll(dir + L"\\font.bin", arial) && WriteAll(dir + L"\\file.ini", files::Serialize(f)));
    std::wstring id;
    CHECK(store::CommitFile(target, dir, L"font", &id) == commit::kOk);
    CHECK(id == Sha256Of(arial.data(), arial.size()));
    const std::wstring kept = store::In(target, files::FontPath(id, L"ttf")), info = store::In(target, files::InfoPath(id));
    CHECK(ReadAll(kept) == arial);
    files::File back;
    CHECK(files::Parse(Text(ReadAll(info)), &back) && back.kind == files::Kind::Font && back.name == L"arial.ttf" &&
          back.family == L"Arial" && back.format == L"ttf");
    // The same font again is the same file.
    CHECK(store::CommitFile(target, dir, L"font", &id) == commit::kOk && id == Sha256Of(arial.data(), arial.size()));
    // Text, a collection's signature over nothing a font is, a sound's file.ini, a font staged as a
    // sound, and anything beside the two files are refused.
    CHECK(WriteAll(dir + L"\\font.bin", std::string("hello, world")) && store::CommitFile(target, dir, L"font") == commit::kFailed);
    std::vector<uint8_t> broken(4096, 0);
    std::memcpy(broken.data(), "ttcf", 4);
    CHECK(WriteAll(dir + L"\\font.bin", broken) && store::CommitFile(target, dir, L"font") == commit::kFailed);
    files::File sound;
    sound.name = L"hello.wav";
    sound.seconds = 1;
    CHECK(WriteAll(dir + L"\\font.bin", arial) && WriteAll(dir + L"\\file.ini", files::Serialize(sound)) &&
          store::CommitFile(target, dir, L"font") == commit::kFailed);
    CHECK(WriteAll(dir + L"\\file.ini", files::Serialize(f)) && store::CommitFile(target, dir, L"audio") == commit::kFailed);
    CHECK(WriteAll(dir + L"\\extra.txt", std::string("x")) && store::CommitFile(target, dir, L"font") == commit::kFailed);
    DeleteFileW((dir + L"\\extra.txt").c_str());
    // An old font stays whether a theme names it or not, until it is removed by its id.
    auto age = [&](const std::wstring &path) {
        HANDLE h = CreateFileW(path.c_str(), FILE_WRITE_ATTRIBUTES, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        FILETIME old{};
        old.dwHighDateTime = 0x01D00000;  // years ago
        SetFileTime(h, nullptr, nullptr, &old);
        CloseHandle(h);
    };
    age(kept);
    age(info);
    CHECK(WriteAll(root + L"\\store\\settings.ini",
                   std::string("theme = default\r\ntheme.0123456789abcdef.clock.font = ") + ToUtf8(id) + "\r\n"));
    store::RemoveUnnamedFiles(target);
    CHECK(Exists(kept) && Exists(info));
    CHECK(WriteAll(root + L"\\store\\settings.ini", std::string("theme = default\r\n")));
    store::RemoveUnnamedFiles(target);
    CHECK(Exists(kept) && Exists(info));
    CHECK(store::RemoveFile(target, id) == commit::kOk && !Exists(kept) && !Exists(info));
    CHECK(store::RemoveFile(target, id) == commit::kOk);
    CHECK(store::RemoveFile(target, L"..\\settings") == commit::kBadArgs);
    secure::RemoveTree(root);
}

// A settings window started with --sandbox keeps to a copy of the data: its paths are the
// sandbox's, its files count as trusted, its store commands run there without elevation, and
// switching AnimeLogon on or off is refused rather than done to the machine.
TEST(SandboxKeepsTheWindowToItsOwnCopy) {
    const std::wstring scratch = ScratchDir(), box = scratch + L"\\box";
    paths::UseSandbox(box + L"\\");
    CHECK(paths::DataDir() == box + L"\\ProgramData\\AnimeLogon");
    CHECK(paths::UserDataDir() == box + L"\\LocalAppData\\AnimeLogon");
    const std::wstring theme = paths::DataDir() + L"\\themes\\0123456789abcdef";
    CHECK(paths::CreateDirectories(theme));
    CHECK(WriteAll(theme + L"\\theme.xml", "<theme/>", 8));
    std::wstring why;
    CHECK(secure::IsTrustedDirectory(theme, &why));
    CHECK(secure::IsTrusted(theme + L"\\theme.xml", &why));
    CHECK(!secure::IsTrusted(theme + L"\\missing.xml", &why));
    CHECK(commit::RunElevated(nullptr, L"--switch-off") == commit::kFailed);
    CHECK(commit::RunElevated(nullptr, L"--remove-theme 0123456789abcdef") == commit::kOk);
    CHECK(GetFileAttributesW(theme.c_str()) == INVALID_FILE_ATTRIBUTES);
    paths::UseSandbox(L"");
    CHECK(paths::DataDir() != box + L"\\ProgramData\\AnimeLogon");
    secure::RemoveTree(scratch);
}

// Locking the Feed page is an administrator's: the elevated helper writes the lock beside
// settings.ini and takes it away again, each as often as asked. A sandbox's window does it to its own
// copy.
TEST(TheElevatedHelperLocksAndUnlocksTheFeedPage) {
    const std::wstring scratch = ScratchDir(), box = scratch + L"\\box";
    paths::UseSandbox(box + L"\\");
    CHECK(paths::CreateDirectories(paths::DataDir()));
    std::vector<commit::Command> commands;
    CHECK(commit::Parse({L"--lock-feed", L"--unlock-feed"}, &commands) == commit::kOk && commands.size() == 2);
    CHECK(commit::Parse({L"--lock-feed", L"now"}, &commands) == commit::kBadArgs);
    CHECK(paths::FeedLockPath() == box + L"\\ProgramData\\AnimeLogon\\feed.lock");
    CHECK(commit::RunElevated(nullptr, L"--lock-feed") == commit::kOk);
    CHECK(GetFileAttributesW(paths::FeedLockPath().c_str()) != INVALID_FILE_ATTRIBUTES);
    CHECK(commit::RunElevated(nullptr, L"--lock-feed") == commit::kOk);
    CHECK(commit::RunElevated(nullptr, L"--unlock-feed") == commit::kOk);
    CHECK(GetFileAttributesW(paths::FeedLockPath().c_str()) == INVALID_FILE_ATTRIBUTES);
    CHECK(commit::RunElevated(nullptr, L"--unlock-feed") == commit::kOk);
    paths::UseSandbox(L"");
    secure::RemoveTree(scratch);
}

// Another try for a wallpaper the logon screen stopped: the elevated helper takes its line out of
// scene-health.ini and leaves the others; asked again, or with no file, there is nothing to do.
TEST(TheElevatedHelperLetsTheLogonScreenTryAWallpaperAgain) {
    const std::wstring scratch = ScratchDir(), box = scratch + L"\\box";
    const std::wstring a = L"7f00000000000001", b = L"7f00000000000002";
    paths::UseSandbox(box + L"\\");
    CHECK(paths::CreateDirectories(paths::DataDir()));
    std::vector<commit::Command> commands;
    CHECK(commit::Parse({L"--retry-wallpaper", a}, &commands) == commit::kOk && commands.size() == 1);
    CHECK(commit::Parse({L"--retry-wallpaper", L"default"}, &commands) == commit::kBadArgs);
    CHECK(commit::Parse({L"--retry-wallpaper"}, &commands) == commit::kBadArgs);
    CHECK(commit::RunElevated(nullptr, L"--retry-wallpaper " + a) == commit::kOk);
    std::map<std::wstring, wallhealth::Entry> entries;
    entries[a] = {3, false, L"2026-12-03T09:30:00", L"the page showed nothing within fifteen seconds"};
    entries[b] = {1, true, L"2026-12-03T09:31:00", L"web.exe reached its memory limit"};
    const std::string text = wallhealth::Serialize(entries);
    CHECK(WriteAll(wallhealth::Path(), text));
    CHECK(commit::RunElevated(nullptr, L"--retry-wallpaper " + a) == commit::kOk);
    const auto left = wallhealth::Read();
    CHECK(left.size() == 1 && left.count(b) && left.at(b).failures == 1 && left.at(b).why == L"web.exe reached its memory limit");
    CHECK(commit::RunElevated(nullptr, L"--retry-wallpaper " + a) == commit::kOk && wallhealth::Read().size() == 1);
    paths::UseSandbox(L"");
    secure::RemoveTree(scratch);
}

// The same for a plugin, whose count is plugin-health.ini and is shown from plugin-runs.ini: both forget
// the one asked for, and nothing of another's.
TEST(TheElevatedHelperLetsTheLogonScreenTryAPluginAgain) {
    const std::wstring scratch = ScratchDir(), box = scratch + L"\\box";
    const std::wstring a = L"7f00000000000001", b = L"7f00000000000002";
    paths::UseSandbox(box + L"\\");
    CHECK(paths::CreateDirectories(paths::DataDir()));
    const auto gone = [] { return GetFileAttributesW(plugin::HealthPath().c_str()) == INVALID_FILE_ATTRIBUTES; };
    std::map<std::wstring, plugin::Run> runs;
    runs[a] = {L"2.1.0", L"2026-12-06T21:00:23", L"stalled", 3, L"no new frame for 2 s"};
    runs[b] = {L"1.0", L"2026-12-05T10:00:00", L"handover", 2, L"the engine did not take the screen over within 1500 ms"};
    CHECK(WriteAll(plugin::HealthPath(), plugin::SerializeHealth({a, L"2.1.0", 3})));
    CHECK(WriteAll(plugin::RunsPath(), ToUtf8(plugin::SerializeRuns(runs))));
    // Asked for the other one, the count stays.
    CHECK(commit::RunElevated(nullptr, L"--retry-wallpaper " + b) == commit::kOk);
    CHECK(!gone() && plugin::ReadRuns().at(a).failures == 3 && plugin::ReadRuns().at(b).failures == 0);
    CHECK(commit::RunElevated(nullptr, L"--retry-wallpaper " + a) == commit::kOk);
    const auto left = plugin::ReadRuns();
    CHECK(gone() && left.size() == 2 && left.at(a).failures == 0);
    // How it last ended is still told.
    CHECK(left.at(a).how == L"stalled" && left.at(a).when == L"2026-12-06T21:00:23" && left.at(a).what == L"no new frame for 2 s");
    CHECK(commit::RunElevated(nullptr, L"--retry-wallpaper " + a) == commit::kOk && gone());
    paths::UseSandbox(L"");
    secure::RemoveTree(scratch);
}

// --- the elevated helper that stays for its window ------------------------------------------------

namespace {

// A pipe made as the window's end is (commit::wire::Listen), but open to this process: the tests
// cannot count on running elevated, as Listen asks of whoever opens the other end.
HANDLE TestWindowEnd(const std::wstring &token) {
    return CreateNamedPipeW(commit::wire::PipeName(token).c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE | FILE_FLAG_OVERLAPPED,
                            PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1,
                            commit::wire::kMaxLineBytes, commit::wire::kMaxLineBytes, 0, nullptr);
}

struct Answering {
    HANDLE pipe;
    std::function<int(const std::wstring &)> run;
};

// A helper's thread: answers until the window closes its end.
DWORD WINAPI AnswerUntilClosed(void *p) {
    auto *a = static_cast<Answering *>(p);
    commit::wire::Answer(a->pipe, a->run);
    return 0;
}

// Waits for an overlapped transfer on `pipe`: the bytes it moved, or -1.
long Finish(HANDLE pipe, OVERLAPPED *ov) {
    DWORD n = 0;
    return GetOverlappedResult(pipe, ov, &n, TRUE) ? (long)n : -1;
}

}  // namespace

// The pipe a window makes for its helper has a name nobody else can take while it lasts, and only
// SYSTEM or an elevated administrator may open its other end: the person's other programs, running
// as the window does, cannot pose as the helper. Nor, though the window's account owns the pipe, may
// they rewrite who can: an entry for OWNER RIGHTS that grants nothing takes the owner's implied
// rights to read and change the list away.
TEST(TheWindowsPipeOpensOnlyToAnElevatedHelper) {
    using namespace commit::wire;
    const std::wstring token = RandomHex(16);
    CHECK(IsToken(token));
    CHECK(!IsToken(token.substr(1)) && !IsToken(token + L"0") && !IsToken(L"ABCDEF" + token.substr(6)));
    CHECK(PipeName(token) == L"\\\\.\\pipe\\AnimeLogon.Elevated." + token);
    // Nothing but a token names a pipe, so a pipe on another machine never can.
    CHECK(Listen(L"..\\x") == INVALID_HANDLE_VALUE && Dial(L"\\\\server\\pipe\\x") == INVALID_HANDLE_VALUE);
    HANDLE pipe = Listen(token);
    CHECK(pipe != INVALID_HANDLE_VALUE);
    CHECK(Listen(token) == INVALID_HANDLE_VALUE);
    std::vector<uint8_t> sd(4096);
    DWORD needed = 0;
    PACL dacl = nullptr;
    BOOL present = FALSE, defaulted = FALSE;
    CHECK(GetKernelObjectSecurity(pipe, DACL_SECURITY_INFORMATION, sd.data(), (DWORD)sd.size(), &needed) &&
          GetSecurityDescriptorDacl(sd.data(), &present, &dacl, &defaulted) && present);
    bool system = false, admins = false, owner = false, other = false;
    for (DWORD i = 0; dacl && i < dacl->AceCount; ++i) {
        ACE_HEADER *ace = nullptr;
        if (!GetAce(dacl, i, (void **)&ace)) continue;
        if (ace->AceType != ACCESS_ALLOWED_ACE_TYPE) {
            other = true;
            continue;
        }
        const ACCESS_MASK mask = ((ACCESS_ALLOWED_ACE *)ace)->Mask;
        PSID sid = &((ACCESS_ALLOWED_ACE *)ace)->SidStart;
        if (IsWellKnownSid(sid, WinLocalSystemSid)) system = true;
        else if (IsWellKnownSid(sid, WinBuiltinAdministratorsSid)) admins = true;
        else if (IsWellKnownSid(sid, WinCreatorOwnerRightsSid) && mask == 0) owner = true;
        else other = true;
    }
    CHECK(dacl && system && admins && owner && !other);
    if (!machine::IsElevated()) {
        CHECK(Dial(token) == INVALID_HANDLE_VALUE && GetLastError() == ERROR_ACCESS_DENIED);
    } else {
        // Run elevated (a CI runner): it opens, and its other end is this process.
        HANDLE end = Dial(token);
        ULONG server = 0;
        CHECK(end != INVALID_HANDLE_VALUE && GetNamedPipeServerProcessId(end, &server) && server == GetCurrentProcessId());
        if (end != INVALID_HANDLE_VALUE) CloseHandle(end);
    }
    CloseHandle(pipe);
}

// The command lines a window sends are run one after another and each answered with what it came
// to, as the one-time helper's exit code would have said. The window may learn who its helper is
// but never act as it. The helper leaves when the window closes its end.
TEST(TheHelperRunsEachCommandLineItsWindowSends) {
    using namespace commit::wire;
    const std::wstring scratch = ScratchDir();
    PlainTarget t(scratch + L"\\data");
    const std::wstring first = store::In(t, ThemeDir(L"0123456789abcdef")), second = store::In(t, ThemeDir(L"fedcba9876543210"));
    for (const std::wstring &dir : {first, second}) CHECK(paths::CreateDirectories(dir) && WriteAll(dir + L"\\theme.xml", "<theme/>", 8));
    const std::wstring token = RandomHex(16);
    HANDLE window = TestWindowEnd(token), helperEnd = Dial(token);
    CHECK(window != INVALID_HANDLE_VALUE && helperEnd != INVALID_HANDLE_VALUE);
    OVERLAPPED ov{};
    ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    {
        const char hello = 1;
        DWORD n = 0;
        char got = 0;
        CHECK(WriteFile(helperEnd, &hello, 1, &n, nullptr));
        ReadFile(window, &got, 1, nullptr, &ov);
        CHECK(Finish(window, &ov) == 1);
        CHECK(ImpersonateNamedPipeClient(window));
        HANDLE identity = nullptr;
        SECURITY_IMPERSONATION_LEVEL level = SecurityImpersonation;
        DWORD size = 0;
        CHECK(OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &identity) &&
              GetTokenInformation(identity, TokenImpersonationLevel, &level, sizeof(level), &size));
        CHECK(level == SecurityIdentification);
        if (identity) CloseHandle(identity);
        RevertToSelf();
    }
    std::vector<std::wstring> lines;
    Answering a{helperEnd, [&](const std::wstring &line) {
                    lines.push_back(line);
                    return commit::RunLine(line, t, commit::AccountsOf(GetCurrentProcess()));
                }};
    HANDLE helper = CreateThread(nullptr, 0, AnswerUntilClosed, &a, 0, nullptr);
    int code = -1;
    CHECK(Ask(window, helper, L"--remove-theme 0123456789abcdef", &code) && code == commit::kOk);
    CHECK(!Exists(first) && Exists(second));
    CHECK(Ask(window, helper, L"--remove-theme fedcba9876543210 --switch-of", &code) && code == commit::kBadArgs);
    CHECK(Ask(window, helper, L"", &code) && code == commit::kBadArgs);
    CHECK(lines.size() == 3 && lines[0] == L"--remove-theme 0123456789abcdef" && Exists(second));
    // Longer than a command line may be: not sent, and refused by the helper if it were.
    CHECK(Ask(window, helper, std::wstring(kMaxLineBytes, L'x'), &code) && code == commit::kBadArgs && lines.size() == 3);
    {
        const std::vector<char> huge(kMaxLineBytes + 10, 'x');
        ResetEvent(ov.hEvent);
        WriteFile(window, huge.data(), (DWORD)huge.size(), nullptr, &ov);
        CHECK(Finish(window, &ov) == (long)huge.size());
        int32_t answer = -1;
        ResetEvent(ov.hEvent);
        ReadFile(window, &answer, sizeof(answer), nullptr, &ov);
        CHECK(Finish(window, &ov) == (long)sizeof(answer) && answer == commit::kBadArgs && lines.size() == 3);
    }
    CHECK(Ask(window, helper, L"--remove-theme fedcba9876543210", &code) && code == commit::kOk && !Exists(second));
    CloseHandle(window);
    CHECK(WaitForSingleObject(helper, 5000) == WAIT_OBJECT_0);
    CloseHandle(helper);
    CloseHandle(helperEnd);
    CloseHandle(ov.hEvent);
    secure::RemoveTree(scratch);
}

// A helper that goes, while the window waits for its answer or before it is asked, leaves the
// window with no answer rather than one it made up.
TEST(TheWindowNoticesItsHelperHasGone) {
    using namespace commit::wire;
    const std::wstring token = RandomHex(16);
    HANDLE window = TestWindowEnd(token), helperEnd = Dial(token);
    CHECK(window != INVALID_HANDLE_VALUE && helperEnd != INVALID_HANDLE_VALUE);
    HANDLE gone = CreateEventW(nullptr, TRUE, TRUE, nullptr);
    int code = -1;
    CHECK(!Ask(window, gone, L"--switch-off", &code) && code == -1);
    CloseHandle(helperEnd);
    CHECK(!Ask(window, nullptr, L"--switch-off", &code) && code == -1);
    CloseHandle(gone);
    CloseHandle(window);
}

// The helper lasts as long as its window's process, not as long as the window's end of the pipe:
// another program of the window's account that took a copy of that end, and keeps it open after the
// window has ended, finds the helper gone, and nothing it writes is run.
TEST(TheHelperLeavesWhenItsWindowEnds) {
    using namespace commit::wire;
    const std::wstring scratch = ScratchDir();
    PlainTarget t(scratch + L"\\data");
    const std::wstring first = store::In(t, ThemeDir(L"0123456789abcdef")), second = store::In(t, ThemeDir(L"fedcba9876543210"));
    for (const std::wstring &dir : {first, second}) CHECK(paths::CreateDirectories(dir) && WriteAll(dir + L"\\theme.xml", "<theme/>", 8));
    // A process stands for the window: one of the system's own, held suspended until it is ended here.
    wchar_t system[MAX_PATH];
    CHECK(GetSystemDirectoryW(system, ARRAYSIZE(system)));
    std::wstring line = L"\"" + std::wstring(system) + L"\\cmd.exe\" /c exit";
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION standIn{};
    CHECK(CreateProcessW(nullptr, line.data(), nullptr, nullptr, FALSE, CREATE_SUSPENDED | CREATE_NO_WINDOW, nullptr, system, &si, &standIn));
    const std::wstring token = RandomHex(16);
    HANDLE window = TestWindowEnd(token), helperEnd = Dial(token);
    CHECK(window != INVALID_HANDLE_VALUE && helperEnd != INVALID_HANDLE_VALUE);
    struct Serving {
        HANDLE pipe, window;
        PlainTarget *t;
    } serving{helperEnd, standIn.hProcess, &t};
    HANDLE helper = CreateThread(
        nullptr, 0,
        [](void *p) -> DWORD {
            auto *s = static_cast<Serving *>(p);
            commit::wire::Answer(
                s->pipe, [s](const std::wstring &line) { return commit::ServeLine(line, *s->t, commit::AccountsOf(GetCurrentProcess())); }, 0,
                s->window);
            return 0;
        },
        &serving, 0, nullptr);
    int code = -1;
    CHECK(Ask(window, helper, L"--remove-theme 0123456789abcdef", &code) && code == commit::kOk && !Exists(first));
    // Still waiting for the next line, with the pipe open at both ends: the window's process ends.
    CHECK(WaitForSingleObject(helper, 200) == WAIT_TIMEOUT);
    CHECK(TerminateProcess(standIn.hProcess, 0) && WaitForSingleObject(standIn.hProcess, 5000) == WAIT_OBJECT_0);
    CHECK(WaitForSingleObject(helper, 5000) == WAIT_OBJECT_0);
    code = -1;
    CHECK(!Ask(window, helper, L"--remove-theme fedcba9876543210", &code) && code == -1 && Exists(second));
    CloseHandle(helper);
    CloseHandle(helperEnd);
    CloseHandle(window);
    CloseHandle(standIn.hThread);
    CloseHandle(standIn.hProcess);
    secure::RemoveTree(scratch);
}

// The helper stays only for a window of its own account. A standard user's window whose helper runs
// as the administrator who typed a password gets one command line out of it, as the one-time child
// would have run; an account that cannot be read is nobody's.
TEST(TheHelperStaysOnlyForAWindowOfItsOwnAccount) {
    const std::wstring admin = L"S-1-5-21-1111111111-2222222222-3333333333-500";
    const std::wstring person = L"S-1-5-21-1111111111-2222222222-3333333333-1001";
    CHECK(commit::StaysFor(admin, admin) && commit::StaysFor(person, person));
    CHECK(!commit::StaysFor(admin, person) && !commit::StaysFor(person, admin));
    CHECK(!commit::StaysFor(admin, L"") && !commit::StaysFor(L"", person) && !commit::StaysFor(L"", L""));
    CHECK(!commit::StaysFor(L"S-1-5-18", person));
    // What the helper reads of itself and of a process it may look at.
    const std::wstring me = secure::ProcessUser(GetCurrentProcess());
    CHECK(me.rfind(L"S-1-5-", 0) == 0);
    HANDLE self = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, GetCurrentProcessId());
    CHECK(self && secure::ProcessUser(self) == me && commit::StaysFor(me, secure::ProcessUser(self)));
    if (self) CloseHandle(self);
    CHECK(secure::ProcessUser(nullptr).empty());
}

// A plugin's program runs as SYSTEM on the logon screen, so its installing never rides on the
// helper that stays: the window gives it a prompt of its own, and the helper refuses it from the
// pipe, the whole command line, whoever wrote it there. Everything else still goes to the helper,
// until a helper has said it runs as another account.
TEST(APluginIsNeverInstalledThroughTheHelperThatStays) {
    using commit::Route;
    const std::wstring scratch = ScratchDir(), dir = ImportDir(scratch);
    const std::wstring plugin = L"--commit-plugin " + commit::Quote(dir);
    CHECK(commit::InstallsPlugin(plugin));
    CHECK(commit::InstallsPlugin(plugin + L" --commit-theme 0123456789abcdef " + commit::Quote(dir)));
    CHECK(commit::InstallsPlugin(L"--remove-theme 0123456789abcdef " + plugin));
    CHECK(commit::InstallsPlugin(L"--commit-plugin"));  // would not even parse: still one
    CHECK(!commit::InstallsPlugin(L"--commit-theme 0123456789abcdef " + commit::Quote(dir)));
    CHECK(!commit::InstallsPlugin(L"--remove-wallpaper 0123456789abcdef") && !commit::InstallsPlugin(L"--switch-off"));
    CHECK(!commit::InstallsPlugin(L"--commit-file " + commit::Quote(dir) + L" picture"));
    CHECK(commit::RouteFor(plugin, false) == Route::OneTime && commit::RouteFor(plugin, true) == Route::OneTime);
    CHECK(commit::RouteFor(L"--remove-wallpaper 0123456789abcdef", false) == Route::Helper);
    CHECK(commit::RouteFor(L"--remove-wallpaper 0123456789abcdef", true) == Route::OneTime);
    CHECK(commit::RouteFor(L"--switch-on", false) == Route::Helper && commit::RouteFor(L"--switch-on", true) == Route::OneTime);

    PlainTarget t(scratch + L"\\data");
    const std::wstring theme = store::In(t, ThemeDir(L"0123456789abcdef"));
    CHECK(paths::CreateDirectories(theme) && WriteAll(theme + L"\\theme.xml", "<theme/>", 8));
    // Every command is checked first: refused, the theme before it is not removed either.
    const std::vector<std::wstring> me = commit::AccountsOf(GetCurrentProcess());
    CHECK(commit::ServeLine(L"--remove-theme 0123456789abcdef " + plugin, t, me) == commit::kBadArgs && Exists(theme));
    CHECK(commit::ServeLine(plugin, t, me) == commit::kBadArgs);
    CHECK(commit::ServeLine(L"--remove-theme 0123456789abcdef", t, me) == commit::kOk && !Exists(theme));
    CHECK(commit::ServeLine(L"--remove-theme", t, me) == commit::kBadArgs);
    secure::RemoveTree(scratch);
}

// The helper speaks first: it stays, or it answers one command line and leaves. A helper that goes
// without a word, or says something else, has not come on.
TEST(TheHelperSaysWhetherItStays) {
    using namespace commit::wire;
    const std::wstring scratch = ScratchDir();
    PlainTarget t(scratch + L"\\data");
    const std::wstring first = store::In(t, ThemeDir(L"0123456789abcdef")), second = store::In(t, ThemeDir(L"fedcba9876543210"));
    for (const std::wstring &dir : {first, second}) CHECK(paths::CreateDirectories(dir) && WriteAll(dir + L"\\theme.xml", "<theme/>", 8));
    {
        // Another account's window: one command line, then the helper's end closes.
        const std::wstring token = RandomHex(16);
        HANDLE window = TestWindowEnd(token), helperEnd = Dial(token);
        CHECK(window != INVALID_HANDLE_VALUE && helperEnd != INVALID_HANDLE_VALUE);
        CHECK(Greet(helperEnd, false));
        bool stays = true;
        CHECK(AwaitGreeting(window, nullptr, 5000, &stays) && !stays);
        struct Once {
            HANDLE pipe;
            PlainTarget *t;
        } once{helperEnd, &t};
        HANDLE helper = CreateThread(
            nullptr, 0,
            [](void *p) -> DWORD {
                auto *o = static_cast<Once *>(p);
                commit::wire::Answer(o->pipe, [o](const std::wstring &line) {
                    return commit::ServeLine(line, *o->t, commit::AccountsOf(GetCurrentProcess()));
                }, 1);
                CloseHandle(o->pipe);  // the helper leaves
                return 0;
            },
            &once, 0, nullptr);
        int code = -1;
        CHECK(Ask(window, helper, L"--remove-theme 0123456789abcdef", &code) && code == commit::kOk && !Exists(first));
        CHECK(WaitForSingleObject(helper, 5000) == WAIT_OBJECT_0);
        code = -1;
        CHECK(!Ask(window, helper, L"--remove-theme fedcba9876543210", &code) && code == -1 && Exists(second));
        CloseHandle(helper);
        CloseHandle(window);
    }
    {
        // Its own account's window: it stays.
        const std::wstring token = RandomHex(16);
        HANDLE window = TestWindowEnd(token), helperEnd = Dial(token);
        CHECK(Greet(helperEnd, true));
        bool stays = false;
        CHECK(AwaitGreeting(window, nullptr, 5000, &stays) && stays);
        // Four bytes that are not a greeting (an exit code, say) are not taken for one.
        const int32_t zero = commit::kOk;
        DWORD n = 0;
        CHECK(WriteFile(helperEnd, &zero, sizeof(zero), &n, nullptr));
        CHECK(!AwaitGreeting(window, nullptr, 5000, &stays));
        // Nothing comes, and the helper has gone: no greeting, at once.
        HANDLE gone = CreateEventW(nullptr, TRUE, TRUE, nullptr);
        const ULONGLONG t0 = GetTickCount64();
        CHECK(!AwaitGreeting(window, gone, 5000, &stays) && GetTickCount64() - t0 < 3000);
        CloseHandle(gone);
        CloseHandle(helperEnd);
        CHECK(!AwaitGreeting(window, nullptr, 5000, &stays));
        CloseHandle(window);
    }
    secure::RemoveTree(scratch);
}

// Where the profile or AppData was moved with mklink /J, %LOCALAPPDATA% leads through a junction.
// The elevated side refuses staged files reached through one, so a new import directory is named
// by the path it really has, and what is staged there is taken.
TEST(ImportDirIsNamedByItsRealPath) {
    const std::wstring scratch = ScratchDir(), real = scratch + L"\\real", moved = scratch + L"\\moved";
    CHECK(CreateDirectoryW(real.c_str(), nullptr) && MakeJunction(moved, real));
    paths::UseSandbox(moved + L"\\");
    const std::wstring dir = staging::NewImportDir();
    const std::wstring through = moved + L"\\LocalAppData\\AnimeLogon\\import\\" + RandomHex(6);
    paths::UseSandbox(L"");
    CHECK(!dir.empty() && dir.find(L"\\moved\\") == std::wstring::npos && dir.find(L"\\real\\") != std::wstring::npos);
    CHECK(store::IsImportDir(dir));

    const image::Picture p = Pixels(16, 12, 3);
    std::vector<uint8_t> png;
    CHECK(image::EncodePng(p.width, p.height, p.bgra.data(), p.bgra.size(), &png, nullptr));
    const std::wstring source = scratch + L"\\Harbour.png";
    WriteAll(source, png);
    std::atomic<bool> cancel{false};
    PlainTarget t(scratch + L"\\data");
    CHECK(staging::Media(source, dir, cancel, nullptr).ok);
    CHECK(store::CommitPackage(t, dir) == commit::kOk);
    // What NewImportDir returned before: the same place, named through the junction.
    CHECK(paths::CreateDirectories(through));
    CHECK(staging::Media(source, through, cancel, nullptr).ok);
    CHECK(store::CommitPackage(t, through) != commit::kOk);
    RemoveDirectoryW(moved.c_str());
    secure::RemoveTree(scratch);
}

TEST(ImportFormat2Component) {
    const std::wstring scratch = ScratchDir();
    PlainTarget t(scratch + L"\\data");
    const std::string alcText =
        "<meta format=\"2\" name=\"Sky\" author=\"someone\"/>\n"
        "<div><p><img src=\"assets/sun.svg\"/><img src=\"assets/sub/dot.png\"/><span>{Time.text}</span></p></div>\n";
    const std::string svg =
        "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 10 10\"><circle cx=\"5\" cy=\"5\" r=\"4\" fill=\"#FFD54A\"/></svg>";
    std::vector<uint8_t> dot((size_t)8 * 8 * 4, 255);
    std::vector<uint8_t> png;
    std::wstring why;
    CHECK(image::EncodePng(8, 8, dot.data(), dot.size(), &png, &why));

    // A folder: its component.alc stands for it; files that are not assets or modules stay behind.
    const std::wstring src = scratch + L"\\src";
    paths::CreateDirectories(src + L"\\assets\\sub");
    paths::CreateDirectories(src + L"\\lib");
    WriteAll(src + L"\\component.alc", alcText);
    WriteAll(src + L"\\assets\\sun.svg", svg);
    WriteAll(src + L"\\assets\\sub\\dot.png", png.data(), png.size());
    WriteAll(src + L"\\assets\\notes.txt", std::string("not an image"));
    WriteAll(src + L"\\lib\\util.lua", std::string("return {}"));
    WriteAll(src + L"\\readme.md", std::string("# Sky"));
    const std::wstring staged = ImportDir(scratch);
    const staging::Result r = staging::Component(src + L"\\component.alc", staged);
    CHECK(r.ok && r.name == L"Sky");
    CHECK(Exists(staged + L"\\component.alc") && Exists(staged + L"\\assets\\sun.svg") && Exists(staged + L"\\lib\\util.lua"));
    CHECK(!Exists(staged + L"\\assets\\notes.txt") && !Exists(staged + L"\\readme.md"));
    const std::vector<uint8_t> sunBmp = ReadAll(staged + L"\\images\\sun.svg.bmp");
    int w = 0, h = 0;
    CHECK(bitmap::ReadSize(sunBmp.data(), sunBmp.size(), sunBmp.size(), &w, &h) && w == 512 && h == 512);
    CHECK(Exists(staged + L"\\images\\sub\\dot.png.bmp"));

    // The elevated helper reads it all again and writes the entry, component.alc last.
    CHECK(store::CommitComponent(t, kIdA, staged) == commit::kOk);
    const std::wstring installed = store::In(t, ComponentDir(kIdA));
    CHECK(Text(ReadAll(installed + L"\\component.alc")) == alcText);
    CHECK(ReadAll(installed + L"\\images\\sun.svg.bmp") == sunBmp);
    CHECK(Exists(installed + L"\\images\\sub\\dot.png.bmp") && Exists(installed + L"\\assets\\sub\\dot.png") &&
          Exists(installed + L"\\lib\\util.lua"));

    // Anything else in the staged folder, or a picture where a canonical bitmap belongs, is refused.
    const std::wstring extra = ImportDir(scratch);
    CHECK(staging::Component(src + L"\\component.alc", extra).ok);
    WriteAll(extra + L"\\assets\\run.exe", std::string("MZ"));
    CHECK(store::CommitComponent(t, kIdB, extra) == commit::kFailed && !Exists(store::In(t, ComponentDir(kIdB))));
    const std::wstring fake = ImportDir(scratch);
    CHECK(staging::Component(src + L"\\component.alc", fake).ok);
    DeleteFileW((fake + L"\\images\\sun.svg.bmp").c_str());
    WriteAll(fake + L"\\images\\sun.svg.bmp", png.data(), png.size());
    CHECK(store::CommitComponent(t, kIdB, fake) == commit::kFailed);
    const std::wstring broken = ImportDir(scratch);
    WriteAll(broken + L"\\component.alc", std::string("<meta format=\"2\" name=\"x\"/><div><span>{nosuch}</span></div>"));
    CHECK(store::CommitComponent(t, kIdB, broken) == commit::kFailed);

    // An .alcomp: the same files, packed.
    std::vector<package::Item> items = {{"component.alc", L"", std::vector<uint8_t>(alcText.begin(), alcText.end())},
                                        {"assets/sun.svg", L"", std::vector<uint8_t>(svg.begin(), svg.end())},
                                        {"assets/sub/dot.png", L"", png}};
    std::vector<uint8_t> zip;
    // Without the manifest.json packing writes, it is not imported.
    CHECK(package::WriteToMemory(items, &zip, &why));
    const std::wstring bare = scratch + L"\\bare.alcomp";
    WriteAll(bare, zip.data(), zip.size());
    const staging::Result unlisted = staging::Component(bare, ImportDir(scratch));
    CHECK(!unlisted.ok && unlisted.error == i18n::Tr("component.error.no_manifest") && unlisted.error.find(L"manifest.json") != std::wstring::npos);
    // A refusal is said in the interface language; what the reader found in the markup follows on a
    // line of its own, as the developer tools print it, for the component's author.
    const std::wstring wrong = scratch + L"\\wrong";
    paths::CreateDirectories(wrong);
    WriteAll(wrong + L"\\component.alc", std::string("<meta format=\"2\" name=\"x\"/>\n<nosuchelement>\n"));
    const staging::Result newer = staging::Component(wrong + L"\\component.alc", ImportDir(scratch));
    WriteAll(wrong + L"\\component.alc", std::string("<meta format=\"2\" name=\"x\"/>\n<div align=\"nosuchvalue\">a</div>\n"));
    const staging::Result misread = staging::Component(wrong + L"\\component.alc", ImportDir(scratch));
    const std::wstring said = i18n::Tr("component.error.markup") + L"\n";
    CHECK(!misread.ok && misread.error.compare(0, said.size(), said) == 0 && misread.error.find(L"align") != std::wstring::npos);
    // What this version does not know may come with a later one: the sentence says so, the detail after it.
    const std::wstring later = i18n::Tr("component.error.newer") + L"\n";
    CHECK(!newer.ok && newer.error.compare(0, later.size(), later) == 0 && newer.error.find(L"nosuchelement") != std::wstring::npos);
    const std::wstring old = wrong + L"\\old.xml";
    WriteAll(old, std::string("<component format=\"1\" name=\"x\"><panel><line><text value=\"a\" sparkle=\"1\"/></line></panel></component>"));
    const staging::Result first = staging::Component(old, ImportDir(scratch));
    CHECK(!first.ok && first.error.compare(0, later.size(), later) == 0);
    items.push_back(ManifestFor(alcText));
    CHECK(package::WriteToMemory(items, &zip, &why));
    package::Reader reader;
    CHECK(reader.OpenBytes(zip, &why));
    const std::wstring packed = scratch + L"\\sky.alcomp";
    WriteAll(packed, zip.data(), zip.size());
    const std::wstring fromZip = ImportDir(scratch);
    CHECK(staging::Component(packed, fromZip).ok && Exists(fromZip + L"\\images\\sub\\dot.png.bmp"));
    // The manifest stays behind: what is installed is what it describes.
    CHECK(!Exists(fromZip + L"\\manifest.json"));
    // A theme package's names are not a component archive's, nor the other way round.
    items.push_back({"theme.xml", L"", Bytes("<theme format=\"1\" name=\"x\"/>")});
    CHECK(!package::WriteToMemory(items, &zip, &why));
    secure::RemoveTree(scratch);
}

TEST(AnUpdatedComponentKeepsItsData) {
    const std::wstring scratch = ScratchDir();
    PlainTarget t(scratch + L"\\data");
    const std::wstring src = scratch + L"\\src";
    paths::CreateDirectories(src);
    auto version = [&](const char *name) {
        WriteAll(src + L"\\component.alc", std::string("<meta format=\"2\" name=\"") + name + "\"/>\n<div><span>1</span></div>\n");
        const std::wstring dir = ImportDir(scratch);
        CHECK(staging::Component(src + L"\\component.alc", dir).ok);
        return dir;
    };
    const std::wstring installed = store::In(t, ComponentDir(kIdA));
    auto says = [&](const char *name) { return Text(ReadAll(installed + L"\\component.alc")).find(name) != std::string::npos; };
    auto whole = [&] {
        for (const wchar_t *name : {L"store.data", L"private.data", L"secret.data", L"keep.data", L"pictures\\00000000000000aa.bmp"})
            if (Text(ReadAll(installed + L"\\" + name)) != ToUtf8(name)) return false;
        return !Exists(installed + L".new") && !Exists(installed + L".old");
    };
    // Only what is installed is updated.
    CHECK(store::UpdateComponent(t, kIdA, version("One")) == commit::kFailed && !Exists(installed));
    CHECK(store::UpdateComponent(t, L"clock", version("One")) == commit::kBadArgs);
    CHECK(store::CommitComponent(t, kIdA, version("One")) == commit::kOk);
    // Without data there is nothing to carry.
    CHECK(store::UpdateComponent(t, kIdA, version("Two")) == commit::kOk && says("Two") && !Exists(installed + L"\\store.data"));
    CreateDirectoryW((installed + L"\\pictures").c_str(), nullptr);
    for (const wchar_t *name : {L"store.data", L"private.data", L"secret.data", L"keep.data", L"pictures\\00000000000000aa.bmp"})
        WriteAll(installed + L"\\" + name, ToUtf8(name));
    WriteAll(installed + L"\\stale.txt", std::string("x"));
    CHECK(store::UpdateComponent(t, kIdA, version("Three")) == commit::kOk && says("Three") && whole());
    CHECK(!Exists(installed + L"\\stale.txt"));  // the rest is the old version's
    // One that cannot be written leaves what was there.
    t.FailWritesOf(L"component.alc");
    CHECK(store::UpdateComponent(t, kIdA, version("Four")) == commit::kFailed && says("Three") && whole());
    t.FailWritesOf(nullptr);
    // Nor does one whose installed version is in use for longer than it waits.
    {
        const HANDLE held = CreateFileW((installed + L"\\component.alc").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        CHECK(held != INVALID_HANDLE_VALUE);
        CHECK(store::UpdateComponent(t, kIdA, version("Four")) == commit::kFailed);
        CloseHandle(held);
        CHECK(says("Three") && whole());
    }
    // Cut short with the old version's files moved out: its data never left, and another update repairs it.
    CHECK(CreateDirectoryW((installed + L".old").c_str(), nullptr) && MoveFileW((installed + L"\\component.alc").c_str(), (installed + L".old\\component.alc").c_str()));
    CHECK(store::UpdateComponent(t, kIdA, version("Five")) == commit::kOk && says("Five") && whole());
    // The data's files are never opened, moved or written: only the service may.
    {
        std::vector<HANDLE> held;
        for (const wchar_t *name : {L"store.data", L"private.data", L"secret.data", L"keep.data"})
            held.push_back(CreateFileW((installed + L"\\" + name).c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr));
        CHECK(std::none_of(held.begin(), held.end(), [](HANDLE h) { return h == INVALID_HANDLE_VALUE; }));
        CHECK(store::UpdateComponent(t, kIdA, version("Held")) == commit::kOk && says("Held"));
        for (HANDLE h : held) CloseHandle(h);
        CHECK(whole());
    }
    // As the window asks for it.
    std::vector<commit::Command> commands;
    CHECK(commit::Parse({L"--update-component", kIdA, version("Six")}, &commands) == commit::kOk && commands.size() == 1);
    CHECK(commit::Execute(commands[0], t) == commit::kOk && says("Six") && whole());
    secure::RemoveTree(scratch);
}

TEST(ImportFormat2ComponentCarriesTheFilesItImports) {
    const std::wstring scratch = ScratchDir();
    PlainTarget t(scratch + L"\\data");
    const std::string alcText = "<meta format=\"2\" name=\"Split\" author=\"someone\"/>\n<import file=\"feed.alc\"/>\n"
                                "<div><p><span>{Feed.city}</span></p></div>\n";
    const std::string feedText = "<feed><text id=\"city\" label=\"City\"/></feed>\n";
    const std::string stray = "<store><number id=\"n\"/></store>";
    const std::wstring src = scratch + L"\\src";
    paths::CreateDirectories(src);
    WriteAll(src + L"\\component.alc", alcText);
    WriteAll(src + L"\\feed.alc", feedText);
    const std::wstring staged = ImportDir(scratch);
    const staging::Result r = staging::Component(src + L"\\component.alc", staged);
    CHECK(r.ok && r.name == L"Split" && Exists(staged + L"\\feed.alc"));
    // The elevated helper reads the file it imports with it, and installs both.
    CHECK(store::CommitComponent(t, kIdA, staged) == commit::kOk);
    const std::wstring installed = store::In(t, ComponentDir(kIdA));
    CHECK(Text(ReadAll(installed + L"\\feed.alc")) == feedText);
    // What an export packs and copies are told apart by: the file it imports among them.
    std::vector<std::wstring> names;
    CHECK(Format2Files(installed, &names) && names == std::vector<std::wstring>{L"feed.alc"});
    // A .alc file beside it that it does not import is refused, by the import and by the elevated helper.
    WriteAll(src + L"\\stray.alc", stray);
    CHECK(!staging::Component(src + L"\\component.alc", ImportDir(scratch)).ok);
    DeleteFileW((src + L"\\stray.alc").c_str());
    const std::wstring extra = ImportDir(scratch);
    CHECK(staging::Component(src + L"\\component.alc", extra).ok);
    WriteAll(extra + L"\\stray.alc", stray);
    CHECK(store::CommitComponent(t, kIdB, extra) == commit::kFailed && !Exists(store::In(t, ComponentDir(kIdB))));
    // Without the file it imports, it is not installed.
    const std::wstring missing = ImportDir(scratch);
    CHECK(staging::Component(src + L"\\component.alc", missing).ok);
    DeleteFileW((missing + L"\\feed.alc").c_str());
    CHECK(store::CommitComponent(t, kIdB, missing) == commit::kFailed);
    // Packed, the same.
    const std::vector<package::Item> items = {{"component.alc", L"", Bytes(alcText)}, {"feed.alc", L"", Bytes(feedText)},
                                              ManifestFor(alcText, {{L"feed.alc", feedText}})};
    std::vector<uint8_t> zip;
    std::wstring why;
    CHECK(package::WriteToMemory(items, &zip, &why));
    const std::wstring packed = scratch + L"\\split.alcomp";
    WriteAll(packed, zip.data(), zip.size());
    const std::wstring fromZip = ImportDir(scratch);
    CHECK(staging::Component(packed, fromZip).ok && Exists(fromZip + L"\\feed.alc"));
    secure::RemoveTree(scratch);
}

namespace {

// A WAV of a tone: `rate` samples a second, `channels` of them, 16-bit, `seconds` long.
std::vector<uint8_t> Tone(uint32_t rate, uint16_t channels, double seconds) {
    const uint32_t frames = (uint32_t)(rate * seconds), bytes = frames * channels * 2;
    std::vector<uint8_t> w(44 + bytes, 0);
    auto put32 = [&](size_t at, uint32_t v) { for (int i = 0; i < 4; ++i) w[at + i] = (uint8_t)(v >> (8 * i)); };
    auto put16 = [&](size_t at, uint16_t v) { w[at] = (uint8_t)v, w[at + 1] = (uint8_t)(v >> 8); };
    memcpy(w.data(), "RIFF", 4), put32(4, 36 + bytes), memcpy(w.data() + 8, "WAVEfmt ", 8), put32(16, 16), put16(20, 1);
    put16(22, channels), put32(24, rate), put32(28, rate * channels * 2), put16(32, (uint16_t)(channels * 2)), put16(34, 16);
    memcpy(w.data() + 36, "data", 4), put32(40, bytes);
    for (uint32_t f = 0; f < frames; ++f)
        for (uint16_t c = 0; c < channels; ++c)
            put16(44 + ((size_t)f * channels + c) * 2, (uint16_t)(int16_t)(8000 * std::sin(f * 2 * 3.14159265 * 440 / rate)));
    return w;
}

}  // namespace

TEST(ImportFormat2Sound) {
    const std::wstring scratch = ScratchDir();
    PlainTarget t(scratch + L"\\data");
    const std::wstring src = scratch + L"\\src";
    paths::CreateDirectories(src + L"\\assets\\bells");
    WriteAll(src + L"\\component.alc",
             std::string("<meta format=\"2\" name=\"Chime\"/>\n<div><p><button on:click={Screen.wake()} sound=\"assets/click.wav\">"
                         "<span>a</span></button></p>{#if Time.minute == 0}<sound src=\"assets/bells/hour.wav\"/>{/if}</div>\n"));
    const std::vector<uint8_t> click = Tone(44100, 1, 0.1), hour = Tone(48000, 2, 1.0);
    WriteAll(src + L"\\assets\\click.wav", click.data(), click.size());
    WriteAll(src + L"\\assets\\bells\\hour.wav", hour.data(), hour.size());
    // Each sound is decoded whole as it is imported, to what the logon screen plays.
    const std::wstring staged = ImportDir(scratch);
    CHECK(staging::Component(src + L"\\component.alc", staged).ok);
    const std::vector<uint8_t> decoded = ReadAll(staged + L"\\sounds\\click.wav.wav");
    CHECK(IsCanonicalWav(decoded.data(), decoded.size(), decoded.size()));
    CHECK(decoded.size() > 44 + 48000 * 4 / 20 && decoded.size() < 44 + 48000 * 4 / 5);  // about a tenth of a second
    CHECK(Exists(staged + L"\\sounds\\bells\\hour.wav.wav") && Exists(staged + L"\\assets\\click.wav"));
    // The elevated helper reads it all again.
    CHECK(store::CommitComponent(t, kIdA, staged) == commit::kOk);
    const std::wstring installed = store::In(t, ComponentDir(kIdA));
    CHECK(ReadAll(installed + L"\\sounds\\click.wav.wav") == decoded && Exists(installed + L"\\assets\\bells\\hour.wav"));
    CHECK(alc::SoundFile(installed, L"assets/bells/hour.wav") == installed + L"\\sounds\\bells\\hour.wav.wav");
    // Where a decoded sound belongs, anything but one is refused; so is a file of no sound of its own.
    const std::wstring fake = ImportDir(scratch);
    CHECK(staging::Component(src + L"\\component.alc", fake).ok);
    DeleteFileW((fake + L"\\sounds\\click.wav.wav").c_str());
    WriteAll(fake + L"\\sounds\\click.wav.wav", click.data(), click.size());  // 44.1 kHz mono
    CHECK(store::CommitComponent(t, kIdB, fake) == commit::kFailed && !Exists(store::In(t, ComponentDir(kIdB))));
    const std::wstring stray = ImportDir(scratch);
    CHECK(staging::Component(src + L"\\component.alc", stray).ok);
    WriteAll(stray + L"\\sounds\\other.wav", hour.data(), hour.size());
    CHECK(store::CommitComponent(t, kIdB, stray) == commit::kFailed);
    // A sound longer than ten seconds, or one Windows cannot decode, is not imported.
    const std::vector<uint8_t> tooLong = Tone(8000, 1, 11.0);
    WriteAll(src + L"\\assets\\click.wav", tooLong.data(), tooLong.size());
    staging::Result r = staging::Component(src + L"\\component.alc", ImportDir(scratch));
    CHECK(!r.ok && r.error == i18n::Tr("component.error.sound_long", {{L"name", L"assets/click.wav"}, {L"seconds", L"10"}}));
    WriteAll(src + L"\\assets\\click.wav", std::string("not a sound at all"));
    r = staging::Component(src + L"\\component.alc", ImportDir(scratch));
    CHECK(!r.ok && r.error == i18n::Tr("component.error.sound", {{L"name", L"assets/click.wav"}}));
    secure::RemoveTree(scratch);
}

TEST(ImportFormat2AnimatedImage) {
    const std::wstring scratch = ScratchDir();
    PlainTarget t(scratch + L"\\data");
    // Four by four pixels: red for a tenth of a second, then blue for a fifth.
    const std::vector<uint8_t> gif = {
        0x47, 0x49, 0x46, 0x38, 0x39, 0x61, 0x04, 0x00, 0x04, 0x00, 0x91, 0x00, 0x00, 0xFF, 0x00, 0x00, 0x00, 0x00, 0xFF, 0x00,
        0xFF, 0x00, 0x00, 0x00, 0x00, 0x21, 0xFF, 0x0B, 0x4E, 0x45, 0x54, 0x53, 0x43, 0x41, 0x50, 0x45, 0x32, 0x2E, 0x30, 0x03,
        0x01, 0x00, 0x00, 0x00, 0x21, 0xF9, 0x04, 0x04, 0x0A, 0x00, 0x00, 0x00, 0x2C, 0x00, 0x00, 0x00, 0x00, 0x04, 0x00, 0x04,
        0x00, 0x00, 0x02, 0x0A, 0x04, 0x08, 0x10, 0x20, 0x40, 0x80, 0x00, 0x01, 0x02, 0x05, 0x00, 0x21, 0xF9, 0x04, 0x04, 0x14,
        0x00, 0x00, 0x00, 0x2C, 0x00, 0x00, 0x00, 0x00, 0x04, 0x00, 0x04, 0x00, 0x00, 0x02, 0x0A, 0x4C, 0x98, 0x30, 0x61, 0xC2,
        0x84, 0x09, 0x13, 0x26, 0x05, 0x00, 0x3B};
    const std::wstring src = scratch + L"\\src";
    paths::CreateDirectories(src + L"\\assets");
    WriteAll(src + L"\\component.alc", std::string("<meta format=\"2\" name=\"Blink\"/>\n<div><img src=\"assets/blink.gif\"/></div>\n"));
    WriteAll(src + L"\\assets\\blink.gif", gif.data(), gif.size());
    // The import writes its first frame where a still image's goes, the second beside it, and how
    // long each shows.
    const std::wstring staged = ImportDir(scratch);
    CHECK(staging::Component(src + L"\\component.alc", staged).ok);
    CHECK(Exists(staged + L"\\images\\blink.gif.bmp") && Exists(staged + L"\\images\\blink.gif.1.bmp"));
    CHECK(Text(ReadAll(staged + L"\\images\\blink.gif.frames")) == "100\n200\n");
    CHECK(store::CommitComponent(t, kIdA, staged) == commit::kOk);
    const std::wstring installed = store::In(t, ComponentDir(kIdA));
    CHECK(Exists(installed + L"\\images\\blink.gif.1.bmp") && Text(ReadAll(installed + L"\\images\\blink.gif.frames")) == "100\n200\n");
    // Delays that do not read, or a frame that is not a canonical bitmap, are refused.
    const std::wstring bad = ImportDir(scratch);
    CHECK(staging::Component(src + L"\\component.alc", bad).ok);
    DeleteFileW((bad + L"\\images\\blink.gif.frames").c_str());
    WriteAll(bad + L"\\images\\blink.gif.frames", std::string("100\nsoon\n"));
    CHECK(store::CommitComponent(t, kIdB, bad) == commit::kFailed);
    const std::wstring fake = ImportDir(scratch);
    CHECK(staging::Component(src + L"\\component.alc", fake).ok);
    WriteAll(fake + L"\\images\\blink.gif.2.bmp", gif.data(), gif.size());
    CHECK(store::CommitComponent(t, kIdB, fake) == commit::kFailed && !Exists(store::In(t, ComponentDir(kIdB))));
    secure::RemoveTree(scratch);
}

TEST(ThemePackageCarriesFormat2Component) {
    const std::wstring scratch = ScratchDir();
    PlainTarget t(scratch + L"\\data");
    const std::string alcText =
        "<meta format=\"2\" name=\"Sky\" author=\"someone\"/>\n"
        "<settings><text id=\"words\" label=\"Words\" default=\"hi\" max=\"20\"/></settings>\n"
        "<div><p><img src=\"assets/sun.svg\"/><img src=\"assets/sub/dot.png\"/><span>{Settings.words}</span></p></div>\n";
    const std::string svg =
        "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 10 10\"><circle cx=\"5\" cy=\"5\" r=\"4\" fill=\"#FFD54A\"/></svg>";
    std::vector<uint8_t> dot((size_t)8 * 8 * 4, 200);
    std::vector<uint8_t> png;
    std::wstring why;
    CHECK(image::EncodePng(8, 8, dot.data(), dot.size(), &png, &why));
    const std::wstring src = scratch + L"\\src";
    paths::CreateDirectories(src + L"\\assets\\sub");
    paths::CreateDirectories(src + L"\\lib");
    WriteAll(src + L"\\component.alc", alcText);
    WriteAll(src + L"\\assets\\sun.svg", svg);
    WriteAll(src + L"\\assets\\sub\\dot.png", png.data(), png.size());
    WriteAll(src + L"\\lib\\util.lua", std::string("return {}"));
    const std::wstring staged = ImportDir(scratch);
    CHECK(staging::Component(src + L"\\component.alc", staged).ok);
    CHECK(store::CommitComponent(t, kIdA, staged) == commit::kOk);
    const std::wstring installed = store::In(t, ComponentDir(kIdA));

    // The built-in theme with the component placed and one of its settings given.
    const ScratchStore disk(t);
    Settings s;
    ThemeOverrides &o = s.themeOverrides[L"default"];
    o.wallpaper = L"default";
    o.instances[L"sky"].ref = std::wstring(kIdA);
    o.instances[L"sky"].values[L"words"] = L"hello";
    std::vector<package::Item> items;
    std::wstring error;
    CHECK(exporter::Build(L"default", s, disk, scratch, &items, &error));
    const std::string packedName = "components/" + ToUtf8(kIdA) + ".alcomp";
    CHECK(items.size() == 2 && items[0].name == "theme.xml" && items[1].name == packedName);
    std::vector<uint8_t> zip;
    CHECK(package::WriteToMemory(items, &zip, &why));

    // Inside: the theme names the component by its archive, which holds component.alc, the assets,
    // the module and the manifest packing writes, and not the bitmaps decoded from the assets.
    package::Reader reader;
    CHECK(reader.OpenBytes(zip, &why));
    std::vector<uint8_t> bytes;
    theme::Theme th;
    CHECK(reader.Read(reader.Theme(), package::kMaxXmlBytes, &bytes, &why) && theme::Parse(Text(bytes), theme::Form::Package, &th, &why));
    CHECK(Text(bytes).find("format=\"2\"") != std::string::npos);
    const theme::Instance *sky = th.Find(L"sky");
    CHECK(sky && sky->ref == FromUtf8(packedName) && sky->sets.at(L"words") == L"hello");
    package::Reader inner;
    CHECK(reader.Read(*reader.Find(packedName), package::kMaxPackedComponentBytes, &bytes, &why) && inner.OpenBytes(bytes, &why));
    std::vector<std::string> names;
    for (const package::Entry &e : inner.Entries()) names.push_back(e.name);
    std::sort(names.begin(), names.end());
    CHECK((names == std::vector<std::string>{"assets/sub/dot.png", "assets/sun.svg", "component.alc", "lib/util.lua", "manifest.json"}));
    // The manifest says what the component says, as packing it would.
    std::vector<uint8_t> innerAlc, innerManifest;
    CHECK(inner.Read(*inner.Find("component.alc"), alc::kMaxBytes, &innerAlc, &why) &&
          inner.Read(*inner.Find("manifest.json"), manifest::kMaxBytes, &innerManifest, &why));
    alc::Component parsedSky;
    CHECK(alc::Parse(Text(innerAlc), &parsedSky, &why));
    CHECK(alc::CheckManifest(parsedSky, Text(innerAlc), Text(innerManifest), &why));
    CHECK(Text(innerManifest) == alc::PackageManifest(parsedSky, alcText));

    // Imported here again, the component installed already is used again.
    const std::wstring file = scratch + L"\\sky.altheme";
    CHECK(WriteAll(file, zip));
    std::atomic<bool> cancel{false};
    const std::wstring dir = ImportDir(scratch);
    CHECK(staging::Package(file, dir, cancel, nullptr).ok);
    const std::wstring stagedSky = dir + L"\\components\\" + kIdA;
    CHECK(Exists(stagedSky + L"\\component.alc") && Exists(stagedSky + L"\\images\\sun.svg.bmp"));
    CHECK(!Format2KeyOf(stagedSky).empty() && Format2KeyOf(stagedSky) == Format2KeyOf(installed));
    store::PackageResult r;
    CHECK(store::CommitPackage(t, dir, &r) == commit::kOk);
    CHECK(r.componentsReused == std::vector<std::wstring>{kIdA} && r.components[FromUtf8(packedName)] == kIdA);
    CHECK(CountEntries(store::In(t, ComponentsDir())) == 1);

    // On another machine it is installed afresh, the same files and bitmaps as here.
    PlainTarget other(scratch + L"\\other");
    const std::wstring dir2 = ImportDir(scratch);
    CHECK(staging::Package(file, dir2, cancel, nullptr).ok);
    store::PackageResult r2;
    CHECK(store::CommitPackage(other, dir2, &r2) == commit::kOk && r2.componentsReused.empty());
    const std::wstring id2 = r2.components[FromUtf8(packedName)];
    const std::wstring there = store::In(other, ComponentDir(id2));
    CHECK(IsComponentId(id2) && Text(ReadAll(there + L"\\component.alc")) == alcText);
    CHECK(ReadAll(there + L"\\images\\sun.svg.bmp") == ReadAll(installed + L"\\images\\sun.svg.bmp"));
    CHECK(Exists(there + L"\\lib\\util.lua") && Exists(there + L"\\images\\sub\\dot.png.bmp"));
    theme::Theme placed;
    CHECK(theme::Parse(Text(ReadAll(store::In(other, ThemeFilePath(r2.themeId)))), theme::Form::Installed, &placed, &why));
    CHECK(placed.Find(L"sky") && placed.Find(L"sky")->ref == id2);

    // A staged component folder with anything more in it is refused, and nothing is written.
    const std::wstring dir3 = ImportDir(scratch);
    CHECK(staging::Package(file, dir3, cancel, nullptr).ok);
    WriteAll(dir3 + L"\\components\\" + kIdA + L"\\assets\\run.exe", std::string("MZ"));
    PlainTarget third(scratch + L"\\third");
    CHECK(store::CommitPackage(third, dir3, nullptr) == commit::kFailed);
    CHECK(CountEntries(store::In(third, ComponentsDir())) == 0);
    secure::RemoveTree(scratch);
}
