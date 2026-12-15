#include "animelogon/pluginpreview.h"

#include <d3d11.h>
#include <wrl/client.h>

#include <cstring>

#include "animelogon/bitmap.h"
#include "animelogon/plugin.h"
#include "animelogon/pluginhost.h"
#include "animelogon/scenehost.h"
#include "animelogon/text.h"

using Microsoft::WRL::ComPtr;

namespace animelogon::plugin {
namespace {

bool Fail(std::wstring *why, const std::wstring &s) {
    if (why) *why = s;
    return false;
}

}  // namespace

struct Preview::State {
    Engine engine;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11Texture2D> staging[2 + pluginipc::kCovers];  // back, front, the covers
    Layers last;
    bool any = false;  // a frame has been read back
    std::string values;
    std::vector<pluginipc::Part> parts;
    ULONGLONG started = 0;
    unsigned phaseFrom = 0;  // the first frame taken that the program drew after the newest SetPhase
    mutable std::wstring failure;
    int width = 0, height = 0;

    // Whether the program has gone or given up, saying why in `failure`.
    bool Gone() const {
        if (!failure.empty()) return true;
        DWORD code = 0;
        if (engine.Exited(&code)) {
            const std::wstring said = engine.error();
            failure = L"it exited with " + DescribeExit(code) + (said.empty() ? L"" : L": " + said);
        } else if (engine.state() == pluginipc::kFailed) {
            const std::wstring said = engine.error();
            failure = L"it failed" + (said.empty() ? std::wstring() : L": " + said);
        } else if (!any && GetTickCount64() - started > kFirstFrameMs) {
            failure = Format(L"it drew nothing in %llu s", kFirstFrameMs / 1000);
        }
        return !failure.empty();
    }

    // One of the frame's textures, read back from the GPU into `out`.
    bool Read(ID3D11ShaderResourceView *view, ComPtr<ID3D11Texture2D> *stage, std::vector<uint8_t> *out) {
        if (!view) return false;
        ComPtr<ID3D11Resource> resource;
        view->GetResource(&resource);
        if (!*stage) {
            D3D11_TEXTURE2D_DESC d{};
            d.Width = (UINT)width;
            d.Height = (UINT)height;
            d.MipLevels = d.ArraySize = 1;
            d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
            d.SampleDesc.Count = 1;
            d.Usage = D3D11_USAGE_STAGING;
            d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            if (FAILED(device->CreateTexture2D(&d, nullptr, &*stage))) return false;
        }
        context->CopyResource(stage->Get(), resource.Get());
        D3D11_MAPPED_SUBRESOURCE m{};
        if (FAILED(context->Map(stage->Get(), 0, D3D11_MAP_READ, 0, &m))) return false;
        const size_t row = (size_t)width * 4;
        out->resize(row * height);
        for (int y = 0; y < height; ++y) memcpy(out->data() + row * y, (const uint8_t *)m.pData + (size_t)m.RowPitch * y, row);
        context->Unmap(stage->Get(), 0);
        return true;
    }

    // The frame just taken, into the buffers of the one before: a frame at a large size is tens of
    // megabytes, read many times a second.
    bool ReadBack() {
        last.width = width;
        last.height = height;
        if (!Read(engine.Back(), &staging[0], &last.back)) return false;
        // A front that cannot be read leaves the characters in the back alone, as on a screen
        // where the program drew none.
        if (!engine.Front() || !Read(engine.Front(), &staging[1], &last.front)) last.front.clear();
        bool covered = true;
        for (uint32_t n = 0; n < pluginipc::kCovers; ++n) {
            if (!engine.Cover(n)) last.cover[n].clear();
            else covered = Read(engine.Cover(n), &staging[2 + n], &last.cover[n]) && covered;
        }
        if (!covered)
            for (std::vector<uint8_t> &cover : last.cover) cover.clear();
        // The keys are taken in order, so the frames taken count those the program drew.
        last.current = engine.taken() >= phaseFrom;
        any = true;
        return true;
    }
};

Preview::Preview() = default;
// The program writes nothing worth waiting for: it is ended at once.
Preview::~Preview() = default;

bool Preview::Open(const WallpaperInfo &w, int width, int height, unsigned dpi, const std::string &values, const std::wstring &log,
                   bool audio, std::wstring *why) {
    s_.reset();
    if (w.kind != WallpaperKind::Plugin || w.pluginPath.empty()) return Fail(why, L"not a plugin");
    if (!bitmap::FitsLimits(width, height)) return Fail(why, Format(L"%dx%d is not a size a preview may have", width, height));
    const std::wstring dir = w.pluginPath.substr(0, w.pluginPath.find_last_of(L'\\'));
    Manifest m;
    if (!CheckInstalled(dir, &m, why)) return false;
    Launch l;
    l.exe = LocalPath(dir, m.engine);
    l.package = dir;
    l.log = log;
    l.width = width;
    l.height = height;
    l.dpi = dpi ? dpi : 96;
    l.fps = 30;  // as often as the page asks for a frame
    l.values = values;
    l.audio = audio;
    l.layers = (uint32_t)m.layers.size();
    return Start(nullptr, l, why);
}

bool Preview::Start(ID3D11Device *device, const Launch &launch, std::wstring *why) {
    s_.reset();
    if (!bitmap::FitsLimits(launch.width, launch.height))
        return Fail(why, Format(L"%dx%d is not a size a preview may have", launch.width, launch.height));
    auto s = std::make_unique<State>();
    if (device) s->device = device;
    else if (!scene::Device(&s->device, why)) return false;
    s->device->GetImmediateContext(&s->context);
    s->width = launch.width;
    s->height = launch.height;
    s->values = launch.values;
    Launch l = launch;
    l.mode = pluginipc::Mode::Preview;
    l.state.clear();  // preview mode remembers nothing
    if (!s->engine.Start(s->device.Get(), l, why)) return false;
    s->started = GetTickCount64();
    s_ = std::move(s);
    return true;
}

void Preview::SetValues(const std::string &values) {
    if (!s_ || values == s_->values) return;
    s_->values = values;
    s_->engine.SetValues(values);
}

void Preview::SetPhase(pluginipc::Phase phase, const pluginipc::Rect *mock, uint32_t count) {
    if (!s_) return;
    s_->engine.SetPhase(phase, mock, count);
    // The program reads the command as it begins a frame: the one it may be drawing now began
    // before, and the next is the first drawn after.
    s_->phaseFrom = s_->engine.taken() + 2;
    s_->last.current = false;
}

void Preview::Point(int x, int y, bool down) {
    if (s_) s_->engine.Point(x, y, down);
}

void Preview::SetSoundLevel(float level) {
    if (s_) s_->engine.SetSoundLevel(level);
}

void Preview::SetParts(const std::vector<pluginipc::Part> &parts) {
    if (!s_) return;
    const bool same = parts.size() == s_->parts.size() &&
                      (parts.empty() || memcmp(parts.data(), s_->parts.data(), parts.size() * sizeof(pluginipc::Part)) == 0);
    if (same) return;
    s_->parts = parts;
    s_->engine.SetParts(parts);
}

bool Preview::Failed(std::wstring *why) const {
    if (!s_) return !Fail(why, L"the plugin preview is not open");
    if (!s_->Gone()) return false;
    if (why) *why = s_->failure;
    return true;
}

const Layers *Preview::Frame(bool *fresh, std::wstring *why) {
    if (fresh) *fresh = false;
    if (Failed(why)) return nullptr;
    State &s = *s_;
    const bool taken = s.engine.Poll();
    const bool read = taken && s.ReadBack();
    if (read) s.engine.Drawn(s.last.drawn);
    if (taken && !read && !s.any) return Fail(why, L"its frame cannot be read back"), nullptr;
    if (!s.any) return Fail(why, L"no frame yet"), nullptr;
    if (fresh) *fresh = read;
    return &s.last;
}

}  // namespace animelogon::plugin
