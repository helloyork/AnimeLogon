// What scene.exe's two loops share: main.cpp's, which plays a scene from its files, and the live
// one, which draws a scene while it is being made (scenelive.h).
#pragma once
#include <d3d11.h>
#include <functional>
#include <string>
#include "animelogon/scenehost.h"
#include "protocol.h"
#include "liveupdates.h"

namespace animelogon::scene {

// The system timer at a millisecond while frames are drawn.
class FrameClock {
public:
    void Active(bool active);
    ~FrameClock() { Active(false); }

private:
    bool active_ = false;
};

// The inputs the parent gave last, every value held to its range. False, with `*inputs` as it was,
// when the parent was writing them each of the few times they were looked at.
bool ReadInputs(const ipc::Command &command, Inputs *inputs);

// Draws a live scene until it is told to stop: takes the updates as they come (liveupdates.h), and draws
// when one or the inputs changed something. A document it refuses leaves the picture as it was;
// `fail` ends the process saying why when the updates themselves cannot be followed. Its return
// value is the process's.
int DrawLive(const ipc::Command &command, ipc::Status *status, const ipc::UpdateSection *updates, ID3D11Device *device,
             ID3D11Texture2D *output, const std::function<int(const std::wstring &, HRESULT)> &fail);

}  // namespace animelogon::scene
