// The stills of scenes that follow the time of day, the date or the battery, kept as the scene looks now.
//
// A still stands in for its scene where the scene itself is not drawn: as the screen is covered and the scene fades in over
// it, behind Windows' password screen, on the other displays after a wake. A scene that is blue at night and white at noon
// needs another still at noon than at night, or the screen would jump from one to the other there. So such a scene has one
// file (plan.h Wallpaper::momentStill), which is drawn over as the scene comes to look otherwise, at the desktop and while
// the screen is locked, and the sign-in background is baked from it each time (bake.h).
//
// What that costs is kept down at each step:
// - Every few seconds the scene is worked out on the processor, without drawing, at the moment the still is of and at this
//   one (scenegraph::Apart). Most of the time nothing has moved, and nothing is done.
// - Only when something has is a frame drawn: by the renderer that is kept ready for the lock, or is drawing the lock
//   screen, so no program is started for it (scenes.h Sketch). How soon depends on how much has moved (Rhythm).
// - Only when that frame looks different from the still (Look) is it kept. At the desktop the presenter is given it, to
//   cover the screen with, and nothing is written unless the still is far off (Look::kFar). On the lock screen, where the
//   password screen may come up any moment, the still, the sign-in background and with it the picture given to Windows
//   are written whenever they are off at all; on a thread of its own.
// A scene that has no renderer, because this PC draws it too slowly, has its still drawn by one started for it
// (scenestills.h), seldom, and only at the desktop.
//
// The lock screen never waits for any of this: it comes up on the still there is.
#pragma once

#include <windows.h>

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "animelogon/scenegraph.h"
#include "parkedplan.h"
#include "plan.h"

class Presenter;
class Scenes;

namespace momentstills {

// When a frame is drawn to look at what has changed: soon after a change that may be seen, and a small one, as of a sun
// that creeps up, every few minutes. By the largest change of any of the scene's numbers (scenegraph::Apart).
class Rhythm {
public:
    static constexpr double kMuch = 0.03;
    static constexpr ULONGLONG kSoonMs = 30000, kLaterMs = 5 * 60000;

    bool Due(double apart, ULONGLONG now) const {
        return apart > 0 && (!looked_ || now - at_ >= (apart >= kMuch ? kSoonMs : kLaterMs));
    }
    void Looked(ULONGLONG now) {
        looked_ = true;
        at_ = now;
    }

private:
    bool looked_ = false;
    ULONGLONG at_ = 0;
};

// What a picture looks like, coarsely: the mean colour of each cell of a grid over it. Two pictures whose cells are all
// within kAlike of each other, of 255, pass for one another while one fades into the other; from kFar on anybody sees it.
struct Look {
    static constexpr int kColumns = 32, kRows = 18;
    static constexpr float kAlike = 4.0f, kFar = 12.0f;
    std::array<float, kColumns * kRows * 3> cells{};
};
Look LookOf(const uint8_t *bgra, int width, int height);
// The largest difference between two cells, in any channel.
float Differ(const Look &a, const Look &b);

// A frame of a scene and its pieces, B G R A (scenehost.h TakeSketch), put together as the screen does: each piece's
// light over what its alpha leaves of what is under it.
std::vector<uint8_t> Whole(const std::vector<std::vector<uint8_t>> &parts);

// A picture made smaller, each pixel the mean of those it stands for, all four channels alike. One that is no larger than
// asked for comes back as it is, and `*width` and `*height` with it.
std::vector<uint8_t> Smaller(std::vector<uint8_t> bgra, int *width, int *height, int mostWidth, int mostHeight);

}  // namespace momentstills

class MomentStills {
public:
    MomentStills();
    ~MomentStills();
    MomentStills(const MomentStills &) = delete;
    MomentStills &operator=(const MomentStills &) = delete;

    // The stills to keep from now on: those of the scenes in `plan` that follow the moment.
    void Keep(const plan::Plan &plan);
    bool Empty() const { return kept_.empty(); }
    // Has `presenter` read those that were drawn over since it last did, ahead of the next screen. Not while a screen is
    // up: it would go without its picture until the new one is read.
    void Load(Presenter &presenter) const;

    // Once a turn of the parked wait, with the presenter (`parked`), or of the lock screen, without: what is on the screen
    // is not to be changed under it, and nothing is drawn but by the renderers on it. With `allowed`, sees whether a scene
    // has come to look otherwise and has the still drawn; a frame on its way when it is no longer allowed is let go of,
    // but one being written is written. True when stills have just been written, with the background baked from the
    // primary display's.
    bool Tick(Scenes &scenes, Presenter *parked, bool allowed);

    // The machine slept, the display was dark: the next Tick looks at once.
    void Soon() { lookAt_ = 0; }

    // Files are being written: the background among them, which nobody else may bake meanwhile.
    bool Busy() const { return job_ != nullptr; }

    // Those that are out of date and whose scene has no renderer, for scenestills.h to draw again.
    std::set<std::wstring> Stale() const;

private:
    struct Job;
    struct Kept {
        plan::Display display;  // one it is shown on
        bool primary = false;   // the primary display's, which the background is baked from
        animelogon::scenegraph::Document document;
        bool read = false;  // `document` is there
        parkedplan::Stamp file;  // the still as it was when last seen
        animelogon::scenegraph::Inputs drawn, looked;  // what it is of, and what the last frame looked at was
        bool sure = false;  // `looked` was: not so of a still from before, whose battery nobody knows
        bool seen = false;  // `look` is the still's
        momentstills::Look look, given;  // the still's; what the presenter was last given in its place
        bool behind = false;  // the still is off, but not far: it is drawn again once the screen is up
        momentstills::Rhythm rhythm;
        ULONGLONG wrote = 0, alone = 0;  // since when it has had no renderer, 0 while it has one
    };

    bool Finish(Presenter *parked);
    void Consider(Scenes &scenes, bool live, ULONGLONG now);
    void Write(const std::wstring &path, Kept &kept, std::vector<std::vector<uint8_t>> parts, int width, int height, const Presenter *parked);

    std::map<std::wstring, Kept> kept_;                // by path
    std::map<std::wstring, parkedplan::Stamp> stale_;  // the files as they were when they were found out of date
    ULONGLONG lookAt_ = 0;
    // The frame being drawn: whose still it is for, since when, and the moment it is of.
    std::wstring sketching_;
    ULONGLONG sketchAt_ = 0;
    animelogon::scenegraph::Inputs sketchOf_;
    std::shared_ptr<Job> job_;
};
