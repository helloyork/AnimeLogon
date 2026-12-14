// How a format 2 panel is tilted: drawn flat, its picture is then seen in perspective. Either at two angles
// (skin::Panel::rotateX, rotateY, perspective), each panel from an eye of its own in front of the middle of
// its box; or on a plane of its own (skin::Panel::plane), which a person gives it by its four corners, to lie
// on something in the wallpaper. Both look the same wherever the panel is placed. Panels stay one over another
// as they are ordered: nothing of one reaches into another, however the two are tilted.
#pragma once

#include <algorithm>
#include <cmath>

namespace animelogon::tilt {

// How far that eye is from the panel, in em, at a perspective of 1; twice the perspective, from half as
// far. The same as a folded reflection's, so that the same number looks the same in both.
constexpr double kEye = 12.0;
// The least perspective worked out, from so far away that nothing of it is seen: none.
constexpr double kLeastPerspective = 0.001;
// The most any of it is enlarged: a wide panel tilted far towards an eye close by would reach it, and past
// it has no picture.
constexpr double kMostEnlarged = 3.0;

struct Point {
    double x = 0.0, y = 0.0;
};
struct Box {
    double left = 0.0, top = 0.0, right = 0.0, bottom = 0.0;
};

// A plane seen in perspective: (x, y) goes to ((a x + b y + c) / w, (d x + e y + f) / w), with
// w = g x + h y + i.
struct Projection {
    double a = 1, b = 0, c = 0, d = 0, e = 1, f = 0, g = 0, h = 0, i = 1;

    // Where a point in front of the eye is seen, as all of a panel's box is.
    Point At(double x, double y) const {
        const double w = g * x + h * y + i;
        return {(a * x + b * y + c) / w, (d * x + e * y + f) / w};
    }
    // This one first, then `next`.
    Projection Then(const Projection &next) const {
        const Projection &p = *this, &q = next;
        return {q.a * p.a + q.b * p.d + q.c * p.g, q.a * p.b + q.b * p.e + q.c * p.h, q.a * p.c + q.b * p.f + q.c * p.i,
                q.d * p.a + q.e * p.d + q.f * p.g, q.d * p.b + q.e * p.e + q.f * p.h, q.d * p.c + q.e * p.f + q.f * p.i,
                q.g * p.a + q.h * p.d + q.i * p.g, q.g * p.b + q.h * p.e + q.i * p.h, q.g * p.c + q.h * p.f + q.i * p.i};
    }
    static Projection Move(double x, double y) { return {1, 0, x, 0, 1, y, 0, 0, 1}; }
    static Projection Scale(double s) { return {s, 0, 0, 0, s, 0, 0, 0, 1}; }
    // All that `r` covers once seen. What is round a panel -- its shadows, the room its picture has for them --
    // may reach past the eye, where nothing is seen: `r` is taken as far as kNearest (At's w) in front of it.
    static constexpr double kNearest = 0.05;
    Box Covers(const Box &r) const {
        Box out{1e30, 1e30, -1e30, -1e30};
        const Point corners[] = {{r.left, r.top}, {r.right, r.top}, {r.right, r.bottom}, {r.left, r.bottom}};
        const auto depth = [&](const Point &p) { return g * p.x + h * p.y + i - kNearest; };
        const auto take = [&](const Point &p) {
            const Point q = At(p.x, p.y);
            out = {std::min(out.left, q.x), std::min(out.top, q.y), std::max(out.right, q.x), std::max(out.bottom, q.y)};
        };
        for (int k = 0; k < 4; ++k) {
            const Point &p = corners[k], &q = corners[(k + 1) % 4];
            const double here = depth(p), there = depth(q);
            if (here >= 0.0) take(p);
            if ((here < 0.0) == (there < 0.0)) continue;
            const double share = here / (here - there);
            take({p.x + (q.x - p.x) * share, p.y + (q.y - p.y) * share});
        }
        return out;
    }
};

// The sine and cosine of a tilt's two angles, in degrees.
struct Sides {
    double sa, ca, sb, cb;

    Sides(double x, double y) : sa(std::sin(Radians(x))), ca(std::cos(Radians(x))), sb(std::sin(Radians(y))), cb(std::cos(Radians(y))) {}
    static double Radians(double degrees) { return degrees * 3.14159265358979323846 / 180.0; }
};

// How a flat picture is seen about one of its points: what lies (x, y) from that point is seen
// ((a x + b y) / w, (d x + e y) / w) from where the point is, w = 1 + g x + h y being how far away it is,
// the point itself at 1.
struct Plane {
    double a = 1, b = 0, d = 0, e = 1, g = 0, h = 0;

    double Depth(double x, double y) const { return 1.0 + g * x + h * y; }
    Point At(double x, double y) const {
        const double w = Depth(x, y);
        return {(a * x + b * y) / w, (d * x + e * y) / w};
    }
    // How many times as large as it is flat what lies (x, y) from the point is seen.
    double Enlarged(double x, double y) const { return std::sqrt(std::max(0.0, a * e - b * d) / std::pow(std::max(1e-6, Depth(x, y)), 3.0)); }
    // The same plane about another of its points, (x, y) from this one.
    Plane About(double x, double y) const {
        const double w = Depth(x, y);
        const Point s = At(x, y);
        return {(a - s.x * g) / w, (b - s.x * h) / w, (d - s.y * g) / w, (e - s.y * h) / w, g / w, h / w};
    }
    // That of a picture `by` times as large.
    Plane Scaled(double by) const { return {a, b, d, e, g / by, h / by}; }
    bool operator==(const Plane &o) const { return a == o.a && b == o.b && d == o.d && e == o.e && g == o.g && h == o.h; }
    bool operator!=(const Plane &o) const { return !(*this == o); }
};

// Tilted by `x` degrees about a level line through the point -- its top goes away from the viewer when
// positive -- after `y` degrees about an upright one -- its right goes away when positive -- from an eye `eye`
// pixels in front of it. The same as CSS's perspective(eye) rotateX(x) rotateY(y) about it.
inline Plane Angled(double x, double y, double eye) {
    const auto [sa, ca, sb, cb] = Sides{x, y};
    return {cb, 0.0, sa * sb, ca, sb * ca / eye, -sa / eye};
}

// How a reflection lies, as a person gives it by its two far corners: what is `u` along the edge it is mirrored
// across, from the edge's middle, and `d` beyond the edge, drawn flat, goes to ((u + s d) / w, b d / w),
// w = 1 + c d. The edge itself stays where it is, and what runs along it goes on running alongside it.
struct Lie {
    double s = 0, b = 1, c = 0;
    Plane On() const { return {1.0, s, 0.0, b, 0.0, c}; }
    bool operator==(const Lie &o) const { return s == o.s && b == o.b && c == o.c; }
    bool operator!=(const Lie &o) const { return !(*this == o); }
};

// How a whole flat picture is seen: on `plane` about `middle`, then moved by `shift`. The settings app's page
// draws it the same way (tilt.ts).
struct View {
    Plane plane;
    Point middle, shift;

    Projection On() const {
        const Projection seen{plane.a, plane.b, 0, plane.d, plane.e, 0, plane.g, plane.h, 1};
        return Projection::Move(-middle.x, -middle.y).Then(seen).Then(Projection::Move(middle.x + shift.x, middle.y + shift.y));
    }
    // The point of the flat picture that is seen at (px, py): where a pointer is on it. Past where its plane
    // runs out of sight, a point far off the way there.
    Point Flat(double px, double py) const {
        const double u = px - middle.x - shift.x, v = py - middle.y - shift.y;
        const double a = plane.a - u * plane.g, b = plane.b - u * plane.h, c = plane.d - v * plane.g, d = plane.e - v * plane.h;
        const double det = std::max(1e-3 * std::min(1.0, plane.a * plane.e - plane.b * plane.d), a * d - b * c);
        return {middle.x + (u * d - b * v) / det, middle.y + (a * v - c * u) / det};
    }
    // The same of a picture `by` times as large, and of one that lies (dx, dy) further on.
    View Scaled(double by) const { return {plane.Scaled(by), {middle.x * by, middle.y * by}, {shift.x * by, shift.y * by}}; }
    View Moved(double dx, double dy) const { return {plane, {middle.x + dx, middle.y + dy}, shift}; }
};

// How a panel is seen whose em is `em` pixels: from kEye em away at a `perspective` of 1, but never so near
// that any of `reaches`, all of it that must be seen -- its box, and its reflection -- is enlarged more than
// kMostEnlarged times. It is moved so that `held` stays where it is: when what the panel holds grows or
// shrinks, the box changes away from the point its anchor holds.
inline View Of(double x, double y, double perspective, double em, Point middle, Point held, const Box &reaches) {
    const Sides s{x, y};
    double nearest = 0.0;
    for (const double px : {reaches.left - middle.x, reaches.right - middle.x})
        for (const double py : {reaches.top - middle.y, reaches.bottom - middle.y}) nearest = std::max(nearest, py * s.sa - px * s.sb * s.ca);
    const double eye = std::max(kEye * em / std::max(kLeastPerspective, perspective), nearest * kMostEnlarged / (kMostEnlarged - 1.0));
    View out{Angled(x, y, eye), middle, {}};
    const Point went = out.On().At(held.x, held.y);
    out.shift = {held.x - went.x, held.y - went.y};
    return out;
}

// The nearest any of a panel's box comes on a plane of its own, the point it is held by being at 1: what the
// panel holds may grow past where its plane would reach the eye, and has no picture there.
constexpr double kNearestDepth = 0.1;

// How a panel is seen on `plane`, which is told about the point its anchor holds (`held`) and in em, `em`
// pixels long. That point stays where it is, and when what the panel holds grows or shrinks, it goes on
// lying on the same plane.
inline View Of(const Plane &plane, double em, Point middle, Point held, const Box &box) {
    Plane p = plane.Scaled(em);
    double nearest = 1.0;
    for (const double x : {box.left - held.x, box.right - held.x})
        for (const double y : {box.top - held.y, box.bottom - held.y}) nearest = std::min(nearest, p.Depth(x, y));
    if (nearest < kNearestDepth) {
        const double by = (1.0 - kNearestDepth) / (1.0 - nearest);
        p.g *= by, p.h *= by;
    }
    const Point at = p.At(middle.x - held.x, middle.y - held.y);
    return {p.About(middle.x - held.x, middle.y - held.y), middle, {held.x + at.x - middle.x, held.y + at.y - middle.y}};
}

}  // namespace animelogon::tilt
