#include "rigpaint.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <deque>
#include <mutex>
#include <numeric>
#include <set>

#include "animelogon/i18n.h"
#include "animelogon/text.h"

#include "rigedit.h"

using namespace animelogon;

namespace app::rigedit {
namespace {

// A difference smaller than this is none: numbers are rounded, and only the largest weights are kept.
constexpr float kNothing = 0.02f;

// The chains of a rig, in the order of their first bones; the bones of one are its id and a number.
struct Chains {
    std::vector<std::wstring> ids;
    std::vector<int> of;  // by bone
    explicit Chains(const rig::Rig &r) {
        for (const rig::BoundBone &b : r.bones) {
            const std::wstring id = b.id.substr(0, b.id.rfind(L'-'));
            const auto at = std::find(ids.begin(), ids.end(), id);
            of.push_back((int)(at - ids.begin()));
            if (at == ids.end()) ids.push_back(id);
        }
    }
    int Find(const std::wstring &id) const {
        const auto at = std::find(ids.begin(), ids.end(), id);
        return at == ids.end() ? -1 : (int)(at - ids.begin());
    }
    size_t size() const { return ids.size(); }
};

void AddTotals(const rig::Binding &b, const Chains &chains, double *out) {
    for (int i = 0; i < rig::kWeights; ++i)
        if (b.weight[i]) out[chains.of[b.bone[i]]] += (double)b.weight[i] / rig::kWholeWeight;
}

// A chain's bones bound by themselves (Alone::Bound), and what to.
using Triangle = std::array<uint16_t, 3>;
struct Kept {
    int width = 0, height = 0;
    std::vector<rig::Vertex> vertices;
    std::vector<Triangle> triangles;
    std::vector<rig::Bone> bones;
    rig::Rig rig;
};
std::mutex &BoundLock() {
    static std::mutex m;
    return m;
}
std::deque<Kept> &BoundKept() {
    static std::deque<Kept> kept;
    return kept;
}

// Which bones of a chain a place follows that follows no other chain.
class Alone {
public:
    Alone(const rig::Rig &r, const Chains &chains) : rig_(r), chains_(chains), made_(chains.size()) {}
    // Adds `total` of chain `c` at vertex `v`, shared among its bones, to `row`.
    void Share(int c, size_t v, double total, double *row) {
        One &one = made_[c];
        if (!one.made) Make(c, &one);
        if (!one.rig.bindings.empty()) {
            const rig::Binding &b = one.rig.bindings[v];
            for (int i = 0; i < rig::kWeights; ++i)
                if (b.weight[i]) row[one.bones[b.bone[i]]] += total * b.weight[i] / rig::kWholeWeight;
            return;
        }
        // No bone of it touches the mesh: the nearest.
        int best = one.bones.front();
        double least = 1e300;
        for (const int i : one.bones) {
            const rig::BoundBone &b = rig_.bones[i];
            const double off = std::hypot((b.headX + b.tailX) / 2.0 - rig_.mesh.vertices[v].x, (b.headY + b.tailY) / 2.0 - rig_.mesh.vertices[v].y);
            if (off < least) least = off, best = i;
        }
        row[best] += total;
    }

private:
    struct One {
        bool made = false;
        rig::Rig rig;
        std::vector<int> bones;
    };
    void Make(int c, One *one) const {
        one->made = true;
        std::vector<rig::Bone> bones;
        for (size_t i = 0; i < rig_.bones.size(); ++i) {
            if (chains_.of[i] != c) continue;
            const rig::BoundBone &b = rig_.bones[i];
            const double w = rig_.mesh.width, h = rig_.mesh.height;
            bones.push_back({b.id, (int)bones.size() - 1, b.headX / w, b.headY / h, b.tailX / w, b.tailY / h, b.stiff});
            one->bones.push_back((int)i);
        }
        one->rig = Bound(rig_.mesh, bones);
    }
    // Binding a chain's bones by themselves takes far longer than the rest of a stroke, and the strokes after it bind
    // the same bones to the same mesh: the last few are kept, as rig::Bind gives them, so nothing else changes. Each
    // stroke puts the triangles in another order (rig::SortTriangles), which Bind does not depend on: they are
    // compared as a set.
    static rig::Rig Bound(const rig::Mesh &mesh, const std::vector<rig::Bone> &bones) {
        std::mutex &m = BoundLock();
        std::deque<Kept> &kept = BoundKept();
        constexpr size_t kKept = 8;
        // Each turned to begin at its least vertex, as seen the same way round, and all of them in order.
        std::vector<Triangle> triangles;
        triangles.reserve(mesh.triangles.size() / 3);
        for (size_t t = 0; t + 2 < mesh.triangles.size(); t += 3) {
            const uint16_t *c = &mesh.triangles[t];
            const int first = c[0] <= c[1] && c[0] <= c[2] ? 0 : c[1] <= c[2] ? 1 : 2;
            triangles.push_back({c[first], c[(first + 1) % 3], c[(first + 2) % 3]});
        }
        std::sort(triangles.begin(), triangles.end());
        const auto same = [&](const Kept &k) {
            const auto bone = [](const rig::Bone &a, const rig::Bone &b) {
                return a.id == b.id && a.parent == b.parent && a.headX == b.headX && a.headY == b.headY && a.tailX == b.tailX && a.tailY == b.tailY && a.stiff == b.stiff;
            };
            return k.width == mesh.width && k.height == mesh.height && k.triangles == triangles &&
                   std::equal(k.vertices.begin(), k.vertices.end(), mesh.vertices.begin(), mesh.vertices.end(),
                              [](const rig::Vertex &a, const rig::Vertex &b) { return a.x == b.x && a.y == b.y; }) &&
                   std::equal(k.bones.begin(), k.bones.end(), bones.begin(), bones.end(), bone);
        };
        {
            std::lock_guard<std::mutex> l(m);
            for (const Kept &k : kept)
                if (same(k)) return k.rig;
        }
        rig::Rig out;
        if (!rig::Bind(mesh, bones, &out, nullptr)) out = {};
        std::lock_guard<std::mutex> l(m);
        kept.push_front({mesh.width, mesh.height, mesh.vertices, std::move(triangles), bones, out});
        if (kept.size() > kKept) kept.pop_back();
        return out;
    }
    const rig::Rig &rig_;
    const Chains &chains_;
    std::vector<One> made_;
};

// A vertex with other totals: what a chain loses it loses in proportion, what it gains goes where its bones are. Only so
// many bones are kept, the largest of every chain first, and those of a chain have its whole total between them: were
// what is left out shared among all, the paint would change a little with every edit that carries it over.
bool Put(rig::Rig *r, const Chains &chains, size_t v, const std::vector<double> &was, const std::vector<double> &now, Alone *alone) {
    std::vector<double> row(r->bones.size(), 0);
    const rig::Binding old = r->bindings[v];
    for (int i = 0; i < rig::kWeights; ++i) {
        if (!old.weight[i]) continue;
        const int c = chains.of[old.bone[i]];
        row[old.bone[i]] += (double)old.weight[i] / rig::kWholeWeight * std::min(1.0, now[c] / was[c]);
    }
    for (size_t c = 0; c < chains.size(); ++c)
        if (now[c] > was[c] + 1e-6) alone->Share((int)c, v, now[c] - was[c], row.data());
    std::array<std::pair<double, int>, rig::kWeights> most{};
    std::vector<double> kept(chains.size(), 0);
    std::vector<int> largest(chains.size(), -1);
    for (int i = 0; i < (int)row.size(); ++i)
        if (int &at = largest[chains.of[i]]; row[i] > 1e-4 && (at < 0 || row[i] > row[at])) at = i;
    int n = 0;
    const auto keep = [&](int bone) {
        most[n++] = {row[bone], bone};
        kept[chains.of[bone]] += row[bone];
        row[bone] = 0;
    };
    while (n < rig::kWeights) {
        int c = -1;
        for (size_t i = 0; i < largest.size(); ++i)
            if (largest[i] >= 0 && kept[i] == 0 && (c < 0 || now[i] > now[c])) c = (int)i;
        if (c < 0) break;
        keep(largest[c]);
    }
    while (n < rig::kWeights) {
        const auto at = std::max_element(row.begin(), row.end());
        if (*at <= 1e-4) break;
        keep((int)(at - row.begin()));
    }
    double sum = 0;
    for (int i = 0; i < n; ++i) {
        const int c = chains.of[most[i].second];
        sum += most[i].first *= now[c] / kept[c];
    }
    if (!(sum > 0)) return false;
    std::sort(most.begin(), most.begin() + n, [](const auto &a, const auto &b) { return a.first != b.first ? a.first > b.first : a.second < b.second; });
    rig::Binding b;
    int left = rig::kWholeWeight;
    for (int i = 0; i < rig::kWeights; ++i) {
        const int w = std::min(left, (int)(most[i].first / sum * rig::kWholeWeight + 0.5));
        if (!w) continue;
        b.bone[i] = (uint8_t)most[i].second;
        b.weight[i] = (uint16_t)w;
        left -= w;
    }
    b.weight[0] = (uint16_t)(b.weight[0] + left);
    if (b.bone == old.bone && b.weight == old.weight) return false;
    r->bindings[v] = b;
    return true;
}

// The triangle a place lies in, by squares of the box.
class Finder {
public:
    explicit Finder(const rig::Mesh &m) : mesh_(m), cells_((size_t)kAcross * kAcross) {
        for (size_t t = 0; t < m.triangles.size(); t += 3) {
            int x0 = kAcross, y0 = kAcross, x1 = 0, y1 = 0;
            for (int i = 0; i < 3; ++i) {
                const rig::Vertex v = m.vertices[m.triangles[t + i]];
                x0 = std::min(x0, Cell(v.x)), x1 = std::max(x1, Cell(v.x));
                y0 = std::min(y0, Cell(v.y)), y1 = std::max(y1, Cell(v.y));
            }
            for (int y = y0; y <= y1; ++y)
                for (int x = x0; x <= x1; ++x) cells_[(size_t)y * kAcross + x].push_back((int)t);
        }
    }
    // Its first index, or -1; `part`, what each corner has of the place.
    int At(double x, double y, double *part) const {
        if (x < 0 || y < 0 || x > rig::kUnits || y > rig::kUnits) return -1;
        for (const int t : cells_[(size_t)Cell(y) * kAcross + Cell(x)]) {
            double sum = 0;
            bool in = true;
            for (int i = 0; i < 3 && in; ++i) {
                const rig::Vertex a = mesh_.vertices[mesh_.triangles[(size_t)t + (i + 1) % 3]], b = mesh_.vertices[mesh_.triangles[(size_t)t + (i + 2) % 3]];
                part[i] = ((double)b.x - a.x) * (y - a.y) - ((double)b.y - a.y) * (x - a.x);
                in = part[i] >= 0;
                sum += part[i];
            }
            if (!in || !(sum > 0)) continue;
            for (int i = 0; i < 3; ++i) part[i] /= sum;
            return t;
        }
        return -1;
    }

private:
    static constexpr int kAcross = 64;
    static int Cell(double v) { return std::clamp((int)(v * kAcross / (rig::kUnits + 1)), 0, kAcross - 1); }
    const rig::Mesh &mesh_;
    std::vector<std::vector<int>> cells_;
};

int Nearest(const rig::Mesh &m, double x, double y, double *away) {
    int best = -1;
    *away = 1e300;
    for (size_t v = 0; v < m.vertices.size(); ++v)
        if (const double off = std::hypot(m.vertices[v].x - x, m.vertices[v].y - y); off < *away) *away = off, best = (int)v;
    return best;
}

// What a stroke comes to: how much of each vertex each chain had and has, and which vertices it touched. Empty
// where it can change nothing.
struct Course {
    std::vector<double> before, total;
    std::vector<uint8_t> touched;
};
Course Follow(const rig::Rig &r, const Chains &chains, const Stroke &s) {
    Course out;
    const int c = chains.Find(s.chain);
    if (c < 0 || !(s.radius > 0) || !(s.strength > 0)) return out;
    std::vector<uint8_t> locked(chains.size(), 0);
    for (const std::wstring &id : s.locked)
        if (const int l = chains.Find(id); l >= 0) locked[l] = 1;
    if (locked[c]) return out;
    // The chain it hangs from, for what it alone held.
    int parent = -1;
    for (size_t i = 0; i < r.bones.size() && parent < 0; ++i)
        if (chains.of[i] == c && r.bones[i].parent >= 0 && chains.of[r.bones[i].parent] != c) parent = chains.of[r.bones[i].parent];

    const rig::Mesh &mesh = r.mesh;
    const size_t n = mesh.vertices.size(), k = chains.size();
    std::vector<std::vector<int>> beside(n);
    for (size_t t = 0; t < mesh.triangles.size(); ++t) {
        const int a = mesh.triangles[t], b = mesh.triangles[t % 3 == 2 ? t - 2 : t + 1];
        beside[a].push_back(b), beside[b].push_back(a);
    }
    auto &[before, total, touched] = out;
    total.assign(n * k, 0);
    touched.assign(n, 0);
    for (size_t v = 0; v < n; ++v) AddTotals(r.bindings[v], chains, &total[v * k]);
    before = total;
    const Finder finder(mesh);
    const double radius = s.radius * rig::kUnits;
    std::vector<int> seen(n, -1), reached;
    for (size_t d = 0; d < s.dabs.size(); ++d) {
        const double x = s.dabs[d].first * mesh.width, y = s.dabs[d].second * mesh.height;
        const auto off = [&](int v) { return std::hypot(mesh.vertices[v].x - x, mesh.vertices[v].y - y); };
        // From what is under its middle, as far as edges inside it lead: not the strand beside it.
        reached.clear();
        double part[3], away = 0;
        if (const int t = finder.At(x, y, part); t >= 0) {
            for (int i = 0; i < 3; ++i) reached.push_back(mesh.triangles[(size_t)t + i]);
        } else if (const int v = Nearest(mesh, x, y, &away); v >= 0 && away < radius) {
            reached.push_back(v);
        }
        for (const int v : reached) seen[v] = (int)d;
        for (size_t i = 0; i < reached.size(); ++i)
            for (const int to : beside[reached[i]])
                if (seen[to] != (int)d && off(to) < radius) seen[to] = (int)d, reached.push_back(to);
        std::vector<std::pair<int, double>> wishes;
        for (const int v : reached) {
            const double f = off(v) / radius;
            if (f >= 1) continue;
            const double amount = std::min(1.0, s.strength) * (1 - f * f) * (1 - f * f), now = total[(size_t)v * k + c];
            double wish = now + (s.kind == rig::BrushKind::Raise ? amount : -amount);
            if (s.kind == rig::BrushKind::Smooth) {
                double sum = 0;
                for (const int to : beside[v]) sum += total[(size_t)to * k + c];
                wish = beside[v].empty() ? now : now + (sum / (double)beside[v].size() - now) * amount;
            }
            wishes.emplace_back(v, wish);
        }
        for (const auto &[v, wish] : wishes) {
            double *row = &total[(size_t)v * k], open = 1, others = 0;
            for (size_t o = 0; o < k; ++o) {
                if (locked[o]) open -= row[o];
                else if ((int)o != c) others += row[o];
            }
            const double now = std::clamp(wish, 0.0, std::max(0.0, open)), rest = open - now;
            if (others > 1e-9) {
                for (size_t o = 0; o < k; ++o)
                    if (!locked[o] && (int)o != c) row[o] *= rest / others;
            } else if (rest > 1e-9) {
                if (parent < 0 || locked[parent]) continue;
                row[parent] = rest;
            }
            row[c] = now;
            touched[v] = 1;
        }
    }
    return out;
}

}  // namespace

Stroke StrokeOf(const json::Value &v) {
    Stroke s;
    const std::wstring kind = v[L"kind"].Str();
    s.kind = kind == L"lower" ? rig::BrushKind::Lower : kind == L"smooth" ? rig::BrushKind::Smooth : rig::BrushKind::Raise;
    s.chain = v[L"chain"].Str();
    s.radius = std::clamp(v[L"radius"].Num(0.05), 0.002, 0.5);
    s.strength = std::clamp(v[L"strength"].Num(0.25), 0.0, 1.0);
    for (const json::Value &p : v[L"points"].Items())
        if (p.size() == 2 && s.dabs.size() < 2000) s.dabs.emplace_back(std::clamp(p[(size_t)0].Num(), -1.0, 2.0), std::clamp(p[(size_t)1].Num(), -1.0, 2.0));
    for (const json::Value &c : v[L"locked"].Items()) s.locked.push_back(c.Str());
    return s;
}

size_t Paint(rig::Rig *r, const Stroke &s) {
    const Chains chains(*r);
    const Course course = Follow(*r, chains, s);
    const size_t k = chains.size();
    Alone alone(*r, chains);
    std::vector<double> was(k), now(k);
    size_t changed = 0;
    for (size_t v = 0; v < course.touched.size(); ++v) {
        if (!course.touched[v]) continue;
        std::copy_n(&course.before[v * k], k, was.begin());
        std::copy_n(&course.total[v * k], k, now.begin());
        changed += Put(r, chains, v, was, now, &alone);
    }
    if (changed) rig::SortTriangles(r);
    return changed;
}

void ForgetBound() {
    std::lock_guard<std::mutex> l(BoundLock());
    BoundKept().clear();
}

std::vector<double> TotalsOf(const rig::Rig &r, const std::wstring &chain, const Stroke *stroke) {
    const Chains chains(r);
    const int c = chains.Find(chain);
    std::vector<double> row(chains.size()), out(r.bindings.size(), 0);
    if (c < 0) return out;
    if (const Course course = stroke ? Follow(r, chains, *stroke) : Course{}; !course.total.empty()) {
        for (size_t v = 0; v < out.size(); ++v) out[v] = course.total[v * chains.size() + c];
        return out;
    }
    for (size_t v = 0; v < out.size(); ++v) {
        std::fill(row.begin(), row.end(), 0.0);
        AddTotals(r.bindings[v], chains, row.data());
        out[v] = row[c];
    }
    return out;
}

void WriteWeights(json::Writer &w, const rig::Rig &r, const json::Value &asked) {
    if (asked[L"mesh"].Bool()) {
        w.Key(L"mesh").BeginObject().Member(L"width", r.mesh.width).Member(L"height", r.mesh.height).Key(L"points").BeginArray();
        for (const rig::Vertex &v : r.mesh.vertices) w.Int(v.x).Int(v.y);
        w.EndArray().Key(L"triangles").BeginArray();
        for (const uint16_t t : r.mesh.triangles) w.Int(t);
        // What each shape moves: the vertex, then how far across and down, in units.
        w.EndArray().Key(L"shapes").BeginObject();
        for (const rig::Shape &shape : r.shapes) {
            w.Key(shape.id).BeginArray();
            for (const rig::Shape::Move &m : shape.moves) w.Int(m.vertex).Int(m.x).Int(m.y);
            w.EndArray();
        }
        w.EndObject().EndObject();
    }
    std::wstring weights;
    weights.reserve(r.bindings.size() * 2);
    // A stroke is an object, as in the edits (rigedit.h Make, weigh).
    const bool drawn = asked[L"stroke"].IsObject();
    const Stroke stroke = drawn ? StrokeOf(asked[L"stroke"]) : Stroke{};
    for (const double v : TotalsOf(r, asked[L"chain"].Str(), drawn ? &stroke : nullptr)) {
        const int byte = std::clamp((int)std::lround(v * 255), 0, 255);
        weights += L"0123456789abcdef"[byte >> 4];
        weights += L"0123456789abcdef"[byte & 15];
    }
    w.Member(L"weights", weights);
}

Painted PaintedOf(const rig::Rig &r, const scenedraft::Pixels *picture, const scenedraft::Pixels *mask, const scenedraft::Pixels *still) {
    Painted out;
    std::vector<rig::Bone> bones;
    const double w = r.mesh.width, h = r.mesh.height;
    for (const rig::BoundBone &b : r.bones) bones.push_back({b.id, b.parent, b.headX / w, b.headY / h, b.tailX / w, b.tailY / h, b.stiff});
    rig::Rig plain;
    if (!Bound(r.mesh, bones, picture, mask, r.how, &plain, nullptr, still)) return out;
    const Chains chains(r);
    const size_t k = chains.size();
    std::vector<float> more(r.bindings.size() * k, 0);
    std::vector<double> is(k), itself(k);
    bool any = false;
    for (size_t v = 0; v < r.bindings.size(); ++v) {
        std::fill(is.begin(), is.end(), 0.0);
        std::fill(itself.begin(), itself.end(), 0.0);
        AddTotals(r.bindings[v], chains, is.data());
        AddTotals(plain.bindings[v], chains, itself.data());
        for (size_t c = 0; c < k; ++c) {
            const float d = (float)(is[c] - itself[c]);
            if (std::abs(d) < kNothing) continue;
            more[v * k + c] = d;
            any = true;
        }
    }
    if (any) out = {r.mesh, chains.ids, std::move(more)};
    return out;
}

void Carry(const Painted &p, const std::vector<std::pair<std::wstring, std::wstring>> &ids, rig::Rig *r) {
    if (p.more.empty()) return;
    const Chains chains(*r);
    const size_t from = p.chains.size(), k = chains.size();
    std::vector<int> to(from, -1);
    for (size_t i = 0; i < from; ++i)
        for (const auto &[was, is] : ids)
            if (was == p.chains[i]) to[i] = chains.Find(is);
    const Finder finder(p.mesh);
    Alone alone(*r, chains);
    std::vector<double> was(k), now(k);
    bool any = false;
    for (size_t v = 0; v < r->bindings.size(); ++v) {
        // Where it was on the mesh there was; the box may have another shape.
        const double x = (double)r->mesh.vertices[v].x * p.mesh.width / r->mesh.width, y = (double)r->mesh.vertices[v].y * p.mesh.height / r->mesh.height;
        double part[3]{1, 0, 0}, away = 0;
        int corner[3]{};
        if (const int t = finder.At(x, y, part); t >= 0) {
            for (int i = 0; i < 3; ++i) corner[i] = p.mesh.triangles[(size_t)t + i];
        } else {
            corner[0] = corner[1] = corner[2] = Nearest(p.mesh, x, y, &away);
            if (corner[0] < 0 || away > 0.03 * rig::kUnits) continue;
            part[0] = 1, part[1] = part[2] = 0;
        }
        std::fill(was.begin(), was.end(), 0.0);
        AddTotals(r->bindings[v], chains, was.data());
        now = was;
        bool differs = false;
        for (size_t c = 0; c < from; ++c) {
            double d = 0;
            for (int i = 0; i < 3; ++i) d += part[i] * p.more[(size_t)corner[i] * from + c];
            if (to[c] < 0 || std::abs(d) < kNothing / 2) continue;
            now[to[c]] = std::max(0.0, now[to[c]] + d);
            differs = true;
        }
        const double sum = std::accumulate(now.begin(), now.end(), 0.0);
        if (!differs || sum < 1e-3) continue;
        for (double &t : now) t /= sum;
        any |= Put(r, chains, v, was, now, &alone);
    }
    if (any) rig::SortTriangles(r);
}

void CarryShapes(const rig::Rig &was, rig::Rig *now, std::vector<std::wstring> *lost) {
    now->shapes.clear();
    if (was.shapes.empty()) return;
    const rig::Mesh &before = was.mesh, &after = now->mesh;
    const Finder inBefore(before), inAfter(after);
    // How far a vertex goes, by vertex, at a place of a mesh's box: what its triangle there has, or the nearest vertex
    // close beside it (as far as Carry looks); false beyond that.
    const auto at = [](const rig::Mesh &mesh, const Finder &finder, const std::vector<std::array<double, 2>> &goes, double x, double y, std::array<double, 2> *out) {
        double part[3]{}, away = 0;
        if (const int t = finder.At(x, y, part); t >= 0) {
            *out = {0, 0};
            for (int i = 0; i < 3; ++i)
                for (int k = 0; k < 2; ++k) (*out)[k] += part[i] * goes[mesh.triangles[(size_t)t + i]][k];
            return true;
        }
        const int v = Nearest(mesh, x, y, &away);
        if (v < 0 || away > 0.03 * rig::kUnits) return false;
        *out = goes[v];
        return true;
    };
    // A place of one box in the other's units: the two may have other shapes. Offsets are parts of the longer side in both.
    const auto in = [](const rig::Mesh &from, const rig::Mesh &to, const rig::Vertex &v) {
        return std::array<double, 2>{(double)v.x * to.width / from.width, (double)v.y * to.height / from.height};
    };
    for (const rig::Shape &shape : was.shapes) {
        std::vector<std::array<double, 2>> old(before.vertices.size(), {0, 0}), carried(after.vertices.size(), {0, 0});
        double most = 0;
        for (const rig::Shape::Move &m : shape.moves) old[m.vertex] = {(double)m.x, (double)m.y}, most = std::max(most, std::hypot((double)m.x, (double)m.y));
        rig::Shape out{shape.id, {}};
        for (size_t v = 0; v < after.vertices.size(); ++v) {
            const auto [x, y] = in(after, before, after.vertices[v]);
            std::array<double, 2> d{0, 0};
            if (!at(before, inBefore, old, x, y, &d)) continue;
            const long long dx = std::clamp<long long>(std::llround(d[0]), -rig::kUnits, rig::kUnits), dy = std::clamp<long long>(std::llround(d[1]), -rig::kUnits, rig::kUnits);
            carried[v] = {(double)dx, (double)dy};
            if (dx || dy) out.moves.push_back({(uint16_t)v, (int16_t)dx, (int16_t)dy});
        }
        // How far off the new mesh takes the points the shape moved, all told: where it is coarse, a moved point lies in a
        // triangle whose corners went otherwise; where it does not reach, the point is not moved at all. A mesh as fine
        // as the old one but laid otherwise blurs a sharp edge of a shape a little, which it keeps; what it moved point
        // by point, or a mesh much coarser, would be lost for the most part.
        double off = 0, moved = 0;
        for (const rig::Shape::Move &m : shape.moves) {
            const auto [x, y] = in(before, after, before.vertices[m.vertex]);
            std::array<double, 2> d{0, 0};
            if (!at(after, inAfter, carried, x, y, &d)) d = {0, 0};
            off += std::hypot(d[0] - m.x, d[1] - m.y);
            moved += std::hypot((double)m.x, (double)m.y);
        }
        if (most > 0 && off > moved / 2) {
            if (lost) lost->push_back(shape.id);
            continue;
        }
        now->shapes.push_back(std::move(out));
    }
}

// --- shapes, as the person makes them ---------------------------------------------------------------------------

namespace {

using Offsets = std::vector<std::array<double, 2>>;  // by vertex, in units
using Point2 = std::array<double, 2>;

rig::Shape *ShapeIn(rig::Rig *r, const std::wstring &id) {
    for (rig::Shape &s : r->shapes)
        if (s.id == id) return &s;
    return nullptr;
}
Offsets Dense(const rig::Rig &r, const rig::Shape &s) {
    Offsets out(r.mesh.vertices.size(), {0, 0});
    for (const rig::Shape::Move &m : s.moves) out[m.vertex] = {(double)m.x, (double)m.y};
    return out;
}
// Rounded to whole units, within the file's bounds; what rounds to nothing is no move.
void Rounded(const Offsets &o, rig::Shape *s) {
    s->moves.clear();
    for (size_t v = 0; v < o.size(); ++v) {
        const long long x = std::clamp<long long>(std::llround(o[v][0]), -rig::kUnits, rig::kUnits), y = std::clamp<long long>(std::llround(o[v][1]), -rig::kUnits, rig::kUnits);
        if (x || y) s->moves.push_back({(uint16_t)v, (int16_t)x, (int16_t)y});
    }
}
// The vertices joined to each by an edge, each once.
std::vector<std::vector<int>> Joined(const rig::Mesh &mesh) {
    std::vector<std::vector<int>> out(mesh.vertices.size());
    for (size_t t = 0; t < mesh.triangles.size(); ++t) {
        const int a = mesh.triangles[t], b = mesh.triangles[t % 3 == 2 ? t - 2 : t + 1];
        out[a].push_back(b), out[b].push_back(a);
    }
    for (std::vector<int> &list : out) {
        std::sort(list.begin(), list.end());
        list.erase(std::unique(list.begin(), list.end()), list.end());
    }
    return out;
}
// A place of the box, 0 to 1 across and down, in units.
Point2 InUnits(const rig::Mesh &m, const json::Value &p, Point2 fallback = {0, 0}) {
    if (p.size() != 2 || !p[(size_t)0].IsNumber() || !p[(size_t)1].IsNumber()) return fallback;
    return {std::clamp(p[(size_t)0].Num(), -1.0, 2.0) * m.width, std::clamp(p[(size_t)1].Num(), -1.0, 2.0) * m.height};
}
// How much of a dab a vertex gets at `f` of the radius from its middle: all of it inside the hard part, falling off
// without a corner to nothing at the rim over the soft part.
double Falloff(double f, double softness) {
    if (f >= 1) return 0;
    const double core = 1 - softness;
    if (f <= core || softness <= 0) return 1;
    const double u = (f - core) / softness;
    return (1 - u * u) * (1 - u * u);
}

// A stroke of the deform brush (rigpaint.h, sculpt).
enum class Sculpt { Push, Smooth, Restore };
struct Brushing {
    Sculpt kind = Sculpt::Push;
    std::vector<Point2> points;  // in units
    double radius = 0, softness = 0.5, strength = 0.5;
    bool mirrored = false;
    double axis = 0;  // in units across
};
void Sculpted(const rig::Mesh &mesh, const std::vector<std::vector<int>> &joined, const Brushing &b, Offsets *off) {
    const size_t n = mesh.vertices.size();
    const auto at = [&](size_t v) { return Point2{mesh.vertices[v].x + (*off)[v][0], mesh.vertices[v].y + (*off)[v][1]}; };
    std::vector<int> seen(n, -1);
    std::vector<int> reached;
    std::vector<double> most(n, 0);  // smoothing and restoring: the most any middle of a dab gives a vertex
    std::vector<Point2> pushed(n, {0, 0});
    std::vector<int> touched;
    int mark = 0;
    // What a middle reaches: from the vertex nearest to it, along edges, as long as they stay inside the radius.
    const auto reach = [&](Point2 middle) {
        reached.clear();
        ++mark;
        int first = -1;
        double least = b.radius;
        for (size_t v = 0; v < n; ++v) {
            const Point2 p = at(v);
            if (const double d = std::hypot(p[0] - middle[0], p[1] - middle[1]); d < least) least = d, first = (int)v;
        }
        if (first < 0) return;
        seen[first] = mark;
        reached.push_back(first);
        for (size_t i = 0; i < reached.size(); ++i)
            for (const int to : joined[reached[i]]) {
                if (seen[to] == mark) continue;
                const Point2 p = at(to);
                if (std::hypot(p[0] - middle[0], p[1] - middle[1]) >= b.radius) continue;
                seen[to] = mark;
                reached.push_back(to);
            }
    };
    const auto give = [&](Point2 middle, Point2 by) {
        reach(middle);
        for (const int v : reached) {
            const Point2 p = at(v);
            const double g = Falloff(std::hypot(p[0] - middle[0], p[1] - middle[1]) / b.radius, b.softness);
            if (g <= 0) continue;
            if (most[v] == 0 && pushed[v][0] == 0 && pushed[v][1] == 0) touched.push_back(v);
            if (b.kind == Sculpt::Push) pushed[v] = {pushed[v][0] + by[0] * g * b.strength, pushed[v][1] + by[1] * g * b.strength};
            else most[v] = std::max(most[v], g * b.strength);
        }
    };
    for (size_t d = 0; d < b.points.size(); ++d) {
        // A push moves what lay under the brush where it was from there to where it is; the others work where it is.
        const bool push = b.kind == Sculpt::Push;
        if (push && d == 0) continue;
        const Point2 middle = push ? b.points[d - 1] : b.points[d];
        const Point2 by = push ? Point2{b.points[d][0] - middle[0], b.points[d][1] - middle[1]} : Point2{0, 0};
        touched.clear();
        give(middle, by);
        if (b.mirrored) give({2 * b.axis - middle[0], middle[1]}, {-by[0], by[1]});
        // All of a dab is reckoned from the offsets before it, so that the order of the vertices says nothing.
        std::vector<std::pair<int, Point2>> next;
        next.reserve(touched.size());
        for (const int v : touched) {
            Point2 o = (*off)[v];
            if (b.kind == Sculpt::Push) {
                o = {o[0] + pushed[v][0], o[1] + pushed[v][1]};
            } else if (b.kind == Sculpt::Restore) {
                const double keep = 1 - std::min(1.0, most[v]);
                o = {o[0] * keep, o[1] * keep};
            } else if (!joined[v].empty()) {
                Point2 sum{0, 0};
                for (const int to : joined[v]) sum = {sum[0] + (*off)[to][0], sum[1] + (*off)[to][1]};
                const double k = std::min(1.0, most[v]), count = (double)joined[v].size();
                o = {o[0] + (sum[0] / count - o[0]) * k, o[1] + (sum[1] / count - o[1]) * k};
            }
            next.emplace_back(v, o);
            most[v] = 0;
            pushed[v] = {0, 0};
        }
        for (const auto &[v, o] : next) (*off)[v] = {std::clamp(o[0], (double)-rig::kUnits, (double)rig::kUnits), std::clamp(o[1], (double)-rig::kUnits, (double)rig::kUnits)};
    }
}

// What the offsets `o` of a mesh come to at a place at rest: as its triangle there has them, or the nearest vertex close
// beside it; false where the mesh is not.
bool Sample(const rig::Mesh &mesh, const Finder &finder, const Offsets &o, double x, double y, Point2 *out) {
    double part[3]{}, away = 0;
    if (const int t = finder.At(x, y, part); t >= 0) {
        *out = {0, 0};
        for (int i = 0; i < 3; ++i)
            for (int k = 0; k < 2; ++k) (*out)[k] += part[i] * o[mesh.triangles[(size_t)t + i]][k];
        return true;
    }
    const int v = Nearest(mesh, x, y, &away);
    if (v < 0 || away > 0.03 * rig::kUnits) return false;
    *out = o[v];
    return true;
}
// Left for right about x = axis (in units): false, with nothing changed, where the mesh opposite would take less than half
// of what the shape moved.
bool Mirror(const rig::Mesh &mesh, double axis, Offsets *off) {
    const Finder finder(mesh);
    Offsets out(off->size(), {0, 0});
    for (size_t v = 0; v < out.size(); ++v) {
        Point2 d{0, 0};
        if (Sample(mesh, finder, *off, 2 * axis - mesh.vertices[v].x, mesh.vertices[v].y, &d)) out[v] = {-d[0], d[1]};
    }
    double wrong = 0, moved = 0;
    for (size_t v = 0; v < out.size(); ++v) {
        const Point2 o = (*off)[v];
        if (o[0] == 0 && o[1] == 0) continue;
        Point2 d{0, 0};
        if (!Sample(mesh, finder, out, 2 * axis - mesh.vertices[v].x, mesh.vertices[v].y, &d)) d = {0, 0};
        wrong += std::hypot(d[0] + o[0], d[1] - o[1]);
        moved += std::hypot(o[0], o[1]);
    }
    if (moved > 0 && wrong > moved / 2) return false;
    *off = std::move(out);
    return true;
}

std::wstring NameOf(const json::Value &v) {
    const std::wstring name(Trim(v[L"name"].Str()));
    const bool fits = name.size() <= 64 && std::none_of(name.begin(), name.end(), [](wchar_t c) { return c < 32 || c == 127; });
    return fits ? name : std::wstring();
}
std::wstring FreshShape(const rig::Rig &r) {
    long long most = 0;
    for (const rig::Shape &s : r.shapes) {
        long long n = 0;
        if (s.id.rfind(L"shape-", 0) == 0 && ParseInt(std::wstring_view(s.id).substr(6), &n)) most = std::max(most, n);
    }
    return L"shape-" + std::to_wstring(most + 1);
}

const std::set<std::wstring> &ShapeEdits() {
    static const std::set<std::wstring> kinds{L"shapeAdd", L"shapeDuplicate", L"shapeRemove", L"shapeReset", L"shapeMirror", L"sculpt", L"shapeDrag"};
    return kinds;
}

}  // namespace

bool IsShapeEdit(const json::Value &edit) { return ShapeEdits().count(edit[L"do"].Str()) != 0; }

bool EditShapes(rig::Rig *r, const std::vector<json::Value> &edits, ShapesMade *out) {
    const rig::Mesh &mesh = r->mesh;
    std::vector<std::vector<int>> joined;
    const auto fail = [&](const char *key) {
        out->why = i18n::Tr(key);
        return false;
    };
    for (const json::Value &v : edits) {
        const std::wstring what = v[L"do"].Str(), id = v[L"shape"].Str();
        if (what == L"shapeAdd" || what == L"shapeDuplicate") {
            if (r->shapes.size() >= rig::kMaxShapes) {
                out->why = i18n::Tr("project.refused.shapes", {{L"n", std::to_wstring(rig::kMaxShapes)}});
                return false;
            }
            const rig::Shape *of = what == L"shapeAdd" ? nullptr : ShapeIn(r, id);
            if (what == L"shapeDuplicate" && !of) return fail("project.refused.gone");
            rig::Shape made = of ? *of : rig::Shape{};
            made.id = FreshShape(*r);
            out->made.push_back(made.id);
            if (const std::wstring name = NameOf(v); !name.empty()) out->named.emplace_back(made.id, name);
            r->shapes.push_back(std::move(made));
            continue;
        }
        rig::Shape *shape = ShapeIn(r, id);
        if (!shape || !IsShapeEdit(v)) return fail("project.refused.gone");
        if (what == L"shapeRemove") {
            r->shapes.erase(r->shapes.begin() + (shape - r->shapes.data()));
            continue;
        }
        if (what == L"shapeReset") {
            shape->moves.clear();
            continue;
        }
        Offsets off = Dense(*r, *shape);
        if (what == L"shapeMirror") {
            if (!Mirror(mesh, std::clamp(v[L"axis"].Num(0.5), -1.0, 2.0) * mesh.width, &off)) return fail("project.refused.mirror");
        } else if (what == L"sculpt") {
            Brushing b;
            const std::wstring kind = v[L"kind"].Str();
            if (kind != L"push" && kind != L"smooth" && kind != L"restore") return fail("project.refused.value");
            b.kind = kind == L"smooth" ? Sculpt::Smooth : kind == L"restore" ? Sculpt::Restore : Sculpt::Push;
            b.radius = std::clamp(v[L"radius"].Num(0.05), 0.002, 0.5) * rig::kUnits;
            b.softness = std::clamp(v[L"softness"].Num(0.5), 0.0, 1.0);
            b.strength = std::clamp(v[L"strength"].Num(0.5), 0.0, 1.0);
            for (const json::Value &p : v[L"points"].Items())
                if (p.size() == 2 && b.points.size() < 4000) b.points.push_back(InUnits(mesh, p));
            if (v[L"axis"].IsNumber()) b.mirrored = true, b.axis = std::clamp(v[L"axis"].Num(), -1.0, 2.0) * mesh.width;
            if (joined.empty()) joined = Joined(mesh);
            Sculpted(mesh, joined, b, &off);
        } else if (what == L"shapeDrag") {
            const Point2 about = InUnits(mesh, v[L"about"]), move = InUnits(mesh, v[L"move"]);
            const json::Value &scale = v[L"scale"];
            const double sx = scale.size() == 2 ? std::clamp(scale[(size_t)0].Num(1), -20.0, 20.0) : 1, sy = scale.size() == 2 ? std::clamp(scale[(size_t)1].Num(1), -20.0, 20.0) : 1;
            const double turn = std::clamp(v[L"turn"].Num(), -3600.0, 3600.0) * 3.14159265358979323846 / 180, c = std::cos(turn), s = std::sin(turn);
            std::vector<uint8_t> taken(off.size(), 0);
            for (const json::Value &item : v[L"vertices"].Items()) {
                const double n = item.Num(-1);
                if (!(n >= 0 && n < (double)off.size()) || n != std::floor(n)) return fail("project.refused.value");
                const size_t vertex = (size_t)n;
                if (taken[vertex]) continue;
                taken[vertex] = 1;
                const double x = mesh.vertices[vertex].x + off[vertex][0] - about[0], y = mesh.vertices[vertex].y + off[vertex][1] - about[1];
                // Scaled, then turned clockwise as seen (y runs down), then moved.
                const double px = x * sx, py = y * sy;
                const Point2 to{about[0] + px * c - py * s + move[0], about[1] + px * s + py * c + move[1]};
                off[vertex] = {std::clamp(to[0] - mesh.vertices[vertex].x, (double)-rig::kUnits, (double)rig::kUnits),
                               std::clamp(to[1] - mesh.vertices[vertex].y, (double)-rig::kUnits, (double)rig::kUnits)};
            }
        }
        Rounded(off, shape);
    }
    return true;
}

std::vector<std::array<int, 2>> OffsetsOf(const rig::Rig &r, const std::wstring &id) {
    std::vector<std::array<int, 2>> out(r.mesh.vertices.size(), {0, 0});
    for (const rig::Shape &s : r.shapes)
        if (s.id == id)
            for (const rig::Shape::Move &m : s.moves) out[m.vertex] = {m.x, m.y};
    return out;
}

}  // namespace app::rigedit
