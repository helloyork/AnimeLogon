// A renderer's finished frames read back from the graphics card without waiting for it: the copy is
// asked for in one call and fetched in a later one, once the card has made it.
#pragma once
#include <d3d11.h>
#include <wrl/client.h>
#include <cstdint>
#include <cstring>
#include <vector>

namespace animelogon::scene {

class Readback {
public:
    bool Pending() const { return pending_; }
    // Asks for a copy of `view`'s texture; nothing must be pending.
    bool Begin(ID3D11Device *device, ID3D11DeviceContext *context, ID3D11ShaderResourceView *view) {
        Microsoft::WRL::ComPtr<ID3D11Resource> resource;
        Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
        if (!view) return false;
        view->GetResource(&resource);
        if (FAILED(resource.As(&texture))) return false;
        if (!staging_) {
            texture->GetDesc(&desc_);
            desc_.BindFlags = desc_.MiscFlags = 0;
            desc_.Usage = D3D11_USAGE_STAGING;
            desc_.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            if (FAILED(device->CreateTexture2D(&desc_, nullptr, &staging_))) return false;
        }
        context->CopyResource(staging_.Get(), texture.Get());
        context->Flush();
        pending_ = true;
        return true;
    }
    // The pixels asked for, rows without padding; false while the card is still at it.
    bool Finish(ID3D11DeviceContext *context, int *width, int *height, std::vector<uint8_t> *bgra) {
        if (!pending_) return false;
        D3D11_MAPPED_SUBRESOURCE m{};
        const HRESULT hr = context->Map(staging_.Get(), 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m);
        if (hr == DXGI_ERROR_WAS_STILL_DRAWING) return false;
        pending_ = false;
        if (FAILED(hr)) return false;
        const size_t row = (size_t)desc_.Width * 4;
        bgra->resize(row * desc_.Height);
        for (UINT y = 0; y < desc_.Height; ++y) std::memcpy(bgra->data() + row * y, (const uint8_t *)m.pData + (size_t)m.RowPitch * y, row);
        context->Unmap(staging_.Get(), 0);
        *width = (int)desc_.Width;
        *height = (int)desc_.Height;
        return true;
    }

private:
    Microsoft::WRL::ComPtr<ID3D11Texture2D> staging_;
    D3D11_TEXTURE2D_DESC desc_{};
    bool pending_ = false;
};

}  // namespace animelogon::scene
