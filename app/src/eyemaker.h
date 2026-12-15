// Eyes that can close, made of a picture that has them open (project::Eye: where they are, and their three lines).
//
// Three pictures go over the figure, one on another, all over one and the same part of it:
//   the eye    the white and the iris as they are painted, going on a little past the lids. It does not move.
//   the skin   the face round the eye, open where the eye is seen. Behind the upper lashes, where none of it shows, lies
//              the eyelid: the skin that will cover the eye, pressed into the width of the lashes. Closing draws it out
//              down to the closed line, and the lower lid up to meet it, so the eye is covered, not squashed.
//   the lashes the upper lashes alone, see-through as far as they are thin. Closing takes them down to the closed line
//              and bends them to it.
// Open, the three give back the picture that is under them. Closing is a shape (rig.h) of the skin's mesh and of the
// lashes', one for each eye, at any weight from 0 to 1.
//
// With EyeStyle::gaze a fourth lies between the eye and the skin, so that the lids cover it wherever it goes and however
// far they are closed:
//   the iris   with its pupil and its highlights, going on under the lids. The eye under it is white where it was.
// It looks about by two shapes of its mesh, both eyes at once, whose weights have the picture's own gaze at their middle,
// 0.5: kLookAcross goes from the left side of the face to the right, kLookUp from down to up. A third, always whole, takes
// back the halves of the two (kLookMiddle). Along the lids the iris slides instead of coming out from under them.
//
// What the skin is under the lashes and over the eye, the picture does not say. It is put together of what is beside the
// eye (Fill): strands of hair that cross the eye go on, flat skin stays flat. No model, nothing learned.
//
// The same picture, lines and style always give the same pictures and meshes. From any thread.
#pragma once

#include <windows.h>

#include <string>
#include <vector>

#include "animelogon/rig.h"
#include "animelogon/scenedraft.h"

#include "projectfolder.h"

namespace app::eyemaker {

// The shapes' ids, by the side of the picture the eye is on; a single eye is the left one.
constexpr const wchar_t *kShapes[project::kMostEyes] = {L"left", L"right"};
// And of those on the figure's own mesh (Shapes).
constexpr const wchar_t *kOnFigure[project::kMostEyes] = {L"blink-left", L"blink-right"};
// The iris's.
constexpr const wchar_t *kLookAcross = L"look-across", *kLookUp = L"look-up", *kLookMiddle = L"look-middle";

// What the person painted on the skin the eyes are covered with: colours over a part of the picture, see-through where
// nothing was painted. It lies over what is put together, whenever that is.
struct Repair {
    int x = 0, y = 0;  // where in the picture its top left corner is
    animelogon::scenedraft::Pixels paint;
    bool Any() const { return paint.width > 0; }
};
// A stroke of it: a round brush along `points`, places in the picture's pixels. What it puts there is the one colour the
// skin has at `from`, or with `clone` what lies as far from each place as `from` is from the first of the points.
struct Stroke {
    std::vector<std::pair<double, double>> points;
    double radius = 4, softness = 0.5, strength = 1;
    std::pair<double, double> from;
    bool clone = false;
};

struct Made {
    RECT area{};  // the part of the picture the three lie over, in its pixels
    animelogon::scenedraft::Pixels eye, skin, lashes;  // of that size
    animelogon::rig::Rig skinRig, lashesRig;           // their meshes, over that area
    // With EyeStyle::gaze, of the eyes that have an iris (project::Eye); without pixels where none has.
    animelogon::scenedraft::Pixels iris;
    animelogon::rig::Rig irisRig;
};
// False, with `why` a sentence for a log, when the lines make no eye: a line without a length, or no height.
// `repair` (or null) is what was painted, with `stroke` (or null) painted on it first.
bool Make(const animelogon::scenedraft::Pixels &picture, const std::vector<project::Eye> &eyes, const project::EyeStyle &style, Made *out, std::wstring *why,
          Repair *repair = nullptr, const Stroke *stroke = nullptr);

// Where a stroke can change how the eyes close: a mask over `area`, a part of the picture in its pixels, 255 where it can.
// Close round the eyes, as far as the closing lids uncover skin, and over the eye as far as the eyelid comes down; what is
// below keeps its own colours, as it is seen whether the eye is open or closed. At the end round the eyes the mask falls
// off, and takes as much less of a stroke. A stroke paints nowhere else. Without pixels where
// the lines make no eye.
animelogon::scenedraft::Pixels Reach(const animelogon::scenedraft::Pixels &picture, const std::vector<project::Eye> &eyes, const project::EyeStyle &style, RECT *area);

// The other way, for an eye too small to be taken apart: the shapes of `mesh`, the figure's own, that close the eyes as it
// is, pressed into a line with the skin above drawn down over them. Those that move nothing are left out.
std::vector<animelogon::rig::Shape> Shapes(const animelogon::rig::Mesh &mesh, const animelogon::scenedraft::Pixels &picture, const std::vector<project::Eye> &eyes,
                                           const project::EyeStyle &style);
// Where that mesh needs its points closest, as a mask over the picture (project::MeshSetup::finer).
animelogon::scenedraft::Pixels Round(const animelogon::scenedraft::Pixels &picture, const std::vector<project::Eye> &eyes);
// Eyes less high than this, in the picture's pixels, are not taken apart.
constexpr double kLeastHeight = 8;

// How high an eye is open, in the picture's pixels.
double HeightOf(const animelogon::scenedraft::Pixels &picture, const project::Eye &eye);

}  // namespace app::eyemaker
