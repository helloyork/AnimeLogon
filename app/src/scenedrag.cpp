#include "scenedrag.h"

#include <algorithm>
#include <cmath>
#include <array>
#include <cwchar>
#include <functional>
#include <map>
#include <set>

#include "animelogon/text.h"

using namespace animelogon;
namespace sg = animelogon::scenegraph;
using sg::Affine;
using sg::Node;
using sg::Place;
using sg::Point;

namespace app::scenedrag {
namespace {

// A layer is not made smaller than this, in its own units: there would be nothing left to take hold of.
constexpr double kLeast = 1;

Node *Find(std::vector<Node> *nodes, const std::wstring &id) {
    for (Node &n : *nodes) {
        if (n.id == id) return &n;
        if (Node *in = Find(&n.children, id)) return in;
    }
    return nullptr;
}

bool Number(const std::wstring &s, double *out) {
    wchar_t *end = nullptr;
    *out = wcstod(s.c_str(), &end);
    return !s.empty() && end == s.c_str() + s.size() && std::isfinite(*out);
}

void Put(Node *n, const wchar_t *name, const std::wstring &value) {
    for (auto &[k, v] : n->attributes)
        if (k == name) {
            v = value;
            return;
        }
    n->attributes.emplace_back(name, value);
}
void Erase(Node *n, const wchar_t *name) {
    auto &list = n->attributes;
    list.erase(std::remove_if(list.begin(), list.end(), [&](const auto &a) { return a.first == name; }), list.end());
}

// Every node with its motions at rest, where it is on the canvas. The indices stay the same for as long
// as no node is added or taken out.
struct Rest {
    sg::Frame frame;
    std::vector<Place> places;
    Rest(const sg::Document &d, const Canvas &c, const sg::Attachments &attachments)
        : frame(sg::RestOn(d, {}, attachments, c.own, sg::StageOn(d, c.width, c.height, c.framing))),
          places(sg::Places(frame, c.own, sg::StageOn(d, c.width, c.height, c.framing))) {}
    int IndexOf(const std::wstring &id) const {
        for (size_t i = 0; i < places.size(); ++i)
            if (places[i].placed->node->id == id) return (int)i;
        return -1;
    }
};

// A node's box in its ground's units.
Affine BoxIn(const Place &p) { return sg::PlaceIn({Affine{}, p.ground.box, p.ground.screen, p.ground.displays}, *p.placed, p.box); }

// Whether a node takes the box it is in: one that fills it, or a fill or particles without a size.
bool Takes(const Place &p) {
    const auto kind = p.placed->node->kind;
    return p.placed->full || ((kind == sg::NodeKind::Fill || kind == sg::NodeKind::Particles) && p.placed->width <= 0 && p.placed->height <= 0);
}

class Making {
public:
    Making(sg::Document *d, const Canvas &c, const sg::Document *before = nullptr) : d_(*d), c_(c) {
        sg::Rigs rigs;
        for (const sg::Document *of : {(const sg::Document *)d, before})
            if (of && c.rig && sg::Attaches(*of))
                for (const sg::Asset &a : of->assets)
                    if (a.kind == sg::AssetKind::Rig && !rigs.count(a.id))
                        if (auto r = c.rig(a.id)) rigs[a.id] = std::move(r);
        attachments_.Use(std::move(rigs), c.reaches);
    }

    // What is attached to layers that are another size than in `was` gets its numbers for that.
    Refusal Follow(const Rest &was) {
        // One goes after what it is attached to, which can have become another size for what that is attached to.
        std::map<std::wstring, int> depth;
        const std::function<int(const std::wstring &)> deep = [&](const std::wstring &id) {
            const Node *n = Find(&d_.nodes, id);
            const sg::Node::Attached to = n ? n->AttachedTo() : sg::Node::Attached{};
            return to ? 1 + deep(to.layer) : 0;
        };
        int most = 0;
        for (const Place &p : was.places)
            if (p.placed->ride) most = std::max(most, depth[p.placed->node->id] = deep(p.placed->node->id));
        for (int level = 1; level <= most; ++level) {
            const Rest now(d_, c_, attachments_);
            for (const Place &p : was.places) {
                const std::wstring &id = p.placed->node->id;
                const int at = p.placed->ride && depth[id] == level ? now.IndexOf(id) : -1;
                const std::wstring *attach = at < 0 ? nullptr : now.places[at].placed->node->Find(L"attach");
                if (!attach || *attach != *p.placed->node->Find(L"attach")) continue;
                const sg::Size a = p.ground.box, b = now.places[at].ground.box;
                if ((std::abs(a.w - b.w) < 1e-6 * a.w && std::abs(a.h - b.h) < 1e-6 * a.h) || now.places[at].map.Flat()) continue;
                Place in = now.places[at];
                in.map = Affine::Scale(b.w / a.w, b.h / a.h) * BoxIn(p);
                in.box = p.box;
                grownX_ = b.w / a.w, grownY_ = b.h / a.h;
                const Refusal r = Into(in, {Affine{}, b, false}, true);
                // And what its motions add to that.
                Node *n = Find(&d_.nodes, id);
                for (sg::Motion &m : n->motions) {
                    const bool across = m.property == L"x" || m.property == L"width", down = m.property == L"y" || m.property == L"height";
                    const double by = across ? grownX_ : grownY_;
                    const auto grow = [&](std::wstring *value) {
                        double v = 0;
                        if (Number(*value, &v)) *value = Text(v * by);
                    };
                    if (!across && !down) continue;
                    if (m.kind == sg::MotionKind::Wave || m.kind == sg::MotionKind::Wander) grow(&m.amplitude);
                    if (m.kind != sg::MotionKind::Keys || !m.add) continue;
                    for (sg::Key &k : m.keys) {
                        grow(&k.value);
                        if (k.handles)
                            for (const size_t h : {1, 3}) (*k.handles)[h] *= by;
                    }
                }
                grownX_ = grownY_ = 1;
                if (r != Refusal::None) return r;
            }
        }
        return wrong_ ? Refusal::Not : Refusal::None;
    }

    Refusal Run(const Drag &drag) {
        const sg::Document before = d_;
        const Rest was(before, c_, attachments_);
        if (const Refusal r = Drags(drag); r != Refusal::None) return r;
        // The units change at every moment, so all keys do.
        at_ = std::numeric_limits<double>::quiet_NaN();
        onto_.clear();
        return Follow(was);
    }

private:
    Refusal Drags(const Drag &drag) {
        at_ = drag.at;
        by_ = drag.by;
        byAt_ = drag.byAt;
        onto_ = drag.onto;
        const std::set<std::wstring> ids(drag.ids.begin(), drag.ids.end());
        if (ids.empty() || (drag.kind != Kind::Move && ids.size() != 1)) return Refusal::Gone;
        for (const std::wstring &id : ids) {
            const Rest was(d_, c_, attachments_);
            const int at = was.IndexOf(id);
            if (at < 0) return Refusal::Gone;
            // What is in a group that moves goes with it.
            bool within = false;
            for (int g = was.places[at].parent; g >= 0; g = was.places[g].parent) within = within || ids.count(was.places[g].placed->node->id);
            if (within) continue;
            if (const Refusal r = One(was, at, drag); r != Refusal::None) return r;
        }
        return wrong_ ? Refusal::Not : Refusal::None;
    }

public:
    Refusal Follow(const sg::Document &before, const Canvas &then) { return Follow(Rest(before, then, attachments_)); }

    Refusal Keep(const sg::Document &before, const std::wstring &id) {
        const Rest was(before, c_, attachments_);
        const int at = was.IndexOf(id);
        if (at < 0) return Refusal::Gone;
        if (const Refusal r = Settle(was, at); r != Refusal::None) return r;
        return Follow(was);
    }

    Refusal Respace(const sg::Document &before, const std::wstring &id) {
        const Rest was(before, c_, attachments_), now(d_, c_, attachments_);
        const int from = was.IndexOf(id), at = now.IndexOf(id);
        if (from < 0 || at < 0) return Refusal::Gone;
        const Place &p = now.places[at], &q = was.places[from];
        // What fills the box it is in, or has no size, has no place of its own to keep.
        if (Takes(p) || p.map.Flat() || q.map.Flat() || p.ground.map.Flat()) return Refusal::None;
        PutAt(Find(&d_.nodes, id), p, p.box, p.ground.map.Inverse()(q.map({0, 0})));
        return wrong_ ? Refusal::Not : Refusal::None;
    }

    Refusal Carry(const sg::Document &before, const std::vector<std::wstring> &ids, bool close) {
        const auto attached = [](const Place &p) {
            const std::wstring *to = p.placed->node->Find(L"attach");
            return to ? *to : std::wstring();
        };
        const Rest was(before, c_, attachments_);
        // What a layer of `now` is in, as that is to be: as it was before anything moved.
        const auto groundOf = [&](const Rest &now, int i, sg::Ground *out) {
            if (const sg::Node::Attached to = now.places[i].placed->node->AttachedTo()) {
                const int then = was.IndexOf(now.places[i].placed->node->id), host = was.IndexOf(to.layer);
                if (then < 0 || host < 0) return false;
                *out = attached(was.places[then]) == attached(now.places[i]) ? was.places[then].ground
                                                                              : attachments_.On(was.places[host], to.bone, was.places[then].Pivot(), c_.own, sg::StageOn(d_, c_.width, c_.height, c_.framing), 0);
                return true;
            }
            const int g = now.places[i].parent;
            if (g < 0) return *out = now.places[i].ground, true;
            const int then = was.IndexOf(now.places[g].placed->node->id);
            return then >= 0 && (*out = Within(was, then), true);
        };
        for (const std::wstring &id : ids) {
            const Rest now(d_, c_, attachments_);
            const int from = was.IndexOf(id), at = now.IndexOf(id);
            sg::Ground ground;
            if (from < 0 || at < 0 || !groundOf(now, at, &ground)) return Refusal::Gone;
            const int a = was.places[from].parent, b = now.places[at].parent;
            const bool same = attached(was.places[from]) == attached(now.places[at]);
            if (same && !attached(now.places[at]).empty()) continue;  // it goes with that, whatever it is in
            if (same && ((a < 0 && b < 0) || (a >= 0 && b >= 0 && was.places[a].placed->node->id == now.places[b].placed->node->id))) continue;
            if (same && was.places[from].ground.screen != ground.screen) return Refusal::Shape;
            if (was.places[from].placed->node->kind == sg::NodeKind::Group) continue;
            if (const Refusal r = Into(was.places[from], ground, close); r != Refusal::None) return r;
        }
        // Then every group, so that it carries what is in it to where that was. A group without a size is as large as
        // what it holds, or where that is nothing, as what it is in: one put right can be another's turn again.
        bool again = true;
        for (int pass = 0; again && pass < 8; ++pass) {
            again = false;
            for (int i = (int)Rest(d_, c_, attachments_).places.size() - 1; i >= 0; --i) {
                const Rest now(d_, c_, attachments_);
                const Place &p = now.places[i];
                const int from = p.placed->node->kind == sg::NodeKind::Group && !p.placed->node->children.empty() ? was.IndexOf(p.placed->node->id) : -1;
                sg::Ground ground;
                if (from < 0 || p.map.Flat() || was.places[from].map.Flat() || !groundOf(now, i, &ground) || ground.map.Flat()) continue;
                const Affine to = ground.map.Inverse() * Within(was, from).map;
                const sg::Size content = Within(now, i).box;
                // Where it would carry them, in what it is in as that is to be.
                const Affine is = sg::PlaceIn({Affine{}, ground.box, ground.screen, ground.displays}, *p.placed, p.box) * Affine::Scale(p.box.w / content.w, p.box.h / content.h);
                double off = 0;
                for (const Point c : {Point{0, 0}, Point{content.w, 0}, Point{0, content.h}}) off = std::max(off, std::hypot(to(c).x - is(c).x, to(c).y - is(c).y));
                if (off < 1e-3) continue;
                if (p.placed->full) return Refusal::Around;
                double turned = 0, la = 0, lb = 0;
                if (!Square(to, &turned, &la, &lb) && !close) return Refusal::Shape;
                Node *n = Find(&d_.nodes, p.placed->node->id);
                const sg::Size box{la / p.placed->scaleX * content.w, lb / p.placed->scaleY * content.h};
                if (std::abs(box.w - p.box.w) > 1e-4 || std::abs(box.h - p.box.h) > 1e-4) {
                    SetTo(n, L"width", p.placed->width, box.w);
                    SetTo(n, L"height", p.placed->height, box.h);
                }
                Turn(n, p, turned);
                PutAt(n, p, box, to({0, 0}), turned, p.placed->scaleX, p.placed->scaleY, ground);
                again = true;
            }
        }
        if (const Refusal r = Follow(was); r != Refusal::None) return r;
        // What fills a group that has become another size is the one thing this does not keep; and what is in a group that
        // now lies on a mesh, or did, is bent by it a little each for itself.
        const Rest now(d_, c_, attachments_);
        for (const Place &p : now.places) {
            const int from = was.IndexOf(p.placed->node->id);
            if (close || from < 0 || p.placed->node->kind == sg::NodeKind::Group || !was.places[from].sized) continue;
            bool bent = false;
            for (int g = p.parent; g >= 0; g = now.places[g].parent) {
                const int then = was.IndexOf(now.places[g].placed->node->id);
                bent = bent || then < 0 || attached(was.places[then]) != attached(now.places[g]);
            }
            if (bent) continue;
            const auto a = was.places[from].Corners(), b = p.Corners();
            for (int i = 0; i < 4; ++i)
                if (std::hypot(a[i].x - b[i].x, a[i].y - b[i].y) > 0.3) return Refusal::Shape;
        }
        return wrong_ ? Refusal::Not : Refusal::None;
    }

    sg::Size Box(const std::wstring &id) const {
        const Rest now(d_, c_, attachments_);
        const int at = now.IndexOf(id);
        return at < 0 || !now.places[at].sized ? sg::Size{} : now.places[at].box;
    }

    Refusal Cover(const sg::Document &before, const std::wstring &id, const std::wstring &over, Point from, Point to) {
        const Rest was(before, c_, attachments_);
        const int at = was.IndexOf(over);
        Node *n = Find(&d_.nodes, id);
        if (at < 0 || !n) return Refusal::Gone;
        const Place &p = was.places[at];
        if (!p.sized) return Refusal::Not;
        const sg::Size box{p.box.w * (to.x - from.x), p.box.h * (to.y - from.y)};
        Put(n, L"width", Text(box.w));
        Put(n, L"height", Text(box.h));
        PutAt(n, p, box, BoxIn(p)({p.box.w * from.x, p.box.h * from.y}));
        if (p.placed->full && p.parent >= 0) {
            // Its group may be larger for the new one, turned as that is; it stays as large as it was.
            const sg::Size now = Rest(d_, c_, attachments_).places[at].ground.box;
            if (std::abs(now.w - p.ground.box.w) > 1e-6 || std::abs(now.h - p.ground.box.h) > 1e-6) {
                Node *whole = Find(&d_.nodes, over);
                Erase(whole, L"full");
                Erase(whole, L"fit");
                Put(whole, L"width", Text(p.box.w));
                Put(whole, L"height", Text(p.box.h));
                PutAt(whole, p, p.box, BoxIn(p)({0, 0}));
            }
        }
        if (const Refusal r = Settle(was, at); r != Refusal::None) return r;
        return Follow(was);
    }

private:
    // What is in the group `g` is placed in.
    sg::Ground Within(const Rest &r, int g) const {
        const Place &p = r.places[g];
        return sg::Inside(p.ground, *p.placed, p.map, p.box, c_.own);
    }

    // The turn and the two scales a map is made of; false where it is made of more, and these are only near it: a box it
    // carries would have corners that are not square, or be a mirror image.
    static bool Square(const Affine &m, double *turned, double *across, double *down) {
        const Point a = m.Step({1, 0}), b = m.Step({0, 1});
        *across = std::hypot(a.x, a.y);
        *down = std::hypot(b.x, b.y);
        *turned = std::atan2(a.y, a.x) * 180 / 3.14159265358979323846;
        return *across > 0 && *down > 0 && std::abs(a.x * b.x + a.y * b.y) <= 1e-4 * *across * *down && a.x * b.y - a.y * b.x > 0;
    }
    void Turn(Node *n, const Place &p, double to) {
        if (std::abs(std::remainder(to - p.placed->rotation, 360)) > 1e-5) SetTo(n, L"rotation", p.placed->rotation, std::remainder(to, 360));
    }

    // Gives the layer that was at `p` the values with which it is there in `ground`.
    Refusal Into(const Place &p, const sg::Ground &ground, bool close = false) {
        if (!p.sized || ground.map.Flat()) return Refusal::None;  // nothing of it is seen, or could be
        Node *n = Find(&d_.nodes, p.placed->node->id);
        const bool takes = Takes(p), particles = n->kind == sg::NodeKind::Particles;
        if (takes) {
            // As it is, it may fill the same there.
            const sg::Size box = sg::BoxOf(*p.placed, p.placed->width, p.placed->height, ground.box, c_.own);
            const Affine map = sg::PlaceIn(ground, *p.placed, box);
            double off = 0;
            const std::array<Point, 4> was = p.Corners(), now{map({0, 0}), map({box.w, 0}), map({box.w, box.h}), map({0, box.h})};
            for (int i = 0; i < 4; ++i) off = std::max(off, std::hypot(was[i].x - now[i].x, was[i].y - now[i].y));
            if (off < 0.01) return Refusal::None;
            Erase(n, L"full");
            Erase(n, L"fit");
        }
        const Affine in = ground.map.Inverse() * p.map;
        double turned = 0, la = 0, lb = 0, sx = p.placed->scaleX, sy = p.placed->scaleY;
        const bool square = Square(in, &turned, &la, &lb);
        if (!square && (!close || !(la > 0) || !(lb > 0))) return Refusal::Shape;
        const double kx = la / sx, ky = lb / sy;
        const bool other = std::abs(kx - 1) > 1e-6 || std::abs(ky - 1) > 1e-6;
        sg::Size box = p.box;
        if (other && particles) {
            // How large they are is not the box's to say: the box and they are scaled together.
            const auto value = [&](const wchar_t *name) {
                const auto it = p.placed->values.find(name);
                return it == p.placed->values.end() ? 1.0 : (double)it->second[0];
            };
            if (std::abs(kx - ky) < 1e-6) SetTo(n, L"scale", value(L"scale"), value(L"scale") * kx);
            else {
                SetTo(n, L"scale-x", value(L"scale-x"), value(L"scale-x") * kx);
                SetTo(n, L"scale-y", value(L"scale-y"), value(L"scale-y") * ky);
            }
            sx = la;
            sy = lb;
        } else {
            box = {box.w * kx, box.h * ky};
        }
        // One of the two sizes alone is enough only for what has a shape of its own.
        const bool own = n->kind == sg::NodeKind::Layer;
        if (takes || (other && !particles) || (!own && (p.placed->width <= 0 || p.placed->height <= 0))) {
            SetTo(n, L"width", p.placed->width, box.w);
            SetTo(n, L"height", p.placed->height, box.h);
        }
        Turn(n, p, turned);
        Point origin = in({0, 0});
        if (!square) {
            // Out of shape it would be: what is kept is where its pivot is.
            const Point pivot = in({p.placed->pivotX * p.box.w, p.placed->pivotY * p.box.h});
            const Point arm = (Affine::Turn(turned) * Affine::Scale(sx, sy)).Step({p.placed->pivotX * box.w, p.placed->pivotY * box.h});
            origin = {pivot.x - arm.x, pivot.y - arm.y};
        }
        PutAt(n, p, box, origin, turned, sx, sy, ground);
        return Refusal::None;
    }

    Refusal One(const Rest &was, int at, const Drag &drag) {
        const Place &p = was.places[at];
        if (!p.sized) return Refusal::Not;
        if (Takes(p) && !drag.free) return Refusal::Fills;
        Node *n = Find(&d_.nodes, p.placed->node->id);
        const Affine within = BoxIn(p), onto = p.ground.map, back = onto.Inverse();
        const Affine still = c_.still ? c_.still(p.placed->node->id) : Affine{};
        const Point pressed = still(drag.from), held = still(drag.to), step{held.x - pressed.x, held.y - pressed.y};
        sg::Size box = p.box;
        Point origin = within({0, 0});
        double turn = 0;
        if (drag.kind == Kind::Move) {
            const Point by = back.Step(step);
            origin.x += by.x;
            origin.y += by.y;
        } else if (drag.kind == Kind::Size) {
            Point corner;
            if (!Sized(p, drag, step, &box, &corner)) return Refusal::Not;
            origin = within(corner);
        } else {
            const Point pivot = within({p.placed->pivotX * box.w, p.placed->pivotY * box.h}), a = back(pressed), b = back(held);
            const double ax = a.x - pivot.x, ay = a.y - pivot.y, bx = b.x - pivot.x, by = b.y - pivot.y;
            if (std::hypot(ax, ay) > 1e-6 && std::hypot(bx, by) > 1e-6) turn = (std::atan2(by, bx) - std::atan2(ay, ax)) * 180 / 3.14159265358979323846;
        }
        if (drag.kind == Kind::Turn) {
            double to = p.placed->rotation + turn;
            if (drag.step > 0) to = std::round(to / drag.step) * drag.step;
            SetTo(n, L"rotation", p.placed->rotation, std::remainder(to, 360));
        }
        const bool own = n->kind == sg::NodeKind::Layer || n->kind == sg::NodeKind::Group;
        if (Takes(p)) {
            Erase(n, L"full");
            Erase(n, L"fit");
        }
        // One of the two sizes alone is enough only for what has a shape of its own.
        if (Takes(p) || drag.kind == Kind::Size || (!own && (p.placed->width <= 0 || p.placed->height <= 0))) {
            SetTo(n, L"width", p.placed->width, box.w);
            SetTo(n, L"height", p.placed->height, box.h);
        }
        if (Takes(p) || drag.kind != Kind::Turn) PutAt(n, p, box, origin);
        return Settle(was, at);
    }

    // The box a size drag makes, and where its top left corner is in the box there was.
    static bool Sized(const Place &p, const Drag &drag, Point step, sg::Size *box, Point *corner) {
        const auto has = [&](wchar_t c) { return drag.handle.find(c) != std::wstring::npos; };
        const int sx = (int)has(L'e') - (int)has(L'w'), sy = (int)has(L's') - (int)has(L'n');
        if ((!sx && !sy) || drag.handle.size() > 2) return false;
        const double w = p.box.w, h = p.box.h, reach = drag.middle ? .5 : 1;
        if (drag.keep) {
            // As far as the pointer has gone along the way from what stays to the handle.
            const Point way = p.map.Step({sx * w * reach, sy * h * reach});
            const double length = way.x * way.x + way.y * way.y;
            if (length <= 0) return false;
            const double least = std::min(1.0, std::max(kLeast / w, kLeast / h));
            const double s = std::max(least, 1 + (step.x * way.x + step.y * way.y) / length);
            *box = {w * s, h * s};
        } else {
            const Point by = p.map.Inverse().Step(step);
            if (sx) box->w = std::max(std::min(w, kLeast), w + sx * by.x / reach);
            if (sy) box->h = std::max(std::min(h, kLeast), h + sy * by.y / reach);
        }
        const auto stays = [&](int s) { return drag.middle || !s ? .5 : s > 0 ? 0. : 1.; };
        *corner = {stays(sx) * (w - box->w), stays(sy) * (h - box->h)};
        return true;
    }

    // Whether keys follow the input that is held, and where they are then.
    bool AlongHeld(const sg::Motion &keys, double *along) const {
        const sg::Clip *clip = keys.clip.empty() ? nullptr : d_.FindClip(keys.clip);
        if (by_.empty() || (clip ? clip->by : keys.by) != by_) return false;
        *along = byAt_;
        return true;
    }

    // Sets a property that is `now` at rest: as it is written, or through the keys or the drive that set it. Additive
    // keys add to that, so they stay as they are - but for a track that is to take the change itself (Drag::onto), and
    // then it alone has it. With a moment to set keys at (Drag::at), only the key there changes, or one is made there;
    // otherwise they all move.
    void SetTo(Node *n, const wchar_t *property, double now, double to) {
        const auto takes = std::find_if(onto_.begin(), onto_.end(), [&](const Drag::Onto &o) { return o.id == n->id && o.property == property; });
        const bool adds = takes != onto_.end();
        double more = to - now;
        if (adds) {
            if (!wcscmp(property, L"rotation")) more = std::remainder(more, 360);
            if (std::abs(more) < 1e-6) return;
            if (!(takes->weight > 1e-3)) {
                wrong_ = true;
                return;
            }
            more /= takes->weight;
        }
        for (size_t i = 0; i < n->motions.size(); ++i) {
            sg::Motion &m = n->motions[i];
            if (m.property != property || (m.kind != sg::MotionKind::Keys && m.kind != sg::MotionKind::Drive)) continue;
            if (adds ? !m.add || m.id != takes->track : m.add) continue;
            // Sizes grow in proportion; places and angles move along.
            const bool size = !adds && now > 0 && (!wcscmp(property, L"width") || !wcscmp(property, L"height"));
            const double grown = !wcscmp(property, L"x") ? grownX_ : !wcscmp(property, L"y") ? grownY_ : 1;
            const auto moved = [&](double v) { return adds ? v + more : size ? v * to / now : to + (v - now) * grown; };
            const auto change = [&](std::wstring *value) {
                double v = 0;
                if (!Number(*value, &v)) wrong_ = true;
                else *value = Text(moved(v));
            };
            double along = 0;
            if (std::isfinite(at_) && m.kind == sg::MotionKind::Keys && (AlongHeld(m, &along) || sg::KeysAlong(d_, n->id, n->motions, i, at_, &along))) {
                along = std::round(along * 1e4) / 1e4;
                const auto there = std::find_if(m.keys.begin(), m.keys.end(), [&](const sg::Key &k) { return std::abs(k.at - along) < 0.001; });
                if (there != m.keys.end()) {
                    change(&there->value);
                    return;
                }
                sg::Key made;
                made.at = along;
                made.ease = sg::Ease::Auto;
                made.value = Text(moved(sg::KeysValue(d_, {}, m, along, 1)[0]));
                const auto next = std::upper_bound(m.keys.begin(), m.keys.end(), along, [](double a, const sg::Key &k) { return a < k.at; });
                // In a stretch with handles, it cuts them in two, each part keeping the shape the curve has there.
                if (next != m.keys.begin() && next != m.keys.end() && (next - 1)->handles) {
                    sg::Key &before = *(next - 1);
                    const auto value = [&](const sg::Key &k) { return (double)sg::KeysValue(d_, {}, m, k.at, 1)[0]; };
                    const double change = value(*next) - value(before);
                    const sg::HandleHalves halves = sg::CutHandles(*before.handles, change, (along - before.at) / (next->at - before.at));
                    before.handles = halves.before;
                    made.ease = sg::Ease::Bezier;
                    made.handles = halves.after;
                }
                m.keys.insert(next, made);
                return;
            }
            for (sg::Key &k : m.keys) {
                change(&k.value);
                // Handles are amounts of the value: sizes grow with theirs.
                if ((size || grown != 1) && k.handles)
                    for (const size_t h : {1, 3}) (*k.handles)[h] *= size ? to / now : grown;
            }
            if (m.kind == sg::MotionKind::Drive) {
                change(&m.from);
                change(&m.to);
            }
            return;
        }
        if (adds) wrong_ = true;  // there is no such track
        else Put(n, property, Text(to));
    }

    // Places a node, whose box is `box` large now, so that its own top left corner comes to `origin` in its
    // ground's units, turned and scaled as it is.
    void PutAt(Node *n, const Place &p, sg::Size box, Point origin) {
        // The angle is the one there was, or the one just set: nothing else is turned about that corner.
        PutAt(n, p, box, origin, p.placed->rotation, p.placed->scaleX, p.placed->scaleY, p.ground);
    }
    void PutAt(Node *n, const Place &p, sg::Size box, Point origin, double rotation, double scaleX, double scaleY, const sg::Ground &ground) {
        // Turned about its pivot, which is elsewhere in a box of another size.
        const Affine linear = Affine::Turn(rotation) * Affine::Scale(scaleX, scaleY);
        const Point pivot{p.placed->pivotX * box.w, p.placed->pivotY * box.h}, turned = linear.Step(pivot);
        const Point corner{origin.x - pivot.x + turned.x, origin.y - pivot.y + turned.y};
        const Point xy = sg::AnchorFrom(ground, *p.placed, {corner.x + (p.placed->anchor % 3) * .5 * box.w, corner.y + (p.placed->anchor / 3) * .5 * box.h});
        SetTo(n, L"x", p.placed->x, xy.x);
        SetTo(n, L"y", p.placed->y, xy.y);
    }

    // Puts the groups round a node back to where they carry what is in them to the same places as before,
    // from the innermost outwards: each can have become another size, and so be one for the next.
    Refusal Settle(const Rest &was, int child) {
        for (int g = was.places[child].parent; g >= 0; child = g, g = was.places[g].parent) {
            const Rest now(d_, c_, attachments_);
            const sg::Size before = was.places[child].ground.box, after = now.places[child].ground.box;
            if (std::abs(before.w - after.w) < 1e-6 && std::abs(before.h - after.h) < 1e-6) break;
            if (const Refusal r = Hold(was.places[g], before, after); r != Refusal::None) return r;
        }
        return Refusal::None;
    }
    // Puts the group that was at `p`, and whose layers took up `before` and take up `after` now, so that it carries
    // them to the same places.
    Refusal Hold(const Place &p, sg::Size before, sg::Size after) {
        if (std::abs(before.w - after.w) < 1e-6 && std::abs(before.h - after.h) < 1e-6) return Refusal::None;
        if (p.placed->full) return Refusal::Around;
        Node *n = Find(&d_.nodes, p.placed->node->id);
        const sg::Size box{p.box.w / before.w * after.w, p.box.h / before.h * after.h};
        if (p.placed->width > 0) SetTo(n, L"width", p.placed->width, box.w);
        if (p.placed->height > 0) SetTo(n, L"height", p.placed->height, box.h);
        PutAt(n, p, box, BoxIn(p)({0, 0}));
        return Refusal::None;
    }

    sg::Document &d_;
    const Canvas &c_;
    sg::Attachments attachments_;
    bool wrong_ = false;  // a value is not a number
    double at_ = std::numeric_limits<double>::quiet_NaN();  // Drag::at
    std::wstring by_;                                        // Drag::by
    double byAt_ = 0;
    std::vector<Drag::Onto> onto_;                           // Drag::onto
    double grownX_ = 1, grownY_ = 1;  // how much larger the units of x and y have become (Follow)
};

}  // namespace

std::wstring Text(double v) {
    std::wstring s = Format(L"%.4f", v);
    s.erase(s.find_last_not_of(L'0') + 1);
    if (!s.empty() && s.back() == L'.') s.pop_back();
    return s == L"-0" ? L"0" : s;
}

Refusal Make(sg::Document *document, const Canvas &canvas, const Drag &drag) {
    if (!(canvas.width > 0 && canvas.height > 0)) return Refusal::Not;
    for (const double v : {drag.from.x, drag.from.y, drag.to.x, drag.to.y, drag.step})
        if (!std::isfinite(v)) return Refusal::Not;
    sg::Document next = *document;
    if (const Refusal r = Making(&next, canvas).Run(drag); r != Refusal::None) return r;
    *document = std::move(next);
    return Refusal::None;
}

Refusal Keep(sg::Document *document, const sg::Document &before, const Canvas &canvas, const std::wstring &id) {
    sg::Document next = *document;
    if (const Refusal r = Making(&next, canvas, &before).Keep(before, id); r != Refusal::None) return r;
    *document = std::move(next);
    return Refusal::None;
}

Refusal Respace(sg::Document *document, const sg::Document &before, const Canvas &canvas, const std::wstring &id) {
    if (!(canvas.width > 0 && canvas.height > 0)) return Refusal::Not;
    sg::Document next = *document;
    if (const Refusal r = Making(&next, canvas, &before).Respace(before, id); r != Refusal::None) return r;
    *document = std::move(next);
    return Refusal::None;
}

Refusal Carry(sg::Document *document, const sg::Document &before, const Canvas &canvas, const std::vector<std::wstring> &ids, bool close) {
    sg::Document next = *document;
    if (const Refusal r = Making(&next, canvas, &before).Carry(before, ids, close); r != Refusal::None) return r;
    *document = std::move(next);
    return Refusal::None;
}

Refusal Follow(sg::Document *document, const sg::Document &before, const Canvas &canvas, const sg::OwnSize &own) {
    if (!(canvas.width > 0 && canvas.height > 0)) return Refusal::Not;
    if (!sg::Attaches(before)) return Refusal::None;
    Canvas then = canvas;
    then.own = own;
    sg::Document next = *document;
    if (const Refusal r = Making(&next, canvas, &before).Follow(before, then); r != Refusal::None) return r;
    *document = std::move(next);
    return Refusal::None;
}

sg::Size Box(const sg::Document &document, const Canvas &canvas, const std::wstring &id) {
    if (!(canvas.width > 0 && canvas.height > 0)) return {};
    sg::Document d = document;
    return Making(&d, canvas).Box(id);
}

Refusal Cover(sg::Document *document, const sg::Document &before, const Canvas &canvas, const std::wstring &id, const std::wstring &over, Point from, Point to) {
    if (!(canvas.width > 0 && canvas.height > 0)) return Refusal::Not;
    sg::Document next = *document;
    if (const Refusal r = Making(&next, canvas, &before).Cover(before, id, over, from, to); r != Refusal::None) return r;
    *document = std::move(next);
    return Refusal::None;
}

}  // namespace app::scenedrag
