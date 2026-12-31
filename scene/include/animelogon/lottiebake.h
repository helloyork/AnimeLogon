// A format 2 component's Lottie animation drawn into frames, as its import keeps an animated GIF:
// pictures of one size, how long each shows, and its markers as named parts (alc::Segment). The
// settings app's import and the parser do this in the sandboxed scene renderer (scene::BakeLottie),
// which is where a file somebody else wrote is read; skin_preview, a tool of this repository's own
// build, draws its own.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "animelogon/alc.h"
#include "animelogon/image.h"
#include "animelogon/scenegraph.h"

namespace animelogon::scene {

// How an animation is drawn: `frames` frames `rate` a second apart, each `width` x `height`.
struct LottiePlan {
    double rate = 0.0;
    size_t frames = 0;
    int width = 0, height = 0;
};
// The plan for an animation `duration` seconds long at `fps` frames a second, `w` x `h` in its own
// units, its longer side drawn at `side` pixels: as many frames a second as it has, at most 60 (and
// at most 30 where that keeps more pixels), and fewer for a long animation, down to 10 a second, so
// that it keeps within alc::kMaxFrames, the frames after that left out; then made smaller, if need
// be, so all of them together keep within alc::kMaxAnimatedPixels.
LottiePlan PlanLottie(double duration, double fps, double w, double h, int side);

// A Lottie animation drawn by the plan: premultiplied BGRA pictures, one for an animation shorter
// than a frame; how long each shows in milliseconds (none for one picture); its markers as the
// frames they cover, those whose names cannot be a part's (alc::IsSegmentName, after the spaces at
// either end are cut) or come again left out. False with `why` for JSON the scene renderer refuses
// (expressions, external images, text layers) or that does not draw.
struct LottieFrames {
    std::vector<image::Picture> frames;
    std::vector<int> delays;
    std::vector<alc::Segment> segments;
};
bool DrawLottie(const std::vector<uint8_t> &json, int side, LottieFrames *out, std::wstring *why);

// The same as the sandboxed renderer and its parent pass it: "lottie.json" in; out, each frame as a
// canonical premultiplied bitmap "frames/<n>.bmp" from 0, with "frames.txt" (alc::WriteDelays) when
// there are two or more and "segments.txt" (alc::WriteSegments) when it has parts. The parent reads
// them back with scene::ReadLottieFiles (scenehost.h).
bool DrawLottieFiles(const scenegraph::Files &in, int side, scenegraph::Files *out, std::wstring *why);

}  // namespace animelogon::scene
