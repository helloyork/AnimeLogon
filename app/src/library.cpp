#include "library.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cwchar>
#include <set>

#include "animelogon/alctext.h"
#include "animelogon/autocolor.h"
#include "animelogon/capabilities.h"
#include "animelogon/clock.h"
#include "animelogon/gpu.h"
#include "animelogon/i18n.h"
#include "animelogon/log.h"
#include "animelogon/material.h"
#include "animelogon/package.h"
#include "animelogon/paths.h"
#include "animelogon/plugin.h"
#include "animelogon/secure.h"
#include "animelogon/sha256.h"
#include "animelogon/text.h"

using namespace animelogon;

namespace app {

namespace {

class Disk : public Stores {
public:
    const ThemeStore &Store() const override { return DiskStore(); }
    std::vector<ThemeEntry> Themes() const override { return ListThemes(); }
    std::vector<WallpaperInfo> Wallpapers() const override { return ListWallpapers(); }
    std::vector<ComponentEntry> Components() const override { return ListComponents(); }
    Settings ReadSettings() const override { return LoadSettings(false); }
    bool TryReadSettings(Settings *out, std::wstring *why) const override {
        return TryLoadSettings(false, out, why) != SettingsFile::Unreadable;
    }
    uint64_t SettingsStamp() const override {
        WIN32_FILE_ATTRIBUTE_DATA a{};
        if (!GetFileAttributesExW(paths::SettingsPath().c_str(), GetFileExInfoStandard, &a)) return 0;
        return (((uint64_t)a.ftLastWriteTime.dwHighDateTime << 32) | a.ftLastWriteTime.dwLowDateTime) ^
               (((uint64_t)a.nFileSizeHigh << 32) | a.nFileSizeLow);
    }
    rotation::State ReadRotation() const override {
        rotation::State state;
        rotation::Load(&state);
        return state;
    }

    // Rewritten in place, held exclusively so that the overlay never reads half of it.
    bool WriteSettings(const std::wstring &text) const override {
        const std::string utf8 = ToUtf8(text);
        HANDLE h = INVALID_HANDLE_VALUE;
        for (int attempt = 0; attempt < 5; ++attempt) {
            h = CreateFileW(paths::SettingsPath().c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                            FILE_ATTRIBUTE_NORMAL, nullptr);
            if (h != INVALID_HANDLE_VALUE || GetLastError() != ERROR_SHARING_VIOLATION) break;
            Sleep(50);
        }
        if (h == INVALID_HANDLE_VALUE) return false;
        DWORD wrote = 0;
        const bool ok = WriteFile(h, utf8.data(), (DWORD)utf8.size(), &wrote, nullptr) && wrote == utf8.size() &&
                        SetEndOfFile(h);
        CloseHandle(h);
        return ok;
    }
};

bool Number(const std::wstring &text, double *out) {
    if (text.empty()) return false;
    wchar_t *end = nullptr;
    *out = wcstod(text.c_str(), &end);
    return end && *end == L'\0';
}

// A brightness as the page shows it, in whole percents: 0.49, not the float's 0.49000000953674316.
double Percents(float brightness) { return std::round(brightness * 100.0) / 100.0; }
// A blur as the page shows it, in tenths.
double Tenths(float blur) { return std::round(blur * 10.0) / 10.0; }
// A focal point's coordinate as the page takes it, in thousandths.
double Thousandths(float v) { return std::round(v * 1000.0) / 1000.0; }

bool Empty(const InstanceOverrides &o) { return !o.ref && !o.visible && o.values.empty(); }
bool Empty(const ThemeOverrides &o) {
    return !o.wallpaper && !o.fit && !o.focus && !o.wake && !o.wakeSeconds && !o.brightness && !o.blur && !o.crossfade && !o.material &&
           !o.greeting && !o.greetingVolume && !o.greetingSounds && !o.music && !o.musicVolume && !o.musicCrossfade &&
           !o.order && !o.wallpaperInteractive && !o.still && o.wallpaperValues.empty() && o.instances.empty();
}

// `own` as edited by `o`, its layers where they are even while another wallpaper is chosen, which shows
// none of them: the order kept (ThemeOverrides::order) names them all the same, so that they are where the
// person put them once the theme's own wallpaper is back.
theme::Theme WithLayers(const theme::Theme &own, ThemeOverrides o) {
    o.wallpaper.reset();
    return theme::Edited(own, o);
}

// The stack of `t` with component `moved` where `ids` has it, which names the components alone, the others
// in the order they have: the layers stay where they are, and one moved up goes directly over the component
// now under it, one moved down directly under the one now over it.
std::vector<std::wstring> Restacked(const theme::Theme &t, const std::vector<std::wstring> &ids, const std::wstring &moved) {
    std::vector<std::wstring> stack = t.Stack();
    const size_t to = (size_t)(std::find(ids.begin(), ids.end(), moved) - ids.begin());
    size_t from = 0;
    while (from < t.components.size() && t.components[from].id != moved) ++from;
    if (from == to || from >= t.components.size() || to >= ids.size()) return stack;
    const bool up = to > from;
    stack.erase(std::find(stack.begin(), stack.end(), moved));
    stack.insert(std::find(stack.begin(), stack.end(), ids[up ? to - 1 : to + 1]) + (up ? 1 : 0), moved);
    return stack;
}

// The value `key` has, given `values`: a setting's, or an adjustment's as the page shows it.
std::wstring ValueFor(const skin::Skin &skin, const skin::Values &values, const std::wstring &key) {
    if (const skin::Setting *s = skin.Find(key)) return skin::ValueOf(skin, *s, values);
    for (const skin::Part &p : skin::Parts(skin))
        for (const skin::Adjustment &a : p.adjustments)
            if (a.key == key) return skin::Effective(skin, values, a);
    return L"";
}

// A setting that only places a panel is offered as the panel's position or size, not twice.
bool Folded(const skin::Skin &skin, const std::wstring &setting) {
    static const wchar_t *const kPlacing[] = {L"anchor", L"size", L"offset-x", L"offset-y", L"margin", L"align"};
    const std::vector<std::wstring> keys = skin::AdjustmentsOf(skin, setting);
    if (keys.empty()) return false;
    for (const std::wstring &k : keys) {
        const size_t dot = k.rfind(L'.');
        if (k.substr(0, dot).find(L'.') != std::wstring::npos) return false;  // not a panel's
        const std::wstring attribute = k.substr(dot + 1);
        if (std::none_of(std::begin(kPlacing), std::end(kPlacing), [&](const wchar_t *p) { return attribute == p; }))
            return false;
    }
    return true;
}

bool EndsWith(const std::wstring &s, const wchar_t *tail) {
    const size_t n = wcslen(tail);
    return s.size() >= n && s.compare(s.size() - n, n, tail) == 0;
}

// A switch that only shows or hides parts (the artist, the progress bar) says what the component
// shows rather than how it looks; the page lists such switches together.
bool Content(const skin::Skin &skin, const skin::Setting &setting) {
    if (setting.kind != skin::SettingKind::Toggle) return false;
    const std::vector<std::wstring> keys = skin::AdjustmentsOf(skin, setting.id);
    return !keys.empty() && std::all_of(keys.begin(), keys.end(), [](const std::wstring &k) { return EndsWith(k, L".show"); });
}

// A format 1 switch that turns one value on and off: a backdrop, a plate, a spectrum left out while
// nothing is heard. It feeds a single attribute that a slider sets, with 0
// in one of its two states. The page shows the switch with that slider under it, which sets the
// value while the switch is in its other state, so how strong the backdrop is can be chosen as
// well as whether there is one. The value is offered there and nowhere else: not among the parts.
// Turning the switch clears the slider's value (Library::SetValue), so off is off and on starts
// again from the component's own value.
struct Strength {
    const skin::Adjustment *adjustment = nullptr;
    const wchar_t *when = L"on";  // the switch's state in which the slider shows
};

bool StrengthOf(const skin::Skin &skin, const std::vector<skin::Part> &parts, const skin::Setting &setting, Strength *out) {
    if (setting.kind != skin::SettingKind::Toggle || setting.options.size() != 2) return false;
    const std::vector<std::wstring> keys = skin::AdjustmentsOf(skin, setting.id);
    // A weight is chosen from named weights rather than slid through.
    if (keys.size() != 1 || EndsWith(keys[0], L".weight")) return false;
    double on = 0, off = 0;  // a toggle's options are "on" then "off"
    if (!Number(setting.options[0].value, &on) || !Number(setting.options[1].value, &off) || (on == 0) == (off == 0))
        return false;
    for (const skin::Part &p : parts)
        for (const skin::Adjustment &a : p.adjustments)
            if (a.key == keys[0] && a.control == skin::Control::Slider) {
                out->adjustment = &a;
                out->when = on != 0 ? L"on" : L"off";
                return true;
            }
    return false;
}

// A setting that is all there is to one value: it feeds a single attribute and nothing else, as the
// spectrum's settings each feed one attribute of its <spectrum>. That value is offered in one place,
// with the setting, and not again among the parts, where its own range competed with the setting's
// and won unseen. The setting's field shows the value in effect, takes every value either of them
// takes (the wider range, the options of both), and writes the setting, or the value itself where
// only the value takes what is asked or the theme sets the value itself (Library::SetValue). Placing
// settings (Folded) and switches (StrengthOf) are offered as before, and a setting that feeds
// several values (a font, the colour of several texts) leaves them among the parts. Only a setting
// whose field is the same kind of control as the value's: a number and a slider, two choices, two
// colours, two lists of colours, two fonts.
const skin::Adjustment *StandsFor(const skin::Skin &skin, const std::vector<skin::Part> &parts, const skin::Setting &setting) {
    skin::Control control;
    switch (setting.kind) {
    case skin::SettingKind::Number: control = skin::Control::Slider; break;
    case skin::SettingKind::Choice: control = skin::Control::Choice; break;
    case skin::SettingKind::Color: control = skin::Control::Color; break;
    case skin::SettingKind::Colors: control = skin::Control::Colors; break;
    case skin::SettingKind::Font: control = skin::Control::Font; break;
    default: return nullptr;
    }
    if (Folded(skin, setting.id)) return nullptr;
    const std::vector<std::wstring> keys = skin::AdjustmentsOf(skin, setting.id);
    // A weight is chosen from named weights on the page, not as the number a setting would be.
    if (keys.size() != 1 || EndsWith(keys[0], L".weight")) return nullptr;
    for (const skin::Part &p : parts)
        for (const skin::Adjustment &a : p.adjustments)
            if (a.key == keys[0]) return a.control == control ? &a : nullptr;
    return nullptr;
}

// How the slider under a strength switch is labelled: a backdrop's or a shadow's opacity is how
// strong it is; anything else goes by the attribute's own name.
std::wstring StrengthLabel(const skin::Adjustment &a) {
    const size_t dot = a.key.rfind(L'.'), element = a.key.rfind(L'.', dot - 1);
    const std::wstring name = a.key.substr(element + 1, dot - element - 1);
    if (EndsWith(a.key, L".opacity") && (name == L"b" || (name.size() > 1 && name[0] == L's')))
        return i18n::Tr("inspector.strength");
    return i18n::Label(a.label);
}

// What a ready-made group is called on the page when its component gives it no label.
std::wstring PresetLabel(alc::Preset preset) {
    switch (preset) {
    case alc::Preset::Animation: return i18n::Tr("inspector.enter");
    case alc::Preset::Shadow: return i18n::Label(L"阴影");
    case alc::Preset::Reflection: return i18n::Label(L"倒影");
    case alc::Preset::Glow: return i18n::Label(L"光晕");
    case alc::Preset::Backdrop: return i18n::Label(L"背景底板");
    case alc::Preset::TextEffects: return i18n::Label(L"文字效果");
    case alc::Preset::Blend: return i18n::Label(L"混合模式");
    case alc::Preset::DateTime: return i18n::Label(L"日期与语言");
    default: return L"";
    }
}

const wchar_t *KindName(skin::SettingKind kind) {
    switch (kind) {
    case skin::SettingKind::Toggle: return L"toggle";
    case skin::SettingKind::Number: return L"number";
    case skin::SettingKind::Color: return L"color";
    case skin::SettingKind::Font: return L"font";
    case skin::SettingKind::Date: return L"date";
    case skin::SettingKind::Colors: return L"colors";
    case skin::SettingKind::Text: return L"text";
    case skin::SettingKind::Picture: return L"picture";
    default: return L"choice";
    }
}

const wchar_t *ControlName(skin::Control control) {
    switch (control) {
    case skin::Control::Choice: return L"choice";
    case skin::Control::Color: return L"color";
    case skin::Control::Font: return L"font";
    case skin::Control::Toggle: return L"toggle";
    case skin::Control::Colors: return L"colors";
    case skin::Control::Picture: return L"picture";
    case skin::Control::Text: return L"text";
    case skin::Control::Plane: return L"plane";
    default: return L"slider";
    }
}

using i18n::Label;
using i18n::Tr;

// A text of a component's own as the page shows it: a format 2 component's from its own tables in the
// app's language, else AnimeLogon's translation of the words, else as written (alctext.h
// InterfaceText); a format 1 component's through AnimeLogon's translations alone.
std::wstring Said(const skin::Skin &skin, const std::wstring &text) {
    return skin.format2 ? alc::InterfaceText(*skin.format2, text) : Label(text);
}

// A component's name as the library lists it, likewise; a format 1 component of somebody's as written.
std::wstring ComponentName(const ComponentEntry &c) {
    if (c.format2) return alc::InterfaceText(*c.format2, c.name);
    return c.builtIn ? Label(c.name) : c.name;
}

// A setting's options, their labels as `skin` words them (Said), or AnimeLogon's own without one.
void WriteOptions(json::Writer &w, const std::vector<skin::Option> &options, const skin::Skin *skin = nullptr) {
    w.Key(L"options").BeginArray();
    for (const skin::Option &o : options)
        w.BeginObject().Member(L"value", o.value).Member(L"label", skin ? Said(*skin, o.label) : Label(o.label)).EndObject();
    w.EndArray();
}

}  // namespace

const Stores &DiskStores() {
    static const Disk disk;
    return disk;
}

bool SameValue(const std::wstring &a, const std::wstring &b) {
    double x = 0, y = 0;
    if (Number(a, &x) && Number(b, &y)) return std::fabs(x - y) < 1e-9;
    return _wcsicmp(a.c_str(), b.c_str()) == 0;
}

Settings WithoutPictures(const Settings &settings, const std::wstring &themeId, const ThemeStore &store) {
    Settings out = settings;
    theme::Theme own;
    if (themeId == kDefaultTheme) own = theme::Default();
    else if (!store.LoadTheme(themeId, &own, nullptr)) return out;
    // Every value that names one, the theme's own as well as the person's: an empty value of the
    // person's stands in front of the theme's.
    for (const theme::Instance &i : theme::Edited(own, settings.OverridesFor(themeId)).components) {
        skin::Skin skin;
        if (!store.LoadComponent(i.ref, &skin, nullptr)) continue;
        for (const skin::Setting &s : skin.settings) {
            const auto value = i.sets.find(s.id);
            if (s.kind == skin::SettingKind::Picture && value != i.sets.end() && !value->second.empty())
                out.themeOverrides[themeId].instances[i.id].values[s.id] = L"";
        }
    }
    return out;
}

Library::Library(const Stores &stores) : stores_(stores) { Reload(); }

void Library::Reload() {
    RereadSettings();
    rotation_ = stores_.ReadRotation();
    themes_ = stores_.Themes();
    wallpapers_ = stores_.Wallpapers();
    components_ = stores_.Components();
    owns_.clear();
    skins_.clear();
    sharedVersion_ = ++version_;
    if (!open_.empty() && !Entry(open_)) Close();
}

const ThemeEntry *Library::Entry(const std::wstring &id) const {
    for (const ThemeEntry &e : themes_)
        if (e.id == id) return &e;
    return nullptr;
}

std::vector<const ThemeEntry *> Library::Arranged() const {
    std::map<std::wstring, size_t> places;
    for (const std::wstring &id : set_.themeOrder) places.emplace(id, places.size());
    const auto place = [&](const ThemeEntry *e) {
        const auto it = places.find(e->id);
        return it == places.end() ? places.size() : it->second;
    };
    std::vector<const ThemeEntry *> list;
    for (const ThemeEntry &e : themes_) list.push_back(&e);
    std::stable_sort(list.begin(), list.end(), [&](const ThemeEntry *a, const ThemeEntry *b) { return place(a) < place(b); });
    return list;
}

std::wstring Library::Current() const {
    const std::wstring shown = rotation::Shown(set_, rotation_);
    return Entry(shown) ? shown : std::wstring(kDefaultTheme);
}

bool Library::IsPlugin(const std::wstring &ref) const {
    const WallpaperInfo *w = IsWallpaperId(ref) ? Wallpaper(ref) : nullptr;
    return w && w->kind == WallpaperKind::Plugin;
}

bool Library::DropRemovedPlugins() {
    auto &off = set_.disabledPlugins;
    const size_t before = off.size();
    off.erase(std::remove_if(off.begin(), off.end(), [&](const std::wstring &id) { return !IsPlugin(id); }), off.end());
    return off.size() != before;
}

std::wstring Library::PluginOf(const std::wstring &id) const {
    if (id == kDefaultTheme || !Entry(id)) return L"";
    const std::wstring ref = Own(id).wallpaper;
    return IsPlugin(ref) ? ref : L"";
}

theme::Theme Library::Own(const std::wstring &id) const {
    const uint64_t stamp = stores_.ThemeStamp(id);
    auto it = owns_.find(id);
    if (it == owns_.end() || it->second.first != stamp) {
        theme::Theme t;
        if (id == kDefaultTheme || !stores_.Store().LoadTheme(id, &t, nullptr)) t = theme::Default();
        it = owns_.insert_or_assign(id, std::make_pair(stamp, std::move(t))).first;
    }
    // The layers of a plugin's picture are the installed plugin's to say, not the theme's file.
    theme::Theme t = it->second.second;
    if (const WallpaperInfo *w = IsWallpaperId(t.wallpaper) ? Wallpaper(t.wallpaper) : nullptr; w && w->kind == WallpaperKind::Plugin)
        theme::TakePluginLayers(&t, w->pluginLayers, w->pluginLayersBehind, w->pluginLayersReplace);
    return t;
}

theme::Theme Library::Edited(const std::wstring &id) const { return theme::Edited(Own(id), set_.OverridesFor(id)); }

int Library::Modifications(const std::wstring &id) const {
    const ThemeOverrides &o = set_.OverridesFor(id);
    int n = (o.wallpaper ? 1 : 0) + (o.fit ? 1 : 0) + (o.focus ? 1 : 0) + (o.wake ? 1 : 0) + (o.wakeSeconds ? 1 : 0) +
            (o.brightness ? 1 : 0) + (o.blur ? 1 : 0) + (o.crossfade ? 1 : 0) + (o.material ? 1 : 0) + (o.greeting ? 1 : 0) +
            (o.greetingVolume ? 1 : 0) + (o.greetingSounds ? 1 : 0) + (o.music ? 1 : 0) + (o.musicVolume ? 1 : 0) +
            (o.musicCrossfade ? 1 : 0) + (o.order ? 1 : 0) + (o.wallpaperInteractive ? 1 : 0) + (o.still ? 1 : 0) +
            (int)o.wallpaperValues.size();
    for (const auto &[instance, io] : o.instances) n += (io.ref ? 1 : 0) + (io.visible ? 1 : 0) + (int)io.values.size();
    return n;
}

unsigned Library::Revision(const std::wstring &id) const {
    const auto it = revisions_.find(id);
    return std::max(sharedVersion_, it == revisions_.end() ? 0u : it->second);
}

void Library::Touched(const std::wstring &id) { revisions_[id] = ++version_; }

bool Library::LoadSkin(const std::wstring &component, skin::Skin *out) const {
    const auto it = skins_.find(component);
    if (it != skins_.end()) {
        *out = it->second;
        return true;
    }
    skin::Skin s;
    if (!stores_.Store().LoadComponent(component, &s, nullptr)) return false;
    *out = skins_[component] = s;
    return true;
}

void Library::RereadSettings() {
    // Its stamp first: a writing after it is then told apart from what is read here.
    stamp_ = stores_.SettingsStamp();
    std::wstring why;
    const bool was = read_;
    animelogon::Settings fresh;
    read_ = stores_.TryReadSettings(&fresh, &why);
    // A file that cannot be read now keeps what it held when last read or written here: the theme on
    // the logon screen, the themes in turn, are still shown as the file has them, not as the defaults
    // that stood in for it.
    set_ = read_ ? std::move(fresh) : kept_;
    // Said when it stops being read, not again at each try after.
    if (!read_ && was) ALOG(L"%s -- the settings are not saved until it can be read", why.c_str());
    kept_ = set_;
}

bool Library::SettingsChanged() const { return stores_.SettingsStamp() != stamp_; }

bool Library::Save() {
    refusal_ = Refusal::None;
    std::wstring text;
    if (!read_) {
        refusal_ = Refusal::Unreadable;
    } else {
        text = SerializeSettings(set_);
        if (ToUtf8(text).size() > kMaxSettingsBytes) refusal_ = Refusal::TooLarge;
    }
    if (refusal_ != Refusal::None) {
        // What the file held when it was last read or written here comes back, and so nothing is lost
        // from it: the edits since are undone. Steps to undo or redo held across them would bring them
        // back, so there are none.
        ALOG(L"settings.ini not saved: %s -- the change is undone",
             refusal_ == Refusal::Unreadable ? L"it could not be read" : L"it would be larger than allowed");
        set_ = kept_;
        undo_.clear();
        redo_.clear();
        gesture_ = 0;
        sharedVersion_ = ++version_;
        return false;
    }
    if (!stores_.WriteSettings(text)) return false;
    stamp_ = stores_.SettingsStamp();
    kept_ = set_;
    return true;
}

bool Library::CarrySettingsOnly(const ThemeOverrides &from, const std::wstring &to) {
    if (!from.greeting && !from.greetingVolume && !from.greetingSounds && !from.wallpaperInteractive && !from.still &&
        from.wallpaperValues.empty())
        return false;
    ThemeOverrides &o = set_.themeOverrides[to];
    o.greeting = from.greeting;
    o.greetingVolume = from.greetingVolume;
    o.greetingSounds = from.greetingSounds;
    o.wallpaperInteractive = from.wallpaperInteractive;
    o.still = from.still;
    o.wallpaperValues = from.wallpaperValues;
    Touched(to);
    return true;
}

bool Library::LoadScene(const std::wstring &id, scenegraph::Document *out) const {
    WallpaperInfo info; std::vector<uint8_t> bytes;
    return stores_.Store().LoadWallpaper(Edited(id).wallpaper,&info,nullptr) && info.kind == WallpaperKind::Scene &&
        !info.sceneLegacy && secure::ReadFileBytes(info.scenePath,&bytes,scenegraph::kMaxTextBytes) &&
        scenegraph::Parse(std::string_view((const char *)bytes.data(),bytes.size()),scenegraph::Mode::Stored,out,nullptr);
}

bool Library::LoadPlugin(const std::wstring &id, plugin::Manifest *out, WallpaperInfo *where) const {
    WallpaperInfo info;
    std::vector<uint8_t> bytes;
    std::wstring why;
    if (!stores_.Store().LoadWallpaper(Edited(id).wallpaper, &info, nullptr) || info.kind != WallpaperKind::Plugin ||
        info.pluginPath.empty() || !secure::ReadFileBytes(info.pluginPath, &bytes, package::kMaxPluginManifestBytes) ||
        !plugin::ParseManifest(std::string_view((const char *)bytes.data(), bytes.size()), out, &why))
        return false;
    if (where) *where = std::move(info);
    return true;
}

bool Library::LoadWeb(const std::wstring &id, websettings::Document *out, WallpaperInfo *where) const {
    WallpaperInfo info;
    std::vector<uint8_t> bytes;
    if (!stores_.Store().LoadWallpaper(Edited(id).wallpaper, &info, nullptr) || info.kind != WallpaperKind::Web ||
        info.webSettingsPath.empty() || !secure::ReadFileBytes(info.webSettingsPath, &bytes, websettings::kMaxBytes) ||
        !websettings::Parse(std::string_view((const char *)bytes.data(), bytes.size()), out, nullptr))
        return false;
    if (where) *where = std::move(info);
    return true;
}

// --- the library -----------------------------------------------------------------------

bool Library::Apply(const std::wstring &id, const std::wstring &monitor) {
    if (!Entry(id)) return false;
    const bool all = set_.monitorMode != MonitorMode::PerMonitor || monitor.empty() || monitor == L"all";
    if (!all && !IsTypedValueText(monitor)) return false;
    Used(id);
    if (all) {
        set_.theme = id;
        // Counted, so that the theme the rotation has moved on from can be chosen again.
        ++set_.themeChosen;
        if (monitor == L"all") set_.screens.clear();
        // Chosen by hand: the rotation shows it until its next move and goes on from there, or stops
        // when none of its lists holds it. Stopped, a theme a list holds starts it again from that
        // theme, when there is anything to move through.
        if (!rotation::Holds(set_, id)) set_.rotation = false;
        else if (!set_.rotation && rotation::Moves(set_)) set_.rotation = true;
    } else {
        set_.screens[monitor] = id;
    }
    return true;
}

std::vector<std::wstring> Library::InUse() const {
    std::vector<std::wstring> list{Current()};
    if (set_.monitorMode == MonitorMode::PerMonitor)
        for (const auto &[monitor, theme] : set_.screens) list.push_back(theme);
    return list;
}

// Called before `id` goes on the logon screen. What was there joins the list too if it was not
// in it (a settings.ini from before the list, or edited by hand), so that it can be chosen again.
void Library::Used(const std::wstring &id) {
    auto &r = set_.recent;
    for (const std::wstring &shown : InUse())
        if (Entry(shown) && std::find(r.begin(), r.end(), shown) == r.end()) r.push_back(shown);
    r.erase(std::remove(r.begin(), r.end(), id), r.end());
    r.insert(r.begin(), id);
    if (r.size() > kRecentMax) r.resize(kRecentMax);
}

std::vector<std::wstring> Library::Recent(size_t count) const {
    const std::vector<std::wstring> inUse = InUse();
    std::vector<std::wstring> order = set_.recent;
    for (const std::wstring &id : inUse)
        if (std::find(order.begin(), order.end(), id) == order.end()) order.push_back(id);
    std::vector<std::wstring> list;
    auto add = [&](const std::wstring &id) {
        if (Entry(id) && std::find(list.begin(), list.end(), id) == list.end()) list.push_back(id);
    };
    // What the logon screen shows is always offered, so that the menu can mark it.
    for (const std::wstring &id : order)
        if (std::find(inUse.begin(), inUse.end(), id) != inUse.end()) add(id);
    const size_t keep = std::max(count, list.size());
    for (const std::wstring &id : order)
        if (list.size() < keep) add(id);
    return list;
}

void Library::Forget(const std::wstring &id) {
    set_.recent.erase(std::remove(set_.recent.begin(), set_.recent.end(), id), set_.recent.end());
    set_.favorites.erase(std::remove(set_.favorites.begin(), set_.favorites.end(), id), set_.favorites.end());
    set_.themeOrder.erase(std::remove(set_.themeOrder.begin(), set_.themeOrder.end(), id), set_.themeOrder.end());
    set_.rotationThemes.erase(std::remove(set_.rotationThemes.begin(), set_.rotationThemes.end(), id), set_.rotationThemes.end());
    for (RotationPeriod &p : set_.rotationPeriods) p.themes.erase(std::remove(p.themes.begin(), p.themes.end(), id), p.themes.end());
    set_.themeOverrides.erase(id);
    if (set_.theme == id) set_.theme = kDefaultTheme;
    for (auto it = set_.screens.begin(); it != set_.screens.end();) it = it->second == id ? set_.screens.erase(it) : std::next(it);
    if (open_ == id) Close();
}

void Library::Move(const std::wstring &from, const std::wstring &to) {
    const auto it = set_.themeOverrides.find(from);
    if (it != set_.themeOverrides.end()) {
        ThemeOverrides o = it->second;
        set_.themeOverrides.erase(from);
        // An instance the person added makes way for a layer the new theme has under its id.
        const theme::Theme own = Own(to);
        for (const theme::Layer &l : own.layers) {
            const auto added = o.instances.find(l.id);
            if (added == o.instances.end() || !added->second.ref) continue;
            std::wstring id;
            for (int n = 2; id.empty() || own.Find(id) || own.FindLayer(id) || o.instances.count(id); ++n)
                id = l.id.substr(0, 13) + L"-" + std::to_wstring(n);
            const InstanceOverrides instance = added->second;
            o.instances.erase(added);
            o.instances[id] = instance;
            if (o.order) std::replace(o.order->begin(), o.order->end(), l.id, id);
        }
        set_.themeOverrides[to] = std::move(o);
    }
    if (set_.theme == from) set_.theme = to;
    for (auto &[monitor, theme] : set_.screens)
        if (theme == from) theme = to;
    for (std::wstring &id : set_.recent)
        if (id == from) id = to;
    for (std::wstring &id : set_.favorites)
        if (id == from) id = to;
    for (std::wstring &id : set_.themeOrder)
        if (id == from) id = to;
    for (std::wstring &id : set_.rotationThemes)
        if (id == from) id = to;
    for (RotationPeriod &p : set_.rotationPeriods)
        for (std::wstring &id : p.themes)
            if (id == from) id = to;
    if (open_ == from) open_ = to;
    Touched(to);
}

void Library::NamedBy(const std::wstring &t, std::set<std::wstring> *w, std::set<std::wstring> *c,
                      std::set<std::wstring> *brought) const {
    theme::Theme own;
    if (t == kDefaultTheme || stores_.Store().LoadTheme(t, &own, nullptr)) {
        if (t == kDefaultTheme) own = theme::Default();
        w->insert(own.wallpaper);
        for (const theme::Instance &i : own.components) {
            c->insert(i.ref);
            if (brought) brought->insert(i.ref);
        }
    }
    const ThemeOverrides &o = set_.OverridesFor(t);
    if (o.wallpaper) w->insert(*o.wallpaper);
    for (const auto &[instance, io] : o.instances)
        if (io.ref) c->insert(*io.ref);
}

std::vector<std::wstring> Library::PluginBrought(const std::wstring &plugin) const {
    std::vector<std::wstring> ids;
    const WallpaperInfo *w = IsPlugin(plugin) ? Wallpaper(plugin) : nullptr;
    std::vector<uint8_t> xml;
    plugin::Manifest m;
    std::wstring why;
    if (!w || w->pluginPath.empty() || !secure::ReadFileBytes(w->pluginPath, &xml, package::kMaxPluginManifestBytes) ||
        !plugin::ParseManifest(std::string_view((const char *)xml.data(), xml.size()), &m, &why))
        return ids;
    const std::string prefix = plugin::kComponentsDir, suffix = ".alcomp";
    for (const plugin::File &f : m.files) {
        if (f.path.size() <= prefix.size() + suffix.size() || f.path.compare(0, prefix.size(), prefix) != 0 ||
            f.path.compare(f.path.size() - suffix.size(), suffix.size(), suffix) != 0)
            continue;
        const std::string name = f.path.substr(prefix.size(), f.path.size() - prefix.size() - suffix.size());
        const std::wstring id = PluginComponentId(plugin, FromUtf8(name));
        if (std::any_of(components_.begin(), components_.end(), [&](const ComponentEntry &c) { return c.id == id; }))
            ids.push_back(id);
    }
    return ids;
}

void Library::OnlyUsedBy(const std::wstring &id, std::vector<std::wstring> *wallpapers,
                         std::vector<std::wstring> *components) const {
    std::set<std::wstring> mineW, mineC, mineBrought, otherW, otherC, others;
    NamedBy(id, &mineW, &mineC, &mineBrought);
    for (const ThemeEntry &e : themes_) others.insert(e.id);
    for (const auto &[t, o] : set_.themeOverrides) others.insert(t);
    others.erase(id);
    for (const std::wstring &t : others) NamedBy(t, &otherW, &otherC);
    for (const std::wstring &w : mineW)
        if (IsWallpaperId(w) && !otherW.count(w)) wallpapers->push_back(w);
    // A component goes with the theme only when it came with it: its theme.xml names it and the
    // person did not install it on their own. One added from the component library stays there.
    for (const std::wstring &c : mineBrought)
        if (IsComponentId(c) && !IsBuiltInComponent(c) && !IsStandalone(c) && !otherC.count(c)) components->push_back(c);
    // A plugin that goes -- its theme is deleted -- takes the components it brought to the library
    // that no other theme uses; those are the library's own (MarkStandalone) only so that deleting a
    // theme the person added one to does not take it.
    for (const std::wstring &w : *wallpapers)
        if (IsPlugin(w))
            for (const std::wstring &c : PluginBrought(w))
                if (!otherC.count(c) && std::find(components->begin(), components->end(), c) == components->end())
                    components->push_back(c);
}

std::vector<std::wstring> Library::PluginComponentsUnused(const std::wstring &plugin) const {
    std::set<std::wstring> w, c, all;
    for (const ThemeEntry &e : themes_) all.insert(e.id);
    for (const auto &[t, o] : set_.themeOverrides) all.insert(t);
    for (const std::wstring &t : all) NamedBy(t, &w, &c);
    std::vector<std::wstring> unused;
    for (const std::wstring &id : PluginBrought(plugin))
        if (!c.count(id)) unused.push_back(id);
    return unused;
}

// --- the theme open on its page ------------------------------------------------------------

bool Library::Open(const std::wstring &id) {
    if (!Entry(id)) return false;
    if (open_ != id) {
        open_ = id;
        undo_.clear();
        redo_.clear();
        gesture_ = 0;
    }
    return true;
}

void Library::Close() {
    open_.clear();
    undo_.clear();
    redo_.clear();
    gesture_ = 0;
}

ThemeOverrides &Library::Overrides() { return set_.themeOverrides[open_]; }

void Library::Step(int gesture) {
    if (gesture != 0 && gesture == gesture_) return;  // the same drag or slider as before
    gesture_ = gesture;
    undo_.push_back(set_.OverridesFor(open_));
    if (undo_.size() > 200) undo_.erase(undo_.begin());
    dropped_ = std::exchange(redo_, {});
}

void Library::Tidy() { Tidy(open_); }

void Library::Tidy(const std::wstring &id) {
    const auto it = set_.themeOverrides.find(id);
    if (it != set_.themeOverrides.end()) {
        auto &instances = it->second.instances;
        for (auto i = instances.begin(); i != instances.end();) i = Empty(i->second) ? instances.erase(i) : std::next(i);
        TidyOrder(id, &it->second);
        if (Empty(it->second)) set_.themeOverrides.erase(it);
    }
    Touched(id);
}

void Library::TidyOrder(const std::wstring &id, ThemeOverrides *o) const {
    if (!o->order) return;
    // Written out whole, as they are drawn, the theme's layers among them: an instance removed since
    // leaves it, one it did not name is put where it is drawn now, over the rest.
    const theme::Theme own = Own(id);
    std::vector<std::wstring> drawn = WithLayers(own, *o).Stack();
    ThemeOverrides without = *o;
    without.order.reset();
    if (drawn == WithLayers(own, without).Stack()) o->order.reset();
    else o->order = std::move(drawn);
}

std::map<std::wstring, std::vector<std::wstring>> Library::FileUsers() const {
    std::map<std::wstring, std::vector<std::wstring>> users;
    for (const ThemeEntry &e : themes_) {
        std::set<std::wstring> named;
        for (const theme::Instance &i : Edited(e.id).components)
            for (const auto &[key, value] : i.sets)
                if (files::IsFileId(value)) named.insert(value);
        // A plugin's file setting (plugin.h), which only the user's value sets.
        for (const auto &[key, value] : set_.OverridesFor(e.id).wallpaperValues)
            if (files::IsFileId(value)) named.insert(value);
        for (const std::wstring &id : named) users[id].push_back(e.id);
    }
    return users;
}

std::vector<std::wstring> Library::PicturesOf(const std::wstring &id, const std::wstring &exceptInstance,
                                              const std::wstring &exceptKey) const {
    std::vector<std::wstring> named;
    for (const theme::Instance &i : Edited(id).components) {
        skin::Skin skin;
        if (!LoadSkin(i.ref, &skin)) continue;
        for (const skin::Setting &s : skin.settings) {
            if (s.kind != skin::SettingKind::Picture || (i.id == exceptInstance && s.id == exceptKey)) continue;
            const auto value = i.sets.find(s.id);
            if (value != i.sets.end() && files::IsFileId(value->second) &&
                std::find(named.begin(), named.end(), value->second) == named.end())
                named.push_back(value->second);
        }
    }
    return named;
}

bool Library::RoomForPicture(const std::wstring &instance, const std::wstring &key, const std::wstring &picture) const {
    const std::vector<std::wstring> others = PicturesOf(open_, instance, key);
    return std::find(others.begin(), others.end(), picture) != others.end() || others.size() < package::kMaxPictures;
}

size_t Library::PicturesKept(const std::wstring &id) const {
    size_t kept = 0;
    for (const std::wstring &picture : PicturesOf(id)) {
        files::File f;
        kept += stores_.LoadPicture(picture, &f) ? 1 : 0;
    }
    return kept;
}

std::set<std::wstring> Library::NamedFiles() const {
    std::set<std::wstring> named;
    auto add = [&named](const std::wstring &value) {
        if (files::IsFileId(value)) named.insert(value);
    };
    for (const auto &[id, themes] : FileUsers()) named.insert(id);
    for (const ThemeEntry &e : themes_) {
        const theme::Theme own = Own(e.id);
        for (const std::wstring &file : MusicFiles(own.music)) add(file);
        for (const theme::GreetingSound &s : own.greeting.sounds) add(s.ref);
        for (const theme::Layer &l : own.layers) add(l.shape);
    }
    for (const auto &[theme, o] : set_.themeOverrides) {
        for (const auto &[instance, i] : o.instances)
            for (const auto &[key, value] : i.values) add(value);
        for (const auto &[key, value] : o.wallpaperValues) add(value);
        if (o.greetingSounds)
            for (const std::wstring &sound : *o.greetingSounds) add(sound);
        if (o.music)
            for (const std::wstring &file : MusicFiles(*o.music)) add(file);
        if (o.still) add(*o.still);
    }
    return named;
}

namespace {

// A file of the staging, written as the person; never one already there.
bool WriteNew(const std::wstring &path, const void *bytes, size_t size) {
    const HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD wrote = 0;
    const bool ok = WriteFile(h, bytes, (DWORD)size, &wrote, nullptr) && wrote == size;
    CloseHandle(h);
    return ok;
}

}  // namespace

bool PictureBin::Keep(const std::wstring &id) {
    files::File info;
    std::vector<uint8_t> bitmap;
    if (!files::LoadPictureInfo(id, &info) || !secure::ReadFileBytes(info.path, &bitmap, (size_t)files::kMaxPictureFileBytes) ||
        !files::IsPictureFile(bitmap.data(), bitmap.size()) || Sha256Of(bitmap.data(), bitmap.size()) != id)
        return false;
    Drop(id);
    if (kept_.size() >= kMaxKept) kept_.erase(kept_.begin());
    kept_.push_back({id, std::move(bitmap), std::move(info)});
    return true;
}

bool PictureBin::Has(const std::wstring &id) const {
    return std::any_of(kept_.begin(), kept_.end(), [&id](const Kept &k) { return k.id == id; });
}

bool PictureBin::Stage(const std::wstring &id, const std::wstring &dir) const {
    const auto it = std::find_if(kept_.begin(), kept_.end(), [&id](const Kept &k) { return k.id == id; });
    if (it == kept_.end()) return false;
    const std::string ini = files::Serialize(it->info);
    return WriteNew(dir + L"\\picture.bmp", it->bitmap.data(), it->bitmap.size()) && WriteNew(dir + L"\\file.ini", ini.data(), ini.size());
}

void PictureBin::Drop(const std::wstring &id) {
    kept_.erase(std::remove_if(kept_.begin(), kept_.end(), [&id](const Kept &k) { return k.id == id; }), kept_.end());
}

PictureMoves PicturesMoved(const std::set<std::wstring> &before, const std::set<std::wstring> &after,
                           const std::function<bool(const std::wstring &)> &picture, const PictureBin &bin) {
    PictureMoves moves;
    for (const std::wstring &id : before)
        if (!after.count(id) && picture(id)) moves.remove.push_back(id);
    for (const std::wstring &id : after)
        if (!before.count(id) && bin.Has(id) && !picture(id)) moves.restore.push_back(id);
    return moves;
}

int Library::ForgetFont(const std::wstring &id) {
    if (!files::IsFileId(id)) return 0;
    int changed = 0;
    for (const ThemeEntry &e : themes_) {
        const theme::Theme edited = Edited(e.id);
        bool touched = false;
        for (const theme::Instance &i : edited.components) {
            for (const auto &[key, value] : i.sets) {
                if (value != id) continue;
                // What the value would be without the user's: the theme's own, or the component's
                // default. Where that is already the default font, the user's value just goes.
                ThemeOverrides without = set_.OverridesFor(e.id);
                without.instances[i.id].values.erase(key);
                const theme::Theme base = theme::Edited(Own(e.id), without);
                const theme::Instance *bi = base.Find(i.id);
                skin::Skin skin;
                const std::wstring was = LoadSkin(i.ref, &skin) ? ValueFor(skin, bi ? bi->sets : skin::Values{}, key) : id;
                if (!touched && e.id == open_) Step(0);
                touched = true;
                skin::Values &values = set_.themeOverrides[e.id].instances[i.id].values;
                if (SameValue(was, L"")) values.erase(key);
                else values[key] = L"";
            }
        }
        // A plugin's font setting goes back to the plugin's own font, which is its default.
        if (const auto o = set_.themeOverrides.find(e.id); o != set_.themeOverrides.end()) {
            skin::Values &values = o->second.wallpaperValues;
            for (auto it = values.begin(); it != values.end();) {
                if (!SameValue(it->second, id)) {
                    ++it;
                    continue;
                }
                if (!touched && e.id == open_) Step(0);
                touched = true;
                it = values.erase(it);
            }
        }
        if (!touched) continue;
        Tidy(e.id);
        ++changed;
    }
    return changed;
}

bool Library::SetValue(const std::wstring &instance, const std::wstring &key, const std::wstring &value, int gesture) {
    if (open_.empty() || !IsTypedValueText(value)) return false;
    if (plugin::Manifest m; instance == L"wallpaper" && LoadPlugin(open_, &m)) {
        // One of its part instances' (plugin.h Instance): where it goes, kept as written with no default
        // to fall back to (without all four the plugin places the part itself), or one of its own
        // settings. Which part an added instance is, is AddPart's to say.
        if (std::wstring id, what; plugin::IsPartKey(key, &id, &what)) {
            if (what == L"part" || !plugin::AcceptsPartValue(m, key, value)) return false;
            const std::vector<plugin::Instance> all = plugin::Instances(m, Overrides().wallpaperValues);
            const auto in = std::find_if(all.begin(), all.end(), [&](const plugin::Instance &x) { return x.id == id; });
            if (in == all.end()) return false;
            Step(gesture);
            auto &values = Overrides().wallpaperValues;
            values[key] = value;
            // A unique choice another instance of the part holds goes to that one in exchange, so that
            // no two hold it and the person can swap them in one step. A shared option is no one's.
            if (const plugin::Setting *s = in->part->FindSetting(what); s && s->unique && !s->shared.count(value)) {
                const std::wstring was = in->values.at(what);
                for (const plugin::Instance &other : all)
                    if (other.kind == in->kind && other.id != id && other.values.at(what) == value) values[other.id + L"." + what] = was;
            }
            Tidy();
            return true;
        }
        const plugin::Setting *s = m.FindSetting(key);
        if (!s || !plugin::Accepts(*s, value)) return false;
        // A file setting names one of the library's files of its kind, or none for the plugin's own.
        if (files::File f; !s->file.empty() && !value.empty() &&
                           !(s->file == L"audio" ? stores_.LoadFile(value, &f) : stores_.LoadFont(value, &f)))
            return false;
        // A value kept under the id an earlier version gave the setting goes too: this one is newer.
        auto without = set_.OverridesFor(open_).wallpaperValues;
        without.erase(key);
        for (const auto &[from, to] : m.migrate)
            if (to == key) without.erase(from);
        const std::wstring was = plugin::ValueOf(m, without, key);
        Step(gesture);
        auto &values = Overrides().wallpaperValues;
        for (const auto &[from, to] : m.migrate)
            if (to == key) values.erase(from);
        if (SameValue(was, value)) values.erase(key);
        else values[key] = value;
        Tidy();
        return true;
    }
    if (websettings::Document d; instance == L"wallpaper" && LoadWeb(open_, &d)) {
        // A web wallpaper's setting (websettings.h), as the page's controls write it: a switch "on" or
        // "off", a colour with an opaque alpha.
        const websettings::Setting *s = d.Find(key);
        if (!s || s->kind == websettings::Kind::Note) return false;
        std::wstring v = value;
        if (s->kind == websettings::Kind::Toggle && (v == L"on" || v == L"off")) v = v == L"on" ? L"true" : L"false";
        if (s->kind == websettings::Kind::Color) {
            if (v.size() == 9 && (v.compare(7, 2, L"ff") == 0 || v.compare(7, 2, L"FF") == 0)) v.resize(7);
            std::transform(v.begin(), v.end(), v.begin(), [](wchar_t c) { return (wchar_t)towupper(c); });
        }
        if (!websettings::Accepts(*s, v)) return false;
        // A file setting names a file the library keeps for a page, of a kind it takes: a picture where
        // it asks for one, a video or a sound where it asks for a video, any of them where it says
        // nothing; or none, for the page's own.
        if (files::File f; s->kind == websettings::Kind::File && !v.empty()) {
            const bool media = stores_.LoadMedia(v, &f), sound = !media && stores_.LoadFile(v, &f);
            if (!media && !sound) return false;
            if (s->accept == L"image" && f.kind != files::Kind::Image) return false;
            if (s->accept == L"video" && f.kind == files::Kind::Image) return false;
        }
        Step(gesture);
        auto &values = Overrides().wallpaperValues;
        if (v == s->fallback) values.erase(key);
        else values[key] = v;
        Tidy();
        return true;
    }
    if (instance == L"wallpaper") {
        scenegraph::Document doc; if (!LoadScene(open_,&doc) || !scenegraph::Accepts(doc,key,value)) return false;
        // A picture setting takes the scene's own picture or one of the library's picture wallpapers.
        if (const scenegraph::Setting *s = doc.FindSetting(key); s && s->image && value != s->base.fallback) {
            const WallpaperInfo *chosen = Wallpaper(value);
            if (!chosen || chosen->kind != WallpaperKind::Image) return false;
        }
        auto without = set_.OverridesFor(open_).wallpaperValues; without.erase(key);
        const auto was = scenegraph::ValueOf(doc,without,key);
        Step(gesture); auto &values = Overrides().wallpaperValues;
        if (SameValue(was,value)) values.erase(key); else values[key] = value;
        Tidy(); return true;
    }
    const theme::Theme edited = Edited(open_);
    const theme::Instance *i = edited.Find(instance);
    skin::Skin skin;
    if (!i || !LoadSkin(i->ref, &skin)) return false;
    // A setting offered in place of the one value it feeds (StandsFor) writes that value where the
    // setting does not take what is asked (a narrower range, fewer options), and where the theme
    // itself sets the value, which wins over any setting.
    const std::vector<skin::Part> parts = skin.Find(key) ? skin::Parts(skin) : std::vector<skin::Part>();
    if (const skin::Setting *setting = skin.Find(key))
        if (const skin::Adjustment *only = StandsFor(skin, parts, *setting)) {
            const theme::Theme theirs = Own(open_);
            const theme::Instance *own = theirs.Find(instance);
            const bool themeSetsIt = own && own->sets.count(only->key);
            if ((themeSetsIt || !skin::IsValue(*setting, value)) && skin::Accepts(skin, only->key, value))
                return SetValue(instance, only->key, value, gesture);
        }
    if (!skin::Accepts(skin, key, value)) return false;
    // What the theme gives `key` without this edit. A built-in component's value kept under the key
    // it had before format 2 (OldKeys) is this edit's too: it goes with it.
    const std::vector<std::wstring> old = OldKeys(i->ref, key);
    ThemeOverrides without = set_.OverridesFor(open_);
    without.instances[instance].values.erase(key);
    for (const std::wstring &k : old) without.instances[instance].values.erase(k);
    const theme::Theme base = theme::Edited(Own(open_), without);
    const theme::Instance *bi = base.Find(instance);
    const std::wstring was = ValueFor(skin, bi ? bi->sets : skin::Values{}, key);

    Step(gesture);
    skin::Values &values = Overrides().instances[instance].values;
    for (const std::wstring &k : old) values.erase(k);
    if (SameValue(was, value)) values.erase(key);
    else values[key] = value;
    if (skin.Find(key))
        for (const std::wstring &k : skin::AdjustmentsOf(skin, key)) values.erase(k);
    Tidy();
    return true;
}

std::wstring Library::AddPart(const std::wstring &part) {
    plugin::Manifest m;
    if (open_.empty() || !LoadPlugin(open_, &m)) return {};
    std::wstring id;
    std::map<std::wstring, std::wstring> start;
    if (!plugin::NextInstance(m, Overrides().wallpaperValues, part, &id, &start)) return {};
    Step(0);
    auto &values = Overrides().wallpaperValues;
    // Nothing left over from an instance of the same id removed before.
    for (auto it = values.begin(); it != values.end();) it = it->first.rfind(id + L".", 0) == 0 ? values.erase(it) : std::next(it);
    values[id + L".part"] = part;
    for (const auto &[setting, value] : start) values[id + L"." + setting] = value;
    Tidy();
    return id;
}

bool Library::RemovePart(const std::wstring &instance) {
    plugin::Manifest m;
    if (open_.empty() || !LoadPlugin(open_, &m)) return false;
    const std::vector<plugin::Instance> all = plugin::Instances(m, Overrides().wallpaperValues);
    if (std::none_of(all.begin(), all.end(), [&](const plugin::Instance &x) { return x.id == instance && x.added; })) return false;
    Step(0);
    auto &values = Overrides().wallpaperValues;
    for (auto it = values.begin(); it != values.end();) it = it->first.rfind(instance + L".", 0) == 0 ? values.erase(it) : std::next(it);
    Tidy();
    return true;
}

bool Library::ClearValues(const std::wstring &instance, const std::vector<std::wstring> &keys, int gesture) {
    if (open_.empty()) return false;
    if (plugin::Manifest m; instance == L"wallpaper" && LoadPlugin(open_, &m)) {
        Step(gesture);
        auto &values = Overrides().wallpaperValues;
        for (const auto &key : keys) {
            values.erase(key);
            for (const auto &[from, to] : m.migrate)
                if (to == key) values.erase(from);
        }
        Tidy();
        return true;
    }
    if (instance == L"wallpaper") {
        scenegraph::Document doc;
        if (websettings::Document d; !LoadScene(open_, &doc) && !LoadWeb(open_, &d)) return false;
        Step(gesture); for (const auto &key : keys) Overrides().wallpaperValues.erase(key);
        Tidy(); return true;
    }
    const theme::Theme edited = Edited(open_);
    const theme::Instance *i = edited.Find(instance);
    if (!i) return false;
    skin::Skin skin;
    const bool loaded = LoadSkin(i->ref, &skin);
    Step(gesture);
    auto &instances = Overrides().instances;
    const auto it = instances.find(instance);
    if (it != instances.end()) {
        for (const std::wstring &key : keys) {
            it->second.values.erase(key);
            for (const std::wstring &k : OldKeys(i->ref, key)) it->second.values.erase(k);
            // Putting back a panel's position also puts back the setting that placed it.
            if (!loaded || skin.Find(key)) continue;
            for (const skin::Setting &s : skin.settings) {
                if (!Folded(skin, s.id)) continue;
                const std::vector<std::wstring> fed = skin::AdjustmentsOf(skin, s.id);
                if (std::find(fed.begin(), fed.end(), key) != fed.end()) it->second.values.erase(s.id);
            }
        }
    }
    Tidy();
    return true;
}

bool Library::SetVisible(const std::wstring &instance, bool visible) {
    if (open_.empty() || !Edited(open_).Find(instance)) return false;
    ThemeOverrides without = set_.OverridesFor(open_);
    without.instances[instance].visible.reset();
    const theme::Instance *bi = theme::Edited(Own(open_), without).Find(instance);
    const bool was = bi ? bi->visible : true;
    Step(0);
    InstanceOverrides &io = Overrides().instances[instance];
    if (visible == was) io.visible.reset();
    else io.visible = visible;
    Tidy();
    return true;
}

std::wstring Library::AddInstance(const std::wstring &component, std::optional<size_t> to) {
    return open_.empty() ? L"" : AddInstanceTo(open_, component, to);
}

std::wstring Library::AddInstanceTo(const std::wstring &target, const std::wstring &component, std::optional<size_t> to) {
    skin::Skin skin;
    if (!Entry(target) || !LoadSkin(component, &skin)) return L"";
    const theme::Theme own = Own(target), edited = Edited(target);
    if (edited.components.size() >= theme::kMaxInstances) return L"";
    // An instance id names the component where it can, a built-in one's "_" written "-" (instance ids
    // take no "_"); an imported one goes by its id's start.
    std::wstring stem = component;
    std::replace(stem.begin(), stem.end(), L'_', L'-');
    if (!theme::IsInstanceId(stem)) stem = L"c" + component.substr(0, 8);
    const ThemeOverrides &o = set_.OverridesFor(target);
    auto taken = [&](const std::wstring &id) {
        return own.Find(id) || own.FindLayer(id) || edited.Find(id) || o.instances.count(id) || id == L"wallpaper" || id == L"fit";
    };
    std::wstring id = stem;
    for (int n = 2; taken(id) && n < 100; ++n) id = stem + L"-" + std::to_wstring(n);
    if (taken(id) || !theme::IsInstanceId(id)) return L"";
    std::vector<std::wstring> order = WithLayers(own, o).Stack();
    // On the open theme's page it is a step to undo; added to another theme, it is not.
    if (target == open_) Step(0);
    ThemeOverrides &mine = set_.themeOverrides[target];
    mine.instances[id].ref = component;
    // What it starts with over its defaults, as of today: a countdown's date still ahead.
    SYSTEMTIME today{};
    GetLocalTime(&today);
    for (const auto &[key, value] : StartingValues(component, today))
        if (skin::Accepts(skin, key, value)) mine.instances[id].values[key] = value;
    // Over all the others, and the layers. Tidy drops the order again where it is the one they have anyway.
    order.push_back(id);
    mine.order = std::move(order);
    if (to) mine.order = OrderWith(target, id, *to);
    Tidy(target);
    return id;
}

bool Library::MarkStandalone(const std::wstring &component) {
    if (!IsComponentId(component) || IsBuiltInComponent(component)) return false;
    auto &list = set_.standaloneComponents;
    if (std::find(list.begin(), list.end(), component) != list.end()) return false;
    if (list.size() >= kStandaloneComponentsMax) return false;
    list.push_back(component);
    return true;
}

bool Library::ForgetComponent(const std::wstring &component) {
    auto &list = set_.standaloneComponents;
    const auto gone = std::remove(list.begin(), list.end(), component);
    if (gone == list.end()) return false;
    list.erase(gone, list.end());
    return true;
}

bool Library::IsStandalone(const std::wstring &component) const {
    const auto &list = set_.standaloneComponents;
    return std::find(list.begin(), list.end(), component) != list.end();
}

std::vector<std::wstring> Library::ComponentUsers(const std::wstring &component) const {
    std::vector<std::wstring> users;
    for (const ThemeEntry &e : themes_)
        for (const theme::Instance &i : Edited(e.id).components)
            if (i.ref == component) {
                users.push_back(e.id);
                break;
            }
    return users;
}

std::wstring Library::BroughtBy(const std::wstring &component) const {
    if (IsBuiltInComponent(component) || IsStandalone(component)) return L"";
    for (const ThemeEntry &e : themes_) {
        if (e.builtIn) continue;
        for (const theme::Instance &i : Own(e.id).components)
            if (i.ref == component) return e.id;
    }
    return L"";
}

bool Library::CameWithPlugin(const std::wstring &component) const {
    const std::wstring theme = BroughtBy(component);
    if (!theme.empty() && !PluginOf(theme).empty()) return true;
    return std::any_of(wallpapers_.begin(), wallpapers_.end(), [&](const WallpaperInfo &w) {
        if (w.kind != WallpaperKind::Plugin) return false;
        const std::vector<std::wstring> brought = PluginBrought(w.id);
        return std::find(brought.begin(), brought.end(), component) != brought.end();
    });
}

bool Library::RemoveInstance(const std::wstring &instance) {
    if (open_.empty() || Own(open_).Find(instance)) return false;
    const auto &instances = set_.OverridesFor(open_).instances;
    if (!instances.count(instance)) return false;
    Step(0);
    Overrides().instances.erase(instance);
    Tidy();
    return true;
}

bool Library::MoveTo(const std::wstring &item, size_t to) {
    if (open_.empty()) return false;
    std::vector<std::wstring> order = OrderWith(open_, item, to);
    if (order.empty() || order == WithLayers(Own(open_), set_.OverridesFor(open_)).Stack()) return false;
    Step(0);
    Overrides().order = std::move(order);
    Tidy();
    return true;
}

std::vector<std::wstring> Library::OrderWith(const std::wstring &id, const std::wstring &item, size_t to) const {
    const theme::Theme own = Own(id), edited = Edited(id);
    std::vector<std::wstring> stack = theme::Moved(edited, item, to);
    // Without its own wallpaper, the layers it does not show stay where they are among them.
    if (!stack.empty() && edited.layers.empty() && !own.layers.empty()) stack = Restacked(WithLayers(own, set_.OverridesFor(id)), stack, item);
    return stack;
}

std::vector<Library::StackItem> Library::StackOf(const theme::Theme &edited) const {
    const std::vector<std::wstring> ids = edited.Stack();
    std::vector<StackItem> items(ids.size());
    std::vector<bool> drawn(ids.size());
    const bool pass = stores_.LayersPass(open_);
    for (size_t n = 0; n < ids.size(); ++n) {
        items[n].id = ids[n];
        items[n].layer = edited.FindLayer(ids[n]) != nullptr;
        const theme::Instance *i = edited.Find(ids[n]);
        skin::Skin skin;
        drawn[n] = items[n].layer || (i && i->visible && LoadSkin(i->ref, &skin));
        theme::MoveRange(edited, ids[n], &items[n].lowest, &items[n].highest);
        if (pass) items[n].lowest = 0, items[n].highest = ids.size() - 1;
    }
    for (size_t n = 0; n < ids.size(); ++n) {
        size_t down = n, up = n;
        while (down > 0 && !drawn[--down]) {}
        while (up + 1 < ids.size() && !drawn[++up]) {}
        items[n].backward = std::max(down, items[n].lowest);
        items[n].forward = std::min(up, items[n].highest);
    }
    return items;
}

// A target's own instances (its theme.xml) cannot be removed, only hidden, and hidden ones still
// count towards the 8. So each wanted instance takes the place of one of the target's own where one
// is left -- the same instance id and component first, then the same component, then any -- and
// only the rest are added; the target's own that are left over are hidden. That never needs more
// than 8, as neither side has more. An instance given another component starts without its
// theme's values. One that keeps its component keeps them under the overrides, so a value the
// target's theme sets and the source does not is overridden with the value the source shows.
// They are drawn in the source's order, over the target's own that are left over and hidden. The target's
// layers belong to its wallpaper and stay, each over the topmost of the target's own instances it lies over
// now.
ThemeOverrides Library::ComponentsFor(const std::wstring &target, const std::vector<theme::Instance> &from) const {
    ThemeOverrides o = set_.OverridesFor(target);
    // What the source's plates are made of is its theme's, not theirs: the target's are made of it too.
    std::vector<theme::Instance> want = from;
    std::wstring material;
    for (theme::Instance &i : want)
        if (const auto its = i.sets.find(skin::kThemeMaterial); its != i.sets.end()) material = its->second, i.sets.erase(its);
    if (!want.empty()) {
        if (material == Own(target).material) o.material.reset();
        else o.material = material;
    }
    o.instances.clear();
    o.order.reset();
    std::vector<std::wstring> order;
    const theme::Theme own = Own(target);
    const size_t count = own.components.size();
    std::vector<int> placed(want.size(), -1);
    std::vector<bool> taken(count, false);
    auto place = [&](auto fits) {
        for (size_t w = 0; w < want.size(); ++w) {
            if (placed[w] >= 0) continue;
            for (size_t i = 0; i < count; ++i) {
                if (taken[i] || !fits(want[w], own.components[i])) continue;
                placed[w] = (int)i;
                taken[i] = true;
                break;
            }
        }
    };
    place([](const theme::Instance &w, const theme::Instance &i) { return w.id == i.id && w.ref == i.ref; });
    place([](const theme::Instance &w, const theme::Instance &i) { return w.ref == i.ref; });
    place([](const theme::Instance &, const theme::Instance &) { return true; });

    std::set<std::wstring> ids;
    for (const theme::Instance &i : own.components) ids.insert(i.id);
    for (const theme::Layer &l : own.layers) ids.insert(l.id);
    for (size_t w = 0; w < want.size(); ++w) {
        const theme::Instance &source = want[w];
        InstanceOverrides io;
        if (placed[w] < 0) {
            // Added under the source's instance id where the target has no such instance.
            std::wstring id = source.id;
            for (int n = 2; ids.count(id) && n < 100; ++n) id = source.id.substr(0, 13) + L"-" + std::to_wstring(n);
            ids.insert(id);
            io.ref = source.ref;
            if (!source.visible) io.visible = false;
            io.values = source.sets;
            o.instances[id] = std::move(io);
            order.push_back(id);
            continue;
        }
        const theme::Instance &mine = own.components[placed[w]];
        order.push_back(mine.id);
        const bool swapped = source.ref != mine.ref;
        if (swapped) io.ref = source.ref;
        if (source.visible != mine.visible) io.visible = source.visible;
        const skin::Values none;
        const skin::Values &base = swapped ? none : mine.sets;
        for (const auto &[key, value] : source.sets) {
            const auto it = base.find(key);
            if (it == base.end() || !SameValue(it->second, value)) io.values[key] = value;
        }
        skin::Skin skin;
        if (!base.empty() && LoadSkin(source.ref, &skin)) {
            for (const auto &[key, value] : base) {
                if (source.sets.count(key)) continue;
                const std::wstring shown = ValueFor(skin, source.sets, key);
                if (!shown.empty() && !SameValue(shown, value)) io.values[key] = shown;
            }
        }
        if (!Empty(io)) o.instances[mine.id] = std::move(io);
    }
    std::vector<std::wstring> under;
    for (size_t i = 0; i < count; ++i) {
        if (taken[i]) continue;
        if (own.components[i].visible) o.instances[own.components[i].id].visible = false;
        under.push_back(own.components[i].id);
    }
    order.insert(order.begin(), under.begin(), under.end());
    o.order = std::move(order);
    ThemeOverrides before;
    before.order = set_.OverridesFor(target).order;
    before.wallpaperValues = set_.OverridesFor(target).wallpaperValues;  // where a plugin's layers stand until an order says
    o.order = WithLayers(theme::Edited(own, before), o).Stack();
    TidyOrder(target, &o);
    return o;
}

int Library::CopyComponents(const std::vector<std::wstring> &targets) {
    if (open_.empty()) return 0;
    // An instance whose component is missing is drawn nowhere, so it is not spread to others.
    std::vector<theme::Instance> want;
    skin::Skin skin;
    for (const theme::Instance &i : Edited(open_).components)
        if (LoadSkin(i.ref, &skin)) want.push_back(i);
    const std::map<std::wstring, ThemeOverrides> before = set_.themeOverrides;
    std::set<std::wstring> changed;
    for (const std::wstring &target : targets) {
        if (target == open_ || !Entry(target) || changed.count(target)) continue;
        ThemeOverrides o = ComponentsFor(target, want);
        if (Empty(o)) set_.themeOverrides.erase(target);
        else set_.themeOverrides[target] = std::move(o);
        changed.insert(target);
    }
    if (ToUtf8(SerializeSettings(set_)).size() > kMaxSettingsBytes) {
        set_.themeOverrides = before;
        return -1;
    }
    for (const std::wstring &target : changed) Touched(target);
    return (int)changed.size();
}

bool Library::SetWallpaper(const std::wstring &ref, const Rechosen *rechosen) {
    if (open_.empty() || !IsWallpaperRef(ref) || (IsWallpaperId(ref) && !Wallpaper(ref))) return false;
    // A plugin's theme keeps its plugin, and no other theme takes one (PluginOf).
    if (!PluginOf(open_).empty() || IsPlugin(ref)) return false;
    Step(0);
    const theme::Theme own = Own(open_);
    // The values chosen for the old wallpaper that the person has not changed follow the new one: a
    // value the person never set, or set to just what was chosen (as an earlier change of wallpaper
    // sets it). One the new wallpaper wants nothing for goes back to what the component shows with
    // nothing chosen. A value the theme's author gave -- one its theme.xml has other than would be
    // chosen for its own wallpaper -- stays as it is.
    const theme::Theme before = Edited(open_);
    if (rechosen)
        for (const auto &[instance, picks] : rechosen->instances) {
            const theme::Instance *base = own.Find(instance);
            const theme::Instance *shown = before.Find(instance);
            skin::Skin skin;
            if (!shown || !LoadSkin(shown->ref, &skin)) continue;
            // Another component in its place: the theme's values were for the one it replaced. A built-in
            // component's values under the keys it had before format 2 are read, and kept, under its
            // keys now (Migrated), so what is chosen here is not hidden behind an old key.
            const skin::Values theirs = base && base->ref == shown->ref ? Migrated(base->ref, base->sets) : skin::Values{};
            if (const auto io = Overrides().instances.find(instance); io != Overrides().instances.end())
                io->second.values = Migrated(shown->ref, io->second.values);
            std::set<std::wstring> keys;
            for (const auto &[key, value] : picks.was) keys.insert(key);
            for (const auto &[key, value] : picks.now) keys.insert(key);
            auto chosen = [](const skin::Values &v, const std::wstring &key) {
                const auto it = v.find(key);
                return it == v.end() ? std::wstring() : it->second;
            };
            for (const std::wstring &key : keys) {
                const std::wstring themeGives = ValueFor(skin, theirs, key);
                const std::wstring nothing = ValueFor(skin, autocolor::Untouched(skin, theirs), key);
                const auto written = theirs.find(key);
                const std::wstring ownPick = chosen(picks.own, key), was = chosen(picks.was, key), now = chosen(picks.now, key);
                if (written != theirs.end() && (ownPick.empty() || !SameValue(written->second, ownPick))) continue;
                skin::Values &mine = Overrides().instances[instance].values;
                const auto given = mine.find(key);
                if (given != mine.end() && !SameValue(given->second, !was.empty() ? was : nothing)) continue;
                const std::wstring wanted = !now.empty() ? now : nothing;
                if (wanted.empty() || SameValue(wanted, themeGives)) mine.erase(key);
                else mine[key] = wanted;
            }
        }
    if (ref != before.wallpaper) {
        Overrides().wallpaperValues.clear();
        // The theme's focal point is a point of its own wallpaper; another one starts in the middle.
        if (ref == own.wallpaper || own.focus == Focus{}) Overrides().focus.reset();
        else Overrides().focus = Focus{};
    }
    if (ref == own.wallpaper) Overrides().wallpaper.reset();
    else Overrides().wallpaper = ref;
    Tidy();
    return true;
}

bool Library::SetFit(Scaling fit) {
    if (open_.empty()) return false;
    Step(0);
    if (fit == Own(open_).fit) Overrides().fit.reset();
    else Overrides().fit = fit;
    Tidy();
    return true;
}

bool Library::SetFocus(Focus focus, int gesture) {
    if (open_.empty() || !(focus.x >= 0.0f && focus.x <= 1.0f && focus.y >= 0.0f && focus.y <= 1.0f)) return false;
    Step(gesture);
    // Kept to thousandths, as settings.ini writes it.
    focus = {std::round(focus.x * 1000.0f) / 1000.0f, std::round(focus.y * 1000.0f) / 1000.0f};
    const Focus own = Own(open_).focus;
    if (std::fabs(focus.x - own.x) < 0.0005f && std::fabs(focus.y - own.y) < 0.0005f) Overrides().focus.reset();
    else Overrides().focus = focus;
    Tidy();
    return true;
}

bool Library::SetWake(WakeStyle style) {
    if (open_.empty()) return false;
    Step(0);
    if (style == Own(open_).wake) Overrides().wake.reset();
    else Overrides().wake = style;
    Tidy();
    return true;
}

bool Library::SetWakeSeconds(float seconds, int gesture) {
    if (open_.empty() || !(seconds >= kWakeSecondsMin && seconds <= kWakeSecondsMax)) return false;
    Step(gesture);
    if (std::fabs(seconds - Own(open_).wakeSeconds) < 0.001f) Overrides().wakeSeconds.reset();
    else Overrides().wakeSeconds = seconds;
    Tidy();
    return true;
}

bool Library::SetBrightness(float brightness, int gesture) {
    if (open_.empty() || !(brightness >= kBrightnessMin - 0.0001f && brightness <= kBrightness)) return false;
    Step(gesture);
    // The page sends whole percents; kept to them, settings.ini reads 0.7 rather than 0.69999.
    brightness = std::round(brightness * 100.0f) / 100.0f;
    if (std::fabs(brightness - Own(open_).brightness) < 0.001f) Overrides().brightness.reset();
    else Overrides().brightness = brightness;
    Tidy();
    return true;
}

bool Library::SetBlur(float blur, int gesture) {
    if (open_.empty() || !(blur >= 0.0f && blur <= kBlurMax)) return false;
    Step(gesture);
    // Kept to tenths, as the page offers it.
    blur = std::round(blur * 10.0f) / 10.0f;
    if (std::fabs(blur - Own(open_).blur) < 0.001f) Overrides().blur.reset();
    else Overrides().blur = blur;
    Tidy();
    return true;
}

bool Library::SetCrossfade(float seconds, int gesture) {
    if (open_.empty() || !(seconds >= 0.0f && seconds <= kCrossfadeMax)) return false;
    Step(gesture);
    seconds = std::round(seconds * 10.0f) / 10.0f;
    if (std::fabs(seconds - Own(open_).crossfade) < 0.001f) Overrides().crossfade.reset();
    else Overrides().crossfade = seconds;
    Tidy();
    return true;
}

bool Library::SetMaterial(const std::wstring &material) {
    if (open_.empty() || (!material.empty() && !material::ForThemes(material))) return false;
    Step(0);
    // A theme whose material this version does not have is as one without.
    const std::wstring own = Own(open_).material;
    if (material == (material::ForThemes(own) ? own : std::wstring())) Overrides().material.reset();
    else Overrides().material = material;
    Tidy();
    return true;
}

bool Library::SetStill(const std::wstring &fileId) {
    if (open_.empty() || (!fileId.empty() && !files::IsFileId(fileId))) return false;
    Step(0);
    if (fileId.empty()) Overrides().still.reset();
    else Overrides().still = fileId;
    Tidy();
    return true;
}

bool Library::SetInteractive(bool on) {
    if (open_.empty()) return false;
    Step(0);
    if (on) Overrides().wallpaperInteractive = true;
    else Overrides().wallpaperInteractive.reset();
    Tidy();
    return true;
}

void Library::MakeInteractive(const std::wstring &id) {
    if (Entry(id)) set_.themeOverrides[id].wallpaperInteractive = true;
}

animelogon::greeting::Greeting Library::Greeting(const std::wstring &id) const {
    WallpaperInfo info;
    std::vector<uint8_t> bytes;
    scenegraph::Document scene;
    // The theme's own greeting stays as its theme.xml gives it: Edited does not apply the greeting's
    // overrides, which Resolve does.
    const theme::Theme edited = Edited(id);
    const bool hasScene = stores_.Store().LoadWallpaper(edited.wallpaper, &info, nullptr) &&
                          info.kind == WallpaperKind::Scene && !info.sceneLegacy &&
                          secure::ReadFileBytes(info.scenePath, &bytes, scenegraph::kMaxTextBytes) &&
                          scenegraph::Parse(std::string_view((const char *)bytes.data(), bytes.size()), scenegraph::Mode::Stored,
                                            &scene, nullptr);
    const std::wstring dir = hasScene ? info.scenePath.substr(0, info.scenePath.find_last_of(L'\\')) : L"";
    const auto it = set_.themeOverrides.find(id);
    greeting::Greeting g = greeting::Resolve(hasScene ? &scene : nullptr, dir, it == set_.themeOverrides.end() ? nullptr : &it->second,
                                             [this](const std::wstring &file, files::File *out) { return stores_.LoadFile(file, out); },
                                             &edited.greeting);
    for (greeting::Sound &s : g.offered) s.seconds = greeting::SecondsOf(s.path);
    for (greeting::Sound &s : g.sounds)
        if (s.scene) s.seconds = greeting::SecondsOf(s.path);
    return g;
}

bool Library::SetGreeting(bool on) {
    if (open_.empty()) return false;
    const greeting::Greeting g = Greeting(open_);
    Step(0);
    if (on == g.ownOn) Overrides().greeting.reset();
    else Overrides().greeting = on;
    Tidy();
    return true;
}

bool Library::SetGreetingVolume(float volume, int gesture) {
    if (open_.empty() || !(volume >= 0.0f && volume <= 1.0f)) return false;
    const greeting::Greeting g = Greeting(open_);
    Step(gesture);
    volume = std::round(volume * 100.0f) / 100.0f;
    if (std::fabs(volume - g.ownVolume) < 0.001f) Overrides().greetingVolume.reset();
    else Overrides().greetingVolume = volume;
    Tidy();
    return true;
}

bool Library::SetGreetingSounds(const std::vector<std::wstring> &refs) {
    if (open_.empty() || refs.size() > kGreetingSoundsMax) return false;
    for (size_t i = 0; i < refs.size(); ++i)
        if (!IsGreetingSoundRef(refs[i]) || std::find(refs.begin(), refs.begin() + i, refs[i]) != refs.begin() + i) return false;
    const greeting::Greeting g = Greeting(open_);
    Step(0);
    if (refs == g.ownSounds) Overrides().greetingSounds.reset();
    else Overrides().greetingSounds = refs;
    Tidy();
    return true;
}

bool Library::AddGreetingSound(const std::wstring &ref) {
    if (open_.empty() || !IsGreetingSoundRef(ref)) return false;
    const greeting::Greeting g = Greeting(open_);
    std::vector<std::wstring> refs;
    for (const greeting::Sound &s : g.sounds) refs.push_back(s.ref);
    if (std::find(refs.begin(), refs.end(), ref) != refs.end()) return true;
    if (refs.size() >= kGreetingSoundsMax) return false;
    refs.push_back(ref);
    Step(0);
    if (refs == g.ownSounds) Overrides().greetingSounds.reset();
    else Overrides().greetingSounds = refs;
    if (!g.on && g.sounds.empty()) {
        if (g.ownOn) Overrides().greeting.reset();
        else Overrides().greeting = true;
    }
    Tidy();
    return true;
}

bool Library::ResetGreeting() {
    if (open_.empty()) return false;
    const ThemeOverrides &o = set_.OverridesFor(open_);
    if (!o.greeting && !o.greetingVolume && !o.greetingSounds) return false;
    Step(0);
    Overrides().greeting.reset();
    Overrides().greetingVolume.reset();
    Overrides().greetingSounds.reset();
    Tidy();
    return true;
}

animelogon::music::Music Library::Music(const std::wstring &id) const {
    WallpaperInfo info;
    const bool wallpaper = stores_.Store().LoadWallpaper(Edited(id).wallpaper, &info, nullptr);
    const auto it = set_.themeOverrides.find(id);
    return music::Resolve(Own(id), it == set_.themeOverrides.end() ? nullptr : &it->second, wallpaper ? &info : nullptr,
                          [this](const std::wstring &file, files::File *out) { return stores_.LoadFile(file, out); });
}

bool Library::SetMusic(const std::wstring &ref) {
    if (open_.empty() || !IsMusicRef(ref)) return false;
    for (const std::wstring &file : MusicFiles(ref)) {
        files::File f;
        if (!stores_.LoadFile(file, &f)) return false;
    }
    Step(0);
    if (ref == Own(open_).music) Overrides().music.reset();
    else Overrides().music = ref;
    Tidy();
    return true;
}

bool Library::AddMusic(const std::vector<std::wstring> &files) {
    if (open_.empty() || files.empty()) return false;
    const music::Music m = Music(open_);
    std::vector<std::wstring> list;
    if (m.source == music::Source::File)
        for (const music::Track &t : m.tracks) list.push_back(t.file);
    for (const std::wstring &file : files)
        if (std::find(list.begin(), list.end(), file) == list.end() && list.size() < kMusicTracksMax) list.push_back(file);
    return SetMusic(MusicRefOf(list));
}

bool Library::SetMusicVolume(float volume, int gesture) {
    if (open_.empty() || !(volume >= 0.0f && volume <= 1.0f)) return false;
    Step(gesture);
    volume = std::round(volume * 100.0f) / 100.0f;
    if (std::fabs(volume - Own(open_).musicVolume) < 0.001f) Overrides().musicVolume.reset();
    else Overrides().musicVolume = volume;
    Tidy();
    return true;
}

bool Library::SetMusicCrossfade(float seconds, int gesture) {
    if (open_.empty() || !(seconds >= 0.0f && seconds <= kCrossfadeMax)) return false;
    Step(gesture);
    seconds = std::round(seconds * 10.0f) / 10.0f;
    if (std::fabs(seconds - Own(open_).musicCrossfade) < 0.001f) Overrides().musicCrossfade.reset();
    else Overrides().musicCrossfade = seconds;
    Tidy();
    return true;
}

bool Library::ResetMusic() {
    if (open_.empty()) return false;
    const ThemeOverrides &o = set_.OverridesFor(open_);
    if (!o.music && !o.musicVolume && !o.musicCrossfade) return false;
    Step(0);
    Overrides().music.reset();
    Overrides().musicVolume.reset();
    Overrides().musicCrossfade.reset();
    Tidy();
    return true;
}

bool Library::Reset() {
    if (open_.empty() || !set_.themeOverrides.count(open_)) return false;
    Step(0);
    set_.themeOverrides.erase(open_);
    Touched(open_);
    return true;
}

bool Library::Undo() {
    if (open_.empty() || undo_.empty()) return false;
    redo_.push_back(set_.OverridesFor(open_));
    const ThemeOverrides back = undo_.back();
    undo_.pop_back();
    if (Empty(back)) set_.themeOverrides.erase(open_);
    else set_.themeOverrides[open_] = back;
    gesture_ = 0;
    Touched(open_);
    return true;
}

bool Library::Cancel(int gesture) {
    if (open_.empty() || undo_.empty() || !gesture || gesture != gesture_) return false;
    Undo();
    redo_ = std::exchange(dropped_, {});
    return true;
}

bool Library::Redo() {
    if (open_.empty() || redo_.empty()) return false;
    undo_.push_back(set_.OverridesFor(open_));
    const ThemeOverrides next = redo_.back();
    redo_.pop_back();
    if (Empty(next)) set_.themeOverrides.erase(open_);
    else set_.themeOverrides[open_] = next;
    gesture_ = 0;
    Touched(open_);
    return true;
}

// --- what every theme shares -------------------------------------------------------------

bool Library::SetGlobal(const std::wstring &key, const std::wstring &value) {
    auto flag = [&value](bool *field) {
        if (value != L"true" && value != L"false") return false;
        *field = value == L"true";
        return true;
    };
    auto percent = [&value](int *field) {
        double v = 0;
        if (!Number(value, &v) || v < 0 || v > 100) return false;
        *field = (int)std::lround(v);
        return true;
    };
    // A list of the rotation: installed themes, comma-separated, each once.
    auto themeList = [this](const std::wstring &text, std::vector<std::wstring> *field) {
        std::vector<std::wstring> ids;
        for (size_t at = 0; at <= text.size() && !text.empty();) {
            size_t comma = text.find(L',', at);
            if (comma == std::wstring::npos) comma = text.size();
            const std::wstring id = text.substr(at, comma - at);
            at = comma + 1;
            if (!Entry(id) || std::find(ids.begin(), ids.end(), id) != ids.end() || ids.size() >= kRotationMax) return false;
            ids.push_back(id);
        }
        *field = ids;
        return true;
    };
    // How a list of the rotation moves on: its trigger, its interval in minutes or its order.
    auto rule = [](const std::wstring &what, const std::wstring &text, RotationTrigger *trigger, int *minutes,
                   RotationOrder *order) {
        if (what == L"trigger") return Parse(text, trigger);
        if (what == L"order") return Parse(text, order);
        double v = 0;
        if (!Number(text, &v) || v != std::floor(v) || v < kRotationMinutesMin || v > kRotationMinutesMax) return false;
        *minutes = (int)v;
        return true;
    };
    bool ok = false, pictures = false;
    if (key == L"clock.hours") {
        ClockHours h;
        if ((ok = Parse(value, &h))) set_.clock.hours = h;
        pictures = true;
    } else if (key == L"clock.ampm") {
        ok = flag(&set_.clock.ampm);
        pictures = true;
    } else if (key == L"clock.date") {
        ClockDate d;
        if ((ok = Parse(value, &d))) set_.clock.date = d;
        pictures = true;
    } else if (key == L"clock.language") {
        if ((ok = value.empty() || IsClockLanguage(value))) set_.clock.locale = value;
        pictures = true;
    } else if (key == L"components") {
        ok = flag(&set_.components);
        pictures = true;
    } else if (key == L"componentDisplays") {
        ComponentDisplays d;
        if ((ok = Parse(value, &d))) set_.componentDisplays = d;
    } else if (key == L"otherDisplays") {
        OtherDisplays d;
        if ((ok = Parse(value, &d))) set_.otherDisplays = d;
    } else if (key == L"media") {
        ok = flag(&set_.media);
    } else if (key == L"componentInput") {
        ok = flag(&set_.componentInput);
    } else if (key == L"componentNetwork") {
        ok = flag(&set_.componentNetwork);
    } else if (key == L"restartSignIn") {
        ok = flag(&set_.restartSignIn);
    } else if (key == L"signInBackgroundForAll") {
        ok = flag(&set_.signInBackgroundForAll);
    } else if (key == L"keepDisplayOn") {
        KeepDisplayOn k;
        if ((ok = Parse(value, &k))) set_.keepDisplayOn = k;
    } else if (key == L"passwordReturn") {
        double v = 0;
        if ((ok = Number(value, &v) && v == std::floor(v) && (v == 0 || (v >= kPasswordReturnMin && v <= kPasswordReturnMax))))
            set_.passwordReturn = (int)v;
    } else if (key == L"passwordReturnKey") {
        PasswordReturnKey k;
        if ((ok = Parse(value, &k))) set_.passwordReturnKey = k;
    } else if (key == L"monitorMode") {
        for (MonitorMode m : {MonitorMode::Duplicate, MonitorMode::Span, MonitorMode::PerMonitor})
            if (value == ToString(m)) set_.monitorMode = m, ok = true;
    } else if (key.rfind(L"screen.", 0) == 0) {
        const std::wstring monitor = key.substr(7);
        ok = !monitor.empty() && IsTypedValueText(monitor) && (value.empty() || Entry(value));
        if (ok && value.empty()) set_.screens.erase(monitor);
        else if (ok) Used(value), set_.screens[monitor] = value;
    } else if (key.rfind(L"favorite.", 0) == 0) {
        // favorite.<theme>: true marks an installed theme as a favourite, false unmarks it.
        const std::wstring id = key.substr(9);
        auto &f = set_.favorites;
        const auto at = std::find(f.begin(), f.end(), id);
        bool on = false;
        if ((ok = flag(&on) && (!on || Entry(id)) && (!on || at != f.end() || f.size() < kFavoritesMax))) {
            if (!on && at != f.end()) f.erase(at);
            else if (on && at == f.end()) f.push_back(id);
        }
    } else if (key == L"themeOrder") {
        // Every theme as the library is to list them. One that is gone by now, taken away in another
        // window, is passed over.
        std::vector<std::wstring> ids;
        for (size_t at = 0; at < value.size();) {
            const size_t comma = std::min(value.find(L',', at), value.size());
            const std::wstring id = value.substr(at, comma - at);
            at = comma + 1;
            if (ids.size() < kThemeOrderMax && Entry(id) && std::find(ids.begin(), ids.end(), id) == ids.end()) ids.push_back(id);
        }
        if ((ok = !ids.empty())) set_.themeOrder = std::move(ids);
    } else if (key.rfind(L"plugin.", 0) == 0) {
        // plugin.<id>: false keeps an installed plugin's program from being started, true lets it run
        // again (settings.h `disabled_plugins`).
        const std::wstring id = key.substr(7);
        auto &off = set_.disabledPlugins;
        const auto at = std::find(off.begin(), off.end(), id);
        bool on = true;
        if ((ok = flag(&on) && IsPlugin(id) && (on || at != off.end() || off.size() < kDisabledPluginsMax))) {
            if (on && at != off.end()) off.erase(at);
            else if (!on && at == off.end()) off.push_back(id);
        }
    } else if (key == L"tray") {
        ok = flag(&set_.tray);
    } else if (key == L"trayRecent") {
        double v = 0;
        if ((ok = Number(value, &v) && v == std::floor(v) && v >= kTrayRecentMin && v <= kTrayRecentMax))
            set_.trayRecent = (int)v;
    } else if (key == L"render.quality") {
        ok = Parse(value, &set_.render.quality);
        pictures = true;
    } else if (key == L"render.fps") {
        ok = ParseRenderFps(value, &set_.render.fps);
    } else if (key == L"render.fpsBattery") {
        ok = ParseRenderFps(value, &set_.render.fpsOnBattery);
    } else if (key == L"render.fpsSaver") {
        ok = ParseRenderFps(value, &set_.render.fpsOnSaver);
    } else if (key == L"render.componentFps") {
        ok = ParseComponentFps(value, &set_.render.componentFps);
    } else if (key == L"render.componentFpsBattery") {
        ok = ParseComponentFps(value, &set_.render.componentFpsOnBattery);
    } else if (key == L"render.componentFpsSaver") {
        ok = ParseRenderFps(value, &set_.render.componentFpsOnSaver);
    } else if (key == L"render.videoMemory") {
        double v = 0;
        if (value == L"auto") set_.render.videoMemory = 0, ok = true;
        else if ((ok = Number(value, &v) && v == std::floor(v) && v >= kVideoMemoryMin && v <= kVideoMemoryMax))
            set_.render.videoMemory = (int)v;
    } else if (key == L"render.gpu") {
        // `auto`, or a card's id (gpu.h); one this computer does not have is kept, as settings.ini keeps it.
        std::wstring id = value;
        for (wchar_t &c : id) c = (wchar_t)towlower(c);
        if (value == L"auto") set_.render.gpu.clear(), ok = true;
        else if ((ok = gpu::IsId(id))) set_.render.gpu = id;
    } else if (key == L"render.particles") {
        double v = 0;
        if ((ok = Number(value, &v) && v == std::floor(v) && v >= kParticlesMin && v <= kParticlesMax))
            set_.render.particles = (int)v;
    } else if (key == L"audio.enabled") {
        ok = flag(&set_.audio.enabled);
    } else if (key == L"audio.device") {
        if ((ok = value.size() < 512 && IsTypedValueText(value.substr(0, 128)) &&
                  value.find_first_of(L"\r\n") == std::wstring::npos))
            set_.audio.device = value;
    } else if (key == L"audio.volume") {
        ok = percent(&set_.audio.volume);
    } else if (key == L"audio.video") {
        ok = flag(&set_.audio.music.enabled);
    } else if (key == L"audio.videoVolume") {
        ok = percent(&set_.audio.music.volume);
    } else if (key == L"audio.videoYield") {
        ok = flag(&set_.audio.musicYields);
    } else if (key == L"audio.greeting") {
        ok = flag(&set_.audio.greeting.enabled);
    } else if (key == L"audio.greetingVolume") {
        ok = percent(&set_.audio.greeting.volume);
    } else if (key == L"audio.components") {
        ok = flag(&set_.audio.components.enabled);
    } else if (key == L"audio.componentsVolume") {
        ok = percent(&set_.audio.components.volume);
    } else if (key == L"rotation.on") {
        // Off: what the list had got to stays on the logon screen. On again while a theme no list
        // holds is in use: the list in force takes over at once, from the theme it had got to.
        const std::wstring shown = rotation::Shown(set_, rotation_);
        if ((ok = flag(&set_.rotation)) && !set_.rotation && Entry(shown)) set_.theme = shown;
        if (ok && set_.rotation && !rotation::Holds(set_, set_.theme)) {
            const rotation::Lists lists = rotation::Playable(set_, [&](const std::wstring &id) { return Entry(id) != nullptr; });
            const size_t n = rotation::InForce(set_, rotation::ClockNow().local);
            const std::vector<std::wstring> &list = n < lists.size() && !lists[n].empty() ? lists[n] : lists[0];
            if (!list.empty())
                set_.theme = std::find(list.begin(), list.end(), rotation_.current) != list.end() ? rotation_.current : list.front();
        }
    } else if (key == L"rotation.periods") {
        ok = flag(&set_.rotationPeriodsOn);
    } else if (key == L"rotation.themes") {
        ok = themeList(value, &set_.rotationThemes);
    } else if (key == L"rotation.trigger") {
        ok = rule(L"trigger", value, &set_.rotationTrigger, &set_.rotationMinutes, &set_.rotationOrder);
    } else if (key == L"rotation.minutes") {
        ok = rule(L"minutes", value, &set_.rotationTrigger, &set_.rotationMinutes, &set_.rotationOrder);
    } else if (key == L"rotation.order") {
        ok = rule(L"order", value, &set_.rotationTrigger, &set_.rotationMinutes, &set_.rotationOrder);
    } else if (key == L"rotation.period.add") {
        // A new period at the end, with its time (HH:MM-HH:MM) and no themes yet: it holds no time
        // until it has some.
        RotationPeriod p;
        if ((ok = set_.rotationPeriods.size() < kRotationPeriodMax && ParsePeriodTime(value, &p.start, &p.end)))
            set_.rotationPeriods.push_back(p);
    } else if (key.rfind(L"rotation.period.", 0) == 0) {
        // rotation.period.<n>.<field>, n from 1 as in settings.ini.
        const std::wstring rest = key.substr(16);
        const size_t dot = rest.find(L'.');
        double n = 0;
        if (dot == std::wstring::npos || !Number(rest.substr(0, dot), &n) || n != std::floor(n) || n < 1 ||
            n > (double)set_.rotationPeriods.size())
            return false;
        const size_t i = (size_t)n - 1;
        RotationPeriod &p = set_.rotationPeriods[i];
        const std::wstring field = rest.substr(dot + 1);
        if (field == L"time") {
            ok = ParsePeriodTime(value, &p.start, &p.end);
        } else if (field == L"days") {
            ok = ParsePeriodDays(value, &p.days);
        } else if (field == L"themes") {
            ok = themeList(value, &p.themes);
        } else if (field == L"trigger" || field == L"minutes" || field == L"order") {
            ok = rule(field, value, &p.trigger, &p.minutes, &p.order);
        } else if (field == L"remove") {
            set_.rotationPeriods.erase(set_.rotationPeriods.begin() + (ptrdiff_t)i);
            ok = true;
        } else if (field == L"move") {
            // To another place in the order, counted as after the move; the first listed holds.
            double to = 0;
            if ((ok = Number(value, &to) && to == std::floor(to) && to >= 1 && to <= (double)set_.rotationPeriods.size())) {
                const RotationPeriod moving = p;
                set_.rotationPeriods.erase(set_.rotationPeriods.begin() + (ptrdiff_t)i);
                set_.rotationPeriods.insert(set_.rotationPeriods.begin() + (ptrdiff_t)to - 1, moving);
            }
        }
    }
    if (ok && pictures) sharedVersion_ = ++version_;
    return ok;
}

// --- for the page ------------------------------------------------------------------------

const WallpaperInfo *Library::Wallpaper(const std::wstring &id) const {
    for (const WallpaperInfo &w : wallpapers_)
        if (w.id == id) return &w;
    return nullptr;
}

// An installed plugin's manifest, as its plugin.xml says. False when it cannot be read.
static bool PluginManifest(const WallpaperInfo &w, plugin::Manifest *m) {
    std::vector<uint8_t> raw;
    std::wstring why;
    return !w.pluginPath.empty() && secure::ReadFileBytes(w.pluginPath, &raw, package::kMaxPluginManifestBytes) &&
           plugin::ParseManifest(std::string_view((const char *)raw.data(), raw.size()), m, &why);
}

// A plugin's name in the window's language, as its plugin.xml gives it; wallpaper.ini keeps one name
// only, which is what is shown when the manifest cannot be read.
static std::wstring PluginName(const WallpaperInfo &w) {
    plugin::Manifest m;
    if (PluginManifest(w, &m)) {
        const std::wstring name = m.Name(i18n::Tag(i18n::Current()));
        if (!name.empty()) return name;
    }
    return w.name;
}

std::wstring Library::WallpaperName(const std::wstring &ref) const {
    if (ref == kDefaultWallpaper) return i18n::Tr("wallpaper.default");
    if (ref == kNoWallpaper) return i18n::Tr("wallpaper.none");
    const WallpaperInfo *w = Wallpaper(ref);
    if (!w) return i18n::Tr("wallpaper.missing");
    // The bundled wallpaper's name is AnimeLogon's own, so it follows the window's language.
    if (ref == kBundledWallpaper) return i18n::Tr("wallpaper.bundled");
    if (w->kind == WallpaperKind::Plugin) {
        const std::wstring name = PluginName(*w);
        if (!name.empty()) return name;
    }
    return !w->name.empty() ? w->name : !w->sourceName.empty() ? w->sourceName : ref;
}

std::wstring Library::PageVideo(const std::wstring &ref) const {
    const WallpaperInfo *w = Wallpaper(ref);
    if (!w || w->builtIn || w->kind != WallpaperKind::Video) return L"";
    const std::wstring path = SdrVideoPath(*w);
    return path.substr(path.find_last_of(L"\\/") + 1);
}

std::wstring Library::WallpaperMeta(const std::wstring &ref) const {
    using i18n::Tr;
    if (ref == kDefaultWallpaper) return Tr("wallpaper.meta.default");
    if (ref == kNoWallpaper) return Tr("wallpaper.meta.none");
    const WallpaperInfo *w = Wallpaper(ref);
    if (!w) return Tr("wallpaper.meta.missing");
    const std::wstring size = Format(L"%d×%d", w->width, w->height);
    if (w->kind == WallpaperKind::Image)
        return Tr("wallpaper.meta.image", {{L"size", size}}) + (w->hdr.empty() ? L"" : Tr("wallpaper.meta.hdr"));
    if (w->kind == WallpaperKind::Plugin) return Tr("wallpaper.meta.plugin", {{L"version", w->pluginVersion}});
    if (w->kind == WallpaperKind::Web) return Tr("wallpaper.meta.web", {{L"size", size}});
    if (w->kind == WallpaperKind::Scene)
        return Tr("wallpaper.meta.scene", {{L"size", size}}) +
               (w->sceneLegacy ? Tr("wallpaper.meta.legacy") : w->sceneFps == 0 ? Tr("wallpaper.meta.still") : L"") +
               (w->hasAudio ? Tr("wallpaper.meta.audio") : L"");
    const double fps = w->frameRateDen ? (double)w->frameRateNum / w->frameRateDen : 0.0;
    const long long seconds = (w->durationMs + 500) / 1000;
    std::wstring text = Tr("wallpaper.meta.video", {{L"size", size}, {L"fps", Format(L"%.0f", fps)},
                                                    {L"length", Format(L"%lld:%02lld", seconds / 60, seconds % 60)}});
    if (HdrVideoOf(*w) != HdrTransfer::None) text += Tr("wallpaper.meta.hdr");
    if (w->hasAudio) text += Tr("wallpaper.meta.audio");
    return text;
}

static const wchar_t *WallpaperKindName(const Library &library, const std::wstring &ref) {
    if (ref == kDefaultWallpaper) return L"builtin";
    if (ref == kNoWallpaper) return L"none";
    for (const WallpaperInfo &w : library.wallpapers())
        if (w.id == ref)
            return w.kind == WallpaperKind::Scene    ? L"scene"
                   : w.kind == WallpaperKind::Image  ? L"image"
                   : w.kind == WallpaperKind::Plugin ? L"plugin"
                   : w.kind == WallpaperKind::Web    ? L"web"
                                                     : L"video";
    return L"missing";
}

std::wstring Library::InstanceLabel(const theme::Theme &edited, const theme::Instance &i) const {
    skin::Skin skin;
    std::wstring name = LoadSkin(i.ref, &skin) ? Said(skin, skin.name) : i18n::Tr("component.missing");
    if (name.empty()) name = i18n::Tr("component.unnamed");
    size_t peers = 0, index = 0;
    for (const theme::Instance &other : edited.components) {
        if (other.ref != i.ref) continue;
        if (other.id == i.id) index = peers;
        ++peers;
    }
    return peers > 1 && index > 0 ? name + L" " + std::to_wstring(index + 1) : name;
}

void Library::WriteLibrary(json::Writer &w) const {
    w.Member(L"current", Current());
    // The font files the library keeps, which a font setting names by their id (files.h), each with
    // the themes that show it. They come with a theme package as well as one at a time and go when
    // the user removes them, so they are listed afresh each time.
    const std::map<std::wstring, std::vector<std::wstring>> users = FileUsers();
    w.Key(L"fontFiles").BeginArray();
    for (const files::File &f : stores_.Fonts()) {
        w.BeginObject().Member(L"id", f.id).Member(L"family", f.family).Member(L"name", f.name);
        w.Member(L"format", f.format).Member(L"bytes", (double)f.bytes);
        w.Key(L"users").BeginArray();
        if (const auto it = users.find(f.id); it != users.end())
            for (const std::wstring &theme : it->second) w.String(theme);
        w.EndArray().EndObject();
    }
    w.EndArray();
    // The installed plugins (plugin.h), each the wallpaper of its own id, for the settings page's list:
    // what each says of itself (none of it verified), when it was installed, the theme that is bound
    // to it (PluginOf), whether it is turned off, and how its program last ended on the logon screen
    // when that was this version.
    const std::map<std::wstring, plugin::Run> runs = stores_.PluginRuns();
    w.Key(L"plugins").BeginArray();
    for (const WallpaperInfo &info : wallpapers_)
        if (info.kind == WallpaperKind::Plugin) {
            plugin::Manifest m;
            const bool read = PluginManifest(info, &m);
            w.BeginObject().Member(L"id", info.id).Member(L"name", WallpaperName(info.id)).Member(L"version", info.pluginVersion);
            w.Member(L"author", read ? m.author : std::wstring()).Member(L"installed", info.importedAt);
            w.Key(L"bytes").Number((double)info.bytes);
            w.Key(L"themes").BeginArray();
            for (const ThemeEntry &e : themes_)
                if (PluginOf(e.id) == info.id) w.String(e.id);
            w.EndArray();
            const auto &off = set_.disabledPlugins;
            w.Member(L"disabled", std::find(off.begin(), off.end(), info.id) != off.end());
            const auto run = runs.find(info.id);
            if (run != runs.end() && run->second.version == info.pluginVersion) {
                const plugin::Run &r = run->second;
                w.Key(L"run").BeginObject().Member(L"when", r.when).Member(L"how", r.how).Member(L"what", r.what);
                w.Member(L"failures", r.failures).EndObject();
            }
            w.EndObject();
        }
    w.EndArray();

    w.Key(L"settings").BeginObject();
    w.Member(L"theme", set_.theme).Member(L"monitorMode", ToString(set_.monitorMode));
    w.Key(L"screens").BeginObject();
    for (const auto &[monitor, theme] : set_.screens) w.Member(monitor, theme);
    w.EndObject();
    w.Member(L"components", set_.components).Member(L"componentDisplays", ToString(set_.componentDisplays));
    w.Member(L"otherDisplays", ToString(set_.otherDisplays));
    w.Member(L"media", set_.media).Member(L"componentInput", set_.componentInput).Member(L"componentNetwork", set_.componentNetwork).Member(L"restartSignIn", set_.restartSignIn).Member(L"signInBackgroundForAll", set_.signInBackgroundForAll);
    w.Member(L"keepDisplayOn", ToString(set_.keepDisplayOn)).Member(L"passwordReturn", set_.passwordReturn)
        .Member(L"passwordReturnKey", ToString(set_.passwordReturnKey));
    w.Member(L"tray", set_.tray).Member(L"trayRecent", set_.trayRecent);
    // The favourites that are installed, in the order they were marked.
    w.Key(L"favorites").BeginArray();
    for (const std::wstring &id : set_.favorites)
        if (Entry(id)) w.String(id);
    w.EndArray();
    // How the wallpaper and the components are drawn: frame rates as settings.ini writes them, the
    // wallpaper's then the components', video memory in MB (0 for auto), and the graphics card (`auto`
    // or its id, gpu.h).
    w.Key(L"render").BeginObject();
    w.Member(L"quality", ToString(set_.render.quality)).Member(L"fps", RenderFpsText(set_.render.fps));
    w.Member(L"fpsBattery", RenderFpsText(set_.render.fpsOnBattery)).Member(L"fpsSaver", RenderFpsText(set_.render.fpsOnSaver));
    w.Member(L"componentFps", RenderFpsText(set_.render.componentFps));
    w.Member(L"componentFpsBattery", RenderFpsText(set_.render.componentFpsOnBattery));
    w.Member(L"componentFpsSaver", RenderFpsText(set_.render.componentFpsOnSaver));
    w.Member(L"videoMemory", set_.render.videoMemory).Member(L"particles", set_.render.particles);
    w.Member(L"gpu", set_.render.gpu.empty() ? std::wstring(L"auto") : set_.render.gpu);
    w.EndObject();
    w.Key(L"rotation").BeginObject();
    w.Member(L"on", set_.rotation).Member(L"trigger", ToString(set_.rotationTrigger));
    w.Member(L"minutes", set_.rotationMinutes).Member(L"order", ToString(set_.rotationOrder));
    w.Member(L"periodsOn", set_.rotationPeriodsOn);
    const rotation::Lists lists = rotation::Playable(set_, [&](const std::wstring &id) { return Entry(id) != nullptr; });
    w.Key(L"themes").BeginArray();
    for (const std::wstring &id : lists[0]) w.String(id);
    w.EndArray();
    // The themes that come after the one in use within the list in force, in their order, as far as
    // it is known.
    w.Key(L"upcoming").BeginArray();
    for (const std::wstring &id : rotation::Upcoming(set_, lists, rotation_)) w.String(id);
    w.EndArray();
    // When it moves on next by its interval, in milliseconds since 1970 (UTC), or 0 when it is not
    // counting time.
    constexpr uint64_t kEpoch = 116444736000000000ull;
    auto ms = [](uint64_t ticks) { return ticks > kEpoch ? (double)((ticks - kEpoch) / 10000) : 0.0; };
    w.Key(L"next").Number(ms(rotation::NextAt(set_, rotation_)));
    // The time periods, each with its own list (installed themes only) and the way it moves on.
    w.Key(L"periods").BeginArray();
    for (size_t i = 0; i < set_.rotationPeriods.size(); ++i) {
        const RotationPeriod &p = set_.rotationPeriods[i];
        const std::wstring time = PeriodTimeText(p.start, p.end);
        w.BeginObject();
        w.Member(L"start", time.substr(0, 5)).Member(L"end", time.substr(6)).Member(L"days", (int)p.days);
        w.Key(L"themes").BeginArray();
        for (const std::wstring &id : lists[i + 1]) w.String(id);
        w.EndArray();
        w.Member(L"trigger", ToString(p.trigger)).Member(L"minutes", p.minutes).Member(L"order", ToString(p.order));
        w.EndObject();
    }
    w.EndArray();
    // Which list holds the time now (0 the main list, n the n-th period), and the next change: when,
    // which list then, and the theme it brings when that is known.
    const rotation::Clock clock = rotation::ClockNow();
    w.Member(L"active", (int)rotation::InForce(set_, clock.local));
    size_t then = 0;
    const uint64_t change = rotation::NextChange(set_, clock.local, &then);
    w.Key(L"change").BeginObject();
    w.Key(L"at").Number(change ? ms(change - (clock.local - clock.utc)) : 0.0);
    w.Member(L"list", (int)then);
    const std::wstring brings = change ? rotation::NextIn(set_, lists, rotation_, then) : std::wstring();
    w.Member(L"theme", brings.empty() && change && lists[then].empty() ? set_.theme : brings);
    w.EndObject();
    w.EndObject();
    w.Key(L"clock").BeginObject();
    w.Member(L"hours", ToString(set_.clock.hours)).Member(L"ampm", set_.clock.ampm);
    w.Member(L"date", ToString(set_.clock.date)).Member(L"language", set_.clock.locale);
    w.EndObject();
    w.Key(L"audio").BeginObject();
    w.Member(L"enabled", set_.audio.enabled).Member(L"device", set_.audio.device).Member(L"volume", set_.audio.volume);
    w.Member(L"video", set_.audio.music.enabled).Member(L"videoVolume", set_.audio.music.volume);
    w.Member(L"videoYield", set_.audio.musicYields);
    w.Member(L"greeting", set_.audio.greeting.enabled).Member(L"greetingVolume", set_.audio.greeting.volume);
    w.Member(L"components", set_.audio.components.enabled).Member(L"componentsVolume", set_.audio.components.volume);
    w.EndObject();
    w.EndObject();

    w.Key(L"themes").BeginArray();
    for (const ThemeEntry *entry : Arranged()) {
        const ThemeEntry &e = *entry;
        const theme::Theme edited = Edited(e.id);
        std::wstring summary;
        for (const theme::Instance &i : edited.components) {
            if (!i.visible) continue;
            if (!summary.empty()) summary += i18n::Tr("list.join");
            summary += InstanceLabel(edited, i);
        }
        w.BeginObject();
        // A built-in theme's name is AnimeLogon's own, so it is shown in the language; a person's is theirs.
        w.Member(L"id", e.id).Member(L"name", e.builtIn ? i18n::Label(e.name) : e.name).Member(L"author", e.author).Member(L"builtIn", e.builtIn);
        // Where its wallpaper comes from, as theme.xml says it: what the person or the import wrote there.
        w.Key(L"credit").BeginObject().Member(L"name", edited.credit.name).Member(L"workshop", edited.credit.workshop).EndObject();
        w.Member(L"wallpaper", WallpaperName(edited.wallpaper)).Member(L"wallpaperKind", WallpaperKindName(*this, edited.wallpaper));
        w.Member(L"wallpaperRef", edited.wallpaper).Member(L"fit", ToString(edited.fit));
        // The file the page plays of a video wallpaper; empty where it shows the wallpaper as a picture.
        w.Member(L"wallpaperVideo", PageVideo(edited.wallpaper));
        w.Key(L"focus").BeginArray().Number(Thousandths(edited.focus.x)).Number(Thousandths(edited.focus.y)).EndArray();
        w.Member(L"plugin", !PluginOf(e.id).empty());
        w.Member(L"brightness", Percents(edited.brightness)).Member(L"blur", Tenths(edited.blur));
        w.Member(L"crossfade", Tenths(edited.crossfade));
        w.Member(L"wake", ToString(edited.wake)).Member(L"wakeSeconds", (double)edited.wakeSeconds);
        const auto *wallpaper=Wallpaper(edited.wallpaper);
        const bool tooSlow = wallpaper && wallpaper->sceneFps == 0 && set_.render.quality == RenderQuality::Auto;
        w.Member(L"sceneStatic",wallpaper && wallpaper->kind == WallpaperKind::Scene && (tooSlow || wallpaper->sceneLegacy));
        // A web wallpaper the theme lets take clicks on the logon screen.
        w.Member(L"interactive", wallpaper && wallpaper->kind == WallpaperKind::Web &&
                                     set_.OverridesFor(e.id).wallpaperInteractive.value_or(false));
        // Its music, for the lock-screen preview to play as the logon screen does: a library file that
        // loops, library files drawn from one after another ("draw:<file>,<file>..."), or a video
        // wallpaper's sound track ("video:<wallpaper>"), and how loud under the settings' volumes, the
        // preview's own switch standing in for Play sound. A page's or a plugin's sound is their own,
        // which the preview plays through them.
        {
            const music::Music m = Music(e.id);
            AudioSettings heard = set_.audio;
            heard.enabled = true;
            const bool track = m.source == music::Source::Video && wallpaper && wallpaper->kind == WallpaperKind::Video;
            std::wstring files;
            for (const music::Track &t : m.tracks) files += (files.empty() ? L"" : L",") + t.file;
            const std::wstring played = m.source != music::Source::File ? std::wstring()
                                        : m.tracks.size() == 1      ? files
                                                                    : L"draw:" + files;
            w.Member(L"music", m.source == music::Source::File ? played : track ? L"video:" + edited.wallpaper : std::wstring());
            w.Key(L"musicGain").Number((double)MusicGain(heard, m.volume));
        }
        w.Member(L"summary", summary.empty() ? i18n::Tr("theme.summary.none") : summary);
        w.Member(L"modifications", Modifications(e.id)).Key(L"revision").Int(Revision(e.id));
        w.EndObject();
    }
    w.EndArray();

    w.Key(L"wallpapers").BeginArray();
    auto wallpaper = [&](const std::wstring &ref) {
        w.BeginObject().Member(L"id", ref).Member(L"name", WallpaperName(ref)).Member(L"kind", WallpaperKindName(*this, ref));
        w.Member(L"meta", WallpaperMeta(ref)).EndObject();
    };
    wallpaper(kDefaultWallpaper);
    // A plugin is its own theme's wallpaper alone, so it is not offered to choose.
    for (const WallpaperInfo &info : wallpapers_)
        if (!info.builtIn && info.kind != WallpaperKind::Plugin) wallpaper(info.id);
    wallpaper(kNoWallpaper);
    w.EndArray();

    // The component library's entries: where each came from, which themes show it, and what it can
    // do beyond showing things (the same lines the confirmation before installing lists).
    // The components installed plugins brought to the library (PluginBrought), each with its plugin:
    // they are on the list of those installed on their own only so that deleting a theme does not
    // take them (MarkStandalone), yet they came with the plugin, and the page says so.
    std::map<std::wstring, std::wstring> pluginOf;
    for (const WallpaperInfo &info : wallpapers_)
        if (info.kind == WallpaperKind::Plugin)
            for (const std::wstring &id : PluginBrought(info.id)) pluginOf.emplace(id, info.id);
    w.Key(L"components").BeginArray();
    for (const ComponentEntry &c : components_) {
        // Its name and what it is in the app's language: from its own tables, AnimeLogon's words else.
        w.BeginObject().Member(L"id", c.id).Member(L"name", ComponentName(c)).Member(L"author", c.author);
        w.Member(L"description", c.format2 ? alc::InterfaceText(*c.format2, c.format2->description) : L"");
        w.Member(L"builtIn", c.builtIn).Member(L"category", c.category).Member(L"preview", !c.preview.empty());
        // Its place in the default order: a built-in component's rank, -1 for the rest.
        w.Key(L"rank").Int(DefaultLibraryRank(c.id));
        // A FILETIME as JavaScript's milliseconds since 1970.
        w.Member(L"installed", c.installed ? (double)((c.installed - 116444736000000000ull) / 10000) : 0.0);
        // Where it came from: built in; with a plugin, named by the plugin's name; with a theme, or
        // with a plugin's theme, named by the theme's name; or on its own.
        const auto plugin = c.builtIn ? pluginOf.end() : pluginOf.find(c.id);
        if (plugin != pluginOf.end()) {
            w.Member(L"source", L"plugin").Member(L"origin", WallpaperName(plugin->second));
        } else {
            const std::wstring by = BroughtBy(c.id);
            const ThemeEntry *with = by.empty() ? nullptr : Entry(by);
            const wchar_t *source = c.builtIn ? L"builtin" : !with ? L"standalone" : !PluginOf(by).empty() ? L"plugin" : L"theme";
            w.Member(L"source", source).Member(L"origin", with ? with->name : L"");
        }
        w.Key(L"users").BeginArray();
        for (const std::wstring &t : ComponentUsers(c.id)) w.String(t);
        w.EndArray();
        w.Key(L"capabilities").BeginArray();
        if (!c.builtIn && c.format2)
            for (const alc::Capability &cap : alc::CapabilitiesOf(*c.format2, [&c](const std::wstring &t) { return alc::InterfaceText(*c.format2, t); })) {
                w.BeginObject().Member(L"id", FromUtf8(cap.id)).Key(L"details").BeginArray();
                for (const std::wstring &d : cap.details) w.String(d);
                w.EndArray().EndObject();
            }
        w.EndArray();
        w.EndObject();
    }
    w.EndArray();
}

namespace {

// `uses`: what a scene's number setting is the value of, so that the page shows it as the Editor does where the
// author left it to the person: an effect's parameter (`of` its type) or a node's attribute (`of` its kind), and
// the size of the scene's stage, which lengths are parts of, `full` where the node covers it. Nothing for one that is only a condition or drives a
// motion.
void WriteUse(json::Writer &w, const scenegraph::Document &doc, const skin::Setting &s) {
    const std::wstring value = L"$" + s.id;
    const auto write = [&](const wchar_t *of, const std::wstring &name, const scenegraph::Node &on, bool top) {
        const std::wstring *full = on.Find(L"full");
        w.Key(L"uses").BeginObject().Member(L"of", of).Member(L"name", name).Member(L"usual", s.fallback);
        w.Member(L"width", doc.width).Member(L"height", doc.height);
        w.Member(L"full", top && full && *full == L"true").EndObject();
        return true;
    };
    const std::function<bool(const std::vector<scenegraph::Node> &, bool)> find = [&](const std::vector<scenegraph::Node> &nodes, bool top) {
        for (const scenegraph::Node &n : nodes) {
            const wchar_t *kind = n.kind == scenegraph::NodeKind::Particles ? L"particles" : n.kind == scenegraph::NodeKind::Fill ? L"fill" : L"node";
            for (const auto &[name, v] : n.attributes)
                if (v == value) return write(kind, name, n, top);
            for (const scenegraph::Effect &e : n.effects)
                for (const auto &[name, v] : e.params)
                    if (v == value) return write(e.type.c_str(), name, n, top);
            if (find(n.children, false)) return true;
        }
        return false;
    };
    find(doc.nodes, true);
}

}  // namespace

void Library::WriteSceneSettings(json::Writer &w, const scenegraph::Document &doc, const scenegraph::Values &values) const {
    // In the window's language where the scene has words for it (scenegraph::LabelIn), else as written; the
    // built-in scenes' words are the app's own (i18n::Label).
    const std::wstring lang = i18n::Tag(i18n::Current());
    w.Key(L"settings").BeginArray();
    for (const auto &setting : doc.settings) {
        // A picture setting's value is the scene's own picture (its default) or a picture wallpaper's id.
        const skin::Setting &s = setting.base;
        w.BeginObject().Member(L"id",s.id).Member(L"kind",setting.image ? L"image" : KindName(s.kind)).Member(L"label",i18n::Label(scenegraph::LabelIn(setting,lang)));
        w.Member(L"detail",i18n::Label(scenegraph::DetailIn(setting,lang))).Member(L"value",scenegraph::ValueOf(doc,values,s.id));
        w.Member(L"modified",values.count(s.id)>0).Member(L"min",s.min).Member(L"max",s.max).Member(L"step",s.step);
        w.Member(L"group",i18n::Label(scenegraph::GroupIn(setting,lang))).Member(L"shown",scenegraph::Shown(doc,values,setting));
        if (s.kind == skin::SettingKind::Number) WriteUse(w, doc, s);
        if (!setting.image) {
            w.Key(L"options").BeginArray();
            for (const skin::Option &option : s.options)
                w.BeginObject().Member(L"value",option.value).Member(L"label",i18n::Label(scenegraph::OptionIn(setting,option,lang))).EndObject();
            w.EndArray();
        } else {
            // The scene's own picture, then the library's picture wallpapers.
            w.Key(L"options").BeginArray();
            w.BeginObject().Member(L"value",s.fallback).Member(L"label",i18n::Tr("inspector.scene_picture.own")).EndObject();
            for (const WallpaperInfo &info : wallpapers_)
                if (info.kind == WallpaperKind::Image) w.BeginObject().Member(L"value",info.id).Member(L"label",WallpaperName(info.id)).EndObject();
            w.EndArray();
        }
        w.EndObject();
    }
    w.EndArray();
}

void Library::WriteOpen(json::Writer &w) const {
    if (open_.empty()) {
        w.Null();
        return;
    }
    const ThemeEntry *e = Entry(open_);
    const theme::Theme own = Own(open_), edited = Edited(open_);
    const ThemeOverrides &o = set_.OverridesFor(open_);
    const WallpaperInfo *wp = Wallpaper(edited.wallpaper);

    w.BeginObject();
    w.Member(L"id", open_).Member(L"name", e ? (e->builtIn ? i18n::Label(e->name) : e->name) : L"").Member(L"author", e ? e->author : L"");
    w.Member(L"builtIn", e && e->builtIn).Member(L"modifications", Modifications(open_));
    w.Member(L"canUndo", CanUndo()).Member(L"canRedo", CanRedo()).Key(L"revision").Int(Revision(open_));
    w.Key(L"wallpaper").BeginObject();
    w.Member(L"ref", edited.wallpaper).Member(L"name", WallpaperName(edited.wallpaper));
    w.Member(L"kind", WallpaperKindName(*this, edited.wallpaper)).Member(L"meta", WallpaperMeta(edited.wallpaper));
    // The file the page plays of a video wallpaper; empty where it shows the wallpaper as a picture.
    w.Member(L"video", PageVideo(edited.wallpaper));
    w.Member(L"modified", o.wallpaper.has_value()).Member(L"audio", wp && wp->hasAudio);
    // A wallpaper the logon screen stopped after it failed there: how many locks in a row, the last
    // one's time and reason. A scene's or web wallpaper's; at wallhealth::kMaxFailures it shows only its
    // still picture until it is tried again (--retry-wallpaper) or another wallpaper takes its place.
    if (wp && (wp->kind == WallpaperKind::Web || wp->kind == WallpaperKind::Scene)) {
        const std::map<std::wstring, wallhealth::Entry> health = stores_.WallpaperHealth();
        if (const auto it = health.find(wp->id); it != health.end() && it->second.failures > 0) {
            w.Key(L"health").BeginObject().Member(L"failures", it->second.failures).Member(L"stopped", it->second.failures >= wallhealth::kMaxFailures);
            w.Member(L"when", it->second.when).Member(L"why", it->second.why).EndObject();
        }
    }
    // A plugin's, once its program is no longer started; what it did before that is in the settings
    // page's list of plugins. Turned off there, nothing is waiting for another try.
    if (wp && wp->kind == WallpaperKind::Plugin &&
        std::find(set_.disabledPlugins.begin(), set_.disabledPlugins.end(), wp->id) == set_.disabledPlugins.end()) {
        const std::map<std::wstring, plugin::Run> runs = stores_.PluginRuns();
        if (const auto it = runs.find(wp->id);
            it != runs.end() && it->second.version == wp->pluginVersion && it->second.failures >= plugin::kMaxFailures) {
            w.Key(L"health").BeginObject().Member(L"failures", it->second.failures).Member(L"stopped", true);
            w.Member(L"when", it->second.when).Member(L"why", it->second.what).EndObject();
        }
    }
    // Its own size in pixels, which the page places it by (the focal point's marker).
    w.Member(L"width", wp ? wp->width : 0).Member(L"height", wp ? wp->height : 0);
    scenegraph::Document doc;
    if (LoadScene(open_,&doc)) {
        w.Key(L"scene").BeginObject().Member(L"id",L"wallpaper").Member(L"label",i18n::Tr("inspector.wallpaper"));
        w.Member(L"static",wp && wp->sceneFps == 0 && set_.render.quality == RenderQuality::Auto);
        w.Member(L"panels",0);
        WriteSceneSettings(w, doc, o.wallpaperValues);
        // Format 2 has no per-layer adjustments: everything a user changes is a setting.
        w.Key(L"parts").BeginArray();
        w.EndArray().EndObject();
    } else if (plugin::Manifest m; LoadPlugin(open_, &m)) {
        // A plugin's settings (plugin.h) as a scene's are shown, in the window's language.
        const std::wstring lang = i18n::Tag(i18n::Current());
        const skin::Values &given = o.wallpaperValues;
        const auto migrated = plugin::Migrated(m, given);
        w.Key(L"scene").BeginObject().Member(L"id", L"wallpaper").Member(L"label", i18n::Tr("inspector.wallpaper"));
        w.Member(L"static", false).Member(L"panels", 0).Member(L"plugin", true);
        w.Key(L"settings").BeginArray();
        for (const plugin::Setting &setting : m.settings) {
            const skin::Setting &s = setting.base;
            const plugin::Text text = plugin::TextOf(setting, lang);
            const std::wstring value = plugin::ValueOf(m, given, s.id);
            // A font file setting shows as a font that only the library's font files can be; a sound
            // as the file chosen, or the plugin's own.
            const wchar_t *kind = setting.file == L"audio" ? L"sound" : setting.file == L"font" ? L"font" : KindName(s.kind);
            w.BeginObject().Member(L"id", s.id).Member(L"kind", kind).Member(L"label", text.label).Member(L"detail", text.detail);
            w.Member(L"value", value).Member(L"modified", migrated.count(s.id) > 0);
            w.Member(L"min", s.min).Member(L"max", s.max).Member(L"step", s.step);
            w.Member(L"group", plugin::GroupOf(setting, lang)).Member(L"shown", plugin::Shown(m, given, setting));
            if (setting.menu) w.Member(L"menu", true);
            if (plugin::IsSound(setting)) w.Member(L"sound", true);
            if (!setting.file.empty()) w.Member(L"files", true);
            // Its picture, which the page asks the window for (host.cpp plugin-image/).
            if (!setting.image.empty()) w.Member(L"image", L"plugin-image/" + open_ + L"/" + s.id);
            if (setting.file == L"audio" && !value.empty()) {
                files::File f;
                const bool there = stores_.LoadFile(value, &f);
                w.Member(L"fileName", there ? f.name : L"").Member(L"missing", !there);
            }
            w.Key(L"options").BeginArray();
            for (const skin::Option &option : s.options)
                w.BeginObject().Member(L"value", option.value).Member(L"label", plugin::OptionOf(setting, option, lang)).EndObject();
            w.EndArray().EndObject();
        }
        // Its part instances (plugin.h Instance), each on its page, moved and sized on the stage as a
        // panel is: their placement as a panel's adjustments, empty while the plugin places the
        // instance itself; their own settings; and the parts there is room to add another of.
        w.EndArray().Key(L"parts").BeginArray();
        const std::vector<plugin::Instance> instances = plugin::Instances(m, given);
        for (const plugin::Instance &in : instances) {
            const plugin::Part &part = *in.part;
            const bool placed = plugin::Placed(m, given, in.id);
            // Named by its part and, where it has one, the value of its unique choice: which character.
            std::wstring label = plugin::LabelOf(part, lang);
            for (const plugin::Setting &s : part.settings)
                if (s.unique)
                    for (const skin::Option &option : s.base.options)
                        if (option.value == in.values.at(s.base.id)) label += L" \u00b7 " + plugin::OptionOf(s, option, lang);
            w.BeginObject().Member(L"key", in.id).Member(L"label", label).Member(L"modified", placed);
            w.Member(L"page", part.page == plugin::Page::Lock ? L"lock" : L"sign-in").Member(L"aspect", part.aspect);
            w.Member(L"auto", !placed).Member(L"removable", in.added);
            w.Key(L"settings").BeginArray();
            for (const plugin::Setting &setting : part.settings) {
                const skin::Setting &s = setting.base;
                const plugin::Text text = plugin::TextOf(setting, lang);
                const std::wstring key = in.id + L"." + s.id;
                w.BeginObject().Member(L"id", key).Member(L"kind", KindName(s.kind)).Member(L"label", text.label).Member(L"detail", text.detail);
                w.Member(L"value", in.values.at(s.id)).Member(L"modified", given.count(key) > 0 && !in.added);
                w.Member(L"min", s.min).Member(L"max", s.max).Member(L"step", s.step).Member(L"group", L"").Member(L"shown", true);
                w.Key(L"options").BeginArray();
                for (const skin::Option &option : s.options)
                    w.BeginObject().Member(L"value", option.value).Member(L"label", plugin::OptionOf(setting, option, lang)).EndObject();
                w.EndArray().EndObject();
            }
            w.EndArray().Key(L"adjustments").BeginArray();
            auto value = [&](const wchar_t *what) {
                const auto it = given.find(in.id + L"." + what);
                return placed && it != given.end() ? it->second : std::wstring();
            };
            w.BeginObject().Member(L"key", in.id + L".anchor").Member(L"label", i18n::Tr("inspector.part.anchor"));
            w.Member(L"detail", L"").Member(L"control", L"choice").Member(L"min", 0.0).Member(L"max", 0.0).Member(L"step", 0.0);
            w.Member(L"value", value(L"anchor")).Member(L"modified", placed).Key(L"options").BeginArray();
            for (const wchar_t *a : plugin::kAnchors) w.BeginObject().Member(L"value", a).Member(L"label", a).EndObject();
            w.EndArray().EndObject();
            const struct {
                const wchar_t *what;
                const char *label;
                double min, max, step;
            } numbers[] = {{L"offset-x", "inspector.part.offset_x", -plugin::kPartOffsetLimit, plugin::kPartOffsetLimit, 0.1},
                           {L"offset-y", "inspector.part.offset_y", -plugin::kPartOffsetLimit, plugin::kPartOffsetLimit, 0.1},
                           {L"size", "inspector.part.size", plugin::kPartSizeMin, plugin::kPartSizeMax, 0.1}};
            for (const auto &n : numbers) {
                w.BeginObject().Member(L"key", in.id + L"." + n.what).Member(L"label", i18n::Tr(n.label)).Member(L"detail", L"");
                w.Member(L"control", L"slider").Member(L"min", n.min).Member(L"max", n.max).Member(L"step", n.step);
                w.Member(L"value", value(n.what)).Member(L"modified", placed).Key(L"options").BeginArray().EndArray().EndObject();
            }
            w.EndArray().EndObject();
        }
        w.EndArray().Key(L"addable").BeginArray();
        for (const plugin::Part &part : m.parts)
            if (plugin::NextInstance(m, given, part.id, nullptr, nullptr))
                w.BeginObject().Member(L"part", part.id).Member(L"label", plugin::LabelOf(part, lang))
                    .Member(L"page", part.page == plugin::Page::Lock ? L"lock" : L"sign-in").EndObject();
        w.EndArray().EndObject();
    } else if (websettings::Document d; LoadWeb(open_, &d)) {
        // A web wallpaper's settings (websettings.h) as a scene's are shown, in the window's language:
        // a switch as on or off, a note as words with nothing to set. And whether its theme lets it
        // take clicks on the logon screen.
        namespace ws = websettings;
        const i18n::Lang lang = i18n::Current();
        const skin::Values &given = o.wallpaperValues;
        w.Key(L"scene").BeginObject().Member(L"id", L"wallpaper").Member(L"label", i18n::Tr("inspector.wallpaper"));
        w.Member(L"static", false).Member(L"panels", 0).Member(L"web", true);
        w.Member(L"interactive", o.wallpaperInteractive.value_or(false));
        // Whether its still is one the person chose from the preview, not the page's first frame.
        w.Member(L"chosenStill", o.still.has_value());
        w.Key(L"settings").BeginArray();
        for (size_t k = 0; k < d.settings.size(); ++k) {
            const ws::Setting &s = d.settings[k];
            const std::wstring label = s.label.In(lang);
            const std::wstring value = ws::ValueOf(s, given);
            const wchar_t *kind = s.kind == ws::Kind::Toggle   ? L"toggle"
                                  : s.kind == ws::Kind::Number ? L"number"
                                  : s.kind == ws::Kind::Color  ? L"color"
                                  : s.kind == ws::Kind::Text   ? L"text"
                                  : s.kind == ws::Kind::Note   ? L"note"
                                  : s.kind == ws::Kind::File   ? L"file"
                                                               : L"choice";
            const double step = s.step > 0 ? s.step : std::pow(10.0, -s.precision);
            w.BeginObject().Member(L"id", s.kind == ws::Kind::Note ? L"note." + std::to_wstring(k) : s.id).Member(L"kind", kind);
            w.Member(L"label", label.empty() ? s.name : label).Member(L"detail", L"");
            w.Member(L"value", s.kind == ws::Kind::Toggle ? (value == L"true" ? L"on" : L"off") : value);
            w.Member(L"modified", !s.id.empty() && given.count(s.id) > 0);
            w.Member(L"min", s.min).Member(L"max", s.max).Member(L"step", step);
            w.Member(L"group", s.group >= 0 && (size_t)s.group < d.groups.size() ? d.groups[(size_t)s.group].label.In(lang) : L"");
            w.Member(L"shown", ws::Shown(d, given, s));
            // A file setting: what it takes, and the file chosen by its name, or missing.
            if (s.kind == ws::Kind::File) {
                w.Member(L"accept", s.accept);
                if (files::File f; !value.empty()) {
                    const bool there = stores_.LoadMedia(value, &f) || stores_.LoadFile(value, &f);
                    w.Member(L"fileName", there ? f.name : L"").Member(L"missing", !there);
                }
            }
            w.Key(L"options").BeginArray();
            for (const ws::Option &option : s.options) {
                const std::wstring shown = option.label.In(lang);
                w.BeginObject().Member(L"value", option.value).Member(L"label", shown.empty() ? option.value : shown).EndObject();
            }
            w.EndArray().EndObject();
        }
        w.EndArray().Key(L"parts").BeginArray();
        w.EndArray().EndObject();
    }
    w.EndObject();
    // The greeting played at the desktop: what it is now, what the scene suggests, and the scene's
    // sounds it does not play yet, which the page offers to add.
    {
        const greeting::Greeting g = Greeting(open_);
        auto sound = [&](const greeting::Sound &s) {
            w.BeginObject().Member(L"ref", s.ref).Member(L"label", s.label).Member(L"seconds", std::round(s.seconds * 10.0) / 10.0);
            w.Member(L"scene", s.scene).EndObject();
        };
        w.Key(L"greeting").BeginObject();
        w.Member(L"on", g.on).Member(L"onModified", o.greeting.has_value());
        w.Member(L"volume", Percents(g.volume)).Member(L"ownVolume", Percents(g.ownVolume)).Member(L"volumeModified", o.greetingVolume.has_value());
        w.Member(L"soundsModified", o.greetingSounds.has_value()).Member(L"suggested", !g.ownSounds.empty());
        w.Key(L"sounds").BeginArray();
        for (const greeting::Sound &s : g.sounds) sound(s);
        w.EndArray().Key(L"offered").BeginArray();
        for (const greeting::Sound &s : g.offered)
            if (std::none_of(g.sounds.begin(), g.sounds.end(), [&](const greeting::Sound &x) { return x.ref == s.ref; })) sound(s);
        w.EndArray().EndObject();
    }
    // The background music: what plays now and why, what the theme itself gives, and whether the
    // wallpaper has a sound track to offer.
    {
        const music::Music m = Music(open_);
        auto source = [](music::Source s) {
            return s == music::Source::File ? L"file" : s == music::Source::Video ? L"video" : L"none";
        };
        w.Key(L"music").BeginObject();
        w.Member(L"source", source(m.source)).Member(L"chosen", m.chosen).Member(L"modified", o.music.has_value());
        auto tracks = [&w](const wchar_t *key, const std::vector<music::Track> &list) {
            w.Key(key).BeginArray();
            for (const music::Track &t : list)
                w.BeginObject().Member(L"file", t.file).Member(L"label", t.label).Member(L"seconds", std::round(t.seconds * 10.0) / 10.0).EndObject();
            w.EndArray();
        };
        tracks(L"tracks", m.tracks);
        w.Member(L"own", m.own);
        tracks(L"ownTracks", m.ownTracks);
        w.Member(L"volume", Percents(m.volume)).Member(L"ownVolume", Percents(m.ownVolume));
        w.Member(L"volumeModified", o.musicVolume.has_value());
        w.Member(L"crossfade", Tenths(m.crossfade)).Member(L"ownCrossfade", Tenths(m.ownCrossfade));
        w.Member(L"crossfadeModified", o.musicCrossfade.has_value());
        w.Member(L"videoHasSound", m.videoHasSound).Member(L"video", m.videoHasSound ? edited.wallpaper : L"");
        w.EndObject();
    }
    w.Member(L"fit", ToString(edited.fit)).Member(L"fitModified", o.fit.has_value());
    w.Key(L"focus").BeginArray().Number(Thousandths(edited.focus.x)).Number(Thousandths(edited.focus.y)).EndArray();
    w.Member(L"focusModified", o.focus.has_value());
    w.Key(L"ownFocus").BeginArray().Number(Thousandths(own.focus.x)).Number(Thousandths(own.focus.y)).EndArray();
    // What the theme itself says, to put back.
    w.Member(L"ownWallpaper", own.wallpaper).Member(L"ownFit", ToString(own.fit));
    w.Member(L"plugin", !PluginOf(open_).empty());
    w.Member(L"brightness", Percents(edited.brightness)).Member(L"brightnessModified", o.brightness.has_value());
    w.Member(L"ownBrightness", Percents(own.brightness));
    w.Member(L"blur", Tenths(edited.blur)).Member(L"blurModified", o.blur.has_value()).Member(L"ownBlur", Tenths(own.blur));
    w.Member(L"crossfade", Tenths(edited.crossfade)).Member(L"crossfadeModified", o.crossfade.has_value());
    w.Member(L"ownCrossfade", Tenths(own.crossfade));
    // One this version does not have is as none.
    const auto known = [](const std::wstring &name) { return material::ForThemes(name) ? name : std::wstring(); };
    w.Member(L"material", known(edited.material)).Member(L"materialModified", o.material.has_value()).Member(L"ownMaterial", known(own.material));
    std::vector<skin::Option> materials;
    for (const material::Material &m : material::All())
        if (!m.chosen) materials.push_back({m.id, m.label});
    w.Key(L"materials").BeginObject();
    WriteOptions(w, materials);
    w.EndObject();
    w.Member(L"wake", ToString(edited.wake)).Member(L"wakeModified", o.wake.has_value());
    w.Member(L"wakeSeconds", (double)edited.wakeSeconds).Member(L"wakeSecondsModified", o.wakeSeconds.has_value());
    w.Member(L"ownWake", ToString(own.wake)).Member(L"ownWakeSeconds", (double)own.wakeSeconds);
    w.Member(L"room", (int)(theme::kMaxInstances - std::min(theme::kMaxInstances, edited.components.size())));

    // The layers cut out of its wallpaper, and the whole stack of components and layers, both from the
    // bottom up, with where each may be moved (MoveTo). A layer's picture is named by its shape too: a
    // project's theme keeps its id while a layer of it is cut out anew.
    // A plugin's are named in the interface's language, as its plugin.xml has them.
    plugin::Manifest named;
    if (!edited.layers.empty() && edited.layers.front().plugins) LoadPlugin(open_, &named);
    w.Key(L"layers").BeginArray();
    for (const theme::Layer &l : edited.layers) {
        const auto label = std::find_if(named.layers.begin(), named.layers.end(), [&](const plugin::Layer &p) { return p.id == l.id; });
        w.BeginObject().Member(L"id", l.id).Member(L"name", label == named.layers.end() ? l.name : plugin::LabelOf(*label, i18n::Tag(i18n::Current())));
        if (!l.OfScene()) w.Member(L"picture", L"shape/" + open_ + L"/" + l.id + L"/" + l.shape.substr(0, 16) + L".png");
        w.EndObject();
    }
    w.EndArray();
    const std::vector<StackItem> stack = StackOf(edited);
    w.Key(L"stack").BeginArray();
    for (size_t n = 0; n < stack.size(); ++n) {
        const StackItem &i = stack[n];
        w.BeginObject().Member(L"id", i.id).Member(L"kind", i.layer ? L"layer" : L"component");
        w.Member(L"lowest", (int)i.lowest).Member(L"highest", (int)i.highest);
        auto step = [&](const wchar_t *key, size_t to) {
            w.Key(key);
            if (to == n) w.Null();
            else w.Int((int)to);
        };
        step(L"backward", i.backward);
        step(L"forward", i.forward);
        w.EndObject();
    }
    w.EndArray();

    w.Key(L"instances").BeginArray();
    for (const theme::Instance &i : edited.components) {
        skin::Skin skin;
        const bool loaded = LoadSkin(i.ref, &skin);
        const auto io = o.instances.find(i.id);
        // What the person set, a built-in component's old keys read as its keys now (Migrated).
        const skin::Values mine = io != o.instances.end() ? Migrated(i.ref, io->second.values) : skin::Values{};
        // Of those, the values the component does not take: kept under keys it no longer has (1.0's
        // built-in components had keys theirs now do not), or out of its range now, they change nothing
        // (ResolveTheme leaves them out). They do not make it modified, and resetting it takes them away
        // (the page adds them to the keys it clears).
        std::vector<std::wstring> stale;
        if (loaded)
            for (const auto &[key, value] : mine)
                if (!skin::Accepts(skin, key, value)) stale.push_back(key);
        w.BeginObject();
        w.Member(L"id", i.id).Member(L"ref", i.ref).Member(L"label", InstanceLabel(edited, i));
        w.Member(L"base", own.Find(i.id) != nullptr).Member(L"visible", i.visible).Member(L"missing", !loaded);
        w.Member(L"modified", mine.size() > stale.size()).Member(L"builtIn", IsBuiltInComponent(i.ref));
        w.Key(L"stale").BeginArray();
        for (const std::wstring &key : stale) w.String(key);
        w.EndArray();
        w.Member(L"author", loaded ? skin.author : L"");
        // A format 2 component that keeps data on the Feed page, which its panel links to.
        w.Member(L"feed", loaded && skin.format2 && !skin.format2->feed.empty());
        // A format 2 component, whose panels may be larger than the display and far past its edges.
        w.Member(L"format2", loaded && skin.format2 != nullptr);
        // What it shows besides the clock: the battery, what is playing, a countdown.
        w.Key(L"sources").BeginArray();
        if (loaded)
            for (data::Source s : skin::SourcesOf(skin)) w.String(i18n::Label(data::LabelOf(s)));
        w.EndArray();
        if (loaded) {
            const std::vector<skin::Part> parts = skin::Parts(skin);
            int panels = 0;
            // Panels are p1, p2...; a format 2 component's reflection is its own part, not a panel.
            for (const skin::Part &p : parts) panels += p.key.find(L'.') == std::wstring::npos && p.key[0] == L'p' && p.key.size() > 1 && iswdigit(p.key[1]);
            w.Member(L"panels", panels);

            // An adjustment shows as changed when a setting that places its panel is overridden:
            // putting the adjustment back puts that setting back too (ClearValues). Other settings
            // that feed it (the component's colour, its font) stay as they are when it is put
            // back, so they do not make it look changed.
            std::set<std::wstring> fedModified;
            for (const skin::Setting &s : skin.settings)
                if (mine.count(s.id) && Folded(skin, s.id))
                    for (const std::wstring &k : skin::AdjustmentsOf(skin, s.id)) fedModified.insert(k);

            // What a value set by hand would be if it had not been: what putting it back makes it, all else as
            // it is (SetValue takes the value away when it is given that).
            const theme::Instance *theirs = own.Find(i.id);
            auto unset = [&](const skin::Adjustment &a) {
                skin::Values sets = i.sets;
                sets.erase(a.key);
                if (theirs && theirs->ref == i.ref)
                    if (const auto it = theirs->sets.find(a.key); it != theirs->sets.end()) sets[a.key] = it->second;
                return skin::Effective(skin, sets, a);
            };
            auto adjustment = [&](const skin::Adjustment &a, const std::wstring &label) {
                w.Member(L"key", a.key).Member(L"label", label).Member(L"detail", i18n::Label(a.detail));
                w.Member(L"control", ControlName(a.control)).Member(L"min", a.min).Member(L"max", a.max);
                w.Member(L"step", a.step).Member(L"value", skin::Effective(skin, i.sets, a));
                w.Member(L"modified", mine.count(a.key) > 0 || fedModified.count(a.key) > 0);
                if (mine.count(a.key)) w.Member(L"own", unset(a));
                WriteOptions(w, a.options);
            };

            // What is offered with a setting rather than among the parts: the value a strength
            // switch turns on and off, the one value a setting is all there is to (StandsFor), and
            // whether a part is shown where a switch says so (the page lists those switches under
            // Content). A part shown or hidden by hand against its switch stays among the parts, so
            // that it can be put back. Any other value a switch feeds (a weight that a bold switch
            // sets on several texts) stays among the parts too; turning the switch clears it there
            // (SetValue).
            std::set<std::wstring> withSetting, shownBySwitch;
            w.Key(L"settings").BeginArray();
            for (const skin::Setting &s : skin.settings) {
                const skin::Adjustment *only = StandsFor(skin, parts, s);
                w.BeginObject();
                // A format 2 place is kept as text ("lat,lon"); the page searches for it by name.
                const alc::Setting *declared = skin.format2 ? skin.format2->FindSetting(s.id) : nullptr;
                const bool place = declared && declared->kind == alc::SettingKind::Place;
                w.Member(L"id", s.id).Member(L"kind", place ? L"place" : KindName(s.kind)).Member(L"label", Said(skin, s.label));
                w.Member(L"detail", Said(skin, s.detail)).Member(L"folded", Folded(skin, s.id));
                w.Member(L"content", Content(skin, s));
                // A format 2 setting's place on the page (alc.h): its group, the switch or the choice it
                // shows under and in which state (the option chosen), and the setting whose value it
                // takes until set.
                if (!s.group.empty()) w.Member(L"groupId", s.group);
                if (!s.parent.empty()) w.Member(L"parent", s.parent).Member(L"whileOff", s.whileOff);
                if (!s.whileOption.empty()) w.Member(L"whileOption", s.whileOption);
                if (!s.unit.empty()) w.Member(L"unit", s.unit);
                if (s.zeroNone) w.Member(L"zeroNone", true);
                if (!s.follows.empty()) {
                    const skin::Setting *f = skin.Find(s.follows);
                    w.Member(L"follows", s.follows).Member(L"followsLabel", f ? Said(skin, f->label) : s.follows);
                } else if (declared && alc::FollowsTheme(*skin.format2, i.sets, *declared)) {
                    w.Member(L"follows", skin::kThemeMaterial).Member(L"followsLabel", i18n::Tr("inspector.material"));
                }
                if (!only) {
                    const std::wstring value = skin::ValueOf(skin, s, i.sets);
                    w.Member(L"value", value).Member(L"modified", mine.count(s.id) > 0);
                    w.Member(L"min", s.min).Member(L"max", s.max).Member(L"step", s.step);
                    // A picture chosen: what the library says of it, or that it is missing.
                    if (s.kind == skin::SettingKind::Picture && !value.empty()) {
                        files::File f;
                        const bool there = stores_.LoadPicture(value, &f);
                        w.Member(L"fileName", there ? f.name : L"").Member(L"missing", !there);
                        if (there) w.Member(L"width", f.width).Member(L"height", f.height);
                    }
                    WriteOptions(w, s.options, &skin);
                } else {
                    // The value in effect: set by hand or by the theme, else the setting's. Putting
                    // the setting back puts back both (the page's reset clears `adjusts` too).
                    withSetting.insert(only->key);
                    w.Member(L"adjusts", only->key);
                    w.Member(L"value", i.sets.count(only->key) ? skin::Effective(skin, i.sets, *only) : skin::ValueOf(skin, s, i.sets));
                    w.Member(L"modified", mine.count(s.id) > 0 || mine.count(only->key) > 0);
                    const bool number = s.kind == skin::SettingKind::Number;
                    w.Member(L"min", number ? std::min(s.min, only->min) : s.min);
                    w.Member(L"max", number ? std::max(s.max, only->max) : s.max);
                    w.Member(L"step", number && only->step > 0 ? std::min(s.step, only->step) : s.step);
                    std::vector<skin::Option> options = s.options;
                    for (const skin::Option &more : only->options)
                        if (std::none_of(options.begin(), options.end(), [&](const skin::Option &x) { return x.value == more.value; }))
                            options.push_back(more);
                    WriteOptions(w, options, &skin);
                }
                Strength strength;
                if (StrengthOf(skin, parts, s, &strength)) {
                    withSetting.insert(strength.adjustment->key);
                    w.Key(L"strength").BeginObject();
                    adjustment(*strength.adjustment, StrengthLabel(*strength.adjustment));
                    w.Member(L"when", strength.when);
                    w.EndObject();
                } else if (s.kind == skin::SettingKind::Toggle) {
                    for (const std::wstring &k : skin::AdjustmentsOf(skin, s.id))
                        if (EndsWith(k, L".show")) shownBySwitch.insert(k);
                }
                w.EndObject();
            }
            w.EndArray();

            // A format 2 component's groups, in the order written: cards of their own, or rows of
            // the Properties card that open to a page. A ready-made group without a label of its
            // own is called what it is.
            if (skin.format2) {
                w.Key(L"groups").BeginArray();
                for (const alc::Group &g : skin.format2->groups) {
                    bool modified = false;
                    for (const skin::Setting &s : skin.settings) modified = modified || (s.group == g.id && mine.count(s.id));
                    w.BeginObject().Member(L"id", g.id).Member(L"label", !g.label.empty() ? Said(skin, g.label) : PresetLabel(g.preset));
                    w.Member(L"preset", alc::PresetName(g.preset)).Member(L"properties", g.properties);
                    // The switch its row carries, or the option of a choice that the page shows it for.
                    w.Member(L"toggle", g.option.empty() ? g.toggle : L"").Member(L"modified", modified);
                    if (!g.option.empty()) w.Key(L"whileChosen").BeginObject().Member(L"id", g.toggle).Member(L"option", g.option).EndObject();
                    // Which of the fields that materials share each one uses: the page shows no others.
                    if (g.preset == alc::Preset::Backdrop) {
                        w.Key(L"materials").BeginObject();
                        for (const material::Material &m : material::All()) {
                            w.Key(m.id).BeginArray();
                            for (const std::wstring &field : material::Uses(m)) w.String(field);
                            w.EndArray();
                        }
                        w.EndObject();
                    }
                    w.EndObject();
                }
                w.EndArray();
            }

            w.Key(L"parts").BeginArray();
            for (const skin::Part &whole : parts) {
                skin::Part p = whole;
                p.adjustments.erase(std::remove_if(p.adjustments.begin(), p.adjustments.end(),
                                                   [&](const skin::Adjustment &a) {
                                                       return withSetting.count(a.key) || (shownBySwitch.count(a.key) && !mine.count(a.key));
                                                   }),
                                    p.adjustments.end());
                if (p.adjustments.empty()) continue;
                bool modified = false;
                for (const skin::Adjustment &a : p.adjustments) modified = modified || mine.count(a.key) || fedModified.count(a.key);
                w.BeginObject().Member(L"key", p.key).Member(L"label", Said(skin, p.label)).Member(L"modified", modified);
                w.Key(L"adjustments").BeginArray();
                for (const skin::Adjustment &a : p.adjustments) {
                    w.BeginObject();
                    adjustment(a, i18n::Label(a.label));
                    w.EndObject();
                }
                w.EndArray().EndObject();
            }
            w.EndArray();
        }
        w.EndObject();
    }
    w.EndArray();
    w.EndObject();
}

}  // namespace app
