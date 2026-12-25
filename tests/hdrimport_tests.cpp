// HDR videos brought in by the settings app (config/src/hdrimport.h): their frames seen as an SDR display shows them,
// HDR videos told from others, one staged with what this machine needs beside it, the elevated helper adding that to
// an entry installed without it, and a theme with one going out as wallpaper.hdr.mp4 and coming back.
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "animelogon/bitmap.h"
#include "animelogon/i18n.h"
#include "animelogon/package.h"
#include "animelogon/paths.h"
#include "animelogon/secure.h"
#include "animelogon/settings.h"
#include "animelogon/text.h"
#include "animelogon/theme.h"
#include "animelogon/wallpaper.h"
#include "check.h"
#include "commit.h"
#include "containers.h"
#include "exporter.h"
#include "h264_fixture.h"
#include "hevc_fixture.h"
#include "hdrimport.h"
#include "hdrstage.h"
#include "hdrstream.h"
#include "mp4copy.h"
#include "remux.h"
#include "scratch.h"
#include "staging.h"
#include "store.h"

using namespace animelogon;

namespace {

std::wstring Clip(const wchar_t *name) {
    wchar_t clips[MAX_PATH]{};
    if (!GetEnvironmentVariableW(L"ANIMELOGON_HDR_CLIPS", clips, MAX_PATH)) wcscpy_s(clips, ANIMELOGON_HDR_CLIPS_DIR);
    std::wstring dir = clips;
    std::replace(dir.begin(), dir.end(), L'/', L'\\');
    return dir + L"\\" + name;
}

std::wstring Scratch() {
    wchar_t temp[MAX_PATH + 1], longer[32768];
    GetTempPathW(ARRAYSIZE(temp), temp);
    const DWORD n = GetLongPathNameW(temp, longer, ARRAYSIZE(longer));
    std::wstring dir = n && n < ARRAYSIZE(longer) ? longer : temp;
    while (!dir.empty() && dir.back() == L'\\') dir.pop_back();
    dir += L"\\animelogon-hdrimport-" + RandomHex(6);
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir;
}

std::vector<uint8_t> ReadAll(const std::wstring &path) {
    std::vector<uint8_t> bytes;
    secure::ReadFileBytes(path, &bytes, 64u << 20);
    return bytes;
}

bool Write(const std::wstring &path, const std::vector<uint8_t> &bytes) { return scratch::WriteFileBytes(path, bytes.data(), bytes.size()); }
bool Write(const std::wstring &path, const std::string &bytes) { return scratch::WriteFileBytes(path, bytes.data(), bytes.size()); }
bool Exists(const std::wstring &path) { return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES; }

std::wstring ImportDir(const std::wstring &scratch) {
    const std::wstring dir = scratch + L"\\AnimeLogon\\import\\" + RandomHex(6);
    paths::CreateDirectories(dir);
    return dir;
}

// video.exe demuxes in an AppContainer, which some CI runners cannot make: then these tests are skipped.
bool SandboxHere() {
    static int here = -1;
    if (here < 0) {
        LetContainersRead(paths::ModuleDir() + L"video");
        const std::wstring out = Scratch();
        HANDLE f = CreateFileW(Clip(L"vp9-10bit.webm").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        hdrstage::Result r;
        std::wstring why;
        here = f != INVALID_HANDLE_VALUE && hdrstage::Remux(f, L"vp9-10bit.webm", out + L"\\hdr.mp4", &r, &why);
        if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
        secure::RemoveTree(out);
    }
    if (!here) std::printf("  skipped: video.exe cannot demux here\n");
    return here == 1;
}

// A 10-bit PQ code value for `nits`, in limited range.
int PqCode(double nits) {
    const double m1 = 2610.0 / 16384, m2 = 2523.0 / 4096 * 128, c1 = 3424.0 / 4096, c2 = 2413.0 / 4096 * 32, c3 = 2392.0 / 4096 * 32;
    const double y = std::pow(nits / 10000.0, m1);
    const double e = std::pow((c1 + c2 * y) / (1 + c3 * y), m2);
    return (int)std::lround(64 + e * 876);
}

// The av1 clip staged by the importer, as the settings app stages one; `card` false takes the card for one that cannot
// decode it.
struct Imported {
    std::wstring dir;
    transcode::Result result;
};
Imported Import(const std::wstring &scratch, const wchar_t *clip, bool card) {
    Imported i;
    i.dir = ImportDir(scratch) + L"\\wallpaper";
    hdrimport::TakeTheCardForUnableToDecode(!card);
    std::atomic<bool> cancel{false};
    transcode::Source source;
    source.path = Clip(clip);
    i.result = hdrimport::Import(source, i.dir, L"Clip", cancel, nullptr);
    hdrimport::TakeTheCardForUnableToDecode(false);
    if (!i.result.ok) std::printf("  %ls: %ls\n", clip, i.result.error.c_str());
    return i;
}

}  // namespace

// The importer's still and SDR copy show an HDR frame as the lock screen draws it on an SDR display: black is black, the
// source's brightest is SDR white, grey stays grey, brighter light never comes out darker.
TEST(AnHdrFrameIsSeenAsTheLockScreenShowsItOnAnSdrDisplay) {
    const hdrimport::SdrPicture pq(HdrTransfer::Pq, false, 1000.0f);
    float rgb[3];
    pq.Rgb(64, 512, 512, rgb);
    CHECK(rgb[0] < 0.01f && rgb[1] < 0.01f && rgb[2] < 0.01f);
    pq.Rgb(PqCode(1000), 512, 512, rgb);
    CHECK(rgb[0] > 0.98f && rgb[1] > 0.98f && rgb[2] > 0.98f);
    pq.Rgb(940, 512, 512, rgb);  // past the source's brightest: held at white
    CHECK(rgb[0] > 0.98f && rgb[0] <= 1.0f);
    float last = -1;
    for (int y = 64; y <= 940; y += 4) {
        pq.Rgb(y, 512, 512, rgb);
        CHECK(std::abs(rgb[0] - rgb[1]) < 0.01f && std::abs(rgb[1] - rgb[2]) < 0.01f);
        CHECK(rgb[1] >= last - 0.002f);
        last = rgb[1];
    }
    // SDR white (203 nits) of a source that reaches only that far stays white.
    const hdrimport::SdrPicture dim(HdrTransfer::Pq, false, 203.0f);
    dim.Rgb(PqCode(203), 512, 512, rgb);
    CHECK(rgb[1] > 0.97f);
    // A saturated BT.2020 red is still red, within sRGB.
    pq.Rgb(PqCode(100), 512, 960, rgb);
    CHECK(rgb[0] > rgb[1] + 0.2f && rgb[0] > rgb[2] + 0.2f && rgb[1] >= 0.0f && rgb[0] <= 1.0f);
    // HLG at full signal is the 1000-nit display's peak, so white.
    const hdrimport::SdrPicture hlg(HdrTransfer::Hlg, false, 1000.0f);
    hlg.Rgb(940, 512, 512, rgb);
    CHECK(rgb[1] > 0.97f);

    // A P010 frame as B G R A, and as NV12 of half its size.
    const int w = 4, h = 2;
    const size_t pitch = w * 2;
    std::vector<uint16_t> luma(w * h), chroma(w * h / 2);
    for (int i = 0; i < w * h; ++i) luma[i] = (uint16_t)((i < w ? 64 : PqCode(1000)) << 6);
    for (uint16_t &c : chroma) c = 512 << 6;
    std::vector<uint8_t> bgra(w * h * 4);
    pq.Bgra((const uint8_t *)luma.data(), (const uint8_t *)chroma.data(), pitch, w, h, bgra.data());
    CHECK(bgra[0] <= 2 && bgra[3] == 255 && bgra[w * 4 + 1] >= 250 && bgra[w * 4 + 3] == 255);
    std::vector<uint8_t> nv12(2 * 1 * 3 / 2 + 2);
    pq.Nv12((const uint8_t *)luma.data(), (const uint8_t *)chroma.data(), pitch, w, h, nv12.data(), 2, 2);
    CHECK(nv12[0] <= 17 && nv12[2] >= 233 && nv12[4] >= 126 && nv12[4] <= 130);

    // How bright a source is taken to be: as the lock screen takes it.
    mp4copy::Colour c;
    CHECK(hdrimport::SourcePeak(c) == 1000.0f);
    c.lightLevel = true, c.maxCll = 600;
    CHECK(hdrimport::SourcePeak(c) == 600.0f);
    c.mastering = true, c.maxLuminance = 40000000;
    CHECK(hdrimport::SourcePeak(c) == 4000.0f);
    c.transfer = 18;
    CHECK(hdrimport::SourcePeak(c) == 1000.0f);
}

// AV1 and VP9 with PQ are HDR; H.264 is not, nor is anything read in place from a package.
TEST(TheImporterTellsHdrVideosFromOthers) {
    if (!SandboxHere()) return;
    transcode::Source s;
    s.path = Clip(L"av1-10bit.mp4");
    CHECK(hdrimport::Probe(s).kind == hdrimport::Kind::Hdr);
    s.path = Clip(L"vp9-10bit.webm");
    CHECK(hdrimport::Probe(s).kind == hdrimport::Kind::Hdr);
    const std::wstring scratch = Scratch();
    s.path = scratch + L"\\sdr.mp4";
    // The fixture hands back the file's bytes and leaves no file.
    const std::vector<uint8_t> h264 = h264fixture::VideoMp4(s.path);
    CHECK(!h264.empty() && Write(s.path, h264));
    const hdrimport::Probed sdr = hdrimport::Probe(s);
    CHECK(sdr.kind == hdrimport::Kind::Sdr && sdr.what.find(L"cannot be opened") == std::wstring::npos);
    s.path = Clip(L"av1-10bit.mp4");
    s.file = CreateFileW(s.path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    s.offset = 0;
    s.size = GetFileSize(s.file, nullptr);
    CHECK(hdrimport::Probe(s).kind == hdrimport::Kind::Sdr);
    CloseHandle(s.file);
    secure::RemoveTree(scratch);
}

// An HDR video that cannot be an HDR wallpaper says what to change about it, and leaves no hdr.mp4: it is not converted
// to SDR instead. The clips are made into such videos by the bytes that say so.
TEST(AnHdrVideoThatCannotBeKeptSaysWhatToChange) {
    if (!SandboxHere()) return;
    const std::wstring scratch = Scratch();
    const std::vector<uint8_t> av1 = ReadAll(Clip(L"av1-10bit.mp4")), vp9 = ReadAll(Clip(L"vp9-10bit.webm"));
    // Where `what` last is in `in`, past it.
    const auto after = [](const std::vector<uint8_t> &in, const std::string &what) {
        const auto at = std::find_end(in.begin(), in.end(), what.begin(), what.end(), [](uint8_t a, char b) { return a == (uint8_t)b; });
        CHECK(at != in.end());
        return (size_t)(at - in.begin()) + what.size();
    };
    const auto import = [&](std::vector<uint8_t> bytes, const wchar_t *name, size_t at, const std::vector<uint8_t> &with, std::wstring *dir) {
        CHECK(at + with.size() <= bytes.size());
        std::copy(with.begin(), with.end(), bytes.begin() + (ptrdiff_t)at);
        transcode::Source source;
        source.path = scratch + L"\\" + name;
        CHECK(Write(source.path, bytes));
        *dir = ImportDir(scratch) + L"\\wallpaper";
        std::atomic<bool> cancel{false};
        return hdrimport::Import(source, *dir, L"Clip", cancel, nullptr);
    };
    std::wstring dir;
    const auto refused = [&](const transcode::Result &r, const std::wstring &error) {
        if (r.ok || r.error != error) std::printf("  said: %ls\n", r.ok ? L"imported" : r.error.c_str());
        return !r.ok && r.error == error && !Exists(dir + L"\\hdr.mp4") && !Exists(dir + L"\\wallpaper.ini");
    };

    // mdhd's timescale eight times as fine: 240 pictures a second. Four times as fine, 120, is taken.
    CHECK(refused(import(av1, L"fast.mp4", after(av1, "mdhd") + 12, {0, 1, 0xE0, 0}, &dir), i18n::Tr("transcode.hdr.error.rate")));
    const transcode::Result quick = import(av1, L"quick.mp4", after(av1, "mdhd") + 12, {0, 0, 0xF0, 0}, &dir);
    if (!quick.ok) std::printf("  %ls\n", quick.error.c_str());
    CHECK(quick.ok && quick.info.frameRateDen && std::fabs((double)quick.info.frameRateNum / quick.info.frameRateDen - 120) < 0.1);
    // The sample entry's width, 321.
    CHECK(refused(import(av1, L"odd.mp4", after(av1, "av01") + 24, {0x01, 0x41}, &dir),
                  i18n::Tr("transcode.hdr.error.size", {{L"width", L"321"}, {L"height", L"180"}})));
    // After the VP9 key frame's sync code: 12 bits instead of 10, then BT.601's colours instead of BT.2020's.
    const size_t colours = after(vp9, "\x92\x49\x83\x42");
    CHECK(vp9[colours] == 0x50);
    CHECK(refused(import(vp9, L"twelve.webm", colours, {0xD0}, &dir), i18n::Tr("transcode.hdr.error.format")));
    CHECK(refused(import(vp9, L"colours.webm", colours, {0x10}, &dir), i18n::Tr("transcode.hdr.error.color")));
    // The last picture, 167 ms from the start, said to be shown with the first: no slip of a recorder's.
    CHECK(refused(import(vp9, L"back.webm", after(vp9, std::string("\x81\x00\xA7\x00", 4)) - 3, {0, 0}, &dir), i18n::Tr("transcode.hdr.error.times")));
    // A file cut short is broken, not of a kind to convert: what is wrong with it follows the general message.
    std::vector<uint8_t> cut(vp9.begin(), vp9.begin() + (ptrdiff_t)colours + 40);
    const transcode::Result broken = import(cut, L"cut.webm", 0, {}, &dir);
    CHECK(!broken.ok && broken.error.find(i18n::Tr("transcode.hdr.error.read")) == 0 && broken.error.size() > i18n::Tr("transcode.hdr.error.read").size());

    // A mastering display without its luminance does not keep a video out: it is left out of hdr.mp4.
    const std::string luminance("\x00\x03\xE8\x00\x00\x00\x00\x02", 8);
    CHECK(av1[after(av1, luminance.substr(1)) - 8] == 0);
    const transcode::Result dark = import(av1, L"dark.mp4", after(av1, luminance) - 8, std::vector<uint8_t>(8, 0), &dir);
    if (!dark.ok) std::printf("  %ls\n", dark.error.c_str());
    CHECK(dark.ok && HdrVideoOf(dark.info) == HdrTransfer::Pq);
    HANDLE f = CreateFileW((dir + L"\\hdr.mp4").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    mp4copy::Facts facts;
    std::wstring why;
    CHECK(f != INVALID_HANDLE_VALUE && mp4copy::CheckHdr(f, &facts, &why) && !facts.colour.mastering && facts.colour.maxCll == 1000);
    if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
    secure::RemoveTree(scratch);
}

// A picture given the time of the one before it, as some recorders do now and then, does not keep an HDR video out: it is
// shown right after that one, and none is left out. The clip's third picture is moved to its second's time, 33 ms.
TEST(AnHdrVideoWithTwoPicturesAtOneTimeIsImported) {
    if (!SandboxHere()) return;
    const std::wstring scratch = Scratch();
    std::vector<uint8_t> vp9 = ReadAll(Clip(L"vp9-10bit.webm"));
    const std::string third("\x81\x00\x43\x00", 4);
    const auto at = std::search(vp9.begin(), vp9.end(), third.begin(), third.end(), [](uint8_t a, char b) { return a == (uint8_t)b; });
    CHECK(at != vp9.end());
    if (at == vp9.end()) return;
    at[2] = 33;
    transcode::Source source;
    source.path = scratch + L"\\twice.webm";
    CHECK(Write(source.path, vp9));
    const std::wstring dir = ImportDir(scratch) + L"\\wallpaper";
    std::atomic<bool> cancel{false};
    const transcode::Result r = hdrimport::Import(source, dir, L"Clip", cancel, nullptr);
    if (!r.ok) std::printf("  %ls\n", r.error.c_str());
    CHECK(r.ok && HdrVideoOf(r.info) == HdrTransfer::Pq);
    HANDLE f = CreateFileW((dir + L"\\hdr.mp4").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    mp4copy::Facts facts;
    std::wstring why;
    CHECK(f != INVALID_HANDLE_VALUE && mp4copy::CheckHdr(f, &facts, &why) && facts.pictures == 6 && std::fabs(facts.seconds - 0.2) < 0.002);
    if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
    secure::RemoveTree(scratch);
}

// A HEVC video's encoder pads its picture to whole blocks -- this clip's 180 lines to 192, a graphics card's 1080 to
// 1088 -- and Windows' decoder says the padded size until it has decoded the first frame. The AV1 made of it has the
// picture's own. Where Windows has no HEVC decoder or the graphics card no AV1 encoder, there is nothing to convert.
TEST(AnHevcVideoItsEncoderPaddedBecomesAnHdrVideoOfItsOwnSize) {
    if (!SandboxHere()) return;
    const std::wstring scratch = Scratch();
    transcode::Source source;
    source.path = scratch + L"\\padded.mp4";
    CHECK(Write(source.path, std::vector<uint8_t>(std::begin(hevcfixture::kPadded), std::end(hevcfixture::kPadded))));
    if (hdrimport::Probe(source).kind != hdrimport::Kind::Hevc || !hdrimport::HasAv1Encoder()) {
        std::printf("  skipped: no HEVC decoder or no AV1 encoder here\n");
        secure::RemoveTree(scratch);
        return;
    }
    const std::wstring dir = ImportDir(scratch) + L"\\wallpaper";
    std::atomic<bool> cancel{false};
    const transcode::Result r = hdrimport::Import(source, dir, L"Clip", cancel, nullptr);
    if (r.error == i18n::Tr("transcode.hdr.error.hevc_decoder")) {
        std::printf("  skipped: no HEVC decoder here\n");
        secure::RemoveTree(scratch);
        return;
    }
    if (!r.ok) std::printf("  %ls\n", r.error.c_str());
    CHECK(r.ok && r.info.width == 320 && r.info.height == 180 && r.info.codec == HdrCodec::Av1 && HdrVideoOf(r.info) == HdrTransfer::Pq);
    HANDLE f = CreateFileW((dir + L"\\hdr.mp4").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    mp4copy::Facts facts;
    std::wstring why;
    CHECK(f != INVALID_HANDLE_VALUE && mp4copy::CheckHdr(f, &facts, &why) && facts.width == 320 && facts.height == 180 && facts.pictures == 6);
    if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
    secure::RemoveTree(scratch);
}

// Which pictures an HDR video may have, as the AV1 sequence header and the VP9 key frame say them, and which mastering
// displays an hdr.mp4 may name.
TEST(OnlyTenBitPicturesAndWholeMasteringDisplaysAreTaken) {
    hdrstream::av1::SequenceHeader a;
    a.bitDepth = 10, a.subsamplingX = a.subsamplingY = true;
    CHECK(hdrstream::av1::TenBit420(a));
    a.bitDepth = 8;
    CHECK(!hdrstream::av1::TenBit420(a));
    a.bitDepth = 10, a.profile = 1, a.subsamplingX = a.subsamplingY = false;
    CHECK(!hdrstream::av1::TenBit420(a));
    hdrstream::vp9::Frame v;
    v.profile = 2, v.bitDepth = 10;
    CHECK(hdrstream::vp9::TenBit420(v));
    v.bitDepth = 12;
    CHECK(!hdrstream::vp9::TenBit420(v));
    v.profile = 0, v.bitDepth = 8;
    CHECK(!hdrstream::vp9::TenBit420(v));

    mp4copy::Colour c;
    c.maxLuminance = 10000000, c.minLuminance = 1;
    CHECK(mp4copy::MasteringHolds(c));
    c.minLuminance = c.maxLuminance;
    CHECK(!mp4copy::MasteringHolds(c));
    c.maxLuminance = c.minLuminance = 0;
    CHECK(!mp4copy::MasteringHolds(c));
    c.maxLuminance = 100000001;
    CHECK(!mp4copy::MasteringHolds(c));
    c.maxLuminance = 10000000, c.display[1][0] = 50001;
    CHECK(!mp4copy::MasteringHolds(c));

    // Two pictures at one time end the file, and the writer says that is why.
    const std::wstring scratch = Scratch();
    {
        mp4copy::Writer w;
        CHECK(w.Open(scratch + L"\\repeat.mp4", mp4copy::Codec::Av1) && w.Add({1}, 0, 0, true) && w.Add({1}, 333333, 0, false) &&
              w.Add({1}, 333333, 0, false));
        std::wstring why;
        CHECK(!w.FinishHdr({1}, mp4copy::Colour{}, 320, 180, &why) && w.TimesRepeat() && !why.empty());
    }
    secure::RemoveTree(scratch);
}

// A machine without Media Foundation (Windows N without the Media Feature Pack) ends a process that calls into it. Taken
// for such a machine, an import says what converting any video says there, an HDR video included; a video only Media
// Foundation could tell apart is taken for SDR, with the reason for the log; and no AV1 encoder is found.
TEST(WithoutMediaFoundationAnImportSaysSo) {
    const std::wstring scratch = Scratch();
    transcode::Source sdr;
    sdr.path = scratch + L"\\sdr.mp4";
    const std::vector<uint8_t> h264 = h264fixture::VideoMp4(sdr.path);
    CHECK(!h264.empty() && Write(sdr.path, h264));
    // Media Foundation is there again when the test ends, however it ends.
    struct Absent {
        Absent() { transcode::TakeMediaFoundationForAbsent(true); }
        ~Absent() { transcode::TakeMediaFoundationForAbsent(false); }
    } absent;
    std::atomic<bool> cancel{false};
    transcode::Source hdr;
    hdr.path = Clip(L"av1-10bit.mp4");
    const std::wstring dir = ImportDir(scratch) + L"\\wallpaper";
    const transcode::Result r = hdrimport::Import(hdr, dir, L"Clip", cancel, nullptr);
    CHECK(!r.ok && r.error == i18n::Tr("transcode.error.no_mf"));
    CHECK(!Exists(dir + L"\\hdr.mp4") && !Exists(dir + L"\\wallpaper.ini"));
    const hdrimport::Probed p = hdrimport::Probe(sdr);
    CHECK(p.kind == hdrimport::Kind::Sdr && p.what.find(L"Media Foundation is missing") != std::wstring::npos);
    CHECK(!hdrimport::HasAv1Encoder());
    secure::RemoveTree(scratch);
}

// An HDR video becomes hdr.mp4 and wallpaper.ini saying so, with its still where it can be made; where the card cannot
// decode it, an SDR copy too, or else a warning saying what the lock screen shows instead. The elevated side takes
// either as it is staged.
TEST(AnHdrVideoIsStagedWithWhatThisMachineNeedsBesideIt) {
    if (!SandboxHere()) return;
    const std::wstring scratch = Scratch();
    scratch::PlainTarget t(scratch + L"\\data");
    int n = 0;
    for (const wchar_t *clip : {L"av1-10bit.mp4", L"vp9-10bit.webm"}) {
        for (bool card : {true, false}) {
            const Imported i = Import(scratch, clip, card);
            CHECK(i.result.ok);
            if (!i.result.ok) continue;
            const WallpaperInfo &info = i.result.info;
            CHECK(HdrVideoOf(info) == HdrTransfer::Pq && info.codec == (clip[0] == L'a' ? HdrCodec::Av1 : HdrCodec::Vp9));
            CHECK(info.width == 320 && info.height == 180 && !info.hasAudio);
            CHECK(Exists(i.dir + L"\\hdr.mp4") && Exists(i.dir + L"\\wallpaper.ini") && !Exists(i.dir + L"\\video.mp4"));
            CHECK(!Exists(i.dir + L"\\hevc.av1.mp4") && !Exists(i.dir + L"\\fallback.mp4.encoded.mp4"));
            if (Exists(i.dir + L"\\still.bmp")) {
                const std::vector<uint8_t> still = ReadAll(i.dir + L"\\still.bmp");
                CHECK(bitmap::IsCanonical(still.data(), still.size(), still.size()));
            }
            if (!card) {
                // The SDR copy, an H.264 video.mp4 of the same size; or, where Media Foundation cannot decode the
                // video either (no AV1 or VP9 extension), a warning.
                if (Exists(i.dir + L"\\fallback.mp4")) {
                    HANDLE f = CreateFileW((i.dir + L"\\fallback.mp4").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
                    int w = 0, h = 0;
                    std::wstring why;
                    CHECK(f != INVALID_HANDLE_VALUE && mp4copy::Check(f, &w, &h, &why) && w == 320 && h == 180);
                    if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
                    CHECK(i.result.warning.empty());
                } else {
                    std::printf("  %ls: no SDR copy here: %ls\n", clip, i.result.warning.c_str());
                    CHECK(!i.result.warning.empty());
                }
            } else {
                CHECK(!Exists(i.dir + L"\\fallback.mp4") || i.result.warning.empty());
            }
            const std::wstring staged = i.dir.substr(0, i.dir.size() - 10);  // without \wallpaper
            const std::wstring moved = ImportDir(scratch);
            RemoveDirectoryW(moved.c_str());
            CHECK(MoveFileW(i.dir.c_str(), moved.c_str()));
            CHECK(store::CommitWallpaper(t, Format(L"%016x", 0xb000 + ++n), moved) == commit::kOk);
            secure::RemoveTree(staged);
        }
    }
    secure::RemoveTree(scratch);
}

// Importing a theme whose HDR video is installed already uses the entry again, and adds to it the still and the SDR copy
// this machine made where the entry has none: never replacing one it has, never to an entry whose wallpaper.ini says
// another picture, and only once they pass the checks a new entry's pass.
TEST(AReimportAddsWhatAnInstalledHdrVideoLacksAndNothingElse) {
    if (!SandboxHere()) return;
    const std::wstring scratch = Scratch();
    const Imported i = Import(scratch, L"av1-10bit.mp4", true);
    CHECK(i.result.ok);
    if (!i.result.ok) {
        secure::RemoveTree(scratch);
        return;
    }
    const std::vector<uint8_t> hdr = ReadAll(i.dir + L"\\hdr.mp4");
    const WallpaperInfo good = i.result.info;
    std::vector<uint8_t> grey(320 * 180 * 4, 128), dark(320 * 180 * 4, 20);
    const std::vector<uint8_t> still = bitmap::Build(320, 180, grey.data(), grey.size());
    const std::vector<uint8_t> other = bitmap::Build(320, 180, dark.data(), dark.size());
    const auto stage = [&](const std::vector<std::pair<std::wstring, std::vector<uint8_t>>> &files) {
        const std::wstring dir = ImportDir(scratch);
        paths::CreateDirectories(dir + L"\\wallpaper");
        CHECK(Write(dir + L"\\wallpaper\\wallpaper.ini", ToUtf8(SerializeWallpaperInfo(good))));
        for (const auto &[name, bytes] : files) CHECK(Write(dir + L"\\wallpaper\\" + name, bytes));
        theme::Theme th;
        th.name = L"HDR";
        th.wallpaper = theme::kHdrVideoWallpaper;
        CHECK(Write(dir + L"\\theme.xml", theme::Normalize(th)));
        return dir;
    };
    scratch::PlainTarget t(scratch + L"\\data");
    store::PackageResult first;
    CHECK(store::CommitPackage(t, stage({{L"hdr.mp4", hdr}}), &first) == commit::kOk && !first.wallpaperReused);
    const std::wstring entry = store::In(t, WallpaperDir(first.wallpaperId));
    CHECK(Exists(entry + L"\\hdr.mp4") && !Exists(entry + L"\\still.bmp") && !Exists(entry + L"\\fallback.mp4"));

    // A still that is not of the video's size refuses the whole import, and adds nothing.
    std::vector<uint8_t> tinyPixels(16 * 9 * 4, 128);
    const std::vector<uint8_t> tiny = bitmap::Build(16, 9, tinyPixels.data(), tinyPixels.size());
    CHECK(store::CommitPackage(t, stage({{L"hdr.mp4", hdr}, {L"still.bmp", tiny}}), nullptr) != commit::kOk);
    CHECK(!Exists(entry + L"\\still.bmp"));
    // Nor does an SDR copy that is not H.264.
    CHECK(store::CommitPackage(t, stage({{L"hdr.mp4", hdr}, {L"fallback.mp4", hdr}}), nullptr) != commit::kOk);
    CHECK(!Exists(entry + L"\\fallback.mp4"));

    // The still it lacks is added.
    store::PackageResult again;
    CHECK(store::CommitPackage(t, stage({{L"hdr.mp4", hdr}, {L"still.bmp", still}}), &again) == commit::kOk);
    CHECK(again.wallpaperReused && again.wallpaperId == first.wallpaperId);
    CHECK(ReadAll(entry + L"\\still.bmp") == still);
    // Another is not put in its place.
    CHECK(store::CommitPackage(t, stage({{L"hdr.mp4", hdr}, {L"still.bmp", other}}), &again) == commit::kOk && again.wallpaperReused);
    CHECK(ReadAll(entry + L"\\still.bmp") == still);

    // An entry whose wallpaper.ini says another size gets nothing, though its hash is the video's.
    scratch::PlainTarget u(scratch + L"\\data2");
    store::PackageResult bare;
    CHECK(store::CommitPackage(u, stage({{L"hdr.mp4", hdr}}), &bare) == commit::kOk);
    WallpaperInfo installed;
    std::wstring why;
    CHECK(ParseWallpaperInfo(FromUtf8(scratch::ReadText(store::In(u, WallpaperInfoPath(bare.wallpaperId)), 1 << 16)), &installed, &why));
    installed.width = 640;
    CHECK(Write(store::In(u, WallpaperInfoPath(bare.wallpaperId)), ToUtf8(SerializeWallpaperInfo(installed))));
    store::PackageResult refused;
    CHECK(store::CommitPackage(u, stage({{L"hdr.mp4", hdr}, {L"still.bmp", still}}), &refused) == commit::kOk);
    CHECK(refused.wallpaperReused && !Exists(store::In(u, WallpaperDir(bare.wallpaperId)) + L"\\still.bmp"));
    secure::RemoveTree(scratch);
}

// A theme showing an HDR video is exported with its hdr.mp4 as wallpaper.hdr.mp4 -- never its still or SDR copy --
// and imported again as the same wallpaper. With sound, the package's MP4 carries the AV1 track and AAC, and
// importing it gives back the same hdr.mp4.
TEST(AThemeWithAnHdrVideoGoesOutAsWallpaperHdrMp4AndComesBack) {
    if (!SandboxHere()) return;
    const std::wstring scratch = Scratch();
    const Imported i = Import(scratch, L"av1-10bit.mp4", true);
    CHECK(i.result.ok);
    if (!i.result.ok) {
        secure::RemoveTree(scratch);
        return;
    }
    const std::vector<uint8_t> hdr = ReadAll(i.dir + L"\\hdr.mp4");
    std::vector<uint8_t> grey(320 * 180 * 4, 128);
    const std::vector<uint8_t> still = bitmap::Build(320, 180, grey.data(), grey.size());
    const std::wstring dir = ImportDir(scratch);
    paths::CreateDirectories(dir + L"\\wallpaper");
    CHECK(Write(dir + L"\\wallpaper\\wallpaper.ini", ToUtf8(SerializeWallpaperInfo(i.result.info))));
    CHECK(Write(dir + L"\\wallpaper\\hdr.mp4", hdr));
    CHECK(Write(dir + L"\\wallpaper\\still.bmp", still));
    theme::Theme th;
    th.name = L"HDR";
    th.wallpaper = theme::kHdrVideoWallpaper;
    CHECK(Write(dir + L"\\theme.xml", theme::Normalize(th)));
    scratch::PlainTarget t(scratch + L"\\data");
    store::PackageResult installed;
    CHECK(store::CommitPackage(t, dir, &installed) == commit::kOk);

    std::vector<package::Item> items;
    std::wstring error;
    const std::wstring work = scratch + L"\\work";
    CreateDirectoryW(work.c_str(), nullptr);
    CHECK(exporter::Build(installed.themeId, Settings{}, scratch::ScratchStore(t), work, &items, &error));
    bool named = false;
    for (const package::Item &item : items) {
        CHECK(item.name != "still.bmp" && item.name != "fallback.mp4" && item.name != "wallpaper.mp4");
        if (item.name == "wallpaper.hdr.mp4") named = true;
        if (item.name == "theme.xml") CHECK(std::string(item.bytes.begin(), item.bytes.end()).find("format=\"5\"") != std::string::npos);
    }
    CHECK(named);
    const std::wstring file = scratch + L"\\hdr.altheme";
    CHECK(package::Write(items, file, &error));

    std::atomic<bool> cancel{false};
    const std::wstring back = ImportDir(scratch);
    const staging::Result staged = staging::Package(file, back, cancel, nullptr);
    CHECK(staged.ok);
    CHECK(ReadAll(back + L"\\wallpaper\\hdr.mp4") == hdr && !Exists(back + L"\\wallpaper.hdr.mp4"));
    CHECK(scratch::ReadText(back + L"\\theme.xml", 1 << 20).find("wallpaper.hdr.mp4") != std::string::npos);
    // Only tried, nothing is made of it for this machine, even where the card cannot decode it; in the child as here.
    hdrimport::TakeTheCardForUnableToDecode(true);
    const std::wstring tried = ImportDir(scratch);
    CHECK(staging::Readable(file, tried, cancel).ok && ReadAll(tried + L"\\wallpaper\\hdr.mp4") == hdr);
    CHECK(!Exists(tried + L"\\wallpaper\\still.bmp") && !Exists(tried + L"\\wallpaper\\fallback.mp4"));
    hdrimport::TakeTheCardForUnableToDecode(false);
    transcode::Source whole;
    whole.path = tried + L"\\wallpaper\\hdr.mp4";
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    const std::wstring apart = ImportDir(scratch) + L"\\wallpaper";
    CHECK(transcode::RunApart(whole, apart, L"HDR", cancel, nullptr, self, true, false).ok && Exists(apart + L"\\hdr.mp4") && !Exists(apart + L"\\still.bmp"));
    store::PackageResult second;
    CHECK(store::CommitPackage(t, back, &second) == commit::kOk && second.wallpaperReused && second.wallpaperId == installed.wallpaperId);

    // With sound: the package's MP4 holds the AV1 track as it is and the sound, and gives back the same hdr.mp4.
    std::vector<uint8_t> wav(44 + 48000 * 4 / 5, 0);
    const uint8_t header[44] = {'R', 'I', 'F', 'F', 0, 0, 0, 0, 'W', 'A', 'V', 'E', 'f', 'm', 't', ' ', 16, 0, 0, 0, 1, 0, 2, 0,
                                0x80, 0xBB, 0, 0, 0, 0xEE, 2, 0, 4, 0, 16, 0, 'd', 'a', 't', 'a', 0, 0, 0, 0};
    memcpy(wav.data(), header, sizeof(header));
    const uint32_t data = (uint32_t)(wav.size() - 44), riff = data + 36;
    memcpy(&wav[4], &riff, 4);
    memcpy(&wav[40], &data, 4);
    for (size_t s = 44; s + 1 < wav.size(); s += 2) {
        const int16_t v = (int16_t)(8000 * std::sin((s - 44) / 4 * 2 * 3.14159265 * 440 / 48000));
        memcpy(&wav[s], &v, 2);
    }
    CHECK(Write(scratch + L"\\audio.wav", wav));
    const std::wstring withSound = scratch + L"\\wallpaper.hdr.mp4";
    std::wstring why;
    const remux::Status muxed = remux::WithSound(i.dir + L"\\hdr.mp4", scratch + L"\\audio.wav", withSound, &why);
    if (muxed == remux::Status::NoMediaFoundation) {
        std::printf("  no AAC encoder here\n");
    } else {
        CHECK(muxed == remux::Status::Ok);
        const Imported j = [&] {
            Imported k;
            k.dir = ImportDir(scratch) + L"\\wallpaper";
            transcode::Source source;
            source.path = withSound;
            k.result = hdrimport::Import(source, k.dir, L"Clip", cancel, nullptr);
            return k;
        }();
        CHECK(j.result.ok && j.result.info.hasAudio && Exists(j.dir + L"\\audio.wav"));
        CHECK(ReadAll(j.dir + L"\\hdr.mp4") == hdr);
    }

    // A package naming wallpaper.hdr.mp4 that is no video at all is refused.
    std::vector<package::Item> junk = {{"theme.xml", L"", {}}, {"wallpaper.hdr.mp4", L"", std::vector<uint8_t>(4096, 'x')}};
    const std::string xml = theme::Normalize(th);
    junk[0].bytes.assign(xml.begin(), xml.end());
    CHECK(package::Write(junk, scratch + L"\\junk.altheme", &error));
    CHECK(!staging::Package(scratch + L"\\junk.altheme", ImportDir(scratch), cancel, nullptr).ok);
    secure::RemoveTree(scratch);
}
