// The bones of a layer of a project's scene as the person draws them, and the rig (animelogon/rig.h) made of
// them. A person sees chains: a lock of hair, an arm. Each is a line of joints that hangs from a bone of
// another chain or from nothing. What a layer's rig file holds is enough to have them back, so a project
// keeps nothing else: the bones of the chain "bone-2" are "bone-2-1", "bone-2-2" ... from its root on.
//
// An edit changes the chains, then the mesh and the weights are made anew for all of them (Make). That takes
// a tenth of a second for a large picture, so it is done beside the window's thread, from things that do not
// change; what comes out goes into the scene in one step (sceneedit::Bend).
//
// Whatever no chain holds would follow the nearest one, a face the hair beside it. So until the person has
// drawn what is to stay, a chain of its own lies through the middle of the rest of the figure ("rest"), and holds
// what is told from the strands by its colours (Bound), but for a passage beside them, as wide as they swing far
// there: skin and cloth that went from all to nothing at once would be creased. It is laid anew with every chain that is drawn, and is the person's own once they have changed it ("torso"). Then, and as soon as they
// have drawn any bone that only bends at its joints, the bones alone decide.
//
// Places are in the layer's box, 0 to 1 across and down.
#pragma once

#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "animelogon/rig.h"
#include "animelogon/scenedraft.h"
#include "animelogon/scenegraph.h"

#include "json.h"

namespace app::rigedit {

struct Point {
    double x = 0, y = 0;
};

struct Chain {
    std::wstring id;
    bool stiff = false;             // bends only at its joints (rig::Bone::stiff)
    std::wstring on;                // the chain it hangs from, or empty
    int bone = 0;                   // and the bone of it, from 0
    std::vector<Point> joints;      // one more than it has bones
    std::vector<std::wstring> was;  // the id each bone had in the rig this came from, empty for a new one
    int bones() const { return (int)joints.size() - 1; }
};

struct Skeleton {
    // The box in units of rig.h, for lengths and angles.
    double width = animelogon::rig::kUnits, height = animelogon::rig::kUnits;
    std::vector<Chain> chains;  // a later one is drawn in front
    Chain *Find(const std::wstring &id);
};
Skeleton Of(const animelogon::rig::Rig &rig);
// The bones for the rig, each parent before what hangs from it.
std::vector<animelogon::rig::Bone> BonesOf(const Skeleton &s);

// The chains that hold what nobody has drawn a bone for: laid by itself, and once it was changed.
constexpr const wchar_t *kRest = L"rest", *kTorso = L"torso";

// What an edit is made from. None of it changes while that is done.
struct From {
    std::shared_ptr<const animelogon::rig::Rig> rig;  // null for a layer that has none yet
    animelogon::scenedraft::PixelsRef picture, mask;  // the layer's, the mask null for none
    double margin = 0;                                // MarginOf
    // Those the rig was made for, where they are others; without `rigPicture` they are the same.
    animelogon::scenedraft::PixelsRef rigPicture, rigMask;
    // How the person set the mesh up (project::MeshSetup): how much closer its points are, how far it reaches past what
    // the picture shows as a part of its longer side (0 for as far as by itself), where the points are closer still
    // (rig::MeshOptions::finer), and what no bone that sways may move, each mask over the picture or null for none.
    double detail = 1, outward = 0;
    animelogon::scenedraft::PixelsRef finer, still;
    // Whether the person locked the mesh: an edit of the bones binds them to the mesh the rig has, which only then is
    // made anew, so that what was done to its vertices (the shapes) stays exactly as it was.
    bool locked = false;
    // With `stillWas`, the rig there is was made with `rigStill` rather than `still`.
    bool stillWas = false;
    animelogon::scenedraft::PixelsRef rigStill;
};

using Written = std::vector<std::pair<std::wstring, std::wstring>>;

// What came of it.
struct Made {
    // A sentence for the person: an edit that cannot be made. Nothing else is set then.
    std::wstring why;
    // The rig, or null when no bone is left.
    std::shared_ptr<const animelogon::rig::Rig> rig;
    // The bones and the chains there were before and are still, by the ids they had and have.
    std::vector<std::pair<std::wstring, std::wstring>> bones, chains;
    std::vector<std::wstring> drawn;  // the chains drawn or parted from another, for the page to select
    // How a chain that was drawn sways: its id, and the attributes of its <sway>.
    std::vector<std::pair<std::wstring, Written>> sways;
    // Bones taken out that moved their whole chain, by the ids they had, and the bones that do it now.
    std::vector<std::pair<std::wstring, std::wstring>> swayed;
    // The shapes of the rig there was that the new one does not have: a mesh made anew carries each over (CarryShapes)
    // unless it is too coarse or too far from where the shape moved points.
    std::vector<std::wstring> lost;
    // The shapes made (rigpaint.h EditShapes), and what the person calls them.
    std::vector<std::pair<std::wstring, std::wstring>> named;
};

// A rig taken as it is, with the bones and chains the one before it had.
Made Same(animelogon::rig::Rig rig);

// Edits as the page sends them, made together or not at all; none at all makes the same bones' mesh and
// weights anew, for a picture that has changed. Joints are counted from 0, a chain's root, and a bone has the
// number of the joint it begins at.
//   draw {points, parts, stiff, from: {chain, at}, sway}   a chain along a line; `parts`, how many bones, or 0
//                                  for as many as its length and bends ask for; `from`, the joint it was begun
//                                  at: from the last joint of a chain of its kind it goes on with that chain
//                                  With `single` it is one bone from the first point to the last and never goes on
//                                  with a chain; it hangs from what `from` says, else from the bone `bone` of the
//                                  chain `on`, else from the nearest
//   joint {chain, at, to}          a joint moved to a place
//   split {chain, at, to}          a joint more, in the bone `at`, at `to` or in its middle
//   join {chain, at}               a joint less
//   parts {chain, parts}           so many bones along the same line
//   remove {chains}                what hung from one hangs from what that hung from
//   drop {chain, at}               one bone out: what hung from it hangs from what it hung from, and the one before it in
//                                  its chain reaches on over where it was
//   stiff {chain, on}              bends only at its joints, or all along
//   parent {chain, at, on, bone}   hangs from another bone, or with an empty `on` from nothing: the chain, or with `at`
//                                  past its first bone, that one and those after it as a chain of their own
//   unpaint {}                     the weights as they are made by themselves
//   weigh {chain, kind, points, radius, strength, locked}   a stroke of the weights' brush (rigpaint.h), `kind`
//                                  being raise, lower or smooth; only together with others of it
//   shapeAdd, sculpt ...            edits of the rig's shapes (rigpaint.h EditShapes); only together with others of
//                                  them and strokes of the weights' brush, and `drawn` names the shapes made
// What was painted stays through all the others, where there still is something.
// From any thread.
Made Make(const From &from, const std::vector<json::Value> &edits);

// The mesh bound to the bones, as everything here does it: by rig::Bind, and where the chain "rest" is the only one
// that bends at its joints alone, with all it has to hold told from the picture. `bones` are placed as a rig keeps
// them, so a rig's own give the weights it had before anyone painted. `how` as rig::Rig has it: 1 for that, 2 for that
// with the hair also told by how its strands run on into parts of other colours, 3 for 2 with strands that share hair
// passing into one another as far as they sway apart in the strongest wind (rig::Resting::wind), 4 for 3 with the passage
// from what rests to the hair setting in gradually and the hair's bones giving way to it before it (rig::Resting::giving),
// any of which is 0 where there is no such chain; 0 for the bones alone.
//
// `still` (a mask over the picture, or null) says what no chain that bends all along may move: as much of each vertex as
// it says rests, with the chain "rest", or with the chains that bend at their joints alone where there is none, the
// passage to what moves lying outside it (StillOf). From 1 on.
bool Bound(const animelogon::rig::Mesh &mesh, const std::vector<animelogon::rig::Bone> &bones, const animelogon::scenedraft::Pixels *picture,
           const animelogon::scenedraft::Pixels *mask, int how, animelogon::rig::Rig *out, std::wstring *why,
           const animelogon::scenedraft::Pixels *still = nullptr);

// How much of each vertex of `mesh` the mask `still` over its picture's box says rests: 0 to 1, by the mask at the
// vertex's place. Empty without a mask, or for one that says nothing anywhere.
std::vector<double> StillOf(const animelogon::rig::Mesh &mesh, const animelogon::scenedraft::Pixels *still);

// How far beyond a layer's outline its mesh has to reach, in parts of the layer's height: as far as its effects
// push the picture outwards before it is bent. It goes up in steps, so that a slider moved a little makes no
// other mesh; 0 where the margin a mesh has anyway is enough.
double MarginOf(const animelogon::scenegraph::Document &document, const animelogon::scenegraph::Node &layer);

// The chains for the page: an array of {id, name, named, stiff, on, bone, joints: [[x, y], ...], bones}, `on` empty for
// none, and `bones` the person's name for each bone, empty for none. The person's names for them are in `names` as
// "<asset>/<chain>" and "<asset>/bone:<bone>".
void Write(json::Writer &w, const animelogon::rig::Rig &rig, const std::wstring &asset, const std::map<std::wstring, std::wstring> &names);
// Its shapes for the page: an array of {id, name, named, moves}, `moves` how many vertices it moves. The person's names
// for them are in `names` as "<asset>/shape:<shape>".
void WriteShapes(json::Writer &w, const animelogon::rig::Rig &rig, const std::wstring &asset, const std::map<std::wstring, std::wstring> &names);
// What the person calls a shape of the rig `asset`: the name they gave it, or "Shape <n>" for one made as "shape-<n>".
std::wstring ShapeName(const std::wstring &asset, const std::wstring &shape, const std::map<std::wstring, std::wstring> &names);
// Where the joints are in a pose, as JSON: by chain, the x and y of each joint one after the other.
std::wstring JointsOf(const animelogon::rig::Rig &rig, const std::vector<animelogon::rig::BonePose> &pose);

// And how each bone lies in a pose: by chain six numbers a bone, one after the other: the matrix, row by row, that takes
// a step at rest to the step it is there, in units of the mesh, and where its head is, x and y in the layer's box. That
// is the joint it begins at unless the bone itself is moved.
std::wstring FramesOf(const animelogon::rig::Rig &rig, const std::vector<animelogon::rig::BonePose> &pose);

// The scene with the bones of `layer` only `part` as far from rest as they are: 0 for at rest, 1 for as it is.
// For the stage, while joints are moved.
std::string Held(const std::string &document, const std::wstring &layer, double part);
// The scene with `layer` showing the shape `shape` of its rig at its whole weight, and none of the others, whatever
// moves them: a shape is edited as it is at its whole weight (rigpaint.h).
std::string Shown(const std::string &document, const std::wstring &layer, const std::wstring &shape);
// The scene with the shapes `ids` of `layers` at one weight, whatever moves them.
std::string Weighed(const std::string &document, const std::vector<std::wstring> &layers, const std::vector<std::wstring> &ids, double weight);
// The scene with nothing drawn over `layer`: what stands after it, in the groups it is in too, is hidden, but for `keep`
// and what that is in.
std::string Uncovered(const std::string &document, const std::wstring &layer, const std::wstring &keep);

}  // namespace app::rigedit
