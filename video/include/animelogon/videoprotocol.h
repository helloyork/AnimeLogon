// What the parent and video.exe share. video.exe decodes one AV1 or VP9 video of 10 bits on the
// parent's graphics card and hands its frames back through two textures the parent made.
//
// video.exe <command> <status> <file> [<packets>] -- inheritable handles, as decimal numbers:
//   command  a file mapping of one Command, which the child may only read;
//   status   a file mapping of one Status, which the child writes;
//   file     the video, opened by the parent, which the child may only read;
//   packets  only when Command::flags has kDemux: a pipe the child writes the stream's packets into.
//
// The exchange, in order:
//  1. The child checks that it runs in its sandbox, loads FFmpeg from its own folder, opens the
//     adapter Command::adapter names, reads the file's headers, makes sure the card decodes that
//     stream (exit kNoHardware when it does not: no frame is ever decoded on the processor), decodes
//     the first frame, writes Status::stream and sets Status::state to kOpened.
//  2. The parent makes two textures of DXGI_FORMAT_P010, Stream::width x Stream::height, shared by
//     NT handle with a keyed mutex, puts handles of them into the child's process (DuplicateHandle),
//     writes their values into Command::textures and then sets Command::texturesReady.
//  3. Frame n goes into texture n % 2. The child acquires that texture's mutex with key 0, copies the
//     frame in, writes Status::slot[n % 2], releases with key 1 and counts Status::frames up. The
//     parent acquires with key 1, takes the frame, and releases with key 0, which lets the child
//     write that texture again: until then the child waits, so the parent sets the pace.
//  4. At the end of the stream the child starts again from the beginning when Command::flags has
//     kLoop, and otherwise sets kEnded and leaves. It leaves when Command::stop is set.
//     Command::from and Command::to, which the parent may change at any time, narrow what is played each
//     time round: from the key frame before `from`, frames before it decoded but not handed over, to the
//     first frame at or past `to`, which ends the time round instead of the end of the stream. Frame::seconds
//     still counts from the stream's start.
//     Of a video with more than Command::most frames a second, which the parent may change at any time too, only
//     the first in each 1/most of a second is handed over: the parent takes no more than two each time it draws,
//     and would fall behind one with more. The rest are decoded, as the frames after them need, and let go.
//
// Demuxing instead (Command::flags has kDemux), for the settings app, which lays the video out again in a
// file of its own (config/src/mp4copy.h) without parsing someone else's container itself: the child reads
// the file's headers as in step 1, without any graphics card, writes Status::stream as the container says
// it (frames are never decoded: `bitDepth` and `hardware` stay 0) and sets kOpened; then writes into the
// pipe a Packet of kPacketConfig with the stream's codec configuration (Matroska's CodecPrivate, MP4's
// av1C or vpcC), each packet of the stream in the file's order, and a last Packet of kPacketEnd; sets
// kEnded and leaves. The parent believes none of it before checking it.
//
// The parent and video.exe are installed together; the child refuses a command of another version.
#pragma once

#include <windows.h>

#include <cstdint>

namespace animelogon::video::ipc {

constexpr uint32_t kVersion = 3;

// video.exe's exit codes. Every one but kDone, kBadArguments, kNoMapping and kNotSandboxed comes
// with Status::error saying more.
constexpr int kDone = 0;          // stopped, or the stream ended
constexpr int kBadArguments = 1;  // not three handles
constexpr int kBadCommand = 2;    // the command is of another version, or makes no sense
constexpr int kNoMapping = 3;     // a mapping could not be read or written
constexpr int kFailed = 4;        // anything else that went wrong: Status::error says what
constexpr int kNotSandboxed = 5;  // not started in an AppContainer with a restricted token
constexpr int kNoFfmpeg = 6;      // FFmpeg's libraries beside video.exe are missing or will not load
constexpr int kNoHardware = 7;    // the graphics card does not decode this stream (or is no card at all)
constexpr int kUnsupported = 8;   // not an AV1 or VP9 video of 10 bits 4:2:0 in MP4, WebM or Matroska

// Command::flags.
constexpr uint32_t kLoop = 1;   // play again from the beginning at the end
constexpr uint32_t kDemux = 2;  // hand back the stream's packets instead of decoding them

// The largest frame either side accepts, in pixels each way.
constexpr uint32_t kMaxSide = 8192;
// The longest stream the parent believes, and the latest time in one it takes a frame to be at, in seconds: a
// day, which no wallpaper comes near (an hdr.mp4's own times end at 2^32 ticks of 1/90000 s, some 13 hours).
constexpr double kMaxSeconds = 86400;
// The most packets either side hands over or takes when demuxing: as many pictures as an hdr.mp4 may hold.
constexpr uint32_t kMaxPackets = 1u << 24;

struct Command {
    uint32_t version = kVersion;
    uint32_t flags = 0;
    LUID adapter{};  // the graphics card the parent draws with; the textures are made on it
    // Set by the parent once `textures` hold handles valid in the child's process (step 2).
    volatile LONG texturesReady = 0;
    uint64_t textures[2]{};
    volatile LONG stop = 0;
    // What each time round plays, in seconds of the stream (step 4); `to` 0 for its end.
    volatile double from = 0, to = 0;
    // The most frames to hand over of a second of the video, 0 for all (step 4).
    volatile double most = 0;
};

// Codes as ITU-T H.273 (ISO/IEC 23091-2) numbers them, which is how FFmpeg's AVColorPrimaries,
// AVColorTransferCharacteristic and AVColorSpace number them too.
constexpr uint32_t kPrimariesBt709 = 1, kPrimariesBt2020 = 9;
constexpr uint32_t kTransferBt709 = 1, kTransferPq = 16, kTransferHlg = 18;
constexpr uint32_t kMatrixBt709 = 1, kMatrixBt2020 = 9;
constexpr uint32_t kUnspecified = 2;
// Stream::range.
constexpr uint32_t kRangeUnspecified = 0, kRangeLimited = 1, kRangeFull = 2;
// Stream::codec.
constexpr uint32_t kAv1 = 1, kVp9 = 2;

// What the child found in the stream, written once before Status::state becomes kOpened. The colour
// description is the first frame's, from the bitstream, or the container's where the bitstream says
// nothing; mastering display and content light level likewise.
struct Stream {
    uint32_t codec = 0;
    uint32_t width = 0, height = 0;  // the frame as shown: even, at most kMaxSide
    uint32_t bitDepth = 0;
    uint32_t primaries = kUnspecified, transfer = kUnspecified, matrix = kUnspecified, range = kRangeUnspecified;
    double frameRate = 0;  // frames a second, as the container gives it; 0 when it does not
    double duration = 0;   // seconds; 0 when unknown
    int32_t timeBase[2]{};  // what a Packet's times count in: numerator, denominator
    // SMPTE ST 2086 mastering display: red, green, blue and white point as CIE 1931 x, y, and the
    // luminance in candelas per square metre. Only when `mastering` is 1.
    uint32_t mastering = 0;
    float display[3][2]{}, white[2]{};
    float minLuminance = 0, maxLuminance = 0;
    // CTA-861.3 content light level, cd/m2. Only when `lightLevel` is 1.
    uint32_t lightLevel = 0;
    uint32_t maxCll = 0, maxFall = 0;
    // 1 when the frames are decoded by the graphics card, which is the only way this child decodes.
    uint32_t hardware = 0;
    wchar_t decoder[32]{};  // FFmpeg's name for what decodes it, such as av1_d3d11va2
};

// Status::state.
constexpr LONG kStarting = 0, kOpened = 1, kPlaying = 2, kEnded = 3, kFailedState = -1;

// The frame in a texture, written while the child holds that texture.
struct Frame {
    int64_t number = -1;      // frames handed over before it, every loop counted
    double seconds = 0;       // where it is in the stream
    uint32_t loop = 0;        // how many times the stream had ended before it
    float milliseconds = 0;   // the child's own time for it: reading, decoding and the copy, not the wait
};

// One record in the demuxing pipe, followed by `bytes` bytes.
struct Packet {
    uint32_t bytes = 0;
    uint32_t flags = 0;
    int64_t pts = 0, dts = 0;  // in Stream::timeBase; kNoTime when the container gives none
};
constexpr uint32_t kPacketKey = 1, kPacketConfig = 2, kPacketEnd = 4;
constexpr int64_t kNoTime = INT64_MIN;
constexpr uint32_t kMaxPacketBytes = 64u << 20;

struct Status {
    volatile LONG state = kStarting;
    volatile LONG frames = 0;  // frames handed over so far
    Stream stream;
    Frame slot[2];
    HRESULT result = S_OK;
    wchar_t error[512]{};
};

}  // namespace animelogon::video::ipc
