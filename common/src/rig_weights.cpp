// How much each vertex of a mesh follows each bone (animelogon/rig.h).
//
// On a chain of bones the weights are given: a quadratic B-spline over its joints. From there they
// spread through the mesh as the solution of Laplace's equation, the steady state of heat: smooth,
// between 0 and 1, adding up to 1 without being made to, level across a strand, and never over a gap.
// A matrix of the mesh is factored once and solved once a bone.
#include <algorithm>
#include <cmath>
#include <future>
#include <numeric>
#include <queue>
#include <set>
#include <vector>

#include "animelogon/rig.h"

namespace animelogon::rig {
namespace {

struct V2 {
    double x = 0, y = 0;
};
double Length(double x, double y) { return std::sqrt(x * x + y * y); }

bool IsId(const std::wstring &s) {
    if (s.empty() || s.size() > kMaxId) return false;
    for (wchar_t c : s)
        if (!((c >= L'a' && c <= L'z') || (c >= L'0' && c <= L'9') || c == L'-')) return false;
    return s.front() != L'-' && s.back() != L'-';
}

// --- Chains ---

// Bones that carry on from one another, and how the places along them follow them.
struct Chain {
    std::vector<int> bones;
    int parent = -1;               // what the first one hangs from
    std::vector<V2> joints;        // where the pieces meet
    std::vector<double> knots;     // how far along each of those is
    std::vector<int> controls;     // the bone of each piece, with one before and one after
};

// A stiff bone is three pieces, the middle one long: the spline bends only where pieces of different
// bones are near.
constexpr double kStiffEnd = 0.18;

std::vector<Chain> Chains(const std::vector<BoundBone> &bones) {
    const int n = (int)bones.size();
    // The child that carries on from a bone: its head at the bone's tail, of the same kind, and the
    // straightest of those.
    std::vector<int> next(n, -1);
    std::vector<double> straight(n, -2);
    std::vector<bool> carried(n, false);
    auto length = [&](int b) { return Length(bones[b].tailX - bones[b].headX, bones[b].tailY - bones[b].headY); };
    for (int b = 0; b < n; ++b) {
        const int p = bones[b].parent;
        if (p < 0 || bones[p].stiff != bones[b].stiff) continue;
        const double off = Length(bones[b].headX - bones[p].tailX, bones[b].headY - bones[p].tailY);
        if (off > 0.15 * std::min(length(p), length(b))) continue;
        const double along = ((double)(bones[p].tailX - bones[p].headX) * (bones[b].tailX - bones[b].headX) +
                              (double)(bones[p].tailY - bones[p].headY) * (bones[b].tailY - bones[b].headY)) /
                             (length(p) * length(b));
        if (along > straight[p]) {
            if (next[p] >= 0) carried[next[p]] = false;
            next[p] = b;
            straight[p] = along;
            carried[b] = true;
        }
    }
    std::vector<Chain> chains;
    for (int b = 0; b < n; ++b) {
        if (carried[b]) continue;
        Chain c;
        c.parent = bones[b].parent;
        c.controls.push_back(c.parent >= 0 ? c.parent : b);
        c.knots.push_back(0);
        c.joints.push_back({(double)bones[b].headX, (double)bones[b].headY});
        for (int k = b; k >= 0; k = next[k]) {
            c.bones.push_back(k);
            const V2 from = c.joints.back(), to{(double)bones[k].tailX, (double)bones[k].tailY};
            const double start = c.knots.back(), whole = Length(to.x - from.x, to.y - from.y);
            for (double part : bones[k].stiff ?std::vector<double>{kStiffEnd, 1 - kStiffEnd, 1} : std::vector<double>{1}) {
                c.knots.push_back(start + whole * part);
                c.joints.push_back({from.x + (to.x - from.x) * part, from.y + (to.y - from.y) * part});
                c.controls.push_back(k);
            }
        }
        c.controls.push_back(c.controls.back());
        chains.push_back(std::move(c));
    }
    return chains;
}

// Adds to `row` (one value a bone) what the place `s` along the chain takes from each bone, times
// `share`. At the chain's start that is its parent alone, at its end its last bone.
void AddSpline(const Chain &chain, double s, double share, double *row) {
    const std::vector<double> &k = chain.knots;
    const int spans = (int)k.size() - 1;
    s = std::clamp(s, 0.0, k.back());
    int i = 0;
    while (i + 1 < spans && s >= k[i + 1]) ++i;
    const double a = k[std::max(0, i - 1)], b = k[i], c = k[i + 1], d = k[std::min(spans, i + 2)];
    const double before = (c - s) * (c - s) / ((c - a) * (c - b)), after = (s - b) * (s - b) / ((d - b) * (c - b));
    row[chain.controls[i]] += share * before;
    row[chain.controls[i + 1]] += share * (1 - before - after);
    row[chain.controls[i + 2]] += share * after;
}

// As AddSpline, but from the middle of one piece to the middle of the next only those two: a place between two chains
// can then go by both with the four bones a vertex has.
void AddHat(const Chain &chain, double s, double share, double *row) {
    const std::vector<double> &k = chain.knots;
    const int spans = (int)k.size() - 1;
    const auto node = [&](int j) { return j == 0 ? k[0] : j > spans ? k[spans] : (k[j - 1] + k[j]) / 2; };
    s = std::clamp(s, 0.0, k.back());
    int j = 0;
    while (j < spans && s > node(j + 1)) ++j;
    const double a = node(j), b = node(j + 1), t = b > a ? (s - a) / (b - a) : 0;
    row[chain.controls[j]] += share * (1 - t);
    row[chain.controls[j + 1]] += share * t;
}

// How far along the chain the place on it nearest to `p` is.
double AlongOf(const Chain &chain, V2 p) {
    double least = 1e300, along = 0;
    for (size_t i = 0; i + 1 < chain.joints.size(); ++i) {
        const V2 a = chain.joints[i], b = chain.joints[i + 1];
        const double dx = b.x - a.x, dy = b.y - a.y, square = dx * dx + dy * dy;
        const double t = square > 0 ? std::clamp(((p.x - a.x) * dx + (p.y - a.y) * dy) / square, 0.0, 1.0) : 0;
        const double off = Length(a.x + dx * t - p.x, a.y + dy * t - p.y);
        if (off < least) least = off, along = chain.knots[i] + t * (chain.knots[i + 1] - chain.knots[i]);
    }
    return along;
}

// --- The mesh as a graph ---

struct Graph {
    struct Edge {
        int to;
        double conduct;
    };
    std::vector<std::vector<Edge>> edges;  // a vertex
    std::vector<int> part;                 // which separate part of the mesh a vertex is in
    int parts = 0;
};

Graph Connect(const Mesh &mesh) {
    Graph g;
    const int n = (int)mesh.vertices.size();
    g.edges.resize(n);
    auto add = [&](int a, int b, double conduct) {
        for (Graph::Edge &e : g.edges[a])
            if (e.to == b) {
                e.conduct += conduct;
                return;
            }
        g.edges[a].push_back({b, conduct});
    };
    for (size_t t = 0; t + 2 < mesh.triangles.size(); t += 3)
        for (int i = 0; i < 3; ++i) {
            // Half the cotangent of the angle opposite an edge: linear finite elements.
            const int o = mesh.triangles[t + i], a = mesh.triangles[t + (i + 1) % 3], b = mesh.triangles[t + (i + 2) % 3];
            const double ax = (double)mesh.vertices[a].x - mesh.vertices[o].x, ay = (double)mesh.vertices[a].y - mesh.vertices[o].y;
            const double bx = (double)mesh.vertices[b].x - mesh.vertices[o].x, by = (double)mesh.vertices[b].y - mesh.vertices[o].y;
            const double half = 0.5 * (ax * bx + ay * by) / std::max(1.0, std::abs(ax * by - ay * bx));
            add(a, b, half);
            add(b, a, half);
        }
    // Blunt angles at the outline would make some of them negative, and the weights leave 0..1.
    for (auto &list : g.edges)
        for (Graph::Edge &e : list) e.conduct = std::clamp(e.conduct, 0.05, 20.0);
    g.part.assign(n, -1);
    std::vector<int> queue;
    for (int s = 0; s < n; ++s) {
        if (g.part[s] >= 0) continue;
        queue.assign(1, s);
        g.part[s] = g.parts;
        for (size_t i = 0; i < queue.size(); ++i)
            for (const Graph::Edge &e : g.edges[queue[i]])
                if (g.part[e.to] < 0) {
                    g.part[e.to] = g.parts;
                    queue.push_back(e.to);
                }
        ++g.parts;
    }
    return g;
}

// Solves (Laplacian + hold) w = hold * wish for several right sides over some of the vertices, which
// must be whole parts of the mesh: an envelope Cholesky factorisation in the reverse Cuthill-McKee
// order, which keeps what has to be stored near the diagonal.
class Spreader {
public:
    Spreader(const Graph &g, const std::vector<int> &vertices, const std::vector<double> &hold) : order_() {
        std::vector<int> place(g.edges.size(), -1);
        std::vector<uint8_t> taken(g.edges.size(), 0), member(g.edges.size(), 0);
        for (int v : vertices) member[v] = 1;
        for (int s : vertices) {
            if (taken[s]) continue;
            // From a vertex at the far end: the last one a search from anywhere reaches, twice.
            int from = s;
            for (int again = 0; again < 2; ++again) from = Last(g, from);
            size_t at = order_.size();
            order_.push_back(from);
            taken[from] = 1;
            for (; at < order_.size(); ++at) {
                std::vector<int> around;
                for (const Graph::Edge &e : g.edges[order_[at]])
                    if (!taken[e.to]) {
                        taken[e.to] = 1;
                        around.push_back(e.to);
                    }
                std::sort(around.begin(), around.end(), [&](int a, int b) {
                    return g.edges[a].size() != g.edges[b].size() ? g.edges[a].size() < g.edges[b].size() : a < b;
                });
                order_.insert(order_.end(), around.begin(), around.end());
            }
        }
        std::reverse(order_.begin(), order_.end());
        const int n = (int)order_.size();
        for (int i = 0; i < n; ++i) place[order_[i]] = i;
        first_.resize(n);
        start_.resize(n + 1, 0);
        for (int i = 0; i < n; ++i) {
            first_[i] = i;
            for (const Graph::Edge &e : g.edges[order_[i]]) first_[i] = std::min(first_[i], place[e.to]);
            start_[i + 1] = start_[i] + (i - first_[i] + 1);
        }
        value_.assign(start_[n], 0);
        for (int i = 0; i < n; ++i) {
            double *row = Row(i), sum = hold[order_[i]];
            for (const Graph::Edge &e : g.edges[order_[i]]) {
                sum += e.conduct;
                if (place[e.to] < i) row[place[e.to]] = -e.conduct;
            }
            row[i] = sum;
        }
        for (int i = 0; i < n; ++i) {
            double *row = Row(i);
            for (int j = first_[i]; j < i; ++j) {
                const double *other = Row(j);
                double sum = row[j];
                for (int k = std::max(first_[i], first_[j]); k < j; ++k) sum -= row[k] * other[k];
                row[j] = sum / other[j];
            }
            double sum = row[i];
            for (int k = first_[i]; k < i; ++k) sum -= row[k] * row[k];
            row[i] = std::sqrt(std::max(sum, 1e-12));
        }
    }

    // `at(vertex)` is the right side going in and the solution coming out.
    template <typename At>
    void Solve(At at) {
        const int n = (int)order_.size();
        work_.resize(n);
        for (int i = 0; i < n; ++i) {
            const double *row = Row(i);
            double sum = at(order_[i]);
            for (int k = first_[i]; k < i; ++k) sum -= row[k] * work_[k];
            work_[i] = sum / row[i];
        }
        for (int i = n - 1; i >= 0; --i) {
            const double *row = Row(i);
            work_[i] /= row[i];
            for (int k = first_[i]; k < i; ++k) work_[k] -= row[k] * work_[i];
        }
        for (int i = 0; i < n; ++i) at(order_[i]) = work_[i];
    }

private:
    // A row's values, addressed by their column.
    double *Row(int i) { return value_.data() + (std::ptrdiff_t)start_[i] - first_[i]; }
    static int Last(const Graph &g, int from) {
        std::vector<uint8_t> seen(g.edges.size(), 0);
        std::vector<int> queue{from};
        seen[from] = 1;
        for (size_t i = 0; i < queue.size(); ++i)
            for (const Graph::Edge &e : g.edges[queue[i]])
                if (!seen[e.to]) {
                    seen[e.to] = 1;
                    queue.push_back(e.to);
                }
        return queue.back();
    }

    std::vector<int> order_, first_;
    std::vector<size_t> start_;
    std::vector<double> value_, work_;
};

// Which triangles a line crosses, by looking only at those near it.
class Finder {
public:
    explicit Finder(const Mesh &mesh) : mesh_(mesh) {
        cells_.resize((size_t)kSide * kSide);
        for (size_t t = 0; t + 2 < mesh.triangles.size(); t += 3) {
            const Vertex a = V(t), b = V(t + 1), c = V(t + 2);
            for (int y = Cell(std::min({a.y, b.y, c.y})); y <= Cell(std::max({a.y, b.y, c.y})); ++y)
                for (int x = Cell(std::min({a.x, b.x, c.x})); x <= Cell(std::max({a.x, b.x, c.x})); ++x)
                    cells_[(size_t)y * kSide + x].push_back((int)t);
        }
    }
    // The first index of the triangle a place lies in, or -1; `part` (optional) how much of each corner is
    // in the place.
    int At(double x, double y, double *part = nullptr) const {
        if (x < 0 || y < 0 || x > kUnits || y > kUnits) return -1;
        for (int t : cells_[(size_t)Cell((int)y) * kSide + Cell((int)x)]) {
            double side[3];
            for (int i = 0; i < 3; ++i) {
                const Vertex p = V((size_t)t + (i + 1) % 3), q = V((size_t)t + (i + 2) % 3);
                side[i] = ((double)q.x - p.x) * (y - p.y) - ((double)q.y - p.y) * (x - p.x);
            }
            if (side[0] < 0 || side[1] < 0 || side[2] < 0) continue;
            for (int i = 0; i < 3 && part; ++i) part[i] = side[i] / (side[0] + side[1] + side[2]);
            return t;
        }
        return -1;
    }

private:
    static constexpr int kSide = 96;
    static int Cell(int v) { return v * kSide / (kUnits + 1); }
    Vertex V(size_t corner) const { return mesh_.vertices[mesh_.triangles[corner]]; }
    const Mesh &mesh_;
    std::vector<std::vector<int>> cells_;
};

// --- Keeping them ---

// A row of weights as a vertex keeps it: the kWeights largest. One that is hardly larger than the next
// is lowered, to nothing where they are equal, so that a bone takes another's place among them without
// a jump; the larger ones stay nearly as they are. `evenly`: all are lowered by the next, so that the one giving way does
// so no faster than the weights themselves change, at the cost of the larger ones' proportions.
// They come to `whole` together, in at most `slots` places.
using Slots = std::array<std::pair<int, int>, kWeights>;  // weight, bone
Slots Keep(const double *row, int bones, int whole, int slots, bool evenly = false) {
    struct One {
        double weight;
        int bone;
    };
    std::array<One, kWeights + 1> top{};
    for (One &o : top) o = {0, -1};
    for (int b = 0; b < bones; ++b) {
        if (row[b] <= 0) continue;
        One now{row[b], b};
        for (One &o : top)
            if (now.weight > o.weight) std::swap(now, o);
    }
    const double next = top[slots].weight < top[0].weight ? top[slots].weight : 0;
    double sum = 0;
    for (int i = 0; i < slots; ++i) {
        const double w = top[i].weight;
        sum += top[i].weight = evenly ? std::max(0.0, w - next) : std::sqrt(std::max(0.0, w * w - next * next));
    }
    Slots kept{};
    int given = 0;
    for (int i = 0; i < slots && sum > 0; ++i) {
        if (top[i].bone < 0) continue;
        // Never more than is left: of a whole of one, two that are equal would each get it.
        kept[i] = {std::min((int)(top[i].weight / sum * whole + 0.5), whole - given), top[i].bone};
        given += kept[i].first;
    }
    if (sum > 0) kept[0].first += whole - given;  // the rounding goes to the largest
    return kept;
}
Binding InOrder(Slots kept) {
    std::sort(kept.begin(), kept.end(), [](auto a, auto b) { return a.first != b.first ? a.first > b.first : a.second < b.second; });
    Binding out;
    for (int i = 0; i < kWeights; ++i) {
        out.weight[i] = (uint16_t)kept[i].first;
        out.bone[i] = (uint8_t)(kept[i].first ? kept[i].second : 0);
    }
    return out;
}

// How much of its share of a place a chain keeps, by how large that is against the largest one's: all
// of it when it is as large, less and less below, and nothing from kNone down. So shares that are equal
// stay so, and what lies at one chain is not moved at all by another.
constexpr double kNone = 0.06;
double Smooth(double x) {
    x = std::clamp(x, 0.0, 1.0);
    return x * x * (3 - 2 * x);
}
double Kept(double ratio) { return Smooth((ratio - kNone) / (1 - kNone)); }
// How wide a passage between two chains that sway is at least, as many times as they come apart there: any narrower,
// the picture between them would be pressed together or drawn out. The Editor makes the passage from what sways to what
// rests as wide (rigedit.cpp).
constexpr double kPassage = 2.7;
// Below this part of a vertex, what rests has no place of its own among its weights at once (Bind, with a wind).
constexpr double kSlight = 0.04;

// How far the weights are evened out at the end, in lengths of a bone (of a stiff one's end).
constexpr double kEvened = 0.1;

std::vector<int> ChainOfBone(const std::vector<BoundBone> &bones, const std::vector<Chain> &chains) {
    std::vector<int> of(bones.size(), 0);
    for (size_t c = 0; c < chains.size(); ++c)
        for (int b : chains[c].bones) of[b] = (int)c;
    return of;
}

bool BindTo(const Mesh &mesh, const std::vector<Bone> &bones, const std::vector<uint8_t> &holds, Rig *out, std::wstring *why, std::vector<int> *as = nullptr,
            const Resting *passing = nullptr);

}  // namespace

bool CheckBones(const std::vector<Bone> &bones, std::wstring *why) {
    auto fail = [&](const wchar_t *s) {
        if (why) *why = s;
        return false;
    };
    if (bones.empty()) return fail(L"no bones");
    if (bones.size() > kMaxBones) return fail(L"too many bones");
    std::set<std::wstring> ids;
    for (size_t i = 0; i < bones.size(); ++i) {
        const Bone &b = bones[i];
        if (!IsId(b.id) || !ids.insert(b.id).second) return fail(L"bones need unique ids");
        if (b.parent < -1 || b.parent >= (int)i) return fail(L"a bone's parent comes before it");
        for (double v : {b.headX, b.headY, b.tailX, b.tailY})
            if (!(v >= -1 && v <= 2)) return fail(L"a bone lies too far outside the layer");
        if (Length(b.tailX - b.headX, b.tailY - b.headY) < 0.001) return fail(L"a bone has no length");
    }
    return true;
}

bool Bind(const Mesh &mesh, const std::vector<Bone> &bones, Rig *out, std::wstring *why, const Resting *resting) {
    if (!CheckBones(bones, why)) return false;
    const int m = (int)bones.size();
    if (!resting || resting->bones.size() != bones.size() || !resting->much) return BindTo(mesh, bones, std::vector<uint8_t>(m, 1), out, why);
    // The chain that rests and the others each bound as if the other did not lie there, then mixed.
    std::vector<uint8_t> others;
    for (const uint8_t r : resting->bones) others.push_back(!r);
    Rig rig, still;
    std::vector<int> as;
    auto held = std::async(std::launch::async, [&] { return BindTo(mesh, bones, resting->bones, &still, nullptr); });
    const bool moved = BindTo(mesh, bones, others, &rig, why, &as, resting->wind ? resting : nullptr);
    // Without one of them on the layer there is nothing to tell apart.
    if (!held.get() || !moved) return BindTo(mesh, bones, std::vector<uint8_t>(m, 1), out, why);
    std::vector<double> rests = resting->much(rig);
    rests.resize(rig.bindings.size(), 1.0);
    // Each side keeps exactly its share, or the passage between them would not be as even as it was given. A place on a
    // strand goes by three of its bones; those that rest, and go as one, have what is left of the weights.
    std::vector<double> moves(m), holds(m);
    const auto shares = [&](size_t v) {
        const double much = std::clamp(rests[v], 0.0, 1.0);
        std::fill(moves.begin(), moves.end(), 0.0), std::fill(holds.begin(), holds.end(), 0.0);
        for (int i = 0; i < kWeights; ++i) {
            const Binding &a = rig.bindings[v], &b = still.bindings[v];
            (resting->bones[a.bone[i]] ? holds : moves)[a.bone[i]] += (1 - much) * a.weight[i];
            holds[b.bone[i]] += much * b.weight[i];
        }
        return (int)(std::accumulate(moves.begin(), moves.end(), 0.0) + 0.5);
    };
    // Where what rests has a part, the others keep three places; where it has none, four. Dropping the fourth at once
    // where the rest's part begins would crease the hair there, so with `giving` it gives way before, over the way that
    // says, and is gone where the rest's part begins: `given` is how much of it stays.
    std::vector<double> given;
    if (resting->giving) {
        const size_t n = rig.bindings.size();
        std::vector<double> far(n, 1e300), way(n, 0);
        using Near = std::pair<double, int>;
        std::priority_queue<Near, std::vector<Near>, std::greater<Near>> next;
        std::vector<uint8_t> four(n, 0);  // whether a vertex that nothing rests at goes by four bones
        for (size_t v = 0; v < n; ++v) {
            if (shares(v) < kWholeWeight) far[v] = 0, next.emplace(0.0, (int)v);
            else four[v] = rig.bindings[v].weight[kWeights - 1] > 0;
        }
        // The way: kPassage times as far as the vertex goes in the wind, as the passage to what rests is long at least.
        for (const std::vector<BonePose> &pose : resting->giving(rig.bones)) {
            const std::vector<BoneMotion> motions = Solve(rig, pose);
            for (size_t v = 0; v < n; ++v) {
                if (!four[v]) continue;
                double r = 0, z = 0, dx = 0, dy = 0;
                for (int i = 0; i < kWeights; ++i) {
                    const double w = (double)rig.bindings[v].weight[i] / kWholeWeight;
                    const BoneMotion &b = motions[rig.bindings[v].bone[i]];
                    r += w * b.real[0], z += w * b.real[1], dx += w * b.dual[0], dy += w * b.dual[1];
                }
                const double whole = r * r + z * z;
                if (!(whole > 0)) continue;
                const double cs = (r * r - z * z) / whole, sn = 2 * r * z / whole, px = rig.mesh.vertices[v].x, py = rig.mesh.vertices[v].y;
                const double x = cs * px - sn * py + 2 * (r * dx - z * dy) / whole, y = sn * px + cs * py + 2 * (r * dy + z * dx) / whole;
                way[v] = std::max(way[v], kPassage * Length(x - px, y - py));
            }
        }
        const Graph g = Connect(rig.mesh);
        const auto step = [&](int a, int b) {
            return Length((double)rig.mesh.vertices[a].x - rig.mesh.vertices[b].x, (double)rig.mesh.vertices[a].y - rig.mesh.vertices[b].y);
        };
        while (!next.empty()) {
            const auto [now, v] = next.top();
            next.pop();
            if (now > far[v]) continue;
            for (const Graph::Edge &e : g.edges[v])
                if (const double then = now + step(v, e.to); then < far[e.to]) far[e.to] = then, next.emplace(then, e.to);
        }
        given.resize(n);
        for (size_t v = 0; v < n; ++v) given[v] = way[v] > 0 ? Smooth(far[v] / way[v]) : 1;
    }
    std::vector<Binding> mixed(rig.bindings.size());
    for (size_t v = 0; v < rig.bindings.size(); ++v) {
        const int moving = shares(v);
        Slots kept{};
        int used = 0;
        // Before what rests has any part, the fourth of the others gives way over the way there (`giving`, above).
        if (!given.empty() && moving == kWholeWeight && given[v] < 1) {
            const Slots four = Keep(moves.data(), m, kWholeWeight, kWeights), three = Keep(moves.data(), m, kWholeWeight, kWeights - 1);
            std::array<double, kMaxBones> sum{};
            for (int i = 0; i < kWeights; ++i) {
                if (four[i].first) sum[four[i].second] += given[v] * four[i].first;
                if (three[i].first) sum[three[i].second] += (1 - given[v]) * three[i].first;
            }
            mixed[v] = InOrder(Keep(sum.data(), m, kWholeWeight, kWeights));
            continue;
        }
        // Where chains pass into one another a place that moves goes by four of their bones. A slot for the rest as soon as
        // it has any part at all would drop one of them at once where that begins, and crease the hair there. So with a
        // wind, below kSlight, the fourth gives way gradually first, and only then the rest comes in, gradually too: it has
        // a little less than its share there, which is too little to press anything together.
        if (const double rest = 1 - (double)moving / kWholeWeight; resting->wind && given.empty() && moving && rest > 0 && rest < kSlight) {
            const double x = rest / kSlight;
            if (x < 0.5) {
                const double g = 1 - Smooth(2 * x);
                const Slots four = Keep(moves.data(), m, kWholeWeight, kWeights), three = Keep(moves.data(), m, kWholeWeight, kWeights - 1);
                std::array<double, kMaxBones> sum{};
                for (int i = 0; i < kWeights; ++i) {
                    if (four[i].first) sum[four[i].second] += g * four[i].first;
                    if (three[i].first) sum[three[i].second] += (1 - g) * three[i].first;
                }
                kept = Keep(sum.data(), m, kWholeWeight, kWeights);
            } else {
                const int now = kWholeWeight - (int)(rest * Smooth(2 * x - 1) * kWholeWeight + 0.5);
                kept = Keep(moves.data(), m, now, kWeights - 1);
                used = kWeights - 1;
                if (now < kWholeWeight) kept[used] = Keep(holds.data(), m, kWholeWeight - now, 1)[0];
            }
            mixed[v] = InOrder(kept);
            continue;
        }
        if (moving) kept = Keep(moves.data(), m, moving, moving == kWholeWeight ? kWeights : kWeights - 1);
        while (used < kWeights && kept[used].first) ++used;
        if (moving < kWholeWeight) {
            const Slots rest = Keep(holds.data(), m, kWholeWeight - moving, kWeights - used);
            for (int i = 0; used < kWeights; ++i, ++used) kept[used] = rest[i];
        }
        mixed[v] = InOrder(kept);
    }
    // A loose part rests as much as what it is bound as, and keeps its shape.
    for (size_t v = 0; v < mixed.size(); ++v) rig.bindings[v] = mixed[as[v]];
    rig.how = 1;
    SortTriangles(&rig);
    *out = std::move(rig);
    return true;
}

std::vector<double> Evened(const Mesh &mesh, const std::vector<double> &values, const std::vector<double> &reach) {
    const size_t n = mesh.vertices.size();
    std::vector<double> out = values;
    if (n == 0 || values.size() != n || reach.size() != n) return out;
    std::vector<double> area(n, 0), hold(n);
    for (size_t t = 0; t + 2 < mesh.triangles.size(); t += 3) {
        const Vertex a = mesh.vertices[mesh.triangles[t]], b = mesh.vertices[mesh.triangles[t + 1]], c = mesh.vertices[mesh.triangles[t + 2]];
        const double size = 0.5 * std::abs(((double)b.x - a.x) * ((double)c.y - a.y) - ((double)b.y - a.y) * ((double)c.x - a.x));
        for (int k = 0; k < 3; ++k) area[mesh.triangles[t + k]] += size / 3;
    }
    std::vector<int> all(n);
    std::iota(all.begin(), all.end(), 0);
    for (size_t v = 0; v < n; ++v) {
        // Kept, where there is no reach or no area to it: as good as nailed down against conductances of about one an edge.
        hold[v] = reach[v] > 0 && area[v] > 0 ? area[v] / (reach[v] * reach[v]) : 1e6;
        out[v] *= hold[v];
    }
    Spreader spreader(Connect(mesh), all, hold);
    spreader.Solve([&](int v) -> double & { return out[v]; });
    return out;
}

namespace {

// How far apart the chains that `holds` says carry each vertex at most, in the moments of `wind`, in units: twice the
// spread of the places each of those that have a part in it would take it to by itself, weighed by those parts. 0 where
// one chain alone has it. `weights` are by vertex and bone, as BindTo has them.
std::vector<double> ApartOf(const Rig &rig, const std::vector<Chain> &chains, const std::vector<int> &chainOf, const std::vector<uint8_t> &holds,
                            const std::vector<double> &weights, const std::vector<int> &with, const Resting::Wind &wind) {
    const size_t n = rig.mesh.vertices.size(), m = rig.bones.size(), count = chains.size();
    std::vector<double> apart(n, 0);
    std::vector<uint8_t> held(count, 0);
    for (size_t c = 0; c < count; ++c) held[c] = holds[chains[c].bones[0]];
    const std::vector<std::vector<BonePose>> poses = wind(rig.bones);
    struct Sum {
        double share = 0, r = 0, z = 0, dx = 0, dy = 0;
    };
    std::vector<Sum> sums(count);
    std::vector<double> px(count), py(count);
    for (const std::vector<BonePose> &pose : poses) {
        const std::vector<BoneMotion> motions = Solve(rig, pose);
        for (const int v : with) {
            std::fill(sums.begin(), sums.end(), Sum{});
            const double *row = &weights[(size_t)v * m];
            for (size_t b = 0; b < m; ++b) {
                const int c = chainOf[b];
                if (!held[c] || row[b] <= 0) continue;
                Sum &s = sums[c];
                s.share += row[b], s.r += row[b] * motions[b].real[0], s.z += row[b] * motions[b].real[1];
                s.dx += row[b] * motions[b].dual[0], s.dy += row[b] * motions[b].dual[1];
            }
            double all = 0, x = 0, y = 0;
            int parts = 0;
            const double vx = rig.mesh.vertices[v].x, vy = rig.mesh.vertices[v].y;
            for (size_t c = 0; c < count; ++c) {
                const Sum &s = sums[c];
                if (!(s.share > 0)) continue;
                const double whole = s.r * s.r + s.z * s.z;
                if (!(whole > 0)) continue;
                const double cs = (s.r * s.r - s.z * s.z) / whole, sn = 2 * s.r * s.z / whole;
                px[c] = cs * vx - sn * vy + 2 * (s.r * s.dx - s.z * s.dy) / whole;
                py[c] = sn * vx + cs * vy + 2 * (s.r * s.dy + s.z * s.dx) / whole;
                all += s.share, x += s.share * px[c], y += s.share * py[c], ++parts;
            }
            if (parts < 2) continue;
            x /= all, y /= all;
            double spread = 0;
            for (size_t c = 0; c < count; ++c)
                if (sums[c].share > 0) spread += sums[c].share * ((px[c] - x) * (px[c] - x) + (py[c] - y) * (py[c] - y));
            apart[v] = std::max(apart[v], 2 * std::sqrt(spread / all));
        }
    }
    return apart;
}

// Where chains that sway share a place (Resting::wind), the passage from one to the other made as wide as kPassage
// times they come apart there, and as wide round about, less and less with the way from there: else the passage would
// stay between what is held on either side. What changes is how much of a vertex each chain has; how that is shared
// among a chain's bones is as on the chain itself at the place along it nearest to the vertex: so a place between two chains
// follows each where it lies beside it, with as few of its bones as the chain has there. Elsewhere nothing changes.
void PassOver(const Rig &rig, const std::vector<Chain> &chains, const std::vector<int> &chainOf, const Graph &plain, const std::vector<int> &all,
              const std::vector<uint8_t> &holds, const Resting &passing, std::vector<double> *weights) {
    const Mesh &mesh = rig.mesh;
    const size_t n = mesh.vertices.size(), m = rig.bones.size(), count = chains.size();
    std::vector<double> lengths;
    for (const BoundBone &b : rig.bones) lengths.push_back(Length(b.tailX - b.headX, b.tailY - b.headY) * (b.stiff ? kStiffEnd : 1));
    std::nth_element(lengths.begin(), lengths.begin() + lengths.size() / 2, lengths.end());
    const double least = kEvened * lengths[lengths.size() / 2];
    // Only in hair: not over a face or a sleeve between two locks.
    const auto shared = [&](int v) { return passing.hair.empty() || (v < (int)passing.hair.size() && passing.hair[v]); };
    std::vector<int> with;
    for (const int v : all)
        if (shared(v)) with.push_back(v);
    if (with.empty()) return;
    const std::vector<double> apart = ApartOf(rig, chains, chainOf, holds, *weights, with, passing.wind);
    std::vector<uint8_t> held(count, 0);
    for (size_t c = 0; c < count; ++c) held[c] = holds[chains[c].bones[0]];
    const auto step = [&](int a, int b) { return Length((double)mesh.vertices[a].x - mesh.vertices[b].x, (double)mesh.vertices[a].y - mesh.vertices[b].y); };
    std::vector<double> reach(n, 0);
    using Far = std::pair<double, int>;
    std::priority_queue<Far> next;
    for (const int v : with)
        if (kPassage * apart[v] > least) reach[v] = kPassage * apart[v], next.emplace(reach[v], v);
    if (next.empty()) return;
    while (!next.empty()) {
        const auto [now, v] = next.top();
        next.pop();
        if (now < reach[v]) continue;
        for (const Graph::Edge &e : plain.edges[v])
            if (const double then = now - step(v, e.to); shared(e.to) && then > reach[e.to]) reach[e.to] = then, next.emplace(then, e.to);
    }
    // And how far each is from what is not shared, where the passage has to have given way again.
    std::vector<double> edge(n, 1e300);
    {
        std::priority_queue<Far, std::vector<Far>, std::greater<Far>> near;
        for (const int v : all)
            if (!shared(v)) edge[v] = 0, near.emplace(0.0, v);
        while (!near.empty()) {
            const auto [now, v] = near.top();
            near.pop();
            if (now > edge[v]) continue;
            for (const Graph::Edge &e : plain.edges[v])
                if (const double then = now + step(v, e.to); then < edge[e.to]) edge[e.to] = then, near.emplace(then, e.to);
        }
    }
    // The shares, evened out over the reach: (Laplacian + hold) s = hold * s at first, with a hold of each vertex's area over its
    // reach squared, and one that keeps them as they are outside the passages.
    std::vector<double> hold(n, 0);
    for (size_t t = 0; t + 2 < mesh.triangles.size(); t += 3) {
        const Vertex a = mesh.vertices[mesh.triangles[t]], b = mesh.vertices[mesh.triangles[t + 1]], c = mesh.vertices[mesh.triangles[t + 2]];
        const double size = 0.5 * (((double)b.x - a.x) * ((double)c.y - a.y) - ((double)b.y - a.y) * ((double)c.x - a.x));
        for (int k = 0; k < 3; ++k) hold[mesh.triangles[t + k]] += size / 3;
    }
    for (const int v : all) hold[v] = reach[v] > least ? hold[v] / (reach[v] * reach[v]) : 1e6;
    std::vector<double> evened(n * count, 0);
    for (const int v : all)
        for (size_t b = 0; b < m; ++b) evened[(size_t)v * count + chainOf[b]] += (*weights)[(size_t)v * m + b] * hold[v];
    Spreader spreader(plain, all, hold);
    for (size_t c = 0; c < count; ++c) spreader.Solve([&](int v) -> double & { return evened[(size_t)v * count + c]; });
    std::vector<double> made(m);
    for (const int v : with) {
        if (!(reach[v] > least)) continue;
        double *w = &(*weights)[(size_t)v * m];
        // What does not sway keeps its part; each chain that does has its share at the place along it nearest to the
        // vertex, as on the chain itself.
        double moving = 0;
        for (size_t c = 0; c < count; ++c) moving += held[c] ? std::max(0.0, evened[(size_t)v * count + c]) : 0;
        std::fill(made.begin(), made.end(), 0.0);
        for (size_t b = 0; b < m; ++b)
            if (!held[chainOf[b]]) made[b] = w[b];
        double kept = 0;
        for (size_t b = 0; b < m; ++b) kept += made[b];
        const V2 p{(double)mesh.vertices[v].x, (double)mesh.vertices[v].y};
        for (size_t c = 0; c < count && moving > 0; ++c) {
            const double s = std::max(0.0, evened[(size_t)v * count + c]);
            if (!held[c] || !(s > 0)) continue;
            AddHat(chains[c], AlongOf(chains[c], p), (1 - kept) * s / moving, made.data());
        }
        // From what it was at the passage's edge to this over twice the reach the weights are evened over anyway.
        const double f = Smooth(std::min(reach[v] - least, edge[v]) / (2 * least));
        double sum = 0;
        for (size_t b = 0; b < m; ++b) sum += w[b] = (1 - f) * w[b] + f * made[b];
        if (sum > 0)
            for (size_t b = 0; b < m; ++b) w[b] /= sum;
    }
}

// Binds the mesh to the chains of the bones `holds` says; what the first bone of one hangs from has its part at the
// chain's start all the same. `as`, when it is wanted: by vertex, the one it is bound as, itself but in a loose part.
// `passing`: a Resting with a wind, for the chains that sway.
bool BindTo(const Mesh &mesh, const std::vector<Bone> &bones, const std::vector<uint8_t> &holds, Rig *out, std::wstring *why, std::vector<int> *as,
            const Resting *passing) {
    const int n = (int)mesh.vertices.size(), m = (int)bones.size();
    Rig rig;
    rig.mesh = mesh;
    for (const Bone &b : bones) {
        auto units = [](double v, int side) { return (int)std::clamp(std::floor(v * side + 0.5), -(double)kUnits, 2.0 * kUnits); };
        BoundBone bound{b.id, b.parent, units(b.headX, mesh.width), units(b.headY, mesh.height), units(b.tailX, mesh.width),
                        units(b.tailY, mesh.height), b.stiff};
        if (bound.headX == bound.tailX && bound.headY == bound.tailY) bound.tailY += bound.tailY > 0 ? -1 : 1;
        rig.bones.push_back(std::move(bound));
    }
    const std::vector<Chain> chains = Chains(rig.bones);
    const Graph plain = Connect(mesh);
    Graph graph = plain;

    // At places close together on every chain, what the mesh has there, between the corners of a
    // triangle, is held at what the spline gives. Holding the place and not the corners makes no difference
    // of how the triangles lie to the chain. It adds the square of (sum p w - wish), p being each corner's
    // part in the place, to the energy that is made smallest; which comes to a hold of each corner and
    // less conductance between them.
    std::vector<double> weights((size_t)n * m, 0), hold(n, 0);
    auto row = [&](int v) { return &weights[(size_t)v * m]; };
    {
        const Finder finder(mesh);
        constexpr double kApart = 16, kHold = 8;  // units; against conductances of about one an edge
        for (const Chain &chain : chains)
            for (size_t i = 0; holds[chain.bones[0]] && i + 1 < chain.joints.size(); ++i) {
                const V2 a = chain.joints[i], b = chain.joints[i + 1];
                const double length = Length(b.x - a.x, b.y - a.y);
                const int steps = 1 + (int)(length / kApart);
                for (int s = 0; s <= steps; ++s) {
                    double part[3];
                    const double f = (double)s / steps;
                    const int t = finder.At(a.x + (b.x - a.x) * f, a.y + (b.y - a.y) * f, part);
                    if (t < 0) continue;
                    for (int k = 0; k < 3; ++k) {
                        const int v = mesh.triangles[(size_t)t + k];
                        hold[v] += kHold * part[k];
                        AddSpline(chain, chain.knots[i] + length * f, kHold * part[k], row(v));
                        for (Graph::Edge &e : graph.edges[v])
                            for (int o = 0; o < 3; ++o)
                                if (o != k && e.to == mesh.triangles[(size_t)t + o]) e.conduct -= kHold * part[k] * part[o];
                    }
                }
            }
    }
    std::vector<uint8_t> held(graph.parts, 0);
    for (int v = 0; v < n; ++v)
        if (hold[v] > 0) held[graph.part[v]] = 1;
    std::vector<int> with, without;
    for (int v = 0; v < n; ++v) (held[graph.part[v]] ? with : without).push_back(v);
    if (with.empty()) {
        if (why) *why = L"no bone touches the layer";
        return false;
    }
    {
        Spreader spreader(graph, with, hold);
        for (int b = 0; b < m; ++b) spreader.Solve([&](int v) -> double & { return weights[(size_t)v * m + b]; });
    }

    // Between chains: the larger share takes over, and a small one ends at nothing.
    const std::vector<int> chainOf = ChainOfBone(rig.bones, chains);
    std::vector<double> share(chains.size());
    for (int v : with) {
        std::fill(share.begin(), share.end(), 0.0);
        double *w = row(v), sum = 0;
        for (int b = 0; b < m; ++b) {
            w[b] = std::max(0.0, w[b]);
            share[chainOf[b]] += w[b];
        }
        const double most = *std::max_element(share.begin(), share.end());
        for (int b = 0; b < m; ++b) sum += w[b] *= Kept(share[chainOf[b]] / most);
        for (int b = 0; b < m; ++b) w[b] /= sum;
    }
    if (passing) PassOver(rig, chains, chainOf, plain, with, holds, *passing, &weights);
    // Where a gap ends inside the mesh, heat changes without limit, and two strands drawn apart would
    // stretch a triangle or two there to ribbons. Evened out over a small part of a bone's length, the
    // surroundings all give a little; the chains' own curves are too wide to be changed by that.
    {
        std::vector<double> lengths;
        for (const BoundBone &b : rig.bones) lengths.push_back(Length(b.tailX - b.headX, b.tailY - b.headY) * (b.stiff ? kStiffEnd : 1));
        std::nth_element(lengths.begin(), lengths.begin() + lengths.size() / 2, lengths.end());
        const double reach = kEvened * lengths[lengths.size() / 2];
        std::vector<double> area(n, 0);
        for (size_t t = 0; t < mesh.triangles.size(); t += 3) {
            const Vertex a = mesh.vertices[mesh.triangles[t]], b = mesh.vertices[mesh.triangles[t + 1]], c = mesh.vertices[mesh.triangles[t + 2]];
            const double size = 0.5 * (((double)b.x - a.x) * ((double)c.y - a.y) - ((double)b.y - a.y) * ((double)c.x - a.x));
            for (int k = 0; k < 3; ++k) area[mesh.triangles[t + k]] += size / 3 / (reach * reach);
        }
        for (int v : with)
            for (int b = 0; b < m; ++b) row(v)[b] *= area[v];
        Spreader spreader(plain, with, area);
        for (int b = 0; b < m; ++b) spreader.Solve([&](int v) -> double & { return weights[(size_t)v * m + b]; });
    }
    for (int v : with)
        for (int b = 0; b < m; ++b) row(v)[b] = std::max(0.0, row(v)[b] - 0.004);

    rig.bindings.resize(n);
    for (int v : with) rig.bindings[v] = InOrder(Keep(row(v), m, kWholeWeight, kWeights, passing));

    // A part no bone runs through (a petal, a loose strand) keeps its shape: all of it is bound as the
    // nearest vertex of the others is. Beside a strand many are about as near; of those that are at most
    // a quarter further away than the nearest, the one nearest to the part's middle is taken.
    if (as) {
        as->resize(n);
        std::iota(as->begin(), as->end(), 0);
    }
    std::vector<std::vector<int>> loose(graph.parts);
    for (int v : without) loose[graph.part[v]].push_back(v);
    std::vector<int64_t> away(with.size());
    for (const std::vector<int> &part : loose) {
        if (part.empty()) continue;
        auto square = [](int64_t x, int64_t y) { return x * x + y * y; };
        int left = kUnits, right = 0, top = kUnits, bottom = 0;
        for (int v : part) {
            const Vertex p = mesh.vertices[v];
            left = std::min<int>(left, p.x), right = std::max<int>(right, p.x);
            top = std::min<int>(top, p.y), bottom = std::max<int>(bottom, p.y);
        }
        int64_t nearest = INT64_MAX, best = INT64_MAX;
        for (size_t i = 0; i < with.size(); ++i) {
            const Vertex o = mesh.vertices[with[i]];
            away[i] = INT64_MAX;
            for (int v : part) away[i] = std::min(away[i], square(mesh.vertices[v].x - o.x, mesh.vertices[v].y - o.y));
            nearest = std::min(nearest, away[i]);
        }
        int like = with[0];
        for (size_t i = 0; i < with.size(); ++i) {
            if (away[i] * 16 > nearest * 25) continue;  // squares of 4 and 5
            const Vertex o = mesh.vertices[with[i]];
            const int64_t off = square(2 * o.x - left - right, 2 * o.y - top - bottom);
            if (off < best) best = off, like = with[i];
        }
        for (int v : part) {
            rig.bindings[v] = rig.bindings[like];
            if (as) (*as)[v] = like;
        }
    }
    SortTriangles(&rig);
    *out = std::move(rig);
    return true;
}

}  // namespace

// Two strands of one chain come to lie over each other where their weights differ. So within a chain the order follows
// the weights too, and evenly: from what the chains before it have a share in to what those after it have, and from the
// root to the tip. One strand is then in front all along an overlap, where it would otherwise change by the triangle.
std::vector<uint16_t> DrawingOrder(const Rig &rig) {
    const std::vector<Chain> chains = Chains(rig.bones);
    const std::vector<int> chainOf = ChainOfBone(rig.bones, chains);
    std::vector<double> along(rig.bones.size(), 0);
    for (const Chain &c : chains)
        for (size_t i = 1; i < c.bones.size(); ++i) along[c.bones[i]] = (double)i / (c.bones.size() - 1);
    const size_t count = rig.mesh.triangles.size() / 3;
    std::vector<std::pair<double, int>> order(count);  // place, triangle
    for (size_t t = 0; t < count; ++t) {
        std::array<double, kMaxBones> share{}, reach{};
        for (int k = 0; k < 3; ++k) {
            const Binding &b = rig.bindings[rig.mesh.triangles[t * 3 + k]];
            for (int i = 0; i < kWeights; ++i) {
                const double weight = b.weight[i] / (3.0 * kWholeWeight);
                share[chainOf[b.bone[i]]] += weight;
                reach[chainOf[b.bone[i]]] += weight * along[b.bone[i]];
            }
        }
        const int chain = (int)(std::max_element(share.begin(), share.end()) - share.begin());
        double place = 4.0 * chain + reach[chain] / share[chain];  // 4: more than all the rest can come to
        for (int c = 0; c < (int)chains.size(); ++c) place += c > chain ? share[c] : c < chain ? -share[c] : 0;
        order[t] = {place, (int)t};
    }
    std::stable_sort(order.begin(), order.end(), [](auto a, auto b) { return a.first < b.first; });
    std::vector<uint16_t> sorted;
    sorted.reserve(rig.mesh.triangles.size());
    for (const auto &o : order)
        for (int k = 0; k < 3; ++k) sorted.push_back(rig.mesh.triangles[(size_t)o.second * 3 + k]);
    return sorted;
}
void SortTriangles(Rig *rig) { rig->mesh.triangles = DrawingOrder(*rig); }

size_t Brush(Rig *rig, const BrushDab &dab, const std::vector<bool> &locked) {
    const int m = (int)rig->bones.size();
    auto isLocked = [&](int b) { return b < (int)locked.size() && locked[b]; };
    if (dab.bone < 0 || dab.bone >= m || isLocked(dab.bone) || !(dab.radius > 0)) return 0;
    const Mesh &mesh = rig->mesh;
    const double x = dab.x * mesh.width, y = dab.y * mesh.height, radius = dab.radius * kUnits;
    auto off = [&](int v) { return Length(mesh.vertices[v].x - x, mesh.vertices[v].y - y); };

    // From the triangle under the middle, or else the nearest vertex, as far as edges inside the radius lead.
    std::vector<uint8_t> reached(mesh.vertices.size(), 0);
    std::vector<int> queue;
    const int under = Finder(mesh).At(x, y);
    if (under >= 0) {
        for (int k = 0; k < 3; ++k) queue.push_back(mesh.triangles[(size_t)under + k]);
    } else {
        int nearest = -1;
        for (int v = 0; v < (int)mesh.vertices.size(); ++v)
            if (nearest < 0 || off(v) < off(nearest)) nearest = v;
        if (nearest < 0) return 0;
        queue.push_back(nearest);
    }
    const Graph graph = Connect(mesh);
    for (int v : queue) reached[v] = 1;
    for (size_t i = 0; i < queue.size(); ++i)
        for (const Graph::Edge &e : graph.edges[queue[i]])
            if (!reached[e.to] && off(e.to) < radius) {
                reached[e.to] = 1;
                queue.push_back(e.to);
            }

    auto weightOf = [&](int v, int bone) {
        const Binding &b = rig->bindings[v];
        double w = 0;
        for (int i = 0; i < kWeights; ++i)
            if (b.weight[i] && b.bone[i] == bone) w = b.weight[i];
        return w / kWholeWeight;
    };
    std::vector<std::pair<int, Binding>> changed;
    std::vector<double> row(m);
    for (int v : queue) {
        const double r = off(v) / radius;
        if (r >= 1) continue;
        const double amount = std::clamp(dab.strength, 0.0, 1.0) * (1 - r * r) * (1 - r * r), now = weightOf(v, dab.bone);
        double wish = now;
        if (dab.kind == BrushKind::Raise) wish = now + amount;
        else if (dab.kind == BrushKind::Lower) wish = now - amount;
        else {
            double sum = 0;
            for (const Graph::Edge &e : graph.edges[v]) sum += weightOf(e.to, dab.bone);
            wish = now + (sum / std::max<size_t>(1, graph.edges[v].size()) - now) * amount;
        }
        // What the locked bones hold stays, to the last digit; `row` is how the others share the rest.
        Slots lockedSlots{};
        int slots = kWeights, whole = kWholeWeight;
        double others = 0;
        std::fill(row.begin(), row.end(), 0.0);
        const Binding &binding = rig->bindings[v];
        for (int i = 0; i < kWeights; ++i) {
            if (!binding.weight[i]) continue;
            const int b = binding.bone[i];
            if (isLocked(b)) {
                lockedSlots[--slots] = {binding.weight[i], b};
                whole -= binding.weight[i];
            } else if (b != dab.bone) {
                others += row[b] = (double)binding.weight[i] / kWholeWeight;
            }
        }
        if (!whole || !slots) continue;
        const double open = (double)whole / kWholeWeight;
        wish = std::clamp(wish, 0.0, open);
        // Only so many fit: the smallest of the others makes room for the brush's bone.
        if (wish > 0 && std::count_if(row.begin(), row.end(), [](double w) { return w > 0; }) == slots) {
            int least = -1;
            for (int b = 0; b < m; ++b)
                if (row[b] > 0 && (least < 0 || row[b] < row[least])) least = b;
            others -= row[least];
            row[least] = 0;
            if (slots == 1) wish = open;
        }
        const double rest = open - wish;
        if (slots > 1 && others > 1e-9) {
            for (double &w : row) w *= rest / others;
        } else if (rest > 1e-9 && !(others > 1e-9)) {
            const int parent = rig->bones[dab.bone].parent;
            if (parent < 0 || isLocked(parent) || slots == 1) continue;
            row[parent] = rest;
        }
        row[dab.bone] = wish;
        Slots shared = Keep(row.data(), m, whole, slots);
        for (int i = slots; i < kWeights; ++i) shared[i] = lockedSlots[i];
        const Binding kept = InOrder(shared);
        if (kept.bone != binding.bone || kept.weight != binding.weight) changed.push_back({v, kept});
    }
    for (const auto &c : changed) rig->bindings[c.first] = c.second;
    return changed.size();
}

}  // namespace animelogon::rig
