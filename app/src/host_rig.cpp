// The bones of a layer of the open project (rigedit.h): Host's members that make the mesh and the weights
// beside the window's thread, and hold the bones still on the stage while their joints are moved.
//
// One rig is made at a time. Whatever else is asked of the project waits for it first (OnProjectMessage), so
// that the steps are in the order things were done in. The stage goes on showing the layer as the last
// rig bends it until the next one is in the scene.
//
// A mesh lies over the outline of the layer's picture and mask, with room for what the layer's effects push
// out of it. When one of these changes, the same bones get a mesh and weights anew, as part of the step that
// changed it (CheckRigs).
//
// From the page:
//   projectRig {layer, edits, gesture}   edits to a layer's bones (rigedit::Make), one step; answered by
//                                        projectAnswer, `made` being the chains drawn
//   projectBones {layer, rest, shape, lids, gaze}   the layer whose joints each frame says the places of
//                                        (LiveStage::Places), empty for none, whether it is at rest, and the shape of
//                                        its rig it shows alone at its whole weight, empty for none; `lids`, how far
//                                        its eyes are shown closed, 0 to 1, left out for as the scene has them, and
//                                        `gaze`, where they look, [across, up], 0 to 1 each, 0.5 for as the picture does
//   projectSculpt {layer, edits}         edits of the layer's shapes (rigpaint.h EditShapes) shown on the stage before
//                                        they are made: a stroke while it is drawn. No step; without edits the stage
//                                        shows the project again. Answered by projectOffsets {seq, why, shape, moves}:
//                                        what the shape of the first edit moves then, vertex, x and y in units each
//   projectWeights {layer, chain, stroke, mesh}   how much of each vertex the chain has, or would have after a
//                                        stroke of the weights' brush (a `weigh`), for the tint while it is
//                                        drawn. Answered by projectWeights, with `mesh` with the mesh too
//                                        (rigedit::WriteWeights), made on a thread of its own
//   projectEyes {layer, box}             the eyes in a box over the layer's picture (eyefinder.h), the box [left, top,
//                                        right, bottom] in parts of the picture. No step: answered by projectEyes
//                                        {seq, why, eyes}, each eye as sceneedit::WriteEye writes it. With `irises` in
//                                        place of the box, the eyes the layer has, each with its iris, which is looked
//                                        for where it has none
//   projectEyesMake {layer, style, whole, stroke, clear, gesture}   the closing eyes of a layer made of its picture and
//                                        its eyes' lines (eyemaker.h), or made again, one step. style {closed,
//                                        thickness, curve, strands, gaze, reach}, as they were made last where left out;
//                                        with `gaze` an eye without an iris has the one found for it from then on; `whole`,
//                                        as shapes of the layer's own rig; `stroke` {points, radius, softness, strength,
//                                        from, clone} painted on the skin over them, places in parts of the picture,
//                                        the radius in parts of its width, or `clear`, with what was painted gone.
//                                        Answered by projectAnswer; a stroke that changes nothing is refused
//   projectEyesReach {layer, style, seq}   where that stroke can change anything, answered by
//                                        projectEyesReach {seq, part, image}: the part of the picture it was worked out
//                                        on, in parts of it, and a picture over that part, dark where the brush changes
//                                        nothing, as a data URL; both empty where there are no eyes
#include "host.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <future>
#include <optional>
#include <set>

#include "animelogon/i18n.h"
#include "animelogon/log.h"

#include "base64.h"
#include "eyefinder.h"
#include "eyemaker.h"
#include "rigpaint.h"

using namespace animelogon;
namespace sg = animelogon::scenegraph;

namespace app {

namespace {

// How long bones take to come to rest, and to move again, in milliseconds.
constexpr double kRestMs = 220;

double Now() { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

const sg::Node *Find(const std::vector<sg::Node> &nodes, const std::wstring &id) {
    for (const sg::Node &n : nodes) {
        if (n.id == id) return &n;
        if (const sg::Node *c = Find(n.children, id)) return c;
    }
    return nullptr;
}
void Rigged(const std::vector<sg::Node> &nodes, std::vector<const sg::Node *> *out) {
    for (const sg::Node &n : nodes) {
        if (n.Find(L"rig")) out->push_back(&n);
        Rigged(n.children, out);
    }
}

// The names of what a layer's rig is made from, how far its mesh reaches for its effects, and how the person set
// the mesh up.
struct Needs {
    std::wstring picture, mask, rig;
    double margin = 0;
    project::MeshSetup mesh;
};
bool NeedsOf(const sg::Document &d, const sg::Node &layer, const project::Animation &a, Needs *out) {
    const std::map<std::wstring, std::wstring> &pixels = a.scene.pixels;
    const auto name = [&](const wchar_t *attribute) {
        const std::wstring *id = layer.Find(attribute);
        const auto it = id ? pixels.find(*id) : pixels.end();
        return it == pixels.end() ? std::wstring() : it->second;
    };
    out->picture = name(L"source");
    out->mask = name(L"mask");
    out->rig = name(L"rig");
    out->margin = rigedit::MarginOf(d, layer);
    if (const std::wstring *rig = layer.Find(L"rig"))
        if (const auto setup = a.meshes.find(*rig); setup != a.meshes.end()) out->mesh = setup->second;
    return layer.kind == sg::NodeKind::Layer && !out->picture.empty();
}

// Gives each eye without an iris the one found for it, the two side by side: it takes a fifth of a second and more each.
void FindIrises(const scenedraft::Pixels &picture, std::vector<project::Eye> *eyes) {
    std::vector<std::future<eyefinder::FoundIris>> found(eyes->size());
    for (size_t i = 0; i < eyes->size(); ++i)
        if (!(*eyes)[i].iris) found[i] = std::async(std::launch::async, [&picture, eye = (*eyes)[i]] { return eyefinder::FindIris(picture, eye); });
    for (size_t i = 0; i < eyes->size(); ++i) {
        if (!found[i].valid()) continue;
        const eyefinder::FoundIris iris = found[i].get();
        ALOG(L"eyes: an iris %s, %.3f", iris.found ? L"found" : L"put in the middle", iris.score);
        (*eyes)[i].iris = iris.iris;
    }
}

}  // namespace

// What a job is made from and what came of it; the thread has all of it until it says it is done.
struct Host::RigJob {
    std::wstring layer;
    Needs needs;
    RigFor was;  // what the rig there is was made for
    std::vector<json::Value> edits;
    rigedit::From from;
    rigedit::Made made;
    std::wstring kept;  // the name the rig made is kept by in the project's folder, once it is
    scenedraft::PixelsRef keptFile;  // and that file, read back
    int gesture = 0, seq = 0;
    bool again = false;  // the bones as they are, for a picture that has changed
    bool warm = false;   // only reads the pictures, which takes a moment the first time
    // The closing eyes to make instead, of these lines; with what was painted, by the name of its pixels.
    struct Lids {
        std::vector<project::Eye> eyes;
        std::optional<eyemaker::Stroke> stroke;
        sceneedit::EyesMade made;
        std::wstring why;
        bool rig = false;  // whether the layer's own rig is another for them
        std::array<std::wstring, 3> now;  // the pixels of the eye, the skin and the lashes there are, by name
    };
    std::optional<Lids> lids;
    std::thread thread;
};

void Host::StartRig(std::shared_ptr<RigJob> job) {
    RigJob *j = job.get();
    rigJob_ = std::move(job);
    j->thread = std::thread([window = hwnd_, number = ++rigNumber_, j, folder = projects_.folder()] {
        const double began = Now();
        j->from.picture = folder->Get(j->needs.picture);
        if (j->lids && !j->from.picture) j->lids->why = i18n::Tr("project.refused.gone");
        if (!j->needs.mask.empty()) j->from.mask = folder->Get(j->needs.mask);
        if (const scenedraft::PixelsRef file = j->needs.rig.empty() ? nullptr : folder->Get(j->needs.rig)) {
            auto r = std::make_shared<rig::Rig>();
            if (rig::Read(file->bytes.data(), file->bytes.size(), r.get(), nullptr)) j->from.rig = std::move(r);
        }
        // How the person set its mesh up.
        const project::MeshSetup &mesh = j->needs.mesh;
        j->from.detail = mesh.detail;
        j->from.outward = mesh.margin;
        j->from.locked = mesh.locked;
        if (!mesh.finer.empty()) j->from.finer = folder->Get(mesh.finer);
        if (!mesh.still.empty()) j->from.still = folder->Get(mesh.still);
        // What was painted is told from the weights the rig had by itself, which follow from the picture it had, and from
        // what was to stay still.
        if (j->from.rig && !j->was.picture.empty() && (j->was.picture != j->needs.picture || j->was.mask != j->needs.mask)) {
            j->from.rigPicture = folder->Get(j->was.picture);
            if (!j->was.mask.empty()) j->from.rigMask = folder->Get(j->was.mask);
        }
        if (j->from.rig && !j->was.picture.empty() && j->was.mesh.still != mesh.still) {
            j->from.stillWas = true;
            if (!j->was.mesh.still.empty()) j->from.rigStill = folder->Get(j->was.mesh.still);
        }
        const double read = Now();
        if (j->lids) {
            j->from.margin = j->needs.margin;
            if (j->lids->why.empty()) MakeEyes(*j, *folder);
            ALOG(L"project: closing eyes in %.0f ms, and %.0f ms to read the picture%s%s", Now() - read, read - began, j->lids->why.empty() ? L"" : L": ", j->lids->why.c_str());
        } else if (!j->warm) {
            j->from.margin = j->needs.margin;
            j->made = rigedit::Make(j->from, j->edits);
            ALOG(L"project: a rig in %.0f ms, and %.0f ms to read its picture", Now() - read, read - began);
            // Written to the folder here too: compressed, hashed and flushed to the disk, it held the window. One
            // not kept is kept by Projects::Bend, or refused there. Read back here as well, and held until the
            // stroke is shown: the stage, reading it next on the window, is given the one held (Folder::Get).
            if (j->made.why.empty() && j->made.rig) {
                std::vector<uint8_t> bytes = rig::Write(*j->made.rig);
                const int size = (int)bytes.size();
                j->kept = folder->Put({scenedraft::Format::Rig, size, 1, std::move(bytes)});
                if (!j->kept.empty()) j->keptFile = folder->Get(j->kept);
            }
        }
        PostMessageW(window, kRigDone, number, 0);
    });
}

void Host::MakeEyes(RigJob &job, project::Folder &folder) {
    RigJob::Lids &lids = *job.lids;
    const scenedraft::Pixels &picture = *job.from.picture;
    const auto put = [&](scenedraft::Pixels pixels, std::wstring *name) {
        *name = folder.Put(std::move(pixels));
        if (name->empty()) lids.why = i18n::Tr("project.refused.disk");
        return !name->empty();
    };
    const auto keep = [&](const rig::Rig &r, std::wstring *name) {
        std::vector<uint8_t> bytes = rig::Write(r);
        const int size = (int)bytes.size();
        if (bytes.empty()) lids.why = i18n::Tr("project.refused.value");
        return !bytes.empty() && put({scenedraft::Format::Rig, size, 1, std::move(bytes)}, name);
    };
    // The layer's own rig without the shapes made for its eyes before: they are made anew or are no longer needed.
    if (!job.from.rig) {
        lids.why = i18n::Tr("project.refused.gone");
        return;
    }
    rig::Rig own = *job.from.rig;
    const auto blinks = [](const rig::Shape &s) { return std::any_of(std::begin(eyemaker::kOnFigure), std::end(eyemaker::kOnFigure), [&](const wchar_t *id) { return s.id == id; }); };
    const auto first = std::remove_if(own.shapes.begin(), own.shapes.end(), blinks);
    lids.rig = first != own.shapes.end();
    own.shapes.erase(first, own.shapes.end());

    if (lids.made.whole) {
        // Its points closer together round the eyes, unless the person locked the mesh.
        if (!job.needs.mesh.locked) {
            scenedraft::Pixels finer = eyemaker::Round(picture, lids.eyes);
            const scenedraft::PixelsRef was = job.from.finer;
            bool more = !was;
            if (was) {
                // Over what the person painted: as large as the larger of the two, closer wherever either says so.
                scenedraft::Pixels both{scenedraft::Format::Mask, std::max(was->width, finer.width), std::max(was->height, finer.height), {}};
                both.bytes.resize((size_t)both.width * both.height);
                const auto at = [&](const scenedraft::Pixels &p, int x, int y) { return p.bytes[(size_t)((int64_t)y * p.height / both.height) * p.width + (size_t)((int64_t)x * p.width / both.width)]; };
                for (int y = 0; y < both.height; ++y)
                    for (int x = 0; x < both.width; ++x) {
                        const uint8_t there = at(*was, x, y), wanted = at(finer, x, y);
                        both.bytes[(size_t)y * both.width + x] = std::max(there, wanted);
                        more = more || wanted > there + 2;
                    }
                finer = std::move(both);
            }
            if (more) {
                if (!put(finer, &lids.made.finer)) return;
                job.needs.mesh.finer = lids.made.finer;
                job.from.finer = std::make_shared<const scenedraft::Pixels>(std::move(finer));
                job.from.rig = std::make_shared<const rig::Rig>(std::move(own));
                job.made = rigedit::Make(job.from, {});
                if (!job.made.why.empty() || !job.made.rig) {
                    lids.why = job.made.why.empty() ? i18n::Tr("project.refused.value") : job.made.why;
                    return;
                }
                own = *job.made.rig;
            }
        }
        const std::vector<rig::Shape> shapes = eyemaker::Shapes(own.mesh, picture, lids.eyes, lids.made.style);
        if (shapes.empty()) lids.why = i18n::Tr("eyes.refused");
        if (own.shapes.size() + shapes.size() > rig::kMaxShapes) lids.why = i18n::Tr("project.refused.value");
        if (!lids.why.empty()) return;
        for (const rig::Shape &s : shapes) {
            own.shapes.push_back(s);
            lids.made.shapes.push_back(s.id);
        }
        lids.rig = true;
    } else {
        if (lids.made.style.gaze) {
            FindIrises(picture, &lids.eyes);
            for (const project::Eye &eye : lids.eyes) lids.made.irises.push_back(*eye.iris);
        }
        eyemaker::Repair repair;
        if (const scenedraft::PixelsRef painted = lids.made.repair.empty() ? nullptr : folder.Get(lids.made.repair)) repair = {lids.made.repairX, lids.made.repairY, *painted};
        eyemaker::Made made;
        std::wstring why;
        if (!eyemaker::Make(picture, lids.eyes, lids.made.style, &made, &why, &repair, lids.stroke ? &*lids.stroke : nullptr)) {
            ALOG(L"project: no closing eyes: %s", why.c_str());
            lids.why = i18n::Tr("eyes.refused");
            return;
        }
        for (const rig::Shape &s : made.skinRig.shapes) lids.made.shapes.push_back(s.id);
        lids.made.part = {(double)made.area.left / picture.width, (double)made.area.top / picture.height, (double)made.area.right / picture.width, (double)made.area.bottom / picture.height};
        if (made.iris.width > 0 && (!put(std::move(made.iris), &lids.made.iris) || !keep(made.irisRig, &lids.made.irisRig))) return;
        if (!put(std::move(made.eye), &lids.made.eye) || !put(std::move(made.skin), &lids.made.skin) || !put(std::move(made.lashes), &lids.made.lashes) ||
            !keep(made.skinRig, &lids.made.skinRig) || !keep(made.lashesRig, &lids.made.lashesRig))
            return;
        // Painted only where nothing of it is seen (eyemaker::Reach): no step.
        if (lids.stroke && lids.now == std::array<std::wstring, 3>{lids.made.eye, lids.made.skin, lids.made.lashes}) {
            lids.why = i18n::Tr("eyes.repair.outside");
            return;
        }
        if (lids.stroke && repair.Any()) {
            if (!put(std::move(repair.paint), &lids.made.repair)) return;
            lids.made.repairX = repair.x, lids.made.repairY = repair.y;
        }
    }
    if (!lids.rig || !keep(own, &job.kept)) return;
    const std::vector<std::wstring> lost = std::move(job.made.lost);
    job.made = rigedit::Same(std::move(own));
    job.made.lost = lost;
}

void Host::ProjectEyesMake(const json::Value &m, int seq) {
    const auto refuse = [&](const char *key) { AnswerProject(L"projectEyesMake", seq, false, i18n::Tr(key), {}); };
    if (!projects_.open() || !projects_.now().animation) return refuse("project.refused.gone");
    if (!projects_.EndStroke()) return refuse("project.refused.disk");
    const project::Animation &a = *projects_.now().animation;
    auto job = std::make_shared<RigJob>();
    job->layer = m[L"layer"].Str();
    sg::Document d;
    const sg::Node *layer = sg::Parse(a.scene.document, sg::Mode::Package, &d, nullptr) ? Find(d.nodes, job->layer) : nullptr;
    const auto eyes = a.eyes.find(job->layer);
    const scenedraft::PixelsRef picture = layer && NeedsOf(d, *layer, a, &job->needs) ? projects_.folder()->Get(job->needs.picture) : nullptr;
    if (!picture || job->needs.rig.empty() || eyes == a.eyes.end()) return refuse("project.refused.gone");
    RigJob::Lids &lids = job->lids.emplace();
    lids.eyes = eyes->second;
    lids.made.layer = job->layer;
    const auto was = a.lids.find(job->layer);
    if (was != a.lids.end()) {
        lids.made.style = was->second.style;
        lids.made.whole = was->second.whole();
        lids.made.repair = was->second.repair, lids.made.repairX = was->second.repairX, lids.made.repairY = was->second.repairY;
        const std::array<std::wstring, 3> parts{was->second.eye, was->second.skin, was->second.lashes};
        for (size_t i = 0; i < parts.size(); ++i) {
            const sg::Node *part = Find(d.nodes, parts[i]);
            const std::wstring *source = part ? part->Find(L"source") : nullptr;
            if (const auto pixels = source ? a.scene.pixels.find(*source) : a.scene.pixels.end(); pixels != a.scene.pixels.end()) lids.now[i] = pixels->second;
        }
    }
    const json::Value &style = m[L"style"];
    const auto number = [&](const wchar_t *name, double *to) { if (style[name].IsNumber()) *to = std::round(style[name].Num() * 100) / 100; };
    number(L"closed", &lids.made.style.closed), number(L"thickness", &lids.made.style.thickness), number(L"curve", &lids.made.style.curve);
    number(L"reach", &lids.made.style.reach);
    if (!style[L"strands"].IsNull()) lids.made.style.strands = style[L"strands"].Bool();
    if (!style[L"gaze"].IsNull()) lids.made.style.gaze = style[L"gaze"].Bool();
    if (!m[L"whole"].IsNull()) lids.made.whole = m[L"whole"].Bool();
    if (!project::EyeStyle::Fits(lids.made.style)) return refuse("project.refused.value");
    for (const project::Eye &eye : lids.eyes) lids.made.whole = lids.made.whole || eyemaker::HeightOf(*picture, eye) < eyemaker::kLeastHeight;
    if (m[L"clear"].Bool()) lids.made.repair.clear(), lids.made.repairX = lids.made.repairY = 0;
    if (const json::Value &stroke = m[L"stroke"]; stroke.IsObject()) {
        if (lids.made.whole || stroke[L"points"].size() < 1 || stroke[L"points"].size() > 4096 || stroke[L"from"].size() != 2) return refuse("project.refused.value");
        const auto place = [&](const json::Value &p) { return std::pair{std::clamp(p[0].Num(), -1.0, 2.0) * picture->width, std::clamp(p[1].Num(), -1.0, 2.0) * picture->height}; };
        eyemaker::Stroke &to = lids.stroke.emplace();
        for (const json::Value &p : stroke[L"points"].Items()) to.points.push_back(place(p));
        to.from = place(stroke[L"from"]);
        to.radius = std::clamp(stroke[L"radius"].Num(), 0.0, 0.5) * picture->width;
        to.softness = std::clamp(stroke[L"softness"].Num(), 0.0, 1.0), to.strength = std::clamp(stroke[L"strength"].Num(), 0.0, 1.0);
        to.clone = stroke[L"clone"].Bool();
    }
    job->gesture = (int)m[L"gesture"].Num();
    job->seq = seq;
    if (const auto madeFor = rigFor_.find(job->needs.rig); madeFor != rigFor_.end()) job->was = madeFor->second;
    StartRig(std::move(job));
}

void Host::ProjectEyesReach(const json::Value &m, int seq) {
    std::array<double, 4> part{};
    std::wstring image;
    const project::AnimationRef a = projects_.open() ? projects_.now().animation : nullptr;
    std::wstring layer, picture;
    if (const auto eyes = a ? a->eyes.find(m[L"layer"].Str()) : decltype(a->eyes.end()){}; a && eyes != a->eyes.end() &&
        sceneedit::PictureUnder(*a, {m[L"layer"].Str()}, &layer, &picture) && layer == m[L"layer"].Str() && !picture.empty()) {
        project::EyeStyle style;
        if (const auto lids = a->lids.find(layer); lids != a->lids.end()) style = lids->second.style;
        RECT area{};
        const scenedraft::PixelsRef pixels = projects_.folder()->Get(picture);
        const scenedraft::Pixels reach = pixels ? eyemaker::Reach(*pixels, eyes->second, style, &area) : scenedraft::Pixels{};
        if (!reach.bytes.empty()) {
            Picture dark;
            dark.width = (UINT)reach.width, dark.height = (UINT)reach.height;
            dark.bgra.resize(reach.bytes.size() * 4);
            for (size_t i = 0; i < reach.bytes.size(); ++i) dark.bgra[i * 4 + 3] = 255 - reach.bytes[i];
            image = L"data:image/png;base64," + ToBase64(Png(dark));
            part = {(double)area.left / pixels->width, (double)area.top / pixels->height, (double)area.right / pixels->width, (double)area.bottom / pixels->height};
        }
    }
    json::Writer w;
    w.BeginObject().Member(L"type", L"projectEyesReach").Member(L"seq", seq).Key(L"part").BeginArray();
    for (const double p : part) w.Number(p);
    w.EndArray().Member(L"image", image).EndObject();
    Send(w);
}

void Host::ProjectRig(const json::Value &m, int seq) {
    const auto refuse = [&](const char *key) { AnswerProject(L"projectRig", seq, false, i18n::Tr(key), {}); };
    if (!projects_.open() || !projects_.now().animation) return refuse("project.refused.gone");
    // A mask being painted counts as it is now.
    if (!projects_.EndStroke()) return refuse("project.refused.disk");
    const scenedraft::State &scene = projects_.now().animation->scene;
    auto job = std::make_shared<RigJob>();
    job->layer = m[L"layer"].Str();
    sg::Document d;
    const sg::Node *layer = sg::Parse(scene.document, sg::Mode::Package, &d, nullptr) ? Find(d.nodes, job->layer) : nullptr;
    if (!layer || !NeedsOf(d, *layer, *projects_.now().animation, &job->needs)) return refuse("project.refused.gone");
    job->edits = m[L"edits"].Items();
    job->gesture = (int)m[L"gesture"].Num();
    job->seq = seq;
    if (job->edits.empty()) return refuse("project.refused.value");
    if (const auto was = rigFor_.find(job->needs.rig); was != rigFor_.end()) job->was = was->second;
    StartRig(std::move(job));
}

void Host::FinishRig() {
    if (!rigJob_) return;
    const std::shared_ptr<RigJob> job = std::move(rigJob_);
    job->thread.join();
    // While the tool is in use the picture stays: read anew it would take longer than the rig.
    if (bonesOf_ == job->layer) rigPictures_ = {job->from.picture, job->from.mask};
    if (job->warm) return CheckRigs();  // what was asked for meanwhile
    std::vector<std::wstring> made;
    std::wstring why = job->lids ? job->lids->why : job->made.why, file;
    // What the person calls the shapes the new mesh cannot carry, read before the step forgets their names.
    std::wstring lost;
    if (!job->made.lost.empty() && projects_.open() && projects_.now().animation) {
        const project::Animation &a = *projects_.now().animation;
        sg::Document d;
        const sg::Node *layer = sg::Parse(a.scene.document, sg::Mode::Package, &d, nullptr) ? Find(d.nodes, job->layer) : nullptr;
        const std::wstring *rig = layer ? layer->Find(L"rig") : nullptr;
        for (const std::wstring &shape : job->made.lost)
            lost += (lost.empty() ? L"" : i18n::Tr("list.separator")) + (rig ? rigedit::ShapeName(*rig, shape, a.names) : shape);
    }
    projects_.Gesture(job->gesture);
    const bool ok = why.empty() && (job->lids ? projects_.PutEyes(library_, job->lids->made, job->lids->rig ? &job->made : nullptr, job->kept, StageCanvas(), &made, &why)
                                              : projects_.Bend(library_, job->layer, job->made, job->again, &file, &made, &why, job->kept, StageCanvas()));
    if (job->lids && job->lids->rig) file = job->kept;
    const RigFor madeFor{job->needs.picture, job->needs.mask, job->needs.margin, job->needs.mesh};
    if (ok && !file.empty()) rigFor_[file] = madeFor;
    // A shape that the new mesh cannot carry is gone with this step, which brings it back undone.
    if (ok && !lost.empty()) Toast(i18n::Tr("project.shapes_lost", {{L"names", lost}}), i18n::Tr("edit.undo"), L"undo");
    if (job->again) {
        // Without one the layer keeps the mesh it has, which is asked for no second time.
        if (!ok) {
            ALOG(L"project: the rig of %s stays as it was: %s", job->layer.c_str(), why.c_str());
            rigFor_[job->needs.rig] = madeFor;
        } else if (!projects_.SaveAside(SaveFailed())) {
            Problem(i18n::Tr("project.refused.disk"));
        }
        ShowProject();
        SendProject();
        return CheckRigs();
    }
    // The state is written on a thread of its own: on the disk too it took the window some milliseconds, and much
    // longer now and then.
    ProjectEdited(job->lids ? L"projectEyesMake" : L"projectRig", ok, false, job->seq, made, why, true);
}

void Host::CheckRigs() {
    if (rigJob_ || !projects_.open() || !projects_.now().animation) return;
    const scenedraft::State &scene = projects_.now().animation->scene;
    if (scene.document.find("<rig") == std::string::npos) return;
    sg::Document d;
    if (!sg::Parse(scene.document, sg::Mode::Package, &d, nullptr)) return;
    std::vector<const sg::Node *> layers;
    Rigged(d.nodes, &layers);
    // Those of closing eyes are made with their pictures (eyemaker.h), and never anew for them.
    std::set<std::wstring> lids;
    for (const auto &[layer, parts] : projects_.now().animation->lids) lids.insert({parts.iris, parts.skin, parts.lashes});
    for (const sg::Node *n : layers) {
        if (lids.count(n->id)) continue;
        auto job = std::make_shared<RigJob>();
        if (!NeedsOf(d, *n, *projects_.now().animation, &job->needs) || job->needs.rig.empty()) continue;
        // One not seen before was saved with what it was made for.
        const RigFor now{job->needs.picture, job->needs.mask, job->needs.margin, job->needs.mesh};
        job->was = rigFor_.try_emplace(job->needs.rig, now).first->second;
        if (job->was == now) continue;
        job->layer = n->id;
        job->again = true;
        return StartRig(std::move(job));
    }
}

void Host::ProjectWeights(const json::Value &m, int seq) {
    // Only the rig file the layer names now is found here: what a file of that name holds never changes. Reading it,
    // following the stroke over the whole mesh and writing the answer are done on a thread of its own, one question
    // after another, so that answers come in the order asked.
    scenedraft::PixelsRef file;
    if (projects_.open() && projects_.now().animation) {
        const scenedraft::State &scene = projects_.now().animation->scene;
        sg::Document d;
        Needs needs;
        const sg::Node *layer = sg::Parse(scene.document, sg::Mode::Package, &d, nullptr) ? Find(d.nodes, m[L"layer"].Str()) : nullptr;
        if (layer && NeedsOf(d, *layer, *projects_.now().animation, &needs) && !needs.rig.empty()) file = projects_.folder()->Get(needs.rig);
    }
    // While a stroke is drawn each question is of the same rig, which is read once: the folder gives the one kept.
    weighedRig_ = file;
    if (!weighing_) weighing_ = std::make_unique<Messaging>(hwnd_, kWeighed);
    weighing_->Run((uint32_t)seq, [file, m, seq] {
        rig::Rig r;
        if (!file || !rig::Read(file->bytes.data(), file->bytes.size(), &r, nullptr)) r = {};
        json::Writer w;
        w.BeginObject().Member(L"type", L"projectWeights").Member(L"seq", seq);
        rigedit::WriteWeights(w, r, m);
        w.EndObject();
        return std::wstring(w.text());
    });
}

void Host::Weighed() {
    if (!weighing_) return;
    for (const auto &[id, text] : weighing_->Take()) {
        if (text && view_) {
            view_->PostWebMessageAsJson(text->c_str());
            continue;
        }
        // Not worked out: answered as for a layer without bones, so that the page is not left waiting.
        json::Writer w;
        w.BeginObject().Member(L"type", L"projectWeights").Member(L"seq", (int)(uint32_t)id).Member(L"weights", L"").EndObject();
        Send(w);
    }
}

void Host::ProjectBones(const json::Value &m) {
    const std::wstring layer = m[L"layer"].Str();
    const bool other = layer != bonesOf_;
    bonesOf_ = layer;
    stage_.Joints(layer);
    if (!layer.empty()) {
        // Bones of another layer held still go on at once.
        if (heldOf_ != layer) heldPart_ = 1;
        heldOf_ = layer;
    }
    rest_ = m[L"rest"].Bool() && !layer.empty();
    shapeOf_ = layer.empty() ? std::wstring() : m[L"shape"].Str();
    alone_ = m[L"alone"].Bool() && !layer.empty();
    lidsAt_ = !layer.empty() && m[L"lids"].IsNumber() ? std::clamp(m[L"lids"].Num(), 0.0, 1.0) : -1;
    gazeAt_.reset();
    if (const json::Value &gaze = m[L"gaze"]; !layer.empty() && gaze.size() == 2) gazeAt_ = {std::clamp(gaze[0].Num(), 0.0, 1.0), std::clamp(gaze[1].Num(), 0.0, 1.0)};
    if (layer.empty()) rigPictures_ = {}, weighedRig_ = nullptr;
    if (!other || layer.empty() || rigJob_ || !projects_.open() || !projects_.now().animation) return;
    sg::Document d;
    const scenedraft::State &scene = projects_.now().animation->scene;
    const sg::Node *n = sg::Parse(scene.document, sg::Mode::Package, &d, nullptr) ? Find(d.nodes, layer) : nullptr;
    auto job = std::make_shared<RigJob>();
    if (!n || !NeedsOf(d, *n, *projects_.now().animation, &job->needs)) return;
    job->layer = layer;
    job->warm = true;
    StartRig(std::move(job));
}

scenedraft::StateRef Host::Uncovered(const scenedraft::StateRef &scene) {
    if (!alone_ || !scene || !projects_.now().animation) {
        uncovered_ = {};
        return scene;
    }
    const auto parts = projects_.now().animation->lids.find(bonesOf_);
    const std::wstring lids = parts == projects_.now().animation->lids.end() ? std::wstring() : parts->second.group;
    if (uncovered_.of != scene || uncovered_.layer != bonesOf_ || uncovered_.lids != lids) {
        auto bare = std::make_shared<scenedraft::State>(*scene);
        bare->document = rigedit::Uncovered(scene->document, bonesOf_, lids);
        uncovered_ = {scene, bonesOf_, lids, std::move(bare)};
    }
    return uncovered_.scene;
}

scenedraft::StateRef Host::StageScene() {
    const scenedraft::StateRef now = Uncovered(HeldForArea(HeardScene()));
    const double at = Now(), step = std::clamp((at - heldAt_) / kRestMs, 0.0, 0.25);
    heldAt_ = at;
    heldPart_ = std::clamp(heldPart_ + (rest_ ? -step : step), 0.0, 1.0);
    scenedraft::StateRef held = now;
    if (heldPart_ >= 1 || heldOf_.empty() || !now) {
        still_ = {};
    } else {
        if (still_.of != now || still_.layer != heldOf_ || still_.part != heldPart_) {
            auto scene = std::make_shared<scenedraft::State>(*now);
            scene->document = rigedit::Held(now->document, heldOf_, heldPart_ * heldPart_ * (3 - 2 * heldPart_));
            still_ = {now, heldOf_, heldPart_, std::move(scene)};
        }
        held = still_.scene;
    }
    // A stroke of a shape is shown with the rig it would make, until the project has that or another.
    if (sculpt_.of && sculpt_.of != projects_.now().animation) sculpt_ = {};
    const bool eyes = held && (lidsAt_ >= 0 || gazeAt_);
    const auto parts = eyes ? projects_.now().animation->lids.find(bonesOf_) : std::map<std::wstring, project::EyeParts>::const_iterator{};
    const bool made = eyes && parts != projects_.now().animation->lids.end(), lids = made && lidsAt_ >= 0;
    const auto gaze = made && !parts->second.iris.empty() ? gazeAt_ : std::nullopt;
    if (!held || (shapeOf_.empty() && !sculpt_.pixels && !lids && !gaze)) {
        shaped_ = {};
        return held;
    }
    if (shaped_.of != held || shaped_.layer != bonesOf_ || shaped_.shape != shapeOf_ || shaped_.live != sculpt_.name || shaped_.lids != (lids ? lidsAt_ : -1) || shaped_.gaze != gaze) {
        auto scene = std::make_shared<scenedraft::State>(*held);
        if (lids) {
            const project::EyeParts &p = parts->second;
            const wchar_t *const *shapes = p.whole() ? eyemaker::kOnFigure : eyemaker::kShapes;
            scene->document = rigedit::Weighed(scene->document, p.whole() ? std::vector<std::wstring>{bonesOf_} : std::vector<std::wstring>{p.skin, p.lashes},
                                               std::vector<std::wstring>(shapes, shapes + p.count), lidsAt_);
        }
        if (gaze) {
            scene->document = rigedit::Weighed(scene->document, {parts->second.iris}, {eyemaker::kLookAcross}, (*gaze)[0]);
            scene->document = rigedit::Weighed(scene->document, {parts->second.iris}, {eyemaker::kLookUp}, (*gaze)[1]);
        }
        if (sculpt_.pixels) scene->pixels[sculpt_.asset] = sculpt_.name;
        // Only a shape the rig has: one just taken away may still be asked for.
        if (!shapeOf_.empty() && !bonesOf_.empty()) {
            sg::Document d;
            const sg::Node *layer = sg::Parse(scene->document, sg::Mode::Package, &d, nullptr) ? Find(d.nodes, bonesOf_) : nullptr;
            const std::wstring *asset = layer ? layer->Find(L"rig") : nullptr;
            const auto file = asset ? scene->pixels.find(*asset) : scene->pixels.end();
            const auto rig = file == scene->pixels.end() ? nullptr : file->second == sculpt_.name ? std::shared_ptr<const rig::Rig>() : RigOf(file->second);
            const auto has = [&](const rig::Rig &r) { return std::any_of(r.shapes.begin(), r.shapes.end(), [&](const rig::Shape &s) { return s.id == shapeOf_; }); };
            rig::Rig live;
            const bool sculpted = file != scene->pixels.end() && file->second == sculpt_.name &&
                                  rig::Read(sculpt_.pixels->bytes.data(), sculpt_.pixels->bytes.size(), &live, nullptr);
            if ((rig && has(*rig)) || (sculpted && has(live))) scene->document = rigedit::Shown(scene->document, bonesOf_, shapeOf_);
        }
        shaped_ = {held, bonesOf_, shapeOf_, sculpt_.name, lids ? lidsAt_ : -1, gaze, std::move(scene)};
    }
    return shaped_.scene;
}

std::shared_ptr<const rig::Rig> Host::RigOf(const std::wstring &name) {
    if (rigRead_.first == name) return rigRead_.second;
    const scenedraft::PixelsRef file = projects_.open() ? projects_.folder()->Get(name) : nullptr;
    auto r = std::make_shared<rig::Rig>();
    if (!file || file->format != scenedraft::Format::Rig || !rig::Read(file->bytes.data(), file->bytes.size(), r.get(), nullptr)) r = nullptr;
    rigRead_ = {name, r};
    return r;
}

void Host::ProjectSculpt(const json::Value &m, int seq) {
    json::Writer w;
    w.BeginObject().Member(L"type", L"projectOffsets").Member(L"seq", seq);
    const std::vector<json::Value> &edits = m[L"edits"].Items();
    const auto answer = [&](const std::wstring &why) {
        w.Member(L"why", why).EndObject();
        Send(w);
    };
    if (edits.empty()) {
        sculpt_ = {};
        ShowStage();
        return answer(L"");
    }
    if (!projects_.open() || !projects_.now().animation) return answer(i18n::Tr("project.refused.gone"));
    sg::Document d;
    Needs needs;
    const sg::Node *layer = sg::Parse(projects_.now().animation->scene.document, sg::Mode::Package, &d, nullptr) ? Find(d.nodes, m[L"layer"].Str()) : nullptr;
    const std::shared_ptr<const rig::Rig> was = layer && NeedsOf(d, *layer, *projects_.now().animation, &needs) && !needs.rig.empty() ? RigOf(needs.rig) : nullptr;
    if (!was || !std::all_of(edits.begin(), edits.end(), [](const json::Value &e) { return rigedit::IsShapeEdit(e); })) return answer(i18n::Tr("project.refused.gone"));
    rig::Rig r = *was;
    rigedit::ShapesMade made;
    if (!rigedit::EditShapes(&r, edits, &made)) return answer(made.why);
    std::vector<uint8_t> bytes = rig::Write(r);
    if (bytes.empty()) return answer(i18n::Tr("project.refused.value"));
    // A name of its own each time, so that the stage takes it as another rig; no file has it.
    const int size = (int)bytes.size();
    sculpt_ = {projects_.now().animation, *layer->Find(L"rig"), Format(L"sculpt-%d", ++sculpts_),
               std::make_shared<scenedraft::Pixels>(scenedraft::Pixels{scenedraft::Format::Rig, size, 1, std::move(bytes)})};
    ShowStage();
    // Where the shape the stroke is of moves the vertices now, for the marks over the stage.
    const std::wstring shape = edits.front()[L"shape"].Str();
    w.Member(L"shape", shape).Key(L"moves").BeginArray();
    for (const rig::Shape &s : r.shapes)
        if (s.id == shape)
            for (const rig::Shape::Move &move : s.moves) w.Int(move.vertex).Int(move.x).Int(move.y);
    w.EndArray();
    answer(L"");
}

void Host::ProjectEyes(const json::Value &m, int seq) {
    json::Writer w;
    w.BeginObject().Member(L"type", L"projectEyes").Member(L"seq", seq);
    const auto answer = [&](const std::wstring &why) {
        w.Member(L"why", why).EndObject();
        Send(w);
    };
    std::wstring layer, picture;
    std::array<double, 4> box{};
    const bool irises = m[L"irises"].Bool();
    if (!irises && m[L"box"].size() != 4) return answer(i18n::Tr("project.refused.value"));
    for (size_t i = 0; i < 4 && !irises; ++i) box[i] = std::clamp(m[L"box"][i].Num(), 0.0, 1.0);
    if (!projects_.open() || !projects_.now().animation ||
        !sceneedit::PictureUnder(*projects_.now().animation, {m[L"layer"].Str()}, &layer, &picture) || picture.empty())
        return answer(i18n::Tr("project.refused.gone"));
    const scenedraft::PixelsRef pixels = projects_.folder()->Get(picture);
    if (!pixels) return answer(i18n::Tr("project.refused.gone"));
    const auto began = std::chrono::steady_clock::now();
    std::vector<project::Eye> eyes = irises ? sceneedit::EyesOf(*projects_.now().animation, m[L"layer"].Str()) : eyefinder::Find(*pixels, box);
    if (irises) FindIrises(*pixels, &eyes);
    ALOG(L"eyes: %zu found on %s in %lld ms", eyes.size(), layer.c_str(),
         (long long)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - began).count());
    w.Key(L"eyes").BeginArray();
    for (const project::Eye &eye : eyes) sceneedit::WriteEye(w, eye);
    w.EndArray();
    answer(L"");
}

}  // namespace app
