#include "animelogon/alc.h"

#include "animelogon/skin.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cwchar>
#include <cwctype>
#include <functional>
#include <memory>
#include <set>

#include "animelogon/alcplaces.h"
#include "animelogon/alctext.h"
#include "animelogon/data.h"
#include "animelogon/files.h"
#include "animelogon/netallow.h"
#include "animelogon/luascan.h"
#include "animelogon/material.h"
#include "animelogon/pattern.h"
#include "animelogon/secure.h"
#include "animelogon/sha256.h"
#include "animelogon/text.h"

namespace animelogon::alc {

const Attribute *Node::Find(std::wstring_view attribute) const {
    for (const Attribute &a : attributes)
        if (a.name == attribute) return &a;
    return nullptr;
}

const Setting *Component::FindSetting(std::wstring_view id) const {
    for (const Setting &s : settings)
        if (s.id == id) return &s;
    return nullptr;
}

const Group *Component::FindGroup(std::wstring_view id) const {
    for (const Group &g : groups)
        if (g.id == id) return &g;
    return nullptr;
}

const wchar_t *PresetName(Preset preset) {
    switch (preset) {
        case Preset::Animation: return L"animation";
        case Preset::Shadow: return L"shadow";
        case Preset::Reflection: return L"reflection";
        case Preset::Backdrop: return L"backdrop";
        case Preset::TextEffects: return L"texteffects";
        case Preset::TextStyle: return L"textstyle";
        case Preset::Blend: return L"blend";
        case Preset::DateTime: return L"datetime";
        case Preset::Glow: return L"glow";
        default: return L"";
    }
}

bool ForAnyElement(const std::wstring &tag) {
    for (const Preset p : {Preset::Backdrop, Preset::TextEffects, Preset::TextStyle, Preset::Glow})
        if (tag == PresetName(p)) return true;
    return false;
}

bool IsReadyMade(const std::wstring &tag) {
    for (const Preset p : {Preset::Animation, Preset::Shadow, Preset::Reflection, Preset::Blend, Preset::DateTime})
        if (tag == PresetName(p)) return true;
    return ForAnyElement(tag);
}

std::wstring PresetAttribute(Preset preset, const std::wstring &field) {
    if (preset == Preset::Animation) {
        if (field == L"effect") return L"enter";
        if (field == L"delay") return L"enter-delay";
        if (field == L"duration") return L"enter-duration";
    }
    // Written as the element's attributes are: padding-x for padding_x, outline-color for outline_color.
    if (preset == Preset::Backdrop || preset == Preset::TextEffects || preset == Preset::TextStyle) {
        std::wstring attribute = field;
        std::replace(attribute.begin(), attribute.end(), L'_', L'-');
        return attribute;
    }
    return field;
}

namespace {

// EffectiveText; with `themed` false, without what the theme's material gives a plate that keeps no fill.
std::wstring TextOf(const Component &component, const std::map<std::wstring, std::wstring> &values, const Setting &setting, bool themed);

}  // namespace

bool FollowsTheme(const Component &component, const std::map<std::wstring, std::wstring> &values, const Setting &setting) {
    const auto material = values.find(skin::kThemeMaterial);
    if (material == values.end() || !setting.readyMade || setting.name != L"fill" || !material::ForThemes(material->second)) return false;
    if (const auto kept = values.find(setting.id); kept != values.end() && IsValue(setting, kept->second)) return false;
    const Group *g = component.FindGroup(setting.group);
    if (!g || g->preset != Preset::Backdrop) return false;
    // The shape is read without the theme's material. A file may have a shape follow a plate's fill, its own or
    // another plate's: what the shape is would then ask whether that fill follows the theme, which asks for a
    // shape again, and so on without end. No shape is the name of a material, so nothing is lost.
    if (const Setting *shape = component.FindSetting(g->id + L".shape")) return TextOf(component, values, *shape, false) == L"plate";
    for (const Group::Fixed &f : g->fixed) {
        if (f.field != L"shape") continue;
        const Setting *follows = f.follows.empty() ? nullptr : component.FindSetting(f.follows);
        return (follows ? TextOf(component, values, *follows, false) : f.value) == L"plate";
    }
    return false;
}

std::wstring EffectiveText(const Component &component, const std::map<std::wstring, std::wstring> &values, const Setting &setting) {
    return TextOf(component, values, setting, true);
}

namespace {

std::wstring TextOf(const Component &component, const std::map<std::wstring, std::wstring> &values, const Setting &setting, bool themed) {
    // A chain of settings that follow one another is checked for loops when the file is read, and
    // is at most as long as there are settings.
    const Setting *at = &setting;
    for (size_t hops = 0; at && hops <= component.settings.size(); ++hops) {
        if (const auto kept = values.find(at->id); kept != values.end() && IsValue(*at, kept->second))
            return IsValue(setting, kept->second) ? kept->second : setting.fallback;
        if (themed && FollowsTheme(component, values, *at)) {
            // A choice of the component's own that follows the plate's material may not have this one.
            const std::wstring &theme = values.find(skin::kThemeMaterial)->second;
            return IsValue(setting, theme) ? theme : setting.fallback;
        }
        if (at->follows.empty()) return IsValue(setting, at->fallback) ? at->fallback : setting.fallback;
        at = component.FindSetting(at->follows);
    }
    return setting.fallback;
}

}  // namespace

bool ReadyMadeOn(const Component &component, const std::map<std::wstring, std::wstring> &values, const Group &group) {
    const Setting *s = group.toggle.empty() ? nullptr : component.FindSetting(group.toggle);
    if (!s) return true;
    const std::wstring text = EffectiveText(component, values, *s);
    return group.option.empty() ? text == L"true" || text == L"on" : text == group.option;
}

namespace {

// ReadyMadeValues, the colours `recolored` holds read as it says.
std::vector<std::pair<std::wstring, std::wstring>> ValuesOf(const Component &component, const std::map<std::wstring, std::wstring> &values,
                                                            const Group &group, const std::map<std::wstring, std::wstring> &recolored) {
    auto text = [&](const Setting &s) {
        const auto ink = recolored.find(s.id);
        return ink != recolored.end() ? ink->second : EffectiveText(component, values, s);
    };
    std::vector<std::pair<std::wstring, std::wstring>> out;
    for (const Setting &s : component.settings)
        if (s.group == group.id) out.emplace_back(PresetAttribute(group.preset, s.name), text(s));
    for (const Group::Fixed &f : group.fixed) {
        const Setting *follows = f.follows.empty() ? nullptr : component.FindSetting(f.follows);
        out.emplace_back(PresetAttribute(group.preset, f.field), follows ? text(*follows) : f.value);
    }
    return out;
}

}  // namespace

std::map<std::wstring, std::wstring> Recolored(const Component &component, const std::map<std::wstring, std::wstring> &values) {
    std::map<std::wstring, std::wstring> out;
    for (const Group &g : component.groups) {
        if (g.preset != Preset::Backdrop) continue;
        const auto named = std::find_if(g.fixed.begin(), g.fixed.end(), [](const Group::Fixed &f) { return f.field == L"recolors"; });
        const Setting *of = named != g.fixed.end() ? component.FindSetting(named->follows) : nullptr;
        if (!of || !ReadyMadeOn(component, values, g)) continue;
        std::map<std::wstring, std::wstring> has;
        for (auto &[name, value] : ValuesOf(component, values, g, {})) has[name] = std::move(value);
        // The colour the plate's material asks of the words over it, if it does.
        const material::Material &made = material::Of(has[L"fill"]);
        const std::wstring ink = made.ink && has[L"shape"] == L"plate" ? has[made.ink] : std::wstring();
        if (ink.empty()) continue;
        const std::wstring color = EffectiveText(component, values, *of);
        for (const Setting &s : component.settings) {
            if (s.kind != SettingKind::Color || EffectiveText(component, values, s) != color) continue;
            const Group *in = s.group.empty() ? nullptr : component.FindGroup(s.group);
            if (!in || in->preset == Preset::None || in->preset == Preset::TextStyle) out.emplace(s.id, ink);
        }
    }
    return out;
}

std::vector<std::pair<std::wstring, std::wstring>> ReadyMadeValues(const Component &component, const std::map<std::wstring, std::wstring> &values,
                                                                   const Group &group) {
    return ValuesOf(component, values, group, Recolored(component, values));
}

expr::Value SettingsTable(const Component &component, const std::map<std::wstring, std::wstring> &values) {
    const std::map<std::wstring, std::wstring> recolored = Recolored(component, values);
    auto settings = std::make_shared<expr::Table>();
    std::map<std::wstring, std::shared_ptr<expr::Table>> groups;
    for (const Group &g : component.groups) {
        groups[g.id] = std::make_shared<expr::Table>();
    }
    for (const Setting &s : component.settings) {
        const auto ink = recolored.find(s.id);
        const std::wstring text = ink != recolored.end() ? ink->second : EffectiveText(component, values, s);
        const expr::Value v = ValueOf(s, &text);
        if (s.group.empty()) settings->fields[s.name] = v;
        else if (const auto g = groups.find(s.group); g != groups.end()) g->second->fields[s.name] = v;
    }
    for (auto &[id, table] : groups) settings->fields[id] = expr::Value::Of(std::move(table));
    return expr::Value::Of(std::move(settings));
}

const Namespace::Action *Namespace::FindAction(std::wstring_view action) const {
    for (const Action &a : actions)
        if (a.name == action) return &a;
    return nullptr;
}

bool Namespace::HasEvent(std::wstring_view event) const {
    return std::any_of(events.begin(), events.end(), [&](const Event &e) { return e.name == event; });
}

bool IsNamespaceName(std::wstring_view name) {
    if (name.empty() || name.size() > kMaxNamespaceName) return false;
    bool start = true;  // a part starts here
    for (wchar_t c : name) {
        if (c == L'.') {
            if (start) return false;
            start = true;
            continue;
        }
        const bool letter = c >= L'a' && c <= L'z';
        if (start ? !letter : !(letter || (c >= L'0' && c <= L'9') || c == L'-')) return false;
        start = false;
    }
    return !start;
}

bool IsActionName(std::wstring_view name) {
    if (name.empty() || name.size() > kMaxActionName || name[0] < L'a' || name[0] > L'z') return false;
    return std::all_of(name.begin(), name.end(), [](wchar_t c) { return (c >= L'a' && c <= L'z') || (c >= L'0' && c <= L'9') || c == L'-'; });
}

namespace {

// N in an action's ":N", a whole number from 1 to `most` without a sign or leading zeros; 0 when
// it is not one.
int PageNumber(const std::wstring &text, int most) {
    if (text.empty() || text.size() > 3 || text[0] < L'1' || text[0] > L'9') return 0;
    int n = 0;
    for (wchar_t c : text) {
        if (c < L'0' || c > L'9') return 0;
        n = n * 10 + (c - L'0');
    }
    return n <= most ? n : 0;
}

}  // namespace

// N in a system action: a whole number from 0 to 100 without leading zeros, -1 when it is not one.
int Percent(const std::wstring &text) {
    if (text.empty() || text.size() > 3 || (text.size() > 1 && text[0] == L'0')) return -1;
    int n = 0;
    for (wchar_t c : text) {
        if (c < L'0' || c > L'9') return -1;
        n = n * 10 + (c - L'0');
    }
    return n <= 100 ? n : -1;
}

bool ParseSystemAction(const std::wstring &action, SystemAction *out) {
    SystemAction a;
    if (action == L"system.mute.toggle") {
        a.what = SystemAction::What::Mute;
        a.how = SystemAction::How::Toggle;
    } else {
        std::wstring rest;
        if (action.compare(0, 14, L"system.volume.") == 0) {
            a.what = SystemAction::What::Volume;
            rest = action.substr(14);
        } else if (action.compare(0, 18, L"system.brightness.") == 0) {
            a.what = SystemAction::What::Brightness;
            rest = action.substr(18);
        } else {
            return false;
        }
        if (rest.compare(0, 5, L"step:") == 0 && rest.size() > 6 && (rest[5] == L'+' || rest[5] == L'-')) {
            const int n = Percent(rest.substr(6));
            if (n < 1) return false;
            a.how = SystemAction::How::Step;
            a.amount = rest[5] == L'+' ? n : -n;
        } else if (rest.compare(0, 4, L"set:") == 0) {
            const int n = Percent(rest.substr(4));
            if (n < 0) return false;
            a.how = SystemAction::How::Set;
            a.amount = n;
        } else {
            return false;
        }
    }
    if (out) *out = a;
    return true;
}

bool ParseWallpaperAction(const std::wstring &action, WallpaperAction *out) {
    WallpaperAction a;
    if (action == L"wallpaper.mute.toggle") {
        a.what = WallpaperAction::What::Mute;
    } else if (action.compare(0, 17, L"wallpaper.volume.") == 0) {
        const std::wstring rest = action.substr(17);
        a.what = WallpaperAction::What::Volume;
        if (rest.compare(0, 5, L"step:") == 0 && rest.size() > 6 && (rest[5] == L'+' || rest[5] == L'-')) {
            const int n = Percent(rest.substr(6));
            if (n < 1) return false;
            a.amount = rest[5] == L'+' ? n : -n;
        } else if (rest.compare(0, 4, L"set:") == 0) {
            const int n = Percent(rest.substr(4));
            if (n < 0) return false;
            a.set = true;
            a.amount = n;
        } else {
            return false;
        }
    } else {
        return false;
    }
    if (out) *out = a;
    return true;
}

bool ParseMediaAction(const std::wstring &action, MediaAction *out) {
    static const struct {
        const wchar_t *name;
        MediaAction::What what;
    } kPlain[] = {{L"media.toggle", MediaAction::What::Toggle}, {L"media.play", MediaAction::What::Play},
                  {L"media.pause", MediaAction::What::Pause},   {L"media.next", MediaAction::What::Next},
                  {L"media.previous", MediaAction::What::Previous}};
    MediaAction a;
    bool ok = false;
    for (const auto &p : kPlain)
        if (action == p.name) a.what = p.what, ok = true;
    // A whole number from 1 to `most` after a sign, without leading zeros; 0 when it is not one.
    auto signedNumber = [](const std::wstring &text, int most) {
        if (text.size() < 2 || (text[0] != L'+' && text[0] != L'-') || text[1] == L'0' || text.size() > 5) return 0;
        int n = 0;
        for (size_t i = 1; i < text.size(); ++i) {
            if (text[i] < L'0' || text[i] > L'9') return 0;
            n = n * 10 + (text[i] - L'0');
        }
        return n <= most ? (text[0] == L'+' ? n : -n) : 0;
    };
    if (!ok && action.compare(0, 11, L"media.seek:") == 0) {
        a.what = MediaAction::What::Seek;
        a.amount = signedNumber(action.substr(11), 3600);
        ok = a.amount != 0;
    } else if (!ok && action.compare(0, 19, L"media.progress.set:") == 0) {
        a.what = MediaAction::What::Progress;
        a.amount = Percent(action.substr(19));
        ok = a.amount >= 0;
    } else if (!ok && action.compare(0, 20, L"media.progress.step:") == 0) {
        a.what = MediaAction::What::Progress;
        a.relative = true;
        a.amount = signedNumber(action.substr(20), 100);
        ok = a.amount != 0;
    }
    if (ok && out) *out = a;
    return ok;
}

std::vector<size_t> MediaActionsToCarry(const std::vector<MediaAction> &asked) {
    using What = MediaAction::What;
    auto state = [](const MediaAction &a) { return a.what == What::Play || a.what == What::Pause; };
    std::vector<size_t> carried;
    for (size_t i = 0; i < asked.size(); ++i) {
        bool moot = false;
        for (size_t j = i + 1; state(asked[i]) && j < asked.size() && !moot; ++j) moot = state(asked[j]);
        if (!moot) carried.push_back(i);
    }
    return carried;
}

double SeekTo(const MediaAction &a, double position, double duration) {
    position = std::max(0.0, position);
    double to = -1.0;
    if (a.what == MediaAction::What::Seek) to = position + a.amount;
    else if (a.what == MediaAction::What::Progress && duration > 0.0)
        to = a.relative ? position + duration * a.amount / 100.0 : duration * a.amount / 100.0;
    if (to < 0.0 && a.what != MediaAction::What::Seek) return -1.0;
    to = std::max(0.0, to);
    return duration > 0.0 ? std::min(to, duration) : to;
}

bool IsBindable(const std::wstring &path) {
    return path == L"System.volume" || path == L"System.brightness" || path == L"Media.progress" || path == L"Wallpaper.volume";
}

std::wstring BoundAction(const std::wstring &path) {
    if (path == L"System.volume") return L"system.volume";
    if (path == L"System.brightness") return L"system.brightness";
    if (path == L"Media.progress") return L"media.progress";
    if (path == L"Wallpaper.volume") return L"wallpaper.volume";
    return path;
}

const std::vector<std::wstring> &ReservedNames() {
    // Format 2's: what AnimeLogon puts in a component's markup and scripts under its own names. A
    // later format that adds a name raises the format number, so a component written for this one
    // keeps every name not listed here for its own.
    static const std::vector<std::wstring> names = {
        L"Time",     L"Battery",  L"Power",         L"Media",       L"Session",  L"User",     L"Settings",
        L"Component", L"System",  L"Network",       L"Keyboard",    L"Wallpaper", L"Panel",   L"Screen",
        L"Theme",    L"Store",    L"Feed",          L"Private",     L"Service",  L"Notifications",
        L"Calendar", L"Focus",    L"Fetch",         L"Secret",      L"Signals",  L"Events",   L"Instances",
        L"every",    L"after",    L"fetch",         L"ws",          L"json",     L"xml",      L"rss",
        L"ics",      L"picture",  L"onChange",      L"onInstances", L"onStop",   L"Pointer",  L"Locale",
        // The component's words in the language it is shown in (alctext.h): a function the markup
        // finds where it calls it, so that {@const t = ...} and {#each list as t} name their own.
        L"t"};
    return names;
}

bool IsReserved(std::wstring_view name) {
    const auto &names = ReservedNames();
    return std::find(names.begin(), names.end(), name) != names.end();
}

// The markup finds its functions where it calls them (expr.h), so a name of its own ({@const},
// {#each}) may be one of theirs: t, though reserved in scripts, can name a constant or an item.
static bool IsMarkupLocal(std::wstring_view name) { return name == L"t"; }

void SplitStore(const Component &component, const expr::Value &block, expr::Value *feed, expr::Value *store) {
    auto f = std::make_shared<expr::Table>(), s = std::make_shared<expr::Table>();
    const expr::Table *t = block.table();
    if (t)
        for (const auto &[key, value] : t->fields) {
            const FeedModule *module = FindModule(component.feed, key);
            if (!module) continue;
            const expr::Value held = FittingValue(*module, value);
            if (!held.nil()) f->fields[key] = held;
        }
    for (const Entry &e : component.store) {
        expr::Value held = t ? t->Field(e.id) : expr::Value();
        if (!held.nil() && IsEntryValue(e, held, L"", nullptr)) s->fields[e.id] = held;
        else if (!e.fallback.nil()) s->fields[e.id] = e.fallback;
    }
    *feed = expr::Value::Of(f);
    *store = expr::Value::Of(s);
}

const Source *FindSource(const Component &component, std::wstring_view id) {
    for (const Source &src : component.sources)
        if (src.id == id) return &src;
    return nullptr;
}

void FetchView(const Component &component, const expr::Value &block, expr::Value *results, expr::Value *status) {
    auto r = std::make_shared<expr::Table>(), st = std::make_shared<expr::Table>();
    for (const Source &src : component.sources) {
        const expr::Value entry = block.table() ? block.table()->Field(src.id) : expr::Value();
        const expr::Table *e = entry.table();
        // An entry of its own has `checked` once it was tried; a table of entries by key has not.
        if (!e || (e->Field(L"checked").nil() && e->Field(L"value").nil())) continue;
        const expr::Value value = e->Field(L"value");
        if (!value.nil()) r->fields[src.id] = value;
        auto one = std::make_shared<expr::Table>();
        for (const wchar_t *field : {L"updated", L"checked", L"error"}) {
            const expr::Value v = e->Field(field);
            if (!v.nil()) one->fields[field] = v;
        }
        st->fields[src.id] = expr::Value::Of(one);
    }
    *results = expr::Value::Of(r);
    *status = expr::Value::Of(st);
}

expr::Value VarsOf(const Component &component, const expr::Value &kept) {
    auto out = std::make_shared<expr::Table>();
    for (const Entry &e : component.vars) {
        const expr::Value v = kept.table() ? kept.table()->Field(e.id) : expr::Value();
        if (!v.nil() && IsEntryValue(e, v, L"", nullptr)) out->fields[e.id] = v;
        else if (!e.fallback.nil()) out->fields[e.id] = e.fallback;
    }
    return expr::Value::Of(out);
}

bool IsAction(const std::wstring &action, int pages) {
    if (action == L"wake" || action == L"component.page.next" || action == L"component.page.previous") return true;
    if (ParseSystemAction(action, nullptr) || ParseMediaAction(action, nullptr) || ParseWallpaperAction(action, nullptr))
        return true;
    const std::wstring set = L"component.page.set:";
    return action.compare(0, set.size(), set) == 0 && PageNumber(action.substr(set.size()), pages) > 0;
}

bool Permissions::Media(std::wstring_view word) const { return std::find(media.begin(), media.end(), word) != media.end(); }

namespace {

// The built-in methods: each with its arguments and what it stands for (MethodAction), and what
// <permissions> must say for it (`need`: "volume", "brightness", a <media allow> word, or nothing).
struct Method {
    const wchar_t *name;
    int args;
    const wchar_t *need;
};
const Method kMethods[] = {
    {L"Screen.wake", 0, L""},           {L"Component.nextPage", 0, L""},
    {L"Component.previousPage", 0, L""}, {L"Component.setPage", 1, L""},      {L"System.setVolume", 1, L"volume"},
    {L"System.stepVolume", 1, L"volume"}, {L"System.toggleMute", 0, L"volume"}, {L"System.setBrightness", 1, L"brightness"},
    {L"System.stepBrightness", 1, L"brightness"}, {L"Media.play", 0, L"play"}, {L"Media.pause", 0, L"pause"},
    {L"Media.toggle", 0, L"toggle"},     {L"Media.next", 0, L"next"},          {L"Media.previous", 0, L"previous"},
    {L"Media.seek", 1, L"seek"},         {L"Media.setProgress", 1, L"progress"}, {L"Media.stepProgress", 1, L"progress"},
    {L"Wallpaper.setVolume", 1, L""},    {L"Wallpaper.stepVolume", 1, L""},    {L"Wallpaper.toggleMute", 0, L""},
};

const Method *FindMethod(std::wstring_view callee) {
    for (const Method &m : kMethods)
        if (callee == m.name) return &m;
    return nullptr;
}

// A whole number of percent from a level 0..1 (`step`: a step -1..1, not 0, written with its sign).
bool Percent(const expr::Value &v, bool step, std::wstring *out) {
    if (v.type() != expr::Value::Type::Number || !std::isfinite(v.number())) return false;
    const double x = v.number();
    if (step ? (x < -1.0 || x > 1.0) : (x < 0.0 || x > 1.0)) return false;
    const long n = std::lround(x * 100.0);
    if (step && n == 0) return false;
    *out = step ? (n > 0 ? L"+" : L"-") + std::to_wstring(std::labs(n)) : std::to_wstring(n);
    return true;
}

}  // namespace

bool IsMethod(std::wstring_view callee) { return FindMethod(callee) != nullptr; }

bool Permissions::Needs(std::wstring_view callee) {
    const Method *m = FindMethod(callee);
    return m && m->need[0] != 0;
}

std::vector<std::wstring> MethodNames() {
    std::vector<std::wstring> out;
    for (const Method &m : kMethods) out.push_back(m.name);
    return out;
}

int MethodArgs(std::wstring_view callee) {
    const Method *m = FindMethod(callee);
    return m ? m->args : -1;
}

bool MethodAction(const std::wstring &callee, const std::vector<expr::Value> &args, int pages, std::wstring *action) {
    const Method *m = FindMethod(callee);
    if (!m || (int)args.size() != m->args) return false;
    const std::wstring name = callee;
    std::wstring n;
    auto set = [&](const wchar_t *what, bool step) {
        if (!Percent(args[0], step, &n)) return false;
        *action = std::wstring(what) + (step ? L".step:" : L".set:") + n;
        return true;
    };
    if (name == L"Screen.wake") return *action = L"wake", true;
    if (name == L"Component.nextPage") return *action = L"component.page.next", true;
    if (name == L"Component.previousPage") return *action = L"component.page.previous", true;
    if (name == L"Component.setPage") {
        const expr::Value &v = args[0];
        if (v.type() != expr::Value::Type::Number || v.number() != std::floor(v.number()) || v.number() < 1 || v.number() > std::max(1, pages))
            return false;
        return *action = L"component.page.set:" + std::to_wstring((long)v.number()), true;
    }
    if (name == L"System.setVolume") return set(L"system.volume", false);
    if (name == L"System.stepVolume") return set(L"system.volume", true);
    if (name == L"System.toggleMute") return *action = L"system.mute.toggle", true;
    if (name == L"System.setBrightness") return set(L"system.brightness", false);
    if (name == L"System.stepBrightness") return set(L"system.brightness", true);
    if (name == L"Media.seek") {
        const expr::Value &v = args[0];
        if (v.type() != expr::Value::Type::Number || !std::isfinite(v.number())) return false;
        const long s = std::lround(v.number());
        if (s == 0 || s < -3600 || s > 3600) return false;
        return *action = L"media.seek:" + std::wstring(s > 0 ? L"+" : L"-") + std::to_wstring(std::labs(s)), true;
    }
    if (name == L"Media.setProgress") return set(L"media.progress", false);
    if (name == L"Media.stepProgress") return set(L"media.progress", true);
    if (name.compare(0, 6, L"Media.") == 0) return *action = L"media." + name.substr(6), true;
    if (name == L"Wallpaper.setVolume") return set(L"wallpaper.volume", false);
    if (name == L"Wallpaper.stepVolume") return set(L"wallpaper.volume", true);
    if (name == L"Wallpaper.toggleMute") return *action = L"wallpaper.mute.toggle", true;
    if (name.compare(0, 10, L"Wallpaper.") == 0) return *action = L"wallpaper." + name.substr(10), true;
    return false;
}

bool MayCall(const Component &component, std::wstring_view callee, std::wstring *why) {
    const Method *m = FindMethod(callee);
    if (!m) return *why = std::wstring(callee) + L" is not a method AnimeLogon has", false;
    const std::wstring need = m->need;
    const Permissions &p = component.permissions;
    if (need.empty()) return true;
    if (need == L"volume" && !p.volume) return *why = std::wstring(callee) + L" is not declared: add volume to <system allow>", false;
    if (need == L"brightness" && !p.brightness)
        return *why = std::wstring(callee) + L" is not declared: add brightness to <system allow>", false;
    if (need != L"volume" && need != L"brightness" && !p.Media(need))
        return *why = std::wstring(callee) + L" is not declared: add " + need + L" to <media allow>", false;
    return true;
}

bool MayAct(const Component &component, const std::wstring &action) {
    if (!IsAction(action, component.pages)) return false;
    // The method the action stands for, as its family names it.
    const std::wstring family = ActionFamily(action);
    static const struct {
        const wchar_t *family, *method;
    } kFamilies[] = {{L"system.volume.set", L"System.setVolume"},   {L"system.volume.step", L"System.stepVolume"},
                     {L"system.mute.toggle", L"System.toggleMute"},  {L"system.brightness.set", L"System.setBrightness"},
                     {L"system.brightness.step", L"System.stepBrightness"}, {L"media.play", L"Media.play"},
                     {L"media.pause", L"Media.pause"},               {L"media.toggle", L"Media.toggle"},
                     {L"media.next", L"Media.next"},                 {L"media.previous", L"Media.previous"},
                     {L"media.seek", L"Media.seek"},                 {L"media.progress.set", L"Media.setProgress"},
                     {L"media.progress.step", L"Media.stepProgress"}};
    for (const auto &f : kFamilies)
        if (family == f.family) {
            std::wstring why;
            return MayCall(component, f.method, &why);
        }
    return true;  // the screen's own, the pages, the wallpaper and the themes need nothing declared
}

std::wstring ActionFamily(const std::wstring &action) { return action.substr(0, action.find(L':')); }

const std::vector<std::wstring> &DataParts() {
    static const std::vector<std::wstring> parts = {L"Battery", L"Power", L"Media", L"System", L"Network", L"Keyboard", L"Wallpaper", L"User"};
    return parts;
}

std::vector<std::wstring> ScriptData(const Component &component) {
    if (!component.frontend) return {};
    std::vector<std::wstring> out;
    const Permissions &p = component.permissions;
    for (const std::wstring &part : DataParts()) {
        if (part == L"Media" && !p.Media(L"read") && !p.Media(L"cover")) continue;
        if (part == L"User" && !p.picture) continue;
        out.push_back(part);
    }
    return out;
}

bool ScriptBind(const std::wstring &action, const expr::Value &current, std::wstring *name, double *value) {
    // name.set:N or name.step:+N / -N, the name a Lua name alone (the values AnimeLogon sets all have
    // a dot in them: system.volume.set:N).
    const size_t dot = action.find(L'.');
    if (dot == std::wstring::npos || !expr::IsName(action.substr(0, dot))) return false;
    const std::wstring rest = action.substr(dot + 1);
    const bool set = rest.compare(0, 4, L"set:") == 0, step = rest.compare(0, 5, L"step:") == 0;
    if (!set && !step) return false;
    std::wstring n = rest.substr(set ? 4 : 5);
    int sign = 1;
    if (step) {
        if (n.empty() || (n[0] != L'+' && n[0] != L'-')) return false;
        sign = n[0] == L'-' ? -1 : 1;
        n.erase(0, 1);
    }
    if (n.empty() || n.size() > 3 || (n.size() > 1 && n[0] == L'0')) return false;
    int amount = 0;
    for (wchar_t c : n) {
        if (c < L'0' || c > L'9') return false;
        amount = amount * 10 + (c - L'0');
    }
    if (amount > 100 || (step && amount == 0)) return false;
    const double was = current.type() == expr::Value::Type::Number ? current.number() : 0.0;
    const double to = set ? amount / 100.0 : was + sign * amount / 100.0;
    if (name) *name = action.substr(0, dot);
    if (value) *value = std::clamp(to, 0.0, 1.0);
    return true;
}

unsigned KeyCode(std::wstring_view name) {
    // Windows virtual-key codes, written out: this file does not include windows.h.
    if (name.size() == 1) {
        if (name[0] >= L'a' && name[0] <= L'z') return 0x41 + (name[0] - L'a');
        if (name[0] >= L'0' && name[0] <= L'9') return 0x30 + (name[0] - L'0');
        return 0;
    }
    static const struct {
        const wchar_t *name;
        unsigned code;
    } kNamed[] = {{L"space", 0x20},  {L"enter", 0x0D},    {L"tab", 0x09},      {L"backspace", 0x08}, {L"delete", 0x2E},
                  {L"insert", 0x2D}, {L"home", 0x24},     {L"end", 0x23},      {L"pageup", 0x21},    {L"pagedown", 0x22},
                  {L"left", 0x25},   {L"up", 0x26},       {L"right", 0x27},    {L"down", 0x28}};
    for (const auto &k : kNamed)
        if (name == k.name) return k.code;
    // f1 to f24, without a leading zero; F11 always wakes the screen.
    if ((name.size() == 2 || name.size() == 3) && name[0] == L'f' && name[1] != L'0') {
        unsigned n = 0;
        for (size_t i = 1; i < name.size(); ++i) {
            if (name[i] < L'0' || name[i] > L'9') return 0;
            n = n * 10 + (name[i] - L'0');
        }
        if (n >= 1 && n <= 24 && n != 11) return 0x70 + (n - 1);
    }
    return 0;
}

int PageAfter(const std::wstring &action, int page, int pages) {
    pages = std::max(1, pages);
    page = std::clamp(page, 1, pages);
    if (action == L"component.page.next") return page % pages + 1;
    if (action == L"component.page.previous") return (page + pages - 2) % pages + 1;
    const std::wstring set = L"component.page.set:";
    if (action.compare(0, set.size(), set) == 0)
        if (const int n = PageNumber(action.substr(set.size()), pages)) return n;
    return page;
}

std::vector<const Node *> PanelNodes(const std::vector<Node> &markup) {
    // Panels are at the top of the markup, in blocks or not: a <panel>, or a top-level <div> of
    // markup written with HTML elements. Nothing inside a panel is one.
    std::vector<const Node *> out;
    std::function<void(const std::vector<Node> &)> walk = [&](const std::vector<Node> &nodes) {
        for (const Node &n : nodes) {
            if (n.kind == Node::Kind::Element) {
                if (n.name == L"panel" || n.name == L"div") out.push_back(&n);
                continue;
            }
            walk(n.children);
            for (const auto &b : n.branches) walk(b);
            walk(n.otherwise);
        }
    };
    walk(markup);
    return out;
}

bool IsPlacement(const Component &component, const std::wstring &key, size_t *panel, std::wstring *attribute) {
    // p, a number from 1 without leading zeros, a dot, the attribute.
    if (key.size() < 4 || key[0] != L'p' || key[1] < L'1' || key[1] > L'9') return false;
    size_t i = 1, n = 0;
    while (i < key.size() && key[i] >= L'0' && key[i] <= L'9' && n <= component.panels.size()) n = n * 10 + (key[i++] - L'0');
    if (i >= key.size() || key[i] != L'.' || n == 0 || n > component.panels.size()) return false;
    const std::wstring name = key.substr(i + 1);
    const Resize resize = component.panels[n - 1].resize;
    const bool known = name == L"anchor" || name == L"offset-x" || name == L"offset-y" || name == L"margin" || name == L"rotate" ||
                       name == L"rotate-x" || name == L"rotate-y" || name == L"perspective" || name == L"plane" ||
                       name == L"reflection-plane" || name == L"delay" || name == L"pin" || (name == L"size" && resize != Resize::None) ||
                       ((name == L"width" || name == L"height") && resize == Resize::Free);
    if (!known) return false;
    if (panel) *panel = n - 1;
    if (attribute) *attribute = name;
    return true;
}

const std::vector<std::wstring> &DataRoots() {
    static const std::vector<std::wstring> roots = {L"Time",     L"Battery",  L"Power",     L"Media",         L"Session",
                                                    L"System",   L"Network",  L"Keyboard",  L"Wallpaper",
                                                    L"Settings", L"Feed",     L"Store",     L"Service",       L"Component",
                                                    L"User",     L"Notifications", L"Calendar", L"Focus",    L"Fetch",
                                                    L"Secret",   L"Locale"};
    return roots;
}

bool IsDataPicture(const std::wstring &value, std::wstring *name) {
    const size_t hash = value.find(L'#');
    if (hash == std::wstring::npos) return false;
    const std::wstring before = value.substr(0, hash);
    // A picture the person chose: its library id, 64 hex digits; or the sample shown in its place.
    const bool file = before == L"file";
    if (file && value == kSamplePicture) {
        if (name) *name = before;
        return true;
    }
    if (value.size() != hash + (file ? 65 : 17)) return false;
    if (!file && before != L"media.cover" && before != L"user.picture" && before != L"picture") return false;
    for (size_t i = hash + 1; i < value.size(); ++i)
        if (!((value[i] >= L'0' && value[i] <= L'9') || (value[i] >= L'a' && value[i] <= L'f'))) return false;
    if (name) *name = before;
    return true;
}

std::wstring PictureValue(const std::wstring &id) { return L"file#" + id; }

std::vector<std::wstring> PicturesOf(const Component &component, const expr::Value &settings) {
    std::vector<std::wstring> ids;
    const expr::Table *top = settings.table();
    if (!top) return ids;
    for (const Setting &s : component.settings) {
        if (s.kind != SettingKind::Picture) continue;
        const expr::Table *in = top;
        if (!s.group.empty()) {
            const expr::Value g = top->Field(s.group);
            in = g.table();
        }
        const expr::Value v = in ? in->Field(s.name) : expr::Value();
        if (v.type() != expr::Value::Type::String || v.string().size() != 69 || v.string().compare(0, 5, L"file#") != 0) continue;
        const std::wstring id = v.string().substr(5);
        if (files::IsFileId(id) && std::find(ids.begin(), ids.end(), id) == ids.end()) ids.push_back(id);
    }
    return ids;
}

std::wstring DataPictureValue(const std::wstring &name, uint64_t id) {
    wchar_t hex[17];
    swprintf_s(hex, L"%016llx", (unsigned long long)id);
    return name + L"#" + hex;
}

// --- what a component fetches (<fetch>) -----------------------------------------------------

namespace {

// What a setting or Feed part of a source puts in, as words; false when there is no such value.
// `settings` is a table as the markup reads it (SettingsTable): a source names only settings at its
// top level (CheckSources), each there under its id.
bool PartText(const SourcePart &p, const expr::Value &settings, const expr::Value &store, std::wstring *out) {
    const expr::Value &from = p.kind == SourcePart::Kind::Setting ? settings : store;
    expr::Value v = from.table() ? from.table()->Field(p.text) : expr::Value();
    if (!p.field.empty()) v = v.table() ? v.table()->Field(p.field) : expr::Value();
    switch (v.type()) {
        case expr::Value::Type::Number: *out = expr::ToText(v); return true;
        case expr::Value::Type::Boolean: *out = v.boolean() ? L"true" : L"false"; return true;
        case expr::Value::Type::String: *out = v.string(); return !out->empty();
        default: return false;
    }
}

// Percent-encoded as UTF-8, all but the unreserved characters of RFC 3986.
std::wstring Encoded(const std::wstring &s) {
    std::wstring out;
    for (unsigned char c : ToUtf8(s)) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '.' || c == '_' || c == '~') {
            out += (wchar_t)c;
        } else {
            wchar_t hex[4];
            swprintf_s(hex, L"%%%02X", c);
            out += hex;
        }
    }
    return out;
}

std::wstring PartName(const SourcePart &p) {
    const wchar_t *root = p.kind == SourcePart::Kind::Setting ? L"Settings." : p.kind == SourcePart::Kind::Feed ? L"Feed." : L"Secret.";
    return root + p.text + (p.field.empty() ? L"" : L"." + p.field);
}

bool IsHostPart(const Source &s, size_t i) { return i == 0 && !s.address.empty() && s.address[0].origin; }

}  // namespace

bool UsesSettings(const Source &source) {
    auto uses = [](const std::vector<SourcePart> &parts) {
        return std::any_of(parts.begin(), parts.end(), [](const SourcePart &p) { return p.kind == SourcePart::Kind::Setting; });
    };
    if (uses(source.address)) return true;
    return std::any_of(source.headers.begin(), source.headers.end(), [&](const auto &h) { return uses(h.second); });
}

std::wstring SourceKey(const Source &source, const expr::Value &settings) {
    if (!UsesSettings(source)) return {};
    std::wstring joined;
    auto add = [&](const std::vector<SourcePart> &parts) {
        for (const SourcePart &p : parts) {
            if (p.kind != SourcePart::Kind::Setting) continue;
            std::wstring text;
            PartText(p, settings, {}, &text);
            joined += text;
            joined += L'\x1f';
        }
    };
    add(source.address);
    for (const auto &h : source.headers) add(h.second);
    const std::string bytes = ToUtf8(joined);
    return Sha256Of(bytes.data(), bytes.size()).substr(0, 16);
}

bool ExpandSource(const Source &source, const expr::Value &settings, const expr::Value &store,
                  const std::map<std::wstring, std::wstring> &secrets, std::wstring *url,
                  std::vector<std::pair<std::wstring, std::wstring>> *headers, std::wstring *why) {
    auto expand = [&](const std::vector<SourcePart> &parts, bool address, std::wstring *out) {
        out->clear();
        for (size_t i = 0; i < parts.size(); ++i) {
            const SourcePart &p = parts[i];
            if (p.kind == SourcePart::Kind::Text) {
                *out += p.text;
                continue;
            }
            std::wstring text;
            if (p.kind == SourcePart::Kind::Secret) {
                const auto s = secrets.find(p.text);
                if (s == secrets.end() || s->second.empty()) {
                    if (why) *why = PartName(p) + L" is not filled in";
                    return false;
                }
                text = s->second;
            } else if (!PartText(p, settings, store, &text)) {
                if (why) *why = PartName(p) + L" has no value";
                return false;
            }
            if (address && p.kind == SourcePart::Kind::Secret && parts.size() == 1) {
                // A secret that is the whole address, as written.
                *out += text;
            } else if (address && IsHostPart(source, i)) {
                while (!text.empty() && text.back() == L'/') text.pop_back();
                *out += text;
            } else if (address) {
                *out += Encoded(text);
            } else {
                for (wchar_t c : text)
                    if (c < 0x20 || c == 0x7F) {
                        if (why) *why = PartName(p) + L" holds a line break, which a header cannot";
                        return false;
                    }
                *out += text;
            }
        }
        return true;
    };
    if (!expand(source.address, true, url)) return false;
    headers->clear();
    for (const auto &[name, value] : source.headers) {
        std::wstring v;
        if (!expand(value, false, &v)) return false;
        headers->emplace_back(name, v);
    }
    return true;
}

std::vector<std::pair<std::wstring, std::wstring>> SourceKeys(const std::vector<Source> &sources, const expr::Value &settings) {
    std::vector<std::pair<std::wstring, std::wstring>> keys;
    for (const Source &s : sources)
        if (UsesSettings(s)) keys.emplace_back(s.id, SourceKey(s, settings));
    return keys;
}

expr::Value StoreView(const expr::Value &store, const std::vector<std::pair<std::wstring, std::wstring>> &keys) {
    if (keys.empty() || !store.table()) return store;
    auto t = std::make_shared<expr::Table>(*store.table());
    for (const auto &[id, key] : keys) {
        const auto it = t->fields.find(id);
        if (it == t->fields.end()) continue;
        const expr::Value mine = it->second.table() ? it->second.table()->Field(key) : expr::Value();
        if (mine.nil()) t->fields.erase(it);
        else it->second = mine;
    }
    return expr::Value::Of(std::move(t));
}

// --- settings -------------------------------------------------------------------------------

namespace {

bool ParseNumber(const std::wstring &text, double *out) {
    if (text.empty() || text.size() > 32) return false;
    wchar_t *end = nullptr;
    const double value = std::wcstod(text.c_str(), &end);
    if (end != text.c_str() + text.size() || !std::isfinite(value)) return false;
    *out = value;
    return true;
}

bool HasControl(const std::wstring &text) {
    for (wchar_t c : text)
        if (c < 0x20 || c == 0x7F) return true;
    return false;
}

bool ParsePlace(const std::wstring &text, double *lat, double *lon) {
    const size_t comma = text.find(L',');
    if (comma == std::wstring::npos) return false;
    return ParseNumber(std::wstring(Trim(text.substr(0, comma))), lat) && ParseNumber(std::wstring(Trim(text.substr(comma + 1))), lon) &&
           *lat >= -90 && *lat <= 90 && *lon >= -180 && *lon <= 180;
}

bool IsColor(const std::wstring &text) {
    if ((text.size() != 7 && text.size() != 9) || text[0] != L'#') return false;
    for (size_t i = 1; i < text.size(); ++i)
        if (!iswxdigit(text[i])) return false;
    return true;
}

// YYYY-MM-DD, a real day.
bool IsDateText(const std::wstring &text) {
    data::Date d;
    return text.size() == 10 && data::ParseDate(text, &d);
}

// HH:MM, 00:00 to 23:59.
bool IsTimeText(const std::wstring &text) {
    if (text.size() != 5 || text[2] != L':') return false;
    for (size_t i : {0, 1, 3, 4})
        if (text[i] < L'0' || text[i] > L'9') return false;
    return (text[0] - L'0') * 10 + (text[1] - L'0') < 24 && text[3] < L'6';
}

// A Lua name of ASCII letters, digits and _, not starting with a digit.
bool IsKeyName(std::wstring_view name) {
    if (name.empty() || name.size() > 64 || (name[0] >= L'0' && name[0] <= L'9')) return false;
    for (wchar_t c : name)
        if (!((c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z') || (c >= L'0' && c <= L'9') || c == L'_')) return false;
    return true;
}

// Feed.<id> or Feed.<id>.<field>.
bool IsFeedPath(const std::wstring &path) {
    if (path.compare(0, 5, L"Feed.") != 0) return false;
    const std::wstring_view rest = std::wstring_view(path).substr(5);
    const size_t dot = rest.find(L'.');
    if (dot == std::wstring_view::npos) return IsKeyName(rest);
    return IsKeyName(rest.substr(0, dot)) && IsKeyName(rest.substr(dot + 1));
}

// A short word, as a choice from the store keeps it in settings.ini.
bool IsStoreWord(const std::wstring &value) { return !value.empty() && value.size() <= kMaxOptionValue && !HasControl(value); }

}  // namespace

std::vector<Option> OptionsFrom(const Setting &setting, const expr::Value &store) {
    std::vector<Option> out;
    if (setting.from.empty() || !store.table()) return out;
    const std::wstring rest = setting.from.substr(5);
    const size_t dot = rest.find(L'.');
    const std::wstring key = rest.substr(0, dot), field = dot == std::wstring::npos ? L"" : rest.substr(dot + 1);
    const expr::Value list = store.table()->Field(key);
    if (!list.table()) return out;
    std::set<std::wstring> seen;
    for (const Option &o : setting.options) seen.insert(o.value);
    for (const expr::Value &item : list.table()->list) {
        const expr::Value v = field.empty() ? item : item.table() ? item.table()->Field(field) : expr::Value();
        if (v.type() != expr::Value::Type::String && v.type() != expr::Value::Type::Number) continue;
        const std::wstring word = expr::ToText(v);
        if (!IsStoreWord(word) || !seen.insert(word).second) continue;
        out.push_back({word, word});
        if (out.size() >= kMaxStoreOptions) break;
    }
    return out;
}

const Entry *FindEntry(const std::vector<Entry> &entries, std::wstring_view id) {
    for (const Entry &e : entries)
        if (e.id == id) return &e;
    return nullptr;
}

bool IsEntryValue(const Entry &entry, const expr::Value &value, const std::wstring &where, std::wstring *why) {
    const std::wstring here = where.empty() ? entry.id : where;
    auto refuse = [&](const std::wstring &words) {
        if (why) *why = here + L" " + words;
        return false;
    };
    switch (entry.kind) {
        case Entry::Kind::Number:
            if (value.type() != expr::Value::Type::Number || !std::isfinite(value.number())) return refuse(L"holds a number");
            if (value.number() < entry.min || value.number() > entry.max) return refuse(L"is out of its range");
            return true;
        case Entry::Kind::Text:
            if (value.type() != expr::Value::Type::String) return refuse(L"holds text");
            if (value.string().size() > entry.length) return refuse(Format(L"holds at most %zu characters", entry.length));
            return true;
        case Entry::Kind::Toggle:
            if (value.type() != expr::Value::Type::Boolean) return refuse(L"holds true or false");
            return true;
        case Entry::Kind::List: {
            const expr::Table *t = value.table();
            if (!t || !t->fields.empty()) return refuse(L"holds a list");
            if (t->list.size() > entry.items) return refuse(Format(L"holds at most %zu items", entry.items));
            for (size_t i = 0; i < t->list.size(); ++i) {
                const std::wstring item = here + Format(L"[%zu]", i + 1);
                if (entry.fields.size() == 1 && entry.fields[0].id.empty()) {
                    if (!IsEntryValue(entry.fields[0], t->list[i], item, why)) return false;
                    continue;
                }
                Entry record;
                record.kind = Entry::Kind::Record;
                record.fields = entry.fields;
                if (!IsEntryValue(record, t->list[i], item, why)) return false;
            }
            return true;
        }
        case Entry::Kind::Map: {
            const expr::Table *t = value.table();
            if (!t || !t->list.empty()) return refuse(L"holds a map of keys");
            if (t->fields.size() > entry.items) return refuse(Format(L"holds at most %zu keys", entry.items));
            for (const auto &[key, v] : t->fields) {
                if (key.empty() || key.size() > kMaxMapKey) return refuse(Format(L"takes keys of 1 to %zu characters", kMaxMapKey));
                const std::wstring item = here + L"[\"" + key + L"\"]";
                if (entry.fields.size() == 1 && entry.fields[0].id.empty()) {
                    if (!IsEntryValue(entry.fields[0], v, item, why)) return false;
                    continue;
                }
                Entry record;
                record.kind = Entry::Kind::Record;
                record.fields = entry.fields;
                if (!IsEntryValue(record, v, item, why)) return false;
            }
            return true;
        }
        case Entry::Kind::Record: {
            const expr::Table *t = value.table();
            if (!t || !t->list.empty()) return refuse(L"holds a record of fields");
            for (const auto &[name, v] : t->fields) {
                const Entry *field = FindEntry(entry.fields, name);
                if (!field) return refuse(L"has no field " + name);
                if (!IsEntryValue(*field, v, here + L"." + name, why)) return false;
            }
            return true;
        }
    }
    return refuse(L"is not a value");
}

const FeedModule *FindModule(const std::vector<FeedModule> &feed, std::wstring_view id) {
    for (const FeedModule &m : feed)
        if (!m.id.empty() && m.id == id) return &m;
    return nullptr;
}

expr::Value SampleStore(const std::vector<FeedModule> &feed) {
    auto block = std::make_shared<expr::Table>();
    for (const FeedModule &m : feed)
        if (!m.id.empty() && !m.sample.nil()) block->fields[m.id] = m.sample;
    return expr::Value::Of(std::move(block));
}

namespace {

bool Refuse(std::wstring *why, const std::wstring &what) {
    if (why) *why = what;
    return false;
}

// A number a list of items or a whole-number field holds, finite.
bool Finite(const expr::Value &v) { return v.type() == expr::Value::Type::Number && std::isfinite(v.number()); }

// A text with no control characters, or with line breaks and tabs too when `lines`.
bool PlainText(const std::wstring &text, bool lines) {
    for (wchar_t c : text)
        if ((c < 0x20 && !(lines && (c == L'\n' || c == L'\t'))) || c == 0x7F) return false;
    return true;
}

// The words of `s` apart by spaces.
std::vector<std::wstring> SplitWords(const std::wstring &s) {
    std::vector<std::wstring> out;
    size_t i = 0;
    while (i < s.size()) {
        while (i < s.size() && s[i] == L' ') ++i;
        size_t j = i;
        while (j < s.size() && s[j] != L' ') ++j;
        if (j > i) out.push_back(s.substr(i, j - i));
        i = j;
    }
    return out;
}

// `v` is empty: no value, an empty string, an empty list.
bool Empty(const expr::Value &v) {
    return v.nil() || (v.type() == expr::Value::Type::String && v.string().empty()) ||
           (v.table() && v.table()->list.empty() && v.table()->fields.empty());
}

bool ScalarValue(const FeedModule &m, const expr::Value &v, std::wstring *why) {
    const std::wstring &name = m.id;
    using T = expr::Value::Type;
    switch (m.kind) {
    case ModuleKind::Text:
        if (v.type() != T::String) return Refuse(why, name + L" is a text");
        if (v.string().size() > m.length) return Refuse(why, Format(L"%s has at most %zu characters", name.c_str(), m.length));
        if (!PlainText(v.string(), m.multiline)) return Refuse(why, name + (m.multiline ? L" holds no control characters but line breaks" : L" is one line, without control characters"));
        if (!m.pattern.empty() && !v.string().empty()) {
            pattern::Pattern p;
            if (!p.Compile(m.pattern, nullptr) || !p.Matches(v.string())) return Refuse(why, name + L" does not match the component's pattern");
        }
        break;
    case ModuleKind::Number: {
        if (!Finite(v)) return Refuse(why, name + L" is a number");
        const double n = v.number();
        if (n < m.min || n > m.max) return Refuse(why, name + L" is out of its range");
        if (m.step > 0) {
            const double steps = (n - (m.hasMin ? m.min : 0.0)) / m.step;
            if (std::fabs(steps - std::round(steps)) > 1e-9 * std::max(1.0, std::fabs(steps))) return Refuse(why, name + L" is not one of its steps");
        }
        break;
    }
    case ModuleKind::Toggle:
        if (v.type() != T::Boolean) return Refuse(why, name + L" is true or false");
        break;
    case ModuleKind::Choice:
        if (v.type() != T::String || std::none_of(m.options.begin(), m.options.end(), [&](const Option &o) { return o.value == v.string(); }))
            return Refuse(why, name + L" is one of its options");
        break;
    case ModuleKind::Date:
    case ModuleKind::Time: {
        const bool date = m.kind == ModuleKind::Date;
        if (v.type() != T::String || !(date ? IsDateText(v.string()) : IsTimeText(v.string())))
            return Refuse(why, name + (date ? L" is a date, YYYY-MM-DD" : L" is a time, HH:MM"));
        if ((!m.from.empty() && v.string() < m.from) || (!m.to.empty() && v.string() > m.to)) return Refuse(why, name + L" is out of its range");
        break;
    }
    case ModuleKind::Place: {
        const expr::Table *t = v.table();
        if (!t || !t->list.empty()) return Refuse(why, name + L" is a place: {lat, lon, name, tz, names}");
        for (const auto &[field, value] : t->fields)
            if (field != L"lat" && field != L"lon" && field != L"name" && field != L"tz" && field != L"names")
                return Refuse(why, name + L" is a place: {lat, lon, name, tz, names}");
        if (std::wstring inner; !IsPlaceDetail(t->Field(L"tz"), t->Field(L"names"), &inner)) return Refuse(why, name + L": " + inner);
        const expr::Value lat = t->Field(L"lat"), lon = t->Field(L"lon"), named = t->Field(L"name");
        if (!Finite(lat) || !Finite(lon) || lat.number() < -90 || lat.number() > 90 || lon.number() < -180 || lon.number() > 180)
            return Refuse(why, name + L" is a place, its lat from -90 to 90 and lon from -180 to 180");
        if (!named.nil() && (named.type() != T::String || named.string().size() > kMaxPlaceName || !PlainText(named.string(), false)))
            return Refuse(why, Format(L"the name of the place %s is a line of at most %zu characters", name.c_str(), kMaxPlaceName));
        break;
    }
    case ModuleKind::Status:
        if (v.type() != T::String || v.string().size() > kMaxStatus || !PlainText(v.string(), true))
            return Refuse(why, Format(L"%s is a text of at most %zu characters", name.c_str(), kMaxStatus));
        break;
    case ModuleKind::Secret:
        if (v.type() != T::String || v.string().empty()) return Refuse(why, name + L" is a text");
        if (v.string().size() > m.length) return Refuse(why, Format(L"%s has at most %zu characters", name.c_str(), m.length));
        if (!PlainText(v.string(), false)) return Refuse(why, name + L" is one line, without control characters");
        if (!m.pattern.empty()) {
            pattern::Pattern p;
            if (!p.Compile(m.pattern, nullptr) || !p.Matches(v.string())) return Refuse(why, name + L" does not match the component's pattern");
        }
        break;
    case ModuleKind::Host: {
        netallow::Pattern web;
        std::wstring inner;
        if (v.type() != T::String || !netallow::ParseOrigin(v.string(), &web, nullptr, &inner))
            return Refuse(why, name + L" is an address such as http://192.168.1.10:8123: " + inner);
        if ((web.scheme == netallow::Scheme::Http && !m.http) || (web.scheme == netallow::Scheme::Https && !m.https))
            return Refuse(why, name + (m.https ? L" starts with https://" : L" starts with http://"));
        break;
    }
    default: return Refuse(why, name + L" holds no value");
    }
    if (m.required && Empty(v)) return Refuse(why, name + L" cannot be empty");
    return true;
}

}  // namespace

bool IsModuleValue(const FeedModule &module, const expr::Value &value, std::wstring *why) {
    if (module.kind == ModuleKind::Note) return Refuse(why, L"a note holds no value");
    if (module.kind != ModuleKind::List) return ScalarValue(module, value, why);
    const expr::Table *t = value.table();
    if (!t || !t->fields.empty()) return Refuse(why, module.id + L" is a list");
    if (t->list.size() > module.items) return Refuse(why, Format(L"%s has at most %zu items", module.id.c_str(), module.items));
    if (module.required && t->list.empty()) return Refuse(why, module.id + L" cannot be empty");
    for (size_t i = 0; i < t->list.size(); ++i) {
        const expr::Table *item = t->list[i].table();
        if (!item || !item->list.empty()) return Refuse(why, Format(L"item %zu of %s is a table of its fields", i + 1, module.id.c_str()));
        for (const FeedModule &f : module.fields) {
            const expr::Value v = item->Field(f.id);
            if (v.nil()) {
                if (f.required) return Refuse(why, Format(L"item %zu of %s needs %s", i + 1, module.id.c_str(), f.id.c_str()));
                continue;
            }
            std::wstring inner;
            if (!ScalarValue(f, v, &inner)) return Refuse(why, Format(L"item %zu of %s: %s", i + 1, module.id.c_str(), inner.c_str()));
        }
    }
    return true;
}

expr::Value FittingValue(const FeedModule &module, const expr::Value &value) {
    if (IsModuleValue(module, value, nullptr)) return value;
    const expr::Table *t = value.table();
    if (module.kind != ModuleKind::List || !t || !t->fields.empty()) return expr::Value();
    auto kept = std::make_shared<expr::Table>();
    for (const expr::Value &item : t->list) {
        auto one = std::make_shared<expr::Table>();
        one->list.push_back(item);
        if (kept->list.size() < module.items && IsModuleValue(module, expr::Value::Of(one), nullptr)) kept->list.push_back(item);
    }
    return kept->list.empty() ? expr::Value() : expr::Value::Of(kept);
}

// A Store key's or a variable's id: a lowercase letter, then letters, digits and _, 32 at most.
bool IsEntryId(const std::wstring &id) {
    if (id.empty() || id.size() > 32 || id[0] < L'a' || id[0] > L'z') return false;
    for (wchar_t c : id)
        if (!((c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z') || (c >= L'0' && c <= L'9') || c == L'_')) return false;
    return true;
}

bool IsSettingId(const std::wstring &id) {
    if (id.empty() || id.size() > 32 || !(id[0] >= L'a' && id[0] <= L'z')) return false;
    for (wchar_t c : id)
        if (!((c >= L'a' && c <= L'z') || (c >= L'0' && c <= L'9') || c == L'_')) return false;
    return true;
}

// p and a number name a panel (p1.size), so no group is called that.
// What to write for an id of words run together or apart otherwise (dateSize, date-size), as a setting's
// is written: ": date_size rather than dateSize". Empty when there is no such id, or none is written.
static std::wstring LowercaseId(const std::wstring &id) {
    std::wstring out;
    for (wchar_t c : id) {
        const bool upper = c >= L'A' && c <= L'Z';
        if (upper && !out.empty() && out.back() >= L'a' && out.back() <= L'z') out += L'_';
        out += upper ? (wchar_t)(c - L'A' + L'a') : c == L'-' || c == L' ' || c == L'.' ? L'_' : c;
    }
    return out != id && IsSettingId(out) ? L": " + out + L" rather than " + id : L"";
}

bool IsPanelName(const std::wstring &id) {
    return id.size() > 1 && id[0] == L'p' && std::all_of(id.begin() + 1, id.end(), [](wchar_t c) { return c >= L'0' && c <= L'9'; });
}

bool IsSettingKey(const std::wstring &key) {
    const size_t dot = key.find(L'.');
    if (dot == std::wstring::npos) return IsSettingId(key);
    const std::wstring group = key.substr(0, dot);
    return IsSettingId(group) && !IsPanelName(group) && IsSettingId(key.substr(dot + 1));
}

bool IsDeviceName(std::wstring_view name) {
    // Windows reads the name before the first dot, trailing spaces left out.
    std::wstring_view base = name.substr(0, name.find(L'.'));
    while (!base.empty() && base.back() == L' ') base.remove_suffix(1);
    auto lower = [](wchar_t c) { return c >= L'A' && c <= L'Z' ? (wchar_t)(c - L'A' + L'a') : c; };
    auto is = [&](std::wstring_view word) {
        if (base.size() < word.size()) return false;
        for (size_t i = 0; i < word.size(); ++i)
            if (lower(base[i]) != word[i]) return false;
        return true;
    };
    if (base.size() == 3) return is(L"con") || is(L"prn") || is(L"aux") || is(L"nul");
    return base.size() == 4 && (is(L"com") || is(L"lpt")) && base[3] >= L'1' && base[3] <= L'9';
}

std::wstring DeviceNameIn(std::wstring_view path) {
    for (size_t start = 0;;) {
        const size_t slash = path.find(L'/', start);
        const std::wstring_view part = path.substr(start, slash == std::wstring_view::npos ? std::wstring_view::npos : slash - start);
        if (IsDeviceName(part)) return std::wstring(part);
        if (slash == std::wstring_view::npos) return {};
        start = slash + 1;
    }
}

std::wstring DeviceNameReason(std::wstring_view path) {
    const std::wstring part = DeviceNameIn(path);
    if (part.empty()) return {};
    return part.substr(0, part.find(L'.')) + L" is a name Windows keeps for a device, which no file may have";
}

namespace {

// An asset's name, without its kind: the extension, lowercased, when `path` is one; empty when not.
std::wstring AssetExtension(const std::wstring &path) {
    if (path.size() > 200 || path.compare(0, 7, L"assets/") != 0) return {};
    size_t start = 7;
    while (true) {
        const size_t slash = path.find(L'/', start);
        const std::wstring name = path.substr(start, slash == std::wstring::npos ? std::wstring::npos : slash - start);
        if (name.empty() || name.size() > 64 || name[0] == L'.' || IsDeviceName(name)) return {};
        for (wchar_t c : name)
            if (!((c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z') || (c >= L'0' && c <= L'9') || c == L'.' ||
                  c == L'_' || c == L'-'))
                return {};
        if (slash == std::wstring::npos) break;
        start = slash + 1;
    }
    const size_t dot = path.rfind(L'.');
    if (dot == std::wstring::npos || dot < path.rfind(L'/')) return {};
    std::wstring ext = path.substr(dot + 1);
    for (wchar_t &c : ext) c = (wchar_t)towlower(c);
    return ext;
}

}  // namespace

bool IsImagePath(const std::wstring &path) {
    const std::wstring ext = AssetExtension(path);
    for (const wchar_t *e : {L"png", L"jpg", L"jpeg", L"webp", L"bmp", L"gif", L"svg", L"json"})
        if (ext == e) return true;
    return false;
}

bool IsLottiePath(const std::wstring &path) { return AssetExtension(path) == L"json"; }

bool IsSoundPath(const std::wstring &path) {
    const std::wstring ext = AssetExtension(path);
    for (const wchar_t *e : {L"wav", L"mp3", L"m4a", L"aac", L"flac", L"wma"})
        if (ext == e) return true;
    return false;
}

bool IsAssetPath(const std::wstring &path) { return IsImagePath(path) || IsSoundPath(path); }

std::wstring SoundFile(const std::wstring &componentDir, const std::wstring &asset) {
    if (!IsSoundPath(asset)) return {};
    std::wstring rest = asset.substr(7);
    std::replace(rest.begin(), rest.end(), L'/', L'\\');
    return componentDir + L"\\sounds\\" + rest + L".wav";
}

bool IsSoundFile(const std::wstring &name) {
    return name.size() > 11 && name.compare(0, 7, L"sounds/") == 0 && name.compare(name.size() - 4, 4, L".wav") == 0 &&
           IsSoundPath(L"assets/" + name.substr(7, name.size() - 11));
}

std::wstring ImageFile(const std::wstring &componentDir, const std::wstring &asset) {
    if (!IsImagePath(asset)) return {};
    std::wstring rest = asset.substr(7);
    std::replace(rest.begin(), rest.end(), L'/', L'\\');
    return componentDir + L"\\images\\" + rest + L".bmp";
}

std::wstring FrameFile(const std::wstring &componentDir, const std::wstring &asset, size_t index) {
    std::wstring file = ImageFile(componentDir, asset);
    if (file.empty() || !index) return file;
    if (index >= kMaxFrames) return {};
    return file.substr(0, file.size() - 4) + L"." + std::to_wstring(index) + L".bmp";
}

std::wstring DelaysFile(const std::wstring &componentDir, const std::wstring &asset) {
    const std::wstring file = ImageFile(componentDir, asset);
    return file.empty() ? file : file.substr(0, file.size() - 4) + L".frames";
}

bool ParseDelays(std::string_view text, std::vector<int> *out) {
    std::vector<int> delays;
    if (text.empty() || text.size() > kMaxDelaysBytes || text.back() != '\n') return false;
    size_t i = 0;
    while (i < text.size()) {
        const size_t end = text.find('\n', i);
        const std::string_view line = text.substr(i, end - i);
        if (line.empty() || line.size() > 5 || line[0] == '0') return false;
        int v = 0;
        for (char c : line) {
            if (c < '0' || c > '9') return false;
            v = v * 10 + (c - '0');
        }
        if (v < 10 || v > 60000) return false;
        delays.push_back(v);
        if (delays.size() > kMaxFrames) return false;
        i = end + 1;
    }
    if (delays.size() < 2) return false;
    *out = std::move(delays);
    return true;
}

std::string WriteDelays(const std::vector<int> &delays) {
    std::string out;
    for (int d : delays) out += std::to_string(std::clamp(d, 10, 60000)) + "\n";
    return out;
}

std::wstring SegmentsFile(const std::wstring &componentDir, const std::wstring &asset) {
    const std::wstring file = ImageFile(componentDir, asset);
    return file.empty() ? file : file.substr(0, file.size() - 4) + L".segments";
}

bool IsSegmentName(const std::wstring &name) {
    if (name.empty() || name.size() > kMaxSegmentName || name.front() == L' ' || name.back() == L' ') return false;
    for (wchar_t c : name)
        if (c < 0x20 || c == 0x7F || (c >= 0x80 && c < 0xA0) || c == 0x2028 || c == 0x2029) return false;
    return true;
}

bool ParseSegments(std::string_view text, size_t frames, std::vector<Segment> *out) {
    std::vector<Segment> segments;
    if (text.empty() || text.size() > kMaxSegmentsBytes || text.back() != '\n') return false;
    // A count in digits, without a leading zero unless it is 0, below kMaxFrames; `at` moves past it.
    auto number = [&](std::string_view line, size_t *at, size_t *value) {
        size_t i = *at, v = 0;
        while (i < line.size() && line[i] >= '0' && line[i] <= '9' && i - *at < 4) v = v * 10 + (size_t)(line[i++] - '0');
        if (i == *at || (line[*at] == '0' && i - *at > 1) || v >= kMaxFrames) return false;
        *at = i;
        *value = v;
        return true;
    };
    std::set<std::wstring> names;
    size_t i = 0;
    while (i < text.size()) {
        const size_t end = text.find('\n', i);
        const std::string_view line = text.substr(i, end - i);
        Segment s;
        size_t at = 0;
        if (!number(line, &at, &s.first) || at >= line.size() || line[at++] != ' ' || !number(line, &at, &s.last) ||
            at >= line.size() || line[at++] != ' ')
            return false;
        const std::string_view name = line.substr(at);
        s.name = FromUtf8(name);
        if (ToUtf8(s.name) != name || !IsSegmentName(s.name) || s.first > s.last || (frames && s.last >= frames) ||
            !names.insert(s.name).second)
            return false;
        segments.push_back(std::move(s));
        if (segments.size() > kMaxSegments) return false;
        i = end + 1;
    }
    *out = std::move(segments);
    return true;
}

std::string WriteSegments(const std::vector<Segment> &segments) {
    std::string out;
    for (const Segment &s : segments) out += std::to_string(s.first) + " " + std::to_string(s.last) + " " + ToUtf8(s.name) + "\n";
    return out;
}

float ImageShare(const Component &component, const std::wstring &asset) {
    // The attribute's number as written; `missing` when it is not written (or not a number), and
    // `computed` when an expression gives it.
    auto number = [](const Node &n, const wchar_t *name, double missing, double computed) {
        const Attribute *a = n.Find(name);
        if (!a) return missing;
        if (a->kind != Attribute::Kind::Literal) return computed;
        wchar_t *end = nullptr;
        const double v = std::wcstod(a->literal.c_str(), &end);
        return a->literal.empty() || *end || !std::isfinite(v) || v < 0.0 ? missing : v;
    };
    double share = 0.0;
    std::function<void(const std::vector<Node> &, double)> walk = [&](const std::vector<Node> &nodes, double panel) {
        for (const Node &n : nodes) {
            double inner = panel;
            // A top-level <div> is a panel; an <img> in it is sized by CSS, taken here as up to four
            // of the panel's em.
            if (n.kind == Node::Kind::Element && n.name == L"div" && panel == 0.0) inner = number(n, L"size", 10.0, 10.0);
            if (n.kind == Node::Kind::Element && n.name == L"img") {
                const Attribute *src = n.Find(L"src");
                if (src && (src->kind != Attribute::Kind::Literal || src->literal == asset)) share = std::max(share, 4.0 * panel);
            }
            walk(n.children, inner);
            for (const auto &b : n.branches) walk(b, inner);
            walk(n.otherwise, inner);
        }
    };
    walk(component.markup, 0.0);
    return (float)share;
}

ImagePart ImagePartOf(const std::wstring &name) {
    // images/<a path after assets/>.bmp, .<n>.bmp, .frames or .segments
    if (name.compare(0, 7, L"images/") != 0) return ImagePart::None;
    const std::wstring rest = name.substr(7);
    auto ends = [&](const wchar_t *suffix) {
        const size_t n = wcslen(suffix);
        return rest.size() > n && rest.compare(rest.size() - n, n, suffix) == 0;
    };
    if (ends(L".frames")) return IsImagePath(L"assets/" + rest.substr(0, rest.size() - 7)) ? ImagePart::Delays : ImagePart::None;
    if (ends(L".segments"))
        return IsImagePath(L"assets/" + rest.substr(0, rest.size() - 9)) ? ImagePart::Segments : ImagePart::None;
    if (!ends(L".bmp")) return ImagePart::None;
    const std::wstring stem = rest.substr(0, rest.size() - 4);
    if (IsImagePath(L"assets/" + stem)) return ImagePart::Image;
    // <path>.<n>, n from 1 to kMaxFrames - 1 without a leading zero
    const size_t dot = stem.find_last_of(L'.');
    if (dot == std::wstring::npos || dot + 1 >= stem.size() || stem.size() - dot - 1 > 3 || stem[dot + 1] == L'0') return ImagePart::None;
    size_t n = 0;
    for (size_t k = dot + 1; k < stem.size(); ++k) {
        if (stem[k] < L'0' || stem[k] > L'9') return ImagePart::None;
        n = n * 10 + (stem[k] - L'0');
    }
    return n < kMaxFrames && IsImagePath(L"assets/" + stem.substr(0, dot)) ? ImagePart::Frame : ImagePart::None;
}

bool IsValue(const Setting &setting, const std::wstring &value) {
    switch (setting.kind) {
        case SettingKind::Number: {
            double n;
            return ParseNumber(value, &n) && n >= setting.min && n <= setting.max;
        }
        // settings.ini keeps a switch as on or off, as the settings app writes every switch.
        case SettingKind::Toggle: return value == L"true" || value == L"false" || value == L"on" || value == L"off";
        case SettingKind::Choice:
            if (!setting.from.empty() && (value.empty() || IsStoreWord(value))) return true;
            return std::any_of(setting.options.begin(), setting.options.end(), [&](const Option &o) { return o.value == value; });
        case SettingKind::Color: return IsColor(value);
        case SettingKind::Text: return value.size() <= setting.length && !HasControl(value);
        case SettingKind::Font: return value.size() <= 64 && !HasControl(value);
        case SettingKind::Place: {
            double lat, lon;
            return ParsePlace(value, &lat, &lon);
        }
        // A day as the date picker writes it (YYYY-MM-DD), and a gradient's stops as a spectrum's
        // colors take them ("#8FD3FF 0%, #F3A6FF 100%").
        case SettingKind::Date: {
            data::Date d;
            return data::ParseDate(value, &d);
        }
        case SettingKind::Colors: {
            std::vector<skin::Stop> stops;
            return value.size() <= 512 && skin::ParseStops(value, &stops);
        }
        // The id of a picture the library keeps (files.h), or none.
        case SettingKind::Picture: return value.empty() || files::IsFileId(value);
    }
    return false;
}

expr::Value ValueOf(const Setting &setting, const std::wstring *stored, std::wstring_view language) {
    const std::wstring &text = stored && IsValue(setting, *stored) ? *stored : setting.fallback;
    switch (setting.kind) {
        case SettingKind::Number: {
            double n = setting.min;
            ParseNumber(text, &n);
            return expr::Value::Number(n);
        }
        case SettingKind::Toggle: return expr::Value::Boolean(text == L"true" || text == L"on");
        case SettingKind::Choice: return text.empty() ? expr::Value() : expr::Value::String(text);
        case SettingKind::Place: {
            double lat = 0, lon = 0;
            if (!ParsePlace(text, &lat, &lon)) return {};
            auto place = std::make_shared<expr::Table>();
            place->fields[L"lat"] = expr::Value::Number(lat);
            place->fields[L"lon"] = expr::Value::Number(lon);
            place->fields[L"id"] = expr::Value::String(expr::ToText(expr::Value::Number(lat)) + L"," + expr::ToText(expr::Value::Number(lon)));
            AddPlace(place.get(), lat, lon, language);
            return expr::Value::Of(std::move(place));
        }
        case SettingKind::Picture: return files::IsFileId(text) ? expr::Value::String(PictureValue(text)) : expr::Value();
        default: return expr::Value::String(text);
    }
}

// --- reading --------------------------------------------------------------------------------

namespace {

// What a section's attribute written as a reference (name={...}) is kept as: this character, then the
// text between the braces. No quoted value holds it: Decode refuses control characters.
constexpr wchar_t kReference = L'';

// The transitions transition:, in: and out: may name.
const wchar_t *const kTransitions[] = {L"fade", L"rise", L"zoom"};
// A source's address or header value in pieces: words, and {Settings.<id>[.<field>]},
// {Feed.<id>[.<field>]} or {Secret.<id>}. What they name is checked once the file is read.
bool ParseParts(const std::wstring &text, std::vector<SourcePart> *out, std::wstring *why) {
    out->clear();
    std::wstring words;
    for (size_t i = 0; i < text.size(); ++i) {
        const wchar_t c = text[i];
        if (c == L'}') return *why = L"'}' without '{'", false;
        if (c < 0x20 || c == 0x7F) return *why = L"a control character", false;
        if (c != L'{') {
            words += c;
            continue;
        }
        const size_t close = text.find(L'}', i);
        if (close == std::wstring::npos) return *why = L"'{' is not closed", false;
        const std::wstring inner = text.substr(i + 1, close - i - 1);
        std::vector<std::wstring> names;
        size_t a = 0;
        while (a <= inner.size()) {
            size_t b = inner.find(L'.', a);
            if (b == std::wstring::npos) b = inner.size();
            names.push_back(inner.substr(a, b - a));
            a = b + 1;
        }
        SourcePart p;
        if (names[0] == L"Settings") p.kind = SourcePart::Kind::Setting;
        else if (names[0] == L"Feed") p.kind = SourcePart::Kind::Feed;
        else if (names[0] == L"Secret") p.kind = SourcePart::Kind::Secret;
        else return *why = L"{" + inner + L"} is not {Settings.<id>}, {Feed.<id>} or {Secret.<id>}", false;
        const size_t most = p.kind == SourcePart::Kind::Secret ? 2 : 3;
        if (names.size() < 2 || names.size() > most || !IsSettingId(names[1]))
            return *why = L"{" + inner + L"} is not {Settings.<id>}, {Settings.<id>.<field>}, {Feed.<id>}, {Feed.<id>.<field>} or {Secret.<id>}", false;
        p.text = names[1];
        if (names.size() == 3) p.field = names[2];
        if (!words.empty()) out->push_back({SourcePart::Kind::Text, words, L""}), words.clear();
        out->push_back(std::move(p));
        i = close;
    }
    if (!words.empty()) out->push_back({SourcePart::Kind::Text, words, L""});
    return true;
}

// "30m": a number of seconds (s), minutes (m), hours (h) or days (d).
bool ParseEvery(const std::wstring &text, double *out) {
    if (text.size() < 2 || text.size() > 8) return false;
    double unit = 0;
    switch (text.back()) {
        case L's': unit = 1; break;
        case L'm': unit = 60; break;
        case L'h': unit = 3600; break;
        case L'd': unit = 86400; break;
        default: return false;
    }
    double n = 0;
    for (size_t i = 0; i + 1 < text.size(); ++i) {
        if (text[i] < L'0' || text[i] > L'9') return false;
        n = n * 10 + (text[i] - L'0');
    }
    *out = n * unit;
    return true;
}

// Header names a source may not set: the network process sends them itself.
bool ForbiddenHeader(const std::wstring &name) {
    std::wstring n = name;
    for (wchar_t &c : n) c = (wchar_t)std::towlower(c);
    static const wchar_t *const kOwn[] = {L"host",    L"content-length", L"transfer-encoding", L"connection", L"upgrade",
                                          L"keep-alive", L"te",           L"trailer",           L"expect",     L"accept-encoding"};
    for (const wchar_t *o : kOwn)
        if (n == o) return true;
    return n.rfind(L"proxy-", 0) == 0 || n.rfind(L"sec-websocket-", 0) == 0;
}

template <size_t N>
bool OneOf(const std::wstring &name, const wchar_t *const (&list)[N]) {
    for (const wchar_t *item : list)
        if (name == item) return true;
    return false;
}

// --- markup written with HTML elements and CSS ---------------------------------------------------
//
// A component whose first top-level element is a <div> writes its markup with HTML elements, styled
// by CSS (css.h): each top-level <div> is a panel. What each element may hold, as HTML has it:
// what a page's flow holds (div, p, button), words and inline elements (span and its kin), an SVG's
// shapes, its gradients and their stops, or nothing.
enum class Model { Flow, Phrasing, Svg, Defs, Gradient, Void };

const wchar_t *const kHtml[] = {L"div",     L"p",        L"span",    L"b",    L"strong", L"i",        L"em",      L"s",
                                L"small",   L"br",       L"img",     L"button", L"input", L"svg",     L"g",       L"defs",
                                L"path",    L"circle",   L"ellipse", L"rect", L"line",   L"polyline", L"polygon", L"linearGradient",
                                L"radialGradient", L"stop", L"spectrum", L"chart", L"sound"};
const wchar_t *const kSvgShapes[] = {L"path", L"circle", L"ellipse", L"rect", L"line", L"polyline", L"polygon"};
// The elements that take pointer events (on:pointerdown, on:pointerup, on:pointerenter,
// on:pointerleave): those drawn as a box of their own. A slider is pressed and dragged as a slider,
// and the parts of an SVG drawing are pressed as the drawing.
const wchar_t *const kPointerTags[] = {L"div", L"p",   L"span",   L"b",       L"strong",   L"i",    L"em",
                                       L"s",   L"small", L"img",  L"button",  L"svg",      L"spectrum", L"chart"};
// The elements that may extend a ready-made group: those that hold words, or boxes that do.
const wchar_t *const kExtendTags[] = {L"div", L"p", L"span", L"b", L"strong", L"i", L"em", L"s", L"small", L"button"};
// The elements that draw something of their own and may extend a <glow/>, and nothing else.
const wchar_t *const kGlowTags[] = {L"spectrum", L"img", L"svg", L"chart"};
const wchar_t *const kPointerEvents[] = {L"pointerdown", L"pointerup", L"pointerenter", L"pointerleave"};
const wchar_t *const kPhrasing[] = {L"span", L"b",     L"strong", L"i",     L"em",     L"s",      L"small", L"br",
                                    L"img",  L"svg",   L"spectrum", L"chart", L"sound", L"button", L"input"};
// SVG's presentation attributes, which its elements take as written and as CSS reads them.
const wchar_t *const kPresentation[] = {L"fill",           L"stroke",          L"stroke-width",    L"stroke-opacity",
                                        L"fill-opacity",   L"opacity",         L"stroke-dasharray", L"stroke-dashoffset",
                                        L"stroke-linecap", L"stroke-linejoin", L"visibility",      L"color"};
// What a panel's own attributes are: where it is and by what, how large, how turned and tilted and how long its entrance
// waits (the person's to change), its entrance, how it may be resized, its name on the theme page, and the ready-made groups
// it takes. `rotate` is a panel's only on a panel: an inline element's own rotate is something else.
const wchar_t *const kPanelAttributes[] = {L"anchor", L"size",  L"margin", L"offset-x", L"offset-y",       L"rotate",
                                           L"rotate-x", L"rotate-y", L"perspective", L"plane", L"reflection-plane",
                                           L"delay", L"pin", L"enter", L"enter-delay", L"enter-duration", L"resize", L"label",
                                           L"extend"};

Model ModelOf(const std::wstring &tag) {
    if (tag == L"div" || tag == L"p" || tag == L"button") return Model::Flow;
    if (tag == L"span" || tag == L"b" || tag == L"strong" || tag == L"i" || tag == L"em" || tag == L"s" || tag == L"small") return Model::Phrasing;
    if (tag == L"svg" || tag == L"g") return Model::Svg;
    if (tag == L"defs") return Model::Defs;
    if (tag == L"linearGradient" || tag == L"radialGradient") return Model::Gradient;
    return Model::Void;
}

// What to write instead of an element of format 2's earlier markup, in markup with HTML elements.
const wchar_t *OldElementHint(const std::wstring &tag) {
    if (tag == L"panel") return L"<panel> is written <div> now: each <div> at the top of the markup is a panel";
    if (tag == L"line") return L"<line> outside an <svg> is the old row: write <div>, or <div style=\"display: flex\">";
    if (tag == L"text") return L"<text> is gone: write the words in the element, or in a <span> for words of their own style";
    if (tag == L"image") return L"<image> is <img src=\"...\"> now";
    if (tag == L"shape") return L"<shape> is a <div> with a background and border-radius now, or an <svg> for a ring, an arc or a path";
    if (tag == L"bar") return L"<bar> is two <div>s now: a track, and a fill as wide as the value";
    if (tag == L"slider") return L"<slider> is <input type=\"range\" bind:value={...}> now";
    if (tag == L"backdrop") return L"<backdrop> is CSS now (background, border-radius, padding, backdrop-filter), or the ready-made <backdrop/> group with extend";
    if (tag == L"shadow") return L"<shadow> is CSS now (filter: drop-shadow(...), box-shadow, text-shadow), or the ready-made <shadow/> group with extend";
    if (tag == L"animate") return L"<animate> is CSS now: @keyframes in the <style> sheet, and animation: on the element";
    return nullptr;
}

// Whether the HTML element `parent` (empty at the top of the markup) may hold `child`; `why` says why
// not.
bool HtmlHolds(const std::wstring &parent, const std::wstring &child, bool inButton, std::wstring *why) {
    if (parent.empty()) {
        if (child == L"div") return true;
        *why = L"a panel is a <div> at the top of the markup: put <" + child + L"> inside one";
        return false;
    }
    bool shape = false;
    for (const wchar_t *s : kSvgShapes) shape = shape || child == s;
    switch (ModelOf(parent)) {
        case Model::Flow:
        case Model::Phrasing: {
            if (inButton && (child == L"button" || child == L"input")) return *why = L"a button holds no buttons or sliders", false;
            bool phrasing = false;
            for (const wchar_t *p : kPhrasing) phrasing = phrasing || child == p;
            if (phrasing) return true;
            if (child == L"div" || child == L"p") {
                if (ModelOf(parent) == Model::Flow) return true;
                *why = L"<" + parent + L"> holds words and inline elements: write a <div> around the <" + child + L"> instead";
                return false;
            }
            if (shape || child == L"g" || child == L"defs") return *why = L"<" + child + L"> is drawn inside an <svg>", false;
            if (child == L"stop") return *why = L"<stop> belongs in a <linearGradient> or <radialGradient>", false;
            if (child == L"linearGradient" || child == L"radialGradient") return *why = L"<" + child + L"> belongs in an <svg>'s <defs>", false;
            break;
        }
        case Model::Svg:
            if (shape || child == L"g" || child == L"defs") return true;
            *why = L"an <svg> holds <path>, <circle>, <ellipse>, <rect>, <line>, <polyline>, <polygon>, <g> and <defs>";
            return false;
        case Model::Defs:
            if (child == L"linearGradient" || child == L"radialGradient") return true;
            *why = L"<defs> holds <linearGradient> and <radialGradient>";
            return false;
        case Model::Gradient:
            if (child == L"stop") return true;
            *why = L"a gradient holds <stop>s";
            return false;
        case Model::Void:
            break;
    }
    *why = L"<" + parent + L"> cannot hold <" + child + L">";
    return false;
}

// A property a panel does not take in its own style: where it is comes from its anchor, margin and
// offsets, which the person can change.
// Whether `property` set to `value` would move a panel, which its anchor, margin and offsets place.
// position: relative (or static) does not: it only makes the panel the box its absolutely
// positioned elements are placed in.
bool PlacesPanel(const std::wstring &property, const std::wstring &value) {
    if (property == L"position") {
        std::wstring v;
        for (wchar_t c : value)
            if (!iswspace(c)) v += (wchar_t)towlower(c);
        return v != L"relative" && v != L"static";
    }
    return property == L"top" || property == L"right" || property == L"bottom" || property == L"left" || property.rfind(L"inset", 0) == 0 ||
           property.rfind(L"margin", 0) == 0;
}

bool IsClassName(const std::wstring &name) {
    if (name.empty() || name.size() > 64) return false;
    for (size_t i = 0; i < name.size(); ++i) {
        const wchar_t c = name[i];
        const bool ok = (c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z') || c == L'_' || c == L'-' || (i > 0 && c >= L'0' && c <= L'9');
        if (!ok) return false;
    }
    return !(name.size() >= 2 && name[0] == L'-' && name[1] == L'-');
}

bool IsSpace(wchar_t c) { return c == L' ' || c == L'\t' || c == L'\r' || c == L'\n'; }

bool IsNameStart(wchar_t c) { return (c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z') || c == L'_'; }
bool IsNameChar(wchar_t c) { return IsNameStart(c) || (c >= L'0' && c <= L'9') || c == L'-'; }

// Why a reading stopped: the end of the file, a closing tag, or a block's {:...} or {/...}.
struct Stop {
    enum class Kind { End, Close, Delimiter } kind = Kind::End;
    std::wstring text;  // Close: the element's name; Delimiter: what is inside the braces
    size_t at = 0;
};

// UTF-8, without a byte order mark, as text; false, with `why` ("is not UTF-8 text", "holds a null
// character"), for anything else.
bool Widen(std::string_view utf8, std::wstring *out, std::wstring *why) {
    if (utf8.size() >= 3 && static_cast<unsigned char>(utf8[0]) == 0xEF && static_cast<unsigned char>(utf8[1]) == 0xBB &&
        static_cast<unsigned char>(utf8[2]) == 0xBF)
        utf8.remove_prefix(3);
    out->clear();
    if (!utf8.empty()) {
        const int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
        if (n <= 0) return *why = L"is not UTF-8 text", false;
        out->resize(static_cast<size_t>(n));
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), static_cast<int>(utf8.size()), out->data(), n);
    }
    if (out->find(L'\0') != std::wstring::npos) return *why = L"holds a null character", false;
    return true;
}

class Reader {
public:
    struct Span {
        size_t begin = 0;
        std::wstring file;  // empty: component.alc
        int line = 1;
        std::vector<std::wstring> chain;
    };

    Reader(std::wstring text, Component *out) : text_(std::move(text)), out_(out) { Lines(); }
    // Where Run failed, apart from the words.
    const ParseFailure &failure() const { return failure_; }

    // The files imports read, and how many bytes component.alc holds.
    void Imported(const Imports *imports, size_t bytes) {
        imports_ = imports;
        bytes_ = bytes;
    }
    // The text as read, every import in place.
    const std::wstring &Text() const { return text_; }
    // Where what was read stands in the files.
    Written TakeWritten() {
        for (size_t at : where_) written_.expressions.push_back(PlaceAt(at));
        for (size_t at : starts_) {
            written_.lines.push_back(PlaceAt(at));
            written_.lines.back().column = 0;
        }
        return std::move(written_);
    }

    bool Run(std::wstring *error) {
        Stop stop;
        if (!Children(&out_->markup, L"", false, 0, &stop) || !Expect(stop, Stop::Kind::End, L"")) return Failed(error);
        if (!metaSeen_) {
            Fail(0, L"the file must start with <meta format=\"2\" name=\"...\"/>");
            return Failed(error);
        }
        if (!CheckStrings()) return Failed(error);
        // A placement's settings and the component's Feed are apart (the theme editor and the Feed
        // page): one id is never both.
        for (const FeedModule &m : out_->feed)
            if (!m.id.empty() && out_->FindSetting(m.id)) {
                message_ = L"the id " + m.id + L" is both a setting and a Feed module: a setting is each placement's, a Feed module the component's data";
                return Failed(error);
            }
        // What the addresses and the secrets name of the Feed is there, whichever came first.
        for (const Allow &a : out_->network)
            if (!a.module.empty() && !IsHostModule(a.module)) {
                message_ = std::wstring(a.socket ? L"<websocket" : L"<http") + L" host={Feed." + a.module +
                           L"}> names no <host> module of the component's <feed>";
                return Failed(error);
            }
        if (!CheckNamespace() || !CheckSignals() || !CheckSources() || !CheckSourceReaders()) return Failed(error);
        std::vector<std::wstring> locals;
        if (!Check(out_->markup, &locals) || !CheckStates(out_->markup, false)) return Failed(error);
        // A slider bound to a name alone binds a variable of the frontend script, which it keeps.
        for (const auto &[at, name] : scriptBinds_) {
            if (FindSource(*out_, name)) {
                Fail(at, L"a <slider> cannot set " + name + L", which its <fetch> fills");
                return Failed(error);
            }
            if (!out_->frontend) {
                Fail(at, L"a <slider> sets System.volume, System.brightness, Media.progress or Wallpaper.volume, or with a frontend "
                         L"script one of its variables, not " + name);
                return Failed(error);
            }
            if (std::find(out_->variables.begin(), out_->variables.end(), name) == out_->variables.end()) out_->variables.push_back(name);
        }
        // What a key calls is there to call, and allowed.
        for (size_t i = 0; i < out_->keys.size(); ++i) {
            const KeyTake &k = out_->keys[i];
            std::wstring why;
            if (!k.action.empty() && !MayCall(*out_, keyCallees_[i], &why)) {
                Fail(keysAt_[i], L"the key " + k.key + L": " + why);
                return Failed(error);
            }
            if (!k.function.empty() && k.script && !out_->frontend) {
                Fail(keysAt_[i], k.function + L" needs a frontend script (<script lang=\"lua\">)");
                return Failed(error);
            }
            if (!k.function.empty() && !k.script && !out_->backend) {
                Fail(keysAt_[i], L"Service." + k.function + L" needs a backend script (<script lang=\"lua\" context=\"service\">)");
                return Failed(error);
            }
        }
        // A slider sets what <permissions> declares.
        if (!CheckSliderPermissions(out_->markup)) return Failed(error);
        // The Store's keys are its own: never a Feed module's id, nor a source's (which keeps a key of its
        // own in the same block).
        for (const Entry &e : out_->store) {
            if (FindModule(out_->feed, e.id)) {
                message_ = L"the Store key " + e.id + L" is also a Feed module: give one of them another id";
                return Failed(error);
            }
            if (std::any_of(out_->sources.begin(), out_->sources.end(), [&](const Source &src) { return src.id == e.id; })) {
                message_ = L"the Store key " + e.id + L" is also a source's id: give one of them another id";
                return Failed(error);
            }
        }
        // A placement's variables are its frontend script's: the markup cannot set them. A <fetch> in
        // <var> fills its own, and needs no script.
        if (!out_->vars.empty() && !out_->frontend) {
            message_ = L"<var> declares a frontend script's variables: it needs <script lang=\"lua\">";
            return Failed(error);
        }
        for (const Node *p : PanelNodes(out_->markup)) {
            PanelInfo info;
            if (const Attribute *r = p->Find(L"resize"))
                info.resize = r->literal == L"none" ? Resize::None : r->literal == L"free" ? Resize::Free : Resize::Scale;
            if (const Attribute *l = p->Find(L"label"); l && l->kind == Attribute::Kind::Literal) info.label = l->literal;
            for (const wchar_t *name : {L"anchor", L"offset-x", L"offset-y", L"margin", L"size", L"width", L"height", L"rotate", L"rotate-x",
                                        L"rotate-y", L"perspective", L"plane", L"reflection-plane", L"delay", L"pin"})
                if (const Attribute *a = p->Find(name); a && a->kind == Attribute::Kind::Literal) info.written[name] = a->literal;
            out_->panels.push_back(std::move(info));
        }
        return true;
    }

private:
    void Lines() {
        starts_.assign(1, 0);
        for (size_t i = 0; i < text_.size(); ++i)
            if (text_[i] == L'\n') starts_.push_back(i + 1);
    }

    // --- imports ---------------------------------------------------------------------------

    bool AtImport() const {
        if (!At(L"<import")) return false;
        const size_t after = pos_ + 7;
        return after >= text_.size() || IsSpace(text_[after]) || text_[after] == L'/' || text_[after] == L'>';
    }

    // <import file="feed.alc"/> at `at`: the file's text in place of the tag, read from there on as
    // if written there -- once the file alone is known to hold whole elements where it stands, read
    // as `parent`'s children (`plain`: a section's), with its own lines in what it is refused for.
    bool Import(size_t at, const std::wstring &parent, bool inText, int depth, bool plain) {
        pos_ = at;
        xml::Element e;
        if (!Plain(&e, 0)) return false;
        const size_t end = pos_;
        if (!e.children.empty() || text_.compare(end - 2, 2, L"/>") != 0) return Fail(at, L"<import> holds nothing: <import file=\"feed.alc\"/>");
        if (!OnlyAttributes(e, {L"file"})) return false;
        const std::wstring file = Get(e, L"file");
        if (file.empty()) return Fail(at, L"<import> names a file: <import file=\"feed.alc\"/>");
        if (IsDeviceName(file)) return Fail(at, L"<import file=\"" + file + L"\">: " + DeviceNameReason(file));
        if (!IsImportName(file))
            return Fail(at, L"<import file> names a .alc file beside component.alc, other than component.alc: lowercase letters, digits, - and _, "
                            L"then .alc");
        std::vector<std::wstring> chain = SpanAt(at).chain;
        if (std::find(chain.begin(), chain.end(), file) != chain.end()) return Fail(at, file + L" imports itself, through the files it imports");
        if (chain.size() >= kMaxImportDepth) return Fail(at, L"imports nest at most 8 deep");
        if (!imports_ || !*imports_) return Fail(at, L"<import> reads the files beside component.alc, which are not here");
        std::string utf8;
        std::wstring why;
        if (!(*imports_)(file, &utf8, &why)) return Fail(at, file + L" cannot be read" + (why.empty() ? L"" : L": " + why));
        if ((bytes_ += utf8.size()) > kMaxBytes) return Fail(at, L"component.alc and the files it imports hold at most 512 KB together");
        std::wstring text;
        if (!Widen(utf8, &text, &why)) return Fail(at, file + L" " + why);
        chain.push_back(file);
        {
            Component scratch;
            Reader alone(text, &scratch);
            alone.spans_[0].file = file;
            alone.spans_[0].chain = chain;
            alone.imports_ = imports_;
            alone.bytes_ = bytes_;
            alone.metaSeen_ = alone.seenOther_ = true;
            if (!alone.Fragment(parent, inText, depth, plain)) {
                message_ = alone.message_.empty() ? file + L" could not be read" : alone.message_;
                // Where in the file imported, for an editor to mark there.
                if (!alone.message_.empty()) failure_ = alone.failure_;
                return false;
            }
        }
        // The span the tag is in splits around the file's text: before it, the file, and the rest.
        size_t i = static_cast<size_t>(&SpanAt(at) - spans_.data());
        Span rest = spans_[i];
        Origin(end, &rest.file, &rest.line);
        const size_t removed = end - at;
        for (size_t k = i + 1; k < spans_.size(); ++k) spans_[k].begin = spans_[k].begin - removed + text.size();
        rest.begin = at + text.size();
        Span imported;
        imported.begin = at;
        imported.file = file;
        imported.chain = std::move(chain);
        spans_.insert(spans_.begin() + static_cast<std::ptrdiff_t>(i) + 1, {std::move(imported), std::move(rest)});
        if (spans_[i].begin == at) spans_.erase(spans_.begin() + static_cast<std::ptrdiff_t>(i));
        if (std::find(out_->imports.begin(), out_->imports.end(), file) == out_->imports.end()) out_->imports.push_back(file);
        text_.replace(at, removed, text);
        Lines();
        pos_ = at;
        return true;
    }

    // An imported file read alone, as `parent`'s children: whole elements and blocks, nothing left open
    // and nothing closed that it did not open.
    bool Fragment(const std::wstring &parent, bool inText, int depth, bool plain) {
        if (!plain) {
            Stop stop;
            std::vector<Node> nodes;
            if (!Children(&nodes, parent, inText, depth, &stop)) return false;
            if (stop.kind == Stop::Kind::Close) return Fail(stop.at, L"</" + stop.text + L"> closes what the file did not open: a file imported holds whole elements");
            if (stop.kind == Stop::Kind::Delimiter) return Fail(stop.at, L"{" + stop.text + L"} belongs to a block the file did not open: a file imported holds whole blocks");
            return true;
        }
        while (true) {
            SkipSpace();
            if (!SkipComment()) return false;
            SkipSpace();
            if (pos_ >= text_.size()) return true;
            if (At(L"<!--")) continue;
            if (At(L"</")) return Fail(pos_, L"this closes what the file did not open: a file imported holds whole elements");
            if (!At(L"<")) return Fail(pos_, L"<" + parent + L"> holds elements only");
            if (AtImport()) {
                if (!Import(pos_, parent, false, depth, true)) return false;
                continue;
            }
            xml::Element child;
            if (!Plain(&child, depth)) return false;
        }
    }

    // --- errors ----------------------------------------------------------------------------

    int LineAt(size_t at) const {
        return static_cast<int>(std::upper_bound(starts_.begin(), starts_.end(), at) - starts_.begin());
    }

    const Span &SpanAt(size_t at) const {
        const auto it = std::upper_bound(spans_.begin(), spans_.end(), at, [](size_t a, const Span &s) { return a < s.begin; });
        return *(it - 1);
    }

    // The file and the line of it that `at` of the text came from.
    void Origin(size_t at, std::wstring *file, int *line) const {
        const Span &s = SpanAt(at);
        *file = s.file;
        *line = s.line + (LineAt(at) - LineAt(s.begin));
    }

    WrittenAt PlaceAt(size_t at) const {
        WrittenAt p;
        Origin(at, &p.file, &p.line);
        p.column = ColumnAt(at);
        return p;
    }

    bool Fail(size_t at, const std::wstring &message) {
        if (message_.empty()) {
            std::wstring file;
            int line = 0;
            Origin(at, &file, &line);
            message_ = file.empty() ? Format(L"line %d: %s", line, message.c_str()) : Format(L"%s:%d: %s", file.c_str(), line, message.c_str());
            failure_ = {file, line, ColumnAt(at), message};
        }
        return false;
    }

    // Fail, for something this version does not know (ParseFailure::unknown).
    bool FailUnknown(size_t at, const std::wstring &message) {
        const bool first = message_.empty();
        Fail(at, message);
        if (first) failure_.unknown = true;
        return false;
    }

    // The column of `at` on its line, from 1, in the UTF-16 code units the text is held in. An import
    // puts whole lines in place, so the column is the same in the file the line came from.
    int ColumnAt(size_t at) const {
        if (at > text_.size()) return 0;
        const int line = LineAt(at);
        return line > 0 ? static_cast<int>(at - starts_[line - 1]) + 1 : 0;
    }


    bool Failed(std::wstring *error) const {
        if (error) *error = message_.empty() ? L"the component could not be read" : message_;
        return false;
    }

    bool Expect(const Stop &stop, Stop::Kind kind, const std::wstring &text) {
        if (stop.kind == kind && stop.text == text) return true;
        switch (stop.kind) {
            case Stop::Kind::End: return Fail(stop.at, text.empty() ? L"the file ended early" : L"<" + text + L"> is not closed");
            case Stop::Kind::Close: return Fail(stop.at, L"</" + stop.text + L"> closes nothing open");
            default: return Fail(stop.at, L"{" + stop.text + L"} is not inside a block it belongs to");
        }
    }

    // What is open, `opened` at `at`, ended at `stop` before its `closer`.
    bool Unclosed(const Stop &stop, size_t at, const std::wstring &opened, const std::wstring &closer) {
        switch (stop.kind) {
            case Stop::Kind::End: return Fail(at, opened + L" is not closed with " + closer);
            case Stop::Kind::Close: return Fail(stop.at, closer + L" is expected before </" + stop.text + L">");
            default: return Fail(stop.at, closer + L" is expected before {" + stop.text + L"}");
        }
    }

    // --- characters ------------------------------------------------------------------------

    bool At(const wchar_t *s) const { return text_.compare(pos_, wcslen(s), s) == 0; }
    void SkipSpace() {
        while (pos_ < text_.size() && IsSpace(text_[pos_])) ++pos_;
    }

    bool SkipComment() {
        if (!At(L"<!--")) return true;
        const size_t end = text_.find(L"-->", pos_ + 4);
        if (end == std::wstring::npos) return Fail(pos_, L"a comment is not closed");
        pos_ = end + 3;
        return true;
    }

    // The '}' that closes the '{' at `open`, skipping strings and nested braces.
    bool FindClose(size_t open, size_t *close) {
        int depth = 0;
        for (size_t i = open; i < text_.size(); ++i) {
            const wchar_t c = text_[i];
            if (c == L'"' || c == L'\'') {
                for (++i; i < text_.size() && text_[i] != c; ++i) {
                    if (text_[i] == L'\\') ++i;
                    if (i < text_.size() && text_[i] == L'\n') return Fail(i, L"a string in an expression is not closed");
                }
                if (i >= text_.size()) break;
            } else if (c == L'{') {
                ++depth;
            } else if (c == L'}') {
                if (--depth == 0) {
                    *close = i;
                    return true;
                }
            }
        }
        return Fail(open, L"'{' is not closed");
    }

    // Text with &amp; &lt; &gt; &quot; &apos; &#N; &#xH; made characters.
    bool Decode(size_t from, size_t to, std::wstring *out) {
        for (size_t i = from; i < to; ++i) {
            if (text_[i] != L'&') {
                out->push_back(text_[i]);
                continue;
            }
            const size_t semi = text_.find(L';', i);
            if (semi == std::wstring::npos || semi >= to || semi - i > 10) return Fail(i, L"a bare '&' (write &amp;)");
            const std::wstring entity = text_.substr(i + 1, semi - i - 1);
            if (entity == L"amp") out->push_back(L'&');
            else if (entity == L"lt") out->push_back(L'<');
            else if (entity == L"gt") out->push_back(L'>');
            else if (entity == L"quot") out->push_back(L'"');
            else if (entity == L"apos") out->push_back(L'\'');
            else if (entity.size() > 1 && entity[0] == L'#') {
                const bool hex = entity[1] == L'x' || entity[1] == L'X';
                unsigned long cp = 0;
                const std::wstring digits = entity.substr(hex ? 2 : 1);
                if (digits.empty()) return Fail(i, L"an empty character reference");
                for (wchar_t d : digits) {
                    if (hex ? !iswxdigit(d) : !iswdigit(d)) return Fail(i, L"a bad character reference &" + entity + L";");
                    cp = cp * (hex ? 16 : 10) + (iswdigit(d) ? d - L'0' : (d | 0x20) - L'a' + 10);
                    if (cp > 0x10FFFF) return Fail(i, L"a character reference out of range");
                }
                if (cp == 0 || (cp >= 0xD800 && cp <= 0xDFFF)) return Fail(i, L"a character reference out of range");
                if (cp < 0x10000) {
                    out->push_back(static_cast<wchar_t>(cp));
                } else {
                    cp -= 0x10000;
                    out->push_back(static_cast<wchar_t>(0xD800 + (cp >> 10)));
                    out->push_back(static_cast<wchar_t>(0xDC00 + (cp & 0x3FF)));
                }
            } else {
                return Fail(i, L"an unknown entity &" + entity + L";");
            }
            i = semi;
        }
        return true;
    }

    bool ReadName(std::wstring *out, bool attribute) {
        const size_t start = pos_;
        if (pos_ >= text_.size() || !IsNameStart(text_[pos_])) return Fail(pos_, L"a name is expected");
        while (pos_ < text_.size() && IsNameChar(text_[pos_])) ++pos_;
        if (attribute && pos_ < text_.size() && text_[pos_] == L':') {
            ++pos_;
            if (pos_ >= text_.size() || !IsNameStart(text_[pos_])) return Fail(pos_, L"a name is expected after ':'");
            while (pos_ < text_.size() && IsNameChar(text_[pos_])) ++pos_;
        }
        *out = text_.substr(start, pos_ - start);
        return true;
    }

    // --- expressions -----------------------------------------------------------------------

    int AddExpression(const std::wstring &source, expr::Mode mode, size_t at) {
        if (out_->expressions.size() >= kMaxExpressions) {
            Fail(at, L"too many expressions");
            return -1;
        }
        expr::Expression e;
        std::wstring error;
        bool unknown = false;
        if (!expr::Compile(source, mode, &e, &error, &unknown)) {
            const std::wstring what = L"{" + source + L"}: " + error;
            unknown ? FailUnknown(at, what) : Fail(at, what);
            return -1;
        }
        out_->expressions.push_back(std::move(e));
        where_.push_back(at);
        return static_cast<int>(out_->expressions.size()) - 1;
    }

    // --- plain elements: the sections ------------------------------------------------------

    bool Plain(xml::Element *out, int depth) {
        if (depth > 8) return Fail(pos_, L"the section nests too deeply");
        const size_t start = pos_;
        bool closed = false;
        if (!OpenTag(out, &closed)) return false;
        if (closed) return true;
        while (true) {
            SkipSpace();
            if (!SkipComment()) return false;
            SkipSpace();
            if (pos_ >= text_.size()) return Fail(start, L"<" + out->name + L"> is not closed");
            if (At(L"</")) {
                pos_ += 2;
                std::wstring name;
                if (!ReadName(&name, false)) return false;
                SkipSpace();
                if (!At(L">") || name != out->name) return Fail(pos_, L"</" + out->name + L"> is expected");
                ++pos_;
                return true;
            }
            if (At(L"<!--")) continue;
            if (!At(L"<")) return Fail(pos_, L"<" + out->name + L"> holds elements only");
            if (AtImport()) {
                if (!Import(pos_, out->name, false, depth + 1, true)) return false;
                continue;
            }
            xml::Element child;
            if (!Plain(&child, depth + 1)) return false;
            out->children.push_back(std::move(child));
        }
    }

    // A section's opening tag at pos_, <name attribute="value" ...> or <name .../> (`closed`): its
    // name, its line and its attributes, values decoded, a reference name={...} kept as kReference
    // and the text between its braces.
    bool OpenTag(xml::Element *out, bool *closed) {
        const size_t start = pos_;
        ++pos_;  // '<'
        if (!ReadName(&out->name, false)) return false;
        out->line = LineAt(start);
        *closed = false;
        while (true) {
            SkipSpace();
            if (At(L"/>")) {
                pos_ += 2;
                *closed = true;
                return true;
            }
            if (At(L">")) {
                ++pos_;
                return true;
            }
            std::wstring name;
            if (!ReadName(&name, false)) return false;
            SkipSpace();
            if (!At(L"=")) return Fail(pos_, L"the attribute " + name + L" needs a value");
            ++pos_;
            SkipSpace();
            if (pos_ < text_.size() && text_[pos_] == L'{') {
                // A reference, name={Feed.lists} or action={turn(1)}: kept as kReference and the text
                // between the braces, for the attributes that take one (Reference) to read.
                std::wstring inner;
                if (!Braced(&inner)) return false;
                if (out->Find(name)) return Fail(start, L"the attribute " + name + L" is written twice");
                out->attributes.emplace_back(name, std::wstring(1, kReference) + inner);
                continue;
            }
            if (pos_ >= text_.size() || (text_[pos_] != L'"' && text_[pos_] != L'\'')) return Fail(pos_, L"an attribute value must be quoted");
            const wchar_t quote = text_[pos_++];
            const size_t end = text_.find(quote, pos_);
            if (end == std::wstring::npos) return Fail(pos_, L"an attribute value is not closed");
            std::wstring value;
            if (!Decode(pos_, end, &value)) return false;
            pos_ = end + 1;
            if (out->Find(name)) return Fail(start, L"the attribute " + name + L" is written twice");
            out->attributes.emplace_back(name, value);
        }
    }

    // --- <strings>: the component's words in another language (alctext.h) ------------------

    // Words of a table as written between tags or in an attribute, entities decoded: without white
    // space at either end, and each run of white space that breaks a line (or holds a tab) one space,
    // so that long words may be written over several lines.
    static std::wstring Spoken(const std::wstring &decoded) {
        std::wstring out;
        for (size_t i = 0; i < decoded.size();) {
            if (!IsSpace(decoded[i])) {
                out.push_back(decoded[i++]);
                continue;
            }
            size_t end = i;
            bool breaks = false;
            for (; end < decoded.size() && IsSpace(decoded[end]); ++end)
                if (decoded[end] != L' ') breaks = true;
            if (i > 0 && end < decoded.size()) out += breaks ? std::wstring(1, L' ') : decoded.substr(i, end - i);
            i = end;
        }
        return out;
    }

    // <strings lang="en"> <string key="..." one="...">...</string> ... </strings>: one language's table.
    bool ReadStrings(size_t at) {
        seenOther_ = true;
        xml::Element head;
        bool closed = false;
        if (!OpenTag(&head, &closed) || !OnlyAttributes(head, {L"lang"})) return false;
        const std::wstring *lang = head.Find(L"lang");
        if (!lang) return Fail(at, L"<strings> names the language of its words: <strings lang=\"en\">");
        if (!IsLanguageTag(*lang))
            return Fail(at, L"<strings lang> is a BCP 47 language tag, such as en, en-GB, ja or zh-Hant, not \"" + *lang + L"\"");
        for (const StringTable &t : out_->strings)
            if (SameLanguageTag(t.lang, *lang))
                return Fail(at, L"<strings lang=\"" + *lang + L"\"> is the second table for " + t.lang + L": each language has one table");
        if (out_->strings.size() >= kMaxStringTables) return Fail(at, L"a component has at most 32 <strings> tables");
        StringTable table;
        table.lang = *lang;
        // The plural forms its language has, where Windows' ICU says (an older Windows takes any).
        const std::vector<std::wstring> categories = PluralCategories(*lang);
        std::vector<size_t> where;
        while (!closed) {
            SkipSpace();
            if (!SkipComment()) return false;
            SkipSpace();
            if (pos_ >= text_.size()) return Fail(at, L"<strings> is not closed");
            if (At(L"<!--")) continue;
            if (At(L"</")) {
                pos_ += 2;
                std::wstring name;
                if (!ReadName(&name, false)) return false;
                SkipSpace();
                if (!At(L">") || name != L"strings") return Fail(pos_, L"</strings> is expected");
                ++pos_;
                break;
            }
            if (AtImport())
                return Fail(pos_, L"a <strings> table is imported whole: write <import file=\"...\"/> beside <settings>, and the whole "
                                  L"<strings lang=\"...\"> ... </strings> in that file");
            if (!At(L"<")) return Fail(pos_, L"<strings> holds <string key=\"...\">words</string> elements only");
            const size_t eat = pos_;
            xml::Element e;
            bool empty = false;
            if (!OpenTag(&e, &empty)) return false;
            if (e.name != L"string") return Fail(eat, L"<strings> holds <string key=\"...\">words</string>, not <" + e.name + L">");
            if (e.Find(L"other")) return Fail(eat, L"the words between <string> and </string> are the plural form other: write them there");
            if (!OnlyAttributes(e, {L"key", L"zero", L"one", L"two", L"few", L"many"})) return false;
            StringEntry entry;
            const std::wstring *key = e.Find(L"key");
            if (!key || key->empty()) return Fail(eat, L"a <string> names its key, the words as the component writes them: <string key=\"早上好\">");
            if (key->size() > kMaxStringText || HasControl(*key)) return Fail(eat, L"a <string key> is at most 1000 characters, on one line");
            entry.key = *key;
            if (table.index.count(entry.key)) return Fail(eat, L"the key \"" + entry.key + L"\" is in this table twice");
            if (empty) return Fail(eat, L"a <string> has its words between <string key=\"...\"> and </string>");
            const size_t lt = text_.find(L'<', pos_);
            if (lt == std::wstring::npos) return Fail(eat, L"<string> is not closed");
            if (text_.compare(lt, 9, L"</string>") != 0) return Fail(lt, L"a <string> holds words alone: write < in them as &lt;");
            std::wstring body;
            if (!Decode(pos_, lt, &body)) return false;
            pos_ = lt + 9;
            entry.text = Spoken(body);
            auto words = [&](const std::wstring &text, const std::wstring &what) {
                if (text.empty()) return Fail(eat, what + L" is empty");
                if (text.size() > kMaxStringText) return Fail(eat, what + L" is longer than 1000 characters");
                if (HasControl(text)) return Fail(eat, what + L" holds a control character");
                return true;
            };
            if (!words(entry.text, L"the words of \"" + entry.key + L"\"")) return false;
            for (const auto &[form, value] : e.attributes) {
                if (form == L"key") continue;
                if (!categories.empty() && std::find(categories.begin(), categories.end(), form) == categories.end()) {
                    std::wstring list;
                    for (const std::wstring &c : categories) list += (list.empty() ? L"" : L", ") + c;
                    return Fail(eat, L"<string " + form + L"> is not a plural form of " + table.lang + L", which has " + list +
                                         L" (the words between the tags are other)");
                }
                std::wstring spoken = Spoken(value);
                if (!words(spoken, L"the form " + form + L" of \"" + entry.key + L"\"")) return false;
                entry.forms[form] = std::move(spoken);
            }
            if (table.entries.size() >= kMaxStrings) return Fail(eat, L"a <strings> table holds at most 2048 strings");
            table.index[entry.key] = table.entries.size();
            table.entries.push_back(std::move(entry));
            where.push_back(eat);
        }
        stringsAt_.push_back(at);
        stringAt_.push_back(std::move(where));
        out_->strings.push_back(std::move(table));
        return true;
    }

    // After the whole file is read: a component with tables says its own language, and a translation
    // has no placeholder the words it translates lack (t()'s arguments fill only those).
    bool CheckStrings() {
        if (out_->strings.empty()) return true;
        if (out_->lang.empty())
            return Fail(stringsAt_[0], L"a component with <strings> says the language it is written in: <meta lang=\"zh-CN\" ...>");
        for (size_t t = 0; t < out_->strings.size(); ++t) {
            const StringTable &table = out_->strings[t];
            for (size_t i = 0; i < table.entries.size(); ++i) {
                const StringEntry &e = table.entries[i];
                // The words translated: those of the table in the language the component is written in
                // (every form of them), else the key, which is the text as written.
                std::vector<std::wstring> source;
                const StringEntry *original = nullptr;
                for (const StringTable &s : out_->strings)
                    if (SameLanguageTag(s.lang, out_->lang)) original = s.Find(e.key);
                if (original) {
                    source = Placeholders(original->text);
                    for (const auto &[form, text] : original->forms)
                        for (const std::wstring &p : Placeholders(text))
                            if (std::find(source.begin(), source.end(), p) == source.end()) source.push_back(p);
                } else {
                    source = Placeholders(e.key);
                }
                std::vector<std::wstring> said = Placeholders(e.text);
                for (const auto &[form, text] : e.forms)
                    for (const std::wstring &p : Placeholders(text)) said.push_back(p);
                for (const std::wstring &p : said)
                    if (std::find(source.begin(), source.end(), p) == source.end())
                        return Fail(stringAt_[t][i], L"{" + p + L"} in the " + table.lang + L" words of \"" + e.key +
                                                         L"\" is not in the words they translate: a translation fills in only their placeholders");
            }
        }
        return true;
    }

    static std::wstring Get(const xml::Element &e, const wchar_t *name) {
        const std::wstring *v = e.Find(name);
        return v ? *v : std::wstring();
    }

    // The text of an attribute written as a reference, name={...}; false when it is not one (absent,
    // or written in quotes).
    static bool Reference(const xml::Element &e, const wchar_t *name, std::wstring *out) {
        const std::wstring *v = e.Find(name);
        if (!v || v->empty() || (*v)[0] != kReference) return false;
        *out = v->substr(1);
        return true;
    }

    // `e` has only the attributes `names`, and only those of `references` may be written as a
    // reference: every other value of a section is written out, never computed.
    bool OnlyAttributes(const xml::Element &e, std::initializer_list<const wchar_t *> names,
                        std::initializer_list<const wchar_t *> references = {}) {
        for (const auto &a : e.attributes) {
            if (std::none_of(names.begin(), names.end(), [&](const wchar_t *n) { return a.first == n; }))
                return FailUnknown(starts_[e.line - 1], L"<" + e.name + L"> has no attribute " + a.first);
            if (!a.second.empty() && a.second[0] == kReference &&
                std::none_of(references.begin(), references.end(), [&](const wchar_t *n) { return a.first == n; }))
                return Fail(starts_[e.line - 1], L"<" + e.name + L" " + a.first + L"> is written out, not computed: give it in quotes");
        }
        return true;
    }

    // A reference's braces at pos_: the text between them, trimmed, with quoted strings in it passed
    // over whole.
    bool Braced(std::wstring *out) {
        const size_t open = pos_;
        int depth = 0;
        wchar_t quote = 0;
        for (; pos_ < text_.size(); ++pos_) {
            const wchar_t c = text_[pos_];
            if (quote) {
                if (c == L'\\') ++pos_;
                else if (c == quote) quote = 0;
                continue;
            }
            if (c == L'"' || c == L'\'') quote = c;
            else if (c == L'{') ++depth;
            else if (c == L'}' && --depth == 0) break;
        }
        if (pos_ >= text_.size()) return Fail(open, L"a { is not closed");
        std::wstring inner = text_.substr(open + 1, pos_ - open - 1);
        ++pos_;
        const size_t first = inner.find_first_not_of(L" \t\r\n"), last = inner.find_last_not_of(L" \t\r\n");
        if (first == std::wstring::npos) return Fail(open, L"{} names nothing");
        *out = inner.substr(first, last - first + 1);
        return true;
    }

    bool Meta(const xml::Element &e, size_t at) {
        if (metaSeen_ || seenOther_) return Fail(at, L"<meta> must come first, once");
        metaSeen_ = true;
        if (!OnlyAttributes(e, {L"format", L"name", L"author", L"pages", L"category", L"preview", L"paused", L"lang", L"description"})) return false;
        const std::wstring format = Get(e, L"format");
        if (format == L"1") return Fail(at, L"format 1 components are written as component.xml");
        if (format.empty()) return Fail(at, L"<meta> needs format=\"2\"");
        if (format != L"2") return FailUnknown(at, L"format " + format + L" needs a newer AnimeLogon");
        out_->name = Get(e, L"name");
        out_->author = Get(e, L"author");
        if (out_->name.empty() || out_->name.size() > kMaxLabel || HasControl(out_->name)) return Fail(at, L"<meta> needs a name of at most 80 characters");
        if (out_->author.size() > kMaxLabel || HasControl(out_->author)) return Fail(at, L"the author is too long");
        // The language it is written in, and what it is: the component library shows the
        // description, translated through <strings> as its name is.
        if (const std::wstring *lang = e.Find(L"lang")) {
            if (!IsLanguageTag(*lang))
                return Fail(at, L"<meta lang> is a BCP 47 language tag, such as en, en-GB, ja or zh-Hans, not \"" + *lang + L"\"");
            out_->lang = *lang;
        }
        if (const std::wstring *d = e.Find(L"description")) {
            if (d->empty() || d->size() > kMaxComponentDescription || HasControl(*d) || Trim(*d).size() != d->size())
                return Fail(at, L"<meta description> is plain text of 1 to 200 characters, on one line, without spaces at either end");
            out_->description = *d;
        }
        if (e.Find(L"pages")) {
            out_->pages = PageNumber(Get(e, L"pages"), 20);
            if (!out_->pages) return Fail(at, L"pages is a whole number from 1 to 20");
        }
        // A word of lowercase letters: one a later version adds is kept, and shown as "other" here.
        if (const std::wstring *c = e.Find(L"category")) {
            const bool word = !c->empty() && c->size() <= 32 &&
                              std::all_of(c->begin(), c->end(), [](wchar_t ch) { return ch >= L'a' && ch <= L'z'; });
            if (!word) return Fail(at, L"category is a word of lowercase letters, such as time or weather");
            out_->category = *c;
        }
        if (const std::wstring *p = e.Find(L"preview")) {
            if (const std::wstring device = DeviceNameReason(*p); !device.empty()) return Fail(at, L"preview " + *p + L": " + device);
            if (!IsImagePath(*p)) return Fail(at, L"preview names an image in the component's assets, such as assets/preview.png");
            out_->preview = *p;
        }
        // What it does while energy saver pauses the components' animation.
        if (const std::wstring *paused = e.Find(L"paused")) {
            if (*paused == L"none") out_->paused = Paused::None;
            else if (*paused == L"pause") out_->paused = Paused::Pause;
            else if (*paused == L"use-battery-fps") out_->paused = Paused::BatteryRate;
            else return Fail(at, L"paused is none, pause or use-battery-fps, not \"" + *paused + L"\"");
        }
        return true;
    }

    // --- <settings>: the component's page in the theme editor, as a tree (alc.h) -----------

    // Where a setting is written: in which group, whether in <properties>, under which switch or
    // which option of a choice.
    struct Place {
        std::wstring group;       // the group's id; empty at the top level
        bool properties = false;  // somewhere in <properties>
        std::wstring parent;      // the key of the <toggle> or the <choice> it is written in
        std::wstring option;      // in a choice: the value of the <option> it is written in
    };
    // What a setting or a group names elsewhere in <settings>, checked once it is all read: the
    // setting a default follows (default={Settings...}), the switch a group carries (toggle={...}).
    struct Named {
        size_t at;
        std::wstring from, to;  // the key or group id naming, and the key named
    };
    std::vector<Named> follows_, toggles_;
    // A field of a ready-made group that the person is not offered and that follows a setting (Group::Fixed),
    // and the kind that must be.
    struct FixedRef {
        size_t at;
        std::wstring what, to;
        SettingKind kind;
    };
    std::vector<FixedRef> fixedRefs_;
    bool propertiesSeen_ = false;

    bool Settings(const xml::Element &section, size_t at) {
        if (!section.attributes.empty()) return Fail(at, L"<settings> has no attributes");
        for (const xml::Element &e : section.children)
            if (!SettingItem(e, Place{})) return false;
        return SettingRefs();
    }

    static Preset PresetOf(const std::wstring &tag) {
        return tag == L"animation"    ? Preset::Animation
               : tag == L"shadow"     ? Preset::Shadow
               : tag == L"reflection" ? Preset::Reflection
               : tag == L"backdrop"   ? Preset::Backdrop
               : tag == L"texteffects" ? Preset::TextEffects
               : tag == L"textstyle"  ? Preset::TextStyle
               : tag == L"blend"      ? Preset::Blend
               : tag == L"datetime"   ? Preset::DateTime
               : tag == L"glow"       ? Preset::Glow
                                      : Preset::None;
    }

    bool SettingItem(const xml::Element &e, const Place &place) {
        const size_t eat = starts_[e.line - 1];
        if (e.name == L"properties") {
            if (!place.group.empty() || place.properties || !place.parent.empty())
                return Fail(eat, L"<properties> is written straight in <settings>");
            if (propertiesSeen_) return Fail(eat, L"<properties> is written once");
            if (!e.attributes.empty()) return Fail(eat, L"<properties> has no attributes");
            propertiesSeen_ = true;
            Place inside;
            inside.properties = true;
            for (const xml::Element &c : e.children)
                if (!SettingItem(c, inside)) return false;
            return true;
        }
        if (e.name == L"group") return GroupOf(e, place);
        if (const Preset preset = PresetOf(e.name); preset != Preset::None) return ReadyMade(e, place, preset);
        return SettingOf(e, place);
    }

    // A group's or a top-level setting's id: both are read as Settings.<id>, so they share one set of
    // names.
    bool TakeName(const std::wstring &id, size_t at) {
        if (out_->FindGroup(id)) return Fail(at, L"there is a group called " + id + L" already: give this one another id");
        if (const Setting *s = out_->FindSetting(id); s && s->group.empty())
            return Fail(at, L"there is a setting called " + id + L" already: give this one another id");
        return true;
    }

    // A reference to a setting, as a section writes it: Settings.<id> or Settings.<group>.<id>; the
    // key it names.
    static bool SettingPath(std::wstring path, std::wstring *key) {
        path.erase(std::remove_if(path.begin(), path.end(), [](wchar_t c) { return IsSpace(c); }), path.end());
        if (path.compare(0, 9, L"Settings.") != 0) return false;
        *key = path.substr(9);
        return IsSettingKey(*key);
    }

    bool AddGroup(Group g, size_t at) {
        if (IsPanelName(g.id)) return Fail(at, L"p and a number name the panels (p1.size): give the group " + g.id + L" another id");
        if (out_->groups.size() >= kMaxGroups) return Fail(at, L"a component has at most 32 groups");
        out_->groups.push_back(std::move(g));
        return true;
    }

    bool AddSetting(Setting s, size_t at) {
        if (out_->settings.size() >= kMaxSettings) return Fail(at, L"a component has at most 320 settings, those in its groups included");
        out_->settings.push_back(std::move(s));
        return true;
    }

    // toggle={Settings.plate}, the switch the row or card of `g` carries; or toggle={Settings.look == "card"}, the
    // option of a choice while which the group means something.
    bool ToggleOf(const xml::Element &e, size_t at, Group *g) {
        auto refused = [&] {
            return Fail(at, L"toggle names the switch the group's row shows: toggle={Settings.<id>} or {Settings.<group>.<id>}; or the option "
                            L"of a choice the group is for: toggle={Settings.<id> == \"<option>\"}");
        };
        std::wstring path;
        if (!Reference(e, L"toggle", &path)) return refused();
        if (const size_t is = path.find(L"=="); is != std::wstring::npos) {
            std::wstring option = path.substr(is + 2);
            while (!option.empty() && IsSpace(option.front())) option.erase(option.begin());
            while (!option.empty() && IsSpace(option.back())) option.pop_back();
            const bool quoted = option.size() > 2 && (option.front() == L'"' || option.front() == L'\'') && option.back() == option.front();
            if (!quoted) return refused();
            g->option = option.substr(1, option.size() - 2);
            path.resize(is);
        }
        if (!SettingPath(path, &g->toggle)) return refused();
        toggles_.push_back({at, g->id, g->toggle});
        return true;
    }

    // <group id label toggle?>: a card of its own, or in <properties> a row of the Properties card.
    bool GroupOf(const xml::Element &e, const Place &place) {
        const size_t eat = starts_[e.line - 1];
        if (!place.group.empty() || !place.parent.empty())
            return Fail(eat, L"a <group> is written in <settings> or in <properties>, not in another group or a toggle");
        if (!OnlyAttributes(e, {L"id", L"label", L"toggle"}, {L"toggle"})) return false;
        Group g;
        g.id = Get(e, L"id");
        g.label = Get(e, L"label");
        g.properties = place.properties;
        if (!IsSettingId(g.id)) return Fail(eat, L"a group needs an id of lowercase letters, digits and _" + LowercaseId(g.id));
        if (!TakeName(g.id, eat)) return false;
        if (g.label.empty() || g.label.size() > kMaxLabel || HasControl(g.label)) return Fail(eat, L"the group " + g.id + L" needs a label");
        if (e.Find(L"toggle") && !ToggleOf(e, eat, &g)) return false;
        if (e.children.empty()) return Fail(eat, L"the group " + g.id + L" holds no settings");
        const std::wstring id = g.id;
        if (!AddGroup(std::move(g), eat)) return false;
        Place inside;
        inside.group = id;
        inside.properties = place.properties;
        for (const xml::Element &c : e.children)
            if (!SettingItem(c, inside)) return false;
        return true;
    }

    // Words of a list written in an attribute, apart by spaces.
    static std::vector<std::wstring> WordsOf(const std::wstring &list) {
        std::vector<std::wstring> out;
        for (size_t i = 0; i < list.size();) {
            while (i < list.size() && IsSpace(list[i])) ++i;
            size_t end = i;
            while (end < list.size() && !IsSpace(list[end])) ++end;
            if (end > i) out.push_back(list.substr(i, end - i));
            i = end;
        }
        return out;
    }

    static SettingKind KindOf(skin::Control control) {
        switch (control) {
            case skin::Control::Choice: return SettingKind::Choice;
            case skin::Control::Color: return SettingKind::Color;
            case skin::Control::Font: return SettingKind::Font;
            case skin::Control::Toggle: return SettingKind::Toggle;
            case skin::Control::Colors: return SettingKind::Colors;
            case skin::Control::Picture: return SettingKind::Picture;
            case skin::Control::Text: return SettingKind::Text;
            default: return SettingKind::Number;
        }
    }

    // A field of a ready-made group as a setting, without its group.
    static Setting FieldSetting(const skin::PresetField &f) {
        Setting s;
        s.readyMade = true;
        s.name = f.id;
        s.label = f.label;
        s.detail = f.detail;
        s.fallback = f.fallback;
        s.kind = KindOf(f.control);
        for (const skin::Option &o : f.options) s.options.push_back({o.value, o.label});
        if (s.kind == SettingKind::Number) s.min = f.min, s.max = f.max, s.step = f.step, s.unit = f.unit, s.zeroNone = f.zeroNone;
        return s;
    }

    // What only the author of a <backdrop/> sets: recolors={Settings...}, the colour a light plate's ink
    // takes the place of; glow-reach="0.4 0.3 1.5", how far a glow goes past what it is behind, in shares of
    // its height and its width and in em; sheen="0.07", how strong the light from the plate's top is, or
    // sheen="0.07 acrylic", of the materials named alone; around="content", a plate round what the element holds
    // also where that stands out beside the element, or around="element", the element itself made of the material.
    bool AuthorsOwn(const xml::Element &e, size_t at, Group *g) {
        if (const std::wstring *v = e.Find(L"recolors")) {
            std::wstring key;
            if (v->empty() || (*v)[0] != kReference || !SettingPath(v->substr(1), &key))
                return Fail(at, L"<backdrop recolors> names the colour that the light fill's text color takes the place of: recolors={Settings.color}");
            g->fixed.push_back({L"recolors", L"", key});
            fixedRefs_.push_back({at, L"<backdrop recolors>", key, SettingKind::Color});
        }
        if (const std::wstring *v = e.Find(L"glow-reach")) {
            const std::vector<std::wstring> parts = WordsOf(*v);
            double n = 0;
            if (parts.size() != 3 || std::any_of(parts.begin(), parts.end(), [&](const std::wstring &p) { return !ParseNumber(p, &n) || n < 0 || n > 5; }))
                return Fail(at, L"<backdrop glow-reach> is how far the glow goes past what it is behind: a share of its height, a share of its width, "
                                L"and em, such as \"0.4 0.3 1.5\"");
            g->fixed.push_back({L"glow-reach", *v, L""});
        }
        if (const std::wstring *v = e.Find(L"sheen")) {
            const std::vector<std::wstring> words = WordsOf(*v);
            std::wstring of;
            for (size_t i = 1; i < words.size(); ++i) of += (of.empty() ? L"" : L" ") + words[i];
            double n = 0;
            if (words.empty() || !ParseNumber(words.front(), &n) || n < 0 || n > 1 || std::any_of(words.begin() + 1, words.end(), [](const std::wstring &w) { return !IsSettingId(w); }))
                return Fail(at, L"<backdrop sheen> is how strong the light from the plate's top is, 0 to 1, and the materials that is for, where not all: \"0.07 acrylic\"");
            g->fixed.push_back({L"sheen", words.front(), L""});
            if (!of.empty()) g->fixed.push_back({L"sheen-of", of, L""});
        }
        if (const std::wstring *v = e.Find(L"around")) {
            if (*v != L"box" && *v != L"content" && *v != L"element")
                return Fail(at, L"<backdrop around> is box, a plate round the element, content, one round also what stands out beside it, or element, the element itself");
            g->fixed.push_back({L"around", *v, L""});
        }
        return true;
    }

    // A ready-made group (Preset): a group whose settings are AnimeLogon's (skin::PresetFields), its
    // attributes their defaults, written out or following a setting. A <textstyle>, a <backdrop> and a <datetime>
    // also take `without`, the fields the person is not offered; the first two `toggle`, as a <group> does; and settings inside:
    // one with a field's id stands in its place, any other is the component's own, after the fields. A <backdrop> also
    // takes <option>s: materials of the component's own, which it draws itself over a plate of one colour, offered after
    // AnimeLogon's; or one of those, named by its value alone, with settings the component adds under it.
    bool ReadyMade(const xml::Element &e, const Place &place, Preset preset) {
        const size_t eat = starts_[e.line - 1];
        const std::wstring tag = PresetName(preset);
        const bool style = preset == Preset::TextStyle, backdrop = preset == Preset::Backdrop, open = style || backdrop;
        const bool leaves = open || preset == Preset::DateTime;  // takes `without`
        if (preset == Preset::DateTime && std::any_of(out_->groups.begin(), out_->groups.end(), [](const Group &g) { return g.preset == Preset::DateTime; }))
            return Fail(eat, L"<datetime/> is for the whole component: it is written once");
        if (!place.group.empty() || !place.parent.empty())
            return Fail(eat, L"<" + tag + L"/> is written in <settings> or in <properties>, not in a group or a toggle");
        if (!open && !e.children.empty()) return Fail(eat, L"<" + tag + L"> holds nothing: write <" + tag + L" .../>");
        const std::vector<skin::PresetField> fields = skin::PresetFields(tag);
        // Its attributes are written as the element's are in the markup: padding-x for padding_x.
        auto written = [](std::wstring id) {
            std::replace(id.begin(), id.end(), L'_', L'-');
            return id;
        };
        auto isField = [&](const std::wstring &name) {
            return std::any_of(fields.begin(), fields.end(), [&](const skin::PresetField &f) { return written(f.id) == name; });
        };
        auto fieldNames = [&] {
            std::wstring names;
            for (const skin::PresetField &f : fields) names += (names.empty() ? L"" : L", ") + written(f.id);
            return names;
        };
        for (const auto &[name, value] : e.attributes) {
            if (name == L"id" || name == L"label" || (leaves && name == L"without") || (style && name == L"show") || (backdrop && (name == L"glow-reach" || name == L"sheen" || name == L"around"))) {
                if (!value.empty() && value[0] == kReference) return Fail(eat, L"<" + tag + L" " + name + L"> is written out, not computed");
                continue;
            }
            if ((open && name == L"toggle") || (backdrop && name == L"recolors")) continue;
            if (!isField(name))
                return FailUnknown(eat, L"<" + tag + L"> has no attribute " + name + L": it takes id, label, " + (open ? L"toggle, " : L"") + (leaves ? L"without, " : L"") +
                                     (style ? L"show, " : L"") + (backdrop ? L"recolors, glow-reach, sheen, around, " : L"") + fieldNames());
        }
        const std::vector<std::wstring> without = WordsOf(Get(e, L"without"));
        for (const std::wstring &name : without)
            if (!isField(name)) return FailUnknown(eat, L"<" + tag + L" without> names fields of it to leave out, and it has no field " + name + L": " + fieldNames());
        // A backdrop that is the element itself: how large it is and its corners are its CSS's.
        const bool itself = backdrop && Get(e, L"around") == L"element";
        auto shaped = [](const skin::PresetField &f) { return f.id == L"shape" || f.id == L"radius" || f.id == L"padding_x" || f.id == L"padding_y"; };
        for (const skin::PresetField &f : fields)
            if (itself && shaped(f) && e.Find(written(f.id).c_str()))
                return Fail(eat, L"<backdrop around=\"element\"> is the element itself, which has no " + written(f.id) + L" here: its CSS says how large it is and how round");
        std::vector<const xml::Element *> added;  // its <option>s
        for (const xml::Element &c : e.children)
            if (backdrop && c.name == L"option") added.push_back(&c);
        Group g;
        g.id = e.Find(L"id") ? Get(e, L"id") : tag;
        g.label = Get(e, L"label");
        g.preset = preset;
        g.properties = place.properties;
        g.filled = itself || e.Find(L"fill") || std::any_of(e.children.begin(), e.children.end(), [](const xml::Element &c) { return Get(c, L"id") == L"fill"; });
        if (!IsSettingId(g.id)) return Fail(eat, L"<" + tag + L" id> is lowercase letters, digits and _" + LowercaseId(g.id));
        // Each text of a component has a name of its own on the page; the other groups have one for all.
        if (style && (!e.Find(L"id") || g.label.empty()))
            return Fail(eat, L"a <textstyle> says which text it is for: <textstyle id=\"time\" label=\"Time\"/>, and extend=\"time\" on the element");
        if (!TakeName(g.id, eat)) return false;
        if (g.label.size() > kMaxLabel || HasControl(g.label)) return Fail(eat, L"the label of " + g.id + L" is too long");
        if (e.Find(L"toggle")) {
            if (e.Find(L"show")) return Fail(eat, L"<" + tag + L"> has a switch of its own (show) or names another (toggle), not both");
            if (!ToggleOf(e, eat, &g)) return false;
        }
        if (const std::wstring *show = e.Find(L"show")) {
            if (*show != L"true" && *show != L"false") return Fail(eat, L"show is true or false: whether the text is shown until the person says otherwise");
            g.shows = true;
            g.toggle = g.id + L".show";
        }
        if (backdrop && !AuthorsOwn(e, eat, &g)) return false;
        // The fields left out: a value the tag gives, or a backdrop's own default; a text style without one says
        // nothing of it, and the element keeps what its CSS gives.
        auto left = [&](const skin::PresetField &f) { return (itself && shaped(f)) || std::find(without.begin(), without.end(), written(f.id)) != without.end(); };
        for (const skin::PresetField &f : fields) {
            if (!left(f)) continue;
            const std::wstring *v = e.Find(written(f.id).c_str());
            const std::wstring what = L"<" + tag + L" " + written(f.id) + L">";
            if (!v) {
                if (!style) g.fixed.push_back({f.id, itself && f.id == L"shape" ? L"plate" : f.fallback, L""});
                continue;
            }
            std::wstring key;
            if (!v->empty() && (*v)[0] == kReference) {
                if (!SettingPath(v->substr(1), &key)) return Fail(eat, what + L" follows a setting: {Settings.<id>} or {Settings.<group>.<id>}");
                g.fixed.push_back({f.id, f.fallback, key});
                fixedRefs_.push_back({eat, what, key, KindOf(f.control)});
            } else if (!IsValue(FieldSetting(f), *v)) {
                return Fail(eat, L"\"" + *v + L"\" is not a value for " + written(f.id) + L" on <" + tag + L">");
            } else {
                g.fixed.push_back({f.id, *v, L""});
            }
        }
        const std::wstring id = g.id;
        const bool shows = g.shows;
        if (!AddGroup(std::move(g), eat)) return false;
        Place inside;
        inside.group = id;
        inside.properties = place.properties;
        if (shows) {
            Setting s;
            s.kind = SettingKind::Toggle;
            s.readyMade = true;
            s.name = L"show";
            s.id = id + L".show";
            s.group = id;
            s.label = L"显示";
            s.detail = L"关闭后不显示该文字，也不占位。";
            s.fallback = Get(e, L"show");
            if (!AddSetting(std::move(s), eat)) return false;
        }
        std::set<const xml::Element *> taken;
        for (const skin::PresetField &f : fields) {
            if (left(f)) continue;
            const std::wstring *v = e.Find(written(f.id).c_str());
            const auto own = std::find_if(e.children.begin(), e.children.end(), [&](const xml::Element &c) { return Get(c, L"id") == f.id; });
            if (own != e.children.end()) {
                const size_t at = starts_[own->line - 1];
                if (v) return Fail(at, L"the field " + f.id + L" of <" + tag + L" id=\"" + id + L"\"> is declared inside it: write its default there");
                taken.insert(&*own);
                if (!SettingOf(*own, inside)) return false;
                if (const Setting *s = out_->FindSetting(id + L"." + f.id); s && s->kind != KindOf(f.control))
                    return Fail(at, L"the field " + f.id + L" of <" + tag + L"> is of another kind than <" + own->name + L">: what is drawn with it would not know it");
                continue;
            }
            Setting s = FieldSetting(f);
            s.id = id + L"." + f.id;
            s.group = id;
            if (f.id == L"fill" && !OwnMaterials(added, &s)) return false;
            // Shown under another: while that is on, or its option chosen. Where the component's own list of
            // options has not that one, the field is not there.
            if (!f.parent.empty()) {
                const Setting *under = out_->FindSetting(id + L"." + f.parent);
                if (under && !f.option.empty() &&
                    std::none_of(under->options.begin(), under->options.end(), [&](const Option &o) { return o.value == f.option; })) {
                    if (v) return Fail(eat, L"<" + tag + L" " + written(f.id) + L"> is for the " + f.parent + L" " + f.option + L", which is not among this one's options");
                    continue;
                }
                if (under) s.parent = under->id, s.whileOption = f.option;
            }
            if (v) {
                std::wstring key;
                if (!v->empty() && (*v)[0] == kReference) {
                    if (!SettingPath(v->substr(1), &key))
                        return Fail(eat, L"<" + tag + L" " + written(f.id) + L"> follows a setting: {Settings.<id>} or {Settings.<group>.<id>}");
                    follows_.push_back({eat, s.id, key});
                } else if (s.kind == SettingKind::Picture) {
                    return Fail(eat, L"a picture is the person's to choose: <" + tag + L" " + written(f.id) + L"> takes no default");
                } else if (!IsValue(s, *v)) {
                    return Fail(eat, L"\"" + *v + L"\" is not a value for " + written(f.id) + L" on <" + tag + L">");
                } else {
                    s.fallback = *v;
                }
            }
            if (!AddSetting(std::move(s), eat)) return false;
        }
        // The component's own settings among them.
        for (const xml::Element &c : e.children) {
            if (taken.count(&c)) continue;
            if (backdrop && c.name == L"option") {
                const Setting *fill = out_->FindSetting(id + L".fill");
                if (!fill || !fill->readyMade)
                    return Fail(starts_[c.line - 1], L"an <option> in <backdrop> is one more of its materials: this one's are " +
                                                         std::wstring(fill ? L"its own <choice id=\"fill\">'s" : L"not the person's to choose"));
                Place under = inside;
                under.parent = id + L".fill", under.option = Get(c, L"value");
                for (const xml::Element &u : c.children) {
                    if (u.name == L"group" || u.name == L"properties" || PresetOf(u.name) != Preset::None)
                        return Fail(starts_[u.line - 1], L"an <option> holds settings, not <" + u.name + L">");
                    if (!SettingOf(u, under)) return false;
                }
                continue;
            }
            if (c.name == L"group" || c.name == L"properties" || PresetOf(c.name) != Preset::None)
                return Fail(starts_[c.line - 1], L"<" + tag + L"> holds settings, not <" + c.name + L">");
            if (!SettingOf(c, inside)) return false;
        }
        return true;
    }

    // Puts the <option>s `added` in a <backdrop> among the materials `fill` offers (ReadyMade).
    bool OwnMaterials(const std::vector<const xml::Element *> &added, Setting *fill) {
        std::set<std::wstring> seen;
        for (const xml::Element *o : added) {
            const size_t at = starts_[o->line - 1];
            if (!OnlyAttributes(*o, {L"value", L"label"})) return false;
            const Option option{Get(*o, L"value"), Get(*o, L"label")};
            if (option.value.empty() || option.value.size() > 64 || HasControl(option.value)) return Fail(at, L"an option needs a value");
            if (!seen.insert(option.value).second) return Fail(at, L"the option " + option.value + L" is written twice");
            if (material::Find(option.value)) {
                if (o->Find(L"label")) return Fail(at, L"the material " + option.value + L" is AnimeLogon's, which names it: its <option> has no label");
                if (o->children.empty()) return Fail(at, L"the material " + option.value + L" is offered already: an <option> for it holds the settings shown under it");
                continue;
            }
            if (option.label.empty() || option.label.size() > kMaxLabel || HasControl(option.label))
                return Fail(at, L"the option " + option.value + L" needs a label: it is not one of AnimeLogon's materials");
            fill->options.push_back(option);
        }
        return true;
    }

    bool SettingOf(const xml::Element &e, const Place &place) {
        const size_t eat = starts_[e.line - 1];
        Setting s;
        if (e.name == L"number") s.kind = SettingKind::Number;
        else if (e.name == L"toggle") s.kind = SettingKind::Toggle;
        else if (e.name == L"choice") s.kind = SettingKind::Choice;
        else if (e.name == L"color") s.kind = SettingKind::Color;
        else if (e.name == L"text") s.kind = SettingKind::Text;
        else if (e.name == L"font") s.kind = SettingKind::Font;
        else if (e.name == L"place") s.kind = SettingKind::Place;
        else if (e.name == L"date") s.kind = SettingKind::Date;
        else if (e.name == L"colors") s.kind = SettingKind::Colors;
        else if (e.name == L"picture") s.kind = SettingKind::Picture;
        else return FailUnknown(eat, L"unknown setting <" + e.name + L">");
        // A picture is the person's to choose, from their own computer: it has no default, and none
        // is chosen until they choose one.
        if (s.kind == SettingKind::Picture) {
            if (e.Find(L"default")) return Fail(eat, L"a <picture> takes no default: write src={Settings.<id> or \"assets/...\"} to show an asset while none is chosen");
            if (!OnlyAttributes(e, {L"id", L"label", L"detail", L"while"})) return false;
            if (!e.children.empty()) return Fail(starts_[e.children.front().line - 1], L"a <picture> holds nothing");
        } else if (!OnlyAttributes(e, {L"id", L"label", L"detail", L"default", L"min", L"max", L"step", L"from", L"while", L"unit", L"zero"},
                                   {L"from", L"default"})) {
            return false;
        }
        if (e.Find(L"from")) {
            if (s.kind != SettingKind::Choice) return Fail(eat, L"only a choice takes its options from the Feed (from)");
            if (!Reference(e, L"from", &s.from) || !IsFeedPath(s.from))
                return Fail(eat, L"from names a Feed module: from={Feed.<id>} for a list of words, or from={Feed.<id>.<field>} for a list of tables");
        }
        s.name = Get(e, L"id");
        s.label = Get(e, L"label");
        s.detail = Get(e, L"detail");
        s.group = place.group;
        s.parent = place.parent;
        if (!IsSettingId(s.name)) return Fail(eat, L"a setting needs an id of lowercase letters, digits and _" + LowercaseId(s.name));
        s.id = place.group.empty() ? s.name : place.group + L"." + s.name;
        if (out_->FindSetting(s.id)) return Fail(eat, L"the setting " + s.id + L" is declared twice");
        if (place.group.empty() && !TakeName(s.name, eat)) return false;
        if (s.label.empty() || s.label.size() > kMaxLabel || HasControl(s.label)) return Fail(eat, L"the setting " + s.id + L" needs a label");
        if (s.detail.size() > 200 || HasControl(s.detail)) return Fail(eat, L"the detail of " + s.id + L" is too long");
        if (const std::wstring *w = e.Find(L"while")) {
            if (place.parent.empty()) return Fail(eat, L"while is for a setting written in a <toggle>: while=\"off\" shows it while the switch is off");
            if (!place.option.empty())
                return Fail(eat, L"while is for a setting written in a <toggle>; one written in an <option> shows while that option is chosen");
            if (*w != L"on" && *w != L"off") return Fail(eat, L"while is on or off");
            s.whileOff = *w == L"off";
        }
        s.whileOption = place.option;
        const bool numeric = s.kind == SettingKind::Number;
        if (!numeric && s.kind != SettingKind::Text && (e.Find(L"min") || e.Find(L"max") || e.Find(L"step")))
            return Fail(eat, L"only a number or a text takes min, max or step");
        // How the page shows a number.
        if (const std::wstring *u = e.Find(L"unit")) {
            static const wchar_t *const kUnits[] = {L"percent", L"em", L"seconds", L"hz", L"degrees", L"times", L"weight"};
            if (!numeric) return Fail(eat, L"only a number takes a unit");
            if (!OneOf(*u, kUnits)) return Fail(eat, L"unit is percent, em, seconds, hz, degrees, times or weight, not \"" + *u + L"\"");
            s.unit = *u;
        }
        if (const std::wstring *z = e.Find(L"zero")) {
            if (!numeric) return Fail(eat, L"only a number takes zero");
            if (*z != L"none") return Fail(eat, L"zero=\"none\" has the page say None at 0; it takes no other value");
            s.zeroNone = true;
        }
        if (numeric) {
            if ((e.Find(L"min") && !ParseNumber(Get(e, L"min"), &s.min)) || (e.Find(L"max") && !ParseNumber(Get(e, L"max"), &s.max)) ||
                (e.Find(L"step") && !ParseNumber(Get(e, L"step"), &s.step)) || s.min > s.max || s.step <= 0)
                return Fail(eat, L"the range of " + s.id + L" is not a range");
        }
        if (s.kind == SettingKind::Text && e.Find(L"max")) {
            double n;
            if (!ParseNumber(Get(e, L"max"), &n) || n < 1 || n > 128 || n != std::floor(n)) return Fail(eat, L"a text's max is 1 to 128");
            s.length = static_cast<size_t>(n);
        }
        // A choice holds its options, each of which may hold the settings shown under the choice while
        // it is chosen; a toggle may hold the settings shown under it. Settings written in either hold
        // none of their own. `under` pairs each with the value of the option it is written in, empty
        // for one written in a toggle.
        std::vector<std::pair<std::wstring, const xml::Element *>> under;
        const std::wstring in = place.option.empty() ? L"a toggle" : L"an <option>";
        for (const xml::Element &o : e.children) {
            const size_t oat = starts_[o.line - 1];
            if (s.kind == SettingKind::Toggle && o.name != L"option") {
                if (!place.parent.empty()) return Fail(oat, L"a toggle in " + in + L" holds nothing");
                under.emplace_back(L"", &o);
                continue;
            }
            if (s.kind != SettingKind::Choice || o.name != L"option")
                return Fail(oat, L"only a choice holds <option>s, and only a toggle or an <option> holds settings");
            if (!OnlyAttributes(o, {L"value", L"label"})) return false;
            Option option{Get(o, L"value"), Get(o, L"label")};
            if (option.value.empty() || option.value.size() > 64 || HasControl(option.value) || option.label.empty() || option.label.size() > kMaxLabel)
                return Fail(oat, L"an option needs a value and a label");
            if (std::any_of(s.options.begin(), s.options.end(), [&](const Option &x) { return x.value == option.value; }))
                return Fail(oat, L"the option " + option.value + L" is written twice");
            for (const xml::Element &u : o.children) {
                if (!place.parent.empty()) return Fail(starts_[u.line - 1], L"the options of a choice in " + in + L" hold nothing");
                under.emplace_back(option.value, &u);
            }
            s.options.push_back(std::move(option));
        }
        if (s.kind == SettingKind::Choice && s.options.empty() && s.from.empty()) return Fail(eat, L"the choice " + s.id + L" needs options");
        switch (s.kind) {
            case SettingKind::Number: s.fallback = expr::ToText(expr::Value::Number(s.min)); break;
            case SettingKind::Toggle: s.fallback = L"false"; break;
            // A choice from the store starts with none chosen, unless it has options of its own.
            case SettingKind::Choice: s.fallback = s.options.empty() ? L"" : s.options[0].value; break;
            case SettingKind::Color: s.fallback = L"#FFFFFF"; break;
            default: break;
        }
        std::wstring follows;
        if (const std::wstring *fallback = e.Find(L"default")) {
            if (!fallback->empty() && (*fallback)[0] == kReference) {
                if (!SettingPath(fallback->substr(1), &follows))
                    return Fail(eat, L"a default that follows another setting names it: default={Settings.<id>} or {Settings.<group>.<id>}");
                follows_.push_back({eat, s.id, follows});
            } else {
                s.fallback = *fallback;
            }
        } else if (s.kind == SettingKind::Place || s.kind == SettingKind::Date || s.kind == SettingKind::Colors) {
            return Fail(eat, L"a " + e.name + L" needs a default");
        }
        if (follows.empty() && !IsValue(s, s.fallback)) return Fail(eat, L"the default of " + s.id + L" is not a value it can take");
        const std::wstring key = s.id;
        if (numeric) {
            size_t tag = eat;
            while (tag < text_.size() && IsSpace(text_[tag])) ++tag;
            written_.numbers[key] = {PlaceAt(tag), e.Find(L"min") != nullptr, e.Find(L"max") != nullptr, e.Find(L"step") != nullptr};
        }
        if (!AddSetting(std::move(s), eat)) return false;
        // Those written in it, in the order written, after it.
        Place inside = place;
        inside.parent = key;
        for (const auto &[option, u] : under) {
            if (u->name == L"group" || u->name == L"properties" || PresetOf(u->name) != Preset::None)
                return Fail(starts_[u->line - 1], (option.empty() ? L"a toggle" : L"an <option>") + std::wstring(L" holds settings, not <") + u->name + L">");
            inside.option = option;
            if (!SettingOf(*u, inside)) return false;
        }
        return true;
    }

    // What the settings name of one another: a default follows a setting there is, of the same kind,
    // and no chain of them comes round to where it started; a group's toggle is a switch there is.
    bool SettingRefs() {
        for (const Named &n : follows_) {
            Setting *s = const_cast<Setting *>(out_->FindSetting(n.from));
            const Setting *to = out_->FindSetting(n.to);
            if (!to) return Fail(n.at, L"the default of " + n.from + L" follows Settings." + n.to + L", which is not a setting");
            if (to == s) return Fail(n.at, L"the default of " + n.from + L" follows itself");
            if (to->kind != s->kind) return Fail(n.at, L"the default of " + n.from + L" follows Settings." + n.to + L", a setting of another kind");
            s->follows = n.to;
        }
        for (const Named &n : follows_) {
            const Setting *at = out_->FindSetting(n.from);
            for (size_t hops = 0; at && !at->follows.empty(); ++hops) {
                at = out_->FindSetting(at->follows);
                if (at && at->id == n.from) return Fail(n.at, L"the defaults of " + n.from + L" and the settings it follows go round in a loop");
                if (hops > out_->settings.size()) break;
            }
        }
        for (const FixedRef &f : fixedRefs_) {
            const Setting *to = out_->FindSetting(f.to);
            if (!to) return Fail(f.at, f.what + L" follows Settings." + f.to + L", which is not a setting");
            if (to->kind != f.kind) return Fail(f.at, f.what + L" follows Settings." + f.to + L", a setting of another kind");
        }
        for (const Named &n : toggles_) {
            const Setting *to = out_->FindSetting(n.to);
            if (const Group *g = out_->FindGroup(n.from); g && !g->option.empty()) {
                if (!to || to->kind != SettingKind::Choice ||
                    std::none_of(to->options.begin(), to->options.end(), [&](const Option &o) { return o.value == g->option; }))
                    return Fail(n.at, L"the group " + n.from + L"'s toggle asks whether Settings." + n.to + L" is " + g->option +
                                          L", which is not an option of a <choice>");
                continue;
            }
            if (!to || to->kind != SettingKind::Toggle)
                return Fail(n.at, L"the group " + n.from + L"'s toggle names Settings." + n.to + L", which is not a <toggle>");
        }
        return true;
    }

    // A "true" or "false" attribute; false when it is absent.
    bool Flag(const xml::Element &e, const wchar_t *name, bool *out) {
        const std::wstring *v = e.Find(name);
        if (!v) return true;
        if (*v != L"true" && *v != L"false") return Fail(starts_[e.line - 1], std::wstring(name) + L" is true or false");
        *out = *v == L"true";
        return true;
    }

    // A whole number from 1 to `most`, written in `name`.
    bool Count(const xml::Element &e, const wchar_t *name, size_t most, size_t *out) {
        const std::wstring *v = e.Find(name);
        if (!v) return true;
        double n = 0;
        if (!ParseNumber(*v, &n) || n < 1 || n > (double)most || n != std::floor(n))
            return Fail(starts_[e.line - 1], Format(L"%s on <%s> is a whole number from 1 to %zu", name, e.name.c_str(), most));
        *out = (size_t)n;
        return true;
    }

    // One Feed module: `inList` for a field of a list's items.
    bool Module(const xml::Element &e, bool inList, FeedModule *out) {
        const size_t eat = starts_[e.line - 1];
        static const std::pair<const wchar_t *, ModuleKind> kKinds[] = {
            {L"list", ModuleKind::List},     {L"text", ModuleKind::Text},     {L"number", ModuleKind::Number},
            {L"toggle", ModuleKind::Toggle}, {L"choice", ModuleKind::Choice}, {L"date", ModuleKind::Date},
            {L"time", ModuleKind::Time},     {L"place", ModuleKind::Place},   {L"status", ModuleKind::Status},
            {L"note", ModuleKind::Note},     {L"secret", ModuleKind::Secret}, {L"host", ModuleKind::Host}};
        const auto kind = std::find_if(std::begin(kKinds), std::end(kKinds), [&](const auto &k) { return e.name == k.first; });
        if (kind == std::end(kKinds)) return FailUnknown(eat, L"unknown Feed module <" + e.name + L">");
        FeedModule m;
        m.kind = kind->second;
        if (inList && (m.kind == ModuleKind::List || m.kind == ModuleKind::Status || m.kind == ModuleKind::Note || m.kind == ModuleKind::Secret ||
                       m.kind == ModuleKind::Host))
            return Fail(eat, L"a list's items hold text, number, toggle, choice, date, time and place fields, not <" + e.name + L">");
        // What each kind takes besides id, label and detail.
        std::vector<const wchar_t *> takes = {L"id", L"label", L"detail"};
        switch (m.kind) {
        case ModuleKind::List: takes.insert(takes.end(), {L"max", L"required", L"readonly"}); break;
        case ModuleKind::Text: takes.insert(takes.end(), {L"max", L"pattern", L"required", L"readonly", L"multiline"}); break;
        case ModuleKind::Number: takes.insert(takes.end(), {L"min", L"max", L"step", L"required", L"readonly"}); break;
        case ModuleKind::Toggle: takes.push_back(L"readonly"); break;
        case ModuleKind::Choice:
        case ModuleKind::Place: takes.insert(takes.end(), {L"required", L"readonly"}); break;
        case ModuleKind::Date:
        case ModuleKind::Time: takes.insert(takes.end(), {L"min", L"max", L"required", L"readonly"}); break;
        case ModuleKind::Status: break;
        case ModuleKind::Note: takes = {L"label", L"text"}; break;
        case ModuleKind::Secret: takes.insert(takes.end(), {L"max", L"pattern"}); break;
        case ModuleKind::Host: takes.insert(takes.end(), {L"schemes", L"required"}); break;
        }
        if (inList) takes.erase(std::remove_if(takes.begin(), takes.end(), [](const wchar_t *n) { return std::wcscmp(n, L"readonly") == 0; }), takes.end());
        // A sample for the component library's picture; a list gives its samples as <item>s, and its
        // fields have none of their own.
        if (!inList && m.kind != ModuleKind::List && m.kind != ModuleKind::Note) takes.push_back(L"sample");
        for (const auto &a : e.attributes)
            if (std::none_of(takes.begin(), takes.end(), [&](const wchar_t *n) { return a.first == n; }))
                return inList && a.first == L"readonly" ? Fail(eat, L"<" + e.name + L"> has no attribute readonly inside a list: the list itself may be readonly")
                                                        : FailUnknown(eat, L"<" + e.name + L"> has no attribute " + a.first);
        m.label = Get(e, L"label");
        m.detail = Get(e, L"detail");
        if (m.kind == ModuleKind::Note) {
            m.text = Get(e, L"text");
            if (m.text.empty() || m.text.size() > kMaxNote) return Fail(eat, L"a <note> needs a text of at most 1000 characters");
            for (wchar_t c : m.text)
                if ((c < 0x20 && c != L'\n') || c == 0x7F) return Fail(eat, L"a note's text holds no control characters but line breaks");
        } else {
            m.id = Get(e, L"id");
            if (!IsSettingId(m.id)) return Fail(eat, L"a Feed module needs an id of lowercase letters, digits and _" + LowercaseId(m.id));
            if (m.label.empty()) return Fail(eat, L"the Feed module " + m.id + L" needs a label");
        }
        if (m.label.size() > kMaxLabel || HasControl(m.label)) return Fail(eat, L"a Feed module's label has at most 80 characters");
        if (m.detail.size() > 200 || HasControl(m.detail)) return Fail(eat, L"the detail of " + m.id + L" is too long");
        if (!Flag(e, L"readonly", &m.readonly) || !Flag(e, L"required", &m.required) || !Flag(e, L"multiline", &m.multiline)) return false;
        switch (m.kind) {
        case ModuleKind::List:
            if (!Count(e, L"max", kMaxListItems, &m.items)) return false;
            break;
        case ModuleKind::Text:
            if (!Count(e, L"max", kMaxFeedText, &m.length)) return false;
            if (const std::wstring *p = e.Find(L"pattern")) {
                pattern::Pattern compiled;
                std::wstring why;
                if (p->empty() || !compiled.Compile(*p, &why)) return Fail(eat, L"the pattern of " + m.id + L": " + (p->empty() ? L"it is empty" : why));
                m.pattern = *p;
            }
            break;
        case ModuleKind::Number:
            if ((e.Find(L"min") && !ParseNumber(Get(e, L"min"), &m.min)) || (e.Find(L"max") && !ParseNumber(Get(e, L"max"), &m.max)) ||
                (e.Find(L"step") && (!ParseNumber(Get(e, L"step"), &m.step) || m.step <= 0)) || m.min > m.max ||
                std::fabs(m.min) > 1e15 || std::fabs(m.max) > 1e15)
                return Fail(eat, L"the range of " + m.id + L" is not a range");
            m.hasMin = e.Find(L"min") != nullptr;
            break;
        case ModuleKind::Secret: {
            m.length = kMaxSecret;
            if (!Count(e, L"max", kMaxSecret, &m.length)) return false;
            if (const std::wstring *p = e.Find(L"pattern")) {
                pattern::Pattern compiled;
                std::wstring why;
                if (p->empty() || !compiled.Compile(*p, &why)) return Fail(eat, L"the pattern of " + m.id + L": " + (p->empty() ? L"it is empty" : why));
                m.pattern = *p;
            }
            break;
        }
        case ModuleKind::Host:
            if (const std::wstring *s = e.Find(L"schemes")) {
                m.http = m.https = false;
                for (const std::wstring &word : SplitWords(*s)) {
                    if (word == L"http") m.http = true;
                    else if (word == L"https") m.https = true;
                    else return Fail(eat, L"the schemes of " + m.id + L" are http, https or both, apart by spaces");
                }
                if (!m.http && !m.https) return Fail(eat, L"the schemes of " + m.id + L" are http, https or both, apart by spaces");
            }
            break;
        case ModuleKind::Date:
        case ModuleKind::Time: {
            const bool date = m.kind == ModuleKind::Date;
            m.from = Get(e, L"min");
            m.to = Get(e, L"max");
            for (const std::wstring *v : {&m.from, &m.to})
                if (!v->empty() && !(date ? IsDateText(*v) : IsTimeText(*v)))
                    return Fail(eat, L"min and max of " + m.id + (date ? L" are dates, YYYY-MM-DD" : L" are times, HH:MM"));
            if (!m.from.empty() && !m.to.empty() && m.from > m.to) return Fail(eat, L"the range of " + m.id + L" is not a range");
            break;
        }
        default: break;
        }
        std::vector<const xml::Element *> items;  // a list's samples, read once its fields are known
        for (const xml::Element &c : e.children) {
            const size_t cat = starts_[c.line - 1];
            if (m.kind == ModuleKind::Choice) {
                if (c.name != L"option") return Fail(cat, L"<choice> holds <option>s");
                if (!OnlyAttributes(c, {L"value", L"label"})) return false;
                Option option{Get(c, L"value"), Get(c, L"label")};
                if (option.value.empty() || option.value.size() > kMaxOptionValue || HasControl(option.value) || option.label.empty() ||
                    option.label.size() > kMaxLabel || HasControl(option.label))
                    return Fail(cat, L"an option needs a value and a label");
                if (std::any_of(m.options.begin(), m.options.end(), [&](const Option &x) { return x.value == option.value; }))
                    return Fail(cat, L"the option " + option.value + L" is written twice");
                if (m.options.size() >= skin::kMaxOptions) return Fail(cat, L"a choice has too many options");
                m.options.push_back(std::move(option));
            } else if (m.kind == ModuleKind::List && c.name == L"item") {
                items.push_back(&c);
            } else if (m.kind == ModuleKind::List) {
                FeedModule field;
                if (!Module(c, true, &field)) return false;
                if (FindModule(m.fields, field.id)) return Fail(cat, L"the field " + field.id + L" is declared twice");
                if (m.fields.size() >= kMaxListFields) return Fail(cat, L"a list's items have at most 16 fields");
                m.fields.push_back(std::move(field));
            } else {
                return Fail(cat, L"<" + e.name + L"> cannot hold <" + c.name + L">");
            }
        }
        if (m.kind == ModuleKind::Choice && m.options.empty()) return Fail(eat, L"the choice " + m.id + L" needs options");
        if (m.kind == ModuleKind::List && m.fields.empty()) return Fail(eat, L"the list " + m.id + L" needs fields for its items");
        if (!Samples(e, items, &m)) return false;
        *out = std::move(m);
        return true;
    }

    // A module's sample from its `sample` attribute, or a list's from its <item>s, each a field's
    // values by the field's id; then checked as any value the module takes.
    bool Samples(const xml::Element &e, const std::vector<const xml::Element *> &items, FeedModule *m) {
        const size_t eat = starts_[e.line - 1];
        std::wstring why;
        if (m->kind == ModuleKind::List) {
            if (items.empty()) return true;
            if (items.size() > kMaxListSamples) return Fail(eat, L"a list gives at most 20 sample items");
            auto list = std::make_shared<expr::Table>();
            for (const xml::Element *item : items) {
                const size_t iat = starts_[item->line - 1];
                if (!item->children.empty()) return Fail(iat, L"an <item> holds nothing: its fields' samples are its attributes");
                auto fields = std::make_shared<expr::Table>();
                for (const auto &[name, text] : item->attributes) {
                    const FeedModule *f = FindModule(m->fields, name);
                    if (!f) return Fail(iat, L"the list " + m->id + L" has no field " + name);
                    expr::Value v;
                    if (!SampleValue(*f, text, &v)) return Fail(iat, L"the sample of " + name + L" is not a value it takes");
                    fields->fields[name] = std::move(v);
                }
                list->list.push_back(expr::Value::Of(std::move(fields)));
            }
            m->sample = expr::Value::Of(std::move(list));
        } else {
            const std::wstring *text = e.Find(L"sample");
            if (!text) return true;
            if (!SampleValue(*m, *text, &m->sample)) return Fail(eat, L"the sample of " + m->id + L" is not a value it takes");
        }
        if (!IsModuleValue(*m, m->sample, &why)) return Fail(eat, L"the sample of " + m->id + L": " + why);
        return true;
    }

    // `text` as the value of a module of that kind: a toggle's true or false, a number, a place's
    // "lat,lon" or "lat,lon,name", and any other kind's text as it is.
    static bool SampleValue(const FeedModule &m, const std::wstring &text, expr::Value *out) {
        switch (m.kind) {
        case ModuleKind::Number: {
            double n = 0;
            if (!ParseNumber(text, &n)) return false;
            *out = expr::Value::Number(n);
            return true;
        }
        case ModuleKind::Toggle:
            if (text != L"true" && text != L"false") return false;
            *out = expr::Value::Boolean(text == L"true");
            return true;
        case ModuleKind::Place: {
            const size_t a = text.find(L','), b = a == std::wstring::npos ? a : text.find(L',', a + 1);
            double lat = 0, lon = 0;
            if (a == std::wstring::npos || !ParseNumber(text.substr(0, a), &lat) ||
                !ParseNumber(text.substr(a + 1, b == std::wstring::npos ? std::wstring::npos : b - a - 1), &lon))
                return false;
            auto t = std::make_shared<expr::Table>();
            t->fields[L"lat"] = expr::Value::Number(lat);
            t->fields[L"lon"] = expr::Value::Number(lon);
            if (b != std::wstring::npos) t->fields[L"name"] = expr::Value::String(text.substr(b + 1));
            *out = expr::Value::Of(std::move(t));
            return true;
        }
        case ModuleKind::List:
        case ModuleKind::Note: return false;
        default: *out = expr::Value::String(text); return true;
        }
    }

    // <store> or <var>: the keys it declares, each once.
    bool Entries(const xml::Element &section, size_t at, std::vector<Entry> *out) {
        const bool vars = out == &out_->vars;
        const std::wstring name = vars ? L"<var>" : L"<store>";
        if (!section.attributes.empty()) return Fail(at, name + L" has no attributes");
        for (const xml::Element &e : section.children) {
            // A <fetch> in <var>: a variable that holds what it fetches.
            if (vars && e.name == L"fetch") {
                if (!FetchOf(e, starts_[e.line - 1], true)) return false;
                continue;
            }
            Entry entry;
            if (!EntryOf(e, 0, false, &entry)) return false;
            if (FindEntry(*out, entry.id)) return Fail(starts_[e.line - 1], entry.id + L" is declared twice in " + name);
            if (vars && IsReserved(entry.id)) return Fail(starts_[e.line - 1], entry.id + L" is a reserved name: call the variable something else");
            if (out->size() >= (vars ? kMaxVars : kMaxEntries))
                return Fail(starts_[e.line - 1], Format(L"%s declares at most %zu keys", name.c_str(), vars ? kMaxVars : kMaxEntries));
            out->push_back(std::move(entry));
        }
        return true;
    }

    // A value written in an attribute as an entry of `kind` takes it: nil when it is not one.
    static expr::Value Literal(Entry::Kind kind, const std::wstring &raw) {
        if (kind == Entry::Kind::Text) return expr::Value::String(raw);
        if (kind == Entry::Kind::Toggle) return raw == L"true" ? expr::Value::Boolean(true) : raw == L"false" ? expr::Value::Boolean(false) : expr::Value();
        double n = 0;
        return kind == Entry::Kind::Number && ParseNumber(raw, &n) ? expr::Value::Number(n) : expr::Value();
    }

    // One entry: <number>, <text>, <toggle>, <list> or <record>, at `depth` (0 for a key); `item`
    // for the one field without an id that makes a list's items values of its type.
    bool EntryOf(const xml::Element &e, int depth, bool item, Entry *out) {
        const size_t eat = starts_[e.line - 1];
        if (depth > 4) return Fail(eat, L"lists and records nest at most four deep");
        if (e.name == L"number") out->kind = Entry::Kind::Number;
        else if (e.name == L"text") out->kind = Entry::Kind::Text;
        else if (e.name == L"toggle") out->kind = Entry::Kind::Toggle;
        else if (e.name == L"list") out->kind = Entry::Kind::List;
        else if (e.name == L"record") out->kind = Entry::Kind::Record;
        else if (e.name == L"map") out->kind = Entry::Kind::Map;
        else return Fail(eat, L"<" + e.name + L"> is not a kind of value: number, text, toggle, list, record or map");
        if (!OnlyAttributes(e, {L"id", L"default", L"min", L"max"})) return false;
        out->id = Get(e, L"id");
        if (!item && !IsEntryId(out->id))
            return Fail(eat, L"<" + e.name + L"> needs an id: a lowercase letter, then letters, digits and _, 32 at most");
        if (item && !out->id.empty()) return Fail(eat, L"a list's items have one field without an id, or fields that each have one");
        const bool scalar = out->kind == Entry::Kind::Number || out->kind == Entry::Kind::Text || out->kind == Entry::Kind::Toggle;
        if (!scalar && e.Find(L"default")) return Fail(eat, L"a <" + e.name + L"> takes its defaults from <item>s and its fields, not default");
        if (out->kind == Entry::Kind::Number) {
            if ((e.Find(L"min") && !ParseNumber(Get(e, L"min"), &out->min)) || (e.Find(L"max") && !ParseNumber(Get(e, L"max"), &out->max)) ||
                out->min > out->max)
                return Fail(eat, L"the range of " + out->id + L" is two numbers, min no more than max");
        } else if (out->kind == Entry::Kind::Text) {
            if (e.Find(L"min")) return Fail(eat, L"a <text> takes max, its most characters");
            if (!Count(e, L"max", kMaxEntryText, &out->length)) return false;
        } else if (out->kind == Entry::Kind::List || out->kind == Entry::Kind::Map) {
            if (e.Find(L"min")) return Fail(eat, L"a <" + e.name + L"> takes max, its most items");
            if (!Count(e, L"max", kMaxEntryItems, &out->items)) return false;
        } else if (e.Find(L"min") || e.Find(L"max")) {
            return Fail(eat, L"<" + e.name + L"> takes no range");
        }
        if (scalar) {
            if (!e.children.empty()) return Fail(eat, L"<" + e.name + L"> holds nothing");
            if (const std::wstring *d = e.Find(L"default")) {
                out->fallback = Literal(out->kind, *d);
                if (out->fallback.nil() || !IsEntryValue(*out, out->fallback, L"", nullptr))
                    return Fail(eat, L"the default of " + (out->id.empty() ? std::wstring(L"the items") : out->id) + L" is not a value it takes");
            }
            return true;
        }
        // A list or a record: its fields, then a list's default items.
        std::vector<const xml::Element *> items;
        for (const xml::Element &c : e.children) {
            if (c.name == L"item") {
                if (out->kind != Entry::Kind::List) return Fail(starts_[c.line - 1], L"only a <list> has <item>s");
                items.push_back(&c);
                continue;
            }
            Entry field;
            const bool unnamed = (out->kind == Entry::Kind::List || out->kind == Entry::Kind::Map) && !c.Find(L"id");
            if (!EntryOf(c, depth + 1, unnamed, &field)) return false;
            if (!field.id.empty() && FindEntry(out->fields, field.id)) return Fail(starts_[c.line - 1], L"the field " + field.id + L" is declared twice");
            if (out->fields.size() >= kMaxEntryFields) return Fail(starts_[c.line - 1], Format(L"at most %zu fields", kMaxEntryFields));
            out->fields.push_back(std::move(field));
        }
        if (out->fields.empty()) return Fail(eat, L"a <" + e.name + L"> declares its fields");
        const bool values = out->fields.size() == 1 && out->fields[0].id.empty();
        if (!values && std::any_of(out->fields.begin(), out->fields.end(), [](const Entry &f) { return f.id.empty(); }))
            return Fail(eat, L"a list's items have one field without an id, or fields that each have one");
        if (out->kind == Entry::Kind::Record) {
            auto t = std::make_shared<expr::Table>();
            for (const Entry &f : out->fields)
                if (!f.fallback.nil()) t->fields[f.id] = f.fallback;
            out->fallback = expr::Value::Of(t);
            return true;
        }
        if (out->kind == Entry::Kind::Map) {
            if (!items.empty()) return Fail(starts_[items[0]->line - 1], L"a <map> starts empty: it has no <item>s");
            out->fallback = expr::Value::Of(std::make_shared<expr::Table>());
            return true;
        }
        auto list = std::make_shared<expr::Table>();
        for (const xml::Element *it : items) {
            const size_t iat = starts_[it->line - 1];
            if (!it->children.empty()) return Fail(iat, L"an <item> gives its fields as attributes");
            if (values) {
                if (!OnlyAttributes(*it, {L"value"}) || !it->Find(L"value")) return Fail(iat, L"an <item> of these values is <item value=\"...\"/>");
                const expr::Value v = Literal(out->fields[0].kind, Get(*it, L"value"));
                if (v.nil() || !IsEntryValue(out->fields[0], v, L"", nullptr)) return Fail(iat, L"an <item>'s value is not one the list takes");
                list->list.push_back(v);
                continue;
            }
            auto record = std::make_shared<expr::Table>();
            for (const auto &[name, raw] : it->attributes) {
                const Entry *f = FindEntry(out->fields, name);
                if (!f || f->kind == Entry::Kind::List || f->kind == Entry::Kind::Record)
                    return Fail(iat, L"an <item> gives the list's number, text and toggle fields: " + name + L" is not one");
                const expr::Value v = Literal(f->kind, raw);
                if (v.nil() || !IsEntryValue(*f, v, L"", nullptr)) return Fail(iat, L"an <item>'s " + name + L" is not a value it takes");
                record->fields[name] = v;
            }
            list->list.push_back(expr::Value::Of(record));
        }
        if (list->list.size() > out->items) return Fail(eat, L"more <item>s than the list takes");
        out->fallback = expr::Value::Of(list);
        return true;
    }

    bool Feed(const xml::Element &section, size_t at) {
        if (!section.attributes.empty()) return Fail(at, L"<feed> has no attributes");
        for (const xml::Element &e : section.children) {
            FeedModule m;
            if (!Module(e, false, &m)) return false;
            if (!m.id.empty() && FindModule(out_->feed, m.id)) return Fail(starts_[e.line - 1], L"the Feed module " + m.id + L" is declared twice");
            if (out_->feed.size() >= kMaxFeedModules) return Fail(starts_[e.line - 1], L"a component has at most 32 Feed modules");
            out_->feed.push_back(std::move(m));
        }
        return true;
    }

    // <namespace name="..."> with its <action>s and <event>s. Nothing in it is computed; a handler is a
    // reference to a function of the backend.
    bool NamespaceOf(const xml::Element &section, size_t at) {
        if (!OnlyAttributes(section, {L"name"})) return false;
        Namespace &ns = out_->space;
        ns.name = Get(section, L"name");
        if (!IsNamespaceName(ns.name))
            return Fail(at, L"a namespace's name is parts of lowercase letters, digits and '-', each starting with a letter, joined by '.', "
                            L"at most 64 characters (you.today); not \"" + ns.name + L"\"");
        for (const xml::Element &e : section.children) {
            const size_t eat = starts_[e.line - 1];
            std::wstring description;
            if (e.name == L"action") {
                if (!OnlyAttributes(e, {L"name", L"handler", L"description"}, {L"handler"}) || !Description(e, &description)) return false;
                Namespace::Action a;
                a.name = Get(e, L"name");
                a.description = description;
                if (!IsActionName(a.name))
                    return Fail(eat, L"an action's name is a lowercase letter, then lowercase letters, digits and '-' (set-tasks); not \"" + a.name + L"\"");
                if (ns.FindAction(a.name)) return Fail(eat, L"the namespace has two actions called " + a.name);
                std::wstring handler;
                if (!Reference(e, L"handler", &handler) || handler.compare(0, 8, L"Service.") != 0 || !expr::IsName(handler.substr(8)))
                    return Fail(eat, L"an action's handler is a function of the backend: handler={Service.<name>}");
                a.handler = handler.substr(8);
                if (ns.actions.size() >= kMaxActions) return Fail(eat, L"a namespace has at most 16 actions");
                ns.actions.push_back(std::move(a));
            } else if (e.name == L"event") {
                if (!OnlyAttributes(e, {L"name", L"description"}) || !Description(e, &description)) return false;
                Namespace::Event ev;
                ev.name = Get(e, L"name");
                ev.description = description;
                if (!expr::IsName(ev.name) || ev.name.size() > kMaxActionName)
                    return Fail(eat, L"an event's name is a name the backend calls it by, Events.<name>: a letter, then letters, digits and _ "
                                     L"(taskDone); not \"" + ev.name + L"\"");
                if (ns.HasEvent(ev.name)) return Fail(eat, L"the namespace has two events called " + ev.name);
                if (ns.events.size() >= kMaxEvents) return Fail(eat, L"a namespace has at most 16 events");
                ns.events.push_back(std::move(ev));
            } else {
                return FailUnknown(eat, L"<namespace> holds <action>s and <event>s, not <" + e.name + L">");
            }
        }
        if (ns.actions.empty() && ns.events.empty()) return Fail(at, L"<namespace> holds at least one <action> or <event>");
        return true;
    }

    // <signal name="..." handler={fn}/>: a word the backend sends, which the frontend script's function
    // takes.
    bool SignalOf(const xml::Element &e, size_t at) {
        if (!e.children.empty()) return Fail(at, L"a <signal> holds nothing");
        if (!OnlyAttributes(e, {L"name", L"handler"}, {L"handler"})) return false;
        Signal sig;
        sig.name = Get(e, L"name");
        if (!expr::IsName(sig.name) || sig.name.size() > kMaxActionName)
            return Fail(at, L"a signal's name is a name the backend calls it by, Signals.<name>: a letter, then letters, digits and _; not \"" +
                                sig.name + L"\"");
        for (const Signal &o : out_->signals)
            if (o.name == sig.name) return Fail(at, L"two signals are called " + sig.name);
        std::wstring handler;
        if (!Reference(e, L"handler", &handler) || !expr::IsName(handler) || IsReserved(handler))
            return Fail(at, L"a signal's handler is a function of the frontend script: handler={onRefresh}");
        sig.handler = handler;
        if (out_->signals.size() >= kMaxSignals) return Fail(at, L"a component declares at most 32 signals");
        out_->signals.push_back(std::move(sig));
        return true;
    }

    // A namespace's handlers and events are the backend's; a signal goes from the backend to the
    // frontend script.
    bool CheckSignals() {
        if (out_->signals.empty() || (out_->backend && out_->frontend)) return true;
        message_ = L"the signal " + out_->signals.front().name + L" goes from the backend to the frontend script: the component needs both "
                   L"<script lang=\"lua\" context=\"service\"> and <script lang=\"lua\">";
        return false;
    }

    bool CheckNamespace() {
        if (out_->space.name.empty() || out_->backend) return true;
        message_ = L"the namespace " + out_->space.name + L"'s actions and events are its backend's: the component needs "
                   L"<script lang=\"lua\" context=\"service\">";
        return false;
    }

    // The addresses <permissions> declares (netallow.h): each entry's form here; whether a wildcard covers a public
    // suffix is the import's to check (netallow::CheckComponent), with the list of suffixes.
    bool IsHostModule(const std::wstring &id) const {
        const FeedModule *m = FindModule(out_->feed, id);
        return m && m->kind == ModuleKind::Host;
    }

    // <fetch> (alc.h): its form here; what it names of the rest of the file -- settings, Feed modules,
    // the addresses, the other names, its handler's script -- once the whole file is read
    // (CheckSources). `variable`: written in <var>, a variable that holds its result.
    bool FetchOf(const xml::Element &e, size_t at, bool variable) {
        static const wchar_t *const kTypes[] = {L"json", L"text", L"xml", L"rss", L"ics", L"image"};
        Source s;
        const std::wstring type = e.Find(L"type") ? Get(e, L"type") : L"";
        size_t kind = 0;
        while (kind < std::size(kTypes) && type != kTypes[kind]) ++kind;
        if (kind == std::size(kTypes)) return Fail(at, L"a <fetch> says what it fetches: type=\"json\", \"text\", \"xml\", \"rss\", \"ics\" or \"image\"");
        s.kind = (SourceKind)kind;
        bool attributes = false;
        switch (s.kind) {
            case SourceKind::Json:
            case SourceKind::Xml: attributes = OnlyAttributes(e, {L"id", L"type", L"url", L"every", L"handler"}, {L"handler"}); break;
            case SourceKind::Text:
            case SourceKind::Rss: attributes = OnlyAttributes(e, {L"id", L"type", L"url", L"every", L"max", L"handler"}, {L"handler"}); break;
            case SourceKind::Ics: attributes = OnlyAttributes(e, {L"id", L"type", L"url", L"every", L"days", L"max", L"handler"}, {L"handler"}); break;
            case SourceKind::Image: attributes = OnlyAttributes(e, {L"id", L"type", L"url", L"every", L"size", L"handler"}, {L"handler"}); break;
        }
        if (!attributes) return false;
        s.id = Get(e, L"id");
        s.variable = variable;
        if (!IsSettingId(s.id) || !expr::IsName(s.id) || IsReserved(s.id))
            return Fail(at, L"a <fetch> needs an id: a lowercase letter, then lowercase letters, digits and _, 32 at most, and not a "
                            L"reserved name");
        for (const Source &o : out_->sources)
            if (o.id == s.id) return Fail(at, L"two <fetch>es are called " + s.id);
        // What it fetched goes to a function of the frontend script, by its name.
        if (e.Find(L"handler")) {
            if (!Reference(e, L"handler", &s.handler) || !expr::IsName(s.handler) || IsReserved(s.handler))
                return Fail(at, L"a <fetch>'s handler is a function of the frontend script: handler={onWeather}");
        }
        s.url = Get(e, L"url");
        std::wstring why;
        if (s.url.empty() || s.url.size() > netallow::kMaxEntryText) return Fail(at, L"<fetch> needs a url of at most 512 characters");
        if (!ParseParts(s.url, &s.address, &why)) return Fail(at, L"<fetch url>: " + why);
        if (e.Find(L"every") && (!ParseEvery(Get(e, L"every"), &s.every) || s.every < kShortestEvery || s.every > kLongestEvery))
            return Fail(at, L"every is how often to fetch, from 5m to 7d: a whole number and s, m, h or d (30m, 2h)");
        auto whole = [&](const wchar_t *name, long long lo, long long hi, long long *v) {
            if (!e.Find(name)) return true;
            long long n = 0;
            if (!ParseInt(Get(e, name), &n) || n < lo || n > hi) return Fail(at, Format(L"%s is a whole number from %lld to %lld", name, lo, hi));
            *v = n;
            return true;
        };
        long long n = 0;
        if (s.kind == SourceKind::Text) {
            n = 65536;
            if (!whole(L"max", 1, 65536, &n)) return false;
            s.chars = (size_t)n;
        } else if (s.kind == SourceKind::Rss) {
            n = 20;
            if (!whole(L"max", 1, 100, &n)) return false;
            s.items = (size_t)n;
        } else if (s.kind == SourceKind::Ics) {
            n = 50;
            if (!whole(L"max", 1, 200, &n)) return false;
            s.items = (size_t)n;
            n = 7;
            if (!whole(L"days", 1, 62, &n)) return false;
            s.days = (int)n;
        } else if (s.kind == SourceKind::Image) {
            n = kDefaultPictureSide;
            if (!whole(L"size", 16, kMaxPictureSide, &n)) return false;
            s.size = (int)n;
        }
        for (const xml::Element &f : e.children) {
            const size_t fat = starts_[f.line - 1];
            if (f.name != L"header") return Fail(fat, L"<fetch> holds <header>s alone, not <" + f.name + L">");
            if (!OnlyAttributes(f, {L"name", L"value"})) return false;
            const std::wstring header = Get(f, L"name");
            std::vector<SourcePart> value;
            if (header.empty() || header.size() > 64 ||
                std::any_of(header.begin(), header.end(), [](wchar_t c) { return !(std::iswalnum(c) && c < 0x80) && !wcschr(L"!#$%&'*+-.^_`|~", c); }))
                return Fail(fat, L"<header> needs a name of letters, digits and !#$%&'*+-.^_`|~");
            if (ForbiddenHeader(header)) return Fail(fat, L"the header " + header + L" is AnimeLogon's to send");
            if (Get(f, L"value").size() > 2048 || !ParseParts(Get(f, L"value"), &value, &why))
                return Fail(fat, L"<header value>: " + (why.empty() ? std::wstring(L"at most 2048 characters") : why));
            if (s.headers.size() >= kMaxSourceHeaders) return Fail(fat, L"a <fetch> sends at most 8 headers");
            s.headers.emplace_back(header, std::move(value));
        }
        if (out_->sources.size() >= kMaxSources) return Fail(at, L"a component has at most 16 <fetch>es");
        out_->sources.push_back(std::move(s));
        return true;
    }

    // Where what each <fetch> fetches goes: to its handler, a function of the frontend script; to its
    // variable, written in <var>; or, with neither, to the backend script (Fetch.<id>.of). A fetch
    // nothing reads is refused rather than made for nothing.
    bool CheckSourceReaders() {
        for (const Source &s : out_->sources) {
            const std::wstring said = L"<fetch id=\"" + s.id + L"\">: ";
            if (!s.handler.empty() && !out_->frontend)
                return message_ = said + L"its handler " + s.handler + L" is a function of the frontend script: the component needs "
                                         L"<script lang=\"lua\">", false;
            if (s.handler.empty() && !s.variable && !out_->backend)
                return message_ = said + L"nothing reads what it fetches: give it handler={fn}, a function of the frontend script, "
                                         L"or write it in <var> to read it as " + s.id, false;
        }
        return true;
    }

    // What each <fetch> names: settings and Feed modules that are there and that an address can take,
    // its id free, its address one <permissions> declares.
    bool CheckSources() {
        for (Source &s : out_->sources) {
            const std::wstring said = L"<fetch id=\"" + s.id + L"\">: ";
            // Its id is its own: in the store block, beside the Feed's modules and the Store's keys,
            // and beside the placement's variables, which one in <var> is.
            if (FindModule(out_->feed, s.id)) return message_ = said + L"the Feed has a module " + s.id + L" too; give one another id", false;
            if (FindEntry(out_->store, s.id)) return message_ = said + L"<store> has a key " + s.id + L" too; give one another id", false;
            if (FindEntry(out_->vars, s.id)) return message_ = said + L"<var> has a variable " + s.id + L" too; give one another id", false;
            auto check = [&](std::vector<SourcePart> &parts, bool address) {
                for (size_t i = 0; i < parts.size(); ++i) {
                    SourcePart &p = parts[i];
                    if (p.kind == SourcePart::Kind::Text) continue;
                    const std::wstring name = PartName(p);
                    if (p.kind == SourcePart::Kind::Setting) {
                        const Setting *setting = out_->FindSetting(p.text);
                        if (!setting) return message_ = said + L"{" + name + L"} names no setting", false;
                        // A picture the person chose stays on their computer: not even its id leaves.
                        if (setting->kind == SettingKind::Picture) return message_ = said + L"{" + name + L"} is a picture, which no fetch is given", false;
                        const bool place = setting->kind == SettingKind::Place;
                        if (place ? !(p.field == L"lat" || p.field == L"lon" || p.field == L"id") : !p.field.empty())
                            return message_ = said + (place ? L"a place is put in as {Settings." + p.text + L".lat}, .lon or .id"
                                                            : L"{" + name + L"}: only a place has fields"),
                                   false;
                        continue;
                    }
                    const FeedModule *m = FindModule(out_->feed, p.text);
                    if (p.kind == SourcePart::Kind::Secret) {
                        if (!m || m->kind != ModuleKind::Secret) return message_ = said + L"{" + name + L"} names no <secret> module of the Feed", false;
                        continue;
                    }
                    if (!m) return message_ = said + L"{" + name + L"} names no module of the Feed", false;
                    if (m->kind == ModuleKind::Host) {
                        if (!address || i != 0 || !p.field.empty())
                            return message_ = said + L"a <host> module's address starts the url: url=\"{Feed." + p.text + L"}/path\"", false;
                        p.origin = true;
                        continue;
                    }
                    const bool place = m->kind == ModuleKind::Place;
                    const bool plain = m->kind == ModuleKind::Text || m->kind == ModuleKind::Number || m->kind == ModuleKind::Toggle ||
                                       m->kind == ModuleKind::Choice || m->kind == ModuleKind::Date || m->kind == ModuleKind::Time;
                    if (!place && !plain) return message_ = said + L"{" + name + L"}: a list, a status, a note or a secret is not put into an address", false;
                    if (place ? !(p.field == L"lat" || p.field == L"lon" || p.field == L"name") : !p.field.empty())
                        return message_ = said + (place ? L"a place is put in as {Feed." + p.text + L".lat}, .lon or .name"
                                                        : L"{" + name + L"}: only a place has fields"),
                               false;
                }
                return true;
            };
            if (!check(s.address, true)) return false;
            for (auto &h : s.headers)
                if (!check(h.second, false)) return false;
            // The address: a secret alone, a Feed address and a path, or a written address on the list.
            if (s.address.size() == 1 && s.address[0].kind == SourcePart::Kind::Secret) continue;
            if (!s.address.empty() && s.address[0].origin) {
                if (s.address.size() > 1 && (s.address[1].kind != SourcePart::Kind::Text || s.address[1].text[0] != L'/')) {
                    message_ = said + L"after {Feed." + s.address[0].text + L"} comes a path, starting with /";
                    return false;
                }
                if (std::none_of(out_->network.begin(), out_->network.end(), [&](const Allow &a) { return a.module == s.address[0].text; })) {
                    message_ = said + L"its address is the Feed's " + s.address[0].text + L", which <permissions> does not declare: <http host={Feed." +
                               s.address[0].text + L"} description=\"...\"/>";
                    return false;
                }
                continue;
            }
            // Written out: its scheme and host are words, with nothing put into them.
            const std::wstring first = s.address.empty() || s.address[0].kind != SourcePart::Kind::Text ? L"" : s.address[0].text;
            const size_t scheme = first.find(L"://");
            const bool web = first.rfind(L"https://", 0) == 0 || first.rfind(L"http://", 0) == 0;
            if (!web || (s.address.size() > 1 && first.find_first_of(L"/?#", scheme + 3) == std::wstring::npos)) {
                message_ = said + L"its url starts with http:// or https:// and a host written out, a Feed <host> module ({Feed.<id>}/path) or is "
                                  L"a Feed secret alone ({Secret.<id>})";
                return false;
            }
            std::wstring sample;
            for (const SourcePart &p : s.address) sample += p.kind == SourcePart::Kind::Text ? p.text : L"x";
            netallow::Url url;
            std::wstring why;
            if (!netallow::ParseUrl(sample, &url, &why)) {
                message_ = said + L"its url " + s.url + L" is not an address: " + why;
                return false;
            }
            bool listed = false;
            for (const Allow &a : out_->network) {
                netallow::Pattern pattern;
                if (!a.url.empty() && netallow::ParsePattern(a.url, &pattern) && netallow::Matches(pattern, url)) listed = true;
            }
            if (!listed) {
                message_ = said + L"its url " + s.url + L" is not an address the component declares: add <http url=\"...\" description=\"...\"/> to <permissions>";
                return false;
            }
        }
        return true;
    }

    // --- the file's top level and its markup -----------------------------------------------

    bool Section(const std::wstring &name, size_t at) {
        if (name != L"meta" && !metaSeen_) return Fail(at, L"the file must start with <meta format=\"2\" name=\"...\"/>");
        if (name == L"script") return ReadScript(at);
        if (name == L"style") return ReadStyle(at);
        if (name == L"strings") return ReadStrings(at);
        xml::Element e;
        if (!Plain(&e, 0)) return false;
        if (name == L"meta") return Meta(e, at);
        seenOther_ = true;
        const bool repeats = name == L"permissions" || name == L"fetch" || name == L"signal";
        if (!repeats && !sections_.insert(name).second) return Fail(at, L"<" + name + L"> is written twice");
        if (name == L"settings") return Settings(e, at);
        if (name == L"feed") return Feed(e, at);
        if (name == L"store" || name == L"var") return Entries(e, at, name == L"store" ? &out_->store : &out_->vars);
        if (name == L"permissions") return PermissionsOf(e, at);
        if (name == L"namespace") return NamespaceOf(e, at);
        if (name == L"signal") return SignalOf(e, at);
        if (name == L"channel")
            return Fail(at, L"what other programs may call is declared in <namespace name=\"...\">, with an <action> or an <event> "
                            L"for each thing");
        if (name == L"reflection")
            return Fail(at, L"a reflection is a ready-made group: write <reflection .../> in <settings> (in its <properties>, as a rule) "
                            L"and name it in a panel's extend=\"reflection\"");
        if (name == L"fetch") return FetchOf(e, at, false);
        if (name == L"sources")
            return Fail(at, L"what a component fetches is written <fetch id=\"...\" type=\"json\" url=\"...\"/>, each on its own");
        // Written as they were before <permissions>.
        if (name == L"network") return Fail(at, L"addresses are declared in <permissions>: <http url=\"...\" description=\"...\"/>");
        if (name == L"keys") return Fail(at, L"keys are declared in <permissions>: <keys key=\"space\" action={...} description=\"...\"/>");
        return Fail(at, L"what the frontend script may do is declared in <permissions>: <system allow=\"...\"/>, <media allow=\"...\"/>");
    }

    // A permission's description: what the author says it is for, which the install confirmation shows.
    bool Description(const xml::Element &e, std::wstring *out) {
        *out = Get(e, L"description");
        if (out->empty() || out->size() > kMaxDescription || HasControl(*out))
            return Fail(starts_[e.line - 1], L"<" + e.name + L"> needs a description of at most 200 characters saying what it is for");
        return true;
    }

    // The words of an allow, apart by spaces, each one of `words` and once.
    bool AllowWords(const xml::Element &e, std::initializer_list<const wchar_t *> words, std::vector<std::wstring> *out) {
        const size_t eat = starts_[e.line - 1];
        const std::wstring allow = Get(e, L"allow");
        size_t i = 0;
        while (i < allow.size()) {
            while (i < allow.size() && IsSpace(allow[i])) ++i;
            const size_t start = i;
            while (i < allow.size() && !IsSpace(allow[i])) ++i;
            if (start == i) break;
            const std::wstring word = allow.substr(start, i - start);
            if (std::none_of(words.begin(), words.end(), [&](const wchar_t *w) { return word == w; })) {
                std::wstring list;
                for (const wchar_t *w : words) list += (list.empty() ? L"" : L", ") + std::wstring(w);
                return Fail(eat, L"<" + e.name + L" allow> takes " + list + L", not " + word);
            }
            if (std::find(out->begin(), out->end(), word) != out->end()) return Fail(eat, L"<" + e.name + L" allow> says " + word + L" twice");
            out->push_back(word);
        }
        if (out->empty()) return Fail(eat, L"<" + e.name + L" allow> names at least one");
        return true;
    }

    // <permissions>: what the component may do beyond showing things, each with what it is for. It may
    // be written more than once; nothing in it is computed, and a key's action is a reference.
    bool PermissionsOf(const xml::Element &section, size_t at) {
        if (!section.attributes.empty()) return Fail(at, L"<permissions> has no attributes");
        Permissions &p = out_->permissions;
        for (const xml::Element &e : section.children) {
            const size_t eat = starts_[e.line - 1];
            std::wstring description;
            if (e.name == L"http" || e.name == L"websocket") {
                if (!OnlyAttributes(e, {L"url", L"host", L"description"}, {L"host"}) || !Description(e, &description)) return false;
                if (!e.Find(L"url") == !e.Find(L"host")) return Fail(eat, L"<" + e.name + L"> has a url or a host");
                Allow a;
                a.label = description;
                a.socket = e.name == L"websocket";
                if (e.Find(L"url")) {
                    a.url = Get(e, L"url");
                    netallow::Pattern pattern;
                    std::wstring why;
                    if (!netallow::ParsePattern(a.url, &pattern, &why)) return Fail(eat, L"<" + e.name + L" url=\"" + a.url + L"\">: " + why);
                    if (netallow::IsWeb(pattern.scheme) == a.socket)
                        return Fail(eat, a.socket ? L"a <websocket> url starts wss:// or ws://" : L"an <http> url starts https:// or http://");
                    for (const Allow &b : out_->network)
                        if (b.url == a.url) return Fail(eat, L"the address " + a.url + L" is declared twice");
                } else {
                    std::wstring host;
                    if (!Reference(e, L"host", &host) || host.compare(0, 5, L"Feed.") != 0 || !IsSettingId(host.substr(5)))
                        return Fail(eat, L"<" + e.name + L" host> names a <host> module of the Feed: host={Feed.<id>}");
                    a.module = host.substr(5);
                    for (const Allow &b : out_->network)
                        if (b.module == a.module && b.socket == a.socket) return Fail(eat, L"the address Feed." + a.module + L" is declared twice");
                }
                if (out_->network.size() >= netallow::kMaxEntries) return Fail(eat, L"a component declares at most 32 addresses");
                out_->network.push_back(std::move(a));
            } else if (e.name == L"keys") {
                if (!OnlyAttributes(e, {L"key", L"action", L"description"}, {L"action"}) || !Description(e, &description)) return false;
                KeyTake take;
                take.key = Get(e, L"key");
                take.description = description;
                if (take.key == L"esc" || take.key == L"escape" || take.key == L"f11" || take.key == L"fn")
                    return Fail(eat, L"Esc, F11 and Fn always wake the lock screen: a component cannot take them");
                take.code = KeyCode(take.key);
                if (!take.code)
                    return Fail(eat, L"<keys key> names a key: a to z, 0 to 9, space, enter, tab, backspace, delete, insert, home, end, "
                                     L"pageup, pagedown, up, down, left, right, or f1 to f24; not " + take.key);
                std::wstring action;
                if (!Reference(e, L"action", &action)) return Fail(eat, L"<keys action> calls something: action={Component.nextPage()}, {turn(1)} or {Service.next()}");
                expr::Expression call;
                std::wstring why;
                if (!expr::Compile(action, expr::Mode::Action, &call, &why)) return Fail(eat, L"<keys action>: " + why);
                if (!call.paths().empty()) return Fail(eat, L"<keys action> gives its arguments written out, not computed");
                struct Empty : expr::Scope {
                    bool Lookup(std::wstring_view, expr::Value *) const override { return false; }
                } none;
                if (!expr::Arguments(call, none, &take.args)) return Fail(eat, L"<keys action> gives its arguments written out, not computed");
                const std::wstring &callee = call.callee();
                if (IsMethod(callee)) {
                    if (!MethodAction(callee, take.args, out_->pages, &take.action))
                        return Fail(eat, L"<keys action>: " + callee + L" takes " + (MethodArgs(callee) ? L"one value it can carry out" : L"no arguments"));
                } else if (callee.compare(0, 8, L"Service.") == 0 && expr::IsName(callee.substr(8))) {
                    take.function = callee.substr(8);
                } else if (expr::IsName(callee) && !IsReserved(callee)) {
                    take.function = callee;
                    take.script = true;
                } else {
                    return Fail(eat, L"<keys action> calls a built-in method, a function of the frontend script or Service.<name>, not " + callee);
                }
                for (const KeyTake &k : out_->keys)
                    if (k.code == take.code) return Fail(eat, L"the key " + take.key + L" is taken twice");
                if (out_->keys.size() >= kMaxKeys) return Fail(eat, L"a component takes at most 8 keys");
                keysAt_.push_back(eat);
                keyCallees_.push_back(callee);
                out_->keys.push_back(std::move(take));
            } else if (e.name == L"system" || e.name == L"media" || e.name == L"notifications" || e.name == L"calendar" ||
                       e.name == L"focus" || e.name == L"user") {
                if (!OnlyAttributes(e, {L"allow", L"description"}) || !Description(e, &description)) return false;
                if (p.descriptions.count(e.name)) return Fail(eat, L"<" + e.name + L"> is declared twice");
                std::vector<std::wstring> words;
                if (e.name == L"system") {
                    if (!AllowWords(e, {L"volume", L"brightness"}, &words)) return false;
                    for (const std::wstring &w : words) (w == L"volume" ? p.volume : p.brightness) = true;
                } else if (e.name == L"media") {
                    if (!AllowWords(e, {L"read", L"cover", L"play", L"pause", L"toggle", L"next", L"previous", L"seek", L"progress"}, &words)) return false;
                    p.media = words;
                } else if (e.name == L"user") {
                    if (!AllowWords(e, {L"picture"}, &words)) return false;
                    p.picture = true;
                } else {
                    if (!AllowWords(e, {L"read"}, &words)) return false;
                    (e.name == L"notifications" ? p.notifications : e.name == L"calendar" ? p.calendar : p.focus) = true;
                }
                p.descriptions[e.name] = description;
            } else {
                return FailUnknown(eat, L"<permissions> holds <http>, <websocket>, <keys>, <system>, <media>, <notifications>, <calendar>, "
                                 L"<focus> and <user>, not <" + e.name + L">");
            }
        }
        return true;
    }

    // <reflection edge="bottom" opacity="0.4" .../>: the component's reflection (skin::Reflection),
    // which the person may change on the theme page. Its values are written out, not computed.

    bool ReadScript(size_t at) {
        seenOther_ = true;
        pos_ += 7;  // "<script"
        std::wstring lang, context;
        while (true) {
            SkipSpace();
            if (At(L">")) {
                ++pos_;
                break;
            }
            std::wstring name;
            if (!ReadName(&name, false)) return false;
            SkipSpace();
            if (!At(L"=")) return Fail(pos_, L"the attribute " + name + L" needs a value");
            ++pos_;
            SkipSpace();
            if (pos_ >= text_.size() || text_[pos_] != L'"') return Fail(pos_, L"an attribute value must be quoted");
            const size_t end = text_.find(L'"', pos_ + 1);
            if (end == std::wstring::npos) return Fail(pos_, L"an attribute value is not closed");
            const std::wstring value = text_.substr(pos_ + 1, end - pos_ - 1);
            pos_ = end + 1;
            if (name == L"lang") lang = value;
            else if (name == L"context") context = value;
            else return FailUnknown(at, L"<script> has no attribute " + name);
        }
        if (lang != L"lua") return Fail(at, L"a script is written lang=\"lua\"");
        if (!context.empty() && context != L"service") return Fail(at, L"a script's context is \"service\" or none");
        const size_t end = text_.find(L"</script>", pos_);
        if (end == std::wstring::npos) return Fail(at, L"<script> is not closed");
        Script script;
        script.source = text_.substr(pos_, end - pos_);
        Origin(pos_, &script.file, &script.line);
        pos_ = end + 9;
        std::optional<Script> &slot = context.empty() ? out_->frontend : out_->backend;
        if (slot) return Fail(at, context.empty() ? L"a component has one frontend script" : L"a component has one backend script");
        slot = std::move(script);
        return true;
    }

    // Words collected for one Text node.
    struct Words {
        std::vector<std::wstring> texts{L""};
        std::vector<int> expressions;
        size_t at = 0;
        bool any = false;
    };

    bool Flush(Words *words, std::vector<Node> *out, bool inText) {
        if (!words->any) return true;
        Node node;
        node.kind = Node::Kind::Text;
        node.line = LineAt(words->at);
        bool blank = words->expressions.empty();
        // Words are kept as written, white space and all: the layout treats it as the element's
        // white-space says. Spaces alone between elements matter only where words may be.
        for (const std::wstring &piece : words->texts)
            for (wchar_t c : piece)
                if (!IsSpace(c)) blank = false;
        node.texts = std::move(words->texts);
        node.expressions = std::move(words->expressions);
        *words = Words();
        if (!inText) {
            if (blank) return true;
            return Fail(starts_[node.line - 1], L"words go inside an element, such as a <div> or a <span>");
        }
        out->push_back(std::move(node));
        return true;
    }

    bool Children(std::vector<Node> *out, const std::wstring &parent, bool inText, int depth, Stop *stop) {
        if (depth > kMaxDepth) return Fail(pos_, L"the markup nests too deeply");
        Words words;
        while (pos_ < text_.size()) {
            if (At(L"<!--")) {
                if (!SkipComment()) return false;
                continue;
            }
            if (At(L"</")) {
                if (!Flush(&words, out, inText)) return false;
                stop->kind = Stop::Kind::Close;
                stop->at = pos_;
                pos_ += 2;
                if (!ReadName(&stop->text, false)) return false;
                SkipSpace();
                if (!At(L">")) return Fail(pos_, L"'>' is expected");
                ++pos_;
                return true;
            }
            if (AtImport()) {
                if (!metaSeen_) return Fail(pos_, L"the file must start with <meta format=\"2\" name=\"...\"/>");
                if (!Import(pos_, parent, inText, depth, false)) return false;
                continue;
            }
            if (text_[pos_] == L'<') {
                if (!Flush(&words, out, inText)) return false;
                const size_t at = pos_;
                ++pos_;
                std::wstring name;
                if (!ReadName(&name, false)) return false;
                pos_ = at;
                static const wchar_t *const kSections[] = {L"meta",    L"settings", L"feed",   L"network",    L"channel",
                                                           L"sources", L"keys",     L"script", L"reflection", L"actions",
                                                           L"store",   L"var",      L"permissions", L"fetch", L"namespace",
                                                           L"signal",  L"style",    L"strings"};
                if (OneOf(name, kSections)) {
                    if (!parent.empty() || depth > 0 || inText) return Fail(at, L"<" + name + L"> belongs at the top of the file");
                    if (!Section(name, at)) return false;
                    continue;
                }
                if (!metaSeen_) return Fail(at, L"the file must start with <meta format=\"2\" name=\"...\"/>");
                seenOther_ = true;
                if (!ReadElement(out, parent, depth)) return false;
                continue;
            }
            if (text_[pos_] == L'{') {
                const size_t open = pos_;
                size_t close;
                if (!FindClose(open, &close)) return false;
                const std::wstring inner = text_.substr(open + 1, close - open - 1);
                const wchar_t first = inner.empty() ? L'\0' : inner[0];
                if (first == L':' || first == L'/') {
                    if (!Flush(&words, out, inText)) return false;
                    stop->kind = Stop::Kind::Delimiter;
                    stop->text = std::wstring(Trim(inner));
                    stop->at = open;
                    pos_ = close + 1;
                    return true;
                }
                if (!metaSeen_) return Fail(open, L"the file must start with <meta format=\"2\" name=\"...\"/>");
                seenOther_ = true;
                pos_ = close + 1;
                if (first == L'#' || first == L'@') {
                    if (!Flush(&words, out, inText)) return false;
                    if (!Block(inner, open, out, parent, inText, depth)) return false;
                    continue;
                }
                if (!words.any) words.at = open;
                words.any = true;
                const int e = AddExpression(inner, expr::Mode::Value, open);
                if (e < 0) return false;
                words.expressions.push_back(e);
                words.texts.emplace_back();
                continue;
            }
            const size_t start = pos_;
            while (pos_ < text_.size() && text_[pos_] != L'<' && text_[pos_] != L'{') ++pos_;
            if (!words.any) words.at = start;
            words.any = true;
            if (!Decode(start, pos_, &words.texts.back())) return false;
        }
        if (!Flush(&words, out, inText)) return false;
        stop->kind = Stop::Kind::End;
        stop->at = pos_;
        return true;
    }

    bool Block(const std::wstring &inner, size_t at, std::vector<Node> *out, const std::wstring &parent, bool inText, int depth) {
        auto keyword = [&](const wchar_t *word) {
            const size_t n = wcslen(word);
            return inner.compare(0, n, word) == 0 && (inner.size() == n || IsSpace(inner[n]));
        };
        if (++nodes_ > kMaxNodes) return Fail(at, L"the markup is too large");
        Node node;
        node.line = LineAt(at);
        if (keyword(L"#if")) {
            node.kind = Node::Kind::If;
            std::wstring condition(Trim(inner.substr(3)));
            while (true) {
                const int c = AddExpression(condition, expr::Mode::Value, at);
                if (c < 0) return false;
                node.conditions.push_back(c);
                node.branches.emplace_back();
                Stop stop;
                if (!Children(&node.branches.back(), parent, inText, depth + 1, &stop)) return false;
                if (stop.kind != Stop::Kind::Delimiter) return Unclosed(stop, at, L"{#if}", L"{/if}");
                if (stop.text.compare(0, 8, L":else if") == 0 && stop.text.size() > 8 && IsSpace(stop.text[8])) {
                    condition = std::wstring(Trim(stop.text.substr(8)));
                    at = stop.at;
                    continue;
                }
                if (stop.text == L":else") {
                    Stop end;
                    if (!Children(&node.otherwise, parent, inText, depth + 1, &end)) return false;
                    if (!(end.kind == Stop::Kind::Delimiter && end.text == L"/if")) return Unclosed(end, at, L"{#if}", L"{/if}");
                    break;
                }
                if (stop.text == L"/if") break;
                return Fail(stop.at, L"{" + stop.text + L"} does not belong in {#if}");
            }
        } else if (keyword(L"#each")) {
            node.kind = Node::Kind::Each;
            const std::wstring header(Trim(inner.substr(5)));
            // The last " as " outside strings splits the list from the names.
            size_t split = std::wstring::npos;
            wchar_t quote = 0;
            for (size_t i = 0; i + 4 <= header.size(); ++i) {
                const wchar_t c = header[i];
                if (quote) {
                    if (c == L'\\') ++i;
                    else if (c == quote) quote = 0;
                    continue;
                }
                if (c == L'"' || c == L'\'') quote = c;
                else if (i > 0 && IsSpace(header[i - 1]) && header.compare(i, 2, L"as") == 0 && i + 2 < header.size() && IsSpace(header[i + 2]))
                    split = i;
            }
            if (split == std::wstring::npos) return Fail(at, L"{#each list as item} names the item");
            const std::wstring list(Trim(header.substr(0, split)));
            const std::wstring names(Trim(header.substr(split + 2)));
            const size_t comma = names.find(L',');
            node.item = std::wstring(Trim(names.substr(0, comma)));
            if (comma != std::wstring::npos) node.index = std::wstring(Trim(names.substr(comma + 1)));
            if (!expr::IsName(node.item) || (comma != std::wstring::npos && !expr::IsName(node.index)) || node.item == node.index)
                return Fail(at, L"{#each list as item, index} takes names");
            node.expression = AddExpression(list, expr::Mode::Value, at);
            if (node.expression < 0) return false;
            Stop stop;
            if (!Children(&node.children, parent, inText, depth + 1, &stop)) return false;
            if (stop.kind == Stop::Kind::Delimiter && stop.text == L":else") {
                if (!Children(&node.otherwise, parent, inText, depth + 1, &stop)) return false;
            }
            if (!(stop.kind == Stop::Kind::Delimiter && stop.text == L"/each")) return Unclosed(stop, at, L"{#each}", L"{/each}");
        } else if (keyword(L"#key")) {
            node.kind = Node::Kind::Key;
            const std::wstring value(Trim(inner.substr(4)));
            if (value.empty()) return Fail(at, L"{#key value} names the value whose changes make what it holds new");
            node.expression = AddExpression(value, expr::Mode::Value, at);
            if (node.expression < 0) return false;
            Stop stop;
            if (!Children(&node.children, parent, inText, depth + 1, &stop)) return false;
            if (stop.kind == Stop::Kind::Delimiter && stop.text.compare(0, 1, L":") == 0)
                return Fail(stop.at, L"{" + stop.text + L"} does not belong in {#key}");
            if (!(stop.kind == Stop::Kind::Delimiter && stop.text == L"/key")) return Unclosed(stop, at, L"{#key}", L"{/key}");
        } else if (keyword(L"@const")) {
            node.kind = Node::Kind::Const;
            const std::wstring rest(Trim(inner.substr(6)));
            size_t eq = std::wstring::npos;
            for (size_t i = 0; i < rest.size(); ++i) {
                if (rest[i] != L'=') continue;
                const bool compare = (i + 1 < rest.size() && rest[i + 1] == L'=') || (i > 0 && wcschr(L"=~<>", rest[i - 1]));
                if (!compare) {
                    eq = i;
                    break;
                }
            }
            if (eq == std::wstring::npos) return Fail(at, L"{@const name = value}");
            node.item = std::wstring(Trim(rest.substr(0, eq)));
            if (!expr::IsName(node.item)) return Fail(at, L"{@const} needs a name");
            node.expression = AddExpression(std::wstring(Trim(rest.substr(eq + 1))), expr::Mode::Value, at);
            if (node.expression < 0) return false;
        } else {
            return FailUnknown(at, L"unknown block {" + inner.substr(0, inner.find_first_of(L" \t\r\n")) + L"}");
        }
        out->push_back(std::move(node));
        return true;
    }

    bool ReadValue(size_t at, Attribute *attribute, expr::Mode mode) {
        if (text_[pos_] == L'{') {
            size_t close;
            if (!FindClose(pos_, &close)) return false;
            attribute->kind = Attribute::Kind::Expression;
            attribute->expression = AddExpression(text_.substr(pos_ + 1, close - pos_ - 1), mode, pos_);
            pos_ = close + 1;
            return attribute->expression >= 0;
        }
        if (text_[pos_] != L'"' && text_[pos_] != L'\'') return Fail(pos_, L"an attribute value is quoted or in {braces}");
        const wchar_t quote = text_[pos_++];
        std::vector<std::wstring> texts{L""};
        std::vector<int> expressions;
        while (true) {
            if (pos_ >= text_.size()) return Fail(at, L"an attribute value is not closed");
            const wchar_t c = text_[pos_];
            if (c == quote) {
                ++pos_;
                break;
            }
            if (c == L'{') {
                size_t close;
                if (!FindClose(pos_, &close)) return false;
                const int e = AddExpression(text_.substr(pos_ + 1, close - pos_ - 1), mode, pos_);
                if (e < 0) return false;
                expressions.push_back(e);
                texts.emplace_back();
                pos_ = close + 1;
                continue;
            }
            const size_t start = pos_;
            while (pos_ < text_.size() && text_[pos_] != quote && text_[pos_] != L'{') ++pos_;
            if (!Decode(start, pos_, &texts.back())) return false;
        }
        if (expressions.empty()) {
            attribute->kind = Attribute::Kind::Literal;
            attribute->literal = texts[0];
        } else if (expressions.size() == 1 && texts[0].empty() && texts[1].empty()) {
            attribute->kind = Attribute::Kind::Expression;  // "{x}" is the same as {x}
            attribute->expression = expressions[0];
        } else {
            if (mode == expr::Mode::Action) return Fail(at, L"an event handler is one call in {braces}");
            attribute->kind = Attribute::Kind::Template;
            attribute->texts = std::move(texts);
            attribute->expressions = std::move(expressions);
        }
        return true;
    }

    bool ReadElement(std::vector<Node> *out, const std::wstring &parent, int depth) {
        const size_t at = pos_;
        if (++nodes_ > kMaxNodes) return Fail(at, L"the markup is too large");
        ++pos_;
        Node node;
        node.kind = Node::Kind::Element;
        node.line = LineAt(at);
        if (!ReadName(&node.name, false)) return false;
        if (!OneOf(node.name, kHtml)) {
            if (const wchar_t *hint = OldElementHint(node.name)) return Fail(at, hint);
            return FailUnknown(at, L"unknown element <" + node.name + L">");
        }
        std::wstring why;
        if (!HtmlHolds(parent, node.name, buttonDepth_ > 0, &why)) {
            if (node.name == L"line" && ModelOf(parent) != Model::Svg && !parent.empty()) return Fail(at, OldElementHint(L"line"));
            return Fail(at, why);
        }
        bool closed = false;
        std::set<std::wstring> seen;
        while (true) {
            SkipSpace();
            if (pos_ >= text_.size()) return Fail(at, L"<" + node.name + L" is not closed");
            if (At(L"/>")) {
                pos_ += 2;
                closed = true;
                break;
            }
            if (At(L">")) {
                ++pos_;
                break;
            }
            const size_t attributeAt = pos_;
            std::wstring name;
            if (!ReadName(&name, true)) return false;
            if (!seen.insert(name).second) return Fail(attributeAt, L"the attribute " + name + L" is written twice");
            const size_t colon = name.find(L':');
            Directive directive;
            bool isDirective = false;
            if (colon != std::wstring::npos) {
                static const struct {
                    const wchar_t *prefix;
                    Directive::Kind kind;
                } kDirectives[] = {{L"on", Directive::Kind::On},         {L"bind", Directive::Kind::Bind},
                                   {L"hover", Directive::Kind::Hover},   {L"pressed", Directive::Kind::Pressed},
                                   {L"pending", Directive::Kind::Pending}, {L"transition", Directive::Kind::Transition},
                                   {L"in", Directive::Kind::In},         {L"out", Directive::Kind::Out},
                                   {L"class", Directive::Kind::Class},   {L"style", Directive::Kind::Style},
                                   {L"extend", Directive::Kind::Extend}};
                const std::wstring prefix = name.substr(0, colon);
                bool known = false;
                for (const auto &d : kDirectives)
                    if (prefix == d.prefix) directive.kind = d.kind, known = true;
                if (!known) return FailUnknown(attributeAt, L"unknown directive " + prefix + L":");
                isDirective = true;
            }
            Attribute attribute;
            attribute.name = isDirective ? name.substr(colon + 1) : name;
            SkipSpace();
            if (At(L"=")) {
                ++pos_;
                SkipSpace();
                const expr::Mode mode = isDirective && directive.kind == Directive::Kind::On ? expr::Mode::Action : expr::Mode::Value;
                if (!ReadValue(attributeAt, &attribute, mode)) return false;
                directive.hasValue = true;
            } else {
                attribute.kind = Attribute::Kind::Literal;
                attribute.literal = L"true";
            }
            if (isDirective) {
                if (directive.kind == Directive::Kind::On && !directive.hasValue) return Fail(attributeAt, L"on:" + attribute.name + L" needs a handler");
                if (directive.kind == Directive::Kind::Bind && attribute.kind != Attribute::Kind::Expression)
                    return Fail(attributeAt, L"bind:" + attribute.name + L" binds to {a value}");
                const bool transition = directive.kind == Directive::Kind::Transition || directive.kind == Directive::Kind::In ||
                                        directive.kind == Directive::Kind::Out;
                if (transition && !OneOf(attribute.name, kTransitions))
                    return Fail(attributeAt, name + L": a transition is fade, rise or zoom");
                if (transition && directive.hasValue && attribute.kind != Attribute::Kind::Expression)
                    return Fail(attributeAt, name + L" takes {{ duration = seconds, delay = seconds }}");
                directive.value = std::move(attribute);
                node.directives.push_back(std::move(directive));
            } else {
                node.attributes.push_back(std::move(attribute));
            }
        }
        if (!CheckHtml(node, parent, at)) return false;
        // <img>, <br> and <input> are HTML's void elements: '>' ends them as '/>' does.
        if (!closed && (node.name == L"img" || node.name == L"br" || node.name == L"input")) closed = true;
        if (!closed) {
            const bool words = ModelOf(node.name) == Model::Flow || ModelOf(node.name) == Model::Phrasing;
            const bool button = node.name == L"button";
            buttonDepth_ += button;
            Stop stop;
            const bool read = Children(&node.children, node.name, words, depth + 1, &stop);
            buttonDepth_ -= button;
            if (!read) return false;
            if (!(stop.kind == Stop::Kind::Close && stop.text == node.name)) return Unclosed(stop, at, L"<" + node.name + L">", L"</" + node.name + L">");
        }
        out->push_back(std::move(node));
        return true;
    }

    // --- markup written with HTML elements ---------------------------------------------------

    // A <style> block: the component's sheet, CSS read once here (css.h). Its rules and @keyframes
    // join those of the blocks before it, an imported file's among them.
    bool ReadStyle(size_t at) {
        seenOther_ = true;
        pos_ += 6;  // "<style"
        SkipSpace();
        if (!At(L">")) return Fail(at, L"<style> takes no attributes: write <style> ... </style>");
        ++pos_;
        const size_t end = text_.find(L"</style>", pos_);
        if (end == std::wstring::npos) return Fail(at, L"<style> is not closed");
        css::Sheet sheet;
        css::Error e;
        if (!css::ParseSheet(std::wstring_view(text_).substr(pos_, end - pos_), LineAt(pos_), &sheet, &e))
            return FailCss(e.line > 0 && (size_t)e.line <= starts_.size() ? starts_[e.line - 1] : at, e.message, e);
        for (const css::Keyframes &k : sheet.keyframes)
            if (out_->sheet.FindKeyframes(k.name)) return Fail(at, L"@keyframes " + k.name + L" is written twice");
        auto lineOf = [&](int line) { return line > 0 && (size_t)line <= starts_.size() ? starts_[line - 1] : at; };
        for (const css::Rule &r : sheet.rules)
            for (const css::Declaration &d : r.declarations)
                if (const std::wstring why = WrittenPicture(d); !why.empty()) return Fail(lineOf(d.line), why);
        for (const css::Keyframes &k : sheet.keyframes)
            for (const css::Keyframe &f : k.frames)
                for (const css::Declaration &d : f.declarations)
                    if (const std::wstring why = WrittenPicture(d); !why.empty()) return Fail(lineOf(d.line), why);
        for (css::Rule &r : sheet.rules) out_->sheet.rules.push_back(std::move(r));
        for (css::Keyframes &k : sheet.keyframes) out_->sheet.keyframes.push_back(std::move(k));
        if (out_->sheet.rules.size() > kMaxRules) return Fail(at, L"a component's sheets hold at most " + std::to_wstring(kMaxRules) + L" rules");
        pos_ = end + 8;
        return true;
    }
    static constexpr size_t kMaxRules = 1024;

    // Why the declaration `d` is refused for a url() that writes out a picture from data
    // (media.cover#..., user.picture#..., picture#..., file#...); empty when it writes none. Only an
    // expression gives one, url({Media.cover}): that is how a component draws only the pictures its
    // expressions may read (<permissions>), and the custom properties a var() reads are no way round.
    static std::wstring WrittenPicture(const css::Declaration &d) {
        if (d.value.find(L'#') == std::wstring::npos) return {};
        for (std::wstring address : css::Urls(d.value)) {
            const size_t hash = address.find(L'#');
            if (hash == std::wstring::npos) continue;
            const std::wstring name = address.substr(0, hash);
            if (name != L"media.cover" && name != L"user.picture" && name != L"picture" && name != L"file") continue;
            for (size_t i = 0; (i = address.find(css::kPlaceholder, i)) != std::wstring::npos;) address.replace(i, 1, L"{...}");
            return d.property + L": url(" + address + L") writes out a picture from data, which an expression gives: "
                   L"style=\"background: url({Media.cover}) center / cover\"";
        }
        return {};
    }

    bool FailCss(size_t at, const std::wstring &message, const css::Error &e) { return e.unknown ? FailUnknown(at, message) : Fail(at, message); }

    // A style="..." attribute: its declarations read as CSS, an expression standing in a value
    // (read once evaluated). A panel's own style does not place it: the person does.
    bool CheckStyle(const Attribute &a, size_t at, bool panel) {
        if (a.kind == Attribute::Kind::Expression) return true;
        std::wstring text;
        if (a.kind == Attribute::Kind::Literal) text = a.literal;
        else
            for (size_t i = 0; i < a.texts.size(); ++i) {
                text += a.texts[i];
                if (i < a.expressions.size()) text += css::kPlaceholder;
            }
        std::vector<css::Declaration> declarations;
        css::Error e;
        if (!css::ParseDeclarations(text, LineAt(at), &declarations, &e)) return FailCss(at, L"style: " + e.message, e);
        for (const css::Declaration &d : declarations)
            if (const std::wstring why = WrittenPicture(d); !why.empty()) return Fail(at, L"style: " + why);
        if (panel)
            for (const css::Declaration &d : declarations)
                if (PlacesPanel(d.property, d.value))
                    return Fail(at, PlacedBy(d.property));
        return true;
    }

    // Why a panel takes no `property` in its style: its margin and place are attributes.
    static std::wstring PlacedBy(const std::wstring &property) {
        return L"a panel is placed by its anchor, margin, offset-x and offset-y attributes, which the person can change, not by " + property +
               L" in its style: <div anchor=\"center\" margin=\"7\">. To move what it holds, put it in a <div> inside the panel and style that";
    }

    // What to write instead of an attribute an HTML element does not take: CSS for most of format
    // 2's earlier attributes. Empty for an attribute this version does not know at all.
    static std::wstring AttributeHint(const std::wstring &tag, const std::wstring &name) {
        static const struct {
            const wchar_t *name, *css;
        } kCss[] = {{L"size", L"font-size"},       {L"weight", L"font-weight"},     {L"font", L"font-family"},
                    {L"tracking", L"letter-spacing"}, {L"space", L"margin-left"},  {L"case", L"text-transform"},
                    {L"rise", L"vertical-align"},  {L"max", L"max-width"},          {L"align", L"text-align"},
                    {L"gap", L"margin-top"},       {L"dx", L"translate"},           {L"dy", L"translate"},
                    {L"origin", L"transform-origin"}, {L"x", L"left"},               {L"y", L"top"},
                    {L"radius", L"border-radius"}, {L"fit", L"object-fit"},         {L"blend", L"mix-blend-mode"},
                    {L"strike", L"text-decoration"}, {L"figures", L"font-variant-numeric"}, {L"hang", L"position"},
                    {L"length", L"width"},         {L"layout", L"position"},        {L"mask", L"border-radius"}};
        for (const auto &k : kCss)
            if (name == k.name) return L"<" + tag + L"> takes " + name + L" in CSS now: style=\"" + k.css + L": ...\"";
        if (css::IsProperty(name)) return L"<" + tag + L"> takes " + name + L" in CSS: style=\"" + name + L": ...\"";
        return {};
    }
    bool FailAttribute(size_t at, const std::wstring &tag, const std::wstring &name) {
        const std::wstring hint = AttributeHint(tag, name);
        return hint.empty() ? FailUnknown(at, L"<" + tag + L"> has no attribute " + name) : Fail(at, hint);
    }

    // An HTML element's attributes and directives, as far as what is written out can be checked.
    bool CheckHtml(const Node &node, const std::wstring &parent, size_t at) {
        const std::wstring &tag = node.name;
        const bool panel = parent.empty() && tag == L"div";
        const bool shape = OneOf(tag, kSvgShapes);
        const bool drawing = shape || tag == L"g" || tag == L"defs" || tag == L"linearGradient" || tag == L"radialGradient" || tag == L"stop";
        auto geometry = [&](const std::wstring &n) {
            if (tag == L"path") return n == L"d";
            if (tag == L"circle") return n == L"cx" || n == L"cy" || n == L"r";
            if (tag == L"ellipse") return n == L"cx" || n == L"cy" || n == L"rx" || n == L"ry";
            if (tag == L"rect") return n == L"x" || n == L"y" || n == L"width" || n == L"height" || n == L"rx" || n == L"ry";
            if (tag == L"line") return n == L"x1" || n == L"y1" || n == L"x2" || n == L"y2";
            return n == L"points";
        };
        auto number = [](const std::wstring &v, double *out) {
            wchar_t *end = nullptr;
            const double d = std::wcstod(v.c_str(), &end);
            if (v.empty() || *end || !std::isfinite(d)) return false;
            if (out) *out = d;
            return true;
        };
        // A panel the person may resize freely has the box they resize, in em: its width and height
        // are placing attributes, as its anchor and size are.
        const Attribute *resize = panel ? node.Find(L"resize") : nullptr;
        const bool free = resize && resize->kind == Attribute::Kind::Literal && resize->literal == L"free";
        for (const Attribute &a : node.attributes) {
            const std::wstring &n = a.name;
            const bool literal = a.kind == Attribute::Kind::Literal;
            const std::wstring &v = a.literal;
            if (n == L"class") continue;
            if (n == L"id") {
                if (!literal || !IsClassName(v)) return Fail(at, L"an id is a name written out: id=\"title\"");
                continue;
            }
            if (free && (n == L"width" || n == L"height")) {
                if (literal && !skin::IsAttributeValue(L"panel", n, v))
                    return Fail(at, L"\"" + v + L"\" is not a value for " + n + L" on a panel: em, from 0 up");
                continue;
            }
            if (n == L"style") {
                if (!CheckStyle(a, at, panel)) return false;
                continue;
            }
            if (n == L"extend" && !panel) {
                if (!OneOf(tag, kExtendTags) && !OneOf(tag, kGlowTags))
                    return Fail(at, L"extend works on an element that holds words, or names a <glow/> on a <spectrum>, <img>, <svg> or <chart>; not on <" + tag + L">");
                if (!literal) return Fail(at, L"extend names ready-made groups of <settings>, written as words: extend=\"time\"; extend:time={...} while something holds");
                continue;
            }
            if (OneOf(n, kPanelAttributes) && (panel || n != L"rotate")) {
                if (!panel) {
                    if (!(drawing && n == L"x")) return Fail(at, n + L" is a panel's: write it on a <div> at the top of the markup");
                }
                if (n == L"extend") {
                    if (!literal)
                        return Fail(at, L"extend names ready-made groups of <settings>, written as words: extend=\"animation shadow\"; "
                                        L"extend:shadow={...} while something holds");
                } else if (n == L"label") {
                    if (!literal) return Fail(at, L"a panel's label is written as words");
                } else if (n == L"resize") {
                    if (!literal || (v != L"scale" && v != L"none" && v != L"free")) return Fail(at, L"resize is scale, none or free, written as a word");
                } else if (literal && !skin::IsAttributeValue(L"panel", n, v)) {
                    return Fail(at, L"\"" + v + L"\" is not a value for " + n + L" on a panel");
                }
                continue;
            }
            bool known = false;
            if (tag == L"img") known = n == L"src" || n == L"segment" || n == L"loop" || n == L"alt";
            else if (tag == L"button") known = n == L"sound";
            else if (tag == L"input") known = n == L"type" || n == L"step";
            else if (tag == L"svg") known = n == L"viewBox" || n == L"width" || n == L"height" || n == L"xmlns" || n == L"preserveAspectRatio" || OneOf(n, kPresentation);
            else if (tag == L"g") known = n == L"transform" || OneOf(n, kPresentation);
            else if (shape) known = n == L"transform" || n == L"pathLength" || OneOf(n, kPresentation) || geometry(n);
            else if (tag == L"linearGradient") known = n == L"x1" || n == L"y1" || n == L"x2" || n == L"y2" || n == L"gradientUnits";
            else if (tag == L"radialGradient") known = n == L"cx" || n == L"cy" || n == L"r" || n == L"fx" || n == L"fy" || n == L"gradientUnits";
            else if (tag == L"stop") known = n == L"offset" || n == L"stop-color" || n == L"stop-opacity";
            else if (tag == L"spectrum")
                known = skin::TakesAttribute(L"spectrum", n) && n != L"length" && n != L"height" && n != L"space" && n != L"opacity";
            else if (tag == L"chart")
                known = skin::TakesAttribute(L"chart", n) && n != L"width" && n != L"height" && n != L"color" && n != L"opacity" && n != L"space";
            else if (tag == L"sound") known = n == L"src" || n == L"volume";
            if (!known) {
                if ((tag == L"spectrum" || tag == L"chart") && (n == L"length" || n == L"width" || n == L"height" || n == L"space"))
                    return Fail(at, L"<" + tag + L"> is sized and placed by CSS now: style=\"width: ...; height: ...\"");
                if (tag == L"input" && (n == L"min" || n == L"max" || n == L"value"))
                    return Fail(at, L"a slider's value goes from 0 to 1 and is bound: bind:value={System.volume}; scale it where you use it");
                if (tag == L"button" && (n == L"action" || n == L"longpress" || n == L"wheel-up" || n == L"wheel-down"))
                    return Fail(at, L"a button calls what it does: on:click={Media.pause()}, on:longpress, on:wheel-up or on:wheel-down");
                return FailAttribute(at, tag, n);
            }
            if (!literal) {
                if ((tag == L"input" && n == L"type") || n == L"gradientUnits" || n == L"preserveAspectRatio" || n == L"xmlns")
                    return Fail(at, n + L" is written out, not computed");
                continue;
            }
            std::wstring why;
            std::vector<float> list;
            double d = 0;
            bool ok = true;
            if (tag == L"img" && n == L"src") {
                ok = IsImagePath(v);
                if (!ok && !(why = DeviceNameReason(v)).empty()) why = L"src " + v + L": " + why;
                else if (!ok)
                    why = L"an <img>'s src is a picture in assets/, such as assets/sun.png, or {Media.cover}";
            } else if (n == L"loop") ok = v == L"true" || v == L"false";
            else if (tag == L"input" && n == L"type") ok = v == L"range" || (why = L"an <input> is type=\"range\": a slider", false);
            else if (tag == L"input") ok = number(v, &d) && d > 0 && d <= 1 || (why = L"a slider's step is a share of its length, more than 0 and at most 1", false);
            else if (n == L"viewBox") ok = skin::ParseNumbers(v, &list, 4) && list.size() == 4 && list[2] > 0 && list[3] > 0;
            else if (tag == L"svg" && (n == L"width" || n == L"height")) ok = number(v, &d) && d >= 0;
            else if (n == L"preserveAspectRatio") ok = v == L"xMidYMid meet" || v == L"xMidYMid" || (why = L"only the default preserveAspectRatio, xMidYMid meet, is supported", false);
            else if (n == L"xmlns") ok = true;
            // A spectrum's and a chart's own attributes before SVG's: a spectrum's stroke is the
            // line's width, not a colour.
            else if (tag == L"spectrum" || tag == L"chart") ok = skin::IsAttributeValue(tag, n, v);
            else if (OneOf(n, kPresentation)) ok = css::IsValue(n, v, &why);
            else if (n == L"transform") ok = [&] { float m[6]; return skin::ParseSvgTransform(v, m); }();
            else if (n == L"d") {
                std::vector<skin::PathStep> steps;
                ok = skin::ParsePath(v, &steps) || (why = L"d is SVG path data that does not read", false);
            } else if (n == L"points") ok = skin::ParseNumbers(v, &list) && list.size() % 2 == 0 && list.size() >= 4;
            else if (n == L"pathLength") ok = number(v, &d) && d > 0;
            else if (n == L"gradientUnits") ok = v == L"objectBoundingBox" || v == L"userSpaceOnUse";
            else if (n == L"offset") ok = number(v.size() > 1 && v.back() == L'%' ? v.substr(0, v.size() - 1) : v, nullptr);
            else if (n == L"stop-color") ok = css::IsValue(L"color", v, &why);
            else if (n == L"stop-opacity") ok = css::IsValue(L"opacity", v, &why);
            else if (n == L"segment") ok = skin::ParseSegment(v, nullptr);
            else if (tag == L"sound" || n == L"alt" || n == L"sound") ok = true;
            else if (shape || tag == L"linearGradient" || tag == L"radialGradient")
                ok = number(v.size() > 1 && v.back() == L'%' ? v.substr(0, v.size() - 1) : v, nullptr);
            if (!ok) return Fail(at, why.empty() ? L"\"" + v + L"\" is not a value for " + n + L" on <" + tag + L">" : why);
        }
        if (tag == L"img" && !node.Find(L"src")) return Fail(at, L"an <img> needs a src: a picture in assets/, or {Media.cover}");
        if (tag == L"path" && !node.Find(L"d")) return Fail(at, L"a <path> needs its d");
        if ((tag == L"linearGradient" || tag == L"radialGradient") && !node.Find(L"id"))
            return Fail(at, L"a gradient has the id its shapes name it by: fill=\"url(#shine)\"");
        if (tag == L"chart" && !node.Find(L"values")) return Fail(at, L"a <chart> needs its values");
        if (tag == L"sound" && !CheckSound(node, at)) return false;
        if (tag == L"input") {
            const Attribute *type = node.Find(L"type");
            if (!type) return Fail(at, L"an <input> is type=\"range\": a slider");
            if (!CheckSlider(node, at)) return false;
        }
        bool acts = false;
        for (const Directive &d : node.directives) {
            const std::wstring &name = d.value.name;
            switch (d.kind) {
                case Directive::Kind::On:
                    if (OneOf(name, kPointerEvents)) {
                        if (!OneOf(tag, kPointerTags))
                            return Fail(at, L"on:" + name + L" works on an element drawn as a box of its own, not on <" + tag + L">");
                        if (buttonDepth_ > 0)
                            return Fail(at, L"what a <button> holds is pressed as the button: write on:" + name + L" on the button itself");
                        acts = true;
                        break;
                    }
                    if (tag != L"button")
                        return Fail(at, L"on:" + name + L" works on a <button>; any element takes on:pointerdown, on:pointerup, "
                                         L"on:pointerenter and on:pointerleave");
                    if (name == L"press") return Fail(at, L"on:press is written on:click now");
                    if (name != L"click" && name != L"longpress" && name != L"wheel-up" && name != L"wheel-down")
                        return Fail(at, L"a button's handlers are on:click, on:longpress, on:wheel-up and on:wheel-down, and the "
                                         L"pointer events on:pointerdown, on:pointerup, on:pointerenter and on:pointerleave");
                    acts = true;
                    break;
                case Directive::Kind::Bind:
                    if (tag != L"input") return Fail(at, L"bind:" + name + L" works on an <input type=\"range\">");
                    break;
                case Directive::Kind::Hover:
                    return Fail(at, L"hover: is written in the sheet now: button:hover { ... }, with transition: for easing");
                case Directive::Kind::Pressed:
                    return Fail(at, L"pressed: is written in the sheet now: button:active { ... }, with transition: for easing");
                case Directive::Kind::Pending:
                    return Fail(at, L"pending: is written in the sheet now: button:state(pending) { ... }");
                case Directive::Kind::Transition:
                case Directive::Kind::In:
                case Directive::Kind::Out:
                    if (drawing || tag == L"sound" || tag == L"br") return Fail(at, L"<" + tag + L"> has no transition");
                    break;
                case Directive::Kind::Class:
                    if (!IsClassName(name)) return Fail(at, L"class:" + name + L" is not a class name");
                    break;
                case Directive::Kind::Extend:
                    if (!OneOf(tag, kExtendTags) && !OneOf(tag, kGlowTags))
                        return Fail(at, L"extend works on an element that holds words, or names a <glow/> on a <spectrum>, <img>, <svg> or <chart>; not on <" + tag + L">");
                    if (!d.hasValue || d.value.kind == Attribute::Kind::Template)
                        return Fail(at, L"extend:" + name + L" needs {an expression}: the element is drawn with " + name + L" while it holds");
                    break;
                case Directive::Kind::Style: {
                    css::Error e;
                    if (!css::IsProperty(name, &e.message, &e.unknown)) return FailCss(at, L"style:" + name + L": " + e.message, e);
                    if (panel && PlacesPanel(name, d.value.kind == Attribute::Kind::Literal ? d.value.literal : L""))
                        return Fail(at, PlacedBy(name));
                    if (!d.hasValue) return Fail(at, L"style:" + name + L" needs a value");
                    std::wstring why;
                    if (d.value.kind == Attribute::Kind::Literal && !css::IsValue(name, d.value.literal, &why))
                        return Fail(at, L"style:" + name + L": " + why);
                    if (d.value.kind != Attribute::Kind::Expression) {
                        // Its words as written, an expression standing in for each of a template's.
                        std::wstring text = d.value.literal;
                        if (d.value.kind == Attribute::Kind::Template) {
                            text.clear();
                            for (size_t i = 0; i < d.value.texts.size(); ++i) {
                                text += d.value.texts[i];
                                if (i < d.value.expressions.size()) text += css::kPlaceholder;
                            }
                        }
                        if (const std::wstring w = WrittenPicture(css::Declaration{name, text, 0, false}); !w.empty())
                            return Fail(at, L"style:" + w);
                    }
                    break;
                }
            }
        }
        if (tag == L"button" && !acts) return Fail(at, L"a <button> calls something: on:click={...}, on:longpress, on:wheel-up or on:wheel-down");
        if (tag == L"button")
            if (const Attribute *sound = node.Find(L"sound"); sound && (sound->kind != Attribute::Kind::Literal || !IsSoundPath(sound->literal))) {
                const std::wstring device = sound->kind == Attribute::Kind::Literal ? DeviceNameReason(sound->literal) : L"";
                return Fail(at, !device.empty() ? L"sound " + sound->literal + L": " + device
                                                : L"a button's sound is a sound in assets/, written as words, such as assets/click.wav");
            }
        return true;
    }

    // A <sound>: the sound in assets/ it plays as it comes into the component, written as words, and
    // how loud, 0 to 1. It draws nothing, and nothing changes it on its way in or out.
    bool CheckSound(const Node &node, size_t at) {
        if (!node.directives.empty()) return Fail(at, L"a <sound> has no directives");
        const Attribute *src = node.Find(L"src");
        if (src && src->kind == Attribute::Kind::Literal)
            if (const std::wstring device = DeviceNameReason(src->literal); !device.empty()) return Fail(at, L"src " + src->literal + L": " + device);
        if (!src || src->kind != Attribute::Kind::Literal || !IsSoundPath(src->literal))
            return Fail(at, L"a <sound> needs a src in assets/, written as words, such as assets/chime.wav");
        for (const Attribute &a : node.attributes) {
            if (a.name == L"src") continue;
            if (a.name != L"volume") return FailUnknown(at, L"<sound> has no attribute " + a.name);
            if (a.kind == Attribute::Kind::Literal) {
                wchar_t *end = nullptr;
                const double v = std::wcstod(a.literal.c_str(), &end);
                if (a.literal.empty() || *end || !(v >= 0.0 && v <= 1.0))
                    return Fail(at, L"\"" + a.literal + L"\" is not a value for volume on <sound>: 0 to 1");
            }
        }
        return true;
    }

    // A slider (<input type="range">) sets the value its bind:value names, one AnimeLogon can set (IsBindable), so the
    // value is written as that name alone. Without a frontend script nothing else can be bound.
    bool CheckSlider(const Node &node, size_t at) {
        const Directive *bind = nullptr;
        for (const Directive &d : node.directives) {
            if (d.kind == Directive::Kind::Bind && d.value.name == L"value") bind = &d;
            else if (d.kind == Directive::Kind::Bind) return Fail(at, L"a slider binds its value: <input type=\"range\" bind:value={...}>");
        }
        if (!bind) return Fail(at, L"a slider needs bind:value={System.volume} or another value it sets: <input type=\"range\" bind:value={...}>");
        const int index = bind->value.expression;
        if (index < 0 || (size_t)index >= out_->expressions.size()) return Fail(at, L"bind:value binds to {a value}");
        std::wstring path;
        for (wchar_t c : out_->expressions[index].source())
            if (!IsSpace(c)) path += c;
        // A name alone may be a variable of the frontend script, which may be written after the
        // markup: whether there is one is seen once the whole file is read.
        if (!IsBindable(path) && expr::IsName(path) && !IsReserved(path)) {
            scriptBinds_.emplace_back(at, path);
            return true;
        }
        if (!IsBindable(path))
            return Fail(at, L"a slider sets System.volume, System.brightness, Media.progress or Wallpaper.volume, not " + path +
                            L" (with a frontend script, also one of its variables, written as its name alone)");
        return true;
    }

    // A slider on System.volume or System.brightness needs <system allow> to say so, one on
    // Media.progress <media allow="progress">.
    bool CheckSliderPermissions(const std::vector<Node> &nodes) {
        for (const Node &node : nodes) {
            if (node.kind == Node::Kind::Element && (node.name == L"slider" || node.name == L"input"))
                for (const Directive &d : node.directives) {
                    if (d.kind != Directive::Kind::Bind || d.value.expression < 0 || (size_t)d.value.expression >= out_->expressions.size()) continue;
                    std::wstring path;
                    for (wchar_t c : out_->expressions[d.value.expression].source())
                        if (!IsSpace(c)) path += c;
                    const wchar_t *method = path == L"System.volume" ? L"System.setVolume" : path == L"System.brightness" ? L"System.setBrightness"
                                          : path == L"Media.progress" ? L"Media.setProgress" : nullptr;
                    std::wstring why;
                    if (method && !MayCall(*out_, method, &why)) {
                        Fail(node.line > 0 ? starts_[node.line - 1] : 0, L"a slider on " + path + L": " + why);
                        return false;
                    }
                }
            if (!CheckSliderPermissions(node.children)) return false;
            for (const auto &b : node.branches)
                if (!CheckSliderPermissions(b)) return false;
            if (!CheckSliderPermissions(node.otherwise)) return false;
        }
        return true;
    }

    // hover:, pressed: and pending: change attributes of a <button> and of what it holds while it is
    // hovered, pressed, or waiting for the answer to its call of the backend: on the button, its
    // elements' opacity and how they are turned and moved; on an element in it, anything of that
    // element that can ease (skin::Animatable).
    bool CheckStates(const std::vector<Node> &nodes, bool inButton) {
        static const wchar_t *const kButtonStates[] = {L"opacity", L"scale", L"rotate", L"dx", L"dy"};
        for (const Node &node : nodes) {
            if (node.kind == Node::Kind::Element) {
                const bool button = node.name == L"button", slider = node.name == L"slider";
                for (const Directive &d : node.directives) {
                    if (d.kind != Directive::Kind::Hover && d.kind != Directive::Kind::Pressed && d.kind != Directive::Kind::Pending) continue;
                    const size_t at = node.line > 0 ? starts_[node.line - 1] : 0;
                    const std::wstring prefix = d.kind == Directive::Kind::Hover ? L"hover:" : d.kind == Directive::Kind::Pressed ? L"pressed:" : L"pending:";
                    // A slider calls nothing, so it is never waiting for an answer.
                    if (d.kind == Directive::Kind::Pending && !button && !inButton) return Fail(at, L"pending: works on a <button> and what it holds");
                    if (!button && !inButton && !slider) return Fail(at, prefix + L" works on a <button>, what it holds, and a <slider>");
                    const std::wstring &name = d.value.name;
                    if (button ? !OneOf(name, kButtonStates) : !skin::Animatable(node.name, name))
                        return Fail(at, prefix + name + L" is not an attribute that can change on <" + node.name + L">");
                    if (!d.hasValue || d.value.kind == Attribute::Kind::Template)
                        return Fail(at, prefix + name + L" needs a value or {an expression}");
                    if (d.value.kind == Attribute::Kind::Literal &&
                        !skin::IsAttributeValue(button ? L"line" : node.name, name, d.value.literal))
                        return Fail(at, L"\"" + d.value.literal + L"\" is not a value for " + name + L" on <" + node.name + L">");
                }
                if (!CheckStates(node.children, inButton || button)) return false;
            } else if (!CheckStates(node.children, inButton)) {
                return false;
            }
            for (const auto &b : node.branches)
                if (!CheckStates(b, inButton)) return false;
            if (!CheckStates(node.otherwise, inButton)) return false;
        }
        return true;
    }

    // --- names -----------------------------------------------------------------------------

    bool CheckExpression(int index, const std::vector<std::wstring> &locals) {
        const expr::Expression &e = out_->expressions[index];
        const size_t at = where_[index];
        if (e.mode() == expr::Mode::Action) {
            const std::wstring &callee = e.callee();
            if (callee.compare(0, 8, L"Service.") == 0) {
                if (!expr::IsName(callee.substr(8))) return Fail(at, L"Service." + callee.substr(8) + L" is not a function name");
                if (!out_->backend) return Fail(at, callee + L" needs a backend script (<script lang=\"lua\" context=\"service\">)");
            } else if (IsMethod(callee)) {
                std::wstring why;
                if (!MayCall(*out_, callee, &why)) return Fail(at, why);
                if ((int)e.args().size() != MethodArgs(callee))
                    return Fail(at, callee + (MethodArgs(callee) ? L" takes one argument" : L" takes no arguments"));
                // Arguments written out are known now: one the method cannot carry out fails here.
                struct Empty : expr::Scope {
                    bool Lookup(std::wstring_view, expr::Value *) const override { return false; }
                } none;
                std::vector<expr::Value> args;
                std::wstring action;
                if (e.paths().empty() && expr::Arguments(e, none, &args) && !MethodAction(callee, args, out_->pages, &action))
                    return Fail(at, callee + L" takes one value it can carry out");
            } else if (callee.find(L'.') != std::wstring::npos && IsReserved(callee.substr(0, callee.find(L'.')))) {
                return FailUnknown(at, callee + L" is not a method AnimeLogon has");
            } else if (!expr::IsName(callee)) {
                return Fail(at, L"an event handler calls a built-in method, a function of the frontend script or Service.<name>");
            } else if (IsReserved(callee)) {
                return Fail(at, callee + L" is a reserved name, not a function of the frontend script");
            } else if (!out_->frontend) {
                return Fail(at, callee + L" needs a frontend script (<script lang=\"lua\">)");
            }
        }
        for (const std::wstring &path : e.paths()) {
            const std::wstring root = path.substr(0, path.find(L'.'));
            if (std::find(locals.begin(), locals.end(), root) != locals.end()) continue;
            // A <fetch> in <var>: the variable that holds its result. Another <fetch>'s id is no name.
            if (const Source *src = FindSource(*out_, root)) {
                if (src->variable) continue;
                return Fail(at, root + L" is a <fetch>'s id, which is not read as a name: write the <fetch> in <var> to read its result "
                                       L"as " + root + L", or give it handler={fn} to keep what it needs in <var> or the Store");
            }
            const auto &roots = DataRoots();
            if (std::find(roots.begin(), roots.end(), root) != roots.end()) {
                if (root == L"Fetch" && path.size() > 6) {
                    const std::wstring id = path.substr(6, path.find(L'.', 6) - 6);
                    if (!FindSource(*out_, id)) return Fail(at, L"there is no <fetch id=\"" + id + L"\">");
                }
                if (root == L"Secret" && path.size() > 7) {
                    const std::wstring id = path.substr(7, path.find(L'.', 7) - 7);
                    const FeedModule *m = FindModule(out_->feed, id);
                    if (!m || m->kind != ModuleKind::Secret) return Fail(at, L"there is no <secret id=\"" + id + L"\">");
                    if (path.size() > 7 + id.size()) return Fail(at, L"Secret." + id + L" is read whole: the markup sees whether it is filled in, never its value");
                }
                if (root == L"Settings" && path.size() > 9) {
                    // Settings.<id>, or a group: Settings.<group> whole or Settings.<group>.<id>.
                    const size_t dot = path.find(L'.', 9);
                    const std::wstring id = path.substr(9, dot - 9);
                    if (out_->FindGroup(id)) {
                        if (dot != std::wstring::npos) {
                            const std::wstring name = path.substr(dot + 1, path.find(L'.', dot + 1) - dot - 1);
                            if (!out_->FindSetting(id + L"." + name)) return Fail(at, L"the group " + id + L" has no setting " + name);
                        }
                    } else if (const Setting *s = out_->FindSetting(id); !s || !s->group.empty()) {
                        return Fail(at, L"there is no setting " + id);
                    }
                }
                if (root == L"Service" && path != L"Service.ready") return Fail(at, L"Service." + path.substr(std::min<size_t>(8, path.size())) + L" is called in a handler, not read");
                // The signed-in person's own data, read only where <permissions> says so.
                const Permissions &p = out_->permissions;
                if (root == L"Media" && (path == L"Media.cover" || path.compare(0, 12, L"Media.cover.") == 0) && !p.Media(L"cover"))
                    return Fail(at, L"Media.cover is not declared: add cover to <media allow>");
                if (root == L"Media" && path != L"Media.cover" && path.compare(0, 12, L"Media.cover.") != 0 && !p.Media(L"read"))
                    return Fail(at, path + L" is not declared: add read to <media allow>");
                if (root == L"User" && !p.picture) return Fail(at, path + L" is not declared: add picture to <user allow>");
                if (root == L"Notifications" && !p.notifications) return Fail(at, path + L" is not declared: add read to <notifications allow>");
                if (root == L"Calendar" && !p.calendar) return Fail(at, path + L" is not declared: add read to <calendar allow>");
                if (root == L"Focus" && !p.focus) return Fail(at, path + L" is not declared: add read to <focus allow>");
                continue;
            }
            if (root == L"t") return Fail(at, L"t is the function that gives the component's words in the lock screen's language: call it, t(\"words\")");
            // A reserved name the markup does not read (Signals, every, ...): a script's alone.
            if (IsReserved(root)) return Fail(at, root + L" is not something the markup reads");
            if (out_->frontend) {
                // A variable of the frontend script: the screen keeps what the script gives it.
                if (std::find(out_->variables.begin(), out_->variables.end(), root) == out_->variables.end()) out_->variables.push_back(root);
                continue;
            }
            // Data is named with a capital: some this version does not have. Any other name is the component's own.
            return iswupper(root[0]) ? FailUnknown(at, L"unknown name " + root) : Fail(at, L"unknown name " + root);
        }
        return true;
    }

    // What an element extends: the ids of ready-made groups <settings> declares, in extend="..." apart by
    // spaces, or each in an extend:id={condition}; each once, at most 8 in all. A panel takes them all, with at
    // most one <animation/> (it comes in one way); any other element that holds words takes text styles, text
    // effects, backdrops and glows, and a <spectrum>, <img>, <svg> or <chart> glows alone. One text style in
    // extend="...", as two would say the same things of it; those of extend:id={...} each go over the ones
    // before while their conditions hold.
    bool CheckExtend(const Node &node, bool panel) {
        const size_t at = node.line > 0 ? starts_[node.line - 1] : 0;
        std::vector<std::wstring> ids;
        if (const Attribute *a = node.Find(L"extend")) {
            ids = WordsOf(a->literal);
            if (ids.empty()) return Fail(at, L"extend names the ready-made groups the element is drawn with: extend=\"animation shadow\"");
        }
        const size_t always = ids.size();
        for (const Directive &d : node.directives)
            if (d.kind == Directive::Kind::Extend) ids.push_back(d.value.name);
        if (ids.size() > 8) return Fail(at, L"extend names at most 8 ready-made groups");
        bool animation = false, style = false;
        for (size_t i = 0; i < ids.size(); ++i) {
            const std::wstring &id = ids[i];
            if (std::find(ids.begin(), ids.begin() + i, id) != ids.begin() + i) return Fail(at, L"extend names " + id + L" twice");
            const Group *g = out_->FindGroup(id);
            if (!g)
                return Fail(at, L"extend=\"" + id + L"\": <settings> has no ready-made group " + id +
                                    L" -- a <textstyle/>, <texteffects/>, <animation/>, <shadow/>, <reflection/>, <backdrop/>, <glow/> or <blend/> whose id is " + id);
            if (g->preset == Preset::None)
                return Fail(at, L"extend=\"" + id + L"\": " + id + L" is a <group> of the component's own, which only it reads; extend takes ready-made groups");
            if (g->preset == Preset::DateTime)
                return Fail(at, L"extend=\"" + id + L"\": a <datetime/> is for the whole component, and no element names it");
            if (!panel && !ForAnyElement(PresetName(g->preset)))
                return Fail(at, L"extend=\"" + id + L"\": an <" + std::wstring(PresetName(g->preset)) + L"/> is a panel's: name it on a <div> at the top of the markup");
            if (!panel && OneOf(node.name, kGlowTags) && g->preset != Preset::Glow)
                return Fail(at, L"extend=\"" + id + L"\": a <" + node.name + L"> is drawn with a <glow/> alone");
            if (g->preset == Preset::Animation) {
                if (animation) return Fail(at, L"a panel comes in one way: its extend names one <animation/>");
                animation = true;
            }
            if (g->preset == Preset::TextStyle && i < always) {
                if (style) return Fail(at, L"an element has one text style: its extend names one <textstyle/>, and extend:" + id + L"={...} another while a condition holds");
                style = true;
            }
        }
        return true;
    }

    bool CheckAttribute(const Attribute &a, const std::vector<std::wstring> &locals) {
        if (a.kind == Attribute::Kind::Expression) return CheckExpression(a.expression, locals);
        for (int e : a.expressions)
            if (!CheckExpression(e, locals)) return false;
        return true;
    }

    bool Check(const std::vector<Node> &nodes, std::vector<std::wstring> *locals) {
        const size_t mark = locals->size();
        for (const Node &node : nodes) {
            switch (node.kind) {
                case Node::Kind::Element:
                    for (const Attribute &a : node.attributes)
                        if (!CheckAttribute(a, *locals)) return false;
                    for (const Directive &d : node.directives)
                        if (d.hasValue && !CheckAttribute(d.value, *locals)) return false;
                {
                    const bool panel = node.name == L"div" && elementDepth_ == 0;
                    if ((node.Find(L"extend") || std::any_of(node.directives.begin(), node.directives.end(),
                                                             [](const Directive &d) { return d.kind == Directive::Kind::Extend; })) &&
                        !CheckExtend(node, panel))
                        return false;
                    // What a panel holds reads its box as Panel.width and Panel.height, whether it is tilted as
                    // Panel.tilted, and where the pointer is over it as Pointer.x and Pointer.y (nil while it
                    // is elsewhere).
                    if (panel) locals->push_back(L"Panel"), locals->push_back(L"Pointer");
                    ++elementDepth_;
                    const bool checked = Check(node.children, locals);
                    --elementDepth_;
                    if (!checked) return false;
                    if (panel) locals->pop_back(), locals->pop_back();
                    break;
                }
                case Node::Kind::Text:
                    for (int e : node.expressions)
                        if (!CheckExpression(e, *locals)) return false;
                    break;
                case Node::Kind::If:
                    for (size_t i = 0; i < node.conditions.size(); ++i)
                        if (!CheckExpression(node.conditions[i], *locals) || !Check(node.branches[i], locals)) return false;
                    if (!Check(node.otherwise, locals)) return false;
                    break;
                case Node::Kind::Each: {
                    if (!CheckExpression(node.expression, *locals)) return false;
                    for (const std::wstring *name : {&node.item, &node.index})
                        if (IsReserved(*name) && !IsMarkupLocal(*name))
                            return Fail(node.line > 0 ? starts_[node.line - 1] : 0, *name + L" is a reserved name: call the item something else");
                    const size_t before = locals->size();
                    locals->push_back(node.item);
                    if (!node.index.empty()) locals->push_back(node.index);
                    if (!Check(node.children, locals)) return false;
                    locals->resize(before);
                    if (!Check(node.otherwise, locals)) return false;
                    break;
                }
                case Node::Kind::Const:
                    if (IsReserved(node.item) && !IsMarkupLocal(node.item))
                        return Fail(node.line > 0 ? starts_[node.line - 1] : 0, node.item + L" is a reserved name: call the constant something else");
                    if (!CheckExpression(node.expression, *locals)) return false;
                    locals->push_back(node.item);  // seen by what follows it in the same list
                    break;
                case Node::Kind::Key:
                    if (!CheckExpression(node.expression, *locals) || !Check(node.children, locals)) return false;
                    break;
            }
        }
        locals->resize(mark);
        return true;
    }

    std::wstring text_;
    Component *out_;
    std::vector<size_t> starts_;
    std::vector<size_t> where_;  // where each expression was written
    Written written_;
    // Sliders bound to a name alone, and where: a variable of the frontend script (CheckSlider).
    std::vector<std::pair<size_t, std::wstring>> scriptBinds_;
    std::vector<size_t> keysAt_;            // where each key was declared
    std::vector<std::wstring> keyCallees_;  // and what it calls (Media.next, turn, Service.next)
    size_t pos_ = 0;
    size_t nodes_ = 0;
    bool metaSeen_ = false, seenOther_ = false;
    // Where each <strings> table was written, and each of its <string>s.
    std::vector<size_t> stringsAt_;
    std::vector<std::vector<size_t>> stringAt_;
    // How the markup is written, as its first top-level element says: 0 not yet known, 1 with
    // <panel>s, 2 with HTML elements (Component::html). How many <button>s the reading is in, how
    // deep in elements the names are being checked (Check), and where the first <style> is.
    int buttonDepth_ = 0;
    int elementDepth_ = 0;
    // Where the text came from: each span, from its `begin` to the next one's, is a run of one file's
    // text starting on its `line`; `chain` the files imported to reach it, none for component.alc's
    // own. An import puts a file's text in place of its tag (Import), splitting the span it is in.
    std::vector<Span> spans_{Span{}};
    const Imports *imports_ = nullptr;
    size_t bytes_ = 0;  // of component.alc and the files imported into it, as UTF-8
    std::set<std::wstring> sections_;
    std::wstring message_;
    ParseFailure failure_;
};

}  // namespace

std::vector<std::wstring> MarkupElements() { return {std::begin(kHtml), std::end(kHtml)}; }
std::vector<std::wstring> PanelAttributes() { return {std::begin(kPanelAttributes), std::end(kPanelAttributes)}; }
std::vector<std::wstring> PointerElements() { return {std::begin(kPointerTags), std::end(kPointerTags)}; }
std::vector<std::wstring> PointerEvents() { return {std::begin(kPointerEvents), std::end(kPointerEvents)}; }

bool IsImportName(const std::wstring &name) {
    if (name.size() < 5 || name.size() > 64 || name.compare(name.size() - 4, 4, L".alc") != 0 || name == L"component.alc") return false;
    for (size_t i = 0; i + 4 < name.size(); ++i) {
        const wchar_t c = name[i];
        if (!((c >= L'a' && c <= L'z') || (c >= L'0' && c <= L'9') || c == L'-' || c == L'_')) return false;
    }
    return !IsDeviceName(name);
}

Imports ImportsFrom(const std::wstring &dir, bool trusted) {
    return [dir, trusted](const std::wstring &name, std::string *utf8, std::wstring *why) {
        if (!IsImportName(name)) return false;
        const std::wstring path = dir + L"\\" + name;
        if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) {
            if (why) *why = L"there is no such file beside component.alc";
            return false;
        }
        if (trusted && !secure::IsTrusted(path, why)) return false;
        std::vector<uint8_t> bytes;
        if (!secure::ReadFileBytes(path, &bytes, kMaxBytes)) {
            if (why) *why = L"it is larger than 512 KB, or cannot be opened";
            return false;
        }
        utf8->assign(bytes.begin(), bytes.end());
        return true;
    };
}

bool Parse(std::string_view utf8, Component *out, std::wstring *error, const Imports &imports, std::string *expanded,
           ParseFailure *failure, Written *written) {
    auto fail = [&](const std::wstring &what) {
        if (error) *error = what;
        if (failure) *failure = {L"", 0, 0, what};
        return false;
    };
    if (utf8.size() > kMaxBytes) return fail(L"the component is too large");
    std::wstring text, why;
    if (!Widen(utf8, &text, &why)) return fail(L"the component " + why);
    Component component;
    Reader reader(std::move(text), &component);
    reader.Imported(&imports, utf8.size());
    if (!reader.Run(error)) {
        if (failure) {
            *failure = reader.failure();
            if (failure->message.empty() && error) failure->message = *error;
        }
        return false;
    }
    if (expanded) *expanded = ToUtf8(reader.Text());
    if (written) *written = reader.TakeWritten();
    *out = std::move(component);
    return true;
}

}  // namespace animelogon::alc
