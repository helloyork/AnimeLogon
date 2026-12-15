// Where a scene is on a display, and where each of its nodes is there: the geometry the renderer draws
// by, worked out apart from drawing, so that whoever points at a scene, marks its layers or moves them
// reckons with exactly what is seen.
//
// A scene's stage lies on the display as its theme's fit and focal point say, by the rule every wallpaper
// is placed by (placement.h): a picture turned into a scene of its shape stays where it was.
#pragma once

#include <array>
#include <functional>
#include <map>
#include <memory>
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

// --- What is attached to a layer ---
//
// A node attached to a layer (attach) is placed in that layer's box as the box is at rest: its x, y, rotation and scale
// are in the units of that box, from its top left, whatever the layer's own place, turn and scale are, and it goes with
// the layer. The box is as large as it is written: where motions make it larger, what is attached grows with it. Besides, it goes with a bone of it: where that takes the node's pivot, and turned as that turns, but as
// large as it is, so that a hairpin does not swell as the head breathes. Or with no bone named, it lies on the layer's
// mesh and is bent as the picture under it is: the same at every point, so a closed eye stays on its face to the pixel.
// It stays where it is in the order things are drawn in, and has its own opacity, effects and condition.

// How far a box goes on out of sight beyond its left, top, right and bottom side, in boxes: 0 where a side is the end of what
// there is to see, and rig::Hold::kFree where it is inside what can be seen and may be anywhere. `box` carries the unit
// square onto the target, whose part that can be seen is `height` high; `beyond` is how far a point is outside its sides.
std::array<float, 4> RoomOf(const Affine &box, const std::function<double(int side, Point p)> &beyond, double height);
// What of the picture of a layer with a rig, seen through its mask, reaches the sides of its box; null when it is not known.
using Reaches = std::function<std::shared_ptr<const rig::Edges>(const Placed &layer)>;

// What lies on a layer's mesh, bent with it. Its points are first placed as if the mesh were at rest (Ground), and each
// of them is then taken to where the mesh has it.
struct Warp {
    std::shared_ptr<const rig::Bending> by;
    Affine box;  // the layer's box, as a unit square, onto what the points are on
    Point operator()(Point p, int *last = nullptr) const;  // `last` as for rig::Surface::At
};
// Where a point comes to through them all, the first one first. `last`, for points one after another: one for each warp,
// from -1.
Point Through(const std::vector<Warp> &warps, Point p, std::vector<int> *last = nullptr);
// What they do at a point as one turn, size and move: for what is placed there but not bent.
Affine Near(const std::vector<Warp> &warps, Point p);

// What an attached node goes with at a moment, in the units of what it is written in (its group's, or the canvas). All of
// it is there whether or not the layer is seen.
struct Ride {
    Affine map;               // the layer's box at rest, in its own units, with the bone's move, onto those units
    Size box;                 // how large that box is
    std::vector<Warp> warps;  // what bends it there, its group's not among them
    bool screen = false;      // the layer is placed by the display, and seen on the bars as well
};
// What a node is placed in: `ground`, or for an attached node what it is attached to as that is at rest; what bends it
// besides is its ride's warps, whose boxes `ground.map` takes to the canvas. Of a bone's move, all of it is in this.
Ground Held(const Ground &ground, const Placed &node);

struct Place;
// Works out what the attached nodes of a frame go with (Placed::ride). Keeps of the rigs what finding a place on their
// meshes takes, and nothing of a frame: what it makes depends on the frame, the sizes, the stage and the time alone.
class Attachments {
public:
    Attachments() = default;
    explicit Attachments(Rigs rigs, Reaches reaches = {}) { Use(std::move(rigs), std::move(reaches)); }
    // The rigs of the document whose frames are to come. One that is missing holds what is attached to it still. Without
    // `reaches` a layer cut off by the edge of what can be seen is taken to move there as its bones do (rig::Hold).
    void Use(Rigs rigs, Reaches reaches = {});
    void Place(Frame *frame, const OwnSize &own, const Stage &stage, double time) const;
    // The ground on the canvas (Place::ground) of a node attached to the layer at `host`, and to that bone of it or to its
    // mesh, whose pivot is to be at `pivot` on the canvas: placed in this so that it is there, it is there once attached.
    Ground On(const scenegraph::Place &host, const std::wstring &bone, Point pivot, const OwnSize &own, const Stage &stage, double time) const;
private:
    std::shared_ptr<const rig::Surface> SurfaceOf(const std::wstring &rig) const;
    rig::Hold HoldOf(const Placed &layer, const Affine &box, bool screen, const Stage &stage) const;
    Rigs rigs_;
    Reaches reaches_;
    mutable std::map<const rig::Rig *, std::shared_ptr<const rig::Surface>> surfaces_;
};
// Whether anything in the document is attached to a layer.
bool Attaches(const Document &document);
// The frames of a document (scenegraph::Evaluate, EvaluateAll, AtRest) with what is attached in them where it is.
Frame FrameOn(const Document &document, const Values &values, const Inputs &inputs, const Attachments &attachments, const OwnSize &own,
              const Stage &stage, bool all = false);
Frame RestOn(const Document &document, const Values &values, const Attachments &attachments, const OwnSize &own, const Stage &stage);

// A node where it is at a moment.
struct Place {
    const Placed *placed = nullptr;
    int parent = -1;  // the group it is in, by its index in the list
    Ground ground;    // of one that is bent by a mesh, with the turn, the size and the move that has at its pivot
    Size box;         // in its own units
    Affine map;       // its box onto the canvas
    bool sized = false;   // it has an area there; a group that holds nothing has none
    bool hidden = false;  // it is not drawn, by its own opacity or condition or by those of a group it is in
    bool screen = false;  // it is seen on the bars as well (Stage)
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
