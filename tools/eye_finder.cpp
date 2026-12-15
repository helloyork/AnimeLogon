// The Editor's eye finder (app/src/eyefinder.h) on a picture file, for measuring it against lines placed by hand:
//
// eye_finder <picture> <x0,y0,x1,y1> [<x0,y0,x1,y1> ...]
//     For each box, in pixels of the picture, prints what was found as JSON: a list for every box, of the eyes in it,
//     each {"upper": [...], "lash": [...], "lower": [...]}, each line its left corner, its points and its right corner
//     as [x, y] in pixels (0 the middle of the first).
#include <windows.h>

#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "animelogon/image.h"
#include "animelogon/scenedraft.h"

#include "eyefinder.h"

using namespace animelogon;

int wmain(int argc, wchar_t **argv) {
    if (argc < 3) {
        std::fprintf(stderr, "eye_finder <picture> <x0,y0,x1,y1> ...\n");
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
    const double W = picture.width, H = picture.height;
    std::printf("[");
    for (int i = 2; i < argc; ++i) {
        double b[4] = {};
        if (swscanf_s(argv[i], L"%lf,%lf,%lf,%lf", &b[0], &b[1], &b[2], &b[3]) != 4) return 2;
        const auto eyes = app::eyefinder::Find(picture, {b[0] / W, b[1] / H, b[2] / W, b[3] / H});
        std::printf("%s[", i > 2 ? "," : "");
        for (size_t e = 0; e < eyes.size(); ++e) {
            const auto &eye = eyes[e];
            std::printf("%s{", e ? "," : "");
            const char *names[] = {"upper", "lash", "lower"};
            const std::array<app::project::Eye::Point, app::project::Eye::kPoints> *lines[] = {&eye.upper, &eye.lash, &eye.lower};
            for (int l = 0; l < 3; ++l) {
                std::printf("%s\"%s\":[[%.2f,%.2f]", l ? "," : "", names[l], eye.corners[0].x * W - 0.5, eye.corners[0].y * H - 0.5);
                for (const auto &p : *lines[l]) std::printf(",[%.2f,%.2f]", p.x * W - 0.5, p.y * H - 0.5);
                std::printf(",[%.2f,%.2f]]", eye.corners[1].x * W - 0.5, eye.corners[1].y * H - 0.5);
            }
            std::printf("}");
        }
        std::printf("]");
    }
    std::printf("]\n");
    return 0;
}
