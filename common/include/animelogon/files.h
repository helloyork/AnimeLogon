// The library's files: sound files a user chose for AnimeLogon to play, font files a user chose for it
// to draw with, pictures a user chose for a component to show (a <picture> setting, alc.h), and
// pictures and videos a user chose for a web wallpaper's page to show, in the library's files\
// (library.h), administrators-only like the rest of it.
//
// Each is kept under the SHA-256 of its bytes, so the same file is kept once however often it is
// chosen, with files\<sha256>.ini beside it, what the settings app shows of it:
//   files\<sha256>.wav: a sound as AnimeLogon plays every sound (48 kHz 16-bit stereo PCM,
//   wallpaper.h IsCanonicalWav), and its .ini:
//     kind = audio
//     name = <the chosen file's name, without its folder>
//     seconds = <how long it plays>
//   files\<sha256>.ttf, .otf or .ttc: a font file byte for byte as it was chosen (TrueType,
//   OpenType with PostScript outlines, or a collection of either), and its .ini:
//     kind = font
//     name = <the chosen file's name, without its folder>
//     family = <the font family it holds, as DirectWrite names it in English; a collection's first>
//     format = ttf | otf | ttc
//   files\<sha256>.png, .jpg, .gif, .webp or .bmp: a picture byte for byte as it was chosen, and its .ini:
//     kind = image
//     name = <the chosen file's name, without its folder>
//     format = png | jpg | gif | webp | bmp
//   files\<sha256>.mp4 or .webm: a video byte for byte as it was chosen, and its .ini likewise, with
//   kind = video and format = mp4 | webm.
//   files\<sha256>.picture: a picture for a component, decoded: a canonical bitmap with its
//   transparency (bitmap.h BuildPremultiplied), its longer side at most kMaxPictureSide, and its .ini:
//     kind = picture
//     name = <the chosen file's name, without its folder>
//     width = <its width in pixels>
//     height = <its height in pixels>
//   files\<sha256>.shape: the shape of a layer cut out of a theme's wallpaper (layers.h), decoded:
//   kShapeHeaderBytes of header -- the eight bytes of kShapeMagic, the width and the height in pixels,
//   each a little-endian uint32 -- then one byte a pixel, rows top to bottom without padding, from 0 (no
//   part of the layer) to 255 (wholly part of it), and nothing more; its longer side at most
//   kMaxShapeSide. It lies over the whole of the wallpaper's picture, whatever the size of either. And
//   its .ini as a picture's, with kind = shape. A layer by itself (theme.h <layer own>) is kept likewise:
//   kOwnHeaderBytes of header -- the eight bytes of kOwnMagic, the width and the height, then the left, the
//   top, the width and the height of the part of it that is kept, outside which it is nothing -- and four
//   bytes a pixel of that part: the blue, green and red light it gives, already weighted by how far it is
//   there, and what it covers of what lies under it. Light that covers nothing has 0 there.
// A component's font setting names a kept font file by its id where it would name a family, and its
// picture setting names a kept picture (.picture) by its id: the lock screen reads that picture's
// pixels (LoadPicture) and decodes nothing. A web wallpaper's file setting (websettings.h) names a
// picture (image), a video or a sound; only the page reads it, in its sandbox (webhost.h), and nothing
// else ever opens an image or a video of the library.
// The settings app turns the user's file into this form as the user; the elevated helper checks it
// again and writes it (`--commit-file`, config/src/commit.h). Nothing that runs as SYSTEM ever reads
// the user's own file. A sound file, a picture or a shape no theme names any more is removed by a later
// commit or theme removal; a font file stays, for any theme to use, until it is removed (`--remove-file`),
// which the settings page's list of fonts does.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace animelogon::data {
struct Picture;
}

namespace animelogon::files {

// The longest sound file the library keeps.
constexpr double kMaxSoundSeconds = 20 * 60;
// The largest font file the library keeps.
constexpr uint64_t kMaxFontBytes = 32ull * 1024 * 1024;
// The largest picture and video it keeps for a web wallpaper's page.
constexpr uint64_t kMaxImageBytes = 64ull * 1024 * 1024;
constexpr uint64_t kMaxVideoBytes = 1ull << 30;
constexpr size_t kMaxInfoBytes = 4096;
// The longest name a file is shown by.
constexpr size_t kMaxNameChars = 128;
// A picture for a component: its longer side at most this many pixels (as a component's own images,
// alc::kMaxImageSide), so its file is at most kMaxPictureFileBytes.
constexpr int kMaxPictureSide = 2048;
constexpr uint64_t kMaxPictureFileBytes = 54 + (uint64_t)kMaxPictureSide * kMaxPictureSide * 4;

// A shape: its longer side at most this many pixels, so its file is at most kMaxShapeFileBytes.
constexpr int kMaxShapeSide = 4096;
constexpr uint8_t kShapeMagic[8] = {'A', 'L', 'S', 'H', 'A', 'P', 'E', 1};
constexpr size_t kShapeHeaderBytes = 16;
constexpr uint8_t kOwnMagic[8] = {'A', 'L', 'L', 'A', 'Y', 'E', 'R', 1};
constexpr size_t kOwnHeaderBytes = 32;
constexpr uint64_t kMaxShapeFileBytes = kOwnHeaderBytes + (uint64_t)kMaxShapeSide * kMaxShapeSide * 4;

// Image and Video: kept for a web wallpaper's page, as chosen. Picture: kept for a component, decoded.
// Shape: kept for a theme's layer, decoded.
enum class Kind { Audio, Font, Image, Video, Picture, Shape };

struct File {
    std::wstring id;    // 64 lowercase hex digits
    Kind kind = Kind::Audio;
    std::wstring name;  // what the user chose it as
    double seconds = 0;   // a sound's
    std::wstring family;  // a font's
    std::wstring format;  // a font's: ttf, otf or ttc; an image's or a video's (MediaFormat)
    std::wstring path;    // the .wav, the font file, the image, the video, the .picture or the .shape, filled in when loaded
    uint64_t bytes = 0;   // that file's size, filled in when loaded
    int width = 0, height = 0;  // a picture's, 1 to kMaxPictureSide each; a shape's, 1 to kMaxShapeSide
    bool own = false;           // a shape's file holds a layer by itself, filled in when loaded
};

// A shape's pixels: `width` * `height` bytes, rows top to bottom. Or a layer by itself (`own`): four bytes a
// pixel, B G R and what it covers, of the `areaWidth` x `areaHeight` pixels at (`left`, `top`) alone.
struct Shape {
    int width = 0, height = 0;
    std::vector<uint8_t> pixels;
    bool own = false;
    int left = 0, top = 0, areaWidth = 0, areaHeight = 0;
};
// The layer by itself that `bgra`, width * height pixels, is: the part kept is as small as it can be.
Shape OwnLayer(int width, int height, const std::vector<uint8_t> &bgra);

bool IsFileId(std::wstring_view id);

std::wstring Dir();                                                   // <library>\files
std::wstring SoundPath(const std::wstring &id);                       // files\<id>.wav
std::wstring FontPath(const std::wstring &id, const std::wstring &format);  // files\<id>.<format>
std::wstring InfoPath(const std::wstring &id);                        // files\<id>.ini
std::wstring MediaPath(const std::wstring &id, const std::wstring &format);  // files\<id>.<format>
std::wstring PicturePath(const std::wstring &id);                     // files\<id>.picture
std::wstring ShapePath(const std::wstring &id);                        // files\<id>.shape

// What a font file's first bytes say it is: ttf (TrueType outlines), otf (PostScript outlines) or
// ttc (a collection); empty for anything else, WOFF and Type 1 among them.
std::wstring FontFormat(const uint8_t *head, size_t size);
// What a picture's or a video's first bytes (at least 12 of them) say it is: png, jpg, gif, webp or
// bmp, or mp4 or webm; empty for anything else.
std::wstring MediaFormat(const uint8_t *head, size_t size);
bool IsImageFormat(const std::wstring &format);
bool IsVideoFormat(const std::wstring &format);

// `text` as a file may be shown by it, in just the form Parse takes a name: without control characters and
// slashes, its ends trimmed, at most kMaxNameChars, never cut inside a pair; `otherwise` when that leaves nothing.
// What a file or a theme is called is anyone's to choose, and goes through here before it becomes a File::name.
std::wstring ShownName(const std::wstring &text, const std::wstring &otherwise);

std::string Serialize(const File &file);
bool Parse(std::string_view text, File *out, std::wstring *why = nullptr);

// The sound file `id` names, when it is there, administrators-only and well formed.
bool LoadSound(const std::wstring &id, File *out, std::wstring *why = nullptr);
// The font file `id` names, likewise.
bool LoadFont(const std::wstring &id, File *out, std::wstring *why = nullptr);
// The image or video `id` names, likewise (never a picture for a component).
bool LoadMedia(const std::wstring &id, File *out, std::wstring *why = nullptr);

// Whether `bytes` are a picture for a component as the library keeps it: exactly the canonical
// bitmap layout (bitmap.h) and size, each side 1 to kMaxPictureSide, and every colour at most its
// alpha. `width` and `height` (optional) receive its size.
bool IsPictureFile(const uint8_t *bytes, size_t size, int *width = nullptr, int *height = nullptr, std::wstring *why = nullptr);
// The pixels of the picture for a component `id` names: its .ini and its .picture administrators-only
// (secure::IsTrusted), the .picture opened once refusing links and writers (secure::OpenPlainFile),
// of the size its .ini says, and IsPictureFile's in every byte; `out` gets its premultiplied pixels and
// their id (data::PictureId). The one reader of these files, for the lock screen and the settings app.
bool LoadPicture(const std::wstring &id, data::Picture *out, std::wstring *why = nullptr);
// What the library says of the picture for a component `id` names -- its name and size, with `path`
// and `bytes` filled in -- when its .ini and its .picture are there and administrators-only, without
// reading its pixels: what the settings app shows of a picture chosen.
bool LoadPictureInfo(const std::wstring &id, File *out, std::wstring *why = nullptr);
// A shape as the library keeps it: the same shape always gives the same bytes. Empty when its sides are
// out of range or its pixels are not as many as they say.
std::vector<uint8_t> BuildShape(const Shape &shape);
// Whether `bytes` are a shape as the library keeps it: its header, each side 1 to kMaxShapeSide, and
// exactly as long as they say. Any pixel is allowed. `width` and `height` (optional) receive its size.
bool IsShapeFile(const uint8_t *bytes, size_t size, int *width = nullptr, int *height = nullptr, std::wstring *why = nullptr);
// What the library says of the shape `id` names, with `path` and `bytes` filled in, when its .ini and its
// .shape are there and administrators-only and the .shape, opened refusing links, has the header and the
// length its .ini's size gives it: what the lock screen asks before it counts on the shape.
bool LoadShapeInfo(const std::wstring &id, File *out, std::wstring *why = nullptr);
// The pixels of the shape file at `path`, which LoadShapeInfo gave, or a project's own: opened once, refusing
// links in the library and keeping writers out, checked as IsShapeFile checks it before its pixels are read.
// No decoder runs: the lock screen, which is only given the library's, reads it as SYSTEM. Without `pixels`, all
// but those.
bool ReadShape(const std::wstring &path, Shape *out, std::wstring *why = nullptr, bool pixels = true);
// What a web wallpaper's page may be given `id` as: a picture, a video or a sound the library keeps,
// likewise; empty when it keeps none. Its name there is PageName.
bool LoadForPage(const std::wstring &id, File *out, std::wstring *why = nullptr);
// The name a page knows a file it was given by: "<id>.<its extension>".
std::wstring PageName(const File &file);
// Every font file the library keeps that loads, in no particular order.
std::vector<File> Fonts();

}  // namespace animelogon::files
