// The open project's scene on this window's stage (livestage.h): Host's members that draw it for the page
// and answer what the page asks about it.
//
// Its frames are asked for as an installed scene's are (scene/<project id>.bmp, media.tsx SceneFrames), and
// each says where the layers are in it: X-Scene-Layers (LiveStage::Places).
//
// From the page:
//   projectHit {x, y}        what can be seen at a point of the frame shown, in fractions of it
//   projectPaint {mask, left, top, width, height, bytes, gesture, live}
//                            one byte a pixel, as base64, into part of a mask: shown at once; without `live`
//                            the stroke is over, which is one step. Without `bytes` it only ends.
// To the page:
//   projectHit {x, y, seq, layers}   the ids of the layers there, the topmost first
//   projectStage {why}       the scene is not drawn as it is now, and why, for the person; empty once it is
#include "host.h"

#include <wincrypt.h>

#include <algorithm>
#include <cmath>

#include "animelogon/bitmap.h"
#include "animelogon/i18n.h"
#include "animelogon/log.h"
#include "animelogon/text.h"

using namespace animelogon;

namespace app {

namespace {

// The page asks for a project's frames this often, in milliseconds: an edit is seen a frame or two later.
constexpr const wchar_t *kFrameStep = L"X-Scene-Step: 16";

bool Decode(const std::wstring &text, std::vector<uint8_t> *out) {
    DWORD size = 0;
    if (text.empty() || text.size() > 100u * 1024 * 1024 ||
        !CryptStringToBinaryW(text.c_str(), (DWORD)text.size(), CRYPT_STRING_BASE64, nullptr, &size, nullptr, nullptr))
        return false;
    out->resize(size);
    return CryptStringToBinaryW(text.c_str(), (DWORD)text.size(), CRYPT_STRING_BASE64, out->data(), &size, nullptr, nullptr) != FALSE;
}

}  // namespace

bool Host::ProjectAnimated(const std::wstring &theme) const { return projects_.open() && theme == projects_.id() && projects_.now().animation; }

void Host::ShowStage() {
    if (!ProjectAnimated(projects_.id())) StopStage();
    else if (stage_.Running()) stage_.Show(project::SceneOf(projects_.now().animation), StagePixels());
    SayStage();
}

void Host::ShowProject() {
    ShowStage();
    if (!projects_.open() || library_.open() != projects_.id() || ProjectAnimated(projects_.id()) == previewAnimated_) return;
    RenderPreview();
    SendPreview(0);
}

scenedraft::Source Host::StagePixels() const {
    return [folder = projects_.folder()](const std::wstring &name) { return folder->Get(name); };
}

void Host::StopStage() {
    stage_.Stop();
    stageFrames_ = SceneEntry{};
}

void Host::SayStage() {
    bool own = false;
    const std::wstring problem = stage_.Problem(&own);
    const std::wstring why = problem.empty() ? L"" : i18n::Tr(own ? "project.stage.refused" : "project.stage.stopped");
    if (why == stageSaid_) return;
    stageSaid_ = why;
    json::Writer w;
    w.BeginObject().Member(L"type", L"projectStage").Member(L"why", why).EndObject();
    Send(w);
}

scenedrag::Canvas Host::StageCanvas() const {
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
    c.framing = {t.fit, t.focus};
    // Read from the folder when a drag wants to know, and once.
    c.own = [folder = projects_.folder(), scene = projects_.now().animation, sizes = std::make_shared<std::map<std::wstring, scenegraph::Size>>()](const scenegraph::Placed &p) {
        const auto [it, unknown] = sizes->try_emplace(p.source);
        const auto named = scene->scene.pixels.find(p.source);
        int width = 0, height = 0;
        if (unknown && named != scene->scene.pixels.end() && folder->SizeOf(named->second, &width, &height)) it->second = {(double)width, (double)height};
        return it->second;
    };
    return c;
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
    stage_.Show(project::SceneOf(projects_.now().animation), StagePixels());
    bool fresh = false;
    const plugin::Layers *f = stage_.Frame((int)width, (int)height, inputs, motion, library_.settings().render.quality, &fresh);
    SayStage();
    // Until the first frame the page shows the theme's still, which is the picture the scene was made from;
    // after it, the last one there was.
    if (!f || (!fresh && entry.sent && (motion || !f->current))) {
        *headers = kSameFrame;
        return true;
    }
    entry.sent = true;
    if (!SharedFrame(projects_.id(), query, *f, false, &entry, bytes, headers)) {
        *bytes = bitmap::Build(f->width, f->height, f->back.data(), f->back.size());
        *pictureBytes = bytes->size();
    }
    const auto add = [&](const std::wstring &header) { *headers += (headers->empty() ? L"" : L"\r\n") + header; };
    add(L"X-Scene-Layers: " + stage_.Places());
    add(kFrameStep);
    // A single picture drawn before the change it was asked for after: the next is on its way.
    if (!motion && !f->current) add(kMoreFrames);
    return true;
}

void Host::ProjectHit(const json::Value &m, int seq) {
    json::Writer w;
    w.BeginObject().Member(L"type", L"projectHit").Member(L"seq", seq).Member(L"x", m[L"x"].Num()).Member(L"y", m[L"y"].Num());
    w.Key(L"layers").BeginArray();
    for (const std::wstring &id : stage_.Under(m[L"x"].Num(-1), m[L"y"].Num(-1))) w.String(id);
    w.EndArray().EndObject();
    Send(w);
}

void Host::ProjectPaint(const json::Value &m, int seq) {
    const std::wstring mask = m[L"mask"].Str();
    const auto side = [&](const wchar_t *name) { return (LONG)std::clamp(m[name].Num(), -1.0, (double)scenedraft::kMaxSide); };
    const RECT area{side(L"left"), side(L"top"), side(L"left") + side(L"width"), side(L"top") + side(L"height")};
    std::wstring why;
    bool ok = projects_.open();
    if (std::vector<uint8_t> bytes; ok && !m[L"bytes"].IsNull()) {
        const scenedraft::PixelsRef now = Decode(m[L"bytes"].Str(), &bytes) ? projects_.Paint(library_, mask, area, bytes) : nullptr;
        ok = now != nullptr;
        if (!ok) why = i18n::Tr("project.refused.gone");
        if (ok) {
            // What it ended, another stroke, is shown first.
            ShowStage();
            stage_.Paint(mask, now, area);
        }
    }
    const bool live = m[L"live"].Bool();
    if (ok && !live && !projects_.EndStroke()) {
        ok = false;
        why = i18n::Tr("project.refused.disk");
        stage_.TakeBack();
    }
    // A piece of a stroke changes nothing the page has not.
    if (live && ok) return AnswerProject(L"projectPaint", seq, ok, why, {});
    ProjectEdited(L"projectPaint", ok, live, seq, {}, why);
}

}  // namespace app
