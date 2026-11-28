// Checks an H.264 stream from a video someone else made before the logon screen decodes it, and
// keeps of it only what decoding needs.
//
// A video wallpaper whose picture is already H.264 the logon screen can play is not encoded again
// on import: its coded pictures are copied into an MP4 written here. The logon screen runs as SYSTEM,
// so the bytes it decodes must not be able to steer the decoder outside the standard. What is
// checked is everything above the slice data, in full: each parameter set and each slice header,
// field by field, against the ranges ITU-T H.264 allows and against a conservative subset of it --
//   - the Baseline, Main and High profiles, 8-bit 4:2:0, progressive pictures only, levels up to 5.2;
//   - none of Baseline's error-resilience tools (slice groups, redundant pictures, slices out of
//     order), and no SP or SI slices;
//   - one sequence parameter set that never changes, so the picture's size and layout are fixed
//     from the first picture to the last; picture parameter sets that never change once given;
//   - every slice of a picture agreeing with the others on what the picture is, and the first
//     picture an IDR picture.
// Exp-Golomb codes longer than 32 bits, emulation sequences the standard forbids, and trailing bits
// that are not the standard's are refused. What is kept: the parameter sets, once, for the MP4's
// avcC box, and each picture's slices with a 4-byte length before each, the form MP4 stores. Every
// other NAL unit (SEI messages, access unit delimiters, filler, end of sequence) is dropped; none of
// them is needed to decode the pictures.
//
// The slice data itself -- macroblocks and residuals -- is not parsed: that is the decoder's.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace h264 {

// The picture the sequence parameter set describes, as the logon screen shows it.
struct Picture {
    int width = 0, height = 0;  // after cropping
    int profile = 0, level = 0;
    bool fullRange = false;     // the VUI's video_full_range_flag
    int matrix = 2;             // the VUI's matrix_coefficients; 2 when not given
};

// Where a NAL unit's bytes are; `size` includes its one-byte header.
struct Nal {
    const uint8_t *data = nullptr;
    size_t size = 0;
};

// The NAL units of an Annex B byte stream (start codes, as Media Foundation hands H.264 out), or of
// a run of NAL units each after a big-endian length of `lengthSize` bytes (1, 2 or 4; the form MP4
// stores). False when the bytes are neither.
bool SplitAnnexB(const uint8_t *data, size_t size, std::vector<Nal> *nals);
bool SplitLengthPrefixed(const uint8_t *data, size_t size, int lengthSize, std::vector<Nal> *nals);

class Stream {
public:
    // Parameter sets given before the first picture (a container's sequence header, say).
    bool ParameterSets(const std::vector<Nal> &nals, std::wstring *why);
    // One access unit: the NAL units of one coded picture, in order. Its slices, each after a 4-byte
    // length, are appended to `out`; `idr` says whether it is an IDR picture and `intra` whether every
    // slice of it is an I slice.
    bool AccessUnit(const std::vector<Nal> &nals, std::vector<uint8_t> *out, bool *idr, bool *intra, std::wstring *why);

    // From now on an access unit may hold slices and nothing else -- no parameter sets, SEI messages
    // or delimiters -- as in an MP4 this program wrote (mp4copy::Check).
    void SlicesOnly() { slicesOnly_ = true; }

    // Only after a parameter set or an access unit has been accepted.
    const Picture &picture() const { return picture_; }
    // The AVCDecoderConfigurationRecord (ISO/IEC 14496-15) for the parameter sets seen.
    std::vector<uint8_t> AvcC() const;

    struct Sps {
        std::vector<uint8_t> bytes;  // the NAL unit as given
        int id = -1, profile = 0, constraints = 0, level = 0;
        int log2MaxFrameNum = 0, pocType = 0, log2MaxPocLsb = 0;
        bool deltaPicOrderAlwaysZero = false;
        int maxRefFrames = 0;
        int widthMbs = 0, heightMbs = 0;
    };
    struct Pps {
        std::vector<uint8_t> bytes;
        int id = -1;
        bool cabac = false, bottomFieldPicOrder = false, weightedPred = false, deblockingControl = false;
        bool transform8x8 = false;
        int weightedBipred = 0, refIdxL0 = 0, refIdxL1 = 0, initQp = 26;
    };

private:
    bool TakeSps(const Nal &nal, std::wstring *why);
    bool TakePps(const Nal &nal, std::wstring *why);

    Sps sps_;
    std::vector<Pps> pps_;  // by first appearance
    Picture picture_;
    bool pictures_ = false;  // an access unit has been accepted
    bool slicesOnly_ = false;
};

}  // namespace h264
