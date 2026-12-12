// A layer of a picture bent by bones: hair that sways, a sleeve, a chest that breathes. Everything that
// is computation is here and nothing that draws: a mesh over the layer's outline, how much each of its
// points follows each bone, where the points are for a pose of the bones, a pose that sways, and the
// file that keeps it all. Whoever draws the layer draws the mesh's triangles, each point showing the
// place of the picture it has at rest.
//
//   BuildMesh -> Bind -> (Brush) -> Write ... Read -> Solve -> Deform
//
// A moment of a moving layer is worked out from that moment alone: AddSway is a function of the time,
// Solve and Deform of the pose and of how much of each shape there is. Nothing is carried from one frame
// to the next.
//
// Shapes. Besides its bones a rig may have shapes: an eyelid closed, a mouth open. A shape says how far
// some of the mesh's points move from where they rest; a layer shows each shape by a weight, 0 for none
// of it and 1 for all, and the points move by every shape's offsets times its weight first, then are
// bent by the bones as if they rested there. So a blink still turns with the head.
//
// Coordinates. Bones and the results are in the layer's box: x and y from 0 to 1, left to right and top
// to bottom. Inside, places are whole numbers of units: the box's longer side is kUnits long and the
// shorter one in proportion, so that a turn is a turn whatever the box's shape. Angles are in degrees,
// clockwise as seen.
//
// The same on every processor: the mesh comes from whole numbers, the weights from additions,
// multiplications, divisions and square roots alone, which IEEE 754 rounds the same everywhere, and
// both are kept as whole numbers. So one layer and one set of bones give the same file on x64 and on
// ARM64. A pose uses sines and cosines, whose last bits may differ between the two: far less than a
// thousandth of a pixel, and never stored.
//
// The file (little-endian, no padding; exactly as long as its counts say):
//
//   32 bytes    u32 "ALRG" | u32 version (1, or 2 with shapes) | u32 width | u32 height | u32 bones |
//               u32 vertices | u32 triangles | u32 how
//               width, height: the box in units; the longer is kUnits
//               how: how the weights were made that nobody painted (Rig::how), 0 to 4
//   56 a bone   32 bytes id (a-z 0-9 -, then zeros) | i32 parent | i32 headX | i32 headY | i32 tailX |
//               i32 tailY | u32 1 when it is stiff, else 0
//               parent: an earlier bone's index, or -1; head and tail at rest, in units, up to one
//               kUnits outside the box
//   16 a vertex u16 x | u16 y | u8 bone[4] | u16 weight[4]
//               x, y: the place at rest, in units, which is also the place in the picture; weights
//               from large to small, adding up to 65535, each of another bone; an unused slot is 0, 0
//   6 a triangle u16 vertex[3], clockwise as seen, in the order they are drawn
// Version 2 goes on:
//   4 bytes     u32 shapes, 1 to kMaxShapes
//   36 a shape  32 bytes id (as a bone's) | u32 moves, 0 to the vertices; then 6 a move:
//               u16 vertex | i16 x | i16 y
//               vertex: each one once, in increasing order; x, y: how far it goes at the shape's whole
//               weight, in units, from -kUnits to kUnits and not both 0. A vertex not listed stays.
// A rig without shapes is written as version 1, the file it always was.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "animelogon/scenedraft.h"

namespace animelogon::rig {

constexpr size_t kMaxBones = 64, kMaxVertices = 8192, kMaxTriangles = 16384, kMaxId = 32, kMaxShapes = 16;
constexpr int kWeights = 4;         // at most this many bones move a vertex
constexpr int kUnits = 16383;       // the box's longer side
constexpr int kWholeWeight = 65535;  // what a vertex's weights add up to

constexpr uint32_t kMagic = 0x47524C41;  // "ALRG"
constexpr size_t kHeaderBytes = 32, kBoneBytes = 56, kVertexBytes = 16, kTriangleBytes = 6;
constexpr size_t kShapeBytes = 36, kMoveBytes = 6;
constexpr size_t kMaxBytes = kHeaderBytes + kMaxBones * kBoneBytes + kMaxVertices * kVertexBytes + kMaxTriangles * kTriangleBytes + 4 +
                             kMaxShapes * (kShapeBytes + kMaxVertices * kMoveBytes);

// A bone as the document has it. Bones form a forest, each parent before its children. A child whose
// head lies at its parent's tail carries on from it: such a chain bends as one smooth curve.
struct Bone {
    std::wstring id;  // as ids are in a scene: a-z, 0-9 and -, at most kMaxId
    int parent = -1;  // an index before this bone's own, or -1
    double headX = 0, headY = 0, tailX = 0, tailY = 0;
    // A stiff bone keeps what is along it straight, and only the surroundings of its joints bend: a
    // head, an upper arm. One that is not bends along its whole length: hair, a ribbon, a hem.
    bool stiff = false;
};

struct Vertex {
    uint16_t x = 0, y = 0;  // in units
};

struct Mesh {
    int width = 0, height = 0;        // the box in units
    std::vector<Vertex> vertices;
    std::vector<uint16_t> triangles;  // three vertices each, clockwise as seen
};

// What moves one vertex. Weights from large to small; unused slots are bone 0 with weight 0.
struct Binding {
    std::array<uint8_t, kWeights> bone{};
    std::array<uint16_t, kWeights> weight{};
};

// A bone at rest, as the weights were made for it.
struct BoundBone {
    std::wstring id;
    int parent = -1;
    int headX = 0, headY = 0, tailX = 0, tailY = 0;  // in units
    bool stiff = false;
};

// A bone's change from its rest, relative to its parent: turned around its head, then moved in the
// parent's frame, scaled along and across itself. What a bone does, its children do with it.
struct BonePose {
    double rotation = 0;               // degrees
    double x = 0, y = 0;               // in widths and heights of the box
    double scaleX = 1, scaleY = 1;     // along the bone, across it
};

// A shape: where some of the mesh's points go, at its whole weight, from where they rest.
struct Shape {
    std::wstring id;  // as a bone's
    struct Move {
        uint16_t vertex = 0;
        int16_t x = 0, y = 0;  // in units
    };
    std::vector<Move> moves;  // by vertex, increasing
};

struct Rig {
    Mesh mesh;
    std::vector<BoundBone> bones;
    std::vector<Binding> bindings;  // one a vertex
    std::vector<Shape> shapes;      // none, or up to kMaxShapes
    // How its weights were made, so that they can be made again and what was painted be told from them: 0 by the
    // bones alone, 1 with a chain that holds what rests (Resting), 2 as 1 with the hair told also by how its strands run,
    // 3 as 2 with chains that sway passing into one another where they share hair (Resting::wind), 4 as 3 with the rest
    // setting in gradually where it meets the hair, whose bones give way to it before it (Resting::giving).
    // Another way to make them takes another number. Bind itself says 1 for all of the latter.
    int how = 0;
};
constexpr int kHows = 5;

// Whether the bones can be bound: how many, their ids, parents before children, each with a length,
// and none far outside the box.
bool CheckBones(const std::vector<Bone> &bones, std::wstring *why);

// --- The mesh (rig_mesh.cpp) ---

struct MeshOptions {
    // How far apart the points inside are, as a part of the box's longer side. The outline follows the
    // picture as closely as that allows. A mesh that would have more than kMaxVertices is made with
    // points further apart, and in the end without the gaps.
    double spacing = 1.0 / 64;
    // How far past the picture's visible pixels the outline runs, in its pixels; 0 for 1.5% of the longer
    // side. Whatever effects move further outward than this before the layer is bent is cut off. Between two parts of the picture closer than twice the margin it stays on
    // each one's own side, so that they remain apart.
    double margin = 0;
    int visible = 3;  // a pixel counts from this much alpha, of 255: what is left out is never seen
    // Where the points are to lie closer together: a mask over the picture's box, of any size, 0 for as `spacing`
    // says and 255 for `finest` times closer, in proportion between. A face's eyes and mouth need far more points to
    // close and open than the hair round them does to sway. Null for none, which makes the mesh it always was.
    const scenedraft::Pixels *finer = nullptr;
    double finest = 6;
};

// A mesh over every visible pixel of `picture`: its alpha, or the values of a mask. With `mask`, only
// where that lets something through too; it may be of another size. `bones` (optional) makes the
// points denser along them. Separate parts and holes stay so; a hole or a gap shorter than half the
// spacing is meshed over, which shows nothing. Fails when the pixels are not valid or none is visible.
bool BuildMesh(const scenedraft::Pixels &picture, const scenedraft::Pixels *mask, const std::vector<Bone> *bones,
               const MeshOptions &options, Mesh *out, std::wstring *why);

// --- The weights (rig_weights.cpp) ---

// The mesh bound to the bones. Along a chain, each place follows the bones around it by a quadratic
// B-spline whose knots are the joints, so that the chain's turns give a curve without corners; from
// the bones, the weights spread through the mesh as heat does, so around a gap and never across it,
// and square to the outline of a strand. Between two chains the nearer takes over entirely, so that
// what lies at one is not moved at all by the other. A separate part no bone touches
// keeps its shape: all its vertices have one and the same binding, that of the nearest place which is
// bound, so it moves and turns as a whole with what is beside it.
//
// The triangles are put in drawing order: those of a later chain in front where strands overlap, and within a chain
// what its tip moves.
// Fails when CheckBones does, or when no bone touches the mesh.
//
// With `resting`, what goes with some of the bones is said from outside, however near others are: a body and the hair
// on it. Those bones share it between them, and the others what is left.
//
// With `wind` as well, the others are bound for swaying so: two of them that share hair, two lines drawn through one
// lock, would each go their own way up to the middle between them and shear the hair there. So where they come apart in
// that wind, what lies between them passes from one to the other over 2.7 times as far as they come apart at most,
// each chain having it as at the place along it nearest to it. Chains far apart, or that move alike, keep to themselves.
struct Resting {
    std::vector<uint8_t> bones;  // by bone, whether it is one of them; whole chains
    // By vertex, 0 to 1, given the mesh as it is bound to the others alone.
    std::function<std::vector<double>(const Rig &moving)> much;
    // Poses at moments of the strongest wind they are made for, one value a bone each; empty for none.
    using Wind = std::function<std::vector<std::vector<BonePose>>(const std::vector<BoundBone> &bones)>;
    Wind wind;
    // By vertex, whether it is in hair that one of the others is drawn through: only there do they pass into one
    // another, not over a face or a sleeve between two locks. Empty for everywhere.
    std::vector<uint8_t> hair;
    // A vertex keeps four bones, and where something rests the others keep three. With poses of the strongest wind here,
    // the fourth of them gives way before the place where what rests has a part, over kPassage times as far as the vertex
    // goes in that wind, as the passage to what rests is wide at least; empty for at once there.
    Wind giving;
};
bool Bind(const Mesh &mesh, const std::vector<Bone> &bones, Rig *out, std::wstring *why, const Resting *resting = nullptr);
// `values`, one a vertex, evened out over the mesh as far as `reach` says at each vertex (in units): the solution of
// (Laplacian + hold) s = hold * values, with a hold of a vertex's area over its reach squared. What changes evenly
// stays as it is, inside the mesh; a corner is rounded over about its reach. A reach of 0 keeps a vertex's value.
std::vector<double> Evened(const Mesh &mesh, const std::vector<double> &values, const std::vector<double> &reach);
// The triangles in their drawing order, as Bind puts them, and put so again after the weights were changed.
std::vector<uint16_t> DrawingOrder(const Rig &rig);
void SortTriangles(Rig *rig);

enum class BrushKind { Raise, Lower, Smooth };
struct BrushDab {
    BrushKind kind = BrushKind::Raise;
    int bone = 0;
    double x = 0, y = 0;     // the middle, in the box
    double radius = 0.05;    // as a part of the box's longer side
    double strength = 0.25;  // 0..1 at the middle, none at the rim
};
// One dab of a brush on one bone's weight. It reaches only what hangs together with the mesh under its
// middle inside its radius, so not the strand beside it. The other bones of a vertex give way or fill
// up in proportion; those with a true in `locked` (one a bone, or empty) keep their weight, and the
// brush's bone itself when it is locked. What nothing else holds goes to the bone's parent, or stays
// when it has none. Returns how many vertices changed.
size_t Brush(Rig *rig, const BrushDab &dab, const std::vector<bool> &locked);

// --- The pose (rig_pose.cpp) ---

// What a pose (BonePose, above) does to the places each bone holds, ready to be blended (below).
struct BoneMotion {
    float real[2]{1, 0};       // cosine and sine of half its turn
    float dual[2]{};           // its move: the dual part of a unit dual quaternion, in units
    float stretch[4]{};        // its scale less the identity, row by row, before the turn
    float head[2]{};           // where it is at rest, in units: what the scale holds still
};

// The skinning. A vertex v with weights w of bones b is moved by
//     u = v + sum w * stretch(b) * (v - head(b))        the scales, blended as they are
//     (r, d) = sum w * (real(b), dual(b))                the turns and moves: dual quaternion blending
//     v' = turn(r / |r|) u + 2 (r0 d0 - r1 d1, r0 d1 + r1 d0) / |r|^2
// Blending the turned places themselves, as is usual, pulls a vertex between two bones towards the
// joint: by 13% of the width where a joint is bent 60 degrees, and it closes altogether at 180.
// Blending the motions turns it around the joint by the angle in between, at the distance it has.
// In the plane this costs no more. Turns are counted through, not taken the shorter way round, so a
// bone may turn past 180 degrees.
std::vector<BoneMotion> Solve(const Rig &rig, const std::vector<BonePose> &pose);

struct Place {
    float x = 0, y = 0;  // in the box; may lie outside it
};
// Where every vertex is: `out` has room for one a vertex. `shapes` has a weight for each of the rig's shapes, or is
// empty for none of them; each vertex goes by its offsets times those weights first and is then bent as if it rested
// there. At rest, with no shape weighed, this is exactly RestPlace.
void Deform(const Rig &rig, const std::vector<BoneMotion> &motions, Place *out, const std::vector<float> &shapes = {});
inline Place RestPlace(const Mesh &mesh, const Vertex &v) {
    return {(float)v.x / (float)mesh.width, (float)v.y / (float)mesh.height};
}

// Where a place at rest, in units, is that one bone alone holds: its joints, say.
Place Moved(const Mesh &mesh, const BoneMotion &motion, double x, double y);

// --- What lies on the mesh (rig_surface.cpp) ---

// The mesh at rest as a surface that other things lie on: which of its triangles a place is in.
class Surface {
public:
    explicit Surface(std::shared_ptr<const Rig> rig);
    // A place at rest, by the mesh: the shares of a triangle's corners in the place itself or, beyond the mesh, in the
    // nearest of it, which is `offX`, `offY` away, in units.
    struct Spot {
        std::array<uint16_t, 3> vertex{};
        std::array<double, 3> part{1, 0, 0};
        double x = 0, y = 0, offX = 0, offY = 0;  // x, y: the place on the mesh, in units
    };
    // In the box. `last` is the triangle the place before was in or nearest to, from -1, and then the one of this: for
    // places one after another, as a grid's are, it is mostly the same or near.
    Spot At(double x, double y, int *last = nullptr) const;
    const Rig &rig() const { return *rig_; }
private:
    struct Box {
        float left, top, right, bottom;
        int first = 0, count = 0;  // of `order_`, or with none its two halves: the next one and `other`
        int other = 0;
    };
    int Split(int first, int last, std::vector<std::array<float, 2>> *middles);
    std::shared_ptr<const Rig> rig_;
    std::vector<Box> boxes_;
    std::vector<int> order_;  // triangles
};

// What of a layer's picture, seen through its mask, reaches the sides of its box: the left, the top, the right and the
// bottom one, each along it from its top or its left.
struct Edges {
    static constexpr int kPlaces = 256;
    std::array<std::array<uint8_t, kPlaces>, 4> sides{};
    double At(int side, double along) const;  // 0 to 1
};
// As Sides in effects.hlsl makes them. `cover` is how much there is to see at a place of a box of w x h pixels.
Edges EdgesOf(const std::function<double(double x, double y)> &cover, double w, double h);
Edges EdgesOf(const scenedraft::Pixels &picture, const scenedraft::Pixels *mask);  // null: no mask

// A figure that the picture cuts off stays joined to that edge however its bones move it: its points are held back near the
// sides that its picture reaches. mesh_vs.hlsl does this as a layer is drawn; what is attached to one has to know of it.
struct Hold {
    static constexpr float kFree = 1e6f;
    std::array<float, 4> room{kFree, kFree, kFree, kFree};  // how far the picture goes on out of sight beyond each side, in boxes
    std::shared_ptr<const Edges> edges;
    bool Any() const { return edges && *std::min_element(room.begin(), room.end()) < 1; }
    // Where a place that rests at (restX, restY) is, once the bones and shapes would have it at (x, y); all in the box.
    std::array<double, 2> Held(double x, double y, double restX, double restY) const;
};

// A surface as a pose of the bones and the shapes have it, and where what lies on it goes: with the triangle it is in, as
// the picture there does, to the last bit of it; beyond the mesh as the bones that hold the nearest place of it take it.
class Bending {
public:
    Bending(std::shared_ptr<const Surface> surface, std::vector<BonePose> pose, std::vector<float> shapes, Hold hold = {});
    struct At {
        double x = 0, y = 0;
    };
    At Where(double x, double y, int *last = nullptr) const;  // both in the box; `last` as for Surface::At
    At Where(const Surface::Spot &spot) const;                // what Surface::At gave for a place
    // The turn there, in radians, and how much larger things are: what suits something that is not bent itself.
    void Turned(double x, double y, double *turn, double *scale) const;
    bool Still() const { return still_; }  // nothing is elsewhere than at rest
    const Surface &surface() const { return *surface_; }
    const std::vector<BonePose> &pose() const { return pose_; }
    const std::vector<float> &shapes() const { return shapes_; }
    const std::vector<BoneMotion> &motions() const { return motions_; }
    const Hold &hold() const { return hold_; }
    At Taken(int bone, double x, double y) const;  // where a place goes that holds on to one bone alone
private:
    struct Blend {
        double r = 1, z = 0, dx = 0, dy = 0;
        double stretch[4]{}, ox = 0, oy = 0;  // the stretch, and where it takes the place (0, 0)
        At operator()(double x, double y) const;
    };
    Blend Held(const Surface::Spot &spot) const;
    std::shared_ptr<const Surface> surface_;
    std::vector<BonePose> pose_;
    std::vector<float> shapes_;
    Hold hold_;
    std::vector<BoneMotion> motions_;
    std::vector<Place> places_;
    bool still_ = true;
};

// --- The fringe ---

// The mesh ends where its picture does, and between two strands close together, where it leaves the one for
// the other, even at pixels both have a part in. A triangle has no soft edge, so drawn smaller than it is
// the picture would lose a little there. A fringe is a narrow seam of triangles around the mesh, a pixel or
// two wide: drawn after the mesh, each pixel once and only where neither has been drawn, it makes the layer
// at rest the whole picture again, and keeps the edges of strands that move apart as soft as they are.
struct Fringe {
    std::vector<uint16_t> border;     // the mesh's vertices that have a twin further out, numbered after the mesh's own
    std::vector<uint16_t> triangles;  // three vertices each, of the mesh and of the twins
    std::vector<std::array<uint16_t, 2>> edges;  // the border's edges, clockwise as seen, by their places in `border`
    std::vector<Place> outward;       // the way from each vertex in `border` to its twin, at rest, for a width of one unit
    // How wide it can be at each vertex in `border` once what lies opposite has moved away, in units: about midway to it
    // at rest. Any wider it would show the edge of the next strand, and take that along as a dotted line.
    struct Room {
        float wide = 1e6f;
        float apart = 0;  // at rest, between the vertex `of` and the place `part` of the way from one to another, in `border`
        uint16_t of = 0, from = 0, to = 0;
        float part = 0;
    };
    std::vector<Room> room;
};
// Nothing is added along the sides of the box, where the picture itself ends.
Fringe FringeOf(const Mesh &mesh);
// Where the twins are, `width` units out from the mesh as it is posed, or less (Room), and which places at rest they show: one
// each for every vertex in `border`. A twin whose triangle would be a sliver is at its vertex.
void PlaceFringe(const Mesh &mesh, const Fringe &fringe, const Place *posed, double width, Place *twins, Place *atRest);

// --- The sway ---

// Swaying as hair does in a light wind: nothing at the root, most at the tip, and the tip late, so that
// a wave runs down the strand. It is given by how the strand looks, not by how many bones it has: the
// same numbers give the same movement to three bones and to eight.
struct Sway {
    double strength = 12;       // how far the tip turns to either side at most, in degrees
    double period = 6;          // seconds until everything repeats exactly
    int swings = 1;             // how many times it swings to and fro in that time
    double lag = 0.3;           // how far the tip is behind the root, in swings
    double irregularity = 0.3;  // 0 for an even swing, 1 for one that hardly repeats within the period
    double lean = 0;            // how far the tip is turned all the time, in degrees
    double phase = 0;           // a head start, in swings: strands side by side differ a little
    uint32_t seed = 0;          // another irregularity
};

// Adds the sway at `time` (seconds) to the rotations of bone `root` and of everything that hangs from
// it. Continuous in the time with all its changes, the period's end included, where it is exactly what
// it was at its start.
void AddSway(const std::vector<BoundBone> &bones, int root, const Sway &sway, double time, std::vector<BonePose> *pose);

// --- The file (rig_asset.cpp) ---

// The rig as its file. Empty when it is not one Read would take.
std::vector<uint8_t> Write(const Rig &rig);
// Takes any bytes: checks the header, the counts against the limits, the length, and every value the
// file holds, so that what it gives is safe to use without another look. `out` is changed only on
// success.
bool Read(const uint8_t *bytes, size_t size, Rig *out, std::wstring *why);

}  // namespace animelogon::rig
