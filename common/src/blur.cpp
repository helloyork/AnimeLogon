#include "animelogon/blur.h"

#include <algorithm>
#include <cmath>
#include <vector>

#include "paint_internal.h"

namespace animelogon::blur {
namespace {

// Two Gaussian passes over the cells, of N numbers each, along the rows and then the columns, edges held. Whole rows are
// added up at a time, so that the compiler takes several numbers at once and the columns are not read one by one.
template <int N>
void Gaussian(std::vector<float> &cells, int gw, int gh, float sigma, int threads) {
    const int radius = (int)std::ceil(3.0f * sigma);
    std::vector<float> kernel((size_t)(2 * radius + 1));
    float total = 0.0f;
    for (int k = -radius; k <= radius; ++k) total += kernel[(size_t)(k + radius)] = std::exp(-0.5f * (float)(k * k) / (sigma * sigma));
    for (float &k : kernel) k /= total;
    std::vector<float> across(cells.size());
    const size_t row = (size_t)gw * N;
    const auto add = [row](float *to, const float *from, float weight) {
        for (size_t i = 0; i < row; ++i) to[i] += from[i] * weight;
    };
    paint::Share(threads, gh, 32, [&](int top, int bottom) {
        std::vector<float> held(row + (size_t)radius * 2 * N);
        for (int y = top; y < bottom; ++y) {
            const float *from = &cells[y * row];
            float *to = held.data();
            for (int x = -radius; x < gw + radius; ++x, to += N) std::copy_n(from + (size_t)std::clamp(x, 0, gw - 1) * N, N, to);
            for (size_t k = 0; k < kernel.size(); ++k) add(&across[y * row], &held[k * N], kernel[k]);
        }
    });
    std::fill(cells.begin(), cells.end(), 0.0f);
    paint::Share(threads, gh, 32, [&](int top, int bottom) {
        for (int y = top; y < bottom; ++y)
            for (int k = -radius; k <= radius; ++k) add(&cells[y * row], &across[(size_t)std::clamp(y + k, 0, gh - 1) * row], kernel[(size_t)(k + radius)]);
    });
}

// To the nearest, halves up.
inline uint8_t Rounded(float v) {
    const int whole = (int)v;
    return (uint8_t)std::min(255, whole + (v - (float)whole >= 0.5f ? 1 : 0));
}

template <int N>
void Blur(uint8_t *pixels, int width, int height, int stride, float sigma, int threads) {
    const int f = Factor(sigma);
    const int gw = (width + f - 1) / f, gh = (height + f - 1) / f;

    // Down.
    std::vector<float> cells((size_t)gw * gh * N, 0.0f);
    paint::Share(threads, gh, 32, [&](int top, int bottom) {
        for (int gy = top; gy < bottom; ++gy) {
            float *line = &cells[(size_t)gy * gw * N];
            const int rows = std::min(f, height - gy * f);
            for (int y = gy * f; y < gy * f + rows; ++y) {
                const uint8_t *from = pixels + (size_t)y * width * stride;
                for (int gx = 0; gx < gw; ++gx)
                    for (int x = gx * f, end = std::min(width, x + f); x < end; ++x)
                        for (int c = 0; c < N; ++c) line[gx * N + c] += from[(size_t)x * stride + c];
            }
            for (int gx = 0; f > 1 && gx < gw; ++gx) {
                const float n = (float)(rows * std::min(f, width - gx * f));
                for (int c = 0; c < N; ++c) line[gx * N + c] /= n;
            }
        }
    });

    // Across.
    Gaussian<N>(cells, gw, gh, sigma / (float)f, threads);

    // Up. Cells of one pixel are the pixels.
    paint::Share(threads, height, 32, [&](int from, int to) {
        for (int y = from; y < to; ++y) {
            uint8_t *row = pixels + (size_t)y * width * stride;
            if (f == 1) {
                const float *line = &cells[(size_t)y * gw * N];
                for (int x = 0; x < width; ++x)
                    for (int c = 0; c < N; ++c) row[(size_t)x * stride + c] = Rounded(line[(size_t)x * N + c]);
                continue;
            }
            const float fy = std::clamp(((float)y + 0.5f) / (float)f - 0.5f, 0.0f, (float)(gh - 1));
            const int y0 = (int)fy, y1 = std::min(y0 + 1, gh - 1);
            const float ty = fy - (float)y0, *const upper = &cells[(size_t)y0 * gw * N], *const lower = &cells[(size_t)y1 * gw * N];
            for (int x = 0; x < width; ++x) {
                const float fx = std::clamp(((float)x + 0.5f) / (float)f - 0.5f, 0.0f, (float)(gw - 1));
                const int x0 = (int)fx, x1 = std::min(x0 + 1, gw - 1);
                const float tx = fx - (float)x0;
                for (int c = 0; c < N; ++c) {
                    const float a = upper[x0 * N + c], b = upper[x1 * N + c], p = lower[x0 * N + c], q = lower[x1 * N + c];
                    const float over = a + (b - a) * tx, under = p + (q - p) * tx;
                    row[(size_t)x * stride + c] = Rounded(over + (under - over) * ty);
                }
            }
        }
    });
}

}  // namespace

int Factor(float sigma) {
    int f = 1;
    while ((float)(f * 2) <= sigma / 2.0f && f < 1024) f *= 2;
    return f;
}

Margins Reach(const Box &wall, const Box &display, float sigma) {
    Margins m;
    if (!(sigma > 0.0f)) return m;
    const int f = Factor(sigma);
    // The Gaussian's cells on each side, and one more for the bilinear step between cell centres.
    const int cells = (int)std::ceil(3.0f * sigma / (float)f) + 1;
    const int reach = cells * f;
    m.left = std::clamp(display.left - wall.left, 0, reach);
    m.top = std::clamp(display.top - wall.top, 0, reach);
    m.right = std::clamp(wall.right - display.right, 0, reach);
    m.bottom = std::clamp(wall.bottom - display.bottom, 0, reach);
    return m;
}

void Apply(uint8_t *pixels, int width, int height, int stride, float sigma, int threads, bool fourth) {
    if (!(sigma > 0.0f) || width <= 0 || height <= 0 || (stride != 3 && stride != 4)) return;
    if (fourth && stride == 4) Blur<4>(pixels, width, height, stride, sigma, threads);
    else Blur<3>(pixels, width, height, stride, sigma, threads);
}

}  // namespace animelogon::blur
