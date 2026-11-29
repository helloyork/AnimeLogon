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
    ComPtr<ID3D11Texture2D> staging;
    std::vector<uint8_t> pixels, last;
    std::string values;
    ULONGLONG started = 0;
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
        } else if (last.empty() && GetTickCount64() - started > kFirstFrameMs) {
            failure = Format(L"it drew nothing in %llu s", kFirstFrameMs / 1000);
        }
        return !failure.empty();
    }

    // The frame just taken, read back from the GPU.
    bool ReadBack() {
        ID3D11ShaderResourceView *view = engine.Back();
        if (!view) return false;
        ComPtr<ID3D11Resource> resource;
        view->GetResource(&resource);
        if (!staging) {
            D3D11_TEXTURE2D_DESC d{};
            d.Width = (UINT)width;
            d.Height = (UINT)height;
            d.MipLevels = d.ArraySize = 1;
            d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
            d.SampleDesc.Count = 1;
            d.Usage = D3D11_USAGE_STAGING;
            d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            if (FAILED(device->CreateTexture2D(&d, nullptr, &staging))) return false;
        }
        context->CopyResource(staging.Get(), resource.Get());
        D3D11_MAPPED_SUBRESOURCE m{};
        if (FAILED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &m))) return false;
        const size_t row = (size_t)width * 4;
        pixels.resize(row * height);
        for (int y = 0; y < height; ++y) memcpy(pixels.data() + row * y, (const uint8_t *)m.pData + (size_t)m.RowPitch * y, row);
        context->Unmap(staging.Get(), 0);
        // The lock screen's picture is opaque, as the logon screen shows it.
        std::vector<uint8_t> built = bitmap::Build(width, height, pixels.data(), pixels.size());
        if (built.empty()) return false;
        last = std::move(built);
        return true;
    }
};

Preview::Preview() = default;
// The program writes nothing worth waiting for: it is ended at once.
Preview::~Preview() = default;

bool Preview::Open(const WallpaperInfo &w, int width, int height, unsigned dpi, const std::string &values, const std::wstring &log,
                   std::wstring *why) {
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
    if (s_) s_->engine.SetPhase(phase, mock, count);
}

bool Preview::Failed(std::wstring *why) const {
    if (!s_) return !Fail(why, L"the plugin preview is not open");
    if (!s_->Gone()) return false;
    if (why) *why = s_->failure;
    return true;
}

bool Preview::Frame(std::vector<uint8_t> *bitmap, std::wstring *why) {
    if (Failed(why)) return false;
    State &s = *s_;
    if (s.engine.Poll() && !s.ReadBack() && s.last.empty()) return Fail(why, L"its frame cannot be read back");
    if (s.last.empty()) return Fail(why, L"no frame yet");
    *bitmap = s.last;
    return true;
}

}  // namespace animelogon::plugin
