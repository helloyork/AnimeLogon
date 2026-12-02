// Checks AnimeLogon components and theme packages with the readers AnimeLogon itself uses, packs a
// theme package, and writes the attribute reference generated from the component reader.
// Not installed.
//
//   component_check <path>...
//       Checks each path: a component file (an .xml whose root element is <component>), a theme
//       package (.altheme), or a folder laid out as one (theme.xml, components\<name>.xml or
//       components\<name>.alcomp for a format 2 component, and
//       optionally one wallpaper.mp4, .png, .jpg or .webp, one music file, font files as
//       fonts\<sha256 of the file>.ttf, .otf or .ttc, and a preview.png). A package is checked
//       as the settings app's importer checks it, except that the wallpaper is not decoded; on top
//       of that, every value theme.xml sets must be one its component takes, since any other is
//       ignored when the theme is shown.
//       A format 2 component -- a component.alc, standing for its folder, or an .alcomp -- is
//       read as the importer reads it, every asset decoded as the import decodes it; what it reads
//       and what it may do are summarised.
//   component_check --pack <folder> <out.altheme>
//       Checks the folder as above and writes it as an .altheme (a zip of stored entries).
//   component_check --pack-component <folder> <out.alcomp>
//       Checks a format 2 component's folder (component.alc, assets\, lib\) and packs it.
//   component_check --builtin <id>
//   component_check --check-builtins
//       Prints a built-in component (clock, battery, media, countdown, spectrum) to start from.
//   component_check --write-reference <file>
//   component_check --check-reference <file>
//       Writes the attribute reference generated from skin::Attributes and data::Variables, or
//       checks that <file> is that reference, line endings aside.
//   component_check --write-css-reference <file>
//   component_check --check-css-reference <file>
//       The same for the CSS reference of format 2 components, generated from the style module.
//
// Exit codes: 0 all good, 1 something was refused or differs (and what is printed), 2 usage.
#include <windows.h>

#include <fcntl.h>
#include <io.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>

#include "animelogon/alc.h"
#include "animelogon/alcrender.h"
#include "animelogon/capabilities.h"
#include "animelogon/netallow.h"
#include "animelogon/luascan.h"
#include "animelogon/scriptcheck.h"
#include "animelogon/componentimages.h"
#include <iterator>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "animelogon/components.h"
#include "animelogon/css.h"
#include "animelogon/data.h"
#include "animelogon/files.h"
#include "animelogon/package.h"
#include "animelogon/sha256.h"
#include "animelogon/skin.h"
#include "animelogon/text.h"
#include "animelogon/theme.h"
#include "animelogon/xml.h"

#include "fonts.h"
#include "animelogon/lottiebake.h"

using namespace animelogon;
namespace fs = std::filesystem;

namespace {

// What each attribute does, for the reference. A new attribute without a line here fails
// --check-reference, so the reference cannot fall behind the reader.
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
// --check-reference.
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

void Print(const std::wstring &line) { std::fwprintf(stdout, L"%s\n", line.c_str()); }

bool ReadFile(const fs::path &path, size_t limit, std::string *out) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    out->assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return in.good() || in.eof() ? out->size() <= limit : false;
}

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
bool Reference(std::wstring *out, std::vector<std::wstring> *missing) {
    std::wstring s;
    s += L"<!-- Generated by tools/component_check from the component reader. Do not edit: after changing\n"
         L"     common/src/skin.cpp or common/src/data.cpp, build and run\n"
         L"     component_check --write-reference skills/animelogon-components/reference/attributes.md -->\n\n";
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
// takes that none names fails --check-css-reference, so the reference cannot fall behind it.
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
    if (starts(L"background")) return L"Backgrounds";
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
    {L"mix-blend-mode", L"On a panel, lays it over the wallpaper; inside one, over what the panel drew beneath it, at most 8 a panel."},
    {L"backdrop-filter", L"`blur()`: what is under the box, the wallpaper included."},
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
bool CssReference(std::wstring *out, std::vector<std::wstring> *missing) {
    std::wstring s;
    s += L"<!-- Generated by tools/component_check from the style module. Do not edit: after changing\n"
         L"     common/src/css*.cpp, build and run\n"
         L"     component_check --write-css-reference skills/animelogon-components/reference/css.md -->\n\n";
    s += L"# CSS in format 2 components\n\n";
    s += L"What a format 2 component's markup may be styled with: in an element's `style` attribute, in "
         L"`style:<property>={...}` and `class:<name>={...}` directives, and in the `<style>` sheet. "
         L"See [format-2.md](format-2.md#styles) for how they fit together.\n\n";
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
         L"inheritance as in CSS. No attribute selectors, nesting or `!important`.\n";
    s += L"- `:first-child` `:last-child` `:only-child` `:nth-child()` `:nth-last-child()` `:not()`; `:hover` "
         L"`:active` `:focus` `:focus-visible` `:focus-within` on buttons and sliders, `:state(pending)` on a "
         L"button whose backend has not answered.\n";
    s += L"- `::before` and `::after`.\n";
    s += L"- `@keyframes`. Not `@media`, `@font-face` or `@import` (a font setting, or a font the theme carries; "
         L"`<import>`).\n";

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

// A reference and the flag that writes it.
using Generator = bool (*)(std::wstring *, std::vector<std::wstring> *);

int WriteReference(const fs::path &file, Generator make) {
    std::wstring text;
    std::vector<std::wstring> missing;
    if (!make(&text, &missing)) {
        for (const std::wstring &m : missing) Print(L"no description for " + m + L" in tools/component_check.cpp");
        return 1;
    }
    std::wstring crlf;
    for (wchar_t c : text) crlf += c == L'\n' ? std::wstring(L"\r\n") : std::wstring(1, c);
    const std::string bytes = ToUtf8(crlf);
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out.write(bytes.data(), (std::streamsize)bytes.size());
    if (!out) {
        Print(L"cannot write " + file.wstring());
        return 1;
    }
    Print(L"wrote " + file.wstring());
    return 0;
}

int CheckReference(const fs::path &file, Generator make, const wchar_t *flag) {
    std::wstring text;
    std::vector<std::wstring> missing;
    const bool described = make(&text, &missing);
    for (const std::wstring &m : missing) Print(L"no description for " + m + L" in tools/component_check.cpp");
    std::string bytes;
    if (!ReadFile(file, 1 << 20, &bytes)) {
        Print(L"cannot read " + file.wstring());
        return 1;
    }
    std::wstring found;
    for (wchar_t c : FromUtf8(bytes))
        if (c != L'\r') found += c;
    if (!described) return 1;
    if (found != text) {
        Print(file.wstring() + L" is out of date: run component_check " + flag + L" " + file.wstring());
        return 1;
    }
    Print(file.wstring() + L": up to date");
    return 0;
}

// --- checking ------------------------------------------------------------------------------

// A theme package's entries, from an .altheme or a folder laid out as one.
struct Contents {
    std::map<std::string, std::string> xml;     // theme.xml and components/<name>.xml, by entry name
    std::map<std::string, std::vector<uint8_t>> packed;  // components/<name>.alcomp, by entry name
    std::map<std::string, fs::path> files;      // every entry, and where it is when it is a file on disk
    std::string wallpaper;                      // its entry name, if there is one
    std::string music;                          // likewise
    std::map<std::string, std::vector<uint8_t>> fonts;  // fonts/<sha256>.<format>, by entry name
};

bool FromFolder(const fs::path &folder, Contents *c, std::vector<std::wstring> *problems) {
    std::error_code ec;
    for (const fs::directory_entry &e : fs::directory_iterator(folder, ec)) {
        const std::wstring name = e.path().filename().wstring();
        if (e.is_directory()) {
            if (name != L"components" && name != L"fonts") {
                problems->push_back(name + L"\\ is not part of a theme package");
                continue;
            }
            for (const fs::directory_entry &f : fs::directory_iterator(e.path(), ec)) {
                if (f.is_directory()) problems->push_back(name + L"\\" + f.path().filename().wstring() + L"\\ is not part of a theme package");
                else c->files[ToUtf8(name + L"/" + f.path().filename().wstring())] = f.path();
            }
        } else {
            c->files[ToUtf8(name)] = e.path();
        }
    }
    if (ec) {
        problems->push_back(L"cannot read the folder: " + FromUtf8(ec.message()));
        return false;
    }
    for (const auto &[name, path] : c->files) {
        package::Kind kind = package::Kind::Theme;
        if (!package::Classify(name, &kind) || kind == package::Kind::Scene || kind == package::Kind::Asset) {
            problems->push_back(FromUtf8(name) + L" is not part of a theme package (names are lowercase: theme.xml, "
                                                 L"components/<name>.xml or .alcomp, wallpaper.<ext>, music.<ext>, "
                                                 L"fonts/<sha256>.<ttf|otf|ttc>, preview.png)");
            continue;
        }
        if (kind == package::Kind::Font) {
            std::string bytes;
            if (!ReadFile(path, (size_t)files::kMaxFontBytes, &bytes)) problems->push_back(FromUtf8(name) + L": cannot be read, or larger than 32 MB");
            else c->fonts[name] = std::vector<uint8_t>(bytes.begin(), bytes.end());
        }
        if (kind == package::Kind::Wallpaper) {
            if (!c->wallpaper.empty()) problems->push_back(L"more than one wallpaper file");
            c->wallpaper = name;
        }
        if (kind == package::Kind::Music) {
            if (!c->music.empty()) problems->push_back(L"more than one music file");
            c->music = name;
        }
        if (kind == package::Kind::Component && theme::IsPackageFormat2Ref(FromUtf8(name))) {
            std::string bytes;
            if (!ReadFile(path, package::kMaxPackedComponentBytes, &bytes)) problems->push_back(FromUtf8(name) + L": cannot be read, or too large");
            else c->packed[name] = std::vector<uint8_t>(bytes.begin(), bytes.end());
        } else if (kind == package::Kind::Theme || kind == package::Kind::Component) {
            std::string bytes;
            if (!ReadFile(path, package::kMaxXmlBytes, &bytes)) problems->push_back(FromUtf8(name) + L": cannot be read, or larger than 64 KB");
            else c->xml[name] = std::move(bytes);
        }
    }
    if (!c->files.count("theme.xml")) problems->push_back(L"theme.xml is missing");
    return problems->empty();
}

bool FromArchive(const fs::path &file, Contents *c, std::vector<std::wstring> *problems) {
    package::Reader reader;
    std::wstring why;
    if (!reader.Open(file.wstring(), &why)) {
        problems->push_back(why);
        if (reader.Compressed()) problems->push_back(L"an .altheme must be a zip of stored (uncompressed) entries: use component_check --pack");
        return false;
    }
    for (const package::Entry &e : reader.Entries()) {
        if (e.kind == package::Kind::Scene || e.kind == package::Kind::Asset) {
            problems->push_back(FromUtf8(e.name) + L" is not part of a theme package");
            continue;
        }
        c->files[e.name] = fs::path();
        if (e.kind == package::Kind::Wallpaper) c->wallpaper = e.name;
        if (e.kind == package::Kind::Music) c->music = e.name;
        if (e.kind == package::Kind::Font) {
            std::vector<uint8_t> bytes;
            if (!reader.Read(e, (size_t)files::kMaxFontBytes, &bytes, &why)) problems->push_back(FromUtf8(e.name) + L": " + why);
            else c->fonts[e.name] = std::move(bytes);
        }
        if (e.kind == package::Kind::Component && theme::IsPackageFormat2Ref(FromUtf8(e.name))) {
            std::vector<uint8_t> bytes;
            if (!reader.Read(e, package::kMaxPackedComponentBytes, &bytes, &why)) problems->push_back(FromUtf8(e.name) + L": " + why);
            else c->packed[e.name] = std::move(bytes);
        } else if (e.kind == package::Kind::Theme || e.kind == package::Kind::Component) {
            std::vector<uint8_t> bytes;
            if (!reader.Read(e, package::kMaxXmlBytes, &bytes, &why)) problems->push_back(FromUtf8(e.name) + L": " + why);
            else c->xml[e.name] = std::string(bytes.begin(), bytes.end());
        }
    }
    return problems->empty();
}

void CheckFormat2Files(const std::map<std::string, std::vector<uint8_t>> &files, std::vector<std::wstring> *problems,
                       std::vector<std::wstring> *notes, std::wstring *summary, std::shared_ptr<alc::Component> *out = nullptr);

// What staging::Package (config/src/staging.cpp) checks before it stages a package, the wallpaper
// itself aside, and then the values theme.xml sets against the components it places.
void CheckContents(const Contents &c, std::vector<std::wstring> *problems, std::vector<std::wstring> *notes,
                   std::wstring *summary) {
    const auto themeXml = c.xml.find("theme.xml");
    if (themeXml == c.xml.end()) return;
    theme::Theme t;
    std::wstring why;
    bool newer = false;
    if (!theme::Parse(themeXml->second, theme::Form::Package, &t, &why, &newer)) {
        problems->push_back(newer ? L"theme.xml: its format is newer than this version of AnimeLogon reads" : L"theme.xml: " + why);
        return;
    }
    if (t.wallpaper == L"wallpaper.alscene")
        notes->push_back(L"theme.xml names a scene wallpaper, which this version of AnimeLogon does not import");

    const bool namesWallpaper = theme::IsPackageWallpaperRef(t.wallpaper);
    if (namesWallpaper && c.wallpaper.empty()) problems->push_back(L"theme.xml names " + t.wallpaper + L", which is missing");
    if (namesWallpaper && !c.wallpaper.empty() && FromUtf8(c.wallpaper) != t.wallpaper)
        problems->push_back(L"the wallpaper is " + FromUtf8(c.wallpaper) + L" but theme.xml names " + t.wallpaper);
    if (!namesWallpaper && !c.wallpaper.empty())
        problems->push_back(FromUtf8(c.wallpaper) + L" is not used: theme.xml names the wallpaper \"" + t.wallpaper + L"\"");
    if (namesWallpaper) notes->push_back(t.wallpaper + L" is decoded only when AnimeLogon imports the package");
    const bool namesMusic = theme::IsPackageMusicRef(t.music);
    if (namesMusic && c.music.empty()) problems->push_back(L"theme.xml names " + t.music + L", which is missing");
    if (namesMusic && !c.music.empty() && FromUtf8(c.music) != t.music)
        problems->push_back(L"the music is " + FromUtf8(c.music) + L" but theme.xml names " + t.music);
    if (!namesMusic && !c.music.empty())
        problems->push_back(FromUtf8(c.music) + L" is not used: theme.xml names the music \"" + t.music + L"\"");
    if (namesMusic) notes->push_back(t.music + L" is decoded only when AnimeLogon imports the package (at most 20 minutes)");

    // Font files: each one a value of theme.xml's components names, holding the bytes its name says,
    // of the format its extension says, and read by DirectWrite. A font a value names that the
    // package leaves out is drawn in the default font on a PC whose library lacks it.
    std::set<std::wstring> namedFonts;
    for (const theme::Instance &i : t.components)
        for (const auto &[key, value] : i.sets)
            if (files::IsFileId(value)) namedFonts.insert(value);
    std::set<std::wstring> carried;
    for (const auto &[name, bytes] : c.fonts) {
        std::wstring id, format;
        package::IsFontEntry(name, &id, &format);
        carried.insert(id);
        if (!namedFonts.count(id)) problems->push_back(FromUtf8(name) + L" is not used: no value in theme.xml names " + id);
        if (Sha256Of(bytes.data(), bytes.size()) != id)
            problems->push_back(FromUtf8(name) + L": its name must be the SHA-256 of its bytes, " + Sha256Of(bytes.data(), bytes.size()));
        else if (files::FontFormat(bytes.data(), bytes.size()) != format)
            problems->push_back(FromUtf8(name) + L": it is not a ." + format + L" file");
        else if (const std::wstring family = fonts::FamilyOf(bytes.data(), bytes.size()); family.empty())
            problems->push_back(FromUtf8(name) + L": DirectWrite reads no font family from it");
        else
            notes->push_back(FromUtf8(name) + L" holds the font family " + family);
    }
    for (const std::wstring &id : namedFonts)
        if (!carried.count(id))
            notes->push_back(L"theme.xml names the font file " + id + L", which the package does not carry: a PC whose "
                             L"library lacks it draws that text in the default font");

    std::vector<std::wstring> named;
    for (const std::wstring &file : theme::PackageFiles(t))
        if (theme::IsPackageComponentRef(file)) named.push_back(file);
    for (const auto &[name, bytes] : c.xml)
        if (name != "theme.xml" && std::find(named.begin(), named.end(), FromUtf8(name)) == named.end())
            problems->push_back(FromUtf8(name) + L" is not used by theme.xml");
    for (const auto &[name, bytes] : c.packed)
        if (std::find(named.begin(), named.end(), FromUtf8(name)) == named.end())
            problems->push_back(FromUtf8(name) + L" is not used by theme.xml");
    std::map<std::wstring, skin::Skin> components;
    for (const std::wstring &file : named) {
        if (theme::IsPackageFormat2Ref(file)) {
            // Its own archive, checked as an .alcomp imported on its own would be.
            const auto packed = c.packed.find(ToUtf8(file));
            if (packed == c.packed.end()) {
                problems->push_back(L"theme.xml names " + file + L", which is missing");
                continue;
            }
            package::Reader inner;
            if (!inner.OpenBytes(packed->second, &why)) {
                problems->push_back(file + L": " + why);
                continue;
            }
            std::map<std::string, std::vector<uint8_t>> files;
            bool read = true;
            for (const package::Entry &e : inner.Entries()) {
                std::vector<uint8_t> bytes;
                if (!inner.Read(e, package::kMaxPartBytes, &bytes, &why)) {
                    problems->push_back(file + L": " + why);
                    read = false;
                    break;
                }
                files[e.name] = std::move(bytes);
            }
            if (!read) continue;
            std::vector<std::wstring> own, ownNotes;
            std::wstring ownSummary;
            std::shared_ptr<alc::Component> parsed;
            CheckFormat2Files(files, &own, &ownNotes, &ownSummary, &parsed);
            for (const std::wstring &p : own) problems->push_back(file + L": " + p);
            for (const std::wstring &n : ownNotes) notes->push_back(file + L": " + n);
            if (parsed && own.empty()) components[file] = skin::FromFormat2(parsed, L"");
            continue;
        }
        const auto found = c.xml.find(ToUtf8(file));
        if (found == c.xml.end()) {
            problems->push_back(L"theme.xml names " + file + L", which is missing");
            continue;
        }
        skin::Skin parsed;
        if (!skin::Parse(found->second, &parsed, &why)) problems->push_back(file + L": " + why);
        else components[file] = std::move(parsed);
    }

    for (const theme::Instance &i : t.components) {
        skin::Skin builtIn;
        const skin::Skin *s = BuiltInComponent(i.ref, &builtIn) ? &builtIn : nullptr;
        if (!s) {
            const auto found = components.find(i.ref);
            if (found == components.end()) continue;  // already reported
            s = &found->second;
        }
        // A built-in component's values under the keys AnimeLogon 1.0 kept them under are read under
        // its own, as the lock screen reads them.
        for (const auto &[key, value] : Migrated(i.ref, i.sets))
            if (!skin::Accepts(*s, key, value))
                problems->push_back(L"theme.xml: component \"" + i.id + L"\" sets " + key + L"=\"" + value + L"\", which " +
                                    i.ref + L" does not take (it would be ignored)");
    }
    *summary = Format(L"theme \"%s\", %zu component(s)", t.name.c_str(), t.components.size());
}

// A format 2 component's files by their names in an .alcomp: from the archive, or from the
// folder a component.alc is in (component.alc, assets/..., lib/<name>.lua).
bool Format2Files(const fs::path &path, std::map<std::string, std::vector<uint8_t>> *files, std::vector<std::wstring> *problems) {
    std::wstring why;
    if (_wcsicmp(path.extension().c_str(), L".alcomp") == 0) {
        package::Reader reader;
        if (!reader.Open(path.wstring(), &why)) {
            problems->push_back(why);
            if (reader.Compressed()) problems->push_back(L"an .alcomp must be a zip of stored entries: use component_check --pack-component");
            return false;
        }
        for (const package::Entry &e : reader.Entries()) {
            std::vector<uint8_t> bytes;
            if (!reader.Read(e, package::kMaxPartBytes, &bytes, &why)) return problems->push_back(why), false;
            (*files)[e.name] = std::move(bytes);
        }
        return true;
    }
    std::error_code ec;
    const fs::path folder = fs::is_directory(path, ec) ? path : fs::absolute(path, ec).parent_path();
    for (auto it = fs::recursive_directory_iterator(folder, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        if (!it->is_regular_file(ec)) continue;
        const std::wstring rel = fs::relative(it->path(), folder, ec).generic_wstring();
        std::string name;
        for (wchar_t c : rel) name.push_back(c >= 0x20 && c <= 0x7E ? (char)c : '?');
        package::Kind kind;
        if (!package::Classify(name, &kind) || (kind != package::Kind::Alc && kind != package::Kind::Part && kind != package::Kind::Preview))
            continue;  // the folder may hold notes and sources besides
        if (kind == package::Kind::Alc && !fs::is_directory(path, ec)) continue;  // the file given stands for it
        std::string bytes;
        if (!ReadFile(it->path(), package::kMaxPartBytes, &bytes)) return problems->push_back(FromUtf8(name) + L" cannot be read"), false;
        (*files)[name] = std::vector<uint8_t>(bytes.begin(), bytes.end());
    }
    if (!fs::is_directory(path, ec)) {
        std::string bytes;
        if (!ReadFile(path, alc::kMaxBytes, &bytes)) return problems->push_back(L"cannot be read, or larger than 512 KB"), false;
        files->insert_or_assign("component.alc", std::vector<uint8_t>(bytes.begin(), bytes.end()));
    }
    return true;
}

// Checks a format 2 component's files (by their names in an .alcomp) as the importer would,
// and says what it is; `out` (optional) receives it when it reads.
void CheckFormat2Files(const std::map<std::string, std::vector<uint8_t>> &files, std::vector<std::wstring> *problems,
                       std::vector<std::wstring> *notes, std::wstring *summary, std::shared_ptr<alc::Component> *out) {
    const auto alcFile = files.find("component.alc");
    if (alcFile == files.end()) return problems->push_back(L"there is no component.alc");
    auto c = std::make_shared<alc::Component>();
    std::wstring why;
    const alc::Imports imports = [&files](const std::wstring &name, std::string *utf8, std::wstring *said) {
        const auto it = files.find(ToUtf8(name));
        if (it == files.end()) {
            if (said) *said = L"there is no such file beside component.alc";
            return false;
        }
        utf8->assign(it->second.begin(), it->second.end());
        return true;
    };
    if (!alc::Parse(std::string_view((const char *)alcFile->second.data(), alcFile->second.size()), c.get(), &why, imports))
        return problems->push_back(L"component.alc: " + why);
    for (const auto &[name, bytes] : files)
        if (alc::IsImportName(FromUtf8(name)) && std::find(c->imports.begin(), c->imports.end(), FromUtf8(name)) == c->imports.end())
            problems->push_back(FromUtf8(name) + L" is beside component.alc, which does not import it: the import refuses it");
    size_t images = 0, sounds = 0;
    // A Lottie animation drawn here, as the import draws it in the sandboxed renderer.
    const LottieBaker lottie = [](const std::vector<uint8_t> &json, int side, Animation *into, std::wstring *problem) {
        scene::LottieFrames f;
        if (!scene::DrawLottie(json, side, &f, problem)) return false;
        into->frames = std::move(f.frames);
        into->delays = std::move(f.delays);
        into->segments = std::move(f.segments);
        return true;
    };
    std::map<std::wstring, Animation> decoded;  // the images, for what the markup plays of them
    for (const auto &[name, bytes] : files) {
        const std::wstring wide = FromUtf8(name);
        // A sound is decoded as it is imported, by Windows' own decoders, and must last no longer than
        // alc::kMaxSoundSeconds; here it is only counted.
        if (alc::IsSoundPath(wide)) {
            if (bytes.empty()) problems->push_back(wide + L" is empty");
            ++sounds;
            continue;
        }
        if (!alc::IsImagePath(wide)) continue;
        Animation a;
        if (!DecodeFrames(wide, bytes, &a, &why, lottie, LottieSide(alc::ImageShare(*c, wide)))) {
            problems->push_back(wide + L" " + why);
            continue;
        }
        ++images;
        if (a.frames.size() > 1) {
            int total = 0;
            for (int d : a.delays) total += d;
            notes->push_back(Format(L"%s plays %zu frames at %dx%d, %.2f seconds round", wide.c_str(), a.frames.size(),
                                    a.frames[0].width, a.frames[0].height, total / 1000.0));
            std::wstring parts;
            for (const alc::Segment &s : a.segments)
                parts += Format(L"%s\"%s\" (frames %zu to %zu)", parts.empty() ? L"" : L", ", s.name.c_str(), s.first, s.last);
            if (!parts.empty()) notes->push_back(wide + L" names the parts " + parts);
        } else if (alc::IsLottiePath(wide)) {
            notes->push_back(wide + L" is a Lottie animation shorter than a frame: it shows still");
        }
        decoded.emplace(wide, std::move(a));
    }
    // Images the markup names outright must be there; a name built from data is checked when drawn.
    // Sounds are always named outright.
    bool plays = false;
    std::function<void(const std::vector<alc::Node> &)> scan = [&](const std::vector<alc::Node> &nodes) {
        for (const alc::Node &n : nodes) {
            if (n.kind == alc::Node::Kind::Element && n.name == L"image")
                if (const alc::Attribute *src = n.Find(L"src"); src && src->kind == alc::Attribute::Kind::Literal &&
                                                                 !files.count(ToUtf8(src->literal)))
                    problems->push_back(L"<image src=\"" + src->literal + L"\"> names an asset that is not there");
            // A part named outright must be one the image has; a still image plays nothing.
            if (n.kind == alc::Node::Kind::Element && n.name == L"image")
                if (const alc::Attribute *src = n.Find(L"src"), *segment = n.Find(L"segment");
                    src && segment && src->kind == alc::Attribute::Kind::Literal && segment->kind == alc::Attribute::Kind::Literal)
                    if (const auto image = decoded.find(src->literal); image != decoded.end()) {
                        skin::Segment s;
                        skin::ParseSegment(segment->literal, &s);
                        const bool named = std::any_of(image->second.segments.begin(), image->second.segments.end(),
                                                       [&](const alc::Segment &p) { return p.name == s.name; });
                        if (image->second.frames.size() < 2)
                            notes->push_back(L"<image src=\"" + src->literal + L"\"> is a still image: its segment plays nothing");
                        else if (s.kind == skin::Segment::Kind::Name && !named)
                            problems->push_back(L"<image src=\"" + src->literal + L"\" segment=\"" + segment->literal +
                                                L"\">: the image has no part of that name");
                    }
            if (n.kind == alc::Node::Kind::Element && (n.name == L"sound" || n.name == L"button"))
                if (const alc::Attribute *a = n.Find(n.name == L"sound" ? L"src" : L"sound"); a && a->kind == alc::Attribute::Kind::Literal) {
                    plays = true;
                    if (!files.count(ToUtf8(a->literal)))
                        problems->push_back(L"<" + n.name + L" " + a->name + L"=\"" + a->literal + L"\"> names a sound that is not there");
                }
            scan(n.children);
            for (const auto &b : n.branches) scan(b);
            scan(n.otherwise);
        }
    };
    scan(c->markup);
    // Ready-made groups: by convention in <properties>, where every component's shadows and
    // reflections are found in the same place; and named by a panel's extend, without which
    // AnimeLogon draws nothing with them and only the component's own markup reads them.
    std::set<std::wstring> extended;
    std::function<void(const std::vector<alc::Node> &)> extends = [&](const std::vector<alc::Node> &nodes) {
        for (const alc::Node &n : nodes) {
            const bool panel = n.name == L"panel" || (c->html && n.name == L"div");
            if (const alc::Attribute *x = n.kind == alc::Node::Kind::Element && panel ? n.Find(L"extend") : nullptr) {
                std::wistringstream words(x->literal);
                for (std::wstring id; words >> id;) extended.insert(id);
            }
            extends(n.children);
            for (const auto &b : n.branches) extends(b);
            extends(n.otherwise);
        }
    };
    extends(c->markup);
    for (const alc::Group &g : c->groups) {
        if (g.preset == alc::Preset::None) continue;
        const std::wstring tag = L"<" + std::wstring(alc::PresetName(g.preset)) + (g.id != alc::PresetName(g.preset) ? L" id=\"" + g.id + L"\"" : L"") + L"/>";
        if (!g.properties && g.preset != alc::Preset::Animation)
            notes->push_back(tag + L" is outside <properties>: ready-made shadows, reflections and backdrops go in <properties> by convention, "
                                   L"so that they show under Properties as every component's do");
        if (!extended.count(g.id))
            notes->push_back(tag + L" is named by no panel's extend: AnimeLogon draws nothing with it, and only the component's markup reads it");
    }
    // The component library: its kind, and the picture it shows in place of drawing it.
    if (c->category.empty())
        notes->push_back(L"<meta> gives no category: the component library lists it under Other");
    else if (!IsComponentCategory(c->category))
        notes->push_back(L"category \"" + c->category + L"\" is not one this version knows (time, weather, media, tasks, system, "
                         L"text, picture, control): the component library lists it under Other");
    if (!c->preview.empty() && !decoded.count(c->preview))
        problems->push_back(L"<meta preview=\"" + c->preview + L"\"> names an image that is not there");
    const alc::Reads reads = alc::Instance(c, {}).reads();
    std::wstring what;
    auto add = [&](bool yes, const wchar_t *word) {
        if (yes) what += (what.empty() ? L"" : L", ") + std::wstring(word);
    };
    add(reads.seconds, L"seconds");
    add(reads.battery, L"the battery");
    add(reads.media, L"what is playing");
    add(reads.session, L"the session");
    add(reads.audio, L"the sound playing");
    add(reads.system, L"the volume and brightness");
    add(reads.machine, L"how busy the machine is");
    add(reads.network, L"the network");
    add(reads.keyboard, L"the keyboard");
    add(reads.store, L"its store");
    add(reads.cover, L"the cover of what is playing (Media.cover)");
    add(reads.picture, L"the signed-in person's account picture (User.picture)");
    add(reads.notifications, L"the signed-in person's notifications (Notifications.*)");
    add(reads.calendar, L"their next calendar event (Calendar.*)");
    add(reads.focus, L"Focus and Do not disturb (Focus.*)");
    *summary = Format(L"format 2 component \"%s\", %zu setting(s), %zu image(s)", c->name.c_str(), c->settings.size(), images);
    if (sounds) *summary += Format(L", %zu sound(s)", sounds);
    if (!what.empty()) *summary += L"; reads " + what;
    // What the AnimeLogon app lists before it is installed (capabilities.h), in English: one line each.
    static const std::map<std::string, std::wstring> kListed = {
        {"media", L"what is playing in the signed-in person's session"},
        {"cover", L"the cover of what is playing"},
        {"picture", L"the signed-in person's account picture"},
        {"notifications", L"the signed-in person's notifications"},
        {"calendar", L"the signed-in person's next calendar event"},
        {"focus", L"whether Focus or Do not disturb is on"},
        {"media_control", L"controls what is playing"},
        {"volume", L"changes the system volume"},
        {"brightness", L"changes the built-in display's brightness"},
        {"keys", L"takes keys"},
        {"sounds", L"plays sounds"},
        {"feed", L"data shared on the Feed page"},
        {"backend", L"runs a background script"},
        {"network", L"connects to the internet:"},
        {"network_lan", L"connects to the local network:"},
        {"network_feed", L"connects to an address the person fills in:"},
        {"secret", L"uses tokens the person fills in:"},
        {"call", L"may be called by any program in a signed-in session:"},
        {"events", L"sends events any program in a signed-in session can listen to:"},
        {"frontend", L"runs an interface script"},
    };
    std::wstring listed;
    for (const alc::Capability &cap : alc::CapabilitiesOf(*c)) {
        const auto about = kListed.find(cap.id);
        std::wstring line = about == kListed.end() ? FromUtf8(cap.id) : about->second;
        for (size_t i = 0; i < cap.details.size(); ++i) {
            // A detail is "<address>\t<words>" or "<key>\t<words>", or the author's words alone.
            std::wstring d = cap.details[i];
            const size_t tab = d.find(L'\t');
            d = tab != std::wstring::npos ? d.substr(0, tab) + L" (" + d.substr(tab + 1) + L")" : L"(" + d + L")";
            line += (i ? L", " : L" ") + d;
        }
        listed += (listed.empty() ? L"" : L"; ") + line;
    }
    if (!listed.empty()) notes->push_back(L"the install confirmation lists: " + listed);
    // Its scripts and modules compile, as the import requires; nothing runs here.
    std::vector<std::pair<std::wstring, std::string>> libs;
    for (const auto &[name, bytes] : files)
        if (name.compare(0, 4, "lib/") == 0) libs.emplace_back(FromUtf8(name), std::string(bytes.begin(), bytes.end()));
    if (!scriptcheck::Compiles(*c, libs, &why)) problems->push_back(why);
    if (c->backend) {
        notes->push_back(c->network.empty() ? L"it has a backend: it runs, sandboxed, while a lock screen or the start-up screen shows it, without network"
                                            : L"it has a backend: it runs, sandboxed, while a lock screen or the start-up screen shows it; on a "
                                              L"lock screen it may reach the addresses <permissions> declares (fetch, ws.connect), never on the "
                                              L"start-up screen");
        // Functions the markup calls that the script does not define, as far as reading it shows.
        const std::set<std::wstring> defined = scriptcheck::Defined(c->backend->source);
        for (const std::wstring &name : scriptcheck::Called(*c))
            if (!defined.count(name))
                notes->push_back(L"warning: the markup calls Service." + name + L", which the backend script does not seem to define (a call "
                                 L"of it answers \"undefined\")");
    }
    if (c->frontend) {
        notes->push_back(L"it has a frontend script: each placement's runs, sandboxed, while the lock screen or the start-up screen shows it");
        // Variables the markup reads that the script never seems to set: nil until it does. A local of
        // that name is the likeliest mistake, as the markup sees only the script's globals.
        const std::set<std::wstring> globals = luascan::Globals(c->frontend->source);
        const std::set<std::wstring> locals = luascan::Locals(c->frontend->source);
        for (const std::wstring &name : c->variables) {
            if (globals.count(name)) continue;
            if (locals.count(name))
                notes->push_back(L"warning: the markup reads " + name + L", which the frontend script declares local: the markup reads only "
                                 L"its globals, so it is always nil there");
            else
                notes->push_back(L"warning: the markup reads " + name + L", which the frontend script does not seem to set: it reads as nil "
                                 L"until the script sets it");
        }
        // The methods it may call beyond those that need nothing declared, as <permissions> declares;
        // and those it writes out that <permissions> does not declare, which fail where they run.
        std::wstring may;
        const std::set<std::wstring> calls = luascan::DottedCalls(c->frontend->source);
        for (const std::wstring &method : alc::MethodNames()) {
            std::wstring refused;
            const bool allowed = alc::MayCall(*c, method, &refused);
            if (allowed && c->permissions.Needs(method)) may += (may.empty() ? L"" : L", ") + method;
            if (!allowed && calls.count(method)) notes->push_back(L"warning: the frontend script calls " + method + L"(), which fails there: " + refused);
        }
        if (!may.empty()) notes->push_back(L"its frontend script may call " + may + L" (what <permissions> declares)");
    }
    if (!c->feed.empty()) {
        // What the person fills in on the Feed page, as the page lists it.
        static const wchar_t *const kKinds[] = {L"list", L"text", L"number", L"toggle", L"choice", L"date", L"time", L"place", L"status", L"note", L"secret", L"host"};
        std::wstring modules;
        size_t notesOnly = 0;
        for (const alc::FeedModule &m : c->feed) {
            if (m.kind == alc::ModuleKind::Note) {
                ++notesOnly;
                continue;
            }
            std::wstring one = m.id + L" (" + kKinds[(int)m.kind];
            if (m.kind == alc::ModuleKind::List) {
                std::wstring fields;
                for (const alc::FeedModule &f : m.fields) fields += (fields.empty() ? L"" : L", ") + f.id;
                one += L" of " + fields;
            }
            if (m.readonly || m.kind == alc::ModuleKind::Status) one += L", the component's to fill";
            modules += (modules.empty() ? L"" : L"; ") + one + L")";
        }
        notes->push_back(L"its data on the Feed page: " + (modules.empty() ? std::wstring(L"notes only") : modules) +
                         (notesOnly ? Format(L"; %zu note(s)", notesOnly) : L"") +
                         L". What is filled in there is shared by every person on the computer and shows on the start-up screen too");
    }
    // Keys the markup reads from the Feed and the Store that neither <feed> nor <store> declares:
    // nothing can write them, so they always read as nil.
    {
        std::set<std::wstring> read;  // as written: Feed.<id> or Store.<key>
        for (const expr::Expression &e : c->expressions)
            for (const std::wstring &path : e.paths())
                for (const wchar_t *root : {L"Feed.", L"Store."}) {
                    const size_t n = wcslen(root);
                    if (path.compare(0, n, root) == 0) read.insert(path.substr(0, path.find(L'.', n)));
                }
        for (const alc::Setting &s : c->settings)
            if (!s.from.empty()) read.insert(s.from.substr(0, s.from.find(L'.', 5)));
        for (const alc::FeedModule &m : c->feed) read.erase(L"Feed." + m.id);
        for (const alc::Entry &e : c->store) read.erase(L"Store." + e.id);
        for (const std::wstring &name : read)
            notes->push_back(L"the markup reads " + name + L", which neither <feed> nor <store> declares: it is always nil");
    }
    // The addresses it declares keep to the rules, public suffixes and all, as the import requires.
    if (!netallow::CheckComponent(*c, &why)) problems->push_back(why);
    if (!c->network.empty() && !alc::HasBackend(*c))
        notes->push_back(L"warning: it declares <http> or <websocket> addresses but has no backend or <fetch>: only a backend's fetch and "
                         L"ws.connect, and <fetch>, reach the network");
    // What it fetches, as AnimeLogon's own backend program fetches it.
    for (const alc::Source &src : c->sources) {
        static const wchar_t *const kKinds[] = {L"JSON", L"text", L"XML", L"an RSS or Atom feed", L"an iCalendar file", L"a picture"};
        const double every = src.every;
        const std::wstring often = every >= 86400 && std::fmod(every, 86400) == 0 ? Format(L"%gd", every / 86400)
                                   : every >= 3600 && std::fmod(every, 3600) == 0  ? Format(L"%gh", every / 3600)
                                                                                   : Format(L"%gm", every / 60);
        std::wstring line = L"its <fetch> " + src.id + L" fetches " + kKinds[(int)src.kind] + L" from " + src.url + L" every " + often +
                            L" while a person's lock screen is up (never on the start-up screen), read as " + src.id;
        if (alc::UsesSettings(src)) line += L", once for each different setting among the placements (each placement reads its own)";
        notes->push_back(line + L"; Fetch." + src.id + L" says when it was updated and checked, and why it failed");
    }
    // Its namespace, as a program that calls it needs to know it.
    for (const alc::Namespace::Action &a : c->space.actions)
        notes->push_back(L"`animelogon.exe call " + c->space.name + L" " + a.name + L" <text>` calls its backend's Service." + a.handler +
                         L" while it runs (on a lock screen or the start-up screen that shows it), and prints what it answers");
    for (const alc::Namespace::Event &e : c->space.events)
        notes->push_back(L"its backend may send Events." + e.name + L"(text), which `animelogon.exe listen " + c->space.name + L" " + e.name +
                         L"` prints");
    if (c->backend)
        for (const alc::Namespace::Action &a : c->space.actions)
            if (!scriptcheck::Defined(c->backend->source).count(a.handler))
                notes->push_back(L"warning: the action " + a.name + L" calls Service." + a.handler +
                                 L", which the backend script does not seem to define (a call of it fails with \"undefined\")");
    if (plays)
        notes->push_back(L"it plays sounds, heard only where the AnimeLogon app lets components make sound (off until switched on); "
                         L"each is decoded as it is imported and may last 10 seconds");
    if (!c->keys.empty()) {
        std::wstring keys;
        for (const alc::KeyTake &k : c->keys) keys += (keys.empty() ? L"" : L", ") + k.key;
        notes->push_back(L"it takes the key(s) " + keys +
                         L" on the lock screen: one key press in all each time the screen comes up goes to a component");
    }
    if (out) *out = c;
}

// The same for a component.alc (standing for its folder) or an .alcomp.
void CheckFormat2(const fs::path &path, std::vector<std::wstring> *problems, std::vector<std::wstring> *notes, std::wstring *summary) {
    std::map<std::string, std::vector<uint8_t>> files;
    if (!Format2Files(path, &files, problems)) return;
    CheckFormat2Files(files, problems, notes, summary);
}

int PackComponent(const fs::path &folder, const fs::path &out) {
    std::vector<std::wstring> problems, notes;
    std::wstring summary;
    CheckFormat2(folder / L"component.alc", &problems, &notes, &summary);
    for (const std::wstring &p : problems) Print(folder.wstring() + L": " + p);
    if (!problems.empty()) return 1;
    std::map<std::string, std::vector<uint8_t>> files;
    Format2Files(folder / L"component.alc", &files, &problems);
    std::vector<package::Item> items;
    for (auto &[name, bytes] : files) items.push_back({name, L"", std::move(bytes)});
    std::wstring why;
    if (!package::Write(items, out.wstring(), &why)) {
        Print(out.wstring() + L": " + why);
        return 1;
    }
    Print(out.wstring() + L": packed, " + summary);
    return 0;
}

bool CheckPath(const fs::path &path) {
    std::vector<std::wstring> problems, notes;
    std::wstring summary;
    std::error_code ec;
    const std::wstring shown = path.wstring();
    if (_wcsicmp(path.extension().c_str(), L".alc") == 0 || _wcsicmp(path.extension().c_str(), L".alcomp") == 0) {
        CheckFormat2(path, &problems, &notes, &summary);
    } else if (fs::is_directory(path, ec) || path.filename() == L"theme.xml") {
        // A theme.xml is checked with the folder it is in, as the package it belongs to.
        Contents c;
        const fs::path folder = fs::is_directory(path, ec) ? path : fs::absolute(path, ec).parent_path();
        if (FromFolder(folder, &c, &problems)) CheckContents(c, &problems, &notes, &summary);
    } else if (_wcsicmp(path.extension().c_str(), L".altheme") == 0) {
        Contents c;
        if (FromArchive(path, &c, &problems)) CheckContents(c, &problems, &notes, &summary);
    } else {
        std::string bytes;
        skin::Skin s;
        std::wstring why;
        if (!ReadFile(path, xml::Limits{}.bytes, &bytes)) problems.push_back(L"cannot be read, or larger than 64 KB");
        else if (!skin::Parse(bytes, &s, &why)) problems.push_back(why);
        else {
            size_t panels = 0;
            for (const xml::Element &e : s.document.children) panels += e.name == L"panel";
            summary = Format(L"component \"%s\", %zu setting(s), %zu panel(s)", s.name.c_str(), s.settings.size(), panels);
        }
    }
    for (const std::wstring &p : problems) Print(shown + L": " + p);
    for (const std::wstring &n : notes) Print(shown + L": note: " + n);
    if (problems.empty()) Print(shown + L": ok, " + summary);
    return problems.empty();
}

// The built-in components, each checked as a component.alc alone in a folder, and
// held to having nothing to note but what reading the person's data means: they are the starting points
// others copy (BuiltInSource).
int CheckBuiltIns() {
    bool ok = true;
    for (const std::wstring &id : BuiltInComponents()) {
        std::string source;
        if (!BuiltInSource(id, &source)) continue;
        std::error_code ec;
        const fs::path dir = fs::temp_directory_path(ec) / (L"animelogon-builtin-" + id + L"-" + std::to_wstring(GetCurrentProcessId()));
        fs::create_directories(dir, ec);
        std::ofstream(dir / L"component.alc", std::ios::binary).write(source.data(), (std::streamsize)source.size());
        std::vector<std::wstring> problems, notes;
        std::wstring summary;
        CheckFormat2(dir / L"component.alc", &problems, &notes, &summary);
        fs::remove_all(dir, ec);
        // What the install confirmation would list is said of any component that reads the person's
        // data, which a built-in one may need to (what is playing); anything else is to be fixed.
        size_t warnings = 0;
        for (const std::wstring &n : notes) {
            Print(id + L": note: " + n);
            warnings += n.rfind(L"the install confirmation lists", 0) != 0;
        }
        for (const std::wstring &p : problems) Print(id + L": " + p);
        if (problems.empty() && !warnings) Print(id + L": ok, " + summary);
        ok = ok && problems.empty() && !warnings;
    }
    return ok ? 0 : 1;
}

int Pack(const fs::path &folder, const fs::path &out) {
    std::vector<std::wstring> problems, notes;
    std::wstring summary;
    Contents c;
    if (FromFolder(folder, &c, &problems)) CheckContents(c, &problems, &notes, &summary);
    for (const std::wstring &p : problems) Print(folder.wstring() + L": " + p);
    if (!problems.empty()) return 1;
    std::vector<package::Item> items;
    for (const auto &[name, path] : c.files) items.push_back({name, path.wstring(), {}});
    std::wstring why;
    if (!package::Write(items, out.wstring(), &why)) {
        Print(out.wstring() + L": " + why);
        return 1;
    }
    Print(L"wrote " + out.wstring() + L", " + summary);
    return 0;
}

int Usage() {
    std::fwprintf(stderr, L"usage: component_check <component.xml | theme.altheme | package folder>...\n"
                          L"       component_check --pack <package folder> <out.altheme>\n"
                          L"       component_check --builtin clock|battery|media|countdown|spectrum\n"
                          L"       component_check --check-builtins\n"
                          L"       component_check --write-reference <file> | --check-reference <file>\n"
                          L"       component_check --write-css-reference <file> | --check-css-reference <file>\n");
    return 2;
}

}  // namespace

int wmain(int argc, wchar_t **argv) {
    _setmode(_fileno(stdout), _O_U8TEXT);
    _setmode(_fileno(stderr), _O_U8TEXT);
    if (argc < 2) return Usage();
    const std::wstring first = argv[1];
    if (first == L"--pack") return argc == 4 ? Pack(argv[2], argv[3]) : Usage();
    if (first == L"--pack-component") return argc == 4 ? PackComponent(argv[2], argv[3]) : Usage();
    if (first == L"--write-reference") return argc == 3 ? WriteReference(argv[2], Reference) : Usage();
    if (first == L"--check-reference") return argc == 3 ? CheckReference(argv[2], Reference, L"--write-reference") : Usage();
    if (first == L"--write-css-reference") return argc == 3 ? WriteReference(argv[2], CssReference) : Usage();
    if (first == L"--check-css-reference") return argc == 3 ? CheckReference(argv[2], CssReference, L"--write-css-reference") : Usage();
    if (first == L"--check-builtins") return argc == 2 ? CheckBuiltIns() : Usage();
    if (first == L"--builtin") {
        std::string source;
        if (argc != 3 || !BuiltInSource(argv[2], &source)) return Usage();
        std::fwprintf(stdout, L"%s", FromUtf8(source).c_str());
        return 0;
    }
    if (first.size() > 1 && first[0] == L'-') return Usage();
    bool ok = true;
    for (int i = 1; i < argc; ++i) ok = CheckPath(argv[i]) && ok;
    return ok ? 0 : 1;
}
