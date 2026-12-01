#include "animelogon/components.h"

#include <windows.h>

#include <map>
#include <mutex>

#include <algorithm>

#include "animelogon/alc.h"
#include "animelogon/package.h"
#include "animelogon/sha256.h"
#include "animelogon/library.h"
#include "animelogon/paths.h"
#include "animelogon/secure.h"
#include "animelogon/text.h"

namespace animelogon {
namespace {

constexpr size_t kMaxComponentBytes = 64 * 1024;

// The built-in components below, like the clock in skin.cpp, are templates for components of
// one's own: their XML may also be used under the MIT License, as in
// skills/animelogon-components/LICENSE, so what is made from them need not use the MPL.
const wchar_t *const kPositions = LR"(
      <option value="top-left" label="左上"/>
      <option value="top" label="上方居中"/>
      <option value="top-right" label="右上"/>
      <option value="left" label="左侧居中"/>
      <option value="center" label="居中"/>
      <option value="right" label="右侧居中"/>
      <option value="bottom-left" label="左下"/>
      <option value="bottom" label="下方居中"/>
      <option value="bottom-right" label="右下"/>
    )";

// What a built-in component draws its words with, so that the three read as one family beside
// the clock: a tight shadow that lifts the strokes off a light wallpaper and a wide, faint one
// that darkens just around them. A backdrop is there for those who want a plate behind them; it
// is off until its switch says otherwise.
const wchar_t *const kFinish = LR"(
    <shadow label="阴影" blur="0.05" opacity="0.5" y="0.025"/>
    <shadow label="外围阴影" blur="0.35" opacity="0.22" y="0.06"/>
    <backdrop label="背景底板" opacity="$plate" shape="plate" radius="0.45" padding-x="0.7" padding-y="0.5" color="#101218"/>)";

// The switch that puts a plate behind a component; its default is off.
const wchar_t *const kPlate =
    LR"(<toggle id="plate" label="背景底板" detail="在组件下方显示半透明圆角底板，提高在浅色壁纸上的可读性。" default="off" on="0.4" off="0"/>)";

// The battery: its icon and charge, and while on battery roughly how long it will last; while
// plugged in, optionally that it is charging. On a machine with no battery, nothing -- or a plug
// and 交流电源, when that is switched on; nothing when Windows cannot tell where the power comes
// from. The texts keep the places they had before (p1.l1.t1 is still the icon), with the newer
// ones after them, so adjustments made to the older ones still find them.
std::string BatteryText() {
    return ToUtf8(std::wstring(LR"(<?xml version="1.0" encoding="utf-8"?>
<component format="1" name="电量" author="AnimeLogon">
  <settings>
    <choice id="position" label="位置" detail="边距随分辨率自动调整。" default="top-right">)") + kPositions + LR"(</choice>
    <number id="size" label="大小" detail="电量数字的字号，以屏幕高度的百分比计。" default="2.6" min="1.5" max="8" step="0.1"/>
    <font id="font" label="字体" detail="列出为所有用户安装的字体和导入的字体文件。" default=""/>
    <color id="color" label="颜色" default="#FFFFFF"/>
    <toggle id="icon" label="电池图标" detail="在电量前显示电池图标，图标随电量和充电状态变化。" default="on" on="true" off="false"/>
    <toggle id="remaining" label="剩余时间" detail="使用电池供电时，显示预计剩余使用时间。" default="on" on="true" off="false"/>
    <toggle id="status" label="充电状态" detail="接通电源时显示「正在充电」或「已接通电源」。" default="off" on="true" off="false"/>
    <toggle id="mains" label="无电池时显示电源状态" detail="在没有电池的设备上显示「交流电源」。" default="off" on="true" off="false"/>
    )" + kPlate + LR"(
  </settings>
  <panel anchor="$position" size="$size" margin="4.5" when="power.source">
    <line>
      <text label="电池图标" value="{battery.glyph}" show="$icon" font="Segoe Fluent Icons" color="$color" size="1.2" rise="-0.24"/>
      <text label="电量" value="{battery.percent}%" when="battery.percent" font="$font" weight="semibold" color="$color" space="0.32" figures="tabular"/>
      <text label="剩余时间" value="{battery.remaining.long}" when="battery.state=discharging" show="$remaining" font="$font" color="$color" opacity="0.85" size="0.72" space="0.5"/>
      <text label="电源图标" value="&#xE95F;" when="battery.state=none" show="$mains" font="Segoe Fluent Icons" color="$color" size="0.85" rise="-0.12"/>
      <text label="电源状态" value="{power.status}" when="battery.state=none" show="$mains" font="$font" weight="semibold" color="$color" space="0.32"/>
      <text label="充电状态" value="{battery.status}" when="power.source=mains" show="$status" font="$font" color="$color" opacity="0.85" size="0.72" space="0.5"/>
    </line>)" + kFinish + LR"(
  </panel>
</component>
)");
}

// What is playing in the signed-in person's session, on their own lock screen only. When nothing
// is, nothing -- as Windows' own media controls go -- unless 未在播放 is switched on. Every line
// starts at the same edge: the title, the artist, and the progress line led by the play or pause
// icon. A long title or artist is cut short with an ellipsis rather than shrinking the rest. The
// icon before the title, which this component once showed, is still there for those who turn it
// on; it hangs to the left so that the lines below stay under the title.
std::string MediaText() {
    return ToUtf8(std::wstring(LR"(<?xml version="1.0" encoding="utf-8"?>
<component format="1" name="正在播放" author="AnimeLogon">
  <settings>
    <choice id="position" label="位置" detail="边距随分辨率自动调整。" default="bottom-left">)") + kPositions + LR"(</choice>
    <number id="size" label="大小" detail="标题文字的字号，以屏幕高度的百分比计。" default="2.4" min="1.5" max="8" step="0.1"/>
    <font id="font" label="字体" detail="列出为所有用户安装的字体和导入的字体文件。" default=""/>
    <color id="color" label="颜色" default="#FFFFFF"/>
    <toggle id="icon" label="播放状态图标" detail="在进度条前显示播放或暂停图标。" default="on" on="true" off="false"/>
    <toggle id="artist" label="艺术家" default="on" on="true" off="false"/>
    <toggle id="album" label="专辑" detail="显示在艺术家之后。" default="off" on="true" off="false"/>
    <toggle id="progress" label="进度条" default="on" on="true" off="false"/>
    <toggle id="time" label="播放时间" detail="在进度条之后显示当前位置和总时长。" default="on" on="true" off="false"/>
    <toggle id="idle" label="无播放内容时显示提示" detail="没有正在播放的媒体时显示「未在播放」。" default="off" on="true" off="false"/>
    )" + kPlate + LR"(
  </settings>
  <panel anchor="$position" size="$size" margin="4.5">
    <line>
      <text label="标题前图标" value="{media.glyph}" show="false" font="Segoe Fluent Icons" color="$color" size="0.62" opacity="0.9" hang="true" rise="0.03"/>
      <text label="标题" value="{media.title}" font="$font" weight="semibold" color="$color" space="0.45" max="15"/>
      <text label="提示图标" value="&#xEC4F;" when="!media.title" show="$idle" font="Segoe Fluent Icons" color="$color" opacity="0.7" size="0.7" rise="0.03"/>
      <text label="播放状态" value="{media.status}" when="!media.title" show="$idle" font="$font" color="$color" opacity="0.7" space="0.35"/>
    </line>
    <line gap="0.32" when="media.artist">
      <text label="艺术家" value="{media.artist}" show="$artist" font="$font" color="$color" opacity="0.8" size="0.78" max="16"/>
      <text label="专辑" value="  ·  {media.album}" when="media.album" show="$album" font="$font" color="$color" opacity="0.6" size="0.78" max="14"/>
    </line>
    <line gap="0.55" when="media.progress">
      <text label="播放状态图标" value="{media.glyph}" show="$icon" font="Segoe Fluent Icons" color="$color" size="0.5" opacity="0.9" rise="-0.06"/>
      <bar label="进度条" value="{media.progress}" show="$progress" length="8" thickness="0.09" color="$color" track="$color" track-opacity="0.3" space="0.4"/>
      <text label="当前位置" value="{media.position}" show="$time" font="$font" color="$color" opacity="0.85" size="0.6" space="0.5" figures="tabular"/>
      <text label="总时长" value=" / {media.duration}" when="media.duration" show="$time" font="$font" color="$color" opacity="0.6" size="0.6" figures="tabular"/>
    </line>)" + kFinish + LR"(
  </panel>
</component>
)");
}

struct BuiltIn {
    const wchar_t *id;
    std::string (*text)();
};
const BuiltIn kBuiltIns[] = {{L"battery", BatteryText}, {L"media", MediaText}};

// The built-in components written as format 2: common/components/<id>.alc, built in by
// common/CMakeLists.txt as the files' bytes. They are templates too, and are read and drawn as any
// imported component.alc is.
struct BuiltInFile {
    const wchar_t *id;
    const unsigned char *bytes;
    size_t size;
};
#include "animelogon/builtin_components.inc"

// The order the component library lists the built-in ones in, after the clock.
const wchar_t *const kBuiltInOrder[] = {L"battery", L"media", L"countdown", L"spectrum"};

const BuiltInFile *BuiltInAlc(const std::wstring &id) {
    for (const BuiltInFile &f : kBuiltInFiles)
        if (id == f.id) return &f;
    return nullptr;
}

const BuiltIn *BuiltInXml(const std::wstring &id) {
    for (const BuiltIn &b : kBuiltIns)
        if (id == b.id) return &b;
    return nullptr;
}

bool IsHexId(const std::wstring &id) {
    if (id.size() != 16) return false;
    for (wchar_t c : id)
        if (!((c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f'))) return false;
    return true;
}

bool IsDirectory(const std::wstring &path) {
    const DWORD attrs = GetFileAttributesW(path.c_str());
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY);
}

bool LoadStored(const std::wstring &id, skin::Skin *component, std::wstring *why) {
    std::vector<uint8_t> bytes;
    std::wstring reason;
    // A format 2 component's folder holds component.alc in place of component.xml.
    const std::wstring alcPath = ComponentAlcPath(id);
    if (GetFileAttributesW(alcPath.c_str()) != INVALID_FILE_ATTRIBUTES) {
        if (!secure::IsTrusted(alcPath, &reason)) return *why = L"component.alc " + reason, false;
        if (!secure::ReadFileBytes(alcPath, &bytes, alc::kMaxBytes)) return *why = L"component.alc could not be read", false;
        auto parsed = std::make_shared<alc::Component>();
        if (!alc::Parse(std::string_view((const char *)bytes.data(), bytes.size()), parsed.get(), &reason, alc::ImportsFrom(ComponentDir(id), true)))
            return *why = L"component.alc " + reason, false;
        *component = skin::FromFormat2(std::move(parsed), ComponentDir(id));
        return true;
    }
    const std::wstring path = ComponentFilePath(id);
    if (!secure::IsTrusted(path, &reason)) return *why = L"component.xml " + reason, false;
    if (!secure::ReadFileBytes(path, &bytes, kMaxComponentBytes)) return *why = L"component.xml could not be read", false;
    skin::Skin parsed;
    if (!skin::Parse(std::string_view((const char *)bytes.data(), bytes.size()), &parsed, &reason))
        return *why = L"component.xml " + reason, false;
    *component = std::move(parsed);
    return true;
}

}  // namespace

bool IsBuiltInComponent(const std::wstring &id) {
    for (const std::wstring &b : BuiltInComponents())
        if (id == b) return true;
    return false;
}

const std::vector<std::wstring> &BuiltInComponents() {
    static const std::vector<std::wstring> ids = [] {
        std::vector<std::wstring> out{kClockComponent};
        for (const wchar_t *id : kBuiltInOrder)
            if (BuiltInXml(id) || BuiltInAlc(id)) out.push_back(id);
        return out;
    }();
    return ids;
}

bool BuiltInSource(const std::wstring &id, std::string *utf8, bool *format2) {
    if (const BuiltInFile *f = BuiltInAlc(id)) {
        utf8->assign((const char *)f->bytes, f->size);
        if (format2) *format2 = true;
        return true;
    }
    skin::Skin s;
    if (!BuiltInComponent(id, &s)) return false;
    *utf8 = skin::Normalize(s);
    if (format2) *format2 = false;
    return true;
}

bool BuiltInComponent(const std::wstring &id, skin::Skin *component) {
    if (id == kClockComponent) {
        *component = skin::Default();
        return true;
    }
    const BuiltIn *xml = BuiltInXml(id);
    const BuiltInFile *alc = BuiltInAlc(id);
    if (!xml && !alc) return false;
    static std::map<std::wstring, skin::Skin> parsed;
    static std::mutex lock;
    std::lock_guard<std::mutex> hold(lock);
    auto it = parsed.find(id);
    if (it == parsed.end()) {
        skin::Skin s;
        if (alc) {
            // It has no folder: no assets, and nothing it imports.
            auto c = std::make_shared<alc::Component>();
            if (!alc::Parse(std::string_view((const char *)alc->bytes, alc->size), c.get(), nullptr)) return false;
            s = skin::FromFormat2(std::move(c), L"");
        } else if (!skin::Parse(xml->text(), &s, nullptr)) {
            return false;
        }
        it = parsed.emplace(id, std::move(s)).first;
    }
    *component = it->second;
    return true;
}

namespace {

using Moves = std::vector<std::pair<std::wstring, std::wstring>>;

// What every built-in panel had in format 1 and is a panel's key, a setting or a ready-made group now:
// the panel's place and size as settings, its opacity, how it came in.
void PanelMoves(Moves *out) {
    out->insert(out->end(), {{L"position", L"p1.anchor"},          {L"size", L"p1.size"},
                             {L"p1.opacity", L"opacity"},          {L"p1.enter", L"animation.effect"},
                             {L"p1.enter-delay", L"animation.delay"}, {L"p1.enter-duration", L"animation.duration"}});
}

// A format 1 text's adjustments (pN.lN.tN.*), as the settings of the group it is now. A text's show,
// and its space before it, only where the group has them.
void TextMoves(Moves *out, const std::wstring &text, const std::wstring &group, bool show, bool space) {
    for (const wchar_t *a : {L"font", L"weight", L"size", L"color", L"opacity", L"tracking", L"rise", L"max", L"figures", L"style", L"case"})
        out->emplace_back(text + L"." + a, group + L"." + a);
    if (show) out->emplace_back(text + L".show", group + L".show");
    if (space) out->emplace_back(text + L".space", group + L".space");
}

// A format 1 shadow's adjustments (pN.sM.*), as a ready-made shadow's settings.
void ShadowMoves(Moves *out, const std::wstring &shadow, const std::wstring &group) {
    for (const wchar_t *a : {L"opacity", L"blur", L"x", L"y", L"color"}) out->emplace_back(shadow + L"." + a, group + L"." + a);
}

}  // namespace

const std::vector<std::pair<std::wstring, std::wstring>> &BuiltInMigration(const std::wstring &id) {
    static const std::vector<std::pair<std::wstring, std::wstring>> none;
    // The countdown: its texts are groups of the Properties card, its plate's switch a setting with
    // its strength under it, the look of the plate a group, its two shadows ready-made ones.
    static const Moves countdown = [] {
        Moves out;
        PanelMoves(&out);
        out.insert(out.end(), {{L"words", L"content.words"}, {L"p1.align", L"layout.align"}, {L"p1.l2.gap", L"layout.gap"},
                               {L"p1.b.opacity", L"plate_strength"}, {L"p1.b.shape", L"backdrop.shape"}, {L"p1.b.color", L"backdrop.color"},
                               {L"p1.b.radius", L"backdrop.radius"}, {L"p1.b.padding-x", L"backdrop.padding_x"},
                               {L"p1.b.padding-y", L"backdrop.padding_y"}});
        TextMoves(&out, L"p1.l1.t1", L"prefix", false, false);
        TextMoves(&out, L"p1.l1.t2", L"days", true, true);
        TextMoves(&out, L"p1.l1.t3", L"unit", false, true);
        TextMoves(&out, L"p1.l2.t1", L"today", true, false);
        ShadowMoves(&out, L"p1.s1", L"shadow");
        ShadowMoves(&out, L"p1.s2", L"halo");
        return out;
    }();
    static const std::vector<std::pair<std::wstring, std::wstring>> spectrum = [] {
        std::vector<std::pair<std::wstring, std::wstring>> out = {
            {L"position", L"p1.anchor"},          {L"size", L"p1.size"},
            {L"p1.opacity", L"opacity"},          {L"p1.l1.a1.length", L"width"},
            {L"p1.l1.a1.idle-opacity", L"idle_opacity"},
            {L"p1.enter", L"animation.effect"},   {L"p1.enter-delay", L"animation.delay"},
            {L"p1.enter-duration", L"animation.duration"},
        };
        // What a setting stood for, which an adjustment of the spectrum could also set.
        for (const wchar_t *a : {L"mode", L"direction", L"bands", L"colors", L"gradient", L"flow", L"sensitivity", L"smoothing"})
            out.emplace_back(std::wstring(L"p1.l1.a1.") + a, a);
        for (const wchar_t *a : {L"show", L"bass", L"height", L"gap", L"radius", L"stroke", L"floor", L"opacity", L"peak", L"low", L"high"})
            out.emplace_back(std::wstring(L"p1.l1.a1.") + a, std::wstring(L"spectrum.") + a);
        for (const wchar_t *a : {L"opacity", L"blur", L"x", L"y", L"color"})
            out.emplace_back(std::wstring(L"p1.s1.") + a, std::wstring(L"shadow.") + a);
        return out;
    }();
    return id == L"spectrum" ? spectrum : id == L"countdown" ? countdown : none;
}

skin::Values Migrated(const std::wstring &id, const skin::Values &values) {
    const auto &moves = BuiltInMigration(id);
    if (moves.empty()) return values;
    skin::Values out = values;
    for (const auto &[from, to] : moves)
        if (const auto it = values.find(from); it != values.end()) {
            out[to] = it->second;
            if (from != to) out.erase(from);
        }
    return out;
}

std::vector<std::wstring> OldKeys(const std::wstring &id, const std::wstring &key) {
    std::vector<std::wstring> out;
    for (const auto &[from, to] : BuiltInMigration(id))
        if (to == key && from != key) out.push_back(from);
    return out;
}

bool IsComponentId(const std::wstring &id) { return IsBuiltInComponent(id) || IsHexId(id); }

std::wstring NewComponentId() { return RandomHex(8); }

std::wstring ComponentsDir() { return library::Dir() + L"\\components"; }
std::wstring ComponentDir(const std::wstring &id) { return ComponentsDir() + L"\\" + id; }
std::wstring ComponentFilePath(const std::wstring &id) { return ComponentDir(id) + L"\\component.xml"; }
std::wstring ComponentAlcPath(const std::wstring &id) { return ComponentDir(id) + L"\\component.alc"; }

bool LoadComponent(const std::wstring &id, skin::Skin *component, std::wstring *why) {
    if (BuiltInComponent(id, component)) return true;
    std::wstring reason;
    if (!IsHexId(id)) reason = L"not a component id";
    else if (!IsDirectory(ComponentDir(id))) reason = L"no such component";
    else if (LoadStored(id, component, &reason)) return true;
    if (why) *why = reason;
    return false;
}

bool IsComponentCategory(const std::wstring &word) {
    for (const wchar_t *c : kComponentCategories)
        if (word == c) return true;
    return false;
}

std::vector<ComponentEntry> ListComponents() {
    std::vector<ComponentEntry> out;
    // The kinds of the built-in ones written in format 1, which their files cannot say; a format 2
    // one says it in its <meta category>.
    auto kindOf = [](const std::wstring &id) -> std::wstring {
        if (id == kClockComponent || id == L"countdown") return L"time";
        if (id == L"media") return L"media";
        if (id == L"battery") return L"system";
        return L"";
    };
    for (const std::wstring &id : BuiltInComponents()) {
        skin::Skin s;
        if (BuiltInComponent(id, &s)) out.push_back({id, s.name, s.author, true, s.format2 ? s.format2->category : kindOf(id)});
    }
    WIN32_FIND_DATAW fd;
    HANDLE find = FindFirstFileW((ComponentsDir() + L"\\*").c_str(), &fd);
    if (find == INVALID_HANDLE_VALUE) return out;
    do {
        const std::wstring id = fd.cFileName;
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
            !IsHexId(id))
            continue;
        skin::Skin s;
        std::wstring why;
        if (!LoadStored(id, &s, &why)) continue;
        ComponentEntry e{id, s.name, s.author, false};
        if (s.format2) {
            if (IsComponentCategory(s.format2->category)) e.category = s.format2->category;
            e.preview = s.format2->preview;
        }
        e.installed = (uint64_t)fd.ftCreationTime.dwHighDateTime << 32 | fd.ftCreationTime.dwLowDateTime;
        out.push_back(std::move(e));
    } while (FindNextFileW(find, &fd));
    FindClose(find);
    return out;
}

bool Format2Files(const std::wstring &dir, std::vector<std::wstring> *names, size_t maxFiles) {
    names->clear();
    {
        WIN32_FIND_DATAW fd;
        HANDLE find = FindFirstFileExW((dir + L"\\*.alc").c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, 0);
        if (find != INVALID_HANDLE_VALUE) {
            do {
                const std::wstring name = fd.cFileName;
                if ((fd.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) || !alc::IsImportName(name)) continue;
                if (names->size() >= maxFiles) {
                    FindClose(find);
                    return false;
                }
                names->push_back(name);
            } while (FindNextFileW(find, &fd));
            FindClose(find);
        }
    }
    std::vector<std::wstring> pending{L"assets", L"lib"};
    while (!pending.empty()) {
        const std::wstring rel = pending.back();
        pending.pop_back();
        std::wstring native = rel;
        std::replace(native.begin(), native.end(), L'/', L'\\');
        WIN32_FIND_DATAW fd;
        HANDLE find = FindFirstFileExW((dir + L"\\" + native + L"\\*").c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch,
                                       nullptr, 0);
        if (find == INVALID_HANDLE_VALUE) continue;
        do {
            const std::wstring name = fd.cFileName;
            if (name == L"." || name == L".." || (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) continue;
            const std::wstring child = rel + L"/" + name;
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                if (child.size() < 200 && rel.compare(0, 6, L"assets") == 0) pending.push_back(child);
                continue;
            }
            bool fits = alc::IsAssetPath(child);
            if (!fits && rel == L"lib") {
                std::string narrow;
                for (wchar_t c : child) narrow.push_back(c >= 0x20 && c <= 0x7E ? (char)c : '?');
                package::Kind kind;
                fits = package::Classify(narrow, &kind) && kind == package::Kind::Part;
            }
            if (!fits) continue;
            if (names->size() >= maxFiles) {
                FindClose(find);
                return false;
            }
            names->push_back(child);
        } while (FindNextFileW(find, &fd));
        FindClose(find);
    }
    std::sort(names->begin(), names->end());
    return true;
}

std::string Format2Key(const std::vector<uint8_t> &source, std::vector<std::pair<std::wstring, std::vector<uint8_t>>> files) {
    std::sort(files.begin(), files.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
    Sha256 hash;
    // Each part with its length first, so no two different sets of files run together the same.
    auto part = [&hash](const void *bytes, size_t size) {
        const uint64_t n = size;
        hash.Update(&n, sizeof n);
        hash.Update(bytes, size);
    };
    part(source.data(), source.size());
    for (const auto &[name, bytes] : files) {
        const std::string utf8 = ToUtf8(name);
        part(utf8.data(), utf8.size());
        part(bytes.data(), bytes.size());
    }
    const std::wstring hex = hash.Finish();
    return hex.empty() ? std::string() : "format 2 " + ToUtf8(hex);
}

std::string Format2KeyOf(const std::wstring &dir) {
    std::vector<uint8_t> source;
    std::vector<std::wstring> names;
    if (!secure::ReadFileBytes(dir + L"\\component.alc", &source, alc::kMaxBytes) || !Format2Files(dir, &names)) return "";
    std::vector<std::pair<std::wstring, std::vector<uint8_t>>> files;
    for (const std::wstring &name : names) {
        std::wstring native = name;
        std::replace(native.begin(), native.end(), L'/', L'\\');
        std::vector<uint8_t> bytes;
        if (!secure::ReadFileBytes(dir + L"\\" + native, &bytes, package::kMaxPartBytes)) return "";
        files.emplace_back(name, std::move(bytes));
    }
    return Format2Key(source, std::move(files));
}

}  // namespace animelogon
