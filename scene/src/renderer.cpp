#include "renderer.h"
#include "effects.h"
#include "lottie.h"
#include "particles.h"
#include "texencode.h"
#include "liveupdates.h"
#include <d3d11shader.h>
#include <dxgi1_3.h>
#include <psapi.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <functional>
#include <list>
#include <map>
#include "animelogon/bitmap.h"
#include "animelogon/skin.h"
#include "animelogon/text.h"
#include "animelogon/texture.h"
// The renderer's own shaders (shaders/*.hlsl), compiled when the program is built.
#include "scene_draw_ps.h"
#include "scene_draw_vs.h"
#include "scene_fullscreen_vs.h"
using Microsoft::WRL::ComPtr;
namespace animelogon::scene {
namespace sg = scenegraph;
namespace {
constexpr double kPi = 3.14159265358979323846;

struct DrawConstants {
    float toCanvas0[4]{}, toCanvas1[4]{}, fromCanvas0[4]{}, fromCanvas1[4]{};
    float canvas[4]{};
    float sourceRect[4]{1, 1, 0, 0}, maskRect[4]{1, 1, 0, 0};
    float maskMap[4]{1, 1, 0, 0};
    float color[4]{};
    float stops[8][4]{};
    float stopAt[8]{};
    float opacity = 1, mode = 0, useMask = 0, stopCount = 0;
    float gradient = 0, premultiplied = 1, whole = 0, unused = 0;
};
enum Mode { kTexture = 0, kColor = 1, kGradient = 2, kLayer = 3 };

// x' = a x + c y + e, y' = b x + d y + f.
struct Affine {
    double a = 1, b = 0, c = 0, d = 1, e = 0, f = 0;
};
Affine operator*(const Affine &m, const Affine &n) {
    return {m.a * n.a + m.c * n.b, m.b * n.a + m.d * n.b, m.a * n.c + m.c * n.d, m.b * n.c + m.d * n.d,
            m.a * n.e + m.c * n.f + m.e, m.b * n.e + m.d * n.f + m.f};
}
Affine Move(double x, double y) { return {1, 0, 0, 1, x, y}; }
Affine Scale(double x, double y) { return {x, 0, 0, y, 0, 0}; }
Affine Turn(double degrees) {
    const double r = degrees * kPi / 180, c = std::cos(r), s = std::sin(r);
    return {c, s, -s, c, 0, 0};
}
Affine Inverse(const Affine &m) {
    const double det = m.a * m.d - m.b * m.c;
    if (std::abs(det) < 1e-12) return {0, 0, 0, 0, -1, -1};
    const double a = m.d / det, b = -m.b / det, c = -m.c / det, d = m.a / det;
    return {a, b, c, d, -(a * m.e + c * m.f), -(b * m.e + d * m.f)};
}

using Size = sg::Size;

bool Fail(std::wstring *why, const std::wstring &s) { if (why) *why = s; return false; }
// One frame's timing queries: the graphics card's timestamps around its work, and an event for
// when the work is finished. Any of them may be missing on a card that does not give it.
struct Timing {
    ComPtr<ID3D11Query> disjoint, begin, end, done;
    bool issued = false;
};
// The graphics card's time for a frame it has finished, in milliseconds. S_FALSE while the card
// is still at it (or never answers); S_OK with `*ms` when it is known; E_FAIL when the frame
// finished but cannot be timed: no timestamps, or the card's clock changed while it drew, as
// power management on laptops and integrated cards does.
HRESULT GpuTime(ID3D11DeviceContext *context, const Timing &t, UINT flags, float *ms) {
    if (!t.disjoint || !t.begin || !t.end) return E_FAIL;
    D3D11_QUERY_DATA_TIMESTAMP_DISJOINT clock{};
    const HRESULT hr = context->GetData(t.disjoint.Get(), &clock, sizeof(clock), flags);
    if (hr != S_OK) return hr == S_FALSE ? S_FALSE : E_FAIL;
    UINT64 begin = 0, end = 0;
    if (clock.Disjoint || !clock.Frequency || context->GetData(t.begin.Get(), &begin, sizeof(begin), flags) != S_OK ||
        context->GetData(t.end.Get(), &end, sizeof(end), flags) != S_OK || end < begin)
        return E_FAIL;
    *ms = (float)((end - begin) * 1000.0 / clock.Frequency);
    return S_OK;
}
std::array<float, 4> At(const std::map<std::wstring, std::array<float, 4>> &values, const wchar_t *key) {
    const auto it = values.find(key);
    return it == values.end() ? std::array<float, 4>{} : it->second;
}
}  // namespace

struct Renderer::State {
    struct Texture {
        ComPtr<ID3D11Texture2D> texture;
        ComPtr<ID3D11ShaderResourceView> view;
        ComPtr<ID3D11RenderTargetView> target;
        int width = 0, height = 0;
        float u = 1, v = 1;          // the used part, as a fraction of the texture
        double usedW = 0, usedH = 0;  // the picture's own size in points
        // The part of the picture's box the used part covers (x, y, width, height as fractions of
        // it): less than all of it for a picture whose transparent margins were cut away.
        float crop[4]{0, 0, 1, 1};
        bool premultiplied = true;
        bool cover = false;  // a picture the user chose: cropped to cover the box it is drawn in
    };
    struct Source {
        File *file = nullptr;
        texture::Info info;
        std::vector<texture::Level> levels;
        uint32_t skip = 0;
        Texture *into = nullptr;
    };
    sg::Document d;
    Files files;
    int width = 0, height = 0;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11VertexShader> drawVs, fullScreenVs;
    ComPtr<ID3D11PixelShader> drawPs;
    ComPtr<ID3D11Buffer> drawConstants, shaderConstants;
    ComPtr<ID3D11SamplerState> sampler;
    ComPtr<ID3D11BlendState> blends[4];
    ComPtr<ID3D11BlendState> opaque;
    // Mirrored nodes (a negative scale) turn their quad over, so nothing is culled.
    ComPtr<ID3D11RasterizerState> raster;
    std::map<std::wstring, Texture> pictures;               // images, masks and video first frames by asset id
    std::map<std::wstring, std::vector<Texture>> sequences;  // frame sequences
    std::map<std::wstring, Texture> chosen;                  // pictures the user chose, by <image> setting id
    std::list<std::pair<std::wstring, File>> chosenFiles;    // their textures as texture files, by setting id
    std::map<std::wstring, std::unique_ptr<Lottie>> lotties;
    std::map<std::wstring, ComPtr<ID3D11PixelShader>> shaders;
    std::map<const sg::Node *, Texture> drawn;  // Lottie and shader layers, drawn for this frame
    std::vector<Surface> layers;                 // offscreen targets for isolated groups, one per depth
    // A node with effects is drawn into its own picture, its box with a margin around it for what
    // the effects move outward, and the effects run over that. The picture is kept while nothing
    // it depends on changes, so a still node with effects costs one composite a frame.
    struct Effected {
        Surface picture;
        std::string key;
        int width = 0, height = 0, margin = 0;
        bool handedOn = false;  // the surface was an earlier document's node's
    };
    std::map<const sg::Node *, Effected> effected;
    Surface scratch;
    EffectChain chain;
    std::map<std::wstring, MaskView> masks;
    RenderQuality quality = RenderQuality::Auto;
    int soft = 2;  // the coarsest resolution divisor blurs, glows and rays work at this frame
    ParticleDrawer particles;
    int particlePercent = 100;  // the user's particle density setting
    double density = 1;         // the share of particles born this frame, the low quality halving it
    Texture videoPicture;
    Texture canvas;
    ComPtr<ID3D11Texture2D> videoTexture;
    ComPtr<ID3D11ShaderResourceView> videoView;
    std::wstring videoId;
    uint64_t textureBytes = 0;
    uint32_t reduced = 0;
    std::string lastKey;
    // Frames are timed in turn through a few sets of queries, so the main loop reads a frame's
    // time back a few frames later instead of waiting for the card.
    std::array<Timing, 4> timings;
    size_t timing = 0;  // the set the next frame uses; the oldest one issued
    float gpuMs = 0;    // the card's time for the newest frame read back
    const Inputs *in = nullptr;
    // A scene being made (OpenDraft): its pictures and masks by the parent's numbers, and which of
    // them the document shown names. `pictures` holds the same textures by asset id.
    struct Draft {
        Texture picture;  // no texture when the card refused it, `why` saying so
        bool mask = false;
        bool stale = false;      // its smaller levels are yet to be made from the largest
        uint32_t edition = 1;    // counts the changes of its pixels, for the keys below
        std::wstring why;
    };
    bool live = false;
    std::map<uint32_t, Draft> drafts;
    std::map<std::wstring, uint32_t> bound;
    std::vector<uint8_t> weighted;  // Fill's rows, the colours weighted by the alpha

    // Pixels handed to the card stay in this process's memory, which its job limits, until the card has
    // copied them: after every 64 MB of them, waits until it has.
    ComPtr<ID3D11Query> copied;
    uint64_t uncopied = 0;
    void Uploaded(uint64_t bytes) {
        if ((uncopied += bytes) < (64ull << 20)) return;
        uncopied = 0;
        Finish();
    }
    // Waits until the card has done everything it was given.
    void Finish() {
        const D3D11_QUERY_DESC event{D3D11_QUERY_EVENT, 0};
        if (!copied && FAILED(device->CreateQuery(&event, &copied))) { context->Flush(); return; }
        context->End(copied.Get());
        context->Flush();
        // Most often it is done at once. After that the wait gives up the processor altogether: the
        // driver's own threads need it to get on, and on a busy PC would not have it from a loop.
        const auto since = std::chrono::steady_clock::now();
        while (context->GetData(copied.Get(), nullptr, 0, 0) == S_FALSE) {
            const auto waited = std::chrono::steady_clock::now() - since;
            if (waited > std::chrono::milliseconds(1500)) break;
            Sleep(waited > std::chrono::milliseconds(3) ? 1 : 0);
        }
    }
    // Pictures let go of take their memory until the card is done with the frames that showed them.
    // With much of it outstanding, more is asked for only once it is back: otherwise states following
    // one another quickly are all in memory at once.
    // The driver keeps some of it longer still. It is told to give that back only when this process
    // nears the memory it may have with `bytes` more: on a busy PC that can take seconds, since the
    // driver leaves it to threads that run when all else rests.
    uint64_t released = 0;
    void Reclaim(uint64_t bytes) {
        if (released < (128ull << 20)) return;
        released = 0;
        Finish();
        context->Flush();
        PROCESS_MEMORY_COUNTERS memory{};
        ComPtr<IDXGIDevice3> dxgi;
        if (K32GetProcessMemoryInfo(GetCurrentProcess(), &memory, sizeof(memory)) && memory.PagefileUsage + bytes > ipc::kLiveMemory * 6 / 10 &&
            SUCCEEDED(device.As(&dxgi))) dxgi->Trim();
    }
    void Settle(Draft *draft) {
        if (!draft->stale || !draft->picture.view) return;
        context->GenerateMips(draft->picture.view.Get());
        draft->stale = false;
    }
    // What a key says about an asset whose pixels can change while the scene is drawn.
    void Edition(const std::wstring &asset, std::string *key) const {
        if (!live || asset.empty()) return;
        const auto b = bound.find(asset);
        const auto it = b == bound.end() ? drafts.end() : drafts.find(b->second);
        if (it != drafts.end()) key->append((const char *)&it->second.edition, sizeof(it->second.edition));
    }
    // Gives the pictures of nodes with effects to the same nodes of the next document -- by id, or by
    // place among those without one -- so that an edit does not make them anew. Only the textures go
    // over: everything is drawn again.
    void HandOn(const sg::Document &next) {
        std::vector<const sg::Node *> before, after;
        const std::function<void(const std::vector<sg::Node> &, std::vector<const sg::Node *> *)> walk =
            [&](const std::vector<sg::Node> &nodes, std::vector<const sg::Node *> *out) {
                for (const auto &n : nodes) { out->push_back(&n); walk(n.children, out); }
            };
        walk(d.nodes, &before);
        walk(next.nodes, &after);
        std::map<const sg::Node *, Effected> kept;
        for (size_t i = 0; i < after.size(); ++i) {
            const sg::Node *old = nullptr;
            if (after[i]->id.empty()) old = i < before.size() && before[i]->id.empty() ? before[i] : nullptr;
            else for (const auto *b : before) if (b->id == after[i]->id) old = b;
            const auto it = old ? effected.find(old) : effected.end();
            if (it == effected.end() || after[i]->effects.empty()) continue;
            Effected e;
            e.picture = std::move(it->second.picture);
            e.handedOn = true;
            kept[after[i]] = std::move(e);
            effected.erase(it);
        }
        effected = std::move(kept);
    }

    bool Make(Texture *t, int w, int h) {
        if (t->width == w && t->height == h && t->texture) return true;
        *t = Texture{};
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = w; desc.Height = h; desc.MipLevels = desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM; desc.SampleDesc.Count = 1;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        if (FAILED(device->CreateTexture2D(&desc, nullptr, &t->texture)) ||
            FAILED(device->CreateShaderResourceView(t->texture.Get(), nullptr, &t->view)) ||
            FAILED(device->CreateRenderTargetView(t->texture.Get(), nullptr, &t->target))) return false;
        t->width = w; t->height = h; t->usedW = w; t->usedH = h;
        return true;
    }
    // The top-left w x h of a surface, as a target to draw into and a picture to read.
    static Texture View(const Surface &s, int w, int h) {
        Texture t;
        t.texture = s.texture; t.view = s.view; t.target = s.target;
        t.width = w; t.height = h; t.u = (float)w / s.width; t.v = (float)h / s.height;
        t.usedW = w; t.usedH = h;
        return t;
    }
    static uint64_t BytesFrom(const Source &s) {
        uint64_t n = 0;
        for (size_t i = s.skip; i < s.levels.size(); ++i) n += s.levels[i].bytes;
        return n;
    }
    bool Create(const Source &s, std::wstring *why) {
        const auto &top = s.levels[s.skip];
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = top.width; desc.Height = top.height;
        desc.MipLevels = (UINT)(s.levels.size() - s.skip); desc.ArraySize = 1;
        desc.Format = s.info.format == texture::Format::Bc7 ? DXGI_FORMAT_BC7_UNORM :
                      s.info.format == texture::Format::Bc4 ? DXGI_FORMAT_BC4_UNORM : DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.SampleDesc.Count = 1; desc.Usage = D3D11_USAGE_IMMUTABLE; desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        std::vector<D3D11_SUBRESOURCE_DATA> data;
        for (size_t i = s.skip; i < s.levels.size(); ++i)
            data.push_back({s.file->bytes.data() + s.levels[i].offset, s.levels[i].rowPitch, (UINT)s.levels[i].bytes});
        Texture &t = *s.into;
        if (FAILED(device->CreateTexture2D(&desc, data.data(), &t.texture)) ||
            FAILED(device->CreateShaderResourceView(t.texture.Get(), nullptr, &t.view)))
            return Fail(why, L"cannot create a scene texture");
        t.width = top.width; t.height = top.height;
        t.u = (float)s.info.usedWidth / s.info.width; t.v = (float)s.info.usedHeight / s.info.height;
        // A scene lays a picture out by its own size, however much of it the texture keeps.
        t.usedW = s.info.PictureWidth(); t.usedH = s.info.PictureHeight();
        if (!s.info.Whole()) {
            t.crop[0] = (float)((double)s.info.cropX / t.usedW); t.crop[1] = (float)((double)s.info.cropY / t.usedH);
            t.crop[2] = (float)((double)s.info.cropWidth / t.usedW); t.crop[3] = (float)((double)s.info.cropHeight / t.usedH);
        }
        t.premultiplied = s.info.premultiplied || s.info.format == texture::Format::Bc4;
        return true;
    }
    // Gives a file's memory back, which emptying it alone would not.
    static void Release(File *file) { std::vector<uint8_t>().swap(file->bytes); }
    File *FileNamed(const std::wstring &name) {
        for (File &f : files) if (f.name == name) return &f;
        return nullptr;
    }
    // Every texture, with the finest levels of the largest ones left out until they fit the limit.
    bool Textures(int videoMemory, std::wstring *why) {
        std::vector<Source> sources;
        auto add = [&](const std::wstring &name, Texture *into) {
            Source s;
            s.file = FileNamed(name);
            s.into = into;
            if (!s.file || !texture::Read(s.file->bytes.data(), s.file->bytes.size(), &s.info, &s.levels, why))
                return Fail(why, L"missing or invalid texture " + name);
            sources.push_back(std::move(s));
            return true;
        };
        // A picture the user chose for an <image> setting comes as a bitmap: made a texture here, in
        // the sandbox, and counted with the rest. It is kept uncompressed: compressing a 4K picture
        // takes half a second on a fast card and more on integrated graphics, time a lock screen
        // waiting for the scene's first frame does not have.
        for (const auto &setting : d.settings) {
            File *f = setting.image ? FileNamed(sg::ChosenName(setting.base.id)) : nullptr;
            int w = 0, h = 0;
            if (!f || !bitmap::ReadSize(f->bytes.data(), f->bytes.size(), f->bytes.size(), &w, &h)) continue;
            std::vector<uint8_t> tex;
            std::wstring encodeWhy;
            if (!EncodeTexture(device.Get(), f->bytes.data() + bitmap::kHeaderBytes, (uint32_t)w, (uint32_t)h, (size_t)w * 4,
                               TextureKind::Exact, &tex, &encodeWhy)) continue;
            chosenFiles.push_back({setting.base.id, File{sg::ChosenName(setting.base.id), std::move(tex)}});
            Release(f);
        }
        for (auto &[id, cf] : chosenFiles) {
            Source s;
            s.file = &cf;
            s.into = &chosen[id];
            if (!texture::Read(cf.bytes.data(), cf.bytes.size(), &s.info, &s.levels, why)) return false;
            sources.push_back(std::move(s));
        }
        for (const auto &a : d.assets) {
            if (a.kind == sg::AssetKind::Image || a.kind == sg::AssetKind::Mask) {
                if (!add(L"textures/" + a.id + L".tex", &pictures[a.id])) return false;
            } else if (a.kind == sg::AssetKind::Video) {
                if (!add(sg::PosterName(a), &pictures[a.id])) return false;
                videoId = a.id;
            } else if (a.kind == sg::AssetKind::Frames) {
                auto &list = sequences[a.id];
                list.resize(a.files.size());
                for (size_t i = 0; i < a.files.size(); ++i)
                    if (!add(L"textures/" + a.id + L"-" + std::to_wstring(i) + L".tex", &list[i])) return false;
            }
        }
        uint64_t limit = (uint64_t)videoMemory << 20;
        if (!videoMemory) {
            ComPtr<IDXGIDevice> dxgi;
            ComPtr<IDXGIAdapter> adapter;
            DXGI_ADAPTER_DESC desc{};
            const bool modest = SUCCEEDED(device.As(&dxgi)) && SUCCEEDED(dxgi->GetAdapter(&adapter)) &&
                SUCCEEDED(adapter->GetDesc(&desc)) && desc.DedicatedVideoMemory < (2ull << 30);
            limit = (modest ? 256ull : 512ull) << 20;
        }
        uint64_t total = 0;
        for (const auto &s : sources) total += BytesFrom(s);
        while (total > limit) {
            Source *largest = nullptr;
            for (auto &s : sources) {
                // A block-compressed texture's finest level must stay a whole number of blocks.
                if (s.skip + 1 >= s.levels.size() || s.levels[s.skip + 1].width % 4 || s.levels[s.skip + 1].height % 4) continue;
                if (!largest || BytesFrom(s) > BytesFrom(*largest)) largest = &s;
            }
            if (!largest) break;
            total -= largest->levels[largest->skip].bytes;
            ++largest->skip;
            ++reduced;
        }
        textureBytes = total;
        // Each file goes as soon as its texture is made: a large scene's files and textures together
        // would not fit the memory this process may have.
        for (const auto &s : sources) {
            if (!Create(s, why)) return false;
            Uploaded(BytesFrom(s));
            Release(s.file);
        }
        for (auto &[id, t] : chosen) t.cover = true;
        return true;
    }

    // A layer's own content size: its picture's, its frame sequence's first frame's, its Lottie's.
    Size Own(const sg::Placed &p) const {
        if (const auto it = pictures.find(p.source); it != pictures.end()) return {it->second.usedW, it->second.usedH};
        if (const auto it = sequences.find(p.source); it != sequences.end() && !it->second.empty())
            return {it->second[0].usedW, it->second[0].usedH};
        if (const auto it = lotties.find(p.source); it != lotties.end()) return {it->second->Width(), it->second->Height()};
        return {};
    }
    const sg::OwnSize ownSize = [this](const sg::Placed &p) { return Own(p); };
    // The layout rules (scenegraph.h), which the importer also reckons how large pictures appear by.
    Size Natural(const sg::Placed &p, Size parent) const { return sg::Natural(p, parent, ownSize); }
    Size BoxOf(const sg::Placed &p, double w, double h, Size parent) const { return sg::BoxOf(p, w, h, parent, ownSize); }
    // Where a node's box goes in its parent: placed by its anchor (or centred when it fills the
    // parent), then scaled and turned about its pivot.
    Affine Place(const sg::Placed &p, Size box, Size parent, double unit) const {
        double left, top;
        if (p.full) { left = (parent.w - box.w) / 2; top = (parent.h - box.h) / 2; }
        else { left = p.x * unit - (p.anchor % 3) * .5 * box.w; top = p.y * unit - (p.anchor / 3) * .5 * box.h; }
        const double px = p.pivotX * box.w, py = p.pivotY * box.h;
        return Move(left + px, top + py) * Turn(p.rotation) * Scale(p.scaleX, p.scaleY) * Move(-px, -py);
    }

    void Bind(const Texture &target) {
        D3D11_VIEWPORT vp{0, 0, (float)target.width, (float)target.height, 0, 1};
        context->RSSetViewports(1, &vp);
        ID3D11RenderTargetView *rtv = target.target.Get();
        context->OMSetRenderTargets(1, &rtv, nullptr);
        context->RSSetState(raster.Get());
    }
    void Quad(const Texture &target, const DrawConstants &c, sg::Blend blend, ID3D11ShaderResourceView *picture, ID3D11ShaderResourceView *mask) {
        context->UpdateSubresource(drawConstants.Get(), 0, nullptr, &c, 0, 0);
        Bind(target);
        context->IASetInputLayout(nullptr);
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
        context->VSSetShader(drawVs.Get(), nullptr, 0);
        context->PSSetShader(drawPs.Get(), nullptr, 0);
        ID3D11Buffer *cb = drawConstants.Get();
        context->VSSetConstantBuffers(0, 1, &cb);
        context->PSSetConstantBuffers(0, 1, &cb);
        ID3D11SamplerState *s = sampler.Get();
        context->PSSetSamplers(0, 1, &s);
        ID3D11ShaderResourceView *views[2]{picture, mask};
        context->PSSetShaderResources(0, 2, views);
        const float factor[4]{};
        context->OMSetBlendState(blends[(int)blend].Get(), factor, 0xFFFFFFFF);
        context->Draw(4, 0);
        ID3D11ShaderResourceView *none[2]{};
        context->PSSetShaderResources(0, 2, none);
    }
    static void Corners(DrawConstants *c, const Affine &q, const Texture &target) {
        const float t0[4]{(float)q.a, (float)q.c, (float)q.e, 0}, t1[4]{(float)q.b, (float)q.d, (float)q.f, 0};
        std::copy(t0, t0 + 4, c->toCanvas0); std::copy(t1, t1 + 4, c->toCanvas1);
        c->canvas[0] = (float)target.width; c->canvas[1] = (float)target.height;
    }
    void Mask(DrawConstants *c, const std::wstring &mask, ID3D11ShaderResourceView **view) {
        const auto it = mask.empty() ? pictures.end() : pictures.find(mask);
        if (it == pictures.end()) return;
        c->useMask = 1; c->maskRect[0] = it->second.u; c->maskRect[1] = it->second.v;
        *view = it->second.view.Get();
    }
    // Whether a quad lands on the target at all.
    static bool Visible(const Affine &q, const Texture &target) {
        double x0 = 1e30, y0 = 1e30, x1 = -1e30, y1 = -1e30;
        const double corners[4][2]{{0, 0}, {1, 0}, {0, 1}, {1, 1}};
        for (const auto &corner : corners) {
            const double u = corner[0], v = corner[1];
            const double x = q.a * u + q.c * v + q.e, y = q.b * u + q.d * v + q.f;
            x0 = std::min(x0, x); y0 = std::min(y0, y); x1 = std::max(x1, x); y1 = std::max(y1, y);
        }
        return x1 > 0 && y1 > 0 && x0 < target.width && y0 < target.height;
    }
    // The pixel size a box covers on the canvas, for what is drawn on the processor or by a shader.
    static std::pair<int, int> Pixels(const Affine &q, const Texture &target) {
        const double w = std::hypot(q.a, q.b), h = std::hypot(q.c, q.d);
        const double cap = 2.0 * std::max(target.width, target.height);
        return {(int)std::clamp(std::ceil(w), 1.0, std::min(cap, 4096.0)), (int)std::clamp(std::ceil(h), 1.0, std::min(cap, 4096.0))};
    }

    // What a layer shows: a texture view and its used part, drawing a Lottie or shader layer first.
    bool LayerPicture(const sg::Placed &p, const Affine &q, const Texture &target, const Texture **out, std::wstring *why) {
        // Bound to an <image> setting the user chose a picture for: that picture.
        if (const auto *raw = p.node->Find(L"source"); raw && raw->size() > 1 && (*raw)[0] == L'$')
            if (const auto it = chosen.find(raw->substr(1)); it != chosen.end() && it->second.view) { *out = &it->second; return true; }
        if (p.source == videoId && videoView) {
            videoPicture.view = videoView; videoPicture.u = videoPicture.v = 1; videoPicture.premultiplied = true;
            *out = &videoPicture;
            return true;
        }
        if (const auto it = pictures.find(p.source); it != pictures.end()) { *out = &it->second; return true; }
        if (const auto it = sequences.find(p.source); it != sequences.end()) {
            *out = &it->second[std::clamp<size_t>((size_t)std::max(0, p.frame), 0, it->second.size() - 1)];
            return true;
        }
        const auto [w, h] = Pixels(q, target);
        if (const auto it = lotties.find(p.source); it != lotties.end()) {
            std::map<std::wstring, std::array<float, 4>> slots;
            for (const auto &[k, v] : p.values) if (k.rfind(L"slot.", 0) == 0) slots[k.substr(5)] = v;
            bool changed = false;
            Texture &t = drawn[p.node];
            const bool fresh = t.width != w || t.height != h;
            if (!it->second->Draw(slots, p.localTime, w, h, &changed, why)) return false;
            if (fresh) {
                t = Texture{};
                D3D11_TEXTURE2D_DESC desc{};
                desc.Width = w; desc.Height = h; desc.MipLevels = desc.ArraySize = 1;
                desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM; desc.SampleDesc.Count = 1; desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                if (FAILED(device->CreateTexture2D(&desc, nullptr, &t.texture)) ||
                    FAILED(device->CreateShaderResourceView(t.texture.Get(), nullptr, &t.view))) return Fail(why, L"cannot allocate a Lottie texture");
                t.width = w; t.height = h; t.premultiplied = true;
            }
            if (changed || fresh) context->UpdateSubresource(t.texture.Get(), 0, nullptr, it->second->Pixels(), w * 4, 0);
            *out = &t;
            return true;
        }
        if (const auto it = shaders.find(p.source); it != shaders.end()) {
            Texture &t = drawn[p.node];
            if (!Make(&t, w, h)) return Fail(why, L"cannot allocate a shader layer");
            t.premultiplied = false;
            const ShaderConstants c = ShaderInputs(in->data, p.localTime, w, h, p.values, L"param.");
            context->UpdateSubresource(shaderConstants.Get(), 0, nullptr, &c, 0, 0);
            Bind(t);
            const float factor[4]{};
            context->OMSetBlendState(opaque.Get(), factor, 0xFFFFFFFF);
            context->IASetInputLayout(nullptr);
            context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            context->VSSetShader(fullScreenVs.Get(), nullptr, 0);
            context->PSSetShader(it->second.Get(), nullptr, 0);
            ID3D11Buffer *cb = shaderConstants.Get();
            context->PSSetConstantBuffers(0, 1, &cb);
            ID3D11SamplerState *s = sampler.Get();
            context->PSSetSamplers(0, 1, &s);
            context->Draw(3, 0);
            *out = &t;
            return true;
        }
        *out = nullptr;  // a picture the user chose from the library, not yet handed to the renderer
        return true;
    }

    // Draws `p` onto `target`; `parent` maps the node's parent units onto the canvas.
    bool DrawNode(const sg::Placed &p, const Affine &parent, Size parentBox, double unit, size_t depth, const Texture &target, std::wstring *why) {
        if (p.opacity <= 0) return true;
        const Size box = BoxOf(p, p.width * unit, p.height * unit, parentBox);
        if (box.w <= 0 || box.h <= 0) return true;
        const Affine m = parent * Place(p, box, parentBox, unit);
        if (!p.effects.empty()) return DrawEffected(p, m, box, parentBox, depth, target, why);
        return DrawContent(p, m, box, parentBox, depth, target, {p.opacity, p.blend, &p.mask}, why);
    }

    // How a node's content lands on what is below it.
    struct Look {
        float opacity = 1;
        sg::Blend blend = sg::Blend::Normal;
        const std::wstring *mask = nullptr;
        bool Plain() const { return opacity >= 1 && blend == sg::Blend::Normal && (!mask || mask->empty()); }
    };

    // Draws what `p` shows, its box (box.w x box.h in its own units) carried onto `target` by `m`.
    bool DrawContent(const sg::Placed &p, const Affine &m, Size box, Size parentBox, size_t depth, const Texture &target, const Look &look,
                     std::wstring *why) {
        const Affine q = m * Scale(box.w, box.h);
        const std::wstring none;
        const std::wstring &maskId = look.mask ? *look.mask : none;
        if (p.node->kind == sg::NodeKind::Group) {
            const Size content = Natural(p, parentBox);
            const Affine inner = m * Scale(box.w / content.w, box.h / content.h);
            if (look.Plain()) {
                for (const auto &c : p.children) if (!DrawNode(c, inner, content, 1, depth, target, why)) return false;
                return true;
            }
            if (depth >= layers.size()) return Fail(why, L"groups are nested too deeply");
            if (!layers[depth].Fit(device.Get(), target.width, target.height)) return Fail(why, L"cannot allocate a group layer");
            const Texture layer = View(layers[depth], target.width, target.height);
            const float clear[4]{};
            context->ClearRenderTargetView(layer.target.Get(), clear);
            for (const auto &c : p.children) if (!DrawNode(c, inner, content, 1, depth + 1, layer, why)) return false;
            DrawConstants c;
            Corners(&c, q, target);
            const Affine from = Inverse(q);
            const float f0[4]{(float)from.a, (float)from.c, (float)from.e, 0}, f1[4]{(float)from.b, (float)from.d, (float)from.f, 0};
            std::copy(f0, f0 + 4, c.fromCanvas0); std::copy(f1, f1 + 4, c.fromCanvas1);
            c.whole = 1; c.mode = kLayer; c.opacity = look.opacity;
            c.sourceRect[0] = layer.u; c.sourceRect[1] = layer.v;
            ID3D11ShaderResourceView *mask = nullptr;
            Mask(&c, maskId, &mask);
            Quad(target, c, look.blend, layer.view.Get(), mask);
            return true;
        }
        if (p.node->kind == sg::NodeKind::Particles) {
            // Particles fly out of their box, so they are not culled by it; each is blended on its own.
            std::vector<ParticlePicture> frames;
            auto wear = [&](const Texture &t) {
                frames.push_back({t.view.Get(), t.u, t.v, t.premultiplied, {t.crop[0], t.crop[1], t.crop[2], t.crop[3]}});
            };
            if (const auto it = pictures.find(p.source); it != pictures.end()) wear(it->second);
            else if (const auto seq = sequences.find(p.source); seq != sequences.end())
                for (const auto &t : seq->second) wear(t);
            ParticleTarget pt;
            pt.target = target.target.Get(); pt.width = target.width; pt.height = target.height;
            pt.a = m.a; pt.b = m.b; pt.c = m.c; pt.d = m.d; pt.e = m.e; pt.f = m.f;
            pt.boxWidth = box.w; pt.boxHeight = box.h;
            pt.blend = blends[(int)look.blend].Get(); pt.opacity = look.opacity;
            if (const auto it = maskId.empty() ? pictures.end() : pictures.find(maskId); it != pictures.end()) {
                pt.mask = it->second.view.Get(); pt.maskU = it->second.u; pt.maskV = it->second.v;
            }
            particles.Draw(p, frames, pt, in->data.time, density);
            return true;
        }
        if (!Visible(q, target)) return true;
        DrawConstants c;
        Corners(&c, q, target);
        c.opacity = look.opacity;
        ID3D11ShaderResourceView *picture = nullptr, *mask = nullptr;
        Mask(&c, maskId, &mask);
        if (p.node->kind == sg::NodeKind::Fill) {
            const auto colors = p.text.find(L"colors");
            std::vector<skin::Stop> stops;
            if (colors != p.text.end() && !colors->second.empty() && skin::ParseStops(colors->second, &stops) && !stops.empty()) {
                c.mode = kGradient;
                c.stopCount = (float)std::min<size_t>(8, stops.size());
                for (size_t i = 0; i < stops.size() && i < 8; ++i) {
                    const uint32_t v = stops[i].color;
                    const float a = (v >> 24) / 255.f;
                    c.stops[i][0] = ((v >> 16) & 255) / 255.f * a; c.stops[i][1] = ((v >> 8) & 255) / 255.f * a;
                    c.stops[i][2] = (v & 255) / 255.f * a; c.stops[i][3] = a;
                    c.stopAt[i] = stops[i].at;
                }
                const auto g = p.text.find(L"gradient");
                c.gradient = g != p.text.end() && g->second == L"horizontal" ? 1.f : 0.f;
            } else {
                const auto v = At(p.values, L"color");
                c.mode = kColor;
                c.color[0] = v[0] * v[3]; c.color[1] = v[1] * v[3]; c.color[2] = v[2] * v[3]; c.color[3] = v[3];
            }
        } else {
            const Texture *t = nullptr;
            if (!LayerPicture(p, q, target, &t, why)) return false;
            if (!t || !t->view) return true;
            c.mode = kTexture;
            c.sourceRect[0] = t->u; c.sourceRect[1] = t->v;
            if (t->cover && t->usedW > 0 && t->usedH > 0) {
                // The middle of the picture, as much of it as covers the box's shape.
                const double boxAspect = std::hypot(q.a, q.b) / std::max(1e-9, std::hypot(q.c, q.d)), own = t->usedW / t->usedH;
                if (own > boxAspect) {
                    const double k = boxAspect / own;
                    c.sourceRect[2] = (float)((1 - k) / 2 * t->u); c.sourceRect[0] = (float)(t->u * k);
                } else {
                    const double k = own / boxAspect;
                    c.sourceRect[3] = (float)((1 - k) / 2 * t->v); c.sourceRect[1] = (float)(t->v * k);
                }
            }
            c.premultiplied = t->premultiplied ? 1.f : 0.f;
            picture = t->view.Get();
            if (t->crop[0] > 0 || t->crop[1] > 0 || t->crop[2] < 1 || t->crop[3] < 1) {
                // A picture whose transparent margins were cut away when it was imported: the quad
                // covers only the part that is left, and a mask still lies over the whole box.
                Corners(&c, q * Move(t->crop[0], t->crop[1]) * Scale(t->crop[2], t->crop[3]), target);
                const float map[4]{t->crop[2], t->crop[3], t->crop[0], t->crop[1]};
                std::copy(map, map + 4, c.maskMap);
            }
        }
        Quad(target, c, look.blend, picture, mask);
        return true;
    }

    // A node with effects: its content drawn into its own picture at the size its box covers on the
    // canvas, the effects run over that, and the result composited by the node's transform, opacity,
    // blend and mask. Effects work in the node's own frame, so a turned node's bend still hangs from
    // its own top.
    bool DrawEffected(const sg::Placed &p, const Affine &m, Size box, Size parentBox, size_t depth, const Texture &target, std::wstring *why) {
        const auto [W, H] = Pixels(m * Scale(box.w, box.h), target);
        Effected &e = effected[p.node];
        // A node that fills the screen repeats its edges instead (EffectBox::extend). The margin only
        // grows while the box keeps its size, so a parameter moving with time does not resize the
        // picture every frame.
        if (e.width != W || e.height != H) e.margin = 0;
        e.margin = std::max(e.margin, p.full ? 0 : EffectChain::Margin(p.effects, W, H));
        const int M = e.margin, w = W + 2 * M, h = H + 2 * M;
        const double mx = (double)M / W, my = (double)M / H;
        const Affine padded = m * Move(-mx * box.w, -my * box.h) * Scale((1 + 2 * mx) * box.w, (1 + 2 * my) * box.h);
        if (!Visible(padded, target)) return true;
        std::string key;
        LocalKey(p, W, H, M, &key);
        if (key != e.key || !e.picture.texture) {
            e.key.clear();
            // One handed on by a much larger node is not kept for a smaller one.
            if (e.handedOn && (int64_t)e.picture.width * e.picture.height > 2ll * (w + 64) * (h + 64)) e.picture = Surface{};
            e.handedOn = false;
            if (!e.picture.Fit(device.Get(), w, h)) return Fail(why, L"cannot allocate an effect picture");
            const Texture picture = View(e.picture, w, h);
            const float clear[4]{};
            context->ClearRenderTargetView(picture.target.Get(), clear);
            if (!DrawContent(p, Move(M, M) * Scale(W / box.w, H / box.h), box, parentBox, depth, picture, {}, why)) return false;
            Surface *result = nullptr;
            if (!chain.Run(p.effects, {W, H, M, p.full}, &e.picture, &scratch, masks, shaders, in->data, soft, &result, why)) return false;
            if (result != &e.picture) {
                const D3D11_BOX all{0, 0, 0, (UINT)w, (UINT)h, 1};
                context->CopySubresourceRegion(e.picture.texture.Get(), 0, 0, 0, 0, result->texture.Get(), 0, &all);
            }
            e.key = std::move(key);
            e.width = W; e.height = H;
        }
        DrawConstants c;
        Corners(&c, padded, target);
        c.mode = kTexture; c.opacity = p.opacity;
        c.sourceRect[0] = (float)w / e.picture.width; c.sourceRect[1] = (float)h / e.picture.height;
        const float map[4]{(float)(1 + 2 * mx), (float)(1 + 2 * my), (float)-mx, (float)-my};
        std::copy(map, map + 4, c.maskMap);
        ID3D11ShaderResourceView *mask = nullptr;
        Mask(&c, p.mask, &mask);
        Quad(target, c, p.blend, e.picture.view.Get(), mask);
        return true;
    }

    // What a node's effected picture depends on: everything Key() covers except where the node is
    // placed and how it is composited, which only change the final quad.
    void LocalKey(const sg::Placed &p, int w, int h, int margin, std::string *key) const {
        auto put = [&](const void *bytes, size_t n) { key->append((const char *)bytes, n); };
        const int size[]{w, h, margin};
        put(size, sizeof(size));
        put(&p.node, sizeof(p.node));
        put(&p.frame, sizeof(p.frame));
        key->append(ToUtf8(p.source)); key->push_back(0);
        Edition(p.source, key);
        for (const auto &[k, v] : p.values) {
            if (k == L"x" || k == L"y" || k == L"width" || k == L"height" || k == L"rotation" || k == L"scale" || k == L"scale-x" ||
                k == L"scale-y" || k == L"opacity")
                continue;
            key->append(ToUtf8(k)); put(v.data(), sizeof(float) * 4);
        }
        for (const auto &[k, v] : p.text) { key->append(ToUtf8(k)); key->push_back('='); key->append(ToUtf8(v)); key->push_back(0); }
        if (lotties.count(p.source) || shaders.count(p.source)) put(&p.localTime, sizeof(p.localTime));
        if (p.source == videoId) put(&in->videoSequence, sizeof(in->videoSequence));
        ParticlesKey(p, key);
        EffectsKey(p, key);
        for (const auto &c : p.children) Key(c, key);
    }
    // Particles move all the time, and how many there are follows the density setting.
    void ParticlesKey(const sg::Placed &p, std::string *key) const {
        if (p.node->kind != sg::NodeKind::Particles) return;
        key->append((const char *)&in->data.time, sizeof(in->data.time));
        key->append((const char *)&density, sizeof(density));
    }
    // A node's effects: their parameters and masks, the time when they move by themselves, and the
    // inputs when an author's shader can read them.
    void EffectsKey(const sg::Placed &p, std::string *key) const {
        auto put = [&](const void *bytes, size_t n) { key->append((const char *)bytes, n); };
        bool moves = false, reads = false;
        for (const auto &e : p.effects) {
            put(&e.effect, sizeof(e.effect));
            key->append(ToUtf8(e.mask)); key->push_back(0);
            Edition(e.mask, key);
            for (const auto &[k, v] : e.values) { key->append(ToUtf8(k)); put(v.data(), sizeof(float) * 4); }
            moves = moves || sg::EffectMoves(*e.effect);
            reads = reads || !e.effect->source.empty();
        }
        if (moves) put(&in->data.time, sizeof(in->data.time));
        if (reads) {
            const auto &data = in->data;
            const double numbers[]{data.day, data.wake, data.battery, data.progress, (double)data.month, data.audio[0], data.audio[1], data.audio[2], data.audio[3]};
            put(numbers, sizeof(numbers));
            key->append(ToUtf8(data.mediaState)); key->push_back(0);
        }
        if (!p.effects.empty()) put(&soft, sizeof(soft));
    }

    // A short summary of everything a frame depends on: when it is the same as the last frame's,
    // the canvas already holds the picture.
    void Key(const sg::Placed &p, std::string *key) const {
        auto put = [&](const void *bytes, size_t n) { key->append((const char *)bytes, n); };
        const float numbers[]{p.x, p.y, p.width, p.height, p.pivotX, p.pivotY, p.rotation, p.scaleX, p.scaleY, p.opacity};
        put(numbers, sizeof(numbers));
        put(&p.frame, sizeof(p.frame));
        put(&p.node, sizeof(p.node));
        key->append(ToUtf8(p.source)); key->push_back(0);
        key->append(ToUtf8(p.mask)); key->push_back(0);
        Edition(p.source, key);
        Edition(p.mask, key);
        for (const auto &[k, v] : p.values) { key->append(ToUtf8(k)); put(v.data(), sizeof(float) * 4); }
        // Words as well as numbers: a blend, a fit or colour stops chosen by a setting.
        for (const auto &[k, v] : p.text) { key->append(ToUtf8(k)); key->push_back('='); key->append(ToUtf8(v)); key->push_back(0); }
        if (lotties.count(p.source) || shaders.count(p.source) || p.source == videoId) put(&p.localTime, sizeof(p.localTime));
        ParticlesKey(p, key);
        EffectsKey(p, key);
        for (const auto &c : p.children) Key(c, key);
        key->push_back(1);
    }

    // What drawing needs besides a scene: the shaders, states and timing queries.
    bool Pipeline(std::wstring *why) {
        if (!chain.Open(device.Get(), why) || !particles.Open(device.Get(), why)) return false;
        // Already compiled, so a scene's first frame never waits for the shader compiler.
        if (FAILED(device->CreateVertexShader(g_scene_draw_vs, sizeof(g_scene_draw_vs), nullptr, &drawVs)) ||
            FAILED(device->CreatePixelShader(g_scene_draw_ps, sizeof(g_scene_draw_ps), nullptr, &drawPs)) ||
            FAILED(device->CreateVertexShader(g_scene_fullscreen_vs, sizeof(g_scene_fullscreen_vs), nullptr, &fullScreenVs)))
            return Fail(why, L"cannot create the scene renderer's shaders");
        D3D11_BUFFER_DESC cb{};
        cb.Usage = D3D11_USAGE_DEFAULT; cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        cb.ByteWidth = sizeof(DrawConstants);
        if (FAILED(device->CreateBuffer(&cb, nullptr, &drawConstants))) return Fail(why, L"cannot create scene constants");
        cb.ByteWidth = sizeof(ShaderConstants);
        if (FAILED(device->CreateBuffer(&cb, nullptr, &shaderConstants))) return Fail(why, L"cannot create scene constants");
        D3D11_SAMPLER_DESC samp{};
        samp.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        samp.AddressU = samp.AddressV = samp.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        samp.MaxLOD = D3D11_FLOAT32_MAX;
        if (FAILED(device->CreateSamplerState(&samp, &sampler))) return Fail(why, L"cannot create the scene sampler");
        // Premultiplied colours: normal is "over"; add keeps what is below and adds light; screen is
        // 1 - (1 - a)(1 - b); multiply darkens what is below by the picture, through its coverage.
        struct BlendSpec { D3D11_BLEND src, dst, srcAlpha, dstAlpha; };
        const BlendSpec specs[4]{
            {D3D11_BLEND_ONE, D3D11_BLEND_INV_SRC_ALPHA, D3D11_BLEND_ONE, D3D11_BLEND_INV_SRC_ALPHA},
            {D3D11_BLEND_ONE, D3D11_BLEND_ONE, D3D11_BLEND_ZERO, D3D11_BLEND_ONE},
            {D3D11_BLEND_INV_DEST_COLOR, D3D11_BLEND_ONE, D3D11_BLEND_ONE, D3D11_BLEND_INV_SRC_ALPHA},
            {D3D11_BLEND_DEST_COLOR, D3D11_BLEND_INV_SRC_ALPHA, D3D11_BLEND_ONE, D3D11_BLEND_INV_SRC_ALPHA},
        };
        for (int i = 0; i < 4; ++i) {
            D3D11_BLEND_DESC bd{};
            auto &rt = bd.RenderTarget[0];
            rt.BlendEnable = TRUE;
            rt.SrcBlend = specs[i].src; rt.DestBlend = specs[i].dst; rt.BlendOp = D3D11_BLEND_OP_ADD;
            rt.SrcBlendAlpha = specs[i].srcAlpha; rt.DestBlendAlpha = specs[i].dstAlpha; rt.BlendOpAlpha = D3D11_BLEND_OP_ADD;
            rt.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
            if (FAILED(device->CreateBlendState(&bd, &blends[i]))) return Fail(why, L"cannot create the scene blend states");
        }
        D3D11_BLEND_DESC bd{};
        bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        if (FAILED(device->CreateBlendState(&bd, &opaque))) return Fail(why, L"cannot create the scene blend states");
        D3D11_RASTERIZER_DESC rd{};
        rd.FillMode = D3D11_FILL_SOLID; rd.CullMode = D3D11_CULL_NONE; rd.DepthClipEnable = TRUE;
        if (FAILED(device->CreateRasterizerState(&rd, &raster))) return Fail(why, L"cannot create the scene rasterizer state");
        layers.resize(sg::kMaxNesting + 2);
        // Timing is a measure, not a need: a card that cannot make these queries still draws.
        for (Timing &t : timings) {
            const D3D11_QUERY_DESC clock{D3D11_QUERY_TIMESTAMP_DISJOINT, 0}, stamp{D3D11_QUERY_TIMESTAMP, 0}, event{D3D11_QUERY_EVENT, 0};
            ComPtr<ID3D11Query> disjoint, begin, end;
            if (SUCCEEDED(device->CreateQuery(&clock, &disjoint)) && SUCCEEDED(device->CreateQuery(&stamp, &begin)) &&
                SUCCEEDED(device->CreateQuery(&stamp, &end))) {
                t.disjoint = disjoint; t.begin = begin; t.end = end;
            }
            device->CreateQuery(&event, &t.done);
        }
        return true;
    }
};

Renderer::Renderer() = default;
Renderer::~Renderer() = default;
uint64_t Renderer::TextureBytes() const { return s_ ? s_->textureBytes : 0; }
uint32_t Renderer::ReducedLevels() const { return s_ ? s_->reduced : 0; }
void Renderer::SetQuality(RenderQuality quality) { if (s_) s_->quality = quality; }
void Renderer::SetParticles(int percent) { if (s_) s_->particlePercent = std::clamp(percent, 0, 100); }
float Renderer::TrialSeconds() const {
    float seconds = 4;
    for (const auto &[id, animation] : s_->lotties) seconds = std::max(seconds, animation->Duration());
    return std::min(120.f, seconds);
}

bool Renderer::Open(ID3D11Device *device, Files files, int width, int height, int videoMemory, std::wstring *why) {
    auto s = std::make_unique<State>();
    s->device = device;
    device->GetImmediateContext(&s->context);
    s->width = width; s->height = height;
    s->files = std::move(files);
    const auto *xml = sg::Find(s->files, L"scene.xml");
    if (!xml || !sg::Parse(std::string_view((const char *)xml->bytes.data(), xml->bytes.size()), sg::Mode::Stored, &s->d, why)) return false;
    if (!s->Textures(videoMemory, why)) return false;
    for (const auto &a : s->d.assets) {
        if (a.kind == sg::AssetKind::Lottie) {
            const auto *f = sg::Find(s->files, L"lottie/" + a.id + L".json");
            auto animation = std::make_unique<Lottie>();
            if (!f || !animation->Open(f->bytes, why)) return Fail(why, why && !why->empty() ? *why : L"missing Lottie " + a.id);
            s->lotties[a.id] = std::move(animation);
        } else if (a.kind == sg::AssetKind::LayerShader || a.kind == sg::AssetKind::EffectShader) {
            const auto *f = sg::Find(s->files, sg::CompiledName(a));
            if (!f || !CheckShader(f->bytes.data(), f->bytes.size(), why) ||
                FAILED(device->CreatePixelShader(f->bytes.data(), f->bytes.size(), nullptr, &s->shaders[a.id])))
                return Fail(why, L"cannot create the scene shader " + a.id);
        }
    }
    // A Lottie layer's <slot>s must be slots the file has.
    std::function<bool(const sg::Node &)> slots = [&](const sg::Node &n) {
        if (const auto *src = n.Find(L"source"); src && s->lotties.count(*src))
            for (const auto &[id, value] : n.params)
                if (!s->lotties.at(*src)->HasSlot(id)) return Fail(why, L"the Lottie animation has no slot " + id);
        for (const auto &c : n.children) if (!slots(c)) return false;
        return true;
    };
    for (const auto &n : s->d.nodes) if (!slots(n)) return false;
    for (const auto &a : s->d.assets)
        if (a.kind == sg::AssetKind::Mask) {
            const auto &t = s->pictures[a.id];
            s->masks[a.id] = {t.view.Get(), t.u, t.v};
        }
    if (!s->Pipeline(why)) return false;
    s->files.clear();
    s->chosenFiles.clear();
    s_ = std::move(s);
    return true;
}

bool Renderer::OpenDraft(ID3D11Device *device, int width, int height, std::wstring *why) {
    auto s = std::make_unique<State>();
    s->device = device;
    device->GetImmediateContext(&s->context);
    s->width = width; s->height = height;
    s->live = true;
    if (!s->Pipeline(why)) return false;
    s_ = std::move(s);
    return true;
}

bool Renderer::MakePicture(uint32_t number, bool mask, int width, int height, std::wstring *why) {
    if (!s_ || !s_->live) return Fail(why, L"the scene is not being made");
    auto &s = *s_;
    const int most = (int)texture::kMaxSide;
    if (width < 1 || height < 1 || width > most || height > most) return Fail(why, L"picture size out of range");
    if (s.drafts.count(number) || s.drafts.size() >= 4 * sg::kMaxImages) return Fail(why, L"too many pictures, or one made twice");
    const uint64_t bytes = ipc::LiveBytes(width, height, mask);
    s.Reclaim(bytes);
    State::Draft d;
    d.mask = mask;
    // Twice the limit, for a document's pictures beside those of the one it takes the place of.
    if (s.textureBytes + bytes > 2 * ipc::kMaxLiveBytes) d.why = L"the pictures take too much video memory";
    else {
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = (UINT)width; desc.Height = (UINT)height;
        desc.MipLevels = 0; desc.ArraySize = 1;  // every level down to 1 x 1
        desc.Format = mask ? DXGI_FORMAT_R8_UNORM : DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc.Count = 1;
        // A render target only so that the card makes the smaller levels.
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        desc.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
        State::Texture &t = d.picture;
        HRESULT hr = s.device->CreateTexture2D(&desc, nullptr, &t.texture);
        if (SUCCEEDED(hr)) hr = s.device->CreateShaderResourceView(t.texture.Get(), nullptr, &t.view);
        if (FAILED(hr)) {
            t = State::Texture{};
            d.why = animelogon::Format(L"the graphics card has no room for a picture of %d x %d (0x%08X)", width, height, hr);
        } else {
            t.width = width; t.height = height; t.usedW = width; t.usedH = height;
            s.textureBytes += bytes;
        }
    }
    s.drafts[number] = std::move(d);
    return true;
}

bool Renderer::FillPicture(uint32_t number, const RECT &area, const uint8_t *bytes, size_t size, std::wstring *why) {
    if (!s_) return Fail(why, L"the scene is not being made");
    auto &s = *s_;
    const auto it = s.drafts.find(number);
    if (it == s.drafts.end()) return Fail(why, L"no such picture");
    State::Draft &d = it->second;
    if (!d.picture.texture) return true;  // refused when a document names it
    if (area.left < 0 || area.top < 0 || area.right <= area.left || area.bottom <= area.top || area.right > d.picture.width ||
        area.bottom > d.picture.height) return Fail(why, L"pixels outside their picture");
    const size_t w = (size_t)(area.right - area.left), h = (size_t)(area.bottom - area.top);
    if (size != w * h * (d.mask ? 1 : 4)) return Fail(why, L"pixels do not fill their area");
    if (!d.mask) {
        // Weighted by the alpha as the importer does it, so that the smaller levels and the filtering
        // between pixels leave no fringe round a cut-out.
        s.weighted.resize(size);
        uint8_t *to = s.weighted.data();
        for (size_t i = 0; i < w * h; ++i, bytes += 4, to += 4) {
            const unsigned a = bytes[3];
            to[0] = (uint8_t)((bytes[0] * a + 127) / 255);
            to[1] = (uint8_t)((bytes[1] * a + 127) / 255);
            to[2] = (uint8_t)((bytes[2] * a + 127) / 255);
            to[3] = (uint8_t)a;
        }
        bytes = s.weighted.data();
    }
    const D3D11_BOX box{(UINT)area.left, (UINT)area.top, 0, (UINT)area.right, (UINT)area.bottom, 1};
    s.context->UpdateSubresource(d.picture.texture.Get(), 0, &box, bytes, (UINT)(w * (d.mask ? 1 : 4)), 0);
    s.Uploaded(size);
    d.stale = true;
    ++d.edition;
    return true;
}

bool Renderer::DropPicture(uint32_t number, std::wstring *why) {
    if (!s_) return Fail(why, L"the scene is not being made");
    auto &s = *s_;
    const auto it = s.drafts.find(number);
    if (it == s.drafts.end()) return Fail(why, L"no such picture");
    State::Draft &d = it->second;
    // The document shown keeps its own hold of the texture, if it still names it.
    s.Settle(&d);
    if (d.picture.texture) {
        const uint64_t bytes = ipc::LiveBytes(d.picture.width, d.picture.height, d.mask);
        s.textureBytes -= bytes;
        if (std::none_of(s.bound.begin(), s.bound.end(), [&](const auto &b) { return b.second == number; })) s.released += bytes;
    }
    s.drafts.erase(it);
    return true;
}

bool Renderer::Show(std::string_view document, const std::map<std::wstring, uint32_t> &named, std::wstring *why) {
    if (!s_ || !s_->live) return Fail(why, L"the scene is not being made");
    auto &s = *s_;
    sg::Document next;
    if (!sg::Parse(document, sg::Mode::Package, &next, why) || !ipc::CheckLive(next, why)) return false;
    std::map<std::wstring, State::Texture> pictures;
    std::map<std::wstring, uint32_t> bound;
    for (const auto &a : next.assets) {
        if (a.kind == sg::AssetKind::Sound) continue;
        const auto n = named.find(a.id);
        const auto d = n == named.end() ? s.drafts.end() : s.drafts.find(n->second);
        if (d == s.drafts.end()) return Fail(why, L"there are no pixels for " + a.id);
        if (!d->second.picture.texture) return Fail(why, a.id + L": " + d->second.why);
        if (d->second.mask != (a.kind == sg::AssetKind::Mask)) return Fail(why, a.id + L" has the pixels of the other kind");
        s.Settle(&d->second);
        pictures[a.id] = d->second.picture;
        bound[a.id] = n->second;
    }
    // Those dropped while the document before showed them go with it.
    for (const auto &[asset, number] : s.bound)
        if (!s.drafts.count(number)) {
            const State::Texture &t = s.pictures[asset];
            const sg::Asset *was = s.d.FindAsset(asset);
            s.released += ipc::LiveBytes(t.width, t.height, was && was->kind == sg::AssetKind::Mask);
        }
    // Nothing that points into the document shown until now may outlive it.
    s.HandOn(next);
    s.drawn.clear();
    s.masks.clear();
    s.lastKey.clear();
    // A node growing under the pointer leaves a texture behind for each size its effects worked at.
    if (s.chain.Pooled() > 24) s.chain.Trim();
    s.d = std::move(next);
    s.pictures = std::move(pictures);
    s.bound = std::move(bound);
    for (const auto &a : s.d.assets)
        if (a.kind == sg::AssetKind::Mask) s.masks[a.id] = {s.pictures[a.id].view.Get(), 1, 1};
    return true;
}

void Renderer::Trim() {
    if (!s_) return;
    s_->chain.Trim();
    s_->scratch = Surface{};
}

bool Renderer::Draw(const Inputs &in, ID3D11Texture2D *video, ID3D11Texture2D *output, float scale, float *ms, std::wstring *why,
                    bool wait) {
    if (!s_) return Fail(why, L"the scene is not open");
    auto &s = *s_;
    const auto start = std::chrono::steady_clock::now();
    // Read back what earlier frames took, oldest first, without waiting: the card finishes frames
    // in order, so the first one still at work ends the reading.
    for (size_t i = 0; i < s.timings.size(); ++i) {
        Timing &t = s.timings[(s.timing + i) % s.timings.size()];
        if (!t.issued) continue;
        float gpu = 0;
        const HRESULT hr = GpuTime(s.context.Get(), t, D3D11_ASYNC_GETDATA_DONOTFLUSH, &gpu);
        if (hr == S_FALSE) break;
        t.issued = false;
        if (hr == S_OK) s.gpuMs = gpu;
    }
    // A set still at work is issued again; its frame goes untimed.
    Timing &timing = s.timings[s.timing];
    s.timing = (s.timing + 1) % s.timings.size();
    const bool stamps = timing.disjoint && timing.begin && timing.end;
    s.in = &in;
    if (video != s.videoTexture.Get()) {
        s.videoTexture = video;
        s.videoView.Reset();
        if (video && FAILED(s.device->CreateShaderResourceView(video, nullptr, &s.videoView))) return Fail(why, L"cannot read the video input");
    }
    const int cw = std::max(1, (int)std::lround(s.width * std::clamp(scale, .25f, 1.f)));
    const int ch = std::max(1, (int)std::lround(s.height * std::clamp(scale, .25f, 1.f)));
    if (s.canvas.width != cw || s.canvas.height != ch) {
        // Effect pictures were sized for the old canvas.
        s.effected.clear();
        s.scratch = Surface{};
        s.chain.Trim();
    }
    if (!s.Make(&s.canvas, cw, ch)) return Fail(why, L"cannot allocate the scene canvas");
    // Blurs, glows and rays are soft enough to work at a lower resolution and look the same: half
    // of it at the high quality, a quarter at medium and low, and full at the highest. The automatic
    // quality works at half until it lowers the canvas, then at a quarter.
    switch (s.quality) {
    case RenderQuality::Highest: s.soft = 1; break;
    case RenderQuality::High: s.soft = 2; break;
    case RenderQuality::Medium: case RenderQuality::Low: s.soft = 4; break;
    default: s.soft = scale >= 1 ? 2 : 4; break;
    }
    s.density = s.particlePercent / 100.0 * (s.quality == RenderQuality::Low ? .5 : 1);
    for (const auto &[id, number] : s.bound)
        if (const auto d = s.drafts.find(number); d != s.drafts.end()) s.Settle(&d->second);
    if (stamps) {
        s.context->Begin(timing.disjoint.Get());
        s.context->End(timing.begin.Get());
    }
    const sg::Frame frame = sg::Evaluate(s.d, in.values, in.data);
    std::string key;
    key.append((const char *)&cw, sizeof(cw)); key.append((const char *)&ch, sizeof(ch));
    key.append((const char *)&in.videoSequence, sizeof(in.videoSequence));
    const float camera[]{frame.cameraX, frame.cameraY, frame.cameraScale, frame.cameraRotation};
    key.append((const char *)camera, sizeof(camera));
    for (const auto &p : frame.nodes) s.Key(p, &key);
    if (key != s.lastKey) {
        s.lastKey = key;
        const float black[4]{0, 0, 0, 1};
        s.context->ClearRenderTargetView(s.canvas.target.Get(), black);
        // The stage covers the canvas, cut evenly at the sides or top and bottom.
        const double W = s.d.width, H = s.d.height;
        const double unit = std::max(cw / W, ch / H);
        const Affine stage = Move((cw - W * unit) / 2, (ch - H * unit) / 2) * Scale(unit, unit);
        for (const auto &p : frame.nodes) {
            if (p.space == sg::Space::Screen) {
                // Pinned to the display: the anchor's corner of the screen, moved by x and y in percent of
                // its height, at the stage's scale.
                sg::Placed q = p;
                q.x = (float)((p.anchor % 3) * .5 * cw + p.x * ch / 100.0) / (float)unit;
                q.y = (float)((p.anchor / 3) * .5 * ch + p.y * ch / 100.0) / (float)unit;
                if (!s.DrawNode(q, Scale(unit, unit), {cw / unit, ch / unit}, 1, 0, s.canvas, why)) return false;
                continue;
            }
            // The camera moves each node by its depth: far ones barely, near ones fully.
            const double d = p.depth;
            const Affine cameraMove = Move(W / 2, H / 2) * Turn(frame.cameraRotation * d) *
                Scale(1 + (frame.cameraScale - 1) * d, 1 + (frame.cameraScale - 1) * d) * Move(-W / 2, -H / 2) *
                Move(-frame.cameraX * d, -frame.cameraY * d);
            if (!s.DrawNode(p, stage * cameraMove, {W, H}, 1, 0, s.canvas, why)) return false;
        }
    }
    D3D11_TEXTURE2D_DESC od{};
    output->GetDesc(&od);
    if ((int)od.Width == cw && (int)od.Height == ch) s.context->CopyResource(output, s.canvas.texture.Get());
    else {
        // The canvas drawn at a lower resolution, stretched over the output.
        ComPtr<ID3D11RenderTargetView> rtv;
        if (FAILED(s.device->CreateRenderTargetView(output, nullptr, &rtv))) return Fail(why, L"cannot draw the scene output");
        State::Texture target;
        target.target = rtv; target.width = (int)od.Width; target.height = (int)od.Height;
        DrawConstants c;
        c.canvas[0] = (float)od.Width; c.canvas[1] = (float)od.Height;
        c.whole = 1; c.mode = kLayer; c.opacity = 1;
        s.Quad(target, c, sg::Blend::Normal, s.canvas.view.Get(), nullptr);
    }
    ID3D11RenderTargetView *none = nullptr;
    s.context->OMSetRenderTargets(1, &none, nullptr);
    if (stamps) {
        s.context->End(timing.end.Get());
        s.context->End(timing.disjoint.Get());
    }
    if (timing.done) s.context->End(timing.done.Get());
    timing.issued = stamps;
    s.context->Flush();
    auto since = [&] { return std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - start).count(); };
    const float cpu = since();
    float measured = cpu;
    if (wait && timing.done) {
        // Until the card has finished this frame, within a second and a half. The time until then
        // bounds the frame's cost from above, for a card whose timestamps cannot tell it.
        const ULONGLONG deadline = GetTickCount64() + 1500;
        HRESULT hr;
        while ((hr = s.context->GetData(timing.done.Get(), nullptr, 0, 0)) == S_FALSE && GetTickCount64() < deadline) Sleep(0);
        if (hr == S_OK) {
            measured = since();
            float gpu = 0;
            if (stamps && GpuTime(s.context.Get(), timing, 0, &gpu) == S_OK) { measured = gpu; s.gpuMs = gpu; }
            timing.issued = false;
        }
    } else if (!wait) {
        measured = s.gpuMs;
    }
    *ms = std::max(cpu, measured);
    return true;
}
}  // namespace animelogon::scene
