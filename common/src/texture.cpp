#include "animelogon/texture.h"
#include <algorithm>

namespace animelogon::texture {
namespace {
void Put(std::vector<uint8_t> &out, uint32_t n) {
    for (int i = 0; i < 4; ++i) out.push_back((uint8_t)(n >> (8 * i)));
}
uint32_t U32(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
bool Fail(std::wstring *why, const wchar_t *s) { if (why) *why = s; return false; }
}  // namespace

bool Info::Whole() const {
    return !pictureWidth || (pictureWidth == usedWidth && pictureHeight == usedHeight && cropX == 0 && cropY == 0 &&
                             cropWidth == usedWidth && cropHeight == usedHeight);
}

uint32_t FullChain(uint32_t width, uint32_t height) {
    uint32_t n = 1, side = std::max(width, height);
    while (side > 1) { side >>= 1; ++n; }
    return n;
}

size_t HeaderBytes(const Info &info) { return info.Whole() ? kHeaderBytes : kMaxHeaderBytes; }

std::vector<Level> Layout(const Info &info) {
    std::vector<Level> out;
    size_t offset = HeaderBytes(info);
    for (uint32_t i = 0; i < info.levels; ++i) {
        Level l;
        l.width = std::max(1u, info.width >> i);
        l.height = std::max(1u, info.height >> i);
        if (info.format == Format::Rgba8) {
            l.rowPitch = l.width * 4;
            l.rows = l.height;
        } else {
            l.rowPitch = std::max(1u, (l.width + 3) / 4) * (info.format == Format::Bc7 ? 16 : 8);
            l.rows = std::max(1u, (l.height + 3) / 4);
        }
        l.offset = offset;
        l.bytes = (size_t)l.rowPitch * l.rows;
        offset += l.bytes;
        out.push_back(l);
    }
    return out;
}

std::vector<uint8_t> Header(const Info &info) {
    const bool whole = info.Whole();
    std::vector<uint8_t> out;
    Put(out, kMagic);
    Put(out, whole ? 1 : 2);
    Put(out, (uint32_t)info.format);
    Put(out, info.width);
    Put(out, info.height);
    Put(out, info.usedWidth);
    Put(out, info.usedHeight);
    Put(out, info.levels);
    Put(out, info.premultiplied ? 1u : 0u);
    Put(out, 0);
    if (!whole) {
        Put(out, info.pictureWidth);
        Put(out, info.pictureHeight);
        Put(out, info.cropX);
        Put(out, info.cropY);
        Put(out, info.cropWidth);
        Put(out, info.cropHeight);
    }
    return out;
}

bool Read(const uint8_t *bytes, size_t size, Info *info, std::vector<Level> *levels, std::wstring *why) {
    if (!bytes || size < kHeaderBytes) return Fail(why, L"texture too short");
    const uint32_t version = U32(bytes + 4);
    if (U32(bytes) != kMagic || (version != 1 && version != 2)) return Fail(why, L"not a texture");
    if (version == 2 && size < kMaxHeaderBytes) return Fail(why, L"texture too short");
    Info in;
    const uint32_t format = U32(bytes + 8);
    if (format < 1 || format > 3) return Fail(why, L"unknown texture format");
    in.format = (Format)format;
    in.width = U32(bytes + 12);
    in.height = U32(bytes + 16);
    in.usedWidth = U32(bytes + 20);
    in.usedHeight = U32(bytes + 24);
    in.levels = U32(bytes + 28);
    const uint32_t flags = U32(bytes + 32);
    if (in.width < 4 || in.height < 4 || in.width > kMaxSide || in.height > kMaxSide || in.width % 4 || in.height % 4)
        return Fail(why, L"bad texture size");
    if (in.usedWidth < 1 || in.usedHeight < 1 || in.usedWidth > in.width || in.usedHeight > in.height ||
        in.width - in.usedWidth >= 4 || in.height - in.usedHeight >= 4)
        return Fail(why, L"bad picture size");
    if (in.levels < 1 || in.levels > FullChain(in.width, in.height)) return Fail(why, L"bad level count");
    if (flags > 1 || U32(bytes + 36) != 0) return Fail(why, L"unknown texture flags");
    in.premultiplied = flags == 1;
    if (version == 2) {
        in.pictureWidth = U32(bytes + 40);
        in.pictureHeight = U32(bytes + 44);
        in.cropX = U32(bytes + 48);
        in.cropY = U32(bytes + 52);
        in.cropWidth = U32(bytes + 56);
        in.cropHeight = U32(bytes + 60);
        // The used pixels cover a part of the picture inside it, at most one stored pixel to each
        // of the picture's own: a picture is made smaller when imported, never larger.
        const uint64_t right = (uint64_t)in.cropX + in.cropWidth, bottom = (uint64_t)in.cropY + in.cropHeight;
        if (in.pictureWidth < 1 || in.pictureHeight < 1 || in.pictureWidth > kMaxPictureSide || in.pictureHeight > kMaxPictureSide ||
            in.cropWidth < in.usedWidth || in.cropHeight < in.usedHeight || right > in.pictureWidth || bottom > in.pictureHeight)
            return Fail(why, L"bad picture region");
        // A whole picture is written as version 1, so each texture has one form.
        if (in.Whole()) return Fail(why, L"bad picture region");
    }
    auto layout = Layout(in);
    if (layout.back().offset + layout.back().bytes != size) return Fail(why, L"texture length does not match");
    if (info) *info = in;
    if (levels) *levels = std::move(layout);
    return true;
}

}  // namespace animelogon::texture
