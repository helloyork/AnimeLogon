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

// An instance leaves the screen with its theme: what was held or hovered of it is let go of without doing
// anything, and that of the others stays.
TEST(PressForgetsAnInstanceThatLeftTheScreen) {
    Router r;
    const Hit gone = Button(1, L"e1", L"wake", L"component.page.next"), stays = Button(2, L"e1", L"component.page.next");
    r.Down(Device::Mouse, {10, 10}, gone, kDisplay, 0.0);
    r.Forget(2);
    CHECK(r.Holding());
    r.Forget(1);
    CHECK(!r.Holding());
    CHECK(r.Tick(press::kLongPressSeconds + 0.1) == kNothing);
    CHECK(r.Up(Device::Mouse, {10, 10}, gone) == kNothing);
    r.Down(Device::Mouse, {10, 10}, stays, kDisplay, 1.0);
    r.Forget(1);
    CHECK(r.Up(Device::Mouse, {10, 10}, stays) == Does(L"component.page.next", 2));
}

TEST(PressOutsideButtonsWakes) {
    Router r;
    CHECK(r.Down(Device::Mouse, {10, 10}, std::nullopt, kDisplay, 0.0) == kWake);
    CHECK(!r.Holding());
    CHECK(r.Down(Device::Touch, {10, 10}, std::nullopt, kDisplay, 0.0) == kWake);
}

TEST(PressCountsWhenReleasedOverTheButton) {
    const Hit next = Button(1, L"e3", L"component.page.next");
    const std::vector<std::wstring> e3{L"e3"};
    Router r;
    r.Hover({next}, {100, 100});
    CHECK(r.Down(Device::Mouse, {100, 100}, next, kDisplay, 0.0) == kNothing);
    CHECK(r.Holding() && r.Pressed(1) == L"e3" && r.Hovered(1) == e3 && r.Pressed(0).empty() && r.Hovered(0).empty());
    CHECK(r.Up(Device::Mouse, {101, 100}, next) == Does(L"component.page.next"));
    CHECK(!r.Holding() && r.Pressed(1).empty() && r.Hovered(1) == e3);

    // Slid off and let go elsewhere: nothing. Slid back on: held down again, and it counts.
    CHECK(r.Down(Device::Mouse, {100, 100}, next, kDisplay, 1.0) == kNothing);
    CHECK(r.Move(Device::Mouse, {400, 400}, std::nullopt) == kNothing);
    r.Hover({}, {400, 400});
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

// An element with pointer events, drawn at 100..300 by 100..200, of instance 1: its events call
// functions of the frontend script named after them.
Hit Pointing(const wchar_t *key, bool presses) {
    Hit h;
    h.instance = 1;
    h.button.key = key;
    h.button.presses = presses;
    for (auto [call, name] : {std::pair{&h.button.callPointerEnter, L"entered"}, std::pair{&h.button.callPointerLeave, L"left"},
                              std::pair{&h.button.callPointerDown, L"down"}, std::pair{&h.button.callPointerUp, L"up"}}) {
        call->function = name;
        call->script = true;
        call->args = {animelogon::expr::Value::String(key)};
    }
    h.left = 100, h.top = 100, h.right = 300, h.bottom = 200;
    return h;
}

// The function an event calls, the key it was given and where the pointer was on the element.
struct Called {
    std::wstring function, key;
    double x = 0, y = 0;
};
std::vector<Called> CallsOf(const std::vector<Outcome> &events) {
    std::vector<Called> out;
    for (const Outcome &o : events) {
        Called c;
        c.function = o.call.function;
        if (o.call.args.size() == 2) {
            c.key = o.call.args[0].string();
            if (const animelogon::expr::Table *t = o.call.args[1].table()) {
                c.x = t->Field(L"x").number();
                c.y = t->Field(L"y").number();
            }
        }
        out.push_back(c);
    }
    return out;
}

}  // namespace

TEST(PressPointerEnterAndLeaveAsOnAWebPage) {
    // A card that is only entered and left, and a button on it: coming over the button keeps the
    // card entered, and each is told where the pointer is on it in shares of its box.
    const Hit card = Pointing(L"e1", false);
    Hit button = Button(1, L"e2", L"component.page.next");
    button.left = 150, button.top = 120, button.right = 170, button.bottom = 140;
    Router r;
    r.Hover({card}, {150, 150});
    std::vector<Called> c = CallsOf(r.TakeEvents());
    CHECK(c.size() == 1 && c[0].function == L"entered" && c[0].key == L"e1" && c[0].x == 0.25 && c[0].y == 0.5);
    r.Hover({card, button}, {160, 130});
    CHECK(r.TakeEvents().empty());  // the card stays entered; the button has no pointer events
    CHECK((r.Hovered(1) == std::vector<std::wstring>{L"e1", L"e2"}));
    r.Hover({card}, {200, 150});
    CHECK(r.TakeEvents().empty());
    // Gone: the card is left, told where the pointer was last.
    r.Hover({}, {400, 150});
    c = CallsOf(r.TakeEvents());
    CHECK(c.size() == 1 && c[0].function == L"left" && c[0].x == 1.5);
    CHECK(r.Hovered(1).empty() && !r.Showing());
}

TEST(PressPointerDownAndUpGoToWhatWasPressed) {
    const Hit pad = Pointing(L"e5", true);
    Router r;
    CHECK(r.Down(Device::Touch, {200, 150}, pad, kDisplay, 0.0) == kNothing);  // taken: no wake
    std::vector<Called> c = CallsOf(r.TakeEvents());
    CHECK(c.size() == 1 && c[0].function == L"down" && c[0].x == 0.5 && c[0].y == 0.5 && r.Pressed(1) == L"e5");
    // Let go away from it: it is still the one told, and there is no press to count.
    CHECK(r.Up(Device::Touch, {500, 400}, std::nullopt) == kNothing);
    c = CallsOf(r.TakeEvents());
    CHECK(c.size() == 1 && c[0].function == L"up" && c[0].x == 2.0 && c[0].y == 3.0);

    // A built-in method in a pointer event is its action, with no sound.
    Hit page = Pointing(L"e6", true);
    page.button.pointerDown = L"component.page.next";
    page.button.sound = L"assets/click.wav";
    r.Down(Device::Mouse, {110, 110}, page, kDisplay, 1.0);
    const std::vector<Outcome> events = r.TakeEvents();
    CHECK(events.size() == 1 && events[0].action == L"component.page.next" && events[0].sound.empty() && events[0].call.function.empty());
    // Cancelled, nothing is left to carry out.
    r.Up(Device::Mouse, {110, 110}, page);
    r.Cancel();
    CHECK(r.TakeEvents().empty());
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

TEST(PressSliderOfATiltedPanelIsSetWhereThePointerIsOnIt) {
    // Its right end goes away from the viewer: half way along the track is seen right of the middle between
    // its ends, and the pointer there sets a half.
    using animelogon::tilt::Point;
    const animelogon::tilt::View view{animelogon::tilt::Angled(0.0, 60.0, 300.0), {200.0, 50.0}, {}};
    Hit s = Slider();
    s.fromX = 100.0f, s.toX = 300.0f, s.fromY = s.toY = 50.0f;
    s.tilt = view;
    const Point from = view.On().At(100.0, 50.0), half = view.On().At(200.0, 50.0), to = view.On().At(300.0, 50.0);
    CHECK(half.x - from.x > (to.x - half.x) * 1.5);
    Router r;
    CHECK(r.Down(Device::Mouse, {(LONG)std::lround(half.x), 50}, s, kDisplay, 0.0) == Does(L"system.volume.set:50"));
    CHECK(r.Move(Device::Mouse, {(LONG)std::lround(to.x) + 5, 50}, std::nullopt) == Does(L"system.volume.set:100"));
    CHECK(r.Move(Device::Mouse, {(LONG)std::lround(from.x) - 5, 50}, std::nullopt) == Does(L"system.volume.set:0"));
    // Dragged on, past where the panel's plane runs out of sight: still its far end.
    CHECK(r.Move(Device::Mouse, {900, 50}, std::nullopt) == Does(L"system.volume.set:100"));
    CHECK(r.Up(Device::Mouse, {0, 0}, std::nullopt) == kNothing);

    // On a display that is not the first, the points and the panel lie as much further on.
    Hit moved = s;
    moved.Shift(1000.0f, 200.0f);
    const Point p = moved.On({(LONG)std::lround(half.x) + 1000, 250});
    CHECK(std::fabs(p.x - 1200.0) < 2.0 && std::fabs(p.y - 250.0) < 0.5);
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
