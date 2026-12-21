// The ready-made groups of a format 2 component: text styles (<textstyle/>), the backdrop's fills, edge and
// shadow (<backdrop/>), the gradient of the text effects (<texteffects/>), and extend on any element that
// holds words. What is read and refused, what each gives the elements that name it, and what is drawn.
#include <windows.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "animelogon/alc.h"
#include "animelogon/alcrender.h"
#include "animelogon/alctext.h"
#include "animelogon/material.h"
#include "animelogon/skinpreview.h"
#include "animelogon/text.h"
#include "boxes.h"
#include "check.h"

using namespace animelogon;

namespace {

const std::wstring kMeta = L"<meta format=\"2\" name=\"Groups\"/>\n";
const RegionalFormat kUs{L"en-US", L"h:mm tt", L"dddd, MMMM d, yyyy"};
using Values = std::map<std::wstring, std::wstring>;

std::shared_ptr<const alc::Component> Compile(const std::wstring &text, std::wstring *error = nullptr) {
    auto c = std::make_shared<alc::Component>();
    std::wstring why;
    if (!alc::Parse(ToUtf8(kMeta + text), c.get(), &why)) {
        if (error) *error = why;
        else std::printf("  %s\n", ToUtf8(why).c_str());
        return nullptr;
    }
    return c;
}

// Whether `text` is refused with `words` in the reason.
bool Fails(const std::wstring &text, const std::wstring &words) {
    std::wstring why;
    if (Compile(text, &why)) return std::printf("  accepted: %s\n", ToUtf8(text).c_str()), false;
    if (why.find(words) != std::wstring::npos) return true;
    return std::printf("  refused otherwise: %s\n", ToUtf8(why).c_str()), false;
}
bool SettingsFail(const std::wstring &settings, const std::wstring &words) {
    return Fails(L"<settings>" + settings + L"</settings><div>a</div>", words);
}

alc::Moment At() {
    alc::Moment m;
    m.local.wYear = 2026, m.local.wMonth = 12, m.local.wDay = 7, m.local.wDayOfWeek = 1, m.local.wHour = 21, m.local.wMinute = 5;
    m.format = kUs;
    m.locked = true;
    return m;
}

skin::Resolved Render(const std::shared_ptr<const alc::Component> &c, const Values &values = {}) { return alc::Instance(c, values).Render(At()); }

bool Near(float a, float b) { return std::fabs(a - b) < 0.0005f; }
std::wstring Fallback(const alc::Component &c, const std::wstring &key) {
    const alc::Setting *s = c.FindSetting(key);
    return s ? s->fallback : L"(no setting)";
}

// What is drawn of `c` over a black 640 by 360 picture.
struct Drawn {
    std::vector<uint8_t> bgra;
    bool Of(const std::shared_ptr<const alc::Component> &c, const Values &values = {}, std::shared_ptr<std::map<std::wstring, data::Picture>> pictures = nullptr) {
        Picture background, out;
        background.width = 640;
        background.height = 360;
        background.bgra.assign((size_t)640 * 360 * 4, 0);
        for (size_t i = 3; i < background.bgra.size(); i += 4) background.bgra[i] = 255;
        SkinPreview preview;
        if (pictures) preview.SetPictures(pictures);
        if (!preview.Render(background, std::make_shared<alc::Instance>(c, values), true, ClockStyle{}, kUs, At().local, &out, nullptr, false, nullptr)) return false;
        bgra = std::move(out.bgra);
        return bgra.size() == (size_t)640 * 360 * 4;
    }
    const uint8_t *Px(int x, int y) const { return bgra.data() + ((size_t)y * 640 + x) * 4; }
    // The pixels whose colour `is` takes (red, green, blue).
    template <class Is>
    int Count(Is is, int left = 0, int right = 640) const {
        int n = 0;
        for (int y = 0; y < 360; ++y)
            for (int x = left; x < right; ++x) n += is(Px(x, y)[2], Px(x, y)[1], Px(x, y)[0]);
        return n;
    }
};

}  // namespace

// --- text styles ----------------------------------------------------------------------------------

TEST(AlcGroupsATextStyleIsSettingsAndTheirCss) {
    const auto c = Compile(LR"(<settings>
  <font id="font" label="Font" default="Georgia"/>
  <color id="color" label="Colour" default="#102030"/>
  <properties>
    <textstyle id="title" label="Title" font={Settings.font} color={Settings.color} weight="600" size="0.5" tracking="0.1" max="8" case="upper" figures="tabular"/>
    <textstyle id="note" label="Note" size="0.4" opacity="0.5" without="font max rise case style figures"/>
  </properties>
</settings>
<div>
  <p extend="title">a</p>
  <span extend="note">b</span>
  <p class="own" extend="title" style="letter-spacing: 0">c</p>
</div>
<style>.own { font-weight: 300; color: #FF0000; }</style>)");
    CHECK(c != nullptr);
    if (!c) return;
    const alc::Group *title = c->FindGroup(L"title");
    CHECK(title && title->preset == alc::Preset::TextStyle && title->properties && title->toggle.empty());
    // Its fields are settings, with the attributes their defaults; those it goes without are not.
    size_t fields = 0;
    for (const alc::Setting &s : c->settings) fields += s.group == L"title";
    CHECK(fields == 11);
    CHECK(Fallback(*c, L"title.weight") == L"600" && c->FindSetting(L"title.font")->follows == L"font" && Fallback(*c, L"title.case") == L"upper");
    CHECK(c->FindSetting(L"note.size") && c->FindSetting(L"note.color") && !c->FindSetting(L"note.max") && !c->FindSetting(L"note.font"));

    const skin::Resolved r = Render(c);
    const std::vector<const skin::Box *> ps = boxes::All(r, L"p");
    const skin::Box *span = boxes::First(r, L"span");
    CHECK(ps.size() == 2 && span);
    if (ps.size() != 2 || !span) return;
    const css::Style &s = ps[0]->style;
    CHECK(s.fontFamily == std::vector<std::wstring>{L"Georgia"} && s.fontWeight == 600 && Near(s.fontSize.rem, 0.5f));
    CHECK(Near(s.letterSpacing.rem, 0.05f) && Near(s.maxWidth.rem, 8.0f) && s.textTransform == css::TextTransform::Uppercase);
    CHECK(s.overflowX == css::Overflow::Clip && s.textOverflow == css::TextOverflow::Ellipsis && !s.numericFeatures.empty());
    CHECK(Near(s.color.r, 0x10 / 255.0f) && Near(s.color.b, 0x30 / 255.0f));
    // What a style goes without, it does not say: the element keeps what it has.
    CHECK(Near(span->style.opacity, 0.5f) && Near(span->style.fontSize.rem, 0.4f) && span->style.fontFamily.empty() && span->style.maxWidth.kind != css::Length::Kind::Value);
    // The component's own rules and styles win.
    CHECK(ps[1]->style.fontWeight == 300 && ps[1]->style.color.r > 0.99f && ps[1]->style.letterSpacing.IsZero() && Near(ps[1]->style.fontSize.rem, 0.5f));

    // The person's values; a width of 0 is none.
    const skin::Resolved set = Render(c, {{L"title.size", L"1.2"}, {L"title.max", L"0"}, {L"color", L"#FFFFFF"}, {L"title.rise", L"0.1"}});
    const css::Style &t = boxes::First(set, L"p")->style;
    CHECK(Near(t.fontSize.rem, 1.2f) && t.maxWidth.kind != css::Length::Kind::Value && t.overflowX == css::Overflow::Visible && Near(t.color.r, 1.0f));
}

TEST(AlcGroupsATextStyleCanBeSwitchedOff) {
    const auto c = Compile(LR"(<settings>
  <toggle id="seconds" label="Seconds" default="true"/>
  <textstyle id="date" label="Date" show="false"/>
  <textstyle id="time" label="Time" toggle={Settings.seconds}/>
</settings>
<div>
  <p extend="date">date</p>
  <p extend="time">time</p>
  <button extend="date" on:click={Screen.wake()}>wake</button>
</div>
<div extend="date">panel</div>
<style>p:first-child { color: #00FF00; }</style>)");
    CHECK(c != nullptr);
    if (!c) return;
    CHECK(c->FindGroup(L"date")->toggle == L"date.show" && Fallback(*c, L"date.show") == L"false");
    // Off, what extends it is not there: not an element the sheet counts, nor a button, nor a panel.
    skin::Resolved r = Render(c);
    CHECK(boxes::Words(r) == L"time" && r.panels.size() == 1 && r.buttons.empty());
    CHECK(boxes::First(r, L"p")->style.color.g > 0.99f && boxes::First(r, L"p")->style.color.r < 0.01f);
    r = Render(c, {{L"date.show", L"on"}});
    CHECK(r.panels.size() == 2 && r.buttons.size() == 1 && boxes::All(r, L"p").size() == 2);
    // A toggle the style names is its row's switch on the page, which the markup reads.
    CHECK(c->FindGroup(L"time")->toggle == L"seconds" && boxes::All(Render(c, {{L"seconds", L"off"}}), L"p").size() == 1);
}

TEST(AlcGroupsHoldFieldsWrittenAgainAndTheComponentsOwn) {
    const auto c = Compile(LR"(<settings>
  <textstyle id="quote" label="Quote" weight="300">
    <number id="size" label="How large" default="3" min="0.1" max="8" step="0.1" unit="times"/>
    <number id="gap" label="Space above" default="0.2" min="0" max="1" step="0.01" unit="em"/>
  </textstyle>
  <backdrop opacity="0.5" shape="plate">
    <choice id="fill" label="Fill" default="cover"><option value="cover" label="The cover"><number id="wash" label="Wash" default="1"/></option><option value="gradient" label="Gradient"/></choice>
  </backdrop>
</settings>
<div extend="backdrop"><p extend="quote" style="margin-top: {Settings.quote.gap}rem">a</p></div>)");
    CHECK(c != nullptr);
    if (!c) return;
    // In the field's own place, the rest after the fields.
    std::vector<std::wstring> names;
    for (const alc::Setting &s : c->settings)
        if (s.group == L"quote") names.push_back(s.name);
    CHECK(names.size() == 12 && names[2] == L"size" && names.back() == L"gap");
    CHECK(c->FindSetting(L"quote.size")->max == 8 && !c->FindSetting(L"quote.size")->readyMade && c->FindSetting(L"quote.weight")->readyMade);
    CHECK(Near(boxes::First(Render(c, {{L"quote.size", L"6"}}), L"p")->style.fontSize.rem, 6.0f));
    // The fields of an option its own list has not are not there, and one it does not know is drawn as a colour.
    CHECK(c->FindSetting(L"backdrop.colors") && c->FindSetting(L"backdrop.colors")->whileOption == L"gradient" && c->FindSetting(L"backdrop.wash"));
    CHECK(!c->FindSetting(L"backdrop.tint") && !c->FindSetting(L"backdrop.picture") && c->FindGroup(L"backdrop")->filled);
    const skin::Box *plate = boxes::First(Render(c), L"::backdrop");
    CHECK(plate && plate->style.backgroundColor.a > 0.99f && Near(plate->style.opacity, 0.5f));
    // The component's own words are its to translate; AnimeLogon's are not.
    const std::vector<std::wstring> texts = alc::Texts(*c);
    auto says = [&](const wchar_t *t) { return std::find(texts.begin(), texts.end(), t) != texts.end(); };
    CHECK(says(L"How large") && says(L"Space above") && says(L"The cover") && says(L"Quote") && !says(c->FindSetting(L"quote.weight")->label.c_str()));
}

TEST(AlcGroupsRefuseWhatTheyCannotTake) {
    const std::wstring title = L"<textstyle id=\"title\" label=\"T\"/>";
    CHECK(SettingsFail(L"<textstyle/>", L"says which text it is for"));
    CHECK(SettingsFail(L"<textstyle id=\"title\"/>", L"says which text it is for"));
    CHECK(SettingsFail(L"<textstyle id=\"t\" label=\"T\" colour=\"#FFFFFF\"/>", L"has no attribute colour"));
    CHECK(SettingsFail(L"<textstyle id=\"t\" label=\"T\" size=\"9\"/>", L"is not a value for size"));
    CHECK(SettingsFail(L"<textstyle id=\"t\" label=\"T\" without=\"sise\"/>", L"it has no field sise"));
    CHECK(SettingsFail(L"<textstyle id=\"t\" label=\"T\" size=\"9\" without=\"size\"/>", L"is not a value for size"));
    CHECK(SettingsFail(L"<textstyle id=\"t\" label=\"T\" show=\"yes\"/>", L"show is true or false"));
    CHECK(SettingsFail(L"<toggle id=\"on\" label=\"On\" default=\"true\"/><textstyle id=\"t\" label=\"T\" show=\"true\" toggle={Settings.on}/>", L"not both"));
    CHECK(SettingsFail(L"<color id=\"c\" label=\"C\"/><textstyle id=\"t\" label=\"T\" toggle={Settings.c}/>", L"not a <toggle>"));
    CHECK(SettingsFail(L"<color id=\"c\" label=\"C\"/><textstyle id=\"t\" label=\"T\" size={Settings.c}/>", L"a setting of another kind"));
    CHECK(SettingsFail(L"<color id=\"c\" label=\"C\"/><textstyle id=\"t\" label=\"T\" size={Settings.c} without=\"size\"/>", L"size"));
    CHECK(SettingsFail(L"<textstyle id=\"t\" label=\"T\" size=\"1\"><number id=\"size\" label=\"S\" default=\"1\"/></textstyle>", L"write its default there"));
    CHECK(SettingsFail(L"<textstyle id=\"t\" label=\"T\"><text id=\"size\" label=\"S\" default=\"1\"/></textstyle>", L"is of another kind than <text>"));
    CHECK(SettingsFail(L"<textstyle id=\"t\" label=\"T\"><group id=\"g\" label=\"G\"><toggle id=\"x\" label=\"X\" default=\"true\"/></group></textstyle>", L"not <group>"));
    CHECK(SettingsFail(L"<shadow><number id=\"n\" label=\"N\"/></shadow>", L"<shadow> holds nothing"));
    CHECK(SettingsFail(L"<backdrop fill=\"glass\"/>", L"is not a value for fill"));
    CHECK(SettingsFail(L"<backdrop picture=\"assets/a.png\"/>", L"a picture is the person's to choose"));
    CHECK(SettingsFail(L"<backdrop recolors=\"color\"/>", L"recolors={Settings.color}"));
    CHECK(SettingsFail(L"<number id=\"n\" label=\"N\"/><backdrop recolors={Settings.n}/>", L"recolors"));
    CHECK(SettingsFail(L"<backdrop glow-reach=\"1 2\"/>", L"glow-reach"));
    CHECK(SettingsFail(L"<backdrop sheen=\"2\"/>", L"sheen"));
    auto extendFails = [&](const std::wstring &markup, const wchar_t *words) {
        return Fails(L"<settings>" + title + L"<textstyle id=\"other\" label=\"O\"/><shadow/><animation/></settings>" + markup, words);
    };
    CHECK(extendFails(L"<div><p extend=\"shadow\">a</p></div>", L"is a panel's"));
    CHECK(extendFails(L"<div><p extend=\"title other\">a</p></div>", L"an element has one text style"));
    CHECK(extendFails(L"<div><p extend=\"title\" extend:title={true}>a</p></div>", L"names title twice"));
    CHECK(extendFails(L"<div><img src=\"assets/a.png\" extend=\"title\"/></div>", L"is drawn with a <glow/> alone"));
    CHECK(extendFails(L"<div><p extend=\"titel\">a</p></div>", L"has no ready-made group titel"));
    CHECK(extendFails(L"<div><p extend={Settings.title}>a</p></div>", L"extend"));
    CHECK(extendFails(L"<div><p>{Settings.title.max2}</p></div>", L"max2"));
    // A component has room for the fields the ready-made groups gained.
    std::wstring many;
    for (int i = 0; i < 320; ++i) many += L"<toggle id=\"t" + std::to_wstring(i) + L"\" label=\"T\" default=\"true\"/>";
    CHECK(Compile(L"<settings>" + many + L"</settings><div>a</div>") != nullptr);
    CHECK(SettingsFail(many + L"<toggle id=\"more\" label=\"T\" default=\"true\"/>", L"320"));
}

TEST(AlcGroupsExtendOnACondition) {
    const auto c = Compile(LR"(<settings>
  <toggle id="big" label="Big" default="false"/>
  <textstyle id="small" label="Small" size="0.5"/>
  <backdrop opacity="1" shape="plate" fill="color"/>
</settings>
<div extend:backdrop={Settings.big}>
  {#each {1, 2} as n}<p extend:small={n == 2}>{n}</p>{/each}
</div>)");
    CHECK(c != nullptr);
    if (!c) return;
    skin::Resolved r = Render(c);
    const std::vector<const skin::Box *> ps = boxes::All(r, L"p");
    CHECK(ps.size() == 2 && Near(ps[0]->style.fontSize.rem, 1.0f) && Near(ps[1]->style.fontSize.rem, 0.5f));
    CHECK(boxes::All(r, L"::backdrop").empty());
    r = Render(c, {{L"big", L"on"}});
    CHECK(boxes::All(r, L"::backdrop").size() == 1);

    // Of several text styles, the last that holds goes over those before it.
    const auto two = Compile(LR"(<settings>
  <textstyle id="task" label="Task" size="0.5" weight="400"/>
  <textstyle id="late" label="Late" weight="700" without="size"/>
</settings>
<div>{#each {1, 2} as n}<p extend="task" extend:late={n == 2}>{n}</p>{/each}</div>)");
    CHECK(two != nullptr);
    if (!two) return;
    const skin::Resolved tasks = Render(two);
    const std::vector<const skin::Box *> rows = boxes::All(tasks, L"p");
    CHECK(rows.size() == 2 && rows[0]->style.fontWeight == 400 && rows[1]->style.fontWeight == 700 && Near(rows[1]->style.fontSize.rem, 0.5f));
}

// --- backdrops ------------------------------------------------------------------------------------

TEST(AlcGroupsABackdropAsPublishedIsThePanelsOwn) {
    // One that writes no fill, its new settings as they come: what the panel drew before there were any.
    const auto c = Compile(L"<settings><backdrop opacity=\"0.4\" shape=\"plate\" color=\"#203040\"/></settings><div extend=\"backdrop\">a</div>");
    CHECK(c != nullptr);
    if (!c) return;
    skin::Resolved r = Render(c, {{L"backdrop.blur", L"0.5"}});
    CHECK(boxes::All(r, L"::backdrop").empty() && Near(r.panels[0].backdrop, 0.4f) && Near(r.panels[0].glass, 0.5f) && r.panels[0].backdropColor == 0xFF203040);
    // With one of them set it is boxes, which look as the panel's own did: a blur shows however faint the plate.
    r = Render(c, {{L"backdrop.blur", L"0.5"}, {L"backdrop.outline", L"1"}});
    const skin::Box *plate = boxes::First(r, L"::backdrop");
    CHECK(plate && plate->behind && r.panels[0].backdrop == 0.0f && r.panels[0].glass == 0.0f);
    if (!plate) return;
    CHECK(Near(plate->style.opacity, 1.0f) && Near(plate->style.backgroundColor.a, 0.4f) && plate->style.backdropFilter.size() == 2);
    CHECK(Near(plate->style.backdropFilter[0].radius.rem, 0.25f) && Near(plate->style.backdropFilter[1].amount, 1.0f));
    CHECK(Near(plate->style.borderWidth[0].rem, 0.0625f) && plate->style.borderStyle[0] == css::BorderStyle::Solid);
    CHECK(boxes::First(Render(c, {{L"backdrop.opacity", L"0"}, {L"backdrop.outline", L"1"}}), L"::backdrop") == nullptr);
    CHECK(boxes::First(Render(c, {{L"backdrop.opacity", L"0"}, {L"backdrop.outline", L"1"}, {L"backdrop.blur", L"0.5"}}), L"::backdrop") != nullptr);
}

TEST(AlcGroupsABackdropsFillsEdgeAndShadow) {
    const auto c = Compile(LR"(<settings>
  <toggle id="plate" label="Plate" default="true"/>
  <number id="strength" label="Strength" default="0.8" min="0" max="1"/>
  <backdrop toggle={Settings.plate} opacity={Settings.strength} without="opacity" shape="plate" fill="acrylic" color="#101218" blur="1" outline="0.2" drop="0.3"/>
</settings>
<div extend="backdrop">a</div>)");
    CHECK(c != nullptr);
    if (!c) return;
    CHECK(!c->FindSetting(L"backdrop.opacity") && c->FindGroup(L"backdrop")->toggle == L"plate" && c->FindGroup(L"backdrop")->filled);
    auto plate = [&](const Values &v) {
        const skin::Resolved r = Render(c, v);
        const skin::Box *b = boxes::First(r, L"::backdrop");
        return b ? std::optional<css::Style>(b->style) : std::nullopt;
    };
    const auto acrylic = plate({}), clear = plate({{L"backdrop.fill", L"clear"}}), light = plate({{L"backdrop.fill", L"light"}}),
               gradient = plate({{L"backdrop.fill", L"gradient"}}), color = plate({{L"backdrop.fill", L"color"}});
    CHECK(acrylic && clear && light && gradient && color);
    if (!acrylic || !clear || !light || !gradient || !color) return;
    CHECK(Near(acrylic->opacity, 0.8f) && Near(acrylic->backgroundColor.a, 0.4f) && Near(acrylic->backdropFilter[1].amount, 1.6f) && acrylic->boxShadow.size() == 1);
    CHECK(Near(acrylic->borderColor[0].a, 0.2f) && Near(clear->borderColor[0].a, 0.48f) && Near(light->borderColor[0].a, 0.86f));
    CHECK(Near(clear->backgroundColor.a, 0.1f) && Near(light->backgroundColor.a, 0.8f) && Near(color->backgroundColor.a, 1.0f));
    CHECK(gradient->backgroundImage.size() == 1 && gradient->backgroundImage[0].gradient.stops.size() == 3 && Near(gradient->backgroundImage[0].gradient.angle, 135.0f));
    // Its light from above goes with the fill; a colour and a gradient have none.
    CHECK(boxes::All(Render(c), L"::sheen").size() == 1 && boxes::All(Render(c, {{L"backdrop.fill", L"color"}}), L"::sheen").empty());
    // An edge that glows; the switch and the strength turn all of it off.
    const auto neon = plate({{L"backdrop.outline", L"1"}, {L"backdrop.outline_color", L"#FF00FF"}, {L"backdrop.outline_glow", L"0.5"}});
    CHECK(neon && neon->boxShadow.size() == 2 && Near(neon->boxShadow[0].blur.rem, 0.5f) && neon->boxShadow[0].color.g < 0.01f);
    CHECK(!plate({{L"plate", L"off"}}) && !plate({{L"strength", L"0"}}));
    CHECK(Near(plate({{L"strength", L"0.5"}})->opacity, 0.5f));
}

TEST(AlcGroupsTheMaterialsOfAPlate) {
    // The choice offered is the table of materials, each with the fields that only it has under it.
    const std::vector<skin::PresetField> fields = skin::PresetFields(L"backdrop");
    auto field = [&](const std::wstring &id) -> const skin::PresetField * {
        const auto at = std::find_if(fields.begin(), fields.end(), [&](const skin::PresetField &f) { return f.id == id; });
        return at == fields.end() ? nullptr : &*at;
    };
    const skin::PresetField *fill = field(L"fill");
    CHECK(fill && fill->options.size() == material::All().size() && fill->fallback == material::Plain().id);
    if (!fill) return;
    // How a field is written as the plate's attribute.
    auto written = [](std::wstring id) {
        std::replace(id.begin(), id.end(), L'_', L'-');
        return id;
    };
    std::set<std::wstring> ids;
    for (size_t i = 0; i < material::All().size(); ++i) {
        const material::Material &m = material::All()[i];
        CHECK(ids.insert(m.id).second && material::Find(m.id) == &m && &material::Of(m.id) == &m);
        CHECK(fill->options[i].value == m.id && fill->options[i].label == m.label);
        CHECK(fill->detail.find(m.label) != std::wstring::npos);  // the page says what each is
        auto own = [&](const std::wstring &name) {
            return std::any_of(m.fields.begin(), m.fields.end(), [&](const skin::PresetField &f) { return written(f.id) == name; });
        };
        // What its recipe reads is there to be read.
        CHECK(!m.ink || own(m.ink));
        CHECK(!m.paint.strength.field || own(m.paint.strength.field));
        if (m.bevel)
            for (const material::Amount *a : {&m.bevel->bend, &m.bevel->width, &m.bevel->split}) CHECK(a->field && own(a->field));
        if (m.paint.kind == material::Paint::Kind::Gradient) CHECK(own(L"colors") && own(L"angle"));
        if (m.paint.kind == material::Paint::Kind::Picture) CHECK(own(L"picture") && own(L"picture-blur") && own(L"picture-dim"));
        for (const skin::PresetField &f : m.fields) {
            const skin::PresetField *offered = field(f.id);
            CHECK(offered && offered->parent == L"fill" && offered->option == m.id);
            CHECK(std::count_if(fields.begin(), fields.end(), [&](const skin::PresetField &x) { return x.id == f.id; }) == 1);
        }
        // What the page shows beside those are fields every plate has.
        for (const std::wstring &shared : material::Uses(m)) {
            const skin::PresetField *f = field(shared);
            CHECK(f && f->parent.empty());
        }
    }
    const std::map<std::wstring, std::vector<std::wstring>> uses = {
        {L"acrylic", {L"color", L"blur", L"saturation"}}, {L"clear", {L"blur", L"saturation"}}, {L"liquid", {L"color", L"blur", L"saturation"}}, {L"light", {L"blur", L"saturation"}},
        {L"color", {L"color", L"blur"}},                  {L"gradient", {L"blur"}},             {L"picture", {L"color"}}};
    for (const auto &[id, shared] : uses) CHECK(material::Find(id) && material::Uses(*material::Find(id)) == shared);
    // A choice of a component's own is a plate of one colour.
    CHECK(!material::Find(L"cover") && &material::Of(L"cover") == &material::Plain());
}

TEST(AlcGroupsAPlateOfLiquidGlassBendsWhatIsUnderIt) {
    const auto plate = [](const std::wstring &more) -> skin::Box {
        const auto c = Compile(L"<settings><backdrop opacity=\"1\" shape=\"plate\" " + more + L"/></settings><div anchor=\"center\" size=\"5\" extend=\"backdrop\">A</div>");
        CHECK(c != nullptr);
        if (!c) return {};
        const skin::Resolved r = Render(c);
        CHECK(r.panels.size() == 1 && r.panels[0].root && !r.panels[0].root->children.empty());
        return r.panels.empty() || !r.panels[0].root || r.panels[0].root->children.empty() ? skin::Box{} : r.panels[0].root->children.front();
    };
    const auto insets = [](const skin::Box &b) {
        return std::count_if(b.style.boxShadow.begin(), b.style.boxShadow.end(), [](const css::Shadow &s) { return s.inset; });
    };
    const skin::Box whole = plate(L"fill=\"liquid\" blur=\"1\" outline=\"0.14\"");
    CHECK(whole.tag == L"::backdrop" && whole.lens && whole.lens.split > 0.0f);
    // Clearer than other glass, at the same blur; its edge is light rather than a line.
    const skin::Box clear = plate(L"fill=\"clear\" blur=\"1\" outline=\"0.14\"");
    CHECK(!clear.lens && insets(clear) == 0 && insets(whole) == 3);
    CHECK(whole.style.backdropFilter.size() == 2 && clear.style.backdropFilter.size() == 2 &&
          whole.style.backdropFilter[0].radius.rem < clear.style.backdropFilter[0].radius.rem / 5);
    CHECK(insets(plate(L"fill=\"liquid\" blur=\"1\"")) == 0);
    // Without a blur it bends what is under it as sharp as it is.
    const skin::Box sharp = plate(L"fill=\"liquid\"");
    CHECK(sharp.lens == whole.lens && sharp.style.backdropFilter.empty());
    // Each of its settings, and a bevel of another width bends as steeply.
    const skin::Lens twice = plate(L"fill=\"liquid\" refraction=\"2\"").lens, wide = plate(L"fill=\"liquid\" bevel=\"2\"").lens;
    CHECK(Near(twice.bend, whole.lens.bend * 2) && Near(twice.width, whole.lens.width));
    CHECK(Near(wide.bend, whole.lens.bend * 2) && Near(wide.width, whole.lens.width * 2));
    CHECK(plate(L"fill=\"liquid\" dispersion=\"0\"").lens.split == 0.0f);
    CHECK(!plate(L"fill=\"liquid\" refraction=\"0\"").lens);
    // A plate drawn with another bevel is another plate.
    CHECK(sharp != plate(L"fill=\"liquid\" refraction=\"0.5\""));
}

TEST(AlcGroupsALightPlateRecolorsTheWords) {
    const auto c = Compile(LR"(<settings>
  <color id="color" label="Colour" default="#FFFFFF"/>
  <color id="accent" label="Accent" default="#FF0000"/>
  <group id="bar" label="Bar"><color id="track" label="Track" default={Settings.color}/></group>
  <textstyle id="title" label="Title" color={Settings.color}/>
  <textstyle id="fixed" label="Fixed" color={Settings.color} without="color"/>
  <texteffects/>
  <backdrop opacity="1" shape="plate" fill="acrylic" recolors={Settings.color}/>
</settings>
<div extend="backdrop texteffects">
  <p extend="title">{Settings.color} {Settings.accent} {Settings.bar.track} {Settings.texteffects.glow_color}</p>
  <p extend="fixed">b</p>
</div>)");
    CHECK(c != nullptr);
    if (!c) return;
    CHECK(boxes::Words(Render(c)).find(L"#FFFFFF #FF0000 #FFFFFF #FFFFFF") == 0);
    const Values light = {{L"backdrop.fill", L"light"}, {L"backdrop.ink", L"#101010"}};
    const skin::Resolved r = Render(c, light);
    CHECK(boxes::Words(r).find(L"#101010 #FF0000 #101010 #FFFFFF") == 0);
    CHECK(Near(boxes::All(r, L"p")[0]->style.color.r, 16 / 255.0f) && Near(boxes::All(r, L"p")[1]->style.color.r, 16 / 255.0f));
    // A text given another colour keeps it; a glow is no light plate. What the settings app shows is the setting.
    Values own = light;
    own[L"title.color"] = L"#00FF00";
    CHECK(Near(boxes::All(Render(c, own), L"p")[0]->style.color.g, 1.0f));
    Values glow = light;
    glow[L"backdrop.shape"] = L"glow";
    CHECK(boxes::Words(Render(c, glow)).find(L"#FFFFFF") == 0);
    CHECK(alc::EffectiveText(*c, light, *c->FindSetting(L"color")) == L"#FFFFFF" && alc::Recolored(*c, light).size() == 3);
}

TEST(AlcGroupsABackdropIsDrawnBehindTheElement) {
    // Behind the panel's own background and not cut by what it clips; round an element within it, which keeps
    // its room in the line.
    const auto c = Compile(LR"(<settings>
  <backdrop id="plate" opacity="1" shape="plate" fill="color" color="#FF0000" padding-x="1" padding-y="1" radius="0"/>
  <backdrop id="chip" opacity="1" shape="plate" fill="color" color="#0000FF" padding-x="0" padding-y="0" radius="0"/>
</settings>
<div anchor="center" size="10" extend="plate" style="width: 4rem; height: 2rem; background: #00FF00; overflow: hidden">
  <span extend="chip" style="width: 1rem; height: 1rem"></span>
</div>)");
    CHECK(c != nullptr);
    if (!c) return;
    Drawn d;
    CHECK(d.Of(c));
    if (d.bgra.empty()) return;
    const int em = 36;
    const int red = d.Count([](int r, int g, int b) { return r > 250 && g < 5 && b < 5; }), green = d.Count([](int r, int g, int b) { return g > 250 && r < 5 && b < 5; }),
              blue = d.Count([](int r, int g, int b) { return b > 250 && g < 5 && r < 5; });
    CHECK(std::abs(red - (6 * 4 - 4 * 2) * em * em) < 600);
    CHECK(std::abs(green - (4 * 2 - 1) * em * em) < 600 && std::abs(blue - em * em) < 200);
}

TEST(AlcGroupsAReflectionBeginsBeyondThePlate) {
    // Whether the plate writes its fill or not: nothing of the reflection is over it, and it begins at its foot.
    for (const wchar_t *fill : {L"", L" fill=\"color\"", L" outline=\"0.2\""}) {
        const auto c = Compile(L"<settings><backdrop opacity=\"1\" shape=\"plate\" color=\"#FF0000\" padding-x=\"1\" padding-y=\"1\" radius=\"0\"" + std::wstring(fill) +
                               L"/><reflection edge=\"bottom\" opacity=\"1\" gap=\"0\" length=\"1\"/></settings>"
                               L"<div anchor=\"center\" size=\"10\" extend=\"backdrop reflection\" style=\"width: 2rem; height: 1rem; background: #00FF00\"></div>");
        CHECK(c != nullptr);
        Drawn d;
        if (!c || !d.Of(c)) {
            CHECK(false);
            continue;
        }
        // The panel is 162 to 198 down the middle, its plate 126 to 234; the green of the panel comes again a
        // padding below the plate's foot.
        auto green = [&](int y) { return d.Px(320, y)[1] > 60 && d.Px(320, y)[2] < 40; };
        auto red = [&](int y) { return d.Px(320, y)[2] > 60 && d.Px(320, y)[1] < 40; };
        CHECK(green(180) && red(205) && red(228) && red(240) && red(264) && green(276) && green(290));
    }
}

TEST(AlcGroupsABackdropShowsThePictureChosen) {
    const auto c = Compile(LR"(<settings>
  <backdrop opacity="1" shape="plate" fill="picture" color="#00FF00" padding-x="0" padding-y="0" radius="0" outline="1" outline-color="#FF0000"/>
</settings>
<div anchor="center" size="10" extend="backdrop" style="width: 4rem; height: 2rem"></div>)");
    CHECK(c != nullptr);
    if (!c) return;
    const std::wstring id(64, L'c');
    const alc::Instance chosen(c, {{L"backdrop.picture", id}}), none(c, {}), other(c, {{L"backdrop.fill", L"color"}});
    CHECK(chosen.pictures() == std::vector<std::wstring>{id} && !chosen.unchosen() && none.unchosen() && !other.unchosen());
    data::Picture blue;
    blue.width = blue.height = 8;
    std::vector<uint8_t> px(8 * 8 * 4);
    for (size_t i = 0; i < px.size(); i += 4) px[i] = 255, px[i + 3] = 255;
    blue.id = data::PictureId(8, 8, px.data(), px.size());
    blue.bgra = std::make_shared<const std::vector<uint8_t>>(std::move(px));
    auto pictures = std::make_shared<std::map<std::wstring, data::Picture>>();
    (*pictures)[alc::PictureValue(id)] = blue;
    Drawn d;
    CHECK(d.Of(c, {{L"backdrop.picture", id}}, pictures));
    if (d.bgra.empty()) return;
    auto isBlue = [](int r, int g, int b) { return b > 250 && g < 5 && r < 5; };
    auto isRed = [](int r, int g, int b) { return r > 250 && g < 5 && b < 5; };
    auto isGreen = [](int r, int g, int b) { return g > 250 && r < 5 && b < 5; };
    // The picture over all of it, the edge over the picture; without one, the colour.
    const int blues = d.Count(isBlue), reds = d.Count(isRed), greens = d.Count(isGreen);
    CHECK(d.Of(c));
    std::printf("  with a picture %d blue, %d red, %d green; without %d blue, %d green\n", blues, reds, greens, d.Count(isBlue), d.Count(isGreen));
    CHECK(std::abs(blues - 144 * 72) < 1400 && reds > 400 && greens == 0);
    CHECK(d.Count(isBlue) == 0 && std::abs(d.Count(isGreen) - 144 * 72) < 1400);
}

// --- glows ----------------------------------------------------------------------------------------

TEST(AlcGroupsAGlowIsSettingsAndWhoNamesIt) {
    const auto c = Compile(LR"(<settings>
  <color id="color" label="Colour" default="#3060FF"/>
  <properties>
    <glow/>
    <glow id="neon" label="Neon" strength="3" radius="0.8" softness="0.7" spread="0.02" whiten="0.5" tint="color" color={Settings.color}/>
    <glow id="off" label="Off" strength="0"/>
  </properties>
</settings>
<div extend="glow off">
  <p extend="neon">a</p>
  <span extend="neon">b</span>
  <p extend="off">c</p>
  <spectrum extend="neon" style="width: 2rem; height: 1rem"/>
</div>)");
    CHECK(c != nullptr);
    if (!c) return;
    const alc::Group *g = c->FindGroup(L"glow");
    CHECK(g && g->preset == alc::Preset::Glow && g->properties && alc::IsReadyMade(L"glow") && alc::ForAnyElement(L"glow"));
    CHECK(Fallback(*c, L"glow.strength") == L"1" && Fallback(*c, L"glow.radius") == L"0.3" && Fallback(*c, L"glow.softness") == L"0.5" &&
          Fallback(*c, L"glow.spread") == L"0" && Fallback(*c, L"glow.whiten") == L"0" && Fallback(*c, L"glow.tint") == L"own");
    // The colour is for the one colour alone.
    const alc::Setting *colour = c->FindSetting(L"glow.color");
    CHECK(colour && colour->parent == L"glow.tint" && colour->whileOption == L"color");
    const skin::Resolved r = Render(c);
    const std::vector<skin::Glow> &panel = r.panels[0].glows;
    CHECK(panel.size() == 1 && panel[0] == skin::Glow{});
    for (const wchar_t *tag : {L"p", L"span", L"spectrum"}) {
        const std::vector<const skin::Box *> named = boxes::All(r, tag);
        CHECK(!named.empty() && named[0]->glows.size() == 1);
        if (named.empty() || named[0]->glows.empty()) continue;
        const skin::Glow &n = named[0]->glows[0];
        CHECK(n.strength == 3.0f && n.radius == 0.8f && n.softness == 0.7f && n.spread == 0.02f && n.whiten == 0.5f && !n.own && n.color == 0xFF3060FFu);
    }
    // At no strength it is nothing at all, on the panel and on an element.
    CHECK(boxes::All(r, L"p")[1]->glows.empty());
    CHECK(Render(c, {{L"glow.strength", L"0"}}).panels[0].glows.empty() && Render(c, {{L"off.strength", L"2"}}).panels[0].glows.size() == 2);

    // Elements that draw something of their own take a glow and no other group; what holds neither words
    // nor anything drawn takes none.
    for (const wchar_t *element : {L"spectrum extend=\"texteffects\"", L"chart values={{1, 2}} extend=\"texteffects\"", L"img src=\"assets/a.png\" extend=\"texteffects\""})
        CHECK(Fails(L"<settings><texteffects/></settings><div><" + std::wstring(element) + L"/></div>", L"is drawn with a <glow/> alone"));
    CHECK(Fails(L"<settings><glow/></settings><div>a<br extend=\"glow\"/></div>", L"names a <glow/> on a <spectrum>"));
    CHECK(SettingsFail(L"<glow strength=\"11\"/>", L"is not a value for strength"));
    CHECK(SettingsFail(L"<glow tint=\"rainbow\"/>", L"is not a value for tint"));
    CHECK(SettingsFail(L"<glow blur=\"0.2\"/>", L"has no attribute blur"));
}

TEST(AlcGroupsAGlowIsLightRoundWhatItIsOn) {
    // A blue square one em (36 pixels) wide in the middle of a black picture, 302 to 338 across.
    const auto c = Compile(LR"(<settings>
  <glow strength="0" radius="1"/>
  <shadow opacity="0" blur="0" x="0.3" color="#FF0000"/>
</settings>
<div anchor="center" size="10" extend="glow shadow" style="width: 1rem; height: 1rem; background: #2040FF"></div>)");
    CHECK(c != nullptr);
    if (!c) return;
    Drawn d;
    auto light = [&](int x) { return (int)d.Px(x, 180)[0]; };  // blue, the square's own
    CHECK(d.Of(c));
    if (d.bgra.empty()) return;
    CHECK(light(320) > 250 && light(342) == 0);
    // It falls off away from the square, reaches some way towards the radius and not past it, and the
    // square itself is as it was.
    CHECK(d.Of(c, {{L"glow.strength", L"1"}}));
    const int near1 = light(342), middle = light(350), far1 = light(362);
    std::printf("  strength 1: %d 4 px out, %d 12 px, %d 24 px, %d 40 px\n", near1, middle, far1, light(378));
    CHECK(near1 > 60 && middle > 15 && near1 > middle + 10 && middle > far1 && light(378) == 0 && light(320) > 250 && d.Px(320, 180)[2] < 40);
    // Stronger it is denser and wider, in the same colour: red an eighth of blue, as the square's.
    CHECK(d.Of(c, {{L"glow.strength", L"6"}}));
    std::printf("  strength 6: %d, %d, %d; red %d\n", light(342), light(350), light(362), d.Px(342, 180)[2]);
    CHECK(light(342) > near1 + 60 && light(342) > 220 && light(350) > middle + 60 && std::abs(d.Px(342, 180)[2] - light(342) / 8) < 6);
    // No step where it fills up or fades out: from one pixel to the next it changes by little.
    int step = 0;
    for (int x = 341; x < 378; ++x) step = std::max(step, std::abs(light(x + 1) - light(x)));
    std::printf("  the biggest step %d\n", step);
    CHECK(step < 20);
    // Softer, the light moves from the square out to the radius.
    CHECK(d.Of(c, {{L"glow.strength", L"2"}, {L"glow.softness", L"0"}}));
    const int nearHard = light(342), farHard = light(358);
    CHECK(d.Of(c, {{L"glow.strength", L"2"}, {L"glow.softness", L"1"}}));
    std::printf("  hard %d and %d, soft %d and %d\n", nearHard, farHard, light(342), light(358));
    CHECK(light(358) > farHard + 10 && nearHard * light(358) > light(342) * farHard);
    // Grown first, it is dense further out.
    CHECK(d.Of(c, {{L"glow.strength", L"1"}, {L"glow.radius", L"0.1"}, {L"glow.spread", L"0.3"}}));
    std::printf("  grown: %d 7 px out, %d 20 px\n", light(345), light(358));
    CHECK(light(345) > 150 && light(358) == 0);
    // Whitened, the square and the light at its edge are white, and further out the light has its colour;
    // a black square stays black. In one colour, all of the light is that one.
    CHECK(d.Of(c, {{L"glow.strength", L"6"}, {L"glow.whiten", L"1"}}));
    std::printf("  whitened: the square %d %d %d, its edge %d %d %d, further out %d %d %d\n", d.Px(320, 180)[2], d.Px(320, 180)[1], light(320),
                d.Px(340, 180)[2], d.Px(340, 180)[1], light(340), d.Px(350, 180)[2], d.Px(350, 180)[1], light(350));
    CHECK(d.Px(320, 180)[2] > 190 && d.Px(320, 180)[1] > 190 && light(320) == 255);
    CHECK(d.Px(340, 180)[2] > 190 && d.Px(340, 180)[1] > 190 && light(340) > 230);
    CHECK(light(350) > 80 && d.Px(350, 180)[2] < light(350) / 2);
    const auto black = Compile(L"<settings><glow strength=\"1\" whiten=\"1\" tint=\"color\" color=\"#FF0000\"/></settings>"
                               L"<div anchor=\"center\" size=\"10\" extend=\"glow\" style=\"width: 1rem; height: 1rem; background: #000000\"></div>");
    CHECK(black && d.Of(black));
    std::printf("  a black square %d %d %d, 4 px out %d\n", d.Px(320, 180)[2], d.Px(320, 180)[1], light(320), d.Px(342, 180)[2]);
    CHECK(d.Px(320, 180)[2] < 3 && d.Px(320, 180)[1] < 3 && d.Px(342, 180)[2] > 15);
    CHECK(d.Of(c, {{L"glow.strength", L"4"}, {L"glow.tint", L"color"}, {L"glow.color", L"#00FF00"}}));
    CHECK(d.Px(342, 180)[1] > 150 && light(342) < 5 && light(320) > 250);
    // As faint as what it is on: half as bright round a square half as opaque.
    const std::wstring round = L"<settings><glow strength=\"3\" radius=\"1\"/></settings><div anchor=\"center\" size=\"10\" extend=\"glow\" style=\"width: 1rem; height: 1rem; "
                               L"background: #2040FF";
    const auto opaque = Compile(round + L"\"></div>"), half = Compile(round + L"; opacity: 0.5\"></div>");
    CHECK(opaque && half && d.Of(opaque));
    const int full = light(344);
    CHECK(d.Of(half) && full > 100 && std::abs(light(344) - full / 2) < 4);
    // Light casts no shadow: the red one is the square's, 11 pixels to its right, and no further.
    CHECK(d.Of(c, {{L"glow.strength", L"6"}, {L"glow.tint", L"color"}, {L"glow.color", L"#00FF00"}, {L"shadow.opacity", L"1"}}));
    CHECK(d.Px(354, 180)[2] < 8 && d.Px(296, 180)[2] < 8 && d.Px(354, 180)[1] > 60);
}

// A bright glow turns what it is on white, but not a picture: with one in it, a panel or an element
// keeps its colours.
TEST(AlcGroupsAGlowLeavesAPictureItsColors) {
    data::Picture blue;
    blue.width = blue.height = 8;
    std::vector<uint8_t> px(8 * 8 * 4);
    for (size_t i = 0; i < px.size(); i += 4) px[i] = 255, px[i + 3] = 255;
    blue.id = data::PictureId(8, 8, px.data(), px.size());
    blue.bgra = std::make_shared<const std::vector<uint8_t>>(std::move(px));
    const std::wstring id(64, L'c');
    auto pictures = std::make_shared<std::map<std::wstring, data::Picture>>();
    (*pictures)[alc::PictureValue(id)] = blue;
    Drawn d;
    for (const wchar_t *held : {L" extend=\"glow\"><img src={Settings.pic} style=\"width: 2rem; height: 2rem\"/>",
                                L"><img extend=\"glow\" src={Settings.pic} style=\"width: 2rem; height: 2rem\"/>",
                                L" extend=\"glow\" style=\"width: 2rem; height: 2rem; background: #0000FF\">"}) {
        const bool picture = std::wcsstr(held, L"<img") != nullptr;
        const auto c = Compile(L"<settings><picture id=\"pic\" label=\"P\"/><glow strength=\"3\" whiten=\"1\"/></settings>"
                               L"<div anchor=\"center\" size=\"10\"" + std::wstring(held) + L"</div>");
        CHECK(c && d.Of(c, {{L"pic", id}}, pictures));
        if (d.bgra.empty()) return;
        std::printf("  %s: %d %d %d\n", picture ? "a picture" : "a colour", d.Px(320, 180)[2], d.Px(320, 180)[1], d.Px(320, 180)[0]);
        CHECK(d.Px(320, 180)[0] > 250 && (picture ? d.Px(320, 180)[1] < 5 : d.Px(320, 180)[1] > 120));
    }
}

TEST(AlcGroupsAGlowOnOneElementIsItsAlone) {
    // Two squares side by side, the left one glowing: a <div>, then an <svg>.
    for (const wchar_t *left : {L"<div extend=\"glow\" style=\"width: 1rem; height: 1rem; background: #FF0000\"></div>",
                                L"<svg extend=\"glow\" viewBox=\"0 0 10 10\" style=\"width: 1rem; height: 1rem\"><rect width=\"10\" height=\"10\" fill=\"#FF0000\"/></svg>"}) {
        const auto c = Compile(L"<settings><glow strength=\"4\" radius=\"0.5\"/></settings>"
                               L"<div anchor=\"center\" size=\"10\" style=\"display: flex; gap: 3rem\">" +
                               std::wstring(left) + L"<div style=\"width: 1rem; height: 1rem; background: #0000FF\"></div></div>");
        CHECK(c != nullptr);
        Drawn d;
        if (!c || !d.Of(c)) {
            CHECK(false);
            continue;
        }
        // 230 to 266 and 374 to 410: light round the first, above it too, none round the second.
        CHECK(d.Px(248, 180)[2] > 250 && d.Px(270, 180)[2] > 100 && d.Px(226, 180)[2] > 100 && d.Px(248, 158)[2] > 100);
        CHECK(d.Px(392, 180)[0] > 250 && d.Px(414, 180)[0] == 0 && d.Px(370, 180)[0] == 0);
    }
    // Words in a <span>, which becomes a box of its own for it.
    const auto words = Compile(L"<settings><glow strength=\"4\" radius=\"0.5\" tint=\"color\" color=\"#00FF00\"/></settings>"
                               L"<div anchor=\"center\" size=\"10\" style=\"color: #FF0000\">onetwo <span extend=\"glow\">two</span></div>");
    Drawn d;
    auto green = [](int r, int g, int) { return g > 60 && r < 40; };
    CHECK(words && d.Of(words) && d.Count(green, 0, 310) == 0 && d.Count(green, 320) > 400);
}

// --- blending -------------------------------------------------------------------------------------

TEST(AlcGroupsAPanelBlendsWithWhatIsUnderIt) {
    const auto c = Compile(L"<settings><blend/><reflection gap=\"0\" opacity=\"1\" length=\"1\"/></settings>"
                           L"<div anchor=\"center\" size=\"10\" extend=\"blend reflection\" class=\"own\" style=\"width: 2rem; height: 1rem; background: #FFFFFF\"></div>");
    CHECK(c != nullptr);
    if (!c) return;
    CHECK(Fallback(*c, L"blend.mode") == L"normal" && Render(c).panels[0].blend == skin::Blend::Normal);
    CHECK(Render(c, {{L"blend.mode", L"soft-light"}}).panels[0].blend == skin::Blend::SoftLight);
    // White over black: shown by a screen, nothing by a multiply, and its reflection goes the same way.
    auto white = [](int r, int g, int b) { return r > 200 && g > 200 && b > 200; };
    auto any = [](int r, int g, int b) { return r + g + b > 30; };
    Drawn d;
    CHECK(d.Of(c, {{L"blend.mode", L"screen"}, {L"reflection.edge", L"bottom"}}) && std::abs(d.Count(white) - 72 * 36) < 900 && d.Count(any) > 72 * 45);
    CHECK(d.Of(c, {{L"blend.mode", L"multiply"}, {L"reflection.edge", L"bottom"}}) && d.Count(any) == 0);
    CHECK(d.Of(c, {{L"reflection.edge", L"bottom"}}) && d.Count(any) > 72 * 45);
    // The component's own rule wins; only a panel blends with the wallpaper.
    const auto own = Compile(L"<settings><blend mode=\"multiply\"/></settings><div extend=\"blend\" class=\"own\">a</div><style>.own { mix-blend-mode: screen; }</style>");
    CHECK(own && Render(own).panels[0].blend == skin::Blend::Screen);
    CHECK(Fails(L"<settings><blend/></settings><div><p extend=\"blend\">a</p></div>", L"is a panel's"));
    CHECK(SettingsFail(L"<blend mode=\"dissolve\"/>", L"is not a value for mode"));
}

// --- Time.format ----------------------------------------------------------------------------------

TEST(AlcTimeFormatFollowsTheClockWhereNothingIsSaid) {
    const auto c = Compile(L"<div><p>{Time.format()}</p><p>{Time.date}</p><p>{Time.format('MM.dd')}</p><p>{Time.format('EEEE', 'zh-Hans')}</p><p>{Time.format(nil, 'ja')}</p>"
                           L"<p>{Time.format('EEE HH:mm', nil, 'Nowhere') or 'no zone'}</p><p>{Time.format('', '') == Time.date}</p></div>");
    CHECK(c != nullptr);
    if (!c) return;
    const std::wstring words = boxes::Words(Render(c));
    std::printf("  %s\n", ToUtf8(words).c_str());
    const size_t bar = words.find(L'|');
    CHECK(bar != std::wstring::npos && words.compare(bar + 1, bar, words, 0, bar) == 0);
    CHECK(words.find(L"|12.07|星期一|") != std::wstring::npos && words.find(L"|12月7日") != std::wstring::npos && words.find(L"|no zone|true") != std::wstring::npos);
    // It is read again with the seconds only where it writes them.
    alc::Reads read;
    alc::Instance(c, {}).Render(At(), &read);
    CHECK(!read.seconds);
    const auto seconds = Compile(L"<div>{Time.format('ss')}</div>");
    CHECK(seconds != nullptr);
    if (seconds) alc::Instance(seconds, {}).Render(At(), &read);
    CHECK(read.seconds);
}

// --- a plate round what stands out beside its element ---------------------------------------------

TEST(AlcGroupsAPlateTakesInWhatStandsOutBesideItsElement) {
    // An element 100 wide in the middle, holding a red box 40 wide that begins at its right edge (or its left).
    const auto card = [](const wchar_t *around, const wchar_t *side) {
        return Compile(std::wstring(L"<settings><backdrop opacity=\"1\" fill=\"color\" color=\"#0000FF\" shape=\"plate\" radius=\"0\" padding-x=\"0\" padding-y=\"0\" ") + around +
                       L"/></settings><div anchor=\"center\" size=\"10\" extend=\"backdrop\"><i class=\"own\"><i class=\"out\" style=\"" + side +
                       L"\"></i></i></div><style>.own { position: relative; display: block; width: 100px; height: 60px; } .out { position: absolute; top: 20px; width: 40px; height: 10px; background: #FF0000; }</style>");
    };
    const auto blue = [](int r, int, int b) { return b > 200 && r < 50; };
    const auto red = [](int r, int, int b) { return r > 200 && b < 50; };
    struct Span {
        int left = 640, right = 0;
    };
    Span plates[3], outs[3];
    const wchar_t *const ways[3][2] = {{L"", L"left: 100%"}, {L"around=\"content\"", L"left: 100%"}, {L"around=\"content\"", L"right: 100%"}};
    for (int n = 0; n < 3; ++n) {
        std::wstring why;
        Drawn d;
        const auto c = card(ways[n][0], ways[n][1]);
        CHECK(c != nullptr && d.Of(c));
        if (d.bgra.empty()) return;
        for (int x = 0; x < 640; ++x) {
            if (d.Count(blue, x, x + 1)) plates[n].left = std::min(plates[n].left, x), plates[n].right = x + 1;
            if (d.Count(red, x, x + 1)) outs[n].left = std::min(outs[n].left, x), outs[n].right = x + 1;
        }
        std::printf("  plate %d to %d, what stands out %d to %d\n", plates[n].left, plates[n].right, outs[n].left, outs[n].right);
    }
    const auto near2 = [](int a, int b) { return std::abs(a - b) <= 1; };
    const int out = outs[0].right - outs[0].left;
    CHECK(out > 20 && near2(outs[0].left, plates[0].right));
    // The plate grows on the side where it stands out, as far as it does, and neither moves.
    CHECK(outs[1].left == outs[0].left && outs[1].right == outs[0].right);
    CHECK(plates[1].left == plates[0].left && near2(plates[1].right, plates[0].right + out));
    CHECK(near2(plates[2].left, plates[0].left - out) && plates[2].right == plates[0].right);
    CHECK(near2(outs[2].left, plates[2].left) && near2(outs[2].right, plates[0].left));
    CHECK(SettingsFail(L"<backdrop around=\"words\"/>", L"around"));
}

TEST(AlcGroupsAPlateCanBeTheElementItself) {
    const auto plate = [](const std::wstring &attributes, const std::wstring &css, const Values &values = {}) -> skin::Box {
        const auto c = Compile(L"<settings><backdrop id=\"card\" opacity=\"1\" around=\"element\" " + attributes +
                               L"/></settings><div anchor=\"center\" size=\"5\" style=\"" + css + L"\" extend=\"card\">A</div>");
        CHECK(c != nullptr);
        if (!c) return {};
        // What the element itself says is not asked for again.
        for (const wchar_t *gone : {L"card.shape", L"card.radius", L"card.padding_x", L"card.padding_y"}) CHECK(!c->FindSetting(gone));
        CHECK(c->FindSetting(L"card.fill") && c->FindSetting(L"card.outline"));
        const skin::Resolved r = Render(c, values);
        CHECK(r.panels.size() == 1 && r.panels[0].root && !r.panels[0].root->children.empty());
        return r.panels.empty() || !r.panels[0].root || r.panels[0].root->children.empty() ? skin::Box{} : r.panels[0].root->children.front();
    };
    const auto corner = [](const skin::Box &b) { return b.style.radius[0][0].rem; };
    const skin::Box round = plate(L"fill=\"acrylic\"", L"border-radius: 0.5em"), square = plate(L"fill=\"acrylic\"", L"");
    CHECK(round.tag == L"::backdrop" && round.fits && square.fits);
    CHECK(corner(round) > 0 && corner(square) == 0);
    // Its edge is as wide as the element's border until another is set, and set to none there is none.
    const std::wstring edged = L"fill=\"acrylic\" outline=\"0.2\"", border = L"border: 0.2em solid transparent";
    const skin::Box thin = plate(edged, L""), bordered = plate(edged, border), wider = plate(edged, border, {{L"card.outline_width", L"0.3"}});
    CHECK(bordered != thin && wider != bordered);
    CHECK(plate(edged, border, {{L"card.outline", L"0"}}) != bordered);
    // A component of its own has a setting by the name of one that is not offered.
    const auto own = Compile(L"<settings><backdrop id=\"card\" around=\"element\"><number id=\"radius\" label=\"R\" default=\"0.2\"/></backdrop></settings>"
                             L"<div style=\"border-radius: {Settings.card.radius}em\" extend=\"card\">A</div>");
    CHECK(own && own->FindSetting(L"card.radius") && !own->FindSetting(L"card.radius")->readyMade);
    for (const wchar_t *field : {L"shape=\"plate\"", L"radius=\"0.2\"", L"padding-x=\"0.2\""})
        CHECK(SettingsFail(std::wstring(L"<backdrop around=\"element\" ") + field + L"/>", L"element"));
}

TEST(AlcGroupsAPlateHasMaterialsOfTheComponentsOwn) {
    const auto c = Compile(LR"(<settings><backdrop opacity="1" shape="plate" fill="cover">
  <option value="cover" label="Cover"><number id="softness" label="Softness" default="2"/></option>
  <option value="acrylic"><toggle id="grain" label="Grain" default="true"/></option>
</backdrop></settings><div anchor="center" size="5" extend="backdrop">A</div>)");
    CHECK(c != nullptr);
    if (!c) return;
    const alc::Setting *fill = c->FindSetting(L"backdrop.fill");
    CHECK(fill && fill->fallback == L"cover" && fill->options.size() == material::All().size() + 1);
    if (!fill || fill->options.empty()) return;
    // After AnimeLogon's, and under its own label; the one that is AnimeLogon's keeps the label it has.
    CHECK(fill->options.back().value == L"cover" && fill->options.back().label == L"Cover");
    for (size_t i = 0; i < material::All().size(); ++i) CHECK(fill->options[i].value == material::All()[i].id && fill->options[i].label == material::All()[i].label);
    const alc::Setting *softness = c->FindSetting(L"backdrop.softness"), *grain = c->FindSetting(L"backdrop.grain");
    CHECK(softness && softness->whileOption == L"cover" && grain && grain->whileOption == L"acrylic");
    CHECK(Render(c).panels.size() == 1 && Render(c, {{L"backdrop.fill", L"liquid"}}).panels.size() == 1);
    CHECK(SettingsFail(L"<backdrop><option value=\"cover\"/></backdrop>", L"label"));
    CHECK(SettingsFail(L"<backdrop><option value=\"clear\" label=\"Mine\"/></backdrop>", L"label"));
    CHECK(SettingsFail(L"<backdrop><option value=\"a\" label=\"A\"/><option value=\"a\" label=\"B\"/></backdrop>", L"a"));
}

TEST(AlcGroupsAGroupBelongsToOneOptionOfAChoice) {
    const std::wstring look = L"<choice id=\"look\" label=\"Look\" default=\"card\"><option value=\"card\" label=\"Card\"/><option value=\"bare\" label=\"Bare\"/></choice>";
    const auto c = Compile(L"<settings>" + look +
                           L"<backdrop id=\"card\" opacity=\"1\" shape=\"plate\" fill=\"acrylic\" toggle={Settings.look == \"card\"}/>"
                           L"<group id=\"edge\" label=\"Edge\" toggle={Settings.look == \"bare\"}><number id=\"width\" label=\"W\" default=\"1\"/></group>"
                           L"</settings><div anchor=\"center\" size=\"5\" extend=\"card\">A</div>");
    CHECK(c != nullptr);
    if (!c) return;
    const alc::Group *card = c->FindGroup(L"card"), *edge = c->FindGroup(L"edge");
    CHECK(card && card->toggle == L"look" && card->option == L"card" && edge && edge->toggle == L"look" && edge->option == L"bare");
    // The plate is there while the option is, and only then.
    const auto plates = [&](const Values &values) {
        const skin::Resolved r = Render(c, values);
        if (r.panels.empty() || !r.panels[0].root) return (ptrdiff_t)-1;
        const auto &children = r.panels[0].root->children;
        return std::count_if(children.begin(), children.end(), [](const skin::Box &b) { return b.tag == L"::backdrop"; });
    };
    CHECK(plates({}) == 1 && plates({{L"look", L"bare"}}) == 0);
    CHECK(SettingsFail(look + L"<backdrop id=\"b\" toggle={Settings.look == \"paper\"}/>", L"paper"));
    CHECK(SettingsFail(look + L"<backdrop id=\"b\" toggle={Settings.look}/>", L"not a <toggle>"));
    CHECK(SettingsFail(L"<toggle id=\"on\" label=\"On\" default=\"true\"/><backdrop id=\"b\" toggle={Settings.on == \"card\"}/>", L"on"));
}

TEST(AlcGroupsAPlateFollowsTheMaterialOfItsTheme) {
    const std::wstring words = L"<div anchor=\"center\" size=\"5\" extend=\"backdrop\">A</div>";
    const auto of = [&](const std::wstring &backdrop) { return Compile(L"<settings>" + backdrop + L"</settings>" + words); };
    const auto has = [](const std::shared_ptr<const alc::Component> &c, const Values &values) {
        const alc::Setting *fill = c ? c->FindSetting(L"backdrop.fill") : nullptr;
        CHECK(fill != nullptr);
        return fill ? alc::EffectiveText(*c, values, *fill) : std::wstring();
    };
    const auto follows = [](const std::shared_ptr<const alc::Component> &c, const Values &values) {
        const alc::Setting *fill = c ? c->FindSetting(L"backdrop.fill") : nullptr;
        return fill && alc::FollowsTheme(*c, values, *fill);
    };
    const std::wstring key = skin::kThemeMaterial;
    const auto plate = of(L"<backdrop opacity=\"1\" shape=\"plate\" fill=\"acrylic\"/>");
    CHECK(has(plate, {}) == L"acrylic" && !follows(plate, {}));
    for (const material::Material &m : material::All()) {
        CHECK(material::ForThemes(m.id) == !m.chosen);
        CHECK(has(plate, {{key, m.id}}) == (m.chosen ? L"acrylic" : m.id) && follows(plate, {{key, m.id}}) == !m.chosen);
    }
    // It is drawn as if the material were its own.
    CHECK(Render(plate, {{key, L"liquid"}}).panels[0].root->children.front() == Render(plate, {{L"backdrop.fill", L"liquid"}}).panels[0].root->children.front());
    // One set for the plate stays; a value that is none does not count as set.
    CHECK(has(plate, {{key, L"liquid"}, {L"backdrop.fill", L"light"}}) == L"light" && !follows(plate, {{key, L"liquid"}, {L"backdrop.fill", L"light"}}));
    CHECK(has(plate, {{key, L"liquid"}, {L"backdrop.fill", L"marble"}}) == L"liquid");
    // A name there is no material of changes nothing.
    CHECK(has(plate, {{key, L"marble"}}) == L"acrylic" && !material::ForThemes(L"marble") && !material::ForThemes(L""));
    // A glow is no surface, whether its author or the person made it one.
    const Values liquid = {{key, L"liquid"}};
    CHECK(has(of(L"<backdrop opacity=\"1\" shape=\"glow\" fill=\"color\"/>"), liquid) == L"color");
    CHECK(has(plate, {{key, L"liquid"}, {L"backdrop.shape", L"glow"}}) == L"acrylic");
    CHECK(has(of(L"<backdrop opacity=\"1\" shape=\"plate\" without=\"shape\"/>"), liquid) == L"liquid");
    CHECK(has(of(L"<backdrop opacity=\"1\" around=\"element\"/>"), liquid) == L"liquid");
    // A setting of the component's own, by the same name, is not one.
    const auto own = Compile(L"<settings><group id=\"backdrop\" label=\"B\"><choice id=\"fill\" label=\"F\" default=\"plain\"><option value=\"plain\" label=\"P\"/>"
                             L"<option value=\"liquid\" label=\"L\"/></choice></group></settings><div>A</div>");
    CHECK(has(own, liquid) == L"plain" && !follows(own, liquid));
    // One that follows the plate's takes the theme's material only where it is a choice of its own.
    const auto edge = of(L"<backdrop opacity=\"1\" shape=\"plate\" fill=\"acrylic\"/><choice id=\"edge\" label=\"E\" default={Settings.backdrop.fill}>"
                         L"<option value=\"acrylic\" label=\"A\"/><option value=\"light\" label=\"L\"/></choice>");
    const alc::Setting *edges = edge ? edge->FindSetting(L"edge") : nullptr;
    CHECK(edges != nullptr);
    if (edges) {
        CHECK(alc::EffectiveText(*edge, {{key, L"light"}}, *edges) == L"light");
        CHECK(alc::IsValue(*edges, alc::EffectiveText(*edge, liquid, *edges)));
    }
    // A shape written to follow a plate's fill, its own or another's, takes no material and ends: asking what the
    // shape is does not ask for the theme's material again.
    for (const wchar_t *shaped : {L"<backdrop opacity=\"1\" shape={Settings.backdrop.fill} fill=\"acrylic\"/>",
                                  L"<backdrop opacity=\"1\" without=\"shape\" shape={Settings.backdrop.fill} fill=\"acrylic\"/>",
                                  L"<backdrop opacity=\"1\" shape={Settings.other.fill} fill=\"acrylic\"/>"
                                  L"<backdrop id=\"other\" opacity=\"1\" shape={Settings.backdrop.fill} fill=\"acrylic\"/>"}) {
        const auto looped = of(shaped);
        CHECK(looped != nullptr);
        if (!looped) continue;
        CHECK(has(looped, liquid) == L"acrylic" && !follows(looped, liquid));
        CHECK(has(looped, {{key, L"liquid"}, {L"backdrop.shape", L"plate"}}) == L"liquid" || !looped->FindSetting(L"backdrop.shape"));
        CHECK(!Render(looped, liquid).panels.empty());
    }
    // The component takes the theme's material among its values, and a material only.
    skin::Skin skin;
    skin.format2 = plate;
    CHECK(skin::Accepts(skin, key, L"liquid") && !skin::Accepts(skin, key, L"picture") && !skin::Accepts(skin, key, L"marble"));
}

// --- <datetime/> --------------------------------------------------------------------------------

TEST(AlcDateTimeGivesTheComponentAFormatAndALanguageOfItsOwn) {
    const std::wstring words = L"<strings lang=\"ja\"><string key=\"hello\">\u3053\u3093</string></strings>";
    const auto c = std::make_shared<alc::Component>();
    std::wstring why;
    const bool parsed = alc::Parse(ToUtf8(L"<meta format=\"2\" lang=\"en\" name=\"Dates\"/><settings><datetime/></settings>" + words +
                                          L"<div><p>{Time.date}</p><p>{Time.text}</p><p>{Time.ampm}</p><p>{Time.dayname}</p><p>{t('hello')}</p><p>{Time.format()}</p><p>{Time.format('EEE')}</p></div>"),
                                   c.get(), &why);
    if (!parsed) std::printf("  %s\n", ToUtf8(why).c_str());
    CHECK(parsed && c->groups.size() == 1 && c->groups[0].preset == alc::Preset::DateTime && c->settings.size() == 3);
    if (!parsed) return;
    auto said = [&](const Values &v) { return boxes::Words(Render(c, v)); };
    const auto plain = Compile(L"<div><p>{Time.date}</p><p>{Time.text}</p><p>{Time.ampm}</p><p>{Time.dayname}</p><p>hello</p><p>{Time.format()}</p><p>{Time.format('EEE')}</p></div>");
    CHECK(plain != nullptr && said({}) == boxes::Words(Render(plain)) && Render(c).language.empty());
    // The date in a ready-made format and in one of the person's own; with nothing in it, as the clock settings say.
    CHECK(said({{L"datetime.format", L"MM.dd"}}).find(L"12.07|") == 0);
    CHECK(said({{L"datetime.format", L"custom"}, {L"datetime.pattern", L"d MMM 'at home'"}}).find(L"7 Dec at home|") == 0);
    CHECK(said({{L"datetime.format", L"custom"}, {L"datetime.pattern", L""}}) == said({}));
    CHECK(said({{L"datetime.pattern", L"yyyy"}}) == said({}));
    // Another language: the date, the names, the marker, the component's words; the hours as they were.
    const Values ja = {{L"datetime.language", L"ja"}, {L"datetime.format", L"EEEE"}};
    std::printf("  %s\n  %s\n", ToUtf8(said({})).c_str(), ToUtf8(said(ja)).c_str());
    CHECK(said(ja) == L"月曜日|9:05|午後|月曜日|\u3053\u3093|月曜日|月" && Render(c, ja).language == L"ja-JP");
    // Read each second only where the format writes them.
    alc::Reads read;
    alc::Instance(c, ja).Render(At(), &read);
    CHECK(!read.seconds);
    alc::Instance(c, {{L"datetime.format", L"custom"}, {L"datetime.pattern", L"HH:mm:ss"}}).Render(At(), &read);
    CHECK(read.seconds);
    // The author's defaults, and the fields left out; once, and for no element.
    const auto fixed = Compile(L"<settings><datetime format=\"M/d\" without=\"format pattern\" language=\"zh-Hant\"/></settings><div>{Time.date} {Time.dayname}</div>");
    CHECK(fixed != nullptr && fixed->settings.size() == 1 && boxes::Words(Render(fixed)) == L"12/7 星期一");
    CHECK(SettingsFail(L"<datetime/><datetime id=\"b\"/>", L"written once"));
    CHECK(SettingsFail(L"<datetime without=\"zone\"/>", L"no field zone") && SettingsFail(L"<datetime language=\"fr\"/>", L"not a value"));
    CHECK(Fails(L"<settings><datetime/></settings><div extend=\"datetime\">a</div>", L"no element names it"));
}

// --- what this version does not know ------------------------------------------------------------

TEST(AlcSaysWhetherWhatItRefusesIsUnknownOrWrong) {
    auto unknown = [](const std::wstring &text, bool is) {
        alc::Component c;
        std::wstring why;
        alc::ParseFailure failure;
        if (alc::Parse(ToUtf8(text), &c, &why, {}, nullptr, &failure)) return std::printf("  accepted: %s\n", ToUtf8(text).c_str()), false;
        if (failure.unknown == is) return true;
        return std::printf("  %s: %s\n", is ? "not unknown" : "unknown", ToUtf8(why).c_str()), false;
    };
    for (const wchar_t *text : {L"<settings><sparkle/></settings><div>a</div>", L"<settings><blend depth=\"2\"/></settings><div>a</div>", L"<settings><choice id=\"a\" label=\"A\" default=\"b\" icons=\"1\"/></settings><div>a</div>",
                                L"<div><marquee>a</marquee></div>", L"<div sparkle=\"1\">a</div>", L"<div style=\"text-sparkle: 1\">a</div>", L"<div style:text-sparkle={1}>a</div>", L"<div use:drag={1}>a</div>",
                                L"<style>div { text-sparkle: 1 }</style><div>a</div>", L"<div>{Time.sparkle(1)}</div>", L"<div>{Weather.now}</div>", L"<div>{#sparkle a}b{/sparkle}</div>",
                                L"<permissions><camera description=\"x\"/></permissions><div>a</div>", L"<feed><sparkle id=\"a\"/></feed><div>a</div>"})
        CHECK(unknown(kMeta + text, true));
    CHECK(unknown(L"<meta format=\"3\" name=\"a\"/><div>a</div>", true));
    for (const wchar_t *text : {L"<div>a", L"<div>{weather}</div>", L"<div>{upper()}</div>", L"<div style=\"color: 1\">a</div>", L"<div style=\"float: left\">a</div>", L"<p size=\"1\">a</p>", L"<div><p size=\"1\">a</p></div>",
                                L"<settings><number id=\"a\" label=\"A\" default=\"9\" min=\"0\" max=\"1\"/></settings><div>a</div>", L"<settings><blend mode=\"sparkle\"/></settings><div>a</div>", L"<div>{Settings.nothing}</div>"})
        CHECK(unknown(kMeta + text, false));
    CHECK(unknown(L"<meta name=\"a\"/><div>a</div>", false));
}

// --- the words' gradient --------------------------------------------------------------------------

TEST(AlcGroupsTheWordsTakeAGradient) {
    const auto c = Compile(LR"(<settings>
  <textstyle id="title" label="Title" color="#FFFFFF"/>
  <texteffects/>
</settings>
<div extend="texteffects" style="color: #FFFFFF">
  <p extend="title">a <b>b</b> <i class="own">c</i></p>
  <div><span>d</span></div>
  <div class="row"><div style="border: 1px solid">e</div></div>
  <p class="own">f <b class="alarm">g</b></p>
  <p style="color: transparent; -webkit-text-stroke: 1px #FFFFFF">h</p>
  <p extend="title" class="own">i</p>
</div>
<style>.own { color: #00FF00; } .alarm { color: #FF0000; }</style>)");
    CHECK(c != nullptr);
    if (!c) return;
    CHECK(c->FindSetting(L"texteffects.gradient") && c->FindSetting(L"texteffects.gradient_colors")->parent == L"texteffects.gradient");
    skin::Resolved r = Render(c);
    for (const skin::Box *b : boxes::All(r)) CHECK(!b->letters && !b->style.inked);

    // Each text has its own: the element with the text style, else the one that holds the words. An element
    // given a colour of its own keeps it, and what is drawn in the words' colour besides them does too.
    r = Render(c, {{L"texteffects.gradient", L"on"}});
    const skin::Box *p = boxes::First(r, L"p"), *b = boxes::First(r, L"b"), *i = boxes::First(r, L"i"), *span = boxes::First(r, L"span");
    const std::vector<const skin::Box *> divs = boxes::All(r, L"div");
    CHECK(p && b && i && span && divs.size() == 4);
    if (!p || !b || !i || !span || divs.size() != 4) return;
    CHECK(p->letters && p->style.inked && p->letters->stops.size() == 3 && Near(p->letters->angle, 90.0f));
    CHECK(!b->letters && b->style.inked && !i->style.inked);
    CHECK(divs[1]->letters && divs[1]->style.inked && !span->letters && span->style.inked);
    CHECK(!divs[0]->letters && !divs[0]->style.inked && !divs[2]->letters && divs[3]->letters && Near(divs[3]->style.color.r, 1.0f));
    // Without a text style, the colour CSS gives the text is the one the gradient takes the place of, but for
    // a part of it given another; with one, it is the component's own. Hollow letters stay hollow.
    const std::vector<const skin::Box *> ps = boxes::All(r, L"p"), bs = boxes::All(r, L"b");
    CHECK(ps.size() == 4 && bs.size() == 2 && ps[1]->style.inked && ps[1]->letters && !bs[1]->style.inked && !ps[2]->style.inked && !ps[3]->style.inked);
    // One for all of them is the panel's.
    r = Render(c, {{L"texteffects.gradient", L"on"}, {L"texteffects.gradient_span", L"panel"}, {L"texteffects.gradient_colors", L"#FF0000 0%"}});
    size_t filled = 0;
    for (const skin::Box *x : boxes::All(r)) filled += x->letters != nullptr;
    CHECK(filled == 1 && r.panels[0].root->letters && boxes::First(r, L"p")->style.inked && !r.panels[0].root->style.inked);
}

TEST(AlcGroupsAGradientFillsEveryLetter) {
    // From red on the left to blue on the right, over the text's own box: in a block, in an inline element, in
    // words placed over others, below the line too, and words faded keep their fading.
    const std::wstring settings = L"<settings><textstyle id=\"t\" label=\"T\"/>"
                                  L"<texteffects gradient=\"true\" gradient-colors=\"#FF0000 0%, #FF0000 50%, #0000FF 50%, #0000FF 100%\"/></settings>";
    const wchar_t *const kTexts[] = {
        L"<p extend=\"t\">gggggggg</p>",
        L"<p><span extend=\"t\">gggggggg</span></p>",
        L"<div extend=\"t\" style=\"position: relative; width: 5rem; height: 1rem\"><div style=\"position: absolute; left: 0; top: 0\">gggggggg</div></div>",
        L"<p extend=\"t\" style=\"text-box: trim-both cap alphabetic\">gggggggg</p>",
    };
    for (const wchar_t *text : kTexts) {
        const auto c = Compile(settings + L"<div anchor=\"center\" size=\"20\" extend=\"texteffects\">" + text + L"</div>");
        CHECK(c != nullptr);
        Drawn d;
        if (!c || !d.Of(c)) {
            CHECK(false);
            continue;
        }
        const int red = d.Count([](int r, int g, int b) { return r > 200 && g < 10 && b < 60; }), blue = d.Count([](int r, int g, int b) { return b > 200 && g < 10 && r < 60; }),
                  other = d.Count([](int, int g, int) { return g > 10; });
        if (!(red > 1500 && blue > 1500 && other == 0)) std::printf("  %s: %d red, %d blue, %d other\n", ToUtf8(text).c_str(), red, blue, other);
        CHECK(red > 1500 && blue > 1500 && other == 0);
    }
    const auto faded = Compile(settings + L"<div anchor=\"center\" size=\"20\" extend=\"texteffects\"><p><span extend=\"t\" style=\"opacity: 0.5\">gggggggg</span></p></div>");
    Drawn d;
    CHECK(faded && d.Of(faded));
    if (!faded || d.bgra.empty()) return;
    CHECK(d.Count([](int r, int, int) { return r > 140; }) == 0 && d.Count([](int r, int g, int) { return r > 110 && g < 10; }) > 1000);
}
