// A layered Photoshop file (psdfile.h) as a new project's scene: its layers become the scene's layers and
// its groups the scene's groups, with their names, order, visibility, opacity and blend modes, so that the
// scene at rest is the picture Photoshop shows.
//
// What the scene has no way to say is drawn into pixels where it can be, and named in a note for the
// person (Made::notes): a layer clipped to the one under it is drawn into that one; masks are drawn into the
// pixels they hide; a blend mode the scene has not (it has normal, multiply, screen and add) is drawn into
// the layer under it, or, with none under it, drawn as normal; so is a group of such a mode, drawn whole
// first. Adjustment and fill layers, layer styles, vector masks and "blend if" are not drawn. Where there
// are more layers, groups in groups or pictures than a scene may have (scenegraph.h), hidden layers are left
// out first, then the deepest groups are drawn whole, then the lowest layers are drawn into the background.
//
// The background is the lowest layer when it is visible, normal, entirely opaque and covers the canvas
// (Photoshop's own "Background" is); otherwise white, which is what Photoshop shows under nothing. The
// canvas is made smaller as a picture wallpaper is (image.h), and smaller still when its pictures would
// take more memory than a project may (scenedraft::kMaxVideoBytes).
#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "animelogon/image.h"

#include "psdfile.h"
#include "sceneedit.h"

namespace app::psdproject {

// Whether the file is taken for a Photoshop document, by its extension: .psd or .psb.
bool IsPsd(const std::wstring &path);

struct Made {
    // The picture of everything the file keeps, over white; or, without one, the scene at rest: the
    // project's picture wallpaper.
    animelogon::image::Picture picture;
    sceneedit::Result scene;
    std::vector<std::wstring> notes;  // sentences for the person, in the window's language
};

// Reads the file and makes the scene, its pixels kept by `keep`. False, with a sentence for the person in
// `why`, when the file is refused or damaged, or is too much (an empty `why` when `cancel` was set).
// `progress` is told how far it has got, 0 to 1.
bool Make(const std::wstring &path, const std::wstring &name, const sceneedit::Keep &keep, const std::atomic<bool> *cancel,
          const std::function<void(double)> &progress, Made *out, std::wstring *why);
bool MakeFrom(const uint8_t *bytes, size_t size, const std::wstring &name, const sceneedit::Keep &keep, const std::atomic<bool> *cancel,
              const std::function<void(double)> &progress, Made *out, std::wstring *why);

// The size the canvas is drawn at: as a picture wallpaper is made, the longer side at most 7680 and the
// shorter at most 4320, and smaller when `bytes` (the video memory the pictures would take at full size)
// is more than a project may take.
psd::Grid GridFor(const psd::Document &d, uint64_t bytes);

}  // namespace app::psdproject
