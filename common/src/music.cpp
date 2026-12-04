#include "animelogon/music.h"

namespace animelogon::music {

std::wstring SoundTrackOf(const WallpaperInfo &w) {
    if (w.kind == WallpaperKind::Web) return w.webPakPath;
    const bool video = w.kind == WallpaperKind::Video || (w.kind == WallpaperKind::Scene && w.sceneVideo);
    return video && w.hasAudio ? w.audioPath : std::wstring();
}

Music Resolve(const theme::Theme &theme, const ThemeOverrides *o, const WallpaperInfo *wallpaper,
              const std::function<bool(const std::wstring &, files::File *)> &file, std::vector<std::wstring> *problems) {
    Music m;
    if (wallpaper) m.videoPath = SoundTrackOf(*wallpaper);
    m.videoHasSound = !m.videoPath.empty();
    m.own = theme.music;
    m.ownVolume = theme.musicVolume;
    m.chosen = o && o->music ? *o->music : m.own;
    m.volume = o && o->musicVolume ? *o->musicVolume : m.ownVolume;
    m.ownCrossfade = theme.musicCrossfade;
    m.crossfade = o && o->musicCrossfade ? *o->musicCrossfade : m.ownCrossfade;

    auto lookUp = [&](const std::wstring &ref, files::File *f) {
        return files::IsFileId(ref) && file && file(ref, f);
    };
    files::File own;
    if (lookUp(m.own, &own)) {
        m.ownLabel = own.name;
        m.ownSeconds = own.seconds;
    }
    // The user's choice, then the theme's, then the sound track: a file that is not there passes on.
    const std::wstring order[] = {m.chosen, m.own, kMusicVideo};
    for (const std::wstring &ref : order) {
        if (ref == kMusicNone) return m;
        if (ref == kMusicVideo) {
            if (m.videoHasSound) {
                m.source = Source::Video;
                m.path = m.videoPath;
            }
            return m;
        }
        files::File f;
        if (lookUp(ref, &f)) {
            m.source = Source::File;
            m.file = ref;
            m.path = f.path;
            m.label = f.name;
            m.seconds = f.seconds;
            return m;
        }
        if (problems) problems->push_back(L"music " + ref + L" is not in the library -- left out");
    }
    return m;
}

}  // namespace animelogon::music
