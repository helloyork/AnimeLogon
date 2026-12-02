// The styles of format 2 components (css.h): reading sheets and values as CSS does, refusing what is
// not supported where it is written, selectors and specificity, the cascade and inheritance, var(),
// and values in between for motion.
#include <cmath>
#include <string>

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
