#include "check.h"
#include "format1_builtins.h"

#include <cmath>
#include <cstdio>
#include <map>
#include <string>

#include "animelogon/skin.h"
#include "animelogon/text.h"
#include "animelogon/xml.h"

using namespace animelogon;

namespace {

bool ParsesXml(const char *text, std::wstring *error = nullptr) {
    xml::Element root;
    std::wstring e;
    const bool ok = xml::Parse(text, &root, &e);
    if (error) *error = e;
    return ok;
}

std::string Wrap(const std::string &panel, const std::string &settings = {}) {
    return "<component format=\"1\" name=\"t\">" + settings + panel + "</component>";
}

bool ParsesSkin(const std::string &text, std::wstring *error = nullptr) {
    skin::Skin s;
    return skin::Parse(text, &s, error);
}

}  // namespace

TEST(XmlElementsAndAttributes) {
    xml::Element root;
    std::wstring error;
    CHECK(xml::Parse("\xEF\xBB\xBF<?xml version=\"1.0\"?>\n<!-- c --><a x='1' y=\"&lt;&#x41;&#66;\">\n <b/><c></c>\n</a>\n",
                     &root, &error));
    CHECK(root.name == L"a" && root.children.size() == 2 && root.children[1].name == L"c");
    CHECK(root.Find(L"x") && *root.Find(L"x") == L"1");
    CHECK(root.Find(L"y") && *root.Find(L"y") == L"<AB");
    CHECK(root.line == 2 && root.children[0].line == 3);
}

// Whatever a character reference may write is read back from what Write makes of it; the rest is refused at once.
TEST(XmlWhatAReferenceWritesIsReadBack) {
    for (const char *text : {"<a x=\"&#127;\"/>", "<a x=\"&#x7F;\"/>", "<a x=\"&#65534;\"/>", "<a x=\"&#xFFFF;\"/>", "<a x=\"&#1;\"/>"})
        CHECK(!ParsesXml(text));
    int lost = 0, taken = 0;
    for (unsigned long code = 0; code <= 0x10FFFF; code = code == 0x10400 ? 0x10FF00 : code + 1) {
        const std::string text = "<a x=\".&#" + std::to_string(code) + ";.\"/>";
        xml::Element root, again;
        if (!xml::Parse(text, &root, nullptr)) continue;
        ++taken;
        if (!xml::Parse(xml::Write(root), &again, nullptr) || !again.Find(L"x") || *again.Find(L"x") != *root.Find(L"x")) ++lost;
    }
    CHECK(taken > 60000 && lost == 0);
}

TEST(XmlRefusesWhatSkinsDoNotUse) {
    std::wstring error;
    CHECK(!ParsesXml("<!DOCTYPE a [<!ENTITY e \"x\">]><a/>"));
    CHECK(!ParsesXml("<a><![CDATA[x]]></a>"));
    CHECK(!ParsesXml("<a>text</a>"));
    CHECK(!ParsesXml("<a x=\"&e;\"/>"));
    CHECK(!ParsesXml("<a x=\"&#0;\"/>"));
    CHECK(!ParsesXml("<a x=\"&#xD800;\"/>"));
    CHECK(!ParsesXml("<a x=\"1\" x=\"2\"/>"));
    CHECK(!ParsesXml("<a x=\"<\"/>"));
    CHECK(!ParsesXml("<a><b></a></b>"));
    CHECK(!ParsesXml("<a/><b/>"));
    CHECK(!ParsesXml("<a><?pi x?></a>"));
    CHECK(!ParsesXml("<a x=1/>"));
    CHECK(!ParsesXml("<a\x01/>"));
    CHECK(!ParsesXml("<a x=\"\xC3\"/>"));  // not UTF-8
    CHECK(!ParsesXml("<a><b><c><d><e/></d></c></b></a>", &error));
    CHECK(error.find(L"line 1") != std::wstring::npos);
    std::string many = "<a>";
    for (int i = 0; i < 300; ++i) many += "<b/>";
    CHECK(!ParsesXml((many + "</a>").c_str()));
    CHECK(!ParsesXml(("<a x=\"" + std::string(600, 'x') + "\"/>").c_str()));
}

TEST(XmlWritesWhatItReads) {
    xml::Element root, again;
    CHECK(xml::Parse("<a q='&quot;&amp;&gt;'><b x=\"\xE6\x97\xB6\"/></a>", &root, nullptr));
    CHECK(xml::Parse(xml::Write(root), &again, nullptr));
    CHECK(again.Find(L"q") && *again.Find(L"q") == L"\"&>");
    CHECK(again.children.size() == 1 && *again.children[0].Find(L"x") == L"\x65F6");
}

TEST(SkinDefaultParses) {
    skin::Skin s;
    std::wstring error;
    CHECK(skin::Parse(ToUtf8(kFormat1Clock), &s, &error));
    CHECK(error.empty());
    CHECK(s.name == L"\x65F6\x949F");  // 时钟
    CHECK(s.Find(L"size") && s.Find(L"size")->fallback == L"10");
    // What the clock says is the clock's, not the skin's.
    CHECK(!s.Find(L"date") && !s.Find(L"hours") && !s.Find(L"language") && !s.Find(L"ampm"));
    skin::Skin again;
    CHECK(skin::Parse(skin::Normalize(s), &again, nullptr) && again.settings.size() == s.settings.size());
}

TEST(SkinResolvesSettings) {
    const skin::Skin &s = Format1Clock();
    skin::Resolved r = skin::Resolve(s, {});
    CHECK(r.panels.size() == 1);
    const skin::Panel &p = r.panels[0];
    CHECK(p.anchor == 1 && p.size == 10.0f && p.backdrop > 0.2f);
    CHECK(p.lines.size() == 2 && p.lines[0].texts.size() == 2);
    CHECK(p.lines[0].texts[0].value == L"{time}" && p.lines[0].texts[0].weight == 600);
    CHECK(p.lines[0].texts[1].value == L"{ampm}" && p.lines[0].texts[1].hang);
    CHECK(p.lines[1].texts[0].value == L"{date}");
    // No shadow by default; one is there, at nothing, to be turned up.
    CHECK(p.shadows.size() == 1 && p.shadows[0].opacity == 0.0f);

    r = skin::Resolve(s, {{L"position", L"bottom-left"}, {L"size", L"15"}, {L"color", L"#FFD27A"},
                          {L"shade", L"off"}});
    const skin::Panel &q = r.panels[0];
    CHECK(q.anchor == 6 && q.size == 15.0f && q.backdrop == 0.0f);
    CHECK(q.lines[0].texts[0].color == 0xFFFFD27A);

    // Values that do not fit fall back to the defaults.
    r = skin::Resolve(s, {{L"size", L"99"}, {L"color", L"red"}, {L"font", L"a\\b"}});
    CHECK(r.panels[0].size == 10.0f && r.panels[0].lines[0].texts[0].weight == 600);
    CHECK(r.panels[0].lines[0].texts[0].color == 0xFFFFFFFF && r.panels[0].lines[0].texts[0].font.empty());
}

TEST(SkinTakesAdjustments) {
    const skin::Skin &s = Format1Clock();
    // By hand, element by element; over the skin's own values and its settings'.
    skin::Resolved r = skin::Resolve(s, {{L"size", L"15"},
                                         {L"p1.size", L"12"},
                                         {L"p1.offset-x", L"-3.5"},
                                         {L"p1.l1.t1.weight", L"350"},
                                         {L"p1.l1.t1.tracking", L"0.05"},
                                         {L"p1.l2.t1.color", L"#FF000080"},
                                         {L"p1.l2.gap", L"0.4"},
                                         {L"p1.s1.opacity", L"0.5"},
                                         {L"p1.b.opacity", L"0"}});
    const skin::Panel &p = r.panels[0];
    CHECK(p.size == 12.0f && p.offsetX == -3.5f && p.backdrop == 0.0f);
    CHECK(p.lines[0].texts[0].weight == 350 && p.lines[0].texts[0].tracking == 0.05f);
    CHECK(p.lines[1].texts[0].color == 0x80FF0000 && p.lines[1].gap == 0.4f);
    CHECK(p.shadows[0].opacity == 0.5f);
    // Out of range, of the wrong kind, or not adjustable: ignored.
    r = skin::Resolve(s, {{L"p1.size", L"99"}, {L"p1.l1.t1.weight", L"heavy"}, {L"p1.l1.t1.value", L"x"},
                          {L"p1.l1.t2.hang", L"maybe"}});
    CHECK(r.panels[0].size == 10.0f && r.panels[0].lines[0].texts[0].weight == 600);
    CHECK(r.panels[0].lines[0].texts[0].value == L"{time}" && r.panels[0].lines[0].texts[1].hang);
    // Whether the AM/PM marker hangs beside the numbers or counts in the alignment.
    CHECK(!skin::Resolve(s, {{L"p1.l1.t2.hang", L"false"}}).panels[0].lines[0].texts[1].hang);
    CHECK(!skin::Resolve(s, {}).panels[0].lines[0].texts[0].hang);

    CHECK(skin::IsAdjustmentKey(L"p1.l2.t1.weight") && skin::IsAdjustmentKey(L"p1.b.opacity"));
    CHECK(skin::IsAdjustmentKey(L"p2.s1.blur") && skin::IsAdjustmentKey(L"p1.offset-x"));
    CHECK(!skin::IsAdjustmentKey(L"p1.l1.t1.value") && !skin::IsAdjustmentKey(L"p1.l1.t1.label"));
    CHECK(!skin::IsAdjustmentKey(L"p0.size") && !skin::IsAdjustmentKey(L"p1.t1.size"));
    CHECK(!skin::IsAdjustmentKey(L"size") && !skin::IsAdjustmentKey(L"p1.l1.weight"));
    CHECK(skin::IsAdjustmentValue(L"p1.l1.t1.weight", L"350") && !skin::IsAdjustmentValue(L"p1.size", L"80"));
}

TEST(SkinOffersItsParts) {
    const skin::Skin &s = Format1Clock();
    const std::vector<skin::Part> parts = skin::Parts(s);
    // The panel, time, AM/PM, date, shadow and backdrop.
    CHECK(parts.size() == 6);
    CHECK(parts[0].key == L"p1" && parts[1].key == L"p1.l1.t1" && parts[1].label == L"\x65F6\x95F4");  // 时间
    CHECK(parts[3].key == L"p1.l2.t1" && parts[4].key == L"p1.s1" && parts[5].key == L"p1.b");
    auto find = [](const skin::Part &part, const std::wstring &key) -> const skin::Adjustment * {
        for (const skin::Adjustment &a : part.adjustments)
            if (a.key == key) return &a;
        return nullptr;
    };
    // The date's line carries its distance from the line above; a first text has no space before it.
    CHECK(find(parts[3], L"p1.l2.gap") && !find(parts[1], L"p1.l1.gap") && !find(parts[1], L"p1.l1.t1.space"));
    CHECK(find(parts[2], L"p1.l1.t2.space"));
    // Only a text the component lets hang offers whether it hangs: AM/PM does, the time does not.
    const skin::Adjustment *hang = find(parts[2], L"p1.l1.t2.hang");
    CHECK(hang && !find(parts[1], L"p1.l1.t1.hang") && !find(parts[3], L"p1.l2.t1.hang"));
    CHECK(hang && skin::Effective(s, {}, *hang) == L"true" && skin::Effective(s, {{L"p1.l1.t2.hang", L"false"}}, *hang) == L"false");
    const skin::Adjustment *weight = find(parts[1], L"p1.l1.t1.weight");
    CHECK(weight && skin::Effective(s, {}, *weight) == L"600");
    CHECK(skin::Effective(s, {{L"p1.l1.t1.weight", L"350"}}, *weight) == L"350");
    const skin::Adjustment *anchor = find(parts[0], L"p1.anchor");
    CHECK(anchor && skin::Effective(s, {{L"position", L"left"}}, *anchor) == L"left");
    const skin::Adjustment *offset = find(parts[0], L"p1.offset-x");
    CHECK(offset && skin::Effective(s, {}, *offset) == L"0");
    // Changing a setting brings back whatever takes its value from it.
    const std::vector<std::wstring> sized = skin::AdjustmentsOf(s, L"size");
    CHECK(sized.size() == 1 && sized[0] == L"p1.size");
    CHECK(skin::AdjustmentsOf(s, L"color").size() == 3);
}

// What a component can say beyond the first version: that a text, a bar or a line is left out,
// a text's baseline shift, widest width and figures, the shape of what is behind a panel and the
// panel's opacity. Each is adjustable, and a switch can show or hide a part.
TEST(SkinShowsHidesShiftsTrimsAndPlates) {
    const std::string settings =
        "<settings><toggle id=\"extra\" label=\"Extra\" default=\"off\" on=\"true\" off=\"false\"/></settings>";
    const std::string panel =
        "<panel opacity=\"0.8\"><line><text value=\"{time}\" figures=\"tabular\" max=\"6\"/>"
        "<text value=\"x\" show=\"$extra\" rise=\"0.2\" space=\"0.3\"/>"
        "<bar value=\"{media.progress}\" show=\"false\"/></line>"
        "<line show=\"$extra\"><text value=\"y\"/></line>"
        "<backdrop opacity=\"0.4\" shape=\"plate\" radius=\"0.5\" padding-x=\"1\" padding-y=\"0.25\"/></panel>";
    skin::Skin s;
    std::wstring error;
    CHECK(skin::Parse(Wrap(panel, settings), &s, &error));
    if (!error.empty()) std::printf("  %ls\n", error.c_str());
    skin::Resolved r = skin::Resolve(s, {});
    CHECK(r.panels.size() == 1 && r.panels[0].lines.size() == 2);
    if (r.panels.size() != 1 || r.panels[0].lines.size() != 2) return;
    const skin::Panel &p = r.panels[0];
    const auto &t = p.lines[0].texts;
    CHECK(p.opacity == 0.8f && p.backdrop == 0.4f && p.backdropShape == skin::Shape::Plate && p.backdropRadius == 0.5f);
    CHECK(p.backdropPaddingX == 1.0f && p.backdropPaddingY == 0.25f);
    CHECK(t[0].tabular && t[0].max == 6.0f && t[0].shown && t[0].rise == 0.0f);
    CHECK(!t[1].shown && t[1].rise == 0.2f && !t[2].shown && !p.lines[1].shown);
    // The switch shows them; adjustments win over the component's own values.
    r = skin::Resolve(s, {{L"extra", L"on"}, {L"p1.l1.t1.figures", L"proportional"}, {L"p1.l1.r1.show", L"true"},
                          {L"p1.opacity", L"0.5"}, {L"p1.b.shape", L"glow"}, {L"p1.l1.t1.max", L"0"}});
    const skin::Panel &q = r.panels[0];
    CHECK(q.lines[0].texts[1].shown && q.lines[1].shown && q.lines[0].texts[2].shown && !q.lines[0].texts[0].tabular);
    CHECK(q.opacity == 0.5f && q.backdropShape == skin::Shape::Glow && q.lines[0].texts[0].max == 0.0f);
    // A first version's component is drawn as it was: everything shown, a glow, fully opaque.
    const skin::Resolved first = skin::Resolve(Format1Clock(), {});
    const skin::Panel &d = first.panels[0];
    CHECK(d.opacity == 1.0f && d.backdropShape == skin::Shape::Glow && d.lines[0].texts[0].shown && d.lines[1].shown);
    CHECK(!d.lines[0].texts[0].tabular && d.lines[0].texts[0].max == 0.0f && d.lines[0].texts[0].rise == 0.0f);

    // What the settings app offers: showing a text or bar, but not one a switch already shows; a
    // text's shift, width and figures; a plate's corners and padding; the panel's opacity.
    auto offered = [&](const std::wstring &key) {
        for (const skin::Part &part : skin::Parts(s))
            for (const skin::Adjustment &a : part.adjustments)
                if (a.key == key) return true;
        return false;
    };
    CHECK(offered(L"p1.l1.t1.show") && offered(L"p1.l1.r1.show") && offered(L"p1.l1.t1.rise") && offered(L"p1.l1.t1.max"));
    CHECK(offered(L"p1.l1.t1.figures") && offered(L"p1.b.shape") && offered(L"p1.b.radius") && offered(L"p1.b.padding-x"));
    CHECK(offered(L"p1.opacity") && !offered(L"p1.l2.show"));
    CHECK(skin::AdjustmentsOf(s, L"extra") == std::vector<std::wstring>{L"p1.l1.t2.show"});
    for (const skin::Part &part : skin::Parts(s))
        for (const skin::Adjustment &a : part.adjustments)
            if (a.key == L"p1.l1.t1.show") CHECK(a.control == skin::Control::Toggle && skin::Effective(s, {}, a) == L"true");
    CHECK(skin::Accepts(s, L"p1.l1.t1.show", L"false") && !skin::Accepts(s, L"p1.l1.t1.show", L"off"));
    CHECK(skin::Accepts(s, L"p1.l1.t1.figures", L"tabular") && !skin::Accepts(s, L"p1.l1.t1.figures", L"oldstyle"));
    CHECK(skin::Accepts(s, L"p1.b.shape", L"plate") && !skin::Accepts(s, L"p1.b.shape", L"circle"));
    CHECK(!skin::Accepts(s, L"p1.l1.t1.rise", L"2") && !skin::Accepts(s, L"p1.opacity", L"1.5"));
    CHECK(skin::IsAdjustmentKey(L"p1.l2.show") && skin::IsAdjustmentKey(L"p1.b.padding-y"));
    // Values that are not theirs are refused when the component is read.
    for (const std::string &bad : {std::string("<panel><line><text value=\"x\" show=\"no\"/></line></panel>"),
                                   std::string("<panel><line><text value=\"x\" figures=\"wide\"/></line></panel>"),
                                   std::string("<panel><line><text value=\"x\" max=\"-1\"/></line></panel>"),
                                   std::string("<panel opacity=\"2\"><line><text value=\"x\"/></line></panel>"),
                                   std::string("<panel><line><text value=\"x\"/></line><backdrop shape=\"oval\"/></panel>")})
        CHECK(!ParsesSkin(Wrap(bad)));
}

TEST(SkinRefusesBadStructure) {
    const std::string line = "<line><text value=\"{time}\"/></line>";
    CHECK(ParsesSkin(Wrap("<panel>" + line + "</panel>")));
    CHECK(!ParsesSkin("<component format=\"2\" name=\"t\"><panel>" + line + "</panel></component>"));
    CHECK(!ParsesSkin("<component format=\"1\"><panel>" + line + "</panel></component>"));
    CHECK(!ParsesSkin(Wrap("")));
    CHECK(!ParsesSkin(Wrap("<panel></panel>")));
    CHECK(!ParsesSkin(Wrap("<panel script=\"x\">" + line + "</panel>")));
    CHECK(!ParsesSkin(Wrap("<panel><line><text value=\"{password}\"/></line></panel>")));
    CHECK(!ParsesSkin(Wrap("<panel><line><text value=\"{time\"/></line></panel>")));
    CHECK(!ParsesSkin(Wrap("<panel><line><text value=\"}\"/></line></panel>")));
    CHECK(!ParsesSkin(Wrap("<panel size=\"80\">" + line + "</panel>")));
    CHECK(!ParsesSkin(Wrap("<panel><line><text value=\"x\" color=\"blue\"/></line></panel>")));
    CHECK(!ParsesSkin(Wrap("<panel><line><image/></line></panel>")));
    CHECK(!ParsesSkin(Wrap("<panel anchor=\"$where\">" + line + "</panel>")));
}

TEST(SkinChecksSettingsAgainstTheirUse) {
    const std::string line = "<line><text value=\"{time}\"/></line>";
    const std::string size = "<settings><number id=\"s\" label=\"S\" default=\"10\" min=\"5\" max=\"20\"/></settings>";
    CHECK(ParsesSkin(Wrap("<panel size=\"$s\">" + line + "</panel>", size)));
    // A number whose range exceeds what the attribute takes.
    const std::string wide = "<settings><number id=\"s\" label=\"S\" default=\"10\" min=\"5\" max=\"90\"/></settings>";
    CHECK(!ParsesSkin(Wrap("<panel size=\"$s\">" + line + "</panel>", wide)));
    // A colour setting cannot feed a size; a choice whose options do not all fit cannot either.
    const std::string color = "<settings><color id=\"c\" label=\"C\" default=\"#FFFFFF\"/></settings>";
    CHECK(!ParsesSkin(Wrap("<panel size=\"$c\">" + line + "</panel>", color)));
    const std::string choice =
        "<settings><choice id=\"a\" label=\"A\" default=\"top\"><option value=\"top\" label=\"T\"/>"
        "<option value=\"middle\" label=\"M\"/></choice></settings>";
    CHECK(!ParsesSkin(Wrap("<panel anchor=\"$a\">" + line + "</panel>", choice)));
    // Defaults must be values the setting can take; ids must be unique.
    CHECK(!ParsesSkin(Wrap("<panel>" + line + "</panel>",
                           "<settings><number id=\"s\" label=\"S\" default=\"30\" min=\"5\" max=\"20\"/></settings>")));
    CHECK(!ParsesSkin(Wrap("<panel>" + line + "</panel>",
                           "<settings><color id=\"c\" label=\"C\" default=\"#FFF\"/>"
                           "<color id=\"c\" label=\"D\" default=\"#FFFFFF\"/></settings>")));
    CHECK(!ParsesSkin(Wrap("<panel>" + line + "</panel>",
                           "<settings><toggle id=\"t\" label=\"T\" default=\"yes\" on=\"1\" off=\"0\"/></settings>")));
}

TEST(SkinSettingValues) {
    skin::Setting font;
    font.kind = skin::SettingKind::Font;
    CHECK(skin::IsValue(font, L"") && skin::IsValue(font, L"Segoe UI") && !skin::IsValue(font, L"a\\b"));
    skin::Setting color;
    color.kind = skin::SettingKind::Color;
    CHECK(skin::IsValue(color, L"#12AB34") && skin::IsValue(color, L"#12AB3480") && !skin::IsValue(color, L"#12AB3"));
    CHECK(skin::IsSettingId(L"date-style") && !skin::IsSettingId(L"Date") && !skin::IsSettingId(L"a.b"));
}

// A component of a later format says that it needs a newer AnimeLogon, as a theme does.
TEST(ComponentOfALaterFormatSaysItNeedsANewerVersion) {
    const std::string panel = "<panel><line><text value=\"x\"/></line></panel>";
    std::wstring error;
    CHECK(!ParsesSkin("<component format=\"2\" name=\"t\">" + panel + "</component>", &error));
    CHECK(error.find(L"format 2 needs a newer AnimeLogon") != std::wstring::npos);
    CHECK(!ParsesSkin("<component format=\"one\" name=\"t\">" + panel + "</component>", &error));
    CHECK(error.find(L"unsupported format one") != std::wstring::npos);
}

// The format as skin::Attributes describes it for documentation is the one the reader takes: each
// attribute is accepted on its element with a value of its type, its default and each of its words,
// a number past its range is refused, and an element takes no attribute the description leaves out.
// Adjustable attributes are the ones an adjustment key may name.
TEST(DescribedAttributesAreTheOnesTheReaderTakes) {
    // One of each element, with `attribute="value"` on the one named.
    auto component = [](const std::wstring &element, const std::wstring &attribute, const std::wstring &value) {
        auto on = [&](const wchar_t *name, std::wstring own) {
            if (element != name) return own;
            if (attribute == L"value") own.clear();
            return own + L" " + attribute + L"=\"" + value + L"\"";
        };
        return ToUtf8(L"<component format=\"1\" name=\"t\"><panel" + on(L"panel", L"") + L"><line" + on(L"line", L"") +
                      L"><text" + on(L"text", L" value=\"x\"") + L"/><bar" + on(L"bar", L" value=\"{media.progress}\"") +
                      L"/><spectrum" + on(L"spectrum", L"") + L"/></line><shadow" + on(L"shadow", L"") +
                      L"/><backdrop" + on(L"backdrop", L"") + L"/></panel></component>");
    };
    auto sample = [](const skin::AttributeInfo &a) -> std::wstring {
        if (a.type == L"number" || a.type == L"count") return std::to_wstring((long long)std::ceil(a.min));
        if (a.type == L"words") return a.words.front();
        if (a.type == L"label") return L"Label";
        if (a.type == L"template") return L"{time} {battery.percent}%";
        if (a.type == L"fraction") return L"{media.progress}";
        if (a.type == L"condition") return L"media.state!=paused";
        if (a.type == L"date") return L"2027-01-01";
        if (a.type == L"font") return L"Segoe UI";
        if (a.type == L"weight") return L"bold";
        if (a.type == L"color") return L"#20406080";
        if (a.type == L"colors") return L"#FFFFFF 0%, #000000 100%";
        return L"";
    };
    const std::vector<skin::AttributeInfo> attributes = skin::Attributes();
    CHECK(attributes.size() > 80);
    const std::map<std::wstring, std::wstring> paths = {{L"panel", L"p1"},      {L"line", L"p1.l1"},
                                                        {L"text", L"p1.l1.t1"},  {L"bar", L"p1.l1.r1"},
                                                        {L"spectrum", L"p1.l1.a1"}, {L"shadow", L"p1.s1"},
                                                        {L"backdrop", L"p1.b"}};
    for (const skin::AttributeInfo &a : attributes) {
        std::wstring error;
        const bool sampled = ParsesSkin(component(a.element, a.name, sample(a)), &error);
        if (!sampled) std::printf("  %ls.%ls: %ls\n", a.element.c_str(), a.name.c_str(), error.c_str());
        CHECK(sampled);
        if (!a.fallback.empty()) CHECK(ParsesSkin(component(a.element, a.name, a.fallback)));
        for (const std::wstring &word : a.words) CHECK(ParsesSkin(component(a.element, a.name, word)));
        if (a.type == L"number" || a.type == L"count") {
            CHECK(ParsesSkin(component(a.element, a.name, Format(L"%g", a.max))));
            CHECK(!ParsesSkin(component(a.element, a.name, Format(L"%g", a.max + 1))));
        }
        CHECK(skin::IsAdjustmentKey(paths.at(a.element) + L"." + a.name) == a.adjustable);
    }
    for (const auto &[element, path] : paths) CHECK(!ParsesSkin(component(element, L"nonsense", L"1")));
}

TEST(SkinChartSeriesAndLook) {
    std::vector<float> v;
    CHECK(skin::ParseSeries(L"1 2.5,-3  - 4", &v));
    CHECK(v.size() == 5 && v[0] == 1.0f && v[1] == 2.5f && v[2] == -3.0f && v[3] == skin::kChartGap && v[4] == 4.0f);
    CHECK(!skin::ParseSeries(L"", &v) && !skin::ParseSeries(L"1 x", &v) && !skin::ParseSeries(L"1 2e12", &v));
    std::wstring many;
    for (size_t i = 0; i <= skin::kMaxSeries; ++i) many += L"1 ";
    CHECK(!skin::ParseSeries(many, &v));
    skin::Text t;
    skin::ReadText(L"chart", {{L"values", L"0 0.5 1"}, {L"kind", L"bar"}, {L"min", L"0"}, {L"count", L"10"}, {L"gap", L"0.4"},
                              {L"width", L"3"}, {L"height", L"0.5"}, {L"smooth", L"true"}, {L"colors", L"#FF0000 0%, #0000FF 100%"}},
                   &t);
    CHECK(t.chart && t.shape && t.figure == L"chart" && t.plot == L"bar" && t.series.size() == 3 && t.low == 0.0f &&
          t.high == skin::kChartAuto && t.slots == 10 && t.gap == 0.4f && t.length == 3.0f && t.size == 0.5f && t.smooth &&
          t.fill.size() == 2);
    CHECK(std::wstring(skin::ElementOf(t)) == L"chart");
    skin::Text plain;
    skin::ReadText(L"chart", {{L"values", L"1 2"}}, &plain);
    CHECK(plain.plot == L"line" && plain.low == skin::kChartAuto && plain.slots == 0 && plain.strokeWidth == 0.06f &&
          plain.fillOpacity == 0.3f && !plain.smooth && plain.length == 4.0f && plain.size == 1.0f);
    // A bad value for one attribute leaves that attribute at its default.
    skin::Text bad;
    skin::ReadText(L"chart", {{L"values", L"1 2"}, {L"kind", L"pie"}, {L"gap", L"2"}}, &bad);
    CHECK(bad.plot == L"line" && bad.gap == 0.2f);
}
