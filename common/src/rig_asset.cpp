// A rig as a file, and the reader that takes nothing on trust (animelogon/rig.h has the layout).
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <vector>

#include "animelogon/rig.h"

namespace animelogon::rig {
static_assert(kMaxBytes == scenedraft::kMaxRigBytes);
namespace {

void Put16(std::vector<uint8_t> &out, uint32_t n) {
    out.push_back((uint8_t)n);
    out.push_back((uint8_t)(n >> 8));
}
void Put32(std::vector<uint8_t> &out, uint32_t n) {
    Put16(out, n & 0xFFFF);
    Put16(out, n >> 16);
}
uint32_t U16(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8; }
uint32_t U32(const uint8_t *p) { return U16(p) | U16(p + 2) << 16; }
int32_t I32(const uint8_t *p) { return (int32_t)U32(p); }

bool Fail(std::wstring *why, const wchar_t *s) {
    if (why) *why = s;
    return false;
}

// The id of 32 bytes: its characters, then nothing but zeros.
bool ReadId(const uint8_t *p, std::wstring *id) {
    size_t length = 0;
    while (length < kMaxId && p[length]) ++length;
    for (size_t i = length; i < kMaxId; ++i)
        if (p[i]) return false;
    if (!length || p[0] == '-' || p[length - 1] == '-') return false;
    id->clear();
    for (size_t i = 0; i < length; ++i) {
        const uint8_t c = p[i];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-')) return false;
        id->push_back((wchar_t)c);
    }
    return true;
}

// An id as the file has it: 32 bytes, its characters and then zeros. False when it does not fit.
bool PutId(std::vector<uint8_t> &out, const std::wstring &id) {
    if (id.size() > kMaxId) return false;
    for (size_t i = 0; i < kMaxId; ++i) {
        const wchar_t c = i < id.size() ? id[i] : 0;
        if (c > 127) return false;
        out.push_back((uint8_t)c);
    }
    return true;
}

}  // namespace

std::vector<uint8_t> Write(const Rig &rig) {
    std::vector<uint8_t> out;
    if (rig.bones.size() > kMaxBones || rig.mesh.vertices.size() > kMaxVertices || rig.mesh.triangles.size() > kMaxTriangles * 3 ||
        rig.mesh.triangles.size() % 3 || rig.bindings.size() != rig.mesh.vertices.size() || rig.shapes.size() > kMaxShapes)
        return out;
    const uint32_t header[8]{kMagic,
                             rig.shapes.empty() ? 1u : 2u,
                             (uint32_t)rig.mesh.width,
                             (uint32_t)rig.mesh.height,
                             (uint32_t)rig.bones.size(),
                             (uint32_t)rig.mesh.vertices.size(),
                             (uint32_t)(rig.mesh.triangles.size() / 3),
                             (uint32_t)rig.how};
    for (uint32_t h : header) Put32(out, h);
    for (const BoundBone &b : rig.bones) {
        if (!PutId(out, b.id)) return {};
        for (int v : {b.parent, b.headX, b.headY, b.tailX, b.tailY}) Put32(out, (uint32_t)v);
        Put32(out, b.stiff ? 1 : 0);
    }
    for (size_t v = 0; v < rig.bindings.size(); ++v) {
        Put16(out, rig.mesh.vertices[v].x);
        Put16(out, rig.mesh.vertices[v].y);
        for (uint8_t b : rig.bindings[v].bone) out.push_back(b);
        for (uint16_t w : rig.bindings[v].weight) Put16(out, w);
    }
    for (uint16_t t : rig.mesh.triangles) Put16(out, t);
    if (!rig.shapes.empty()) {
        Put32(out, (uint32_t)rig.shapes.size());
        for (const Shape &shape : rig.shapes) {
            if (shape.moves.size() > kMaxVertices || !PutId(out, shape.id)) return {};
            Put32(out, (uint32_t)shape.moves.size());
            for (const Shape::Move &m : shape.moves) {
                Put16(out, m.vertex);
                Put16(out, (uint16_t)m.x);
                Put16(out, (uint16_t)m.y);
            }
        }
    }
    // Whatever a caller did to the rig, a file that is written can be read.
    if (!Read(out.data(), out.size(), nullptr, nullptr)) out.clear();
    return out;
}

bool Read(const uint8_t *bytes, size_t size, Rig *out, std::wstring *why) {
    if (!bytes || size < kHeaderBytes) return Fail(why, L"rig too short");
    const uint32_t version = U32(bytes + 4);
    if (U32(bytes) != kMagic || (version != 1 && version != 2)) return Fail(why, L"not a rig");
    const uint32_t width = U32(bytes + 8), height = U32(bytes + 12), bones = U32(bytes + 16), vertices = U32(bytes + 20),
                   triangles = U32(bytes + 24);
    if (width < 1 || height < 1 || std::max(width, height) != (uint32_t)kUnits) return Fail(why, L"bad rig size");
    if (bones < 1 || bones > kMaxBones || vertices < 3 || vertices > kMaxVertices || triangles < 1 || triangles > kMaxTriangles)
        return Fail(why, L"bad rig counts");
    if (U32(bytes + 28) >= (uint32_t)kHows) return Fail(why, L"unknown rig weights");
    // The counts are within their limits, so this cannot overflow.
    const size_t meshed = kHeaderBytes + bones * kBoneBytes + vertices * kVertexBytes + triangles * kTriangleBytes;
    if (version == 1 ? size != meshed : size < meshed + 4) return Fail(why, L"rig length does not match");

    Rig rig;
    rig.mesh.width = (int)width;
    rig.mesh.height = (int)height;
    rig.how = (int)U32(bytes + 28);
    const uint8_t *p = bytes + kHeaderBytes;
    rig.bones.resize(bones);
    for (uint32_t i = 0; i < bones; ++i, p += kBoneBytes) {
        BoundBone &b = rig.bones[i];
        if (!ReadId(p, &b.id)) return Fail(why, L"bad bone id");
        for (uint32_t k = 0; k < i; ++k)
            if (rig.bones[k].id == b.id) return Fail(why, L"a bone id twice");
        b.parent = I32(p + 32);
        if (b.parent < -1 || b.parent >= (int)i) return Fail(why, L"bad bone parent");
        b.headX = I32(p + 36), b.headY = I32(p + 40), b.tailX = I32(p + 44), b.tailY = I32(p + 48);
        for (int v : {b.headX, b.headY, b.tailX, b.tailY})
            if (v < -kUnits || v > 2 * kUnits) return Fail(why, L"bad bone place");
        if (b.headX == b.tailX && b.headY == b.tailY) return Fail(why, L"a bone without length");
        const uint32_t flags = U32(p + 52);
        if (flags > 1) return Fail(why, L"unknown bone flags");
        b.stiff = flags == 1;
    }
    rig.mesh.vertices.resize(vertices);
    rig.bindings.resize(vertices);
    for (uint32_t i = 0; i < vertices; ++i, p += kVertexBytes) {
        Vertex &v = rig.mesh.vertices[i];
        Binding &b = rig.bindings[i];
        v.x = (uint16_t)U16(p), v.y = (uint16_t)U16(p + 2);
        if (v.x > width || v.y > height) return Fail(why, L"a vertex outside the layer");
        uint32_t sum = 0;
        for (int k = 0; k < kWeights; ++k) {
            b.bone[k] = p[4 + k];
            b.weight[k] = (uint16_t)U16(p + 8 + 2 * k);
            sum += b.weight[k];
            if (b.bone[k] >= bones || (!b.weight[k] && b.bone[k])) return Fail(why, L"bad weight");
            if (k && b.weight[k] > b.weight[k - 1]) return Fail(why, L"weights out of order");
            for (int o = 0; o < k && b.weight[k]; ++o)
                if (b.bone[o] == b.bone[k]) return Fail(why, L"a bone twice at a vertex");
        }
        if (sum != (uint32_t)kWholeWeight) return Fail(why, L"weights do not add up");
    }
    rig.mesh.triangles.resize((size_t)triangles * 3);
    for (uint32_t i = 0; i < triangles; ++i, p += kTriangleBytes) {
        for (int k = 0; k < 3; ++k) {
            const uint32_t v = U16(p + 2 * k);
            if (v >= vertices) return Fail(why, L"bad triangle");
            rig.mesh.triangles[(size_t)i * 3 + k] = (uint16_t)v;
        }
        // Clockwise as seen, and with an area: which also says that its corners differ.
        const Vertex a = rig.mesh.vertices[U16(p)], b = rig.mesh.vertices[U16(p + 2)], c = rig.mesh.vertices[U16(p + 4)];
        if ((int64_t)(b.x - a.x) * (c.y - a.y) - (int64_t)(b.y - a.y) * (c.x - a.x) <= 0) return Fail(why, L"bad triangle");
    }
    if (version == 2) {
        // Every count is checked against what is left before anything is taken from there.
        const uint8_t *end = bytes + size;
        const uint32_t shapes = U32(p);
        p += 4;
        if (shapes < 1 || shapes > kMaxShapes) return Fail(why, L"bad rig counts");
        rig.shapes.resize(shapes);
        for (uint32_t i = 0; i < shapes; ++i) {
            Shape &shape = rig.shapes[i];
            if ((size_t)(end - p) < kShapeBytes) return Fail(why, L"rig length does not match");
            if (!ReadId(p, &shape.id)) return Fail(why, L"bad shape id");
            for (uint32_t k = 0; k < i; ++k)
                if (rig.shapes[k].id == shape.id) return Fail(why, L"a shape id twice");
            const uint32_t moves = U32(p + kMaxId);
            p += kShapeBytes;
            if (moves > vertices) return Fail(why, L"bad rig counts");
            if ((size_t)(end - p) < (size_t)moves * kMoveBytes) return Fail(why, L"rig length does not match");
            shape.moves.resize(moves);
            for (uint32_t k = 0; k < moves; ++k, p += kMoveBytes) {
                Shape::Move &m = shape.moves[k];
                m.vertex = (uint16_t)U16(p), m.x = (int16_t)U16(p + 2), m.y = (int16_t)U16(p + 4);
                if (m.vertex >= vertices || (k && m.vertex <= shape.moves[k - 1].vertex)) return Fail(why, L"bad shape vertex");
                if (std::abs(m.x) > kUnits || std::abs(m.y) > kUnits || (!m.x && !m.y)) return Fail(why, L"bad shape move");
            }
        }
        if (p != end) return Fail(why, L"rig length does not match");
    }
    if (out) *out = std::move(rig);
    return true;
}

}  // namespace animelogon::rig
