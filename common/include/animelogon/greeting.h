// A theme's greeting: AnimeLogon's own, played once the person reaches their desktop after every sign-in
// and every unlock (by the signed-in person's agent, app/src/greeting.h). Every theme has one: on or off,
// a volume, and the sounds it draws one from each time (draw.h: at random, never the same twice in a
// row). The theme may give all three in its theme.xml (theme.h <greeting>), and otherwise its scene
// may suggest them (scenegraph.h Greeting); settings.ini's theme.<id>.greeting, .greeting-volume and
// .greeting-sounds take their place. A theme that gives none and whose scene suggests none, or whose
// wallpaper is no scene, is off with no sounds until the user adds some.
#pragma once

#include <functional>
#include <string>
#include <vector>

#include "animelogon/files.h"
#include "animelogon/resolve.h"
#include "animelogon/scenegraph.h"
#include "animelogon/settings.h"

namespace animelogon::greeting {

struct Sound {
    std::wstring ref;    // the scene's <sound> asset id, or a library file id (files.h)
    std::wstring label;  // what the settings app shows: the asset's label or id, or the file's name
    double seconds = 0;  // how long it plays; 0 when not known
    std::wstring path;   // its .wav in the library
    bool scene = false;  // one of the theme's scene's own sounds
};

struct Greeting {
    bool on = false;
    float volume = 1.0f;          // the theme's own, 0..1
    std::vector<Sound> sounds;    // those that are there, in the user's order
    // What the theme gives without settings.ini: its own greeting, its scene's suggestion, or off and empty.
    bool ownOn = false;
    float ownVolume = 1.0f;
    std::vector<std::wstring> ownSounds;
    std::vector<Sound> offered;   // every sound of the theme's scene, which the user may add
    // Whether it plays at all: on, with a sound to play.
    bool Plays() const { return on && !sounds.empty(); }
};

// From the theme's scene (null when its wallpaper is not a scene in the current format), the directory
// its stored files are in, and the theme's overrides (null for none). `file` looks a library file up.
// `own` is the theme's own <greeting> in installed form (null, or not declared, for none), which
// comes before the scene's suggestion.
Greeting Resolve(const scenegraph::Document *scene, const std::wstring &sceneDir, const ThemeOverrides *overrides,
                 const std::function<bool(const std::wstring &, files::File *)> &file, const theme::Greeting *own = nullptr);

// How long a sound the library keeps plays, from its file's size; 0 when it is not there.
double SecondsOf(const std::wstring &wav);

// Theme `themeId`'s greeting as settings.ini and `store` give it.
Greeting ForTheme(const Settings &settings, const std::wstring &themeId, const ThemeStore &store = DiskStore());

}  // namespace animelogon::greeting
