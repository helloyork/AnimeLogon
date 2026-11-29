// Pressing components' buttons on the logon screen (overlay/src/press.h): what wakes the screen
// and what a button does.
#include "check.h"

#include "press.h"

using press::Device;
using press::Hit;
using press::Outcome;
using press::Router;

namespace {

const RECT kDisplay{0, 0, 1000, 800};

Hit Button(size_t instance, const wchar_t *key, const wchar_t *action, const wchar_t *longpress = L"") {
    Hit h;
    h.instance = instance;
    h.button.key = key;
    h.button.action = action;
    h.button.longpress = longpress;
    h.button.wheelUp = L"component.page.previous";
    h.button.wheelDown = L"component.page.next";
    return h;
}

const Outcome kNothing{};
const Outcome kWake{true, L"", 0};

Outcome Does(const wchar_t *action, size_t instance = 1) { return Outcome{false, action, instance}; }

}  // namespace

TEST(PressCarriesTheButtonsSound) {
    // A button's sound goes with each action it does: a press, a long press and the wheel.
    Router r;
    Hit h = Button(1, L"e1", L"wake", L"component.page.next");
    h.button.sound = L"assets/click.wav";
    CHECK(r.Down(Device::Mouse, {10, 10}, h, kDisplay, 0.0) == kNothing);
    const Outcome up = r.Up(Device::Mouse, {10, 10}, h);
    CHECK(up.action == L"wake" && up.sound == L"assets/click.wav");
    r.Down(Device::Mouse, {10, 10}, h, kDisplay, 0.0);
    const Outcome held = r.Tick(press::kLongPressSeconds + 0.1);
    CHECK(held.action == L"component.page.next" && held.sound == L"assets/click.wav");
    r.Up(Device::Mouse, {10, 10}, h);
    CHECK(r.Wheel(h, 120).sound == L"assets/click.wav");
    // A button without one, none.
    CHECK(r.Wheel(Button(1, L"e2", L"wake"), -120).sound.empty());
}

TEST(PressOutsideButtonsWakes) {
    Router r;
    CHECK(r.Down(Device::Mouse, {10, 10}, std::nullopt, kDisplay, 0.0) == kWake);
    CHECK(!r.Holding());
    CHECK(r.Down(Device::Touch, {10, 10}, std::nullopt, kDisplay, 0.0) == kWake);
}

TEST(PressCountsWhenReleasedOverTheButton) {
    const Hit next = Button(1, L"e3", L"component.page.next");
    Router r;
    CHECK(r.Down(Device::Mouse, {100, 100}, next, kDisplay, 0.0) == kNothing);
    CHECK(r.Holding() && r.Pressed(1) == L"e3" && r.Hovered(1) == L"e3" && r.Pressed(0).empty());
    CHECK(r.Up(Device::Mouse, {101, 100}, next) == Does(L"component.page.next"));
    CHECK(!r.Holding() && r.Pressed(1).empty() && r.Hovered(1) == L"e3");

    // Slid off and let go elsewhere: nothing. Slid back on: held down again, and it counts.
    CHECK(r.Down(Device::Mouse, {100, 100}, next, kDisplay, 1.0) == kNothing);
    CHECK(r.Move(Device::Mouse, {400, 400}, std::nullopt) == kNothing);
    CHECK(r.Pressed(1).empty() && r.Hovered(1).empty() && r.Holding());
    CHECK(r.Up(Device::Mouse, {400, 400}, std::nullopt) == kNothing);
    CHECK(r.Down(Device::Mouse, {100, 100}, next, kDisplay, 2.0) == kNothing);
    r.Move(Device::Mouse, {400, 400}, Button(2, L"e3", L"wake"));  // another instance's button with the same key
    CHECK(r.Pressed(1).empty());
    r.Move(Device::Mouse, {100, 100}, next);
    CHECK(r.Pressed(1) == L"e3");
    CHECK(r.Up(Device::Mouse, {100, 100}, next) == Does(L"component.page.next"));
}

TEST(PressHeldLongDoesTheLongPressOnce) {
    const Hit both = Button(1, L"e3", L"media.toggle", L"wake");
    Router r;
    r.Down(Device::Pen, {100, 100}, both, kDisplay, 10.0);
    CHECK(r.Tick(10.3) == kNothing);
    CHECK(r.Tick(10.0 + press::kLongPressSeconds + 0.01) == Does(L"wake"));
    CHECK(r.Tick(12.0) == kNothing);
    CHECK(r.Up(Device::Pen, {100, 100}, both) == kNothing);  // the release no longer presses it

    // Without a long press, holding does nothing and the release presses it.
    const Hit tap = Button(1, L"e4", L"component.page.next");
    r.Down(Device::Touch, {100, 100}, tap, kDisplay, 20.0);
    CHECK(r.Tick(25.0) == kNothing);
    CHECK(r.Up(Device::Touch, {100, 100}, tap) == Does(L"component.page.next"));

    // Slid off, the long press does not happen.
    r.Down(Device::Mouse, {100, 100}, both, kDisplay, 30.0);
    r.Move(Device::Mouse, {500, 500}, std::nullopt);
    CHECK(r.Tick(31.0) == kNothing);
}

TEST(PressSwipeUpFromTheBottomEdgeAlwaysWakes) {
    const Hit low = Button(1, L"e3", L"component.page.next");
    Router r;
    // A finger on a button near the bottom edge, swiping up: the screen wakes.
    CHECK(r.Down(Device::Touch, {500, 780}, low, kDisplay, 0.0) == kNothing);
    CHECK(r.Move(Device::Touch, {500, 760}, low) == kNothing);
    CHECK(r.Move(Device::Touch, {500, 680}, low) == kWake);
    CHECK(!r.Holding());
    // Higher up the display, or with the mouse, a drag up is only a drag.
    r.Down(Device::Touch, {500, 400}, low, kDisplay, 1.0);
    CHECK(r.Move(Device::Touch, {500, 100}, std::nullopt) == kNothing);
    r.Up(Device::Touch, {500, 100}, std::nullopt);
    r.Down(Device::Mouse, {500, 780}, low, kDisplay, 2.0);
    CHECK(r.Move(Device::Mouse, {500, 300}, std::nullopt) == kNothing);
}

TEST(PressWheelAndOtherPointers) {
    const Hit list = Button(3, L"e9", L"component.page.next");
    Router r;
    CHECK(r.Wheel(list, 120) == Does(L"component.page.previous", 3));
    CHECK(r.Wheel(list, -120) == Does(L"component.page.next", 3));
    CHECK(r.Wheel(std::nullopt, 120) == kNothing);
    Hit bare = list;
    bare.button.wheelUp.clear();
    CHECK(r.Wheel(bare, 120) == kNothing);

    // A second pointer while one holds a button is let be, and another device's moves are not its.
    r.Down(Device::Touch, {100, 100}, list, kDisplay, 0.0);
    CHECK(r.Down(Device::Mouse, {900, 700}, std::nullopt, kDisplay, 0.1) == kNothing);
    CHECK(r.Up(Device::Mouse, {100, 100}, list) == kNothing && r.Holding());
    CHECK(r.Up(Device::Touch, {100, 100}, list) == Does(L"component.page.next", 3));

    // Cancelled: nothing held, nothing hovered.
    r.Down(Device::Mouse, {100, 100}, list, kDisplay, 1.0);
    r.Cancel();
    CHECK(!r.Showing() && r.Up(Device::Mouse, {100, 100}, list) == kNothing);
}

namespace {

// A slider along x from 100 to 300 at y 50, setting the volume.
Hit Slider(size_t instance = 1) {
    Hit h;
    h.instance = instance;
    h.button.key = L"e5";
    h.button.binds = L"system.volume";
    h.button.step = 0.05f;
    h.fromX = 100.0f, h.fromY = 50.0f, h.toX = 300.0f, h.toY = 50.0f;
    return h;
}

}  // namespace

TEST(PressSliderSetsWhereThePointerIsAlongIt) {
    const Hit s = Slider();
    Router r;
    // Pressed a quarter of the way along: that much, at once.
    CHECK(r.Down(Device::Mouse, {150, 52}, s, kDisplay, 0.0) == Does(L"system.volume.set:25"));
    CHECK(r.Pressed(1) == L"e5");
    // Dragged: each new whole percent, once; past its ends, its ends; off it, still held.
    CHECK(r.Move(Device::Mouse, {150, 70}, s) == kNothing);
    CHECK(r.Move(Device::Mouse, {201, 50}, s) == Does(L"system.volume.set:51"));
    CHECK(r.Move(Device::Mouse, {900, 400}, std::nullopt) == Does(L"system.volume.set:100"));
    CHECK(r.Pressed(1) == L"e5");
    CHECK(r.Move(Device::Mouse, {0, 50}, std::nullopt) == Does(L"system.volume.set:0"));
    // Let go anywhere: nothing more, and nothing like a press.
    CHECK(r.Up(Device::Mouse, {0, 50}, std::nullopt) == kNothing);
    CHECK(r.Down(Device::Mouse, {300, 50}, s, kDisplay, 1.0) == Does(L"system.volume.set:100"));
    CHECK(r.Up(Device::Mouse, {300, 50}, s) == kNothing);
    CHECK(r.Tick(5.0) == kNothing);

    // The wheel steps it by its step, in percent.
    CHECK(r.Wheel(s, 120) == Does(L"system.volume.step:+5") && r.Wheel(s, -120) == Does(L"system.volume.step:-5"));

    // Turned to stand upright (empty at the bottom): along it is up.
    Hit up = s;
    up.fromX = up.toX = 50.0f, up.fromY = 300.0f, up.toY = 100.0f;
    CHECK(r.Down(Device::Pen, {48, 250}, up, kDisplay, 2.0) == Does(L"system.volume.set:25"));
    CHECK(r.Move(Device::Pen, {60, 150}, std::nullopt) == Does(L"system.volume.set:75"));
    CHECK(r.Up(Device::Pen, {60, 150}, std::nullopt) == kNothing);
}

TEST(PressSliderNearTheBottomEdgeStillLetsASwipeWake) {
    Hit s = Slider();
    s.fromY = s.toY = 780.0f;
    Router r;
    CHECK(r.Down(Device::Touch, {200, 780}, s, kDisplay, 0.0) == Does(L"system.volume.set:50"));
    CHECK(r.Move(Device::Touch, {200, 700}, s) == kNothing);
    CHECK(r.Move(Device::Touch, {200, 600}, std::nullopt) == kWake);
    CHECK(!r.Holding());
}

TEST(PressAbsolutePacketsPutThePointerWhereTheySay) {
    // The primary display, 1920x1080: the corners, and points written as SendInput writes them.
    const RECT primary{0, 0, 1920, 1080};
    CHECK(press::AbsolutePoint(0, 0, primary).x == 0 && press::AbsolutePoint(0, 0, primary).y == 0);
    CHECK(press::AbsolutePoint(65535, 65535, primary).x == 1919 && press::AbsolutePoint(65535, 65535, primary).y == 1079);
    for (LONG x : {71L, 178L, 294L, 1000L}) {
        const LONG ax = (LONG)((x * 65535LL) / 1919), ay = (LONG)((106 * 65535LL) / 1079);
        const POINT p = press::AbsolutePoint(ax, ay, primary);
        CHECK(p.x == x && p.y == 106);
    }
    // All the displays, one of them left of the primary.
    const RECT all{-1280, 0, 1920, 1080};
    CHECK(press::AbsolutePoint(0, 32768, all).x == -1280);
    CHECK(press::AbsolutePoint(65535, 0, all).x == 1919);
    // Out of range values stay on the screen.
    CHECK(press::AbsolutePoint(70000, -5, primary).x == 1919 && press::AbsolutePoint(70000, -5, primary).y == 0);
}
