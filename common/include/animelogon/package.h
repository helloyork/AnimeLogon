// .altheme: a theme packed for sharing. It is a ZIP archive whose entries are all stored
// (method 0, no compression): pictures and videos are compressed already, neither side
// needs a compression library, and any zip tool can still open one.
//
// The settings app reads and writes these as the signed-in user. Nothing here runs in the
// logon screen.
//
// An archive holds these names, exactly (lowercase, '/' between directory and file), and
// nothing else:
//   theme.xml                       exactly one; at most kMaxXmlBytes
//   wallpaper.mp4, wallpaper.png,   at most one of these (none when theme.xml names a
//   wallpaper.jpg, wallpaper.webp,  built-in wallpaper or none); a picture at most
//   wallpaper.jxr (an HDR still),   kMaxPictureBytes, a video, a scene and a web wallpaper up to
//   wallpaper.alscene,
//   wallpaper.alweb                 the archive's limit. .alscene is a scene's own archive, .alweb a
//                                   web wallpaper's (below). Whether theme.xml and the entries
//                                   agree is the importer's check, not the reader's.
//   music.wav, music.mp3,           the music theme.xml's <music> names (theme.h): one of these four,
//   music.m4a, music.flac,          or 1 to kMaxMusicTracks music/<name>.wav, .mp3, .m4a or .flac,
//   music/<name>.<extension>        <name> matching [a-z0-9][a-z0-9_-]{0,31}; each at most
//                                   kMaxMusicBytes. That theme.xml names each is the importer's check.
//   greeting/<name>.wav, .mp3,      0 to kMaxGreetingSounds: the sounds theme.xml's <greeting> names
//   .m4a or .flac                   (theme.h), <name> matching [a-z0-9][a-z0-9_-]{0,31}; each at most
//                                   kMaxGreetingBytes. That theme.xml names each is the importer's check.
//   fonts/<sha256>.ttf, .otf, .ttc  0 to kMaxFonts: font files (files.h), each named by the SHA-256
//                                   of its bytes in lowercase hex, which is how theme.xml's component
//                                   values name it, and of the format its extension says; each at
//                                   most files::kMaxFontBytes. That theme.xml names each and that
//                                   its bytes are what its name says is the importer's check.
//   pictures/<64 hex>.png           0 to kMaxPictures: pictures a component's <picture> setting names
//                                   (files.h), as PNG with straight alpha, each named by the library id
//                                   theme.xml's component values name it by, in lowercase hex; each at
//                                   most kMaxPictureBytes. That theme.xml names each is the importer's
//                                   check; the importer decodes it again as the person (a picture with
//                                   transparency may then be kept under another id, which the values it
//                                   names take).
//   layers/<name>.png               0 to kMaxLayers: the shapes of the layers theme.xml names (theme.h
//                                   <layer>), <name> matching [a-z0-9][a-z0-9_-]{0,31}, as greyscale PNGs,
//                                   white where the layer is; each at most kMaxLayerBytes. That theme.xml
//                                   names each is the importer's check, which decodes it as the person
//                                   (image.h DecodeShape).
//   components/<name>.xml           0 to kMaxComponents in all, <name> matching
//   components/<name>.alcomp        [a-z0-9][a-z0-9_-]{0,31}; each .xml at most kMaxXmlBytes,
//                                   each .alcomp (a format 2 component's own archive,
//                                   below) at most kMaxPackedComponentBytes, and all of them
//                                   together at most kMaxDecodedComponentBytes once their pictures
//                                   and sounds are decoded. That is the importer's check, and the
//                                   elevated helper's again
//   (The wallpaper and component names are checked by theme::IsPackageWallpaperRef and
//   theme::IsPackageComponentRef, so an entry is allowed exactly when theme.xml could name it.)
//   preview.png                     optional; at most kMaxPreviewBytes
//
// .alcomp, a format 2 component packed for sharing (alc.h), is the same kind of archive
// holding instead:
//   component.alc                   exactly one; at most alc::kMaxBytes
//   <name>.alc                      the files component.alc imports (alc::IsImportName); each at
//                                   most alc::kMaxBytes
//   assets/...                      its images and sounds (alc::IsAssetPath); each at most kMaxPartBytes
//   lib/<name>.lua                  modules its scripts require, <name> matching [a-z0-9_]{1,32};
//                                   each at most kMaxLuaBytes
//   manifest.json                   at most one, at most manifest::kMaxBytes: what the component
//                                   says of itself, for showing without reading it (manifest.h).
//                                   The reader takes an archive without one; an import does not.
//   preview.png                     optional
// with at most kMaxComponentEntries entries. Neither kind of archive may hold the other's files.
//
// .alweb, a web wallpaper (wallpaper.h) packed for a theme package, is the same kind of archive
// holding exactly:
//   web.pak                         the wallpaper's web.pak byte for byte (webpak.h), up to the
//                                   archive's limit
//   settings.xml                    its settings (websettings.h), with the values of the theme it
//                                   was exported with as their defaults; at most websettings::kMaxBytes
// The page it opens is the one its project.json names, or index.html, as when its folder was first
// imported. No other archive may hold either file.
//
// .alplugin, a plugin (plugin.h), is read only through OpenPlugin, and no other archive may hold
// any of its files:
//   plugin.xml                      exactly one; at most kMaxPluginManifestBytes
//   plugin.sig                      at most one, at most kPluginSignatureBytes; earlier plugins came
//                                   signed, and nothing reads it now
//   anything else                   the files plugin.xml lists, each at most kMaxPluginFileBytes;
//                                   names of printable ASCII without spaces, at most 64 bytes
// with at most kMaxPluginEntries entries. Every other kind of archive refuses a program or
// library (.exe, .dll, .sys) and plugin.xml simply by never listing them.
//
// The reader refuses, saying why in one line for the log:
//   - an archive over kMaxArchiveBytes, with more than kMaxEntries entries, or with an
//     archive comment;
//   - zip64 records or fields, more than one disk, encryption, any compression method but
//     0 (stored), and general-purpose flags other than bit 3 (data descriptor) and bit 11
//     (UTF-8 names);
//   - absolute paths, "..", backslashes, directory entries, entries whose external
//     attributes make them a link or anything but a plain file, duplicate names (compared
//     case-insensitively), and any name not in the list above;
//   - a local header that disagrees with the central directory, sizes that disagree, a
//     CRC-32 that does not match the bytes, and any byte not accounted for: the entries
//     (from offset 0, in any order), then the central directory, then the end record must
//     cover the file exactly, with no gap, overlap or trailing data.
//
// Data descriptors (flag bit 3), which zip tools writing to a stream produce, are
// accepted. The central directory is what the reader trusts for sizes and CRCs; the local
// header must then carry either zeros or the same values, and the descriptor after the
// data (12 bytes, or 16 with its optional signature) must repeat them exactly.
#pragma once

#include <windows.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace animelogon::package {

constexpr uint64_t kMaxArchiveBytes = 1ull << 30;  // 1 GiB, the whole file
// A scene archive: scene.xml, a preview and its own files, frame sequences among them.
constexpr size_t kMaxSceneEntries = 4096;
constexpr size_t kMaxComponents = 64;
constexpr size_t kMaxFonts = 16;
constexpr size_t kMaxPictures = 16;  // pictures for <picture> settings: as many as one theme names at most
constexpr size_t kMaxGreetingSounds = 16;  // as many as a greeting plays from (settings.h kGreetingSoundsMax)
constexpr size_t kMaxMusicTracks = 32;     // as many as a theme's music plays from (settings.h kMusicTracksMax)
constexpr size_t kMaxLayers = 8;           // as many as a theme has (theme.h kMaxLayers)
// A theme package: theme.xml, a wallpaper and a preview besides its music, component, font, picture,
// greeting sound and layer files.
constexpr size_t kMaxEntries = 3 + kMaxMusicTracks + kMaxComponents + kMaxFonts + kMaxPictures + kMaxGreetingSounds + kMaxLayers;
constexpr uint32_t kMaxXmlBytes = 64 * 1024;
constexpr uint32_t kMaxPreviewBytes = 16 * 1024 * 1024;
constexpr uint32_t kMaxPictureBytes = 256 * 1024 * 1024;  // the same as image::kMaxSourceBytes
// A theme's music: room for the longest the library keeps (files.h), 20 minutes, as a WAV at 48 kHz.
constexpr uint32_t kMaxMusicBytes = 256 * 1024 * 1024;
// A greeting's sound plays for at most 30 seconds (scenegraph.h kMaxSoundSeconds); this leaves room for
// one written as a WAV of more channels or a higher rate than AnimeLogon keeps, as a scene's sound may be.
constexpr uint32_t kMaxGreetingBytes = 32 * 1024 * 1024;
// A layer's shape: room for the largest the library keeps (files.h kMaxShapeSide) as a picture of any kind.
constexpr uint32_t kMaxLayerBytes = 64 * 1024 * 1024;
// A format 2 component inside a theme package: what importing one on its own stages at most.
constexpr uint32_t kMaxPackedComponentBytes = 256 * 1024 * 1024;
// All the format 2 components of one theme package together as they are staged: their own files, and every bitmap and
// sound decoded from them (config/src/format2limits.h, which also says what one component may come to). A package's
// size says nothing of it: a picture of one colour is a few hundred bytes packed and sixteen megabytes decoded.
constexpr uint64_t kMaxDecodedComponentBytes = 1ull << 30;

// Alc and Part: a component archive's component.alc, and the files it imports, its assets and modules;
// Manifest its manifest.json.
// PluginManifest, PluginSignature and PluginFile: a plugin archive's plugin.xml, plugin.sig and
// the rest.
// Font: a theme package's font file; Picture: its picture for a <picture> setting; Greeting: a sound
// of its greeting; Layer: the shape of one of its layers.
// WebPak and WebSettings: a web wallpaper archive's web.pak and settings.xml.
enum class Kind { Theme, Wallpaper, Component, Preview, Scene, Asset, Music, Alc, Part, PluginManifest, PluginSignature, PluginFile, Font, Manifest,
                  WebPak, WebSettings, Picture, Greeting, Layer };
constexpr size_t kMaxComponentEntries = 512;
constexpr uint32_t kMaxPartBytes = 32 * 1024 * 1024;
constexpr uint32_t kMaxLuaBytes = 256 * 1024;
constexpr size_t kMaxPluginEntries = 512;  // with 64-byte names, a central directory well inside its cap
constexpr uint32_t kMaxPluginManifestBytes = 256 * 1024;
constexpr uint32_t kPluginSignatureBytes = 64;
constexpr uint32_t kMaxPluginFileBytes = 256 * 1024 * 1024;

// Is `name` one the format allows? `kind` (optional) receives what it is.
bool Classify(std::string_view name, Kind *kind);
// Is `name` a font file's entry, fonts/<sha256>.<ttf|otf|ttc>? `id` and `format` (optional) receive
// its two parts.
bool IsFontEntry(std::string_view name, std::wstring *id = nullptr, std::wstring *format = nullptr);
// Is `name` a picture's entry, pictures/<64 lowercase hex>.png? `id` (optional) receives the hex.
bool IsPictureEntry(std::string_view name, std::wstring *id = nullptr);

// CRC-32 as ZIP (and PNG) use it: polynomial 0xEDB88320, reflected, inverted. Pass the
// previous result as `crc` to continue over more bytes.
uint32_t Crc32(const void *bytes, size_t size, uint32_t crc = 0);

struct Entry {
    std::string name;       // as in the archive, for example "components/clock.xml"
    Kind kind = Kind::Theme;
    std::string extension;  // "xml", "mp4", "png", "jpg" or "webp"
    std::string component;  // Kind::Component: <name> in components/<name>.xml or .alcomp; otherwise empty
    uint32_t size = 0;      // bytes
    uint32_t crc = 0;
    uint64_t offset = 0;    // where the entry's bytes start in the archive
};

// An archive that has passed every check above, CRCs included, and stays open for reading
// its entries. While it is open from a file, no one can write that file.
class Reader {
public:
    Reader() = default;
    ~Reader();
    Reader(const Reader &) = delete;
    Reader &operator=(const Reader &) = delete;

    // Opens the archive at `path` and checks all of it, reading every entry once.
    bool Open(const std::wstring &path, std::wstring *why);
    // The same for an archive already in memory.
    bool OpenBytes(std::vector<uint8_t> bytes, std::wstring *why);
    // Open and OpenBytes for a plugin archive, by the plugin's rules above instead of the others'.
    bool OpenPlugin(const std::wstring &path, std::wstring *why);
    bool OpenPluginBytes(std::vector<uint8_t> bytes, std::wstring *why);
    // OpenPlugin for a file the caller has opened itself, with GENERIC_READ and writers kept out (the
    // elevated helper: secure::OpenPlainFile, which follows no link). The reader takes `file`: it is
    // closed with the reader, or at once when the archive is refused.
    bool OpenPluginHandle(HANDLE file, std::wstring *why);
    void Close();
    // After a refused Open: true when the reason was an entry that is compressed, which is what
    // a zip tool makes unless it is told to store, so the settings app can say how to fix it.
    bool Compressed() const { return compressed_; }
    // After a refused Open: what is larger than it may be, when that was the reason. `limit` is the most
    // bytes, 0 for any other reason; `name` is the entry, empty for the archive as a whole.
    struct Oversized {
        std::wstring name;
        uint64_t limit = 0;
    };
    const Oversized &TooLarge() const { return tooLarge_; }
    // After a refused Open or OpenBytes: the archive's theme.xml, where it has one stored that can be read,
    // and otherwise empty. A theme package of a format newer than this program reads may hold entries it
    // has no name for, or more of them, or larger ones: whatever it was refused for, its theme.xml says
    // which format it is (theme::Parse), so that the person is told to update AnimeLogon. For that alone:
    // nothing else of a refused archive is read.
    const std::vector<uint8_t> &RefusedTheme() const { return refusedTheme_; }

    // In central directory order.
    const std::vector<Entry> &Entries() const { return entries_; }
    // nullptr when the archive has no entry by that exact name.
    const Entry *Find(std::string_view name) const;
    // After a successful Open: the one theme.xml, and the wallpaper or nullptr when the
    // archive carries none.
    const Entry &Theme() const;
    const Entry *Wallpaper() const;
    const Entry *Music() const;  // the first music file, or nullptr when the archive carries none
    std::vector<const Entry *> Musics() const;  // the music files, in central directory order
    std::vector<const Entry *> Fonts() const;  // the font files, in central directory order
    std::vector<const Entry *> Pictures() const;  // the pictures, likewise
    std::vector<const Entry *> Greetings() const;  // the greeting's sounds, likewise
    std::vector<const Entry *> Layers() const;  // the layers' shapes, likewise

    // Reads an entry into memory, refusing one larger than `limit`, and checks its CRC
    // again.
    bool Read(const Entry &entry, size_t limit, std::vector<uint8_t> *bytes, std::wstring *why) const;
    // Copies an entry into a new file (never over an existing one), checking its CRC on
    // the way; on any failure the new file is deleted.
    bool Extract(const Entry &entry, const std::wstring &file, std::wstring *why) const;
    // The archive's file, for reading a stored entry where it lies (Entry::size bytes from
    // Entry::offset) while the reader stays open; INVALID_HANDLE_VALUE for an archive opened from
    // memory. Its bytes passed their CRC checks in Open, and no one can write the file while it is
    // open.
    HANDLE File() const { return file_; }

private:
    bool OpenFile(const std::wstring &path, std::wstring *why);
    bool OpenHandle(HANDLE file, std::wstring *why);
    bool OpenMemory(std::vector<uint8_t> bytes, std::wstring *why);
    bool Check(std::wstring *why);
    void KeepTheme();
    bool ReadAt(uint64_t offset, void *buffer, size_t size) const;
    bool CrcOf(const Entry &entry, uint32_t *crc) const;

    HANDLE file_ = INVALID_HANDLE_VALUE;
    std::vector<uint8_t> memory_;
    uint64_t size_ = 0;
    std::vector<Entry> entries_;
    bool compressed_ = false;
    Oversized tooLarge_;
    std::vector<uint8_t> refusedTheme_;
    bool plugin_ = false;  // checked by the plugin archive's rules
};

// One entry for the writer: its archive name, and its bytes, read from `file` when that is
// not empty and taken from `bytes` otherwise.
struct Item {
    std::string name;
    std::wstring file;
    std::vector<uint8_t> bytes;
};

// Writes a stored zip of `items` to `path`, through a new file beside it that replaces
// `path` once complete. Entries go in a fixed order (theme.xml, the wallpaper if there is
// one, components by name, preview.png), every timestamp is 1980-01-01 00:00, and no field depends on the
// machine or the time, so the same items always give the same bytes. Refuses anything the
// reader would refuse, and a source file that changes size while it is being copied.
bool Write(const std::vector<Item> &items, const std::wstring &path, std::wstring *why);
// The same into memory.
bool WriteToMemory(const std::vector<Item> &items, std::vector<uint8_t> *out, std::wstring *why);
// A plugin archive into memory, by the plugin's rules: plugin.xml, plugin.sig if given, then the rest
// by name.
bool WritePluginToMemory(const std::vector<Item> &items, std::vector<uint8_t> *out, std::wstring *why);
// A stored zip for a person to open with any zip tool, which no reader here accepts: the settings
// app's diagnostics. Any name is taken that is a plain relative path -- no absolute path, "..",
// backslash, control character or directory entry -- and not a duplicate of another (compared
// case-insensitively); entries go in the order given. Otherwise as Write.
bool WriteLoose(const std::vector<Item> &items, const std::wstring &path, std::wstring *why);
bool WriteLooseToMemory(const std::vector<Item> &items, std::vector<uint8_t> *out, std::wstring *why);

}  // namespace animelogon::package
