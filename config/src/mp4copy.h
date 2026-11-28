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

class Writer {
public:
    Writer() = default;
    Writer(const Writer &) = delete;
    Writer &operator=(const Writer &) = delete;
    ~Writer();  // a file not finished is deleted

    bool Open(const std::wstring &path);
    // One picture, as h264::Stream::AccessUnit gives it, at `time` (100 ns units) lasting `length`
    // (0 when not known); `sync` when decoding may start at it.
    bool Add(const std::vector<uint8_t> &picture, LONGLONG time, LONGLONG length, bool sync);
    // Writes the moov and closes the file. `avcC` is h264::Stream::AvcC().
    bool Finish(const std::vector<uint8_t> &avcC, int width, int height, std::wstring *why);

    size_t Pictures() const { return sizes_.size(); }
    uint64_t Bytes() const { return bytes_; }
    // From the first picture shown to the end of the last, in 100 ns units; after Finish.
    LONGLONG Duration() const { return duration_; }

private:
    std::wstring path_;
    HANDLE h_ = INVALID_HANDLE_VALUE;
    uint64_t bytes_ = 0;  // the pictures' bytes together
    std::vector<uint32_t> sizes_;
    std::vector<LONGLONG> times_;
    std::vector<uint32_t> syncs_;  // 1-based picture numbers
    LONGLONG latest_ = 0;      // the latest presentation time so far
    LONGLONG lastLength_ = 0;  // how long the picture shown then lasts
    LONGLONG duration_ = 0;
};

// Whether `file` is a video.mp4 exactly as Writer lays one out, box by box and field by field, with
// its parameter sets and every picture passing h264::Stream again (slices alone, the first picture
// an IDR picture, every sync point an intra picture), at no more than 61 pictures a second. For the
// elevated side, which takes nothing on trust from the user's side (store.cpp). Gives the picture's
// size. Moves the file position: rewind before reading the file again.
bool Check(HANDLE file, int *width, int *height, std::wstring *why);

// The decoding and presentation times of pictures given their presentation times in decoding
// order, at `timescale` ticks per second, as Writer stores them: decoding times increasing from 0,
// presentation times no earlier than decoding times. False when two pictures share a presentation
// time. Exposed for the tests.
bool Times(const std::vector<LONGLONG> &presentation, uint32_t timescale, std::vector<uint64_t> *decode,
           std::vector<uint64_t> *present);

}  // namespace mp4copy
