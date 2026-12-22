// Scene format 3's timeline: the main timeline, clips, keys driven by an input, the automatic ease and additive keys,
// as the reader takes them and as Evaluate works them out; then drawn by the renderer on WARP, each beside a scene
// that says the same without them, and format 2 scenes written back as format 3.
#include "check.h"
#include <windows.h>
#include <d3d11.h>
#include <wrl/client.h>
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <set>
#include "animelogon/scenegraph.h"
#include "animelogon/scenehost.h"
#include "animelogon/text.h"
#include "renderer.h"
#include "texencode.h"
using namespace animelogon;
using Microsoft::WRL::ComPtr;
namespace sg = animelogon::scenegraph;
namespace fs = std::filesystem;

namespace {
std::string Scene(const std::string &body, const std::string &head = "") {
    return "<scene format=\"3\" name=\"t\" width=\"1920\" height=\"1080\"" + head + ">" + body + "</scene>";
}
const std::string kSky = "<assets><image id=\"sky\" file=\"sky.png\"/></assets>";
bool Read(const std::string &text, sg::Document *d, std::wstring *why = nullptr) {
    std::wstring w;
    const bool ok = sg::Parse(text, sg::Mode::Package, d, &w);
    if (why) *why = w;
    else if (!ok) std::wprintf(L"    %s\n", w.c_str());
    return ok;
}
bool Parses(const std::string &body, const std::string &head = "", std::wstring *why = nullptr) {
    sg::Document d;
    std::wstring w;
    const bool ok = sg::Parse(Scene(body, head), sg::Mode::Package, &d, &w);
    if (why) *why = w;
    return ok;
}
const sg::Placed *Find(const std::vector<sg::Placed> &nodes, const wchar_t *id) {
    for (const auto &p : nodes) {
        if (p.node->id == id) return &p;
        if (const auto *c = Find(p.children, id)) return c;
    }
    return nullptr;
}
// A node's x at a moment, or -1e9 when it is not there.
double X(const sg::Document &d, const wchar_t *id, const sg::Inputs &in, const sg::Values &values = {}) {
    const sg::Frame f = sg::Evaluate(d, values, in);
    const sg::Placed *p = Find(f.nodes, id);
    return p ? p->x : -1e9;
}
double X(const sg::Document &d, const wchar_t *id, double time) {
    sg::Inputs in;
    in.time = time;
    return X(d, id, in);
}
bool Near(double a, double b, double within = 1e-3) {
    const bool ok = std::abs(a - b) <= within;
    if (!ok) std::printf("    %g is not %g\n", a, b);
    return ok;
}
std::string Text(const char *format, ...) {
    char out[512];
    va_list args;
    va_start(args, format);
    vsnprintf(out, sizeof out, format, args);
    va_end(args);
    return out;
}
std::string Keys(const std::string &attributes, const std::string &keys) { return "<keys property=\"x\"" + attributes + ">" + keys + "</keys>"; }
}  // namespace

// Whatever format a scene was read as, it is written as format 3 (4 with highlights, scenelight_tests.cpp); format 2 is
// read as 3, and format 5 is not read.
TEST(SceneFormatThreeIsWrittenWhateverWasRead) {
    sg::Document two, three;
    const std::string text = "<scene format=\"2\" name=\"t\">" + kSky + "<layer id=\"a\" source=\"sky\">" +
                             Keys(" duration=\"2\"", "<key at=\"0\" value=\"0\"/><key at=\"2\" value=\"10\"/>") + "</layer></scene>";
    CHECK(sg::FormatOf(text) == 2 && Read(text, &two));
    const std::string written = sg::Write(two);
    CHECK(sg::FormatOf(written) == 3 && written.find("format=\"3\"") != std::string::npos && written.find("format=\"2\"") == std::string::npos);
    CHECK(Read(written, &three) && sg::Write(three) == written);
    CHECK(Near(X(two, L"a", 1), 5) && Near(X(three, L"a", 1), 5));
    // A format 3 scene is written back as it was read.
    sg::Document again;
    CHECK(Read(Scene(kSky + "<layer source=\"sky\"/>", " length=\"8\""), &again) && sg::Write(again).find("length=\"8\"") != std::string::npos);
    std::wstring why;
    CHECK(!sg::Parse("<scene format=\"5\" name=\"x\"><fill/></scene>", sg::Mode::Package, &again, &why) && why.find(L"newer") != std::wstring::npos);
    CHECK(!sg::Parse("<scene format=\"1\" name=\"x\"><fill/></scene>", sg::Mode::Package, &again, &why) && why.find(L"format 3") != std::wstring::npos);
    CHECK(sg::kFormat == 3);
}

// Keys with neither a duration, a clip nor `by` run along the main timeline, `length` seconds long, 12 unwritten.
TEST(SceneKeysFollowTheMainTimeline) {
    sg::Document d;
    const std::string keys = Keys("", "<key at=\"0\" value=\"0\"/><key at=\"10\" value=\"100\"/>");
    CHECK(Read(Scene(kSky + "<layer id=\"a\" source=\"sky\">" + keys + "</layer>", " length=\"10\""), &d) && d.length == 10);
    CHECK(Near(X(d, L"a", 2.5), 25) && Near(X(d, L"a", 12.5), 25) && Near(X(d, L"a", 1002.5), 25) && Near(X(d, L"a", 10), 0));
    CHECK(Read(Scene(kSky + "<layer id=\"a\" source=\"sky\">" + Keys("", "<key at=\"0\" value=\"0\"/><key at=\"12\" value=\"120\"/>") + "</layer>"), &d));
    CHECK(d.length == sg::kDefaultLength && Near(X(d, L"a", 6), 60) && Near(X(d, L"a", 18), 60));
    // Keys reach no further than the timeline, and a run of their own goes with a duration.
    CHECK(!Parses(kSky + "<layer source=\"sky\">" + keys + "</layer>", " length=\"8\""));
    for (const char *extra : {" repeat=\"bounce\"", " delay=\"1\"", " gap=\"2-3\""})
        CHECK(!Parses(kSky + "<layer source=\"sky\">" + Keys(extra, "<key at=\"0\" value=\"0\"/>") + "</layer>"));
    for (const char *length : {"0", "-1", "3601", "long"}) CHECK(!Parses(kSky + "<layer source=\"sky\"/>", std::string(" length=\"") + length + "\""));
    // The still moment is a moment of the scene, not of its timeline: it may lie past it.
    CHECK(Parses(kSky + "<layer source=\"sky\"/>", " length=\"4\" still=\"30\""));
}

// Every <keys> in a clip runs and rests at the same moments: two eyelids blink together, however their layers are
// placed, while another clip with the same rests rests at other moments.
TEST(SceneClipsKeepTheirKeysInStep) {
    const std::string blink = "<key at=\"0\" value=\"0\"/><key at=\"0.15\" value=\"10\"/><key at=\"0.3\" value=\"0\"/>";
    const auto scene = [&](const std::string &clips, const std::string &before) {
        return Scene(kSky + "<clips>" + clips + "</clips>" + before + "<layer id=\"left\" source=\"sky\">" + Keys(" clip=\"blink\"", blink) +
                     "</layer><layer id=\"right\" source=\"sky\">" + Keys(" clip=\"blink\"", blink) + "</layer><layer id=\"other\" source=\"sky\">" +
                     Keys(" clip=\"wink\"", blink) + "</layer>");
    };
    const std::string clips = "<clip id=\"blink\" length=\"0.3\" repeat=\"once\" gap=\"3-6\"/><clip id=\"wink\" length=\"0.3\" repeat=\"once\" gap=\"3-6\"/>";
    sg::Document d, moved, seeded;
    CHECK(Read(scene(clips, ""), &d) && d.clips.size() == 2 && d.FindClip(L"blink")->gapMax == 6);
    // The same with other layers before them, and with another seed for the first clip.
    CHECK(Read(scene(clips, "<layer source=\"sky\"/><group><layer source=\"sky\"/></group>"), &moved));
    CHECK(Read(scene("<clip id=\"blink\" length=\"0.3\" repeat=\"once\" gap=\"3-6\" seed=\"5\"/><clip id=\"wink\" length=\"0.3\" repeat=\"once\" gap=\"3-6\"/>", ""), &seeded));
    int together = 0, blinks = 0, apart = 0, moves = 0, reseeded = 0;
    double rest = 0, shortest = 1e9, longest = 0;
    bool was = false;
    for (int i = 0; i < 120000; ++i) {
        const double t = i * 0.001;
        const double l = X(d, L"left", t), r = X(d, L"right", t), o = X(d, L"other", t);
        together += l == r;
        apart += (l > 0) != (o > 0);
        moves += X(moved, L"left", t) != l;
        reseeded += (X(seeded, L"left", t) > 0) != (l > 0);
        const bool now = l > 0;
        if (now && !was) {
            if (blinks) shortest = std::min(shortest, t - rest), longest = std::max(longest, t - rest);
            ++blinks;
        }
        if (!now && was) rest = t;
        was = now;
    }
    CHECK(together == 120000 && moves == 0);
    CHECK(apart > 100 && reseeded > 100);
    // Rests between blinks are within the gap, give or take the sampling.
    CHECK(blinks > 15 && blinks < 45 && shortest >= 3 - 0.01 && longest <= 6 + 0.31);
    // A clip needs a length or an input, a unique id, and only what it takes.
    CHECK(!Parses(kSky + "<clips><clip id=\"a\"/></clips><layer source=\"sky\"/>"));
    CHECK(!Parses(kSky + "<clips><clip id=\"a\" length=\"1\"/><clip id=\"a\" length=\"2\"/></clips><layer source=\"sky\"/>"));
    CHECK(!Parses(kSky + "<clips><clip id=\"a\" length=\"1\" speed=\"2\"/></clips><layer source=\"sky\"/>"));
    CHECK(!Parses(kSky + "<clips><clip id=\"a\" by=\"wake\" length=\"1\"/></clips><layer source=\"sky\"/>"));
    CHECK(!Parses(kSky + "<clips><clip id=\"a\" length=\"1\" smoothing=\"0.2\"/></clips><layer source=\"sky\"/>"));
    CHECK(!Parses(kSky + "<clips><clip id=\"a\" length=\"1\"><key/></clip></clips><layer source=\"sky\"/>"));
    CHECK(!Parses(kSky + "<clips><clip id=\"a\" length=\"1\"/></clips><clips/><layer source=\"sky\"/>"));
    // Keys follow one clip that there is, within its length, and nothing else besides.
    CHECK(!Parses(kSky + "<layer source=\"sky\">" + Keys(" clip=\"none\"", "<key at=\"0\" value=\"0\"/>") + "</layer>"));
    CHECK(!Parses(kSky + "<clips><clip id=\"a\" length=\"1\"/></clips><layer source=\"sky\">" + Keys(" clip=\"a\"", "<key at=\"2\" value=\"0\"/>") + "</layer>"));
    CHECK(!Parses(kSky + "<clips><clip id=\"a\" length=\"1\"/></clips><layer source=\"sky\">" + Keys(" clip=\"a\" duration=\"1\"", "<key at=\"0\" value=\"0\"/>") + "</layer>"));
    std::string many = "<clips>";
    for (size_t i = 0; i <= sg::kMaxClips; ++i) many += "<clip id=\"c" + std::to_string(i) + "\" length=\"1\"/>";
    CHECK(!Parses(kSky + many + "</clips><layer source=\"sky\"/>"));
}

// A clip or keys `by` an input put their keys along its values: the time of day, waking, the sound, a setting.
TEST(SceneKeysFollowInputs) {
    const std::string settings = "<settings><number id=\"wind\" label=\"Wind\" min=\"0\" max=\"10\" default=\"2\"/></settings>";
    const std::string keys = "<key at=\"0\" value=\"0\"/><key at=\"0.5\" value=\"100\"/><key at=\"1\" value=\"0\"/>";
    sg::Document d;
    CHECK(Read(Scene(settings + kSky + "<clips><clip id=\"day\" by=\"clock.day\"/></clips>"
                     "<layer id=\"day\" source=\"sky\">" + Keys(" clip=\"day\"", keys) + "</layer>"
                     "<layer id=\"bass\" source=\"sky\">" + Keys(" by=\"audio.bass\" smoothing=\"0\"", "<key at=\"0.2\" value=\"10\"/><key at=\"0.6\" value=\"50\" ease=\"smooth\"/><key at=\"1\" value=\"60\"/>") + "</layer>"
                     "<layer id=\"wind\" source=\"sky\">" + Keys(" by=\"$wind\"", "<key at=\"0\" value=\"0\"/><key at=\"10\" value=\"-100\"/>") + "</layer>"
                     "<layer id=\"battery\" source=\"sky\" x=\"7\">" + Keys(" by=\"battery.level\"", "<key at=\"0\" value=\"-5\"/><key at=\"1\" value=\"5\"/>") + "</layer>"),
               &d));
    sg::Inputs in;
    in.day = 0.25;
    in.audio[1] = 0.1;
    CHECK(Near(X(d, L"day", in), 50) && Near(X(d, L"bass", in), 10) && Near(X(d, L"wind", in), -20));
    in.day = 0.75;
    in.audio[1] = 0.4;  // halfway between the first two keys, eased as the first says: linear
    CHECK(Near(X(d, L"day", in), 50) && Near(X(d, L"bass", in), 30));
    in.audio[1] = 0.8;  // the second key's smooth ease, halfway
    CHECK(Near(X(d, L"bass", in), 55) && Near(X(d, L"wind", in, {{L"wind", L"5"}}), -50));
    in.audio[1] = 1;
    CHECK(Near(X(d, L"bass", in), 60));
    // Without a battery the keys hold at their first; with one they follow it.
    CHECK(Near(X(d, L"battery", in), -5));
    in.battery = 0.75;
    CHECK(Near(X(d, L"battery", in), 2.5));
    // The time does not move them.
    in.time = 123;
    CHECK(Near(X(d, L"day", in), 50));
    // The sound is listened to for keys and clips that follow it.
    CHECK(sg::ReadsSound(d));
    sg::Document quiet;
    CHECK(Read(Scene(kSky + "<clips><clip id=\"loud\" by=\"audio.level\"/></clips><layer source=\"sky\"/>"), &quiet) && sg::ReadsSound(quiet));
    CHECK(Read(Scene(kSky + "<clips><clip id=\"day\" by=\"clock.day\"/></clips><layer source=\"sky\"/>"), &quiet) && !sg::ReadsSound(quiet));
    // Inputs are numbers; along them the keys go up, anywhere; smoothing is for the sound.
    CHECK(!Parses(kSky + "<layer source=\"sky\">" + Keys(" by=\"clock.period\"", "<key at=\"0\" value=\"0\"/>") + "</layer>"));
    CHECK(!Parses(kSky + "<layer source=\"sky\">" + Keys(" by=\"$none\"", "<key at=\"0\" value=\"0\"/>") + "</layer>"));
    CHECK(!Parses(kSky + "<layer source=\"sky\">" + Keys(" by=\"wake\" smoothing=\"0.3\"", "<key at=\"0\" value=\"0\"/>") + "</layer>"));
    CHECK(!Parses(kSky + "<layer source=\"sky\">" + Keys(" by=\"wake\"", "<key at=\"1\" value=\"0\"/><key at=\"0.5\" value=\"0\"/>") + "</layer>"));
    CHECK(Parses(kSky + "<layer source=\"sky\">" + Keys(" by=\"date.month\"", "<key at=\"-20\" value=\"0\"/><key at=\"500\" value=\"1\"/>") + "</layer>"));
    CHECK(!Parses(kSky + "<clips><clip id=\"a\" by=\"wake\"/></clips><layer source=\"sky\">" + Keys(" clip=\"a\" by=\"wake\"", "<key at=\"0\" value=\"0\"/>") + "</layer>"));
}

// ease="auto" runs through the keys with no corner at them and never past them, and is flat at the first and last and
// where the values turn; the eases before it are as they were.
TEST(SceneAutomaticEaseIsSmoothAndStaysWithinTheKeys) {
    sg::Document d;
    const std::string keys = "<key at=\"0\" value=\"0\" ease=\"auto\"/><key at=\"1\" value=\"10\" ease=\"auto\"/><key at=\"3\" value=\"40\" ease=\"auto\"/>"
                             "<key at=\"4\" value=\"0\" ease=\"auto\"/><key at=\"6\" value=\"5\" ease=\"auto\"/><key at=\"8\" value=\"5\"/>";
    CHECK(Read(Scene(kSky + "<layer id=\"a\" source=\"sky\">" + Keys(" duration=\"8\" repeat=\"once\"", keys) + "</layer>"), &d));
    CHECK(d.nodes[0].motions[0].keys[0].ease == sg::Ease::Auto);
    const double at[] = {0, 1, 3, 4, 6, 8}, value[] = {0, 10, 40, 0, 5, 5};
    bool within = true, smooth = true, through = true;
    for (int k = 0; k + 1 < 6; ++k) {
        const double lo = std::min(value[k], value[k + 1]), hi = std::max(value[k], value[k + 1]);
        for (int i = 0; i <= 100; ++i) {
            const double v = X(d, L"a", at[k] + (at[k + 1] - at[k]) * i / 100.0);
            within = within && v >= lo - 1e-3 && v <= hi + 1e-3;
        }
        through = through && Near(X(d, L"a", at[k]), value[k]);
    }
    // The slope just before and just after an inner key are the same: no corner.
    for (int k = 1; k < 4; ++k) {
        const double h = 1e-3, before = (X(d, L"a", at[k]) - X(d, L"a", at[k] - h)) / h, after = (X(d, L"a", at[k] + h) - X(d, L"a", at[k])) / h;
        smooth = smooth && std::abs(before - after) < 0.5;
    }
    CHECK(within && smooth && through);
    // Flat where the values turn (at 3 they go up, then down) and at the first key.
    const double h = 1e-3;
    CHECK(std::abs(X(d, L"a", 3 + h) - X(d, L"a", 3)) / h < 0.3 && std::abs(X(d, L"a", h) - X(d, L"a", 0)) / h < 0.3);
    // Between 0 and 1, rising into a rise, faster at its end than at its start.
    CHECK(X(d, L"a", 0.5) < 5.5 && X(d, L"a", 0.5) > 2);
    // As far as the reader is concerned the picture's reach is that of the keys.
    sg::Document scaled;
    CHECK(Read(Scene(kSky + "<layer id=\"a\" source=\"sky\"><keys property=\"scale\" duration=\"3\"><key at=\"0\" value=\"1\" ease=\"auto\"/>"
                            "<key at=\"1\" value=\"2\" ease=\"auto\"/><key at=\"3\" value=\"1.5\"/></keys></layer>"),
               &scaled));
    const auto most = sg::MostScreenPixels(scaled, [](const std::wstring &) { return sg::Size{1920, 1080}; }, {{1920, 1080}});
    CHECK(Near(most.at(L"sky.png"), 2));
}

namespace {
// The eased part of a stretch as an ease="bezier" with `bezier` has always been worked out, to hold it to that.
double CssEase(const float (&b)[4], double u) {
    const double x1 = b[0], y1 = b[1], x2 = b[2], y2 = b[3];
    double lo = 0, hi = 1, s = u;
    for (int i = 0; i < 40; ++i) {
        s = (lo + hi) / 2;
        if (3 * (1 - s) * (1 - s) * s * x1 + 3 * (1 - s) * s * s * x2 + s * s * s < u) lo = s;
        else hi = s;
    }
    return 3 * (1 - s) * (1 - s) * s * y1 + 3 * (1 - s) * s * s * y2 + s * s * s;
}
}  // namespace

// Control points with heights of their own (`handles`) bulge between two keys of the same value, and say the same curve
// as `bezier` where the value changes; `bezier` is worked out to the bit as it was, flat between equal keys.
TEST(SceneHandlesBulgeBetweenKeysOfTheSameValue) {
    const auto layer = [](const std::string &keys) { return Scene(kSky + "<layer id=\"a\" source=\"sky\">" + Keys(" duration=\"8\" repeat=\"once\"", keys) + "</layer>"); };
    sg::Document d;
    CHECK(Read(layer("<key at=\"0\" value=\"5\" ease=\"bezier\" handles=\"0.3333 8 0.6667 8\"/><key at=\"2\" value=\"5\"/>"), &d));
    CHECK(Near(X(d, L"a", 0), 5) && Near(X(d, L"a", 1), 11) && Near(X(d, L"a", 0.5), X(d, L"a", 1.5)) && Near(X(d, L"a", 2), 5) && Near(X(d, L"a", 7), 5));
    // The same table is in app/web/test/curves.test.mjs, of the curve the Editor draws.
    CHECK(Read(layer("<key at=\"0\" value=\"100\" ease=\"bezier\" handles=\"0.25 60 0.6 -20\"/><key at=\"2\" value=\"100\" ease=\"bezier\" handles=\"0 40 0.9 80\"/>"
                     "<key at=\"3\" value=\"160\" ease=\"bezier\" bezier=\"0.3 -0.5 0.2 1.6\"/><key at=\"5\" value=\"40\"/>"), &d));
    const double table[][2] = {{0, 100.0000}, {0.4, 122.3986}, {0.8, 117.4840}, {1.2, 105.4898}, {1.6, 97.3017}, {2, 100.0000}, {2.4, 169.3694},
                               {2.8, 190.0192}, {3.2, 168.9584}, {3.6, 100.7759}, {4, 43.4915}, {4.4, 27.2561}, {4.8, 32.3535}};
    for (const auto &[t, v] : table) CHECK(Near(X(d, L"a", t), v));
    // Both ways of saying one curve.
    sg::Document parts, amounts;
    CHECK(Read(layer("<key at=\"0\" value=\"10\" ease=\"bezier\" bezier=\"0.2 1.4 0.7 -0.3\"/><key at=\"8\" value=\"60\"/>"), &parts));
    CHECK(Read(layer("<key at=\"0\" value=\"10\" ease=\"bezier\" handles=\"0.2 70 0.7 -65\"/><key at=\"8\" value=\"60\"/>"), &amounts));
    bool same = true, asBefore = true;
    for (double t = 0; t <= 8; t += 0.1) {
        same = same && std::abs(X(parts, L"a", t) - X(amounts, L"a", t)) < 1e-4;
        const float from = 10, to = 60;
        asBefore = asBefore && (float)X(parts, L"a", t) == (float)(from + (to - from) * CssEase({0.2f, 1.4f, 0.7f, -0.3f}, std::clamp(t / 8, 0.0, 1.0)));
    }
    CHECK(same && asBefore);
    CHECK(Read(layer("<key at=\"0\" value=\"5\" ease=\"bezier\" bezier=\"0.2 9 0.7 9\"/><key at=\"8\" value=\"5\"/>"), &d) && X(d, L"a", 3) == 5);
    // Cut in two, the curve is as it was.
    const sg::HandleHalves h = sg::CutHandles({0.2, 70, 0.7, -65}, 50, 0.3);
    const double at = 8 * 0.3, v = X(amounts, L"a", at);
    const auto words = [](const std::array<double, 4> &n) { return Text("%.9f %.9f %.9f %.9f", n[0], n[1], n[2], n[3]); };
    sg::Document halves;
    CHECK(Read(layer("<key at=\"0\" value=\"10\" ease=\"bezier\" handles=\"" + words(h.before) + "\"/>" +
                     Text("<key at=\"%.6f\" value=\"%.6f\" ease=\"bezier\" handles=\"", at, v) + words(h.after) + "\"/><key at=\"8\" value=\"60\"/>"), &halves));
    bool uncut = true;
    for (double t = 0; t <= 8; t += 0.1) uncut = uncut && Near(X(halves, L"a", t), X(amounts, L"a", t), 1e-3);
    CHECK(uncut);
    // Over a particle's life, the same.
    const auto life = [&](const std::string &keys, const char *property = "size") { return Scene("<particles id=\"p\"><over-life property=\"" + std::string(property) + "\">" + keys + "</over-life></particles>"); };
    CHECK(Read(life("<key at=\"0\" value=\"1\" ease=\"bezier\" handles=\"0.3333 2 0.6667 2\"/><key at=\"1\" value=\"1\"/>"), &d));
    const sg::Frame f = sg::Evaluate(d, {}, {});
    const auto &size = f.nodes.at(0).life.at(L"size");
    CHECK(Near(size.front()[0], 1) && Near(size.back()[0], 1) && Near(size[size.size() / 2][0], 2.5, 2e-3));
    // How far a picture reaches takes in the handles.
    sg::Document scaled;
    CHECK(Read(Scene(kSky + "<layer id=\"a\" source=\"sky\"><keys property=\"scale\" duration=\"3\"><key at=\"0\" value=\"1\" ease=\"bezier\" handles=\"0.3 1.5 0.7 0\"/>"
                            "<key at=\"3\" value=\"1\"/></keys></layer>"), &scaled));
    const auto most = sg::MostScreenPixels(scaled, [](const std::wstring &) { return sg::Size{1920, 1080}; }, {{1920, 1080}});
    CHECK(Near(most.at(L"sky.png"), 2.5));
    // What is refused: both forms, a form without its ease, times past the stretch, a word, too few; a colour.
    for (const char *bad : {"ease=\"bezier\" bezier=\"0 0 1 1\" handles=\"0 0 1 1\"", "handles=\"0 0 1 1\"", "ease=\"auto\" handles=\"0 0 1 1\"", "ease=\"bezier\"",
                            "ease=\"bezier\" handles=\"-0.1 0 1 1\"", "ease=\"bezier\" handles=\"0 0 1.1 1\"", "ease=\"bezier\" handles=\"0 up 1 1\"",
                            "ease=\"bezier\" handles=\"0 0 1\"", "ease=\"bezier\" handles=\"0 200000 1 0\""}) {
        const std::string keys = "<key at=\"0\" value=\"1\" " + std::string(bad) + "/><key at=\"1\" value=\"1\"/>";
        CHECK(!Parses("<fill id=\"a\">" + Keys("", keys) + "</fill>"));
        sg::Document p;
        CHECK(!sg::Parse(life(keys), sg::Mode::Package, &p, nullptr));
    }
    sg::Document p;
    CHECK(!sg::Parse(life("<key at=\"0\" value=\"#FFFFFF\" ease=\"bezier\" handles=\"0 0 1 1\"/><key at=\"1\" value=\"#000000\"/>", "color"), sg::Mode::Package, &p, nullptr));
    CHECK(!Parses("<fill id=\"a\"><keys property=\"color\"><key at=\"0\" value=\"#FFFFFF\" ease=\"bezier\" handles=\"0 0 1 1\"/><key at=\"1\" value=\"#000000\"/></keys></fill>"));
}

// Additive keys add their value, each times its weight, to what the property is otherwise: as written, or as the keys
// or drive that set it make it. Waves and wanders add after, whatever order they are written in.
TEST(SceneAdditiveKeysAddTimesTheirWeight) {
    const std::string settings = "<settings><number id=\"wind\" label=\"Wind\" min=\"0\" max=\"1\" default=\"0.5\"/></settings>";
    const std::string up = "<key at=\"0\" value=\"0\"/><key at=\"10\" value=\"100\"/>";
    sg::Document d;
    CHECK(Read(Scene(settings + kSky +
                     "<layer id=\"a\" source=\"sky\" x=\"1000\">" + Keys(" add=\"true\"", up.substr(0, up.size())) +
                     Keys(" add=\"true\" weight=\"0.25\" duration=\"10\"", up) + "</layer>"
                     "<layer id=\"b\" source=\"sky\"><wave property=\"x\" amplitude=\"7\" period=\"4\"/>" +
                     Keys(" add=\"true\" weight=\"$wind\" id=\"gust\"", up) + Keys(" duration=\"10\"", "<key at=\"0\" value=\"500\"/>") + "</layer>"
                     "<layer id=\"c\" source=\"sky\" x=\"1\">" + Keys(" add=\"true\" id=\"push\" weight=\"0\"", up) +
                     "<drive property=\"push.weight\" by=\"wake\" from=\"0\" to=\"1\"/></layer>",
                     " length=\"10\""),
               &d));
    sg::Inputs in;
    in.time = 4;  // the keys at 40, the wave through a whole period, at 0
    CHECK(Near(X(d, L"a", in), 1000 + 40 + 10));
    CHECK(Near(X(d, L"b", in), 500 + 0.5 * 40 + 7 * std::sin(2 * 3.14159265358979 * 1)));
    CHECK(Near(X(d, L"b", in, {{L"wind", L"1"}}), 500 + 40, 1e-2));
    CHECK(Near(X(d, L"c", in), 1));
    in.wake = 0.5;
    CHECK(Near(X(d, L"c", in), 21));
    in.time = 3;
    CHECK(Near(X(d, L"b", in), 500 + 15 - 7, 1e-2));  // the wave adds though it is written before the keys
    // At rest additive keys add nothing; the keys that set a property hold at their first.
    const sg::Frame rest = sg::AtRest(d);
    CHECK(Find(rest.nodes, L"a")->x == 1000 && Find(rest.nodes, L"b")->x == 500);
    // Bones and the camera take them too.
    CHECK(Parses(kSky + "<camera>" + Keys(" add=\"true\" id=\"sway\"", up) + "<wave property=\"sway.weight\" amplitude=\"0.2\" period=\"3\"/></camera><layer source=\"sky\"/>"));
    // Only additive keys take an id and a weight; they add to a number; a weight is not added to, and only one
    // keys or drive sets a property.
    CHECK(!Parses(kSky + "<layer source=\"sky\">" + Keys(" weight=\"0.5\"", up) + "</layer>"));
    CHECK(!Parses(kSky + "<layer source=\"sky\">" + Keys(" id=\"k\"", up) + "</layer>"));
    CHECK(!Parses(kSky + "<layer source=\"sky\">" + Keys(" add=\"false\"", up) + "</layer>"));
    CHECK(!Parses(kSky + "<layer source=\"sky\">" + Keys(" add=\"true\" weight=\"2\"", up) + "</layer>"));
    CHECK(!Parses(kSky + "<fill><keys property=\"color\" add=\"true\"><key at=\"0\" value=\"#FF0000\"/></keys></fill>"));
    CHECK(!Parses(kSky + "<layer source=\"sky\">" + Keys(" add=\"true\" id=\"k\"", up) + "<keys property=\"k.weight\" add=\"true\"><key at=\"0\" value=\"1\"/></keys></layer>"));
    CHECK(!Parses(kSky + "<layer source=\"sky\"><keys property=\"k.weight\"><key at=\"0\" value=\"1\"/></keys></layer>"));
    CHECK(!Parses(kSky + "<layer id=\"k\" source=\"sky\">" + Keys(" add=\"true\" id=\"k\"", up) + "</layer>"));
    CHECK(!Parses(kSky + "<layer source=\"sky\">" + Keys("", up) + "<drive property=\"x\" by=\"wake\" from=\"0\" to=\"1\"/></layer>"));
    CHECK(Parses(kSky + "<layer source=\"sky\">" + Keys("", up) + Keys(" add=\"true\"", up) + Keys(" add=\"true\"", up) + "</layer>"));
    // The weight's motion may be written before the keys it weighs.
    CHECK(Parses(kSky + "<layer source=\"sky\"><drive property=\"k.weight\" by=\"wake\" from=\"0\" to=\"1\"/>" + Keys(" add=\"true\" id=\"k\"", up) + "</layer>"));
    // The reach of a picture counts what additive keys can add to its scale, at the most weight.
    sg::Document scaled;
    CHECK(Read(Scene(kSky + "<layer source=\"sky\"><keys property=\"scale\" add=\"true\" weight=\"0.1\"><key at=\"0\" value=\"0\"/>"
                            "<key at=\"6\" value=\"0.5\"/></keys></layer>"),
               &scaled));
    CHECK(Near(sg::MostScreenPixels(scaled, [](const std::wstring &) { return sg::Size{1920, 1080}; }, {{1920, 1080}}).at(L"sky.png"), 1.5));
}

// How many motions and keys a scene may have, and that the text holds them all.
TEST(SceneTimelineKeepsItsLimits) {
    std::string motions;
    for (size_t i = 0; i < sg::kMaxMotionsPerNode; ++i) motions += "<wave property=\"x\" amplitude=\"1\" period=\"2\"/>";
    CHECK(Parses(kSky + "<layer source=\"sky\">" + motions + "</layer>"));
    CHECK(!Parses(kSky + "<layer source=\"sky\">" + motions + "<wave property=\"y\" amplitude=\"1\" period=\"2\"/></layer>"));
    CHECK(Parses(kSky + "<camera>" + motions + "</camera><layer source=\"sky\"/>"));
    CHECK(!Parses(kSky + "<camera>" + motions + "<wave property=\"x\" amplitude=\"1\" period=\"2\"/></camera><layer source=\"sky\"/>"));
    const auto keys = [](size_t n, double length) {
        std::string s;
        for (size_t i = 0; i < n; ++i) s += Text("<key at=\"%.4f\" value=\"%.2f\" ease=\"auto\"/>", length * i / n, 100 + std::sin(i * 0.37) * 90);
        return s;
    };
    CHECK(Parses(kSky + "<layer source=\"sky\">" + Keys("", keys(sg::kMaxKeys, 12)) + "</layer>"));
    CHECK(!Parses(kSky + "<layer source=\"sky\">" + Keys("", keys(sg::kMaxKeys + 1, 12)) + "</layer>"));
    // The most keys a scene may have, as deep in groups and bones as keys go, written as Write() lays them out.
    std::string full = kSky;
    size_t left = sg::kMaxAllKeys;
    for (int n = 0; left; ++n) {
        std::string tracks;
        for (const char *property : {"x", "y", "rotation", "width"}) {
            const size_t take = std::min(left, sg::kMaxKeys);
            if (!take) break;
            tracks += std::string("<keys property=\"") + property + "\">" + keys(take, 12) + "</keys>";
            left -= take;
        }
        full += "<group><group><group><group id=\"g" + std::to_string(n) + "\"><layer source=\"sky\">" + tracks + "</layer></group></group></group></group>";
    }
    sg::Document d;
    CHECK(Read(Scene(full), &d));
    const std::string written = sg::Write(d);
    std::printf("    %zu keys at their deepest take %zu bytes (%zu a key); the limit is %zu\n", sg::kMaxAllKeys, written.size(),
                written.size() / sg::kMaxAllKeys, sg::kMaxTextBytes);
    CHECK(written.size() < sg::kMaxTextBytes);
    std::wstring why;
    CHECK(!Parses(full + "<layer source=\"sky\">" + Keys("", keys(1, 12)) + "</layer>", "", &why) && why.find(L"8192") != std::wstring::npos);
}

// What a program reads of the timeline: its attributes, from the reader's own tables.
TEST(SceneTimelineIsInTheAttributeTable) {
    std::set<std::wstring> seen;
    for (const sg::AttributeInfo &a : sg::AttributeTable())
        if (a.element == L"scene" || a.element == L"clip" || a.element == L"keys" || a.element == L"key") seen.insert(a.element + L"." + a.name);
    for (const wchar_t *name : {L"scene.length", L"clip.length", L"clip.gap", L"clip.by", L"clip.seed", L"keys.clip", L"keys.by", L"keys.add",
                                L"keys.weight", L"keys.duration", L"key.ease", L"key.handles"})
        CHECK(seen.count(name) == 1);
    for (const sg::AttributeInfo &a : sg::AttributeTable())
        if (a.element == L"key" && a.name == L"ease") CHECK(std::find(a.words.begin(), a.words.end(), L"auto") != a.words.end());
}

// --- Drawn ---------------------------------------------------------------------------------------------------------

namespace {
ComPtr<ID3D11Device> Warp() {
    ComPtr<ID3D11Device> device;
    D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, nullptr);
    return device;
}
std::vector<uint8_t> Bytes(const std::string &s) { return {s.begin(), s.end()}; }
// A w x h picture, dark with a light square in its top left quarter, as an exact texture.
std::vector<uint8_t> Marked(ID3D11Device *device, uint32_t w, uint32_t h) {
    std::vector<uint8_t> bgra((size_t)w * h * 4);
    for (uint32_t y = 0; y < h; ++y)
        for (uint32_t x = 0; x < w; ++x) {
            uint8_t *p = &bgra[((size_t)y * w + x) * 4];
            const bool light = x < w / 2 && y < h / 2;
            p[0] = light ? 240 : (uint8_t)(20 + x); p[1] = light ? 220 : 40; p[2] = light ? 60 : (uint8_t)(30 + y); p[3] = 255;
        }
    std::vector<uint8_t> out;
    std::wstring why;
    scene::EncodeTexture(device, bgra.data(), w, h, (size_t)w * 4, scene::TextureKind::Exact, &out, &why);
    return out;
}
// Draws scenes made of a fill and a marked picture at moments, on WARP.
struct Drawer {
    ComPtr<ID3D11Device> device = Warp();
    std::vector<uint8_t> marked = Marked(device.Get(), 32, 24);
    // Every byte of each moment, one after another; empty when the scene does not open.
    std::vector<std::vector<uint8_t>> Draw(const scene::Files &package, int w, int h, const std::vector<sg::Inputs> &moments) {
        scene::Files library;
        scene::Renderer renderer;
        std::wstring why;
        if (!device || !scene::Import(device.Get(), package, &library, &why) || !renderer.Open(device.Get(), library, w, h, 0, &why)) {
            std::wprintf(L"    %s\n", why.c_str());
            return {};
        }
        D3D11_TEXTURE2D_DESC d{};
        d.Width = w; d.Height = h; d.MipLevels = d.ArraySize = 1; d.Format = DXGI_FORMAT_B8G8R8A8_UNORM; d.SampleDesc.Count = 1;
        d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        ComPtr<ID3D11Texture2D> output, staging;
        device->CreateTexture2D(&d, nullptr, &output);
        d.BindFlags = 0; d.Usage = D3D11_USAGE_STAGING; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        device->CreateTexture2D(&d, nullptr, &staging);
        ComPtr<ID3D11DeviceContext> context;
        device->GetImmediateContext(&context);
        std::vector<std::vector<uint8_t>> out;
        for (const sg::Inputs &moment : moments) {
            scene::Inputs in;
            in.data = moment;
            float ms = 0;
            if (!renderer.Draw(in, nullptr, output.Get(), 1, &ms, &why)) {
                std::wprintf(L"    %s\n", why.c_str());
                return {};
            }
            context->CopyResource(staging.Get(), output.Get());
            D3D11_MAPPED_SUBRESOURCE m{};
            if (FAILED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &m))) return {};
            std::vector<uint8_t> frame((size_t)w * h * 4);
            for (int y = 0; y < h; ++y) memcpy(&frame[(size_t)y * w * 4], (uint8_t *)m.pData + (size_t)y * m.RowPitch, (size_t)w * 4);
            context->Unmap(staging.Get(), 0);
            out.push_back(std::move(frame));
        }
        return out;
    }
    std::vector<std::vector<uint8_t>> Draw(const std::string &xml, const std::vector<sg::Inputs> &moments) {
        return Draw({{L"scene.xml", Bytes(xml)}, {L"marked.tex", marked}}, 160, 90, moments);
    }
};
std::string Stage(const std::string &head, const std::string &body) {
    return "<scene format=\"3\" name=\"t\" width=\"160\" height=\"90\"" + head + "><assets><image id=\"m\" file=\"marked.tex\" exact=\"true\"/></assets>"
           "<fill color=\"#203040\"/>" + body + "</scene>";
}
std::vector<sg::Inputs> Times(std::initializer_list<double> times) {
    std::vector<sg::Inputs> out;
    for (const double t : times) {
        sg::Inputs in;
        in.time = t;
        out.push_back(in);
    }
    return out;
}
// Whether two drawings are the same to the byte, with how they differ when not.
bool Same(const std::vector<std::vector<uint8_t>> &a, const std::vector<std::vector<uint8_t>> &b, const wchar_t *what) {
    if (a.empty() || a.size() != b.size()) {
        std::wprintf(L"    %s: %zu and %zu frames\n", what, a.size(), b.size());
        return false;
    }
    bool same = true;
    for (size_t i = 0; i < a.size(); ++i) {
        if (a[i] == b[i]) continue;
        size_t differ = 0;
        int most = 0;
        for (size_t k = 0; k < std::min(a[i].size(), b[i].size()); ++k) {
            differ += a[i][k] != b[i][k];
            most = std::max(most, std::abs(a[i][k] - b[i][k]));
        }
        std::wprintf(L"    %s, moment %zu: %zu bytes differ, by up to %d\n", what, i, differ, most);
        same = false;
    }
    return same;
}
bool Differ(const std::vector<uint8_t> &a, const std::vector<uint8_t> &b) { return !a.empty() && a.size() == b.size() && a != b; }
}  // namespace

// Keys on the main timeline are drawn as keys with a run of their own as long as it, looping.
TEST(SceneMainTimelineIsDrawnAsALoop) {
    Drawer d;
    const std::string keys = "<key at=\"0\" value=\"10\" ease=\"smooth\"/><key at=\"3\" value=\"90\"/><key at=\"6\" value=\"10\"/>";
    const auto moments = Times({0, 1.3, 2.9, 4.4, 6, 7.3, 13.4});
    const auto main = d.Draw(Stage(" length=\"6\"", "<layer source=\"m\" y=\"30\"><keys property=\"x\">" + keys + "</keys></layer>"), moments);
    const auto own = d.Draw(Stage("", "<layer source=\"m\" y=\"30\"><keys property=\"x\" duration=\"6\">" + keys + "</keys></layer>"), moments);
    CHECK(Same(main, own, L"the main timeline") && Differ(main[1], main[2]));
    CHECK(main.size() == 7 && main[1] == main[5] && main[0] == main[4]);
}

// Two layers in one clip with random rests are drawn together at every moment: both shown, or both hidden.
TEST(SceneClipIsDrawnTogether) {
    Drawer d;
    // Shown while the clip rests; hidden through most of each run.
    const std::string keys = "<key at=\"0\" value=\"1\" ease=\"step\"/><key at=\"0.05\" value=\"0\" ease=\"step\"/><key at=\"0.9\" value=\"1\"/>";
    const std::string clip = "<clips><clip id=\"blink\" length=\"0.9\" repeat=\"once\" gap=\"1-2\"/></clips>";
    std::vector<sg::Inputs> moments;
    for (int i = 0; i < 40; ++i) {
        sg::Inputs in;
        in.time = i * 0.21;
        moments.push_back(in);
    }
    const auto layer = [&](const char *x, bool blinks) {
        return std::string("<layer source=\"m\" y=\"20\" x=\"") + x + "\">" +
               (blinks ? "<keys property=\"opacity\" clip=\"blink\">" + keys + "</keys>" : "") + "</layer>";
    };
    const auto pair = d.Draw(Stage("", clip + layer("20", true) + layer("100", true)), moments);
    const auto left = d.Draw(Stage("", clip + layer("20", true) + layer("100", false)), moments);
    const auto still = d.Draw(Stage("", layer("20", false) + layer("100", false)), moments);
    const auto none = d.Draw(Stage("", ""), moments);
    bool together = pair.size() == moments.size() && left.size() == moments.size() && still.size() == moments.size() && none.size() == moments.size();
    int shown = 0, hidden = 0;
    for (size_t i = 0; together && i < moments.size(); ++i) {
        // Both shown: as the pair that does not blink. Both hidden: as nothing. Never one without the other, and the
        // left one alone blinks when the pair does.
        const bool all = pair[i] == still[i], neither = pair[i] == none[i];
        together = (all || neither) && all == (left[i] == still[i]);
        shown += all;
        hidden += neither;
    }
    CHECK(together && shown > 5 && hidden > 5);
}

// Additive keys over a fixed place are drawn as keys that set it to the sum; keys by an input as at its value.
TEST(SceneAdditiveAndInputKeysAreDrawnAsTheirSum) {
    Drawer d;
    const auto moments = Times({0, 1, 2.5, 4});
    const auto added = d.Draw(Stage(" length=\"4\"", "<layer source=\"m\" x=\"40\" y=\"10\"><keys property=\"x\" add=\"true\"><key at=\"0\" value=\"0\"/>"
                                                    "<key at=\"4\" value=\"80\"/></keys><keys property=\"y\" add=\"true\" weight=\"0.5\"><key at=\"0\" value=\"0\"/>"
                                                    "<key at=\"4\" value=\"80\"/></keys></layer>"),
                              moments);
    const auto set = d.Draw(Stage(" length=\"4\"", "<layer source=\"m\" x=\"40\" y=\"10\"><keys property=\"x\"><key at=\"0\" value=\"40\"/>"
                                                  "<key at=\"4\" value=\"120\"/></keys><keys property=\"y\"><key at=\"0\" value=\"10\"/>"
                                                  "<key at=\"4\" value=\"50\"/></keys></layer>"),
                            moments);
    CHECK(Same(added, set, L"additive keys") && Differ(added[0], added[2]));
    // Keys by waking, at each waking moment, as the layer placed where they say.
    std::vector<sg::Inputs> waking;
    for (const double w : {0.0, 0.25, 1.0}) {
        sg::Inputs in;
        in.wake = w;
        in.time = 3;
        waking.push_back(in);
    }
    const auto by = d.Draw(Stage("", "<clips><clip id=\"w\" by=\"wake\"/></clips><layer source=\"m\" y=\"10\"><keys property=\"x\" clip=\"w\">"
                                     "<key at=\"0\" value=\"0\"/><key at=\"0.5\" value=\"100\"/></keys></layer>"),
                           waking);
    CHECK(by.size() == 3);
    for (size_t i = 0; i < by.size() && i < 3; ++i) {
        const char *x[] = {"0", "50", "100"};
        sg::Inputs in = waking[i];
        CHECK(Same({by[i]}, d.Draw(Stage("", std::string("<layer source=\"m\" y=\"10\" x=\"") + x[i] + "\"/>"), {in}), L"keys by waking"));
    }
}

// An automatic ease is drawn where Evaluate puts the layer: as the layer placed there.
TEST(SceneAutomaticEaseIsDrawnWhereItSays) {
    Drawer d;
    const std::string xml = Stage(" length=\"6\"", "<layer id=\"l\" source=\"m\" y=\"20\"><keys property=\"x\"><key at=\"0\" value=\"0\" ease=\"auto\"/>"
                                                   "<key at=\"2\" value=\"40\" ease=\"auto\"/><key at=\"4\" value=\"100\" ease=\"auto\"/><key at=\"6\" value=\"0\"/>"
                                                   "</keys></layer>");
    sg::Document doc;
    CHECK(Read(xml, &doc));
    for (const double t : {1.0, 2.75, 4.5}) {
        const double x = X(doc, L"l", t);
        const auto eased = d.Draw(xml, Times({t}));
        const auto placed = d.Draw(Stage("", Text("<layer source=\"m\" y=\"20\" x=\"%.9g\"/>", x)), Times({t}));
        CHECK(Same(eased, placed, L"the automatic ease"));
    }
    CHECK(X(doc, L"l", 1) > 10 && X(doc, L"l", 1) < 30 && X(doc, L"l", 5) > 0 && X(doc, L"l", 5) < 100);
}

// So are handles between two keys of the same value: out to the side and back, where it is flat without them.
TEST(SceneHandlesAreDrawnWhereTheySay) {
    Drawer d;
    const auto stage = [](const char *shape) {
        return Stage(" length=\"4\"", std::string("<layer id=\"l\" source=\"m\" y=\"20\"><keys property=\"x\"><key at=\"0\" value=\"10\" ease=\"bezier\" ") + shape +
                                           "/><key at=\"4\" value=\"10\"/></keys></layer>");
    };
    const std::string bulging = stage("handles=\"0.3 80 0.7 80\""), flat = stage("bezier=\"0.3 5 0.7 5\"");
    sg::Document doc;
    CHECK(Read(bulging, &doc) && Near(X(doc, L"l", 2), 70));
    const auto still = d.Draw(Stage("", "<layer source=\"m\" y=\"20\" x=\"10\"/>"), Times({0}));
    for (const double t : {0.5, 2.0, 3.3}) {
        const auto placed = d.Draw(Stage("", Text("<layer source=\"m\" y=\"20\" x=\"%.9g\"/>", X(doc, L"l", t))), Times({t}));
        CHECK(Same(d.Draw(bulging, Times({t})), placed, L"handles"));
        CHECK(Same(d.Draw(flat, Times({t})), still, L"a bezier between equal keys"));
    }
}

// --- Format 2 written as format 3 ---------------------------------------------------------------------------------

namespace {
// A scene package laid out in a folder: scene.xml and the files it names, by their paths there.
scene::Files Folder(const fs::path &dir) {
    scene::Files files;
    std::error_code ec;
    for (auto it = fs::recursive_directory_iterator(dir, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        if (!it->is_regular_file()) continue;
        std::ifstream in(it->path(), std::ios::binary);
        files.push_back({fs::relative(it->path(), dir, ec).generic_wstring(), {std::istreambuf_iterator<char>(in), {}}});
    }
    return files;
}
std::vector<std::wstring> Listed(const wchar_t *name) {
    std::vector<wchar_t> text(32767);
    std::wstring rest = GetEnvironmentVariableW(name, text.data(), (DWORD)text.size()) ? text.data() : L"";
    std::vector<std::wstring> out;
    while (!rest.empty()) {
        const size_t end = std::min(rest.find(L';'), rest.size());
        if (end) out.push_back(rest.substr(0, end));
        rest.erase(0, end + 1);
    }
    return out;
}
// Draws a package and the same with its scene.xml written back by Write() as format 3, at moments, on `device`.
bool AlikeAsFormatThree(ID3D11Device *device, const fs::path &dir, int w, int h) {
    scene::Files package = Folder(dir);
    scene::File *xml = nullptr;
    for (auto &f : package) if (f.name == L"scene.xml") xml = &f;
    sg::Document d;
    std::wstring why;
    std::string text = xml ? std::string(xml->bytes.begin(), xml->bytes.end()) : std::string();
    // A format 3 scene that uses nothing format 2 lacks says the same as format 2.
    if (const size_t at = text.find("format=\"3\""); at != std::string::npos && sg::FormatOf(text) == 3) {
        text.replace(at, 10, "format=\"2\"");
        xml->bytes.assign(text.begin(), text.end());
    }
    if (!xml || sg::FormatOf(text) != 2 || !sg::Parse(text, sg::Mode::Package, &d, &why)) {
        std::wprintf(L"    %s: not a format 2 scene: %s\n", dir.c_str(), why.c_str());
        return false;
    }
    scene::Files three = package;
    for (auto &f : three) if (f.name == L"scene.xml") { const std::string written = sg::Write(d); f.bytes.assign(written.begin(), written.end()); }
    const double moments[] = {0, 1.7, 6.5, 13.3, 25, 37.9};
    const auto draw = [&](const scene::Files &files, std::vector<std::vector<uint8_t>> *out) {
        scene::Files library;
        scene::Renderer renderer;
        if (!scene::Import(device, files, &library, &why) || !renderer.Open(device, library, w, h, 0, &why)) return false;
        D3D11_TEXTURE2D_DESC td{};
        td.Width = w; td.Height = h; td.MipLevels = td.ArraySize = 1; td.Format = DXGI_FORMAT_B8G8R8A8_UNORM; td.SampleDesc.Count = 1;
        td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        ComPtr<ID3D11Texture2D> output, staging;
        device->CreateTexture2D(&td, nullptr, &output);
        td.BindFlags = 0; td.Usage = D3D11_USAGE_STAGING; td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        device->CreateTexture2D(&td, nullptr, &staging);
        ComPtr<ID3D11DeviceContext> context;
        device->GetImmediateContext(&context);
        for (const double t : moments) {
            scene::Inputs in;
            in.data.time = t;
            float ms = 0;
            if (!renderer.Draw(in, nullptr, output.Get(), 1, &ms, &why)) return false;
            context->CopyResource(staging.Get(), output.Get());
            D3D11_MAPPED_SUBRESOURCE m{};
            if (FAILED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &m))) return false;
            std::vector<uint8_t> frame((size_t)w * h * 4);
            for (int y = 0; y < h; ++y) memcpy(&frame[(size_t)y * w * 4], (uint8_t *)m.pData + (size_t)y * m.RowPitch, (size_t)w * 4);
            context->Unmap(staging.Get(), 0);
            out->push_back(std::move(frame));
        }
        return true;
    };
    std::vector<std::vector<uint8_t>> a, b;
    if (!draw(package, &a) || !draw(three, &b)) {
        std::wprintf(L"    %s: %s\n", dir.c_str(), why.c_str());
        return false;
    }
    const bool same = Same(a, b, dir.c_str());
    std::wprintf(L"    %s at %dx%d: %s\n", dir.filename().c_str(), w, h, same ? L"the same as format 3" : L"NOT the same as format 3");
    return same;
}
}  // namespace

// The examples the scene skill ships with, written as format 2, are drawn the same written back as format 3. With
// ANIMELOGON_FORMAT2_SCENES set to package folders separated by ';', those too, on this machine's graphics card at
// 1280 x 720.
TEST(SceneFormatTwoIsDrawnAlikeWrittenAsFormatThree) {
    ComPtr<ID3D11Device> warp = Warp();
    std::error_code ec;
    int examples = 0;
    for (const auto &e : fs::directory_iterator(ANIMELOGON_SCENE_EXAMPLES, ec)) {
        if (!e.is_directory()) continue;
        CHECK(AlikeAsFormatThree(warp.Get(), e.path(), 320, 180));
        ++examples;
    }
    CHECK(examples >= 4);
    const std::vector<std::wstring> more = Listed(L"ANIMELOGON_FORMAT2_SCENES");
    if (more.empty()) return;
    ComPtr<ID3D11Device> device;
    std::wstring why;
    CHECK(scene::Device(&device, &why));
    for (const std::wstring &dir : more) CHECK(device && AlikeAsFormatThree(device.Get(), dir, 1280, 720));
}
