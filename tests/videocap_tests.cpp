// How often a wallpaper video's new frames are drawn under the frame rate cap (overlay/src/videocap.h).
#include "check.h"

#include "videocap.h"

namespace {

// Ticks `seconds` long at `hz`, with a new frame of a `videoFps` video coming whenever one is due,
// and the screen drawn only for the video; how many frames were drawn.
int Drawn(int cap, double hz, double videoFps, double seconds) {
    videocap::Gate gate;
    int drawn = 0;
    long long frame = -1;
    for (int i = 0; i < (int)(seconds * hz); ++i) {
        const double t = i / hz;
        const long long due = (long long)(t * videoFps + 1e-9);
        const bool fresh = due != frame;
        frame = due;
        if (gate.Due(cap, t, fresh, fresh)) {
            gate.Drawn(cap, t);
            ++drawn;
        }
    }
    return drawn;
}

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

TEST(AFrameOnlyOnAnotherDisplayIsNotCountedAsShown) {
    videocap::Gate gate;
    CHECK(gate.Due(10, 0.0, true, false));
    CHECK(!gate.Drawn(10, 0.0));
    CHECK(gate.Due(0, 0.5, true, true));
    CHECK(gate.Drawn(0, 0.5));
}
