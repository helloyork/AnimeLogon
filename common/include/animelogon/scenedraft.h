// A scene while it is being made in the settings app: its document as text, and its pictures and
// masks as pixels. The person's own files hold it (never the library), the renderer shows it as it
// changes, and it becomes a wallpaper only when it is imported like any other scene.
//
// Pixels are never changed once made and are named by what they hold. An edit makes new ones under a
// new name, so a moment of the draft is a few names beside its document: undo keeps many of them, and
// whoever shows or saves a draft sees what changed by comparing names.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace animelogon::scenedraft {

// A picture's or a mask's longer side.
constexpr int kMaxSide = 8192;

enum class Format {
    Color,  // 4 bytes a pixel: B G R A, the colours not weighted by the alpha
    Mask,   // 1 byte a pixel: 0 where nothing is let through, 255 where everything is
};

struct Pixels {
    Format format = Format::Color;
    int width = 0, height = 0;
    std::vector<uint8_t> bytes;  // rows top to bottom, no padding
};
using PixelsRef = std::shared_ptr<const Pixels>;

constexpr int BytesPerPixel(Format format) { return format == Format::Color ? 4 : 1; }
// Whether the sizes are within the limits and `bytes` is as long as they say.
inline bool Valid(const Pixels &p) {
    return p.width > 0 && p.height > 0 && p.width <= kMaxSide && p.height <= kMaxSide &&
           p.bytes.size() == (size_t)p.width * (size_t)p.height * (size_t)BytesPerPixel(p.format);
}

// One moment of a draft.
struct State {
    // scene.xml as a package has it (scenegraph::Mode::Package), which scenegraph::Parse accepts.
    std::string document;
    // Every <image> and <mask> of the document, by its id: the name of its pixels, the SHA-256 of their
    // format, size and bytes as 64 lowercase hex digits.
    std::map<std::wstring, std::wstring> pixels;
    bool operator==(const State &other) const { return document == other.document && pixels == other.pixels; }
};
using StateRef = std::shared_ptr<const State>;

// The pixels of a name, or null when there are none.
using Source = std::function<PixelsRef(const std::wstring &name)>;

}  // namespace animelogon::scenedraft
