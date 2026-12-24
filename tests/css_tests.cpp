// The styles of format 2 components (css.h): reading sheets and values as CSS does, refusing what is
// not supported where it is written, selectors and specificity, the cascade and inheritance, var(),
// and values in between for motion.
#include <chrono>
#include <cmath>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#include "animelogon/css.h"
#include "check.h"

using namespace animelogon::css;

namespace {

bool Near(float a, float b) { return std::fabs(a - b) < 1e-4f; }

Sheet Read(const std::wstring &text) {
    Sheet s;
    Error e;
    if (!ParseSheet(text, 1, &s, &e)) std::printf("  sheet: line %d: %ls\n", e.line, e.message.c_str());
    return s;
}

// The error a sheet that should not read gives, or "" when it read.
std::wstring Refusal(const std::wstring &text, int *line = nullptr) {
    Sheet s;
    Error e;
    if (ParseSheet(text, 1, &s, &e)) return L"";
    if (line) *line = e.line;
    return e.message;
}

Style Styled(const Sheet &sheet, const Element &e, const std::wstring &inlineStyle = L"", const Style *parent = nullptr) {
    Sources sources;
    sources.sheet = &sheet;
    if (!inlineStyle.empty()) {
        Error error;
        if (!ParseDeclarations(inlineStyle, 1, &sources.inlineStyle, &error)) std::printf("  style: %ls\n", error.message.c_str());
    }
    return Compute(e, Pseudo::None, sources, parent, false, 0);
}

Element Make(const wchar_t *tag, std::initializer_list<const wchar_t *> classes = {}, const Element *parent = nullptr) {
    Element e;
    e.tag = tag;
    for (const wchar_t *c : classes) e.classes.push_back(c);
    e.parent = parent;
    return e;
}

double SecondsSince(std::chrono::steady_clock::time_point start) {
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
}

std::wstring Repeat(const std::wstring &text, size_t n) {
    std::wstring out;
    for (size_t i = 0; i < n; ++i) out += text;
    return out;
}

}  // namespace

TEST(css_reads_values_as_css_does) {
    std::wstring why;
    CHECK(IsValue(L"width", L"2em"));
    CHECK(IsValue(L"width", L"calc(100% - 1.5em)"));
    CHECK(IsValue(L"margin", L"0 auto"));
    CHECK(IsValue(L"color", L"rgb(255 128 0 / 50%)"));
    CHECK(IsValue(L"color", L"rgba(255, 128, 0, 0.5)"));
    CHECK(IsValue(L"color", L"hsl(210 40% 50%)"));
    CHECK(IsValue(L"color", L"color-mix(in srgb, white 30%, transparent)"));
    CHECK(IsValue(L"color", L"RebeccaPurple"));
    CHECK(IsValue(L"background", L"linear-gradient(to right, #8FD3FF, #F3A6FF 60%) no-repeat, black"));
    CHECK(IsValue(L"background-image", L"conic-gradient(from 90deg at 50% 50%, red 0deg, blue 0.5turn)"));
    CHECK(IsValue(L"background-image", L"radial-gradient(closest-side, rgb(0 0 0 / 0.3), transparent)"));
    CHECK(IsValue(L"background-image", L"url(assets/stripes.png)"));
    CHECK(IsValue(L"box-shadow", L"0 0.1em 0.3em rgb(0 0 0 / 0.4), inset 0 0 0 1px white"));
    CHECK(IsValue(L"filter", L"drop-shadow(0 0 0.1em black) blur(2px) brightness(120%)"));
    CHECK(IsValue(L"transform", L"translate(-50%, -50%) rotate(30deg) scale(1.2)"));
    CHECK(IsValue(L"transition", L"opacity 0.2s ease-out, scale 100ms cubic-bezier(0.3, 0, 0.2, 1) 50ms"));
    CHECK(IsValue(L"animation", L"pulse 2.4s ease-in-out infinite alternate"));
    CHECK(IsValue(L"font", L"italic 600 1.2em/1.1 \"Segoe UI\", sans-serif"));
    CHECK(IsValue(L"flex", L"1 1 0"));
    CHECK(IsValue(L"text-box", L"trim-both cap alphabetic"));
    CHECK(IsValue(L"text-overflow", L"-al-marquee"));
    CHECK(IsValue(L"border-radius", L"0.5em 0.5em 0 0 / 0.3em"));
    CHECK(IsValue(L"opacity", L"var(--fade)"));  // read once computed
    CHECK(!IsValue(L"width", L"2", &why) && why.find(L"unit") != std::wstring::npos);
    CHECK(!IsValue(L"width", L"2ch", &why) && why.find(L"ch") != std::wstring::npos);
    CHECK(!IsValue(L"color", L"#12", &why));
    CHECK(!IsValue(L"display", L"grid", &why) && why.find(L"grid") != std::wstring::npos);
    CHECK(!IsValue(L"position", L"fixed", &why));
    CHECK(!IsValue(L"overflow", L"scroll", &why) && why.find(L"scroll") != std::wstring::npos);
    CHECK(!IsValue(L"transform", L"rotateX(30deg)", &why) && why.find(L"3D") != std::wstring::npos);
    CHECK(!IsValue(L"background-image", L"url(https://example.com/a.png)", &why));
    CHECK(!IsValue(L"padding", L"-1em", &why));
    CHECK(!IsValue(L"calc", L"x", &why));
    CHECK(!IsValue(L"width", L"calc(1em+2px)", &why));
}

// A calc() is kept as a tree that reading it, working it out and letting it go all follow to the bottom, and a
// color-mix() inside another is read from inside its reading: each stops at a depth, whatever the sheet writes,
// instead of using up the stack.
TEST(css_bounds_how_deep_a_value_goes) {
    std::wstring why;
    CHECK(IsValue(L"width", Repeat(L"calc(", 20) + L"1em" + Repeat(L")", 20)));
    CHECK(!IsValue(L"width", Repeat(L"calc(", 40) + L"1em" + Repeat(L")", 40), &why) && why.find(L"deeply") != std::wstring::npos);
    CHECK(!IsValue(L"width", L"calc(" + Repeat(L"(", 200000) + L"1em" + Repeat(L")", 200000) + L")", &why) && why.find(L"deeply") != std::wstring::npos);
    CHECK(!IsValue(L"width", Repeat(L"min(", 200000) + L"1em" + Repeat(L")", 200000), &why) && why.find(L"deeply") != std::wstring::npos);
    // A sum or a product is as deep a tree as it is long.
    CHECK(IsValue(L"width", L"calc(1em" + Repeat(L" + 1px", 200) + L")"));
    CHECK(!IsValue(L"width", L"calc(1em" + Repeat(L" + 1px", 300) + L")", &why) && why.find(L"too many") != std::wstring::npos);
    CHECK(!IsValue(L"width", L"calc(1em" + Repeat(L" + 1px", 200000) + L")", &why) && why.find(L"too many") != std::wstring::npos);
    CHECK(!IsValue(L"opacity", L"calc(1" + Repeat(L" * 1", 200000) + L")", &why) && why.find(L"too many") != std::wstring::npos);
    CHECK(!IsValue(L"width", L"min(" + Repeat(L"1em, ", 200000) + L"1em)", &why) && why.find(L"too many") != std::wstring::npos);
    // As far as each may go, and one further.
    CHECK(IsValue(L"width", Repeat(L"calc(", kMaxCalcDepth) + L"1em" + Repeat(L")", kMaxCalcDepth)));
    CHECK(!IsValue(L"width", Repeat(L"calc(", kMaxCalcDepth + 1) + L"1em" + Repeat(L")", kMaxCalcDepth + 1)));
    CHECK(IsValue(L"width", L"calc(1em" + Repeat(L" + 1px", kMaxCalcValues - 1) + L")"));
    CHECK(!IsValue(L"width", L"calc(1em" + Repeat(L" + 1px", kMaxCalcValues) + L")"));
    CHECK(IsValue(L"color", Repeat(L"color-mix(in srgb, ", kMaxMixDepth) + L"red" + Repeat(L", blue)", kMaxMixDepth)));
    CHECK(!IsValue(L"color", Repeat(L"color-mix(in srgb, ", kMaxMixDepth + 1) + L"red" + Repeat(L", blue)", kMaxMixDepth + 1)));
    // Each calc() of a value is counted for itself.
    const std::wstring sum = L"calc(1em" + Repeat(L" + 1px", 200) + L")";
    CHECK(IsValue(L"margin", sum + L" " + sum + L" " + sum + L" " + sum));
    CHECK(IsValue(L"color", Repeat(L"color-mix(in srgb, ", 6) + L"red" + Repeat(L", blue)", 6)));
    CHECK(!IsValue(L"color", Repeat(L"color-mix(in srgb, ", 12) + L"red" + Repeat(L", blue)", 12), &why) && why.find(L"deeply") != std::wstring::npos);
    CHECK(!IsValue(L"color", Repeat(L"color-mix(in srgb, ", 100000) + L"red" + Repeat(L", blue)", 100000), &why) &&
          why.find(L"deeply") != std::wstring::npos);
    // The same in a sheet, which is where a component writes them.
    CHECK(Refusal(L".a { width: calc(" + Repeat(L"(", 200000) + L"1em" + Repeat(L")", 200000) + L") }").find(L"deeply") != std::wstring::npos);
    CHECK(Refusal(L".a { color: " + Repeat(L"color-mix(in srgb, ", 100000) + L"red" + Repeat(L", blue)", 100000) + L" }").find(L"deeply") !=
          std::wstring::npos);
}

// An em of a font size that is kept as a tree holds that tree. Font sizes each written from the one above take the
// trees along level upon level, and one written as two em of it is twice the work of the one above: a length that
// would take too many steps is refused, and the element keeps the font size it inherits. (Without the limit, styling
// the elements below took 0.2 s for twenty of them and twice as long for each one more.)
TEST(css_bounds_how_many_steps_a_length_takes) {
    const Sheet none = Read(L"");
    const Element e = Make(L"div");
    const Style top = Styled(none, e, L"font-size: max(1rem, 1vw)");
    CHECK(Near(top.fontSize.Px(16, 0, 100, 100), 16));
    // Two em of the font size above: 13 steps, then 33, 73, 153, 313 and 633, and the seventh level would be 1273.
    const auto start = std::chrono::steady_clock::now();
    Style s = top, sixth = top;
    float px[32] = {};
    for (int i = 0; i < 32; ++i) {
        s = Styled(none, e, L"font-size: calc(1em + 1em)", &s);
        px[i] = s.fontSize.Px(16, 0, 100, 100);
        if (i == 5) sixth = s;
    }
    CHECK(Near(px[4], 16 * 32) && Near(px[5], 16 * 64));
    CHECK(Near(px[6], 16 * 64) && Near(px[31], 16 * 64));
    CHECK(SecondsSince(start) < 1.0);
    Declaration twice;
    twice.property = L"font-size";
    twice.value = L"calc(1em + 1em)";
    Style seventh = sixth;
    std::wstring why;
    CHECK(!Apply(&seventh, twice, sixth, &why) && why.find(L"steps") != std::wstring::npos);
    // The same of any other length that is read against such a font size, and of what a share of it adds.
    CHECK(Near(Styled(none, e, L"width: calc(1em + 1em + 1em)", &top).width.Px(16, 0, 100, 100), 16 * 3));
    Style wide = Styled(none, e, L"width: 7px", &sixth);
    Declaration sum;
    sum.property = L"width";
    sum.value = L"calc(1em + 1em)";
    CHECK(!Apply(&wide, sum, sixth, &why) && why.find(L"steps") != std::wstring::npos);
    CHECK(Near(wide.width.Px(16, 0, 100, 100), 7));
    CHECK(Near(Styled(none, e, L"line-height: 150%", &sixth).lineHeight.Px(16, 0, 100, 100), 16 * 64 * 1.5f));
    // One em of the font size above is two steps more a level: markup never nests far enough for that to count,
    // and the tallest tree there can be is worked out, compared and let go without trouble.
    s = top;
    for (int i = 0; i < 32; ++i) s = Styled(none, e, i % 2 ? L"font-size: larger" : L"font-size: 1.01em", &s);
    CHECK(std::fabs(s.fontSize.Px(16, 0, 100, 100) - 16 * std::pow(1.01f * 1.2f, 16.0f)) < 0.5f);
    s = top;
    Style before = top;
    int levels = 0;
    for (int i = 0; i < 600; ++i) {
        before = s;
        s = Styled(none, e, L"font-size: calc(1em + 0px)", &s);
        if (!(s.fontSize == before.fontSize)) levels = i + 1;
    }
    CHECK(levels > 100 && levels < 600);
    CHECK(Near(s.fontSize.Px(16, 0, 100, 100), 16));
    const Style again = s;
    CHECK(again.fontSize == s.fontSize);
    // With a font size that is a plain length nothing is kept as a tree, and one calc() goes as far as it may.
    CHECK(IsValue(L"width", L"calc(1em" + Repeat(L" + 1em", kMaxCalcValues - 1) + L")"));
    const Style plain = Styled(none, e, L"font-size: 20px");
    CHECK(Near(Styled(none, e, L"font-size: calc(1em + 1em)", &plain).fontSize.Px(16, 0, 100, 100), 40));
}

TEST(css_refuses_what_it_does_not_support_where_it_is_written) {
    int line = 0;
    CHECK(Refusal(L".a { color: red }\n.b { float: left }", &line).find(L"float") != std::wstring::npos && line == 2);
    CHECK(Refusal(L".a { color: red !important }").find(L"!important") != std::wstring::npos);
    CHECK(Refusal(L"@media (min-width: 1px) { .a { color: red } }").find(L"@media") != std::wstring::npos);
    CHECK(Refusal(L"@font-face { font-family: x }").find(L"@font-face") != std::wstring::npos);
    CHECK(Refusal(L"[x] { color: red }").find(L"attribute") != std::wstring::npos);
    CHECK(Refusal(L"table { color: red }").find(L"<table>") != std::wstring::npos);
    CHECK(Refusal(L".a { .b { color: red } }").find(L"nested") != std::wstring::npos);
    CHECK(Refusal(L"button:focus { opacity: 1 }").find(L"focus") != std::wstring::npos);
    CHECK(Refusal(L".a { colour: red }").find(L"colour") != std::wstring::npos);
    CHECK(Refusal(L".a { cursor: pointer }").find(L"pointer") != std::wstring::npos);
    CHECK(Refusal(L".a { color: red").find(L"}") != std::wstring::npos);
    CHECK(Refusal(L"@keyframes x { from { display: none } }").find(L"display") != std::wstring::npos);
    CHECK(Refusal(L".a{color:red}.b{opacity:.5}") == L"");
}

TEST(css_reads_rules_and_keyframes) {
    const Sheet s = Read(L"/* a comment */\n"
                         L".card, div.row > span:first-child { padding: 0.5em; }\n"
                         L"@keyframes pulse { from, 50% { opacity: 1 } to { opacity: 0.25; animation-timing-function: linear } }\n");
    CHECK(s.rules.size() == 1);
    CHECK(s.rules[0].selectors.size() == 2);
    CHECK(s.rules[0].line == 2);
    CHECK(s.rules[0].declarations.size() == 1 && s.rules[0].declarations[0].property == L"padding");
    const Keyframes *k = s.FindKeyframes(L"pulse");
    CHECK(k && k->frames.size() == 2);
    CHECK(k && k->frames[0].offsets.size() == 2 && Near(k->frames[0].offsets[1], 0.5f));
    CHECK(k && k->frames[1].timing.has_value() && k->frames[1].declarations.size() == 1);
}

TEST(css_matches_selectors_with_specificity) {
    const Sheet s = Read(L"span { color: red }\n"
                         L".sub { color: lime }\n"
                         L"div > .sub { color: blue }\n"
                         L"#title { color: yellow }\n"
                         L".row .sub:last-child { font-weight: 700 }\n"
                         L"span:nth-child(2n+1) { font-style: italic }\n"
                         L"span:not(.sub) { opacity: 0.5 }\n");
    Element div = Make(L"div", {L"row"});
    Element a = Make(L"span", {L"sub"}, &div);
    a.index = 2;
    a.count = 2;
    const Style sa = Styled(s, a);
    CHECK(sa.color == Color::Rgba(0, 0, 1));  // div > .sub beats .sub, which beats span
    CHECK(sa.fontWeight == 700);
    CHECK(sa.fontStyle == FontStyle::Normal);
    CHECK(sa.opacity == 1.0f);
    Element b = Make(L"span", {}, &div);
    b.id = L"title";
    b.index = 1;
    b.count = 2;
    const Style sb = Styled(s, b);
    CHECK(sb.color == Color::Rgba(1, 1, 0));
    CHECK(sb.fontStyle == FontStyle::Italic);
    CHECK(Near(sb.opacity, 0.5f));
    // The element's own style wins over every rule.
    CHECK(Styled(s, b, L"color: #00FFFF").color == Color::Rgba(0, 1, 1));
}

// The sibling combinators: + the element just before, ~ any before it, among the same parent's.
TEST(css_sibling_combinators_match_what_comes_before) {
    Sheet sheet;
    Error error;
    CHECK(ParseSheet(L".icon + .title { color: red }\n.icon ~ .time { color: blue }\nspan + span { font-weight: 700 }", 1, &sheet, &error));
    const Element row = Make(L"div");
    Element icon = Make(L"span", {L"icon"}, &row), title = Make(L"span", {L"title"}, &row), time = Make(L"span", {L"time"}, &row);
    title.previous = &icon, time.previous = &title;
    CHECK(Styled(sheet, title).color.Argb() == 0xFFFF0000u);
    CHECK(Styled(sheet, time).color.Argb() == 0xFF0000FFu);  // two after the icon
    CHECK(Styled(sheet, icon).fontWeight == 400 && Styled(sheet, title).fontWeight == 700);
    Element alone = Make(L"span", {L"title"}, &row);
    CHECK(Styled(sheet, alone).color.Argb() != 0xFFFF0000u);  // nothing before it
    CHECK(Refusal(L".a + { color: red }").find(L"ends with '+'") != std::wstring::npos);
}

namespace {

// The selector a sheet of one rule holds.
std::shared_ptr<const Selector> SelectorOf(const Sheet &sheet) {
    return sheet.rules.empty() || sheet.rules[0].selectors.empty() ? nullptr : sheet.rules[0].selectors[0];
}

// A selector written as parts that are a tag or a class (empty for *), and the combinators between
// them, matched the way every way the parts could fall is tried: the answer the selectors must give.
struct Part {
    std::wstring tag, cls;
};
bool Reference(const std::vector<Part> &parts, const std::wstring &combinators, size_t k, const Element &e) {
    if ((!parts[k].tag.empty() && parts[k].tag != e.tag) || (!parts[k].cls.empty() && !e.HasClass(parts[k].cls))) return false;
    if (k == 0) return true;
    switch (combinators[k - 1]) {
        case L'>': return e.parent && Reference(parts, combinators, k - 1, *e.parent);
        case L'+': return e.previous && Reference(parts, combinators, k - 1, *e.previous);
        case L'~':
            for (const Element *b = e.previous; b; b = b->previous)
                if (Reference(parts, combinators, k - 1, *b)) return true;
            return false;
        default:
            for (const Element *a = e.parent; a; a = a->parent)
                if (Reference(parts, combinators, k - 1, *a)) return true;
            return false;
    }
}

}  // namespace

// A descendant or later-sibling combinator tried every way the parts could fall on the elements
// above or before: ".a span ... span" of 16 parts over 29 nested spans took seconds for each rule.
// Each part is now tried at each element once a match, with the same answers as before.
TEST(css_long_selectors_match_in_time_and_as_before) {
    std::vector<Element> chain(30);
    chain[0] = Make(L"div");
    for (size_t i = 1; i < chain.size(); ++i) chain[i] = Make(L"span", {}, &chain[i - 1]);
    const Sheet nested = Read(L".a" + Repeat(L" span", 15) + L" { color: red }");
    const auto deep = SelectorOf(nested);
    auto start = std::chrono::steady_clock::now();
    CHECK(deep && !Matches(*deep, chain.back(), Pseudo::None));
    std::printf("  sixteen parts over 29 spans: %.3f s\n", SecondsSince(start));
    CHECK(SecondsSince(start) < 2.0);
    chain[0].classes.push_back(L"a");
    CHECK(deep && Matches(*deep, chain.back(), Pseudo::None) && !Matches(*deep, chain[14], Pseudo::None));

    std::vector<Element> row(2000);
    const Element parent = Make(L"div");
    for (size_t i = 0; i < row.size(); ++i) {
        row[i] = Make(L"span", {}, &parent);
        row[i].previous = i ? &row[i - 1] : nullptr;
    }
    const Sheet siblings = Read(L".a" + Repeat(L" ~ span", 15) + L" { color: red }");
    const auto later = SelectorOf(siblings);
    start = std::chrono::steady_clock::now();
    CHECK(later && !Matches(*later, row.back(), Pseudo::None));
    std::printf("  sixteen parts over 2000 siblings: %.3f s\n", SecondsSince(start));
    CHECK(SecondsSince(start) < 2.0);
    row[0].classes.push_back(L"a");
    CHECK(later && Matches(*later, row.back(), Pseudo::None) && Matches(*later, row[15], Pseudo::None) && !Matches(*later, row[14], Pseudo::None));
    // An evaluation's budget: the match takes a step, as does each part tried at another element;
    // once they are spent, no selector matches any more.
    StyleBudget budget;
    CHECK(later && Matches(*later, row[15], Pseudo::None, &budget) && budget.left == kStyleSteps - 16);
    budget.left = 15;
    CHECK(later && !Matches(*later, row[15], Pseudo::None, &budget) && budget.left == 0);
    const Sheet plain = Read(L"span { color: red }");
    CHECK(SelectorOf(plain) && Matches(*SelectorOf(plain), row[15], Pseudo::None) && !Matches(*SelectorOf(plain), row[15], Pseudo::None, &budget));
    // At most kMaxCompounds compound selectors in one selector.
    CHECK(Refusal(L"span" + Repeat(L" > span", kMaxCompounds - 1) + L" { color: red }").empty());
    CHECK(Refusal(L".a" + Repeat(L" span", kMaxCompounds) + L" { color: red }").find(L"at most 16 compound selectors") != std::wstring::npos);

    // Small trees and selectors of every combinator, against trying every way.
    uint32_t seed = 12345;
    auto next = [&](uint32_t n) {
        seed = seed * 1664525u + 1013904223u;
        return (seed >> 8) % n;
    };
    const wchar_t *const tags[] = {L"span", L"p", L"b"};
    const wchar_t *const classes[] = {L"", L"x", L"y"};
    int compared = 0, matched = 0;
    for (int tree = 0; tree < 60; ++tree) {
        std::vector<Element> nodes(24);
        std::vector<const Element *> last(nodes.size(), nullptr);  // each node's last child so far
        for (size_t i = 0; i < nodes.size(); ++i) {
            const Element *up = i ? &nodes[next((uint32_t)i)] : nullptr;
            nodes[i] = Make(tags[next(3)], {}, up);
            if (const wchar_t *c = classes[next(3)]; *c) nodes[i].classes.push_back(c);
            if (up) {
                const size_t at = (size_t)(up - nodes.data());
                nodes[i].previous = last[at];
                last[at] = &nodes[i];
            }
        }
        for (int k = 0; k < 40; ++k) {
            std::vector<Part> parts(1 + next(4));
            std::wstring combinators, written;
            for (size_t p = 0; p < parts.size(); ++p) {
                if (p) {
                    combinators += L" >+~"[next(4)];
                    written += combinators.back() == L' ' ? L" " : std::wstring(L" ") + combinators.back() + L" ";
                }
                parts[p].tag = next(2) ? tags[next(3)] : L"";
                parts[p].cls = classes[next(3)];
                const std::wstring compound = parts[p].tag + (parts[p].cls.empty() ? L"" : L"." + parts[p].cls);
                written += compound.empty() ? L"*" : compound;
            }
            const Sheet one = Read(written + L" { color: red }");
            const auto selector = SelectorOf(one);
            if (!selector) {
                CHECK(false);
                continue;
            }
            for (const Element &e : nodes) {
                const bool want = Reference(parts, combinators, parts.size() - 1, e);
                CHECK(Matches(*selector, e, Pseudo::None) == want);
                ++compared;
                matched += want;
            }
        }
    }
    std::printf("  %d element and selector pairs compared, %d matching\n", compared, matched);
    CHECK(compared == 60 * 40 * 24 && matched > 100);
}

TEST(css_states_match_hover_active_and_pending) {
    const Sheet s = Read(L"button { opacity: 0.75 } button:hover { opacity: 1 } button:active { scale: 0.9 } button:state(pending) { opacity: 0.4 }");
    Element b = Make(L"button");
    CHECK(Near(Styled(s, b).opacity, 0.75f));
    b.hover = true;
    CHECK(Near(Styled(s, b).opacity, 1.0f));
    b.active = true;
    CHECK(Styled(s, b).scale.has_value() && Near(Styled(s, b).scale->first, 0.9f));
    b.states.push_back(L"pending");
    CHECK(Near(Styled(s, b).opacity, 0.4f));
}

TEST(css_inherits_and_resolves_em) {
    const Sheet s = Read(L".panel { font-size: 2rem; color: #FF0000; letter-spacing: 0.1em; padding: 0.5em; }\n"
                         L".sub { font-size: 0.5em; margin-left: 1em; }\n");
    Element panel = Make(L"div", {L"panel"});
    const Style sp = Styled(s, panel);
    CHECK(Near(sp.fontSize.rem, 2.0f));
    CHECK(Near(sp.padding[0].rem, 1.0f));      // 0.5em of 2rem
    CHECK(Near(sp.letterSpacing.rem, 0.2f));   // letter-spacing is computed to a length, and inherited as one
    Element sub = Make(L"span", {L"sub"}, &panel);
    const Style ss = Styled(s, sub, L"", &sp);
    CHECK(ss.color == Color::Rgba(1, 0, 0));   // inherited
    CHECK(Near(ss.fontSize.rem, 1.0f));        // 0.5em of the parent's 2rem
    CHECK(Near(ss.margin[3].rem, 1.0f));       // 1em of its own 1rem
    CHECK(Near(ss.letterSpacing.rem, 0.2f));
    CHECK(Near(ss.padding[0].rem, 0.0f));      // padding is not inherited
    CHECK(Near(Styled(Read(L"span { font-size: 16px }"), sub).fontSize.rem, 1.0f));  // px are a sixteenth of rem
    // em is of the font size the element ends up with, wherever among its declarations that is settled.
    const Sheet twice = Read(L"span { font-size: 2rem; letter-spacing: 0.1em; padding: 1em; }");
    const Style own = Styled(twice, Make(L"span"), L"margin-left: 1em; font-size: 0.5rem");
    CHECK(Near(own.fontSize.rem, 0.5f) && Near(own.letterSpacing.rem, 0.05f) && Near(own.padding[0].rem, 0.5f) && Near(own.margin[3].rem, 0.5f));
    const Style shorthand = Styled(twice, Make(L"span"), L"font: 600 0.5rem/2 Arial");
    CHECK(Near(shorthand.letterSpacing.rem, 0.05f) && Near(shorthand.lineHeightNumber, 2.0f));
}

TEST(css_custom_properties_carry_values_down) {
    const Sheet s = Read(L".panel { --ink: #00FF00; --gap: 0.4em; }\n"
                         L".row { color: var(--ink); column-gap: var(--gap); border-color: var(--missing, #0000FF); }\n"
                         L".bad { opacity: var(--nothing); }\n");
    Element panel = Make(L"div", {L"panel"});
    const Style sp = Styled(s, panel);
    Element row = Make(L"div", {L"row"}, &panel);
    const Style sr = Styled(s, row, L"", &sp);
    CHECK(sr.color == Color::Rgba(0, 1, 0));
    CHECK(Near(sr.columnGap.rem, 0.4f));
    CHECK(sr.borderColor[0] == Color::Rgba(0, 0, 1));
    Element bad = Make(L"div", {L"bad"}, &panel);
    Sources sources;
    sources.sheet = &s;
    std::vector<Error> invalid;
    const Style sb = Compute(bad, Pseudo::None, sources, &sp, false, 0, &invalid);
    CHECK(sb.opacity == 1.0f);  // a var() that names nothing leaves the property unset
    CHECK(invalid.size() == 1);
    // A style attribute sets them too, as style:--ink={...} does.
    const Style si = Styled(s, row, L"--ink: #FF00FF", &sp);
    CHECK(si.color == Color::Rgba(1, 0, 1));
}

// Styling an element takes steps from the evaluation's budget: each selector of the sheet tried, each
// declaration applied, its own custom properties. Once they are spent nothing from the sheet or the
// element's own style applies, and the user agent's sheet still does.
TEST(css_styling_takes_from_the_evaluations_budget) {
    const Sheet s = Read(L"span, p { color: red; opacity: 0.5; --ink: blue; }");
    Sources sources;
    sources.sheet = &s;
    StyleBudget budget;
    sources.budget = &budget;
    const Style a = Compute(Make(L"span"), Pseudo::None, sources, nullptr, false, 0);
    CHECK(a.color == Color::Rgba(1, 0, 0) && Near(a.opacity, 0.5f) && a.custom && a.custom->count(L"--ink"));
    // Two selectors tried, three declarations, and nine characters of custom properties.
    CHECK(budget.left == kStyleSteps - 2 - 3 * kDeclarationSteps - 1);
    budget.left = 2 + kDeclarationSteps;  // the selectors and the first declaration
    const Style b = Compute(Make(L"span"), Pseudo::None, sources, nullptr, false, 0);
    CHECK(b.color == Color::Rgba(1, 0, 0) && b.opacity == 1.0f && !b.custom && budget.left == 0);
    const Style c = Compute(Make(L"p"), Pseudo::None, sources, nullptr, false, 0);
    CHECK(c.display == Display::Block && !(c.color == Color::Rgba(1, 0, 0)));
}

// var() filled in level by level, each level using the one before ten times, grew a value tenfold a
// level: six levels took 19 s and 1.5 GB for one element. A value past kMaxFilled characters or
// kMaxFills var() is now invalid at computed-value time, as one whose var() names nothing, and each
// custom property is filled in once however many read it.
TEST(css_filling_in_var_is_bounded) {
    std::wstring text = L".b { --v0: 1px 1px 1px 1px 1px 1px 1px 1px;";
    for (int i = 1; i <= 6; ++i) text += L" --v" + std::to_wstring(i) + L":" + Repeat(L" var(--v" + std::to_wstring(i - 1) + L")", 10) + L";";
    text += L" width: var(--v6); }";
    const Sheet s = Read(text);
    Sources sources;
    sources.sheet = &s;
    std::vector<Error> invalid;
    auto start = std::chrono::steady_clock::now();
    const Style b = Compute(Make(L"div", {L"b"}), Pseudo::None, sources, nullptr, false, 0, &invalid);
    std::printf("  six levels of var(): %.3f s\n", SecondsSince(start));
    CHECK(SecondsSince(start) < 2.0);
    // --v2 is 800 lengths after 110 var(); --v3 would take 1110, and be 8000 lengths long.
    CHECK(b.custom && b.custom->count(L"--v1") && b.custom->count(L"--v2") && !b.custom->count(L"--v3") && !b.custom->count(L"--v6"));
    CHECK(invalid.size() == 1 && invalid[0].message.find(L"width") == 0);

    // The limits themselves: a value of at most kMaxFilled characters, filled in with at most
    // kMaxFills var().
    const std::wstring word(4000, L'a');
    const Sheet limits = Read(L".c { --a: " + word + L"; --three: " + Repeat(L"var(--a) ", 3) + L"; --five: " + Repeat(L"var(--a) ", 5) +
                              L"; --one: 1; --many: " + Repeat(L"var(--one) ", kMaxFills) + L"; --more: " + Repeat(L"var(--one) ", kMaxFills + 1) +
                              L"; --again: var(--many) var(--one); }");
    sources.sheet = &limits;
    const Style c = Compute(Make(L"div", {L"c"}), Pseudo::None, sources, nullptr, false, 0);
    CHECK(c.custom && c.custom->count(L"--three") && c.custom->at(L"--three").size() <= kMaxFilled && !c.custom->count(L"--five"));
    CHECK(c.custom && c.custom->count(L"--many") && !c.custom->count(L"--more"));
    CHECK(c.custom && !c.custom->count(L"--again"));  // the var() of what it reads count too

    // Custom properties that read each other round in a circle have no value, nor does one that reads
    // them, whatever its fallback; one that reads a property not declared takes its fallback.
    const Sheet circle = Read(L".d { --x: var(--y); --y: var(--x); --z: var(--x, 1px); --w: var(--none, 2px); }");
    sources.sheet = &circle;
    const Style d = Compute(Make(L"div", {L"d"}), Pseudo::None, sources, nullptr, false, 0);
    CHECK(d.custom && !d.custom->count(L"--x") && !d.custom->count(L"--y") && !d.custom->count(L"--z") && d.custom->count(L"--w"));

    // Four hundred properties each reading one of four thousand characters, on one element.
    std::wstring wide = L".e { --big: " + Repeat(L"1px ", 1000) + L";";
    for (int i = 0; i < 400; ++i) wide += L" --p" + std::to_wstring(i) + L": var(--big);";
    const Sheet many = Read(wide + L" width: var(--p1); }");
    sources.sheet = &many;
    start = std::chrono::steady_clock::now();
    const Style e = Compute(Make(L"div", {L"e"}), Pseudo::None, sources, nullptr, false, 0);
    std::printf("  four hundred var() of one long value: %.3f s\n", SecondsSince(start));
    CHECK(SecondsSince(start) < 2.0 && e.custom && e.custom->count(L"--p399"));
}


TEST(css_shorthands_expand_and_keywords_reset) {
    const Sheet s = Read(L".a { margin: 1em 2em; border: 0.1em solid red; border-radius: 50%; flex: 1; background: linear-gradient(red, blue), #000; }\n"
                         L".b { margin: inherit; padding: 1em; padding: initial; }\n");
    Element a = Make(L"div", {L"a"});
    const Style sa = Styled(s, a);
    CHECK(Near(sa.margin[0].rem, 1) && Near(sa.margin[1].rem, 2) && Near(sa.margin[2].rem, 1) && Near(sa.margin[3].rem, 2));
    CHECK(sa.borderStyle[2] == BorderStyle::Solid && Near(sa.borderWidth[2].rem, 0.1f) && sa.borderColor[2] == Color::Rgba(1, 0, 0));
    CHECK(Near(sa.radius[3][1].pct, 50));
    CHECK(sa.flexGrow == 1 && sa.flexShrink == 1 && sa.flexBasis.IsZero());
    // Two layers, the second without an image, as background-image: linear-gradient(...), none.
    CHECK(sa.backgroundImage.size() == 2 && sa.backgroundImage[1].kind == Image::Kind::None && sa.backgroundColor == Color::Rgba(0, 0, 0));
    Element b = Make(L"div", {L"b"}, &a);
    const Style sb = Styled(s, b, L"", &sa);
    CHECK(Near(sb.margin[1].rem, 2));
    CHECK(sb.padding[0].IsZero());
    // A border without a style draws nothing, so its width is 0.
    CHECK(Styled(Read(L"div { border-width: 2px }"), a).borderWidth[0].IsZero());
}

TEST(css_panels_and_flex_items_are_blockified) {
    const Sheet s = Read(L".row { display: flex }");
    Element row = Make(L"div", {L"row"});
    const Style sr = Compute(row, Pseudo::None, Sources{&s, {}, {}}, nullptr, true, 2);
    CHECK(sr.display == Display::Flex);
    CHECK(sr.textAlign == TextAlign::Right);  // a panel at a right anchor lines up on the right
    Element span = Make(L"span", {}, &row);
    CHECK(Styled(s, span, L"", &sr).display == Display::Block);
    CHECK(Compute(Make(L"span"), Pseudo::None, Sources{}, nullptr, true, 0).display == Display::Block);
    CHECK(Compute(row, Pseudo::None, Sources{&s, {}, {}}, nullptr, false, 2).textAlign == TextAlign::Start);  // only a panel follows its anchor
    Sources centred{&s, {}, {}};
    Error error;
    CHECK(ParseDeclarations(L"text-align: center", 1, &centred.inlineStyle, &error));
    CHECK(Compute(row, Pseudo::None, centred, nullptr, true, 2).textAlign == TextAlign::Center);  // unless it says otherwise
}

TEST(css_user_agent_sheet_styles_the_html_elements) {
    const Sheet none;
    CHECK(Styled(none, Make(L"div")).display == Display::Block);
    CHECK(Styled(none, Make(L"span")).display == Display::Inline);
    CHECK(Styled(none, Make(L"b")).fontWeight == 700);
    CHECK(Styled(none, Make(L"i")).fontStyle == FontStyle::Italic);
    CHECK(Styled(none, Make(L"s")).lineThrough);
    CHECK(Styled(none, Make(L"img")).display == Display::InlineBlock);
    // revert goes back to the user agent's value.
    CHECK(Styled(Read(L"b { font-weight: 300; font-weight: revert }"), Make(L"b")).fontWeight == 700);
}

TEST(css_before_and_after_make_boxes_with_content) {
    const Sheet s = Read(L".dot::before { content: \"\\2022  \"; color: red } .tag:after { content: \"!\" }");
    Element e = Make(L"span", {L"dot", L"tag"});
    Sources sources{&s, {}, {}};
    const Style self = Compute(e, Pseudo::None, sources, nullptr, false, 0);
    const Style before = Compute(e, Pseudo::Before, sources, &self, false, 0);
    CHECK(before.hasContent && before.content == L"\x2022 " && before.color == Color::Rgba(1, 0, 0));
    const Style after = Compute(e, Pseudo::After, sources, &self, false, 0);
    CHECK(after.hasContent && after.content == L"!");
    CHECK(!Compute(Make(L"span"), Pseudo::Before, sources, &self, false, 0).hasContent);
}

TEST(css_lengths_resolve_against_the_layout) {
    Length l;
    std::vector<Declaration> d;
    Error e;
    CHECK(ParseDeclarations(L"width: calc(100% - 2em); height: min(50vh, 10rem); left: clamp(1px, 10%, 3em)", 1, &d, &e));
    const Sheet none;
    Sources sources{&none, {}, d};
    const Style s = Compute(Make(L"div"), Pseudo::None, sources, nullptr, false, 0);
    CHECK(Near(s.width.Px(10, 200, 1000, 500), 200 - 20));
    CHECK(Near(s.height.Px(10, 0, 1000, 500), 100));    // 10rem of 10px is less than half of 500
    CHECK(Near(s.inset[3].Px(10, 200, 1000, 500), 20)); // 10% of 200 is between 1px and 3em
}

TEST(css_timing_functions_follow_css_easing) {
    Timing linear;
    linear.x1 = linear.y1 = 0;
    linear.x2 = linear.y2 = 1;
    CHECK(Near(linear.At(0.3f), 0.3f));
    Timing ease;
    CHECK(Near(ease.At(0), 0) && Near(ease.At(1), 1) && ease.At(0.5f) > 0.75f);
    Timing steps;
    steps.kind = Timing::Kind::Steps;
    steps.steps = 4;
    CHECK(Near(steps.At(0.3f), 0.25f) && Near(steps.At(1), 1));
    steps.jump = Timing::Jump::Start;
    CHECK(Near(steps.At(0.3f), 0.5f));
}

TEST(css_values_blend_for_motion) {
    const Sheet s = Read(L".a { opacity: 0.2; color: #000000; width: 2em; rotate: 0deg; transform: translate(0, 0) scale(1) }\n"
                         L".b { opacity: 0.8; color: #FFFFFF; width: 4em; rotate: 90deg; transform: translate(1em, 0) scale(2) }\n");
    const Style a = Styled(s, Make(L"div", {L"a"})), b = Styled(s, Make(L"div", {L"b"}));
    Style m = a;
    CHECK(Blend(L"opacity", a, b, 0.5f, &m) && Near(m.opacity, 0.5f));
    CHECK(Blend(L"color", a, b, 0.5f, &m) && Near(m.color.r, 0.5f));
    CHECK(Blend(L"width", a, b, 0.25f, &m) && Near(m.width.rem, 2.5f));
    CHECK(Blend(L"rotate", a, b, 0.5f, &m) && Near(*m.rotate, 45));
    CHECK(Blend(L"transform", a, b, 0.5f, &m) && m.transform.size() == 2 && Near(m.transform[0].x.rem, 0.5f) && Near(m.transform[1].a[0], 1.5f));
    // Values that cannot blend switch at the halfway point.
    const Style c = Styled(Read(L"div { display: none }"), Make(L"div"));
    CHECK(!Blend(L"display", a, c, 0.4f, &m) && m.display == a.display);
    CHECK(!Blend(L"display", a, c, 0.6f, &m) && m.display == Display::None);
}
