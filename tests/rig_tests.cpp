// A layer bent by bones (animelogon/rig.h): the mesh over shapes made here, the weights, the brush, the
// pose, the sway and the file, whose reader is given files changed at random too.
#include "check.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <limits>
#include <set>
#include "animelogon/draw.h"
#include "animelogon/rig.h"
using namespace animelogon;

namespace {
constexpr double kPi = 3.14159265358979323846;

template <typename F>
scenedraft::Pixels Shape(int w, int h, F inside) {
    scenedraft::Pixels p{scenedraft::Format::Mask, w, h, std::vector<uint8_t>((size_t)w * h)};
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) p.bytes[(size_t)y * w + x] = inside(x + 0.5, y + 0.5) ? 255 : 0;
    return p;
}
bool Box(double x, double y, double l, double t, double r, double b) { return x > l && x < r && y > t && y < b; }
bool Disc(double x, double y, double cx, double cy, double r) { return (x - cx) * (x - cx) + (y - cy) * (y - cy) < r * r; }

// Two strands hanging from a cap, three pixels apart.
bool Strands(double x, double y) { return Box(x, y, 40, 20, 260, 100) || Box(x, y, 60, 90, 148, 380) || Box(x, y, 151, 90, 240, 380); }
std::vector<rig::Bone> StrandBones() {
    std::vector<rig::Bone> b{{L"cap", -1, 60 / 300., 50 / 400., 240 / 300., 50 / 400., true}};
    for (int s = 0; s < 2; ++s)
        for (int i = 0; i < 4; ++i) {
            const double x = (s ? 195 : 104) / 300., y0 = (110 + i * 65) / 400., y1 = (175 + i * 65) / 400.;
            b.push_back({(s ? L"right-" : L"left-") + std::to_wstring(i), i ? (int)b.size() - 1 : 0, x, y0, x, y1});
        }
    return b;
}
rig::Rig Bound(const scenedraft::Pixels &p, const std::vector<rig::Bone> &bones, double spacing = 1.0 / 40) {
    rig::MeshOptions options;
    options.spacing = spacing;
    rig::Mesh mesh;
    rig::Rig r;
    std::wstring why;
    CHECK(rig::BuildMesh(p, nullptr, &bones, options, &mesh, &why));
    CHECK(rig::Bind(mesh, bones, &r, &why));
    return r;
}
std::vector<rig::Place> Posed(const rig::Rig &r, const std::vector<rig::BonePose> &pose) {
    std::vector<rig::Place> out(r.mesh.vertices.size());
    rig::Deform(r, rig::Solve(r, pose), out.data());
    return out;
}
double WeightOf(const rig::Rig &r, size_t v, int bone) {
    double w = 0;
    for (int i = 0; i < rig::kWeights; ++i)
        if (r.bindings[v].weight[i] && r.bindings[v].bone[i] == bone) w = r.bindings[v].weight[i];
    return w / rig::kWholeWeight;
}
// Where a place of the layer (in the box) goes, between the corners of the triangle it lies in. In units.
bool Follow(const rig::Rig &r, const std::vector<rig::Place> &places, double x, double y, double *ox, double *oy) {
    *ox = *oy = 0;
    const double ux = x * r.mesh.width, uy = y * r.mesh.height;
    for (size_t t = 0; t < r.mesh.triangles.size(); t += 3) {
        double part[3], sum = 0;
        for (int i = 0; i < 3; ++i) {
            const rig::Vertex a = r.mesh.vertices[r.mesh.triangles[t + (i + 1) % 3]], b = r.mesh.vertices[r.mesh.triangles[t + (i + 2) % 3]];
            sum += part[i] = ((double)b.x - a.x) * (uy - a.y) - ((double)b.y - a.y) * (ux - a.x);
        }
        if (part[0] < 0 || part[1] < 0 || part[2] < 0) continue;
        for (int i = 0; i < 3; ++i) {
            *ox += places[r.mesh.triangles[t + i]].x * (double)r.mesh.width * part[i] / sum;
            *oy += places[r.mesh.triangles[t + i]].y * (double)r.mesh.height * part[i] / sum;
        }
        return true;
    }
    return false;
}
// Parts less holes, by Euler's formula; and that no edge has more than two triangles.
int PartsLessHoles(const rig::Mesh &m) {
    std::multiset<std::pair<int, int>> edges;
    for (size_t t = 0; t < m.triangles.size(); t += 3)
        for (int i = 0; i < 3; ++i) edges.insert(std::minmax<int>(m.triangles[t + i], m.triangles[t + (i + 1) % 3]));
    int count = 0;
    for (auto it = edges.begin(); it != edges.end(); it = edges.upper_bound(*it)) {
        CHECK(edges.count(*it) <= 2);
        ++count;
    }
    return (int)m.vertices.size() - count + (int)(m.triangles.size() / 3);
}
// How many of a shape's pixels have their middle in no triangle.
size_t Uncovered(const scenedraft::Pixels &p, const rig::Mesh &m) {
    std::vector<uint8_t> covered(p.bytes.size(), 0);
    const double scale = (double)std::max(p.width, p.height) / rig::kUnits;
    for (size_t t = 0; t < m.triangles.size(); t += 3) {
        double x[3], y[3];
        for (int i = 0; i < 3; ++i) x[i] = m.vertices[m.triangles[t + i]].x * scale, y[i] = m.vertices[m.triangles[t + i]].y * scale;
        for (int py = std::max(0, (int)std::min({y[0], y[1], y[2]}) - 1); py <= std::min(p.height - 1., std::max({y[0], y[1], y[2]})); ++py)
            for (int px = std::max(0, (int)std::min({x[0], x[1], x[2]}) - 1); px <= std::min(p.width - 1., std::max({x[0], x[1], x[2]})); ++px) {
                bool in = true;
                for (int i = 0; i < 3 && in; ++i) {
                    const int k = (i + 1) % 3;
                    in = (x[k] - x[i]) * (py + 0.5 - y[i]) - (y[k] - y[i]) * (px + 0.5 - x[i]) >= -1e-6;
                }
                if (in) covered[(size_t)py * p.width + px] = 1;
            }
    }
    size_t missing = 0;
    for (size_t i = 0; i < covered.size(); ++i) missing += p.bytes[i] && !covered[i];
    return missing;
}
void CheckMesh(const scenedraft::Pixels &p, const rig::Mesh &m) {
    CHECK(m.vertices.size() >= 3 && m.vertices.size() <= rig::kMaxVertices && m.triangles.size() <= rig::kMaxTriangles * 3);
    CHECK(std::max(m.width, m.height) == rig::kUnits);
    bool good = true;
    for (const rig::Vertex &v : m.vertices) good = good && v.x <= m.width && v.y <= m.height;
    for (size_t t = 0; t < m.triangles.size(); t += 3) {
        const rig::Vertex a = m.vertices[m.triangles[t]], b = m.vertices[m.triangles[t + 1]], c = m.vertices[m.triangles[t + 2]];
        good = good && (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x) > 0;
    }
    CHECK(good);
    CHECK(Uncovered(p, m) == 0);
}
}  // namespace

TEST(RigMeshKeepsPartsHolesAndGaps) {
    // A ring, a disc beside it, and two bars three pixels apart that meet nowhere.
    const auto p = Shape(400, 300, [](double x, double y) {
        return (Disc(x, y, 100, 100, 80) && !Disc(x, y, 100, 100, 35)) || Disc(x, y, 320, 80, 40) || Box(x, y, 60, 200, 340, 230) ||
               Box(x, y, 60, 233, 340, 270);
    });
    rig::Mesh m;
    std::wstring why;
    CHECK(rig::BuildMesh(p, nullptr, nullptr, {}, &m, &why));
    CheckMesh(p, m);
    CHECK(PartsLessHoles(m) == 4 - 1);
    // Hardly any triangle is thin.
    size_t thin = 0;
    for (size_t t = 0; t < m.triangles.size(); t += 3) {
        double least = 180;
        for (int i = 0; i < 3; ++i) {
            const rig::Vertex a = m.vertices[m.triangles[t + i]], b = m.vertices[m.triangles[t + (i + 1) % 3]], c = m.vertices[m.triangles[t + (i + 2) % 3]];
            const double bx = b.x - a.x, by = b.y - a.y, cx = c.x - a.x, cy = c.y - a.y;
            least = std::min(least, std::atan2(bx * cy - by * cx, bx * cx + by * cy) * 180 / kPi);
        }
        CHECK(least > 5);
        thin += least < 18;
    }
    CHECK(thin * 50 < m.triangles.size() / 3);
    // The margin is there: the mesh reaches past the disc, and not far.
    int right = 0;
    for (const rig::Vertex &v : m.vertices)
        if (v.y * 300. / m.height < 130) right = std::max<int>(right, v.x);
    CHECK(right * 400. / m.width > 365 && right * 400. / m.width < 368);
}

TEST(RigMeshCoversWhateverItIsGiven) {
    draw::Source source(7);
    for (int round = 0; round < 30; ++round) {
        const int w = 20 + (int)source.Below(300), h = 20 + (int)source.Below(300);
        struct Blob { double x, y, r; bool hole; };
        std::vector<Blob> blobs;
        for (int i = 0; i < 12; ++i) blobs.push_back({(double)source.Below(w), (double)source.Below(h), 1 + (double)source.Below(w / 4), i > 0 && source.Below(3) == 0});
        auto p = Shape(w, h, [&](double x, double y) {
            bool in = false;
            for (const Blob &b : blobs)
                if (Disc(x, y, b.x, b.y, b.r)) in = !b.hole;
            return in;
        });
        if (round % 3 == 0)  // specks and single missing pixels
            for (int i = 0; i < 60; ++i) p.bytes[source.Below(p.bytes.size())] ^= 255;
        rig::MeshOptions options;
        options.spacing = 1.0 / (double)(8 + source.Below(80));
        rig::Mesh m;
        std::wstring why;
        CHECK(rig::BuildMesh(p, nullptr, nullptr, options, &m, &why));
        CheckMesh(p, m);
        PartsLessHoles(m);
    }
    // One pixel; nothing; everything; and noise, which is more than fits closely.
    rig::Mesh m;
    std::wstring why;
    const auto dot = Shape(9, 5, [](double x, double y) { return Box(x, y, 4, 2, 5, 3); });
    CHECK(rig::BuildMesh(dot, nullptr, nullptr, {}, &m, &why));
    CheckMesh(dot, m);
    CHECK(!rig::BuildMesh(Shape(9, 5, [](double, double) { return false; }), nullptr, nullptr, {}, &m, &why));
    const auto whole = Shape(64, 200, [](double, double) { return true; });
    CHECK(rig::BuildMesh(whole, nullptr, nullptr, {}, &m, &why));
    CheckMesh(whole, m);
    auto noise = Shape(500, 500, [](double, double) { return false; });
    for (auto &b : noise.bytes) b = source.Below(4) ? 0 : 255;
    CHECK(rig::BuildMesh(noise, nullptr, nullptr, {}, &m, &why));
    CheckMesh(noise, m);
}

TEST(RigMeshStaysWithinItsMask) {
    const auto p = Shape(200, 100, [](double x, double y) { return Box(x, y, 10, 10, 190, 90); });
    const auto mask = Shape(100, 50, [](double x, double) { return x < 50; });  // half the size: the left half
    rig::Mesh m;
    std::wstring why;
    CHECK(rig::BuildMesh(p, &mask, nullptr, {}, &m, &why));
    for (const rig::Vertex &v : m.vertices) CHECK(v.x * 200. / m.width < 106);
    scenedraft::Pixels broken = p;
    broken.bytes.pop_back();
    CHECK(!rig::BuildMesh(broken, nullptr, nullptr, {}, &m, &why));
}

TEST(RigBonesAreChecked) {
    std::wstring why;
    auto bones = StrandBones();
    CHECK(rig::CheckBones(bones, &why));
    auto refused = [&](auto change) { auto b = StrandBones(); change(b); return !rig::CheckBones(b, &why); };
    CHECK(refused([](auto &b) { b.clear(); }));
    CHECK(refused([](auto &b) { b[2].id = b[1].id; }));
    CHECK(refused([](auto &b) { b[2].id = L"Not an id"; }));
    CHECK(refused([](auto &b) { b[2].parent = 2; }));
    CHECK(refused([](auto &b) { b[2].parent = -2; }));
    CHECK(refused([](auto &b) { b[2].tailX = b[2].headX, b[2].tailY = b[2].headY; }));
    CHECK(refused([](auto &b) { b[2].tailX = 5; }));
    CHECK(refused([](auto &b) { b[2].tailX = std::nan(""); }));
    CHECK(refused([](auto &b) { for (int i = 0; i < 64; ++i) b.push_back({L"b" + std::to_wstring(i), -1, 0, 0, 1, 1}); }));
}

TEST(RigWeightsFollowTheShapeAndNotTheDistance) {
    const auto p = Shape(300, 400, Strands);
    const rig::Rig r = Bound(p, StrandBones());
    CheckMesh(p, r.mesh);
    size_t capOnly = 0;
    for (size_t v = 0; v < r.bindings.size(); ++v) {
        int sum = 0;
        for (int i = 0; i < rig::kWeights; ++i) sum += r.bindings[v].weight[i];
        CHECK(sum == rig::kWholeWeight);
        const double x = r.mesh.vertices[v].x * 300. / r.mesh.width, y = r.mesh.vertices[v].y * 400. / r.mesh.height;
        // Beside the gap, a bone an eighth of the distance away on the other side has no say.
        for (int b = 0; b < 4 && y > 150; ++b) CHECK(WeightOf(r, v, (x < 149.5 ? 5 : 1) + b) == 0);
        if (y < 60) {
            CHECK(WeightOf(r, v, 0) == 1);
            ++capOnly;
        }
    }
    CHECK(capOnly > 50);
    // The weights change evenly from place to place.
    for (size_t t = 0; t < r.mesh.triangles.size(); ++t) {
        const int a = r.mesh.triangles[t], b = r.mesh.triangles[t % 3 == 2 ? t - 2 : t + 1];
        for (int k = 0; k < (int)r.bones.size(); ++k) CHECK(std::abs(WeightOf(r, a, k) - WeightOf(r, b, k)) < 0.5);
    }
    // Halfway along a bone that is most of what counts, and level across the strand.
    double least = 1, most = 0;
    size_t there = 0;
    for (size_t v = 0; v < r.bindings.size(); ++v)
        if (std::abs(r.mesh.vertices[v].y * 400. / r.mesh.height - 207.5) < 6 && r.mesh.vertices[v].x * 300. / r.mesh.width < 149) {
            least = std::min(least, WeightOf(r, v, 2));
            most = std::max(most, WeightOf(r, v, 2));
            ++there;
        }
    CHECK(there > 3 && least > 0.5 && most < 0.8);
    // The same once more is the same file.
    CHECK(rig::Write(r) == rig::Write(Bound(p, StrandBones())) && !rig::Write(r).empty());
}

TEST(RigPartsWithoutABoneFollowTheNearest) {
    const auto p = Shape(300, 400, [](double x, double y) { return Strands(x, y) || Box(x, y, 252, 200, 262, 330); });
    const rig::Rig r = Bound(p, StrandBones());
    std::vector<rig::BonePose> pose(r.bones.size());
    for (int b = 5; b < 9; ++b) pose[b].rotation = -6;  // the right strand, to the right
    const auto places = Posed(r, pose);
    double x = 0, y = 0, sx = 0, sy = 0;
    CHECK(Follow(r, places, 257 / 300., 300 / 400., &x, &y) && Follow(r, places, 232 / 300., 300 / 400., &sx, &sy));
    const double unit = r.mesh.width / 300.;
    CHECK(x / unit > 257 + 10);                                    // it moved along
    CHECK(std::abs(std::hypot(x - sx, y - sy) / unit - 25) < 4);  // and stayed beside the strand
    std::wstring why;
    rig::Mesh m;
    rig::Rig none;
    CHECK(rig::BuildMesh(p, nullptr, nullptr, {}, &m, &why));
    CHECK(!rig::Bind(m, {{L"away", -1, 0.0, 0.9, 0.05, 0.95}}, &none, &why));  // no bone touches anything
}

TEST(RigPartsWithoutABoneKeepTheirShape) {
    // A crumb between two strands that swing apart, as near to the one as to the other, and one in a corner.
    auto crumb = [](double x, double y) { return Box(x, y, 132, 250, 168, 300); };
    const auto p = Shape(300, 400, [&](double x, double y) {
        return Box(x, y, 40, 20, 260, 100) || Box(x, y, 80, 90, 125, 380) || Box(x, y, 175, 90, 220, 380) || crumb(x, y) || Disc(x, y, 280, 380, 12);
    });
    const rig::Rig r = Bound(p, StrandBones());
    CHECK(PartsLessHoles(r.mesh) == 3);
    CHECK(rig::Write(r) == rig::Write(Bound(p, StrandBones())) && !rig::Write(r).empty());
    auto loose = [&](int v) {
        const double x = r.mesh.vertices[v].x * 300. / r.mesh.width, y = r.mesh.vertices[v].y * 400. / r.mesh.height;
        return Box(x, y, 128.5, 246, 171.5, 304) || Disc(x, y, 280, 380, 18);
    };
    std::vector<rig::BonePose> pose(r.bones.size());
    for (int b = 1; b < 9; ++b) pose[b].rotation = b < 5 ? 12 : -12;
    const auto places = Posed(r, pose);
    auto length = [&](const rig::Place &a, const rig::Place &b) { return std::hypot(((double)a.x - b.x) * r.mesh.width, ((double)a.y - b.y) * r.mesh.height); };
    size_t edges = 0;
    for (size_t t = 0; t < r.mesh.triangles.size(); ++t) {
        const int a = r.mesh.triangles[t], b = r.mesh.triangles[t % 3 == 2 ? t - 2 : t + 1];
        if (!loose(a) || !loose(b)) continue;
        ++edges;
        const rig::Place ra = rig::RestPlace(r.mesh, r.mesh.vertices[a]), rb = rig::RestPlace(r.mesh, r.mesh.vertices[b]);
        CHECK(std::abs(length(places[a], places[b]) / length(ra, rb) - 1) < 0.001);
        CHECK(r.bindings[a].bone == r.bindings[b].bone && r.bindings[a].weight == r.bindings[b].weight);
        CHECK(length(places[a], ra) > 5 * r.mesh.width / 300.);  // it did move
    }
    CHECK(edges > 100);
    // A brush paints on it as on anything else.
    rig::Rig painted = r;
    CHECK(rig::Brush(&painted, {rig::BrushKind::Raise, 0, 0.5, 275 / 400., 0.04, 1}, {}) > 3 && !rig::Write(painted).empty());
}

TEST(RigAtRestIsThePicture) {
    const rig::Rig r = Bound(Shape(300, 400, Strands), StrandBones());
    for (const auto &pose : {std::vector<rig::BonePose>{}, std::vector<rig::BonePose>(r.bones.size())}) {
        const auto places = Posed(r, pose);
        bool same = true;
        for (size_t v = 0; v < places.size(); ++v) {
            const rig::Place rest = rig::RestPlace(r.mesh, r.mesh.vertices[v]);
            same = same && rest.x == places[v].x && rest.y == places[v].y;
        }
        CHECK(same);
    }
}

TEST(RigFringeGoesRoundTheMeshOnly) {
    const rig::Rig r = Bound(Shape(300, 400, Strands), StrandBones());
    const rig::Fringe f = rig::FringeOf(r.mesh);
    CHECK(f.triangles.size() == f.edges.size() * 6 && f.border.size() == f.edges.size());
    const auto posed = Posed(r, {});
    std::vector<rig::Place> twins(f.border.size()), rest(f.border.size());
    rig::PlaceFringe(r.mesh, f, posed.data(), 40, twins.data(), rest.data());
    for (size_t i = 0; i < twins.size(); ++i) {
        const rig::Place at = posed[f.border[i]];
        const double off = std::hypot((twins[i].x - at.x) * r.mesh.width, (twins[i].y - at.y) * r.mesh.height);
        CHECK(off > 39.9 && off < 80.1 && twins[i].x == rest[i].x && twins[i].y == rest[i].y);
    }
    // Every triangle of it lies outside: none of their middles is in the mesh, but where a gap is narrower.
    size_t in = 0;
    for (size_t t = 0; t < f.triangles.size(); t += 3) {
        double x = 0, y = 0, ox, oy;
        for (int k = 0; k < 3; ++k) {
            const uint16_t v = f.triangles[t + k];
            const rig::Place p = v < posed.size() ? posed[v] : twins[v - posed.size()];
            x += p.x / 3, y += p.y / 3;
        }
        in += Follow(r, posed, x, y, &ox, &oy);
    }
    CHECK(in * 4 < f.triangles.size() / 3);
    // A picture that fills its box has none.
    rig::Mesh whole;
    std::wstring why;
    CHECK(rig::BuildMesh(Shape(64, 200, [](double, double) { return true; }), nullptr, nullptr, {}, &whole, &why) && rig::FringeOf(whole).edges.empty());
}

TEST(RigFringeLeavesTheNextStrandAlone) {
    // Two strands with a narrow gap between them, bent apart. Wider than the gap, the fringe of one would show the other's
    // edge, away from it.
    const rig::Rig r = Bound(Shape(300, 400, Strands), StrandBones());
    const rig::Fringe f = rig::FringeOf(r.mesh);
    std::vector<rig::Place> twins(f.border.size()), rest(f.border.size());
    const double width = 250, middle = 149.5 / 300;  // the gap is 123 units wide
    const auto across = [&](const std::vector<rig::Place> &posed) {  // how far it goes past the middle at most, in units
        rig::PlaceFringe(r.mesh, f, posed.data(), width, twins.data(), rest.data());
        double most = 0;
        for (size_t i = 0; i < rest.size(); ++i) {
            const rig::Place at = rig::RestPlace(r.mesh, r.mesh.vertices[f.border[i]]);
            if (at.y < 0.5 || at.y > 0.9 || std::abs(at.x - middle) > 0.02) continue;
            most = std::max(most, (at.x < middle ? rest[i].x - middle : middle - rest[i].x) * r.mesh.width);
        }
        return most;
    };
    std::vector<rig::BonePose> apart(r.bones.size());
    for (int i = 1; i < 5; ++i) apart[i].rotation = 8, apart[i + 4].rotation = -8;
    const double still = across(Posed(r, {})), open = across(Posed(r, apart));
    std::printf("  past the middle of the gap: %.0f units at rest, %.0f apart\n", still, open);
    CHECK(still > 100 && open < 30);  // the next strand begins 61 past it
    // On the outer sides, where nothing is opposite, it is as wide as ever.
    for (size_t i = 0; i < rest.size(); ++i) {
        const rig::Place at = rig::RestPlace(r.mesh, r.mesh.vertices[f.border[i]]);
        if (at.y < 0.5 || at.y > 0.9 || std::abs(at.x - middle) < 0.2) continue;
        CHECK(std::hypot((rest[i].x - at.x) * r.mesh.width, (rest[i].y - at.y) * r.mesh.height) > width - 0.1);
    }
}

TEST(RigFringeHasNoSlivers) {
    // A triangle of the fringe that is far thinner than at rest would read the picture as though it were drawn tiny, and put a
    // dot of some mixed colour where strands part.
    const rig::Rig r = Bound(Shape(300, 400, Strands), StrandBones());
    const rig::Fringe f = rig::FringeOf(r.mesh);
    const size_t inner = r.mesh.vertices.size();
    std::vector<rig::Place> twins(f.border.size()), rest(f.border.size());
    double worst = 0;
    for (int turn = -25; turn <= 25; ++turn) for (const double width : {60.0, 110.0, 250.0}) {
        std::vector<rig::BonePose> pose(r.bones.size());
        for (int i = 1; i < 5; ++i) pose[i].rotation = turn, pose[i + 4].rotation = -turn / 2.0;
        const std::vector<rig::Place> posed = Posed(r, pose);
        rig::PlaceFringe(r.mesh, f, posed.data(), width, twins.data(), rest.data());
        for (size_t t = 0; t < f.triangles.size(); t += 3) {
            double x[3], y[3], u[3], v[3];
            for (int i = 0; i < 3; ++i) {
                const uint16_t n = f.triangles[t + i];
                const rig::Place p = n < inner ? posed[n] : twins[n - inner], q = n < inner ? rig::RestPlace(r.mesh, r.mesh.vertices[n]) : rest[n - inner];
                x[i] = p.x * r.mesh.width, y[i] = p.y * r.mesh.height, u[i] = q.x * r.mesh.width, v[i] = q.y * r.mesh.height;
            }
            const double ax = x[1] - x[0], ay = y[1] - y[0], bx = x[2] - x[0], by = y[2] - y[0], area = ax * by - ay * bx;
            if (std::abs(area) < 1) continue;  // gone, or nothing a pixel could meet
            const double au = u[1] - u[0], av = v[1] - v[0], bu = u[2] - u[0], bv = v[2] - v[0];
            worst = std::max({worst, std::hypot(au * by - bu * ay, av * by - bv * ay) / std::abs(area), std::hypot(bu * ax - au * bx, bv * ax - av * bx) / std::abs(area)});
        }
    }
    std::printf("  the most of the picture a step passes over: %.1f steps\n", worst);
    CHECK(worst > 0.9 && worst < 4.5);
}

TEST(RigStrandsOfOneChainOverlapInOneOrder) {
    // Both strands go with one chain, differently: one strand is in front of the other as a whole, in whatever order the
    // triangles were.
    const auto inOrder = [](const std::function<rig::Binding(bool right)> &bound) {
        rig::Rig r = Bound(Shape(300, 400, Strands), StrandBones());
        for (size_t v = 0; v < r.bindings.size(); ++v) r.bindings[v] = bound(r.mesh.vertices[v].x > 149.5 / 300 * r.mesh.width);
        std::vector<std::array<uint16_t, 3>> all;
        for (size_t t = 0; t < r.mesh.triangles.size(); t += 3) all.push_back({r.mesh.triangles[t], r.mesh.triangles[t + 1], r.mesh.triangles[t + 2]});
        draw::Source source(5);
        for (size_t i = all.size(); i > 1; --i) std::swap(all[i - 1], all[source.Below(i)]);
        for (size_t t = 0; t < all.size(); ++t) std::copy(all[t].begin(), all[t].end(), &r.mesh.triangles[t * 3]);
        const std::vector<uint16_t> order = rig::DrawingOrder(r);
        std::vector<std::array<uint16_t, 3>> again;
        int changes = 0, last = -1;
        for (size_t t = 0; t < order.size(); t += 3) {
            again.push_back({order[t], order[t + 1], order[t + 2]});
            bool hangs = true;
            for (int k = 0; k < 3; ++k) hangs = hangs && r.mesh.vertices[order[t + k]].y > 120 / 400. * r.mesh.height;
            const int right = r.mesh.vertices[order[t]].x > 149.5 / 300 * r.mesh.width;
            if (hangs) changes += last >= 0 && right != last, last = right;
        }
        std::sort(all.begin(), all.end());
        std::sort(again.begin(), again.end());
        return again == all && changes == 1 && last == 1;
    };
    const auto weights = [](int a, double much, int b) {
        rig::Binding w;
        w.bone[0] = (uint8_t)a, w.weight[0] = (uint16_t)(much * rig::kWholeWeight + 0.5);
        w.weight[1] = (uint16_t)(rig::kWholeWeight - w.weight[0]), w.bone[1] = (uint8_t)(w.weight[1] ? b : 0);
        return w;
    };
    // More of the chain, and further along it: bone 0 is the cap, 5 to 8 are the right chain.
    CHECK(inOrder([&](bool right) { return right ? weights(7, 1, 0) : weights(7, 0.6, 0); }));
    CHECK(inOrder([&](bool right) { return right ? weights(8, 0.7, 7) : weights(6, 0.7, 7); }));
}

TEST(RigJointsKeepTheirWidth) {
    // An arm 60 pixels wide in two bones, bent at the elbow: stiff bones and ones that bend all along.
    const auto p = Shape(400, 400, [](double x, double y) { return Box(x, y, 20, 170, 380, 230); });
    for (bool stiff : {true, false})
        for (double angle : {60.0, -60.0, 90.0}) {
            const std::vector<rig::Bone> bones{{L"upper", -1, 0.1, 0.5, 0.5, 0.5, stiff}, {L"lower", 0, 0.5, 0.5, 0.9, 0.5, stiff}};
            const rig::Rig r = Bound(p, bones);
            std::vector<rig::BonePose> pose(2);
            pose[1].rotation = angle;
            const auto places = Posed(r, pose);
            const double unit = r.mesh.width / 400.;
            for (double at : {0.3, 0.4, 0.45, 0.48, 0.5, 0.52, 0.55, 0.6, 0.7}) {
                double ax = 0, ay = 0, bx = 0, by = 0;
                CHECK(Follow(r, places, at, 172 / 400., &ax, &ay) && Follow(r, places, at, 228 / 400., &bx, &by));
                const double width = std::hypot(ax - bx, ay - by) / unit;
                CHECK(width > 56 * 0.95 && width < 56 * 1.06);
            }
            // The hand is where the bone says, the shoulder where it was.
            double x, y;
            CHECK(Follow(r, places, 0.9, 0.5, &x, &y));
            CHECK(std::abs(x / r.mesh.width - (0.5 + 0.4 * std::cos(angle * kPi / 180))) < 0.01);
            CHECK(std::abs(y / r.mesh.height - (0.5 + 0.4 * std::sin(angle * kPi / 180))) < 0.01);
            CHECK(Follow(r, places, 0.1, 0.5, &x, &y) && std::abs(x / r.mesh.width - 0.1) < 0.008 && std::abs(y / r.mesh.height - 0.5) < 0.008);
            // A stiff bone stays straight away from its ends.
            if (stiff) {
                CHECK(Follow(r, places, 0.3, 0.5, &x, &y));
                CHECK(std::abs(y / r.mesh.height - 0.5) < 0.002);
            }
            if (std::abs(angle) < 90)
                for (size_t t = 0; t < r.mesh.triangles.size(); t += 3) {
                    const rig::Place a = places[r.mesh.triangles[t]], b = places[r.mesh.triangles[t + 1]], c = places[r.mesh.triangles[t + 2]];
                    CHECK(stiff || ((double)b.x - a.x) * ((double)c.y - a.y) - ((double)b.y - a.y) * ((double)c.x - a.x) > 0);
                }
        }
}

TEST(RigPosesAreRelativeToTheParent) {
    const auto p = Shape(400, 200, [](double x, double y) { return Box(x, y, 20, 80, 380, 120); });
    const std::vector<rig::Bone> bones{{L"a", -1, 0.1, 0.5, 0.5, 0.5, true}, {L"b", 0, 0.5, 0.5, 0.9, 0.5, true}};
    const rig::Rig r = Bound(p, bones);
    auto at = [&](const std::vector<rig::BonePose> &pose, double x, double y) {
        const auto places = Posed(r, pose);
        std::pair<double, double> out;
        CHECK(Follow(r, places, x, y, &out.first, &out.second));
        return std::make_pair(out.first / r.mesh.width * 400, out.second / r.mesh.height * 200);
    };
    auto close = [](std::pair<double, double> a, double x, double y) { return std::abs(a.first - x) < 0.7 && std::abs(a.second - y) < 0.7; };
    // Turning the parent a quarter carries the child: a turn is round although the box is not square.
    CHECK(close(at({{90}, {}}, 0.8, 0.5), 40, 100 + 280));
    // The child's move is in the turned parent's directions.
    CHECK(close(at({{90}, {0, 0.1, 0}}, 0.8, 0.5), 40, 100 + 280 + 40));
    CHECK(close(at({{0, 0.05, 0.1}, {}}, 0.8, 0.5), 320 + 20, 100 + 20));
    // Scaled along itself the child's far end moves away from its head; across, its edge does.
    CHECK(close(at({{}, {0, 0, 0, 1.5, 1}}, 0.8, 0.5), 200 + 180, 100));
    CHECK(close(at({{}, {0, 0, 0, 1, 1.5}}, 0.8, 0.58), 320, 100 + 24));
    CHECK(close(at({{0, 0, 0, 1.2, 1}, {}}, 0.8, 0.5), 40 + 280 * 1.2, 100));
    // Scaled and turned at once.
    CHECK(close(at({{}, {90, 0, 0, 1.5, 1}}, 0.8, 0.5), 200, 100 + 180));
    // A whole turn counts as one: the joint's surroundings are wound up, the end is back.
    CHECK(close(at({{}, {360}}, 0.8, 0.5), 320, 100));
}

TEST(RigSwayLoopsWithoutASeam) {
    const rig::Rig r = Bound(Shape(300, 400, Strands), StrandBones());
    for (int swings : {1, 3}) {
        rig::Sway sway;
        sway.strength = 20, sway.period = 7.3, sway.swings = swings, sway.irregularity = 1, sway.lean = 5, sway.phase = 0.13;
        auto turns = [&](double time) {
            std::vector<rig::BonePose> pose;
            rig::AddSway(r.bones, 1, sway, time, &pose);
            return pose;
        };
        const auto first = turns(0), again = turns(sway.period), later = turns(sway.period * 5);
        for (size_t b = 0; b < first.size(); ++b) {
            CHECK(first[b].rotation == again[b].rotation && std::abs(first[b].rotation - later[b].rotation) < 1e-9);
            CHECK((first[b].rotation != 0) == (b >= 1 && b <= 4));  // the other strand and the cap stay
        }
        // Speed and its change are the same on both sides of the seam.
        const double d = sway.period * 1e-4;
        for (int b = 1; b <= 4; ++b) {
            auto angle = [&](double t) { return turns(t)[b].rotation; };
            const double before = (angle(sway.period) - angle(sway.period - d)) / d, after = (angle(d) - angle(0)) / d;
            double fastest = 0;
            for (int i = 0; i < 200; ++i) fastest = std::max(fastest, std::abs(angle((i + 1) * sway.period / 200) - angle(i * sway.period / 200)) * 200 / sway.period);
            CHECK(std::abs(before - after) < fastest * 0.01);
        }
    }
}

TEST(RigSwayIsSmallAtTheRootLargeAndLateAtTheTip) {
    auto chain = [](int count) {
        std::vector<rig::BoundBone> b;
        for (int i = 0; i < count; ++i) b.push_back({L"b" + std::to_wstring(i), i - 1, 1000, 1000 + 6000 * i / count, 1000, 1000 + 6000 * (i + 1) / count});
        return b;
    };
    rig::Sway sway;
    sway.strength = 15, sway.period = 4, sway.irregularity = 0;
    // How far each bone is turned altogether, at most and when.
    auto measure = [&](const std::vector<rig::BoundBone> &bones, std::vector<double> *most, std::vector<double> *when) {
        most->assign(bones.size(), 0);
        when->assign(bones.size(), 0);
        for (int i = 0; i < 400; ++i) {
            std::vector<rig::BonePose> pose;
            rig::AddSway(bones, 0, sway, i * sway.period / 400, &pose);
            double sum = 0;
            for (size_t b = 0; b < bones.size(); ++b) {
                sum += pose[b].rotation;
                if (sum > (*most)[b]) (*most)[b] = sum, (*when)[b] = i / 400.;
            }
        }
    };
    std::vector<double> most, when, most8, when8;
    measure(chain(4), &most, &when);
    measure(chain(8), &most8, &when8);
    CHECK(most[0] < 1 && most[3] > 11 && most[3] <= 15);
    for (int b = 1; b < 4; ++b) CHECK(most[b] > most[b - 1] * 1.3 && when[b] > when[b - 1] + 0.05);
    // As many bones again: the places in the middle of the four are between two of the eight.
    for (int b = 0; b < 4; ++b) CHECK(std::abs(most[b] - (most8[b * 2] + most8[b * 2 + 1]) / 2) < 0.3 && std::abs(when[b] - (when8[b * 2] + when8[b * 2 + 1]) / 2) < 0.01);
    // However irregular, never further than it says; and the swings differ.
    sway.irregularity = 1, sway.swings = 4, sway.seed = 3;
    measure(chain(8), &most8, &when8);
    CHECK(most8[7] <= 15 && most8[7] > 5);
    sway.strength = 0, sway.lean = 10;
    measure(chain(8), &most8, &when8);
    CHECK(std::abs(most8[7] - 10 * 15 / 16.) < 1e-9);
}

TEST(RigSwayTurnsNothingOver) {
    const rig::Rig r = Bound(Shape(300, 400, Strands), StrandBones());
    for (int i = 0; i < 40; ++i) {
        std::vector<rig::BonePose> pose;
        rig::Sway sway;
        sway.strength = 35, sway.period = 4;
        rig::AddSway(r.bones, 1, sway, i / 10., &pose);
        sway.phase = 0.2;
        rig::AddSway(r.bones, 5, sway, i / 10., &pose);
        const auto places = Posed(r, pose);
        size_t turned = 0;
        for (size_t t = 0; t < r.mesh.triangles.size(); t += 3) {
            const rig::Place a = places[r.mesh.triangles[t]], b = places[r.mesh.triangles[t + 1]], c = places[r.mesh.triangles[t + 2]];
            turned += ((double)b.x - a.x) * ((double)c.y - a.y) - ((double)b.y - a.y) * ((double)c.x - a.x) <= 0;
        }
        CHECK(turned == 0);
        for (size_t v = 0; v < places.size(); ++v)  // the cap stays where it is, to the last bit
            if (WeightOf(r, v, 0) == 1) CHECK(places[v].x == rig::RestPlace(r.mesh, r.mesh.vertices[v]).x && places[v].y == rig::RestPlace(r.mesh, r.mesh.vertices[v]).y);
    }
}

TEST(RigBrushChangesOneBoneAndKeepsTheSum) {
    const rig::Rig before = Bound(Shape(300, 400, Strands), StrandBones());
    auto whole = [](const rig::Rig &r) {
        bool good = !rig::Write(r).empty();  // which reads it again and checks the weights
        return good;
    };
    rig::Rig r = before;
    rig::BrushDab dab{rig::BrushKind::Raise, 4, 140 / 300., 240 / 400., 0.1, 0.5};
    CHECK(rig::Brush(&r, dab, {}) > 5 && whole(r));
    for (size_t v = 0; v < r.bindings.size(); ++v) {
        const double x = r.mesh.vertices[v].x * 300. / r.mesh.width, off = std::hypot(x - 140, r.mesh.vertices[v].y * 400. / r.mesh.height - 240);
        // The strand beside is nearer than most of what is painted, and is left alone.
        if (x > 149.5 || off > 41) CHECK(r.bindings[v].weight == before.bindings[v].weight && r.bindings[v].bone == before.bindings[v].bone);
        else CHECK(WeightOf(r, v, 4) >= WeightOf(before, v, 4));
    }
    // A locked bone keeps its weight, and a locked bone cannot be painted.
    std::vector<bool> locked(r.bones.size());
    locked[3] = true;
    r = before;
    CHECK(rig::Brush(&r, dab, locked) > 5 && whole(r));
    for (size_t v = 0; v < r.bindings.size(); ++v) CHECK(WeightOf(r, v, 3) == WeightOf(before, v, 3));
    locked[4] = true;
    CHECK(rig::Brush(&r, dab, locked) == 0);
    // Lowered until nothing is left, where nobody else has anything it goes to the parent.
    r = before;
    dab = {rig::BrushKind::Lower, 4, 104 / 300., 372 / 400., 0.1, 1};
    for (int i = 0; i < 40; ++i) rig::Brush(&r, dab, {});
    CHECK(whole(r));
    size_t given = 0;
    for (size_t v = 0; v < r.bindings.size(); ++v)
        if (std::hypot(r.mesh.vertices[v].x * 300. / r.mesh.width - 104, r.mesh.vertices[v].y * 400. / r.mesh.height - 372) < 15) {
            CHECK(WeightOf(r, v, 4) == 0 && WeightOf(r, v, 3) > 0.9);
            ++given;
        }
    CHECK(given > 0);
    // Smoothing brings the neighbours of that edge closer together.
    auto roughness = [](const rig::Rig &x) {
        double sum = 0;
        for (size_t t = 0; t < x.mesh.triangles.size(); t += 3) sum += std::pow(WeightOf(x, x.mesh.triangles[t], 4) - WeightOf(x, x.mesh.triangles[t + 1], 4), 2);
        return sum;
    };
    const double rough = roughness(r);
    for (int i = 0; i < 10; ++i) rig::Brush(&r, {rig::BrushKind::Smooth, 4, 104 / 300., 350 / 400., 0.15, 1}, {});
    CHECK(roughness(r) < rough && whole(r));
    // Any bone anywhere, with any others locked: never more than four at a vertex, and the locked ones exact.
    draw::Source source(5);
    for (int i = 0; i < 600; ++i) {
        const rig::Rig was = r;
        for (size_t b = 0; b < locked.size(); ++b) locked[b] = source.Below(3) == 0;
        rig::Brush(&r, {(rig::BrushKind)source.Below(3), (int)source.Below(9), (double)source.Below(100) / 100, (double)source.Below(100) / 100, 0.2, 0.4}, locked);
        bool kept = true;
        for (size_t v = 0; v < r.bindings.size(); ++v)
            for (int b = 0; b < (int)locked.size(); ++b) kept = kept && (!locked[b] || WeightOf(r, v, b) == WeightOf(was, v, b));
        CHECK(kept && whole(r));
    }
    rig::SortTriangles(&r);
    CHECK(whole(r) && r.mesh.triangles.size() == before.mesh.triangles.size());
}

// Values evened out over a mesh: what changes evenly stays so away from the outline, a corner is rounded over about the
// reach and lifted no higher than what is round it, and a reach of 0 keeps a value as it is.
TEST(RigValuesEvenedOverAMesh) {
    rig::Mesh m;
    std::wstring why;
    CHECK(rig::BuildMesh(Shape(300, 300, [](double, double) { return true; }), nullptr, nullptr, {}, &m, &why));
    const size_t n = m.vertices.size();
    const auto inner = [&](size_t v) { return m.vertices[v].x > 0.25 * m.width && m.vertices[v].x < 0.75 * m.width && m.vertices[v].y > 0.25 * m.height && m.vertices[v].y < 0.75 * m.height; };
    std::vector<double> even(n), corner(n), reach(n, 0.05 * rig::kUnits), none(n, 0);
    for (size_t v = 0; v < n; ++v) {
        even[v] = (double)m.vertices[v].x / m.width;
        corner[v] = std::max(0.0, (double)m.vertices[v].x / m.width - 0.5) * 4;
    }
    const std::vector<double> a = rig::Evened(m, even, reach), b = rig::Evened(m, corner, reach), c = rig::Evened(m, corner, none);
    double off = 0, lifted = 0, low = 1, high = 0;
    for (size_t v = 0; v < n; ++v) {
        if (inner(v)) off = std::max(off, std::abs(a[v] - even[v]));
        const double x = (double)m.vertices[v].x / m.width;
        if (std::abs(x - 0.5) < 0.01) lifted = std::max(lifted, b[v]);
        low = std::min(low, b[v]), high = std::max(high, b[v]);
        CHECK(std::abs(c[v] - corner[v]) < 1e-6);
    }
    std::printf("  an even change moved by %.4f inside; the corner lifted to %.3f, all within %.3f..%.3f\n", off, lifted, low, high);
    CHECK(off < 0.02 && lifted > 0.03 && lifted < 0.2 && low > -1e-9 && high <= 2 + 1e-9);
}

TEST(RigFilesRoundTripAndAreCheckedCompletely) {
    const rig::Rig r = Bound(Shape(300, 400, Strands), StrandBones(), 1.0 / 16);
    const std::vector<uint8_t> file = rig::Write(r);
    const size_t vertices = rig::kHeaderBytes + r.bones.size() * rig::kBoneBytes, triangles = vertices + r.mesh.vertices.size() * rig::kVertexBytes;
    CHECK(file.size() == triangles + r.mesh.triangles.size() * 2 && file.size() <= rig::kMaxBytes);
    rig::Rig back;
    std::wstring why;
    CHECK(rig::Read(file.data(), file.size(), &back, &why));
    rig::Rig held = r;
    held.how = 4;
    const std::vector<uint8_t> other = rig::Write(held);
    CHECK(rig::Read(other.data(), other.size(), &held, &why) && held.how == 4 && back.how == 0);
    CHECK(rig::Write(back) == file && back.bones[2].id == r.bones[2].id && back.bones[0].stiff && !back.bones[1].stiff);

    auto refused = [&](size_t at, std::initializer_list<int> bytes) {
        auto f = file;
        for (int b : bytes) f[at++] = (uint8_t)b;
        return !rig::Read(f.data(), f.size(), nullptr, &why);
    };
    CHECK(refused(0, {'X'}) && refused(4, {2}) && refused(28, {5}));       // magic, version, how it was bound
    CHECK(refused(8, {0, 0}) && refused(12, {0xFF, 0xFF}));                // the box
    CHECK(refused(16, {0}) && refused(16, {65}) && refused(17, {1}));      // bones
    CHECK(refused(20, {0xFF, 0xFF, 0xFF, 0xFF}) && refused(24, {0xFF, 0xFF, 0xFF, 0xFF}));
    const size_t second = rig::kHeaderBytes + rig::kBoneBytes;
    CHECK(refused(second, {0}) && refused(second, {'A'}) && refused(second, {'-'}) && refused(second + 31, {'a'}));
    CHECK(refused(second + 32, {1}) && refused(second + 32, {0xFE, 0xFF, 0xFF, 0xFF}));  // a parent: itself, -2
    CHECK(refused(second + 36, {0xFF, 0xFF, 0xFF, 0x7F}) && refused(second + 52, {2}));
    CHECK(refused(vertices, {0xFF, 0xFF}) && refused(vertices + 4, {200}) && refused(vertices + 8, {0, 0}));
    CHECK(refused(triangles, {0xFF, 0xFF}) && refused(triangles, {file[triangles + 2], file[triangles + 3]}));
    CHECK(refused(triangles, {file[triangles + 2], file[triangles + 3], file[triangles], file[triangles + 1]}));  // the other way round
    for (size_t size : {(size_t)0, (size_t)31, (size_t)32, vertices, file.size() - 1}) CHECK(!rig::Read(file.data(), size, nullptr, &why));
    auto longer = file;
    longer.push_back(0);
    CHECK(!rig::Read(longer.data(), longer.size(), nullptr, &why) && !rig::Read(nullptr, 0, nullptr, &why));

    // What is not a rig is not written.
    rig::Rig bad = r;
    bad.bindings.pop_back();
    CHECK(rig::Write(bad).empty());
    bad = r;
    bad.bindings[0].weight[0] -= 1;
    CHECK(rig::Write(bad).empty());

    // Changed at random: refused, or a rig that is the one file that stands for it.
    draw::Source source(11);
    size_t taken = 0;
    for (int i = 0; i < 20000; ++i) {
        auto f = file;
        for (size_t k = 1 + source.Below(2); k; --k) f[source.Below(2) ? source.Below(vertices) : source.Below(f.size())] = (uint8_t)source.Next();
        if (source.Below(8) == 0) f.resize(source.Below(f.size()));
        rig::Rig x;
        if (!rig::Read(f.data(), f.size(), &x, &why)) continue;
        ++taken;
        CHECK(rig::Write(x) == f);
        for (const rig::Place &p : Posed(x, std::vector<rig::BonePose>(x.bones.size(), {30}))) CHECK(std::isfinite(p.x) && std::isfinite(p.y));
    }
    CHECK(taken > 0 && taken < 15000);
}

namespace {
// The strands' rig with two shapes: the left strand's lower half drawn in towards the middle, and the cap raised.
rig::Rig WithShapes() {
    rig::Rig r = Bound(Shape(300, 400, Strands), StrandBones(), 1.0 / 16);
    rig::Shape in{L"in", {}}, up{L"cap-up", {}};
    for (size_t v = 0; v < r.mesh.vertices.size(); ++v) {
        const double x = (double)r.mesh.vertices[v].x / r.mesh.width * 300, y = (double)r.mesh.vertices[v].y / r.mesh.height * 400;
        if (x < 150 && y > 240) in.moves.push_back({(uint16_t)v, (int16_t)std::lround((y - 240) * 4), -7});
        if (y < 100) up.moves.push_back({(uint16_t)v, 0, -300});
    }
    r.shapes = {in, up};
    return r;
}
}  // namespace

TEST(RigShapesMoveTheVerticesBeforeTheBonesBendThem) {
    const rig::Rig r = WithShapes();
    CHECK(r.shapes[0].moves.size() > 10 && r.shapes[1].moves.size() > 10);
    const size_t n = r.mesh.vertices.size();
    const auto deformed = [&](const std::vector<rig::BonePose> &pose, const std::vector<float> &weights) {
        std::vector<rig::Place> out(n);
        rig::Deform(r, rig::Solve(r, pose), out.data(), weights);
        return out;
    };
    const auto same = [](const std::vector<rig::Place> &a, const std::vector<rig::Place> &b) {
        return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](const rig::Place &p, const rig::Place &q) { return p.x == q.x && p.y == q.y; });
    };
    // At no weight, exactly as without shapes, at rest and posed; and at rest exactly where the vertices rest.
    std::vector<rig::BonePose> pose(r.bones.size());
    const auto rest = deformed(pose, {0, 0});
    CHECK(same(rest, Posed(r, pose)) && same(rest, deformed(pose, {})));
    for (size_t v = 0; v < n; ++v) CHECK(rest[v].x == rig::RestPlace(r.mesh, r.mesh.vertices[v]).x && rest[v].y == rig::RestPlace(r.mesh, r.mesh.vertices[v]).y);
    pose[1].rotation = 25, pose[2].rotation = -10, pose[5].scaleX = 1.3, pose[0].x = 0.05;
    CHECK(same(deformed(pose, {0, 0}), Posed(r, pose)));
    // At rest, a shape moves each vertex by its offsets times its weight; two shapes add up.
    std::vector<rig::BonePose> still(r.bones.size());
    for (const float w : {0.5f, 1.0f}) {
        const auto moved = deformed(still, {w, 0}), both = deformed(still, {w, 1});
        size_t at = 0;
        for (size_t v = 0; v < n; ++v) {
            double dx = 0, dy = 0, upY = 0;
            if (at < r.shapes[0].moves.size() && r.shapes[0].moves[at].vertex == v) dx = r.shapes[0].moves[at].x, dy = r.shapes[0].moves[at].y, ++at;
            for (const auto &m : r.shapes[1].moves) if (m.vertex == v) upY = m.y;
            CHECK(std::abs(moved[v].x * r.mesh.width - (r.mesh.vertices[v].x + w * dx)) < 1e-2);
            CHECK(std::abs(moved[v].y * r.mesh.height - (r.mesh.vertices[v].y + w * dy)) < 1e-2);
            CHECK(std::abs(both[v].y * r.mesh.height - (r.mesh.vertices[v].y + w * dy + upY)) < 1e-2);
        }
    }
    // Posed, each vertex is where the bones take it from where the shapes put it: as in a rig whose mesh rests there.
    const auto motions = rig::Solve(r, pose);
    rig::Rig moved = r;
    moved.shapes.clear();
    for (const rig::Shape &shape : r.shapes)
        for (const auto &m : shape.moves) moved.mesh.vertices[m.vertex].x += m.x, moved.mesh.vertices[m.vertex].y += m.y;
    std::vector<rig::Place> out(n), expected(n);
    rig::Deform(r, motions, out.data(), {1, 1});
    rig::Deform(moved, motions, expected.data());
    const auto unshaped = Posed(r, pose);
    size_t apart = 0;
    for (size_t v = 0; v < n; ++v) {
        CHECK(std::abs(out[v].x - expected[v].x) < 1e-6 && std::abs(out[v].y - expected[v].y) < 1e-6);
        apart += std::abs(out[v].x - unshaped[v].x) > 1e-3;
    }
    CHECK(apart >= r.shapes[0].moves.size() / 2);
    // Weights for fewer shapes than the rig has weigh those; more are left alone.
    CHECK(same(deformed(still, {1}), deformed(still, {1, 0})) && same(deformed(still, {0, 0, 1}), rest));
}

TEST(RigShapesRoundTripAndAreCheckedCompletely) {
    const rig::Rig r = WithShapes();
    rig::Rig plain = r;
    plain.shapes.clear();
    const std::vector<uint8_t> without = rig::Write(plain), file = rig::Write(r);
    // Without shapes the file is the version 1 it always was; with them, version 2 and the shapes after the triangles.
    const size_t shapes = rig::kHeaderBytes + r.bones.size() * rig::kBoneBytes + r.mesh.vertices.size() * rig::kVertexBytes + r.mesh.triangles.size() * 2;
    CHECK(without.size() == shapes && without[4] == 1 && file[4] == 2 && file.size() <= rig::kMaxBytes);
    CHECK(file.size() == shapes + 4 + 2 * rig::kShapeBytes + (r.shapes[0].moves.size() + r.shapes[1].moves.size()) * rig::kMoveBytes);
    CHECK(std::equal(without.begin() + 8, without.end(), file.begin() + 8));
    rig::Rig back;
    std::wstring why;
    CHECK(rig::Read(file.data(), file.size(), &back, &why) && rig::Write(back) == file);
    CHECK(back.shapes.size() == 2 && back.shapes[1].id == L"cap-up" && back.shapes[0].moves.size() == r.shapes[0].moves.size());
    CHECK(back.shapes[0].moves[3].vertex == r.shapes[0].moves[3].vertex && back.shapes[0].moves[3].x == r.shapes[0].moves[3].x &&
          back.shapes[0].moves[3].y == -7 && back.shapes[1].moves[0].y == -300);
    // A shape may move nothing yet: one just made.
    rig::Rig empty = r;
    empty.shapes.push_back({L"later", {}});
    const auto withEmpty = rig::Write(empty);
    CHECK(!withEmpty.empty() && rig::Read(withEmpty.data(), withEmpty.size(), &back, &why) && back.shapes[2].moves.empty());

    auto refused = [&](size_t at, std::initializer_list<int> bytes) {
        auto f = file;
        for (int b : bytes) f[at++] = (uint8_t)b;
        return !rig::Read(f.data(), f.size(), nullptr, &why);
    };
    const size_t first = shapes + 4, moves = first + rig::kShapeBytes, second = moves + r.shapes[0].moves.size() * rig::kMoveBytes;
    CHECK(refused(4, {1}) && refused(4, {3}));                                              // a version with or without them
    CHECK(refused(shapes, {0}) && refused(shapes, {1}) && refused(shapes, {17}) && refused(shapes + 3, {1}));  // how many
    CHECK(refused(first, {0}) && refused(first, {'A'}) && refused(first, {'-'}) && refused(first + 31, {'a'}));  // ids
    CHECK(refused(second, {'i', 'n', 0, 0, 0, 0}));                                         // one id twice
    const int more = (int)r.shapes[0].moves.size() + 1;
    CHECK(refused(first + 32, {0xFF, 0xFF, 0, 0}) && refused(first + 32, {more & 0xFF, more >> 8}));  // moves: more than vertices, more than written
    CHECK(refused(moves, {0xFF, 0xFF}) && refused(moves + rig::kMoveBytes, {file[moves], file[moves + 1]}));  // a vertex: none, not increasing
    CHECK(refused(moves + 2, {0, 0, 0, 0}));                                                // a move of nothing
    CHECK(refused(moves + 2, {0x00, 0x40}) && refused(moves + 4, {0x00, 0x80}));             // further than the box
    CHECK(!refused(moves + 2, {0xFF, 0x3F}) && !refused(moves + 4, {0x01, 0xC0}));           // as far as the box
    for (size_t size : {shapes, shapes + 3, first + 10, moves + 1, file.size() - 1}) CHECK(!rig::Read(file.data(), size, nullptr, &why));
    auto longer = file;
    longer.push_back(0);
    CHECK(!rig::Read(longer.data(), longer.size(), nullptr, &why));

    // What is not a rig is not written.
    rig::Rig bad = r;
    bad.shapes[0].moves[1].vertex = bad.shapes[0].moves[0].vertex;
    CHECK(rig::Write(bad).empty());
    bad = r;
    bad.shapes[1].id = L"in";
    CHECK(rig::Write(bad).empty());
    bad = r;
    bad.shapes.resize(rig::kMaxShapes + 1, {L"x", {}});
    CHECK(rig::Write(bad).empty());
    bad = r;
    bad.shapes[0].moves[0].x = bad.shapes[0].moves[0].y = 0;
    CHECK(rig::Write(bad).empty());

    // Changed at random where the shapes are: refused, or a rig that is the one file that stands for it.
    draw::Source source(12);
    size_t taken = 0;
    for (int i = 0; i < 20000; ++i) {
        auto f = file;
        for (size_t k = 1 + source.Below(2); k; --k) f[shapes + source.Below(f.size() - shapes)] = (uint8_t)source.Next();
        if (source.Below(8) == 0) f.resize(shapes + source.Below(f.size() - shapes));
        rig::Rig x;
        if (!rig::Read(f.data(), f.size(), &x, &why)) continue;
        ++taken;
        CHECK(rig::Write(x) == f);
        std::vector<rig::Place> out(x.mesh.vertices.size());
        rig::Deform(x, rig::Solve(x, std::vector<rig::BonePose>(x.bones.size(), {30})), out.data(), std::vector<float>(x.shapes.size(), 1));
        for (const rig::Place &p : out) CHECK(std::isfinite(p.x) && std::isfinite(p.y));
    }
    std::printf("  %zu of 20000 changed files taken\n", taken);
    CHECK(taken > 0 && taken < 15000);
}

// Where a mask asks for it, the mesh's points lie closer together, and nowhere else: a face is made finer about its eyes
// while the hair round it keeps the mesh it had. The same picture and masks make the same mesh every time, and a mask
// that asks for nothing makes the mesh there is without one.
TEST(RigMeshIsFinerWhereAMaskSaysSo) {
    const auto p = Shape(400, 300, [](double x, double y) { return Box(x, y, 20, 20, 380, 280); });
    const auto eye = [](double x, double y) { return Disc(x, y, 120, 120, 40); };
    const auto finer = Shape(200, 150, [&](double x, double y) { return eye(x * 2, y * 2); });
    const auto none = Shape(200, 150, [](double, double) { return false; });
    const auto made = [&](const scenedraft::Pixels *mask) {
        rig::MeshOptions options;
        options.finer = mask;
        rig::Mesh m;
        std::wstring why;
        CHECK(rig::BuildMesh(p, nullptr, nullptr, options, &m, &why));
        return m;
    };
    const auto same = [](const rig::Mesh &a, const rig::Mesh &b) {
        return a.width == b.width && a.height == b.height && a.triangles == b.triangles &&
               std::equal(a.vertices.begin(), a.vertices.end(), b.vertices.begin(), b.vertices.end(), [](const rig::Vertex &u, const rig::Vertex &v) { return u.x == v.x && u.y == v.y; });
    };
    const rig::Mesh plain = made(nullptr), fine = made(&finer);
    CHECK(same(plain, made(nullptr)) && same(fine, made(&finer)) && same(plain, made(&none)));
    CheckMesh(p, fine);
    const auto count = [](const rig::Mesh &m, const std::function<bool(double, double)> &in) {
        int n = 0;
        for (const rig::Vertex &v : m.vertices) n += in(v.x * 400. / m.width, v.y * 300. / m.height);
        return n;
    };
    const auto far = [](double x, double y) { return Box(x, y, 260, 60, 370, 270); };
    const int inside = count(plain, eye), insideFine = count(fine, eye), away = count(plain, far), awayFine = count(fine, far);
    std::printf("  in the painted disc %d vertices, %d made finer; far from it %d, %d\n", inside, insideFine, away, awayFine);
    CHECK(insideFine > inside * 8 && std::abs(awayFine - away) * 10 <= away);
    // Not a mask: refused.
    rig::MeshOptions options;
    const scenedraft::Pixels color{scenedraft::Format::Color, 2, 2, std::vector<uint8_t>(16)};
    options.finer = &color;
    rig::Mesh m;
    std::wstring why;
    CHECK(!rig::BuildMesh(p, nullptr, nullptr, options, &m, &why) && !why.empty());
}

// A place that is no number is taken as the beginning of the side, and one past either end as that end.
TEST(RigEdgesAreReadWhateverThePlace) {
    rig::Edges e;
    for (int side = 0; side < 4; ++side)
        for (int i = 0; i < rig::Edges::kPlaces; ++i) e.sides[side][i] = (uint8_t)i;
    const double infinity = std::numeric_limits<double>::infinity();
    for (int side = 0; side < 4; ++side) {
        CHECK(e.At(side, std::numeric_limits<double>::quiet_NaN()) == 0);
        CHECK(e.At(side, -infinity) == 0 && e.At(side, infinity) == 1);
        CHECK(e.At(side, -5) == 0 && e.At(side, 5) == 1 && std::abs(e.At(side, .5) - .5) < .01);
    }
}
