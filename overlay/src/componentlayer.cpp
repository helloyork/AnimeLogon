#include "componentlayer.h"

#include <d2d1_1helper.h>
#include <d3d10.h>

#include <algorithm>
#include <cmath>
#include <new>

#include "animelogon/files.h"
#include "animelogon/log.h"
#include "animelogon/settings.h"

using Microsoft::WRL::ComPtr;

namespace {

// The performance counter in seconds: the clock SkinView keeps its motion's time on by itself.
double Seconds() {
    static const double frequency = [] {
        LARGE_INTEGER f{};
        QueryPerformanceFrequency(&f);
        return (double)f.QuadPart;
    }();
    LARGE_INTEGER c{};
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart / frequency;
}

long long Step(int fps, double t) { return (long long)std::floor(t * fps); }

// Serialises Direct2D's use of the immediate context with the decoder threads'.
class DeviceLock {
public:
    explicit DeviceLock(ID3D11Device *device) {
        if (device && SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&mt_)))) mt_->Enter();
    }
    ~DeviceLock() {
        if (mt_) mt_->Leave();
    }

private:
    ComPtr<ID3D10Multithread> mt_;
};

}  // namespace

bool ComponentLayer::Init(ID3D11Device *device) {
    Release();
    device_ = device;
    ComPtr<IDXGIDevice> dxgi;
    const D2D1_FACTORY_OPTIONS options{};
    HRESULT hr = device->QueryInterface(IID_PPV_ARGS(&dxgi));
    if (SUCCEEDED(hr))
        hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), &options,
                               reinterpret_cast<void **>(factory_.GetAddressOf()));
    if (SUCCEEDED(hr)) hr = factory_->CreateDevice(dxgi.Get(), &d2d_);
    if (FAILED(hr)) {
        ALOG(L"components: Direct2D unavailable (0x%08X) -- none drawn", hr);
        Release();
        return false;
    }
    sharedPictures_ = std::make_shared<animelogon::SharedPictures>();
    return true;
}

void ComponentLayer::Release() {
    views_.clear();
    components_.clear();
    pending_.clear();
    paused_.clear();
    rate_.clear();
    heldAt_.clear();
    heardStep_.clear();
    budget_ = WorkBudget();
    changes_.clear();
    drawnChange_.clear();
    chosen_.clear();
    wants_.clear();
    retired_.clear();
    sharedPictures_.reset();
    unshown_.clear();
    toldTooMany_ = false;
    d2d_.Reset();
    factory_.Reset();
    device_.Reset();
}

bool ComponentLayer::Add(const animelogon::skin::Resolved &drawing, const animelogon::ClockStyle &style,
                         const animelogon::RegionalFormat &format, size_t *index) {
    if (!d2d_) return false;
    auto view = std::make_unique<animelogon::SkinView>();
    if (!view->Init(d2d_.Get())) return false;
    view->SharePictures(sharedPictures_);
    view->Set(drawing, style, format);
    if (data_) view->SetData(*data_);
    // Format 1 says nothing of it: a spectrum, which only moves with the sound, pauses.
    const animelogon::alc::Paused paused = view->Listens() ? animelogon::alc::Paused::Pause : animelogon::alc::Paused::None;
    *index = views_.size();
    views_.push_back(std::move(view));
    pages_.push_back(1);
    page_.push_back(1);
    components_.emplace_back();
    pending_.emplace_back();
    Added(*index, paused);
    return true;
}

bool ComponentLayer::Add(std::shared_ptr<const animelogon::alc::Instance> instance, const animelogon::ClockStyle &style,
                         const animelogon::RegionalFormat &format, size_t *index, const std::wstring &component) {
    if (!d2d_ || !instance) return false;
    auto view = std::make_unique<animelogon::SkinView>();
    if (!view->Init(d2d_.Get())) return false;
    view->SharePictures(sharedPictures_);
    view->SetSession(locked_, user_);
    // The pictures its <picture> settings name, read from the library once for the screen, before
    // it is first evaluated: what they name never changes while the screen is up.
    std::shared_ptr<std::map<std::wstring, animelogon::data::Picture>> chosen;
    for (const std::wstring &id : instance->pictures())
        if (const animelogon::data::Picture *p = Chosen(id)) {
            if (!chosen) chosen = std::make_shared<std::map<std::wstring, animelogon::data::Picture>>();
            (*chosen)[animelogon::alc::PictureValue(id)] = *p;
        }
    view->SetPictures(std::move(chosen));
    std::vector<std::wstring> wants = instance->pictures();
    const int pages = instance->component().pages;
    const animelogon::alc::Paused paused = instance->component().paused;
    // Under the budget its first evaluation is a Tick's, with its data, store and secrets given.
    view->Set(std::move(instance), style, format, !limited_);
    if (data_) view->SetData(*data_);
    if (const auto it = stores_.find(component); it != stores_.end()) view->SetStore(it->second, storePictures_[component]);
    if (const auto it = secrets_.find(component); it != secrets_.end()) view->SetSecrets(it->second);
    if (const auto it = ready_.find(component); it != ready_.end()) view->SetService(it->second, {});
    *index = views_.size();
    views_.push_back(std::move(view));
    pages_.push_back(std::max(1, pages));
    page_.push_back(1);
    components_.push_back(component);
    pending_.emplace_back();
    Added(*index, paused);
    wants_[*index] = std::move(wants);
    return true;
}

const animelogon::data::Picture *ComponentLayer::Chosen(const std::wstring &id) {
    const auto kept = chosen_.find(id);
    if (kept != chosen_.end()) return &kept->second;
    if (unshown_.count(id)) return nullptr;
    const std::wstring shortId = id.substr(0, 8);
    if (chosen_.size() >= kMaxChosenPictures) {
        unshown_.insert(id);
        if (!toldTooMany_)
            ALOG(L"component: photo %s and any after it are not shown -- the screen shows at most %zu different photos", shortId.c_str(),
                 kMaxChosenPictures);
        toldTooMany_ = true;
        return nullptr;
    }
    animelogon::data::Picture p;
    std::wstring why;
    bool read = false;
    // A photo is up to 16 MB: without the memory for it, it is not shown, rather than the screen
    // ending.
    try {
        read = chosenLoader_ ? chosenLoader_(id, &p, &why) : animelogon::files::LoadPicture(id, &p, &why);
    } catch (const std::bad_alloc &) {
        why = L"out of memory";
        p = {};
    }
    if (!read || !p.has()) {
        unshown_.insert(id);
        ALOG(L"component: photo %s cannot be read (%s)", shortId.c_str(), why.c_str());
        return nullptr;
    }
    ALOG(L"component: photo %s %dx%d from the library", shortId.c_str(), p.width, p.height);
    // The views get it without its pixels: those go into the shared bitmaps, each made as large as the
    // photo is drawn and then let go, and are read again only for a larger one than any made.
    ChosenLoader loader = chosenLoader_;
    auto reread = [loader, id, shortId](animelogon::data::Picture *out) {
        std::wstring why;
        const bool read = loader ? loader(id, out, &why) : animelogon::files::LoadPicture(id, out, &why);
        if (read) ALOG(L"component: photo %s read again, to draw it larger", shortId.c_str());
        else ALOG(L"component: photo %s cannot be read again (%s) -- drawn as large as it was", shortId.c_str(), why.c_str());
        return read;
    };
    return &(chosen_[id] = sharedPictures_->Keep(std::move(p), std::move(reread)));
}

void ComponentLayer::Added(size_t view, animelogon::alc::Paused paused) {
    paused_.push_back(paused);
    rate_.push_back(animelogon::kFpsDisplay);
    heldAt_.push_back(0.0);
    heardStep_.push_back(-1);
    budget_.Add();
    changes_.push_back(0);
    drawnChange_.emplace_back();
    wants_.emplace_back();
    views_[view]->SetClock([this, view] { return Clock(view); });
}

void ComponentLayer::Retire(const std::vector<size_t> &instances) {
    if (instances.empty()) return;
    {
        // As Hide lets go of a view.
        DeviceLock lock(device_.Get());
        for (size_t i : instances) {
            if (i >= views_.size()) continue;
            views_[i].reset();
            retired_.insert(i);
            pending_[i].clear();
            wants_[i].clear();
        }
    }
    // The photos none of those left names make room for others'.
    const auto wanted = [&](const std::wstring &id) {
        return std::any_of(wants_.begin(), wants_.end(), [&](const auto &ids) { return std::find(ids.begin(), ids.end(), id) != ids.end(); });
    };
    for (auto it = chosen_.begin(); it != chosen_.end();) it = wanted(it->first) ? std::next(it) : chosen_.erase(it);
    unshown_.clear();
    toldTooMany_ = false;
    budget_.Afresh();
}

bool ComponentLayer::Unseen(const std::vector<size_t> &instances) const {
    // Only a format 2 component, which has a name here, waits for a Tick; one held still has none to come.
    return std::any_of(instances.begin(), instances.end(), [&](size_t i) {
        return i < views_.size() && views_[i] && !components_[i].empty() && rate_[i] != animelogon::kFpsStill && !views_[i]->Evaluations();
    });
}

double ComponentLayer::Clock(size_t view) const {
    const int rate = rate_[view];
    if (rate == animelogon::kFpsStill) return heldAt_[view];
    const double now = Seconds();
    return rate > 0 ? (double)Step(rate, now) / rate : now;
}

void ComponentLayer::SetRates(const std::function<int(animelogon::alc::Paused)> &rateFor) {
    for (size_t i = 0; i < views_.size(); ++i) {
        const int rate = rateFor(paused_[i]);
        // It stops where it was last drawn.
        if (rate == animelogon::kFpsStill && rate_[i] != animelogon::kFpsStill) heldAt_[i] = Clock(i);
        rate_[i] = rate;
    }
}

std::wstring ComponentLayer::DescribeRates() const {
    std::map<int, int> count;  // by cap
    int hidden = 0;
    for (size_t i = 0; i < views_.size(); ++i) {
        if (views_[i]) ++count[rate_[i]];
        else if (!retired_.count(i)) ++hidden;
    }
    std::wstring out;
    for (auto it = count.rbegin(); it != count.rend(); ++it) {
        if (!out.empty()) out += L", ";
        out += std::to_wstring(it->second);
        out += it->first == animelogon::kFpsStill ? L" held still"
               : it->first == animelogon::kFpsDisplay ? L" at the display's rate"
                                                      : L" at " + std::to_wstring(it->first) + L" fps";
    }
    if (hidden) out += (out.empty() ? L"" : L", ") + std::to_wstring(hidden) + L" hidden";
    return out.empty() ? L"none" : out;
}

int ComponentLayer::MotionRate() const {
    int fastest = animelogon::kFpsStill;
    for (size_t i = 0; i < views_.size(); ++i) {
        if (!views_[i] || rate_[i] == animelogon::kFpsStill || !(views_[i]->Moving() || views_[i]->Animating())) continue;
        if (rate_[i] == animelogon::kFpsDisplay) return animelogon::kFpsDisplay;
        fastest = std::max(fastest, rate_[i]);
    }
    return fastest;
}

namespace {

// What a region of `instance` is as something under the pointer, when (x, y) is on it: in a tilted panel,
// where the pointer is on the panel drawn flat.
std::optional<press::Hit> HitOn(const animelogon::SkinView::Region &r, size_t instance, float x, float y) {
    if (r.tilt) {
        const animelogon::tilt::Point p = r.tilt->Flat(x, y);
        x = (float)p.x, y = (float)p.y;
    }
    if (!(x >= r.rect.left && x < r.rect.right && y >= r.rect.top && y < r.rect.bottom)) return std::nullopt;
    return press::Hit{instance, r.button, r.from.x, r.from.y, r.to.x, r.to.y, r.rect.left, r.rect.top, r.rect.right, r.rect.bottom, r.tilt};
}

}  // namespace

std::optional<press::Hit> ComponentLayer::HitTest(size_t slot, float x, float y, const std::vector<size_t> &which) const {
    for (auto it = which.rbegin(); it != which.rend(); ++it) {
        if (*it >= views_.size() || !views_[*it]) continue;
        const std::vector<animelogon::SkinView::Region> regions = views_[*it]->Regions(slot);
        for (auto r = regions.rbegin(); r != regions.rend(); ++r)
            if (r->button.presses)
                if (const std::optional<press::Hit> hit = HitOn(*r, *it, x, y)) return hit;
    }
    return std::nullopt;
}

std::vector<press::Hit> ComponentLayer::HoversAt(size_t slot, float x, float y, const std::vector<size_t> &which) const {
    std::vector<press::Hit> out;
    for (const size_t i : which) {
        if (i >= views_.size() || !views_[i]) continue;
        for (const animelogon::SkinView::Region &r : views_[i]->Regions(slot)) {
            const std::optional<press::Hit> hit = HitOn(r, i, x, y);
            if (!hit) continue;
            // A button drawn in two panels is one button: it is over it once.
            if (std::any_of(out.begin(), out.end(), [&](const press::Hit &h) { return h.instance == i && h.button.key == r.button.key; }))
                continue;
            out.push_back(*hit);
        }
    }
    return out;
}

void ComponentLayer::SetPointerAt(std::optional<size_t> slot, float x, float y, const std::vector<size_t> &which,
                                  std::optional<size_t> holding) {
    pointer_.assign(views_.size(), {});
    if (!slot) return;
    for (const size_t i : which) {
        if (i >= views_.size() || !views_[i]) continue;
        // The pointer in each panel's own box: in a tilted one, where it is on the panel drawn flat; in a
        // turned one, turned back about its middle then.
        const std::vector<animelogon::SkinView::Bound> boxes = views_[i]->PanelBoxes(*slot);
        std::vector<D2D1_POINT_2F> own;
        for (const animelogon::SkinView::Bound &b : boxes) {
            const D2D1_RECT_F &f = b.frame;
            D2D1_POINT_2F p = D2D1::Point2F(x, y);
            if (b.tilt) {
                const animelogon::tilt::Point flat = b.tilt->Flat(x, y);
                p = D2D1::Point2F((float)flat.x, (float)flat.y);
            }
            if (b.rotate != 0.0f) {
                const float cx = (f.left + f.right) / 2.0f, cy = (f.top + f.bottom) / 2.0f;
                const float a = -b.rotate * 3.14159265f / 180.0f, c = std::cos(a), s = std::sin(a);
                p = D2D1::Point2F(cx + (p.x - cx) * c - (p.y - cy) * s, cy + (p.x - cx) * s + (p.y - cy) * c);
            }
            own.push_back(p);
        }
        bool over = false;
        for (size_t k = 0; k < boxes.size(); ++k) {
            const D2D1_RECT_F &f = boxes[k].frame;
            over = over || (own[k].x >= f.left && own[k].x < f.right && own[k].y >= f.top && own[k].y < f.bottom);
        }
        if (!over && holding != i) continue;
        for (size_t k = 0; k < boxes.size(); ++k) {
            const D2D1_RECT_F &f = boxes[k].frame;
            const float w = f.right - f.left, h = f.bottom - f.top;
            pointer_[i].emplace_back(w > 0.0f ? (own[k].x - f.left) / w : 0.0f, h > 0.0f ? (own[k].y - f.top) / h : 0.0f);
        }
    }
}

void ComponentLayer::SetPointer(const press::Router &router) {
    if (pointer_.size() != views_.size()) pointer_.resize(views_.size());
    for (size_t i = 0; i < views_.size(); ++i)
        if (views_[i]) views_[i]->SetPointer(page_[i], router.Hovered(i), router.Pressed(i), pointer_[i]);
}

std::vector<ComponentLayer::Sound> ComponentLayer::TakeSounds(const std::vector<size_t> &which) {
    std::vector<Sound> out;
    for (size_t i = 0; i < views_.size(); ++i) {
        if (!views_[i]) continue;
        const std::vector<animelogon::skin::Sound> came = views_[i]->TakeSounds();
        if (std::find(which.begin(), which.end(), i) == which.end()) continue;
        for (const animelogon::skin::Sound &s : came) {
            const std::wstring path = views_[i]->SoundPath(s.asset);
            if (!path.empty()) out.push_back({path, s.volume});
        }
    }
    return out;
}

std::wstring ComponentLayer::SoundPath(size_t instance, const std::wstring &asset) const {
    return instance < views_.size() && views_[instance] && !asset.empty() ? views_[instance]->SoundPath(asset) : std::wstring();
}

bool ComponentLayer::Turn(size_t instance, const std::wstring &action) {
    if (instance >= views_.size()) return false;
    const int next = animelogon::alc::PageAfter(action, page_[instance], pages_[instance]);
    if (next == page_[instance]) return false;
    page_[instance] = next;
    return true;
}

bool ComponentLayer::Reach(size_t instance, size_t slot, D2D1_RECT_F *area) const {
    return instance < views_.size() && views_[instance] && views_[instance]->Reach(slot, area);
}

std::vector<animelogon::SkinView::Glass> ComponentLayer::Glasses(size_t instance, size_t slot) const {
    if (instance >= views_.size() || !views_[instance]) return {};
    return views_[instance]->Glasses(slot);
}

animelogon::skin::Blend ComponentLayer::Blend(size_t instance) const {
    if (instance >= views_.size() || !views_[instance]) return animelogon::skin::Blend::Normal;
    return animelogon::skin::BlendOf(views_[instance]->Drawn());
}

bool ComponentLayer::Moving(size_t instance) const {
    return instance < views_.size() && views_[instance] && rate_[instance] != animelogon::kFpsStill &&
           (views_[instance]->Moving() || views_[instance]->Animating());
}

int ComponentLayer::Rate(size_t instance) const { return instance < rate_.size() ? rate_[instance] : animelogon::kFpsStill; }

void ComponentLayer::SetSession(bool locked, const std::wstring &user) {
    locked_ = locked;
    user_ = user;
    for (auto &view : views_)
        if (view) view->SetSession(locked, user);
}

void ComponentLayer::SetData(const animelogon::data::Snapshot &snapshot) {
    data_ = snapshot;
    for (auto &view : views_)
        if (view) view->SetData(snapshot);
}

void ComponentLayer::SetReady(const std::wstring &component, bool ready) {
    if (component.empty()) return;
    ready_[component] = ready;
    for (size_t i = 0; i < views_.size(); ++i)
        if (views_[i] && components_[i] == component) views_[i]->SetService(ready, pending_[i]);
}

void ComponentLayer::SetPending(size_t instance, const std::vector<std::wstring> &keys) {
    if (instance >= views_.size()) return;
    pending_[instance] = keys;
    const auto it = ready_.find(components_[instance]);
    if (views_[instance]) views_[instance]->SetService(it != ready_.end() && it->second, keys);
}

void ComponentLayer::SetScript(size_t instance, const animelogon::expr::Value &variables) {
    if (instance < views_.size() && views_[instance]) views_[instance]->SetScript(variables);
}

void ComponentLayer::SetStore(const std::wstring &component, const animelogon::expr::Value &store) {
    if (component.empty()) return;
    stores_[component] = store;
    // The pictures its backend made that it names, read once each.
    const auto pictures = pictureFiles_.For(component, store);
    storePictures_[component] = pictures;
    for (size_t i = 0; i < views_.size(); ++i)
        if (views_[i] && components_[i] == component) views_[i]->SetStore(store, pictures);
}

void ComponentLayer::SetSecrets(const std::wstring &component, const std::vector<std::wstring> &secrets) {
    if (component.empty()) return;
    secrets_[component] = secrets;
    for (size_t i = 0; i < views_.size(); ++i)
        if (views_[i] && components_[i] == component) views_[i]->SetSecrets(secrets);
}

void ComponentLayer::SetAudio(const animelogon::spectrum::Frame &frame) {
    const double now = Seconds();
    for (size_t i = 0; i < views_.size(); ++i) {
        if (!views_[i] || !views_[i]->Listens() || rate_[i] == animelogon::kFpsStill) continue;
        // Once a step of its cap: its bands move no more often than that.
        if (rate_[i] > 0) {
            const long long step = Step(rate_[i], now);
            if (step == heardStep_[i]) continue;
            heardStep_[i] = step;
        }
        views_[i]->SetAudio(frame);
    }
}

bool ComponentLayer::Listens() const {
    for (const auto &view : views_)
        if (view && view->Listens()) return true;
    return false;
}

bool ComponentLayer::Tick() {
    // Every display drew since the last Tick: the photos' pixels whose bitmaps those draws made go.
    if (sharedPictures_) sharedPictures_->Settle();
    bool changed = false;
    if (!limited_) {
        for (size_t i = 0; i < views_.size(); ++i)
            if (views_[i] && rate_[i] != animelogon::kFpsStill) changed = views_[i]->Tick() || changed;
        return changed;
    }
    // In turn from where the last Tick stopped, until this one's share is spent: an evaluation, and
    // the laying out a change brings, is timed as it goes; the rest wait for the next Tick, which
    // evaluates them for the moment it comes.
    const size_t n = views_.size();
    double spent = 0.0;
    size_t looked = 0;
    for (; looked < n && WorkBudget::More(spent); ++looked) {
        const size_t i = (budget_.Start() + looked) % n;
        if (!views_[i] || rate_[i] == animelogon::kFpsStill) continue;
        const unsigned evaluations = views_[i]->Evaluations();
        const double from = Seconds();
        const bool differs = views_[i]->Tick();
        const double took = Seconds() - from;
        if (differs) ++changes_[i];
        spent += budget_.Looked(i, took, views_[i]->Evaluations() != evaluations, differs);
        changed = differs || changed;
    }
    std::vector<bool> live(n), everySecond(n);
    for (size_t i = 0; i < n; ++i) {
        live[i] = views_[i] && rate_[i] != animelogon::kFpsStill;
        everySecond[i] = live[i] && views_[i]->EverySecond();
    }
    const WorkBudget::Shed shed = budget_.Ended(looked, Seconds(), live, everySecond);
    if (shed.hide.empty()) return changed;
    Hide(shed);
    return true;
}

void ComponentLayer::Hide(const WorkBudget::Shed &shed) {
    size_t shown = 0;
    for (const auto &view : views_)
        if (view) ++shown;
    // Which went, the costliest first, by their place in the layer and their component.
    std::wstring which;
    for (size_t k = 0; k < shed.hide.size() && k < 8; ++k) {
        const size_t i = shed.hide[k];
        which += (k ? L", #" : L"#") + std::to_wstring(i) + L" (" +
                 (components_[i].empty() ? std::wstring(L"format 1") : components_[i].substr(0, 8)) + L")";
    }
    if (shed.hide.size() > 8) which += L" and " + std::to_wstring(shed.hide.size() - 8) + L" more";
    ALOG(L"components: behind on every frame for %.1f s, needing %.2f s of every second -- %zu of %zu hidden for the rest of "
         L"this screen, leaving %.2f s: %s",
         shed.behind, shed.needed, shed.hide.size(), shown, shed.left, which.c_str());
    // Letting go of what it laid out returns its memory; Direct2D's resources go under the lock the
    // decoders share the device context with, as drawing does.
    DeviceLock lock(device_.Get());
    for (size_t i : shed.hide) views_[i].reset();
}

void ComponentLayer::SetEntrance(float seconds) {
    for (auto &view : views_)
        if (view) view->SetEntrance(seconds);
}

bool ComponentLayer::Entering() const {
    for (const auto &view : views_)
        if (view && view->Entering()) return true;
    return false;
}

bool ComponentLayer::Draw(IDXGISurface *surface, UINT width, UINT height, size_t slot, const std::vector<size_t> &which,
                          float opacity, bool coverage) {
    // Those the budget hid are left out.
    const animelogon::SkinView *first = nullptr;
    for (size_t k : which) {
        if (k >= views_.size()) return false;
        if (!views_[k]) continue;
        if (!views_[k]->context()) return false;
        if (!first) first = views_[k].get();
    }
    if (!first) return true;
    DeviceLock lock(device_.Get());
    // In the surface's own format: eight bits, or half floats on an HDR display (presenter.h DrawLit).
    DXGI_SURFACE_DESC desc{};
    if (FAILED(surface->GetDesc(&desc))) return false;
    const D2D1_BITMAP_PROPERTIES1 props =
        D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
                                D2D1::PixelFormat(desc.Format, coverage ? D2D1_ALPHA_MODE_PREMULTIPLIED : D2D1_ALPHA_MODE_IGNORE));
    ComPtr<ID2D1Bitmap1> target;
    if (FAILED(first->context()->CreateBitmapFromDxgiSurface(surface, &props, &target))) return false;
    bool ok = true;
    for (size_t k : which) {
        if (!views_[k]) continue;
        // Under the budget, the first draw in this slot since a Tick changed the view lays it out
        // again, which the budget counts against the view.
        std::vector<unsigned> &drawn = drawnChange_[k];
        const bool laysOut = limited_ && (slot >= drawn.size() || drawn[slot] != changes_[k]);
        const double from = laysOut ? Seconds() : 0.0;
        ok = views_[k]->Draw(target.Get(), width, height, slot, opacity) && ok;
        if (!laysOut) continue;
        budget_.Laid(k, Seconds() - from);
        if (slot >= drawn.size()) drawn.resize(slot + 1, ~0u);  // a slot not drawn in yet lays it out
        drawn[slot] = changes_[k];
    }
    return ok;
}
