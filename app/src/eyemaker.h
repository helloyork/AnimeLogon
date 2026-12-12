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

struct Made {
    RECT area{};  // the part of the picture the three lie over, in its pixels
    animelogon::scenedraft::Pixels eye, skin, lashes;  // of that size
    animelogon::rig::Rig skinRig, lashesRig;           // their meshes, over that area
};
// False, with `why` a sentence for a log, when the lines make no eye: a line without a length, or no height.
bool Make(const animelogon::scenedraft::Pixels &picture, const std::vector<project::Eye> &eyes, const project::EyeStyle &style, Made *out, std::wstring *why);

// How high an eye is open, in the picture's pixels.
double HeightOf(const animelogon::scenedraft::Pixels &picture, const project::Eye &eye);

}  // namespace app::eyemaker
