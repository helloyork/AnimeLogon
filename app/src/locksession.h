// The components of the lock-screen preview that take input, live: pressed, hovered and dragged as
// on the logon screen, before the preview is woken. It runs the logon screen's own pieces for it --
// the component layer that draws and hit-tests them (overlay/src/componentlayer.h) and the router
// that decides what a press, a move, a release and the wheel come to (overlay/src/press.h) -- so a
// press lands on the same button, a press anywhere else wakes the screen, and a pen or finger
// swiping up from the bottom edge wakes it whatever is under it.
//
// What the components ask the machine to do is only shown, never done: the volume, the brightness,
// muting, what plays and the wallpaper's music change in what the components are given to show
// (a slider moves, a play button turns to pause), the display "turns off" in the page, and theme.next
// shows another theme in the preview; nothing reaches the machine's sound, screen or media. The
// components' backends are not run in a preview (their calls are not made, service.ready is false)
// and nor are their frontend scripts: what they show comes from their stores, as the theme page shows
// them.
#pragma once

#include <windows.h>

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "animelogon/data.h"
#include "animelogon/expr.h"
#include "animelogon/settings.h"
#include "animelogon/skinpreview.h"

#include "wall.h"

namespace animelogon::alc {
class Instance;
struct Component;
}  // namespace animelogon::alc

namespace app {

// Whether a component takes input on the lock screen: its markup has a button, a slider or an element
// with a pointer event (on:..., bind:value), reads where the pointer is (Pointer), or it takes keys
// (<permissions><keys>). One that takes none is drawn as a picture, as before.
bool TakesInput(const animelogon::alc::Component &component);

// The theme a component's theme.next (`forward`) or theme.previous shows after `current`, as the logon
// screen picks it (overlay/src/themestep.h): the favourites first, then the rest as the library lists
// them, going round. Empty when there is no other.
std::wstring StepTheme(const std::vector<std::wstring> &favorites, const std::vector<std::wstring> &library,
                       const std::wstring &current, bool forward);

// One placement the session draws live.
struct LivePlacement {
    std::wstring instance;   // its id in the theme
    std::wstring component;  // its component's id
    std::shared_ptr<const animelogon::alc::Instance> drawing;
    // Its component's store block as the service keeps it (componentdata.h); none while it has none.
    std::shared_ptr<const animelogon::expr::Value> store;
};

class LockSession {
public:
    LockSession();
    ~LockSession();
    LockSession(const LockSession &) = delete;
    LockSession &operator=(const LockSession &) = delete;

    // Sets the placements up as on a picture `width` x `height` of the theme, each drawn once so that
    // its buttons are where they are drawn. `screens`: where the displays are on it when it is a wall
    // of them (wall.h), the components drawn on each that shows them; empty for one display. `user`
    // is who has locked the screen (session.user). False when nothing can be drawn.
    bool Open(std::vector<LivePlacement> placements, UINT width, UINT height, const std::vector<Screen> &screens,
              const animelogon::ClockStyle &style, const animelogon::RegionalFormat &format, const std::wstring &user);
    // The battery, what plays and the rest as they are now; what the components asked for is laid
    // over it (the volume they set, playback paused) until the machine's own changes under it.
    void SetData(const animelogon::data::Snapshot &now);
    // The keys the components take (<permissions><keys>), the first placement to take a key having
    // it: one press of one of them goes to a component each time the screen comes up.
    std::vector<unsigned> Keys() const;

    // What an input came to, for the page.
    struct Answer {
        bool wake = false;   // the screen wakes
        int themeStep = 0;   // theme.next (+1) or theme.previous (-1): another theme is shown
        bool took = false;   // a component took it
    };
    enum class Input { Move, Down, Up, Wheel, Leave, Cancel };
    enum class Device { Mouse, Pen, Touch };
    // The pointer at (`x`, `y`) in the picture's pixels. Down: the primary button, a pen or a finger
    // touching; anything else that presses is a wake the page sees to itself. Wheel: `wheel` in
    // WHEEL_DELTA steps, up positive. Leave: the pointer has gone (a finger lifted, the mouse out of
    // the window). Cancel: the screen woke another way; nothing is held or hovered any more.
    Answer Pointer(Input input, Device device, float x, float y, int wheel);
    // A key pressed (its virtual-key code): taken by a component when it is one it takes and no key
    // has been taken yet this time; otherwise it wakes the screen.
    Answer Key(unsigned vk);
    // Before a frame: the time read again, and a button held long enough doing its long press.
    Answer Tick();
    // The frame rate cap each placement keeps to, by its component's <meta paused>, as the logon screen
    // sets it for the power the machine is on (settings.h ComponentFrameRateNow): at kFpsStill it stops
    // where it was last drawn. The display's rate until set.
    void SetRates(const std::function<int(animelogon::alc::Paused)> &rateFor);

    // Placement `instance` as it is now, premultiplied, cut to what it touches (`where`, in the
    // picture's pixels): drawn again each time it is asked. `same`: exactly what was last given for
    // it. `moving`: it is moving on its own and is worth asking for again a step of `rate` later
    // (SetRates; kFpsDisplay: at the display's rate). False when it is not one of the session's, or
    // nothing could be drawn. `glasses`, if given, gets its glass, in the picture's pixels
    // (SkinView::Glasses), which shows nothing drawn over nothing: the page draws it. `blend`: what the page
    // is to lay it over the wallpaper with (skin::BlendOf).
    bool Frame(const std::wstring &instance, animelogon::Picture *out, RECT *where, bool *same, bool *moving, int *rate,
               std::vector<animelogon::SkinView::Glass> *glasses = nullptr, animelogon::skin::Blend *blend = nullptr);

    UINT width() const { return width_; }
    UINT height() const { return height_; }

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    UINT width_ = 0, height_ = 0;
};

}  // namespace app
