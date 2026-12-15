// A zlib stream (RFC 1950 around the deflate data of RFC 1951) read a little at a time, for the
// pictures inside files that come from anyone (psdfile.h): what is asked for is produced, and no more,
// so a channel of a picture far larger than memory is read a row at a time.
//
// Everything is checked as it is read: the header, every code table (none over-full or, but for the
// one-code case the format allows, incomplete), every length and distance. A stream that is damaged,
// or ends before what is asked for, makes Read return false from then on; nothing is read past the
// bytes given. The Adler-32 check at the end is not read, since a stream is seldom read to its end.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace app::inflate {

class Stream {
public:
    // `data` must outlive the stream.
    Stream(const uint8_t *data, size_t size);

    // The next `n` bytes of what the stream holds. False when the stream is damaged or holds fewer.
    bool Read(uint8_t *out, size_t n);
    bool failed() const { return failed_; }

private:
    struct Table {
        // counts[n]: how many codes are n bits long; symbols: in the order of their codes.
        std::array<uint16_t, 16> counts{};
        std::array<uint16_t, 320> symbols{};
    };
    bool Start();
    bool Block();
    bool Bits(int n, uint32_t *out);
    bool Decode(const Table &t, int *symbol);
    static int Build(Table *t, const uint8_t *lengths, int n);
    static bool Usable(const Table &t, int left, bool none);
    bool Tables();
    void Put(uint8_t b);
    bool Fail() { failed_ = true; return false; }

    const uint8_t *data_;
    size_t size_, at_ = 0;
    uint32_t bitBuffer_ = 0;
    int bitCount_ = 0;
    bool started_ = false, failed_ = false, last_ = false, ended_ = false;
    int type_ = -1;          // the block being read: 0 stored, 1 fixed codes, 2 its own codes; -1 none
    size_t stored_ = 0;      // bytes left in a stored block
    size_t copyLength_ = 0;  // bytes left of a match being copied
    size_t copyDistance_ = 0;
    Table lengths_, distances_;
    std::array<uint8_t, 32768> window_{};
    size_t windowAt_ = 0, produced_ = 0;
};

}  // namespace app::inflate
