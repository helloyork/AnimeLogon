// The components' own data as the logon screen shows it (animelogon/componentdata.h): each store
// file of a component on the screen whose markup reads store.*, read as the screen comes up and
// again whenever the service changes it while the screen is up. The start-up screen and every
// person's lock screen read the same file: one copy for the whole machine. With it, which of the
// component's secrets are filled in (Secret.<id>), read from its secrets file the same way.
#pragma once

#include <windows.h>

#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>

#include "animelogon/data.h"
#include "animelogon/expr.h"

class StoreFeed {
public:
    // The component `component` (its id) is on the screen and reads its store.
    void Want(const std::wstring &component) { wanted_.insert(component); }
    // The stores that changed since they were last given, by component: each wanted store whose file
    // changed, read at most every half second, or with `now` at once. A store that cannot be read
    // is an empty one, so the component falls back to what it shows without data. True when any
    // changed.
    bool Poll(std::map<std::wstring, animelogon::expr::Value> *changed, bool now = false);
    // The ids of the secrets filled in of each wanted component whose secrets file changed, read
    // when Poll reads: true when any changed.
    bool Secrets(std::map<std::wstring, std::vector<std::wstring>> *changed);

private:
    struct Seen {
        bool there = false;
        FILETIME written{};
        ULONGLONG size = 0;
        bool given = false;
    };
    std::set<std::wstring> wanted_;
    std::map<std::wstring, Seen> seen_, secretsSeen_;
    std::map<std::wstring, std::vector<std::wstring>> secrets_;  // changed since Secrets was asked
    ULONGLONG polledAt_ = 0;
};

// The pictures components' backends made that their stores name ("picture#..." values), as the
// service keeps them (componentdata.h LoadPicture: SYSTEM's files, read with the strict reader of
// canonical bitmaps; no image decoder runs here). Each is read once and kept while its component's
// store names it.
class StorePictures {
public:
    using Map = std::map<std::wstring, animelogon::data::Picture>;
    // Reads the picture `id` of `component`; componentdata::LoadPicture unless another is given.
    using Loader = std::function<bool(const std::wstring &component, uint64_t id, animelogon::data::Picture *out, std::wstring *why)>;
    // The pictures `block`, the store of `component`, names; the same map as last time while they
    // are the same, null when it names none.
    std::shared_ptr<const Map> For(const std::wstring &component, const animelogon::expr::Value &block);
    // Where the pictures are read from instead of the service's files: the parser's development session keeps those of
    // the component it runs in its own folder. Nothing on the logon screen sets it.
    void SetLoader(Loader loader) {
        loader_ = std::move(loader);
        kept_.clear();
    }

private:
    std::map<std::wstring, std::shared_ptr<const Map>> kept_;
    Loader loader_;
};
