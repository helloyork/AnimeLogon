// How often what moves on its own -- a wallpaper video's new frames, a component's motion -- is
// drawn under the frame rate cap (overlay/src/videocap.h).
#include "check.h"

#include "videocap.h"

namespace {

struct Count {
    int draws = 0;   // times the screen was drawn
    int frames = 0;  // new video frames among them
};

// Ticks `seconds` long at `hz`, with a new frame of a `videoFps` video coming whenever one is due
// (none for 0) and, with `componentMoving`, a component that moves on every tick, as a spectrum
// with flowing colours does; the screen is drawn only for them.
Count Run(int cap, double hz, double videoFps, double seconds, bool componentMoving) {
    videocap::Gate gate;
    Count n;
    long long frame = -1;
    for (int i = 0; i < (int)(seconds * hz); ++i) {
        const double t = i / hz;
        const long long due = videoFps > 0.0 ? (long long)(t * videoFps + 1e-9) : 0;
        const bool fresh = videoFps > 0.0 && due != frame;
        frame = due;
        if (gate.Due(cap, t, fresh || componentMoving, fresh)) {
            ++n.draws;
            if (gate.Drawn(cap, t)) ++n.frames;
        }
    }
    return n;
}

int Drawn(int cap, double hz, double videoFps, double seconds) { return Run(cap, hz, videoFps, seconds, false).draws; }

}  // namespace

TEST(AVideoFasterThanTheCapIsDrawnAtTheCap) {
    CHECK(Drawn(30, 144.0, 60.0, 10.0) == 300);
    CHECK(Drawn(24, 60.0, 60.0, 10.0) == 240);
    CHECK(Drawn(15, 240.0, 120.0, 10.0) == 150);
}

TEST(AVideoSlowerThanTheCapHasEveryFrameDrawn) {
    CHECK(Drawn(60, 144.0, 30.0, 10.0) == 300);
    CHECK(Drawn(30, 60.0, 24.0, 10.0) == 240);
}

TEST(WithoutACapEveryNewFrameIsDrawn) {
    CHECK(Drawn(0, 144.0, 60.0, 10.0) == 600);
    CHECK(Drawn(0, 60.0, 60.0, 10.0) == 600);
}

TEST(AFrameThatComesBetweenStepsWaitsForTheNext) {
    videocap::Gate gate;
    CHECK(gate.Due(10, 0.00, true, true));
    CHECK(gate.Drawn(10, 0.00));
    // A new frame in the same tenth of a second waits, and is drawn as the next one starts even
    // though no newer frame came by then.
    CHECK(!gate.Due(10, 0.05, true, true));
    CHECK(!gate.Due(10, 0.09, false, false));
    CHECK(gate.Due(10, 0.10, false, false));
    CHECK(gate.Drawn(10, 0.10));
    // Nothing new, nothing to draw.
    CHECK(!gate.Due(10, 0.25, false, false));
}

TEST(AScreenDrawnForAnythingElseTakesTheWaitingFrameWithIt) {
    videocap::Gate gate;
    CHECK(gate.Due(10, 0.00, true, true));
    gate.Drawn(10, 0.00);
    CHECK(!gate.Due(10, 0.05, true, true));
    // A component moved and the screen was drawn: the frame went with it, counted as shown.
    CHECK(gate.Drawn(10, 0.06));
    CHECK(!gate.Due(10, 0.07, false, false));
    // The next new frame waits for the step after the one that draw was in.
    CHECK(!gate.Due(10, 0.08, true, true));
    CHECK(gate.Due(10, 0.10, false, false));
}

TEST(AComponentMovingEveryTickDoesNotCarryTheVideoPastTheCap) {
    // A 60 fps video under a spectrum whose colours flow: drawn at the cap, and the video's new
    // frames with it at the cap, not at its own rate.
    Count n = Run(15, 180.0, 60.0, 10.0, true);
    CHECK(n.draws == 150 && n.frames == 150);
    n = Run(30, 144.0, 60.0, 10.0, true);
    CHECK(n.draws == 300 && n.frames == 300);
    // A video slower than the cap still has every frame drawn; the component fills the steps between.
    n = Run(60, 120.0, 24.0, 10.0, true);
    CHECK(n.draws == 600 && n.frames == 240);
    // Without a video, the component alone moves at the cap.
    n = Run(24, 144.0, 0.0, 10.0, true);
    CHECK(n.draws == 240 && n.frames == 0);
    // Without a cap, on every tick.
    n = Run(0, 144.0, 60.0, 10.0, true);
    CHECK(n.draws == 1440 && n.frames == 600);
}

TEST(WhileTheWallpaperIsHeldTheStepsRunOnAClockThatDoesNot) {
    CHECK(videocap::Gate::Clock(false, 3.5, 100.0) == 3.5);
    CHECK(videocap::Gate::Clock(true, 3.5, 100.0) == 100.0);
    // The video's clock stands still: a component still moves, once a step of the running clock.
    videocap::Gate gate;
    int draws = 0;
    for (int i = 0; i < 1440; ++i) {
        const double t = videocap::Gate::Clock(true, 2.0, i / 144.0);
        if (gate.Due(15, t, true, false)) {
            gate.Drawn(15, t);
            ++draws;
        }
    }
    CHECK(draws == 150);
}

TEST(AFrameOnlyOnAnotherDisplayIsNotCountedAsShown) {
    videocap::Gate gate;
    CHECK(gate.Due(10, 0.0, true, false));
    CHECK(!gate.Drawn(10, 0.0));
    CHECK(gate.Due(0, 0.5, true, true));
    CHECK(gate.Drawn(0, 0.5));
}
