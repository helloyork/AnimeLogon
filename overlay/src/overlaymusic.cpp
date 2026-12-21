// The background music between appearances: which of a theme's music files plays next, and the music a
// wake left playing, tended from the parked wait until the desktop is reached.

#include "overlay.h"

#include <memory>
#include <string>
#include <vector>

#include "animelogon/log.h"

namespace overlay {

// How long the music a wake left playing takes to fade out once the desktop is reached.
constexpr float kDesktopFadeSeconds = 1.5f;

// What names each next file of a plan's music files as it is due (AudioSystem::PlayMusic): the one
// file, again and again; of several, the next drawn at random (draw.h), never the one just played,
// each drawn once a round. What is drawn is remembered by theme (music.h DrawsPath), so that the next
// lock goes on with the round and never starts with the file this one played last.
AudioSystem::NextFile DrawMusicFiles(const plan::Music &music) {
    if (music.tracks.size() == 1) return [path = music.tracks.front().path] { return path; };
    struct Draw {
        std::vector<plan::Music::File> tracks;
        std::wstring theme;
        animelogon::draw::Source source = animelogon::draw::Source::Fresh();
    };
    auto d = std::make_shared<Draw>();
    d->tracks = music.tracks;
    d->theme = music.themeId;
    return [d]() -> std::wstring {
        std::vector<std::wstring> ids;
        for (const plan::Music::File &f : d->tracks) ids.push_back(f.id);
        // Read afresh each time: a screen laid out again for another theme may have drawn meanwhile.
        animelogon::draw::Memory memory = animelogon::music::LoadDraws();
        const std::wstring drawn = memory.Next(d->theme, ids, d->source);
        animelogon::music::SaveDraws(memory);
        for (const plan::Music::File &f : d->tracks)
            if (f.id == drawn) {
                ALOG(L"audio: drew music file %s of %zu for theme %s", drawn.c_str(), ids.size(), d->theme.c_str());
                return f.path;
            }
        return std::wstring();
    };
}

// The music a wake left playing (g_music), from the parked wait: fed, paused while the panel is dark
// as on the logon screen itself, faded out once `over` (the desktop reached), and its output closed
// once it is silent.
void TendMusic(bool over) {
    if (!g_music.Sounding()) {
        if (g_music.ready() || g_musicToDesktop) {
            g_music.Close();
            g_musicTrack.clear();
            g_musicToDesktop = false;
        }
        return;
    }
    // Music nothing waits for any more -- left by an appearance that ended other than by a wake --
    // goes at once, as it would have with the screen.
    if (g_music.Playing() && (over || !g_musicToDesktop)) {
        const float seconds = g_musicToDesktop ? kDesktopFadeSeconds : 0.2f;
        if (g_musicToDesktop) ALOG(L"audio: the desktop is reached -- the music fades out over %.1f s", seconds);
        g_musicToDesktop = false;
        g_music.FadeOut(seconds);
    }
    if (!g_overlay.displayOn && InputSinceDark()) g_overlay.displayOn = true;
    if (g_overlay.displayOn) g_music.Resume();
    else g_music.Pause();
    g_music.Tick(0.0);
}

}  // namespace overlay
