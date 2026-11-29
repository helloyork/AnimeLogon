// Signed plugins: a scene drawn by a program of its own. AnimeLogon's owner signs each plugin;
// AnimeLogon installs one only when the signature verifies against a key built into it, and never
// accepts a program from anywhere else (theme packages, scene packages and the Workshop refuse them,
// package.h). This interface is not stable: it carries a contract version, and a plugin built for
// another contract is refused.
//
// A plugin is an .alplugin archive (package.h, OpenPlugin) holding:
//   plugin.xml   the manifest, below
//   plugin.sig   the signature of plugin.xml's exact bytes: ECDSA P-256 over SHA-256, 64 bytes, r then s
//   engine/...   the program and anything it loads
//   ...          its own files, which only the program reads
//
// plugin.xml:
//   <plugin id="<16 lowercase hex digits>" version="1.2.3" contract="1" key="1">
//     <name lang="zh-Hans">...</name> ...          its name, by language; at least one
//     <scene width height still thumb/>            its size, and a still picture and a thumbnail (PNG files)
//     <engine arch="x64|arm64" exe="engine/....exe"/> ...  the program, once for each architecture it runs
//                                                    on; this build starts its own and refuses a plugin
//                                                    without one
//     <timing prepare_after_desktop_ms/>           how long after reaching the desktop it picks the next screen
//     <settings> ... </settings>                   the settings a theme gives it, below
//     <migrate> <key from to/> ... </migrate>      setting ids renamed since an earlier version
//     <files> <file path bytes sha256/> ... </files>  every other file in the archive, exactly
//   </plugin>
// The id stays the same across versions, which is how a newer version replaces an installed one;
// the plugin is installed as the wallpaper of that id (wallpaper.h, WallpaperKind::Plugin).
//
// <settings> lists what the theme page offers, in the component settings' kinds:
//   <group label> ... </group>                     a heading over the settings in it; groups do not nest
//   <toggle id label [detail] default="on|off" [when]/>
//   <number id label [detail] min max [step] default [when]/>
//   <choice id label [detail] default [when]> <option value label/> ... </choice>
//   <file id kind="audio|font" label [detail] [when]/>   a file the person chooses (files.h); empty
//                                                    leaves the plugin's own
// `when` is "$id", "!$id" or "$id=value" for a toggle or choice: the setting is shown only while
// that holds. Any group, setting or option may hold <tr lang label [detail]/>, its text in another
// language (i18n.h); without one the label as written is shown. Setting ids are a-z, 0-9 and '-'.
#pragma once

#include <windows.h>

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "animelogon/package.h"
#include "animelogon/skin.h"

namespace animelogon::plugin {

// The contract this build speaks: the manifest above, and the plugin program's command line and
// shared memory.
constexpr int kContract = 1;
constexpr size_t kMaxSettings = 32;
constexpr size_t kMaxLabel = 48, kMaxDetail = 120;  // characters
constexpr size_t kMaxName = 64;                     // characters of a name

// The architecture this build runs as, as an <engine>'s arch writes it: "x64" or "arm64".
const wchar_t *Architecture();

// A label and detail in one language.
struct Text {
    std::wstring label, detail;
};

struct Setting {
    // id, label, detail, default (`fallback`) as written; a toggle's values are "on" and "off". A
    // file is SettingKind::Text with an empty default.
    skin::Setting base;
    std::wstring file;  // a file's kind, "audio" or "font"; empty for every other kind
    std::wstring group, when;
    std::map<std::wstring, Text> texts;                                 // by language
    std::map<std::wstring, std::map<std::wstring, std::wstring>> options;  // language -> option value -> label
    std::map<std::wstring, std::wstring> groupTexts;                    // language -> the group's label
};

struct File {
    std::string path;    // as in the archive, '/' between directory and file
    uint64_t bytes = 0;
    std::wstring sha256;  // 64 lowercase hex digits
};

struct Manifest {
    std::wstring id, version;
    int contract = 0, key = 0;
    std::map<std::wstring, std::wstring> names;  // by language
    int width = 0, height = 0;
    std::string still, thumb;                    // archive paths
    std::map<std::wstring, std::string> engines;  // the program's archive path, by architecture
    std::string engine;                          // the one for this build's Architecture(); empty when none
    unsigned prepareAfterDesktopMs = 0;
    std::vector<Setting> settings;
    std::vector<std::pair<std::wstring, std::wstring>> migrate;  // old id, new id
    std::vector<File> files;

    const File *Find(std::string_view path) const;
    const Setting *FindSetting(std::wstring_view settingId) const;
    // The name in `language`, else in zh-Hans, else the first.
    std::wstring Name(std::wstring_view language) const;
};

// Reads plugin.xml, checking everything above that the manifest alone can show: the shapes of the
// id, version and hashes, that the still, thumbnail and engine are listed files and the engine is
// under engine/, and the settings' kinds, defaults, conditions and limits.
bool ParseManifest(std::string_view utf8, Manifest *out, std::wstring *why);
// Versions are dotted runs of up to four numbers. Compare: below zero when a is older than b.
bool IsVersion(std::wstring_view version);
int CompareVersions(std::wstring_view a, std::wstring_view b);
// Whether `value` is one the setting takes. A file setting takes a library file's id (files.h) or
// nothing, which leaves the plugin's own file.
bool Accepts(const Setting &setting, const std::wstring &value);
// The theme's values as they stand for this version: a value under an id <migrate> renamed counts
// for the new id, unless the theme has one under the new id too.
std::map<std::wstring, std::wstring> Migrated(const Manifest &manifest, const std::map<std::wstring, std::wstring> &theme);
// A setting's value in effect: the theme's where the setting takes it, its default otherwise.
std::wstring ValueOf(const Manifest &manifest, const std::map<std::wstring, std::wstring> &theme, const std::wstring &settingId);
// Whether a setting is offered with these values: its `when` holds ("$id": that toggle is on), or
// it has none.
bool Shown(const Manifest &manifest, const std::map<std::wstring, std::wstring> &theme, const Setting &setting);
// A setting's label and detail, its group's label and an option's label in `language` (an i18n.h
// tag), from their <tr>, else as written.
Text TextOf(const Setting &setting, std::wstring_view language);
std::wstring GroupOf(const Setting &setting, std::wstring_view language);
std::wstring OptionOf(const Setting &setting, const skin::Option &option, std::wstring_view language);
// Where the library file a file setting names is, for the engine to read: empty when the file is
// not there or cannot be trusted, and the plugin then uses its own.
using FilePath = std::wstring (*)(const Setting &setting, const std::wstring &fileId, void *context);
// The library file through files.h: LoadSound for audio, LoadFont for a font. `context` is unused.
std::wstring LibraryFilePath(const Setting &setting, const std::wstring &fileId, void *context);
// The `key=value` lines the engine reads its settings from (pluginipc.h Command::values), in the
// manifest's order: every setting it offers, with ValueOf the Migrated values. A file setting goes
// as the full path of the library file it names, which `path` finds, and is left out when it names
// none or `path` finds nothing, so the plugin uses its own file. `dropped` gets the ids of the
// theme's values that were not used.
std::string EngineValues(const Manifest &manifest, const std::map<std::wstring, std::wstring> &theme,
                         std::vector<std::wstring> *dropped = nullptr, FilePath path = nullptr, void *context = nullptr);

// --- signatures --------------------------------------------------------------------------------

// A public key: the curve point of an ECDSA P-256 key, by the number plugin.xml's key names.
struct Key {
    int number = 0;
    uint8_t x[32] = {}, y[32] = {};
};
// What a build believes: the keys it accepts, and what has been withdrawn since -- key numbers,
// and plugin.xml files by their SHA-256. A withdrawn plugin is refused, and one already installed
// is no longer started.
struct Trust {
    std::vector<Key> keys;
    std::vector<int> revokedKeys;
    std::vector<std::wstring> revokedManifests;
};
// The keys and withdrawals built into this program.
const Trust &Release();

// Whether `signature` (64 bytes, r then s) signs `message` under the key numbered `key`.
bool Verify(const void *message, size_t size, const uint8_t *signature, size_t signatureBytes, int key,
            const Trust &trust, std::wstring *why);
// Whether the manifest, or the key it is signed with, has been withdrawn.
bool Revoked(const Manifest &manifest, const std::wstring &manifestSha256, const Trust &trust, std::wstring *why);

// --- archives and installed plugins -----------------------------------------------------------

// An .alplugin that has passed every check: the archive's own (package.h), the signature, the
// withdrawals, the contract, the architecture, and every file against the manifest -- the same set
// of names, sizes and SHA-256 hashes. The archive stays open, so no one can change it.
struct Checked {
    std::unique_ptr<package::Reader> reader;
    Manifest manifest;
    std::vector<uint8_t> xml, signature;  // plugin.xml and plugin.sig
    std::wstring sha256;                  // of plugin.xml
};
bool CheckArchive(const std::wstring &path, Checked *out, std::wstring *why, const Trust &trust = Release());
bool CheckArchiveBytes(std::vector<uint8_t> bytes, Checked *out, std::wstring *why, const Trust &trust = Release());

// The files an installed plugin keeps beside its own: plugin.xml and plugin.sig as they came, and
// its still picture as a canonical bitmap (bitmap.h), made from the manifest's still when it is
// installed. That bitmap is what the logon screen covers the screen with before the engine draws,
// and what the sign-in background and the other displays are made from: the logon screen reads no
// other picture format. A plugin may not list a file of either name at the top of its archive.
constexpr const wchar_t *kManifestName = L"plugin.xml";
constexpr const wchar_t *kSignatureName = L"plugin.sig";
constexpr const wchar_t *kStillName = L"still.bmp";
// An archive path as a path under an installed plugin's directory.
std::wstring LocalPath(const std::wstring &dir, std::string_view path);

// An installed plugin as it is about to be started: plugin.xml and plugin.sig verify again and are
// not withdrawn, and every file under engine/ hashes to what plugin.xml says. Its other files were
// checked when it was installed and are administrators-only since (secure.h); every file read here
// must be too. `dir` is the plugin's wallpaper directory.
bool CheckInstalled(const std::wstring &dir, Manifest *out, std::wstring *why, const Trust &trust = Release());

// Ends every process whose program lies under `dir`, waiting up to `waitMs` for them to go: a
// plugin's engine, before its directory is replaced or removed. False when one could not be ended.
bool EndProcessesIn(const std::wstring &dir, DWORD waitMs = 5000);

// --- what the logon screen keeps for a plugin, per theme ---------------------------------------

// What an engine remembers between screens of one theme (its --state): %ProgramData%\AnimeLogon\
// plugins\<plugin id>\<theme id>, kept out of the plugin's own directory, which a newer version
// replaces whole. The engine writes there as it likes; nothing of AnimeLogon's is inside.
std::wstring StatesDir();  // plugins\, which holds a directory for each plugin
std::wstring StateDir(const std::wstring &pluginId, const std::wstring &themeId);

// The room the engine has queued for a theme's next screen, as it last said in prepare mode
// (pluginipc.h Status::roomRevision and room): the revision moves on whenever the room does, and
// names the still drawn for it (wallpaper.h PluginStillPath). Kept beside that still, in the
// library's stills\ as <theme id>-<plugin id>.room, where the settings app reads it too (the state
// directory is administrators-only); written by the overlay only:
//   revision=<0..2^31-1>
//   room=<what the engine called it, printable ASCII, at most 63 characters>
struct Room {
    long revision = 0;
    std::string name;
};
std::wstring RoomPath(const std::wstring &pluginId, const std::wstring &themeId);
constexpr const wchar_t *kRoomExtension = L".room";
std::string SerializeRoom(const Room &room);
bool ParseRoom(std::string_view text, Room *out);
// False, leaving `out` alone, when there is none yet or it is not administrators-only.
bool ReadRoom(const std::wstring &pluginId, const std::wstring &themeId, Room *out);

}  // namespace animelogon::plugin
