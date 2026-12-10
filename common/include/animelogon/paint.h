// An area of a picture, made by hand: where an effect works, or what a cut-out layer is. A brush that can
// keep to the picture's edges, picking by a click or two, changes to a whole area, and the two pictures a
// cut-out becomes. No model: only the picture's own colours and edges, on the processor.
//
// An area is a mask (scenedraft::Format::Mask): 0 where it is not, 255 where it is, soft in between. It
// lies over the whole picture, and may have another size than it. Places and lengths are in the mask's
// pixels, x to the right and y down; the middle of the first pixel is at 0.5, 0.5.
//
// The same calls give the same bytes: whatever the number of threads, and however the points of a stroke
// were divided among calls. Nothing here keeps anything between calls but Stroke, waits, or touches a
// file, and everything may run on any thread; what is shared (Guide) does not change once made.
#pragma once

#include <windows.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

#include "animelogon/scenedraft.h"

namespace animelogon::paint {

// The most threads a call uses; what is small stays on the caller's.
constexpr int kThreads = 8;

// --- The picture, made ready once (paint_guide.cpp) ---

// What the tools need to know of a picture, at the size of the mask over it. Made when a tool is taken up,
// and kept as long as the picture stays.
class Guide;
using GuideRef = std::shared_ptr<const Guide>;
// Null when `picture` is not valid or not in colour, or the size is not one a mask can have.
GuideRef MakeGuide(const scenedraft::PixelsRef &picture, int maskWidth, int maskHeight, int threads = kThreads);

// --- The brush (paint_stroke.cpp) ---

struct Brush {
    double radius = 40;    // at full pressure, 0.5 to 2048
    double softness = 0.5;  // 0: a hard rim, one pixel wide; 1: falling off from the middle
    double strength = 1;   // how far one stroke goes towards all or nothing, however often it crosses itself
    bool erase = false;
    // How strictly the stroke keeps to what it began on: 0 paints everything within the brush; towards 1,
    // smaller differences of colour stop it. 0.6 suits most pictures, 0.85 what is dark on dark. The place
    // of the press says what is meant, and the rest of the way need only stay near it. Small holes the
    // stroke went all round, a bubble or a spark, are closed at its end. Needs a guide of the mask's size.
    double keep = 0;
    // What the pen's pressure changes: 0 nothing, 1 from nothing at no pressure.
    double pressureSize = 0, pressureStrength = 0;
};

struct Point {
    double x = 0, y = 0;
    double pressure = 1;  // 0..1; a mouse's is 1
};

// A part of a mask as it was: enough to take a change back, and to make it again.
struct Patch {
    RECT area{};
    std::vector<uint8_t> bytes;  // one a pixel, rows as wide as the area, no padding
};
// Puts the patch into the mask and what was there into the patch: undo, and the next time redo. False,
// with nothing changed, when it does not fit.
bool Swap(scenedraft::Pixels *mask, Patch *patch);

// One stroke, from the press to the release. It paints on the mask it is given, in place, and says what
// it touched; the mask must stay and be changed by nobody else until the stroke is gone. The path is a
// smooth curve along the points; how far apart they are does not show.
class Stroke {
public:
    Stroke(scenedraft::Pixels *mask, const Brush &brush, GuideRef guide = nullptr);
    ~Stroke();
    Stroke(const Stroke &) = delete;
    Stroke &operator=(const Stroke &) = delete;

    // The points that came since the last time. Returns the part of the mask that changed, empty when
    // none did: what is to be shown again, and no more.
    RECT Add(const Point *points, size_t count);
    // The release: the last half step of the way. Points after it are ignored.
    RECT End();
    // Everything touched since the press, and how it was before.
    RECT Touched() const;
    Patch Before() const;

private:
    struct State;
    std::unique_ptr<State> s_;
};

// --- Picking (paint_pick.cpp) ---

struct Click {
    double x = 0, y = 0;
    bool inside = true;
};
struct Picks {
    std::vector<Click> clicks;
    RECT box{};  // everything wanted lies in it; empty for none
};
// The area the clicks mean, into `mask`, of the guide's size. Every call starts from the clicks alone, so
// taking one back is asking without it. At least one click inside, or a box; without a click outside or a
// box, what lies along the picture's border, farthest from the clicks, is taken to be outside. False when
// nothing was said to be inside.
bool Pick(const Guide &guide, const Picks &picks, scenedraft::Pixels *mask, int threads = kThreads);
// One click more on an area, however that was made: what the last of the clicks points at is put on the side it says,
// as far as it hangs together with it, with small pieces that are cut off by that, and all else stays as it is to
// the byte. The clicks before it say what it does not mean, where the area still agrees with them. The first click on an empty area picks what it is on; one
// outside, all but that.
bool PickMore(const Guide &guide, const std::vector<Click> &clicks, scenedraft::Pixels *mask, int threads = kThreads);

// The edge of an area drawn roughly, laid onto the picture's own: within `reach` pixels of it the mask is
// worked out again from the colours on either side, soft where hair is.
bool Refine(const Guide &guide, double reach, scenedraft::Pixels *mask, int threads = kThreads);

// --- Changes to a whole area (paint_area.cpp) ---

// By a disc, to a fraction of a pixel; a soft edge stays as soft as it was. At most 512 pixels.
void Grow(scenedraft::Pixels *mask, double pixels, int threads = kThreads);
void Shrink(scenedraft::Pixels *mask, double pixels, int threads = kThreads);
void Feather(scenedraft::Pixels *mask, double pixels, int threads = kThreads);  // softens the edge by about this much to either side
void Invert(scenedraft::Pixels *mask);
// Holes that do not reach the border, and parts on their own, of at most this many pixels.
void FillHoles(scenedraft::Pixels *mask, size_t atMost);
void RemoveSpecks(scenedraft::Pixels *mask, size_t atMost);
// An area, as Pick gives it, joined with what the mask holds: put in its place, added, taken away, or kept
// only where both are. False, with nothing changed, when they are not of one size. Clicks that go on
// from what was painted are asked for and joined with the mask as it was before the first of them.
enum class Joining { Replace, Add, Remove, Both };
bool Join(const scenedraft::Pixels &area, Joining how, scenedraft::Pixels *mask);
// Every pixel that differs between two masks of one size lies in it: what to show again, and to keep.
RECT Changed(const scenedraft::Pixels &before, const scenedraft::Pixels &after);
Patch Copy(const scenedraft::Pixels &mask, const RECT &area);

// --- Cutting out (paint_cut.cpp) ---

struct CutOptions {
    // How far the layer's shape is drawn in where the area's edge is hard (a pixel or two wide), in the picture's
    // pixels: what lies exactly on such an outline holds the old background's colour and shows as a rim over
    // anything else. Where the edge is soft over more pixels, the shape is the area's.
    double drawIn = 0.75;
    // How far past the area the background is filled, so that no rim of what was cut out stays in it; as
    // a part of the picture's width.
    double grow = 0.004;
    // How far the layer goes on, mirrored, past a side of the picture that cuts it off, so that no straight edge
    // comes into view when it sways or is moved a little; as a part of the picture's longer side. A picture has
    // such a side where it is opaque all along it: what was cut out before ends where it ends.
    double beyond = 0.05;
};
struct CutOut {
    RECT area{};                // where the layer lies in the picture, in its pixels; past its sides too (beyond)
    // The cut-out, of that size: where the area's edge is soft over some pixels, the picture's colours and of each
    // pixel as much as the area has of it (times the picture's own alpha), so that over the picture it gives the
    // picture back. Where the edge is hard, drawn in (drawIn) and the old background's colour taken out of it.
    scenedraft::Pixels layer;
    scenedraft::Pixels behind;  // the whole picture with the place behind it filled
};
// `mask` may have another size than the picture. False when either is not valid or the area is empty.
bool Cut(const scenedraft::Pixels &picture, const scenedraft::Pixels &mask, const CutOptions &options, CutOut *out,
         int threads = kThreads);

}  // namespace animelogon::paint
