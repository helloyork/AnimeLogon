#include "scenedrag.h"

#include <algorithm>
#include <cmath>
#include <cwchar>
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
    Rest(const sg::Document &d, const Canvas &c)
        : frame(sg::AtRest(d)), places(sg::Places(frame, c.own, sg::StageOn(d, c.width, c.height, c.framing))) {}
    int IndexOf(const std::wstring &id) const {
        for (size_t i = 0; i < places.size(); ++i)
            if (places[i].placed->node->id == id) return (int)i;
        return -1;
    }
};

// A node's box in its ground's units.
Affine Within(const Place &p) { return sg::PlaceIn({Affine{}, p.ground.box, p.ground.screen}, *p.placed, p.box); }

// Whether a node takes the box it is in: one that fills it, or a fill or particles without a size.
bool Takes(const Place &p) {
    const auto kind = p.placed->node->kind;
    return p.placed->full || ((kind == sg::NodeKind::Fill || kind == sg::NodeKind::Particles) && p.placed->width <= 0 && p.placed->height <= 0);
}

class Making {
public:
    Making(sg::Document *d, const Canvas &c) : d_(*d), c_(c) {}

    Refusal Run(const Drag &drag) {
        const std::set<std::wstring> ids(drag.ids.begin(), drag.ids.end());
        if (ids.empty() || (drag.kind != Kind::Move && ids.size() != 1)) return Refusal::Gone;
        for (const std::wstring &id : ids) {
            const Rest was(d_, c_);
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

    Refusal Keep(const sg::Document &before, const std::wstring &id) {
        const Rest was(before, c_);
        const int at = was.IndexOf(id);
        if (at < 0) return Refusal::Gone;
        const Refusal r = Settle(was, at);
        return r == Refusal::None && wrong_ ? Refusal::Not : r;
    }

private:
    Refusal One(const Rest &was, int at, const Drag &drag) {
        const Place &p = was.places[at];
        if (!p.sized) return Refusal::Not;
        if (Takes(p) && !drag.free) return Refusal::Fills;
        Node *n = Find(&d_.nodes, p.placed->node->id);
        const Affine within = Within(p), onto = p.ground.map, back = onto.Inverse();
        const Point step{drag.to.x - drag.from.x, drag.to.y - drag.from.y};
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
            const Point pivot = within({p.placed->pivotX * box.w, p.placed->pivotY * box.h}), a = back(drag.from), b = back(drag.to);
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

    // Sets a property that is `now` at rest: as it is written, or through the keys or the drive that set it.
    void SetTo(Node *n, const wchar_t *property, double now, double to) {
        for (sg::Motion &m : n->motions) {
            if (m.property != property || (m.kind != sg::MotionKind::Keys && m.kind != sg::MotionKind::Drive)) continue;
            // Sizes grow in proportion; places and angles move along.
            const bool size = now > 0 && (!wcscmp(property, L"width") || !wcscmp(property, L"height"));
            const auto change = [&](std::wstring *value) {
                double v = 0;
                if (!Number(*value, &v)) wrong_ = true;
                else *value = Text(size ? v * to / now : v + to - now);
            };
            for (sg::Key &k : m.keys) change(&k.value);
            if (m.kind == sg::MotionKind::Drive) {
                change(&m.from);
                change(&m.to);
            }
            return;
        }
        Put(n, property, Text(to));
    }

    // Places a node, whose box is `box` large now, so that its own top left corner comes to `origin` in its
    // ground's units, turned and scaled as it is.
    void PutAt(Node *n, const Place &p, sg::Size box, Point origin) {
        // Turned about its pivot, which is elsewhere in a box of another size. The angle is the one there
        // was, or the one just set: nothing else is turned about that corner.
        const Affine linear = Affine::Turn(p.placed->rotation) * Affine::Scale(p.placed->scaleX, p.placed->scaleY);
        const Point pivot{p.placed->pivotX * box.w, p.placed->pivotY * box.h}, turned = linear.Step(pivot);
        const Point corner{origin.x - pivot.x + turned.x, origin.y - pivot.y + turned.y};
        const Point xy = sg::AnchorFrom(p.ground, *p.placed, {corner.x + (p.placed->anchor % 3) * .5 * box.w, corner.y + (p.placed->anchor / 3) * .5 * box.h});
        SetTo(n, L"x", p.placed->x, xy.x);
        SetTo(n, L"y", p.placed->y, xy.y);
    }

    // Puts the groups round a node back to where they carry what is in them to the same places as before,
    // from the innermost outwards: each can have become another size, and so be one for the next.
    Refusal Settle(const Rest &was, int child) {
        for (int g = was.places[child].parent; g >= 0; child = g, g = was.places[g].parent) {
            const Rest now(d_, c_);
            const sg::Size before = was.places[child].ground.box, after = now.places[child].ground.box;
            if (std::abs(before.w - after.w) < 1e-6 && std::abs(before.h - after.h) < 1e-6) break;
            const Place &p = was.places[g];
            if (p.placed->full) return Refusal::Around;
            Node *n = Find(&d_.nodes, p.placed->node->id);
            const sg::Size box{p.box.w / before.w * after.w, p.box.h / before.h * after.h};
            if (p.placed->width > 0) SetTo(n, L"width", p.placed->width, box.w);
            if (p.placed->height > 0) SetTo(n, L"height", p.placed->height, box.h);
            PutAt(n, p, box, Within(p)({0, 0}));
        }
        return Refusal::None;
    }

    sg::Document &d_;
    const Canvas &c_;
    bool wrong_ = false;  // a value is not a number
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
    if (const Refusal r = Making(&next, canvas).Keep(before, id); r != Refusal::None) return r;
    *document = std::move(next);
    return Refusal::None;
}

}  // namespace app::scenedrag
