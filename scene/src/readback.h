// A renderer's finished frames read back from the graphics card without waiting for it: the copy is
// asked for in one call and fetched in a later one, once the card has made it. A frame and its pieces
// (scenepieces.h) are asked for and fetched as one.
#pragma once
#include <d3d11.h>
#include <wrl/client.h>
#include <cstdint>
#include <cstring>
#include <vector>
#include "animelogon/scenehost.h"

namespace animelogon::scene {

class Readback {
public:
    bool Pending() const { return pending_; }
    // Asks for a copy of the frame `host` holds; nothing must be pending.
    bool Begin(ID3D11Device *device, ID3D11DeviceContext *context, const Host &host) {
        pieces_ = host.Pieces();
        for (size_t i = 0; i < pieces_; ++i) {
            ID3D11ShaderResourceView *const view = host.Piece(i, &reach_[i]);
            if (Empty(reach_[i])) continue;
            const D3D11_BOX box{(UINT)reach_[i].left, (UINT)reach_[i].top, 0, (UINT)reach_[i].right, (UINT)reach_[i].bottom, 1};
            if (!Copy(device, context, view, &piece_[i], &box)) return false;
        }
        // Last, so that the pieces are there when it is.
        if (!Copy(device, context, host.View(), &staging_, nullptr)) return false;
        context->Flush();
        pending_ = true;
        return true;
    }
    // Whether Finish has the pixels.
    bool Done(ID3D11DeviceContext *context) const {
        D3D11_MAPPED_SUBRESOURCE m{};
        if (!pending_ || FAILED(context->Map(staging_.Get(), 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m))) return false;
        context->Unmap(staging_.Get(), 0);
        return true;
    }
    // The copy asked for is not wanted any more.
    void Drop() { pending_ = false; }
    // The pixels asked for, rows without padding; false while the card is still at it.
    bool Finish(ID3D11DeviceContext *context, int *width, int *height, std::vector<uint8_t> *bgra, std::vector<PiecePixels> *pieces) {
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
        pieces->resize(pieces_);
        for (size_t i = 0; i < pieces_; ++i) {
            PiecePixels &p = (*pieces)[i];
            p.area = reach_[i];
            // Not cleared first: of the same size as before, it is not filled for nothing.
            const size_t part = Empty(p.area) ? 0 : (size_t)(p.area.right - p.area.left) * 4;
            p.bgra.resize(part ? part * (size_t)(p.area.bottom - p.area.top) : 0);
            if (!part) continue;
            if (FAILED(context->Map(piece_[i].Get(), 0, D3D11_MAP_READ, 0, &m))) return false;
            for (LONG y = p.area.top; y < p.area.bottom; ++y)
                std::memcpy(p.bgra.data() + part * (size_t)(y - p.area.top),
                            (const uint8_t *)m.pData + (size_t)m.RowPitch * (size_t)y + (size_t)p.area.left * 4, part);
            context->Unmap(piece_[i].Get(), 0);
        }
        *width = (int)desc_.Width;
        *height = (int)desc_.Height;
        return true;
    }

private:
    static bool Empty(const RECT &r) { return r.right <= r.left || r.bottom <= r.top; }
    bool Copy(ID3D11Device *device, ID3D11DeviceContext *context, ID3D11ShaderResourceView *view,
              Microsoft::WRL::ComPtr<ID3D11Texture2D> *staging, const D3D11_BOX *box) {
        Microsoft::WRL::ComPtr<ID3D11Resource> resource;
        Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
        if (!view) return false;
        view->GetResource(&resource);
        if (FAILED(resource.As(&texture))) return false;
        if (!*staging) {
            texture->GetDesc(&desc_);
            desc_.BindFlags = desc_.MiscFlags = 0;
            desc_.Usage = D3D11_USAGE_STAGING;
            desc_.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            if (FAILED(device->CreateTexture2D(&desc_, nullptr, staging->GetAddressOf()))) return false;
        }
        context->CopySubresourceRegion(staging->Get(), 0, box ? box->left : 0, box ? box->top : 0, 0, texture.Get(), 0, box);
        return true;
    }

    Microsoft::WRL::ComPtr<ID3D11Texture2D> piece_[kMaxPieces];
    RECT reach_[kMaxPieces]{};
    size_t pieces_ = 0;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> staging_;
    D3D11_TEXTURE2D_DESC desc_{};
    bool pending_ = false;
};

}  // namespace animelogon::scene
