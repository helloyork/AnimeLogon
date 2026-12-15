#pragma once
#include "animelogon/pluginpreview.h"
#include "animelogon/scenehost.h"
#include "animelogon/wallpaper.h"
namespace animelogon::scene {
// User-side preview and author tool. All author shaders and Lottie stay in Host's child.
class Preview {
public:
    Preview();
    ~Preview();
    // `quality` is the user's (settings.h RenderQuality); the author's tool always draws at the highest.
    // `room` is for the pieces the scene may be asked for in (scenepieces.h).
    // `aside`: the renderer's process is made on a thread of its own (making.h) and this returns without
    // waiting for it. Until it is there Frame and Newest give nothing and it has not failed; the time it
    // has to draw its first frame (kFirstFrameMs) counts from when it runs.
    bool Open(const WallpaperInfo &wallpaper, int width, int height, const skin::Values &values, std::wstring *why, bool author = false,
              RenderQuality quality = RenderQuality::Auto, size_t room = 0, bool aside = false);
    // Its renderer's process is still being made (Open with `aside`).
    bool Arriving() const;
    void SetValues(const skin::Values &values);
    // The frame of exactly these inputs when not `running`, as the author's tool saves it, else a
    // finished one, as a bitmap; false until it is there.
    bool Frame(const Inputs &inputs, bool running, std::vector<uint8_t> *bitmap, std::wstring *why);
    // The newest finished frame, for a page that asks again and again: while a change of the values is
    // being drawn, the one before it, never nothing. Null until the first, and once it has failed.
    // `fresh` says whether it is a new one since the last call; its `current`, that it shows the values
    // and the moment given last. It waits for nothing, so a frame asked for is had a call later. Its
    // pixels are not touched again while the caller holds it, so that another thread may read them. Not
    // for a preview that shows a still picture instead (Still): that one has only Frame.
    // One that has drawn nothing in kFirstFrameMs since it was first asked has failed.
    static constexpr unsigned long long kFirstFrameMs = 30000;
    std::shared_ptr<const plugin::Layers> Newest(const Inputs &inputs, bool running, bool *fresh, std::wstring *why);
    bool Still() const;
    bool Failed(std::wstring *why) const;
private:
    struct State;
    std::unique_ptr<State> s_;
};
}
