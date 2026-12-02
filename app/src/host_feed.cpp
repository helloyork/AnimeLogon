// The Feed page: the data each component on the logon screen keeps, which the person fills in
// (animelogon/componentdata.h, alc.h FeedModule). The cards are the components of the library's
// themes that keep data, and the other installed components that have data; the page lists the
// themes and shows the cards of the one chosen, so the message also says which cards each theme
// holds. What the page writes goes to the AnimeLogon service, which checks it and keeps it
// (feeddata.h).
//
// An administrator may lock the page (paths::FeedLockPath): a window without an administrator's
// rights then opens itself again with them, at the page, through the UAC prompt. That is all the
// lock does; nothing else in AnimeLogon looks at it.
#include "host.h"

#include <shellapi.h>

#include <algorithm>
#include <set>

#include "animelogon/alctext.h"
#include "animelogon/components.h"
#include "animelogon/i18n.h"
#include "animelogon/log.h"
#include "animelogon/machine.h"
#include "animelogon/paths.h"
#include "animelogon/theme.h"

#include "commit.h"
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
// page whether or not it is locked, as its imports need nobody's approval.
bool Host::FeedElevated() const { return !paths::Sandbox().empty() || machine::IsElevated(); }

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

    // The cards: the components of the library's themes that keep data, in the order of the themes
    // and of each theme's components, then the others with data by name. A hidden component counts:
    // its theme's page offers its card too. Each component is loaded once, whether or not it keeps data.
    struct Card {
        std::wstring component;
        std::shared_ptr<const alc::Component> format2;
    };
    std::vector<Card> cards;
    std::set<std::wstring> plain;  // loaded, and keeping no data
    auto cardOf = [&](const std::wstring &id) {
        if (plain.count(id)) return false;
        for (const Card &c : cards)
            if (c.component == id) return true;
        skin::Skin skin;
        if (!library_.LoadSkin(id, &skin) || !skin.format2 || skin.format2->feed.empty()) {
            plain.insert(id);
            return false;
        }
        cards.push_back({id, skin.format2});
        return true;
    };
    // Each theme's cards, for the themes that hold any.
    std::vector<std::pair<std::wstring, std::vector<std::wstring>>> held;
    for (const ThemeEntry &t : library_.themes()) {
        std::vector<std::wstring> ids;
        for (const theme::Instance &i : library_.Edited(t.id).components)
            if (!IsBuiltInComponent(i.ref) && std::find(ids.begin(), ids.end(), i.ref) == ids.end() && cardOf(i.ref)) ids.push_back(i.ref);
        if (!ids.empty()) held.emplace_back(t.id, std::move(ids));
    }
    const size_t inThemes = cards.size();
    if (available)
        for (const std::wstring &id : listed.components) cardOf(id);
    std::sort(cards.begin() + inThemes, cards.end(), [](const Card &a, const Card &b) {
        return alc::InterfaceText(*a.format2, a.format2->name) < alc::InterfaceText(*b.format2, b.format2->name);
    });

    w.Key(L"themes").BeginObject();
    for (const auto &[theme, ids] : held) {
        w.Key(theme).BeginArray();
        for (const std::wstring &id : ids) w.String(id);
        w.EndArray();
    }
    w.EndObject();
    w.Key(L"cards").BeginArray();
    for (const Card &c : cards) {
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
            WriteStoreValue(w, a.block.table() && !a.block.table()->fields.empty() ? a.block : expr::Value());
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
    if (!c.remove && !StoreValueOf(m[L"value"], &c.value)) return SendFeed();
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

void Host::FeedOpenElevated() {
    // An import or an export under way would be lost with this window.
    if (RefuseWhileBusy()) return SendFeedGate(false);
    wchar_t self[MAX_PATH * 2];
    GetModuleFileNameW(nullptr, self, ARRAYSIZE(self));
    const std::wstring args = L"--show feed --after " + std::to_wstring(GetCurrentProcessId());
    SHELLEXECUTEINFOW ei{};
    ei.cbSize = sizeof(ei);
    ei.fMask = SEE_MASK_NOASYNC;
    ei.hwnd = hwnd_;
    ei.lpVerb = L"runas";
    ei.lpFile = self;
    ei.lpParameters = args.c_str();
    ei.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&ei)) {
        const DWORD e = GetLastError();
        ALOG(L"feed: the window was not opened again with an administrator's rights (%lu)", e);
        // Cancelled at the prompt: the page stays where it was.
        return SendFeedGate(false);
    }
    ALOG(L"feed: the window opens again with an administrator's rights, at the Feed page");
    // This window goes; the new one waits for it to be gone before it comes up.
    PostMessageW(hwnd_, WM_CLOSE, 0, 0);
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
        // Locked, and this window has not an administrator's rights: it opens itself again with them.
        if (FeedLocked() && !FeedElevated()) FeedOpenElevated();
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
