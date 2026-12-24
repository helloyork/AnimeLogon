#include "livestage.h"

#include <algorithm>
#include <cmath>
#include <mutex>
#include <new>
#include <system_error>
#include <thread>
#include <utility>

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
// The same after its pictures could not be read, which is work for the disk each time.
constexpr ULONGLONG kReadAgainMs[] = {1000, 5000, 15000, 60000};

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

std::shared_ptr<const rig::Edges> LiveStage::EdgesOf(const sg::Placed &layer, const std::map<std::wstring, std::wstring> &named, const sd::Source &pixels) const {
    const auto name = [&](const std::wstring &asset) {
        const auto it = named.find(asset);
        return it == named.end() ? std::wstring() : it->second;
    };
    const auto key = std::make_pair(name(layer.source), name(layer.mask));
    if (const auto it = edges_.find(key); it != edges_.end()) return it->second;
    const auto read = [&](const std::wstring &of) {
        const sd::PixelsRef p = of.empty() || !pixels ? nullptr : pixels(of);
        return p && sd::Valid(*p) && p->format != sd::Format::Rig ? p : nullptr;
    };
    const sd::PixelsRef picture = read(key.first), mask = read(key.second);
    if (!picture) return nullptr;
    if (edges_.size() >= 64) edges_.clear();
    return edges_[key] = std::make_shared<const rig::Edges>(rig::EdgesOf(*picture, mask.get()));
}

const sg::Attachments &LiveStage::Attached() const {
    sg::Rigs rigs;
    if (sg::Attaches(*lastShown_.document))
        for (const sg::Asset &a : lastShown_.document->assets) {
            const auto named = lastShown_.pixels.find(a.id);
            if (a.kind != sg::AssetKind::Rig || named == lastShown_.pixels.end()) continue;
            if (auto r = RigFor(named->second)) rigs[a.id] = std::move(r);
        }
    attachments_.Use(std::move(rigs), [this](const sg::Placed &p) { return EdgesOf(p, lastShown_.pixels, pixels_); });
    return attachments_;
}

sg::OwnSize LiveStage::SizesOf(const Shown &shown) const {
    return [this, &shown](const sg::Placed &p) {
        const auto named = shown.pixels.find(p.source);
        const Cover *c = named == shown.pixels.end() ? nullptr : CoverFor(named->second);
        return c ? sg::Size{(double)c->width, (double)c->height} : sg::Size{};
    };
}

// --- the renderer -----------------------------------------------------------------------------------

// The renderer took `state`: what is known of the document is kept from its change on.
void LiveStage::Began(const sd::State &state) {
    auto document = std::make_shared<sg::Document>();
    if (!sg::Parse(state.document, sg::Mode::Package, document.get(), nullptr)) return;
    shown_.push_back({live_->Revision(), std::move(document), state.pixels});
    painted_ = {};
    // What was wrong with the scene before; a renderer that was lost is back once it has drawn.
    if (own_ || again_) problem_.clear();
    own_ = false;
    again_ = 0;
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
    again_ = 0;
    shown_.clear();
    // The next one most often draws at once, which is nothing to tell anyone.
    if (failures_) problem_ = why;
    if (failures_) own_ = false;
    const ULONGLONG wait = kRetryMs[std::min<size_t>((size_t)failures_, std::size(kRetryMs) - 1)];
    retry_ = GetTickCount64() + wait;
    ++failures_;
}

void LiveStage::Unread(const std::wstring &why) {
    ALOG(L"stage: the project's scene cannot be read for now (%s)", why.c_str());
    if (failures_) problem_ = why;
    if (failures_) own_ = false;
    (live_ ? again_ : retry_) = GetTickCount64() + kReadAgainMs[std::min<size_t>((size_t)failures_, std::size(kReadAgainMs) - 1)];
    ++failures_;
}

void LiveStage::Refused(const std::wstring &why) {
    ALOG(L"stage: the project's scene cannot be drawn (%s)", why.c_str());
    problem_ = why;
    own_ = true;
    again_ = 0;
    if (!live_) retry_ = ~0ull;
}

void LiveStage::Give() {
    std::wstring why;
    try {
        if (live_->Update(*scene_, Reading(), &why)) return Began(*scene_);
    } catch (const std::bad_alloc &) {
        return Unread(L"there is not the memory");
    }
    if (live_->Failed(nullptr)) return Lost(why);
    if (live_->Unread()) return Unread(why);
    // Not one the renderer can show: the picture stays, until a scene comes that it can.
    Refused(why);
}

bool LiveStage::Open(int width, int height, RenderQuality quality) {
    LetGo(&live_);
    again_ = 0;
    Abandon();
    shown_.clear();
    if (GetTickCount64() < retry_) return false;
    width_ = width;
    height_ = height;
    quality_ = quality;
    given_ = scene_;
    opened_ = GetTickCount64();
    // Made on a thread of its own -- its graphics device, its process, and the scene's pictures read and
    // sent to it -- which on a busy PC takes the better part of a tenth of a second before its process is
    // even there: what the page asks meanwhile is answered, and the last picture stays until the renderer
    // has drawn. It is this stage's from Adopt on.
    auto opening = std::make_shared<Opening>();
    opening->state = scene_;
    const sd::Source read = [gate = gate_, pixels = pixels_](const std::wstring &name) -> sd::PixelsRef {
        std::lock_guard<std::mutex> hold(gate->mutex);
        return gate->closed ? nullptr : pixels(name);
    };
    const auto make = [opening, read, width, height, quality] {
        auto live = std::make_unique<scene::Live>();
        std::wstring why;
        bool refused = false;
        auto end = Opening::Lost;
        try {
            if (!live->Open(*opening->state, read, width, height, &why, quality, false, &refused)) {
                end = refused ? Opening::Refused : live->Unread() ? Opening::Unread : Opening::Lost;
                live.reset();
            }
        } catch (const std::bad_alloc &) {
            live.reset();
            why = L"there is not the memory";
            end = Opening::Unread;
        }
        std::unique_lock<std::mutex> hold(opening->mutex);
        // Let go of while it was made: it goes here, as it would have on a thread of its own.
        if (opening->abandoned) {
            hold.unlock();
            live.reset();
            return;
        }
        opening->live = std::move(live);
        opening->why = std::move(why);
        opening->end = end;
        opening->done = true;
    };
    opening_ = opening;
    try {
        std::thread(make).detach();
    } catch (const std::system_error &) {
        // No thread to be had: it is made here.
        make();
    }
    return true;
}

bool LiveStage::Adopt() {
    std::unique_ptr<scene::Live> made;
    std::wstring why;
    auto end = Opening::Lost;
    {
        std::lock_guard<std::mutex> hold(opening_->mutex);
        if (!opening_->done) return false;
        end = opening_->end;
        made = std::move(opening_->live);
        why = std::move(opening_->why);
    }
    const sd::StateRef state = opening_->state;
    opening_.reset();
    if (!made) {
        if (end == Opening::Lost) Lost(why);
        else if (end == Opening::Unread) Unread(why);
        // Another scene may have come since.
        else if (scene_ == state || *scene_ == *state) Refused(why);
        return false;
    }
    live_ = std::move(made);
    ALOG(L"stage: a renderer for the project's scene was made at %dx%d, %llu ms after it was asked for", width_, height_,
         GetTickCount64() - opened_);
    const auto painted = painted_;
    Began(*state);
    // What was edited while it was made goes to it now, as an edit to a renderer that runs does.
    if (scene_ != state && !(*scene_ == *state)) {
        Give();
        if (!live_) return false;
    }
    // A stroke under way goes on where it was.
    if (painted.pixels) Paint(painted.asset, painted.pixels, {0, 0, painted.pixels->width, painted.pixels->height});
    return true;
}

void LiveStage::Abandon() {
    if (!opening_) return;
    std::unique_ptr<scene::Live> made;
    {
        std::lock_guard<std::mutex> hold(opening_->mutex);
        opening_->abandoned = true;
        made = std::move(opening_->live);
    }
    opening_.reset();
    LetGo(&made);
}

void LiveStage::Show(const sd::StateRef &scene, const sd::Source &pixels, bool tooMuch) {
    scene_ = scene;
    pixels_ = pixels;
    if (std::exchange(tooMuch_, tooMuch) && !tooMuch) given_ = nullptr, problem_.clear(), own_ = false;
    if (tooMuch) {
        if (live_ || opening_) Rest();
        if (problem_.empty()) Refused(L"its pictures take more video memory than a scene may");
        return;
    }
    const bool again = live_ && again_ && GetTickCount64() >= again_;
    if (!again && (scene_ == given_ || (given_ && *scene_ == *given_))) return;
    given_ = scene_;
    // Another scene may be one that can be drawn.
    if (!live_) retry_ = 0;
    if (!live_) return;
    const auto painted = painted_;
    Give();
    // A stroke that was under way before the scene could be read goes on where it was.
    if (again && live_ && !again_ && painted.pixels) Paint(painted.asset, painted.pixels, {0, 0, painted.pixels->width, painted.pixels->height});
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

void LiveStage::Hold(std::map<std::wstring, double> held) {
    for (const auto &[name, value] : held_)
        if (!held.count(name)) loose_[name] = value;
    held_ = std::move(held);
    for (auto &[name, value] : held_) {
        loose_.erase(name);
        // As the scene takes it: a month is a whole one.
        sg::Inputs taken;
        sg::SetInputNumber(&taken, name, value);
        value = sg::InputNumber(taken, name);
    }
}

std::optional<double> LiveStage::InputDrawn(const std::wstring &name, double smoothing) const {
    if (!any_ || name.empty()) return std::nullopt;
    if (name[0] != L'$') {
        bool known = false;
        const double value = sg::InputNumber(lastInputs_.data, name, &known, smoothing);
        return known ? std::optional(value) : std::nullopt;
    }
    if (!lastShown_.document) return std::nullopt;
    const std::wstring text = sg::ValueOf(*lastShown_.document, lastInputs_.values, name.substr(1));
    wchar_t *end = nullptr;
    const double value = wcstod(text.c_str(), &end);
    return end != text.c_str() && !*end ? std::optional(value) : std::nullopt;
}

std::shared_ptr<const plugin::Layers> LiveStage::Frame(int width, int height, const scene::Inputs &given, bool running, RenderQuality quality, bool *fresh) {
    *fresh = false;
    const std::shared_ptr<const plugin::Layers> last = Last();
    if (!scene_ || tooMuch_) return last;
    const bool other = width != width_ || height != height_ || quality != quality_;
    // One being made at another size is of no more use; one of this size is shown once it is there.
    if (opening_ && other) Abandon();
    // The last one is not of now while a renderer is made or will be: whoever has it asks again.
    const auto waits = [&] {
        if (retry_ != ~0ull) last_->current = false;
        return last;
    };
    if (opening_ && !Adopt()) return waits();
    if ((!live_ || other) && !Open(width, height, quality)) return waits();
    if (opening_) return waits();
    scene::Inputs inputs = given;
    for (const auto &[name, value] : held_) sg::SetInputNumber(&inputs.data, name, value);
    std::wstring why;
    if (live_->Failed(&why)) {
        Lost(why);
        return waits();
    }
    if (const std::wstring refused = live_->Refused(); !refused.empty()) {
        problem_ = refused;
        own_ = true;
    }
    scene::LiveFrame frame;
    // Into the last one's memory, unless somebody still holds that one (its count: here and `last`).
    const bool ours = last_.use_count() <= (last ? 2 : 1);
    if (ours) {
        frame.bgra.swap(last_->back);
        frame.pieces.swap(last_->pieces);
    }
    const bool got = live_->Frame(inputs, running, &frame, &why);
    if (!ours && got) last_ = std::make_shared<plugin::Layers>();
    if (ours || got) {
        last_->back.swap(frame.bgra);
        last_->pieces.swap(frame.pieces);
    }
    if (!got) {
        last_->current = false;
        return last;
    }
    last_->width = frame.width;
    last_->height = frame.height;
    // Not Live's `current`: what moves by itself, as the time of day does, makes no frame stale, unless it is held, or
    // was and the frame is of then.
    const auto right = [&](const std::wstring &name, double value) { return sg::InputNumber(frame.inputs.data, name) == value; };
    last_->current = !again_ && frame.revision == live_->Revision() && frame.inputs.data.time == inputs.data.time && frame.inputs.framing == inputs.framing &&
                    frame.inputs.values == inputs.values && frame.inputs.pieces == inputs.pieces &&
                    std::all_of(held_.begin(), held_.end(), [&](const auto &h) { return right(h.first, h.second); }) &&
                    std::none_of(loose_.begin(), loose_.end(), [&](const auto &l) { return right(l.first, l.second) && sg::InputNumber(inputs.data, l.first) != l.second; });
    while (shown_.size() > 1 && shown_[1].revision <= frame.revision) shown_.pop_front();
    if (!shown_.empty()) lastShown_ = shown_.front();
    lastInputs_ = frame.inputs;
    any_ = true;
    *fresh = true;
    if (!again_) failures_ = 0;
    // Said once it has drawn: a renderer whose process was made but stopped at once says only that it stopped (Lost).
    if (opened_) {
        ALOG(L"stage: its renderer runs, its first frame %llu ms after it was asked for", GetTickCount64() - opened_);
        opened_ = 0;
    }
    if (!own_ && !again_) problem_.clear();
    return last_;
}

namespace {
// What takes a place on the stage with everything at rest to where it is in a frame, as far as what the layer `i` is
// attached to moves it, by itself or with a group it is in; nothing for every other layer.
sg::Affine Carried(const std::vector<sg::Place> &drawn, const std::vector<sg::Place> &rest, size_t i) {
    bool goes = false;
    for (int g = (int)i; g >= 0; g = drawn[g].parent) goes = goes || drawn[g].placed->ride;
    return goes && !rest[i].ground.map.Flat() && !drawn[i].ground.map.Flat() ? drawn[i].ground.map * rest[i].ground.map.Inverse() : sg::Affine{};
}
}  // namespace

std::wstring LiveStage::Places() const {
    if (!any_ || !lastShown_.document) return L"{}";
    const sg::Document &d = *lastShown_.document;
    const sg::OwnSize own = SizesOf(lastShown_);
    const double w = last_->width, h = last_->height;
    const sg::Stage stage = sg::StageOn(d, w, h, lastInputs_.framing);
    const sg::Attachments &attached = Attached();
    const sg::Frame now = sg::FrameOn(d, lastInputs_.values, lastInputs_.data, attached, own, stage, true), rest = sg::RestOn(d, lastInputs_.values, attached, own, stage);
    const std::vector<sg::Place> drawn = sg::Places(now, own, stage), still = sg::Places(rest, own, stage);
    const auto corners = [&](const sg::Place &p, const sg::Affine &to) {
        if (!p.sized) return std::wstring(L"null");
        std::wstring out;
        for (const sg::Point &at : p.Corners()) {
            const sg::Point c = to(at);
            out += Format(L"%s%.5f,%.5f", out.empty() ? L"[" : L",", c.x / w, c.y / h);
        }
        return out + L"]";
    };
    const auto joints = [&](const sg::Placed &layer) {
        const auto named = lastShown_.pixels.find(layer.rig);
        const auto r = layer.node->id != joints_ || named == lastShown_.pixels.end() ? nullptr : RigFor(named->second);
        if (!r) return std::wstring();
        const std::vector<rig::BonePose> pose = sg::PoseOf(layer, *r, lastInputs_.data.time);
        return L",\"joints\":" + rigedit::JointsOf(*r, pose) + L",\"frames\":" + rigedit::FramesOf(*r, pose);
    };
    std::wstring out = L"{";
    for (size_t i = 0; i < drawn.size() && i < still.size(); ++i) {
        const std::wstring &id = drawn[i].placed->node->id;
        if (id.empty()) continue;
        // An attached layer is marked and held where it is seen: what it is attached to has moved it, not its own motions.
        const sg::Affine carried = Carried(drawn, still, i);
        const sg::Point pivot = carried(still[i].Pivot());
        out += (out.size() > 1 ? L",\"" : L"\"") + id + L"\":{\"now\":" + corners(drawn[i], {}) + L",\"rest\":" + corners(still[i], carried) + L",\"pivot\":" +
               (still[i].sized ? Format(L"[%.5f,%.5f]", pivot.x / w, pivot.y / h) : std::wstring(L"null")) + joints(*drawn[i].placed) + (drawn[i].hidden ? L",\"hidden\":true}" : L"}");
    }
    return out + L"}";
}

sg::Affine LiveStage::Still(const std::wstring &layer) const {
    if (!any_ || !lastShown_.document || !sg::Attaches(*lastShown_.document)) return {};
    const sg::Document &d = *lastShown_.document;
    const sg::OwnSize own = SizesOf(lastShown_);
    const sg::Stage stage = sg::StageOn(d, last_->width, last_->height, lastInputs_.framing);
    const sg::Frame now = sg::FrameOn(d, lastInputs_.values, lastInputs_.data, Attached(), own, stage, true), rest = sg::RestOn(d, lastInputs_.values, attachments_, own, stage);
    const std::vector<sg::Place> drawn = sg::Places(now, own, stage), still = sg::Places(rest, own, stage);
    for (size_t i = 0; i < drawn.size() && i < still.size(); ++i) {
        if (drawn[i].placed->node->id != layer) continue;
        const sg::Affine frame = sg::Affine::Scale(last_->width, last_->height);
        return frame.Inverse() * Carried(drawn, still, i).Inverse() * frame;
    }
    return {};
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
    const sg::Stage stage = sg::StageOn(d, last_->width, last_->height, lastInputs_.framing);
    const sg::Frame now = sg::FrameOn(d, lastInputs_.values, lastInputs_.data, Attached(), SizesOf(lastShown_), stage);
    // A bent layer is picked where it was drawn in that frame.
    const auto unbend = [&](const sg::Placed &layer, sg::Point at) {
        const auto named = lastShown_.pixels.find(layer.rig);
        const auto r = named == lastShown_.pixels.end() ? nullptr : RigFor(named->second);
        if (!r) return std::vector<sg::Point>{};
        std::vector<rig::Place> posed(r->mesh.vertices.size());
        sg::Bent(layer, *r, lastInputs_.data.time, posed.data());
        return sg::PlacesAt(r->mesh, posed, at);
    };
    for (const sg::Node *n : sg::Under(now, SizesOf(lastShown_), stage,
                                       {x * last_->width, y * last_->height}, covers, unbend))
        if (!n->id.empty()) ids.push_back(n->id);
    return ids;
}

std::wstring LiveStage::Problem(bool *own) const {
    *own = own_;
    return problem_;
}

void LiveStage::Rest() {
    LetGo(&live_);
    Abandon();
    shown_.clear();
    again_ = 0;
    // What was refused is tried once more when it is looked at again.
    if (retry_ == ~0ull) retry_ = 0;
}

void LiveStage::Stop() {
    LetGo(&live_);
    Abandon();
    {
        std::lock_guard<std::mutex> hold(gate_->mutex);
        gate_->closed = true;
    }
    *this = LiveStage();
}

}  // namespace app
