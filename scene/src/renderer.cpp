#include "renderer.h"
#include "effects.h"
#include "framekey.h"
#include "lottie.h"
#include "particles.h"
#include "texencode.h"
#include "liveupdates.h"
#include <d3d11shader.h>
#include <dxgi1_3.h>
#include <psapi.h>
#include <cstddef>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <optional>
#include <chrono>
#include <cmath>
#include <cstring>
#include <functional>
#include <list>
#include <map>
#include <tuple>
#include "animelogon/bitmap.h"
#include "animelogon/skin.h"
#include "animelogon/text.h"
#include "animelogon/texture.h"
// The renderer's own shaders (shaders/*.hlsl), compiled when the program is built.
#include "scene_draw_ps.h"
#include "scene_draw_vs.h"
#include "scene_fullscreen_vs.h"
#include "scene_mesh_vs.h"
#include "scene_mix_ps.h"
#include "scene_pieces_limited.h"
#include "scene_pieces_plain.h"
#include "scene_pieces_solved.h"
#include "scene_pieces_whole.h"
using Microsoft::WRL::ComPtr;
namespace animelogon::scene {
namespace sg = scenegraph;
namespace {
struct DrawConstants {
    float toCanvas0[4]{}, toCanvas1[4]{}, fromCanvas0[4]{}, fromCanvas1[4]{};
    float canvas[4]{};
    float sourceRect[4]{1, 1, 0, 0}, maskRect[4]{1, 1, 0, 0};
    float maskMap[4]{1, 1, 0, 0};
    float color[4]{};
    float stops[8][4]{};
    float stopAt[8]{};
    float opacity = 1, mode = 0, useMask = 0, stopCount = 0;
    float gradient = 0, premultiplied = 1, whole = 0, inside = 0;
    float blend = 0, pieced = 0;
    float bright = 1;  // how many times SDR white the node's white is (scenegraph.h Brightest): 1 on an eight-bit canvas
    float unused = 0;
    float room[4]{Room::kFree, Room::kFree, Room::kFree, Room::kFree};
};
// How the canvas is handed over (pieces.hlsl): as it is, or brought within SDR white for an output of eight bits.
struct ShownConstants {
    float brightest = 0;  // 0 for an eight-bit canvas; else how bright its light goes, times SDR white
    float sdr = 0;        // 1 to bring it within SDR white
    float unused[2]{};
};
// The two kinds of colour picture a scene is drawn in: eight bits, as every scene without highlights is, with
// nothing past white; and half floats, holding the same gamma-encoded values with room above 1 for its light.
constexpr DXGI_FORMAT kEightBits = DXGI_FORMAT_B8G8R8A8_UNORM, kHalfFloats = DXGI_FORMAT_R16G16B16A16_FLOAT;
// A point of a bent layer, both places in fractions of its box.
struct MeshPoint {
    rig::Place place, rest;
};
enum Mode { kTexture = 0, kColor = 1, kGradient = 2, kLayer = 3 };

using sg::Affine;
Affine Move(double x, double y) { return Affine::Move(x, y); }
Affine Scale(double x, double y) { return Affine::Scale(x, y); }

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
        uint64_t drawing = 0;  // of a Lottie layer: which of its animation's drawings it holds (Lottie::Drawings)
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
    ComPtr<ID3D11PixelShader> drawPs, mixPs;
    ComPtr<ID3D11Buffer> drawConstants, shaderConstants;
    ComPtr<ID3D11SamplerState> sampler;
    ComPtr<ID3D11BlendState> blends[4];
    ComPtr<ID3D11BlendState> opaque;  // what mixPs writes as well, having blended it
    // The scene in pieces (scenepieces.h). While one is drawn its light and cover gather in `light`, as large
    // as the canvas: along with the canvas (`both`, by blends of their own), or in its place where the canvas
    // is needed no more. `under` is the canvas as it was before the piece, for one that has to be solved.
    Texture light, under;
    bool both = false;
    RECT landed{};  // the part of the canvas the piece has been drawn on
    ComPtr<ID3D11BlendState> bothBlends[4], bothMixed;
    ComPtr<ID3D11PixelShader> wholePs, plainPs, limitedPs, solvedPs;
    PiecesDrawn drawnPieces;             // in `drawnInto`, which still has them when nothing has changed
    ComPtr<ID3D11Texture2D> drawnInto;
    // The view pieces are composed into the output through, made once for it: each one asks the graphics card for
    // room, and a card short of memory (a virtual one, sharing the computer's) can refuse one in the middle of a lock.
    ComPtr<ID3D11Texture2D> composedInto;
    ComPtr<ID3D11RenderTargetView> composeView;
    // Mirrored nodes (a negative scale) turn their quad over, so nothing is culled.
    ComPtr<ID3D11RasterizerState> raster;
    // The part of the canvas what is being drawn can be seen on (scenestage.h Stage).
    RECT seen{};
    // What is drawn now lies as it does on the canvas, or in the own picture of a group on it, where `seenHere` has the
    // sides of what can be seen (RestPicture); not in a bent layer's own picture.
    bool onCanvas = true;
    using Edges = std::array<double, 4>;  // left, top, right, bottom
    // The part of the canvas that can be seen, in the frame of what is drawn now: its left, top, right and bottom
    // side, each the line beyond which a point p is when x * p.x + y * p.y > c, with (x, y) of length 1, so that
    // the difference is how far beyond, in that frame's pixels. A turned group turns them; they stay a
    // parallelogram, `height` apart at the top and the bottom.
    struct Seen {
        struct Side {
            double x = 0, y = 0, c = 0;
        };
        std::array<Side, 4> sides;
        double height = 0;
        bool upright = true;  // the sides are the frame's own left, top, right and bottom
        static Seen Upright(const Edges &e) { return {{{{-1, 0, -e[0]}, {0, -1, -e[1]}, {1, 0, e[2]}, {0, 1, e[3]}}}, e[3] - e[1], true}; }
        double Beyond(int side, sg::Point p) const { return sides[side].x * p.x + sides[side].y * p.y - sides[side].c; }
    };
    std::optional<Seen> seenHere;
    Seen SeenHere() const { return seenHere ? *seenHere : Seen::Upright({(double)seen.left, (double)seen.top, (double)seen.right, (double)seen.bottom}); }
    std::map<std::wstring, Texture> pictures;               // images, masks and video first frames by asset id
    std::map<std::wstring, std::vector<Texture>> sequences;  // frame sequences
    std::map<std::wstring, Texture> chosen;                  // pictures the user chose, by <image> setting id
    std::list<std::pair<std::wstring, File>> chosenFiles;    // their textures as texture files, by setting id
    std::map<std::wstring, std::unique_ptr<Lottie>> lotties;
    std::map<std::wstring, ComPtr<ID3D11PixelShader>> shaders;
    std::map<const sg::Node *, Texture> drawn;  // Lottie and shader layers, drawn for this frame
    // How deep groups that cannot be drawn straight onto what is below them can be nested, each in a picture of its own.
    static constexpr size_t kLayers = sg::kMaxNesting + 2;
    EffectChain chain;
    // A node with effects is drawn into its own picture, its box with a margin around it for what
    // the effects move outward, and the effects run over that. The picture is kept while nothing
    // it depends on changes, so a still node with effects costs one composite a frame. Its size, margin
    // and all, is worked out again for each frame, from that frame alone.
    struct Effected {
        KeptSurface picture;
        FrameKey key;
        int margin = 0;
        // A layer with a rig whose effects include some that spread past its outline: the layer bent, and
        // those run over that. `picture` is then what it is at rest, when others come before them.
        KeptSurface bent;
        FrameKey bentKey;
        int bentMargin = 0;
    };
    std::map<const sg::Node *, Effected> effected;  // its pictures are the chain's, which is made before and goes after it
    std::map<std::wstring, MaskView> masks;
    RenderQuality quality = RenderQuality::Auto;
    int soft = 2;  // the coarsest resolution divisor blurs, glows and rays work at this frame
    ParticleDrawer particles;
    int particlePercent = 100;  // the user's particle density setting
    double density = 1;         // the share of particles born this frame, the low quality halving it
    Texture videoPicture;
    Texture canvas;
    // Whether the scene has highlights (scenegraph.h Brightest, above 1): its canvas, the pictures its layers and
    // effects are drawn in and its pieces are then half floats, and a node's `hdr` makes it brighter than white. And
    // how bright its light goes, times SDR white. Worked out for each frame, as a scene being made can change.
    bool fine = false;
    double brightest = 1;
    ComPtr<ID3D11Buffer> shownConstants, plainConstants;  // ShownConstants for the output, and for the canvas: as it is
    ComPtr<ID3D11Texture2D> videoTexture;
    ComPtr<ID3D11ShaderResourceView> videoView;
    std::wstring videoId;
    uint64_t textureBytes = 0;
    uint32_t reduced = 0;
    static constexpr int kStandsStill = 90;
    int still = 0;     // how many frames running have been the one before again, up to that many
    FrameKey lastKey;  // empty when the canvas holds no frame that can be handed over again
    // Frames are timed in turn through a few sets of queries, so the main loop reads a frame's
    // time back a few frames later instead of waiting for the card.
    std::array<Timing, 4> timings;
    size_t timing = 0;  // the set the next frame uses; the oldest one issued
    float gpuMs = 0;    // the card's time for the newest frame read back
    const Inputs *in = nullptr;
    // What bends layers, by asset id, and each one's triangles on the card.
    sg::Rigs rigs;
    struct Span { float left = 1e9f, top = 1e9f, right = -1e9f, bottom = -1e9f; };  // in fractions of the box
    static Span SpanOf(const std::vector<rig::Place> &places) {
        Span s;
        for (const rig::Place &v : places) {
            s.left = std::min(s.left, v.x); s.right = std::max(s.right, v.x);
            s.top = std::min(s.top, v.y); s.bottom = std::max(s.bottom, v.y);
        }
        return s;
    }
    struct Skin {
        std::shared_ptr<const rig::Rig> rig;
        std::vector<rig::Place> rest;  // the mesh's vertices
        Span span;
        rig::Fringe fringe;
        ComPtr<ID3D11Buffer> indices;  // the mesh's, then the fringe's
    };
    std::map<const rig::Rig *, Skin> skins;
    // Each layer with a rig as it is in the frame being drawn.
    struct Posed {
        const rig::Rig *rig = nullptr;
        std::vector<rig::BonePose> pose;
        std::vector<float> shapes;  // how much of each of the rig's shapes
        std::vector<rig::Place> places;
        Span span;
        // How far it is outside a box of w x h at most.
        double Reach(double w, double h) const {
            return std::max({0.0, -span.left * w, -span.top * h, (span.right - 1.0) * w, (span.bottom - 1.0) * h});
        }
    };
    std::map<const sg::Node *, Posed> posed;
    // The emitters whose boxes reach across the whole stage, and down it, with nothing moving them: where the
    // camera goes does not change which. Worked out again when a setting changes.
    std::map<const sg::Node *, std::pair<bool, bool>> reaching;
    sg::Values reachingWith;
    bool reached = false;
    std::vector<rig::Place> twins, twinsAtRest;
    ComPtr<ID3D11Buffer> meshPoints;
    size_t meshRoom = 0;
    ComPtr<ID3D11VertexShader> meshVs;
    ComPtr<ID3D11InputLayout> meshLayout;
    // What is attached to a layer with a rig, and what bends what is drawn now (scenestage.h Warp), in the pixels of what
    // it is drawn into. Everything is placed as if nothing were bent, and each point of it then goes through these.
    sg::Attachments attachments;
    // What of the pictures of those layers reaches the sides of their boxes (sg::Reaches), by the picture and the mask and
    // how often they have been painted on.
    struct Sided {
        ComPtr<ID3D11ShaderResourceView> picture, mask;
        std::array<uint32_t, 2> edition;
        std::shared_ptr<const rig::Edges> edges;
    };
    std::vector<Sided> sided;
    std::shared_ptr<const rig::Edges> Reaches(const sg::Placed &p) {
        const Texture *t = nullptr;
        if (const auto *raw = p.node->Find(L"source"); raw && raw->size() > 1 && (*raw)[0] == L'$')
            if (const auto it = chosen.find(raw->substr(1)); it != chosen.end() && it->second.view) t = &it->second;
        if (const auto it = pictures.find(p.source); !t && it != pictures.end()) t = &it->second;
        if (const auto it = sequences.find(p.source); !t && it != sequences.end() && !it->second.empty())
            t = &it->second[std::clamp<size_t>((size_t)std::max(0, p.frame), 0, it->second.size() - 1)];
        if (!t || !t->view) return nullptr;
        const MaskView *mask = MaskOf(p.mask);
        const std::array<uint32_t, 2> edition{Edition(p.source), Edition(p.mask)};
        for (const Sided &r : sided)
            if (r.picture == t->view && r.mask.Get() == (mask ? mask->view : nullptr) && r.edition == edition) return r.edges;
        rig::Edges edges;
        if (!chain.ReadSides(t->view.Get(), (double)t->width * t->u, (double)t->height * t->v, t->width, t->height,
                             {t->crop[0], t->crop[1], t->crop[2], t->crop[3]}, mask, &edges)) return nullptr;
        if (sided.size() >= 256) sided.clear();
        sided.push_back({t->view, mask ? mask->view : nullptr, edition, std::make_shared<const rig::Edges>(edges)});
        return sided.back().edges;
    }
    std::vector<sg::Warp> warps;
    // While it lives nothing is bent: for what is drawn into a picture that is itself bent afterwards, or is whole already.
    struct Unbent {
        explicit Unbent(State *state) : s(state) { was.swap(s->warps); }
        ~Unbent() { s->warps.swap(was); }
        Unbent(const Unbent &) = delete;
        Unbent &operator=(const Unbent &) = delete;
        State *s;
        std::vector<sg::Warp> was;
    };
    std::map<std::pair<int, int>, ComPtr<ID3D11Buffer>> grids;  // the triangles of a quad cut into so many by so many
    // Where the corners of such a grid lie on a mesh at rest, which is what takes the longest to find out and stays the same
    // while only the mesh moves: kept from one frame to the next.
    struct Laid {
        const rig::Surface *on = nullptr;
        Affine quad;  // the grid's square, in the mesh's box
        int across = 0, down = 0;
        std::vector<rig::Surface::Spot> spots;
        bool used = false;  // since the last frame began
    };
    std::vector<Laid> laid;
    ComPtr<ID3D11DepthStencilState> marks, unmarked;  // says what the mesh covers; draws once where nothing is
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
    std::map<uint32_t, std::shared_ptr<const rig::Rig>> draftRigs;  // numbered along with the pictures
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
    // What a key says about an asset whose pixels can change while the scene is drawn: how often they have, 0 for one
    // whose pixels stay.
    uint32_t Edition(const std::wstring &asset) const {
        if (!live || asset.empty()) return 0;
        const auto b = bound.find(asset);
        const auto it = b == bound.end() ? drafts.end() : drafts.find(b->second);
        return it == drafts.end() ? 0 : it->second.edition;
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
            e.bent = std::move(it->second.bent);
            kept[after[i]] = std::move(e);
            effected.erase(it);
        }
        effected = std::move(kept);
    }

    // A colour picture to draw into, of the kind the scene is drawn in (fine).
    bool Make(Texture *t, int w, int h) {
        const DXGI_FORMAT format = fine ? kHalfFloats : kEightBits;
        D3D11_TEXTURE2D_DESC was{};
        if (t->texture) t->texture->GetDesc(&was);
        if (t->width == w && t->height == h && t->texture && was.Format == format) return true;
        *t = Texture{};
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = w; desc.Height = h; desc.MipLevels = desc.ArraySize = 1;
        desc.Format = format; desc.SampleDesc.Count = 1;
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
            limit = modest ? sg::kMaxTextureBytes / 2 : sg::kMaxTextureBytes;
        }
        // A layer with a rig keeps pictures of its own besides, at the size it has on the canvas. They are
        // taken off, as long as that leaves the textures half.
        limit = std::max(limit / 2, limit - std::min(limit, BentBytes(d.nodes)));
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

    // What layers with rigs take besides their textures, reckoned as large as the canvas: the picture at rest
    // with its effects, the bent one for those that spread, and what keeps the fringe to one a pixel.
    uint64_t BentBytes(const std::vector<sg::Node> &nodes) const {
        const uint64_t whole = (uint64_t)width * (uint64_t)height * 4;
        uint64_t bytes = 0;
        bool any = false;
        const std::function<void(const std::vector<sg::Node> &)> walk = [&](const std::vector<sg::Node> &list) {
            for (const auto &n : list) {
                walk(n.children);
                if (!n.Find(L"rig")) continue;
                any = true;
                const auto spreads = std::find_if(n.effects.begin(), n.effects.end(), [](const sg::Effect &e) { return EffectChain::Spreads(e); });
                if (spreads != n.effects.begin()) bytes += whole;
                if (spreads != n.effects.end()) bytes += whole;
            }
        };
        walk(nodes);
        return bytes + (any ? whole : 0);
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
    void Bind(const Texture &target) {
        D3D11_VIEWPORT vp{0, 0, (float)target.width, (float)target.height, 0, 1};
        context->RSSetViewports(1, &vp);
        Onto(target, nullptr);
        context->RSSetState(raster.Get());
        Cut(target);
    }
    bool OnCanvas(const Texture &target) const { return target.target && (target.target == canvas.target || target.target == light.target); }
    bool OnBoth(const Texture &target) const { return both && target.target == canvas.target; }
    void Onto(const Texture &target, ID3D11DepthStencilView *stencil) {
        ID3D11RenderTargetView *targets[2]{target.target.Get(), light.target.Get()};
        context->OMSetRenderTargets(OnBoth(target) ? 2 : 1, targets, stencil);
    }
    ID3D11BlendState *Blended(const Texture &target, sg::Blend blend) const {
        if (sg::Mixes(blend)) return OnBoth(target) ? bothMixed.Get() : opaque.Get();
        return (OnBoth(target) ? bothBlends : blends)[(int)blend].Get();
    }
    // Only the canvas has parts nothing is to be drawn on.
    void Cut(const Texture &target) {
        const RECT all{0, 0, target.width, target.height};
        context->RSSetScissorRects(1, OnCanvas(target) ? &seen : &all);
    }
    // Takes in that the piece is drawn on within x0..x1, y0..y1 of the canvas.
    void Reached(const Texture &target, double x0, double y0, double x1, double y1) {
        if (!OnCanvas(target)) return;
        const auto within = [](double v, LONG low, LONG high) { return (LONG)std::clamp(v, (double)low, (double)high); };
        const RECT r{within(std::floor(x0), seen.left, seen.right), within(std::floor(y0), seen.top, seen.bottom),
                     within(std::ceil(x1), seen.left, seen.right), within(std::ceil(y1), seen.top, seen.bottom)};
        if (r.right <= r.left || r.bottom <= r.top) return;
        if (landed.right <= landed.left) landed = r;
        else landed = {std::min(landed.left, r.left), std::min(landed.top, r.top), std::max(landed.right, r.right), std::max(landed.bottom, r.bottom)};
    }
    // Fills part `i` of `output`, or with `area` that part of it, from pictures as large as the canvas.
    bool Compose(ID3D11Texture2D *output, const PieceLayout &layout, size_t i, const RECT &area, ID3D11PixelShader *ps, std::wstring *why) {
        if (composedInto.Get() != output) {
            composedInto.Reset();
            composeView.Reset();
            const HRESULT hr = device->CreateRenderTargetView(output, nullptr, &composeView);
            if (FAILED(hr)) return Fail(why, animelogon::Format(L"cannot draw the scene output (0x%08X)", hr));
            composedInto = output;
        }
        const POINT at = layout.At(i);
        Compose(composeView.Get(), {(float)at.x, (float)at.y, (float)layout.width, (float)layout.height, 0, 1},
                {at.x + area.left, at.y + area.top, at.x + area.right, at.y + area.bottom}, ps, opaque.Get(), canvas.view.Get(),
                shownConstants.Get());
        return true;
    }
    // `shown` says how the pictures are handed over (ShownConstants): the plain ones, as they are, unless given.
    void Compose(ID3D11RenderTargetView *target, const D3D11_VIEWPORT &vp, const RECT &cut, ID3D11PixelShader *ps, ID3D11BlendState *blend,
                 ID3D11ShaderResourceView *scene, ID3D11Buffer *shown = nullptr) {
        context->OMSetRenderTargets(1, &target, nullptr);
        context->RSSetViewports(1, &vp);
        context->RSSetState(raster.Get());
        context->RSSetScissorRects(1, &cut);
        const float factor[4]{};
        context->OMSetBlendState(blend, factor, 0xFFFFFFFF);
        context->IASetInputLayout(nullptr);
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        context->VSSetShader(fullScreenVs.Get(), nullptr, 0);
        context->PSSetShader(ps, nullptr, 0);
        ID3D11SamplerState *s = sampler.Get();
        context->PSSetSamplers(0, 1, &s);
        ID3D11Buffer *constants = shown ? shown : plainConstants.Get();
        context->PSSetConstantBuffers(0, 1, &constants);
        ID3D11ShaderResourceView *views[3]{light.view.Get(), scene, under.view.Get()};
        context->PSSetShaderResources(0, 3, views);
        context->Draw(3, 0);
        ID3D11ShaderResourceView *none[3]{};
        context->PSSetShaderResources(0, 3, none);
        target = nullptr;
        context->OMSetRenderTargets(1, &target, nullptr);
    }
    // Whether nodes drawn one after another on the canvas come out the same gathered in a piece first: what
    // covers and what adds light do, as long as nothing covers light that may have gone past white. `*lit` is
    // whether the last of them may shine that much.
    static bool Divides(const std::vector<sg::Placed> &nodes, size_t first, size_t last, bool *lit) {
        // A covering layer can shine as well: with what its effects spread, with a shader, or with what a group holds.
        const auto shines = [](const sg::Placed &p) {
            return p.node->kind == sg::NodeKind::Group || std::any_of(p.effects.begin(), p.effects.end(), [](const sg::PlacedEffect &e) {
                       return !e.effect->source.empty() || EffectChain::Spreads(*e.effect);
                   });
        };
        for (size_t i = first; i < last; ++i) {
            const sg::Placed &p = nodes[i];
            if (p.opacity <= 0) continue;
            if (p.node->kind == sg::NodeKind::Group && p.effects.empty() && Look{p.opacity, p.blend, &p.mask}.Plain()) {
                if (!Divides(p.children, 0, p.children.size(), lit)) return false;
            } else if (p.blend == sg::Blend::Add) {
                *lit = true;
            } else if (p.blend != sg::Blend::Normal || *lit) {
                return false;
            } else {
                *lit = shines(p);
            }
        }
        return true;
    }
    // The part of the target a quad can be seen on, nothing where it cannot.
    RECT CoveredBy(const DrawConstants &c, const Texture &target, const std::vector<MeshPoint> *grid = nullptr) const {
        RECT r{0, 0, target.width, target.height};
        if (OnCanvas(target)) r = seen;
        if (c.whole > .5f) return r;
        double x0 = 1e30, y0 = 1e30, x1 = -1e30, y1 = -1e30;
        const auto take = [&](double x, double y) {
            x0 = std::min(x0, x); y0 = std::min(y0, y); x1 = std::max(x1, x); y1 = std::max(y1, y);
        };
        if (grid) {
            for (const MeshPoint &p : *grid) take(p.place.x, p.place.y);
        } else {
            const Affine q = QuadOf(c);
            for (const sg::Point corner : {sg::Point{0, 0}, sg::Point{1, 0}, sg::Point{0, 1}, sg::Point{1, 1}}) {
                const sg::Point p = q(corner);
                take(p.x, p.y);
            }
        }
        const auto within = [](double v, LONG low, LONG high) { return (LONG)std::clamp(v, (double)low, (double)std::max(low, high)); };
        return {within(std::floor(x0), r.left, r.right), within(std::floor(y0), r.top, r.bottom), within(std::ceil(x1), r.left, r.right),
                within(std::ceil(y1), r.top, r.bottom)};
    }
    static Affine QuadOf(const DrawConstants &c) { return {c.toCanvas0[0], c.toCanvas1[0], c.toCanvas0[1], c.toCanvas1[1], c.toCanvas0[2], c.toCanvas1[2]}; }
    // A part of a quad, or of a box, in fractions of it.
    struct Part { double left = 0, top = 0, right = 1, bottom = 1; };
    // A quad cut into a grid, across by down, whose corners are where `warps` takes them, in the target's pixels: so fine
    // that it lies on the mesh it goes with to a small part of a pixel. Between its corners it is flat, and the mesh has
    // creases where its triangles meet, the sharper the more it is bent.
    // With a part of the quad alone: nothing is outside that.
    std::vector<MeshPoint> Grid(const DrawConstants &c, const Part &part, int *across, int *down) {
        const Affine q = QuadOf(c) * Move(part.left, part.top) * Scale(part.right - part.left, part.bottom - part.top);
        const auto cells = [](double pixels) {
            int n = 8;
            while (n < 256 && n * 2.5 < pixels) n = n & (n - 1) ? n / 3 * 4 : n / 2 * 3;  // 8, 12, 16, 24, 32 and so on
            return n;
        };
        const int nx = *across = cells(std::hypot(q.a, q.b)), ny = *down = cells(std::hypot(q.c, q.d));
        std::vector<MeshPoint> out;
        out.reserve((size_t)(nx + 1) * (ny + 1));
        const sg::Warp &first = warps.front();
        const std::vector<sg::Warp> others(warps.begin() + 1, warps.end());
        const std::vector<rig::Surface::Spot> &spots = Lay(first.by->surface(), first.box.Inverse() * q, nx, ny);
        std::vector<int> last(others.size(), -1);
        for (int j = 0; j <= ny; ++j)
            for (int i = 0; i <= nx; ++i) {
                const double u = part.left + (part.right - part.left) * i / nx, v = part.top + (part.bottom - part.top) * j / ny;
                const rig::Bending::At at = first.by->Where(spots[out.size()]);
                const sg::Point p = sg::Through(others, first.box({at.x, at.y}), &last);
                // mesh_vs.hlsl takes a place in the node's box, which maskMap has the quad's square in.
                out.push_back({{(float)p.x, (float)p.y}, {(float)(u * c.maskMap[0] + c.maskMap[2]), (float)(v * c.maskMap[1] + c.maskMap[3])}});
            }
        return out;
    }
    // Where the corners of a square cut into so many by so many lie on a mesh, `quad` being where the square is in its box.
    // That is rounded, to a ten-millionth of the box: the camera's moves leave it the same but for the last digits, and
    // what is kept is then what would be worked out.
    const std::vector<rig::Surface::Spot> &Lay(const rig::Surface &on, Affine quad, int across, int down) {
        double *const numbers[]{&quad.a, &quad.b, &quad.c, &quad.d, &quad.e, &quad.f};
        for (double *n : numbers) *n = std::round(*n * 1e7) / 1e7;
        for (Laid &l : laid)
            if (l.on == &on && l.across == across && l.down == down && l.quad.a == quad.a && l.quad.b == quad.b && l.quad.c == quad.c && l.quad.d == quad.d &&
                l.quad.e == quad.e && l.quad.f == quad.f) {
                l.used = true;
                return l.spots;
            }
        Laid l{&on, quad, across, down, {}, true};
        l.spots.reserve((size_t)(across + 1) * (down + 1));
        int last = -1;
        for (int j = 0; j <= down; ++j)
            for (int i = 0; i <= across; ++i) {
                const sg::Point p = quad({(double)i / across, (double)j / down});
                l.spots.push_back(on.At(p.x, p.y, &last));
            }
        laid.push_back(std::move(l));
        return laid.back().spots;
    }
    ID3D11Buffer *GridTriangles(int across, int down) {
        ComPtr<ID3D11Buffer> &b = grids[{across, down}];
        if (b) return b.Get();
        std::vector<uint32_t> all;
        all.reserve((size_t)6 * across * down);
        for (int j = 0; j < down; ++j)
            for (int i = 0; i < across; ++i) {
                const uint32_t at = (uint32_t)(j * (across + 1) + i), below = at + across + 1;
                all.insert(all.end(), {at, at + 1, below, at + 1, below + 1, below});
            }
        D3D11_BUFFER_DESC desc{};
        desc.ByteWidth = (UINT)(all.size() * sizeof(uint32_t));
        desc.Usage = D3D11_USAGE_IMMUTABLE; desc.BindFlags = D3D11_BIND_INDEX_BUFFER;
        const D3D11_SUBRESOURCE_DATA data{all.data(), 0, 0};
        device->CreateBuffer(&desc, &data, &b);
        return b.Get();
    }
    // Has the next triangles made of `count` points, which `put` writes.
    template <class F> bool Points(size_t count, const F &put, std::wstring *why) {
        if (meshRoom < count) {
            D3D11_BUFFER_DESC desc{};
            desc.ByteWidth = (UINT)(count * sizeof(MeshPoint));
            desc.Usage = D3D11_USAGE_DYNAMIC; desc.BindFlags = D3D11_BIND_VERTEX_BUFFER; desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            meshPoints.Reset();
            meshRoom = 0;
            if (FAILED(device->CreateBuffer(&desc, nullptr, &meshPoints))) return Fail(why, L"cannot create a rig's points");
            meshRoom = count;
        }
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(context->Map(meshPoints.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return Fail(why, L"cannot write a rig's points");
        put(static_cast<MeshPoint *>(mapped.pData));
        context->Unmap(meshPoints.Get(), 0);
        return true;
    }
    // Draws a quad. A blend the card has none for is worked out by the shader, from a copy of what is below the quad made
    // now: that and no more, so that it costs only the layers that have one, by how much of the picture they cover.
    bool Quad(const Texture &target, DrawConstants c, sg::Blend blend, ID3D11ShaderResourceView *picture, ID3D11ShaderResourceView *mask, std::wstring *why,
              const Part &part) {
        std::vector<MeshPoint> grid;
        int across = 0, down = 0;
        const bool bent = !warps.empty() && c.whole <= .5f;
        if (bent) {
            grid = Grid(c, part, &across, &down);
            if (!meshVs || !GridTriangles(across, down)) return Fail(why, L"cannot create what bends layers");
            if (!Points(grid.size(), [&](MeshPoint *to) { std::copy(grid.begin(), grid.end(), to); }, why)) return false;
            Corners(&c, Affine{}, target);
        }
        const RECT r = CoveredBy(c, target, bent ? &grid : nullptr);
        Surface *below = nullptr;
        if (sg::Mixes(blend)) {
            if (r.right <= r.left || r.bottom <= r.top) return true;
            below = chain.Borrow(target.width, target.height);
            if (!below) return Fail(why, L"cannot allocate what a blended layer lies on");
            const D3D11_BOX box{(UINT)r.left, (UINT)r.top, 0, (UINT)r.right, (UINT)r.bottom, 1};
            context->CopySubresourceRegion(below->texture.Get(), 0, box.left, box.top, 0, target.texture.Get(), 0, &box);
        }
        Reached(target, r.left, r.top, r.right, r.bottom);
        c.blend = (float)blend;
        c.pieced = OnBoth(target) ? 1.f : 0.f;
        context->UpdateSubresource(drawConstants.Get(), 0, nullptr, &c, 0, 0);
        Bind(target);
        if (bent) {
            TakePoints(GridTriangles(across, down), DXGI_FORMAT_R32_UINT);
        } else {
            context->IASetInputLayout(nullptr);
            context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
        }
        context->VSSetShader(bent ? meshVs.Get() : drawVs.Get(), nullptr, 0);
        context->PSSetShader(below ? mixPs.Get() : drawPs.Get(), nullptr, 0);
        ID3D11Buffer *cb = drawConstants.Get();
        context->VSSetConstantBuffers(0, 1, &cb);
        context->PSSetConstantBuffers(0, 1, &cb);
        ID3D11SamplerState *s = sampler.Get();
        context->PSSetSamplers(0, 1, &s);
        ID3D11ShaderResourceView *views[3]{picture, mask, below ? below->view.Get() : nullptr};
        context->PSSetShaderResources(0, 3, views);
        const float factor[4]{};
        context->OMSetBlendState(Blended(target, blend), factor, 0xFFFFFFFF);
        if (bent) {
            context->DrawIndexed((UINT)(6 * across * down), 0, 0);
            LeavePoints();
        } else {
            context->Draw(4, 0);
        }
        ID3D11ShaderResourceView *none[3]{};
        context->PSSetShaderResources(0, 3, none);
        if (below) chain.Return(below);
        return true;
    }
    // Has triangles drawn from the points there are (Points), and no more.
    void TakePoints(ID3D11Buffer *triangles, DXGI_FORMAT index) {
        context->IASetInputLayout(meshLayout.Get());
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ID3D11Buffer *vertices = meshPoints.Get();
        const UINT stride = sizeof(MeshPoint), offset = 0;
        context->IASetVertexBuffers(0, 1, &vertices, &stride, &offset);
        context->IASetIndexBuffer(triangles, index, 0);
    }
    void LeavePoints() {
        ID3D11Buffer *none = nullptr;
        const UINT zero = 0;
        context->IASetVertexBuffers(0, 1, &none, &zero, &zero);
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
    // Whether a quad lands on the target at all. Of one that is bent it is not asked.
    bool Visible(const Affine &q, const Texture &target) const {
        if (!warps.empty()) return true;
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

    // Whether a node shows the video. A scene without one has no id for it, and a node without a source none either.
    bool ShowsVideo(const sg::Placed &p) const { return !videoId.empty() && p.source == videoId; }
    // What a layer shows: a texture view and its used part, drawing a Lottie or shader layer first.
    bool LayerPicture(const sg::Placed &p, const Affine &q, const Texture &target, const Texture **out, std::wstring *why) {
        // Bound to an <image> setting the user chose a picture for: that picture.
        if (const auto *raw = p.node->Find(L"source"); raw && raw->size() > 1 && (*raw)[0] == L'$')
            if (const auto it = chosen.find(raw->substr(1)); it != chosen.end() && it->second.view) { *out = &it->second; return true; }
        if (videoView && ShowsVideo(p)) {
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
            Texture &t = drawn[p.node];
            const bool fresh = t.width != w || t.height != h;
            if (!it->second->Draw(slots, p.localTime, w, h, why)) return false;
            if (fresh) {
                t = Texture{};
                D3D11_TEXTURE2D_DESC desc{};
                desc.Width = w; desc.Height = h; desc.MipLevels = desc.ArraySize = 1;
                desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM; desc.SampleDesc.Count = 1; desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                if (FAILED(device->CreateTexture2D(&desc, nullptr, &t.texture)) ||
                    FAILED(device->CreateShaderResourceView(t.texture.Get(), nullptr, &t.view))) return Fail(why, L"cannot allocate a Lottie texture");
                t.width = w; t.height = h; t.premultiplied = true;
            }
            // The layers that play one animation draw it one after another into the same pixels: another one's drawing
            // may be the very one this layer needs.
            if (fresh || t.drawing != it->second->Drawings()) context->UpdateSubresource(t.texture.Get(), 0, nullptr, it->second->Pixels(), w * 4, 0);
            t.drawing = it->second->Drawings();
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

    // Makes a rig's triangles ready to draw.
    bool MakeSkin(const std::shared_ptr<const rig::Rig> &r, std::wstring *why) {
        Skin &s = skins[r.get()];
        if (s.indices) return true;
        s.rig = r;
        s.fringe = rig::FringeOf(r->mesh);
        s.rest.clear();
        for (const rig::Vertex &v : r->mesh.vertices) s.rest.push_back(rig::RestPlace(r->mesh, v));
        s.span = SpanOf(s.rest);
        std::vector<uint16_t> all = r->mesh.triangles;
        all.insert(all.end(), s.fringe.triangles.begin(), s.fringe.triangles.end());
        D3D11_BUFFER_DESC desc{};
        desc.ByteWidth = (UINT)(all.size() * sizeof(uint16_t));
        desc.Usage = D3D11_USAGE_IMMUTABLE; desc.BindFlags = D3D11_BIND_INDEX_BUFFER;
        const D3D11_SUBRESOURCE_DATA data{all.data(), 0, 0};
        return SUCCEEDED(device->CreateBuffer(&desc, &data, &s.indices)) || Fail(why, L"cannot create a rig's mesh");
    }
    void Reaching(const sg::Values &values) {
        if (reached && reachingWith == values) return;
        reached = true;
        reachingWith = values;
        reaching.clear();
        const double W = d.width, H = d.height;
        const sg::Stage stage = sg::StageOn(d, W, H, {});
        const sg::Frame rest = sg::RestOn(d, values, attachments, ownSize, stage);
        for (const sg::Place &p : sg::Places(rest, ownSize, stage)) {
            if (p.placed->node->kind != sg::NodeKind::Particles || p.map.Flat()) continue;
            const Affine back = p.map.Inverse();
            bool across = true, down = true;
            for (const sg::Point corner : {sg::Point{0, 0}, sg::Point{W, 0}, sg::Point{W, H}, sg::Point{0, H}}) {
                const sg::Point at = back(corner);
                across = across && at.x > -1 && at.x < p.box.w + 1;
                down = down && at.y > -1 && at.y < p.box.h + 1;
            }
            reaching[p.placed->node] = {across, down};
        }
    }
    // Works out how every layer with a rig is held at this moment.
    void Pose(const std::vector<sg::Placed> &nodes) {
        for (const auto &p : nodes) {
            Pose(p.children);
            const auto r = p.rig.empty() ? rigs.end() : rigs.find(p.rig);
            if (r == rigs.end() || p.opacity <= 0) continue;
            const rig::Rig &rig = *r->second;
            Posed &at = posed[p.node];
            std::vector<rig::BonePose> pose = sg::PoseOf(p, rig, in->data.time);
            std::vector<float> shapes = sg::ShapesOf(p, rig);
            if (at.rig == &rig && at.pose.size() == pose.size() && !std::memcmp(at.pose.data(), pose.data(), pose.size() * sizeof(pose[0])) &&
                at.shapes == shapes)
                continue;
            at.rig = &rig;
            at.pose = std::move(pose);
            at.shapes = std::move(shapes);
            at.places.resize(rig.mesh.vertices.size());
            // The shapes move the points first, and the bones bend them from there (rig::Deform).
            rig::Deform(rig, rig::Solve(rig, at.pose), at.places.data(), at.shapes);
            at.span = SpanOf(at.places);
        }
    }
    // How far the bent layers in a group are outside their boxes at most, in the units the ground maps onto, and what is
    // attached to a layer outside the group's own picture, W x H of them: it goes wherever that layer does.
    double Reach(const sg::Placed &group, const sg::Ground &inside, double W, double H) const {
        double most = 0;
        for (const auto &c : group.children) {
            const sg::Ground ground = sg::Held(inside, c);
            const Size box = sg::BoxOf(c, c.width, c.height, ground.box, ownSize);
            if (c.opacity <= 0 || box.w <= 0 || box.h <= 0) continue;
            const Affine m = sg::PlaceIn(ground, c, box);
            if (c.ride) {
                std::vector<sg::Warp> bends = c.ride->warps;
                for (sg::Warp &w : bends) w.box = inside.map * w.box;
                for (int i = 0; i <= 8; ++i)
                    for (int j = 0; j <= 8; ++j) {
                        if (i % 8 && j % 8) continue;
                        const sg::Point p = sg::Through(bends, m({box.w * i / 8, box.h * j / 8}));
                        most = std::max({most, -p.x, -p.y, p.x - W, p.y - H});
                    }
            }
            if (c.node->kind == sg::NodeKind::Group) most = std::max(most, Reach(c, sg::Inside(ground, c, m, box, ownSize), W, H));
            else if (const auto at = posed.find(c.node); !c.rig.empty() && at != posed.end())
                most = std::max(most, at->second.Reach(box.w, box.h) * std::max(std::hypot(m.a, m.b), std::hypot(m.c, m.d)));
        }
        return most;
    }

    // What there is beyond the sides of a layer's box, which `q` carries onto the target. One that fills the screen
    // ends with its box. Any other may be anywhere, and sways whole, unless a side is along an edge of what can be
    // seen, as that of a figure is which the picture cuts off; a little inside it, it is free again. In a turned group
    // a side is measured against what can be seen turned back into the group's frame: how far its nearer end is beyond
    // a side of that, which is no further than the layer's side can then go in towards it.
    Room RoomFor(const sg::Placed &p, const Affine &q) const {
        Room room;
        if (!warps.empty()) return room;  // what it lies on takes its sides along
        if (p.full) room.sides = {};
        if (p.full || !onCanvas) return room;
        const Seen s = SeenHere();
        room.sides = sg::RoomOf(q, [&](int side, sg::Point p) { return s.Beyond(side, p); }, s.height);
        return room;
    }
    // What a bent layer spans. Held at its sides, a point is somewhere between where it rests and where its bones
    // take it.
    Span Spans(const Posed &at, bool held) const {
        if (!held) return at.span;
        const Span &s = at.span, &rest = skins.at(at.rig).span;
        return {std::min(s.left, rest.left), std::min(s.top, rest.top), std::max(s.right, rest.right), std::max(s.bottom, rest.bottom)};
    }
    const MaskView *MaskOf(const std::wstring &id) const {
        const auto it = id.empty() ? masks.end() : masks.find(id);
        return it == masks.end() ? nullptr : &it->second;
    }

    // A stencil for a target: it must have the target's very size.
    ID3D11DepthStencilView *StencilFor(const Texture &target) {
        D3D11_TEXTURE2D_DESC desc{};
        target.texture->GetDesc(&desc);
        return chain.Stencil((int)desc.Width, (int)desc.Height);
    }
    // Draws a bent layer's triangles: `c` says what they show, as for a quad over the picture, `q` carries the
    // layer's box onto the target, and `texel` is a pixel of the picture in the rig's units. Each triangle goes
    // over those before it, so that where strands overlap the later one covers the earlier; what the target
    // gets is the same as if the layer had been put together on its own first.
    // `sides` says where the layer reaches those of its box, when `c` has any of them hold it.
    bool Bend(const Texture &target, const Affine &q, DrawConstants c, const Posed &at, double texel, ID3D11ShaderResourceView *picture,
              ID3D11ShaderResourceView *mask, ID3D11ShaderResourceView *sides, std::wstring *why) {
        const rig::Mesh &mesh = at.rig->mesh;
        const Skin &skin = skins.at(at.rig);
        const double unit = std::min(std::hypot(q.a, q.b) / mesh.width, std::hypot(q.c, q.d) / mesh.height);  // pixels
        if (!(unit > 1e-9)) return true;
        const size_t inner = mesh.vertices.size(), outer = skin.fringe.border.size();
        // Wide enough for what filtering brings together: two pixels of the target, and more than one of the picture.
        const double seam = std::min(std::max(2 / unit, 1.5 * texel), 0.05 * rig::kUnits);
        twins.resize(outer);
        twinsAtRest.resize(outer);
        rig::PlaceFringe(mesh, skin.fringe, at.places.data(), seam, twins.data(), twinsAtRest.data());
        // Bent by what it lies on besides, its points are in the target's pixels: where `q` has them, and on through that.
        const bool bent = !warps.empty();
        Span onTarget;
        const auto place = [&](rig::Place v) {
            if (!bent) return v;
            const sg::Point p = sg::Through(warps, q({v.x, v.y}));
            v = {(float)p.x, (float)p.y};
            onTarget = {std::min(onTarget.left, v.x), std::min(onTarget.top, v.y), std::max(onTarget.right, v.x), std::max(onTarget.bottom, v.y)};
            return v;
        };
        if (!Points(inner + outer, [&](MeshPoint *to) {
                for (size_t i = 0; i < inner; ++i) *to++ = {place(at.places[i]), skin.rest[i]};
                for (size_t i = 0; i < outer; ++i) *to++ = {place(twins[i]), twinsAtRest[i]};
            }, why)) return false;
        ID3D11DepthStencilView *stencil = StencilFor(target);
        if (!stencil) return Fail(why, L"cannot allocate a rig's stencil");
        context->ClearDepthStencilView(stencil, D3D11_CLEAR_STENCIL, 1, 0);

        Corners(&c, bent ? Affine{} : q, target);
        c.inside = 1;
        context->UpdateSubresource(drawConstants.Get(), 0, nullptr, &c, 0, 0);
        Bind(target);
        Onto(target, stencil);
        // The fringe is as wide as a seam, beyond what the mesh spans.
        const double beyond = seam * unit + 2;
        double x0 = 1e30, y0 = 1e30, x1 = -1e30, y1 = -1e30;
        const Span span = Spans(at, sides != nullptr);
        for (const sg::Point corner : {sg::Point{span.left, span.top}, sg::Point{span.right, span.top}, sg::Point{span.left, span.bottom}, sg::Point{span.right, span.bottom}}) {
            const sg::Point p = q(corner);
            x0 = std::min(x0, p.x); y0 = std::min(y0, p.y); x1 = std::max(x1, p.x); y1 = std::max(y1, p.y);
        }
        if (bent) x0 = onTarget.left, y0 = onTarget.top, x1 = onTarget.right, y1 = onTarget.bottom;
        Reached(target, x0 - beyond, y0 - beyond, x1 + beyond, y1 + beyond);
        TakePoints(skin.indices.Get(), DXGI_FORMAT_R16_UINT);
        context->VSSetShader(meshVs.Get(), nullptr, 0);
        context->PSSetShader(drawPs.Get(), nullptr, 0);
        ID3D11Buffer *cb = drawConstants.Get();
        context->VSSetConstantBuffers(0, 1, &cb);
        context->PSSetConstantBuffers(0, 1, &cb);
        ID3D11SamplerState *s = sampler.Get();
        context->PSSetSamplers(0, 1, &s);
        ID3D11ShaderResourceView *views[2]{picture, mask};
        context->PSSetShaderResources(0, 2, views);
        context->VSSetSamplers(0, 1, &s);
        context->VSSetShaderResources(0, 1, &sides);
        const float factor[4]{};
        context->OMSetBlendState(Blended(target, sg::Blend::Normal), factor, 0xFFFFFFFF);
        context->OMSetDepthStencilState(marks.Get(), 1);
        context->DrawIndexed((UINT)mesh.triangles.size(), 0, 0);
        context->OMSetDepthStencilState(unmarked.Get(), 1);
        context->DrawIndexed((UINT)skin.fringe.triangles.size(), (UINT)mesh.triangles.size(), 0);
        context->OMSetDepthStencilState(nullptr, 0);
        ID3D11ShaderResourceView *none[2]{};
        context->PSSetShaderResources(0, 2, none);
        context->VSSetShaderResources(0, 1, none);
        LeavePoints();
        Onto(target, nullptr);
        return true;
    }

    // Draws `p` onto `target`, placed in `around`, or on what it is attached to as that is in it.
    bool DrawNode(const sg::Placed &p, const sg::Ground &around, size_t depth, const Texture &target, std::wstring *why) {
        if (p.opacity <= 0) return true;
        if (!p.ride || p.ride->warps.empty()) return DrawPlaced(p, sg::Held(around, p), depth, target, why);
        // Bent by that before what bends its group.
        std::vector<sg::Warp> outer = warps, all = p.ride->warps;
        for (sg::Warp &w : all) w.box = around.map * w.box;
        all.insert(all.end(), outer.begin(), outer.end());
        warps = std::move(all);
        const bool drew = DrawPlaced(p, sg::Held(around, p), depth, target, why);
        warps = std::move(outer);
        return drew;
    }
    bool DrawPlaced(const sg::Placed &p, const sg::Ground &ground, size_t depth, const Texture &target, std::wstring *why) {
        const Size box = sg::BoxOf(p, p.width, p.height, ground.box, ownSize);
        if (box.w <= 0 || box.h <= 0) return true;
        const Affine m = sg::PlaceIn(ground, p, box);
        if (!p.rig.empty()) return DrawBent(p, m, box, ground.box, depth, target, why);
        if (!p.effects.empty()) return DrawEffected(p, m, box, ground.box, depth, target, why);
        return DrawContent(p, m, box, ground.box, depth, target, {p.opacity, p.blend, &p.mask, BrightOf(p)}, why);
    }

    // How a node's content lands on what is below it. A group made brighter (`bright`) is drawn as one picture first,
    // as a faded one is, so that what is in it is made brighter once.
    struct Look {
        float opacity = 1;
        sg::Blend blend = sg::Blend::Normal;
        const std::wstring *mask = nullptr;
        float bright = 1;
        bool Plain() const { return opacity >= 1 && blend == sg::Blend::Normal && (!mask || mask->empty()) && bright == 1; }
    };
    // How many times SDR white a node's white is: as it says on a canvas of half floats, 1 on one of eight bits.
    float BrightOf(const sg::Placed &p) const { return fine ? std::max(1.f, At(p.values, L"hdr")[0]) : 1.f; }

    // Draws what `p` shows, its box (box.w x box.h in its own units) carried onto `target` by `m`.
    bool DrawContent(const sg::Placed &p, const Affine &m, Size box, Size parentBox, size_t depth, const Texture &target, const Look &look,
                     std::wstring *why) {
        const Affine q = m * Scale(box.w, box.h);
        const std::wstring none;
        const std::wstring &maskId = look.mask ? *look.mask : none;
        if (p.node->kind == sg::NodeKind::Group) {
            const sg::Ground inside = sg::Inside({Affine{}, parentBox, false}, p, m, box, ownSize);
            if (look.Plain()) {
                for (const auto &c : p.children) if (!DrawNode(c, inside, depth, target, why)) return false;
                return true;
            }
            if (depth >= kLayers) return Fail(why, L"groups are nested too deeply");
            Surface *own = chain.Borrow(target.width, target.height);
            if (!own) return Fail(why, L"cannot allocate a group layer");
            const Texture layer = View(*own, target.width, target.height);
            const float clear[4]{};
            context->ClearRenderTargetView(layer.target.Get(), clear);
            for (const auto &c : p.children) if (!DrawNode(c, inside, depth + 1, layer, why)) return false;
            DrawConstants c;
            Corners(&c, q, target);
            // What is in it is bent already; its mask goes as the middle of it does.
            const Affine from = (warps.empty() ? q : sg::Near(warps, q({.5, .5})) * q).Inverse();
            const float f0[4]{(float)from.a, (float)from.c, (float)from.e, 0}, f1[4]{(float)from.b, (float)from.d, (float)from.f, 0};
            std::copy(f0, f0 + 4, c.fromCanvas0); std::copy(f1, f1 + 4, c.fromCanvas1);
            c.whole = 1; c.mode = kLayer; c.opacity = look.opacity; c.bright = look.bright;
            c.sourceRect[0] = layer.u; c.sourceRect[1] = layer.v;
            ID3D11ShaderResourceView *mask = nullptr;
            Mask(&c, maskId, &mask);
            if (!Quad(target, c, look.blend, layer.view.Get(), mask, why, Part{})) return false;
            // What is drawn from it is on its way to the card: it can be drawn into again after that.
            chain.Return(own);
            return true;
        }
        if (p.node->kind == sg::NodeKind::Particles) {
            // Particles fly out of their box, so they are not culled by it; each is blended on its own. With a blend that
            // needs what is below, each would need it with the others on it: they are put together first, one over
            // another, and blended as one. So are those made brighter, which the picture of them all then is.
            if (sg::Mixes(look.blend) || look.bright != 1) {
                if (depth >= kLayers) return Fail(why, L"groups are nested too deeply");
                Surface *own = chain.Borrow(target.width, target.height);
                if (!own) return Fail(why, L"cannot allocate a layer");
                const Texture layer = View(*own, target.width, target.height);
                const float clear[4]{};
                context->ClearRenderTargetView(layer.target.Get(), clear);
                if (!DrawContent(p, m, box, parentBox, depth + 1, layer, {1, sg::Blend::Normal, look.mask}, why)) return false;
                DrawConstants over;
                over.canvas[0] = (float)target.width; over.canvas[1] = (float)target.height;
                over.whole = 1; over.mode = kLayer; over.opacity = look.opacity; over.bright = look.bright;
                over.sourceRect[0] = layer.u; over.sourceRect[1] = layer.v;
                if (!Quad(target, over, look.blend, layer.view.Get(), nullptr, why, Part{})) return false;
                chain.Return(own);
                return true;
            }
            ParticleSources sources;
            auto wear = [&](const Texture &t) {
                sources.back().push_back({t.view.Get(), t.u, t.v, t.premultiplied, {t.crop[0], t.crop[1], t.crop[2], t.crop[3]}});
            };
            for (const std::wstring &source : p.sources) {
                sources.emplace_back();
                if (const auto it = pictures.find(source); it != pictures.end()) wear(it->second);
                else if (const auto seq = sequences.find(source); seq != sequences.end())
                    for (const auto &t : seq->second) wear(t);
                if (sources.back().empty()) sources.pop_back();
            }
            Cut(target);
            ParticleTarget pt;
            pt.target = target.target.Get(); pt.width = target.width; pt.height = target.height;
            // Attached to a mesh, the emitter goes as its pivot does, and what it has given birth to with it.
            const Affine at = warps.empty() ? m : sg::Near(warps, m({p.pivotX * box.w, p.pivotY * box.h})) * m;
            pt.a = at.a; pt.b = at.b; pt.c = at.c; pt.d = at.d; pt.e = at.e; pt.f = at.f;
            pt.boxWidth = box.w; pt.boxHeight = box.h;
            pt.blend = Blended(target, look.blend); pt.opacity = look.opacity; pt.landing = (int)look.blend;
            if (OnBoth(target)) pt.light = light.target.Get();
            Reached(target, 0, 0, target.width, target.height);
            if (const auto it = maskId.empty() ? pictures.end() : pictures.find(maskId); it != pictures.end()) {
                pt.mask = it->second.view.Get(); pt.maskU = it->second.u; pt.maskV = it->second.v;
            }
            if (const auto it = reaching.find(p.node); it != reaching.end()) std::tie(pt.across, pt.down) = it->second;
            if (const auto born = p.text.find(L"emit-mask"); born != p.text.end() && !born->second.empty())
                if (const auto it = pictures.find(born->second); it != pictures.end()) {
                    pt.emitMask = it->second.view.Get(); pt.emitU = it->second.u; pt.emitV = it->second.v;
                    pt.emitEdition = Edition(born->second);
                }
            particles.Draw(p, sources, pt, in->data.time, density);
            return true;
        }
        if (!Visible(q, target)) return true;
        DrawConstants c;
        Corners(&c, q, target);
        c.opacity = look.opacity;
        c.bright = look.bright;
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
            // The middle of a picture the user chose, as much of it as covers the box's shape.
            if (t->cover && t->usedW > 0 && t->usedH > 0) {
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
        return Quad(target, c, look.blend, picture, mask, why, Part{});
    }

    // The part of a group's box, W x H pixels, that what is in it can be seen in after its effects: where its layers are,
    // and as far round them as the effects push. All of it where that is not known. A group as large as a figure that
    // holds only its eyes is bent where they are, which is a small part of the work. In steps, so that what hardly moves
    // leaves it the same, and with it what is kept of where it lies on the mesh (Lay).
    Part Filled(const sg::Placed &group, const sg::Ground &inside, int W, int H) const {
        constexpr const wchar_t *kKnown[]{L"bend", L"breathe", L"wave", L"rings", L"flow", L"jitter", L"haze", L"sheen", L"flicker", L"grade", L"grain"};
        constexpr double kStep = 1.0 / 32;
        for (const auto &e : group.effects)
            if (!e.effect || std::find(std::begin(kKnown), std::end(kKnown), e.effect->type) == std::end(kKnown)) return {};
        Part part{1, 1, 0, 0};
        for (const auto &c : group.children) {
            if (c.opacity <= 0) continue;
            if (c.ride || !c.effects.empty() || (c.node->kind != sg::NodeKind::Layer && c.node->kind != sg::NodeKind::Fill)) return {};
            const Size box = sg::BoxOf(c, c.width, c.height, inside.box, ownSize);
            if (box.w <= 0 || box.h <= 0) continue;
            Span span{0, 0, 1, 1};
            if (!c.rig.empty()) {
                const auto at = posed.find(c.node);
                if (at == posed.end()) return {};
                span = at->second.span;
            }
            const Affine m = sg::PlaceIn(inside, c, box);
            for (const float x : {span.left, span.right})
                for (const float y : {span.top, span.bottom}) {
                    const sg::Point p = m({x * box.w, y * box.h});
                    part = {std::min(part.left, p.x), std::min(part.top, p.y), std::max(part.right, p.x), std::max(part.bottom, p.y)};
                }
        }
        const double pushed = EffectChain::Margin(group.effects, W, H) + 2.0, x = pushed / W, y = pushed / H;
        return {std::floor((part.left - x) / kStep) * kStep, std::floor((part.top - y) / kStep) * kStep, std::ceil((part.right + x) / kStep) * kStep,
                std::ceil((part.bottom + y) / kStep) * kStep};
    }

    // A node with effects: its content drawn into its own picture at the size its box covers on the
    // canvas, the effects run over that, and the result composited by the node's transform, opacity,
    // blend and mask. Effects work in the node's own frame, so a turned node's bend still hangs from
    // its own top.
    bool DrawEffected(const sg::Placed &p, const Affine &m, Size box, Size parentBox, size_t depth, const Texture &target, std::wstring *why) {
        const auto [W, H] = Pixels(m * Scale(box.w, box.h), target);
        Effected &e = effected[p.node];
        // What swings out of its box in a group is not cut where the group's own picture ends.
        double reach = 0;
        if (p.node->kind == sg::NodeKind::Group && !rigs.empty())
            reach = Reach(p, sg::Inside({Affine{}, parentBox, false}, p, Scale(W / box.w, H / box.h), box, ownSize), W, H);
        e.margin = p.full ? 0 : EffectChain::Margin(p.effects, W, H, reach);
        const double mx = (double)e.margin / W, my = (double)e.margin / H;
        const Affine padded = Padded(m, box, mx, my);
        if (!Visible(padded, target)) return true;
        if (!RestPicture(p, p.effects, RoomFor(p, m * Scale(box.w, box.h)), W, H, box, parentBox, depth, &e, why, &m)) return false;
        DrawConstants c;
        Corners(&c, padded, target);
        c.opacity = p.opacity;
        c.bright = BrightOf(p);
        Show(&c, *e.picture, W, H, e.margin);
        ID3D11ShaderResourceView *mask = nullptr;
        Mask(&c, p.mask, &mask);
        Part part;
        if (p.node->kind == sg::NodeKind::Group && !warps.empty()) {
            const Part of = Filled(p, sg::Inside({Affine{}, parentBox, false}, p, Scale(1 / box.w, 1 / box.h), box, ownSize), W, H);
            const auto in = [](double v, double margin) { return std::clamp((v + margin) / (1 + 2 * margin), 0.0, 1.0); };
            part = {in(of.left, mx), in(of.top, my), in(of.right, mx), in(of.bottom, my)};
            if (of.left <= 0 && of.top <= 0 && of.right >= 1 && of.bottom >= 1) part = {};
            if (part.right <= part.left || part.bottom <= part.top) return true;
        }
        return Quad(target, c, p.blend, e.picture->view.Get(), mask, why, part);
    }
    // A box with a margin of mx and my of its size around it, as a unit square on what `m` maps onto.
    static Affine Padded(const Affine &m, Size box, double mx, double my) {
        return m * Move(-mx * box.w, -my * box.h) * Scale((1 + 2 * mx) * box.w, (1 + 2 * my) * box.h);
    }
    // Has a quad, or a mesh, over a box with its margin show a node's own picture.
    static void Show(DrawConstants *c, const Surface &picture, int W, int H, int margin) {
        c->mode = kTexture;
        c->sourceRect[0] = (float)(W + 2 * margin) / picture.width; c->sourceRect[1] = (float)(H + 2 * margin) / picture.height;
        const double mx = (double)margin / W, my = (double)margin / H;
        const float map[4]{(float)(1 + 2 * mx), (float)(1 + 2 * my), (float)-mx, (float)-my};
        std::copy(map, map + 4, c->maskMap);
    }
    // Where what can be seen lies in a picture that `onTarget` puts onto what is being drawn into now: the sides of the
    // part of the canvas that can be seen, in the picture's pixels, turned with it where it is turned on it. None where
    // what is drawn now does not lie as it does on the canvas, or the picture is flat.
    std::optional<Seen> SeenIn(const Affine &onTarget) const {
        if (!onCanvas || onTarget.Flat()) return std::nullopt;
        const Seen now = SeenHere();
        const bool turned = std::abs(onTarget.b) > 1e-9 * std::abs(onTarget.a) || std::abs(onTarget.c) > 1e-9 * std::abs(onTarget.d);
        if (now.upright && !turned) {
            const Affine back = onTarget.Inverse();
            const sg::Point a = back({-now.sides[0].c, -now.sides[1].c}), b = back({now.sides[2].c, now.sides[3].c});
            return Seen::Upright({std::min(a.x, b.x), std::min(a.y, b.y), std::max(a.x, b.x), std::max(a.y, b.y)});
        }
        // A side x * t.x + y * t.y = c of the target, where t = onTarget(p), is one of the picture's, by the length of
        // its new direction: how far beyond it a point is shrinks or grows as the picture is scaled on the target.
        Seen out;
        out.upright = false;
        for (int i = 0; i < 4; ++i) {
            const Seen::Side &s = now.sides[i];
            const double x = s.x * onTarget.a + s.y * onTarget.b, y = s.x * onTarget.c + s.y * onTarget.d, length = std::hypot(x, y);
            if (!(length > 0)) return std::nullopt;
            out.sides[i] = {x / length, y / length, (s.c - s.x * onTarget.e - s.y * onTarget.f) / length};
        }
        // The top and the bottom stay parallel, facing away from each other.
        out.height = out.sides[1].c + out.sides[3].c;
        return out;
    }
    // The node's content with `effects` run over it, in its own picture: drawn again only when something it
    // depends on has changed. `placed` puts its box onto the target: a group's layers that reach the side of what can be
    // seen are then held there in its picture too (RoomFor), as they are where the group has none.
    bool RestPicture(const sg::Placed &p, const std::vector<sg::PlacedEffect> &effects, const Room &room, int W, int H, Size box, Size parentBox,
                     size_t depth, Effected *kept, std::wstring *why, const Affine *placed = nullptr) {
        Effected &e = *kept;
        const int M = e.margin, w = W + 2 * M, h = H + 2 * M;
        // What bends it bends the picture, once it is whole.
        const Unbent flat(this);
        const std::optional<Seen> here = placed && flat.was.empty() ? SeenIn(*placed * Scale(box.w / W, box.h / H) * Move(-M, -M)) : std::nullopt;
        FrameKey key;
        LocalKey(p, effects, W, H, M, box, parentBox, &key);
        if (std::any_of(effects.begin(), effects.end(), [](const auto &effect) { return EffectChain::Pushes(*effect.effect); })) RoomKey(p, room, &key);
        // Where the picture is well inside what can be seen, nothing in it is held, wherever it is.
        if (here) {
            const double within = .005 * here->height;
            bool inside = true;
            for (int i = 0; i < 4; ++i)
                for (const sg::Point corner : {sg::Point{0, 0}, sg::Point{(double)w, 0}, sg::Point{0, (double)h}, sg::Point{(double)w, (double)h}})
                    inside = inside && here->Beyond(i, corner) + within <= 0;
            if (!inside)
                for (const Seen::Side &side : here->sides) key.Add(side.x, side.y, side.c);
        }
        if (key != e.key || !e.picture) {
            e.key.Clear();
            if (!chain.Keep(&e.picture, w, h)) return Fail(why, L"cannot allocate an effect picture");
            const Texture picture = View(*e.picture, w, h);
            const float clear[4]{};
            context->ClearRenderTargetView(picture.target.Get(), clear);
            const bool outside = onCanvas;
            const std::optional<Seen> was = seenHere;
            onCanvas = here.has_value();
            seenHere = here;
            const bool drew = DrawContent(p, Move(M, M) * Scale(W / box.w, H / box.h), box, parentBox, depth, picture, {}, why);
            onCanvas = outside;
            seenHere = was;
            if (!drew) return false;
            if (!chain.Run(effects, {W, H, M, p.full, room, MaskOf(p.mask)}, e.picture.get(), masks, shaders, in->data, soft, why)) return false;
            e.key = std::move(key);
        }
        return true;
    }

    // A layer with a rig: its picture with its effects and its mask, as it is at rest, then bent. So what is
    // painted on the hair, and an effect's area, go with the hair; and the picture at rest is kept while only
    // the bones move. Light and blur go past the outline, where the mesh ends: from the first effect that
    // spreads on, they run over the bent picture, their masks bent by the same mesh.
    bool DrawBent(const sg::Placed &p, const Affine &m, Size box, Size parentBox, size_t depth, const Texture &target, std::wstring *why) {
        const auto found = posed.find(p.node);
        if (found == posed.end()) return Fail(why, L"missing rig " + p.rig);
        const Posed &at = found->second;
        const Affine q = m * Scale(box.w, box.h);
        const auto [W, H] = Pixels(q, target);
        const auto split = std::find_if(p.effects.begin(), p.effects.end(), [](const sg::PlacedEffect &e) { return EffectChain::Spreads(*e.effect); });
        const std::vector<sg::PlacedEffect> before(p.effects.begin(), split), after(split, p.effects.end());
        // Where it can be seen: what the mesh spans, and what spreads from there.
        const double spread = after.empty() || p.full ? 0 : EffectChain::Margin(after, W, H);
        const double ex = (spread + 3) / W, ey = (spread + 3) / H;
        const Room room = RoomFor(p, q);
        const Span span = Spans(at, room.Tight());
        const Affine spans = q * Move(span.left - ex, span.top - ey) * Scale(span.right - span.left + 2 * ex, span.bottom - span.top + 2 * ey);
        if (!Visible(spans, target)) return true;

        DrawConstants c;
        ID3D11ShaderResourceView *picture = nullptr, *mask = nullptr, *sides = nullptr;
        double texel = 0;
        Mask(&c, p.mask, &mask);
        Effected *e = p.effects.empty() ? nullptr : &effected[p.node];
        if (e) e->margin = before.empty() || p.full ? 0 : EffectChain::Margin(before, W, H);
        if (!before.empty()) {
            if (!RestPicture(p, before, room, W, H, box, parentBox, depth, e, why)) return false;
            Show(&c, *e->picture, W, H, e->margin);
            picture = e->picture->view.Get();
            texel = (double)at.rig->mesh.width / W;
            const double mx = (double)e->margin / W, my = (double)e->margin / H;
            if (room.Tight())
                sides = chain.Sides(picture, W + 2.0 * e->margin, H + 2.0 * e->margin, e->picture->width, e->picture->height,
                                    {-mx, -my, 1 + 2 * mx, 1 + 2 * my}, MaskOf(p.mask));
        } else {
            const Texture *t = nullptr;
            if (!LayerPicture(p, q, target, &t, why)) return false;
            if (!t || !t->view) return true;
            c.mode = kTexture;
            c.sourceRect[0] = t->u; c.sourceRect[1] = t->v;
            c.premultiplied = t->premultiplied ? 1.f : 0.f;
            const float map[4]{t->crop[2], t->crop[3], t->crop[0], t->crop[1]};
            std::copy(map, map + 4, c.maskMap);
            picture = t->view.Get();
            texel = at.rig->mesh.width * (double)t->crop[2] / std::max(1.0, (double)t->width * t->u);
            if (room.Tight())
                sides = chain.Sides(picture, (double)t->width * t->u, (double)t->height * t->v, t->width, t->height,
                                    {t->crop[0], t->crop[1], t->crop[2], t->crop[3]}, MaskOf(p.mask));
        }
        if (sides) std::copy(room.sides.begin(), room.sides.end(), c.room);
        if (after.empty()) {
            if (p.opacity >= 1 && p.blend == sg::Blend::Normal && BrightOf(p) == 1) return Bend(target, q, c, at, texel, picture, mask, sides, why);
            // Put together on its own first, so that strands do not show through each other.
            if (depth >= kLayers) return Fail(why, L"groups are nested too deeply");
            Surface *own = chain.Borrow(target.width, target.height);
            if (!own) return Fail(why, L"cannot allocate a layer");
            const Texture layer = View(*own, target.width, target.height);
            const float clear[4]{};
            context->ClearRenderTargetView(layer.target.Get(), clear);
            if (!Bend(layer, q, c, at, texel, picture, mask, sides, why)) return false;
            DrawConstants over;
            Corners(&over, spans, target);
            over.whole = warps.empty() ? 0.f : 1.f;
            over.mode = kLayer; over.opacity = p.opacity; over.bright = BrightOf(p);
            over.sourceRect[0] = layer.u; over.sourceRect[1] = layer.v;
            if (!Quad(target, over, p.blend, layer.view.Get(), nullptr, why, Part{})) return false;
            chain.Return(own);
            return true;
        }

        // Bent into a picture of its own, in the layer's frame, with room for how far it swings.
        e->bentMargin = p.full ? 0 : EffectChain::Margin(after, W, H, at.Reach(W, H));
        const int M = e->bentMargin, w = W + 2 * M, h = H + 2 * M;
        FrameKey key;
        LocalKey(p, before, W, H, M, box, parentBox, &key);
        key.Add(p.mask, Edition(p.mask), room.sides);
        PoseKey(p, &key);
        EffectsKey(after, &key);
        if (key != e->bentKey || !e->bent) {
            const Unbent flat(this);
            e->bentKey.Clear();
            if (!chain.Keep(&e->bent, w, h)) return Fail(why, L"cannot allocate an effect picture");
            const Affine inside = Move(M, M) * Scale(W, H);
            const float clear[4]{};
            const Texture bent = View(*e->bent, w, h);
            context->ClearRenderTargetView(bent.target.Get(), clear);
            if (!Bend(bent, inside, c, at, texel, picture, mask, sides, why)) return false;
            // The masks of those effects, bent the same way, each in a picture borrowed until they have run.
            std::map<std::wstring, MaskView> moved;
            std::vector<Surface *> borrowed;
            const auto giveBack = [&] { for (Surface *s : borrowed) chain.Return(s); };
            for (const auto &effect : after) {
                const auto from = effect.mask.empty() ? masks.end() : masks.find(effect.mask);
                if (from == masks.end() || moved.count(effect.mask)) continue;
                Surface *taken = chain.Borrow(w, h, true);
                if (!taken) return giveBack(), Fail(why, L"cannot allocate an effect's mask");
                borrowed.push_back(taken);
                const Surface &s = *taken;
                const Texture over = View(s, w, h);
                context->ClearRenderTargetView(over.target.Get(), clear);
                DrawConstants mc;
                mc.mode = kTexture;
                mc.sourceRect[0] = from->second.u; mc.sourceRect[1] = from->second.v;
                std::copy(std::begin(c.room), std::end(c.room), mc.room);
                if (!Bend(over, inside, mc, at, texel, from->second.view, nullptr, sides, why)) return giveBack(), false;
                moved[effect.mask] = {s.view.Get(), (float)w / s.width, (float)h / s.height, true};
            }
            const bool ran = chain.Run(after, {W, H, M, p.full, room}, e->bent.get(), moved, shaders, in->data, soft, why);
            giveBack();
            if (!ran) return false;
            e->bentKey = std::move(key);
        }
        DrawConstants out;
        Corners(&out, Padded(m, box, (double)M / W, (double)M / H), target);
        out.opacity = p.opacity;
        out.bright = BrightOf(p);
        Show(&out, *e->bent, W, H, M);
        return Quad(target, out, p.blend, e->bent->view.Get(), nullptr, why, Part{});
    }

    // --- What drawing depends on --------------------------------------------------------------------------------
    // Key() is for the whole frame, node by node: when it is the same as the last frame's, the canvas already holds the
    // picture. LocalKey() is for a picture a node keeps of its own (RestPicture, DrawBent). Both take what a node shows
    // from ContentKey(), so whatever drawing comes to read goes into one place:
    //   - where a node is, and how it lies on what is below it: Key(), which its own picture does not depend on;
    //   - what it shows, wherever it is: ContentKey();
    //   - how its rig is bent: PoseKey().
    // Each takes the structure it reads apart into all its members, so that a new member stops the build here until
    // somebody has said where it goes.

    // A node and what is in it, as it is on what it is drawn onto.
    void Key(const sg::Placed &p, FrameKey *key) const {
        // `shown` is always true here: a node whose condition does not hold is not in the frame. The time and what the
        // node shows are ContentKey's, its bones and its shapes PoseKey's.
        const auto &[node, source, mask, x, y, w, h, pivotX, pivotY, turn, scaleX, scaleY, opacity, depth, anchor, shown, space, blend, fit, full,
                     frame, localTime, text, values, effects, rigId, bones, pictureIds, life, weights, children, ride] = p;
        key->Add(x, y, w, h, pivotX, pivotY, turn, scaleX, scaleY, opacity, depth, anchor, space, blend, fit, full);
        key->Add(mask, Edition(mask));
        PoseKey(p, key);
        key->Add(ride != nullptr);
        if (ride) RideKey(*ride, key);
        ContentKey(p, effects, key);
    }
    // A picture a node keeps: what it shows with `effects` run over it, in w x h pixels with `margin` round them. Its box
    // and its parent's say how large a unit is for what is in it, which the same pixels do not.
    void LocalKey(const sg::Placed &p, const std::vector<sg::PlacedEffect> &effects, int w, int h, int margin, Size box, Size parentBox, FrameKey *key) const {
        key->Add(w, h, margin, box.w, box.h, parentBox.w, parentBox.h);
        ContentKey(p, effects, key);
    }
    // What a node shows with `effects`, some or all of its own, run over it: the same wherever the node is put.
    void ContentKey(const sg::Placed &p, const std::vector<sg::PlacedEffect> &effects, FrameKey *key) const {
        // Words as well as numbers: a fit or colour stops chosen by a setting. Those that say where the node is come
        // along; they change with a setting alone.
        key->Add(p.node, p.source, Edition(p.source), p.frame, p.text);
        for (const auto &[name, value] : p.values)
            if (std::none_of(std::begin(kWhere), std::end(kWhere), [&](const wchar_t *where) { return name == where; })) key->Add(name, value);
        if (ShowsVideo(p)) key->Add(in->videoSequence, videoTexture.Get());
        if (lotties.count(p.source)) key->Add(p.localTime);
        if (shaders.count(p.source)) {
            key->Add(p.localTime);
            DataKey(key);
        }
        if (p.node->kind == sg::NodeKind::Particles) ParticlesKey(p, key);
        EffectsKey(effects, key);
        key->Add(p.children.size());
        for (const auto &c : p.children) Key(c, key);
    }
    // The numbers that say where a node is, how large, and how much of it shows.
    static constexpr const wchar_t *kWhere[]{L"x", L"y", L"width", L"height", L"pivot", L"rotation", L"scale", L"scale-x", L"scale-y", L"opacity", L"depth"};
    // How a layer's rig is bent (Pose).
    void PoseKey(const sg::Placed &p, FrameKey *key) const {
        const auto at = p.rig.empty() ? posed.end() : posed.find(p.node);
        if (at == posed.end()) return;
        for (const rig::BonePose &bone : at->second.pose) {
            const auto &[turn, x, y, along, across] = bone;
            key->Add(turn, x, y, along, across);
        }
        key->Add(at->second.shapes);
    }
    // What holding a node's picture at its sides depends on.
    void RoomKey(const sg::Placed &p, const Room &room, FrameKey *key) const {
        key->Add(room.sides);
        if (room.Tight()) key->Add(p.mask, Edition(p.mask));
    }
    // Particles move all the time, and how many there are follows the density setting. What they wear, the mask they are
    // born on, their curves over a life and how far their box reaches can change with a setting.
    void ParticlesKey(const sg::Placed &p, FrameKey *key) const {
        key->Add(in->data.time, density, p.life);
        for (const std::wstring &source : p.sources) key->Add(source, Edition(source));
        if (const auto it = p.text.find(L"emit-mask"); it != p.text.end()) key->Add(Edition(it->second));
        if (const auto it = reaching.find(p.node); it != reaching.end()) key->Add(it->second);
    }
    // A node's effects: their parameters and masks, the time when they move by themselves, and the inputs when an
    // author's shader can read them.
    void EffectsKey(const std::vector<sg::PlacedEffect> &effects, FrameKey *key) const {
        key->Add(effects.size());
        bool moves = false, reads = false;
        for (const auto &e : effects) {
            const auto &[effect, mask, mix, values] = e;
            // How much of it shows is one of its values. Those of one that shows nothing count as well: the room they ask
            // for round the picture says where its pixels come to lie.
            key->Add(effect, values);
            if (mix <= 0) continue;
            key->Add(mask, Edition(mask));
            moves = moves || sg::EffectMoves(*effect);
            reads = reads || !effect->source.empty();
        }
        if (moves) key->Add(in->data.time);
        if (reads) DataKey(key);
        if (!effects.empty()) key->Add(soft);
    }
    // What a node attached to a layer goes with: where that has it and how it is bent there. The layer may not be drawn
    // itself, nor the bone be one the document names.
    void RideKey(const sg::Ride &ride, FrameKey *key) const {
        const auto place = [&](const Affine &m) { key->Add(m.a, m.b, m.c, m.d, m.e, m.f); };
        const auto &[map, box, bends, screen] = ride;
        place(map);
        key->Add(box.w, box.h, screen, bends.size());
        for (const auto &[by, on] : bends) {
            place(on);
            key->Add(&by->surface().rig());
            for (const rig::BonePose &bone : by->pose()) {
                const auto &[turn, x, y, along, across] = bone;
                key->Add(turn, x, y, along, across);
            }
            key->Add(by->shapes());
            const auto &[room, edges] = by->hold();
            const bool held = by->hold().Any();
            key->Add(held);
            if (held) key->Add(room, edges->sides);
        }
    }
    // What an author's shader is given of the moment besides the time (ShaderInputs).
    void DataKey(FrameKey *key) const {
        // It is given no smoothed sound and neither the battery's state nor the power source.
        const auto &[time, day, wake, battery, progress, month, audio, audioSmoothed, batteryState, powerSource, mediaState] = in->data;
        key->Add(day, wake, battery, progress, month, audio, mediaState);
    }
    // The whole frame on a canvas of cw x ch, handed over as `layout` says with pieces beginning at `begins` of its nodes.
    FrameKey FrameKeyOf(const sg::Frame &frame, int cw, int ch, const PieceLayout &layout, const std::vector<size_t> &begins) const {
        FrameKey key;
        // The settings' values and the moment's data are in the frame, worked out, but for what the nodes read of them
        // directly; the sequence only counts the inputs, and the video's goes with the nodes that show it.
        const auto &[sequence, videoSequence, data, values, framing, pieces] = *in;
        const auto &[cameraX, cameraY, cameraScale, cameraRotation, nodes] = frame;
        const auto &[fit, focus, displays] = framing;
        key.Add(cw, ch, layout.width, layout.height, layout.columns, layout.rows, begins);
        key.Add(cameraX, cameraY, cameraScale, cameraRotation, fit, focus.x, focus.y, displays.size());
        for (const sg::Area &a : displays) key.Add(a.left, a.top, a.right, a.bottom);
        for (const auto &p : nodes) Key(p, &key);
        return key;
    }

    // What drawing needs besides a scene: the shaders, states and timing queries.
    bool Pipeline(std::wstring *why) {
        if (!chain.Open(device.Get(), why) || !particles.Open(device.Get(), why)) return false;
        // Already compiled, so a scene's first frame never waits for the shader compiler.
        if (FAILED(device->CreateVertexShader(g_scene_draw_vs, sizeof(g_scene_draw_vs), nullptr, &drawVs)) ||
            FAILED(device->CreatePixelShader(g_scene_draw_ps, sizeof(g_scene_draw_ps), nullptr, &drawPs)) ||
            FAILED(device->CreatePixelShader(g_scene_mix_ps, sizeof(g_scene_mix_ps), nullptr, &mixPs)) ||
            FAILED(device->CreateVertexShader(g_scene_fullscreen_vs, sizeof(g_scene_fullscreen_vs), nullptr, &fullScreenVs)) ||
            FAILED(device->CreatePixelShader(g_pieces_whole, sizeof(g_pieces_whole), nullptr, &wholePs)) ||
            FAILED(device->CreatePixelShader(g_pieces_plain, sizeof(g_pieces_plain), nullptr, &plainPs)) ||
            FAILED(device->CreatePixelShader(g_pieces_limited, sizeof(g_pieces_limited), nullptr, &limitedPs)) ||
            FAILED(device->CreatePixelShader(g_pieces_solved, sizeof(g_pieces_solved), nullptr, &solvedPs)))
            return Fail(why, L"cannot create the scene renderer's shaders");
        const D3D11_INPUT_ELEMENT_DESC point[]{
            {"POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, offsetof(MeshPoint, place), D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, offsetof(MeshPoint, rest), D3D11_INPUT_PER_VERTEX_DATA, 0}};
        D3D11_DEPTH_STENCIL_DESC ds{};
        ds.StencilEnable = TRUE; ds.StencilReadMask = ds.StencilWriteMask = 0xFF;
        ds.FrontFace = {D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_REPLACE, D3D11_COMPARISON_ALWAYS};
        ds.BackFace = ds.FrontFace;
        D3D11_DEPTH_STENCIL_DESC once = ds;
        once.FrontFace.StencilFunc = once.BackFace.StencilFunc = D3D11_COMPARISON_NOT_EQUAL;
        if (FAILED(device->CreateVertexShader(g_scene_mesh_vs, sizeof(g_scene_mesh_vs), nullptr, &meshVs)) ||
            FAILED(device->CreateInputLayout(point, 2, g_scene_mesh_vs, sizeof(g_scene_mesh_vs), &meshLayout)) ||
            FAILED(device->CreateDepthStencilState(&ds, &marks)) || FAILED(device->CreateDepthStencilState(&once, &unmarked)))
            return Fail(why, L"cannot create what bends layers");
        D3D11_BUFFER_DESC cb{};
        cb.Usage = D3D11_USAGE_DEFAULT; cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        cb.ByteWidth = sizeof(DrawConstants);
        if (FAILED(device->CreateBuffer(&cb, nullptr, &drawConstants))) return Fail(why, L"cannot create scene constants");
        cb.ByteWidth = sizeof(ShaderConstants);
        if (FAILED(device->CreateBuffer(&cb, nullptr, &shaderConstants))) return Fail(why, L"cannot create scene constants");
        cb.ByteWidth = sizeof(ShownConstants);
        const ShownConstants plain;
        const D3D11_SUBRESOURCE_DATA as{&plain, 0, 0};
        if (FAILED(device->CreateBuffer(&cb, &as, &shownConstants)) || FAILED(device->CreateBuffer(&cb, &as, &plainConstants)))
            return Fail(why, L"cannot create scene constants");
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
            // The same on a piece's light; a multiplying layer gives it what is left of each colour (light.hlsli).
            bd.IndependentBlendEnable = TRUE;
            bd.RenderTarget[1] = bd.RenderTarget[0];
            if (i == (int)sg::Blend::Multiply) {
                bd.RenderTarget[1].SrcBlend = D3D11_BLEND_ZERO;
                bd.RenderTarget[1].DestBlend = D3D11_BLEND_SRC_COLOR;
            }
            if (FAILED(device->CreateBlendState(&bd, &bothBlends[i]))) return Fail(why, L"cannot create the scene blend states");
        }
        D3D11_BLEND_DESC bd{};
        bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        if (FAILED(device->CreateBlendState(&bd, &opaque))) return Fail(why, L"cannot create the scene blend states");
        // What mixPs has blended, and over it on a piece's light what it leaves of a component below.
        bd.IndependentBlendEnable = TRUE;
        bd.RenderTarget[1] = {TRUE, D3D11_BLEND_ONE, D3D11_BLEND_INV_SRC_ALPHA, D3D11_BLEND_OP_ADD, D3D11_BLEND_ONE, D3D11_BLEND_INV_SRC_ALPHA,
                              D3D11_BLEND_OP_ADD, D3D11_COLOR_WRITE_ENABLE_ALL};
        if (FAILED(device->CreateBlendState(&bd, &bothMixed))) return Fail(why, L"cannot create the scene blend states");
        D3D11_RASTERIZER_DESC rd{};
        rd.FillMode = D3D11_FILL_SOLID; rd.CullMode = D3D11_CULL_NONE; rd.DepthClipEnable = TRUE; rd.ScissorEnable = TRUE;
        if (FAILED(device->CreateRasterizerState(&rd, &raster))) return Fail(why, L"cannot create the scene rasterizer state");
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
float Renderer::CardMilliseconds() const { return s_ ? s_->gpuMs : 0; }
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
    if (!sg::ReadRigs(s->d, [&](const std::wstring &file, std::vector<uint8_t> *bytes) {
            const auto *f = sg::Find(s->files, file);
            if (f) *bytes = f->bytes;
            return f != nullptr;
        }, &s->rigs, why)) return false;
    for (const auto &[id, r] : s->rigs) if (!s->MakeSkin(r, why)) return false;
    s->attachments.Use(s->rigs, [at = s.get()](const sg::Placed &p) { return at->Reaches(p); });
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
    const uint64_t bytes = scenedraft::VideoBytes(width, height, mask ? scenedraft::Format::Mask : scenedraft::Format::Color);
    s.Reclaim(bytes);
    State::Draft d;
    d.mask = mask;
    // Twice the limit, for a document's pictures beside those of the one it takes the place of.
    if (s.textureBytes + bytes > 2 * scenedraft::kMaxVideoBytes) d.why = L"the pictures take too much video memory";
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
    // Where the side of the display cuts a layer off, its picture says how what is attached to it lies there (Reaching).
    if (sg::Attaches(s.d)) s.reached = false;
    return true;
}

bool Renderer::KeepRig(uint32_t number, const uint8_t *bytes, size_t size, std::wstring *why) {
    if (!s_ || !s_->live) return Fail(why, L"the scene is not being made");
    if (s_->draftRigs.count(number) || s_->drafts.count(number) || s_->draftRigs.size() >= 4 * sg::kMaxRigs)
        return Fail(why, L"too many rigs, or one made twice");
    auto r = std::make_shared<rig::Rig>();
    if (!rig::Read(bytes, size, r.get(), why)) return false;
    s_->draftRigs[number] = std::move(r);
    return true;
}

bool Renderer::DropPicture(uint32_t number, std::wstring *why) {
    if (!s_) return Fail(why, L"the scene is not being made");
    auto &s = *s_;
    if (s.draftRigs.erase(number)) return true;  // the document shown has its own hold of it
    const auto it = s.drafts.find(number);
    if (it == s.drafts.end()) return Fail(why, L"no such picture");
    State::Draft &d = it->second;
    // The document shown keeps its own hold of the texture, if it still names it.
    s.Settle(&d);
    if (d.picture.texture) {
        const uint64_t bytes = scenedraft::VideoBytes(d.picture.width, d.picture.height, d.mask ? scenedraft::Format::Mask : scenedraft::Format::Color);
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
    sg::Rigs rigs;
    for (const auto &a : next.assets) {
        if (a.kind == sg::AssetKind::Sound) continue;
        const auto n = named.find(a.id);
        if (a.kind == sg::AssetKind::Rig) {
            const auto r = n == named.end() ? s.draftRigs.end() : s.draftRigs.find(n->second);
            if (r != s.draftRigs.end()) rigs[a.id] = r->second;
            continue;  // one that is missing is found below
        }
        const auto d = n == named.end() ? s.drafts.end() : s.drafts.find(n->second);
        if (d == s.drafts.end()) return Fail(why, L"there are no pixels for " + a.id);
        if (!d->second.picture.texture) return Fail(why, a.id + L": " + d->second.why);
        if (d->second.mask != (a.kind == sg::AssetKind::Mask)) return Fail(why, a.id + L" has the pixels of the other kind");
        s.Settle(&d->second);
        pictures[a.id] = d->second.picture;
        bound[a.id] = n->second;
    }
    if (!sg::CheckRigs(next, rigs, why)) return false;
    for (const auto &[id, r] : rigs) if (!s.MakeSkin(r, why)) return false;
    // Those dropped while the document before showed them go with it.
    for (const auto &[asset, number] : s.bound)
        if (!s.drafts.count(number)) {
            const State::Texture &t = s.pictures[asset];
            const sg::Asset *was = s.d.FindAsset(asset);
            s.released += scenedraft::VideoBytes(t.width, t.height, was && was->kind == sg::AssetKind::Mask ? scenedraft::Format::Mask : scenedraft::Format::Color);
        }
    // Nothing that points into the document shown until now may outlive it.
    s.HandOn(next);
    s.posed.clear();
    s.reaching.clear();
    s.reached = false;
    s.rigs = std::move(rigs);
    s.laid.clear();
    s.sided.clear();
    s.attachments.Use(s.rigs, [at = &s](const sg::Placed &p) { return at->Reaches(p); });
    for (auto it = s.skins.begin(); it != s.skins.end();)
        it = std::any_of(s.rigs.begin(), s.rigs.end(), [&](const auto &r) { return r.second.get() == it->first; }) ? std::next(it) : s.skins.erase(it);
    s.drawn.clear();
    s.masks.clear();
    s.lastKey.Clear();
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
}

bool Renderer::Draw(const Inputs &in, ID3D11Texture2D *video, ID3D11Texture2D *output, float scale, float *ms, std::wstring *why,
                    bool wait, size_t room, PiecesDrawn *pieces) {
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
    // A scene with highlights is drawn in half floats; one without, in eight bits as ever. A scene being made can come
    // to have them or no longer: everything drawn is then drawn again, in the other kind of picture.
    s.brightest = sg::Brightest(s.d);
    if (const bool fine = s.brightest > 1; fine != s.fine) {
        s.fine = fine;
        s.effected.clear();
        s.chain.Trim();
        s.chain.SetFine(fine);
        s.canvas = s.light = s.under = State::Texture{};
        s.lastKey.Clear();
    }
    D3D11_TEXTURE2D_DESC od{};
    output->GetDesc(&od);
    {
        // Half floats go to an output of half floats as they are, past white and all; to one of eight bits they are
        // brought within SDR white.
        ShownConstants shown;
        if (s.fine) {
            shown.brightest = (float)s.brightest;
            shown.sdr = od.Format == kHalfFloats ? 0.f : 1.f;
        }
        s.context->UpdateSubresource(s.shownConstants.Get(), 0, nullptr, &shown, 0, 0);
    }
    if (s.canvas.width != cw || s.canvas.height != ch) {
        // Effect pictures were sized for the old canvas.
        s.effected.clear();
        s.chain.Trim();
        s.chain.Spare((uint64_t)cw * ch * 4 * 4);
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
    const sg::Stage stage = sg::StageOn(s.d, cw, ch, in.framing);
    const sg::Frame frame = sg::FrameOn(s.d, in.values, in.data, s.attachments, s.ownSize, stage);
    if (!s.rigs.empty()) s.Pose(frame.nodes);
    s.Reaching(in.values);
    const PieceLayout layout = room ? PieceLayout(s.width, s.height, room) : PieceLayout((int)od.Width, (int)od.Height, 0);
    if (layout.TextureWidth() > od.Width || layout.TextureHeight() > od.Height) return Fail(why, L"the scene output has no room for its pieces");
    // Where each piece begins among the nodes drawn now. One that begins with a node the scene does not have, or
    // has below an earlier piece's, is nothing.
    std::vector<size_t> begins(pieces ? std::min({in.pieces.size(), room, kMaxPieces}) : 0);
    for (size_t i = begins.size(), next = frame.nodes.size(); i-- > 0; next = begins[i]) {
        size_t node = 0, at = 0;
        while (node < s.d.nodes.size() && s.d.nodes[node].id != in.pieces[i]) ++node;
        if (node < s.d.nodes.size()) while (at < frame.nodes.size() && (size_t)(frame.nodes[at].node - s.d.nodes.data()) < node) ++at;
        else at = next;
        begins[i] = std::min(at, next);
    }
    const size_t inFrame = begins.empty() ? frame.nodes.size() : begins.front();
    FrameKey key = s.FrameKeyOf(frame, cw, ch, layout, begins);
    key.Add(od.Format);
    const bool same = key == s.lastKey && (begins.empty() || s.drawnInto.Get() == output);
    const RECT whole{0, 0, layout.width, layout.height};
    const bool full = layout.width == cw && layout.height == ch;
    // The canvas is copied only to an output of its own kind that it is not to be brought within SDR white in.
    const bool copies = od.Format == (s.fine ? kHalfFloats : kEightBits);
    const auto give = [&](size_t part, const State::Texture &from, const RECT &area, ID3D11PixelShader *ps) {
        if (ps || !full || !copies) return s.Compose(output, layout, part, area, ps ? ps : part ? s.plainPs.Get() : s.wholePs.Get(), why);
        const D3D11_BOX box{(UINT)area.left, (UINT)area.top, 0, (UINT)area.right, (UINT)area.bottom, 1};
        const POINT at = layout.At(part);
        s.context->CopySubresourceRegion(output, 0, (UINT)(at.x + area.left), (UINT)(at.y + area.top), 0, from.texture.Get(), 0, &box);
        return true;
    };
    // What drawing worked in is let go of once a scene has stood still for a while; not between two steps of one that
    // moves a few times a second, which would make it anew for each.
    s.still = same ? std::min(s.still + 1, State::kStandsStill) : 0;
    if (!same || s.still == State::kStandsStill) s.chain.Frame();
    if (!same) {
        s.laid.erase(std::remove_if(s.laid.begin(), s.laid.end(), [](const State::Laid &l) { return !l.used; }), s.laid.end());
        for (State::Laid &l : s.laid) l.used = false;
        s.lastKey.Clear();
        s.drawnInto.Reset();
        s.drawnPieces = {};
        s.both = false;
        const float black[4]{0, 0, 0, 1};
        s.context->ClearRenderTargetView(s.canvas.target.Get(), black);
        const RECT all{0, 0, cw, ch};
        // The pixels whose middles are between the bars.
        const auto edge = [](double v) { return (LONG)std::ceil(v - .5); };
        const RECT between{edge(stage.left), edge(stage.top), edge(stage.right), edge(stage.bottom)};
        const auto draw = [&](size_t first, size_t last, const State::Texture &target) {
            for (size_t i = first; i < last; ++i) {
                const auto &p = frame.nodes[i];
                s.seen = (p.ride ? p.ride->screen : p.space == sg::Space::Screen) ? all : between;
                if (!s.DrawNode(p, sg::GroundOf(stage, frame, p), 0, target, why)) return false;
            }
            s.seen = all;
            return true;
        };
        if (!draw(0, inFrame, s.canvas)) return false;
        if (begins.empty()) s.light = s.under = State::Texture{};
        if (!begins.empty()) {
            if (!give(0, s.canvas, whole, nullptr)) return false;
            if (!s.Make(&s.light, cw, ch)) return Fail(why, L"cannot allocate a piece of the scene");
            // Those that do not divide are solved and those that shine limited, for which the canvas goes on being
            // drawn: up to the last one solved, and up to what is below the last one limited.
            const auto last = [&](size_t i) { return i + 1 < begins.size() ? begins[i + 1] : frame.nodes.size(); };
            std::array<bool, kMaxPieces> solve{}, limit{};
            size_t onCanvas = 0;
            for (size_t i = 0; i < begins.size(); ++i) {
                bool lit = false;
                // Stretched, a piece and what is under it are each blended between pixels, which is not the scene blended.
                solve[i] = !full || !State::Divides(frame.nodes, begins[i], last(i), &lit);
                // Light is cut at white only on a canvas of eight bits.
                limit[i] = !solve[i] && lit && !s.fine;
                if (solve[i]) onCanvas = i + 1;
                else if (limit[i]) onCanvas = i;
            }
            for (size_t i = 0; i < begins.size(); ++i) {
                s.landed = {};
                if (begins[i] < last(i)) {
                    const float clear[4]{};
                    s.context->ClearRenderTargetView(s.light.target.Get(), clear);
                    if (solve[i]) {
                        if (!s.Make(&s.under, cw, ch)) return Fail(why, L"cannot allocate a piece of the scene");
                        s.context->CopyResource(s.under.texture.Get(), s.canvas.texture.Get());
                    }
                    // One that is limited is drawn by itself while the canvas is what is below it, and laid on it after.
                    s.both = i < onCanvas && !limit[i];
                    const bool drawn = draw(begins[i], last(i), s.both ? s.canvas : s.light);
                    s.both = false;
                    if (!drawn) return false;
                }
                // On the output, with a pixel round it for what stretching blends in.
                RECT &r = s.drawnPieces.reach[i];
                if (s.landed.right > s.landed.left) {
                    if (full) r = s.landed;
                    else {
                        const double x = (double)layout.width / cw, y = (double)layout.height / ch;
                        r = {(LONG)std::max(0.0, std::floor((s.landed.left - 1) * x)), (LONG)std::max(0.0, std::floor((s.landed.top - 1) * y)),
                             (LONG)std::min((double)layout.width, std::ceil((s.landed.right + 1) * x)),
                             (LONG)std::min((double)layout.height, std::ceil((s.landed.bottom + 1) * y))};
                    }
                    if (!give(i + 1, s.light, r, solve[i] ? s.solvedPs.Get() : limit[i] ? s.limitedPs.Get() : nullptr)) return false;
                    if (limit[i] && i < onCanvas)
                        s.Compose(s.canvas.target.Get(), {0, 0, (float)cw, (float)ch, 0, 1}, s.landed, s.plainPs.Get(), s.blends[(int)sg::Blend::Normal].Get(), nullptr);
                }
            }
            s.drawnPieces.count = begins.size();
            s.drawnInto = output;
        }
        s.lastKey = std::move(key);
    }
    if (begins.empty() && !give(0, s.canvas, whole, nullptr)) return false;
    if (pieces) *pieces = s.drawnPieces;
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
