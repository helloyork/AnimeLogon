// The logon screen's drawing of a plan without its windows, for tools and tests: the presenter and the
// component layer it draws with, each display read back as a picture. What plays and the other data are the
// samples previews show, spectra have settled at the sample sound's levels, and every component is in
// place. A video is at its first frame, a scene and a web wallpaper are their stills, unless Show gives a
// display another picture. A display can also be drawn as an HDR display shows it (DrawLit).
#pragma once

#include <windows.h>
#include <d3d10.h>
#include <d3d11.h>
#include <DirectXPackedVector.h>
#include <dxgi1_4.h>
#include <wrl/client.h>

#include <algorithm>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "animelogon/clock.h"
#include "animelogon/data.h"
#include "animelogon/gpu.h"
#include "animelogon/settings.h"
#include "animelogon/skinpreview.h"
#include "animelogon/spectrum.h"

#include "componentlayer.h"
#include "plan.h"
#include "player.h"
#include "presenter.h"

namespace offscreen {

class Screen {
public:
    bool Open(const plan::Plan &plan, const animelogon::Settings &settings, const animelogon::RegionalFormat &format, std::wstring *why) {
        if (FAILED(animelogon::gpu::DeviceForThisPerson(true, &device_, &context_)) || !presenter_.UseDevice(device_.Get()))
            return *why = L"no Direct3D device", false;
        // A video's decoder works on the device from threads of its own, as on the logon screen's
        // (Presenter::CreateDevice).
        Microsoft::WRL::ComPtr<ID3D10Multithread> shared;
        if (SUCCEEDED(device_.As(&shared))) shared->SetMultithreadProtected(TRUE);
        std::vector<Presenter::Target> targets;
        for (const plan::Display &d : plan.displays) targets.push_back({d.rect, d.canvas, d.wallpaper, d.showComponents});
        presenter_.SetTargets(targets);
        if (!layer_.Init(device_.Get())) return *why = L"no Direct2D device", false;
        layer_.SetSession(true, L"");
        FILETIME utc{};
        GetSystemTimeAsFileTime(&utc);
        layer_.SetData(animelogon::data::Sample((uint64_t)utc.dwHighDateTime << 32 | utc.dwLowDateTime));
        std::vector<std::vector<size_t>> perTarget(targets.size()), places(targets.size());
        std::map<std::wstring, size_t> byKey;
        for (size_t i = 0; i < plan.displays.size(); ++i)
            for (size_t n = 0; n < plan.displays[i].components.size(); ++n) {
                const plan::Component &c = plan.displays[i].components[n];
                auto it = byKey.find(c.key);
                if (it == byKey.end()) {
                    size_t index = 0;
                    if (c.format2 ? !layer_.Add(c.format2, settings.clock, format, &index, c.component)
                                  : !layer_.Add(c.drawing, settings.clock, format, &index))
                        return *why = c.key + L" could not be set up", false;
                    it = byKey.emplace(c.key, index).first;
                }
                perTarget[i].push_back(it->second);
                places[i].push_back(n);
            }
        layer_.Tick();
        // Long enough for every spectrum to have reached the sound's levels.
        animelogon::spectrum::Frame sound = animelogon::spectrum::Sample();
        for (int i = 0; i < 400; ++i) {
            sound.seconds = i * 0.1;
            layer_.SetAudio(sound);
        }
        // Every panel as it is once in, however long its entrance waits.
        layer_.SetEntrance(-1.0f);
        presenter_.SetComponents(&layer_, perTarget, places);
        for (const Presenter::Target &t : targets) {
            const plan::Wallpaper &w = t.wallpaper;
            if (w.hasStillParts)
                for (const std::wstring &part : w.stillParts)
                    if (!presenter_.LoadImageNow(part, part)) return *why = part + L" cannot be read", false;
            if (w.Covering() && w.hasStillCover)
                for (const std::wstring &cover : w.stillCovers)
                    if (!presenter_.LoadImageNow(cover, cover)) return *why = cover + L" cannot be read", false;
            for (const plan::Layer &l : w.layers) if (!l.shape.empty()) presenter_.RequestShape(l);
            for (const plan::Layer &l : w.layers) {
                if (l.shape.empty()) continue;
                std::wstring reason;
                while (presenter_.ImageStatus(l.shape, &reason) == Presenter::ImageState::Reading) Sleep(1);
            }
            Presenter::Picture p;
            if (w.source == plan::Source::Video) {
                auto &player = players_[w.id];
                if (!player) {
                    player = std::make_unique<VideoPlayer>();
                    std::wstring said;
                    const bool opened = w.hdr ? player->OpenHdr(w.path, device_.Get(), 0.0, {w.hdr, w.width, w.height}, 5000, &said)
                                              : player->Open(w.path, device_.Get(), nullptr);
                    if (!opened) return *why = L"the video cannot be opened" + (said.empty() ? std::wstring() : L" (" + said + L")"), false;
                }
                frames_.push_back(std::make_unique<VideoPlayer::Frame>());
                bool changed = false;
                const ULONGLONG until = GetTickCount64() + 15000;
                while (!player->FrameAt(0.0, frames_.back().get(), &changed) && GetTickCount64() < until) Sleep(2);
                p.kind = Presenter::Picture::Kind::Video;
                p.frame = frames_.back().get();
                p.videoW = player->width();
                p.videoH = player->height();
            } else if (w.source != plan::Source::None) {
                if (w.source != plan::Source::Gradient && !presenter_.LoadImageNow(w.path, w.path))
                    return *why = w.path + L" cannot be read", false;
                p.kind = Presenter::Picture::Kind::Wallpaper;
            }
            pictures_.push_back(p);
        }
        return true;
    }

    Presenter &presenter() { return presenter_; }
    void Show(size_t i, const Presenter::Picture &picture) { pictures_[i] = picture; }
    // The picture display `i` is drawn from: to give it back changed (Show).
    const Presenter::Picture &Shown(size_t i) const { return pictures_[i]; }

    bool Draw(size_t i, UINT width, UINT height, animelogon::Picture *out) {
        Microsoft::WRL::ComPtr<ID3D11Texture2D> target = Target(width, height), staging;
        if (!target || !presenter_.Draw(i, pictures_[i], 0.0f, target.Get())) return false;
        D3D11_TEXTURE2D_DESC d{};
        target->GetDesc(&d);
        d.BindFlags = 0;
        d.Usage = D3D11_USAGE_STAGING;
        d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        D3D11_MAPPED_SUBRESOURCE map{};
        if (FAILED(device_->CreateTexture2D(&d, nullptr, &staging))) return false;
        context_->CopyResource(staging.Get(), target.Get());
        if (FAILED(context_->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &map))) return false;
        out->width = width;
        out->height = height;
        out->bgra.resize((size_t)width * height * 4);
        for (UINT y = 0; y < height; ++y) memcpy(&out->bgra[(size_t)y * width * 4], (const uint8_t *)map.pData + (size_t)y * map.RowPitch, (size_t)width * 4);
        for (size_t k = 3; k < out->bgra.size(); k += 4) out->bgra[k] = 255;
        context_->Unmap(staging.Get(), 0);
        return true;
    }

    // Display `i` as a window on an HDR display shows it (Presenter::DrawLit): its swap chain's scRGB at an SDR
    // white of `sdrWhite` nits, read back as floats, R G B A for each pixel.
    bool DrawLit(size_t i, UINT width, UINT height, float sdrWhite, std::vector<float> *rgba) {
        Microsoft::WRL::ComPtr<ID3D11Texture2D> target = Target(width, height, DXGI_FORMAT_R16G16B16A16_FLOAT), staging;
        if (!target || !presenter_.DrawLit(i, pictures_[i], 0.0f, sdrWhite, target.Get())) return false;
        D3D11_TEXTURE2D_DESC d{};
        target->GetDesc(&d);
        d.BindFlags = 0;
        d.Usage = D3D11_USAGE_STAGING;
        d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        D3D11_MAPPED_SUBRESOURCE map{};
        if (FAILED(device_->CreateTexture2D(&d, nullptr, &staging))) return false;
        context_->CopyResource(staging.Get(), target.Get());
        if (FAILED(context_->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &map))) return false;
        rgba->resize((size_t)width * height * 4);
        for (UINT y = 0; y < height; ++y) {
            const auto *row = reinterpret_cast<const DirectX::PackedVector::HALF *>((const uint8_t *)map.pData + (size_t)y * map.RowPitch);
            for (size_t k = 0; k < (size_t)width * 4; ++k) (*rgba)[(size_t)y * width * 4 + k] = DirectX::PackedVector::XMConvertHalfToFloat(row[k]);
        }
        context_->Unmap(staging.Get(), 0);
        return true;
    }

    // The median of what the graphics card takes to draw display `i`, in milliseconds.
    double Time(size_t i, UINT width, UINT height, int frames) {
        const Microsoft::WRL::ComPtr<ID3D11Texture2D> target = Target(width, height);
        std::vector<double> took;
        for (int f = 0; target && f < frames + 10; ++f) {
            Microsoft::WRL::ComPtr<ID3D11Query> disjoint, from, to;
            D3D11_QUERY_DESC q{D3D11_QUERY_TIMESTAMP_DISJOINT, 0};
            device_->CreateQuery(&q, &disjoint);
            q.Query = D3D11_QUERY_TIMESTAMP;
            device_->CreateQuery(&q, &from);
            device_->CreateQuery(&q, &to);
            context_->Begin(disjoint.Get());
            context_->End(from.Get());
            presenter_.Draw(i, pictures_[i], 0.0f, target.Get());
            context_->End(to.Get());
            context_->End(disjoint.Get());
            D3D11_QUERY_DATA_TIMESTAMP_DISJOINT clock{};
            UINT64 a = 0, b = 0;
            while (context_->GetData(disjoint.Get(), &clock, sizeof(clock), 0) == S_FALSE) Sleep(0);
            while (context_->GetData(from.Get(), &a, sizeof(a), 0) == S_FALSE) Sleep(0);
            while (context_->GetData(to.Get(), &b, sizeof(b), 0) == S_FALSE) Sleep(0);
            // The first ones make the textures and shaders ready.
            if (f >= 10 && !clock.Disjoint && clock.Frequency) took.push_back(1000.0 * (double)(b - a) / (double)clock.Frequency);
        }
        if (took.empty()) return -1.0;
        std::sort(took.begin(), took.end());
        return took[took.size() / 2];
    }

    // How much of the graphics card's memory this process has in use, in bytes: of a card that shares the
    // computer's, of that. 0 when it cannot be told.
    uint64_t Memory() const {
        Microsoft::WRL::ComPtr<IDXGIDevice> device;
        Microsoft::WRL::ComPtr<IDXGIAdapter> adapter;
        Microsoft::WRL::ComPtr<IDXGIAdapter3> card;
        if (!device_ || FAILED(device_.As(&device)) || FAILED(device->GetAdapter(&adapter)) || FAILED(adapter.As(&card))) return 0;
        uint64_t used = 0;
        for (const DXGI_MEMORY_SEGMENT_GROUP group : {DXGI_MEMORY_SEGMENT_GROUP_LOCAL, DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL}) {
            DXGI_QUERY_VIDEO_MEMORY_INFO info{};
            if (SUCCEEDED(card->QueryVideoMemoryInfo(0, group, &info))) used += info.CurrentUsage;
        }
        return used;
    }

private:
    Microsoft::WRL::ComPtr<ID3D11Texture2D> Target(UINT width, UINT height, DXGI_FORMAT format = DXGI_FORMAT_B8G8R8A8_UNORM) {
        D3D11_TEXTURE2D_DESC d{};
        d.Width = width;
        d.Height = height;
        d.MipLevels = d.ArraySize = 1;
        d.Format = format;
        d.SampleDesc.Count = 1;
        d.BindFlags = D3D11_BIND_RENDER_TARGET;
        Microsoft::WRL::ComPtr<ID3D11Texture2D> t;
        device_->CreateTexture2D(&d, nullptr, &t);
        return t;
    }

    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context_;
    Presenter presenter_;
    ComponentLayer layer_;
    std::map<std::wstring, std::unique_ptr<VideoPlayer>> players_;
    std::vector<std::unique_ptr<VideoPlayer::Frame>> frames_;
    std::vector<Presenter::Picture> pictures_;
};

}  // namespace offscreen
