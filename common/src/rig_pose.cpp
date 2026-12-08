// Where a rig's vertices are for a pose of its bones, and the pose of a sway (animelogon/rig.h).
#include <algorithm>
#include <array>
#include <cmath>
#include <set>
#include <utility>
#include <vector>

#include "animelogon/draw.h"
#include "animelogon/rig.h"

namespace animelogon::rig {
namespace {

constexpr double kPi = 3.14159265358979323846;

// x' = a x + b y + e, y' = c x + d y + f
struct Affine {
    double a = 1, b = 0, c = 0, d = 1, e = 0, f = 0;
};
// First q, then p.
Affine operator*(const Affine &p, const Affine &q) {
    return {p.a * q.a + p.b * q.c, p.a * q.b + p.b * q.d, p.c * q.a + p.d * q.c, p.c * q.b + p.d * q.d,
            p.a * q.e + p.b * q.f + p.e, p.c * q.e + p.d * q.f + p.f};
}

}  // namespace

std::vector<BoneMotion> Solve(const Rig &rig, const std::vector<BonePose> &pose) {
    const size_t n = rig.bones.size();
    std::vector<BoneMotion> out(n);
    std::vector<Affine> whole(n);     // what each bone does to the places it holds
    std::vector<double> turned(n, 0);  // its turn with all its parents', in radians
    for (size_t i = 0; i < n; ++i) {
        const BoundBone &b = rig.bones[i];
        const BonePose p = i < pose.size() ? pose[i] : BonePose{};
        const double hx = b.headX, hy = b.headY, angle = p.rotation * kPi / 180, cs = std::cos(angle), sn = std::sin(angle);
        // The scale, in the bone's own directions.
        double ux = b.tailX - b.headX, uy = b.tailY - b.headY;
        const double length = std::sqrt(ux * ux + uy * uy);
        ux /= length, uy /= length;
        const double along = p.scaleX - 1, across = p.scaleY - 1;
        const double sa = 1 + along * ux * ux + across * uy * uy, sb = (along - across) * ux * uy, sd = 1 + along * uy * uy + across * ux * ux;
        Affine own{cs * sa - sn * sb, cs * sb - sn * sd, sn * sa + cs * sb, sn * sb + cs * sd, 0, 0};
        own.e = hx - own.a * hx - own.b * hy + p.x * rig.mesh.width;
        own.f = hy - own.c * hx - own.d * hy + p.y * rig.mesh.height;
        whole[i] = own;
        turned[i] = angle;
        if (b.parent >= 0) {
            whole[i] = whole[b.parent] * own;
            turned[i] += turned[b.parent];
        }
        // Taken apart into a stretch around the head at rest and then a turn and a move.
        const Affine &m = whole[i];
        const double c = std::cos(turned[i]), s = std::sin(turned[i]);
        BoneMotion &o = out[i];
        o.stretch[0] = (float)(c * m.a + s * m.c - 1);
        o.stretch[1] = (float)(c * m.b + s * m.d);
        o.stretch[2] = (float)(c * m.c - s * m.a);
        o.stretch[3] = (float)(c * m.d - s * m.b - 1);
        o.head[0] = (float)hx, o.head[1] = (float)hy;
        const double tx = m.a * hx + m.b * hy + m.e - (c * hx - s * hy), ty = m.c * hx + m.d * hy + m.f - (s * hx + c * hy);
        const double r = std::cos(turned[i] / 2), z = std::sin(turned[i] / 2);
        o.real[0] = (float)r, o.real[1] = (float)z;
        o.dual[0] = (float)(0.5 * (r * tx + z * ty)), o.dual[1] = (float)(0.5 * (r * ty - z * tx));
    }
    return out;
}

void Deform(const Rig &rig, const std::vector<BoneMotion> &motions, Place *out) {
    const float width = (float)rig.mesh.width, height = (float)rig.mesh.height;
    constexpr float kPart = 1.0f / (float)kWholeWeight;
    for (size_t v = 0; v < rig.bindings.size(); ++v) {
        const Binding &b = rig.bindings[v];
        const float x = rig.mesh.vertices[v].x, y = rig.mesh.vertices[v].y;
        float ux = x, uy = y, r = 0, z = 0, dx = 0, dy = 0;
        for (int i = 0; i < kWeights && b.weight[i]; ++i) {
            const BoneMotion &m = motions[b.bone[i]];
            const float w = b.weight[i] * kPart, fx = x - m.head[0], fy = y - m.head[1];
            ux += w * (m.stretch[0] * fx + m.stretch[1] * fy);
            uy += w * (m.stretch[2] * fx + m.stretch[3] * fy);
            r += w * m.real[0], z += w * m.real[1];
            dx += w * m.dual[0], dy += w * m.dual[1];
        }
        float n = r * r + z * z;
        if (n < 1e-4f) {  // turns that cancel out, a whole turn apart: the strongest bone alone
            const BoneMotion &m = motions[b.bone[0]];
            r = m.real[0], z = m.real[1], dx = m.dual[0], dy = m.dual[1], n = 1;
        }
        const float c = (r * r - z * z) / n, s = 2 * r * z / n;
        out[v].x = (c * ux - s * uy + 2 * (r * dx - z * dy) / n) / width;
        out[v].y = (s * ux + c * uy + 2 * (r * dy + z * dx) / n) / height;
    }
}

Place Moved(const Mesh &mesh, const BoneMotion &m, double x, double y) {
    const double fx = x - m.head[0], fy = y - m.head[1], r = m.real[0], z = m.real[1], c = r * r - z * z, s = 2 * r * z;
    const double ux = x + m.stretch[0] * fx + m.stretch[1] * fy, uy = y + m.stretch[2] * fx + m.stretch[3] * fy;
    return {(float)((c * ux - s * uy + 2 * (r * m.dual[0] - z * m.dual[1])) / mesh.width),
            (float)((s * ux + c * uy + 2 * (r * m.dual[1] + z * m.dual[0])) / mesh.height)};
}

namespace {
// Out from each corner of the border by the sum of its edges' outward directions, as long as keeps the seam's
// width on either side of it, and at most twice that at a sharp one.
template <typename At, typename To>
void Outward(const Mesh &mesh, const Fringe &fringe, At at, To to) {
    struct Way {
        float x = 0, y = 0, edges = 0;
    };
    const float w = (float)mesh.width, h = (float)mesh.height;
    std::vector<Way> ways(fringe.border.size());
    for (const auto &e : fringe.edges) {
        const Place a = at(fringe.border[e[0]]), b = at(fringe.border[e[1]]);
        const float dx = (b.x - a.x) * w, dy = (b.y - a.y) * h, square = dx * dx + dy * dy;
        if (!(square > 1e-6f)) continue;
        const float part = 1 / std::sqrt(square);
        for (uint16_t k : e) ways[k].x += dy * part, ways[k].y -= dx * part, ways[k].edges += 1;
    }
    for (size_t k = 0; k < ways.size(); ++k) {
        const Way &o = ways[k];
        const float square = o.x * o.x + o.y * o.y;
        const float reach = square > 1e-6f ? std::min(o.edges / square, 2 / std::sqrt(square)) : 0;
        to(k, Place{o.x * reach / w, o.y * reach / h});
    }
}
}  // namespace

Fringe FringeOf(const Mesh &mesh) {
    std::set<std::pair<uint16_t, uint16_t>> sides;
    for (size_t t = 0; t + 2 < mesh.triangles.size(); t += 3)
        for (int i = 0; i < 3; ++i) sides.insert({mesh.triangles[t + i], mesh.triangles[t + (i + 1) % 3]});
    Fringe out;
    std::vector<int> place(mesh.vertices.size(), -1);
    auto twin = [&](uint16_t v) {
        if (place[v] < 0) {
            place[v] = (int)out.border.size();
            out.border.push_back(v);
        }
        return (uint16_t)place[v];
    };
    for (const auto &[a, b] : sides) {
        if (sides.count({b, a})) continue;
        const Vertex p = mesh.vertices[a], q = mesh.vertices[b];
        if ((p.x == q.x && (p.x == 0 || p.x == mesh.width)) || (p.y == q.y && (p.y == 0 || p.y == mesh.height))) continue;
        out.edges.push_back({twin(a), twin(b)});
    }
    for (const auto &e : out.edges) {
        const uint16_t a = out.border[e[0]], b = out.border[e[1]];
        const uint16_t outA = (uint16_t)(mesh.vertices.size() + e[0]), outB = (uint16_t)(mesh.vertices.size() + e[1]);
        out.triangles.insert(out.triangles.end(), {a, outA, outB, a, outB, b});
    }
    out.outward.resize(out.border.size());
    Outward(mesh, out, [&](uint16_t v) { return RestPlace(mesh, mesh.vertices[v]); }, [&](size_t k, Place way) { out.outward[k] = way; });
    return out;
}

void PlaceFringe(const Mesh &mesh, const Fringe &fringe, const Place *posed, double width, Place *twins, Place *atRest) {
    const float wide = (float)width;
    Outward(mesh, fringe, [&](uint16_t v) { return posed[v]; }, [&](size_t k, Place way) {
        const Place at = posed[fringe.border[k]], rest = RestPlace(mesh, mesh.vertices[fringe.border[k]]), still = fringe.outward[k];
        twins[k] = {at.x + way.x * wide, at.y + way.y * wide};
        atRest[k] = {rest.x + still.x * wide, rest.y + still.y * wide};
    });
}

void AddSway(const std::vector<BoundBone> &bones, int root, const Sway &sway, double time, std::vector<BonePose> *pose) {
    const int n = (int)bones.size();
    if (root < 0 || root >= n) return;
    if ((int)pose->size() < n) pose->resize(n);

    // How far down the strand each bone begins, along the bones; -1 for those that do not hang from the root.
    std::vector<double> start(n, -1), middle(n, 0);
    double longest = 0;
    for (int b = root; b < n; ++b) {
        const int p = bones[b].parent;
        if (b != root && (p < 0 || start[p] < 0)) continue;
        start[b] = 0;
        if (b != root) start[b] = start[p] + std::hypot(bones[b].headX - bones[p].headX, bones[b].headY - bones[p].headY);
        const double length = std::hypot(bones[b].tailX - bones[b].headX, bones[b].tailY - bones[b].headY);
        middle[b] = start[b] + length / 2;
        longest = std::max(longest, start[b] + length);
    }

    // The swing itself and the waves that make it uneven. Each goes a whole number of times into the
    // period, so all of it repeats there exactly. With one swing a period the others are quicker; with
    // several, slower and quicker neighbours make one swing larger than the next.
    struct Wave {
        int times;
        double size, offset;
    };
    const int swings = std::clamp(sway.swings, 1, 64);
    const double uneven = std::clamp(sway.irregularity, 0.0, 1.0);
    draw::Source source(0x5357415921ull ^ ((uint64_t)sway.seed << 20));
    auto any = [&] { return (double)source.Below(4096) / 4096; };
    std::array<Wave, 4> waves{{{swings, 1, 0}, {}, {}, {}}};
    if (swings == 1) {
        waves[1] = {2, uneven * 0.5, any()};
        waves[2] = {3, uneven * 0.3, any()};
        waves[3] = {5, uneven * 0.1, any()};
    } else {
        waves[1] = {swings - 1, uneven * 0.5, any()};
        waves[2] = {swings + 1, uneven * 0.4, any()};
        waves[3] = {swings * 2 + 1, uneven * 0.2, any()};
    }
    double most = 0;
    for (const Wave &w : waves) most += w.size;

    double now = sway.period > 0 ? time / sway.period : 0;
    now -= std::floor(now);
    // How far the strand is turned from its rest at a place: not from bone to bone, but altogether, so
    // that the number of bones makes no difference.
    auto turn = [&](double s) {
        double sum = 0;
        for (const Wave &w : waves) {
            // Later further down, by the same time for every wave: they run down the strand together.
            const double behind = (double)w.times / swings * (sway.lag * s - sway.phase);
            double size = w.size;
            if (w.times > swings) size *= s;  // quick movements are the loose end's
            // The whole turns are taken off first, so that the sine of a long time is as exact as any.
            double x = w.times * now - behind + w.offset;
            x -= std::floor(x);
            sum += size * std::sin(2 * kPi * x);
        }
        return sway.strength * s * std::sqrt(s) * sum / most + sway.lean * s;
    };
    for (int b = root; b < n; ++b) {
        if (start[b] < 0) continue;
        const double above = b == root ? 0 : turn(middle[bones[b].parent] / longest);
        (*pose)[b].rotation += turn(middle[b] / longest) - above;
    }
}

}  // namespace animelogon::rig
