#include "animelogon/theme.h"

#include <windows.h>

#include <algorithm>
#include <cwchar>

#include "animelogon/alc.h"
#include "animelogon/components.h"
#include "animelogon/files.h"
#include "animelogon/library.h"
#include "animelogon/paths.h"
#include "animelogon/secure.h"
#include "animelogon/text.h"
#include "animelogon/wallpaper.h"
#include "animelogon/xml.h"

namespace animelogon::theme {
namespace {

constexpr size_t kMaxPackageName = 32;
const wchar_t *const kPackageWallpapers[] = {L"wallpaper.mp4", L"wallpaper.png", L"wallpaper.jpg", L"wallpaper.webp", L"wallpaper.jxr",
                                              L"wallpaper.hdr.mp4"};
const wchar_t *const kPackageMusic[] = {L"music.wav", L"music.mp3", L"music.m4a", L"music.flac"};
constexpr wchar_t kComponentsPrefix[] = L"components/";
constexpr wchar_t kXmlSuffix[] = L".xml";
// A format 2 component travels in a theme package as its own component archive.
constexpr wchar_t kAlcompSuffix[] = L".alcomp";
constexpr wchar_t kGreetingPrefix[] = L"greeting/";
// One of several music files: music/<name>.<extension>.
constexpr wchar_t kMusicPrefix[] = L"music/";
// A layer's shape: layers/<name>.png.
constexpr wchar_t kLayersPrefix[] = L"layers/";
constexpr wchar_t kPngSuffix[] = L".png";
// What a greeting's sound may be packed as: what music may.
const wchar_t *const kSoundSuffixes[] = {L".wav", L".mp3", L".m4a", L".flac"};

bool EndsWith(const std::wstring &s, const wchar_t *suffix) {
    const size_t n = wcslen(suffix);
    return s.size() >= n && s.compare(s.size() - n, n, suffix) == 0;
}

// A file's name in a package's folder, without its extension: [a-z0-9][a-z0-9_-]{0,31}, and none
// Windows keeps for a device.
bool IsPackageName(const std::wstring &name) {
    if (name.empty() || name.size() > kMaxPackageName || alc::IsDeviceName(name)) return false;
    for (size_t i = 0; i < name.size(); ++i) {
        const wchar_t c = name[i];
        const bool alnum = (c >= L'a' && c <= L'z') || (c >= L'0' && c <= L'9');
        if (!alnum && (i == 0 || (c != L'-' && c != L'_'))) return false;
    }
    return true;
}

// Room for the root, the credit, the wallpaper, the wake, the music with its tracks, the greeting with
// its sounds, every layer, and every instance with all of its sets.
xml::Limits ThemeLimits() {
    xml::Limits limits;
    limits.bytes = kMaxBytes;
    limits.depth = 3;
    limits.elements = 6 + kMaxGreetingSounds + kMusicTracksMax + kMaxSceneLayers + kMaxInstances * (1 + kMaxSets);
    return limits;
}

// A sound's name as the person is shown it: no control characters, 1 to kMaxGreetingName characters.
bool IsGreetingName(const std::wstring &text) {
    if (text.empty() || text.size() > kMaxGreetingName) return false;
    for (wchar_t c : text)
        if (c < 0x20 || c == 0x7F) return false;
    return true;
}

// 1 to `most` characters, none of them control characters.
bool IsLine(const std::wstring &text, size_t most) {
    if (text.empty() || text.size() > most) return false;
    for (wchar_t c : text)
        if (c < 0x20 || c == 0x7F) return false;
    return true;
}

bool IsWallpaperRefIn(Form form, const std::wstring &ref) {
    if (ref == kDefaultWallpaper || ref == kNoWallpaper) return true;
    return form == Form::Installed ? IsWallpaperId(ref) : IsPackageWallpaperRef(ref);
}

bool IsComponentRefIn(Form form, const std::wstring &ref) {
    return form == Form::Installed ? IsComponentId(ref) : IsBuiltInComponent(ref) || IsPackageComponentRef(ref);
}

// What <music ref> may say: "video", "none" or one file -- a library file id installed, music.<ext>
// in a package. Several files are <sound>s of their own.
bool IsMusicRefIn(Form form, const std::wstring &ref) {
    if (ref == kMusicVideo || ref == kMusicNone) return true;
    return form == Form::Installed ? files::IsFileId(ref) : IsPackageMusicRef(ref);
}

// What a <sound> of <music> may name: a library file id installed, music/<name>.<ext> in a package.
bool IsMusicTrackIn(Form form, const std::wstring &ref) {
    return form == Form::Installed ? files::IsFileId(ref) : IsPackageTrackRef(ref);
}

// What <layer shape> may name: the picture of a shape that stands still -- a library file id installed,
// layers/<name>.png in a package.
bool IsShapeIn(Form form, const std::wstring &ref) {
    return form == Form::Installed ? files::IsFileId(ref) : IsPackageShapeRef(ref);
}

class Checker {
public:
    Checker(Form form, Theme *theme) : form_(form), theme_(theme) {}

    bool Run(const xml::Element &root) {
        if (root.name != L"theme") return Fail(root, L"the root element must be <theme>");
        // A newer format first, as anything else in it may be new as well.
        for (const auto &[name, value] : root.attributes)
            if (long long n = 0; name == L"format" && ParseInt(value, &n) && n > 6) {
                newer_ = true;
                return Fail(root, L"format " + value + L" needs a newer AnimeLogon");
            }
        // `second`, `third` and `fourth`: the theme says at least that format.
        bool format = false, second = false, third = false, fourth = false;
        for (const auto &[name, value] : root.attributes) {
            if (name == L"format") {
                if (value != L"1" && value != L"2" && value != L"3" && value != L"4" && value != L"5" && value != L"6") return Fail(root, L"unsupported format " + value);
                format = true;
                fifth_ = value == L"5" || value == L"6";
                fourth = fifth_ || value == L"4";
                third = fourth || value == L"3";
                second = third || value == L"2";
            } else if (name == L"name") {
                if (!IsLabel(value)) return Fail(root, L"a bad name");
                theme_->name = value;
            } else if (name == L"author") {
                if (!value.empty() && !IsLabel(value)) return Fail(root, L"a bad author");
                theme_->author = value;
            } else {
                return Fail(root, L"unknown attribute " + name + L" on <theme>");
            }
        }
        if (!format || theme_->name.empty()) return Fail(root, L"<theme> needs format and name");
        bool wallpaper = false, wake = false, music = false, greeting = false, credit = false, material = false;
        for (const xml::Element &e : root.children) {
            if (e.name == L"credit") {
                // Format 2 only, as <music> is: an AnimeLogon that does not know it says why.
                if (!second) return Fail(e, L"<credit> needs format 2");
                if (credit) return Fail(e, L"<credit> may come once");
                credit = true;
                if (!Credit(e)) return false;
            } else if (e.name == L"wallpaper") {
                if (wallpaper) return Fail(e, L"<wallpaper> must come once");
                wallpaper = true;
                if (!Wallpaper(e, second)) return false;
            } else if (e.name == L"wake") {
                if (wake) return Fail(e, L"<wake> may come once");
                wake = true;
                if (!Wake(e)) return false;
            } else if (e.name == L"music") {
                // A theme with music says format 2 (theme.h), so that an older AnimeLogon knows why it
                // cannot take it.
                if (!second) return Fail(e, L"<music> needs format 2");
                if (music) return Fail(e, L"<music> may come once");
                music = true;
                if (!Music(e)) return false;
            } else if (e.name == L"greeting") {
                // Format 2 only, as <music> is.
                if (!second) return Fail(e, L"<greeting> needs format 2");
                if (greeting) return Fail(e, L"<greeting> may come once");
                greeting = true;
                if (!GreetingElement(e)) return false;
            } else if (e.name == L"material") {
                // Format 4 only, as <music> is format 2 only.
                if (!fourth) return Fail(e, L"<material> needs format 4");
                if (material) return Fail(e, L"<material> may come once");
                material = true;
                if (!e.children.empty()) return Fail(e, L"<material> holds nothing");
                for (const auto &[name, value] : e.attributes) {
                    if (name != L"ref") return Fail(e, L"unknown attribute " + name + L" on <material>");
                    if (!IsMaterialName(value)) return Fail(e, L"a bad material " + value);
                    theme_->material = value;
                }
                if (theme_->material.empty()) return Fail(e, L"<material> needs a ref");
            } else if (e.name == L"component") {
                if (theme_->components.size() >= kMaxInstances) return Fail(e, L"too many components");
                // More than 8 say format 2 (theme.h), as music does.
                if (!second && theme_->components.size() >= kMaxFormat1Instances)
                    return Fail(e, L"more than 8 components need format 2");
                if (!Component(e)) return false;
            } else if (e.name == L"layer") {
                // Format 3 only, as <music> is format 2 only.
                if (!third) return Fail(e, L"<layer> needs format 3");
                if (!Layer(e)) return false;
                if (theme_->layers.size() > (theme_->layers.back().OfScene() ? kMaxSceneLayers : kMaxLayers)) return Fail(e, L"too many layers");
                if (theme_->layers.back().OfScene() != theme_->layers.front().OfScene() || theme_->layers.back().own != theme_->layers.front().own)
                    return Fail(e, L"layers of different kinds in one theme");
            } else {
                return Fail(e, L"unknown element <" + e.name + L">");
            }
        }
        if (!wallpaper) return Fail(root, L"a theme needs a <wallpaper>");
        return true;
    }

    const std::wstring &error() const { return error_; }
    bool newer() const { return newer_; }

private:
    bool Fail(const xml::Element &e, const std::wstring &what) {
        if (error_.empty()) error_ = Format(L"line %d: %s", e.line, what.c_str());
        return false;
    }

    bool Credit(const xml::Element &e) {
        if (!e.children.empty()) return Fail(e, L"<credit> holds nothing");
        for (const auto &[name, value] : e.attributes) {
            if (name == L"name") {
                if (!IsCreditName(value)) return Fail(e, L"a bad credit name");
                theme_->credit.name = value;
            } else if (name == L"workshop") {
                if (!IsWorkshopId(value)) return Fail(e, L"a bad Steam Workshop id " + value);
                theme_->credit.workshop = value;
            } else {
                return Fail(e, L"unknown attribute " + name + L" on <credit>");
            }
        }
        if (theme_->credit.Empty()) return Fail(e, L"<credit> needs a name or a workshop");
        return true;
    }

    // `second`: the theme says format 2, which a crossfade needs (theme.h).
    bool Wallpaper(const xml::Element &e, bool second) {
        if (!e.children.empty()) return Fail(e, L"<wallpaper> holds nothing");
        const std::wstring *ref = nullptr, *fit = nullptr;
        for (const auto &[name, value] : e.attributes) {
            if (name == L"ref") ref = &value;
            else if (name == L"fit") fit = &value;
            else if (name == L"focus") {
                // Only in format 2, as a crossfade: an AnimeLogon that does not know it says the theme
                // needs a newer one rather than that it is damaged.
                if (!second) return Fail(e, L"focus on <wallpaper> needs format 2");
                if (!ParseFocus(value, &theme_->focus)) return Fail(e, L"a bad focus " + value);
            } else if (name == L"brightness") {
                if (!ParseBrightness(value, &theme_->brightness)) return Fail(e, L"a bad brightness " + value);
            } else if (name == L"blur") {
                if (!ParseBlur(value, &theme_->blur)) return Fail(e, L"a bad blur " + value);
            } else if (name == L"crossfade") {
                if (!second) return Fail(e, L"crossfade on <wallpaper> needs format 2");
                if (!ParseCrossfade(value, &theme_->crossfade)) return Fail(e, L"a bad crossfade " + value);
            } else return Fail(e, L"unknown attribute " + name + L" on <wallpaper>");
        }
        if (!ref || !fit) return Fail(e, L"<wallpaper> needs ref and fit");
        if (!IsWallpaperRefIn(form_, *ref)) return Fail(e, L"a bad wallpaper ref " + *ref);
        // HDR content, which no version before format 5 shows.
        if ((*ref == kHdrStillWallpaper || *ref == kHdrVideoWallpaper) && !fifth_) return Fail(e, *ref + L" needs format 5");
        if (!animelogon::Parse(*fit, &theme_->fit)) return Fail(e, L"a bad fit " + *fit);
        theme_->wallpaper = *ref;
        return true;
    }

    bool Wake(const xml::Element &e) {
        if (!e.children.empty()) return Fail(e, L"<wake> holds nothing");
        for (const auto &[name, value] : e.attributes) {
            if (name == L"style") {
                if (!animelogon::Parse(value, &theme_->wake)) return Fail(e, L"a bad wake style " + value);
            } else if (name == L"duration") {
                if (!ParseWakeSeconds(value, &theme_->wakeSeconds)) return Fail(e, L"a bad wake duration " + value);
            } else {
                return Fail(e, L"unknown attribute " + name + L" on <wake>");
            }
        }
        return true;
    }

    bool Music(const xml::Element &e) {
        const std::wstring *ref = nullptr;
        for (const auto &[name, value] : e.attributes) {
            if (name == L"ref") {
                ref = &value;
            } else if (name == L"volume") {
                if (!ParseThemeVolume(value, &theme_->musicVolume)) return Fail(e, L"a bad music volume " + value);
            } else if (name == L"crossfade") {
                if (!ParseCrossfade(value, &theme_->musicCrossfade)) return Fail(e, L"a bad music crossfade " + value);
            } else {
                return Fail(e, L"unknown attribute " + name + L" on <music>");
            }
        }
        if (ref) {
            if (!e.children.empty()) return Fail(e, L"<music> with a ref holds nothing");
            if (!IsMusicRefIn(form_, *ref)) return Fail(e, L"a bad music ref " + *ref);
            theme_->music = *ref;
            return true;
        }
        // Its tracks, drawn at random: each once, with what it is shown as in a package.
        std::vector<std::wstring> tracks, names;
        bool named = false;
        for (const xml::Element &s : e.children) {
            if (s.name != L"sound") return Fail(s, L"<music> holds only <sound>");
            if (!s.children.empty()) return Fail(s, L"<sound> holds nothing");
            if (tracks.size() >= kMusicTracksMax) return Fail(s, L"music has at most 32 tracks");
            std::wstring track, name;
            bool hasRef = false;
            for (const auto &[n, value] : s.attributes) {
                if (n == L"ref") {
                    track = value;
                    hasRef = true;
                } else if (n == L"name" && form_ == Form::Package) {
                    // Installed, the library keeps what a track is shown as.
                    if (!IsGreetingName(value)) return Fail(s, L"a bad track name");
                    name = value;
                    named = true;
                } else {
                    return Fail(s, L"unknown attribute " + n + L" on <sound>");
                }
            }
            if (!hasRef) return Fail(s, L"<sound> needs ref");
            if (!IsMusicTrackIn(form_, track)) return Fail(s, L"a bad music track ref " + track);
            if (std::find(tracks.begin(), tracks.end(), track) != tracks.end()) return Fail(s, L"music track " + track + L" is repeated");
            tracks.push_back(std::move(track));
            names.push_back(std::move(name));
        }
        if (tracks.empty()) return Fail(e, L"<music> needs a ref or a <sound>");
        std::wstring joined;
        for (const std::wstring &t : tracks) joined += (joined.empty() ? L"" : L",") + t;
        theme_->music = std::move(joined);
        if (named) theme_->musicNames = std::move(names);
        return true;
    }

    bool GreetingElement(const xml::Element &e) {
        theme::Greeting &g = theme_->greeting;
        g.declared = true;
        for (const auto &[name, value] : e.attributes) {
            if (name == L"volume") {
                if (!ParseThemeVolume(value, &g.volume)) return Fail(e, L"a bad greeting volume " + value);
            } else if (name == L"on") {
                if (value != L"true" && value != L"false") return Fail(e, L"on must be true or false");
                g.on = value == L"true";
            } else {
                return Fail(e, L"unknown attribute " + name + L" on <greeting>");
            }
        }
        for (const xml::Element &s : e.children) {
            if (s.name != L"sound") return Fail(s, L"<greeting> holds only <sound>");
            if (!s.children.empty()) return Fail(s, L"<sound> holds nothing");
            if (g.sounds.size() >= kMaxGreetingSounds) return Fail(s, L"a greeting has at most 16 sounds");
            GreetingSound sound;
            bool hasRef = false;
            for (const auto &[name, value] : s.attributes) {
                if (name == L"ref") {
                    sound.ref = value;
                    hasRef = true;
                } else if (name == L"name" && form_ == Form::Package) {
                    // Installed, the library keeps what a sound is shown as.
                    if (!IsGreetingName(value)) return Fail(s, L"a bad sound name");
                    sound.name = value;
                } else {
                    return Fail(s, L"unknown attribute " + name + L" on <sound>");
                }
            }
            if (!hasRef) return Fail(s, L"<sound> needs ref");
            if (form_ == Form::Installed ? !files::IsFileId(sound.ref) : !IsPackageGreetingRef(sound.ref))
                return Fail(s, L"a bad greeting sound ref " + sound.ref);
            if (std::any_of(g.sounds.begin(), g.sounds.end(), [&](const GreetingSound &x) { return x.ref == sound.ref; }))
                return Fail(s, L"greeting sound " + sound.ref + L" is repeated");
            g.sounds.push_back(std::move(sound));
        }
        if (g.sounds.empty()) return Fail(e, L"<greeting> needs a <sound>");
        return true;
    }

    bool Component(const xml::Element &e) {
        Instance instance;
        bool hasId = false, hasRef = false;
        for (const auto &[name, value] : e.attributes) {
            if (name == L"id") {
                instance.id = value;
                hasId = true;
            } else if (name == L"ref") {
                instance.ref = value;
                hasRef = true;
            } else if (name == L"visible") {
                if (value != L"true" && value != L"false") return Fail(e, L"visible must be true or false");
                instance.visible = value == L"true";
            } else {
                return Fail(e, L"unknown attribute " + name + L" on <component>");
            }
        }
        if (!hasId || !hasRef) return Fail(e, L"<component> needs id and ref");
        if (!IsInstanceId(instance.id)) return Fail(e, L"a bad component id " + instance.id);
        if (theme_->Find(instance.id) || theme_->FindLayer(instance.id)) return Fail(e, L"component id " + instance.id + L" is repeated");
        if (form_ != Form::Installed)
            if (const std::wstring device = alc::DeviceNameReason(instance.ref); !device.empty())
                return Fail(e, L"component ref " + instance.ref + L": " + device);
        if (!IsComponentRefIn(form_, instance.ref)) return Fail(e, L"a bad component ref " + instance.ref);
        for (const xml::Element &s : e.children) {
            if (s.name != L"set") return Fail(s, L"a component holds only <set>");
            if (!s.children.empty()) return Fail(s, L"<set> holds nothing");
            if (instance.sets.size() >= kMaxSets) return Fail(s, L"too many sets in component " + instance.id);
            const std::wstring *key = s.Find(L"key"), *value = s.Find(L"value");
            if (!key || !value || s.attributes.size() != 2) return Fail(s, L"<set> takes key and value, and nothing else");
            if (!IsSetKey(*key)) return Fail(s, L"a bad key " + *key);
            if (!IsTypedValueText(*value)) return Fail(s, L"a bad value for " + *key);
            if (!instance.sets.emplace(*key, *value).second) return Fail(s, L"key " + *key + L" is repeated");
        }
        theme_->components.push_back(std::move(instance));
        return true;
    }

    bool Layer(const xml::Element &e) {
        if (!e.children.empty()) return Fail(e, L"<layer> holds nothing");
        theme::Layer layer;
        for (const auto &[name, value] : e.attributes) {
            if (name == L"id") {
                layer.id = value;
            } else if (name == L"name") {
                if (!IsLabel(value)) return Fail(e, L"a bad layer name");
                layer.name = value;
            } else if (name == L"shape") {
                if (!IsShapeIn(form_, value)) return Fail(e, L"a bad layer shape " + value);
                layer.shape = value;
            } else if (name == L"own") {
                if (value != L"true" && value != L"false") return Fail(e, L"a bad own " + value);
                layer.own = value == L"true";
            } else {
                return Fail(e, L"unknown attribute " + name + L" on <layer>");
            }
        }
        if (layer.id.empty() || layer.name.empty()) return Fail(e, L"<layer> needs id and name");
        if (layer.own && layer.shape.empty()) return Fail(e, L"own needs a shape");
        if (!IsInstanceId(layer.id)) return Fail(e, L"a bad layer id " + layer.id);
        if (theme_->Find(layer.id) || theme_->FindLayer(layer.id)) return Fail(e, L"layer id " + layer.id + L" is repeated");
        // Over every component written before it.
        layer.over = theme_->components.size();
        theme_->layers.push_back(std::move(layer));
        return true;
    }

    Form form_;
    Theme *theme_;
    bool newer_ = false;
    bool fifth_ = false;  // the theme says at least format 5
    std::wstring error_;
};

bool Failed(std::wstring *error, const std::wstring &what) {
    if (error) *error = what;
    return false;
}

// What AnimeLogon 1.0, the last version to read format 1 alone, takes in a theme.xml beyond what
// format 1 itself fixes. It refuses anything else as a damaged theme, not one for a newer AnimeLogon,
// so a theme that holds anything else says format 2 (Normalize). This is a fact about a released
// version: it is written out here, not taken from the component formats, which have grown since.

// 1.0's built-in components. Any other built-in one is unknown to it.
const wchar_t *const k10BuiltIns[] = {L"clock", L"battery", L"media", L"countdown", L"spectrum"};

// The attributes of each element of a format 1 component that 1.0 lets a theme or the person set,
// as `<set key="p1.l1.t1.size">`: its skin.cpp's attribute tables, without those it does not let be
// set (label, value, when, until).
const wchar_t *const k13Panel[] = {L"rotate-x", L"rotate-y", L"perspective", L"plane", L"reflection-plane", L"delay"};
const wchar_t *const k10Panel[] = {L"anchor", L"size", L"margin", L"offset-x", L"offset-y", L"align",
                                   L"enter", L"enter-delay", L"enter-duration", L"opacity"};
const wchar_t *const k10Line[] = {L"gap", L"show"};
const wchar_t *const k10Text[] = {L"font", L"size", L"weight", L"style", L"color", L"opacity", L"tracking",
                                  L"space", L"case", L"hang", L"show", L"rise", L"max", L"figures"};
const wchar_t *const k10Shadow[] = {L"blur", L"opacity", L"x", L"y", L"color"};
const wchar_t *const k10Backdrop[] = {L"opacity", L"color", L"shape", L"radius", L"padding-x", L"padding-y"};
const wchar_t *const k10Bar[] = {L"length", L"thickness", L"radius", L"color", L"opacity", L"track", L"track-opacity",
                                 L"space", L"show"};
const wchar_t *const k10Spectrum[] = {L"mode", L"direction", L"bass", L"length", L"height", L"bands", L"gap",
                                      L"radius", L"stroke", L"floor", L"colors", L"flow", L"gradient", L"opacity",
                                      L"idle-opacity", L"peak", L"sensitivity", L"smoothing", L"low", L"high",
                                      L"space", L"show"};

template <size_t N>
bool Among(const wchar_t *const (&names)[N], const std::wstring &name) {
    return std::any_of(std::begin(names), std::end(names), [&](const wchar_t *n) { return name == n; });
}

// A key of <set> that 1.0 takes: a setting id, [a-z0-9-]{1,32}, or an adjustment key -- a path of
// numbered steps to one element (p1, p1.l2, p1.s1, p1.b, p1.l2.t3, p1.l2.r1, p1.l2.a1; numbers 1
// to 99) and one of the attributes above, at most 64 characters in all. Never "ref" or "visible".
bool Is10SetKey(const std::wstring &key) {
    if (key == L"ref" || key == L"visible") return false;
    const size_t dot = key.rfind(L'.');
    if (dot == std::wstring::npos) {
        if (key.empty() || key.size() > 32) return false;
        return std::all_of(key.begin(), key.end(),
                           [](wchar_t c) { return (c >= L'a' && c <= L'z') || (c >= L'0' && c <= L'9') || c == L'-'; });
    }
    if (key.size() > 64) return false;
    const std::wstring attribute = key.substr(dot + 1);
    std::vector<std::wstring> steps;
    for (size_t i = 0; i <= dot;) {
        const size_t end = key.find(L'.', i);
        steps.push_back(key.substr(i, end - i));
        i = end + 1;
    }
    auto numbered = [](const std::wstring &s, wchar_t kind) {
        if (s.size() < 2 || s.size() > 3 || s[0] != kind || s[1] == L'0') return false;
        return std::all_of(s.begin() + 1, s.end(), [](wchar_t c) { return c >= L'0' && c <= L'9'; });
    };
    if (!numbered(steps[0], L'p')) return false;
    if (steps.size() == 1) return Among(k10Panel, attribute);
    if (steps.size() == 2 && numbered(steps[1], L'l')) return Among(k10Line, attribute);
    if (steps.size() == 2 && numbered(steps[1], L's')) return Among(k10Shadow, attribute);
    if (steps.size() == 2 && steps[1] == L"b") return Among(k10Backdrop, attribute);
    if (steps.size() != 3 || !numbered(steps[1], L'l')) return false;
    if (numbered(steps[2], L't')) return Among(k10Text, attribute);
    if (numbered(steps[2], L'r')) return Among(k10Bar, attribute);
    if (numbered(steps[2], L'a')) return Among(k10Spectrum, attribute);
    return false;
}

// Whether 1.0 takes the instance: it places one of 1.0's built-in components, a format 1 component
// file of a package, or an installed component (whose format the theme does not say), and every key
// it sets is one 1.0 takes.
bool Is10Instance(const Instance &i) {
    if (IsBuiltInComponent(i.ref) ? !Among(k10BuiltIns, i.ref) : IsPackageFormat2Ref(i.ref)) return false;
    return std::all_of(i.sets.begin(), i.sets.end(), [](const auto &set) { return Is10SetKey(set.first); });
}

// The attribute of a panel's key (p1.delay); empty for any other key.
std::wstring PanelAttribute(const std::wstring &key) {
    const size_t dot = key.find(L'.');
    return dot != std::wstring::npos && key[0] == L'p' && key.find_first_not_of(L"0123456789", 1) == dot ? key.substr(dot + 1) : L"";
}

// Whether it is a panel's key no version before 1.3 knows: its tilt, the planes its corners lie on, its
// entrance's wait. Those versions call a format 1 or 2 theme with one damaged.
bool Is13SetKey(const std::wstring &key) { return Among(k13Panel, PanelAttribute(key)); }

// Whether it is the one no version before format 6 knows: whether a panel is pinned to its anchor. Those
// versions call a theme of an earlier format with it damaged.
bool IsPinKey(const std::wstring &key) { return PanelAttribute(key) == L"pin"; }

}  // namespace

bool IsLabel(const std::wstring &text) { return IsLine(text, kMaxLabel); }

bool IsMaterialName(const std::wstring &name) {
    return !name.empty() && name.size() <= 32 && name[0] >= L'a' && name[0] <= L'z' &&
           std::all_of(name.begin(), name.end(), [](wchar_t c) { return (c >= L'a' && c <= L'z') || (c >= L'0' && c <= L'9') || c == L'-'; });
}

bool IsCreditName(const std::wstring &text) { return IsLine(text, kMaxCreditName); }

bool IsWorkshopId(const std::wstring &text) {
    // 2^64 - 1 has 20 digits; one of 20 is compared with it digit by digit, as text of one length sorts.
    if (text.empty() || text.size() > 20 || text[0] == L'0') return false;
    for (wchar_t c : text)
        if (c < L'0' || c > L'9') return false;
    return text.size() < 20 || text <= L"18446744073709551615";
}

bool IsCredit(const Credit &credit) {
    return (credit.name.empty() || IsCreditName(credit.name)) && (credit.workshop.empty() || IsWorkshopId(credit.workshop));
}

const Instance *Theme::Find(const std::wstring &instanceId) const {
    for (const Instance &i : components)
        if (i.id == instanceId) return &i;
    return nullptr;
}

const Layer *Theme::FindLayer(const std::wstring &layerId) const {
    for (const Layer &l : layers)
        if (l.id == layerId) return &l;
    return nullptr;
}

std::vector<std::wstring> Theme::Stack() const {
    std::vector<std::wstring> ids;
    size_t l = 0;
    for (size_t i = 0; i <= components.size(); ++i) {
        for (; l < layers.size() && (layers[l].over <= i || i == components.size()); ++l) ids.push_back(layers[l].id);
        if (i < components.size()) ids.push_back(components[i].id);
    }
    return ids;
}

bool IsInstanceId(const std::wstring &id) {
    if (id.empty() || id.size() > 16 || id[0] < L'a' || id[0] > L'z') return false;
    for (wchar_t c : id)
        if (!((c >= L'a' && c <= L'z') || (c >= L'0' && c <= L'9') || c == L'-')) return false;
    // theme.<id>.wallpaper and theme.<id>.fit in settings.ini are the theme's own.
    return id != L"wallpaper" && id != L"fit";
}

bool IsSetKey(const std::wstring &key) {
    // theme.<id>.<instance>.ref and .visible in settings.ini are the instance's own.
    if (key == L"ref" || key == L"visible") return false;
    // A format 2 panel's free box, its turn, its tilt, its entrance's wait and whether it is pinned: p, a number from 1 without
    // leading zeros, the name.
    const size_t dot = key.find(L'.');
    if (dot >= 2 && dot <= 3 && key[0] == L'p' && key[1] >= L'1' && key[1] <= L'9' && (dot == 2 || (key[2] >= L'0' && key[2] <= L'9'))) {
        const std::wstring name = key.substr(dot + 1);
        if (name == L"width" || name == L"height" || name == L"rotate" || name == L"rotate-x" || name == L"rotate-y" ||
            name == L"perspective" || name == L"plane" || name == L"reflection-plane" || name == L"delay" || name == L"pin")
            return true;
    }
    // Format 2 setting keys may have _ in them, and a group and a dot before them (alc.h).
    return skin::IsSettingId(key) || alc::IsSettingKey(key) || skin::IsAdjustmentKey(key);
}

bool IsPackageWallpaperRef(const std::wstring &ref) {
    if (ref == L"wallpaper.alscene" || ref == L"wallpaper.alweb") return true;
    for (const wchar_t *name : kPackageWallpapers)
        if (ref == name) return true;
    return false;
}

bool IsPackageMusicRef(const std::wstring &ref) {
    for (const wchar_t *name : kPackageMusic)
        if (ref == name) return true;
    return false;
}

bool IsPackageTrackRef(const std::wstring &ref) {
    const size_t prefix = wcslen(kMusicPrefix);
    if (ref.compare(0, prefix, kMusicPrefix) != 0) return false;
    for (const wchar_t *suffix : kSoundSuffixes) {
        const size_t n = wcslen(suffix);
        if (ref.size() > prefix + n && EndsWith(ref, suffix)) return IsPackageName(ref.substr(prefix, ref.size() - prefix - n));
    }
    return false;
}

std::vector<std::wstring> MusicTracks(const std::wstring &ref) {
    std::vector<std::wstring> tracks;
    if (ref == kMusicVideo || ref == kMusicNone) return tracks;
    for (size_t at = 0; at <= ref.size();) {
        size_t comma = ref.find(L',', at);
        if (comma == std::wstring::npos) comma = ref.size();
        if (comma > at) tracks.push_back(ref.substr(at, comma - at));
        at = comma + 1;
    }
    return tracks;
}

bool IsPackageComponentRef(const std::wstring &ref) {
    const size_t prefix = wcslen(kComponentsPrefix);
    const size_t suffix = wcslen(EndsWith(ref, kAlcompSuffix) ? kAlcompSuffix : kXmlSuffix);
    if (ref.size() <= prefix + suffix || ref.compare(0, prefix, kComponentsPrefix) != 0 ||
        !(EndsWith(ref, kXmlSuffix) || EndsWith(ref, kAlcompSuffix)))
        return false;
    return IsPackageName(ref.substr(prefix, ref.size() - prefix - suffix));
}

bool IsPackageGreetingRef(const std::wstring &ref) {
    const size_t prefix = wcslen(kGreetingPrefix);
    if (ref.compare(0, prefix, kGreetingPrefix) != 0) return false;
    for (const wchar_t *suffix : kSoundSuffixes) {
        const size_t n = wcslen(suffix);
        if (ref.size() > prefix + n && EndsWith(ref, suffix)) return IsPackageName(ref.substr(prefix, ref.size() - prefix - n));
    }
    return false;
}

bool IsPackageShapeRef(const std::wstring &ref) {
    const size_t prefix = wcslen(kLayersPrefix), suffix = wcslen(kPngSuffix);
    return ref.size() > prefix + suffix && ref.compare(0, prefix, kLayersPrefix) == 0 && EndsWith(ref, kPngSuffix) &&
           IsPackageName(ref.substr(prefix, ref.size() - prefix - suffix));
}

bool IsPackageFormat2Ref(const std::wstring &ref) { return IsPackageComponentRef(ref) && EndsWith(ref, kAlcompSuffix); }

std::vector<std::wstring> PackageFiles(const Theme &theme) {
    std::vector<std::wstring> files;
    if (IsPackageWallpaperRef(theme.wallpaper)) files.push_back(theme.wallpaper);
    for (const Instance &i : theme.components)
        if (IsPackageComponentRef(i.ref) && std::find(files.begin(), files.end(), i.ref) == files.end())
            files.push_back(i.ref);
    for (const std::wstring &track : MusicTracks(theme.music))
        if (IsPackageMusicRef(track) || IsPackageTrackRef(track)) files.push_back(track);
    for (const GreetingSound &s : theme.greeting.sounds)
        if (IsPackageGreetingRef(s.ref)) files.push_back(s.ref);
    for (const Layer &l : theme.layers)
        if (IsPackageShapeRef(l.shape) && std::find(files.begin(), files.end(), l.shape) == files.end()) files.push_back(l.shape);
    return files;
}

bool ToInstalled(Theme *theme, const std::wstring &wallpaperId, const std::map<std::wstring, std::wstring> &componentIds,
                 std::wstring *error, const std::map<std::wstring, std::wstring> &musicIds,
                 const std::map<std::wstring, std::wstring> &greetingIds, const std::map<std::wstring, std::wstring> &shapeIds) {
    Theme t = *theme;
    for (Layer &l : t.layers) {
        if (l.OfScene() || files::IsFileId(l.shape)) continue;
        const auto it = shapeIds.find(l.shape);
        if (it == shapeIds.end() || !files::IsFileId(it->second)) return Failed(error, L"no library file for " + l.shape);
        l.shape = it->second;
    }
    if (t.music != kMusicVideo && t.music != kMusicNone) {
        std::vector<std::wstring> ids;
        for (const std::wstring &track : MusicTracks(t.music)) {
            std::wstring id = track;
            if (IsPackageMusicRef(track) || IsPackageTrackRef(track)) {
                const auto it = musicIds.find(track);
                if (it == musicIds.end() || !files::IsFileId(it->second)) return Failed(error, L"no library file for " + track);
                id = it->second;
            } else if (!files::IsFileId(track)) {
                return Failed(error, L"a bad music ref " + t.music);
            }
            // Two files of the same sound are kept as one library file, and played as one track.
            if (std::find(ids.begin(), ids.end(), id) == ids.end()) ids.push_back(id);
        }
        if (ids.empty()) return Failed(error, L"a bad music ref " + t.music);
        t.music = MusicRefOf(ids);
    }
    t.musicNames.clear();
    std::vector<GreetingSound> sounds;
    for (const GreetingSound &s : t.greeting.sounds) {
        std::wstring id = s.ref;
        if (IsPackageGreetingRef(s.ref)) {
            const auto it = greetingIds.find(s.ref);
            if (it == greetingIds.end() || !files::IsFileId(it->second)) return Failed(error, L"no library file for " + s.ref);
            id = it->second;
        } else if (!files::IsFileId(s.ref)) {
            return Failed(error, L"a bad greeting sound ref " + s.ref);
        }
        // Two files of the same sound are kept as one library file, and played as one sound.
        if (std::none_of(sounds.begin(), sounds.end(), [&](const GreetingSound &x) { return x.ref == id; })) sounds.push_back({id, L""});
    }
    t.greeting.sounds = std::move(sounds);
    if (IsPackageWallpaperRef(t.wallpaper)) {
        if (!IsWallpaperId(wallpaperId)) return Failed(error, L"no wallpaper id for " + t.wallpaper);
        t.wallpaper = wallpaperId;
    } else if (!IsWallpaperRef(t.wallpaper)) {
        return Failed(error, L"a bad wallpaper ref " + t.wallpaper);
    }
    for (Instance &i : t.components) {
        if (IsPackageComponentRef(i.ref)) {
            const auto it = componentIds.find(i.ref);
            if (it == componentIds.end() || !IsComponentId(it->second)) return Failed(error, L"no component id for " + i.ref);
            i.ref = it->second;
        } else if (!IsComponentId(i.ref)) {
            return Failed(error, L"a bad component ref " + i.ref);
        }
    }
    *theme = std::move(t);
    return true;
}

bool ToPackage(Theme *theme, const std::wstring &wallpaperFile, const std::map<std::wstring, std::wstring> &componentFiles,
               std::wstring *error, const std::map<std::wstring, std::wstring> &musicFiles,
               const std::map<std::wstring, std::wstring> &shapeFiles) {
    Theme t = *theme;
    for (Layer &l : t.layers) {
        if (l.OfScene() || IsPackageShapeRef(l.shape)) continue;
        const auto it = shapeFiles.find(l.shape);
        if (it == shapeFiles.end() || !IsPackageShapeRef(it->second)) return Failed(error, L"no package file for the shape " + l.shape);
        l.shape = it->second;
    }
    if (t.music != kMusicVideo && t.music != kMusicNone && IsMusicRef(t.music)) {
        // One file goes as music.<ext>, which any AnimeLogon with music reads; several as music/<name>.<ext>.
        const std::vector<std::wstring> ids = MusicFiles(t.music);
        std::vector<std::wstring> tracks;
        for (const std::wstring &id : ids) {
            const auto it = musicFiles.find(id);
            const bool fits = it != musicFiles.end() &&
                              (ids.size() == 1 ? IsPackageMusicRef(it->second) || IsPackageTrackRef(it->second) : IsPackageTrackRef(it->second));
            if (!fits || std::find(tracks.begin(), tracks.end(), it->second) != tracks.end())
                return Failed(error, L"no package file for the music " + id);
            tracks.push_back(it->second);
        }
        std::wstring joined;
        for (const std::wstring &track : tracks) joined += (joined.empty() ? L"" : L",") + track;
        t.music = std::move(joined);
    } else if (const std::vector<std::wstring> tracks = MusicTracks(t.music);
               !IsMusicRefIn(Form::Package, t.music) &&
               (tracks.empty() || !std::all_of(tracks.begin(), tracks.end(), [](const std::wstring &x) { return IsPackageTrackRef(x); }))) {
        return Failed(error, L"a bad music ref " + t.music);
    }
    if (!t.musicNames.empty() && t.musicNames.size() != MusicTracks(t.music).size())
        return Failed(error, L"the music's names do not match its tracks");
    for (const GreetingSound &s : t.greeting.sounds)
        if (!IsPackageGreetingRef(s.ref)) return Failed(error, L"no package file for the greeting sound " + s.ref);
    if (IsWallpaperId(t.wallpaper)) {
        if (!IsPackageWallpaperRef(wallpaperFile)) return Failed(error, L"no package file for wallpaper " + t.wallpaper);
        t.wallpaper = wallpaperFile;
    } else if (!IsWallpaperRefIn(Form::Package, t.wallpaper)) {
        return Failed(error, L"a bad wallpaper ref " + t.wallpaper);
    }
    for (Instance &i : t.components) {
        if (IsBuiltInComponent(i.ref) || IsPackageComponentRef(i.ref)) continue;
        const auto it = componentFiles.find(i.ref);
        if (!IsComponentId(i.ref) || it == componentFiles.end() || !IsPackageComponentRef(it->second))
            return Failed(error, L"no package file for component " + i.ref);
        i.ref = it->second;
    }
    *theme = std::move(t);
    return true;
}

namespace {

// Puts the stack of `e`, whose own is the theme's with the person's additions on top, in `order`
// (settings.h). What it does not name: an instance goes over everything it names; a layer directly over
// the topmost instance it names that the theme has under that layer, so that it still covers what it was
// made to cover, or at the bottom when it names none of them. Then the layers fill the places layers have
// in their own order: they were cut out of one picture, where one stands in front of another. `unsaid`: the
// layers are a plugin's, where Edited puts those nobody has put anywhere.
void Arrange(const std::vector<std::wstring> &order, bool unsaid, Theme *e) {
    struct Place {
        bool layer = false;
        size_t index = 0;  // in e->components; a layer's is filled in at the end
    };
    std::vector<Place> places;
    std::vector<bool> taken(e->components.size(), false), placed(e->layers.size(), false);
    for (const std::wstring &id : order) {
        for (size_t i = 0; i < e->components.size(); ++i)
            if (!taken[i] && e->components[i].id == id) {
                places.push_back({false, i});
                taken[i] = true;
            }
        for (size_t l = 0; l < e->layers.size(); ++l)
            if (!placed[l] && e->layers[l].id == id) {
                places.push_back({true, 0});
                placed[l] = true;
            }
    }
    const bool named = std::find(placed.begin(), placed.end(), true) != placed.end();
    for (size_t l = 0; l < e->layers.size(); ++l) {
        if (placed[l] || (unsaid && !named)) continue;
        size_t at = 0;
        if (unsaid) {
            // Directly over the layer before it, the l-th in the stack by now: the layers fill their places in order.
            for (size_t p = 0, before = 0; before < l && p < places.size(); ++p)
                if (places[p].layer) at = p + 1, ++before;
        } else {
            for (size_t p = 0; p < places.size(); ++p)
                if (!places[p].layer && places[p].index < e->layers[l].over) at = p + 1;
        }
        places.insert(places.begin() + (ptrdiff_t)at, {true, 0});
    }
    for (size_t i = 0; i < e->components.size(); ++i)
        if (!taken[i]) places.push_back({false, i});
    if (unsaid && !named) {
        const size_t under = (size_t)std::count_if(e->layers.begin(), e->layers.end(), [](const Layer &l) { return l.over == 0; });
        places.insert(places.end(), e->layers.size() - under, {true, 0});
        places.insert(places.begin(), under, {true, 0});
    }
    std::vector<Instance> components;
    size_t l = 0;
    for (const Place &p : places) {
        if (p.layer) e->layers[l++].over = components.size();
        else components.push_back(std::move(e->components[p.index]));
    }
    e->components = std::move(components);
}

}  // namespace

Theme Edited(const Theme &theme, const ThemeOverrides &overrides, std::vector<std::wstring> *problems) {
    Theme e = theme;
    // A built-in component's values kept under the keys it had before it was written in format 2
    // are read under its keys now (Migrated), the theme's own and the person's apart, so the
    // person's still win.
    for (Instance &i : e.components) i.sets = Migrated(i.ref, i.sets);
    // The layers were cut out of the theme's own wallpaper: another has none.
    if (overrides.wallpaper && *overrides.wallpaper != e.wallpaper) e.layers.clear();
    if (overrides.wallpaper) e.wallpaper = *overrides.wallpaper;
    if (overrides.fit) e.fit = *overrides.fit;
    if (overrides.focus) e.focus = *overrides.focus;
    if (overrides.wake) e.wake = *overrides.wake;
    if (overrides.wakeSeconds) e.wakeSeconds = *overrides.wakeSeconds;
    if (overrides.brightness) e.brightness = *overrides.brightness;
    if (overrides.blur) e.blur = *overrides.blur;
    if (overrides.crossfade) e.crossfade = *overrides.crossfade;
    if (overrides.material) e.material = *overrides.material;
    if (overrides.music) {
        e.music = *overrides.music;
        e.musicNames.clear();
    }
    if (overrides.musicVolume) e.musicVolume = *overrides.musicVolume;
    if (overrides.musicCrossfade) e.musicCrossfade = *overrides.musicCrossfade;
    for (const auto &[id, o] : overrides.instances) {
        Instance *instance = nullptr;
        for (Instance &i : e.components)
            if (i.id == id) instance = &i;
        if (instance) {
            // Another component's sets were written for the one it replaces.
            if (o.ref && *o.ref != instance->ref) {
                instance->ref = *o.ref;
                instance->sets.clear();
            }
            if (o.visible) instance->visible = *o.visible;
            for (const auto &[key, value] : Migrated(instance->ref, o.values)) instance->sets[key] = value;
        } else if (!o.ref) {
            if (problems) problems->push_back(L"instance " + id + L" is not in the theme and is given no component -- ignored");
        } else if (theme.FindLayer(id)) {
            if (problems) problems->push_back(L"instance " + id + L" has the id of one of the theme's layers -- ignored");
        } else if (e.components.size() >= kMaxInstances) {
            if (problems) problems->push_back(L"instance " + id + L" would make more than " + std::to_wstring(kMaxInstances) + L" -- ignored");
        } else {
            e.components.push_back({id, *o.ref, o.visible.value_or(true), Migrated(*o.ref, o.values)});
        }
    }
    for (Instance &i : e.components) {
        if (e.material.empty()) i.sets.erase(skin::kThemeMaterial);
        else i.sets[skin::kThemeMaterial] = e.material;
    }
    const bool unsaid = !e.layers.empty() && e.layers.front().over == kOverUnsaid;
    if (unsaid) {
        const auto was = overrides.wallpaperValues.find(e.layersReplace);
        const bool off = was != overrides.wallpaperValues.end() && was->second == L"off";
        for (Layer &l : e.layers) l.over = off || l.behind ? 0 : e.components.size();
    }
    // The order the person has given them, from the bottom up.
    if (overrides.order) Arrange(*overrides.order, unsaid, &e);
    return e;
}

void TakePluginLayers(Theme *theme, const std::vector<std::wstring> &layers, size_t behind, const std::wstring &replaces) {
    theme->layers.clear();
    theme->layersReplace = replaces;
    for (size_t i = 0; i < layers.size(); ++i) {
        if (theme->Find(layers[i])) continue;
        Layer l;
        l.id = l.name = layers[i];
        l.behind = i < behind;
        l.over = kOverUnsaid;
        l.plugins = true;
        theme->layers.push_back(std::move(l));
    }
}

bool MoveRange(const Theme &theme, const std::wstring &id, size_t *lowest, size_t *highest) {
    const std::vector<std::wstring> stack = theme.Stack();
    const auto found = std::find(stack.begin(), stack.end(), id);
    if (found == stack.end()) return false;
    size_t low = 0, high = stack.size() - 1;
    if (theme.FindLayer(id)) {
        // Up to its neighbours among the layers.
        const size_t at = (size_t)(found - stack.begin());
        for (size_t i = 0; i < at; ++i)
            if (theme.FindLayer(stack[i])) low = i + 1;
        for (size_t i = stack.size() - 1; i > at; --i)
            if (theme.FindLayer(stack[i])) high = i - 1;
    }
    *lowest = low;
    *highest = high;
    return true;
}

std::vector<std::wstring> Moved(const Theme &theme, const std::wstring &id, size_t to) {
    size_t lowest = 0, highest = 0;
    if (!MoveRange(theme, id, &lowest, &highest)) return {};
    std::vector<std::wstring> stack = theme.Stack();
    stack.erase(std::find(stack.begin(), stack.end(), id));
    stack.insert(stack.begin() + (ptrdiff_t)std::clamp(to, lowest, highest), id);
    return stack;
}

std::string Normalize(const Theme &theme) {
    if (!theme.layers.empty() && theme.layers.front().plugins) {
        Theme written = theme;
        written.layers.clear();
        return Normalize(written);
    }
    xml::Element root;
    root.name = L"theme";
    // A theme with music, a focal point, a crossfade other than the default or more than 8 components says format 2, one without 1,
    // which AnimeLogon before them reads too.
    // A crossfade counts where it is not the default, a cut included.
    const bool music = theme.music != kMusicVideo || theme.musicVolume != 1.0f || theme.musicCrossfade != kCrossfadeDefault;
    // So does one with any component 1.0 does not take: a format 2 component, a built-in component it
    // did not have, or a key it does not know, as 1.1's built-in components' own keys are.
    const bool format2 = !std::all_of(theme.components.begin(), theme.components.end(), Is10Instance);
    // So does a focal point other than the middle.
    const bool focused = FocusText(theme.focus) != FocusText(Focus{});
    // And a web wallpaper, which no version before it shows.
    const bool web = theme.wallpaper == L"wallpaper.alweb";
    // And a greeting of its own, as music.
    const bool greeting = theme.greeting.declared && !theme.greeting.sounds.empty();
    // And a credit, which no version before it reads.
    const bool credit = !theme.credit.Empty();
    const bool second = credit || music || greeting || focused || theme.crossfade != kCrossfadeDefault || format2 || web ||
                        theme.components.size() > kMaxFormat1Instances;
    // Layers, and what 1.3 added to a component's panel, say format 3, which the versions before 1.3 answer
    // by asking for a newer AnimeLogon.
    const bool third = !theme.layers.empty() || std::any_of(theme.components.begin(), theme.components.end(), [](const Instance &i) {
        return std::any_of(i.sets.begin(), i.sets.end(), [](const auto &set) { return Is13SetKey(set.first); });
    });
    // And what its plates are made of says format 4, which 1.3 answers the same way.
    const bool fourth = !theme.material.empty();
    // And HDR content for a wallpaper in a package says format 5, which 1.4 answers the same way.
    const bool fifth = theme.wallpaper == kHdrStillWallpaper || theme.wallpaper == kHdrVideoWallpaper;
    // And a component's panel pinned to its anchor says format 6, which 1.5.1 answers the same way.
    const bool sixth = std::any_of(theme.components.begin(), theme.components.end(), [](const Instance &i) {
        return std::any_of(i.sets.begin(), i.sets.end(), [](const auto &set) { return IsPinKey(set.first); });
    });
    root.attributes = {{L"format", sixth ? L"6" : fifth ? L"5" : fourth ? L"4" : third ? L"3" : second ? L"2" : L"1"}, {L"name", theme.name}};
    if (!theme.author.empty()) root.attributes.emplace_back(L"author", theme.author);
    if (credit) {
        xml::Element c;
        c.name = L"credit";
        if (!theme.credit.name.empty()) c.attributes.emplace_back(L"name", theme.credit.name);
        if (!theme.credit.workshop.empty()) c.attributes.emplace_back(L"workshop", theme.credit.workshop);
        root.children.push_back(std::move(c));
    }
    xml::Element wallpaper;
    wallpaper.name = L"wallpaper";
    wallpaper.attributes = {{L"ref", theme.wallpaper}, {L"fit", ToString(theme.fit)}};
    if (focused) wallpaper.attributes.emplace_back(L"focus", FocusText(theme.focus));
    // Like <wake>, only when it is not the default.
    if (theme.brightness != kBrightness) wallpaper.attributes.emplace_back(L"brightness", Format(L"%g", theme.brightness));
    if (theme.blur > 0.0f) wallpaper.attributes.emplace_back(L"blur", Format(L"%g", theme.blur));
    if (theme.crossfade != kCrossfadeDefault) wallpaper.attributes.emplace_back(L"crossfade", Format(L"%g", theme.crossfade));
    root.children.push_back(std::move(wallpaper));
    // Written only when it is not the default, so a theme that never set it stays as it was.
    if (theme.wake != WakeStyle::Fade || theme.wakeSeconds != kWakeSeconds) {
        xml::Element wake;
        wake.name = L"wake";
        if (theme.wake != WakeStyle::Fade) wake.attributes.emplace_back(L"style", ToString(theme.wake));
        if (theme.wakeSeconds != kWakeSeconds) wake.attributes.emplace_back(L"duration", Format(L"%g", theme.wakeSeconds));
        root.children.push_back(std::move(wake));
    }
    if (music) {
        xml::Element m;
        m.name = L"music";
        // "video", "none" or one file without a name is a ref, as AnimeLogon before several tracks
        // reads it; several, a named one or one of several package files, <sound>s.
        const std::vector<std::wstring> tracks = MusicTracks(theme.music);
        const bool named = std::any_of(theme.musicNames.begin(), theme.musicNames.end(), [](const std::wstring &n) { return !n.empty(); });
        if (tracks.size() > 1 || named || (tracks.size() == 1 && IsPackageTrackRef(tracks.front()))) {
            for (size_t i = 0; i < tracks.size(); ++i) {
                xml::Element sound;
                sound.name = L"sound";
                sound.attributes = {{L"ref", tracks[i]}};
                if (i < theme.musicNames.size() && !theme.musicNames[i].empty()) sound.attributes.emplace_back(L"name", theme.musicNames[i]);
                m.children.push_back(std::move(sound));
            }
        } else {
            m.attributes = {{L"ref", theme.music}};
        }
        if (theme.musicVolume != 1.0f && theme.music != kMusicNone)
            m.attributes.emplace_back(L"volume", Format(L"%g", theme.musicVolume));
        if (theme.musicCrossfade != kCrossfadeDefault && theme.music != kMusicNone)
            m.attributes.emplace_back(L"crossfade", Format(L"%g", theme.musicCrossfade));
        root.children.push_back(std::move(m));
    }
    if (fourth) {
        xml::Element m;
        m.name = L"material";
        m.attributes = {{L"ref", theme.material}};
        root.children.push_back(std::move(m));
    }
    if (greeting) {
        xml::Element g;
        g.name = L"greeting";
        if (!theme.greeting.on) g.attributes.emplace_back(L"on", L"false");
        if (theme.greeting.volume != 1.0f) g.attributes.emplace_back(L"volume", Format(L"%g", theme.greeting.volume));
        for (const GreetingSound &s : theme.greeting.sounds) {
            xml::Element sound;
            sound.name = L"sound";
            sound.attributes = {{L"ref", s.ref}};
            if (!s.name.empty()) sound.attributes.emplace_back(L"name", s.name);
            g.children.push_back(std::move(sound));
        }
        root.children.push_back(std::move(g));
    }
    // The stack, from the bottom up: the layers among the components.
    size_t nextLayer = 0;
    auto layersUnder = [&](size_t components) {
        for (; nextLayer < theme.layers.size() && (theme.layers[nextLayer].over <= components || components == theme.components.size());
             ++nextLayer) {
            const Layer &l = theme.layers[nextLayer];
            xml::Element layer;
            layer.name = L"layer";
            layer.attributes = {{L"id", l.id}, {L"name", l.name}};
            if (!l.OfScene()) layer.attributes.emplace_back(L"shape", l.shape);
            if (l.own) layer.attributes.emplace_back(L"own", L"true");
            root.children.push_back(std::move(layer));
        }
    };
    for (size_t n = 0; n < theme.components.size(); ++n) {
        layersUnder(n);
        const Instance &i = theme.components[n];
        xml::Element c;
        c.name = L"component";
        c.attributes = {{L"id", i.id}, {L"ref", i.ref}};
        if (!i.visible) c.attributes.emplace_back(L"visible", L"false");
        for (const auto &[key, value] : i.sets) {
            if (key == skin::kThemeMaterial) continue;
            xml::Element set;
            set.name = L"set";
            set.attributes = {{L"key", key}, {L"value", value}};
            c.children.push_back(std::move(set));
        }
        root.children.push_back(std::move(c));
    }
    layersUnder(theme.components.size());
    return xml::Write(root);
}

bool Parse(std::string_view utf8, Form form, Theme *theme, std::wstring *error, bool *newer) {
    if (newer) *newer = false;
    xml::Element root;
    if (!xml::Parse(utf8, &root, error, ThemeLimits())) return false;
    Theme parsed;
    Checker checker(form, &parsed);
    if (!checker.Run(root)) {
        if (error) *error = checker.error();
        if (newer) *newer = checker.newer();
        return false;
    }
    // Written out again it must still fit, or it could be stored but never read back.
    if (Normalize(parsed).size() > kMaxBytes) return Failed(error, L"the theme is too large once normalised");
    *theme = std::move(parsed);
    return true;
}

std::string DefaultText() {
    return R"(<?xml version="1.0" encoding="utf-8"?>
<!-- The theme that comes with AnimeLogon: the bundled wallpaper (kBundledWallpaper) and the clock.
     The wallpaper is a light lavender, where the clock's dark shade reads as a grey smudge: it is
     off here, and a soft deep-indigo shadow lifts the white strokes instead, which still reads on
     the dark built-in gradient shown when the bundled wallpaper is missing. -->
<theme format="2" name="默认" author="AnimeLogon">
  <wallpaper ref="0000000000000001" fit="fill"/>
  <component id="clock" ref="clock">
    <set key="shade" value="off"/>
    <set key="shadow.opacity" value="0.5"/>
    <set key="shadow.color" value="#34285F"/>
    <set key="shadow.blur" value="0.09"/>
    <set key="shadow.y" value="0.02"/>
  </component>
</theme>
)";
}

const Theme &Default() {
    static const Theme theme = [] {
        Theme t;
        Parse(DefaultText(), Form::Installed, &t, nullptr);
        return t;
    }();
    return theme;
}

}  // namespace animelogon::theme

namespace animelogon {
namespace {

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

}  // namespace

bool IsThemeId(const std::wstring &id) { return id == kDefaultTheme || IsHexId(id); }

std::wstring NewThemeId() { return RandomHex(8); }

std::wstring ThemesDir() { return library::Dir() + L"\\themes"; }
std::wstring ThemeDir(const std::wstring &id) { return ThemesDir() + L"\\" + id; }
std::wstring ThemeFilePath(const std::wstring &id) { return ThemeDir(id) + L"\\theme.xml"; }

bool ThemeExists(const std::wstring &id) { return id == kDefaultTheme || (IsHexId(id) && IsDirectory(ThemeDir(id))); }

bool LoadTheme(const std::wstring &id, theme::Theme *theme, std::wstring *why) {
    if (id == kDefaultTheme) {
        *theme = theme::Default();
        return true;
    }
    std::wstring reason;
    std::vector<uint8_t> bytes;
    theme::Theme parsed;
    const std::wstring path = ThemeFilePath(id);
    if (!IsHexId(id)) reason = L"not a theme id";
    else if (!secure::IsTrusted(path, &reason)) reason = L"theme.xml " + reason;
    else if (!secure::ReadFileBytes(path, &bytes, theme::kMaxBytes)) reason = L"theme.xml could not be read";
    else if (!theme::Parse(std::string_view((const char *)bytes.data(), bytes.size()), theme::Form::Installed, &parsed,
                           &reason))
        reason = L"theme.xml " + reason;
    else {
        *theme = std::move(parsed);
        return true;
    }
    if (why) *why = reason;
    return false;
}

std::vector<ThemeEntry> ListThemes() {
    std::vector<ThemeEntry> out;
    const theme::Theme &d = theme::Default();
    out.push_back({kDefaultTheme, d.name, d.author, true});
    WIN32_FIND_DATAW fd;
    HANDLE find = FindFirstFileW((ThemesDir() + L"\\*").c_str(), &fd);
    if (find == INVALID_HANDLE_VALUE) return out;
    do {
        const std::wstring id = fd.cFileName;
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
            !IsHexId(id))
            continue;
        theme::Theme t;
        if (LoadTheme(id, &t)) out.push_back({id, t.name, t.author, false});
    } while (FindNextFileW(find, &fd));
    FindClose(find);
    return out;
}

}  // namespace animelogon
