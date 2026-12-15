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

std::vector<Area> WallDisplays(const std::vector<Area> &displays) {
    if (displays.size() < 2 || displays.size() > kMaxWallDisplays) return {};
    Area box{displays[0].left, displays[0].top, displays[0].right, displays[0].bottom};
    for (const Area &d : displays) {
        if (!(d.right > d.left && d.bottom > d.top)) return {};
        box = {std::min(box.left, d.left), std::min(box.top, d.top), std::max(box.right, d.right), std::max(box.bottom, d.bottom)};
    }
    // Every cell the displays' edges cut the box into is on one of them, or the wall has a hole.
    std::vector<double> xs, ys;
    for (const Area &d : displays) {
        xs.insert(xs.end(), {d.left, d.right});
        ys.insert(ys.end(), {d.top, d.bottom});
    }
    std::sort(xs.begin(), xs.end());
    std::sort(ys.begin(), ys.end());
    bool covered = true;
    for (size_t i = 0; covered && i + 1 < xs.size(); ++i)
        for (size_t j = 0; covered && j + 1 < ys.size(); ++j) {
            if (xs[i] == xs[i + 1] || ys[j] == ys[j + 1]) continue;
            const double x = (xs[i] + xs[i + 1]) / 2, y = (ys[j] + ys[j + 1]) / 2;
            covered = std::any_of(displays.begin(), displays.end(), [&](const Area &d) { return x > d.left && x < d.right && y > d.top && y < d.bottom; });
        }
    if (covered) return {};
    std::vector<Area> out;
    const double w = box.right - box.left, h = box.bottom - box.top;
    for (const Area &d : displays) out.push_back({(d.left - box.left) / w, (d.top - box.top) / h, (d.right - box.left) / w, (d.bottom - box.top) / h});
    return out;
}

Stage StageOn(const Document &document, double canvasW, double canvasH, const Framing &framing) {
    Stage s;
    s.displays = framing.displays;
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
        return {Affine::Scale(stage.unit, stage.unit), {stage.canvasW / stage.unit, stage.canvasH / stage.unit}, true, stage.displays};
    // The camera moves each node by its depth: far ones barely, near ones fully.
    const double d = node.depth, zoom = 1 + (frame.cameraScale - 1) * d;
    const Affine camera = Affine::Move(stage.width / 2, stage.height / 2) * Affine::Turn(frame.cameraRotation * d) * Affine::Scale(zoom, zoom) *
                          Affine::Move(-stage.width / 2, -stage.height / 2) * Affine::Move(-frame.cameraX * d, -frame.cameraY * d);
    return {stage.map * camera, {stage.width, stage.height}, false};
}

Point AnchorCorner(const Ground &g, int anchor) {
    const double ax = (anchor % 3) * .5, ay = (anchor / 3) * .5;
    const Point whole{ax * g.box.w, ay * g.box.h};
    if (g.displays.empty()) return whole;
    // Seen when a display has the point, a hair inside from it towards the middle: a corner of the box that is on the
    // edge of a display counts, a corner where there is none does not. The middle of a side, or the middle, on the
    // meeting of displays stays where it is.
    const double x = ax + (.5 - ax) * 1e-6, y = ay + (.5 - ay) * 1e-6;
    for (const Area &d : g.displays)
        if (x >= d.left && x <= d.right && y >= d.top && y <= d.bottom) return whole;
    // The same point of the nearest display, by the canvas's pixels; of two as near, the earlier (the primary first).
    Point best = whole;
    double nearest = -1;
    for (const Area &d : g.displays) {
        const Point at{(d.left + ax * (d.right - d.left)) * g.box.w, (d.top + ay * (d.bottom - d.top)) * g.box.h};
        const double apart = (at.x - whole.x) * (at.x - whole.x) + (at.y - whole.y) * (at.y - whole.y);
        if (nearest < 0 || apart < nearest) {
            nearest = apart;
            best = at;
        }
    }
    return best;
}

Point AnchorAt(const Ground &g, const Placed &p, Point xy) {
    if (!g.screen) return xy;
    const Point corner = AnchorCorner(g, p.anchor);
    return {corner.x + xy.x * g.box.h / 100, corner.y + xy.y * g.box.h / 100};
}
Point AnchorFrom(const Ground &g, const Placed &p, Point at) {
    if (!g.screen) return at;
    const Point corner = AnchorCorner(g, p.anchor);
    return {(at.x - corner.x) * 100 / g.box.h, (at.y - corner.y) * 100 / g.box.h};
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

Point Warp::operator()(Point p, int *last) const {
    const Point in = box.Inverse()(p);
    const rig::Bending::At at = by->Where(in.x, in.y, last);
    return box({at.x, at.y});
}
Point Through(const std::vector<Warp> &warps, Point p, std::vector<int> *last) {
    for (size_t i = 0; i < warps.size(); ++i) p = warps[i](p, last ? &(*last)[i] : nullptr);
    return p;
}
Affine Near(const std::vector<Warp> &warps, Point p) {
    Affine all;
    for (const Warp &w : warps) {
        const Point in = w.box.Inverse()(p), to = w(p);
        double turn = 0, scale = 1;
        w.by->Turned(in.x, in.y, &turn, &scale);
        // As the mesh is on what the points are on: mirrored, it turns the other way.
        const double way = w.box.a * w.box.d - w.box.b * w.box.c < 0 ? -1 : 1;
        all = Affine::Move(to.x, to.y) * Affine::Turn(way * turn * 180 / kPi) * Affine::Scale(scale, scale) * Affine::Move(-p.x, -p.y) * all;
        p = to;
    }
    return all;
}

namespace {
// How large a node's box is as it is written, before motions.
Size Written(const Placed &p, Size parent, const OwnSize &own) {
    const auto number = [&](const wchar_t *name) {
        const auto it = p.text.find(name);
        const std::vector<float> v = it == p.text.end() ? std::vector<float>() : Components(it->second);
        return v.empty() ? 0.0 : (double)v[0];
    };
    const Size s = BoxOf(p, number(L"width"), number(L"height"), parent, own);
    return s.w > 0 && s.h > 0 ? s : Size{1, 1};
}
// To a billionth. What is found by way of the canvas differs in its last digits with where the camera has it there, though
// it is the same in its group: rounded it stays the same, and so does the picture that the group keeps.
Affine Rounded(Affine m) {
    for (double *n : {&m.a, &m.b, &m.c, &m.d, &m.e, &m.f}) *n = std::round(*n * 1e9) / 1e9 + 0.;  // + 0: never -0
    return m;
}
}  // namespace

Ground Held(const Ground &g, const Placed &p) { return p.ride ? Ground{g.map * p.ride->map, p.ride->box, false} : g; }

bool Attaches(const Document &d) {
    const std::function<bool(const std::vector<Node> &)> any = [&](const std::vector<Node> &list) {
        for (const Node &n : list)
            if (n.Find(L"attach") || any(n.children)) return true;
        return false;
    };
    return any(d.nodes);
}

void Attachments::Use(Rigs rigs, Reaches reaches) {
    rigs_ = std::move(rigs);
    reaches_ = std::move(reaches);
    for (auto it = surfaces_.begin(); it != surfaces_.end();)
        it = std::any_of(rigs_.begin(), rigs_.end(), [&](const auto &r) { return r.second.get() == it->first; }) ? std::next(it) : surfaces_.erase(it);
}

std::shared_ptr<const rig::Surface> Attachments::SurfaceOf(const std::wstring &rig) const {
    const auto it = rigs_.find(rig);
    if (it == rigs_.end() || !it->second) return nullptr;
    auto &surface = surfaces_[it->second.get()];
    if (!surface) surface = std::make_shared<const rig::Surface>(it->second);
    return surface;
}

std::array<float, 4> RoomOf(const Affine &q, const std::function<double(int side, Point p)> &beyond, double height) {
    std::array<float, 4> room;
    room.fill(rig::Hold::kFree);
    const double within = std::max(1e-9, .005 * height);
    const Point corners[]{q({0, 1}), q({0, 0}), q({1, 0}), q({1, 1})};
    const double lengths[]{std::hypot(q.a, q.b), std::hypot(q.c, q.d)};
    for (int i = 0; i < 4; ++i) {
        const Point a = corners[i], b = corners[(i + 1) % 4];
        const double out = std::max({std::min(beyond(0, a), beyond(0, b)), std::min(beyond(1, a), beyond(1, b)), std::min(beyond(2, a), beyond(2, b)),
                                     std::min(beyond(3, a), beyond(3, b))});
        const double inset = std::max(0.0, -out) / within;
        if (inset < 1) room[i] = (float)std::min<double>(rig::Hold::kFree, std::max(0.0, out) / std::max(1e-9, lengths[i % 2]) + .1 * inset / (1 - inset));
    }
    return room;
}

// How a layer that lies on no other's mesh is held where it is drawn, `box` being its unit square on the canvas.
rig::Hold Attachments::HoldOf(const Placed &layer, const Affine &box, bool screen, const Stage &stage) const {
    rig::Hold hold;
    if (!reaches_ || box.Flat()) return hold;
    if (layer.full) {
        hold.room = {};
    } else {
        // The pixels whose middles are between the bars.
        const auto edge = [](double v) { return std::ceil(v - .5); };
        const double left = screen ? 0 : edge(stage.left), top = screen ? 0 : edge(stage.top), right = screen ? stage.canvasW : edge(stage.right),
                     bottom = screen ? stage.canvasH : edge(stage.bottom);
        hold.room = RoomOf(box, [&](int side, Point p) { return side == 0 ? left - p.x : side == 1 ? top - p.y : side == 2 ? p.x - right : p.y - bottom; }, bottom - top);
    }
    if (*std::min_element(hold.room.begin(), hold.room.end()) < 1) hold.edges = reaches_(layer);
    return hold;
}

void Attachments::Place(Frame *frame, const OwnSize &own, const Stage &stage, double time) const {
    // Every node, its group's before its own, and where it is on the canvas once that is known: what it is attached to
    // may come later in the order.
    struct At {
        Placed *placed = nullptr;
        int parent = -1;
        int state = 0;  // 1 while it is worked out, 2 once it is
        bool empty = false, screen = false;
        Affine map;     // its box as if no mesh bent it; with `warps`, all of them
        Size box, within;  // and how large what it is placed in is
        std::vector<Warp> warps;
        std::shared_ptr<const rig::Bending> bent;
    };
    std::vector<At> all;
    std::map<std::wstring, int> byId;
    const std::function<void(std::vector<Placed> &, int)> walk = [&](std::vector<Placed> &list, int parent) {
        for (Placed &p : list) {
            const int i = (int)all.size();
            At at;
            at.placed = &p;
            at.parent = parent;
            p.ride.reset();
            all.push_back(std::move(at));
            if (!p.node->id.empty()) byId[p.node->id] = i;
            walk(p.children, i);
        }
    };
    walk(frame->nodes, -1);

    const auto bending = [&](int i) -> std::shared_ptr<const rig::Bending> {
        At &a = all[i];
        if (a.bent) return a.bent;
        const auto surface = SurfaceOf(a.placed->rig);
        if (!surface) return nullptr;
        return a.bent = std::make_shared<const rig::Bending>(surface, PoseOf(*a.placed, surface->rig(), time), ShapesOf(*a.placed, surface->rig()),
                                                            a.warps.empty() ? HoldOf(*a.placed, a.map * Affine::Scale(a.box.w, a.box.h), a.screen, stage) : rig::Hold{});
    };
    const std::function<void(int)> locate = [&](int i) {
        At &a = all[i];
        if (a.state) return;  // one that is being worked out goes round, which the reader refuses
        a.state = 1;
        const Placed &p = *a.placed;
        Ground ground;
        std::vector<Warp> around;  // what bends the group it is in
        if (a.parent < 0) {
            ground = GroundOf(stage, *frame, p);
            a.screen = ground.screen;
        } else {
            locate(a.parent);
            const At &g = all[a.parent];
            a.screen = g.screen;
            around = g.warps;
            if (g.empty) a.empty = true;
            else ground = Inside({Affine{}, g.within, false}, *g.placed, g.map, g.box, own);
        }
        a.warps = around;
        const Node::Attached to = p.node->AttachedTo();
        const auto it = to ? byId.find(to.layer) : byId.end();
        if (it != byId.end() && !a.empty) {
            locate(it->second);
            const At &host = all[it->second];
            auto ride = std::make_shared<Ride>();
            ride->screen = a.screen = host.screen;
            const Size still = ride->box = Written(*host.placed, host.within, own);
            // From the units of the box as it is written to those of it as it is now.
            const Affine grown = Affine::Scale(host.box.w / still.w, host.box.h / still.h);
            if (host.empty || ground.map.Flat()) {
                a.empty = true;
                ride->map = Affine::Scale(0, 0);
            } else {
                Affine map = host.map;
                std::vector<Warp> warps = host.warps;
                const auto bent = bending(it->second);
                if (bent && to.bone.empty()) {
                    if (!bent->Still()) warps.insert(warps.begin(), Warp{bent, host.map * Affine::Scale(host.box.w, host.box.h)});
                } else if (bent) {
                    const rig::Rig &rig = bent->surface().rig();
                    for (size_t b = 0; b < rig.bones.size(); ++b) {
                        if (rig.bones[b].id != to.bone) continue;
                        // The bone's turn about where the pivot rests, and the way the pivot is taken, in the mesh's units,
                        // in which a turn is a turn.
                        const rig::BoneMotion &m = bent->motions()[b];
                        const Size box = BoxOf(p, p.width, p.height, still, own);
                        const Affine units = Affine::Scale(host.box.w / rig.mesh.width, host.box.h / rig.mesh.height);
                        const Point pivot = (units.Inverse() * grown)(PlaceIn({Affine{}, still, false}, p, box)({p.pivotX * box.w, p.pivotY * box.h}));
                        const rig::Bending::At taken = bent->Taken((int)b, pivot.x / rig.mesh.width, pivot.y / rig.mesh.height);
                        map = map * units * Affine::Move((double)taken.x * rig.mesh.width, (double)taken.y * rig.mesh.height) *
                              Affine::Turn(2 * std::atan2((double)m.real[1], (double)m.real[0]) * 180 / kPi) * Affine::Move(-pivot.x, -pivot.y) * units.Inverse();
                    }
                }
                map = map * grown;
                // In the units of what it is written in. What bends its group bends it there already.
                const Affine back = ground.map.Inverse();
                ride->map = Rounded(back * map);
                ride->warps.assign(warps.begin(), warps.end() - std::min(warps.size(), around.size()));
                for (Warp &w : ride->warps) w.box = Rounded(back * w.box);
                a.warps = std::move(warps);
                ground = {map, still, false};
            }
            a.placed->ride = std::move(ride);
        }
        a.within = ground.box;
        if (!a.empty) {
            a.box = BoxOf(p, p.width, p.height, ground.box, own);
            a.empty = !(a.box.w > 0 && a.box.h > 0);
            if (!a.empty) a.map = PlaceIn(ground, p, a.box);
        }
        a.state = 2;
    };
    // Only what something attached depends on is worked out.
    for (size_t i = 0; i < all.size(); ++i)
        if (all[i].placed->node->Find(L"attach")) locate((int)i);
}

namespace {
// The place `takes` takes to `to`, looked for from `from` on: what takes it there is all but even near any one place.
Point TakenTo(const std::function<Point(Point)> &takes, Point to, Point from) {
    const auto missing = [&](Point at) { return std::hypot(to.x - at.x, to.y - at.y); };
    Point best = from, now = takes(from);
    double least = missing(now);
    for (int i = 0; i < 40 && least > 1e-9; ++i) {
        constexpr double kStep = .01;
        const Point x = takes({best.x + kStep, best.y}), y = takes({best.x, best.y + kStep});
        const Affine slope{(x.x - now.x) / kStep, (x.y - now.y) / kStep, (y.x - now.x) / kStep, (y.y - now.y) / kStep, 0, 0};
        if (slope.Flat()) break;
        const Point step = slope.Inverse()({to.x - now.x, to.y - now.y});
        // Where it creases the whole step can lead past it: then less of one.
        bool nearer = false;
        for (double part = 1; part > 1e-3 && !nearer; part /= 2) {
            const Point next{best.x + part * step.x, best.y + part * step.y}, at = takes(next);
            if (!(missing(at) < least)) continue;
            best = next, now = at, least = missing(at), nearer = true;
        }
        if (!nearer) break;
    }
    return best;
}
}  // namespace

Ground Attachments::On(const scenegraph::Place &host, const std::wstring &bone, Point pivot, const OwnSize &own, const Stage &stage, double time) const {
    const Placed &p = *host.placed;
    const Size box = Written(p, host.ground.box, own);
    const Affine grown = Affine::Scale(host.box.w / box.w, host.box.h / box.h);
    const Ground still{host.map * grown, box, false};
    const auto surface = host.map.Flat() ? nullptr : SurfaceOf(p.rig);
    if (!surface) return still;
    const rig::Rig &rig = surface->rig();
    const Affine square = host.map * Affine::Scale(host.box.w, host.box.h);
    const auto bent = std::make_shared<const rig::Bending>(surface, PoseOf(p, rig, time), ShapesOf(p, rig),
                                                           p.ride && !p.ride->warps.empty() ? rig::Hold{} : HoldOf(p, square, host.screen, stage));
    if (bone.empty()) {
        if (bent->Still()) return still;
        const Warp warp{bent, square};
        return {Near({warp}, TakenTo([&](Point at) { return warp(at); }, pivot, pivot)) * host.map * grown, box, false};
    }
    for (size_t b = 0; b < rig.bones.size(); ++b) {
        if (rig.bones[b].id != bone) continue;
        // In the mesh's units, in which a turn is a turn.
        const Affine units = Affine::Scale(host.box.w / rig.mesh.width, host.box.h / rig.mesh.height);
        const double w = rig.mesh.width, h = rig.mesh.height;
        const Point to = (host.map * units).Inverse()(pivot);
        const Point rest = TakenTo([&](Point at) {
            const rig::Bending::At taken = bent->Taken((int)b, at.x / w, at.y / h);
            return Point{taken.x * w, taken.y * h};
        }, to, to);
        const float *real = bent->motions()[b].real;
        return {host.map * units * Affine::Move(to.x, to.y) * Affine::Turn(2 * std::atan2((double)real[1], (double)real[0]) * 180 / kPi) *
                    Affine::Move(-rest.x, -rest.y) * units.Inverse() * grown, box, false};
    }
    return still;
}

namespace {
void DropHidden(std::vector<Placed> *nodes) {
    nodes->erase(std::remove_if(nodes->begin(), nodes->end(), [](const Placed &p) { return !p.shown; }), nodes->end());
    for (Placed &p : *nodes) DropHidden(&p.children);
}
}  // namespace

Frame FrameOn(const Document &d, const Values &values, const Inputs &in, const Attachments &attachments, const OwnSize &own, const Stage &stage, bool all) {
    if (!Attaches(d)) return all ? EvaluateAll(d, values, in) : Evaluate(d, values, in);
    // A layer whose condition does not hold still carries what is attached to it.
    Frame f = EvaluateAll(d, values, in);
    attachments.Place(&f, own, stage, in.time);
    if (!all) DropHidden(&f.nodes);
    return f;
}
Frame RestOn(const Document &d, const Values &values, const Attachments &attachments, const OwnSize &own, const Stage &stage) {
    Frame f = AtRest(d, values);
    if (Attaches(d)) attachments.Place(&f, own, stage, 0);
    return f;
}

Point Place::Pivot() const { return map({placed->pivotX * box.w, placed->pivotY * box.h}); }
std::array<Point, 4> Place::Corners() const { return {map({0, 0}), map({box.w, 0}), map({box.w, box.h}), map({0, box.h})}; }

std::vector<Place> Places(const Frame &frame, const OwnSize &own, const Stage &stage) {
    std::vector<Place> out;
    // `flat`: where it is as if no mesh bent it, and `warps` what does.
    using Walk = std::function<void(const Placed &, const Ground &, const std::vector<Warp> &, int, bool, bool)>;
    const Walk walk = [&](const Placed &p, const Ground &in, const std::vector<Warp> &around, int parent, bool hidden, bool screen) {
        Place at;
        at.placed = &p;
        at.parent = parent;
        const Ground g = Held(in, p);
        std::vector<Warp> warps;
        if (p.ride) {
            warps = p.ride->warps;
            for (Warp &w : warps) w.box = in.map * w.box;
        }
        warps.insert(warps.end(), around.begin(), around.end());
        at.ground = g;
        at.box = BoxOf(p, p.width, p.height, g.box, own);
        const bool area = at.box.w > 0 && at.box.h > 0;
        const Affine flat = area ? PlaceIn(g, p, at.box) : Affine::Scale(0, 0);
        at.map = flat;
        at.screen = p.ride ? p.ride->screen : screen;
        if (area && !warps.empty()) {
            const Affine moved = Near(warps, flat({p.pivotX * at.box.w, p.pivotY * at.box.h}));
            at.map = moved * flat;
            at.ground.map = moved * g.map;
        }
        at.sized = !at.map.Flat() && (p.node->kind != NodeKind::Group || !p.node->children.empty());
        at.hidden = hidden || p.opacity <= 0 || !p.shown;
        out.push_back(at);
        const int index = (int)out.size() - 1;
        // What is in a group without an area has none either.
        const Ground inside = area ? Inside(g, p, flat, at.box, own) : Ground{Affine::Scale(0, 0), g.box, false};
        const bool below = at.hidden, bars = at.screen;
        for (const Placed &c : p.children) walk(c, inside, warps, index, below, bars);
    };
    for (const Placed &p : frame.nodes) walk(p, GroundOf(stage, frame, p), {}, -1, false, p.space == Space::Screen);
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
    std::vector<const Node *> found;
    for (size_t i = 0; i < places.size(); ++i) {
        const Place &p = places[i];
        const double above = p.parent < 0 ? 1 : share[p.parent];
        if (p.hidden || !p.sized || above <= 0 || (!onStage && !p.screen)) continue;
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
