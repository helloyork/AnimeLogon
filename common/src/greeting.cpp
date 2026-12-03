#include "animelogon/greeting.h"

#include <windows.h>

#include <algorithm>

#include "animelogon/secure.h"
#include "animelogon/wallpaper.h"

namespace animelogon::greeting {

// 48 kHz, 4 bytes a frame, after the header.
double SecondsOf(const std::wstring &wav) {
    WIN32_FILE_ATTRIBUTE_DATA a{};
    if (!GetFileAttributesExW(wav.c_str(), GetFileExInfoStandard, &a)) return 0;
    const uint64_t size = ((uint64_t)a.nFileSizeHigh << 32) | a.nFileSizeLow;
    return size > kWavHeaderBytes ? (double)(size - kWavHeaderBytes) / (48000.0 * 4) : 0;
}

Greeting Resolve(const scenegraph::Document *scene, const std::wstring &sceneDir, const ThemeOverrides *o,
                 const std::function<bool(const std::wstring &, files::File *)> &file, const theme::Greeting *own) {
    Greeting g;
    // The scene's sounds, offered whether or not its greeting plays them.
    if (scene) {
        for (const scenegraph::Asset &a : scene->assets) {
            if (a.kind != scenegraph::AssetKind::Sound) continue;
            Sound s;
            s.ref = a.id;
            s.label = a.label.empty() ? a.id : a.label;
            s.path = sceneDir + L"\\" + scenegraph::SoundName(a);
            std::replace(s.path.begin(), s.path.end(), L'/', L'\\');
            s.scene = true;
            g.offered.push_back(std::move(s));
        }
        if (scene->greeting.declared) {
            g.ownOn = true;
            g.ownVolume = (float)scene->greeting.volume;
            g.ownSounds = scene->greeting.sounds;
        }
    }
    // The theme's own greeting, as its theme.xml gives it, over what its scene suggests.
    if (own && own->declared) {
        g.ownOn = own->on;
        g.ownVolume = own->volume;
        g.ownSounds.clear();
        for (const theme::GreetingSound &s : own->sounds) g.ownSounds.push_back(s.ref);
    }
    g.on = o && o->greeting ? *o->greeting : g.ownOn;
    g.volume = o && o->greetingVolume ? *o->greetingVolume : g.ownVolume;
    const std::vector<std::wstring> &refs = o && o->greetingSounds ? *o->greetingSounds : g.ownSounds;
    for (const std::wstring &ref : refs) {
        const auto offered = std::find_if(g.offered.begin(), g.offered.end(), [&](const Sound &s) { return s.ref == ref; });
        if (offered != g.offered.end()) {
            g.sounds.push_back(*offered);
            continue;
        }
        files::File f;
        if (files::IsFileId(ref) && file && file(ref, &f)) {
            Sound s;
            s.ref = ref;
            s.label = f.name;
            s.seconds = f.seconds;
            s.path = f.path;
            g.sounds.push_back(std::move(s));
        }
        // Anything else -- a sound of a scene the theme no longer shows, a file that is gone -- is left out.
    }
    return g;
}

Greeting ForTheme(const Settings &loaded, const std::wstring &themeId, const ThemeStore &store) {
    Settings settings = loaded;
    settings.theme = themeId;
    settings.monitorMode = MonitorMode::Duplicate;
    const ResolvedTheme r = ResolveTheme(settings, L"", store);
    scenegraph::Document scene;
    bool hasScene = false;
    std::wstring dir;
    if (r.themeId == themeId && r.wallpaper && r.wallpaper->kind == WallpaperKind::Scene && !r.wallpaper->sceneLegacy) {
        std::vector<uint8_t> xml;
        std::wstring why;
        hasScene = secure::IsTrusted(r.wallpaper->scenePath, &why) &&
                   secure::ReadFileBytes(r.wallpaper->scenePath, &xml, scenegraph::kMaxTextBytes) &&
                   scenegraph::Parse(std::string_view((const char *)xml.data(), xml.size()), scenegraph::Mode::Stored, &scene, &why);
        dir = r.wallpaper->scenePath.substr(0, r.wallpaper->scenePath.find_last_of(L'\\'));
    }
    theme::Theme own;
    const bool hasTheme = r.themeId == themeId && store.LoadTheme(themeId, &own, nullptr);
    const auto it = loaded.themeOverrides.find(themeId);
    Greeting g = Resolve(hasScene ? &scene : nullptr, dir, it == loaded.themeOverrides.end() ? nullptr : &it->second,
                         [&store](const std::wstring &id, files::File *f) { return store.LoadSound(id, f, nullptr); },
                         hasTheme ? &own.greeting : nullptr);
    for (Sound &s : g.offered) s.seconds = SecondsOf(s.path);
    for (Sound &s : g.sounds)
        if (s.scene) s.seconds = SecondsOf(s.path);
    return g;
}

}  // namespace animelogon::greeting
