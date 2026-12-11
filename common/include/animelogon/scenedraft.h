// A scene while it is being made in the settings app: its document as text, its pictures and masks as
// pixels, and what bends its layers (rig.h). The person's own files hold it (never the library), the renderer shows it as it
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
// The longest a rig's file can be (rig::kMaxBytes).
constexpr size_t kMaxRigBytes = 1020004;

enum class Format {
    Color,  // 4 bytes a pixel: B G R A, the colours not weighted by the alpha
    Mask,   // 1 byte a pixel: 0 where nothing is let through, 255 where everything is
    Rig,    // no pixels but a rig's file: one row as wide as it is long. It is named, kept and handed on as
            // pixels are, so that undo and the project's folder need not know of two kinds of things.
};

struct Pixels {
    Format format = Format::Color;
    int width = 0, height = 0;
    std::vector<uint8_t> bytes;  // rows top to bottom, no padding
};
using PixelsRef = std::shared_ptr<const Pixels>;

constexpr int BytesPerPixel(Format format) { return format == Format::Color ? 4 : 1; }

// The video memory pixels take while they are edited: as they are, with their mipmaps.
constexpr uint64_t VideoBytes(int width, int height, Format format) {
    uint64_t bytes = 0;
    if (format == Format::Rig) return 0;
    for (;; width = width > 1 ? width / 2 : 1, height = height > 1 ? height / 2 : 1) {
        bytes += (uint64_t)width * (uint64_t)height * (uint64_t)BytesPerPixel(format);
        if (width <= 1 && height <= 1) return bytes;
    }
}
// The most a draft's pictures and masks may take together: some twenty of 3840 x 2160, or three of
// 8192 x 8192. Compressed, a picture takes a quarter of it and a mask half, so whatever a draft holds
// fits what an imported scene may have (scenegraph::kMaxTextureBytes).
constexpr uint64_t kMaxVideoBytes = 1ull << 30;
// Whether the sizes are within the limits and `bytes` is as long as they say.
inline bool Valid(const Pixels &p) {
    if (p.format == Format::Rig) return p.height == 1 && p.width > 0 && (size_t)p.width <= kMaxRigBytes && p.bytes.size() == (size_t)p.width;
    return p.width > 0 && p.height > 0 && p.width <= kMaxSide && p.height <= kMaxSide &&
           p.bytes.size() == (size_t)p.width * (size_t)p.height * (size_t)BytesPerPixel(p.format);
}

// One moment of a draft.
struct State {
    // scene.xml as a package has it (scenegraph::Mode::Package), which scenegraph::Parse accepts.
    std::string document;
    // Every <image>, <mask> and <rig> of the document, by its id: the name of its pixels, the SHA-256 of their
    // format, size and bytes as 64 lowercase hex digits.
    std::map<std::wstring, std::wstring> pixels;
    bool operator==(const State &other) const { return document == other.document && pixels == other.pixels; }
};
using StateRef = std::shared_ptr<const State>;

// The pixels of a name, or null when there are none.
using Source = std::function<PixelsRef(const std::wstring &name)>;

}  // namespace animelogon::scenedraft
