#include "parts.h"

#include <algorithm>
#include <utility>

#include "animelogon/bitmap.h"
#include "animelogon/blur.h"
#include "animelogon/layers.h"
#include "animelogon/resolve.h"
#include "animelogon/scenegraph.h"

#include "library.h"
#include "pictures.h"

using namespace animelogon;

namespace app {

size_t Division::LevelOf(size_t n) const {
    return (size_t)std::count_if(cuts.begin(), cuts.end(), [n](const Cut &c) { return c.over <= n; });
}

std::vector<std::wstring> Division::Layers() const {
    std::vector<std::wstring> ids;
    for (const Cut &c : cuts) ids.push_back(c.layer);
    return ids;
}

Division Division::For(const theme::Theme &theme) const {
    Division d;
    d.scene = scene;
    d.plugin = plugin;
    size_t from = 0;
    for (const Cut &c : cuts) {
        const size_t to = std::min(c.over, theme.components.size());
        const bool shown = std::any_of(theme.components.begin() + (ptrdiff_t)from, theme.components.begin() + (ptrdiff_t)to,
                                       [](const theme::Instance &i) { return i.visible; });
        from = to;
        if (shown) d.cuts.push_back(c);
        else if (!d.cuts.empty()) d.cuts.back().own.insert(d.cuts.back().own.end(), c.own.begin(), c.own.end());
    }
    return d;
}

std::vector<Covering> Division::Coverings() const {
    std::vector<Covering> all;
    for (size_t k = 0; plugin && k < cuts.size(); ++k) all.push_back({cuts[k].channel, k + 1 < cuts.size() ? cuts[k + 1].channel : -1});
    return all;
}

Division DivisionOf(const Library &library, const std::wstring &themeId, const theme::Theme &theme) {
    Division d;
    if (theme.layers.empty() || (!theme.layers.front().own && !theme.layers.front().OfScene())) return d;
    WallpaperKind kind = WallpaperKind::Image;
    std::vector<std::wstring> nodes;
    const auto &all = library.wallpapers();
    const auto w = std::find_if(all.begin(), all.end(), [&](const WallpaperInfo &i) { return i.id == theme.wallpaper; });
    if (theme.layers.front().plugins) {
        if (w == all.end() || !TakesLayers(*w)) return d;
        d.plugin = true;
        kind = w->kind;
        nodes = PluginNodes(*w);
    } else if (!theme.layers.front().own) {
        d.scene = true;
        kind = WallpaperKind::Scene;
        scenegraph::Document scene;
        if (library.stores().LayersPass(themeId)) {
            nodes.push_back(L"");
            for (const theme::Layer &l : theme.layers) nodes.push_back(l.id);
        } else if (library.LoadScene(themeId, &scene)) {
            for (const scenegraph::Node &n : scene.nodes) nodes.push_back(n.id);
        } else {
            return d;
        }
    } else {
        if (w == all.end() || !TakesLayers(*w)) return d;
        kind = w->kind;
    }
    const std::vector<size_t> at = DividedAt(theme, kind, nodes);
    for (size_t k = 0; k < at.size(); ++k) {
        Division::Cut c{theme.layers[at[k]].id, theme.layers[at[k]].over, {}};
        if (d.plugin) c.channel = (int)(std::find(nodes.begin() + 1, nodes.end(), c.layer) - nodes.begin()) - 1;
        for (size_t l = at[k]; !d.scene && !d.plugin && l < (k + 1 < at.size() ? at[k + 1] : theme.layers.size()); ++l) c.own.push_back(theme.layers[l].shape);
        d.cuts.push_back(std::move(c));
    }
    return d;
}

namespace {

Picture Opaque(const Picture &piece, bool cover) {
    Picture p = piece;
    for (size_t i = 0; i < p.bgra.size(); i += 4) {
        if (cover) p.bgra[i] = p.bgra[i + 1] = p.bgra[i + 2] = p.bgra[i + 3];
        p.bgra[i + 3] = 255;
    }
    return p;
}

// `to` each part of `from`, where `to` makes one opaque picture of another. What is done to a piece by itself is not
// what is done to it on what it lies over, where the two meet. So it is done to what is there up to each piece, and the
// light of a piece is what its cover does not let through of that: laid over one another, they are just what `to` makes
// of them together.
template <class To>
bool Through(const Parts &from, const To &to, Parts *out) {
    Parts made;
    made.placed = from.placed;
    Picture there = from.back, under, over, cover;
    if (!to(there, &under)) return false;
    made.back = under;
    for (const Picture &piece : from.pieces) {
        layers::LayOver(there.bgra.data(), piece.bgra.data(), piece.bgra.size() / 4);
        if (!to(there, &over) || !to(Opaque(piece, true), &cover)) return false;
        for (size_t i = 0; i < over.bgra.size(); i += 4) {
            const int a = cover.bgra[i];
            for (int c = 0; c < 3; ++c) cover.bgra[i + c] = (uint8_t)std::max(0, over.bgra[i + c] - (under.bgra[i + c] * (255 - a) + 127) / 255);
            cover.bgra[i + 3] = (uint8_t)a;
        }
        made.pieces.push_back(cover);
        under = std::move(over);
    }
    *out = std::move(made);
    return true;
}

bool Stretch(const Picture &from, UINT width, UINT height, Picture *out) { return PlaceWallpaper(from, Scaling::Stretch, width, height, out); }

// A piece by itself, its light and its cover each as `to` makes it.
template <class To>
bool Each(const Picture &piece, const To &to, Picture *out) {
    Picture cover;
    if (!to(Opaque(piece, false), out) || !to(Opaque(piece, true), &cover)) return false;
    for (size_t i = 0; i < out->bgra.size(); i += 4) out->bgra[i + 3] = cover.bgra[i];
    return true;
}

}  // namespace

CoverChannel ChannelAt(int channel) {
    // R for the lowest layer, then G, B and A; the pixel lies B G R A.
    static constexpr size_t kAt[pluginipc::kCoverChannels] = {2, 1, 0, 3};
    return {(size_t)channel / pluginipc::kCoverChannels, kAt[channel % pluginipc::kCoverChannels]};
}

uint8_t CoveredBy(int of, int above) {
    if (of <= above) return 0;
    return (uint8_t)((255 * (of - above) + (255 - above) / 2) / (255 - above));
}

Parts PartsOf(int width, int height, const std::vector<uint8_t> &back, const std::vector<scene::PiecePixels> &pieces) {
    Parts p;
    const size_t bytes = (size_t)std::max(0, width) * std::max(0, height) * 4;
    if (!bytes || back.size() != bytes) return p;
    p.back = {(UINT)width, (UINT)height, back};
    for (const scene::PiecePixels &from : pieces) {
        Picture to{(UINT)width, (UINT)height, std::vector<uint8_t>(bytes, 0)};
        const size_t row = (size_t)std::max(0L, from.area.right - from.area.left) * 4;
        for (LONG y = from.area.top; row && y < from.area.bottom; ++y)
            std::copy_n(from.bgra.data() + row * (size_t)(y - from.area.top), row, to.bgra.data() + ((size_t)y * width + from.area.left) * 4);
        p.pieces.push_back(std::move(to));
    }
    return p;
}

std::vector<uint8_t> WholeBitmap(const plugin::Layers &frame) {
    std::vector<uint8_t> bmp = bitmap::Build(frame.width, frame.height, frame.back.data(), frame.back.size());
    for (const scene::PiecePixels &p : frame.pieces) {
        const size_t wide = (size_t)std::max(0L, p.area.right - p.area.left);
        for (LONG y = p.area.top; !bmp.empty() && wide && y < p.area.bottom; ++y)
            layers::LayOver(&bmp[bitmap::kHeaderBytes + ((size_t)y * frame.width + p.area.left) * 4], &p.bgra[(size_t)(y - p.area.top) * wide * 4], wide);
    }
    return bmp;
}

Picture PieceOf(const files::Shape &own, UINT width, UINT height) {
    const Picture all{(UINT)own.width, (UINT)own.height, layers::PlaceOwn(own, 0, 0, own.width, own.height, own.width, own.height)};
    Picture p;
    if (!Each(all, [&](const Picture &from, Picture *to) { return Stretch(from, width, height, to); }, &p)) p = {};
    return p;
}

bool ScaleParts(const Parts &from, UINT width, UINT height, Parts *out) {
    if (from.back.width == width && from.back.height == height) {
        *out = from;
        return true;
    }
    if (!from.covers.empty()) {
        const auto stretch = [&](const Picture &p, Picture *to) { return Stretch(p, width, height, to); };
        Parts made;
        made.placed = from.placed;
        made.coverings = from.coverings;
        if (!stretch(from.back, &made.back)) return false;
        for (const Picture &cover : from.covers)
            if (!Each(cover, stretch, &made.covers.emplace_back())) return false;
        *out = std::move(made);
        return true;
    }
    return Through(from, [&](const Picture &p, Picture *to) { return Stretch(p, width, height, to); }, out);
}

bool PlaceParts(const Parts &from, Scaling fit, Focus focus, float brightness, float blurPercent, UINT width, UINT height,
                const std::vector<Screen> &screens, Parts *out) {
    Parts made;
    const auto place = [&](const Picture &p, Picture *to) { return PlaceWallpaper(p, from.placed ? Scaling::Stretch : fit, width, height, to, focus); };
    if (!from.covers.empty()) {
        std::vector<Picture> covers(from.covers.size());
        if (!place(from.back, &made.back)) return false;
        for (size_t n = 0; n < covers.size(); ++n)
            if (!Each(from.covers[n], place, &covers[n])) return false;
        ApplyBrightness(made.back.bgra.data(), made.back.bgra.size() / 4, 4, brightness);
        if (blurPercent > 0.0f) {
            BlurWallpaper(made.back.bgra.data(), width, height, blurPercent, screens);
            for (Picture &cover : covers) {
                const Picture sharp = std::move(cover);
                Each(sharp, [&](const Picture &p, Picture *to) {
                    *to = p;
                    BlurWallpaper(to->bgra.data(), width, height, blurPercent, screens);
                    return true;
                }, &cover);
            }
        }
        made.placed = true;
        for (const Covering &c : from.coverings) {
            Picture &piece = made.pieces.emplace_back(Picture{width, height, std::vector<uint8_t>((size_t)width * height * 4, 0)});
            const CoverChannel of = ChannelAt(c.of), above = ChannelAt(std::max(0, c.above));
            const uint8_t *ofs = &covers[of.picture].bgra[of.byte], *aboves = c.above < 0 ? nullptr : &covers[above.picture].bgra[above.byte];
            for (size_t i = 0; i < piece.bgra.size(); i += 4) {
                const int a = CoveredBy(ofs[i], aboves ? aboves[i] : 0);
                if (!a) continue;
                for (int k = 0; k < 3; ++k) piece.bgra[i + k] = (uint8_t)((made.back.bgra[i + k] * a + 127) / 255);
                piece.bgra[i + 3] = (uint8_t)a;
            }
        }
        *out = std::move(made);
        return true;
    }
    if (from.whole) {
        // The pieces are taken off where the picture is already as large as it is shown: what is got back from under
        // them is never made smaller together with what is beside it.
        if (!place(from.back, &made.back)) return false;
        for (const Picture &piece : from.pieces)
            if (!Each(piece, place, &made.pieces.emplace_back())) return false;
        for (size_t k = made.pieces.size(); k-- > 0;) layers::TakeOff(made.back.bgra.data(), made.pieces[k].bgra.data(), made.back.bgra.size() / 4);
    } else if (!Through(from, place, &made)) {
        return false;
    }
    made.placed = true;
    ApplyBrightness(made.back.bgra.data(), made.back.bgra.size() / 4, 4, brightness);
    for (Picture &p : made.pieces) ApplyBrightness(p.bgra.data(), p.bgra.size() / 4, 4, brightness);
    if (blurPercent > 0.0f) {
        const auto blur = [&](const Picture &p, Picture *to) {
            *to = p;
            BlurWallpaper(to->bgra.data(), width, height, blurPercent, screens);
            return true;
        };
        return Through(made, blur, out);
    }
    *out = std::move(made);
    return true;
}

void BlurFrame(std::vector<uint8_t> *back, std::vector<scene::PiecePixels> *pieces, UINT width, UINT height, float blurPercent,
               const std::vector<Screen> &screens) {
    if (blurPercent <= 0.0f || back->size() != (size_t)width * height * 4) return;
    const RECT all{0, 0, (LONG)width, (LONG)height};
    const blur::Box wall{0, 0, (int)width, (int)height};
    const float sigma = WallSigma(blurPercent, screens, height);
    const int cell = blur::Factor(sigma);
    // As far as the blur of what is in `r` reaches, in whole cells of the frame's.
    const auto around = [&](const RECT &r) {
        const blur::Margins m = blur::Reach(wall, {(int)r.left, (int)r.top, (int)r.right, (int)r.bottom}, sigma);
        const auto up = [cell](LONG v, LONG most) { return std::min(most, (v + cell - 1) / cell * cell); };
        return RECT{(r.left - m.left) / cell * cell, (r.top - m.top) / cell * cell, up(r.right + m.right, all.right), up(r.bottom + m.bottom, all.bottom)};
    };
    const auto wide = [](const RECT &r) { return (size_t)(r.right - r.left); };
    std::vector<uint8_t> there = *back;
    BlurWallpaper(back->data(), width, height, blurPercent, screens);
    std::vector<uint8_t> under = *back, over;
    for (scene::PiecePixels &p : *pieces) {
        if (IsRectEmpty(&p.area)) continue;
        // On a wall each display is blurred by itself.
        const RECT reach = screens.empty() ? around(p.area) : all, from = screens.empty() ? around(reach) : all;
        const size_t row = wide(from), pixels = row * (size_t)(from.bottom - from.top);
        for (LONG y = p.area.top; y < p.area.bottom; ++y)
            layers::LayOver(&there[((size_t)y * width + p.area.left) * 4], &p.bgra[(size_t)(y - p.area.top) * wide(p.area) * 4], wide(p.area));
        over.resize(pixels * 4);
        // What is there up to this piece, and in the fourth byte how far the piece covers.
        for (LONG y = from.top; y < from.bottom; ++y) std::copy_n(&there[((size_t)y * width + from.left) * 4], row * 4, &over[(size_t)(y - from.top) * row * 4]);
        for (size_t i = 3; i < over.size(); i += 4) over[i] = 0;
        for (LONG y = p.area.top; y < p.area.bottom; ++y)
            for (LONG x = p.area.left; x < p.area.right; ++x)
                over[((size_t)(y - from.top) * row + (x - from.left)) * 4 + 3] = p.bgra[((size_t)(y - p.area.top) * wide(p.area) + (x - p.area.left)) * 4 + 3];
        if (screens.empty()) blur::Apply(over.data(), (int)row, (int)(from.bottom - from.top), 4, sigma, kBlurThreads, true);
        else BlurWallpaper(over.data(), width, height, blurPercent, screens, true);
        p.area = reach;
        p.bgra.resize(wide(reach) * (size_t)(reach.bottom - reach.top) * 4);
        uint8_t *to = p.bgra.data();
        for (LONG y = reach.top; y < reach.bottom; ++y) {
            const size_t at = ((size_t)(y - from.top) * row + (reach.left - from.left)) * 4;
            uint8_t *below = &under[((size_t)y * width + reach.left) * 4];
            for (size_t x = 0; x < wide(reach) * 4; x += 4, to += 4) {
                const int a = over[at + x + 3];
                for (int c = 0; c < 3; ++c) to[c] = (uint8_t)std::max(0, over[at + x + c] - (below[x + c] * (255 - a) + 127) / 255), below[x + c] = over[at + x + c];
                to[3] = (uint8_t)a;
            }
        }
    }
}

}  // namespace app
