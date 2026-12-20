// The lock screen's link to the service for its components' backends (animelogon/backendwire.h,
// kScreenPipe), open while the screen is up: it says which placements of components with a backend
// are on the screen, sends their buttons' calls, and hears back whether each backend is up, what
// they wrote to their component's store and the answers -- in that order, so a change a call made
// is shown before its button stops showing pending:. The overlay never runs a script: everything
// here is messages and values.
#pragma once

#include <windows.h>

#include <map>
#include <set>
#include <string>
#include <vector>

#include "animelogon/backendlink.h"
#include "animelogon/frontwire.h"
#include "animelogon/skin.h"

class ServiceCalls {
public:
    ~ServiceCalls() { End(); }

    // What the screen shows now: the placements of components that have a backend. Sent again
    // whenever it changes, and when the link comes back.
    void Cover(bool locked, const std::wstring &user, std::vector<animelogon::backend::Instance> instances);
    // A button of `instance` (ComponentLayer's index), placement `caller` of `component`, calls
    // `call`. Its button shows pending: until the answer comes, or kGiveUpMs.
    void Call(size_t instance, const std::wstring &button, const std::wstring &component, const std::wstring &caller,
              const animelogon::skin::Call &call);
    // A frontend script's call of its component's backend (frontwire.h): the answer comes from Take as
    // a Reply whose id is `tag`, the service's own or one made here (unavailable, timeout).
    void CallScript(uint64_t tag, const std::wstring &component, const std::wstring &caller, const std::wstring &function,
                    const std::vector<animelogon::expr::Value> &args);
    // A frontend script of `component` set keys of its Feed and Store (frontwire.h Write): for the
    // service, which checks and keeps them as any write and sends the store back (Store), the
    // script's writes in it or not. Left out while there is no link.
    void Write(const std::wstring &component, const std::vector<animelogon::front::Change> &changes);
    // What arrived since this was last asked, in order: Store (a component's store as it is now),
    // Ready (whether its backend is up), Signal (for its frontend scripts) and the Reply to a script's
    // call (CallScript). Answers to buttons are taken here and change Pending.
    std::vector<animelogon::backend::Message> Take();
    // The instances whose buttons waiting for an answer changed since this was last asked, and those
    // buttons now.
    std::vector<size_t> TakeChanged();
    std::vector<std::wstring> Pending(size_t instance) const;
    // Whether any button waits for an answer.
    bool Waiting() const { return !out_.empty(); }
    // Lets go of the link: the service takes it as the screen going away.
    void End();

    // The longest a button waits for its answer here, beyond the service's own limits.
    static constexpr ULONGLONG kGiveUpMs = 15000;

private:
    struct Out {
        size_t instance = 0;
        std::wstring button, component;
        ULONGLONG since = 0;
    };
    void Connect();
    void Answered(uint64_t id);

    animelogon::backend::Link link_;
    HANDLE pipe_ = nullptr;
    ULONGLONG triedAt_ = 0;
    bool covered_ = false;
    animelogon::backend::Message cover_;
    uint64_t next_ = 0;
    std::map<uint64_t, Out> out_;
    // A script's calls out, by id: its tag, and since when.
    std::map<uint64_t, std::pair<uint64_t, ULONGLONG>> scripted_;
    std::vector<animelogon::backend::Message> unanswered_;  // answers made here, for the next Take
    std::set<size_t> changed_;
};
