// Music files played one after another (audio.h PlayMusic): each from its start to its end, the next
// starting before the one playing has ended and fading in over its end while that fades out, as a
// loop's next time round does (looping.h). The two are mixed at equal power, so that two unrelated
// passages are as loud together as either alone.
//
// Everything is measured on one clock of sample frames that never wraps, from where the music began.
// Each file is a piece of it: where it starts on that clock, how long it is, and over how many frames
// it fades in over the piece before. One file played again and again is exactly that file's loop.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

#include "looping.h"

namespace sequence {

struct Piece {
    uint64_t start = 0;   // its first frame on the music's clock
    uint64_t frames = 0;  // the file's length
    uint64_t fade = 0;    // frames it fades in over the end of the piece before; 0 for a cut, and for the first

    uint64_t end() const { return start + frames; }
};

// The crossfade between a file `before` frames long and the next, `after` frames long, when `wanted`
// seconds are asked for at `rate` frames a second: as a loop of the shorter of the two would have it
// (looping::CrossfadeSeconds), whole frames, at most a third of either, so that each file keeps a
// part of its own and no more than two ever sound together.
inline uint64_t CrossfadeFrames(double wanted, uint64_t before, uint64_t after, uint32_t rate) {
    const uint64_t shorter = std::min(before, after);
    if (!shorter || !rate) return 0;
    const double seconds = looping::CrossfadeSeconds(wanted, (double)shorter / rate, 1.0 / rate);
    return std::min<uint64_t>((uint64_t)std::llround(seconds * rate), shorter / 3);
}

// The piece a file `frames` long makes after `last`, fading in over `fade` frames of its end. The
// first piece starts at 0.
inline Piece After(const Piece *last, uint64_t frames, uint64_t fade) {
    Piece p;
    p.frames = frames;
    if (last) {
        p.fade = std::min(fade, last->frames);
        p.start = last->end() - p.fade;
    }
    return p;
}

// Fills `out` with `frames` stereo 16-bit frames of the music from frame `position` on its clock.
// `pieces` are in order, each starting where After put it. `read(piece, at, count, dst)` reads `count`
// frames of the file of `pieces[piece]` from frame `at` (all within it) and says whether it could.
// Before the first piece and past the last it is silent. Where a piece fades in, it is weighted by
// sin and the one before by cos of the same angle, from 0 to a right angle across the fade, as
// looping::Fill weights a loop's time rounds.
template <class Read>
bool Fill(int16_t *out, uint64_t frames, uint64_t position, const std::vector<Piece> &pieces, Read &&read) {
    int16_t outgoing[2048 * 2];
    size_t k = 0;  // the piece that sounds at the frame being filled, the latest to have started
    for (uint64_t done = 0; done < frames;) {
        const uint64_t n = position + done;
        while (k + 1 < pieces.size() && pieces[k + 1].start <= n) ++k;
        int16_t *dst = out + done * 2;
        if (pieces.empty() || n < pieces[k].start || n >= pieces[k].end()) {
            // Silence up to where the next piece starts, if one does.
            uint64_t run = frames - done;
            if (!pieces.empty() && n < pieces[k].start) run = std::min(run, pieces[k].start - n);
            else if (k + 1 < pieces.size()) run = std::min(run, pieces[k + 1].start - n);
            std::fill(dst, dst + run * 2, (int16_t)0);
            done += run;
            continue;
        }
        const Piece &p = pieces[k];
        const uint64_t into = n - p.start;
        const bool overlap = k > 0 && into < p.fade;
        // Up to the end of the fade, or of the piece, or the start of the next one.
        uint64_t run = std::min(frames - done, (overlap ? p.fade : p.frames) - into);
        if (k + 1 < pieces.size()) run = std::min(run, pieces[k + 1].start - n);
        if (overlap) run = std::min<uint64_t>(run, 2048);
        if (!read(k, into, run, dst)) return false;
        if (overlap) {
            const Piece &before = pieces[k - 1];
            if (!read(k - 1, n - before.start, run, outgoing)) return false;
            const double quarter = 1.5707963267948966 / (double)p.fade;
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

}  // namespace sequence
