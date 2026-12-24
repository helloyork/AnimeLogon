// What lies on a rig's mesh and goes with it (animelogon/rig.h).
#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>
#include <utility>
#include <vector>

#include "animelogon/rig.h"

namespace animelogon::rig {
namespace {

// No more triangles than this are gone through one by one.
constexpr int kLeaf = 4;

double Away(double v, double low, double high) { return v < low ? low - v : v > high ? v - high : 0; }

}  // namespace

// The triangles in a tree of boxes, each halved along its longer side, so that a place is told from all but a few of them
// at once, inside the mesh and beyond it.
Surface::Surface(std::shared_ptr<const Rig> rig) : rig_(std::move(rig)) {
    const Mesh &mesh = rig_->mesh;
    const int n = (int)(mesh.triangles.size() / 3);
    order_.resize(n);
    std::iota(order_.begin(), order_.end(), 0);
    std::vector<std::array<float, 2>> middles(n);
    for (int t = 0; t < n; ++t)
        for (int i = 0; i < 3; ++i) {
            const Vertex &v = mesh.vertices[mesh.triangles[3 * t + i]];
            middles[t][0] += v.x / 3.f;
            middles[t][1] += v.y / 3.f;
        }
    boxes_.reserve(n ? (size_t)(2 * n / kLeaf + 2) : 0);
    if (n) Split(0, n, &middles);
}

int Surface::Split(int first, int last, std::vector<std::array<float, 2>> *middles) {
    const Mesh &mesh = rig_->mesh;
    const int at = (int)boxes_.size();
    Box box{1e9f, 1e9f, -1e9f, -1e9f, first, last - first, 0};
    for (int i = first; i < last; ++i)
        for (int k = 0; k < 3; ++k) {
            const Vertex &v = mesh.vertices[mesh.triangles[3 * order_[i] + k]];
            box.left = std::min(box.left, (float)v.x), box.right = std::max(box.right, (float)v.x);
            box.top = std::min(box.top, (float)v.y), box.bottom = std::max(box.bottom, (float)v.y);
        }
    boxes_.push_back(box);
    if (last - first <= kLeaf) return at;
    const int along = box.right - box.left >= box.bottom - box.top ? 0 : 1, middle = (first + last) / 2;
    std::nth_element(order_.begin() + first, order_.begin() + middle, order_.begin() + last, [&](int a, int b) {
        const float x = (*middles)[a][along], y = (*middles)[b][along];
        return x != y ? x < y : a < b;
    });
    Split(first, middle, middles);
    const int other = Split(middle, last, middles);
    boxes_[at].count = 0;
    boxes_[at].other = other;
    return at;
}

Surface::Spot Surface::At(double bx, double by, int *last) const {
    const Mesh &mesh = rig_->mesh;
    const double x = bx * mesh.width, y = by * mesh.height;
    Spot best;
    if (boxes_.empty()) return best;
    double least = std::numeric_limits<double>::infinity();
    int in = -1;
    const auto distance = [&](const Box &b) {
        const double dx = Away(x, b.left, b.right), dy = Away(y, b.top, b.bottom);
        return dx * dx + dy * dy;
    };
    const auto triangle = [&](int t) {
        const uint16_t *v = &mesh.triangles[(size_t)3 * t];
        double px[3], py[3];
        for (int i = 0; i < 3; ++i) px[i] = mesh.vertices[v[i]].x, py[i] = mesh.vertices[v[i]].y;
        double side[3], sum = 0;
        for (int i = 0; i < 3; ++i) {
            const int a = (i + 1) % 3, b = (i + 2) % 3;
            sum += side[i] = (px[b] - px[a]) * (y - py[a]) - (py[b] - py[a]) * (x - px[a]);
        }
        Spot s;
        s.vertex = {v[0], v[1], v[2]};
        if (sum != 0 && ((side[0] >= 0 && side[1] >= 0 && side[2] >= 0) || (side[0] <= 0 && side[1] <= 0 && side[2] <= 0))) {
            if (least == 0) return;
            least = 0;
            s.part = {side[0] / sum, side[1] / sum, side[2] / sum};
            s.x = x, s.y = y;
            best = s;
            in = t;
            return;
        }
        for (int i = 0; i < 3; ++i) {
            const int a = (i + 1) % 3, b = (i + 2) % 3;
            const double ex = px[b] - px[a], ey = py[b] - py[a], square = ex * ex + ey * ey;
            const double u = square > 0 ? std::clamp(((x - px[a]) * ex + (y - py[a]) * ey) / square, 0.0, 1.0) : 0;
            const double cx = px[a] + u * ex, cy = py[a] + u * ey, off = (x - cx) * (x - cx) + (y - cy) * (y - cy);
            if (off >= least) continue;
            least = off;
            s.part = {};
            s.part[a] = 1 - u, s.part[b] = u;
            s.x = cx, s.y = cy, s.offX = x - cx, s.offY = y - cy;
            best = s;
            in = t;
        }
    };
    if (last && *last >= 0) triangle(*last);
    // The nearer half first, and none that is further than what there is.
    int waiting[64], n = 0;
    waiting[n++] = 0;
    while (n > 0 && least > 0) {
        const Box &b = boxes_[waiting[--n]];
        if (distance(b) >= least) continue;
        if (b.count) {
            for (int i = 0; i < b.count; ++i) triangle(order_[b.first + i]);
            continue;
        }
        int first = (int)(&b - boxes_.data()) + 1, other = b.other;
        if (distance(boxes_[other]) < distance(boxes_[first])) std::swap(first, other);
        waiting[n++] = other;
        waiting[n++] = first;
    }
    if (last) *last = in;
    return best;
}

double Edges::At(int side, double along) const {
    // A place that is no number stays one through std::clamp, and would be made an index of nothing.
    const double at = std::isnan(along) ? 0 : std::clamp(along * kPlaces - .5, 0.0, kPlaces - 1.0);
    const int i = std::min((int)at, kPlaces - 2);
    const auto &row = sides[side];
    return (row[i] + (row[i + 1] - row[i]) * (at - i)) / 255;
}

Edges EdgesOf(const std::function<double(double x, double y)> &cover, double w, double h) {
    const auto smooth = [](double from, double to, double v) {
        const double t = std::clamp((v - from) / (to - from), 0.0, 1.0);
        return t * t * (3 - 2 * t);
    };
    Edges out;
    const double ix = .5 / w, iy = .5 / h;  // the outermost pixels
    constexpr int kNear = 16, kEach = 8;
    for (int side = 0; side < 4; ++side) {
        std::array<double, Edges::kPlaces + 2 * kNear> there{};
        for (int n = 0; n < (int)there.size(); ++n) {
            for (int j = 0; j < kEach; ++j) {
                const double t = std::clamp((n - kNear + .5 + (j - 3.5) / kEach) / Edges::kPlaces, 0.0, 1.0);
                const double x = side == 0 ? 0 : side == 2 ? 1 : t, y = side == 1 ? 0 : side == 3 ? 1 : t;
                there[n] = std::max(there[n], cover(std::clamp(x, ix, 1 - ix), std::clamp(y, iy, 1 - iy)));
            }
            there[n] = smooth(.02, .25, there[n]);
        }
        for (int p = 0; p < Edges::kPlaces; ++p) {
            double most = 0;
            for (int i = -kNear; i <= kNear; ++i) most = std::max(most, there[p + i + kNear] * (1 - smooth(4, 16, std::abs(i))));
            out.sides[side][p] = (uint8_t)std::lround(most * 255);
        }
    }
    return out;
}

Edges EdgesOf(const scenedraft::Pixels &picture, const scenedraft::Pixels *mask) {
    // The alpha, or a mask's only byte: the last of each pixel.
    const auto at = [](const scenedraft::Pixels &p, double x, double y) {
        const int bytes = scenedraft::BytesPerPixel(p.format);
        const double px = std::clamp(x * p.width - .5, 0.0, p.width - 1.0), py = std::clamp(y * p.height - .5, 0.0, p.height - 1.0);
        const int left = (int)px, top = (int)py, right = std::min(left + 1, p.width - 1), bottom = std::min(top + 1, p.height - 1);
        const auto one = [&](int i, int j) { return p.bytes[((size_t)j * p.width + i) * bytes + bytes - 1] / 255.0; };
        const double u = px - left, v = py - top;
        return (one(left, top) * (1 - u) + one(right, top) * u) * (1 - v) + (one(left, bottom) * (1 - u) + one(right, bottom) * u) * v;
    };
    return EdgesOf([&](double x, double y) { return at(picture, x, y) * (mask ? at(*mask, x, y) : 1); }, picture.width, picture.height);
}

std::array<double, 2> Hold::Held(double x, double y, double restX, double restY) const {
    if (!Any()) return {x, y};
    const double by[2]{x - restX, y - restY}, at[2]{std::clamp(restX, 0.0, 1.0), std::clamp(restY, 0.0, 1.0)};
    double left[2]{1, 1};
    for (int side = 0; side < 4; ++side) {
        const int axis = side % 2;
        const double away = (side < 2 ? at[axis] : 1 - at[axis]) + 3 * (double)room[side];
        const double hold = 1 - away / std::sqrt(away * away + 9 * by[axis] * by[axis] + 1e-12);
        left[axis] *= 1 - hold * edges->At(side, at[1 - axis]);
    }
    return {restX + by[0] * left[0], restY + by[1] * left[1]};
}

Bending::Bending(std::shared_ptr<const Surface> surface, std::vector<BonePose> pose, std::vector<float> shapes, Hold hold)
    : surface_(std::move(surface)), pose_(std::move(pose)), shapes_(std::move(shapes)), hold_(std::move(hold)), motions_(Solve(surface_->rig(), pose_)) {
    const Rig &rig = surface_->rig();
    places_.resize(rig.mesh.vertices.size());
    Deform(rig, motions_, places_.data(), shapes_);
    for (size_t i = 0; hold_.Any() && i < places_.size(); ++i) {
        const Place rest = RestPlace(rig.mesh, rig.mesh.vertices[i]);
        const auto at = hold_.Held(places_[i].x, places_[i].y, rest.x, rest.y);
        places_[i] = {(float)at[0], (float)at[1]};
    }
    for (size_t i = 0; still_ && !rig.mesh.triangles.empty() && i < places_.size(); ++i) {
        const Place rest = RestPlace(rig.mesh, rig.mesh.vertices[i]);
        still_ = rest.x == places_[i].x && rest.y == places_[i].y;
    }
}

// What the bones that hold a spot do with it, the triangle's corners' weights together: as Deform does for a vertex.
Bending::Blend Bending::Held(const Surface::Spot &spot) const {
    const Rig &rig = surface_->rig();
    Blend o;
    o.r = 0;
    double most = 0;
    const BoneMotion *strongest = nullptr;
    for (int i = 0; i < 3; ++i) {
        const Binding &b = rig.bindings[spot.vertex[i]];
        for (int k = 0; k < kWeights && b.weight[k]; ++k) {
            const BoneMotion &m = motions_[b.bone[k]];
            const double w = spot.part[i] * b.weight[k] / kWholeWeight;
            for (int s = 0; s < 4; ++s) o.stretch[s] += w * m.stretch[s];
            o.ox -= w * (m.stretch[0] * m.head[0] + m.stretch[1] * m.head[1]);
            o.oy -= w * (m.stretch[2] * m.head[0] + m.stretch[3] * m.head[1]);
            o.r += w * m.real[0], o.z += w * m.real[1];
            o.dx += w * m.dual[0], o.dy += w * m.dual[1];
            if (w > most) most = w, strongest = &m;
        }
    }
    double n = std::hypot(o.r, o.z);
    if (n < 1e-2 && strongest) {
        // Turns that cancel out, a whole turn apart: the strongest bone alone.
        o.r = strongest->real[0], o.z = strongest->real[1], o.dx = strongest->dual[0], o.dy = strongest->dual[1];
        n = std::hypot(o.r, o.z);
    }
    if (!(n > 0)) return {};
    o.r /= n, o.z /= n, o.dx /= n, o.dy /= n;
    return o;
}

Bending::At Bending::Blend::operator()(double x, double y) const {
    const double ux = x + stretch[0] * x + stretch[1] * y + ox, uy = y + stretch[2] * x + stretch[3] * y + oy;
    const double c = r * r - z * z, s = 2 * r * z;
    return {c * ux - s * uy + 2 * (r * dx - z * dy), s * ux + c * uy + 2 * (r * dy + z * dx)};
}

Bending::At Bending::Taken(int bone, double x, double y) const {
    const Mesh &mesh = surface_->rig().mesh;
    const Place to = Moved(mesh, motions_[bone], x * mesh.width, y * mesh.height);
    const auto at = hold_.Held(to.x, to.y, x, y);
    return {at[0], at[1]};
}

Bending::At Bending::Where(double x, double y, int *last) const {
    return surface_->rig().mesh.triangles.empty() ? At{x, y} : Where(surface_->At(x, y, last));
}

Bending::At Bending::Where(const Surface::Spot &spot) const {
    const Mesh &mesh = surface_->rig().mesh;
    At out;
    for (int i = 0; i < 3; ++i) {
        out.x += spot.part[i] * places_[spot.vertex[i]].x;
        out.y += spot.part[i] * places_[spot.vertex[i]].y;
    }
    if (spot.offX == 0 && spot.offY == 0) return out;
    // Beyond the mesh: on from its edge as the bones there would have it.
    const Blend held = Held(spot);
    const At a = held(spot.x, spot.y), b = held(spot.x + spot.offX, spot.y + spot.offY);
    return {out.x + (b.x - a.x) / mesh.width, out.y + (b.y - a.y) / mesh.height};
}

void Bending::Turned(double x, double y, double *turn, double *scale) const {
    *turn = 0, *scale = 1;
    if (surface_->rig().mesh.triangles.empty()) return;
    const Blend held = Held(surface_->At(x, y));
    *turn = 2 * std::atan2(held.z, held.r);
    const double area = (1 + held.stretch[0]) * (1 + held.stretch[3]) - held.stretch[1] * held.stretch[2];
    *scale = std::sqrt(std::max(0.0, area));
}

}  // namespace animelogon::rig
