#include "childside.h"
#include <dxgi1_4.h>
#include <wrl/client.h>
#include <mmsystem.h>
#include <algorithm>
#include <cmath>
#include "animelogon/scenedraft.h"
#include "animelogon/text.h"
#include "renderer.h"
using Microsoft::WRL::ComPtr;

namespace animelogon::scene {
namespace {
template <size_t N> std::wstring Word(const wchar_t *const (&words)[N], uint32_t i) { return words[i < N ? i : 0]; }
float Finite(float v, float fallback) { return std::isfinite(v) ? v : fallback; }

// One record carried out. False when it is not one the parent can have meant; a document that is
// refused is true, with `refused` saying why.
bool Apply(Renderer *renderer, const ipc::UpdateRecord &r, const uint8_t *payload, std::wstring *refused, std::wstring *why) {
    switch (r.kind) {
    case ipc::UpdateKind::Pass: return true;
    case ipc::UpdateKind::Make: return renderer->MakePicture(r.texture, r.mask != 0, r.width, r.height, why);
    case ipc::UpdateKind::Fill: {
        // The renderer checks the area against the picture; the sums here must not overflow first.
        const int most = scenedraft::kMaxSide;
        if (r.x < 0 || r.y < 0 || r.width < 1 || r.height < 1 || r.x > most || r.y > most || r.width > most || r.height > most) break;
        return renderer->FillPicture(r.texture, {r.x, r.y, r.x + r.width, r.y + r.height}, payload, r.bytes, why);
    }
    case ipc::UpdateKind::Rig: {
        // Copied first: what is checked is what is read.
        const std::vector<uint8_t> file(payload, payload + std::min<size_t>(r.bytes, rig::kMaxBytes + 1));
        return renderer->KeepRig(r.texture, file.data(), file.size(), why);
    }
    case ipc::UpdateKind::Drop: return renderer->DropPicture(r.texture, why);
    case ipc::UpdateKind::Show: {
        if (r.bindings > r.bytes) break;
        // Copied first: what is checked is what is read.
        const std::string text(reinterpret_cast<const char *>(payload), r.bytes);
        ipc::Bindings bindings;
        if (!ipc::ReadBindings(std::string_view(text).substr(0, r.bindings), &bindings)) break;
        std::wstring said;
        if (!renderer->Show(std::string_view(text).substr(r.bindings), bindings, &said)) *refused = said.empty() ? L"the scene was refused" : said;
        return true;
    }
    }
    if (why) *why = L"a scene update cannot be read";
    return false;
}
}  // namespace

void FrameClock::Active(bool active) {
    if (active == active_) return;
    if (active) active_ = timeBeginPeriod(1) == TIMERR_NOERROR;
    else { timeEndPeriod(1); active_ = false; }
}

bool ReadInputs(const ipc::Command &c, Inputs *out) {
    Inputs in;
    for (int attempt = 0; attempt < 3; ++attempt) {
        const LONG sequence = c.sequence; if (sequence & 1) continue;
        MemoryBarrier();
        auto &d = in.data;
        d.time = std::isfinite(c.time) ? std::max(0.0, c.time) : 0;
        d.day = std::clamp(Finite(c.day, 0), 0.f, 1.f); d.wake = std::clamp(Finite(c.wake, 0), 0.f, 1.f);
        d.battery = std::clamp(Finite(c.battery, -1), -1.f, 1.f); d.progress = std::clamp(Finite(c.progress, -1), -1.f, 1.f);
        for (int i = 0; i < 4; ++i) {
            d.audio[i] = std::clamp(Finite(c.audio[i], 0), 0.f, 1.f);
            for (size_t k = 0; k < d.audioSmoothed.size(); ++k) d.audioSmoothed[k][i] = std::clamp(Finite(c.audioSmoothed[k][i], 0), 0.f, 1.f);
        }
        d.month = (int)std::clamp<uint32_t>(c.month, 1, 12);
        d.batteryState = Word(ipc::kBatteryStates, c.batteryState);
        d.powerSource = Word(ipc::kPowerSources, c.powerSource);
        d.mediaState = Word(ipc::kMediaStates, c.mediaState);
        in.framing.fit = c.fit <= (uint32_t)Scaling::Stretch ? (Scaling)c.fit : Scaling::Fill;
        in.framing.focus = {std::clamp(Finite(c.focusX, .5f), 0.f, 1.f), std::clamp(Finite(c.focusY, .5f), 0.f, 1.f)};
        in.framing.displays.clear();
        for (uint32_t i = 0; i < std::min<uint32_t>(c.displayCount, (uint32_t)std::size(c.displays)); ++i) {
            const auto part = [&](int k) { return (double)std::clamp(Finite(c.displays[i][k], 0), 0.f, 1.f); };
            in.framing.displays.push_back({part(0), part(1), part(2), part(3)});
        }
        in.videoSequence = c.videoSequence;
        const std::string text(c.values, std::min<size_t>(c.valuesBytes, sizeof(c.values)));
        const std::string pieces(c.pieces, std::min<size_t>(c.piecesBytes, sizeof(c.pieces)));
        MemoryBarrier(); if (sequence != c.sequence) continue;
        in.pieces.clear();
        for (size_t at = 0, end; (end = pieces.find('\n', at)) != std::string::npos; at = end + 1)
            in.pieces.push_back(FromUtf8(std::string_view(pieces).substr(at, end - at)));
        in.values.clear();
        size_t start = 0;
        while (start < text.size()) {
            const size_t end = text.find('\n', start), eq = text.find('=', start);
            if (end == std::string::npos) break;
            if (eq < end) in.values[FromUtf8(std::string_view(text).substr(start, eq - start))] = FromUtf8(std::string_view(text).substr(eq + 1, end - eq - 1));
            start = end + 1;
        }
        in.sequence = sequence;
        *out = std::move(in);
        return true;
    }
    return false;
}

int DrawLive(const ipc::Command &command, ipc::Status *status, const ipc::UpdateSection *updates, ID3D11Device *device,
             ID3D11Texture2D *output, const std::function<int(const std::wstring &, HRESULT)> &fail) {
    // As much as is read between two frames, at the next end of a group: a large picture arriving
    // leaves the one before it moving.
    constexpr size_t kPerFrame = 16 * 1024 * 1024;
    // How long after the last change the loop still looks for the next one every millisecond.
    constexpr ULONGLONG kAwakeMs = 1000;
    std::wstring why;
    ComPtr<ID3D11DeviceContext> context;
    device->GetImmediateContext(&context);
    ComPtr<IDXGIKeyedMutex> mutex;
    ComPtr<IDXGIDevice> dxgi;
    ComPtr<IDXGIDevice3> dxgi3;
    ComPtr<IDXGIAdapter> adapter;
    ComPtr<IDXGIAdapter3> adapter3;
    if (FAILED(output->QueryInterface(IID_PPV_ARGS(&mutex)))) return fail(L"cannot open scene shared textures", E_FAIL);
    if (SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&dxgi))) && SUCCEEDED(dxgi->GetAdapter(&adapter))) adapter.As(&adapter3);
    if (dxgi) dxgi.As(&dxgi3);
    Renderer renderer;
    if (!renderer.OpenDraft(device, (int)command.width, (int)command.height, &why)) return fail(why, E_FAIL);
    const RenderQuality quality = command.quality <= (uint32_t)RenderQuality::Low ? (RenderQuality)command.quality : RenderQuality::High;
    const float scale = quality == RenderQuality::Medium ? .75f : quality == RenderQuality::Low ? .5f : 1.f;
    renderer.SetQuality(quality);
    renderer.SetParticles((int)command.particles);
    auto measure = [&] {
        context->Flush();  // textures let go of are freed with the work that used them
        DXGI_QUERY_VIDEO_MEMORY_INFO info{};
        uint64_t used = 0;
        for (const auto segment : {DXGI_MEMORY_SEGMENT_GROUP_LOCAL, DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL})
            if (adapter3 && SUCCEEDED(adapter3->QueryVideoMemoryInfo(0, segment, &info))) used += info.CurrentUsage;
        InterlockedExchange64(&status->videoMemoryUsed, (LONG64)used);
        status->textureBytes = renderer.TextureBytes();
    };
    ipc::UpdateReader reader(updates);
    FrameClock clock;
    Inputs in;
    bool shown = false, dirty = false, middle = false;
    LONG applied = 0;
    ULONGLONG awake = GetTickCount64(), updated = awake, measured = 0;
    bool trimmed = true, tidied = true;  // since anything was drawn; since a picture was let go of
    while (!command.stop) {
        size_t read = 0;
        // Never stopping inside a group: what belongs together is drawn together.
        while (read < kPerFrame || middle) {
            ipc::UpdateRecord record;
            const uint8_t *payload = nullptr;
            const auto next = reader.Next(&record, &payload);
            if (next == ipc::UpdateReader::Result::None) {
                if (middle) return fail(L"the scene's updates are cut short", E_FAIL);
                break;
            }
            std::wstring refused;
            if (next == ipc::UpdateReader::Result::Broken || !Apply(&renderer, record, payload, &refused, &why))
                return fail(why.empty() ? L"the scene's updates cannot be read" : why, E_FAIL);
            InterlockedExchange64(&status->taken, reader.taken());
            read += sizeof(record) + (record.kind == ipc::UpdateKind::Pass ? 0 : record.bytes);
            if (record.kind == ipc::UpdateKind::Drop) tidied = false;
            if (record.kind == ipc::UpdateKind::Show) {
                if (refused.empty()) shown = true;
                else {
                    wcsncpy_s(status->refusal, refused.c_str(), _TRUNCATE);
                    InterlockedExchange(&status->refused, record.revision);
                }
            }
            middle = record.more != 0;
            if (record.revision && !middle) {
                applied = record.revision;
                InterlockedExchange(&status->applied, applied);
                dirty = true;
            }
        }
        const ULONGLONG now = GetTickCount64();
        if (command.sequence != in.sequence) dirty = true;
        if (read) updated = now;
        if (read || dirty || command.running) awake = now, trimmed = false;
        const bool resting = now - awake > kAwakeMs;
        clock.Active(!resting);
        if (now - measured >= 200 && (!resting || !trimmed)) {
            // Nothing is being drawn: the textures effects work in go.
            if (resting) renderer.Trim(), trimmed = true;
            // Nothing is being changed: what the driver keeps of pictures let go of goes too. Not sooner,
            // since on a busy PC this can wait seconds for threads the driver runs when all else rests.
            if (!tidied && now - updated > kAwakeMs) {
                context->Flush();
                if (dxgi3) dxgi3->Trim();
                tidied = true;
            }
            measure();
            measured = now;
        }
        // Before the first document there is nothing to draw, and no frame is better than a black one.
        if (!dirty || !shown) {
            if (!read) Sleep(resting ? 10 : 1);
            continue;
        }
        const HRESULT hr = mutex->AcquireSync(0, 2);
        if (hr == WAIT_TIMEOUT) continue;
        if (hr != S_OK) return fail(L"shared frame synchronization failed", hr);
        ReadInputs(command, &in);
        float cost = 0;
        PiecesDrawn pieces;
        if (!renderer.Draw(in, nullptr, output, scale, &cost, &why, false, command.room, &pieces)) {
            mutex->ReleaseSync(1);
            return fail(why, E_FAIL);
        }
        status->pieces = pieces;
        status->milliseconds = cost;
        status->sequence = in.sequence;
        status->shown = applied;
        context->Flush();
        mutex->ReleaseSync(1);
        InterlockedIncrement(&status->frames);
        if (status->state == 0) InterlockedExchange(&status->state, 2);
        dirty = false;
    }
    return 0;
}

}  // namespace animelogon::scene
