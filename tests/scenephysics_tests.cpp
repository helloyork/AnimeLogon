// Bone physics: the strand itself (app/src/strand.h) held to what is known of pendulums, to itself at half the step and to
// values written down here, which every processor is to come to; and what the Editor makes of it (app/src/sceneedit.h
// SetPhysics): tracks that stay near it, come round, follow what they were worked out from, and nobody else's keys touched.
#include "check.h"

#include <chrono>
#include <cmath>
#include <set>

#include "animelogon/rig.h"
#include "animelogon/scenegraph.h"
#include "animelogon/scenestage.h"
#include "animelogon/sha256.h"
#include "animelogon/text.h"
#include "json.h"
#include "project_box.h"
#include "rigedit.h"
#include "sceneedit.h"
#include "strand.h"

using namespace animelogon;
using app::sceneedit::Moment;
using app::sceneedit::MomentRef;
namespace edit = app::sceneedit;
namespace sg = animelogon::scenegraph;
namespace st = app::strand;

// The drives of the fixed values below are to be the same to the last bit too.
#pragma fp_contract(off)

namespace {

constexpr double kPi = 3.14159265358979323846;

std::wstring Pixels(int n) { return Format(L"%064x", n); }
sg::Document Read(const std::string &text) {
    sg::Document d;
    std::wstring why;
    if (!sg::Parse(text, sg::Mode::Package, &d, &why)) {
        std::printf("  does not read: %ls\n%s\n", why.c_str(), text.c_str()), std::fflush(stdout);
        CHECK(false);
    }
    return d;
}
sg::Document Read(const MomentRef &m) { return Read(m->scene.document); }
MomentRef Of(const std::string &body, const std::string &attributes = "", const std::string &settings = "") {
    auto m = std::make_shared<Moment>();
    m->scene.document = sg::Write(Read("<scene format=\"3\" name=\"Sea\" width=\"1920\" height=\"1080\"" + attributes + ">" + settings +
                                       "<assets><image id=\"image-1\" file=\"pictures/image-1.png\"/><rig id=\"rig-1\" file=\"rigs/rig-1.rig\"/></assets>" + body + "</scene>"));
    m->scene.pixels = {{L"image-1", Pixels(1)}, {L"rig-1", Pixels(2)}};
    return m;
}
const std::string kLayer = "<layer id=\"layer-1\" source=\"image-1\" x=\"300\" y=\"100\" width=\"400\" height=\"800\" rig=\"rig-1\"";
// A layer that turns by twelve degrees and back, with a lock of hair hanging from it.
const std::string kTurns = kLayer + "><keys property=\"rotation\"><key at=\"2\" value=\"0\"/><key at=\"3\" value=\"12\"/><key at=\"6\" value=\"12\"/><key at=\"7\" value=\"0\"/></keys></layer>";
const wchar_t kHair[] = L"layer-1/hair-1";

// A strand of five bones down the layer, each 144 points long, and beside it one that hangs from its second.
std::shared_ptr<const rig::Rig> Strand() {
    static const std::shared_ptr<const rig::Rig> strand = [] {
        const scenedraft::Pixels p{scenedraft::Format::Color, 100, 200, std::vector<uint8_t>(100 * 200 * 4, 255)};
        std::vector<rig::Bone> bones;
        for (int i = 0; i < 5; ++i) bones.push_back({L"hair-" + std::to_wstring(i + 1), i - 1, .5, .05 + .18 * i, .5, .05 + .18 * (i + 1)});
        bones.push_back({L"bow-1", 1, .55, .4, .9, .55});
        rig::MeshOptions options;
        options.spacing = 1.0 / 24;
        rig::Mesh mesh;
        auto r = std::make_shared<rig::Rig>();
        std::wstring why;
        CHECK(rig::BuildMesh(p, nullptr, &bones, options, &mesh, &why) && rig::Bind(mesh, bones, r.get(), &why));
        return r;
    }();
    return strand;
}
app::scenedrag::Canvas Canvas() {
    app::scenedrag::Canvas c;
    c.width = 1920, c.height = 1080;
    c.own = [](const sg::Placed &) { return sg::Size{100, 200}; };
    c.rig = [](const std::wstring &) { return Strand(); };
    return c;
}
edit::Result Do(const Moment &m, const std::wstring &text) {
    json::Value v;
    CHECK(json::Parse(text, &v));
    return edit::Apply(m, v, {[](const scenedraft::Pixels &) { return Pixels(9); }, nullptr, Canvas(), {}});
}
// An edit, and what the project then does of itself.
MomentRef Done(const MomentRef &m, const std::wstring &text) {
    const edit::Result r = Do(*m, text);
    if (!r) std::printf("  refused: %ls: %s\n", text.c_str(), ToUtf8(r.why).c_str()), std::fflush(stdout);
    CHECK(r);
    return r ? edit::PhysicsKept(r.moment, Canvas()) : m;
}
MomentRef Hung(const MomentRef &m, const std::wstring &values = L"", const std::wstring &bone = kHair) {
    return Done(m, L"{\"do\":\"physicsSet\",\"id\":\"" + bone + L"\",\"name\":\"Physics\",\"values\":{" + values + L"}}");
}
bool Has(const MomentRef &m, const std::string &text) { return m->scene.document.find(text) != std::string::npos; }
// How far one of the layer's bones is turned.
double Turned(const sg::Document &d, const std::wstring &bone, double time) {
    sg::Inputs in;
    in.time = time;
    const sg::Frame f = sg::EvaluateAll(d, {}, in);
    for (const sg::PlacedBone &b : f.nodes[0].bones)
        if (b.bone->id == bone) return b.pose.rotation;
    return 0;
}
const sg::Motion *Track(const sg::Document &d, const std::wstring &id) {
    for (const sg::Node &n : d.nodes)
        for (const sg::Bone &b : n.bones)
            for (const sg::Motion &m : b.motions)
                if (m.id == id) return &m;
    return nullptr;
}
std::string Saved(const MomentRef &m) {
    app::project::Moment whole;
    whole.theme = app::project::Text("t"), whole.edits = app::project::Text("e"), whole.animation = m;
    return app::project::Serialize(whole);
}

// A strand hanging straight down.
st::Strand Hanging(double length, int parts) { return {std::vector<double>(parts, length / parts), std::vector<double>(parts, kPi / 2)}; }
// A run whose carrier turns by `degrees` and back.
st::Run Nods(double length, double degrees) {
    const size_t n = (size_t)(length * 60);
    st::Run run;
    run.length = length;
    run.x.assign(n, 0), run.y.assign(n, 0);
    const auto smooth = [](double u) { return u <= 0 ? 0 : u >= 1 ? 1 : u * u * u * (10 + u * (6 * u - 15)); };
    for (size_t i = 0; i < n; ++i) run.turn.push_back((smooth((i / 60.0 - 2) / 0.8) - smooth((i / 60.0 - 6) / 0.8)) * degrees * kPi / 180);
    return run;
}

}  // namespace

// A rod let go swings as long as the known answer says, however far it is let go from, and the nearer to it the smaller the
// steps, by their square.
TEST(StrandOfOnePartIsAPendulum) {
    for (const double from : {0.05, 1.0, 2.5}) {
        st::Body b;
        b.rest = Hanging(300, 1);
        b.spring = b.friction = {0};
        b.pull = 9810;
        // 2 pi sqrt(2 L / 3 g) over the arithmetic-geometric mean of 1 and cos(angle / 2).
        double m = 1, g = std::cos(from / 2);
        for (int i = 0; i < 8; ++i) {
            const double both = (m + g) / 2;
            g = std::sqrt(m * g), m = both;
        }
        const double known = 2 * kPi * std::sqrt(2 * 300 / (3 * 9810.0)) / m;
        double off[2] = {};
        for (int finer = 0; finer < 2; ++finer) {
            const double h = 1 / (finer ? 240.0 : 120.0);
            st::State s{{from}, {0}, {0}};
            st::Step(b, {}, 0, &s);
            double t = 0, last = from, crossed = 0, most = 0;
            for (int n = 0; n < 20;) {
                st::Step(b, {}, h, &s);
                t += h;
                most = std::max(most, std::abs(s.turn[0]));
                if ((last > 0) != (s.turn[0] > 0)) ++n, crossed = t - h * s.turn[0] / (s.turn[0] - last);
                last = s.turn[0];
            }
            const double period = crossed / 19.5 * 2;
            off[finer] = std::abs(period - known);
            std::printf("  from %.2f at 1/%d s: %.6f s a swing, known %.6f; as far as %.4f after ten\n", from, finer ? 240 : 120, period, known, most);
            CHECK(off[finer] < 1e-3 * known && std::abs(most - from) < 1e-2 * from);
        }
        CHECK(off[1] < off[0] * 0.35);
    }
}

// Half the step changes next to nothing, the parts it is cut into little, the same run gives the same bytes; and the values
// are those written down here to the last bit, whatever the processor.
TEST(StrandIsTheSameEveryTime) {
    const st::Run run = Nods(12, 12);
    const st::Body body = st::Made(Hanging(400, 6), {}, 1080);
    const st::Swing once = st::Follow(body, run, 2), again = st::Follow(body, run, 2), finer = st::Follow(body, run, 4);
    CHECK(once.turn == again.turn && once.speed == again.speed && once.rounds == again.rounds);
    const struct {
        int part, at;
        double turn, speed;
    } fixed[] = {{0, 150, -0x1.4d910ab7e0034p-5, -0x1.aa2002edfc6f6p-5},
                 {2, 157, -0x1.bdb8869e52bf8p-5, -0x1.4c73446da0988p-7},
                 {5, 163, -0x1.351c384e027a0p-6, 0x1.80422bedd590cp-4},
                 {5, 380, -0x1.02e45769d8fa0p-9, 0x1.1f933b946d350p-4},
                 {3, 719, 0x1.3b63719101648p-44, 0x1.4496e3a316e18p-47}};
    for (const auto &f : fixed) {
        if (once.turn[f.part][f.at] != f.turn || once.speed[f.part][f.at] != f.speed) std::printf("  part %d at %d: %a, %a\n", f.part, f.at, once.turn[f.part][f.at], once.speed[f.part][f.at]);
        CHECK(once.turn[f.part][f.at] == f.turn && once.speed[f.part][f.at] == f.speed);
    }
    double off = 0, most = 0;
    for (size_t p = 0; p < 6; ++p)
        for (size_t i = 0; i < run.moments(); ++i) {
            off = std::max(off, std::abs(once.turn[p][i] - finer.turn[p][i]));
            most = std::max(most, std::abs(once.turn[p][i]));
        }
    std::printf("  a joint turns by up to %.2f degrees; half the step changes it by %.4f\n", most * 180 / kPi, off * 180 / kPi);
    CHECK(most > 0.02 && off < most * 0.01);
    double whole[2][2] = {};
    for (const int parts : {3, 12}) {
        const st::Swing s = st::Follow(st::Made(Hanging(400, parts), {}, 1080), run, 2);
        for (const int at : {0, 1})
            for (int p = 0; p < parts; ++p) whole[parts == 12][at] += s.turn[p][at ? 460 : 150];
    }
    std::printf("  its tip, in three parts and in twelve: %.3f and %.3f, %.3f and %.3f degrees\n", whole[0][0] * 57.2958, whole[1][0] * 57.2958, whole[0][1] * 57.2958, whole[1][1] * 57.2958);
    for (const int at : {0, 1}) CHECK(std::abs(whole[0][at] - whole[1][at]) < 0.2 * (std::abs(whole[1][at]) + 0.02));
}

// A strand nothing moves stays exactly as it is drawn, whichever way it is drawn and however hard it is pulled.
TEST(StrandNothingMovesStaysAsDrawn) {
    st::Run run = Nods(4, 0);
    for (const double angle : {90.0, 30.0, 0.0, -90.0, 200.0}) {
        st::Strand s = Hanging(300, 5);
        for (size_t i = 0; i < 5; ++i) s.angle[i] = (angle + 11.0 * i) * kPi / 180;
        const st::Swing still = st::Follow(st::Made(s, {0.1, 0.1, 2, 2, 0}, 1080), run, 2);
        for (const auto &part : still.turn)
            for (const double v : part) CHECK(v == 0);
    }
}

// However it is thrown about, with nothing to hold or to slow it, it bends and does not wind itself up: by a drive that turns
// nearly half round and back, by one that does not come back, so that it jumps where the run begins again, and by one that
// jumps to and fro.
TEST(StrandDoesNotFoldOver) {
    const st::Run there = Nods(6, 170), back = Nods(9, 170);
    st::Run jumps = Nods(6, 0);
    for (size_t i = 0; i < jumps.moments(); ++i) jumps.turn[i] = i / 30 % 2 ? 170 * kPi / 180 : 0;
    CHECK(there.turn.back() > 1 && std::abs(back.turn.back()) < 1e-9);
    const std::pair<const char *, const st::Run *> drives[] = {{"turned and back", &back}, {"turned and left there", &there}, {"jumping", &jumps}};
    for (const auto &[name, run] : drives) {
        double most = 0;
        bool finite = true;
        for (const double gravity : {0.0, 1.0, 2.0})
            for (const double stiffness : {0.0, 0.15, 1.0})
                for (const double air : {0.0, 1.0})
                    for (const auto &part : st::Follow(st::Made(Hanging(300, 5), {stiffness, air, gravity, 1, 0}, 1080 * 0.35), *run, 2).turn)
                        for (const double v : part) finite = finite && std::isfinite(v), most = std::max(most, std::abs(v));
        std::printf("  %s: a joint bends by up to %.0f degrees\n", name, most * 180 / kPi);
        CHECK(finite && most < 1.2);
    }
}

// Hair and cloth are drawn after what carries them and stay where they come to: the nearer the tip the later, and once what
// carries them has stopped, not back and past it. What is stiff and has little of the air does swing past: it is a spring.
TEST(StrandIsDrawnAfterAndDoesNotSpringBack) {
    const st::Run run = Nods(12, 12);
    constexpr size_t kStays = 345;  // the last moment it is still turned
    struct Seen {
        std::vector<std::vector<double>> turn, aside;  // of each part, as it is seen: what carries it with it
    };
    const auto seen = [&](const st::Nature &nature, int parts) {
        const st::Swing s = st::Follow(st::Made(Hanging(430, parts), nature, 1080 * 0.35), run, 2);
        CHECK(s.open == 0);
        Seen all{std::vector<std::vector<double>>(parts, run.turn), std::vector<std::vector<double>>(parts, std::vector<double>(run.moments(), 0))};
        for (int p = 0; p < parts; ++p)
            for (size_t i = 0; i < run.moments(); ++i) {
                for (int q = 0; q <= p; ++q) all.turn[p][i] += s.turn[q][i];
                all.aside[p][i] = (p ? all.aside[p - 1][i] : 0) + 430.0 / parts * std::sin(all.turn[p][i]);
            }
        return all;
    };
    // How long after the turn begins the end of a part has gone half of its way; and how much farther than its way it goes.
    const auto half = [&](const std::vector<double> &aside) {
        return (std::find_if(aside.begin(), aside.end(), [&](double v) { return v > aside[kStays] / 2; }) - aside.begin()) / 60.0 - 2;
    };
    const auto past = [&](const std::vector<double> &aside) { return *std::max_element(aside.begin(), aside.begin() + kStays) / aside[kStays] - 1; };
    for (const st::Nature &nature : {st::Nature{}, st::Nature{0.05, 0.75, 0.8, 1, 0}}) {
        const Seen all = seen(nature, 6);
        std::printf("  half the way after %.2f s at the root, %.2f in the middle and %.2f at the tip, which goes %.1f%% too far\n", half(all.aside[0]), half(all.aside[2]), half(all.aside[5]),
                    past(all.aside[5]) * 100);
        for (int p = 1; p < 6; ++p) CHECK(half(all.aside[p]) >= half(all.aside[p - 1]) && past(all.aside[p]) < 0.03);
        CHECK(half(all.aside[5]) > half(all.aside[0]) + 0.3);
        // It hangs the way it is drawn while what carries it stays turned, but for its root.
        CHECK(all.turn[0][kStays] > 4 * kPi / 180 && std::abs(all.turn[5][kStays]) < 1 * kPi / 180);
    }
    const Seen sprung = seen({0.9, 0.1, 0, 1, 0}, 6);
    std::printf("  the tip of a spring goes %.1f%% too far\n", past(sprung.aside[5]) * 100);
    CHECK(past(sprung.aside[5]) > 0.1 && std::abs(sprung.turn[5][kStays] - run.turn[kStays]) < 1 * kPi / 180);
    // The wind goes down along it, and comes round with the run.
    st::Nature windy;
    windy.wind = 0.5;
    const st::Swing blown = st::Follow(st::Made(Hanging(430, 6), windy, 1080 * 0.35), Nods(12, 0), 2);
    double most = 0;
    for (const auto &part : blown.turn)
        for (const double v : part) most = std::max(most, std::abs(v) * 180 / kPi);
    std::printf("  in the wind a joint turns by up to %.2f degrees\n", most);
    CHECK(blown.open == 0 && most > 0.5 && most < 15);
}

// However it is made and however it is thrown about it stays a strand: its tip would crack like a whip, and what is worked
// out in steps too long for that would never come down again.
TEST(StrandStaysOneHoweverItIsThrown) {
    uint32_t seed = 7;
    const auto any = [&](double from, double to) {
        seed = seed * 1664525 + 1013904223;
        return from + (to - from) * (seed >> 8) / 16777216.0;
    };
    const auto some = [&](double to) { return any(0, 1) < 0.25 ? 0 : any(0, to); };
    double worst = 0;
    for (int n = 0; n < 40; ++n) {
        st::Run run;
        run.length = 4;
        const double turns = any(0, 3), often = std::floor(any(1, 16)), goes = any(0, 400), round = std::floor(any(1, 12)), every = std::floor(any(10, 90));
        const bool jumps = any(0, 1) < 0.3, thrown = any(0, 1) < 0.3;
        for (int i = 0; i < 240; ++i) {
            double turn, x, y, unused;
            st::SineCosine(2 * kPi * often * i / 240, &turn, &unused);
            st::SineCosine(2 * kPi * round * i / 240, &x, &y);
            const bool there = (int)(i / every) % 2;
            run.turn.push_back(turns * (jumps ? there : turn)), run.x.push_back(goes * (thrown ? there : x)), run.y.push_back(goes * 0.4 * y);
        }
        const int parts = 1 + (int)any(0, 16);
        const st::Nature nature{some(1), some(1), some(2), any(0, 2), some(1)};
        const st::Swing s = st::Follow(st::Made(Hanging(any(40, 900), parts), nature, any(150, 900)), run, 2);
        double most = 0;
        for (const auto &part : s.turn)
            for (const double v : part) most = std::isfinite(v) ? std::max(most, std::abs(v)) : 1e9;
        if (most > 3) std::printf("  %d parts, stiffness %.2f air %.2f gravity %.2f: a joint turns by %.3g\n", parts, nature.stiffness, nature.air, nature.gravity, most);
        CHECK(most < 3);
        worst = std::max(worst, most);
    }
    std::printf("  a joint turns by up to %.0f degrees\n", worst * 180 / kPi);
}

// What carries it being put elsewhere in no time does not throw it: it goes along, and swings to how it hangs there. A
// movement, however quick a figure makes it, counts as all it is.
TEST(StrandGoesAlongWithAJump) {
    const st::Strand hair = Hanging(300, 5);
    const st::Body body = st::Made(hair, {}, 1080 * 0.35);
    st::Run put = Nods(6, 0);
    for (size_t i = 180; i < put.moments(); ++i) put.x[i] = 900;
    for (const auto &part : st::Follow(body, put, 2).turn)
        for (const double v : part) CHECK(v == 0);
    // Turned by 20 degrees at once, and back at once where the run begins again: no farther than it then hangs and its swing.
    st::Run turned = Nods(8, 0);
    for (size_t i = 240; i < turned.moments(); ++i) turned.turn[i] = 20 * kPi / 180;
    const st::Swing s = st::Follow(body, turned, 2);
    double most = 0, step = 0;
    for (size_t i = 0; i < turned.moments(); ++i) {
        double tip = 0, next = 0;
        for (const auto &part : s.turn) tip += part[i], next += part[(i + 1) % turned.moments()];
        most = std::max(most, std::abs(tip)), step = std::max(step, std::abs(next - tip));
    }
    std::printf("  a turn of 20 degrees at once: the tip swings by up to %.1f, by at most %.2f from one moment to the next\n", most * 180 / kPi, step * 180 / kPi);
    CHECK(s.open == 0 && most < 40 * kPi / 180 && step < 5 * kPi / 180);
    st::Body any = body;
    any.most = 0;
    CHECK(st::Follow(body, Nods(12, 60), 2).turn == st::Follow(any, Nods(12, 60), 2).turn);
}

// What is made of it is that physics, worked out here from the layer's movement alone, within half a point at the tip; with
// few keys, and coming round: at the seam neither the value nor the speed jumps.
TEST(ScenePhysicsBecomesKeys) {
    for (const std::string length : {"12", "60"}) {
        const MomentRef m = Of(kLayer + "><wave property=\"x\" amplitude=\"60\" period=\"4\"/></layer>", " length=\"" + length + "\"");
        const auto from = std::chrono::steady_clock::now();
        const MomentRef hung = Hung(m);
        const double took = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count();
        CHECK(hung->physics.size() == 1 && hung->physics.at(kHair).tracks.size() == 5 && hung->physics.at(kHair).loose.empty() && !hung->physics.at(kHair).old);
        CHECK(hung->names.at(hung->physics.at(kHair).tracks[2]) == L"Physics");
        const sg::Document d = Read(hung);
        st::Run run;
        run.length = d.length;
        const size_t n = (size_t)(d.length * 60);
        for (size_t i = 0; i < n; ++i) run.x.push_back(60 * std::sin(2 * kPi * i / 240)), run.y.push_back(0), run.turn.push_back(0);
        const st::Swing known = st::Follow(st::Made(Hanging(720, 5), {}, 1080 * 0.35), run, 2);
        double off = 0, most = 0;
        size_t keys = 0;
        for (int b = 0; b < 5; ++b) {
            const std::wstring bone = L"hair-" + std::to_wstring(b + 1);
            for (size_t i = 0; i < n; i += 7) {
                off = std::max(off, std::abs(Turned(d, bone, i / 60.0) - known.turn[b][i] * 180 / kPi) * (720 - 144 * b) * kPi / 180);
                most = std::max(most, std::abs(known.turn[b][i]) * 180 / kPi);
            }
            const sg::Motion *track = Track(d, hung->physics.at(kHair).tracks[b]);
            CHECK(track && track->add && track->property == L"rotation" && track->keys.front().at == 0 && track->keys.back().at == d.length &&
                  track->keys.front().value == track->keys.back().value);
            if (!track) continue;
            keys += track->keys.size();
            const double e = 1e-3, before = (Turned(d, bone, d.length - 1e-9) - Turned(d, bone, d.length - e)) / e, after = (Turned(d, bone, d.length + e) - Turned(d, bone, d.length)) / e;
            CHECK(std::abs(Turned(d, bone, d.length - 1e-6) - Turned(d, bone, d.length + 1e-6)) < 1e-3 && std::abs(before - after) < 0.15);
        }
        std::printf("  %s s: %.1f ms, %zu keys on five bones, a joint turned by up to %.2f degrees, at most %.2f points off\n", length.c_str(), took, keys, most, off);
        CHECK(most > 0.3 && off < 0.75 && keys < (length == "12" ? 160u : 800u));
        // The scene has nothing but tracks of it, and the theme built no word of it.
        CHECK(!Has(hung, "hysics") && edit::Built(*hung, Canvas().own).document.find("hysics") == std::string::npos);
    }
}

// What does not come round with the timeline is said, and the seam is as smooth all the same; what is there by chance, or
// follows data, is said and not counted; a camera is neither.
TEST(ScenePhysicsComesRoundWithWhatDoesNot) {
    const auto only = [](const MomentRef &m) { return m->physics.at(kHair); };
    MomentRef m = Hung(Of("<camera><keys property=\"x\"><key at=\"1\" value=\"0\"/><key at=\"2\" value=\"200\"/></keys></camera>" + kLayer +
                          "><wander property=\"x\" amplitude=\"80\" period=\"3\"/><wave property=\"rotation\" amplitude=\"9\" period=\"5\"/><drive property=\"scale\" by=\"audio.bass\" from=\"1\" to=\"1.4\"/></layer>"));
    CHECK(only(m).loose == (std::vector<std::pair<std::wstring, std::wstring>>{{L"layer-1", L"x"}, {L"layer-1", L"rotation"}}));
    CHECK(only(m).left == (std::vector<std::pair<std::wstring, std::wstring>>{{L"layer-1", L"scale"}}));
    const sg::Document d = Read(m);
    for (const wchar_t *bone : {L"hair-1", L"hair-3", L"hair-5"}) {
        const auto at = [&](double t) { return Turned(d, bone, t); };
        const double h = 1.0 / 60, before = (at(12 - 1e-9) - at(12 - h)) / h, after = (at(12 + h) - at(12)) / h, next = (at(12 + 2 * h) - at(12 + h)) / h;
        std::printf("  %ls at the seam: %.3f degrees, then %.3f; %.2f a second, then %.2f and %.2f\n", bone, at(12 - 1e-9), at(12), before, after, next);
        CHECK(std::abs(at(12 - 1e-9) - at(12)) < 1e-3 && std::abs(before - after) < 0.5 + 1.5 * std::abs(after - next));
    }
    const std::string camera = m->scene.document.substr(m->scene.document.find("<camera"));
    const MomentRef without = Hung(Of(kLayer + "><wander property=\"x\" amplitude=\"80\" period=\"3\"/><wave property=\"rotation\" amplitude=\"9\" period=\"5\"/></layer>"));
    for (const double t : {1.0, 5.5, 11.0}) CHECK(std::abs(Turned(Read(without), L"hair-3", t) - Turned(d, L"hair-3", t)) < 0.05);
}

// Keys that do not come back to where they began make the layer jump where the timeline begins again, and keys that hold
// make it jump anywhere: the tracks made have neither jump, in their value or in their speed.
TEST(ScenePhysicsTakesADriveThatJumps) {
    const std::string body = "><keys property=\"rotation\"><key at=\"2\" value=\"0\"/><key at=\"3\" value=\"25\"/><key at=\"6\" value=\"25\" ease=\"step\"/><key at=\"8\" value=\"-10\"/><key at=\"12\" value=\"40\"/></keys></layer>";
    const MomentRef hung = Hung(Of(kLayer + body));
    const sg::Document d = Read(hung);
    for (const wchar_t *bone : {L"hair-1", L"hair-3", L"hair-5"}) {
        double most = 0, step = 0, turn = 0;
        const double h = 1.0 / 120;
        const auto speed = [&](double t) { return (Turned(d, bone, t + h) - Turned(d, bone, t)) / h; };
        for (double t = 0; t < 14; t += h) {
            most = std::max(most, std::abs(Turned(d, bone, t)));
            step = std::max(step, std::abs(Turned(d, bone, t + h) - Turned(d, bone, t)));
            turn = std::max(turn, std::abs(speed(t + h) - speed(t)));
        }
        const double seam = std::abs(speed(12) - speed(12 - h));
        std::printf("  %ls: up to %.1f degrees, at most %.2f in a step; its speed changes by up to %.1f a second in one, by %.1f at the seam\n", bone, most, step, turn, seam);
        CHECK(most > 1 && most < 40 && step < 1 && std::abs(Turned(d, bone, 12 - 1e-6) - Turned(d, bone, 12)) < 1e-3 && seam <= turn && turn < 45);
    }
}

// Nothing else is touched: not the author's keys, nor the sway, which goes on over it; a still scene's tracks move nothing.
TEST(ScenePhysicsLeavesTheRest) {
    const std::string sways = kLayer + "><bone id=\"hair-1\"><sway strength=\"10\" period=\"6\"/></bone><bone id=\"hair-2\"><keys property=\"rotation\"><key at=\"0\" value=\"4\"/></keys></bone></layer>";
    const MomentRef still = Of(sways), hung = Hung(still);
    const sg::Document was = Read(still), now = Read(hung);
    CHECK(was.nodes[0].bones[0].motions.empty() && Has(hung, "<sway") && hung->physics.at(kHair).loose.empty());
    for (double t = 0; t < 13; t += 0.7)
        for (const wchar_t *bone : {L"hair-1", L"hair-2", L"hair-5"}) CHECK(std::abs(Turned(was, bone, t) - Turned(now, bone, t)) < 1e-6);

    // Taken away, the scene is as it was; kept, the tracks are like any others.
    const MomentRef moves = Of(kTurns), on = Hung(moves);
    const MomentRef off = Done(on, L"{\"do\":\"physicsRemove\",\"id\":\"layer-1/hair-1\"}");
    CHECK(off->physics.empty() && off->names == moves->names && off->scene.document.find("<keys property=\"rotation\" add") == std::string::npos);
    for (const double t : {0.0, 2.5, 8.0}) CHECK(Turned(Read(off), L"hair-2", t) == 0);
    const MomentRef kept = Done(on, L"{\"do\":\"physicsRemove\",\"id\":\"layer-1/hair-1\",\"keep\":true}");
    CHECK(kept->physics.empty() && kept->scene.document == on->scene.document && kept->names == on->names);
    CHECK(Done(kept, LR"({"do":"keySet","id":"layer-1","property":"rotation","at":4,"value":"30"})")->scene.document.find("track-1") != std::string::npos);
}

// Made anew when what carries the chain changes, in the tracks it has, whose names, weights and what moves those stay; never
// over keys changed by hand, until that is asked for; and not for what has no part in it.
TEST(ScenePhysicsFollowsWhatItIsWorkedOutFrom) {
    const MomentRef first = Hung(Of(kTurns));
    const auto of = [](const MomentRef &m) { return m->physics.at(kHair); };
    const std::vector<std::wstring> tracks = of(first).tracks;
    MomentRef m = Done(first, LR"({"do":"rename","id":"track-2","name":"Wind"})");
    m = Done(m, LR"({"do":"setting","kind":"number","label":"Wind","min":0,"max":1,"default":"0.5","on":"layer-1/hair-1","name":"track-1.weight"})");
    m = Done(m, LR"({"do":"keySet","id":"layer-1/hair-2","property":"track-2.weight","at":3,"value":"0.25"})");
    m = Done(m, LR"({"do":"trackAdd","id":"layer-1/hair-1","property":"rotation","keys":[{"at":0,"value":"0"},{"at":6,"value":"1"}],"name":"Mine"})");
    CHECK(of(m).tracks == tracks && !of(m).old);
    const std::string mine = "id=\"track-6\"";
    CHECK(Has(m, mine));
    const double before = Turned(Read(m), L"hair-3", 2.6);

    // Its own key of the chain is part of what it follows: that made it anew. Now the layer turns farther.
    const MomentRef farther = Done(m, LR"({"do":"keySet","id":"layer-1","property":"rotation","at":3,"value":"30"})");
    CHECK(of(farther).tracks == tracks && of(farther).from != of(m).from && of(farther).made != of(m).made && !of(farther).old);
    CHECK(std::abs(Turned(Read(farther), L"hair-3", 2.6)) > std::abs(before) * 1.5);
    CHECK(farther->names == m->names && Has(farther, mine) && Has(farther, "track-2.weight") && Has(farther, "weight=\"$"));
    // The same as if it had been made so at once.
    const MomentRef back = Done(farther, LR"({"do":"keySet","id":"layer-1","property":"rotation","at":3,"value":"12"})");
    CHECK(of(back) == of(m) && back->scene.document == m->scene.document);

    // What has no part in how it is carried leaves it as it is, to the object.
    for (const wchar_t *e : {LR"({"do":"set","id":"layer-1","values":{"opacity":"0.5"}})", LR"({"do":"trackMute","tracks":["track-3"],"muted":true})",
                             LR"({"do":"motionAdd","id":"layer-1","motion":{"kind":"wave","property":"opacity","amplitude":"0.2","period":"2"}})"}) {
        const edit::Result r = Do(*m, e);
        CHECK(r && edit::PhysicsKept(r.moment, Canvas()) == r.moment);
    }

    // A key of its tracks changed by hand stays; then what carries it changes.
    const MomentRef hand = Done(m, LR"({"do":"keySet","id":"layer-1/hair-3","property":"rotation","track":"track-3","at":5,"value":"40"})");
    CHECK(!of(hand).old && std::abs(Turned(Read(hand), L"hair-3", 5) - 40) < 1e-3);
    const MomentRef old = Done(hand, LR"({"do":"keySet","id":"layer-1","property":"rotation","at":3,"value":"30"})");
    CHECK(of(old).old && of(old).tracks == tracks && std::abs(Turned(Read(old), L"hair-3", 5) - 40) < 1e-3);
    json::Writer w;
    w.BeginObject();
    edit::Write(w, *old, {});
    w.EndObject();
    CHECK(w.text().find(L"\"old\":true,\"changed\":true") != std::wstring::npos);
    // Not old any more once it is as it was; and made anew when asked.
    CHECK(!of(Done(old, LR"({"do":"keySet","id":"layer-1","property":"rotation","at":3,"value":"12"})")).old);
    const MomentRef anew = Hung(old);
    CHECK(of(anew) == of(farther) && anew->scene.document == farther->scene.document);
}

// Another length of the timeline, with it; a copy of the layer, with physics of its own; a chain that hangs from another
// moves with that; and all of it is kept in the project's file.
TEST(ScenePhysicsStaysWithItsChain) {
    MomentRef m = Hung(Of(kTurns));
    for (const wchar_t *length : {L"15", L"8", L"60"}) {
        const MomentRef other = Done(m, Format(L"{\"do\":\"sceneLength\",\"length\":%s}", length));
        const sg::Document d = Read(other);
        CHECK(d.length == _wtof(length));
        CHECK(!other->physics.at(kHair).old && Track(d, L"track-1") && Track(d, L"track-1")->keys.back().at == d.length);
        // It moves where the layer does: that is where its keys are.
        CHECK(std::abs(Turned(d, L"hair-3", 2.4)) > 0.2 && std::abs(Turned(d, L"hair-3", 1.9)) < 0.1);
    }
    const double alone = Turned(Read(m), L"hair-3", 2.6);
    m = Hung(m, L"\"air\":0.1", L"layer-1/bow-1");
    CHECK(m->physics.size() == 2 && m->physics.at(L"layer-1/bow-1").tracks.size() == 1 && m->physics.at(L"layer-1/bow-1").air == 0.1);
    CHECK(Turned(Read(m), L"hair-3", 2.6) == alone);
    const std::wstring bow = m->physics.at(L"layer-1/bow-1").made;
    const MomentRef stiff = Hung(m, L"\"stiffness\":1,\"gravity\":0");
    CHECK(stiff->physics.at(L"layer-1/bow-1").made != bow && !stiff->physics.at(L"layer-1/bow-1").old);

    const MomentRef two = Done(m, LR"({"do":"duplicate","id":"layer-1"})");
    CHECK(two->physics.size() == 4 && two->physics.count(L"layer-2/hair-1"));
    if (two->physics.count(L"layer-2/hair-1")) {
        const auto &copy = two->physics.at(L"layer-2/hair-1");
        CHECK(copy.tracks != m->physics.at(kHair).tracks && copy.made == m->physics.at(kHair).made && !copy.old);
        const MomentRef gone = Done(two, LR"({"do":"physicsRemove","id":"layer-2/hair-1"})");
        CHECK(Track(Read(gone), m->physics.at(kHair).tracks[0]) && !Track(Read(gone), copy.tracks[0]));
    }
    CHECK(Done(two, LR"({"do":"remove","ids":["layer-1"]})")->physics.size() == 2);

    app::project::Moment read;
    CHECK(app::project::Parse(Saved(two), &read) && read.animation && read.animation->physics == two->physics && *read.animation == *two);
    MomentRef odd = Hung(Of(kLayer + "><wander property=\"x\" amplitude=\"80\" period=\"3\"/></layer>"), L"\"stiffness\":0.07,\"gravity\":1.99,\"inertia\":0,\"wind\":0.31");
    CHECK(app::project::Parse(Saved(odd), &read) && *read.animation == *odd);
    CHECK(Saved(Of(kTurns)).find("strand") == std::string::npos);
    // One kept when a chain was a spring hangs as a new one does, and is made anew with the next edit that is made.
    std::string before = Saved(m);
    const size_t line = before.find("strand layer-1/hair-1 "), numbers = line + 22;
    CHECK(line != std::string::npos);
    size_t after = numbers;
    for (int i = 0; i < 5; ++i) after = before.find(' ', after) + 1;
    // Its first line ends with the hash of all that comes after it.
    const size_t first = before.find('\n') + 1;
    const std::string rest = before.substr(first, line - first) + "physics layer-1/hair-1 35 30 50 90 100 " + before.substr(after);
    before = before.substr(0, first - 65) + ToUtf8(Sha256Of(rest.data(), rest.size())) + "\n" + rest;
    CHECK(app::project::Parse(before, &read) && read.animation);
    const app::project::BonePhysics plain, &was = read.animation->physics.at(kHair);
    CHECK(was.stiffness == plain.stiffness && was.air == plain.air && was.gravity == plain.gravity && was.inertia == 1 && was.wind == 0 && was.tracks == m->physics.at(kHair).tracks);
    CHECK(edit::PhysicsKept(read.animation, Canvas())->physics.at(kHair) == m->physics.at(kHair));

    // What it cannot be is refused in words.
    for (const wchar_t *e : {LR"({"do":"physicsSet","id":"layer-1/none-1","values":{}})", LR"({"do":"physicsSet","id":"layer-1/hair-1","values":{"gravity":9}})",
                             LR"({"do":"physicsSet","id":"layer-1/hair-1","values":{"elasticity":1}})", LR"({"do":"physicsRemove","id":"layer-1/bow-2"})"}) {
        const edit::Result r = Do(*m, e);
        CHECK(!r && !r.why.empty() && r.why.find(L"project.") == std::wstring::npos);
    }
}

// In a project, through its folder: the keys follow in the same step as what they follow, its bones changed too; every step
// is undone and done again to the byte, and a project read again is the one written.
TEST(ProjectPhysicsIsUndoneToTheByte) {
    const projectbox::Box box;
    projectbox::Page page;
    CHECK(page.New(box.file, L"Harbour") && page.Animate());
    const auto now = [&]() -> const Moment & { return *page.projects.now().animation; };
    const auto pixels = [&](const wchar_t *attribute) -> scenedraft::PixelsRef {
        const sg::Document d = Read(now().scene.document);
        const std::wstring *id = d.nodes[0].Find(attribute);
        return id ? page.projects.folder()->Get(now().scene.pixels.at(*id)) : nullptr;
    };
    const auto rigOf = [&]() -> std::shared_ptr<const rig::Rig> {
        const scenedraft::PixelsRef file = pixels(L"rig");
        auto r = std::make_shared<rig::Rig>();
        return file && rig::Read(file->bytes.data(), file->bytes.size(), r.get(), nullptr) ? r : nullptr;
    };
    app::scenedrag::Canvas canvas;
    canvas.width = 1920, canvas.height = 1080;
    canvas.own = [](const sg::Placed &) { return sg::Size{640, 360}; };
    canvas.rig = [&](const std::wstring &) { return rigOf(); };
    int gesture = 0;
    const auto edit = [&](const std::wstring &text) {
        json::Value v;
        page.projects.Gesture(++gesture);
        return json::Parse(L"[" + text + L"]", &v) && page.projects.Edit(page.library, v.Items(), &page.made, &page.why, canvas) && page.projects.Save();
    };
    const auto bend = [&](const std::wstring &text) {
        json::Value v;
        CHECK(json::Parse(L"[" + text + L"]", &v));
        const app::rigedit::Made made = app::rigedit::Make({rigOf(), pixels(L"source"), nullptr, 0}, v.Items());
        page.why = made.why;
        std::wstring file;
        page.projects.Gesture(++gesture);
        return made.why.empty() && page.projects.Bend(page.library, L"layer-1", made, false, &file, &page.made, &page.why, L"", canvas) && page.projects.Save();
    };
    std::vector<std::string> states{page.Now()};
    const auto step = [&](const char *what, bool ok, size_t tracks) {
        if (!ok) std::printf("  %s: refused: %s\n", what, ToUtf8(page.why).c_str());
        CHECK(ok && page.Now() != states.back());
        states.push_back(page.Now());
        size_t added = 0;
        const sg::Document d = Read(now().scene.document);
        for (const sg::Node &n : d.nodes)
            if (n.id == L"layer-1")
                for (const sg::Bone &b : n.bones)
                    for (const sg::Motion &m : b.motions) added += m.add;
        size_t said = 0;
        for (const auto &[bone, p] : now().physics) {
            if (bone.compare(0, 8, L"layer-1/") == 0) said += p.tracks.size();
            CHECK(!p.old);
        }
        if (added != tracks || said != tracks) std::printf("  %s: %zu tracks, %zu said\n", what, added, said);
        CHECK(added == tracks && said == tracks);
        app::project::Moment read;
        CHECK(app::project::Parse(states.back(), &read) && app::project::Serialize(read) == states.back());
    };
    step("drawn", bend(LR"({"do":"draw","points":[[0.5,0.1],[0.5,0.3],[0.5,0.5],[0.5,0.7],[0.5,0.9]],"parts":4})"), 0);
    step("turned", edit(LR"({"do":"keySet","id":"layer-1","property":"rotation","at":0,"value":"0"},{"do":"keySet","id":"layer-1","property":"rotation","at":2,"value":"15"},{"do":"keySet","id":"layer-1","property":"rotation","at":4,"value":"0"})"), 0);
    step("physics", edit(LR"({"do":"physicsSet","id":"layer-1/bone-1-1","name":"Physics","values":{}})"), 4);
    const std::wstring made = now().physics.at(L"layer-1/bone-1-1").made;
    step("farther", edit(LR"({"do":"keySet","id":"layer-1","property":"rotation","at":2,"value":"25"})"), 4);
    CHECK(now().physics.at(L"layer-1/bone-1-1").made != made);
    step("weighed", edit(LR"({"do":"trackSet","id":"layer-1/bone-1-1","property":"rotation","track":"track-1","values":{"weight":0.5}})"), 4);
    step("split", bend(LR"({"do":"split","chain":"bone-1","at":1})"), 5);
    step("joined", bend(LR"({"do":"join","chain":"bone-1","at":2})"), 4);
    step("without its first bone", bend(LR"({"do":"join","chain":"bone-1","at":0})"), 3);
    step("longer", edit(LR"({"do":"sceneLength","length":20})"), 3);
    step("copied", edit(LR"({"do":"duplicate","id":"layer-1"})"), 3);
    step("set", edit(LR"({"do":"physicsSet","id":"layer-1/bone-1-1","values":{"stiffness":0.8}})"), 3);
    step("bones gone", bend(LR"({"do":"remove","chains":["bone-1"]})"), 0);
    for (size_t i = states.size() - 1; i-- > 0;) CHECK(page.Undo() && page.Now() == states[i]);
    for (size_t i = 1; i < states.size(); ++i) CHECK(page.Redo() && page.Now() == states[i]);
}
