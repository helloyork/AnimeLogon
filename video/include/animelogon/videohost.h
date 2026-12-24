// The parent's side of video.exe, which decodes an AV1 or VP9 video of 10 bits (an HDR wallpaper) with
// FFmpeg on the parent's graphics card, inside the sandbox (sandbox.h), and hands each frame back as a
// texture of DXGI_FORMAT_P010 the parent made (videoprotocol.h has the exchange).
//
// Only the graphics card decodes: on one that cannot decode the stream the child ends with
// ipc::kNoHardware, and the parent shows something else.
#pragma once

#include <d3d11.h>
#include <windows.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "animelogon/videoprotocol.h"

namespace animelogon::video {

// The job memory limit for a child that decodes pictures of this size: what the decoder and the card's driver keep
// outside the card's own memory grows with the picture, some 45 MB for every million pixels on the cards measured, 450
// at 3840 x 2160 and 1550 at 7680 x 4320. The limit leaves room over that for other drivers, and is 512 MB at least,
// also for a size of 0, one not known.
unsigned long long MemoryFor(uint32_t width, uint32_t height);

struct Options {
    // The video, opened by the parent for reading (secure::OpenPlainFile); Start gives the child a
    // read-only copy of the handle, and the caller keeps its own.
    HANDLE file = nullptr;
    bool loop = false;
    // What each time round plays, in seconds of the stream (videoprotocol.h step 4); `to` 0 for its end.
    // SetRange changes it later.
    double from = 0, to = 0;
    // The child's job memory limit: MemoryFor the video's size, where the parent knows it.
    unsigned long long memory = MemoryFor(0, 0);
    // The child and its sandbox are made on a thread of their own (sandbox.h Options::aside), for a parent that
    // must not wait: while Windows starts, making them has been seen to take seconds. Start then returns at
    // once, and Open says Waiting until the child is there and has read the stream.
    bool aside = false;
};

// Whether what the child says of its stream may be believed and used: a known codec of 10 bits,
// decoded by the card, an even size from 2 x 2 to ipc::kMaxSide each way, finite numbers, at most
// ipc::kMaxSeconds long. The parent makes textures of that size only when it is.
bool Acceptable(const ipc::Stream &stream, std::wstring *why);

// What the parent takes a frame to be, of what the child `said` of it -- a child that has gone wrong may say
// anything. `number` is the parent's own count of the frames it took before this one; the time is one in a
// stream (0 where it is not a number, at most ipc::kMaxSeconds); the time round is never before `leastLoop`,
// the one the frame before was of, and there have never been more time rounds than frames.
ipc::Frame Believed(const ipc::Frame &said, int64_t number, uint32_t leastLoop);

// What an exit code of video.exe means, in a few words for a log.
std::wstring ExitMeaning(DWORD code);

class Host {
public:
    Host();
    ~Host();
    Host(const Host &) = delete;
    Host &operator=(const Host &) = delete;

    // Starts video.exe beside this program on `device`'s adapter. False with `why` when it could not
    // be started; whether the video can be played is only known once Open has answered. With
    // Options::aside, true means only that the child is being made: Open says whether it could be.
    bool Start(ID3D11Device *device, const Options &options, std::wstring *why);
    // Whether the child is still being made (Options::aside): nothing of it runs yet.
    bool Arriving() const;

    // Non-blocking. Waiting until the child is there and has read the stream; then, once, makes the two
    // textures, hands them over and says Opened; Failed when the child could not be made, ended or said
    // it failed (ExitCode, Error).
    enum class Step { Waiting, Opened, Failed };
    Step Open(std::wstring *why);
    // The stream, once Open has said Opened.
    const ipc::Stream &Stream() const;

    // The next frame, in order, waiting up to `ms` for it: the texture holding it (the caller may copy
    // from it and sample it until Release) and what the child said of it, as far as that is believed
    // (Believed). False when it is not there yet, or the child has ended (Ended() then says whether it
    // simply came to the end).
    bool Acquire(DWORD ms, ID3D11Texture2D **texture, ipc::Frame *frame);
    // Gives the texture Acquire returned back to the child, for a later frame.
    void Release();
    // What each time round plays from now on (Options::from, Options::to).
    void SetRange(double from, double to);
    // The most frames it hands over of a second of the video from now on, 0 for all.
    void SetMost(double framesASecond);
    bool Ended() const;

    DWORD ExitCode() const;      // STILL_ACTIVE while the child runs
    std::wstring Error() const;  // what the child said went wrong, if it said
    DWORD ProcessId() const;
    unsigned long long PeakMemory() const;
    // Asks the child to stop, waits up to `ms`, and ends it if it has not. One still being made is not
    // waited for, however long Windows takes over it: it is ended once it is there, without having run.
    void Stop(DWORD ms = 1000);

private:
    struct State;
    // Lets go of a child that is still being made, without waiting for it. False when none is.
    bool Abandon();
    std::unique_ptr<State> s_;
};

// The packets of the video in `file` (a handle the caller keeps), demuxed by video.exe beside this program
// in its sandbox, with no graphics card (videoprotocol.h, kDemux): `stream` gets what its container says of
// it once, before the first packet; `packet` each packet, the configuration first (ipc::kPacketConfig), in the
// file's order. Nothing either is given has been checked beyond its length: it is someone else's file, read by
// the child. Either returning false stops it. False with `why` when it failed or was stopped, when the child
// handed back more than ipc::kMaxPackets packets, or when it handed back nothing for two minutes.
bool Demux(HANDLE file, const std::function<bool(const ipc::Stream &)> &stream,
           const std::function<bool(const ipc::Packet &, const uint8_t *data)> &packet, std::wstring *why);

// The first frame's look, for a tool or a test: a P010 frame as the card's staging copy of it lays it
// out (the luma plane, then the interleaved chroma plane `pitch` bytes a row), turned into 8-bit sRGB
// BGRA. PQ and HLG are tone mapped from `peak` cd/m2 (the mastering display's, or 1000 when unknown)
// to an SDR white of 203; BT.2020 colours are converted to BT.709 and clipped. Good enough to see a
// picture, not a reference.
std::vector<uint8_t> PreviewBgra(const uint8_t *p010, size_t pitch, int width, int height, const ipc::Stream &stream);

}  // namespace animelogon::video
