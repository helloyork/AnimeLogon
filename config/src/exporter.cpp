#include "exporter.h"
#include "animelogon/i18n.h"
#include <algorithm>

#include <windows.h>

#include <map>
#include <set>

#include "animelogon/alcmanifest.h"
#include "animelogon/bitmap.h"
#include "animelogon/components.h"
#include "animelogon/files.h"
#include "animelogon/greeting.h"
#include "animelogon/image.h"
#include "animelogon/log.h"
#include "animelogon/secure.h"
#include "animelogon/skin.h"
#include "animelogon/text.h"
#include "animelogon/theme.h"
#include "animelogon/wallpaper.h"
#include "animelogon/websettings.h"
#include "animelogon/scenegraph.h"

#include "remux.h"

using namespace animelogon;

namespace exporter {
namespace {

constexpr size_t kMaxBitmapBytes =
    bitmap::kHeaderBytes + (size_t)bitmap::kMaxLongSide * (size_t)bitmap::kMaxShortSide * 4;

bool Fail(std::wstring *error, const std::wstring &message, const std::wstring &detail = L"") {
    if (!detail.empty()) ALOG(L"export: %s", detail.c_str());
    if (error) *error = message;
    return false;
}

std::vector<uint8_t> Bytes(const std::string &text) { return std::vector<uint8_t>(text.begin(), text.end()); }

// An image wallpaper's pixels as a PNG.
bool PngOf(const WallpaperInfo &w, std::vector<uint8_t> *png, std::wstring *why) {
    std::vector<uint8_t> bmp;
    int width = 0, height = 0;
    if (!secure::ReadFileBytes(w.imagePath, &bmp, kMaxBitmapBytes)) return *why = L"image.bmp cannot be read", false;
    if (!bitmap::ReadSize(bmp.data(), bmp.size(), bmp.size(), &width, &height))
        return *why = L"image.bmp is not a canonical bitmap", false;
    return image::EncodePng(width, height, bmp.data() + bitmap::kHeaderBytes, bmp.size() - bitmap::kHeaderBytes, png, why);
}

// A video wallpaper's MP4: video.mp4 as it is when it has no sound, else a new one in `workDir`
// that carries the sound too.
bool VideoOf(const WallpaperInfo &w, const std::wstring &workDir, std::wstring *file, std::wstring *error) {
    if (!w.hasAudio || w.audioPath.empty()) return *file = w.videoPath, true;
    const std::wstring mp4 = workDir + L"\\wallpaper.mp4";
    std::wstring why;
    switch (remux::WithSound(w.videoPath, w.audioPath, mp4, &why)) {
    case remux::Status::Ok: return *file = mp4, true;
    case remux::Status::NoMediaFoundation:
        return Fail(error, animelogon::i18n::Tr("export.error.aac"),
                    L"wallpaper " + w.id + L": " + why);
    case remux::Status::TooLarge:
        return Fail(error, animelogon::i18n::Tr("export.error.too_large"), L"wallpaper " + w.id + L": " + why);
    default: return Fail(error, animelogon::i18n::Tr("export.error.audio"), L"wallpaper " + w.id + L": " + why);
    }
}

}  // namespace

bool Build(const std::wstring &themeId, const Settings &settings, const ThemeStore &store, const std::wstring &workDir,
           std::vector<package::Item> *items, std::wstring *error, bool fonts, bool pictures) {
    items->clear();
    theme::Theme own;
    std::wstring why;
    if (!store.LoadTheme(themeId, &own, &why)) return Fail(error, animelogon::i18n::Tr("export.error.theme"), L"theme " + themeId + L": " + why);
    theme::Theme t = theme::Edited(own, settings.OverridesFor(themeId));

    // Components: only the values each takes, and a file for each imported one. The pictures their
    // <picture> settings name, as PNGs when asked for and the library has them; otherwise those
    // settings go without a value.
    std::map<std::wstring, std::wstring> componentFiles;  // component id -> package file
    std::vector<package::Item> components, pictureItems;
    std::set<std::wstring> pictureIds;
    for (theme::Instance &i : t.components) {
        skin::Skin c;
        if (!store.LoadComponent(i.ref, &c, &why))
            return Fail(error, animelogon::i18n::Tr("export.error.component"), L"component " + i.ref + L": " + why);
        for (auto it = i.sets.begin(); it != i.sets.end();)
            it = skin::Accepts(c, it->first, it->second) ? std::next(it) : i.sets.erase(it);
        for (const skin::Setting &s : c.settings) {
            const auto it = i.sets.find(s.id);
            if (s.kind != skin::SettingKind::Picture || it == i.sets.end()) continue;
            const std::wstring id = it->second;
            data::Picture p;
            if (!files::IsFileId(id) || !pictures) {
                i.sets.erase(it);
                continue;
            }
            if (pictureIds.count(id)) continue;
            if (!store.LoadPicture(id, &p, &why)) {
                // A picture no longer there is not shown either: the setting goes without it.
                ALOG(L"export: theme %s: picture %s: %s -- left out", themeId.c_str(), id.c_str(), why.c_str());
                i.sets.erase(it);
                continue;
            }
            if (pictureItems.size() == package::kMaxPictures)
                return Fail(error, animelogon::i18n::Tr("export.error.pictures", {{L"n", std::to_wstring(package::kMaxPictures)}}),
                            L"theme " + themeId + L" names more pictures than a package holds");
            package::Item item{"pictures/" + ToUtf8(id) + ".png", L"", {}};
            if (!image::EncodePremultipliedPng(p.width, p.height, p.bgra->data(), p.bgra->size(), &item.bytes, &why))
                return Fail(error, animelogon::i18n::Tr("export.error.photo"), L"picture " + id + L": " + why);
            pictureIds.insert(id);
            pictureItems.push_back(std::move(item));
        }
        if (IsBuiltInComponent(i.ref) || componentFiles.count(i.ref)) continue;
        if (c.format2) {
            // A format 2 component goes in as its own archive: component.alc with its assets and
            // modules. The bitmaps decoded from the assets are made again when it is imported.
            const std::wstring file = L"components/" + i.ref + L".alcomp";
            std::vector<std::wstring> names;
            if (c.folder.empty() || !Format2Files(c.folder, &names, package::kMaxComponentEntries - 1))
                return Fail(error, animelogon::i18n::Tr("export.error.component"), L"component " + i.ref + L": its files cannot be listed");
            std::vector<package::Item> parts{{"component.alc", c.folder + L"\\component.alc", {}}};
            // What the component says of itself, as packing it writes it (an import refuses an
            // .alcomp without it).
            std::vector<uint8_t> alcBytes;
            if (!secure::ReadFileBytes(c.folder + L"\\component.alc", &alcBytes, alc::kMaxBytes))
                return Fail(error, animelogon::i18n::Tr("export.error.component"), L"component " + i.ref + L": component.alc cannot be read");
            const std::string manifest =
                alc::PackageManifest(*c.format2, std::string_view((const char *)alcBytes.data(), alcBytes.size()));
            parts.push_back({"manifest.json", L"", Bytes(manifest)});
            for (const std::wstring &name : names) {
                std::wstring native = name;
                std::replace(native.begin(), native.end(), L'/', L'\\');
                parts.push_back({ToUtf8(name), c.folder + L"\\" + native, {}});
            }
            package::Item packed{ToUtf8(file), L"", {}};
            if (!package::WriteToMemory(parts, &packed.bytes, &why))
                return Fail(error, animelogon::i18n::Tr("export.error.component"), L"component " + i.ref + L": " + why);
            componentFiles[i.ref] = file;
            components.push_back(std::move(packed));
            continue;
        }
        const std::wstring file = L"components/" + i.ref + L".xml";
        componentFiles[i.ref] = file;
        components.push_back({ToUtf8(file), L"", Bytes(skin::Normalize(c))});
    }

    // The wallpaper, unless it is built in or none.
    std::wstring wallpaperFile;
    package::Item wallpaper;
    bool takesLayers = false;
    if (IsWallpaperId(t.wallpaper)) {
        WallpaperInfo w;
        if (!store.LoadWallpaper(t.wallpaper, &w, &why))
            return Fail(error, animelogon::i18n::Tr("export.error.wallpaper"), L"wallpaper " + t.wallpaper + L": " + why);
        takesLayers = TakesLayers(w);
        if (w.kind == WallpaperKind::Web) {
            // Its own archive (package.h .alweb): its web.pak as it is, and its settings with the
            // theme's values as their defaults, as a scene is baked with them. One that cannot fit in
            // a package with its theme is refused before anything is copied.
            namespace ws = websettings;
            std::vector<uint8_t> xml;
            ws::Document stored;
            if (!secure::ReadFileBytes(w.webSettingsPath, &xml, ws::kMaxBytes) ||
                !ws::Parse(std::string_view((const char *)xml.data(), xml.size()), &stored, &why))
                return Fail(error, animelogon::i18n::Tr("export.error.wallpaper"), L"wallpaper " + t.wallpaper + L": settings.xml: " + why);
            if (w.webBytes + ws::kMaxBytes + (1u << 20) > package::kMaxArchiveBytes)
                return Fail(error, animelogon::i18n::Tr("export.error.web"),
                            L"wallpaper " + t.wallpaper + Format(L": web.pak is %llu bytes", (unsigned long long)w.webBytes));
            const std::string baked = ws::Write(ws::Baked(stored, settings.OverridesFor(themeId).wallpaperValues));
            wallpaperFile = L"wallpaper.alweb";
            wallpaper.file = workDir + L"\\wallpaper.alweb";
            if (!package::Write({{"web.pak", w.webPakPath, {}}, {"settings.xml", L"", Bytes(baked)}}, wallpaper.file, &why))
                return Fail(error, animelogon::i18n::Tr("export.error.wallpaper"), L"wallpaper " + t.wallpaper + L": " + why);
        } else if (w.kind == WallpaperKind::Scene && !w.sceneLegacy) {
            namespace sg = scenegraph;
            sg::Document stored, d; std::vector<uint8_t> xml;
            if (!secure::ReadFileBytes(w.scenePath,&xml,sg::kMaxTextBytes) ||
                !sg::Parse(std::string_view((const char *)xml.data(),xml.size()),sg::Mode::Stored,&stored,&why))
                return Fail(error,animelogon::i18n::Tr("export.error.scene"),why);
            if (!sg::Bake(stored,settings.OverridesFor(themeId).wallpaperValues,&d,&why))
                return Fail(error,animelogon::i18n::Tr("export.error.scene_limit"),why);
            // The library's file names and textures make a package as they are; shaders go as source
            // and are compiled again when the package is imported.
            const std::string text = sg::Write(d);
            sg::Document check;
            if (!sg::Parse(text,sg::Mode::Package,&check,&why)) return Fail(error,animelogon::i18n::Tr("export.error.scene"),why);
            std::vector<package::Item> sceneItems{{"scene.xml",L"",Bytes(text)}};
            const std::wstring dir = w.scenePath.substr(0,w.scenePath.find_last_of(L'\\'));
            for (const auto &a : d.assets)
                for (const auto &name : a.files) {
                    std::wstring path = dir+L"\\"+name; std::replace(path.begin(),path.end(),L'/',L'\\');
                    if (a.kind == sg::AssetKind::Video && !VideoOf(w,workDir,&path,error)) return false;
                    sceneItems.push_back({ToUtf8(name),path,{}});
                }
            wallpaperFile = L"wallpaper.alscene";
            if (!package::WriteToMemory(sceneItems,&wallpaper.bytes,&why)) return Fail(error,animelogon::i18n::Tr("export.error.scene_pack"),why);
        } else if (w.kind == WallpaperKind::Video) {
            wallpaperFile = L"wallpaper.mp4";
            if (!VideoOf(w, workDir, &wallpaper.file, error)) return false;
        } else {
            wallpaperFile = L"wallpaper.png";
            if (!PngOf(w, &wallpaper.bytes, &why))
                return Fail(error, animelogon::i18n::Tr("export.error.picture"), L"wallpaper " + t.wallpaper + L": " + why);
        }
        wallpaper.name = ToUtf8(wallpaperFile);
    }

    // The layers, each shape once.
    std::map<std::wstring, std::wstring> shapeFiles;  // library file -> package file
    std::vector<package::Item> shapeItems;
    if (!takesLayers) t.layers.clear();
    for (auto l = t.layers.begin(); l != t.layers.end();) {
        if (!shapeFiles.count(l->shape)) {
            files::File f;
            files::Shape shape;
            if (!store.LoadShape(l->shape, &f, &why) || !files::ReadShape(f.path, &shape, &why)) {
                // One that is no longer there covers nothing on the lock screen either.
                ALOG(L"export: theme %s: layer %s: %s -- left out", themeId.c_str(), l->id.c_str(), why.c_str());
                l = t.layers.erase(l);
                continue;
            }
            const std::wstring file = L"layers/" + std::to_wstring(shapeItems.size() + 1) + L".png";
            package::Item item{ToUtf8(file), L"", {}};
            if (!image::EncodeShapePng(shape, &item.bytes, &why))
                return Fail(error, animelogon::i18n::Tr("export.error.failed"), L"layer " + l->id + L": " + why);
            shapeFiles[l->shape] = file;
            shapeItems.push_back(std::move(item));
        }
        ++l;
    }

    // The music, when it is files of the library: the person's own, or the ones the theme came with.
    // One goes as music.m4a, which every AnimeLogon with music reads; several as music/<n>.m4a, each
    // named as the library shows it.
    std::map<std::wstring, std::wstring> musicFiles;  // library file -> package file
    std::vector<std::wstring> musicNames;
    std::vector<package::Item> musicItems;
    if (t.music != kMusicVideo && t.music != kMusicNone) {
        std::vector<files::File> kept;
        for (const std::wstring &id : MusicFiles(t.music)) {
            files::File f;
            // A file no longer there is not played either (music.h): the theme goes without it.
            if (store.LoadSound(id, &f, &why)) kept.push_back(f);
            else ALOG(L"export: theme %s: music %s: %s -- left out", themeId.c_str(), id.c_str(), why.c_str());
        }
        std::vector<std::wstring> ids;
        for (size_t n = 0; n < kept.size(); ++n) {
            const files::File &f = kept[n];
            const std::wstring file = kept.size() == 1 ? L"music.m4a" : L"music/" + std::to_wstring(n + 1) + L".m4a";
            package::Item item;
            item.name = ToUtf8(file);
            item.file = workDir + L"\\music-" + std::to_wstring(n + 1) + L".m4a";
            switch (remux::SoundOnly(f.path, item.file, &why)) {
            case remux::Status::Ok: break;
            case remux::Status::NoMediaFoundation:
                return Fail(error, animelogon::i18n::Tr("export.error.aac"), L"music " + f.id + L": " + why);
            default: return Fail(error, animelogon::i18n::Tr("export.error.audio"), L"music " + f.id + L": " + why);
            }
            std::wstring name = f.name.substr(0, theme::kMaxGreetingName);
            name.erase(std::remove_if(name.begin(), name.end(), [](wchar_t c) { return c < 0x20 || c == 0x7F; }), name.end());
            musicFiles[f.id] = file;
            musicNames.push_back(name);
            ids.push_back(f.id);
            musicItems.push_back(std::move(item));
        }
        t.music = ids.empty() ? std::wstring(kMusicVideo) : MusicRefOf(ids);
    }

    // The greeting as the theme page shows it: settings.ini's choices over the theme's own and its
    // scene's, on or off, with its sounds. Each sound goes in as the WAV the library (or the scene)
    // keeps, so that importing the package keeps the same file; one longer than a greeting's sound may
    // be, which only a hand-written settings.ini names, is left out, as is a greeting left with no sound.
    std::vector<package::Item> greetingItems;
    t.greeting = {};
    if (const greeting::Greeting g = greeting::ForTheme(settings, themeId, store); !g.sounds.empty()) {
        theme::Greeting packed;
        packed.declared = true;
        packed.on = g.on;
        packed.volume = g.volume;
        for (const greeting::Sound &s : g.sounds) {
            if (s.seconds > scenegraph::kMaxSoundSeconds + 0.001 || s.path.empty()) {
                ALOG(L"export: theme %s: greeting sound %s (%.1f s): longer than a greeting's -- left out", themeId.c_str(), s.ref.c_str(),
                     s.seconds);
                continue;
            }
            const std::wstring file = L"greeting/" + std::to_wstring(packed.sounds.size() + 1) + L".wav";
            std::wstring name = s.label.substr(0, theme::kMaxGreetingName);
            name.erase(std::remove_if(name.begin(), name.end(), [](wchar_t c) { return c < 0x20 || c == 0x7F; }), name.end());
            packed.sounds.push_back({file, name});
            greetingItems.push_back({ToUtf8(file), s.path, {}});
        }
        if (!packed.sounds.empty()) t.greeting = std::move(packed);
    }

    // The font files the components' values name, when asked for, each once; one the library does
    // not have stays out, and its value still names it.
    std::vector<package::Item> fontItems;
    if (fonts) {
        std::set<std::wstring> seen;
        for (const theme::Instance &i : t.components)
            for (const auto &[key, value] : i.sets) {
                files::File f;
                if (!files::IsFileId(value) || pictureIds.count(value) || !seen.insert(value).second) continue;
                if (!store.LoadFont(value, &f, &why)) {
                    ALOG(L"export: theme %s: font %s: %s -- left out", themeId.c_str(), value.c_str(), why.c_str());
                    continue;
                }
                if (fontItems.size() == package::kMaxFonts)
                    return Fail(error, animelogon::i18n::Tr("export.error.fonts", {{L"n", std::to_wstring(package::kMaxFonts)}}),
                                L"theme " + themeId + L" uses more font files than a package holds");
                fontItems.push_back({"fonts/" + ToUtf8(f.id) + "." + ToUtf8(f.format), f.path, {}});
            }
    }

    if (!theme::ToPackage(&t, wallpaperFile, componentFiles, &why, musicFiles, shapeFiles))
        return Fail(error, animelogon::i18n::Tr("export.error.failed"), L"theme " + themeId + L": " + why);
    if (musicItems.size() > 1) t.musicNames = std::move(musicNames);
    // With the overrides baked in the theme may have grown past what a theme.xml may hold.
    const std::string text = theme::Normalize(t);
    theme::Theme check;
    if (!theme::Parse(text, theme::Form::Package, &check, &why))
        return Fail(error, animelogon::i18n::Tr("export.error.too_many"), L"theme " + themeId + L": " + why);

    items->push_back({"theme.xml", L"", Bytes(text)});
    if (!wallpaper.name.empty()) items->push_back(std::move(wallpaper));
    for (package::Item &c : components) items->push_back(std::move(c));
    for (package::Item &m : musicItems) items->push_back(std::move(m));
    for (package::Item &f : fontItems) items->push_back(std::move(f));
    for (package::Item &p : pictureItems) items->push_back(std::move(p));
    for (package::Item &g : greetingItems) items->push_back(std::move(g));
    for (package::Item &s : shapeItems) items->push_back(std::move(s));
    return true;
}

std::wstring NewWorkDir() {
    wchar_t temp[MAX_PATH + 1];
    const DWORD n = GetTempPathW(ARRAYSIZE(temp), temp);
    if (!n || n >= ARRAYSIZE(temp)) return L"";
    for (int attempt = 0; attempt < 8; ++attempt) {
        const std::wstring dir = std::wstring(temp) + L"AnimeLogon-export-" + RandomHex(6);
        if (CreateDirectoryW(dir.c_str(), nullptr)) return dir;
    }
    return L"";
}

bool Export(const std::wstring &themeId, const Settings &settings, const std::wstring &path, std::wstring *error, bool pictures) {
    static const std::atomic<bool> never{false};
    return Export(themeId, settings, DiskStore(), path, error, pictures, never);
}

bool Export(const std::wstring &themeId, const Settings &settings, const ThemeStore &store, const std::wstring &path,
            std::wstring *error, bool pictures, const std::atomic<bool> &cancel) {
    // Where a video with its sound is put together; gone once the archive is written.
    const std::wstring work = NewWorkDir();
    if (work.empty()) return Fail(error, animelogon::i18n::Tr("error.temp_dir"), L"no directory under %TEMP%");
    std::vector<package::Item> items;
    std::wstring why;
    bool ok = Build(themeId, settings, store, work, &items, error, false, pictures);
    // Gathering the files (a video's sound encoded into it) is what takes long: a cancel stops here.
    if (ok && cancel) ok = false;
    else if (ok && !package::Write(items, path, &why)) ok = Fail(error, animelogon::i18n::Tr("export.error.write", {{L"path", path}}), why);
    secure::RemoveTree(work);
    return ok;
}

}  // namespace exporter
