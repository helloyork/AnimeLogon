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
#include <mutex>
#include <optional>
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
    // a renderer an edit goes to it at once; before that, once it is there. A renderer is made on a thread
    // of its own (Frame), which asks `pixels` for the scene's pictures there: it has to be safe to call on
    // another thread, as a project's folder is (projectfolder.h Folder::Get).
    // A scene that is `tooMuch`, taking more video memory than one may (scenedraft::kMaxVideoBytes), is not drawn, and
    // its pictures are not read.
    void Show(const animelogon::scenedraft::StateRef &scene, const animelogon::scenedraft::Source &pixels, bool tooMuch = false);
    // While a stroke lasts: `pixels` is the mask `asset` of the scene shown as it is now, painted on within
    // `area` since the last time. They stay the caller's to paint on until Show brings the scene with what
    // the stroke became, or TakeBack takes the stroke back.
    void Paint(const std::wstring &asset, const animelogon::scenedraft::PixelsRef &pixels, const RECT &area);
    void TakeBack();

    // The newest frame of the scene at `width` x `height`, drawn as `inputs` say; null until the first. It
    // waits for nothing: `fresh` says whether it is another than last time, and its `current` whether it
    // shows the newest change at the moment and framing of `inputs`. Its pixels are not touched again while the
    // caller holds it, so that another thread may read them.
    // While a renderer is made, which the first call, one at another size or one after Rest starts, it is
    // the last frame there was.
    std::shared_ptr<const animelogon::plugin::Layers> Frame(int width, int height, const animelogon::scene::Inputs &inputs, bool running,
                                                            animelogon::RenderQuality quality, bool *fresh);
    // Inputs of the scene held at values of the page's choosing, by their data names, in place of what Frame is given: the
    // time of day, waking, a measure of the sound. Until the next call; none holds none.
    void Hold(std::map<std::wstring, double> held);
    // The frame given last, if there has been one since Stop.
    std::shared_ptr<const animelogon::plugin::Layers> Last() const { return any_ ? last_ : nullptr; }
    // The layers the pieces of that frame begin with (scene::Inputs::pieces), from the bottom.
    const std::vector<std::wstring> &LastPieces() const { return lastInputs_.pieces; }
    // The moment of the scene the frame given last was drawn at, in seconds: the time of the inputs it was
    // drawn with, which may be those of a call or two before.
    double DrawnAt() const { return lastInputs_.data.time; }
    // What an input was in it, by its data name or a number setting's "$id", a measure of the sound as it is followed at
    // `smoothing`; none where nothing is known of it.
    std::optional<double> InputDrawn(const std::wstring &name, double smoothing) const;
    // What the renderer costs while it runs: the graphics card's time for its newest frame, in milliseconds,
    // and the graphics card's memory it takes, in bytes. Both 0 while there is none.
    float Milliseconds() const { return live_ ? live_->Milliseconds() : 0; }
    uint64_t VideoMemory() const { return live_ ? live_->VideoMemory() : 0; }
    // Where every layer is in the frame given last, as an object by its id: `now`, its corners as drawn, and
    // `rest`, without motions (its own top left, top right, bottom right and bottom left, x and y of each);
    // `pivot`, the point it turns about, at rest; and `hidden` when it is not drawn. An attached layer is without its
    // own motions at `rest`, where what it is attached to is in that frame. In fractions of the
    // frame; null for what has no size. The layer named to Joints also has `joints` and
    // `frames` (rigedit::JointsOf, FramesOf).
    std::wstring Places() const;
    // What of a layer's picture reaches the sides of its box (scenegraph::Reaches), of a scene whose assets have the pixels
    // `named`, read from `pixels`: kept by their names.
    std::shared_ptr<const animelogon::rig::Edges> EdgesOf(const animelogon::scenegraph::Placed &layer, const std::map<std::wstring, std::wstring> &named,
                                                          const animelogon::scenedraft::Source &pixels) const;
    // Where a point of that frame, in fractions of it, would be without motions, for what goes with a layer that is
    // attached or is in a group that is; every other is dragged by the steps the pointer takes (scenedrag::Canvas::still).
    animelogon::scenegraph::Affine Still(const std::wstring &layer) const;
    void Joints(const std::wstring &layer) { joints_ = layer; }
    // The layers that can be seen at a point of that frame, in fractions of it, the topmost first
    // (scenegraph::Under).
    std::vector<std::wstring> Under(double x, double y) const;

    // Why the scene is not drawn as it is now, in the renderer's words and empty when it is; `own` when
    // the scene itself is the reason, and not the renderer.
    std::wstring Problem(bool *own) const;
    // The scene shown was said to be too much (Show).
    bool TooMuch() const { return tooMuch_; }
    // There is a renderer, or one is being made.
    bool Running() const { return live_ != nullptr || opening_ != nullptr; }
    DWORD ProcessId() const { return live_ ? live_->ProcessId() : 0; }
    // Lets go of the renderer, while nobody asks for frames: the next Frame starts making another.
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
    // Places what is attached in the document shown last.
    const animelogon::scenegraph::Attachments &Attached() const;
    void Began(const animelogon::scenedraft::State &state);
    // Starts making a renderer on a thread of its own: false while one may not be tried yet (Lost).
    bool Open(int width, int height, animelogon::RenderQuality quality);
    // Takes the renderer made, once it is there: false until then, and when it could not be made.
    bool Adopt();
    // Lets go of the renderer being made, which goes on its thread.
    void Abandon();
    void Lost(const std::wstring &why);
    // Its pictures could not be read just now, or there was not the memory to: tried again after a while, each time a
    // longer one, with the renderer there is if there is one.
    void Unread(const std::wstring &why);
    // The scene itself cannot be drawn: nothing is tried again until there is another, or the stage was let rest.
    void Refused(const std::wstring &why);
    // Gives the renderer the scene as it is, and says what came of it.
    void Give();

    // Where the pixels are, for the threads that make renderers, until Stop: a picture being read there
    // when Stop comes is read to the end first, and none is read after, as the pixels may go then.
    struct Gate {
        std::mutex mutex;
        bool closed = false;
    };
    // A renderer being made, shared with the thread that makes it.
    struct Opening {
        std::mutex mutex;
        animelogon::scenedraft::StateRef state;  // what it is made with
        bool done = false;                       // `live` and `why` are there to be taken
        bool abandoned = false;                  // nobody takes it
        std::unique_ptr<animelogon::scene::Live> live;  // null when it could not be made
        std::wstring why;
        enum { Lost, Unread, Refused } end = Lost;  // why there is none
    };

    std::unique_ptr<animelogon::scene::Live> live_;
    std::shared_ptr<Opening> opening_;
    std::shared_ptr<Gate> gate_ = std::make_shared<Gate>();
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
    mutable std::map<std::pair<std::wstring, std::wstring>, std::shared_ptr<const animelogon::rig::Edges>> edges_;  // by the picture's and the mask's
    mutable animelogon::scenegraph::Attachments attachments_;
    std::shared_ptr<animelogon::plugin::Layers> last_ = std::make_shared<animelogon::plugin::Layers>();
    Shown lastShown_;
    animelogon::scene::Inputs lastInputs_;
    // And those no longer held, with what they were held at last, which no frame given may go on showing.
    std::map<std::wstring, double> held_, loose_;
    std::wstring joints_;
    bool any_ = false;
    std::wstring problem_;
    bool own_ = false;
    bool tooMuch_ = false;
    int failures_ = 0;
    ULONGLONG retry_ = 0;
    ULONGLONG again_ = 0;  // when the renderer there is gets the scene it could not be given; 0 when it has it
    ULONGLONG opened_ = 0;  // when the renderer being made, or not yet drawn, was asked for
};

}  // namespace app
