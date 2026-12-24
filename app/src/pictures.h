// Pictures of themes for the settings app's page, drawn by the logon screen's own component
// renderer (render/), so that what the page shows is what the logon screen will show. The page
// only lays its marks (selection, anchors) over them.
#pragma once

#include <windows.h>

#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "animelogon/data.h"
#include "animelogon/files.h"
#include "animelogon/scenegraph.h"
#include "animelogon/settings.h"
#include "animelogon/skinpreview.h"
#include "animelogon/theme.h"

#include "parts.h"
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
    float em = 0.0f;  // a panel's
    // A turned panel's box as if it were not turned, and how far it is turned clockwise about its
    // middle (SkinView::Bound); `rect` is then all it covers.
    D2D1_RECT_F frame{};
    float rotate = 0.0f;
    // How a tilted panel is seen: its frame and its points are then those of the panel drawn flat.
    std::optional<animelogon::tilt::View> tilt;
    // Where its reflection is (SkinView::Bound), drawn flat as its frame is.
    std::optional<animelogon::SkinView::Bound::Mirrored> mirrored;
    D2D1_RECT_F around{};  // a panel's box with the plate behind it, where its frame is
    // What its instance is laid over what is under it with (skin::BlendOf).
    animelogon::skin::Blend blend = animelogon::skin::Blend::Normal;
};

// A component's glass -- a box with a backdrop-filter, a ready-made backdrop's blurred plate -- in the
// picture's pixels (SkinView::Glass). Over a picture of the components alone (Draw::ComponentsOnly)
// it shows nothing of the wallpaper the page plays under it; the page draws it there itself, with
// the browser's backdrop-filter, `filter` its CSS with lengths in the picture's pixels.
struct Glass {
    std::wstring instance;
    D2D1_RECT_F rect{};
    float rx = 0.0f, ry = 0.0f;  // its corners
    float opacity = 1.0f;
    size_t screen = 0;
    std::wstring filter;
    float rotate = 0.0f;  // degrees clockwise about the middle of `rect` (SkinView::Glass)
    std::optional<animelogon::tilt::View> tilt;  // how a tilted panel is seen
    animelogon::skin::Lens lens;                 // its bevel, in the picture's pixels (SkinView::Glass)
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
    explicit Pictures(const Library &library);
    ~Pictures();
    Pictures(const Pictures &) = delete;
    Pictures &operator=(const Pictures &) = delete;

    // Starts reading the stills of the themes' wallpapers on threads of their own -- the wallpaper of
    // `first` (a theme) before the others -- so that they are in memory by the time the page asks for
    // its pictures; a picture asked for before its still is read waits for it, or reads it itself when
    // no thread has begun it yet. With `cache`, a directory only this person writes to, a video's
    // first frame is kept there and read from there the next time, rather than decoded again: named by
    // the wallpaper and by the size and time of its video, so that a wallpaper written again is read
    // afresh. Kept files of wallpapers no longer installed are deleted. Without `cache`, the stills are
    // kept only in memory, as when this is never called.
    void Preload(const std::wstring &first, const std::wstring &cache);
    // Gets the renderer ready -- its graphics device, the effects it draws shadows with, the fonts of
    // `theme`'s components -- by drawing the theme's components small, so that the first picture the
    // page asks for is not slowed by that.
    void Warm(const animelogon::theme::Theme &theme);

    // The wallpaper alone, filling a display of `width` x `height` as `fit` says, a fill cropped
    // around `focus` (placement.h). With `themeId`, a scene that theme gives values is shown as the
    // logon screen shows it: from the still the lock screen drew with them (wallpaper.h
    // SceneStillPath), once it has, and from still.bmp until then.
    // With `screens` (wall.h Wall), the picture is of a wall of them.
    bool Wallpaper(const std::wstring &ref, animelogon::Scaling fit, UINT width, UINT height, animelogon::Picture *out,
                   const std::wstring &themeId = L"", animelogon::Focus focus = {}, const std::vector<Screen> &screens = {});
    // The theme as a display of that size shows it. With `screens`, the picture is a wall of
    // displays, as spanning shows it: the wallpaper fitted to all of it, the components drawn on
    // each screen that shows them as on a display of that screen's size. `only`, as
    // "<instance>.<panel>" (clock.p1), draws that one panel and no other component. With `lock`,
    // the components show its data and person, format 1 and format 2 alike, as the lock-screen
    // preview shows them; without it, made-up values (a battery part used, a song partway through),
    // so that they can be seen and placed on any machine.
    // `unseen` names panels, as "<instance>.p<n>" (a format 2 one by its place among its markup's
    // panels), that are placed and bounded as the rest but not drawn: those the page draws itself
    // (livepanels.h), which it can still pick and drag by their bounds. `glasses` gets the glass of
    // the components drawn, in the order drawn, wherever it lies -- as it shows over the wallpaper drawn
    // here, or what the page is to draw under a picture of the components alone. A picture a format 2
    // <picture> setting names is read from the library, as the lock screen reads it; one with none
    // chosen shows nothing, unless `samples` -- the theme page's stage, where a component is placed
    // before a picture is chosen for it -- where it shows the sample picture (skin::Skin::samples).
    // The theme's layers (layers.h) cover the components under them as on the logon screen; in a picture
    // of the components alone, what they cover is cut out. But not with `only`, whose one panel is whole.
    // A wallpaper divided at its layers (parts.h) is drawn in its parts with the components between them: a scene's
    // only with `themeId`, from what the lock screen drew for the theme or else what is drawn on a thread here, and
    // until that has come whole, without the components that a layer may have to cover (Drawn); a plugin's, until the
    // lock screen has drawn how far its layers cover it, with all of them over it. In a picture of the components alone nothing is cut
    // out for it: with `level`, only those with so many pieces under them are drawn, counted in `levels`, where the
    // caller divides the wallpaper otherwise than the theme alone does (the stage while components to add under every
    // layer are listed), else in the theme's own division.
    bool Theme(const animelogon::theme::Theme &theme, UINT width, UINT height, Draw draw, animelogon::Picture *out,
               std::vector<Bound> *bounds = nullptr, const std::vector<Screen> *screens = nullptr,
               const std::wstring &only = L"", const LockMoment *lock = nullptr,
               const std::wstring &themeId = L"", const std::vector<std::wstring> *unseen = nullptr,
               std::vector<Glass> *glasses = nullptr, bool samples = false, const size_t *level = nullptr,
               const Division *levels = nullptr);
    // What Theme draws with Draw::WallpaperOnly, for the most part elsewhere: the picture it starts from is found
    // here, and the call returned -- which any thread may make, in the multithreaded apartment -- places it,
    // darkens and blurs it as Theme does. Empty while a scene is given in parts (Show), which Theme draws.
    std::function<bool(animelogon::Picture *)> WallpaperAside(const animelogon::theme::Theme &theme, UINT width, UINT height,
                                                              const std::vector<Screen> &screens, const std::wstring &themeId);
    // What Theme draws with `draw`, `screens`, `themeId` and `unseen` (no bounds, glass, lock or samples), for the most
    // part elsewhere: what it is drawn from is taken here -- what is kept here and the library's state, which only this
    // thread may read -- and the call returned draws it, the same pixels as Theme, on any thread in the multithreaded
    // apartment, each with a graphics device of its own. A wallpaper's still not read yet is waited for there. Whatever
    // calls it is done before this goes.
    std::function<bool(animelogon::Picture *)> ThemeAside(const animelogon::theme::Theme &theme, UINT width, UINT height, Draw draw,
                                                          const std::vector<Screen> &screens, const std::wstring &themeId,
                                                          const std::vector<std::wstring> &unseen);
    // While there are any, `parts` are what Theme draws `themeId`'s wallpaper from: a project's scene, which is drawn
    // elsewhere, divided as DivisionOf says. Without pieces it is the whole of it, for the components to lie on.
    void Show(const std::wstring &themeId, std::shared_ptr<const Parts> parts) {
        if (given_.second && placedParts_.from == given_.second) placedParts_ = {};
        given_ = {themeId, std::move(parts)};
    }
    // The wallpaper of `themeId` in the parts Theme draws it from, divided as `division` says, at the theme's
    // brightness and blur on a display of that size; null when it is not there, or not yet. With `unplaced`, those not
    // placed already are not placed here: null, and `unplaced` is what they are placed from.
    std::shared_ptr<const Parts> PlacedParts(const animelogon::theme::Theme &theme, const std::wstring &themeId, const Division &division,
                                             UINT width, UINT height, const std::vector<Screen> &screens,
                                             std::shared_ptr<const Parts> *unplaced = nullptr);
    // Waits for the scenes being drawn in parts.
    void Wait();

    // One component alone over nothing, premultiplied, placed as it places itself on a display of
    // `width` x `height` with the values it is added with (components.h StartingValues) over its
    // defaults: the component library's picture of it. The battery and what is playing are made up,
    // a format 2 component shows its Feed samples, and a <picture> setting the sample picture.
    bool Component(const std::wstring &ref, UINT width, UINT height, animelogon::Picture *out);
    // The shape of a theme's layer by its library id, at most `height` pixels high, in its own
    // proportions, which are the wallpaper's: white, as opaque as the layer covers, premultiplied. A layer by
    // itself shows as it is.
    bool LayerShape(const std::wstring &shape, UINT height, animelogon::Picture *out);

    // What a page that draws a component itself -- one that moves, is dragged, comes in or takes input, and
    // any component's glass -- covers it with. For each of `theme`'s components that is shown with a layer
    // over it, the lowest such layer (its index in Theme::layers), which covers it with all those over that
    // one. Empty when no layer covers anything.
    std::map<std::wstring, size_t> Covered(const animelogon::theme::Theme &theme);
    // What Cover gives for the theme depends on besides the size: the shapes and how the wallpaper lies.
    static std::wstring CoverKey(const animelogon::theme::Theme &theme);
    // What layer `lowest` and those over it leave to be seen of what is drawn under them, on a picture
    // `width` x `height` of the wall `screens`: white, transparent where they cover all of it,
    // premultiplied. As the mask of a component drawn alone it does what layers::CutOut does with each.
    bool Cover(const animelogon::theme::Theme &theme, size_t lowest, UINT width, UINT height, const std::vector<Screen> &screens,
               animelogon::Picture *out);

    // The themes whose still with their values the lock screen has drawn since a picture of them
    // was drawn from still.bmp in its place: their pictures are worth fetching again. One that does
    // not come within two minutes is no longer looked for. And those whose scene has been drawn in parts since.
    std::vector<std::wstring> Drawn();

    // Drops what was read from the stores, after they changed; once preloading, reads the stills of the
    // themes' wallpapers again, as Preload does.
    void Forget();
    // The library's font files alone, after one was imported: the next picture is drawn with it, also on another thread.
    void ForgetFonts();

private:
    // What reads stills away from the window's thread (pictures.cpp).
    class Loader;
    // What draws scenes in parts, on a thread of its own.
    class Drawer;

    // A picture kept here, shared with whatever draws from it: it never changes.
    using Held = std::shared_ptr<const animelogon::Picture>;
    // A picture to be waited for where it is drawn rather than here (ThemeAside): a still being read.
    using Later = std::function<Held()>;
    // The shapes of a theme's layers to be placed where the picture is drawn (Shapes): each as PlaceShape places it over
    // the picture they were cut out of, `from` or else what `later` gives; null for one that cannot be read.
    struct Unplaced {
        Held from;
        Later later;
        std::vector<std::shared_ptr<const animelogon::files::Shape>> shapes;
    };
    // A layer's shape placed on a picture (Shapes).
    using Placed = std::shared_ptr<const std::vector<uint8_t>>;
    // What Theme draws a picture from, taken from the library and from what is kept here by Gather, which only the
    // window's thread may call, for Compose to draw on any thread.
    struct Sources {
        animelogon::theme::Theme own;  // the theme drawn, where it is drawn elsewhere
        const animelogon::theme::Theme *theme = nullptr;
        UINT width = 0, height = 0;
        Draw draw = Draw::Everything;
        std::vector<Screen> wall;
        std::wstring only;
        Division whole, division;
        // The wallpaper in parts, placed, or as Compose is to place them; else its still (none: the gradient), which
        // may be read where it is drawn, or black.
        std::shared_ptr<const Parts> parts, unplaced;
        Held still;
        Later later;
        bool black = false;
        // The theme's layers, placed, or as Compose is to place them.
        std::vector<Placed> shapes;
        Unplaced cut;
        // The components shown, by their place in the theme, and their skins: null for one not drawn.
        std::vector<size_t> shown;
        std::vector<std::shared_ptr<const animelogon::skin::Skin>> skins;
        animelogon::ClockStyle clock;
    };
    // Takes what Theme draws from. With `aside`, nothing that Compose can wait for or place is waited for or placed
    // here. `samples`: an empty <picture> shows the sample.
    void Gather(const animelogon::theme::Theme &theme, UINT width, UINT height, Draw draw, std::vector<Screen> wall, const std::wstring &only,
                const std::wstring &themeId, bool samples, const size_t *level, const Division *levels, bool aside, Sources *out);
    // What draws pictures elsewhere (ThemeAside): renderers each used by one thread at a time, kept for the next picture.
    struct Renderers;
    // Draws what Gather took with `preview`, as Theme says.
    static bool Compose(const Sources &in, animelogon::SkinPreview &preview, animelogon::Picture *out, std::vector<Bound> *bounds,
                        const LockMoment *lock, const std::vector<std::wstring> *unseen, std::vector<Glass> *glasses);

    // The wallpaper of `theme` divided as `division` says, no more than 1920 pixels wide, or no larger than it was
    // given (Show); null when it is not there, or not yet. A scene that places something by the display is drawn for
    // a picture `shownWidth` x `shownHeight`, fitted as the theme says, as on a display of that shape; and for one no
    // larger than the library's cards, a scene's or a plugin's parts are about as small.
    std::shared_ptr<const Parts> PartsFor(const animelogon::theme::Theme &theme, const std::wstring &themeId, const Division &division,
                                          UINT shownWidth = 0, UINT shownHeight = 0, const std::vector<Screen> &screens = {});
    // Whether scene `ref` places something by the display (scenegraph::PlacesByScreen), found once.
    bool ByScreen(const std::wstring &ref, const animelogon::scenegraph::Document &scene);
    // Scene `ref` as theme `themeId` shows it on a picture `shownWidth` x `shownHeight` when it places something by the
    // display: drawn here at that shape, fitted as said, no larger than a still; null for any other wallpaper, and
    // until it has been drawn (Drawn says when).
    Held ScreenStill(const std::wstring &themeId, const std::wstring &ref, animelogon::Scaling fit, animelogon::Focus focus,
                     UINT shownWidth, UINT shownHeight, const std::vector<Screen> &screens = {});

    // What Wallpaper places of `ref` as theme `themeId` shows it on a display of that size: null for the built-in
    // wallpaper, and for one that cannot be read. With `later`, a still not read yet is not waited for (StillOrLater).
    Held WallpaperStill(const std::wstring &ref, animelogon::Scaling fit, UINT width, UINT height, const std::wstring &themeId,
                        animelogon::Focus focus, const std::vector<Screen> &screens = {}, Later *later = nullptr);
    // The wallpaper's own picture at no more than 1920 pixels wide: an image wallpaper's
    // pixels, a video's first frame. False for the built-in ones and for one that cannot be read.
    Held Still(const std::wstring &id);
    // Still, unless `later` is given and it would wait for the still to be read, or read it: then null, and `later`
    // is what reads it or waits for it on whatever thread calls it, leaving it for Still.
    Held StillOrLater(const std::wstring &id, Later *later);
    // The still the lock screen drew of scene `ref` with the values theme `themeId` gives it, at no
    // more than 1920 pixels wide; null when the theme gives none, or it is not drawn yet.
    Held OwnStill(const std::wstring &themeId, const std::wstring &ref);

    // The wallpapers the themes show, `first`'s before the others, for the loader to read.
    void QueueStills(const std::wstring &first);

    // The shapes of `theme`'s layers on a picture `width` x `height` of the wall `screens`, each as
    // PlaceShape gives it; null for one that cannot be read, and for all of them when no component that is
    // shown lies under any or the wallpaper takes no layers. With `unplaced`, they are not placed here (all null) but
    // left to be placed as it says, when there are any to place.
    std::vector<Placed> Shapes(const animelogon::theme::Theme &theme, UINT width, UINT height, const std::vector<Screen> &screens,
                               const std::wstring &themeId, Unplaced *unplaced = nullptr);

    // A layer's shape by its library id, read once; null when it cannot be.
    std::shared_ptr<const animelogon::files::Shape> ReadLayer(const std::wstring &shape);
    // The picture `theme`'s layers were cut out of, as the wallpaper is drawn from it here; null when it has
    // none, or the wallpaper takes none. `later` as StillOrLater takes it.
    Held CutFrom(const animelogon::theme::Theme &theme, const std::wstring &themeId, Later *later = nullptr);

    const Library &library_;
    std::unique_ptr<Drawer> drawer_;  // once a scene is to be drawn
    std::pair<std::wstring, std::shared_ptr<const Parts>> given_;
    // The wallpapers in parts used last, by everything they come from; those of the library's cards, small; and the one
    // placed last, with what it was placed from, which is held so that nothing else can be taken for it.
    std::vector<std::pair<std::wstring, std::shared_ptr<const Parts>>> parts_, cards_;
    struct {
        std::shared_ptr<const Parts> from;
        std::wstring key;
        std::shared_ptr<const Parts> placed;
    } placedParts_;
    std::map<std::wstring, std::shared_ptr<const animelogon::files::Shape>> shapes_;  // by library id; no pixels for one unreadable
    // The shapes placed last, by everything they were placed by, so that dragging a component on the theme
    // page does not have them placed and blurred again at each step.
    std::map<std::wstring, Placed> placed_;
    std::map<std::wstring, Held> stills_;     // by wallpaper id, or by path for OwnStill
    std::deque<std::wstring> screenStills_;   // ScreenStill's in stills_, the oldest first
    std::map<std::wstring, bool> byScreen_;   // ByScreen, by wallpaper id
    std::unique_ptr<Loader> loader_;  // once Preload has been called
    std::wstring preloadFirst_;       // what Preload was given, for Forget to read again
    // The stills OwnStill found missing, by path: the theme, and since when.
    std::map<std::wstring, std::pair<std::wstring, ULONGLONG>> awaited_;
    animelogon::SkinPreview preview_;
    std::shared_ptr<Renderers> renderers_;  // shared with the pictures being drawn elsewhere
};

// A theme's blur of `percent` (blur.h) on a picture of its wallpaper, `width` x `height` pixels of
// B G R A with no padding, as the logon screen draws it: the whole picture for one display (no
// `screens`). When spanning, each display on its own, its edges held, by the sigma of the main
// display's height (WallSigma) on every one, as the logon screen blurs each display's part of the
// wall; what lies between displays, which no display shows, is blurred as one piece by that sigma.
// With `fourth` the fourth byte is blurred too.
void BlurWallpaper(uint8_t *bgra, UINT width, UINT height, float percent, const std::vector<Screen> &screens, bool fourth = false);
// A picture is blurred on so many threads: a scene's every frame is, while the window waits.
constexpr int kBlurThreads = 8;

// A picture of a wallpaper over a black display of `width` x `height`, placed as `fit` says, a fill
// cropped around `focus` (placement.h), as the pictures of themes here place it: the theme's preview
// (themepreview.h) places each frame so.
bool PlaceWallpaper(const animelogon::Picture &still, animelogon::Scaling fit, UINT width, UINT height,
                    animelogon::Picture *out, animelogon::Focus focus = {});

// A layer's shape (layers.h) where PlaceWallpaper puts a picture of `pictureW` x `pictureH` pixels, blurred
// as BlurWallpaper blurs it: one byte a pixel of the display.
std::vector<uint8_t> PlaceShape(const animelogon::files::Shape &shape, UINT pictureW, UINT pictureH, animelogon::Scaling fit,
                                animelogon::Focus focus, UINT width, UINT height, float blurPercent,
                                const std::vector<Screen> &screens = {});

// A picture the library keeps for a <picture> setting (files.h LoadPicture), premultiplied, made small:
// its longer side at most `maxSide`, never enlarged, each pixel the mean of the pixels it stands for --
// premultiplied, so that the mean is right where it is partly transparent. False for no picture.
bool Thumbnail(const animelogon::data::Picture &picture, UINT maxSide, animelogon::Picture *out);

// The picture as a BMP file: 32-bit, top-down, opaque.
std::vector<uint8_t> Bmp(const animelogon::Picture &picture);
// How large that file is, and the file written into `out`, which has room for it.
size_t BmpBytes(const animelogon::Picture &picture);
void BmpInto(const animelogon::Picture &picture, uint8_t *out);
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
