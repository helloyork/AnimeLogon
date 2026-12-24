// A skin drawn off screen over a still picture, for the settings app's preview and for tools.
#pragma once

#include <windows.h>
#include <d3d11.h>
#include <wrl/client.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "animelogon/previewdevice.h"
#include "animelogon/skinview.h"

namespace animelogon {

// A picture as 32-bit BGRA rows, `width` * 4 bytes apart.
struct Picture {
    UINT width = 0, height = 0;
    std::vector<uint8_t> bgra;
};

// Decodes an image file, scaled down to fit `maxWidth` when it is wider. False for one that is still larger than
// kMostPixels then, and where there is not the memory for it. Needs COM.
constexpr uint64_t kMostPixels = 128ull << 20;
bool LoadPicture(const std::wstring &path, UINT maxWidth, Picture *out);
// The same for a still that a wallpaper is kept with, which is a canonical bitmap (bitmap.h) and nothing else: a project's
// folder may hold any file under that name.
bool LoadStill(const std::wstring &path, UINT maxWidth, Picture *out);
bool SavePicture(const std::wstring &path, const Picture &picture);

class SkinPreview {
public:
    // Draws the skin over `background` as on a display of the background's size. `bounds`, if
    // given, says where each panel and text landed. With `transparent`, the background's alpha
    // is kept, premultiplied in and out: a layer for laying over a picture drawn elsewhere.
    // Otherwise the result is opaque. `data`, if given, is the battery and what is playing.
    // Spectra show `audio` as if it had been playing a while, or without it spectrum::Sample().
    bool Render(const Picture &background, const skin::Resolved &skin, const ClockStyle &style,
                const RegionalFormat &format, const SYSTEMTIME &now, Picture *out,
                std::vector<SkinView::Bound> *bounds = nullptr, bool transparent = false,
                const data::Snapshot *data = nullptr, const spectrum::Frame *audio = nullptr);
    // The same for a format 2 component's placement, evaluated at `now`, as on a lock screen
    // (`locked`) or the start-up screen; `store`, if given, is its store block (componentdata.h).
    bool Render(const Picture &background, const std::shared_ptr<const alc::Instance> &instance, bool locked,
                const ClockStyle &style, const RegionalFormat &format, const SYSTEMTIME &now, Picture *out,
                std::vector<SkinView::Bound> *bounds = nullptr, bool transparent = false,
                const data::Snapshot *data = nullptr, const spectrum::Frame *audio = nullptr,
                const expr::Value *store = nullptr);
    // A picture of one moment shows each animated image at its poster (SkinView::SetPosters), unless
    // given how far into its clock to draw what moves, in seconds (authors' tools).
    void SetMotion(double seconds) { motion_ = seconds, moving_ = true; }
    // The account name a format 2 component reads as Session.user on a lock screen; none unless
    // given (authors' tools).
    void SetUser(const std::wstring &user) { user_ = user; }
    // The variables of a format 2 component's interface script its markup reads, a table by name, as
    // the script would have left them; none (nil) unless given, as in the app's previews, which run no
    // scripts (authors' tools and tests, to draw what a script works out).
    void SetScript(const expr::Value &variables) { script_ = variables; }
    // The pictures a format 2 placement's <picture> settings name, by their "file#..." value, and
    // whether one with none chosen shows the sample (SkinView::SetPictures): none unless given, so that
    // such a setting reads as nil (authors' tools and tests, which decode a picture of their own).
    void SetPictures(std::shared_ptr<const std::map<std::wstring, data::Picture>> pictures, bool samples = false) {
        pictures_ = std::move(pictures), samples_ = samples;
    }
    // The next picture looks the library's font files up again (SkinView::ForgetFonts).
    void ForgetFonts() { view_.ForgetFonts(); }
    // The glass of the last picture drawn (SkinView::Glasses), in its pixels: over a transparent
    // background it shows nothing of what will be under it, for the caller to draw there.
    const std::vector<SkinView::Glass> &Glasses() const { return glasses_; }

private:
    bool Ready();
    // Render's work once `set` has given the view what to draw.
    bool Finish(const Picture &background, const std::function<void(SkinView &)> &set, const SYSTEMTIME &now,
                Picture *out, std::vector<SkinView::Bound> *bounds, bool transparent, const data::Snapshot *data,
                const spectrum::Frame *audio);

    std::shared_ptr<PreviewDevice> shared_;
    SkinView view_;
    bool failed_ = false;
    double motion_ = 0.0, shown_ = 0.0;
    bool moving_ = false;
    std::wstring user_;
    expr::Value script_;
    std::shared_ptr<const std::map<std::wstring, data::Picture>> pictures_;
    bool samples_ = false;
    std::vector<SkinView::Glass> glasses_;
};

// A skin drawn again and again over nothing, for a preview that moves: its view lives from one frame
// to the next, as on the logon screen, so a spectrum's bands rise and fall and its peaks hang and
// drop, a CSS animation turns, words scroll round, and a transition eases from what was shown to what
// is. Each frame is only the part of the picture the skin can touch.
class LivePreview {
public:
    // What it draws until it is given something else, starting afresh (bands at rest, animations from
    // their start): a skin resolved already, format 1's words filled in as it is drawn, with `style`
    // and `format`;
    void Show(const skin::Resolved &skin, const ClockStyle &style, const RegionalFormat &format);
    // or a format 2 placement, evaluated as the logon screen evaluates it: again whenever something it
    // reads changes (the time, the data given to Draw), its animations and transitions going on from
    // one evaluation to the next. On a lock screen (`locked`, with `user` signed in) or the start-up
    // screen. Only the panels of its markup's <panel> numbered `part` are drawn (SkinView::SetPart),
    // or all of them for 0.
    void Show(const skin::PreviewPlacement &placement, int part, bool locked, const std::wstring &user, const ClockStyle &style,
              const RegionalFormat &format);
    // The cap what moves on its own keeps to (settings.h): kFpsDisplay, so many frames a second, or
    // kFpsStill, where it stops where it was last drawn, as on the logon screen. kFpsDisplay unless set.
    void SetRate(int fps);

    // Draws it as a display of `width` x `height` shows it, with `data` (the battery, what is playing)
    // and its spectra following `audio`, into `out` (premultiplied), and says where in the picture
    // that part is (`where`). `same`, if given: nothing in it has changed since the frame it last
    // gave -- nothing it reads or moves, or every pixel as it was -- so `out` and `where` are left as
    // they are. `patch`, if given: when the frame is where the last one given was, and the same size,
    // only the part of it that changed is given -- `out` holds that part, and `patch` says where it
    // lies in the frame, in the frame's pixels -- unless most of it changed; an empty `patch` means
    // `out` is the whole frame. False when nothing can be drawn (or nothing has been shown).
    bool Draw(const data::Snapshot &data, const spectrum::Frame &audio, UINT width, UINT height, Picture *out, RECT *where,
              bool *same = nullptr, RECT *patch = nullptr);
    // The same without a copy: the whole of the frame is Latest, and where it was Where, until the next is drawn.
    bool Step(const data::Snapshot &data, const spectrum::Frame &audio, UINT width, UINT height, bool *same = nullptr, RECT *patch = nullptr);
    const Picture &Latest() const { return last_; }
    const RECT &Where() const { return lastWhere_; }
    // What it draws on can no longer be used (PreviewDevice::Stale): it draws nothing more, and another is to
    // be shown what it showed.
    bool Stale() const { return shared_ && shared_->Stale(); }
    // Whether it was moving on its own when last drawn -- an animation, a transition, words scrolling,
    // a spectrum's bands -- at a rate that lets it move: worth drawing again a step of that rate later.
    bool Moving() const { return moving_; }
    // What the frame last drawn is laid over what is under it with (skin::BlendOf).
    skin::Blend Blend() const { return skin::BlendOf(view_.Drawn()); }
    // The glass of the frame last drawn (SkinView::Glasses), in the picture's pixels: drawn over
    // nothing, it shows nothing of what will be under it, for the caller to draw there.
    const std::vector<SkinView::Glass> &Glasses() const { return glasses_; }

private:
    bool Ready();
    // The time its motion is drawn at: the performance counter, in whole steps of the rate.
    double Clock() const;

    std::shared_ptr<PreviewDevice> shared_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> target_;
    // The target's size again, which each frame's part is read back through: kept, not made per frame.
    Microsoft::WRL::ComPtr<ID3D11Texture2D> staging_;
    Microsoft::WRL::ComPtr<ID2D1Bitmap1> bitmap_;
    UINT width_ = 0, height_ = 0;
    SkinView view_;
    bool shown_ = false, failed_ = false;
    int rate_ = 0;          // kFpsDisplay
    double heldAt_ = 0.0;   // where kFpsStill holds it
    // What the last frame given was drawn from, so the next is drawn only when something changed.
    bool given_ = false, moving_ = false;
    unsigned version_ = 0;
    std::vector<SkinView::Glass> glasses_;
    // The whole of the frame last given, and where it was, which the next is told apart from.
    Picture last_;
    RECT lastWhere_{};
    Picture next_;  // the memory the next is read back into, last_'s of the frame before
};

}  // namespace animelogon
