// Web wallpapers: the web.pak format, and web.exe drawing a page in the sandbox -- frames through
// the shared textures, the wallpaper's properties, a click, its clickable regions and its sound.
#include "check.h"
#include "containers.h"

#include <aclapi.h>
#include <audiopolicy.h>
#include <d3d11.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>

#include "animelogon/bitmap.h"
#include "animelogon/webhost.h"
#include "animelogon/webpak.h"

using namespace animelogon;
using Microsoft::WRL::ComPtr;

namespace {

std::wstring TempDir(const wchar_t *name) {
    wchar_t base[MAX_PATH]{};
    GetTempPathW(MAX_PATH, base);
    const std::wstring dir = std::wstring(base) + L"animelogon-" + name + L"-" + std::to_wstring(GetCurrentProcessId());
    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
    std::filesystem::create_directories(dir);
    return dir;
}

void Put(const std::wstring &path, const std::string &bytes) {
    std::filesystem::create_directories(std::filesystem::path(path).parent_path());
    std::ofstream(path, std::ios::binary) << bytes;
}

HANDLE OpenRead(const std::wstring &path) {
    return CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
}

// A pack written by hand: header, then `index` as given, then `data`.
std::wstring Forged(const std::wstring &dir, uint32_t count, const std::string &index, const std::string &data, uint32_t version = 1) {
    std::string bytes(webpak::kMagic, webpak::kMagic + 8);
    const uint64_t indexBytes = index.size(), zero = 0;
    bytes.append((const char *)&version, 4);
    bytes.append((const char *)&count, 4);
    bytes.append((const char *)&indexBytes, 8);
    bytes.append((const char *)&zero, 8);
    bytes += index + data;
    const std::wstring path = dir + L"\\forged.pak";
    Put(path, bytes);
    return path;
}

std::string IndexEntry(const std::string &path, uint64_t size) {
    const uint16_t n = (uint16_t)path.size();
    std::string e((const char *)&n, 2);
    e += path;
    e.append((const char *)&size, 8);
    return e;
}

bool ReadsAsPack(const std::wstring &path) {
    HANDLE h = OpenRead(path);
    webpak::Index index;
    std::wstring why;
    const bool ok = h != INVALID_HANDLE_VALUE && webpak::ReadIndex(h, &index, &why);
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    return ok;
}

}  // namespace

TEST(WebRuntimeIsBesideTheProgramOrOnTheLibrarysDrive) {
    const std::wstring installed = L"C:\\Program Files\\AnimeLogon";
    // The library in ProgramData: the runtime is with the programs.
    CHECK(web::ProgramFor(installed + L"\\", installed, L"") == installed + L"\\web\\web.exe");
    // On a drive of its own: the runtime is there, for the installed programs only.
    CHECK(web::ProgramFor(L"c:\\program files\\animelogon\\", installed, L"D:\\AnimeLogon") == L"D:\\AnimeLogon\\web\\web.exe");
    CHECK(web::ProgramFor(L"E:\\build\\", installed, L"D:\\AnimeLogon") == L"E:\\build\\web\\web.exe");
    CHECK(web::ProgramFor(L"E:\\build\\", L"", L"") == L"E:\\build\\web\\web.exe");
}

TEST(WebPakPathsAreOnlyWhatWindowsKeepsAsFiles) {
    CHECK(webpak::IsPath("index.html"));
    CHECK(webpak::IsPath("js/lib/spine-webgl.js"));
    CHECK(webpak::IsPath(u8"音乐/主题 曲.ogg"));
    for (const char *bad : {"", "/index.html", "a//b", "a/", "../x", "a/../b", "./a", "a\\b", "c:x", "con", "lpt3.txt", "aux.js",
                            "a/nul", "x.", "x ", "a?b", "a*b", "a\"b", "a<b", "a|b", "a\x01"})
        CHECK(!webpak::IsPath(bad));
    CHECK(webpak::IsPath("console.js"));  // only the whole name is a device's
    CHECK(webpak::IsPath("com10.txt"));
    CHECK(!webpak::IsPath(std::string(513, 'a')));
    CHECK(!webpak::IsPath("\xff\xfe.js"));  // not UTF-8
    CHECK(webpak::Key("JS/App.JS") == webpak::Key("js/app.js"));
    CHECK(webpak::Key(u8"Ä.js") == webpak::Key(u8"ä.js"));
}

TEST(WebPakHoldsAFolderAndFindsItsFilesWhateverTheirCase) {
    const std::wstring dir = TempDir(L"webpak"), folder = dir + L"\\wallpaper";
    Put(folder + L"\\index.html", "<html><head></head><body>hi</body></html>");
    Put(folder + L"\\js\\App.js", "console.log(1)");
    Put(folder + L"\\empty.txt", "");
    std::string big(300000, 'x');
    for (size_t i = 0; i < big.size(); ++i) big[i] = (char)(i * 7);
    Put(folder + L"\\media\\clip.webm", big);
    webpak::Index made, read;
    std::wstring why;
    CHECK(webpak::Pack(folder, dir + L"\\web.pak", &made, &why));
    CHECK(made.entries.size() == 4);
    HANDLE h = OpenRead(dir + L"\\web.pak");
    CHECK(h != INVALID_HANDLE_VALUE);
    CHECK(webpak::ReadIndex(h, &read, &why));
    CHECK(read.entries.size() == 4 && read.bytes == made.bytes);
    const webpak::Entry *app = webpak::Find(read, "JS/app.JS");
    CHECK(app && app->path == "js/App.js" && app->size == 14);
    CHECK(!webpak::Find(read, "js/missing.js") && !webpak::Find(read, "../index.html"));
    const webpak::Entry *clip = webpak::Find(read, "media/clip.webm");
    CHECK(clip && clip->size == big.size());
    if (clip) {
        // Any part, read where it lies.
        std::string part(1000, '\0');
        uint32_t got = 0;
        CHECK(webpak::ReadAt(h, clip->offset + 123456, part.data(), 1000, &got) && got == 1000);
        CHECK(part == big.substr(123456, 1000));
    }
    const webpak::Entry *empty = webpak::Find(read, "empty.txt");
    CHECK(empty && empty->size == 0);
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
}

TEST(WebPakRefusesWhatItCannotHold) {
    const std::wstring dir = TempDir(L"webpak-refuse");
    std::wstring why;
    // No files.
    std::filesystem::create_directories(dir + L"\\nothing");
    CHECK(!webpak::Pack(dir + L"\\nothing", dir + L"\\a.pak", nullptr, &why));
    // A link inside.
    Put(dir + L"\\linked\\index.html", "x");
    std::filesystem::create_directories(dir + L"\\target");
    const bool linked = CreateSymbolicLinkW((dir + L"\\linked\\elsewhere").c_str(), (dir + L"\\target").c_str(),
                                            SYMBOLIC_LINK_FLAG_DIRECTORY | SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE) != 0;
    if (linked) {
        why.clear();
        CHECK(!webpak::Pack(dir + L"\\linked", dir + L"\\b.pak", nullptr, &why) && why.find(L"link") != std::wstring::npos);
    } else {
        std::printf("  (symbolic links cannot be made here; the link case is not checked)\n");
    }
    // Folders kMaxDepth deep hold a file it keeps; one more, and the folder is refused.
    std::wstring deep = dir + L"\\deep";
    for (int i = 0; i < webpak::kMaxDepth; ++i) deep += L"\\d";
    Put(deep + L"\\index.html", "x");
    CHECK(webpak::Pack(dir + L"\\deep", dir + L"\\c.pak", nullptr, &why));
    Put(deep + L"\\d\\index.html", "x");
    why.clear();
    CHECK(!webpak::Pack(dir + L"\\deep", dir + L"\\d.pak", nullptr, &why) && why.find(L"deeper") != std::wstring::npos);
    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
}

TEST(WebPakIndexIsReadAsUntrusted) {
    const std::wstring dir = TempDir(L"webpak-forged");
    const std::string a = IndexEntry("a.js", 3), b = IndexEntry("b.js", 2);
    CHECK(ReadsAsPack(Forged(dir, 2, a + b, "aaabb")));
    CHECK(!ReadsAsPack(Forged(dir, 2, a + b, "aaabbX")));           // longer than its index says
    CHECK(!ReadsAsPack(Forged(dir, 2, a + b, "aaab")));             // shorter
    CHECK(!ReadsAsPack(Forged(dir, 2, b + a, "bbaaa")));            // out of order
    CHECK(!ReadsAsPack(Forged(dir, 2, a + IndexEntry("A.JS", 2), "aaabb")));  // the same file twice
    CHECK(!ReadsAsPack(Forged(dir, 1, IndexEntry("../x.js", 1), "x")));
    CHECK(!ReadsAsPack(Forged(dir, 1, IndexEntry("a.js", 1ull << 40), "x")));  // a size past the end
    CHECK(!ReadsAsPack(Forged(dir, 3, a + b, "aaabb")));            // more files than the index holds
    CHECK(!ReadsAsPack(Forged(dir, 2, a + b, "aaabb", 2)));         // another version
    CHECK(!ReadsAsPack(Forged(dir, 0, "", "")));
    std::string cut = a + b;
    cut.pop_back();
    CHECK(!ReadsAsPack(Forged(dir, 2, cut, "aaabb")));
    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
}

// web.exe --warm, which the installer runs once: it reads its runtime through and ends by itself,
// starting nothing of Chromium -- with or without the runtime beside it.
TEST(WebExeWarmsItsRuntimeAndEnds) {
    const std::wstring program = web::Program();
    CHECK(GetFileAttributesW(program.c_str()) != INVALID_FILE_ATTRIBUTES);
    std::wstring line = L"\"" + program + L"\" --warm";
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    // In a job of its own, which counts every process started in it.
    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    CHECK(job && CreateProcessW(program.c_str(), line.data(), nullptr, nullptr, FALSE, CREATE_SUSPENDED, nullptr, nullptr, &si, &pi));
    if (!pi.hProcess) return;
    CHECK(AssignProcessToJobObject(job, pi.hProcess));
    const ULONGLONG start = GetTickCount64();
    ResumeThread(pi.hThread);
    CHECK(WaitForSingleObject(pi.hProcess, 60000) == WAIT_OBJECT_0);
    DWORD code = 1;
    CHECK(GetExitCodeProcess(pi.hProcess, &code) && code == 0);
    std::printf("  web.exe --warm took %llu ms\n", GetTickCount64() - start);
    // Chromium would have started its GPU and renderer processes.
    JOBOBJECT_BASIC_ACCOUNTING_INFORMATION accounting{};
    CHECK(QueryInformationJobObject(job, JobObjectBasicAccountingInformation, &accounting, sizeof(accounting), nullptr));
    CHECK(accounting.TotalProcesses == 1);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    CloseHandle(job);
}

// A sine of `hz` at `db` decibels below full scale, `count` samples at `rate`.
std::vector<float> Tone(float hz, float db, size_t count, float rate) {
    std::vector<float> out(count);
    const double amplitude = std::pow(10.0, db / 20.0);
    for (size_t i = 0; i < count; ++i) out[i] = (float)(amplitude * std::sin(2.0 * 3.14159265358979323846 * hz * (double)i / rate));
    return out;
}

// What a page hears of a sound, on the logon screen and in the settings app's previews alike, as
// Wallpaper Engine gives it: the left channel's 64 levels then the right's, each as loud as the sound
// is now with nothing carried over, and given at most every 31 ms.
TEST(WebPageHearsEachChannelAsWallpaperEngineGivesIt) {
    constexpr size_t half = web::kSpectrumBands / 2;
    float levels[web::kSpectrumBands];
    const std::vector<float> silence(web::kHearingSamples, 0.0f);
    // A tone the test played Wallpaper Engine, at -12 dBFS: the level it lit most, and how much. The
    // same tone here lights the same level about as much -- the table reads songs as loud as
    // Wallpaper Engine does, which puts single tones a little above it.
    struct Measured { float hz; size_t band; float level; };
    for (const Measured m : {Measured{93.75f, 3, 0.608f}, Measured{1000.0f, 32, 1.312f}, Measured{2000.0f, 38, 2.912f},
                             Measured{8000.0f, 54, 10.046f}, Measured{13000.0f, 62, 11.859f}}) {
        web::Hearing hearing;
        const std::vector<float> tone = Tone(m.hz, -12.0f, 48000, 48000.0f);
        CHECK(hearing.Hear(tone.data(), silence.data(), web::kHearingSamples, 48000.0f, 1000, levels));
        const size_t loudest = (size_t)(std::max_element(levels, levels + half) - levels);
        std::printf("  %.0f Hz: level %zu %.3f, Wallpaper Engine's %zu %.3f\n", m.hz, loudest, levels[loudest], m.band, m.level);
        CHECK(loudest == m.band);
        CHECK(levels[loudest] > m.level * 0.8f && levels[loudest] < m.level * 1.25f);
        // Only the left channel played: the right half hears nothing.
        CHECK(std::all_of(levels + half, levels + web::kSpectrumBands, [](float v) { return v == 0.0f; }));
    }
    // As loud as the sound: half the amplitude, half the level, and the right channel on its own.
    web::Hearing hearing;
    const std::vector<float> loud = Tone(1000.0f, -12.0f, 4800, 48000.0f), quiet = Tone(1000.0f, -18.0206f, 4800, 48000.0f);
    CHECK(hearing.Hear(loud.data(), quiet.data(), loud.size(), 48000.0f, 1000, levels));
    CHECK(std::fabs(levels[half + 32] * 2.0f - levels[32]) < levels[32] * 0.001f);
    // Silence is nothing at all, at once: no level falls slowly from what it was.
    std::fill(levels, levels + web::kSpectrumBands, -1.0f);
    CHECK(!hearing.Hear(silence.data(), silence.data(), silence.size(), 48000.0f, 1030, levels));
    CHECK(levels[0] == -1.0f);
    CHECK(hearing.Hear(silence.data(), silence.data(), silence.size(), 48000.0f, 1031, levels));
    CHECK(std::all_of(levels, levels + web::kSpectrumBands, [](float v) { return v == 0.0f; }));
    // Nothing to hear at all -- no device -- is silence too.
    std::fill(levels, levels + web::kSpectrumBands, -1.0f);
    CHECK(hearing.Hear(nullptr, nullptr, 0, 0.0f, 1062, levels));
    CHECK(std::all_of(levels, levels + web::kSpectrumBands, [](float v) { return v == 0.0f; }));
    // A device at 44.1 kHz: a tone lights the level it would at 48 kHz.
    const std::vector<float> cd = Tone(2000.0f, -12.0f, 4410, 44100.0f);
    CHECK(hearing.Hear(cd.data(), cd.data(), cd.size(), 44100.0f, 1100, levels));
    CHECK(std::max_element(levels, levels + half) - levels == 38);
    CHECK(levels[38] > 2.912f * 0.8f && levels[38] < 2.912f * 1.25f && levels[half + 38] == levels[38]);
}

// The sound ring as the parent reads it, whatever web.exe says it has written: web.exe runs pages,
// and a page that took it over could write any count.
TEST(WebSoundIsTakenFromTheRingWhateverWebExeSays) {
    constexpr size_t kRing = 8;
    float ring[kRing * 2];
    for (size_t i = 0; i < kRing * 2; ++i) ring[i] = (float)i;
    // `out` with a guard after the frames asked for: nothing may be written there.
    float out[4 * 2 + 2];
    auto take = [&](long long written, unsigned long long *read, size_t frames) {
        for (float &f : out) f = -1;
        return web::TakeSound(ring, kRing, written, read, out, frames);
    };
    unsigned long long read = 0;
    // As written: three frames, then one more.
    CHECK(take(3, &read, 4) == 3 && read == 3 && out[0] == 0 && out[5] == 5 && out[6] == -1);
    CHECK(take(4, &read, 4) == 1 && read == 4 && out[0] == 6 && out[1] == 7);
    // At most what was asked for.
    CHECK(take(10, &read, 4) == 4 && read == 8 && out[8] == -1 && out[9] == -1);
    // Far ahead: what the ring no longer holds is lost, the rest taken from inside the ring.
    CHECK(take(1000003, &read, 4) == 4 && read == 1000003 - kRing + 4 && out[8] == -1);
    for (int i = 0; i < 8; ++i) CHECK(out[i] >= 0 && out[i] < kRing * 2);
    // Back: nothing, and reading goes on from there.
    CHECK(take(5, &read, 4) == 0 && read == 5 && out[0] == -1);
    CHECK(take(6, &read, 4) == 1 && read == 6 && out[0] == 10);
    // Below zero: nothing, from zero.
    CHECK(take(-7, &read, 4) == 0 && read == 0);
    CHECK(take(LLONG_MIN, &read, 4) == 0 && read == 0);
    // The largest count there is: still inside the ring.
    CHECK(take(LLONG_MAX, &read, 4) == 4 && out[8] == -1);
    for (int i = 0; i < 8; ++i) CHECK(out[i] >= 0 && out[i] < kRing * 2);
    CHECK(take(LLONG_MAX, &read, 4) == 4);
}

namespace {

// A hardware device whose frames web.exe in the sandbox can share, with the CEF runtime beside
// web.exe and readable from the container; otherwise says why the test is skipped and gives false.
bool SandboxReady(ComPtr<ID3D11Device> *device) {
    const std::wstring program = web::Program();
    const std::wstring runtime = program.substr(0, program.find_last_of(L'\\')) + L"\\libcef.dll";
    if (GetFileAttributesW(program.c_str()) == INVALID_FILE_ATTRIBUTES || GetFileAttributesW(runtime.c_str()) == INVALID_FILE_ATTRIBUTES) {
        std::printf("  skipped: no CEF runtime beside web.exe (configure with -DANIMELOGON_WEB_RUNTIME=ON)\n");
        return false;
    }
    D3D_FEATURE_LEVEL level{};
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
                                 D3D11_SDK_VERSION, device->ReleaseAndGetAddressOf(), &level, nullptr))) {
        std::printf("  skipped: no hardware adapter\n");
        return false;
    }
    ComPtr<IDXGIDevice> dxgi;
    ComPtr<IDXGIAdapter> adapter;
    DXGI_ADAPTER_DESC description{};
    if (FAILED(device->As(&dxgi)) || FAILED(dxgi->GetAdapter(&adapter)) || FAILED(adapter->GetDesc(&description)) ||
        (description.VendorId == 0x1414 && description.DeviceId == 0x8c)) {
        std::printf("  skipped: the Basic Render Driver cannot share textures with the sandbox\n");
        return false;
    }
    CHECK(LetContainersRead(program.substr(0, program.find_last_of(L'\\'))));
    return true;
}

// The middle pixel of a 320 x 180 run's latest frame, as B, G, R.
bool Centre(web::Host &host, uint8_t *b, uint8_t *g, uint8_t *r) {
    std::wstring why;
    const auto bmp = host.Bitmap(&why);
    if (bmp.size() != bitmap::kHeaderBytes + 320 * 180 * 4) return false;
    const size_t at = bitmap::kHeaderBytes + (size_t)(90 * 320 + 160) * 4;
    *b = bmp[at], *g = bmp[at + 1], *r = bmp[at + 2];
    return true;
}

// How many audio sessions on this computer's active outputs belong to a running process whose image is
// `program`, or -1 if there is no output to look at. COM must be on.
int WebSessions(const std::wstring &program) {
    ComPtr<IMMDeviceEnumerator> devices;
    ComPtr<IMMDeviceCollection> outputs;
    UINT count = 0;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&devices))) ||
        FAILED(devices->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &outputs)) || FAILED(outputs->GetCount(&count)) || !count)
        return -1;
    int found = 0;
    for (UINT d = 0; d < count; ++d) {
        ComPtr<IMMDevice> output;
        ComPtr<IAudioSessionManager2> manager;
        ComPtr<IAudioSessionEnumerator> sessions;
        int n = 0;
        if (FAILED(outputs->Item(d, &output)) || FAILED(output->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr, &manager)) ||
            FAILED(manager->GetSessionEnumerator(&sessions)) || FAILED(sessions->GetCount(&n)))
            continue;
        for (int i = 0; i < n; ++i) {
            ComPtr<IAudioSessionControl> control;
            ComPtr<IAudioSessionControl2> control2;
            DWORD pid = 0;
            if (FAILED(sessions->GetSession(i, &control)) || FAILED(control.As(&control2)) || control2->GetProcessId(&pid) != S_OK) continue;
            const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
            if (!process) continue;
            wchar_t path[MAX_PATH * 2];
            DWORD size = MAX_PATH * 2;
            if (QueryFullProcessImageNameW(process, 0, path, &size) && _wcsicmp(path, program.c_str()) == 0) ++found;
            CloseHandle(process);
        }
    }
    return found;
}

// Waits for a 320 x 180 run to show `want` (B, G, R) in its middle, polling frames, for at most
// `seconds`; `between` runs between two polls.
bool Shows(web::Host &host, uint8_t wb, uint8_t wg, uint8_t wr, int seconds, const std::function<void()> &between = {}) {
    const ULONGLONG until = GetTickCount64() + seconds * 1000ull;
    uint8_t b = 0, g = 0, r = 0;
    std::wstring why;
    while (GetTickCount64() < until) {
        if (host.Failed(&why, 5000) != web::Failure::None) {
            std::printf("  failed: %ls\n", why.c_str());
            return false;
        }
        if (host.Poll() && Centre(host, &b, &g, &r) && std::abs(b - wb) < 8 && std::abs(g - wg) < 8 && std::abs(r - wr) < 8) return true;
        if (between) between();
        Sleep(10);
    }
    std::printf("  the page showed %u,%u,%u (B,G,R)\n", b, g, r);
    return false;
}

}  // namespace

// web.exe in the sandbox on a page that answers: the tint property paints it, a click turns it
// green, it declares a clickable region and plays a tone.
TEST(WebWallpaperDrawsHearsAndAnswersInTheSandbox) {
    ComPtr<ID3D11Device> device;
    if (!SandboxReady(&device)) return;
    const std::wstring dir = TempDir(L"webrun"), folder = dir + L"\\wallpaper";
    Put(folder + L"\\index.html", R"(<!doctype html><html><head><style>html,body{margin:0;height:100%}</style></head>
<body><script src="app.js"></script></body></html>)");
    Put(folder + L"\\app.js", R"(
var colour = 'rgb(255,0,0)';
function paint() { document.body.style.background = colour; }
window.wallpaperPropertyListener = {
  applyUserProperties: function (p) {
    if (p.tint) { var c = p.tint.value.split(' ').map(function (v) { return Math.round(v * 255); });
                  colour = 'rgb(' + c.join(',') + ')'; paint(); }
  }
};
addEventListener('mousedown', function () { colour = 'rgb(0,255,0)'; paint(); });
addEventListener('load', function () {
  paint();
  animelogon.setClickableRegions([{ x: 10, y: 20, width: 30, height: 40 }, { x: 'no' }]);
  var a = new AudioContext(), o = a.createOscillator(), g = a.createGain();
  g.gain.value = 0.5; o.connect(g); g.connect(a.destination); o.start();
});
)");
    std::wstring why;
    CHECK(webpak::Pack(folder, dir + L"\\web.pak", nullptr, &why));
    web::Options options;
    options.pak = dir + L"\\web.pak";
    options.scratch = dir;
    options.width = 320;
    options.height = 180;
    options.scale = 1;
    options.properties = R"({"tint":{"type":"color","value":"0 0 1"}})";
    web::Host host;
    CHECK(host.Start(device.Get(), options, &why));
    if (!why.empty()) std::printf("  %ls\n", why.c_str());
    // The tint property, given before the start: blue. (A cold start of Chromium takes a while.)
    CHECK(Shows(host, 255, 0, 0, 30));
    // A click: green.
    host.Pointer(1, 5, 5);
    host.Pointer(2, 5, 5);
    CHECK(Shows(host, 0, 255, 0, 10));
    // The one region that is a region.
    std::vector<web::Region> regions;
    for (int i = 0; i < 200 && regions.empty(); ++i, Sleep(10)) regions = host.Regions();
    CHECK(regions.size() == 1 && regions[0].x == 10 && regions[0].y == 20 && regions[0].width == 30 && regions[0].height == 40);
    // The tone, through the ring, inside the container (where Chromium's global pipes are refused).
    float peak = 0;
    size_t heard = 0;
    std::vector<float> pcm(48000 * 2);
    for (int i = 0; i < 300 && heard < 24000; ++i, Sleep(10)) {
        const size_t n = host.Audio(pcm.data(), 48000);
        heard += n;
        for (size_t j = 0; j < n * 2; ++j) peak = std::max(peak, std::fabs(pcm[j]));
    }
    CHECK(heard >= 24000 && host.Rate() == 48000);
    CHECK(peak > 0.3f && peak < 0.7f);
    CHECK(host.Failed(&why) == web::Failure::None);
    // Every frame of Chromium's reached the parent: web.exe had nothing to say.
    CHECK(host.Said().empty());
    host.Stop();
    // The run's directory went with it: at once, or, while Chromium's last processes still hold files in it
    // (on a busy machine they end a while after web.exe), as soon as they let go, which the host tries for
    // thirty seconds.
    size_t left = 1;
    for (const ULONGLONG until = GetTickCount64() + 30000; left && GetTickCount64() < until; Sleep(100)) {
        left = 0;
        for (const auto &e : std::filesystem::directory_iterator(dir)) left += e.path().filename().wstring().rfind(L"web-", 0) == 0;
    }
    CHECK(left == 0);
    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
}

// Runs started one right after another, as for a wallpaper on each display: each has a directory of its
// own, which goes with it and leaves the others theirs. Made aside and never let run, web.exe is quick.
TEST(WebRunsStartedTogetherHaveDirectoriesOfTheirOwn) {
    ComPtr<ID3D11Device> device;
    if (!SandboxReady(&device)) return;
    const std::wstring dir = TempDir(L"webdirs");
    Put(dir + L"\\page\\index.html", "<!doctype html><html><body></body></html>");
    std::wstring why;
    CHECK(webpak::Pack(dir + L"\\page", dir + L"\\web.pak", nullptr, &why));
    web::Options options;
    options.pak = dir + L"\\web.pak";
    options.scratch = dir + L"\\runs";
    options.width = 320;
    options.height = 180;
    options.scale = 1;
    options.aside = true;
    auto runs = [&] {
        size_t n = 0;
        std::error_code ignored;
        for (const auto &e : std::filesystem::directory_iterator(options.scratch, ignored)) n += e.is_directory();
        return n;
    };
    web::Host hosts[6];
    for (web::Host &h : hosts) {
        why.clear();
        CHECK(h.Start(device.Get(), options, &why));
        if (!why.empty()) std::printf("  %ls\n", why.c_str());
    }
    CHECK(runs() == std::size(hosts));
    for (size_t i = 0; i < std::size(hosts); ++i) {
        hosts[i].Stop();
        CHECK(runs() == std::size(hosts) - 1 - i);
    }
    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
}

// A page that plays as soon as it loads: its sound comes to the parent through the ring and through
// nothing else -- no web.exe process opens an audio session on any output, not even for the moment
// before Chromium notices the page is audible (it used to play that much on the default device
// itself, past the parent's volume and switches). Without an output device the sessions cannot be
// looked at, and only the ring is.
TEST(WebWallpaperPlaysOnNoOutputOfItsOwn) {
    ComPtr<ID3D11Device> device;
    if (!SandboxReady(&device)) return;
    const std::wstring dir = TempDir(L"webquiet"), folder = dir + L"\\wallpaper";
    Put(folder + L"\\index.html", R"(<!doctype html><html><body><script>
var a = new AudioContext(), o = a.createOscillator(), g = a.createGain();
g.gain.value = 0.05; o.connect(g); g.connect(a.destination); o.start();
</script></body></html>)");
    std::wstring why;
    CHECK(webpak::Pack(folder, dir + L"\\web.pak", nullptr, &why));
    web::Options options;
    options.pak = dir + L"\\web.pak";
    options.scratch = dir;
    options.width = 320;
    options.height = 180;
    options.scale = 1;
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    web::Host host;
    CHECK(host.Start(device.Get(), options, &why));
    int sessions = 0, worst = -1;
    size_t heard = 0;
    std::vector<float> pcm(48000 * 2);
    // From the start until a second of its sound has come, for at most half a minute (a cold start).
    for (ULONGLONG until = GetTickCount64() + 30000; GetTickCount64() < until && heard < 48000; Sleep(20)) {
        if (host.Failed(&why, 5000) != web::Failure::None) break;
        heard += host.Audio(pcm.data(), 48000);
        sessions = WebSessions(web::Program());
        worst = std::max(worst, sessions);
    }
    // And a little after, when the stream to the device used to have been cut off.
    for (ULONGLONG until = GetTickCount64() + 500; GetTickCount64() < until; Sleep(20)) worst = std::max(worst, WebSessions(web::Program()));
    if (worst < 0) std::printf("  no output device: only the ring was looked at\n");
    CHECK(heard >= 48000 && host.Rate() == 48000);
    CHECK(worst <= 0);
    host.Stop();
    if (com == S_OK || com == S_FALSE) CoUninitialize();
    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
}

// A page that listens to what plays hears silence when the parent gives no levels, as Wallpaper
// Engine gives it every 31 ms while nothing plays; the levels the parent gives come with no silence
// between them, as they were given -- above 1 too, as Wallpaper Engine's treble is -- and once it
// stops giving them the page hears silence again. The page is red until it hears anything, green for
// silence, blue for the parent's levels.
TEST(WebWallpaperHearsSilenceWhenItsParentGivesNoLevels) {
    ComPtr<ID3D11Device> device;
    if (!SandboxReady(&device)) return;
    const std::wstring dir = TempDir(L"websilence"), folder = dir + L"\\wallpaper";
    Put(folder + L"\\index.html", R"(<!doctype html><html><head><style>html,body{margin:0;height:100%;background:#f00}</style></head>
<body><script>
wallpaperRegisterAudioListener(function (levels) {
  var silent = levels.length === 128 && levels.every(function (v) { return v === 0; });
  var given = levels.length === 128 && levels.every(function (v, i) { return i < 64 ? v === 0.5 : v === 7.25; });
  document.body.style.background = silent ? '#0f0' : given ? '#00f' : '#ff0';
});
</script></body></html>)");
    std::wstring why;
    CHECK(webpak::Pack(folder, dir + L"\\web.pak", nullptr, &why));
    web::Options options;
    options.pak = dir + L"\\web.pak";
    options.scratch = dir;
    options.width = 320;
    options.height = 180;
    options.scale = 1;
    web::Host host;
    CHECK(host.Start(device.Get(), options, &why));
    // Nothing given: silence. (A cold start of Chromium takes a while.)
    CHECK(Shows(host, 0, 255, 0, 30));
    CHECK(host.Listens());
    // Levels given every 20 ms: the page has them, and for a second no silence comes between them.
    float levels[web::kSpectrumBands];
    std::fill(levels, levels + web::kSpectrumBands / 2, 0.5f);
    std::fill(levels + web::kSpectrumBands / 2, levels + web::kSpectrumBands, 7.25f);
    ULONGLONG givenAt = 0;
    auto give = [&] {
        if (GetTickCount64() - givenAt < 20) return;
        givenAt = GetTickCount64();
        host.Spectrum(levels);
    };
    CHECK(Shows(host, 255, 0, 0, 10, give));
    bool silence = false;
    uint8_t b = 0, g = 0, r = 0;
    for (const ULONGLONG until = GetTickCount64() + 1000; GetTickCount64() < until; Sleep(5)) {
        give();
        if (host.Poll() && Centre(host, &b, &g, &r) && g > 200) silence = true;
    }
    CHECK(!silence);
    // No more given: silence again.
    CHECK(Shows(host, 0, 255, 0, 10));
    CHECK(host.Failed(&why) == web::Failure::None);
    host.Stop();
    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
}

// What Wallpaper Engine's pages are told besides their properties: the language they are shown in
// (applyGeneralProperties), that media sessions are not given and the constants their events use, and
// the button held down while the pointer moves, which a drag looks at. A page that takes console.debug
// over before it listens is heard all the same. The page is red until it has been told all of the
// first, green then, and blue once dragged.
TEST(WebPageIsToldWhatWallpaperEngineTellsIt) {
    ComPtr<ID3D11Device> device;
    if (!SandboxReady(&device)) return;
    const std::wstring dir = TempDir(L"webtold"), folder = dir + L"\\wallpaper";
    Put(folder + L"\\index.html", R"(<!doctype html><html><head><style>html,body{margin:0;height:100%;background:#f00}</style></head>
<body><script>
var got = {};
function paint() {
  var told = got.language === 'zh-chs' && got.status && got.constants && got.heard;
  document.body.style.background = !told ? '#f00' : got.dragged ? '#00f' : '#0f0';
}
window.wallpaperPropertyListener = { applyGeneralProperties: function (p) { if (p.language) got.language = p.language; paint(); } };
console.debug = function () {};
wallpaperRegisterMediaStatusListener(function (s) { got.status = !!s && s.enabled === false; paint(); });
got.constants = !!window.wallpaperMediaIntegration && wallpaperMediaIntegration.PLAYBACK_PLAYING === 1 &&
  wallpaperMediaIntegration.PLAYBACK_PAUSED === 2 && wallpaperMediaIntegration.PLAYBACK_STOPPED === 0;
wallpaperRegisterAudioListener(function () { if (!got.heard) { got.heard = true; paint(); } });
addEventListener('mousemove', function (e) { if (e.buttons === 1 && !got.dragged) { got.dragged = true; paint(); } });
</script></body></html>)");
    std::wstring why;
    CHECK(webpak::Pack(folder, dir + L"\\web.pak", nullptr, &why));
    web::Options options;
    options.pak = dir + L"\\web.pak";
    options.scratch = dir;
    options.width = 320;
    options.height = 180;
    options.scale = 1;
    options.language = web::PageLanguage(i18n::Lang::ZhHans);
    web::Host host;
    CHECK(host.Start(device.Get(), options, &why));
    CHECK(Shows(host, 0, 255, 0, 30));
    // A move with the button up is no drag; one with it down is.
    host.Pointer(web::kPointerMove, 10, 10);
    host.Pointer(web::kPointerDown, 10, 10);
    host.Pointer(web::kPointerMove, 40, 30);
    CHECK(Shows(host, 255, 0, 0, 10));
    host.Pointer(web::kPointerUp, 40, 30);
    CHECK(host.Failed(&why) == web::Failure::None);
    host.Stop();
    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
}

// A page reads any part of its files, and of a file handed over to it, as a server that takes ranges
// gives it -- which is how a media element reads them: an Ogg file's length from its end before it
// plays a note, a video wherever it is sought. Each part's status, Content-Range and length are what
// was asked, and its bytes are the file's from where it starts, past the middle of the file as well.
// The page is green when every part is right, red otherwise, and says what it got in localStorage.
TEST(WebPageReadsAnyPartOfItsFiles) {
    ComPtr<ID3D11Device> device;
    if (!SandboxReady(&device)) return;
    const std::wstring dir = TempDir(L"webranges"), folder = dir + L"\\wallpaper";
    // 300000 bytes, each (i * 7 + 3) % 251, so that a byte read from the wrong place shows.
    std::string data(300000, '\0');
    for (size_t i = 0; i < data.size(); ++i) data[i] = (char)((i * 7 + 3) % 251);
    Put(folder + L"\\assets\\data.bin", data);
    const std::string handed = std::string(64, 'a') + ".bin";
    Put(dir + L"\\handed.bin", data);
    std::string page = R"(<!doctype html><html><head><style>html,body{margin:0;height:100%;background:#00f}</style></head>
<body><script>
var N = 300000, got = [];
function part(url, range, status, first, last) {
  return fetch(url, range ? { headers: { Range: range } } : {}).then(function (r) {
    return r.arrayBuffer().then(function (buffer) {
      var b = new Uint8Array(buffer), ok = r.status === status;
      if (status === 206) ok = ok && r.headers.get('Content-Range') === 'bytes ' + first + '-' + last + '/' + N;
      if (status === 416) ok = ok && r.headers.get('Content-Range') === 'bytes */' + N && b.length === 0;
      if (status !== 416) {
        ok = ok && b.length === last - first + 1;
        for (var i = 0; ok && i < b.length; ++i) ok = b[i] === ((first + i) * 7 + 3) % 251;
      }
      got.push(url + ' ' + range + ': ' + r.status + ' ' + r.headers.get('Content-Range') + ' ' + b.length + (ok ? '' : ' WRONG'));
      return ok;
    });
  }, function (e) { got.push(url + ' ' + range + ': ' + e.message); return false; });
}
var own = 'assets/data.bin', handed = 'animelogon-files/@HANDED@';
Promise.all([
  part(own, '', 200, 0, N - 1),
  part(own, 'bytes=0-', 206, 0, N - 1),
  part(own, 'bytes=100-199', 206, 100, 199),
  part(own, 'bytes=200000-', 206, 200000, N - 1),
  part(own, 'bytes=250000-999999', 206, 250000, N - 1),
  part(own, 'bytes=299999-299999', 206, 299999, 299999),
  part(own, 'bytes=-100', 206, N - 100, N - 1),
  part(own, 'bytes=300000-', 416),
  part(handed, 'bytes=150001-150100', 206, 150001, 150100),
  part(handed, 'bytes=-10', 206, N - 10, N - 1)
]).then(function (all) {
  localStorage.setItem('got', got.join(' | '));
  document.body.style.background = all.every(Boolean) ? '#0f0' : '#f00';
});
</script></body></html>)";
    page.replace(page.find("@HANDED@"), 8, handed);
    Put(folder + L"\\index.html", page);
    std::wstring why;
    CHECK(webpak::Pack(folder, dir + L"\\web.pak", nullptr, &why));
    web::Options options;
    options.pak = dir + L"\\web.pak";
    options.scratch = dir;
    options.width = 320;
    options.height = 180;
    options.scale = 1;
    options.files.emplace_back(handed, dir + L"\\handed.bin");
    web::Host host;
    CHECK(host.Start(device.Get(), options, &why));
    const bool right = Shows(host, 0, 255, 0, 30);
    host.Stop();
    std::string stored;
    if (!right && host.Stored(&stored)) std::printf("  %s\n", stored.c_str());
    CHECK(right);
    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
}

// A page's localStorage is kept between runs: what it was given is there as a browser's would hold it,
// what it changes comes back whole (and is written to a file by PageStorage), a change made just as
// it closes too, and the next run is given it. What was given that is not a string is left out, a
// value that looks like the shim's own placeholders or would end its script element stays as it was,
// a lone surrogate comes back as U+FFFD, and more than 5 MB is refused as a browser refuses it.
TEST(WebPageKeepsItsLocalStorageBetweenRuns) {
    ComPtr<ID3D11Device> device;
    if (!SandboxReady(&device)) return;
    const std::wstring dir = TempDir(L"webstorage"), folder = dir + L"\\wallpaper";
    Put(folder + L"\\index.html", R"(<!doctype html><html><head><style>html,body{margin:0;height:100%;background:#f00}</style></head>
<body><script>
var ok = false;
try {
  var s = localStorage;
  if (s.getItem('round') === null) {
    // The first run: what it was given.
    var given = s.getItem('count') === '1' && s.count === '1' && s['at'] === '@TOKEN@' && s.getItem('n') === null &&
      s.odd === '<' + '/script><!' + '--<' + 'script>' && s.length === 3 && 'count' in s && !('n' in s) && s instanceof Storage &&
      Object.keys(s).sort().join() === 'at,count,odd' && JSON.parse(JSON.stringify(s)).count === '1' &&
      s.key(0) !== null && s.key(3) === null && typeof s.getItem === 'function';
    s.count = '2';
    delete s.odd;
    s.setItem('lone', '\ud800');
    var refused = false;
    try { s.setItem('big', new Array(3000001).join('x')); } catch (e) { refused = e.name === 'QuotaExceededError'; }
    s.setItem('round', 'one');
    ok = given && refused && s.getItem('big') === null && s.length === 4;
  } else {
    // The second: what the first left.
    ok = s.getItem('round') === 'one' && s.count === '2' && s.odd === undefined && s.lone === '�' && s.at === '@TOKEN@';
    if (ok) s.setItem('late', 'yes');
  }
} catch (e) { console.error(e); }
document.body.style.background = ok ? '#0f0' : '#f00';
</script></body></html>)");
    std::wstring why;
    CHECK(webpak::Pack(folder, dir + L"\\web.pak", nullptr, &why));
    web::Options options;
    options.pak = dir + L"\\web.pak";
    options.scratch = dir;
    options.width = 320;
    options.height = 180;
    options.scale = 1;
    options.storage = R"({"count":"1","n":1,"at":"@TOKEN@","odd":"</script><!--<script>"})";
    const std::wstring file = dir + L"\\kept\\page.json";
    std::string first;
    {
        web::PageStorage storage(file, false);
        web::Host host;
        CHECK(host.Start(device.Get(), options, &why));
        CHECK(Shows(host, 0, 255, 0, 30));
        // Sent a moment after the change, and written by PageStorage.
        const ULONGLONG until = GetTickCount64() + 5000;
        while (GetTickCount64() < until && GetFileAttributesW(file.c_str()) == INVALID_FILE_ATTRIBUTES) {
            storage.Tend(host, GetTickCount64());
            Sleep(20);
        }
        host.Stop();
        first = storage.Load();
    }
    CHECK(first.find(R"("round":"one")") != std::string::npos);
    CHECK(first.find(R"("count":"2")") != std::string::npos);
    CHECK(first.find("odd") == std::string::npos);
    CHECK(first.find("big") == std::string::npos);
    // The second run is given what the first stored, and what it stores as it closes is kept.
    options.storage = first;
    web::Host host;
    CHECK(host.Start(device.Get(), options, &why));
    CHECK(Shows(host, 0, 255, 0, 30));
    host.Stop();
    std::string last;
    CHECK(host.Stored(&last));
    CHECK(last.find(R"("late":"yes")") != std::string::npos);
    CHECK(!host.Stored(&last));
    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
}

// A paused page is frozen half a second on: nothing in it runs -- its timers stop, where a page only
// told it is paused still runs them, throttled -- for longer than Chromium's own watchdogs wait, and
// it goes on, drawing again, from where it stopped once it is unpaused. The page counts a timer every
// 20 ms and stores the count (which is how the test reads it); it is green while it draws.
TEST(WebPageIsFrozenWhilePausedAndGoesOnFromWhereItStopped) {
    ComPtr<ID3D11Device> device;
    if (!SandboxReady(&device)) return;
    const std::wstring dir = TempDir(L"webfreeze"), folder = dir + L"\\wallpaper";
    Put(folder + L"\\index.html", R"(<!doctype html><html><head><style>html,body{margin:0;height:100%;background:#0f0}</style></head>
<body><script>
var ticks = 0;
setInterval(function () { ++ticks; }, 20);
setInterval(function () { localStorage.ticks = String(ticks); }, 100);
(function frame(t) { document.body.style.background = Math.floor(t / 500) % 2 ? '#0f0' : '#00ff01'; requestAnimationFrame(frame); })(0);
</script></body></html>)");
    std::wstring why;
    CHECK(webpak::Pack(folder, dir + L"\\web.pak", nullptr, &why));
    web::Options options;
    options.pak = dir + L"\\web.pak";
    options.scratch = dir;
    options.width = 320;
    options.height = 180;
    options.scale = 1;
    web::Host host;
    CHECK(host.Start(device.Get(), options, &why));
    CHECK(Shows(host, 0, 255, 0, 30));
    auto ticks = [&](long *last) {
        std::string json;
        while (host.Stored(&json)) {
            const size_t at = json.find("\"ticks\":\"");
            if (at != std::string::npos) *last = std::atol(json.c_str() + at + 9);
        }
    };
    long before = 0;
    for (int i = 0; i < 20; ++i, Sleep(50)) ticks(&before);
    host.SetPaused(true);
    const ULONGLONG paused = GetTickCount64();
    while (GetTickCount64() - paused < 1000) {
        host.Tend(GetTickCount64());
        ticks(&before);
        Sleep(20);
    }
    CHECK(host.Frozen());
    // Nothing comes from it while it is frozen: not even the stores a page told it is paused still makes.
    std::string json;
    while (host.Stored(&json)) {}
    const ULONGLONG frozen = GetTickCount64();
    bool silent = true;
    while (GetTickCount64() - frozen < 16000) {
        host.Tend(GetTickCount64());
        if (host.Stored(&json)) silent = false;
        CHECK(host.Failed(&why) == web::Failure::None);
        Sleep(100);
    }
    CHECK(silent);
    host.SetPaused(false);
    CHECK(!host.Frozen());
    CHECK(Shows(host, 0, 255, 0, 10));
    long after = before;
    const ULONGLONG resumed = GetTickCount64();
    while (GetTickCount64() - resumed < 1500) {
        ticks(&after);
        Sleep(20);
    }
    // Sixteen seconds frozen add nothing: what it counted after is about the second and a half since.
    std::printf("  counted %ld before, %ld a second and a half after it was unpaused\n", before, after);
    CHECK(after > before && after - before < 150);
    CHECK(host.Failed(&why, 2000) == web::Failure::None);
    host.Stop();
    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
}

// What plays, as Wallpaper Engine's media listeners are told it: not given, only the status listener
// hears, that it is off; given, each listener hears its part -- the words, the cover as a PNG with its
// colours, the state, where it has got to -- and again when it changes. The page is red until it has
// heard it all, green then, and blue once it has heard the song paused.
TEST(WebPageIsToldWhatPlays) {
    // The JSON itself: off, and a song a second and a half on from where it was read.
    web::Playing playing;
    CHECK(playing.Json(false, {}, {}, 0) == R"({"enabled":false})");
    data::Media song;
    song.state = data::MediaState::Playing;
    song.title = L"Song \"One\"";
    song.artist = L"Band";
    song.album = L"Album";
    song.position = 10;
    song.duration = 200;
    song.at = 1000000000;
    data::Picture cover;
    cover.width = cover.height = 300;
    auto pixels = std::make_shared<std::vector<uint8_t>>((size_t)300 * 300 * 4, (uint8_t)200);
    cover.bgra = pixels;
    cover.id = data::PictureId(300, 300, pixels->data(), pixels->size());
    const std::string json = playing.Json(true, song, cover, song.at + 15000000);
    CHECK(json.find(R"("title":"Song \"One\"")") != std::string::npos);
    CHECK(json.find(R"("position":11.500)") != std::string::npos && json.find(R"("state":1)") != std::string::npos);
    CHECK(json.find(R"("thumbnail":"data:image/png;base64,)") != std::string::npos);
    CHECK(json.find(R"("primaryColor":"#c8c8c8")") != std::string::npos && json.find(R"("textColor":"#000000")") != std::string::npos);

    ComPtr<ID3D11Device> device;
    if (!SandboxReady(&device)) return;
    const std::wstring dir = TempDir(L"webmedia"), folder = dir + L"\\wallpaper";
    Put(folder + L"\\index.html", R"(<!doctype html><html><head><style>html,body{margin:0;height:100%;background:#f00}</style></head>
<body><script>
var got = { off: 0 };
function paint() {
  var all = got.enabled && got.title === 'Song "One"' && got.album === 'Album' && /^data:image\/png;base64,/.test(got.thumbnail || '') &&
    got.state === 1 && got.position >= 10 && got.duration === 200 && got.off === 1;
  document.body.style.background = !all ? '#f00' : got.paused ? '#00f' : '#0f0';
}
wallpaperRegisterMediaStatusListener(function (s) { if (!s.enabled) got.off++; got.enabled = s.enabled; paint(); });
wallpaperRegisterMediaPropertiesListener(function (p) { got.title = p.title; got.album = p.albumTitle; paint(); });
wallpaperRegisterMediaThumbnailListener(function (t) { got.thumbnail = t.thumbnail; paint(); });
wallpaperRegisterMediaPlaybackListener(function (p) { if (p.state === 2) got.paused = true; else got.state = p.state; paint(); });
wallpaperRegisterMediaTimelineListener(function (t) { got.position = t.position; got.duration = t.duration; paint(); });
</script></body></html>)");
    std::wstring why;
    CHECK(webpak::Pack(folder, dir + L"\\web.pak", nullptr, &why));
    web::Options options;
    options.pak = dir + L"\\web.pak";
    options.scratch = dir;
    options.width = 320;
    options.height = 180;
    options.scale = 1;
    web::Host host;
    CHECK(host.Start(device.Get(), options, &why));
    host.SetMedia(playing.Json(false, {}, {}, 0));
    CHECK(Shows(host, 0, 0, 255, 30));  // red: it has loaded, and been told only that media is off
    host.SetMedia(json);
    CHECK(Shows(host, 0, 255, 0, 15));
    song.state = data::MediaState::Paused;
    host.SetMedia(playing.Json(true, song, cover, song.at));
    CHECK(Shows(host, 255, 0, 0, 10));
    host.Stop();
    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
}

// The names pages read their language by, for AnimeLogon's own.
TEST(WebPagesAreToldTheLanguageAsWallpaperEngineNamesIt) {
    CHECK(std::string(web::PageLanguage(i18n::Lang::ZhHans)) == "zh-chs");
    CHECK(std::string(web::PageLanguage(i18n::Lang::ZhHant)) == "zh-cht");
    CHECK(std::string(web::PageLanguage(i18n::Lang::Ja)) == "ja-jp");
    CHECK(std::string(web::PageLanguage(i18n::Lang::En)) == "en-us");
}
