#include "animelogon/components.h"

#include <windows.h>

#include <cwchar>
#include <list>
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

// The built-in components: common/components/<id>.alc, built in by common/CMakeLists.txt as the
// files' bytes, and read and drawn as any imported component.alc is. They are templates for
// components of one's own: their sources may also be used under the MIT License, as in
// skills/animelogon-components/LICENSE, so what is made from them need not use AnimeLogon's.
struct BuiltInFile {
    const wchar_t *id;
    const unsigned char *bytes;
    size_t size;
};
#include "animelogon/builtin_components.inc"

// The order the component library lists the built-in ones in: by category (time, weather, media,
// tasks, system, text, picture, control), each category's best known first.
const wchar_t *const kBuiltInOrder[] = {kClockComponent,
                                        L"clock_compact", L"clock_analog", L"clock_flip", L"clock_stacked", L"clock_words",
                                        L"date_card", L"calendar", L"countdown", L"anniversary", L"progress", L"lunar", L"world_clock",
                                        L"moon", L"sun",
                                        L"media", L"media_card", L"media_controls", L"vinyl", L"spectrum", L"spectrum_ring",
                                        L"next_event", L"notifications", L"todo", L"note",
                                        L"battery", L"battery_ring", L"system_monitor", L"performance",
                                        L"network", L"status_bar", L"keyboard", L"user",
                                        L"greeting", L"text", L"contact", L"quote",
                                        L"photo", L"hud", L"gradient",
                                        L"volume", L"brightness"};

// The built-in components the tests add (AddBuiltInForTests): their ids and sources, and the files made
// of them, at addresses that do not move while they are there.
std::list<std::pair<std::wstring, std::string>> &TestSources() {
    static std::list<std::pair<std::wstring, std::string>> sources;
    return sources;
}
std::list<BuiltInFile> &TestFiles() {
    static std::list<BuiltInFile> files;
    return files;
}

// The built-in components as read, by id: each is read once.
std::mutex g_parsedLock;
std::map<std::wstring, std::shared_ptr<const alc::Component>> g_parsed;

const BuiltInFile *BuiltInAlc(const std::wstring &id) {
    for (const BuiltInFile &f : kBuiltInFiles)
        if (id == f.id) return &f;
    for (const BuiltInFile &f : TestFiles())
        if (id == f.id) return &f;
    return nullptr;
}

// The built-in components' ids, in the library's order, then those the tests add.
std::vector<std::wstring> &BuiltInIds() {
    static std::vector<std::wstring> ids = [] {
        std::vector<std::wstring> out;
        for (const wchar_t *id : kBuiltInOrder)
            if (BuiltInAlc(id)) out.push_back(id);
        return out;
    }();
    return ids;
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

const std::vector<std::wstring> &BuiltInComponents() { return BuiltInIds(); }

int DefaultLibraryRank(const std::wstring &id) {
    const std::vector<std::wstring> &ids = BuiltInIds();
    for (size_t i = 0; i < ids.size(); ++i)
        if (ids[i] == id) return (int)i;
    return -1;
}

bool BuiltInSource(const std::wstring &id, std::string *utf8) {
    const BuiltInFile *f = BuiltInAlc(id);
    if (!f) return false;
    utf8->assign((const char *)f->bytes, f->size);
    return true;
}

bool AddBuiltInForTests(const std::wstring &id, std::string source) {
    if (id.empty() || IsComponentId(id)) return false;
    TestSources().emplace_back(id, std::move(source));
    const auto &[name, text] = TestSources().back();
    TestFiles().push_back({name.c_str(), (const unsigned char *)text.data(), text.size()});
    BuiltInIds().push_back(id);
    return true;
}

void RemoveBuiltInForTests(const std::wstring &id) {
    auto &sources = TestSources();
    if (std::none_of(sources.begin(), sources.end(), [&](const auto &s) { return s.first == id; })) return;
    auto &ids = BuiltInIds();
    ids.erase(std::remove(ids.begin(), ids.end(), id), ids.end());
    TestFiles().remove_if([&](const BuiltInFile &f) { return id == f.id; });
    TestSources().remove_if([&](const auto &s) { return s.first == id; });
    std::lock_guard<std::mutex> hold(g_parsedLock);
    g_parsed.erase(id);
}

bool BuiltInComponent(const std::wstring &id, skin::Skin *component) {
    const BuiltInFile *alc = BuiltInAlc(id);
    if (!alc) return false;
    std::shared_ptr<const alc::Component> c;
    {
        std::lock_guard<std::mutex> hold(g_parsedLock);
        auto it = g_parsed.find(id);
        if (it == g_parsed.end()) {
            // It imports nothing.
            auto read = std::make_shared<alc::Component>();
            if (!alc::Parse(std::string_view((const char *)alc->bytes, alc->size), read.get(), nullptr)) return false;
            it = g_parsed.emplace(id, std::move(read)).first;
        }
        c = it->second;
    }
    // Its folder is its data folder in the library, which holds no assets: where the settings app's
    // previews find its store (skin::UsePreviewStores), as they find an imported component's.
    *component = skin::FromFormat2(std::move(c), ComponentDir(id));
    component->builtIn = true;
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
// its space before it, whether it hangs and its line's gap (pN.lN.gap), only where the group has them.
void TextMoves(Moves *out, const std::wstring &text, const std::wstring &group, bool show, bool space, bool hang = false,
               bool gap = false) {
    for (const wchar_t *a : {L"font", L"weight", L"size", L"color", L"opacity", L"tracking", L"rise", L"max", L"figures", L"style", L"case"})
        out->emplace_back(text + L"." + a, group + L"." + a);
    if (show) out->emplace_back(text + L".show", group + L".show");
    if (space) out->emplace_back(text + L".space", group + L".space");
    if (hang) out->emplace_back(text + L".hang", group + L".hang");
    if (gap) out->emplace_back(text.substr(0, text.rfind(L'.')) + L".gap", group + L".gap");
}

// What a built-in component that had the look of the three beside the clock kept: its plate's switch
// and strength, the plate's look, its two shadows, how its lines align.
void FinishMoves(Moves *out) {
    out->insert(out->end(), {{L"p1.align", L"layout.align"}, {L"p1.b.opacity", L"plate_strength"}, {L"p1.b.shape", L"backdrop.shape"},
                             {L"p1.b.color", L"backdrop.color"}, {L"p1.b.radius", L"backdrop.radius"},
                             {L"p1.b.padding-x", L"backdrop.padding_x"}, {L"p1.b.padding-y", L"backdrop.padding_y"}});
}

// A format 1 shadow's adjustments (pN.sM.*), as a ready-made shadow's settings.
void ShadowMoves(Moves *out, const std::wstring &shadow, const std::wstring &group) {
    for (const wchar_t *a : {L"opacity", L"blur", L"x", L"y", L"color"}) out->emplace_back(shadow + L"." + a, group + L"." + a);
}

}  // namespace

const std::vector<std::pair<std::wstring, std::wstring>> &BuiltInMigration(const std::wstring &id) {
    static const std::vector<std::pair<std::wstring, std::wstring>> none;
    // The clock: its shade's strength the setting under the switch, the shade's look a group, its
    // three texts groups of the Properties card, the AM/PM marker's hang and the date line's gap on
    // their texts' pages, its shadow a ready-made one.
    static const Moves clock = [] {
        Moves out;
        PanelMoves(&out);
        out.insert(out.end(), {{L"p1.align", L"layout.align"}, {L"p1.b.opacity", L"shade_strength"}, {L"p1.b.shape", L"backdrop.shape"},
                               {L"p1.b.color", L"backdrop.color"}, {L"p1.b.radius", L"backdrop.radius"},
                               {L"p1.b.padding-x", L"backdrop.padding_x"}, {L"p1.b.padding-y", L"backdrop.padding_y"}});
        TextMoves(&out, L"p1.l1.t1", L"time", true, false);
        TextMoves(&out, L"p1.l1.t2", L"ampm", true, true, true);
        TextMoves(&out, L"p1.l2.t1", L"date", true, false, false, true);
        ShadowMoves(&out, L"p1.s1", L"shadow");
        return out;
    }();
    // The countdown: its texts are groups of the Properties card, its plate's switch a setting with
    // its strength under it, the look of the plate a group, its two shadows ready-made ones.
    static const Moves countdown = [] {
        Moves out;
        PanelMoves(&out);
        FinishMoves(&out);
        out.insert(out.end(), {{L"words", L"content.words"}, {L"p1.l2.gap", L"layout.gap"}});
        TextMoves(&out, L"p1.l1.t1", L"prefix", false, false);
        TextMoves(&out, L"p1.l1.t2", L"days", true, true);
        TextMoves(&out, L"p1.l1.t3", L"unit", false, true);
        TextMoves(&out, L"p1.l2.t1", L"today", true, false);
        ShadowMoves(&out, L"p1.s1", L"shadow");
        ShadowMoves(&out, L"p1.s2", L"halo");
        return out;
    }();
    // The battery: the switches of what it shows are the Content card's, its texts groups.
    static const Moves battery = [] {
        Moves out;
        PanelMoves(&out);
        FinishMoves(&out);
        for (const wchar_t *c : {L"icon", L"remaining", L"status", L"mains"}) out.emplace_back(c, std::wstring(L"content.") + c);
        TextMoves(&out, L"p1.l1.t1", L"glyph", false, false);
        TextMoves(&out, L"p1.l1.t2", L"percent", true, true);
        TextMoves(&out, L"p1.l1.t3", L"remaining", false, true);
        TextMoves(&out, L"p1.l1.t4", L"plug", false, true);
        TextMoves(&out, L"p1.l1.t5", L"power", false, true);
        TextMoves(&out, L"p1.l1.t6", L"charging", false, true);
        ShadowMoves(&out, L"p1.s1", L"shadow");
        ShadowMoves(&out, L"p1.s2", L"halo");
        return out;
    }();
    // What is playing: likewise, and its progress bar a group of its own.
    static const Moves media = [] {
        Moves out;
        PanelMoves(&out);
        FinishMoves(&out);
        for (const wchar_t *c : {L"icon", L"artist", L"album", L"progress", L"time", L"idle"}) out.emplace_back(c, std::wstring(L"content.") + c);
        TextMoves(&out, L"p1.l1.t1", L"title_icon", true, false, true);
        TextMoves(&out, L"p1.l1.t2", L"title", true, true);
        TextMoves(&out, L"p1.l1.t3", L"idle_icon", false, true);
        TextMoves(&out, L"p1.l1.t4", L"idle_status", false, true);
        TextMoves(&out, L"p1.l2.t1", L"artist", false, false, false, true);
        TextMoves(&out, L"p1.l2.t2", L"album", false, true);
        TextMoves(&out, L"p1.l3.t1", L"state_icon", false, false, false, true);
        for (const wchar_t *a : {L"length", L"thickness", L"radius", L"space", L"color", L"opacity", L"track"})
            out.emplace_back(std::wstring(L"p1.l3.r1.") + a, std::wstring(L"bar.") + a);
        out.emplace_back(L"p1.l3.r1.track-opacity", L"bar.track_opacity");
        TextMoves(&out, L"p1.l3.t2", L"position", false, true);
        TextMoves(&out, L"p1.l3.t3", L"duration", false, true);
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
    // The ring spectrum: what is in its middle, and the switch that turns it off, were the Content
    // card's; they open from the Center row of its Properties now.
    static const Moves ring = {
        {L"content.middle", L"center.middle"}, {L"content.center", L"center.content"}, {L"content.picture", L"center.picture"},
        {L"center.color", L"circle.color"},    {L"center.opacity", L"circle.tint"},    {L"center.blur", L"circle.blur"}};
    // Cards whose glass was the component's own before it was a material, as a backdrop's plate is.
    static const Moves card = {{L"card.opacity", L"card.tint"}};
    static const Moves dial = {{L"dial.face", L"face.fill"}, {L"dial.face_color", L"face.color"}, {L"dial.blur", L"face.blur"}};
    static const Moves note = {{L"tint", L"glass.color"}, {L"tint_opacity", L"glass.tint"}, {L"frost", L"glass.blur"}};
    return id == kClockComponent ? clock
           : id == L"spectrum"   ? spectrum
           : id == L"spectrum_ring" ? ring
           : id == L"countdown"  ? countdown
           : id == L"battery"    ? battery
           : id == L"media"      ? media
           : id == L"clock_flip" || id == L"date_card" ? card
           : id == L"clock_analog" ? dial
           : id == L"note"       ? note
                                 : none;
}

namespace {

// A panel's place and size were its settings `position` and `size` in format 1, and its adjustments
// p1.anchor and p1.size could be set over them, as they are kept now. Where both were kept, the
// adjustment is what 1.0 showed, and it stays.
bool YieldsTo(const std::wstring &from, const std::wstring &to) {
    return (from == L"position" && to == L"p1.anchor") || (from == L"size" && to == L"p1.size");
}

// What `value`, kept under `from` by the component `id`, is under its key now.
std::wstring Said(const std::wstring &id, const std::wstring &from, const std::wstring &value) {
    // Glass that blurred nothing still made what is under it more vivid, which a material does only with a blur: the
    // least there is, too little to be seen.
    const auto blur = [&](double times) {
        wchar_t *end = nullptr;
        const double n = std::wcstod(value.c_str(), &end);
        if (end == value.c_str() || *end) return value;
        wchar_t now[48];
        swprintf_s(now, L"%.6g", n > 0 ? n * times : 0.01);
        return std::wstring(now);
    };
    if (id == L"note" && from == L"frost") return blur(1);
    if (id != L"clock_analog") return value;
    if (from == L"dial.face") return value == L"solid" ? L"color" : value == L"glass" ? L"acrylic" : value;
    // It was the blur's radius; a material's is twice that.
    return from == L"dial.blur" ? blur(2) : value;
}

// What a component showed with `kept`, its values before they were moved, that its settings now would not
// show by themselves: what they say instead, where `out` says nothing of it.
void Keep(const std::wstring &id, const skin::Values &kept, skin::Values *out) {
    const auto is = [&](const wchar_t *key, auto &&holds) {
        const auto it = kept.find(key);
        return it != kept.end() && holds(it->second);
    };
    // A solid dial plate had neither an edge nor a shadow, and no blur whatever was kept for the glass one.
    if (id == L"clock_analog" && is(L"dial.face", [](const std::wstring &v) { return v == L"solid"; })) {
        if (!kept.count(L"face.blur")) (*out)[L"face.blur"] = L"0";
        out->emplace(L"face.outline", L"0"), out->emplace(L"face.drop", L"0");
    }
    // A card that blurs nothing has no edge, until its material or its edge is set.
    if (id == L"clock_flip" && !out->count(L"card.fill") && is(L"card.blur", [](const std::wstring &v) { return std::wcstod(v.c_str(), nullptr) <= 0; }))
        out->emplace(L"card.outline", L"0");
}

}  // namespace

skin::Values Migrated(const std::wstring &id, const skin::Values &values) {
    const auto &moves = BuiltInMigration(id);
    if (moves.empty()) return values;
    skin::Values out = values;
    for (const auto &[from, to] : moves)
        if (const auto it = values.find(from); it != values.end()) {
            if (!YieldsTo(from, to) || !values.count(to)) out[to] = Said(id, from, it->second);
            if (from != to) out.erase(from);
        }
    Keep(id, values, &out);
    return out;
}

std::vector<std::wstring> OldKeys(const std::wstring &id, const std::wstring &key) {
    std::vector<std::wstring> out;
    for (const auto &[from, to] : BuiltInMigration(id))
        if (to == key && from != key) out.push_back(from);
    return out;
}

skin::Values StartingValues(const std::wstring &id, const SYSTEMTIME &today) {
    // 1 January of the year after today's is the first 1 January after it: today's own has been.
    if (id == L"countdown" && today.wYear >= 1 && today.wYear < 9999) {
        wchar_t date[16];
        swprintf_s(date, L"%04u-01-01", (unsigned)today.wYear + 1);
        return {{L"target", date}};
    }
    return {};
}

bool IsComponentId(const std::wstring &id) { return IsBuiltInComponent(id) || IsHexId(id); }

std::wstring NewComponentId() { return RandomHex(8); }

std::wstring PluginComponentId(const std::wstring &plugin, const std::wstring &name) {
    const std::string key = "plugin component\n" + ToUtf8(plugin) + "\n" + ToUtf8(name);
    return Sha256Of(key.data(), key.size()).substr(0, 16);
}

std::wstring ComponentsDir() { return library::Dir() + L"\\components"; }
std::wstring ComponentDir(const std::wstring &id) { return ComponentsDir() + L"\\" + id; }
std::wstring ComponentFilePath(const std::wstring &id) { return ComponentDir(id) + L"\\component.xml"; }
std::wstring ComponentAlcPath(const std::wstring &id) { return ComponentDir(id) + L"\\component.alc"; }

bool ComponentSource(const std::wstring &id, bool trusted, std::string *expanded, alc::Component *parsed, std::wstring *why) {
    alc::Component c;
    std::wstring reason;
    std::string builtIn;
    if (BuiltInSource(id, &builtIn)) {
        if (!alc::Parse(builtIn, &c, &reason, {}, expanded)) {
            if (why) *why = L"component.alc " + reason;
            return false;
        }
    } else {
        if (!IsHexId(id)) {
            if (why) *why = L"not a component id";
            return false;
        }
        const std::wstring path = ComponentAlcPath(id);
        std::vector<uint8_t> bytes;
        if (trusted && !secure::IsTrusted(path, &reason)) {
            if (why) *why = L"component.alc " + reason;
            return false;
        }
        if (!secure::ReadFileBytes(path, &bytes, alc::kMaxBytes)) {
            if (why) *why = L"component.alc could not be read";
            return false;
        }
        if (!alc::Parse(std::string_view((const char *)bytes.data(), bytes.size()), &c, &reason, alc::ImportsFrom(ComponentDir(id), trusted),
                        expanded)) {
            if (why) *why = L"component.alc " + reason;
            return false;
        }
    }
    if (parsed) *parsed = std::move(c);
    return true;
}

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
    for (const std::wstring &id : BuiltInComponents()) {
        skin::Skin s;
        if (BuiltInComponent(id, &s)) {
            ComponentEntry e{id, s.name, s.author, true, s.format2->category};
            e.format2 = s.format2;
            out.push_back(std::move(e));
        }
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
            e.format2 = s.format2;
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
