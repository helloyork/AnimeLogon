// H.264 streams written bit by bit, for the tests of the check a picture passes before it is
// copied (h264_tests.cpp) and of the elevated side that checks it again (config_tests.cpp).
#pragma once

#include <windows.h>

#include <cstdint>
#include <string>
#include <vector>

#include "h264.h"
#include "mp4copy.h"

namespace h264fixture {


// Writes the syntax elements of an RBSP.
class BitWriter {
public:
    void U(uint32_t v, int n) {
        for (int i = n - 1; i >= 0; --i) Bit((v >> i) & 1);
    }
    void Ue(uint32_t v) {
        const uint64_t x = (uint64_t)v + 1;
        int bits = 0;
        while ((x >> bits) > 1) ++bits;
        U(0, bits);
        for (int i = bits; i >= 0; --i) Bit((uint32_t)((x >> i) & 1));
    }
    void Se(int32_t v) { Ue(v > 0 ? (uint32_t)(2 * (int64_t)v - 1) : (uint32_t)(-2 * (int64_t)v)); }
    void Zeros(int n) {
        for (int i = 0; i < n; ++i) Bit(0);
    }
    void OnesToByte() {
        while (bits_ & 7) Bit(1);
    }
    void Trailing() {
        Bit(1);
        while (bits_ & 7) Bit(0);
    }
    void Byte(uint8_t b) { U(b, 8); }
    std::vector<uint8_t> bytes;

private:
    void Bit(uint32_t b) {
        if (!(bits_ & 7)) bytes.push_back(0);
        if (b) bytes.back() |= (uint8_t)(0x80 >> (bits_ & 7));
        ++bits_;
    }
    size_t bits_ = 0;
};

// A NAL unit: its header, then the RBSP with emulation prevention bytes put in.
inline std::vector<uint8_t> Nal(int refIdc, int type, const std::vector<uint8_t> &rbsp) {
    std::vector<uint8_t> nal{(uint8_t)(refIdc << 5 | type)};
    int zeros = 0;
    for (uint8_t b : rbsp) {
        if (zeros >= 2 && b <= 3) {
            nal.push_back(3);
            zeros = 0;
        }
        nal.push_back(b);
        zeros = b ? 0 : zeros + 1;
    }
    return nal;
}

struct SpsFields {
    int profile = 100, level = 40, chroma = 1, bitDepth = 0, refs = 1;
    int widthMbs = 120, heightMbs = 68, cropBottom = 4;
    bool frameMbsOnly = true, vui = false, fullRange = false;
};

inline std::vector<uint8_t> Sps(const SpsFields &f = {}) {
    BitWriter b;
    b.Byte((uint8_t)f.profile);
    b.Byte(0);  // constraint flags
    b.Byte((uint8_t)f.level);
    b.Ue(0);  // seq_parameter_set_id
    if (f.profile == 100) {
        b.Ue(f.chroma);
        b.Ue(f.bitDepth), b.Ue(f.bitDepth);
        b.U(0, 1);  // qpprime_y_zero_transform_bypass_flag
        b.U(0, 1);  // seq_scaling_matrix_present_flag
    }
    b.Ue(0);  // log2_max_frame_num_minus4: 4 bits
    b.Ue(0);  // pic_order_cnt_type
    b.Ue(2);  // log2_max_pic_order_cnt_lsb_minus4: 6 bits
    b.Ue(f.refs);
    b.U(0, 1);  // gaps_in_frame_num_value_allowed_flag
    b.Ue(f.widthMbs - 1), b.Ue(f.heightMbs - 1);
    b.U(f.frameMbsOnly, 1);
    if (!f.frameMbsOnly) b.U(0, 1);  // mb_adaptive_frame_field_flag
    b.U(1, 1);                       // direct_8x8_inference_flag
    b.U(f.cropBottom ? 1 : 0, 1);
    if (f.cropBottom) b.Ue(0), b.Ue(0), b.Ue(0), b.Ue(f.cropBottom);
    b.U(f.vui, 1);
    if (f.vui) {
        b.U(0, 1);  // aspect_ratio_info_present_flag
        b.U(0, 1);  // overscan_info_present_flag
        b.U(1, 1);  // video_signal_type_present_flag
        b.U(5, 3), b.U(f.fullRange, 1);
        b.U(1, 1);  // colour_description_present_flag
        b.U(1, 8), b.U(1, 8), b.U(1, 8);
        b.U(0, 1), b.U(0, 1), b.U(0, 1), b.U(0, 1), b.U(0, 1), b.U(0, 1);  // chroma loc .. bitstream restriction
    }
    b.Trailing();
    return Nal(3, 7, b.bytes);
}

struct PpsFields {
    bool cabac = true, redundant = false;
    int sliceGroups = 0;
    uint32_t idOverride = 0;
    bool longId = false;  // an id coded with 32 leading zeros
};

inline std::vector<uint8_t> Pps(const PpsFields &f = {}) {
    BitWriter b;
    if (f.longId) {
        b.Zeros(32);
        b.U(1, 1);
        b.U(0, 31);
        b.U(0, 1);
    } else {
        b.Ue(f.idOverride);
    }
    b.Ue(0);  // seq_parameter_set_id
    b.U(f.cabac, 1);
    b.U(0, 1);  // bottom_field_pic_order_in_frame_present_flag
    b.Ue(f.sliceGroups);
    b.Ue(0), b.Ue(0);  // num_ref_idx_l0/l1_default_active_minus1
    b.U(0, 1), b.U(0, 2);  // weighted_pred_flag, weighted_bipred_idc
    b.Se(0), b.Se(0), b.Se(0);
    b.U(1, 1);  // deblocking_filter_control_present_flag
    b.U(0, 1);  // constrained_intra_pred_flag
    b.U(f.redundant, 1);
    b.Trailing();
    return Nal(3, 8, b.bytes);
}

struct SliceFields {
    bool idr = true;
    int firstMb = 0, frameNum = 0, poc = 0, qpDelta = 0;
    bool cabac = true;
    bool overrideRefs = false;  // a P picture's own num_ref_idx_l0_active_minus1, refsMinus1
    uint32_t refsMinus1 = 0;
    std::vector<uint8_t> data{0xA5, 0x5A, 0x81};
};

inline std::vector<uint8_t> Slice(const SliceFields &f = {}) {
    BitWriter b;
    b.Ue(f.firstMb);
    b.Ue(f.idr ? 7 : 5);  // I or P, every slice of the picture alike
    b.Ue(0);              // pic_parameter_set_id
    b.U(f.frameNum, 4);
    if (f.idr) b.Ue(0);  // idr_pic_id
    b.U(f.poc, 6);
    if (!f.idr) {
        b.U(f.overrideRefs, 1);  // num_ref_idx_active_override_flag
        if (f.overrideRefs) b.Ue(f.refsMinus1);
        b.U(0, 1);  // ref_pic_list_modification_flag_l0
    }
    if (f.idr) b.U(0, 1), b.U(0, 1);  // no_output_of_prior_pics_flag, long_term_reference_flag
    else b.U(0, 1);                   // adaptive_ref_pic_marking_mode_flag
    if (f.cabac && !f.idr) b.Ue(0);   // cabac_init_idc
    b.Se(f.qpDelta);
    b.Ue(0), b.Se(0), b.Se(0);  // disable_deblocking_filter_idc, alpha, beta
    if (f.cabac) b.OnesToByte();
    for (uint8_t d : f.data) b.Byte(d);
    return Nal(f.idr ? 3 : 2, f.idr ? 5 : 1, b.bytes);
}

inline std::vector<uint8_t> AnnexB(const std::vector<std::vector<uint8_t>> &nals) {
    std::vector<uint8_t> out;
    for (const auto &n : nals) {
        out.insert(out.end(), {0, 0, 0, 1});
        out.insert(out.end(), n.begin(), n.end());
    }
    return out;
}

// A video.mp4 of `pictures` 1920 x 1080 pictures at 30 a second, an IDR picture then P pictures, as
// the settings app writes one; its slices hold no real picture, which nothing here decodes. Empty
// when it cannot be written at `scratchFile`.
inline std::vector<uint8_t> VideoMp4(const std::wstring &scratchFile, int pictures = 3) {
    h264::Stream stream;
    std::vector<uint8_t> sets = AnnexB({Sps(), Pps()});
    std::vector<h264::Nal> nals;
    std::wstring why;
    if (!h264::SplitAnnexB(sets.data(), sets.size(), &nals) || !stream.ParameterSets(nals, &why)) return {};
    std::vector<uint8_t> bytes;
    {
        mp4copy::Writer writer;
        if (!writer.Open(scratchFile)) return {};
        for (int i = 0; i < pictures; ++i) {
            SliceFields f;
            f.idr = i == 0;
            f.frameNum = i;
            f.poc = 2 * i;
            const std::vector<uint8_t> unit = AnnexB({Slice(f)});
            std::vector<uint8_t> picture;
            bool idr = false, intra = false;
            if (!h264::SplitAnnexB(unit.data(), unit.size(), &nals) || !stream.AccessUnit(nals, &picture, &idr, &intra, &why) ||
                !writer.Add(picture, (LONGLONG)i * 333333, 333333, idr))
                return {};
        }
        if (!writer.Finish(stream.AvcC(), 1920, 1080, &why)) return {};
    }
    HANDLE h = CreateFileW(scratchFile.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    LARGE_INTEGER size{};
    if (h == INVALID_HANDLE_VALUE) return {};
    GetFileSizeEx(h, &size);
    bytes.resize((size_t)size.QuadPart);
    DWORD got = 0;
    const BOOL read = ReadFile(h, bytes.data(), (DWORD)bytes.size(), &got, nullptr);
    CloseHandle(h);
    DeleteFileW(scratchFile.c_str());
    if (!read || got != bytes.size()) return {};
    return bytes;
}

}  // namespace h264fixture
