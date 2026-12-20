#include "alcgroups.h"

#include <algorithm>
#include <cmath>
#include <cwchar>

#include "animelogon/material.h"

namespace animelogon::alc {

namespace {

// The attributes of a ready-made group, read by name.
class Values {
public:
    explicit Values(const skin::Evaluated &attributes) : attributes_(attributes) {}
    const std::wstring *Find(const wchar_t *name) const {
        for (const auto &[n, v] : attributes_)
            if (n == name) return &v;
        return nullptr;
    }
    std::wstring Text(const wchar_t *name, const wchar_t *fallback = L"") const {
        const std::wstring *v = Find(name);
        return v ? *v : fallback;
    }
    double Number(const material::Amount &amount) const { return amount.field ? Number(amount.field, amount.value) : amount.value; }
    double Number(const wchar_t *name, double fallback = 0.0) const {
        const std::wstring *v = Find(name);
        if (!v) return fallback;
        wchar_t *end = nullptr;
        const double n = std::wcstod(v->c_str(), &end);
        return end != v->c_str() && std::isfinite(n) ? n : fallback;
    }
    bool On(const wchar_t *name) const {
        const std::wstring v = Text(name);
        return v == L"true" || v == L"on";
    }

private:
    const skin::Evaluated &attributes_;
};

// A number as CSS writes it.
std::wstring Css(double n) {
    wchar_t buffer[48];
    swprintf_s(buffer, L"%.6g", std::fabs(n) < 1e-6 ? 0.0 : n);
    return buffer;
}
std::wstring Rem(double n) { return Css(n) + L"rem"; }

// `color` at `share` of its own opacity, in whole percent.
std::wstring Faded(const std::wstring &color, double share) {
    return L"color-mix(in srgb, " + color + L" " + Css(std::round(std::clamp(share, 0.0, 1.0) * 100.0)) + L"%, transparent)";
}

// The colour `hex` at `opacity` of its own, as rgb().
std::wstring Rgb(const std::wstring &hex, double opacity) {
    uint32_t argb = 0;
    if (!skin::ColorValue(hex, &argb)) argb = 0xFF000000;
    const double a = std::clamp(opacity, 0.0, 1.0) * ((argb >> 24) / 255.0);
    wchar_t buffer[96];
    swprintf_s(buffer, L"rgb(%u %u %u / %.4f)", (argb >> 16) & 0xFF, (argb >> 8) & 0xFF, argb & 0xFF, a);
    return buffer;
}

// A <colors> value at `angle`, as the gradient CSS draws from it; one of a single colour is that colour.
std::wstring Linear(const std::wstring &colors, double angle) {
    const bool one = colors.find(L',') == std::wstring::npos;
    return L"linear-gradient(" + Css(angle) + L"deg, " + colors + (one ? L", " + colors : L"") + L")";
}

// What a material paints over the picture under it, as a background; a picture's colour, which is seen where the
// picture is not.
std::wstring Painted(const material::Paint &paint, const Values &v, const std::wstring &color) {
    if (paint.kind == material::Paint::Kind::Gradient) return Linear(v.Text(L"colors"), v.Number(L"angle", 135));
    const std::wstring own = paint.color ? std::wstring(paint.color) : color;
    return paint.strength.field ? Faded(own, v.Number(paint.strength)) : own;
}

void Give(std::vector<css::Declaration> *out, const wchar_t *property, std::wstring value) {
    out->push_back({property, std::move(value), 0, false});
}

// A box of `declarations` alone: no rule of the component's reaches it, and what it would inherit is the
// initial style's.
skin::Box Made(const wchar_t *tag, std::vector<css::Declaration> declarations) {
    skin::Box box;
    box.tag = tag;
    css::Element element;
    element.tag = tag;
    css::Sources sources;
    sources.presentation = std::move(declarations);
    box.style = css::Compute(element, css::Pseudo::None, sources, nullptr, false, 0);
    return box;
}

}  // namespace

std::vector<css::Declaration> TextStyleCss(const skin::Evaluated &attributes) {
    const Values v(attributes);
    std::vector<css::Declaration> out;
    if (std::wstring font = v.Text(L"font"); !font.empty()) {
        font.erase(std::remove_if(font.begin(), font.end(), [](wchar_t c) { return c == L'"' || c == L'\\'; }), font.end());
        Give(&out, L"font-family", L"\"" + font + L"\"");
    }
    if (v.Find(L"weight")) Give(&out, L"font-weight", Css(v.Number(L"weight", 400)));
    if (v.Find(L"size")) Give(&out, L"font-size", Rem(v.Number(L"size", 1)));
    if (v.Find(L"color")) Give(&out, L"color", v.Text(L"color"));
    if (v.Find(L"opacity")) Give(&out, L"opacity", Css(v.Number(L"opacity", 1)));
    if (v.Find(L"tracking")) Give(&out, L"letter-spacing", Css(v.Number(L"tracking")) + L"em");
    // Words raised or lowered are a box of their own in their line, so words that are neither say nothing.
    if (const double rise = v.Number(L"rise"); rise != 0.0) Give(&out, L"vertical-align", Rem(rise));
    if (const double max = v.Number(L"max"); max > 0.0) {
        Give(&out, L"max-width", Rem(max));
        Give(&out, L"overflow", L"clip");
        // The ink that leaves the box its words are measured by, such as the tail of a g, is not cut.
        Give(&out, L"overflow-clip-margin", L"0.4em");
        Give(&out, L"text-overflow", L"ellipsis");
        Give(&out, L"white-space", L"nowrap");
    }
    if (v.Find(L"figures")) Give(&out, L"font-variant-numeric", v.Text(L"figures") == L"tabular" ? L"tabular-nums" : L"normal");
    if (v.Find(L"style")) Give(&out, L"font-style", v.Text(L"style") == L"italic" ? L"italic" : L"normal");
    if (v.Find(L"case")) {
        const std::wstring letters = v.Text(L"case");
        Give(&out, L"text-transform", letters == L"upper" ? L"uppercase" : letters == L"lower" ? L"lowercase" : L"none");
    }
    return out;
}

bool CutsShort(const std::vector<css::Declaration> &textStyle) {
    return std::any_of(textStyle.begin(), textStyle.end(), [](const css::Declaration &d) { return d.property == L"max-width"; });
}

std::vector<css::Declaration> TextEffectsCss(const skin::Evaluated &attributes) {
    const Values v(attributes);
    std::vector<css::Declaration> out;
    if (const double outline = v.Number(L"outline"); outline > 0) {
        Give(&out, L"-webkit-text-stroke", std::to_wstring(outline * 2) + L"em " + Rgb(v.Text(L"outline-color", L"#000000"), v.Number(L"outline-opacity", 1)));
        Give(&out, L"paint-order", L"stroke fill");
    }
    if (const double glow = v.Number(L"glow"); glow > 0)
        Give(&out, L"text-shadow", L"0 0 " + std::to_wstring(glow) + L"em " + Rgb(v.Text(L"glow-color", L"#FFFFFF"), v.Number(L"glow-opacity", 0.8)));
    return out;
}

std::shared_ptr<const css::Gradient> TextEffectsGradient(const skin::Evaluated &attributes, bool *across) {
    const Values v(attributes);
    *across = v.Text(L"gradient-span") == L"panel";
    if (!v.On(L"gradient")) return nullptr;
    css::Style style = css::InitialStyle();
    const css::Declaration d{L"background-image", Linear(v.Text(L"gradient-colors"), v.Number(L"gradient-angle", 90)), 0, false};
    if (!css::Apply(&style, d, css::InitialStyle()) || style.backgroundImage.empty() || style.backgroundImage[0].kind != css::Image::Kind::Gradient)
        return nullptr;
    return std::make_shared<const css::Gradient>(style.backgroundImage[0].gradient);
}

BackdropBoxes MakeBackdrop(const skin::Evaluated &attributes, bool filled, double usual) {
    BackdropBoxes out;
    const Values v(attributes);
    const std::wstring fill = v.Text(L"fill", L"color"), color = v.Text(L"color", L"#000000"), reach = v.Text(L"glow-reach");
    const double opacity = v.Number(L"opacity"), blur = v.Number(L"blur"), outline = v.Number(L"outline"), drop = v.Number(L"drop");
    const material::Material &made = material::Of(fill);
    const bool picture = made.paint.kind == material::Paint::Kind::Picture;
    // Written without a fill, and of one colour: a blur makes a plate of a glow and shows however faint the
    // plate is, as before there were other materials.
    const bool before = !filled && &made == &material::Plain();
    out.itself = v.Text(L"around") == L"element";
    out.panels = before && outline <= 0 && drop <= 0 && reach.empty() && !v.Find(L"sheen");
    if (opacity <= 0 && !(before && blur > 0)) return out;

    const std::vector<css::Declaration> placed = {{L"position", L"absolute", 0, false}, {L"z-index", L"-1", 0, false}};
    if (v.Text(L"shape", L"glow") != L"plate" && !(before && blur > 0)) {
        // An ellipse that fades to nothing well before its edge, roughly a Gaussian, so that no ring shows.
        double up = 0.4, aside = 0.3, more = 1.5;
        if (!reach.empty()) swscanf_s(reach.c_str(), L"%lf %lf %lf", &up, &aside, &more);
        std::vector<css::Declaration> glow = placed;
        Give(&glow, L"opacity", Css(opacity));
        Give(&glow, L"inset", L"calc(" + Css(-up * 100) + L"% - " + Rem(more) + L") calc(" + Css(-aside * 100) + L"% - " + Rem(more) + L")");
        Give(&glow, L"background", L"radial-gradient(closest-side, " + color + L" 0%, " + Faded(color, 0.9) + L" 25%, " + Faded(color, 0.6) + L" 50%, " +
                                       Faded(color, 0.3) + L" 70%, " + Faded(color, 0.1) + L" 85%, transparent 100%)");
        out.behind.push_back(Made(L"::backdrop", std::move(glow)));
        out.behind.back().behind = true;
        return out;
    }

    // The plate: as far out from the element as the padding says.
    std::vector<css::Declaration> around = placed;
    if (out.itself) {
        Give(&around, L"inset", L"0");
    } else {
        Give(&around, L"inset", Rem(-v.Number(L"padding-y", 0.4)) + L" " + Rem(-v.Number(L"padding-x", 0.6)));
        Give(&around, L"border-radius", Rem(v.Number(L"radius", 0.35)));
    }
    if (!before) Give(&around, L"opacity", Css(opacity));

    // Its edge.
    const std::wstring edgeColor = v.Text(L"outline-color", L"#FFFFFF");
    const double edge = std::min(1.0, outline * made.edge);
    const bool lit = made.lit && edge > 0;
    std::vector<css::Declaration> edged;
    const double width = v.Number(L"outline-width", usual);
    if (edge > 0 && !lit) Give(&edged, L"border", Rem(width) + L" solid " + Faded(edgeColor, edge));
    out.bordered = out.itself && width == usual;

    std::vector<css::Declaration> plate = around;
    Give(&plate, L"background", before ? Faded(color, opacity) : Painted(made.paint, v, color));
    std::wstring shadows;
    if (const double glow = v.Number(L"outline-glow"); edge > 0 && glow > 0) shadows = L"0 0 " + Rem(glow) + L" " + Faded(edgeColor, edge);
    if (drop > 0) shadows += (shadows.empty() ? L"" : L", ") + (L"0 0.55vh 2.4vh " + Faded(L"#000000", drop));
    if (lit) {
        // As wide on all the glass of a display, as the bevel is: this many hundredths of its height, at the width
        // its outline has until the person says otherwise.
        const double wide = 0.1 * width / usual;
        const auto light = [&](double from, double soft, double strength) {
            const std::wstring at = Css(from) + L"vh ";
            shadows += (shadows.empty() ? L"" : L", ") + (L"inset " + at + at + Css(soft) + L"vh " + Faded(edgeColor, edge * strength));
        };
        light(wide, wide, 1.0);
        light(-wide, wide, 0.6);
        light(0, wide * 8, 0.25);  // what of it the bevel spreads
    }
    if (!shadows.empty()) Give(&plate, L"box-shadow", shadows);
    if (blur > 0 && made.through)
        Give(&plate, L"backdrop-filter", L"blur(" + Rem(blur * made.soft / 2) + L") saturate(" + Css(made.vivid ? v.Number(L"saturation", 1.6) : 1.0) + L")");
    if (picture) Give(&plate, L"overflow", L"hidden");
    else plate.insert(plate.end(), edged.begin(), edged.end());
    out.behind.push_back(Made(L"::backdrop", std::move(plate)));
    if (picture) {
        out.pictured = true;
        out.picture = v.Text(L"picture");
        if (!out.picture.empty()) out.picture = PictureValue(out.picture);
        // Larger than the plate by what its blur makes of its edges.
        const double soft = v.Number(L"picture-blur"), dim = v.Number(L"picture-dim", 1), over = soft * 2;
        std::vector<css::Declaration> shown;
        Give(&shown, L"position", L"absolute");
        Give(&shown, L"left", Rem(-over));
        Give(&shown, L"top", Rem(-over));
        Give(&shown, L"width", L"calc(100% + " + Rem(over * 2) + L")");
        Give(&shown, L"height", L"calc(100% + " + Rem(over * 2) + L")");
        Give(&shown, L"object-fit", L"cover");
        std::wstring filter;
        if (soft > 0) filter = L"blur(" + Rem(soft) + L")";
        if (dim < 1) filter += (filter.empty() ? L"" : L" ") + (L"brightness(" + Css(dim) + L")");
        if (!filter.empty()) Give(&shown, L"filter", filter);
        skin::Box image = Made(L"img", std::move(shown));
        skin::Text item;
        skin::ReadText(L"image", {}, &item);
        item.literal = true;
        image.item = std::move(item);
        out.behind.back().children.push_back(std::move(image));
        // The edge lies over the picture, as it does over the other materials.
        if (!edged.empty()) {
            std::vector<css::Declaration> ring = around;
            ring.insert(ring.end(), edged.begin(), edged.end());
            out.behind.push_back(Made(L"::edge", std::move(ring)));
        }
    }
    for (skin::Box &b : out.behind) b.behind = true;
    if (made.bevel) {
        // As on a control an eighth of a display high.
        constexpr double kWidth = 2.0, kBend = 3.4, kSplit = 0.14;
        const double wide = v.Number(made.bevel->width);
        out.behind.front().lens = {(float)(kWidth * wide), (float)(kBend * wide * v.Number(made.bevel->bend)), (float)(kSplit * v.Number(made.bevel->split))};
    }
    out.behind.front().mirrors = true;

    const std::wstring of = v.Text(L"sheen-of");
    const bool said = of.empty() || (L" " + of + L" ").find(L" " + fill + L" ") != std::wstring::npos;
    const double sheen = said ? v.Number(L"sheen", made.sheen) : made.sheen;
    if (sheen > 0) {
        std::vector<css::Declaration> top = around;
        Give(&top, L"background", L"linear-gradient(to bottom, " + Faded(L"#FFFFFF", sheen) + L", transparent 55%)");
        out.sheen.push_back(Made(L"::sheen", std::move(top)));
    }
    if (v.Text(L"around") == L"content")
        for (auto *boxes : {&out.behind, &out.sheen})
            for (skin::Box &b : *boxes) b.encloses = true;
    if (out.itself)
        for (auto *boxes : {&out.behind, &out.sheen})
            for (skin::Box &b : *boxes) b.fits = true;
    return out;
}

}  // namespace animelogon::alc
