// How a format 2 panel is tilted (skin::Panel::rotateX, rotateY, perspective): drawn flat, its picture
// is then seen in perspective, each panel from an eye of its own in front of the middle of its box, so
// that it looks the same wherever it is placed. Panels stay one over another as they are ordered:
// nothing of one reaches into another, however the two are tilted.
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

// How a flat picture is seen: tilted by `x` degrees about a level line through `middle` -- its top goes away
// from the viewer when positive -- after `y` degrees about an upright one -- its right goes away when
// positive -- from an eye `eye` pixels in front of that middle, then moved by `shift`. The same as CSS's
// perspective(eye) rotateX(x) rotateY(y) about it, which the settings app's page draws it with (tilt.ts).
struct View {
    double x = 0.0, y = 0.0, eye = 1.0;
    Point middle, shift;

    Projection On() const {
        const auto [sa, ca, sb, cb] = Sides{x, y};
        const Projection tilted{cb, 0, 0, sa * sb, ca, 0, sb * ca / eye, -sa / eye, 1};
        return Projection::Move(-middle.x, -middle.y).Then(tilted).Then(Projection::Move(middle.x + shift.x, middle.y + shift.y));
    }
    // The point of the flat picture that is seen at (px, py): where a pointer is on it. Past where its plane
    // runs out of sight, a point far off the way there.
    Point Flat(double px, double py) const {
        const auto [sa, ca, sb, cb] = Sides{x, y};
        const double u = px - middle.x - shift.x, v = py - middle.y - shift.y;
        const double a = cb - u * sb * ca / eye, b = u * sa / eye, c = sa * sb - v * sb * ca / eye, d = ca + v * sa / eye;
        const double det = std::max(1e-3, a * d - b * c);
        return {middle.x + (u * d - b * v) / det, middle.y + (a * v - c * u) / det};
    }
    // The same of a picture `by` times as large, and of one that lies (dx, dy) further on.
    View Scaled(double by) const { return {x, y, eye * by, {middle.x * by, middle.y * by}, {shift.x * by, shift.y * by}}; }
    View Moved(double dx, double dy) const { return {x, y, eye, {middle.x + dx, middle.y + dy}, shift}; }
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
    View out{x, y, std::max(kEye * em / std::max(kLeastPerspective, perspective), nearest * kMostEnlarged / (kMostEnlarged - 1.0)), middle, {}};
    const Point went = out.On().At(held.x, held.y);
    out.shift = {held.x - went.x, held.y - went.y};
    return out;
}

}  // namespace animelogon::tilt
