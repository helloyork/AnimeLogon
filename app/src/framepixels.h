// Frames as the page's canvases take them: rows of straight R G B A one after another, in memory shared with the
// page (host.cpp SharedFrame). A frame of a lock-screen preview is some fifteen megabytes, with its pieces several
// times that, up to sixty times a second; so this is done on threads of their own, off what they are given, and
// passes over what is empty or opaque several bytes at a time.
#pragma once

#include <windows.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "animelogon/pluginpreview.h"
#include "animelogon/scenepieces.h"

#include "parts.h"
#include "wall.h"

namespace app {

// The `box` of a picture `width` pixels wide, premultiplied B G R A, as straight R G B A at `to`, each colour as
// dark as `brightness` makes it (with ApplyBrightness's rounding). `opaque` takes every pixel as wholly opaque.
void Straight(const uint8_t *from, UINT width, const RECT &box, uint8_t *to, float brightness, bool opaque);

// A scene's piece as two pictures a page can lay over another, at `brightness`: at `over` its light as far as it
// covers, and at `light` what it gives beyond that, opaque, to be added. Whether there is any of that: `light` is
// written only then.
bool Split(const animelogon::scene::PiecePixels &piece, float brightness, uint8_t *over, uint8_t *light);

// How a frame is shown: the theme's brightness, and its blur on the displays of `wall` (none: on one), unless it
// has them already.
struct FrameLook {
    float brightness = 1.0f, blur = 0.0f;
    std::vector<Screen> wall;
    bool has = false;
    // Its characters over nothing, cut to where they are, rather than a whole picture: a plugin's sign-in screen.
    bool characters = false;
    // A plugin's picture with components between its layers: the pieces its cover gives (parts.h), the lowest first.
    std::vector<Covering> coverings;
};
// How much memory LayFrame may write for `frame`, shown so.
size_t FrameRoom(const animelogon::plugin::Layers &frame, const FrameLook &look);
// Puts `frame` at `to`: the picture, then its pieces or its front. Returns what the page is told of where each lies,
// as JSON with the memory's `token` (media.tsx SceneFrames).
std::string LayFrame(const animelogon::plugin::Layers &frame, const FrameLook &look, int token, uint8_t *to);

}  // namespace app
