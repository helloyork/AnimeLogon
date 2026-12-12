// Layered Photoshop files (app/src/psdfile.h, psdproject.h) and the deflate streams inside them (inflate.h):
// files the test writes itself, of every kind the reader takes and refuses, decoded and made a project's
// scene; and the same files cut short and damaged at random, which must be refused or read, never read past.
#include "check.h"
#include "blendref.h"

#include <windows.h>

#include <array>
#include <cmath>
#include <cstring>
#include <functional>
#include <map>
#include <random>
#include <string>
#include <vector>

#include "animelogon/scenedraft.h"
#include "animelogon/scenegraph.h"
#include "animelogon/text.h"
#include "inflate.h"
#include "projectfolder.h"
#include "psdfile.h"
#include "psdproject.h"
#include "sceneedit.h"

using namespace animelogon;
namespace psd = app::psd;
namespace sg = animelogon::scenegraph;
namespace sd = animelogon::scenedraft;

namespace {

// --- writing ----------------------------------------------------------------------------------------

struct Out {
    std::vector<uint8_t> b;
    void U8(unsigned v) { b.push_back((uint8_t)v); }
    void U16(unsigned v) { U8(v >> 8), U8(v); }
    void U32(uint32_t v) { U16(v >> 16), U16(v & 0xFFFF); }
    void U64(uint64_t v) { U32((uint32_t)(v >> 32)), U32((uint32_t)v); }
    void Len(uint64_t v, bool big) { big ? U64(v) : U32((uint32_t)v); }
    void Str(const char *s) { b.insert(b.end(), s, s + strlen(s)); }
    void Bytes(const std::vector<uint8_t> &v) { b.insert(b.end(), v.begin(), v.end()); }
    void Pad(size_t to) { while (b.size() % to) U8(0); }
};

uint32_t Adler(const std::vector<uint8_t> &v) {
    uint32_t a = 1, s = 0;
    for (uint8_t c : v) a = (a + c) % 65521, s = (s + a) % 65521;
    return s << 16 | a;
}

// Bits as deflate packs them: from the lowest of each byte.
struct BitsOut {
    std::vector<uint8_t> b;
    uint32_t acc = 0;
    int n = 0;
    void Put(uint32_t v, int bits) {
        for (int i = 0; i < bits; ++i) {
            acc |= ((v >> i) & 1) << n;
            if (++n == 8) b.push_back((uint8_t)acc), acc = 0, n = 0;
        }
    }
    // A Huffman code goes from its first bit.
    void Code(uint32_t code, int bits) {
        for (int i = bits - 1; i >= 0; --i) Put((code >> i) & 1, 1);
    }
    void Flush() {
        if (n) b.push_back((uint8_t)acc), acc = 0, n = 0;
    }
};

void FixedLiteral(BitsOut *o, int v) {
    if (v < 144) o->Code(0x30 + v, 8);
    else if (v < 256) o->Code(0x190 + v - 144, 9);
    else if (v < 280) o->Code(v - 256, 7);
    else o->Code(0xC0 + v - 280, 8);
}

// A zlib stream: stored blocks, or one block of the fixed codes with runs as matches a byte back.
std::vector<uint8_t> Zlib(const std::vector<uint8_t> &data, bool fixed) {
    Out o;
    o.U8(0x78), o.U8(0x01);
    if (!fixed) {
        size_t at = 0;
        do {
            const size_t n = std::min<size_t>(data.size() - at, 65535);
            o.U8(at + n == data.size() ? 1 : 0);
            o.U8((unsigned)(n & 255)), o.U8((unsigned)(n >> 8)), o.U8((unsigned)(~n & 255)), o.U8((unsigned)((~n >> 8) & 255));
            o.b.insert(o.b.end(), data.begin() + at, data.begin() + at + n);
            at += n;
        } while (at < data.size());
    } else {
        static const int kBase[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
        static const int kExtra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
        BitsOut bits;
        bits.Put(1, 1), bits.Put(1, 2);
        for (size_t i = 0; i < data.size();) {
            size_t run = 0;
            while (i > 0 && i + run < data.size() && data[i + run] == data[i - 1] && run < 258) ++run;
            if (run >= 3) {
                int code = 28;
                while (kBase[code] > (int)run) --code;
                FixedLiteral(&bits, 257 + code);
                bits.Put((uint32_t)(run - kBase[code]), kExtra[code]);
                bits.Code(0, 5);  // distance 1
                i += run;
            } else {
                FixedLiteral(&bits, data[i++]);
            }
        }
        FixedLiteral(&bits, 256);
        bits.Flush();
        o.Bytes(bits.b);
    }
    o.U32(Adler(data));
    return o.b;
}

std::vector<uint8_t> PackBits(const uint8_t *row, size_t n) {
    std::vector<uint8_t> out;
    for (size_t i = 0; i < n;) {
        size_t run = 1;
        while (i + run < n && row[i + run] == row[i] && run < 128) ++run;
        if (run >= 2) {
            out.push_back((uint8_t)(257 - run));
            out.push_back(row[i]);
            i += run;
            continue;
        }
        size_t lit = 1;
        while (i + lit < n && lit < 128 && !(i + lit + 1 < n && row[i + lit] == row[i + lit + 1])) ++lit;
        out.push_back((uint8_t)(lit - 1));
        out.insert(out.end(), row + i, row + i + lit);
        i += lit;
    }
    return out;
}

enum Compression { kRaw = 0, kRle = 1, kZip = 2, kZipPredicted = 3, kZipFixed = 4 };

// Samples, `width` x `height`, one or two bytes each (big-endian), as a channel's data from its compression word.
std::vector<uint8_t> Channel(const std::vector<uint16_t> &samples, int width, int height, int depth, int compression, bool big) {
    const int bytes = depth / 8;
    std::vector<uint8_t> plain;
    for (uint16_t s : samples) {
        if (bytes == 2) plain.push_back((uint8_t)(s >> 8));
        plain.push_back((uint8_t)s);
    }
    Out o;
    o.U16(compression == kZipFixed ? kZip : compression);
    if (width <= 0 || height <= 0) return o.b;
    const size_t row = (size_t)width * bytes;
    if (compression == kRaw) {
        o.Bytes(plain);
    } else if (compression == kRle) {
        std::vector<std::vector<uint8_t>> rows;
        for (int y = 0; y < height; ++y) rows.push_back(PackBits(&plain[(size_t)y * row], row));
        for (auto &r : rows) big ? o.U32((uint32_t)r.size()) : o.U16((unsigned)r.size());
        for (auto &r : rows) o.Bytes(r);
    } else {
        if (compression == kZipPredicted) {
            for (int y = 0; y < height; ++y) {
                uint8_t *r = &plain[(size_t)y * row];
                if (bytes == 1)
                    for (size_t i = row; i-- > 1;) r[i] = (uint8_t)(r[i] - r[i - 1]);
                else
                    for (size_t i = row - 2; i >= 2; i -= 2) {
                        const uint16_t v = (uint16_t)((r[i] << 8 | r[i + 1]) - (r[i - 2] << 8 | r[i - 1]));
                        r[i] = (uint8_t)(v >> 8), r[i + 1] = (uint8_t)v;
                        if (i == 2) break;
                    }
            }
        }
        o.Bytes(Zlib(plain, compression == kZipFixed));
    }
    return o.b;
}

struct Rgba {
    uint8_t r = 0, g = 0, b = 0, a = 255;
};
using Paint = std::function<Rgba(int x, int y)>;

struct TLayer {
    std::string name;
    std::wstring unicode;
    psd::Rect rect;
    Paint paint;
    bool alpha = true;
    std::string blend = "norm";
    uint8_t opacity = 255, fill = 255;
    bool clipped = false, hidden = false;
    int section = 0;            // 1 a group's own record, 3 the divider
    std::string sectionBlend;   // a group's mode, in its lsct block
    int compression = kRle;
    bool masked = false;
    psd::Rect maskRect;
    uint8_t outside = 0, maskFlags = 0;
    std::function<uint8_t(int x, int y)> mask;
    std::vector<std::string> blocks;  // empty blocks of these keys: "lfx2", "TySh", "levl" ...
    int padTo = 2;                    // what its blocks are padded to
};

struct TDoc {
    int version = 1, width = 64, height = 32, depth = 8, mode = 3, channels = 3;
    std::vector<TLayer> layers;  // as the file has them, from the bottom up
    bool lr16 = false;           // the layers in a block of their own, as 16-bit files from Photoshop have them
    bool merged = true, versionInfo = true;
    bool transparent = true;
    int compositeCompression = kRle;
    Paint composite;  // nothing for white
};

TLayer Solid(const std::string &name, psd::Rect r, Rgba c) {
    TLayer l;
    l.name = name;
    l.rect = r;
    l.paint = [c](int, int) { return c; };
    return l;
}
TLayer Divider() {
    TLayer l;
    l.name = "</Layer group>";
    l.section = 3;
    return l;
}
TLayer GroupEnd(const std::string &name, std::string blend = "pass") {
    TLayer l;
    l.name = name;
    l.section = 1;
    l.sectionBlend = blend;
    l.blend = blend;
    return l;
}

std::vector<uint8_t> LayerInfo(const TDoc &d) {
    const bool big = d.version == 2;
    const int most = d.depth == 16 ? 65535 : 255;
    Out records, data;
    for (const TLayer &l : d.layers) {
        const int w = l.rect.width(), h = l.rect.height();
        std::vector<std::pair<int, std::vector<uint8_t>>> channels;
        std::vector<uint16_t> planes[4];
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const Rgba c = l.paint ? l.paint(l.rect.left + x, l.rect.top + y) : Rgba{};
                const uint8_t v[4] = {c.r, c.g, c.b, c.a};
                for (int k = 0; k < 4; ++k) planes[k].push_back((uint16_t)(v[k] * most / 255));
            }
        const int ids[4] = {-1, 0, 1, 2};
        for (int id : ids) {
            if ((id == -1 && !l.alpha) || (d.mode == 1 && id > 0)) continue;  // grey: its one colour from red
            channels.push_back({id, Channel(planes[id < 0 ? 3 : id], w, h, d.depth, l.compression, big)});
        }
        if (l.masked) {
            std::vector<uint16_t> m;
            for (int y = l.maskRect.top; y < l.maskRect.bottom; ++y)
                for (int x = l.maskRect.left; x < l.maskRect.right; ++x) m.push_back((uint16_t)(l.mask(x, y) * most / 255));
            channels.push_back({-2, Channel(m, l.maskRect.width(), l.maskRect.height(), d.depth, l.compression, big)});
        }
        Out &r = records;
        r.U32((uint32_t)l.rect.top), r.U32((uint32_t)l.rect.left), r.U32((uint32_t)l.rect.bottom), r.U32((uint32_t)l.rect.right);
        r.U16((unsigned)channels.size());
        for (auto &[id, bytes] : channels) {
            r.U16((uint16_t)(int16_t)id);
            r.Len(bytes.size(), big);
            data.Bytes(bytes);
        }
        r.Str("8BIM");
        r.Str(l.blend.c_str());
        r.U8(l.opacity), r.U8(l.clipped), r.U8(0x08 | (l.hidden ? 2 : 0)), r.U8(0);
        Out x;
        if (l.masked) {
            x.U32(20);
            x.U32((uint32_t)l.maskRect.top), x.U32((uint32_t)l.maskRect.left), x.U32((uint32_t)l.maskRect.bottom), x.U32((uint32_t)l.maskRect.right);
            x.U8(l.outside), x.U8(l.maskFlags), x.U16(0);
        } else {
            x.U32(0);
        }
        x.U32(8), x.U32(0x0000FFFF), x.U32(0x0000FFFF);  // blending ranges: everything
        x.U8((unsigned)l.name.size());
        x.Str(l.name.c_str());
        x.Pad(4);
        const auto block = [&](const char *key, const Out &body) {
            x.Str("8BIM"), x.Str(key);
            Out padded = body;
            padded.Pad((size_t)l.padTo);
            x.U32((uint32_t)padded.b.size());
            x.Bytes(padded.b);
        };
        if (!l.unicode.empty()) {
            Out u;
            u.U32((uint32_t)l.unicode.size());
            for (wchar_t c : l.unicode) u.U16(c);
            block("luni", u);
        }
        if (l.section) {
            Out s;
            s.U32((uint32_t)l.section);
            if (!l.sectionBlend.empty()) s.Str("8BIM"), s.Str(l.sectionBlend.c_str());
            block("lsct", s);
        }
        if (l.fill != 255) {
            Out f;
            f.U8(l.fill), f.U8(0), f.U8(0), f.U8(0);
            block("iOpa", f);
        }
        for (const std::string &k : l.blocks) {
            Out e;
            e.U32(16);
            block(k.c_str(), e);
        }
        r.U32((uint32_t)x.b.size());
        r.Bytes(x.b);
    }
    Out info;
    info.U16((uint16_t)(int16_t)((d.transparent ? -1 : 1) * (int)d.layers.size()));
    info.Bytes(records.b);
    info.Bytes(data.b);
    info.Pad(2);
    return info.b;
}

std::vector<uint8_t> Write(const TDoc &d) {
    const bool big = d.version == 2;
    Out o;
    o.Str("8BPS"), o.U16((unsigned)d.version);
    for (int i = 0; i < 6; ++i) o.U8(0);
    o.U16((unsigned)d.channels), o.U32((uint32_t)d.height), o.U32((uint32_t)d.width), o.U16((unsigned)d.depth), o.U16((unsigned)d.mode);
    o.U32(0);
    Out res;
    if (d.versionInfo) {
        Out v;
        v.U32(1), v.U8(d.merged ? 1 : 0);
        v.U32(5);
        for (char c : std::string("Tests")) v.U16((unsigned)c);
        v.U32(0), v.U32(1);
        res.Str("8BIM"), res.U16(1057), res.U16(0), res.U32((uint32_t)v.b.size()), res.Bytes(v.b);
        res.Pad(2);
    }
    o.U32((uint32_t)res.b.size()), o.Bytes(res.b);
    Out lm;
    if (!d.layers.empty()) {
        const std::vector<uint8_t> info = LayerInfo(d);
        if (d.lr16) {
            lm.Len(0, big);
            lm.U32(0);
            lm.Str("8BIM"), lm.Str("Lr16"), lm.Len(info.size(), big), lm.Bytes(info);
        } else {
            lm.Len(info.size(), big), lm.Bytes(info);
            lm.U32(0);
        }
    }
    o.Len(lm.b.size(), big), o.Bytes(lm.b);
    // The picture of everything.
    const int most = d.depth == 16 ? 65535 : 255;
    const int colors = d.mode == 1 ? 1 : 3, used = d.transparent && d.channels > colors ? colors + 1 : colors;
    std::vector<uint16_t> planes[4];
    for (int y = 0; y < d.height; ++y)
        for (int x = 0; x < d.width; ++x) {
            const Rgba c = d.composite ? d.composite(x, y) : Rgba{255, 255, 255, 255};
            const uint8_t v[4] = {c.r, c.g, c.b, c.a};
            for (int k = 0; k < 4; ++k) planes[k].push_back((uint16_t)(v[k] * most / 255));
        }
    for (int k = used; k < d.channels; ++k) planes[k % 4].resize(planes[0].size());
    o.U16((unsigned)d.compositeCompression);
    std::vector<std::vector<uint8_t>> rows;
    std::vector<uint8_t> raw;
    for (int k = 0; k < d.channels; ++k) {
        const std::vector<uint16_t> &p = colors == 1 ? planes[k == 0 ? 0 : 3] : planes[k < 4 ? k : 0];
        for (int y = 0; y < d.height; ++y) {
            std::vector<uint8_t> row;
            for (int x = 0; x < d.width; ++x) {
                const uint16_t s = p[(size_t)y * d.width + x];
                if (d.depth == 16) row.push_back((uint8_t)(s >> 8));
                row.push_back((uint8_t)s);
            }
            if (d.compositeCompression == kRle) rows.push_back(PackBits(row.data(), row.size()));
            else raw.insert(raw.end(), row.begin(), row.end());
        }
    }
    if (d.compositeCompression == kRle) {
        for (auto &r : rows) big ? o.U32((uint32_t)r.size()) : o.U16((unsigned)r.size());
        for (auto &r : rows) o.Bytes(r);
    } else {
        o.Bytes(raw);
    }
    return o.b;
}

// With ANIMELOGON_PSD_SEEDS=<folder>, a file written by a test is also kept there, to start fuzzing from.
void Seed(const std::string &name, const std::vector<uint8_t> &f) {
    const char *folder = std::getenv("ANIMELOGON_PSD_SEEDS");
    if (!folder || !*folder) return;
    if (FILE *x = std::fopen((std::string(folder) + "\\" + name).c_str(), "wb")) std::fwrite(f.data(), 1, f.size(), x), std::fclose(x);
}

// --- reading what was made --------------------------------------------------------------------------

struct Kept {
    std::map<std::wstring, sd::Pixels> pixels;
    app::sceneedit::Keep keep() {
        // Named by a count, not by what they hold: damaged files make large pictures, which need not be hashed.
        return [this](const sd::Pixels &p) {
            const std::wstring name = Format(L"%064zx", pixels.size() + 1);
            pixels[name] = p;
            return name;
        };
    }
};

struct Made {
    bool ok = false;
    std::wstring why;
    app::psdproject::Made made;
    sg::Document scene;
    Kept kept;
};

void MakeIt(const std::vector<uint8_t> &file, Made *m) {
    m->ok = app::psdproject::MakeFrom(file.data(), file.size(), L"Test", m->kept.keep(), nullptr, nullptr, &m->made, &m->why);
    if (m->ok) {
        std::wstring why;
        if (!sg::Parse(m->made.scene.moment->scene.document, sg::Mode::Package, &m->scene, &why)) {
            std::printf("  the scene does not read: %ls\n", why.c_str());
            CHECK(false);
        }
    }
}

std::wstring Attr(const sg::Node &n, const wchar_t *name) {
    const std::wstring *v = n.Find(name);
    return v ? *v : L"";
}
double Num(const sg::Node &n, const wchar_t *name) { return _wtof(Attr(n, name).c_str()); }

const sd::Pixels *PixelsOf(const Made &m, const sg::Node &n) {
    const sg::Asset *a = m.scene.FindAsset(Attr(n, L"source"));
    if (!a) return nullptr;
    const auto it = m.made.scene.moment->scene.pixels.find(a->id);
    if (it == m.made.scene.moment->scene.pixels.end()) return nullptr;
    const auto p = m.kept.pixels.find(it->second);
    return p == m.kept.pixels.end() ? nullptr : &p->second;
}
// B G R A at a pixel of a picture.
std::array<int, 4> At(const sd::Pixels &p, int x, int y) {
    const uint8_t *q = &p.bytes[((size_t)y * p.width + x) * 4];
    return {q[0], q[1], q[2], q[3]};
}
std::wstring NameOf(const Made &m, const sg::Node &n) {
    const auto it = m.made.scene.moment->names.find(n.id);
    return it == m.made.scene.moment->names.end() ? L"" : it->second;
}

const psd::Rect kAll{0, 0, 32, 64};

}  // namespace

// --- inflate ------------------------------------------------------------------------------------------

TEST(InflateReadsStoredFixedAndOwnCodesInPieces) {
    std::vector<uint8_t> data;
    for (int i = 0; i < 70000; ++i) data.push_back((uint8_t)(i % 7 == 0 ? 9 : (i * 31) >> 3));
    for (bool fixed : {false, true}) {
        const std::vector<uint8_t> z = Zlib(data, fixed);
        app::inflate::Stream s(z.data(), z.size());
        std::vector<uint8_t> back(data.size());
        size_t at = 0;
        for (size_t step = 1; at < back.size(); step = step * 3 % 1013 + 1) {
            const size_t n = std::min(step, back.size() - at);
            CHECK(s.Read(back.data() + at, n));
            at += n;
        }
        CHECK(back == data);
        uint8_t more = 0;
        CHECK(!s.Read(&more, 1));  // nothing after the end
    }
    // A stream with codes of its own, from zlib itself.
    static const uint8_t kDynamic[] = {
#include "psd_dynamic.inc"
    };
    std::vector<uint8_t> want;
    for (int i = 0; i < 1500; ++i) want.push_back((uint8_t)((i * 7 + i / 13) & 255));
    for (int i = 0; i < 40; ++i) for (char c : std::string("layer rows ")) want.push_back((uint8_t)c);
    app::inflate::Stream s(kDynamic, sizeof(kDynamic));
    std::vector<uint8_t> back(want.size());
    CHECK(s.Read(back.data(), 1000) && s.Read(back.data() + 1000, back.size() - 1000));
    CHECK(back == want);
}

TEST(InflateRefusesWhatIsCutShortOrDamaged) {
    std::vector<uint8_t> data(5000);
    for (size_t i = 0; i < data.size(); ++i) data[i] = (uint8_t)(i * i >> 5);
    const std::vector<uint8_t> z = Zlib(data, true);
    // Every length short of whole ends in a refusal, never in a read past the bytes given.
    for (size_t n = 0; n + 4 < z.size(); ++n) {
        std::vector<uint8_t> cut(z.begin(), z.begin() + n);
        app::inflate::Stream s(cut.data(), cut.size());
        std::vector<uint8_t> back(data.size());
        // Read whole only when what was cut is past the last of it (the end of the block, the check).
        if (s.Read(back.data(), back.size())) CHECK(back == data && n + 8 > z.size());
    }
    // A wrong header, and a stored block whose length does not check.
    const uint8_t badHeader[] = {0x78, 0x02, 0x01, 0, 0, 0xFF, 0xFF};
    const uint8_t badStored[] = {0x78, 0x01, 0x01, 4, 0, 4, 0, 1, 2, 3, 4};
    for (auto &[p, n] : std::initializer_list<std::pair<const uint8_t *, size_t>>{{badHeader, sizeof(badHeader)}, {badStored, sizeof(badStored)}}) {
        app::inflate::Stream s(p, n);
        uint8_t b[4];
        CHECK(!s.Read(b, 4));
    }
    // Damaged at random: whatever comes out, nothing is read past the end, and it ends.
    std::mt19937 random(7);
    for (int round = 0; round < 3000; ++round) {
        std::vector<uint8_t> bad = z;
        const int flips = 1 + (int)(random() % 4);
        for (int f = 0; f < flips; ++f) bad[2 + random() % (bad.size() - 2)] ^= (uint8_t)(1 << (random() % 8));
        app::inflate::Stream s(bad.data(), bad.size());
        std::vector<uint8_t> back(data.size());
        s.Read(back.data(), back.size());
    }
}

// --- reading ----------------------------------------------------------------------------------------

TEST(PsdRefusesOtherModesThanRgbAndGreyAndDepthsByName) {
    TDoc d;
    d.layers.push_back(Solid("a", kAll, {10, 20, 30}));
    psd::Document read;
    CHECK(psd::Read(Write(d).data(), Write(d).size(), &read) == psd::Problem::None);
    for (int mode : {0, 2, 4, 7, 8, 9}) {
        TDoc m = d;
        m.mode = mode;
        if (mode == 0) m.depth = 1;
        const std::vector<uint8_t> f = Write(m);
        CHECK(psd::Read(f.data(), f.size(), &read) == psd::Problem::Mode);
        CHECK(read.mode == mode);
        Made made;
        MakeIt(f, &made);
        CHECK(!made.ok && !made.why.empty() && made.why.find(L"psd.") == std::wstring::npos);
    }
    TDoc deep = d;
    deep.depth = 32;
    deep.layers.clear();
    const std::vector<uint8_t> f = Write(deep);
    CHECK(psd::Read(f.data(), f.size(), &read) == psd::Problem::Depth && read.depth == 32);
    const uint8_t notOne[] = "not a photoshop file at all, really";
    CHECK(psd::Read(notOne, sizeof(notOne), &read) == psd::Problem::NotPsd);
}

// A grey file, at 8 and 16 bits and in both formats, is read as RGB of the same value in all three, which loses
// nothing: its layers, their transparency and masks, and the picture it keeps of itself.
TEST(PsdInGreyIsReadAsTheSameGreyInRgb) {
    const Paint ramp = [](int x, int y) { return Rgba{(uint8_t)(x * 4 + y), 0, 0, (uint8_t)(y < 16 ? 255 : 128)}; };
    for (int version : {1, 2})
        for (int depth : {8, 16}) {
            TDoc d;
            d.version = version;
            d.depth = depth;
            d.lr16 = depth == 16;
            d.mode = 1;
            d.channels = 2;
            d.layers.push_back(Solid("paper", kAll, {230, 0, 0}));
            TLayer ink = Solid("ink", {4, 8, 28, 40}, {0, 0, 0});
            ink.paint = ramp;
            ink.masked = true;
            ink.maskRect = {4, 8, 28, 24};
            ink.outside = 0;
            ink.mask = [](int, int) { return (uint8_t)255; };
            d.layers.push_back(ink);
            d.composite = ramp;
            const std::vector<uint8_t> f = Write(d);
            Seed("grey-v" + std::to_string(version) + "-" + std::to_string(depth) + ".psd", f);
            psd::Document read;
            CHECK(psd::Read(f.data(), f.size(), &read) == psd::Problem::None && read.mode == psd::kGray && read.compositeAlpha);
            if (read.layers.size() != 2) {
                CHECK(false);
                continue;
            }
            psd::Picture p;
            CHECK(psd::DecodeLayer(f.data(), f.size(), read, read.layers[1], psd::Grid::For(read, 1), &p));
            // The mask leaves columns 8 to 24.
            CHECK(p.at == (psd::Rect{4, 8, 28, 24}));
            bool same = p.at == (psd::Rect{4, 8, 28, 24});
            for (int y = p.at.top; same && y < p.at.bottom; ++y)
                for (int x = p.at.left; same && x < p.at.right; ++x) {
                    const uint8_t *q = &p.bgra[((size_t)(y - p.at.top) * p.at.width() + (x - p.at.left)) * 4];
                    const Rgba c = ramp(x, y);
                    same = q[0] == c.r && q[1] == c.r && q[2] == c.r && q[3] == c.a;
                }
            if (!same) std::printf("  version %d, %d bits\n", version, depth);
            CHECK(same);
            psd::Picture all;
            CHECK(psd::DecodeComposite(f.data(), f.size(), read, psd::Grid::For(read, 1), &all));
            if (all.bgra.size() == (size_t)64 * 32 * 4) {
                // Over white: 40 at half cover is 40 / 2 + 255 / 2.
                const uint8_t *q = &all.bgra[((size_t)20 * 64 + 10) * 4];
                const int want = (int)std::lround(ramp(10, 20).r * 128 / 255.0 + 255 * (1 - 128 / 255.0));
                CHECK(std::abs(q[0] - want) <= 1 && q[0] == q[1] && q[1] == q[2]);
            }
            Made m;
            MakeIt(f, &m);
            CHECK(m.ok && m.scene.nodes.size() == 2);
            if (m.ok && m.scene.nodes.size() == 2) {
                const sd::Pixels *ground = PixelsOf(m, m.scene.nodes[0]);
                CHECK(ground && At(*ground, 0, 0)[0] == 230 && At(*ground, 0, 0)[2] == 230);
            }
        }
}

TEST(PsdReadsLayersGroupsAndWhatEachSays) {
    TDoc d;
    d.layers.push_back(Solid("Background", kAll, {200, 200, 200}));
    d.layers.push_back(Divider());
    TLayer arm = Solid("arm", {4, 6, 20, 30}, {255, 0, 0});
    arm.unicode = L"手臂";  // a name in Chinese beside the plain one
    arm.opacity = 128;
    arm.blend = "mul ";
    arm.compression = kZip;
    d.layers.push_back(arm);
    TLayer hair = Solid("hair", {0, 0, 10, 64}, {0, 0, 255});
    hair.hidden = true;
    hair.compression = kZipPredicted;
    hair.blocks = {"lfx2"};
    hair.padTo = 4;
    d.layers.push_back(hair);
    d.layers.push_back(GroupEnd("body"));
    const std::vector<uint8_t> f = Write(d);
    psd::Document read;
    CHECK(psd::Read(f.data(), f.size(), &read) == psd::Problem::None);
    CHECK(read.width == 64 && read.height == 32 && read.layers.size() == 2);
    if (read.layers.size() != 2) return;
    CHECK(read.layers[0].name == L"Background");
    const psd::Layer &g = read.layers[1];
    CHECK(g.kind == psd::Kind::Group && g.name == L"body" && g.blend == psd::Key("pass") && g.children.size() == 2);
    if (g.children.size() != 2) return;
    CHECK(g.children[0].name == L"手臂" && g.children[0].opacity == 128 && g.children[0].blend == psd::Key("mul "));
    CHECK(g.children[0].rect == (psd::Rect{4, 6, 20, 30}));
    CHECK(g.children[1].hidden && g.children[1].styled && !g.children[0].styled);
    // Its pixels, from deflate and deflate with each sample written as a difference.
    for (const psd::Layer *l : {&g.children[0], &g.children[1]}) {
        psd::Picture p;
        CHECK(psd::DecodeLayer(f.data(), f.size(), read, *l, psd::Grid::For(read, 1), &p));
        CHECK(p.at == l->rect.And(kAll));
        const uint8_t want[4] = {(uint8_t)(l == &g.children[0] ? 0 : 255), 0, (uint8_t)(l == &g.children[0] ? 255 : 0), 255};
        CHECK(!p.bgra.empty() && memcmp(&p.bgra[p.bgra.size() / 2 / 4 * 4], want, 4) == 0);
    }
}

TEST(PsdDecodesEveryCompressionAtEightAndSixteenBitsAndInTheLargeFormat) {
    const Paint gradient = [](int x, int y) { return Rgba{(uint8_t)(x * 4), (uint8_t)(y * 8), (uint8_t)(x + y), (uint8_t)(x < 32 ? 255 : 100)}; };
    for (int version : {1, 2})
        for (int depth : {8, 16})
            for (int compression : {kRaw, kRle, kZip, kZipPredicted, kZipFixed}) {
                TDoc d;
                d.version = version;
                d.depth = depth;
                d.lr16 = depth == 16;
                TLayer l;
                l.name = "g";
                l.rect = {2, 3, 30, 60};
                l.paint = gradient;
                l.compression = compression;
                d.layers.push_back(l);
                d.compositeCompression = compression == kRaw ? kRaw : kRle;
                d.composite = gradient;
                d.channels = 4;
                const std::vector<uint8_t> f = Write(d);
                Seed("v" + std::to_string(version) + "-" + std::to_string(depth) + "-" + std::to_string(compression) + ".psd", f);
                psd::Document read;
                CHECK(psd::Read(f.data(), f.size(), &read) == psd::Problem::None);
                CHECK(read.big == (version == 2) && read.layers.size() == 1);
                if (read.layers.size() != 1) continue;
                psd::Picture p;
                CHECK(psd::DecodeLayer(f.data(), f.size(), read, read.layers[0], psd::Grid::For(read, 1), &p));
                CHECK(p.at == l.rect);
                bool same = p.at == l.rect;
                for (int y = l.rect.top; same && y < l.rect.bottom; ++y)
                    for (int x = l.rect.left; same && x < l.rect.right; ++x) {
                        const Rgba c = gradient(x, y);
                        const uint8_t *q = &p.bgra[((size_t)(y - l.rect.top) * l.rect.width() + (x - l.rect.left)) * 4];
                        same = std::abs(q[0] - c.b) <= 1 && std::abs(q[1] - c.g) <= 1 && std::abs(q[2] - c.r) <= 1 && std::abs(q[3] - c.a) <= 1;
                    }
                if (!same) std::printf("  version %d, %d bits, compression %d\n", version, depth, compression);
                CHECK(same);
                // The picture of everything, over white.
                psd::Picture all;
                CHECK(psd::DecodeComposite(f.data(), f.size(), read, psd::Grid::For(read, 1), &all));
                const uint8_t *q = &all.bgra[((size_t)5 * 64 + 40) * 4];
                const Rgba c = gradient(40, 5);
                const float a = 100 / 255.0f;
                CHECK(std::abs(q[2] - (c.r * a + 255 * (1 - a))) <= 2 && q[3] == 255);
            }
}

TEST(PsdAppliesMasksAndAveragesOntoASmallerGrid) {
    TDoc d;
    TLayer l = Solid("masked", kAll, {0, 255, 0});
    l.masked = true;
    l.maskRect = {0, 0, 32, 32};
    l.outside = 0;
    l.mask = [](int x, int) { return (uint8_t)(x < 16 ? 255 : 0); };
    d.layers.push_back(l);
    TLayer off = l;
    off.name = "off";
    off.maskFlags = 2;  // switched off
    d.layers.push_back(off);
    const std::vector<uint8_t> f = Write(d);
    Seed("masks.psd", f);
    psd::Document read;
    CHECK(psd::Read(f.data(), f.size(), &read) == psd::Problem::None && read.layers.size() == 2);
    psd::Picture p;
    CHECK(psd::DecodeLayer(f.data(), f.size(), read, read.layers[0], psd::Grid::For(read, 1), &p));
    CHECK(p.at == (psd::Rect{0, 0, 32, 16}));
    CHECK(psd::DecodeLayer(f.data(), f.size(), read, read.layers[1], psd::Grid::For(read, 1), &p));
    CHECK(p.at == kAll);
    // At half the size, each pixel the average of four; the mask's edge falls between two of them.
    psd::Grid half;
    half.width = 32, half.height = 16;
    CHECK(psd::DecodeLayer(f.data(), f.size(), read, read.layers[0], half, &p));
    CHECK(p.at == (psd::Rect{0, 0, 16, 8}) && p.bgra[3] == 255 && p.bgra[1] == 255);
    // At a third, the column the edge crosses is partly covered.
    psd::Grid third;
    third.width = 21, third.height = 11;
    CHECK(psd::DecodeLayer(f.data(), f.size(), read, read.layers[0], third, &p));
    const uint8_t edge = p.bgra[((size_t)(p.at.width() - 1)) * 4 + 3];
    CHECK(p.at.right == 6 && edge > 0 && edge < 255);
}

// --- the project ------------------------------------------------------------------------------------

TEST(PsdBecomesAScene) {
    TDoc d;
    d.layers.push_back(Solid("Background", kAll, {10, 20, 30}));
    d.layers.push_back(Divider());
    TLayer arm = Solid("arm", {4, 6, 20, 30}, {255, 0, 0});
    arm.opacity = 128;
    arm.blend = "scrn";
    d.layers.push_back(arm);
    TLayer hair = Solid("hair", {0, 8, 10, 40}, {0, 0, 255});
    hair.hidden = true;
    d.layers.push_back(hair);
    d.layers.push_back(GroupEnd("body"));
    TLayer glow = Solid("glow", {10, 10, 20, 20}, {255, 255, 0});
    glow.blend = "lddg";
    d.layers.push_back(glow);
    Made m;
    MakeIt(Write(d), &m);
    CHECK(m.ok);
    if (!m.ok) return;
    // The background is the lowest layer, which covers the canvas: a group and a layer over it.
    const std::vector<sg::Node> &top = m.scene.nodes;
    CHECK(top.size() == 3);
    if (top.size() != 3) return;
    CHECK(Attr(top[0], L"full") == L"true");
    const sd::Pixels *ground = PixelsOf(m, top[0]);
    CHECK(ground && ground->width == 64 && ground->height == 32 && At(*ground, 5, 5) == (std::array<int, 4>{30, 20, 10, 255}));
    CHECK(top[1].kind == sg::NodeKind::Group && NameOf(m, top[1]) == L"body" && top[1].children.size() == 2);
    CHECK(Attr(top[2], L"blend") == L"add" && NameOf(m, top[2]) == L"glow");
    if (top[1].children.size() != 2) return;
    const sg::Node &a = top[1].children[0], &h = top[1].children[1];
    CHECK(NameOf(m, a) == L"arm" && Attr(a, L"blend") == L"screen" && std::fabs(Num(a, L"opacity") - 128 / 255.0) < 0.001);
    CHECK(Attr(h, L"hidden") == L"true");
    // Where the arm lies on the stage, whose shorter side is 1080 points: 1080 / 32 of them a pixel.
    const double unit = 1080.0 / 32;
    CHECK(std::fabs(Num(a, L"x") - 6 * unit) < 0.01 && std::fabs(Num(a, L"y") - 4 * unit) < 0.01);
    CHECK(std::fabs(Num(a, L"width") - 24 * unit) < 0.01 && std::fabs(Num(a, L"height") - 16 * unit) < 0.01);
    const sd::Pixels *arms = PixelsOf(m, a);
    CHECK(arms && arms->width == 24 && arms->height == 16 && At(*arms, 0, 0) == (std::array<int, 4>{0, 0, 255, 255}));
    CHECK(m.made.notes.empty());
    CHECK(m.made.picture.width == 64 && m.made.picture.height == 32);
}

TEST(PsdDrawsWhatTheSceneCannotSayIntoPixelsAndSaysSo) {
    TDoc d;
    TLayer base = Solid("skin", {0, 0, 32, 32}, {200, 150, 100});
    base.alpha = true;
    d.layers.push_back(base);
    // A shade clipped to it, wider than it: only what lies over it is kept.
    TLayer shade = Solid("shade", kAll, {100, 100, 100});
    shade.clipped = true;
    shade.blend = "mul ";
    d.layers.push_back(shade);
    // A blend mode the scene has not, over a layer it is then drawn into: the left half of it.
    TLayer light = Solid("light", {0, 0, 32, 16}, {30, 30, 30});
    light.blend = "fsub";
    d.layers.push_back(light);
    TLayer adjust;
    adjust.name = "curves";
    adjust.rect = {};
    adjust.blocks = {"curv"};
    d.layers.push_back(adjust);
    Made m;
    MakeIt(Write(d), &m);
    CHECK(m.ok);
    if (!m.ok) return;
    // White under the skin with its shade drawn into it, and the light: a normal layer of what it makes over the skin.
    CHECK(m.scene.nodes.size() == 3);
    if (m.scene.nodes.size() != 3) return;
    const sd::Pixels *skin = PixelsOf(m, m.scene.nodes[1]), *lit2 = PixelsOf(m, m.scene.nodes[2]);
    CHECK(skin && skin->width == 32 && skin->height == 32 && lit2 && lit2->width == 16);
    CHECK(Attr(m.scene.nodes[2], L"blend").empty());
    if (!skin || !lit2) return;
    // Multiplied: 200 * 100 / 255 = 78; and 30 taken from that.
    const auto shaded = At(*skin, 20, 5), lit = At(*lit2, 5, 5);
    CHECK(std::abs(shaded[2] - 78) <= 1 && std::abs(shaded[1] - 59) <= 1 && shaded[3] == 255);
    CHECK(std::abs(lit[2] - 48) <= 1 && std::abs(lit[1] - 29) <= 1 && lit[3] == 255);
    std::wstring all;
    for (const std::wstring &n : m.made.notes) all += n + L"\n";
    CHECK(m.made.notes.size() == 3);
    CHECK(all.find(L"shade") != std::wstring::npos && all.find(L"light") != std::wstring::npos && all.find(L"curves") != std::wstring::npos);
}

// A group that passes through, faded, lets a layer in it whose mode the scene has not make its colours with what
// is under the group, as in Photoshop; a group of a mode of its own keeps them to what it holds.
TEST(PsdModesInGroupsAreWorkedOutWithWhatPhotoshopPutsUnderThem) {
    for (const bool through : {true, false}) {
        TDoc d;
        d.layers.push_back(Solid("sky", kAll, {100, 150, 200}));
        d.layers.push_back(Divider());
        d.layers.push_back(Solid("subtract", {0, 0, 8, 8}, {50, 50, 50}));
        d.layers.back().blend = "fsub";
        TLayer group = GroupEnd("faded", through ? "pass" : "norm");
        group.opacity = 128;
        d.layers.push_back(group);
        Made m;
        MakeIt(Write(d), &m);
        CHECK(m.ok && m.scene.nodes.size() == 2);
        if (!m.ok || m.scene.nodes.size() != 2) continue;
        const sg::Node &g = m.scene.nodes[1];
        CHECK(g.kind == sg::NodeKind::Group && std::abs(Num(g, L"opacity") - 128 / 255.0) < 0.002 && g.children.size() == 1);
        if (g.children.size() != 1) continue;
        const sd::Pixels *p = PixelsOf(m, g.children[0]);
        CHECK(p && Attr(g.children[0], L"blend").empty());
        if (!p) continue;
        // The sky under the group less 50; with nothing under it in a group of its own, its own colour.
        const auto c = At(*p, 2, 2);
        if (through) CHECK(std::abs(c[2] - 50) <= 1 && std::abs(c[1] - 100) <= 1 && std::abs(c[0] - 150) <= 1);
        else CHECK(c[2] == 50 && c[1] == 50 && c[0] == 50);
    }
}

// Every mode the scene has stays a mode, on layers and on groups, with the layer's own colours and nothing to say.
TEST(PsdModesTheSceneHasStayModes) {
    const std::pair<const char *, const wchar_t *> modes[]{
        {"dark", L"darken"}, {"mul ", L"multiply"}, {"idiv", L"color-burn"}, {"lbrn", L"linear-burn"}, {"lite", L"lighten"}, {"scrn", L"screen"},
        {"div ", L"color-dodge"}, {"lddg", L"add"}, {"over", L"overlay"}, {"sLit", L"soft-light"}, {"hLit", L"hard-light"}, {"vLit", L"vivid-light"},
        {"lLit", L"linear-light"}, {"diff", L"difference"}, {"smud", L"exclusion"}, {"hue ", L"hue"}, {"sat ", L"saturation"}, {"colr", L"color"},
        {"lum ", L"luminosity"}};
    for (const auto &[key, name] : modes) {
        TDoc d;
        d.layers.push_back(Solid("sky", kAll, {100, 150, 200}));
        TLayer one = Solid("one", {0, 0, 8, 8}, {90, 60, 30});
        one.blend = key;
        one.opacity = 128;
        d.layers.push_back(one);
        d.layers.push_back(Divider());
        d.layers.push_back(Solid("two", {8, 8, 16, 16}, {10, 20, 30}));
        d.layers.push_back(GroupEnd("group", key));
        Made m;
        MakeIt(Write(d), &m);
        CHECK(m.ok && m.scene.nodes.size() == 3 && m.made.notes.empty());
        if (!m.ok || m.scene.nodes.size() != 3) continue;
        CHECK(Attr(m.scene.nodes[1], L"blend") == name && Attr(m.scene.nodes[2], L"blend") == name);
        const sd::Pixels *p = PixelsOf(m, m.scene.nodes[1]);
        CHECK(p && At(*p, 2, 2) == (std::array<int, 4>{30, 60, 90, 255}));
    }
}

// Where Photoshop treats a layer's fill or its mask otherwise than a scene treats opacity, the layer's colours are made
// to come out as Photoshop has them.
TEST(PsdFillAndMasksComeOutAsInPhotoshop) {
    const auto made = [](const char *key, Rgba above, uint8_t fill, int mask, uint8_t opacity, Made *m, std::array<int, 4> *c) {
        TDoc d;
        d.layers.push_back(Solid("sky", kAll, {100, 150, 200}));
        TLayer l = Solid("one", {0, 0, 8, 8}, above);
        l.blend = key;
        l.fill = fill;
        l.opacity = opacity;
        if (mask >= 0) {
            l.masked = true;
            l.maskRect = {0, 0, 8, 8};
            l.mask = [mask](int, int) { return (uint8_t)mask; };
        }
        d.layers.push_back(l);
        MakeIt(Write(d), m);
        if (!m->ok || m->scene.nodes.size() != 2) return false;
        const sd::Pixels *p = PixelsOf(*m, m->scene.nodes[1]);
        if (p) *c = At(*p, 2, 2);
        return p != nullptr;
    };
    Made m;
    std::array<int, 4> c{};
    // Half filled, a colour is half as far from the one that changes nothing: middle grey, or white.
    CHECK(made("lLit", {255, 128, 0}, 128, -1, 255, &m, &c) && std::abs(c[2] - 191) <= 1 && std::abs(c[1] - 128) <= 1 && std::abs(c[0] - 64) <= 1);
    CHECK(Attr(m.scene.nodes[1], L"opacity").empty());
    CHECK(made("lbrn", {255, 128, 0}, 128, -1, 128, &m, &c) && c[2] == 255 && std::abs(c[1] - 191) <= 1 && std::abs(c[0] - 127) <= 1);
    CHECK(std::abs(Num(m.scene.nodes[1], L"opacity") - 128 / 255.0) < .002);
    // In the others fill is opacity.
    CHECK(made("over", {255, 128, 0}, 128, -1, 255, &m, &c) && c[2] == 255 && std::abs(Num(m.scene.nodes[1], L"opacity") - 128 / 255.0) < .002);
    // Seen half by its mask, a dodge or a burn shows half of what it makes, whole or faint.
    const int sky[3] = {200, 150, 100};  // blue first, as the pixels are
    for (const char *key : {"div ", "idiv"})
        for (const int opacity : {255, 100}) {
            if (!made(key, {120, 200, 90}, 255, 128, (uint8_t)opacity, &m, &c)) { CHECK(false); continue; }
            const std::string name = *key == 'd' ? "color-dodge" : "color-burn";
            CHECK(Attr(m.scene.nodes[1], L"blend") == FromUtf8(name));
            const blendref::Rgb below{sky[0] / 255.0, sky[1] / 255.0, sky[2] / 255.0};
            const blendref::Rgb all = blendref::Blended(name, below, {90 / 255.0, 200 / 255.0, 120 / 255.0}, opacity / 255.0);
            const blendref::Rgb is = blendref::Blended(name, below, {c[0] / 255.0, c[1] / 255.0, c[2] / 255.0}, c[3] / 255.0 * opacity / 255);
            for (int k = 0; k < 3; ++k) {
                const double want = below[k] + 128 / 255.0 * (all[k] - below[k]);
                if (std::abs(is[k] - want) * 255 > 2) std::printf("    %s at %d, colour %d: %.1f, not %.1f\n", name.c_str(), opacity, k, is[k] * 255, want * 255);
                CHECK(std::abs(is[k] - want) * 255 <= 2);
            }
        }
}

// A group passing through that is made one picture, here for lying deeper than a scene may, keeps what the modes in
// it made with what is under it.
// In a faded group that passes through, which a scene draws apart, a mode the scene has keeps the colours it makes
// in Photoshop with what is under the group.
TEST(PsdModeTheSceneHasInAFadedGroupKeepsPhotoshopsColors) {
    TDoc d;
    d.layers.push_back(Solid("sky", kAll, {100, 150, 200}));
    d.layers.push_back(Divider());
    d.layers.push_back(Solid("shade", {0, 0, 8, 8}, {128, 128, 128}));
    d.layers.back().blend = "mul ";
    TLayer group = GroupEnd("faded");
    group.opacity = 128;
    d.layers.push_back(group);
    Made m;
    MakeIt(Write(d), &m);
    CHECK(m.ok && m.scene.nodes.size() == 2 && m.scene.nodes[1].children.size() == 1);
    if (!m.ok || m.scene.nodes.size() != 2 || m.scene.nodes[1].children.size() != 1) return;
    const sg::Node &shade = m.scene.nodes[1].children[0];
    const sd::Pixels *p = PixelsOf(m, shade);
    CHECK(p && Attr(shade, L"blend").empty());
    if (!p) return;
    // The sky multiplied by half: 50, 75, 100.
    const auto c = At(*p, 2, 2);
    CHECK(std::abs(c[2] - 50) <= 1 && std::abs(c[1] - 75) <= 1 && std::abs(c[0] - 100) <= 1);
    CHECK(!m.made.notes.empty() && m.made.notes[0].find(L"shade") != std::wstring::npos);
}

TEST(PsdGroupMadeOnePictureKeepsWhatItsModesMadeWithWhatIsUnderIt) {
    TDoc d;
    d.layers.push_back(Solid("sky", kAll, {100, 150, 200}));
    for (int i = 0; i < 5; ++i) d.layers.push_back(Divider());
    d.layers.push_back(Solid("plain", {0, 0, 8, 8}, {0, 0, 0}));
    d.layers.push_back(Solid("screen", {0, 0, 8, 16}, {100, 100, 100}));
    d.layers.back().blend = "scrn";
    for (int i = 5; i-- > 0;) d.layers.push_back(GroupEnd("level " + std::to_string(i + 1)));
    Made m;
    MakeIt(Write(d), &m);
    CHECK(m.ok);
    if (!m.ok) return;
    const sg::Node *n = &m.scene.nodes.back();
    while (n->kind == sg::NodeKind::Group && !n->children.empty()) n = &n->children.back();
    const sd::Pixels *p = PixelsOf(m, *n);
    CHECK(p && p->width == 16 && Attr(*n, L"blend").empty());
    if (!p) return;
    // Screen of 100 over black, and over the sky: 1 - (1 - a)(1 - b).
    const auto dark = At(*p, 2, 2), light = At(*p, 12, 2);
    CHECK(std::abs(dark[2] - 100) <= 1 && dark[3] == 255);
    CHECK(std::abs(light[2] - 161) <= 1 && std::abs(light[1] - 191) <= 1 && std::abs(light[0] - 222) <= 1 && light[3] == 255);
    std::wstring all;
    for (const std::wstring &w : m.made.notes) all += w;
    CHECK(all.find(L"level 5") != std::wstring::npos);
}

TEST(PsdOfMoreLayersThanASceneMayHaveIsMadeToFit) {
    TDoc d;
    d.layers.push_back(Solid("Background", kAll, {0, 0, 0}));
    for (int i = 0; i < 40; ++i) {
        TLayer l = Solid("dot " + std::to_string(i), {i % 30, i, i % 30 + 2, i + 2}, {(uint8_t)(i * 5), 100, 200});
        l.hidden = i % 10 == 9;
        d.layers.push_back(l);
    }
    // Groups six deep.
    for (int i = 0; i < 6; ++i) d.layers.push_back(Divider());
    d.layers.push_back(Solid("deep", {1, 1, 3, 3}, {1, 2, 3}));
    for (int i = 0; i < 6; ++i) d.layers.push_back(GroupEnd("level " + std::to_string(6 - i)));
    Made m;
    MakeIt(Write(d), &m);
    CHECK(m.ok);
    if (!m.ok) return;
    size_t images = 0, nodes = 0, deepest = 0;
    const std::function<void(const std::vector<sg::Node> &, size_t)> count = [&](const std::vector<sg::Node> &list, size_t depth) {
        for (const sg::Node &n : list) {
            ++nodes;
            if (n.kind == sg::NodeKind::Group) deepest = std::max(deepest, depth + 1);
            count(n.children, depth + 1);
        }
    };
    count(m.scene.nodes, 0);
    for (const sg::Asset &a : m.scene.assets) images += a.kind == sg::AssetKind::Image;
    CHECK(images <= sg::kMaxImages && nodes <= sg::kMaxNodes && deepest <= sg::kMaxNesting);
    CHECK(images == sg::kMaxImages);
    std::wstring all;
    for (const std::wstring &n : m.made.notes) all += n + L"\n";
    CHECK(all.find(L"dot 9") != std::wstring::npos);   // hidden, left out
    CHECK(all.find(L"level 5") != std::wstring::npos); // drawn whole
}

TEST(PsdWithoutAnOpaqueLowestLayerHasAWhiteBackgroundAndAFileWithoutAPictureIsDrawn) {
    TDoc d;
    d.merged = false;
    d.layers.push_back(Solid("figure", {8, 8, 24, 40}, {50, 60, 70}));
    Made m;
    MakeIt(Write(d), &m);
    CHECK(m.ok && m.scene.nodes.size() == 2);
    if (!m.ok || m.scene.nodes.size() != 2) return;
    const sd::Pixels *ground = PixelsOf(m, m.scene.nodes[0]);
    CHECK(ground && At(*ground, 0, 0) == (std::array<int, 4>{255, 255, 255, 255}));
    // The project's picture is drawn from the layers, the file keeping none.
    const uint8_t *q = &m.made.picture.bgra[((size_t)10 * 64 + 10) * 4];
    CHECK(q[0] == 70 && q[1] == 60 && q[2] == 50);
}

TEST(PsdOfACanvasTooLargeForAWallpaperIsMadeSmaller) {
    TDoc d;
    d.width = 9000;
    d.height = 40;
    d.layers.push_back(Solid("strip", {0, 100, 40, 8900}, {9, 9, 9}));
    d.composite = [](int, int) { return Rgba{1, 2, 3, 255}; };
    Made m;
    MakeIt(Write(d), &m);
    CHECK(m.ok);
    if (!m.ok) return;
    CHECK(m.made.picture.width == 7680 && m.made.picture.height == 34);
    CHECK(!m.made.notes.empty() && m.made.notes.back().find(L"9000") != std::wstring::npos);
}

TEST(PsdCutShortOrDamagedAnywhereIsRefusedOrReadNeverReadPast) {
    TDoc d;
    d.layers.push_back(Solid("Background", kAll, {10, 20, 30}));
    d.layers.push_back(Divider());
    TLayer a = Solid("a", {4, 6, 20, 30}, {255, 0, 0});
    a.masked = true;
    a.maskRect = {0, 0, 16, 64};
    a.mask = [](int x, int y) { return (uint8_t)((x * y) & 255); };
    d.layers.push_back(a);
    TLayer b = Solid("b", {0, 0, 10, 64}, {0, 0, 255});
    b.compression = kZipFixed;
    b.blend = "hue ";
    d.layers.push_back(b);
    d.layers.push_back(GroupEnd("g"));
    for (int version : {1, 2}) {
        d.version = version;
        const std::vector<uint8_t> f = Write(d);
        Made whole;
        MakeIt(f, &whole);
        CHECK(whole.ok);
        // Cut at every length: refused with a reason, or (cut only in the picture of everything) read.
        for (size_t n = 0; n < f.size(); n += 1 + n / 64) {
            std::vector<uint8_t> cut(f.begin(), f.begin() + n);
            Made m;
            MakeIt(cut, &m);
            CHECK(m.ok || !m.why.empty());
        }
        std::mt19937 random(11 + version);
        for (int round = 0; round < 1500; ++round) {
            std::vector<uint8_t> bad = f;
            const int changes = 1 + (int)(random() % 6);
            for (int c = 0; c < changes; ++c) {
                // Mostly in the structure, where lengths and counts are; not the canvas's size, which the test after this damages.
                size_t at = random() % 3 ? random() % std::min<size_t>(bad.size(), 600) : random() % bad.size();
                if (at >= 14 && at < 22) at += 8;
                bad[at] = (uint8_t)(random() % 4 == 0 ? 0xFF : random());
            }
            Made m;
            MakeIt(bad, &m);
            CHECK(m.ok || !m.why.empty());
        }
    }
}

TEST(PsdWhoseCanvasDoesNotMatchItsDataIsRefusedOrRead) {
    TDoc d;
    d.layers.push_back(Solid("a", {4, 6, 20, 30}, {255, 0, 0}));
    const std::vector<uint8_t> f = Write(d);
    // Height and width as large as the format allows, and as small; the data stays what it was.
    for (const uint32_t side : {1u, 2u, 31u, 4000u, 30000u, 30001u, 0u, 0xFFFFFFFFu})
        for (const int at : {14, 18}) {
            std::vector<uint8_t> bad = f;
            for (int i = 0; i < 4; ++i) bad[(size_t)at + i] = (uint8_t)(side >> (24 - 8 * i));
            Made m;
            MakeIt(bad, &m);
            CHECK(m.ok || !m.why.empty());
        }
}

// --- files from programs --------------------------------------------------------------------------------

namespace {

// A picture as a 24-bit BMP over grey, for a person to look at.
void WriteLook(const std::wstring &path, int w, int h, const uint8_t *bgra) {
    const int stride = (w * 3 + 3) & ~3;
    Out o;
    const uint32_t size = 54 + (uint32_t)stride * h;
    const auto le32 = [&](uint32_t v) { for (int i = 0; i < 4; ++i) o.U8((v >> (8 * i)) & 255); };
    o.Str("BM"), le32(size), le32(0), le32(54), le32(40), le32((uint32_t)w), le32((uint32_t)-h), o.U8(1), o.U8(0), o.U8(24), o.U8(0);
    le32(0), le32((uint32_t)stride * h), le32(2835), le32(2835), le32(0), le32(0);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const uint8_t *p = &bgra[((size_t)y * w + x) * 4];
            const int grey = ((x / 8 + y / 8) & 1) ? 200 : 150;
            for (int k = 0; k < 3; ++k) o.U8((p[k] * p[3] + grey * (255 - p[3]) + 127) / 255);
        }
        for (int k = w * 3; k < stride; ++k) o.U8(0);
    }
    FILE *f = _wfopen(path.c_str(), L"wb");
    if (f) fwrite(o.b.data(), 1, o.b.size(), f), fclose(f);
}

// The scene at rest as the renderer puts it together: colours weighted by alpha, groups that are not plain drawn apart.
struct Canvas {
    int w = 0, h = 0;
    std::vector<float> p;  // r g b a, weighted
};
void Lay(const Made &m, const std::vector<sg::Node> &nodes, double unitX, double unitY, Canvas *c) {
    for (const sg::Node &n : nodes) {
        if (!Attr(n, L"hidden").empty()) continue;
        const double opacity = Attr(n, L"opacity").empty() ? 1 : Num(n, L"opacity");
        const std::wstring blend = Attr(n, L"blend");
        // A group with nothing of its own is no layer: what it holds is drawn just as it would be without it.
        if (n.kind == sg::NodeKind::Group && opacity >= 1 && blend.empty()) {
            Lay(m, n.children, unitX, unitY, c);
            continue;
        }
        Canvas own{c->w, c->h, std::vector<float>((size_t)c->w * c->h * 4, 0)};
        if (n.kind == sg::NodeKind::Group) {
            Lay(m, n.children, unitX, unitY, &own);
        } else if (const sd::Pixels *px = PixelsOf(m, n)) {
            const int left = Attr(n, L"full") == L"true" ? 0 : (int)std::lround(Num(n, L"x") / unitX);
            const int top = Attr(n, L"full") == L"true" ? 0 : (int)std::lround(Num(n, L"y") / unitY);
            for (int y = 0; y < px->height; ++y)
                for (int x = 0; x < px->width; ++x) {
                    const int cx = left + x, cy = top + y;
                    if (cx < 0 || cy < 0 || cx >= c->w || cy >= c->h) continue;
                    const uint8_t *q = &px->bytes[((size_t)y * px->width + x) * 4];
                    float *o = &own.p[((size_t)cy * c->w + cx) * 4];
                    const float a = q[3] / 255.0f;
                    o[0] = q[2] / 255.0f * a, o[1] = q[1] / 255.0f * a, o[2] = q[0] / 255.0f * a, o[3] = a;
                }
        }
        for (size_t i = 0; i < own.p.size(); i += 4) {
            float s[4];
            for (int k = 0; k < 4; ++k) s[k] = own.p[i + k] * (float)opacity;
            float *d = &c->p[i];
            if (blend == L"add") {
                for (int k = 0; k < 3; ++k) d[k] += s[k];
            } else if (blend == L"screen") {
                for (int k = 0; k < 3; ++k) d[k] = s[k] + d[k] - s[k] * d[k];
                d[3] = s[3] + d[3] * (1 - s[3]);
            } else if (blend == L"multiply") {
                for (int k = 0; k < 3; ++k) d[k] = s[k] * d[k] + d[k] * (1 - s[3]);
                d[3] = s[3] + d[3] * (1 - s[3]);
            } else if (!blend.empty()) {
                if (s[3] <= 0) continue;
                const double ab = d[3];
                const auto of = [](const float *q) { return blendref::Rgb{q[0] / std::max(q[3], 1e-6f), q[1] / std::max(q[3], 1e-6f), q[2] / std::max(q[3], 1e-6f)}; };
                const blendref::Rgb over = blendref::Blended(ToUtf8(blend), of(d), of(s), s[3]);
                for (int k = 0; k < 3; ++k) d[k] = (float)(s[k] * (1 - ab) + ab * over[k]);
                d[3] = s[3] + d[3] * (1 - s[3]);
            } else {
                for (int k = 0; k < 4; ++k) d[k] = s[k] + d[k] * (1 - s[3]);
            }
        }
    }
}

}  // namespace

// With ANIMELOGON_PSD_FILES=<folder>, each .psd and .psb there is made a scene, which is put together as the
// renderer would and compared with the picture the file keeps of itself; what it became is written to
// <folder>\out\<file>\ (the layers and both pictures as BMP, the scene, the notes).
TEST(PsdFilesFromProgramsBecomeScenesThatLookAsTheyDid) {
    const wchar_t *folder = _wgetenv(L"ANIMELOGON_PSD_FILES");
    if (!folder || !*folder) return;
    WIN32_FIND_DATAW found{};
    HANDLE h = FindFirstFileW((std::wstring(folder) + L"\\*.ps?").c_str(), &found);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        const std::wstring file = std::wstring(folder) + L"\\" + found.cFileName, out = std::wstring(folder) + L"\\out\\" + found.cFileName;
        std::vector<uint8_t> bytes;
        FILE *f = _wfopen(file.c_str(), L"rb");
        if (!f) continue;
        fseek(f, 0, SEEK_END);
        bytes.resize((size_t)_ftelli64(f));
        fseek(f, 0, SEEK_SET);
        fread(bytes.data(), 1, bytes.size(), f);
        fclose(f);
        Made m;
        MakeIt(bytes, &m);
        CreateDirectoryW((std::wstring(folder) + L"\\out").c_str(), nullptr);
        CreateDirectoryW(out.c_str(), nullptr);
        std::string said = ToUtf8(std::wstring(found.cFileName) + (m.ok ? L": made\n" : L": refused: " + m.why + L"\n"));
        for (const std::wstring &n : m.made.notes) said += "  " + ToUtf8(n) + "\n";
        std::printf("  %s", said.c_str());
        if (FILE *x = _wfopen((out + L"\\said.txt").c_str(), L"wb")) fwrite(said.data(), 1, said.size(), x), fclose(x);
        if (!m.ok) continue;
        if (FILE *x = _wfopen((out + L"\\scene.xml").c_str(), L"wb")) {
            fwrite(m.made.scene.moment->scene.document.data(), 1, m.made.scene.moment->scene.document.size(), x);
            for (const auto &[id, name] : m.made.scene.moment->names) fprintf(x, "<!-- %ls: %s -->\n", id.c_str(), ToUtf8(name).c_str());
            fclose(x);
        }
        const std::function<void(const std::vector<sg::Node> &)> each = [&](const std::vector<sg::Node> &nodes) {
            for (const sg::Node &n : nodes) {
                if (const sd::Pixels *p = PixelsOf(m, n)) WriteLook(out + L"\\" + n.id + L".bmp", p->width, p->height, p->bytes.data());
                each(n.children);
            }
        };
        each(m.scene.nodes);
        const sd::Pixels *ground = PixelsOf(m, m.scene.nodes.front());
        Canvas c{ground->width, ground->height, std::vector<float>((size_t)ground->width * ground->height * 4, 0)};
        Lay(m, m.scene.nodes, (double)m.scene.width / c.w, (double)m.scene.height / c.h, &c);
        std::vector<uint8_t> rest((size_t)c.w * c.h * 4);
        for (size_t i = 0; i < rest.size(); i += 4) {
            const float a = std::max(c.p[i + 3], 1e-6f);
            rest[i] = (uint8_t)std::lround(std::clamp(c.p[i + 2] / a, 0.0f, 1.0f) * 255);
            rest[i + 1] = (uint8_t)std::lround(std::clamp(c.p[i + 1] / a, 0.0f, 1.0f) * 255);
            rest[i + 2] = (uint8_t)std::lround(std::clamp(c.p[i] / a, 0.0f, 1.0f) * 255);
            rest[i + 3] = 255;
        }
        WriteLook(out + L"\\rest.bmp", c.w, c.h, rest.data());
        const auto &own = m.made.picture;
        WriteLook(out + L"\\picture.bmp", own.width, own.height, own.bgra.data());
        if (own.width != c.w || own.height != c.h) continue;
        double sum = 0;
        int most = 0;
        std::vector<uint8_t> diff(rest.size());
        for (size_t i = 0; i < rest.size(); i += 4) {
            int d = 0;
            for (int k = 0; k < 3; ++k) d = std::max(d, std::abs(rest[i + k] - own.bgra[i + k]));
            sum += d;
            most = std::max(most, d);
            diff[i] = diff[i + 1] = diff[i + 2] = (uint8_t)std::min(255, d * 4);
            diff[i + 3] = 255;
        }
        WriteLook(out + L"\\difference.bmp", c.w, c.h, diff.data());
        std::printf("    at rest against its own picture: %.2f on average, %d at most (of 255)\n", sum / (rest.size() / 4), most);
    } while (FindNextFileW(h, &found));
    FindClose(h);
}

// With ANIMELOGON_PSD_FUZZ=<seconds> and ANIMELOGON_PSD_SEEDS=<folder>, the files there are damaged at random for
// that long and each made a scene: refused with a reason or made, never read past (run it in a build with
// AddressSanitizer to see that).
TEST(PsdFilesDamagedAtRandomAreRefusedOrMadeForAsLongAsAsked) {
    const char *seconds = std::getenv("ANIMELOGON_PSD_FUZZ"), *folder = std::getenv("ANIMELOGON_PSD_SEEDS");
    if (!seconds || !folder) return;
    std::vector<std::vector<uint8_t>> seeds;
    WIN32_FIND_DATAA found{};
    HANDLE h = FindFirstFileA((std::string(folder) + "\\*.ps?").c_str(), &found);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (FILE *x = std::fopen((std::string(folder) + "\\" + found.cFileName).c_str(), "rb")) {
            std::fseek(x, 0, SEEK_END);
            std::vector<uint8_t> b((size_t)_ftelli64(x));
            std::fseek(x, 0, SEEK_SET);
            std::fread(b.data(), 1, b.size(), x);
            std::fclose(x);
            seeds.push_back(std::move(b));
        }
    } while (FindNextFileA(h, &found));
    FindClose(h);
    std::mt19937_64 random(5);
    const ULONGLONG until = GetTickCount64() + (ULONGLONG)(std::atof(seconds) * 1000);
    int runs = 0, made = 0;
    while (GetTickCount64() < until && !seeds.empty()) {
        std::vector<uint8_t> bad = seeds[runs++ % seeds.size()];
        const int changes = 1 + (int)(random() % 6);
        for (int c = 0; c < changes && !bad.empty(); ++c) {
            const size_t at = random() % bad.size();
            switch (random() % 5) {
                case 0: bad[at] ^= (uint8_t)(1 << (random() % 8)); break;
                case 1: bad[at] = (uint8_t)random(); break;
                case 2: {
                    const uint32_t values[] = {0, 1, 0x7fffffff, 0xffffffff, 0x80000000, 65535, (uint32_t)random()};
                    const uint32_t v = values[random() % 7];
                    for (int k = 0; k < 4 && at + k < bad.size(); ++k) bad[at + k] = (uint8_t)(v >> (24 - 8 * k));
                    break;
                }
                case 3: bad.resize(at); break;
                case 4: bad.erase(bad.begin() + (std::ptrdiff_t)at, bad.begin() + (std::ptrdiff_t)std::min(bad.size(), at + 1 + random() % 64)); break;
            }
        }
        Made m;
        MakeIt(bad, &m);
        CHECK(m.ok || !m.why.empty());
        made += m.ok;
    }
    std::printf("  %d files damaged, %d of them made\n", runs, made);
}
