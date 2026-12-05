// The logon screen's music (overlay/src/audio.h) as a spectrum reads it: the track as it is, however
// loud it is turned. Played here with every volume at 0, so nothing is heard; a machine without an
// output device (a CI runner) is passed over.
#include "check.h"

#include <windows.h>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "animelogon/paths.h"
#include "animelogon/secure.h"
#include "audio.h"

namespace {

using namespace animelogon;

// A folder of its own under %TEMP%, used as a sandbox (whose files count as administrators-only).
struct AudioSandbox {
    std::wstring dir;
    AudioSandbox() {
        wchar_t temp[MAX_PATH + 1], longer[32768];
        GetTempPathW(ARRAYSIZE(temp), temp);
        const DWORD n = GetLongPathNameW(temp, longer, ARRAYSIZE(longer));
        dir = n && n < ARRAYSIZE(longer) ? longer : temp;
        while (!dir.empty() && dir.back() == L'\\') dir.pop_back();
        dir += L"\\animelogon-audio-" + std::to_wstring(GetCurrentProcessId());
        secure::RemoveTree(dir);
        CreateDirectoryW(dir.c_str(), nullptr);
        paths::UseSandbox(dir + L"\\");
    }
    ~AudioSandbox() {
        paths::UseSandbox(L"");
        secure::RemoveTree(dir);
    }
};

// Two seconds of a 1 kHz tone, 48 kHz 16-bit stereo, at `left` and `right` of full scale.
bool WriteTone(const std::wstring &path, double left, double right) {
    const uint32_t frames = 96000, bytes = frames * 4;
    std::vector<uint8_t> f(44 + bytes);
    auto u16 = [&](size_t at, uint32_t v) { f[at] = (uint8_t)v, f[at + 1] = (uint8_t)(v >> 8); };
    auto u32 = [&](size_t at, uint32_t v) { u16(at, v & 0xFFFF), u16(at + 2, v >> 16); };
    memcpy(&f[0], "RIFF", 4), u32(4, 36 + bytes), memcpy(&f[8], "WAVEfmt ", 8), u32(16, 16), u16(20, 1), u16(22, 2);
    u32(24, 48000), u32(28, 48000 * 4), u16(32, 4), u16(34, 16), memcpy(&f[36], "data", 4), u32(40, bytes);
    for (uint32_t i = 0; i < frames; ++i) {
        const double s = std::sin(2.0 * 3.14159265358979 * 1000.0 * i / 48000.0);
        u16(44 + i * 4, (uint16_t)(int16_t)std::lround(s * left * 32767.0));
        u16(46 + i * 4, (uint16_t)(int16_t)std::lround(s * right * 32767.0));
    }
    FILE *out = _wfopen(path.c_str(), L"wb");
    if (!out) return false;
    const bool ok = std::fwrite(f.data(), 1, f.size(), out) == f.size();
    return std::fclose(out) == 0 && ok;
}

double Rms(const std::vector<float> &v) {
    double sum = 0.0;
    for (float x : v) sum += (double)x * x;
    return v.empty() ? 0.0 : std::sqrt(sum / (double)v.size());
}

}  // namespace

// With AnimeLogon's volume, the music's and the theme's all at 0, the music still plays, and what a
// spectrum reads of it is the track as it is -- each channel apart and the two mixed -- not silence.
TEST(AudioMusicIsReadAsItIsHoweverLoudItIsTurned) {
    AudioSandbox sandbox;
    const std::wstring wav = sandbox.dir + L"\\tone.wav";
    CHECK(WriteTone(wav, 0.5, 0.25));
    AudioSettings settings;
    settings.enabled = true;
    settings.volume = 0;
    settings.music = {true, 0};
    settings.musicYields = false;
    AudioSystem audio;
    audio.Open(settings);
    audio.PlayMusic([wav] { return wav; }, 0.0f, 0.0, 0.0f);
    std::vector<float> mono, left, right;
    float rate = 0.0f;
    bool read = false;
    for (int i = 0; i < 150 && !read; ++i) {
        audio.Tick(i * 0.02);
        Sleep(20);
        read = audio.Recent(4096, &mono, &left, &right, &rate);
    }
    if (!audio.ready()) {
        std::printf("  no output device here -- skipped\n");
        return;
    }
    CHECK(read && audio.Playing());
    if (!read) return;
    // A whole window into the track, past the silence before its clock began.
    for (int i = 0; i < 15; ++i) {
        audio.Tick(3.0 + i * 0.02);
        Sleep(20);
    }
    CHECK(audio.Recent(4096, &mono, &left, &right, &rate));
    std::printf("  RMS left %.3f, right %.3f, mixed %.3f\n", Rms(left), Rms(right), Rms(mono));
    CHECK(rate == 48000.0f && mono.size() == 4096 && left.size() == 4096 && right.size() == 4096);
    // A sine's RMS is its peak over the square root of two.
    CHECK(std::fabs(Rms(left) - 0.5 / std::sqrt(2.0)) < 0.02);
    CHECK(std::fabs(Rms(right) - 0.25 / std::sqrt(2.0)) < 0.02);
    CHECK(std::fabs(Rms(mono) - 0.375 / std::sqrt(2.0)) < 0.02);
    // Fading out, it is no longer what is heard.
    audio.FadeOut(1.0f);
    CHECK(!audio.Recent(4096, &mono, &left, &right, &rate));
    audio.Close();
}
