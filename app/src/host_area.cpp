// The areas of the open project's picture as the person makes them (animelogon/paint.h): Host's members that paint
// and pick them, and cut a layer out along one. An area is a mask, of a layer or of one of its effects, or what is
// being chosen of a layer's picture to be cut out (sceneedit::AreaId).
//
// A stroke is painted here, on the window's thread, as its points come: some milliseconds each time. Reading a
// picture, picking, changing a whole area and cutting out go beside it, one at a time; whatever else is asked of
// the project waits for that first (OnProjectMessage), so that the steps are in the order things were done in.
//
// From the page; places and lengths are parts of the picture, 0 to 1 across and down, lengths of its longer side:
//   projectArea {on, chosen}     the area worked on from now on, or an empty `on`: its picture is made ready, and
//                                what it is moves only by its effects meanwhile (Still)
//   projectBrush {on, chosen, points, begins, radius, softness, strength, keep, erase, width, height, gesture, live}
//                                points of a stroke, x, y and pressure of each. Without `live` it is over, which
//                                is one step. `width` and `height`: what an area that is not there yet gets
//   projectPick {on, chosen, x, y, inside} or {on, chosen, box}
//   projectShape {on, chosen, how, by, width, height}   a change to the whole area: clear, invert, grow, shrink,
//                                feather, holes, specks
//   projectCut {layer, fill}     what is chosen of a layer becomes a layer; `made` is its id. `fill`: the picture
//                                behind it is filled
// Each but the first is answered by projectAnswer. To the page:
//   projectArea {on, chosen, width, height, part, empty}   the area is another within `part`, [left, top, right,
//                                bottom] in its pixels, whose bytes are at area.bin (AreaBytes); no width when
//                                there is none
#include "host.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cwchar>
#include <functional>
#include <set>

#include "animelogon/i18n.h"
#include "animelogon/log.h"
#include "animelogon/scenegraph.h"
#include "animelogon/text.h"
#include "animelogon/xml.h"

using namespace animelogon;
using scenedraft::PixelsRef;

namespace app {

namespace {

double Now() { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

sceneedit::AreaId IdOf(const json::Value &m) { return {m[L"on"].Str(), m[L"chosen"].Bool(), m[L"mesh"].Str()}; }
int SideOf(const json::Value &v) { return (int)std::clamp(v.Num(), 0.0, (double)scenedraft::kMaxSide); }
double PartOf(const json::Value &v, double fallback = 0) { return std::clamp(v.Num(fallback), 0.0, 1.0); }

scenedraft::Pixels Flat(int width, int height, uint8_t value) {
    return {scenedraft::Format::Mask, width, height, std::vector<uint8_t>((size_t)width * height, value)};
}
bool Nothing(const scenedraft::Pixels &p) {
    return std::all_of(p.bytes.begin(), p.bytes.end(), [](uint8_t v) { return v == 0; });
}

// The scene with what carries the layer `id` about taken out of it: the camera's motions, its own and those of the
// groups it is in, and its bones and shapes. Its effects go on.
std::string Still(const std::string &document, const std::wstring &id) {
    scenegraph::Document d;
    if (!scenegraph::Parse(document, scenegraph::Mode::Package, &d, nullptr)) return document;
    static const std::set<std::wstring> kPlace{L"x", L"y", L"scale", L"scale-x", L"scale-y", L"rotation", L"width", L"height"};
    const auto still = [](xml::Element *e) {
        auto &list = e->children;
        list.erase(std::remove_if(list.begin(), list.end(), [](const xml::Element &c) {
            const std::wstring *p = c.Find(L"property");
            return c.name == L"bone" || c.name == L"shape" || (p && kPlace.count(*p));
        }), list.end());
        auto &attributes = e->attributes;
        attributes.erase(std::remove_if(attributes.begin(), attributes.end(), [](const auto &a) { return a.first == L"rig"; }), attributes.end());
    };
    const std::function<bool(xml::Element *)> way = [&](xml::Element *e) {
        const std::wstring *own = e->Find(L"id");
        bool on = own && *own == id && e->name != L"effect";
        for (xml::Element &c : e->children) on = on || ((c.name == L"group" || c.name == L"layer" || c.name == L"fill" || c.name == L"particles") && way(&c));
        if (on) still(e);
        return on;
    };
    for (xml::Element &c : d.xml.children)
        if (c.name == L"camera") still(&c);
    way(&d.xml);
    // A rig nothing is bent by any more may stay among the assets.
    const std::string out = xml::Write(d.xml);
    return scenegraph::Parse(out, scenegraph::Mode::Package, &d, nullptr) ? out : document;
}

}  // namespace

// What a job is made from and what came of it; the thread has all of it until it says it is done.
struct Host::AreaJob {
    enum class Kind { Ready, Pick, Shape, Cut } kind = Kind::Ready;
    sceneedit::AreaId id;
    std::wstring picture, area, own;  // names of pixels: the layer's picture, the area as it is, the layer's mask
    int width = 0, height = 0;        // of an area that is not there yet
    project::Clicks clicks;
    double box[4] = {};               // left, top, right, bottom of what is picked in it; all 0 for a click
    std::wstring how;
    double by = 0;
    bool fill = true;
    int gesture = 0, seq = 0;

    PixelsRef pixels;
    paint::GuideRef guide;
    std::wstring guideFor;
    scenedraft::Pixels made;
    sceneedit::CutPart cut;
    bool ok = false, disk = false;
    std::thread thread;
};

void Host::StartArea(std::shared_ptr<AreaJob> job) {
    AreaJob *j = job.get();
    j->pixels = areaPicture_;
    j->guide = areaGuide_;
    j->guideFor = areaGuideFor_;
    areaJob_ = std::move(job);
    j->thread = std::thread([window = hwnd_, number = ++areaNumber_, j, folder = projects_.folder(), had = areaPictureName_] {
        const double began = Now();
        const auto get = [&](const std::wstring &name) { return name.empty() ? nullptr : folder->Get(name); };
        if (had != j->picture) j->pixels = get(j->picture);
        const PixelsRef area = get(j->area);
        const int w = area ? area->width : j->pixels ? j->pixels->width : j->width, h = area ? area->height : j->pixels ? j->pixels->height : j->height;
        const std::wstring key = Format(L"%s %d %d", j->picture.c_str(), w, h);
        if (j->kind != AreaJob::Kind::Cut && j->guideFor != key) {
            j->guide = j->pixels ? paint::MakeGuide(j->pixels, w, h) : nullptr;
            j->guideFor = key;
        }
        const double ready = Now();
        if (j->kind == AreaJob::Kind::Pick && j->guide) {
            j->made = area ? *area : Flat(w, h, 0);
            const double *b = j->box;
            if (b[2] > b[0]) {
                scenedraft::Pixels picked = Flat(w, h, 0);
                j->ok = paint::Pick(*j->guide, {{}, {(LONG)std::floor(b[0] * w), (LONG)std::floor(b[1] * h), (LONG)std::ceil(b[2] * w), (LONG)std::ceil(b[3] * h)}}, &picked) &&
                        paint::Join(picked, paint::Joining::Add, &j->made);
            } else {
                std::vector<paint::Click> clicks;
                for (const project::Clicks::Click &c : j->clicks.clicks) clicks.push_back({c.x * w, c.y * h, c.inside});
                j->ok = paint::PickMore(*j->guide, clicks, &j->made);
            }
        } else if (j->kind == AreaJob::Kind::Shape && w > 0 && h > 0) {
            j->made = area ? *area : Flat(w, h, 0);
            const double by = j->by * std::max(w, h);
            // A hole is filled because it was asked for: also a large one. What lies beside the area is crumbs.
            const size_t hole = (size_t)(0.02 * w * h), least = (size_t)(0.002 * w * h);
            j->ok = true;
            if (j->how == L"clear") j->made = Flat(w, h, 0);
            else if (j->how == L"invert") paint::Invert(&j->made);
            else if (j->how == L"grow") paint::Grow(&j->made, by);
            else if (j->how == L"shrink") paint::Shrink(&j->made, by);
            else if (j->how == L"feather") paint::Feather(&j->made, by);
            else if (j->how == L"holes") paint::FillHoles(&j->made, hole);
            else if (j->how == L"specks") paint::RemoveSpecks(&j->made, least);
            else j->ok = false;
        } else if (j->kind == AreaJob::Kind::Cut && j->pixels && area) {
            // What the layer does not show of its picture is not cut out of it either.
            scenedraft::Pixels seen = *area;
            if (const PixelsRef own = get(j->own))
                for (int y = 0; y < h; ++y)
                    for (int x = 0; x < w; ++x) {
                        uint8_t &v = seen.bytes[(size_t)y * w + x];
                        v = (uint8_t)((v * own->bytes[(size_t)((long long)y * own->height / h) * own->width + (size_t)((long long)x * own->width / w)] + 127) / 255);
                    }
            // A few stray pixels would make the layer as large as the way to them.
            paint::RemoveSpecks(&seen, (size_t)w * h / 20000);
            paint::CutOut out;
            if (paint::Cut(*j->pixels, seen, {}, &out)) {
                j->cut.front = folder->Put(out.layer);
                if (j->fill) j->cut.behind = folder->Put(out.behind);
                j->cut.part = out.area;
                j->cut.width = j->pixels->width;
                j->cut.height = j->pixels->height;
                j->ok = !j->cut.front.empty() && (!j->fill || !j->cut.behind.empty());
                j->disk = !j->ok;
            }
        }
        if (j->kind != AreaJob::Kind::Ready) ALOG(L"project: an area %s in %.0f ms, and %.0f ms to read its picture", j->kind == AreaJob::Kind::Cut ? L"cut out" : L"changed", Now() - ready, ready - began);
        PostMessageW(window, kAreaDone, number, 0);
    });
}

bool Host::AreaJobFor(const sceneedit::AreaId &id, AreaJob *job) const {
    if (!projects_.open() || !projects_.now().animation) return false;
    const project::Animation &now = *projects_.now().animation;
    std::wstring layer;
    job->id = id;
    if (!sceneedit::PictureUnder(now, id, &layer, &job->picture)) return false;
    job->area = sceneedit::AreaPixels(now, id);
    if (id.chosen) job->own = sceneedit::AreaPixels(now, {layer, false});
    return true;
}

void Host::FinishArea() {
    if (!areaJob_) return;
    const std::shared_ptr<AreaJob> job = std::move(areaJob_);
    job->thread.join();
    // Kept while the tool is in use: read anew a large picture takes longer than anything done with it.
    if (!areaOf_.on.empty()) {
        areaPicture_ = job->pixels;
        areaPictureName_ = job->picture;
        areaGuide_ = job->guide;
        areaGuideFor_ = job->guideFor;
    }
    if (job->kind == AreaJob::Kind::Ready) return;
    std::vector<std::wstring> made;
    std::wstring why;
    bool ok = job->ok;
    projects_.Gesture(job->gesture);
    if (!ok) why = i18n::Tr(job->disk ? "project.refused.disk" : "project.refused.area");
    else if (job->kind == AreaJob::Kind::Cut) ok = projects_.CutOut(library_, job->cut, StageCanvas(), &made, &why);
    else ok = projects_.SetArea(library_, job->id, (job->id.chosen || !job->id.mesh.empty()) && Nothing(job->made) ? nullptr : &job->made, job->clicks, &why);
    ProjectEdited(job->kind == AreaJob::Kind::Cut ? L"projectCut" : job->kind == AreaJob::Kind::Pick ? L"projectPick" : L"projectShape", ok, false, job->seq, made, why);
}

void Host::ProjectArea(const json::Value &m) {
    areaOf_ = IdOf(m);
    std::wstring picture;
    areaLayer_.clear();
    if (projects_.open() && projects_.now().animation) sceneedit::PictureUnder(*projects_.now().animation, areaOf_, &areaLayer_, &picture);
    if (areaLayer_.empty()) areaOf_ = {};
    areaShown_ = nullptr;
    areaShownName_.clear();
    ShowArea(true);
    ShowStage();
    if (areaOf_.on.empty()) {
        areaPicture_ = nullptr;
        areaPictureName_.clear();
        areaGuide_ = nullptr;
        areaGuideFor_.clear();
        return;
    }
    auto job = std::make_shared<AreaJob>();
    job->width = SideOf(m[L"width"]);
    job->height = SideOf(m[L"height"]);
    if (AreaJobFor(areaOf_, job.get())) StartArea(std::move(job));
}

void Host::SendArea(const RECT &part, bool empty) {
    json::Writer w;
    w.BeginObject().Member(L"type", L"projectArea").Member(L"on", areaOf_.on).Member(L"chosen", areaOf_.chosen).Member(L"mesh", areaOf_.mesh);
    w.Member(L"width", areaShown_ ? areaShown_->width : 0).Member(L"height", areaShown_ ? areaShown_->height : 0);
    w.Key(L"part").BeginArray().Int(part.left).Int(part.top).Int(part.right).Int(part.bottom).EndArray();
    w.Member(L"empty", empty).EndObject();
    Send(w);
}

void Host::ShowArea(bool whole) {
    if (brush_.stroke || (areaOf_.on.empty() && !whole)) return;
    const bool there = !areaOf_.on.empty() && projects_.open() && projects_.now().animation;
    const std::wstring name = there ? sceneedit::AreaPixels(*projects_.now().animation, areaOf_) : std::wstring();
    if (name == areaShownName_ && !whole) return;
    const PixelsRef was = areaShown_, now = name.empty() ? nullptr : projects_.folder()->Get(name);
    areaShown_ = now && now->format == scenedraft::Format::Mask ? now : nullptr;
    areaShownName_ = name;
    if (!areaShown_) return SendArea({}, true);
    RECT part{0, 0, now->width, now->height};
    if (was && !whole && was->width == now->width && was->height == now->height) part = paint::Changed(*was, *now);
    SendArea(part, Nothing(*now));
}

std::vector<uint8_t> Host::AreaBytes(const std::wstring &query) const {
    long r[4] = {};
    if (!areaShown_ || swscanf_s(query.c_str(), L"%ld,%ld,%ld,%ld", &r[0], &r[1], &r[2], &r[3]) != 4) return {};
    const long left = std::max(0L, r[0]), top = std::max(0L, r[1]), right = std::min((long)areaShown_->width, r[2]), bottom = std::min((long)areaShown_->height, r[3]);
    std::vector<uint8_t> out;
    if (left >= right || top >= bottom) return out;
    out.reserve((size_t)(right - left) * (bottom - top));
    for (long y = top; y < bottom; ++y) {
        const uint8_t *row = &areaShown_->bytes[(size_t)y * areaShown_->width];
        out.insert(out.end(), row + left, row + right);
    }
    return out;
}

void Host::EndBrush() {
    if (!brush_.stroke) return;
    if (projects_.Strokes(brush_.pixels.get())) BrushTouched(brush_.stroke->End());
    brush_ = {};
}

void Host::BrushTouched(const RECT &part) {
    if (part.left >= part.right || part.top >= part.bottom) return;
    if (!brush_.mask.empty()) stage_.Paint(brush_.mask, brush_.pixels, part);
    if (areaOf_ == brush_.id) SendArea(part, false);
}

void Host::ProjectBrush(const json::Value &m, int seq) {
    const sceneedit::AreaId id = IdOf(m);
    const int gesture = (int)m[L"gesture"].Num();
    const bool live = m[L"live"].Bool();
    std::wstring why;
    if (m[L"begins"].Bool()) {
        EndBrush();
        paint::Brush b;
        b.softness = PartOf(m[L"softness"], 0.5);
        b.strength = PartOf(m[L"strength"], 1);
        b.keep = PartOf(m[L"keep"]);
        b.erase = m[L"erase"].Bool();
        AreaJob under;
        if (!AreaJobFor(id, &under)) return AnswerProject(L"projectBrush", seq, false, i18n::Tr("project.refused.gone"), {});
        std::wstring mask;
        const std::shared_ptr<scenedraft::Pixels> pixels = projects_.BeginStroke(library_, id, SideOf(m[L"width"]), SideOf(m[L"height"]), b.erase, &mask, &why);
        if (!pixels) return ProjectEdited(L"projectBrush", false, true, seq, {}, why);
        b.radius = std::clamp(PartOf(m[L"radius"]) * std::max(pixels->width, pixels->height), 0.5, 2048.0);
        // Ready since the tool was taken, nearly always.
        paint::GuideRef guide;
        if (const std::wstring key = Format(L"%s %d %d", under.picture.c_str(), pixels->width, pixels->height); b.keep > 0 && !under.picture.empty()) {
            if (areaGuideFor_ != key) {
                if (areaPictureName_ != under.picture) areaPicture_ = projects_.folder()->Get(under.picture);
                areaPictureName_ = under.picture;
                areaGuide_ = areaPicture_ ? paint::MakeGuide(areaPicture_, pixels->width, pixels->height) : nullptr;
                areaGuideFor_ = key;
            }
            guide = areaGuide_;
        }
        // A mask it has just been given is shown before it is painted on.
        ShowStage();
        brush_ = {id, gesture, mask, pixels, nullptr};
        const bool first = !areaShown_ || areaShown_->width != pixels->width || areaShown_->height != pixels->height;
        areaShown_ = pixels;
        if (areaOf_ == id && first) SendArea({0, 0, pixels->width, pixels->height}, false);
        brush_.stroke = std::make_unique<paint::Stroke>(pixels.get(), b, guide);
    }
    // One that something else has ended meanwhile is over.
    if (!brush_.stroke || brush_.gesture != gesture || !projects_.Strokes(brush_.pixels.get())) {
        brush_ = {};
        return AnswerProject(L"projectBrush", seq, true, L"", {});
    }
    std::vector<paint::Point> points;
    const std::vector<json::Value> &said = m[L"points"].Items();
    const double w = brush_.pixels->width, h = brush_.pixels->height;
    for (size_t i = 0; i + 2 < said.size(); i += 3)
        points.push_back({std::clamp(said[i].Num(), -1.0, 2.0) * w, std::clamp(said[i + 1].Num(), -1.0, 2.0) * h, PartOf(said[i + 2], 1)});
    BrushTouched(brush_.stroke->Add(points.data(), points.size()));
    if (live) return AnswerProject(L"projectBrush", seq, true, L"", {});
    EndBrush();
    const bool ok = projects_.EndStroke();
    if (!ok) {
        why = i18n::Tr("project.refused.disk");
        stage_.TakeBack();
    } else {
        // The page has all of it already.
        areaShownName_ = projects_.now().animation ? sceneedit::AreaPixels(*projects_.now().animation, id) : std::wstring();
        if (m[L"erase"].Bool() && areaOf_ == id && areaShown_ && Nothing(*areaShown_)) SendArea({}, true);
    }
    ProjectEdited(L"projectBrush", ok, false, seq, {}, why);
}

void Host::ProjectPick(const json::Value &m, int seq) {
    auto job = std::make_shared<AreaJob>();
    const auto refuse = [&](const char *key) { AnswerProject(L"projectPick", seq, false, i18n::Tr(key), {}); };
    if (!projects_.EndStroke()) return refuse("project.refused.disk");
    if (!AreaJobFor(IdOf(m), job.get()) || job->picture.empty()) return refuse("project.refused.gone");
    const bool box = m[L"box"].size() == 4, inside = m[L"inside"].Bool(true);
    job->kind = AreaJob::Kind::Pick;
    job->gesture = (int)m[L"gesture"].Num();
    job->seq = seq;
    const project::Clicks &was = projects_.now().animation->clicks;
    if (was.on == job->id.on && was.chosen == job->id.chosen && was.after == job->area) job->clicks = was;
    else job->clicks = {job->id.on, job->id.chosen, L"", {}};
    if (box) {
        double b[4];
        for (size_t i = 0; i < 4; ++i) b[i] = PartOf(m[L"box"][i]);
        for (size_t i = 0; i < 2; ++i) job->box[i] = std::min(b[i], b[i + 2]), job->box[i + 2] = std::max(b[i], b[i + 2]);
        if (job->box[2] - job->box[0] < 0.002 || job->box[3] - job->box[1] < 0.002) return refuse("project.refused.value");
    } else {
        job->clicks.clicks.push_back({PartOf(m[L"x"]), PartOf(m[L"y"]), inside});
    }
    StartArea(std::move(job));
}

void Host::ProjectShape(const json::Value &m, int seq) {
    auto job = std::make_shared<AreaJob>();
    const auto refuse = [&](const char *key) { AnswerProject(L"projectShape", seq, false, i18n::Tr(key), {}); };
    if (!projects_.EndStroke()) return refuse("project.refused.disk");
    if (!AreaJobFor(IdOf(m), job.get())) return refuse("project.refused.gone");
    job->kind = AreaJob::Kind::Shape;
    job->how = m[L"how"].Str();
    job->by = std::clamp(m[L"by"].Num(), 0.0, 0.1);
    job->width = SideOf(m[L"width"]);
    job->height = SideOf(m[L"height"]);
    job->gesture = (int)m[L"gesture"].Num();
    job->seq = seq;
    StartArea(std::move(job));
}

void Host::ProjectCut(const json::Value &m, int seq) {
    auto job = std::make_shared<AreaJob>();
    const auto refuse = [&](const char *key) { AnswerProject(L"projectCut", seq, false, i18n::Tr(key), {}); };
    if (!projects_.EndStroke()) return refuse("project.refused.disk");
    if (!AreaJobFor({m[L"layer"].Str(), true}, job.get()) || job->area.empty()) return refuse("project.refused.area");
    job->kind = AreaJob::Kind::Cut;
    job->cut.layer = job->id.on;
    job->fill = m[L"fill"].Bool(true);
    job->gesture = (int)m[L"gesture"].Num();
    job->seq = seq;
    StartArea(std::move(job));
}

scenedraft::StateRef Host::HeldForArea(const scenedraft::StateRef &scene) {
    if (areaLayer_.empty() || !scene) return scene;
    if (areaStill_.of != scene || areaStill_.layer != areaLayer_) {
        auto still = std::make_shared<scenedraft::State>(*scene);
        still->document = Still(scene->document, areaLayer_);
        areaStill_ = {scene, areaLayer_, std::move(still)};
    }
    return areaStill_.scene;
}

void Host::StopArea() {
    EndBrush();
    FinishArea();
    areaOf_ = {};
    areaLayer_.clear();
    areaShown_ = nullptr;
    areaShownName_.clear();
    areaPicture_ = nullptr;
    areaPictureName_.clear();
    areaGuide_ = nullptr;
    areaGuideFor_.clear();
    areaStill_ = {};
}

}  // namespace app
