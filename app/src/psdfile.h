// Reading a Photoshop file (.psd, and the large document format .psb) that anyone may have made: its
// layers, groups, masks and the picture Photoshop stored of all of them together, for a new project in the
// Editor (psdproject.h). Only the settings app reads one, as the signed-in person.
//
// What is taken: RGB and greyscale at 8 or 16 bits a channel, grey read as the same value in red, green and
// blue, which loses nothing; layers of pixels, with their names, order, visibility,
// opacity, blend mode, clipping and masks; groups, as groups; text and smart objects by the pixels the file
// keeps of them. What is refused, before any pixel is read: every other colour mode (bitmap, indexed,
// CMYK, multichannel, duotone, Lab) and 1 or 32 bits a channel, each said by name. What is read
// but not drawn is told by the layer (Layer::styled and the rest), for whoever turns it into layers to say.
//
// Everything is checked against the bytes there are: every length before it is used, every count and size
// against limits of its own, run-length rows against the row they make, deflate streams as inflate.h does.
// A file that does not hold together is refused as damaged, never read past.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace app::psd {

// Larger than any of these, a document is refused.
constexpr int kMaxSide = 300000;                    // what the large document format allows
constexpr uint64_t kMaxPixels = 1ull << 30;         // the canvas, width times height
constexpr size_t kMaxLayers = 8000;                 // Photoshop's own limit, groups' records counted
constexpr size_t kMaxNesting = 32;                  // groups in groups
constexpr size_t kMaxChannels = 64;                 // a layer's, its masks counted
constexpr uint64_t kMaxFileBytes = 4ull << 30;

enum class Problem {
    None,
    NotPsd,     // it does not begin as one
    Damaged,    // it begins as one but does not hold together
    Mode,       // a colour mode other than RGB or greyscale: Document::mode says which
    Depth,      // 1 or 32 bits a channel: Document::depth says which
    TooLarge,   // the canvas is over kMaxPixels, or a side over kMaxSide
    TooMany,    // more than kMaxLayers layers, or groups nested deeper than kMaxNesting
};

// Pixels from `top` and `left` up to, not including, `bottom` and `right`.
struct Rect {
    int top = 0, left = 0, bottom = 0, right = 0;
    int width() const { return right - left; }
    int height() const { return bottom - top; }
    bool empty() const { return right <= left || bottom <= top; }
    Rect And(const Rect &o) const;
    bool operator==(const Rect &o) const { return top == o.top && left == o.left && bottom == o.bottom && right == o.right; }
};

// The four letters Photoshop names a blend mode by, as a number: 'norm', 'mul ', 'pass' ...
constexpr uint32_t Key(const char (&k)[5]) { return (uint32_t)(uint8_t)k[0] << 24 | (uint32_t)(uint8_t)k[1] << 16 | (uint32_t)(uint8_t)k[2] << 8 | (uint8_t)k[3]; }

// Where one channel of a layer is in the file: from its compression word on.
struct Channel {
    int id = 0;  // 0 red, 1 green, 2 blue, -1 transparency, -2 the layer's mask, -3 its mask beside a vector mask
    uint64_t offset = 0, size = 0;
};

struct Mask {
    bool present = false;   // the layer has a mask of pixels
    bool disabled = false;  // switched off in Photoshop, so it changes nothing
    Rect rect;
    uint8_t outside = 0;    // its value beyond the rectangle
    int channel = -1;       // its channel's index in Layer::channels
};

enum class Kind {
    Pixels,
    Group,
    Text,        // drawn from the pixels the file keeps of the text
    Smart,       // a smart object, the same
    Adjustment,  // an adjustment layer, which has no pixels of its own
    Fill,        // a fill layer (a colour, a gradient, a pattern), the same
};

struct Layer {
    std::wstring name;
    Kind kind = Kind::Pixels;
    Rect rect;
    std::vector<Channel> channels;
    uint32_t blend = Key("norm");  // a group's own mode, 'pass' for pass through
    uint8_t opacity = 255, fill = 255;
    bool clipped = false;  // clipped to the layer under it
    bool hidden = false;
    // Read but not drawn: layer styles (shadows, strokes ...), a vector mask, "blend if" ranges.
    bool styled = false, vector = false, ranges = false;
    Mask mask;
    std::vector<Layer> children;  // a group's, from the bottom up
};

// The colour modes taken, as the file numbers them.
constexpr int kGray = 1, kRgb = 3;

struct Document {
    bool big = false;  // the large document format
    int width = 0, height = 0, depth = 0, mode = 0, channels = 0;
    // The picture of all the layers together that the file keeps, when it has a real one, and whether the
    // channel after its colours is the transparency.
    bool composite = false, compositeAlpha = false;
    uint64_t compositeAt = 0;  // where it begins: its compression word
    std::vector<Layer> layers;  // from the bottom up
};

// How many channels a document's colours take: one for grey, three for RGB.
inline int Colors(const Document &d) { return d.mode == kGray ? 1 : 3; }

// Reads the structure of the file: no pixels yet. `bytes` must outlive whatever is decoded of it.
Problem Read(const uint8_t *bytes, size_t size, Document *out);

// What is decoded is put on a grid of the canvas made smaller (never larger) by `scale`: the canvas is
// `width` x `height` of it, and each of its pixels is the average of what of the canvas it covers.
struct Grid {
    int width = 0, height = 0;
    static Grid For(const Document &d, double scale);
    double across(const Document &d) const { return (double)width / d.width; }
    double down(const Document &d) const { return (double)height / d.height; }
};

// Pixels on the grid: `at` is where they are on it, and they are `at.width()` x `at.height()`.
struct Picture {
    Rect at;
    std::vector<uint8_t> bgra;  // B G R A, the colours not weighted by the alpha
};
struct Plane {
    Rect at;
    std::vector<uint8_t> values;
    uint8_t outside = 255;  // beyond `at`
};

// Whether to go on: false makes a decode stop and fail.
using Going = const std::atomic<bool> *;

// A layer's pixels with its own mask applied, cut to the canvas and to what is not transparent: none
// (an empty `at`) when nothing is left. False when its data is damaged, or `cancel` was set.
bool DecodeLayer(const uint8_t *bytes, size_t size, const Document &d, const Layer &layer, const Grid &grid, Picture *out,
                 Going cancel = nullptr);
// A group's or a layer's mask on the grid: everything (255 everywhere) when it has none, or it is off.
bool DecodeMask(const uint8_t *bytes, size_t size, const Document &d, const Layer &layer, const Grid &grid, Plane *out,
                Going cancel = nullptr);
// The picture the file keeps of everything, over white. False when it has none or it is damaged.
bool DecodeComposite(const uint8_t *bytes, size_t size, const Document &d, const Grid &grid, Picture *out, Going cancel = nullptr);

// The work decoding every layer takes, in pixels of the rows read: what a file asks of the processor
// before anything is drawn, and is refused for beyond a limit of the caller's.
uint64_t WorkOf(const Document &d);

}  // namespace app::psd
