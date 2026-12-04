// scene.exe's drawing: a stored scene's node tree, composited on the graphics card. Runs only in the
// sandboxed renderer process; the parent never parses a scene's content files.
#pragma once
#include <d3d11.h>
#include <memory>
#include <string_view>
#include "animelogon/scenehost.h"
#include "contract.h"
namespace animelogon::scene {

class Renderer {
public:
    Renderer();
    ~Renderer();
    // `files` are a stored scene's library files. Its textures are kept within `videoMemory` MB by
    // leaving out the largest ones' finest mipmap levels; 0 chooses a limit from the graphics card.
    bool Open(ID3D11Device *device, const Files &files, int width, int height, int videoMemory, std::wstring *why);
    // Draws the scene at `inputs` into `output` (width x height), working at `scale` of that
    // resolution. `video` holds the newest video frame, or is null before the first one.
    // `milliseconds` gets how long a frame takes. With `wait` it is this frame, waited for until the
    // graphics card has finished it; without, drawing never waits for the card, and it is the larger
    // of this frame's CPU time and the card's time for the newest earlier frame it has finished.
    // A card that gives no timestamps, or whose clock changed while it drew, never fails a frame:
    // it is measured by when its work finished, or by the CPU's time.
    bool Draw(const Inputs &inputs, ID3D11Texture2D *video, ID3D11Texture2D *output, float scale, float *milliseconds, std::wstring *why,
              bool wait = false);
    // The user's quality (settings.h): how coarse the resolution of blurs, glows and rays may be.
    void SetQuality(RenderQuality quality);
    // The user's particle density, 10..100 percent of what each emitter would give off.
    void SetParticles(int percent);
    // How long the trial plays to see the scene's motion.
    float TrialSeconds() const;
    uint64_t TextureBytes() const;
    uint32_t ReducedLevels() const;
private:
    struct State;
    std::unique_ptr<State> s_;
};

// Turns a package's files (scene.xml, pictures, Lottie files, shader sources, and poster.bmp for a
// video's first frame) into the library's: textures, checked Lottie files, shader sources with their
// compiled forms, and scene.xml naming them. Pictures keep no more than a 4K screen, or this PC's
// largest (screenWidth x screenHeight) when it is larger, can show of them.
bool Import(ID3D11Device *device, const Files &package, Files *library, std::wstring *why, int screenWidth = 0, int screenHeight = 0);
}  // namespace animelogon::scene
