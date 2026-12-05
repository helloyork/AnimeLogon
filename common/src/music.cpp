#include "animelogon/music.h"

#include "animelogon/paths.h"
#include "animelogon/secure.h"
#include "animelogon/text.h"

namespace animelogon::music {

namespace {

constexpr size_t kMaxDrawsBytes = 256 * 1024;

}  // namespace

std::wstring SoundTrackOf(const WallpaperInfo &w) {
    if (w.kind == WallpaperKind::Web) return w.webPakPath;
    const bool video = w.kind == WallpaperKind::Video || (w.kind == WallpaperKind::Scene && w.sceneVideo);
    return video && w.hasAudio ? w.audioPath : std::wstring();
}

const Track *Music::Find(const std::wstring &file) const {
    for (const Track &t : tracks)
        if (t.file == file) return &t;
    return nullptr;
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

    // The files of `ref` that are in the library, in its order; those that are not reported if asked.
    auto lookUp = [&](const std::wstring &ref, std::vector<std::wstring> *missing) {
        std::vector<Track> found;
        for (const std::wstring &id : MusicFiles(ref)) {
            files::File f;
            if (file && file(id, &f)) found.push_back({id, f.path, f.name, f.seconds});
            else if (missing) missing->push_back(L"music " + id + L" is not in the library -- left out");
        }
        return found;
    };
    m.ownTracks = lookUp(m.own, nullptr);
    // The user's choice, then the theme's, then the sound track: files none of which are there pass on.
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
        m.tracks = lookUp(ref, problems);
        if (!m.tracks.empty()) {
            m.source = Source::File;
            return m;
        }
    }
    return m;
}

std::wstring DrawsPath() { return paths::DataDir() + L"\\music.txt"; }

draw::Memory LoadDraws() {
    std::wstring why;
    std::vector<uint8_t> bytes;
    if (!secure::IsTrusted(DrawsPath(), &why) || !secure::ReadFileBytes(DrawsPath(), &bytes, kMaxDrawsBytes)) return {};
    return draw::Memory::Parse(FromUtf8(std::string_view((const char *)bytes.data(), bytes.size())));
}

void SaveDraws(const draw::Memory &memory) {
    const std::string text = ToUtf8(memory.Serialize());
    secure::WriteBytes(DrawsPath(), text.data(), text.size());
}

}  // namespace animelogon::music
