#include "animelogon/scenelive.h"
#include <algorithm>
#include <chrono>
#include <cstring>
#include <deque>
#include <map>
#include <utility>
#include "animelogon/gpulost.h"
#include "animelogon/log.h"
#include "animelogon/text.h"
#include "protocol.h"
#include "readback.h"
#include "liveupdates.h"
using Microsoft::WRL::ComPtr;

namespace animelogon::scene {
namespace sd = scenedraft;
namespace {
bool Fail(std::wstring *why, const std::wstring &s) { if (why) *why = s; return false; }

// New pictures go over in bands of this much, each on its own.
constexpr size_t kBand = 4 * 1024 * 1024;
// The most that goes into masks in place, in the one group an update is: a mask that differs by more
// is sent as a new one instead, and the old one shows until it is there.
constexpr uint64_t kInPlace = 32 * 1024 * 1024;
// Updates sent and not done with yet, past which the newest waits (and takes in those after it).
constexpr LONG kAhead = 2;
// How old the copy of a frame may be before a newer frame's takes its place. Frames are
// asked for about every 16, and a copy made right after one was would be that old when the next is: what
// is dragged would lag by a frame more than it has to. Half of it makes at most one copy more a frame.
constexpr std::chrono::milliseconds kCopyAge{8};
// How long the renderer may leave what it was sent before it is taken as stuck. One that has ended is
// known at once; one at work can wait long for the graphics driver while every processor is busy.
constexpr ULONGLONG kStalledMs = 20000;

// Milliseconds that do not pass while the PC sleeps.
ULONGLONG Awake() {
    ULONGLONG t = 0;
    QueryUnbiasedInterruptTime(&t);
    return t / 10000;
}
bool Empty(const RECT &r) { return r.right <= r.left || r.bottom <= r.top; }
uint64_t Area(const RECT &r) { return Empty(r) ? 0 : (uint64_t)(r.right - r.left) * (uint64_t)(r.bottom - r.top); }
void Join(RECT *r, const RECT &more) {
    if (Empty(more)) return;
    if (Empty(*r)) *r = more;
    else *r = {std::min(r->left, more.left), std::min(r->top, more.top), std::max(r->right, more.right), std::max(r->bottom, more.bottom)};
}
// The smallest area outside which two masks of one size are the same.
RECT Differs(const std::vector<uint8_t> &a, const std::vector<uint8_t> &b, int width, int height) {
    RECT r{};
    for (int y = 0; y < height; ++y) {
        const uint8_t *p = a.data() + (size_t)y * width, *q = b.data() + (size_t)y * width;
        if (!std::memcmp(p, q, (size_t)width)) continue;
        int left = 0, right = width;
        while (p[left] == q[left]) ++left;
        while (p[right - 1] == q[right - 1]) --right;
        Join(&r, {left, y, right, y + 1});
    }
    return r;
}
bool Same(const scenegraph::Inputs &a, const scenegraph::Inputs &b) {
    return a.time == b.time && a.day == b.day && a.wake == b.wake && a.battery == b.battery && a.progress == b.progress &&
           a.month == b.month && a.audio == b.audio && a.audioSmoothed == b.audioSmoothed && a.batteryState == b.batteryState && a.powerSource == b.powerSource &&
           a.mediaState == b.mediaState;
}
}  // namespace

// Holds the state on its way to the renderer, which is sent a step at a time (Pump): first the
// pictures it does not have, then, as one group, the masks' changed parts and the document. The
// newest state given meanwhile waits until that is done (`next`), and takes the place of one waiting
// before it, so that a state once begun is always shown, however fast others follow.
struct Live::State {
    // A texture of the renderer's, and how many of its rows have been sent.
    struct Texture {
        uint32_t number = 0;
        int width = 0, height = 0, rows = 0;
        bool made = false;
        // The renderer refused a document naming it, perhaps because it could not make it: not used
        // for another state, which gets a new one.
        bool doubted = false;
        bool Whole() const { return rows == height; }
    };
    struct Picture {
        Texture texture;
        sd::PixelsRef pixels;  // until they are sent
    };
    // What bends layers. The renderer gets a rig with the first document that names it, in one group.
    struct RigFile {
        uint32_t number = 0;
        sd::PixelsRef file;  // until it is sent
        std::shared_ptr<const rig::Rig> rig;
    };
    struct MaskPixels {
        std::wstring name;
        sd::PixelsRef pixels;          // what `name` holds
        std::vector<uint8_t> painted;  // what it holds instead since it was painted on; empty when it was not
        const std::vector<uint8_t> &Holds() const { return painted.empty() ? pixels->bytes : painted; }
        void Paint(const RECT &area, const uint8_t *bytes, size_t stride) {
            if (painted.empty()) painted = pixels->bytes;
            for (LONG y = area.top; y < area.bottom; ++y, bytes += stride)
                std::memcpy(painted.data() + (size_t)y * pixels->width + area.left, bytes, (size_t)(area.right - area.left));
        }
    };
    // A mask's texture is its asset's own, even where two hold the same pixels: one can be painted on.
    struct Mask : MaskPixels {
        Texture texture;
        RECT changed{};  // where the renderer's is not yet as it should be
    };
    // A state given while another is being sent.
    struct Next {
        std::string document;
        std::map<std::wstring, std::wstring> images;
        std::map<std::wstring, sd::PixelsRef> pictures;  // by name; null for one State::pictures has
        std::map<std::wstring, MaskPixels> masks;
        std::map<std::wstring, std::wstring> rigged;  // rig assets to their files' names
        std::map<std::wstring, RigFile> rigs;         // by name
        LONG revision = 0;
    };

    Host host;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    std::unique_ptr<ipc::UpdateWriter> writer;
    const ipc::Status *status = nullptr;

    std::string document;
    std::map<std::wstring, std::wstring> images;  // image assets to their pixels' names
    std::map<std::wstring, Picture> pictures;     // by name
    std::map<std::wstring, Mask> masks;           // by asset id
    std::map<std::wstring, std::wstring> rigged;  // rig assets to their files' names
    std::map<std::wstring, RigFile> rigs;         // by name
    std::vector<uint32_t> gone;                   // textures made and no longer wanted
    uint32_t numbers = 0;
    bool show = false;  // the document, or which textures it names, is to be sent
    LONG own = 0, sent = 0;  // the newest change held here, and the newest sent
    std::unique_ptr<Next> next;
    LONG revision = 0;       // the newest change of all
    sd::State given;         // the newest state given
    bool painted = false;    // a mask has been painted on since

    // Frames on their way back: what the one being read, and the one waiting in the host, show.
    struct Shows { LONG revision = 0, sequence = 0; };
    struct Copy {
        Readback readback;
        Shows shows;
    };
    Copy copying, before;  // the newest asked for, and one finished that is given if that is not yet
    std::chrono::steady_clock::time_point copied;  // when `copying` was asked for
    Shows waiting;
    bool fresh = false;  // the host holds a frame not read back yet
    Inputs inputs;
    std::deque<std::pair<LONG, Inputs>> asks;  // those given, by their sequence, from the last one shown on
    bool gave = false, ran = false;
    LONG asked = 0;  // the sequence of the newest inputs

    // Whether the renderer is getting on with what it was sent.
    mutable LONG64 seenTaken = -1;
    mutable LONG seenApplied = 0;
    mutable ULONGLONG progress = 0;
    bool broken = false;  // it says it has read what was never written
    bool arriving = false;     // its process is being made aside, and has not run yet
    std::wstring startFailed;  // why that process could not be made
    LONG refusedSeen = 0;
    bool resend = false;  // the renderer does not show the document it was sent last
    std::wstring refusal;

    void New(Texture *t, int width, int height) {
        if (t->made) gone.push_back(t->number);
        *t = Texture{};
        t->number = ++numbers; t->width = width; t->height = height;
    }

    // Whether the process made aside is there yet; once it is, it runs.
    void Arrive() {
        if (!arriving) return;
        std::wstring why;
        const Host::Arrival arrival = host.Arrive(&why);
        if (arrival == Host::Arrival::Waiting) return;
        arriving = false;
        if (arrival == Host::Arrival::Failed) startFailed = why.empty() ? L"renderer could not start" : why;
    }

    bool Stalled() const {
        // A renderer not made yet has been sent nothing it could have taken: it is given its time from
        // when it runs.
        if (arriving) {
            progress = Awake();
            return false;
        }
        const LONG64 taken = ReadAcquire64(&status->taken);
        const LONG applied = ReadAcquire(&status->applied);
        const ULONGLONG now = Awake();
        if (taken != seenTaken || applied != seenApplied || (!writer->Unread() && applied == sent)) {
            seenTaken = taken;
            seenApplied = applied;
            progress = now;
        }
        return now - progress > kStalledMs;
    }

    // The next band of a texture's rows, from `bytes`. False when there is no room for it now.
    bool Band(Texture *t, bool mask, const std::vector<uint8_t> &bytes) {
        const size_t row = (size_t)t->width * (mask ? 1 : 4);
        const int rows = std::min(t->height - t->rows, std::max(1, (int)(kBand / row)));
        if (!t->made) {
            ipc::UpdateRecord make;
            make.kind = ipc::UpdateKind::Make;
            make.texture = t->number; make.mask = mask; make.width = t->width; make.height = t->height;
            if (!writer->Add(make)) return false;
        }
        ipc::UpdateRecord fill;
        fill.kind = ipc::UpdateKind::Fill;
        fill.bytes = (uint32_t)(row * rows);
        fill.texture = t->number; fill.y = t->rows; fill.width = t->width; fill.height = rows;
        uint8_t *to = writer->Add(fill);
        if (!to) return false;
        std::memcpy(to, bytes.data() + row * t->rows, fill.bytes);
        writer->Publish();
        t->made = true;
        t->rows += rows;
        return true;
    }

    // Lets go of the textures no longer wanted. The document shown has its own hold of those it names,
    // so they are shown until another takes its place.
    bool Drop() {
        if (gone.empty()) return true;
        for (const uint32_t number : gone) {
            ipc::UpdateRecord r;
            r.kind = ipc::UpdateKind::Drop;
            r.texture = number;
            if (!writer->Add(r)) return false;
        }
        writer->Publish();
        gone.clear();
        return true;
    }

    // The newest change held here, whole: false when there is no room for it now.
    bool Group() {
        uint64_t payload = document.size() + 8192;
        for (const auto &[asset, m] : masks) payload += Area(m.changed);
        for (const auto &[name, f] : rigs) if (f.file) payload += f.file->bytes.size();
        if (!writer->Room((size_t)payload)) return false;
        ipc::UpdateRecord r;
        for (auto &[asset, m] : masks) {
            const int width = m.changed.right - m.changed.left;
            for (int y = m.changed.top; y < m.changed.bottom;) {
                const int rows = std::min<int>(m.changed.bottom - y, (int)ipc::kMaxPayload / width);
                r = {};
                r.kind = ipc::UpdateKind::Fill;
                r.texture = m.texture.number;
                r.x = m.changed.left; r.y = y; r.width = width; r.height = rows;
                r.bytes = (uint32_t)width * (uint32_t)rows;
                uint8_t *to = writer->Add(r);
                if (!to) return false;
                const uint8_t *from = m.Holds().data() + (size_t)y * m.texture.width + r.x;
                for (int i = 0; i < rows; ++i, to += width, from += m.texture.width) std::memcpy(to, from, (size_t)width);
                y += rows;
            }
        }
        for (auto &[name, f] : rigs) {
            if (!f.file) continue;
            if (!f.number) f.number = ++numbers;
            r = {};
            r.kind = ipc::UpdateKind::Rig;
            r.texture = f.number;
            r.bytes = (uint32_t)f.file->bytes.size();
            uint8_t *to = writer->Add(r);
            if (!to) return false;
            std::memcpy(to, f.file->bytes.data(), r.bytes);
        }
        if (show) {
            ipc::Bindings named;
            for (const auto &[asset, name] : rigged) named[asset] = rigs.at(name).number;
            for (const auto &[asset, name] : images) named[asset] = pictures.at(name).texture.number;
            for (const auto &[asset, m] : masks) named[asset] = m.texture.number;
            const std::string text = ipc::WriteBindings(named);
            r = {};
            r.kind = ipc::UpdateKind::Show;
            r.bindings = (uint32_t)text.size();
            r.bytes = (uint32_t)(text.size() + document.size());
            r.revision = own;
            uint8_t *to = writer->Add(r);
            if (!to) return false;
            std::memcpy(to, text.data(), text.size());
            std::memcpy(to + text.size(), document.data(), document.size());
        }
        // What ends the group says which change it was.
        r = {};
        r.revision = own;
        if (!writer->Add(r)) return false;
        writer->Publish();
        for (auto &[asset, m] : masks) m.changed = {};
        for (auto &[name, f] : rigs) f.file.reset();
        show = false;
        sent = own;
        return true;
    }

    // The state waiting becomes the one held here, and what differs is marked to be sent.
    void Adopt() {
        const std::unique_ptr<Next> n = std::move(next);
        // A state like one the renderer refused may be one it takes now.
        if (n->document != document || n->images != images || n->rigged != rigged || resend) show = true;
        resend = false;
        document = std::move(n->document);
        images = std::move(n->images);
        std::map<std::wstring, Picture> kept;
        for (const auto &[asset, name] : images) {
            if (kept.count(name)) continue;
            Picture &p = kept[name];
            if (const auto held = pictures.find(name); held != pictures.end()) {
                p = std::move(held->second);
                pictures.erase(held);
            }
            if (const sd::PixelsRef &pixels = n->pictures.at(name)) {
                p.pixels = pixels;
                New(&p.texture, pixels->width, pixels->height);
            }
        }
        for (const auto &[name, p] : pictures) if (p.texture.made) gone.push_back(p.texture.number);
        pictures = std::move(kept);
        std::map<std::wstring, Mask> stay;
        for (auto &[asset, to] : n->masks) {
            Mask &m = stay[asset];
            const auto held = masks.find(asset);
            if (held != masks.end()) {
                m.texture = held->second.texture;
                m.changed = held->second.changed;
            }
            if (held == masks.end() || m.texture.doubted || m.texture.width != to.pixels->width || m.texture.height != to.pixels->height) {
                New(&m.texture, to.pixels->width, to.pixels->height);
                m.changed = {};
                show = true;
            } else if (&held->second.Holds() != &to.Holds()) {
                Join(&m.changed, Differs(held->second.Holds(), to.Holds(), m.texture.width, m.texture.height));
            }
            static_cast<MaskPixels &>(m) = std::move(to);
            if (held != masks.end()) masks.erase(held);
        }
        for (const auto &[asset, m] : masks) {
            if (m.texture.made) gone.push_back(m.texture.number);
            show = true;
        }
        masks = std::move(stay);
        rigged = std::move(n->rigged);
        std::map<std::wstring, RigFile> bending;
        for (auto &[name, f] : n->rigs) {
            const auto held = rigs.find(name);
            bending[name] = held == rigs.end() ? std::move(f) : std::move(held->second);
            if (held != rigs.end()) rigs.erase(held);
        }
        for (const auto &[name, f] : rigs) if (f.number && !f.file) gone.push_back(f.number);
        rigs = std::move(bending);
        own = n->revision;
    }

    void Pump() {
        Arrive();
        if (broken) return;
        if (!writer->Taken(ReadAcquire64(&status->taken))) {
            broken = true;
            return;
        }
        if (const LONG refused = ReadAcquire(&status->refused); refused != refusedSeen) {
            refusedSeen = refused;
            refusal.assign(status->refusal, wcsnlen_s(status->refusal, std::size(status->refusal)));
            if (refusal.empty()) refusal = L"the scene was refused";
            ALOG(L"scene: the renderer refused update %ld (%s)", refused, refusal.c_str());
            resend = true;
            // Its pictures leave their room to those of the next state; its masks may yet be painted on.
            for (auto &[name, p] : pictures) {
                p.texture.doubted = true;
                if (p.texture.made) gone.push_back(p.texture.number);
                p.texture.made = false;
            }
            for (auto &[asset, m] : masks) m.texture.doubted = true;
        }
        if (next && sent == own) Adopt();
        // Masks that differ by too much for one group become new ones.
        uint64_t inPlace = 0;
        for (auto &[asset, m] : masks) {
            if (!m.texture.Whole() || inPlace + Area(m.changed) <= kInPlace) {
                if (m.texture.Whole()) inPlace += Area(m.changed);
                continue;
            }
            New(&m.texture, m.texture.width, m.texture.height);
            show = true;
        }
        if (!Drop()) return;
        for (auto &[asset, m] : masks) {
            if (m.texture.Whole()) continue;
            while (!m.texture.Whole()) {
                // Rows sent before they were painted on again are sent with the change; the others
                // go as they are now.
                if (m.texture.rows == 0) m.changed = {};
                if (!Band(&m.texture, true, m.Holds())) return;
            }
        }
        for (auto &[name, p] : pictures) {
            while (!p.texture.Whole()) if (!Band(&p.texture, false, p.pixels->bytes)) return;
            p.pixels.reset();
        }
        if (sent == own || sent - ReadAcquire(&status->applied) >= kAhead || !Group() || !next) return;
        Pump();
    }

    // Takes a finished frame from the renderer, so that it can draw the next.
    void Take() {
        if (host.Poll()) {
            fresh = true;
            waiting = {host.ShownUpdate(), host.FrameSequence()};
        }
        if (!fresh) return;
        if (copying.readback.Pending()) {
            if (std::chrono::steady_clock::now() - copied < kCopyAge || !copying.readback.Done(context.Get())) return;
            std::swap(copying, before);
            copying.readback.Drop();
        }
        if (!copying.readback.Begin(device.Get(), context.Get(), host)) return;
        fresh = false;
        copying.shows = waiting;
        copied = std::chrono::steady_clock::now();
    }
};

Live::Live() = default;
Live::~Live() = default;

bool Live::Open(const sd::State &state, const sd::Source &pixels, int width, int height, std::wstring *why, RenderQuality quality,
                bool aside, bool *refused) {
    if (refused) *refused = false;
    unread_ = false;
    s_.reset();
    auto s = std::make_unique<State>();
    if (!Device(&s->device, why)) return false;
    s->device->GetImmediateContext(&s->context);
    Options options;
    options.live = true;
    options.room = kMaxPieces;
    options.quality = quality == RenderQuality::Auto ? RenderQuality::High : quality;
    options.aside = aside;
    if (!s->host.Start(s->device.Get(), {}, width, height, options, why)) return false;
    s->arriving = aside;
    s->writer = std::make_unique<ipc::UpdateWriter>(s->host.Updates());
    s->status = s->host.Said();
    s->progress = Awake();
    s_ = std::move(s);
    if (Update(state, pixels, why)) return true;
    if (refused) *refused = !Failed(nullptr) && !unread_;
    s_.reset();
    return false;
}

bool Live::Update(const sd::State &state, const sd::Source &pixels, std::wstring *why) {
    unread_ = false;
    if (Failed(why)) return false;
    State &s = *s_;
    s.Pump();
    if (s.revision && !s.painted && !s.resend && state == s.given) return true;
    // Read here as well as in the renderer, so that a refusal is known at once.
    scenegraph::Document document;
    if (!scenegraph::Parse(state.document, scenegraph::Mode::Package, &document, why) || !ipc::CheckLive(document, why)) return false;

    // Everything the document names is found before anything here changes: among what is shown, what
    // waits to be, and only then in the draft.
    auto next = std::make_unique<State::Next>();
    uint64_t bytes = 0;
    // Counted as each is found, so that no more are read of a scene that has too many.
    const auto fits = [&](int width, int height, sd::Format format) {
        bytes += sd::VideoBytes(width, height, format);
        return bytes <= sd::kMaxVideoBytes ||
               Fail(why, Format(L"the scene's pictures take %llu MB of video memory or more, and may take %llu MB", bytes >> 20, sd::kMaxVideoBytes >> 20));
    };
    std::map<std::wstring, sd::PixelsRef> asked;
    const auto get = [&](const std::wstring &asset, const std::wstring &name, sd::Format format, sd::PixelsRef *out) {
        sd::PixelsRef &ref = asked[name];
        if (!ref && pixels) ref = pixels(name);
        if (!ref) return unread_ = true, Fail(why, L"there are no pixels for " + asset);
        if (!sd::Valid(*ref)) return Fail(why, L"the pixels of " + asset + L" are not of a size a scene can have");
        if (ref->format != format)
            return Fail(why, asset + (format == sd::Format::Mask ? L" is a mask, and its pixels are a picture's" : L" is a picture, and its pixels are a mask's"));
        *out = ref;
        return true;
    };
    scenegraph::Rigs rigs;
    for (const auto &a : document.assets) {
        if (a.kind == scenegraph::AssetKind::Rig) {
            const auto named = state.pixels.find(a.id);
            const std::wstring name = named == state.pixels.end() ? L"" : named->second;
            State::RigFile &f = next->rigs[name];
            if (!f.rig)
                for (const auto *known : {&s.rigs, s.next ? &s.next->rigs : nullptr})
                    if (known) if (const auto it = known->find(name); it != known->end()) f = it->second;
            if (!f.rig) {
                sd::PixelsRef ref = pixels && !name.empty() ? pixels(name) : nullptr;
                auto r = std::make_shared<rig::Rig>();
                std::wstring reason = L"not a rig";
                unread_ = !ref && !name.empty();
                if (!ref || ref->format != sd::Format::Rig || !sd::Valid(*ref) || !rig::Read(ref->bytes.data(), ref->bytes.size(), r.get(), &reason))
                    return Fail(why, L"the rig " + a.id + L" cannot be used: " + (ref ? reason : L"it is missing"));
                f.file = std::move(ref);
                f.rig = std::move(r);
            }
            next->rigged[a.id] = name;
            rigs[a.id] = f.rig;
            continue;
        }
        if (a.kind != scenegraph::AssetKind::Image && a.kind != scenegraph::AssetKind::Mask) continue;
        const auto named = state.pixels.find(a.id);
        if (named == state.pixels.end() || named->second.empty()) return Fail(why, L"there are no pixels for " + a.id);
        const std::wstring &name = named->second;
        if (a.kind == scenegraph::AssetKind::Image) {
            next->images[a.id] = name;
            if (next->pictures.count(name)) continue;
            if (const auto held = s.pictures.find(name); held != s.pictures.end() && !held->second.texture.doubted) {
                next->pictures[name] = nullptr;
                if (!fits(held->second.texture.width, held->second.texture.height, sd::Format::Color)) return false;
                continue;
            }
            sd::PixelsRef ref;
            if (s.next)
                if (const auto waiting = s.next->pictures.find(name); waiting != s.next->pictures.end()) ref = waiting->second;
            if (!ref && !get(a.id, name, sd::Format::Color, &ref)) return false;
            if (!fits(ref->width, ref->height, ref->format)) return false;
            next->pictures[name] = std::move(ref);
        } else {
            State::MaskPixels &m = next->masks[a.id];
            m.name = name;
            if (s.next)
                if (const auto waiting = s.next->masks.find(a.id); waiting != s.next->masks.end() && waiting->second.name == name)
                    m.pixels = waiting->second.pixels;
            if (const auto held = s.masks.find(a.id); !m.pixels && held != s.masks.end() && held->second.name == name) m.pixels = held->second.pixels;
            if (!m.pixels && !get(a.id, name, sd::Format::Mask, &m.pixels)) return false;
            if (!fits(m.pixels->width, m.pixels->height, m.pixels->format)) return false;
        }
    }
    if (!scenegraph::CheckRigs(document, rigs, why)) return false;
    next->document = state.document;
    next->revision = ++s.revision;
    s.next = std::move(next);
    s.given = state;
    s.painted = false;
    s.Pump();
    s.Take();
    return true;
}

bool Live::PatchMask(const std::wstring &asset, const RECT &area, const uint8_t *bytes, size_t stride, std::wstring *why) {
    if (Failed(why)) return false;
    State &s = *s_;
    // On the state waiting, when there is one: that is the one being painted on.
    State::MaskPixels *m = nullptr;
    State::Mask *held = nullptr;
    if (s.next) {
        if (const auto it = s.next->masks.find(asset); it != s.next->masks.end()) m = &it->second;
    } else if (const auto it = s.masks.find(asset); it != s.masks.end()) {
        m = held = &it->second;
    }
    if (!m) return Fail(why, L"the scene has no mask " + asset);
    if (!bytes || Empty(area) || area.left < 0 || area.top < 0 || area.right > m->pixels->width || area.bottom > m->pixels->height ||
        stride < (size_t)(area.right - area.left))
        return Fail(why, L"the part painted is not inside the mask " + asset);
    m->Paint(area, bytes, stride);
    s.painted = true;
    ++s.revision;
    if (held) {
        Join(&held->changed, area);
        s.own = s.revision;
    } else {
        s.next->revision = s.revision;
    }
    s.Pump();
    s.Take();
    return true;
}

LONG Live::Revision() const { return s_ ? s_->revision : 0; }

bool Live::Frame(const Inputs &inputs, bool running, LiveFrame *frame, std::wstring *why) {
    if (Failed(why)) return false;
    State &s = *s_;
    s.Pump();
    if (!s.gave || running != s.ran || !Same(inputs.data, s.inputs.data) || inputs.values != s.inputs.values || inputs.framing != s.inputs.framing ||
        inputs.pieces != s.inputs.pieces) {
        s.asked = s.host.SetRunning(running, inputs, 60, true);
        s.asks.emplace_back(s.asked, inputs);
        // A renderer that shows none of them for this long is starting, or stuck.
        if (s.asks.size() > 600) s.asks.pop_front();
        s.inputs = inputs;
        s.gave = true;
        s.ran = running;
    }
    bool got = false;
    State::Shows shows;
    // The one asked for before, and the next if the card has it already.
    for (int i = 0; i < 2; ++i) {
        for (State::Copy *c : {&s.copying, &s.before}) {
            if (!c->readback.Finish(s.context.Get(), &frame->width, &frame->height, &frame->bgra, &frame->pieces)) continue;
            got = true;
            shows = c->shows;
            s.before.readback.Drop();
            break;
        }
        s.Take();
    }
    // One drawn before any inputs were given lies on the canvas as nobody said.
    if (!got || s.asks.empty() || shows.sequence < s.asks.front().first) return false;
    frame->revision = shows.revision;
    frame->current = shows.revision == s.revision && shows.sequence >= s.asked;
    while (s.asks.size() > 1 && s.asks[1].first <= shows.sequence) s.asks.pop_front();
    frame->inputs = s.asks.front().second;
    return true;
}

std::wstring Live::Refused() {
    if (!s_) return {};
    s_->Pump();
    return std::exchange(s_->refusal, {});
}

bool Live::Failed(std::wstring *why) const {
    if (!s_) return !Fail(why, L"the scene is not open");
    if (!s_->startFailed.empty()) return !Fail(why, s_->startFailed);
    if (s_->host.Failed(why)) return true;
    if (s_->broken) return !Fail(why, L"the renderer is out of step with the scene's updates");
    if (const HRESULT removed = s_->device->GetDeviceRemovedReason(); FAILED(removed))
        return !Fail(why, L"the graphics card was reset: " + gpu::RemovedReason(removed));
    if (s_->Stalled()) return !Fail(why, L"the renderer has stopped answering");
    return false;
}

bool Live::Arriving() const { return s_ && s_->arriving; }
DWORD Live::ProcessId() const { return s_ ? s_->host.ProcessId() : 0; }
uint64_t Live::VideoMemory(uint64_t *pictures) const {
    if (pictures) *pictures = s_ ? s_->host.TextureBytes() : 0;
    return s_ ? (uint64_t)ReadAcquire64(&s_->status->videoMemoryUsed) : 0;
}
float Live::Milliseconds() const { return s_ ? s_->host.Milliseconds() : 0; }

}  // namespace animelogon::scene
