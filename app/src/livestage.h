// The open project's scene on the window's stage: one renderer (scenelive.h) that draws it while it is
// edited, where its layers are in the frame shown, and what lies under a point of it.
//
// What cannot be drawn leaves the last picture there was, and Problem says why. A renderer that ends, or
// whose graphics card is reset, is started again, a little later each time that does not help.
#pragma once

#include <windows.h>

#include <deque>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "animelogon/pluginpreview.h"
#include "animelogon/scenelive.h"
#include "animelogon/scenestage.h"

#include "json.h"

namespace app {

class LiveStage {
public:
    // The scene to show from now on, and where its pixels are: until Stop, from this thread. Once there is
    // a renderer an edit goes to it at once; before that, with the first Frame.
    void Show(const animelogon::scenedraft::StateRef &scene, const animelogon::scenedraft::Source &pixels);
    // While a stroke lasts: `pixels` is the mask `asset` of the scene shown as it is now, painted on within
    // `area` since the last time. They stay the caller's to paint on until Show brings the scene with what
    // the stroke became, or TakeBack takes the stroke back.
    void Paint(const std::wstring &asset, const animelogon::scenedraft::PixelsRef &pixels, const RECT &area);
    void TakeBack();

    // The newest frame of the scene at `width` x `height`, drawn as `inputs` say; null until the first. It
    // waits for nothing: `fresh` says whether it is another than last time, and its `current` whether it
    // shows the newest change at the moment and framing of `inputs`. It is this stage's own until the next call.
    const animelogon::plugin::Layers *Frame(int width, int height, const animelogon::scene::Inputs &inputs, bool running,
                                            animelogon::RenderQuality quality, bool *fresh);
    // The frame given last, if there has been one since Stop.
    const animelogon::plugin::Layers *Last() const { return any_ ? &last_ : nullptr; }
    // Where every layer is in the frame given last, as an object by its id: `now`, its corners as drawn, and
    // `rest`, without motions (its own top left, top right, bottom right and bottom left, x and y of each);
    // `pivot`, the point it turns about, at rest; and `hidden` when it is not drawn. In fractions of the
    // frame; null for what has no size. The layer named to Joints also has `joints` (rigedit::JointsOf).
    std::wstring Places() const;
    void Joints(const std::wstring &layer) { joints_ = layer; }
    // The layers that can be seen at a point of that frame, in fractions of it, the topmost first
    // (scenegraph::Under).
    std::vector<std::wstring> Under(double x, double y) const;

    // Why the scene is not drawn as it is now, in the renderer's words and empty when it is; `own` when
    // the scene itself is the reason, and not the renderer.
    std::wstring Problem(bool *own) const;
    bool Running() const { return live_ != nullptr; }
    DWORD ProcessId() const { return live_ ? live_->ProcessId() : 0; }
    // Lets go of the renderer, while nobody asks for frames: the next Frame starts another, without waiting
    // for its process to be made (scene::Live::Open `aside`).
    void Rest();
    // Lets go of everything, the scene and where its pixels are too.
    void Stop();

private:
    // A document from the change that brought it on.
    struct Shown {
        LONG revision = 0;
        std::shared_ptr<const animelogon::scenegraph::Document> document;
        std::map<std::wstring, std::wstring> pixels;
    };
    // What a picture or a mask covers, in squares of `cell` pixels at most 2048 across.
    struct Cover {
        int width = 0, height = 0, cell = 1, across = 0;
        std::vector<uint8_t> values;  // empty when it covers everything
    };
    static Cover CoverOf(const animelogon::scenedraft::Pixels &pixels);
    animelogon::scenedraft::Source Reading();
    const Cover *CoverFor(const std::wstring &name) const;
    std::shared_ptr<const animelogon::rig::Rig> RigFor(const std::wstring &name) const;
    animelogon::scenegraph::OwnSize SizesOf(const Shown &shown) const;
    void Began();
    bool Open(int width, int height, animelogon::RenderQuality quality);
    void Lost(const std::wstring &why);

    std::unique_ptr<animelogon::scene::Live> live_;
    int width_ = 0, height_ = 0;
    animelogon::RenderQuality quality_ = animelogon::RenderQuality::Auto;
    animelogon::scenedraft::StateRef scene_;  // what is to be shown
    animelogon::scenedraft::Source pixels_;
    animelogon::scenedraft::StateRef given_;  // what the renderer was given, or refused
    struct {
        std::wstring asset;
        animelogon::scenedraft::PixelsRef pixels;
    } painted_;
    std::deque<Shown> shown_;
    mutable std::map<std::wstring, Cover> covers_;  // by the pixels' name
    mutable std::map<std::wstring, std::shared_ptr<const animelogon::rig::Rig>> rigs_;  // by the file's name
    animelogon::plugin::Layers last_;
    Shown lastShown_;
    animelogon::scene::Inputs lastInputs_;
    std::wstring joints_;
    bool any_ = false;
    std::wstring problem_;
    bool own_ = false;
    int failures_ = 0;
    ULONGLONG retry_ = 0;
    ULONGLONG opened_ = 0;  // when the renderer still being made was asked for
};

}  // namespace app
