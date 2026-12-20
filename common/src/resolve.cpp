#include "animelogon/resolve.h"

#include <algorithm>
#include <map>

#include "animelogon/bitmap.h"
#include "animelogon/components.h"
#include "animelogon/layers.h"
#include "animelogon/plugin.h"
#include "animelogon/scenegraph.h"
#include "animelogon/websettings.h"
#include "animelogon/secure.h"

namespace animelogon {
namespace {

class Disk : public ThemeStore {
public:
    bool LoadTheme(const std::wstring &id, theme::Theme *theme, std::wstring *why) const override {
        return ::animelogon::LoadTheme(id, theme, why);
    }
    bool LoadWallpaper(const std::wstring &id, WallpaperInfo *info, std::wstring *why) const override {
        return ::animelogon::LoadWallpaper(id, info, why);
    }
    bool LoadComponent(const std::wstring &id, skin::Skin *component, std::wstring *why) const override {
        return ::animelogon::LoadComponent(id, component, why);
    }
    bool HasPicture(const std::wstring &path) const override {
        std::wstring why;
        return secure::IsTrusted(path, &why);
    }
    bool LoadSound(const std::wstring &id, files::File *file, std::wstring *why) const override {
        return files::LoadSound(id, file, why);
    }
    bool LoadFont(const std::wstring &id, files::File *file, std::wstring *why) const override {
        return files::LoadFont(id, file, why);
    }
    bool LoadPicture(const std::wstring &id, data::Picture *picture, std::wstring *why) const override {
        return files::LoadPicture(id, picture, why);
    }
    bool LoadShape(const std::wstring &id, files::File *file, std::wstring *why) const override {
        return files::LoadShapeInfo(id, file, why);
    }
    bool LoadStill(const std::wstring &id, std::wstring *path) const override {
        files::File f;
        std::wstring why;
        if (!files::LoadMedia(id, &f, &why) || f.kind != files::Kind::Image || f.format != L"bmp") return false;
        // Only its header is read: whether it is laid out as every still is.
        const HANDLE h = secure::OpenPlainFile(f.path, &why);
        if (!h || h == INVALID_HANDLE_VALUE) return false;
        uint8_t head[bitmap::kHeaderBytes]{};
        DWORD read = 0;
        LARGE_INTEGER size{};
        int width = 0, height = 0;
        const bool ok = ReadFile(h, head, sizeof(head), &read, nullptr) && read == sizeof(head) && GetFileSizeEx(h, &size) &&
                        bitmap::ReadSize(head, sizeof(head), (uint64_t)size.QuadPart, &width, &height);
        CloseHandle(h);
        if (ok) *path = f.path;
        return ok;
    }
    bool PluginRoom(const std::wstring &pluginId, const std::wstring &themeId, long *revision) const override {
        plugin::Room room;
        if (!plugin::ReadRoom(pluginId, themeId, &room)) return false;
        *revision = room.revision;
        return true;
    }
};

void Report(std::vector<std::wstring> *problems, const std::wstring &what) {
    if (problems) problems->push_back(what);
}

// Adds the values the component takes; reports and drops the rest.
void Merge(const skin::Skin &component, const skin::Values &from, const std::wstring &where, skin::Values *into,
           std::vector<std::wstring> *problems) {
    for (const auto &[key, value] : from) {
        if (skin::Accepts(component, key, value)) (*into)[key] = value;
        else Report(problems, where + L"." + key + L" = " + value + L" does not suit the component -- dropped");
    }
}

ResolvedTheme Themed(const Settings &s, std::wstring id, const ThemeStore &store, std::vector<std::wstring> *problems) {
    ResolvedTheme r;
    theme::Theme own;
    std::wstring why;
    if (!store.LoadTheme(id, &own, &why)) {
        Report(problems, L"theme " + id + L": " + why + L" -- showing the default theme");
        id = kDefaultTheme;
        own = theme::Default();
    }
    r.themeId = id;
    const ThemeOverrides &overrides = s.OverridesFor(id);
    const std::wstring ref = overrides.wallpaper.value_or(own.wallpaper);
    WallpaperInfo wallpaper;
    std::wstring wallpaperWhy;
    bool loaded = ref != kNoWallpaper && store.LoadWallpaper(ref, &wallpaper, &wallpaperWhy);
    if (loaded && wallpaper.kind == WallpaperKind::Plugin && ref == own.wallpaper)
        theme::TakePluginLayers(&own, wallpaper.pluginLayers, wallpaper.pluginLayersBehind, wallpaper.pluginLayersReplace);
    std::vector<std::wstring> editProblems;
    const theme::Theme edited = theme::Edited(own, overrides, &editProblems);
    for (const std::wstring &p : editProblems) Report(problems, L"theme." + id + L": " + p);
    r.fit = edited.fit;
    r.focus = edited.focus;
    r.wake = edited.wake;
    r.wakeSeconds = edited.wakeSeconds;
    r.brightness = edited.brightness;
    r.blur = edited.blur;
    r.crossfade = edited.crossfade;
    r.wallpaperInteractive = overrides.wallpaperInteractive.value_or(false);
    r.componentDisplays = s.componentDisplays;

    bool takesLayers = false;
    std::vector<std::wstring> nodes;  // the scene's at its top level, from the bottom
    if (edited.wallpaper != kNoWallpaper) {
        if (!loaded) {
            Report(problems, L"theme " + id + L": wallpaper " + edited.wallpaper + L": " + wallpaperWhy +
                                 L" -- showing the default wallpaper");
            loaded = store.LoadWallpaper(kDefaultWallpaper, &wallpaper, &why);
        } else {
            // The default wallpaper in another's place is not what the theme's layers were cut out of.
            takesLayers = TakesLayers(wallpaper);
        }
        if (loaded) r.wallpaper = std::move(wallpaper);
    }
    std::vector<std::wstring> musicProblems;
    r.music = music::Resolve(own, &overrides, r.wallpaper ? &*r.wallpaper : nullptr,
                             [&](const std::wstring &file, files::File *f) { return store.LoadSound(file, f, nullptr); },
                             &musicProblems);
    for (const std::wstring &p : musicProblems) Report(problems, L"theme " + id + L": " + p);
    if (r.wallpaper && r.wallpaper->kind == WallpaperKind::Scene && !r.wallpaper->sceneLegacy) {
        std::vector<uint8_t> bytes; scenegraph::Document doc;
        if (secure::ReadFileBytes(r.wallpaper->scenePath,&bytes,scenegraph::kMaxTextBytes) &&
            scenegraph::Parse(std::string_view((const char *)bytes.data(),bytes.size()),scenegraph::Mode::Stored,&doc,&why)) {
            for (const scenegraph::Node &n : doc.nodes) nodes.push_back(n.id);
            r.wallpaperByScreen = scenegraph::PlacesByScreen(doc);
            r.wallpaperFollows = scenegraph::FollowsMoment(doc, [&](const std::wstring &file) {
                const std::wstring &scene = r.wallpaper->scenePath;
                std::wstring path = scene.substr(0, scene.find_last_of(L'\\') + 1) + file;
                std::replace(path.begin(), path.end(), L'/', L'\\');
                std::vector<uint8_t> source;
                return secure::ReadFileBytes(path, &source, scenegraph::kMaxShaderBytes) ? std::string(source.begin(), source.end()) : std::string();
            });
            // A value that is the scene's own default is left out: the scene is shown as it comes,
            // with its still.bmp, rather than drawn again for a still that repeats it.
            std::vector<std::wstring> rejected;
            r.wallpaperValues = scenegraph::Changed(doc,overrides.wallpaperValues,&rejected);
            for (const auto &key : rejected)
                Report(problems,L"theme."+id+L".wallpaper."+key+L": invalid scene value -- dropped");
        }
    }
    if (r.wallpaper && r.wallpaper->kind == WallpaperKind::Web) {
        if (overrides.still && !store.LoadStill(*overrides.still, &r.still))
            Report(problems, L"theme." + id + L".still: not a still the library keeps -- the page's own first frame instead");
        std::vector<uint8_t> bytes;
        websettings::Document doc;
        if (secure::ReadFileBytes(r.wallpaper->webSettingsPath, &bytes, websettings::kMaxBytes) &&
            websettings::Parse(std::string_view((const char *)bytes.data(), bytes.size()), &doc, &why)) {
            // As a scene's: what differs from the page's own defaults, which it is given anyway.
            std::vector<std::wstring> rejected;
            r.wallpaperValues = websettings::Changed(doc, overrides.wallpaperValues, &rejected);
            for (const auto &key : rejected)
                Report(problems, L"theme." + id + L".wallpaper." + key + L": invalid web wallpaper value -- dropped");
        }
    }
    // A plugin's values go as they are: whatever starts it checks them against its plugin.xml, which
    // it reads then anyway, and gives each setting the theme leaves out its default.
    if (r.wallpaper && r.wallpaper->kind == WallpaperKind::Plugin) {
        r.wallpaperValues = overrides.wallpaperValues;
        nodes = PluginNodes(*r.wallpaper);
    }

    if (!s.components) return r;
    // Each component is read and parsed once, however many instances place it: a theme can place
    // one component 64 times, and a large one takes a while to parse.
    struct Loaded {
        bool ok = false;
        skin::Skin skin;
        std::wstring why;
    };
    std::map<std::wstring, Loaded> skins;
    // Where the scene, or a plugin's picture, is divided for the components between its own layers, and likewise a
    // picture with layers by themselves: which of them cover what is the same whichever components are hidden.
    std::vector<bool> divided(edited.layers.size(), false);
    if (takesLayers) {
        std::vector<size_t> strange;
        for (const size_t l : DividedAt(edited, r.wallpaper->kind, nodes, &strange)) divided[l] = true;
        for (const size_t l : strange)
            Report(problems, L"theme " + id + L": layer " + edited.layers[l].id + L" is none of its wallpaper's in this place -- passed over");
        // All of a picture's layers, over another kind of wallpaper.
        if (!strange.empty() && edited.layers.front().own) takesLayers = false;
    }
    // The layers stand where they do among the components that are shown. One over none of those covers
    // nothing: its shape is not even looked for.
    size_t nextLayer = takesLayers ? 0 : edited.layers.size();
    auto layersUnder = [&](size_t components) {
        for (; nextLayer < edited.layers.size() && edited.layers[nextLayer].over <= components; ++nextLayer) {
            const theme::Layer &l = edited.layers[nextLayer];
            if (r.components.empty()) continue;
            if (l.OfScene()) {
                if (divided[nextLayer]) r.layers.push_back({l.id, L"", r.components.size(), {}});
                continue;
            }
            if (l.own && divided[nextLayer]) r.layers.push_back({l.id, L"", r.components.size(), {}});
            files::File shape;
            if (!store.LoadShape(l.shape, &shape, &why)) Report(problems, L"theme " + id + L": layer " + l.id + L": " + why + L" -- drawn without it");
            else if (shape.own != l.own) Report(problems, L"theme " + id + L": layer " + l.id + L" is of another kind than its file -- drawn without it");
            else if (!l.own) r.layers.push_back({l.id, shape.path, r.components.size(), {}});
            // One under the lowest that is kept stays in the wallpaper, which shows it.
            else if (!r.layers.empty()) r.layers.back().own.push_back(shape.path);
        }
    };
    for (size_t n = 0; n < edited.components.size(); ++n) {
        layersUnder(n);
        const theme::Instance &instance = edited.components[n];
        if (!instance.visible) continue;
        ResolvedComponent c;
        c.instance = instance.id;
        c.component = instance.ref;
        auto read = skins.find(instance.ref);
        if (read == skins.end()) {
            Loaded l;
            l.ok = store.LoadComponent(instance.ref, &l.skin, &l.why);
            read = skins.emplace(instance.ref, std::move(l)).first;
        }
        if (!read->second.ok) {
            Report(problems, L"theme " + id + L": " + instance.id + L": component " + instance.ref + L": " +
                                 read->second.why + L" -- left out");
            continue;
        }
        c.skin = read->second.skin;
        // The theme's own sets count only while the instance places the component they were
        // written for.
        const theme::Instance *declared = own.Find(instance.id);
        // A built-in component's values under the keys it had before format 2 are read under its
        // keys now (Migrated).
        if (declared && declared->ref == instance.ref)
            Merge(c.skin, Migrated(instance.ref, declared->sets), L"theme " + id + L": " + instance.id, &c.values, problems);
        const auto o = overrides.instances.find(instance.id);
        if (o != overrides.instances.end())
            Merge(c.skin, Migrated(instance.ref, o->second.values), L"theme." + id + L"." + instance.id, &c.values, problems);
        if (!edited.material.empty()) c.values[skin::kThemeMaterial] = edited.material;
        r.components.push_back(std::move(c));
    }
    layersUnder(edited.components.size());
    // A piece none of whose files is there is none.
    if (!edited.layers.empty() && edited.layers.front().own)
        r.layers.erase(std::remove_if(r.layers.begin(), r.layers.end(), [](const ResolvedLayer &l) { return l.own.empty(); }), r.layers.end());
    return r;
}

}  // namespace

bool TakesLayers(const WallpaperInfo &w) { return !w.builtIn && (w.kind != WallpaperKind::Plugin || !w.pluginLayers.empty()); }

std::vector<std::wstring> PluginNodes(const WallpaperInfo &w) {
    std::vector<std::wstring> nodes{L""};
    nodes.insert(nodes.end(), w.pluginLayers.begin(), w.pluginLayers.end());
    return nodes;
}

std::vector<size_t> DividedAt(const theme::Theme &theme, WallpaperKind kind, const std::vector<std::wstring> &nodes, std::vector<size_t> *strange) {
    std::vector<size_t> found, over;
    if (theme.layers.empty() || (!theme.layers.front().own && !theme.layers.front().OfScene())) return found;
    size_t node = 0;  // the one last found; the lowest covers nothing
    for (size_t l = 0; l < theme.layers.size(); ++l) {
        if (theme.layers[l].own) {
            if (kind != WallpaperKind::Image) {
                if (strange) strange->push_back(l);
                continue;
            }
        } else {
            const auto at = nodes.empty() ? nodes.end() : std::find(nodes.begin() + (ptrdiff_t)node + 1, nodes.end(), theme.layers[l].id);
            if (at == nodes.end()) {
                if (strange) strange->push_back(l);
                continue;
            }
            node = (size_t)(at - nodes.begin());
        }
        found.push_back(l);
        over.push_back(theme.layers[l].over);
    }
    std::vector<size_t> at;
    for (const size_t f : layers::Divided(over, kind == WallpaperKind::Plugin ? plugin::kMaxLayers : layers::kMaxDivisions)) at.push_back(found[f]);
    return at;
}

const ThemeStore &DiskStore() {
    static const Disk disk{};
    return disk;
}

ResolvedTheme ResolveTheme(const Settings &settings, const std::wstring &monitorKey,
                           std::vector<std::wstring> *problems) {
    return ResolveTheme(settings, monitorKey, DiskStore(), problems);
}

ResolvedTheme ResolveTheme(const Settings &s, const std::wstring &monitorKey, const ThemeStore &store,
                           std::vector<std::wstring> *problems) {
    if (s.monitorMode == MonitorMode::PerMonitor) {
        const auto it = s.screens.find(monitorKey);
        if (it != s.screens.end()) return Themed(s, it->second, store, problems);
    }
    return Themed(s, s.theme, store, problems);
}

}  // namespace animelogon
