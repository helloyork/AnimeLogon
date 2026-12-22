// The windows the wallpaper is drawn in: one per display, composed with DirectComposition
// above everything else on the Winlogon desktop. A swap chain per window; when one picture spans
// the displays, one swap chain for them all, so that every display shows the same frame -- if they are
// all SDR or all HDR. On a display Windows shows in HDR the chain is of half floats in scRGB, and what
// is drawn goes through the composition displaylight.h describes (DrawLit).
#pragma once

#include <windows.h>
#include <d3d11_1.h>
#include <dcomp.h>
#include <dxgi1_2.h>
#include <mfapi.h>
#include <wrl/client.h>

#include <map>
#include <memory>
#include <set>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

#include "animelogon/settings.h"
#include "displaylight.h"
#include "gpublur.h"
#include "plan.h"
#include "player.h"
#include "press.h"

class ComponentLayer;

class Presenter {
public:
    struct Target {
        RECT rect{};              // the display, in desktop pixels
        RECT canvas{};            // what the wallpaper is fitted to: the display, or all of them
        plan::Wallpaper wallpaper;
        bool showComponents = false;  // draw this window's components over it
    };

    Presenter() = default;
    ~Presenter();
    Presenter(const Presenter &) = delete;
    Presenter &operator=(const Presenter &) = delete;

    // The device, created while parked: on `adapter` (lockgpu.h) when one is given and it can make
    // one, else on Windows' default card, else WARP.
    bool CreateDevice(IDXGIAdapter1 *adapter = nullptr);
    void ReleaseDevice();
    ID3D11Device *device() const { return device_.Get(); }
    IMFDXGIDeviceManager *videoManager() const { return manager_.Get(); }
    // Whether the device stopped working (its card was reset or went away). The first time that is
    // found -- here, or by a call failing -- the log says what failed and the device's removed reason.
    bool DeviceLost();
    // That reason (gpulost.h) once the device is lost; S_OK until then.
    HRESULT RemovedReason() const { return removed_; }

    // Windows are created hidden, on the calling thread's desktop, one for each target with an
    // area. With `keepOld` the windows there were stay up, still showing their last picture,
    // until RetireOld: laying the screen out again for new displays builds and shows the new
    // windows first, so the screen is never uncovered in between.
    bool CreateWindows(const std::vector<Target> &targets, const wchar_t *windowClass, HINSTANCE instance,
                       bool keepOld = false);
    // Destroys the windows CreateWindows kept up.
    void RetireOld();
    // Destroys the windows, and with `all` those CreateWindows kept up too.
    void DestroyWindows(bool all = true);
    bool HasWindows() const { return !windows_.empty(); }
    HWND primary() const { return windows_.empty() ? nullptr : windows_.front().hwnd; }
    bool Owns(HWND hwnd) const;
    const std::vector<Target> &targets() const { return targets_; }
    // Puts another wallpaper on a target: the built-in one, when its own cannot be shown.
    void SetWallpaper(size_t target, const plan::Wallpaper &wallpaper);

    // The components drawn over the targets: for each target, the instances of `layer` it
    // shows, in order, and for each of those its place among the display's components, which its
    // wallpaper's layers are placed by (plan.h; without `places`, the place it has here). Null for none.
    // The component layer is not owned.
    void SetComponents(ComponentLayer *layer, const std::vector<std::vector<size_t>> &perTarget,
                       const std::vector<std::vector<size_t>> &places = {});
    // The components' own opacity, for fading them in over the wallpaper.
    void SetComponentOpacity(float opacity) { componentOpacity_ = opacity; }
    // Draws the components on the target covering `monitor` alone. False if none covers it.
    bool MoveComponentsTo(const RECT &monitor);
    // Whether target `i`'s display is one the components are drawn on now.
    bool TakesComponents(size_t i) const { return i < targets_.size() && targets_[i].showComponents; }
    // The primary window's components as Render draws them over its picture, onto `surface`
    // (`width` x `height`, the primary display's pixels) instead: what a plugin's engine is handed
    // when the screen is woken (plugins.h). False when that window shows none.
    // Of a plugin whose picture has layers (plan.h Covering) only those at one depth: directly under the layer
    // whose cover is in channel `under`, or with -1 those over all the layers.
    bool DrawPrimaryComponents(IDXGISurface *surface, UINT width, UINT height, int under = -1);
    // Takes the primary window off the screen and leaves the others: a plugin's engine has the
    // primary display, with the components in its picture.
    void HidePrimary();
    // The component button under `at`, in desktop pixels, on a target that shows its components
    // while they are not faded out; `display` is that target's display. None elsewhere.
    std::optional<press::Hit> PressableAt(POINT at, RECT *display) const;
    // Every component button and element with pointer events under `at`, as PressableAt looks, the
    // topmost last, in desktop pixels.
    std::vector<press::Hit> HoversAt(POINT at) const;
    // Where the pointer is for what the components' markup reads as Pointer (ComponentLayer::
    // SetPointerAt): at `at` in desktop pixels, or nowhere (null); `holding` is the instance whose
    // element the pointer holds down, if any. Then what the components show is to be set again
    // (ComponentLayer::SetPointer).
    void PointerAt(const POINT *at, std::optional<size_t> holding);

    // How far the windows' content has gone on its way out when woken: grown by `scale` about the
    // middle of each target's canvas, and moved up by `rise` of the canvas's height (-1 is the
    // whole canvas up) -- so when spanning, the wall moves as one (layout.h LeaveOf). Applied with
    // the next Render.
    void SetLeave(float scale, float rise) {
        leaveScale_ = scale;
        leaveRise_ = rise;
    }

    void Show();
    void Hide();
    bool visible() const { return visible_; }
    // Puts the windows back at the top of the topmost band if something is above them.
    void KeepOnTop();
    // Puts every window back over the display it was made for, at the top of the topmost band:
    // when the displays went away and came back as they were, Windows may have moved them meanwhile.
    void PutBack();

    // Seconds until the compositor begins its next frame (composepace.h), when it can say: never more
    // than one frame.
    bool SecondsToNextComposition(double *seconds) const;
    // The compositor's frame rate, or 0 if it cannot say.
    double CompositionRate() const;

    // The baked sign-in background, decoded while parked so that it can cover the screen the
    // moment it locks. Reloaded only when the file changes; false if there is none to show.
    bool LoadStill(const std::wstring &path);
    bool HasStill() const { return stillView_ != nullptr; }

    // Image wallpapers and scenes' stills, kept on the device between appearances by their file
    // (plan::Wallpaper::path), which `id` names. Asking for one starts reading it on another thread,
    // unless the device already holds it and the file has not changed since; ImageStatus says when
    // it is ready, and if it failed, why.
    enum class ImageState { Reading, Ready, Failed };
    // The shape of a wallpaper's layer (plan::Layer), kept as an image is, by its file: until it is ready,
    // and if it fails, the components are drawn without the layer.
    void RequestShape(const plan::Layer &layer);
    // `gain` and `offset` put the picture in another light as it is read (picture::Light): a plugin's
    // still in the light its engine starts at (plan.h Wallpaper::coverGain).
    void RequestImage(const std::wstring &id, const std::wstring &path, float gain = 1.0f, float offset = 0.0f);
    bool LoadImageNow(const std::wstring &id, const std::wstring &path, float gain = 1.0f, float offset = 0.0f);
    ImageState ImageStatus(const std::wstring &id, std::wstring *why = nullptr);
    // An HDR still's image.dds (plan::Wallpaper::hdrPath), kept as an image is by its file: what a display in HDR
    // draws of the wallpaper, brought onto it by its light (displaylight.h). Asked for only while a display may be in
    // HDR (MayShowHdr); a display found in HDR asks for it itself and shows the SDR picture until it is there.
    void RequestHdr(const std::wstring &path);
    // Whether a display has been in HDR: as the swap chains were made, or before there are any, as the displays of
    // `of` are now.
    bool MayShowHdr(const std::vector<Target> &of);
    // How an image wallpaper stands: its SDR picture's state, but Reading while an HDR still asked for is read. An
    // HDR still that cannot be read is logged, and its SDR picture drawn in its place.
    ImageState WallpaperStatus(const plan::Wallpaper &wallpaper, std::wstring *why = nullptr);
    // Another picture, B G R A, in the place of an image the device holds, until its file changes: one newer than the
    // file (momentstills.h). False when it holds none, or cannot take this one; Given: whether it has one.
    bool GiveImage(const std::wstring &id, const uint8_t *bgra, int width, int height);
    bool Given(const std::wstring &id) const;
    // Lets go of the images no target asked for this time.
    void KeepImages(const std::set<std::wstring> &ids);
    // The same of every layer of a picture that has them by themselves.
    bool HasOwnLayers(const plan::Wallpaper &wallpaper);
    // Whether the device holds how far a plugin's layers cover its still (plan::Wallpaper::stillCovers).
    bool HasStillCover(const plan::Wallpaper &wallpaper);
    // Whether the device holds a scene's still in pieces: the still itself is then not needed.
    bool HasStillParts(const plan::Wallpaper &wallpaper);

    struct Picture {
        enum class Kind {
            Black,
            Still,      // the baked sign-in background, while the wallpaper is not ready
            Video,      // `frame`
            Wallpaper,  // the target's image wallpaper or the built-in gradient
            Scene,
        };
        Kind kind = Kind::Black;
        const VideoPlayer::Frame *frame = nullptr;
        int videoW = 0, videoH = 0;
        // A video whose still (plan::Wallpaper::hdrStill) the display showed while the video was being opened: how
        // much of the still lies over `frame`, where the frame lies -- 1 hides the frame, and it fades out to 0, the
        // frame alone (stillfade.h). Under the components, and blurred as the frame is.
        float stillOver = 0.0f;
        ID3D11ShaderResourceView *scene = nullptr;
        int sceneW = 0, sceneH = 0;
        // The frame is the whole canvas's picture already, drawn as the theme's fit and focal point say.
        bool sceneFramed = false;
        float sceneMix = 0;
        // A scene with highlights (scenegraph.h Brightest): `scene` and its pieces are half floats, gamma-encoded with
        // 1 at SDR white, whose light goes this many times as far, brought onto each display as an HDR source is
        // (displaylight.h). 0 for frames of eight bits.
        float sceneLight = 0;
        // A plugin's front layer: its characters alone, premultiplied, the size of `scene`. Drawn
        // over the components.
        ID3D11ShaderResourceView *front = nullptr;
        // How far the layers of a plugin's picture cover `scene` (pluginipc.h Command::layerCount), its size, the
        // second for the fifth layer and those after it: `scene` is drawn again there, over the components under each
        // (plan.h Covering).
        ID3D11ShaderResourceView *cover[animelogon::pluginipc::kCovers] = {};
        // A scene in pieces (plan::Wallpaper::Divided): `scene` is what lies under the lowest, and these are the
        // pieces of the same moment, one for each of the wallpaper's layers, with the part of `scene` each reaches.
        struct Piece {
            ID3D11ShaderResourceView *view = nullptr;
            RECT reach{};
        };
        std::vector<Piece> pieces;
        // How far the components under those are shown while the still is not there in pieces, or without its
        // cover: not at all until the live scene has taken its place, unless it never does, when they lie over it.
        float covered = 1.0f;
    };
    // One picture per target. `dim` fades the picture to black, over the darkening of the
    // target's own brightness; `opacity` fades the window.
    bool Render(const std::vector<Picture> &pictures, float dim, float opacity);
    // Another picture takes the place of one that is up, the windows staying as they are. Hold keeps what
    // the targets `which` names show now, components and all, drawn from `pictures`; from then on it lies
    // over whatever is drawn for them, as far as Cover says (1, until it is called, hides what is under it;
    // at 0 it is let go of). False when it could not be kept: the new picture is then simply there.
    bool Hold(const std::vector<size_t> &which, const std::vector<Picture> &pictures);
    void Cover(float shows);
    bool Covered() const { return !before_.empty(); }
    // The targets from now on, on the windows there are: as many, and lying where they did.
    // Their components are those SetComponents gives next.
    // What Render draws, without windows, for tools and tests: UseDevice in CreateDevice's place and
    // SetTargets in CreateWindows's, then Draw one target as its window would show it into `to`, a
    // B8G8R8A8 render target as large as its display.
    bool UseDevice(ID3D11Device *device);
    void SetTargets(const std::vector<Target> &targets);
    bool Draw(size_t target, const Picture &picture, float dim, ID3D11Texture2D *to);
    // What an HDR display's window shows: the picture Draw draws, drawn into a composition of half floats as
    // large as `width` x `height` (`to`'s size when 0), then turned into scRGB at an SDR white of `sdrWhite`
    // nits (displaylight.h ToScRgb) into `to`, an R16G16B16A16_FLOAT render target, with its first pixel at `at`.
    bool DrawLit(size_t target, const Picture &picture, float dim, float sdrWhite, ID3D11Texture2D *to, POINT at = {},
                 UINT width = 0, UINT height = 0);
    // How target `i`'s display shows light, as the windows were last made for it: SDR for a target without a
    // window. For what draws brighter sources onto it (displaylight.h TargetOf).
    displaylight::Light LightOf(size_t target) const;
    void DrawVideo(const VideoPlayer::Frame &frame, int width, int height, animelogon::Scaling fit, ID3D11Texture2D *output);

private:
    struct Window {
        HWND hwnd = nullptr;
        size_t shows = 0;  // the index of the target it shows, in targets_
        UINT width = 0, height = 0;
        // Its own swap chain, or when spanning (layout::Wall) the one all the windows share, which
        // its visual shows moved by `at` and clipped to its display's part.
        Microsoft::WRL::ComPtr<IDXGISwapChain1> swapChain;
        // Spanning: the display's picture, drawn here as it would be into a chain of its own, then
        // copied into the shared chain at `at`, where its display lies in the box around them all.
        Microsoft::WRL::ComPtr<ID3D11Texture2D> own;
        POINT at{};
        Microsoft::WRL::ComPtr<IDCompositionTarget> target;
        Microsoft::WRL::ComPtr<IDCompositionVisual> visual;
        Microsoft::WRL::ComPtr<IDCompositionEffectGroup> effect;
        // Its display is in HDR: its chain is of half floats in scRGB, drawn into through DrawLit at `sdrWhite`.
        bool hdr = false;
        float sdrWhite = displaylight::kScRgbNits;
    };
    // A picture on the device, ready to sample.
    struct Texture {
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> view;
        int width = 0, height = 0;
        RECT part{};  // layers by themselves: the part of them it holds
    };
    struct ImageJob;
    struct ImageEntry {
        std::wstring path;
        FILETIME written{};
        uint64_t bytes = 0;
        Texture texture;
        std::shared_ptr<ImageJob> job;  // while it is being read
        float gain = 1.0f, offset = 0.0f;  // the light it was read in
        bool given = false;                // not what is in its file (GiveImage)
        std::wstring why;               // why it failed
    };
    // The steps a target's stack is drawn in: some instances, then the layer whose shape `shape` is, which
    // is none in the last step (animelogon/layers.h). Worked out again until `settled`: every shape is
    // ready or has failed. A scene in pieces, and a plugin's picture with layers, has a step for each, with the
    // instances under it, and the last.
    struct Step {
        std::vector<size_t> instances;
        std::wstring shape;
    };
    struct Stack {
        std::vector<size_t> places;  // SetComponents'
        std::vector<Step> steps;
        bool settled = false;
    };

    bool CreateShaders();
    // The swap chains of the windows there are, for their displays' light (lights_): one for them all when they span
    // and are of one kind, else one each; set in the windows' visuals. False when one cannot be made.
    bool MakeChains(bool again);
    // Asks Windows again, at most once a second, how the displays show light: a display switched into or out of HDR
    // has its chain made again, a new SDR white is taken by the next frame.
    void Relight();
    // The last pass of an HDR display, made the first time one is drawn for.
    bool TakesLight();
    // The device is lost: `what` (null when only the device itself says so) failed with `hr`. Logged
    // once, with the removed reason.
    void Lose(const wchar_t *what, HRESULT hr);
    void Read(const std::wstring &id, const std::wstring &path, float gain, float offset, const plan::Layer *layer, bool hdr = false);
    // Target `i`'s HDR still as its display's composition holds it, when the display is drawn in HDR (or DrawLit is
    // drawing it) and the still is there; made once for each light it is shown in. Null otherwise.
    const Texture *LitStill(size_t i);
    // The pass that makes it, made the first time an HDR still is drawn.
    bool TakesPqStill();
    bool DrawPicture(size_t i, const Picture &pic, float dim, ID3D11Texture2D *back);
    // The picture Hold kept of target `i`, over the one just drawn into `back`, as far as Cover says.
    bool LayBefore(size_t i, ID3D11Texture2D *back);
    // Works out the steps target `i` is drawn in, its layers among its components.
    void Settle(size_t i);
    // The shaders that draw a layer, made the first time a theme has one.
    bool TakesShapes();
    // Those components of the primary target's that DrawPrimaryComponents draws for `under`.
    std::vector<size_t> PrimaryAt(int under);
    // Whether target `i` shows any component now.
    bool ShowsComponents(size_t i) const;
    // The built-in wallpaper for a canvas: one column, `rows` tall.
    const Texture *Gradient(int rows);
    // The texture a target's wallpaper is drawn from and how it is placed; null if not ready.
    const Texture *WallpaperTexture(const Target &target, animelogon::Scaling *fit);

    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context_;
    Microsoft::WRL::ComPtr<IDXGIDevice> dxgi_;
    Microsoft::WRL::ComPtr<IDXGIFactory2> factory_;
    Microsoft::WRL::ComPtr<IDCompositionDevice> dcomp_;
    Microsoft::WRL::ComPtr<IMFDXGIDeviceManager> manager_;
    UINT managerToken_ = 0;
    Microsoft::WRL::ComPtr<ID3D11VertexShader> vs_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> ps_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> constants_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> throughShape_, withShape_, throughCover_, cover_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> under_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> layerConstants_, ownConstants_;
    Microsoft::WRL::ComPtr<ID3D11BlendState> over_;  // premultiplied alpha, for what goes over the components
    Microsoft::WRL::ComPtr<ID3D11BlendState> gather_;  // the same, but the alpha written is the piece's own (GpuBlur::Piece)
    Microsoft::WRL::ComPtr<ID3D11SamplerState> sampler_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> stillView_;
    UINT stillW_ = 0, stillH_ = 0;
    FILETIME stillStamp_{};
    std::map<std::wstring, ImageEntry> images_;  // by wallpaper id
    std::map<int, Texture> gradients_;           // by rows

    std::vector<Target> targets_;
    std::vector<displaylight::Light> lights_;  // by target, as the windows' chains were made for them
    displaylight::Survey survey_;              // what lights_ was read with
    ULONGLONG lightsSeen_ = 0;                 // when Relight last looked
    bool wall_ = false;                        // the windows share one swap chain
    Microsoft::WRL::ComPtr<ID3D11PixelShader> light_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> lightConstants_;
    bool lightFailed_ = false;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> pqStill_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> pqConstants_;
    bool pqFailed_ = false;
    // HDR stills as compositions hold them, by the still's file, the SDR white and the peak they were made for, with
    // the texture of codes they were made from.
    struct Lit {
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> from;
        Texture texture;
    };
    std::map<std::tuple<std::wstring, float, float>, Lit> lit_;
    std::set<std::wstring> hdrFailed_;  // the HDR stills that could not be read, logged once
    float litWhite_ = 0.0f;             // while DrawLit draws: the SDR white it draws at (HDR stills and videos)
    // How a scene with highlights was last brought onto each display, by target: said in the log when it changes.
    std::map<size_t, std::wstring> sceneLit_;
    bool hdrSeen_ = false;              // a display was in HDR when the displays were last looked at
    // The compositions HDR displays are drawn into before their last pass, by size.
    struct Composition {
        Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> view;
    };
    std::map<std::pair<UINT, UINT>, Composition> compositions_;
    std::vector<Window> windows_;
    std::vector<Window> retired_;  // the windows of the layout before, until RetireOld
    bool visible_ = false;
    float opacity_ = -1.0f;
    std::map<size_t, Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>> before_;  // the pictures Hold kept, by target
    float beforeShows_ = 1.0f;                                                   // how much of them still shows
    bool lost_ = false;
    HRESULT removed_ = S_OK;
    ComponentLayer *components_ = nullptr;
    std::vector<std::vector<size_t>> componentsPerTarget_;
    std::vector<Stack> stacks_;  // by target
    bool shapesFailed_ = false;  // the shaders for layers cannot be made
    bool componentsFailed_ = false;
    float componentOpacity_ = 1.0f;
    // The themes' wallpaper blur; none if its shaders could not be made, and then the wallpaper
    // is drawn sharp.
    std::unique_ptr<GpuBlur> blur_;
    // The cover of a plugin's layers, blurred as the wallpaper is; made for one.
    std::unique_ptr<GpuBlur> coverBlur_[animelogon::pluginipc::kCovers];
    bool blurFailed_ = false;
    float leaveScale_ = 1.0f, leaveRise_ = 0.0f, leaveScaleSaid_ = 1.0f, leaveRiseSaid_ = 0.0f;
};
