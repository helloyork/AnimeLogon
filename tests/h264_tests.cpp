// The check an H.264 stream passes before its pictures are copied for the logon screen (h264.h), on
// streams written bit by bit here, and the times mp4copy stores.
#include "check.h"

#include <cstdint>
#include <string>
#include <vector>

#include "h264.h"
#include "h264_fixture.h"
#include "mp4copy.h"

using namespace h264fixture;

namespace {

// An access unit made of `nals`, through a stream that has been given the usual parameter sets.
struct Fed {
    bool ok = false, idr = false, intra = false;
    std::vector<uint8_t> out;
    std::wstring why;
};

Fed Feed(h264::Stream &s, const std::vector<std::vector<uint8_t>> &nals) {
    Fed f;
    const std::vector<uint8_t> bytes = AnnexB(nals);
    std::vector<h264::Nal> split;
    if (!h264::SplitAnnexB(bytes.data(), bytes.size(), &split)) return f;
    f.ok = s.AccessUnit(split, &f.out, &f.idr, &f.intra, &f.why);
    return f;
}

bool Starts(h264::Stream &s, const std::vector<uint8_t> &sps, const std::vector<uint8_t> &pps) {
    const std::vector<uint8_t> bytes = AnnexB({sps, pps});
    std::vector<h264::Nal> split;
    std::wstring why;
    return h264::SplitAnnexB(bytes.data(), bytes.size(), &split) && s.ParameterSets(split, &why);
}

}  // namespace

// A stream as an encoder writes one: parameter sets ahead, then an IDR picture and a P picture. What
// is kept of each picture is its slices alone, each after its length.
TEST(H264StreamIsCheckedAndKeepsOnlyItsSlices) {
    h264::Stream s;
    CHECK(Starts(s, Sps(), Pps()));
    CHECK(s.picture().width == 1920 && s.picture().height == 1080 && s.picture().profile == 100);
    const std::vector<uint8_t> delimiter = Nal(0, 9, {0x10}), sei = Nal(0, 6, {0x05, 0x01, 0xFF, 0x80});
    const std::vector<uint8_t> idr = Slice();
    Fed f = Feed(s, {delimiter, sei, Sps(), Pps(), idr});
    CHECK(f.ok && f.idr && f.intra);
    std::vector<uint8_t> want{0, 0, 0, (uint8_t)idr.size()};
    want.insert(want.end(), idr.begin(), idr.end());
    CHECK(f.out == want);
    SliceFields p;
    p.idr = false, p.frameNum = 1, p.poc = 2;
    f = Feed(s, {delimiter, Slice(p)});
    CHECK(f.ok && !f.idr && !f.intra);
    // Two slices of one picture, in order.
    SliceFields second;
    second.firstMb = 4080;
    f = Feed(s, {Slice(), Slice(second)});
    CHECK(f.ok && f.idr);
    const std::vector<uint8_t> avcC = s.AvcC();
    CHECK(avcC.size() > 8 && avcC[0] == 1 && avcC[1] == 100 && avcC[3] == 40 && avcC[4] == 0xFF && avcC[5] == 0xE1);
    // End of sequence and end of stream are a header alone, and dropped.
    f = Feed(s, {Slice(p), Nal(0, 10, {}), Nal(0, 11, {})});
    CHECK(f.ok && !f.idr);
    SpsFields full;
    full.vui = true, full.fullRange = true;
    h264::Stream ranged;
    CHECK(Starts(ranged, Sps(full), Pps()) && ranged.picture().fullRange && ranged.picture().matrix == 1);
}

// What the check refuses, each in a stream of its own.
TEST(H264StreamCheckRefusesWhatTheLogonScreenShouldNotDecode) {
    auto spsRefused = [](SpsFields f) {
        h264::Stream s;
        return !Starts(s, Sps(f), Pps());
    };
    SpsFields f;
    f.profile = 110;  // High 10
    CHECK(spsRefused(f));
    f = {};
    f.bitDepth = 2;
    CHECK(spsRefused(f));
    f = {};
    f.chroma = 2;
    CHECK(spsRefused(f));
    f = {};
    f.frameMbsOnly = false;
    CHECK(spsRefused(f));
    f = {};
    f.widthMbs = 256, f.heightMbs = 135, f.cropBottom = 0;  // 4096 x 2160
    CHECK(spsRefused(f));
    f = {};
    f.level = 60;
    CHECK(spsRefused(f));
    f = {};
    f.refs = 17;
    CHECK(spsRefused(f));

    auto ppsRefused = [](PpsFields p) {
        h264::Stream s;
        return !Starts(s, Sps(), Pps(p));
    };
    PpsFields p;
    p.sliceGroups = 1;
    CHECK(ppsRefused(p));
    p = {};
    p.redundant = true;
    CHECK(ppsRefused(p));
    p = {};
    p.longId = true;  // an Exp-Golomb code past 32 bits
    CHECK(ppsRefused(p));
    p = {};
    p.idOverride = 256;
    CHECK(ppsRefused(p));
    SpsFields baseline;
    baseline.profile = 66;
    h264::Stream b;
    CHECK(!Starts(b, Sps(baseline), Pps()));  // CABAC in a Baseline stream

    auto auRefused = [](const std::vector<std::vector<uint8_t>> &first, const std::vector<std::vector<uint8_t>> &then = {}) {
        h264::Stream s;
        if (!Starts(s, Sps(), Pps())) return false;
        if (then.empty()) return !Feed(s, first).ok;
        return Feed(s, first).ok && !Feed(s, then).ok;
    };
    SliceFields sl;
    sl.idr = false, sl.frameNum = 1;
    CHECK(auRefused({Slice(sl)}));  // the first picture is not an IDR picture
    SpsFields other;
    other.level = 41;
    CHECK(auRefused({Slice()}, {Sps(other), Slice(sl)}));  // the sequence parameter set changes
    CHECK(auRefused({Nal(3, 20, {0x80, 0x80})}));          // an MVC slice
    CHECK(auRefused({Nal(3, 2, {0x80, 0x80})}));           // a data partition
    sl = {};
    sl.firstMb = 8160;  // one past the last macroblock
    CHECK(auRefused({Slice(sl)}));
    sl = {};
    sl.qpDelta = 26;  // 26 + 26 = 52
    CHECK(auRefused({Slice(sl)}));
    // The largest and the smallest a slice can write. Added to the 0 to 51 of a picture parameter set in 32 bits, the
    // largest comes round to -2^31 + 50 at most and the smallest does not come round: no number written gets back into
    // range, whatever width it is added in.
    for (const int delta : {0x7FFFFFFF, -0x7FFFFFFF}) {
        sl.qpDelta = delta;
        CHECK(auRefused({Slice(sl)}));
    }
    // A slice's own count of the pictures it refers to, one less than it is: 16 at most, however large a number is written.
    sl = {};
    sl.idr = false, sl.frameNum = 1, sl.poc = 2, sl.overrideRefs = true;
    sl.refsMinus1 = 15;
    CHECK(!auRefused({Slice()}, {Slice(sl)}));
    for (const uint32_t refs : {16u, 0x7FFFFFFEu, 0x7FFFFFFFu, 0x80000000u, 0xFFFFFFFEu}) {
        sl.refsMinus1 = refs;
        CHECK(auRefused({Slice()}, {Slice(sl)}));
    }
    // Two zero bytes and a 2 inside a NAL unit, as no encoder may write them.
    std::vector<uint8_t> forbidden = Slice();
    forbidden.insert(forbidden.end(), {0x11, 0x00, 0x00, 0x02, 0x22});
    CHECK(auRefused({forbidden}));
    forbidden = Slice();
    forbidden.insert(forbidden.end(), {0x11, 0x00, 0x00, 0x03, 0x07, 0x22});  // an escape before a byte above 3
    CHECK(auRefused({forbidden}));
    SliceFields later;
    later.firstMb = 4080;
    CHECK(auRefused({Slice(later), Slice()}));  // slices out of order
    SliceFields disagree;
    disagree.firstMb = 4080, disagree.poc = 4;
    CHECK(auRefused({Slice(), Slice(disagree)}));  // slices of one picture disagree
    CHECK(auRefused({Nal(0, 9, {0x10})}));          // no slice
    // A slice before any parameter set.
    h264::Stream bare;
    CHECK(!Feed(bare, {Slice()}).ok);
}

TEST(H264ByteStreamsSplitIntoNalUnits) {
    std::vector<h264::Nal> nals;
    const std::vector<uint8_t> two{0, 0, 1, 0x67, 1, 2, 0, 0, 0, 0, 1, 0x68, 3, 0, 0};
    CHECK(h264::SplitAnnexB(two.data(), two.size(), &nals) && nals.size() == 2);
    CHECK(nals[0].size == 3 && nals[0].data[0] == 0x67 && nals[1].size == 2 && nals[1].data[1] == 3);
    const std::vector<uint8_t> junk{5, 0, 0, 1, 0x67, 1};
    CHECK(!h264::SplitAnnexB(junk.data(), junk.size(), &nals));
    const std::vector<uint8_t> prefixed{0, 2, 0x67, 1, 0, 1, 0x68};
    CHECK(h264::SplitLengthPrefixed(prefixed.data(), prefixed.size(), 2, &nals) && nals.size() == 2);
    const std::vector<uint8_t> overrun{0, 9, 0x67, 1};
    CHECK(!h264::SplitLengthPrefixed(overrun.data(), overrun.size(), 2, &nals));
}

// Decoding times from presentation times: the presentation times in order, from 0, with every
// picture shown no earlier than it is decoded.
TEST(CopiedPicturesAreDecodedBeforeTheyAreShown) {
    constexpr LONGLONG f = 333333;  // a frame at 30 fps, in 100 ns
    std::vector<uint64_t> decode, present;
    // I P B B P, each B shown before the P decoded ahead of it, starting late.
    const std::vector<LONGLONG> times{5 * f, 8 * f, 6 * f, 7 * f, 11 * f, 9 * f, 10 * f};
    CHECK(mp4copy::Times(times, 90000, &decode, &present));
    CHECK(decode.size() == times.size() && decode[0] == 0);
    for (size_t i = 0; i < times.size(); ++i) {
        CHECK(present[i] >= decode[i]);
        if (i) CHECK(decode[i] > decode[i - 1]);
    }
    // The B pictures are one decoding slot early at most, so everything is shown a frame late.
    CHECK(present[0] == 3000 && present[2] == 6000 && present[1] == 12000 && present[4] == 21000);
    const std::vector<LONGLONG> plain{0, f, 2 * f};
    CHECK(mp4copy::Times(plain, 90000, &decode, &present) && present == decode && decode[2] == 6000);
    CHECK(!mp4copy::Times({0, f, f}, 90000, &decode, &present));
}
