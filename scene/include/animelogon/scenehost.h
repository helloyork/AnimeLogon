#pragma once
#include <d3d11.h>
#include <memory>
#include <functional>
#include <wrl/client.h>
#include "animelogon/lottiebake.h"
#include "animelogon/scenegraph.h"
#include "animelogon/scenepieces.h"
#include "animelogon/scenestage.h"
#include "animelogon/settings.h"

namespace animelogon::scene {
namespace ipc { struct Status; struct UpdateSection; }
using scenegraph::File;
using scenegraph::Files;
struct Inputs {
    LONG sequence = 0;
    LONG videoSequence = 0;
    scenegraph::Inputs data;
    scenegraph::Values values;
    // How the theme has the scene lie on the display: the frame is the display's picture, its bars too.
    scenegraph::Framing framing;
    // The scene in pieces (scenepieces.h): the id of the node, in no group, each begins with, from the bottom.
    // At most as many as the renderer was started with room for; none for the whole scene in one picture.
    std::vector<std::wstring> pieces;
};
// Where the automatic quality starts: what the import trial measured.
struct Tier {
    bool calibrated = false;
    int fps = 60;  // 60: as the cap allows; 30; 0: the still picture
    float scale = 1;
};
// How a renderer is started.
struct Options {
    // Importing turns a package's files into the library's (textures, checked Lottie files,
    // compiled shaders), then measures the trial; otherwise the files are the library's.
    bool importing = false;
    // A scene being made: no files, but the updates Live (scenelive.h) sends while it is drawn.
    bool live = false;
    Tier tier;
    Inputs initial;
    RenderQuality quality = RenderQuality::Auto;
    int videoMemory = 0;  // MB; 0 is chosen from the graphics card
    int particles = kParticlesMax;
    // The most pieces the scene is ever asked for in (Inputs::pieces): at most PiecesFor the canvas.
    size_t room = 0;
    // scene.exe is made on a thread of its own (making.h), and Host::Arrive says when it is there: for a
    // parent that must not wait.
    bool aside = false;
    // A scene with highlights (scenegraph.h Brightest above 1), for a parent that shows them itself: its frames and
    // pieces come in half floats, its light past SDR white and all, and this says how far that goes, times SDR white.
    // TakeSketch and Bitmap still give bytes, brought within SDR white. 0: eight bits, a scene with highlights
    // brought within SDR white by scene.exe, as every other parent has them.
    double light = 0;
};
// The most memory (commit) a renderer drawing a canvas this large in `room` pieces may hold before its sandbox refuses it
// any more (host.cpp says what makes it up). `measures`: it times a trial of its own first (Tier::calibrated false).
// `halfFloats`: its frames are (Options::light).
uint64_t RendererMemoryLimit(int width, int height, size_t room, bool measures, bool importing, bool halfFloats = false);
class Host {
public:
    Host();
    ~Host();
    Host(const Host &) = delete;
    Host &operator=(const Host &) = delete;
    // With Options::aside, true means only that scene.exe is being made: until it has arrived it draws
    // nothing and has not failed.
    bool Start(ID3D11Device *device, const Files &files, int width, int height, const Options &options, std::wstring *why);
    // Nonblocking. A scene.exe made aside does not run until this has said once that it is here.
    enum class Arrival { Waiting, Here, Failed };
    Arrival Arrive(std::wstring *why);
    // One still being made is left to a thread, which waits for it and ends it.
    void Stop();
    // `fps` is the frame rate cap for now (settings.h FrameRateNow, with `display` made the
    // display's own rate).
    LONG SetRunning(bool running, const Inputs &inputs, float fps = 60, bool redraw = false);
    LONG FrameSequence() const;
    // One frame on the side, of the scene at `inputs`, for whoever keeps a still of it: drawn between two of the frames
    // it is asked for, or while it rests, and never shown by View(), which keeps the frame before it. Until it is drawn
    // SetRunning changes nothing, so a scene that is running loses a frame or two to it. False when the scene is not
    // Ready or one is being drawn already.
    bool Sketch(const Inputs &inputs);
    // Nonblocking, after Poll: its parts, the frame first and then its pieces, each the size of the scene, B G R A, once
    // they have all come. A call takes no more of them than a frame of the display has time for. None: nothing was asked
    // for, or it was let go of.
    enum class Sketched { None, Waiting, Here };
    Sketched TakeSketch(std::vector<std::vector<uint8_t>> *parts);
    void DropSketch();
    // Nonblocking. Copies completed frames to a texture that the child cannot access.
    bool Poll();
    bool Ready() const;
    bool Failed(std::wstring *why) const;
    ID3D11ShaderResourceView *View() const;
    // The pieces that belong over View()'s frame, the lowest first, each as large as the frame: always those
    // of the same moment. `reach` gets the part of it outside which the piece is nothing.
    size_t Pieces() const;
    ID3D11ShaderResourceView *Piece(size_t i, RECT *reach = nullptr) const;
    int width() const;
    int height() const;
    // Import results and the frame at the initial inputs, after Ready().
    bool Normalized(Files *files, std::wstring *why) const;
    // `part` 0 is the frame, 1 its lowest piece, whose fourth byte is its cover.
    std::vector<uint8_t> Bitmap(std::wstring *why, size_t part = 0) const;
    float Milliseconds() const;
    bool Profile(Tier *tier) const;
    uint64_t TextureBytes() const;
    // Runs trusted conversion/copy while holding the input texture's keyed mutex.
    bool UpdateVideo(const std::function<void(ID3D11Texture2D *)> &draw);
    DWORD ProcessId() const;
    // The most memory (commit) the renderer has held at once so far, and the most its sandbox lets it hold.
    unsigned long long PeakMemory() const;
    unsigned long long MemoryLimit() const;
    // For Live: where a live scene's updates are written, what the renderer says of them (none of it
    // to be trusted), and the update the frame Poll took was drawn after.
    ipc::UpdateSection *Updates() const;
    const ipc::Status *Said() const;
    LONG ShownUpdate() const;
private:
    struct State;
    std::unique_ptr<State> s_;
    // Starts the renderer as Start does, for frames rather than a scene.
    friend bool BakeLottie(const std::vector<uint8_t> &json, int side, LottieFrames *out, std::wstring *why);
};
// Reads an installed (or imported) scene's library files: scene.xml and what LibraryFiles names,
// but not the video, which the parent decodes and hands over frame by frame.
bool LoadFiles(const std::wstring &directory, bool trusted, Files *files, scenegraph::Document *document, std::wstring *why);
// Adds the pictures the user chose for the scene's <image> settings (scenegraph::ChosenName), read
// from the library's picture wallpapers. A choice that is no picture wallpaper there is left out, so
// the scene shows its default.
void AddChosenPictures(const scenegraph::Document &document, const scenegraph::Values &values, Files *files);
// An installed scene as a theme sets it: LoadFiles (trusted), with `values` made the scene's defaults
// (scenegraph::Bake) and the pictures chosen for its <image> settings added, so that a renderer needs
// nothing else to draw it so. `document` is the scene as stored, without the values.
bool LoadWithValues(const std::wstring &directory, const scenegraph::Values &values, Files *files,
                    scenegraph::Document *document, std::wstring *why);
bool Device(Microsoft::WRL::ComPtr<ID3D11Device> *device, std::wstring *why);
// A format 2 component's Lottie animation drawn into frames (lottiebake.h DrawLottie), its longer
// side at most `side` pixels, in the isolated renderer: the same AppContainer, private desktop and
// job as a scene, but no graphics card. Waits for it, at most kBakeSeconds.
constexpr DWORD kBakeSeconds = 120;
bool BakeLottie(const std::vector<uint8_t> &json, int side, LottieFrames *out, std::wstring *why);
// Reads what the renderer handed back (DrawLottieFiles), trusting none of it: the frames must be
// canonical bitmaps of one size within alc::kMaxImageSide, numbered from 0 without a gap, at most
// alc::kMaxFrames; their times and parts must read as the elevated helper reads them.
bool ReadLottieFiles(const Files &files, LottieFrames *out, std::wstring *why);
}  // namespace animelogon::scene
namespace animelogon::data { struct Snapshot; }
namespace animelogon::scene {
// Fills the clock, date, battery and media parts of `inputs` from the local time and a data
// snapshot; `now` is UTC FILETIME ticks, for the media position.
void SetData(scenegraph::Inputs *inputs, const data::Snapshot &snapshot, uint64_t now);
}  // namespace animelogon::scene
