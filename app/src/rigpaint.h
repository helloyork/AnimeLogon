// Weights painted by the person over those that are made by themselves (rigedit.h). What a person paints is
// how much a place follows a whole chain; which bones of the chain that is stays what their places along it
// give. A rig's file says nothing of what was painted, and need not: it is what differs from the weights the same
// bones and mesh get by themselves. So it is found again, and carried over to the mesh a later edit makes.
#pragma once

#include <array>
#include <string>
#include <utility>
#include <vector>

#include "animelogon/rig.h"

#include "json.h"

namespace app::rigedit {

struct Stroke {
    animelogon::rig::BrushKind kind = animelogon::rig::BrushKind::Raise;
    std::wstring chain;
    std::vector<std::pair<double, double>> dabs;  // in the layer's box, as far apart as the page wants them
    double radius = 0.05;                         // as a part of the box's longer side
    double strength = 0.25;                       // of one dab at its middle; nothing at its rim
    std::vector<std::wstring> locked;             // chains that keep what they have
};
// As the page sends it: rigedit.h Make, weigh.
Stroke StrokeOf(const json::Value &edit);
// As rig::Brush, for a chain. What nothing else holds goes to the chain it hangs from. Returns how many vertices changed.
// The weights a chain gets by itself, which it takes long to find, are kept for the strokes after it on the same mesh.
size_t Paint(animelogon::rig::Rig *rig, const Stroke &stroke);
// Forgets what Paint kept, so that the next stroke finds it anew. For tests.
void ForgetBound();

// How much of each vertex a chain has, 0 to 1, or would have after `stroke`, which is told sooner than it is
// painted; nothing for a chain there is not.
std::vector<double> TotalsOf(const animelogon::rig::Rig &rig, const std::wstring &chain, const Stroke *stroke = nullptr);
// The members of the answer to the page's projectWeights {chain, stroke, mesh} (host_rig.cpp): "weights", TotalsOf
// the chain, after the stroke where there is one, as two hexadecimal digits a vertex; and with `mesh`, "mesh":
// {width, height, points, triangles}, the box and the places of the vertices in units, x and y one after the other,
// and three vertices a triangle. Places go as whole numbers: the shortest decimals for the fractions of the box they
// are would take a tenth of a second to write.
void WriteWeights(json::Writer &w, const animelogon::rig::Rig &rig, const json::Value &asked);

// How much more of each vertex each chain has than by itself, less where others took it.
struct Painted {
    animelogon::rig::Mesh mesh;
    std::vector<std::wstring> chains;
    std::vector<float> more;  // the chains of the first vertex, then those of the next; empty when nothing was painted
};
// `picture`, `mask` and `still` are those the rig was made for (rigedit.h Bound).
Painted PaintedOf(const animelogon::rig::Rig &rig, const animelogon::scenedraft::Pixels *picture, const animelogon::scenedraft::Pixels *mask,
                  const animelogon::scenedraft::Pixels *still = nullptr);
// Puts it on a rig that was just bound, whose chains had the ids `chains` says (was, is).
void Carry(const Painted &painted, const std::vector<std::pair<std::wstring, std::wstring>> &chains, animelogon::rig::Rig *rig);

// So with the shapes of a rig (rig.h), which move vertices of the mesh they were made over. The shapes of `was` put on
// the mesh of `now`, made anew: a vertex of the new mesh goes as far as the old one's triangle under its place went there,
// or as the nearest old vertex close beside it. A shape whose points of the old mesh would then be off, all told, by more
// than half of how far it moved them, because the new mesh is too coarse there or does not reach them, is left out and
// named in `lost`. On the same mesh every shape is as it was.
void CarryShapes(const animelogon::rig::Rig &was, animelogon::rig::Rig *now, std::vector<std::wstring> *lost);

// --- shapes, as the person makes them ---
// A shape is edited as it looks at its whole weight, with the bones at rest: a vertex is where it rests and its offset
// put together, and a stroke or a drag moves what is seen under it there. Offsets are kept in units (rig.h), rounded
// once an edit is done. Places come in the layer's box, 0 to 1 across and down; lengths as parts of its longer side.
//
// Edits as the page sends them (rigedit.h Make), made one after another:
//   shapeAdd {name}                 a shape that moves nothing yet, `made` its id ("shape-<n>")
//   shapeDuplicate {shape, name}    a copy of one, `made` its id
//   shapeRemove {shape}
//   shapeReset {shape}              it moves nothing any more
//   shapeMirror {shape, axis}       left for right about the upright line through `axis` across the box, each vertex
//                                   taking what the shape does at the place opposite; refused where the mesh is not there
//                                   for most of what it moved
//   sculpt {shape, kind, points, radius, softness, strength, axis}   a stroke of the deform brush. `kind`: push (what is
//                                   under the brush goes with it from one point to the next), smooth (each offset towards
//                                   those of the vertices beside it) or restore (towards none); `strength` of one point at
//                                   the brush's middle, `softness` how much of the radius falls off towards its rim. With
//                                   `axis`, every point is brushed at the place opposite too, mirrored.
//   shapeDrag {shape, vertices, move: [x, y], scale: [x, y], turn, about: [x, y]}   the vertices taken where they are,
//                                   scaled and turned about `about` (turn in degrees, clockwise as seen), then moved
// A brush reaches only what hangs together, along the mesh's edges, with the vertex nearest its middle: not a strand
// lying over a face.
bool IsShapeEdit(const json::Value &edit);
struct ShapesMade {
    std::vector<std::wstring> made;                              // the ids of the shapes made, in order
    std::vector<std::pair<std::wstring, std::wstring>> named;    // and what the person calls them
    std::wstring why;                                            // a sentence for the person, where one cannot be made
};
// False, with `why`, when one of the edits cannot be made; the rig may be changed in part then.
bool EditShapes(animelogon::rig::Rig *rig, const std::vector<json::Value> &edits, ShapesMade *out);
// What a shape moves, by vertex, in units; all 0 for a shape there is not.
std::vector<std::array<int, 2>> OffsetsOf(const animelogon::rig::Rig &rig, const std::wstring &shape);

}  // namespace app::rigedit
