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
#include <map>
#include <memory>
#include <cwctype>
#include <cstdio>
#include <string>
#include <vector>

#include "animelogon/alcrender.h"
#include "animelogon/components.h"
#include "animelogon/data.h"
#include "animelogon/hanforms.h"
#include "animelogon/image.h"
#include <fstream>
#include <regex>
#include "animelogon/luaenv.h"
#include "animelogon/material.h"
#include "animelogon/skin.h"
#include "animelogon/skinpreview.h"
#include "animelogon/text.h"
#include "animelogon/zones.h"
#include "lauxlib.h"
#include "lua.h"

#include "boxes.h"
#include "checker.h"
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
// The looks the four components 1.0 had came with until 1.1 gave them new ones (a card, the date above
// the time, thinner figures): the values that draw each as 1.0 drew it, under what a theme gives.
skin::Values AsIn10(const std::wstring &id) {
    // A plate of one colour, without the card's light edge and shadow, as large as it was.
    skin::Values out = {{L"backdrop.fill", L"color"}, {L"backdrop.outline", L"0"}, {L"backdrop.drop", L"0"},
                        {L"backdrop.radius", L"0.45"},  {L"backdrop.padding_x", L"0.7"}, {L"backdrop.padding_y", L"0.5"},
                        {L"backdrop.blur", L"0"}};
    if (id == L"clock") {
        out.insert_or_assign(L"backdrop.radius", L"0.35");
        out.insert_or_assign(L"backdrop.padding_x", L"0.6");
        out.insert_or_assign(L"backdrop.padding_y", L"0.4");
        out.insert({{L"shade", L"on"}, {L"layout.date_position", L"below"}, {L"time.tracking", L"-0.01"}, {L"date.size", L"0.2"},
                    {L"date.opacity", L"1"}, {L"shadow.opacity", L"0"}});
    } else if (id == L"battery" || id == L"media") {
        out.insert({{L"plate", L"off"}, {L"plate_strength", L"0.4"}, {L"shadow.opacity", L"0.5"}, {L"halo.opacity", L"0.22"}});
    } else if (id == L"countdown") {
        out.insert({{L"prefix.weight", L"400"}, {L"prefix.opacity", L"0.85"}, {L"days.weight", L"600"}, {L"unit.weight", L"400"},
                    {L"unit.opacity", L"0.85"}});
    }
    return out;
}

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
    skin::Values values = AsIn10(id);
    for (const auto &[key, value] : Migrated(id, old)) values[key] = value;
    const skin::Resolved drawn = alc::Instance(now.format2, values).Render(m);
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
// A table of named values, as a frontend script's variables or a record among them reach the markup.
expr::Value Record(std::initializer_list<std::pair<const wchar_t *, expr::Value>> fields) {
    auto t = std::make_shared<expr::Table>();
    for (const auto &[name, value] : fields) t->fields[name] = value;
    return expr::Value::Of(t);
}

// What the lunar component's script keeps for a day (its variable `today`): the Gregorian date it is
// for, the lunar date, whether its month is a leap month and the day the last of the year, the solar
// term of the day (0 none), the next one and the days to it.
expr::Value LunarToday(const wchar_t *date, int year, int month, int day, bool leap, bool eve, int term, int next, int days) {
    using expr::Value;
    return Record({{L"today", Record({{L"date", Value::String(date)}, {L"year", Value::Number(year)}, {L"month", Value::Number(month)},
                                      {L"day", Value::Number(day)}, {L"leap", Value::Boolean(leap)}, {L"eve", Value::Boolean(eve)},
                                      {L"term", Value::Number(term)}, {L"next", Value::Number(next)}, {L"days", Value::Number(days)}})}});
}

SYSTEMTIME At(WORD year, WORD month, WORD day, WORD hour, WORD minute) {
    SYSTEMTIME t = Day(year, month, day);
    t.wHour = hour, t.wMinute = minute;
    return t;
}

// The built-in `id` is evaluated at `when`, as the lock screen evaluates it then; skin::Resolve would
// evaluate it at this moment, whatever day the tests run on.
bool Draws(const std::wstring &id, const skin::Values &values, const SYSTEMTIME &when, const RegionalFormat &format) {
    skin::Skin s;
    if (!BuiltInComponent(id, &s) || !s.format2) return false;
    Picture background, out;
    background.width = 480;
    background.height = 270;
    background.bgra.assign((size_t)480 * 270 * 4, 255);
    for (size_t i = 0; i < background.bgra.size(); i += 4) background.bgra[i] = background.bgra[i + 1] = background.bgra[i + 2] = 96;
    alc::Moment m;
    m.local = when;
    m.format = format;
    m.locked = true;
    SkinPreview preview;
    if (!preview.Render(background, alc::Instance(s.format2, values).Render(m), ClockStyle{}, format, when, &out)) return false;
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

// A picture as the library keeps one for a <picture> setting (files.h), `w` x `h` premultiplied BGRA:
// one opaque colour, or, as a cut-out with transparency is, a disc of it on nothing.
data::Picture Chosen(int w, int h, uint8_t b, uint8_t g, uint8_t r, bool disc = false) {
    std::vector<uint8_t> px((size_t)w * h * 4, 0);
    const float radius = std::min(w, h) * 0.4f;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            if (disc && std::hypot(x + 0.5f - w / 2.0f, y + 0.5f - h / 2.0f) > radius) continue;
            uint8_t *p = &px[((size_t)y * w + x) * 4];
            p[0] = b, p[1] = g, p[2] = r, p[3] = 255;
        }
    data::Picture out;
    out.width = w, out.height = h;
    out.id = data::PictureId(w, h, px.data(), px.size());
    out.bgra = std::make_shared<const std::vector<uint8_t>>(std::move(px));
    return out;
}

// How many of a picture's pixels are the colour b, g, r, give or take a little.
size_t PixelsOf(const Picture &picture, uint8_t b, uint8_t g, uint8_t r) {
    size_t n = 0;
    for (size_t i = 0; i + 3 < picture.bgra.size(); i += 4)
        n += std::abs(picture.bgra[i] - b) <= 6 && std::abs(picture.bgra[i + 1] - g) <= 6 && std::abs(picture.bgra[i + 2] - r) <= 6;
    return n;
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

// A countdown added to a theme starts with the next 1 January after the day it is added
// (StartingValues), so that it shows its days on any day, also once its default date has passed and a
// countdown left at it shows nothing. No other component is given anything.
TEST(CountdownStartsWithADayAhead) {
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    CHECK(StartingValues(L"countdown", Day(2026, 12, 2)) == (skin::Values{{L"target", L"2027-01-01"}}));
    CHECK(StartingValues(L"countdown", Day(2026, 12, 31)) == (skin::Values{{L"target", L"2027-01-01"}}));
    CHECK(StartingValues(L"countdown", Day(2027, 1, 1)) == (skin::Values{{L"target", L"2028-01-01"}}));
    for (const std::wstring &id : BuiltInComponents())
        if (id != L"countdown") CHECK(StartingValues(id, Day(2027, 1, 1)).empty());
    const RegionalFormat english = StandardFormat(L"en-US");
    CHECK(!Draws(L"countdown", {}, Day(2027, 3, 5), english));
    for (const SYSTEMTIME &day : {Day(2026, 12, 31), Day(2027, 1, 1), Day(2027, 3, 5), Day(2040, 12, 31)}) {
        const skin::Values start = StartingValues(L"countdown", day);
        skin::Skin countdown;
        CHECK(BuiltInComponent(L"countdown", &countdown) && skin::Accepts(countdown, L"target", start.at(L"target")));
        CHECK(Draws(L"countdown", start, day, english));
    }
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
// or a shade take a frosted glass under it, the spectrum too, its plate off as it comes.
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
    // The plate is a box under the words: shown at the plate's strength, and blurring what
    // is under it (backdrop-filter, half the setting, as the blur's spread) where the blur is set.
    auto plate = [](const skin::Panel &p) -> const skin::Box * {
        if (!p.root) return nullptr;
        for (const skin::Box &b : p.root->children)
            if (b.tag == L"::backdrop") return &b;
        return nullptr;
    };
    // The blur of the card's backdrop filter (made more vivid too, with saturate()).
    auto blur = [](const skin::Box *b) {
        if (b)
            for (const css::Filter &f : b->style.backdropFilter)
                if (f.kind == css::Filter::Kind::Blur) return f.radius.rem;
        return 0.0f;
    };
    for (const wchar_t *id : {L"battery", L"media", L"countdown"}) {
        // Kept while its boxes are looked at: they go with the panel.
        const skin::Panel plain = drawn(id, {{L"plate", L"on"}, {L"backdrop.blur", L"0"}});
        const skin::Box *flat = plate(plain);
        CHECK(flat && flat->style.opacity > 0.0f && blur(flat) == 0.0f);
        const skin::Panel glassy = drawn(id, {{L"plate", L"on"}, {L"backdrop.blur", L"0.5"}});
        CHECK(plate(glassy) && plate(glassy)->style.opacity > 0.0f && blur(plate(glassy)) == 0.25f);
    }
    const skin::Panel shaded = drawn(L"clock", {{L"shade", L"on"}, {L"backdrop.shape", L"plate"}, {L"backdrop.blur", L"0.3"}});
    CHECK(plate(shaded) && plate(shaded)->style.opacity > 0.0f && std::fabs(blur(plate(shaded)) - 0.15f) < 1e-5f &&
          plate(shaded)->style.radius[0][0].rem > 0.0f);
    CHECK(skin::Backdrop(drawn(L"spectrum", {})) == 0.0f);
    const skin::Panel plated = drawn(L"spectrum", {{L"backdrop.opacity", L"0.4"}, {L"backdrop.shape", L"plate"}, {L"backdrop.blur", L"0.2"}});
    CHECK(plate(plated) && std::fabs(plate(plated)->style.opacity - 0.4f) < 1e-5f && std::fabs(blur(plate(plated)) - 0.1f) < 1e-5f);
}

// Each built-in component but the gradient, which covers the screen, takes the ready-made glow, off as it
// comes: named by its panel, or by the spectrum of the two spectra, so that what stands in the ring's
// middle does not glow with it.
TEST(BuiltInsTakeAGlow) {
    const data::Snapshot laptop = Laptop();
    for (const std::wstring &id : BuiltInComponents()) {
        if (id == L"gradient") continue;
        skin::Skin s;
        CHECK(BuiltInComponent(id, &s) && s.format2);
        if (!s.format2) continue;
        const alc::Group *g = s.format2->FindGroup(L"glow");
        const alc::Setting *strength = s.format2->FindSetting(L"glow.strength");
        if (!g || !strength) std::printf("  %ls: no glow\n", id.c_str());
        CHECK(g && g->preset == alc::Preset::Glow && g->properties && strength && strength->fallback == L"0");
        alc::Moment m;
        m.local = Day(2026, 11, 27);
        m.format = StandardFormat(L"en-US");
        m.data = &laptop;
        m.locked = true;
        // The glows of its panels, and of its spectrum.
        auto glows = [&](const skin::Values &values) {
            const skin::Resolved r = alc::Instance(s.format2, values).Render(m);
            size_t panels = 0, spectra = 0;
            for (const skin::Panel &p : r.panels) panels += p.glows.size();
            for (const skin::Box *b : boxes::All(r, L"spectrum")) spectra += b->glows.size();
            return std::make_pair(panels, spectra);
        };
        CHECK(glows({}) == std::make_pair((size_t)0, (size_t)0));
        // One that shows nothing with this data has nothing to glow; that each names it is in what it is written of.
        const bool bands = id == L"spectrum" || id == L"spectrum_ring";
        const auto lit = glows({{L"glow.strength", L"2"}});
        const bool shown = !alc::Instance(s.format2, {}).Render(m).panels.empty();
        if (shown) CHECK(lit == std::make_pair((size_t)(bands ? 0 : 1), (size_t)(bands ? 1 : 0)));
        bool named = false;
        for (const alc::Node *panel : alc::PanelNodes(s.format2->markup)) {
            const alc::Attribute *extend = panel->Find(L"extend");
            named = named || (extend && (L" " + extend->literal + L" ").find(L" glow ") != std::wstring::npos);
        }
        CHECK(named == !bands);
    }
}

// A card is drawn round what a component shows, never round nothing: the battery on a desktop with no
// battery, and what is playing while nothing plays, show no card, as they show no words.
TEST(BuiltInsDrawNoEmptyCard) {
    const data::Snapshot desktop = Desktop(), quiet = Laptop(), laptop = Laptop(), paused = Paused(false);
    auto shade = [&](const std::wstring &id, const data::Snapshot &data) {
        skin::Skin s;
        if (!BuiltInComponent(id, &s) || !s.format2) return -1.0f;
        alc::Moment m;
        m.local = Day(2026, 11, 27);
        m.format = StandardFormat(L"en-US");
        m.data = &data;
        m.locked = true;
        const skin::Resolved r = alc::Instance(s.format2, {}).Render(m);
        return r.panels.empty() ? 0.0f : skin::Backdrop(r.panels[0]);
    };
    CHECK(shade(L"battery", desktop) == 0.0f && shade(L"battery", laptop) > 0.0f);
    CHECK(shade(L"media", quiet) == 0.0f && shade(L"media", paused) > 0.0f);
}

// What is switched off in the media component takes no room: with the icon, the bar and the time off, a
// track whose position is known looks as one whose is not; with the artist and album off, a track that
// names them looks as one that does not. Any one of them on, it shows.
TEST(MediaLeavesNoRoomForWhatIsOff) {
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const data::Snapshot full = Paused(true);
    data::Snapshot untimed = full, unnamed = full;
    untimed.media.position = untimed.media.duration = 0.0;  // not known
    unnamed.media.artist.clear();
    unnamed.media.album.clear();
    Picture background;
    background.width = 960;
    background.height = 540;
    background.bgra.assign((size_t)960 * 540 * 4, 255);
    SkinPreview preview;
    auto draw = [&](const skin::Values &values, const data::Snapshot &data) {
        skin::Skin s;
        Picture out;
        CHECK(BuiltInComponent(L"media", &s) && s.format2);
        if (s.format2)
            CHECK(preview.Render(background, std::make_shared<const alc::Instance>(s.format2, values), true, ClockStyle{},
                                 StandardFormat(L"en-US"), Day(2026, 11, 27), &out, nullptr, false, &data));
        return out.bgra;
    };
    const auto off = [](std::initializer_list<const wchar_t *> names) {
        skin::Values values;
        for (const wchar_t *name : names) values[std::wstring(L"content.") + name] = L"false";
        return values;
    };
    CHECK(draw(off({L"icon", L"progress", L"time"}), full) == draw(off({L"icon", L"progress", L"time"}), untimed));
    CHECK(draw(off({L"artist", L"album"}), full) == draw(off({L"artist", L"album"}), unnamed));
    for (const auto &two : {off({L"icon", L"progress"}), off({L"icon", L"time"}), off({L"progress", L"time"})})
        CHECK(draw(two, full) != draw(two, untimed));
    CHECK(draw(off({L"album"}), full) != draw(off({L"album"}), unnamed));
    if (SUCCEEDED(co)) CoUninitialize();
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
    // A contact card and a text with nothing written in them yet, a to-do list and a note with nothing
    // on the Component data page, and a photo frame with no picture chosen (their states with data and
    // pictures are drawn below).
    const std::vector<std::wstring> empty = {L"contact", L"text", L"todo", L"note", L"photo"};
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
        {L"spectrum_ring", "a plain circle", {{L"center.content", L"circle"}}, &sample, true},
        {L"spectrum_ring", "a picture, none chosen", {{L"center.content", L"picture"}}, &sample, true},
        {L"spectrum_ring", "nothing in the middle", {{L"center.content", L"none"}}, &sample, true},
        {L"spectrum_ring", "no cover", {}, &bare, true},
        {L"spectrum_ring", "nothing playing", {}, &silent, true},
        {L"spectrum_ring", "inward", {{L"direction", L"down"}}, &sample, true},
        {L"spectrum_ring", "both ways, bass at the top", {{L"direction", L"both"}, {L"spectrum.bass", L"left"}}, &sample, true},
        {L"spectrum_ring", "with a border, large", {{L"center.border", L"0.04"}, {L"spectrum.size", L"5"}}, &sample, true},
        {L"spectrum_ring", "blocks with a track", {{L"mode", L"blocks"}, {L"spectrum.track_opacity", L"0.2"}}, &sample, true},
        {L"spectrum_ring", "dots, turning", {{L"mode", L"dots"}, {L"spin", L"on"}}, &sample, true},
        {L"spectrum_ring", "a line both ways", {{L"mode", L"line"}, {L"direction", L"both"}}, &sample, true},
        {L"spectrum_ring", "an area turning back", {{L"mode", L"area"}, {L"spin", L"on"}, {L"spin_direction", L"counterclockwise"}}, &sample, true},
        {L"spectrum_ring", "a line following each band, no glow", {{L"mode", L"line"}, {L"waves", L"0"}, {L"glow", L"0"}}, &sample, true},
        {L"spectrum_ring", "an area in many waves", {{L"mode", L"area"}, {L"area_waves", L"16"}}, &sample, true},
        {L"spectrum_ring", "nothing in the middle, switched off", {{L"center.middle", L"false"}}, &sample, true},
        {L"spectrum_ring", "a line whose crests travel back fast", {{L"mode", L"line"}, {L"wave_speed", L"-20"}}, &sample, true},
        {L"spectrum", "a glowing line", {{L"mode", L"line"}, {L"glow", L"0.8"}}, &sample, true},
        {L"spectrum", "blocks by height", {{L"mode", L"blocks"}, {L"gradient", L"level"}, {L"spectrum.track_opacity", L"0.2"}}, &sample, true},
        {L"spectrum", "dots both ways", {{L"mode", L"dots"}, {L"direction", L"both"}}, &sample, true},
        // The cover card with the cover on the right, and the clock whose digits fade.
        {L"media_card", "the cover on the right", {{L"layout.direction", L"reverse"}}, &sample, true},
        {L"media_card", "the cover on the right, no cover", {{L"layout.direction", L"reverse"}}, &bare, true},
        {L"clock", "digits that fade", {{L"change.effect", L"fade"}}, &sample, true},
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
    // The states of their own the lunar calendar, the world clock and sunrise and sunset come in, each
    // in the five lock screen languages with the sample data, the first of each on the start-up screen
    // too: drawn, on the screen, and showing something -- but the lunar calendar with a day kept from an
    // earlier screen, which shows nothing until its script has worked out today. What they compute is
    // tested on its own below.
    const struct {
        const wchar_t *id;
        const char *what;
        SYSTEMTIME when;
        skin::Values values;
        expr::Value variables;  // the interface script's, as it left them
        bool shows;
    } states[] = {
        {L"lunar", "a sample day, before its script has run", Day(2026, 12, 2), {}, {}, true},
        {L"lunar", "the Spring Festival", Day(2026, 2, 17), {}, LunarToday(L"2026-02-17", 2026, 1, 1, false, false, 0, 4, 1), true},
        {L"lunar", "New Year's Eve, the 29th", Day(2026, 2, 16), {}, LunarToday(L"2026-02-16", 2025, 12, 29, false, true, 0, 4, 2), true},
        {L"lunar", "a leap month", Day(2025, 7, 25), {}, LunarToday(L"2025-07-25", 2025, 6, 1, true, false, 0, 15, 13), true},
        {L"lunar", "a solar term's day", Day(2026, 11, 22), {}, LunarToday(L"2026-11-22", 2026, 10, 14, false, false, 22, 23, 15), true},
        {L"lunar", "the Mid-Autumn Festival, not highlighted", Day(2026, 9, 25), {{L"content.highlight", L"false"}},
         LunarToday(L"2026-09-25", 2026, 8, 15, false, false, 0, 18, 13), true},
        {L"lunar", "the date alone", Day(2026, 12, 2), {{L"content.year", L"false"}, {L"content.next", L"false"}},
         LunarToday(L"2026-12-02", 2026, 10, 24, false, false, 0, 23, 5), true},
        {L"lunar", "a day kept from an earlier screen", Day(2026, 12, 2), {}, LunarToday(L"2026-12-01", 2026, 10, 23, false, false, 0, 23, 6), false},
        {L"world_clock", "four cities", Day(2026, 12, 2), {}, {}, true},
        {L"world_clock", "half-hour zones, side by side", Day(2026, 12, 2),
         {{L"city1", L"28.61,77.21"}, {L"city2", L"27.70,85.32"}, {L"layout.direction", L"row"}}, {}, true},
        {L"world_clock", "two cities as daylight saving starts in New York", At(2026, 3, 8, 9, 0), {{L"third", L"false"}, {L"fourth", L"false"}}, {}, true},
        {L"world_clock", "around midnight, without the difference or the icons", At(2026, 12, 31, 23, 59),
         {{L"content.difference", L"false"}, {L"content.daynight", L"false"}}, {}, true},
        {L"sun", "Beijing", Day(2026, 12, 2), {}, {}, true},
        {L"sun", "with the place and the day's length", At(2026, 6, 21, 9, 0), {{L"content.place", L"true"}, {L"content.length", L"true"}}, {}, true},
        {L"sun", "polar day in Tromso", Day(2026, 6, 21), {{L"place", L"69.65,18.96"}}, {}, true},
        {L"sun", "polar night in Tromso", Day(2026, 12, 21), {{L"place", L"69.65,18.96"}}, {}, true},
    };
    std::wstring last;
    for (const auto &state : states) {
        skin::Skin s;
        CHECK(BuiltInComponent(state.id, &s) && s.format2);
        if (!s.format2) continue;
        const bool first = last != state.id;
        last = state.id;
        const auto instance = std::make_shared<const alc::Instance>(s.format2, state.values);
        preview.SetScript(state.variables);
        for (const wchar_t *locale : {L"zh-CN", L"zh-TW", L"ja-JP", L"en-US", L"ko-KR"})
            for (const bool locked : {true, false}) {
                if (!locked && !first) continue;
                Picture out;
                std::vector<SkinView::Bound> bounds;
                const bool drawn = preview.Render(background, instance, locked, ClockStyle{}, StandardFormat(locale), state.when, &out, &bounds, false, &sample);
                if (!drawn) std::printf("  %ls, %s, %ls: not drawn\n", state.id, state.what, locale);
                CHECK(drawn);
                if (!drawn) continue;
                for (const SkinView::Bound &bound : bounds) {
                    const D2D1_RECT_F &r = bound.rect;
                    const bool on = r.left >= -2.0f && r.top >= -2.0f && r.right <= 962.0f && r.bottom <= 542.0f;
                    if (!on) std::printf("  %ls, %s, %ls: %ls at %.0f,%.0f-%.0f,%.0f\n", state.id, state.what, locale, bound.key.c_str(), r.left, r.top, r.right, r.bottom);
                    CHECK(on);
                }
                bool ink = false;
                for (size_t i = 0; i < out.bgra.size() && !ink; i += 4) ink = out.bgra[i] != 96 || out.bgra[i + 1] != 96 || out.bgra[i + 2] != 96;
                if (ink != state.shows) std::printf("  %ls, %s, %ls: %s\n", state.id, state.what, locale, ink ? "shown" : "nothing shown");
                CHECK(ink == state.shows);
            }
    }
    preview.SetScript({});
    // The photo frame with a picture chosen, its pixels under its value as the lock screen reads them
    // from the library: a landscape, a portrait and a cut-out with transparency in each shape; a
    // caption in Chinese and in English; turned to either end; shown whole over a blurred copy of
    // itself, over a colour and over nothing; in the picture's own proportions, and as a sticker with an
    // outline. Each in the five lock screen languages, the first of them on the start-up screen too:
    // drawn, on the screen, and showing its picture.
    skin::Skin photo;
    CHECK(BuiltInComponent(L"photo", &photo) && photo.format2);
    if (photo.format2) {
        const std::wstring landscape(64, L'a'), portrait(64, L'b'), cutout(64, L'c');
        struct Colour {
            uint8_t b, g, r;
        };
        const std::map<std::wstring, Colour> colours = {{landscape, {0, 128, 255}}, {portrait, {160, 160, 0}}, {cutout, {255, 0, 255}}};
        auto chosen = std::make_shared<std::map<std::wstring, data::Picture>>();
        (*chosen)[alc::PictureValue(landscape)] = Chosen(320, 240, 0, 128, 255);
        (*chosen)[alc::PictureValue(portrait)] = Chosen(240, 320, 160, 160, 0);
        (*chosen)[alc::PictureValue(cutout)] = Chosen(256, 256, 255, 0, 255, true);
        const struct {
            const std::wstring &picture;
            const char *what;
            skin::Values values;
        } framed[] = {
            {landscape, "a landscape, rounded", {{L"shape", L"rounded"}}},
            {portrait, "a portrait, rounded", {{L"shape", L"rounded"}}},
            {cutout, "a cut-out, rounded", {{L"shape", L"rounded"}}},
            {landscape, "a landscape, round", {{L"shape", L"circle"}}},
            {portrait, "a portrait, round", {{L"shape", L"circle"}}},
            {cutout, "a cut-out, round", {{L"shape", L"circle"}}},
            {landscape, "a landscape, an instant photo", {}},
            {portrait, "a portrait, an instant photo", {}},
            {cutout, "a cut-out, an instant photo", {}},
            {landscape, "a caption in Chinese", {{L"words", L"去年夏天，海边"}}},
            {landscape, "a caption in English", {{L"words", L"Summer by the sea"}}},
            {landscape, "turned 8 degrees anticlockwise", {{L"p1.rotate", L"-8"}}},
            {landscape, "turned 8 degrees clockwise", {{L"p1.rotate", L"8"}}},
            {portrait, "whole, over a blurred copy", {{L"shape", L"rounded"}, {L"fit", L"contain"}}},
            {portrait, "whole, over a colour", {{L"shape", L"rounded"}, {L"fit", L"contain"}, {L"mat", L"color"}}},
            {portrait, "whole and round, over nothing", {{L"shape", L"circle"}, {L"fit", L"contain"}, {L"mat", L"none"}}},
            {portrait, "in its own proportions", {{L"ratio", L"original"}}},
            {cutout, "a sticker with an outline", {{L"ratio", L"original"}, {L"shape", L"rounded"}, {L"frame.outline", L"0.06"}}},
        };
        preview.SetPictures(chosen);
        for (const auto &state : framed) {
            skin::Values values = state.values;
            values[L"photo"] = state.picture;
            const auto instance = std::make_shared<const alc::Instance>(photo.format2, values);
            const Colour c = colours.at(state.picture);
            for (const wchar_t *locale : {L"zh-CN", L"zh-TW", L"ja-JP", L"en-US", L"ko-KR"})
                for (const bool locked : {true, false}) {
                    if (!locked && locale != std::wstring(L"zh-CN")) continue;
                    Picture out;
                    std::vector<SkinView::Bound> bounds;
                    const bool drawn = preview.Render(background, instance, locked, ClockStyle{}, StandardFormat(locale), when, &out, &bounds, false, &sample);
                    if (!drawn) std::printf("  photo, %s, %ls: not drawn\n", state.what, locale);
                    CHECK(drawn);
                    if (!drawn) continue;
                    bool on = !bounds.empty();
                    for (const SkinView::Bound &bound : bounds) {
                        const D2D1_RECT_F &r = bound.rect;
                        on = on && r.left >= -2.0f && r.top >= -2.0f && r.right <= 962.0f && r.bottom <= 542.0f;
                    }
                    // Most of a 178-pixel frame (5.5em at 6 % of 540) is the picture's own colour.
                    const size_t shown = PixelsOf(out, c.b, c.g, c.r);
                    if (!on || shown < 5000)
                        std::printf("  photo, %s, %ls, %s: %s, %zu pixels of the picture\n", state.what, locale, locked ? "lock screen" : "start-up",
                                    on ? "on the screen" : "off the screen", shown);
                    CHECK(on && shown >= 5000);
                }
        }
        // In its own proportions the frame is as tall as the picture makes it: a portrait's taller than
        // a landscape's, both as wide.
        auto box = [&](const std::wstring &picture) {
            Picture out;
            std::vector<SkinView::Bound> bounds;
            const auto instance = std::make_shared<const alc::Instance>(photo.format2, skin::Values{{L"photo", picture}, {L"ratio", L"original"}, {L"p1.rotate", L"0"}});
            D2D1_RECT_F all{1e9f, 1e9f, -1e9f, -1e9f};
            if (preview.Render(background, instance, true, ClockStyle{}, StandardFormat(L"en-US"), when, &out, &bounds, false, &sample))
                for (const SkinView::Bound &b : bounds)
                    all = {std::min(all.left, b.rect.left), std::min(all.top, b.rect.top), std::max(all.right, b.rect.right), std::max(all.bottom, b.rect.bottom)};
            return all;
        };
        const D2D1_RECT_F wide = box(landscape), tall = box(portrait);
        CHECK(std::fabs((wide.right - wide.left) - (tall.right - tall.left)) < 2.0f && (tall.bottom - tall.top) > (wide.bottom - wide.top) + 50.0f);
        // With no picture chosen, or one whose pixels the library has not got, nothing on the lock screen
        // or at startup; the sample, where asked for as the component library's card and the theme page's
        // stage ask, with none chosen.
        auto shows = [&](const skin::Values &values, bool locked) {
            Picture out;
            const auto instance = std::make_shared<const alc::Instance>(photo.format2, values);
            if (!preview.Render(background, instance, locked, ClockStyle{}, StandardFormat(L"zh-CN"), when, &out, nullptr, false, &sample)) return true;
            for (size_t i = 0; i < out.bgra.size(); i += 4)
                if (out.bgra[i] != 96 || out.bgra[i + 1] != 96 || out.bgra[i + 2] != 96) return true;
            return false;
        };
        for (const bool locked : {true, false}) CHECK(!shows({}, locked) && !shows({{L"photo", std::wstring(64, L'd')}}, locked));
        auto samples = std::make_shared<std::map<std::wstring, data::Picture>>(*chosen);
        (*samples)[alc::kSamplePicture] = data::SamplePhoto();
        preview.SetPictures(samples, true);
        CHECK(shows({}, true) && shows({{L"photo", landscape}}, true));
        preview.SetPictures(nullptr);
    }
    if (SUCCEEDED(co)) CoUninitialize();
}

// The photo frame's caption is drawn as any words are: Han characters in it are drawn on an English lock
// screen exactly as on a Chinese one when that is the person's language (hanforms.h), and in their own
// forms on a Japanese one.
TEST(ThePhotoFramesCaptionTakesTheHanFormsOfOtherWords) {
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    skin::Skin photo;
    CHECK(BuiltInComponent(L"photo", &photo) && photo.format2);
    if (photo.format2) {
        const std::wstring id(64, L'a');
        auto chosen = std::make_shared<std::map<std::wstring, data::Picture>>();
        (*chosen)[alc::PictureValue(id)] = Chosen(320, 240, 0, 128, 255);
        Picture background;
        background.width = 960;
        background.height = 540;
        background.bgra.assign((size_t)960 * 540 * 4, 255);
        for (size_t i = 0; i < background.bgra.size(); i += 4) background.bgra[i] = background.bgra[i + 1] = background.bgra[i + 2] = 96;
        SkinPreview preview;
        preview.SetPictures(chosen);
        auto draw = [&](const wchar_t *words, const wchar_t *locale) {
            Picture out;
            const auto instance = std::make_shared<const alc::Instance>(
                photo.format2, skin::Values{{L"photo", id}, {L"words", words}, {L"caption.size", L"0.6"}, {L"p1.rotate", L"0"}});
            if (!preview.Render(background, instance, true, ClockStyle{}, StandardFormat(locale), Day(2026, 11, 27), &out)) return std::vector<uint8_t>{};
            return out.bgra;
        };
        han::Use(L"zh-CN");
        const wchar_t *words = L"海边的直路";
        const std::vector<uint8_t> zh = draw(words, L"zh-CN"), en = draw(words, L"en-US"), ja = draw(words, L"ja-JP"), bare = draw(L"", L"zh-CN");
        CHECK(!zh.empty() && en == zh && bare != zh);
        CHECK(!ja.empty() && ja != zh);  // other glyphs: the comparison can fail
        han::Use(L"");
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
    CHECK(middle({{L"center.content", L"circle"}}, sample, &circle) == nullptr && circle != nullptr);
    // Nothing in the middle.
    CHECK(middle({{L"center.content", L"none"}}, sample, &circle) == nullptr && circle == nullptr);
}

namespace {

// The lunar component's interface script, run once in a Lua state of its own as the screen starts it
// (its every() and after() do nothing here), for its functions lunarDate and solarTerm.
class LunarScript {
public:
    LunarScript() {
        skin::Skin s;
        if (!state_.ok() || !BuiltInComponent(L"lunar", &s) || !s.format2 || !s.format2->frontend) return;
        std::string error;
        ok_ = Run("function every() end function after() end function onChange() end", "stubs", 1, &error) &&
              Run(ToUtf8(s.format2->frontend->source), "lunar.alc", s.format2->frontend->line, &error);
        if (!ok_) std::printf("  lunar.alc: %s\n", error.c_str());
    }
    bool ok() const { return ok_; }
    // What a chunk returns, as text.
    std::string Value(const std::string &chunk) {
        std::string error;
        if (!state_.Load(chunk, "test", 1, &error)) return "compile: " + error;
        if (lua_pcall(state_.L(), 0, 1, 0) != LUA_OK) {
            const std::string out = std::string("error: ") + (lua_tostring(state_.L(), -1) ? lua_tostring(state_.L(), -1) : "?");
            lua_pop(state_.L(), 1);
            return out;
        }
        size_t n = 0;
        const char *text = luaL_tolstring(state_.L(), -1, &n);
        std::string out(text, n);
        lua_pop(state_.L(), 2);
        return out;
    }
    // lunarDate(y, m, d) as "year month day", then " leap" for a leap month and " last" for the last day
    // of the year; "nil" outside the table.
    std::string Date(int y, int m, int d) {
        char chunk[256];
        snprintf(chunk, sizeof chunk,
                 "local l = lunarDate(%d, %d, %d) if not l then return 'nil' end "
                 "return string.format('%%d %%d %%d', l.year, l.month, l.day) .. (l.leap and ' leap' or '') .. (l.last and ' last' or '')",
                 y, m, d);
        return Value(chunk);
    }
    // solarTerm(y, m, d) as "term next days": the day's term (0 none), the next one and the days to it.
    std::string Term(int y, int m, int d) {
        char chunk[160];
        snprintf(chunk, sizeof chunk, "local a, b, c = solarTerm(%d, %d, %d) return string.format('%%d %%d %%d', a, b or 0, c or 0)", y, m, d);
        return Value(chunk);
    }

private:
    bool Run(const std::string &source, const std::string &chunk, int line, std::string *error) {
        if (!state_.Load(source, chunk, line, error)) return false;
        if (lua_pcall(state_.L(), 0, 0, 0) == LUA_OK) return true;
        *error = lua_tostring(state_.L(), -1) ? lua_tostring(state_.L(), -1) : "?";
        lua_pop(state_.L(), 1);
        return false;
    }
    luaenv::State state_;
    bool ok_ = false;
};

// The numbers of every "h:mm" in `words`, as minutes from midnight, in order.
std::vector<int> Times(const std::wstring &words) {
    std::vector<int> out;
    const std::wregex time(L"(\\d{1,2}):(\\d{2})");
    for (std::wsregex_iterator i(words.begin(), words.end(), time), end; i != end; ++i)
        out.push_back(std::stoi((*i)[1].str()) * 60 + std::stoi((*i)[2].str()));
    return out;
}

// The moment y-m-d h:m UTC, as FILETIME ticks, and this computer's clock then.
uint64_t Utc(int y, int mo, int d, int h, int mi) {
    SYSTEMTIME t{};
    t.wYear = (WORD)y, t.wMonth = (WORD)mo, t.wDay = (WORD)d, t.wHour = (WORD)h, t.wMinute = (WORD)mi;
    FILETIME f{};
    SystemTimeToFileTime(&t, &f);
    return (uint64_t)f.dwHighDateTime << 32 | f.dwLowDateTime;
}
alc::Moment Here(uint64_t utc) {
    const FILETIME f{(DWORD)(utc & 0xFFFFFFFFu), (DWORD)(utc >> 32)};
    SYSTEMTIME u{};
    DYNAMIC_TIME_ZONE_INFORMATION d{};
    GetDynamicTimeZoneInformation(&d);
    FileTimeToSystemTime(&f, &u);
    alc::Moment m;
    SystemTimeToTzSpecificLocalTimeEx(&d, &u, &m.local);
    m.utc = utc;
    m.format = StandardFormat(L"zh-CN");
    m.style.hours = ClockHours::H24;
    m.locked = true;
    return m;
}

// The words a built-in component draws with `values` at `m`, and with its script's `variables`.
std::wstring BuiltInWords(const std::wstring &id, const skin::Values &values, alc::Moment m, const expr::Value &variables = {}) {
    skin::Skin s;
    if (!BuiltInComponent(id, &s) || !s.format2) return L"(no component)";
    m.script = &variables;
    return boxes::Words(alc::Instance(s.format2, values).Render(m));
}

}  // namespace

// The lunar date of a Gregorian date, and its solar term, as the Hong Kong Observatory's Gregorian-lunar
// calendar conversion tables (www.hko.gov.hk, T<year>c.txt) give them, on days picked from many years:
// Spring Festivals, leap months, months of 29 and 30 days, New Year's Eves, solar terms falling within
// minutes of midnight, the months .NET's calendar puts a day apart from the Observatory's (2057, 2089,
// 2097) and those the Observatory dates by Beijing's own time before 1929 (1914, 1916, 1920). Then every
// day the tables cover, one after the other: each day follows from the one before, every Gregorian year
// has its 24 solar terms, and outside the tables there is no date.
TEST(LunarDatesAreTheHongKongObservatorysTables) {
    LunarScript lunar;
    CHECK(lunar.ok());
    if (!lunar.ok()) return;
    const struct {
        int y, m, d;
        const char *lunar;  // year month day, " leap", " last"
        int term;           // the day's solar term, 0 none
    } days[] = {
        {1901, 1, 1, "1900 11 11", 0},          // 十一
        {1901, 1, 20, "1900 12 1", 0},          // 十二月
        {1901, 2, 19, "1901 1 1", 4},           // 正月, 雨水
        {1911, 7, 26, "1911 6 1 leap", 0},      // 閏六月
        {1911, 8, 24, "1911 7 1", 16},          // 七月, 處暑
        {1911, 5, 7, "1911 4 9", 9},            // 初九, 立夏 (0.6 minutes after midnight)
        {1912, 1, 7, "1911 11 19", 1},          // 十九, 小寒
        {1914, 11, 17, "1914 10 1", 0},         // 十月 (by Beijing's time; the new moon is 00:02 UTC+8 on the 18th)
        {1914, 11, 18, "1914 10 2", 0},
        {1914, 6, 23, "1914 5 1 leap", 0},      // 閏五月
        {1916, 2, 2, "1915 12 29 last", 0},     // 廿九, New Year's Eve
        {1916, 2, 3, "1916 1 1", 0},            // 正月
        {1917, 3, 23, "1917 2 1 leap", 0},      // 閏二月
        {1917, 5, 21, "1917 4 1", 10},          // 四月, 小滿
        {1920, 11, 10, "1920 10 1", 0},         // 十月
        {1920, 2, 20, "1920 1 1", 4},           // 正月, 雨水
        {1923, 2, 16, "1923 1 1", 0},           // 正月
        {1923, 2, 19, "1923 1 4", 4},           // 初四, 雨水 (23:59.9)
        {1951, 12, 23, "1951 11 25", 24},       // 廿五, 冬至 (00:00.1)
        {1951, 12, 28, "1951 12 1", 0},         // 十二月
        {1979, 1, 21, "1978 12 23", 2},         // 廿三, 大寒 (00:00.0)
        {1979, 1, 28, "1979 1 1", 0},           // 正月
        {1984, 2, 2, "1984 1 1", 0},            // 正月
        {1984, 11, 23, "1984 10 1 leap", 0},    // 閏十月
        {1984, 12, 22, "1984 11 1", 24},        // 十一月, 冬至
        {2008, 5, 21, "2008 4 17", 10},         // 十七, 小滿
        {2014, 3, 6, "2014 2 6", 5},            // 初六, 驚蟄
        {2021, 12, 21, "2021 11 18", 24},       // 十八, 冬至 (23:59.3)
        {2025, 7, 25, "2025 6 1 leap", 0},      // 閏六月
        {2025, 8, 23, "2025 7 1", 16},          // 七月, 處暑
        {2026, 2, 16, "2025 12 29 last", 0},    // 廿九, New Year's Eve
        {2026, 2, 17, "2026 1 1", 0},           // 正月
        {2026, 2, 18, "2026 1 2", 4},           // 初二, 雨水 (23:52)
        {2026, 4, 5, "2026 2 18", 7},           // 十八, 清明
        {2026, 12, 2, "2026 10 24", 0},         // 廿四
        {2026, 12, 7, "2026 10 29", 23},        // 廿九, 大雪
        {2026, 12, 22, "2026 11 14", 24},       // 十四, 冬至
        {2033, 12, 21, "2033 11 30", 24},       // 三十, 冬至
        {2033, 12, 22, "2033 11 1 leap", 0},    // 閏十一月
        {2051, 2, 11, "2051 1 1", 0},           // 正月
        {2051, 3, 20, "2051 2 8", 6},           // 初八, 春分 (23:58.9)
        {2057, 9, 27, "2057 8 29", 0},          // the eighth month has 29 days ...
        {2057, 9, 28, "2057 9 1", 0},           // ... and the ninth starts on the 28th (.NET: 29th)
        {2057, 1, 5, "2056 12 1", 1},           // 十二月, 小寒
        {2084, 3, 19, "2084 2 13", 6},          // 十三, 春分
        {2084, 2, 6, "2084 1 1", 0},            // 正月
        {2089, 9, 3, "2089 7 29", 0},           // the seventh month has 29 days ...
        {2089, 9, 4, "2089 8 1", 0},            // ... and the eighth starts on the 4th (.NET: 5th)
        {2097, 8, 7, "2097 7 1", 0},            // 七月 (.NET: the 8th)
        {2097, 2, 12, "2097 1 1", 0},           // 正月
        {2097, 1, 4, "2096 11 21", 1},          // 廿一, 小寒
        {2100, 12, 30, "2100 11 30", 0},        // 三十
        {2100, 12, 31, "2100 12 1", 0},         // 十二月
    };
    for (const auto &day : days) {
        const std::string date = lunar.Date(day.y, day.m, day.d);
        const std::string term = lunar.Term(day.y, day.m, day.d);
        const bool right = date == day.lunar && std::stoi(term) == day.term;
        if (!right) std::printf("  %04d-%02d-%02d: %s, term %s; the Observatory: %s, term %d\n", day.y, day.m, day.d, date.c_str(), term.c_str(), day.lunar, day.term);
        CHECK(right);
    }
    // The next term and the days to it: this month's second, then next month's first, into the next year.
    CHECK(lunar.Term(2026, 12, 2) == "0 23 5");
    CHECK(lunar.Term(2026, 12, 7) == "23 24 15");
    CHECK(lunar.Term(2026, 12, 25) == "0 1 11");
    CHECK(lunar.Term(2026, 2, 17) == "0 4 1");
    // The ends of the tables: lunar 1900 from 31 January 1900, lunar 2100 to 28 January 2101.
    CHECK(lunar.Date(1900, 1, 30) == "nil");
    CHECK(lunar.Date(1900, 1, 31) == "1900 1 1");
    CHECK(lunar.Date(2101, 1, 28) == "2100 12 29 last");
    CHECK(lunar.Date(2101, 1, 29) == "nil");
    // Every day in between follows from the one before: the next day of its month, or the first of the
    // month after (a leap month after the month it repeats, the first month after the last day of the
    // year); 2,486 months in all; and each Gregorian year from 1900 to 2100 has 24 days of solar terms.
    const std::string walk = lunar.Value(R"(
        local function after(y, m, d)
          local leap = (y % 4 == 0 and y % 100 ~= 0) or y % 400 == 0
          local length = ({31, leap and 29 or 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31})[m]
          if d < length then return y, m, d + 1 elseif m < 12 then return y, m + 1, 1 else return y + 1, 1, 1 end
        end
        -- 1900's Minor Cold and Major Cold fall before its lunar new year, where the walk starts.
        local y, m, d = 1900, 1, 31
        local before, months, wrong, terms, short = lunarDate(y, m, d), 1, 0, 2, 0
        while true do
          y, m, d = after(y, m, d)
          if m == 1 and d == 1 then
            if terms ~= 24 then short = short + 1 end
            terms = 0
          end
          if y <= 2100 and solarTerm(y, m, d) > 0 then terms = terms + 1 end
          local l = lunarDate(y, m, d)
          if not l then break end
          local fine
          if l.day == 1 then
            months = months + 1
            fine = before.day == 29 or before.day == 30
            if l.leap then fine = fine and l.month == before.month and not before.leap and l.year == before.year
            elseif l.month == 1 then fine = fine and before.last and l.year == before.year + 1
            else fine = fine and l.month == before.month + 1 and l.year == before.year and not before.last end
          else
            fine = l.year == before.year and l.month == before.month and l.leap == before.leap and l.day == before.day + 1
          end
          if not fine then wrong = wrong + 1 end
          before = l
        end
        return string.format('%04d-%02d-%02d %d %d %d', y, m, d, months, wrong, short))");
    if (walk != "2101-01-29 2486 0 0") std::printf("  walked: %s\n", walk.c_str());
    CHECK(walk == "2101-01-29 2486 0 0");
}

// What the lunar component shows of what its script worked out: the date in words, the festival, the
// year and the solar term; a sample day before its script has run (as in the settings app's previews);
// nothing for a day kept from an earlier screen, or outside the tables.
TEST(LunarComponentShowsWhatItsScriptWorkedOut) {
    alc::Moment m;
    m.format = StandardFormat(L"zh-CN");
    m.locked = true;
    // Each part of a line is a flex item, so a row of its own here: "a|b".
    auto shows = [&](const SYSTEMTIME &day, const skin::Values &values, const expr::Value &variables, const std::wstring &expected) {
        m.local = day;
        const std::wstring words = BuiltInWords(L"lunar", values, m, variables);
        if (words != expected) std::printf("  \"%s\", not \"%s\"\n", ToUtf8(words).c_str(), ToUtf8(expected).c_str());
        return words == expected;
    };
    CHECK(shows(Day(2026, 2, 16), {}, LunarToday(L"2026-02-16", 2025, 12, 29, false, true, 0, 4, 2), L"农历腊月廿九|除夕|乙巳蛇年 ·|距雨水还有 2 天"));
    CHECK(shows(Day(2025, 7, 25), {}, LunarToday(L"2025-07-25", 2025, 6, 1, true, false, 0, 15, 13), L"农历闰六月初一|乙巳蛇年 ·|距立秋还有 13 天"));
    CHECK(shows(Day(2026, 11, 22), {}, LunarToday(L"2026-11-22", 2026, 10, 14, false, false, 22, 23, 15), L"农历十月十四|丙午马年 ·|今日小雪"));
    CHECK(shows(Day(2026, 2, 17), {{L"content.year", L"false"}}, LunarToday(L"2026-02-17", 2026, 1, 1, false, false, 0, 4, 1), L"农历正月初一|春节|明日雨水"));
    CHECK(shows(Day(2026, 2, 17), {{L"content.festival", L"false"}, {L"content.year", L"false"}, {L"content.next", L"false"}},
                LunarToday(L"2026-02-17", 2026, 1, 1, false, false, 0, 4, 1), L"农历正月初一"));
    // Before its script has run: the sample day. A day kept from yesterday, and a day outside the tables
    // (the date alone): nothing.
    CHECK(shows(Day(2026, 12, 2), {}, {}, L"农历十月十三|乙巳蛇年 ·|距小雪还有 9 天"));
    CHECK(shows(Day(2026, 12, 2), {}, LunarToday(L"2026-12-01", 2026, 10, 23, false, false, 0, 23, 6), L""));
    CHECK(shows(Day(2026, 12, 2), {}, Record({{L"today", Record({{L"date", expr::Value::String(L"2026-12-02")}})}}), L""));
}

// The world clock: each city's name in the lock screen language, its time, and how far ahead of or behind
// this computer it is, with the day where it differs -- in whole hours, or hours and minutes for India
// (UTC+5:30) and Nepal (UTC+5:45) -- and New York an hour nearer once daylight saving starts there.
// Whatever this computer's own time zone, the differences are worked out from its offset then.
TEST(WorldClockShowsEachCitysTimeAndHowFarApart) {
    const skin::Values cities = {{L"city1", L"28.61,77.21"}, {L"city2", L"27.70,85.32"}, {L"city3", L"40.71,-74.01"}, {L"city4", L"35.68,139.69"}};
    // The difference as the component words it in Simplified Chinese, from a zone's offset then.
    auto apart = [](int zone, int here, int dayApart) {
        const int minutes = zone - here;
        std::wstring words;
        if (minutes == 0) words = L"与本地相同";
        else {
            const int hours = std::abs(minutes) / 60, rest = std::abs(minutes) % 60;
            words = std::wstring(minutes < 0 ? L"−" : L"+") + std::to_wstring(hours) + L" 小时" + (rest ? L" " + std::to_wstring(rest) + L" 分" : L"");
        }
        const wchar_t *day = dayApart == 1 ? L"明天" : dayApart == -1 ? L"昨天" : dayApart == 2 ? L"后天" : dayApart == -2 ? L"前天" : nullptr;
        return day ? std::wstring(day) + L"，" + words : words;
    };
    // New York the day before daylight saving starts (UTC-5) and the day after (UTC-4).
    for (const auto &[utc, york] : {std::pair{Utc(2026, 3, 7, 12, 0), -300}, std::pair{Utc(2026, 3, 9, 12, 0), -240}}) {
        const alc::Moment m = Here(utc);
        const int here = zones::LocalOffset(utc);
        const std::wstring words = BuiltInWords(L"world_clock", cities, m);
        struct {
            const wchar_t *name;
            const wchar_t *zone;
            int offset;
        } expected[] = {{L"德里", L"Asia/Kolkata", 330}, {L"加德满都", L"Asia/Kathmandu", 345}, {L"纽约", L"America/New_York", york}, {L"东京", L"Asia/Tokyo", 540}};
        for (const auto &city : expected) {
            SYSTEMTIME there{};
            int offset = 0;
            CHECK(zones::TimeIn(city.zone, utc, &there, &offset) && offset == city.offset);
            int dayApart = 0;
            {
                auto dayOf = [](const SYSTEMTIME &t) { return (int)t.wYear * 400 + (int)t.wMonth * 32 + (int)t.wDay; };
                dayApart = dayOf(there) > dayOf(m.local) ? 1 : dayOf(there) < dayOf(m.local) ? -1 : 0;
            }
            wchar_t time[16];
            swprintf(time, 16, L"%d:%02d", there.wHour, there.wMinute);
            const std::wstring line = std::wstring(city.name) + L"|" + apart(city.offset, here, dayApart) + L"|" + time;
            if (words.find(line) == std::wstring::npos) std::printf("  no \"%s\" in \"%s\"\n", ToUtf8(line).c_str(), ToUtf8(words).c_str());
            CHECK(words.find(line) != std::wstring::npos);
        }
    }
    // Two cities as they come, as one under another; a switched-off city is not shown.
    const std::wstring two = BuiltInWords(L"world_clock", {{L"third", L"false"}, {L"fourth", L"false"}}, Here(Utc(2026, 12, 2, 12, 0)));
    CHECK(two.find(L"纽约") != std::wstring::npos && two.find(L"伦敦") != std::wstring::npos && two.find(L"东京") == std::wstring::npos);
}

// The lunar calendar, the world clock and sunrise and sunset read the time to the minute, never its
// seconds (Time.at(...) read field by field), so they are worked out once a minute.
TEST(TimeComponentsAreWorkedOutOnceAMinute) {
    const alc::Moment m = Here(Utc(2026, 12, 2, 12, 0));
    for (const wchar_t *id : {L"lunar", L"world_clock", L"sun"}) {
        skin::Skin s;
        CHECK(BuiltInComponent(id, &s) && s.format2);
        if (!s.format2) continue;
        alc::Reads read;
        alc::Instance(s.format2, {{L"content.length", L"true"}, {L"content.place", L"true"}}).Render(m, &read);
        if (read.seconds) std::printf("  %ls reads the seconds\n", id);
        CHECK(!read.seconds);
    }
}

// Sunrise and sunset where each place is, within two minutes of the times timeanddate.com publishes for
// 2026 (in the place's own time, daylight saving included), and polar day and night in Tromsø.
TEST(SunriseAndSunsetAreWithinTwoMinutesOfPublishedTimes) {
    const struct {
        const wchar_t *place;
        uint64_t utc;  // about noon there, that day
        int rise, set; // minutes from midnight there; -1 polar
        const wchar_t *polar;
    } days[] = {
        {L"39.91,116.40", Utc(2026, 12, 2, 4, 0), 7 * 60 + 17, 16 * 60 + 49, nullptr},  // Beijing
        {L"39.91,116.40", Utc(2026, 12, 22, 4, 0), 7 * 60 + 32, 16 * 60 + 52, nullptr},
        {L"51.51,-0.13", Utc(2026, 6, 21, 12, 0), 4 * 60 + 43, 21 * 60 + 21, nullptr},  // London, BST
        {L"40.71,-74.01", Utc(2026, 3, 7, 17, 0), 6 * 60 + 20, 17 * 60 + 54, nullptr},  // New York, EST
        {L"40.71,-74.01", Utc(2026, 3, 9, 16, 0), 7 * 60 + 17, 18 * 60 + 56, nullptr},  // and EDT
        {L"-33.87,151.21", Utc(2026, 12, 21, 1, 0), 5 * 60 + 40, 20 * 60 + 5, nullptr}, // Sydney, AEDT
        {L"69.65,18.96", Utc(2026, 6, 21, 11, 0), -1, -1, L"极昼"},                       // Tromsø
        {L"69.65,18.96", Utc(2026, 12, 21, 11, 0), -1, -1, L"极夜"},
        {L"69.65,18.96", Utc(2026, 12, 2, 11, 0), -1, -1, L"极夜"},
    };
    for (const auto &day : days) {
        const std::wstring words = BuiltInWords(L"sun", {{L"place", day.place}}, Here(day.utc));
        if (day.polar) {
            if (words.find(day.polar) == std::wstring::npos) std::printf("  %ls: \"%s\"\n", day.place, ToUtf8(words).c_str());
            CHECK(words.find(day.polar) != std::wstring::npos && Times(words).empty());
            continue;
        }
        const std::vector<int> times = Times(words);
        const bool within = times.size() == 2 && std::abs(times[0] - day.rise) <= 2 && std::abs(times[1] - day.set) <= 2;
        if (!within) std::printf("  %ls: \"%s\", published %d:%02d and %d:%02d\n", day.place, ToUtf8(words).c_str(), day.rise / 60, day.rise % 60, day.set / 60, day.set % 60);
        CHECK(within);
    }
}

// The panels `c` draws for `values`, on a lock screen with `data` at `when` in `locale`; with `store`, if any.
static std::vector<skin::Panel> PanelsOf(const std::shared_ptr<const alc::Component> &c, const skin::Values &values, const data::Snapshot &data,
                                         const SYSTEMTIME &when, const wchar_t *locale, const expr::Value *store = nullptr,
                                         const std::map<std::wstring, data::Picture> *pictures = nullptr) {
    alc::Moment m;
    m.local = when;
    m.utc = 134070000000000000ull;
    m.format = StandardFormat(locale);
    m.data = &data;
    m.locked = true;
    m.user = L"lin";
    m.store = store;
    m.pictures = pictures;
    return alc::Instance(c, values).Render(m).panels;
}

// A built-in component rewritten in one of its languages (parser builtin <id> --lang en) is a component with
// nothing to warn of, has no table in another language, and draws what the component itself draws in that
// language, at any time of day and with every state of its data.
TEST(BuiltInsInOneLanguageDrawAsTheyDoInIt) {
    const data::Snapshot sample = data::Sample(134070000000000000ull), none;
    const std::vector<FeedState> feeds = FeedStates();
    size_t compared = 0;
    for (const std::wstring &id : BuiltInComponents()) {
        std::string source;
        skin::Skin s;
        CHECK(BuiltInSource(id, &source) && BuiltInComponent(id, &s) && s.format2);
        if (!s.format2) continue;
        for (const auto &[tag, locale] : {std::pair(L"en", L"en-US"), std::pair(L"ja", L"ja-JP"), std::pair(L"zh-Hant", L"zh-TW"), std::pair(L"zh-CN", L"zh-CN")}) {
            std::string one;
            std::wstring why;
            const auto c = std::make_shared<alc::Component>();
            if (!checker::InOneLanguage(source, tag, &one, &why) || !alc::Parse(one, c.get(), &why)) {
                std::printf("  %ls in %ls: %s\n", id.c_str(), tag, ToUtf8(why).c_str());
                CHECK(false);
                continue;
            }
            CHECK(c->lang == tag && c->strings.size() <= 1 && (c->strings.empty() || c->strings[0].lang == tag));
            CHECK(c->settings.size() == s.format2->settings.size());
            const auto same = [&](const skin::Values &values, const data::Snapshot &data, const SYSTEMTIME &when, const expr::Value *store) {
                const std::vector<skin::Panel> a = PanelsOf(s.format2, values, data, when, locale, store), b = PanelsOf(c, values, data, when, locale, store);
                bool is = a.size() == b.size();
                for (size_t i = 0; is && i < a.size(); ++i) is = !a[i].root == !b[i].root && (!a[i].root || *a[i].root == *b[i].root);
                if (!is) std::printf("  %ls in %ls differs at %d:%02d\n", id.c_str(), tag, when.wHour, when.wMinute);
                ++compared;
                return is;
            };
            for (int hour : {0, 4, 7, 11, 12, 15, 18, 22}) {
                SYSTEMTIME when = Day(2026, (WORD)(1 + hour / 2), (WORD)(1 + hour));
                when.wHour = (WORD)hour;
                when.wMinute = (WORD)(hour * 2);
                CHECK(same({}, sample, when, nullptr));
                CHECK(same({}, none, when, nullptr));
            }
            for (const FeedState &f : feeds)
                if (f.id == id) CHECK(same(f.values, sample, Day(2026, 11, 27), &f.store));
        }
    }
    CHECK(compared > 42 * 4 * 16);
    std::string one;
    std::wstring why;
    std::string source;
    CHECK(BuiltInSource(L"clock", &source) && !checker::InOneLanguage(source, L"fr", &one, &why) && why.find(L"zh-CN, en, ja, zh-Hant") != std::wstring::npos);
    // en-GB reads the en table.
    CHECK(checker::InOneLanguage(source, L"en-GB", &one, &why) && one.find("name=\"Clock\"") != std::string::npos);
}

// Every built-in component's plates, those that are one of its own elements too, are of any material there is,
// with words that can be read on one whose words are dark, and follow the one the theme's are made of.
TEST(BuiltInComponentsPlatesAreOfAnyMaterial) {
    const data::Snapshot sample = data::Sample(134070000000000000ull);
    const SYSTEMTIME when = Day(2026, 12, 7);
    auto said = std::make_shared<expr::Table>();
    said->fields = {{L"text", expr::Value::String(L"Back at five.")}, {L"from", expr::Value::String(L"Lin")}};
    const expr::Value note = expr::Value::Of(std::move(said));
    const css::Color white = css::Color::Rgba(1, 1, 1);
    std::function<void(const skin::Box &, const std::function<void(const skin::Box &)> &)> each = [&](const skin::Box &b, const std::function<void(const skin::Box &)> &f) {
        f(b);
        for (const skin::Box &c : b.children) each(c, f);
    };
    // What shows the plates that a component does not as it comes.
    const std::map<std::wstring, skin::Values> shown = {{L"note", {{L"look", L"glass"}}}, {L"spectrum_ring", {{L"center.content", L"circle"}}}};
    size_t own = 0;
    for (const std::wstring &id : BuiltInComponents()) {
        skin::Skin s;
        CHECK(BuiltInComponent(id, &s) && s.format2);
        if (!s.format2) continue;
        for (const alc::Group &g : s.format2->groups) {
            if (g.preset != alc::Preset::Backdrop) continue;
            const alc::Setting *fill = s.format2->FindSetting(g.id + L".fill");
            CHECK(fill && fill->readyMade);
            if (!fill) continue;
            for (const material::Material &m : material::All())
                CHECK(std::any_of(fill->options.begin(), fill->options.end(), [&](const auto &o) { return o.value == m.id; }));
            if (g.id == L"backdrop" && id != L"media_card") continue;
            // Those that are the component's own card, dial or disc, shown as it comes.
            ++own;
            skin::Values values = shown.count(id) ? shown.at(id) : skin::Values{};
            const auto drawn = [&](const std::wstring &key, const std::wstring &material) {
                skin::Values v = values;
                v[key] = material;
                return PanelsOf(s.format2, v, sample, when, L"en-US", id == L"note" ? &note : nullptr);
            };
            std::vector<skin::Box> looks;
            for (const material::Material &m : material::All()) {
                const std::vector<skin::Panel> panels = drawn(fill->id, m.id);
                size_t plates = 0, light = 0, words = 0;
                for (const skin::Panel &p : panels) {
                    if (!p.root) continue;
                    each(*p.root, [&](const skin::Box &b) {
                        if (b.tag == L"::backdrop" && ++plates == 1) looks.push_back(b);
                        if (b.kind == skin::Box::Kind::Text && b.text.find_first_not_of(L" \r\n\t") != std::wstring::npos && ++words && b.style.color == white) ++light;
                    });
                }
                if (!plates || (m.ink && light)) std::printf("  %ls in %ls: %zu plates, %zu of %zu words white\n", id.c_str(), m.id, plates, light, words);
                CHECK(plates > 0 && (!m.ink || light == 0));
                if (!material::ForThemes(m.id)) continue;
                const std::vector<skin::Panel> themed = drawn(skin::kThemeMaterial, m.id);
                CHECK(themed.size() == panels.size());
                for (size_t i = 0; i < themed.size() && i < panels.size(); ++i) CHECK(!themed[i].root == !panels[i].root && (!themed[i].root || *themed[i].root == *panels[i].root));
            }
            CHECK(looks.size() == material::All().size());
            for (size_t i = 0; i + 1 < looks.size(); ++i) CHECK(looks[i] != looks[i + 1]);
        }
    }
    CHECK(own == 6);
}

// The settings of the glass that six components had of their own are the plate's now.
TEST(BuiltInGlassKeepsWhatWasSetForIt) {
    const struct {
        const wchar_t *id;
        skin::Values before, after;
    } moves[] = {
        {L"spectrum_ring", {{L"center.color", L"#102030"}, {L"center.opacity", L"0.5"}, {L"center.blur", L"0.4"}}, {{L"circle.color", L"#102030"}, {L"circle.tint", L"0.5"}, {L"circle.blur", L"0.4"}}},
        {L"date_card", {{L"card.opacity", L"0.7"}, {L"card.blur", L"0"}}, {{L"card.tint", L"0.7"}, {L"card.blur", L"0"}}},
        {L"clock_flip", {{L"card.opacity", L"0.7"}, {L"card.blur", L"0.5"}}, {{L"card.tint", L"0.7"}, {L"card.blur", L"0.5"}}},
        // A card without a blur had no edge, until it is given a material or an edge.
        {L"clock_flip", {{L"card.blur", L"0"}}, {{L"card.blur", L"0"}, {L"card.outline", L"0"}}},
        {L"clock_flip", {{L"card.blur", L"0"}, {L"card.outline", L"0.3"}}, {{L"card.blur", L"0"}, {L"card.outline", L"0.3"}}},
        {L"clock_flip", {{L"card.blur", L"0"}, {L"card.fill", L"liquid"}}, {{L"card.blur", L"0"}, {L"card.fill", L"liquid"}}},
        {L"clock_analog", {{L"dial.face", L"glass"}, {L"dial.face_color", L"#102030"}, {L"dial.blur", L"0.3"}}, {{L"face.fill", L"acrylic"}, {L"face.color", L"#102030"}, {L"face.blur", L"0.6"}}},
        {L"clock_analog", {{L"dial.blur", L"0"}}, {{L"face.blur", L"0.01"}}},
        // A solid dial had neither an edge nor a shadow, and blurred nothing.
        {L"clock_analog", {{L"dial.face", L"solid"}, {L"dial.blur", L"0.3"}}, {{L"face.fill", L"color"}, {L"face.blur", L"0"}, {L"face.outline", L"0"}, {L"face.drop", L"0"}}},
        {L"clock_analog", {{L"dial.face", L"solid"}, {L"face.drop", L"0.5"}}, {{L"face.fill", L"color"}, {L"face.blur", L"0"}, {L"face.outline", L"0"}, {L"face.drop", L"0.5"}}},
        {L"note", {{L"look", L"glass"}, {L"tint", L"#102030"}, {L"tint_opacity", L"0.5"}, {L"frost", L"0.8"}}, {{L"look", L"glass"}, {L"glass.color", L"#102030"}, {L"glass.tint", L"0.5"}, {L"glass.blur", L"0.8"}}},
    };
    for (const auto &m : moves) {
        const skin::Values now = Migrated(m.id, m.before);
        if (now != m.after) {
            std::printf("  %ls:", m.id);
            for (const auto &[key, value] : now) std::printf(" %ls=%ls", key.c_str(), value.c_str());
            std::printf("\n");
        }
        CHECK(now == m.after && Migrated(m.id, now) == now);
        skin::Skin s;
        CHECK(BuiltInComponent(m.id, &s));
        for (const auto &[key, value] : now) CHECK(skin::Accepts(s, key, value));
    }
    CHECK(OldKeys(L"clock_analog", L"face.fill") == std::vector<std::wstring>{L"dial.face"});
}

// The ring's middle shows the picture the person chose, and the plain circle until they choose one; the song
// card's cover is on the right, the words before it, when it is set to be.
TEST(TheRingShowsAChosenPictureAndTheCardItsCoverOnTheRight) {
    const data::Snapshot sample = data::Sample(134070000000000000ull);
    const SYSTEMTIME when = Day(2026, 11, 27);
    std::function<const skin::Box *(const skin::Box &, const std::function<bool(const skin::Box &)> &)> find =
        [&](const skin::Box &b, const std::function<bool(const skin::Box &)> &is) -> const skin::Box * {
        if (is(b)) return &b;
        for (const skin::Box &c : b.children)
            if (const skin::Box *f = find(c, is)) return f;
        return nullptr;
    };
    const auto image = [](const skin::Box &b) { return b.tag == L"img"; };
    skin::Skin ring;
    CHECK(BuiltInComponent(L"spectrum_ring", &ring) && ring.format2);
    const std::wstring id(64, L'a');
    const std::map<std::wstring, data::Picture> pictures = {{alc::PictureValue(id), Chosen(40, 30, 10, 20, 200)}};
    const auto middle = [&](const skin::Values &values, const std::map<std::wstring, data::Picture> *given) {
        const std::vector<skin::Panel> panels = PanelsOf(ring.format2, values, sample, when, L"en-US", nullptr, given);
        const skin::Box *img = panels.size() == 1 && panels[0].root ? find(*panels[0].root, image) : nullptr;
        return img && img->item ? img->item->value : std::wstring();
    };
    CHECK(middle({{L"center.content", L"picture"}, {L"center.picture", id}}, &pictures) == alc::PictureValue(id));
    CHECK(middle({{L"center.content", L"picture"}}, nullptr).empty());
    CHECK(middle({{L"center.picture", id}}, &pictures).compare(0, 12, L"media.cover#") == 0);  // the cover, as it comes
    // What was chosen when the middle was the Content card's is where it is set now, the switch too.
    const skin::Values before = {{L"content.middle", L"true"}, {L"content.center", L"picture"}, {L"content.picture", id}};
    CHECK(middle(Migrated(L"spectrum_ring", before), &pictures) == alc::PictureValue(id));
    CHECK(Migrated(L"spectrum_ring", before) == skin::Values({{L"center.middle", L"true"}, {L"center.content", L"picture"}, {L"center.picture", id}}));
    CHECK(Migrated(L"spectrum_ring", {{L"content.middle", L"false"}}) == skin::Values({{L"center.middle", L"false"}}));
    CHECK(OldKeys(L"spectrum_ring", L"center.content") == std::vector<std::wstring>{L"content.center"});
    skin::Skin card;
    CHECK(BuiltInComponent(L"media_card", &card) && card.format2);
    const auto direction = [&](const skin::Values &values) {
        const std::vector<skin::Panel> panels = PanelsOf(card.format2, values, sample, when, L"en-US");
        return panels.size() == 1 && panels[0].root ? panels[0].root->style.flexDirection : css::FlexDirection::ColumnReverse;
    };
    CHECK(direction({}) == css::FlexDirection::Row);
    CHECK(direction({{L"layout.direction", L"reverse"}}) == css::FlexDirection::RowReverse);
    CHECK(direction({{L"layout.direction", L"column"}}) == css::FlexDirection::Column);
}

// The clock's digits, one by one when they fade: the same characters in the same order, and from one minute
// to the next only those that change are new elements.
TEST(TheClocksDigitsFadeOneByOne) {
    skin::Skin clock;
    CHECK(BuiltInComponent(L"clock", &clock) && clock.format2);
    const data::Snapshot none;
    // The characters shown over their places, each with the key it is known by.
    const auto shown = [&](WORD hour, WORD minute) {
        SYSTEMTIME when = Day(2026, 11, 27);
        when.wHour = hour, when.wMinute = minute;
        std::vector<std::pair<std::wstring, std::wstring>> out;
        std::function<void(const skin::Box &)> walk = [&](const skin::Box &b) {
            if (b.kind == skin::Box::Kind::Element && b.live.in.kind != skin::Enter::None && b.children.size() == 1 && !b.children[0].text.empty())
                out.emplace_back(b.children[0].text, b.live.key);
            for (const skin::Box &c : b.children) walk(c);
        };
        for (const skin::Panel &p : PanelsOf(clock.format2, {{L"change.effect", L"fade"}}, none, when, L"zh-CN"))
            if (p.root) walk(*p.root);
        return out;
    };
    const auto a = shown(21, 8), b = shown(21, 9), c = shown(22, 10);
    std::wstring words;
    for (const auto &[text, key] : a) words += text;
    CHECK(words == L"21:08");
    CHECK(a.size() == 5 && b.size() == 5 && c.size() == 5);
    if (a.size() != 5 || b.size() != 5 || c.size() != 5) return;
    for (size_t i = 0; i < 5; ++i) {
        CHECK((a[i].second == b[i].second) == (i != 4));
        CHECK((b[i].second == c[i].second) == (i == 0 || i == 2));
    }
    // As it comes the time is one text.
    CHECK(shown(21, 8).size() == 5);
    skin::Values plain;
    size_t texts = 0;
    std::function<void(const skin::Box &)> count = [&](const skin::Box &box) {
        texts += box.text == L"21:05";
        for (const skin::Box &child : box.children) count(child);
    };
    for (const skin::Panel &p : PanelsOf(clock.format2, plain, none, Day(2026, 11, 27), L"zh-CN"))
        if (p.root) count(*p.root);
    CHECK(texts == 1);
}
