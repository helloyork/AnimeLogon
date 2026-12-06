// Who made Steam Workshop items, asked of Steam, for the theme a Wallpaper Engine wallpaper comes in
// as to name its author (theme.h <credit>). Steam's public Web API says who published each item
// (ISteamRemoteStorage/GetPublishedFileDetails, which needs no key), and each publisher's community
// profile says the name they go by there (steamcommunity.com/profiles/<id>/?xml=1). Only the items'
// ids and their publishers' ids are sent, nothing about this PC or the person; what does not answer
// in time leaves the name out, and the import goes on without it.
#pragma once

#include <atomic>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace app::steam_authors {

// The form GetPublishedFileDetails is posted with for these Workshop ids.
std::string DetailsForm(const std::vector<std::wstring> &items);
// What GetPublishedFileDetails answered: for each item it found, the 64-bit Steam id of the account
// that published it, by the item's id.
std::map<std::wstring, std::wstring> ReadPublishers(std::wstring_view json);
// The name a community profile's XML says its owner goes by (<steamID>), on one line and trimmed;
// empty when it says none (a profile that does not exist answers with an <error> instead).
std::wstring ReadProfileName(std::string_view xml);

// For each of `items` (Workshop ids) whose publisher's name Steam gave within `seconds` in all, that
// name, by the item's id. Asks no more once `cancel` is set. Blocks; run it off the window's thread.
std::map<std::wstring, std::wstring> Names(const std::vector<std::wstring> &items, const std::atomic<bool> &cancel,
                                           unsigned seconds = 8);

}  // namespace app::steam_authors
