// The audio spectrum: reading bands out of the sound (spectrum.h), the <spectrum> element of the
// component format and the built-in component that uses it, and drawing it.
#include "check.h"

#include <algorithm>
#include <functional>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "animelogon/alc.h"
#include "animelogon/alcrender.h"
#include "animelogon/components.h"
#include "animelogon/skin.h"
#include "animelogon/skinpreview.h"
#include "animelogon/spectrum.h"
#include "animelogon/text.h"
#include "animelogon/audiocapture.h"

#include "format1_builtins.h"

using namespace animelogon;

namespace {

constexpr float kRate = 48000.0f;

// `seconds` of a sine wave at `hz`, at `amplitude` of full scale.
std::vector<float> Sine(float hz, float amplitude, double seconds = 0.1) {
    std::vector<float> out((size_t)(kRate * seconds));
    for (size_t i = 0; i < out.size(); ++i) out[i] = amplitude * (float)std::sin(2.0 * 3.14159265358979 * hz * i / kRate);
    return out;
}

spectrum::Frame FrameOf(const std::vector<float> &samples, double seconds) {
    spectrum::Analyzer analyzer;
    spectrum::Frame frame;
    analyzer.Run(samples.data(), samples.size(), kRate, seconds, &frame);
    return frame;
}

const wchar_t *const kMinimal = LR"(<component format="1" name="t"><panel><line>%s</line></panel></component>)";

bool ParsesWith(const std::wstring &inLine) {
    std::wstring text(kMinimal);
    text.replace(text.find(L"%s"), 2, inLine);
    skin::Skin s;
    return skin::Parse(ToUtf8(text), &s, nullptr);
}

}  // namespace

TEST(SpectrumFindsASineInItsBand) {
    const spectrum::Frame frame = FrameOf(Sine(1000.0f, 0.5f), 0.0);
    CHECK(frame.sound);
    CHECK(std::fabs(frame.binHz - kRate / 4096.0f) < 0.01f);
    // A sine of amplitude a adds up to a*a across its bins.
    float total = 0.0f;
    for (float p : frame.power) total += p;
    CHECK(std::fabs(total - 0.25f) < 0.02f);
    std::vector<float> levels;
    spectrum::Targets(frame, {32, 40.0f, 16000.0f, 1.0f, 0.5f}, &levels);
    CHECK(levels.size() == 32);
    // 1 kHz is log2(1000/40) / log2(16000/40) of the way along: band 17 of 32.
    const size_t loudest = (size_t)(std::max_element(levels.begin(), levels.end()) - levels.begin());
    CHECK(loudest == 17);
    CHECK(levels[loudest] == 1.0f);
    // Two octaves away there is nothing to speak of.
    CHECK(levels[6] < 0.1f && levels[28] < 0.1f);
}

TEST(SpectrumIsAtRestInSilence) {
    const spectrum::Frame quiet = FrameOf(std::vector<float>(4096, 0.0f), 0.0);
    CHECK(!quiet.sound);
    std::vector<float> levels;
    spectrum::Targets(quiet, {}, &levels);
    CHECK(levels.size() == 64 && *std::max_element(levels.begin(), levels.end()) == 0.0f);
    // An empty frame -- no device yet -- is silence too.
    spectrum::Targets(spectrum::Frame{}, {}, &levels);
    CHECK(levels.size() == 64 && *std::max_element(levels.begin(), levels.end()) == 0.0f);
    spectrum::Bands bands;
    for (int i = 0; i < 10; ++i) bands.Follow({{}, 0.0f, false, i / 60.0}, {});
    CHECK(!bands.Moving() && bands.presence() == 0.0f);
}

TEST(SpectrumRisesQuicklyAndFallsBackSlowly) {
    const std::vector<float> tone = Sine(500.0f, 0.5f);
    const spectrum::Shape shape{16, 40.0f, 16000.0f, 1.0f, 0.5f};
    std::vector<float> target;
    spectrum::Targets(FrameOf(tone, 0.0), shape, &target);
    const size_t band = (size_t)(std::max_element(target.begin(), target.end()) - target.begin());
    spectrum::Bands bands;
    double t = 0.0;
    for (; t < 0.15; t += 1.0 / 60.0) bands.Follow(FrameOf(tone, t), shape);
    CHECK(bands.levels()[band] > 0.9f * target[band]);
    CHECK(bands.presence() > 0.3f && bands.Moving());
    // Silence: a tenth of a second later the band is still well up, and its peak above it.
    for (const double end = t + 0.1; t < end; t += 1.0 / 60.0) bands.Follow({{}, 0.0f, false, t}, shape);
    CHECK(bands.levels()[band] > 0.3f);
    CHECK(bands.peaks()[band] > bands.levels()[band]);
    // Some seconds on, everything is at rest and nothing has to be drawn.
    for (const double end = t + 5.0; t < end; t += 1.0 / 60.0) bands.Follow({{}, 0.0f, false, t}, shape);
    CHECK(bands.levels()[band] == 0.0f && bands.peaks()[band] == 0.0f && bands.presence() == 0.0f);
    CHECK(!bands.Moving());
}

TEST(SpectrumSensitivityRaisesTheBands) {
    const spectrum::Frame frame = FrameOf(Sine(2000.0f, 0.02f), 0.0);
    std::vector<float> plain, keen;
    spectrum::Targets(frame, {16, 40.0f, 16000.0f, 1.0f, 0.5f}, &plain);
    spectrum::Targets(frame, {16, 40.0f, 16000.0f, 3.0f, 0.5f}, &keen);
    const size_t band = (size_t)(std::max_element(plain.begin(), plain.end()) - plain.begin());
    CHECK(plain[band] > 0.0f && plain[band] < 1.0f && keen[band] > plain[band]);
    // The sample previews show is like music: every band up some way, none of them flat.
    std::vector<float> sample;
    spectrum::Targets(spectrum::Sample(), {64, 40.0f, 16000.0f, 1.0f, 0.5f}, &sample);
    const float lowest = *std::min_element(sample.begin(), sample.end());
    const float highest = *std::max_element(sample.begin(), sample.end());
    CHECK(lowest > 0.2f && highest - lowest > 0.2f);
}

TEST(SpectrumElementIsPartOfTheFormat) {
    CHECK(ParsesWith(L"<spectrum/>"));
    CHECK(ParsesWith(L"<spectrum bands=\"32\" mode=\"area\" direction=\"both\" bass=\"middle\" gradient=\"vertical\" "
                     L"colors=\"#FF0000 0%, #00FF00 40.5%, #0000FF80 100%\" flow=\"4\" peak=\"0.5\" low=\"60\" high=\"12000\"/>"));
    CHECK(ParsesWith(L"<spectrum gradient=\"level\" colors=\"#FFFFFF 0%\"/>"));
    CHECK(!ParsesWith(L"<spectrum colors=\"#FF0000\"/>"));  // a colour needs its place
    CHECK(!ParsesWith(L"<spectrum gradient=\"none\"/>"));
    CHECK(ParsesWith(L"<text value=\"{time}\"/><spectrum space=\"0.5\" when=\"media.state=playing\"/>"));
    CHECK(!ParsesWith(L"<spectrum value=\"{time}\"/>"));  // it names no data
    CHECK(!ParsesWith(L"<spectrum bands=\"3\"/>"));
    CHECK(!ParsesWith(L"<spectrum bands=\"32.5\"/>"));
    CHECK(!ParsesWith(L"<spectrum mode=\"dots\"/>"));
    CHECK(!ParsesWith(L"<spectrum><text value=\"x\"/></spectrum>"));
}

// The <spectrum> of the built-in spectrum's boxes, as drawn.
const skin::Text &SpectrumOf(const skin::Resolved &r) {
    static const skin::Text none;
    const skin::Text *found = nullptr;
    std::function<void(const skin::Box &)> walk = [&](const skin::Box &b) {
        if (!found && b.tag == L"spectrum" && b.item) found = &*b.item;
        for (const skin::Box &c : b.children) walk(c);
    };
    if (!r.panels.empty() && r.panels[0].root) walk(*r.panels[0].root);
    return found ? *found : none;
}

TEST(SpectrumComponentComesBuiltIn) {
    skin::Skin s;
    CHECK(IsBuiltInComponent(L"spectrum") && BuiltInComponent(L"spectrum", &s));
    CHECK(skin::SourcesOf(s) == std::vector<data::Source>{data::Source::Audio});
    CHECK(std::wstring(data::LabelOf(data::Source::Audio)) == L"音频");
    // A wide band of bars at the bottom of the screen, coloured left to right.
    skin::Resolved r = skin::Resolve(s, {});
    CHECK(r.panels.size() == 1 && r.panels[0].anchor == 7);
    CHECK(skin::Listens(r) && !skin::Listens(skin::Resolve(Format1Clock(), {})));
    const skin::Text &t = SpectrumOf(r);
    CHECK(t.spectrum && t.audio.bands == 64);
    CHECK(t.audio.mode == skin::Mode::Bars && t.audio.gradient == skin::Gradient::Horizontal && t.audio.idleOpacity == 1.0f);
    // Its settings at the top, in its group of the Properties card, and its ready-made shadow.
    r = skin::Resolve(s, {{L"bands", L"32"}, {L"mode", L"line"}, {L"hide", L"on"}, {L"spectrum.bass", L"middle"},
                          {L"spectrum.peak", L"0.8"}, {L"sensitivity", L"2.5"}, {L"shadow.opacity", L"0.5"}});
    const skin::Text &u = SpectrumOf(r);
    CHECK(u.audio.bands == 32 && u.audio.mode == skin::Mode::Line && u.audio.idleOpacity == 0.0f);
    CHECK(u.audio.bass == skin::Bass::Middle && u.audio.peak == 0.8f && u.audio.sensitivity == 2.5f);
    CHECK(r.panels[0].shadows.size() == 1 && r.panels[0].shadows[0].opacity == 0.5f);
    CHECK(skin::Accepts(s, L"bands", L"100") && !skin::Accepts(s, L"bands", L"200") && skin::Accepts(s, L"bands", L"4"));
    CHECK(s.Find(L"colors") && s.Find(L"colors")->kind == skin::SettingKind::Colors && skin::Accepts(s, L"colors", L"#FF0000 0%"));
    CHECK(!skin::Accepts(s, L"bands", L"129") && skin::Accepts(s, L"bands", L"128"));
    CHECK(skin::Accepts(s, L"spectrum.peak", L"1") && skin::Accepts(s, L"p1.anchor", L"top") && !skin::Accepts(s, L"p1.l1.a1.peak", L"1"));
    const alc::Group *group = s.format2 ? s.format2->FindGroup(L"spectrum") : nullptr;
    CHECK(group && group->properties && group->label == L"频谱" && group->toggle == L"spectrum.show");
    CHECK(s.format2 && s.format2->FindGroup(L"shadow") && s.format2->FindGroup(L"animation"));
    // A number's unit as the page shows it.
    CHECK(s.Find(L"spectrum.gap") && s.Find(L"spectrum.gap")->unit == L"percent" && s.Find(L"spectrum.low")->unit == L"hz");
    CHECK(s.Find(L"flow") && s.Find(L"flow")->unit == L"seconds" && s.Find(L"flow")->zeroNone);
    // A low frequency as high as the high one still leaves the bands an octave to spread over.
    const skin::Resolved low = skin::Resolve(s, {{L"spectrum.low", L"1000"}, {L"spectrum.high", L"1000"}});
    const skin::Text &v = SpectrumOf(low);
    CHECK(v.audio.low == 1000.0f && v.audio.high == 2000.0f);
}

// What 1.0 kept for a placement of the spectrum, under its format 1 keys, is read under its keys now:
// settings by their ids, the spectrum's own adjustments in its group, its shadow and how it comes in
// in the ready-made groups, where it is and how large on the panel. An adjustment wins over the
// setting that fed it, as in 1.0.
TEST(SpectrumKeepsWhat10Kept) {
    const skin::Values old = {{L"position", L"top"},          {L"size", L"9"},           {L"mode", L"line"},
                              {L"p1.l1.a1.mode", L"area"},     {L"p1.l1.a1.length", L"20"}, {L"p1.l1.a1.bass", L"middle"},
                              {L"p1.l1.a1.idle-opacity", L"0.3"}, {L"p1.s1.opacity", L"0.6"}, {L"p1.enter", L"rise"},
                              {L"p1.opacity", L"0.8"},         {L"p1.offset-x", L"4"},      {L"hide", L"off"}};
    const skin::Values now = Migrated(L"spectrum", old);
    const skin::Values expected = {{L"p1.anchor", L"top"},  {L"p1.size", L"9"},          {L"mode", L"area"},
                                   {L"width", L"20"},       {L"spectrum.bass", L"middle"}, {L"idle_opacity", L"0.3"},
                                   {L"shadow.opacity", L"0.6"}, {L"animation.effect", L"rise"}, {L"opacity", L"0.8"},
                                   {L"p1.offset-x", L"4"},  {L"hide", L"off"}};
    CHECK(now == expected);
    CHECK(Migrated(L"0123456789abcdef", old) == old);  // an imported component keeps its keys
    CHECK(OldKeys(L"spectrum", L"mode") == std::vector<std::wstring>{L"p1.l1.a1.mode"});
    CHECK(OldKeys(L"spectrum", L"shadow.color") == std::vector<std::wstring>{L"p1.s1.color"} && OldKeys(L"spectrum", L"hide").empty());
    // Every value moved is one the component takes, and draws.
    skin::Skin s;
    CHECK(BuiltInComponent(L"spectrum", &s));
    for (const auto &[key, value] : now) CHECK(skin::Accepts(s, key, value));
    const skin::Resolved r = skin::Resolve(s, now);
    CHECK(r.panels.size() == 1 && r.panels[0].anchor == 1 && r.panels[0].size == 9.0f && r.panels[0].root &&
          r.panels[0].root->style.opacity == 0.8f);
    CHECK(r.panels[0].enter == skin::Enter::Rise && r.panels[0].shadows.size() == 1 && r.panels[0].shadows[0].opacity == 0.6f);
    const skin::Text &t = SpectrumOf(r);
    CHECK(t.audio.mode == skin::Mode::Area && t.audio.bass == skin::Bass::Middle && t.audio.idleOpacity == 0.3f);
}

// The built-in spectrum, written in format 2, looks as the format 1 one 1.0 had: drawn as it comes and
// with what 1.0 kept for a placement (its old keys on the old one, moved to its keys on the new one),
// the two pictures are the same but for a few edge pixels.
TEST(SpectrumLooksAsIn10) {
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    skin::Skin now, before;
    CHECK(BuiltInComponent(L"spectrum", &now) && skin::Parse(ToUtf8(kFormat1Spectrum), &before, nullptr));
    Picture background;
    background.width = 960;
    background.height = 540;
    background.bgra.assign((size_t)960 * 540 * 4, 0);
    // A grey ground, so that the shadows show.
    for (size_t i = 0; i < background.bgra.size(); i += 4) background.bgra[i] = background.bgra[i + 1] = background.bgra[i + 2] = 96, background.bgra[i + 3] = 255;
    SkinPreview preview;
    const RegionalFormat us{L"en-US", L"h:mm tt", L"dddd, MMMM d, yyyy"};
    auto draw = [&](const skin::Skin &s, const skin::Values &v, Picture *out) {
        return preview.Render(background, skin::Resolve(s, v), ClockStyle{}, us, SYSTEMTIME{}, out);
    };
    // The share of pixels that differ by more than a little in any channel.
    auto apart = [&](const skin::Values &old) {
        Picture a, b;
        if (!draw(before, old, &a) || !draw(now, Migrated(L"spectrum", old), &b) || a.bgra.size() != b.bgra.size()) return 1.0;
        size_t off = 0;
        for (size_t i = 0; i < a.bgra.size(); i += 4)
            for (int c = 0; c < 3; ++c)
                if (std::abs((int)a.bgra[i + c] - (int)b.bgra[i + c]) > 12) {
                    ++off;
                    break;
                }
        return (double)off / (a.bgra.size() / 4);
    };
    const std::vector<skin::Values> cases = {
        {},
        {{L"position", L"top"}, {L"size", L"9"}, {L"mode", L"line"}, {L"p1.s1.opacity", L"0.6"}, {L"p1.s1.color", L"#203040"}},
        {{L"width", L"30"}, {L"bands", L"32"}, {L"direction", L"both"}, {L"p1.l1.a1.bass", L"middle"}, {L"p1.l1.a1.peak", L"0.8"},
         {L"p1.l1.a1.gap", L"0.1"}, {L"p1.l1.a1.radius", L"0"}, {L"gradient", L"vertical"}, {L"p1.opacity", L"0.7"}},
        {{L"mode", L"area"}, {L"p1.l1.a1.length", L"20"}, {L"p1.l1.a1.height", L"2"}, {L"p1.l1.a1.floor", L"0.2"},
         {L"colors", L"#FF0000 0%, #00FF00 100%"}, {L"p1.offset-x", L"-10"}, {L"p1.margin", L"12"}},
    };
    // A spectrum wider than its display is cut to the room between the margins in format 1; written
    // in CSS it is at most the display's width less the default margins, and a panel still too wide
    // is drawn smaller as a whole (the last two cases), thinner as well as shorter.
    for (const skin::Values &c : cases) {
        const double share = apart(c);
        std::printf("  differing pixels: %.4f%%\n", share * 100);
        CHECK(share < (&c - cases.data() >= 2 ? 0.08 : 0.01));
    }
    if (SUCCEEDED(co)) CoUninitialize();
}

// The output device opens for listening and hands over its samples -- silence, while it plays
// nothing, which the test never makes it do. A machine without one (a CI runner) is passed over.
TEST(SpectrumListensToTheOutputDevice) {
    AudioCapture capture;
    capture.Start();
    std::vector<float> samples;
    float rate = 0.0f;
    bool open = false;
    for (int i = 0; i < 60 && !open; ++i) {
        Sleep(50);
        open = capture.Latest(&samples, &rate);
    }
    if (!open) {
        std::printf("  no output device to listen to here -- skipped\n");
        capture.Stop();
        return;
    }
    CHECK(rate >= 8000.0f && rate <= 384000.0f);
    // A tenth of a second on there is a whole window to analyse (about 85 ms), even with nothing
    // playing.
    Sleep(150);
    CHECK(capture.Latest(&samples, &rate) && samples.size() == spectrum::Analyzer::SizeFor(rate));
    spectrum::Analyzer analyzer;
    spectrum::Frame frame;
    analyzer.Run(samples.data(), samples.size(), rate, 0.0, &frame);
    CHECK(frame.power.size() == spectrum::Analyzer::SizeFor(rate) / 2 + 1);
    const ULONGLONG before = GetTickCount64();
    capture.Stop();
    CHECK(GetTickCount64() - before < 1500);
    CHECK(!capture.Latest(&samples, &rate));
}

// What the device plays, read as one channel: stereo sound -- left and right, every other channel
// silent -- reads as loud on a stereo device, a 5.1 one and a 7.1 one; the low-frequency channel never
// counts; a mono device's channel counts whole.
TEST(SpectrumReadsStereoAsLoudOnASurroundDevice) {
    constexpr uint32_t kStereo = 0x3, kFive = 0x3F, kSeven = 0x63F;  // KSAUDIO_SPEAKER_STEREO, _5POINT1, _7POINT1_SURROUND
    auto mono = [](const std::vector<float> &w, const std::vector<float> &frame) {
        float sum = 0.0f;
        for (size_t c = 0; c < frame.size(); ++c) sum += w[c] * frame[c];
        return sum;
    };
    const float stereo = mono(MonoWeights(2, kStereo), {0.4f, 0.2f});
    CHECK(std::fabs(stereo - 0.3f) < 1e-6f);
    CHECK(std::fabs(mono(MonoWeights(6, kFive), {0.4f, 0.2f, 0, 0, 0, 0}) - stereo) < 1e-6f);
    CHECK(std::fabs(mono(MonoWeights(8, kSeven), {0.4f, 0.2f, 0, 0, 0, 0, 0, 0}) - stereo) < 1e-6f);
    CHECK(std::fabs(mono(MonoWeights(2, 0), {0.4f, 0.2f}) - stereo) < 1e-6f);
    // The low-frequency channel is the fourth in 5.1 and 7.1, with a mask or without one.
    CHECK(MonoWeights(6, kFive)[3] == 0.0f && MonoWeights(8, kSeven)[3] == 0.0f && MonoWeights(6, 0)[3] == 0.0f);
    CHECK(MonoWeights(6, kFive)[2] == 0.5f);  // the centre counts
    // A mask without one leaves every channel in.
    for (float w : MonoWeights(4, 0x33)) CHECK(w == 0.5f);
    CHECK(MonoWeights(1, 0x4) == std::vector<float>{1.0f});
}

// A spectrum's colours: one to eight, each at its place along the gradient.
TEST(SpectrumColoursAreStopsAlongAGradient) {
    // Two colours may be at one place, whichever it is: one ends there and the other begins.
    for (int at = 0; at <= 1000; ++at) {
        const std::wstring place = std::to_wstring(at / 10) + L"." + std::to_wstring(at % 10) + L"%";
        std::vector<skin::Stop> both;
        if (!skin::ParseStops(L"#FF0000 " + place + L", #0000FF " + place, &both) || both.size() != 2 || both[0].at != both[1].at) {
            std::printf("  refused at %ls\n", place.c_str());
            CHECK(false);
            break;
        }
    }
    std::vector<skin::Stop> stops;
    CHECK(skin::ParseStops(L"#FF0000 0%, #00FF0080 50%,#0000FF 100%", &stops) && stops.size() == 3);
    CHECK(stops[0].color == 0xFFFF0000 && stops[1].color == 0x8000FF00 && stops[1].at == 0.5f && stops[2].at == 1.0f);
    CHECK(skin::ParseStops(L"#FFFFFF 25%", &stops) && stops.size() == 1 && stops[0].at == 0.25f);
    CHECK(skin::ParseStops(L"  #102030   12.5% ,  #405060 12.5%  ", &stops) && stops.size() == 2);  // places may repeat
    CHECK(!skin::ParseStops(L"", &stops));
    CHECK(!skin::ParseStops(L"#FF0000", &stops));                      // no place
    CHECK(!skin::ParseStops(L"#FF0000 50, #00FF00 60%", &stops));      // a place without %
    CHECK(!skin::ParseStops(L"#FF0000 60%, #00FF00 50%", &stops));     // out of order
    CHECK(!skin::ParseStops(L"#FF0000 -1%", &stops) && !skin::ParseStops(L"#FF0000 101%", &stops));
    CHECK(!skin::ParseStops(L"red 0%", &stops) && !skin::ParseStops(L"#FF0000 0%,", &stops));
    std::wstring nine;
    for (int i = 0; i < 9; ++i) nine += (i ? L", " : L"") + std::wstring(L"#FFFFFF ") + std::to_wstring(i * 10) + L"%";
    CHECK(!skin::ParseStops(nine, &stops));
    skin::Skin s;
    CHECK(BuiltInComponent(L"spectrum", &s));
    const skin::Text t = SpectrumOf(skin::Resolve(s, {{L"colors", L"#FF0000 0%, #0000FF 100%"}, {L"gradient", L"level"}, {L"flow", L"6"}}));
    CHECK(t.audio.stops.size() == 2 && t.audio.stops[1].color == 0xFF0000FF);
    CHECK(t.audio.gradient == skin::Gradient::Level && t.audio.flow == 6.0f);
    CHECK(SpectrumOf(skin::Resolve(s, {})).audio.stops.size() == 3);
}

// Three colours left to right; colour by height; colours that flow.
TEST(SpectrumDrawsItsColours) {
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    skin::Skin s;
    CHECK(BuiltInComponent(L"spectrum", &s));
    Picture background, out;
    background.width = 960;
    background.height = 540;
    background.bgra.assign((size_t)960 * 540 * 4, 0);
    SkinPreview preview;
    std::vector<SkinView::Bound> bounds;
    const RegionalFormat us{L"en-US", L"h:mm tt", L"dddd, MMMM d, yyyy"};
    auto draw = [&](const skin::Values &values) {
        skin::Values v = values;
        v[L"shadow.opacity"] = L"0";
        return preview.Render(background, skin::Resolve(s, v), ClockStyle{}, us, SYSTEMTIME{}, &out, &bounds);
    };
    auto room = [&] {
        for (const SkinView::Bound &b : bounds)
            if (b.key == L"p1") return b.rect;  // the panel's box is the spectrum's
        return D2D1_RECT_F{};
    };
    // The most of one channel (0 blue, 1 green, 2 red) in a column of the room, near its foot.
    auto most = [&](int x, int channel) {
        const D2D1_RECT_F r = room();
        int best = 0;
        for (int dx = -6; dx <= 6; ++dx)
            best = std::max<int>(best, out.bgra[((size_t)((int)r.bottom - 3) * out.width + x + dx) * 4 + channel]);
        return best;
    };
    CHECK(draw({{L"colors", L"#FF0000 0%, #00FF00 50%, #0000FF 100%"}}));
    const D2D1_RECT_F r = room();
    const int left = (int)r.left + 8, mid = (int)((r.left + r.right) / 2), right = (int)r.right - 8;
    CHECK(most(left, 2) > 200 && most(left, 1) < 80 && most(left, 0) < 40);
    CHECK(most(mid, 1) > 200 && most(mid, 2) < 80 && most(mid, 0) < 80);
    CHECK(most(right, 0) > 200 && most(right, 2) < 40 && most(right, 1) < 80);
    // By height: every bar is one colour, the shorter ones nearer the first. The sample's bars all
    // rise above half the room, so their foot is no longer pure red but toward blue.
    CHECK(draw({{L"colors", L"#FF0000 0%, #0000FF 100%"}, {L"gradient", L"level"}}));
    CHECK(most(left, 0) > 60 && most(right, 0) > 60);
    // One colour is a plain colour, whatever the direction.
    CHECK(draw({{L"colors", L"#00FF00 0%"}, {L"gradient", L"vertical"}}));
    CHECK(most(left, 1) > 200 && most(right, 1) > 200 && most(mid, 2) < 40);
    if (SUCCEEDED(co)) CoUninitialize();
}

// A spectrum set wider than its display is drawn as wide as the display, flush with both edges,
// at its own height, whatever the panel is placed by. Text is still drawn smaller to keep within
// the panel's margins.
TEST(SpectrumMaySpanTheWholeDisplay) {
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    skin::Skin s;
    CHECK(BuiltInComponent(L"spectrum", &s));
    Picture background, out;
    background.width = 960;
    background.height = 540;
    background.bgra.assign((size_t)960 * 540 * 4, 0);
    SkinPreview preview;
    std::vector<SkinView::Bound> bounds;
    const RegionalFormat us{L"en-US", L"h:mm tt", L"dddd, MMMM d, yyyy"};
    auto draw = [&](const skin::Resolved &r) {
        bounds.clear();
        return preview.Render(background, r, ClockStyle{}, us, SYSTEMTIME{}, &out, &bounds);
    };
    auto box = [&](const wchar_t *key) {
        for (const SkinView::Bound &b : bounds)
            if (b.key == key) return b.rect;
        return D2D1_RECT_F{};
    };
    // Whether anything is drawn in columns x0 to x1 of the row just above `bottom`.
    auto lit = [&](int x0, int x1, float bottom) {
        const int y = (int)bottom - 2;
        for (int x = x0; x <= x1; ++x)
            if (out.bgra[((size_t)y * out.width + x) * 4 + 3] > 100) return true;
        return false;
    };
    const float tall = 0.06f * 540;  // the built-in component's size, 6% of the height
    // Between the margins (5% of the height each side) and the display's edges: as wide as it was
    // set, not drawn smaller.
    CHECK(draw(skin::Resolve(s, {{L"width", L"28.5"}, {L"shadow.opacity", L"0"}})));
    D2D1_RECT_F r = box(L"p1");  // the panel's box is the spectrum's
    CHECK(std::fabs((r.right - r.left) - 28.5f * tall) < 2.0f);
    CHECK(std::fabs((r.bottom - r.top) - tall) < 1.5f);
    // Wider than the display: the display's width, at its own height and place above the bottom,
    // with bars to the very edges.
    for (const wchar_t *anchor : {L"bottom", L"bottom-left", L"bottom-right"}) {
        CHECK(draw(skin::Resolve(s, {{L"width", L"80"}, {L"p1.anchor", anchor}, {L"shadow.opacity", L"0"}})));
        r = box(L"p1");
        CHECK(std::fabs(r.left) <= 1.0f && std::fabs(r.right - 960) <= 1.0f);
        CHECK(std::fabs((r.bottom - r.top) - tall) < 1.5f && std::fabs(r.bottom - 0.95f * 540) < 1.5f);
        CHECK(lit(0, 8, r.bottom) && lit(951, 959, r.bottom));
    }
    // A line of text too wide for the margins makes the whole panel smaller, the spectrum under it
    // too, but the spectrum still spans the display while the text keeps within the margins.
    const std::string wide = R"(<component format="1" name="t"><panel anchor="bottom" size="6" margin="5">)"
                             R"(<line><text value="WWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWW"/></line>)"
                             R"(<line><spectrum length="80"/></line></panel></component>)";
    skin::Skin both;
    CHECK(skin::Parse(wide, &both, nullptr));
    CHECK(draw(skin::Resolve(both, {})));
    const D2D1_RECT_F text = box(L"p1.l1.t1");
    r = box(L"p1.l2.a1");
    CHECK(text.left >= 27.0f - 3.0f && text.right <= 960.0f - 27.0f + 3.0f && text.right - text.left > 850.0f);
    CHECK(std::fabs(r.left) <= 1.0f && std::fabs(r.right - 960) <= 1.0f);
    CHECK(r.bottom - r.top < tall - 2.0f);
    if (SUCCEEDED(co)) CoUninitialize();
}

// The settings app's moving previews: one view drawn frame after frame keeps its bands, so they rise
// with sound and fall back after it, and each frame is only the part the panel can touch.
TEST(SpectrumPreviewMovesFromFrameToFrame) {
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    skin::Skin s;
    CHECK(BuiltInComponent(L"spectrum", &s));
    const skin::Resolved r = skin::Resolve(s, {});
    const RegionalFormat us{L"en-US", L"h:mm tt", L"dddd, MMMM d, yyyy"};
    LivePreview live;
    Picture out;
    RECT where{};
    auto lit = [&] {
        size_t n = 0;
        for (size_t i = 3; i < out.bgra.size(); i += 4) n += out.bgra[i] > 40;
        return n;
    };
    // Noise, loud in every band: the same every run.
    std::vector<float> noise(4096);
    uint32_t seed = 12345;
    for (float &v : noise) {
        seed = seed * 1664525u + 1013904223u;
        v = ((float)(seed >> 8) / (float)(1u << 24) - 0.5f) * 0.6f;
    }
    std::wstring shown;
    auto frame = [&](const std::wstring &signature, const spectrum::Frame &f) {
        if (signature != shown) live.Show(r, ClockStyle{}, us);
        shown = signature;
        return live.Draw(data::Snapshot{}, f, 960, 540, &out, &where);
    };
    CHECK(frame(L"a", {{}, 0.0f, false, 0.0}));
    // Where the panel is (the bottom middle, 6% of the height tall) and nothing more.
    CHECK(where.left > 200 && where.right < 760 && where.top > 440 && where.bottom <= 540);
    CHECK((LONG)out.width == where.right - where.left && (LONG)out.height == where.bottom - where.top);
    const size_t rest = lit();
    CHECK(rest > 0);
    for (double t = 1.0 / 60.0; t < 0.3; t += 1.0 / 60.0) CHECK(frame(L"a", FrameOf(noise, t)));
    const size_t loud = lit();
    CHECK(loud > rest * 3);
    // Silence: a moment later the bands are on their way down, not gone.
    CHECK(frame(L"a", {{}, 0.0f, false, 0.32}));
    const size_t falling = lit();
    CHECK(falling > rest && falling <= loud);
    // Another component or other values start afresh, at rest.
    CHECK(frame(L"b", {{}, 0.0f, false, 0.34}));
    CHECK(lit() == rest);
    if (SUCCEEDED(co)) CoUninitialize();
}

TEST(SpectrumIsDrawnWhereItsRoomIs) {
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    skin::Skin s;
    CHECK(BuiltInComponent(L"spectrum", &s));
    Picture background, out;
    background.width = 960;
    background.height = 540;
    background.bgra.assign((size_t)960 * 540 * 4, 0);
    SkinPreview preview;
    std::vector<SkinView::Bound> bounds;
    const RegionalFormat us{L"en-US", L"h:mm tt", L"dddd, MMMM d, yyyy"};
    CHECK(preview.Render(background, skin::Resolve(s, {{L"shadow.opacity", L"0"}}), ClockStyle{}, us, SYSTEMTIME{}, &out,
                         &bounds));
    const auto room = std::find_if(bounds.begin(), bounds.end(), [](const SkinView::Bound &b) { return b.key == L"p1"; });  // the panel's box is the spectrum's
    CHECK(room != bounds.end());
    if (room != bounds.end()) {
        // 6% of the height tall, 13 times as wide, centred, 5% of the height above the bottom.
        const D2D1_RECT_F &r = room->rect;
        CHECK(std::fabs((r.bottom - r.top) - 0.06f * 540) < 1.5f);
        CHECK(std::fabs((r.right - r.left) - 13 * 0.06f * 540) < 2.0f);
        CHECK(std::fabs((r.left + r.right) / 2 - 480) < 1.5f && std::fabs(r.bottom - 0.95f * 540) < 1.5f);
        // Bars in it, blue at the left end and pink at the right; nothing above it.
        auto pixel = [&](int x, int y) { return out.bgra.data() + ((size_t)y * out.width + x) * 4; };
        auto brightest = [&](int x0, int x1) {
            const uint8_t *best = pixel(x0, (int)r.bottom - 2);
            for (int x = x0; x < x1; ++x) {
                const uint8_t *p = pixel(x, (int)r.bottom - 2);
                if (p[0] + p[1] + p[2] > best[0] + best[1] + best[2]) best = p;
            }
            return best;
        };
        const uint8_t *left = brightest((int)r.left, (int)r.left + 20), *right = brightest((int)r.right - 20, (int)r.right);
        CHECK(left[0] > 200 && left[2] < left[0]);    // 8F D3 FF: blue over red
        CHECK(right[2] > 200 && right[1] < right[2]);  // F3 A6 FF: red over green
        bool clear = true;
        for (int x = (int)r.left; x < (int)r.right; ++x) clear = clear && pixel(x, (int)r.top - 4)[1] == 0;
        CHECK(clear);
    }
    // Silent and set to hide while silent: nothing at all.
    spectrum::Frame silence;
    CHECK(preview.Render(background, skin::Resolve(s, {{L"hide", L"on"}}), ClockStyle{}, us, SYSTEMTIME{}, &out, nullptr,
                         false, nullptr, &silence));
    bool dark = true;
    for (size_t i = 0; i < out.bgra.size(); i += 4) dark = dark && out.bgra[i] == 0 && out.bgra[i + 1] == 0 && out.bgra[i + 2] == 0;
    CHECK(dark);
    // Each way of drawing it draws something.
    for (const wchar_t *mode : {L"bars", L"line", L"area"})
        for (const wchar_t *direction : {L"up", L"down", L"both"}) {
            CHECK(preview.Render(background, skin::Resolve(s, {{L"mode", mode}, {L"direction", direction},
                                                              {L"spectrum.peak", L"1"}, {L"spectrum.bass", L"middle"}}),
                                 ClockStyle{}, us, SYSTEMTIME{}, &out));
            size_t lit = 0;
            for (size_t i = 0; i < out.bgra.size(); i += 4) lit += out.bgra[i] + out.bgra[i + 1] + out.bgra[i + 2] > 60;
            CHECK(lit > 300);
        }
    if (SUCCEEDED(co)) CoUninitialize();
}

// Format 2's ring: bars round a circle in the element's box, out from its inner circle, in from
// its outer one, or both ways; a format 1 skin has none.
TEST(SpectrumDrawsARing) {
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    CHECK(!ParsesWith(L"<spectrum mode=\"ring\"/>") && !ParsesWith(L"<spectrum inner=\"0.5\"/>") && ParsesWith(L"<spectrum mode=\"area\"/>"));
    Picture background, out;
    background.width = 960;
    background.height = 540;
    background.bgra.assign((size_t)960 * 540 * 4, 0);
    SkinPreview preview;
    const RegionalFormat us{L"en-US", L"h:mm tt", L"dddd, MMMM d, yyyy"};
    // A ring 4 em across in a panel at the middle of the screen, drawn in plain white.
    auto draw = [&](const std::wstring &attributes, const std::wstring &colors = L"#FFFFFF 0%") {
        auto c = std::make_shared<alc::Component>();
        std::wstring error;
        const std::wstring text = L"<meta format=\"2\" name=\"Ring\"/>\n<div anchor=\"center\" size=\"10\"><spectrum " + attributes +
                                  L" colors=\"" + colors + L"\" style=\"display: block; width: 4em\"/></div>";
        if (!alc::Parse(ToUtf8(text), c.get(), &error)) {
            std::printf("  %ls\n", error.c_str());
            return false;
        }
        alc::Moment m;
        m.format = us;
        return preview.Render(background, alc::Instance(c, {}).Render(m), ClockStyle{}, us, SYSTEMTIME{}, &out);
    };
    // Where it is lit: how much, how far from the middle on average, and whether its corners are dark.
    struct Lit {
        size_t count = 0;
        double radius = 0.0;  // mean distance of the lit pixels from the screen's middle
        double nearest = 1e9, farthest = 0.0;
    };
    auto lit = [&] {
        Lit l;
        for (int y = 0; y < 540; ++y)
            for (int x = 0; x < 960; ++x) {
                const uint8_t *p = out.bgra.data() + ((size_t)y * 960 + x) * 4;
                if (p[0] + p[1] + p[2] < 300) continue;
                const double d = std::hypot(x + 0.5 - 480.0, y + 0.5 - 270.0);
                ++l.count;
                l.radius += d;
                l.nearest = std::min(l.nearest, d), l.farthest = std::max(l.farthest, d);
            }
        if (l.count) l.radius /= (double)l.count;
        return l;
    };
    // Its box is square, 4 em (216 pixels) across: the outer circle 108 pixels out, the inner 54.
    CHECK(draw(L"mode=\"ring\" inner=\"0.5\" bands=\"48\""));
    const Lit out_ = lit();
    CHECK(out_.count > 2000 && out_.nearest > 52.0 && out_.farthest < 110.0);
    // Inwards from the outer circle: lit nearer the edge.
    CHECK(draw(L"mode=\"ring\" inner=\"0.5\" bands=\"48\" direction=\"down\""));
    const Lit in_ = lit();
    CHECK(in_.count > 2000 && in_.nearest > 52.0 && in_.farthest < 110.0 && in_.radius > out_.radius + 10.0);
    // Both ways from the circle between them, and peak marks: still inside the ring.
    CHECK(draw(L"mode=\"ring\" inner=\"0.3\" bands=\"64\" direction=\"both\" peak=\"1\" bass=\"middle\""));
    const Lit both = lit();
    CHECK(both.count > 2000 && both.nearest > 31.0 && both.farthest < 110.0);
    // Coloured along the bars (vertical), across the box (horizontal) or by height, it draws.
    for (const wchar_t *gradient : {L"vertical", L"horizontal", L"level"}) {
        CHECK(draw(std::wstring(L"mode=\"ring\" gradient=\"") + gradient + L"\"", L"#FF0000 0%, #00FF00 100%"));
        size_t coloured = 0;
        for (size_t i = 0; i < out.bgra.size(); i += 4) coloured += out.bgra[i + 1] + out.bgra[i + 2] > 200;
        CHECK(coloured > 2000);
    }
    // A ring's inner circle is 0 to 0.95 of its outer one.
    auto c = std::make_shared<alc::Component>();
    std::wstring error;
    CHECK(!alc::Parse(ToUtf8(L"<meta format=\"2\" name=\"R\"/>\n<div><spectrum mode=\"ring\" inner=\"2\"/></div>"), c.get(), &error));
    if (SUCCEEDED(co)) CoUninitialize();
}

// Format 2's further styles, in a row and round a ring alike: bars split into cells, a dot at each
// band's tip, a line and the area under it round the ring; the track under the bands; the ring's spin.
// `mode="ring"` is still bars round a ring. Format 1 has none of them.
TEST(SpectrumDrawsEveryStyleInARowAndARing) {
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    for (const wchar_t *own : {L"<spectrum mode=\"blocks\"/>", L"<spectrum mode=\"dots\"/>", L"<spectrum shape=\"ring\"/>",
                               L"<spectrum cells=\"8\"/>", L"<spectrum track-opacity=\"0.2\"/>", L"<spectrum spin=\"30\"/>"})
        CHECK(!ParsesWith(own));
    // What the attributes read as.
    skin::Text t;
    skin::ReadText(L"spectrum", {{L"mode", L"ring"}}, &t);
    CHECK(t.audio.ring && t.audio.mode == skin::Mode::Bars && t.audio.cells == 12 && t.audio.track == 0.0f && t.audio.spin == 0.0f);
    skin::ReadText(L"spectrum", {{L"shape", L"ring"}, {L"mode", L"line"}, {L"cells", L"6"}, {L"track-opacity", L"0.3"}, {L"spin", L"-20"}}, &t);
    CHECK(t.audio.ring && t.audio.mode == skin::Mode::Line && t.audio.cells == 6 && t.audio.track == 0.3f && t.audio.spin == -20.0f);
    skin::ReadText(L"spectrum", {{L"mode", L"dots"}}, &t);
    CHECK(!t.audio.ring && t.audio.mode == skin::Mode::Dots);
    CHECK(skin::IsAttributeValue(L"spectrum", L"mode", L"blocks") && skin::IsAttributeValue(L"spectrum", L"shape", L"row") &&
          !skin::IsAttributeValue(L"spectrum", L"shape", L"square") && !skin::IsAttributeValue(L"spectrum", L"cells", L"1") &&
          !skin::IsAttributeValue(L"spectrum", L"cells", L"6.5") && !skin::IsAttributeValue(L"spectrum", L"spin", L"601"));

    Picture background, out;
    background.width = 960;
    background.height = 540;
    background.bgra.assign((size_t)960 * 540 * 4, 0);
    SkinPreview preview;
    const RegionalFormat us{L"en-US", L"h:mm tt", L"dddd, MMMM d, yyyy"};
    // A spectrum in plain white at the middle of the screen: a row 8 em by 1 em (432 by 54 pixels),
    // or a ring 4 em (216 pixels) across.
    auto draw = [&](const std::wstring &attributes, const wchar_t *size) {
        auto c = std::make_shared<alc::Component>();
        std::wstring error;
        const std::wstring text = L"<meta format=\"2\" name=\"S\"/>\n<div anchor=\"center\" size=\"10\"><spectrum " + attributes +
                                  L" colors=\"#FFFFFF 0%\" style=\"display: block; " + size + L"\"/></div>";
        if (!alc::Parse(ToUtf8(text), c.get(), &error)) {
            std::printf("  %ls\n", error.c_str());
            return false;
        }
        alc::Moment m;
        m.format = us;
        return preview.Render(background, alc::Instance(c, {}).Render(m), ClockStyle{}, us, SYSTEMTIME{}, &out);
    };
    auto row = [&](const std::wstring &attributes) { return draw(attributes, L"width: 8em; height: 1em"); };
    auto ring = [&](const std::wstring &attributes) { return draw(attributes, L"width: 4em"); };
    auto bright = [&](int x, int y, int least) {
        const uint8_t *p = out.bgra.data() + ((size_t)y * 960 + x) * 4;
        return p[0] + p[1] + p[2] >= least;
    };
    // How many pixels are lit, and how far from the middle of the screen the farthest and nearest are.
    struct Lit {
        size_t count = 0;
        double radius = 0.0, nearest = 1e9, farthest = 0.0;
    };
    auto lit = [&](int least = 300) {
        Lit l;
        for (int y = 0; y < 540; ++y)
            for (int x = 0; x < 960; ++x) {
                if (!bright(x, y, least)) continue;
                const double d = std::hypot(x + 0.5 - 480.0, y + 0.5 - 270.0);
                ++l.count;
                l.radius += d;
                l.nearest = std::min(l.nearest, d), l.farthest = std::max(l.farthest, d);
            }
        if (l.count) l.radius /= (double)l.count;
        return l;
    };
    // How many separate lit runs a column holds, top to bottom.
    auto runs = [&](int x) {
        int n = 0;
        bool was = false;
        for (int y = 0; y < 540; ++y) {
            const bool is = bright(x, y, 300);
            n += is && !was;
            was = is;
        }
        return n;
    };
    // The row's bands are 27 pixels apart, 16 bands over 432 pixels: the middle of the n-th.
    auto lane = [](int n) { return 480 - 216 + 27 * n + 13; };

    // A row: bars stand whole; cells are bars split along their length; dots one each.
    CHECK(row(L"bands=\"16\" floor=\"0.6\" radius=\"0\""));
    const Lit bars = lit();
    CHECK(runs(lane(5)) == 1);
    CHECK(row(L"mode=\"blocks\" cells=\"6\" bands=\"16\" floor=\"0.6\" radius=\"0\""));
    const Lit blocks = lit();
    CHECK(blocks.count > 500 && blocks.count < bars.count && runs(lane(5)) >= 3);
    CHECK(row(L"mode=\"dots\" bands=\"16\" floor=\"0.6\""));
    const Lit dots = lit();
    CHECK(dots.count > 100 && dots.count < blocks.count && runs(lane(5)) == 1);
    // Both ways, a dot each side of the middle.
    CHECK(row(L"mode=\"dots\" bands=\"16\" floor=\"0.9\" direction=\"both\""));
    CHECK(runs(lane(5)) == 2);
    // The track: each band's whole reach under it, faintly; with blocks, the cells not lit.
    CHECK(row(L"bands=\"16\" floor=\"0.3\" radius=\"0\""));
    const size_t plain = lit(60).count;
    CHECK(row(L"bands=\"16\" floor=\"0.3\" radius=\"0\" track-opacity=\"0.25\""));
    CHECK(lit(60).count > plain + 2000 && lit().count < plain + 50);
    CHECK(row(L"mode=\"blocks\" cells=\"6\" bands=\"16\" floor=\"0.3\" track-opacity=\"0.25\""));
    CHECK(runs(lane(5)) >= 1 && lit(60).count > lit().count + 1000);

    // A ring, its circles 54 and 108 pixels out: every style stays between them.
    CHECK(ring(L"shape=\"ring\" inner=\"0.5\" bands=\"48\""));
    const Lit ringBars = lit();
    CHECK(ring(L"mode=\"ring\" inner=\"0.5\" bands=\"48\""));
    CHECK(lit().count == ringBars.count);
    for (const wchar_t *mode : {L"blocks", L"dots", L"line", L"area"}) {
        CHECK(ring(std::wstring(L"shape=\"ring\" inner=\"0.5\" bands=\"48\" stroke=\"0.02\" mode=\"") + mode + L"\""));
        const Lit l = lit();
        std::printf("  %ls: %zu lit, %.1f to %.1f\n", mode, l.count, l.nearest, l.farthest);
        CHECK(l.count > 300 && l.nearest > 51.0 && l.farthest < 111.0);
    }
    // The area fills from the inner circle out to the line through the tips, more than the line alone.
    CHECK(ring(L"shape=\"ring\" inner=\"0.5\" bands=\"48\" mode=\"line\" stroke=\"0.02\""));
    const Lit line = lit();
    CHECK(ring(L"shape=\"ring\" inner=\"0.5\" bands=\"48\" mode=\"area\""));
    const Lit area = lit();
    CHECK(area.count > line.count * 2 && area.nearest < 56.0);
    // Inwards from the outer circle, its area lies nearer the edge; both ways, between two lines.
    CHECK(ring(L"shape=\"ring\" inner=\"0.5\" bands=\"48\" mode=\"area\" direction=\"down\""));
    const Lit inward = lit();
    CHECK(inward.radius > area.radius + 10.0 && inward.farthest > 105.0);
    CHECK(ring(L"shape=\"ring\" inner=\"0.3\" bands=\"48\" mode=\"line\" direction=\"both\" stroke=\"0.02\""));
    const Lit two = lit();
    CHECK(two.count > line.count && two.nearest > 31.0 && two.farthest < 111.0);
    // Coloured along its bands, a ring's area takes its colours round its centre: red at its foot,
    // green toward its tips.
    {
        auto c = std::make_shared<alc::Component>();
        std::wstring error;
        CHECK(alc::Parse(ToUtf8(L"<meta format=\"2\" name=\"S\"/>\n<div anchor=\"center\" size=\"10\"><spectrum shape=\"ring\" "
                                L"mode=\"area\" inner=\"0.5\" floor=\"0.8\" gradient=\"vertical\" colors=\"#FF0000 0%, #00FF00 100%\" "
                                L"style=\"display: block; width: 4em\"/></div>"),
                          c.get(), &error));
        alc::Moment m;
        m.format = us;
        CHECK(preview.Render(background, alc::Instance(c, {}).Render(m), ClockStyle{}, us, SYSTEMTIME{}, &out));
        const uint8_t *foot = out.bgra.data() + ((size_t)270 * 960 + 480 + 58) * 4;
        const uint8_t *tip = out.bgra.data() + ((size_t)270 * 960 + 480 + 92) * 4;
        CHECK(foot[2] > foot[1] + 80 && tip[1] > tip[2] + 40);
    }
    if (SUCCEEDED(co)) CoUninitialize();
}

// gradient="own": the whole gradient over each thing drawn, as high as it is now -- a bar from its foot to
// its tip, a line across its own width, the area under it from where the bands start to the line. Format 1
// has no such way.
TEST(SpectrumGradientOverEachShapeItself) {
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    CHECK(!ParsesWith(L"<spectrum gradient=\"own\"/>") && ParsesWith(L"<spectrum gradient=\"level\"/>"));
    skin::Text t;
    skin::ReadText(L"spectrum", {{L"gradient", L"own"}}, &t);
    CHECK(t.audio.gradient == skin::Gradient::Own);

    Picture background, out;
    background.width = 960;
    background.height = 540;
    background.bgra.assign((size_t)960 * 540 * 4, 0);
    SkinPreview preview;
    const RegionalFormat us{L"en-US", L"h:mm tt", L"dddd, MMMM d, yyyy"};
    auto draw = [&](const std::wstring &attributes, const wchar_t *css, const wchar_t *colors = L"#FF0000 0%, #0000FF 100%") {
        auto c = std::make_shared<alc::Component>();
        std::wstring error;
        const std::wstring text = L"<meta format=\"2\" name=\"S\"/>\n<div anchor=\"center\" size=\"10\"><spectrum " + attributes + L" colors=\"" + colors +
                                  L"\" style=\"display: block; " + css + L"\"/></div>";
        if (!alc::Parse(ToUtf8(text), c.get(), &error)) {
            std::printf("  %ls\n", error.c_str());
            return false;
        }
        alc::Moment m;
        m.format = us;
        return preview.Render(background, alc::Instance(c, {}).Render(m), ClockStyle{}, us, SYSTEMTIME{}, &out);
    };
    // Up the middle of the screen from its middle: the red and the blue of the first and the last pixel that is
    // fully drawn, how many are, and whether blue takes over from red without ever going back.
    struct Up {
        int count = 0, red0 = 0, blue0 = 0, red1 = 0, blue1 = 0;
        bool steady = true;
    };
    auto up = [&](int x = 480, int from = 269, int full = 240) {
        Up u;
        for (int y = from; y >= 0; --y) {
            const uint8_t *q = out.bgra.data() + ((size_t)y * 960 + x) * 4;
            if (q[0] + q[2] < full) continue;
            if (!u.count++) u.red0 = q[2], u.blue0 = q[0];
            else u.steady = u.steady && q[0] + 2 >= u.blue1 && q[2] <= u.red1 + 2;
            u.red1 = q[2], u.blue1 = q[0];
        }
        return u;
    };
    auto say = [](const char *what, const Up &u) {
        std::printf("  %s: %d pixels, red %d to %d, blue %d to %d%s\n", what, u.count, u.red0, u.red1, u.blue0, u.blue1, u.steady ? "" : ", not steadily");
    };
    auto whole = [](const Up &u) { return u.count > 8 && u.steady && u.red0 > 200 && u.blue0 < 55 && u.red1 < 55 && u.blue1 > 200; };
    // A ring's line, 16 pixels wide: red at its inner edge and blue at its outer one, at a crest and where it is a
    // plain circle alike; as the bands start at the outer circle, the other way round. Along the bands, the line is
    // nearly one colour across.
    const std::wstring line = L"shape=\"ring\" mode=\"line\" stroke=\"0.3\" ";
    for (const wchar_t *waves : {L"waves=\"6\" ", L"waves=\"0\" "}) {
        CHECK(draw(line + waves + L"gradient=\"own\"", L"width: 6em"));
        const Up u = up();
        say("a ring's line", u);
        CHECK(whole(u) && u.count >= 14 && u.count <= 20);
    }
    CHECK(draw(line + L"waves=\"6\" gradient=\"own\" direction=\"down\"", L"width: 6em"));
    const Up inward = up();
    say("inward", inward);
    CHECK(inward.count >= 14 && inward.blue0 > 200 && inward.red0 < 55 && inward.red1 > 200 && inward.blue1 < 55);
    CHECK(draw(line + L"waves=\"6\" gradient=\"vertical\"", L"width: 6em"));
    const Up along = up();
    say("along the bands", along);
    CHECK(!whole(along));
    // Fainter as the spectrum is: half as bright at half its opacity.
    CHECK(draw(line + L"waves=\"6\" gradient=\"own\"", L"width: 6em; opacity: 0.5"));
    const Up faint = up(480, 269, 115);
    say("at half its opacity", faint);
    CHECK(faint.count >= 14 && faint.red0 > 95 && faint.red0 < 135 && faint.blue1 > 95 && faint.blue1 < 135);
    // A bar, and the area, have all of it however high they reach; a row's line has it from below to above.
    for (const wchar_t *mode : {L"bars", L"area"}) {
        CHECK(draw(std::wstring(L"shape=\"ring\" bands=\"24\" gap=\"0\" radius=\"0\" mode=\"") + mode + L"\" gradient=\"own\"", L"width: 6em"));
        const Up u = up();
        say(mode[0] == L'b' ? "a ring's bar" : "a ring's area", u);
        CHECK(whole(u));
    }
    for (const wchar_t *mode : {L"bars", L"area", L"line"}) {
        CHECK(draw(std::wstring(L"bands=\"8\" gap=\"0\" radius=\"0\" stroke=\"0.3\" mode=\"") + mode + L"\" gradient=\"own\"", L"width: 8em; height: 3em"));
        const Up low = up(300, 539), high = up(500, 539);
        say(mode[0] == L'b' ? "a row's bars" : mode[0] == L'a' ? "a row's area" : "a row's line", low);
        say("further right", high);
        CHECK(whole(low) && whole(high));
    }
    // Two colours that meet at one place are two bands, with no more than the edge between them mixed, wherever
    // it is: across a line, along a bar, over the area from its foot, and round the ring's centre.
    const struct { const wchar_t *what, *attributes; } banded[] = {
        {L"across a line", L"shape=\"ring\" mode=\"line\" stroke=\"0.3\" waves=\"0\" gradient=\"own\""},
        {L"along a bar", L"shape=\"ring\" bands=\"24\" gap=\"0\" radius=\"0\" mode=\"bars\" gradient=\"own\""},
        {L"over an area", L"shape=\"ring\" mode=\"area\" gradient=\"own\""},
        {L"round the centre", L"shape=\"ring\" mode=\"area\" gradient=\"vertical\""},
    };
    for (const auto &[what, attributes] : banded) {
        CHECK(draw(attributes, L"width: 6em", L"#FF0000 33%, #0000FF 33%"));
        int red = 0, blue = 0, between = 0;
        for (int y = 269; y >= 0; --y) {
            const uint8_t *q = out.bgra.data() + ((size_t)y * 960 + 480) * 4;
            if (q[0] + q[2] < 240) continue;
            (q[2] > 245 && q[0] < 10 ? red : q[0] > 245 && q[2] < 10 ? blue : between)++;
        }
        std::printf("  bands %ls: %d red, %d blue, %d mixed\n", what, red, blue, between);
        CHECK(red >= 3 && blue >= 3 && between <= 2);
    }
    // Cells and dots draw, and one colour is one colour.
    for (const wchar_t *mode : {L"blocks", L"dots"}) {
        CHECK(draw(std::wstring(L"shape=\"ring\" mode=\"") + mode + L"\" gradient=\"own\" track-opacity=\"0.2\" peak=\"1\"", L"width: 6em"));
        size_t red = 0, blue = 0;
        for (size_t i = 0; i < out.bgra.size(); i += 4) red += out.bgra[i + 2] > 180, blue += out.bgra[i] > 180;
        CHECK(red > 100 && blue > 100);
    }
    CHECK(draw(line + L"waves=\"6\" gradient=\"own\"", L"width: 6em", L"#0000FF 0%"));
    const Up plain = up();
    CHECK(plain.count >= 14 && plain.red0 < 3 && plain.red1 < 3 && plain.blue0 > 250);
    if (SUCCEEDED(co)) CoUninitialize();
}

TEST(RingSpectrumLineIsOneWaveThatSwellsWithTheSound) {
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    for (const wchar_t *own : {L"<spectrum waves=\"6\"/>", L"<spectrum drift=\"10\"/>"})
        CHECK(!ParsesWith(own));
    skin::Text t;
    skin::ReadText(L"spectrum", {{L"shape", L"ring"}, {L"mode", L"line"}}, &t);
    CHECK(t.audio.waves == 0 && t.audio.drift == 0.0f);
    skin::ReadText(L"spectrum", {{L"shape", L"ring"}, {L"mode", L"line"}, {L"waves", L"7"}, {L"drift", L"-12"}}, &t);
    CHECK(t.audio.waves == 7 && t.audio.drift == -12.0f);
    CHECK(skin::IsAttributeValue(L"spectrum", L"waves", L"0") && !skin::IsAttributeValue(L"spectrum", L"waves", L"33") &&
          !skin::IsAttributeValue(L"spectrum", L"waves", L"2.5") &&
          skin::IsAttributeValue(L"spectrum", L"drift", L"-7.5") && !skin::IsAttributeValue(L"spectrum", L"drift", L"601"));

    Picture background, out;
    background.width = 960;
    background.height = 540;
    background.bgra.assign((size_t)960 * 540 * 4, 0);
    SkinPreview preview;
    const RegionalFormat us{L"en-US", L"h:mm tt", L"dddd, MMMM d, yyyy"};
    // A white spectrum in the middle of the screen: a ring 4 em (216 pixels) across, its inner circle
    // 54 pixels out, or a row 8 em by 1 em.
    const spectrum::Frame *heard = nullptr;
    auto draw = [&](const std::wstring &attributes, const wchar_t *size, const std::wstring &settings = L"") {
        auto c = std::make_shared<alc::Component>();
        std::wstring error;
        const std::wstring text = L"<meta format=\"2\" name=\"S\"/>\n" + settings + L"<div anchor=\"center\" size=\"10\"><spectrum " + attributes +
                                  L" colors=\"#FFFFFF 0%\" style=\"display: block; " + size + L"\"/></div>";
        if (!alc::Parse(ToUtf8(text), c.get(), &error)) return false;
        alc::Moment m;
        m.format = us;
        return preview.Render(background, alc::Instance(c, {}).Render(m), ClockStyle{}, us, SYSTEMTIME{}, &out, nullptr,
                              false, nullptr, heard);
    };
    auto sum = [&](int x, int y) {
        const uint8_t *p = out.bgra.data() + ((size_t)y * 960 + x) * 4;
        return p[0] + p[1] + p[2];
    };
    auto count = [&](int least) {
        size_t n = 0;
        for (int y = 0; y < 540; ++y)
            for (int x = 0; x < 960; ++x) n += sum(x, y) >= least;
        return n;
    };
    // How far out the line lies at an angle clockwise from the top: the farthest bright pixel on that ray.
    auto outTo = [&](double degrees) {
        const double a = degrees * 3.14159265358979 / 180.0;
        double farthest = 0.0;
        for (double r = 40.0; r < 118.0; r += 0.5)
            if (sum((int)(480.0 + r * std::sin(a)), (int)(270.0 - r * std::cos(a))) >= 300) farthest = r;
        return farthest;
    };

    // Six crests: at the top and every 60 degrees on, the troughs between them down by the inner
    // circle. (The made-up sound previews hear is loud enough in every sixth of the bands.)
    CHECK(draw(L"shape=\"ring\" mode=\"line\" inner=\"0.5\" bands=\"48\" floor=\"0.8\" stroke=\"0.03\" waves=\"6\"", L"width: 4em"));
    for (int k = 0; k < 6; ++k) {
        const double crest = outTo(60.0 * k), trough = outTo(60.0 * k + 30.0);
        std::printf("    wave %d: crest %.1f, trough %.1f\n", k, crest, trough);
        CHECK(crest > trough + 12.0 && trough > 50.0 && trough < 62.0 && crest < 111.0);
    }
    // Without waves the line follows the bands: no such even rise and fall.
    CHECK(draw(L"shape=\"ring\" mode=\"line\" inner=\"0.5\" bands=\"48\" floor=\"0.8\" stroke=\"0.03\"", L"width: 4em"));
    double most = 0.0, least = 1e9;
    for (int k = 0; k < 12; ++k) most = std::max(most, outTo(30.0 * k)), least = std::min(least, outTo(30.0 * k));
    CHECK(least > 90.0 && most - least < 12.0);

    // Sound only in the second sixth of the pitch, 108 to 292 Hz of the 48 bands from 40 Hz to 16 kHz,
    // and the same over the whole pitch: the crests rise all alike either way, as one wave, out and in
    // about one circle, and taller the more of the sound there is.
    spectrum::Frame second, whole;
    second.binHz = whole.binHz = 10.0f;
    second.power.assign(2400, 0.0f);
    whole.power.assign(2400, 0.05f);
    for (size_t k = 12; k <= 28; ++k) second.power[k] = 0.05f;
    second.sound = whole.sound = true;
    const std::wstring sixths = L"shape=\"ring\" mode=\"line\" inner=\"0.5\" bands=\"48\" floor=\"0\" stroke=\"0.03\" waves=\"6\"";
    auto crests = [&](double from, double *top, double *bottom) {
        *top = 0.0, *bottom = 1e9;
        for (int k = 0; k < 6; ++k) *top = std::max(*top, outTo(from + 60.0 * k)), *bottom = std::min(*bottom, outTo(from + 60.0 * k));
    };
    double top = 0.0, bottom = 0.0, troughs = 0.0, lowest = 0.0;
    heard = &second;
    CHECK(draw(sixths, L"width: 4em"));
    crests(0.0, &top, &bottom);
    crests(30.0, &troughs, &lowest);
    std::printf("    the second sixth heard: crests %.1f to %.1f, troughs %.1f to %.1f\n", bottom, top, lowest, troughs);
    CHECK(top - bottom < 2.5 && troughs - lowest < 2.5 && bottom > troughs + 2.0);
    const double quieter = top;
    heard = &whole;
    CHECK(draw(sixths, L"width: 4em"));
    crests(0.0, &top, &bottom);
    crests(30.0, &troughs, &lowest);
    std::printf("    the whole pitch heard: crests %.1f to %.1f, troughs %.1f to %.1f\n", bottom, top, lowest, troughs);
    CHECK(top - bottom < 2.5 && troughs - lowest < 2.5 && bottom > quieter + 8.0 && bottom > troughs + 20.0 && lowest > 52.0);
    // Drifting once round in 36 seconds, two seconds on the crests have gone 20 degrees round,
    // clockwise, or anticlockwise below 0.
    preview.SetMotion(2.0);
    CHECK(draw(sixths + L" drift=\"36\"", L"width: 4em"));
    double on = 0.0, onLeast = 0.0;
    crests(20.0, &on, &onLeast);
    const double between = outTo(50.0);
    CHECK(draw(sixths + L" drift=\"-36\"", L"width: 4em"));
    double back = 0.0, backLeast = 0.0;
    crests(40.0, &back, &backLeast);
    const double behind = outTo(10.0);
    std::printf("    drifting 2 of 36 seconds: crests %.1f at 20 degrees on (%.1f between), %.1f at 40 going back (%.1f between)\n",
                onLeast, between, backLeast, behind);
    CHECK(onLeast > between + 20.0 && backLeast > behind + 20.0);
    heard = nullptr;

    // A glow the spectrum names (<glow/>): faint light round the line, in a ring and in a row, that is not
    // there without it.
    for (const wchar_t *size : {L"width: 4em", L"width: 8em; height: 1em"}) {
        const std::wstring look = std::wstring(*size == L'w' && size[7] == L'4' ? L"shape=\"ring\" " : L"") +
                                  L"mode=\"line\" inner=\"0.5\" bands=\"16\" floor=\"0.5\" stroke=\"0.06\"";
        CHECK(draw(look, size));
        const size_t faint = count(30), bright = count(300);
        CHECK(draw(look + L" extend=\"glow\"", size, L"<settings><glow/></settings>"));
        const size_t glowing = count(30);
        std::printf("    %ls: %zu faint without glow, %zu with; %zu bright\n", size, faint, glowing, bright);
        CHECK(glowing > faint * 3 / 2 && bright > 200);
    }
    // The line is as wide as its stroke says, in em: four times as wide, some four times as many
    // pixels lit. (Its stroke is the spectrum's own, not SVG's colour of the same name.)
    {
        const std::wstring line = L"shape=\"ring\" mode=\"line\" inner=\"0.5\" bands=\"48\" floor=\"0.2\"";
        CHECK(draw(line + L" stroke=\"0.03\"", L"width: 4em"));
        const size_t thin = count(300);
        CHECK(draw(line + L" stroke=\"0.12\"", L"width: 4em"));
        const size_t wide = count(300);
        std::printf("    stroke 0.03: %zu bright, 0.12: %zu\n", thin, wide);
        CHECK(thin > 200 && wide > thin * 3);
    }
    if (SUCCEEDED(co)) CoUninitialize();
}

// The ring spectrum's middle is switched off from the Center row under Properties (Show center): the
// plain circle drawn there without a cover goes, and the background shows through the inner circle.
TEST(RingSpectrumMiddleIsSwitchedOff) {
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    skin::Skin s;
    CHECK(BuiltInComponent(L"spectrum_ring", &s) && s.format2);
    if (s.format2) {
        Picture background, out;
        background.width = 960;
        background.height = 540;
        background.bgra.assign((size_t)960 * 540 * 4, 255);
        for (size_t i = 0; i < background.bgra.size(); i += 4) background.bgra[i] = background.bgra[i + 1] = background.bgra[i + 2] = 160;
        SkinPreview preview;
        const RegionalFormat us{L"en-US", L"h:mm tt", L"dddd, MMMM d, yyyy"};
        // The middle of the screen, where the panel's ring is centred: its colour's channels added up.
        auto middle = [&](const skin::Values &values) {
            const auto instance = std::make_shared<const alc::Instance>(s.format2, values);
            CHECK(preview.Render(background, instance, true, ClockStyle{}, us, SYSTEMTIME{}, &out));
            const uint8_t *p = out.bgra.data() + ((size_t)270 * 960 + 480) * 4;
            return p[0] + p[1] + p[2];
        };
        const int on = middle({}), off = middle({{L"center.middle", L"false"}});
        std::printf("    the middle with the switch on %d, off %d (the background 480)\n", on, off);
        CHECK(on < 240 && off > 460 && off < 500);
    }
    if (SUCCEEDED(co)) CoUninitialize();
}

namespace {
// Three beats in two seconds and silence between them, read a window at a time up to `t`.
spectrum::Frame Beats(spectrum::Analyzer *analyzer, double t) {
    std::vector<float> samples(spectrum::Analyzer::SizeFor(kRate));
    for (size_t i = 0; i < samples.size(); ++i) {
        const double at = t - (double)(samples.size() - i) / kRate, since = at * 1.5 - std::floor(at * 1.5);
        if (at >= 0) samples[i] = (float)(0.6 * std::exp(-14 * since) * std::sin(2 * 3.14159265358979 * 80 * at));
    }
    spectrum::Frame f;
    analyzer->Run(samples.data(), samples.size(), kRate, t, &f);
    return f;
}
}  // namespace

TEST(SoundSmoothedIsTheSameAtAnyFrameRate) {
    using Smoothed = std::array<spectrum::Sound::Measures, 2>;
    const auto run = [](int fps) {
        spectrum::Analyzer analyzer;
        spectrum::Sound sound;
        std::vector<Smoothed> out;
        for (int i = 0; i <= 4 * fps; ++i) {
            sound.Follow(Beats(&analyzer, (double)i / fps));
            out.push_back(sound.Smoothed());
        }
        return out;
    };
    const auto at30 = run(30), at60 = run(60), at144 = run(144);
    double apart = 0, low = 1, high = 0, step = 0;
    for (size_t i = 0; i < at30.size(); ++i) {
        // Where 144 a second has no frame at this moment, between its two nearest.
        const double place = i * 144 / 30.0;
        const size_t a = (size_t)place, b = std::min(a + 1, at144.size() - 1);
        for (size_t k = 0; k < 2; ++k) {
            const double is = at144[a][k][1] + (at144[b][k][1] - at144[a][k][1]) * (place - a);
            apart = std::max({apart, std::abs(at30[i][k][1] - is), std::abs(at60[i * 2][k][1] - is)});
        }
        if (i > 30) low = std::min(low, at30[i][0][1]), high = std::max(high, at30[i][0][1]);
    }
    for (size_t i = 61; i < at60.size(); ++i) step = std::max(step, std::abs(at60[i][0][1] - at60[i - 1][0][1]));
    std::printf("    bass %.3f to %.3f smoothed, at most %.3f a frame at 60; 30, 60 and 144 a second at most %.4f apart\n", low, high, step, apart);
    CHECK(apart < 0.03);
    CHECK(high - low > 0.3 && step < 0.1);  // a beat is seen, and throws nothing
}

TEST(SoundSmoothedStartsAnewAfterAPause) {
    const auto close = [](double a, double b, double by) { return std::abs(a - b) < by; };
    const spectrum::Frame loud = FrameOf(Sine(80.0f, 0.5f), 0.0), silent{{}, 0.0f, false, 0.0};
    const auto follow = [](spectrum::Sound *s, spectrum::Frame f, double from, double seconds) {
        for (double t = 0; t < seconds; t += 1.0 / 60) f.seconds = from + t, s->Follow(f);
    };
    // Loud, the display off, then silence: nothing is left of it. Silent, then loud: as loud at once, and it stays there.
    for (const bool first : {true, false}) {
        spectrum::Sound s, steady;
        follow(&s, first ? loud : silent, 1, 3);
        follow(&steady, first ? silent : loud, 1, 20);
        spectrum::Frame f = first ? silent : loud;
        for (int i = 0; i < 60; ++i) {
            f.seconds = 60 + i / 60.0;
            s.Follow(f);
            for (size_t k = 0; k < 2; ++k) CHECK(close(s.Smoothed()[k][1], steady.Smoothed()[k][1], 0.005));
        }
    }
    // A frame a little late is no pause.
    spectrum::Sound s;
    follow(&s, silent, 1, 1);
    spectrum::Frame f = loud;
    f.seconds = 2.1;
    s.Follow(f);
    CHECK(s.Smoothed()[0][1] > 0 && s.Smoothed()[0][1] < s.Levels()[1] && s.Smoothed()[1][1] < s.Smoothed()[0][1]);
}

TEST(SoundUnsmoothedIsWhatTheBandsSay) {
    // The measures, worked out here from bands that follow the same sound, pauses and all.
    const spectrum::Shape shape{24, 40.0f, 16000.0f, 1.0f, 0.5f};
    spectrum::Analyzer analyzer;
    spectrum::Sound sound;
    spectrum::Bands bands;
    for (int i = 0; i < 300; ++i) {
        const spectrum::Frame f = Beats(&analyzer, i / 60.0 + (i > 150 ? 7.0 : 0.0));
        sound.Follow(f);
        bands.Follow(f, shape);
        double sum = 0, most = 0;
        int count = 0;
        for (size_t b = 0; b < bands.levels().size(); ++b) {
            if (shape.low * std::pow((double)shape.high / shape.low, (b + 0.5) / bands.levels().size()) >= 250) continue;
            sum += bands.levels()[b], ++count, most = std::max(most, (double)bands.levels()[b]);
        }
        CHECK(sound.Levels()[1] == std::clamp((sum / count + most) / 2, 0.0, 1.0));
    }
}

TEST(SoundMadeUpIsHeardWhileNothingPlays) {
    const spectrum::Sound::Measures beat{0.4, 0.8, 0.3, 0.2};
    spectrum::Frame silent{{}, 0.0f, false, 0.0}, loud = FrameOf(Sine(80.0f, 0.5f), 0.0);
    spectrum::Sound s;
    for (int i = 0; i < 60; ++i) silent.seconds = i / 60.0, s.Follow(silent, &beat);
    CHECK(s.Levels() == beat && s.Smoothed()[0] == beat && s.Smoothed()[1] == beat);
    for (int i = 60; i < 180; ++i) loud.seconds = i / 60.0, s.Follow(loud, &beat);
    CHECK(s.Levels() != beat && s.Levels()[2] < 0.1);
}

TEST(SpectrumGivesScenesTheBassMiddleAndTreble) {
    // A low tone is bass; a high one is treble; silence falls back to nothing.
    spectrum::Sound low, high;
    double t = 0.0;
    for (; t < 0.3; t += 1.0 / 60.0) {
        low.Follow(FrameOf(Sine(80.0f, 0.5f), t));
        high.Follow(FrameOf(Sine(6000.0f, 0.5f), t));
    }
    const auto l = low.Levels(), h = high.Levels();
    CHECK(l[1] > 0.3 && l[1] > 2 * l[3] && l[0] > 0.0 && l[0] < l[1]);
    CHECK(h[3] > 0.3 && h[3] > 2 * h[1]);
    for (const double end = t + 5.0; t < end; t += 1.0 / 60.0) low.Follow({{}, 0.0f, false, t});
    CHECK(low.Levels() == (std::array<double, 4>{}));
}
