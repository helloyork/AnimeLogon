// Writing MP4 boxes (ISO/IEC 14496-12), for the files the settings app writes itself: the MP4 of a
// shared wallpaper (remux.h) and the video.mp4 of a wallpaper whose picture is copied (mp4copy.h).
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace mp4box {

constexpr uint32_t Tag(const char (&s)[5]) {
    return (uint32_t)(uint8_t)s[0] << 24 | (uint32_t)(uint8_t)s[1] << 16 | (uint32_t)(uint8_t)s[2] << 8 |
           (uint32_t)(uint8_t)s[3];
}

inline uint32_t Be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
inline uint64_t Be64(const uint8_t *p) { return (uint64_t)Be32(p) << 32 | Be32(p + 4); }
inline void PutBe32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}
inline void PutBe64(uint8_t *p, uint64_t v) {
    PutBe32(p, (uint32_t)(v >> 32));
    PutBe32(p + 4, (uint32_t)v);
}

// Builds boxes front to back; Open/Close bracket a box, and Close fills in its size.
class Builder {
public:
    std::vector<uint8_t> out;
    void U8(uint32_t v) { out.push_back((uint8_t)v); }
    void U16(uint32_t v) { U8(v >> 8), U8(v); }
    void U24(uint32_t v) { U8(v >> 16), U16(v & 0xFFFF); }
    void U32(uint32_t v) { U16(v >> 16), U16(v & 0xFFFF); }
    void Zeros(size_t n) { out.insert(out.end(), n, 0); }
    void Bytes(const void *p, size_t n) { out.insert(out.end(), (const uint8_t *)p, (const uint8_t *)p + n); }
    size_t Open(const char (&type)[5]) {
        const size_t at = out.size();
        U32(0);
        Bytes(type, 4);
        return at;
    }
    // A full box: version 0 and these flags.
    size_t OpenFull(const char (&type)[5], uint32_t flags) {
        const size_t at = Open(type);
        U32(flags & 0xFFFFFF);
        return at;
    }
    void Close(size_t at) { PutBe32(out.data() + at, (uint32_t)(out.size() - at)); }
};

// The identity transformation matrix of mvhd and tkhd.
constexpr uint32_t kIdentity[9] = {0x00010000u, 0u, 0u, 0u, 0x00010000u, 0u, 0u, 0u, 0x40000000u};

}  // namespace mp4box
