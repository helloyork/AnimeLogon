// A scene drawn while it is being made (scenedraft.h): the isolated renderer is started once, and the
// document, a picture or a part of a mask is replaced while it runs, without a frame going missing in
// between: the old picture stays until the new one is drawn.
//
// Nothing here waits for the renderer or for the graphics card. What does not fit on its way at once
// goes with the next call, so Frame is called again and again, as a page showing the scene does; and
// of changes that come faster than they are drawn, only what the newest one holds is sent.
//
// Not thread safe: one thread, or a lock of the caller's.
#pragma once
#include <memory>
#include <string>
#include <vector>
#include "animelogon/scenedraft.h"
#include "animelogon/scenehost.h"

namespace animelogon::scene {

// A finished frame: rows top to bottom of B G R A, opaque, no padding.
struct LiveFrame {
    int width = 0, height = 0;
    std::vector<uint8_t> bgra;
    std::vector<PiecePixels> pieces;  // that belong over it, those `inputs` asked for
    LONG revision = 0;     // the newest change in it (Live::Revision)
    Inputs inputs;         // what it was drawn with: one given to Live::Frame, most often a call or two ago
    bool current = false;  // it shows the newest change and the newest inputs: nothing more is coming
};

class Live {
public:
    Live();
    ~Live();
    Live(const Live &) = delete;
    Live &operator=(const Live &) = delete;

    // Starts the isolated renderer on a draft, drawing `width` x `height`. The high quality draws as
    // the logon screen's automatic one does on a PC that keeps up.
    // `aside`: the renderer's process is made on a thread of its own (making.h) and this returns without
    // waiting for it, which on a busy PC can take a second and more. Until it is there Update and PatchMask
    // are kept for it as ever, Frame gives none and ProcessId is 0; one that cannot be made is Failed.
    // `refused`: it failed for what the state is, which neither another renderer nor another time would change.
    bool Open(const scenedraft::State &state, const scenedraft::Source &pixels, int width, int height, std::wstring *why,
              RenderQuality quality = RenderQuality::High, bool aside = false, bool *refused = nullptr);
    // Its process is still being made (Open with `aside`).
    bool Arriving() const;
    // Shows `state` from the next frame on. Only what differs from the last state travels, and only
    // the names not shown already are asked of `pixels`. A document that is refused leaves the picture
    // as it was and says why.
    bool Update(const scenedraft::State &state, const scenedraft::Source &pixels, std::wstring *why);
    // Replaces part of a mask ahead of the state that will name it, while a stroke is being painted.
    // `bytes` is one byte a pixel. The next Update settles what the mask holds.
    bool PatchMask(const std::wstring &asset, const RECT &area, const uint8_t *bytes, size_t stride, std::wstring *why);
    // The number of the newest change Open, Update or PatchMask made.
    LONG Revision() const;
    // The newest finished frame, into `frame`, whose memory is used again; false when there is none
    // newer than the last one given, and when the renderer has failed (Failed says so). The moment and
    // everything else a scene reads come with `inputs`; `running` says that frames follow one another.
    bool Frame(const Inputs &inputs, bool running, LiveFrame *frame, std::wstring *why);
    // Why the renderer itself turned down a document Update took, as when the graphics card has no
    // room for its pictures; empty when it has not since the last time this was asked. The picture is
    // as it was before that update.
    std::wstring Refused();
    // Whether the renderer has gone, has given up, or has done nothing with what it was sent for
    // several seconds. It does not come back: open another.
    bool Failed(std::wstring *why) const;
    // The last Open or Update was refused only because `pixels` had nothing for a name just then, as while another
    // program holds the file: the same state may be taken later.
    bool Unread() const { return unread_; }

    // For tools and tests: the renderer's process, and the video memory it uses in all and for
    // pictures and masks.
    DWORD ProcessId() const;
    uint64_t VideoMemory(uint64_t *pictures = nullptr) const;
    // The graphics card's time for the newest frame it finished, in milliseconds; 0 before the first.
    float Milliseconds() const;

private:
    struct State;
    std::unique_ptr<State> s_;
    bool unread_ = false;
};

}  // namespace animelogon::scene
