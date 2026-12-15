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
constexpr double kFold = 1.5;
// As few parts as bend evenly enough to look like hair.
constexpr size_t kFine = 9;
// The quickest that what carries a strand turns it, in radians a second and that a second: far above what a figure does.
constexpr double kTurns = 15, kTurnsUp = 150;
// The farthest a part turns in one step that is still worked out well, in radians; and the most steps one is cut into.
constexpr double kStride = 0.35;
constexpr int kMostSteps = 64;
// The quickest a part of a strand turns, in radians a second: six times round, which only the tip of a whip outdoes.
constexpr double kWhips = 40;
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

bool Step(const Body &b, const Carried &to, double h, State *state) {
    const size_t n = std::min(b.rest.length.size(), kMostParts);
    if (!n) return true;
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
    // carries it.
    Parts posed, posedSpeed, posedGain, windX, windY;
    double own = 0, ownSpeed = 0, ownGain = 0;
    for (size_t i = 0; i < n; ++i) {
        if (to.own) own += to.own[i], ownSpeed += to.ownSpeed[i], ownGain += to.ownGain[i];
        posed[i] = b.rest.angle[i] + own;
        posedSpeed[i] = to.turnSpeed + ownSpeed;
        posedGain[i] = to.turnGain + ownGain;
        windX[i] = windY[i] = 0;
        if (!to.wind) continue;
        double sine, cosine;
        SineCosine(posed[i], &sine, &cosine);
        windX[i] = -sine * to.wind[i], windY[i] = cosine * to.wind[i];
    }

    Parts turn, speed, gain;
    for (size_t i = 0; i < n; ++i) {
        gain[i] = state->gain[i];
        turn[i] = state->turn[i] + h * state->speed[i] + h * h / 2 * gain[i];
        speed[i] = state->speed[i] + h * gain[i];
    }
    static thread_local std::array<std::array<double, kMostParts>, kMostParts> a;
    // Twice does for a strand that drifts; one that is thrown about takes a few more.
    double change = 1;
    for (int round = 0; round < 2 || (round < 12 && change > 1e-8); ++round) {
        Parts sine, cosine, off, all;
        for (size_t i = 0; i < n; ++i) SineCosine(posed[i] + to.turn + turn[i], &sine[i], &cosine[i]), all[i] = posedSpeed[i] + speed[i];
        // What the air does to each part, by how fast the middle of it goes through the air: the push, and how much more of it
        // there is for more speed, each of which the parts before it carry too.
        struct Push {
            double x, y;        // the push
            double xx, xy, yy;  // and what speed adds to it
        };
        std::array<Push, kMostParts> push;
        double vx = to.vx, vy = to.vy;
        for (size_t i = 0; i < n; ++i) {
            const double half = b.rest.length[i] / 2 * all[i], x = vx - sine[i] * half - windX[i], y = vy + cosine[i] * half - windY[i];
            const double rush = b.rush * std::sqrt(x * x + y * y), most = b.air * mass[i] * (1 + 2 * rush), less = most * b.slip;
            push[i].xx = most * sine[i] * sine[i] + less * cosine[i] * cosine[i];
            push[i].xy = (less - most) * sine[i] * cosine[i];
            push[i].yy = most * cosine[i] * cosine[i] + less * sine[i] * sine[i];
            const double its = (1 + rush) / (1 + 2 * rush);
            push[i].x = its * (push[i].xx * x + push[i].xy * y), push[i].y = its * (push[i].xy * x + push[i].yy * y);
            vx -= sine[i] * 2 * half, vy += cosine[i] * 2 * half;
        }
        Push on{};  // of all the parts after this one
        for (size_t i = n; i-- > 0;) {
            const Push &its = push[i];
            const double l = b.rest.length[i];
            // What speeds it up and turns it round its joint, and what the others do to it through theirs.
            double sum = 0;
            for (size_t j = 0; j < n; ++j) {
                const double lever = l * b.rest.length[j] * (i == j ? held[i] - mass[i] / 6 : held[std::max(i, j)]);
                const double along = lever * (cosine[i] * cosine[j] + sine[i] * sine[j]), across = lever * (sine[i] * cosine[j] - cosine[i] * sine[j]);
                sum += along * (posedGain[j] + gain[j]) + across * all[j] * all[j];
                if (j <= i) a[i][j] = along;
            }
            const double arm = l * held[i];
            sum += arm * (cosine[i] * to.ay - sine[i] * to.ax);
            // The way it is drawn, wherever it has been turned to.
            double pulled, spare;
            SineCosine(to.turn + turn[i], &pulled, &spare);
            sum += arm * b.pull * pulled;
            a[i][i] += h * h / 4 * arm * b.pull * std::abs(spare);
            // The air: on its own middle and, through its end, on all that hangs from it.
            const double turned = b.air * mass[i] * l * l / 12;
            sum += l * (cosine[i] * (on.y + its.y / 2) - sine[i] * (on.x + its.x / 2)) + turned * all[i];
            const double xx = on.xx + its.xx / 2, xy = on.xy + its.xy / 2, yy = on.yy + its.yy / 2;
            for (size_t j = 0; j < i; ++j)
                a[i][j] += h / 2 * l * b.rest.length[j] * (sine[i] * (xx * sine[j] - xy * cosine[j]) + cosine[i] * (yy * cosine[j] - xy * sine[j]));
            const double x = on.xx + its.xx / 4, y = on.yy + its.yy / 4, both = on.xy + its.xy / 4;
            a[i][i] += h / 2 * (l * l * (x * sine[i] * sine[i] - 2 * both * sine[i] * cosine[i] + y * cosine[i] * cosine[i]) + turned);
            on.x += its.x, on.y += its.y, on.xx += its.xx, on.xy += its.xy, on.yy += its.yy;
            off[i] = sum;
        }
        for (size_t i = 0; i < n; ++i) {
            const double bent = turn[i] - (i ? turn[i - 1] : 0), bending = speed[i] - (i ? speed[i - 1] : 0);
            const double limit = i < b.limit.size() ? b.limit[i] * bent * bent : 0;
            // What keeps it from folding over rubs as much for what it holds as the spring does.
            const double rubs = b.friction[i] + (limit > 0 && b.spring[i] > 0 ? 3 * limit * b.friction[i] / b.spring[i] : 0);
            const double moment = (b.spring[i] + limit) * bent + rubs * bending, stiff = h * h / 4 * (b.spring[i] + 3 * limit) + h / 2 * rubs;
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
    double fastest = 0;
    for (size_t i = 0; i < n; ++i) {
        state->turn[i] = turn[i], state->speed[i] = speed[i], state->gain[i] = gain[i];
        fastest = std::max(fastest, std::abs(speed[i]));
    }
    // Written so that what is no number at all is not met either.
    return change <= 1e-8 && fastest * h <= kStride;
}

Body Made(const Strand &rest, const Nature &nature, double metre) {
    const size_t bones = std::min(rest.length.size(), kMostParts);
    Body b;
    b.cut = bones ? std::max<size_t>(1, (kFine + bones - 1) / bones) : 1;
    double length = 0;
    for (size_t i = 0; i < bones; ++i) {
        length += rest.length[i];
        for (size_t k = 0; k < b.cut; ++k) b.rest.length.push_back(rest.length[i] / b.cut), b.rest.angle.push_back(rest.angle[i]);
    }
    const size_t n = b.rest.length.size();
    b.spring.assign(n, 0), b.friction = b.limit = b.spring;
    if (!n || !(length > 0) || !(metre > 0)) return b;
    const double earth = 9.81 * metre;
    // How much of the strand, from its root on, keeps its shape against the pull of the earth.
    const double keeps = (0.04 + 0.9 * nature.stiffness * nature.stiffness) * length;
    double from = 0, before = 0;
    for (size_t i = 0; i < n; ++i) {
        // It gets thinner towards its tip, and so easier to bend.
        const double left = 1 - from / length, thick = (left * left + 0.02) / ((before + b.rest.length[i]) / 2);
        b.spring[i] = earth * keeps * keeps * thick;
        // Ripples as short as a part of it are gone at once.
        b.friction[i] = b.spring[i] * 0.05;
        // Where the whole of it is bent by kFold, as much again as the pull of the earth.
        b.limit[i] = 1.5 * earth * length * length * thick * n * n / (kFold * kFold);
        from += b.rest.length[i], before = b.rest.length[i];
    }
    b.pull = earth * nature.gravity;
    // A lock of hair sinks through the air at about a metre a second, as fast as its weight makes it and no faster.
    b.air = 3 + 24 * nature.air * nature.air;
    b.rush = 0.5 / metre;
    b.slip = 0.35;
    b.inertia = nature.inertia;
    b.gusts = 0.25 * metre * nature.wind;
    b.most = 15 * earth;
    return b;
}

Swing Follow(const Body &body, const Run &run, int steps) {
    const size_t n = std::min(body.rest.length.size(), kMostParts), cut = std::max<size_t>(body.cut, 1), bones = n / cut, moments = run.moments();
    Swing out;
    out.turn.assign(bones, std::vector<double>(moments, 0)), out.speed = out.turn;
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
    Track x = track(run.x, false), y = track(run.y, false), turn = track(run.turn, true);
    for (Track *t : {&x, &y, &turn})
        for (std::vector<double> *v : {&t->at, &t->speed, &t->gain})
            for (double &one : *v) one *= body.inertia;
    std::vector<Track> own;
    for (const std::vector<double> &v : run.own) own.push_back(track(v, true));
    bool still = x.still && y.still && turn.still && own.size() <= bones;
    for (const Track &t : own) still = still && t.still;
    if (still && turn.at[0] == 0 && !(body.gusts > 0)) return out;

    struct At {
        double vx, vy, ax, ay, turn, turnSpeed, turnGain;
    };
    std::vector<At> carried;
    std::vector<Parts> pose, poseSpeed, poseGain, wind;
    carried.reserve(moments * steps);
    if (!own.empty()) pose.assign(moments * steps, Parts{}), poseSpeed = poseGain = pose;
    if (body.gusts > 0) wind.resize(moments * steps);
    // Gusts a second or two apart that go down along the strand, the quicker ones closer behind each other: each comes round
    // with the run, and together they are never twice the same within it.
    constexpr struct {
        double often, behind, strong, at;  // a second; one behind the other on a strand; its part of the wind; where it is at first
    } kGusts[] = {{0.37, 0.45, 0.5, 0}, {0.61, 0.7, 0.3, 0.21}, {0.97, 1.1, 0.2, 0.65}};
    for (size_t i = 0; i < moments; ++i)
        for (int k = 0; k < steps; ++k) {
            const double u = (double)k / steps;
            const auto a = turn.Between(i, u, apart, true);
            const size_t j = i + 1 == moments ? 0 : i + 1, step = carried.size();
            const auto between = [&](const std::vector<double> &v) { return v[i] + (v[j] - v[i]) * u; };
            carried.push_back({between(x.speed), between(y.speed), between(x.gain), between(y.gain), a[0], a[1], a[2]});
            for (size_t p = 0; p < own.size(); ++p) {
                const auto o = own[p].Between(i, u, apart, true);
                pose[step][p * cut] = o[0], poseSpeed[step][p * cut] = o[1], poseGain[step][p * cut] = o[2];
            }
            if (wind.empty()) continue;
            for (size_t p = 0; p < n; ++p) {
                double blows = 0;
                for (const auto &g : kGusts) {
                    const double times = std::max(1.0, std::floor(g.often * run.length + 0.5));
                    double sine, cosine;
                    SineCosine(2 * kPi * (times * (i + u) / moments - g.behind * (p + 0.5) / n + g.at + run.gust), &sine, &cosine);
                    blows += g.strong * sine;
                }
                wind[step][p] = body.gusts * blows;
            }
        }
    const auto at = [&](size_t i) {
        const At &c = carried[i];
        Carried to{c.vx, c.vy, c.ax, c.ay, c.turn, c.turnSpeed, c.turnGain};
        if (!own.empty()) to.own = pose[i].data(), to.ownSpeed = poseSpeed[i].data(), to.ownGain = poseGain[i].data();
        if (!wind.empty()) to.wind = wind[i].data();
        return to;
    };
    // On from step `i` to the one after it: in one, or where that is too long for it in four, sixteen and so on, what carries
    // it going evenly from the one to the other. What even the shortest do not follow is stopped where it is.
    State s{std::vector<double>(n, 0), std::vector<double>(n, 0), std::vector<double>(n, 0)}, next = s;
    const auto taken = [&] {
        std::swap(s, next);
        if (!(body.most > 0)) return;
        for (size_t p = 0; p < n; ++p)
            if (std::abs(s.speed[p]) > kWhips) s.speed[p] = s.speed[p] > 0 ? kWhips : -kWhips, s.gain[p] = 0;
    };
    const auto go = [&](size_t i) {
        const size_t j = (i + 1) % carried.size();
        next = s;
        if (Step(body, at(j), h, &next)) return taken();
        const Carried a = at(i), b = at(j);
        const double turned = Wrapped(b.turn - a.turn);
        Parts posed, posedSpeed, posedGain, blows;
        for (int parts = 4; parts <= kMostSteps; parts *= 4) {
            next = s;
            bool good = true;
            for (int k = 1; k <= parts && good; ++k) {
                const double u = (double)k / parts;
                const auto between = [u](double from, double to) { return from + (to - from) * u; };
                Carried c{between(a.vx, b.vx), between(a.vy, b.vy), between(a.ax, b.ax), between(a.ay, b.ay), b.turn - turned * (1 - u), between(a.turnSpeed, b.turnSpeed),
                          between(a.turnGain, b.turnGain)};
                for (size_t p = 0; p < n; ++p) {
                    if (b.own) posed[p] = b.own[p] - Wrapped(b.own[p] - a.own[p]) * (1 - u), posedSpeed[p] = between(a.ownSpeed[p], b.ownSpeed[p]), posedGain[p] = between(a.ownGain[p], b.ownGain[p]);
                    if (b.wind) blows[p] = between(a.wind[p], b.wind[p]);
                }
                if (b.own) c.own = posed.data(), c.ownSpeed = posedSpeed.data(), c.ownGain = posedGain.data();
                if (b.wind) c.wind = blows.data();
                good = Step(body, c, h / parts, &next);
            }
            if (good) return taken();
        }
        std::fill(s.speed.begin(), s.speed.end(), 0.0), std::fill(s.gain.begin(), s.gain.end(), 0.0);
    };
    // What a part as it was made is turned, of the finer ones it was cut into: as far as they are on the whole.
    const auto whole = [&](const std::vector<double> &fine, size_t bone) {
        double sum = 0;
        for (size_t k = bone * cut; k < (bone + 1) * cut; ++k) sum += fine[k];
        return sum / cut;
    };
    const auto joint = [&](const std::vector<double> &fine, size_t bone) { return whole(fine, bone) - (bone ? whole(fine, bone - 1) : 0); };

    // Round after round, the first from rest, until one is as the round before was: from there on all of it is the same.
    constexpr double kMet = 1e-7, kLongest = 240;  // radians; seconds
    const int most = std::max(3, (int)std::min(1000.0, std::ceil(kLongest / run.length)));
    bool met = false;
    while (!met && out.rounds < most) {
        out.open = 0;
        for (size_t i = 0; i < moments && !met; ++i) {
            double off = out.rounds ? 0 : 1;
            for (size_t p = 0; p < bones; ++p) {
                const double turned = joint(s.turn, p), bends = joint(s.speed, p);
                off = std::max({off, std::abs(turned - out.turn[p][i]), std::abs(bends - out.speed[p][i]) * apart});
                out.turn[p][i] = turned, out.speed[p][i] = bends;
            }
            met = off <= kMet;
            for (int k = 0; k < steps && !met; ++k) go(i * steps + k);
        }
        ++out.rounds;
    }
    if (met) return out;
    for (size_t p = 0; p < bones; ++p) out.open = std::max(out.open, std::abs(joint(s.turn, p) - out.turn[p][0]));
    // What is left open, taken off little by little, the more the nearer the end is.
    for (size_t p = 0; p < bones; ++p) {
        const double turned = joint(s.turn, p) - out.turn[p][0], faster = joint(s.speed, p) - out.speed[p][0];
        for (size_t i = 0; i < moments; ++i) {
            const double u = (double)i / moments, u2 = u * u, u3 = u2 * u;
            out.turn[p][i] -= (3 * u2 - 2 * u3) * turned + (u3 - u2) * faster * run.length;
            out.speed[p][i] -= (6 * u - 6 * u2) * turned / run.length + (3 * u2 - 2 * u) * faster;
        }
    }
    return out;
}

}  // namespace app::strand
