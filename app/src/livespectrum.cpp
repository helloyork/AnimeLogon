#include "livespectrum.h"

#include "animelogon/components.h"
#include "animelogon/log.h"

#include "library.h"
#include "pictures.h"

namespace app {

using namespace animelogon;

namespace {

// How long the device stays open after the page last asked for a frame, and how long a panel's
// view is kept after it was last drawn.
constexpr ULONGLONG kListenMs = 3000, kKeepMs = 5000;
// Frames asked for closer together than this share one look at the sound.
constexpr ULONGLONG kAnalyseMs = 8;

// An instance's component with the values it takes, as the logon screen resolves it: a format 2
// component's words written with the clock settings, as the pictures of the theme write them.
bool ResolveInstance(const Library &library, const theme::Instance &i, skin::Resolved *out) {
    skin::Skin skin;
    if (!library.LoadSkin(i.ref, &skin)) return false;
    // Drawn on the theme page's stage, where a <picture> with none chosen shows the sample.
    skin.samples = true;
    skin::Values values;
    for (const auto &[key, value] : i.sets)
        if (skin::Accepts(skin, key, value)) values[key] = value;
    *out = skin::Resolve(skin, values, library.settings().clock, UserFormat());
    return true;
}

bool HoldsSpectrum(const skin::Panel &panel) { return skin::Listens(panel); }

// The key a drawn panel is placed by: a format 2 one's own place among the markup's panels.
size_t PanelNumber(const skin::Resolved &r, size_t k) { return r.panels[k].part > 0 ? (size_t)r.panels[k].part : k + 1; }

}  // namespace

std::vector<std::wstring> LiveSpectrum::Panels(const theme::Theme &theme) const {
    std::vector<std::wstring> out;
    for (const theme::Instance &i : theme.components) {
        skin::Resolved r;
        if (!i.visible || !ResolveInstance(library_, i, &r)) continue;
        for (size_t k = 0; k < r.panels.size(); ++k)
            if (HoldsSpectrum(r.panels[k])) out.push_back(i.id + L".p" + std::to_wstring(PanelNumber(r, k)));
    }
    return out;
}

bool LiveSpectrum::Frame(const std::wstring &stream, const theme::Theme &theme, const std::wstring &instance,
                         size_t panel, UINT width, UINT height, const data::Snapshot &data, Picture *out, RECT *where) {
    const theme::Instance *found = nullptr;
    for (const theme::Instance &i : theme.components)
        if (i.id == instance && i.visible) found = &i;
    skin::Resolved r;
    if (!found || !panel || !ResolveInstance(library_, *found, &r)) return false;
    size_t k = 0;
    while (k < r.panels.size() && PanelNumber(r, k) != panel) ++k;
    if (k == r.panels.size()) return false;
    skin::Panel alone = std::move(r.panels[k]);
    r.panels.assign(1, std::move(alone));

    const ULONGLONG now = GetTickCount64();
    Heard();

    // Another component, other values or another size start the bands afresh; so do other clock
    // settings, which a format 2 panel's words were written with.
    std::wstring signature = found->ref + L"|" + std::to_wstring(panel) + L"|" + std::to_wstring(width) + L"x" +
                             std::to_wstring(height);
    for (const auto &[key, value] : found->sets) signature += L"|" + key + L"=" + value;
    const ClockStyle &clock = library_.settings().clock;
    signature += std::wstring(L"|clock=") + ToString(clock.hours) + (clock.ampm ? L",ampm," : L",,") + ToString(clock.date) +
                 L"," + clock.locale;
    Entry &entry = views_[stream + L"/" + instance + L".p" + std::to_wstring(panel)];
    if (!entry.view) entry.view = std::make_unique<LivePreview>();
    entry.used = now;
    return entry.view->Draw(signature, r, library_.settings().clock, UserFormat(), data, width, height, heard_, out, where);
}

const spectrum::Frame &LiveSpectrum::Heard() {
    const ULONGLONG now = GetTickCount64();
    asked_ = now;
    if (!capture_.Listening()) capture_.Start();  // this person's default output
    if (now - analysed_ >= kAnalyseMs) {
        float rate = 0.0f;
        if (capture_.Latest(&samples_, &rate)) analyzer_.Run(samples_.data(), samples_.size(), rate, now / 1000.0, &heard_);
        else heard_ = {{}, 0.0f, false, now / 1000.0};  // not open yet: silence
        analysed_ = now;
    }
    return heard_;
}

bool LiveSpectrum::Channels(size_t count, std::vector<float> *left, std::vector<float> *right, float *rate) {
    asked_ = GetTickCount64();
    if (!capture_.Listening()) capture_.Start();  // this person's default output
    return capture_.Channels(count, left, right, rate);
}

void LiveSpectrum::Idle() {
    const ULONGLONG now = GetTickCount64();
    if (capture_.Listening() && now - asked_ > kListenMs) capture_.Stop();
    for (auto it = views_.begin(); it != views_.end();) {
        if (now - it->second.used > kKeepMs) it = views_.erase(it);
        else ++it;
    }
}

}  // namespace app
