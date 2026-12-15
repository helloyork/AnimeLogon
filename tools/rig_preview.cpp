// Bends a picture by bones (animelogon/rig.h) and draws it on the processor, for judging the mesh, the
// weights and the movement by eye:
//
// rig_preview <picture> <bones.txt> <folder> [--size pixels] [--frames n] [--seconds s] [--room part]
//             [--spacing part] [--margin pixels] [--mask picture] [--background rrggbb] [--threads n]
//     Writes into the folder: mesh.png (the triangles and the bones), weights.png (each bone's colour as
//     strong as its weight), frame-000.png to frame-n.png (the loop, its last frame at the moment the
//     loop begins again), sheet.png (twelve of them side by side) and layer.rig (the file). Says how
//     long each step took and what the movement is like in numbers. --size is the frames' longer side
//     (1000), --frames how many a loop has (48), --seconds how long the loop is (the longest period in
//     the text), --room how much is drawn around the layer's box, for what moves out of it (0).
// rig_preview fuzz <layer.rig> <count> [seed]
//     Changes the file at random that many times and reads each; what is accepted is bent once, so that
//     anything wrong in it would show under AddressSanitizer.
// rig_preview bench
//     Times a layer of 4000 x 6000 pixels with 24 bones, and posing 8,192 vertices.
//
// The text has one thing a line; # begins a remark:
//     size 1080 1080                      what the coordinates below are measured in (1 1)
//     bone <id> <parent or -> <head x> <head y> <tail x> <tail y> [stiff]
//     chain <id> <parent or -> <x> <y> <x> <y> ...    bones <id>-1, <id>-2 ... through these points
//     sway <bone> [strength=12] [period=6] [swings=1] [lag=0.3] [irregularity=0.3] [lean=0] [phase=0] [seed=0]
//     wave <bone> rotation|x|y|scale-x|scale-y <amount> <period> [<phase>]     a sine, added
//     pose <bone> rotation|x|y|scale-x|scale-y <amount>                        added all the time
//     lock <bone>                         the brushes after it leave this bone's weight alone
//     brush raise|lower|smooth <bone> <x> <y> <radius> <strength>
//     shape <id> <x> <y> <radius> <dx> <dy>   a shape of the rig: the points within the radius go by dx, dy at its
//                                         middle and less towards its rim; more lines with the same id add to it
//     show <shape> <weight> [<period> [<phase>]]   in the frames, the shape at that weight, or from none to it and back
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <map>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "animelogon/draw.h"
#include "animelogon/image.h"
#include "animelogon/rig.h"

using namespace animelogon;

namespace {

constexpr double kPi = 3.14159265358979323846;

double Now() {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
int Fail(const std::string &s) {
    std::fprintf(stderr, "%s\n", s.c_str());
    return 1;
}
// Ids, options and the library's reasons, which are all ASCII.
std::string Narrow(const std::wstring &s) {
    std::string out;
    for (wchar_t c : s) out.push_back((char)c);
    return out;
}

bool ReadFile(const std::wstring &path, std::vector<uint8_t> *out) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    out->assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return true;
}
bool WriteFile(const std::wstring &path, const std::vector<uint8_t> &bytes) {
    std::ofstream out(path, std::ios::binary);
    out.write((const char *)bytes.data(), (std::streamsize)bytes.size());
    return (bool)out;
}
bool Decode(const std::wstring &path, int side, image::Picture *out) {
    std::vector<uint8_t> bytes;
    std::wstring why;
    return ReadFile(path, &bytes) && image::DecodeImage(bytes.data(), bytes.size(), side, out, &why) == image::Status::Ok;
}
// A picture's alpha, which is all the mesh is made from.
scenedraft::Pixels Alpha(const image::Picture &p) {
    scenedraft::Pixels out{scenedraft::Format::Mask, p.width, p.height, std::vector<uint8_t>((size_t)p.width * p.height)};
    for (size_t i = 0; i < out.bytes.size(); ++i) out.bytes[i] = p.bgra[i * 4 + 3];
    return out;
}

// --- The text ---

struct Change {
    int bone = 0;
    std::string property;
    double amount = 0, period = 0, phase = 0;  // without a period, all the time
};
struct Text {
    std::vector<rig::Bone> bones;
    std::vector<std::pair<int, rig::Sway>> sways;
    std::vector<Change> changes;
    struct Stroke {
        rig::BrushDab dab;
        std::vector<bool> locked;
    };
    std::vector<Stroke> strokes;
    struct Dab {
        std::string shape;
        double x = 0, y = 0, radius = 0, dx = 0, dy = 0;  // in the box: fractions of its width, height and longer side
    };
    std::vector<Dab> dabs;
    struct Show {
        std::string shape;
        double weight = 0, period = 0, phase = 0;  // without a period, all the time
    };
    std::vector<Show> shows;
};

bool ReadText(const std::wstring &path, Text *out, std::string *why) {
    std::ifstream in(path);
    if (!in) {
        *why = "cannot read the bones";
        return false;
    }
    std::string line;
    double width = 1, height = 1;
    std::vector<bool> locked;
    int number = 0;
    auto find = [&](const std::string &id) {
        for (size_t i = 0; i < out->bones.size(); ++i)
            if (Narrow(out->bones[i].id) == id) return (int)i;
        return -1;
    };
    auto property = [](const std::string &s) {
        return s == "rotation" || s == "x" || s == "y" || s == "scale-x" || s == "scale-y";
    };
    while (std::getline(in, line)) {
        ++number;
        *why = "line " + std::to_string(number) + ": " + line;
        line = line.substr(0, line.find('#'));
        std::istringstream s(line);
        std::string what, id, parent;
        if (!(s >> what)) continue;
        if (what == "size") {
            if (!(s >> width >> height) || width <= 0 || height <= 0) return false;
        } else if (what == "bone" || what == "chain") {
            if (!(s >> id >> parent)) return false;
            rig::Bone b;
            b.parent = parent == "-" ? -1 : find(parent);
            if (parent != "-" && b.parent < 0) return false;
            std::vector<double> at;
            for (double v; s >> v;) at.push_back(v);
            s.clear();
            std::string stiff;
            b.stiff = (bool)(s >> stiff);
            if ((b.stiff && stiff != "stiff") || at.size() < 4 || at.size() % 2 || (what == "bone" && at.size() != 4)) return false;
            for (size_t i = 0; i + 3 < at.size(); i += 2) {
                b.id = std::wstring(id.begin(), id.end()) + (what == "chain" ? L"-" + std::to_wstring(i / 2 + 1) : L"");
                b.headX = at[i] / width, b.headY = at[i + 1] / height, b.tailX = at[i + 2] / width, b.tailY = at[i + 3] / height;
                out->bones.push_back(b);
                b.parent = (int)out->bones.size() - 1;
            }
        } else if (what == "sway") {
            if (!(s >> id) || find(id) < 0) return false;
            rig::Sway sway;
            for (std::string word; s >> word;) {
                const size_t eq = word.find('=');
                if (eq == std::string::npos) return false;
                const std::string name = word.substr(0, eq);
                const double v = std::atof(word.c_str() + eq + 1);
                if (name == "strength") sway.strength = v;
                else if (name == "period") sway.period = v;
                else if (name == "swings") sway.swings = (int)v;
                else if (name == "lag") sway.lag = v;
                else if (name == "irregularity") sway.irregularity = v;
                else if (name == "lean") sway.lean = v;
                else if (name == "phase") sway.phase = v;
                else if (name == "seed") sway.seed = (uint32_t)v;
                else return false;
            }
            out->sways.push_back({find(id), sway});
        } else if (what == "wave" || what == "pose") {
            Change c;
            if (!(s >> id >> c.property >> c.amount) || find(id) < 0 || !property(c.property)) return false;
            if (what == "wave" && (!(s >> c.period) || c.period <= 0)) return false;
            s >> c.phase;
            c.bone = find(id);
            out->changes.push_back(c);
        } else if (what == "lock") {
            if (!(s >> id) || find(id) < 0) return false;
            locked.resize(rig::kMaxBones);
            locked[find(id)] = true;
        } else if (what == "brush") {
            std::string kind;
            rig::BrushDab d;
            if (!(s >> kind >> id >> d.x >> d.y >> d.radius >> d.strength) || find(id) < 0) return false;
            if (kind != "raise" && kind != "lower" && kind != "smooth") return false;
            d.kind = kind == "raise" ? rig::BrushKind::Raise : kind == "lower" ? rig::BrushKind::Lower : rig::BrushKind::Smooth;
            d.bone = find(id);
            d.x /= width, d.y /= height, d.radius /= std::max(width, height);
            out->strokes.push_back({d, locked});
        } else if (what == "shape") {
            Text::Dab d;
            if (!(s >> d.shape >> d.x >> d.y >> d.radius >> d.dx >> d.dy) || d.radius <= 0) return false;
            d.x /= width, d.y /= height, d.radius /= std::max(width, height), d.dx /= width, d.dy /= height;
            out->dabs.push_back(d);
        } else if (what == "show") {
            Text::Show w;
            if (!(s >> w.shape >> w.weight) || w.weight < 0 || w.weight > 1) return false;
            if (s >> w.period && w.period <= 0) return false;
            s >> w.phase;
            out->shows.push_back(w);
        } else {
            return false;
        }
    }
    return true;
}

std::vector<rig::BonePose> PoseAt(const Text &text, const rig::Rig &rig, double time) {
    std::vector<rig::BonePose> pose(rig.bones.size());
    for (const Change &c : text.changes) {
        double v = c.amount;
        if (c.period > 0) {
            double x = time / c.period + c.phase;
            x -= std::floor(x);
            v *= std::sin(2 * kPi * x);
        }
        rig::BonePose &p = pose[c.bone];
        (c.property == "rotation" ? p.rotation : c.property == "x" ? p.x : c.property == "y" ? p.y : c.property == "scale-x" ? p.scaleX : p.scaleY) += v;
    }
    for (const auto &s : text.sways) rig::AddSway(rig.bones, s.first, s.second, time, &pose);
    return pose;
}

// The rig's shapes from the text's dabs, in the order they are first named: each point within a dab's radius goes by
// its offset times 1 - smoothstep of how far out it is.
bool MakeShapes(const Text &text, rig::Rig *r, std::string *why) {
    std::vector<std::string> order;
    for (const Text::Dab &d : text.dabs)
        if (std::find(order.begin(), order.end(), d.shape) == order.end()) order.push_back(d.shape);
    if (order.size() > rig::kMaxShapes) return *why = "more than 16 shapes", false;
    const double longer = std::max(r->mesh.width, r->mesh.height);
    for (const std::string &id : order) {
        std::vector<double> x(r->mesh.vertices.size()), y(r->mesh.vertices.size());
        for (const Text::Dab &d : text.dabs) {
            if (d.shape != id) continue;
            for (size_t v = 0; v < r->mesh.vertices.size(); ++v) {
                const double ax = r->mesh.vertices[v].x - d.x * r->mesh.width, ay = r->mesh.vertices[v].y - d.y * r->mesh.height;
                const double out = std::sqrt(ax * ax + ay * ay) / (d.radius * longer);
                if (out >= 1) continue;
                const double f = 1 - out * out * (3 - 2 * out);
                x[v] += f * d.dx * r->mesh.width, y[v] += f * d.dy * r->mesh.height;
            }
        }
        rig::Shape shape{std::wstring(id.begin(), id.end()), {}};
        for (size_t v = 0; v < x.size(); ++v) {
            const auto mx = (int16_t)std::clamp(std::lround(x[v]), -(long)rig::kUnits, (long)rig::kUnits);
            const auto my = (int16_t)std::clamp(std::lround(y[v]), -(long)rig::kUnits, (long)rig::kUnits);
            if (mx || my) shape.moves.push_back({(uint16_t)v, mx, my});
        }
        r->shapes.push_back(std::move(shape));
    }
    return true;
}

// How much of each of the rig's shapes the frames show at `time`.
std::vector<float> WeightsAt(const Text &text, const rig::Rig &rig, double time) {
    std::vector<float> out(rig.shapes.size());
    for (const Text::Show &w : text.shows)
        for (size_t i = 0; i < rig.shapes.size(); ++i) {
            if (Narrow(rig.shapes[i].id) != w.shape) continue;
            double x = w.period > 0 ? time / w.period + w.phase : 0.25;
            x -= std::floor(x);
            out[i] = (float)(w.period > 0 ? w.weight * (0.5 - 0.5 * std::cos(2 * kPi * x)) : w.weight);
        }
    return out;
}

// --- Drawing ---

struct Canvas {
    int width = 0, height = 0;
    std::vector<float> bgra;  // premultiplied, 0..255
    Canvas(int w, int h) : width(w), height(h), bgra((size_t)w * h * 4) {}

    void Fill(uint32_t rgb) {
        for (size_t i = 0; i < bgra.size(); i += 4)
            bgra[i] = (float)(rgb & 255), bgra[i + 1] = (float)(rgb >> 8 & 255), bgra[i + 2] = (float)(rgb >> 16 & 255), bgra[i + 3] = 255;
    }
    void Over(int x, int y, const float *c) {
        float *d = &bgra[((size_t)y * width + x) * 4];
        const float rest = 1 - c[3] / 255;
        for (int i = 0; i < 4; ++i) d[i] = c[i] + d[i] * rest;
    }
    bool Save(const std::wstring &path) const {
        std::vector<uint8_t> bytes(bgra.size()), png;
        for (size_t i = 0; i < bytes.size(); ++i) bytes[i] = (uint8_t)std::clamp(bgra[i] + 0.5f, 0.0f, 255.0f);
        return image::EncodePremultipliedPng(width, height, bytes.data(), bytes.size(), &png, nullptr) && WriteFile(path, png);
    }
    // A line `thick` pixels wide, its edges smooth.
    void Line(double x0, double y0, double x1, double y1, double thick, uint32_t rgb, double alpha) {
        const double dx = x1 - x0, dy = y1 - y0, l2 = std::max(1e-9, dx * dx + dy * dy), r = thick / 2 + 1;
        for (int y = std::max(0, (int)(std::min(y0, y1) - r)); y <= std::min(height - 1, (int)(std::max(y0, y1) + r)); ++y)
            for (int x = std::max(0, (int)(std::min(x0, x1) - r)); x <= std::min(width - 1, (int)(std::max(x0, x1) + r)); ++x) {
                const double t = std::clamp(((x + 0.5 - x0) * dx + (y + 0.5 - y0) * dy) / l2, 0.0, 1.0);
                const double off = std::hypot(x + 0.5 - x0 - t * dx, y + 0.5 - y0 - t * dy);
                const float a = (float)(std::clamp(thick / 2 + 0.5 - off, 0.0, 1.0) * alpha);
                if (a <= 0) continue;
                const float c[4]{(rgb & 255) * a, (rgb >> 8 & 255) * a, (rgb >> 16 & 255) * a, 255 * a};
                Over(x, y, c);
            }
    }
};

// A layer's place on a canvas with room around it.
struct View {
    double left = 0, top = 0, width = 0, height = 0;
    double X(double x) const { return left + x * width; }
    double Y(double y) const { return top + y * height; }
};

// Calls draw(x, y, weights of the three corners) for the pixels whose middle is in a triangle. Places
// are rounded to 1/256 pixel and an edge's own pixels belong to one side, so that triangles side by side
// leave nothing out and draw nothing twice.
template <typename F>
void ForTriangle(const Canvas &canvas, const double (&px)[3], const double (&py)[3], F draw) {
    int64_t x[3], y[3];
    for (int i = 0; i < 3; ++i) x[i] = (int64_t)std::floor(px[i] * 256 + 0.5), y[i] = (int64_t)std::floor(py[i] * 256 + 0.5);
    int64_t area = (x[1] - x[0]) * (y[2] - y[0]) - (y[1] - y[0]) * (x[2] - x[0]);
    if (area == 0) return;
    int order[3]{0, 1, 2};
    if (area < 0) std::swap(order[1], order[2]), area = -area;
    const int left = (int)std::max<int64_t>(0, std::min({x[0], x[1], x[2]}) / 256 - 1);
    const int right = (int)std::min<int64_t>(canvas.width - 1, std::max({x[0], x[1], x[2]}) / 256 + 1);
    const int top = (int)std::max<int64_t>(0, std::min({y[0], y[1], y[2]}) / 256 - 1);
    const int bottom = (int)std::min<int64_t>(canvas.height - 1, std::max({y[0], y[1], y[2]}) / 256 + 1);
    for (int cy = top; cy <= bottom; ++cy)
        for (int cx = left; cx <= right; ++cx) {
            const int64_t qx = cx * 256 + 128, qy = cy * 256 + 128;
            double w[3];
            bool in = true;
            for (int i = 0; i < 3 && in; ++i) {
                const int a = order[(i + 1) % 3], b = order[(i + 2) % 3];
                const int64_t ex = x[b] - x[a], ey = y[b] - y[a], e = ex * (qy - y[a]) - ey * (qx - x[a]);
                in = e > 0 || (e == 0 && (ey < 0 || (ey == 0 && ex > 0)));
                w[order[i]] = (double)e / (double)area;
            }
            if (in) draw(cx, cy, w);
        }
}

// The mesh, then its fringe where the mesh is not, each pixel once, as the scene renderer draws a layer.
void DrawLayer(Canvas &canvas, const View &view, const rig::Mesh &mesh, const rig::Fringe &fringe, const std::vector<rig::Place> &places,
               const image::Picture &picture) {
    std::vector<rig::Place> now = places, rest;
    for (const rig::Vertex &v : mesh.vertices) rest.push_back(rig::RestPlace(mesh, v));
    now.resize(places.size() + fringe.border.size());
    rest.resize(now.size());
    const double width = 2 * rig::kUnits / std::max(view.width, view.height);
    rig::PlaceFringe(mesh, fringe, places.data(), width, now.data() + places.size(), rest.data() + places.size());
    std::vector<uint8_t> covered((size_t)canvas.width * canvas.height, 0);
    for (const bool outside : {false, true}) {
        const std::vector<uint16_t> &triangles = outside ? fringe.triangles : mesh.triangles;
        for (size_t t = 0; t < triangles.size(); t += 3) {
            double x[3], y[3], u[3], v[3];
            for (int i = 0; i < 3; ++i) {
                const int k = triangles[t + i];
                x[i] = view.X(now[k].x), y[i] = view.Y(now[k].y);
                u[i] = rest[k].x * (double)picture.width - 0.5, v[i] = rest[k].y * (double)picture.height - 0.5;
            }
            ForTriangle(canvas, x, y, [&](int cx, int cy, const double *w) {
                uint8_t &there = covered[(size_t)cy * canvas.width + cx];
                if (outside && there) return;
                there = 1;
                const double pu = std::clamp(u[0] * w[0] + u[1] * w[1] + u[2] * w[2], 0.0, picture.width - 1.0);
                const double pv = std::clamp(v[0] * w[0] + v[1] * w[1] + v[2] * w[2], 0.0, picture.height - 1.0);
                const int iu = std::min((int)pu, std::max(0, picture.width - 2)), iv = std::min((int)pv, std::max(0, picture.height - 2));
                const float fu = (float)(pu - iu), fv = (float)(pv - iv);
                const uint8_t *p = &picture.bgra[((size_t)iv * picture.width + iu) * 4];
                const size_t right = picture.width > 1 ? 4 : 0, down = picture.height > 1 ? (size_t)picture.width * 4 : 0;
                float c[4];
                for (int i = 0; i < 4; ++i)
                    c[i] = (p[i] * (1 - fu) + p[i + right] * fu) * (1 - fv) + (p[i + down] * (1 - fu) + p[i + down + right] * fu) * fv;
                canvas.Over(cx, cy, c);
            });
        }
    }
}

// Colours that are far from each other for bones that are near each other.
uint32_t BoneColour(size_t i) {
    const double h = std::fmod(0.6 + i * 0.381966, 1.0) * 6;
    double rgb[3];
    for (int k = 0; k < 3; ++k) {
        const double x = std::fmod(h + (k == 0 ? 0 : k == 1 ? 4 : 2), 6.0);
        rgb[k] = std::clamp(std::abs(x - 3) - 1, 0.0, 1.0) * 0.85 + 0.15;
    }
    return (uint32_t)(rgb[0] * 255) << 16 | (uint32_t)(rgb[1] * 255) << 8 | (uint32_t)(rgb[2] * 255);
}

void DrawBones(Canvas &canvas, const View &view, const rig::Rig &r) {
    for (size_t i = 0; i < r.bones.size(); ++i) {
        const rig::BoundBone &b = r.bones[i];
        const double x0 = view.X((double)b.headX / r.mesh.width), y0 = view.Y((double)b.headY / r.mesh.height);
        const double x1 = view.X((double)b.tailX / r.mesh.width), y1 = view.Y((double)b.tailY / r.mesh.height);
        canvas.Line(x0, y0, x1, y1, 5, 0x000000, 0.8);
        canvas.Line(x0, y0, x1, y1, 2.5, BoneColour(i), 1);
        canvas.Line(x0, y0, x0, y0, 9, 0xFFFFFF, 1);
    }
}

// --- Measuring ---

struct Measures {
    double largest = 0;        // between two frames, in pixels of the picture
    double seam = 0;           // between the last frame and the first
    double furthest = 0;       // from rest
    double still = 0;          // of vertices only bones that do not move hold
    size_t stillCount = 0;
    double different = 0;      // between the frame at the loop's end and the one at its start
    size_t flipped = 0;        // triangles turned over, in the frame with the most
    double squeezed = 1, stretched = 1;  // the edges' lengths against rest
    rig::Place squeezedAt, stretchedAt;
};

Measures Measure(const rig::Rig &r, const std::vector<std::vector<rig::Place>> &frames, const std::vector<std::vector<rig::BonePose>> &poses,
                 double side) {
    Measures m;
    const double sx = side * r.mesh.width / rig::kUnits, sy = side * r.mesh.height / rig::kUnits;
    auto off = [&](const rig::Place &a, const rig::Place &b) { return std::hypot(((double)a.x - b.x) * sx, ((double)a.y - b.y) * sy); };
    // A bone moves when it or anything it hangs from does, in any frame.
    std::vector<bool> moves(r.bones.size(), false);
    for (const auto &pose : poses)
        for (size_t b = 0; b < pose.size(); ++b) {
            const rig::BonePose &p = pose[b];
            if (p.rotation || p.x || p.y || p.scaleX != 1 || p.scaleY != 1) moves[b] = true;
        }
    for (size_t b = 0; b < moves.size(); ++b)
        if (r.bones[b].parent >= 0 && moves[r.bones[b].parent]) moves[b] = true;
    const size_t n = r.mesh.vertices.size(), loop = frames.size() - 1;
    for (size_t v = 0; v < n; ++v) {
        const rig::Place rest = rig::RestPlace(r.mesh, r.mesh.vertices[v]);
        bool still = true;
        for (int i = 0; i < rig::kWeights; ++i)
            if (r.bindings[v].weight[i] && moves[r.bindings[v].bone[i]]) still = false;
        m.stillCount += still;
        for (size_t f = 0; f < loop; ++f) {
            const double step = off(frames[f][v], frames[f + 1][v]);
            (f + 1 == loop ? m.seam : m.largest) = std::max(f + 1 == loop ? m.seam : m.largest, step);
            const double from = off(frames[f][v], rest);
            m.furthest = std::max(m.furthest, from);
            if (still) m.still = std::max(m.still, from);
        }
        m.different = std::max(m.different, off(frames[0][v], frames[loop][v]));
    }
    for (size_t f = 0; f < loop; ++f) {
        size_t flipped = 0;
        for (size_t t = 0; t < r.mesh.triangles.size(); t += 3) {
            rig::Place now[3], rest[3];
            for (int i = 0; i < 3; ++i) {
                const int k = r.mesh.triangles[t + i];
                now[i] = frames[f][k], rest[i] = rig::RestPlace(r.mesh, r.mesh.vertices[k]);
            }
            if (((double)now[1].x - now[0].x) * ((double)now[2].y - now[0].y) - ((double)now[1].y - now[0].y) * ((double)now[2].x - now[0].x) <= 0)
                ++flipped;
            for (int i = 0; i < 3; ++i) {
                const double ratio = off(now[i], now[(i + 1) % 3]) / off(rest[i], rest[(i + 1) % 3]);
                if (ratio < m.squeezed) m.squeezed = ratio, m.squeezedAt = rest[i];
                if (ratio > m.stretched) m.stretched = ratio, m.stretchedAt = rest[i];
            }
        }
        m.flipped = std::max(m.flipped, flipped);
    }
    return m;
}

// --- The commands ---

int Preview(int argc, wchar_t **argv) {
    const std::wstring folder = argv[3];
    int size = 1000, frames = 48, threads = 6;
    double seconds = 0, room = 0;
    bool filled = false;
    uint32_t background = 0;
    std::wstring maskPath;
    rig::MeshOptions options;
    for (int i = 4; i + 1 < argc; i += 2) {
        const std::wstring key = argv[i];
        const double v = _wtof(argv[i + 1]);
        if (key == L"--size") size = std::clamp((int)v, 16, 4096);
        else if (key == L"--frames") frames = std::clamp((int)v, 2, 999);
        else if (key == L"--seconds") seconds = v;
        else if (key == L"--room") room = std::clamp(v, 0.0, 1.0);
        else if (key == L"--spacing") options.spacing = v;
        else if (key == L"--margin") options.margin = v;
        else if (key == L"--threads") threads = std::clamp((int)v, 1, 8);
        else if (key == L"--mask") maskPath = argv[i + 1];
        else if (key == L"--background") filled = true, background = (uint32_t)wcstoul(argv[i + 1], nullptr, 16);
        else return Fail("unknown option " + Narrow(key));
    }
    Text text;
    std::string why;
    if (!ReadText(argv[2], &text, &why)) return Fail(why);
    image::Picture whole, maskPicture, small;
    if (!Decode(argv[1], scenedraft::kMaxSide, &whole) || !Decode(argv[1], size, &small)) return Fail("cannot read the picture");
    const scenedraft::Pixels alpha = Alpha(whole);
    scenedraft::Pixels mask;
    if (!maskPath.empty()) {
        if (!Decode(maskPath, scenedraft::kMaxSide, &maskPicture)) return Fail("cannot read the mask");
        mask = Alpha(maskPicture);
        // An opaque picture is a mask by its brightness.
        if (std::all_of(mask.bytes.begin(), mask.bytes.end(), [](uint8_t a) { return a == 255; }))
            for (size_t i = 0; i < mask.bytes.size(); ++i) mask.bytes[i] = maskPicture.bgra[i * 4 + 1];
    }
    std::wstring reason;
    rig::Mesh mesh;
    rig::Rig r;
    const double t0 = Now();
    if (!rig::BuildMesh(alpha, maskPath.empty() ? nullptr : &mask, &text.bones, options, &mesh, &reason)) return Fail("no mesh: " + Narrow(reason));
    const double t1 = Now();
    if (!rig::Bind(mesh, text.bones, &r, &reason)) return Fail("no weights: " + Narrow(reason));
    const double t2 = Now();
    std::printf("picture %d x %d, %zu bones, %zu vertices, %zu triangles\n", whole.width, whole.height, r.bones.size(), r.mesh.vertices.size(),
                r.mesh.triangles.size() / 3);
    std::printf("mesh %.0f ms, weights %.0f ms\n", t1 - t0, t2 - t1);
    for (const Text::Stroke &s : text.strokes) std::printf("brush: %zu vertices\n", rig::Brush(&r, s.dab, s.locked));
    if (!text.strokes.empty()) rig::SortTriangles(&r);
    std::string unshaped;
    if (!MakeShapes(text, &r, &unshaped)) return Fail(unshaped);
    for (const rig::Shape &shape : r.shapes) std::printf("shape %s: %zu vertices\n", Narrow(shape.id).c_str(), shape.moves.size());

    // The smallest angle of each triangle, for how many are thin.
    size_t thin = 0;
    double least = 180;
    for (size_t t = 0; t < r.mesh.triangles.size(); t += 3) {
        double smallest = 180;
        for (int i = 0; i < 3; ++i) {
            const rig::Vertex a = r.mesh.vertices[r.mesh.triangles[t + i]], b = r.mesh.vertices[r.mesh.triangles[t + (i + 1) % 3]],
                              c = r.mesh.vertices[r.mesh.triangles[t + (i + 2) % 3]];
            const double bx = b.x - a.x, by = b.y - a.y, cx = c.x - a.x, cy = c.y - a.y;
            smallest = std::min(smallest, std::atan2(bx * cy - by * cx, bx * cx + by * cy) * 180 / kPi);
        }
        thin += smallest < 15;
        least = std::min(least, smallest);
    }
    std::printf("smallest angle %.1f degrees, under 15 in %.1f%% of the triangles\n", least, 100.0 * thin / (r.mesh.triangles.size() / 3));

    const std::vector<uint8_t> file = rig::Write(r);
    rig::Rig again;
    if (file.empty() || !rig::Read(file.data(), file.size(), &again, &reason)) return Fail("the file does not read back: " + Narrow(reason));
    r = again;  // what is drawn below is what the file holds
    CreateDirectoryW(folder.c_str(), nullptr);
    if (!WriteFile(folder + L"\\layer.rig", file)) return Fail("cannot write into the folder");
    std::printf("file %zu bytes\n", file.size());

    const double side = std::max(small.width, small.height);
    View view{room * side, room * side, (double)small.width, (double)small.height};
    const int cw = (int)(small.width + 2 * room * side), ch = (int)(small.height + 2 * room * side);
    const rig::Fringe fringe = rig::FringeOf(r.mesh);
    std::vector<rig::Place> rest(r.mesh.vertices.size());
    rig::Deform(r, rig::Solve(r, {}), rest.data());
    {
        // At rest the layer is the picture again, as far as the mesh covers it.
        Canvas c(small.width, small.height);
        DrawLayer(c, {0, 0, (double)small.width, (double)small.height}, r.mesh, fringe, rest, small);
        size_t lost = 0;
        double worst = 0;
        for (size_t i = 3; i < c.bgra.size(); i += 4) {
            const double off = std::abs((double)c.bgra[i] - small.bgra[i]);
            lost += off > 2;
            worst = std::max(worst, off);
        }
        std::printf("at rest %zu pixels differ from the picture by more than 2 of 255, at most by %.0f\n", lost, worst);
    }
    {
        Canvas c(cw, ch);
        c.Fill(0x808488);
        DrawLayer(c, view, r.mesh, fringe, rest, small);
        for (size_t t = 0; t < r.mesh.triangles.size(); t += 3)
            for (int i = 0; i < 3; ++i) {
                const rig::Place a = rest[r.mesh.triangles[t + i]], b = rest[r.mesh.triangles[t + (i + 1) % 3]];
                c.Line(view.X(a.x), view.Y(a.y), view.X(b.x), view.Y(b.y), 1, 0xFFFFFF, 0.45);
            }
        DrawBones(c, view, r);
        c.Save(folder + L"\\mesh.png");
    }
    {
        Canvas c(cw, ch);
        c.Fill(0x202224);
        for (size_t t = 0; t < r.mesh.triangles.size(); t += 3) {
            double x[3], y[3], colour[3][3]{};
            for (int i = 0; i < 3; ++i) {
                const int k = r.mesh.triangles[t + i];
                x[i] = view.X(rest[k].x), y[i] = view.Y(rest[k].y);
                for (int w = 0; w < rig::kWeights; ++w) {
                    const uint32_t rgb = BoneColour(r.bindings[k].bone[w]);
                    for (int b = 0; b < 3; ++b) colour[i][b] += (rgb >> (8 * b) & 255) * (double)r.bindings[k].weight[w] / rig::kWholeWeight;
                }
            }
            ForTriangle(c, x, y, [&](int cx, int cy, const double *w) {
                float p[4]{0, 0, 0, 255};
                for (int b = 0; b < 3; ++b) p[b] = (float)(colour[0][b] * w[0] + colour[1][b] * w[1] + colour[2][b] * w[2]);
                c.Over(cx, cy, p);
            });
        }
        DrawBones(c, view, r);
        c.Save(folder + L"\\weights.png");
    }

    if (seconds <= 0) {
        for (const auto &s : text.sways) seconds = std::max(seconds, s.second.period);
        for (const Change &c : text.changes) seconds = std::max(seconds, c.period);
        for (const Text::Show &w : text.shows) seconds = std::max(seconds, w.period);
        if (seconds <= 0) seconds = 1;
    }
    std::vector<std::vector<rig::BonePose>> poses;
    std::vector<std::vector<float>> weights;
    std::vector<std::vector<rig::Place>> places(frames + 1, rest);
    for (int f = 0; f <= frames; ++f) poses.push_back(PoseAt(text, r, seconds * f / frames)), weights.push_back(WeightsAt(text, r, seconds * f / frames));
    const double p0 = Now();
    constexpr int kTimes = 200;
    for (int k = 0; k < kTimes; ++k) rig::Deform(r, rig::Solve(r, poses[k % poses.size()]), places[0].data(), weights[k % weights.size()]);
    std::printf("posing %zu vertices: %.3f ms\n", r.mesh.vertices.size(), (Now() - p0) / kTimes);
    for (int f = 0; f <= frames; ++f) rig::Deform(r, rig::Solve(r, poses[f]), places[f].data(), weights[f]);

    const Measures m = Measure(r, places, poses, std::max(whole.width, whole.height));
    std::printf("loop of %.2f s in %d frames; in pixels of the picture:\n", seconds, frames);
    std::printf("  furthest from rest %.2f\n  largest step between frames %.2f, across the seam %.2f\n", m.furthest, m.largest, m.seam);
    std::printf("  the frame at the loop's end differs from its first by %.6f\n", m.different);
    std::printf("  %zu vertices no moving bone holds, moved by at most %.6f\n", m.stillCount, m.still);
    std::printf("  triangles turned over: %zu; edges %.2f (at %.3f %.3f) to %.2f (at %.3f %.3f) times as long as at rest\n", m.flipped, m.squeezed,
                m.squeezedAt.x, m.squeezedAt.y, m.stretched, m.stretchedAt.x, m.stretchedAt.y);

    // The frames, and twelve of them small on one sheet.
    const int across = 4, down = 3, shrink = std::max(1, std::max(cw, ch) / 500), sw = cw / shrink, sh = ch / shrink;
    Canvas sheet(sw * across, sh * down);
    std::atomic<int> next{0};
    std::atomic<bool> ok{true};
    std::vector<std::thread> workers;
    for (int w = 0; w < threads; ++w)
        workers.emplace_back([&] {
            for (int f; (f = next++) <= frames;) {
                Canvas c(cw, ch);
                if (filled) c.Fill(background);
                DrawLayer(c, view, r.mesh, fringe, places[f], small);
                wchar_t name[32];
                swprintf_s(name, L"\\frame-%03d.png", f);
                if (!c.Save(folder + name)) ok = false;
                for (int k = 0; k < across * down; ++k) {
                    if (k * frames / (across * down) != f) continue;
                    for (int y = 0; y < sh; ++y)
                        for (int x = 0; x < sw; ++x)
                            for (int i = 0; i < 4; ++i) {
                                float sum = 0;
                                for (int yy = 0; yy < shrink; ++yy)
                                    for (int xx = 0; xx < shrink; ++xx) sum += c.bgra[((size_t)(y * shrink + yy) * cw + x * shrink + xx) * 4 + i];
                                sheet.bgra[((size_t)(k / across * sh + y) * sheet.width + k % across * sw + x) * 4 + i] = sum / (float)(shrink * shrink);
                            }
                }
            }
        });
    for (std::thread &t : workers) t.join();
    if (!sheet.Save(folder + L"\\sheet.png") || !ok) return Fail("cannot write the frames");
    return 0;
}

int Fuzz(const wchar_t *path, long long count, uint64_t seed) {
    std::vector<uint8_t> file;
    if (!ReadFile(path, &file)) return Fail("cannot read the file");
    rig::Rig good;
    if (!rig::Read(file.data(), file.size(), &good, nullptr)) return Fail("the file is not a rig to begin with");
    draw::Source source(seed);
    static const uint32_t odd[]{0, 1, 2, 3, 63, 64, 65, 255, 256, 8191, 8192, 8193, 16383, 16384, 16385, 32767, 32768, 65534, 65535, 65536, 0x7FFFFFFF, 0x80000000, 0xFFFFFFFE, 0xFFFFFFFF};
    const size_t bones = rig::kHeaderBytes, vertices = bones + good.bones.size() * rig::kBoneBytes,
                 triangles = vertices + good.mesh.vertices.size() * rig::kVertexBytes;
    long long accepted = 0, broken = 0;
    std::vector<rig::Place> places;
    std::map<std::wstring, long long> reasons;
    for (long long i = 0; i < count; ++i) {
        std::vector<uint8_t> f = file;
        const size_t changes = 1 + source.Below(3);
        for (size_t c = 0; c < changes; ++c) {
            // Every part as often, so that the small header is not lost beside the vertices.
            const size_t part = source.Below(5);
            const size_t from = part == 0 ? 0 : part == 1 ? bones : part == 2 ? vertices : part == 3 ? triangles : 0;
            const size_t to = part == 0 ? bones : part == 1 ? vertices : part == 2 ? triangles : file.size();
            const size_t at = from + source.Below(to - from);
            switch (source.Below(6)) {
            case 0: if (at < f.size()) f[at] ^= (uint8_t)(1u << source.Below(8)); break;
            case 1: if (at < f.size()) f[at] = (uint8_t)source.Next(); break;
            case 2: {  // a whole value that is at a limit or just past it
                const uint32_t v = odd[source.Below(std::size(odd))];
                const size_t a = at & ~(size_t)3;
                for (int k = 0; k < 4 && a + k < f.size(); ++k) f[a + k] = (uint8_t)(v >> (8 * k));
                break;
            }
            case 3: {
                const uint32_t v = odd[source.Below(std::size(odd))];
                const size_t a = at & ~(size_t)1;
                for (int k = 0; k < 2 && a + k < f.size(); ++k) f[a + k] = (uint8_t)(v >> (8 * k));
                break;
            }
            case 4: f.resize(source.Below(4) ? std::min(f.size(), at) : f.size() + 1 + source.Below(64)); break;
            case 5: {  // counts changed together with the length they call for
                const uint32_t b = (uint32_t)source.Below(80), v = (uint32_t)source.Below(good.mesh.vertices.size() * 2), t = (uint32_t)source.Below(good.mesh.triangles.size());
                if (f.size() < rig::kHeaderBytes) break;
                const uint32_t n[3]{source.Below(2) ? b : (uint32_t)good.bones.size(), source.Below(2) ? v : (uint32_t)good.mesh.vertices.size(), t};
                for (int k = 0; k < 12; ++k) f[16 + k] = (uint8_t)(n[k / 4] >> (8 * (k % 4)));
                f.resize(rig::kHeaderBytes + n[0] * rig::kBoneBytes + n[1] * rig::kVertexBytes + n[2] * rig::kTriangleBytes);
                break;
            }
            }
        }
        // A block of exactly this size, so that one byte too far is one byte outside it.
        uint8_t *exact = (uint8_t *)std::malloc(std::max<size_t>(1, f.size()));
        std::copy(f.begin(), f.end(), exact);
        rig::Rig r;
        std::wstring why;
        if (rig::Read(exact, f.size(), &r, &why)) {
            ++accepted;
            bool bad = r.bones.empty() || r.bones.size() > rig::kMaxBones || r.mesh.vertices.size() > rig::kMaxVertices ||
                       r.mesh.triangles.size() > rig::kMaxTriangles * 3 || r.bindings.size() != r.mesh.vertices.size() || f.size() > rig::kMaxBytes;
            for (uint16_t t : r.mesh.triangles) bad = bad || t >= r.mesh.vertices.size();
            for (size_t b = 0; b < r.bones.size(); ++b) bad = bad || r.bones[b].parent >= (int)b || r.bones[b].parent < -1;
            for (const rig::Binding &b : r.bindings) {
                int sum = 0;
                for (int k = 0; k < rig::kWeights; ++k) sum += b.weight[k], bad = bad || b.bone[k] >= r.bones.size();
                bad = bad || sum != rig::kWholeWeight;
            }
            // Only one file stands for a rig.
            bad = bad || rig::Write(r) != f;
            broken += bad;
            if (!bad) {
                places.resize(r.mesh.vertices.size());
                std::vector<rig::BonePose> pose(r.bones.size());
                rig::AddSway(r.bones, 0, {}, 1.0, &pose);
                rig::Deform(r, rig::Solve(r, pose), places.data());
                for (const rig::Place &p : places) broken += !std::isfinite(p.x) || !std::isfinite(p.y);
            }
        } else {
            ++reasons[why];
        }
        std::free(exact);
    }
    std::printf("%lld files read: %lld accepted, %lld of those wrong\n", count, accepted, broken);
    for (const auto &r : reasons) std::printf("  %9lld  %s\n", r.second, Narrow(r.first).c_str());
    return broken ? 1 : 0;
}

int Bench() {
    // Six strands under a cap, each a wavy band that narrows to its tip, with four bones each.
    const int w = 4000, h = 6000;
    scenedraft::Pixels p{scenedraft::Format::Color, w, h, std::vector<uint8_t>((size_t)w * h * 4)};
    auto middle = [](int s, double y) { return 520 + s * 590 + 70 * std::sin(y / 700 + s); };
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            bool in = y > 200 && y < 1400 && x > 250 && x < 3750;
            for (int s = 0; s < 6 && !in && y >= 1400 && y < 5800; ++s) in = std::abs(x - middle(s, y)) < 285 * std::sqrt((5800 - y) / 4400.0);
            if (in) p.bytes[((size_t)y * w + x) * 4 + 3] = 255;
        }
    std::vector<rig::Bone> bones;
    for (int s = 0; s < 6; ++s)
        for (int b = 0; b < 4; ++b) {
            const double y0 = 1200 + b * 1100.0, y1 = y0 + 1100;
            bones.push_back({L"b" + std::to_wstring(s * 4 + b), b ? s * 4 + b - 1 : -1, middle(s, y0) / w, y0 / h, middle(s, y1) / w, y1 / h});
        }
    for (double spacing : {1.0 / 64, 1.0 / 150}) {
        rig::MeshOptions options;
        options.spacing = spacing;
        rig::Mesh mesh;
        rig::Rig r;
        std::wstring why;
        const double t0 = Now();
        if (!rig::BuildMesh(p, nullptr, &bones, options, &mesh, &why)) return Fail(Narrow(why));
        const double t1 = Now();
        if (!rig::Bind(mesh, bones, &r, &why)) return Fail(Narrow(why));
        const double t2 = Now();
        std::printf("4000 x 6000, 24 bones, spacing 1/%.0f: %zu vertices; mesh %.0f ms + weights %.0f ms = %.0f ms\n", 1 / spacing,
                    r.mesh.vertices.size(), t1 - t0, t2 - t1, t2 - t0);
        // As many vertices as there may be.
        for (size_t i = 0; r.bindings.size() < rig::kMaxVertices; ++i) {
            r.bindings.push_back(r.bindings[i]);
            r.mesh.vertices.push_back(r.mesh.vertices[i]);
        }
        std::vector<rig::Place> places(r.bindings.size());
        constexpr int kTimes = 1000;
        double worst = 0, sum = 0;
        for (int k = 0; k < kTimes; ++k) {
            const double a = Now();
            std::vector<rig::BonePose> pose(r.bones.size());
            for (int s = 0; s < 6; ++s) rig::AddSway(r.bones, s * 4, {}, k / 60.0, &pose);
            rig::Deform(r, rig::Solve(r, pose), places.data());
            const double t = Now() - a;
            worst = std::max(worst, t), sum += t;
        }
        std::printf("  swaying and posing %zu vertices: %.3f ms, at worst %.3f ms\n", r.bindings.size(), sum / kTimes, worst);
    }
    return 0;
}

}  // namespace

int wmain(int argc, wchar_t **argv) {
    const std::wstring first = argc > 1 ? argv[1] : L"";
    if (first == L"bench") return Bench();
    if (first == L"fuzz" && argc >= 4) return Fuzz(argv[2], _wtoi64(argv[3]), argc > 4 ? wcstoull(argv[4], nullptr, 10) : 1);
    if (argc >= 4) return Preview(argc, argv);
    return Fail("rig_preview <picture> <bones.txt> <folder> [options] | fuzz <layer.rig> <count> [seed] | bench (see the top of tools/rig_preview.cpp)");
}
