// The coded pictures of an HDR video wallpaper (wallpaper.h): AV1 (the AV1 Bitstream and Decoding Process
// Specification, section 5) and VP9 (the VP9 Bitstream and Decoding Process Specification, section 6), read as
// far as the elevated side needs to check that a sample is what the settings app writes and the lock screen's
// decoder is given -- never decoded. The same reading makes the sample entry's configuration (av1C, vpcC), so
// that the two always agree.
//
// What is checked of each, and only that: the units a sample is made of, their kinds and lengths, that they
// fill the sample exactly; the sequence header or key frame header that says the picture is of 10 bits, 4:2:0,
// in BT.2020 colours where it says colours at all, and of the size the file says; and which samples a decoder
// may start at.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace hdrstream {

// Reads bits front to back, most significant first.
class Bits {
public:
    Bits(const uint8_t *data, size_t size) : d_(data), size_(size) {}
    uint32_t F(int n);  // n <= 32
    bool Bad() const { return bad_; }
    size_t Position() const { return at_; }  // in bits

private:
    const uint8_t *d_;
    size_t size_, at_ = 0;
    bool bad_ = false;
};

namespace av1 {

constexpr uint8_t kSequenceHeader = 1, kTemporalDelimiter = 2, kFrameHeader = 3, kTileGroup = 4, kMetadata = 5, kFrame = 6,
                  kRedundantFrameHeader = 7, kTileList = 8, kPadding = 15;

struct Obu {
    uint8_t type = 0;
    bool extension = false;
    uint8_t extensionByte = 0;
    const uint8_t *payload = nullptr;
    size_t payloadBytes = 0;
};

// The most OBUs one temporal unit is taken to have: far more than a frame header, a tile group for each of the
// 4096 tiles a frame may have, and what goes with them, in each of four layers.
constexpr size_t kMaxObus = 1 << 16;

// The OBUs of a temporal unit as an MP4 or Matroska file holds it (low-overhead format): each with its length,
// but for the last, which may run to the end. `sized`: every one must say its length (the layout written here).
// At most kMaxObus of them.
bool Split(const uint8_t *data, size_t size, bool sized, std::vector<Obu> *obus, std::wstring *why);
// One OBU as written here: its header with a length, then its payload.
void Append(const Obu &obu, std::vector<uint8_t> *out);

struct SequenceHeader {
    uint32_t profile = 0;
    bool stillPicture = false, reducedStill = false;
    uint32_t level = 0, tier = 0;  // of the first operating point
    uint32_t maxWidth = 0, maxHeight = 0;
    size_t maxSizeAt = 0;  // the bit max_frame_width_minus_1 starts at in the payload
    int widthBits = 0, heightBits = 0;
    uint32_t bitDepth = 8;
    bool monochrome = false, subsamplingX = false, subsamplingY = false;
    uint32_t chromaSamplePosition = 0;
    bool colourDescription = false;
    uint32_t primaries = 2, transfer = 2, matrix = 2;
    bool fullRange = false;
};
bool ParseSequenceHeader(const uint8_t *payload, size_t size, SequenceHeader *s, std::wstring *why);
// Whether its pictures are of profile 0 (main), 10 bits and 4:2:0.
bool TenBit420(const SequenceHeader &s);
// What a picture of an HDR wallpaper must be: TenBit420, not still pictures, and its colours, where the sequence
// header says them, BT.2020 with PQ or HLG.
bool Acceptable(const SequenceHeader &s, std::wstring *why);
// `obu`, a sequence header OBU as written here (Append), now saying its frames are at most `width` x `height`: for an
// encoder that declares a padded size (1920x1088 for 1080 lines) while every frame header carries the true one. The
// fields keep their widths, so nothing else in the header moves. False, `obu` untouched, when it cannot be read or
// the size is larger than the one it says or does not fit its fields.
bool SetMaxFrameSize(std::vector<uint8_t> *obu, uint32_t width, uint32_t height);

// The first frame header of a temporal unit: whether it is a key frame that is shown, where decoding may start.
bool ShownKeyFrame(const SequenceHeader &s, const Obu &frame);

// av1C's contents (AV1 Codec ISO Media File Format Binding, 2.3): the four bytes from the sequence header, then
// the sequence header OBU as written here.
std::vector<uint8_t> ConfigRecord(const SequenceHeader &s, const std::vector<uint8_t> &sequenceObu);

// A sample as written here: every OBU with its length, none but sequence headers, frame headers, tile groups,
// frames, metadata and redundant frame headers, at least one frame header or frame, every sequence header
// byte for byte `sequenceObu`. `key` gets whether it starts with that sequence header and then a shown key frame.
bool CheckSample(const uint8_t *data, size_t size, const SequenceHeader &s, const std::vector<uint8_t> &sequenceObu, bool *key,
                 std::wstring *why);

}  // namespace av1

namespace vp9 {

struct Frame {
    uint32_t profile = 0;
    bool showExisting = false, key = false, show = false, intraOnly = false;
    // A key frame's (and an intra-only frame's, past profile 0): its colours and size.
    bool described = false;
    uint32_t bitDepth = 8, colourSpace = 0;
    bool fullRange = false, subsamplingX = true, subsamplingY = true;
    uint32_t width = 0, height = 0;
};
// The uncompressed header of one frame, as far as the above.
bool ParseFrame(const uint8_t *data, size_t size, Frame *f, std::wstring *why);
// Whether a frame that is `described` is of profile 2, 10 bits and 4:2:0.
bool TenBit420(const Frame &f);
// The frames of a sample: one, or the frames of a superframe with its index at the end (Annex B).
bool SplitSuperframe(const uint8_t *data, size_t size, std::vector<std::pair<const uint8_t *, size_t>> *frames, std::wstring *why);
// VP9's colour space codes (6.2 color_space).
constexpr uint32_t kBt2020 = 5, kRgb = 7;

// vpcC's contents after its version and flags (VP Codec ISO Media File Format Binding, 2.2, version 1).
std::vector<uint8_t> ConfigRecord(uint32_t level, bool fullRange, uint32_t primaries, uint32_t transfer, uint32_t matrix);
// The level a stream of these pictures plays at (Annex A), 0 when beyond them all.
uint32_t Level(uint32_t width, uint32_t height, double frameRate);
bool IsLevel(uint32_t level);

// A sample as written here: one frame or a superframe whose index accounts for every byte, every frame of
// profile 2, each key frame (and intra-only frame) of 10 bits, 4:2:0, BT.2020 colours of `fullRange` and
// `width` x `height`. `key` gets whether its first frame is a key frame.
bool CheckSample(const uint8_t *data, size_t size, uint32_t width, uint32_t height, bool fullRange, bool *key, std::wstring *why);

}  // namespace vp9

// Little-endian base 128, as AV1 writes lengths.
bool ReadLeb128(const uint8_t *data, size_t size, uint64_t *value, size_t *bytes);
void PutLeb128(uint64_t value, std::vector<uint8_t> *out);

}  // namespace hdrstream
