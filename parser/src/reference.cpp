// The references the component skill carries (skills/animelogon-components/reference): every
// attribute of format 1 components with the data their texts read, and the CSS format 2 components
// may be styled with. Each is generated from the reader it describes, and ctest holds the files in
// the repository to what is generated here (parser reference --check).
#include "checker.h"

#include <algorithm>
#include <map>

#include "animelogon/components.h"
#include "animelogon/css.h"
#include "animelogon/data.h"
#include "animelogon/package.h"
#include "animelogon/skin.h"
#include "animelogon/text.h"
#include "animelogon/theme.h"
#include "animelogon/xml.h"

namespace animelogon::checker {
namespace {
// What each attribute does, for the reference. A new attribute without a line here fails
// parser reference --check, so the reference cannot fall behind the reader.
const std::map<std::wstring, std::wstring> kAbout = {
    {L"panel.label", L"The panel's name in the AnimeLogon app's list of parts. Not shown on the lock screen."},
    {L"panel.anchor", L"Where on the display the panel is placed."},
    {L"panel.size", L"The panel's em: the size of its text, in percent of the display's height. Every length "
                    L"in em within the panel follows it."},
    {L"panel.margin", L"Distance from the display edges the anchor is next to, in percent of the display's "
                      L"shorter side."},
    {L"panel.offset-x", L"Moves the panel right, or left when negative, in percent of the display's width."},
    {L"panel.offset-y", L"Moves the panel down, or up when negative, in percent of the display's height."},
    {L"panel.align", L"How the panel's lines line up with each other. `auto` follows the anchor's column."},
    {L"panel.when", L"Draws the panel only while the condition holds."},
    {L"panel.until", L"The date the `until.*` data counts down to."},
    {L"panel.enter", L"How the panel comes in when the lock screen appears: fades in, rises 0.35 em while "
                     L"fading in, grows from 90% while fading in, or appears at once."},
    {L"panel.enter-delay", L"Seconds after the wallpaper appears before the panel comes in."},
    {L"panel.enter-duration", L"Seconds the panel takes to come in."},
    {L"panel.opacity", L"Opacity of everything the panel draws."},
    {L"line.label", L"A name for the author's own reference. Nothing shows it."},
    {L"line.gap", L"Distance from the previous line's baseline to the top of this line's ink, in em."},
    {L"line.when", L"Draws the line only while the condition holds."},
    {L"line.show", L"`false` leaves the line out, as if it were not written. Usually bound to a toggle."},
    {L"text.label", L"The text's name in the AnimeLogon app's list of parts. Without one, the AnimeLogon app "
                    L"names it after the data it shows."},
    {L"text.value", L"What the text shows: words, and data names in braces, such as `{battery.percent}%`."},
    {L"text.when", L"Draws the text only while the condition holds."},
    {L"text.font", L"A font family. Empty, or a font the PC lacks: Segoe UI Variable Display, or Segoe UI. "
                   L"Only fonts installed for all users are available to the lock screen. A font file imported in "
                   L"the AnimeLogon app is named by the SHA-256 of its bytes, in lowercase hex, in place of a family."},
    {L"text.size", L"Size relative to the panel's em."},
    {L"text.weight", L"Font weight. The nearest weight the font has is used."},
    {L"text.style", L"Upright or italic."},
    {L"text.color", L"Text colour."},
    {L"text.opacity", L"Text opacity."},
    {L"text.tracking", L"Extra space between characters, in em of this text's own size."},
    {L"text.space", L"Space before this item on its line, in em. Ignored for the first item drawn on the line."},
    {L"text.case", L"Upper or lower case for Latin letters."},
    {L"text.hang", L"`true` keeps the text beside the others but out of the alignment of the panel's lines, as "
                   L"the clock's AM/PM. The AnimeLogon app offers this choice only on texts that write `hang`."},
    {L"text.show", L"`false` leaves the text out; it takes no room. Usually bound to a toggle."},
    {L"text.rise", L"Raises the text above the line's baseline, or lowers it when negative, in em."},
    {L"text.max", L"The widest the text may be, in em; longer text ends in an ellipsis. 0: no limit."},
    {L"text.figures", L"`tabular` gives every digit the same width, so changing numbers keep their width."},
    {L"bar.label", L"The bar's name in the AnimeLogon app's list of parts."},
    {L"bar.value", L"The fraction from 0 to 1 the bar shows: one data name in braces."},
    {L"bar.when", L"Draws the bar only while the condition holds."},
    {L"bar.length", L"Length in em."},
    {L"bar.thickness", L"Thickness in em."},
    {L"bar.radius", L"Corner radius as a share of the thickness: 0 square, 0.5 fully round ends."},
    {L"bar.color", L"Colour of the filled part."},
    {L"bar.opacity", L"Opacity of the filled part."},
    {L"bar.track", L"Colour of the part not yet filled."},
    {L"bar.track-opacity", L"Opacity of the part not yet filled. 0 hides it."},
    {L"bar.space", L"Space before the bar on its line, in em. Ignored for the first item drawn on the line."},
    {L"bar.show", L"`false` leaves the bar out; it takes no room."},
    {L"spectrum.label", L"The spectrum's name in the AnimeLogon app's list of parts."},
    {L"spectrum.when", L"Draws the spectrum only while the condition holds."},
    {L"spectrum.mode", L"Bars, a line through the bands' tops, or the area under that line."},
    {L"spectrum.direction", L"Which way the bands reach: up, down, or both ways from the middle."},
    {L"spectrum.bass", L"Where the low frequencies are: left, right, or in the middle with the treble at both ends."},
    {L"spectrum.length", L"Width in em. A spectrum set wider than its display is drawn as wide as the display, at its own height."},
    {L"spectrum.height", L"How far a band can reach, in em."},
    {L"spectrum.bands", L"Number of frequency bands."},
    {L"spectrum.gap", L"Space between bars, as a share of each band's width."},
    {L"spectrum.radius", L"Corner radius of a bar, as a share of its width: 0 square, 0.5 fully round."},
    {L"spectrum.stroke", L"Width of the line, in em (`line` and `area`)."},
    {L"spectrum.floor", L"Height of a band at rest, as a share of `height`."},
    {L"spectrum.colors", L"The colours along the gradient. One colour is a plain colour."},
    {L"spectrum.flow", L"Seconds for the colours to slide along the gradient and back. 0: still."},
    {L"spectrum.gradient", L"Left to right, from where the bands start to where they reach, or each bar in the "
                           L"colour its height reads off the gradient."},
    {L"spectrum.opacity", L"Opacity of the spectrum."},
    {L"spectrum.idle-opacity", L"Opacity while nothing is heard, times `opacity`. 0 hides the spectrum in silence."},
    {L"spectrum.peak", L"Opacity of a mark held briefly above each bar, times `opacity`. 0: no marks."},
    {L"spectrum.sensitivity", L"Higher values make quiet sound reach higher."},
    {L"spectrum.smoothing", L"Higher values make the bands rise and fall more slowly."},
    {L"spectrum.low", L"Lowest frequency shown, in Hz."},
    {L"spectrum.high", L"Highest frequency shown, in Hz. Below 1.5 times `low`, it is taken as twice `low`."},
    {L"spectrum.space", L"Space before the spectrum on its line, in em. Ignored for the first item drawn on the line."},
    {L"spectrum.show", L"`false` leaves the spectrum out; it takes no room."},
    {L"shadow.label", L"The shadow's name in the AnimeLogon app's list of parts."},
    {L"shadow.blur", L"Blur radius in em."},
    {L"shadow.opacity", L"Shadow opacity. 0 draws no shadow."},
    {L"shadow.x", L"Moves the shadow right, or left when negative, in em."},
    {L"shadow.y", L"Moves the shadow down, or up when negative, in em."},
    {L"shadow.color", L"Shadow colour."},
    {L"backdrop.label", L"The backdrop's name in the AnimeLogon app's list of parts."},
    {L"backdrop.opacity", L"Opacity of what is drawn behind the panel's ink. 0 draws nothing."},
    {L"backdrop.color", L"Backdrop colour."},
    {L"backdrop.shape", L"A soft glow that fades out around the ink, or a plate with rounded corners."},
    {L"backdrop.radius", L"Corner radius of a plate, in em."},
    {L"backdrop.padding-x", L"Space from the ink to a plate's left and right edges, in em."},
    {L"backdrop.padding-y", L"Space from the ink to a plate's top and bottom edges, in em."},
};

// What each data name gives, for the reference; a new name without a line here fails
// parser reference --check.
const std::map<std::wstring, std::wstring> kData = {
    {L"time", L"The time in the regional format, in 12 or 24 hours as AnimeLogon's clock settings say, without "
              L"the AM/PM marker."},
    {L"ampm", L"The AM/PM marker while the time is in 12 hours and the marker is on; otherwise empty."},
    {L"date", L"The date in the clock settings' date style: the weekday and date without the year, or the long "
              L"date."},
    {L"date.long", L"The regional format's long date."},
    {L"weekday", L"The day of the week."},
    {L"month", L"The name of the month."},
    {L"day", L"The day of the month."},
    {L"year", L"The year."},
    {L"battery.percent", L"The charge, 0 to 100, without a percent sign. Empty without a battery."},
    {L"battery.remaining", L"Time left on the battery as h:mm, while discharging and Windows has an estimate."},
    {L"battery.remaining.long", L"The same in words, such as 3 hr 25 min."},
    {L"battery.status", L"\"Charging\" or \"Plugged in\" while on mains power; empty on battery or without one."},
    {L"battery.glyph", L"A battery icon for the charge and whether it charges. Draw it with "
                       L"`font=\"Segoe Fluent Icons\"`."},
    {L"battery.level", L"The charge as a fraction, for a bar."},
    {L"battery.state", L"`plugged` is on mains power and not charging: full, or held by a charge limit."},
    {L"power.source", L"`mains` is plugged in, or a PC without a battery; `none`: Windows cannot tell."},
    {L"power.status", L"\"AC power\" or \"On battery\"; empty when Windows cannot tell."},
    {L"media.title", L"The title of what plays in the signed-in user's session."},
    {L"media.artist", L"Its artist."},
    {L"media.album", L"Its album."},
    {L"media.app", L"The app playing it."},
    {L"media.position", L"How far it has played, m:ss or h:mm:ss."},
    {L"media.duration", L"Its length, m:ss or h:mm:ss. Empty when unknown."},
    {L"media.glyph", L"A solid play or pause icon. Draw it with `font=\"Segoe Fluent Icons\"`."},
    {L"media.status", L"\"Playing\", \"Paused\" or \"Not playing\". The only media data with a value while nothing "
                      L"plays."},
    {L"media.progress", L"How far it has played, as a fraction of its length, for a bar."},
    {L"media.state", L"Whether something plays."},
    {L"until.days", L"Days from today to the panel's `until` date, while it is ahead."},
    {L"until.prefix", L"The word before the number, in the clock's language (\"还有\", \"あと\"; nothing in English), "
                      L"while the date is ahead."},
    {L"until.unit", L"The word after the number (\"days\", \"day\"), while the date is ahead."},
    {L"until.today", L"\"Today\", on the date itself."},
    {L"until.state", L"Where the panel's `until` date is: `none` when the panel has none."},
};


// --- the reference ---------------------------------------------------------------------------

std::wstring Number(double v) { return Format(L"%g", v); }

std::wstring Codes(const std::vector<std::wstring> &words) {
    std::wstring out;
    for (const std::wstring &w : words) out += (out.empty() ? L"`" : L" `") + w + L"`";
    return out;
}

std::wstring ValueText(const skin::AttributeInfo &a) {
    if (a.type == L"number") return L"number, " + Number(a.min) + L" to " + Number(a.max);
    if (a.type == L"count") return L"whole number, " + Number(a.min) + L" to " + Number(a.max);
    if (a.type == L"words") return Codes(a.words);
    if (a.type == L"weight") return L"1 to 999, or " + Codes(a.words);
    if (a.type == L"color") return L"`#RRGGBB` or `#RRGGBBAA`";
    if (a.type == L"colors") return L"[colour stops](component-format.md#colour-stops)";
    if (a.type == L"font") return L"font family, or empty";
    if (a.type == L"label") return Format(L"1 to %zu characters", skin::kMaxLabel);
    if (a.type == L"template") return Format(L"words and `{data}`, up to %zu characters", skin::kMaxTemplate);
    if (a.type == L"condition") return L"[condition](component-format.md#conditions)";
    if (a.type == L"date") return L"`YYYY-MM-DD`";
    if (a.type == L"fraction") {
        std::vector<std::wstring> names;
        for (const data::Variable &v : data::Variables())
            if (v.kind == data::Kind::Fraction) names.push_back(std::wstring(L"{") + v.name + L"}");
        return Codes(names);
    }
    return a.type;
}

// The reference, or false with `missing` naming what has no description.
bool MakeAttributeReference(std::wstring *out, std::vector<std::wstring> *missing) {
    std::wstring s;
    s += L"<!-- Generated by the parser (parser/src/reference.cpp) from the component reader. Do not edit: after\n"
         L"     changing common/src/skin.cpp or common/src/data.cpp, build and run\n"
         L"     parser reference skills/animelogon-components/reference/attributes.md -->\n\n";
    s += L"# Component attributes\n\n";
    s += L"Every attribute each element of a component takes, with the values AnimeLogon accepts for it. "
         L"Any attribute other than `label` may instead be `$id`, the value of one of the component's "
         L"settings (see [component-format.md](component-format.md)).\n\n";
    s += L"- **Default**: the value when the attribute is not written.\n";
    s += L"- **Adjustable**: whether the AnimeLogon app lets the user adjust it on this element alone, and a "
         L"theme can set it with an adjustment key such as `p1.l1.t1.weight`.\n";
    s += L"- **em**: the panel's `size`. A text of `size=\"0.5\"` is half the panel's em.\n";

    std::wstring element;
    for (const skin::AttributeInfo &a : skin::Attributes()) {
        if (a.element != element) {
            element = a.element;
            s += L"\n## `<" + element + L">`\n\n";
            s += L"| Attribute | Value | Default | Adjustable | Description |\n";
            s += L"|---|---|---|---|---|\n";
        }
        const auto about = kAbout.find(a.element + L"." + a.name);
        if (about == kAbout.end()) missing->push_back(L"attribute " + a.element + L"." + a.name);
        s += L"| `" + a.name + L"` | " + ValueText(a) + L" | " + (a.fallback.empty() ? L"—" : L"`" + a.fallback + L"`") +
             L" | " + (a.adjustable ? L"yes" : L"no") + L" | " + (about == kAbout.end() ? L"" : about->second) + L" |\n";
    }

    s += L"\n## Data\n\n";
    s += L"Names a text's `value` can hold in braces (`text`), a bar's `value` (`fraction`), and a condition "
         L"(any kind; only a `state` can be compared with `=` and `!=`). Words are in the language of the "
         L"clock settings: Chinese, Japanese or English.\n\n";
    s += L"| Name | Kind | Values | Description |\n";
    s += L"|---|---|---|---|\n";
    for (const data::Variable &v : data::Variables()) {
        const wchar_t *kind = v.kind == data::Kind::Text ? L"text" : v.kind == data::Kind::Fraction ? L"fraction" : L"state";
        const auto about = kData.find(v.name);
        if (about == kData.end()) missing->push_back(std::wstring(L"data ") + v.name);
        s += std::wstring(L"| `") + v.name + L"` | " + kind + L" | " + (v.states.empty() ? L"—" : Codes(v.states)) + L" | " +
             (about == kData.end() ? L"" : about->second) + L" |\n";
    }

    const xml::Limits xmlLimits;
    s += L"\n## Limits\n\n";
    s += L"| What | At most |\n";
    s += L"|---|---|\n";
    s += Format(L"| Component file | %zu KB, UTF-8 |\n", xmlLimits.bytes / 1024);
    s += Format(L"| Elements in the file | %zu |\n", xmlLimits.elements);
    s += Format(L"| Nesting | %d levels: `<component>` `<panel>` `<line>` `<text>` |\n", xmlLimits.depth);
    s += Format(L"| Attributes on one element | %zu |\n", xmlLimits.attributes);
    s += Format(L"| Characters in one attribute value | %zu |\n", xmlLimits.value);
    s += Format(L"| Settings | %zu |\n", skin::kMaxSettings);
    s += Format(L"| Options of one `<choice>` | %zu |\n", skin::kMaxOptions);
    s += Format(L"| Characters in a setting id | %zu |\n", skin::kMaxSettingId);
    s += Format(L"| Characters in a `name`, `author` or `label` | %zu |\n", skin::kMaxLabel);
    s += Format(L"| Characters in a `detail` | %zu |\n", skin::kMaxDetail);
    s += Format(L"| Panels | %zu |\n", skin::kMaxPanels);
    s += Format(L"| Lines in one panel | %zu |\n", skin::kMaxLines);
    s += Format(L"| Texts, bars and spectra in one line | %zu |\n", skin::kMaxTexts);
    s += Format(L"| Shadows in one panel | %zu, and one backdrop |\n", skin::kMaxShadows);
    s += Format(L"| Components in one theme, hidden ones included | %zu |\n", theme::kMaxInstances);
    s += Format(L"| `<set>` elements for one component in a theme | %zu |\n", theme::kMaxSets);
    s += Format(L"| Component files in one theme package | %zu |\n", package::kMaxComponents);
    *out = std::move(s);
    return missing->empty();
}

// --- the CSS reference ----------------------------------------------------------------------


// The part of the CSS reference each property is listed under. A property the style module
// takes that none names fails parser reference --css --check, so the reference cannot fall behind it.
const wchar_t *CssSection(const std::wstring &p) {
    auto starts = [&](const wchar_t *prefix) { return p.rfind(prefix, 0) == 0; };
    auto any = [&](std::initializer_list<const wchar_t *> names) {
        return std::any_of(names.begin(), names.end(), [&](const wchar_t *n) { return p == n; });
    };
    if (any({L"display", L"box-sizing", L"width", L"height", L"min-width", L"min-height", L"max-width", L"max-height", L"aspect-ratio",
             L"overflow", L"overflow-x", L"overflow-y", L"overflow-clip-margin", L"visibility"}) ||
        starts(L"margin") || starts(L"padding"))
        return L"Boxes";
    if (any({L"position", L"top", L"right", L"bottom", L"left", L"z-index"}) || starts(L"inset")) return L"Placing";
    if (starts(L"flex") || starts(L"justify-") || starts(L"align-") || starts(L"place-") ||
        any({L"row-gap", L"column-gap", L"gap", L"order"}))
        return L"Flex layout";
    if (starts(L"border")) return L"Borders and corners";
    if (starts(L"font") || starts(L"text-") || starts(L"-webkit-text-stroke") ||
        any({L"color", L"letter-spacing", L"word-spacing", L"line-height", L"white-space", L"word-break", L"overflow-wrap",
             L"paint-order", L"line-clamp", L"-webkit-line-clamp", L"vertical-align", L"-al-marquee-speed"}))
        return L"Words";
    if (starts(L"background") || p == L"-webkit-background-clip") return L"Backgrounds";
    if (any({L"box-shadow", L"opacity", L"filter", L"backdrop-filter", L"mix-blend-mode", L"isolation"})) return L"Effects";
    if (any({L"transform", L"translate", L"rotate", L"scale", L"transform-origin"})) return L"Transforms";
    if (starts(L"transition") || starts(L"animation")) return L"Motion";
    if (starts(L"object-") || starts(L"fill") || starts(L"stroke")) return L"Pictures and SVG";
    if (any({L"pointer-events", L"accent-color", L"appearance", L"-webkit-appearance", L"content"})) return L"Buttons, sliders and generated boxes";
    return nullptr;
}

// What a property does here beyond what CSS says, or which of its values are taken.
const std::map<std::wstring, std::wstring> kCssNotes = {
    {L"display", L"`block` `inline` `inline-block` `flex` `inline-flex` `none` `contents`. A panel and the items of a flex container are blocks. Grid is not supported yet."},
    {L"position", L"`static` `relative` `absolute`. A panel (a top-level `<div>`) is only `static` or `relative`: its anchor, margin and offsets place it."},
    {L"top", L"Not on a panel."},
    {L"right", L"Not on a panel."},
    {L"bottom", L"Not on a panel."},
    {L"left", L"Not on a panel."},
    {L"margin", L"Not on a panel: its margin attribute is the room between it and the display's edges."},
    {L"overflow", L"`visible` `hidden` `clip`."},
    {L"overflow-clip-margin", L"How far past its padding box `overflow: clip` lets what it holds paint."},
    {L"width", L"A panel is as wide as what it holds unless this says otherwise; one wider than the room between its margins is drawn smaller as a whole."},
    {L"font-family", L"A font installed on the computer or carried by the theme, such as a font setting's value."},
    {L"font-size", L"`1rem` is the panel's em, its `size` attribute in percent of the display's height."},
    {L"text-overflow", L"`clip` `ellipsis` `-al-marquee`: words wider than their box scroll round in it, pausing where they begin."},
    {L"-al-marquee-speed", L"How fast `-al-marquee` scrolls: a length a second."},
    {L"text-box", L"`trim-both cap alphabetic` sets a box from the top of its capitals to its baseline, as the built-in components do. Without it a line's box is as tall as in a browser."},
    {L"line-clamp", L"At most this many lines, the last cut short with an ellipsis."},
    {L"-webkit-text-stroke", L"An outline round the letters; with `paint-order: stroke` only its outer half shows."},
    {L"background-clip",
     L"`border-box` `padding-box` `content-box` `text`. With `text` the background fills the letters of the element's words and of the "
     L"elements it holds (not those placed with `position: absolute`), inside its border box, instead of its box. The words' colour "
     L"is painted over it, as in a browser: write `color: transparent` to see the background alone. It is painted as part of the "
     L"letters, so their `text-shadow` stays beneath it and an outline with `paint-order: stroke` outside it; a browser paints the "
     L"shadow over it. Words that scroll (`-al-marquee`) move through the background of the element they scroll in, and carry that of "
     L"an inline element with them."},
    {L"-webkit-background-clip", L"The same as `background-clip`."},
    {L"mix-blend-mode", L"On a panel, lays it over the wallpaper; inside one, over what the panel drew beneath it, at most 8 a panel."},
    {L"backdrop-filter", L"`blur()` and the other functions of `filter`, on what is under the box -- the wallpaper and the panels drawn before -- cut to its border box, every corner rounded as its top left one. With a translucent background over it, `blur()` and `saturate()` make acrylic."},
    {L"filter", L"`blur()` `brightness()` `contrast()` `grayscale()` `hue-rotate()` `invert()` `opacity()` `saturate()` `sepia()` `drop-shadow()`."},
    {L"transform", L"`translate()` `rotate()` `scale()` `skew()` `matrix()` and their one-axis forms, `perspective()`; applied right to left."},
    {L"transition", L"Eases a property's computed value when an expression or a state changes it."},
    {L"animation", L"Plays `@keyframes` written in the `<style>` sheet."},
    {L"accent-color", L"An `<input type=\"range\">`'s part played and knob."},
    {L"appearance", L"`none`: an `<input type=\"range\">` draws nothing, only where it is pressed, for boxes of its own to show it."},
    {L"pointer-events", L"`none`: a button or slider cannot be pressed."},
    {L"content", L"On `::before` and `::after`: words in quotes, or `none`."},
};

// The CSS reference, or false with `missing` naming what is in no section.
bool MakeCssReference(std::wstring *out, std::vector<std::wstring> *missing) {
    std::wstring s;
    s += L"<!-- Generated by the parser (parser/src/reference.cpp) from the style module. Do not edit: after\n"
         L"     changing common/src/css*.cpp, build and run\n"
         L"     parser reference --css skills/animelogon-components/reference/css.md -->\n\n";
    s += L"# CSS in format 2 components\n\n";
    s += L"What a format 2 component's markup may be styled with: in an element's `style` attribute, in "
         L"`style:<property>={...}` and `class:<name>={...}` directives, and in the `<style>` sheet. "
         L"See [format-2.md](format-2.md#markup-styles) for how they fit together.\n\n";
    s += L"## Values\n\n";
    s += L"- **Lengths**: `rem` (the panel's em: its `size` attribute in percent of the display's height), `em` "
         L"(the element's own font size), `px` (a sixteenth of a rem), `%`, `vw` `vh` `vmin` `vmax` (the display).\n";
    s += L"- **Functions**: `calc()` `min()` `max()` `clamp()`, `var()` with custom properties (`--name`), "
         L"`rgb()` `hsl()` `color-mix(in srgb, ...)`, `linear-gradient()` `radial-gradient()` `conic-gradient()`, "
         L"`cubic-bezier()` `steps()`.\n";
    s += L"- **Colours**: `#RGB` `#RGBA` `#RRGGBB` `#RRGGBBAA`, the CSS colour names, `transparent`, `currentColor`.\n";
    s += L"- `{...}` in a `style` attribute or a `style:` directive is an expression, its value written in; "
         L"the `<style>` sheet is written as it is, with no expressions.\n\n";
    s += L"## Selectors and rules\n\n";
    s += L"- Element names, `.class`, `#id`, `*`; descendant, `>`, `+` and `~` combinators; specificity and "
         L"inheritance as in CSS. No attribute selectors, nesting or `!important`. A selector chains at most " +
         std::to_wstring(css::kMaxCompounds) + L" compound selectors (`.a > p span` is three); a longer one is refused.\n";
    s += L"- `:first-child` `:last-child` `:only-child` `:nth-child()` `:nth-last-child()` `:not()`; `:hover` "
         L"`:active` `:focus` `:focus-visible` `:focus-within` on buttons and sliders, `:state(pending)` on a "
         L"button whose backend has not answered.\n";
    s += L"- `::before` and `::after`.\n";
    s += L"- `@keyframes`. Not `@media`, `@font-face` or `@import` (a font setting, or a font the theme carries; "
         L"`<import>`).\n";
    // The limits come from the style module's own constants, so this page changes with them.
    s += L"\n## Limits\n\n";
    s += L"- A value with its `var()` filled in holds at most " + std::to_wstring(css::kMaxFilled) +
         L" characters, and filling one value in replaces at most " + std::to_wstring(css::kMaxFills) +
         L" `var()`, those in the custom properties it reads included. Past either, the value is invalid when computed, as one "
         L"whose `var()` names no property: a property takes its inherited or initial value, a custom property has none.\n";
    s += L"- One `calc()`, `min()`, `max()` or `clamp()` nests at most " + std::to_wstring(css::kMaxCalcDepth) +
         L" deep, parentheses included, and holds at most " + std::to_wstring(css::kMaxCalcValues) +
         L" values; `color-mix()` nests at most " + std::to_wstring(css::kMaxMixDepth) +
         L" deep. A value past these is refused, as one that does not read.\n";
    s += L"- Working one length out takes at most " + std::to_wstring(css::kMaxCalcSteps) +
         L" steps, a step being a value or an operation in it. Only `em` gets a length there: where the font size is itself a "
         L"`min()`, `max()` or `clamp()` of what is known once laid out, each `em` holds all of it, so font sizes written as "
         L"several `em` of the one above (`font-size: calc(1em + 1em)`) double at every level. A value past it is invalid when "
         L"computed, and the property takes its inherited or initial value.\n";
    s += L"- Styling all the elements of one evaluation has a bound on its work (each selector tried at each element, each "
         L"element a combinator looks at, each declaration applied, custom properties and filled-in values all count). Once "
         L"it is reached, the sheet and the elements' own styles no longer apply, and the elements left have only what they "
         L"inherit and the default styles.\n";

    const std::vector<std::wstring> names = css::PropertyNames();
    const wchar_t *const order[] = {L"Boxes", L"Placing", L"Flex layout", L"Borders and corners", L"Words", L"Backgrounds", L"Effects",
                                    L"Transforms", L"Motion", L"Pictures and SVG", L"Buttons, sliders and generated boxes"};
    for (const std::wstring &n : names)
        if (!CssSection(n)) missing->push_back(L"property " + n);
    for (const wchar_t *section : order) {
        s += std::wstring(L"\n## ") + section + L"\n\n";
        s += L"| Property | Inherited | Eases | Notes |\n";
        s += L"|---|---|---|---|\n";
        for (const std::wstring &n : names) {
            const wchar_t *in = CssSection(n);
            if (!in || std::wstring(in) != section) continue;
            const auto note = kCssNotes.find(n);
            s += L"| `" + n + L"` | " + (css::IsInherited(n) ? L"yes" : L"no") + L" | " + (css::IsAnimatable(n) ? L"yes" : L"no") +
                 L" | " + (note == kCssNotes.end() ? L"" : note->second) + L" |\n";
        }
    }
    for (const auto &[name, note] : kCssNotes)
        if (std::find(names.begin(), names.end(), name) == names.end()) missing->push_back(L"note for " + name + L", which is no property");

    s += L"\n## Not supported\n\n";
    s += L"Written in a component, each of these is refused on its line with what to write instead.\n\n";
    s += L"| Property | Instead |\n";
    s += L"|---|---|\n";
    for (const auto &[name, why] : css::RefusedProperties()) s += L"| `" + name + L"` | " + why + L" |\n";
    *out = std::move(s);
    return missing->empty();
}

}  // namespace

bool AttributeReference(std::wstring *out, std::vector<std::wstring> *missing) { return MakeAttributeReference(out, missing); }
bool CssReference(std::wstring *out, std::vector<std::wstring> *missing) { return MakeCssReference(out, missing); }

}  // namespace animelogon::checker
