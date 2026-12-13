// How a strand - a lock of hair, a ribbon, the end of a scarf - takes being moved: the physics behind the Editor's bone
// physics (sceneedit.h SetPhysics), which works it out over the length of a scene and keeps what comes of it as keys.
// Nothing here knows of a scene, and nothing that plays one knows of this.
//
// A strand is a line of rigid parts in the plane, each hung from the end of the one before it and the first from what
// carries it, with its mass spread evenly along it. What carries it moves as it likes; gravity pulls; at every joint a
// spring holds the strand to the shape it is drawn in, and friction takes the swing out of it. The shape it is drawn in
// is where it rests: whatever gravity does to it there the springs hold already, so a strand nothing moves stays exactly
// as it was drawn, however strong gravity is.
//
// The same on every processor: additions, multiplications, divisions and square roots alone, which IEEE 754 rounds the
// same everywhere; sines and cosines are worked out here from those.
//
// Lengths are in points of the stage, angles in radians, clockwise as seen from pointing right (y goes down).
#pragma once

#include <cstddef>
#include <vector>

namespace app::strand {

constexpr size_t kMostParts = 64;

void SineCosine(double x, double *sine, double *cosine);

// A strand at rest, from its root on.
struct Strand {
    std::vector<double> length, angle;  // of each part; the angle on the stage
};

// How it is made, in what the equations take. The whole strand's mass is 1.
struct Body {
    Strand rest;
    std::vector<double> spring, friction;  // at each joint, the first being where it is carried: torque a radian, a radian a second
    std::vector<double> limit;             // at each joint too, or none: torque a radian cubed, so that it never folds over
    double drag = 0;                       // 1 / s: what takes the speed out of it against what carries it
    double rush = 0;                       // s a radian: how much more of that for a part that turns fast, as in air
    double gravity = 0, down = 0;          // points / s^2, and the angle it pulls in
    double most = 0;                       // points / s^2: no harder than this is it thrown (Follow); 0 for any
    double inertia = 1;                    // how much of what carries it being sped up and slowed down throws it: 1 all of it
};

// What carries it, at a moment: how it is sped up, its turn from how it was when the strand was drawn, and the first and
// the second change of that; and the same of each joint of the strand's own pose, where that moves by itself.
struct Carried {
    double ax = 0, ay = 0;
    double turn = 0, turnSpeed = 0, turnGain = 0;
    const double *own = nullptr, *ownSpeed = nullptr, *ownGain = nullptr;  // one a part, or null for a pose that keeps still
};

// How far each part is turned from where its pose and what carries it would have it, in all, how fast that changes, and
// how fast that does.
struct State {
    std::vector<double> turn, speed, gain;
};

// Goes on by `h` seconds to the moment `to` says what carries it. Average acceleration (Newmark's, with nothing taken out
// of the swing by the steps), so that twice as many steps are four times as near.
void Step(const Body &body, const Carried &to, double h, State *state);

// --- What the person sets ---

struct Nature {
    double elasticity = 0.35;  // 0..1: how soon it goes back into its shape
    double damping = 0.35;     // 0..1: how soon a swing dies down
    double gravity = 0.5;      // 0..2: how much it keeps hanging the way gravity pulls while what carries it turns
    double direction = 90;     // degrees clockwise from rightwards on the stage: where that is
    double inertia = 1;        // 0..2: how strongly the movement of what carries it throws it
};
// The strand for it. `metre` is how many points of the stage stand for one, by which a long strand swings slowly and a
// short one quickly, whatever the number of parts they are cut into.
Body Made(const Strand &rest, const Nature &nature, double metre);

// What carries a strand over a run that comes round: where it is, its turn and that of each joint of the strand's own pose
// at evenly spaced moments, the first at the start of the run and the last one step before its end.
struct Run {
    double length = 0;
    std::vector<double> x, y, turn;
    std::vector<std::vector<double>> own;  // by part, each as many moments; or empty for a pose that keeps still
    size_t moments() const { return turn.size(); }
};
// What the strand does over it, coming round: at each of those moments how far each joint is turned from its pose, and how
// fast that changes. It is gone through round after round until one is as the round before it, so that the end of the run goes
// on into its start. Where what carries it jumps from one place to another, as at keys that hold or at the end of a run that
// does not come back to its start, it goes along in the shape it has and is not thrown: it then swings to how it hangs there.
// A swing that takes minutes to die down is closed little by little over the run instead.
struct Swing {
    std::vector<std::vector<double>> turn, speed;  // by part
    int rounds = 0;
    double open = 0;  // how far apart the ends were that had to be closed so, at the joint where that was most
};
// `steps`: how many are taken from one moment to the next.
Swing Follow(const Body &body, const Run &run, int steps);

}  // namespace app::strand
