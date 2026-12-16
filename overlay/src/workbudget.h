// How much of each turn of the logon screen's frame loop its components may take, and which of them
// are hidden when they cannot keep up (ComponentLayer::LimitWork). The frame loop does everything on
// one thread, the watchdog's included: a theme of 64 components that each take a tenth of a second to
// evaluate would hold one turn for over six seconds, past what the watchdog allows. This keeps the
// count; the layer measures, and evaluates and hides what it says.
#pragma once

#include <algorithm>
#include <cstddef>
#include <vector>

class WorkBudget {
public:
    // A turn evaluates the components, and the next draw lays out again those that changed, until this
    // much is spent; the rest wait for the next turn, which starts where this one stopped.
    static constexpr double kTurnSeconds = 0.25;
    // When every turn has stopped short for this long, the components cannot keep up: the costliest are
    // hidden, until what those left need of every second is no more than kShareSeconds. How many
    // components a theme shows, and how heavy, is its owner's choice, so this leaves them most of each
    // second and some seconds to catch up: what it keeps is the screen being drawn at all and answering
    // a key, not its frame rate.
    static constexpr double kBehindSeconds = 5.0;
    static constexpr double kShareSeconds = 0.8;

    // One more instance, at the end.
    void Add() { costs_.emplace_back(); }
    size_t size() const { return costs_.size(); }

    // A turn looks at the instances from this one on, wrapping round, while More says it may.
    size_t Start() const { return next_; }
    static bool More(double spent) { return spent < kTurnSeconds; }

    // Looking at `instance` took `seconds`, which evaluated it or not and changed what it shows or not.
    // Returns what that counts against the turn: with a change, also the laying out its next draw will
    // do, as long as the last ones took. The first look counts as an evaluation whatever it did (a
    // format 2 component is always evaluated then; format 1 has no evaluation but its words).
    double Looked(size_t instance, double seconds, bool evaluated, bool changed) {
        Cost &c = costs_[instance];
        c.spent += seconds;
        if (evaluated || !c.seen) {
            c.evaluation = c.seen ? Smooth(c.evaluation, seconds) : seconds;
            c.seen = true;
        }
        if (!changed) return seconds;
        if (c.laying > 0.0) {
            c.layout = c.laidOut ? Smooth(c.layout, c.laying) : c.laying;
            c.laidOut = true;
            c.laying = 0.0;
        }
        return seconds + c.layout;
    }
    // A draw laid `instance` out after a change in `seconds` (on each display it shows on).
    void Laid(size_t instance, double seconds) {
        costs_[instance].laying += seconds;
        costs_[instance].spent += seconds;
    }

    // Other instances take the place of some: how far behind those were says nothing of these.
    void Afresh() { behindSince_ = -1.0; }

    // What a turn decided: the instances to hide, the costliest first (none until the components have
    // been behind for kBehindSeconds), and for the log how long they were behind, what all of them
    // needed of every second, and what those left need.
    struct Shed {
        std::vector<size_t> hide;
        double behind = 0.0, needed = 0.0, left = 0.0;
    };
    // The turn looked at `looked` instances from Start -- all of them, or it stopped short -- and ended
    // at `now`, in seconds. `live` says which instances count, shown and moving (not held still);
    // `everySecond`, which of those a Tick each second evaluates again (SkinView::EverySecond). An
    // instance is only weighed once it has been looked at; until each that counts has been, nothing
    // is hidden.
    Shed Ended(size_t looked, double now, const std::vector<bool> &live, const std::vector<bool> &everySecond) {
        const size_t n = costs_.size();
        if (n) next_ = (next_ + looked) % n;
        if (looked >= n) {
            behindSince_ = -1.0;
            return {};
        }
        if (behindSince_ < 0.0) {
            Restart(now);
            return {};
        }
        const double seconds = now - behindSince_;
        if (seconds < kBehindSeconds) return {};
        for (size_t i = 0; i < n; ++i)
            if (live[i] && !costs_[i].seen) return {};
        // What each needs of every second: once a second what an evaluation and its laying out take, for
        // one evaluated each second; at least what it did take while they were behind, for any.
        struct Load {
            size_t instance;
            double perSecond;
        };
        std::vector<Load> loads;
        Shed shed;
        shed.behind = seconds;
        for (size_t i = 0; i < n; ++i) {
            if (!live[i]) continue;
            const Cost &c = costs_[i];
            const double perSecond = std::max(everySecond[i] ? c.evaluation + c.layout : 0.0, c.spent / seconds);
            loads.push_back({i, perSecond});
            shed.needed += perSecond;
        }
        // The costliest first; of two alike, the one placed later.
        std::sort(loads.begin(), loads.end(), [](const Load &a, const Load &b) {
            return a.perSecond != b.perSecond ? a.perSecond > b.perSecond : a.instance > b.instance;
        });
        // They were behind: at least one goes, even when what they seem to need fits.
        shed.left = shed.needed;
        for (const Load &l : loads) {
            if (!shed.hide.empty() && shed.left <= kShareSeconds) break;
            shed.hide.push_back(l.instance);
            shed.left -= l.perSecond;
        }
        shed.left = std::max(0.0, shed.left);
        Restart(now);
        return shed;
    }

private:
    struct Cost {
        bool seen = false;        // looked at at least once
        double evaluation = 0.0;  // seconds an evaluation takes, smoothed
        bool laidOut = false;
        double layout = 0.0;      // seconds the draws after a change take to lay it out, smoothed
        double laying = 0.0;      // what the draws since its last change took to lay it out, so far
        double spent = 0.0;       // all it took since the components fell behind
    };
    static double Smooth(double was, double now) { return was + (now - was) * 0.3; }
    // They are behind from `now`: what each takes is counted from here.
    void Restart(double now) {
        behindSince_ = now;
        for (Cost &c : costs_) c.spent = 0.0;
    }

    std::vector<Cost> costs_;
    size_t next_ = 0;
    double behindSince_ = -1.0;  // when every turn started stopping short, or -1
};
