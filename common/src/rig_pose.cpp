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

void Deform(const Rig &rig, const std::vector<BoneMotion> &motions, Place *out, const std::vector<float> &shapes) {
    const float width = (float)rig.mesh.width, height = (float)rig.mesh.height;
    constexpr float kPart = 1.0f / (float)kWholeWeight;
    // Where the shapes put each vertex, in units, before the bones bend it. Only shapes that are there at all
    // move anything, so a rig none of whose shapes is weighed is bent exactly as one without shapes.
    std::vector<float> shaped;
    bool anyShape = false;
    for (size_t s = 0; s < shapes.size() && s < rig.shapes.size(); ++s) {
        const float w = shapes[s];
        if (w == 0 || rig.shapes[s].moves.empty()) continue;
        if (!anyShape) {
            shaped.resize(rig.mesh.vertices.size() * 2);
            for (size_t v = 0; v < rig.mesh.vertices.size(); ++v) shaped[2 * v] = rig.mesh.vertices[v].x, shaped[2 * v + 1] = rig.mesh.vertices[v].y;
            anyShape = true;
        }
        for (const Shape::Move &m : rig.shapes[s].moves) shaped[2 * m.vertex] += w * m.x, shaped[2 * m.vertex + 1] += w * m.y;
    }
    for (size_t v = 0; v < rig.bindings.size(); ++v) {
        const Binding &b = rig.bindings[v];
        const float x = anyShape ? shaped[2 * v] : rig.mesh.vertices[v].x, y = anyShape ? shaped[2 * v + 1] : rig.mesh.vertices[v].y;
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

// Fills in how wide the fringe can be. Only what lies opposite counts: walls that face each other.
void MakeRoom(const Mesh &mesh, Fringe *fringe) {
    static constexpr float kFar = 256;  // units: further apart nothing is looked for
    struct Wall {
        float x, y, dx, dy, long2, outX, outY;
        uint16_t from, to;  // places in `border`
    };
    const auto at = [&](uint16_t k) { return mesh.vertices[fringe->border[k]]; };
    fringe->room.assign(fringe->border.size(), {});
    const int across = mesh.width / (int)kFar + 1, down = mesh.height / (int)kFar + 1;
    std::vector<std::vector<uint32_t>> cells((size_t)across * down);
    std::vector<Wall> walls;
    const auto cell = [](float v, int count) { return std::clamp((int)(v / kFar), 0, count - 1); };
    for (const auto &e : fringe->edges) {
        const Vertex a = at(e[0]), b = at(e[1]);
        const float dx = (float)b.x - a.x, dy = (float)b.y - a.y, long2 = dx * dx + dy * dy, part = 1 / std::sqrt(long2);
        const int left = cell(std::min(a.x, b.x), across), right = cell(std::max(a.x, b.x), across);
        const int top = cell(std::min(a.y, b.y), down), bottom = cell(std::max(a.y, b.y), down);
        // No mesh made here has an edge as long as that; a file may, by the thousand.
        if ((right - left + 1) * (bottom - top + 1) <= 64)
            for (int y = top; y <= bottom; ++y)
                for (int x = left; x <= right; ++x) cells[(size_t)y * across + x].push_back((uint32_t)walls.size());
        walls.push_back({(float)a.x, (float)a.y, dx, dy, long2, dy * part, -dx * part, e[0], e[1]});
    }
    const auto out = [&](uint16_t k) { return Place{fringe->outward[k].x * mesh.width, fringe->outward[k].y * mesh.height}; };
    // Where two walls that face each other meet, there is nothing between them yet.
    std::vector<std::vector<uint32_t>> starting(fringe->border.size());
    for (uint32_t i = 0; i < (uint32_t)walls.size(); ++i) starting[walls[i].from].push_back(i);
    for (const Wall &w : walls)
        for (const uint32_t i : starting[w.to]) {
            const Wall &next = walls[i];
            if (w.outX * next.outX + w.outY * next.outY < 0 && next.dx * w.outX + next.dy * w.outY > 0)
                fringe->room[w.to] = {0, std::hypot(w.x - next.x - next.dx, w.y - next.y - next.dy), w.from, next.to, next.to, 0};
        }
    struct Facing {
        Fringe::Room room;
        float outX, outY;
    };
    std::vector<Facing> facing;
    for (uint16_t k = 0; k < (uint16_t)fringe->border.size(); ++k) {
        const Vertex v = at(k);
        const Place way = out(k);
        const float reach = std::max(1.0f, std::hypot(way.x, way.y));
        Facing nearest{{}, 0, 0};
        nearest.room.apart = kFar + 1;
        for (int y = cell((float)v.y - kFar, down); y <= cell((float)v.y + kFar, down); ++y)
            for (int x = cell((float)v.x - kFar, across); x <= cell((float)v.x + kFar, across); ++x)
                for (const uint32_t i : cells[(size_t)y * across + x]) {
                    const Wall &w = walls[i];
                    if (w.from == k || w.to == k || way.x * w.outX + way.y * w.outY >= 0) continue;
                    const float fx = v.x - w.x, fy = v.y - w.y, off = fx * w.outX + fy * w.outY;
                    if (off < -1 || off > kFar) continue;
                    const float part = std::clamp((fx * w.dx + fy * w.dy) / w.long2, 0.0f, 1.0f);
                    const float tx = w.x + part * w.dx - v.x, ty = w.y + part * w.dy - v.y, apart = std::hypot(tx, ty);
                    if (apart > kFar || (apart > 1 && tx * way.x + ty * way.y <= 0)) continue;
                    const Fringe::Room room{apart / 2 / reach, apart, k, w.from, w.to, part};
                    if (room.wide < fringe->room[k].wide) fringe->room[k] = room;
                    if (apart < nearest.room.apart) nearest = {room, w.outX, w.outY};
                }
        if (nearest.room.part > 0 && nearest.room.part < 1) facing.push_back(nearest);
    }
    // Between its ends a wall can have something nearer than at either.
    for (const Facing &f : facing) {
        const auto off = [&](uint16_t k) { return std::max(0.0f, out(k).x * f.outX + out(k).y * f.outY); };
        Fringe::Room &from = fringe->room[f.room.from], &to = fringe->room[f.room.to];
        const float offFrom = off(f.room.from), offTo = off(f.room.to), part = f.room.part, most = f.room.apart / 2;
        const float a = from.wide * offFrom, b = to.wide * offTo;
        if ((1 - part) * a + part * b <= most) continue;
        // The wider end gives way, as far as it must.
        const auto narrow = [&](Fringe::Room *room, float wide) {
            *room = f.room;
            room->wide = wide;
        };
        if (a > most) narrow(&from, (b > most ? most : (most - part * b) / (1 - part)) / offFrom);
        if (b > most) narrow(&to, (a > most ? most : (most - (1 - part) * a) / part) / offTo);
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
    MakeRoom(mesh, &out);
    return out;
}

void PlaceFringe(const Mesh &mesh, const Fringe &fringe, const Place *posed, double width, Place *twins, Place *atRest) {
    const float seam = (float)width, w = (float)mesh.width, h = (float)mesh.height;
    // As wide as ever while what lies opposite is where it was, so that nothing is missing between; narrow once that has
    // moved by a quarter of the seam's width, at the vertex or near it along the border: wide at one and narrow at the next
    // is a spike. Nearer counts as well: its edge is then no longer where the fringe would show it either.
    std::vector<float> moved(fringe.border.size(), 0);
    for (size_t k = 0; k < moved.size(); ++k) {
        const Fringe::Room &room = fringe.room[k];
        if (room.wide >= seam) continue;
        const Place of = posed[fringe.border[room.of]], a = posed[fringe.border[room.from]], b = posed[fringe.border[room.to]];
        const float apart = std::hypot((a.x + (b.x - a.x) * room.part - of.x) * w, (a.y + (b.y - a.y) * room.part - of.y) * h);
        moved[k] = std::min(std::abs(apart - room.apart) / (seam / 4), 1.0f);
    }
    for (int round = 0; round < 2; ++round) {
        const std::vector<float> was = moved;
        for (const auto &e : fringe.edges) moved[e[0]] = std::max(moved[e[0]], was[e[1]]), moved[e[1]] = std::max(moved[e[1]], was[e[0]]);
    }
    Outward(mesh, fringe, [&](uint16_t v) { return posed[v]; }, [&](size_t k, Place way) {
        const float wide = seam - std::max(0.0f, seam - fringe.room[k].wide) * moved[k];
        const Place at = posed[fringe.border[k]], rest = RestPlace(mesh, mesh.vertices[fringe.border[k]]), still = fringe.outward[k];
        twins[k] = {at.x + way.x * wide, at.y + way.y * wide};
        atRest[k] = {rest.x + still.x * wide, rest.y + still.y * wide};
    });
    // At the inner end of a notch that changes its shape, a triangle can become a sliver that it was not at rest. It may cover
    // a single pixel, and for that the picture would be read as though it were drawn tiny: one dot in the colour of all that is
    // around. The twin there goes back onto its vertex, and the triangle is gone. So does one far thinner at rest than its twin is out,
    // once its place has moved: what holds a layer at the picture's sides bends it further than is known here.
    static constexpr float kSqueezed = 3;
    const auto sliver = [&](Place a, Place b, Place c, Place restA, Place restB, Place restC, float out) {
        const float bx = (b.x - a.x) * w, by = (b.y - a.y) * h, cx = (c.x - a.x) * w, cy = (c.y - a.y) * h;
        const float ox = (restB.x - restA.x) * w, oy = (restB.y - restA.y) * h, qx = (restC.x - restA.x) * w, qy = (restC.y - restA.y) * h;
        const float xx = ox * cy - qx * by, xy = oy * cy - qy * by, yx = qx * bx - ox * cx, yy = qy * bx - oy * cx;
        const float area = bx * cy - by * cx, restArea = ox * qy - oy * qx, dx = (a.x - restA.x) * w, dy = (a.y - restA.y) * h;
        const float longest = std::max({ox * ox + oy * oy, qx * qx + qy * qy, (qx - ox) * (qx - ox) + (qy - oy) * (qy - oy)});
        if (restArea * restArea < out * out / 16 * longest && dx * dx + dy * dy > seam * seam / 16) return true;
        return xx * xx + xy * xy + yx * yx + yy * yy > 2 * kSqueezed * kSqueezed * area * area;
    };
    const auto off = [&](Place a, Place b) { return std::hypot((a.x - b.x) * w, (a.y - b.y) * h); };
    for (const auto &e : fringe.edges) {
        const uint16_t v = fringe.border[e[0]], u = fringe.border[e[1]];
        const Place a = posed[v], b = posed[u], restA = RestPlace(mesh, mesh.vertices[v]), restB = RestPlace(mesh, mesh.vertices[u]);
        if (sliver(a, twins[e[0]], twins[e[1]], restA, atRest[e[0]], atRest[e[1]], off(restA, atRest[e[0]]))) twins[e[0]] = a, atRest[e[0]] = restA;
        if (sliver(a, twins[e[1]], b, restA, atRest[e[1]], restB, off(restB, atRest[e[1]]))) twins[e[1]] = b, atRest[e[1]] = restB;
    }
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
