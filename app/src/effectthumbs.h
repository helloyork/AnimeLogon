// The Editor's effect browser shows each effect moving on the author's own picture: a few frames of a small
// scene made of that picture with the effect on it, drawn by the isolated renderer (scenelive.h) and put one
// under the other into a JPEG the page plays (editor/EffectBrowser.tsx). The page writes each small scene; this
// draws them in the order asked, one after another on a thread of its own, keeps what it drew for as long as the
// project is open, and lets the renderer go once nothing has been asked for a while.
#pragma once

#include <windows.h>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "animelogon/scenedraft.h"

namespace animelogon::scene {
class Live;
}

namespace app::effectthumbs {

// The most frames a thumbnail has, and the largest of them.
constexpr int kMaxFrames = 24;
constexpr int kMaxWidth = 480, kMaxHeight = 320;
// The longest side the picture is drawn from: thumbnails are small, a picture of the project may be 8192 across.
constexpr int kMaxSide = 2048;

// One thumbnail: a scene (scenegraph::Mode::Package) whose <image id="picture"> is the picture of the batch it is
// in, and whose <image id="sprite">, if it has one, the batch's sprite; drawn at `frames` moments `step` seconds
// apart from `from`.
struct Ask {
    std::wstring key;  // the page's name for it: letters, digits and '-', at most 80
    std::string document;
    double from = 0, step = 0;
    int frames = 1;
};
// Thumbnails of one picture, each `width` x `height` a frame.
struct Batch {
    std::wstring project;  // whose they are: those kept are let go of when another is asked for
    // The picture, read on the thread that draws: from the project's folder, or the wallpaper it was made from.
    std::function<animelogon::scenedraft::PixelsRef()> picture;
    animelogon::scenedraft::PixelsRef sprite;  // what particles wear, or null
    int width = 0, height = 0;
    int side = kMaxSide;  // the longest side the picture is made smaller to before it is drawn
    std::vector<Ask> asks;
};
// A thumbnail drawn, or not.
struct Made {
    std::wstring key;
    bool ok = false;
    int frames = 0;
    double ms = 0;  // how long it took to draw and encode
    std::wstring why;
};

// Where a batch's picture is read, while it may be: whoever lets go of the project's folder closes it first, which
// waits for a picture being read there.
struct Gate {
    std::mutex mutex;
    bool closed = false;
};

// Whether a page's key can name a thumbnail.
bool ValidKey(const std::wstring &key);
// `pixels` made smaller, its longer side at most `side`, each pixel the mean of what it covers, the colours
// weighted by how opaque they are; the same pixels when they are no larger.
animelogon::scenedraft::PixelsRef Smaller(const animelogon::scenedraft::PixelsRef &pixels, int side);
// `frames` pictures of `width` x `height` (B G R A, opaque), one under the other, as a JPEG; empty if it cannot be
// encoded.
std::vector<uint8_t> Jpeg(const uint8_t *bgra, int width, int height);

class Maker {
public:
    // Tells `window` with `message` whenever thumbnails have been drawn.
    Maker(HWND window, UINT message);
    ~Maker();
    Maker(const Maker &) = delete;
    Maker &operator=(const Maker &) = delete;

    // The thumbnails to draw from now on, in order: those asked for before and not begun are not drawn. Those
    // kept already are made at once.
    void Ask(std::shared_ptr<const Batch> batch);
    // Those drawn, or found not to be drawable, since the last call.
    std::vector<Made> Take();
    // A thumbnail kept, or null.
    std::shared_ptr<const std::vector<uint8_t>> Kept(const std::wstring &key) const;
    // Lets go of what is kept and what is waiting; the renderer goes in a while.
    void Forget();

    // For tests and the log: the bytes kept, the renderer's process (0 while there is none).
    size_t KeptBytes() const;
    DWORD ProcessId() const { return process_; }
    // The longest the renderer stays without anything to draw.
    static constexpr ULONGLONG kIdleMs = 20000;

private:
    struct Job {
        std::shared_ptr<const Batch> batch;
        size_t at = 0;
    };
    void Loop();
    Made Draw(const Job &job);
    // The picture of the batch being drawn, made smaller, and its name.
    bool Picture(const Batch &batch, std::wstring *why);
    void Keep(const std::wstring &key, std::shared_ptr<const std::vector<uint8_t>> jpeg);

    HWND window_;
    UINT message_;
    mutable std::mutex m_;
    std::condition_variable cv_;
    std::deque<Job> queue_;
    std::vector<Made> made_;
    std::map<std::wstring, std::shared_ptr<const std::vector<uint8_t>>> kept_;
    std::deque<std::wstring> keptOrder_;  // the oldest first
    size_t keptBytes_ = 0;
    std::wstring project_;
    bool stop_ = false;

    // The thread's own.
    std::unique_ptr<animelogon::scene::Live> live_;
    int liveWidth_ = 0, liveHeight_ = 0;
    const Batch *pictured_ = nullptr;  // the batch whose picture is made
    std::shared_ptr<const Batch> pictureOf_;  // and kept, so that it is not another at the same address
    animelogon::scenedraft::PixelsRef picture_;
    std::wstring pictureName_, spriteName_;
    std::atomic<DWORD> process_{0};

    std::thread thread_;
};

}  // namespace app::effectthumbs
