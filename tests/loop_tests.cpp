// How a looping wallpaper video and its sound go back to their start: <wallpaper crossfade>,
// <music crossfade>, theme.<id>.crossfade and .music-crossfade, and the arithmetic the player and
// the sound share (overlay/src/looping.h).
#include "check.h"

#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#include "animelogon/music.h"
#include "animelogon/settings.h"
#include "animelogon/theme.h"
#include "looping.h"
#include "plan.h"

using namespace animelogon;

namespace {

constexpr auto npos = std::string::npos;

std::string ThemeText(const char *format, const std::string &inside) {
    return std::string("<theme format=\"") + format + "\" name=\"t\">" + inside + "</theme>";
}

bool Parses(const std::string &text, theme::Theme *out = nullptr) {
    theme::Theme t;
    const bool ok = theme::Parse(text, theme::Form::Installed, &t, nullptr);
    if (out) *out = t;
    return ok;
}

const std::string kWallpaper = "<wallpaper ref=\"default\" fit=\"fill\"";

// A file of `frames` stereo frames whose every sample is its frame's number times `step`.
struct Counting {
    uint64_t frames = 0;
    int step = 1;
    bool Read(uint64_t at, uint64_t count, int16_t *dst) const {
        if (at + count > frames) return false;
        for (uint64_t i = 0; i < count; ++i) dst[i * 2] = dst[i * 2 + 1] = (int16_t)((at + i) * step);
        return true;
    }
};

// What looping::Fill gives at one frame, worked out on its own.
int Expected(const looping::Sound &s, const Counting &file, uint64_t n) {
    const uint64_t period = s.period(), round = n / period, into = n % period;
    auto at = [&](uint64_t f) { return f < s.file ? (double)(int16_t)(f * file.step) : 0.0; };
    if (round == 0 || into >= s.fade) return (int)at(into);
    const double angle = ((double)into + 0.5) * (1.5707963267948966 / (double)s.fade);
    return (int)std::lround(at(into) * std::sin(angle) + at(period + into) * std::cos(angle));
}

std::vector<int16_t> Filled(const looping::Sound &s, const Counting &file, uint64_t from, uint64_t count) {
    std::vector<int16_t> out(count * 2, 12345);
    const bool ok = looping::Fill(out.data(), count, from, s,
                                  [&](uint64_t at, uint64_t n, int16_t *dst) { return file.Read(at, n, dst); });
    CHECK(ok);
    return out;
}

}  // namespace

TEST(ThemesSayHowTheirVideoLoops) {
    theme::Theme t;
    // Nothing said: a crossfade of a second, and nothing written back, so the theme stays format 1.
    CHECK(Parses(ThemeText("1", kWallpaper + "/>"), &t) && t.crossfade == kCrossfadeDefault && kCrossfadeDefault == 1.0f);
    CHECK(theme::Normalize(t).find("crossfade") == npos && theme::Normalize(t).find("format=\"1\"") != npos);
    // Only in format 2: an AnimeLogon from before it calls the theme one for a newer AnimeLogon.
    CHECK(!Parses(ThemeText("1", kWallpaper + " crossfade=\"1\"/>")));
    CHECK(Parses(ThemeText("2", kWallpaper + " blur=\"1\" crossfade=\"1.5\"/>"), &t) && t.crossfade == 1.5f);
    const std::string text = theme::Normalize(t);
    CHECK(text.find("format=\"2\"") != npos && text.find("crossfade=\"1.5\"") != npos);
    theme::Theme again;
    CHECK(Parses(text, &again) && again.crossfade == 1.5f && again.blur == 1.0f);
    // A cut is said, and written back with format 2.
    CHECK(Parses(ThemeText("2", kWallpaper + " crossfade=\"0\"/>"), &t) && t.crossfade == 0.0f);
    CHECK(theme::Normalize(t).find("crossfade=\"0\"") != npos && theme::Normalize(t).find("format=\"2\"") != npos);
    CHECK(Parses(ThemeText("2", kWallpaper + " crossfade=\"5\"/>"), &t) && t.crossfade == kCrossfadeMax);
    for (const char *bad : {"-1", "5.1", "soft", "", "1 "})
        CHECK(!Parses(ThemeText("2", kWallpaper + " crossfade=\"" + bad + "\"/>")));

    // A music file's own, on <music>; written with the music.
    CHECK(Parses(ThemeText("2", kWallpaper + "/><music ref=\"video\" crossfade=\"2\"/>"), &t) && t.musicCrossfade == 2.0f);
    CHECK(theme::Normalize(t).find("<music ref=\"video\" crossfade=\"2\"") != npos);
    CHECK(!Parses(ThemeText("2", kWallpaper + "/><music ref=\"video\" crossfade=\"6\"/>")));
    theme::Theme plain;
    CHECK(Parses(ThemeText("2", kWallpaper + "/>"), &plain) && plain.musicCrossfade == kCrossfadeDefault);
    CHECK(theme::Normalize(plain).find("<music") == npos);
    CHECK(Parses(ThemeText("2", kWallpaper + "/><music ref=\"video\" crossfade=\"0\"/>"), &t) && t.musicCrossfade == 0.0f);
    CHECK(theme::Normalize(t).find("<music ref=\"video\" crossfade=\"0\"") != npos);
}

TEST(SettingsSayHowAThemesVideoAndMusicLoop) {
    const std::wstring id = L"0123456789abcdef";
    std::vector<std::wstring> problems;
    const Settings s = ParseSettings(L"theme = default\r\ntheme." + id + L".crossfade = 1.5\r\ntheme." + id +
                                         L".music-crossfade = 3\r\ntheme.default.crossfade = 9\r\n",
                                     &problems);
    const ThemeOverrides &o = s.OverridesFor(id);
    CHECK(o.crossfade && *o.crossfade == 1.5f && o.musicCrossfade && *o.musicCrossfade == 3.0f);
    CHECK(!s.OverridesFor(L"default").crossfade && problems.size() == 1);
    const std::wstring text = SerializeSettings(s);
    CHECK(text.find(L"theme." + id + L".crossfade = 1.5") != std::wstring::npos);
    CHECK(text.find(L"theme." + id + L".music-crossfade = 3") != std::wstring::npos);
    const Settings back = ParseSettings(text);
    CHECK(back.OverridesFor(id).crossfade == 1.5f && back.OverridesFor(id).musicCrossfade == 3.0f);
    // In place of the theme's own, and so in what an exported theme carries.
    const theme::Theme edited = theme::Edited(theme::Default(), o);
    CHECK(edited.crossfade == 1.5f && edited.musicCrossfade == 3.0f);
    CHECK(theme::Normalize(edited).find("format=\"2\"") != npos);

    // The music's: the user's, else the theme's.
    theme::Theme own;
    own.musicCrossfade = 2.0f;
    music::Music m = music::Resolve(own, nullptr, nullptr, nullptr);
    CHECK(m.crossfade == 2.0f && m.ownCrossfade == 2.0f);
    m = music::Resolve(own, &o, nullptr, nullptr);
    CHECK(m.crossfade == 3.0f && m.ownCrossfade == 2.0f);
}

TEST(TheLogonScreenPlansAVideosCrossfade) {
    // Only a video wallpaper's; whatever stands in for it loops with nothing to crossfade.
    plan::Wallpaper video;
    video.source = plan::Source::Video;
    video.id = L"1111111111111111";
    video.crossfade = 1.0f;
    std::vector<plan::Wallpaper> shown = {video};
    CHECK(plan::ShowBuiltInInstead(&shown, video.id).size() == 1 && shown[0].source == plan::Source::Gradient);
}

TEST(ACrossfadeIsWholeStepsAndAtMostAThirdOfTheLoop) {
    const double frame = 1.0 / 30.0;
    CHECK(std::fabs(looping::CrossfadeSeconds(1.0, 12.0, frame) - 1.0) < 1e-9);
    CHECK(std::fabs(looping::CrossfadeSeconds(0.51, 12.0, frame) - 15 * frame) < 1e-9);  // to the nearest frame
    CHECK(std::fabs(looping::CrossfadeSeconds(5.0, 6.0, frame) - 2.0) < 1e-9);            // a third of 6 s
    CHECK(std::fabs(looping::CrossfadeSeconds(5.0, 1.0, frame) - 10 * frame) < 1e-9);     // 0.333 s: 10 frames, not 10.5
    CHECK(looping::CrossfadeSeconds(0.04, 12.0, frame) == 0.0);  // one frame is no crossfade
    CHECK(looping::CrossfadeSeconds(0.0, 12.0, frame) == 0.0);
    CHECK(looping::CrossfadeSeconds(1.0, 0.0, frame) == 0.0);    // a file that does not say how long it is
    CHECK(looping::CrossfadeSeconds(1.0, 12.0, 0.0) == 0.0);
}

TEST(TheOutgoingTimeRoundFadesOverTheStartOfTheNext) {
    // Time rounds of 4 s, the next fading in over the first second of each.
    CHECK(looping::Outgoing(0.0, 4.0, 1.0) == 0.0);  // nothing came before the first
    CHECK(looping::Outgoing(0.5, 4.0, 1.0) == 0.0);
    CHECK(looping::Outgoing(3.9, 4.0, 1.0) == 0.0);
    CHECK(looping::Outgoing(4.0, 4.0, 1.0) == 1.0);
    CHECK(std::fabs(looping::Outgoing(4.25, 4.0, 1.0) - 0.75) < 1e-9);
    CHECK(looping::Outgoing(5.0, 4.0, 1.0) == 0.0);
    CHECK(looping::Outgoing(30 * (1.0 / 30.0), 24 * (1.0 / 30.0), 6 * (1.0 / 30.0)) == 0.0);  // 0.19999...: the end
    CHECK(looping::Outgoing(7.0, 4.0, 1.0) == 0.0);
    CHECK(std::fabs(looping::Outgoing(8.5, 4.0, 1.0) - 0.5) < 1e-9);
    // A seam that rounding leaves a hair short of is the seam: the next time round has begun.
    const double period = 0.8, seam = 3.0 * period;
    CHECK(looping::RoundOf(seam, period) == 3.0 && looping::RoundOf(seam - 1e-12, period) == 3.0);
    CHECK(looping::Outgoing(24 * (1.0 / 30.0), 24 * (1.0 / 30.0), 6 * (1.0 / 30.0)) == 1.0);
    CHECK(looping::Outgoing(9.0, 4.0, 0.0) == 0.0);  // a cut
}

TEST(TheSoundIsMixedAcrossTheSeamAtEqualPower) {
    const Counting file{100, 100};
    looping::Sound s;
    s.loop = 100;
    s.fade = 20;
    s.file = 100;
    CHECK(s.period() == 80);
    // One run across a first time round, two seams and the parts between, against each frame worked
    // out on its own.
    const std::vector<int16_t> out = Filled(s, file, 0, 250);
    int wrong = 0;
    for (uint64_t n = 0; n < 250; ++n) {
        const int want = Expected(s, file, n);
        if (out[n * 2] != want || out[n * 2 + 1] != want) ++wrong;
    }
    CHECK(wrong == 0);
    // The first time round is the file as it is; past the overlap, the start of the file again.
    CHECK(out[79 * 2] == 7900);
    CHECK(out[100 * 2] == 2000);  // time round 1, 20 frames in
    // At the seam nearly all of it is the end of the time round before.
    CHECK(std::abs(out[80 * 2] - 8000) < 10);
    // Starting anywhere gives the same frames as the one run.
    const std::vector<int16_t> part = Filled(s, file, 77, 30);
    CHECK(std::equal(part.begin(), part.end(), out.begin() + 77 * 2));
    // Equal power: two copies of one level add up to about 1.41 times it in the middle of the
    // overlap -- as loud as either alone when the two are unrelated, as at a seam that does not join.
    std::vector<int16_t> level(2 * 120);
    auto constant = [](uint64_t, uint64_t count, int16_t *dst) {
        for (uint64_t i = 0; i < count * 2; ++i) dst[i] = 1000;
        return true;
    };
    CHECK(looping::Fill(level.data(), 120, 0, s, constant));
    CHECK(level[50 * 2] == 1000 && std::abs(level[90 * 2] - 1413) <= 1);

    // A file shorter than the loop is silent past its end, the outgoing part too.
    looping::Sound shortFile = s;
    shortFile.file = 90;
    const std::vector<int16_t> shorter = Filled(shortFile, file, 0, 200);
    wrong = 0;
    for (uint64_t n = 0; n < 200; ++n)
        if (shorter[n * 2] != Expected(shortFile, file, n)) ++wrong;
    CHECK(wrong == 0);
    // Time round 1, 15 frames in: the outgoing frame, 95, is past the file's end; only the start sounds.
    CHECK(shorter[95 * 2] == (int16_t)std::lround(1500 * std::sin(15.5 * (1.5707963267948966 / 20))));

    // Without a crossfade it wraps at the loop, as it always did.
    looping::Sound cut = s;
    cut.fade = 0;
    const std::vector<int16_t> wrapped = Filled(cut, file, 95, 10);
    CHECK(wrapped[0] == 9500 && wrapped[4 * 2] == 9900 && wrapped[5 * 2] == 0 && wrapped[9 * 2] == 400);

    // A read that fails, fails the fill.
    looping::Sound big;
    big.loop = big.file = 200;  // more than the file can give
    std::vector<int16_t> sink(2 * 150);
    CHECK(!looping::Fill(sink.data(), 150, 0, big, [&](uint64_t at, uint64_t n, int16_t *dst) { return file.Read(at, n, dst); }));
}
