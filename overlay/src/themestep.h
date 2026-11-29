// Which theme a component's theme.next or theme.previous shows (overlay.cpp): the installed themes
// in the order themes are chosen from -- the favourites first, in the order they were marked, then
// the rest as the library lists them -- going round.
#pragma once

#include <algorithm>
#include <string>
#include <vector>

namespace themestep {

// The themes in that order: `library` is every installed theme as the library lists them; a
// favourite no longer installed is left out.
inline std::vector<std::wstring> Order(const std::vector<std::wstring> &favorites, const std::vector<std::wstring> &library) {
    std::vector<std::wstring> order;
    auto add = [&](const std::wstring &id) {
        if (std::find(order.begin(), order.end(), id) == order.end()) order.push_back(id);
    };
    for (const std::wstring &id : favorites)
        if (std::find(library.begin(), library.end(), id) != library.end()) add(id);
    for (const std::wstring &id : library) add(id);
    return order;
}

// The theme after `current` in `order` (before it, unless `forward`) that `usable` accepts, passing
// over those it does not; empty when going round comes back to `current` first. A current theme not
// in the order (since removed) is taken as just before its first, or just after its last.
template <class Usable>
std::wstring Next(const std::vector<std::wstring> &order, const std::wstring &current, bool forward, Usable &&usable) {
    const size_t n = order.size();
    if (n == 0) return {};
    const auto at = std::find(order.begin(), order.end(), current);
    size_t i = at != order.end() ? (size_t)(at - order.begin()) : (forward ? n - 1 : 0);
    for (size_t tried = 0; tried < n; ++tried) {
        i = forward ? (i + 1) % n : (i + n - 1) % n;
        if (order[i] == current) return {};
        if (usable(order[i])) return order[i];
    }
    return {};
}

}  // namespace themestep
