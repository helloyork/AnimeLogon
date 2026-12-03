// Pictures of themes for the settings app's page, drawn by the logon screen's own component
// renderer (render/), so that what the page shows is what the logon screen will show. The page
// only lays its marks (selection, anchors) over them.
#pragma once

#include <windows.h>

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "animelogon/data.h"
#include "animelogon/settings.h"
#include "animelogon/skinpreview.h"
#include "animelogon/theme.h"

#include "wall.h"

namespace app {

class Library;

// Where a panel or a text of an instance landed, in the picture's pixels.
struct Bound {
    std::wstring instance, key;  // key as adjustments name it: p1, p1.l1.t1
    D2D1_RECT_F rect{};
    size_t screen = 0;  // which of the picture's screens it is on
    // A panel's points held at a left, centre or right anchor and at a top, middle or bottom
    // one (SkinView::Bound).
    bool holds = false;
    float holdX[3]{}, holdY[3]{};
};

// What the lock-screen preview shows its components besides the clock, as this person's own lock
// screen would: this computer's data (Host::LockData, made with LockSnapshot) and the name of the
// person signed in (Session.user).
struct LockMoment {
    animelogon::data::Snapshot data;
    std::wstring user;
};

// The lock-screen preview's data: the parts of `read` that `known` names (data::Part bits) as this
// computer gave them, and every other part as previews make it up (data::Sample at `now`, UTC
// FILETIME ticks), so that a component reading what this computer did not give -- yet, or at all --
// shows it as it shows anywhere else, rather than nothing. kMachinePart takes the counters and their
// histories, kBootPart when Windows started and whether a restart waits; kMediaPart takes what plays
// and kCoverPart its cover.
animelogon::data::Snapshot LockSnapshot(const animelogon::data::Snapshot &read, unsigned known, uint64_t now);

// What a picture of a theme shows.
enum class Draw {
    Everything,
    WallpaperOnly,
    // The components alone over nothing, premultiplied: a layer over a wallpaper drawn elsewhere.
    ComponentsOnly,
};

class Pictures {
public:
    explicit Pictures(const Library &library) : library_(library) {}

    // The wallpaper alone, filling a display of `width` x `height` as `fit` says, a fill cropped
    // around `focus` (placement.h). With `themeId`, a scene that theme gives values is shown as the
    // logon screen shows it: from the still the lock screen drew with them (wallpaper.h
    // SceneStillPath), once it has, and from still.bmp until then.
    bool Wallpaper(const std::wstring &ref, animelogon::Scaling fit, UINT width, UINT height, animelogon::Picture *out,
                   const std::wstring &themeId = L"", animelogon::Focus focus = {});
    // The theme as a display of that size shows it. With `screens`, the picture is a wall of
    // displays, as spanning shows it: the wallpaper fitted to all of it, the components drawn on
    // each screen that shows them as on a display of that screen's size. `only`, as
    // "<instance>.<panel>" (clock.p1), draws that one panel and no other component. With `lock`,
    // the components show its data and person, format 1 and format 2 alike, as the lock-screen
    // preview shows them; without it, made-up values (a battery part used, a song partway through),
    // so that they can be seen and placed on any machine.
    // `unseen` names panels, as "<instance>.p<n>" (a format 2 one by its place among its markup's
    // panels), that are placed and bounded as the rest but not drawn: those the page draws itself
    // (livespectrum.h), which it can still pick and drag by their bounds.
    bool Theme(const animelogon::theme::Theme &theme, UINT width, UINT height, Draw draw, animelogon::Picture *out,
               std::vector<Bound> *bounds = nullptr, const std::vector<Screen> *screens = nullptr,
               const std::wstring &only = L"", const LockMoment *lock = nullptr,
               const std::wstring &themeId = L"", const std::vector<std::wstring> *unseen = nullptr);

    // One component alone over nothing, premultiplied, placed as it places itself on a display of
    // `width` x `height` with its default values: the component library's picture of it. The battery
    // and what is playing are made up, and a format 2 component shows its Feed samples.
    bool Component(const std::wstring &ref, UINT width, UINT height, animelogon::Picture *out);

    // The themes whose still with their values the lock screen has drawn since a picture of them
    // was drawn from still.bmp in its place: their pictures are worth fetching again. One that does
    // not come within two minutes is no longer looked for.
    std::vector<std::wstring> Drawn();

    // Drops what was read from the stores, after they changed.
    void Forget() { stills_.clear(); }

private:
    // The wallpaper's own picture at no more than 1920 pixels wide: an image wallpaper's
    // pixels, a video's first frame. False for the built-in ones and for one that cannot be read.
    const animelogon::Picture *Still(const std::wstring &id);
    // The still the lock screen drew of scene `ref` with the values theme `themeId` gives it, at no
    // more than 1920 pixels wide; null when the theme gives none, or it is not drawn yet.
    const animelogon::Picture *OwnStill(const std::wstring &themeId, const std::wstring &ref);

    const Library &library_;
    std::map<std::wstring, animelogon::Picture> stills_;  // by wallpaper id, or by path for OwnStill
    // The stills OwnStill found missing, by path: the theme, and since when.
    std::map<std::wstring, std::pair<std::wstring, ULONGLONG>> awaited_;
    animelogon::SkinPreview preview_;
};

// A theme's blur of `percent` (blur.h) on a picture of its wallpaper, `width` x `height` pixels of
// B G R A with no padding, as the logon screen draws it: the whole picture for one display (no
// `screens`). When spanning, each display on its own, its edges held, by the sigma of the main
// display's height (WallSigma) on every one, as the logon screen blurs each display's part of the
// wall; what lies between displays, which no display shows, is blurred as one piece by that sigma.
void BlurWallpaper(uint8_t *bgra, UINT width, UINT height, float percent, const std::vector<Screen> &screens);

// A picture of a wallpaper over a black display of `width` x `height`, placed as `fit` says, a fill
// cropped around `focus` (placement.h), as the pictures of themes here place it: the theme's preview
// (themepreview.h) places each frame so.
bool PlaceWallpaper(const animelogon::Picture &still, animelogon::Scaling fit, UINT width, UINT height,
                    animelogon::Picture *out, animelogon::Focus focus = {});

// The picture as a BMP file: 32-bit, top-down, opaque.
std::vector<uint8_t> Bmp(const animelogon::Picture &picture);
// A picture with premultiplied alpha as a PNG file, which browsers show with its alpha. Empty
// if it cannot be encoded.
std::vector<uint8_t> Png(const animelogon::Picture &premultiplied);

// The smallest rectangle holding every pixel of `premultiplied` (`width` x `height` pixels of B G R A,
// no padding) that is not wholly transparent; an empty one when there is none.
RECT Visible(const uint8_t *premultiplied, UINT width, UINT height);
// The `box` of such a picture as a BMP file that browsers show with its alpha, made at once rather
// than encoded: 32-bit, top-down, a BITMAPV5HEADER with an alpha mask, the colours straight. An
// empty `box` is one transparent pixel.
std::vector<uint8_t> AlphaBmp(const uint8_t *premultiplied, UINT width, UINT height, const RECT &box);

// The signed-in person's regional format, as the logon screen will read it from their profile.
animelogon::RegionalFormat UserFormat();

}  // namespace app
