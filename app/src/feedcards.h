// Which components the Component data page (host_feed.cpp) shows a card for, and in what order: those
// that declare <feed> in the library's themes, built-in and imported alike, then the other components
// the service keeps data for.
#pragma once

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "animelogon/alc.h"

#include "library.h"

namespace app::feedcards {

struct Card {
    std::wstring component;
    std::shared_ptr<const animelogon::alc::Component> format2;
};

struct Cards {
    // The components of the library's themes that declare <feed>, in the order of the themes and of
    // each theme's components (a hidden placement counts: its theme's page offers its card too), then
    // those of the other components the service keeps data for that declare it, by name in the app's
    // language.
    std::vector<Card> cards;
    // Each theme's cards in order, for the themes that hold any.
    std::vector<std::pair<std::wstring, std::vector<std::wstring>>> held;
};

// `withData`: the components the service keeps data for (componentdata.h, Request::Op::List). Each
// component is loaded once, whether or not it keeps data.
Cards Of(const Library &library, const std::vector<std::wstring> &withData);

}  // namespace app::feedcards
