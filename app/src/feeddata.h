// The settings app's side of the components' own data (animelogon/componentdata.h): it asks the
// AnimeLogon service for a component's store, writes the Feed page's changes through it, and asks
// which components have one. The service checks every write; nothing here writes the files. A
// sandbox's window (paths.h) has no service: it reads and writes the sandbox's own copy itself, by
// the same rules.
#pragma once

#include <windows.h>

#include <chrono>
#include <map>
#include <memory>
#include <mutex>
#include <string>

#include "animelogon/componentdata.h"

namespace app::feeddata {

// The service's answer to `request`. False, with `why`, when it could not be asked -- no service
// (AnimeLogon is off), or it did not answer in time -- and `reachable` says whether it was there at
// all. An answer that refuses is still an answer: true, with `answer->ok` false.
bool Ask(const animelogon::componentdata::Request &request, animelogon::componentdata::Answer *answer, std::wstring *why,
         bool *reachable = nullptr);

// The stores previews draw with, by component, read through the service at most every few seconds,
// and at once after the Feed page writes one. Safe from any thread.
class Cache {
public:
    // The store of the component installed in `folder` (components.h ComponentDir), or null.
    std::shared_ptr<const animelogon::expr::Value> ForFolder(const std::wstring &folder);
    std::shared_ptr<const animelogon::expr::Value> Get(const std::wstring &component);
    // What the service said the store is now.
    void Put(const std::wstring &component, const animelogon::expr::Value &store);
    void Forget();

private:
    struct Entry {
        std::shared_ptr<const animelogon::expr::Value> store;
        std::chrono::steady_clock::time_point at;
    };
    std::mutex lock_;
    std::map<std::wstring, Entry> entries_;
};

}  // namespace app::feeddata
