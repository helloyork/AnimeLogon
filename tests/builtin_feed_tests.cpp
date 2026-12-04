// The built-in components that show what the person writes on the Component data page (the Feed): the
// to-do list, the note, the daily quote's own sentences and the contact card. What their markup says
// for the data it is given on a given day; what their background scripts do to that data -- ticking a
// task, dating finished tasks and clearing the old ones, dating a changed note -- run in this process
// as backend.exe runs them; and what the to-do list's interface script counts, run as frontend.exe
// runs it.
#include "boxes.h"
#include "check.h"

#include <windows.h>

#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#include "animelogon/alc.h"
#include "animelogon/alcrender.h"
#include "animelogon/backendruntime.h"
#include "animelogon/backendwire.h"
#include "animelogon/components.h"
#include "animelogon/frontruntime.h"
#include "animelogon/frontwire.h"
#include "animelogon/luaenv.h"
#include "animelogon/skin.h"
#include "animelogon/text.h"

using namespace animelogon;
using expr::Value;

namespace {

Value Str(const std::wstring &s) { return Value::String(s); }
Value Num(double n) { return Value::Number(n); }
Value Yes() { return Value::Boolean(true); }
Value Record(std::initializer_list<std::pair<const wchar_t *, Value>> fields) {
    auto t = std::make_shared<expr::Table>();
    for (const auto &[k, v] : fields) t->fields[k] = v;
    return Value::Of(std::move(t));
}
Value List(std::vector<Value> items) {
    auto t = std::make_shared<expr::Table>();
    t->list = std::move(items);
    return Value::Of(std::move(t));
}

SYSTEMTIME Day(WORD year, WORD month, WORD day, WORD hour = 10, WORD minute = 30) {
    SYSTEMTIME t{};
    t.wYear = year, t.wMonth = month, t.wDay = day, t.wHour = hour, t.wMinute = minute;
    FILETIME ft;  // the weekday
    SystemTimeToFileTime(&t, &ft);
    FileTimeToSystemTime(&ft, &t);
    return t;
}

// Today's date as the scripts write it.
std::wstring Today() {
    SYSTEMTIME t{};
    GetLocalTime(&t);
    wchar_t s[16];
    swprintf_s(s, L"%04u-%02u-%02u", t.wYear, t.wMonth, t.wDay);
    return s;
}

// What built-in component `id` says, row by row (boxes::Words), with `store` as its store block, on a
// lock screen (or the start-up screen) at `when`, in `locale`, with `values` as its settings and
// `script` as what its interface script set. Icons (the private use area, U+E000 to U+F8FF) are left
// out, and so are the rows they leave empty.
std::wstring Said(const wchar_t *id, const Value &store, const SYSTEMTIME &when, skin::Values values = {}, const Value *script = nullptr,
                  const wchar_t *locale = L"zh-CN", const ClockStyle &style = {}, bool locked = true) {
    skin::Skin s;
    if (!BuiltInComponent(id, &s) || !s.format2) return L"<no such component>";
    alc::Moment m;
    m.local = when;
    m.format = StandardFormat(locale);
    m.style = style;
    m.locked = locked;
    m.store = &store;
    m.script = script;
    const std::wstring words = boxes::Words(alc::Instance(s.format2, values).Render(m));
    std::wstring out, row;
    auto flush = [&] {
        const std::wstring trimmed = boxes::Collapsed(row);
        if (!trimmed.empty()) out += (out.empty() ? L"" : L"|") + trimmed;
        row.clear();
    };
    for (wchar_t c : words) {
        if (c == L'|') flush();
        else if (c < 0xE000 || c > 0xF8FF) row += c;
    }
    flush();
    return out;
}

bool Has(const std::wstring &words, const std::wstring &part) {
    if (words.find(part) != std::wstring::npos) return true;
    std::printf("  \"%s\" not in \"%s\"\n", ToUtf8(part).c_str(), ToUtf8(words).c_str());
    return false;
}
bool Lacks(const std::wstring &words, const std::wstring &part) {
    if (words.find(part) == std::wstring::npos) return true;
    std::printf("  \"%s\" in \"%s\"\n", ToUtf8(part).c_str(), ToUtf8(words).c_str());
    return false;
}

Value Task(const wchar_t *title, bool done = false, const wchar_t *due = nullptr, const wchar_t *doneOn = nullptr) {
    auto t = std::make_shared<expr::Table>();
    t->fields[L"title"] = Str(title);
    if (done) t->fields[L"done"] = Yes();
    if (due) t->fields[L"due"] = Str(due);
    if (doneOn) t->fields[L"done_on"] = Str(doneOn);
    return Value::Of(std::move(t));
}

// The source of built-in component `id`.
std::string Source(const wchar_t *id) {
    std::string source;
    BuiltInSource(id, &source);
    return source;
}

// A built-in component's background script run in this process, as backend.exe runs it: what it
// sends, and its store block as it is now.
struct Backend {
    std::vector<backend::Message> sent;
    backend::Runtime runtime{[this](const backend::Message &m) { sent.push_back(m); }, [] { return 100.0; }};

    bool Start(const wchar_t *id, const Value &store) {
        skin::Skin s;
        if (!BuiltInComponent(id, &s) || !s.format2 || !s.format2->backend) return false;
        backend::Message m;
        m.kind = backend::Kind::Start;
        m.component = id;
        m.source = ToUtf8(s.format2->backend->source);
        m.line = s.format2->backend->line;
        m.bytes = Source(id);  // which keys are the Feed's
        m.store = store;
        m.instructions = 2'000'000;
        m.memory = 32ull * 1024 * 1024;
        m.locked = true;
        m.user = L"alt";
        m.instances = {{id, L"i1", L"t1", L"d1", {}, Record({})}};
        return runtime.Start(m);
    }
    void Call(uint64_t token, const wchar_t *function, std::vector<Value> args) {
        backend::Message m;
        m.kind = backend::Kind::Call;
        m.id = token;
        m.function = function;
        m.values = std::move(args);
        m.caller = L"i1";
        runtime.Take(m);
    }
    const backend::Message *Reply(uint64_t token) const {
        for (const backend::Message &m : sent)
            if (m.kind == backend::Kind::Reply && m.id == token) return &m;
        return nullptr;
    }
    bool Failed() const {
        for (const backend::Message &m : sent)
            if (m.kind == backend::Kind::Failed || (m.kind == backend::Kind::Log && !m.ok && m.text.find(L"error") != std::wstring::npos)) {
                std::printf("  %s\n", ToUtf8(m.text).c_str());
                return true;
            }
        return false;
    }
    Value Field(const wchar_t *key) const {
        const Value &block = runtime.Snapshot(backend::Block::Store);
        return block.table() ? block.table()->Field(key) : Value();
    }
    Value Private(const wchar_t *key) const {
        const Value &block = runtime.Snapshot(backend::Block::Private);
        return block.table() ? block.table()->Field(key) : Value();
    }
};

// The tasks of a to-do list's store block as "title:done:done_on" each, apart by commas.
std::wstring Tasks(const Value &tasks) {
    std::wstring out;
    if (!tasks.table()) return L"<none>";
    for (const Value &t : tasks.table()->list) {
        const expr::Table *f = t.table();
        if (!f) return L"<not a table>";
        const Value done = f->Field(L"done"), on = f->Field(L"done_on");
        out += (out.empty() ? L"" : L",") + f->Field(L"title").string() + L":" +
               (done.type() == Value::Type::Boolean && done.boolean() ? L"done" : L"open") + L":" + (on.nil() ? L"" : on.string());
    }
    return out;
}

}  // namespace

// The to-do list says how soon each open task is due, by the day it is drawn: today, tomorrow, in so
// many days, or so many days past; nothing for a task without a date or one finished. Finished tasks
// are struck through and kept, or left out when set so; past the most rows it says how many more.
TEST(TheToDoListSaysHowSoonEachTaskIsDue) {
    const SYSTEMTIME when = Day(2026, 12, 2);
    const Value store = Record({{L"tasks", List({Task(L"交周报", true, L"2026-12-01"), Task(L"买牛奶", false, L"2026-12-02"),
                                                  Task(L"打电话", false, L"2026-12-03"), Task(L"预约牙医", false, L"2026-12-06"),
                                                  Task(L"还书", false, L"2026-11-30"), Task(L"浇花")})}});
    const std::wstring said = Said(L"todo", store, when);
    // (A task's parts are the items of a flex row, each a row of its own here.)
    CHECK(Has(said, L"待办|交周报|买牛奶|今天到期|打电话|明天到期|预约牙医|4 天后到期|还书|逾期 2 天|浇花"));
    // The finished task's date is not said, and without the interface script nothing is counted.
    CHECK(Lacks(said, L"逾期 1 天") && Lacks(said, L"还剩"));
    // The count, once the interface script has counted; all finished.
    const Value counted = Record({{L"left", Num(5)}, {L"rank", List({Num(0), Num(1), Num(2), Num(3), Num(4), Num(5)})}});
    CHECK(Has(Said(L"todo", store, when, {}, &counted), L"待办 还剩 5 项|"));
    const Value none = Record({{L"left", Num(0)}});
    CHECK(Has(Said(L"todo", Record({{L"tasks", List({Task(L"交周报", true)})}}), when, {}, &none), L"待办 全部完成|交周报"));
    // A heading of the person's own, and none.
    CHECK(Has(Said(L"todo", store, when, {{L"content.heading_text", L"今天"}}), L"今天|交周报"));
    CHECK(Has(Said(L"todo", store, when, {{L"content.heading", L"false"}}, &counted), L"还剩 5 项|交周报"));
    // At most three rows: the rest is counted from the list, finished ones shown.
    const std::wstring three = Said(L"todo", store, when, {{L"layout.rows", L"3"}});
    CHECK(Has(three, L"|打电话|明天到期|另有 3 项") && Lacks(three, L"预约牙医"));
    // Finished ones hidden: the interface script's places among the open ones say which three show,
    // and how many open ones are left over; without it, places in the list.
    const std::wstring open = Said(L"todo", store, when, {{L"content.done", L"false"}, {L"layout.rows", L"3"}}, &counted);
    CHECK(Has(open, L"待办 还剩 5 项|买牛奶|今天到期|打电话|明天到期|预约牙医|4 天后到期|另有 2 项") && Lacks(open, L"交周报"));
    const std::wstring before = Said(L"todo", store, when, {{L"content.done", L"false"}, {L"layout.rows", L"3"}});
    CHECK(Has(before, L"待办|买牛奶|今天到期|打电话|明天到期") && Lacks(before, L"预约牙医") && Lacks(before, L"另有"));
    // The due dates switched off.
    CHECK(Lacks(Said(L"todo", store, when, {{L"content.due", L"false"}}), L"到期"));
    // No tasks: nothing, or with the hint the heading and that there are none.
    const Value empty = Record({});
    CHECK(Said(L"todo", empty, when).empty());
    CHECK(Said(L"todo", empty, when, {{L"content.empty", L"true"}}) == L"待办|没有待办");
    // The start-up screen shows the same list.
    CHECK(Said(L"todo", store, when, {}, nullptr, L"zh-CN", {}, false) == said);
}

// The to-do list's background script: as it starts it dates the tasks found finished and, with daily
// clearing on, takes away those finished on an earlier day; a press ticks or unticks a task, found by
// its title when the list has moved under it.
TEST(TheToDoListsBackgroundScriptTicksDatesAndClears) {
    const std::wstring today = Today();
    const Value list = List({Task(L"A", true, nullptr, L"2000-01-01"), Task(L"B", true), Task(L"C"), Task(L"D", false, nullptr, L"2000-01-01")});
    {
        Backend b;
        CHECK(b.Start(L"todo", Record({{L"tasks", list}, {L"clear_done", Yes()}})));
        CHECK(!b.Failed());
        CHECK(Tasks(b.Field(L"tasks")) == L"B:done:" + today + L",C:open:,D:open:");
        // Pressed: C is ticked and dated; pressed at a place it has left, it is found by its title.
        b.Call(1, L"toggle", {Num(2), Str(L"C")});
        const backend::Message *ticked = b.Reply(1);
        CHECK(ticked && ticked->ok && ticked->values.size() == 1 && ticked->values[0].type() == Value::Type::Boolean && ticked->values[0].boolean());
        CHECK(Tasks(b.Field(L"tasks")) == L"B:done:" + today + L",C:done:" + today + L",D:open:");
        b.Call(2, L"toggle", {Num(3), Str(L"C")});
        const backend::Message *unticked = b.Reply(2);
        CHECK(unticked && unticked->ok && unticked->values.size() == 1 && !unticked->values[0].boolean());
        CHECK(Tasks(b.Field(L"tasks")) == L"B:done:" + today + L",C:open:,D:open:");
        // A task that is gone.
        b.Call(3, L"toggle", {Num(9), Str(L"Z")});
        const backend::Message *gone = b.Reply(3);
        CHECK(gone && !gone->ok && gone->text == L"gone");
    }
    // Without daily clearing, the old finished task stays.
    {
        Backend b;
        CHECK(b.Start(L"todo", Record({{L"tasks", list}})));
        CHECK(Tasks(b.Field(L"tasks")) == L"A:done:2000-01-01,B:done:" + today + L",C:open:,D:open:");
    }
}

// The to-do list's interface script counts the open tasks and each one's place among them, and counts
// again when the list changes.
TEST(TheToDoListsInterfaceScriptCountsTheOpenTasks) {
    skin::Skin s;
    CHECK(BuiltInComponent(L"todo", &s) && s.format2 && s.format2->frontend);
    if (!s.format2 || !s.format2->frontend) return;
    std::vector<front::Message> sent;
    front::Runtime runtime{7, [&](const front::Message &m) { sent.push_back(m); }, [] { return 100.0; }};
    auto block = [](const Value &tasks) {
        return Record({{L"Feed", Record({{L"tasks", tasks}})}, {L"Store", Record({})}});
    };
    front::Message m;
    m.kind = front::Kind::Start;
    m.component = L"todo";
    m.source = ToUtf8(s.format2->frontend->source);
    m.line = s.format2->frontend->line;
    m.alc = Source(L"todo");
    m.instructions = 2'000'000;
    m.memory = 16ull * 1024 * 1024;
    m.locked = true;
    m.store = block(List({Task(L"A", true), Task(L"B"), Task(L"C", true), Task(L"D")}));
    front::PlacementScript p;
    p.instance = 7;
    p.watch = {L"left", L"rank"};
    p.settings = Record({});
    CHECK(runtime.Start(m, p));
    auto shown = [&](const wchar_t *name) {
        const auto it = runtime.Shown().find(name);
        return it == runtime.Shown().end() ? Value() : it->second;
    };
    CHECK(shown(L"left").type() == Value::Type::Number && shown(L"left").number() == 2);
    CHECK(luaenv::Same(shown(L"rank"), List({Num(0), Num(1), Num(0), Num(2)})));
    front::Message changed;
    changed.kind = front::Kind::Store;
    changed.store = block(List({Task(L"B"), Task(L"D"), Task(L"E")}));
    runtime.Take(changed);
    runtime.Advance();
    CHECK(shown(L"left").number() == 3 && luaenv::Same(shown(L"rank"), List({Num(1), Num(2), Num(3)})));
    for (const front::Message &x : sent)
        if (x.kind == front::Kind::Log && x.text.find(L"error") != std::wstring::npos) std::printf("  %s\n", ToUtf8(x.text).c_str());
}

// The note says when it was changed, as its background script dated it: today at a time in the
// clock's style, yesterday, or so many days ago; and who wrote it.
TEST(TheNoteSaysWhoWroteItAndWhenItChanged) {
    const SYSTEMTIME when = Day(2026, 12, 2, 15, 0);
    auto note = [](const wchar_t *updated) {
        return Record({{L"text", Str(L"下午三点开会，\n晚饭不用等我。")}, {L"from", Str(L"小林")}, {L"updated", Str(updated)}});
    };
    ClockStyle h24, h12;
    h24.hours = ClockHours::H24;
    h12.hours = ClockHours::H12;
    const skin::Values on = {{L"content.updated", L"true"}};
    // (The line under the note is a flex row: each of its parts a row of its own here.)
    CHECK(Has(Said(L"note", note(L"2026-12-02 09:41"), when, on, nullptr, L"zh-CN", h24), L"下午三点开会， 晚饭不用等我。|更新于 09:41|—— 小林"));
    CHECK(Has(Said(L"note", note(L"2026-12-02 09:41"), when, on, nullptr, L"zh-CN", h12), L"更新于 上午 9:41|—— 小林"));
    CHECK(Has(Said(L"note", note(L"2026-12-02 21:05"), when, on, nullptr, L"zh-CN", h12), L"更新于 下午 9:05"));
    CHECK(Has(Said(L"note", note(L"2026-12-01 23:59"), when, on), L"昨天更新|—— 小林"));
    CHECK(Has(Said(L"note", note(L"2026-11-20 08:00"), when, on), L"12 天前更新"));
    // As it comes, the time is not said; the signature switched off.
    CHECK(Has(Said(L"note", note(L"2026-12-02 09:41"), when), L"晚饭不用等我。|—— 小林") &&
          Lacks(Said(L"note", note(L"2026-12-02 09:41"), when), L"更新"));
    CHECK(Lacks(Said(L"note", note(L"2026-12-02 09:41"), when, {{L"content.signature", L"false"}}), L"小林"));
    // No words: nothing at all, whoever signed it.
    CHECK(Said(L"note", Record({{L"from", Str(L"小林")}}), when).empty());
    // Each style draws it; the start-up screen as a lock screen.
    for (const wchar_t *look : {L"paper", L"glass", L"plain"})
        CHECK(Has(Said(L"note", note(L""), when, {{L"look", look}}), L"晚饭不用等我。"));
    CHECK(Said(L"note", note(L""), when, {}, nullptr, L"zh-CN", {}, false) == Said(L"note", note(L""), when));
}

// The note's background script dates the note when it finds it changed -- the first time, and after a
// change -- and not again while it stays the same.
TEST(TheNotesBackgroundScriptDatesAChange) {
    Backend b;
    CHECK(b.Start(L"note", Record({{L"text", Str(L"晚饭不用等我")}, {L"from", Str(L"小林")}})));
    CHECK(!b.Failed());
    const Value first = b.Field(L"updated");
    CHECK(first.type() == Value::Type::String && first.string().size() == 16 && first.string().compare(0, 10, Today()) == 0);
    CHECK(b.Private(L"seen").type() == Value::Type::String && b.Private(L"seen").string() == L"晚饭不用等我\n小林");
    // Started again with a date kept but nothing seen yet (Private empty, as for a note written before
    // its first screen): dated now.
    auto t = std::make_shared<expr::Table>();
    t->fields[L"text"] = Str(L"晚饭不用等我");
    t->fields[L"from"] = Str(L"小林");
    t->fields[L"updated"] = Str(L"2026-01-01 08:00");
    Backend again;
    CHECK(again.Start(L"note", Value::Of(t)) && again.Field(L"updated").string() != L"2026-01-01 08:00");
    // Started again with the same note as last seen: its date stays.
    Backend kept;
    skin::Skin s;
    CHECK(BuiltInComponent(L"note", &s) && s.format2 && s.format2->backend);
    if (!s.format2 || !s.format2->backend) return;
    backend::Message start;
    start.kind = backend::Kind::Start;
    start.component = L"note";
    start.source = ToUtf8(s.format2->backend->source);
    start.line = s.format2->backend->line;
    start.bytes = Source(L"note");
    start.store = Value::Of(t);
    start.priv = Record({{L"seen", Str(L"晚饭不用等我\n小林")}});
    start.instructions = 2'000'000;
    start.memory = 32ull * 1024 * 1024;
    CHECK(kept.runtime.Start(start) && kept.Field(L"updated").string() == L"2026-01-01 08:00");
    // Changed while it runs: dated again.
    backend::Message change;
    change.kind = backend::Kind::Changed;
    change.component = L"note";
    change.block = backend::Block::Store;
    change.from = backend::Source::Feed;
    change.changes = {{L"text", false, Str(L"钥匙在抽屉里")}};
    kept.runtime.Take(change);
    kept.runtime.Advance();
    CHECK(kept.Field(L"updated").string().compare(0, 10, Today()) == 0 && kept.Private(L"seen").string() == L"钥匙在抽屉里\n小林");
}

// The daily quote draws from the person's own sentences as set: by themselves, one a day in the order
// written, or every other day between the built-in lines; never the same two days running while there
// is more than one; with none written, the built-in lines, as it came.
TEST(TheDailyQuoteTakesThePersonsOwnSentencesInTurn) {
    const Value own = Record({{L"quotes", List({Record({{L"text", Str(L"我的第一句")}, {L"source", Str(L"甲")}}), Record({{L"text", Str(L"我的第二句")}}),
                                                 Record({{L"text", Str(L"我的第三句")}, {L"source", Str(L"")}})})}});
    const Value none = Record({});
    std::wstring last;
    int mine = 0, builtIn = 0;
    for (int d = 1; d <= 60; ++d) {
        SYSTEMTIME when = Day(2026, 12, 1);
        FILETIME ft;
        SystemTimeToFileTime(&when, &ft);
        ULARGE_INTEGER u{{ft.dwLowDateTime, ft.dwHighDateTime}};
        u.QuadPart += (ULONGLONG)(d - 1) * 864000000000ull;
        ft = {u.LowPart, u.HighPart};
        FileTimeToSystemTime(&ft, &when);
        // By themselves: one of them every day, in turn.
        const std::wstring alone = Said(L"quote", own, when, {{L"content.sentences", L"own"}});
        CHECK(alone.find(L"我的第") != std::wstring::npos && alone != last);
        last = alone;
        // Both: theirs and the built-in lines day about.
        const std::wstring both = Said(L"quote", own, when);
        const std::wstring lines = Said(L"quote", none, when);
        if (both == lines) {
            ++builtIn;
        } else {
            ++mine;
            CHECK(both.find(L"我的第") != std::wstring::npos);
        }
        // The built-in lines alone, whatever is written; and none written, whatever is chosen.
        CHECK(Said(L"quote", own, when, {{L"content.sentences", L"builtin"}}) == lines);
        CHECK(Said(L"quote", none, when, {{L"content.sentences", L"own"}}) == lines);
    }
    CHECK(mine == 30 && builtIn == 30);
    // Where it comes from, after a dash; none when not written.
    SYSTEMTIME when = Day(2026, 12, 1);
    bool sourced = false, bare = false;
    for (int k = 0; k < 3; ++k, ++when.wDay) {
        const std::wstring w = Said(L"quote", own, when, {{L"content.sentences", L"own"}});
        sourced = sourced || w.find(L"我的第一句|—— 甲") != std::wstring::npos;
        bare = bare || (w.find(L"我的第二句") != std::wstring::npos && w.find(L"——") == std::wstring::npos);
    }
    CHECK(sourced && bare);
}

// The contact card shows the details written on the Component data page, and its own words for the
// first line unless written otherwise.
TEST(TheContactCardShowsTheDetailsFromTheComponentDataPage) {
    const SYSTEMTIME when = Day(2026, 12, 2);
    const Value details = Record({{L"phone", Str(L"138 0013 8000")}, {L"email", Str(L"lin@example.com")}});
    CHECK(Said(L"contact", details, when) == L"如拾获本设备，请联系|138 0013 8000|lin@example.com");
    const Value own = Record({{L"phone", Str(L"138 0013 8000")}, {L"caption", Str(L"拾到请联系")}});
    CHECK(Has(Said(L"contact", own, when), L"拾到请联系|"));
    CHECK(Said(L"contact", own, when, {{L"content.lead", L"false"}}).find(L"拾到") == std::wstring::npos);
    // Nothing written: nothing shown; the same on the start-up screen.
    CHECK(Said(L"contact", Record({}), when).empty());
    CHECK(Said(L"contact", details, when, {}, nullptr, L"zh-CN", {}, false) == Said(L"contact", details, when));
}
