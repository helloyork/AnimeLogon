#include "h264.h"

#include <algorithm>
#include <cstring>

#include "animelogon/text.h"

using namespace animelogon;

namespace h264 {
namespace {

// What a parameter set or a slice header may take, unescaped. Parameter sets are a few dozen bytes;
// the longest slice header the subset allows (16 reference list changes and full weight tables for
// two lists, each value at its widest) is well under this.
constexpr size_t kMaxParameterSetBytes = 4096;
constexpr size_t kMaxSliceHeaderBytes = 4096;
// Picture parameter sets a stream may give.
constexpr size_t kMaxPps = 32;
// Level 5.1 and 5.2's largest picture, in macroblocks (4096 x 2304), and each side at most.
constexpr int kMaxFrameMbs = 36864;
constexpr int kMaxSide = 3840;
// A picture's slices: no more than it has macroblock rows' worth many times over.
constexpr size_t kMaxSlices = 1024;

enum NalType {
    kSlice = 1,
    kIdr = 5,
    kSei = 6,
    kSpsType = 7,
    kPpsType = 8,
    kDelimiter = 9,
    kEndOfSequence = 10,
    kEndOfStream = 11,
    kFiller = 12,
};

bool Refuse(std::wstring *why, const std::wstring &text) {
    if (why) *why = text;
    return false;
}

// The bytes of a NAL unit after its header with the emulation prevention bytes taken out, up to
// `limit` of them. False when it holds a sequence the standard forbids inside a NAL unit: two zero
// bytes followed by 0, 1 or 2, or by a 3 that is followed by anything above 3.
bool Unescape(const Nal &nal, size_t limit, std::vector<uint8_t> *out, bool *cut) {
    out->clear();
    *cut = false;
    int zeros = 0;
    for (size_t i = 1; i < nal.size; ++i) {
        const uint8_t b = nal.data[i];
        if (zeros >= 2) {
            if (b <= 2) return false;
            if (b == 3) {
                if (i + 1 < nal.size && nal.data[i + 1] > 3) return false;
                zeros = 0;
                continue;
            }
        }
        zeros = b ? 0 : zeros + 1;
        if (out->size() < limit) out->push_back(b);
        else *cut = true;
    }
    return true;
}

// The same check over the whole of a NAL unit, without keeping anything.
bool ClearOfForbiddenSequences(const Nal &nal) {
    int zeros = 0;
    for (size_t i = 1; i < nal.size; ++i) {
        const uint8_t b = nal.data[i];
        if (zeros >= 2) {
            if (b <= 2) return false;
            if (b == 3) {
                if (i + 1 < nal.size && nal.data[i + 1] > 3) return false;
                zeros = 0;
                continue;
            }
        }
        zeros = b ? 0 : zeros + 1;
    }
    return true;
}

class Bits {
public:
    Bits(const uint8_t *data, size_t size) : data_(data), size_(size) {}
    bool bad() const { return bad_; }
    size_t position() const { return pos_; }

    uint32_t U(int n) {
        uint32_t v = 0;
        for (int i = 0; i < n; ++i) {
            if (pos_ >= size_ * 8) {
                bad_ = true;
                return 0;
            }
            v = v << 1 | ((data_[pos_ >> 3] >> (7 - (pos_ & 7))) & 1);
            ++pos_;
        }
        return v;
    }
    bool Flag() { return U(1) != 0; }
    // ue(v); no longer than 32 bits of leading zeros' worth, which the standard never needs.
    uint32_t Ue() {
        int zeros = 0;
        while (!bad_ && U(1) == 0) {
            if (++zeros > 31) {
                bad_ = true;
                return 0;
            }
        }
        if (bad_) return 0;
        return zeros ? (uint32_t)((1ull << zeros) - 1 + U(zeros)) : 0;
    }
    int32_t Se() {
        const uint32_t k = Ue();
        return (k & 1) ? (int32_t)((k + 1) / 2) : -(int32_t)(k / 2);
    }
    // The bit position of the rbsp_stop_one_bit: the last 1 bit, before any trailing zero bytes.
    size_t StopBit() const {
        size_t n = size_;
        while (n && !data_[n - 1]) --n;
        if (!n) return SIZE_MAX;
        const uint8_t last = data_[n - 1];
        int low = 0;
        while (!((last >> low) & 1)) ++low;
        return (n - 1) * 8 + (7 - low);
    }
    bool MoreRbspData() const {
        const size_t stop = StopBit();
        return stop != SIZE_MAX && pos_ < stop;
    }
    // rbsp_trailing_bits() and nothing after them but zero bytes.
    bool Trailing() const { return !bad_ && StopBit() == pos_; }

private:
    const uint8_t *data_;
    size_t size_;
    size_t pos_ = 0;
    bool bad_ = false;
};

bool ScalingList(Bits &b, int size) {
    int last = 8, next = 8;
    for (int j = 0; j < size; ++j) {
        if (next) {
            const int32_t delta = b.Se();
            if (b.bad() || delta < -128 || delta > 127) return false;
            next = (last + delta + 256) % 256;
        }
        last = next ? next : last;
    }
    return !b.bad();
}

bool Hrd(Bits &b) {
    const uint32_t cpbs = b.Ue();
    if (cpbs > 31) return false;
    b.U(4), b.U(4);  // bit_rate_scale, cpb_size_scale
    for (uint32_t i = 0; i <= cpbs && !b.bad(); ++i) {
        const uint32_t rate = b.Ue(), size = b.Ue();
        if (rate == 0xFFFFFFFF || size == 0xFFFFFFFF) return false;
        b.U(1);  // cbr_flag
    }
    b.U(5), b.U(5), b.U(5), b.U(5);  // the four delay and offset lengths
    return !b.bad();
}

bool Vui(Bits &b, Picture *picture, int maxRefFrames) {
    if (b.Flag()) {  // aspect_ratio_info_present_flag
        const uint32_t idc = b.U(8);
        if (idc == 255) {
            const uint32_t w = b.U(16), h = b.U(16);
            if (!w || !h) return false;
        } else if (idc > 16) {
            return false;
        }
    }
    if (b.Flag()) b.U(1);  // overscan_info_present_flag, overscan_appropriate_flag
    if (b.Flag()) {        // video_signal_type_present_flag
        b.U(3);            // video_format
        picture->fullRange = b.Flag();
        if (b.Flag()) {  // colour_description_present_flag
            b.U(8), b.U(8);  // colour_primaries, transfer_characteristics
            picture->matrix = (int)b.U(8);
        }
    }
    if (b.Flag()) {  // chroma_loc_info_present_flag
        if (b.Ue() > 5 || b.Ue() > 5) return false;
    }
    if (b.Flag()) {  // timing_info_present_flag
        const uint32_t tick = b.U(32), scale = b.U(32);
        if (!tick || !scale) return false;
        b.U(1);  // fixed_frame_rate_flag
    }
    const bool nal = b.Flag();
    if (nal && !Hrd(b)) return false;
    const bool vcl = b.Flag();
    if (vcl && !Hrd(b)) return false;
    if (nal || vcl) b.U(1);  // low_delay_hrd_flag
    b.U(1);                  // pic_struct_present_flag
    if (b.Flag()) {          // bitstream_restriction_flag
        b.U(1);              // motion_vectors_over_pic_boundaries_flag
        if (b.Ue() > 16 || b.Ue() > 16 || b.Ue() > 16 || b.Ue() > 16) return false;
        const uint32_t reorder = b.Ue(), buffering = b.Ue();
        if (buffering > 16 || reorder > buffering || buffering < (uint32_t)maxRefFrames) return false;
    }
    return !b.bad();
}

bool KnownLevel(int level) {
    for (int l : {9, 10, 11, 12, 13, 20, 21, 22, 30, 31, 32, 40, 41, 42, 50, 51, 52})
        if (l == level) return true;
    return false;
}

void Put32(std::vector<uint8_t> *out, size_t v) {
    for (int s = 24; s >= 0; s -= 8) out->push_back((uint8_t)(v >> s));
}

// What every slice of one picture must agree on.
struct SliceId {
    int pps = -1;
    uint32_t frameNum = 0, idrPicId = 0, pocLsb = 0;
    int32_t pocBottom = 0, poc0 = 0, poc1 = 0;
    bool idr = false, reference = false;
    bool operator==(const SliceId &o) const {
        return pps == o.pps && frameNum == o.frameNum && idrPicId == o.idrPicId && pocLsb == o.pocLsb &&
               pocBottom == o.pocBottom && poc0 == o.poc0 && poc1 == o.poc1 && idr == o.idr && reference == o.reference;
    }
};

}  // namespace

bool SplitAnnexB(const uint8_t *data, size_t size, std::vector<Nal> *nals) {
    nals->clear();
    // The start of each NAL unit: just after a 00 00 01.
    std::vector<size_t> starts;
    for (size_t i = 0; i + 2 < size; ++i) {
        if (data[i] == 0 && data[i + 1] == 0 && data[i + 2] == 1) {
            starts.push_back(i + 3);
            i += 2;
        }
    }
    if (starts.empty()) return false;
    // Nothing but zero bytes before the first start code.
    for (size_t i = 0; i + 3 < starts.front(); ++i)
        if (data[i]) return false;
    for (size_t k = 0; k < starts.size(); ++k) {
        const size_t begin = starts[k];
        size_t end = k + 1 < starts.size() ? starts[k + 1] - 3 : size;
        while (end > begin && !data[end - 1]) --end;  // trailing_zero_8bits, or a 4-byte start code's first zero
        if (end > begin) nals->push_back({data + begin, end - begin});
    }
    return !nals->empty();
}

bool SplitLengthPrefixed(const uint8_t *data, size_t size, int lengthSize, std::vector<Nal> *nals) {
    nals->clear();
    if (lengthSize != 1 && lengthSize != 2 && lengthSize != 4) return false;
    for (size_t at = 0; at < size;) {
        if (size - at < (size_t)lengthSize) return false;
        size_t n = 0;
        for (int i = 0; i < lengthSize; ++i) n = n << 8 | data[at + i];
        at += lengthSize;
        if (!n || n > size - at) return false;
        nals->push_back({data + at, n});
        at += n;
    }
    return !nals->empty();
}

bool Stream::TakeSps(const Nal &nal, std::wstring *why) {
    std::vector<uint8_t> rbsp;
    bool cut = false;
    if (nal.size > kMaxParameterSetBytes || !Unescape(nal, kMaxParameterSetBytes, &rbsp, &cut) || cut)
        return Refuse(why, L"a sequence parameter set is malformed");
    if (!sps_.bytes.empty()) {
        if (sps_.bytes.size() != nal.size || memcmp(sps_.bytes.data(), nal.data, nal.size))
            return Refuse(why, L"the sequence parameter set changes");
        return true;
    }
    Bits b(rbsp.data(), rbsp.size());
    Sps s;
    Picture p;
    s.profile = (int)b.U(8);
    s.constraints = (int)b.U(8);
    s.level = (int)b.U(8);
    const uint32_t id = b.Ue();
    if (b.bad() || id > 31) return Refuse(why, L"a sequence parameter set is malformed");
    s.id = (int)id;
    if (s.profile != 66 && s.profile != 77 && s.profile != 100)
        return Refuse(why, Format(L"profile %d is not Baseline, Main or High", s.profile));
    if ((s.constraints & 0x03) || !KnownLevel(s.level)) return Refuse(why, Format(L"level %d is not taken", s.level));
    if (s.profile == 100) {
        if (b.Ue() != 1) return Refuse(why, L"the chroma is not 4:2:0");
        if (b.Ue() != 0 || b.Ue() != 0) return Refuse(why, L"the samples are not 8-bit");
        if (b.Flag()) return Refuse(why, L"lossless coding is not taken");
        if (b.Flag()) {  // seq_scaling_matrix_present_flag
            for (int i = 0; i < 8; ++i)
                if (b.Flag() && !ScalingList(b, i < 6 ? 16 : 64)) return Refuse(why, L"a scaling list is malformed");
        }
    }
    const uint32_t frameNum = b.Ue();
    if (frameNum > 12) return Refuse(why, L"a sequence parameter set is malformed");
    s.log2MaxFrameNum = (int)frameNum + 4;
    const uint32_t pocType = b.Ue();
    if (pocType > 2) return Refuse(why, L"a sequence parameter set is malformed");
    s.pocType = (int)pocType;
    if (pocType == 0) {
        const uint32_t lsb = b.Ue();
        if (lsb > 12) return Refuse(why, L"a sequence parameter set is malformed");
        s.log2MaxPocLsb = (int)lsb + 4;
    } else if (pocType == 1) {
        s.deltaPicOrderAlwaysZero = b.Flag();
        b.Se(), b.Se();
        const uint32_t cycle = b.Ue();
        if (cycle > 255) return Refuse(why, L"a sequence parameter set is malformed");
        for (uint32_t i = 0; i < cycle && !b.bad(); ++i) b.Se();
    }
    const uint32_t refs = b.Ue();
    if (refs > 16) return Refuse(why, L"a sequence parameter set is malformed");
    s.maxRefFrames = (int)refs;
    b.U(1);  // gaps_in_frame_num_value_allowed_flag
    const uint32_t w = b.Ue(), h = b.Ue();
    if (b.bad() || w >= 543 || h >= 543) return Refuse(why, L"the picture is too large");
    s.widthMbs = (int)w + 1;
    s.heightMbs = (int)h + 1;
    if (!b.Flag()) return Refuse(why, L"interlaced pictures are not taken");
    b.U(1);  // direct_8x8_inference_flag
    int width = s.widthMbs * 16, height = s.heightMbs * 16;
    if (b.Flag()) {  // frame_cropping_flag; 4:2:0 crops in pairs of samples
        const uint32_t l = b.Ue(), r = b.Ue(), t = b.Ue(), d = b.Ue();
        if (b.bad() || (uint64_t)l + r >= (uint64_t)width / 2 || (uint64_t)t + d >= (uint64_t)height / 2)
            return Refuse(why, L"the picture's cropping is malformed");
        width -= 2 * (int)(l + r);
        height -= 2 * (int)(t + d);
    }
    if (b.Flag() && !Vui(b, &p, s.maxRefFrames)) return Refuse(why, L"the video usability information is malformed");
    if (!b.Trailing()) return Refuse(why, L"a sequence parameter set is malformed");
    if (s.widthMbs * s.heightMbs > kMaxFrameMbs || width > kMaxSide || height > kMaxSide)
        return Refuse(why, Format(L"the picture is %d x %d, too large", width, height));
    p.width = width;
    p.height = height;
    p.profile = s.profile;
    p.level = s.level;
    s.bytes.assign(nal.data, nal.data + nal.size);
    sps_ = std::move(s);
    picture_ = p;
    return true;
}

bool Stream::TakePps(const Nal &nal, std::wstring *why) {
    std::vector<uint8_t> rbsp;
    bool cut = false;
    if (sps_.bytes.empty()) return Refuse(why, L"a picture parameter set comes before the sequence parameter set");
    if (nal.size > kMaxParameterSetBytes || !Unescape(nal, kMaxParameterSetBytes, &rbsp, &cut) || cut)
        return Refuse(why, L"a picture parameter set is malformed");
    Bits b(rbsp.data(), rbsp.size());
    Pps s;
    const uint32_t id = b.Ue(), spsId = b.Ue();
    if (b.bad() || id > 255 || spsId != (uint32_t)sps_.id) return Refuse(why, L"a picture parameter set is malformed");
    s.id = (int)id;
    for (const Pps &known : pps_) {
        if (known.id != s.id) continue;
        if (known.bytes.size() != nal.size || memcmp(known.bytes.data(), nal.data, nal.size))
            return Refuse(why, L"a picture parameter set changes");
        return true;
    }
    if (pps_.size() >= kMaxPps) return Refuse(why, L"too many picture parameter sets");
    const bool baseline = sps_.profile == 66;
    s.cabac = b.Flag();
    s.bottomFieldPicOrder = b.Flag();
    if (b.Ue() != 0) return Refuse(why, L"slice groups are not taken");
    const uint32_t l0 = b.Ue(), l1 = b.Ue();
    if (l0 > 31 || l1 > 31) return Refuse(why, L"a picture parameter set is malformed");
    s.refIdxL0 = (int)l0 + 1;
    s.refIdxL1 = (int)l1 + 1;
    s.weightedPred = b.Flag();
    s.weightedBipred = (int)b.U(2);
    const int32_t qp = b.Se(), qs = b.Se(), chroma = b.Se();
    if (s.weightedBipred > 2 || qp < -26 || qp > 25 || qs < -26 || qs > 25 || chroma < -12 || chroma > 12)
        return Refuse(why, L"a picture parameter set is malformed");
    s.initQp = 26 + qp;
    s.deblockingControl = b.Flag();
    b.U(1);  // constrained_intra_pred_flag
    if (b.Flag()) return Refuse(why, L"redundant pictures are not taken");
    if (baseline && (s.cabac || s.weightedPred || s.weightedBipred))
        return Refuse(why, L"a Baseline picture parameter set uses Main profile tools");
    if (!b.bad() && b.MoreRbspData()) {
        if (sps_.profile != 100) return Refuse(why, L"a picture parameter set uses High profile tools");
        s.transform8x8 = b.Flag();
        if (b.Flag()) {  // pic_scaling_matrix_present_flag
            for (int i = 0; i < 6 + 2 * (int)s.transform8x8; ++i)
                if (b.Flag() && !ScalingList(b, i < 6 ? 16 : 64)) return Refuse(why, L"a scaling list is malformed");
        }
        const int32_t second = b.Se();
        if (second < -12 || second > 12) return Refuse(why, L"a picture parameter set is malformed");
    }
    if (!b.Trailing()) return Refuse(why, L"a picture parameter set is malformed");
    s.bytes.assign(nal.data, nal.data + nal.size);
    pps_.push_back(std::move(s));
    return true;
}

bool Stream::ParameterSets(const std::vector<Nal> &nals, std::wstring *why) {
    for (const Nal &nal : nals) {
        if (nal.size < 2 || (nal.data[0] & 0x80)) return Refuse(why, L"a NAL unit is malformed");
        const int type = nal.data[0] & 0x1F;
        if (type == kSpsType || type == kPpsType) {
            if (!(nal.data[0] & 0x60)) return Refuse(why, L"a parameter set is not marked as a reference");
            if (!(type == kSpsType ? TakeSps(nal, why) : TakePps(nal, why))) return false;
        } else if (type != kSei && type != kDelimiter) {
            return Refuse(why, Format(L"NAL unit type %d before the first picture", type));
        }
    }
    return true;
}

bool Stream::AccessUnit(const std::vector<Nal> &nals, std::vector<uint8_t> *out, bool *idr, bool *intra,
                        std::wstring *why) {
    const size_t outStart = out->size();
    auto refuse = [&](const std::wstring &text) {
        out->resize(outStart);
        return Refuse(why, text);
    };
    SliceId first;
    size_t slices = 0;
    uint32_t lastMb = 0;
    *intra = true;
    std::vector<uint8_t> rbsp;
    for (const Nal &nal : nals) {
        if (!nal.size || (nal.data[0] & 0x80)) return refuse(L"a NAL unit is malformed");
        const int refIdc = (nal.data[0] >> 5) & 3, type = nal.data[0] & 0x1F;
        if (slicesOnly_ && type != kSlice && type != kIdr) return refuse(Format(L"NAL unit type %d where only slices may be", type));
        // End of sequence and end of stream are a header alone.
        if (type == kEndOfSequence || type == kEndOfStream) continue;
        if (nal.size < 2) return refuse(L"a NAL unit is malformed");
        if (type == kSpsType || type == kPpsType) {
            std::wstring problem;
            const bool ok = refIdc && (type == kSpsType ? TakeSps(nal, &problem) : TakePps(nal, &problem));
            if (!ok) return refuse(problem.empty() ? L"a parameter set is malformed" : problem);
            continue;
        }
        if (type == kSei || type == kDelimiter || type == kFiller) continue;  // not needed to decode, and not kept
        if (type != kSlice && type != kIdr) return refuse(Format(L"NAL unit type %d is not taken", type));
        if (sps_.bytes.empty() || pps_.empty()) return refuse(L"a slice comes before the parameter sets");
        if (++slices > kMaxSlices) return refuse(L"a picture has too many slices");
        bool cut = false;
        if (!ClearOfForbiddenSequences(nal) || !Unescape(nal, kMaxSliceHeaderBytes, &rbsp, &cut))
            return refuse(L"a slice holds a sequence H.264 forbids");

        Bits b(rbsp.data(), rbsp.size());
        SliceId id;
        id.idr = type == kIdr;
        id.reference = refIdc != 0;
        if (id.idr && !id.reference) return refuse(L"an IDR slice is not a reference");
        const int picMbs = sps_.widthMbs * sps_.heightMbs;
        const uint32_t firstMb = b.Ue(), sliceType = b.Ue(), ppsId = b.Ue();
        if (b.bad() || firstMb >= (uint32_t)picMbs || sliceType > 9 || ppsId > 255)
            return refuse(L"a slice header is malformed");
        if (slices == 1 ? firstMb != 0 : firstMb <= lastMb) return refuse(L"a picture's slices are out of order");
        lastMb = firstMb;
        const int kind = (int)(sliceType % 5);  // 0 P, 1 B, 2 I, 3 SP, 4 SI
        if (kind > 2) return refuse(L"SP and SI slices are not taken");
        if (kind == 1 && sps_.profile == 66) return refuse(L"a Baseline stream has a B slice");
        if (id.idr && kind != 2) return refuse(L"an IDR picture has a slice that is not intra");
        if (kind != 2) *intra = false;
        const Pps *pps = nullptr;
        for (const Pps &p : pps_)
            if ((uint32_t)p.id == ppsId) pps = &p;
        if (!pps) return refuse(L"a slice names a picture parameter set it was not given");
        id.pps = pps->id;
        id.frameNum = b.U(sps_.log2MaxFrameNum);
        if (id.idr) {
            id.idrPicId = b.Ue();
            if (id.idrPicId > 65535) return refuse(L"a slice header is malformed");
            if (id.frameNum != 0) return refuse(L"an IDR picture's frame number is not 0");
        }
        if (sps_.pocType == 0) {
            id.pocLsb = b.U(sps_.log2MaxPocLsb);
            if (pps->bottomFieldPicOrder) id.pocBottom = b.Se();
        } else if (sps_.pocType == 1 && !sps_.deltaPicOrderAlwaysZero) {
            id.poc0 = b.Se();
            if (pps->bottomFieldPicOrder) id.poc1 = b.Se();
        }
        int l0 = pps->refIdxL0, l1 = pps->refIdxL1;
        if (kind == 1) b.U(1);  // direct_spatial_mv_pred_flag
        if (kind != 2) {
            if (b.Flag()) {  // num_ref_idx_active_override_flag
                // num_ref_idx_l0/l1_active_minus1, compared as they are read: the largest do not fit in an int.
                const uint32_t list0 = b.Ue(), list1 = kind == 1 ? b.Ue() : 0;
                if (list0 > 15 || list1 > 15) return refuse(L"a slice refers to too many pictures");
                l0 = (int)list0 + 1;
                if (kind == 1) l1 = (int)list1 + 1;
            }
            // A frame refers to at most 16 pictures in each list.
            if (l0 > 16 || (kind == 1 && l1 > 16)) return refuse(L"a slice refers to too many pictures");
        }
        const uint32_t maxPicNum = 1u << sps_.log2MaxFrameNum;
        auto modifications = [&](int count) {
            if (!b.Flag()) return true;  // ref_pic_list_modification_flag
            for (int n = 0;; ++n) {
                const uint32_t idc = b.Ue();
                if (b.bad() || idc > 3 || n > count) return false;
                if (idc == 3) return true;
                if (b.Ue() >= maxPicNum) return false;  // abs_diff_pic_num_minus1 or long_term_pic_num
            }
        };
        if (kind != 2 && !modifications(l0)) return refuse(L"a slice's reference list changes are malformed");
        if (kind == 1 && !modifications(l1)) return refuse(L"a slice's reference list changes are malformed");
        if ((pps->weightedPred && kind == 0) || (pps->weightedBipred == 1 && kind == 1)) {
            if (b.Ue() > 7 || b.Ue() > 7) return refuse(L"a slice's weights are malformed");
            auto table = [&](int count) {
                for (int i = 0; i < count && !b.bad(); ++i) {
                    if (b.Flag()) {
                        const int32_t w = b.Se(), o = b.Se();
                        if (w < -128 || w > 127 || o < -128 || o > 127) return false;
                    }
                    if (b.Flag()) {
                        for (int c = 0; c < 2; ++c) {
                            const int32_t w = b.Se(), o = b.Se();
                            if (w < -128 || w > 127 || o < -128 || o > 127) return false;
                        }
                    }
                }
                return !b.bad();
            };
            if (!table(l0) || (kind == 1 && !table(l1))) return refuse(L"a slice's weights are malformed");
        }
        if (id.reference) {
            if (id.idr) {
                b.U(1), b.U(1);  // no_output_of_prior_pics_flag, long_term_reference_flag
            } else if (b.Flag()) {  // adaptive_ref_pic_marking_mode_flag
                const uint32_t refs = (uint32_t)std::max(sps_.maxRefFrames, 1);
                for (int n = 0;; ++n) {
                    const uint32_t op = b.Ue();
                    if (b.bad() || op > 6 || n > 66) return refuse(L"a slice's reference marking is malformed");
                    if (op == 0) break;
                    bool ok = true;
                    if (op == 1 || op == 3) ok = b.Ue() < maxPicNum;
                    if (op == 2) ok = b.Ue() < maxPicNum;
                    if (op == 3 || op == 6) ok = ok && b.Ue() < refs;
                    if (op == 4) ok = b.Ue() <= refs;
                    if (!ok) return refuse(L"a slice's reference marking is malformed");
                }
            }
        }
        if (pps->cabac && kind != 2 && b.Ue() > 2) return refuse(L"a slice header is malformed");
        const int64_t qp = (int64_t)pps->initQp + b.Se();
        if (qp < 0 || qp > 51) return refuse(L"a slice's quantiser is out of range");
        if (pps->deblockingControl) {
            const uint32_t filter = b.Ue();
            if (filter > 2) return refuse(L"a slice header is malformed");
            if (filter != 1) {
                const int32_t alpha = b.Se(), beta = b.Se();
                if (alpha < -6 || alpha > 6 || beta < -6 || beta > 6) return refuse(L"a slice header is malformed");
            }
        }
        // CABAC slice data starts byte-aligned, after one bits.
        if (pps->cabac)
            while (!b.bad() && (b.position() & 7))
                if (!b.Flag()) return refuse(L"a slice header is malformed");
        // The header must have ended inside what was unescaped, with slice data after it.
        if (b.bad() || (!cut && b.position() >= rbsp.size() * 8)) return refuse(L"a slice header is malformed");
        if (slices == 1) first = id;
        else if (!(id == first)) return refuse(L"a picture's slices disagree about the picture");
        Put32(out, nal.size);
        out->insert(out->end(), nal.data, nal.data + nal.size);
    }
    if (!slices) return refuse(L"an access unit has no slice");
    if (!pictures_ && !first.idr) return refuse(L"the first picture is not an IDR picture");
    pictures_ = true;
    *idr = first.idr;
    return true;
}

std::vector<uint8_t> Stream::AvcC() const {
    std::vector<uint8_t> c;
    if (sps_.bytes.size() < 4) return c;
    c.push_back(1);                      // configurationVersion
    c.push_back(sps_.bytes[1]);          // AVCProfileIndication
    c.push_back(sps_.bytes[2]);          // profile_compatibility
    c.push_back(sps_.bytes[3]);          // AVCLevelIndication
    c.push_back(0xFF);                   // lengthSizeMinusOne = 3
    c.push_back(0xE1);                   // one sequence parameter set
    c.push_back((uint8_t)(sps_.bytes.size() >> 8));
    c.push_back((uint8_t)sps_.bytes.size());
    c.insert(c.end(), sps_.bytes.begin(), sps_.bytes.end());
    c.push_back((uint8_t)pps_.size());
    for (const Pps &p : pps_) {
        c.push_back((uint8_t)(p.bytes.size() >> 8));
        c.push_back((uint8_t)p.bytes.size());
        c.insert(c.end(), p.bytes.begin(), p.bytes.end());
    }
    if (sps_.profile == 100) {
        c.push_back(0xFC | 1);  // chroma_format_idc 4:2:0
        c.push_back(0xF8);      // bit_depth_luma_minus8 0
        c.push_back(0xF8);      // bit_depth_chroma_minus8 0
        c.push_back(0);         // no sequence parameter set extensions
    }
    return c;
}

}  // namespace h264
