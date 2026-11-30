// The components' own data as the logon screen shows it (animelogon/componentdata.h): each store
// file of a component on the screen whose markup reads store.*, read as the screen comes up and
// again whenever the service changes it while the screen is up. The start-up screen and every
// person's lock screen read the same file: one copy for the whole machine.
#pragma once

#include <windows.h>

#include <map>
#include <set>
#include <string>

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

private:
    struct Seen {
        bool there = false;
        FILETIME written{};
        ULONGLONG size = 0;
        bool given = false;
    };
    std::set<std::wstring> wanted_;
    std::map<std::wstring, Seen> seen_;
    ULONGLONG polledAt_ = 0;
};
