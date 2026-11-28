// Pressing the buttons of format 2 components on the logon screen (alc <button>), and when a press
// wakes the screen instead. It is told where each press, move and release is, which button is
// under it (if any) and the time; the overlay carries out what it answers.
//
// A button works as buttons do: it is held down while the pointer that pressed it is over it,
// and pressing it counts when that pointer is released over it. Held long enough, a button with a
// long press does that instead, at once. A press anywhere that is not a button wakes the screen,
// as every press did before. A pen or finger that presses a button near the bottom edge and
// swipes up wakes the screen all the same: nothing a component does keeps that from working.
#pragma once

#include <windows.h>

#include <optional>
#include <string>

#include "animelogon/skin.h"

namespace press {

enum class Device { Mouse, Pen, Touch };

// The button under a point: the instance it is part of (ComponentLayer's index) and the button.
struct Hit {
    size_t instance = 0;
    animelogon::skin::Button button;
};

// What to do about an input: wake the screen, or carry out an instance's action (alc::IsAction).
struct Outcome {
    bool wake = false;
    std::wstring action;
    size_t instance = 0;

    bool operator==(const Outcome &o) const { return wake == o.wake && action == o.action && instance == o.instance; }
};

constexpr double kLongPressSeconds = 0.6;
// A swipe up wakes when it starts this near the bottom edge of its display and goes up this far,
// both in shares of the display's height.
constexpr double kSwipeStarts = 0.1;
constexpr double kSwipeRises = 0.12;

class Router {
public:
    // A press starts at `at`, on `display`, with `hit` under it. Another pointer pressing while
    // one holds a button is let be.
    Outcome Down(Device device, POINT at, const std::optional<Hit> &hit, const RECT &display, double now) {
        if (held_) return {};
        if (!hit) return Outcome{true, {}, 0};
        Held h;
        h.device = device;
        h.hit = *hit;
        h.start = at;
        h.since = now;
        const LONG height = display.bottom - display.top;
        h.display = height;
        h.swipe = device != Device::Mouse && height > 0 && at.y >= display.bottom - (LONG)(kSwipeStarts * height);
        held_ = h;
        if (device == Device::Mouse) hovered_ = hit;
        return {};
    }

    // The pointer moved to `at`. The mouse hovers buttons whether or not it is held down; a held
    // button is held down only while its pointer is over it.
    Outcome Move(Device device, POINT at, const std::optional<Hit> &hit) {
        if (device == Device::Mouse) hovered_ = hit;
        if (!held_ || held_->device != device) return {};
        held_->inside = Same(hit, held_->hit);
        if (held_->swipe && held_->start.y - at.y >= (LONG)(kSwipeRises * held_->display)) {
            held_.reset();
            return Outcome{true, {}, 0};
        }
        return {};
    }

    // The pointer that pressed is released at `at`.
    Outcome Up(Device device, POINT at, const std::optional<Hit> &hit) {
        if (!held_ || held_->device != device) return {};
        if (device == Device::Mouse) hovered_ = hit;
        const Held h = *held_;
        held_.reset();
        (void)at;
        if (!Same(hit, h.hit) || h.long_ || h.hit.button.action.empty()) return {};
        return Outcome{false, h.hit.button.action, h.hit.instance};
    }

    // Once a frame or so: a button with a long press, held down long enough, does it.
    Outcome Tick(double now) {
        if (!held_ || held_->long_ || !held_->inside || held_->hit.button.longpress.empty()) return {};
        if (now - held_->since < kLongPressSeconds) return {};
        held_->long_ = true;
        return Outcome{false, held_->hit.button.longpress, held_->hit.instance};
    }

    // The wheel turned over `hit`: up (positive) or down. Elsewhere it does nothing.
    Outcome Wheel(const std::optional<Hit> &hit, int delta) {
        if (!hit || delta == 0) return {};
        const std::wstring &action = delta > 0 ? hit->button.wheelUp : hit->button.wheelDown;
        if (action.empty()) return {};
        return Outcome{false, action, hit->instance};
    }

    // A press of another kind (the right button), a wake: nothing is held or hovered any more.
    void Cancel() {
        held_.reset();
        hovered_.reset();
    }

    // What `instance`'s buttons show: the key of the one hovered and of the one held down, empty
    // for none.
    std::wstring Hovered(size_t instance) const {
        return hovered_ && hovered_->instance == instance ? hovered_->button.key : std::wstring();
    }
    std::wstring Pressed(size_t instance) const {
        return held_ && held_->inside && held_->hit.instance == instance ? held_->hit.button.key : std::wstring();
    }
    bool Holding() const { return held_.has_value(); }
    // Whether anything is hovered or held: what the buttons show may need clearing.
    bool Showing() const { return held_.has_value() || hovered_.has_value(); }

private:
    struct Held {
        Device device = Device::Mouse;
        Hit hit;
        POINT start{};
        double since = 0.0;
        LONG display = 0;     // its display's height
        bool swipe = false;   // started near the bottom edge, by pen or finger
        bool inside = true;   // the pointer is over the button
        bool long_ = false;   // its long press was done
    };

    static bool Same(const std::optional<Hit> &a, const Hit &b) {
        return a && a->instance == b.instance && a->button.key == b.button.key;
    }

    std::optional<Held> held_;
    std::optional<Hit> hovered_;
};

}  // namespace press
