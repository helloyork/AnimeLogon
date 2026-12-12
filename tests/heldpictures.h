// Counts the pictures a renderer holds to draw into, for tests of what it keeps while a scene is drawn for long.
#pragma once
#include "check.h"
#include <windows.h>
#include <d3d11.h>
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <iterator>
#include <map>
#include <string>
#include "animelogon/text.h"

namespace animelogon {

// Counts the pictures to draw into that a device has made and that are still held, by what they are. A texture says
// that it has gone by letting go of what it was given to keep.
class HeldPictures {
public:
    explicit HeldPictures(ID3D11Device *d) : device_(d), own_(*reinterpret_cast<void ***>(d)) {
        std::copy(own_, own_ + std::size(changed_), changed_);
        create = reinterpret_cast<Create>(changed_[5]);  // CreateTexture2D, the sixth of the device's methods
        changed_[5] = reinterpret_cast<void *>(&Make);
        *reinterpret_cast<void ***>(device_) = changed_;
        bytes = most = made = 0;
        ++counting;
        kinds.clear();
    }
    ~HeldPictures() { *reinterpret_cast<void ***>(device_) = own_; }
    HeldPictures(const HeldPictures &) = delete;
    HeldPictures &operator=(const HeldPictures &) = delete;

    static inline uint64_t bytes = 0, most = 0, made = 0;
    static inline std::map<std::wstring, int> kinds, kindsAtMost;

private:
    using Create = HRESULT(STDMETHODCALLTYPE *)(ID3D11Device *, const D3D11_TEXTURE2D_DESC *, const D3D11_SUBRESOURCE_DATA *, ID3D11Texture2D **);
    static inline Create create = nullptr;
    static inline unsigned counting = 0;  // which count this is: what an earlier one made may go only now
    struct Last final : IUnknown {
        std::atomic<ULONG> count{1};
        uint64_t bytes;
        std::wstring kind;
        unsigned of = counting;
        Last(uint64_t b, std::wstring k) : bytes(b), kind(std::move(k)) {}
        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void **out) override {
            if (id != __uuidof(IUnknown)) return *out = nullptr, E_NOINTERFACE;
            AddRef();
            return *out = this, S_OK;
        }
        ULONG STDMETHODCALLTYPE AddRef() override { return ++count; }
        ULONG STDMETHODCALLTYPE Release() override {
            const ULONG left = --count;
            if (!left) {
                if (of == counting) {
                    HeldPictures::bytes -= bytes;
                    if (!--kinds[kind]) kinds.erase(kind);
                }
                delete this;
            }
            return left;
        }
    };
    static HRESULT STDMETHODCALLTYPE Make(ID3D11Device *device, const D3D11_TEXTURE2D_DESC *d, const D3D11_SUBRESOURCE_DATA *data, ID3D11Texture2D **out) {
        const HRESULT hr = create(device, d, data, out);
        if (FAILED(hr) || !out || !(d->BindFlags & (D3D11_BIND_RENDER_TARGET | D3D11_BIND_DEPTH_STENCIL))) return hr;
        const uint64_t size = (uint64_t)d->Width * d->Height * (d->Format == DXGI_FORMAT_R16G16B16A16_FLOAT ? 8 : d->Format == DXGI_FORMAT_R8_UNORM ? 1 : 4);
        const std::wstring kind = Format(L"%s%u x %u", d->BindFlags & D3D11_BIND_DEPTH_STENCIL ? L"stencil " : L"", d->Width, d->Height);
        static const GUID kLast{0x5d1a0a57, 0x52f5, 0x4f0c, {0x9c, 0x1e, 0x0b, 0x6a, 0x3f, 0x77, 0x21, 0x40}};
        Last *last = new Last(size, kind);
        bytes += size;
        ++kinds[kind];
        ++made;
        CHECK(SUCCEEDED((*out)->SetPrivateDataInterface(kLast, last)));
        last->Release();
        if (bytes > most) most = bytes, kindsAtMost = kinds;
        return hr;
    }
    ID3D11Device *device_;
    void **own_, *changed_[96];
};

}  // namespace animelogon
