#include "livestage.h"

#include <algorithm>
#include <cmath>
#include <system_error>
#include <thread>

#include "animelogon/log.h"
#include "animelogon/text.h"

#include "rigedit.h"

using namespace animelogon;
namespace sd = animelogon::scenedraft;
namespace sg = animelogon::scenegraph;

namespace app {
namespace {

constexpr int kMostCells = 2048;
// How long after a renderer failed the next is tried: at once the first time, since most often the
// graphics card was only reset.
constexpr ULONGLONG kRetryMs[] = {0, 1000, 5000, 15000};

// Lets go of a renderer on a thread of its own: its process is given up to 200 ms to end
// (scene::Host), which the window does not wait for.
void LetGo(std::unique_ptr<scene::Live> *live) {
    if (!*live) return;
    try {
        std::thread([gone = std::move(*live)]() mutable { gone.reset(); }).detach();
    } catch (const std::system_error &) {
        // No thread to be had: it is waited for here.
    }
    live->reset();
}

}  // namespace

// --- what covers what -------------------------------------------------------------------------------

LiveStage::Cover LiveStage::CoverOf(const sd::Pixels &p) {
    Cover c;
    c.width = p.width;
    c.height = p.height;
    c.cell = std::max(1, (std::max(p.width, p.height) + kMostCells - 1) / kMostCells);
    c.across = (p.width + c.cell - 1) / c.cell;
    const int bytes = sd::BytesPerPixel(p.format), down = (p.height + c.cell - 1) / c.cell;
    std::vector<uint32_t> sums((size_t)c.across);
    std::vector<uint8_t> values((size_t)c.across * down);
    bool whole = true;
    for (int cy = 0; cy < down; ++cy) {
        std::fill(sums.begin(), sums.end(), 0);
        const int rows = std::min(c.cell, p.height - cy * c.cell);
        for (int y = 0; y < rows; ++y) {
            // The alpha, or a mask's only byte: the last of each pixel.
            const uint8_t *at = p.bytes.data() + (size_t)(cy * c.cell + y) * p.width * bytes + bytes - 1;
            for (int x = 0; x < p.width; ++x, at += bytes) sums[(size_t)(x / c.cell)] += *at;
        }
        for (int cx = 0; cx < c.across; ++cx) {
            const uint32_t count = (uint32_t)(rows * std::min(c.cell, p.width - cx * c.cell));
            const uint8_t v = (uint8_t)((sums[cx] + count / 2) / count);
            values[(size_t)cy * c.across + cx] = v;
            whole = whole && v == 255;
        }
    }
    if (!whole) c.values = std::move(values);
    return c;
}

// The project's pixels, what each covers noted as it passes: the renderer asks for every one it has not.
sd::Source LiveStage::Reading() {
    return [this](const std::wstring &name) {
        const sd::PixelsRef p = pixels_ ? pixels_(name) : nullptr;
        if (p && sd::Valid(*p) && p->format != sd::Format::Rig && !covers_.count(name)) covers_[name] = CoverOf(*p);
        return p;
    };
}

const LiveStage::Cover *LiveStage::CoverFor(const std::wstring &name) const {
    auto it = covers_.find(name);
    if (it == covers_.end()) {
        const sd::PixelsRef p = pixels_ ? pixels_(name) : nullptr;
        if (!p || !sd::Valid(*p) || p->format == sd::Format::Rig) return nullptr;
        it = covers_.emplace(name, CoverOf(*p)).first;
    }
    return &it->second;
}

std::shared_ptr<const rig::Rig> LiveStage::RigFor(const std::wstring &name) const {
    auto it = rigs_.find(name);
    if (it == rigs_.end()) {
        const sd::PixelsRef p = pixels_ ? pixels_(name) : nullptr;
        auto r = std::make_shared<rig::Rig>();
        if (!p || p->format != sd::Format::Rig || !rig::Read(p->bytes.data(), p->bytes.size(), r.get(), nullptr)) return nullptr;
        it = rigs_.emplace(name, std::move(r)).first;
    }
    return it->second;
}

sg::OwnSize LiveStage::SizesOf(const Shown &shown) const {
    return [this, &shown](const sg::Placed &p) {
        const auto named = shown.pixels.find(p.source);
        const Cover *c = named == shown.pixels.end() ? nullptr : CoverFor(named->second);
        return c ? sg::Size{(double)c->width, (double)c->height} : sg::Size{};
    };
}

// --- the renderer -----------------------------------------------------------------------------------

// The renderer took `scene_`: what is known of the document is kept from its change on.
void LiveStage::Began() {
    auto document = std::make_shared<sg::Document>();
    if (!sg::Parse(scene_->document, sg::Mode::Package, document.get(), nullptr)) return;
    shown_.push_back({live_->Revision(), std::move(document), scene_->pixels});
    painted_ = {};
    // What was wrong with the scene before; a renderer that was lost is back once it has drawn.
    if (own_) problem_.clear();
    own_ = false;
    // What only earlier documents showed is read again if they come back.
    const auto tidy = [&](auto *kept) {
        for (auto it = kept->begin(); it != kept->end();) {
            const auto names = [&](const Shown &s) {
                return std::any_of(s.pixels.begin(), s.pixels.end(), [&](const auto &p) { return p.second == it->first; });
            };
            it = std::any_of(shown_.begin(), shown_.end(), names) || names(lastShown_) ? std::next(it) : kept->erase(it);
        }
    };
    tidy(&covers_);
    tidy(&rigs_);
}

void LiveStage::Lost(const std::wstring &why) {
    ALOG(L"stage: the project's scene is not drawn (%s)", why.c_str());
    LetGo(&live_);
    shown_.clear();
    // The next one most often draws at once, which is nothing to tell anyone.
    if (failures_) problem_ = why;
    if (failures_) own_ = false;
    const ULONGLONG wait = kRetryMs[std::min<size_t>((size_t)failures_, std::size(kRetryMs) - 1)];
    retry_ = GetTickCount64() + wait;
    ++failures_;
}

bool LiveStage::Open(int width, int height, RenderQuality quality) {
    LetGo(&live_);
    shown_.clear();
    if (GetTickCount64() < retry_) return false;
    width_ = width;
    height_ = height;
    quality_ = quality;
    std::wstring why;
    const auto painted = painted_;
    live_ = std::make_unique<scene::Live>();
    given_ = scene_;
    // Its process is made aside: what the page asks meanwhile is answered, and the last picture stays until
    // the renderer has drawn.
    const ULONGLONG asked = GetTickCount64();
    if (!live_->Open(*scene_, Reading(), width, height, &why, quality, true)) {
        Lost(why);
        return false;
    }
    opened_ = asked;
    Began();
    ALOG(L"stage: a project's scene is drawn at %dx%d (%llu ms on this thread)", width, height, GetTickCount64() - asked);
    // A stroke under way goes on where it was.
    if (painted.pixels) Paint(painted.asset, painted.pixels, {0, 0, painted.pixels->width, painted.pixels->height});
    return true;
}

void LiveStage::Show(const sd::StateRef &scene, const sd::Source &pixels) {
    scene_ = scene;
    pixels_ = pixels;
    if (scene_ == given_ || (given_ && *scene_ == *given_)) return;
    given_ = scene_;
    // Another scene may be one that can be drawn.
    if (!live_) retry_ = 0;
    if (!live_) return;
    std::wstring why;
    if (live_->Update(*scene_, Reading(), &why)) return Began();
    if (live_->Failed(nullptr)) return Lost(why);
    // Not one the renderer can show: the picture stays, until a scene comes that it can.
    ALOG(L"stage: the project's scene cannot be drawn (%s)", why.c_str());
    problem_ = why;
    own_ = true;
}

void LiveStage::Paint(const std::wstring &asset, const sd::PixelsRef &pixels, const RECT &area) {
    painted_ = {asset, pixels};
    std::wstring why;
    const size_t at = (size_t)area.top * pixels->width + area.left;
    if (live_ && !live_->PatchMask(asset, area, pixels->bytes.data() + at, (size_t)pixels->width, &why))
        ALOG(L"stage: a stroke is not shown (%s)", why.c_str());
}

void LiveStage::TakeBack() {
    painted_ = {};
    given_ = nullptr;
    if (scene_) Show(scene_, pixels_);
}

const plugin::Layers *LiveStage::Frame(int width, int height, const scene::Inputs &inputs, bool running, RenderQuality quality, bool *fresh) {
    *fresh = false;
    const plugin::Layers *last = any_ ? &last_ : nullptr;
    if (!scene_) return last;
    if ((!live_ || width != width_ || height != height_ || quality != quality_) && !Open(width, height, quality)) return last;
    std::wstring why;
    if (live_->Failed(&why)) {
        Lost(why);
        return last;
    }
    if (opened_ && !live_->Arriving()) {
        ALOG(L"stage: its renderer runs, %llu ms after it was asked for", GetTickCount64() - opened_);
        opened_ = 0;
    }
    if (const std::wstring refused = live_->Refused(); !refused.empty()) {
        problem_ = refused;
        own_ = true;
        }
    scene::LiveFrame frame;
    frame.bgra.swap(last_.back);
    frame.pieces.swap(last_.pieces);
    const bool got = live_->Frame(inputs, running, &frame, &why);
    last_.back.swap(frame.bgra);
    last_.pieces.swap(frame.pieces);
    if (!got) {
        last_.current = false;
        return last;
    }
    last_.width = frame.width;
    last_.height = frame.height;
    // Not Live's `current`: what moves by itself, as the time of day does, makes no frame stale.
    last_.current = frame.revision == live_->Revision() && frame.inputs.data.time == inputs.data.time && frame.inputs.framing == inputs.framing &&
                    frame.inputs.values == inputs.values && frame.inputs.pieces == inputs.pieces;
    while (shown_.size() > 1 && shown_[1].revision <= frame.revision) shown_.pop_front();
    if (!shown_.empty()) lastShown_ = shown_.front();
    lastInputs_ = frame.inputs;
    any_ = true;
    *fresh = true;
    failures_ = 0;
    if (!own_) problem_.clear();
    return &last_;
}

std::wstring LiveStage::Places() const {
    if (!any_ || !lastShown_.document) return L"{}";
    const sg::Document &d = *lastShown_.document;
    const sg::OwnSize own = SizesOf(lastShown_);
    const double w = last_.width, h = last_.height;
    const sg::Stage stage = sg::StageOn(d, w, h, lastInputs_.framing);
    const sg::Frame now = sg::EvaluateAll(d, lastInputs_.values, lastInputs_.data), rest = sg::AtRest(d, lastInputs_.values);
    const std::vector<sg::Place> drawn = sg::Places(now, own, stage), still = sg::Places(rest, own, stage);
    const auto corners = [&](const sg::Place &p) {
        if (!p.sized) return std::wstring(L"null");
        std::wstring out;
        for (const sg::Point &c : p.Corners()) out += Format(L"%s%.5f,%.5f", out.empty() ? L"[" : L",", c.x / w, c.y / h);
        return out + L"]";
    };
    const auto joints = [&](const sg::Placed &layer) {
        const auto named = lastShown_.pixels.find(layer.rig);
        const auto r = layer.node->id != joints_ || named == lastShown_.pixels.end() ? nullptr : RigFor(named->second);
        return r ? L",\"joints\":" + rigedit::JointsOf(*r, sg::PoseOf(layer, *r, lastInputs_.data.time)) : std::wstring();
    };
    std::wstring out = L"{";
    for (size_t i = 0; i < drawn.size() && i < still.size(); ++i) {
        const std::wstring &id = drawn[i].placed->node->id;
        if (id.empty()) continue;
        const sg::Point pivot = still[i].Pivot();
        out += (out.size() > 1 ? L",\"" : L"\"") + id + L"\":{\"now\":" + corners(drawn[i]) + L",\"rest\":" + corners(still[i]) + L",\"pivot\":" +
               (still[i].sized ? Format(L"[%.5f,%.5f]", pivot.x / w, pivot.y / h) : std::wstring(L"null")) + joints(*drawn[i].placed) + (drawn[i].hidden ? L",\"hidden\":true}" : L"}");
    }
    return out + L"}";
}

std::vector<std::wstring> LiveStage::Under(double x, double y) const {
    std::vector<std::wstring> ids;
    if (!any_ || !lastShown_.document || !std::isfinite(x) || !std::isfinite(y)) return ids;
    const sg::Document &d = *lastShown_.document;
    const auto covers = [&](const std::wstring &asset, double u, double v) {
        const auto named = lastShown_.pixels.find(asset);
        const Cover *c = named == lastShown_.pixels.end() ? nullptr : CoverFor(named->second);
        if (!c) return 0.0;
        if (c->values.empty()) return 1.0;
        const int cx = (int)(std::clamp(u, 0.0, 1.0) * c->width) / c->cell, cy = (int)(std::clamp(v, 0.0, 1.0) * c->height) / c->cell;
        const int down = (int)(c->values.size() / c->across);
        return c->values[(size_t)std::min(cy, down - 1) * c->across + std::min(cx, c->across - 1)] / 255.0;
    };
    const sg::Frame now = sg::Evaluate(d, lastInputs_.values, lastInputs_.data);
    // A bent layer is picked where it was drawn in that frame.
    const auto unbend = [&](const sg::Placed &layer, sg::Point at) {
        const auto named = lastShown_.pixels.find(layer.rig);
        const auto r = named == lastShown_.pixels.end() ? nullptr : RigFor(named->second);
        if (!r) return std::vector<sg::Point>{};
        std::vector<rig::Place> posed(r->mesh.vertices.size());
        rig::Deform(*r, rig::Solve(*r, sg::PoseOf(layer, *r, lastInputs_.data.time)), posed.data());
        return sg::PlacesAt(r->mesh, posed, at);
    };
    for (const sg::Node *n : sg::Under(now, SizesOf(lastShown_), sg::StageOn(d, last_.width, last_.height, lastInputs_.framing),
                                       {x * last_.width, y * last_.height}, covers, unbend))
        if (!n->id.empty()) ids.push_back(n->id);
    return ids;
}

std::wstring LiveStage::Problem(bool *own) const {
    *own = own_;
    return problem_;
}

void LiveStage::Rest() {
    LetGo(&live_);
    shown_.clear();
}

void LiveStage::Stop() {
    LetGo(&live_);
    *this = LiveStage();
}

}  // namespace app
