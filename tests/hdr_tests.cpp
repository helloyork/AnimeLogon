// HDR video wallpapers end to end, short of a display: wallpaper.ini's keys and theme.xml's format for them, the
// packets of someone's AV1 or VP9 file laid out as an hdr.mp4 (config/src/hdrstage.h, demuxed by video.exe in its
// sandbox), the elevated helper taking such a wallpaper and what this machine made beside it or refusing it, the
// lock screen's plan giving way to the still, and, where the graphics card decodes the clips, their frames drawn
// by the presenter for an SDR display and for an HDR one.
#include <d3d11.h>
#include <windows.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <set>
#include <string>
#include <vector>

#include "animelogon/bitmap.h"
#include "animelogon/paths.h"
#include "animelogon/secure.h"
#include "animelogon/sha256.h"
#include "animelogon/text.h"
#include "animelogon/theme.h"
#include "animelogon/wallpaper.h"
#include "check.h"
#include "commit.h"
#include "containers.h"
#include "h264_fixture.h"
#include "hdrstage.h"
#include "hdrstream.h"
#include "hdrvideo.h"
#include "mp4copy.h"
#include "offscreen.h"
#include "plan.h"
#include "player.h"
#include "scratch.h"
#include "stillfade.h"
#include "store.h"

using Microsoft::WRL::ComPtr;
using namespace animelogon;

namespace {

std::wstring Clip(const wchar_t *name) {
    wchar_t clips[MAX_PATH]{};
    if (!GetEnvironmentVariableW(L"ANIMELOGON_HDR_CLIPS", clips, MAX_PATH)) wcscpy_s(clips, ANIMELOGON_HDR_CLIPS_DIR);
    std::wstring dir = clips;
    std::replace(dir.begin(), dir.end(), L'/', L'\\');
    return dir + L"\\" + name;
}

std::wstring TempDir() {
    wchar_t temp[MAX_PATH + 1], longer[32768];
    GetTempPathW(ARRAYSIZE(temp), temp);
    const DWORD n = GetLongPathNameW(temp, longer, ARRAYSIZE(longer));
    std::wstring dir = n && n < ARRAYSIZE(longer) ? longer : temp;
    while (!dir.empty() && dir.back() == L'\\') dir.pop_back();
    return dir;
}

std::vector<uint8_t> ReadAll(const std::wstring &path) {
    std::vector<uint8_t> bytes;
    secure::ReadFileBytes(path, &bytes, 64u << 20);
    return bytes;
}

bool Write(const std::wstring &path, const std::vector<uint8_t> &bytes) { return scratch::WriteFileBytes(path, bytes.data(), bytes.size()); }
bool Write(const std::wstring &path, const std::string &bytes) { return scratch::WriteFileBytes(path, bytes.data(), bytes.size()); }

// A test clip made an hdr.mp4 once, as hdr_stage makes one: empty where video.exe's sandbox cannot start here.
struct Staged {
    std::wstring path;
    hdrstage::Result result;
    bool ok = false;
};
const Staged &Remuxed(const wchar_t *clip) {
    static std::vector<std::pair<std::wstring, Staged>> made;
    for (const auto &[name, s] : made)
        if (name == clip) return s;
    LetContainersRead(paths::ModuleDir() + L"video");
    Staged s;
    s.path = TempDir() + L"\\animelogon-hdr-" + RandomHex(6) + L".mp4";
    HANDLE f = CreateFileW(Clip(clip).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    std::wstring why;
    s.ok = f != INVALID_HANDLE_VALUE && hdrstage::Remux(f, clip, s.path, &s.result, &why);
    if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
    if (!s.ok) std::printf("  %ls: %ls\n", clip, why.c_str());
    made.emplace_back(clip, std::move(s));
    return made.back().second;
}

// The elevated side's sandbox check fails where AppContainers cannot be made (some CI runners): then skipped.
bool SandboxHere() {
    const Staged &s = Remuxed(L"vp9-10bit.webm");
    if (!s.ok) std::printf("  skipped: video.exe cannot demux here\n");
    return s.ok;
}

std::wstring ImportDir(const std::wstring &scratch) {
    const std::wstring dir = scratch + L"\\AnimeLogon\\import\\" + RandomHex(6);
    paths::CreateDirectories(dir);
    return dir;
}

bool Exists(const std::wstring &path) { return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES; }

}  // namespace

TEST(HdrWallpaperInfoRoundTripsAndIsRefusedWhenItSaysTooLittleOrTooMuch) {
    WallpaperInfo v;
    v.kind = WallpaperKind::Video;
    v.width = 3840, v.height = 2160;
    v.frameRateNum = 60, v.frameRateDen = 1, v.durationMs = 5000;
    v.hdr = L"hlg";
    v.codec = HdrCodec::Vp9;
    const std::wstring text = SerializeWallpaperInfo(v);
    CHECK(text.find(L"hdr = hlg") != std::wstring::npos && text.find(L"codec = vp9") != std::wstring::npos);
    WallpaperInfo w;
    std::wstring why;
    CHECK(ParseWallpaperInfo(text, &w, &why) && HdrVideoOf(w) == HdrTransfer::Hlg && w.codec == HdrCodec::Vp9 && w.kind == WallpaperKind::Video);
    v.hdr = L"pq", v.codec = HdrCodec::Av1;
    CHECK(ParseWallpaperInfo(SerializeWallpaperInfo(v), &w, &why) && HdrVideoOf(w) == HdrTransfer::Pq && w.codec == HdrCodec::Av1);
    // An SDR video says neither.
    v.hdr = L"", v.codec = HdrCodec::None;
    const std::wstring sdr = SerializeWallpaperInfo(v);
    CHECK(sdr.find(L"hdr") == std::wstring::npos && sdr.find(L"codec") == std::wstring::npos);
    CHECK(ParseWallpaperInfo(sdr, &w, &why) && HdrVideoOf(w) == HdrTransfer::None);

    const std::wstring video = L"type = video\nwidth = 3840\nheight = 2160\nframe_rate = 60/1\nduration_ms = 5000\n";
    CHECK(ParseWallpaperInfo(video + L"hdr = pq\ncodec = av1\n", &w, &why));
    CHECK(!ParseWallpaperInfo(video + L"hdr = pq\n", &w, &why));                   // no codec
    CHECK(!ParseWallpaperInfo(video + L"codec = av1\n", &w, &why));                // no transfer
    CHECK(!ParseWallpaperInfo(video + L"hdr = hdr10\ncodec = av1\n", &w, &why));   // not a transfer
    CHECK(!ParseWallpaperInfo(video + L"hdr = pq\ncodec = hevc\n", &w, &why));     // not a codec here
    CHECK(!ParseWallpaperInfo(L"type = image\nwidth = 10\nheight = 10\nhdr = pq\ncodec = av1\n", &w, &why));
    CHECK(!ParseWallpaperInfo(L"type = video\nwidth = 8194\nheight = 2160\nframe_rate = 60/1\nduration_ms = 5\nhdr = pq\ncodec = av1\n", &w, &why));
    CHECK(WallpaperHdrVideoPath(L"0123456789abcdef").find(L"\\wallpapers\\0123456789abcdef\\hdr.mp4") != std::wstring::npos);
    CHECK(WallpaperFallbackPath(L"0123456789abcdef").find(L"\\wallpapers\\0123456789abcdef\\fallback.mp4") != std::wstring::npos);
    // What Media Foundation is given of one: its SDR copy, never hdr.mp4.
    w.hdr = L"pq", w.videoPath.clear(), w.fallbackPath = L"x\\fallback.mp4";
    CHECK(SdrVideoPath(w) == L"x\\fallback.mp4");
}

// A theme package whose wallpaper is an HDR video names it wallpaper.hdr.mp4, which takes format 5 and is written as
// 5, so that 1.4 (that knows 4 at most) reads it as a newer theme's. Installed, the theme names its wallpaper by id
// and says what the rest of it says, as one showing an HDR still does.
TEST(AThemePackageWithAnHdrVideoIsOfFormatFive) {
    theme::Theme t;
    t.name = L"HDR";
    t.wallpaper = theme::kHdrVideoWallpaper;
    const std::string text = theme::Normalize(t);
    CHECK(text.find("format=\"5\"") != std::string::npos);
    theme::Theme again;
    std::wstring why;
    bool newer = false;
    CHECK(theme::Parse(text, theme::Form::Package, &again, &why) && again.wallpaper == L"wallpaper.hdr.mp4");
    CHECK(theme::IsPackageWallpaperRef(L"wallpaper.hdr.mp4"));
    std::string four = text;
    four.replace(four.find("format=\"5\""), 10, "format=\"4\"");
    CHECK(!theme::Parse(four, theme::Form::Package, &again, &why, &newer) && !newer);
    std::string later = text;
    later.replace(later.find("format=\"5\""), 10, "format=\"7\"");
    CHECK(!theme::Parse(later, theme::Form::Package, &again, &why, &newer) && newer);
    t.wallpaper = L"0123456789abcdef";
    CHECK(theme::Normalize(t).find("format=\"5\"") == std::string::npos);
}

TEST(Av1HdrMetadataIsReadInMp4Units) {
    // max_cll 1000, max_fall 400.
    const uint8_t cll[] = {1, 0x03, 0xE8, 0x01, 0x90};
    mp4copy::Colour c;
    CHECK(hdrstage::ReadAv1Metadata(cll, sizeof(cll), &c) && c.lightLevel && c.maxCll == 1000 && c.maxFall == 400);
    // R(0.68, 0.32) G(0.265, 0.69) B(0.15, 0.06) WP(0.3127, 0.329), 1000 and 0.0001 nits; kept as mdcv keeps them, green first.
    std::vector<uint8_t> mdcv = {2};
    auto u16 = [&](double v) {
        const unsigned x = (unsigned)std::lround(v * 65536);
        mdcv.push_back((uint8_t)(x >> 8));
        mdcv.push_back((uint8_t)x);
    };
    auto u32 = [&](uint32_t x) {
        for (int s = 24; s >= 0; s -= 8) mdcv.push_back((uint8_t)(x >> s));
    };
    for (double v : {0.68, 0.32, 0.265, 0.69, 0.15, 0.06, 0.3127, 0.329}) u16(v);
    u32(1000u << 8);
    u32((uint32_t)std::lround(0.0001 * 16384));
    CHECK(hdrstage::ReadAv1Metadata(mdcv.data(), mdcv.size(), &c) && c.mastering);
    CHECK(std::abs((int)c.display[0][0] - 13250) <= 1 && std::abs((int)c.display[2][0] - 34000) <= 1 && std::abs((int)c.white[1] - 16450) <= 1);
    CHECK(c.maxLuminance == 10000000 && c.minLuminance == 1);
    CHECK(!hdrstage::ReadAv1Metadata(mdcv.data(), 10, &c));
    // Lengths as AV1 writes them.
    std::vector<uint8_t> leb;
    hdrstream::PutLeb128(300, &leb);
    uint64_t back = 0;
    size_t used = 0;
    CHECK(leb.size() == 2 && hdrstream::ReadLeb128(leb.data(), leb.size(), &back, &used) && back == 300 && used == 2);
}

// An OBU may be two bytes long and a sample tens of megabytes. What is kept of each OBU while a sample is
// checked, in the elevated helper too, stays small: a sample of more OBUs than any temporal unit has is refused.
TEST(Av1SampleOfMoreObusThanAnyTemporalUnitHasIsRefused) {
    // Metadata OBUs that say they are empty.
    std::vector<uint8_t> sample;
    for (size_t i = 0; i < hdrstream::av1::kMaxObus; ++i) sample.insert(sample.end(), {0x2A, 0x00});
    std::vector<hdrstream::av1::Obu> obus;
    std::wstring why;
    CHECK(hdrstream::av1::Split(sample.data(), sample.size(), true, &obus, &why) && obus.size() == hdrstream::av1::kMaxObus);
    sample.insert(sample.end(), {0x2A, 0x00});
    CHECK(!hdrstream::av1::Split(sample.data(), sample.size(), true, &obus, &why));
    CHECK(why.find(L"more OBUs") != std::wstring::npos);
}

// Someone's AV1 and VP9 files become hdr.mp4s the elevated side's check takes, their pictures and colours kept.
TEST(TheTestClipsBecomeHdrMp4sAsTheElevatedSideChecksThem) {
    if (!SandboxHere()) return;
    for (const wchar_t *clip : {L"av1-10bit.mp4", L"vp9-10bit.webm"}) {
        const Staged &s = Remuxed(clip);
        CHECK(s.ok);
        if (!s.ok) continue;
        const bool av1 = clip[0] == L'a';
        const mp4copy::Facts &f = s.result.facts;
        CHECK(f.codec == (av1 ? mp4copy::Codec::Av1 : mp4copy::Codec::Vp9) && f.width == 320 && f.height == 180 && f.pictures == 6);
        CHECK(std::abs(f.seconds - 0.2) < 0.01 && f.colour.transfer == 16 && f.colour.primaries == 9 && !f.colour.fullRange);
        // The AV1 clip's HDR10 metadata is in its bitstream; it is carried into mdcv and clli.
        CHECK(f.colour.mastering == av1 && f.colour.lightLevel == av1);
        if (av1) CHECK(f.colour.maxLuminance == 10000000 && f.colour.maxCll == 1000 && f.colour.maxFall == 400);
        const WallpaperInfo &i = s.result.info;
        CHECK(HdrVideoOf(i) == HdrTransfer::Pq && i.codec == (av1 ? HdrCodec::Av1 : HdrCodec::Vp9) && i.frameRateNum == 30 && i.frameRateDen == 1);
        // Byte by byte, any change the check reads is refused: here a cut short file.
        std::vector<uint8_t> bytes = ReadAll(s.path);
        CHECK(!bytes.empty());
        const std::wstring cut = s.path + L".cut.mp4";
        bytes.resize(bytes.size() - 7);
        CHECK(Write(cut, bytes));
        HANDLE h = CreateFileW(cut.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        mp4copy::Facts facts;
        std::wstring why;
        CHECK(h != INVALID_HANDLE_VALUE && !mp4copy::CheckHdr(h, &facts, &why));
        // Nor is an hdr.mp4 a video.mp4.
        int w = 0, ht = 0;
        CHECK(SetFilePointer(h, 0, nullptr, FILE_BEGIN) == 0 && !mp4copy::Check(h, &w, &ht, &why));
        CloseHandle(h);
        DeleteFileW(cut.c_str());
    }
    // A file that is not AV1 or VP9 is refused by the demuxing child's report, not read here.
    const std::wstring junk = TempDir() + L"\\animelogon-hdr-junk-" + RandomHex(6) + L".mp4";
    CHECK(Write(junk, std::string(4096, 'x')));
    HANDLE f = CreateFileW(junk.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    hdrstage::Result r;
    std::wstring why;
    CHECK(f != INVALID_HANDLE_VALUE && !hdrstage::Remux(f, L"junk.mp4", junk + L".out.mp4", &r, &why) && !why.empty());
    if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
    DeleteFileW(junk.c_str());
    DeleteFileW((junk + L".out.mp4").c_str());
}

// --commit-wallpaper takes an HDR video as it is staged: hdr.mp4 hashed as the wallpaper, this machine's fallback.mp4
// and still.bmp beside it when they are there and pass, and a theme package naming it as wallpaper.hdr.mp4. Anything that
// does not agree with wallpaper.ini, or is not what it should be, is refused and nothing written.
TEST(TheElevatedSideTakesAnHdrVideoAndRefusesWhatDoesNotAgree) {
    if (!SandboxHere()) return;
    const Staged &av1 = Remuxed(L"av1-10bit.mp4");
    CHECK(av1.ok);
    if (!av1.ok) return;
    const std::vector<uint8_t> hdr = ReadAll(av1.path);
    const std::wstring scratchDir = TempDir() + L"\\animelogon-hdr-store-" + RandomHex(6);
    CreateDirectoryW(scratchDir.c_str(), nullptr);
    scratch::PlainTarget t(scratchDir + L"\\data");
    std::vector<uint8_t> bgra(320 * 180 * 4, 128);
    const std::vector<uint8_t> still = bitmap::Build(320, 180, bgra.data(), bgra.size());
    const std::vector<uint8_t> tiny = bitmap::Build(16, 9, bgra.data(), 16 * 9 * 4);
    const std::vector<uint8_t> &fallback = h264fixture::VideoMp4(TempDir() + L"\\animelogon-hdr-fallback-" + RandomHex(6) + L".mp4");

    const auto stage = [&](const WallpaperInfo &info, const std::vector<std::pair<std::wstring, std::vector<uint8_t>>> &files) {
        const std::wstring dir = ImportDir(scratchDir);
        CHECK(Write(dir + L"\\wallpaper.ini", ToUtf8(SerializeWallpaperInfo(info))));
        for (const auto &[name, bytes] : files) CHECK(Write(dir + L"\\" + name, bytes));
        return dir;
    };
    const WallpaperInfo good = av1.result.info;
    int n = 0;
    // Not the bundled wallpaper's id, which nothing imported takes.
    const auto id = [&] { return Format(L"%016x", 0xa000 + ++n); };

    // Alone, and with what this machine made of it.
    std::wstring first = id();
    CHECK(store::CommitWallpaper(t, first, stage(good, {{L"hdr.mp4", hdr}})) == commit::kOk);
    const std::wstring entry = store::In(t, WallpaperDir(first));
    CHECK(Exists(entry + L"\\hdr.mp4") && !Exists(entry + L"\\video.mp4") && !Exists(entry + L"\\still.bmp"));
    WallpaperInfo installed;
    std::wstring why;
    CHECK(ParseWallpaperInfo(FromUtf8(scratch::ReadText(store::In(t, WallpaperInfoPath(first)), 1 << 16)), &installed, &why));
    CHECK(HdrVideoOf(installed) == HdrTransfer::Pq && installed.codec == HdrCodec::Av1 && installed.sha256 == Sha256Of(hdr.data(), hdr.size()));
    const std::wstring both = id();
    CHECK(store::CommitWallpaper(t, both, stage(good, {{L"hdr.mp4", hdr}, {L"fallback.mp4", fallback}, {L"still.bmp", still}})) == commit::kOk);
    CHECK(ReadAll(store::In(t, WallpaperDir(both)) + L"\\fallback.mp4") == fallback);
    CHECK(ReadAll(store::In(t, WallpaperDir(both)) + L"\\still.bmp") == still);
    // What this machine made is not part of what the wallpaper is.
    WallpaperInfo second;
    CHECK(ParseWallpaperInfo(FromUtf8(scratch::ReadText(store::In(t, WallpaperInfoPath(both)), 1 << 16)), &second, &why));
    CHECK(second.sha256 == installed.sha256);

    // Refused, and nothing written.
    WallpaperInfo hlg = good;
    hlg.hdr = L"hlg";
    WallpaperInfo vp9 = good;
    vp9.codec = HdrCodec::Vp9;
    WallpaperInfo larger = good;
    larger.width = 640;
    WallpaperInfo sound = good;
    sound.hasAudio = true;
    std::vector<uint8_t> cut = hdr;
    cut.resize(cut.size() / 2);
    for (const std::wstring &dir : {stage(hlg, {{L"hdr.mp4", hdr}}),                                     // its light is PQ
                                    stage(vp9, {{L"hdr.mp4", hdr}}),                                     // it is AV1
                                    stage(larger, {{L"hdr.mp4", hdr}}),                                  // of another size
                                    stage(sound, {{L"hdr.mp4", hdr}}),                                   // no audio.wav
                                    stage(good, {{L"hdr.mp4", cut}}),                                    // not whole
                                    stage(good, {{L"video.mp4", fallback}}),                             // no hdr.mp4
                                    stage(good, {{L"hdr.mp4", hdr}, {L"video.mp4", fallback}}),          // what else is there
                                    stage(good, {{L"hdr.mp4", hdr}, {L"fallback.mp4", hdr}}),            // an SDR copy that is not H.264
                                    stage(good, {{L"hdr.mp4", hdr}, {L"still.bmp", tiny}}),             // a still of another size
                                    stage(good, {{L"hdr.mp4", fallback}})}) {                            // H.264 as hdr.mp4
        const std::wstring refused = id();
        CHECK(store::CommitWallpaper(t, refused, dir) == commit::kFailed);
        CHECK(!Exists(store::In(t, WallpaperDir(refused))));
    }

    // In a theme package it is wallpaper.hdr.mp4: named wallpaper.mp4, it is refused.
    const auto package = [&](const wchar_t *name, const std::wstring &wallpaperDir) {
        const std::wstring dir = ImportDir(scratchDir);
        theme::Theme th;
        th.name = L"HDR";
        th.author = L"Tester";
        th.wallpaper = name;
        CHECK(Write(dir + L"\\theme.xml", theme::Normalize(th)));
        CHECK(MoveFileW(wallpaperDir.c_str(), (dir + L"\\wallpaper").c_str()));
        return dir;
    };
    store::PackageResult result;
    CHECK(store::CommitPackage(t, package(theme::kHdrVideoWallpaper, stage(good, {{L"hdr.mp4", hdr}})), &result) == commit::kOk);
    CHECK(result.wallpaperReused && result.wallpaperId == first);
    CHECK(scratch::ReadText(store::In(t, ThemeFilePath(result.themeId)), 1 << 20).find("format=\"5\"") == std::string::npos);
    CHECK(store::CommitPackage(t, package(L"wallpaper.mp4", stage(good, {{L"hdr.mp4", hdr}})), nullptr) != commit::kOk);
    secure::RemoveTree(scratchDir);
}

// Asked for as many frames as it is drawn, a video.exe behind can catch up (hdrvideo.h).
TEST(AnHdrVideoIsThinnedOnlyWhereItIsWellFasterThanTheDisplay) {
    // One of 120 at 60 Hz and one of 60 at 30 Hz: a frame a turn.
    CHECK(HdrVideo::Most(120, 60) == 60 && HdrVideo::Most(60, 30) == 30);
    // As fast as the display, or slower: every frame, also where the display's rate reads low.
    CHECK(HdrVideo::Most(120, 120) == 0 && HdrVideo::Most(60, 60) == 0 && HdrVideo::Most(60, 54) == 0 && HdrVideo::Most(24, 60) == 0);
    // The display's rate not known yet.
    CHECK(HdrVideo::Most(120, 0) == 0);
}

// Where video.exe cannot play an HDR video, the lock screen shows its still, as an image; failing that the
// built-in wallpaper. The sign-in background and other displays' stills are made from the still too.
TEST(AnHdrVideoThatCannotPlayGivesWayToItsStillThenToTheBuiltInWallpaper) {
    plan::Wallpaper w;
    w.source = plan::Source::Video;
    w.id = L"0123456789abcdef";
    w.path = L"x\\hdr.mp4";
    w.hdr = 1;
    w.hdrStill = L"x\\still.bmp";
    w.fallbackVideo = L"x\\fallback.mp4";
    w.audioPath = L"x\\audio.wav";
    std::vector<plan::Wallpaper> shown{w, w};
    CHECK(plan::ShowBuiltInInstead(&shown, w.id).size() == 2);
    CHECK(shown[0].source == plan::Source::Image && shown[0].path == L"x\\still.bmp" && shown[0].id == w.id && !shown[0].hdr);
    CHECK(shown[0].audioPath.empty());
    CHECK(plan::ShowBuiltInInstead(&shown, w.id).size() == 2 && shown[1].source == plan::Source::Gradient);
    // Without a still, straight to the built-in one.
    plan::Wallpaper bare = w;
    bare.hdrStill.clear();
    shown = {bare};
    CHECK(plan::ShowBuiltInInstead(&shown, w.id).size() == 1 && shown[0].source == plan::Source::Gradient);

    const plan::Wallpaper still = plan::StillOf(w);
    CHECK(still.source == plan::Source::Image && still.path == L"x\\still.bmp" && !still.hdr);
    const plan::Wallpaper copy = plan::StillOf(bare);
    CHECK(copy.source == plan::Source::Video && copy.path == L"x\\fallback.mp4" && !copy.hdr);
    plan::Wallpaper nothing = bare;
    nothing.fallbackVideo.clear();
    CHECK(plan::StillOf(nothing).source == plan::Source::Gradient);
    plan::Wallpaper sdr = w;
    sdr.hdr = 0;
    CHECK(plan::StillOf(sdr).path == L"x\\hdr.mp4");
}

// A lock screen that is up before video.exe has opened an HDR video shows the video's still in its place, drawn
// where the video will be. Without a still there is nothing of the video to draw yet.
TEST(AnHdrVideoNotOpenYetIsDrawnAsItsStill) {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    CHECK(SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION,
                                      &device, nullptr, &context)));
    if (!device) return;
    // The still: red in its left half, blue in its right.
    std::vector<uint8_t> bgra(64 * 36 * 4, 255);
    for (size_t i = 0; i < 64 * 36; ++i) {
        const bool left = i % 64 < 32;
        bgra[i * 4] = left ? 0 : 255;
        bgra[i * 4 + 1] = 0;
        bgra[i * 4 + 2] = left ? 255 : 0;
    }
    const std::wstring still = TempDir() + L"\\animelogon-hdr-still-" + RandomHex(6) + L".bmp";
    CHECK(Write(still, bitmap::Build(64, 36, bgra.data(), bgra.size())));
    Presenter presenter;
    CHECK(presenter.UseDevice(device.Get()));
    Presenter::Target t;
    t.rect = t.canvas = {0, 0, 64, 36};
    t.wallpaper.source = plan::Source::Video;
    t.wallpaper.id = L"0123456789abcdef";
    t.wallpaper.path = L"x\\hdr.mp4";
    t.wallpaper.hdr = 1;
    t.wallpaper.hdrStill = still;
    presenter.SetTargets({t});
    presenter.RequestImage(still, still, t.wallpaper.coverGain, t.wallpaper.coverOffset);
    for (int i = 0; i < 5000 && presenter.ImageStatus(still) == Presenter::ImageState::Reading; ++i) Sleep(1);
    CHECK(presenter.ImageStatus(still) == Presenter::ImageState::Ready);
    // What the display shows at a quarter and at three quarters of its width, half way down.
    const auto drawn = [&](uint32_t *left, uint32_t *right) {
        D3D11_TEXTURE2D_DESC d{};
        d.Width = 64;
        d.Height = 36;
        d.MipLevels = d.ArraySize = 1;
        d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        d.SampleDesc.Count = 1;
        d.BindFlags = D3D11_BIND_RENDER_TARGET;
        ComPtr<ID3D11Texture2D> to, staging;
        CHECK(SUCCEEDED(device->CreateTexture2D(&d, nullptr, &to)));
        Presenter::Picture p;
        p.kind = Presenter::Picture::Kind::Wallpaper;
        CHECK(presenter.Draw(0, p, 0.0f, to.Get()));
        d.BindFlags = 0;
        d.Usage = D3D11_USAGE_STAGING;
        d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        D3D11_MAPPED_SUBRESOURCE map{};
        CHECK(SUCCEEDED(device->CreateTexture2D(&d, nullptr, &staging)));
        context->CopyResource(staging.Get(), to.Get());
        CHECK(SUCCEEDED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &map)));
        const uint32_t *row = (const uint32_t *)((const uint8_t *)map.pData + 18 * map.RowPitch);
        *left = row[16] & 0xFFFFFF;
        *right = row[48] & 0xFFFFFF;
        context->Unmap(staging.Get(), 0);
    };
    uint32_t left = 0, right = 0;
    drawn(&left, &right);
    if (left != 0xFF0000 || right != 0x0000FF) std::printf("  its still: %06x, %06x\n", left, right);
    CHECK(left == 0xFF0000 && right == 0x0000FF);
    Presenter::Target bare = t;
    bare.wallpaper.hdrStill.clear();
    presenter.SetTargets({bare});
    drawn(&left, &right);
    CHECK(left == 0 && right == 0);
    presenter.KeepImages({});
    DeleteFileW(still.c_str());
}

// The still does not give way to the video with a cut: it fades out over the video's first frames, in steps of the
// pictures the screen draws. All of it shows with the first picture, none after stillfade::kSeconds of them; a picture
// that came late moves it on by no more than it may, and it never comes back.
TEST(TheStillOfAnHdrVideoFadesOutInSteps) {
    stillfade::Fade fade;
    fade.at = 10.0;  // its first picture is first seen at 10 s
    CHECK(stillfade::Shows(fade) == 1.0f && !stillfade::Over(fade));
    float before = 1.0f;
    int pictures = 0;
    for (double at = 10.0 + 1.0 / 60; !stillfade::Over(fade) && pictures < 1000; at += 1.0 / 60, ++pictures) {
        stillfade::Step(&fade, at, 0.05);
        const float shows = stillfade::Shows(fade);
        CHECK(shows <= before && shows >= 0.0f);
        before = shows;
    }
    // 0.4 s of a display at 60 Hz, give or take the rounding of its sum.
    if (pictures < 24 || pictures > 25) std::printf("  faded out in %d pictures\n", pictures);
    CHECK(pictures >= 24 && pictures <= 25 && stillfade::Shows(fade) == 0.0f);

    // Half of it, half way.
    fade = {};
    fade.at = 0.0;
    for (int i = 1; i <= 4; ++i) stillfade::Step(&fade, 0.05 * i, 1.0);
    CHECK(std::fabs(stillfade::Shows(fade) - 0.5f) < 1e-4f && !stillfade::Over(fade));
    // Eased: slower at its ends than in the middle.
    stillfade::Fade early, middle;
    early.at = middle.at = 0.0;
    stillfade::Step(&early, 0.04, 1.0);
    for (int i = 1; i <= 5; ++i) stillfade::Step(&middle, 0.04 * i, 1.0);
    const float atFirst = 1.0f - stillfade::Shows(early), halfWay = stillfade::Shows(middle);
    stillfade::Step(&middle, 0.04 * 6, 1.0);
    CHECK(atFirst > 0.0f && atFirst < halfWay - stillfade::Shows(middle));

    // A picture a second late: on by the most one picture may move it, not to its end.
    fade = {};
    fade.at = 0.0;
    stillfade::Step(&fade, 1.0, 0.05);
    CHECK(!stillfade::Over(fade) && fade.faded == 0.05 && stillfade::Shows(fade) > 0.9f);
    // A clock that reads earlier than before does not bring the still back.
    stillfade::Step(&fade, 0.5, 0.05);
    CHECK(fade.faded == 0.05 && fade.at == 0.5);
    // One begun before any picture was timed is whole with the first that is.
    fade = {};
    stillfade::Step(&fade, 123.0, 0.05);
    CHECK(fade.faded == 0.0 && fade.at == 123.0 && stillfade::Shows(fade) == 1.0f);
}

// What the display shows meanwhile: the video's frame with as much of the still over it as has not faded out, where
// the frame lies. Without the still on the device, the frame alone.
TEST(AStillFadingOutIsDrawnOverItsVideosFrame) {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    CHECK(SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION,
                                      &device, nullptr, &context)));
    if (!device) return;
    // The still: red in its left half, blue in its right.
    std::vector<uint8_t> bgra(64 * 36 * 4, 255);
    for (size_t i = 0; i < 64 * 36; ++i) {
        const bool left = i % 64 < 32;
        bgra[i * 4] = left ? 0 : 255;
        bgra[i * 4 + 1] = 0;
        bgra[i * 4 + 2] = left ? 255 : 0;
    }
    const std::wstring still = TempDir() + L"\\animelogon-hdr-fade-" + RandomHex(6) + L".bmp";
    CHECK(Write(still, bitmap::Build(64, 36, bgra.data(), bgra.size())));
    // A frame of the video: white, in NV12's two planes at limited range.
    const auto plane = [&](DXGI_FORMAT format, UINT width, UINT height, UINT bytesPerPixel, uint8_t value, ComPtr<ID3D11ShaderResourceView> *view) {
        const std::vector<uint8_t> bytes((size_t)width * height * bytesPerPixel, value);
        D3D11_TEXTURE2D_DESC d{};
        d.Width = width;
        d.Height = height;
        d.MipLevels = d.ArraySize = 1;
        d.Format = format;
        d.SampleDesc.Count = 1;
        d.Usage = D3D11_USAGE_IMMUTABLE;
        d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        const D3D11_SUBRESOURCE_DATA data{bytes.data(), width * bytesPerPixel, 0};
        ComPtr<ID3D11Texture2D> texture;
        return SUCCEEDED(device->CreateTexture2D(&d, &data, &texture)) &&
               SUCCEEDED(device->CreateShaderResourceView(texture.Get(), nullptr, view->ReleaseAndGetAddressOf()));
    };
    ComPtr<ID3D11ShaderResourceView> luma, chroma;
    CHECK(plane(DXGI_FORMAT_R8_UNORM, 64, 36, 1, 235, &luma) && plane(DXGI_FORMAT_R8G8_UNORM, 32, 18, 2, 128, &chroma));
    VideoPlayer::Frame frame;
    frame.luma = luma.Get();
    frame.chroma = chroma.Get();

    Presenter presenter;
    CHECK(presenter.UseDevice(device.Get()));
    Presenter::Target t;
    t.rect = t.canvas = {0, 0, 64, 36};
    t.wallpaper.source = plan::Source::Video;
    t.wallpaper.id = L"0123456789abcdef";
    t.wallpaper.path = L"x\\hdr.mp4";
    t.wallpaper.hdr = 1;
    t.wallpaper.hdrStill = still;
    presenter.SetTargets({t});
    presenter.RequestImage(still, still, t.wallpaper.coverGain, t.wallpaper.coverOffset);
    for (int i = 0; i < 5000 && presenter.ImageStatus(still) == Presenter::ImageState::Reading; ++i) Sleep(1);
    CHECK(presenter.ImageStatus(still) == Presenter::ImageState::Ready);
    // What the display shows at a quarter and at three quarters of its width, half way down, with so much of the still.
    const auto drawn = [&](float stillOver, uint32_t *left, uint32_t *right) {
        D3D11_TEXTURE2D_DESC d{};
        d.Width = 64;
        d.Height = 36;
        d.MipLevels = d.ArraySize = 1;
        d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        d.SampleDesc.Count = 1;
        d.BindFlags = D3D11_BIND_RENDER_TARGET;
        ComPtr<ID3D11Texture2D> to, staging;
        CHECK(SUCCEEDED(device->CreateTexture2D(&d, nullptr, &to)));
        Presenter::Picture p;
        p.kind = Presenter::Picture::Kind::Video;
        p.frame = &frame;
        p.videoW = 64;
        p.videoH = 36;
        p.stillOver = stillOver;
        CHECK(presenter.Draw(0, p, 0.0f, to.Get()));
        d.BindFlags = 0;
        d.Usage = D3D11_USAGE_STAGING;
        d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        D3D11_MAPPED_SUBRESOURCE map{};
        CHECK(SUCCEEDED(device->CreateTexture2D(&d, nullptr, &staging)));
        context->CopyResource(staging.Get(), to.Get());
        CHECK(SUCCEEDED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &map)));
        const uint32_t *row = (const uint32_t *)((const uint8_t *)map.pData + 18 * map.RowPitch);
        *left = row[16] & 0xFFFFFF;
        *right = row[48] & 0xFFFFFF;
        context->Unmap(staging.Get(), 0);
    };
    // Within two steps of eight bits in every colour.
    const auto about = [](uint32_t got, uint32_t want) {
        for (int shift = 0; shift < 24; shift += 8)
            if (std::abs((int)((got >> shift) & 0xFF) - (int)((want >> shift) & 0xFF)) > 2) return false;
        return true;
    };
    uint32_t left = 0, right = 0;
    drawn(0.0f, &left, &right);  // the frame alone
    if (!about(left, 0xFFFFFF) || !about(right, 0xFFFFFF)) std::printf("  the frame: %06x, %06x\n", left, right);
    CHECK(about(left, 0xFFFFFF) && about(right, 0xFFFFFF));
    drawn(1.0f, &left, &right);  // all of the still: what the display showed before the frame came
    if (left != 0xFF0000 || right != 0x0000FF) std::printf("  all of the still: %06x, %06x\n", left, right);
    CHECK(left == 0xFF0000 && right == 0x0000FF);
    drawn(0.5f, &left, &right);
    if (!about(left, 0xFF8080) || !about(right, 0x8080FF)) std::printf("  half of the still: %06x, %06x\n", left, right);
    CHECK(about(left, 0xFF8080) && about(right, 0x8080FF));
    drawn(0.25f, &left, &right);
    if (!about(left, 0xFFBFBF) || !about(right, 0xBFBFFF)) std::printf("  a quarter of the still: %06x, %06x\n", left, right);
    CHECK(about(left, 0xFFBFBF) && about(right, 0xBFBFFF));
    // The theme's brightness darkens the two alike.
    Presenter::Target dark = t;
    dark.wallpaper.brightness = 0.5f;
    presenter.SetTargets({dark});
    drawn(0.5f, &left, &right);
    if (!about(left, 0x804040) || !about(right, 0x404080)) std::printf("  half of the still at half brightness: %06x, %06x\n", left, right);
    CHECK(about(left, 0x804040) && about(right, 0x404080));
    presenter.SetTargets({t});
    // Once the device has let go of the still, the frame alone, whatever is asked for.
    presenter.KeepImages({});
    drawn(0.5f, &left, &right);
    CHECK(about(left, 0xFFFFFF) && about(right, 0xFFFFFF));
    DeleteFileW(still.c_str());
}

// The thread that draws the lock screen does not wait for video.exe: the player is back with the video opening,
// of which it has neither a size nor a frame, and has both once video.exe has read the first frame -- where the
// graphics card decodes the clip; elsewhere it says why not.
TEST(AnHdrVideoNotWaitedForIsThereOnceVideoExeHasOpenedIt) {
    if (!SandboxHere()) return;
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    ComPtr<ID3D11Device> device;
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
    const Staged &s = Remuxed(L"vp9-10bit.webm");
    if (s.ok && SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_VIDEO_SUPPORT, levels,
                                            (UINT)std::size(levels), D3D11_SDK_VERSION, &device, nullptr, nullptr))) {
        VideoPlayer player;
        std::wstring why;
        const ULONGLONG began = GetTickCount64();
        CHECK(player.BeginHdr(s.path, device.Get(), 0.0, {VideoPlayer::kPq}, 20000, &why));
        const ULONGLONG back = GetTickCount64() - began;
        int looks = 0;
        VideoPlayer::Arrival state = player.Arrive();
        for (; state == VideoPlayer::Arrival::Opening && GetTickCount64() - began < 30000; state = player.Arrive(), ++looks) {
            CHECK(player.hdr() && !player.failed() && !player.width() && !player.height());
            Sleep(2);
        }
        const ULONGLONG open = GetTickCount64() - began;
        CHECK(state != VideoPlayer::Arrival::Opening);
        if (state == VideoPlayer::Arrival::Open) {
            CHECK(!player.failed() && player.width() == 320 && player.height() == 180 && player.frameSeconds() > 0);
            VideoPlayer::Frame f;
            bool changed = false, shown = false;
            for (const ULONGLONG until = GetTickCount64() + 5000; !(shown = player.FrameAt(0.0, &f, &changed, false)) && GetTickCount64() < until;)
                Sleep(2);
            CHECK(shown && f.hdr == VideoPlayer::kPq && f.luma && f.chroma);
            std::printf("  back in %llu ms, open %llu ms after it was asked for, looked at %d time(s) meanwhile, its first frame %llu ms after\n", back,
                        open, looks, GetTickCount64() - began);
        } else {
            CHECK(player.failed() && !player.failure().empty());
            std::printf("  skipped the frames: %ls\n", player.failure().c_str());
        }
    }
    if (SUCCEEDED(co)) CoUninitialize();
}

// The clips' frames as the lock screen draws them, where the graphics card decodes them: on an SDR display tone mapped
// into SDR white (a picture, neither black nor all white), and on an HDR display brighter than SDR white where the
// source is. And a loop crossfades, the end of each time round played by a second video.exe.
TEST(HdrFramesAreDrawnForTheDisplayTheyAreOn) {
    if (!SandboxHere()) return;
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    // The clips' still, for what fades out over their first frames: a white picture of their size.
    const std::wstring still = TempDir() + L"\\animelogon-hdr-white-" + RandomHex(6) + L".bmp";
    {
        const std::vector<uint8_t> white(320 * 180 * 4, 255);
        CHECK(Write(still, bitmap::Build(320, 180, white.data(), white.size())));
    }
    for (const wchar_t *clip : {L"av1-10bit.mp4", L"vp9-10bit.webm"}) {
        const Staged &s = Remuxed(clip);
        if (!s.ok) continue;
        plan::Plan p;
        plan::Display d;
        d.rect = d.canvas = {0, 0, 640, 360};
        d.primary = true;
        d.wallpaper.source = plan::Source::Video;
        d.wallpaper.id = L"0123456789abcdef";
        d.wallpaper.path = s.path;
        d.wallpaper.hdr = 1;
        d.wallpaper.hdrStill = still;
        p.displays = {d};
        offscreen::Screen screen;
        std::wstring why;
        if (!screen.Open(p, Settings{}, RegionalFormat{}, &why)) {
            std::printf("  skipped %ls: %ls\n", clip, why.c_str());
            continue;
        }
        Picture sdr;
        CHECK(screen.Draw(0, 640, 360, &sdr) && sdr.bgra.size() == 640 * 360 * 4);
        double sum = 0;
        size_t white = 0;
        std::set<uint32_t> colours;
        for (size_t i = 0; i + 3 < sdr.bgra.size(); i += 4) {
            const uint8_t b = sdr.bgra[i], g = sdr.bgra[i + 1], r = sdr.bgra[i + 2];
            sum += (r + g + b) / 3.0;
            white += r == 255 && g == 255 && b == 255;
            colours.insert((uint32_t)r << 16 | g << 8 | b);
        }
        const double mean = sum / (640 * 360);
        std::printf("  %ls on SDR: mean %.1f, %zu colours, %.1f%% white\n", clip, mean, colours.size(), white * 100.0 / (640 * 360));
        CHECK(mean > 20 && mean < 235 && colours.size() > 200 && white * 2 < 640 * 360);

        std::vector<float> lit;
        CHECK(screen.DrawLit(0, 640, 360, 200.0f, &lit) && lit.size() == 640 * 360 * 4);
        float brightest = 0;
        for (size_t i = 0; i < lit.size(); ++i)
            if (i % 4 != 3) brightest = std::max(brightest, lit[i]);
        std::printf("  %ls on HDR at 200 nits: brightest %.0f nits\n", clip, brightest * 80.0f);
        // Past SDR white, as far as the source goes: with the display's peak unknown it is not compressed, and a BT.2020
        // colour converted to BT.709 may have a channel past the source's brightest.
        CHECK(brightest * 80.0f > 400.0f);

        // Its still fading out over it on that display: with all of the still nothing is past SDR white, with half of it
        // the highlights are part of the way up, and never past where the frame alone has them.
        CHECK(screen.presenter().LoadImageNow(still, still));
        const auto brightestWith = [&](float stillOver) {
            Presenter::Picture with = screen.Shown(0);
            with.stillOver = stillOver;
            screen.Show(0, with);
            std::vector<float> rgba;
            CHECK(screen.DrawLit(0, 640, 360, 200.0f, &rgba) && rgba.size() == 640 * 360 * 4);
            float most = 0;
            for (size_t i = 0; i < rgba.size(); ++i)
                if (i % 4 != 3) most = std::max(most, rgba[i]);
            return most * 80.0f;
        };
        const float whole = brightestWith(1.0f), half = brightestWith(0.5f), quarter = brightestWith(0.25f), none = brightestWith(0.0f);
        std::printf("  %ls with its white still over it: all of it %.0f nits, half %.0f, a quarter %.0f, none %.0f\n", clip, whole, half, quarter, none);
        CHECK(std::fabs(whole - 200.0f) < 2.0f && std::fabs(none - brightest * 80.0f) < 1.0f);
        CHECK(half > whole + 10.0f && quarter > half + 10.0f && none > quarter + 10.0f);
    }
    DeleteFileW(still.c_str());

    // A loop of 0.2 s crossfades over two frames.
    ComPtr<ID3D11Device> device;
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
    const Staged &s = Remuxed(L"vp9-10bit.webm");
    if (s.ok && SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_VIDEO_SUPPORT, levels,
                                            (UINT)std::size(levels), D3D11_SDK_VERSION, &device, nullptr, nullptr))) {
        VideoPlayer player;
        std::wstring why;
        if (player.OpenHdr(s.path, device.Get(), 1.0, {VideoPlayer::kPq}, 5000, &why)) {
            CHECK(player.hdr() && player.width() == 320 && std::abs(player.crossfadeSeconds() - 2 / 30.0) < 0.002);
            bool blended = false;
            double latest = 0;
            // Played by the clock, as the lock screen plays it. The end of each time round is another video.exe's,
            // which starts while the first frames are already on show: the loop is watched until a seam it took
            // part in, for ten seconds at most, rather than for a number of frames it may not be there by.
            const ULONGLONG began = GetTickCount64();
            for (double t = 0; t < 10.0 && !(latest >= 0.4 && blended); t = (double)(GetTickCount64() - began) / 1000.0) {
                VideoPlayer::Frame f;
                bool changed = false;
                if (player.FrameAt(t, &f, &changed, false)) {
                    CHECK(f.hdr == VideoPlayer::kPq && f.luma && f.chroma);
                    latest = std::max(latest, f.time);
                    blended = blended || (f.from > 0.0f && f.fromLuma);
                }
                Sleep(2);
            }
            std::printf("  the loop: %.2f s of it shown in %llu ms, %s\n", latest, GetTickCount64() - began,
                        blended ? "its seam crossfaded" : "no seam crossfaded");
            CHECK(!player.failed() && latest >= 0.4 && blended);
        } else {
            std::printf("  skipped the loop: %ls\n", why.c_str());
        }
    }
    if (SUCCEEDED(co)) CoUninitialize();
}
