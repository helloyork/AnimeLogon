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

#include "animelogon/skinview.h"

namespace animelogon {

// A picture as 32-bit BGRA rows, `width` * 4 bytes apart.
struct Picture {
    UINT width = 0, height = 0;
    std::vector<uint8_t> bgra;
};

// Decodes an image file, scaled down to fit `maxWidth` when it is wider. Needs COM.
bool LoadPicture(const std::wstring &path, UINT maxWidth, Picture *out);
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
    // The glass of the last picture drawn (SkinView::Glasses), in its pixels: over a transparent
    // background it shows nothing of what will be under it, for the caller to draw there.
    const std::vector<SkinView::Glass> &Glasses() const { return glasses_; }

private:
    bool Ready();
    // Render's work once `set` has given the view what to draw.
    bool Finish(const Picture &background, const std::function<void(SkinView &)> &set, const SYSTEMTIME &now,
                Picture *out, std::vector<SkinView::Bound> *bounds, bool transparent, const data::Snapshot *data,
                const spectrum::Frame *audio);

    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context_;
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

// A skin drawn again and again over nothing, for a preview that moves with the sound: its view
// lives from one frame to the next, so a spectrum's bands rise and fall, and its peaks hang and
// drop, as on the logon screen. Each frame is only the part of the picture the skin can touch.
class LivePreview {
public:
    // Draws `skin` as a display of `width` x `height` shows it, its spectra following `audio`, into
    // `out` (premultiplied), and says where in the picture that part is (`where`). A different
    // `signature` -- another skin, other values, another size -- starts its bands afresh.
    bool Draw(const std::wstring &signature, const skin::Resolved &skin, const ClockStyle &style,
              const RegionalFormat &format, const data::Snapshot &data, UINT width, UINT height,
              const spectrum::Frame &audio, Picture *out, RECT *where);

private:
    bool Ready();

    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> target_;
    Microsoft::WRL::ComPtr<ID2D1Bitmap1> bitmap_;
    UINT width_ = 0, height_ = 0;
    SkinView view_;
    std::wstring signature_;
    bool failed_ = false;
};

}  // namespace animelogon
