// The open project's scene on this window's stage (livestage.h): Host's members that draw it for the page
// and answer what the page asks about it.
//
// Its frames are asked for as an installed scene's are (scene/<project id>.bmp, media.tsx SceneFrames), and
// each says where the layers are in it: X-Scene-Layers (LiveStage::Places), and the moment of the scene it
// was drawn at, in seconds: X-Scene-Time; and what the renderer costs, for the line under the stage:
// X-Scene-Cost, the graphics card's milliseconds for its newest frame and the bytes of its memory it takes.
// The page sets that moment (t, editor/stageclock.ts); one held there
// is asked for as a single frame (motion=0). While a clip that follows an input is open on the timeline, or the curve of a
// value along one is worked on, `in` holds that at a value for the frame ("in=clock.day:0.5", "in=audio.bass:0.4"; a
// setting by "$id"), several of them several, and the scene has the real ones again without it. With `say`, the frame says
// what an input was in it, the sound's as it is followed at a smoothing ("say=audio.bass:0.5"): X-Scene-Input, its name and
// the number, or "-" where nothing is known of it.
//
// From the page:
//   projectHit {x, y}        what can be seen at a point of the frame shown, in fractions of it
//   projectTry {values}      the stage draws the scene with these values of its settings, by id, as if whoever uses the
//                            theme had set them, until the next; {} for its defaults
//   projectSolo {tracks}     the stage draws the scene with these additive tracks alone (sceneedit::Drawn), by their ids,
//                            until the next; none for the scene as it is
// To the page:
//   projectHit {x, y, seq, layers}   the ids of the layers there, the topmost first
//   projectStage {why}       the scene is not drawn as it is now, and why, for the person; empty once it is
//   projectTry {settings}    answers projectTry: the settings of the theme the project builds, as its page in the
//                            library shows them with those values (Library::WriteSceneSettings)
#include "host.h"

#include <algorithm>
#include <cmath>

#include "animelogon/i18n.h"
#include "animelogon/log.h"
#include "animelogon/text.h"

using namespace animelogon;

namespace app {

namespace {

// The page asks for a project's frames this often, in milliseconds: an edit is seen a frame or two later.
constexpr const wchar_t *kFrameStep = L"X-Scene-Step: 16";

// Whether a frame asked for with `query` is of the whole wall, as SharedFrame takes it: no height of its own is asked.
bool OfTheWall(const std::wstring &query) {
    for (size_t at = 0; at < query.size();) {
        size_t end = query.find(L'&', at);
        if (end == std::wstring::npos) end = query.size();
        if (query.compare(at, 2, L"h=") == 0) return wcstoul(query.c_str() + at + 2, nullptr, 10) == 0;
        at = end + 1;
    }
    return true;
}

// The inputs named in `query` by each `word` ("&in="), "name:value".
std::vector<std::pair<std::wstring, double>> InputsIn(const std::wstring &query, const wchar_t *word) {
    std::vector<std::pair<std::wstring, double>> out;
    const size_t length = wcslen(word);
    for (size_t at = query.find(word); at != std::wstring::npos; at = query.find(word, at + length)) {
        std::wstring text = query.substr(at + length, query.find(L'&', at + length) - at - length);
        // The page escapes the sign a setting's id begins with.
        if (text.compare(0, 3, L"%24") == 0) text.replace(0, 3, L"$");
        const size_t colon = text.find(L':');
        if (colon == std::wstring::npos || colon == 0) continue;
        const double value = wcstod(text.c_str() + colon + 1, nullptr);
        if (std::isfinite(value)) out.emplace_back(text.substr(0, colon), value);
    }
    return out;
}

}  // namespace

bool Host::ProjectAnimated(const std::wstring &theme) const { return projects_.open() && theme == projects_.id() && projects_.now().animation; }

void Host::ShowStage() {
    if (!ProjectAnimated(projects_.id())) StopStage();
    // One that was too much is told that it no longer is, for what is said of it.
    else if (stage_.Running() || stage_.TooMuch()) stage_.Show(StageScene(), StagePixels(), projects_.TooMuch());
    SayStage();
    ShowArea(false);
}

void Host::ShowProject() {
    ShowStage();
    if (!projects_.open() || library_.open() != projects_.id() || ProjectAnimated(projects_.id()) == previewAnimated_) return;
    RenderPreview();
    SendPreview(0);
}

scenedraft::Source Host::StagePixels() const {
    // The rig a stroke or a drag of a shape would make, which only the stage has until it is made (host_rig.cpp).
    return [folder = projects_.folder(), live = sculpt_.name, pixels = sculpt_.pixels](const std::wstring &name) {
        return !live.empty() && name == live ? pixels : folder->Get(name);
    };
}

void Host::StopStage() {
    stage_.Stop();
    stageValues_.clear();
    stageFrames_ = SceneEntry{};
    stageScene_ = nullptr;
    heard_ = {};
    still_ = {};
    stage_.Joints(bonesOf_);
}

void Host::SayStage() {
    bool own = false;
    const std::wstring problem = stage_.Problem(&own);
    const std::wstring why = problem.empty() ? L""
                             : projects_.TooMuch() ? i18n::Tr("project.refused.video_memory", {{L"n", std::to_wstring(scenedraft::kMaxVideoBytes >> 20)}})
                             : i18n::Tr(own ? "project.stage.refused" : "project.stage.stopped");
    if (why == stageSaid_) return;
    stageSaid_ = why;
    json::Writer w;
    w.BeginObject().Member(L"type", L"projectStage").Member(L"why", why).EndObject();
    Send(w);
}

scenedrag::Canvas Host::StageCanvas() {
    scenedrag::Canvas c;
    if (!projects_.open() || !projects_.now().animation) return c;
    // Of the stage's shape, which is all that counts: places on it come in fractions.
    c.width = previewW_;
    c.height = previewH_;
    if (previewW_ < 16 || previewH_ < 16) {
        UINT height = 0;
        Shape(projects_.id(), 1920, &height);
        c.width = 1920;
        c.height = height;
    }
    const theme::Theme t = library_.Edited(projects_.id());
    // The stage is of the wall's shape when spanning (Shape), as ProjectFrame draws it.
    c.framing = {t.fit, t.focus, WallAreas()};
    // Read from the folder when a drag wants to know, and once.
    c.own = [folder = projects_.folder(), scene = projects_.now().animation, sizes = std::make_shared<std::map<std::wstring, scenegraph::Size>>()](const scenegraph::Placed &p) {
        const auto [it, unknown] = sizes->try_emplace(p.source);
        const auto named = scene->scene.pixels.find(p.source);
        int width = 0, height = 0;
        if (unknown && named != scene->scene.pixels.end() && folder->SizeOf(named->second, &width, &height)) it->second = {(double)width, (double)height};
        return it->second;
    };
    c.rig = [this, scene = projects_.now().animation, rigs = std::make_shared<std::map<std::wstring, std::shared_ptr<const rig::Rig>>>()](const std::wstring &asset) {
        const auto [it, unknown] = rigs->try_emplace(asset);
        const auto named = scene->scene.pixels.find(asset);
        if (unknown && named != scene->scene.pixels.end()) it->second = RigOf(named->second);
        return it->second;
    };
    c.reaches = [this, folder = projects_.folder(), scene = projects_.now().animation](const scenegraph::Placed &p) {
        return stage_.EdgesOf(p, scene->scene.pixels, [folder](const std::wstring &name) { return folder->Get(name); });
    };
    // In fractions of the stage's frame, and here in those of this canvas.
    c.still = [this, frame = scenegraph::Affine::Scale(c.width, c.height)](const std::wstring &layer) { return frame * stage_.Still(layer) * frame.Inverse(); };
    return c;
}

void Host::SceneSound(SceneEntry *entry, double time, bool sample, scenegraph::Inputs *data) {
    // Two beats a second, the bass on each and the treble twice as often, as loud as the sound the previews of
    // spectra show (spectrum::Sample).
    static const std::array<double, 4> loud = [] {
        spectrum::Sound s;
        spectrum::Frame f = spectrum::Sample();
        for (int i = 0; i < 120; ++i) {
            f.seconds = i / 60.0;
            s.Follow(f);
        }
        return s.Levels();
    }();
    const auto beat = [&](double rate, double late) { return 0.12 + 0.88 * std::exp(-3.0 * (time * rate + late - std::floor(time * rate + late))); };
    const spectrum::Sound::Measures beats{loud[0] * beat(2, 0), loud[1] * beat(2, 0), loud[2] * beat(2, 0.5), loud[3] * beat(4, 0.25)};
    entry->sound.Follow(live_.Heard(), sample ? &beats : nullptr);
    data->audio = entry->sound.Levels();
    data->audioSmoothed = entry->sound.Smoothed();
}

bool Host::ProjectFrame(UINT width, UINT height, const std::wstring &query, double time, bool motion, std::vector<uint8_t> *bytes,
                        std::wstring *headers, size_t *pictureBytes) {
    *pictureBytes = 0;
    SceneEntry &entry = stageFrames_;
    entry.used = GetTickCount64();
    entry.still = !motion;
    scene::Inputs inputs;
    if (!SceneInputs(projects_.id(), time, &entry, &inputs)) {
        *headers = kSameFrame;
        return true;
    }
    // A stage of the whole wall holds what the scene places by the display on its displays.
    if (OfTheWall(query)) inputs.framing.displays = WallAreas();
    inputs.values = stageValues_;
    std::map<std::wstring, double> held;
    for (const auto &[name, at] : InputsIn(query, L"&in="))
        if (name[0] == L'$') inputs.values[name.substr(1)] = Format(L"%.6g", at);
        else held[name] = at;
    stage_.Hold(std::move(held));
    if (stageScene_ != projects_.now().animation) {
        stageScene_ = projects_.now().animation;
        scenegraph::Document document;
        entry.hears = scenegraph::Parse(stageScene_->scene.document, scenegraph::Mode::Package, &document, nullptr) && scenegraph::ReadsSound(document);
    }
    if (entry.hears && motion) SceneSound(&entry, time, query.find(L"&sample=1") != std::wstring::npos, &inputs.data);
    stage_.Show(StageScene(), StagePixels(), projects_.TooMuch());
    bool fresh = false;
    const std::shared_ptr<const plugin::Layers> f = stage_.Frame((int)width, (int)height, inputs, motion, library_.settings().render.quality, &fresh);
    SayStage();
    // Until the first frame the page shows the theme's still, which is the picture the scene was made from;
    // after it, the last one there was.
    if (!f || (!fresh && entry.sent && (motion || !f->current))) {
        *headers = kSameFrame;
        return true;
    }
    entry.sent = true;
    if (!SharedFrame(projects_.id(), query, f, false, &entry, headers)) {
        *bytes = WholeBitmap(*f);
        *pictureBytes = bytes->size();
    }
    const auto add = [&](const std::wstring &header) { *headers += (headers->empty() ? L"" : L"\r\n") + header; };
    add(L"X-Scene-Layers: " + stage_.Places());
    add(Format(L"X-Scene-Time: %.6f", stage_.DrawnAt()));
    add(Format(L"X-Scene-Cost: %.3f %llu", stage_.Milliseconds(), (unsigned long long)stage_.VideoMemory()));
    for (const auto &[name, smoothing] : InputsIn(query, L"&say=")) {
        const std::optional<double> input = stage_.InputDrawn(name, smoothing);
        add(L"X-Scene-Input: " + name + (input ? Format(L" %.5f", *input) : std::wstring(L" -")));
        break;
    }
    add(kFrameStep);
    // A single picture drawn before the change it was asked for after: the next is on its way.
    if (!motion && !f->current) add(kMoreFrames);
    return true;
}

const std::vector<uint8_t> &Host::ProjectThumb(const std::wstring &pixels) {
    static const std::vector<uint8_t> none;
    if (!projects_.open()) return none;
    if (const auto it = thumbs_.find(pixels); it != thumbs_.end()) return it->second;
    const scenedraft::PixelsRef p = projects_.folder()->Get(pixels);
    if (!p || !scenedraft::Valid(*p) || p->format == scenedraft::Format::Rig) return none;
    constexpr int kSide = 96, kSamples = 6;
    const double by = std::min(1.0, (double)kSide / std::max(p->width, p->height));
    Picture out;
    out.width = (UINT)std::max(1, (int)std::lround(p->width * by));
    out.height = (UINT)std::max(1, (int)std::lround(p->height * by));
    out.bgra.resize((size_t)out.width * out.height * 4);
    const bool mask = p->format == scenedraft::Format::Mask;
    for (UINT y = 0; y < out.height; ++y)
        for (UINT x = 0; x < out.width; ++x) {
            // The middles of as many parts of what the pixel covers, which are enough of a large picture.
            unsigned sum[4] = {};
            for (int j = 0; j < kSamples; ++j)
                for (int i = 0; i < kSamples; ++i) {
                    const int u = (int)((x + (i + 0.5) / kSamples) * p->width / out.width), v = (int)((y + (j + 0.5) / kSamples) * p->height / out.height);
                    const uint8_t *from = &p->bytes[((size_t)v * p->width + u) * (mask ? 1 : 4)];
                    const unsigned a = mask ? 255 : from[3];
                    for (int c = 0; c < 3; ++c) sum[c] += from[mask ? 0 : c] * a / 255;
                    sum[3] += a;
                }
            for (int c = 0; c < 4; ++c) out.bgra[((size_t)y * out.width + x) * 4 + c] = (uint8_t)(sum[c] / (kSamples * kSamples));
        }
    if (thumbs_.size() > 256) thumbs_.clear();
    return thumbs_[pixels] = Png(out);
}

void Host::ProjectTry(const json::Value &m) {
    stageValues_.clear();
    for (const auto &[id, value] : m[L"values"].Members())
        if (value.IsString()) stageValues_[id] = value.Str();
        else if (value.IsNumber()) stageValues_[id] = Format(L"%.6g", value.Num());
    json::Writer w;
    w.BeginObject().Member(L"type", L"projectTry");
    scenegraph::Document d;
    if (projects_.open() && projects_.now().animation &&
        scenegraph::Parse(projectbuild::BuiltScene(*projects_.folder(), *projects_.now().animation).document, scenegraph::Mode::Package, &d, nullptr))
        library_.WriteSceneSettings(w, d, scenegraph::Changed(d, stageValues_));
    else
        w.Key(L"settings").BeginArray().EndArray();
    w.EndObject();
    Send(w);
}

scenedraft::StateRef Host::HeardScene() {
    const project::AnimationRef &now = projects_.now().animation;
    if (!now || (now->muted.empty() && solo_.empty())) return project::SceneOf(now);
    if (heard_.of != now || heard_.solo != solo_) heard_ = {now, solo_, sceneedit::Drawn(now, solo_)};
    return heard_.scene;
}

void Host::ProjectSolo(const json::Value &m) {
    solo_.clear();
    for (const json::Value &id : m[L"tracks"].Items()) solo_.insert(id.Str());
}

void Host::ProjectHit(const json::Value &m, int seq) {
    json::Writer w;
    w.BeginObject().Member(L"type", L"projectHit").Member(L"seq", seq).Member(L"x", m[L"x"].Num()).Member(L"y", m[L"y"].Num());
    w.Key(L"layers").BeginArray();
    for (const std::wstring &id : stage_.Under(m[L"x"].Num(-1), m[L"y"].Num(-1))) w.String(id);
    w.EndArray().EndObject();
    Send(w);
}

}  // namespace app
