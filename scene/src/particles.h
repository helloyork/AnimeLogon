// A scene's particles, drawn on the graphics card. Every particle's place, size and colour at a
// moment come from a closed formula of the time, its number and the emitter's seed, so any moment
// can be drawn directly and nothing depends on the frame rate. Runs only in the sandboxed renderer.
#pragma once
#include <d3d11.h>
#include <memory>
#include <string>
#include <vector>
#include "animelogon/scenegraph.h"

namespace animelogon::scene {

// A picture particles wear: a texture and the part of it in use, and the part of the picture's
// box that part covers (x, y, width, height as fractions), less than all of it for a picture whose
// transparent margins were cut away.
struct ParticlePicture {
    ID3D11ShaderResourceView *view = nullptr;
    float u = 1, v = 1;
    bool premultiplied = true;
    float crop[4]{0, 0, 1, 1};
};

// Where one emitter's particles land: its box (boxWidth x boxHeight in its units) carried onto a
// target's pixels by an affine map, through a blend state, the node's opacity and its mask.
struct ParticleTarget {
    ID3D11RenderTargetView *target = nullptr;
    int width = 0, height = 0;
    double a = 1, b = 0, c = 0, d = 1, e = 0, f = 0;  // x' = a x + c y + e, y' = b x + d y + f
    double boxWidth = 0, boxHeight = 0;
    ID3D11BlendState *blend = nullptr;
    // The piece of the scene it is in, drawn into along with the target (scenepieces.h), or null; `landing` is
    // the blend by its number in scenegraph::Blend, which that needs.
    ID3D11RenderTargetView *light = nullptr;
    int landing = 0;
    float opacity = 1;
    ID3D11ShaderResourceView *mask = nullptr;
    float maskU = 1, maskV = 1;
    // Whether the box's left and right sides, and its top and bottom, are out of sight (particles.hlsl).
    bool across = false, down = false;
    // The mask particles are born on with emit="mask", over the box as a node's mask is, or null; and a number that
    // changes whenever its pixels do, while the scene is being made.
    ID3D11ShaderResourceView *emitMask = nullptr;
    float emitU = 1, emitV = 1;
    uint32_t emitEdition = 0;
};
// The pictures an emitter's particles wear: each particle one of them, by its number; a picture is one frame, a frame
// sequence several.
using ParticleSources = std::vector<std::vector<ParticlePicture>>;

class ParticleDrawer {
public:
    ParticleDrawer();
    ~ParticleDrawer();
    bool Open(ID3D11Device *device, std::wstring *why);
    // Draws emitter `p` as it is at `time`. `sources` are its pictures, in the order the emitter names them, or none
    // for a soft dot or streak; `density` (0..1) scales how many particles are born.
    void Draw(const scenegraph::Placed &p, const ParticleSources &sources, const ParticleTarget &target, double time, double density);
private:
    struct State;
    std::unique_ptr<State> s_;
};

}  // namespace animelogon::scene
