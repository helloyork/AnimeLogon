// How often something that ended by itself is started again: three times within a minute, and then not until
// the first of those is a minute ago. What fails as soon as it runs would otherwise be started without end.
#pragma once

#include <algorithm>
#include <cstdint>
#include <iterator>

namespace app {

class Restarts {
public:
    static constexpr int kMost = 3;
    static constexpr uint64_t kWithin = 60000;

    // It ended at `now`, in milliseconds that only go up: whether it is started again, which is then counted.
    bool Again(uint64_t now) {
        if (count_ == kMost) {
            if (now - at_[0] < kWithin) return false;
            std::copy(std::begin(at_) + 1, std::end(at_), std::begin(at_));
            --count_;
        }
        at_[count_++] = now;
        return true;
    }

private:
    uint64_t at_[kMost]{};  // oldest first
    int count_ = 0;
};

}  // namespace app
