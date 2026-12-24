// The Feed page: the data each component on the logon screen keeps, which the person fills in
// (animelogon/componentdata.h, alc.h FeedModule). The cards are the components of the library's
// themes that keep data, built-in ones too, and the other components that have data (feedcards.h);
// the page lists the themes and shows the cards of the one chosen, so the message also says which
// cards each theme holds. What the page writes goes to the AnimeLogon service, which checks it and
// keeps it (feeddata.h).
//
// An administrator may lock the page (paths::FeedLockPath): a window without an administrator's
// rights then opens it only once an administrator approves, through the same elevated helper as
// the window's other changes (FeedApprove). That is all the lock does: nothing else in AnimeLogon
// looks at it, and the service's pipe, which the page writes through, takes the same writes from
// any program of a signed-in person (componentdata.h).
#include "host.h"

#include <shellapi.h>

#include <algorithm>

#include "animelogon/alctext.h"
#include "animelogon/components.h"
#include "animelogon/i18n.h"
#include "animelogon/log.h"
#include "animelogon/machine.h"
#include "animelogon/paths.h"
#include "animelogon/theme.h"

#include "commit.h"
#include "feedcards.h"
#include "storejson.h"

using namespace animelogon;

namespace app {

namespace {

const wchar_t *ModuleKindName(alc::ModuleKind k) {
    static const wchar_t *const kNames[] = {L"list", L"text", L"number", L"toggle", L"choice", L"date", L"time", L"place", L"status", L"note", L"secret", L"host"};
    return kNames[(int)k];
}

// A Feed module as the page shows it, its words in the app's language from the component's own
// tables (alctext.h InterfaceText).
void WriteModule(json::Writer &w, const alc::Component &c, const alc::FeedModule &m) {
    const auto said = [&c](const std::wstring &text) { return alc::InterfaceText(c, text); };
    w.BeginObject().Member(L"kind", ModuleKindName(m.kind)).Member(L"id", m.id).Member(L"label", said(m.label)).Member(L"detail", said(m.detail));
    if (m.kind == alc::ModuleKind::Note) w.Member(L"text", said(m.text));
    w.Member(L"readonly", m.readonly).Member(L"required", m.required);
    switch (m.kind) {
    case alc::ModuleKind::Text:
        w.Member(L"multiline", m.multiline).Member(L"length", (int)m.length).Member(L"pattern", m.pattern);
        break;
    case alc::ModuleKind::List:
        w.Member(L"items", (int)m.items);
        w.Key(L"fields").BeginArray();
        for (const alc::FeedModule &f : m.fields) WriteModule(w, c, f);
        w.EndArray();
        break;
    case alc::ModuleKind::Number:
        w.Member(L"min", m.min).Member(L"max", m.max).Member(L"step", m.step).Member(L"hasMin", m.hasMin);
        break;
    case alc::ModuleKind::Date:
    case alc::ModuleKind::Time: w.Member(L"from", m.from).Member(L"to", m.to); break;
    case alc::ModuleKind::Secret:
        // Where its value may go, as the page says it: an address, or "feed.<id>" of a Host module.
        w.Member(L"length", (int)m.length).Member(L"pattern", m.pattern);
        break;
    case alc::ModuleKind::Host:
        w.Key(L"schemes").BeginArray();
        if (m.http) w.String(L"http");
        if (m.https) w.String(L"https");
        w.EndArray();
        break;
    case alc::ModuleKind::Choice:
        w.Key(L"options").BeginArray();
        for (const alc::Option &o : m.options) w.BeginObject().Member(L"value", o.value).Member(L"label", said(o.label)).EndObject();
        w.EndArray();
        break;
    default: break;
    }
    w.EndObject();
}

// An address a note links to, as the page may ask to open it: http or https, without spaces or
// control characters, at most 2048 characters.
bool IsWebAddress(const std::wstring &url) {
    if (url.size() > 2048 || !(url.rfind(L"https://", 0) == 0 || url.rfind(L"http://", 0) == 0)) return false;
    const size_t host = url.find(L"://") + 3;
    if (host >= url.size() || url[host] == L'/') return false;
    for (wchar_t c : url)
        if (c <= 0x20 || c == 0x7F || c == L'"' || c == L'<' || c == L'>' || c == L'\\' || c == L'^' || c == L'`' || c == L'{' || c == L'|' || c == L'}')
            return false;
    return true;
}

}  // namespace

bool Host::FeedLocked() const { return GetFileAttributesW(paths::FeedLockPath().c_str()) != INVALID_FILE_ATTRIBUTES; }

// A sandbox stands for an installed AnimeLogon run by an administrator: its window opens the Feed
// page whether or not it is locked, as its imports need nobody's approval. So does a window that runs
// elevated after all (main.cpp), and one an administrator has approved it in.
bool Host::FeedElevated() const { return !paths::Sandbox().empty() || machine::IsElevated() || feedApproved_; }

void Host::SendFeed() {
    json::Writer w;
    w.BeginObject().Member(L"type", L"feed");
    w.Member(L"locked", FeedLocked()).Member(L"elevated", FeedElevated());
    // Which components have data, as the service keeps it; this also says whether it is there.
    componentdata::Request list;
    list.op = componentdata::Request::Op::List;
    componentdata::Answer listed;
    std::wstring why;
    bool reachable = true;
    const bool available = feeddata::Ask(list, &listed, &why, &reachable) && listed.ok;
    if (!available) ALOG(L"feed: the components' data cannot be read -- %s", (why.empty() ? listed.why : why).c_str());
    w.Member(L"available", available);

    // The cards, and which each theme holds.
    const feedcards::Cards shown = feedcards::Of(library_, available ? listed.components : std::vector<std::wstring>{});

    w.Key(L"themes").BeginObject();
    for (const auto &[theme, ids] : shown.held) {
        w.Key(theme).BeginArray();
        for (const std::wstring &id : ids) w.String(id);
        w.EndArray();
    }
    w.EndObject();
    w.Key(L"cards").BeginArray();
    for (const feedcards::Card &c : shown.cards) {
        w.BeginObject().Member(L"component", c.component).Member(L"name", alc::InterfaceText(*c.format2, c.format2->name)).Member(L"author", c.format2->author);
        w.Key(L"modules").BeginArray();
        for (const alc::FeedModule &m : c.format2->feed) WriteModule(w, *c.format2, m);
        w.EndArray();
        // What it holds now, as the service keeps it; the previews draw from the same.
        w.Key(L"values");
        componentdata::Request read;
        read.op = componentdata::Request::Op::Read;
        read.component = c.component;
        componentdata::Answer a;
        if (available && feeddata::Ask(read, &a, nullptr) && a.ok) {
            feedCache_.Put(c.component, a.block);
            // Nothing filled in yet is an empty object: null says it could not be read, which leaves
            // the card's fields disabled.
            if (a.block.table() && !a.block.table()->fields.empty()) WriteStoreValue(w, a.block);
            else w.BeginObject().EndObject();
        } else {
            w.Null();
        }
        // Which of its secrets are filled in: never their values.
        w.Key(L"secrets").BeginArray();
        if (available && std::any_of(c.format2->feed.begin(), c.format2->feed.end(), [](const alc::FeedModule &m) { return m.kind == alc::ModuleKind::Secret; })) {
            componentdata::Request which;
            which.op = componentdata::Request::Op::Secrets;
            which.component = c.component;
            componentdata::Answer s;
            if (feeddata::Ask(which, &s, nullptr) && s.ok)
                for (const std::wstring &id : s.components) w.String(id);
        }
        w.EndArray();
        w.EndObject();
    }
    w.EndArray();
    w.EndObject();
    Send(w);
}

void Host::FeedWrite(const json::Value &m) {
    componentdata::Request q;
    q.op = componentdata::Request::Op::Write;
    q.component = m[L"component"].Str();
    componentdata::Change c;
    c.key = m[L"key"].Str();
    c.remove = m[L"value"].IsNull();
    if (!c.remove && !StoreValueOf(m[L"value"], &c.value)) {
        // A store holds no null (nor anything else JSON has that a store has not): the page checks
        // what it sends, so this is a value that slipped past it. Nothing is written; the page is told
        // again what the component holds. Only the key is logged, never what was typed.
        ALOG(L"feed: a change to %s (%s) was not written -- its value holds a null, which a store cannot hold", q.component.c_str(), c.key.c_str());
        return SendFeed();
    }
    q.changes.push_back(std::move(c));
    componentdata::Answer a;
    std::wstring why;
    if (!feeddata::Ask(q, &a, &why)) {
        ALOG(L"feed: %s could not be written -- %s", q.component.c_str(), why.c_str());
        Toast(i18n::Tr("feed.msg.unavailable"));
    } else if (!a.ok) {
        // The page checks as the service does, so this is a value that slipped past it.
        ALOG(L"feed: the service refused a change to %s -- %s", q.component.c_str(), a.why.c_str());
        Toast(i18n::Tr("feed.msg.refused"));
    } else {
        feedCache_.Put(q.component, a.block);
        // A theme open on its page may show the component: its picture is drawn again with the data.
        if (!library_.open().empty()) RenderPreview();
    }
    SendFeed();
}

void Host::FeedSecret(const json::Value &m) {
    componentdata::Request q;
    q.op = componentdata::Request::Op::Secret;
    q.component = m[L"component"].Str();
    componentdata::Change c;
    c.key = m[L"key"].Str();
    c.remove = m[L"value"].IsNull();
    if (!c.remove) c.value = expr::Value::String(m[L"value"].Str());
    q.changes.push_back(std::move(c));
    componentdata::Answer a;
    std::wstring why;
    // Nothing of the value is logged: only that it was written.
    if (!feeddata::Ask(q, &a, &why)) {
        ALOG(L"feed: a secret of %s could not be written -- %s", q.component.c_str(), why.c_str());
        Toast(i18n::Tr("feed.msg.unavailable"));
    } else if (!a.ok) {
        ALOG(L"feed: the service refused a secret of %s -- %s", q.component.c_str(), a.why.c_str());
        Toast(i18n::Tr("feed.msg.refused"));
    }
    SendFeed();
}

void Host::FeedLock(bool locked) {
    if (RefuseWhileBusy()) return;
    const int code = commit::RunElevated(hwnd_, locked ? L"--lock-feed" : L"--unlock-feed");
    ALOG(L"feed: %s -> %d", locked ? L"lock" : L"unlock", code);
    if (code != commit::kOk && code != commit::kDeclined) Problem(i18n::Tr(locked ? "feed.msg.lock_failed" : "feed.msg.unlock_failed"));
    SendEnvironment();
    SendFeed();
}

void Host::FeedApprove() {
    // An import or an export under way holds the elevated helper, as locking the page would.
    if (RefuseWhileBusy()) return SendFeedGate(false);
    // What an administrator approves is a command that changes nothing while the page is locked; what
    // counts is that it ran, which only an administrator's approval lets it. With the helper already
    // running for this window, an administrator has approved this window's changes, and may unlock
    // the page with no prompt anyway: it asks nothing again. A helper that does not stay (a standard
    // user typed an administrator's password) asks each time.
    const int code = commit::RunElevated(hwnd_, L"--lock-feed");
    ALOG(L"feed: approval to open the locked page -> %d", code);
    // Declined, or not approved: the page stays where it was.
    if (code != commit::kOk) return SendFeedGate(false);
    // Approved for as long as this window is open, as a window run as an administrator was.
    feedApproved_ = true;
    SendEnvironment();
    SendFeedGate(true);
}

void Host::SendFeedGate(bool opened) {
    json::Writer w;
    w.BeginObject().Member(L"type", L"feedGate").Member(L"opened", opened).EndObject();
    Send(w);
}

bool Host::OnFeedMessage(const std::wstring &op, const json::Value &m) {
    if (op == L"feed") SendFeed();
    else if (op == L"feedWrite") FeedWrite(m);
    else if (op == L"feedSecret") FeedSecret(m);
    else if (op == L"feedLock") FeedLock(m[L"on"].Bool());
    else if (op == L"feedOpen") {
        // Locked, and nobody has approved its opening in this window: an administrator is asked.
        if (FeedLocked() && !FeedElevated()) FeedApprove();
        else SendFeedGate(true);
    } else if (op == L"feedLink") {
        // A note's link, in the person's browser. The page offers only the addresses a note holds.
        const std::wstring url = m[L"url"].Str();
        if (IsWebAddress(url)) ShellExecuteW(hwnd_, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    } else {
        return false;
    }
    return true;
}

void Host::UseFeedStores() {
    skin::UsePreviewStores([this](const std::wstring &folder) { return feedCache_.ForFolder(folder); });
}

}  // namespace app
