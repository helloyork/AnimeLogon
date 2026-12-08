#include "animelogon/scenestage.h"

#include <algorithm>
#include <cmath>

#include "animelogon/placement.h"
#include "animelogon/skin.h"

namespace animelogon::scenegraph {
namespace {

constexpr double kPi = 3.14159265358979323846;
// Less of a picture than this is nothing to point at.
constexpr double kTrace = 1.0 / 16;

// How opaque a fill is at a point of its box: its colour's alpha, or its gradient's there.
double FillAt(const Placed &p, double u, double v) {
    const auto colors = p.text.find(L"colors");
    std::vector<skin::Stop> stops;
    if (colors == p.text.end() || colors->second.empty() || !skin::ParseStops(colors->second, &stops) || stops.empty()) {
        const auto color = p.values.find(L"color");
        return color == p.values.end() ? 1 : color->second[3];
    }
    const auto gradient = p.text.find(L"gradient");
    const double t = gradient != p.text.end() && gradient->second == L"horizontal" ? u : v;
    const auto alpha = [&](size_t i) { return (stops[i].color >> 24) / 255.0; };
    double a = alpha(0);
    for (size_t i = 1; i < stops.size(); ++i) {
        const double from = stops[i - 1].at, to = stops[i].at;
        if (t > from) a = alpha(i - 1) + (alpha(i) - alpha(i - 1)) * std::clamp((t - from) / std::max(1e-5, to - from), 0.0, 1.0);
    }
    return a;
}

}  // namespace

Affine Affine::Turn(double degrees) {
    const double r = degrees * kPi / 180, c = std::cos(r), s = std::sin(r);
    return {c, s, -s, c, 0, 0};
}

bool Affine::Flat() const { return !(std::abs(a * d - b * c) >= 1e-12); }

Affine Affine::Inverse() const {
    if (Flat()) return {0, 0, 0, 0, -1, -1};
    const double det = a * d - b * c, ia = d / det, ib = -b / det, ic = -c / det, id = a / det;
    return {ia, ib, ic, id, -(ia * e + ic * f), -(ib * e + id * f)};
}

Affine operator*(const Affine &m, const Affine &n) {
    return {m.a * n.a + m.c * n.b, m.b * n.a + m.d * n.b, m.a * n.c + m.c * n.d, m.b * n.c + m.d * n.d,
            m.a * n.e + m.c * n.f + m.e, m.b * n.e + m.d * n.f + m.f};
}

Stage StageOn(const Document &document, double canvasW, double canvasH, const Framing &framing) {
    Stage s;
    s.width = document.width;
    s.height = document.height;
    s.canvasW = canvasW;
    s.canvasH = canvasH;
    const placement::Placed on = placement::Place(s.width, s.height, canvasW, canvasH, framing.fit, framing.focus);
    s.map = Affine::Move(on.left, on.top) * Affine::Scale(on.width / s.width, on.height / s.height);
    s.unit = on.height / s.height;
    s.right = canvasW;
    s.bottom = canvasH;
    if (framing.fit == Scaling::Fit) {
        s.left = std::max(0.0, on.left);
        s.top = std::max(0.0, on.top);
        s.right = std::min(canvasW, on.left + on.width);
        s.bottom = std::min(canvasH, on.top + on.height);
    }
    return s;
}

Ground GroundOf(const Stage &stage, const Frame &frame, const Placed &node) {
    if (node.space == Space::Screen)
        return {Affine::Scale(stage.unit, stage.unit), {stage.canvasW / stage.unit, stage.canvasH / stage.unit}, true};
    // The camera moves each node by its depth: far ones barely, near ones fully.
    const double d = node.depth, zoom = 1 + (frame.cameraScale - 1) * d;
    const Affine camera = Affine::Move(stage.width / 2, stage.height / 2) * Affine::Turn(frame.cameraRotation * d) * Affine::Scale(zoom, zoom) *
                          Affine::Move(-stage.width / 2, -stage.height / 2) * Affine::Move(-frame.cameraX * d, -frame.cameraY * d);
    return {stage.map * camera, {stage.width, stage.height}, false};
}

Point AnchorAt(const Ground &g, const Placed &p, Point xy) {
    if (!g.screen) return xy;
    return {(p.anchor % 3) * .5 * g.box.w + xy.x * g.box.h / 100, (p.anchor / 3) * .5 * g.box.h + xy.y * g.box.h / 100};
}
Point AnchorFrom(const Ground &g, const Placed &p, Point at) {
    if (!g.screen) return at;
    return {(at.x - (p.anchor % 3) * .5 * g.box.w) * 100 / g.box.h, (at.y - (p.anchor / 3) * .5 * g.box.h) * 100 / g.box.h};
}

Affine PlaceIn(const Ground &g, const Placed &p, Size box) {
    Point corner{(g.box.w - box.w) / 2, (g.box.h - box.h) / 2};
    if (!p.full) {
        corner = AnchorAt(g, p, {p.x, p.y});
        corner.x -= (p.anchor % 3) * .5 * box.w;
        corner.y -= (p.anchor / 3) * .5 * box.h;
    }
    const double px = p.pivotX * box.w, py = p.pivotY * box.h;
    return g.map * Affine::Move(corner.x + px, corner.y + py) * Affine::Turn(p.rotation) * Affine::Scale(p.scaleX, p.scaleY) * Affine::Move(-px, -py);
}

Ground Inside(const Ground &g, const Placed &group, const Affine &place, Size box, const OwnSize &own) {
    const Size content = Natural(group, g.box, own);
    return {place * Affine::Scale(box.w / content.w, box.h / content.h), content, false};
}

Point Place::Pivot() const { return map({placed->pivotX * box.w, placed->pivotY * box.h}); }
std::array<Point, 4> Place::Corners() const { return {map({0, 0}), map({box.w, 0}), map({box.w, box.h}), map({0, box.h})}; }

std::vector<Place> Places(const Frame &frame, const OwnSize &own, const Stage &stage) {
    std::vector<Place> out;
    const std::function<void(const Placed &, const Ground &, int, bool)> walk = [&](const Placed &p, const Ground &g, int parent, bool hidden) {
        Place at;
        at.placed = &p;
        at.parent = parent;
        at.ground = g;
        at.box = BoxOf(p, p.width, p.height, g.box, own);
        const bool area = at.box.w > 0 && at.box.h > 0;
        at.map = area ? PlaceIn(g, p, at.box) : Affine::Scale(0, 0);
        at.sized = !at.map.Flat() && (p.node->kind != NodeKind::Group || !p.node->children.empty());
        at.hidden = hidden || p.opacity <= 0 || !p.shown;
        out.push_back(at);
        const int index = (int)out.size() - 1;
        // What is in a group without an area has none either.
        const Ground inside = area ? Inside(g, p, at.map, at.box, own) : Ground{Affine::Scale(0, 0), g.box, false};
        const bool below = at.hidden;
        for (const Placed &c : p.children) walk(c, inside, index, below);
    };
    for (const Placed &p : frame.nodes) walk(p, GroundOf(stage, frame, p), -1, false);
    return out;
}

std::vector<Point> PlacesAt(const rig::Mesh &mesh, const std::vector<rig::Place> &posed, Point at) {
    std::vector<Point> out;
    if (posed.size() != mesh.vertices.size()) return out;
    for (size_t t = 0; t + 2 < mesh.triangles.size(); t += 3) {
        const uint16_t *v = &mesh.triangles[t];
        double side[3], sum = 0;
        for (int i = 0; i < 3; ++i) {
            const rig::Place a = posed[v[(i + 1) % 3]], b = posed[v[(i + 2) % 3]];
            sum += side[i] = ((double)b.x - a.x) * (at.y - a.y) - ((double)b.y - a.y) * (at.x - a.x);
        }
        // Either way round: a triangle can be turned over.
        if (sum == 0 || !((side[0] >= 0 && side[1] >= 0 && side[2] >= 0) || (side[0] <= 0 && side[1] <= 0 && side[2] <= 0))) continue;
        Point p;
        for (int i = 0; i < 3; ++i) {
            const rig::Place rest = rig::RestPlace(mesh, mesh.vertices[v[i]]);
            p.x += rest.x * side[i] / sum;
            p.y += rest.y * side[i] / sum;
        }
        out.push_back(p);
    }
    return out;
}

std::vector<const Node *> Under(const Frame &frame, const OwnSize &own, const Stage &stage, Point at, const Coverage &coverage,
                                const Unbend &unbend) {
    const std::vector<Place> places = Places(frame, own, stage);
    const bool onStage = at.x >= stage.left && at.x < stage.right && at.y >= stage.top && at.y < stage.bottom;
    // What each node leaves to be seen there of itself and of what is in it.
    std::vector<double> share(places.size(), 0);
    std::vector<bool> screen(places.size(), false);
    std::vector<const Node *> found;
    for (size_t i = 0; i < places.size(); ++i) {
        const Place &p = places[i];
        const double above = p.parent < 0 ? 1 : share[p.parent];
        screen[i] = p.parent < 0 ? p.ground.screen : screen[p.parent];
        if (p.hidden || !p.sized || above <= 0 || (!onStage && !screen[i])) continue;
        const Point in = p.map.Inverse()(at);
        const double u = in.x / p.box.w, v = in.y / p.box.h;
        const bool inside = u >= 0 && v >= 0 && u < 1 && v < 1;
        double seen = above * p.placed->opacity;
        if (unbend && !p.placed->rig.empty()) {
            // What each strand there leaves to be seen of what is below it.
            double through = 1;
            for (const Point &r : unbend(*p.placed, {u, v})) {
                const double mask = p.placed->mask.empty() ? 1 : coverage(p.placed->mask, r.x, r.y);
                through *= 1 - std::clamp(mask * coverage(p.placed->source, r.x, r.y), 0.0, 1.0);
            }
            if (seen * (1 - through) > kTrace) found.push_back(p.placed->node);
            continue;
        }
        if (!p.placed->mask.empty()) seen *= inside ? coverage(p.placed->mask, u, v) : 0;
        share[i] = seen;
        const NodeKind kind = p.placed->node->kind;
        if (!inside || (kind != NodeKind::Layer && kind != NodeKind::Fill)) continue;
        seen *= kind == NodeKind::Fill ? FillAt(*p.placed, u, v) : coverage(p.placed->source, u, v);
        if (seen > kTrace) found.push_back(p.placed->node);
    }
    std::reverse(found.begin(), found.end());
    return found;
}

}  // namespace animelogon::scenegraph
