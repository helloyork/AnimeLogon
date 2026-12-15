// How a strand - a lock of hair, a ribbon, the end of a scarf - takes being moved: the physics behind the Editor's bone
// physics (sceneedit.h SetPhysics), which works it out over the length of a scene and keeps what comes of it as keys.
// Nothing here knows of a scene, and nothing that plays one knows of this.
//
// A strand is a line of rigid parts in the plane, each hung from the end of the one before it and the first from what
// carries it, with its mass spread evenly along it. It is light and soft, and the air has more to say about how it moves
// than its weight has: every part is held back by the air it is dragged through, across itself more than along, so that
// what carries it draws the root along at once, the rest of it later the nearer the tip, along the way the root went, and
// it comes to rest without swinging to and fro. All of it is pulled the way it is drawn, as by its weight or by the wind
// it streams in, wherever what carries it turns to; only near its root does it hold on to the shape it has there. Made
// stiff and given little air it is a spring instead.
//
// The shape it is drawn in is where it rests: a strand nothing moves stays exactly as it was drawn, however hard it is
// pulled.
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
    double pull = 0;                       // points / s^2, the way each part is drawn
    double air = 0;                        // 1 / s: what the air takes of its speed across itself
    double rush = 0;                       // s / point: how much more it takes the faster a part goes through it
    double slip = 0;                       // how much of that it takes of its speed along itself
    double inertia = 1;                    // how much of the movement of what carries it there is for it: 1 all of it
    double gusts = 0;                      // points / s: how fast the wind goes across it at most, to and fro
    double most = 0;                       // points / s^2: what carries it is never sped up harder than this; 0 for no such limit
    size_t cut = 1;                        // how many of these parts, one after the other, are one of what it was made of
};

// What carries it, at a moment: how fast it moves and how it is sped up, its turn from how it was when the strand was drawn
// with the first and the second change of that; the same of each joint of the strand's own pose, where that moves by
// itself; and how fast the air goes across each part, to the right as one looks down the strand.
struct Carried {
    double vx = 0, vy = 0, ax = 0, ay = 0;
    double turn = 0, turnSpeed = 0, turnGain = 0;
    const double *own = nullptr, *ownSpeed = nullptr, *ownGain = nullptr;  // one a part, or null for a pose that keeps still
    const double *wind = nullptr;                                          // one a part, or null for still air
};

// How far each part is turned from where its pose and what carries it would have it, in all, how fast that changes, and
// how fast that does.
struct State {
    std::vector<double> turn, speed, gain;
};

// Goes on by `h` seconds to the moment `to` says what carries it. Average acceleration (Newmark's, with nothing taken out
// of the swing by the steps), so that twice as many steps are four times as near. False, with `state` worth nothing, where
// that is too long a step for how quickly the strand moves: a limp one thrown about cracks like a whip, its tip faster than
// anything else here.
bool Step(const Body &body, const Carried &to, double h, State *state);

// --- What the person sets ---

struct Nature {
    double stiffness = 0.15;  // 0..1: how far from its root on it keeps its shape
    double air = 0.5;         // 0..1: how much the air holds it back
    double gravity = 1;       // 0..2: how hard it is pulled the way it is drawn
    double inertia = 1;       // 0..2: how strongly the movement of what carries it moves it
    double wind = 0;          // 0..1: how strong the gusts are that go down along it
};
// The strand for it, cut finely enough to bend evenly. `metre` is how many points of the stage stand for one, by which a
// long strand takes its time and a short one is quick, whatever the number of parts they are made of.
Body Made(const Strand &rest, const Nature &nature, double metre);

// What carries a strand over a run that comes round: where it is, its turn and that of each joint of the strand's own pose
// at evenly spaced moments, the first at the start of the run and the last one step before its end.
struct Run {
    double length = 0;
    std::vector<double> x, y, turn;
    std::vector<std::vector<double>> own;  // by part as it was made, each as many moments; or empty for a pose that keeps still
    double gust = 0;                       // where in a gust it is at the start, in parts of one: neighbours are nearly at the same
    size_t moments() const { return turn.size(); }
};
// What the strand does over it, coming round: at each of those moments how far each joint is turned from its pose, and how
// fast that changes. It is gone through round after round until one is as the round before it, so that the end of the run goes
// on into its start. Where what carries it jumps from one place to another, as at keys that hold or at the end of a run that
// does not come back to its start, it goes along in the shape it has and is not thrown: it then sinks to how it hangs there.
// What takes minutes to come to rest is closed little by little over the run instead.
struct Swing {
    std::vector<std::vector<double>> turn, speed;  // by part as it was made
    int rounds = 0;
    double open = 0;  // how far apart the ends were that had to be closed so, at the joint where that was most
};
// `steps`: how many are taken from one moment to the next.
Swing Follow(const Body &body, const Run &run, int steps);

}  // namespace app::strand
