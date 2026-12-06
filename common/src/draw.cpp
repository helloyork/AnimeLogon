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

std::wstring Memory::Next(const std::wstring &key, const std::vector<std::wstring> &items, Source &source) {
    Draws &d = keys[key];
    d.last = FromBag(items, &d.bag, d.last, source);
    return d.last;
}

std::wstring Memory::Serialize() const {
    std::wstring out;
    for (const auto &[key, d] : keys) {
        std::wstring bag;
        for (const std::wstring &b : d.bag) bag += (bag.empty() ? L"" : L",") + b;
        out += key + L"|" + d.last + L"|" + bag + L"\n";
    }
    return out;
}

Memory Memory::Parse(std::wstring_view text) {
    Memory m;
    for (size_t at = 0; at < text.size();) {
        size_t end = text.find(L'\n', at);
        if (end == std::wstring_view::npos) end = text.size();
        std::wstring_view line = text.substr(at, end - at);
        at = end + 1;
        if (!line.empty() && line.back() == L'\r') line.remove_suffix(1);
        const size_t a = line.find(L'|');
        const size_t b = a == std::wstring_view::npos ? a : line.find(L'|', a + 1);
        if (a == 0 || a > kMaxKey || b == std::wstring_view::npos || m.keys.size() >= kMaxKeys) continue;
        Draws d;
        d.last = std::wstring(line.substr(a + 1, b - a - 1));
        const std::wstring_view bag = line.substr(b + 1);
        for (size_t i = 0; i < bag.size();) {
            size_t comma = bag.find(L',', i);
            if (comma == std::wstring_view::npos) comma = bag.size();
            if (comma > i) d.bag.emplace_back(bag.substr(i, comma - i));
            i = comma + 1;
        }
        m.keys[std::wstring(line.substr(0, a))] = std::move(d);
    }
    return m;
}

}  // namespace animelogon::draw
