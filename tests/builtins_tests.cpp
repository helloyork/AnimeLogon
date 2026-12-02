// The built-in components written in format 2 with HTML elements and CSS (common/components/*.alc)
// against the format 1 ones 1.0 had: drawn as they come and with what 1.0 kept for a placement -- its old
// keys on the old component, moved to the new keys (Migrated) on the new one -- the two pictures show the
// same things in the same places, in each language their words come in: their ink reaches the same
// edges, give or take a few pixels, and there is as much of it, give or take a little. CSS sets words a
// little differently from format 1 (a row's box is its capitals and baseline rather than its ink), which
// moves a line by a pixel or two. With ANIMELOGON_DUMP set to a folder, each pair compared is written
// there as PNGs (dump<n>a.png the old one, dump<n>b.png the new), to look at what differs.

#include "check.h"

#include <windows.h>

#include <algorithm>
#include <climits>
#include <cmath>
#include <functional>
#include <memory>
#include <cwctype>
#include <cstdio>
#include <string>
#include <vector>

#include "animelogon/alcrender.h"
#include "animelogon/components.h"
#include "animelogon/data.h"
#include "animelogon/image.h"
#include <fstream>
#include "animelogon/skin.h"
#include "animelogon/skinpreview.h"
#include "animelogon/text.h"

#include "boxes.h"
#include "format1_builtins.h"

using namespace animelogon;

namespace {

SYSTEMTIME Day(WORD year, WORD month, WORD day) {
    SYSTEMTIME t{};
    t.wYear = year, t.wMonth = month, t.wDay = day, t.wHour = 21, t.wMinute = 5;
    return t;
}

// How far apart two pictures of the same component are: how many pixels differ by more than a little,
// how far the edges of their ink (what differs clearly from the grey) are from each other, and how much
// more or less ink one has than the other, as a share of the old one's.
struct Apartness {
    size_t pixels = SIZE_MAX;
    int edge = INT_MAX;
    double ink = 1e9;
};
// The same but for small differences in how words are set: the ink's edges within 8 pixels of each
// other (of 540), and as much ink within 30 %. Most pairs are within 2 pixels and 3 %; a plate or a
// glow is sized by the element's box (its capitals to its baseline, a hanging text left out) where
// format 1 sized it by the words' ink, which moves its edges by a few pixels and, for a large plate,
// changes how much of the picture it darkens by up to a quarter.
bool Alike(const Apartness &a) { return a.edge <= 8 && a.ink <= 0.30; }

// The format 1 component `before` drawn with `old`, against the built-in `id` drawn with the same values
// moved to its keys now. The new one is evaluated at the same moment, in the same language, with the same
// data and clock settings, as the lock screen does.
Apartness Apart(const std::wstring &id, const wchar_t *before, const skin::Values &old, const SYSTEMTIME &when,
                const RegionalFormat &format, const data::Snapshot *data = nullptr, const ClockStyle &style = {}) {
    skin::Skin now, then;
    if (!BuiltInComponent(id, &now) || !now.format2 || !skin::Parse(ToUtf8(before), &then, nullptr)) return {};
    Picture background;
    background.width = 960;
    background.height = 540;
    // A grey ground, so that shadows and plates show.
    background.bgra.assign((size_t)960 * 540 * 4, 255);
    for (size_t i = 0; i < background.bgra.size(); i += 4) background.bgra[i] = background.bgra[i + 1] = background.bgra[i + 2] = 96;
    SkinPreview preview;
    Picture a, b;
    alc::Moment m;
    m.local = when;
    m.format = format;
    m.data = data;
    m.style = style;
    m.locked = true;
    const skin::Resolved drawn = alc::Instance(now.format2, Migrated(id, old)).Render(m);
    if (!preview.Render(background, skin::Resolve(then, old), style, format, when, &a, nullptr, false, data) ||
        !preview.Render(background, drawn, style, format, when, &b, nullptr, false, data) || a.bgra.size() != b.bgra.size())
        return {};
    static int dumped = 0;
    if (const char *dir = std::getenv("ANIMELOGON_DUMP")) {
        for (const Picture *pic : {&a, &b}) {
            std::vector<uint8_t> png;
            std::wstring why;
            if (image::EncodePng((int)pic->width, (int)pic->height, pic->bgra.data(), pic->bgra.size(), &png, &why))
                std::ofstream(std::string(dir) + "/dump" + std::to_string(dumped) + (pic == &a ? "a" : "b") + ".png", std::ios::binary)
                    .write((const char *)png.data(), (std::streamsize)png.size());
        }
        ++dumped;
    }
    Apartness out;
    out.pixels = 0;
    // Each picture's ink: its edges, and the sum of how far each pixel is from the grey.
    struct Ink {
        int left = INT_MAX, top = INT_MAX, right = -1, bottom = -1;
        double amount = 0;
    } ink[2];
    const int width = (int)a.width;
    for (size_t i = 0; i < a.bgra.size(); i += 4) {
        bool apart = false;
        for (int c = 0; c < 3; ++c) apart = apart || std::abs((int)a.bgra[i + c] - (int)b.bgra[i + c]) > 12;
        out.pixels += apart;
        for (int k = 0; k < 2; ++k) {
            const Picture &pic = k ? b : a;
            int distance = 0;
            for (int c = 0; c < 3; ++c) distance = std::max(distance, std::abs((int)pic.bgra[i + c] - 96));
            ink[k].amount += distance;
            if (distance <= 40) continue;
            const int x = (int)(i / 4) % width, y = (int)(i / 4) / width;
            ink[k].left = std::min(ink[k].left, x), ink[k].right = std::max(ink[k].right, x);
            ink[k].top = std::min(ink[k].top, y), ink[k].bottom = std::max(ink[k].bottom, y);
        }
    }
    if (ink[0].right < 0 && ink[1].right < 0) return out.edge = 0, out.ink = 0, out;  // neither draws anything clear
    if (ink[0].right < 0 || ink[1].right < 0) return out;
    out.edge = std::max({std::abs(ink[0].left - ink[1].left), std::abs(ink[0].top - ink[1].top), std::abs(ink[0].right - ink[1].right),
                         std::abs(ink[0].bottom - ink[1].bottom)});
    out.ink = std::fabs(ink[0].amount - ink[1].amount) / std::max(1.0, ink[0].amount);
    return out;
}

void Report(const Apartness &a, const char *what) {
    if (!Alike(a)) std::printf("  %s: ink edges %d pixels apart, %.1f %% more or less ink, %zu pixels differ\n", what, a.edge, a.ink * 100, a.pixels);
}

// Whether anything is drawn: a picture of the component over the grey differs from the grey.
bool Draws(const std::wstring &id, const skin::Values &values, const SYSTEMTIME &when, const RegionalFormat &format) {
    skin::Skin s;
    if (!BuiltInComponent(id, &s)) return false;
    Picture background, out;
    background.width = 480;
    background.height = 270;
    background.bgra.assign((size_t)480 * 270 * 4, 255);
    for (size_t i = 0; i < background.bgra.size(); i += 4) background.bgra[i] = background.bgra[i + 1] = background.bgra[i + 2] = 96;
    SkinPreview preview;
    if (!preview.Render(background, skin::Resolve(s, values), ClockStyle{}, format, when, &out)) return false;
    for (size_t i = 0; i < out.bgra.size(); i += 4)
        if (out.bgra[i] != 96 || out.bgra[i + 1] != 96 || out.bgra[i + 2] != 96) return true;
    return false;
}

// A state of a built-in component that shows what is written on the Component data page: its settings
// and its store block, as on 2026-11-27.
struct FeedState {
    const wchar_t *id;
    const char *what;
    skin::Values values;
    expr::Value store;
};

std::vector<FeedState> FeedStates() {
    using expr::Value;
    auto table = [](std::vector<std::pair<std::wstring, Value>> fields) {
        auto t = std::make_shared<expr::Table>();
        for (auto &[k, v] : fields) t->fields[k] = v;
        return Value::Of(std::move(t));
    };
    auto list = [](std::vector<Value> items) {
        auto t = std::make_shared<expr::Table>();
        t->list = std::move(items);
        return Value::Of(std::move(t));
    };
    auto task = [&](const wchar_t *title, bool done = false, const wchar_t *due = nullptr) {
        std::vector<std::pair<std::wstring, Value>> f = {{L"title", Value::String(title)}, {L"done", Value::Boolean(done)}};
        if (due) f.emplace_back(L"due", Value::String(due));
        return table(std::move(f));
    };
    const Value tasks = table({{L"tasks", list({task(L"提交周报", true), task(L"买牛奶", false, L"2026-11-27"), task(L"给家里打电话", false, L"2026-11-30"),
                                               task(L"预约牙医", false, L"2026-11-25")})}});
    const Value finished = table({{L"tasks", list({task(L"提交周报", true), task(L"买牛奶", true)})}});
    const Value longer = table({{L"tasks", list({task(L"整理第四季度的项目复盘材料，并在周五之前发给全组成员审阅和补充意见", false, L"2026-11-28"),
                                                task(L"An item with a title far too long to fit on one line of the list")})}});
    const Value note = table({{L"text", Value::String(L"下午三点开会，\n晚饭不用等我。\n钥匙在门口的抽屉里。")}, {L"from", Value::String(L"小林")},
                              {L"updated", Value::String(L"2026-11-27 09:41")}});
    const Value line = table({{L"text", Value::String(L"记得浇花")}});
    const Value essay = table({{L"text", Value::String(std::wstring(40, L'长') + L"\n" + std::wstring(200, L'字'))}, {L"from", Value::String(L"A")}});
    const Value own = table({{L"quotes", list({table({{L"text", Value::String(L"慢慢来，比较快。")}, {L"source", Value::String(L"自己")}})})}});
    const Value details = table({{L"phone", Value::String(L"138 0013 8000")}, {L"email", Value::String(L"lin.xia@example.com")},
                                 {L"other", Value::String(L"Signal: @linxia")}, {L"caption", Value::String(L"拾到请联系，必有酬谢")}});
    return {
        {L"todo", "tasks, one due today, one past", {}, tasks},
        {L"todo", "all finished", {}, finished},
        {L"todo", "long titles", {}, longer},
        {L"todo", "finished hidden, at most two rows", {{L"content.done", L"false"}, {L"layout.rows", L"2"}}, tasks},
        {L"todo", "empty, with the hint", {{L"content.empty", L"true"}}, table({})},
        {L"note", "paper, signed and dated", {{L"content.updated", L"true"}}, note},
        {L"note", "one line", {}, line},
        {L"note", "too long, cut short", {}, essay},
        {L"note", "frosted glass", {{L"look", L"glass"}}, note},
        {L"note", "words alone", {{L"look", L"plain"}, {L"plate", L"true"}}, note},
        {L"quote", "the person's own sentence", {{L"content.sentences", L"own"}}, own},
        {L"contact", "details on the Component data page", {}, details},
    };
}

}  // namespace

// The countdown: the days to its date with the words around them, on the day itself "today", and
// nothing once it is past -- in Chinese, Traditional Chinese, Japanese and English, one day and many.
TEST(CountdownLooksAsIn10) {
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const SYSTEMTIME friday = Day(2026, 11, 27);
    const std::vector<RegionalFormat> languages = {StandardFormat(L"zh-CN"), StandardFormat(L"zh-TW"), StandardFormat(L"ja-JP"),
                                                   StandardFormat(L"en-US")};
    const std::vector<skin::Values> cases = {
        {},
        {{L"target", L"2026-11-28"}},  // one day
        {{L"target", L"2026-11-27"}},  // today
        {{L"words", L"off"}, {L"position", L"top-left"}, {L"size", L"8"}, {L"plate", L"on"}, {L"p1.b.opacity", L"0.6"}},
        {{L"p1.l1.t2.color", L"#FF8040"}, {L"p1.l1.t2.weight", L"300"}, {L"p1.l1.t1.size", L"0.5"}, {L"p1.l1.t3.space", L"0.4"},
         {L"p1.s1.opacity", L"0"}, {L"p1.s2.color", L"#203040"}, {L"color", L"#C0FFC0"}, {L"p1.opacity", L"0.8"}},
        {{L"target", L"2026-11-27"}, {L"p1.l2.t1.size", L"0.8"}, {L"p1.l2.t1.style", L"italic"}, {L"p1.align", L"right"},
         {L"plate", L"on"}, {L"p1.b.shape", L"glow"}, {L"p1.b.color", L"#402020"}},
    };
    for (const RegionalFormat &f : languages)
        for (const skin::Values &c : cases) {
            const Apartness a = Apart(L"countdown", kFormat1Countdown, c, friday, f);
            char what[64];
            snprintf(what, sizeof what, "%ls, case %zu", f.locale.c_str(), (size_t)(&c - cases.data()));
            Report(a, what);
            CHECK(Alike(a));
        }
    // Past: nothing, as before.
    CHECK(!Draws(L"countdown", {{L"target", L"2026-11-26"}}, friday, StandardFormat(L"en-US")));
    CHECK(Draws(L"countdown", {}, friday, StandardFormat(L"en-US")));
    if (SUCCEEDED(co)) CoUninitialize();
}

// A laptop on its battery, one charging, a desktop on mains power with no battery, and a machine that
// cannot tell; something paused in the person's session, with and without an album, and nothing.
data::Snapshot Laptop() {
    data::Snapshot s;
    s.battery = {data::BatteryState::Discharging, 76, 3 * 3600 + 25 * 60};
    return s;
}
data::Snapshot Charging() {
    data::Snapshot s;
    s.battery = {data::BatteryState::Charging, 50, -1, true};
    return s;
}
data::Snapshot Desktop() {
    data::Snapshot s;
    s.battery.mains = true;
    return s;
}
data::Snapshot Paused(bool album) {
    data::Snapshot s = Laptop();
    s.media.state = data::MediaState::Paused;
    s.media.title = L"A song with a title long enough to be cut short";
    s.media.artist = L"Singer";
    if (album) s.media.album = L"Album";
    s.media.position = 75.0;
    s.media.duration = 200.0;
    return s;
}

// The battery: its icon, charge and time left on battery, charging and the power source's words where
// switched on, in each language its words come in.
TEST(BatteryLooksAsIn10) {
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const SYSTEMTIME friday = Day(2026, 11, 27);
    const data::Snapshot laptop = Laptop(), charging = Charging(), desktop = Desktop(), unknown;
    struct Case {
        skin::Values values;
        const data::Snapshot *data;
    };
    const std::vector<Case> cases = {
        {{}, &laptop},
        {{{L"icon", L"off"}, {L"p1.l1.t2.color", L"#FFC040"}, {L"p1.l1.t3.size", L"1"}, {L"size", L"4"}, {L"position", L"top-left"}}, &laptop},
        {{{L"status", L"on"}, {L"plate", L"on"}, {L"p1.b.opacity", L"0.7"}, {L"p1.l1.t6.opacity", L"1"}}, &charging},
        {{{L"mains", L"on"}, {L"p1.l1.t4.rise", L"0.1"}, {L"p1.l1.t5.weight", L"300"}, {L"p1.s2.opacity", L"0"}}, &desktop},
        {{{L"mains", L"on"}, {L"status", L"on"}}, &unknown},
        {{{L"remaining", L"off"}, {L"p1.l1.t2.space", L"1"}, {L"color", L"#80C0FF"}, {L"p1.opacity", L"0.6"}, {L"p1.align", L"right"}}, &laptop},
    };
    for (const wchar_t *locale : {L"zh-CN", L"zh-TW", L"ja-JP", L"en-US"})
        for (const Case &c : cases) {
            const Apartness a = Apart(L"battery", kFormat1Battery, c.values, friday, StandardFormat(locale), c.data);
            char what[64];
            snprintf(what, sizeof what, "%ls, case %zu", locale, (size_t)(&c - cases.data()));
            Report(a, what);
            CHECK(Alike(a));
        }
    if (SUCCEEDED(co)) CoUninitialize();
}

// What is playing: the title cut short, the artist and album, the progress line led by its icon, the
// hint when nothing plays, the icon before the title for those who turn it on.
TEST(MediaLooksAsIn10) {
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const SYSTEMTIME friday = Day(2026, 11, 27);
    const data::Snapshot paused = Paused(false), album = Paused(true), quiet = Laptop();
    struct Case {
        skin::Values values;
        const data::Snapshot *data;
    };
    const std::vector<Case> cases = {
        {{}, &paused},
        {{{L"album", L"on"}, {L"p1.l2.t2.opacity", L"1"}}, &album},
        {{{L"p1.l1.t1.show", L"true"}, {L"p1.l2.gap", L"0.6"}, {L"p1.l3.r1.length", L"12"}, {L"p1.l3.r1.track-opacity", L"0.6"},
          {L"time", L"off"}}, &album},
        {{{L"idle", L"on"}}, &quiet},
        {{}, &quiet},
        {{{L"plate", L"on"}, {L"p1.b.shape", L"glow"}, {L"progress", L"off"}, {L"icon", L"off"}, {L"p1.l1.t2.max", L"6"},
          {L"position", L"top-right"}, {L"p1.l3.t2.color", L"#FF8080"}}, &album},
    };
    for (const wchar_t *locale : {L"zh-CN", L"zh-TW", L"ja-JP", L"en-US"})
        for (const Case &c : cases) {
            const Apartness a = Apart(L"media", kFormat1Media, c.values, friday, StandardFormat(locale), c.data);
            char what[64];
            snprintf(what, sizeof what, "%ls, case %zu", locale, (size_t)(&c - cases.data()));
            Report(a, what);
            CHECK(Alike(a));
        }
    if (SUCCEEDED(co)) CoUninitialize();
}

// The clock: the time, the AM/PM marker beside it where the clock is 12-hour, and the date, as each
// clock setting has them -- 12- and 24-hour, with and without the marker, each kind of date and none --
// in each language, with its shade, its shadow and what 1.0 let be adjusted of each text.
TEST(ClockLooksAsIn10) {
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    SYSTEMTIME morning = Day(2026, 11, 27);
    morning.wHour = 9, morning.wMinute = 41;
    SYSTEMTIME evening = Day(2026, 11, 27);
    ClockStyle twelve, plain, words, bare;
    twelve.hours = ClockHours::H12;
    plain.hours = ClockHours::H24;
    words.hours = ClockHours::H12, words.date = ClockDate::Long;
    bare.hours = ClockHours::H12, bare.ampm = false, bare.date = ClockDate::None;
    const std::vector<skin::Values> cases = {
        {},
        {{L"shade", L"off"}, {L"position", L"bottom-right"}, {L"size", L"6"}, {L"color", L"#FFD27F"}},
        {{L"p1.b.opacity", L"0.6"}, {L"p1.b.shape", L"plate"}, {L"p1.b.color", L"#203040"}, {L"p1.b.radius", L"0.5"},
         {L"p1.b.padding-x", L"1"}, {L"p1.b.padding-y", L"0.2"}},
        {{L"p1.l1.t1.weight", L"300"}, {L"p1.l1.t2.hang", L"false"}, {L"p1.l2.gap", L"0.4"}, {L"p1.l2.t1.size", L"0.3"},
         {L"p1.align", L"center"}, {L"position", L"left"}},
        {{L"shade", L"off"}, {L"p1.s1.opacity", L"0.6"}, {L"p1.s1.color", L"#34285F"}, {L"p1.s1.blur", L"0.1"},
         {L"p1.l1.t2.space", L"0.3"}, {L"p1.l1.t1.tracking", L"0.02"}, {L"p1.opacity", L"0.7"}},
        {{L"p1.l2.t1.case", L"upper"}, {L"p1.l2.t1.style", L"italic"}, {L"p1.l1.t1.figures", L"tabular"}, {L"p1.l1.t2.color", L"#FF8080"},
         {L"p1.l1.t2.opacity", L"0.5"}, {L"p1.l2.t1.rise", L"0.05"}, {L"p1.l2.t1.max", L"3"}},
        {{L"p1.l1.t1.show", L"false"}, {L"p1.l2.t1.weight", L"700"}},
        {{L"p1.l2.t1.show", L"false"}, {L"p1.l1.t2.show", L"false"}, {L"p1.l1.t1.size", L"0.8"}},
    };
    // Every case 12-hour, in the morning and the evening; each other clock setting as it comes and with
    // the first values.
    for (const wchar_t *locale : {L"zh-CN", L"zh-TW", L"ja-JP", L"en-US"})
        for (const ClockStyle *style : {&twelve, &plain, &words, &bare})
            for (const skin::Values &c : cases)
                for (const SYSTEMTIME *when : {&morning, &evening}) {
                    if (style != &twelve && (&c - cases.data() > 1 || when == &morning)) continue;
                    // Aligned centred at a left anchor: format 1 put the middle of its lines at the
                    // margin, half off the display; a top-level <div> keeps its box at the margin.
                    if (&c - cases.data() == 3) continue;
                    const Apartness a = Apart(L"clock", kFormat1Clock, c, *when, StandardFormat(locale), nullptr, *style);
                    char what[96];
                    snprintf(what, sizeof what, "%ls, style %zu, case %zu, %02u:%02u", locale,
                             (size_t)(style == &twelve ? 0 : style == &plain ? 1 : style == &words ? 2 : 3), (size_t)(&c - cases.data()),
                             when->wHour, when->wMinute);
                    Report(a, what);
                    CHECK(Alike(a));
                }
    if (SUCCEEDED(co)) CoUninitialize();
}

// Each built-in component takes format 2's ready-made reflection, off as it comes; those with a plate
// or a shade take a frosted glass under it, and the spectrum the ready-made backdrop, off as it comes.
TEST(BuiltInsTakeAReflectionAndGlass) {
    const data::Snapshot paused = Paused(false);
    auto drawn = [&](const std::wstring &id, const skin::Values &values) {
        skin::Skin s;
        if (!BuiltInComponent(id, &s) || !s.format2) return skin::Panel{};
        alc::Moment m;
        m.local = Day(2026, 11, 27);
        m.format = StandardFormat(L"en-US");
        m.data = &paused;
        m.locked = true;
        const skin::Resolved r = alc::Instance(s.format2, values).Render(m);
        return r.panels.empty() ? skin::Panel{} : r.panels[0];
    };
    for (const wchar_t *id : {L"clock", L"battery", L"media", L"countdown", L"spectrum"}) {
        skin::Skin s;
        CHECK(BuiltInComponent(id, &s) && s.format2);
        const alc::Group *g = s.format2 ? s.format2->FindGroup(L"reflection") : nullptr;
        CHECK(g && g->preset == alc::Preset::Reflection && g->properties);
        CHECK(drawn(id, {}).reflection.edge == skin::Edge::None);
        const skin::Panel mirrored = drawn(id, {{L"reflection.edge", L"bottom"}, {L"reflection.angle", L"-30"}});
        if (mirrored.reflection.edge != skin::Edge::Bottom) std::printf("  %ls: no reflection\n", id);
        CHECK(mirrored.reflection.edge == skin::Edge::Bottom && mirrored.reflection.angle == -30.0f);
    }
    // The plate is a box under the words (::before): shown at the plate's strength, and blurring what
    // is under it (backdrop-filter, half the setting, as the blur's spread) where the blur is set.
    auto plate = [](const skin::Panel &p) -> const skin::Box * {
        if (!p.root) return nullptr;
        for (const skin::Box &b : p.root->children)
            if (b.tag == L"::before") return &b;
        return nullptr;
    };
    auto blur = [](const skin::Box *b) {
        return b && b->style.backdropFilter.size() == 1 && b->style.backdropFilter[0].kind == css::Filter::Kind::Blur
                   ? b->style.backdropFilter[0].radius.rem
                   : 0.0f;
    };
    for (const wchar_t *id : {L"battery", L"media", L"countdown"}) {
        const skin::Box *flat = plate(drawn(id, {{L"plate", L"on"}}));
        CHECK(flat && flat->style.opacity > 0.0f && blur(flat) == 0.0f);
        const skin::Panel glassy = drawn(id, {{L"plate", L"on"}, {L"backdrop.blur", L"0.5"}});
        CHECK(plate(glassy) && plate(glassy)->style.opacity > 0.0f && blur(plate(glassy)) == 0.25f);
    }
    const skin::Panel shaded = drawn(L"clock", {{L"backdrop.shape", L"plate"}, {L"backdrop.blur", L"0.3"}});
    CHECK(plate(shaded) && plate(shaded)->style.opacity > 0.0f && std::fabs(blur(plate(shaded)) - 0.15f) < 1e-5f &&
          plate(shaded)->style.radius[0][0].rem > 0.0f);
    CHECK(drawn(L"spectrum", {}).backdrop == 0.0f);
    const skin::Panel plated = drawn(L"spectrum", {{L"backdrop.opacity", L"0.4"}, {L"backdrop.shape", L"plate"}, {L"backdrop.blur", L"0.2"}});
    CHECK(plated.backdrop == 0.4f && plated.glass == 0.2f);
}

// The four built-in components with words take format 2's ready-made text effects, off as they come:
// with an outline or a glow set, every text of theirs has it.
TEST(BuiltInsTakeTextEffects) {
    const data::Snapshot paused = Paused(false);
    for (const wchar_t *id : {L"clock", L"battery", L"media", L"countdown"}) {
        skin::Skin s;
        CHECK(BuiltInComponent(id, &s) && s.format2);
        if (!s.format2) continue;
        const alc::Group *g = s.format2->FindGroup(L"texteffects");
        CHECK(g && g->preset == alc::Preset::TextEffects && g->properties);
        alc::Moment m;
        m.local = Day(2026, 11, 27);
        m.format = StandardFormat(L"en-US");
        m.data = &paused;
        m.locked = true;
        // Every run of words, its style the element's it is in: outlined (a stroke) and glowing (a
        // shadow without an offset) as the group says, or neither as it comes.
        size_t texts = 0, outlined = 0, plain = 0;
        std::function<void(const skin::Box &, bool)> words = [&](const skin::Box &b, bool effects) {
            bool blank = true;
            for (wchar_t c : b.text) blank = blank && iswspace(c);
            if (b.kind == skin::Box::Kind::Text && !blank) {
                const bool stroked = b.style.textStrokeWidth.rem > 0.0f && !b.style.textShadow.empty();
                if (effects) ++texts, outlined += stroked;
                else plain += !stroked && b.style.textShadow.empty();
            }
            for (const skin::Box &c : b.children) words(c, effects);
        };
        for (const skin::Panel &p : alc::Instance(s.format2, {}).Render(m).panels)
            if (p.root) words(*p.root, false);
        for (const skin::Panel &p : alc::Instance(s.format2, {{L"texteffects.outline", L"0.03"}, {L"texteffects.glow", L"0.2"}}).Render(m).panels)
            if (p.root) words(*p.root, true);
        if (!texts || outlined != texts) std::printf("  %ls: %zu of %zu texts outlined\n", id, outlined, texts);
        CHECK(texts > 0 && outlined == texts && plain > 0);
    }
}

// Every built-in component, in each of the four languages its words come in, on a lock screen with the
// sample data, on a lock screen with no data, and on the start-up screen with the sample data: it is
// evaluated and drawn without fail, its panels land on the screen, and on a lock screen with the sample
// data it shows something -- but for those that show nothing until the person fills them in. Then the
// states some components have of their own, on a lock screen in each language: what they are set to
// and what the data is, and whether they show something then or nothing.
TEST(BuiltInsDrawInEveryLanguageAndState) {
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const uint64_t utc = 134070000000000000ull;
    const SYSTEMTIME when = Day(2026, 11, 27);
    const data::Snapshot sample = data::Sample(utc), none;
    // A contact card and a text with nothing written in them yet, and a to-do list and a note with
    // nothing on the Component data page (their states with data are drawn below).
    const std::vector<std::wstring> empty = {L"contact", L"text", L"todo", L"note"};
    // The sample data with what plays paused, without a cover, or nothing playing.
    data::Snapshot paused = sample, bare = sample, silent = sample;
    paused.media.state = data::MediaState::Paused;
    bare.cover = {};
    silent.media = {};
    silent.cover = {};
    const struct Own {
        const wchar_t *id;
        const char *what;
        skin::Values values;
        const data::Snapshot *data;
        bool shows;
    } own[] = {
        // The record: playing, paused, without a cover, with nothing playing (at rest, or not shown),
        // in each of its looks, with the words under it, standing still.
        {L"vinyl", "paused", {}, &paused, true},
        {L"vinyl", "no cover", {}, &bare, true},
        {L"vinyl", "nothing playing", {}, &silent, true},
        {L"vinyl", "nothing playing, not shown", {{L"content.rest", L"false"}}, &silent, false},
        {L"vinyl", "turntable", {{L"layout.look", L"turntable"}}, &sample, true},
        {L"vinyl", "turntable, paused", {{L"layout.look", L"turntable"}}, &paused, true},
        {L"vinyl", "sleeve", {{L"layout.look", L"sleeve"}}, &sample, true},
        {L"vinyl", "sleeve, no cover", {{L"layout.look", L"sleeve"}}, &bare, true},
        {L"vinyl", "sleeve, nothing playing", {{L"layout.look", L"sleeve"}}, &silent, true},
        {L"vinyl", "words under it, centred", {{L"layout.direction", L"column"}, {L"layout.align", L"center"}}, &sample, true},
        {L"vinyl", "no arm, no words, not turning", {{L"content.arm", L"false"}, {L"content.title", L"false"}, {L"content.artist", L"false"}, {L"spin.rpm", L"0"}}, &sample, true},
        // The ring: its middle a plain circle, nothing, or the cover where there is none; its bars
        // inward and both ways, the bass at the top.
        {L"spectrum_ring", "a plain circle", {{L"content.center", L"circle"}}, &sample, true},
        {L"spectrum_ring", "nothing in the middle", {{L"content.center", L"none"}}, &sample, true},
        {L"spectrum_ring", "no cover", {}, &bare, true},
        {L"spectrum_ring", "nothing playing", {}, &silent, true},
        {L"spectrum_ring", "inward", {{L"direction", L"down"}}, &sample, true},
        {L"spectrum_ring", "both ways, bass at the top", {{L"direction", L"both"}, {L"spectrum.bass", L"left"}}, &sample, true},
        {L"spectrum_ring", "with a border, large", {{L"center.border", L"0.04"}, {L"spectrum.size", L"5"}}, &sample, true},
    };
    // The built-ins in the library, and those with states of their own.
    std::vector<std::wstring> ids = BuiltInComponents();
    for (const Own &o : own)
        if (std::find(ids.begin(), ids.end(), o.id) == ids.end()) ids.push_back(o.id);
    Picture background;
    background.width = 960;
    background.height = 540;
    background.bgra.assign((size_t)960 * 540 * 4, 255);
    for (size_t i = 0; i < background.bgra.size(); i += 4) background.bgra[i] = background.bgra[i + 1] = background.bgra[i + 2] = 96;
    SkinPreview preview;
    // Drawn as `what` says, its panels on the screen; whether it shows anything.
    auto draw = [&](const std::wstring &id, const std::shared_ptr<const alc::Instance> &instance, bool locked, const data::Snapshot *data,
                    const wchar_t *locale, const char *what, bool *ink) {
        const RegionalFormat format = StandardFormat(locale);
        Picture out;
        std::vector<SkinView::Bound> bounds;
        const bool drawn = preview.Render(background, instance, locked, ClockStyle{}, format, when, &out, &bounds, false, data);
        if (!drawn) std::printf("  %ls, %ls, %s: not drawn\n", id.c_str(), locale, what);
        CHECK(drawn);
        if (!drawn) return false;
        for (const SkinView::Bound &bound : bounds) {
            const D2D1_RECT_F &r = bound.rect;
            const bool on = r.left >= -2.0f && r.top >= -2.0f && r.right <= 962.0f && r.bottom <= 542.0f;
            if (!on) std::printf("  %ls, %ls, %s: %ls at %.0f,%.0f-%.0f,%.0f\n", id.c_str(), locale, what, bound.key.c_str(), r.left, r.top, r.right, r.bottom);
            CHECK(on);
        }
        *ink = false;
        for (size_t i = 0; i < out.bgra.size() && !*ink; i += 4) *ink = out.bgra[i] != 96 || out.bgra[i + 1] != 96 || out.bgra[i + 2] != 96;
        return true;
    };
    for (const std::wstring &id : ids) {
        skin::Skin s;
        CHECK(BuiltInComponent(id, &s) && s.format2);
        if (!s.format2) continue;
        const auto instance = std::make_shared<const alc::Instance>(s.format2, skin::Values{});
        for (const wchar_t *locale : {L"zh-CN", L"zh-TW", L"ja-JP", L"en-US"}) {
            const struct {
                const data::Snapshot *data;
                bool locked;
                const char *what;
            } states[] = {{&sample, true, "sample"}, {&none, true, "no data"}, {&sample, false, "start-up"}};
            for (const auto &state : states) {
                bool ink = false;
                if (!draw(id, instance, state.locked, state.data, locale, state.what, &ink)) continue;
                if (state.data != &sample || !state.locked || std::find(empty.begin(), empty.end(), id) != empty.end()) continue;
                if (!ink) std::printf("  %ls, %ls: nothing shown with the sample data\n", id.c_str(), locale);
                CHECK(ink);
            }
            for (const Own &o : own) {
                if (id != o.id) continue;
                bool ink = false;
                if (!draw(id, std::make_shared<const alc::Instance>(s.format2, o.values), true, o.data, locale, o.what, &ink)) continue;
                if (ink != o.shows) std::printf("  %ls, %ls, %s: %s\n", id.c_str(), locale, o.what, ink ? "shows something" : "shows nothing");
                CHECK(ink == o.shows);
            }
        }
    }
    // The components that show what is written on the Component data page, in their own states: each
    // drawn on a lock screen and on the start-up screen, on the screen and showing something.
    for (const FeedState &state : FeedStates()) {
        skin::Skin s;
        CHECK(BuiltInComponent(state.id, &s) && s.format2);
        if (!s.format2) continue;
        const auto instance = std::make_shared<const alc::Instance>(s.format2, state.values);
        for (const wchar_t *locale : {L"zh-CN", L"zh-TW", L"ja-JP", L"en-US", L"ko-KR"})
            for (const bool locked : {true, false}) {
                Picture out;
                std::vector<SkinView::Bound> bounds;
                const bool drawn = preview.Render(background, instance, locked, ClockStyle{}, StandardFormat(locale), when, &out, &bounds,
                                                  false, &sample, nullptr, &state.store);
                if (!drawn) std::printf("  %ls (%s), %ls: not drawn\n", state.id, state.what, locale);
                CHECK(drawn);
                if (!drawn) continue;
                bool on = !bounds.empty(), ink = false;
                for (const SkinView::Bound &bound : bounds) {
                    const D2D1_RECT_F &r = bound.rect;
                    on = on && r.left >= -2.0f && r.top >= -2.0f && r.right <= 962.0f && r.bottom <= 542.0f;
                }
                for (size_t i = 0; i < out.bgra.size() && !ink; i += 4) ink = out.bgra[i] != 96 || out.bgra[i + 1] != 96 || out.bgra[i + 2] != 96;
                if (!on || !ink) std::printf("  %ls (%s), %ls, %s: %s\n", state.id, state.what, locale, locked ? "lock screen" : "start-up", !on ? "off the screen" : "nothing shown");
                CHECK(on && ink);
            }
    }
    if (SUCCEEDED(co)) CoUninitialize();
}

// The ring spectrum's middle: the cover while there is one, a plain circle as large as the inner
// circle allows otherwise or when set so, and nothing when set so.
TEST(TheRingSpectrumShowsTheCoverOrAPlainCircleInItsMiddle) {
    skin::Skin ring;
    CHECK(BuiltInComponent(L"spectrum_ring", &ring) && ring.format2);
    if (!ring.format2) return;
    const uint64_t utc = 134070000000000000ull;
    data::Snapshot sample = data::Sample(utc), bare = sample;
    bare.cover = {};
    auto middle = [&](const skin::Values &values, const data::Snapshot &data, const skin::Box **circle) -> const skin::Box * {
        alc::Moment m;
        m.local = Day(2026, 11, 27);
        m.data = &data;
        m.format = StandardFormat(L"zh-CN");
        m.locked = true;
        static skin::Resolved drawn;
        drawn = alc::Instance(ring.format2, values).Render(m);
        *circle = nullptr;
        for (const skin::Box *b : boxes::All(drawn, L"span"))
            if (b->style.radius[0][0].pct == 50.0f) *circle = b;
        return boxes::First(drawn, L"img");
    };
    const skin::Box *circle = nullptr;
    // The cover, in a circle of 0.52 x 0.86 of the ring's 3em.
    CHECK(middle({}, sample, &circle) != nullptr && circle != nullptr);
    if (circle) CHECK(std::fabs(circle->style.width.rem - 3.0f * 0.52f * 0.86f) < 0.01f);
    // Without a cover, the plain circle alone; set so, the same.
    CHECK(middle({}, bare, &circle) == nullptr && circle != nullptr);
    CHECK(middle({{L"content.center", L"circle"}}, sample, &circle) == nullptr && circle != nullptr);
    // Nothing in the middle.
    CHECK(middle({{L"content.center", L"none"}}, sample, &circle) == nullptr && circle == nullptr);
}
