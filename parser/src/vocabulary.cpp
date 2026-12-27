#include "vocabulary.h"

#include <algorithm>

#include "animelogon/components.h"
#include "animelogon/skin.h"

namespace animelogon::lsp {

namespace {

// --- building the words ---------------------------------------------------------------------------

AttributeWord W(const wchar_t *name, const wchar_t *about, const wchar_t *example) { return {name, about, {}, false, false, example, L""}; }

// An attribute that takes one of `values`; the first is its example.
AttributeWord Choose(const wchar_t *name, const wchar_t *about, std::vector<std::wstring> values) {
    AttributeWord a{name, about, std::move(values), false, false, L"", L""};
    a.example = a.values.front();
    return a;
}

// One that takes several of `values`, apart by spaces.
AttributeWord Several(const wchar_t *name, const wchar_t *about, std::vector<std::wstring> values) {
    AttributeWord a = Choose(name, about, std::move(values));
    a.several = true;
    return a;
}

AttributeWord Must(AttributeWord a) {
    a.required = true;
    return a;
}

// Tested in a component of its own: `sample` holds the element, '@' where its attributes go.
AttributeWord In(AttributeWord a, std::wstring sample) {
    a.sample = std::move(sample);
    return a;
}

const std::vector<std::wstring> kBoolean = {L"true", L"false"};

const std::wstring kMeta = L"<meta format=\"2\" name=\"T\"/>\n";
const std::wstring kInterfaceScript = L"<script lang=\"lua\">\nlevel = 0.5\nfunction f() end\n</script>\n";
const std::wstring kBackgroundScript = L"<script lang=\"lua\" context=\"service\">\nfunction Service.setTasks(text) end\n</script>\n";

// A component whose markup is `markup`, in a panel, with an interface script for the handlers.
std::wstring InPanel(const std::wstring &markup, const std::wstring &before = L"") {
    return kMeta + before + kInterfaceScript + L"<div>" + markup + L"</div>\n";
}
std::wstring AtTop(const std::wstring &declaration) { return kMeta + declaration + L"\n<div>x</div>\n"; }

// --- the markup ------------------------------------------------------------------------------------

// The ready-made groups an element in a panel may extend, for the tests of those that do.
const std::wstring kLooks = L"<settings>\n<textstyle id=\"title\" label=\"Title\"/>\n<texteffects/>\n<backdrop/>\n<glow/>\n</settings>\n";

// extend, on the elements that hold words: `sample` is the element with '@' in it, in a panel.
std::vector<AttributeWord> Extend(const std::wstring &sample) {
    return {In(Several(L"extend", L"Ready-made groups of <settings> the element is drawn with, by their ids, apart by spaces: a text style, text effects, a backdrop, a glow.",
                       {L"title", L"texteffects", L"backdrop", L"glow"}),
               InPanel(sample, kLooks))};
}

// extend, on the elements that hold no words: they take a glow alone.
std::vector<AttributeWord> ExtendGlow(const std::wstring &sample) {
    return {In(Choose(L"extend", L"The <glow/> of <settings> the element is drawn with, by its id.", {L"glow"}), InPanel(sample, kLooks))};
}

// What every element in a panel takes but a <sound>.
std::vector<AttributeWord> Common() {
    return {W(L"class", L"The classes the style sheet's rules select it by, apart by spaces.", L"row"),
            W(L"style", L"CSS declarations for this element alone; {expressions} may be written in their values.", L"color: #FFFFFF"),
            W(L"id", L"A name for the element, written out.", L"title")};
}

std::vector<AttributeWord> Pointer() {
    const wchar_t *about[] = {L"Calls something when a pointer goes down on the element.", L"Calls something when a pointer comes up on the element.",
                              L"Calls something when a pointer comes over the element.", L"Calls something when a pointer leaves the element."};
    const wchar_t *events[] = {L"on:pointerdown", L"on:pointerup", L"on:pointerenter", L"on:pointerleave"};
    std::vector<AttributeWord> out;
    for (int i = 0; i < 4; ++i) out.push_back(W(events[i], about[i], L"{f()}"));
    return out;
}

std::vector<AttributeWord> Presentation() {
    return {W(L"fill", L"The colour inside the shape: a colour, none, or url(#gradient).", L"#FFFFFF"),
            W(L"stroke", L"The colour of the outline.", L"#FFFFFF"),
            W(L"stroke-width", L"The outline's width, in the drawing's units.", L"2"),
            W(L"stroke-opacity", L"The outline's opacity, 0 to 1.", L"0.5"),
            W(L"fill-opacity", L"The fill's opacity, 0 to 1.", L"0.5"),
            W(L"opacity", L"The opacity of all it draws, 0 to 1.", L"0.5"),
            W(L"stroke-dasharray", L"Dashes and gaps along the outline; with pathLength=\"100\" the first is the share drawn, in percent.", L"25 75"),
            W(L"stroke-dashoffset", L"Where along the outline the dashes start.", L"10"),
            Choose(L"stroke-linecap", L"How the ends of an open outline are drawn.", {L"butt", L"round", L"square"}),
            Choose(L"stroke-linejoin", L"How the outline turns its corners.", {L"miter", L"round", L"bevel"}),
            Choose(L"visibility", L"Whether it is drawn.", {L"visible", L"hidden"}),
            W(L"color", L"The colour currentColor stands for.", L"#FFFFFF")};
}

std::vector<AttributeWord> Join(std::initializer_list<std::vector<AttributeWord>> lists) {
    std::vector<AttributeWord> out;
    for (const auto &l : lists) out.insert(out.end(), l.begin(), l.end());
    return out;
}

ElementWord Markup(const wchar_t *name, const wchar_t *about, std::vector<AttributeWord> own, std::wstring sample) {
    return {L"markup", name, about, std::move(own), std::move(sample)};
}

void AddMarkup(std::vector<ElementWord> *out) {
    const std::vector<AttributeWord> box = Join({Common(), Pointer()});
    const struct {
        const wchar_t *name, *about;
    } kWords[] = {{L"div", L"A block."},
                  {L"p", L"A paragraph, with no margins above or below."},
                  {L"span", L"Words within a line, to style them on their own."},
                  {L"b", L"Bold words."},
                  {L"strong", L"Bold words."},
                  {L"i", L"Words in italics."},
                  {L"em", L"Words in italics."},
                  {L"s", L"Words struck through."},
                  {L"small", L"Smaller words."}};
    for (const auto &w : kWords)
        out->push_back(Markup(w.name, w.about, Join({box, Extend(L"<" + std::wstring(w.name) + L"@>x</" + w.name + L">")}),
                              InPanel(L"<" + std::wstring(w.name) + L"@>x</" + w.name + L">")));
    out->push_back(Markup(L"br", L"A line break.", Common(), InPanel(L"x<br@/>y")));
    out->push_back(Markup(L"img", L"An image or an animation from assets/, or a picture from data; sized and fitted by CSS.",
                          Join({{Must(W(L"src", L"A file in assets/, such as assets/sun.png, or a picture from data such as {Media.cover}.",
                                        L"assets/sun.png")),
                                 W(L"segment", L"The part of an animated image or a Lottie animation that plays: frames 12-30, seconds 0.5s-2s, or a marker's name.",
                                   L"0-10"),
                                 Choose(L"loop", L"false plays the part once and holds its last frame.", kBoolean),
                                 W(L"alt", L"A description. Not shown.", L"The sun")},
                                ExtendGlow(L"<img src=\"assets/sun.png\"@/>"), box}),
                          InPanel(L"<img@/>")));
    {
        std::vector<AttributeWord> own = {
            In(Must(W(L"on:click", L"Calls something when it is pressed and let go: a built-in method, an interface script function or Service.name(...).",
                      L"{f()}")),
               InPanel(L"<button@>x</button>")),
            W(L"on:longpress", L"Calls something when it is held down for 0.6 seconds.", L"{f()}"),
            W(L"on:wheel-up", L"Calls something when the mouse wheel turns up over it.", L"{f()}"),
            W(L"on:wheel-down", L"Calls something when the mouse wheel turns down over it.", L"{f()}"),
            W(L"sound", L"A sound in assets/ played each time it does what it does.", L"assets/click.wav")};
        // Every other attribute is tried on a button that already calls something.
        for (size_t i = 1; i < own.size(); ++i) own[i].sample = InPanel(L"<button on:click={f()}@>x</button>");
        std::vector<AttributeWord> rest = box;
        for (AttributeWord &a : rest) a.sample = InPanel(L"<button on:click={f()}@>x</button>");
        out->push_back(Markup(L"button", L"Something to press, with no system look of its own.",
                              Join({own, rest, Extend(L"<button on:click={f()}@>x</button>")}), InPanel(L"<button@>x</button>")));
    }
    out->push_back(Markup(L"input", L"With type=\"range\", a slider to drag, bound to a value AnimeLogon or the interface script sets.",
                          Join({{Must(Choose(L"type", L"range: a slider.", {L"range"})),
                                 Must(W(L"bind:value", L"The value it sets, from 0 to 1: System.volume, System.brightness, Media.progress, Wallpaper.volume or an interface script variable.",
                                        L"{level}")),
                                 W(L"step", L"How far one step moves it, as a share of its length: more than 0, at most 1.", L"0.1")},
                                Common()}),
                          InPanel(L"<input@/>")));
    const std::wstring svg = L"<svg viewBox=\"0 0 10 10\">";
    out->push_back(Markup(L"svg", L"Vector graphics, sized by CSS's width and height.",
                          Join({{W(L"viewBox", L"The drawing's own coordinates: x, y, width and height.", L"0 0 10 10"),
                                 W(L"width", L"Its width in the drawing's units, when it has no viewBox.", L"10"),
                                 W(L"height", L"Its height in the drawing's units, when it has no viewBox.", L"10"),
                                 W(L"xmlns", L"SVG's namespace, as files written for browsers carry it. It changes nothing.", L"http://www.w3.org/2000/svg"),
                                 Choose(L"preserveAspectRatio", L"Only the default is drawn: the drawing kept whole and centred.", {L"xMidYMid meet"})},
                                Presentation(), ExtendGlow(L"<svg viewBox=\"0 0 10 10\"@></svg>"), box}),
                          InPanel(L"<svg@></svg>")));
    out->push_back(Markup(L"g", L"A group of shapes, drawn and moved together.",
                          Join({{W(L"transform", L"Moves, turns or scales the group: translate(), rotate(), scale(), matrix().", L"rotate(45 5 5)")}, Presentation(),
                                Common()}),
                          InPanel(svg + L"<g@></g></svg>")));
    out->push_back(Markup(L"defs", L"Gradients the shapes name by id, drawn only where they are named.", Common(),
                          InPanel(svg + L"<defs@></defs></svg>")));
    const struct {
        const wchar_t *name, *about;
        std::vector<AttributeWord> geometry;
    } kShapes[] = {
        {L"path", L"A shape drawn by path data.", {Must(W(L"d", L"Path data: M L H V C S Q T A Z, absolute and relative.", L"M0 0 L10 10"))}},
        {L"circle", L"A circle.", {W(L"cx", L"Its middle, across.", L"5"), W(L"cy", L"Its middle, down.", L"5"), W(L"r", L"Its radius.", L"4")}},
        {L"ellipse", L"An ellipse.",
         {W(L"cx", L"Its middle, across.", L"5"), W(L"cy", L"Its middle, down.", L"5"), W(L"rx", L"Its radius across.", L"4"),
          W(L"ry", L"Its radius down.", L"2")}},
        {L"rect", L"A rectangle.",
         {W(L"x", L"Its left side.", L"1"), W(L"y", L"Its top.", L"1"), W(L"width", L"Its width.", L"8"), W(L"height", L"Its height.", L"8"),
          W(L"rx", L"Its corners' radius across.", L"1"), W(L"ry", L"Its corners' radius down.", L"1")}},
        {L"line", L"A straight line.",
         {W(L"x1", L"Where it starts, across.", L"0"), W(L"y1", L"Where it starts, down.", L"0"), W(L"x2", L"Where it ends, across.", L"10"),
          W(L"y2", L"Where it ends, down.", L"10")}},
        {L"polyline", L"Straight lines through points.", {W(L"points", L"The points, x and y in turn.", L"0 0 10 0 10 10")}},
        {L"polygon", L"A shape closed through points.", {W(L"points", L"The points, x and y in turn.", L"0 0 10 0 10 10")}},
    };
    for (const auto &s : kShapes) {
        std::vector<AttributeWord> own = s.geometry;
        own.push_back(W(L"transform", L"Moves, turns or scales it: translate(), rotate(), scale(), matrix().", L"rotate(45 5 5)"));
        own.push_back(W(L"pathLength", L"The length its outline is counted as, for stroke-dasharray: 100 makes dashes percentages.", L"100"));
        out->push_back(Markup(s.name, s.about, Join({own, Presentation(), Common()}), InPanel(svg + L"<" + s.name + L"@/></svg>")));
    }
    const std::vector<AttributeWord> units = {Choose(L"gradientUnits", L"What its coordinates are in: the shape's box (the default), or the drawing's units.",
                                                     {L"objectBoundingBox", L"userSpaceOnUse"})};
    out->push_back(Markup(L"linearGradient", L"A gradient along a line, for a shape's fill or stroke: fill=\"url(#id)\".",
                          Join({{Must(W(L"id", L"The name shapes give it by: fill=\"url(#shine)\".", L"shine")), W(L"x1", L"Where it starts, across.", L"0"),
                                 W(L"y1", L"Where it starts, down.", L"0"), W(L"x2", L"Where it ends, across.", L"1"), W(L"y2", L"Where it ends, down.", L"1")},
                                units, {W(L"class", L"The classes the style sheet's rules select it by.", L"row")}}),
                          InPanel(svg + L"<defs><linearGradient@><stop offset=\"0\" stop-color=\"#FFFFFF\"/></linearGradient></defs></svg>")));
    out->push_back(Markup(L"radialGradient", L"A gradient out from a point, for a shape's fill or stroke: fill=\"url(#id)\".",
                          Join({{Must(W(L"id", L"The name shapes give it by: fill=\"url(#glow)\".", L"glow")), W(L"cx", L"Its middle, across.", L"0.5"),
                                 W(L"cy", L"Its middle, down.", L"0.5"), W(L"r", L"Its radius.", L"0.5"), W(L"fx", L"Its focus, across.", L"0.5"),
                                 W(L"fy", L"Its focus, down.", L"0.5")},
                                units, {W(L"class", L"The classes the style sheet's rules select it by.", L"row")}}),
                          InPanel(svg + L"<defs><radialGradient@><stop offset=\"0\" stop-color=\"#FFFFFF\"/></radialGradient></defs></svg>")));
    out->push_back(Markup(L"stop", L"One colour of a gradient.",
                          {W(L"offset", L"Where along the gradient: 0 to 1, or a percentage.", L"50%"), W(L"stop-color", L"Its colour.", L"#FF0080"),
                           W(L"stop-opacity", L"Its opacity, 0 to 1.", L"0.5"), W(L"class", L"The classes the style sheet's rules select it by.", L"row")},
                          InPanel(svg + L"<defs><linearGradient id=\"g\"><stop@/></linearGradient></defs></svg>")));
    out->push_back(Markup(
        L"spectrum", L"An audio spectrum of what the computer plays, sized and placed by CSS.",
        Join({{Choose(L"mode", L"Bars, bars split into cells, a dot at each band's top, a line across the tops, the area under it, or bars round a circle.",
                      {L"bars", L"blocks", L"dots", L"line", L"area", L"ring"}),
               Choose(L"shape", L"ring: whatever the mode draws, round a circle.", {L"ring"}),
               W(L"cells", L"How many cells the tallest band of blocks has, 2 to 64.", L"12"),
               W(L"track-opacity", L"Opacity of each band's whole reach, drawn under it: 0 to 1; 0 shows none.", L"0.15"),
               W(L"spin", L"Seconds a ring takes to turn once, the other way below 0: -600 to 600; 0 holds it still.", L"60"),
               W(L"waves", L"How many crests a ring's line or area has, all swelling with how loud the sound is: 0 to 32; 0 follows the bands.", L"6"),
               W(L"drift", L"Seconds the wave of waves takes to travel once round the ring, the other way below 0: -600 to 600.", L"30"),
               Choose(L"direction", L"Where the bands grow: up, down, or both ways from the middle.", {L"up", L"down", L"both"}),
               W(L"inner", L"A ring's inner radius, as a share of its outer one: 0 to 0.95.", L"0.5"),
               Choose(L"bass", L"Where the low frequencies are.", {L"left", L"right", L"middle"}),
               W(L"bands", L"How many bands, 4 to 128.", L"64"), W(L"gap", L"Space between bars, as a share of each band's width: 0 to 0.95.", L"0.35"),
               W(L"radius", L"A bar's corners, as a share of its width: 0 to 0.5.", L"0.5"),
               W(L"stroke", L"The line's width in em, for line and area: 0.005 to 1.", L"0.06"),
               W(L"floor", L"The bands' height in silence, as a share of the box's height: 0 to 1.", L"0.05"),
               W(L"colors", L"A gradient's colours, 1 to 8 stops; without them, CSS's color.", L"#FF0080 0%, #00C0FF 100%"),
               W(L"flow", L"Seconds the colours take to flow along the gradient and back, 0 to 60; 0 holds them still.", L"4"),
               Choose(L"gradient", L"Which way the gradient runs: across, from the bands' foot to their top, by each bar's height, or whole over each shape.",
                      {L"horizontal", L"vertical", L"level", L"own"}),
               W(L"idle-opacity", L"Opacity in silence, times the element's: 0 to 1.", L"1"),
               W(L"peak", L"Opacity of the marks that linger above the bars: 0 to 1; 0 shows none.", L"0.5"),
               W(L"sensitivity", L"How high quiet sound reaches: 0.05 to 10.", L"1"),
               W(L"smoothing", L"How slowly the bands rise and fall: 0 to 0.99.", L"0.5"),
               W(L"low", L"The lowest frequency shown, in hertz.", L"40"), W(L"high", L"The highest frequency shown, in hertz.", L"16000")},
              ExtendGlow(L"<spectrum@/>"), box}),
        InPanel(L"<spectrum@/>")));
    out->push_back(Markup(
        L"chart", L"A line, area or bar chart of a list of numbers, sized and placed by CSS.",
        Join({{Must(W(L"values", L"The numbers: a list from an expression, or numbers written out; - or anything not a number breaks the line.", L"3 1 4 1 5")),
               Choose(L"kind", L"A line, the room under it filled, or bars.", {L"line", L"area", L"bar"}),
               W(L"min", L"The value at the bottom; left out, the smallest of the values.", L"0"),
               W(L"max", L"The value at the top; left out, the largest of the values.", L"10"),
               W(L"count", L"How many places the chart has, the values standing at the right.", L"24"),
               W(L"colors", L"A gradient's stops.", L"#FF0080 0%, #00C0FF 100%"),
               W(L"angle", L"The gradient's angle in degrees: 0 up, 90 (the default) to the right.", L"90"),
               W(L"stroke-width", L"The line's width in em, 0.06 by default; 0 draws only an area's fill.", L"0.06"),
               Choose(L"smooth", L"true: the line curves through the values.", kBoolean), W(L"dash", L"Dashes in em.", L"0.2 0.1"),
               W(L"fill-opacity", L"An area's fill, as a share of the chart's opacity: 0.3 by default.", L"0.3"),
               W(L"gap", L"The share of each bar's place left empty: 0 to 0.95.", L"0.2"), W(L"radius", L"A bar's corners, in em.", L"0.1")},
              ExtendGlow(L"<chart values=\"3 1 4\"@/>"), box}),
        InPanel(L"<chart@/>")));
    out->push_back(Markup(L"sound", L"A sound from assets/ played as it comes into the component; it shows nothing.",
                          {Must(W(L"src", L"A .wav, .mp3, .m4a, .aac, .flac or .wma file in assets/, at most 10 seconds long.", L"assets/chime.wav")),
                           W(L"volume", L"How loud, 0 to 1, under the volume the person gives component sounds.", L"0.8")},
                          InPanel(L"<sound@/>")));
}

// --- the top level -----------------------------------------------------------------------------------

void AddTop(std::vector<ElementWord> *out) {
    std::vector<std::wstring> categories(std::begin(kComponentCategories), std::end(kComponentCategories));
    out->push_back({L"", L"meta", L"What the component is: written first, once.",
                    {Must(Choose(L"format", L"The format the file is written in: 2.", {L"2"})),
                     Must(W(L"name", L"The component's name, 1 to 80 characters.", L"Today")),
                     In(W(L"lang", L"The language the file's words are written in, a BCP 47 tag such as zh-CN or en.", L"en"), L"<meta@/>\n<div>x</div>\n"),
                     W(L"description", L"What the component is: plain text of 1 to 200 characters, on one line.", L"Lists what is to be done today."),
                     W(L"author", L"The author, at most 80 characters.", L"You"),
                     Choose(L"category", L"The component library's category; without one, Other.", categories),
                     W(L"preview", L"An image in assets/ the component library shows in place of the component.", L"assets/preview.png"),
                     W(L"pages", L"How many pages the component has, 1 to 20.", L"2"),
                     Choose(L"paused", L"What it does when energy saver pauses animation.", {L"none", L"pause", L"use-battery-fps"})},
                    L"<meta@/>\n<div>x</div>\n"});
    out->push_back({L"", L"settings", L"What the person sets for each placement, on the component's page.", {},
                    AtTop(L"<settings@>\n<toggle id=\"on\" label=\"On\" default=\"true\"/>\n</settings>")});
    out->push_back({L"", L"feed", L"Data the person fills in on the Component data page, shared by every placement.", {},
                    AtTop(L"<feed@>\n<text id=\"city\" label=\"City\"/>\n</feed>")});
    out->push_back({L"", L"store", L"The component's own data, kept on this computer: what its scripts write.", {},
                    AtTop(L"<store@>\n<number id=\"count\"/>\n</store>")});
    out->push_back({L"", L"var", L"Each placement's own variables, set by the interface script and kept from one lock screen to the next.", {},
                    AtTop(kInterfaceScript + L"<var@>\n<number id=\"page\"/>\n</var>")});
    out->push_back({L"", L"permissions", L"What the component may do or reach, shown on the install confirmation.", {},
                    AtTop(L"<permissions@>\n<system allow=\"volume\" description=\"Changes the volume\"/>\n</permissions>")});
    out->push_back({L"", L"namespace", L"What other programs may call, and the events they hear.",
                    {Must(W(L"name", L"Parts joined by '.', each lowercase letters, digits and -, starting with your own name: you.today.", L"you.today"))},
                    AtTop(kBackgroundScript + L"<namespace@>\n<event name=\"ticked\" description=\"A task was ticked\"/>\n</namespace>")});
    out->push_back({L"", L"signal", L"A notice the background script sends the interface script.",
                    {Must(W(L"name", L"The signal's name: the background script sends it as Signals.<name>(value).", L"refresh")),
                     Must(W(L"handler", L"A function of the interface script, given the signal's value.", L"{f}"))},
                    AtTop(kInterfaceScript + kBackgroundScript + L"<signal@/>")});
    const std::wstring fetchAt = AtTop(kBackgroundScript + L"<permissions>\n<http url=\"https://example.com/\" description=\"News\"/>\n</permissions>\n<fetch@/>");
    auto fetchOf = [&](const wchar_t *type) {
        return AtTop(kBackgroundScript + L"<permissions>\n<http url=\"https://example.com/\" description=\"News\"/>\n</permissions>\n<fetch type=\"" +
                     std::wstring(type) + L"\"@/>");
    };
    std::vector<AttributeWord> fetch = {
        Must(W(L"id", L"Its name: lowercase letters, digits and _; in <var>, the variable that holds the result.", L"news")),
        Must(Choose(L"type", L"What it fetches, and what the result is.", {L"json", L"text", L"xml", L"rss", L"ics", L"image"})),
        Must(W(L"url", L"The address, one <permissions> declares; it may hold {references}.", L"https://example.com/")),
        In(W(L"handler", L"A function of the interface script each placement gives its result to.", L"{f}"),
           AtTop(kInterfaceScript + L"<permissions>\n<http url=\"https://example.com/\" description=\"News\"/>\n</permissions>\n<fetch@/>")),
        W(L"every", L"How often: a whole number and s, m, h or d, from 5 minutes to 7 days; 30m by default.", L"1h"),
        In(W(L"max", L"text: the most characters kept; rss: the most items; ics: the most events.", L"20"), fetchOf(L"text")),
        In(W(L"days", L"ics: how many days of events from today's midnight, 1 to 62.", L"7"), fetchOf(L"ics")),
        In(W(L"size", L"image: the most pixels on the picture's longer side, 16 to 1024.", L"512"), fetchOf(L"image"))};
    // The type the others are tried with is written in their samples; the type itself is tried alone.
    for (AttributeWord &a : fetch)
        if (a.name == L"type") a.sample = fetchAt;
    out->push_back({L"", L"fetch", L"Fetches an address now and then, without a script, and keeps the result.", fetch, fetchOf(L"json")});
    out->push_back({L"", L"script", L"Lua: the interface script, or with context=\"service\" the background script.",
                    {Must(Choose(L"lang", L"The script's language: lua.", {L"lua"})),
                     In(Choose(L"context", L"service: the background script, which runs apart from the screens.", {L"service"}),
                        AtTop(L"<script@>\nfunction Service.x() end\n</script>"))},
                    AtTop(L"<script@>\nlevel = 1\n</script>")});
    out->push_back({L"", L"strings", L"The component's words in one language, for t().",
                    {Must(W(L"lang", L"The language of its words, a BCP 47 tag such as en or ja.", L"en"))},
                    L"<meta format=\"2\" name=\"T\" lang=\"zh-CN\"/>\n<strings@>\n<string key=\"你好\">Hello</string>\n</strings>\n<div>x</div>\n"});
    out->push_back({L"", L"import", L"Reads another .alc file beside component.alc in its place.",
                    {Must(W(L"file", L"An .alc file beside component.alc, named with lowercase letters, digits, - and _.", L"feed.alc"))},
                    AtTop(L"<import@/>")});
    out->push_back({L"", L"style", L"The style sheet: CSS rules for the markup, at the end of the file.", {},
                    kMeta + L"<div class=\"a\">x</div>\n<style@>\n.a { color: #FFFFFF; }\n</style>\n"});
    // A <div> at the top of the markup is a panel: what the person drags and resizes.
    const std::wstring groups =
        L"<settings>\n<animation/>\n<shadow/>\n<glow/>\n<reflection/>\n<backdrop/>\n<texteffects/>\n<blend/>\n<textstyle id=\"title\" label=\"Title\"/>\n</settings>\n";
    std::vector<AttributeWord> panel = {
        Choose(L"anchor", L"Where on the screen the panel is placed.",
               {L"top", L"top-left", L"top-right", L"left", L"center", L"right", L"bottom-left", L"bottom", L"bottom-right"}),
        W(L"size", L"The panel's font size, in percent of the screen's height: 1 to 200. At the component's own size a panel wider than the screen is drawn smaller to fit; the person can make it larger than the screen.", L"10"),
        W(L"margin", L"Distance from the screen edges the anchor is next to, in percent of the shorter side: 0 to 40.", L"7"),
        W(L"offset-x", L"Moves the panel right, or left when negative, in percent of the screen's width: -500 to 500.", L"0"),
        W(L"offset-y", L"Moves the panel down, or up when negative, in percent of the screen's height: -500 to 500.", L"0"),
        Choose(L"pin", L"Whether the panel is pinned to its anchor: margin and offset-x are then in percent of the screen's height, so that panels pinned to "
                       L"one corner stand as far apart on a screen of any shape.",
               {L"true", L"false"}),
        W(L"rotate", L"Degrees the panel is turned clockwise about the point its anchor holds: -180 to 180.", L"-3"),
        W(L"rotate-y", L"Degrees the panel is tilted about an upright line, seen in perspective: its right side goes away from the viewer, or its left "
                       L"side when negative: -75 to 75. It is turned by rotate first.",
          L"20"),
        W(L"rotate-x", L"Degrees the panel is tilted about a level line, seen in perspective: its top goes away from the viewer, or its bottom when "
                       L"negative: -75 to 75.",
          L"10"),
        W(L"perspective", L"How much larger the nearer parts of a tilted panel look: 0 to 3; at 0 its far side is as large as its near side.", L"1"),
        W(L"plane", L"How the panel lies on a plane seen in perspective, in place of rotate-x, rotate-y and perspective: none, or six numbers "
                    L"a b d e g h. What lies x and y em from the point its anchor holds is seen (a x + b y) / w and (d x + e y) / w em from it, "
                    L"w = 1 + g x + h y. The theme page writes it when the panel's corners are dragged.",
          L"0.8 0 0.1 0.9 0.02 0"),
        W(L"reflection-plane", L"How the panel's reflection lies, in place of its angle, perspective and skew: none, or three numbers s b c. What is u em "
                               L"along the edge from its middle and d em beyond it is drawn (u + s d) / w along and b d / w beyond, w = 1 + c d. The "
                               L"theme page writes it when the reflection's far corners are dragged.",
          L"-1 0.6 -0.1"),
        W(L"delay", L"Seconds after the wallpaper appears before anything of the panel's entrance begins, its enter-delay and its "
                    L"CSS animations included: 0 to 60. The person may change it in the theme editor.",
          L"1.5"),
        Choose(L"enter", L"How the panel comes in when the lock screen appears.", {L"fade", L"rise", L"zoom", L"none"}),
        W(L"enter-delay", L"Seconds after the wallpaper appears before the panel comes in: 0 to 10.", L"0.5"),
        W(L"enter-duration", L"Seconds the panel takes to come in: 0 to 5.", L"0.4"),
        Choose(L"resize", L"How the person may resize the panel in the theme editor.", {L"scale", L"none", L"free"}),
        In(W(L"width", L"With resize=\"free\", the width of the box the person resizes, in em.", L"6"), kMeta + L"<div resize=\"free\"@>x</div>\n"),
        In(W(L"height", L"With resize=\"free\", the height of the box the person resizes, in em.", L"3"), kMeta + L"<div resize=\"free\"@>x</div>\n"),
        W(L"label", L"The panel's name in the theme editor, 1 to 40 characters.", L"Clock"),
        In(Several(L"extend", L"Ready-made groups of <settings> the panel is drawn with, by their ids, apart by spaces.",
                   {L"animation", L"shadow", L"glow", L"reflection", L"backdrop", L"texteffects", L"blend", L"title"}),
           kMeta + groups + L"<div@>x</div>\n")};
    out->push_back({L"", L"div", L"A panel: what the person drags and resizes in the theme editor.", Join({panel, Common(), Pointer()}),
                    kMeta + kInterfaceScript + L"<div@>x</div>\n"});
}

// --- settings ----------------------------------------------------------------------------------------

std::wstring InSettings(const std::wstring &body, const std::wstring &before = L"") {
    return kMeta + before + L"<settings>\n" + body + L"\n</settings>\n<div>x</div>\n";
}

void AddSettings(std::vector<ElementWord> *out) {
    // What every kind takes; `body` is the element as its sample holds it, for `while` to be tried in a toggle.
    auto common = [](const std::wstring &body) {
        return std::vector<AttributeWord>{
            Must(W(L"id", L"Its id: a lowercase letter, then lowercase letters, digits and _, at most 32; read as Settings.<id>.", L"ink")),
            Must(W(L"label", L"Its name on the component's page.", L"Ink")), W(L"detail", L"Words that explain it, if needed.", L"The colour of the words."),
            In(Choose(L"while", L"In a <toggle>: shown while the switch is on, or off.", {L"on", L"off"}),
               InSettings(L"<toggle id=\"on\" label=\"On\" default=\"true\">\n" + body + L"\n</toggle>"))};
    };
    const struct {
        const wchar_t *name, *about;
        std::vector<AttributeWord> own;
        const wchar_t *body;
    } kKinds[] = {
        {L"number", L"A number, with a slider on the page.",
         {Must(W(L"default", L"Its value until the person changes it.", L"0.5")), W(L"min", L"The smallest value.", L"0"), W(L"max", L"The largest value.", L"1"),
          W(L"step", L"The steps it moves in.", L"0.1"),
          In(Choose(L"unit", L"How the page shows the number.", {L"percent", L"em", L"seconds", L"hz", L"degrees", L"times", L"weight"}),
             InSettings(L"<number id=\"n\" label=\"N\" default=\"400\" min=\"100\" max=\"900\" step=\"100\"@/>")),
          Choose(L"zero", L"none: the page says None at 0.", {L"none"})},
         L"<number@/>"},
        {L"toggle", L"A switch; the settings written in it show under it while it is on.",
         {Must(Choose(L"default", L"Whether it is on until the person changes it.", kBoolean))},
         L"<toggle@/>"},
        {L"choice", L"One of its <option>s, or of what the Feed holds.",
         {Must(W(L"default", L"The option chosen until the person changes it: its value.", L"a")),
          In(W(L"from", L"Options from the Component data page: {Feed.<id>} for a list of words, {Feed.<id>.<field>} for a list of records.",
               L"{Feed.lists.name}"),
             InSettings(L"<choice id=\"list\" label=\"List\"@/>",
                        L"<feed>\n<list id=\"lists\" label=\"Lists\">\n<text id=\"name\" label=\"Name\"/>\n</list>\n</feed>\n"))},
         L"<choice@>\n<option value=\"a\" label=\"A\"/>\n</choice>"},
        {L"color", L"A colour, \"#RRGGBB\" or \"#RRGGBBAA\".", {Must(W(L"default", L"Its value until the person changes it.", L"#FFFFFF"))}, L"<color@/>"},
        {L"colors", L"Colour stops, 1 to 8, with a gradient editor on the page.",
         {Must(W(L"default", L"Its stops until the person changes them.", L"#8FD3FF 0%, #F3A6FF 100%"))}, L"<colors@/>"},
        {L"date", L"A date, \"YYYY-MM-DD\", with a date picker on the page.", {Must(W(L"default", L"Its date until the person changes it.", L"2026-12-25"))},
         L"<date@/>"},
        {L"text", L"Words the person types.",
         {Must(W(L"default", L"Its words until the person changes them.", L"Hello")), W(L"max", L"The most characters, 1 to 128.", L"40")}, L"<text@/>"},
        {L"font", L"A font family, \"\" for the default.", {W(L"default", L"Its font until the person changes it.", L"Segoe UI")}, L"<font@/>"},
        {L"place", L"A place, with a city search box on the page: {lat, lon, id, name, names, tz}.",
         {Must(W(L"default", L"Its place until the person changes it: latitude and longitude.", L"31.23,121.47"))}, L"<place@/>"},
        {L"picture", L"A picture the person chooses from their own computer; nil while none is chosen.", {}, L"<picture@/>"},
    };
    for (const auto &k : kKinds) {
        std::vector<AttributeWord> words = common(k.body);
        words.insert(words.end(), k.own.begin(), k.own.end());
        out->push_back({L"settings", k.name, k.about, words, InSettings(k.body)});
    }
    out->push_back({L"settings", L"group", L"A card of its own on the page (a row in <properties>), read as Settings.<group>.<id>.",
                    {Must(W(L"id", L"Its id: lowercase letters, digits and _.", L"date")), Must(W(L"label", L"Its card's title.", L"Date")),
                     In(W(L"toggle", L"The <toggle> the group's row shows as its switch.", L"{Settings.shown}"),
                        InSettings(L"<toggle id=\"shown\" label=\"Shown\" default=\"true\"/>\n<group@>\n<color id=\"c\" label=\"C\" default=\"#FFFFFF\"/>\n</group>"))},
                    InSettings(L"<group@>\n<color id=\"c\" label=\"C\" default=\"#FFFFFF\"/>\n</group>")});
    out->push_back({L"settings", L"option", L"One option of a <choice>; the settings written in it show while it is chosen.",
                    {Must(W(L"value", L"What Settings.<id> is while it is chosen.", L"b")), Must(W(L"label", L"Its name on the page.", L"B"))},
                    InSettings(L"<choice id=\"c\" label=\"C\" default=\"a\">\n<option value=\"a\" label=\"A\"/>\n<option@/>\n</choice>")});
    out->push_back({L"settings", L"properties", L"The Properties card: each group in it is a row that opens to a page of its own.", {},
                    InSettings(L"<properties@>\n<group id=\"g\" label=\"G\">\n<color id=\"c\" label=\"C\" default=\"#FFFFFF\"/>\n</group>\n</properties>")});
    // The ready-made groups take the settings AnimeLogon gives them, written as attributes for their defaults.
    const struct {
        const wchar_t *name, *about;
    } kReady[] = {{L"animation", L"The Entrance card: how a panel that names it in extend comes in."},
                  {L"shadow", L"A shadow of all a panel that names it draws."},
                  {L"reflection", L"A panel that names it, mirrored beyond one edge."},
                  {L"backdrop", L"A glow behind an element that names it in extend, or a plate round it: acrylic, glass, a color, a gradient or a picture, with an edge and a shadow."},
                  {L"glow", L"What a panel, an element, a <spectrum>, <img>, <svg> or <chart> that names it in extend draws, glowing: how dense the light is, how far it reaches and how evenly, how white it is at its core, and in its own colors or one."},
                  {L"blend", L"How a panel that names it in extend blends with the wallpaper and what else is under it."},
                  {L"datetime", L"The date's format and the component's language, which the person may set apart from the clock settings. Time.date, the other words of Time and t() follow them."},
                  {L"texteffects", L"An outline, a glow and a gradient for the words of an element that names it in extend."},
                  {L"textstyle", L"How one text looks: its font, weight, size, color and the rest, for the elements that name it in extend."}};
    for (const auto &r : kReady) {
        const bool style = std::wstring(r.name) == L"textstyle", backdrop = std::wstring(r.name) == L"backdrop";
        const std::wstring tag = L"<" + std::wstring(r.name);
        std::vector<AttributeWord> words = {W(L"id", L"Its id, read as Settings.<id>.<setting>; the element's name by default.", L"look"),
                                            W(L"label", L"Its card's title.", L"Look")};
        if (style) {
            words = {Must(W(L"id", L"Its id, which extend names and Settings.<id>.<setting> reads.", L"look")), Must(W(L"label", L"The text's name on the page.", L"Look")),
                     Choose(L"show", L"Gives the text a switch on the page, on or off until the person turns it. While it is off, the elements that extend it are not there.", kBoolean)};
        }
        if (std::wstring(r.name) == L"datetime")
            words.push_back(Several(L"without", L"Fields left off the page, apart by spaces. Each keeps the value its attribute gives.", {L"format", L"pattern", L"language"}));
        if (style || backdrop) {
            const std::wstring on = L"<toggle id=\"on\" label=\"On\" default=\"true\"/>\n";
            words.push_back(In(W(L"toggle", backdrop ? L"The <toggle> its row shows as its switch; there is no backdrop while it is off. Or {Settings.look == \"card\"}, an option of a <choice>: it is on the page, and drawn, while that is chosen."
                                                     : L"The <toggle> its row shows as its switch.",
                                 L"{Settings.on}"),
                               InSettings(on + tag + L"@/>")));
            words.push_back(Several(L"without", L"Fields left off the page, apart by spaces. Each keeps the value its attribute gives.",
                                    style ? std::vector<std::wstring>{L"rise", L"max", L"figures", L"style", L"case", L"tracking", L"opacity"}
                                          : std::vector<std::wstring>{L"opacity", L"shape", L"saturation", L"outline-glow"}));
        }
        if (backdrop) {
            words.push_back(In(W(L"recolors", L"The <color> that reads as the ink color while the plate is light, and with it every color setting that has the same value.",
                                 L"{Settings.ink}"),
                               InSettings(L"<color id=\"ink\" label=\"Ink\" default=\"#FFFFFF\"/>\n" + tag + L"@/>")));
            words.push_back(W(L"glow-reach", L"How far a glow goes past the element: a share of its height, a share of its width, and em.", L"0.4 0.3 1.5"));
            words.push_back(Choose(L"around", L"What a plate goes round: the element's box, or also what it holds that stands out beside it, such as a hung AM/PM; or element: "
                                              L"it is the element itself, as large as its border box and with its corners.", {L"box", L"content", L"element"}));
            words.push_back(W(L"sheen", L"How strong the light from the top of the plate is, 0 to 1, and after it the materials that is for, if not for all; by default as the material has it.",
                              L"0.07 acrylic"));
        }
        for (const skin::PresetField &f : skin::PresetFields(r.name)) {
            std::wstring name = f.id;
            std::replace(name.begin(), name.end(), L'_', L'-');
            std::wstring about = L"The default of " + f.label;
            if (!f.detail.empty()) about += L": " + f.detail;
            if (about.back() != L'.') about += L'.';
            AttributeWord a{name, about, {}, false, false, f.fallback, L""};
            for (const skin::Option &o : f.options) a.values.push_back(o.value);
            // A picture is the person's to choose: it follows another <picture>, or has none to begin with.
            if (f.control == skin::Control::Picture) {
                a.example = L"{Settings.photo}";
                a.sample = InSettings(L"<picture id=\"photo\" label=\"Photo\"/>\n" + tag + L"@/>");
            }
            if (f.control == skin::Control::Font) a.example = L"Segoe UI";
            if (f.control == skin::Control::Toggle) a.values = kBoolean;
            if (f.control == skin::Control::Text) a.example = f.fallback;
            words.push_back(a);
        }
        out->push_back({L"settings", r.name, r.about, words, InSettings(tag + L"@/>")});
    }
}

// --- data ----------------------------------------------------------------------------------------------

std::wstring InFeed(const std::wstring &body) { return AtTop(L"<feed>\n" + body + L"\n</feed>"); }

void AddFeed(std::vector<ElementWord> *out) {
    const AttributeWord id = Must(W(L"id", L"Its id: a lowercase letter, then lowercase letters, digits and _; read as Feed.<id>.", L"city"));
    const AttributeWord label = Must(W(L"label", L"Its name on the Component data page.", L"City"));
    const AttributeWord detail = W(L"detail", L"Words that explain it, if needed.", L"Where you are.");
    const AttributeWord required = Choose(L"required", L"true: it cannot be emptied.", kBoolean);
    const AttributeWord readonly = Choose(L"readonly", L"true: the component fills it in; the page shows it and does not change it.", kBoolean);
    const AttributeWord sample = W(L"sample", L"A value for the component library's picture of the component.", L"x");
    const struct {
        const wchar_t *name, *about;
        std::vector<AttributeWord> own;
        const wchar_t *body;
    } kModules[] = {
        {L"list", L"A list of records, one for each item, by its fields' ids.",
         {id, label, detail, W(L"max", L"The most items, 1 to 1000; 100 by default.", L"50"), required, readonly},
         L"<list@>\n<text id=\"title\" label=\"Title\"/>\n</list>"},
        {L"text", L"Words the person types.",
         {id, label, detail, W(L"max", L"The most characters, 1 to 16384; 1000 by default.", L"100"),
          W(L"pattern", L"A regular expression the whole text must match, as JavaScript reads it.", L"[a-z]+"),
          Choose(L"multiline", L"true: it may hold line breaks.", kBoolean), required, readonly, sample},
         L"<text@/>"},
        {L"number", L"A number.",
         {id, label, detail, W(L"min", L"The smallest value.", L"0"), W(L"max", L"The largest value.", L"100"),
          W(L"step", L"The steps it moves in, from min or 0.", L"1"), required, readonly, W(L"sample", L"A value for the component library's picture.", L"1")},
         L"<number@/>"},
        {L"toggle", L"true or false.", {id, label, detail, readonly, W(L"sample", L"A value for the component library's picture.", L"true")}, L"<toggle@/>"},
        {L"choice", L"One of its <option>s.", {id, label, detail, required, readonly, W(L"sample", L"A value for the component library's picture.", L"a")},
         L"<choice@>\n<option value=\"a\" label=\"A\"/>\n</choice>"},
        {L"date", L"A date, \"YYYY-MM-DD\".",
         {id, label, detail, W(L"min", L"The earliest date.", L"2026-01-01"), W(L"max", L"The latest date.", L"2027-12-31"), required, readonly,
          W(L"sample", L"A value for the component library's picture.", L"2026-12-25")},
         L"<date@/>"},
        {L"time", L"A time of day, \"HH:MM\".",
         {id, label, detail, W(L"min", L"The earliest time.", L"08:00"), W(L"max", L"The latest time.", L"22:00"), required, readonly,
          W(L"sample", L"A value for the component library's picture.", L"09:30")},
         L"<time@/>"},
        {L"place", L"A place, with a city search box: {lat, lon, name, tz, names}.", {id, label, detail, required, readonly}, L"<place@/>"},
        {L"status", L"Words a script writes; the page shows them.", {id, label, detail, sample}, L"<status@/>"},
        {L"note", L"The author's words on the card; it has no value.",
         {Must(W(L"text", L"The words, at most 1000 characters; http:// and https:// addresses in them open in the browser.", L"Fill in your city.")),
          W(L"label", L"Its heading.", L"About")},
         L"<note@/>"},
        {L"host", L"The address of the person's own server, \"scheme://host[:port]\".",
         {id, label, detail, Several(L"schemes", L"The schemes the address may have; both by default.", {L"http", L"https"}), required,
          W(L"sample", L"A value for the component library's picture.", L"http://192.168.1.10:8123")},
         L"<host@/>"},
        {L"secret", L"A token the person fills in, read as Secret.<id>, never in Feed.",
         {id, label, detail, W(L"max", L"The most characters, 1 to 4096.", L"200"), W(L"pattern", L"A regular expression the whole token must match.", L"[A-Za-z0-9]+")},
         L"<secret@/>"},
    };
    for (const auto &m : kModules) out->push_back({L"feed", m.name, m.about, m.own, InFeed(m.body)});
    out->push_back({L"feed", L"option", L"One option of a <choice>.",
                    {Must(W(L"value", L"What the module holds while it is chosen.", L"b")), Must(W(L"label", L"Its name on the page.", L"B"))},
                    InFeed(L"<choice id=\"c\" label=\"C\">\n<option value=\"a\" label=\"A\"/>\n<option@/>\n</choice>")});
}

void AddStore(std::vector<ElementWord> *out, const std::wstring &section) {
    const bool var = section == L"var";
    auto in = [&](const std::wstring &body) {
        return var ? AtTop(kInterfaceScript + L"<var>\n" + body + L"\n</var>") : AtTop(L"<store>\n" + body + L"\n</store>");
    };
    const AttributeWord id = Must(W(L"id", var ? L"Its name, read and set by itself in the markup and the interface script." : L"Its key, read as Store.<id>.",
                                    L"count"));
    const std::wstring where = var ? L"A variable holding " : L"A key holding ";
    out->push_back({section, L"number", where + L"a number.",
                    {id, W(L"default", L"Its value until something sets it.", L"0"), W(L"min", L"The smallest value it takes.", L"0"),
                     W(L"max", L"The largest value it takes.", L"100")},
                    in(L"<number@/>")});
    out->push_back({section, L"text", where + L"words.",
                    {id, W(L"default", L"Its words until something sets them.", L"Hello"), W(L"max", L"The most characters; 1000 by default.", L"200")},
                    in(L"<text@/>")});
    out->push_back({section, L"toggle", where + L"true or false.", {id, Choose(L"default", L"Its value until something sets it.", kBoolean)},
                    in(L"<toggle@/>")});
    out->push_back({section, L"list", where + L"a list: its children are each item's fields, or one child without an id for a list of values.",
                    {id, W(L"max", L"The most items; 100 by default.", L"50")}, in(L"<list@>\n<text id=\"title\"/>\n</list>")});
    out->push_back({section, L"record", where + L"a record: its children are its fields.", {id}, in(L"<record@>\n<text id=\"title\"/>\n</record>")});
    out->push_back({section, L"map", where + L"a table keyed by text, every value of one type.", {id, W(L"max", L"The most items.", L"50")},
                    in(L"<map@>\n<number/>\n</map>")});
    out->push_back({section, L"item", L"A default item of a list: its fields' values as attributes, or value for a list of values.",
                    {Must(W(L"value", L"The item, in a list of values.", L"3"))}, in(L"<list id=\"l\">\n<number/>\n<item@/>\n</list>")});
}

void AddDeclarations(std::vector<ElementWord> *out) {
    const std::wstring top = kInterfaceScript + kBackgroundScript;
    auto inPermissions = [&](const std::wstring &body, const std::wstring &before = L"") {
        return AtTop(before + top + L"<permissions>\n" + body + L"\n</permissions>");
    };
    const AttributeWord description =
        Must(W(L"description", L"What it is for, at most 200 characters: the install confirmation keeps it behind a ⋯ button.", L"Shows the weather"));
    const std::wstring hostFeed = L"<feed>\n<host id=\"ha\" label=\"Server\"/>\n</feed>\n";
    out->push_back({L"permissions", L"http", L"Addresses fetch and <fetch> reach.",
                    {In(W(L"url", L"scheme://host[:port][/path]: the scheme always written; * in the path stands for anything.", L"https://api.example.com/*"),
                        inPermissions(L"<http@/>")),
                     In(W(L"host", L"The address the person fills in, a <host> module of the Feed: {Feed.<id>}.", L"{Feed.ha}"),
                        inPermissions(L"<http@/>", hostFeed)),
                     description},
                    inPermissions(L"<http url=\"https://example.com/\"@/>")});
    out->push_back({L"permissions", L"websocket", L"Addresses ws.connect reaches.",
                    {In(W(L"url", L"wss://host[:port][/path] or ws://...", L"wss://example.com/"), inPermissions(L"<websocket@/>")),
                     In(W(L"host", L"The address the person fills in, a <host> module of the Feed: {Feed.<id>}.", L"{Feed.ha}"),
                        inPermissions(L"<websocket@/>", hostFeed)),
                     description},
                    inPermissions(L"<websocket url=\"wss://example.com/\"@/>")});
    std::vector<std::wstring> keys;
    for (wchar_t c = L'a'; c <= L'z'; ++c) keys.push_back(std::wstring(1, c));
    for (wchar_t c = L'0'; c <= L'9'; ++c) keys.push_back(std::wstring(1, c));
    for (const wchar_t *k : {L"space", L"enter", L"tab", L"backspace", L"delete", L"insert", L"home", L"end", L"pageup", L"pagedown", L"up", L"down",
                             L"left", L"right"})
        keys.push_back(k);
    // F11 always wakes the lock screen: no component takes it.
    for (int i = 1; i <= 24; ++i)
        if (i != 11) keys.push_back(L"f" + std::to_wstring(i));
    out->push_back({L"permissions", L"keys", L"A key the component takes while the lock screen shows it.",
                    {Must(Choose(L"key", L"The key: a to z, 0 to 9, space, enter, the arrows, f1 to f24 and the like.", keys)),
                     Must(W(L"action", L"What it calls: a built-in method, an interface script function or Service.name(...).", L"{f()}")), description},
                    inPermissions(L"<keys@/>")});
    out->push_back({L"permissions", L"system", L"System settings the component changes.",
                    {Must(Several(L"allow", L"volume: setVolume, stepVolume, toggleMute and a slider on System.volume; brightness: the same for the brightness.",
                                  {L"volume", L"brightness"})),
                     Must(W(L"description", L"Why it needs this, at most 200 characters.", L"Changes the volume"))},
                    inPermissions(L"<system@/>")});
    out->push_back({L"permissions", L"media", L"What the component reads of what plays, and how it controls it.",
                    {Must(Several(L"allow", L"read: Media's data but the cover; cover: Media.cover; and the controls it calls.",
                                  {L"read", L"cover", L"play", L"pause", L"toggle", L"next", L"previous", L"seek", L"progress"})),
                     Must(W(L"description", L"Why it needs this, at most 200 characters.", L"Shows what plays"))},
                    inPermissions(L"<media@/>")});
    for (const auto &[name, about] : std::initializer_list<std::pair<const wchar_t *, const wchar_t *>>{
             {L"notifications", L"Reading Notifications."}, {L"calendar", L"Reading Calendar."}, {L"focus", L"Reading Focus."}})
        out->push_back({L"permissions", name, about,
                        {Must(Choose(L"allow", L"read.", {L"read"})), Must(W(L"description", L"Why it needs this, at most 200 characters.", L"Shows it"))},
                        inPermissions(L"<" + std::wstring(name) + L"@/>")});
    out->push_back({L"permissions", L"user", L"The account picture of the person who locked the computer.",
                    {Must(Choose(L"allow", L"picture: User.picture.", {L"picture"})), Must(W(L"description", L"Why it needs this, at most 200 characters.", L"Shows you"))},
                    inPermissions(L"<user@/>")});
    out->push_back({L"namespace", L"action", L"What other programs call: alc dev call, or AnimeLogon's call command.",
                    {Must(W(L"name", L"Its name: a lowercase letter, then lowercase letters, digits and -.", L"set-tasks")),
                     Must(W(L"handler", L"A function of the background script, {Service.<name>}: it takes a string and returns one.", L"{Service.setTasks}")),
                     Must(W(L"description", L"What it is for, at most 200 characters.", L"Replaces the task list"))},
                    AtTop(kBackgroundScript + L"<namespace name=\"you.today\">\n<action@/>\n</namespace>")});
    out->push_back({L"namespace", L"event", L"What the component tells other programs; the background script sends it as Events.<name>(text).",
                    {Must(W(L"name", L"Its name in camelCase: a letter, then letters, digits and _.", L"taskDone")),
                     Must(W(L"description", L"What it is for, at most 200 characters.", L"A task was ticked"))},
                    AtTop(kBackgroundScript + L"<namespace name=\"you.today\">\n<event@/>\n</namespace>")});
    out->push_back({L"fetch", L"header", L"A header the request sends; at most 8.",
                    {Must(W(L"name", L"The header's name.", L"Accept")), Must(W(L"value", L"Its value; it may hold {references}.", L"application/json"))},
                    AtTop(kBackgroundScript + L"<permissions>\n<http url=\"https://example.com/\" description=\"News\"/>\n</permissions>\n"
                                              L"<fetch id=\"news\" type=\"json\" url=\"https://example.com/\">\n<header@/>\n</fetch>")});
    const std::wstring arabic = L"<meta format=\"2\" name=\"T\" lang=\"zh-CN\"/>\n<strings lang=\"ar\">\n<string key=\"天\"@>days</string>\n</strings>\n<div>x</div>\n";
    out->push_back({L"strings", L"string", L"The words for one key: the plural form other between the tags, the others as attributes.",
                    {Must(W(L"key", L"The words as the component writes them, in the language <meta lang> names.", L"早上好")),
                     In(W(L"zero", L"The plural form for zero, in languages that have one.", L"no days"), arabic),
                     W(L"one", L"The plural form for one.", L"one day"), In(W(L"two", L"The plural form for two, in languages that have one.", L"two days"), arabic),
                     In(W(L"few", L"The plural form for a few, in languages that have one.", L"a few days"), arabic),
                     In(W(L"many", L"The plural form for many, in languages that have one.", L"many days"), arabic)},
                    L"<meta format=\"2\" name=\"T\" lang=\"zh-CN\"/>\n<strings lang=\"en\">\n<string@>Good morning</string>\n</strings>\n<div>x</div>\n"});
    // A <fetch> in <var> is a variable holding what it fetched: the top level's, its samples in <var>.
    ElementWord fetch = *std::find_if(out->begin(), out->end(), [](const ElementWord &e) { return e.section.empty() && e.name == L"fetch"; });
    fetch.section = L"var";
    fetch.about = L"A variable holding what it fetches, read by its id in the markup and the interface script.";
    auto inVar = [](std::wstring sample) {
        const size_t at = sample.find(L"<fetch");
        const size_t end = sample.find(L"/>", at);
        sample.replace(at, end + 2 - at, L"<var>\n" + sample.substr(at, end + 2 - at) + L"\n</var>");
        return sample;
    };
    fetch.sample = inVar(fetch.sample);
    for (AttributeWord &a : fetch.attributes)
        if (!a.sample.empty()) a.sample = inVar(a.sample);
    out->push_back(fetch);
}

std::vector<ElementWord> Build() {
    std::vector<ElementWord> out;
    AddTop(&out);
    AddMarkup(&out);
    AddSettings(&out);
    AddFeed(&out);
    AddStore(&out, L"store");
    AddStore(&out, L"var");
    AddDeclarations(&out);
    return out;
}

// --- Lua -------------------------------------------------------------------------------------------------

LuaWord Own(const wchar_t *name, const wchar_t *signature, const wchar_t *about, unsigned scripts = kBothScripts) {
    return {name, signature, about, scripts, false};
}

// Lua's own, as the scripts have it: Lua 5.4 trimmed (no io, debug or package, os only for the time).
std::vector<LuaWord> LuaOwn() {
    const struct {
        const wchar_t *name, *signature, *about;
    } kOwn[] = {
        {L"assert", L"assert(v, message)", L"Raises an error when v is false or nil; otherwise gives back its arguments."},
        {L"error", L"error(message, level)", L"Raises an error with message."},
        {L"ipairs", L"ipairs(t)", L"Goes through t[1], t[2] ... in a for loop, up to the first nil."},
        {L"pairs", L"pairs(t)", L"Goes through every key and value of t in a for loop, in no set order."},
        {L"next", L"next(t, key)", L"The key after key in t, and its value."},
        {L"pcall", L"pcall(f, ...)", L"Calls f in protected mode: true and its results, or false and the error."},
        {L"xpcall", L"xpcall(f, handler, ...)", L"As pcall, handler given the error."},
        {L"select", L"select(n, ...)", L"The arguments after the nth; select(\"#\", ...) counts them."},
        {L"type", L"type(v)", L"The type of v as a string: \"nil\", \"number\", \"string\", \"boolean\", \"table\", \"function\"..."},
        {L"tostring", L"tostring(v)", L"v as a string."},
        {L"tonumber", L"tonumber(v, base)", L"v as a number, or nil."},
        {L"rawequal", L"rawequal(a, b)", L"Whether a and b are equal, without metamethods."},
        {L"rawget", L"rawget(t, key)", L"t[key], without metamethods."},
        {L"rawset", L"rawset(t, key, value)", L"Sets t[key], without metamethods."},
        {L"rawlen", L"rawlen(v)", L"The length of a table or string, without metamethods."},
        {L"setmetatable", L"setmetatable(t, meta)", L"Gives t a metatable, and gives back t."},
        {L"getmetatable", L"getmetatable(v)", L"v's metatable."},
        {L"load", L"load(text, name, mode, env)", L"Compiles Lua text, never precompiled code, into a function."},
        {L"require", L"require(name)", L"Runs lib/<name>.lua of the component's folder once, and gives back what it returns."},
        {L"string", L"", L"Lua's string functions; a string's own methods are these: s:upper()."},
        {L"string.byte", L"string.byte(s, i, j)", L"The codes of characters i to j of s."},
        {L"string.char", L"string.char(...)", L"A string of the characters with these codes."},
        {L"string.find", L"string.find(s, pattern, init, plain)", L"Where pattern is first found in s: its start and end, and its captures."},
        {L"string.format", L"string.format(fmt, ...)", L"The arguments formatted as fmt says: %d %s %.2f and the like."},
        {L"string.gmatch", L"string.gmatch(s, pattern)", L"Goes through each match of pattern in s in a for loop."},
        {L"string.gsub", L"string.gsub(s, pattern, replacement, n)", L"s with matches of pattern replaced, and how many were."},
        {L"string.len", L"string.len(s)", L"How many bytes s has."},
        {L"string.lower", L"string.lower(s)", L"s in lowercase."},
        {L"string.match", L"string.match(s, pattern, init)", L"The captures of pattern's first match in s."},
        {L"string.rep", L"string.rep(s, n, sep)", L"s n times, apart by sep."},
        {L"string.reverse", L"string.reverse(s)", L"s backwards."},
        {L"string.sub", L"string.sub(s, i, j)", L"Bytes i to j of s."},
        {L"string.upper", L"string.upper(s)", L"s in uppercase."},
        {L"string.pack", L"string.pack(fmt, ...)", L"The values as binary, as fmt says."},
        {L"string.unpack", L"string.unpack(fmt, s, pos)", L"Values read from binary s, as fmt says."},
        {L"string.packsize", L"string.packsize(fmt)", L"How many bytes string.pack(fmt, ...) gives."},
        {L"table", L"", L"Lua's table functions."},
        {L"table.concat", L"table.concat(t, sep, i, j)", L"t[i] to t[j] joined into one string, apart by sep."},
        {L"table.insert", L"table.insert(t, pos, value)", L"Inserts value at pos, or at the end."},
        {L"table.move", L"table.move(a, f, e, t, b)", L"Moves a[f] to a[e] to b[t] onward."},
        {L"table.pack", L"table.pack(...)", L"The arguments in a table, with n their count."},
        {L"table.remove", L"table.remove(t, pos)", L"Takes out t[pos], or the last, and gives it back."},
        {L"table.sort", L"table.sort(t, less)", L"Sorts t in place, by less(a, b) when it is given."},
        {L"table.unpack", L"table.unpack(t, i, j)", L"t[i] to t[j] as separate values."},
        {L"math", L"", L"Lua's maths functions and constants."},
        {L"math.abs", L"math.abs(x)", L"x without its sign."},
        {L"math.ceil", L"math.ceil(x)", L"The smallest whole number not below x."},
        {L"math.floor", L"math.floor(x)", L"The largest whole number not above x."},
        {L"math.fmod", L"math.fmod(x, y)", L"The remainder of x divided by y, towards zero."},
        {L"math.modf", L"math.modf(x)", L"The whole and the fractional parts of x."},
        {L"math.max", L"math.max(x, ...)", L"The largest of the arguments."},
        {L"math.min", L"math.min(x, ...)", L"The smallest of the arguments."},
        {L"math.sqrt", L"math.sqrt(x)", L"The square root of x."},
        {L"math.exp", L"math.exp(x)", L"e to the power x."},
        {L"math.log", L"math.log(x, base)", L"The logarithm of x, natural or in base."},
        {L"math.sin", L"math.sin(x)", L"The sine of x, in radians."},
        {L"math.cos", L"math.cos(x)", L"The cosine of x, in radians."},
        {L"math.tan", L"math.tan(x)", L"The tangent of x, in radians."},
        {L"math.asin", L"math.asin(x)", L"The arc sine of x, in radians."},
        {L"math.acos", L"math.acos(x)", L"The arc cosine of x, in radians."},
        {L"math.atan", L"math.atan(y, x)", L"The arc tangent of y/x, in radians, in the right quadrant."},
        {L"math.deg", L"math.deg(x)", L"Radians x in degrees."},
        {L"math.rad", L"math.rad(x)", L"Degrees x in radians."},
        {L"math.random", L"math.random(m, n)", L"A random number: from 0 to 1, from 1 to m, or from m to n."},
        {L"math.randomseed", L"math.randomseed(x)", L"Starts the random numbers from x."},
        {L"math.tointeger", L"math.tointeger(x)", L"x as an integer, or nil."},
        {L"math.type", L"math.type(x)", L"\"integer\", \"float\", or nil for what is not a number."},
        {L"math.ult", L"math.ult(m, n)", L"Whether m is below n, read as unsigned integers."},
        {L"math.pi", L"", L"Pi."},
        {L"math.huge", L"", L"A number larger than any other."},
        {L"math.maxinteger", L"", L"The largest integer."},
        {L"math.mininteger", L"", L"The smallest integer."},
        {L"utf8", L"", L"Lua's UTF-8 functions."},
        {L"utf8.char", L"utf8.char(...)", L"A string of the characters with these code points."},
        {L"utf8.codes", L"utf8.codes(s)", L"Goes through the characters of s in a for loop: each byte position and code point."},
        {L"utf8.codepoint", L"utf8.codepoint(s, i, j)", L"The code points of the characters from byte i to byte j."},
        {L"utf8.len", L"utf8.len(s, i, j)", L"How many characters s has."},
        {L"utf8.offset", L"utf8.offset(s, n, i)", L"Where the nth character starts."},
        {L"utf8.charpattern", L"", L"The pattern that matches one UTF-8 character."},
        {L"coroutine", L"", L"Lua's coroutines."},
        {L"coroutine.create", L"coroutine.create(f)", L"A new coroutine running f."},
        {L"coroutine.resume", L"coroutine.resume(co, ...)", L"Runs co until it yields or ends."},
        {L"coroutine.yield", L"coroutine.yield(...)", L"Hands back to whoever resumed the running coroutine."},
        {L"coroutine.status", L"coroutine.status(co)", L"\"running\", \"suspended\", \"normal\" or \"dead\"."},
        {L"coroutine.wrap", L"coroutine.wrap(f)", L"A function that resumes a new coroutine running f each time it is called."},
        {L"coroutine.running", L"coroutine.running()", L"The running coroutine, and whether it is the main one."},
        {L"coroutine.isyieldable", L"coroutine.isyieldable()", L"Whether the running code may yield."},
        {L"coroutine.close", L"coroutine.close(co)", L"Closes a suspended or dead coroutine."},
        {L"os", L"", L"Only the time: os.time, os.date and os.clock."},
        {L"os.time", L"os.time(t)", L"Seconds since 1970, now or for the date in table t."},
        {L"os.date", L"os.date(format, time)", L"The local date and time as format says (\"%H:%M\"), or as a table with \"*t\"."},
        {L"os.clock", L"os.clock()", L"Seconds of processor time the script has used."},
        {L"_G", L"", L"The table of global variables."},
        {L"_VERSION", L"", L"\"Lua 5.4\"."},
    };
    std::vector<LuaWord> out;
    for (const auto &o : kOwn) out.push_back({o.name, o.signature, o.about, kBothScripts, true});
    return out;
}

std::vector<LuaWord> BuildLua() {
    std::vector<LuaWord> out = {
        Own(L"Store", L"", L"The component's data: reads and writes of the keys <store> declares."),
        Own(L"Feed", L"", L"The Component data page's data: reads and writes of the modules <feed> declares."),
        Own(L"Settings", L"", L"This placement's settings, read-only.", kInterface),
        Own(L"Private", L"", L"Data only the background script reads and writes, with no declaration.", kBackground),
        Own(L"Service", L"", L"In the interface script, calls of the background script: Service.name(...); Service.ready is true while it runs. In the background script, where its functions are written: function Service.name(..., caller)."),
        Own(L"Session", L"", L"state: \"locked\" or \"startup\"; user: the account name of the person who locked the computer."),
        Own(L"Battery", L"", L"The battery, read-only, as the markup reads it.", kInterface),
        Own(L"Power", L"", L"Power, read-only, as the markup reads it.", kInterface),
        Own(L"Media", L"", L"What plays, read-only, as the markup reads it; needs <media allow>.", kInterface),
        Own(L"System", L"", L"The system, read-only, as the markup reads it.", kInterface),
        Own(L"Network", L"", L"The network, read-only, as the markup reads it.", kInterface),
        Own(L"Keyboard", L"", L"The keyboard, read-only, as the markup reads it.", kInterface),
        Own(L"Wallpaper", L"", L"The wallpaper, read-only, as the markup reads it.", kInterface),
        Own(L"User", L"", L"The person who locked the computer, read-only; needs <user allow>.", kInterface),
        Own(L"Component", L"", L"The component's built-in methods, such as Component.nextPage().", kInterface),
        Own(L"Screen", L"", L"The lock screen's built-in methods: Screen.wake().", kInterface),
        Own(L"Locale", L"", L"The lock screen language and the region's ways: language, resolved, region, hour12, firstWeekday, units."),
        Own(L"t", L"t(key, args)", L"The component's words for key in the lock screen's language, args filling in {placeholders}."),
        Own(L"Time", L"", L"Time.at(zone) and Time.offset alone: for the local time, use os.date."),
        Own(L"Time.at", L"Time.at(zone)", L"The time in a time zone now, as the markup's Time reads it."),
        Own(L"Time.offset", L"", L"This computer's offset from UTC, in minutes."),
        Own(L"Fetch", L"", L"How each <fetch> went, by its id, read-only; in the background script, Fetch.<id>.of(instance) is what it fetched for a placement."),
        Own(L"Secret", L"", L"The tokens the person filled in, by id: Secret.<id>:read() gives the value (\"\" in the interface script)."),
        Own(L"Signals", L"", L"The <signal>s: Signals.<name>(value[, instance]) sends one to the interface script.", kBackground),
        Own(L"Events", L"", L"The <namespace>'s events: Events.<name>(text) sends one to other programs.", kBackground),
        Own(L"Instances", L"", L"The placements on the screens, each {id, theme, display, settings}.", kBackground),
        Own(L"onInstances", L"onInstances(fn)", L"fn(Instances) when the placements change: a theme changed, a display came or went.", kBackground),
        Own(L"onChange", L"onChange(fn)",
          L"In the interface script, fn(object) when data changes; in the background script, fn(object, keys, from) when someone else changes the Feed or the store."),
        Own(L"every", L"every(seconds, fn)", L"Calls fn every so many seconds, at least 1."),
        Own(L"after", L"after(seconds, fn)", L"Calls fn once after so many seconds, at least 1."),
        Own(L"onStop", L"onStop(fn)", L"fn() as the background script ends; it has 5 seconds.", kBackground),
        Own(L"fetch", L"fetch(url, options)", L"An HTTP request to an address <permissions> declares: the response, or nil and why.", kBackground),
        Own(L"ws", L"", L"WebSockets: ws.connect(url, options).", kBackground),
        Own(L"ws.connect", L"ws.connect(url, options)", L"A WebSocket to an address <permissions> declares.", kBackground),
        Own(L"json", L"", L"JSON: json.decode(text) and json.encode(value)."),
        Own(L"json.decode", L"json.decode(text)", L"JSON as Lua values; nil and why when it cannot be read."),
        Own(L"json.encode", L"json.encode(value)", L"A Lua value as JSON; nil and why when it cannot be written."),
        Own(L"xml", L"", L"XML: xml.decode(text)."),
        Own(L"xml.decode", L"xml.decode(text)", L"XML read into Lua values."),
        Own(L"rss", L"", L"Feeds: rss.decode(text)."),
        Own(L"rss.decode", L"rss.decode(text)", L"An RSS or Atom feed read into {title, link, items}."),
        Own(L"ics", L"", L"Calendars: ics.decode(text)."),
        Own(L"ics.decode", L"ics.decode(text)", L"An iCalendar file read into {name, events}."),
        Own(L"picture", L"picture(bytes, side)", L"An image's bytes made into a picture the markup shows, at most side pixels on its longer side.", kBackground),
        Own(L"print", L"print(...)", L"A line in the component's log."),
    };
    for (LuaWord &w : LuaOwn())
        if (w.name != L"print") out.push_back(std::move(w));
    return out;
}

}  // namespace

const std::vector<ElementWord> &Elements() {
    static const std::vector<ElementWord> words = Build();
    return words;
}

const ElementWord *FindWord(const std::wstring &section, const std::wstring &name) {
    const std::wstring in = section == L"properties" ? L"settings" : section;
    for (const ElementWord &e : Elements())
        if (e.section == in && e.name == name) return &e;
    return nullptr;
}

const AttributeWord *FindAttribute(const ElementWord &element, const std::wstring &name) {
    for (const AttributeWord &a : element.attributes)
        if (a.name == name) return &a;
    return nullptr;
}

const std::vector<LuaWord> &LuaWords() {
    static const std::vector<LuaWord> words = BuildLua();
    return words;
}

const LuaWord *FindLua(const std::wstring &name, unsigned script) {
    for (const LuaWord &w : LuaWords())
        if (w.name == name && (w.scripts & script)) return &w;
    return nullptr;
}

const std::vector<FunctionWord> &MarkupFunctions() {
    static const std::vector<FunctionWord> words = {
        {L"math.floor", L"math.floor(x)", L"The largest whole number not above x."},
        {L"math.ceil", L"math.ceil(x)", L"The smallest whole number not below x."},
        {L"math.abs", L"math.abs(x)", L"x without its sign."},
        {L"math.min", L"math.min(x, ...)", L"The smallest of the arguments."},
        {L"math.max", L"math.max(x, ...)", L"The largest of the arguments."},
        {L"math.sqrt", L"math.sqrt(x)", L"The square root of x."},
        {L"math.sin", L"math.sin(x)", L"The sine of x, in radians."},
        {L"math.cos", L"math.cos(x)", L"The cosine of x, in radians."},
        {L"math.atan", L"math.atan(y, x)", L"The arc tangent of y/x, in radians."},
        {L"round", L"round(x, places)", L"x rounded to a whole number, or to so many decimal places."},
        {L"clamp", L"clamp(x, lo, hi)", L"x kept between lo and hi."},
        {L"lerp", L"lerp(a, b, t)", L"The value t of the way from a to b."},
        {L"upper", L"upper(s)", L"s in uppercase."},
        {L"lower", L"lower(s)", L"s in lowercase."},
        {L"sub", L"sub(s, i, j)", L"Characters i to j of s."},
        {L"len", L"len(s)", L"How long s is."},
        {L"string.format", L"string.format(fmt, ...)", L"The arguments formatted as fmt says: %d %i %x %X %f %F %e %E %g %G %s %%."},
        {L"tostring", L"tostring(x)", L"x as a string."},
        {L"tonumber", L"tonumber(x)", L"x as a number, or nil."},
        {L"tween", L"tween(value, seconds)", L"Words that are this number count their way to each new value, over so many seconds."},
        {L"spring", L"spring(value, stiffness, damping)", L"Words that are this number spring to each new value."},
        {L"days", L"days(date)", L"Days from today to a date written YYYY-MM-DD: 0 on the day, negative once past, nil for what is not a date."},
        {L"t", L"t(key, args)", L"The component's words for key in the lock screen's language, args filling in {placeholders}."},
        {L"Time.at", L"Time.at(zone)", L"The time in a time zone now."},
        {L"Time.format", L"Time.format(pattern, language, zone)", L"The date and time written by a pattern such as \"MM.dd\" or \"d MMMM\". What is left out or nil follows the clock settings."},
    };
    return words;
}

const FunctionWord *FindFunction(const std::wstring &name) {
    for (const FunctionWord &f : MarkupFunctions())
        if (f.name == name) return &f;
    return nullptr;
}

std::vector<std::wstring> Parameters(const std::wstring &signature) {
    std::vector<std::wstring> out;
    const size_t open = signature.find(L'('), close = signature.rfind(L')');
    if (open == std::wstring::npos || close == std::wstring::npos || close <= open + 1) return out;
    std::wstring part;
    for (size_t i = open + 1; i < close; ++i) {
        if (signature[i] == L',') {
            out.push_back(part);
            part.clear();
        } else if (signature[i] != L' ' || !part.empty()) {
            part += signature[i];
        }
    }
    out.push_back(part);
    return out;
}

}  // namespace animelogon::lsp
