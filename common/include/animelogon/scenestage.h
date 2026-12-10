// Where a scene is on a display, and where each of its nodes is there: the geometry the renderer draws
// by, worked out apart from drawing, so that whoever points at a scene, marks its layers or moves them
// reckons with exactly what is seen.
//
// A scene's stage lies on the display as its theme's fit and focal point say, by the rule every wallpaper
// is placed by (placement.h): a picture turned into a scene of its shape stays where it was.
#pragma once

#include <array>
#include <functional>
#include <string>
#include <vector>

#include "animelogon/scenegraph.h"
#include "animelogon/settings.h"

namespace animelogon::scenegraph {

struct Point {
    double x = 0, y = 0;
};
// x' = a x + c y + e, y' = b x + d y + f.
struct Affine {
    double a = 1, b = 0, c = 0, d = 1, e = 0, f = 0;
    static Affine Move(double x, double y) { return {1, 0, 0, 1, x, y}; }
    static Affine Scale(double x, double y) { return {x, 0, 0, y, 0, 0}; }
    static Affine Turn(double degrees);  // clockwise, as y goes down
    Point operator()(Point p) const { return {a * p.x + c * p.y + e, b * p.x + d * p.y + f}; }
    // Where a step leads, wherever it is taken.
    Point Step(Point p) const { return {a * p.x + c * p.y, b * p.x + d * p.y}; }
    // Whether it leaves nothing an area.
    bool Flat() const;
    // The way back. Of a flat one there is none: everything goes to (-1, -1), outside every box.
    Affine Inverse() const;
};
Affine operator*(const Affine &m, const Affine &n);  // n first, then m

// A rectangle: of a canvas in fractions of it, or of a wall in its pixels.
struct Area {
    double left = 0, top = 0, right = 1, bottom = 1;
    bool operator==(const Area &o) const { return left == o.left && top == o.top && right == o.right && bottom == o.bottom; }
};
// The displays of a wall spanning several, the primary one first, as fractions of the box round them all, when they leave
// part of it uncovered (an L of three: a corner nobody sees); none when they cover it all (a row, a column, a grid), on
// which every point of the box is on a display. At most kMaxWallDisplays: a wall of more is taken as covered.
constexpr size_t kMaxWallDisplays = 16;
std::vector<Area> WallDisplays(const std::vector<Area> &displays);

// How a theme has its wallpaper lie on the display.
struct Framing {
    Scaling fit = Scaling::Fill;
    Focus focus;
    // Spanning a wall that leaves part of the canvas uncovered, its displays (WallDisplays): a node pinned to the display
    // whose anchor's corner nobody would see is held at that corner of the display nearest it instead.
    std::vector<Area> displays;
    bool operator==(const Framing &o) const { return fit == o.fit && focus == o.focus && displays == o.displays; }
    bool operator!=(const Framing &o) const { return !(*this == o); }
};

// The stage on a canvas: the display's pixels, or a smaller picture of it.
struct Stage {
    double width = 0, height = 0;  // the stage, in points
    double canvasW = 0, canvasH = 0;
    Affine map;       // the stage's points onto the canvas
    double unit = 1;  // the canvas's pixels to a point of a node pinned to the display
    // The part of the canvas the stage can be seen on: all of it, or what is between the bars. Nodes
    // pinned to the display are seen on the bars as well.
    double left = 0, top = 0, right = 0, bottom = 0;
    std::vector<Area> displays;  // Framing::displays
};
Stage StageOn(const Document &document, double canvasW, double canvasH, const Framing &framing);

// What a node is placed in: its parent's units on the canvas, and how large the parent is in them.
struct Ground {
    Affine map;
    Size box;
    bool screen = false;  // the display itself, where x and y are percent of its height from the anchor's corner
    // The display's: the displays of a wall that leaves part of it uncovered (Framing::displays), in fractions of `box`.
    std::vector<Area> displays;
};
// For a node that is in no group: the stage as the camera shows it at the node's depth, or the display.
Ground GroundOf(const Stage &stage, const Frame &frame, const Placed &node);
// The corner (or the middle of a side, or the middle) of its ground a node's anchor names: of the whole ground, or on a
// wall with a corner nobody sees, where that point is on no display, the same point of the display nearest it.
Point AnchorCorner(const Ground &ground, int anchor);
// The point of its ground a node's anchor is held at, from its x and y; and back.
Point AnchorAt(const Ground &ground, const Placed &node, Point xy);
Point AnchorFrom(const Ground &ground, const Placed &node, Point at);
// A node's box, box.w x box.h in its own units, on the canvas: placed by its anchor (or in the middle when
// it fills its parent), then scaled and turned about its pivot.
Affine PlaceIn(const Ground &ground, const Placed &node, Size box);
// What a group's children are placed in, given where the group itself is.
Ground Inside(const Ground &ground, const Placed &group, const Affine &place, Size box, const OwnSize &own);

// A node where it is at a moment.
struct Place {
    const Placed *placed = nullptr;
    int parent = -1;  // the group it is in, by its index in the list
    Ground ground;
    Size box;         // in its own units
    Affine map;       // its box onto the canvas
    bool sized = false;   // it has an area there; a group that holds nothing has none
    bool hidden = false;  // it is not drawn, by its own opacity or condition or by those of a group it is in
    Point Pivot() const;                   // the point it turns about, on the canvas
    std::array<Point, 4> Corners() const;  // its own top left, top right, bottom right and bottom left
};
// Every node of `frame`, which is to outlive them, a group before what is in it, in drawing order.
std::vector<Place> Places(const Frame &frame, const OwnSize &own, const Stage &stage);

// How much of an image or a mask there is at a point of it, u and v from 0 to 1 across and down: its
// alpha, or what it lets through.
using Coverage = std::function<double(const std::wstring &asset, double u, double v)>;
// Which places of a layer with a rig, as it is at rest, are seen at a point of its box, or outside it, now
// that it is bent: none, one, or several where strands overlap. All in fractions of the box.
using Unbend = std::function<std::vector<Point>(const Placed &layer, Point at)>;
std::vector<Point> PlacesAt(const rig::Mesh &mesh, const std::vector<rig::Place> &posed, Point at);
// The nodes that can be seen at a point of the canvas, the topmost first: pictures and fills that cover it
// by more than a trace, with their masks and opacity and those of the groups they are in. Never groups
// themselves, nor particles; what effects do to a picture is left out. Without `unbend`, layers with a rig
// are where they are at rest.
std::vector<const Node *> Under(const Frame &frame, const OwnSize &own, const Stage &stage, Point at, const Coverage &coverage,
                                const Unbend &unbend = nullptr);

}  // namespace animelogon::scenegraph
