#include "inflate.h"

#include <algorithm>

namespace app::inflate {
namespace {

// RFC 1951 3.2.5: what each length and distance code adds to its extra bits.
constexpr uint16_t kLengthBase[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
constexpr uint8_t kLengthExtra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
constexpr uint16_t kDistanceBase[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769,
                                        1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
constexpr uint8_t kDistanceExtra[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
// The order the lengths of the code length codes are given in (3.2.7).
constexpr uint8_t kOrder[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};

}  // namespace

Stream::Stream(const uint8_t *data, size_t size) : data_(data), size_(size) {}

bool Stream::Bits(int n, uint32_t *out) {
    while (bitCount_ < n) {
        if (at_ >= size_) return Fail();
        bitBuffer_ |= (uint32_t)data_[at_++] << bitCount_;
        bitCount_ += 8;
    }
    *out = n ? bitBuffer_ & ((1u << n) - 1) : 0;
    bitBuffer_ = n == 32 ? 0 : bitBuffer_ >> n;
    bitCount_ -= n;
    return true;
}

// Canonical codes from their lengths: how many codes of the longest length are missing (0 for a
// complete set), or -1 for a set that is over-full. The symbols are filled in either way but the last.
int Stream::Build(Table *t, const uint8_t *lengths, int n) {
    t->counts.fill(0);
    for (int i = 0; i < n; ++i) ++t->counts[lengths[i]];
    t->counts[0] = 0;
    int left = 1;
    for (int len = 1; len < 16; ++len) {
        left <<= 1;
        left -= t->counts[len];
        if (left < 0) return -1;
    }
    std::array<uint16_t, 16> offsets{};
    for (int len = 1; len < 15; ++len) offsets[len + 1] = offsets[len] + t->counts[len];
    for (int i = 0; i < n; ++i)
        if (lengths[i]) t->symbols[offsets[lengths[i]]++] = (uint16_t)i;
    return left;
}

// Whether a set built so is one a stream may use: complete, or of a single code (RFC 1951 3.2.7), or with
// `none`, of no code at all.
bool Stream::Usable(const Table &t, int left, bool none) {
    if (left == 0) return true;
    if (left < 0) return false;
    int codes = 0;
    for (int len = 1; len < 16; ++len) codes += t.counts[len];
    return codes == 1 || (none && codes == 0);
}

bool Stream::Decode(const Table &t, int *symbol) {
    int code = 0, first = 0, index = 0;
    for (int len = 1; len < 16; ++len) {
        uint32_t bit = 0;
        if (!Bits(1, &bit)) return false;
        code |= (int)bit;
        const int count = t.counts[len];
        if (code - count < first) {
            *symbol = t.symbols[index + (code - first)];
            return true;
        }
        index += count;
        first += count;
        first <<= 1;
        code <<= 1;
    }
    return Fail();
}

bool Stream::Tables() {
    uint32_t hlit = 0, hdist = 0, hclen = 0;
    if (!Bits(5, &hlit) || !Bits(5, &hdist) || !Bits(4, &hclen)) return false;
    const int literals = (int)hlit + 257, distances = (int)hdist + 1, lengthCodes = (int)hclen + 4;
    if (literals > 286 || distances > 30) return Fail();
    uint8_t lengths[320]{};
    for (int i = 0; i < lengthCodes; ++i) {
        uint32_t v = 0;
        if (!Bits(3, &v)) return false;
        lengths[kOrder[i]] = (uint8_t)v;
    }
    Table codeLengths;
    if (Build(&codeLengths, lengths, 19) != 0) return Fail();
    uint8_t all[320]{};
    for (int i = 0; i < literals + distances;) {
        int symbol = 0;
        if (!Decode(codeLengths, &symbol)) return false;
        if (symbol < 16) {
            all[i++] = (uint8_t)symbol;
            continue;
        }
        uint8_t value = 0;
        uint32_t repeat = 0;
        if (symbol == 16) {
            if (i == 0) return Fail();
            value = all[i - 1];
            if (!Bits(2, &repeat)) return false;
            repeat += 3;
        } else if (symbol == 17) {
            if (!Bits(3, &repeat)) return false;
            repeat += 3;
        } else {
            if (!Bits(7, &repeat)) return false;
            repeat += 11;
        }
        if (i + (int)repeat > literals + distances) return Fail();
        while (repeat--) all[i++] = value;
    }
    // A block must be able to end.
    if (all[256] == 0) return Fail();
    if (!Usable(lengths_, Build(&lengths_, all, literals), false) || !Usable(distances_, Build(&distances_, all + literals, distances), true))
        return Fail();
    return true;
}

bool Stream::Start() {
    started_ = true;
    if (size_ < 2) return Fail();
    const uint8_t cmf = data_[0], flg = data_[1];
    // Deflate with a window of at most 32 KiB, a header that checks, and no preset dictionary.
    if ((cmf & 15) != 8 || (cmf >> 4) > 7 || ((cmf << 8) | flg) % 31 != 0 || (flg & 0x20)) return Fail();
    at_ = 2;
    return true;
}

// The next block's header, and for a stored block its length; false at the end of the last.
bool Stream::Block() {
    if (last_) {
        ended_ = true;
        return false;
    }
    uint32_t final = 0, type = 0;
    if (!Bits(1, &final) || !Bits(2, &type)) return false;
    last_ = final != 0;
    type_ = (int)type;
    if (type == 0) {
        bitBuffer_ = 0;
        bitCount_ = 0;
        if (size_ - at_ < 4) return Fail();
        const uint16_t len = (uint16_t)(data_[at_] | data_[at_ + 1] << 8), nlen = (uint16_t)(data_[at_ + 2] | data_[at_ + 3] << 8);
        at_ += 4;
        if ((uint16_t)~len != nlen) return Fail();
        stored_ = len;
        return true;
    }
    if (type == 1) {
        uint8_t lengths[320];
        std::fill(lengths, lengths + 144, (uint8_t)8);
        std::fill(lengths + 144, lengths + 256, (uint8_t)9);
        std::fill(lengths + 256, lengths + 280, (uint8_t)7);
        std::fill(lengths + 280, lengths + 288, (uint8_t)8);
        std::fill(lengths + 288, lengths + 320, (uint8_t)5);
        Build(&lengths_, lengths, 288);
        Build(&distances_, lengths + 288, 30);
        return true;
    }
    if (type == 2) return Tables();
    return Fail();
}

void Stream::Put(uint8_t b) {
    window_[windowAt_] = b;
    windowAt_ = (windowAt_ + 1) & (window_.size() - 1);
    ++produced_;
}

bool Stream::Read(uint8_t *out, size_t n) {
    if (failed_) return false;
    if (!started_ && !Start()) return false;
    size_t done = 0;
    while (done < n) {
        if (copyLength_) {
            const size_t take = std::min(copyLength_, n - done);
            for (size_t i = 0; i < take; ++i) {
                const uint8_t b = window_[(windowAt_ - copyDistance_) & (window_.size() - 1)];
                Put(b);
                out[done++] = b;
            }
            copyLength_ -= take;
            continue;
        }
        if (type_ == 0 && stored_) {
            const size_t take = std::min({stored_, n - done, size_ - at_});
            if (!take) return Fail();
            for (size_t i = 0; i < take; ++i) {
                Put(data_[at_]);
                out[done++] = data_[at_++];
            }
            stored_ -= take;
            continue;
        }
        if (type_ < 0 || (type_ == 0 && !stored_)) {
            if (ended_ || !Block()) return Fail();
            continue;
        }
        int symbol = 0;
        if (!Decode(lengths_, &symbol)) return false;
        if (symbol < 256) {
            Put((uint8_t)symbol);
            out[done++] = (uint8_t)symbol;
        } else if (symbol == 256) {
            type_ = -1;
        } else {
            symbol -= 257;
            if (symbol >= 29) return Fail();
            uint32_t extra = 0;
            if (!Bits(kLengthExtra[symbol], &extra)) return false;
            const size_t length = kLengthBase[symbol] + extra;
            int d = 0;
            if (!Decode(distances_, &d)) return false;
            if (d >= 30) return Fail();
            if (!Bits(kDistanceExtra[d], &extra)) return false;
            const size_t distance = kDistanceBase[d] + extra;
            if (distance > produced_ || distance > window_.size()) return Fail();
            copyLength_ = length;
            copyDistance_ = distance;
        }
    }
    return true;
}

}  // namespace app::inflate
