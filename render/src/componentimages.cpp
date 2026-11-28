#include "animelogon/componentimages.h"

#include <windows.h>
#include <d2d1_3.h>
#include <d3d11.h>
#include <shlwapi.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <cwctype>

#include "animelogon/secure.h"
#include "animelogon/text.h"

using Microsoft::WRL::ComPtr;

namespace animelogon {
namespace {

bool IsSvg(const std::wstring &asset) {
    if (asset.size() < 4) return false;
    std::wstring ext = asset.substr(asset.size() - 4);
    for (wchar_t &c : ext) c = (wchar_t)towlower(c);
    return ext == L".svg";
}

// Draws an SVG document with Direct2D, its longer side `side` pixels.
bool DrawSvg(const std::vector<uint8_t> &bytes, int side, image::Picture *out, std::wstring *why) {
    ComPtr<ID3D11Device> d3d;
    HRESULT hr = E_FAIL;
    for (const D3D_DRIVER_TYPE type : {D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP}) {
        hr = D3D11CreateDevice(nullptr, type, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION,
                               &d3d, nullptr, nullptr);
        if (SUCCEEDED(hr)) break;
    }
    ComPtr<IDXGIDevice> dxgi;
    ComPtr<ID2D1Device> device;
    ComPtr<ID2D1DeviceContext> dc;
    ComPtr<ID2D1DeviceContext5> dc5;
    if (FAILED(hr) || FAILED(d3d.As(&dxgi)) || FAILED(D2D1CreateDevice(dxgi.Get(), nullptr, &device)) ||
        FAILED(device->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &dc)) || FAILED(dc.As(&dc5))) {
        *why = L"cannot be drawn: Direct2D's SVG support is not available";
        return false;
    }
    ComPtr<IStream> stream;
    stream.Attach(SHCreateMemStream(bytes.data(), (UINT)bytes.size()));
    ComPtr<ID2D1SvgDocument> doc;
    ComPtr<ID2D1SvgElement> root;
    if (stream && SUCCEEDED(dc5->CreateSvgDocument(stream.Get(), D2D1::SizeF((float)side, (float)side), &doc)))
        doc->GetRoot(&root);
    if (!root) {
        *why = L"is not an SVG Direct2D can read";
        return false;
    }
    // Its own size: the view box, or failing that its width and height.
    float w = 0.0f, h = 0.0f;
    D2D1_SVG_VIEWBOX box{};
    const bool viewBox = SUCCEEDED(root->GetAttributeValue(L"viewBox", D2D1_SVG_ATTRIBUTE_POD_TYPE_VIEWBOX, &box, sizeof(box))) &&
                         box.width > 0.0f && box.height > 0.0f;
    if (viewBox) {
        w = box.width;
        h = box.height;
    } else {
        D2D1_SVG_LENGTH lw{}, lh{};
        if (SUCCEEDED(root->GetAttributeValue(L"width", D2D1_SVG_ATTRIBUTE_POD_TYPE_LENGTH, &lw, sizeof(lw))) &&
            SUCCEEDED(root->GetAttributeValue(L"height", D2D1_SVG_ATTRIBUTE_POD_TYPE_LENGTH, &lh, sizeof(lh))) &&
            lw.units == D2D1_SVG_LENGTH_UNITS_NUMBER && lh.units == D2D1_SVG_LENGTH_UNITS_NUMBER) {
            w = lw.value;
            h = lh.value;
        }
    }
    if (!(w > 0.0f && h > 0.0f && std::isfinite(w) && std::isfinite(h))) w = h = (float)side;
    const float scale = (float)side / std::max(w, h);
    const UINT ow = (UINT)std::clamp((int)std::lround(w * scale), 1, side);
    const UINT oh = (UINT)std::clamp((int)std::lround(h * scale), 1, side);
    // With a view box the document scales itself to the viewport; without one it is drawn scaled.
    if (viewBox) {
        doc->SetViewportSize(D2D1::SizeF((float)ow, (float)oh));
    } else {
        doc->SetViewportSize(D2D1::SizeF(w, h));
        dc->SetTransform(D2D1::Matrix3x2F::Scale(scale, scale));
    }
    const D2D1_PIXEL_FORMAT format = D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED);
    ComPtr<ID2D1Bitmap1> target, readable;
    const D2D1_BITMAP_PROPERTIES1 targetProps = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET, format);
    const D2D1_BITMAP_PROPERTIES1 readProps =
        D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_CPU_READ | D2D1_BITMAP_OPTIONS_CANNOT_DRAW, format);
    if (FAILED(dc->CreateBitmap(D2D1::SizeU(ow, oh), nullptr, 0, &targetProps, &target)) ||
        FAILED(dc->CreateBitmap(D2D1::SizeU(ow, oh), nullptr, 0, &readProps, &readable))) {
        *why = L"could not be drawn";
        return false;
    }
    dc->SetTarget(target.Get());
    dc->BeginDraw();
    dc->Clear(D2D1::ColorF(0, 0, 0, 0));
    dc5->DrawSvgDocument(doc.Get());
    hr = dc->EndDraw();
    dc->SetTarget(nullptr);
    D2D1_MAPPED_RECT map{};
    if (FAILED(hr) || FAILED(readable->CopyFromBitmap(nullptr, target.Get(), nullptr)) ||
        FAILED(readable->Map(D2D1_MAP_OPTIONS_READ, &map))) {
        *why = L"could not be drawn";
        return false;
    }
    out->width = (int)ow;
    out->height = (int)oh;
    out->bgra.resize((size_t)ow * oh * 4);
    for (UINT y = 0; y < oh; ++y) std::memcpy(out->bgra.data() + (size_t)y * ow * 4, map.bits + (size_t)y * map.pitch, (size_t)ow * 4);
    readable->Unmap();
    return true;
}

class Source : public alc::Images {
public:
    explicit Source(std::wstring dir) : dir_(std::move(dir)) {}

    bool Load(const std::wstring &asset, int *width, int *height, std::vector<uint8_t> *bgra) const override {
        if (!alc::IsAssetPath(asset)) return false;
        std::wstring path = dir_ + L"\\" + asset;
        std::replace(path.begin(), path.end(), L'/', L'\\');
        std::vector<uint8_t> bytes;
        image::Picture picture;
        std::wstring why;
        if (!secure::ReadFileBytes(path, &bytes, kMaxAssetBytes) || !DecodeAsset(asset, bytes, &picture, &why)) return false;
        *width = picture.width;
        *height = picture.height;
        *bgra = std::move(picture.bgra);
        return true;
    }

private:
    std::wstring dir_;
};

}  // namespace

bool DecodeAsset(const std::wstring &asset, const std::vector<uint8_t> &bytes, image::Picture *out, std::wstring *why) {
    *out = image::Picture();
    if (bytes.empty() || bytes.size() > kMaxAssetBytes) {
        *why = L"is empty or too large";
        return false;
    }
    if (IsSvg(asset)) return DrawSvg(bytes, std::min(kSvgSide, alc::kMaxImageSide), out, why);
    return image::DecodeImage(bytes.data(), bytes.size(), alc::kMaxImageSide, out, why) == image::Status::Ok;
}

std::shared_ptr<const alc::Images> SourceImages(const std::wstring &dir) { return std::make_shared<Source>(dir); }

}  // namespace animelogon
