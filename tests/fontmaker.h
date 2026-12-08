// Small TrueType fonts made in memory, with the names and embedding permissions a test wants: one square
// as the glyph of every letter from A to Z, and a collection of several such fonts in one file.
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace fontmaker {

struct Spec {
    std::wstring family = L"Made";
    std::wstring style = L"Regular";
    unsigned weight = 400;
    unsigned fsType = 0;  // OS/2's embedding permissions
    bool os2 = true;      // whether it has an OS/2 table at all
};

class Bytes : public std::vector<uint8_t> {
public:
    Bytes &U16(unsigned v) { return push_back((uint8_t)(v >> 8)), push_back((uint8_t)v), *this; }
    Bytes &U32(uint32_t v) { return U16(v >> 16), U16(v & 0xFFFF), *this; }
    Bytes &Zeros(size_t n) { return insert(end(), n, (uint8_t)0), *this; }
    Bytes &Add(const std::vector<uint8_t> &b) { return insert(end(), b.begin(), b.end()), *this; }
    Bytes &Tag(const std::string &t) { return insert(end(), t.begin(), t.end()), *this; }
};

inline std::map<std::string, Bytes> Tables(const Spec &s) {
    std::map<std::string, Bytes> t;
    t["head"].U32(0x10000).U32(0x10000).U32(0).U32(0x5F0F3CF5).U16(3).U16(1000).Zeros(16).U16(0).U16(0).U16(700).U16(700).U16(0).U16(8).U16(2).U16(0).U16(0);
    t["hhea"].U32(0x10000).U16(800).U16((unsigned)-200).U16(0).U16(800).U16(0).U16(0).U16(700).U16(1).U16(0).Zeros(10).U16(0).U16(2);
    t["maxp"].U32(0x10000).U16(2).U16(4).U16(1).U16(0).U16(0).U16(2).Zeros(16);
    t["hmtx"].U16(800).U16(0).U16(800).U16(0);
    // Glyph 0 is empty; glyph 1 is a square: one contour of four points, each coordinate a 16-bit step.
    Bytes &glyf = t["glyf"];
    glyf.U16(1).U16(0).U16(0).U16(700).U16(700).U16(3).U16(0);
    for (int i = 0; i < 4; ++i) glyf.push_back(1);
    glyf.U16(0).U16(0).U16(700).U16(0).U16(0).U16(700).U16(0).U16((unsigned)-700);
    t["loca"].U16(0).U16(0).U16((unsigned)glyf.size() / 2);
    // A to Z, all glyph 1: one segment through the glyph array, and the one that ends the table.
    Bytes &cmap = t["cmap"];
    cmap.U16(0).U16(1).U16(3).U16(1).U32(12).U16(4).U16(16 + 16 + 52).U16(0).U16(4).U16(4).U16(1).U16(0);
    cmap.U16('Z').U16(0xFFFF).U16(0).U16('A').U16(0xFFFF).U16(0).U16(1).U16(4).U16(0);
    for (int i = 0; i < 26; ++i) cmap.U16(1);
    if (s.os2)
        t["OS/2"].U16(4).U16(800).U16(s.weight).U16(5).U16(s.fsType).Zeros(20).U16(0).Zeros(10).Zeros(16).Tag("MADE").U16(s.weight == 400 ? 0x40 : 0)
            .U16('A').U16('Z').U16(800).U16((unsigned)-200).U16(0).U16(800).U16(200).U32(1).U32(0).U16(500).U16(700).U16(0).U16(32).U16(0);
    t["post"].U32(0x30000).Zeros(28);
    const std::vector<std::pair<unsigned, std::wstring>> names = {{1, s.family + L" " + s.style}, {2, L"Regular"}, {4, s.family + L" " + s.style},
                                                                  {6, L"Made-" + std::to_wstring(s.weight)}, {16, s.family}, {17, s.style}};
    Bytes strings;
    Bytes &name = t["name"];
    name.U16(0).U16((unsigned)names.size()).U16(6 + 12 * (unsigned)names.size());
    for (const auto &[id, text] : names) {
        name.U16(3).U16(1).U16(0x409).U16(id).U16((unsigned)text.size() * 2).U16((unsigned)strings.size());
        for (wchar_t c : text) strings.U16(c);
    }
    name.Add(strings);
    return t;
}

// One font, as it stands in a file `at` bytes from its start: its tables are found by their place in the file.
inline Bytes FontAt(const Spec &spec, size_t at) {
    const std::map<std::string, Bytes> tables = Tables(spec);
    Bytes head, body;
    const unsigned n = (unsigned)tables.size();
    head.U32(0x10000).U16(n).U16(128).U16(3).U16(n * 16 - 128);
    const size_t start = at + 12 + 16 * tables.size();
    for (const auto &[tag, bytes] : tables) {
        uint32_t sum = 0;
        for (size_t i = 0; i < bytes.size(); ++i) sum += (uint32_t)bytes[i] << (24 - 8 * (i % 4));
        head.Tag(tag).U32(sum).U32((uint32_t)(start + body.size())).U32((uint32_t)bytes.size());
        body.Add(bytes).Zeros((4 - bytes.size() % 4) % 4);
    }
    return head.Add(body);
}

inline std::vector<uint8_t> Font(const Spec &spec) { return FontAt(spec, 0); }

inline std::vector<uint8_t> Collection(const std::vector<Spec> &specs) {
    Bytes head, body;
    head.Tag("ttcf").U32(0x10000).U32((uint32_t)specs.size());
    const size_t start = 12 + 4 * specs.size();
    for (const Spec &s : specs) {
        head.U32((uint32_t)(start + body.size()));
        body.Add(FontAt(s, start + body.size()));
    }
    return head.Add(body);
}

}  // namespace fontmaker
