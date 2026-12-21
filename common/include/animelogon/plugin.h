// Plugins: a scene drawn by a program of its own. A plugin's program runs as SYSTEM on the logon
// screen and may keep the password screen, so installing one is trusting whoever made it with the
// whole computer. The settings app says so before every install or update, and only an
// administrator's elevated helper installs one (store.h --commit-plugin).
//
// A program of AnimeLogon's that carries a signature -- the builds AnimeLogon's maintainer releases
// -- installs and starts only plugins its maintainer vouches for (Vouched, below): signed with a key
// built into it, or a plugin.xml it knows by its SHA-256, as it knows the plugins released before
// plugins were signed. A signature on the program must never stand behind a program nobody checked.
// A build without a signature, as anyone builds it from the source, takes any plugin, as it takes
// any program its builder chooses to run. A program never comes in any other way: theme packages, scene packages
// and the Workshop refuse them (package.h). The interface carries a contract version, and a plugin
// built for another contract is refused. It is documented for plugin makers in
// skills/animelogon-plugins.
//
// A plugin is an .alplugin archive (package.h, OpenPlugin) holding:
//   plugin.xml   the manifest, below
//   plugin.sig   optional: the signature of plugin.xml's exact bytes, ECDSA P-256 over SHA-256, 64 bytes,
//                r then s, by one of the maintainer's keys (Vouched, below)
//   engine/...   the program and anything it loads
//   theme/...    optional: the theme it comes with, below
//   ...          its own files, which only the program reads
//
// plugin.xml:
//   <plugin id="<16 lowercase hex digits>" version="1.2.3" contract="1">
//                                                  `key`, which earlier plugins carry, is ignored: a
//                                                    signature is tried against every key
//     <name lang text/> ...                        its name, by language; at least one
//     <author text/>                               optional: who says they made it, as they say it
//     <scene width height still thumb [cover]/>    its size, and a still picture and a thumbnail (PNG files);
//                                                    `cover` is "<gain> <offset>", the light its program's
//                                                    first frame on the logon screen starts at, as each colour
//                                                    channel (0-255) times gain plus offset: the screen is
//                                                    covered with the still in that light, so the frames take
//                                                    over without a step. Gain above 0 to 1, offset -64 to 64;
//                                                    without it, "1 0", the still as it is.
//     <engine arch="x64|arm64" exe="engine/....exe"/> ...  the program, once for each architecture it runs
//                                                    on; this build starts its own and refuses a plugin
//                                                    without one
//     <timing prepare_after_desktop_ms/>           how long after reaching the desktop it picks the next screen
//     <settings> ... </settings>                   the settings a theme gives it, below
//     <part id page label aspect> ... </part> ...  what it draws that the person places, below
//     <layers [replaces]> <layer id label/> ... </layers>   what of its picture stands in front of the
//                                                    theme's components, below
//     <migrate> <key from to/> ... </migrate>      setting ids renamed since an earlier version
//     <files> <file path bytes sha256/> ... </files>  every other file in the archive, exactly
//   </plugin>
// The id stays the same across versions, which is how a newer version replaces an installed one;
// the plugin is installed as the wallpaper of that id (wallpaper.h, WallpaperKind::Plugin).
//
// <settings> lists what the theme page offers, in the component settings' kinds:
//   <group label [menu]> ... </group>              a heading over the settings in it; groups do not nest.
//                                                    menu="yes": a row of its own that opens a page of just
//                                                    them, as a component's backdrop does
//   <toggle id label [detail] default="on|off" [when] [image]/>   `image` a listed PNG or JPEG file: the
//                                                    theme page shows the toggle as a tile with that picture, and
//                                                    toggles with pictures next to each other as one grid
//   <number id label [detail] min max [step] default [when]/>
//   <choice id label [detail] default [when]> <option value label/> ... </choice>
//   <color id label [detail] default [when]/>        "#RRGGBB", or "#RRGGBBAA" with the opacity last
//   <file id kind="audio|font" label [detail] [when]/>   a file the person chooses (files.h); empty
//                                                    leaves the plugin's own
// `when` is "$id", "!$id", "$id=value" or "!$id=value" for a toggle or choice: the setting is shown
// only while that holds and the setting it names is shown itself. Any group, setting or option may hold <tr lang label [detail]/>, its text in another
// language (i18n.h); without one the label as written is shown. Setting ids are a-z, 0-9 and '-'.
//
// <part id page label aspect [max]> names something the engine draws -- a character, say -- that the
// person places on a page of the theme on the theme page, as they place a component: moved, and
// grown or shrunk about a corner. AnimeLogon keeps where (Placement, below) and tells the engine
// (pluginipc.h Command::parts); the engine draws it there, says where it drew it (Status::drawn),
// and until the person has moved it places it as it would by itself. `id` is 1 to 16 of a-z, 0-9 and
// '-', starting with a letter, and not p1 to p8; `page` is the page it is on; `aspect` is its box's
// width over its height, 0.05 to 20; <tr lang label/> gives `label` in another language. The sign-in
// screen is the only page parts may be on in this contract (AllowsParts): the theme's components are
// on the lock screen, and a part there would also be in the still.
//
// A theme holds a part `max` times at most (1 to kMaxParts; 1 without it), its instances (Instance,
// below): the first is always there, and the person adds and removes the others. A part may hold
// settings of its own, which each instance has apart -- <toggle>, <number> and <choice> as above,
// without `when` or <group>, and a choice may say `unique="yes"`: no two instances of the part hold
// the same value, so a part of characters with a choice of who holds each character once. Its
// default is the first instance's; an instance added takes the first value no other holds. An option
// of a unique choice may say `shared="yes"`: any number of instances hold it at once, and it counts as
// held by none -- "whoever the scene has", beside each character by name. The manifest's parts
// together are at most kMaxParts instances.
//
// <layers> says what the engine's picture of the lock screen is made of over its lowest part, from the
// bottom: up to kMaxLayers of <layer id label>, each with <tr lang label/> for `label` in another
// language -- the characters, then the desks in front of them, say. The theme page lists them among the
// theme's components, which the person puts under, between and over them, and the logon screen shows a
// component only where no layer over it covers it: the engine says how far each covers each pixel of the
// frame (pluginipc.h Command::layerCount). `id` is 1 to 16 of a-z, 0-9 and '-', starting with a letter,
// and stays the same across versions, as the themes keep it. Until the person has put a component among
// them, the layers stand over all of a theme's components, but for the lowest ones with behind="yes", which
// stand under all of them, as a wall does that a clock hangs on. `replaces` is the id of a toggle an earlier
// version had, and this one has not, for its characters to be drawn over the components (Status::front):
// in a theme that switched it off the layers stand under all of them instead, so that each theme still
// looks as it did. An AnimeLogon that does not know <layers> refuses the plugin.
//
// The theme it comes with: theme/theme.xml, a theme package's theme.xml (theme.h) whose wallpaper is
// "none" -- the plugin takes its place -- with the component files it names under theme/ as a theme
// package carries them (theme/components/<name>.xml or .alcomp), and nothing else under theme/.
// A font value that is the SHA-256 of a font file the plugin lists names that file, so a plugin gives
// its theme a face it already carries without a second copy. The first install makes the plugin's
// theme from it -- its components installed, its fonts kept in the library -- instead of the theme
// with the clock (staging::PluginTheme); an update leaves the theme as the person has it. The files
// are listed and checked as every other file is, and only the settings app reads them.
#pragma once

#include <windows.h>

#include <cstdint>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "animelogon/package.h"
#include "animelogon/pluginipc.h"
#include "animelogon/skin.h"

namespace animelogon::plugin {

// The contract this build speaks: the manifest above, and the plugin program's command line and
// shared memory.
constexpr int kContract = 1;
constexpr size_t kMaxSettings = 128;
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
    std::string image;  // a toggle's picture, an archive path; empty for none
    bool unique = false;  // a part's choice: no two instances of the part hold the same value
    std::set<std::wstring> shared;  // a unique choice's options any number of instances hold at once
    bool menu = false;    // its group is a page of its own (<group menu="yes">)
};

// A theme's pages, as the wire names them: the lock screen, and the sign-in screen after a wake.
using Page = pluginipc::Phase;
constexpr size_t kMaxParts = pluginipc::kPartSlots;

struct Part {
    std::wstring id;
    Page page = Page::Credential;
    std::wstring label;
    std::map<std::wstring, std::wstring> labels;  // by language, from <tr>
    double aspect = 1;                            // its box's width over its height
    size_t max = 1;                               // instances a theme may hold of it
    std::vector<Setting> settings;                // each instance's own

    const Setting *FindSetting(std::wstring_view settingId) const;
};

// One of a theme's parts. The first of a part is named by the part's id and is always there; the
// person adds the others, `<part id>-2` up to `-<max>`, each kept among the plugin's values as
// `<instance>.part = <part id>` (and removes them again). An instance's own settings are kept as
// `<instance>.<setting id>`, and where it goes as its placement keys (below).
struct Instance {
    std::wstring id;
    const Part *part = nullptr;
    size_t kind = 0;     // which of Manifest::parts
    bool added = false;  // one the person added, which they may remove
    std::map<std::wstring, std::wstring> values;  // its settings in effect, by setting id
};

// Whether parts may be on `page` in this contract: the sign-in screen only. A part on the lock screen
// would be drawn into the still (prepare mode) and go between the components and the characters,
// neither of which says yet where it goes; the wire already carries a page for every part.
bool AllowsParts(Page page);

// What stands in front of the components in the engine's picture (<layers>).
constexpr size_t kMaxLayers = pluginipc::kLayerSlots;
struct Layer {
    std::wstring id, label;
    std::map<std::wstring, std::wstring> labels;  // by language, from <tr>
    bool behind = false;                          // starts under the components; so do all below it
};

// Where the theme says a part goes, among the plugin's values: `<part id>.anchor` (one of nine points
// of the display, kAnchors), `.offset-x` and `.offset-y` (percent of the display's width and height,
// -100 to 100, from that point to the same point of the part's box) and `.size` (its box's height, in
// percent of the display's height). Placed when all four are there; otherwise the engine places it,
// as it does until the person first moves it. Like a component's panel, a placed box keeps at least
// a quarter of itself on the display each way; unlike one, a box larger than the display is not
// centred on it -- a character taller than the screen, running off its bottom edge, is what a part is
// made for -- and its offsets reach twice as far.
extern const wchar_t *const kAnchors[9];
constexpr double kPartOffsetLimit = 100, kPartSizeMin = 2, kPartSizeMax = 200;
constexpr const wchar_t *kPlacementKeys[] = {L"anchor", L"offset-x", L"offset-y", L"size"};
// Whether `key` has the shape of a part instance's value -- `<instance>.<name>`, a placement key, one
// of its settings, or `part` -- by shape alone (settings.h reads them so). A plugin's own setting ids
// never hold a dot.
bool IsPartKey(std::wstring_view key, std::wstring *instance = nullptr, std::wstring *what = nullptr);

// Where the theme a plugin comes with is in its archive (above).
constexpr const char *kThemeDir = "theme/";
constexpr const char *kThemeFile = "theme/theme.xml";
// Where the components a plugin brings to the component library are: components/<name>.alcomp at the
// top of its archive, at most kMaxComponents of them, installed with the plugin and with every update
// (staging::PluginComponents, PluginComponentId in components.h).
constexpr const char *kComponentsDir = "components/";
constexpr size_t kMaxComponents = 32;

struct File {
    std::string path;    // as in the archive, '/' between directory and file
    uint64_t bytes = 0;
    std::wstring sha256;  // 64 lowercase hex digits
};

struct Manifest {
    std::wstring id, version;
    int contract = 0;
    std::map<std::wstring, std::wstring> names;  // by language
    std::wstring author;                         // as the plugin states it; empty when it does not
    int width = 0, height = 0;
    std::string still, thumb;                    // archive paths
    float coverGain = 1.0f, coverOffset = 0.0f;  // <scene cover>
    std::map<std::wstring, std::string> engines;  // the program's archive path, by architecture
    std::string engine;                          // the one for this build's Architecture(); empty when none
    unsigned prepareAfterDesktopMs = 0;
    std::vector<Setting> settings;
    std::vector<Part> parts;
    std::vector<Layer> layers;                   // from the bottom
    std::wstring layersReplace;                  // <layers replaces>; empty without it
    std::vector<std::pair<std::wstring, std::wstring>> migrate;  // old id, new id
    std::vector<File> files;

    const File *Find(std::string_view path) const;
    const Setting *FindSetting(std::wstring_view settingId) const;
    const Part *FindPart(std::wstring_view partId) const;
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
// Whether a setting is offered with these values: it has no `when`, or its `when` holds ("$id":
// that toggle is on) and the setting it names is offered itself.
bool Shown(const Manifest &manifest, const std::map<std::wstring, std::wstring> &theme, const Setting &setting);
// Whether a setting tells that the plugin plays sound while it is offered: an audio file, or a volume,
// which is a number whose id is "volume" or ends in "-volume". The theme page says beside it when
// AnimeLogon's sound is switched off, which silences the plugin too (pluginipc.h Command::soundLevel).
bool IsSound(const Setting &setting);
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
// none or `path` finds nothing, so the plugin uses its own file. Then each part instance's own
// settings in effect (Instances), as `<instance>.<setting id>=<value>`. `dropped` gets the ids of the
// theme's values that were not used, but for the one its layers replace (<layers replaces>).
std::string EngineValues(const Manifest &manifest, const std::map<std::wstring, std::wstring> &theme,
                         std::vector<std::wstring> *dropped = nullptr, FilePath path = nullptr, void *context = nullptr);

// The part an instance id names: the part of that id, or `<part id>-<n>` with 2 <= n <= its max. Null
// for none; `kind` gets its index.
const Part *KindOf(const Manifest &manifest, std::wstring_view instance, size_t *kind = nullptr);
// Whether a part instance's key takes `value`, by the manifest alone: a placement key (above), one of
// the part's own settings, or `part` naming the part of an instance id the person may add. Whether a
// unique choice's value is free is the theme's other instances' to say (Instances).
bool AcceptsPartValue(const Manifest &manifest, const std::wstring &key, const std::wstring &value);
// The theme's part instances, part by part in the manifest's order, each part's first and then those
// added in the order of their numbers, with their settings in effect: the theme's value where the
// setting takes it, its default otherwise; a unique choice keeps the theme's value only while no
// earlier instance holds it, and else takes the default, or the first value no earlier one holds. A
// shared option is held by none.
std::vector<Instance> Instances(const Manifest &manifest, const std::map<std::wstring, std::wstring> &theme);
// The instance the person adds next of part `partId`, and the values it starts with (its unique
// choices take the first value none of the others holds, a shared one included): false when the theme
// holds as many of it as it may, or a unique choice has no value left.
bool NextInstance(const Manifest &manifest, const std::map<std::wstring, std::wstring> &theme, const std::wstring &partId,
                  std::wstring *instance, std::map<std::wstring, std::wstring> *values);
// A part's text in `language`, from its <tr>, else as written; a layer's.
std::wstring LabelOf(const Part &part, std::wstring_view language);
std::wstring LabelOf(const Layer &layer, std::wstring_view language);
// Whether the theme places instance `instance` itself (all four keys there and taken), rather than
// the engine.
bool Placed(const Manifest &manifest, const std::map<std::wstring, std::wstring> &theme, const std::wstring &instance);
// Where an instance's box goes on a display `width` x `height` pixels as the theme places it. False
// when the theme does not place it.
bool BoxOf(const Manifest &manifest, const std::map<std::wstring, std::wstring> &theme, const std::wstring &instance, int width,
           int height, pluginipc::Rect *box);
// The theme's part instances as the engine is told them (pluginipc.h Command::parts) for textures
// `width` x `height`: a slot for each, in Instances' order. Their own settings reach the engine with
// the plugin's, as `<instance>.<setting id>=<value>` lines (EngineValues).
std::vector<pluginipc::Part> EngineParts(const Manifest &manifest, const std::map<std::wstring, std::wstring> &theme, int width,
                                         int height);

// --- archives and installed plugins -----------------------------------------------------------

// --- who vouches for a plugin ------------------------------------------------------------------

// A public key: the curve point of an ECDSA P-256 key.
struct Key {
    uint8_t x[32] = {}, y[32] = {};
};
// What a build believes: the keys it takes signatures from; the plugin.xml files, by SHA-256, it
// takes without one; and the plugin.xml files withdrawn since, which nothing makes good again.
struct Trust {
    std::vector<Key> keys;
    std::vector<std::wstring> known, withdrawn;
};
// The maintainer's keys and plugins, built into this program. The private halves of the keys are
// kept encrypted away from any build, and are opened only to sign.
const Trust &Maintainer();
// Whether `signature` (64 bytes, r then s) signs `message` under `key`.
bool Signs(const Key &key, const void *message, size_t size, const uint8_t *signature, size_t signatureBytes);
// Whether `trust` vouches for a plugin whose plugin.xml is `xml`, with SHA-256 `sha256`, and whose
// plugin.sig is `signature` (empty: none): one of its keys signs it, or it is a known one; and it is
// not withdrawn.
bool Vouched(const std::vector<uint8_t> &xml, const std::wstring &sha256, const std::vector<uint8_t> &signature,
             const Trust &trust = Maintainer());
// Whether this program takes only plugins the maintainer vouches for: whether it carries a
// signature itself (beside.h). Asked once.
bool OnlyVouched();
// The reason given for a plugin refused for that.
constexpr const wchar_t *kNotVouched = L"is not signed by AnimeLogon's maintainer, and this AnimeLogon takes no other";

// --- archives and installed plugins -----------------------------------------------------------

// An .alplugin that has passed every check: the archive's own (package.h), the contract, the
// architecture, and every file against the manifest -- the same set of names, sizes and SHA-256
// hashes. The archive stays open, so no one can change it. None of this says whether the plugin is
// safe: `vouched` says whether the maintainer stands behind it (Vouched), which a program that
// carries a signature asks before it installs one.
struct Checked {
    std::unique_ptr<package::Reader> reader;
    Manifest manifest;
    std::vector<uint8_t> xml, signature;  // plugin.xml, and plugin.sig when there is one
    std::wstring sha256;                  // of plugin.xml
    bool vouched = false;
};
bool CheckArchive(const std::wstring &path, Checked *out, std::wstring *why, const Trust &trust = Maintainer());
bool CheckArchiveBytes(std::vector<uint8_t> bytes, Checked *out, std::wstring *why, const Trust &trust = Maintainer());
// CheckArchive for an archive the caller opened itself (package::Reader::OpenPluginHandle), which
// takes `file`: the elevated helper's, opened without following links.
bool CheckArchiveHandle(HANDLE file, Checked *out, std::wstring *why, const Trust &trust = Maintainer());

// The files an installed plugin keeps beside its own: plugin.xml as it came, and its still picture
// as a canonical bitmap (bitmap.h), made from the manifest's still when it is installed. That bitmap
// is what the logon screen covers the screen with before the engine draws, and what the sign-in
// background and the other displays are made from: the logon screen reads no other picture format.
// A plugin.sig it came with is kept beside them as it came, to be checked again each time. A plugin
// may not list a file of any of these names at the top of its archive.
constexpr const wchar_t *kManifestName = L"plugin.xml";
constexpr const wchar_t *kSignatureName = L"plugin.sig";
constexpr const wchar_t *kStillName = L"still.bmp";
// An archive path as a path under an installed plugin's directory.
std::wstring LocalPath(const std::wstring &dir, std::string_view path);

// An installed plugin as it is about to be started: it is the plugin that was installed. plugin.xml
// hashes to the SHA-256 the elevated helper recorded in the plugin's wallpaper.ini when it installed
// it (wallpaper.h WallpaperInfo::sha256), and every file under engine/ hashes to what that plugin.xml
// says. Its other files were checked when it was installed and are administrators-only since
// (secure.h); every file read here must be too. `dir` is the plugin's wallpaper directory. When
// `onlyVouched`, the maintainer must vouch for it too (Vouched), by the plugin.sig beside it or by
// what it is; this is where a program that carries a signature refuses to start any other.
bool CheckInstalled(const std::wstring &dir, Manifest *out, std::wstring *why, const Trust &trust = Maintainer(),
                    bool onlyVouched = OnlyVouched());

// Ends every process whose program lies under `dir`, waiting up to `waitMs` for them to go: a
// plugin's engine, before its directory is replaced or removed, and every plugin's programs when
// AnimeLogon is uninstalled -- a plugin may run one outside the lock screen's job, which then holds
// its files open. Programs running as SYSTEM are opened with the debug privilege where the caller
// has it (an elevated administrator). False when one could not be ended; `ended`, if given, counts
// those that went.
bool EndProcessesIn(const std::wstring &dir, DWORD waitMs = 5000, int *ended = nullptr);

// --- how each plugin's program last ended on the logon screen ----------------------------------

// What the logon screen writes after each of a plugin's runs there, for the settings app's list of
// plugins: %ProgramData%\AnimeLogon\plugin-runs.ini, a line for each plugin, written by the overlay
// only, which the signed-in user may read:
//   <plugin id> = <version>,<when>,<how>,<failed locks in a row>,<what>
// `when` is local time as 2026-11-28T09:30:00; `how` one of the words below; `what` the detail the
// log gives, on one line, possibly empty and possibly with commas. A plugin's line is replaced by its
// next run; the lines of plugins no longer installed are dropped as it is written.
struct Run {
    std::wstring version, when;
    // ended         it ran, and it ended as it should: it left after taking the screen over (exit
    //               code 3 or 0), was stopped with the logon screen, or left with it (exit code 0) when
    //               Windows signed in with nobody having woken the screen
    // exited        its program ended by itself while it was not meant to
    // failed        its program said it failed, or could not be started
    // stalled       it stopped giving frames while the screen was on
    // handover      woken, it did not take the screen over in time
    // unresponsive  it had the password screen and stopped saying it was alive: it was ended, and
    //               Windows' own screen shown
    // refused       it was not started: it is not the plugin that was installed (CheckInstalled)
    std::wstring how;
    int failures = 0;  // locks in a row it failed, as the logon screen counts them; at kMaxFailures it is no longer started
    std::wstring what;
};
constexpr size_t kMaxRuns = 64;
std::wstring RunsPath();
std::wstring SerializeRuns(const std::map<std::wstring, Run> &runs);
// Lines that do not read are left out.
std::map<std::wstring, Run> ParseRuns(std::string_view text);
// Empty when there is no file, or it is not administrators-only.
std::map<std::wstring, Run> ReadRuns();
// The overlay's: replaces `id`'s line with `run`, stamped with the time now, and drops the lines of
// plugins whose directory is gone. False when the file cannot be written (an overlay that is not
// elevated, as in development, cannot).
bool RecordRun(const std::wstring &id, Run run);

// How many locks in a row the plugin the logon screen shows has failed, which decides whether it is
// started at all: %ProgramData%\AnimeLogon\plugin-health.ini, one line,
//   <plugin id>=<version>,<failed locks in a row>
// written by the overlay. At kMaxFailures the plugin shows only its still, until another version is
// installed, a screen goes by without it, or the settings app asks for another try: the elevated
// helper's --retry-wallpaper deletes the file, and the overlay reads it again before every screen.
constexpr int kMaxFailures = 3;
struct Health {
    std::wstring id, version;
    int failures = 0;
};
std::wstring HealthPath();
std::string SerializeHealth(const Health &health);
// False, and `out` as it was, for anything that does not read as above.
bool ParseHealth(std::string_view utf8, Health *out);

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
