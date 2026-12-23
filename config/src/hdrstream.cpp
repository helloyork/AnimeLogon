#include "hdrstream.h"

#include <cstring>

#include "animelogon/text.h"

using animelogon::Format;

namespace hdrstream {
namespace {

bool Refuse(std::wstring *why, const std::wstring &text) {
    if (why) *why = text;
    return false;
}

// H.273 codes an HDR wallpaper's colours may have.
constexpr uint32_t kBt2020 = 9, kPq = 16, kHlg = 18;

}  // namespace

uint32_t Bits::F(int n) {
    uint32_t v = 0;
    for (int i = 0; i < n; ++i) {
        if (at_ >= size_ * 8) {
            bad_ = true;
            return 0;
        }
        v = (v << 1) | ((d_[at_ >> 3] >> (7 - (at_ & 7))) & 1);
        ++at_;
    }
    return v;
}

bool ReadLeb128(const uint8_t *data, size_t size, uint64_t *value, size_t *bytes) {
    uint64_t v = 0;
    for (size_t i = 0; i < 8 && i < size; ++i) {
        v |= (uint64_t)(data[i] & 0x7F) << (7 * i);
        if (!(data[i] & 0x80)) {
            if (v > 0xFFFFFFFFull) return false;
            *value = v;
            *bytes = i + 1;
            return true;
        }
    }
    return false;
}

void PutLeb128(uint64_t value, std::vector<uint8_t> *out) {
    do {
        uint8_t b = value & 0x7F;
        value >>= 7;
        if (value) b |= 0x80;
        out->push_back(b);
    } while (value);
}

namespace av1 {

bool Split(const uint8_t *data, size_t size, bool sized, std::vector<Obu> *obus, std::wstring *why) {
    obus->clear();
    size_t at = 0;
    if (!size) return Refuse(why, L"an empty temporal unit");
    while (at < size) {
        // An OBU may be two bytes long, and a sample tens of megabytes: without this, what is kept of each OBU
        // would come to many times the sample, in the elevated helper too.
        if (obus->size() >= kMaxObus) return Refuse(why, L"a temporal unit of more OBUs than any has");
        const uint8_t h = data[at];
        Obu o;
        o.type = (h >> 3) & 0xF;
        o.extension = (h >> 2) & 1;
        const bool hasSize = (h >> 1) & 1;
        if (h & 0x80) return Refuse(why, L"an OBU's forbidden bit is set");
        if (h & 1) return Refuse(why, L"an OBU's reserved bit is set");
        size_t p = at + 1;
        if (o.extension) {
            if (p >= size) return Refuse(why, L"an OBU ends in its header");
            o.extensionByte = data[p++];
            if (o.extensionByte & 7) return Refuse(why, L"an OBU extension's reserved bits are set");
        }
        if (hasSize) {
            uint64_t n = 0;
            size_t lebBytes = 0;
            if (!ReadLeb128(data + p, size - p, &n, &lebBytes)) return Refuse(why, L"an OBU's length cannot be read");
            p += lebBytes;
            if (n > size - p) return Refuse(why, L"an OBU runs past the end of its sample");
            o.payloadBytes = (size_t)n;
        } else {
            if (sized) return Refuse(why, L"an OBU does not say how long it is");
            o.payloadBytes = size - p;
        }
        o.payload = data + p;
        at = p + o.payloadBytes;
        obus->push_back(o);
    }
    return true;
}

bool SetMaxFrameSize(std::vector<uint8_t> *obu, uint32_t width, uint32_t height) {
    std::vector<Obu> obus;
    SequenceHeader s;
    std::wstring ignored;
    if (!Split(obu->data(), obu->size(), true, &obus, &ignored) || obus.size() != 1 || obus[0].type != kSequenceHeader ||
        !ParseSequenceHeader(obus[0].payload, obus[0].payloadBytes, &s, &ignored))
        return false;
    if (!width || !height || width > s.maxWidth || height > s.maxHeight) return false;
    uint8_t *payload = obu->data() + (obus[0].payload - obu->data());
    const auto put = [&](size_t at, int bits, uint32_t value) {
        for (int i = 0; i < bits; ++i, ++at) {
            const uint8_t mask = (uint8_t)(0x80 >> (at & 7));
            if ((value >> (bits - 1 - i)) & 1) payload[at >> 3] |= mask;
            else payload[at >> 3] &= (uint8_t)~mask;
        }
    };
    put(s.maxSizeAt, s.widthBits, width - 1);
    put(s.maxSizeAt + s.widthBits, s.heightBits, height - 1);
    return true;
}

void Append(const Obu &o, std::vector<uint8_t> *out) {
    out->push_back((uint8_t)((o.type << 3) | (o.extension ? 4 : 0) | 2));
    if (o.extension) out->push_back(o.extensionByte);
    PutLeb128(o.payloadBytes, out);
    out->insert(out->end(), o.payload, o.payload + o.payloadBytes);
}

bool ParseSequenceHeader(const uint8_t *payload, size_t size, SequenceHeader *s, std::wstring *why) {
    Bits b(payload, size);
    SequenceHeader q;
    q.profile = b.F(3);
    q.stillPicture = b.F(1);
    q.reducedStill = b.F(1);
    if (q.reducedStill) {
        q.level = b.F(5);
    } else {
        bool decoderModel = false;
        uint32_t delayBits = 0;
        if (b.F(1)) {  // timing_info_present_flag
            b.F(32), b.F(32);
            if (b.F(1)) {  // equal_picture_interval: num_ticks_per_picture_minus_1, uvlc
                int zeros = 0;
                while (!b.Bad() && !b.F(1))
                    if (++zeros >= 32) return Refuse(why, L"the sequence header's timing cannot be read");
                b.F(zeros);
            }
            decoderModel = b.F(1);
            if (decoderModel) {
                delayBits = b.F(5) + 1;
                b.F(32);
                b.F(5), b.F(5);
            }
        }
        const bool displayDelay = b.F(1);
        const uint32_t points = b.F(5) + 1;
        for (uint32_t i = 0; i < points && !b.Bad(); ++i) {
            b.F(12);  // operating_point_idc
            const uint32_t level = b.F(5);
            const uint32_t tier = level > 7 ? b.F(1) : 0;
            if (i == 0) q.level = level, q.tier = tier;
            if (decoderModel && b.F(1)) b.F((int)delayBits), b.F((int)delayBits), b.F(1);
            if (displayDelay && b.F(1)) b.F(4);
        }
    }
    const int widthBits = (int)b.F(4) + 1, heightBits = (int)b.F(4) + 1;
    q.widthBits = widthBits;
    q.heightBits = heightBits;
    q.maxSizeAt = b.Position();
    q.maxWidth = b.F(widthBits) + 1;
    q.maxHeight = b.F(heightBits) + 1;
    if (!q.reducedStill && b.F(1)) b.F(4), b.F(3);  // frame_id_numbers_present_flag
    b.F(1), b.F(1), b.F(1);                          // 128x128 superblocks, filter intra, intra edge filter
    if (!q.reducedStill) {
        b.F(1), b.F(1), b.F(1), b.F(1);  // interintra, masked compound, warped motion, dual filter
        const bool orderHint = b.F(1);
        if (orderHint) b.F(1), b.F(1);
        uint32_t screen = 2;
        if (!b.F(1)) screen = b.F(1);  // seq_choose_screen_content_tools
        if (screen > 0 && !b.F(1)) b.F(1);
        if (orderHint) b.F(3);
    }
    b.F(1), b.F(1), b.F(1);  // superres, cdef, restoration
    // color_config()
    const bool high = b.F(1);
    if (q.profile == 2 && high) q.bitDepth = b.F(1) ? 12 : 10;
    else q.bitDepth = high ? 10 : 8;
    q.monochrome = q.profile == 1 ? false : b.F(1);
    q.colourDescription = b.F(1);
    if (q.colourDescription) {
        q.primaries = b.F(8);
        q.transfer = b.F(8);
        q.matrix = b.F(8);
    }
    if (q.monochrome) {
        q.fullRange = b.F(1);
        q.subsamplingX = q.subsamplingY = true;
    } else if (q.primaries == 1 && q.transfer == 13 && q.matrix == 0) {
        q.fullRange = true;
    } else {
        q.fullRange = b.F(1);
        if (q.profile == 0) q.subsamplingX = q.subsamplingY = true;
        else if (q.profile == 2) {
            if (q.bitDepth == 12) {
                q.subsamplingX = b.F(1);
                q.subsamplingY = q.subsamplingX ? (bool)b.F(1) : false;
            } else {
                q.subsamplingX = true;
            }
        }
        if (q.subsamplingX && q.subsamplingY) q.chromaSamplePosition = b.F(2);
    }
    b.F(1);  // separate_uv_delta_q
    b.F(1);  // film_grain_params_present
    if (b.Bad()) return Refuse(why, L"the sequence header ends early");
    *s = q;
    return true;
}

bool TenBit420(const SequenceHeader &s) { return s.profile == 0 && s.bitDepth == 10 && !s.monochrome && s.subsamplingX && s.subsamplingY; }

bool Acceptable(const SequenceHeader &s, std::wstring *why) {
    if (!TenBit420(s))
        return Refuse(why, Format(L"the AV1 picture is not of profile 0, 10 bits and 4:2:0 (profile %u, %u bits)", s.profile, s.bitDepth));
    if (s.stillPicture || s.reducedStill) return Refuse(why, L"the AV1 stream is a still picture");
    if (s.colourDescription && (s.primaries != kBt2020 || s.matrix != kBt2020 || (s.transfer != kPq && s.transfer != kHlg)))
        return Refuse(why, Format(L"the AV1 picture's colours are not BT.2020 with PQ or HLG (%u, %u, %u)", s.primaries, s.transfer, s.matrix));
    return true;
}

bool ShownKeyFrame(const SequenceHeader &s, const Obu &frame) {
    if (frame.type != kFrameHeader && frame.type != kFrame) return false;
    if (s.reducedStill) return true;
    Bits b(frame.payload, frame.payloadBytes);
    if (b.F(1)) return false;  // show_existing_frame
    const uint32_t type = b.F(2);
    const bool show = b.F(1);
    return !b.Bad() && type == 0 && show;
}

std::vector<uint8_t> ConfigRecord(const SequenceHeader &s, const std::vector<uint8_t> &sequenceObu) {
    std::vector<uint8_t> out;
    out.push_back(0x81);  // marker, version 1
    out.push_back((uint8_t)((s.profile << 5) | (s.level & 0x1F)));
    out.push_back((uint8_t)((s.tier << 7) | ((s.bitDepth > 8) << 6) | ((s.bitDepth == 12) << 5) | (s.monochrome << 4) |
                            (s.subsamplingX << 3) | (s.subsamplingY << 2) | (s.chromaSamplePosition & 3)));
    out.push_back(0);  // no initial presentation delay
    out.insert(out.end(), sequenceObu.begin(), sequenceObu.end());
    return out;
}

bool CheckSample(const uint8_t *data, size_t size, const SequenceHeader &s, const std::vector<uint8_t> &sequenceObu, bool *key,
                 std::wstring *why) {
    std::vector<Obu> obus;
    if (!Split(data, size, true, &obus, why)) return false;
    bool framed = false, startsWithSequence = false, firstKey = false;
    for (size_t i = 0; i < obus.size(); ++i) {
        const Obu &o = obus[i];
        switch (o.type) {
        case kSequenceHeader: {
            std::vector<uint8_t> written;
            Append(o, &written);
            if (written != sequenceObu) return Refuse(why, L"a sequence header differs from the one the file starts with");
            if (i == 0) startsWithSequence = true;
            break;
        }
        case kFrameHeader:
        case kFrame:
            if (!framed) firstKey = ShownKeyFrame(s, o);
            framed = true;
            break;
        case kTileGroup:
        case kMetadata:
        case kRedundantFrameHeader:
            break;
        default:
            return Refuse(why, Format(L"an OBU of type %u has no place in a sample", (unsigned)o.type));
        }
    }
    if (!framed) return Refuse(why, L"a sample holds no frame");
    *key = startsWithSequence && firstKey;
    return true;
}

}  // namespace av1

namespace vp9 {

bool ParseFrame(const uint8_t *data, size_t size, Frame *f, std::wstring *why) {
    Bits b(data, size);
    Frame q;
    if (b.F(2) != 2) return Refuse(why, L"a VP9 frame has no frame marker");
    const uint32_t low = b.F(1), high = b.F(1);
    q.profile = (high << 1) | low;
    if (q.profile == 3 && b.F(1)) return Refuse(why, L"a VP9 frame's reserved bit is set");
    q.showExisting = b.F(1);
    if (q.showExisting) {
        b.F(3);
        if (b.Bad()) return Refuse(why, L"a VP9 frame ends early");
        *f = q;
        return true;
    }
    q.key = b.F(1) == 0;
    q.show = b.F(1);
    const bool errorResilient = b.F(1);
    auto colourAndSize = [&]() {
        if (b.F(8) != 0x49 || b.F(8) != 0x83 || b.F(8) != 0x42) return Refuse(why, L"a VP9 frame has no sync code");
        q.bitDepth = q.profile >= 2 ? (b.F(1) ? 12 : 10) : 8;
        q.colourSpace = b.F(3);
        if (q.colourSpace != kRgb) {
            q.fullRange = b.F(1);
            if (q.profile == 1 || q.profile == 3) {
                q.subsamplingX = b.F(1);
                q.subsamplingY = b.F(1);
                if (b.F(1)) return Refuse(why, L"a VP9 frame's reserved bit is set");
            }
        } else {
            q.fullRange = true;
            q.subsamplingX = q.subsamplingY = false;
        }
        q.described = true;
        return true;
    };
    if (q.key) {
        if (!colourAndSize()) return false;
        q.width = b.F(16) + 1;
        q.height = b.F(16) + 1;
    } else {
        q.intraOnly = q.show ? false : (bool)b.F(1);
        if (!errorResilient) b.F(2);
        if (q.intraOnly) {
            if (q.profile > 0) {
                if (!colourAndSize()) return false;
            } else if (b.F(8) != 0x49 || b.F(8) != 0x83 || b.F(8) != 0x42) {
                return Refuse(why, L"a VP9 frame has no sync code");
            }
            b.F(8);  // refresh_frame_flags
            q.width = b.F(16) + 1;
            q.height = b.F(16) + 1;
        }
    }
    if (b.Bad()) return Refuse(why, L"a VP9 frame ends early");
    *f = q;
    return true;
}

bool TenBit420(const Frame &f) { return f.profile == 2 && f.bitDepth == 10 && f.subsamplingX && f.subsamplingY; }

bool SplitSuperframe(const uint8_t *data, size_t size, std::vector<std::pair<const uint8_t *, size_t>> *frames, std::wstring *why) {
    frames->clear();
    if (!size) return Refuse(why, L"an empty sample");
    const uint8_t last = data[size - 1];
    if ((last & 0xE0) != 0xC0) {
        frames->push_back({data, size});
        return true;
    }
    const size_t count = (last & 7) + 1, magnitude = ((last >> 3) & 3) + 1, index = 2 + magnitude * count;
    if (index > size || data[size - index] != last) return Refuse(why, L"a VP9 superframe's index is malformed");
    size_t at = 0;
    const uint8_t *sizes = data + size - index + 1;
    for (size_t i = 0; i < count; ++i) {
        size_t n = 0;
        for (size_t k = 0; k < magnitude; ++k) n |= (size_t)sizes[i * magnitude + k] << (8 * k);
        if (!n || n > size - index - at) return Refuse(why, L"a VP9 superframe's frames do not fit it");
        frames->push_back({data + at, n});
        at += n;
    }
    if (at != size - index) return Refuse(why, L"a VP9 superframe's frames do not fill it");
    return true;
}

std::vector<uint8_t> ConfigRecord(uint32_t level, bool fullRange, uint32_t primaries, uint32_t transfer, uint32_t matrix) {
    // Profile 2, 10 bits, 4:2:0 with chroma between the luma samples (1), no initialisation data.
    return {2, (uint8_t)level, (uint8_t)((10 << 4) | (1 << 1) | (fullRange ? 1 : 0)), (uint8_t)primaries, (uint8_t)transfer, (uint8_t)matrix, 0, 0};
}

namespace {
struct LevelLimit {
    uint32_t level;
    double samplesPerSecond;
    uint64_t pictureSamples;
};
constexpr LevelLimit kLevels[] = {{10, 829440, 36864},           {11, 2764800, 73728},          {20, 4608000, 122880},
                                  {21, 9216000, 245760},         {30, 20736000, 552960},        {31, 36864000, 983040},
                                  {40, 83558400, 2228224},       {41, 160432128, 2228224},      {50, 311951360, 8912896},
                                  {51, 588251136, 8912896},      {52, 1176502272, 8912896},     {60, 1176502272, 35651584},
                                  {61, 2353004544.0, 35651584},  {62, 4706009088.0, 35651584}};
}  // namespace

uint32_t Level(uint32_t width, uint32_t height, double frameRate) {
    const uint64_t picture = (uint64_t)width * height;
    for (const LevelLimit &l : kLevels)
        if (picture <= l.pictureSamples && picture * frameRate <= l.samplesPerSecond) return l.level;
    return 0;
}

bool IsLevel(uint32_t level) {
    if (level == 0) return true;
    for (const LevelLimit &l : kLevels)
        if (l.level == level) return true;
    return false;
}

bool CheckSample(const uint8_t *data, size_t size, uint32_t width, uint32_t height, bool fullRange, bool *key, std::wstring *why) {
    std::vector<std::pair<const uint8_t *, size_t>> frames;
    if (!SplitSuperframe(data, size, &frames, why)) return false;
    for (size_t i = 0; i < frames.size(); ++i) {
        Frame f;
        if (!ParseFrame(frames[i].first, frames[i].second, &f, why)) return false;
        if (f.profile != 2) return Refuse(why, Format(L"a VP9 frame is of profile %u, not 2", f.profile));
        if (f.described && (f.bitDepth != 10 || !f.subsamplingX || !f.subsamplingY || f.colourSpace != kBt2020 || f.fullRange != fullRange))
            return Refuse(why, L"a VP9 frame is not of 10 bits, 4:2:0 and BT.2020 colours as the file says");
        if ((f.key || f.intraOnly) && (f.width != width || f.height != height))
            return Refuse(why, Format(L"a VP9 frame is %ux%u, not %ux%u", f.width, f.height, width, height));
        if (i == 0) *key = f.key;
    }
    return true;
}

}  // namespace vp9

}  // namespace hdrstream
