// A theme's greeting: drawing at random under control, the scene's suggestion, how a theme's settings
// take its place, how loud it plays, the logon screen the overlay notes for the agent, the agent's
// rules for reaching the desktop, and the importer's decoding of a sound.
#include "check.h"

#include <windows.h>
#include <objbase.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "animelogon/draw.h"
#include "animelogon/greeting.h"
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

std::string Scene(const std::string &body) { return "<scene format=\"2\" name=\"test\">" + body + "<fill/></scene>"; }
bool Parses(const std::string &body, sg::Document *d = nullptr, std::wstring *why = nullptr) {
    sg::Document doc;
    std::wstring w;
    const bool ok = sg::Parse(Scene(body), sg::Mode::Package, &doc, &w);
    if (d) *d = std::move(doc);
    if (why) *why = w;
    return ok;
}
const std::string kSounds = "<assets><sound id=\"hello\" file=\"voice/hello.wav\" label=\"Welcome back\"/>"
                            "<sound id=\"night\" file=\"voice/night.mp3\"/><sound id=\"cheer\" file=\"voice/cheer.m4a\"/>"
                            "<image id=\"sky\" file=\"sky.png\"/></assets>";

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

const std::wstring kFileA(64, L'a'), kFileB(64, L'b');

}  // namespace

TEST(DrawRepeatsExactlyFromASeed) {
    draw::Source a(42), b(42), c(43);
    bool differs = false;
    for (int i = 0; i < 100; ++i) {
        const uint64_t x = a.Next();
        CHECK(x == b.Next());
        differs = differs || x != c.Next();
    }
    CHECK(differs);
    // Every value below n comes up, and nothing at or above it.
    draw::Source s(7);
    std::set<size_t> seen;
    for (int i = 0; i < 2000; ++i) {
        const size_t v = s.Below(5);
        CHECK(v < 5);
        seen.insert(v);
    }
    CHECK(seen.size() == 5 && s.Below(0) == 0 && s.Below(1) == 0);
}

TEST(DrawNeverRepeatsTheLastAndPlaysEveryOneEachRound) {
    for (size_t n = 2; n <= 6; ++n) {
        std::vector<std::wstring> items;
        for (size_t i = 0; i < n; ++i) items.push_back(L"s" + std::to_wstring(i));
        draw::Source source(n * 977);
        std::vector<std::wstring> bag;
        std::wstring last;
        std::map<std::wstring, int> counts;
        for (size_t round = 0; round < 200; ++round) {
            std::set<std::wstring> thisRound;
            for (size_t i = 0; i < n; ++i) {
                const std::wstring drawn = draw::FromBag(items, &bag, last, source);
                CHECK(drawn != last);
                thisRound.insert(drawn);
                ++counts[drawn];
                last = drawn;
            }
            CHECK(thisRound.size() == n);  // a round plays each once
        }
        for (const auto &[item, count] : counts) CHECK(count == 200);
    }
    // One item: always that one. None: nothing.
    draw::Source source(1);
    std::vector<std::wstring> bag;
    CHECK(draw::FromBag({L"only"}, &bag, L"only", source) == L"only");
    CHECK(draw::FromBag({}, &bag, L"only", source).empty());
}

TEST(DrawKeepsItsRulesWhenTheItemsChange) {
    draw::Source source(5);
    std::vector<std::wstring> bag{L"a", L"b", L"c"};
    // A removed item leaves the bag; the rest of the round goes on.
    CHECK(draw::FromBag({L"a", L"c"}, &bag, L"x", source) == L"a");
    CHECK(bag == std::vector<std::wstring>{L"c"});
    // A saved bag that still holds the last item never draws it next.
    bag = {L"b", L"a"};
    CHECK(draw::FromBag({L"a", L"b"}, &bag, L"b", source) == L"a");
    bag = {L"b"};
    CHECK(draw::FromBag({L"a", L"b"}, &bag, L"b", source) == L"a");
    // The same item named twice counts once.
    bag.clear();
    CHECK(draw::FromBag({L"a", L"a"}, &bag, L"", source) == L"a");
}

TEST(GreetingSceneSuggestsSoundsAndAVolume) {
    sg::Document d;
    std::wstring why;
    CHECK(Parses(kSounds + "<greeting sounds=\"hello night\" volume=\"0.8\"/>", &d, &why));
    if (!why.empty()) std::wprintf(L"    %s\n", why.c_str());
    CHECK(d.greeting.declared && d.greeting.sounds == (std::vector<std::wstring>{L"hello", L"night"}) && d.greeting.volume == 0.8);
    CHECK(d.FindAsset(L"hello")->label == L"Welcome back");
    CHECK(Parses(kSounds, &d) && !d.greeting.declared);
    CHECK(!Parses(kSounds + "<greeting/>"));                                  // no sound
    CHECK(!Parses(kSounds + "<greeting sounds=\"sky\"/>"));                  // a picture is not a sound
    CHECK(!Parses(kSounds + "<greeting sounds=\"hello hello\"/>"));
    CHECK(!Parses(kSounds + "<greeting sounds=\"hello\" volume=\"1.5\"/>"));
    CHECK(!Parses(kSounds + "<greeting sounds=\"hello\" when=\"$x\"/>"));    // defaults only, no conditions
    CHECK(!Parses(kSounds + "<greeting sounds=\"hello\"/><greeting sounds=\"night\"/>"));
    CHECK(!Parses(kSounds + "<greeting sounds=\"hello\"><fill/></greeting>"));
    CHECK(!Parses("<assets><image id=\"a\" file=\"a.png\" label=\"A\"/></assets>"));  // only sounds have labels
    CHECK(!Parses("<assets><sound id=\"a\" file=\"a.ogg\"/></assets>"));
    // A greeting is not a node: a scene still has to draw something.
    CHECK(!sg::Parse("<scene format=\"2\" name=\"t\">" + kSounds + "<greeting sounds=\"hello\"/></scene>", sg::Mode::Package, &d, &why));
    std::string many = "<assets>";
    for (int i = 0; i < 17; ++i) many += "<sound id=\"s" + std::to_string(i) + "\" file=\"s" + std::to_string(i) + ".wav\"/>";
    CHECK(!Parses(many + "</assets>"));
}

TEST(GreetingSoundsAreLibraryFilesTheRendererNeverGets) {
    sg::Document package, stored;
    std::wstring why;
    CHECK(Parses(kSounds + "<greeting sounds=\"hello\"/>", &package, &why));
    CHECK(sg::Stored(package, &stored, &why));
    if (!why.empty()) std::wprintf(L"    %s\n", why.c_str());
    const std::vector<std::wstring> files{L"sounds/hello.wav", L"sounds/night.wav", L"sounds/cheer.wav", L"textures/sky.tex"};
    CHECK(sg::LibraryFiles(stored) == files);
    CHECK(sg::SoundName(*stored.FindAsset(L"night")) == L"sounds/night.wav");
    CHECK(sg::IsSoundFile(L"sounds/night.wav") && !sg::IsSoundFile(L"textures/sky.tex") && !sg::IsSoundFile(L"audio.wav"));
    CHECK(!sg::Parse(Scene("<assets><sound id=\"a\" file=\"voice/a.wav\"/></assets>"), sg::Mode::Stored, &stored, &why));
    sg::Document baked;
    CHECK(sg::Bake(stored, {}, &baked, &why) && baked.greeting.declared);
}

TEST(GreetingFollowsTheSceneUntilTheThemeSaysOtherwise) {
    sg::Document d;
    CHECK(Parses(kSounds + "<greeting sounds=\"hello night\" volume=\"0.8\"/>", &d));
    auto files = [](const std::wstring &id, files::File *f) {
        if (id != kFileA) return false;
        f->id = id;
        f->name = L"mine.mp3";
        f->seconds = 2.5;
        f->path = L"C:\\lib\\files\\" + id + L".wav";
        return true;
    };
    greeting::Greeting g = greeting::Resolve(&d, L"C:\\lib\\wallpapers\\x", nullptr, files);
    CHECK(g.on && g.ownOn && std::abs(g.volume - 0.8f) < 1e-6 && g.sounds.size() == 2 && g.Plays());
    CHECK(g.sounds[0].ref == L"hello" && g.sounds[0].label == L"Welcome back" && g.sounds[0].scene &&
          g.sounds[0].path == L"C:\\lib\\wallpapers\\x\\sounds\\hello.wav");
    CHECK(g.offered.size() == 3 && g.offered[1].label == L"night");  // without a label, its id
    // The theme's own choices: off, quieter, a sound of its own and one of the scene's.
    ThemeOverrides o;
    o.greeting = false;
    o.greetingVolume = 0.3f;
    o.greetingSounds = std::vector<std::wstring>{kFileA, L"cheer", kFileB, L"gone"};
    g = greeting::Resolve(&d, L"C:\\lib\\wallpapers\\x", &o, files);
    CHECK(!g.on && !g.Plays() && std::abs(g.volume - 0.3f) < 1e-6);
    // A file that is not there, and a sound the scene does not have, are left out.
    CHECK(g.sounds.size() == 2 && g.sounds[0].label == L"mine.mp3" && !g.sounds[0].scene && g.sounds[1].ref == L"cheer");
    // A theme whose wallpaper is no scene is off with nothing, until the user adds sounds.
    g = greeting::Resolve(nullptr, L"", nullptr, files);
    CHECK(!g.on && !g.ownOn && g.sounds.empty() && g.offered.empty() && g.volume == 1.0f);
    ThemeOverrides mine;
    mine.greeting = true;
    mine.greetingSounds = std::vector<std::wstring>{kFileA};
    g = greeting::Resolve(nullptr, L"", &mine, files);
    CHECK(g.Plays() && g.sounds.size() == 1);
    // An empty list keeps it silent.
    mine.greetingSounds = std::vector<std::wstring>{};
    CHECK(!greeting::Resolve(&d, L"", &mine, files).Plays());
}

TEST(GreetingVolumeIsTheProductOfTheVolumes) {
    AudioSettings a;
    CHECK(GreetingGain(a, 1.0) == 0.0f);  // the audio system is off by default
    a.enabled = true;
    CHECK(std::abs(GreetingGain(a, 1.0) - 0.8f) < 1e-6);  // AnimeLogon's 80 % x greetings' 100 % x the theme's 1
    a.greeting.volume = 50;
    CHECK(std::abs(GreetingGain(a, 0.5) - 0.2f) < 1e-6);
    CHECK(GreetingGain(a, 2.0) == GreetingGain(a, 1.0) && GreetingGain(a, -1.0) == 0.0f);
    a.greeting.enabled = false;
    CHECK(GreetingGain(a, 1.0) == 0.0f);
}

TEST(ComponentSoundSettingsKeysRoundTrip) {
    // Off until switched on; then at their own volume, under the audio system's.
    std::vector<std::wstring> problems;
    const Settings none = ParseSettings(L"theme = default\r\n", &problems);
    CHECK(problems.empty() && !none.audio.components.enabled && none.audio.components.volume == 100);
    const Settings s = ParseSettings(L"theme = default\r\ncomponent_audio = true\r\ncomponent_audio_volume = 40\r\n", &problems);
    CHECK(problems.empty() && s.audio.components.enabled && s.audio.components.volume == 40);
    const Settings back = ParseSettings(SerializeSettings(s), &problems);
    CHECK(problems.empty() && back.audio.components.enabled && back.audio.components.volume == 40);
    ParseSettings(L"theme = default\r\ncomponent_audio = loud\r\ncomponent_audio_volume = 140\r\n", &problems);
    CHECK(problems.size() == 2);
}

TEST(GreetingSettingsKeysRoundTrip) {
    const std::wstring t = L"0123456789abcdef";
    std::vector<std::wstring> problems;
    Settings s = ParseSettings(L"theme = default\r\ngreeting_audio = false\r\ngreeting_audio_volume = 35\r\n"
                               L"theme." + t + L".greeting = true\r\ntheme." + t + L".greeting-volume = 0.4\r\n"
                               L"theme." + t + L".greeting-sounds = hello," + kFileA + L"\r\n",
                               &problems);
    CHECK(problems.empty() && !s.audio.greeting.enabled && s.audio.greeting.volume == 35);
    const ThemeOverrides &o = s.OverridesFor(t);
    CHECK(o.greeting && *o.greeting && o.greetingVolume && std::abs(*o.greetingVolume - 0.4f) < 1e-6);
    CHECK(o.greetingSounds && *o.greetingSounds == (std::vector<std::wstring>{L"hello", kFileA}));
    const Settings back = ParseSettings(SerializeSettings(s), &problems);
    CHECK(problems.empty() && SerializeSettings(back) == SerializeSettings(s));
    // An empty list is kept as one; a list out of shape is not taken.
    s = ParseSettings(L"theme = default\r\ntheme." + t + L".greeting-sounds = \r\n", &problems);
    CHECK(problems.empty() && s.OverridesFor(t).greetingSounds && s.OverridesFor(t).greetingSounds->empty());
    for (const std::wstring &bad : std::vector<std::wstring>{L"hello,hello", L"../x", L"Hello", L"hello,,night", std::wstring(65, L'a')}) {
        problems.clear();
        s = ParseSettings(L"theme = default\r\ntheme." + t + L".greeting-sounds = " + bad + L"\r\n", &problems);
        CHECK(!problems.empty() && !s.OverridesFor(t).greetingSounds);
    }
    problems.clear();
    s = ParseSettings(L"theme = default\r\ntheme." + t + L".greeting-volume = 1.5\r\n", &problems);
    CHECK(!problems.empty() && !s.OverridesFor(t).greetingVolume);
    CHECK(IsGreetingSoundRef(L"hello") && IsGreetingSoundRef(kFileA) && !IsGreetingSoundRef(L"") && !IsGreetingSoundRef(L"-a"));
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
    CHECK(!shown::Parse("format=1\nsession=1\ntheme=default\n", &back));
    CHECK(!shown::Parse("format=2\nsession=1\nat=5\ntheme=default\n", &back));
    CHECK(!shown::Parse("format=1\nsession=1\nsession=2\nat=5\ntheme=default\n", &back));
    CHECK(!shown::Parse("format=1\nsession=99999999999\nat=5\ntheme=default\n", &back));
}

TEST(GreetingPlaysAtEverySignInAndUnlock) {
    using app::arrival::Reached;
    constexpr uint64_t s = app::arrival::kTicksPerSecond, t0 = 133000000000000000ull;
    {
        app::arrival::Rule r;
        CHECK(r.Look(false, t0 + 5 * s, t0) == Reached::SignedIn);
        CHECK(r.Look(false, t0 + 6 * s, t0) == Reached::No);
        CHECK(r.Look(true, t0 + 60 * s, t0) == Reached::No && r.lockedAt() == t0 + 60 * s);
        CHECK(r.Look(true, t0 + 61 * s, t0) == Reached::No && r.lockedAt() == t0 + 60 * s);
        CHECK(r.Look(false, t0 + 90 * s, t0) == Reached::Unlocked);
        CHECK(r.Look(true, t0 + 100 * s, t0) == Reached::No && r.lockedAt() == t0 + 100 * s);
        CHECK(r.Look(false, t0 + 101 * s, t0) == Reached::Unlocked);  // every unlock, however soon
    }
    {
        app::arrival::Rule r;
        CHECK(r.Look(false, t0 + 600 * s, t0) == Reached::No);  // started again long after the sign-in
    }
    // shown.ini's theme when it is the screen the person came from; otherwise the one shown now.
    using app::arrival::CameFrom;
    const uint64_t boot = t0 - 3600 * s;
    CHECK(CameFrom(Reached::Unlocked, 2, t0 + 61 * s, 2, t0 + 60 * s, t0, boot));
    CHECK(CameFrom(Reached::Unlocked, 2, t0 + 55 * s, 2, t0 + 60 * s, t0, boot));   // seen a little late
    CHECK(!CameFrom(Reached::Unlocked, 2, t0 + 10 * s, 2, t0 + 60 * s, t0, boot));  // an earlier lock's
    CHECK(!CameFrom(Reached::Unlocked, 1, t0 + 61 * s, 2, t0 + 60 * s, t0, boot));  // another session's
    CHECK(CameFrom(Reached::SignedIn, 2, t0 - 600 * s, 2, 0, t0, boot));             // the screen signed in from
    CHECK(!CameFrom(Reached::SignedIn, 2, boot - s, 2, 0, t0, boot));                // before the machine started
    CHECK(!CameFrom(Reached::SignedIn, 2, t0 + 60 * s, 2, 0, t0, boot));             // after the sign-in
}

TEST(GreetingRemembersItsDrawsAcrossRestarts) {
    app::arrival::Memory m;
    m.signedIn = 133000000000000000ull;
    m.themes[L"0123456789abcdef"] = {L"hello", {L"night", kFileA}};
    m.themes[L"default"] = {L"", {}};
    const app::arrival::Memory back = app::arrival::Memory::Parse(m.Serialize());
    CHECK(back.signedIn == m.signedIn && back.themes.size() == 2);
    CHECK(back.themes.at(L"0123456789abcdef").last == L"hello" &&
          back.themes.at(L"0123456789abcdef").bag == (std::vector<std::wstring>{L"night", kFileA}));
    // What it cannot read is forgotten, the rest kept.
    const app::arrival::Memory odd = app::arrival::Memory::Parse(L"junk\r\nsigned-in|7\r\n|x|y\r\n0123456789abcdef|a|b,c\r\n");
    CHECK(odd.signedIn == 7 && odd.themes.size() == 1 && odd.themes.at(L"0123456789abcdef").bag.size() == 2);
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
