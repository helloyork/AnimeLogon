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
#include "animelogon/hdrstill.h"
#include "animelogon/image.h"
#include "animelogon/log.h"
#include "animelogon/secure.h"
#include "animelogon/skin.h"
#include "animelogon/text.h"
#include "animelogon/theme.h"
#include "animelogon/wallpaper.h"
#include "animelogon/websettings.h"
#include "animelogon/scenegraph.h"

#include "fonts.h"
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

// A video wallpaper's MP4: video.mp4 -- or an HDR video's hdr.mp4 -- as it is when it has no sound, else a new
// one in `workDir` that carries the sound too.
bool VideoOf(const WallpaperInfo &w, const std::wstring &workDir, std::wstring *file, std::wstring *error) {
    const bool hdr = HdrVideoOf(w) != HdrTransfer::None;
    const std::wstring &video = hdr ? w.hdrVideoPath : w.videoPath;
    if (!w.hasAudio || w.audioPath.empty()) return *file = video, true;
    const std::wstring mp4 = workDir + (hdr ? L"\\wallpaper.hdr.mp4" : L"\\wallpaper.mp4");
    std::wstring why;
    switch (remux::WithSound(video, w.audioPath, mp4, &why)) {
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

bool ComponentParts(const skin::Skin &component, std::vector<package::Item> *items, std::wstring *why) {
    items->clear();
    std::vector<std::wstring> names;
    if (!component.format2 || component.folder.empty() || !Format2Files(component.folder, &names, package::kMaxComponentEntries - 1))
        return *why = L"its files cannot be listed", false;
    std::vector<uint8_t> alcBytes;
    if (!secure::ReadFileBytes(component.folder + L"\\component.alc", &alcBytes, alc::kMaxBytes)) return *why = L"component.alc cannot be read", false;
    items->push_back({"component.alc", component.folder + L"\\component.alc", {}});
    // An import refuses an .alcomp without it.
    items->push_back({"manifest.json", L"", Bytes(alc::PackageManifest(*component.format2, std::string_view((const char *)alcBytes.data(), alcBytes.size())))});
    for (const std::wstring &name : names) {
        std::wstring native = name;
        std::replace(native.begin(), native.end(), L'/', L'\\');
        items->push_back({ToUtf8(name), component.folder + L"\\" + native, {}});
    }
    return true;
}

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
            // A format 2 component goes in as its own archive.
            const std::wstring file = L"components/" + i.ref + L".alcomp";
            std::vector<package::Item> parts;
            package::Item packed{ToUtf8(file), L"", {}};
            if (!ComponentParts(c, &parts, &why) || !package::WriteToMemory(parts, &packed.bytes, &why))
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
            wallpaper.file = workDir+L"\\wallpaper.alscene";
            if (!package::Write(sceneItems,wallpaper.file,&why)) return Fail(error,animelogon::i18n::Tr("export.error.scene_pack"),why);
        } else if (w.kind == WallpaperKind::Video) {
            // An HDR video goes as its hdr.mp4 (with its sound), the package then of format 5; never what this machine
            // made beside it (still.bmp, fallback.mp4), which the importing machine makes for itself.
            wallpaperFile = HdrVideoOf(w) != HdrTransfer::None ? theme::kHdrVideoWallpaper : L"wallpaper.mp4";
            if (!VideoOf(w, workDir, &wallpaper.file, error)) return false;
        } else if (!w.hdr.empty()) {
            // An HDR still goes as its light, which the importer keeps as it came: the package says format 5.
            wallpaperFile = theme::kHdrStillWallpaper;
            std::vector<uint8_t> dds;
            if (!secure::ReadFileBytes(w.hdrPath, &dds, hdrstill::kHeaderBytes + (size_t)bitmap::kMaxLongSide * bitmap::kMaxShortSide * 4) ||
                !image::EncodeHdrJxr(dds.data(), dds.size(), &wallpaper.bytes, &why))
                return Fail(error, animelogon::i18n::Tr("export.error.picture"), L"wallpaper " + t.wallpaper + L": " + (why.empty() ? L"image.dds cannot be read" : why));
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
    if (!takesLayers || (!t.layers.empty() && t.layers.front().OfScene() && wallpaperFile != L"wallpaper.alscene")) t.layers.clear();
    for (auto l = t.layers.begin(); l != t.layers.end();) {
        if (!l->OfScene() && !shapeFiles.count(l->shape)) {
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

std::vector<files::File> FontsOf(const std::wstring &themeId, const Settings &settings, const ThemeStore &store) {
    std::vector<files::File> used;
    theme::Theme own;
    std::wstring why;
    if (!store.LoadTheme(themeId, &own, &why)) return used;
    std::set<std::wstring> seen;
    auto add = [&](const std::wstring &font) {
        files::File f;
        if (files::IsFileId(font) && seen.insert(font).second && store.LoadFont(font, &f, &why)) used.push_back(std::move(f));
    };
    for (const theme::Instance &i : theme::Edited(own, settings.OverridesFor(themeId)).components) {
        skin::Skin c;
        if (!store.LoadComponent(i.ref, &c, &why)) continue;
        for (const skin::Setting &s : c.settings)
            if (s.kind == skin::SettingKind::Font) add(skin::ValueOf(c, s, i.sets));
        if (c.format2) continue;
        for (const skin::Part &part : skin::Parts(c))
            for (const skin::Adjustment &a : part.adjustments)
                if (a.control == skin::Control::Font) add(skin::Effective(c, i.sets, a));
    }
    return used;
}

namespace {

// A font's name as the name of a file, without its extension. Characters a file name cannot have become
// underscores; those that show nothing or turn the direction of the text around, which would make it look
// like another name, go. A name Windows keeps for a device gets an underscore before it.
std::wstring FileNameOf(const std::wstring &font) {
    std::wstring name;
    for (wchar_t c : font) {
        if ((c >= 0x7F && c <= 0x9F) || c == 0xAD || c == 0x61C || (c >= 0x200B && c <= 0x200F) || (c >= 0x2028 && c <= 0x202E) ||
            (c >= 0x2060 && c <= 0x206F) || c == 0xFEFF)
            continue;
        name += c < 0x20 || wcschr(L"\\/:*?\"<>|", c) ? L'_' : c;
    }
    if (name.size() > 120) name.resize(name[119] >= 0xD800 && name[119] <= 0xDBFF ? 119 : 120);
    name = std::wstring(Trim(name));
    static constexpr const wchar_t *kDevices[] = {L"CON", L"PRN", L"AUX", L"NUL", L"CONIN$", L"CONOUT$"};
    const std::wstring base(Trim(name.substr(0, name.find(L'.'))));
    bool device = base.size() == 4 && (_wcsnicmp(base.c_str(), L"COM", 3) == 0 || _wcsnicmp(base.c_str(), L"LPT", 3) == 0) &&
                  wcschr(L"0123456789\u00B9\u00B2\u00B3", base[3]);
    for (const wchar_t *d : kDevices) device = device || _wcsicmp(base.c_str(), d) == 0;
    return device ? L"_" + name : name;
}

// `path` with " (n)" at its end from the second on.
std::wstring Numbered(const std::wstring &path, int n) { return n == 1 ? path : path + L" (" + std::to_wstring(n) + L")"; }
constexpr int kMostNumbered = 100;

bool IsThere(const std::wstring &path) { return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES; }

// The folder named `path`, or where a file has that name one numbered; added to `made` when it was not
// there. Empty when it cannot be made.
std::wstring FolderFor(const std::wstring &path, std::vector<std::wstring> *made) {
    for (int n = 1; n <= kMostNumbered; ++n) {
        const std::wstring dir = Numbered(path, n);
        if (CreateDirectoryW(dir.c_str(), nullptr)) return made->push_back(dir), dir;
        const DWORD error = GetLastError();
        const DWORD attributes = GetFileAttributesW(dir.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES) {
            ALOG(L"export: folder %s cannot be made (%lu)", dir.c_str(), error);
            return L"";
        }
        if (attributes & FILE_ATTRIBUTE_DIRECTORY) return dir;
    }
    return L"";
}

// `bytes` as the file `path` + `extension`, numbered where another file has that name; added to `made`
// unless the same file was there.
bool PutFile(const std::wstring &path, const std::wstring &extension, const std::vector<uint8_t> &bytes, std::vector<std::wstring> *made) {
    for (int n = 1; n <= kMostNumbered; ++n) {
        const std::wstring file = Numbered(path, n) + extension;
        const HANDLE h = CreateFileW(file.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE) {
            const DWORD error = GetLastError();
            if (!IsThere(file)) {
                ALOG(L"export: %s cannot be written (%lu)", file.c_str(), error);
                return false;
            }
            std::vector<uint8_t> there;
            if (secure::ReadFileBytes(file, &there, bytes.size()) && there == bytes) return true;
            continue;
        }
        DWORD wrote = 0;
        const bool ok = WriteFile(h, bytes.data(), (DWORD)bytes.size(), &wrote, nullptr) && wrote == bytes.size();
        const DWORD error = ok ? ERROR_SUCCESS : GetLastError();
        if (CloseHandle(h) && ok) return made->push_back(file), true;
        ALOG(L"export: %s cannot be written (%lu)", file.c_str(), error);
        DeleteFileW(file.c_str());
        return false;
    }
    return false;
}

}  // namespace

FontsCopied CopyFonts(const std::vector<files::File> &files, const std::wstring &package, const std::atomic<bool> &cancel) {
    FontsCopied copied;
    struct Font {
        const files::File *file;
        std::wstring name;
    };
    std::vector<Font> copies;
    std::vector<uint8_t> bytes;
    for (const files::File &f : files) {
        if (cancel) return copied;
        if (!secure::ReadFileBytes(f.path, &bytes, (size_t)files::kMaxFontBytes)) {
            ALOG(L"export: font %s cannot be read", f.id.c_str());
            copied.failed.push_back(f.family);
            continue;
        }
        const fonts::FileInfo info = fonts::Describe(bytes.data(), bytes.size());
        std::wstring name = info.family.empty() ? f.family : info.family;
        if (!info.style.empty()) name += L" " + info.style;
        copies.push_back({&f, name});
    }
    if (copies.empty()) return copied;

    // The package's folder, with its backslash, and its name without its extension.
    const size_t slash = package.find_last_of(L"\\/") + 1;
    std::wstring dir = package.substr(0, slash);
    const std::wstring stem = package.substr(slash, package.find_last_of(L'.') > slash ? package.find_last_of(L'.') - slash : std::wstring::npos);
    if (copies.size() > 1) {
        dir = FolderFor(dir + i18n::Tr("export.fonts_folder", {{L"name", stem}}), &copied.made);
        if (!dir.empty()) dir += L"\\";
    }
    for (const Font &f : copies) {
        if (cancel) return copied;
        const std::wstring name = FileNameOf(f.name);
        if (!dir.empty() && secure::ReadFileBytes(f.file->path, &bytes, (size_t)files::kMaxFontBytes) &&
            PutFile(dir + (name.empty() ? f.file->id : name), L"." + f.file->format, bytes, &copied.made))
            ++copied.count;
        else copied.failed.push_back(f.name);
    }
    // A folder nothing could be put into is not left there.
    if (!copied.count) {
        TakeBack(copied);
        copied.made.clear();
    }
    return copied;
}

void TakeBack(const FontsCopied &copied) {
    for (auto path = copied.made.rbegin(); path != copied.made.rend(); ++path)
        // A folder something else was put into since stays.
        if (!DeleteFileW(path->c_str())) RemoveDirectoryW(path->c_str());
}

}  // namespace exporter
