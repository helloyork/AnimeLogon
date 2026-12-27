// Draws a skin with Direct2D. Each panel's text is laid out when its words change -- once a
// minute for a clock, when the data changes, and every second for a playback position -- into a
// cached bitmap; drawing composites the bitmaps with their shadows, and once a panel has been drawn
// twice without changing, from an image kept of that, its reflection's too. Bars are laid out with
// the text, as inline objects. A spectrum takes its room in the line the same way, but its bands move
// with the sound, so they are drawn again every frame, into a second bitmap beside the text's.
// Elements of a format 2 panel that move only by their transform and opacity are drawn apart from it
// once and moved as the panel is put together each frame, rather than the panel being built again.
#pragma once

#include <windows.h>
#include <d2d1_1.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <array>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "animelogon/alcrender.h"
#include "animelogon/clock.h"
#include "animelogon/skin.h"
#include "animelogon/spectrum.h"
#include "animelogon/tilt.h"

namespace animelogon {

// A panel may hang past the edges of its display -- what lies beyond is simply not on it -- but
// at least this much of it stays on the display in each direction: of its box, or for a format 2
// panel longer than the display, of the display. So it is never lost and can always be grabbed back
// on the settings page (app/web/src/editor/keepon.ts keeps the same rules).
constexpr float kPanelStaysOn = 0.25f;

// How many times as large as its display a format 2 panel may be in each direction: a ring of a
// spectrum far larger than the screen behind a figure, cut off by the screen's edges. A larger one
// is drawn smaller to fit. It is made that large by a theme or a person (skin::Panel::grown): at its
// component's own size it is drawn smaller to fit between its margins, a spectrum within the display's
// width, as it always has been, and so it is at any size across a display taller than wide. One with a
// spectrum that is tilted may be as large at any size.
constexpr float kPanelLargest = 4.0f;

// How far to move a panel whose box runs from `lo` to `hi` along one direction of a display
// `limit` pixels long so that it keeps to that rule, in whole pixels so that its text stays on the
// pixel grid: 0 when it already does. A format 1 panel's box at least as long as the display is
// centred on it. A format 2 panel's (`large`) is placed where its anchor and offsets put it however
// large it is, a quarter of the display covered, unless it is as long as the display -- up to a pixel
// longer, as a spectrum or a band across the whole display is -- which is centred on it.
float PanelShift(float lo, float hi, float limit, bool large = false);

// The shape of display a theme is taken to be made for: a panel never reaches further past the left
// or right edge of a narrower display than it would past that edge of one of this shape and the same
// height (PanelFit).
constexpr float kPanelMadeFor = 16.0f / 9.0f;

// How a panel is brought back onto a display it would otherwise reach past the sides of: drawn
// `scale` times as large, about the point its anchor and offsets put it at, and that point moved
// `shift` pixels to the right (to the left when negative).
struct PanelFitting {
    float scale = 1.0f;
    float shift = 0.0f;
};

// How to bring a panel back onto a display `width` by `height` pixels: nothing when it is on it. A
// panel's size goes by its display's height and its place by fractions of the display's width and
// height, so on a display of another shape it is drawn as large, placed where it was: up or down it
// hangs past an edge just as far as it did, but a narrower display brings its sides in, and a clock
// placed on a landscape display may reach past the sides of a portrait one. `column` (0, 1 or 2 from
// the left), `offset` (percent of the width) and `margin` (percent of the shorter side) are its
// anchor's; `before` and `after` how far it reaches to the left and right of the point of it held at
// the anchor. It is brought back until it reaches past each side no further than it would on a
// display kPanelMadeFor wide -- not at all, unless it was placed hanging past that side on purpose --
// first by moving it in from the side it is anchored to by as much as its margin there is narrower
// than on that display (the margin goes by the shorter side, its size by the height: a hung AM/PM
// that sat in a corner's margin there stays on the display), then by drawing it smaller about its
// point, which stays where it is, so that a clock anchored top-right stays top-right, one centred
// stays centred. A panel whose point lies on or past a side of the display hangs past it on purpose,
// as one dragged out on the settings page is held by the anchor of that side, and is left as it is.
// On a display at least kPanelMadeFor wide nothing changes; within half a pixel a panel is on it.
// `pin`: a panel pinned to its anchor (skin::Panel::pin), whose offset and margin are percent of the
// height, so that it stands as far from its side on every shape of display and has lost no margin.
PanelFitting PanelFit(int column, float offset, float margin, float before, float after, float width, float height, bool pin = false);

// Where a panel's anchor, margin and offsets put the point it is held by on a display `width` by
// `height` pixels; and its margin there, in pixels.
float PanelMargin(const skin::Panel &panel, float width, float height);
D2D1_POINT_2F PanelPoint(const skin::Panel &panel, float width, float height);

// Lays the Han characters of `text`, and the CJK punctuation among them (han::Runs), out in `forms`
// (han::FormsFor the layout's own language), so that DirectWrite picks their font, and the glyphs of a
// font with forms for several languages, by it rather than by the layout's language. Nothing changes
// when `forms` is empty. `text` is what `layout` was made from.
void HanForms(IDWriteTextLayout *layout, std::wstring_view text, const std::wstring &forms);

// The bitmaps of pictures from data that the views made on one Direct2D device share, so that
// placements showing the same pixels -- many photo frames of one photo, say, of the 64 a theme may
// hold -- keep one bitmap between them rather than one each. A bitmap is found by the pixel buffer of
// the picture it shows (data::Picture::bgra, which the views showing one picture share) and kept while
// anything still holds that buffer. It belongs to one device and is used on that device's thread only:
// whoever makes the device gives one of these to each view it makes on it (SkinView::SharePictures),
// and a new one with a new device.
//
// A bitmap has only as many pixels as the picture is drawn with, not all of them: a 2048-pixel photo
// in a frame 300 pixels wide is kept at about 450 (kRoom), and made again larger should a view draw it
// larger later. And a picture given to Keep keeps no pixels at all once its bitmap is made: the views
// are given it without its pixels, and a larger bitmap reads them again. So a photo on the screen costs
// about the bitmap it is drawn from, rather than its pixels twice over at full size (16 MB each, for
// up to 16 photos).
class SharedPictures {
public:
    // How much larger than it is drawn a bitmap is made, so that it is drawn smaller rather than
    // pixel for pixel (where it would blur at a fraction of a pixel off), and so that it is not made
    // again for a slightly larger drawing.
    static constexpr float kRoom = 1.5f;
    // Reads a picture given to Keep again, for a bitmap larger than any made of it: false when it
    // can't be (it may also throw std::bad_alloc).
    using Reread = std::function<bool(data::Picture *out)>;
    // Takes `picture`'s pixels in, for the bitmaps the views make of it: what it returns is `picture`
    // with its size and id but an empty pixel buffer of its own, which is what the views are to be
    // given (its bitmaps are found by that buffer, and made from the pixels this keeps). The pixels
    // are let go once a bitmap is made of them (Settle); `reread` reads them again should a larger one
    // be wanted later.
    data::Picture Keep(data::Picture picture, Reread reread);
    // The bitmap of `picture`, made on `dc`, with at least `scale` of its pixels across and down (1
    // all of them: a frame drawing a photo at a fifth of its size needs a fifth). Its size in pixels
    // is that of the bitmap, which may be smaller than the picture's own (see above). Null when it
    // can't be made: also when there is no memory for it, or for reading the pixels again, where a
    // smaller bitmap already made is given rather than none.
    Microsoft::WRL::ComPtr<ID2D1Bitmap1> Bitmap(ID2D1DeviceContext *dc, const data::Picture &picture, float scale = 1.0f);
    // Lets go of the pixels Keep took in for each picture a bitmap has been made of since, and of the
    // bitmaps whose pictures nothing holds any more: once a frame, after every display has drawn, so
    // that a picture shown on several displays is made for all of them from the pixels in hand.
    void Settle();
    // How many bitmaps it keeps, how many bytes of pixels they have, and how many bytes of pixels Keep
    // took in it still holds (tests, measurements).
    size_t Count() const;
    size_t BitmapBytes() const;
    size_t KeptBytes() const;

private:
    struct Entry {
        std::weak_ptr<const std::vector<uint8_t>> buffer;  // the picture's, which finds it
        int width = 0, height = 0;                          // the picture's own size
        std::shared_ptr<const std::vector<uint8_t>> kept;   // Keep's pixels, until let go
        Reread reread;                                      // Keep's
        Microsoft::WRL::ComPtr<ID2D1Bitmap1> bitmap;
    };
    std::map<const std::vector<uint8_t> *, Entry> entries_;
    void LetGoOfTheUnheld();
};

class SkinView {
public:
    // Makes its own device context on `device`. False leaves nothing to draw.
    bool Init(ID2D1Device *device);
    void Release();

    // Looks the library's font files up again from the next Set on: one that was not there when it was
    // first asked for may have been imported since, or one it holds is to be removed (previews, whose
    // view outlives both).
    void ForgetFonts() { files_.clear(); }

    // `format` is the regional format; the style may put the words in another language.
    void Set(const skin::Resolved &skin, const ClockStyle &style, const RegionalFormat &format);
    // A format 2 component's placement, evaluated again on each Tick that finds something it reads
    // changed (alc::Instance). It is evaluated at once, unless `evaluate` is false: then the first
    // Tick evaluates it, and until then it draws nothing (the logon screen spreads its components'
    // first evaluations over its first frames).
    void Set(std::shared_ptr<const alc::Instance> instance, const ClockStyle &style, const RegionalFormat &format,
             bool evaluate = true);
    // Who is at the screen, for a format 2 component's session.*: somebody signed in has locked
    // it (`locked`, with their name), or nobody is signed in.
    void SetSession(bool locked, const std::wstring &user);
    // A format 2 placement's own state on the screen, for the next Tick: its page
    // (component.page), the buttons and elements with pointer events the pointer is over and the
    // one held down, by key (skin::Button::key; empty for none), which :hover and :active follow;
    // and where the pointer is over each of its panels, which Pointer reads (alc::Moment::pointer).
    // A change of `pointer` evaluates it again only when its markup reads Pointer.
    void SetPointer(int page, const std::vector<std::wstring> &hovered, const std::wstring &pressed,
                    const std::vector<std::pair<float, float>> &pointer = {});
    // The battery, what is playing and the rest, for the next Tick. The component is evaluated again
    // only for a change in a part it reads (PartsRead): a machine reading that moves each second does
    // not make every other component evaluate each second.
    void SetData(const data::Snapshot &snapshot);
    // The component's store block (componentdata.h), for the next Tick: a format 2 component that
    // reads store.* is evaluated again when it is another block than the last given. `pictures` are
    // those its backend made that the block names, by their "picture#..." value (alc::Moment::pictures).
    void SetStore(const expr::Value &store, std::shared_ptr<const std::map<std::wstring, data::Picture>> pictures = nullptr);
    // The pictures a format 2 placement's <picture> settings name, by their "file#..." value
    // (alc::Moment::pictures), as the screen read them from the library (files.h LoadPicture); and
    // whether a <picture> with none chosen shows the sample, which `pictures` then holds under
    // alc::kSamplePicture (alc::Moment::samples). For the next Tick: it is evaluated again.
    void SetPictures(std::shared_ptr<const std::map<std::wstring, data::Picture>> pictures, bool samples = false);
    // The bitmaps of pictures from data come from `shared`, made on the same device as this view,
    // rather than being made for this view alone, each with as many pixels as this view draws it with
    // (format 2's <img>); the pictures given may then be those SharedPictures::Keep gave, without
    // pixels of their own. Before it first draws.
    void SharePictures(std::shared_ptr<SharedPictures> shared) { shared_ = std::move(shared); }
    // The ids of the component's secrets filled in (alc::Moment::secrets), for the next Tick.
    void SetSecrets(const std::vector<std::wstring> &secrets);
    // Whether the component's backend is up (service.ready), and the buttons whose call of it has
    // not been answered yet (their pending:), by key, for the next Tick.
    void SetService(bool ready, const std::vector<std::wstring> &pending);
    // The variables of the placement's frontend script its markup reads (alc::Component::variables),
    // a table, for the next Tick: evaluated again when it is another table than the last given.
    void SetScript(const expr::Value &variables);
    // The parts of a snapshot (data::Part bits) this view's component reads: for a format 2 component
    // evaluated already, those its last evaluation read (alc::Instance::Render's `read`), which are the
    // only ones that could change what it draws until something else evaluates it again; before
    // that, all it can read.
    unsigned PartsRead() const;
    // How many times the format 2 component has been evaluated, since this view was made (tests,
    // measurements).
    unsigned Evaluations() const { return evaluations_; }
    // Whether a Tick each second evaluates the format 2 component again: its last evaluation read the
    // seconds, the uptime, or where playback is while something plays (before its first, whether it
    // can read them). False for format 1.
    bool EverySecond() const;
    // How many times a panel has been laid out and painted, in any slot, since this view was made
    // (tests, measurements).
    unsigned Builds() const { return builds_; }
    // Whether an element of a format 2 panel that moves only by its transform, translate, rotate,
    // scale, transform-origin and opacity -- easing, playing keyframes, coming in or going out -- is
    // drawn apart from the panel and moved as the panel is put together each frame (the default), or
    // the panel is laid out and painted again for each frame of the motion (tests, measurements).
    void SetApart(bool apart);

    // What the output device is playing, for the spectra: once a frame on the logon screen. Each
    // spectrum's bands follow it as quickly as its smoothing allows. Until the first frame they
    // lie at rest.
    void SetAudio(const spectrum::Frame &frame);
    // Every spectrum straight at `frame`'s levels, as previews show them.
    void SettleAudio(const spectrum::Frame &frame);
    // Whether a panel holds a spectrum; whether one is still moving, so must be drawn again.
    bool Listens() const { return !spectra_.empty(); }
    bool Moving() const;
    // Whether a format 2 component is moving on its own -- easing toward new values, playing an
    // <animate>, coming in or going out, scrolling words -- so must be drawn again.
    bool Animating() const;
    // Where its motion's time comes from, in seconds: the performance counter unless set (tests,
    // previews of one moment).
    void SetClock(std::function<double()> clock) { clock_ = std::move(clock); }
    // Shows each animated image still, at its poster: of the frames of the part it plays, the one
    // that covers the most of its box (the first such), so that a preview of one moment shows
    // something of a Lottie animation that starts from nothing. Off: animated images play.
    void SetPosters(bool posters);
    // Has the next evaluation of a format 2 component count as its first, shown as it is without
    // easing or coming in: for a picture of one moment whose time or data were set after the
    // component was (SkinPreview).
    void Restart();
    // Keeps only the panels of a format 2 component that come from its markup's <panel> numbered
    // `part` (skin::Panel::part, from 1) in what each evaluation gives it: those alone are drawn,
    // move and count as moving, as if the markup held no other. 0, as it starts, keeps them all.
    // For a preview that draws one panel of a component apart from the rest of it (the settings
    // app's moving panels, LivePreview). Before Set.
    void SetPart(int part) { part_ = part; }
    // A count that goes up whenever what it draws changes other than by its own motion: a new
    // evaluation that changed it, another skin, other words or data. Its motion is Animating's and
    // Moving's (previews that draw again only on a change, tests).
    unsigned Version() const { return version_; }

    // Reads the time; returns true when the words changed. `utc` is the same moment as UTC
    // FILETIME ticks, for playback positions; 0 reads the clock.
    bool Tick();
    bool Tick(const SYSTEMTIME &now, uint64_t utc = 0);
    // The format 2 component's <sound>s that came into it since this was last asked (skin::Sound),
    // in the order they came; none the first time it was evaluated, and none of format 1's.
    std::vector<skin::Sound> TakeSounds();
    // Where the sound asset `asset` is kept to play (alc::Images::SoundPath); empty for none.
    std::wstring SoundPath(const std::wstring &asset) const;

    // Draws onto `target` as the skin appears on a display of that size. `slot` keeps one
    // cache per display.
    bool Draw(ID2D1Bitmap1 *target, UINT width, UINT height, size_t slot, float opacity = 1.0f);

    // The logon screen brings each panel in as its `enter`, `enter-delay` and `enter-duration`
    // say, counted from the moment the wallpaper is up and after the person's delay for it
    // (skin::Panel::delay), which also holds back the start of its CSS animations and <animate>s:
    // `seconds` is how long ago the wallpaper came up. Negative (the default, and what previews and
    // stills use) draws every panel in place.
    void SetEntrance(float seconds) { entrance_ = seconds; }
    // Whether some panel is still on its way in at the time last set.
    bool Entering() const;

    ID2D1DeviceContext *context() const { return dc_.Get(); }
    // What it draws as of the last Draw or Tick: the skin with its motion applied, elements going
    // out included (tests, tools).
    const skin::Resolved &Drawn() const { return drawn_; }

    // Where each panel and text was last drawn in `slot`, in the target's pixels, named as
    // adjustments name them (p1, p1.l1.t1).
    struct Bound {
        std::wstring key;
        D2D1_RECT_F rect{};  // all it covers, turned or not
        // A format 2 panel turned (skin::Panel::rotate): its box as if it were not turned, which
        // turned `rotate` degrees clockwise about its own middle is the panel as drawn. The panel
        // turns about the point its anchor holds; said this way, its box is moved to where its
        // middle goes. Otherwise `rect`, and 0.
        D2D1_RECT_F frame{};
        float rotate = 0.0f;
        // A format 2 panel tilted (skin::Panel::Tilted): how it is seen. `frame`, `holdX` and `holdY` are
        // then those of the panel drawn flat, and this takes them to where they are on the target.
        std::optional<tilt::View> tilt;
        // Where a panel's reflection is, when it has one: the edge it is mirrored across, from `from` `length`
        // pixels along `along`, its gap past the panel's box; `outward` from there; how far all the panel's box
        // goes out mirrored (`across`); and how it lies (tilt::Lie, its `c` per pixel), folded at an angle or laid
        // by its corners. Of a tilted panel, as its frame, drawn flat.
        struct Mirrored {
            tilt::Point from, along, outward;
            double length = 0.0, across = 0.0;
            tilt::Lie lie;
        };
        std::optional<Mirrored> mirrored;
        // A panel's box with a plate behind it taken in, where `frame` is: what is seen to end at its corners, which
        // lay it on a plane (skin::Panel::plane). `frame` for a panel without one.
        D2D1_RECT_F around{};
        // A panel's point that is held at its anchor: at a left, centre or right anchor (x) and at
        // a top, middle or bottom one (y). Texts that hang and the last line's baseline mean this
        // is not the rectangle's edge or middle. Another column can line the lines up differently,
        // so only the panel's own column is exact; the other two keep that edge, or the middle, of
        // the ink where it is. Texts have none. Of a turned panel, the points of `frame`: turned
        // with it about its middle, the one at its own anchor is where the anchor puts it.
        bool holds = false;
        float holdX[3]{}, holdY[3]{};
        float em = 0.0f;  // a panel's, in the target's pixels: what its plane's and its reflection's lengths are told in
    };
    std::vector<Bound> Bounds(size_t slot) const;
    // Where each button of a format 2 component was last drawn in `slot`, in the target's
    // pixels: what it holds there, as laid out. A button drawn in two panels has two. A slider's
    // is a box around its track at least kGrip em tall, and `from` and `to` are its track's ends,
    // where it is empty and full, turned as it is drawn; a button's are both zero.
    struct Region {
        skin::Button button;
        D2D1_RECT_F rect{};
        D2D1_POINT_2F from{}, to{};
        // In a tilted panel, all of it is as the panel is drawn flat, and this is how it is seen.
        std::optional<tilt::View> tilt;
    };
    static constexpr float kGrip = 0.6f;
    // Where a slider was drawn in its panel's bitmap, once it has been: its track's ends and the
    // corners of the box it is pressed in, turned as it was drawn.
    struct Track {
        D2D1_POINT_2F from{}, to{};
        D2D1_POINT_2F corners[4]{};
        bool drawn = false;
    };
    std::vector<Region> Regions(size_t slot) const;
    // Each panel last drawn in `slot`, in the order drawn (skin::Resolved::panels), as its bound in
    // the target's pixels: all it covers, and its box as if not turned with how far it is turned
    // (Bound::frame, rotate); an empty one for a panel that drew nothing.
    std::vector<Bound> PanelBoxes(size_t slot) const;
    // Everything the panels last drawn in `slot` can touch -- their ink, shadows and backdrops --
    // in the target's pixels. False when nothing was drawn.
    bool Reach(size_t slot, D2D1_RECT_F *area) const;
    // The glass of the panels last drawn in `slot`, in the order drawn: each box with a
    // backdrop-filter, and each ready-made backdrop's blurred plate, where it is at rest in the
    // target's pixels with its corners, how visible its panel was drawn, and what it does to what is
    // under it as CSS, its lengths in the target's pixels ("blur(24.00px) saturate(1.8000)"). Drawn
    // over nothing (a layer for a picture drawn elsewhere), glass shows nothing of what will be under
    // it: the settings app's page draws these over the wallpaper it plays itself, with the browser's
    // own backdrop-filter, beneath the layer.
    struct Glass {
        size_t panel = 0;  // in skin::Resolved::panels
        D2D1_ROUNDED_RECT area{};
        float rotate = 0.0f;  // degrees clockwise about the middle of `area`
        float opacity = 1.0f;
        std::wstring filter;
        skin::Lens lens;  // its bevel, in the target's pixels: the page bends it the same way after `filter`
        std::optional<tilt::View> tilt;  // as Bound's
    };
    std::vector<Glass> Glasses(size_t slot) const;
    // The GPU memory the images kept of its panels at rest take (Built::composed, reflected), in
    // every slot, in bytes (tests, measurements).
    size_t ComposedBytes() const;
    // The GPU memory its panels' elements drawn apart take besides the panels' own bitmaps
    // (Built::Apart's above, Built::assembled), in every slot, in bytes (tests, measurements).
    size_t ApartBytes() const;
    // The GPU memory its panels' own bitmaps take (Built::text, under), in every slot, in bytes
    // (tests, measurements).
    size_t PanelBytes() const;
    // How many panels are left out, in every slot, as Direct2D could not draw them (tests).
    size_t LeftOut() const;

private:
    // A panel laid out for one display. One that is tilted (skin::Panel::Tilted) is laid out and painted flat
    // for a display `dense` times as large, so that what perspective enlarges stays sharp; everything here is
    // in that display's pixels, and `tilt` takes them to the target's, as it is seen.
    struct Built {
        bool tooLarge = false;  // Direct2D could not draw it (Draw)
        bool tilted = false;
        float dense = 1.0f;
        tilt::Projection tilt;
        // How it was tilted when that was worked out: rotateX, rotateY, perspective, or its plane.
        std::array<float, 3> tiltedAs{};
        std::optional<tilt::Plane> planeAs;
        float wanted = 0.0f;  // how dense it was to be drawn (Dense), `dense` being less where that is too large
        D2D1_SIZE_F whole{};  // how large the bitmap of all it paints is, or would be where that is cut
        tilt::View view;  // the same for the panel drawn flat in the target's own pixels (Bound::tilt)
        // Everything it paints, flat, recorded; and that as it is seen, in the target's pixels: an effect
        // that draws it, and once it is at rest an image of it (`composed`).
        Microsoft::WRL::ComPtr<ID2D1CommandList> flat;
        Microsoft::WRL::ComPtr<ID2D1Image> seen;
        std::vector<Bound> bounds;
        Microsoft::WRL::ComPtr<ID2D1Bitmap1> text;
        D2D1_POINT_2F at{};
        float px = 0.0f;  // 1 em
        // A glow fills the ellipse, a plate the rounded rectangle.
        Microsoft::WRL::ComPtr<ID2D1Brush> backdrop;
        bool plate = false;
        D2D1_ELLIPSE backdropArea{};
        D2D1_ROUNDED_RECT plateArea{};
        // A plate the panel's reflection is mirrored beyond: plateArea's, or that of its boxes that is one
        // (skin::Box::mirrors), before `turn`.
        std::optional<D2D1_RECT_F> mirrored;
        // A box panel turned (skin::Panel::rotate): how its backdrop is turned about the middle of the
        // panel's box, in the target's pixels before the panel is moved. Identity otherwise.
        D2D1_MATRIX_3X2_F turn = D2D1::IdentityMatrix();
        // The spectra, where they are in `text`'s pixels, and `live`, a bitmap of its size that
        // they are drawn into each frame.
        struct Spectrum {
            size_t audio = 0;        // in spectra_
            size_t line = 0, text = 0;
            std::vector<skin::Glow> glows;  // its box's (format 2), in the panel's em
            D2D1_RECT_F box{};  // in `text`'s pixels, or under `world` for a box panel's
            // A box panel's: how its box is turned and moved into `text`'s pixels.
            D2D1_MATRIX_3X2_F world = D2D1::IdentityMatrix();
            // Plain colours, or gradients from `start` to `end` (`linear`), mirrored beyond them, or
            // round a ring's centre (`radial`: a ring's line or area, its colours laid along its bands).
            Microsoft::WRL::ComPtr<ID2D1Brush> fill, peak;
            bool linear = false, radial = false;
            D2D1_POINT_2F start{}, end{};
            // A <spectrum> box's own (format 2 with HTML elements): `line` and `text` then name
            // nothing.
            std::optional<skin::Text> own;
        };
        std::vector<Spectrum> spectra;
        // Words wider than their room scrolling round in it, drawn into `live` each frame too.
        struct Ticker {
            D2D1_RECT_F box{};  // the room, in `text`'s pixels
            // Where the room is turned (in a turned panel, or an element turned by CSS): its outline in
            // `text`'s pixels, which the words are cut to in place of `box`.
            Microsoft::WRL::ComPtr<ID2D1Geometry> clip;
            Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
            Microsoft::WRL::ComPtr<ID2D1Brush> brush;
            float width = 0.0f;  // the words'
            float speed = 0.0f;  // pixels a second
            // Format 2 with HTML elements: draws the words `shift` pixels along their line from where
            // they were laid out, painted as they are when still (colour, outline, shadows, decorations,
            // backgrounds of their elements), in place of `brush`; with `keep`, the boxes they were laid
            // out from, which the painting's inline elements are known by.
            std::function<void(float shift)> paint;
            std::shared_ptr<const void> keep;
        };
        std::vector<Ticker> tickers;
        // Animated images, drawn into `live` when their frame changes.
        struct Movie {
            D2D1_RECT_F box{};  // in `text`'s pixels, or under `world` for a box panel's
            std::wstring asset;
            skin::Text text;
            size_t shown = (size_t)-1;  // the frame last drawn
            // A box panel's <img>: how its box is turned and moved into `text`'s pixels.
            D2D1_MATRIX_3X2_F world = D2D1::IdentityMatrix();
        };
        std::vector<Movie> movies;
        Microsoft::WRL::ComPtr<ID2D1Bitmap1> live;
        // The light its spectra give (Spectrum::glows), where any glows: behind all the panel draws, and
        // light casts no shadow.
        Microsoft::WRL::ComPtr<ID2D1Bitmap1> light;
        // What it was built from, so that a panel whose motion changed nothing is not built again.
        skin::Panel source;
        std::vector<std::vector<std::wstring>> words;
        // A box panel's layer under its words (BuildBoxes): drawn at `at` before `text`, without the
        // panel's shadows.
        Microsoft::WRL::ComPtr<ID2D1Bitmap1> under;
        // A blurred plate (glass), in the target's pixels before the panel is moved.
        bool glass = false;
        // Format 2 with HTML elements: each box with a backdrop-filter, where it is in the target's
        // pixels before the panel is moved, cut to its corners, and what it does to what is under it.
        struct Glass {
            D2D1_ROUNDED_RECT area{};  // under `turn`
            // How the box is turned and moved into the target's pixels (before the panel is moved):
            // its transforms and the panel's turn, with the panel's place.
            D2D1_MATRIX_3X2_F turn = D2D1::IdentityMatrix();
            std::vector<css::Filter> filters;
            skin::Lens lens;
        };
        std::vector<Glass> glasses;
        // Where its buttons are (Regions).
        std::vector<Region> regions;
        // Format 2 with HTML elements: the elements that were moving only by their transform and
        // opacity when it was built (SetApart), each painted at rest, at full opacity, into a command
        // list of its own in `text`'s pixels, and replayed as it is turned and faded now each time
        // the panel is put together (Assemble), so that the panel is not built again while they move.
        // `text` then holds what the panel paints before the first of them, and each one's `above`
        // what it paints after it, up to the next.
        struct Apart {
            std::wstring key;  // the element's (skin::Live::key)
            Microsoft::WRL::ComPtr<ID2D1CommandList> image;
            Microsoft::WRL::ComPtr<ID2D1Bitmap1> above;  // null when nothing is painted there
            D2D1_RECT_F rect{};                          // its border box, in the root's pixels
            float em = 0.0f, width = 0.0f, height = 0.0f;  // what its lengths are of: the panel's em, the display
            D2D1_MATRIX_3X2_F parent{};  // from its parent's pixels to `text`'s
            D2D1_MATRIX_3X2_F undo{};    // from `text`'s pixels back to its own at rest
        };
        std::vector<Apart> apart;
        std::set<std::wstring> apartKeys;
        // `text` with each element drawn apart put in as it is now: a bitmap of its size, put
        // together again when one of them has moved or faded since (`assembledAs`: each one's move
        // from rest, six numbers, and its opacity).
        Microsoft::WRL::ComPtr<ID2D1Bitmap1> assembled;
        std::vector<float> assembledAs;
        // An image of what Composite draws of it, kept from one frame to the next while nothing in it
        // changes, so that its shadows' and its reflection's blurs are not worked out again each
        // frame; its bytes are counted against what all such images may take while any copy of it is
        // kept (KeepImage). Freed with the rest when the panel is built again.
        struct Kept {
            Microsoft::WRL::ComPtr<ID2D1Bitmap1> bitmap;
            D2D1_POINT_2F at{};          // its top left, on a whole pixel of the target (KeptArea)
            bool cut = false;            // it was cut off at the target's edges, leaving out some of what it is of
            std::shared_ptr<void> held;  // its bytes counted
        };
        // All it draws but its glass and its reflection -- its backdrop, the layer under its words, the
        // shadows of its words and the words -- at full opacity (Compose). Made the second time it is
        // drawn since it was built, so that a panel built again each frame never makes one -- but the
        // first time for a panel with a reflection, drawn from it too (Draw); none for a panel with
        // moving parts (live), which change each frame.
        Kept composed;
        std::vector<skin::Shadow> composedShadows;  // the panel's shadows it was made with
        std::vector<skin::Glow> composedGlows;      // and its glows
        // Its reflection as Reflect draws it, made from `composed`, as visible as `reflectedShown`.
        Kept reflected;
        skin::Reflection reflectedAs;
        float reflectedShown = -1.0f;
        float lastShown = -1.0f;  // how visible its reflection was last drawn
        unsigned draws = 0;       // times drawn since it was built, up to 2
    };
    struct Slot {
        UINT width = 0, height = 0;
        unsigned version = 0;
        std::vector<Built> panels;
    };
    // A line of text, measured by its glyphs rather than its line box.
    struct Line {
        Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
        float baseline = 0.0f;  // from the layout's top
        float inkLeft = 0.0f, inkRight = 0.0f, inkTop = 0.0f, inkBottom = 0.0f;  // from its top left
        float coreLeft = 0.0f, coreRight = 0.0f;  // without the texts that hang
        struct Run {
            size_t text;  // its index in the line
            DWRITE_TEXT_RANGE range;
        };
        std::vector<Run> runs;
        // Where each spectrum's room was drawn, once the line has been: its top left, in the
        // target's pixels, and how wide it was laid out. A scrolling text's room also has the
        // words, laid out on one line, with their brush and height.
        struct Room {
            size_t text;
            std::shared_ptr<D2D1_POINT_2F> at;
            float width = 0.0f;
            Microsoft::WRL::ComPtr<IDWriteTextLayout> ticker;
            Microsoft::WRL::ComPtr<ID2D1Brush> brush;
            float height = 0.0f, words = 0.0f;
            bool movie = false;  // an animated image's
        };
        std::vector<Room> rooms;
        // Its sliders, by their index in the line, and where each was drawn.
        struct Slid {
            size_t text;
            std::shared_ptr<Track> at;
        };
        std::vector<Slid> tracks;
        // How far what the line draws may reach past its ink: texts and shapes turned, glows and
        // outlines. The panel's bitmap is made that much larger.
        float spill = 0.0f;
        // Its layout box, from its top left (free panels place lines by it): as wide as its
        // words and as tall as the line; a line of shapes and images alone is their ink.
        float boxWidth = 0.0f, boxHeight = 0.0f;
        bool words = false;  // it holds words
        // How far below its baseline the last baseline of words wrapped onto more lines is: the
        // next line is set from there.
        float below = 0.0f;
    };
    // A spectrum in the skin, and its bands as they move.
    struct Audio {
        size_t panel = 0, line = 0, text = 0;
        spectrum::Bands bands;
        const skin::Text *own = nullptr;  // a <spectrum> box's, in skin_ (line kBoxLine)
    };
    // The spectrum an entry of spectra_ is, in skin_.
    const skin::Text &SpectrumOf(const Audio &a) const {
        return a.own ? *a.own : skin_.panels[a.panel].lines[a.line].texts[a.text];
    }

    // Takes `skin` as what is drawn. With `keepBands`, spectra that are where they were keep their
    // bands moving; otherwise every spectrum starts at rest.
    void Apply(const skin::Resolved &skin, bool keepBands);
    // Evaluates the format 2 placement again if something it reads has changed since; true when
    // what is drawn changed.
    bool Evaluate(const SYSTEMTIME &now, uint64_t utc);
    // A format 2 component's image, made once from what its Images give; null when there is none.
    // An animated image's first frame.
    Microsoft::WRL::ComPtr<ID2D1Bitmap1> Image(const std::wstring &asset);
    // An image's frames, one for a still image, with how long each of an animated one's shows,
    // the parts it names, and (for posters) how much of its box each frame covers.
    struct Frameset {
        std::vector<Microsoft::WRL::ComPtr<ID2D1Bitmap1>> frames;
        std::vector<int> delays;  // milliseconds; empty for a still image
        std::vector<alc::Segment> segments;
        std::vector<uint64_t> cover;  // the sum of each frame's alpha, only while showing posters
    };
    const Frameset *Frames(const std::wstring &asset);
    // A format 2 element's image as it is drawn: `scale` is how large, against its own size, a
    // picture from data is drawn (the bitmap from SharedPictures then has as many pixels as that
    // needs, perhaps fewer than its own: draw it to a rectangle of its own size times what it is drawn
    // at, never at its pixel size); an asset's is all of its first frame. Null when there is none.
    ID2D1Bitmap1 *Drawn(const std::wstring &asset, float scale);
    // An image's own size, as layout counts it, without making its bitmap: a picture from data's in
    // pixels, an asset's as its first frame's; zero when there is none.
    D2D1_SIZE_F NaturalSize(const std::wstring &asset);
    // How many frames an image has, without making the bitmap of a picture from data (it has one).
    size_t FrameCount(const std::wstring &asset);
    // The frames an <image>'s segment (skin::ParseSegment) covers, first and last; all of them for
    // none, for a name the image does not have, or for a value that does not read.
    static std::pair<size_t, size_t> SegmentOf(const Frameset &frames, const std::wstring &segment);
    // The frame an animated image in a panel shows `now`: its segment round and round, or once and
    // then its last frame, from when it began (Playback); all of it, round and round on the clock,
    // when it names no segment; its poster while showing posters.
    size_t MovieFrame(const skin::Text &text, const Frameset &frames, double now) const;
    // Laid out in a line as a box rather than as words: a bar, a spectrum, an image or a shape.
    static bool Boxlike(const skin::Text &t) { return t.bar || t.spectrum || t.image || t.shape; }
    bool Build(Built &built, size_t panel, UINT width, UINT height);
    // A free panel: each line where its x and y say.
    bool BuildFree(Built &built, size_t panel, UINT width, UINT height);
    // A panel of format 2 written with HTML elements: its boxes laid out and painted (boxview.cpp).
    bool BuildBoxes(Built &built, size_t panel, UINT width, UINT height);
    // A tilted one, for a display several times as large (Built::dense).
    bool BuildTilted(Built &built, size_t panel, UINT width, UINT height);
    // How dense a tilted panel built as `b` is to be drawn for how it is tilted in `panel`.
    static float Dense(const Built &b, const skin::Panel &panel);
    // How many times as large a tilted panel's bitmap may at most be as `whole` (Built::whole): less than 1 for
    // one larger than a bitmap can be.
    float Thinned(const D2D1_SIZE_F &whole) const;
    // The same, with the elements whose keys `apart` holds drawn apart (Built::Apart); false with
    // `refused` set, and `built` left half made, when one of them cannot be.
    bool BuildBoxes(Built &built, size_t panel, UINT width, UINT height, const std::set<std::wstring> &apart, bool *refused);
    // Its boxes as their motion has them at `now`: CSS transitions and animations, ways in and
    // out, numbers counting (boxview.cpp). `gone` is set when a box has gone all the way out;
    // `moved` gets what moves in each element in motion, by its key (kMovesTurn and the rest).
    void AnimateBoxes(skin::Panel &panel, double now, bool *gone, std::map<std::wstring, unsigned> *moved);
    // What moves in an element: what is applied as its panel is put together -- its transform,
    // translate, rotate, scale or transform-origin (turn; spin for rotate and transform, which can
    // turn it off the pixel grid), its opacity (fade) -- or anything else (other: its layout, its
    // colours, its words, a property it inherits; or it is a panel's top box).
    static constexpr unsigned kMovesTurn = 1, kMovesOther = 2, kMovesFade = 4, kMovesSpin = 8;
    // Whether CSS's `property` is one an element drawn apart can move by: kMovesTurn's or kMovesFade's.
    static bool Composited(const std::wstring &property);
    // Where each element drawn apart from a built panel is drawn now (Built::Apart): its move from
    // where it was painted, in `text`'s pixels, as six numbers, then its opacity, from the box the
    // panel as drawn has for it (boxview.cpp). False when one of them is not there.
    bool Poses(const Built &b, const skin::Panel &panel, std::vector<float> *poses) const;
    // Puts b.assembled together for `poses`, unless it already is; outside a BeginDraw.
    void Assemble(Built &b, const std::vector<float> &poses);
    // The CSS transitions a new evaluation starts: each property a transition names whose value
    // differs from what was drawn (boxview.cpp).
    void StartTransitions(const skin::Resolved &next, double now);
    // Whether a CSS animation or transition in skin_'s boxes still has to go at `now`.
    bool BoxesPlaying(double now) const;
    // Keeps the boxes that went out of `next` since `old` going out where they were (Carry), and
    // drops those that have gone all the way out by `now` (Animate).
    void CarryBoxes(const skin::Panel &old, skin::Panel *next, double now, const std::set<std::wstring> &after) const;
    static void PruneBoxes(skin::Panel &panel, double now);
    // An attribute easing toward `target` (one number, or a colour's four channels), by `id`.
    void EaseTo(const std::wstring &id, const skin::Motion &m, double now, double *target, int channels);
    // How far along its way in or out an element is at `now`, from 0 (out of sight) to 1 (in
    // place), and which way; false when it is neither coming in nor going out. Sets `gone` when it
    // has gone all the way out.
    bool Transit(const skin::Live &l, double now, double *k, skin::Enter *kind, bool *gone);
    // A spectrum in a box panel is spectra_'s entry with this line, and its place among the
    // panel's spectra as `text`.
    static constexpr size_t kBoxLine = (size_t)-1;
    // Adds `box` to where `button` can be pressed; then puts each button found in `built`.
    static void Press(std::map<int, D2D1_RECT_F> *pressable, int button, const D2D1_RECT_F &box);
    void Pressable(Built &built, const std::map<int, D2D1_RECT_F> &pressable) const;
    // Puts each slider of `lines`, as it was drawn, in `built` as a region of its own.
    void Slide(Built &built, const skin::Panel &panel, const std::vector<Line> &lines) const;
    // The bitmap a panel's lines are drawn into, `size` pixels; the spectra and scrolling words of
    // its lines (drawn at `origins`) found and a bitmap made for them.
    bool Rooms(Built &built, size_t panel, std::vector<Line> &lines, D2D1_SIZE_U size, float px);
    // Its plate or glow behind the box `left..right`, `top..bottom` (the target's pixels).
    void Backdrop(Built &built, const skin::Panel &panel, float left, float top, float right, float bottom, float px);
    // Draws a line's layout at `at` in the bitmap being drawn, turned and faded as the line is.
    void DrawLine(const Line &line, const skin::Line &source, D2D1_POINT_2F at, float px, ID2D1Brush *brush);
    // The seconds of its motion's clock.
    double Now() const;
    // drawn_: skin_ as its motion has it at `now`; what has gone out is dropped.
    void Animate(double now);
    // Moves the start of the CSS animations and <animate>s of each panel still waiting out the
    // person's delay (skin::Panel::delay) on the logon screen to the end of that wait.
    void Hold(double now);
    // Keeps going out what went out of `next` since skin_, and notes what came in.
    void Carry(skin::Resolved *next, double now);
    // The words each text of `skin` shows at `now`, for a bar its fraction (Tick).
    std::vector<std::vector<std::vector<std::wstring>>> WordsOf(const skin::Resolved &skin, const SYSTEMTIME &now, uint64_t utc);
    // words_ again, if the minute, the data or (`force`) anything else has changed.
    bool Refresh(const SYSTEMTIME &now, uint64_t utc, bool force);
    // Whether a slot's built panel must be built again for what is drawn now.
    bool Stale(const Built &built, size_t panel) const;
    // Draws one built panel onto the target being drawn, as far in and as faded as it is.
    void Composite(ID2D1Bitmap1 *target, Built &b, size_t panel, float opacity);
    // A pane of glass: where it is at rest in the target's pixels, with its corners, and what it makes
    // of what is under it, an image in the pixels of the region copied from under it.
    struct Pane {
        D2D1_ROUNDED_RECT area{};
        Microsoft::WRL::ComPtr<ID2D1Image> made;
        D2D1_MATRIX_3X2_F turn = D2D1::IdentityMatrix();  // how `area` is turned into the target's pixels
        const tilt::Projection *tilt = nullptr;  // and then seen, in a tilted panel (Built::tilt)
    };
    // Puts glass into `target`: within each pane's corners, once moved by `move`, what was under it
    // (`behind`, copied from `region`) gives way to what the pane makes of it, as much as `shown`. The
    // region is worked out whole and copied back, rather than the glass laid over what was there, so
    // that where the target has no wallpaper under it (a layer for a picture drawn elsewhere) what was
    // under the glass does not show through its blurred self. Called between BeginDraw and EndDraw on
    // `target`, with no layer pushed; the transform is left as the identity.
    void Glaze(ID2D1Bitmap1 *target, ID2D1Image *behind, const D2D1_RECT_U &region, const std::vector<Pane> &panes,
               const D2D1_MATRIX_3X2_F &move, float shown);
    // Everything a built panel draws but its glass, in the target's pixels before it is moved: its
    // backdrop, the layer under its words, the shadows of its words and of its moving parts, and
    // both, onto whatever is being drawn, through the transform set.
    void PaintPanel(const Built &b, const skin::Panel &panel);
    // Makes b.composed for a target `target` pixels large, unless it has one made with the panel's
    // shadows as they are; `first` when the panel is drawn from it from the first time, not afresh.
    // Outside a BeginDraw.
    void Compose(Built &b, const skin::Panel &panel, D2D1_SIZE_U target, bool first);
    // Makes `kept` an image of what `paint` draws, in the target's pixels, over `area` of a target
    // `target` pixels large, from a point on the grid (KeptArea) -- with `atEdges` only of the part of
    // it on the target; false, `kept` left empty, when there is none, the images kept may not take that
    // much more (kKeptBytes) or it cannot be made. Outside a BeginDraw.
    bool KeepImage(Built::Kept *kept, const D2D1_RECT_F &area, D2D1_SIZE_U target, bool atEdges, const std::function<void()> &paint);
    // Whether `kept`, moved by `move`, comes out on a target `target` pixels large as what it is of
    // drawn afresh there would: put down where it was made, or moved by whole steps of the grid
    // (KeptArea) with nothing of it cut off and all of it on the target.
    static bool Lands(const Built::Kept &kept, const D2D1_MATRIX_3X2_F &move, D2D1_SIZE_U target);
    // How something is put onto the target: `draw` draws it, the transform given following its own.
    using Over = std::function<void(const std::function<void(const D2D1_MATRIX_3X2_F &base)> &draw)>;
    // Draws the panel's reflection (skin::Reflection) onto `target` through `lay`: what `paint` draws, mirrored,
    // faded, folded and blurred, moved by `move` and as visible as `shown`. With `keep`, from
    // b.reflected, made first if it is not made for the reflection as it is. `through` is how what is drawn is
    // to be seen afterwards: one laid by its corners and not blurred is drawn as seen so at once (`done`), which
    // takes one picture less and is sharper.
    struct SeenAs {
        tilt::Projection seen;
        bool done = false;
    };
    void Reflect(ID2D1Bitmap1 *target, Built &b, const skin::Panel &panel, const D2D1_MATRIX_3X2_F &move, float shown, bool keep,
                 const std::function<void()> &paint, const Over &lay, SeenAs *through = nullptr);
    // `bound` of a built panel in the target's pixels, seen as the panel is (Bound::tilt).
    static Bound BoundIn(const Built &b, Bound bound);
    // Reflect for a tilted panel: its reflection drawn flat, then seen as the panel is.
    void ReflectTilted(ID2D1Bitmap1 *target, Built &b, const skin::Panel &panel, const D2D1_MATRIX_3X2_F &move, float shown, const Over &lay);
    // Works out b.tilt for a target `width` by `height` pixels large, from the panel as it is tilted now.
    void Tilt(Built &b, const skin::Panel &panel, float width, float height) const;
    // Makes b.flat and b.seen of a tilted panel, and once it is at rest b.composed. Outside a BeginDraw.
    void See(Built &b, const skin::Panel &panel, D2D1_SIZE_U target);
    // `flat` as it is seen through `p`, drawn by an effect; null when it cannot be.
    Microsoft::WRL::ComPtr<ID2D1Image> Seen(ID2D1Image *flat, const tilt::Projection &p) const;
    // What a built panel can touch: its text, its shadows and its backdrop.
    D2D1_RECT_F AreaOf(const Built &built, const skin::Panel &panel) const;
    // Lays out a line at `px` to the em. Its spectra are laid out at `spectra` times their own
    // length: less than 1 where the line would otherwise be wider than its display.
    bool Lay(Line &line, const skin::Panel &panel, const skin::Line &source, const std::vector<std::wstring> &words,
             float px, float spectra = 1.0f);
    // The font a text names: a family installed for all users, or by its id a font file the library
    // keeps (files.h), each with the collection it is in; for anything else the default font.
public:
    struct Font {
        std::wstring family;
        Microsoft::WRL::ComPtr<IDWriteFontCollection> collection;
    };

private:
    Font FontOf(const std::wstring &wanted) const;
    // The library's font file `id` as a collection of its own and the first family in it; no family
    // when it cannot be loaded.
    Font FileFont(const std::wstring &id) const;
    // `words` laid out alone as `text` says, on one line, for measuring or for drawing apart from
    // its line.
    Microsoft::WRL::ComPtr<IDWriteTextLayout> Alone(const skin::Text &text, const std::wstring &words, float px) const;
    // `words`, cut short with an ellipsis where they are wider than the text's `max`.
    std::wstring Fit(const skin::Text &text, const std::wstring &words, float px) const;
    void Figures(IDWriteTextLayout *layout, const skin::Text &text, DWRITE_TEXT_RANGE range) const;
    // What a spectrum asks of each frame: its own bands, or for one with the bass in the middle,
    // each band shown twice.
    static spectrum::Shape ShapeOf(const skin::Text &text);
    bool Brushes(Built::Spectrum &place, const skin::Text &text);
    void DrawSpectrum(const Built::Spectrum &place, const skin::Text &text, float px);
    // A spectrum's line, its gradient across its own width, moved `phase` along (below).
    bool DrawAcross(ID2D1Geometry *line, ID2D1Geometry *side, bool footSide, float width, const std::vector<skin::Stop> &stops, float phase,
                    float alpha);

    skin::Resolved skin_;
    // skin_ as its motion draws it at the moment: what panels are built from and drawn by. The same
    // as skin_ for a component that has no motion (animated_ false).
    skin::Resolved drawn_;
    bool animated_ = false;
    // What moves at the moment in each of drawn_'s panels, by element key (AnimateBoxes's `moved`);
    // empty for a panel in which nothing moves.
    std::vector<std::map<std::wstring, unsigned>> motion_;
    // The elements a panel, by its place in drawn_, could not have drawn apart since it was last
    // evaluated (BuildBoxes).
    std::map<size_t, std::set<std::wstring>> refused_;
    bool apart_ = true;  // SetApart
    unsigned builds_ = 0;
    // An attribute easing toward its newest value, by element key and attribute.
    struct Eased {
        bool started = false, settled = true;
        double value[4]{}, velocity[4]{}, from[4]{}, to[4]{};
        double start = 0.0, last = 0.0;
    };
    std::map<std::wstring, Eased> eased_;
    std::map<std::wstring, double> born_;     // when each element with <animate>s was first drawn
    std::map<std::wstring, double> arrived_;  // when each element coming in began to
    // A box's CSS transition running, by its key and property: between which styles, from when.
    struct Running {
        css::Style from, to;
        double start = 0.0;
        float duration = 0.0f, delay = 0.0f;
        css::Timing timing;
    };
    std::map<std::wstring, Running> transitions_;
    static constexpr size_t kMaxTransitions = 512;
    // A box's CSS animation, by its key and the animation's name: when it began, and while it is
    // paused, when it was paused.
    struct Played {
        double start = 0.0, paused = -1.0;
    };
    std::map<std::wstring, Played> played_;
    std::function<double()> clock_;
    std::shared_ptr<const alc::Instance> instance_;  // format 2: what skin_ is evaluated from
    std::map<std::wstring, Frameset> images_;  // by asset, as Frames made them
    std::shared_ptr<SharedPictures> shared_;    // where pictures from data are made, if given
    bool posters_ = false;
    // Where each animated image with a segment is in it, by the element's key (skin::Live::key):
    // the segment it plays and when that began, on the clock. Dropped when the element leaves.
    struct Playback {
        std::wstring segment;
        bool loop = true;
        double since = 0.0;
    };
    std::map<std::wstring, Playback> playing_;
    // The pictures from data skin_ shows (alc::IsDataPicture), by value, which Frames makes bitmaps of.
    std::map<std::wstring, data::Picture> pictures_;
    bool locked_ = false;
    std::wstring user_;
    // SetPointer's; a change counts as a change of session (sessionVersion_), so the next Tick
    // evaluates the placement again.
    int page_ = 1;
    std::vector<std::wstring> hovered_;
    std::wstring pressed_;
    std::vector<std::pair<float, float>> pointer_;
    unsigned sessionVersion_ = 0;
    expr::Value store_;
    std::shared_ptr<const std::map<std::wstring, data::Picture>> storePictures_;
    // SetPictures's, and those and storePictures_ together as an evaluation reads them (Pictures).
    std::shared_ptr<const std::map<std::wstring, data::Picture>> chosenPictures_, allPictures_;
    bool samples_ = false;
    const std::map<std::wstring, data::Picture> *Pictures();
    std::vector<std::wstring> secrets_;
    unsigned storeVersion_ = 0, storeEvaluated_ = 0;
    bool ready_ = false;
    std::vector<std::wstring> pending_;
    expr::Value script_;  // SetScript's
    // When the placement was last evaluated, with which data and session; `evaluated` false until
    // it has been.
    bool evaluated_ = false;
    SYSTEMTIME evaluatedAt_{};
    // What that evaluation read of the clock and the data, which says what evaluates it again:
    // the second while it read the seconds, a part of the data while it read that part.
    alc::Reads read_;
    unsigned evaluations_ = 0;
    // The <sound>s in the last evaluation, by key, and those that came in since TakeSounds.
    std::set<std::wstring> soundKeys_;
    std::vector<skin::Sound> cameIn_;
    unsigned dataEvaluated_ = 0, sessionEvaluated_ = 0;
    ClockStyle style_;
    RegionalFormat format_;  // in the style's language
    // The language Han characters are laid out in where format_'s does not write them (han::FormsFor);
    // empty where it does.
    std::wstring han_;
    // Panel, line, text: the words, or for a bar its fraction; empty where nothing is drawn.
    std::vector<std::vector<std::vector<std::wstring>>> words_;
    unsigned version_ = 0;
    int part_ = 0;  // SetPart
    float entrance_ = -1.0f;
    SYSTEMTIME shown_{};
    uint64_t utcShown_ = 0;
    data::Snapshot data_;
    unsigned dataVersion_ = 0, dataShown_ = 0;
    bool everySecond_ = false;  // a text or bar follows a playback position
    std::vector<Audio> spectra_;

    Microsoft::WRL::ComPtr<ID2D1DeviceContext> dc_;
    Microsoft::WRL::ComPtr<ID2D1Factory> factory_;
    Microsoft::WRL::ComPtr<ID2D1StrokeStyle> round_;  // round caps and joins, for lines
    Microsoft::WRL::ComPtr<IDWriteFactory> write_;
    Microsoft::WRL::ComPtr<IDWriteFontCollection> system_;  // the fonts installed for all users
    mutable std::map<std::wstring, Font> files_;             // the library's font files, by id, once asked for
    std::vector<Microsoft::WRL::ComPtr<ID2D1Effect>> shadows_;
    std::vector<Slot> slots_;
};

}  // namespace animelogon
