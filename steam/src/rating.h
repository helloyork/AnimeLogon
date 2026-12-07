// The age rating of a Steam Workshop item (steam/WORKSHOP.md "Age rating"), by the one rule that the
// Steam helper shows items by and the settings app reads a downloaded item by.
#pragma once

#include <algorithm>
#include <iterator>
#include <string>
#include <vector>

#include "animelogon/text.h"

namespace steamhelper {

// Mildest first. The names are the tags items carry.
enum Rating { kEveryone, kQuestionable, kMature, kRatings };
inline constexpr const wchar_t *kRatingNames[kRatings] = {L"Everyone", L"Questionable", L"Mature"};

// An item's age rating: the strictest rating tag it has. Anyone who owns the app can upload an item
// without the settings app's publishing, so an item without a rating tag counts as Mature, and so
// does one with a content descriptor (`described`), whatever its tags say.
inline Rating RatingOf(const std::vector<std::wstring> &tags, bool described) {
    if (described) return kMature;
    int strictest = -1;
    for (const std::wstring &tag : tags)
        for (int r = 0; r < kRatings; ++r)
            if (animelogon::EqualsNoCase(tag, kRatingNames[r])) strictest = std::max(strictest, r);
    return strictest < 0 ? kMature : (Rating)strictest;
}

}  // namespace steamhelper
