// Pressing the buttons of format 2 components on the logon screen (alc <button>), and when a press
// wakes the screen instead. It is told where each press, move and release is, which button is
// under it (if any) and the time; the overlay carries out what it answers.
//
// A button works as buttons do: it is held down while the pointer that pressed it is over it,
// and pressing it counts when that pointer is released over it. Held long enough, a button with a
// long press does that instead, at once. A press anywhere that is not a button wakes the screen,
// as every press did before. A pen or finger that presses a button near the bottom edge and
// swipes up wakes the screen all the same: nothing a component does keeps that from working.
//
// A slider (Button::binds) is held from the press to the release wherever the pointer goes, and
// sets its value from how far along its track the pointer is: at the press and each time that
// comes to another whole percent. The wheel over it steps the value.
#pragma once

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <optional>
#include <string>

#include "animelogon/skin.h"

namespace press {

enum class Device { Mouse, Pen, Touch };

// The button under a point: the instance it is part of (ComponentLayer's index) and the button.
struct Hit {
    size_t instance = 0;
    animelogon::skin::Button button;
    // A slider's track, where it is empty and where full, in the same pixels as the points.
    float fromX = 0.0f, fromY = 0.0f, toX = 0.0f, toY = 0.0f;
};

// Where a raw mouse packet that carries its own position (MOUSE_MOVE_ABSOLUTE: a tablet, a remote
// desktop, a virtual machine's pointer) puts the pointer: `x` and `y` are 0..65535 across `screen`,
// the primary display or, for MOUSE_VIRTUAL_DESKTOP, all of them. The cursor itself may not have
// moved there yet when the packet is read, so the packet is believed.
inline POINT AbsolutePoint(LONG x, LONG y, const RECT &screen) {
    const LONG w = screen.right - screen.left, h = screen.bottom - screen.top;
    return POINT{screen.left + (LONG)std::lround((double)std::clamp(x, 0L, 65535L) * (w - 1) / 65535.0),
                 screen.top + (LONG)std::lround((double)std::clamp(y, 0L, 65535L) * (h - 1) / 65535.0)};
}

// What to do about an input: wake the screen, carry out an instance's action (alc::IsAction), or
// call its component's backend (skin::Call).
struct Outcome {
    bool wake = false;
    std::wstring action;
    size_t instance = 0;
    // The button's sound (skin::Button::sound), played as the action is carried out; empty for none.
    std::wstring sound;
    // What the button calls of the backend instead of an action, and the button (its key), which
    // shows its pending: until the answer comes.
    animelogon::skin::Call call;
    std::wstring button;
    // A key the instance's frontend script takes (its on_key), as <keys take> names it: the key goes
    // to the script.
    std::wstring key;

    bool operator==(const Outcome &o) const {
        return wake == o.wake && action == o.action && instance == o.instance && sound == o.sound && call == o.call && button == o.button &&
               key == o.key;
    }
};

// A button's action, or else its call, for one of its four.
inline Outcome Doing(const Hit &hit, const std::wstring &action, const animelogon::skin::Call &call) {
    if (!action.empty()) return Outcome{false, action, hit.instance, hit.button.sound};
    if (call.function.empty()) return {};
    return Outcome{false, {}, hit.instance, hit.button.sound, call, hit.button.key};
}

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
        return Sliding() ? Slide(at) : Outcome{};
    }

    // The pointer moved to `at`. The mouse hovers buttons whether or not it is held down; a held
    // button is held down only while its pointer is over it.
    Outcome Move(Device device, POINT at, const std::optional<Hit> &hit) {
        if (device == Device::Mouse) hovered_ = hit;
        if (!held_ || held_->device != device) return {};
        held_->inside = Sliding() || Same(hit, held_->hit);
        if (held_->swipe && held_->start.y - at.y >= (LONG)(kSwipeRises * held_->display)) {
            held_.reset();
            return Outcome{true, {}, 0};
        }
        return Sliding() ? Slide(at) : Outcome{};
    }

    // The pointer that pressed is released at `at`.
    Outcome Up(Device device, POINT at, const std::optional<Hit> &hit) {
        if (!held_ || held_->device != device) return {};
        if (device == Device::Mouse) hovered_ = hit;
        const Held h = *held_;
        held_.reset();
        (void)at;
        if (!Same(hit, h.hit) || h.long_ || !h.hit.button.binds.empty()) return {};
        return Doing(h.hit, h.hit.button.action, h.hit.button.callPress);
    }

    // Once a frame or so: a button with a long press, held down long enough, does it.
    Outcome Tick(double now) {
        if (!held_ || held_->long_ || !held_->inside ||
            (held_->hit.button.longpress.empty() && held_->hit.button.callLongpress.function.empty()))
            return {};
        if (now - held_->since < kLongPressSeconds) return {};
        held_->long_ = true;
        return Doing(held_->hit, held_->hit.button.longpress, held_->hit.button.callLongpress);
    }

    // The wheel turned over `hit`: up (positive) or down. Elsewhere it does nothing.
    Outcome Wheel(const std::optional<Hit> &hit, int delta) {
        if (!hit || delta == 0) return {};
        if (!hit->button.binds.empty()) {
            const int step = std::clamp((int)std::lround(hit->button.step * 100.0f), 1, 100);
            return Outcome{false, hit->button.binds + (delta > 0 ? L".step:+" : L".step:-") + std::to_wstring(step), hit->instance};
        }
        return delta > 0 ? Doing(*hit, hit->button.wheelUp, hit->button.callWheelUp)
                         : Doing(*hit, hit->button.wheelDown, hit->button.callWheelDown);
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
        int level = -1;       // a slider: the percent it last set
    };

    bool Sliding() const { return held_ && !held_->hit.button.binds.empty(); }

    // How far along the held slider's track `at` is, as its value's .set:N; nothing when that is
    // what it last set.
    Outcome Slide(POINT at) {
        const Hit &k = held_->hit;
        const double dx = (double)k.toX - k.fromX, dy = (double)k.toY - k.fromY, length = dx * dx + dy * dy;
        const double along = length > 0.0 ? ((at.x - k.fromX) * dx + (at.y - k.fromY) * dy) / length : 0.0;
        const int n = (int)std::lround(std::clamp(along, 0.0, 1.0) * 100.0);
        if (n == held_->level) return {};
        held_->level = n;
        return Outcome{false, k.button.binds + L".set:" + std::to_wstring(n), k.instance};
    }

    static bool Same(const std::optional<Hit> &a, const Hit &b) {
        return a && a->instance == b.instance && a->button.key == b.button.key;
    }

    std::optional<Held> held_;
    std::optional<Hit> hovered_;
};

}  // namespace press
