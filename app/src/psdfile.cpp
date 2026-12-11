#include "psdfile.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>
#include <memory>

#include "inflate.h"

namespace app::psd {

Rect Rect::And(const Rect &o) const {
    Rect r{std::max(top, o.top), std::max(left, o.left), std::min(bottom, o.bottom), std::min(right, o.right)};
    return r.empty() ? Rect{} : r;
}

Grid Grid::For(const Document &d, double scale) {
    scale = std::clamp(scale, 1e-6, 1.0);
    Grid g;
    g.width = std::max(1, (int)std::lround(d.width * scale));
    g.height = std::max(1, (int)std::lround(d.height * scale));
    return g;
}

namespace {

// Big-endian numbers from `at` up to `end` of the file. A read past `end` reads nothing, gives 0 and
// leaves the reader bad for good.
struct Reader {
    const uint8_t *data = nullptr;
    uint64_t at = 0, end = 0;
    bool bad = false;

    bool Has(uint64_t n) const { return !bad && n <= end - at; }
    bool Skip(uint64_t n) {
        if (!Has(n)) return Fail();
        at += n;
        return true;
    }
    uint64_t U(int n) {
        if (!Has((uint64_t)n)) return Fail(), 0;
        uint64_t v = 0;
        for (int i = 0; i < n; ++i) v = v << 8 | data[at + i];
        at += (uint64_t)n;
        return v;
    }
    uint8_t U8() { return (uint8_t)U(1); }
    uint16_t U16() { return (uint16_t)U(2); }
    uint32_t U32() { return (uint32_t)U(4); }
    int16_t S16() { return (int16_t)U16(); }
    int32_t S32() { return (int32_t)U32(); }
    // A section's length, eight bytes in the large document format.
    uint64_t Length(bool big) { return U(big ? 8 : 4); }
    // The `n` bytes from here as a reader of their own; this one goes past them.
    Reader Part(uint64_t n) {
        Reader part{data, at, at, true};
        if (!Has(n)) return Fail(), part;
        part = {data, at, at + n, false};
        at += n;
        return part;
    }
    bool Fail() {
        bad = true;
        return false;
    }
};

// Keys whose length takes eight bytes in the large document format.
bool LongKey(uint32_t key) {
    for (const char *k : {"LMsk", "Lr16", "Lr32", "Layr", "Mt16", "Mt32", "Mtrn", "Alph", "FMsk", "lnk2", "FEid", "FXid", "PxSD", "lnkE", "lnk3"})
        if (key == Key(*reinterpret_cast<const char(*)[5]>(k))) return true;
    return false;
}

constexpr uint32_t kSig = Key("8BIM"), kSig64 = Key("8B64");

// The tagged blocks from here to the end of `r`, each given to `each(key, part)`; false when one is longer
// than what holds it. Writers pad blocks to two or to four bytes, or not at all: the next is looked for in
// the three bytes after one. Anything after the last that is not a block is left.
template <class F> bool Blocks(Reader &r, bool big, F &&each) {
    while (r.Has(12)) {
        const uint32_t sig = r.U32();
        if (sig != kSig && sig != kSig64) break;
        const uint32_t key = r.U32();
        const uint64_t length = r.Length(big && LongKey(key));
        if (r.bad || !r.Has(length)) return false;
        Reader part = r.Part(length);
        if (!each(key, part)) return false;
        for (int pad = 0; pad < 4; ++pad) {
            if (!r.Has((uint64_t)pad + 4)) break;
            const uint8_t *p = r.data + r.at + pad;
            const uint32_t next = (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
            if (next == kSig || next == kSig64) {
                r.Skip((uint64_t)pad);
                break;
            }
        }
    }
    return true;
}

bool ReadRect(Reader &r, Rect *out) {
    const int top = r.S32(), left = r.S32(), bottom = r.S32(), right = r.S32();
    if (r.bad) return false;
    // A layer may reach far beyond the canvas, but not beyond what any document can be.
    constexpr int kFar = 4 * kMaxSide;
    if (top < -kFar || left < -kFar || bottom > kFar || right > kFar || bottom < top || right < left) return false;
    *out = {top, left, bottom, right};
    return true;
}

std::wstring Wide(const uint8_t *bytes, size_t n, UINT codePage) {
    if (!n) return {};
    const int len = MultiByteToWideChar(codePage, codePage == CP_UTF8 ? MB_ERR_INVALID_CHARS : 0, (const char *)bytes, (int)n, nullptr, 0);
    if (len <= 0) return {};
    std::wstring s((size_t)len, L'\0');
    MultiByteToWideChar(codePage, codePage == CP_UTF8 ? MB_ERR_INVALID_CHARS : 0, (const char *)bytes, (int)n, s.data(), len);
    return s;
}

// What a layer record says of its mask, and of the one beside a vector mask ("real").
struct MaskData {
    bool user = false, real = false;
    Rect rect, realRect;
    uint8_t outside = 0, realOutside = 0, flags = 0, realFlags = 0;
};

bool ReadMask(Reader m, MaskData *out) {
    if (m.end == m.at) return true;
    if (!m.Has(18)) return false;
    if (!ReadRect(m, &out->rect)) return false;
    out->outside = m.U8();
    out->flags = m.U8();
    out->user = true;
    if (m.end - m.at <= 2) return true;  // 20 bytes: two of padding
    if (out->flags & 0x10) {
        const uint8_t which = m.U8();
        if (which & 1) m.Skip(1);
        if (which & 2) m.Skip(8);
        if (which & 4) m.Skip(1);
        if (which & 8) m.Skip(8);
    }
    if (!m.Has(18)) return !m.bad;
    out->realFlags = m.U8();
    out->realOutside = m.U8();
    if (!ReadRect(m, &out->realRect)) return false;
    out->real = true;
    return true;
}

// One layer record; `Kind::Group` for a group's own record, and `divider` for the record that marks where
// a group's layers begin.
bool ReadRecord(Reader &r, bool big, Layer *l, bool *divider) {
    *divider = false;
    if (!ReadRect(r, &l->rect)) return false;
    const uint16_t channels = r.U16();
    if (r.bad || channels > kMaxChannels) return false;
    for (uint16_t i = 0; i < channels; ++i) {
        Channel c;
        c.id = r.S16();
        c.size = r.Length(big);
        if (r.bad || c.id < -3 || c.id > 55) return false;
        l->channels.push_back(c);
    }
    if (r.U32() != kSig) return false;
    l->blend = r.U32();
    l->opacity = r.U8();
    l->clipped = r.U8() != 0;
    const uint8_t flags = r.U8();
    l->hidden = (flags & 2) != 0;
    r.Skip(1);
    const uint32_t extraLength = r.U32();
    Reader x = r.Part(extraLength);
    if (r.bad) return false;

    MaskData mask;
    if (!ReadMask(x.Part(x.U32()), &mask) || x.bad) return false;
    Reader ranges = x.Part(x.U32());
    if (x.bad) return false;
    // Each range is four bytes: everything is 0, 0, 255, 255 (black low and high, white low and high).
    while (ranges.Has(4))
        if (ranges.U32() != 0x0000FFFFu) l->ranges = true;
    const uint8_t nameLength = x.U8();
    if (!x.Has(nameLength)) return false;
    l->name = Wide(x.data + x.at, nameLength, CP_UTF8);
    if (l->name.empty() && nameLength) l->name = Wide(x.data + x.at, nameLength, CP_ACP);
    // Padded so that its length byte and itself take a multiple of four.
    const uint64_t padded = ((uint64_t)nameLength + 1 + 3) / 4 * 4 - 1;
    if (!x.Skip(std::min<uint64_t>(padded, x.end - x.at))) return false;

    int section = 0;
    const bool read = Blocks(x, big, [&](uint32_t key, Reader &b) {
        if (key == Key("luni")) {
            const uint32_t n = b.U32();
            if (b.bad || !b.Has((uint64_t)n * 2)) return false;
            std::wstring name;
            for (uint32_t i = 0; i < n; ++i) name.push_back((wchar_t)b.U16());
            while (!name.empty() && name.back() == 0) name.pop_back();
            if (!name.empty()) l->name = std::move(name);
        } else if (key == Key("lsct") || key == Key("lsdk")) {
            section = (int)b.U32();
            if (b.Has(8) && b.U32() == kSig) l->blend = b.U32();
        } else if (key == Key("iOpa")) {
            if (b.Has(1)) l->fill = b.U8();
        } else if (key == Key("TySh") || key == Key("tySh")) {
            l->kind = Kind::Text;
        } else if (key == Key("SoLd") || key == Key("PlLd") || key == Key("SoLE") || key == Key("plLd")) {
            l->kind = Kind::Smart;
        } else if (key == Key("SoCo") || key == Key("GdFl") || key == Key("PtFl")) {
            l->kind = Kind::Fill;
        } else if (key == Key("lfx2") || key == Key("lrFX") || key == Key("lmfx")) {
            l->styled = true;
        } else if (key == Key("vmsk") || key == Key("vsms")) {
            l->vector = true;
        } else {
            for (const char *k : {"levl", "curv", "brit", "blnc", "blwh", "hue ", "hue2", "selc", "thrs", "nvrt", "post", "mixr", "grdm",
                                  "phfl", "expA", "vibA", "clrL", "CgEd"})
                if (key == Key(*reinterpret_cast<const char(*)[5]>(k))) l->kind = Kind::Adjustment;
        }
        return true;
    });
    if (!read) return false;
    if (section == 1 || section == 2) l->kind = Kind::Group;
    *divider = section == 3;

    // Its mask: the one beside a vector mask when it has both.
    for (size_t i = 0; i < l->channels.size(); ++i) {
        const int id = l->channels[i].id;
        if (id == -3 && mask.real) {
            l->mask = {true, (mask.realFlags & 2) != 0, mask.realRect, mask.realOutside, (int)i};
            break;
        }
        if (id == -2 && mask.user) l->mask = {true, (mask.flags & 2) != 0, mask.rect, mask.outside, (int)i};
    }
    return true;
}

// The layers of a block of layer information (the section's own, or "Lr16"/"Layr"), from the bottom up.
Problem ReadLayers(Reader r, bool big, Document *d, bool *transparentComposite) {
    const int16_t count = r.S16();
    if (r.bad) return Problem::Damaged;
    *transparentComposite = count < 0;
    const size_t n = (size_t)std::abs((int)count);
    if (n > kMaxLayers) return Problem::TooMany;
    std::vector<Layer> records(n);
    std::vector<bool> dividers(n);
    for (size_t i = 0; i < n; ++i) {
        bool divider = false;
        if (!ReadRecord(r, big, &records[i], &divider)) return Problem::Damaged;
        dividers[i] = divider;
    }
    // The channels' data follows, layer by layer, channel by channel.
    for (Layer &l : records)
        for (Channel &c : l.channels) {
            if (!r.Has(c.size)) return Problem::Damaged;
            c.offset = r.at;
            r.Skip(c.size);
        }
    // Groups from the flat list: a divider opens one, and the group's own record, over its layers, closes it.
    std::vector<std::vector<Layer>> open(1);
    for (size_t i = 0; i < n; ++i) {
        if (dividers[i]) {
            if (open.size() > kMaxNesting) return Problem::TooMany;
            open.emplace_back();
        } else if (records[i].kind == Kind::Group) {
            // A group closed that was never opened holds nothing.
            if (open.size() < 2) continue;
            records[i].children = std::move(open.back());
            open.pop_back();
            open.back().push_back(std::move(records[i]));
        } else {
            open.back().push_back(std::move(records[i]));
        }
    }
    // Layers of a group never closed belong to what holds it.
    while (open.size() > 1) {
        std::vector<Layer> left = std::move(open.back());
        open.pop_back();
        for (Layer &l : left) open.back().push_back(std::move(l));
    }
    d->layers = std::move(open.front());
    return Problem::None;
}

}  // namespace

Problem Read(const uint8_t *bytes, size_t size, Document *out) {
    *out = {};
    Document d;
    if (size < 26 || memcmp(bytes, "8BPS", 4) != 0) return Problem::NotPsd;
    if ((uint64_t)size > kMaxFileBytes) return Problem::TooLarge;
    Reader r{bytes, 4, size};
    const uint16_t version = r.U16();
    if (version != 1 && version != 2) return Problem::NotPsd;
    d.big = version == 2;
    r.Skip(6);
    d.channels = r.U16();
    d.height = (int)std::min<uint32_t>(r.U32(), INT32_MAX);
    d.width = (int)std::min<uint32_t>(r.U32(), INT32_MAX);
    d.depth = r.U16();
    d.mode = r.U16();
    const int most = d.big ? kMaxSide : 30000;
    if (r.bad || d.channels < 1 || d.channels > 56 || d.width < 1 || d.height < 1 || d.width > most || d.height > most) return Problem::Damaged;
    *out = d;  // so that a refusal can say what it was
    if (d.mode != kRgb && d.mode != kGray) return Problem::Mode;
    if (d.depth != 8 && d.depth != 16) return d.depth == 1 || d.depth == 32 ? Problem::Depth : Problem::Damaged;
    if (d.channels < Colors(d)) return Problem::Damaged;
    if ((uint64_t)d.width * (uint64_t)d.height > kMaxPixels) return Problem::TooLarge;

    r.Part(r.U32());  // the colour mode's data: none for RGB or grey
    Reader resources = r.Part(r.U32());
    if (r.bad) return Problem::Damaged;
    bool merged = true;
    while (resources.Has(12)) {
        const uint32_t sig = resources.U32();
        if (sig != kSig && sig != Key("MeSa") && sig != Key("AgHg") && sig != Key("PHUT") && sig != Key("DCSR")) break;
        const uint16_t id = resources.U16();
        const uint8_t nameLength = resources.U8();
        resources.Skip(nameLength + ((nameLength + 1) & 1));
        const uint32_t length = resources.U32();
        Reader block = resources.Part(length);
        resources.Skip(std::min<uint64_t>(length & 1, resources.end - resources.at));
        if (resources.bad) break;
        // Version info: whether the file keeps a real picture of all the layers ("maximize compatibility").
        if (id == 1057 && block.Has(5)) {
            block.U32();
            merged = block.U8() != 0;
        }
    }

    Reader layersAndMasks = r.Part(r.Length(d.big));
    if (r.bad) return Problem::Damaged;
    bool transparent = false;
    if (layersAndMasks.Has(1)) {
        Reader info = layersAndMasks.Part(layersAndMasks.Length(d.big));
        if (layersAndMasks.bad) return Problem::Damaged;
        if (info.Has(2)) {
            if (const Problem p = ReadLayers(info, d.big, &d, &transparent); p != Problem::None) return p;
        }
        layersAndMasks.Part(layersAndMasks.U32());  // the global mask
        // Documents of 16 bits a channel keep their layers in a block of their own here.
        Problem found = Problem::None;
        if (!layersAndMasks.bad)
            Blocks(layersAndMasks, d.big, [&](uint32_t key, Reader &b) {
                if ((key == Key("Lr16") || key == Key("Layr")) && d.layers.empty() && b.Has(2)) found = ReadLayers(b, d.big, &d, &transparent);
                return found == Problem::None;
            });
        if (found != Problem::None) return found;
    }
    d.compositeAt = r.at;
    d.composite = merged && r.Has(2);
    // The channel after the colours is the transparency only when the layer count says so; otherwise it is a saved
    // selection.
    d.compositeAlpha = d.channels > Colors(d) && transparent;
    *out = std::move(d);
    return Problem::None;
}

namespace {

// Packed bits (PackBits) into `want` bytes. Bytes after them in the row are left.
bool Unpack(const uint8_t *src, size_t n, uint8_t *dst, size_t want) {
    size_t i = 0, o = 0;
    while (o < want) {
        if (i >= n) return false;
        const int8_t h = (int8_t)src[i++];
        if (h >= 0) {
            const size_t c = (size_t)h + 1;
            if (c > n - i || c > want - o) return false;
            memcpy(dst + o, src + i, c);
            i += c;
            o += c;
        } else if (h != -128) {
            const size_t c = (size_t)(1 - h);
            if (i >= n || c > want - o) return false;
            memset(dst + o, src[i++], c);
            o += c;
        }
    }
    return true;
}

// The rows of one channel, one after another.
class Rows {
public:
    // The rows' size: `width` x `height` samples of `bytesPerSample` bytes.
    void Size(int width, int height, int bytesPerSample) {
        width_ = width;
        height_ = height;
        rowBytes_ = (size_t)width * bytesPerSample;
        bytes_ = bytesPerSample;
    }
    // A layer's channel, `width` x `height` (its layer's or its mask's rectangle).
    bool OpenChannel(const uint8_t *file, const Channel &c, int width, int height, int bytesPerSample, bool big) {
        Size(width, height, bytesPerSample);
        if (width <= 0 || height <= 0) return true;
        if (c.size < 2) return false;
        const uint8_t *p = file + c.offset;
        const int compression = p[0] << 8 | p[1];
        return Begin(compression, p + 2, c.size - 2, nullptr, big);
    }
    // One channel of the picture of everything: run-length rows have their lengths in `counts`, all the
    // channels' together, and `data` is where this channel's first row begins.
    bool Begin(int compression, const uint8_t *data, uint64_t size, const uint8_t *counts, bool big) {
        compression_ = compression;
        data_ = data;
        size_ = size;
        switch (compression) {
        case 0:
            return (uint64_t)rowBytes_ * height_ <= size;
        case 1: {
            const int each = big ? 4 : 2;
            const uint64_t table = (uint64_t)height_ * each;
            if (!counts) {
                if (table > size) return false;
                counts = data;
                data_ += table;
                size_ -= table;
            }
            counts_.resize((size_t)height_);
            uint64_t all = 0;
            for (int y = 0; y < height_; ++y) {
                const uint8_t *q = counts + (size_t)y * each;
                counts_[(size_t)y] = big ? (uint32_t)q[0] << 24 | (uint32_t)q[1] << 16 | (uint32_t)q[2] << 8 | q[3] : (uint32_t)(q[0] << 8 | q[1]);
                all += counts_[(size_t)y];
            }
            return all <= size_;
        }
        case 2:
        case 3:
            zip_ = std::make_unique<inflate::Stream>(data_, (size_t)size_);
            return true;
        default:
            return false;
        }
    }
    // The span of bytes this channel's rows take, run-length ones: for the channel after it.
    uint64_t Taken() const {
        uint64_t all = 0;
        for (uint32_t c : counts_) all += c;
        return all;
    }
    bool Next(uint8_t *row) {
        if (y_ >= height_) return false;
        ++y_;
        switch (compression_) {
        case 0:
            memcpy(row, data_ + at_, rowBytes_);
            at_ += rowBytes_;
            return true;
        case 1: {
            const uint32_t n = counts_[(size_t)y_ - 1];
            const bool ok = Unpack(data_ + at_, n, row, rowBytes_);
            at_ += n;
            return ok;
        }
        default: {
            if (!zip_->Read(row, rowBytes_)) return false;
            if (compression_ == 3) {
                // Each sample is written as what it adds to the one before it in the row.
                if (bytes_ == 1)
                    for (size_t i = 1; i < rowBytes_; ++i) row[i] = (uint8_t)(row[i] + row[i - 1]);
                else
                    for (size_t i = 2; i + 1 < rowBytes_; i += 2) {
                        const uint16_t v = (uint16_t)((row[i] << 8 | row[i + 1]) + (row[i - 2] << 8 | row[i - 1]));
                        row[i] = (uint8_t)(v >> 8);
                        row[i + 1] = (uint8_t)v;
                    }
            }
            return true;
        }
        }
    }
    bool Skip(int n, std::vector<uint8_t> *scratch) {
        for (; n > 0; --n) {
            if (compression_ == 0) {
                if (y_ >= height_) return false;
                ++y_;
                at_ += rowBytes_;
            } else if (compression_ == 1) {
                if (y_ >= height_) return false;
                at_ += counts_[(size_t)y_++];
            } else {
                scratch->resize(rowBytes_);
                if (!Next(scratch->data())) return false;
            }
        }
        return true;
    }

private:
    int width_ = 0, height_ = 0, y_ = 0, bytes_ = 1, compression_ = 0;
    size_t rowBytes_ = 0;
    const uint8_t *data_ = nullptr;
    uint64_t size_ = 0, at_ = 0;
    std::vector<uint32_t> counts_;
    std::unique_ptr<inflate::Stream> zip_;
};

float Sample(const uint8_t *row, int x, int bytes) {
    return bytes == 1 ? row[x] * (1.0f / 255) : (float)(row[2 * x] << 8 | row[2 * x + 1]) * (1.0f / 65535);
}

// Rows of the canvas, their colours weighted by their alpha, averaged onto the grid.
class Resample {
public:
    Resample(const Rect &in, double across, double down) : in_(in), across_(across), down_(down) {
        identity_ = across >= 1 && down >= 1;
        out_ = identity_ ? in
                         : Rect{(int)std::floor(in.top * down), (int)std::floor(in.left * across), (int)std::ceil(in.bottom * down - 1e-9),
                                (int)std::ceil(in.right * across - 1e-9)};
        if (out_.empty()) out_ = Rect{out_.top, out_.left, out_.top + 1, out_.left + 1};
        picture_.at = out_;
        picture_.bgra.assign((size_t)out_.width() * out_.height() * 4, 0);
        if (identity_) return;
        columns_.resize((size_t)in.width());
        for (int x = in.left; x < in.right; ++x) {
            const double a = x * across, b = (x + 1) * across;
            const int first = std::clamp((int)std::floor(a), out_.left, out_.right - 1);
            Column &c = columns_[(size_t)(x - in.left)];
            c.at = first - out_.left;
            c.first = (float)(std::min<double>(first + 1, b) - a);
            c.second = c.at + 1 < out_.width() ? (float)(b - a) - c.first : 0;
        }
        rows_[0].assign((size_t)out_.width() * 4, 0);
        rows_[1].assign((size_t)out_.width() * 4, 0);
        base_ = out_.top;
    }

    // Row `y` of the canvas from `in.left`: four floats a pixel, the colours weighted by the alpha.
    void Row(int y, const float *rgba) {
        if (identity_) {
            uint8_t *to = &picture_.bgra[(size_t)(y - out_.top) * out_.width() * 4];
            for (int x = 0; x < in_.width(); ++x, rgba += 4, to += 4) Put(rgba, to);
            return;
        }
        const double a = y * down_, b = (y + 1) * down_;
        const int first = (int)std::floor(a);
        while (base_ < first) Flush();
        const float w0 = (float)(std::min<double>(first + 1, b) - a), w1 = (float)(b - a) - w0;
        for (int x = 0; x < in_.width(); ++x) {
            const Column &c = columns_[(size_t)x];
            const float *p = rgba + (size_t)x * 4;
            for (int r = 0; r < 2; ++r) {
                const float wy = r ? w1 : w0;
                if (wy <= 0) continue;
                float *q = &rows_[r][(size_t)c.at * 4];
                for (int k = 0; k < 4; ++k) q[k] += p[k] * c.first * wy;
                if (c.second > 0)
                    for (int k = 0; k < 4; ++k) q[4 + k] += p[k] * c.second * wy;
            }
        }
    }

    Picture Finish() {
        if (!identity_)
            while (base_ < out_.bottom) Flush();
        return std::move(picture_);
    }

private:
    struct Column {
        int at = 0;
        float first = 0, second = 0;
    };
    static void Put(const float *p, uint8_t *to) {
        const float a = std::min(p[3], 1.0f);
        if (a <= 0) {
            to[0] = to[1] = to[2] = to[3] = 0;
            return;
        }
        to[0] = (uint8_t)std::lround(std::clamp(p[2] / a, 0.0f, 1.0f) * 255);
        to[1] = (uint8_t)std::lround(std::clamp(p[1] / a, 0.0f, 1.0f) * 255);
        to[2] = (uint8_t)std::lround(std::clamp(p[0] / a, 0.0f, 1.0f) * 255);
        to[3] = (uint8_t)std::lround(a * 255);
    }
    void Flush() {
        if (base_ >= out_.top && base_ < out_.bottom) {
            uint8_t *to = &picture_.bgra[(size_t)(base_ - out_.top) * out_.width() * 4];
            for (int x = 0; x < out_.width(); ++x) Put(&rows_[0][(size_t)x * 4], to + (size_t)x * 4);
        }
        std::swap(rows_[0], rows_[1]);
        std::fill(rows_[1].begin(), rows_[1].end(), 0.0f);
        ++base_;
    }

    Rect in_, out_;
    double across_, down_;
    bool identity_ = true;
    std::vector<Column> columns_;
    std::vector<float> rows_[2];
    int base_ = 0;
    Picture picture_;
};

// What of a picture is not transparent, and nothing when none is.
void Trim(Picture *p) {
    const int w = p->at.width(), h = p->at.height();
    int top = h, left = w, bottom = -1, right = -1;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            if (p->bgra[((size_t)y * w + x) * 4 + 3]) {
                top = std::min(top, y), bottom = std::max(bottom, y);
                left = std::min(left, x), right = std::max(right, x);
            }
    if (bottom < 0) {
        *p = {};
        return;
    }
    if (top == 0 && left == 0 && bottom == h - 1 && right == w - 1) return;
    const int nw = right - left + 1, nh = bottom - top + 1;
    std::vector<uint8_t> cut((size_t)nw * nh * 4);
    for (int y = 0; y < nh; ++y) memcpy(&cut[(size_t)y * nw * 4], &p->bgra[((size_t)(y + top) * w + left) * 4], (size_t)nw * 4);
    p->at = {p->at.top + top, p->at.left + left, p->at.top + bottom + 1, p->at.left + right + 1};
    p->bgra = std::move(cut);
}

const Channel *ChannelOf(const Layer &l, int id) {
    for (const Channel &c : l.channels)
        if (c.id == id) return &c;
    return nullptr;
}

bool Stopped(Going cancel) { return cancel && cancel->load(); }

}  // namespace

bool DecodeLayer(const uint8_t *bytes, size_t size, const Document &d, const Layer &layer, const Grid &grid, Picture *out, Going cancel) {
    (void)size;
    *out = {};
    const Rect canvas{0, 0, d.height, d.width};
    Rect r = layer.rect.And(canvas);
    const Mask &m = layer.mask;
    const bool masked = m.present && !m.disabled;
    if (masked && m.outside == 0) r = r.And(m.rect);
    if (r.empty()) return true;
    const int bytesPer = d.depth / 8;
    // Red, green, blue and the transparency; a grey file's one colour is read once and stands for all three.
    const bool grey = Colors(d) == 1;
    const int ids[4] = {0, 1, 2, -1}, from[3] = {0, grey ? 0 : 1, grey ? 0 : 2};
    Rows rows[4];
    bool has[4]{};
    std::vector<uint8_t> line[4], scratch;
    for (int i = 0; i < 4; ++i) {
        if (grey && (i == 1 || i == 2)) continue;
        const Channel *c = ChannelOf(layer, ids[i]);
        if (!c || c->size < 2) continue;
        if (!rows[i].OpenChannel(bytes, *c, layer.rect.width(), layer.rect.height(), bytesPer, d.big)) return false;
        if (!rows[i].Skip(r.top - layer.rect.top, &scratch)) return false;
        has[i] = true;
        line[i].resize((size_t)layer.rect.width() * bytesPer);
    }
    Rows maskRows;
    std::vector<uint8_t> maskLine;
    const Channel *mc = masked && m.channel >= 0 ? &layer.channels[(size_t)m.channel] : nullptr;
    bool maskHas = false;
    int maskNext = m.rect.top;
    if (mc && mc->size >= 2 && !m.rect.empty()) {
        if (!maskRows.OpenChannel(bytes, *mc, m.rect.width(), m.rect.height(), bytesPer, d.big)) return false;
        maskHas = true;
        maskLine.resize((size_t)m.rect.width() * bytesPer);
    }
    Resample resample(r, grid.across(d), grid.down(d));
    std::vector<float> rgba((size_t)r.width() * 4);
    for (int y = r.top; y < r.bottom; ++y) {
        if (Stopped(cancel)) return false;
        for (int i = 0; i < 4; ++i)
            if (has[i] && !rows[i].Next(line[i].data())) return false;
        const bool maskRow = maskHas && y >= m.rect.top && y < m.rect.bottom;
        if (maskRow) {
            if (!maskRows.Skip(y - maskNext, &scratch) || !maskRows.Next(maskLine.data())) return false;
            maskNext = y + 1;
        }
        const float outside = m.outside / 255.0f;
        for (int x = r.left; x < r.right; ++x) {
            const int lx = x - layer.rect.left;
            float a = has[3] ? Sample(line[3].data(), lx, bytesPer) : 1.0f;
            if (masked) a *= maskRow && x >= m.rect.left && x < m.rect.right ? Sample(maskLine.data(), x - m.rect.left, bytesPer) : outside;
            float *p = &rgba[(size_t)(x - r.left) * 4];
            for (int k = 0; k < 3; ++k) p[k] = (has[from[k]] ? Sample(line[from[k]].data(), lx, bytesPer) : 0.0f) * a;
            p[3] = a;
        }
        resample.Row(y, rgba.data());
    }
    *out = resample.Finish();
    Trim(out);
    return true;
}

bool DecodeMask(const uint8_t *bytes, size_t size, const Document &d, const Layer &layer, const Grid &grid, Plane *out, Going cancel) {
    (void)size;
    *out = {};
    const Mask &m = layer.mask;
    if (!m.present || m.disabled || m.channel < 0) return true;
    out->outside = m.outside;
    const Rect canvas{0, 0, d.height, d.width};
    const Rect r = m.rect.And(canvas);
    if (r.empty()) return true;
    const int bytesPer = d.depth / 8;
    Rows rows;
    std::vector<uint8_t> line((size_t)m.rect.width() * bytesPer), scratch;
    const Channel &c = layer.channels[(size_t)m.channel];
    if (c.size < 2) return true;
    if (!rows.OpenChannel(bytes, c, m.rect.width(), m.rect.height(), bytesPer, d.big) || !rows.Skip(r.top - m.rect.top, &scratch)) return false;
    // Averaged as a picture of one colour whose alpha is what of the grid's pixel it covers.
    Resample resample(r, grid.across(d), grid.down(d));
    std::vector<float> rgba((size_t)r.width() * 4);
    for (int y = r.top; y < r.bottom; ++y) {
        if (Stopped(cancel) || !rows.Next(line.data())) return false;
        for (int x = r.left; x < r.right; ++x) {
            float *p = &rgba[(size_t)(x - r.left) * 4];
            p[0] = p[1] = p[2] = Sample(line.data(), x - m.rect.left, bytesPer);
            p[3] = 1;
        }
        resample.Row(y, rgba.data());
    }
    const Picture p = resample.Finish();
    out->at = p.at;
    out->values.resize((size_t)p.at.width() * p.at.height());
    for (size_t i = 0; i < out->values.size(); ++i) {
        const float covered = p.bgra[i * 4 + 3] / 255.0f, value = p.bgra[i * 4] / 255.0f;
        out->values[i] = (uint8_t)std::lround((value * covered + m.outside / 255.0f * (1 - covered)) * 255);
    }
    return true;
}

bool DecodeComposite(const uint8_t *bytes, size_t size, const Document &d, const Grid &grid, Picture *out, Going cancel) {
    *out = {};
    if (!d.composite || d.compositeAt + 2 > size) return false;
    const uint8_t *p = bytes + d.compositeAt;
    const int compression = p[0] << 8 | p[1];
    const uint64_t left = size - d.compositeAt - 2;
    // The colours' channels, three or a grey one, then the transparency when there is one.
    const int bytesPer = d.depth / 8, colors = Colors(d), used = colors + (d.compositeAlpha ? 1 : 0);
    const size_t rowBytes = (size_t)d.width * bytesPer;
    Rows rows[4];
    const uint8_t *data = p + 2;
    uint64_t size2 = left;
    if (compression == 1) {
        // The lengths of every channel's rows come first, then the rows, channel after channel.
        const int each = d.big ? 4 : 2;
        const uint64_t table = (uint64_t)d.channels * d.height * each;
        if (table > left) return false;
        const uint8_t *counts = data;
        data += table;
        size2 -= table;
        uint64_t at = 0;
        for (int i = 0; i < used; ++i) {
            rows[i].Size(d.width, d.height, bytesPer);
            if (!rows[i].Begin(1, data + at, size2 - at, counts + (size_t)i * d.height * each, d.big)) return false;
            at += rows[i].Taken();
        }
    } else if (compression == 0) {
        const uint64_t plane = (uint64_t)rowBytes * d.height;
        if (plane * used > left) return false;
        for (int i = 0; i < used; ++i) {
            rows[i].Size(d.width, d.height, bytesPer);
            if (!rows[i].Begin(0, data + plane * i, plane, nullptr, d.big)) return false;
        }
    } else {
        return false;
    }
    const Rect canvas{0, 0, d.height, d.width};
    Resample resample(canvas, grid.across(d), grid.down(d));
    std::vector<uint8_t> line[4];
    for (int i = 0; i < used; ++i) line[i].resize(rowBytes);
    std::vector<float> rgba((size_t)d.width * 4);
    for (int y = 0; y < d.height; ++y) {
        if (Stopped(cancel)) return false;
        for (int i = 0; i < used; ++i)
            if (!rows[i].Next(line[i].data())) return false;
        for (int x = 0; x < d.width; ++x) {
            const float a = used > colors ? Sample(line[colors].data(), x, bytesPer) : 1.0f;
            float *q = &rgba[(size_t)x * 4];
            // Over white.
            for (int k = 0; k < 3; ++k) q[k] = Sample(line[colors == 1 ? 0 : k].data(), x, bytesPer) * a + (1 - a);
            q[3] = 1;
        }
        resample.Row(y, rgba.data());
    }
    *out = resample.Finish();
    return true;
}

uint64_t WorkOf(const Document &d) {
    uint64_t all = 0;
    const Rect canvas{0, 0, d.height, d.width};
    const std::function<void(const std::vector<Layer> &)> walk = [&](const std::vector<Layer> &layers) {
        for (const Layer &l : layers) {
            all += (uint64_t)l.rect.width() * (uint64_t)l.rect.And(canvas).height();
            if (l.mask.present) all += (uint64_t)l.mask.rect.width() * (uint64_t)l.mask.rect.And(canvas).height();
            walk(l.children);
        }
    };
    walk(d.layers);
    return all;
}

}  // namespace app::psd
