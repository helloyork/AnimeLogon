// A scene's greeting: the format's <sound> and <greeting>, which greeting plays, how loud, the logon
// screen the overlay notes for the agent, when the agent counts the desktop as reached, and the
// importer's decoding of a sound.
#include "check.h"

#include <windows.h>
#include <objbase.h>

#include <cmath>
#include <string>
#include <vector>

#include "animelogon/scenegraph.h"
#include "animelogon/settings.h"
#include "animelogon/shown.h"
#include "animelogon/text.h"
#include "animelogon/wallpaper.h"
#include "arrival.h"
#include "transcode.h"

using namespace animelogon;
namespace sg = animelogon::scenegraph;

namespace {

std::string Scene(const std::string &body) {
    return "<scene format=\"2\" name=\"test\">" + body + "<fill/></scene>";
}
bool Parses(const std::string &body, sg::Document *d = nullptr, std::wstring *why = nullptr) {
    sg::Document doc;
    std::wstring w;
    const bool ok = sg::Parse(Scene(body), sg::Mode::Package, &doc, &w);
    if (d) *d = std::move(doc);
    if (why) *why = w;
    return ok;
}
const std::string kSounds = "<assets><sound id=\"hello\" file=\"voice/hello.wav\"/><sound id=\"night\" file=\"voice/night.mp3\"/>"
                            "<image id=\"sky\" file=\"sky.png\"/></assets>";

sg::Inputs At(double hour) {
    sg::Inputs in;
    in.day = hour / 24.0;
    return in;
}

// A WAV file of `seconds` of a 440 Hz tone at `rate`, with `channels`, 16-bit.
std::vector<uint8_t> Tone(double seconds, uint32_t rate, uint16_t channels) {
    const uint32_t frames = (uint32_t)(seconds * rate), bytes = frames * channels * 2;
    std::vector<uint8_t> out(44 + bytes);
    auto put16 = [&](size_t at, uint32_t v) { out[at] = (uint8_t)v; out[at + 1] = (uint8_t)(v >> 8); };
    auto put32 = [&](size_t at, uint32_t v) { put16(at, v & 0xFFFF); put16(at + 2, v >> 16); };
    memcpy(out.data(), "RIFF", 4);
    put32(4, 36 + bytes);
    memcpy(out.data() + 8, "WAVEfmt ", 8);
    put32(16, 16);
    put16(20, 1);
    put16(22, channels);
    put32(24, rate);
    put32(28, rate * channels * 2);
    put16(32, channels * 2);
    put16(34, 16);
    memcpy(out.data() + 36, "data", 4);
    put32(40, bytes);
    for (uint32_t i = 0; i < frames; ++i)
        for (uint16_t c = 0; c < channels; ++c)
            put16(44 + (i * channels + c) * 2, (uint16_t)(int16_t)(8000 * std::sin(2 * 3.14159265 * 440 * i / rate)));
    return out;
}

std::wstring TempFile(const wchar_t *name) {
    wchar_t dir[MAX_PATH + 1];
    const DWORD n = GetTempPathW(MAX_PATH + 1, dir);
    return std::wstring(dir, n) + L"animelogon-greeting-" + std::to_wstring(GetCurrentProcessId()) + L"-" + name;
}

bool Write(const std::wstring &path, const std::vector<uint8_t> &bytes) {
    HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD wrote = 0;
    const bool ok = WriteFile(f, bytes.data(), (DWORD)bytes.size(), &wrote, nullptr) && wrote == bytes.size();
    CloseHandle(f);
    return ok;
}

}  // namespace

TEST(GreetingReadsSoundsAndGreetings) {
    sg::Document d;
    std::wstring why;
    CHECK(Parses(kSounds + "<greeting sound=\"hello\" volume=\"0.8\" delay=\"0.5\"/>", &d, &why));
    if (!why.empty()) std::wprintf(L"    %s\n", why.c_str());
    CHECK(d.greetings.size() == 1 && d.greetings[0].sound == L"hello" && d.greetings[0].volume == L"0.8" &&
          d.greetings[0].delay == L"0.5");
    CHECK(d.FindAsset(L"night") && d.FindAsset(L"night")->kind == sg::AssetKind::Sound);
    // A greeting is not a node: a scene still has to draw something.
    CHECK(!sg::Parse("<scene format=\"2\" name=\"t\">" + kSounds + "<greeting sound=\"hello\"/></scene>", sg::Mode::Package, &d, &why));
    // Sounds are WAV, MP3, M4A or FLAC, at most four.
    CHECK(Parses("<assets><sound id=\"a\" file=\"a.m4a\"/><sound id=\"b\" file=\"b.FLAC\"/></assets>"));
    CHECK(!Parses("<assets><sound id=\"a\" file=\"a.ogg\"/></assets>"));
    CHECK(!Parses("<assets><sound id=\"a\" file=\"a.wav\" exact=\"true\"/></assets>"));
    CHECK(!Parses("<assets><sound id=\"a\" file=\"a.wav\"/><sound id=\"b\" file=\"b.wav\"/><sound id=\"c\" file=\"c.wav\"/>"
                  "<sound id=\"d\" file=\"d.wav\"/><sound id=\"e\" file=\"e.wav\"/></assets>"));
}

TEST(GreetingRefusesWhatDoesNotFit) {
    std::wstring why;
    CHECK(!Parses(kSounds + "<greeting/>"));                                // no sound
    CHECK(!Parses(kSounds + "<greeting sound=\"sky\"/>"));                  // a picture is not a sound
    CHECK(!Parses(kSounds + "<greeting sound=\"hello\" volume=\"1.5\"/>")); // a volume is at most 1
    CHECK(!Parses(kSounds + "<greeting sound=\"hello\" delay=\"11\"/>"));
    CHECK(!Parses(kSounds + "<greeting sound=\"hello\" loop=\"true\"/>"));
    CHECK(!Parses(kSounds + "<greeting sound=\"hello\"><fill/></greeting>"));
    // At the desktop there is no wake, no sound playing and nothing in the media controls to read.
    CHECK(!Parses(kSounds + "<greeting sound=\"hello\" when=\"media.state=playing\"/>"));
    CHECK(!Parses(kSounds + "<greeting sound=\"hello\" when=\"wake\"/>"));
    CHECK(Parses(kSounds + "<greeting sound=\"hello\" when=\"clock.period=dawn\"/>", nullptr, &why));
    CHECK(Parses(kSounds + "<greeting sound=\"hello\" when=\"power.source!=battery\"/>"));
    // A layer cannot show a sound.
    CHECK(!Parses(kSounds + "<layer source=\"hello\"/>"));
    // A setting bound to a greeting suits it, or the scene is refused.
    CHECK(!Parses("<settings><number id=\"v\" label=\"Volume\" min=\"0\" max=\"2\" default=\"1\"/></settings>" + kSounds +
                  "<greeting sound=\"hello\" volume=\"$v\"/>"));
    CHECK(!Parses("<settings><choice id=\"line\" label=\"Line\" default=\"hello\"><option value=\"hello\" label=\"A\"/>"
                  "<option value=\"sky\" label=\"B\"/></choice></settings>" + kSounds + "<greeting sound=\"$line\"/>"));
    std::string many;
    for (int i = 0; i < 9; ++i) many += "<greeting sound=\"hello\"/>";
    CHECK(!Parses(kSounds + many));
}

TEST(GreetingPicksTheFirstThatHolds) {
    const std::string text =
        "<settings><toggle id=\"greet\" label=\"Greet\" default=\"on\"/>"
        "<number id=\"loud\" label=\"Loudness\" min=\"0\" max=\"1\" step=\"0.1\" default=\"0.5\"/>"
        "<choice id=\"line\" label=\"Line\" default=\"hello\"><option value=\"hello\" label=\"Hello\"/>"
        "<option value=\"night\" label=\"Night\"/></choice></settings>" +
        kSounds +
        "<greeting sound=\"night\" when=\"clock.period=night\" delay=\"2\"/>"
        "<greeting sound=\"$line\" volume=\"$loud\" when=\"$greet\"/>";
    sg::Document d;
    std::wstring why;
    CHECK(Parses(text, &d, &why));
    if (!why.empty()) std::wprintf(L"    %s\n", why.c_str());
    sg::ChosenGreeting c;
    CHECK(sg::PickGreeting(d, {}, At(23), &c) && c.sound == L"night" && c.volume == 1 && c.delay == 2);
    CHECK(sg::PickGreeting(d, {}, At(9), &c) && c.sound == L"hello" && std::abs(c.volume - 0.5) < 1e-9 && c.delay == 0);
    CHECK(sg::PickGreeting(d, {{L"line", L"night"}, {L"loud", L"0.3"}}, At(9), &c) && c.sound == L"night" &&
          std::abs(c.volume - 0.3) < 1e-9);
    // Switched off in the theme: the second does not hold, and in the morning none does.
    CHECK(!sg::PickGreeting(d, {{L"greet", L"off"}}, At(9), &c));
    CHECK(sg::PickGreeting(d, {{L"greet", L"off"}}, At(23), &c) && c.sound == L"night");
    // A value the scene does not take falls back to the default.
    CHECK(sg::PickGreeting(d, {{L"line", L"sky"}}, At(9), &c) && c.sound == L"hello");
}

TEST(GreetingSoundsAreLibraryFilesTheRendererNeverGets) {
    sg::Document package, stored;
    std::wstring why;
    CHECK(Parses(kSounds + "<greeting sound=\"hello\"/>", &package, &why));
    CHECK(sg::Stored(package, &stored, &why));
    if (!why.empty()) std::wprintf(L"    %s\n", why.c_str());
    const std::vector<std::wstring> files{L"sounds/hello.wav", L"sounds/night.wav", L"textures/sky.tex"};
    CHECK(sg::LibraryFiles(stored) == files);
    CHECK(sg::SoundName(*stored.FindAsset(L"night")) == L"sounds/night.wav");
    CHECK(sg::IsSoundFile(L"sounds/night.wav") && !sg::IsSoundFile(L"textures/sky.tex") && !sg::IsSoundFile(L"audio.wav"));
    // In the library a sound has only its canonical name.
    CHECK(!sg::Parse(Scene("<assets><sound id=\"a\" file=\"voice/a.wav\"/></assets>"), sg::Mode::Stored, &stored, &why));
    // Baking the user's values keeps the greeting.
    sg::Document baked;
    CHECK(sg::Bake(stored, {}, &baked, &why) && baked.greetings.size() == 1);
}

TEST(GreetingVolumeIsTheProductOfTheVolumes) {
    AudioSettings a;
    CHECK(GreetingGain(a, 1.0) == 0.0f);  // the audio system is off by default
    a.enabled = true;
    CHECK(std::abs(GreetingGain(a, 1.0) - 0.8f) < 1e-6);  // AnimeLogon's 80 % x the greeting's 100 %
    a.greeting.volume = 50;
    CHECK(std::abs(GreetingGain(a, 0.5) - 0.2f) < 1e-6);
    CHECK(GreetingGain(a, 2.0) == GreetingGain(a, 1.0) && GreetingGain(a, -1.0) == 0.0f);
    a.greeting.enabled = false;
    CHECK(GreetingGain(a, 1.0) == 0.0f);
    a.greeting.enabled = true;
    a.volume = 0;
    CHECK(GreetingGain(a, 1.0) == 0.0f);
}

TEST(GreetingSettingsKeysRoundTrip) {
    std::vector<std::wstring> problems;
    Settings s = ParseSettings(L"theme = default\r\ngreeting_audio = false\r\ngreeting_audio_volume = 35\r\n", &problems);
    CHECK(problems.empty() && !s.audio.greeting.enabled && s.audio.greeting.volume == 35);
    const Settings back = ParseSettings(SerializeSettings(s), &problems);
    CHECK(problems.empty() && !back.audio.greeting.enabled && back.audio.greeting.volume == 35);
    // A value out of range keeps the default.
    problems.clear();
    s = ParseSettings(L"theme = default\r\ngreeting_audio_volume = 101\r\n", &problems);
    CHECK(!problems.empty() && s.audio.greeting.volume == 100 && s.audio.greeting.enabled);
}

TEST(GreetingShownIniRoundTrips) {
    shown::Shown s;
    s.session = 3;
    s.at = 133000000000000000ull;
    s.theme = L"0123456789abcdef";
    shown::Shown back;
    std::wstring why;
    CHECK(shown::Parse(shown::Serialize(s), &back, &why) && back.session == 3 && back.at == s.at && back.theme == s.theme);
    CHECK(shown::Parse("format=1\r\nsession=1\r\nat=5\r\ntheme=default\r\n", &back) && back.theme == L"default");
    CHECK(!shown::Parse("format=1\nsession=1\nat=5\ntheme=../x\n", &back));
    CHECK(!shown::Parse("format=1\nsession=1\ntheme=default\n", &back));          // no time
    CHECK(!shown::Parse("format=2\nsession=1\nat=5\ntheme=default\n", &back));
    CHECK(!shown::Parse("format=1\nsession=1\nsession=2\nat=5\ntheme=default\n", &back));
    CHECK(!shown::Parse("format=1\nsession=1\nat=5\ntheme=default\npath=C:\\x\n", &back));
    CHECK(!shown::Parse("format=1\nsession=99999999999\nat=5\ntheme=default\n", &back));
}

TEST(GreetingCountsTheDesktopAsReachedOnceEachTime) {
    using app::arrival::Reached;
    constexpr uint64_t s = app::arrival::kTicksPerSecond, t0 = 133000000000000000ull;
    {
        // The agent starts a few seconds after the sign-in: that is reaching the desktop.
        app::arrival::Rule r;
        CHECK(r.Look(false, t0 + 5 * s, t0) == Reached::SignedIn);
        CHECK(r.Look(false, t0 + 6 * s, t0) == Reached::No);
        CHECK(r.Look(true, t0 + 60 * s, t0) == Reached::No);
        CHECK(r.Look(true, t0 + 61 * s, t0) == Reached::No);
        CHECK(r.Look(false, t0 + 90 * s, t0) == Reached::Unlocked);
        CHECK(r.Look(false, t0 + 91 * s, t0) == Reached::No);
    }
    {
        // Started again long after the sign-in, or while locked: nothing until the next unlock.
        app::arrival::Rule r;
        CHECK(r.Look(false, t0 + 600 * s, t0) == Reached::No);
        app::arrival::Rule locked;
        CHECK(locked.Look(true, t0 + 5 * s, t0) == Reached::No);
        CHECK(locked.Look(false, t0 + 9 * s, t0) == Reached::Unlocked);
    }
    // Each logon screen of this session greets once; another session's, or one never covered, not at all.
    CHECK(app::arrival::Due(2, t0, 2, 0, t0 + s));
    CHECK(!app::arrival::Due(2, t0, 2, t0, t0 + s));
    CHECK(!app::arrival::Due(1, t0, 2, 0, t0 + s));
    CHECK(app::arrival::Due(2, t0 + 10 * s, 2, t0, t0 + 20 * s));
    CHECK(!app::arrival::Due(2, t0 + 3600 * s, 2, 0, t0));  // from the future: the clock went back
}

TEST(GreetingImporterDecodesASoundAsTheLibraryKeepsIt) {
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (!LoadLibraryExW(L"mfplat.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32)) {
        std::printf("    (no Media Foundation: skipped)\n");
        return;
    }
    const std::wstring mono = TempFile(L"mono.wav"), junk = TempFile(L"junk.mp3");
    CHECK(Write(mono, Tone(0.5, 44100, 1)));
    std::vector<uint8_t> pcm;
    CHECK(transcode::DecodeSound(mono, 30, &pcm) == transcode::SoundResult::Ok);
    // 0.5 s at 48 kHz, two channels, 16-bit, give or take the resampler's edges.
    CHECK(std::abs((double)pcm.size() / (48000 * 4) - 0.5) < 0.02);
    const std::vector<uint8_t> wav = CanonicalWav(pcm.data(), pcm.size());
    CHECK(IsCanonicalWav(wav.data(), wav.size(), wav.size()) && wav.size() == pcm.size() + kWavHeaderBytes);
    CHECK(CanonicalWav(pcm.data(), 3).empty() && CanonicalWav(nullptr, 0).empty());
    CHECK(transcode::DecodeSound(mono, 0.2, &pcm) == transcode::SoundResult::TooLong && pcm.empty());
    CHECK(Write(junk, std::vector<uint8_t>(4096, 0x5A)));
    CHECK(transcode::DecodeSound(junk, 30, &pcm) == transcode::SoundResult::Unreadable);
    DeleteFileW(mono.c_str());
    DeleteFileW(junk.c_str());
    if (com == S_OK || com == S_FALSE) CoUninitialize();
}
