#include "animelogon/capabilities.h"

#include <algorithm>
#include <functional>

#include "animelogon/alcrender.h"
#include "animelogon/netallow.h"

namespace animelogon::alc {
namespace {

// What a component asks of the lock screen in so many words: the actions its buttons and keys name,
// and the values its sliders set.
struct Asks {
    std::vector<std::wstring> actions;
    std::vector<std::wstring> binds;
    bool sounds = false;
};

Asks AsksOf(const Component &c) {
    Asks asks;
    std::function<void(const std::vector<Node> &)> scan = [&](const std::vector<Node> &nodes) {
        for (const Node &n : nodes) {
            if (n.kind == Node::Kind::Element) {
                if (n.name == L"sound") asks.sounds = true;
                for (const Attribute &a : n.attributes) {
                    if (a.kind != Attribute::Kind::Literal) continue;
                    if (n.name == L"button" && (a.name == L"action" || a.name == L"longpress" || a.name == L"wheel-up" || a.name == L"wheel-down"))
                        asks.actions.push_back(a.literal);
                    if (n.name == L"button" && a.name == L"sound") asks.sounds = true;
                }
                for (const Directive &d : n.directives)
                    if (d.kind == Directive::Kind::Bind && d.value.kind == Attribute::Kind::Expression && d.value.expression >= 0 &&
                        (size_t)d.value.expression < c.expressions.size())
                        for (const std::wstring &path : c.expressions[d.value.expression].paths()) asks.binds.push_back(path);
            }
            scan(n.children);
            for (const auto &b : n.branches) scan(b);
            scan(n.otherwise);
        }
    };
    scan(c.markup);
    for (const KeyTake &k : c.keys) asks.actions.push_back(k.action);
    // What <actions> lets the frontend script's act() ask for, each family made a whole action
    // (system.volume.set:1).
    for (const std::wstring &f : c.scriptActions)
        asks.actions.push_back(IsAction(f, c.pages) ? f : IsAction(f + L":1", c.pages) ? f + L":1" : f + L":+1");
    return asks;
}

bool Sets(const Asks &asks, std::initializer_list<SystemAction::What> what, const wchar_t *bind) {
    for (const std::wstring &a : asks.actions) {
        SystemAction s;
        if (ParseSystemAction(a, &s) && std::find(what.begin(), what.end(), s.what) != what.end()) return true;
    }
    return std::find(asks.binds.begin(), asks.binds.end(), bind) != asks.binds.end();
}

using Details = std::vector<std::wstring>;

enum class Where { Internet, Local, Feed };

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
        if ((where == Where::Local) == p.lan && where != Where::Feed) d->push_back(a.url + L"\t" + a.label);
    }
    return !d->empty();
}

// One row a capability: its id and whether the component has it. A new kind of thing to list --
// the Feed's modules, the addresses the backend connects to, push channels -- is one more row, with
// its words under capability.<id> in res/locales.
struct Rule {
    const char *id;
    std::function<bool(const Component &, const Reads &, const Asks &, Details *)> has;
};

const Rule kRules[] = {
    {"media", [](const Component &, const Reads &r, const Asks &, Details *) { return r.media; }},
    {"cover", [](const Component &, const Reads &r, const Asks &, Details *) { return r.cover; }},
    {"picture", [](const Component &, const Reads &r, const Asks &, Details *) { return r.picture; }},
    // The signed-in person's notifications (their apps, titles and words), their next calendar event,
    // and whether Focus or Do not disturb is on: from their own session, on their own lock screen.
    {"notifications", [](const Component &, const Reads &r, const Asks &, Details *) { return r.notifications; }},
    {"calendar", [](const Component &, const Reads &r, const Asks &, Details *) { return r.calendar; }},
    {"focus", [](const Component &, const Reads &r, const Asks &, Details *) { return r.focus; }},
    {"media_control", [](const Component &, const Reads &r, const Asks &, Details *) { return r.controlsMedia; }},
    {"volume",
     [](const Component &, const Reads &, const Asks &a, Details *) {
         return Sets(a, {SystemAction::What::Volume, SystemAction::What::Mute}, L"system.volume");
     }},
    {"brightness",
     [](const Component &, const Reads &, const Asks &a, Details *) {
         return Sets(a, {SystemAction::What::Brightness}, L"system.brightness");
     }},
    {"keys",
     [](const Component &c, const Reads &, const Asks &, Details *d) {
         for (const KeyTake &k : c.keys) d->push_back(k.key);
         // The keys the frontend script's on_key() takes, those <keys> does not already name.
         for (const std::wstring &k : c.scriptKeys)
             if (std::find(d->begin(), d->end(), k) == d->end()) d->push_back(k);
         return !d->empty();
     }},
    {"sounds", [](const Component &, const Reads &, const Asks &a, Details *) { return a.sounds; }},
    // What the person fills in for it on the Feed page, which every person on the computer sees and
    // the start-up screen shows too. A component with only notes there asks nothing of anybody; its
    // secrets, never shown, have a row of their own.
    {"feed",
     [](const Component &c, const Reads &, const Asks &, Details *) {
         return std::any_of(c.feed.begin(), c.feed.end(), [](const FeedModule &m) { return m.kind != ModuleKind::Note && m.kind != ModuleKind::Secret; });
     }},
    // Its own backend script, run in the sandbox while a lock screen or the start-up screen is up.
    {"backend", [](const Component &c, const Reads &, const Asks &, Details *) { return c.backend.has_value(); }},
    // The addresses its backend connects to once somebody has signed in (netallow.h), each with the
    // author's words for it: on the internet, in the local network, and the person's own address
    // from the Feed page, each a row of its own. A detail is "<address>\t<label>".
    {"network", [](const Component &c, const Reads &, const Asks &, Details *d) { return NetworkRows(c, Where::Internet, d); }},
    {"network_lan", [](const Component &c, const Reads &, const Asks &, Details *d) { return NetworkRows(c, Where::Local, d); }},
    {"network_feed", [](const Component &c, const Reads &, const Asks &, Details *d) { return NetworkRows(c, Where::Feed, d); }},
    // The tokens the person gives it on the Feed page, and the only addresses each goes to: a
    // detail is "<the module's label>\t<address pattern, or the Feed address's label>".
    {"secret",
     [](const Component &c, const Reads &, const Asks &, Details *d) {
         for (const FeedModule &m : c.feed) {
             if (m.kind != ModuleKind::Secret) continue;
             std::wstring where = m.bind;
             if (m.bind.rfind(L"feed.", 0) == 0)
                 if (const FeedModule *host = FindModule(c.feed, m.bind.substr(5))) where = host->label;
             d->push_back(m.label + L"\t" + where);
         }
         return !d->empty();
     }},
    // Push channels (<channel>): data any program in a signed-in person's session may push to it,
    // and events its backend sends that any such program may listen to. The details are the
    // channels' names.
    {"push",
     [](const Component &c, const Reads &, const Asks &, Details *d) {
         for (const Channel &ch : c.channels)
             if (ch.kind == Channel::Kind::Listen) d->push_back(ch.name);
         return !d->empty();
     }},
    {"emit",
     [](const Component &c, const Reads &, const Asks &, Details *d) {
         for (const Channel &ch : c.channels)
             if (ch.kind == Channel::Kind::Emit) d->push_back(ch.name);
         return !d->empty();
     }},
    // Its own frontend script, run in a sandbox beside the lock screen while a placement shows.
    {"frontend", [](const Component &c, const Reads &, const Asks &, Details *) { return c.frontend.has_value(); }},
};

}  // namespace

std::vector<Capability> CapabilitiesOf(const Component &component) {
    const Reads reads = ReadsOf(component);
    const Asks asks = AsksOf(component);
    std::vector<Capability> out;
    for (const Rule &rule : kRules) {
        Capability c{rule.id, {}};
        if (rule.has(component, reads, asks, &c.details)) out.push_back(std::move(c));
    }
    return out;
}

}  // namespace animelogon::alc
