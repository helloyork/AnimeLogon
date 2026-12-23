// Writes the video.mp4 of a wallpaper whose H.264 picture is copied rather than encoded again: the
// coded pictures h264::Stream kept, in the order they are decoded, as one video track.
//
// The file is laid out as simply as MP4 allows and always the same way, which the elevated side
// checks it against (store.cpp): ftyp; one mdat with each picture in turn; then moov with mvhd and
// one trak (tkhd; mdia with mdhd, hdlr "vide" and minf with vmhd, dinf and an stbl of stsd holding
// one avc1 entry with its avcC, stts, ctts where pictures are reordered, stss where not every
// picture is a sync point, stsc, stsz and stco). One picture to a chunk, a 90 kHz timescale, every
// creation and modification time 0, and nothing from the clock or the machine: the same pictures
// always give the same bytes. A file of 4 GB or more is not written.
//
// An HDR video's hdr.mp4 (wallpaper.h) is laid out the same way, its one sample entry av01 with av1C or vp09 with
// vpcC, then colr (nclx), and mdcv and clli where the source said them; its ftyp names its codec's brand. Its
// samples are temporal units of OBUs or VP9 frames (hdrstream.h), never reordered, so it has no ctts.
//
// Times: Media Foundation gives each picture its presentation time. The pictures' decoding times
// are those presentation times in increasing order, so the first is decoded at 0; where pictures
// are reordered, each is presented that much later than it is decoded (ctts), so the first picture
// shown may come a frame or two after 0, as in an MP4 Media Foundation writes itself. The track
// lasts from the first picture shown to the end of the last.
#pragma once

#include <windows.h>

#include <cstdint>
#include <string>
#include <vector>

namespace mp4copy {

enum class Codec { H264, Av1, Vp9 };

// What an HDR video's sample entry says of its colours, beside its configuration: colr's, as H.273 codes them,
// and the mastering display (mdcv) and content light level (clli) as those boxes store them, when known.
struct Colour {
    uint32_t primaries = 9, transfer = 16, matrix = 9;  // BT.2020, PQ, BT.2020 non-constant luminance
    bool fullRange = false;
    bool mastering = false;
    uint16_t display[3][2]{};  // green, blue, red, x then y, in units of 0.00002
    uint16_t white[2]{};
    uint32_t maxLuminance = 0, minLuminance = 0;  // units of 0.0001 cd/m2
    bool lightLevel = false;
    uint16_t maxCll = 0, maxFall = 0;  // cd/m2
};
// Whether a mastering display is one an hdr.mp4 may name: chromaticities no greater than 1, and a peak of at most
// 10000 cd/m2 above its black. A file may give the primaries without the luminance, which is then 0 and 0.
bool MasteringHolds(const Colour &colour);

// The most pictures a second either file may have.
constexpr int kMostPicturesASecond = 120;

// The same for a file of this codec and size. In H.264 a picture may be too large for 120 a second: 2560 x 1440 at 120
// is within level 5.2, the highest Windows encodes, and 3840 x 2160 is up to 64 a second. Such a one has at most 60.
int MostPicturesASecond(Codec codec, int width, int height);

// Whether `rate` pictures a second are more than `most`, with room for how times are rounded.
constexpr bool TooFast(double rate, int most) { return rate > most + 1.0; }

// Two pictures at least this far apart, in 100 ns units, have times of their own in the file, which counts in 1/90000 s.
constexpr LONGLONG kLeastStep = 112;

class Writer {
public:
    Writer() = default;
    Writer(const Writer &) = delete;
    Writer &operator=(const Writer &) = delete;
    ~Writer();  // a file not finished is deleted

    bool Open(const std::wstring &path, Codec codec = Codec::H264);
    // One picture, as h264::Stream::AccessUnit gives it, at `time` (100 ns units) lasting `length`
    // (0 when not known); `sync` when decoding may start at it.
    bool Add(const std::vector<uint8_t> &picture, LONGLONG time, LONGLONG length, bool sync);
    // Writes the moov and closes the file. `avcC` is h264::Stream::AvcC().
    bool Finish(const std::vector<uint8_t> &avcC, int width, int height, std::wstring *why);
    // The same for an AV1 or VP9 file: `config` is av1C's or vpcC's contents (hdrstream.h ConfigRecord).
    bool FinishHdr(const std::vector<uint8_t> &config, const Colour &colour, int width, int height, std::wstring *why);

    size_t Pictures() const { return sizes_.size(); }
    uint64_t Bytes() const { return bytes_; }
    // From the first picture shown to the end of the last, in 100 ns units; after Finish.
    LONGLONG Duration() const { return duration_; }
    // Whether Finish failed because two pictures are shown at the same time.
    bool TimesRepeat() const { return timesRepeat_; }

private:
    bool Write(const std::vector<uint8_t> &entry, int width, int height, std::wstring *why);

    std::wstring path_;
    Codec codec_ = Codec::H264;
    HANDLE h_ = INVALID_HANDLE_VALUE;
    uint64_t bytes_ = 0;  // the pictures' bytes together
    std::vector<uint32_t> sizes_;
    std::vector<LONGLONG> times_;
    std::vector<uint32_t> syncs_;  // 1-based picture numbers
    LONGLONG latest_ = 0;      // the latest presentation time so far
    LONGLONG lastLength_ = 0;  // how long the picture shown then lasts
    LONGLONG duration_ = 0;
    bool timesRepeat_ = false;
};

// Whether `file` is a video.mp4 exactly as Writer lays one out, box by box and field by field, with
// its parameter sets and every picture passing h264::Stream again (slices alone, the first picture
// an IDR picture, every sync point an intra picture), at no more than MostPicturesASecond. For the
// elevated side, which takes nothing on trust from the user's side (store.cpp). Gives the picture's
// size. Moves the file position: rewind before reading the file again.
bool Check(HANDLE file, int *width, int *height, std::wstring *why);

// What CheckHdr found in an hdr.mp4.
struct Facts {
    Codec codec = Codec::H264;
    int width = 0, height = 0;
    Colour colour;
    size_t pictures = 0;
    double seconds = 0;  // the track's length
};
// Whether `file` is an hdr.mp4 exactly as Writer lays one out, box by box and field by field, with every
// sample passing hdrstream's check for its codec (the first a key frame, every sync point one), its colours
// BT.2020 with PQ or HLG, of 8192 pixels or fewer each way, at no more than kMostPicturesASecond. For the
// elevated side, as Check is. Moves the file position.
bool CheckHdr(HANDLE file, Facts *facts, std::wstring *why);

// The decoding and presentation times of pictures given their presentation times in decoding
// order, at `timescale` ticks per second, as Writer stores them: decoding times increasing from 0,
// presentation times no earlier than decoding times. False when two pictures share a presentation
// time. Exposed for the tests.
bool Times(const std::vector<LONGLONG> &presentation, uint32_t timescale, std::vector<uint64_t> *decode,
           std::vector<uint64_t> *present);

}  // namespace mp4copy
