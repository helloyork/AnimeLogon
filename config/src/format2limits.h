// How large a format 2 component may be once it is staged: component.alc, the .alc files it imports, its assets and
// modules as they came, and beside them every bitmap and sound decoded from them, which can be hundreds of times as
// large as what they were decoded from. Counted by one rule by whoever stages one (staging.cpp), which stops before
// it writes the file that would be too much, and by the elevated helper, which reads what was staged again (store.cpp).
#pragma once

#include <cstddef>
#include <cstdint>

#include "animelogon/package.h"

namespace format2 {

struct Limits {
    size_t files = 1024;                     // beside component.alc
    uint64_t bytes = 512ull * 1024 * 1024;   // component.alc among them
    // All the format 2 components of one theme package together, likewise counted.
    uint64_t package = animelogon::package::kMaxDecodedComponentBytes;
};

enum class Over { Nothing, Files, Bytes, Package };

// One component being counted, after `before` bytes of the same package's components.
class Size {
public:
    explicit Size(const Limits &limits = {}, uint64_t before = 0) : limits_(limits), before_(before) {}

    // Counts component.alc; false when it is too much.
    bool AddAlc(uint64_t bytes) { return Fits(files_, bytes); }
    // Counts a file beside it, likewise.
    bool AddFile(uint64_t bytes) { return Fits(files_ + 1, bytes); }

    uint64_t bytes() const { return bytes_; }
    // Which limit was passed, once either has said false.
    Over over() const { return over_; }
    const Limits &limits() const { return limits_; }

private:
    bool Fits(size_t files, uint64_t more) {
        if (over_ != Over::Nothing) return false;
        if (files > limits_.files) over_ = Over::Files;
        else if (more > limits_.bytes || bytes_ > limits_.bytes - more) over_ = Over::Bytes;
        else if (before_ > limits_.package || more > limits_.package - before_ || bytes_ > limits_.package - before_ - more) over_ = Over::Package;
        else files_ = files, bytes_ += more;
        return over_ == Over::Nothing;
    }

    Limits limits_;
    uint64_t before_;
    size_t files_ = 0;
    uint64_t bytes_ = 0;
    Over over_ = Over::Nothing;
};

}  // namespace format2
