// Where the eyes are in a box the person drew over a layer's picture, and their three lines (project::Eye): the top
// edge of the upper lashes, the lashes' bottom edge where they meet the white or the iris, and the lower lid. What is
// found is where the person starts from, not an answer: they drag the lines' points onto the picture's own.
//
// No model and nothing learned: the lash band is what is much darker than the skin under the eye, the lines are the
// best paths across the box's columns along the edges each one is (light over dark, dark over light, eye over skin), and
// the lower lid is first found whole as an arch from corner to corner, so that the iris's own edges do not take it. The
// same pixels and box always give the same lines.
#pragma once

#include <array>
#include <vector>

#include "animelogon/scenedraft.h"

#include "projectfolder.h"

namespace app::eyefinder {

// The eyes in `box` (left, top, right, bottom, as parts of the picture's width and height) of a picture of
// scenedraft::Format::Color: none, one, or a pair side by side, left to right. Places are rounded to Eye::kUnit.
std::vector<project::Eye> Find(const animelogon::scenedraft::Pixels &picture, const std::array<double, 4> &box);

// The iris of an eye whose lines are where they belong, as an ellipse of which the lids leave a part to see: where the
// white beside it begins, all round, and what is inside is unlike that white. `found` is false where nothing stands out so:
// it is then one of a usual size in the middle of the eye, for the person to put right. The same pixels and lines always
// give the same.
struct FoundIris {
    project::Eye::Iris iris;
    bool found = false;
    double score = 0;  // how well it stands out, for measuring the finder
};
FoundIris FindIris(const animelogon::scenedraft::Pixels &picture, const project::Eye &eye);

// A line of an eye as it is drawn: a smooth curve (Catmull-Rom) from `from` through `points` to `to`, as `count` places
// along it, the first `from` and the last `to`.
std::vector<project::Eye::Point> Curve(const project::Eye::Point &from, const std::array<project::Eye::Point, project::Eye::kPoints> &points,
                                       const project::Eye::Point &to, int count);

}  // namespace app::eyefinder
