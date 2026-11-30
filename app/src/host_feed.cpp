// The Feed page: the data each component on the logon screen keeps, which the person fills in
// (animelogon/componentdata.h, alc.h FeedModule). The cards are the components of the themes the
// logon screen shows now -- the theme in use, each display's in per-monitor mode, every theme of the
// rotation's list in force -- and below them the other installed components that have data. What the
// page writes goes to the AnimeLogon service, which checks it and keeps it (feeddata.h).
//
// An administrator may lock the page (paths::FeedLockPath): a window without an administrator's
// rights then opens itself again with them, at the page, through the UAC prompt. That is all the
// lock does; nothing else in AnimeLogon looks at it.
#include "host.h"

#include <shellapi.h>

#include <algorithm>
#include <set>

#include "animelogon/components.h"
#include "animelogon/i18n.h"
#include "animelogon/log.h"
#include "animelogon/machine.h"
#include "animelogon/paths.h"
#include "animelogon/rotation.h"
#include "animelogon/theme.h"

#include "commit.h"
#include "storejson.h"

using namespace animelogon;

namespace app {

namespace {

const wchar_t *ModuleKindName(alc::ModuleKind k) {
    static const wchar_t *const kNames[] = {L"list", L"text", L"number", L"toggle", L"choice", L"date", L"time", L"place", L"status", L"note"};
    return kNames[(int)k];
}

void WriteModule(json::Writer &w, const alc::FeedModule &m) {
    w.BeginObject().Member(L"kind", ModuleKindName(m.kind)).Member(L"id", m.id).Member(L"label", m.label).Member(L"detail", m.detail);
    if (m.kind == alc::ModuleKind::Note) w.Member(L"text", m.text);
    w.Member(L"readonly", m.readonly).Member(L"required", m.required);
    switch (m.kind) {
    case alc::ModuleKind::Text:
        w.Member(L"multiline", m.multiline).Member(L"length", (int)m.length).Member(L"pattern", m.pattern);
        break;
    case alc::ModuleKind::List:
        w.Member(L"items", (int)m.items);
        w.Key(L"fields").BeginArray();
        for (const alc::FeedModule &f : m.fields) WriteModule(w, f);
        w.EndArray();
        break;
    case alc::ModuleKind::Number:
        w.Member(L"min", m.min).Member(L"max", m.max).Member(L"step", m.step).Member(L"hasMin", m.hasMin);
        break;
    case alc::ModuleKind::Date:
    case alc::ModuleKind::Time: w.Member(L"from", m.from).Member(L"to", m.to); break;
    case alc::ModuleKind::Choice:
        w.Key(L"options").BeginArray();
        for (const alc::Option &o : m.options) w.BeginObject().Member(L"value", o.value).Member(L"label", o.label).EndObject();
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

std::vector<Host::FeedUse> Host::FeedThemes() const {
    std::vector<FeedUse> uses;
    const Settings &s = library_.settings();
    auto add = [&](const std::wstring &theme, const std::wstring &monitor) {
        for (const FeedUse &u : uses)
            if (u.theme == theme && u.monitor == monitor) return;
        uses.push_back({theme, monitor});
    };
    if (s.monitorMode == MonitorMode::PerMonitor) {
        for (const MonitorInfo &m : monitors_) {
            const auto it = s.screens.find(m.key);
            add(it != s.screens.end() && library_.Entry(it->second) ? it->second : library_.Current(), m.key);
        }
        return uses;
    }
    add(library_.Current(), L"");
    // While the rotation moves through a list, every theme of the list in force comes up in turn.
    if (s.rotation && rotation::Moves(s)) {
        const rotation::Lists lists = rotation::Playable(s, [&](const std::wstring &id) { return library_.Entry(id) != nullptr; });
        const size_t n = rotation::InForce(s, rotation::ClockNow().local);
        if (n < lists.size())
            for (const std::wstring &id : lists[n]) add(id, L"");
    }
    return uses;
}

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

    // The cards: the components of the themes shown now, in their order, then the others with data.
    struct Card {
        std::wstring component;
        std::shared_ptr<const alc::Component> format2;
        std::vector<FeedUse> uses;
        bool current = false;
    };
    std::vector<Card> cards;
    auto cardOf = [&](const std::wstring &id) -> Card * {
        for (Card &c : cards)
            if (c.component == id) return &c;
        skin::Skin skin;
        if (!library_.LoadSkin(id, &skin) || !skin.format2 || skin.format2->feed.empty()) return nullptr;
        cards.push_back({id, skin.format2, {}, false});
        return &cards.back();
    };
    for (const FeedUse &u : FeedThemes()) {
        const theme::Theme edited = library_.Edited(u.theme);
        for (const theme::Instance &i : edited.components) {
            if (!i.visible || IsBuiltInComponent(i.ref)) continue;
            Card *c = cardOf(i.ref);
            if (!c) continue;
            c->current = true;
            if (std::none_of(c->uses.begin(), c->uses.end(), [&](const FeedUse &x) { return x.theme == u.theme && x.monitor == u.monitor; }))
                c->uses.push_back(u);
        }
    }
    const size_t shownNow = cards.size();
    if (available)
        for (const std::wstring &id : listed.components) cardOf(id);
    std::sort(cards.begin() + shownNow, cards.end(), [](const Card &a, const Card &b) { return a.format2->name < b.format2->name; });

    w.Key(L"cards").BeginArray();
    for (const Card &c : cards) {
        w.BeginObject().Member(L"component", c.component).Member(L"name", c.format2->name).Member(L"author", c.format2->author);
        w.Member(L"current", c.current);
        w.Key(L"uses").BeginArray();
        for (const FeedUse &u : c.uses) w.BeginObject().Member(L"theme", u.theme).Member(L"monitor", u.monitor).EndObject();
        w.EndArray();
        w.Key(L"modules").BeginArray();
        for (const alc::FeedModule &m : c.format2->feed) WriteModule(w, m);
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
