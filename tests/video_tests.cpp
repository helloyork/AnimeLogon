// video.exe, the sandboxed decoder of HDR video wallpapers (AV1 and VP9 of 10 bits), and its parent's
// side: what the parent believes of the child's report, the picture a tool makes of a frame, the
// child's refusal of a card that decodes nothing, and frames handed back where the card decodes.
#include <d3d11.h>
#include <windows.h>
#include <wrl/client.h>

#include <atomic>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

#include <tlhelp32.h>

#include "animelogon/paths.h"
#include "animelogon/pipepatience.h"
#include "animelogon/secure.h"
#include "animelogon/videohost.h"
#include "check.h"
#include "containers.h"
#include "hdrvideo.h"
#include "heldfile.h"

using Microsoft::WRL::ComPtr;
using namespace animelogon;
namespace ipc = video::ipc;
namespace fs = std::filesystem;

namespace {

ipc::Stream GoodStream() {
    ipc::Stream s;
    s.codec = ipc::kAv1;
    s.width = 3840;
    s.height = 2160;
    s.bitDepth = 10;
    s.hardware = 1;
    s.frameRate = 60;
    s.duration = 5;
    s.primaries = ipc::kPrimariesBt2020;
    s.transfer = ipc::kTransferPq;
    s.matrix = ipc::kMatrixBt2020;
    s.range = ipc::kRangeLimited;
    wcscpy_s(s.decoder, L"av1_d3d11va2");
    return s;
}

// A 2 x 2 P010 frame of one colour, laid out as a staging copy of it is: two rows of luma, then one
// row of chroma; every sample's ten bits at the top of its sixteen.
std::vector<uint8_t> Flat(int y, int u, int v) {
    std::vector<uint8_t> p(4 * 3);
    auto put = [&](size_t at, int value) {
        const uint16_t word = (uint16_t)(value << 6);
        p[at] = (uint8_t)word;
        p[at + 1] = (uint8_t)(word >> 8);
    };
    for (size_t i = 0; i < 4; ++i) put(i * 2, y);
    put(8, u);
    put(10, v);
    return p;
}

ComPtr<ID3D11Device> Device(D3D_DRIVER_TYPE type) {
    ComPtr<ID3D11Device> device;
    const D3D_FEATURE_LEVEL levels[]{D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
    D3D11CreateDevice(nullptr, type, nullptr, 0, levels, (UINT)std::size(levels), D3D11_SDK_VERSION, &device, nullptr, nullptr);
    return device;
}

// Waits until the child has read the stream, or failed.
video::Host::Step Opened(video::Host &host, std::wstring *why) {
    const ULONGLONG until = GetTickCount64() + 60000;
    video::Host::Step step;
    while ((step = host.Open(why)) == video::Host::Step::Waiting && GetTickCount64() < until) Sleep(5);
    return step;
}

// How many processes run the build's own video.exe now: those of this account, which are the tests'.
int DecodersRunning() {
    const std::wstring program = paths::ModuleDir() + L"video\\video.exe";
    int n = 0;
    const HANDLE all = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    PROCESSENTRY32W e{};
    e.dwSize = sizeof(e);
    for (BOOL more = Process32FirstW(all, &e); more; more = Process32NextW(all, &e)) {
        if (_wcsicmp(e.szExeFile, L"video.exe") != 0) continue;
        const HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, e.th32ProcessID);
        wchar_t image[1024]{};
        DWORD length = (DWORD)std::size(image);
        DWORD code = 0;
        // One that has ended but is still held open by somebody is not running.
        if (p && QueryFullProcessImageNameW(p, 0, image, &length) && _wcsicmp(image, program.c_str()) == 0 &&
            GetExitCodeProcess(p, &code) && code == STILL_ACTIVE)
            ++n;
        if (p) CloseHandle(p);
    }
    CloseHandle(all);
    return n;
}

}  // namespace

TEST(VideoStreamIsCheckedBeforeTexturesAreMadeForIt) {
    std::wstring why;
    CHECK(video::Acceptable(GoodStream(), &why));
    auto bad = [](auto change) {
        ipc::Stream s = GoodStream();
        change(s);
        std::wstring why;
        return !video::Acceptable(s, &why) && !why.empty();
    };
    CHECK(bad([](ipc::Stream &s) { s.codec = 0; }));
    CHECK(bad([](ipc::Stream &s) { s.codec = 3; }));
    CHECK(bad([](ipc::Stream &s) { s.bitDepth = 8; }));
    CHECK(bad([](ipc::Stream &s) { s.hardware = 0; }));
    CHECK(bad([](ipc::Stream &s) { s.width = 1921; }));
    CHECK(bad([](ipc::Stream &s) { s.height = 0; }));
    CHECK(bad([](ipc::Stream &s) { s.width = ipc::kMaxSide + 2; }));
    CHECK(bad([](ipc::Stream &s) { s.frameRate = std::nan(""); }));
    CHECK(bad([](ipc::Stream &s) { s.duration = -1; }));
    CHECK(bad([](ipc::Stream &s) { s.duration = ipc::kMaxSeconds + 1; }));
    CHECK(bad([](ipc::Stream &s) { s.duration = 1e300; }));
    CHECK(bad([](ipc::Stream &s) {
        s.mastering = 1;
        s.maxLuminance = INFINITY;
    }));
    CHECK(bad([](ipc::Stream &s) {
        for (wchar_t &c : s.decoder) c = L'x';
    }));
    // The largest frame either side takes is still taken.
    ipc::Stream big = GoodStream();
    big.width = big.height = ipc::kMaxSide;
    CHECK(video::Acceptable(big, &why));
}

// The decoder is given memory by the size of the picture: at least a quarter more than the most it was seen to take
// (an RTX 5080, AV1 of 10 bits), and for a small picture, or one whose size is not known, what it always had.
TEST(VideoDecoderHasMemoryForItsPicturesSize) {
    const auto megabytes = [](uint32_t w, uint32_t h) { return (double)(video::MemoryFor(w, h) >> 20); };
    CHECK(megabytes(0, 0) == 512 && megabytes(320, 180) == 512 && megabytes(1920, 1080) == 512);
    CHECK(megabytes(3840, 2160) >= 448 * 1.25);
    CHECK(megabytes(5120, 2160) >= 572 * 1.25);
    CHECK(megabytes(5120, 2880) >= 741 * 1.25);
    CHECK(megabytes(7680, 4320) >= 1546 * 1.25);
    CHECK(megabytes(ipc::kMaxSide, ipc::kMaxSide) > megabytes(7680, 4320));
    CHECK(megabytes(UINT32_MAX, UINT32_MAX) == megabytes(ipc::kMaxSide, ipc::kMaxSide));
}

// A child that has gone wrong may say anything of a frame. The parent counts the frames itself and keeps the
// rest within what a frame can be, so that no time or count the lock screen reckons with is the child's to choose.
TEST(VideoFramesAreHeldToWhatAFrameCanBe) {
    ipc::Frame said;
    said.number = 7;
    said.seconds = 0.2;
    said.loop = 1;
    said.milliseconds = 1.5f;
    const ipc::Frame kept = video::Believed(said, 7, 1);
    CHECK(kept.number == 7 && kept.seconds == 0.2 && kept.loop == 1 && kept.milliseconds == 1.5f);
    // Its count of the frames is not taken.
    for (int64_t number : {(int64_t)-40, (int64_t)0, INT64_MAX}) {
        said.number = number;
        CHECK(video::Believed(said, 7, 1).number == 7);
    }
    // A time is a number, from the stream's start to a day into it.
    for (double seconds : {std::nan(""), (double)INFINITY, -(double)INFINITY, -3.0}) {
        said.seconds = seconds;
        CHECK(video::Believed(said, 7, 1).seconds == 0);
    }
    said.seconds = 1e300;
    CHECK(video::Believed(said, 7, 1).seconds == ipc::kMaxSeconds);
    // The time rounds never go back, and there have never been more of them than frames.
    said.loop = 0;
    CHECK(video::Believed(said, 7, 3).loop == 3);
    said.loop = 0xFFFFFFFFu;
    CHECK(video::Believed(said, 7, 3).loop == 7);
    CHECK(video::Believed(said, 0, 0).loop == 0);
    CHECK(video::Believed(said, 0, 5).loop == 0);
    for (float milliseconds : {std::nanf(""), INFINITY, -1.0f}) {
        said.milliseconds = milliseconds;
        CHECK(video::Believed(said, 7, 1).milliseconds == 0);
    }
}

// Demuxing reads the child's packets from a pipe, which waits for as long as the child holds the other end
// and writes nothing. A read that has waited too long is given up; the time between reads does not count.
TEST(VideoPipeReadIsGivenUpWhenNothingComes) {
    HANDLE read = nullptr, write = nullptr;
    CHECK(CreatePipe(&read, &write, nullptr, 0));
    if (!read || !write) return;
    {
        // A read that has only just begun has not waited, whichever moment of the clock it began on. With an
        // hour to wait, however long a busy machine keeps this thread from running is not taken for it.
        video::Patience patience(read, 3600000);
        for (const ULONGLONG until = GetTickCount64() + 400; GetTickCount64() < until;) patience.Waits(true);
        patience.Waits(false);
        CHECK(!patience.RanOut());
    }
    // Should giving up not work here, a byte written later ends the read, and the test fails rather than waits.
    std::atomic<bool> done{false};
    std::thread rescue([&] {
        for (int i = 0; i < 200 && !done; ++i) Sleep(50);
        DWORD wrote = 0;
        if (!done) WriteFile(write, "z", 1, &wrote, nullptr);
    });
    {
        video::Patience patience(read, 500);
        char byte = 0;
        DWORD got = 0;
        CHECK(WriteFile(write, "a", 1, &got, nullptr));
        patience.Waits(true);
        CHECK(ReadFile(read, &byte, 1, &got, nullptr) && got == 1 && byte == 'a');
        patience.Waits(false);
        Sleep(800);
        CHECK(!patience.RanOut());
        const ULONGLONG began = GetTickCount64();
        patience.Waits(true);
        const bool came = ReadFile(read, &byte, 1, &got, nullptr) && got;
        const DWORD error = came ? ERROR_SUCCESS : GetLastError();
        patience.Waits(false);
        const ULONGLONG took = GetTickCount64() - began;
        // Not before its time; how long after is this machine's business (the rescue above ends it at the latest).
        CHECK(!came && error == ERROR_OPERATION_ABORTED);
        CHECK(patience.RanOut());
        CHECK(took >= 450);
    }
    done = true;
    rescue.join();
    CloseHandle(read);
    CloseHandle(write);
}

TEST(VideoExitCodesSayWhatTheyMean) {
    CHECK(video::ExitMeaning(ipc::kNoHardware).find(L"graphics card") != std::wstring::npos);
    CHECK(video::ExitMeaning(ipc::kNotSandboxed).find(L"sandbox") != std::wstring::npos);
    CHECK(video::ExitMeaning(0xC0000005).find(L"C0000005") != std::wstring::npos);
}

TEST(VideoPreviewToneMapsP010IntoSrgb) {
    ipc::Stream sdr = GoodStream();
    sdr.primaries = ipc::kPrimariesBt709;
    sdr.transfer = ipc::kTransferBt709;
    sdr.matrix = ipc::kMatrixBt709;
    auto first = [](const std::vector<uint8_t> &p010, const ipc::Stream &s) {
        const auto bgra = video::PreviewBgra(p010.data(), 4, 2, 2, s);
        return bgra.size() == 16 ? std::vector<int>{bgra[2], bgra[1], bgra[0]} : std::vector<int>{};
    };
    CHECK(first(Flat(64, 512, 512), sdr) == (std::vector<int>{0, 0, 0}));
    CHECK(first(Flat(940, 512, 512), sdr) == (std::vector<int>{255, 255, 255}));
    // PQ: 10000 cd/m2 is white, black is black, SDR white (203 cd/m2, PQ 0.5806) stays a light grey under
    // a 1000 cd/m2 mastering peak, and twice as much light is lighter still.
    const ipc::Stream pq = GoodStream();
    CHECK(first(Flat(940, 512, 512), pq) == (std::vector<int>{255, 255, 255}));
    CHECK(first(Flat(64, 512, 512), pq) == (std::vector<int>{0, 0, 0}));
    const auto grey = first(Flat(573, 512, 512), pq), lighter = first(Flat(627, 512, 512), pq);
    CHECK(grey.size() == 3 && lighter.size() == 3);
    if (grey.size() == 3 && lighter.size() == 3) {
        CHECK(grey[0] > 200 && grey[0] < 245);
        CHECK(std::abs(grey[0] - grey[1]) <= 1 && std::abs(grey[1] - grey[2]) <= 1);
        CHECK(lighter[0] > grey[0] && lighter[0] < 255);
    }
    // Nothing for a frame that does not fit what it is said to be.
    CHECK(video::PreviewBgra(nullptr, 4, 2, 2, pq).empty());
    CHECK(video::PreviewBgra(Flat(64, 512, 512).data(), 2, 2, 2, pq).empty());
}

// On Windows' software adapter, which has no video decoding, the child says so and ends with its own
// exit code -- the parent then shows its SDR copy -- and never decodes on the processor.
TEST(VideoDecoderEndsWithNoHardwareOnASoftwareAdapter) {
    LetContainersRead(paths::ModuleDir() + L"video");
    ComPtr<ID3D11Device> warp = Device(D3D_DRIVER_TYPE_WARP);
    CHECK(warp);
    if (!warp) return;
    const fs::path file = fs::temp_directory_path() / (L"al-video-" + std::to_wstring(GetCurrentProcessId()) + L".mp4");
    {
        HANDLE f = CreateFileW(file.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        DWORD wrote = 0;
        const char bytes[] = "not looked at: the card is refused first";
        CHECK(f != INVALID_HANDLE_VALUE && WriteFile(f, bytes, sizeof(bytes), &wrote, nullptr));
        if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
    }
    HANDLE f = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    CHECK(f != INVALID_HANDLE_VALUE);
    video::Host host;
    video::Options options;
    options.file = f;
    std::wstring why;
    if (!host.Start(warp.Get(), options, &why)) {
        std::printf("  skipped: the decoder's sandbox cannot start here (%ls)\n", why.c_str());
    } else {
        CHECK(Opened(host, &why) == video::Host::Step::Failed);
        host.Stop();
        CHECK(host.ExitCode() == (DWORD)ipc::kNoHardware);
        CHECK(why.find(L"software") != std::wstring::npos);
        ID3D11Texture2D *texture = nullptr;
        CHECK(!host.Acquire(0, &texture, nullptr));
    }
    CloseHandle(f);
    std::error_code ec;
    fs::remove(file, ec);
}

// Windows takes its time over video.exe, as it may while it starts. A parent that asked for it aside, as the
// lock screen does, is back at once and told to wait; it can let go of the child without waiting for it; and
// the lock screen's player gives up within the time it was given, saying that the child was not there yet, so
// that the screen shows the video's SDR copy or its still rather than nothing. The child that is kept runs
// once it is there, with what it was handed. It holds the build's own video.exe, which no other test can
// start while it does, so it runs with nothing beside it.
SERIAL_TEST(VideoDecoderStillBeingMadeHoldsNobody) {
    LetContainersRead(paths::ModuleDir() + L"video");
    ComPtr<ID3D11Device> warp = Device(D3D_DRIVER_TYPE_WARP);
    CHECK(warp);
    if (!warp) return;
    // Under the temporary folder's long name: the player opens only a plain path.
    wchar_t temp[MAX_PATH + 1]{}, longer[32768]{};
    GetTempPathW((DWORD)std::size(temp), temp);
    const DWORD n = GetLongPathNameW(temp, longer, (DWORD)std::size(longer));
    const fs::path file = fs::path(n && n < std::size(longer) ? longer : temp) / (L"al-video-aside-" + std::to_wstring(GetCurrentProcessId()) + L".mp4");
    {
        HANDLE f = CreateFileW(file.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        DWORD wrote = 0;
        const char bytes[] = "not looked at: the card is refused first";
        CHECK(f != INVALID_HANDLE_VALUE && WriteFile(f, bytes, sizeof(bytes), &wrote, nullptr));
        if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
    }
    HANDLE f = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    CHECK(f != INVALID_HANDLE_VALUE);
    video::Options options;
    options.file = f;
    std::wstring why;
    bool sandbox = false;
    {
        video::Host first;
        sandbox = first.Start(warp.Get(), options, &why);
        if (sandbox) Opened(first, &why);
    }
    if (!sandbox) {
        std::printf("  skipped: the decoder's sandbox cannot start here (%ls)\n", why.c_str());
    } else {
        options.aside = true;
        HeldFile held(paths::ModuleDir() + L"video\\video.exe");
        CHECK(held.held());
        video::Host kept, dropped;
        ULONGLONG before = GetTickCount64();
        CHECK(kept.Start(warp.Get(), options, &why));
        CHECK(dropped.Start(warp.Get(), options, &why));
        // Had they waited for video.exe, they would not be back before the holder lets go, after half a minute.
        // Making two sandboxes has itself taken seconds on a busy machine.
        CHECK(GetTickCount64() - before < 15000);
        CHECK(held.Wanted(10000));
        // Nothing of it is there, and nothing of it has failed.
        CHECK(kept.Arriving() && kept.Open(&why) == video::Host::Step::Waiting);
        CHECK(!kept.ProcessId() && kept.ExitCode() == STILL_ACTIVE && !kept.Ended() && kept.Error().empty());
        ID3D11Texture2D *texture = nullptr;
        CHECK(!kept.Acquire(0, &texture, nullptr));
        // Let go of while it is made, by being stopped or by going: nobody waits for Windows.
        before = GetTickCount64();
        dropped.Stop(0);
        {
            video::Host gone;
            CHECK(gone.Start(warp.Get(), options, &why) && gone.Arriving());
        }
        CHECK(GetTickCount64() - before < 15000);
        CHECK(!dropped.Arriving() && dropped.Open(&why) == video::Host::Step::Failed && dropped.ExitCode() == STILL_ACTIVE);
        // The lock screen's player, given 300 ms.
        {
            HdrVideo player;
            before = GetTickCount64();
            why.clear();
            CHECK(!player.Open(file.wstring(), warp.Get(), 0.0, {VideoPlayer::kPq}, 300, &why));
            CHECK(GetTickCount64() - before >= 300 && GetTickCount64() - before < 15000);
            if (why.find(L"still being started after 300 ms") == std::wstring::npos) std::printf("  the player: %ls\n", why.c_str());
            CHECK(why.find(L"still being started after 300 ms") != std::wstring::npos);
            before = GetTickCount64();
        }
        CHECK(GetTickCount64() - before < 15000);
        // The same as the thread that draws the screen has it, which does not wait at all: the player is back
        // with the video opening and has no frame of it, until the time it was given is over. One let go of
        // while its video is opening is not waited for either.
        {
            VideoPlayer gone, player;
            why.clear();
            CHECK(gone.BeginHdr(file.wstring(), warp.Get(), 0.0, {VideoPlayer::kPq}, 60000, &why));
            CHECK(player.BeginHdr(file.wstring(), warp.Get(), 0.0, {VideoPlayer::kPq}, 1500, &why));
            before = GetTickCount64();
            VideoPlayer::Frame frame;
            bool changed = false;
            int looks = 0;
            VideoPlayer::Arrival state = player.Arrive();
            for (; state == VideoPlayer::Arrival::Opening && GetTickCount64() - before < 15000; state = player.Arrive(), ++looks) {
                CHECK(player.hdr() && !player.failed() && !player.width());
                CHECK(!player.FrameAt(0.0, &frame, &changed));
                Sleep(10);
            }
            const ULONGLONG took = GetTickCount64() - before;
            if (!looks || took < 1000) std::printf("  the player not waited for: looked at %d time(s), failed after %llu ms\n", looks, took);
            CHECK(looks > 0 && took >= 1000 && took < 15000);
            CHECK(state == VideoPlayer::Arrival::Failed && player.failed());
            if (player.failure().find(L"still being started after 1500 ms") == std::wstring::npos) std::printf("  the player: %ls\n", player.failure().c_str());
            CHECK(player.failure().find(L"still being started after 1500 ms") != std::wstring::npos);
            CHECK(gone.Arrive() == VideoPlayer::Arrival::Opening);
            before = GetTickCount64();
        }
        CHECK(GetTickCount64() - before < 15000);
        // All of that while Windows held video.exe: none of them has run.
        CHECK(held.held() && DecodersRunning() == 0);
        held.Release();
        // The one kept is there now. On Windows' software adapter it says that nothing decodes there and ends:
        // it has read the command and written the status it was handed when it was made.
        CHECK(Opened(kept, &why) == video::Host::Step::Failed);
        CHECK(!kept.Arriving() && kept.ProcessId());
        kept.Stop();
        CHECK(kept.ExitCode() == (DWORD)ipc::kNoHardware);
        CHECK(why.find(L"software") != std::wstring::npos);
        // Those let go of are ended as they are made, without having run.
        bool none = false;
        for (const ULONGLONG until = GetTickCount64() + 10000; !(none = DecodersRunning() == 0) && GetTickCount64() < until;) Sleep(20);
        CHECK(none);
    }
    CloseHandle(f);
    // What was to be handed to those let go of is closed a moment after they are ended.
    std::error_code ec;
    for (int i = 0; i < 100 && !fs::remove(file, ec) && ec; ++i) Sleep(50);
}

// Where the card decodes AV1 and VP9 of 10 bits, the frames come back in order from the card, with the
// stream's colour and HDR10 metadata, and the child ends by itself at the end of the stream.
//
// The clips are tests/media/av1-10bit.mp4 and vp9-10bit.webm (ANIMELOGON_HDR_CLIPS can name another
// folder with the same two): six frames each of 320 x 180 at 30 a second, 10 bits, BT.2020 and PQ, the
// AV1 one with mastering display (max 1000 cd/m2, red 0.68, 0.32) and content light level (1000, 400) in
// its bitstream. Where there is no graphics card (CI's machines) the test says so and does nothing.
// FFmpeg makes them:
//   ffmpeg -f lavfi -i testsrc2=size=320x180:rate=30,format=yuv420p10le,setparams=color_primaries=bt2020:
//          color_trc=smpte2084:colorspace=bt2020nc:range=tv -frames:v 6 -c:v libsvtav1 -svtav1-params
//          "mastering-display=G(0.2650,0.6900)B(0.1500,0.0600)R(0.6800,0.3200)WP(0.3127,0.3290)L(1000.0,0.0001):
//          content-light=1000,400" av1-10bit.mp4
//   (the same input) -c:v libvpx-vp9 -profile:v 2 -pix_fmt yuv420p10le vp9-10bit.webm
TEST(VideoDecoderHandsBackFramesFromTheCard) {
    wchar_t clips[MAX_PATH]{};
    if (!GetEnvironmentVariableW(L"ANIMELOGON_HDR_CLIPS", clips, MAX_PATH)) wcscpy_s(clips, ANIMELOGON_HDR_CLIPS_DIR);
    // CMake writes the source folder with forward slashes; files are opened only by a plain Windows path.
    for (wchar_t &c : clips)
        if (c == L'/') c = L'\\';
    LetContainersRead(paths::ModuleDir() + L"video");
    ComPtr<ID3D11Device> device = Device(D3D_DRIVER_TYPE_HARDWARE);
    if (!device) {
        std::printf("  skipped: no graphics card here\n");
        return;
    }
    for (const wchar_t *name : {L"av1-10bit.mp4", L"vp9-10bit.webm"}) {
        const std::wstring path = std::wstring(clips) + L"\\" + name;
        std::wstring why;
        HANDLE f = secure::OpenPlainFile(path, &why);
        if (!f || f == INVALID_HANDLE_VALUE) std::printf("  %ls: %ls\n", path.c_str(), why.c_str());
        CHECK(f && f != INVALID_HANDLE_VALUE);
        if (!f || f == INVALID_HANDLE_VALUE) continue;
        video::Host host;
        video::Options options;
        options.file = f;
        if (!host.Start(device.Get(), options, &why)) {
            std::printf("  skipped: the decoder's sandbox cannot start here (%ls)\n", why.c_str());
            CloseHandle(f);
            return;
        }
        const video::Host::Step step = Opened(host, &why);
        if (step == video::Host::Step::Failed && host.ExitCode() == (DWORD)ipc::kNoHardware) {
            std::printf("  skipped %ls: %ls\n", name, why.c_str());
            CloseHandle(f);
            continue;
        }
        if (step != video::Host::Step::Opened) std::printf("  %ls: %ls\n", name, why.c_str());
        CHECK(step == video::Host::Step::Opened);
        if (step == video::Host::Step::Opened) {
            const ipc::Stream &s = host.Stream();
            const bool av1 = name[0] == L'a';
            CHECK(s.codec == (av1 ? ipc::kAv1 : ipc::kVp9));
            CHECK(s.width == 320 && s.height == 180 && s.bitDepth == 10 && s.hardware == 1);
            CHECK(s.primaries == ipc::kPrimariesBt2020 && s.transfer == ipc::kTransferPq && s.matrix == ipc::kMatrixBt2020);
            CHECK(s.range == ipc::kRangeLimited);
            CHECK(std::abs(s.frameRate - 30) < 0.01);
            // The AV1 clip carries HDR10 metadata in its bitstream; the VP9 one none.
            CHECK(s.mastering == (av1 ? 1u : 0u));
            if (av1) CHECK(std::abs(s.maxLuminance - 1000) < 0.01 && std::abs(s.display[0][0] - 0.68f) < 0.001 && s.maxCll == 1000 && s.maxFall == 400);
            int frames = 0;
            ipc::Frame frame;
            ID3D11Texture2D *texture = nullptr;
            while (host.Acquire(15000, &texture, &frame)) {
                D3D11_TEXTURE2D_DESC d{};
                texture->GetDesc(&d);
                CHECK(d.Format == DXGI_FORMAT_P010 && d.Width == 320 && d.Height == 180);
                CHECK(frame.number == frames);
                CHECK(std::abs(frame.seconds - frames / 30.0) < 0.002);
                texture->Release();
                host.Release();
                ++frames;
            }
            CHECK(frames == 6);
            CHECK(host.Ended());
            host.Stop();
            CHECK(host.ExitCode() == (DWORD)ipc::kDone);
        }
        CloseHandle(f);
    }
}

// Asked for no more than so many frames of a second of the video, the child hands over the first of each such part of a
// second, the same ones every time round: of 30 a second, every other one at 15, and at 20 two of every three.
TEST(VideoDecoderHandsOverNoMoreFramesThanAskedFor) {
    wchar_t clips[MAX_PATH]{};
    if (!GetEnvironmentVariableW(L"ANIMELOGON_HDR_CLIPS", clips, MAX_PATH)) wcscpy_s(clips, ANIMELOGON_HDR_CLIPS_DIR);
    for (wchar_t &c : clips)
        if (c == L'/') c = L'\\';
    LetContainersRead(paths::ModuleDir() + L"video");
    ComPtr<ID3D11Device> device = Device(D3D_DRIVER_TYPE_HARDWARE);
    if (!device) {
        std::printf("  skipped: no graphics card here\n");
        return;
    }
    std::wstring why;
    HANDLE f = secure::OpenPlainFile(std::wstring(clips) + L"\\vp9-10bit.webm", &why);
    CHECK(f && f != INVALID_HANDLE_VALUE);
    if (!f || f == INVALID_HANDLE_VALUE) return;
    {
        video::Host host;
        video::Options options;
        options.file = f;
        options.loop = true;
        if (!host.Start(device.Get(), options, &why) || Opened(host, &why) != video::Host::Step::Opened) {
            std::printf("  skipped: %ls\n", why.c_str());
            CloseHandle(f);
            return;
        }
        // The frames of the first whole time round after each word: those under way were decoded before it.
        const auto round = [&](double most) {
            host.SetMost(most);
            std::vector<int> of;
            ID3D11Texture2D *texture = nullptr;
            ipc::Frame frame;
            uint32_t began = UINT32_MAX;
            while (host.Acquire(15000, &texture, &frame)) {
                texture->Release();
                host.Release();
                if (began == UINT32_MAX) began = frame.loop;
                if (frame.loop > began + 2) break;
                if (frame.loop == began + 2) of.push_back((int)std::lround(frame.seconds * 30));
            }
            return of;
        };
        CHECK((round(15) == std::vector<int>{0, 2, 4}));
        CHECK((round(20) == std::vector<int>{0, 2, 3, 5}));
        CHECK((round(0) == std::vector<int>{0, 1, 2, 3, 4, 5}));
        host.Stop();
        CHECK(host.ExitCode() == (DWORD)ipc::kDone);
    }
    CloseHandle(f);
}

// A time round is told where to begin and end. Where no frame of the file begins in between, the child says so
// and ends: it would otherwise decode the file over and over, handing over nothing, for as long as it is left to.
TEST(VideoTimeRoundWithoutAFrameEndsTheDecoder) {
    wchar_t clips[MAX_PATH]{};
    if (!GetEnvironmentVariableW(L"ANIMELOGON_HDR_CLIPS", clips, MAX_PATH)) wcscpy_s(clips, ANIMELOGON_HDR_CLIPS_DIR);
    for (wchar_t &c : clips)
        if (c == L'/') c = L'\\';
    LetContainersRead(paths::ModuleDir() + L"video");
    ComPtr<ID3D11Device> device = Device(D3D_DRIVER_TYPE_HARDWARE);
    if (!device) {
        std::printf("  skipped: no graphics card here\n");
        return;
    }
    // The clip's six frames begin at 0, 0.033 ... 0.167 s and it ends at 0.2 s: none begins after 0.18 s, and none
    // from 0.11 s to 0.12 s.
    const double ranges[][2] = {{0.18, 0}, {0.11, 0.12}};
    for (const auto &range : ranges) {
        std::wstring why;
        HANDLE f = secure::OpenPlainFile(std::wstring(clips) + L"\\vp9-10bit.webm", &why);
        CHECK(f && f != INVALID_HANDLE_VALUE);
        if (!f || f == INVALID_HANDLE_VALUE) return;
        {
            video::Host host;
            video::Options options;
            options.file = f;
            options.loop = true;
            options.from = range[0];
            options.to = range[1];
            if (!host.Start(device.Get(), options, &why)) {
                std::printf("  skipped: the decoder's sandbox cannot start here (%ls)\n", why.c_str());
                CloseHandle(f);
                return;
            }
            const video::Host::Step step = Opened(host, &why);
            if (step == video::Host::Step::Failed && host.ExitCode() == (DWORD)ipc::kNoHardware) {
                std::printf("  skipped: %ls\n", why.c_str());
                CloseHandle(f);
                return;
            }
            // It ends by itself, whether before or after it has said what the stream is, and hands over no frame.
            bool handed = false;
            for (const ULONGLONG until = GetTickCount64() + 10000; host.ExitCode() == STILL_ACTIVE && !handed && GetTickCount64() < until;) {
                ID3D11Texture2D *texture = nullptr;
                ipc::Frame frame;
                if (step == video::Host::Step::Opened && host.Acquire(20, &texture, &frame)) {
                    handed = true;
                    texture->Release();
                    host.Release();
                } else {
                    Sleep(5);
                }
            }
            std::printf("  from %.2f to %.2f s: %ls\n", range[0], range[1], host.Error().c_str());
            CHECK(!handed);
            CHECK(host.ExitCode() == (DWORD)ipc::kFailed);
            CHECK(host.Error().find(L"no frame") != std::wstring::npos);
        }
        CloseHandle(f);
    }
}
