// MakePolicy (netpolicy.h): the service's half, apart from the reading, so that the service does not
// carry the list of public suffixes the reading checks against.
#include "animelogon/netpolicy.h"

#include <memory>

namespace animelogon::backend::net {
namespace {

expr::Value List(const std::vector<std::wstring> &items) {
    auto t = std::make_shared<expr::Table>();
    for (const std::wstring &s : items) t->list.push_back(expr::Value::String(s));
    return expr::Value::Of(std::move(t));
}

// The patterns of the address the person filled in for the Host module `id`: none while empty.
std::vector<std::wstring> FeedAddress(const expr::Value &store, const std::wstring &id) {
    const expr::Table *t = store.table();
    if (!t) return {};
    const auto it = t->fields.find(id);
    if (it == t->fields.end() || it->second.type() != expr::Value::Type::String) return {};
    netallow::Pattern web, socket;
    if (!netallow::ParseOrigin(it->second.string(), &web, &socket)) return {};
    return {web.Text(), socket.Text()};
}

}  // namespace

expr::Value MakePolicy(const alc::Component &component, const expr::Value &store) {
    std::vector<std::wstring> allow;
    for (const alc::Allow &a : component.network) {
        if (!a.url.empty()) {
            allow.push_back(a.url);
            continue;
        }
        for (const std::wstring &p : FeedAddress(store, a.module)) allow.push_back(p);
    }
    auto policy = std::make_shared<expr::Table>();
    policy->fields[L"allow"] = List(allow);
    return expr::Value::Of(std::move(policy));
}

}  // namespace animelogon::backend::net
