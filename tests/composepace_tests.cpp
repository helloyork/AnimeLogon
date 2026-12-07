// The screen's loop keeping to the compositor's frames, one turn for each (overlay/src/composepace.h).
#include "check.h"

#include <cmath>

#include "composepace.h"

namespace {

// Turns a second of a loop that waits for the compositor's next frame and a millisecond more, then
// works for `work` seconds, at `hz`. DirectComposition is asked as it answers: while a frame is
// under way, the next one is put two frames after that one began.
double Turns(double hz, double work, bool asAnswered = false) {
    const double frame = 1.0 / hz;
    double now = 0.00037;
    int turns = 0;
    while (now < 10.0) {
        const double began = std::floor(now / frame) * frame;
        const double estimate = began + 2.0 * frame - now;
        now += (asAnswered ? estimate : composepace::UntilNext(estimate, frame)) + 0.001;
        ++turns;
        now += work;
    }
    return turns / 10.0;
}

bool Near(double a, double b) { return std::fabs(a - b) < 0.5; }

}  // namespace

TEST(TheScreensLoopTurnsOnceForEachOfTheCompositorsFrames) {
    for (double hz : {60.0, 59.94, 120.0, 144.0, 180.0, 240.0}) {
        CHECK(Near(Turns(hz, 0.0003), hz));
        CHECK(Near(Turns(hz, 0.4 / hz), hz));
        // What waiting for the answer as it stands comes to.
        CHECK(Near(Turns(hz, 0.0003, true), hz / 2.0));
    }
}

TEST(ATurnLongerThanAFrameWaitsForTheNextOneToBegin) {
    CHECK(Near(Turns(60.0, 1.3 / 60.0), 30.0));
    CHECK(Near(Turns(180.0, 2.3 / 180.0), 60.0));
}

TEST(TheNextFrameIsNeverMoreThanOneFrameOff) {
    const double frame = 1.0 / 60.0;
    CHECK(Near(composepace::UntilNext(1.9 * frame, frame) / frame * 100.0, 90.0));
    CHECK(Near(composepace::UntilNext(0.25 * frame, frame) / frame * 100.0, 25.0));
    CHECK(Near(composepace::UntilNext(3.5 * frame, frame) / frame * 100.0, 50.0));
    CHECK(composepace::UntilNext(frame, frame) > 0.0);
    // Without a rate there is nothing to go by but the answer.
    CHECK(composepace::UntilNext(0.02, 0.0) == 0.02);
}
