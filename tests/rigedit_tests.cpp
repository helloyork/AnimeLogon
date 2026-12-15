// The bones of a project's layer as the person draws and changes them (app/src/rigedit.h), the weights they
// paint over those made by themselves (rigpaint.h), and all of it in a project: undone, saved, opened, built.
#include "check.h"
#include <windows.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <map>
#include <memory>
#include <random>
#include <set>
#include "animelogon/i18n.h"
#include "animelogon/rig.h"
#include "animelogon/secure.h"
#include "animelogon/scenegraph.h"
#include "animelogon/scenehost.h"
#include "animelogon/text.h"
#include "project_box.h"
#include "projectfolder.h"
#include "rigedit.h"
#include "rigpaint.h"
using namespace animelogon;
namespace edit = app::rigedit;
namespace sd = animelogon::scenedraft;
namespace sg = animelogon::scenegraph;
namespace {

// Someone from the front: a head and a body, and on each side a lock of hair that hangs free from the head on.
constexpr int kWidth = 300, kHeight = 400;
bool Inside(double x, double y) {
    const auto box = [&](double l, double t, double r, double b) { return x >= l && x < r && y >= t && y < b; };
    return box(100, 20, 200, 130) || box(90, 130, 210, 390) || box(40, 40, 100, 60) || box(40, 40, 76, 330) || box(200, 40, 260, 60) || box(224, 40, 260, 330);
}
sd::PixelsRef Figure() {
    static const sd::PixelsRef picture = [] {
        auto p = std::make_shared<sd::Pixels>();
        p->format = sd::Format::Color;
        p->width = kWidth, p->height = kHeight;
        p->bytes.resize((size_t)kWidth * kHeight * 4);
        for (int y = 0; y < kHeight; ++y)
            for (int x = 0; x < kWidth; ++x)
                if (Inside(x, y)) {
                    uint8_t *to = &p->bytes[((size_t)y * kWidth + x) * 4];
                    to[0] = (uint8_t)x, to[1] = (uint8_t)y, to[2] = 90, to[3] = 255;
                }
        return p;
    }();
    return picture;
}

std::vector<json::Value> Edits(const std::wstring &text) {
    json::Value v;
    CHECK(json::Parse(L"[" + text + L"]", &v));
    return v.Items();
}
std::wstring Line(double x0, double y0, double x1, double y1) {
    std::wstring s = L"[";
    for (int i = 0; i <= 8; ++i) s += Format(L"%s[%.5f,%.5f]", i ? L"," : L"", (x0 + (x1 - x0) * i / 8) / kWidth, (y0 + (y1 - y0) * i / 8) / kHeight);
    return s + L"]";
}
// The lock on the left, and the one on the right.
std::wstring Lock(bool right, const std::wstring &more = L"") {
    const double x = right ? 242 : 58;
    return LR"({"do":"draw","points":)" + Line(x, 60, x, 320) + more + L"}";
}

struct Try {
    edit::From from{nullptr, Figure(), nullptr, 0};
    edit::Made made;
    bool operator()(const std::wstring &text) {
        made = edit::Make(from, Edits(text));
        if (!made.why.empty()) return false;
        // As a project keeps it.
        std::shared_ptr<rig::Rig> kept;
        if (made.rig) {
            const std::vector<uint8_t> bytes = rig::Write(*made.rig);
            kept = std::make_shared<rig::Rig>();
            std::wstring why;
            if (!rig::Read(bytes.data(), bytes.size(), kept.get(), &why)) {
                std::printf("  not a rig: %ls\n", why.c_str());
                return false;
            }
        }
        from.rig = kept;
        return true;
    }
    edit::Skeleton Now() const { return from.rig ? edit::Of(*from.rig) : edit::Skeleton{}; }
    std::wstring Ids() const {
        std::wstring s;
        for (const edit::Chain &c : Now().chains) s += (s.empty() ? L"" : L" ") + c.id + L":" + std::to_wstring(c.bones());
        return s;
    }
    edit::Chain Chain(const std::wstring &id) const {
        edit::Skeleton s = Now();
        const edit::Chain *c = s.Find(id);
        return c ? *c : edit::Chain{};
    }
};

// How much of the place in the picture a chain has, at the vertex nearest to it; in a picture of the figure's size unless
// another is said.
double Share(const rig::Rig &r, const std::wstring &chain, double x, double y, double width = kWidth, double height = kHeight) {
    size_t best = 0;
    double least = 1e300;
    for (size_t v = 0; v < r.mesh.vertices.size(); ++v) {
        const double off = std::hypot(r.mesh.vertices[v].x - x / width * r.mesh.width, r.mesh.vertices[v].y - y / height * r.mesh.height);
        if (off < least) least = off, best = v;
    }
    double sum = 0;
    for (int i = 0; i < rig::kWeights; ++i) {
        const std::wstring &id = r.bones[r.bindings[best].bone[i]].id;
        if (id.substr(0, id.rfind(L'-')) == chain) sum += (double)r.bindings[best].weight[i] / rig::kWholeWeight;
    }
    return sum;
}
bool SameWeights(const rig::Rig &a, const rig::Rig &b) {
    return a.mesh.vertices.size() == b.mesh.vertices.size() &&
           std::equal(a.bindings.begin(), a.bindings.end(), b.bindings.begin(), b.bindings.end(), [](const rig::Binding &x, const rig::Binding &y) { return x.bone == y.bone && x.weight == y.weight; });
}
bool WholeWeights(const rig::Rig &r) {
    return std::all_of(r.bindings.begin(), r.bindings.end(), [&](const rig::Binding &b) {
        int sum = 0;
        for (int i = 0; i < rig::kWeights; ++i) {
            if (b.bone[i] >= r.bones.size() || (i && b.weight[i] > b.weight[i - 1])) return false;
            sum += b.weight[i];
        }
        return sum == rig::kWholeWeight;
    });
}

}  // namespace

TEST(RigEditALineBecomesAChainAndTheRestStays) {
    Try t;
    CHECK(t(Lock(false, LR"(,"sway":{"strength":6,"period":15,"swings":3})")));
    const edit::Skeleton s = t.Now();
    CHECK(s.chains.size() == 2 && s.chains[0].id == edit::kRest && s.chains[1].id == L"bone-1" && s.chains[1].on == edit::kRest);
    CHECK(t.made.drawn == std::vector<std::wstring>{L"bone-1"} && t.made.sways.size() == 1 && t.made.sways[0].first == L"bone-1-1" && t.made.sways[0].second.size() == 3);
    // Its parts follow from its length; its ends are where the line's were.
    CHECK(s.chains[1].bones() >= 3 && s.chains[1].bones() <= 8);
    CHECK(std::hypot(s.chains[1].joints.front().x - 58. / kWidth, s.chains[1].joints.front().y - 60. / kHeight) < 0.01);
    CHECK(std::hypot(s.chains[1].joints.back().x - 58. / kWidth, s.chains[1].joints.back().y - 320. / kHeight) < 0.01);
    // The rest is upright through the middle, and holds face, body and the lock nobody has drawn.
    for (const edit::Point &p : s.chains[0].joints) CHECK(std::abs(p.x - s.chains[0].joints[0].x) < 0.1 && Inside(p.x * kWidth, p.y * kHeight) && std::abs(p.x - 0.5) < 0.17);
    const rig::Rig &r = *t.from.rig;
    CHECK(Share(r, L"bone-1", 58, 250) > 0.95 && Share(r, edit::kRest, 150, 80) > 0.95 && Share(r, edit::kRest, 150, 300) > 0.95);
    // So many parts as the person says, and a second one beside the first.
    CHECK(t(Lock(true, LR"(,"parts":5)")) && t.Chain(L"bone-2").bones() == 5 && Share(*t.from.rig, L"bone-2", 242, 250) > 0.95);
    // Begun at the last joint of one it goes on with it, begun at another joint it hangs from it.
    const int had = t.Chain(L"bone-1").bones();
    CHECK(t(LR"({"do":"draw","points":)" + Line(58, 320, 100, 350) + Format(LR"(,"parts":2,"from":{"chain":"bone-1","at":%d}})", had)));
    CHECK(t.Chain(L"bone-1").bones() == had + 2 && t.Now().chains.size() == 3);
    CHECK(t(LR"({"do":"draw","points":)" + Line(242, 160, 280, 200) + LR"(,"parts":1,"from":{"chain":"bone-2","at":2}})"));
    CHECK(t.Now().chains.size() == 4 && t.Chain(t.made.drawn.at(0)).on == L"bone-2");
    // Beside the figure, or off the picture, a chain would bend nothing: refused, and the bones stay as they were.
    const std::wstring before = t.Ids();
    CHECK(!t(LR"({"do":"draw","points":)" + Line(10, 100, 20, 380) + L"}") && t.made.why == i18n::Tr("project.refused.bones_outside") && t.Ids() == before);
    CHECK(!t(LR"({"do":"draw","points":[[-0.6,-0.5],[-0.45,-0.4],[-0.3,-0.2]]})") && t.made.why == i18n::Tr("project.refused.bones_outside") && t.Ids() == before);
    // Not a line, and nothing that is there.
    CHECK(!t(LR"({"do":"draw","points":[[0.2,0.2]]})") && !t.made.why.empty() && !t.made.rig);
    CHECK(!t(LR"({"do":"joint","chain":"bone-9","at":0,"to":[0.2,0.2]})") && !t(LR"({"do":"nothing","chain":"bone-1"})"));
}

// Hair that lies on a coat and a face, all in one piece: what has the hair's colours goes with the line along it, and
// the rest is held, however near. As soon as the person has bones of their own for it, those decide.
TEST(RigEditHoldsWhatIsNotTheStrand) {
    const auto dressed = [](int coat) {
        auto p = std::make_shared<sd::Pixels>(*Figure());
        for (int y = 0; y < kHeight; ++y)
            for (int x = 0; x < kWidth; ++x) {
                uint8_t *to = &p->bytes[((size_t)y * kWidth + x) * 4];
                const bool hair = x >= 130 && x < 160 && y >= 40 && y < 300, in = x >= 60 && x < 240 && y >= 20 && y < 390;
                to[0] = hair ? 60 : 200, to[1] = hair ? 70 : 190, to[2] = hair ? 90 : (uint8_t)coat, to[3] = in ? 255 : 0;
            }
        return p;
    };
    Try t;
    t.from.picture = dressed(210);
    const auto painted = [&] { return !edit::PaintedOf(*t.from.rig, t.from.picture.get(), nullptr).more.empty(); };
    CHECK(t(LR"({"do":"draw","points":)" + Line(145, 60, 145, 290) + L"}") && t.from.rig->how == 4 && WholeWeights(*t.from.rig));
    CHECK(Share(*t.from.rig, L"bone-1", 145, 280) > 0.95 && Share(*t.from.rig, L"bone-1", 145, 200) > 0.9);
    for (const double y : {60., 100., 150.})
        for (const double x : {65., 70., 220., 235.}) CHECK(Share(*t.from.rig, edit::kRest, x, y) > 0.999);
    // Beside the tip, which goes far, it takes some way until all rests: what changes there at once would be creased.
    double last = Share(*t.from.rig, L"bone-1", 145, 280);
    for (double x = 155; x < 240; x += 10) {
        const double now = Share(*t.from.rig, L"bone-1", x, 280);
        CHECK(now < last + 0.01 && now > last - 0.25);
        last = now;
    }
    CHECK(last < 0.05);
    CHECK(!painted());
    // A part on its own does as what is nearest to it: an end of the hair goes, a piece of the coat rests.
    {
        auto p = std::make_shared<sd::Pixels>(*dressed(210));
        const auto piece = [&](int left, int top) {
            for (int y = top; y < top + 20; ++y)
                for (int x = left; x < left + 14; ++x) p->bytes[((size_t)y * kWidth + x) * 4 + 3] = 255;
        };
        for (int y = 300; y < kHeight; ++y)
            for (int x = 0; x < kWidth; ++x) p->bytes[((size_t)y * kWidth + x) * 4 + 3] = 0;
        piece(138, 320), piece(270, 80);
        Try loose;
        loose.from.picture = p;
        CHECK(loose(LR"({"do":"draw","points":)" + Line(145, 60, 145, 290) + L"}"));
        CHECK(Share(*loose.from.rig, L"bone-1", 145, 330) > 0.9 && Share(*loose.from.rig, edit::kRest, 277, 90) > 0.999);
    }

    // A lighter part of the hair that only the hair joins to the figure goes with it: still, it would bend what is round it.
    {
        auto p = std::make_shared<sd::Pixels>(*dressed(210));
        for (int y = 0; y < kHeight; ++y)
            for (int x = 0; x < kWidth; ++x) {
                uint8_t *to = &p->bytes[((size_t)y * kWidth + x) * 4];
                const bool hair = x >= 10 && x < 150 && y >= 40 && y < 330, light = hair && x < 38 && y >= 200 && y < 290, in = hair || (x >= 150 && x < 290 && y >= 20 && y < 390);
                to[0] = light ? 170 : hair ? 60 : 200, to[1] = light ? 120 : hair ? 70 : 190, to[2] = light ? 230 : hair ? 90 : 210, to[3] = in ? 255 : 0;
            }
        Try light;
        light.from.picture = p;
        const bool drawn = light(LR"({"do":"draw","points":)" + Line(125, 60, 125, 320) + L"}");
        CHECK(drawn);
        if (!drawn) return;
        std::printf("  the light part goes %.3f, the hair above it %.3f\n", Share(*light.from.rig, L"bone-1", 20, 245), Share(*light.from.rig, L"bone-1", 20, 170));
        CHECK(Share(*light.from.rig, L"bone-1", 20, 245) > 0.95 && Share(*light.from.rig, edit::kRest, 280, 100) > 0.999);
    }

    // What is painted stays through an edit to a joint, and nothing else counts as painted.
    CHECK(t(LR"({"do":"weigh","kind":"raise","chain":"bone-1","points":[[0.75,0.5],[0.75,0.52]],"radius":0.05,"strength":1})") && painted());
    const double there = Share(*t.from.rig, L"bone-1", 225, 204);
    CHECK(there > 0.9 && t(LR"({"do":"joint","chain":"bone-1","at":2,"to":[0.49,0.45]})") && std::abs(Share(*t.from.rig, L"bone-1", 225, 204) - there) < 0.1);
    CHECK(Share(*t.from.rig, edit::kRest, 70, 204) > 0.999 && Share(*t.from.rig, edit::kRest, 235, 100) > 0.999);
    // With another picture too, when the one it was made for is known.
    t.from.rigPicture = t.from.picture;
    t.from.picture = dressed(120);
    CHECK(t(LR"({"do":"joint","chain":"bone-1","at":2,"to":[0.48,0.45]})") && std::abs(Share(*t.from.rig, L"bone-1", 225, 204) - there) < 0.1);
    CHECK(Share(*t.from.rig, edit::kRest, 70, 204) > 0.999);
    t.from.rigPicture = nullptr;
    CHECK(t(LR"({"do":"unpaint"})") && !painted() && t.from.rig->how == 4);

    // A bone of their own that only bends at its joints, or the rest changed by hand: the bones alone.
    const auto alone = [&] {
        std::vector<rig::Bone> bones;
        const double w = t.from.rig->mesh.width, h = t.from.rig->mesh.height;
        for (const rig::BoundBone &b : t.from.rig->bones) bones.push_back({b.id, b.parent, b.headX / w, b.headY / h, b.tailX / w, b.tailY / h, b.stiff});
        rig::Rig plain;
        return t.from.rig->how == 0 && rig::Bind(t.from.rig->mesh, bones, &plain, nullptr) && SameWeights(plain, *t.from.rig) && !painted();
    };
    Try other = t;
    CHECK(t(LR"({"do":"draw","stiff":true,"points":)" + Line(200, 350, 200, 200) + L"}") && alone());
    t = other;
    CHECK(t(LR"({"do":"joint","chain":"rest","at":0,"to":[0.5,0.9]})") && !t.Chain(edit::kTorso).joints.empty() && alone());
}

// Hair painted in two large parts of different colours, a lit one above and a shaded one below, as strands that run the
// same way, and a line drawn through the shaded part only: the lit part goes with it as hair of one colour would, and the
// body beside it, drawn without strands, rests. A rig whose weights were made the way before (how 1) is made again as it
// was, so nothing in it counts as painted.
TEST(RigEditTakesInHairOfAnotherColourItsStrandsRunInto) {
    constexpr int w = 800, h = 600;
    const auto picture = [&](bool twoColours) {
        auto p = std::make_shared<sd::Pixels>();
        p->format = sd::Format::Color;
        p->width = w, p->height = h;
        p->bytes.resize((size_t)w * h * 4);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const bool body = x >= 40 && x < 280 && y >= 40 && y < 580;
                const bool hair = (x >= 300 && x < 760 && y >= 120 && y < 520) || (x >= 270 && x < 300 && y >= 360 && y < 440);
                const bool dark = y % 5 < 2, lit = twoColours && y < 300;
                uint8_t rgb[3]{225, 190, 170};
                if (hair && lit) rgb[0] = dark ? 235 : 250, rgb[1] = dark ? 175 : 205, rgb[2] = dark ? 195 : 215;
                else if (hair) rgb[0] = dark ? 60 : 85, rgb[1] = dark ? 60 : 85, rgb[2] = dark ? 120 : 150;
                uint8_t *to = &p->bytes[((size_t)y * w + x) * 4];
                to[0] = rgb[2], to[1] = rgb[1], to[2] = rgb[0], to[3] = body || hair ? 255 : 0;
            }
        return p;
    };
    std::wstring points = L"[";
    for (int x = 300; x <= 740; x += 20) points += Format(L"%s[%.5f,%.5f]", x > 300 ? L"," : L"", (double)x / w, (395 + (x - 300) * 0.07) / h);
    const std::wstring line = LR"({"do":"draw","points":)" + points + L"]}";
    Try two, one;
    two.from.picture = picture(true);
    one.from.picture = picture(false);
    CHECK(two(line) && one(line));
    if (!two.from.rig || !one.from.rig) return;
    const rig::Rig &r = *two.from.rig;
    CHECK(r.how == 4 && WholeWeights(r));
    const auto share = [&](const rig::Rig &of, const std::wstring &chain, double x, double y) { return Share(of, chain, x, y, w, h); };
    std::printf("  the lit part goes %.3f, %.3f; were it of one colour %.3f\n", share(r, L"bone-1", 650, 200), share(r, L"bone-1", 500, 160), share(*one.from.rig, L"bone-1", 650, 200));
    for (const auto &[x, y] : {std::pair{650., 200.}, {500., 160.}, {720., 140.}})
        CHECK(share(r, L"bone-1", x, y) > 0.9 && std::abs(share(r, L"bone-1", x, y) - share(*one.from.rig, L"bone-1", x, y)) < 0.05);
    for (const auto &[x, y] : {std::pair{100., 100.}, {160., 300.}, {250., 500.}}) CHECK(share(r, edit::kRest, x, y) > 0.999);
    // The same bones made the way before: the lit part rests, and nothing counts as painted.
    std::vector<rig::Bone> bones;
    for (const rig::BoundBone &b : r.bones)
        bones.push_back({b.id, b.parent, (double)b.headX / r.mesh.width, (double)b.headY / r.mesh.height, (double)b.tailX / r.mesh.width, (double)b.tailY / r.mesh.height, b.stiff});
    rig::Rig before;
    CHECK(edit::Bound(r.mesh, bones, two.from.picture.get(), nullptr, 1, &before, nullptr) && before.how == 1);
    std::printf("  made the way before, the lit part goes %.3f\n", share(before, L"bone-1", 650, 200));
    CHECK(share(before, L"bone-1", 650, 200) < 0.5);
    const std::vector<uint8_t> bytes = rig::Write(before);
    rig::Rig read;
    CHECK(rig::Read(bytes.data(), bytes.size(), &read, nullptr) && read.how == 1 && edit::PaintedOf(read, two.from.picture.get(), nullptr).more.empty());
    CHECK(edit::PaintedOf(r, two.from.picture.get(), nullptr).more.empty());
}

// The most the turn of a triangle differs from that of one beside it, in degrees over the distance between their middles in
// units, of those whose middles lie inside `box` (units), with every soft chain swaying in the Editor's strongest wind, each a
// little after the one before it.
static double Crease(const rig::Rig &r, double left, double top, double right, double bottom) {
    const edit::Skeleton s = edit::Of(r);
    const size_t nt = r.mesh.triangles.size() / 3, nv = r.mesh.vertices.size();
    std::map<std::pair<int, int>, int> edges;
    std::vector<std::pair<int, int>> beside;
    std::vector<rig::Place> rest(nv), now(nv);
    for (size_t v = 0; v < nv; ++v) rest[v] = rig::RestPlace(r.mesh, r.mesh.vertices[v]);
    const auto middle = [&](size_t t, int axis) {
        double sum = 0;
        for (int k = 0; k < 3; ++k) sum += axis ? rest[r.mesh.triangles[t * 3 + k]].y * r.mesh.height : rest[r.mesh.triangles[t * 3 + k]].x * r.mesh.width;
        return sum / 3;
    };
    for (size_t t = 0; t < nt; ++t)
        for (int e = 0; e < 3; ++e) {
            int a = r.mesh.triangles[t * 3 + e], b = r.mesh.triangles[t * 3 + (e + 1) % 3];
            if (a > b) std::swap(a, b);
            if (const auto at = edges.find({a, b}); at != edges.end()) beside.emplace_back(at->second, (int)t);
            else edges[{a, b}] = (int)t;
        }
    double most = 0;
    std::vector<double> turn(nt);
    for (int m = 0; m < 24; ++m) {
        std::vector<rig::BonePose> pose(r.bones.size());
        int count = 0;
        for (const edit::Chain &c : s.chains) {
            if (c.stiff) continue;
            rig::Sway sway;
            sway.strength = 22, sway.period = 8.4, sway.swings = 3, sway.lag = 0.35, sway.irregularity = 0.35;
            sway.phase = std::fmod(count * 0.13, 1), sway.seed = count++;
            for (size_t b = 0; b < r.bones.size(); ++b)
                if (r.bones[b].id == c.was.front()) rig::AddSway(r.bones, (int)b, sway, sway.period * m / 24, &pose);
        }
        rig::Deform(r, rig::Solve(r, pose), now.data());
        for (size_t t = 0; t < nt; ++t) {
            const int a = r.mesh.triangles[t * 3], b = r.mesh.triangles[t * 3 + 1];
            const double was = std::atan2((rest[b].y - rest[a].y) * r.mesh.height, (rest[b].x - rest[a].x) * r.mesh.width);
            turn[t] = std::atan2((now[b].y - now[a].y) * r.mesh.height, (now[b].x - now[a].x) * r.mesh.width) - was;
        }
        for (const auto &[x, y] : beside) {
            const double mx = middle(x, 0), my = middle(x, 1);
            if (mx < left || mx > right || my < top || my > bottom) continue;
            const double off = std::max(1.0, std::hypot(mx - middle(y, 0), my - middle(y, 1)));
            most = std::max(most, std::abs(std::remainder(turn[x] - turn[y], 2 * 3.14159265358979)) * 180 / 3.14159265358979 / off);
        }
    }
    return most;
}

// Two lines drawn close together through one wide lock of hair, swaying a little apart from each other: the hair between
// them follows both and bends evenly, where each going its own way up to the middle would shear it there. Made the way
// before (how 2) the same bones crease it; that rig is made again as it was, and neither counts as painted.
TEST(RigEditTwoLinesThroughOneLockSwayAsOne) {
    constexpr int w = 800, h = 600;
    auto p = std::make_shared<sd::Pixels>();
    p->format = sd::Format::Color;
    p->width = w, p->height = h;
    p->bytes.resize((size_t)w * h * 4);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const bool body = x >= 40 && x < 280 && y >= 40 && y < 580, hair = x >= 260 && x < 770 && y >= 150 && y < 450;
            const bool dark = y % 5 < 2;
            uint8_t *to = &p->bytes[((size_t)y * w + x) * 4];
            to[0] = hair ? (dark ? 120 : 150) : 170, to[1] = hair ? (dark ? 60 : 85) : 190, to[2] = hair ? (dark ? 60 : 85) : 225, to[3] = body || hair ? 255 : 0;
        }
    const auto line = [&](double y) {
        std::wstring s = L"[";
        for (int x = 290; x <= 740; x += 30) s += Format(L"%s[%.5f,%.5f]", x > 290 ? L"," : L"", (double)x / w, y / h);
        return LR"({"do":"draw","points":)" + s + L"]}";
    };
    Try t;
    t.from.picture = p;
    CHECK(t(line(270)) && t(line(330)));
    if (!t.from.rig) return;
    const rig::Rig &r = *t.from.rig;
    CHECK(r.how == 4 && WholeWeights(r));
    std::vector<rig::Bone> bones;
    for (const rig::BoundBone &b : r.bones)
        bones.push_back({b.id, b.parent, (double)b.headX / r.mesh.width, (double)b.headY / r.mesh.height, (double)b.tailX / r.mesh.width, (double)b.tailY / r.mesh.height, b.stiff});
    rig::Rig before;
    CHECK(edit::Bound(r.mesh, bones, p.get(), nullptr, 2, &before, nullptr) && before.how == 2);
    // Between the lines and round them, out to the tips.
    const double k = (double)r.mesh.width / w, now = Crease(r, 450 * k, 200 * k, 760 * k, 400 * k), was = Crease(before, 450 * k, 200 * k, 760 * k, 400 * k);
    std::printf("  the most the hair turns from one triangle to the next: %.4f, made the way before %.4f (degrees a unit)\n", now, was);
    CHECK(now < 0.6 * was);
    // On each line it still goes with its own, and the body rests.
    const auto share = [&](const wchar_t *chain, double x, double y) { return Share(r, chain, x, y, w, h); };
    CHECK(share(L"bone-1", 400, 270) > 0.6 && share(L"bone-2", 400, 330) > 0.6 && share(edit::kRest, 150, 300) > 0.999);
    CHECK(edit::PaintedOf(r, p.get(), nullptr).more.empty());
    const std::vector<uint8_t> bytes = rig::Write(before);
    rig::Rig read;
    CHECK(rig::Read(bytes.data(), bytes.size(), &read, nullptr) && read.how == 2 && edit::PaintedOf(read, p.get(), nullptr).more.empty());
}

// One line through a wide lock of hair of two colours beside a body: where the hair passes into what rests, the share
// of rest sets in gradually, and the bone of the hair that has to give its place to it gives way before it, so in the
// strongest wind the hair no longer folds along the edge of that passage. Made the way before (how 3) the same bones fold
// it there. Nothing rests less than it did that way: the body stays as still, and the hair on the line goes all the way.
TEST(RigEditHairPassesIntoTheBodyWithoutAFold) {
    constexpr int w = 800, h = 600;
    auto p = std::make_shared<sd::Pixels>();
    p->format = sd::Format::Color;
    p->width = w, p->height = h;
    p->bytes.resize((size_t)w * h * 4);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            // Hair of two colours, painted as strands, beside a body: a lighter part above and the one the line is in below.
            const bool body = x >= 40 && x < 280 && y >= 40 && y < 580;
            const bool hair = (x >= 300 && x < 760 && y >= 120 && y < 520) || (x >= 270 && x < 300 && y >= 360 && y < 440);
            const bool stripe = y % 5 < 2, lit = y < 300;
            uint8_t *to = &p->bytes[((size_t)y * w + x) * 4];
            const std::array<uint8_t, 3> colour = !hair ? std::array<uint8_t, 3>{170, 190, 225}
                                                  : lit ? (stripe ? std::array<uint8_t, 3>{195, 175, 235} : std::array<uint8_t, 3>{215, 205, 250})
                                                        : (stripe ? std::array<uint8_t, 3>{120, 60, 60} : std::array<uint8_t, 3>{150, 85, 85});
            to[0] = colour[0], to[1] = colour[1], to[2] = colour[2], to[3] = body || hair ? 255 : 0;
        }
    std::wstring line = L"[";
    for (int x = 300; x <= 740; x += 20) line += Format(L"%s[%.5f,%.5f]", x > 300 ? L"," : L"", (double)x / w, (395 + (x - 300) * 0.07) / h);
    Try t;
    t.from.picture = p;
    CHECK(t(LR"({"do":"draw","points":)" + line + L"]}"));
    if (!t.from.rig) return;
    const rig::Rig &r = *t.from.rig;
    CHECK(r.how == 4 && WholeWeights(r));
    std::vector<rig::Bone> bones;
    for (const rig::BoundBone &b : r.bones)
        bones.push_back({b.id, b.parent, (double)b.headX / r.mesh.width, (double)b.headY / r.mesh.height, (double)b.tailX / r.mesh.width, (double)b.tailY / r.mesh.height, b.stiff});
    rig::Rig before;
    CHECK(edit::Bound(r.mesh, bones, p.get(), nullptr, 3, &before, nullptr) && before.how == 3);
    // Over the passage from the body into the hair.
    const double k = (double)r.mesh.width / w, now = Crease(r, 0, 0, 800 * k, 600 * k), was = Crease(before, 0, 0, 800 * k, 600 * k);
    std::printf("  the most the hair turns from one triangle to the next: %.4f, made the way before %.4f (degrees a unit)\n", now, was);
    CHECK(now < 0.8 * was);
    const std::vector<double> rests = edit::TotalsOf(r, edit::kRest), resting = edit::TotalsOf(before, edit::kRest);
    size_t less = 0;
    for (size_t v = 0; v < rests.size(); ++v) less += rests[v] < resting[v] - 0.005;
    CHECK(less == 0);
    const auto share = [&](const rig::Rig &of, const wchar_t *chain, double x, double y) { return Share(of, chain, x, y, w, h); };
    for (const auto &[x, y] : {std::pair{150., 300.}, {100., 100.}, {250., 500.}}) CHECK(share(r, edit::kRest, x, y) > 0.999);
    CHECK(share(r, L"bone-1", 700, 423) > 0.999 && share(r, L"bone-1", 650, 300) > 0.999);
    CHECK(edit::PaintedOf(r, p.get(), nullptr).more.empty());
    const std::vector<uint8_t> bytes = rig::Write(before);
    rig::Rig read;
    CHECK(rig::Read(bytes.data(), bytes.size(), &read, nullptr) && read.how == 3 && edit::PaintedOf(read, p.get(), nullptr).more.empty());
}

TEST(RigEditChangesOfAChain) {
    Try t;
    CHECK(t(Lock(false, LR"(,"parts":4)")) && t(Lock(true, LR"(,"parts":4)")));
    CHECK(t.Ids().find(L"bone-1:4 bone-2:4") != std::wstring::npos);
    const auto kept = [&](const wchar_t *was, const wchar_t *is) {
        return std::count(t.made.bones.begin(), t.made.bones.end(), std::make_pair(std::wstring(was), std::wstring(is))) == 1;
    };
    // A joint moved: only that one, and what each bone was.
    const edit::Chain before = t.Chain(L"bone-1");
    CHECK(t(LR"({"do":"joint","chain":"bone-1","at":2,"to":[0.22,0.5]})"));
    const edit::Chain after = t.Chain(L"bone-1");
    CHECK(std::abs(after.joints[2].x - 0.22) < 1e-3 && std::abs(after.joints[1].x - before.joints[1].x) < 1e-3 && std::abs(after.joints[3].y - before.joints[3].y) < 1e-3);
    CHECK(kept(L"bone-1-1", L"bone-1-1") && kept(L"bone-1-4", L"bone-1-4"));
    // One more, one less: what moves the chain is its first bone's and stays so.
    CHECK(t(LR"({"do":"split","chain":"bone-1","at":1})") && t.Chain(L"bone-1").bones() == 5 && kept(L"bone-1-2", L"bone-1-2") && kept(L"bone-1-3", L"bone-1-4"));
    CHECK(t(LR"({"do":"join","chain":"bone-1","at":2})") && t.Chain(L"bone-1").bones() == 4 && kept(L"bone-1-4", L"bone-1-3"));
    CHECK(t(LR"({"do":"join","chain":"bone-1","at":0})") && t.Chain(L"bone-1").bones() == 3 && kept(L"bone-1-1", L"bone-1-1"));
    CHECK(t(LR"({"do":"parts","chain":"bone-1","parts":6})") && t.Chain(L"bone-1").bones() == 6 && !t(LR"({"do":"parts","chain":"bone-1","parts":13})"));
    CHECK(t(LR"({"do":"stiff","chain":"bone-1","on":true})") && t.Chain(L"bone-1").stiff && !t.Chain(L"bone-2").stiff);
    // Another parent, none, and no circle.
    CHECK(t(LR"({"do":"parent","chain":"bone-2","on":"bone-1","bone":1})") && t.Chain(L"bone-2").on == L"bone-1" && t.Chain(L"bone-2").bone == 1);
    CHECK(!t(LR"({"do":"parent","chain":"bone-1","on":"bone-2","bone":0})") && !t(LR"({"do":"parent","chain":"bone-1","on":"bone-1","bone":0})"));
    CHECK(t(LR"({"do":"parent","chain":"bone-2","on":""})") && t.Chain(L"bone-2").on.empty());
    CHECK(t(LR"({"do":"joint","chain":"bone-2","at":1,"to":[0.8,0.3]})") && t.Chain(L"bone-2").on.empty());
    // The rest, once changed, is the person's, and drawing more does not lay it anew.
    const std::wstring rest = edit::kRest;
    CHECK(t(LR"({"do":"joint","chain":"rest","at":0,"to":[0.45,0.1]})") && t.Chain(rest).joints.empty() && !t.Chain(edit::kTorso).joints.empty());
    CHECK(kept(L"rest-1", L"torso-1") && std::count(t.made.chains.begin(), t.made.chains.end(), std::make_pair(rest, std::wstring(edit::kTorso))) == 1);
    CHECK(t(LR"({"do":"draw","points":)" + Line(150, 120, 150, 30) + L"}") && std::abs(t.Chain(edit::kTorso).joints[0].x - 0.45) < 1e-3);
    // What hung from one that is removed hangs from what that hung from; without any there is no rig.
    CHECK(t(LR"({"do":"parent","chain":"bone-2","on":"bone-1","bone":1})") && t(LR"({"do":"remove","chains":["bone-1"]})") && t.Chain(L"bone-2").on == edit::kTorso);
    CHECK(!kept(L"bone-1-1", L"bone-1-1") && t(LR"({"do":"remove","chains":["bone-2","bone-3","torso"]})") && !t.made.rig && t.made.bones.empty());
}

// Bones placed one at a time, taken out one at a time, and hung from others; each keeps what moves it.
TEST(RigEditBonesOneAtATime) {
    Try t;
    const auto kept = [&](const wchar_t *was, const wchar_t *is) {
        return std::count(t.made.bones.begin(), t.made.bones.end(), std::make_pair(std::wstring(was), std::wstring(is))) == 1;
    };
    const auto place = [](double x0, double y0, double x1, double y1, const std::wstring &more) {
        return Format(LR"({"do":"draw","single":true,"stiff":true,"points":[[%.5f,%.5f],[%.5f,%.5f]])", x0 / kWidth, y0 / kHeight, x1 / kWidth, y1 / kHeight) + more + L"}";
    };
    // The first one alone, with no other chain laid; the next from its end, which is not the same chain going on.
    CHECK(t(place(150, 380, 150, 250, L"")) && t.Ids() == L"bone-1:1" && t.Chain(L"bone-1").on.empty() && t.made.drawn == std::vector<std::wstring>{L"bone-1"});
    CHECK(t(place(150, 250, 150, 130, LR"(,"from":{"chain":"bone-1","at":1})")) && t.Ids() == L"bone-1:1 bone-2:1" && t.Chain(L"bone-2").on == L"bone-1");
    CHECK(std::hypot(t.Chain(L"bone-2").joints[0].x - t.Chain(L"bone-1").joints[1].x, t.Chain(L"bone-2").joints[0].y - t.Chain(L"bone-1").joints[1].y) < 1e-9);
    // Not from a joint: from the bone said, or else the nearest.
    CHECK(t(place(150, 100, 150, 40, LR"(,"on":"bone-1","bone":0)")) && t.Chain(L"bone-3").on == L"bone-1");
    CHECK(t(place(58, 60, 58, 200, L"")) && t.Chain(L"bone-4").on == L"bone-3");
    CHECK(!t(place(150, 100, 150, 101, L"")) && t.made.why == i18n::Tr("project.refused.bone_short"));
    // A turn of one takes along what hangs from it, and the page is told how each lies.
    {
        const rig::Rig &r = *t.from.rig;
        std::vector<rig::BonePose> pose(r.bones.size());
        pose[0].rotation = 90, pose[0].scaleX = 2;
        json::Value frames;
        CHECK(json::Parse(edit::FramesOf(r, pose), &frames) && frames[L"bone-2"].size() == 6);
        // The bone points up: along it is up, and a quarter turn clockwise takes that to the right, twice as long.
        const json::Value &f = frames[L"bone-2"];
        CHECK(std::abs(f[(size_t)1].Num() + 2) < 1e-3 && std::abs(f[(size_t)3].Num()) < 1e-3 && std::abs(f[(size_t)2].Num() - 1) < 1e-3 && std::abs(f[(size_t)0].Num()) < 1e-3);
        // Its head went with the end of the one it hangs from; its own move takes it on from there, turned and stretched as that one is.
        const double hx = f[(size_t)4].Num(), hy = f[(size_t)5].Num();
        CHECK(std::abs(hy - t.Chain(L"bone-1").joints[0].y) < 1e-3 && hx > t.Chain(L"bone-1").joints[0].x + 0.1);
        pose[1].y = 0.1;
        CHECK(json::Parse(edit::FramesOf(r, pose), &frames) && std::abs(frames[L"bone-2"][(size_t)4].Num() - hx + 0.2 * r.mesh.height / r.mesh.width) < 1e-3);
        CHECK(json::Parse(edit::FramesOf(r, {}), &frames) && std::abs(frames[L"bone-4"][(size_t)0].Num() - 1) < 1e-6 && std::abs(frames[L"bone-4"][(size_t)1].Num()) < 1e-6);
    }
    // No circles, however far round.
    CHECK(!t(LR"({"do":"parent","chain":"bone-1","on":"bone-4","bone":0})") && t.made.why == i18n::Tr("project.refused.bone_loop"));
    CHECK(t(LR"({"do":"parent","chain":"bone-3","on":"bone-2","bone":0})") && t.Chain(L"bone-3").on == L"bone-2");
    // One out: what hung from it hangs from its parent.
    CHECK(t(LR"({"do":"drop","chain":"bone-2","at":0})") && t.Ids() == L"bone-1:1 bone-3:1 bone-4:1" && t.Chain(L"bone-3").on == L"bone-1" && kept(L"bone-3-1", L"bone-3-1"));

    // In a chain: out of its middle, its end and its beginning.
    Try c;
    const auto kept2 = [&](const wchar_t *was, const wchar_t *is) {
        return std::count(c.made.bones.begin(), c.made.bones.end(), std::make_pair(std::wstring(was), std::wstring(is))) == 1;
    };
    CHECK(c(Lock(false, LR"(,"parts":5)")));
    CHECK(c(place(58, 200, 80, 200, LR"(,"on":"bone-1","bone":2)")) && c.Chain(L"bone-2").bone == 2);
    const edit::Chain five = c.Chain(L"bone-1");
    const auto close = [](edit::Point a, edit::Point b) { return std::hypot(a.x - b.x, a.y - b.y) < 2e-3; };
    CHECK(c(LR"({"do":"drop","chain":"bone-1","at":2})"));
    {
        const edit::Chain is = c.Chain(L"bone-1");
        CHECK(is.bones() == 4 && close(is.joints[1], five.joints[1]) && close(is.joints[2], five.joints[3]) && close(is.joints[4], five.joints[5]));
        CHECK(kept2(L"bone-1-2", L"bone-1-2") && kept2(L"bone-1-4", L"bone-1-3") && kept2(L"bone-1-5", L"bone-1-4") && c.Chain(L"bone-2").bone == 1);
    }
    CHECK(c(LR"({"do":"drop","chain":"bone-1","at":3})") && c.Chain(L"bone-1").bones() == 3 && close(c.Chain(L"bone-1").joints[3], five.joints[4]) && c.made.swayed.empty());
    CHECK(c(LR"({"do":"drop","chain":"bone-1","at":0})") && c.Chain(L"bone-1").bones() == 2 && close(c.Chain(L"bone-1").joints[0], five.joints[1]) && kept2(L"bone-1-2", L"bone-1-1"));
    CHECK(c.made.swayed == (std::vector<std::pair<std::wstring, std::wstring>>{{L"bone-1-1", L"bone-1-1"}}) && c.Chain(L"bone-2").bone == 0 && c.Chain(L"bone-2").on == L"bone-1");
    CHECK(std::count(c.made.chains.begin(), c.made.chains.end(), std::make_pair(std::wstring(L"bone-1"), std::wstring(L"bone-1"))) == 1);
    CHECK(!c(LR"({"do":"drop","chain":"bone-1","at":2})") && !c(LR"({"do":"drop","chain":"bone-1"})"));

    // A bone in a chain hung from elsewhere takes the rest of its chain along, and what hangs from that.
    Try p;
    const auto kept3 = [&](const wchar_t *was, const wchar_t *is) {
        return std::count(p.made.bones.begin(), p.made.bones.end(), std::make_pair(std::wstring(was), std::wstring(is))) == 1;
    };
    CHECK(p(Lock(false, LR"(,"parts":4)")) && p(Lock(true, LR"(,"parts":4)")) && p(LR"({"do":"parent","chain":"bone-2","on":"bone-1","bone":3})"));
    CHECK(!p(LR"({"do":"parent","chain":"bone-1","at":2,"on":"bone-2","bone":0})") && p.made.why == i18n::Tr("project.refused.bone_loop"));
    CHECK(!p(LR"({"do":"parent","chain":"bone-1","at":2,"on":"bone-1","bone":2})") && !p(LR"({"do":"parent","chain":"bone-1","at":4,"on":"","bone":0})"));
    CHECK(p(LR"({"do":"parent","chain":"bone-1","at":2,"on":"bone-1","bone":1})") && p.Ids().find(L"bone-1:4") != std::wstring::npos);
    const edit::Chain whole = p.Chain(L"bone-1");
    CHECK(p(LR"({"do":"parent","chain":"bone-1","at":2,"on":"bone-1","bone":0})"));
    CHECK(p.Chain(L"bone-1").bones() == 2 && p.Chain(L"bone-3").bones() == 2 && p.Chain(L"bone-3").on == L"bone-1" && p.Chain(L"bone-3").bone == 0);
    CHECK(close(p.Chain(L"bone-3").joints[0], whole.joints[2]) && kept3(L"bone-1-2", L"bone-1-2") && kept3(L"bone-1-3", L"bone-3-1") && kept3(L"bone-1-4", L"bone-3-2"));
    CHECK(p.Chain(L"bone-2").on == L"bone-3" && p.Chain(L"bone-2").bone == 1 && WholeWeights(*p.from.rig));
    // The rest of the figure, hung from one of its own bones: it is the person's from then on.
    const int rest = p.Chain(edit::kRest).bones();
    CHECK(rest >= 2 && p(Format(LR"({"do":"parent","chain":"rest","at":%d,"on":"","bone":0})", rest - 1)) && p.Chain(edit::kRest).joints.empty() && p.Chain(edit::kTorso).bones() == rest - 1);
    if (rest > 2) CHECK(p(Format(LR"({"do":"parent","chain":"torso","at":%d,"on":"torso","bone":0})", rest - 2)));
}

TEST(RigEditSaysHowFarAMeshReaches) {
    const auto margin = [](const std::string &effects) {
        sg::Document d;
        CHECK(sg::Parse("<scene format=\"2\" name=\"t\" width=\"300\" height=\"400\"><assets><image id=\"a\" file=\"a.png\"/></assets><layer id=\"l\" source=\"a\">" + effects + "</layer></scene>", sg::Mode::Package, &d, nullptr));
        return edit::MarginOf(d, d.nodes[0]);
    };
    const double some = margin("<effect id=\"b\" type=\"bend\" strength=\"0.3\"/>"), more = margin("<effect id=\"b\" type=\"bend\" strength=\"0.8\"/>");
    CHECK(margin("") == 0 && some > 0.03 && more > some && margin("<effect id=\"b\" type=\"bend\" strength=\"0.31\"/>") == some);
    CHECK(margin("<effect id=\"b\" type=\"bend\" strength=\"0.8\" hidden=\"true\"/>") == 0 && margin("<effect id=\"g\" type=\"glow\"/><effect id=\"b\" type=\"bend\" strength=\"0.8\"/>") == 0);
}

TEST(RigPaintIsFoundAgainAndCarriedOver) {
    Try t;
    CHECK(t(Lock(false, LR"(,"parts":4)")) && t(Lock(true, LR"(,"parts":4)")));
    // Nobody has painted: nothing is found, in a rig that was written and read too.
    CHECK(edit::PaintedOf(*t.from.rig, Figure().get(), nullptr).more.empty());
    const rig::Rig plain = *t.from.rig;
    const std::wstring stroke = LR"("points":[[0.5,0.2],[0.5,0.22],[0.5,0.24],[0.5,0.26]],"radius":0.1,"strength":0.6)";
    const auto weigh = [&](const wchar_t *kind, const wchar_t *chain, const std::wstring &more = L"") {
        return t(Format(LR"({"do":"weigh","kind":"%s","chain":"%s",)", kind, chain) + stroke + more + L"}") && WholeWeights(*t.from.rig);
    };
    // Raised where the brush went, and only there. The mesh is the one it was.
    CHECK(Share(plain, L"bone-1", 150, 92) < 0.05 && weigh(L"raise", L"bone-1"));
    CHECK(Share(*t.from.rig, L"bone-1", 150, 92) > 0.9 && Share(*t.from.rig, L"bone-1", 150, 300) < 0.05 && t.from.rig->mesh.vertices.size() == plain.mesh.vertices.size());
    CHECK(std::abs(Share(*t.from.rig, L"bone-2", 242, 250) - Share(plain, L"bone-2", 242, 250)) < 1e-3);
    // A chain that is locked keeps what it has, whoever is painted.
    CHECK(weigh(L"raise", L"bone-2", LR"(,"locked":["bone-1"])") && Share(*t.from.rig, L"bone-1", 150, 92) > 0.9);
    CHECK(weigh(L"lower", L"bone-1", LR"(,"locked":["bone-1"])") && Share(*t.from.rig, L"bone-1", 150, 92) > 0.9);
    // Through all that is done elsewhere it stays, also where there is another mesh and the chain has another number of bones.
    const auto there = [&] { return Share(*t.from.rig, L"bone-1", 150, 92); };
    CHECK(t(LR"({"do":"joint","chain":"bone-2","at":3,"to":[0.8,0.66]})") && WholeWeights(*t.from.rig) && there() > 0.85);
    CHECK(t(LR"({"do":"split","chain":"bone-1","at":2})") && there() > 0.85 && t(LR"({"do":"stiff","chain":"bone-2","on":true})") && there() > 0.8);
    // Over and over it neither grows nor fades.
    for (int i = 0; i < 12; ++i) CHECK(t(Format(LR"({"do":"joint","chain":"bone-2","at":3,"to":[0.8,%.3f]})", i % 2 ? 0.66 : 0.68)));
    CHECK(there() > 0.75 && Share(*t.from.rig, L"bone-1", 150, 300) < 0.05);
    // Lowered, the chain it hangs from has it; smoothed, a step is less of one.
    CHECK(weigh(L"lower", L"bone-1") && weigh(L"lower", L"bone-1") && there() < 0.2 && Share(*t.from.rig, edit::kRest, 150, 92) > 0.7);
    // With the chain goes what was painted for it, and by itself is as it would have been.
    CHECK(weigh(L"raise", L"bone-1") && t(LR"({"do":"unpaint"})") && edit::PaintedOf(*t.from.rig, Figure().get(), nullptr).more.empty() && there() < 0.05);
    CHECK(weigh(L"raise", L"bone-1") && t(LR"({"do":"remove","chains":["bone-1"]})") && WholeWeights(*t.from.rig));
    // What is no stroke changes nothing.
    const rig::Rig last = *t.from.rig;
    CHECK(t(LR"({"do":"weigh","kind":"raise","chain":"bone-9","points":[[0.5,0.2]]})") && SameWeights(last, *t.from.rig));
    CHECK(t(LR"({"do":"weigh","kind":"raise","chain":"bone-2","points":[]})") && SameWeights(last, *t.from.rig));
    CHECK(t(LR"({"do":"weigh","kind":"raise","chain":"bone-2","points":[[-5,9],[1e99,0]],"radius":1e9,"strength":1e9})") && WholeWeights(*t.from.rig));
}

TEST(RigPaintOfHalfStrengthStaysHalf) {
    Try t;
    CHECK(t(Lock(false, LR"(,"parts":4)")) && t(Lock(true, LR"(,"parts":4)")));
    // A place that rests has the resting chain's bones, and painted it has the other's too: more than are kept.
    const std::wstring text = LR"({"do":"weigh","kind":"raise","chain":"bone-1","points":[[0.5,0.3],[0.5,0.35],[0.5,0.4],[0.5,0.45],[0.5,0.5],[0.5,0.55],[0.5,0.6],[0.5,0.65],[0.5,0.7]],"radius":0.1,"strength":0.3})";
    json::Value stroke;
    CHECK(json::Parse(text, &stroke));
    const edit::Stroke said = edit::StrokeOf(stroke);
    const std::vector<double> shown = edit::TotalsOf(*t.from.rig, L"bone-1", &said);
    CHECK(t(text) && WholeWeights(*t.from.rig));
    // What was shown while it was drawn is what came of it.
    const std::vector<double> is = edit::TotalsOf(*t.from.rig, L"bone-1", nullptr);
    double most = 0;
    for (size_t v = 0; v < is.size() && v < shown.size(); ++v) most = std::max(most, std::abs(is[v] - shown[v]));
    CHECK(is.size() == shown.size() && most < 0.002);
    const auto there = [&] {
        double sum = 0;
        for (int y = 130; y <= 270; y += 10) sum += Share(*t.from.rig, L"bone-1", 150, y) / 15;
        return sum;
    };
    const double first = there();
    CHECK(first > 0.3 && first < 0.8);
    for (int i = 0; i < 12; ++i) CHECK(t(Format(LR"({"do":"joint","chain":"bone-2","at":3,"to":[0.8,%.3f]})", i % 2 ? 0.66 : 0.68)) && WholeWeights(*t.from.rig));
    printf("  shown and made at most %.4f apart; %.3f painted, %.3f after twelve edits\n", most, first, there());
    CHECK(std::abs(there() - first) < 0.03);
}

// What the page is told of a chain's weights while it paints them (WriteWeights): the totals the rig has, or would have
// after the stroke being drawn; and the mesh's places as whole units, which come to the same fractions of the box the
// page was given before, to the last bit. On the rigs of real projects too, where ANIMELOGON_RIGS names their files
// (a project's pixels\<name>), with ';' between.
TEST(RigWeightsToldToThePageAreTheRigs) {
    Try t;
    CHECK(t(Lock(false, LR"(,"parts":4)")) && t(Lock(true, LR"(,"parts":4)")));
    std::vector<std::pair<std::wstring, std::shared_ptr<const rig::Rig>>> rigs{{L"drawn here", t.from.rig}};
    std::vector<wchar_t> list(32767);
    for (std::wstring rest = GetEnvironmentVariableW(L"ANIMELOGON_RIGS", list.data(), (DWORD)list.size()) ? list.data() : L""; !rest.empty();) {
        const std::wstring file = rest.substr(0, std::min(rest.find(L';'), rest.size()));
        rest.erase(0, std::min(rest.size(), file.size() + 1));
        std::vector<uint8_t> bytes;
        sd::Pixels pixels;
        auto r = std::make_shared<rig::Rig>();
        const bool read = secure::ReadFileBytes(file, &bytes, 64 << 20) && app::project::Unpack(bytes, file.substr(file.find_last_of(L'\\') + 1), &pixels) &&
                          pixels.format == sd::Format::Rig && rig::Read(pixels.bytes.data(), pixels.bytes.size(), r.get(), nullptr);
        CHECK(read);
        if (read) rigs.emplace_back(file, std::move(r));
    }
    const auto tell = [](const rig::Rig &r, const std::wstring &asked, json::Value *out) {
        json::Value a;
        CHECK(json::Parse(asked, &a));
        json::Writer w;
        w.BeginObject();
        edit::WriteWeights(w, r, a);
        w.EndObject();
        return json::Parse(w.text(), out);
    };
    const auto digits = [](const std::vector<double> &totals) {
        std::wstring out;
        for (const double v : totals) out += Format(L"%02x", std::clamp((int)std::lround(v * 255), 0, 255));
        return out;
    };
    for (const auto &[name, r] : rigs) {
        std::set<std::wstring> chains;
        for (const rig::BoundBone &b : r->bones) chains.insert(b.id.substr(0, b.id.rfind(L'-')));
        json::Value told;
        CHECK(tell(*r, L"{\"chain\":\"" + *chains.begin() + L"\",\"mesh\":true}", &told));
        const json::Value &mesh = told[L"mesh"];
        const double width = mesh[L"width"].Num(), height = mesh[L"height"].Num();
        CHECK(width == r->mesh.width && height == r->mesh.height && mesh[L"points"].size() == r->mesh.vertices.size() * 2 &&
              mesh[L"triangles"].size() == r->mesh.triangles.size());
        // As the page reads them, and as it read the fractions it was given before.
        size_t unlike = 0;
        for (size_t v = 0; v < r->mesh.vertices.size() && v * 2 + 1 < mesh[L"points"].size(); ++v) {
            json::Writer before;
            before.BeginArray().Number((double)r->mesh.vertices[v].x / r->mesh.width).Number((double)r->mesh.vertices[v].y / r->mesh.height).EndArray();
            json::Value was;
            CHECK(json::Parse(before.text(), &was));
            unlike += mesh[L"points"][v * 2].Num() / width != was[(size_t)0].Num() || mesh[L"points"][v * 2 + 1].Num() / height != was[(size_t)1].Num();
        }
        for (size_t i = 0; i < r->mesh.triangles.size() && i < mesh[L"triangles"].size(); ++i) unlike += mesh[L"triangles"][i].Num() != r->mesh.triangles[i];
        CHECK(unlike == 0);
        // Each chain's weights, without the mesh unless it is asked for.
        for (const std::wstring &c : chains)
            CHECK(tell(*r, L"{\"chain\":\"" + c + L"\"}", &told) && told[L"mesh"].IsNull() && told[L"weights"].Str() == digits(edit::TotalsOf(*r, c)));
        // While a stroke is drawn: what it would come to, which is not what is there.
        const std::wstring chain = *chains.begin(),
                           stroke = LR"({"do":"weigh","kind":"raise","chain":")" + chain + LR"(","points":[[0.45,0.3],[0.5,0.4],[0.55,0.5],[0.5,0.6]],"radius":0.15,"strength":0.5})";
        json::Value said;
        CHECK(json::Parse(stroke, &said));
        const edit::Stroke drawn = edit::StrokeOf(said);
        const std::wstring after = digits(edit::TotalsOf(*r, chain, &drawn));
        CHECK(tell(*r, L"{\"chain\":\"" + chain + L"\",\"stroke\":" + stroke + L"}", &told) && told[L"weights"].Str() == after && after != digits(edit::TotalsOf(*r, chain)));
        std::printf("  %ls: %zu vertices, %zu chains\n", name.c_str(), r->mesh.vertices.size(), chains.size());
    }
}

// Bones drawn, changed, painted, moved and removed in any order in a project: after each, the document, the rig and
// the names agree; each is undone and done again to the same; saved, opened and built the layer is bent the same.
TEST(ProjectStandsAnyEditsOfBones) {
    const projectbox::Box box;
    projectbox::Page page;
    CHECK(page.New(box.file, L"Harbour") && page.Animate());
    CHECK(page.projects.Picture(page.library, *Figure(), {L"", -1}, L"", &page.made, &page.why) && page.projects.Save());
    const std::wstring layer = L"layer-2";
    const auto scene = [&]() -> const sd::State & { return page.projects.now().animation->scene; };
    const auto find = [&](const sg::Document &d) -> const sg::Node * {
        for (const sg::Node &n : d.nodes)
            if (n.id == layer) return &n;
        return nullptr;
    };
    const auto rigOf = [&]() -> std::shared_ptr<const rig::Rig> {
        sg::Document d;
        if (!sg::Parse(scene().document, sg::Mode::Package, &d, nullptr) || !find(d)) return nullptr;
        const std::wstring *id = find(d)->Find(L"rig");
        const sd::PixelsRef file = id ? page.projects.folder()->Get(scene().pixels.at(*id)) : nullptr;
        auto r = std::make_shared<rig::Rig>();
        return file && rig::Read(file->bytes.data(), file->bytes.size(), r.get(), nullptr) ? r : nullptr;
    };
    const auto bones = [&](const std::wstring &text, int gesture) {
        const edit::From from{rigOf(), Figure(), nullptr, 0};
        const edit::Made made = edit::Make(from, Edits(text));
        page.why = made.why;
        std::wstring file;
        page.projects.Gesture(gesture);
        return made.why.empty() && page.projects.Bend(page.library, layer, made, false, &file, &page.made, &page.why);
    };
    // What says a bone or a chain in the document says one the rig has.
    const auto agree = [&] {
        sg::Document d;
        if (!sg::Parse(scene().document, sg::Mode::Package, &d, nullptr) || sg::Write(d) != scene().document || !find(d)) return false;
        const sg::Node &n = *find(d);
        const std::shared_ptr<const rig::Rig> r = rigOf();
        size_t rigs = 0;
        for (const auto &[id, name] : scene().pixels) rigs += id.compare(0, 4, L"rig-") == 0;
        if (!r) return n.bones.empty() && !n.Find(L"rig") && !rigs;
        if (rigs != 1 || !WholeWeights(*r)) return false;
        std::set<std::wstring> ids, chains;
        for (const rig::BoundBone &b : r->bones) ids.insert(b.id), chains.insert(b.id.substr(0, b.id.rfind(L'-')));
        for (const sg::Bone &b : n.bones)
            if (!ids.count(b.id)) return false;
        const std::wstring asset = *n.Find(L"rig") + L"/";
        for (const auto &[id, name] : page.projects.now().animation->names)
            if (id.compare(0, asset.size(), asset) == 0 && !(id.compare(asset.size(), 5, L"bone:") ? chains.count(id.substr(asset.size())) : ids.count(id.substr(asset.size() + 5)))) return false;
        return true;
    };

    std::mt19937 random(20261208);
    const auto below = [&](int n) { return (int)(random() % (unsigned)n); };
    const std::string start = page.Now();
    std::vector<std::string> steps;
    int refused = 0, painted = 0;
    constexpr int kEdits = 300;
    for (int tries = 0; (int)steps.size() < kEdits && tries < 3000; ++tries) {
        const std::shared_ptr<const rig::Rig> r = rigOf();
        const edit::Skeleton s = r ? edit::Of(*r) : edit::Skeleton{};
        const edit::Chain *c = s.chains.empty() ? nullptr : &s.chains[below((int)s.chains.size())], *other = c ? &s.chains[below((int)s.chains.size())] : nullptr;
        const std::string was = page.Now();
        std::wstring e;
        bool scenes = false;
        const auto chain = [&](const wchar_t *what, const std::wstring &more) { return Format(LR"({"do":"%s","chain":"%s")", what, c->id.c_str()) + more + L"}"; };
        const auto spot = [&] { return Format(L"[%.4f,%.4f]", below(1000) / 1000.0, below(1000) / 1000.0); };
        const int kind = c ? below(23) : 0;
        if (kind < 3) {
            const double x = 20 + below(260), y = 20 + below(300);
            e = LR"({"do":"draw","points":)" + Line(x, y, x + below(81) - 40, y + 20 + below(120)) + Format(LR"(,"parts":%d,"stiff":%s,"sway":{"strength":%d})", below(5), below(4) ? L"false" : L"true", 1 + below(20)) +
                (below(3) ? std::wstring() : Format(LR"(,"from":{"chain":"%s","at":%d})", c ? c->id.c_str() : L"none", c ? below(c->bones() + 1) : 0)) + L"}";
        } else if (kind < 7) {
            // As a hand does it: not far.
            const int at = below(c->bones() + 1);
            e = chain(L"joint", Format(LR"(,"at":%d,"to":[%.4f,%.4f])", at, c->joints[at].x + (below(101) - 50) / 1000.0, c->joints[at].y + (below(101) - 50) / 1000.0));
        } else if (kind == 7) e = chain(L"split", Format(LR"(,"at":%d)", below(c->bones())));
        else if (kind == 8) e = chain(L"join", Format(LR"(,"at":%d)", below(c->bones() + 1)));
        else if (kind == 9) e = chain(L"parts", Format(LR"(,"parts":%d)", 1 + below(8)));
        else if (kind == 10) e = chain(L"stiff", below(2) ? LR"(,"on":true)" : LR"(,"on":false)");
        else if (kind == 11) e = chain(L"parent", Format(LR"(,"on":"%s","bone":%d)", below(4) ? other->id.c_str() : L"", below(4)));
        else if (kind == 19) e = chain(L"drop", Format(LR"(,"at":%d)", below(c->bones())));
        else if (kind == 20) e = chain(L"parent", Format(LR"(,"at":%d,"on":"%s","bone":%d)", below(c->bones()), below(4) ? other->id.c_str() : L"", below(4)));
        else if (kind == 21) e = LR"({"do":"draw","single":true,"points":[)" + spot() + L"," + spot() + Format(LR"(],"stiff":%s,"on":"%s","bone":%d})", below(2) ? L"false" : L"true", below(3) ? other->id.c_str() : L"", below(4));
        else if (kind == 12) e = L"{\"do\":\"remove\",\"chains\":[\"" + c->id + L"\"]}";
        else if (kind < 16) e = chain(L"weigh", Format(LR"(,"kind":"%s","points":[%s,%s],"radius":0.08,"strength":0.7,"locked":[%s])", below(3) ? L"raise" : below(2) ? L"lower" : L"smooth", spot().c_str(), spot().c_str(),
                                                       below(3) ? L"" : (L"\"" + other->id + L"\"").c_str())), ++painted;
        else {
            scenes = true;
            const std::wstring bone = layer + L"/" + c->id + L"-1";
            if (kind == 16) e = Format(LR"({"do":"boneSet","id":"%s","values":{"sway.strength":%d,"sway.period":%d}})", bone.c_str(), below(30), 3 + below(9));
            else if (kind == 17) e = below(3) ? Format(LR"({"do":"motionAdd","id":"%s","motion":{"kind":"wave","property":"rotation","amplitude":%d,"period":4}})", bone.c_str(), 1 + below(5))
                                              : Format(LR"({"do":"boneSet","id":"%s","values":{"sway":null}})", bone.c_str());
            else {
                sg::Document d;
                CHECK(sg::Parse(scene().document, sg::Mode::Package, &d, nullptr));
                const std::wstring named = below(2) ? c->id : L"bone:" + c->id + L"-" + std::to_wstring(1 + below(c->bones()));
                e = Format(LR"({"do":"rename","id":"%s/%s","name":"n%d"})", find(d)->Find(L"rig")->c_str(), named.c_str(), below(100));
            }
        }
        page.why.clear();
        const bool ok = scenes ? page.Edit(e, tries + 1) : bones(e, tries + 1);
        if (!ok) {
            ++refused;
            if (page.Now() != was || page.why.empty() || page.why.find(L"project.") != std::wstring::npos) {
                std::printf("  refused, but: %ls (%ls)\n", e.c_str(), page.why.c_str());
                CHECK(false);
                return;
            }
            continue;
        }
        if (!agree()) {
            std::printf("  does not agree after %ls\n%s\n", e.c_str(), scene().document.c_str());
            CHECK(false);
            return;
        }
        if (page.Now() == was) continue;
        steps.push_back(was);
        // Back and forth in between too.
        if (below(8) == 0) {
            const std::string now = page.Now();
            CHECK(page.projects.Undo(page.library) && page.Now() == was && agree() && page.projects.Redo(page.library) && page.Now() == now);
        }
    }
    CHECK((int)steps.size() == kEdits && painted > 20 && rigOf());
    const std::string last = page.Now();
    // As many as the project remembers.
    size_t back = 0;
    while (page.projects.CanUndo() && back < steps.size()) {
        ++back;
        CHECK(page.projects.Undo(page.library) && page.Now() == steps[steps.size() - back] && agree());
    }
    CHECK(back >= 200 && (back < steps.size() || page.Now() == start));
    for (size_t i = 0; i < back; ++i) CHECK(page.projects.Redo(page.library));
    CHECK(page.Now() == last && agree());
    std::printf("  %zu edits, %d refused, %zu bones in the end\n", steps.size(), refused, rigOf() ? rigOf()->bones.size() : 0);

    // Where each vertex of the layer is at a moment.
    const auto places = [](const sg::Document &d, const rig::Rig &r, double time) {
        std::vector<rig::Place> out(r.mesh.vertices.size());
        sg::Inputs in;
        in.time = time;
        const sg::Frame f = sg::Evaluate(d, {}, in);
        for (const sg::Placed &p : f.nodes)
            if (!p.rig.empty()) rig::Deform(r, rig::Solve(r, sg::PoseOf(p, r, time)), out.data());
        return out;
    };
    sg::Document here;
    CHECK(sg::Parse(scene().document, sg::Mode::Package, &here, nullptr));
    const std::shared_ptr<const rig::Rig> bent = rigOf();
    const std::wstring dir = page.projects.folder()->dir();
    CHECK(page.projects.Save());
    page.Close();
    CHECK(page.Open(dir) && page.Now() == last && agree() && rigOf() && SameWeights(*rigOf(), *bent));

    Microsoft::WRL::ComPtr<ID3D11Device> card;
    if (!scene::Device(&card, nullptr)) {
        std::printf("  not built: no adapter for the sandboxed importer\n");
        return;
    }
    std::wstring theme;
    sg::Document built;
    theme::Theme t;
    CHECK(page.Build(&theme) == app::projectbuild::Outcome::Done && page.library.LoadScene(theme, &built) && LoadTheme(theme, &t, nullptr));
    const sg::Node *n = find(built);
    const sg::Asset *asset = n && n->Find(L"rig") ? built.FindAsset(*n->Find(L"rig")) : nullptr;
    if (!asset) { CHECK(false); return; }
    std::wstring path = WallpaperDir(t.wallpaper) + L"\\" + asset->files[0];
    std::replace(path.begin(), path.end(), L'/', L'\\');
    std::vector<uint8_t> bytes;
    rig::Rig r;
    CHECK(secure::ReadFileBytes(path, &bytes, 1 << 28) && rig::Read(bytes.data(), bytes.size(), &r, nullptr) && SameWeights(r, *bent));
    for (const double time : {0.0, 3.7, 11.2}) {
        const auto a = places(here, *bent, time), b = places(built, r, time);
        double most = 0;
        for (size_t v = 0; v < a.size() && v < b.size(); ++v) most = std::max(most, (double)std::hypot(a[v].x - b[v].x, a[v].y - b[v].y));
        CHECK(a.size() == b.size() && most < 1e-5);
    }
}

// What a chain has by itself, which a stroke of the weights' brush takes long to find, is kept for the strokes after it
// on the same mesh: they come sooner, and are what they would be if it were found anew.
TEST(RigPaintKeepsWhatAChainHasByItselfForTheNextStroke) {
    Try t;
    CHECK(t(Lock(false)) && t(Lock(true)) && t.from.rig);
    if (!t.from.rig) return;
    // This thread's own work, in millions of cycles: what else the machine is busy with does not count.
    const auto now = [] {
        ULONG64 cycles = 0;
        QueryThreadCycleTime(GetCurrentThread(), &cycles);
        return (double)cycles / 1e6;
    };
    // Over the body, which the lock on the left takes some of.
    const std::wstring stroke = LR"({"do":"weigh","kind":"raise","chain":"bone-1","points":)" + Line(150, 100, 150, 300) + LR"(,"radius":0.08,"strength":0.5})";
    const edit::From from = t.from;
    edit::Made found, kept;
    double finding = 1e300, keeping = 1e300;
    for (int i = 0; i < 3; ++i) {
        edit::ForgetBound();
        double at = now();
        found = edit::Make(from, Edits(stroke));
        finding = std::min(finding, now() - at);
        at = now();
        kept = edit::Make(from, Edits(stroke));
        keeping = std::min(keeping, now() - at);
    }
    std::printf("  a stroke: %.1f million cycles finding what the chain has by itself, %.1f with it kept\n", finding, keeping);
    CHECK(found.why.empty() && found.rig && kept.rig && !SameWeights(*found.rig, *from.rig) && SameWeights(*found.rig, *kept.rig));
    CHECK(keeping < finding * 0.6);
    // The next stroke: the first one put the triangles in another order, and what was kept is still taken, as found anew.
    edit::From next = from;
    next.rig = found.rig;
    const std::wstring again = LR"({"do":"weigh","kind":"raise","chain":"bone-1","points":)" + Line(130, 120, 170, 280) + LR"(,"radius":0.06,"strength":0.4})";
    edit::Made after;
    double taking = 1e300;
    for (int i = 0; i < 3; ++i) {
        const double at = now();
        after = edit::Make(next, Edits(again));
        taking = std::min(taking, now() - at);
    }
    edit::ForgetBound();
    const edit::Made anew = edit::Make(next, Edits(again));
    CHECK(after.rig && anew.rig && !SameWeights(*after.rig, *found.rig) && SameWeights(*after.rig, *anew.rig));
    CHECK(taking < finding * 0.6);
}

namespace {
// A mask the size of the figure, whole inside a box.
sd::PixelsRef MaskOf(double l, double t, double r, double b) {
    auto p = std::make_shared<sd::Pixels>(sd::Pixels{sd::Format::Mask, kWidth, kHeight, std::vector<uint8_t>((size_t)kWidth * kHeight)});
    for (int y = 0; y < kHeight; ++y)
        for (int x = 0; x < kWidth; ++x) p->bytes[(size_t)y * kWidth + x] = x >= l && x < r && y >= t && y < b ? 255 : 0;
    return p;
}
// The vertices of a rig's mesh that lie in a box of the picture.
std::vector<size_t> VerticesIn(const rig::Rig &r, double l, double t, double right, double b) {
    std::vector<size_t> out;
    for (size_t v = 0; v < r.mesh.vertices.size(); ++v) {
        const double x = r.mesh.vertices[v].x * (double)kWidth / r.mesh.width, y = r.mesh.vertices[v].y * (double)kHeight / r.mesh.height;
        if (x >= l && x < right && y >= t && y < b) out.push_back(v);
    }
    return out;
}
// How far, in units, each vertex goes with every bone of a chain turned by `degrees`, the rest as it is.
std::vector<double> Swung(const rig::Rig &r, const std::wstring &chain, double degrees) {
    std::vector<rig::BonePose> pose(r.bones.size());
    for (size_t i = 0; i < r.bones.size(); ++i)
        if (r.bones[i].id.substr(0, r.bones[i].id.rfind(L'-')) == chain) pose[i].rotation = degrees;
    std::vector<rig::Place> places(r.mesh.vertices.size());
    rig::Deform(r, rig::Solve(r, pose), places.data());
    std::vector<double> out;
    for (size_t v = 0; v < places.size(); ++v) {
        const rig::Place at = rig::RestPlace(r.mesh, r.mesh.vertices[v]);
        out.push_back(std::hypot((places[v].x - at.x) * r.mesh.width, (places[v].y - at.y) * r.mesh.height));
    }
    return out;
}
}  // namespace

// What is painted to stay still rests however hard the lock it lies on sways, with the chain that holds what rests and
// with the chains that bend only at their joints where there is none; around it the passage to what goes lies outside
// it. The same picture, bones and masks make the same rig every time.
TEST(RigEditStillHoldsWhatIsPaintedUnderSway) {
    const std::wstring lock = Lock(false, LR"(,"sway":{"strength":6,"period":15,"swings":3})");
    Try plain, held;
    held.from.still = MaskOf(30, 200, 90, 340);
    CHECK(plain(lock) && held(lock));
    const std::vector<size_t> in = VerticesIn(*held.from.rig, 44, 215, 72, 325);
    CHECK(in.size() > 4);
    const std::vector<double> went = Swung(*plain.from.rig, L"bone-1", 30), stays = Swung(*held.from.rig, L"bone-1", 30);
    double most = 0, before = 1e300;
    for (const size_t v : in) most = std::max(most, stays[v]);
    for (const size_t v : VerticesIn(*plain.from.rig, 44, 215, 72, 325)) before = std::min(before, went[v]);
    std::printf("  painted still: %zu vertices move at most %.3f units; unpainted they moved at least %.0f\n", in.size(), most, before);
    CHECK(most < 0.5 && before > 50);
    // Above it, the lock still goes.
    double above = 0;
    for (const size_t v : VerticesIn(*held.from.rig, 44, 120, 72, 160)) above = std::max(above, stays[v]);
    CHECK(above > 20);
    CHECK(WholeWeights(*held.from.rig));
    // Made again from the same, the same rig.
    Try again;
    again.from.still = held.from.still;
    CHECK(again(lock) && rig::Write(*again.from.rig) == rig::Write(*held.from.rig));
    // Unpainted, as one never painted is made again; nothing of what held it counts as painted.
    CHECK(plain(L"") && edit::PaintedOf(*held.from.rig, Figure().get(), nullptr, held.from.still.get()).more.empty());
    held.from.stillWas = true;
    held.from.rigStill = held.from.still;
    held.from.still = nullptr;
    CHECK(held(L"") && rig::Write(*held.from.rig) == rig::Write(*plain.from.rig));
}

// Shapes go over to the mesh a rig is made with anew: on the same mesh, as they were; finer, the same movement over more
// points; where it cannot follow what a shape did, the shape is left out and said to be.
TEST(RigEditCarriesShapesOverToANewMesh) {
    Try t;
    CHECK(t(Lock(false, LR"(,"parts":4)")));
    // An eyelid of the face, which comes down over a whole region; and a shape of every other point, which only that mesh has.
    const auto with = [&](const rig::Rig &r) {
        rig::Rig out = r;
        rig::Shape lid{L"lid", {}}, checks{L"checks", {}};
        for (const size_t v : VerticesIn(r, 110, 50, 190, 110)) lid.moves.push_back({(uint16_t)v, 0, 300});
        for (const size_t v : VerticesIn(r, 100, 150, 200, 380)) checks.moves.push_back({(uint16_t)v, (int16_t)(v % 2 ? 400 : -400), 0});
        out.shapes = {lid, checks};
        return std::make_shared<rig::Rig>(out);
    };
    // The same mesh: every shape exactly.
    {
        const auto was = with(*t.from.rig);
        rig::Rig now = *t.from.rig;
        std::vector<std::wstring> lost;
        edit::CarryShapes(*was, &now, &lost);
        CHECK(lost.empty() && now.shapes.size() == 2 && now.shapes[0].moves.size() == was->shapes[0].moves.size() && now.shapes[1].moves.size() == was->shapes[1].moves.size());
        for (size_t s = 0; s < 2; ++s)
            for (size_t i = 0; i < now.shapes[s].moves.size(); ++i) {
                const rig::Shape::Move &a = now.shapes[s].moves[i], &b = was->shapes[s].moves[i];
                CHECK(a.vertex == b.vertex && a.x == b.x && a.y == b.y);
            }
    }
    // Made finer about the eye: the lid goes over, on more points, as far as it went.
    t.from.rig = with(*t.from.rig);
    const size_t had = t.from.rig->shapes[0].moves.size();
    t.from.finer = MaskOf(100, 40, 200, 120);
    CHECK(t(L""));
    CHECK(t.made.lost.empty() || t.made.lost == std::vector<std::wstring>{L"checks"});
    CHECK(!t.from.rig->shapes.empty() && t.from.rig->shapes[0].id == L"lid");
    const rig::Shape &lid = t.from.rig->shapes[0];
    int whole = 0;
    for (const rig::Shape::Move &m : lid.moves) whole += m.x == 0 && m.y == 300;
    std::printf("  the lid moved %zu points, made finer %zu, %d of them all the way\n", had, lid.moves.size(), whole);
    CHECK(lid.moves.size() > had * 3 && whole > (int)had * 2);
    // Through a change of the bones the lid stays. Made much coarser, what moved point by point is lost, and said to be.
    t.from.rig = with(*t.from.rig);
    CHECK(t(LR"({"do":"joint","chain":"bone-1","at":2,"to":[0.21,0.5]})") && t.from.rig->shapes.size() >= 1 && t.from.rig->shapes[0].id == L"lid");
    t.from.rig = with(*t.from.rig);
    t.from.finer = nullptr;
    t.from.detail = 0.5;
    CHECK(t(L"") && std::count(t.made.lost.begin(), t.made.lost.end(), L"checks") == 1);
    std::printf("  made coarser, %zu of 2 shapes kept\n", t.from.rig->shapes.size());
    CHECK(t(LR"({"do":"remove","chains":["bone-1"]})"));
    if (!t.from.rig) CHECK(t.made.lost == std::vector<std::wstring>{L"lid"});
}

// How a layer's mesh is made is the project's: set by meshSet and by its masks, one step each, kept through a project
// closed and opened again, and gone with the rig. The scene says it beside the rig, for the page.
TEST(ProjectKeepsHowAMeshIsMade) {
    namespace scene = app::sceneedit;
    const projectbox::Box box;
    projectbox::Page page;
    CHECK(page.New(box.file, L"Harbour") && page.Animate());
    CHECK(page.projects.Picture(page.library, *Figure(), {L"", -1}, L"", &page.made, &page.why) && page.projects.Save());
    const std::wstring layer = L"layer-2";
    // Without bones there is no mesh to set.
    CHECK(!page.Edit(LR"({"do":"meshSet","id":"layer-2","values":{"detail":2}})"));
    {
        const edit::Made made = edit::Make({nullptr, Figure(), nullptr, 0}, Edits(Lock(false)));
        std::wstring file;
        CHECK(made.why.empty() && page.projects.Bend(page.library, layer, made, false, &file, &page.made, &page.why) && page.projects.Save());
    }
    const auto now = [&]() -> const app::project::Animation & { return *page.projects.now().animation; };
    const auto setup = [&] { return scene::MeshOf(now(), layer); };
    const std::string plain = page.Now();
    CHECK(setup().Plain() && now().meshes.empty());
    CHECK(page.Edit(LR"({"do":"meshSet","id":"layer-2","values":{"detail":2.004,"margin":0.0123456}})", 1));
    CHECK(setup().detail == 2 && setup().margin == 0.0123 && now().meshes.size() == 1);
    // Out of range it is as far as it goes; a value it does not have is refused.
    CHECK(page.Edit(LR"({"do":"meshSet","id":"layer-2","values":{"detail":9}})", 2) && setup().detail == 3);
    CHECK(!page.Edit(LR"({"do":"meshSet","id":"layer-2","values":{"spacing":2}})", 3) && setup().detail == 3);
    // The masks, as an area of the layer is painted; neither is the layer's own mask.
    const sd::PixelsRef eyes = MaskOf(120, 60, 180, 90), still = MaskOf(40, 200, 80, 330);
    page.projects.Gesture(4);
    CHECK(page.projects.SetArea(page.library, {layer, false, L"finer"}, eyes.get(), {}, &page.why) && page.projects.Save());
    page.projects.Gesture(5);
    CHECK(page.projects.SetArea(page.library, {layer, false, L"still"}, still.get(), {}, &page.why) && page.projects.Save());
    CHECK(!setup().finer.empty() && !setup().still.empty() && scene::AreaPixels(now(), {layer}).empty());
    CHECK(scene::AreaPixels(now(), {layer, false, L"finer"}) == setup().finer && scene::AreaPixels(now(), {layer, false, L"still"}) == setup().still);
    // The page is told.
    {
        json::Writer w;
        w.BeginObject();
        scene::Write(w, now(), [](const std::wstring &, int *, int *) { return false; });
        w.EndObject();
        json::Value v;
        CHECK(json::Parse(w.text(), &v));
        int told = 0;
        for (const json::Value &a : v[L"assets"].Items())
            if (a[L"kind"].Str() == L"rig") told += a[L"mesh"][L"detail"].Num() == 3 && a[L"mesh"][L"finer"].Str() == setup().finer && a[L"mesh"][L"still"].Str() == setup().still;
        CHECK(told == 1);
    }
    // Undone a step at a time; kept through closing and opening, with the masks' pixels.
    const std::string set = page.Now();
    CHECK(page.Undo() && setup().still.empty() && !setup().finer.empty() && page.Redo() && page.Now() == set);
    const std::wstring folder = page.projects.folder()->dir();
    page.Close();
    CHECK(page.Open(folder) && page.Now() == set && page.projects.folder()->Get(setup().finer) && page.projects.folder()->Get(setup().still));
    // Set back to how it is by itself, as plain as it was.
    CHECK(page.Edit(LR"({"do":"meshSet","id":"layer-2","values":{"detail":null,"margin":null}})", 6));
    page.projects.Gesture(7);
    CHECK(page.projects.SetArea(page.library, {layer, false, L"finer"}, nullptr, {}, &page.why));
    page.projects.Gesture(8);
    CHECK(page.projects.SetArea(page.library, {layer, false, L"still"}, nullptr, {}, &page.why) && page.projects.Save());
    CHECK(setup().Plain() && page.Now() == plain);
}

// --- shapes, as the person makes them (rigpaint.h EditShapes) ---
namespace {

// The vertex resting nearest a place of the picture, and where a vertex is with a shape at its whole weight, in units.
size_t NearestVertex(const rig::Rig &r, double x, double y) {
    size_t best = 0;
    double least = 1e300;
    for (size_t v = 0; v < r.mesh.vertices.size(); ++v) {
        const double off = std::hypot(r.mesh.vertices[v].x - x / kWidth * r.mesh.width, r.mesh.vertices[v].y - y / kHeight * r.mesh.height);
        if (off < least) least = off, best = v;
    }
    return best;
}
std::array<int, 2> OffsetAt(const rig::Rig &r, const std::wstring &shape, size_t vertex) { return edit::OffsetsOf(r, shape)[vertex]; }
// How unevenly a shape moves the mesh: the squares of how differently the ends of each edge move, all told.
double Uneven(const rig::Rig &r, const std::wstring &shape) {
    const std::vector<std::array<int, 2>> o = edit::OffsetsOf(r, shape);
    double sum = 0;
    for (size_t t = 0; t + 2 < r.mesh.triangles.size(); t += 3)
        for (int k = 0; k < 3; ++k) {
            const auto &a = o[r.mesh.triangles[t + k]], &b = o[r.mesh.triangles[t + (k + 1) % 3]];
            sum += (double)(a[0] - b[0]) * (a[0] - b[0]) + (double)(a[1] - b[1]) * (a[1] - b[1]);
        }
    return sum;
}
double Moved(const rig::Rig &r, const std::wstring &shape, size_t vertex) {
    const std::array<int, 2> o = OffsetAt(r, shape, vertex);
    return std::hypot(o[0], o[1]);
}
// A place of the picture in the box, as the page says it.
std::wstring At(double x, double y) { return Format(L"[%.5f,%.5f]", x / kWidth, y / kHeight); }
std::wstring Stroke(const wchar_t *shape, const wchar_t *kind, const std::wstring &points, double strength = 1, const wchar_t *more = L"") {
    return Format(LR"({"do":"sculpt","shape":"%s","kind":"%s","points":[%s],"radius":0.05,"softness":0.5,"strength":%.3f%s})", shape, kind, points.c_str(), strength, more);
}
// The same place four times: one pass of a brush that does not go anywhere.
std::wstring Dabs(double x, double y) { return At(x, y) + L"," + At(x, y) + L"," + At(x, y) + L"," + At(x, y); }

}  // namespace

// A shape is added empty and made by the deform brush: a push moves what is under it with it, a smooth evens it out, a
// restore takes it back; symmetric, the other side the same, mirrored. Nothing else of the rig changes.
TEST(RigShapesAreMadeByTheDeformBrush) {
    Try t;
    CHECK(t(Lock(false, LR"(,"parts":4)")));
    const rig::Rig bare = *t.from.rig;
    CHECK(t(LR"({"do":"shapeAdd"})") && t.made.drawn == std::vector<std::wstring>{L"shape-1"});
    CHECK(t.from.rig->shapes.size() == 1 && t.from.rig->shapes[0].moves.empty() && SameWeights(*t.from.rig, bare));
    const rig::Rig &r = *t.from.rig;
    const size_t eye = NearestVertex(r, 150, 70), body = NearestVertex(r, 150, 300), hair = NearestVertex(r, 58, 70);
    // Pushed 20 pixels down.
    CHECK(t(Stroke(L"shape-1", L"push", At(150, 70) + L"," + At(150, 90))));
    const double unit = t.from.rig->mesh.height / (double)kHeight;
    std::printf("  pushed: the eye %d,%d units, a pixel being %.1f\n", OffsetAt(*t.from.rig, L"shape-1", eye)[0], OffsetAt(*t.from.rig, L"shape-1", eye)[1], unit);
    CHECK(OffsetAt(*t.from.rig, L"shape-1", eye)[1] > 12 * unit && std::abs(OffsetAt(*t.from.rig, L"shape-1", eye)[0]) < 3 * unit);
    CHECK(Moved(*t.from.rig, L"shape-1", body) == 0 && Moved(*t.from.rig, L"shape-1", hair) == 0 && SameWeights(*t.from.rig, bare));
    // Smoothed where it was pushed to, which is where what was pushed is seen: more evenly, and nowhere further.
    double most = 0;
    for (size_t v = 0; v < t.from.rig->mesh.vertices.size(); ++v) most = std::max(most, Moved(*t.from.rig, L"shape-1", v));
    const double pushed = Moved(*t.from.rig, L"shape-1", eye), rough = Uneven(*t.from.rig, L"shape-1");
    CHECK(t(Stroke(L"shape-1", L"smooth", Dabs(150, 90), 0.5)));
    double after = 0;
    for (size_t v = 0; v < t.from.rig->mesh.vertices.size(); ++v) after = std::max(after, Moved(*t.from.rig, L"shape-1", v));
    std::printf("  smoothed: unevenly %.3g to %.3g, at most %.0f to %.0f units\n", rough, Uneven(*t.from.rig, L"shape-1"), most, after);
    CHECK(Uneven(*t.from.rig, L"shape-1") < rough * 0.9 && after <= most);
    // Restored at full strength where the eye is seen now: it is back where it rests.
    CHECK(t(Stroke(L"shape-1", L"restore", Dabs(150, 90))));
    std::printf("  restored: the eye %.0f units from where it rests\n", Moved(*t.from.rig, L"shape-1", eye));
    CHECK(Moved(*t.from.rig, L"shape-1", eye) < pushed * 0.1);
    // Reset, it moves nothing.
    CHECK(t(LR"({"do":"shapeReset","shape":"shape-1"})") && t.from.rig->shapes[0].moves.empty());

    // Symmetric about the middle: a push down and to the left on the left eye goes down and to the right on the right.
    CHECK(t(LR"({"do":"shapeAdd","name":"Blink"})") && t.made.drawn == std::vector<std::wstring>{L"shape-2"});
    CHECK(t.made.named == (std::vector<std::pair<std::wstring, std::wstring>>{{L"shape-2", L"Blink"}}));
    CHECK(t(Stroke(L"shape-2", L"push", At(125, 70) + L"," + At(115, 90), 1, LR"(,"axis":0.5)")));
    const size_t left = NearestVertex(*t.from.rig, 125, 70), right = NearestVertex(*t.from.rig, 175, 70);
    const std::array<int, 2> l = OffsetAt(*t.from.rig, L"shape-2", left), rr = OffsetAt(*t.from.rig, L"shape-2", right);
    std::printf("  symmetric: left %d,%d, right %d,%d\n", l[0], l[1], rr[0], rr[1]);
    CHECK(l[0] < 0 && l[1] > 0 && rr[0] > 0 && rr[1] > 0);
    CHECK(std::abs(l[0] + rr[0]) < 0.35 * std::abs(l[0]) + unit && std::abs(l[1] - rr[1]) < 0.35 * l[1] + unit);
    // A shape the rig does not have, or a brush it does not know, is refused.
    CHECK(!t(Stroke(L"shape-9", L"push", At(150, 70) + L"," + At(150, 90))) && !t.made.why.empty());
    CHECK(!t(Stroke(L"shape-2", L"pull", At(150, 70) + L"," + At(150, 90))) && !t.made.why.empty());
}

// Mirrored, a shape does on the other side what it did on one; where the mesh is not there it is refused. Its vertices
// are moved, scaled and turned as a drag says; added, copied and removed, at most sixteen.
TEST(RigShapesAreMirroredDraggedAndCounted) {
    Try t;
    CHECK(t(Lock(false, LR"(,"parts":4)")));
    CHECK(t(LR"({"do":"shapeAdd"})") && t(Stroke(L"shape-1", L"push", At(125, 70) + L"," + At(125, 85))));
    const size_t left = NearestVertex(*t.from.rig, 125, 70), right = NearestVertex(*t.from.rig, 175, 70);
    const std::array<int, 2> was = OffsetAt(*t.from.rig, L"shape-1", left);
    CHECK(Moved(*t.from.rig, L"shape-1", right) == 0);
    CHECK(t(LR"({"do":"shapeMirror","shape":"shape-1","axis":0.5})"));
    const std::array<int, 2> now = OffsetAt(*t.from.rig, L"shape-1", right);
    std::printf("  mirrored: %d,%d on the left became %d,%d on the right; the left now %.0f\n", was[0], was[1], now[0], now[1], Moved(*t.from.rig, L"shape-1", left));
    CHECK(now[1] > was[1] * 0.6 && std::abs(now[0] + was[0]) < 0.4 * was[1] && Moved(*t.from.rig, L"shape-1", left) < 0.2 * was[1]);
    // About a line near the left edge what it moved would be off the picture.
    CHECK(!t(LR"({"do":"shapeMirror","shape":"shape-1","axis":0.1})") && t.made.why == i18n::Tr("project.refused.mirror"));

    // Dragged: the vertices of the head, moved a tenth of the box across.
    rig::Rig r = *t.from.rig;
    const std::vector<size_t> head = VerticesIn(r, 110, 30, 190, 120);
    CHECK(head.size() > 4);
    std::wstring list;
    for (const size_t v : head) list += (list.empty() ? L"" : L",") + std::to_wstring(v);
    const auto drag = [&](const std::wstring &how) { return LR"({"do":"shapeDrag","shape":"shape-1","vertices":[)" + list + L"]," + how + L"}"; };
    const std::vector<std::array<int, 2>> a = edit::OffsetsOf(r, L"shape-1");
    CHECK(t(drag(LR"("move":[0.1,0],"scale":[1,1],"turn":0,"about":[0,0])")));
    const std::vector<std::array<int, 2>> b = edit::OffsetsOf(*t.from.rig, L"shape-1");
    const int across = (int)std::lround(0.1 * r.mesh.width);
    bool moved = true;
    for (size_t v = 0; v < a.size(); ++v) {
        const bool in = std::find(head.begin(), head.end(), v) != head.end();
        moved = moved && std::abs(b[v][0] - a[v][0] - (in ? across : 0)) <= 1 && b[v][1] == a[v][1];
    }
    CHECK(moved);
    // Scaled twice as large about the middle of the head, and turned a quarter about it: where each is, from it.
    const auto place = [&](const rig::Rig &x, size_t v) {
        const std::array<int, 2> o = edit::OffsetsOf(x, L"shape-1")[v];
        return std::array<double, 2>{x.mesh.vertices[v].x + (double)o[0], x.mesh.vertices[v].y + (double)o[1]};
    };
    const double ax = 0.5 * r.mesh.width, ay = 75.0 / kHeight * r.mesh.height;
    const auto around = [&](const std::wstring &how, auto expect) {
        const rig::Rig from = *t.from.rig;
        if (!t(drag(how + LR"(,"about":[0.5,0.1875])"))) return false;
        bool all = true;
        for (const size_t v : head) {
            const std::array<double, 2> p = place(from, v), q = place(*t.from.rig, v), e = expect(p[0] - ax, p[1] - ay);
            all = all && std::abs(q[0] - ax - e[0]) <= 2 && std::abs(q[1] - ay - e[1]) <= 2;
        }
        return all;
    };
    CHECK(around(LR"("move":[0,0],"scale":[1.5,0.5],"turn":0)", [](double x, double y) { return std::array<double, 2>{x * 1.5, y * 0.5}; }));
    CHECK(around(LR"("move":[0,0],"scale":[1,1],"turn":90)", [](double x, double y) { return std::array<double, 2>{-y, x}; }));

    // Added, copied and removed; the sixteenth is the last.
    CHECK(t(LR"({"do":"shapeDuplicate","shape":"shape-1","name":"Copy"})") && t.made.drawn == std::vector<std::wstring>{L"shape-2"});
    CHECK(t.from.rig->shapes.size() == 2 && edit::OffsetsOf(*t.from.rig, L"shape-2") == edit::OffsetsOf(*t.from.rig, L"shape-1"));
    CHECK(t(LR"({"do":"shapeRemove","shape":"shape-1"})") && t.from.rig->shapes.size() == 1 && t.from.rig->shapes[0].id == L"shape-2");
    for (int i = 0; i < 15; ++i) CHECK(t(LR"({"do":"shapeAdd"})"));
    CHECK(t.from.rig->shapes.size() == 16 && !t(LR"({"do":"shapeAdd"})") && t.made.why == i18n::Tr("project.refused.shapes", {{L"n", L"16"}}));
    CHECK(!t(LR"({"do":"shapeRemove","shape":"shape-1"})"));
}

// With the mesh locked, the bones are bound to the mesh the rig has: made finer or coarser, the shapes stay exactly.
// Unlocked, the mesh is made anew and the shapes carried over.
TEST(RigLockedMeshKeepsShapesExactly) {
    Try t;
    CHECK(t(Lock(false, LR"(,"parts":4)")));
    CHECK(t(LR"({"do":"shapeAdd"})") && t(Stroke(L"shape-1", L"push", At(150, 60) + L"," + At(150, 80))));
    const rig::Rig was = *t.from.rig;
    t.from.locked = true;
    t.from.detail = 2;
    CHECK(t(LR"({"do":"joint","chain":"bone-1","at":2,"to":[0.21,0.5]})"));
    CHECK(t.from.rig->mesh.vertices.size() == was.mesh.vertices.size() && t.made.lost.empty());
    CHECK(edit::OffsetsOf(*t.from.rig, L"shape-1") == edit::OffsetsOf(was, L"shape-1"));
    t.from.locked = false;
    CHECK(t(L"") && t.from.rig->mesh.vertices.size() != was.mesh.vertices.size());
    std::printf("  unlocked at detail 2: %zu vertices for %zu, shapes kept %zu\n", t.from.rig->mesh.vertices.size(), was.mesh.vertices.size(), t.from.rig->shapes.size());
}

// In a project: a shape made, named, weighed and edited, each one step; undone and done again to the same bytes; the
// page told its shapes and their weights among the layer's bones.
TEST(ProjectStandsShapes) {
    namespace scene = app::sceneedit;
    const projectbox::Box box;
    projectbox::Page page;
    CHECK(page.New(box.file, L"Harbour") && page.Animate());
    CHECK(page.projects.Picture(page.library, *Figure(), {L"", -1}, L"", &page.made, &page.why) && page.projects.Save());
    const std::wstring layer = L"layer-2";
    const auto now = [&]() -> const app::project::Animation & { return *page.projects.now().animation; };
    const auto rigOf = [&]() -> std::shared_ptr<const rig::Rig> {
        sg::Document d;
        if (!sg::Parse(now().scene.document, sg::Mode::Package, &d, nullptr)) return nullptr;
        for (const sg::Node &n : d.nodes)
            if (n.id == layer && n.Find(L"rig")) {
                const sd::PixelsRef file = page.projects.folder()->Get(now().scene.pixels.at(*n.Find(L"rig")));
                auto r = std::make_shared<rig::Rig>();
                return file && rig::Read(file->bytes.data(), file->bytes.size(), r.get(), nullptr) ? r : nullptr;
            }
        return nullptr;
    };
    const auto bend = [&](const std::wstring &text, int gesture) {
        const edit::Made made = edit::Make({rigOf(), Figure(), nullptr, 0}, Edits(text));
        std::wstring file;
        page.projects.Gesture(gesture);
        return made.why.empty() && page.projects.Bend(page.library, layer, made, false, &file, &page.made, &page.why) && page.projects.Save();
    };
    CHECK(bend(Lock(false), 1));
    std::vector<std::string> steps{page.Now()};
    CHECK(bend(LR"({"do":"shapeAdd"})", 2) && page.made == std::vector<std::wstring>{L"shape-1"});
    steps.push_back(page.Now());
    CHECK(bend(Stroke(L"shape-1", L"push", At(150, 60) + L"," + At(150, 80)), 3));
    steps.push_back(page.Now());
    std::wstring rigId;
    {
        sg::Document d;
        CHECK(sg::Parse(now().scene.document, sg::Mode::Package, &d, nullptr));
        for (const sg::Node &n : d.nodes)
            if (n.id == layer) rigId = *n.Find(L"rig");
    }
    CHECK(page.Edit(L"{\"do\":\"rename\",\"id\":\"" + rigId + L"/shape:shape-1\",\"name\":\"Blink\"}", 4));
    steps.push_back(page.Now());
    CHECK(page.Edit(LR"({"do":"boneSet","id":"layer-2/shape:shape-1","values":{"weight":0.5}})", 5));
    steps.push_back(page.Now());
    // Its weight is in the scene, the shape among the layer's bones for the page; and the rig's shapes with their names.
    CHECK(now().scene.document.find("<shape id=\"shape-1\" weight=\"0.5\"") != std::string::npos);
    {
        json::Writer w;
        page.projects.Write(w, false);
        json::Value v;
        CHECK(json::Parse(w.text(), &v));
        int told = 0;
        for (const json::Value &l : v[L"scene"][L"layers"].Items())
            if (l[L"id"].Str() == layer)
                for (const json::Value &b : l[L"bones"].Items()) told += b[L"id"].Str() == L"shape:shape-1" && b[L"values"][L"weight"].Str() == L"0.5";
        const json::Value &shapes = v[L"scene"][L"shapes"][rigId];
        CHECK(told == 1 && shapes.Items().size() == 1 && shapes.Items()[0][L"name"].Str() == L"Blink" && shapes.Items()[0][L"named"].Bool() &&
              shapes.Items()[0][L"moves"].Num() > 0);
    }
    // Edited again, the name and the weight stay.
    CHECK(bend(Stroke(L"shape-1", L"smooth", Dabs(150, 70)), 7));
    steps.push_back(page.Now());
    CHECK(now().names.count(rigId + L"/shape:shape-1") && now().scene.document.find("<shape id=\"shape-1\" weight=\"0.5\"") != std::string::npos);
    // A change of the bones keeps the shape, its name and its weight; removed, the shape takes them with it.
    CHECK(bend(LR"({"do":"joint","chain":"bone-1","at":1,"to":[0.2,0.45]})", 8));
    steps.push_back(page.Now());
    CHECK(rigOf()->shapes.size() == 1 && now().names.count(rigId + L"/shape:shape-1") && now().scene.document.find("<shape id=\"shape-1\"") != std::string::npos);
    CHECK(bend(LR"({"do":"shapeRemove","shape":"shape-1"})", 9));
    steps.push_back(page.Now());
    CHECK(rigOf()->shapes.empty() && !now().names.count(rigId + L"/shape:shape-1") && now().scene.document.find("<shape") == std::string::npos);
    // Undone step by step to the start and done again, each the same project, to the byte.
    for (size_t i = steps.size() - 1; i-- > 0;) CHECK(page.Undo() && page.Now() == steps[i]);
    for (size_t i = 1; i < steps.size(); ++i) CHECK(page.Redo() && page.Now() == steps[i]);
    // Kept through closing and opening.
    const std::wstring folder = page.projects.folder()->dir();
    page.Close();
    CHECK(page.Open(folder) && page.Now() == steps.back());
}

// The mesh is locked and let go by meshSet, a step each, kept in the project.
TEST(ProjectLocksAMesh) {
    const projectbox::Box box;
    projectbox::Page page;
    CHECK(page.New(box.file, L"Harbour") && page.Animate());
    CHECK(page.projects.Picture(page.library, *Figure(), {L"", -1}, L"", &page.made, &page.why) && page.projects.Save());
    {
        const edit::Made made = edit::Make({nullptr, Figure(), nullptr, 0}, Edits(Lock(false)));
        std::wstring file;
        CHECK(made.why.empty() && page.projects.Bend(page.library, L"layer-2", made, false, &file, &page.made, &page.why) && page.projects.Save());
    }
    const std::string plain = page.Now();
    CHECK(page.Edit(LR"({"do":"meshSet","id":"layer-2","values":{"locked":true,"detail":2}})", 1));
    const app::project::MeshSetup locked = app::sceneedit::MeshOf(*page.projects.now().animation, L"layer-2");
    CHECK(locked.locked && locked.detail == 2 && !locked.Plain());
    const std::string set = page.Now();
    CHECK(!page.Edit(LR"({"do":"meshSet","id":"layer-2","values":{"locked":"maybe"}})", 2));
    const std::wstring folder = page.projects.folder()->dir();
    page.Close();
    CHECK(page.Open(folder) && page.Now() == set && app::sceneedit::MeshOf(*page.projects.now().animation, L"layer-2").locked);
    CHECK(page.Edit(LR"({"do":"meshSet","id":"layer-2","values":{"locked":false,"detail":null}})", 3) && page.Now() == plain);
    CHECK(page.Undo() && page.Now() == set);
}

// Nothing is drawn over the layer but what is kept: in its own group, and in the groups that is in.
TEST(RigLayerIsUncovered) {
    const std::string scene = R"(<scene format="3" name="t" width="100" height="100"><fill id="sky" color="#000000"/><group id="people"><fill id="back" color="#000000"/>)"
                              R"(<fill id="girl" color="#000000"/><group id="eyes"><fill id="lid" color="#000000"/></group><group id="more"><fill id="hat" color="#000000"/></group></group>)"
                              R"(<fill id="rain" color="#000000"/><fill id="gone" color="#000000" hidden="true"/></scene>)";
    const auto hidden = [&](const wchar_t *layer, const wchar_t *keep) {
        sg::Document d;
        std::wstring why, out;
        CHECK(sg::Parse(edit::Uncovered(scene, layer, keep), sg::Mode::Package, &d, &why));
        const std::function<void(const sg::Node &)> walk = [&](const sg::Node &n) {
            if (n.Find(L"hidden")) out += n.id + L" ";
            for (const sg::Node &c : n.children) walk(c);
        };
        for (const sg::Node &n : d.nodes) walk(n);
        return out;
    };
    CHECK(hidden(L"girl", L"eyes") == L"more rain gone ");
    CHECK(hidden(L"girl", L"") == L"eyes more rain gone ");
    CHECK(hidden(L"girl", L"hat") == L"eyes rain gone ");
    CHECK(hidden(L"sky", L"lid") == L"back girl more rain gone ");
    CHECK(hidden(L"rain", L"") == L"gone " && hidden(L"nobody", L"") == L"gone ");
}

// Bones held part of the way back to rest: their keys' values and how far their handles reach, not when.
TEST(BonesHeldKeepTheTimesOfTheirHandles) {
    const std::string head = "<scene format=\"3\" name=\"t\" width=\"1920\" height=\"1080\"><assets><image id=\"sky\" file=\"sky.png\"/><rig id=\"r\" file=\"rigs/r.rig\"/></assets>"
                             "<layer id=\"l\" source=\"sky\" rig=\"r\"><bone id=\"b\"><keys property=\"rotation\"><key at=\"0\" value=\"10\" ease=\"bezier\" handles=\"0.2 20 0.8 -30\"/>"
                             "<key at=\"2\" value=\"10\"/></keys></bone></layer></scene>";
    sg::Document d;
    std::wstring why;
    CHECK(sg::Parse(edit::Held(head, L"l", 0.5), sg::Mode::Package, &d, &why));
    if (!why.empty()) std::printf("  %ls\n", why.c_str());
    if (d.nodes.empty() || d.nodes[0].bones.empty()) { CHECK(false); return; }
    const sg::Key &k = d.nodes[0].bones[0].motions[0].keys[0];
    CHECK(k.value == L"5" && k.handles && *k.handles == (std::array<double, 4>{0.2, 10, 0.8, -15}));
}

// Breathing turned into keyframes is added to the bone's size: held at rest it adds nothing, where the size itself is whole.
TEST(BonesHeldAddNothingToTheirSize) {
    const std::string head = "<scene format=\"3\" name=\"t\" width=\"1920\" height=\"1080\"><assets><image id=\"sky\" file=\"sky.png\"/><rig id=\"r\" file=\"rigs/r.rig\"/></assets>"
                             "<layer id=\"l\" source=\"sky\" rig=\"r\"><bone id=\"b\"><keys property=\"scale-x\"><key at=\"0\" value=\"1.5\"/><key at=\"2\" value=\"1.5\"/></keys>"
                             "<keys property=\"scale-x\" id=\"breath\" add=\"true\"><key at=\"0\" value=\"0.5\"/><key at=\"2\" value=\"-0.5\"/></keys></bone></layer></scene>";
    for (const auto &[part, whole, first, last] : {std::array<double, 4>{0, 1, 0, 0}, std::array<double, 4>{0.5, 1.25, 0.25, -0.25}}) {
        sg::Document d;
        std::wstring why;
        CHECK(sg::Parse(edit::Held(head, L"l", part), sg::Mode::Package, &d, &why));
        if (!why.empty()) std::printf("  %ls\n", why.c_str());
        if (d.nodes.empty() || d.nodes[0].bones.empty() || d.nodes[0].bones[0].motions.size() != 2) { CHECK(false); return; }
        const auto &own = d.nodes[0].bones[0].motions[0].keys, &added = d.nodes[0].bones[0].motions[1].keys;
        const auto is = [](const sg::Key &k, double v) { return std::abs(wcstod(k.value.c_str(), nullptr) - v) < 1e-9; };
        CHECK(is(own[0], whole) && is(own[1], whole));
        CHECK(is(added[0], first) && is(added[1], last));
    }
}
