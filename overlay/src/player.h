// Decodes one imported video in a loop, a few frames ahead of the clock.
//
// Hardware decoding is tried first and software decoding is the fallback; either way the
// frames arrive as a luma and a chroma texture the presenter samples directly.
//
// With a crossfade (looping.h) each time round ends early, where the next starts, and a second
// decoder of the same file -- opened in the background, so that the first frame is not kept
// waiting -- plays the part cut off, from there to the file's end, under the start of the next
// time round. Only while the two overlap does FrameAt hand back both.
//
// An HDR video (OpenHdr) is played by video.exe instead (hdrvideo.h), which this player hands everything on to;
// its frames are P010, 10 bits in each 16, PQ or HLG in BT.2020 (Frame::hdr).
#pragma once

#include <windows.h>
#include <d3d11.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>

#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

class HdrVideo;

class VideoPlayer {
public:
    // Frame::hdr: how the frame encodes light.
    static constexpr int kSdr = 0, kPq = 1, kHlg = 2;

    VideoPlayer();
    ~VideoPlayer();
    VideoPlayer(const VideoPlayer &) = delete;
    VideoPlayer &operator=(const VideoPlayer &) = delete;

    // `manager` may be null, which forces software decoding. `crossfadeSeconds`, 0 for a cut: how
    // the loop goes back to its start (looping.h), in whole frames and at most a third of the loop.
    // A file that does not say how long it is loops with a cut.
    bool Open(const std::wstring &path, ID3D11Device *device, IMFDXGIDeviceManager *manager,
              double crossfadeSeconds = 0.0);
    // What wallpaper.ini says of an HDR video.
    struct Said {
        int transfer = 0;           // kPq or kHlg, for a stream that does not say it itself
        int width = 0, height = 0;  // by which video.exe is given memory (videohost.h MemoryFor); 0 when not known
    };
    // An HDR video's hdr.mp4, in video.exe (hdrvideo.h), waiting up to `waitMs` for its first frame. False with
    // `why`, which says how video.exe ended.
    bool OpenHdr(const std::wstring &path, ID3D11Device *device, double crossfadeSeconds, const Said &said, DWORD waitMs, std::wstring *why);
    // The same without the wait, for the thread that draws the screen: video.exe is started and this returns.
    // Arrive then says how far it is, and until it is Open the player has no frame, no size and no length.
    // False with `why` when video.exe could not be started at all.
    bool BeginHdr(const std::wstring &path, ID3D11Device *device, double crossfadeSeconds, const Said &said, DWORD withinMs, std::wstring *why);
    enum class Arrival {
        Opening,  // video.exe is being made, or has not read the first frame yet
        Open,
        Failed,   // it could not, or `withinMs` have passed: failure() says which
    };
    // Looks whether video.exe has the video open. Open at once for a player opened by Open or OpenHdr.
    Arrival Arrive();
    void Close();
    // Waits until the decoder of the end of each time round, which Open starts on a thread of its own, is
    // there too. By the one thread that has the player, before another draws from it.
    void Settle() {
        if (opener_.joinable()) opener_.join();
    }
    // Whether it plays an HDR video (OpenHdr).
    bool hdr() const { return hdr_ != nullptr; }

    struct Frame {
        ID3D11ShaderResourceView *luma = nullptr;
        ID3D11ShaderResourceView *chroma = nullptr;
        // The visible part of the texture, as a fraction of its size.
        float uMax = 1.0f, vMax = 1.0f;
        double time = 0;  // decoded presentation time, including loops
        // In a crossfade, the end of the time round before, under this frame: how much of it shows
        // (0 for none, the rest of the time), its planes and visible part, and its presentation
        // time on the same timeline as `time` -- a frame or two short of it when the end's decoder
        // has fallen behind and its newest frame of this overlap stands in.
        float from = 0.0f;
        ID3D11ShaderResourceView *fromLuma = nullptr;
        ID3D11ShaderResourceView *fromChroma = nullptr;
        float fromUMax = 1.0f, fromVMax = 1.0f;
        double fromTime = 0;
        bool fullRange = false;  // samples span 0-255, not 16-235
        // kSdr: NV12, BT.709. kPq or kHlg: P010 (10 bits in the top of each 16), BT.2020, light so encoded, its
        // brightest `sourcePeak` nits, which video.hlsl tone maps for the display.
        int hdr = kSdr;
        float sourcePeak = 0.0f;
    };

    // The newest decoded frame due at `t` (seconds since playback began, never wrapping), and in
    // a crossfade the outgoing one under it. Returns false until the first frame exists. `changed`
    // says whether the picture is new, as it is at every call while the two blend.
    // With `hold` the picture on show stays as it is -- the frame, and in a crossfade how far the
    // blend is -- while decoding goes on: the frames due before the newest are let go, and the newest
    // waits for the next call without `hold`. The first frame is shown at once either way. It is
    // asked for on every tick, held between the wallpaper's frame rate steps, so a component drawn
    // more often than the wallpaper does not move the video on (videocap.h).
    bool FrameAt(double t, Frame *frame, bool *changed, bool hold = false);
    // How often a second FrameAt is asked: the display's refresh rate. An HDR video needs to know (hdrvideo.h); an SDR
    // one skips as many frames as it has to.
    void SetTurns(double aSecond);

    int width() const;
    int height() const;
    bool hardware() const { return hdr_ || hardware_; }
    double frameSeconds() const;
    // How long the file says it is, in seconds: one loop, which its sound track is looped to as
    // well (audio.h). 0 when it does not say.
    double durationSeconds() const;
    // The crossfade the loop got (Open), 0 for a cut: what its sound track is to crossfade over too.
    double crossfadeSeconds() const;
    // True once decoding has stopped for good; failure() then says why, for the log.
    bool failed() const;
    std::wstring failure() const;

private:
    struct Slot {
        Microsoft::WRL::ComPtr<ID3D11Texture2D> nv12;       // hardware path
        Microsoft::WRL::ComPtr<ID3D11Texture2D> y, uv;      // software path
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> lumaView, chromaView;
        double pts = 0.0;
        bool ready = false;
    };

    // What one IMFSourceReader::ReadSample call returned.
    struct ReadResult {
        HRESULT hr = S_OK;
        DWORD flags = 0;
        LONGLONG ts = 0;
        Microsoft::WRL::ComPtr<IMFSample> sample;
    };

    // The part of the file the decoder plays each time round, in seconds from its first frame, and
    // how long a time round lasts on the clock. The default plays it all, a time round as long as
    // its frames turn out to be.
    struct Range {
        double from = 0.0;
        double to = 0.0;      // 0 for the file's end
        double period = 0.0;  // 0 for as long as the frames from `from` to the end
    };

    // Opens the file and makes the slots, ready for Start. `log` adds what the decoder is for.
    bool Prepare(const std::wstring &path, ID3D11Device *device, IMFDXGIDeviceManager *manager, const wchar_t *log);
    void Start();
    // Seeks for the time round to begin at `from` seconds: to the key frame before it.
    void SeekTo(double from);
    // FrameAt for this decoder's own frames alone.
    bool Latest(double t, Frame *frame, bool *changed, bool hold = false);
    bool CreateReader(bool hardware);
    // Takes the frame size, visible part, row pitch and frame rate from the reader's output type.
    // False if the size is not one the slots can be made for.
    bool Adopt(IMFMediaType *type);
    // Whether frames of `type` fit the slots as made: the same decoded size, pitch and visible part.
    bool Fits(IMFMediaType *type) const;
    // Software path: reads until the first frame, taking the output type the decoder settles on.
    bool ReadFirst();
    bool CreateSlots();
    void Decode();
    bool Store(IMFSample *sample, Slot &slot);
    // On the decoding thread: logs `why` and stops for good.
    void Fail(const std::wstring &why);

    std::unique_ptr<HdrVideo> hdr_;
    std::wstring path_;
    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context_;
    Microsoft::WRL::ComPtr<IMFDXGIDeviceManager> manager_;
    Microsoft::WRL::ComPtr<IMFSourceReader> reader_;

    bool hardware_ = false;
    bool fullRange_ = false;
    UINT allocW_ = 0, allocH_ = 0;
    int displayW_ = 0, displayH_ = 0;
    LONG stride_ = 0;
    double frameSeconds_ = 1.0 / 30.0;
    double duration_ = 0.0;
    // The first frame's presentation time, which the file's seconds count from; -1 until known.
    LONGLONG firstTs_ = -1;
    // The read Open made on the software path, which Decode takes as its first.
    ReadResult first_;
    bool haveFirst_ = false;
    Range range_;

    // The crossfade: its length (0 for none), and the decoder of the end of each time round, which
    // `opener_` opens and then marks ready.
    double crossfade_ = 0.0;
    std::unique_ptr<VideoPlayer> tail_;
    std::thread opener_;
    std::atomic<bool> tailReady_{false};
    float lastFrom_ = 0.0f;
    double lastAt_ = 0.0;  // the time the blend was last worked out for, which a held call keeps

    std::vector<Slot> slots_;
    size_t readIndex_ = 0;   // next slot the decoder fills is (readIndex_ + queued_)
    size_t queued_ = 0;
    int shown_ = -1;         // slot on screen, still held
    std::mutex lock_;
    std::condition_variable space_;
    std::thread thread_;
    std::atomic<bool> stop_{false};
    std::atomic<bool> failed_{false};
    std::wstring failure_;  // written before failed_ turns true, and only read after
};
