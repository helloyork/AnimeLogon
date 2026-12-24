// The effects a scene node can carry: our built-in ones and authors' effect shaders, run in order
// over the node's own picture before it is composited. Runs only in the sandboxed renderer.
#pragma once
#include <d3d11.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <map>
#include <memory>
#include <string>
#include <vector>
#include "animelogon/scenegraph.h"
#include "contract.h"

namespace animelogon::scene {

// The constants for an author's shader: the inputs at `time`, a `width` x `height` target and the
// slots in `values` whose names are "<prefix>0".."<prefix>15".
ShaderConstants ShaderInputs(const scenegraph::Inputs &data, double time, int width, int height,
                             const std::map<std::wstring, std::array<float, 4>> &values, const std::wstring &prefix);

// An offscreen picture. Its texture can be larger than the part in use, so that a picture whose
// size changes a little from frame to frame does not need a new texture every frame.
struct Surface {
    Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> view;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> target;
    int width = 0, height = 0;  // the texture's size
    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
    // The texture's side for n pixels of it in use: n itself, or with `room` n rounded up to a whole step, 64 pixels
    // and twice that from each 1024 on, so that a picture is at most an eighth larger and a size moving a little
    // seldom needs another texture. It depends on nothing else, and above all not on the sizes the picture had
    // before: a picture read between its pixels is read where the place given, a fraction of the texture's size,
    // lands after rounding, so the same frame read from a texture of another size comes out a level different here
    // and there.
    static int Side(int n, bool room) {
        if (!room) return n;
        int step = 64;
        while (step * 16 <= n) step *= 2;
        return (n + step - 1) / step * step;
    }
    // Makes the texture that size, empty, keeping the one there is if it already is.
    bool Fit(ID3D11Device *device, int w, int h, bool room = true, DXGI_FORMAT pixels = DXGI_FORMAT_B8G8R8A8_UNORM);
};

// A mask texture and the part of it the picture uses.
struct MaskView {
    ID3D11ShaderResourceView *view = nullptr;
    float u = 1, v = 1;
    bool padded = false;  // it lies over the node's whole picture, margin included, and not over its box
};

// How far a picture goes on out of sight beyond the left, top, right and bottom side of its box, in parts of the
// box: 0 where the side is the end of what there is to see, kFree where it is not and may be anywhere.
struct Room {
    static constexpr float kFree = 1e6f;
    std::array<float, 4> sides{kFree, kFree, kFree, kFree};
    // Whether a side is so near the end that what is pushed must be kept from coming away from it.
    bool Tight() const { return *std::min_element(sides.begin(), sides.end()) < 1; }
};

// Where a node's picture is: `width` x `height` pixels with the box `margin` pixels in from each
// edge. `extend` repeats the box's edge pixels outward instead of reading transparency there, for
// pictures meant to cover the screen.
struct EffectBox {
    int width = 0, height = 0, margin = 0;
    bool extend = false;
    Room room;
    const MaskView *over = nullptr;  // the node's own mask, which it is seen through
    int Used(bool across) const { return (across ? width : height) + 2 * margin; }
};

// The largest side of a node's effect picture, margin included.
constexpr int kMaxEffectPicture = 8192;

class EffectChain;
// One of the chain's pictures kept from frame to frame while what it shows does not change (EffectChain::Keep). Let
// go of, or made another size, it goes back to the chain, where it stays a while for whatever needs that size next:
// a size going back and forth between two finds the texture it had a moment ago. The chain must outlive it.
class KeptSurface {
public:
    KeptSurface() = default;
    KeptSurface(KeptSurface &&other) noexcept { *this = std::move(other); }
    KeptSurface &operator=(KeptSurface &&other) noexcept;
    KeptSurface(const KeptSurface &) = delete;
    KeptSurface &operator=(const KeptSurface &) = delete;
    ~KeptSurface() { Release(); }
    Surface *get() const { return surface_; }
    Surface &operator*() const { return *surface_; }
    Surface *operator->() const { return surface_; }
    explicit operator bool() const { return surface_ != nullptr; }
    void Release();
private:
    friend class EffectChain;
    EffectChain *chain_ = nullptr;
    Surface *surface_ = nullptr;
};

class EffectChain {
public:
    EffectChain();
    ~EffectChain();
    bool Open(ID3D11Device *device, std::wstring *why);
    // How many pixels the effects can move or spread a w x h box's picture outward.
    static int Margin(const std::vector<scenegraph::PlacedEffect> &effects, int width, int height);
    // The same with room for what reaches out of the box by itself, `reach` pixels of it.
    static int Margin(const std::vector<scenegraph::PlacedEffect> &effects, int width, int height, double reach);
    // Whether an effect spreads the picture past its own outline, as light and blur do.
    static bool Spreads(const scenegraph::Effect &effect);
    // Whether an effect moves the picture from its place, so that it can come away from a side.
    static bool Pushes(const scenegraph::Effect &effect);
    // What of a picture reaches the sides that hold it: the top-left `width` x `height` of a texture whose size is
    // textureWidth x textureHeight, `crop` of the box (x, y, width, height as parts of it). Null when it cannot be made.
    // It is as it was made until the next call, or the next Run with such a box.
    ID3D11ShaderResourceView *Sides(ID3D11ShaderResourceView *picture, double width, double height, int textureWidth, int textureHeight,
                                    const std::array<double, 4> &crop, const MaskView *over);
    // The same read back, which waits for the graphics card.
    bool ReadSides(ID3D11ShaderResourceView *picture, double width, double height, int textureWidth, int textureHeight,
                   const std::array<double, 4> &crop, const MaskView *over, rig::Edges *out);
    // Runs `effects` in order over the picture in `a` (box.Used(true) x box.Used(false) of it, its texture as Fit
    // makes it for that), leaving the outcome there. `soft` (1, 2 or 4) is the coarsest resolution divisor blurs,
    // glows and rays may work at.
    bool Run(const std::vector<scenegraph::PlacedEffect> &effects, const EffectBox &box, Surface *a,
             const std::map<std::wstring, MaskView> &masks, const std::map<std::wstring, Microsoft::WRL::ComPtr<ID3D11PixelShader>> &shaders,
             const scenegraph::Inputs &data, int soft, std::wstring *why);
    // An offscreen picture for w x h (Fit with room), the renderer's until it is given back with Return; null when
    // the card has no room for it. Like those the effects work in, it is one of a few kept between frames by size. A `mask` has a single channel.
    Surface *Borrow(int w, int h, bool mask = false);
    void Return(Surface *surface);
    // A stencil for a target of exactly w x h, until the next call of anything here; null when the card has no room for it.
    ID3D11DepthStencilView *Stencil(int w, int h);
    // How many bytes of pictures of sizes that have gone by may stay for a while when another is made.
    void Spare(uint64_t bytes);
    // Makes `kept` a picture for w x h as Borrow would, keeping the one it has if that is already of the size.
    bool Keep(KeptSurface *kept, int w, int h);
    // Says that another frame begins, or goes by without anything to draw: what has been borrowed is back, and pictures
    // not used for a while go.
    void Frame();
    // Lets go of the pictures that are not kept, as when the canvas changes size.
    void Trim();
    // Whether the colour pictures from now on are half floats, for a scene with highlights (scenegraph.h Brightest),
    // or eight bits, as for every other.
    void SetFine(bool fine);
private:
    friend class KeptSurface;
    struct State;
    std::unique_ptr<State> s_;
    bool Chain(const std::vector<scenegraph::PlacedEffect> &effects, const EffectBox &box, Surface *a, Surface *b,
               const std::map<std::wstring, MaskView> &masks, const std::map<std::wstring, Microsoft::WRL::ComPtr<ID3D11PixelShader>> &shaders,
               const scenegraph::Inputs &data, int soft, std::wstring *why);
};

}  // namespace animelogon::scene
