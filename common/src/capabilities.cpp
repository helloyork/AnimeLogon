#include "animelogon/capabilities.h"

#include <algorithm>
#include <functional>

#include "animelogon/alcrender.h"
#include "animelogon/netallow.h"

namespace animelogon::alc {
namespace {

// Whether the component plays sounds: a <sound>, or a button's sound.
bool Sounds(const std::vector<Node> &nodes) {
    for (const Node &n : nodes) {
        if (n.kind == Node::Kind::Element && (n.name == L"sound" || (n.name == L"button" && n.Find(L"sound")))) return true;
        if (Sounds(n.children) || Sounds(n.otherwise)) return true;
        for (const auto &b : n.branches)
            if (Sounds(b)) return true;
    }
    return false;
}

// What <permissions> declares for `name` (system, media ...): its description as the one detail.
bool Declared(const Component &c, const wchar_t *name, bool has, std::vector<std::wstring> *d) {
    if (!has) return false;
    const auto it = c.permissions.descriptions.find(name);
    if (it != c.permissions.descriptions.end()) d->push_back(it->second);
    return true;
}

using Details = std::vector<std::wstring>;

enum class Where { Internet, Local, ThisComputer, Feed };

// The component's network entries of one kind, as details "<address>\t<label>".
bool NetworkRows(const Component &c, Where where, Details *d) {
    for (const Allow &a : c.network) {
        if (!a.module.empty()) {
            if (where != Where::Feed) continue;
            const FeedModule *m = FindModule(c.feed, a.module);
            d->push_back((m ? m->label : a.module) + L"\t" + a.label);
            continue;
        }
        netallow::Pattern p;
        if (!netallow::ParsePattern(a.url, &p)) continue;
        const Where is = p.loopback ? Where::ThisComputer : p.lan ? Where::Local : Where::Internet;
        if (is == where) d->push_back(a.url + L"\t" + a.label);
    }
    return !d->empty();
}

// One row a capability: its id and whether the component has it. A new kind of thing to list --
// the Feed's modules, the addresses the backend connects to, its namespace -- is one more row, with
// its words under capability.<id> in res/locales.
struct Rule {
    const char *id;
    std::function<bool(const Component &, const Reads &, Details *)> has;
};

const Rule kRules[] = {
    // The signed-in person's own data and what plays, each as <permissions> declares it, with the
    // author's words for why: on their own lock screen alone.
    {"media", [](const Component &c, const Reads &, Details *d) { return Declared(c, L"media", c.permissions.Media(L"read"), d); }},
    {"cover", [](const Component &c, const Reads &, Details *d) { return Declared(c, L"media", c.permissions.Media(L"cover"), d); }},
    {"picture", [](const Component &c, const Reads &, Details *d) { return Declared(c, L"user", c.permissions.picture, d); }},
    {"notifications", [](const Component &c, const Reads &, Details *d) { return Declared(c, L"notifications", c.permissions.notifications, d); }},
    {"calendar", [](const Component &c, const Reads &, Details *d) { return Declared(c, L"calendar", c.permissions.calendar, d); }},
    {"focus", [](const Component &c, const Reads &, Details *d) { return Declared(c, L"focus", c.permissions.focus, d); }},
    {"media_control",
     [](const Component &c, const Reads &, Details *d) {
         const auto &m = c.permissions.media;
         return Declared(c, L"media", std::any_of(m.begin(), m.end(), [](const std::wstring &w) { return w != L"read" && w != L"cover"; }), d);
     }},
    {"volume", [](const Component &c, const Reads &, Details *d) { return Declared(c, L"system", c.permissions.volume, d); }},
    {"brightness", [](const Component &c, const Reads &, Details *d) { return Declared(c, L"system", c.permissions.brightness, d); }},
    // The keys it takes, each "<key>\t<description>".
    {"keys",
     [](const Component &c, const Reads &, Details *d) {
         for (const KeyTake &k : c.keys) d->push_back(k.key + L"\t" + k.description);
         return !d->empty();
     }},
    {"sounds", [](const Component &c, const Reads &, Details *) { return Sounds(c.markup); }},
    // What the person fills in for it on the Feed page, which every person on the computer sees and
    // the start-up screen shows too. A component with only notes there asks nothing of anybody; its
    // secrets, never shown, have a row of their own.
    {"feed",
     [](const Component &c, const Reads &, Details *) {
         return std::any_of(c.feed.begin(), c.feed.end(), [](const FeedModule &m) { return m.kind != ModuleKind::Note && m.kind != ModuleKind::Secret; });
     }},
    // Its own backend script, run in the sandbox while a lock screen or the start-up screen is up.
    {"backend", [](const Component &c, const Reads &, Details *) { return c.backend.has_value(); }},
    // The addresses its backend connects to once somebody has signed in (netallow.h), each with the
    // author's words for it: on the internet, in the local network, programs on this computer, and
    // the person's own address from the Feed page, each a row of its own. A detail is
    // "<address>\t<label>".
    {"network", [](const Component &c, const Reads &, Details *d) { return NetworkRows(c, Where::Internet, d); }},
    {"network_lan", [](const Component &c, const Reads &, Details *d) { return NetworkRows(c, Where::Local, d); }},
    {"network_loopback", [](const Component &c, const Reads &, Details *d) { return NetworkRows(c, Where::ThisComputer, d); }},
    {"network_feed", [](const Component &c, const Reads &, Details *d) { return NetworkRows(c, Where::Feed, d); }},
    // The tokens the person gives it on the Feed page, which its backend reads and may send to any
    // address it declares: a detail is the module's label.
    {"secret",
     [](const Component &c, const Reads &, Details *d) {
         for (const FeedModule &m : c.feed)
             if (m.kind == ModuleKind::Secret) d->push_back(m.label);
         return !d->empty();
     }},
    // Its namespace (<namespace>): what any program in a signed-in person's session may call of its
    // backend, and the events the backend sends that any such program may listen to. Each detail is
    // "<name>	<description>".
    {"call",
     [](const Component &c, const Reads &, Details *d) {
         for (const Namespace::Action &a : c.space.actions) d->push_back(c.space.name + L" " + a.name + L"	" + a.description);
         return !d->empty();
     }},
    {"events",
     [](const Component &c, const Reads &, Details *d) {
         for (const Namespace::Event &e : c.space.events) d->push_back(c.space.name + L" " + e.name + L"	" + e.description);
         return !d->empty();
     }},
    // Its own frontend script, run in a sandbox beside the lock screen while a placement shows.
    {"frontend", [](const Component &c, const Reads &, Details *) { return c.frontend.has_value(); }},
};

}  // namespace

std::vector<Capability> CapabilitiesOf(const Component &component) {
    const Reads reads = ReadsOf(component);
    std::vector<Capability> out;
    for (const Rule &rule : kRules) {
        Capability c{rule.id, {}};
        if (rule.has(component, reads, &c.details)) out.push_back(std::move(c));
    }
    return out;
}

std::vector<Capability> CapabilitiesOf(const Component &component, const std::function<std::wstring(const std::wstring &)> &said) {
    std::vector<Capability> out = CapabilitiesOf(component);
    for (Capability &cap : out)
        for (std::wstring &d : cap.details) {
            // A detail is the author's words alone (a declaration's description, a secret's label), or
            // what it is about, a tab and the author's words; a Feed address is about a module, whose
            // label is the author's too.
            const size_t tab = d.find(L'\t');
            if (tab == std::wstring::npos) d = said(d);
            else d = (cap.id == "network_feed" ? said(d.substr(0, tab)) : d.substr(0, tab)) + L"\t" + said(d.substr(tab + 1));
        }
    return out;
}

}  // namespace animelogon::alc
