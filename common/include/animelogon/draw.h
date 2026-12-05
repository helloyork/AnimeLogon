// Drawing at random, the way every random choice in AnimeLogon is made:
//
// - Controlled: the numbers come from a Source with a seed, so the same seed draws the same way on
//   any machine and tests can repeat a draw exactly. Nothing uses the standard library's
//   distributions, whose results differ between implementations.
// - Never the same twice in a row: whenever there are two or more to choose from, the one drawn is
//   never the one drawn last time.
//
// FromBag keeps both rules for a list of items. Its bag and the last item drawn belong in the caller's
// saved state, so that the rules hold across restarts too.
#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace animelogon::draw {

// Random numbers from a seed (splitmix64): the same seed gives the same numbers.
class Source {
public:
    explicit Source(uint64_t seed) : state_(seed) {}
    // Seeded from the system's own random number generator.
    static Source Fresh();

    uint64_t Next();
    // A number from 0 to n - 1, every one as likely (no modulo bias). 0 when n is 0.
    size_t Below(size_t n);

private:
    uint64_t state_;
};

// One of `items`, drawn from a shuffle bag. `bag` holds what is left of the current round, in the
// order it will come: every item comes once a round, each round in a new random order. Items no longer
// in `items` leave the bag, and items new to it join at the next round. Whenever `items` holds two or
// more, the item returned is never `last`, the one drawn the time before -- not even when a round
// ends and a new one begins. Empty when `items` is.
std::wstring FromBag(const std::vector<std::wstring> &items, std::vector<std::wstring> *bag, const std::wstring &last,
                     Source &source);

// What a caller remembers of its draws from several lists, by key -- a theme's id -- for FromBag:
// the item drawn last and what is left of the round. As text, one line a key, "<key>|<last>|<bag>",
// the bag comma-separated; keys and items hold none of '|', ',' or line breaks. Lines out of shape
// are skipped when it is read: losing what was remembered risks only one repeat.
struct Draws {
    std::wstring last;
    std::vector<std::wstring> bag;
};
struct Memory {
    std::map<std::wstring, Draws> keys;

    static constexpr size_t kMaxKeys = 256;
    static constexpr size_t kMaxKey = 64;

    // The next of `items` for `key`, as FromBag draws it, remembered.
    std::wstring Next(const std::wstring &key, const std::vector<std::wstring> &items, Source &source);
    std::wstring Serialize() const;
    static Memory Parse(std::wstring_view text);
};

}  // namespace animelogon::draw
