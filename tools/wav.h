// A WAV file's sound, for the tools that show what follows it.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

// 16-bit PCM or 32-bit float, at any rate, its channels mixed into one.
inline bool ReadWav(const wchar_t *path, std::vector<float> *mono, float *rateOut) {
    std::ifstream in(path, std::ios::binary);
    const std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (bytes.size() < 12 || bytes.compare(0, 4, "RIFF") || bytes.compare(8, 4, "WAVE")) return false;
    auto u16 = [&](size_t at) { return (unsigned)(unsigned char)bytes[at] | (unsigned)(unsigned char)bytes[at + 1] << 8; };
    auto u32 = [&](size_t at) { return u16(at) | u16(at + 2) << 16; };
    unsigned format = 0, channels = 0, rate = 0, bits = 0;
    size_t data = 0, length = 0;
    for (size_t at = 12; at + 8 <= bytes.size();) {
        const size_t size = u32(at + 4);
        if (!bytes.compare(at, 4, "fmt ") && size >= 16) {
            format = u16(at + 8);
            channels = u16(at + 10);
            rate = u32(at + 12);
            bits = u16(at + 22);
            if (format == 0xFFFE && size >= 40) format = u16(at + 32);  // WAVE_FORMAT_EXTENSIBLE: its sub-format
        } else if (!bytes.compare(at, 4, "data")) {
            data = at + 8;
            length = std::min(size, bytes.size() - data);
        }
        at += 8 + size + (size & 1);
    }
    const bool pcm = format == 1 && bits == 16, real = format == 3 && bits == 32;
    if (!data || !channels || !rate || (!pcm && !real)) return false;
    const size_t frameBytes = channels * bits / 8, frames = length / frameBytes;
    mono->clear();
    for (size_t f = 0; f < frames; ++f) {
        float sum = 0.0f;
        for (unsigned c = 0; c < channels; ++c) {
            const size_t at = data + f * frameBytes + c * bits / 8;
            if (pcm) sum += (float)(int16_t)u16(at) / 32768.0f;
            else {
                float v = 0.0f;
                std::memcpy(&v, bytes.data() + at, 4);
                sum += v;
            }
        }
        mono->push_back(sum / (float)channels);
    }
    *rateOut = (float)rate;
    return true;
}
