#include "animelogon/autocolor.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cwchar>
#include <functional>
#include <sstream>

#include "animelogon/alc.h"
#include "animelogon/clock.h"
#include "animelogon/data.h"
#include "animelogon/monitors.h"
#include "animelogon/placement.h"
#include "animelogon/text.h"

namespace animelogon::autocolor {
namespace {

// --- colour ------------------------------------------------------------------------------------

float Linear(uint8_t v) {
    const float c = v / 255.0f;
    return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

uint8_t Encoded(float c) {
    c = std::clamp(c, 0.0f, 1.0f);
    const float v = c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
    return (uint8_t)std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f);
}

// CIE lightness from relative luminance.
float Lightness(float y) { return y > 0.008856f ? 116.0f * std::cbrt(y) - 16.0f : 903.3f * y; }

// Linear sRGB to CIE L*a*b* (D65), and back.
void ToLab(float r, float g, float b, float *L, float *A, float *B) {
    const float x = (0.4124f * r + 0.3576f * g + 0.1805f * b) / 0.95047f;
    const float y = 0.2126f * r + 0.7152f * g + 0.0722f * b;
    const float z = (0.0193f * r + 0.1192f * g + 0.9505f * b) / 1.08883f;
    auto f = [](float t) { return t > 0.008856f ? std::cbrt(t) : 7.787f * t + 16.0f / 116.0f; };
    *L = 116.0f * f(y) - 16.0f;
    *A = 500.0f * (f(x) - f(y));
    *B = 200.0f * (f(y) - f(z));
}

std::wstring Hex(float L, float A, float B) {
    const float fy = (L + 16.0f) / 116.0f, fx = fy + A / 500.0f, fz = fy - B / 200.0f;
    auto inv = [](float t) { return t * t * t > 0.008856f ? t * t * t : (t - 16.0f / 116.0f) / 7.787f; };
    const float x = inv(fx) * 0.95047f, y = inv(fy), z = inv(fz) * 1.08883f;
    const float r = 3.2406f * x - 1.5372f * y - 0.4986f * z;
    const float g = -0.9689f * x + 1.8758f * y + 0.0415f * z;
    const float b = 0.0557f * x - 0.2040f * y + 1.0570f * z;
    return Format(L"#%02X%02X%02X", Encoded(r), Encoded(g), Encoded(b));
}

// A deep shade of the region's own colour: its hue, at lightness `lightness`, its colourfulness
// strengthened, as a shade of a colour is more saturated than the colour seen in light, but no more
// than `most`. A grey picture gives a neutral shade.
std::wstring Shade(const Region &r, float lightness, float most) {
    const float k = 1.8f;
    float a = r.a * k, b = r.b * k;
    const float chroma = std::hypot(a, b);
    if (chroma > most) a *= most / chroma, b *= most / chroma;
    return Hex(lightness, a, b);
}

// --- what the component has --------------------------------------------------------------------

// What of a format 2 panel autocolor may set: the ready-made shadows its extend names, in that
// order, after the shadows its markup writes, and the ready-made backdrop it names where its opacity is
// the person's to set, by the id each group's settings are kept under (alc.h).
struct ReadyMade {
    std::vector<std::wstring> shadows;
    std::wstring backdrop;
};
ReadyMade ReadyMadeOf(const alc::Component &c, int part) {
    ReadyMade out;
    const std::vector<const alc::Node *> panels = alc::PanelNodes(c.markup);
    if (part < 1 || (size_t)part > panels.size()) return out;
    const alc::Attribute *x = panels[part - 1]->Find(L"extend");
    if (!x) return out;
    std::wistringstream words(x->literal);
    for (std::wstring id; words >> id;) {
        const alc::Group *g = c.FindGroup(id);
        if (g && g->preset == alc::Preset::Shadow) out.shadows.push_back(id);
        else if (g && g->preset == alc::Preset::Backdrop && c.FindSetting(id + L".opacity")) out.backdrop = id;
    }
    return out;
}

// In format 2: whether the switch `s` turns the backdrop of panel `part` (its place among the markup's
// panels) on and off and leaves its words where they are -- the clock's shade, a plate -- and which of
// its values leaves the backdrop off. Read from what the component draws in each of the switch's
// states, so any component's switch of that kind is one.
bool BackdropSwitch(const skin::Skin &skin, const skin::Values &values, const skin::Setting &s, int part, std::wstring *off) {
    if (!skin.format2 || s.kind != skin::SettingKind::Toggle) return false;
    const wchar_t *const states[2] = {L"on", L"off"};
    skin::Resolved drawn[2];
    const skin::Panel *panel[2] = {};
    for (int i = 0; i < 2; ++i) {
        skin::Values with = values;
        with[s.id] = states[i];
        drawn[i] = skin::Resolve(skin, with);
        for (const skin::Panel &p : drawn[i].panels)
            if (p.part == part) panel[i] = &p;
        if (!panel[i]) return false;
    }
    if (panel[0]->lines.size() != panel[1]->lines.size()) return false;
    for (size_t l = 0; l < panel[0]->lines.size(); ++l)
        if (panel[0]->lines[l].texts.size() != panel[1]->lines[l].texts.size()) return false;
    // Written with HTML elements: the same words in both states.
    std::function<void(const skin::Box &, std::wstring *)> words = [&](const skin::Box &b, std::wstring *out) {
        if (b.kind == skin::Box::Kind::Text) *out += b.text;
        for (const skin::Box &c : b.children) words(c, out);
    };
    if (!panel[0]->root != !panel[1]->root) return false;
    if (panel[0]->root) {
        std::wstring said[2];
        for (int i = 0; i < 2; ++i) words(*panel[i]->root, &said[i]);
        if (said[0] != said[1]) return false;
    }
    const bool shown[2] = {skin::Backdrop(*panel[0]) > 0.0f, skin::Backdrop(*panel[1]) > 0.0f};
    if (shown[0] == shown[1]) return false;
    *off = shown[0] ? states[1] : states[0];
    return true;
}

// Whether panel `panel` of `skin` shows a built-in component's card: a backdrop that blurs or bends what is
// under it. The card is part of how the component looks rather than a shade lifting its words, so the
// wallpaper's colours leave it on; only a shade without either is taken away over a light picture.
bool Card(const skin::Skin &skin, const skin::Panel &panel) {
    if (!skin.builtIn || !panel.root) return false;
    for (const skin::Box &b : panel.root->children) {
        const css::Style &s = b.style;
        if (b.kind != skin::Box::Kind::Element || s.display == css::Display::None || s.visibility != css::Visibility::Visible) continue;
        if (s.position == css::Position::Static || s.zAuto || s.zIndex >= 0) continue;
        const auto glass = [](const skin::Box &c) { return (!c.style.backdropFilter.empty() || c.lens) && c.style.opacity > 0.0f; };
        if (glass(b) || (s.opacity > 0.0f && std::any_of(b.children.begin(), b.children.end(), [&](const skin::Box &c) { return c.behind && glass(c); }))) return true;
    }
    return false;
}

// The toggle that turns panel `p`'s backdrop off, and the value of it that does: in format 1 one that
// feeds the backdrop's opacity alone, in format 2 a BackdropSwitch.
bool ShadeToggle(const skin::Skin &skin, const skin::Values &values, size_t p, std::wstring *id, std::wstring *off) {
    if (skin.format2) {
        const skin::Resolved r = skin::Resolve(skin, values);
        if (p >= r.panels.size()) return false;
        for (const skin::Setting &s : skin.settings)
            if (BackdropSwitch(skin, values, s, r.panels[p].part, off)) return *id = s.id, true;
        return false;
    }
    const std::wstring key = L"p" + std::to_wstring(p + 1) + L".b.opacity";
    for (const skin::Setting &s : skin.settings) {
        if (s.kind != skin::SettingKind::Toggle) continue;
        const std::vector<std::wstring> fed = skin::AdjustmentsOf(skin, s.id);
        if (fed.size() != 1 || fed[0] != key) continue;
        // A toggle's value is on or off; its options hold what each feeds.
        for (const wchar_t *v : {L"on", L"off"}) {
            skin::Values with = values;
            with[s.id] = v;
            with.erase(key);
            const skin::Resolved r = skin::Resolve(skin, with);
            if (p < r.panels.size() && r.panels[p].backdrop <= 0.0f) {
                *id = s.id;
                *off = v;
                return true;
            }
        }
    }
    return false;
}

// The colour setting that colours the component's words: one whose every use is a text's colour,
// or a bar's or its track's.
const skin::Setting *WordsColor(const skin::Skin &skin) {
    for (const skin::Setting &s : skin.settings) {
        if (s.kind != skin::SettingKind::Color) continue;
        const std::vector<std::wstring> fed = skin::AdjustmentsOf(skin, s.id);
        bool words = !fed.empty();
        for (const std::wstring &k : fed) {
            const size_t dot = k.rfind(L'.');
            const std::wstring element = k.substr(0, dot);
            const bool text = element.find(L".t") != std::wstring::npos || element.find(L".r") != std::wstring::npos;
            const std::wstring attribute = k.substr(dot + 1);
            words = words && text && (attribute == L"color" || attribute == L"track");
        }
        if (words) return &s;
    }
    return nullptr;
}

std::wstring Decimal(float v) { return Format(L"%g", std::round(v * 100.0f) / 100.0f); }

// What `key` shows now: a setting's value, or an adjustment's as the component resolves it.
std::wstring Shown(const skin::Skin &skin, const skin::Values &values, const std::wstring &key) {
    if (const skin::Setting *s = skin.Find(key)) return skin::ValueOf(skin, *s, values);
    for (const skin::Part &part : skin::Parts(skin))
        for (const skin::Adjustment &a : part.adjustments)
            if (a.key == key) return skin::Effective(skin, values, a);
    return L"";
}

// Two values alike as the logon screen reads them: numbers by value, anything else ignoring case.
bool Same(const std::wstring &a, const std::wstring &b) {
    wchar_t *ea = nullptr, *eb = nullptr;
    const double x = std::wcstod(a.c_str(), &ea), y = std::wcstod(b.c_str(), &eb);
    if (!a.empty() && !b.empty() && *ea == 0 && *eb == 0) return std::fabs(x - y) < 1e-6;
    return _wcsicmp(a.c_str(), b.c_str()) == 0;
}

}  // namespace

Shape PrimaryShape() {
    Shape s;
    const std::vector<MonitorInfo> monitors = EnumerateMonitors();
    const MonitorInfo *main = monitors.empty() ? nullptr : &monitors.front();
    for (const MonitorInfo &m : monitors)
        if (m.primary) main = &m;
    if (!main) {
        s.canvasW = 1920, s.canvasH = 1080;
        s.display = {0, 0, 1920, 1080};
        return s;
    }
    RECT canvas = main->rect;
    if (LoadSettings(false).monitorMode == MonitorMode::Span && monitors.size() > 1) canvas = VirtualBounds(monitors);
    s.canvasW = canvas.right - canvas.left;
    s.canvasH = canvas.bottom - canvas.top;
    s.display = {main->rect.left - canvas.left, main->rect.top - canvas.top, main->rect.right - canvas.left,
                 main->rect.bottom - canvas.top};
    return s;
}

Region Measure(const std::vector<Picture> &frames, const Shape &shape, Scaling fit, Focus focus, const D2D1_RECT_F &box) {
    Region out;
    const float dw = (float)(shape.display.right - shape.display.left), dh = (float)(shape.display.bottom - shape.display.top);
    const float bh = box.bottom - box.top;
    if (dw <= 0 || dh <= 0 || bh <= 0 || box.right <= box.left) return out;
    // The ink and as far around it as its shadow and shade reach, on the display.
    const float margin = bh * 0.15f;
    const float x0 = std::max(0.0f, box.left - margin), y0 = std::max(0.0f, box.top - margin);
    const float x1 = std::min(dw, box.right + margin), y1 = std::min(dh, box.bottom + margin);
    if (x1 <= x0 || y1 <= y0) return out;
    const float cell = std::max(1.0f, bh / 16.0f);
    const int nx = std::clamp((int)std::lround((x1 - x0) / cell), 2, 256), ny = std::clamp((int)std::lround((y1 - y0) / cell), 2, 256);
    int counted = 0;
    float levels = 0, details = 0, Ls = 0, As = 0, Bs = 0;
    for (const Picture &f : frames) {
        if (!f.width || !f.height || f.bgra.size() < (size_t)f.width * f.height * 4) continue;
        const placement::Placed p = placement::Place(f.width, f.height, shape.canvasW, shape.canvasH, fit, focus);
        if (p.width <= 0 || p.height <= 0) continue;
        // Each cell's average colour, from 4 x 4 points across it; black where the picture leaves
        // the display bare, as fit does with bars.
        std::vector<float> lum((size_t)nx * ny), light((size_t)nx * ny);
        double r = 0, g = 0, b = 0;
        for (int j = 0; j < ny; ++j)
            for (int i = 0; i < nx; ++i) {
                float cr = 0, cg = 0, cb = 0;
                for (int sj = 0; sj < 4; ++sj)
                    for (int si = 0; si < 4; ++si) {
                        const float x = x0 + (i + (si + 0.5f) / 4.0f) * (x1 - x0) / nx + shape.display.left;
                        const float y = y0 + (j + (sj + 0.5f) / 4.0f) * (y1 - y0) / ny + shape.display.top;
                        const double u = (x - p.left) / p.width * f.width, v = (y - p.top) / p.height * f.height;
                        if (u < 0 || v < 0 || u >= f.width || v >= f.height) continue;
                        const uint8_t *px = &f.bgra[((size_t)v * f.width + (size_t)u) * 4];
                        cb += Linear(px[0]), cg += Linear(px[1]), cr += Linear(px[2]);
                    }
                cr /= 16.0f, cg /= 16.0f, cb /= 16.0f;
                const size_t at = (size_t)j * nx + i;
                lum[at] = 0.2126f * cr + 0.7152f * cg + 0.0722f * cb;
                light[at] = Lightness(lum[at]);
                r += cr, g += cg, b += cb;
            }
        const size_t n = lum.size();
        double mean = 0;
        for (float y : lum) mean += y;
        mean /= n;
        std::vector<float> sorted = lum;
        std::nth_element(sorted.begin(), sorted.begin() + (ptrdiff_t)(n * 9 / 10), sorted.end());
        const float p90 = sorted[n * 9 / 10];
        double diff = 0;
        size_t pairs = 0;
        for (int j = 0; j < ny; ++j)
            for (int i = 0; i < nx; ++i) {
                const float here = light[(size_t)j * nx + i];
                if (i + 1 < nx) diff += std::fabs(here - light[(size_t)j * nx + i + 1]), ++pairs;
                if (j + 1 < ny) diff += std::fabs(here - light[(size_t)(j + 1) * nx + i]), ++pairs;
            }
        float L = 0, A = 0, B = 0;
        ToLab((float)(r / n), (float)(g / n), (float)(b / n), &L, &A, &B);
        levels += (float)(mean + p90) / 2.0f;
        details += pairs ? (float)(diff / pairs) : 0.0f;
        Ls += L, As += A, Bs += B;
        ++counted;
    }
    if (!counted) return out;
    out.level = levels / counted;
    out.detail = details / counted;
    out.L = Ls / counted, out.a = As / counted, out.b = Bs / counted;
    out.measured = true;
    return out;
}

skin::Values Choose(const skin::Skin &skin, const skin::Values &values, const std::vector<Region> &under, const Rules &rules) {
    skin::Values out;
    auto put = [&](const std::wstring &key, const std::wstring &value) {
        if (!key.empty() && skin::Accepts(skin, key, value)) out[key] = value;
    };
    const skin::Resolved resolved = skin::Resolve(skin, values);
    bool darkWords = false;
    Region lightest;
    for (size_t p = 0; p < resolved.panels.size() && p < under.size(); ++p) {
        const Region &r = under[p];
        if (!r.measured) continue;
        const bool light = r.level >= rules.light, busy = r.detail >= rules.busy;
        // Dark and calm: the component's own look is made for it.
        if (!light && !busy) continue;
        const skin::Panel &panel = resolved.panels[p];
        const std::wstring prefix = L"p" + std::to_wstring(p + 1);
        // Where each of its shadows' values and its backdrop's opacity are kept: pN.sM.* and pN.b.* in
        // format 1; in format 2 the ready-made groups it extends, the shadows its markup writes being
        // the component's own (empty: not to be set), or a switch of its own that turns its backdrop
        // off.
        const ReadyMade ready = skin.format2 ? ReadyMadeOf(*skin.format2, panel.part) : ReadyMade{};
        const size_t own = skin.format2 ? panel.shadows.size() - std::min(panel.shadows.size(), ready.shadows.size()) : 0;
        auto shadow = [&](size_t s, const wchar_t *attribute) -> std::wstring {
            if (!skin.format2) return prefix + L".s" + std::to_wstring(s + 1) + L"." + attribute;
            return s >= own && s - own < ready.shadows.size() ? ready.shadows[s - own] + L"." + attribute : L"";
        };
        auto shadeOff = [&] {
            std::wstring id, off;
            if (skin.format2 && !ready.backdrop.empty()) put(ready.backdrop + L".opacity", L"0");
            else if (ShadeToggle(skin, values, p, &id, &off)) put(id, off);
            else if (!skin.format2) put(prefix + L".b.opacity", L"0");
        };
        // The first shadow there is to turn on: the first of all in format 1, the first ready-made
        // one in format 2.
        const size_t first = own;
        bool shown = false;
        for (const skin::Shadow &s : panel.shadows) shown = shown || s.opacity > 0.01f;
        const bool some = first < panel.shadows.size();
        if (!light) {
            // Dark and busy: a tight shadow, darker than what is under it, gives the strokes an edge.
            if (!shown && some) {
                put(shadow(first, L"opacity"), L"0.45");
                put(shadow(first, L"color"), rules.tinted ? Shade(r, 8.0f, 30.0f) : L"#0A0A0A");
                put(shadow(first, L"blur"), L"0.06");
                put(shadow(first, L"y"), L"0.02");
            }
            continue;
        }
        if (rules.darkWords) {
            // Light, with dark words: no shade under them, and a faint light glow around them.
            darkWords = true;
            if (!lightest.measured || r.level > lightest.level) lightest = r;
            if (skin::Backdrop(panel) > 0.0f && !Card(skin, panel)) shadeOff();
            for (size_t s = first; s < panel.shadows.size(); ++s) {
                if (s == first || panel.shadows[s].opacity > 0.01f) {
                    put(shadow(s, L"color"), L"#FFFFFF");
                    put(shadow(s, L"opacity"), s == first ? L"0.35" : L"0.15");
                    if (s == first) put(shadow(s, L"blur"), L"0.12"), put(shadow(s, L"y"), L"0");
                }
            }
            continue;
        }
        // Light, with white words: a dark shade under them over a calm picture is a grey smudge, so
        // it goes; over a busy one it is what lets them be read, so it stays. The shadows take a deep
        // shade of the picture's own colour, which lifts the words without greying it.
        if (!busy && skin::Backdrop(panel) > 0.0f && !Card(skin, panel)) shadeOff();
        const std::wstring colour = rules.tinted ? Shade(r, 20.0f, 40.0f) : L"#1A1A1A";
        // How strong, from how light it is: 0.35 just past `light`, up to 0.55 over white (0.5 over the
        // bundled wallpaper, as its theme was set by hand), and a tenth more over a busy picture.
        const float strength = std::clamp(0.35f + 0.2f * (r.level - rules.light) / 0.6f, 0.35f, 0.55f) + (busy ? 0.1f : 0.0f);
        if (!shown && some) {
            put(shadow(first, L"opacity"), Decimal(strength));
            put(shadow(first, L"color"), colour);
            put(shadow(first, L"blur"), L"0.09");
            put(shadow(first, L"y"), L"0.02");
        } else {
            for (size_t s = first; s < panel.shadows.size(); ++s)
                if (panel.shadows[s].opacity > 0.01f) put(shadow(s, L"color"), colour);
        }
    }
    // One colour for the component's words, from its lightest panel's picture.
    if (darkWords)
        if (const skin::Setting *s = WordsColor(skin)) put(s->id, Shade(lightest, 22.0f, 35.0f));
    // Only what differs from what the component shows already.
    for (auto it = out.begin(); it != out.end();) it = Same(Shown(skin, values, it->first), it->second) ? out.erase(it) : std::next(it);
    return out;
}

bool Chooses(const skin::Skin &skin, const std::wstring &key, const Rules &rules) {
    // In format 2, the settings of the ready-made shadows and backdrops it may set: <group>.color,
    // .opacity, .blur and .y of a shadow, <group>.opacity of a backdrop; and a switch that turns a
    // panel's backdrop off, as the component comes.
    if (skin.format2) {
        if (const skin::Setting *s = skin.Find(key); s && s->kind == skin::SettingKind::Toggle) {
            std::wstring off;
            for (int part = 1; part <= (int)skin.format2->panels.size(); ++part)
                if (BackdropSwitch(skin, {}, *s, part, &off)) return true;
            return false;
        }
        const size_t dot = key.find(L'.');
        const alc::Group *g = dot == std::wstring::npos ? nullptr : skin.format2->FindGroup(key.substr(0, dot));
        const std::wstring field = dot == std::wstring::npos ? L"" : key.substr(dot + 1);
        if (g && g->preset == alc::Preset::Backdrop) return field == L"opacity";
        return g && g->preset == alc::Preset::Shadow && (field == L"color" || field == L"opacity" || field == L"blur" || field == L"y");
    }
    if (const skin::Setting *s = skin.Find(key)) {
        if (s->kind == skin::SettingKind::Toggle) {
            const std::vector<std::wstring> fed = skin::AdjustmentsOf(skin, s->id);
            return fed.size() == 1 && fed[0].size() > 10 && fed[0].compare(fed[0].size() - 10, 10, L".b.opacity") == 0;
        }
        return rules.darkWords && WordsColor(skin) == s;
    }
    // pN.b.opacity, pN.sM.color / opacity / blur / y.
    if (key.size() < 4 || key[0] != L'p') return false;
    const size_t dot = key.find(L'.');
    if (dot == std::wstring::npos) return false;
    const std::wstring rest = key.substr(dot + 1);
    if (rest == L"b.opacity") return true;
    if (rest.size() < 4 || rest[0] != L's') return false;
    const size_t inner = rest.find(L'.');
    if (inner == std::wstring::npos) return false;
    const std::wstring attribute = rest.substr(inner + 1);
    return attribute == L"color" || attribute == L"opacity" || attribute == L"blur" || attribute == L"y";
}

skin::Values Untouched(const skin::Skin &skin, const skin::Values &values, const Rules &rules) {
    skin::Values out;
    for (const auto &[key, value] : values)
        if (!Chooses(skin, key, rules)) out[key] = value;
    return out;
}

skin::Values ForComponent(SkinPreview &preview, const skin::Skin &skin, const skin::Values &values,
                          const std::vector<Picture> &frames, const Shape &shape, Scaling fit, Focus focus,
                          const Rules &rules, std::vector<Region> *measured) {
    if (frames.empty()) return {};
    const int dw = shape.display.right - shape.display.left, dh = shape.display.bottom - shape.display.top;
    if (dw <= 0 || dh <= 0) return {};
    // Placed on a picture of the display's shape, smaller: where a panel lands is a share of the
    // display's height, whatever its size.
    const float k = std::min(1.0f, 720.0f / (float)dh);
    Picture canvas;
    canvas.width = std::max(16u, (UINT)std::lround(dw * k));
    canvas.height = std::max(16u, (UINT)std::lround(dh * k));
    canvas.bgra.assign((size_t)canvas.width * canvas.height * 4, 0);
    for (size_t i = 3; i < canvas.bgra.size(); i += 4) canvas.bgra[i] = 0xFF;
    const skin::Resolved resolved = skin::Resolve(skin, values);
    SYSTEMTIME now{};
    GetLocalTime(&now);
    wchar_t locale[LOCALE_NAME_MAX_LENGTH] = L"en-US";
    GetUserDefaultLocaleName(locale, LOCALE_NAME_MAX_LENGTH);
    FILETIME utc{};
    GetSystemTimeAsFileTime(&utc);
    // The battery and what is playing made up, as the theme page shows them, so that every panel is there.
    const data::Snapshot sample = data::Sample((uint64_t)utc.dwHighDateTime << 32 | utc.dwLowDateTime);
    Picture drawn;
    std::vector<SkinView::Bound> bounds;
    if (!preview.Render(canvas, resolved, ClockStyle{}, StandardFormat(locale), now, &drawn, &bounds, false, &sample)) return {};
    std::vector<Region> under(resolved.panels.size());
    for (const SkinView::Bound &b : bounds) {
        if (b.key.size() < 2 || b.key[0] != L'p' || b.key.find(L'.') != std::wstring::npos) continue;
        const int number = _wtoi(b.key.c_str() + 1);
        // A format 2 panel's bounds carry its place among the markup's panels, not among those drawn.
        size_t p = 0;
        while (p < resolved.panels.size() && (resolved.panels[p].part > 0 ? resolved.panels[p].part : (int)p + 1) != number) ++p;
        if (p == under.size()) continue;
        const D2D1_RECT_F box = D2D1::RectF(b.rect.left / k, b.rect.top / k, b.rect.right / k, b.rect.bottom / k);
        under[p] = Measure(frames, shape, fit, focus, box);
    }
    if (measured) *measured = under;
    return Choose(skin, values, under, rules);
}

void ForTheme(SkinPreview &preview, theme::Theme *theme, const std::vector<Picture> &frames, const Shape &shape,
              const std::function<bool(const std::wstring &, skin::Skin *)> &load, const Rules &rules) {
    for (theme::Instance &i : theme->components) {
        skin::Skin skin;
        if (!i.visible || !load(i.ref, &skin)) continue;
        skin::Values values;
        for (const auto &[key, value] : i.sets)
            if (skin::Accepts(skin, key, value)) values[key] = value;
        for (const auto &[key, value] : ForComponent(preview, skin, Untouched(skin, values, rules), frames, shape, theme->fit, theme->focus, rules))
            i.sets.emplace(key, value);
    }
}

}  // namespace animelogon::autocolor
