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
//
// Elements with pointer events (skin::Button's pointerDown and the rest) are told, as a web page's
// are, when the pointer comes over them and leaves (every element under it, not only the topmost,
// so an element holding a button stays entered while the pointer is on the button), and when it is
// pressed on them and let go -- the release goes to the element pressed, wherever the pointer is
// then. Only one with on:pointerdown or on:pointerup takes the press; one that is only entered and
// left leaves a press on it to wake the screen. The overlay says what is under the pointer as it
// moves (Hover) and carries out the events this makes (TakeEvents).
#pragma once

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "animelogon/skin.h"
#include "animelogon/tilt.h"

namespace press {

enum class Device { Mouse, Pen, Touch };

// The button under a point: the instance it is part of (ComponentLayer's index) and the button.
struct Hit {
    size_t instance = 0;
    animelogon::skin::Button button;
    // A slider's track, where it is empty and where full, in the same pixels as the points.
    float fromX = 0.0f, fromY = 0.0f, toX = 0.0f, toY = 0.0f;
    // Where it was drawn, in the same pixels: where on it a pointer event happens is told in shares
    // of this box.
    float left = 0.0f, top = 0.0f, right = 0.0f, bottom = 0.0f;
    // In a tilted panel the track and the box are as the panel is drawn flat, and this is how that is seen.
    std::optional<animelogon::tilt::View> tilt;

    // Where `at` is among them.
    animelogon::tilt::Point On(POINT at) const {
        return tilt ? tilt->Flat(at.x, at.y) : animelogon::tilt::Point{(double)at.x, (double)at.y};
    }
    // Moved by so many pixels, from a display's to the screen's, as the points are.
    void Shift(float x, float y) {
        fromX += x, toX += x, left += x, right += x;
        fromY += y, toY += y, top += y, bottom += y;
        if (tilt) tilt = tilt->Moved(x, y);
    }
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

    bool operator==(const Outcome &o) const {
        return wake == o.wake && action == o.action && instance == o.instance && sound == o.sound && call == o.call && button == o.button;
    }
};

// A button's action, or else its call, for one of its four.
inline Outcome Doing(const Hit &hit, const std::wstring &action, const animelogon::skin::Call &call) {
    if (!action.empty()) return Outcome{false, action, hit.instance, hit.button.sound};
    if (call.function.empty()) return {};
    return Outcome{false, {}, hit.instance, hit.button.sound, call, hit.button.key};
}

// What an element does for one of its pointer events with the pointer at `at`: its action, or its
// call given one more argument after its own, { x = ..., y = ... }, where `at` is on the element in
// shares of its box (0,0 its top left, 1,1 its bottom right; beyond them outside it). No sound: a
// button's sound is for what it does when pressed.
inline Outcome PointerEvent(const Hit &hit, const std::wstring &action, const animelogon::skin::Call &call, POINT at) {
    if (!action.empty()) return Outcome{false, action, hit.instance};
    if (call.function.empty()) return {};
    Outcome o{false, {}, hit.instance, {}, call, hit.button.key};
    const float w = hit.right - hit.left, h = hit.bottom - hit.top;
    const animelogon::tilt::Point p = hit.On(at);
    animelogon::expr::Table where;
    where.fields[L"x"] = animelogon::expr::Value::Number(w > 0.0f ? (p.x - hit.left) / w : 0.0);
    where.fields[L"y"] = animelogon::expr::Value::Number(h > 0.0f ? (p.y - hit.top) / h : 0.0);
    o.call.args.push_back(animelogon::expr::Value::Of(std::make_shared<const animelogon::expr::Table>(std::move(where))));
    return o;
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
        Event(*hit, hit->button.pointerDown, hit->button.callPointerDown, at);
        return Sliding() ? Slide(at) : Outcome{};
    }

    // The pointer moved to `at`, `hit` the button or element that takes presses under it. A held
    // button is held down only while its pointer is over it. What it hovers is Hover's.
    Outcome Move(Device device, POINT at, const std::optional<Hit> &hit) {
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
        const Held h = *held_;
        held_.reset();
        // The element pressed is told it was let go wherever the pointer is, before its press counts.
        Event(h.hit, h.hit.button.pointerUp, h.hit.button.callPointerUp, at);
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

    // The pointer is at `at` with `under` beneath it: every button and element with pointer events
    // it is over, of every instance, the topmost last. Those it was not over before are entered and
    // those it no longer is are left (on:pointerenter, on:pointerleave), the leaving first; nothing
    // under it (`under` empty) when it has gone -- off the screen, or a finger lifted.
    void Hover(const std::vector<Hit> &under, POINT at) {
        for (const Hit &was : hovered_)
            if (std::none_of(under.begin(), under.end(), [&](const Hit &h) { return SameHit(h, was); }))
                Event(was, was.button.pointerLeave, was.button.callPointerLeave, at);
        for (const Hit &now : under)
            if (std::none_of(hovered_.begin(), hovered_.end(), [&](const Hit &h) { return SameHit(h, now); }))
                Event(now, now.button.pointerEnter, now.button.callPointerEnter, at);
        hovered_ = under;
    }

    // The pointer events Down, Up and Hover made since this was last asked, in order.
    std::vector<Outcome> TakeEvents() { return std::exchange(events_, {}); }

    // A press of another kind (the right button), a wake: nothing is held or hovered any more, and
    // no pointer event is still to be carried out.
    void Cancel() {
        held_.reset();
        hovered_.clear();
        events_.clear();
    }

    // `instance` is gone from the screen: whatever of it was held or hovered, or still to be carried out, is too.
    void Forget(size_t instance) {
        if (held_ && held_->hit.instance == instance) held_.reset();
        hovered_.erase(std::remove_if(hovered_.begin(), hovered_.end(), [&](const Hit &h) { return h.instance == instance; }), hovered_.end());
        events_.erase(std::remove_if(events_.begin(), events_.end(), [&](const Outcome &e) { return e.instance == instance; }), events_.end());
    }

    // What `instance`'s buttons and elements show: the keys of those hovered and of the one held
    // down, none for none.
    std::vector<std::wstring> Hovered(size_t instance) const {
        std::vector<std::wstring> keys;
        for (const Hit &h : hovered_)
            if (h.instance == instance) keys.push_back(h.button.key);
        return keys;
    }
    std::wstring Pressed(size_t instance) const {
        return held_ && held_->inside && held_->hit.instance == instance ? held_->hit.button.key : std::wstring();
    }
    bool Holding() const { return held_.has_value(); }
    // The instance whose button or element is held down, if one is.
    std::optional<size_t> HoldingInstance() const {
        return held_ ? std::optional<size_t>(held_->hit.instance) : std::nullopt;
    }
    // Whether anything is hovered or held: what the buttons show may need clearing.
    bool Showing() const { return held_.has_value() || !hovered_.empty(); }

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
        const animelogon::tilt::Point p = k.On(at);
        const double along = length > 0.0 ? ((p.x - k.fromX) * dx + (p.y - k.fromY) * dy) / length : 0.0;
        const int n = (int)std::lround(std::clamp(along, 0.0, 1.0) * 100.0);
        if (n == held_->level) return {};
        held_->level = n;
        return Outcome{false, k.button.binds + L".set:" + std::to_wstring(n), k.instance};
    }

    static bool Same(const std::optional<Hit> &a, const Hit &b) { return a && SameHit(*a, b); }
    static bool SameHit(const Hit &a, const Hit &b) { return a.instance == b.instance && a.button.key == b.button.key; }

    // One of an element's pointer events, kept for TakeEvents when it does anything.
    void Event(const Hit &hit, const std::wstring &action, const animelogon::skin::Call &call, POINT at) {
        Outcome o = PointerEvent(hit, action, call, at);
        if (!(o == Outcome{})) events_.push_back(std::move(o));
    }

    std::optional<Held> held_;
    std::vector<Hit> hovered_;
    std::vector<Outcome> events_;
};

}  // namespace press
