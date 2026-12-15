#include "livepanels.h"

#include <algorithm>
#include <set>
#include <utility>

#include "animelogon/alc.h"
#include "animelogon/settings.h"

#include "library.h"
#include "parts.h"
#include "pictures.h"

namespace app {

using namespace animelogon;

namespace {

// How long the device stays open after a spectrum was last asked for, and how long a panel's view is
// kept after it was last drawn.
constexpr ULONGLONG kListenMs = 3000, kKeepMs = 5000;
// Frames asked for closer together than this share one look at the sound.
constexpr ULONGLONG kAnalyseMs = 8;

// An instance's component and the values it takes, as the logon screen resolves them.
bool LoadInstance(const Library &library, const theme::Instance &i, skin::Skin *skin, skin::Values *values) {
    if (!library.LoadSkin(i.ref, skin)) return false;
    values->clear();
    for (const auto &[key, value] : i.sets)
        if (skin::Accepts(*skin, key, value)) (*values)[key] = value;
    return true;
}

// Whether the page draws a panel from frames.
bool Moves(const skin::Panel &panel) { return skin::Listens(panel) || skin::MovesOnItsOwn(panel); }

// The key a drawn panel is placed by: a format 2 one's own place among the markup's panels.
size_t PanelNumber(const skin::Resolved &r, size_t k) { return r.panels[k].part > 0 ? (size_t)r.panels[k].part : k + 1; }

uint64_t NowTicks() {
    FILETIME utc{};
    GetSystemTimeAsFileTime(&utc);
    return (uint64_t)utc.dwHighDateTime << 32 | utc.dwLowDateTime;
}

}  // namespace

std::vector<std::wstring> LivePanels::Panels(const theme::Theme &theme, bool moving, bool blending, const Division *division) const {
    std::vector<std::wstring> out;
    // The levels the page already draws a panel of from frames: whatever lies higher there it draws too.
    std::set<size_t> begun;
    for (size_t n = 0; n < theme.components.size(); ++n) {
        const theme::Instance &i = theme.components[n];
        skin::Skin skin;
        skin::Values values;
        if (!i.visible || !LoadInstance(library_, i, &skin, &values)) continue;
        // A format 2 component's words written with the clock settings, as the pictures of the theme
        // write them, where a <picture> with none chosen shows the sample (the theme page's stage).
        skin.samples = true;
        const skin::Resolved r = skin::Resolve(skin, values, library_.settings().clock, UserFormat());
        const size_t level = division ? division->LevelOf(n) : 0;
        for (size_t k = 0; k < r.panels.size(); ++k) {
            const bool own = Moves(r.panels[k]) ? moving : blending && r.panels[k].blend != skin::Blend::Normal;
            if (own) begun.insert(level);
            if (begun.count(level)) out.push_back(i.id + L".p" + std::to_wstring(PanelNumber(r, k)));
        }
    }
    return out;
}

bool LivePanels::Frame(const std::wstring &stream, const theme::Theme &theme, const std::wstring &instance, size_t panel,
                       UINT width, UINT height, const LockMoment *lock, bool samples, Picture *out, RECT *where, bool *same,
                       int *next, std::vector<SkinView::Glass> *glasses, RECT *patch, skin::Blend *blend) {
    if (same) *same = false;
    if (patch) *patch = RECT{};
    *next = kLiveIdleMs;
    const std::function<Drawn()> draw = Ask(stream, theme, instance, panel, width, height, lock, samples, !same);
    const Drawn d = draw ? draw() : Drawn{};
    if (!d.drawn) return false;
    *next = d.next;
    if (glasses) *glasses = d.glasses;
    if (blend) *blend = d.blend;
    if (same) *same = d.same;
    if (d.same) return true;
    *where = d.where;
    if (!patch || IsRectEmpty(&d.patch)) {
        *out = *d.picture;
        return true;
    }
    *patch = d.patch;
    out->width = (UINT)(d.patch.right - d.patch.left);
    out->height = (UINT)(d.patch.bottom - d.patch.top);
    out->bgra.resize((size_t)out->width * out->height * 4);
    for (UINT y = 0; y < out->height; ++y)
        std::copy_n(d.picture->bgra.data() + (((size_t)d.patch.top + y) * d.picture->width + d.patch.left) * 4, (size_t)out->width * 4,
                    out->bgra.data() + (size_t)y * out->width * 4);
    return true;
}

std::function<LivePanels::Drawn()> LivePanels::Ask(const std::wstring &stream, const theme::Theme &theme, const std::wstring &instance, size_t panel,
                                                   UINT width, UINT height, const LockMoment *lock, bool samples, bool fresh) {
    const theme::Instance *found = nullptr;
    for (const theme::Instance &i : theme.components)
        if (i.id == instance && i.visible) found = &i;
    if (!found || !panel) return nullptr;
    const ClockStyle &clock = library_.settings().clock;

    // Another component, other values, other clock settings (which a format 2 panel's words are
    // written with) or another person start it afresh; another size goes on with it as it is.
    std::wstring signature = found->ref + L"|" + std::to_wstring(panel);
    for (const auto &[key, value] : found->sets) signature += L"|" + key + L"=" + value;
    signature += std::wstring(L"|clock=") + ToString(clock.hours) + (clock.ampm ? L",ampm," : L",,") + ToString(clock.date) +
                 L"," + clock.locale;
    if (lock) signature += L"|lock=" + lock->user;
    if (samples && !lock) signature += L"|samples";
    Entry &entry = views_[stream + L"/" + instance + L".p" + std::to_wstring(panel)];
    std::function<void(LivePreview &)> show;
    if (entry.signature != signature) {
        skin::Skin skin;
        skin::Values values;
        if (!LoadInstance(library_, *found, &skin, &values)) return nullptr;
        // An empty <picture> shows the sample only on the stage, never as the lock screen shows it.
        skin.samples = samples && !lock;
        const RegionalFormat format = UserFormat();
        if (skin.format2) {
            // Evaluated as the logon screen evaluates it, frame after frame, its one panel alone: one
            // the data shows only at times (a record while something plays) is drawn as nothing until
            // then, rather than looked for now.
            const skin::PreviewPlacement placed = skin::PlaceForPreview(skin, values);
            entry.listens = placed.instance->reads().audio;
            entry.paused = (int)skin.format2->paused;
            show = [placed, panel, user = lock ? lock->user : std::wstring(), clock, format](LivePreview &view) {
                view.Show(placed, (int)panel, true, user, clock, format);
            };
        } else {
            // Format 1 has every panel always: the one asked for, resolved, its words filled in as drawn.
            skin::Resolved r = skin::Resolve(skin, values, clock, format);
            size_t k = 0;
            while (k < r.panels.size() && PanelNumber(r, k) != panel) ++k;
            if (k == r.panels.size()) return nullptr;
            skin::Panel kept = std::move(r.panels[k]);
            r.panels.assign(1, std::move(kept));
            entry.listens = skin::Listens(r.panels[0]);
            entry.paused = (int)alc::Paused::None;
            show = [r = std::move(r), clock, format](LivePreview &view) { view.Show(r, clock, format); };
        }
        entry.sample = data::Sample(NowTicks());
        entry.signature = signature;
        ++entry.set;
    }
    entry.used = GetTickCount64();
    // The components' cap for the power the machine is on, no faster than a preview draws.
    int rate = ComponentFrameRateNow(library_.settings().render, onBattery_, saver_, (alc::Paused)entry.paused);
    if (rate == kFpsDisplay || rate > kLivePreviewFps) rate = kLivePreviewFps;
    // Only a spectrum keeps the output device listened to.
    static const spectrum::Frame kSilence{};
    return [view = entry.view, show = std::move(show), set = entry.set, rate, audio = entry.listens ? Heard() : kSilence,
            data = lock ? lock->data : entry.sample, width, height, fresh] {
        Drawn d;
        if (show) view->show = show;
        // The view is kept, and shown the component afresh: a panel dragged on the stage is not set up
        // from nothing for each step. Not one whose graphics card went away or is no longer the one
        // chosen.
        const bool made = !view->preview || view->preview->Stale();
        if (made) view->preview = std::make_unique<LivePreview>();
        if ((made || view->shown != set) && view->show) view->show(*view->preview);
        view->shown = set;
        LivePreview &preview = *view->preview;
        preview.SetRate(rate);
        if (!preview.Step(data, audio, width, height, fresh ? nullptr : &d.same, fresh ? nullptr : &d.patch)) return d;
        d.drawn = true;
        if (preview.Moving()) d.next = std::max(1, 1000 / rate), d.rate = rate;
        d.picture = &preview.Latest();
        d.where = preview.Where();
        d.glasses = preview.Glasses();
        d.blend = preview.Blend();
        return d;
    };
}

void LivePanels::LetGo(Entry *entry) {
    // What it drew on is in use where panels are drawn, and nothing of it may go while it is.
    if (aside_) aside_([view = std::exchange(entry->view, nullptr)] { view->preview.reset(); });
}

void LivePanels::Forget() {
    for (auto &[name, entry] : views_) LetGo(&entry);
    views_.clear();
}

const spectrum::Frame &LivePanels::Heard() {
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

bool LivePanels::Channels(size_t count, std::vector<float> *left, std::vector<float> *right, float *rate) {
    asked_ = GetTickCount64();
    if (!capture_.Listening()) capture_.Start();  // this person's default output
    return capture_.Channels(count, left, right, rate);
}

void LivePanels::Idle() {
    const ULONGLONG now = GetTickCount64();
    if (capture_.Listening() && now - asked_ > kListenMs) capture_.Stop();
    for (auto it = views_.begin(); it != views_.end();) {
        if (now - it->second.used <= kKeepMs) {
            ++it;
            continue;
        }
        LetGo(&it->second);
        it = views_.erase(it);
    }
}

}  // namespace app
