// How a strand takes being moved (strand.h).
#include "strand.h"

#include <algorithm>
#include <array>
#include <cmath>

// No product and sum rounded once where they are written as two: a processor that can would then have other last bits.
#pragma fp_contract(off)

namespace app::strand {
namespace {

constexpr double kPi = 3.14159265358979323846;
// How far a strand bends, from its root to its tip, before it is clearly harder to bend it on: radians.
constexpr double kFold = 1.2;
// The quickest that what carries a strand turns it, in radians a second and that a second: far above what a figure does.
constexpr double kTurns = 15, kTurnsUp = 150;
// And moves it, as parts of a second of the hardest it is thrown (Body::most): some eight metres a second.
constexpr double kMoves = 0.054;
using Parts = std::array<double, kMostParts>;

// x within half a turn of nothing.
double Wrapped(double x) { return x - 2 * kPi * std::floor(x / (2 * kPi) + 0.5); }

}  // namespace

void SineCosine(double x, double *sine, double *cosine) {
    // To the nearest quarter turn, taken off in two parts so that nothing of the rest is lost, and then the first terms
    // of both series, whose next ones are below the last bit there.
    const double quarters = std::floor(x * (2 / kPi) + 0.5);
    const double r = (x - quarters * 1.57079632673412561417e+00) - quarters * 6.07710050650619224932e-11, z = r * r;
    const double s = r * (1 + z * (-1.0 / 6 + z * (1.0 / 120 + z * (-1.0 / 5040 + z * (1.0 / 362880 + z * (-1.0 / 39916800 + z * (1.0 / 6227020800 + z * (-1.0 / 1307674368000))))))));
    const double c = 1 + z * (-1.0 / 2 + z * (1.0 / 24 + z * (-1.0 / 720 + z * (1.0 / 40320 + z * (-1.0 / 3628800 + z * (1.0 / 479001600 + z * (-1.0 / 87178291200 + z * (1.0 / 20922789888000))))))));
    const double part = quarters - 4 * std::floor(quarters / 4);
    *sine = part == 0 ? s : part == 1 ? c : part == 2 ? -s : -c;
    *cosine = part == 0 ? c : part == 1 ? -s : part == 2 ? -c : s;
}

void Step(const Body &b, const Carried &to, double h, State *state) {
    const size_t n = std::min(b.rest.length.size(), kMostParts);
    if (!n) return;
    state->turn.resize(n), state->speed.resize(n), state->gain.resize(n);
    // The mass of each part, and what of the strand's mass a part's end carries, its own half included.
    double whole = 0;
    for (size_t i = 0; i < n; ++i) whole += b.rest.length[i];
    Parts mass, held;
    double beyond = 0;
    for (size_t i = n; i-- > 0;) {
        mass[i] = b.rest.length[i] / whole;
        held[i] = beyond + mass[i] / 2;
        beyond += mass[i];
    }
    // Where each part points but for what it has turned: the strand's pose, and its first two changes with those of what
    // carries it, as far as they throw it.
    Parts posed, posedSpeed, posedGain, pull, hang;
    double own = 0, ownSpeed = 0, ownGain = 0;
    for (size_t i = 0; i < n; ++i) {
        if (to.own) own += to.own[i], ownSpeed += to.ownSpeed[i], ownGain += to.ownGain[i];
        posed[i] = b.rest.angle[i] + own;
        posedSpeed[i] = b.inertia * to.turnSpeed + ownSpeed;
        posedGain[i] = b.inertia * to.turnGain + ownGain;
        // What gravity does to it in its pose while what carries it is upright, which the springs hold already.
        double sine, cosine;
        SineCosine(b.down - posed[i], &sine, &cosine);
        pull[i] = sine, hang[i] = cosine;
    }

    Parts turn, speed, gain;
    for (size_t i = 0; i < n; ++i) {
        gain[i] = state->gain[i];
        turn[i] = state->turn[i] + h * state->speed[i] + h * h / 2 * gain[i];
        speed[i] = state->speed[i] + h * gain[i];
    }
    static thread_local std::array<std::array<double, kMostParts>, kMostParts> a;
    // Twice does for a strand that swings; one that is thrown about takes a few more.
    double change = 1;
    for (int round = 0; round < 2 || (round < 12 && change > 1e-9); ++round) {
        Parts sine, cosine, off, all;
        for (size_t i = 0; i < n; ++i) SineCosine(posed[i] + to.turn + turn[i], &sine[i], &cosine[i]);
        Parts drag;
        for (size_t i = 0; i < n; ++i) all[i] = posedSpeed[i] + speed[i], drag[i] = b.drag * (1 + b.rush * std::abs(speed[i]));
        for (size_t i = 0; i < n; ++i) {
            // What speeds it up and turns it round its joint, and what the others do to it through theirs.
            double sum = 0;
            for (size_t j = 0; j < n; ++j) {
                const double lever = b.rest.length[i] * b.rest.length[j] * (i == j ? held[i] - mass[i] / 6 : held[std::max(i, j)]);
                const double along = lever * (cosine[i] * cosine[j] + sine[i] * sine[j]), across = lever * (sine[i] * cosine[j] - cosine[i] * sine[j]);
                sum += along * (posedGain[j] + gain[j] + drag[j] * speed[j]) + across * all[j] * all[j];
                if (j <= i) a[i][j] = along * (1 + h / 2 * (2 * drag[j] - b.drag));
            }
            const double arm = b.rest.length[i] * held[i];
            sum += arm * b.inertia * (cosine[i] * to.ay - sine[i] * to.ax);
            // Gravity, less what the springs hold of it at rest. One that stands up against it is held up by its own
            // stiffness: it goes back to where it stands as a hanging one goes back to where it hangs.
            double pulled, spare;
            SineCosine(b.down - posed[i] - to.turn - turn[i], &pulled, &spare);
            sum -= arm * b.gravity * (pulled - pull[i]);
            if (hang[i] < 0) {
                double back;
                SineCosine(turn[i], &back, &spare);
                sum += 2 * arm * b.gravity * -hang[i] * back;
            }
            a[i][i] += h * h / 4 * arm * b.gravity * std::abs(hang[i]);
            off[i] = sum;
        }
        for (size_t i = 0; i < n; ++i) {
            const double bent = turn[i] - (i ? turn[i - 1] : 0), bending = speed[i] - (i ? speed[i - 1] : 0);
            const double limit = i < b.limit.size() ? b.limit[i] * bent * bent : 0;
            const double moment = (b.spring[i] + limit) * bent + b.friction[i] * bending, stiff = h * h / 4 * (b.spring[i] + 3 * limit) + h / 2 * b.friction[i];
            off[i] += moment, a[i][i] += stiff;
            if (i) off[i - 1] -= moment, a[i - 1][i - 1] += stiff, a[i][i - 1] -= stiff;
        }
        // Solved by a square root decomposition: a mass matrix with springs is always positive.
        for (size_t i = 0; i < n; ++i) {
            for (size_t j = 0; j <= i; ++j) {
                double v = a[i][j];
                for (size_t k = 0; k < j; ++k) v -= a[i][k] * a[j][k];
                a[i][j] = i == j ? std::sqrt(v > 1e-300 ? v : 1e-300) : v / a[j][j];
            }
        }
        for (size_t i = 0; i < n; ++i) {
            for (size_t k = 0; k < i; ++k) off[i] -= a[i][k] * off[k];
            off[i] /= a[i][i];
        }
        for (size_t i = n; i-- > 0;) {
            for (size_t k = i + 1; k < n; ++k) off[i] -= a[k][i] * off[k];
            off[i] /= a[i][i];
        }
        change = 0;
        for (size_t i = 0; i < n; ++i) gain[i] -= off[i], speed[i] -= h / 2 * off[i], turn[i] -= h * h / 4 * off[i], change = std::max(change, std::abs(h * off[i]));
    }
    for (size_t i = 0; i < n; ++i) state->turn[i] = turn[i], state->speed[i] = speed[i], state->gain[i] = gain[i];
}

Body Made(const Strand &rest, const Nature &nature, double metre) {
    const size_t n = rest.length.size();
    Body b{rest, std::vector<double>(n), std::vector<double>(n), std::vector<double>(n)};
    double length = 0;
    for (const double l : rest.length) length += l;
    if (!n || !(length > 0) || !(metre > 0)) return b;
    // How fast a strand as long as this swings, the square of it in radians a second: by its springs alone, and hanging
    // freely (the first root of the Bessel function J0, 2.405, squared over 4).
    const double tempo = 9.81 * metre / length;
    const double bySpring = tempo * (0.2 + 6 * nature.elasticity * nature.elasticity), byGravity = tempo * nature.gravity * 1.446;
    const double natural = std::sqrt(bySpring + byGravity), part = 0.12 + 1.15 * nature.damping * nature.damping;
    // A strand gets thinner towards its tip, and so easier to bend: with a stiffness going down as the square of what is
    // left, a steady push bends it evenly into an arc, and its slowest swing is the root of 6.67 times that at the root.
    double from = 0, before = 0;
    for (size_t i = 0; i < n; ++i) {
        const double left = 1 - from / length, shape = (left * left + 0.01) * length * length * length / 6.67 / ((before + rest.length[i]) / 2);
        b.spring[i] = bySpring * shape;
        // Part of what dies down does so by the strand's bending, so that quick ripples are gone long before the swing is.
        b.friction[i] = natural * natural * shape * 2 * part * 0.3 / natural;
        // As much again as the pull of the earth where the whole of it is bent by kFold, evenly.
        b.limit[i] = 3 * tempo * shape * n * n / (kFold * kFold);
        from += rest.length[i], before = rest.length[i];
    }
    b.drag = 2 * part * 0.7 * natural;
    b.rush = 1 / natural;
    b.gravity = 9.81 * metre * nature.gravity;
    b.down = nature.direction * kPi / 180;
    b.inertia = nature.inertia;
    b.most = 15 * 9.81 * metre;
    return b;
}

Swing Follow(const Body &body, const Run &run, int steps) {
    const size_t n = std::min(body.rest.length.size(), kMostParts), moments = run.moments();
    Swing out;
    out.turn.assign(n, std::vector<double>(moments, 0)), out.speed = out.turn;
    if (!n || moments < 4 || !(run.length > 0)) return out;
    const double apart = run.length / moments, h = apart / steps;

    // Every value that says where the strand is carried, at each moment, with its first two changes there.
    struct Track {
        std::vector<double> at, speed, gain;
        bool still = true;
        // Between two moments: the value by a cubic that goes through both at the speeds they have, its changes evenly.
        std::array<double, 3> Between(size_t i, double u, double apart, bool turns) const {
            const size_t j = i + 1 == at.size() ? 0 : i + 1;
            const double step = turns ? Wrapped(at[j] - at[i]) : at[j] - at[i], u2 = u * u, u3 = u2 * u;
            return {at[i] + (3 * u2 - 2 * u3) * step + ((u3 - 2 * u2 + u) * speed[i] + (u3 - u2) * speed[j]) * apart, speed[i] + (speed[j] - speed[i]) * u, gain[i] + (gain[j] - gain[i]) * u};
        }
    };
    const double gains = body.most > 0 ? kTurnsUp : 1e300, throws = body.most > 0 ? body.most : 1e300;
    // Of each step from one moment to the next, how much counts as movement: all of it up to a speed nothing moves at, and
    // from there on less and less, down to none at twice that, which is a jump. A jump of its place, its turn or a joint is
    // one of them all: a layer turned at once about its middle puts what hangs from its top elsewhere at once too.
    std::vector<double> counts(moments, 1);
    if (body.most > 0)
        for (size_t i = 0; i < moments; ++i) {
            const size_t j = i + 1 == moments ? 0 : i + 1;
            const double dx = run.x[j] - run.x[i], dy = run.y[j] - run.y[i];
            double fast = std::max(std::sqrt(dx * dx + dy * dy) / (body.most * kMoves), std::abs(Wrapped(run.turn[j] - run.turn[i])) / kTurns) / apart;
            for (const std::vector<double> &v : run.own) fast = std::max(fast, std::abs(Wrapped(v[j] - v[i])) / kTurns / apart);
            counts[i] = std::clamp(2 - fast, 0.0, 1.0);
        }
    const auto track = [&](const std::vector<double> &v, bool turns) {
        Track t{v, std::vector<double>(moments, 0), std::vector<double>(moments, 0), true};
        for (size_t i = 0; i < moments; ++i) {
            const double last = v[i ? i - 1 : moments - 1], next = v[i + 1 == moments ? 0 : i + 1];
            const double up = turns ? Wrapped(next - v[i]) : next - v[i], down = turns ? Wrapped(v[i] - last) : v[i] - last;
            const double on = up * counts[i], before = down * counts[i ? i - 1 : moments - 1];
            t.speed[i] = (on + before) / (2 * apart), t.gain[i] = (on - before) / (apart * apart);
            t.gain[i] = std::clamp(t.gain[i], turns ? -gains : -throws, turns ? gains : throws);
            t.still = t.still && up == 0;
        }
        return t;
    };
    const Track x = track(run.x, false), y = track(run.y, false), turn = track(run.turn, true);
    std::vector<Track> own;
    for (const std::vector<double> &v : run.own) own.push_back(track(v, true));
    bool still = x.still && y.still && turn.still && own.size() <= n;
    for (const Track &t : own) still = still && t.still;
    if (still && turn.at[0] == 0) return out;

    struct At {
        double ax, ay, turn, turnSpeed, turnGain;
    };
    std::vector<At> carried;
    std::vector<Parts> pose, poseSpeed, poseGain;
    carried.reserve(moments * steps);
    if (!own.empty()) pose.resize(moments * steps), poseSpeed = poseGain = pose;
    for (size_t i = 0; i < moments; ++i)
        for (int k = 0; k < steps; ++k) {
            const double u = (double)k / steps;
            const auto a = turn.Between(i, u, apart, true);
            const size_t j = i + 1 == moments ? 0 : i + 1;
            carried.push_back({x.gain[i] + (x.gain[j] - x.gain[i]) * u, y.gain[i] + (y.gain[j] - y.gain[i]) * u, a[0], a[1], a[2]});
            for (size_t p = 0; p < own.size(); ++p) {
                const auto o = own[p].Between(i, u, apart, true);
                pose[carried.size() - 1][p] = o[0], poseSpeed[carried.size() - 1][p] = o[1], poseGain[carried.size() - 1][p] = o[2];
            }
        }
    const auto at = [&](size_t i) {
        const At &c = carried[i];
        Carried to{c.ax, c.ay, c.turn, c.turnSpeed, c.turnGain};
        if (!own.empty()) to.own = pose[i].data(), to.ownSpeed = poseSpeed[i].data(), to.ownGain = poseGain[i].data();
        return to;
    };

    // Round after round, the first from rest, until one is as the round before was: from there on all of it is the same.
    constexpr double kMet = 1e-7, kLongest = 240;  // radians; seconds
    State s{std::vector<double>(n, 0), std::vector<double>(n, 0), std::vector<double>(n, 0)};
    const int most = std::max(3, (int)std::min(1000.0, std::ceil(kLongest / run.length)));
    bool met = false;
    while (!met && out.rounds < most) {
        out.open = 0;
        for (size_t i = 0; i < moments && !met; ++i) {
            double off = out.rounds ? 0 : 1;
            for (size_t p = 0; p < n; ++p) {
                const double turned = s.turn[p] - (p ? s.turn[p - 1] : 0), bends = s.speed[p] - (p ? s.speed[p - 1] : 0);
                off = std::max({off, std::abs(turned - out.turn[p][i]), std::abs(bends - out.speed[p][i]) * apart});
                out.turn[p][i] = turned, out.speed[p][i] = bends;
            }
            met = off <= kMet;
            for (int k = 1; k <= steps && !met; ++k) Step(body, at((i * steps + k) % carried.size()), h, &s);
        }
        ++out.rounds;
    }
    if (met) return out;
    for (size_t p = 0; p < n; ++p) out.open = std::max(out.open, std::abs(s.turn[p] - (p ? s.turn[p - 1] : 0) - out.turn[p][0]));
    // What is left open, taken off little by little, the more the nearer the end is.
    for (size_t p = 0; p < n; ++p) {
        const double turned = s.turn[p] - (p ? s.turn[p - 1] : 0) - out.turn[p][0], faster = s.speed[p] - (p ? s.speed[p - 1] : 0) - out.speed[p][0];
        for (size_t i = 0; i < moments; ++i) {
            const double u = (double)i / moments, u2 = u * u, u3 = u2 * u;
            out.turn[p][i] -= (3 * u2 - 2 * u3) * turned + (u3 - u2) * faster * run.length;
            out.speed[p][i] -= (6 * u - 6 * u2) * turned / run.length + (3 * u2 - 2 * u) * faster;
        }
    }
    return out;
}

}  // namespace app::strand
