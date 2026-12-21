// The components of a live screen (overlaylive.h): setting up the instances each display shows, with what
// they read, their frontend scripts, their backends and the keys they take; retiring those of a theme
// that went; and placing them where Windows puts its password box.

#include "overlaylive.h"

#include <algorithm>

#include "animelogon/components.h"
#include "animelogon/log.h"

#include "keyhook.h"
#include "screen.h"

namespace overlay {

// The keys the components take, unless the settings say every key wakes the screen: each
// instance's <permissions><keys>, the primary display's theme's instances first; the first instance
// to take a key has it.
void Appearance::takeKeys() {
    g_pressKeys.clear();
    wake::KeySet keys;
    if (settings.componentInput)
        for (size_t i = 0; i < shown.size(); ++i)
            for (const plan::Component &c : shown[i]->components) {
                const auto it = byKey.find(c.key);
                if (!c.format2 || it == byKey.end() || it->second == kNone) continue;
                // Each key its <permissions> declares: a built-in method's action, or a call of a
                // function of its frontend script or its backend, as a button's would be.
                for (const animelogon::alc::KeyTake &k : c.format2->component().keys) {
                    press::Outcome o{false, k.action, it->second};
                    if (k.action.empty()) {
                        o.call.function = k.function;
                        o.call.args = k.args;
                        o.call.script = k.script;
                    }
                    if (g_pressKeys.emplace((DWORD)k.code, o).second) keys.set(k.code);
                }
            }
    keyhook::Subscribe(keys);
    if (keys.any()) ALOG(L"components: %zu key(s) taken, one press each time the screen comes up", keys.count());
}

// The instances of a theme that has given way to another, and is on no display any more, are over: their
// scripts get their last words, and the same theme coming back later starts them anew. Before
// setUpComponents sets up those of the theme that came.
void Appearance::retireComponents(const std::set<std::wstring> &keys) {
    std::vector<size_t> instances;
    for (const std::wstring &key : keys) {
        const auto it = byKey.find(key);
        if (it == byKey.end()) continue;
        if (it->second != kNone) instances.push_back(it->second);
        byKey.erase(it);
    }
    if (instances.empty()) return;
    for (size_t i : instances) g_press.Forget(i);
    fronts->Leave(instances);
    layer.Retire(instances);
    ALOG(L"components: %zu instance(s) left the screen with their theme", instances.size());
}

void Appearance::setUpComponents() {
    bool any = false;
    for (const plan::Display *d : shown) any = any || !d->components.empty();
    // With none to show, those there were are still to be taken off the displays.
    if (!any && layerReady <= 0) return;
    if (!layerReady) {
        layerReady = layer.Init(presenter.device()) ? 1 : -1;
        // The components share the frame loop with everything else on the screen, the watchdog's
        // heartbeat and a press that wakes it included: they keep to a budget (workbudget.h).
        if (layerReady > 0) layer.LimitWork();
        // Format 2 components show what they choose for the lock screen or the start-up screen.
        const screen::Session at = screen::ReadSession(g_overlay.session);
        layer.SetSession(at.signedIn, at.user);
    }
    if (layerReady < 0) return;
    // For each display the instances it shows, and which of its components each of them is.
    std::vector<std::vector<size_t>> perTarget(targets.size()), places(targets.size());
    for (size_t i = 0; i < shown.size(); ++i) {
        for (const plan::Component &c : shown[i]->components) {
            auto it = byKey.find(c.key);
            if (it == byKey.end()) {
                size_t index = kNone;
                if (c.format2 ? !layer.Add(c.format2, settings.clock, format, &index, c.component)
                               : !layer.Add(c.drawing, settings.clock, format, &index)) {
                    ALOG(L"components: %s could not be set up -- left out", c.key.c_str());
                    index = kNone;
                }
                it = byKey.emplace(c.key, index).first;
            }
            if (it->second != kNone) {
                perTarget[i].push_back(it->second);
                places[i].push_back((size_t)(&c - shown[i]->components.data()));
            }
            if (it->second != kNone && c.format2 && c.format2->reads().system && !system) {
                system = std::make_unique<SystemControl>();
                system->Start();
                feed->SetSystem(system.get());
            }
            // What runs follows all a component can read, not what its last evaluation did: a
            // counter switched on only when a branch first reads it would show nothing for its
            // first second, and its history would start over each time.
            const bool boot = c.format2 && (c.format2->reads().restart || c.format2->reads().uptime);
            if (it->second != kNone && c.format2 && (c.format2->reads().machine || c.format2->reads().network || boot)) {
                if (!machine) {
                    machine = std::make_unique<MachineFeed>();
                    feed->SetMachine(machine.get());
                }
                machine->Want(c.format2->reads().machine, c.format2->reads().network, boot);
            }
            if (it->second != kNone && c.format2 && c.format2->reads().keyboard) feed->ReadKeyboard();
            if (it->second != kNone && c.format2 && c.format2->reads().store) stores.Want(c.component);
            if (it->second != kNone && c.format2) feed->ReadPictures(c.format2->reads().cover, c.format2->reads().picture);
            if (it->second != kNone && c.format2 && c.format2->reads().sessionData()) feed->ReadSessionData();
        }
    }
    // The stores are there before the components are first drawn: they show their data at once.
    std::map<std::wstring, animelogon::expr::Value> storesNow;
    stores.Poll(&storesNow, true);
    for (const auto &[component, block] : storesNow) {
        layer.SetStore(component, block);
        fronts->Store(component, block);
    }
    std::map<std::wstring, std::vector<std::wstring>> secretsNow;
    stores.Secrets(&secretsNow);
    for (const auto &[component, filled] : secretsNow) {
        layer.SetSecrets(component, filled);
        fronts->Secrets(component, filled);
    }
    withComponents = layer.size() > 0;
    if (withComponents) presenter.SetComponents(&layer, perTarget, places);
    drawnInstances.clear();
    for (const std::vector<size_t> &shownThere : perTarget)
        for (size_t index : shownThere)
            if (std::find(drawnInstances.begin(), drawnInstances.end(), index) == drawnInstances.end()) drawnInstances.push_back(index);
    g_pressSystem = system.get();
    g_pressMedia = &mediaControl;
    // Their frontend scripts: those new start, and what the markup reads of them is there before
    // the script has said anything (what it kept last time).
    {
        std::vector<animelogon::front::Placement> withScripts;
        for (size_t i = 0; i < shown.size(); ++i)
            for (const plan::Component &c : shown[i]->components) {
                const auto it = byKey.find(c.key);
                if (!c.format2 || it == byKey.end() || it->second == kNone || !c.format2->component().frontend) continue;
                if (std::any_of(withScripts.begin(), withScripts.end(), [&](const auto &p) { return p.view == it->second; })) continue;
                withScripts.push_back({it->second, c.component, animelogon::ComponentDir(c.component), c.instance, shown[i]->themeId,
                                       c.format2, c.values});
            }
        const screen::Session at = screen::ReadSession(g_overlay.session);
        fronts->Cover(at.signedIn, at.user, withScripts);
        for (const animelogon::front::Placement &p : withScripts) layer.SetScript(p.view, fronts->Variables(p.view));
    }
    takeKeys();
    // The placements of components with a backend, for the service, which runs their backends
    // while the screen is up; not on the ordinary desktop (--windowed).
    g_pressCallers.assign(layer.size(), {});
    std::vector<animelogon::backend::Instance> withBackends;
    for (size_t i = 0; i < shown.size(); ++i)
        for (const plan::Component &c : shown[i]->components) {
            const auto it = byKey.find(c.key);
            if (!c.format2 || it == byKey.end() || it->second == kNone) continue;
            g_pressCallers[it->second] = {c.component, c.instance, shown[i]->themeId};
            if (animelogon::alc::HasBackend(c.format2->component()))
                withBackends.push_back({c.component, c.instance, shown[i]->themeId, shown[i]->monitorKey, c.values, {}});
        }
    if (!opt.windowed) {
        const screen::Session at = screen::ReadSession(g_overlay.session);
        calls->Cover(at.signedIn, at.user, std::move(withBackends));
    }
    g_pressCalls = &*calls;
    // The components' buttons take presses while this screen is up, unless the settings say
    // every press wakes it.
    if (withComponents && settings.componentInput) {
        g_pressPresenter = &presenter;
        g_pressLayer = &layer;
        g_pressFronts = &*fronts;
    }
}

void Appearance::componentsStart() {
    componentsPlaced =
        !withComponents || opt.windowed || plan.componentDisplays != animelogon::ComponentDisplays::Auto;
}

void Appearance::placeComponents() {
    RECT monitor{};
    const wchar_t *why = L"";
    if (componentsPlaced || !screen::CredentialMonitor(&monitor, &why) || !presenter.MoveComponentsTo(monitor)) return;
    componentsPlaced = true;
    std::wstring key = L"?";
    for (const plan::Display *d : shown)
        if (EqualRect(&d->rect, &monitor)) key = d->monitorKey;
    ALOG(L"components: the password box is on display %s %ldx%ld (%s) -- the components are drawn there", key.c_str(),
         monitor.right - monitor.left, monitor.bottom - monitor.top, why);
}

}  // namespace overlay
