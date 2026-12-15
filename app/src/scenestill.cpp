#include "scenestill.h"

#include <algorithm>
#include <functional>

#include "animelogon/bitmap.h"
#include "animelogon/scenehost.h"
#include "animelogon/scenelive.h"

using namespace animelogon;
namespace sg = animelogon::scenegraph;

namespace app::scenestill {
namespace {

constexpr ULONGLONG kGiveUpMs = 30000;

// The newest picture of `inputs`.
bool Take(scene::Live &live, const scene::Inputs &inputs, const std::atomic<bool> &cancel, scene::LiveFrame *frame, std::wstring *why) {
    for (const ULONGLONG began = GetTickCount64(); !cancel;) {
        if (live.Frame(inputs, false, frame, why) && frame->current && frame->inputs.pieces == inputs.pieces) return true;
        if (live.Failed(why)) return false;
        if (*why = live.Refused(); !why->empty()) return false;
        if (GetTickCount64() - began > kGiveUpMs) {
            *why = L"no picture in 30 seconds";
            return false;
        }
        Sleep(5);
    }
    why->clear();
    return false;
}

}  // namespace

bool Draw(const scenedraft::State &state, const scenedraft::Source &pixels, int width, int height, const sg::Framing &framing,
          const std::vector<std::wstring> &pieces, const std::atomic<bool> &cancel, Still *out, std::wstring *why) {
    sg::Document d;
    if (!sg::Parse(state.document, sg::Mode::Package, &d, why)) return false;
    scene::Live live;
    if (!live.Open(state, pixels, width, height, why, RenderQuality::Highest)) return false;
    scene::Inputs inputs;
    inputs.data = sg::StillInputs(d);
    inputs.framing = framing;
    const size_t room = scene::PiecesFor(width, height, scene::kMaxPieces);
    if (!pieces.empty() && room < std::min<size_t>(2, pieces.size())) {
        *why = L"the picture is too large for its pieces";
        return false;
    }
    out->pieces.clear();
    // The last of those asked for at once goes up to the top, not to the next piece: it is asked for again as
    // the first of the next.
    for (size_t from = 0;;) {
        const size_t count = std::min(room, pieces.size() - from);
        inputs.pieces.assign(pieces.begin() + (ptrdiff_t)from, pieces.begin() + (ptrdiff_t)(from + count));
        scene::LiveFrame frame;
        if (!Take(live, inputs, cancel, &frame, why)) return false;
        if (frame.pieces.size() != count) {
            *why = L"it is not in as many pieces as it was asked for in";
            return false;
        }
        if (from == 0) {
            out->width = frame.width;
            out->height = frame.height;
            out->back = std::move(frame.bgra);
        }
        const bool last = from + count == pieces.size();
        for (size_t i = 0; i < count - (last ? 0 : 1); ++i) out->pieces.push_back(std::move(frame.pieces[i]));
        if (last) return true;
        from += count - 1;
    }
}

bool Draw(const std::wstring &directory, const sg::Values &values, int width, int height, const std::vector<std::wstring> &pieces,
          const std::atomic<bool> &cancel, Still *out, std::wstring *why, const sg::Framing &framing) {
    Microsoft::WRL::ComPtr<ID3D11Device> device;
    scene::Files files;
    sg::Document d;
    if (!scene::Device(&device, why) || !scene::LoadWithValues(directory, values, &files, &d, why)) return false;
    // The logon screen's own still in pieces is drawn the same way (overlay/src/scenestills.cpp).
    scene::Options options;
    options.tier = {true, 0, 1};
    options.quality = RenderQuality::Highest;
    options.initial.data = sg::StillInputs(d);
    options.initial.framing = framing;
    options.initial.pieces = pieces;
    options.room = pieces.size();
    scene::Host host;
    if (!host.Start(device.Get(), files, width, height, options, why)) return false;
    for (const ULONGLONG began = GetTickCount64(); !host.Ready(); Sleep(5)) {
        if (cancel) return why->clear(), false;
        host.Poll();
        if (host.Failed(why)) return false;
        if (GetTickCount64() - began > kGiveUpMs) return *why = L"no picture in 30 seconds", false;
    }
    if (host.Pieces() != pieces.size()) return *why = L"it is not in as many pieces as it was asked for in", false;
    *out = {};
    out->width = width;
    out->height = height;
    for (size_t i = 0; i <= pieces.size(); ++i) {
        std::vector<uint8_t> bmp = host.Bitmap(why, i);
        if (bmp.size() != bitmap::kHeaderBytes + (size_t)width * height * 4) return false;
        bmp.erase(bmp.begin(), bmp.begin() + bitmap::kHeaderBytes);
        if (i) out->pieces.push_back({{0, 0, width, height}, std::move(bmp)});
        else out->back = std::move(bmp);
    }
    return true;
}

bool IsPicture(const sg::Document &d) {
    const std::function<bool(const sg::Node &)> looks = [&](const sg::Node &n) {
        const std::wstring *space = n.Find(L"space");
        return n.Find(L"when") || (space && *space == L"screen") || std::any_of(n.effects.begin(), n.effects.end(), [](const sg::Effect &e) { return !e.when.empty(); }) ||
               std::any_of(n.children.begin(), n.children.end(), looks);
    };
    return !sg::Moves(d) && d.settings.empty() && !sg::ReadsSound(d) && std::none_of(d.nodes.begin(), d.nodes.end(), looks);
}

}  // namespace app::scenestill
