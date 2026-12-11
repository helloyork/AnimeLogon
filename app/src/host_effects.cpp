// The effect browser's moving thumbnails of the open project's picture (effectthumbs.h): Host's members that take
// the page's list of them, tell the page as each is drawn, and let go of them with the project.
//
// From the page:
//   effectThumbs {picture, width, height, side, sprite, list}
//       `picture`: the name of the pixels of the project's picture they are of; empty for the picture the project
//       was made from while it is not yet a scene. `width` x `height`: a frame. `side`: the longest side the
//       picture is made smaller to. `sprite` {width, height, bytes}: what particles wear, B G R A in base64.
//       `list` [{key, document, from, step, frames}]: in the order they are to be drawn, in place of any
//       asked for before and not drawn yet.
// To the page:
//   effectThumb {key, ok, frames}   drawn, and to be fetched as fx/<key>.jpg; or not (ok false)
#include "host.h"

#include <algorithm>

#include "animelogon/log.h"
#include "animelogon/text.h"

#include "base64.h"

using namespace animelogon;

namespace app {

void Host::EffectThumbs(const json::Value &m) {
    if (!projects_.open()) return;
    auto batch = std::make_shared<effectthumbs::Batch>();
    batch->project = projects_.id();
    batch->width = (int)m[L"width"].Num();
    batch->height = (int)m[L"height"].Num();
    batch->side = (int)m[L"side"].Num(effectthumbs::kMaxSide);
    const std::wstring picture = m[L"picture"].Str();
    if (!picture.empty()) {
        // From the project's folder, which goes with the project: not once the gate is closed.
        batch->picture = [gate = effectGate_, folder = projects_.folder(), picture]() -> scenedraft::PixelsRef {
            std::lock_guard<std::mutex> lock(gate->mutex);
            return gate->closed ? nullptr : folder->Get(picture);
        };
    } else {
        WallpaperInfo w;
        if (library_.stores().Store().LoadWallpaper(library_.Edited(projects_.id()).wallpaper, &w, nullptr) && w.kind == WallpaperKind::Image)
            batch->picture = [w] { return projectbuild::ReadWallpaper(w); };
    }
    if (const json::Value &s = m[L"sprite"]; s.IsObject()) {
        auto sprite = std::make_shared<scenedraft::Pixels>();
        sprite->width = (int)s[L"width"].Num();
        sprite->height = (int)s[L"height"].Num();
        if (sprite->width > 0 && sprite->height > 0 && sprite->width <= 512 && sprite->height <= 512 && FromBase64(s[L"bytes"].Str(), &sprite->bytes) &&
            scenedraft::Valid(*sprite))
            batch->sprite = std::move(sprite);
    }
    for (const json::Value &a : m[L"list"].Items()) {
        effectthumbs::Ask ask;
        ask.key = a[L"key"].Str();
        ask.document = ToUtf8(a[L"document"].Str());
        ask.from = a[L"from"].Num();
        ask.step = a[L"step"].Num();
        ask.frames = (int)a[L"frames"].Num(1);
        if (effectthumbs::ValidKey(ask.key)) batch->asks.push_back(std::move(ask));
    }
    if (!effectThumbs_) effectThumbs_ = std::make_unique<effectthumbs::Maker>(hwnd_, kEffectThumbs);
    effectThumbs_->Ask(std::move(batch));
}

void Host::EffectThumbsMade() {
    if (!effectThumbs_) return;
    for (const effectthumbs::Made &made : effectThumbs_->Take()) {
        if (!made.ok && !made.why.empty()) ALOG(L"effect thumbnails: %s is not drawn: %s", made.key.c_str(), made.why.c_str());
        else if (made.ms > 0) ALOG(L"effect thumbnails: %s, %d frames, %.0f ms", made.key.c_str(), made.frames, made.ms);
        json::Writer w;
        w.BeginObject().Member(L"type", L"effectThumb").Member(L"key", made.key).Member(L"ok", made.ok).Member(L"frames", made.frames).EndObject();
        Send(w);
    }
}

void Host::ForgetEffectThumbs() {
    {
        std::lock_guard<std::mutex> lock(effectGate_->mutex);
        effectGate_->closed = true;
    }
    effectGate_ = std::make_shared<effectthumbs::Gate>();
    if (effectThumbs_) effectThumbs_->Forget();
}

}  // namespace app
