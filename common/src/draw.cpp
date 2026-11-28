#include "animelogon/draw.h"

#include <windows.h>
#include <bcrypt.h>

#include <algorithm>

namespace animelogon::draw {

Source Source::Fresh() {
    uint64_t seed = 0;
    if (BCryptGenRandom(nullptr, reinterpret_cast<PUCHAR>(&seed), sizeof(seed), BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) {
        LARGE_INTEGER now{};
        QueryPerformanceCounter(&now);
        seed = (uint64_t)now.QuadPart ^ ((uint64_t)GetCurrentProcessId() << 32);
    }
    return Source(seed);
}

uint64_t Source::Next() {
    uint64_t z = (state_ += 0x9E3779B97F4A7C15ull);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}

size_t Source::Below(size_t n) {
    if (n <= 1) return 0;
    // Numbers past the last whole multiple of n are drawn again, so that every result is as likely.
    const uint64_t limit = UINT64_MAX - UINT64_MAX % n;
    uint64_t v = Next();
    while (v >= limit) v = Next();
    return (size_t)(v % n);
}

std::wstring FromBag(const std::vector<std::wstring> &items, std::vector<std::wstring> *bag, const std::wstring &last,
                     Source &source) {
    if (items.empty()) {
        bag->clear();
        return {};
    }
    // What is left of the round, without items that have gone or come twice.
    std::vector<std::wstring> kept;
    for (const std::wstring &b : *bag)
        if (std::find(items.begin(), items.end(), b) != items.end() && std::find(kept.begin(), kept.end(), b) == kept.end())
            kept.push_back(b);
    *bag = std::move(kept);
    // A saved bag may still hold `last` (state from elsewhere, items that changed): never drawn next,
    // it moves to the back, and when it is all that is left it is dropped and a new round begins.
    if (items.size() > 1 && !bag->empty() && bag->front() == last) {
        if (bag->size() == 1) bag->clear();
        else std::rotate(bag->begin(), bag->begin() + 1, bag->end());
    }
    if (bag->empty()) {
        // A new round, in a random order (Fisher-Yates), that does not begin with `last`.
        std::vector<std::wstring> round;
        for (const std::wstring &i : items)
            if (std::find(round.begin(), round.end(), i) == round.end()) round.push_back(i);
        for (size_t i = round.size(); i > 1; --i) std::swap(round[i - 1], round[source.Below(i)]);
        if (round.size() > 1 && round.front() == last) std::swap(round[0], round[1 + source.Below(round.size() - 1)]);
        *bag = std::move(round);
    }
    const std::wstring drawn = bag->front();
    bag->erase(bag->begin());
    return drawn;
}

}  // namespace animelogon::draw
