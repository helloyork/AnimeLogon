#include "mp4copy.h"

#include <algorithm>
#include <cstring>

#include "animelogon/text.h"
#include "h264.h"
#include "mp4box.h"

using namespace animelogon;
using namespace mp4box;

namespace mp4copy {
namespace {

constexpr uint32_t kTimescale = 90000;
constexpr LONGLONG kTicksPerSecond = 10000000;
// ftyp: isom, minor version 512, and the brands a player looks for in an H.264 MP4.
constexpr uint8_t kFtyp[] = {0, 0, 0, 32, 'f', 't', 'y', 'p', 'i', 's', 'o', 'm', 0, 0, 2, 0,
                             'i', 's', 'o', 'm', 'i', 's', 'o', '2', 'a', 'v', 'c', '1', 'm', 'p', '4', '1'};
constexpr uint64_t kFirstPictureAt = sizeof(kFtyp) + 8;  // after the ftyp and the mdat's header

uint64_t Ticks(LONGLONG hundredNs, uint32_t timescale) {
    return (uint64_t)((hundredNs * (LONGLONG)timescale + kTicksPerSecond / 2) / kTicksPerSecond);
}

bool WriteAll(HANDLE h, const void *data, size_t size) {
    const auto *p = static_cast<const uint8_t *>(data);
    while (size) {
        const DWORD want = (DWORD)std::min<size_t>(size, 1u << 24);
        DWORD wrote = 0;
        if (!WriteFile(h, p, want, &wrote, nullptr) || wrote != want) return false;
        p += wrote;
        size -= wrote;
    }
    return true;
}

bool Refuse(std::wstring *why, const std::wstring &text) {
    if (why) *why = text;
    return false;
}

// --- Reading back -------------------------------------------------------------------------------------

constexpr uint64_t kMaxMoovBytes = 64ull << 20;
constexpr uint32_t kMaxPictureBytes = 64u << 20;
constexpr uint32_t kMaxPictures = 1u << 24;
// The most a picture may be shown after it is decoded: two seconds.
constexpr uint32_t kMaxReorderTicks = 2 * kTimescale;

bool ReadAt(HANDLE h, uint64_t offset, void *buffer, size_t size) {
    auto *p = static_cast<uint8_t *>(buffer);
    while (size) {
        const DWORD want = (DWORD)std::min<size_t>(size, 1u << 24);
        OVERLAPPED at{};
        at.Offset = (DWORD)offset;
        at.OffsetHigh = (DWORD)(offset >> 32);
        DWORD got = 0;
        if (!ReadFile(h, p, want, &got, &at) || got != want) return false;
        p += got;
        offset += got;
        size -= got;
    }
    return true;
}

// Walks the boxes of a container in order, each of which must be the one expected.
class Boxes {
public:
    Boxes(const uint8_t *data, size_t begin, size_t end) : d_(data), at_(begin), end_(end) {}
    // The next box, which must be of `type`; `body` and `bodyEnd` bound its contents. A full box's
    // version and flags must be 0 and `flags`, and are skipped.
    bool Next(const char (&type)[5], size_t *body, size_t *bodyEnd, int full = -1) {
        if (end_ - at_ < 8) return false;
        const uint32_t size = Be32(d_ + at_);
        if (size < 8 || size > end_ - at_ || Be32(d_ + at_ + 4) != Tag(type)) return false;
        *body = at_ + 8;
        *bodyEnd = at_ + size;
        at_ += size;
        if (full >= 0) {
            if (*bodyEnd - *body < 4 || Be32(d_ + *body) != (uint32_t)full) return false;
            *body += 4;
        }
        return true;
    }
    bool Peek(const char (&type)[5]) const { return end_ - at_ >= 8 && Be32(d_ + at_ + 4) == Tag(type); }
    bool Done() const { return at_ == end_; }

private:
    const uint8_t *d_;
    size_t at_, end_;
};

// Reads fields front to back within [at, end).
struct Fields {
    const uint8_t *d;
    size_t at, end;
    bool bad = false;
    uint32_t U32() {
        if (end - at < 4) return bad = true, 0;
        const uint32_t v = Be32(d + at);
        at += 4;
        return v;
    }
    uint32_t U16() {
        if (end - at < 2) return bad = true, 0;
        const uint32_t v = (uint32_t)d[at] << 8 | d[at + 1];
        at += 2;
        return v;
    }
    uint32_t U8() {
        if (end - at < 1) return bad = true, 0;
        return d[at++];
    }
    bool Zeros(size_t n) {
        if (end - at < n) return !(bad = true);
        for (size_t i = 0; i < n; ++i)
            if (d[at + i]) bad = true;
        at += n;
        return !bad;
    }
    bool Is(const void *bytes, size_t n) {
        if (end - at < n || memcmp(d + at, bytes, n)) return !(bad = true);
        at += n;
        return true;
    }
    bool Ended() const { return !bad && at == end; }
};

}  // namespace

bool Check(HANDLE file, int *width, int *height, std::wstring *why) {
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(file, &size) || size.QuadPart < (LONGLONG)(kFirstPictureAt + 8) || size.QuadPart > 0xFFFFFFFFll)
        return Refuse(why, L"video.mp4 is not a size this program writes");
    const uint64_t fileBytes = (uint64_t)size.QuadPart;
    uint8_t head[kFirstPictureAt + 8];
    if (!ReadAt(file, 0, head, sizeof(head)) || memcmp(head, kFtyp, sizeof(kFtyp)) ||
        Be32(head + sizeof(kFtyp) + 4) != Tag("mdat"))
        return Refuse(why, L"video.mp4 does not start as this program writes it");
    const uint64_t mdatEnd = sizeof(kFtyp) + (uint64_t)Be32(head + sizeof(kFtyp));
    if (mdatEnd < kFirstPictureAt + 1 || mdatEnd + 8 > fileBytes) return Refuse(why, L"video.mp4's mdat is malformed");
    uint8_t moovHead[8];
    if (!ReadAt(file, mdatEnd, moovHead, 8) || Be32(moovHead + 4) != Tag("moov") || Be32(moovHead) != fileBytes - mdatEnd ||
        fileBytes - mdatEnd > kMaxMoovBytes)
        return Refuse(why, L"video.mp4 does not end with its moov");
    std::vector<uint8_t> m((size_t)(fileBytes - mdatEnd));
    if (!ReadAt(file, mdatEnd, m.data(), m.size())) return Refuse(why, L"video.mp4 cannot be read");
    const uint8_t *d = m.data();
    auto bad = [&](const wchar_t *what) { return Refuse(why, std::wstring(L"video.mp4's ") + what + L" is not as this program writes it"); };

    size_t b = 0, e = 0;
    Boxes top(d, 0, m.size());
    if (!top.Next("moov", &b, &e) || !top.Done()) return bad(L"moov");
    Boxes moov(d, b, e);
    if (!moov.Next("mvhd", &b, &e, 0)) return bad(L"mvhd");
    Fields mvhd{d, b, e};
    mvhd.Zeros(8);
    const bool mvhdScale = mvhd.U32() == kTimescale;
    const uint32_t duration = mvhd.U32();
    const bool mvhdRest = mvhd.U32() == 0x00010000 && mvhd.U16() == 0x0100 && mvhd.Zeros(10);
    bool identity = true;
    for (uint32_t v : kIdentity) identity = identity && mvhd.U32() == v;
    if (!mvhdScale || !mvhdRest || !identity || !mvhd.Zeros(24) || mvhd.U32() != 2 || !mvhd.Ended() || !duration)
        return bad(L"movie header");
    size_t trakB = 0, trakE = 0;
    if (!moov.Next("trak", &trakB, &trakE) || !moov.Done()) return bad(L"moov");
    Boxes trak(d, trakB, trakE);
    if (!trak.Next("tkhd", &b, &e, 3)) return bad(L"track header");
    Fields tkhd{d, b, e};
    tkhd.Zeros(8);
    const bool tkhdIds = tkhd.U32() == 1 && tkhd.U32() == 0 && tkhd.U32() == duration && tkhd.Zeros(16);
    identity = true;
    for (uint32_t v : kIdentity) identity = identity && tkhd.U32() == v;
    const uint32_t trackW = tkhd.U32(), trackH = tkhd.U32();
    if (!tkhdIds || !identity || !tkhd.Ended() || (trackW & 0xFFFF) || (trackH & 0xFFFF)) return bad(L"track header");
    size_t mdiaB = 0, mdiaE = 0;
    if (!trak.Next("mdia", &mdiaB, &mdiaE) || !trak.Done()) return bad(L"track");
    Boxes mdia(d, mdiaB, mdiaE);
    if (!mdia.Next("mdhd", &b, &e, 0)) return bad(L"media header");
    Fields mdhd{d, b, e};
    mdhd.Zeros(8);
    if (mdhd.U32() != kTimescale || mdhd.U32() != duration || mdhd.U16() != 0x55C4 || mdhd.U16() != 0 || !mdhd.Ended())
        return bad(L"media header");
    if (!mdia.Next("hdlr", &b, &e, 0)) return bad(L"handler");
    Fields hdlr{d, b, e};
    hdlr.Zeros(4);
    hdlr.Is("vide", 4);
    hdlr.Zeros(12);
    hdlr.Is("VideoHandler", 13);
    if (!hdlr.Ended()) return bad(L"handler");
    size_t minfB = 0, minfE = 0;
    if (!mdia.Next("minf", &minfB, &minfE) || !mdia.Done()) return bad(L"media");
    Boxes minf(d, minfB, minfE);
    if (!minf.Next("vmhd", &b, &e, 1)) return bad(L"video header");
    Fields vmhd{d, b, e};
    if (!vmhd.Zeros(8) || !vmhd.Ended()) return bad(L"video header");
    size_t dinfB = 0, dinfE = 0;
    if (!minf.Next("dinf", &dinfB, &dinfE)) return bad(L"data information");
    Boxes dinf(d, dinfB, dinfE);
    if (!dinf.Next("dref", &b, &e, 0) || !dinf.Done()) return bad(L"data reference");
    Fields dref{d, b, e};
    if (dref.U32() != 1) return bad(L"data reference");
    Boxes url(d, dref.at, e);
    size_t ub = 0, ue = 0;
    if (!url.Next("url ", &ub, &ue, 1) || ub != ue || !url.Done()) return bad(L"data reference");
    size_t stblB = 0, stblE = 0;
    if (!minf.Next("stbl", &stblB, &stblE) || !minf.Done()) return bad(L"media information");
    Boxes stbl(d, stblB, stblE);

    // The sample description and the parameter sets, which the stream checks as it would a source's.
    if (!stbl.Next("stsd", &b, &e, 0)) return bad(L"sample description");
    Fields stsd{d, b, e};
    if (stsd.U32() != 1) return bad(L"sample description");
    Boxes entries(d, stsd.at, e);
    size_t avcB = 0, avcE = 0;
    if (!entries.Next("avc1", &avcB, &avcE) || !entries.Done()) return bad(L"sample description");
    Fields avc1{d, avcB, avcE};
    avc1.Zeros(6);
    const bool avcHead = avc1.U16() == 1 && avc1.Zeros(16);
    const uint32_t entryW = avc1.U16(), entryH = avc1.U16();
    const bool avcRest = avc1.U32() == 0x00480000 && avc1.U32() == 0x00480000 && avc1.U32() == 0 && avc1.U16() == 1 &&
                         avc1.Zeros(32) && avc1.U16() == 0x18 && avc1.U16() == 0xFFFF;
    if (!avcHead || !avcRest || avc1.bad || entryW != trackW >> 16 || entryH != trackH >> 16) return bad(L"sample entry");
    Boxes inEntry(d, avc1.at, avcE);
    size_t cB = 0, cE = 0;
    if (!inEntry.Next("avcC", &cB, &cE) || !inEntry.Done()) return bad(L"sample entry");
    Fields avcC{d, cB, cE};
    const uint32_t version = avcC.U8(), profile = avcC.U8(), compat = avcC.U8(), level = avcC.U8();
    if (version != 1 || avcC.U8() != 0xFF || avcC.U8() != 0xE1) return bad(L"decoder configuration");
    std::vector<h264::Nal> sets;
    const uint32_t spsBytes = avcC.U16();
    if (avcC.bad || spsBytes < 4 || spsBytes > cE - avcC.at) return bad(L"decoder configuration");
    sets.push_back({d + avcC.at, spsBytes});
    if (d[avcC.at + 1] != profile || d[avcC.at + 2] != compat || d[avcC.at + 3] != level) return bad(L"decoder configuration");
    avcC.at += spsBytes;
    const uint32_t ppsCount = avcC.U8();
    if (!ppsCount || ppsCount > 32) return bad(L"decoder configuration");
    for (uint32_t i = 0; i < ppsCount; ++i) {
        const uint32_t n = avcC.U16();
        if (avcC.bad || !n || n > cE - avcC.at) return bad(L"decoder configuration");
        sets.push_back({d + avcC.at, n});
        avcC.at += n;
    }
    if (profile == 100) {
        const uint8_t trailer[] = {0xFD, 0xF8, 0xF8, 0};
        avcC.Is(trailer, sizeof(trailer));
    }
    if (!avcC.Ended()) return bad(L"decoder configuration");
    for (size_t i = 0; i < sets.size(); ++i)
        if ((sets[i].data[0] & 0x1F) != (i ? 8 : 7)) return bad(L"decoder configuration");
    h264::Stream stream;
    std::wstring problem;
    if (!stream.ParameterSets(sets, &problem)) return Refuse(why, L"video.mp4's parameter sets: " + problem);
    stream.SlicesOnly();
    if (stream.picture().width != (int)entryW || stream.picture().height != (int)entryH)
        return Refuse(why, L"video.mp4's picture size disagrees with its parameter sets");

    // The sample table.
    if (!stbl.Next("stts", &b, &e, 0)) return bad(L"decoding times");
    Fields stts{d, b, e};
    const uint32_t sttsRuns = stts.U32();
    uint64_t pictures = 0, ticks = 0;
    for (uint32_t i = 0; i < sttsRuns && !stts.bad; ++i) {
        const uint32_t count = stts.U32(), delta = stts.U32();
        if (!count || !delta || (pictures += count) > kMaxPictures) return bad(L"decoding times");
        ticks += (uint64_t)count * delta;
    }
    if (!stts.Ended() || !pictures || ticks != duration) return bad(L"decoding times");
    const size_t n = (size_t)pictures;
    if (stbl.Peek("ctts")) {
        if (!stbl.Next("ctts", &b, &e, 0)) return bad(L"presentation offsets");
        Fields ctts{d, b, e};
        const uint32_t runs = ctts.U32();
        uint64_t counted = 0;
        for (uint32_t i = 0; i < runs && !ctts.bad; ++i) {
            const uint32_t count = ctts.U32(), offset = ctts.U32();
            if (!count || offset > kMaxReorderTicks || (counted += count) > n) return bad(L"presentation offsets");
        }
        if (!ctts.Ended() || counted != n) return bad(L"presentation offsets");
    }
    std::vector<bool> sync(n, true);
    if (stbl.Peek("stss")) {
        if (!stbl.Next("stss", &b, &e, 0)) return bad(L"sync points");
        Fields stss{d, b, e};
        const uint32_t count = stss.U32();
        if (!count || count > n) return bad(L"sync points");
        std::fill(sync.begin(), sync.end(), false);
        uint32_t last = 0;
        for (uint32_t i = 0; i < count && !stss.bad; ++i) {
            const uint32_t s = stss.U32();
            if (s <= last || s > n || (i == 0 && s != 1)) return bad(L"sync points");
            sync[s - 1] = true;
            last = s;
        }
        if (!stss.Ended()) return bad(L"sync points");
    }
    if (!stbl.Next("stsc", &b, &e, 0)) return bad(L"sample-to-chunk table");
    Fields stsc{d, b, e};
    if (stsc.U32() != 1 || stsc.U32() != 1 || stsc.U32() != 1 || stsc.U32() != 1 || !stsc.Ended())
        return bad(L"sample-to-chunk table");
    if (!stbl.Next("stsz", &b, &e, 0)) return bad(L"sample sizes");
    Fields stsz{d, b, e};
    if (stsz.U32() != 0 || stsz.U32() != n) return bad(L"sample sizes");
    std::vector<uint32_t> sizes(n);
    for (size_t i = 0; i < n; ++i) {
        sizes[i] = stsz.U32();
        if (!sizes[i] || sizes[i] > kMaxPictureBytes) return bad(L"sample sizes");
    }
    if (!stsz.Ended()) return bad(L"sample sizes");
    if (!stbl.Next("stco", &b, &e, 0) || !stbl.Done()) return bad(L"chunk offsets");
    Fields stco{d, b, e};
    if (stco.U32() != n) return bad(L"chunk offsets");
    uint64_t at = kFirstPictureAt;
    for (size_t i = 0; i < n; ++i) {
        if (stco.U32() != at) return bad(L"chunk offsets");
        at += sizes[i];
    }
    if (!stco.Ended() || at != mdatEnd) return bad(L"chunk offsets");
    if ((double)n / ((double)duration / kTimescale) > 61.0) return Refuse(why, L"video.mp4 has more than 61 pictures a second");

    // Every picture, as the stream checks a source's.
    std::vector<uint8_t> picture, kept;
    std::vector<h264::Nal> nals;
    at = kFirstPictureAt;
    for (size_t i = 0; i < n; ++i) {
        picture.resize(sizes[i]);
        if (!ReadAt(file, at, picture.data(), picture.size())) return Refuse(why, L"video.mp4 cannot be read");
        at += sizes[i];
        bool idr = false, intra = false;
        kept.clear();
        if (!h264::SplitLengthPrefixed(picture.data(), picture.size(), 4, &nals) ||
            !stream.AccessUnit(nals, &kept, &idr, &intra, &problem))
            return Refuse(why, Format(L"video.mp4's picture %zu: %s", i + 1, problem.empty() ? L"malformed" : problem.c_str()));
        if (sync[i] && !idr && !intra) return Refuse(why, Format(L"video.mp4's picture %zu is a sync point but not intra", i + 1));
    }
    *width = (int)entryW;
    *height = (int)entryH;
    return true;
}

bool Times(const std::vector<LONGLONG> &presentation, uint32_t timescale, std::vector<uint64_t> *decode,
           std::vector<uint64_t> *present) {
    decode->clear();
    present->clear();
    if (presentation.empty()) return false;
    std::vector<LONGLONG> sorted = presentation;
    std::sort(sorted.begin(), sorted.end());
    for (size_t i = 1; i < sorted.size(); ++i)
        if (sorted[i] == sorted[i - 1]) return false;
    // Each picture is decoded at the i-th presentation time; one shown before it is decoded would
    // need the presentation times all moved later by the most any picture is early.
    LONGLONG delay = 0;
    for (size_t i = 0; i < sorted.size(); ++i) delay = std::max(delay, sorted[i] - presentation[i]);
    const LONGLONG base = sorted.front();
    for (size_t i = 0; i < sorted.size(); ++i) {
        decode->push_back(Ticks(sorted[i] - base, timescale));
        present->push_back(Ticks(presentation[i] - base + delay, timescale));
        if (i && (*decode)[i] <= (*decode)[i - 1]) return false;
    }
    return true;
}

Writer::~Writer() {
    if (h_ != INVALID_HANDLE_VALUE) {
        CloseHandle(h_);
        DeleteFileW(path_.c_str());
    }
}

bool Writer::Open(const std::wstring &path) {
    path_ = path;
    h_ = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h_ == INVALID_HANDLE_VALUE) return false;
    const uint8_t mdat[8] = {0, 0, 0, 8, 'm', 'd', 'a', 't'};  // its size is written at the end
    return WriteAll(h_, kFtyp, sizeof(kFtyp)) && WriteAll(h_, mdat, sizeof(mdat));
}

bool Writer::Add(const std::vector<uint8_t> &picture, LONGLONG time, LONGLONG length, bool sync) {
    if (h_ == INVALID_HANDLE_VALUE || picture.empty() || picture.size() > 0xFFFFFFFFu ||
        kFirstPictureAt + bytes_ + picture.size() > 0xF0000000ull)  // with room for the moov under 4 GB
        return false;
    if (!WriteAll(h_, picture.data(), picture.size())) return false;
    bytes_ += picture.size();
    sizes_.push_back((uint32_t)picture.size());
    times_.push_back(time);
    if (sync) syncs_.push_back((uint32_t)sizes_.size());
    if (times_.size() == 1 || time > latest_) {
        latest_ = time;
        lastLength_ = length;
    }
    return true;
}

bool Writer::Finish(const std::vector<uint8_t> &avcC, int width, int height, std::wstring *why) {
    if (h_ == INVALID_HANDLE_VALUE || sizes_.empty()) return Refuse(why, L"no pictures");
    if (avcC.empty() || width < 2 || height < 2 || width > 0xFFFF || height > 0xFFFF) return Refuse(why, L"no picture size");
    std::vector<uint64_t> decode, present;
    if (!Times(times_, kTimescale, &decode, &present)) return Refuse(why, L"two pictures are shown at the same time");
    const size_t n = sizes_.size();
    const LONGLONG first = *std::min_element(times_.begin(), times_.end());
    const LONGLONG last = *std::max_element(times_.begin(), times_.end());
    // The last picture lasts as long as its source says, or as long as the one before it.
    LONGLONG lastLength = lastLength_;
    if (lastLength <= 0) {
        std::vector<LONGLONG> sorted = times_;
        std::sort(sorted.begin(), sorted.end());
        lastLength = n > 1 ? sorted[n - 1] - sorted[n - 2] : kTicksPerSecond / 30;
    }
    duration_ = last - first + lastLength;
    const uint64_t total = Ticks(duration_, kTimescale);
    if (total <= decode.back() || total > 0xFFFFFFFFull) return Refuse(why, L"the video's length does not fit");

    Builder b;
    const size_t moov = b.Open("moov");
    const size_t mvhd = b.OpenFull("mvhd", 0);
    b.U32(0), b.U32(0);  // created, modified
    b.U32(kTimescale);
    b.U32((uint32_t)total);
    b.U32(0x00010000);  // rate 1.0
    b.U16(0x0100);      // volume 1.0
    b.Zeros(10);
    for (uint32_t m : kIdentity) b.U32(m);
    b.Zeros(24);  // pre-defined
    b.U32(2);     // next_track_ID
    b.Close(mvhd);

    const size_t trak = b.Open("trak");
    const size_t tkhd = b.OpenFull("tkhd", 3);  // enabled, in the movie
    b.U32(0), b.U32(0);                          // created, modified
    b.U32(1);                                    // track_ID
    b.U32(0);
    b.U32((uint32_t)total);
    b.Zeros(8);
    b.U16(0), b.U16(0), b.U16(0), b.U16(0);  // layer, alternate group, volume, reserved
    for (uint32_t m : kIdentity) b.U32(m);
    b.U32((uint32_t)width << 16), b.U32((uint32_t)height << 16);
    b.Close(tkhd);

    const size_t mdia = b.Open("mdia");
    const size_t mdhd = b.OpenFull("mdhd", 0);
    b.U32(0), b.U32(0);  // created, modified
    b.U32(kTimescale);
    b.U32((uint32_t)total);
    b.U16(0x55C4);  // language "und"
    b.U16(0);
    b.Close(mdhd);
    const size_t hdlr = b.OpenFull("hdlr", 0);
    b.U32(0);
    b.Bytes("vide", 4);
    b.Zeros(12);
    b.Bytes("VideoHandler", 13);
    b.Close(hdlr);

    const size_t minf = b.Open("minf");
    const size_t vmhd = b.OpenFull("vmhd", 1);
    b.Zeros(8);  // graphics mode, opcolor
    b.Close(vmhd);
    const size_t dinf = b.Open("dinf");
    const size_t dref = b.OpenFull("dref", 0);
    b.U32(1);
    b.Close(b.OpenFull("url ", 1));  // the pictures are in this file
    b.Close(dref);
    b.Close(dinf);

    const size_t stbl = b.Open("stbl");
    const size_t stsd = b.OpenFull("stsd", 0);
    b.U32(1);
    const size_t avc1 = b.Open("avc1");
    b.Zeros(6);
    b.U16(1);  // data reference
    b.Zeros(16);
    b.U16((uint32_t)width), b.U16((uint32_t)height);
    b.U32(0x00480000), b.U32(0x00480000);  // 72 dpi
    b.U32(0);
    b.U16(1);      // one picture per sample
    b.Zeros(32);   // no compressor name
    b.U16(0x18);   // colour, no alpha
    b.U16(0xFFFF); // pre-defined -1
    const size_t box = b.Open("avcC");
    b.Bytes(avcC.data(), avcC.size());
    b.Close(box);
    b.Close(avc1);
    b.Close(stsd);

    // Decoding times, run-length coded.
    const size_t stts = b.OpenFull("stts", 0);
    std::vector<std::pair<uint32_t, uint32_t>> runs;
    for (size_t i = 0; i < n; ++i) {
        const uint32_t delta = (uint32_t)((i + 1 < n ? decode[i + 1] : total) - decode[i]);
        if (!runs.empty() && runs.back().second == delta) ++runs.back().first;
        else runs.push_back({1, delta});
    }
    b.U32((uint32_t)runs.size());
    for (const auto &r : runs) b.U32(r.first), b.U32(r.second);
    b.Close(stts);
    // How much later each picture is shown than decoded, where any is.
    bool reordered = false;
    for (size_t i = 0; i < n; ++i) reordered = reordered || present[i] != decode[i];
    if (reordered) {
        const size_t ctts = b.OpenFull("ctts", 0);
        runs.clear();
        for (size_t i = 0; i < n; ++i) {
            const uint32_t offset = (uint32_t)(present[i] - decode[i]);
            if (!runs.empty() && runs.back().second == offset) ++runs.back().first;
            else runs.push_back({1, offset});
        }
        b.U32((uint32_t)runs.size());
        for (const auto &r : runs) b.U32(r.first), b.U32(r.second);
        b.Close(ctts);
    }
    if (syncs_.size() != n) {
        const size_t stss = b.OpenFull("stss", 0);
        b.U32((uint32_t)syncs_.size());
        for (uint32_t s : syncs_) b.U32(s);
        b.Close(stss);
    }
    const size_t stsc = b.OpenFull("stsc", 0);
    b.U32(1), b.U32(1), b.U32(1), b.U32(1);  // every chunk holds one picture
    b.Close(stsc);
    const size_t stsz = b.OpenFull("stsz", 0);
    b.U32(0), b.U32((uint32_t)n);
    for (uint32_t s : sizes_) b.U32(s);
    b.Close(stsz);
    const size_t stco = b.OpenFull("stco", 0);
    b.U32((uint32_t)n);
    uint64_t at = kFirstPictureAt;
    for (uint32_t s : sizes_) {
        b.U32((uint32_t)at);
        at += s;
    }
    b.Close(stco);
    b.Close(stbl);
    b.Close(minf);
    b.Close(mdia);
    b.Close(trak);
    b.Close(moov);

    if (kFirstPictureAt + bytes_ + b.out.size() > 0xFFFFFFFFull) return Refuse(why, L"the video comes to 4 GB or more");
    uint8_t size[4];
    PutBe32(size, (uint32_t)(8 + bytes_));
    LARGE_INTEGER mdatAt{}, end{};
    mdatAt.QuadPart = sizeof(kFtyp);
    if (!SetFilePointerEx(h_, mdatAt, nullptr, FILE_BEGIN) || !WriteAll(h_, size, sizeof(size)) ||
        !SetFilePointerEx(h_, end, nullptr, FILE_END) || !WriteAll(h_, b.out.data(), b.out.size()))
        return Refuse(why, L"video.mp4 cannot be written");
    const bool closed = CloseHandle(h_) != FALSE;
    h_ = INVALID_HANDLE_VALUE;
    if (!closed) {
        DeleteFileW(path_.c_str());
        return Refuse(why, L"video.mp4 cannot be written");
    }
    return true;
}

}  // namespace mp4copy
