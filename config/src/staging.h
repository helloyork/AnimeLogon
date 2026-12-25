// The settings app's importer, run as the signed-in user: turns what the person brings in into
// what the elevated helper installs, staged in an import directory in the layouts store.h lists.
// What the person picked is decoded here: videos with Media Foundation, pictures with WIC, theme
// packages and other archives. The elevated helper still reads what is staged, as if it were hostile
// (store.h): it parses the text it keeps (XML, ini, a component's alc) and checks the structure of
// the other files it keeps itself (MP4, WAV, bitmaps, scene textures, web.pak, plugin archives); and
// it hands two kinds of outside bytes to Windows: a font file to DirectWrite, for its family
// (fonts.h), as the logon screen hands the same file to it as SYSTEM, and a plugin's still picture to
// WIC (store.h --commit-plugin).
#pragma once

#include <atomic>
#include <functional>
#include <string>
#include <vector>

#include "animelogon/image.h"
#include "animelogon/theme.h"

#include "format2limits.h"

// animelogon/skinpreview.h: not included here, as what it brings in defines `small`.
namespace animelogon {
struct Picture;
}

namespace staging {

struct Result {
    bool ok = false;
    std::wstring error;  // one sentence for the person
    std::wstring name;   // the theme's or component's name, for the message after the import
    // A plugin's (Plugin): its id, which is its wallpaper's, its version, and who it says made it
    // (empty when it does not say); and whether AnimeLogon's maintainer vouches for it (plugin.h
    // Vouched). A program that carries a signature stages no other.
    std::wstring plugin, version, author;
    bool vouched = false;
    // Something the person should know about what was staged, which did not stop it: one sentence,
    // or empty.
    std::wstring warning;
};

using Progress = std::function<void(double)>;

// What `work` gives, or, when there is not the memory to finish it or to start a thread for it, a result that says so: what a file decodes to is
// its author's to choose, and an import that has no room for it is one that failed, not the end of the program. What
// it staged until then is the caller's to remove with the import directory, as after any other failure.
Result Guarded(const std::function<Result()> &work);

// Who made what is brought in and where it comes from, when that is known: for a Wallpaper Engine
// wallpaper from the Steam Workshop, its author's name there, its title and its item id. The theme
// staged takes them as its `author` and <credit> (theme.h), made to fit: each on one line, cut to its
// length, and an id that is not one left out. Empty parts are left out.
struct Origin {
    std::wstring author;
    animelogon::theme::Credit credit;
};
// `origin`, made to fit, given to `theme`.
void Credit(const Origin &origin, animelogon::theme::Theme *theme);

// Whether the importer takes scene wallpapers: .alscene files, and theme packages whose wallpaper
// is a scene. While this is false both are turned away with a message, the settings app neither lists
// scenes among what it imports nor shows the settings only they use, and a theme with one is not
// published to the Workshop. Scenes installed before stay, still play and still export; the scene code
// is built and tested as before.
inline constexpr bool kTakesScenes = true;

// Whether the importer takes web wallpapers (webimport.h): Wallpaper Engine's of type "web", folders
// with a page, and theme packages whose wallpaper is one. While this is false all of them are turned
// away with a message, and the settings app counts Wallpaper Engine's web wallpapers among those it
// cannot import. The web wallpaper code is built and tested as before (WebForTests).
inline constexpr bool kTakesWeb = true;

// A new, empty import directory, %LOCALAPPDATA%\AnimeLogon\import\<12 hex digits>, by its real
// path (junctions on the way followed); empty if it cannot be made. `onInstallDrive`, for a web
// wallpaper, which may be as large as webpak::kMaxBytes: <drive>:\AnimeLogon\Import\<12 hex digits>
// instead when the library is on a drive of its own (library::Elsewhere) and the installer made that
// Import\ there, where each user may make folders that only they can open; otherwise the same as
// without it.
std::wstring NewImportDir(bool onInstallDrive = false);

// From now on, videos are converted in a child process of this program at below-normal priority
// (transcode::RunApart), so that an import does not take the machine from the person: the settings
// app's way. Otherwise, as tools and tests do, they are converted on the calling thread.
void ConvertVideosApart();

// Whether `path` is taken for a picture rather than a video, by its extension.
bool LooksLikePicture(const std::wstring &path);

// The pictures a wallpaper's colours are chosen by (render autocolor.h): an image wallpaper's
// pixels, or a few frames of a video -- its first, and a third and two thirds of the way through, so
// that one that fades in from black is not judged by its first frame alone. At most 960 pixels wide,
// which is plenty to measure by. Empty when the file cannot be read. Needs COM.
std::vector<animelogon::Picture> WallpaperFrames(const std::wstring &imageOrVideo, bool video);

// A video or a picture as a new theme, staged for --commit-package: the wallpaper normalised
// into dir\wallpaper\ (a video transcoded, a picture decoded to image.bmp, or one brighter than SDR
// white to image.dds and still.bmp, hdrstill.h; a HEIF or AVIF picture that says it is HDR but that
// Windows decodes only as SDR comes in as SDR with a warning), and a theme.xml
// that places it and the clock, named `name` (cut to a theme name's length) or, without one,
// after the file. The clock starts with colours, a shadow and a shade chosen for what of the
// wallpaper lies under it on the primary display (autocolor.h). `origin` gives the theme its author
// and credit. Videos need COM on the calling thread.
Result Media(const std::wstring &source, const std::wstring &dir, const std::atomic<bool> &cancel,
             const Progress &progress, const std::wstring &name = L"", const Origin &origin = {});

// A picture already decoded (BGRA, opaque, no larger than image::FitSize leaves one) as a new theme, as
// Media stages a picture: named `name`, or without one after `source`, the file it came from.
Result MediaOf(const animelogon::image::Picture &picture, const std::wstring &source, const std::wstring &dir, const std::wstring &name = L"");

// A video or a picture as a wallpaper alone, staged for --commit-wallpaper: normalised as Media
// does, into dir itself, and named as Media names it.
Result Wallpaper(const std::wstring &source, const std::wstring &dir, const std::atomic<bool> &cancel,
                 const Progress &progress, const std::wstring &name = L"");

// An .altheme, staged for --commit-package. The archive must pass package::Reader; its
// theme.xml must parse; the wallpaper file it carries must be the one theme.xml names (or none
// when theme.xml names a built-in wallpaper or none), its component files exactly those theme.xml
// names, its music file the one theme.xml names, if any, its greeting sound files exactly those
// theme.xml's <greeting> names, and each font file one a value of theme.xml's components names.
// Components are written normalised, the wallpaper goes through the same normalisation as Media, the
// music is decoded into dir\music\ as Sound does it (at most files::kMaxSoundSeconds), each greeting
// sound into dir\greeting\<n>\ likewise (at most scenegraph::kMaxSoundSeconds, n counting theme.xml's
// <sound>s from 1, shown as its `name` or else its file's name), each font file whose bytes are what its name says and that reads as a
// font is staged in dir\fonts\<its id>\ as Font stages one, each picture (pictures/<id>.png), which a
// value of theme.xml's components must name, is decoded as Picture decodes one and staged in
// dir\pictures\<the id of what it decoded to>\ -- the values that named it then name that id -- each
// layer's shape (layers/<name>.png), which theme.xml's layers must name, is decoded as Shape decodes one
// and staged in dir\layers\<name>\, and theme.xml is written afresh, named `name` (cut as Media cuts it)
// when one is given (a Steam Workshop item's title), otherwise as the package names it. A package whose format 2
// components come to more than `limits` allow, each or together, is refused before the file that would be too much is
// written; only tests give limits of their own.
Result Package(const std::wstring &source, const std::wstring &dir, const std::atomic<bool> &cancel,
               const Progress &progress, const std::wstring &name = L"", const format2::Limits &limits = {});
// The same for a package made here, to see that it reads as one wherever it is brought in: what this computer has installed
// is not asked, what an import makes for this computer alone (an HDR video's still.bmp and fallback.mp4) is not made,
// and what is staged is not to be committed.
Result Readable(const std::wstring &source, const std::wstring &dir, const std::atomic<bool> &cancel);

// The theme a plugin comes with (plugin.h, theme/), staged as Package stages a theme package's --
// dir\theme.xml in package form, dir\components\..., dir\fonts\<id>\ -- for the settings app to commit
// piece by piece with the plugin as its wallpaper. `source` is the plugin archive, checked as Plugin
// checks it. Its theme/theme.xml is written as a theme package's, naming the wallpaper "none", which
// the plugin takes the place of, and no music file; the component files it names are under theme/,
// and the plugin carries no other file there; a font value that is the SHA-256 of a TrueType, OpenType
// or collection file the plugin lists names that file. `title` names the theme, as Package's does.
// `has` receives whether the plugin comes with a theme at all: without one the result is not ok and
// has no error.
Result PluginTheme(const std::wstring &source, const std::wstring &dir, const std::wstring &title, bool *has);

// The components a plugin brings to the component library (plugin.h, components/<name>.alcomp at the
// top of its archive), for the settings app to commit with the plugin, on its first install and on
// every update: each staged in dir\components\<name>\ as a component archive imported on its own is,
// and each font file a <font> setting of theirs defaults to -- by the SHA-256 of a TrueType, OpenType
// or collection file the plugin lists -- in dir\fonts\<id>\. `source` is the plugin archive, checked
// as Plugin checks it. Nothing but those archives may be under components/. `names` receives the
// components' names in the archive's order; `has` whether it brings any: without any the result is
// not ok and has no error. A namespace a component declares may be the one the copy an earlier
// version installed holds (PluginComponentId).
Result PluginComponents(const std::wstring &source, const std::wstring &dir, std::vector<std::wstring> *names, bool *has);

// A plugin (.alplugin), staged for --commit-plugin as dir\plugin.alplugin, a copy of the file, once it
// checks in full as the elevated helper checks it again (plugin::CheckArchive): made for this
// contract and architecture, and every file as its manifest lists it. `name` receives its name in
// the current language, `plugin`, `version` and `author` what its manifest says. None of it is
// verified: anyone may write any of it.
Result Plugin(const std::wstring &source, const std::wstring &dir);

// A component file (.xml), staged for --commit-component as dir\component.xml, normalised. A
// format 2 component -- a component.alc, standing for the folder it is in, or an .alcomp --
// is staged as dir\component.alc once it reads, with its assets as they are under dir\assets\,
// each image decoded into the canonical bitmap the logon screen reads (alc::ImageFile) under
// dir\images\, each sound into the samples it plays (alc::SoundFile) under dir\sounds\ -- refused
// when Windows cannot decode it or it lasts longer than alc::kMaxSoundSeconds -- and its modules
// under dir\lib\. `replacing` is the installed component it is to take the place of, if any, whose
// namespace it may keep. One that comes to more than `limits` allow is refused as Package refuses it. Needs COM on
// the calling thread. `cancel` (optional) is looked at before each of its files, as Package looks at its own before
// each thing it brings in.
Result Component(const std::wstring &source, const std::wstring &dir, const std::wstring &replacing = L"",
                 const format2::Limits &limits = {}, const std::atomic<bool> *cancel = nullptr);

// A sound file (WAV, MP3, M4A, AAC, FLAC, WMA -- whatever Windows decodes), staged for
// `--commit-file <dir> audio` as dir\sound.wav, the library's form (files.h), and dir\file.ini with
// its name (`shownAs`, or the file's own). Refused when it holds no sound Windows can decode or lasts
// longer than `maxSeconds`. `id` receives the id the library will keep it under (the SHA-256 of
// sound.wav), `seconds` how long it plays. Needs COM on the calling thread.
Result Sound(const std::wstring &source, const std::wstring &dir, double maxSeconds, std::wstring *id, double *seconds,
             const std::wstring &shownAs = L"");

// A font file (TTF, OTF or TTC), staged for `--commit-file <dir> font` as dir\font.bin, its bytes
// as they are, and dir\file.ini (files.h). Refused when it is larger than files::kMaxFontBytes or
// DirectWrite reads no font family from it. `id` receives the id the library will keep it under (the
// SHA-256 of its bytes), `family` the family it holds; Result::name is the file's name.
Result Font(const std::wstring &source, const std::wstring &dir, std::wstring *id, std::wstring *family);

// A picture for a component's <picture> setting (files.h), staged for `--commit-file <dir> picture` as
// dir\picture.bmp and dir\file.ini (its name, `shownAs` or the file's own, and its size). The file is
// decoded here, as the person, by image::DecodeImage -- its first frame, turned upright by its EXIF
// orientation, its transparency kept (premultiplied), scaled down so that its longer side is at most
// files::kMaxPictureSide -- into the canonical bitmap the library keeps (bitmap::BuildPremultiplied).
// Refused, with a sentence for the person, when it is larger than image::kMaxSourceBytes, has too many
// pixels, or is no picture Windows can decode; a HEIC, HEIF or AVIF file Windows cannot decode says
// which extension from the Microsoft Store it needs. `id` receives the id the library will keep it
// under (the SHA-256 of picture.bmp), `status` (optional) how decoding went. Result::name is its name.
Result Picture(const std::wstring &source, const std::wstring &dir, std::wstring *id, const std::wstring &shownAs = L"",
               animelogon::image::Status *status = nullptr);

// The shape of a theme's layer (files.h), staged for `--commit-file <dir> shape` as dir\shape.bin and
// dir\file.ini (its name, `shownAs` or the file's own, and its size), from a picture: image::DecodeShape
// says what becomes of it. Refused as Picture refuses one. `id` receives the id the library will keep it
// under (the SHA-256 of shape.bin). Result::name is its name.
Result Shape(const std::wstring &source, const std::wstring &dir, std::wstring *id, const std::wstring &shownAs = L"");

// A picture or a video for a web wallpaper's page (files.h), staged for `--commit-file <dir> image` or
// `video` as dir\media.bin, its bytes as they are, and dir\file.ini. Refused when its first bytes say
// it is no picture (PNG, JPEG, GIF, WebP, BMP) or video (MP4, WebM), when it is of a kind `images` and
// `videos` do not take, or when it is larger than the library keeps. `id` receives the id the library
// will keep it under (the SHA-256 of its bytes), `kind` "image" or "video"; Result::name is its name.
Result PageFile(const std::wstring &source, const std::wstring &dir, bool images, bool videos, std::wstring *id,
                std::wstring *kind);

}  // namespace staging
