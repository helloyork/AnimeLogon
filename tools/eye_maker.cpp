// The Editor's closing eyes (app/src/eyemaker.h) made of a picture file, for looking at them and timing them:
//
// eye_maker <picture> <lines.txt> <folder> [closed=0.75] [thickness=0.7] [curve=0] [strands=1]
//     `lines.txt` has a line for each eye, 22 numbers in pixels of the picture: its left and its right corner, then three
//     points of the upper lid's line, of the lashes' bottom edge and of the lower lid's line, each x y.
//     Writes eye.bgra, skin.bgra and lashes.bgra (four bytes a pixel, the colour not weighted by the alpha), skin.rig and
//     lashes.rig into the folder, and prints where in the picture they lie as "left top right bottom", which is their size.
#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <cwchar>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string>
#include <vector>

#include "animelogon/image.h"
#include "animelogon/rig.h"
#include "animelogon/scenedraft.h"

#include "eyemaker.h"

using namespace animelogon;

namespace {

bool Save(const std::wstring &path, const std::vector<uint8_t> &bytes) {
    std::ofstream out(path, std::ios::binary);
    out.write((const char *)bytes.data(), (std::streamsize)bytes.size());
    return out.good();
}

}  // namespace

int wmain(int argc, wchar_t **argv) {
    if (argc < 4) {
        std::fprintf(stderr, "eye_maker <picture> <lines.txt> <folder> [closed=] [thickness=] [curve=] [strands=]\n");
        return 2;
    }
    std::ifstream in(argv[1], std::ios::binary);
    const std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    image::Picture decoded;
    std::wstring why;
    if (bytes.empty() || image::DecodeImage(bytes.data(), bytes.size(), scenedraft::kMaxSide, &decoded, &why) != image::Status::Ok) {
        std::fwprintf(stderr, L"cannot read %s: %s\n", argv[1], why.c_str());
        return 1;
    }
    // Colour as a project keeps it: not weighted by the alpha.
    scenedraft::Pixels picture{scenedraft::Format::Color, decoded.width, decoded.height, decoded.bgra};
    for (size_t i = 0; i < picture.bytes.size(); i += 4)
        if (const int a = picture.bytes[i + 3]; a > 0 && a < 255)
            for (int c = 0; c < 3; ++c) picture.bytes[i + c] = (uint8_t)std::min(255, (picture.bytes[i + c] * 255 + a / 2) / a);

    std::vector<app::project::Eye> eyes;
    std::ifstream lines(argv[2]);
    for (std::string line; std::getline(lines, line);) {
        std::istringstream numbers(line);
        app::project::Eye eye;
        app::project::Eye::Point *points[11] = {&eye.corners[0], &eye.corners[1]};
        for (int i = 0; i < 3; ++i) points[2 + i] = &eye.upper[i], points[5 + i] = &eye.lash[i], points[8 + i] = &eye.lower[i];
        bool whole = true;
        for (app::project::Eye::Point *p : points) {
            whole = whole && (numbers >> p->x >> p->y);
            p->x /= picture.width, p->y /= picture.height;
        }
        if (whole) eyes.push_back(eye);
    }
    app::project::EyeStyle style;
    for (int i = 4; i < argc; ++i) {
        const std::wstring arg = argv[i];
        const size_t eq = arg.find(L'=');
        if (eq == std::wstring::npos) return 2;
        const double value = wcstod(arg.c_str() + eq + 1, nullptr);
        const std::wstring name = arg.substr(0, eq);
        if (name == L"closed") style.closed = value;
        else if (name == L"thickness") style.thickness = value;
        else if (name == L"curve") style.curve = value;
        else if (name == L"strands") style.strands = value != 0;
        else return 2;
    }
    app::eyemaker::Made made;
    const ULONGLONG began = GetTickCount64();
    if (!app::eyemaker::Make(picture, eyes, style, &made, &why)) {
        std::fwprintf(stderr, L"refused: %s\n", why.c_str());
        return 1;
    }
    std::fprintf(stderr, "%llu ms\n", GetTickCount64() - began);
    const std::wstring folder = std::wstring(argv[3]) + L"\\";
    if (!Save(folder + L"eye.bgra", made.eye.bytes) || !Save(folder + L"skin.bgra", made.skin.bytes) || !Save(folder + L"lashes.bgra", made.lashes.bytes) ||
        !Save(folder + L"skin.rig", rig::Write(made.skinRig)) || !Save(folder + L"lashes.rig", rig::Write(made.lashesRig))) {
        std::fwprintf(stderr, L"cannot write into %s\n", argv[3]);
        return 1;
    }
    std::printf("%ld %ld %ld %ld\n", made.area.left, made.area.top, made.area.right, made.area.bottom);
    return 0;
}
