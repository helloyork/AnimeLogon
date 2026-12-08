#include "liveupdates.h"
#include <algorithm>
#include <cstring>
#include "animelogon/text.h"

namespace animelogon::scene::ipc {
namespace {
constexpr size_t kHeader = sizeof(UpdateRecord);
constexpr size_t Whole(size_t payload) { return kHeader + (payload + kHeader - 1) / kHeader * kHeader; }
static_assert(kRing % kHeader == 0 && Whole(kMaxPayload) * 2 < kRing);
}  // namespace

bool UpdateWriter::Taken(LONG64 taken) {
    if (taken < taken_ || taken > written_) return false;
    taken_ = taken;
    return true;
}

bool UpdateWriter::Room(size_t payload) const {
    // The headers, and what is left unused at the ring's end.
    const size_t most = payload + (payload / kMaxPayload + 256) * 2 * kHeader + Whole(kMaxPayload);
    return (size_t)(next_ - taken_) + most <= kRing;
}

void UpdateWriter::Cancel() {
    next_ = written_;
    last_ = nullptr;
}

uint8_t *UpdateWriter::Add(const UpdateRecord &record) {
    if (record.bytes > kMaxPayload) return nullptr;
    const size_t need = Whole(record.bytes);
    const auto put = [&](const UpdateRecord &r) {
        auto *at = reinterpret_cast<UpdateRecord *>(section_->ring + next_ % (LONG64)kRing);
        *at = r;
        at->more = 0;
        if (last_) last_->more = 1;
        last_ = at;
        next_ += (LONG64)Whole(r.bytes);
        return reinterpret_cast<uint8_t *>(at + 1);
    };
    const size_t toEnd = kRing - (size_t)(next_ % (LONG64)kRing);
    const size_t passed = toEnd < need ? toEnd : 0;
    if ((size_t)(next_ - taken_) + passed + need > kRing) {
        Cancel();
        return nullptr;
    }
    if (passed) {
        // The record does not fit before the ring's end: it starts over at the beginning.
        UpdateRecord pass;
        pass.bytes = (uint32_t)(passed - kHeader);
        put(pass);
    }
    return put(record);
}

void UpdateWriter::Publish() {
    written_ = next_;
    last_ = nullptr;
    WriteRelease64(&section_->written, written_);
}

UpdateReader::Result UpdateReader::Next(UpdateRecord *record, const uint8_t **payload) {
    const LONG64 written = ReadAcquire64(&section_->written);
    const LONG64 waiting = written - taken_;
    if (waiting == 0) return Result::None;
    if (waiting < (LONG64)kHeader || waiting > (LONG64)kRing || waiting % (LONG64)kHeader) return Result::Broken;
    const size_t at = (size_t)(taken_ % (LONG64)kRing);
    std::memcpy(record, section_->ring + at, kHeader);
    // Only the room left at the ring's end may be longer than a payload.
    if (record->bytes > kRing || (record->kind != UpdateKind::Pass && record->bytes > kMaxPayload)) return Result::Broken;
    const size_t whole = Whole(record->bytes);
    if (whole > (size_t)waiting || at + whole > kRing) return Result::Broken;
    *payload = section_->ring + at + kHeader;
    taken_ += (LONG64)whole;
    return Result::Record;
}

std::string WriteBindings(const Bindings &bindings) {
    std::string out;
    for (const auto &[id, texture] : bindings) out += ToUtf8(id) + "=" + std::to_string(texture) + "\n";
    return out;
}

bool ReadBindings(std::string_view text, Bindings *out) {
    out->clear();
    while (!text.empty()) {
        const size_t end = text.find('\n'), eq = text.find('=');
        if (end == std::string_view::npos || eq == std::string_view::npos || eq == 0 || eq + 1 >= end || end - eq > 11) return false;
        uint64_t n = 0;
        for (const char c : text.substr(eq + 1, end - eq - 1)) {
            if (c < '0' || c > '9') return false;
            n = n * 10 + (uint64_t)(c - '0');
        }
        if (n > UINT32_MAX || out->size() >= scenegraph::kMaxImages + scenegraph::kMaxRigs || !out->emplace(FromUtf8(text.substr(0, eq)), (uint32_t)n).second) return false;
        text.remove_prefix(end + 1);
    }
    return true;
}

uint64_t LiveBytes(int width, int height, bool mask) {
    uint64_t bytes = 0;
    for (int w = width, h = height;; w = std::max(1, w / 2), h = std::max(1, h / 2)) {
        bytes += (uint64_t)w * (uint64_t)h * (mask ? 1 : 4);
        if (w <= 1 && h <= 1) return bytes;
    }
}

bool CheckLive(const scenegraph::Document &document, std::wstring *why) {
    for (const auto &a : document.assets) {
        const wchar_t *what = nullptr;
        switch (a.kind) {
        case scenegraph::AssetKind::Image: case scenegraph::AssetKind::Mask: case scenegraph::AssetKind::Sound: case scenegraph::AssetKind::Rig: break;
        case scenegraph::AssetKind::Frames: what = L"a frame sequence"; break;
        case scenegraph::AssetKind::Video: what = L"a video"; break;
        case scenegraph::AssetKind::Lottie: what = L"a Lottie animation"; break;
        case scenegraph::AssetKind::LayerShader: case scenegraph::AssetKind::EffectShader: what = L"a shader"; break;
        }
        if (!what) continue;
        if (why) *why = Format(L"line %d: %s is %s, which a scene being made cannot show", a.line, a.id.c_str(), what);
        return false;
    }
    return true;
}

}  // namespace animelogon::scene::ipc
