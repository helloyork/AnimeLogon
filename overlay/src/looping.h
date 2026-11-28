// How a looping wallpaper video, and the sound that loops with it, goes back to its start.
//
// Without a crossfade a loop of L seconds simply starts again every L seconds. With one of F
// seconds, the next time round starts F seconds before the one playing has reached its end and
// fades in over it while the end fades out: each time round lasts L - F seconds (the period), and
// for the first F seconds of every time round but the first, the last F seconds of the one before
// are still under it. The video draws the two frames blended; the sound mixes the two at equal
// power, so that two unrelated passages are as loud together as either alone.
//
// Everything is measured on one clock that never wraps, from where the loop began: the picture's
// time, or the sound track's when the picture follows it (audio.h). Time round k starts at k times
// the period, so the video and its sound track, given the same period and crossfade, meet at every
// seam together.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace looping {

// The crossfade a loop `loopSeconds` long gets when `wanted` seconds are asked for: whole steps of
// `stepSeconds` (a video's frames, a sound's samples), at most a third of the loop, so that each
// time round keeps a part of its own; none when that leaves fewer than two steps.
inline double CrossfadeSeconds(double wanted, double loopSeconds, double stepSeconds) {
    if (!(wanted > 0.0) || !(loopSeconds > 0.0) || !(stepSeconds > 0.0)) return 0.0;
    const double most = loopSeconds / 3.0;
    double steps = std::floor(std::min(wanted, most) / stepSeconds + 0.5);
    if (steps * stepSeconds > most + 1e-9) steps -= 1.0;
    return steps >= 2.0 ? steps * stepSeconds : 0.0;
}

// The time round `t` falls in, of `period` seconds each, counting from 0. A time a hair before a
// seam, as rounding leaves a multiple of the period, is on it: the time round after.
inline double RoundOf(double t, double period) { return std::floor(t / period + 1e-9); }

// How much of the time round that is ending shows at `t`, when each lasts `period` seconds and the
// next fades in over its first `fade`: from 1 at the seam down to 0, linearly, as a picture
// dissolves; 0 outside an overlap, and throughout the first time round, which nothing came before.
inline double Outgoing(double t, double period, double fade) {
    if (!(fade > 0.0) || !(period > 0.0)) return 0.0;
    const double round = RoundOf(t, period);
    if (round < 1.0) return 0.0;
    const double into = std::max(0.0, t - round * period);
    // The overlap's end, like a seam, counts a hair of rounding as reached.
    return into < fade - 1e-9 ? 1.0 - into / fade : 0.0;
}

// The loop of a sound, in sample frames.
struct Sound {
    uint64_t loop = 0;  // one time round without a crossfade: the video's length, or the file's (soundloop.h)
    uint64_t fade = 0;  // the crossfade, at most a third of `loop`; 0 for a cut
    uint64_t file = 0;  // frames in the file; past them, up to `loop`, it is silent

    uint64_t period() const { return loop - fade; }
};

// Fills `out` with `frames` stereo 16-bit frames of `sound` from frame `position` on its clock.
// `read(at, count, dst)` reads `count` frames of the file from frame `at` (all within the file) and
// says whether it could. In an overlap the incoming time round is weighted by sin and the outgoing
// one by cos of the same angle, from 0 to a right angle across the crossfade.
template <class Read>
bool Fill(int16_t *out, uint64_t frames, uint64_t position, const Sound &sound, Read &&read) {
    const uint64_t period = sound.period();
    if (!period) return false;
    // A run of the file from frame `at`, silence past its end.
    auto take = [&](uint64_t at, uint64_t count, int16_t *dst) {
        const uint64_t there = at < sound.file ? std::min(count, sound.file - at) : 0;
        if (there && !read(at, there, dst)) return false;
        std::fill(dst + there * 2, dst + count * 2, (int16_t)0);
        return true;
    };
    int16_t outgoing[2048 * 2];
    for (uint64_t done = 0; done < frames;) {
        const uint64_t n = position + done;
        const uint64_t round = n / period, into = n % period;
        const bool overlap = round > 0 && into < sound.fade;
        // Up to the end of the overlap, or of the time round.
        uint64_t run = std::min(frames - done, (overlap ? sound.fade : period) - into);
        if (overlap) run = std::min<uint64_t>(run, 2048);
        int16_t *dst = out + done * 2;
        if (!take(into, run, dst)) return false;
        if (overlap) {
            if (!take(period + into, run, outgoing)) return false;
            const double quarter = 1.5707963267948966 / (double)sound.fade;
            for (uint64_t i = 0; i < run; ++i) {
                const double angle = ((double)(into + i) + 0.5) * quarter;
                const double in = std::sin(angle), off = std::cos(angle);
                for (int c = 0; c < 2; ++c) {
                    const double v = dst[i * 2 + c] * in + outgoing[i * 2 + c] * off;
                    dst[i * 2 + c] = (int16_t)std::clamp(std::lround(v), -32768L, 32767L);
                }
            }
        }
        done += run;
    }
    return true;
}

}  // namespace looping
