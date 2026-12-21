// A theme's wallpaper blur on the graphics card, for the logon screen's windows: the same three
// steps as animelogon/blur.h on the processor (shaders/blur.hlsl), so the blurred wallpaper matches
// the still baked from it. The wallpaper is drawn into the target Begin hands out, at the window's
// size and as much past it as `margins` say (blur.h Reach: the wall around a display, when
// spanning); End draws the window's part of it blurred into the window. Its textures are kept for
// each size it is asked for. The shape of a layer cut out of the wallpaper (animelogon/layers.h), drawn
// into the picture's alpha, is blurred with it, and DrawThroughShape then draws the layer.
#pragma once

#include <d3d11.h>
#include <wrl/client.h>

#include <map>
#include <tuple>

#include "animelogon/blur.h"
#include "animelogon/pluginipc.h"

class GpuBlur {
public:
    // Its shaders, constants and sampler on `device`. False if any cannot be made.
    bool Create(ID3D11Device *device);
    // The shaders that blur a shape too, made the first time they are asked for: most themes have no layers.
    bool TakesShapes();

    // Where to draw the picture to blur: `width` x `height` for the window, with `margins` more on
    // each side, the window's part starting at (margins.left, margins.top), in `format` -- the window's,
    // so that an HDR display's picture keeps what is past SDR white. Null if its textures cannot be made.
    ID3D11RenderTargetView *Begin(UINT width, UINT height, float sigma, const animelogon::blur::Margins &margins = {},
                                  DXGI_FORMAT format = DXGI_FORMAT_B8G8R8A8_UNORM);
    // Draws the window's part of what was drawn since Begin into `target` (the window's size),
    // blurred by the sigma given to Begin, in pixels. Leaves no render target or shader resource bound.
    // With `shape` (after TakesShapes), the alpha of what was drawn is blurred too, for DrawThroughShape.
    // Without a `target` only the blurring is done.
    bool End(ID3D11DeviceContext *context, ID3D11RenderTargetView *target, bool shape = false);
    // Draws the window's part of what the last End blurred into `target` through its shape: each colour
    // times the shape, the shape as alpha, for the caller's blend state to lay over what is there.
    bool DrawThroughShape(ID3D11DeviceContext *context, ID3D11RenderTargetView *target);
    // The same through a cover of several channels (animelogon/pluginipc.h Command::layerCount), four in each of
    // `cover`, which, begun alike, blurred it with their End; the second may be none. As far as channel `of` covers a
    // pixel past what channel `above` does, or where that is -1 all of it.
    bool DrawThroughCover(ID3D11DeviceContext *context, ID3D11RenderTargetView *target,
                          const GpuBlur *const (&cover)[animelogon::pluginipc::kCovers], int of, int above);

    // For a scene in pieces (animelogon/layers.h), after TakesPieces and the End that blurred what is under its
    // lowest piece: Piece gives the picture drawn since Begin, to lay the next piece over, its alpha becoming
    // what the piece covers; EndPiece blurs that; and DrawPiece draws the piece into `target`, blurred as the
    // whole scene is, for the caller's blend state to lay over what is there.
    bool TakesPieces();
    ID3D11RenderTargetView *Piece() const { return last_ ? last_->picture.rtv.Get() : nullptr; }
    bool EndPiece(ID3D11DeviceContext *context);
    bool DrawPiece(ID3D11DeviceContext *context, ID3D11RenderTargetView *target);

private:
    struct Surface {
        Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
        Microsoft::WRL::ComPtr<ID3D11RenderTargetView> rtv;
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> srv;
    };
    // The picture at the window's size, and two of cells at a factor-th of it.
    struct Surfaces {
        Surface picture, cells, across;
        Surface before;  // for pieces: the cells of the scene up to the one last blurred
        UINT cellsW = 0, cellsH = 0;
    };

    bool Make(Surface *s, UINT width, UINT height, DXGI_FORMAT format);
    void Bind(ID3D11DeviceContext *context);
    void Blur(ID3D11DeviceContext *context, Surfaces &s, bool shape);
    void Up(ID3D11DeviceContext *context, ID3D11PixelShader *shader, ID3D11RenderTargetView *target, int of = -1, int above = -1);
    void Pass(ID3D11DeviceContext *context, ID3D11PixelShader *shader, ID3D11ShaderResourceView *from,
              ID3D11RenderTargetView *to, UINT width, UINT height);

    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    Microsoft::WRL::ComPtr<ID3D11VertexShader> vs_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> box_, gauss_, up_, boxShape_, gaussShape_, upShape_, upPiece_, upCover_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> constants_;
    Microsoft::WRL::ComPtr<ID3D11SamplerState> sampler_;
    std::map<std::tuple<UINT, UINT, int, DXGI_FORMAT>, Surfaces> surfaces_;  // by width, height, factor and format
    Surfaces *now_ = nullptr;     // between Begin and End
    Surfaces *last_ = nullptr;    // what the last End blurred
    Surfaces *shaped_ = nullptr;  // what the last End blurred with its shape
    UINT width_ = 0, height_ = 0;            // the window
    UINT pictureW_ = 0, pictureH_ = 0;       // the picture, margins included
    animelogon::blur::Margins margins_;
    int factor_ = 1;
    float sigma_ = 0.0f;
};
