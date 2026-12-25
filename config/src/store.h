// What the settings app's elevated helper does to the administrators-only stores in
// %ProgramData%\AnimeLogon: wallpapers\, components\ and themes\ (wallpaper.h, components.h,
// theme.h). The unelevated window normalises what the person brought in and stages it in an
// import directory; every command here reads that staging again as if it were hostile:
//   - each source is opened once, refusing links, and read only through that handle, while
//     no one can write it;
//   - metadata is parsed and written afresh, never copied; a component or theme is written in
//     its normalised form;
//   - payloads are checked for the one shape the logon screen reads: an MP4, canonical WAV
//     (wallpaper.h), a canonical bitmap of the size wallpaper.ini declares (bitmap.h);
//   - a wallpaper's sha256 is computed here from its payload, never taken from the staging;
//   - an id is never reused: a command that would write over an existing entry fails (except
//     --commit-plugin, below);
//   - on any failure everything the command wrote is removed again.
//
// What a staged directory holds, and nothing else (no links, no other names):
//   --commit-wallpaper  wallpaper.ini, then video.mp4 and, when wallpaper.ini says it has
//                       sound, audio.wav; or image.bmp; or, with `hdr = pq`, image.dds exactly as
//                       hdrstill.h lays it out and still.bmp, both of the size wallpaper.ini declares
//                       (in a package, theme.xml names it wallpaper.jxr, and only it so). A web wallpaper: web.pak, whose index is
//                       checked (webpak::ReadIndex) and must hold the page wallpaper.ini names,
//                       settings.xml, read (websettings::Parse) and written afresh, and still.bmp of
//                       the size wallpaper.ini declares; its file count and length are the index's.
//   --commit-component  component.xml
//   --commit-theme      theme.xml in installed form; each ref names a built-in or an entry
//                       already in the stores.
//   --commit-file       audio: sound.wav (canonical WAV, files.h) and file.ini (its name); the file is
//                       kept as files\<sha256 of sound.wav>.wav, computed here, once however often it
//                       comes. font: font.bin (a TTF, OTF or TTC file of at most 32 MB that DirectWrite
//                       reads a family from, checked here) and file.ini (its name); kept byte for byte
//                       as files\<sha256>.<ttf|otf|ttc>, its format and family worked out here.
//                       image or video: media.bin (a picture or video for a web wallpaper's page, of
//                       the format its first bytes say) and file.ini; kept byte for byte.
//                       picture: picture.bmp (a picture for a component's <picture> setting: the
//                       canonical bitmap layout, bitmap.h, each side 1 to 2048, every colour at most its
//                       alpha, every byte checked here) and file.ini (its name); kept as
//                       files\<sha256 of picture.bmp>.picture, its size worked out here.
//                       shape: shape.bin (the shape of a theme's layer: files.h's layout, each side 1 to
//                       4096, exactly as long as its size says, checked here) and file.ini (its name); kept as
//                       files\<sha256 of shape.bin>.shape, its size worked out here.
//                       Each is kept once however often it comes: the same file again writes nothing.
//   --commit-package    theme.xml in package form (theme.h);
//                       wallpaper\, staged as for --commit-wallpaper, exactly when theme.xml
//                       names a wallpaper file, and of the kind its name says (wallpaper.mp4 a
//                       video; .png, .jpg or .webp an image; .alscene a scene; .alweb a web
//                       wallpaper);
//                       components\<name>.xml for each components/<name>.xml theme.xml names;
//                       music\, staged as for --commit-file, exactly when theme.xml names a
//                       music file (music.wav, .mp3, .m4a or .flac);
//                       fonts\<sha256>\, each staged as for --commit-file font, one for each font
//                       file the package carried, which a value of theme.xml's components names and
//                       whose bytes are what the folder's name says; kept in files\ as --commit-file
//                       keeps one;
//                       pictures\<sha256>\, each staged as for --commit-file picture, one for each
//                       picture the package carried (at most package::kMaxPictures), which a value of
//                       theme.xml's components names and whose picture.bmp's SHA-256 is the folder's
//                       name; kept in files\ as --commit-file keeps one;
//                       greeting\1\ to greeting\<n>\, each staged as for --commit-file, exactly when
//                       theme.xml's <greeting> names n sounds: the first <sound>'s in 1\, and so on;
//                       kept in files\ as --commit-file keeps one, and theme.xml then names each by
//                       its library id;
//                       layers\<name>\, staged as for --commit-file shape, one for each layers/<name>.png
//                       theme.xml's layers name; kept in files\, and then named by its library id, likewise.
//   --commit-plugin     plugin.alplugin, a plugin (plugin.h), checked in full here: its contract and
//                       architecture, and every file against the manifest. Nothing says who made it:
//                       the settings app has warned the person and asked them to confirm before this
//                       runs. It is installed as the wallpaper of the plugin's own id, with the SHA-256
//                       of its plugin.xml in wallpaper.ini, which it is held to before each start; a
//                       newer version replaces an installed one whole, in place, the same version is
//                       left as it is, and an older one is refused.
//
// Everything is written through a Target, so tests can run the same code against a plain
// directory without elevation.
#pragma once

#include <windows.h>

#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "animelogon/settings.h"

#include "format2limits.h"


namespace store {

// Where the commands write. Disk() is %ProgramData%\AnimeLogon through secure.h: directories
// and files administrators-only, and the stores trusted only when secure::IsTrusted says so.
class Target {
public:
    virtual ~Target() = default;
    // The data directory; the stores are its wallpapers\, components\ and themes\.
    virtual std::wstring Root() const = 0;
    // Whether the data directory may be written into at all.
    virtual bool Ready(std::wstring *why) const = 0;
    // Whether a file already in the stores may be believed.
    virtual bool Trusted(const std::wstring &file, std::wstring *why) const = 0;
    // Creates `dir` if it is missing (and, on disk, makes it administrators-only).
    virtual DWORD MakeDirectory(const std::wstring &dir) const = 0;
    virtual DWORD WriteBytes(const std::wstring &file, const void *bytes, size_t size) const = 0;
    // The same for a program users may run as well as read (on disk, secure::kProgramFileSddl).
    virtual DWORD WriteProgram(const std::wstring &file, const void *bytes, size_t size) const { return WriteBytes(file, bytes, size); }
    // Copies the rest of `source`, from its current position, into a new `file`.
    virtual DWORD CopyInto(HANDLE source, const std::wstring &file) const = 0;
    virtual DWORD RemoveTree(const std::wstring &dir) const = 0;
    // Renames a directory in the stores to a name that is free, keeping what it holds and its ACL.
    virtual DWORD Move(const std::wstring &from, const std::wstring &to) const;
    // settings.ini as it is now, for what it still names; false when it could not be read cleanly.
    virtual bool ReadSettings(animelogon::Settings *out) const;
};
const Target &Disk();

// `dataPath`, a path in the library (library::Dir()) such as WallpaperDir(id), moved under t.Root().
std::wstring In(const Target &t, const std::wstring &dataPath);

// The settings app's work directory, %LOCALAPPDATA%\AnimeLogon\import\<12 hex digits> (or, for a
// web wallpaper, <drive>:\AnimeLogon\Import\<12 hex digits> beside a library on that drive:
// staging::NewImportDir), on a fixed drive. The elevated side may run as another account, so it
// checks the shape rather than the profile.
bool IsImportDir(const std::wstring &dir);
// Whether `leaf` is a name such a directory has: 12 lowercase hex digits.
bool IsImportName(std::wstring_view leaf);

// Each returns a commit::Code: kOk, kFailed, or kBadArgs for an id or directory of the wrong
// shape. Imported ids are 16 lowercase hex digits; built-ins ("default", "none", "clock")
// cannot be written or removed. Neither can the bundled wallpaper (kBundledWallpaper), which
// install.exe writes: committing under its id is kBadArgs, and removing it is kOk and does nothing.
// An HDR video (wallpaper.h) is staged as wallpaper.ini, hdr.mp4 and audio.wav when it has sound, with
// fallback.mp4 and still.bmp when this machine made them; hdr.mp4 is checked as mp4copy::CheckHdr checks it,
// never decoded here. In a package, theme.xml names it wallpaper.hdr.mp4, and only it so.
int CommitWallpaper(const Target &t, const std::wstring &id, const std::wstring &dir);
// Also ends a plugin's program still running from the wallpaper's directory.
int RemoveWallpaper(const Target &t, const std::wstring &id);
int CommitComponent(const Target &t, const std::wstring &id, const std::wstring &dir);
// Puts the format 2 component staged in `dir` in the place of the installed component `id`, whose data
// (componentdata::kDataNames) it keeps. Whatever fails, the installed one is left as it was.
int UpdateComponent(const Target &t, const std::wstring &id, const std::wstring &dir);
int RemoveComponent(const Target &t, const std::wstring &id);
int CommitTheme(const Target &t, const std::wstring &id, const std::wstring &dir);
// Also removes the sound files no theme names any more (RemoveUnnamedFiles).
int RemoveTheme(const Target &t, const std::wstring &id);
// A staged file into the library's files\ (`kind` is "audio", "font", "image", "video", "picture" or
// "shape"). Its id is the SHA-256 of sound.wav, font.bin, media.bin, picture.bmp or shape.bin, which the
// settings app works out as well; `id` receives it.
int CommitFile(const Target &t, const std::wstring &dir, const std::wstring &kind, std::wstring *id = nullptr);
// Removes the library file with this id, the file and its .ini, whatever names it: the settings app
// has put the settings that named it back first (`--remove-file`). kOk when nothing of it is left,
// also when there was nothing to remove.
int RemoveFile(const Target &t, const std::wstring &id);

// Locks the settings app's Feed page (`locked`), or unlocks it: paths::FeedLockPath() is written or
// removed. kOk when it is as asked, also when it already was.
int SetFeedLock(const Target &t, bool locked);

// Lets the logon screen try wallpaper `id` again (`--retry-wallpaper`): the failures that stopped it
// are taken away. A scene's or web wallpaper's are its line in scene-health.ini
// (animelogon/wallhealth.h); a plugin's are plugin-health.ini, and the count plugin-runs.ini shows
// (animelogon/plugin.h). kOk when none is left, also when there was none.
int RetryWallpaper(const Target &t, const std::wstring &id);

// What --commit-plugin did.
struct PluginResult {
    std::wstring id;                // the plugin's, which is its wallpaper's
    std::wstring version;
    std::wstring previousVersion;   // the version it replaced, or found; empty for a new install
    bool skipped = false;           // the same version was installed already: nothing was written
};
// Installs a staged plugin: a new install, or in place of an installed one with the same id and an
// older version, after ending its program if it is running. The same version installed already is
// left alone, and kOk returned with `skipped` set. The new files are written beside the old, which
// they replace only once complete.
int CommitPlugin(const Target &t, const std::wstring &dir, PluginResult *result = nullptr);

// The library files settings.ini names: every theme's greeting sounds and music that are files (files.h).
std::set<std::wstring> FilesNamedBy(const animelogon::Settings &settings);
// Adds the library files the installed themes name (their music) to `named`; false when a theme
// cannot be read, which might have named one.
bool FilesNamedByThemes(const Target &t, std::set<std::wstring> *named);
// Removes the library files that neither settings.ini (Target::ReadSettings) nor an installed theme
// names -- sounds, pictures for components, layers' shapes, pictures and videos for pages -- except `keep` and files
// written in the last ten minutes -- a file just committed that the settings app has yet to name. Any
// value shaped like a file id counts as naming one. Does nothing when settings.ini or a theme could not
// be read without a problem: what could not be read might have named a file. Font files stay until
// RemoveFile: the user keeps them to choose from.
void RemoveUnnamedFiles(const Target &t, const std::wstring &keep = {});

// What --commit-package did.
struct PackageResult {
    std::wstring themeId;                              // always new
    std::wstring wallpaperId;                          // empty when the theme names a built-in
    bool wallpaperReused = false;                      // an installed wallpaper with the same sha256
    std::map<std::wstring, std::wstring> components;   // package file -> component id
    std::vector<std::wstring> componentsReused;        // ids that were installed already
    std::vector<std::wstring> musicIds;                // the library files its music was kept as, in its order
    std::wstring musicId;                              // the first of them, if it has music
};

// Installs a staged theme package under new ids. The wallpaper is one already installed when
// one has the same kind and sha256, and a component is one already installed when its
// normalised bytes are the same (or another file of the same package's are); everything else
// gets a new id. The theme's refs are rewritten to the ids, then the new components, the new
// wallpaper and the theme are written in that order; a failure removes all of them again.
// Its format 2 components may come to `limits`, each and together; only tests give limits of their own.
int CommitPackage(const Target &t, const std::wstring &dir, PackageResult *result = nullptr, const format2::Limits &limits = {});

}  // namespace store
