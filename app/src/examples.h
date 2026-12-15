// The examples installed with the program: scenes made of landscape photographs, each offered on the Editor's home
// page and opened as a new project of the person's own.
//
// They are in examples\ beside the program (res/examples in the repository), each a scene's package folder and a small
// picture of it for the page:
//   <id>\scene.xml   the scene, its author the photographer
//   <id>\...         the pictures and masks scene.xml names
//   <id>.jpg         the small picture
// Its name, and those of its layers and effects, are strings of the program, so that they are in the window's
// language: example.<id>, and example.<id>.<the layer's or effect's id>.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "animelogon/image.h"

#include "sceneedit.h"

namespace app::examples {

// examples\ beside the program.
std::wstring Dir();

struct Example {
    std::wstring id;            // its folder
    std::wstring photographer;  // whose photograph it is made of
};
// Those in `dir` that can be offered, in the order they are offered in: the ones this program has names for whose scene
// reads and whose files are all there. One that is not all there is named in the log.
std::vector<Example> Installed(const std::wstring &dir);

// An example's name in the window's language; empty for an id this program does not know.
std::wstring Name(const std::wstring &id);
// The small picture of one, a JPEG; empty when there is none.
std::vector<uint8_t> Card(const std::wstring &dir, const std::wstring &id);

struct Made {
    animelogon::image::Picture picture;  // the lowest picture: the project's picture wallpaper
    sceneedit::Result scene;
};
// The scene of an example, for a project called `name`: its pictures and masks read and kept by `keep`. False, with a
// sentence for the person in `why` and the reason in the log, when anything of it is missing or does not read, or
// when its pixels could not be kept.
bool Make(const std::wstring &dir, const std::wstring &id, const std::wstring &name, const sceneedit::Keep &keep, Made *out, std::wstring *why);

}  // namespace app::examples
