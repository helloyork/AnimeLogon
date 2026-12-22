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

    // Starts video.exe on `path` (an hdr.mp4 LoadWallpaper found administrators-only) and waits up to `waitMs`
    // for it to be there and to have read the first frame: it is made on a thread of its own (videohost.h
    // Options::aside), so that this returns within that time however long Windows takes over it, as it may
    // while it starts. `transfer` is what wallpaper.ini says (VideoPlayer::Frame::hdr), for a stream that does
    // not say it itself. False with `why`, which says how video.exe ended (ExitMeaning) or that it was not there.
    bool Open(const std::wstring &path, ID3D11Device *device, double crossfadeSeconds, int transfer, DWORD waitMs, std::wstring *why);
    // As VideoPlayer::FrameAt. Copies what the children have handed over since, on the calling thread's
    // immediate context: the thread that draws.
    bool FrameAt(double t, VideoPlayer::Frame *frame, bool *changed, bool hold);

    int width() const { return width_; }
    int height() const { return height_; }
    double frameSeconds() const { return frameSeconds_; }
    double durationSeconds() const { return duration_; }
    double crossfadeSeconds() const { return crossfade_; }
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
    bool MakeSlots(Source &s);
    // Takes what the child has handed over into free slots.
    void Take(Source &s);
    bool Latest(Source &s, double t, VideoPlayer::Frame *frame, bool *changed, bool hold);
    double Period() const;

    std::wstring path_;
    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context_;
    std::unique_ptr<Source> main_, tail_;
    bool tailReady_ = false;
    int width_ = 0, height_ = 0;
    double frameSeconds_ = 1.0 / 30.0, duration_ = 0, crossfade_ = 0;
    double period_ = 0;  // a time round; 0 until known, when the file does not say how long it is
    int transfer_ = 1;
    bool fullRange_ = false;
    float peak_ = 1000.0f;
    float lastFrom_ = 0;
    double lastAt_ = 0;
    bool failed_ = false;
    std::wstring failure_;
};
