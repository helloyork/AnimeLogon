// An HDR video wallpaper (animelogon/wallpaper.h WallpaperInfo::hdr), played by video.exe in its sandbox on the
// overlay's own graphics card (animelogon/videohost.h): no decoder Windows has can do it as SYSTEM. Its frames
// come back as P010 textures, which are copied at once into a few of this player's own, so that the child goes
// on decoding while the presenter draws; video.hlsl turns them into the composition, PQ or HLG tone mapped for
// the display it is drawn on.
//
// It loops as VideoPlayer does (looping.h): with a crossfade, a second video.exe plays the end of each time round,
// from where the next begins, under the start of the next. VideoPlayer holds one of these for an HDR video and
// hands everything on to it, so that the rest of the overlay plays both kinds alike.
#pragma once

#include <d3d11.h>
#include <windows.h>
#include <wrl/client.h>

#include <deque>
#include <memory>
#include <string>
#include <vector>

#include "animelogon/videohost.h"
#include "player.h"

class HdrVideo {
public:
    HdrVideo() = default;
    ~HdrVideo();
    HdrVideo(const HdrVideo &) = delete;
    HdrVideo &operator=(const HdrVideo &) = delete;

    // Starts video.exe on `path` (an hdr.mp4 LoadWallpaper found administrators-only) and returns at once: the
    // video is opening until video.exe is there and has read the first frame, which Arrive and FrameAt look
    // for, and failed() when it could not, or has not within `withinMs` -- failure() then says how video.exe
    // ended (ExitMeaning) or that it was not there. video.exe is made on a thread of its own (videohost.h
    // Options::aside): Windows may take seconds over it while it starts, and whoever draws the screen shows
    // something else meanwhile. `said` is what wallpaper.ini says of the video. False with `why` when video.exe
    // could not be started at all.
    bool Begin(const std::wstring &path, ID3D11Device *device, double crossfadeSeconds, const VideoPlayer::Said &said, DWORD withinMs,
               std::wstring *why);
    // Begin, and waits until the video is open or has failed, which it has after `waitMs` at the latest. False
    // with `why`.
    bool Open(const std::wstring &path, ID3D11Device *device, double crossfadeSeconds, const VideoPlayer::Said &said, DWORD waitMs,
              std::wstring *why);
    // As VideoPlayer::FrameAt; false while the video is opening. Copies what the children have handed over
    // since, on the calling thread's immediate context: the thread that draws.
    bool FrameAt(double t, VideoPlayer::Frame *frame, bool *changed, bool hold);

    // How often a second FrameAt is asked, the display's refresh rate: a video with more frames than that is handed
    // over with only as many, since each time takes no more than two and one that fell behind has to catch up.
    void SetTurns(double aSecond);
    // The most frames of a second of a video of `frameRate` to have handed over at `turns` a second, 0 for all: fewer
    // than it has only where it is well faster than the display, as the display's rate may read a few hertz low.
    static double Most(double frameRate, double turns);

    // The size, the frame rate and the lengths are known once it is open.
    int width() const { return width_; }
    int height() const { return height_; }
    double frameSeconds() const { return frameSeconds_; }
    double durationSeconds() const { return duration_; }
    double crossfadeSeconds() const { return crossfade_; }
    // Looks whether video.exe has the video open by now, as FrameAt does: true while it is still opening.
    bool Arrive() {
        Tend();
        return opening_;
    }
    // Whether it has been open: one that failed before that never had a picture.
    bool opened() const { return main_ && main_->opened; }
    bool failed() const { return failed_; }
    std::wstring failure() const { return failure_; }

    // How bright the brightest the video holds is, for its tone mapping: its mastering display's peak, or its
    // content light level, or 1000 nits when it says neither (HLG: its nominal peak).
    static float SourcePeak(const animelogon::video::ipc::Stream &s);

private:
    struct Slot {
        Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> luma, chroma;
        double time = 0;
    };
    // One video.exe and the frames it has handed over, in order.
    struct Source {
        animelogon::video::Host host;
        HANDLE file = INVALID_HANDLE_VALUE;
        std::vector<Slot> slots;
        std::deque<size_t> queued;
        int shown = -1;
        bool opened = false;
        bool looped = false;  // a frame of a later time round has come
        double newest = -1;   // the latest time round's latest frame, in seconds of the stream
        ~Source();
    };

    bool Start(Source &s, double from, double to, std::wstring *why);
    // While it is opening: looks whether video.exe has the video open, and makes of it what Opened does, or
    // gives it up as failed.
    void Tend();
    // What follows video.exe's word that it has the video: the stream it read, the frames' textures, and the
    // child for the end of each time round. False with `why`.
    bool Opened(std::wstring *why);
    bool MakeSlots(Source &s);
    // Takes what the child has handed over into free slots.
    void Take(Source &s);
    bool Latest(Source &s, double t, VideoPlayer::Frame *frame, bool *changed, bool hold);
    double Period() const;

    std::wstring path_;
    unsigned long long memory_ = 0;  // what each child may use, by the picture's size
    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context_;
    std::unique_ptr<Source> main_, tail_;
    bool tailReady_ = false;
    // Begin's: whether video.exe is still awaited, since when and for how long at most, and the crossfade
    // asked for, which is settled once the video's length is known.
    bool opening_ = false;
    ULONGLONG begun_ = 0;
    DWORD within_ = 0;
    double crossfadeAsked_ = 0;
    int width_ = 0, height_ = 0;
    double frameSeconds_ = 1.0 / 30.0, duration_ = 0, crossfade_ = 0;
    double turns_ = 0;   // SetTurns; 0 until known
    double period_ = 0;  // a time round; 0 until known, when the file does not say how long it is
    int transfer_ = 1;
    bool fullRange_ = false;
    float peak_ = 1000.0f;
    float lastFrom_ = 0;
    double lastAt_ = 0;
    bool failed_ = false;
    std::wstring failure_;
};
