#include "psdproject.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>

#include "animelogon/i18n.h"
#include "animelogon/log.h"
#include "animelogon/scenedraft.h"
#include "animelogon/scenegraph.h"
#include "animelogon/text.h"

using namespace animelogon;
namespace sg = animelogon::scenegraph;

namespace app::psdproject {
namespace {

constexpr uint32_t kNormal = psd::Key("norm"), kPass = psd::Key("pass"), kDissolve = psd::Key("diss");
// More decoding than this is refused: some minutes of the processor, for a file that asks for far more
// than its pixels could be.
constexpr uint64_t kMostWork = 24ull << 30;

// Photoshop's modes the scene draws with, by the scene's name for them; null for one it has not.
const wchar_t *SceneBlend(uint32_t key) {
    if (key == kNormal || key == kPass) return L"";
    static constexpr std::pair<uint32_t, const wchar_t *> kModes[] = {
        {psd::Key("dark"), L"darken"}, {psd::Key("mul "), L"multiply"}, {psd::Key("idiv"), L"color-burn"}, {psd::Key("lbrn"), L"linear-burn"},
        {psd::Key("lite"), L"lighten"}, {psd::Key("scrn"), L"screen"}, {psd::Key("div "), L"color-dodge"}, {psd::Key("lddg"), L"add"},
        {psd::Key("over"), L"overlay"}, {psd::Key("sLit"), L"soft-light"}, {psd::Key("hLit"), L"hard-light"}, {psd::Key("vLit"), L"vivid-light"},
        {psd::Key("lLit"), L"linear-light"}, {psd::Key("diff"), L"difference"}, {psd::Key("smud"), L"exclusion"}, {psd::Key("hue "), L"hue"},
        {psd::Key("sat "), L"saturation"}, {psd::Key("colr"), L"color"}, {psd::Key("lum "), L"luminosity"}};
    for (const auto &[k, name] : kModes) if (k == key) return name;
    return nullptr;
}

constexpr uint32_t kDodge = psd::Key("div "), kBurn = psd::Key("idiv"), kDifference = psd::Key("diff");
// The modes in which a fainter colour works more weakly, rather than its outcome showing less.
bool Weakens(uint32_t key) { return key == kDodge || key == kBurn || key == kDifference; }
// The colour that changes nothing in a mode whose fill takes the layer's colours towards it; below 0 in the others,
// where fill is opacity once more (and in `lddg`, whose black changes nothing, the two come to the same).
float NeutralOf(uint32_t key) {
    return key == psd::Key("lbrn") ? 1 : key == psd::Key("vLit") || key == psd::Key("lLit") ? 0.5f : -1;
}

// One thing drawn into a picture.
struct Op {
    const psd::Layer *layer = nullptr;  // its pixels; with `whole`, a group whose mask is over what `inside` draws, or none
    bool whole = false;                 // `inside` drawn by itself first, then put down as one
    std::vector<Op> inside;
    uint32_t blend = kNormal;
    float opacity = 1;
    float neutral = 0, fill = 1;  // its colours are taken from `neutral`, its mode's (NeutralOf), as far as `fill`
    bool clip = false;  // put down only where there is something already: a clipping mask
};

// A layer of the scene to be: a group, or a picture drawn from what `ops` say.
struct Item {
    std::wstring name;
    bool group = false, hidden = false;
    bool through = false;                  // a group of Photoshop's pass through, as groups are unless set otherwise
    float opacity = 1;
    uint32_t blend = kNormal;
    const psd::Layer *self = nullptr;      // the group it is, kept or drawn whole
    std::vector<Item> children;            // a group's, from the bottom up
    std::vector<Op> ops;                   // a picture's, from the bottom up
    std::vector<const psd::Layer *> masks;  // the groups round it whose masks are drawn into its picture
};

enum class Note { Adjustment, Fill, Styled, Vector, Ranges, Baked, NormalBlend, GroupBlend, Clipped, HiddenClipped,
                  LimitHidden, LimitGroup, LimitBackground, Nesting, FadedGroup, Count };
constexpr const char *kNoteKeys[] = {"psd.note.adjustment", "psd.note.fill", "psd.note.styled", "psd.note.vector", "psd.note.ranges",
                                     "psd.note.baked", "psd.note.normal_blend", "psd.note.group_blend", "psd.note.clipped",
                                     "psd.note.hidden_clipped", "psd.note.limit_hidden", "psd.note.limit_group", "psd.note.limit_background",
                                     "psd.note.nesting", "psd.note.faded_group"};
static_assert(sizeof(kNoteKeys) / sizeof(kNoteKeys[0]) == (size_t)Note::Count);

std::wstring Called(const std::wstring &name) {
    std::wstring s(Trim(name));
    return s.empty() ? i18n::Tr("psd.unnamed") : s;
}

struct Notes {
    std::vector<std::wstring> names[(size_t)Note::Count];
    void Add(Note n, const std::wstring &name) { names[(size_t)n].push_back(Called(name)); }
    // One sentence for each kind of thing, naming at most a few of them.
    std::vector<std::wstring> Sentences() const {
        std::vector<std::wstring> out;
        for (size_t n = 0; n < (size_t)Note::Count; ++n) {
            const std::vector<std::wstring> &list = names[n];
            if (list.empty()) continue;
            std::wstring joined;
            const size_t shown = std::min<size_t>(list.size(), 4);
            for (size_t i = 0; i < shown; ++i) joined += (i ? i18n::Tr("psd.note.separator") : L"") + i18n::Tr("psd.note.quoted", {{L"name", list[i]}});
            if (list.size() > shown) joined += i18n::Tr("psd.note.more", {{L"n", std::to_wstring(list.size() - shown)}});
            out.push_back(i18n::Tr(kNoteKeys[n], {{L"names", joined}}));
        }
        return out;
    }
};

float OpacityOf(const psd::Layer &l, bool fill) { return l.opacity / 255.0f * (fill && NeutralOf(l.blend) < 0 ? l.fill / 255.0f : 1.0f); }
void Filled(const psd::Layer &l, Op *op) {
    if (NeutralOf(l.blend) >= 0) op->neutral = NeutralOf(l.blend), op->fill = l.fill / 255.0f;
}

// What a list of items draws, each as one thing put down: for a group drawn whole.
std::vector<Op> OpsOf(const std::vector<Item> &items) {
    std::vector<Op> ops;
    for (const Item &it : items) {
        if (it.hidden) continue;
        Op op;
        op.whole = true;
        op.blend = it.blend;
        op.opacity = it.opacity;
        if (it.group) {
            op.layer = it.self;
            op.inside = OpsOf(it.children);
        } else {
            op.inside = it.ops;
        }
        ops.push_back(std::move(op));
    }
    return ops;
}

// A group made one picture of what it holds; its opacity, blend mode and the masks round it stay its own.
void Whole(Item *it) {
    if (!it->group) return;
    Op op;
    op.whole = true;
    op.layer = it->self;
    op.inside = OpsOf(it->children);
    it->group = false;
    it->children.clear();
    it->ops = {std::move(op)};
}

class Planner {
public:
    Notes notes;

    std::vector<Item> Items(const std::vector<psd::Layer> &list, const std::vector<const psd::Layer *> &masks) {
        std::vector<Item> out;
        int base = -1;  // the item clipped layers are clipped to
        for (const psd::Layer &l : list) {
            if (l.kind == psd::Kind::Adjustment) {
                notes.Add(Note::Adjustment, l.name);
                if (!l.clipped) base = -1;
                continue;
            }
            if (l.styled) notes.Add(Note::Styled, l.name);
            if (l.vector) notes.Add(Note::Vector, l.name);
            if (l.ranges) notes.Add(Note::Ranges, l.name);
            if (l.clipped && base >= 0) {
                if (l.hidden) {
                    notes.Add(Note::HiddenClipped, l.name);
                    continue;
                }
                Item &b = out[(size_t)base];
                Whole(&b);
                Op op;
                op.clip = true;
                op.blend = l.blend == kPass ? kNormal : l.blend;
                op.opacity = OpacityOf(l, l.kind != psd::Kind::Group);
                op.layer = &l;
                if (l.kind == psd::Kind::Group) {
                    op.whole = true;
                    op.inside = OpsOf(Items(l.children, {}));
                } else {
                    Filled(l, &op);
                }
                b.ops.push_back(std::move(op));
                notes.Add(Note::Clipped, l.name);
                continue;
            }
            Item it;
            it.name = l.name;
            it.hidden = l.hidden;
            it.masks = masks;
            it.blend = l.blend;
            if (l.kind == psd::Kind::Group) {
                it.group = true;
                it.self = &l;
                it.opacity = OpacityOf(l, false);
                std::vector<const psd::Layer *> inner = masks;
                if (l.mask.present && !l.mask.disabled) inner.push_back(&l);
                it.children = Items(l.children, inner);
                if (it.children.empty()) {
                    base = -1;
                    continue;
                }
                if (it.blend == kPass) it.blend = kNormal, it.through = true;
                if (!SceneBlend(it.blend)) {
                    Whole(&it);
                    notes.Add(Note::GroupBlend, l.name);
                }
            } else {
                if (l.kind == psd::Kind::Fill) fills.push_back(&l);
                it.opacity = OpacityOf(l, true);
                Op op;
                op.layer = &l;
                Filled(l, &op);
                it.ops.push_back(op);
            }
            out.push_back(std::move(it));
            base = (int)out.size() - 1;
        }
        // A mode the scene has not keeps its layer, whose colours are worked out against what is under it when it
        // is drawn (Bake); dissolve, which scatters pixels at random, is drawn as normal.
        for (Item &it : out)
            if (!SceneBlend(it.blend) && !it.self) {
                notes.Add(it.blend == kDissolve ? Note::NormalBlend : Note::Baked, it.name);
                if (it.blend == kDissolve) it.blend = kNormal;
            }
        return out;
    }

    std::vector<const psd::Layer *> fills;  // fill layers, said to be left out if they draw nothing
};

size_t Pictures(const std::vector<Item> &items) {
    size_t n = 0;
    for (const Item &it : items) n += it.group ? Pictures(it.children) : 1;
    return n;
}
size_t Nodes(const std::vector<Item> &items) {
    size_t n = 0;
    for (const Item &it : items) n += 1 + Nodes(it.children);
    return n;
}

// Groups nested deeper than a scene's are drawn whole.
void Shallow(std::vector<Item> *items, size_t depth, Notes *notes) {
    for (Item &it : *items) {
        if (!it.group) continue;
        if (depth + 1 > sg::kMaxNesting) {
            notes->Add(Note::Nesting, it.name);
            Whole(&it);
        } else {
            Shallow(&it.children, depth + 1, notes);
        }
    }
}

// The hidden item with the most in it, anywhere; null when there is none.
Item *MostHidden(std::vector<Item> *items, std::vector<Item> **in, size_t *at) {
    Item *best = nullptr;
    size_t most = 0;
    for (size_t i = 0; i < items->size(); ++i) {
        Item &it = (*items)[i];
        if (it.hidden) {
            const size_t n = 1 + Nodes(it.children);
            if (!best || n > most) best = &it, most = n, *in = items, *at = i;
        } else if (it.group) {
            std::vector<Item> *inner = nullptr;
            size_t innerAt = 0;
            if (Item *found = MostHidden(&it.children, &inner, &innerAt)) {
                const size_t n = 1 + Nodes(found->children);
                if (!best || n > most) best = found, most = n, *in = inner, *at = innerAt;
            }
        }
    }
    return best;
}

// The deepest group whose drawing whole would help, of those as deep the one with the most in it; null when
// there is none. Drawing a group whole makes its pictures one, and takes away the layers in it.
Item *Deepest(std::vector<Item> *items, size_t depth, bool pictures, bool nodes, size_t *found) {
    Item *best = nullptr;
    size_t bestDepth = 0, most = 0;
    for (Item &it : *items) {
        if (!it.group) continue;
        size_t d = 0;
        Item *candidate = Deepest(&it.children, depth + 1, pictures, nodes, &d);
        if (!candidate && ((pictures && Pictures(it.children) > 1) || (nodes && !it.children.empty()))) candidate = &it, d = depth;
        if (!candidate) continue;
        const size_t n = Nodes(candidate->children);
        if (!best || d > bestDepth || (d == bestDepth && n > most)) best = candidate, bestDepth = d, most = n;
    }
    *found = bestDepth;
    return best;
}

// --- drawing --------------------------------------------------------------------------------------

float Lum(const float c[3]) { return 0.3f * c[0] + 0.59f * c[1] + 0.11f * c[2]; }
void ClipColor(float c[3]) {
    const float l = Lum(c), n = std::min({c[0], c[1], c[2]}), x = std::max({c[0], c[1], c[2]});
    for (int k = 0; k < 3; ++k) {
        if (n < 0) c[k] = l + (c[k] - l) * l / (l - n);
        if (x > 1) c[k] = l + (c[k] - l) * (1 - l) / (x - l);
    }
}
void SetLum(const float in[3], float l, float out[3]) {
    const float d = l - Lum(in);
    for (int k = 0; k < 3; ++k) out[k] = in[k] + d;
    ClipColor(out);
}
float Sat(const float c[3]) { return std::max({c[0], c[1], c[2]}) - std::min({c[0], c[1], c[2]}); }
void SetSat(const float in[3], float s, float out[3]) {
    int mx = 0, mn = 0;
    for (int k = 1; k < 3; ++k) {
        if (in[k] > in[mx]) mx = k;
        if (in[k] < in[mn]) mn = k;
    }
    if (mx == mn) {
        out[0] = out[1] = out[2] = 0;
        return;
    }
    const int md = 3 - mx - mn;
    out[mx] = s;
    out[md] = (in[md] - in[mn]) * s / (in[mx] - in[mn]);
    out[mn] = 0;
}

float Dodge(float b, float s) { return b <= 0 ? 0 : s >= 1 ? 1 : std::min(1.0f, b / (1 - s)); }
float Burn(float b, float s) { return b >= 1 ? 1 : s <= 0 ? 0 : 1 - std::min(1.0f, (1 - b) / s); }
float Screen(float b, float s) { return b + s - b * s; }
float HardLight(float b, float s) { return s <= 0.5f ? b * 2 * s : Screen(b, 2 * s - 1); }
float SoftLight(float b, float s) {
    if (s <= 0.5f) return b - (1 - 2 * s) * b * (1 - b);
    const float d = b <= 0.25f ? ((16 * b - 12) * b + 4) * b : std::sqrt(b);
    return b + (2 * s - 1) * (d - b);
}

// Photoshop's blend modes, of colours not weighted by their alpha (the W3C's compositing formulas, which
// follow Photoshop's).
void Blend(uint32_t key, const float b[3], const float s[3], float out[3]) {
    const auto each = [&](float (*f)(float, float)) {
        for (int k = 0; k < 3; ++k) out[k] = f(b[k], s[k]);
    };
    switch (key) {
    case psd::Key("mul "): each([](float x, float y) { return x * y; }); break;
    case psd::Key("scrn"): each(Screen); break;
    case psd::Key("over"): each([](float x, float y) { return HardLight(y, x); }); break;
    case psd::Key("dark"): each([](float x, float y) { return std::min(x, y); }); break;
    case psd::Key("lite"): each([](float x, float y) { return std::max(x, y); }); break;
    case psd::Key("div "): each(Dodge); break;
    case psd::Key("idiv"): each(Burn); break;
    case psd::Key("hLit"): each(HardLight); break;
    case psd::Key("sLit"): each(SoftLight); break;
    case psd::Key("diff"): each([](float x, float y) { return std::fabs(x - y); }); break;
    case psd::Key("smud"): each([](float x, float y) { return x + y - 2 * x * y; }); break;
    case psd::Key("lbrn"): each([](float x, float y) { return std::max(0.0f, x + y - 1); }); break;
    case psd::Key("lddg"): each([](float x, float y) { return std::min(1.0f, x + y); }); break;
    case psd::Key("vLit"): each([](float x, float y) { return y <= 0 ? 0 : y >= 1 ? 1 : y <= 0.5f ? Burn(x, 2 * y) : Dodge(x, 2 * (y - 0.5f)); }); break;
    case psd::Key("lLit"): each([](float x, float y) { return std::clamp(x + 2 * y - 1, 0.0f, 1.0f); }); break;
    case psd::Key("pLit"): each([](float x, float y) { return y <= 0.5f ? std::min(x, 2 * y) : std::max(x, 2 * y - 1); }); break;
    case psd::Key("hMix"): each([](float x, float y) { return x + y >= 1 ? 1.0f : 0.0f; }); break;
    case psd::Key("fsub"): each([](float x, float y) { return std::max(0.0f, x - y); }); break;
    case psd::Key("fdiv"): each([](float x, float y) { return y <= 0 ? 1.0f : std::min(1.0f, x / y); }); break;
    case psd::Key("dkCl"): for (int k = 0; k < 3; ++k) out[k] = (Lum(s) < Lum(b) ? s : b)[k]; break;
    case psd::Key("lgCl"): for (int k = 0; k < 3; ++k) out[k] = (Lum(s) > Lum(b) ? s : b)[k]; break;
    case psd::Key("hue "): {
        float t[3];
        SetSat(s, Sat(b), t);
        SetLum(t, Lum(b), out);
        break;
    }
    case psd::Key("sat "): {
        float t[3];
        SetSat(b, Sat(s), t);
        SetLum(t, Lum(b), out);
        break;
    }
    case psd::Key("colr"): SetLum(s, Lum(b), out); break;
    case psd::Key("lum "): SetLum(b, Lum(s), out); break;
    default: for (int k = 0; k < 3; ++k) out[k] = s[k]; break;
    }
}

// What a colour `s` that covers `a` makes of an opaque one, its cover taken in.
void Over(uint32_t key, const float b[3], const float s[3], float a, float out[3]) {
    if (Weakens(key)) {
        for (int k = 0; k < 3; ++k)
            out[k] = key == kDodge ? Dodge(b[k], s[k] * a) : key == kBurn ? Burn(b[k], 1 - a * (1 - s[k])) : std::fabs(b[k] - s[k] * a);
        return;
    }
    Blend(key, b, s, out);
    for (int k = 0; k < 3; ++k) out[k] = b[k] + a * (out[k] - b[k]);
}

// `p` put down on `canvas`, which grows to hold it unless it is clipped.
void Put(psd::Picture *canvas, const psd::Picture &p, uint32_t blend, float opacity, bool clip) {
    if (p.at.empty() || opacity <= 0) return;
    if (!clip) {
        const psd::Rect &c = canvas->at;
        const psd::Rect u = c.empty() ? p.at : psd::Rect{std::min(c.top, p.at.top), std::min(c.left, p.at.left), std::max(c.bottom, p.at.bottom), std::max(c.right, p.at.right)};
        if (!(u == c)) {
            std::vector<uint8_t> grown((size_t)u.width() * u.height() * 4, 0);
            for (int y = c.top; y < c.bottom; ++y)
                memcpy(&grown[((size_t)(y - u.top) * u.width() + (c.left - u.left)) * 4], &canvas->bgra[(size_t)(y - c.top) * c.width() * 4], (size_t)c.width() * 4);
            canvas->at = u;
            canvas->bgra = std::move(grown);
        }
    }
    const psd::Rect r = p.at.And(canvas->at);
    const bool normal = blend == kNormal || blend == kPass || blend == kDissolve;
    for (int y = r.top; y < r.bottom; ++y) {
        const uint8_t *from = &p.bgra[((size_t)(y - p.at.top) * p.at.width() + (r.left - p.at.left)) * 4];
        uint8_t *to = &canvas->bgra[((size_t)(y - canvas->at.top) * canvas->at.width() + (r.left - canvas->at.left)) * 4];
        for (int x = r.left; x < r.right; ++x, from += 4, to += 4) {
            const float as = from[3] / 255.0f * opacity, ab = to[3] / 255.0f;
            if (as <= 0 || (clip && ab <= 0)) continue;
            const float cs[3] = {from[2] / 255.0f, from[1] / 255.0f, from[0] / 255.0f}, cb[3] = {to[2] / 255.0f, to[1] / 255.0f, to[0] / 255.0f};
            // What it makes of what is there, and where nothing is, its own colour.
            float over[3], out[3], ao = ab;
            if (normal) for (int k = 0; k < 3; ++k) over[k] = cb[k] + as * (cs[k] - cb[k]);
            else Over(blend, cb, cs, as, over);
            if (clip) {
                for (int k = 0; k < 3; ++k) out[k] = over[k];
            } else {
                ao = as + ab * (1 - as);
                for (int k = 0; k < 3; ++k) out[k] = ((1 - ab) * as * cs[k] + ab * over[k]) / ao;
            }
            to[0] = (uint8_t)std::lround(std::clamp(out[2], 0.0f, 1.0f) * 255);
            to[1] = (uint8_t)std::lround(std::clamp(out[1], 0.0f, 1.0f) * 255);
            to[2] = (uint8_t)std::lround(std::clamp(out[0], 0.0f, 1.0f) * 255);
            to[3] = (uint8_t)std::lround(std::clamp(ao, 0.0f, 1.0f) * 255);
        }
    }
}

// `canvas` faded towards `to`, which is the same picture with more on it, by `amount`, and where there is a `mask`,
// by as much less as it says.
void Fade(psd::Picture *canvas, const psd::Picture &to, float amount, const psd::Plane *mask = nullptr) {
    psd::Picture out;
    out.at = to.at;
    out.bgra.assign(to.bgra.size(), 0);
    for (int y = to.at.top; y < to.at.bottom; ++y)
        for (int x = to.at.left; x < to.at.right; ++x) {
            const size_t i = ((size_t)(y - to.at.top) * to.at.width() + (x - to.at.left)) * 4;
            const uint8_t *t = &to.bgra[i];
            const bool in = y >= canvas->at.top && y < canvas->at.bottom && x >= canvas->at.left && x < canvas->at.right;
            const uint8_t none[4] = {0, 0, 0, 0};
            const uint8_t *c = in ? &canvas->bgra[((size_t)(y - canvas->at.top) * canvas->at.width() + (x - canvas->at.left)) * 4] : none;
            float by = amount;
            if (mask) {
                const bool on = y >= mask->at.top && y < mask->at.bottom && x >= mask->at.left && x < mask->at.right;
                by *= (on ? mask->values[(size_t)(y - mask->at.top) * mask->at.width() + (x - mask->at.left)] : mask->outside) / 255.0f;
            }
            const float ac = c[3] / 255.0f * (1 - by), at = t[3] / 255.0f * by, a = ac + at;
            if (a <= 0) continue;
            for (int k = 0; k < 3; ++k) out.bgra[i + k] = (uint8_t)std::lround(std::clamp((c[k] * ac + t[k] * at) / a, 0.0f, 255.0f));
            out.bgra[i + 3] = (uint8_t)std::lround(std::clamp(a, 0.0f, 1.0f) * 255);
        }
    *canvas = std::move(out);
}

// The colours `p` makes, in `mode`, over what is under it, as colours of its own: put down as normal over that
// it looks as Photoshop draws it, and it stays so when what is under it moves. `opacity` is the layer's own.
void Bake(psd::Picture *p, const psd::Picture &under, uint32_t mode, float opacity) {
    for (int y = p->at.top; y < p->at.bottom; ++y)
        for (int x = p->at.left; x < p->at.right; ++x) {
            uint8_t *to = &p->bgra[((size_t)(y - p->at.top) * p->at.width() + (x - p->at.left)) * 4];
            const bool in = y >= under.at.top && y < under.at.bottom && x >= under.at.left && x < under.at.right;
            const uint8_t *from = in ? &under.bgra[((size_t)(y - under.at.top) * under.at.width() + (x - under.at.left)) * 4] : nullptr;
            const float ab = from ? from[3] / 255.0f : 0;
            if (ab <= 0 || !to[3]) continue;
            const float cs[3] = {to[2] / 255.0f, to[1] / 255.0f, to[0] / 255.0f}, cb[3] = {from[2] / 255.0f, from[1] / 255.0f, from[0] / 255.0f};
            float blended[3];
            if (Weakens(mode)) {
                // The colours that, covering as much as these and shown at the layer's opacity, come to what the mode
                // makes; where none are bright or dark enough for that, they cover more.
                Over(mode, cb, cs, to[3] / 255.0f * opacity, blended);
                float cover = to[3] / 255.0f;
                for (int k = 0; k < 3 && opacity > 0; ++k) {
                    const float change = blended[k] - cb[k], room = change > 0 ? 1 - cb[k] : cb[k];
                    if (room > 0) cover = std::max(cover, std::min(1.0f, std::fabs(change) / room / opacity));
                }
                to[3] = (uint8_t)std::lround(cover * 255);
                for (int k = 0; k < 3; ++k) blended[k] = cb[k] + (opacity > 0 ? (blended[k] - cb[k]) / (cover * opacity) : 0);
            } else {
                Blend(mode, cb, cs, blended);
            }
            for (int k = 0; k < 3; ++k) to[2 - k] = (uint8_t)std::lround(std::clamp((1 - ab) * cs[k] + ab * blended[k], 0.0f, 1.0f) * 255);
        }
}

// Photoshop fades what a dodge or a burn made by the layer's mask, while a scene's layer, which has the mask in its
// transparency, dodges by less there. So `p`, which has `masks` in it already, is given the colours that make of what is
// under it now what Photoshop makes.
void FadeByMasks(psd::Picture *p, const psd::Picture &under, uint32_t mode, float opacity, const std::vector<psd::Plane> &masks) {
    if (opacity <= 0) return;
    for (int y = p->at.top; y < p->at.bottom; ++y)
        for (int x = p->at.left; x < p->at.right; ++x) {
            float m = 1;
            for (const psd::Plane &mask : masks) {
                const bool in = y >= mask.at.top && y < mask.at.bottom && x >= mask.at.left && x < mask.at.right;
                m *= (in ? mask.values[(size_t)(y - mask.at.top) * mask.at.width() + (x - mask.at.left)] : mask.outside) / 255.0f;
            }
            uint8_t *to = &p->bgra[((size_t)(y - p->at.top) * p->at.width() + (x - p->at.left)) * 4];
            const bool in = y >= under.at.top && y < under.at.bottom && x >= under.at.left && x < under.at.right;
            const uint8_t *from = in ? &under.bgra[((size_t)(y - under.at.top) * under.at.width() + (x - under.at.left)) * 4] : nullptr;
            if (m <= 0 || m >= 1 || !to[3] || !from || !from[3]) continue;
            const float was = std::min(1.0f, to[3] / 255.0f / m);  // what it covers without its masks
            float strength[3], cover = to[3] / 255.0f;
            for (int k = 0; k < 3; ++k) {
                // A burn is a dodge of the colours' opposites.
                const float b = mode == kDodge ? from[k] / 255.0f : 1 - from[k] / 255.0f, s = mode == kDodge ? to[k] / 255.0f : 1 - to[k] / 255.0f;
                const float wanted = b + m * (Dodge(b, was * s * opacity) - b);
                strength[k] = wanted > 0 && b > 0 ? std::min(1.0f, (1 - b / wanted) / opacity) : was * s * m;
                cover = std::max(cover, strength[k]);
            }
            to[3] = (uint8_t)std::lround(cover * 255);
            for (int k = 0; k < 3; ++k) {
                const float s = std::min(1.0f, strength[k] * 255 / std::max<float>(to[3], 1));
                to[k] = (uint8_t)std::lround((mode == kDodge ? s : 1 - s) * 255);
            }
        }
}

// The colours that `p`, as much as it covers, puts down as normal over `under` to make `over`: what was drawn over
// `under` from what `p` was drawn from, with modes that worked with it.
void Unmix(psd::Picture *p, const psd::Picture &over, const psd::Picture &under) {
    const auto at = [](const psd::Picture &q, int x, int y) -> const uint8_t * {
        if (y < q.at.top || y >= q.at.bottom || x < q.at.left || x >= q.at.right) return nullptr;
        return &q.bgra[((size_t)(y - q.at.top) * q.at.width() + (x - q.at.left)) * 4];
    };
    for (int y = p->at.top; y < p->at.bottom; ++y)
        for (int x = p->at.left; x < p->at.right; ++x) {
            uint8_t *c = &p->bgra[((size_t)(y - p->at.top) * p->at.width() + (x - p->at.left)) * 4];
            const uint8_t *r = at(over, x, y), *b = at(under, x, y);
            if (!c[3] || !r) continue;
            const float a = c[3] / 255.0f, ab = b ? b[3] / 255.0f : 0, ar = r[3] / 255.0f;
            for (int k = 0; k < 3; ++k) {
                // In light weighted by cover: what is over less what shows of what was under, by what covers.
                const float wanted = r[k] / 255.0f * ar - (b ? b[k] / 255.0f * ab : 0) * (1 - a);
                c[k] = (uint8_t)std::lround(std::clamp(wanted / a, 0.0f, 1.0f) * 255);
            }
        }
}

// Whether something drawn by `ops` works with what is under it by a mode other than normal.
bool HasModes(const std::vector<Op> &ops) {
    for (const Op &op : ops)
        if ((op.blend != kNormal && op.blend != kPass && op.blend != kDissolve) || HasModes(op.inside)) return true;
    return false;
}

void ApplyMask(psd::Picture *p, const psd::Plane &mask) {
    for (int y = p->at.top; y < p->at.bottom; ++y)
        for (int x = p->at.left; x < p->at.right; ++x) {
            const bool in = y >= mask.at.top && y < mask.at.bottom && x >= mask.at.left && x < mask.at.right;
            const uint8_t v = in ? mask.values[(size_t)(y - mask.at.top) * mask.at.width() + (x - mask.at.left)] : mask.outside;
            uint8_t &a = p->bgra[((size_t)(y - p->at.top) * p->at.width() + (x - p->at.left)) * 4 + 3];
            a = (uint8_t)((a * v + 127) / 255);
        }
}

void Trim(psd::Picture *p) {
    const int w = p->at.width(), h = p->at.height();
    int top = h, left = w, bottom = -1, right = -1;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            if (p->bgra[((size_t)y * w + x) * 4 + 3]) {
                top = std::min(top, y), bottom = std::max(bottom, y);
                left = std::min(left, x), right = std::max(right, x);
            }
    if (bottom < 0) {
        *p = {};
        return;
    }
    if (top == 0 && left == 0 && bottom == h - 1 && right == w - 1) return;
    const int nw = right - left + 1, nh = bottom - top + 1;
    std::vector<uint8_t> cut((size_t)nw * nh * 4);
    for (int y = 0; y < nh; ++y) memcpy(&cut[(size_t)y * nw * 4], &p->bgra[((size_t)(y + top) * w + left) * 4], (size_t)nw * 4);
    p->at = {p->at.top + top, p->at.left + left, p->at.top + bottom + 1, p->at.left + right + 1};
    p->bgra = std::move(cut);
}

class Drawer {
public:
    Drawer(const uint8_t *bytes, size_t size, const psd::Document &d, const psd::Grid &grid, const std::atomic<bool> *cancel,
           const std::function<void(double)> &progress)
        : bytes_(bytes), size_(size), d_(d), grid_(grid), cancel_(cancel), progress_(progress), all_(std::max<uint64_t>(1, psd::WorkOf(d))) {}

    bool failed = false;  // damaged, or stopped
    std::vector<const psd::Layer *> drewNothing;  // layers whose pixels came to nothing

    // What `ops` draw, put down on `canvas`.
    void Draw(const std::vector<Op> &ops, psd::Picture *canvas) {
        for (const Op &op : ops) {
            if (failed) return;
            psd::Picture p;
            if (op.whole && op.layer && op.layer->blend == kPass && op.blend == kNormal && !op.clip) {
                // A group passing through puts what it holds down on what is under it, faded in by its opacity and
                // its mask.
                const bool masked = op.layer->mask.present && !op.layer->mask.disabled;
                if (!masked && op.opacity >= 1) {
                    Draw(op.inside, canvas);
                    continue;
                }
                psd::Picture inside = *canvas;
                Draw(op.inside, &inside);
                psd::Plane plane;
                if (masked && !psd::DecodeMask(bytes_, size_, d_, *op.layer, grid_, &plane, cancel_)) failed = true;
                if (failed) return;
                Fade(canvas, inside, op.opacity, masked ? &plane : nullptr);
                continue;
            }
            if (op.whole) {
                Draw(op.inside, &p);
                if (op.layer) Mask(*op.layer, &p);
            } else {
                if (cancel_ && cancel_->load()) {
                    failed = true;
                    return;
                }
                if (!psd::DecodeLayer(bytes_, size_, d_, *op.layer, grid_, &p, cancel_)) {
                    ALOG(L"project: the layer \"%s\" of the Photoshop file cannot be read", op.layer->name.c_str());
                    failed = true;
                    return;
                }
                if (p.at.empty()) drewNothing.push_back(op.layer);
                if (op.fill < 1)
                    for (size_t i = 0; i < p.bgra.size(); ++i)
                        if (i % 4 != 3) p.bgra[i] = (uint8_t)std::lround(op.neutral * 255 + op.fill * (p.bgra[i] - op.neutral * 255));
                done_ += WorkOfLayer(*op.layer);
                if (progress_) progress_(0.05 + 0.85 * std::min(1.0, (double)done_ / all_));
            }
            Put(canvas, p, op.blend, op.opacity, op.clip);
        }
    }
    // The masks of `layers`, those that have one.
    std::vector<psd::Plane> Masks(std::vector<const psd::Layer *> layers) {
        std::vector<psd::Plane> out;
        for (const psd::Layer *l : layers) {
            if (failed || !l || !l->mask.present || l->mask.disabled) continue;
            out.emplace_back();
            if (!psd::DecodeMask(bytes_, size_, d_, *l, grid_, &out.back(), cancel_)) failed = true;
        }
        return out;
    }
    void Mask(const psd::Layer &group, psd::Picture *p) {
        if (failed || p->at.empty() || !group.mask.present || group.mask.disabled) return;
        psd::Plane plane;
        if (!psd::DecodeMask(bytes_, size_, d_, group, grid_, &plane, cancel_)) {
            failed = true;
            return;
        }
        ApplyMask(p, plane);
    }

private:
    uint64_t WorkOfLayer(const psd::Layer &l) const {
        const psd::Rect canvas{0, 0, d_.height, d_.width};
        return (uint64_t)l.rect.width() * l.rect.And(canvas).height();
    }
    const uint8_t *bytes_;
    size_t size_;
    const psd::Document &d_;
    psd::Grid grid_;
    const std::atomic<bool> *cancel_;
    std::function<void(double)> progress_;
    uint64_t all_, done_ = 0;
};

// The canvas, from its corner, at full size: what the ops of a picture can cover.
psd::Rect Reach(const std::vector<Op> &ops, const psd::Rect &canvas) {
    psd::Rect r;
    for (const Op &op : ops) {
        const psd::Rect o = op.whole ? Reach(op.inside, canvas) : op.layer->rect.And(canvas);
        if (o.empty() || op.clip) continue;
        r = r.empty() ? o : psd::Rect{std::min(r.top, o.top), std::min(r.left, o.left), std::max(r.bottom, o.bottom), std::max(r.right, o.right)};
    }
    return r;
}
uint64_t Bytes(const std::vector<Item> &items, const psd::Rect &canvas) {
    uint64_t all = 0;
    for (const Item &it : items) {
        if (it.group) {
            all += Bytes(it.children, canvas);
            continue;
        }
        const psd::Rect r = Reach(it.ops, canvas);
        if (!r.empty()) all += scenedraft::VideoBytes(r.width(), r.height(), scenedraft::Format::Color);
    }
    return all;
}

std::wstring Problem(psd::Problem p, const psd::Document &d) {
    switch (p) {
    case psd::Problem::NotPsd: return i18n::Tr("psd.refused.not_psd");
    case psd::Problem::Mode: {
        static const char *const kModes[] = {"psd.mode.bitmap", "", "psd.mode.indexed", "", "psd.mode.cmyk",
                                             "", "", "psd.mode.multichannel", "psd.mode.duotone", "psd.mode.lab"};
        const char *key = d.mode >= 0 && d.mode < 10 && *kModes[d.mode] ? kModes[d.mode] : "psd.mode.other";
        return i18n::Tr("psd.refused.mode", {{L"mode", i18n::Tr(key)}});
    }
    case psd::Problem::Depth: return i18n::Tr("psd.refused.depth", {{L"n", std::to_wstring(d.depth)}});
    case psd::Problem::TooLarge:
        return i18n::Tr("psd.refused.size", {{L"width", std::to_wstring(d.width)}, {L"height", std::to_wstring(d.height)}});
    case psd::Problem::TooMany: return i18n::Tr("psd.refused.layers");
    default: return i18n::Tr("psd.refused.damaged");
    }
}

}  // namespace

bool IsPsd(const std::wstring &path) {
    const size_t dot = path.find_last_of(L".\\/");
    if (dot == std::wstring::npos || path[dot] != L'.') return false;
    const std::wstring ext = path.substr(dot + 1);
    return CompareStringOrdinal(ext.c_str(), -1, L"psd", -1, TRUE) == CSTR_EQUAL || CompareStringOrdinal(ext.c_str(), -1, L"psb", -1, TRUE) == CSTR_EQUAL;
}

psd::Grid GridFor(const psd::Document &d, uint64_t bytes) {
    int w = 0, h = 0;
    image::FitSize((uint32_t)d.width, (uint32_t)d.height, &w, &h);
    psd::Grid g;
    g.width = std::max(w, 1);
    g.height = std::max(h, 1);
    // What the pictures take shrinks with the square of the scale.
    const double scale = std::min((double)g.width / d.width, (double)g.height / d.height);
    const double budget = (double)scenedraft::kMaxVideoBytes * 0.9, taken = (double)bytes * scale * scale;
    if (taken > budget) {
        const double less = scale * std::sqrt(budget / taken);
        g.width = std::clamp((int)std::floor(d.width * less), 1, g.width);
        g.height = std::clamp((int)std::floor(d.height * less), 1, g.height);
    }
    return g;
}

bool MakeFrom(const uint8_t *bytes, size_t size, const std::wstring &name, const sceneedit::Keep &keep, const std::atomic<bool> *cancel,
              const std::function<void(double)> &progress, Made *out, std::wstring *why) {
    *out = {};
    why->clear();
    psd::Document d;
    if (const psd::Problem p = psd::Read(bytes, size, &d); p != psd::Problem::None) {
        ALOG(L"project: a Photoshop file is refused (%d; %d x %d, mode %d, %d bits)", (int)p, d.width, d.height, d.mode, d.depth);
        *why = Problem(p, d);
        return false;
    }
    if (psd::WorkOf(d) > kMostWork) {
        ALOG(L"project: a Photoshop file asks for %llu pixels of work -- refused", (unsigned long long)psd::WorkOf(d));
        *why = Problem(psd::Problem::TooLarge, d);
        return false;
    }
    if (progress) progress(0.02);
    Planner planner;
    std::vector<Item> items = planner.Items(d.layers, {});
    Shallow(&items, 0, &planner.notes);
    const psd::Rect canvas{0, 0, d.height, d.width};
    const psd::Grid grid = GridFor(d, Bytes(items, canvas) + scenedraft::VideoBytes(d.width, d.height, scenedraft::Format::Color));
    const psd::Rect whole{0, 0, grid.height, grid.width};
    ALOG(L"project: a Photoshop file of %d x %d, %d bits, is drawn at %d x %d", d.width, d.height, d.depth, grid.width, grid.height);
    Drawer drawer(bytes, size, d, grid, cancel, progress);
    const auto stopped = [&] {
        if (!cancel || !cancel->load()) *why = i18n::Tr("psd.refused.damaged");
        return false;
    };

    // The background: the lowest layer when it covers the canvas as Photoshop's own does, otherwise white.
    psd::Picture background;
    if (!items.empty()) {
        Item &low = items.front();
        if (!low.group && !low.hidden && low.blend == kNormal && low.opacity >= 1 && low.masks.empty()) {
            psd::Picture p;
            drawer.Draw(low.ops, &p);
            if (drawer.failed) return stopped();
            bool covers = p.at == whole;
            for (size_t i = 3; covers && i < p.bgra.size(); i += 4) covers = p.bgra[i] == 255;
            if (covers) {
                background = std::move(p);
                items.erase(items.begin());
            }
        }
    }
    if (background.at.empty()) {
        background.at = whole;
        background.bgra.assign((size_t)whole.width() * whole.height() * 4, 255);
    }

    // What there is more of than a scene may have.
    const auto pictures = [&] { return Pictures(items) + 1 > sg::kMaxImages; };
    const auto nodes = [&] { return Nodes(items) + 1 > sg::kMaxNodes; };
    while (pictures() || nodes()) {
        std::vector<Item> *in = nullptr;
        size_t at = 0;
        if (MostHidden(&items, &in, &at)) {
            planner.notes.Add(Note::LimitHidden, (*in)[at].name);
            in->erase(in->begin() + (std::ptrdiff_t)at);
            continue;
        }
        size_t depth = 0;
        if (Item *g = Deepest(&items, 1, pictures(), nodes(), &depth)) {
            planner.notes.Add(Note::LimitGroup, g->name);
            Whole(g);
            continue;
        }
        planner.notes.Add(Note::LimitBackground, items.front().name);
        drawer.Draw(OpsOf({items.front()}), &background);
        if (drawer.failed) return stopped();
        items.erase(items.begin());
    }

    const auto kept = [&](psd::Picture &p) {
        scenedraft::Pixels pixels{scenedraft::Format::Color, p.at.width(), p.at.height(), std::move(p.bgra)};
        p = {};
        return keep(pixels);
    };
    // Each picture drawn, put down on what is under it, kept and let go of before the next. `under` is what the
    // layers of the list are drawn over: everything before them, or for a group drawn apart (one with an opacity
    // or a mode of its own), nothing but what it holds; with `shown` false, they are hidden and put nothing down.
    // `apart` is true in a group that passes through in Photoshop but that a scene draws apart, being faded: a
    // mode in it would work there only with what the group holds, so it is given the colours it makes in Photoshop.
    bool unkept = false;
    const std::function<std::vector<sceneedit::Brought>(const std::vector<Item> &, psd::Picture *, bool, bool)> bring =
        [&](const std::vector<Item> &list, psd::Picture *under, bool shown, bool apart) {
            std::vector<sceneedit::Brought> brought;
            for (const Item &it : list) {
                if (drawer.failed || unkept) break;
                sceneedit::Brought b;
                b.name = it.name;
                b.hidden = it.hidden;
                b.opacity = it.opacity;
                const wchar_t *blend = SceneBlend(it.blend);
                b.blend = blend ? blend : L"";
                const bool drawn = shown && !it.hidden;
                if (it.group) {
                    b.group = true;
                    if (it.opacity >= 1 && b.blend.empty()) {
                        b.children = bring(it.children, under, drawn, apart);
                    } else if (it.through) {
                        // Photoshop draws what a group passing through holds over what is under it, and then fades
                        // that in by the group's opacity.
                        psd::Picture inside = *under;
                        b.children = bring(it.children, &inside, drawn, true);
                        if (drawn) Fade(under, inside, it.opacity);
                    } else {
                        psd::Picture own;
                        b.children = bring(it.children, &own, drawn, false);
                        if (drawn) Put(under, own, it.blend, it.opacity, false);
                    }
                    if (b.children.empty()) continue;
                } else {
                    psd::Picture p;
                    drawer.Draw(it.ops, &p);
                    // A group passing through made one picture: what modes in it made with what is under it.
                    if (it.through && HasModes(it.ops) && !p.at.empty()) {
                        psd::Picture over;
                        over.at = p.at.And(under->at);
                        if (!over.at.empty()) {
                            over.bgra.resize((size_t)over.at.width() * over.at.height() * 4);
                            for (int y = over.at.top; y < over.at.bottom; ++y)
                                memcpy(&over.bgra[(size_t)(y - over.at.top) * over.at.width() * 4],
                                       &under->bgra[((size_t)(y - under->at.top) * under->at.width() + (over.at.left - under->at.left)) * 4],
                                       (size_t)over.at.width() * 4);
                        }
                        drawer.Draw(it.ops, &over);
                        if (!drawer.failed) Unmix(&p, over, *under);
                    }
                    for (const psd::Layer *g : it.masks) drawer.Mask(*g, &p);
                    if (it.blend == kDodge || it.blend == kBurn) {
                        std::vector<const psd::Layer *> masks = it.masks;
                        if (!it.ops.empty()) masks.push_back(it.ops[0].layer);
                        FadeByMasks(&p, *under, it.blend, it.opacity, drawer.Masks(std::move(masks)));
                    }
                    if (drawer.failed) break;
                    Trim(&p);
                    if (p.at.empty()) continue;
                    // What the scene cannot blend is given the colours it makes over what is under it now.
                    uint32_t mode = it.blend;
                    if (!blend || (apart && !b.blend.empty())) {
                        if (blend) planner.notes.Add(Note::FadedGroup, it.name);
                        Bake(&p, *under, it.blend, it.opacity);
                        mode = kNormal;
                        b.blend.clear();
                    }
                    if (drawn) Put(under, p, mode, it.opacity, false);
                    b.x = p.at.left;
                    b.y = p.at.top;
                    b.width = p.at.width();
                    b.height = p.at.height();
                    b.pixels = kept(p);
                    if (b.pixels.empty()) unkept = true;
                }
                brought.push_back(std::move(b));
            }
            return brought;
        };
    psd::Picture flat = background;
    const std::vector<sceneedit::Brought> layers = bring(items, &flat, true, false);
    if (drawer.failed) return stopped();
    // The project's picture: the one the file keeps of itself, or else the scene at rest.
    psd::Picture own;
    if (psd::DecodeComposite(bytes, size, d, grid, &own, cancel)) flat = std::move(own);
    else if (cancel && cancel->load()) return stopped();
    for (const psd::Layer *f : planner.fills)
        if (std::find(drawer.drewNothing.begin(), drawer.drewNothing.end(), f) != drawer.drewNothing.end()) planner.notes.Add(Note::Fill, f->name);
    const int w = background.at.width(), h = background.at.height();
    const std::wstring ground = kept(background);
    if (unkept || ground.empty()) {
        *why = i18n::Tr("project.refused.disk");
        return false;
    }
    out->scene = sceneedit::FromLayers(name, ground, w, h, layers);
    if (!out->scene) {
        ALOG(L"project: the scene of a Photoshop file is refused: %s", out->scene.why.c_str());
        *why = out->scene.why;
        return false;
    }
    out->picture.width = flat.at.width();
    out->picture.height = flat.at.height();
    out->picture.bgra = std::move(flat.bgra);
    for (size_t i = 3; i < out->picture.bgra.size(); i += 4) out->picture.bgra[i] = 255;
    out->notes = planner.notes.Sentences();
    if (grid.width < d.width)
        out->notes.push_back(i18n::Tr("psd.note.smaller", {{L"width", std::to_wstring(d.width)}, {L"height", std::to_wstring(d.height)},
                                                           {L"to_width", std::to_wstring(grid.width)}, {L"to_height", std::to_wstring(grid.height)}}));
    if (progress) progress(1.0);
    return true;
}

namespace {

struct Guard {
    const uint8_t *bytes;
    size_t size;
    const std::wstring *name;
    const sceneedit::Keep *keep;
    const std::atomic<bool> *cancel;
    const std::function<void(double)> *progress;
    Made *out;
    std::wstring *why;
    bool ok;
};

void Unguarded(Guard *g) { g->ok = MakeFrom(g->bytes, g->size, *g->name, *g->keep, g->cancel, *g->progress, g->out, g->why); }

// A file mapped into memory can go while it is read (a network drive gone): that is a damaged file, not a crash.
bool Guarded(Guard *g) {
    __try {
        Unguarded(g);
        return true;
    } __except (GetExceptionCode() == EXCEPTION_IN_PAGE_ERROR ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) {
        return false;
    }
}

}  // namespace

bool Make(const std::wstring &path, const std::wstring &name, const sceneedit::Keep &keep, const std::atomic<bool> *cancel,
          const std::function<void(double)> &progress, Made *out, std::wstring *why) {
    *out = {};
    // Nobody writes to it while it is read.
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        ALOG(L"project: %s cannot be opened (%lu)", path.c_str(), GetLastError());
        *why = i18n::Tr("psd.refused.open");
        return false;
    }
    LARGE_INTEGER length{};
    HANDLE mapping = nullptr;
    const uint8_t *view = nullptr;
    bool ok = false;
    if (!GetFileSizeEx(file, &length) || length.QuadPart < 26) {
        *why = i18n::Tr("psd.refused.not_psd");
    } else if ((uint64_t)length.QuadPart > psd::kMaxFileBytes) {
        *why = i18n::Tr("psd.refused.file_size");
    } else if (!(mapping = CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr)) ||
               !(view = (const uint8_t *)MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0))) {
        ALOG(L"project: %s cannot be mapped (%lu)", path.c_str(), GetLastError());
        *why = i18n::Tr("psd.refused.open");
    } else {
        Guard g{view, (size_t)length.QuadPart, &name, &keep, cancel, &progress, out, why, false};
        if (Guarded(&g)) {
            ok = g.ok;
        } else {
            ALOG(L"project: %s could not be read to its end", path.c_str());
            *out = {};
            *why = i18n::Tr("psd.refused.damaged");
        }
    }
    if (view) UnmapViewOfFile(view);
    if (mapping) CloseHandle(mapping);
    CloseHandle(file);
    return ok;
}

}  // namespace app::psdproject
