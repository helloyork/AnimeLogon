// How often a wallpaper video moves on to a newer frame and components moving on their own are drawn,
// each under its own frame rate cap (overlay/src/videocap.h).
#include "check.h"

#include "videocap.h"

namespace {

struct Count {
    int draws = 0;   // times the screen was drawn
    int frames = 0;  // times the video moved on to a newer frame
};

// Ticks `seconds` long at `hz`. A `videoFps` video (none for 0) has a newer frame due whenever its
// clock passes one, and moves on to it only while the wallpaper's cap lets it, as the player does
// held; with `componentMoving`, a component moves on every tick, as a spectrum with flowing colours
// does, drawn under `componentCap`. The screen is drawn only for them.
Count Run(int wallpaperCap, int componentCap, double hz, double videoFps, double seconds, bool componentMoving) {
    videocap::VideoPace video;
    videocap::Gate components;
    Count n;
    long long shown = -1;
    for (int i = 0; i < (int)(seconds * hz); ++i) {
        // A hair past the tick, so a step or a frame due on it is not lost to rounding.
        const double t = i / hz + 1e-7;
        bool moved = false;
        if (videoFps > 0.0) {
            const long long due = (long long)(t * videoFps);
            if (due != shown && video.Open(wallpaperCap, t)) {
                shown = due;
                moved = true;
                video.Shown(wallpaperCap, t);
                ++n.frames;
            }
        }
        const int rate = componentMoving ? componentCap : -1;
        if (components.Due(rate, t, componentMoving) || moved) {
            components.Drawn(rate, t);
            ++n.draws;
        }
    }
    return n;
}

}  // namespace

TEST(AVideoFasterThanTheWallpapersCapMovesOnAtTheCap) {
    CHECK(Run(30, 60, 144.0, 60.0, 10.0, false).frames == 300);
    CHECK(Run(24, 60, 60.0, 60.0, 10.0, false).frames == 240);
    CHECK(Run(15, 60, 240.0, 120.0, 10.0, false).frames == 150);
}

TEST(AVideoSlowerThanTheWallpapersCapHasEveryFrameShown) {
    CHECK(Run(60, 60, 144.0, 30.0, 10.0, false).frames == 300);
    CHECK(Run(30, 60, 60.0, 24.0, 10.0, false).frames == 240);
}

TEST(WithoutAWallpaperCapEveryNewFrameIsShown) {
    CHECK(Run(0, 60, 144.0, 60.0, 10.0, false).frames == 600);
    CHECK(Run(0, 60, 60.0, 60.0, 10.0, false).frames == 600);
}

TEST(ComponentsDrawnMoreOftenThanTheWallpaperDoNotMoveTheVideoOn) {
    // A 60 fps video held to 15, under a spectrum drawn at 60: the screen is drawn 60 times a second,
    // the video moves on 15 times.
    Count n = Run(15, 60, 180.0, 60.0, 10.0, true);
    CHECK(n.frames == 150 && n.draws == 600);
    // The other way round, each keeps its own.
    n = Run(60, 15, 180.0, 60.0, 10.0, true);
    CHECK(n.frames == 600 && n.draws == 600);
    // A component at the display's rate draws on every tick; the video still moves on at its cap.
    n = Run(30, 0, 144.0, 60.0, 10.0, true);
    CHECK(n.frames == 300 && n.draws == 1440);
}

TEST(ComponentsAloneAreDrawnAtTheirCap) {
    CHECK(Run(60, 24, 144.0, 0.0, 10.0, true).draws == 240);
    CHECK(Run(60, 30, 144.0, 0.0, 10.0, true).draws == 300);
    // Nothing moving, nothing drawn.
    CHECK(Run(60, 30, 144.0, 0.0, 10.0, false).draws == 0);
}

TEST(AComponentThatMovesBetweenStepsWaitsForTheNext) {
    videocap::Gate gate;
    CHECK(gate.Due(10, 0.00, true));
    gate.Drawn(10, 0.00);
    // It moved within the same tenth of a second: it waits, and is drawn as the next one starts
    // even though it did not move again by then.
    CHECK(!gate.Due(10, 0.05, true));
    CHECK(!gate.Due(10, 0.09, false));
    CHECK(gate.Due(10, 0.10, false));
    gate.Drawn(10, 0.10);
    // Nothing moved, nothing to draw.
    CHECK(!gate.Due(10, 0.25, false));
}

TEST(AScreenDrawnForAnythingElseTakesTheComponentsWithIt) {
    videocap::Gate gate;
    CHECK(gate.Due(10, 0.00, true));
    gate.Drawn(10, 0.00);
    CHECK(!gate.Due(10, 0.05, true));
    // A clock's minute had the screen drawn: the component went with it.
    gate.Drawn(10, 0.06);
    CHECK(!gate.Due(10, 0.07, false));
    // What moves next waits for the step after the one that draw was in.
    CHECK(!gate.Due(10, 0.08, true));
    CHECK(gate.Due(10, 0.10, false));
}

TEST(AVideoMovesOnOncePerStepOfTheWallpapersCap) {
    videocap::VideoPace pace;
    CHECK(pace.Open(10, 0.00));
    pace.Shown(10, 0.00);
    CHECK(!pace.Open(10, 0.05));
    CHECK(!pace.Open(10, 0.099));
    CHECK(pace.Open(10, 0.10));
    // Open stays open until a newer frame goes on show, so one that comes late is shown as it comes.
    CHECK(pace.Open(10, 0.17));
    pace.Shown(10, 0.17);
    CHECK(!pace.Open(10, 0.19));
    // Without a cap, always.
    CHECK(pace.Open(0, 0.19));
}
