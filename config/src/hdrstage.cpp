#include "hdrstage.h"

#include <algorithm>
#include <cmath>
#include <vector>

#include "animelogon/log.h"
#include "animelogon/text.h"
#include "animelogon/videohost.h"
#include "hdrstream.h"

namespace hdrstage {
namespace {

namespace ipc = animelogon::video::ipc;
using namespace hdrstream;

bool Fail(std::wstring *why, const std::wstring &s) {
    if (why) *why = s;
    return false;
}

uint32_t Be(const uint8_t *p, int n) {
    uint32_t v = 0;
    for (int i = 0; i < n; ++i) v = (v << 8) | p[i];
    return v;
}

uint16_t Units(float v, float scale) { return (uint16_t)std::clamp(std::lround(v * scale), 0l, 65535l); }

// The frame rate as wallpaper.ini keeps it: whole, or NTSC's thousandths, or to a thousandth.
void Rate(double fps, unsigned *num, unsigned *den) {
    *num = 0;
    *den = 1;
    if (!(fps > 0) || fps > 1000) return;
    const double whole = std::round(fps), ntsc = std::round(fps * 1.001);
    if (std::abs(fps - whole) < 0.001) *num = (unsigned)whole;
    else if (std::abs(fps - ntsc * 1000.0 / 1001.0) < 0.001) *num = (unsigned)(ntsc * 1000), *den = 1001;
    else *num = (unsigned)std::lround(fps * 1000), *den = 1000;
}

}  // namespace

bool ReadAv1Metadata(const uint8_t *payload, size_t size, mp4copy::Colour *c) {
    uint64_t type = 0;
    size_t used = 0;
    if (!ReadLeb128(payload, size, &type, &used)) return false;
    const uint8_t *p = payload + used;
    const size_t left = size - used;
    if (type == 1) {  // METADATA_TYPE_HDR_CLL
        if (left < 4) return false;
        c->lightLevel = true;
        c->maxCll = (uint16_t)Be(p, 2);
        c->maxFall = (uint16_t)Be(p + 2, 2);
        return true;
    }
    if (type == 2) {  // METADATA_TYPE_HDR_MDCV: red, green, blue, white as 0.16; luminance 24.8 and 18.14
        if (left < 24) return false;
        // mp4copy keeps them as mdcv does: green, blue, red, in units of 0.00002.
        const int order[3] = {1, 2, 0};
        for (int i = 0; i < 3; ++i) {
            const uint8_t *at = p + 4 * order[i];
            c->display[i][0] = Units(Be(at, 2) / 65536.0f, 50000.0f);
            c->display[i][1] = Units(Be(at + 2, 2) / 65536.0f, 50000.0f);
        }
        c->white[0] = Units(Be(p + 12, 2) / 65536.0f, 50000.0f);
        c->white[1] = Units(Be(p + 14, 2) / 65536.0f, 50000.0f);
        c->maxLuminance = (uint32_t)std::llround(Be(p + 16, 4) / 256.0 * 10000.0);
        c->minLuminance = (uint32_t)std::llround(Be(p + 20, 4) / 16384.0 * 10000.0);
        c->mastering = true;
        return true;
    }
    return false;
}

bool Remux(HANDLE source, const std::wstring &sourceName, const std::wstring &hdrMp4, Result *result, std::wstring *why,
           const Options &options) {
    ipc::Stream stream;
    bool haveStream = false;
    std::vector<uint8_t> extra;  // the container's codec configuration
    mp4copy::Writer writer;
    std::wstring problem;
    // AV1: the sequence header the file runs on, as written, and what it says.
    av1::SequenceHeader seq;
    std::vector<uint8_t> seqObu;
    bool seqFromConfig = false;  // taken from the container's configuration, which gives way to the stream's own
    // VP9: the first key frame's size and range.
    vp9::Frame first;
    bool haveFirst = false;
    mp4copy::Colour colour;
    bool colourFromStream = false;
    int64_t firstTime = ipc::kNoTime;
    size_t pictures = 0;
    LONGLONG latest = 0;  // the time of the picture before, as it is written
    size_t moved = 0;     // the pictures given another time than their own
    double tick = 0;  // 100 ns units per time base unit

    result->refusal = Refusal::Other;
    const auto refuse = [&](Refusal r, const std::wstring &text) {
        result->refusal = r;
        return Fail(&problem, text);
    };
    const auto fits = [&](uint32_t w, uint32_t h) {
        if (w <= 8192 && h <= 8192 && !((w | h) & 1)) return true;
        result->width = w;
        result->height = h;
        return refuse(Refusal::Size, L"the frame size is not an even one up to 8192 each way");
    };

    const auto onStream = [&](const ipc::Stream &s) {
        stream = s;
        haveStream = true;
        if (s.codec != ipc::kAv1 && s.codec != ipc::kVp9) return Fail(&problem, L"the video is neither AV1 nor VP9");
        if (!s.width || !s.height) return Fail(&problem, L"the container gives no frame size");
        if (!fits(s.width, s.height)) return false;
        if (s.timeBase[0] <= 0 || s.timeBase[1] <= 0) return Fail(&problem, L"the container gives no time base");
        tick = (double)s.timeBase[0] * 1e7 / (double)s.timeBase[1];
        if (s.transfer != ipc::kTransferPq && s.transfer != ipc::kTransferHlg && s.transfer != ipc::kUnspecified)
            return Fail(&problem, L"the video's light is encoded neither with PQ nor with HLG");
        colour.transfer = s.transfer == ipc::kTransferHlg ? 18 : 16;
        colour.fullRange = s.range == ipc::kRangeFull;
        if (s.mastering) {
            const int order[3] = {1, 2, 0};
            for (int i = 0; i < 3; ++i) {
                colour.display[i][0] = Units(s.display[order[i]][0], 50000.0f);
                colour.display[i][1] = Units(s.display[order[i]][1], 50000.0f);
            }
            colour.white[0] = Units(s.white[0], 50000.0f);
            colour.white[1] = Units(s.white[1], 50000.0f);
            colour.maxLuminance = (uint32_t)std::llround(s.maxLuminance * 10000.0);
            colour.minLuminance = (uint32_t)std::llround(s.minLuminance * 10000.0);
            colour.mastering = colourFromStream = mp4copy::MasteringHolds(colour);
        }
        if (s.lightLevel) {
            colour.lightLevel = true;
            colour.maxCll = (uint16_t)std::min<uint32_t>(s.maxCll, 65535);
            colour.maxFall = (uint16_t)std::min<uint32_t>(s.maxFall, 65535);
        }
        if (!writer.Open(hdrMp4, s.codec == ipc::kAv1 ? mp4copy::Codec::Av1 : mp4copy::Codec::Vp9))
            return Fail(&problem, L"cannot write " + hdrMp4);
        return true;
    };

    // A sequence header OBU as written, with the frame size it declares corrected where the caller knows better.
    const auto sequence = [&](const av1::Obu &o) {
        std::vector<uint8_t> written;
        av1::Append(o, &written);
        if (options.frameWidth && options.frameHeight) {
            std::vector<uint8_t> fitted = written;
            if (av1::SetMaxFrameSize(&fitted, options.frameWidth, options.frameHeight)) return fitted;
        }
        return written;
    };
    // Parses what `sequence` wrote.
    const auto parse = [&](const std::vector<uint8_t> &written) {
        std::vector<av1::Obu> one;
        if (!av1::Split(written.data(), written.size(), true, &one, &problem) || one.size() != 1 ||
            !av1::ParseSequenceHeader(one[0].payload, one[0].payloadBytes, &seq, &problem))
            return false;
        if (av1::Acceptable(seq, &problem)) return true;
        if (!av1::TenBit420(seq)) result->refusal = Refusal::Format;
        else if (!seq.stillPicture && !seq.reducedStill) result->refusal = Refusal::Colours;
        return false;
    };

    // AV1: the packet's OBUs as a sample is written, the sequence header first on a key frame.
    const auto av1Sample = [&](const uint8_t *data, size_t size, std::vector<uint8_t> *sample, bool *key) {
        std::vector<av1::Obu> obus;
        if (!av1::Split(data, size, false, &obus, &problem)) return false;
        std::vector<uint8_t> rest;
        const av1::Obu *frame = nullptr;
        for (const av1::Obu &o : obus) {
            if (o.type == av1::kTemporalDelimiter || o.type == av1::kPadding || o.type == av1::kTileList) continue;
            if (o.type == av1::kSequenceHeader) {
                const std::vector<uint8_t> written = sequence(o);
                if (seqObu.empty() || (seqFromConfig && !pictures && written != seqObu)) {
                    seqFromConfig = false;
                    if (!parse(written)) return false;
                    seqObu = written;
                } else if (written != seqObu) {
                    return Fail(&problem, L"the video changes its sequence header part way");
                }
                continue;
            }
            if (o.type == av1::kMetadata && !colourFromStream) ReadAv1Metadata(o.payload, o.payloadBytes, &colour);
            if (!frame && (o.type == av1::kFrameHeader || o.type == av1::kFrame)) frame = &o;
            av1::Append(o, &rest);
        }
        if (seqObu.empty()) return Fail(&problem, L"the video has no sequence header before its first frame");
        if (!frame) return Fail(&problem, L"a packet holds no frame");
        *key = av1::ShownKeyFrame(seq, *frame);
        sample->clear();
        if (*key) sample->insert(sample->end(), seqObu.begin(), seqObu.end());
        sample->insert(sample->end(), rest.begin(), rest.end());
        bool checkedKey = false;
        if (!av1::CheckSample(sample->data(), sample->size(), seq, seqObu, &checkedKey, &problem)) return false;
        return checkedKey == *key || Fail(&problem, L"a key frame could not be told apart");
    };

    const auto onPacket = [&](const ipc::Packet &p, const uint8_t *data) {
        if (options.cancel && options.cancel->load()) return Fail(&problem, L"cancelled");
        if (p.flags & ipc::kPacketConfig) {
            extra.assign(data, data + p.bytes);
            // AV1 in MP4 or Matroska: av1C, whose OBUs after its first four bytes hold the sequence header.
            if (stream.codec == ipc::kAv1 && extra.size() > 4 && (extra[0] & 0x80)) {
                std::vector<av1::Obu> obus;
                std::wstring ignored;
                if (av1::Split(extra.data() + 4, extra.size() - 4, false, &obus, &ignored))
                    for (const av1::Obu &o : obus)
                        if (o.type == av1::kSequenceHeader && seqObu.empty()) {
                            const std::vector<uint8_t> written = sequence(o);
                            if (!parse(written)) return false;
                            seqObu = written;
                            seqFromConfig = true;
                        }
            }
            return true;
        }
        if (!p.bytes) return true;
        std::vector<uint8_t> sample;
        bool key = false;
        if (stream.codec == ipc::kAv1) {
            if (!av1Sample(data, p.bytes, &sample, &key)) return false;
        } else {
            std::vector<std::pair<const uint8_t *, size_t>> frames;
            if (!vp9::SplitSuperframe(data, p.bytes, &frames, &problem) || frames.empty()) return false;
            vp9::Frame f;
            if (!vp9::ParseFrame(frames.front().first, frames.front().second, &f, &problem)) return false;
            if (!haveFirst) {
                if (!f.key) return Fail(&problem, L"the video does not start with a key frame");
                first = f;
                haveFirst = true;
                if (!vp9::TenBit420(f)) return refuse(Refusal::Format, L"the VP9 picture is not of profile 2, 10 bits and 4:2:0");
                if (f.colourSpace != vp9::kBt2020) return refuse(Refusal::Colours, L"the VP9 picture's colours are not BT.2020");
            }
            if (!vp9::CheckSample(data, p.bytes, first.width, first.height, first.fullRange, &key, &problem)) return false;
            sample.assign(data, data + p.bytes);
        }
        if (!pictures && !key) return Fail(&problem, L"the video does not start with a key frame");
        const int64_t at = p.pts != ipc::kNoTime ? p.pts : p.dts;
        LONGLONG time = 0;
        if (at == ipc::kNoTime) {
            if (!(stream.frameRate > 0)) return Fail(&problem, L"a packet has no time and the container no frame rate");
            time = (LONGLONG)std::llround(pictures * 1e7 / stream.frameRate);
        } else {
            if (firstTime == ipc::kNoTime) firstTime = at;
            time = (LONGLONG)std::llround((double)(at - firstTime) * tick);
        }
        const LONGLONG length = stream.frameRate > 0 ? (LONGLONG)std::llround(1e7 / stream.frameRate) : 0;
        // Neither codec stores its pictures in another order than they are shown in, so each comes after the one before.
        // One that does not by less than a picture lasts is a slip of whatever wrote the file, and goes right after it.
        if (pictures && time <= latest && latest - time < (length > 0 ? length : 10000000 / 60)) {
            time = latest + mp4copy::kLeastStep;
            ++moved;
        }
        latest = time;
        if (!writer.Add(sample, time, length, key)) return Fail(&problem, L"cannot write " + hdrMp4);
        ++pictures;
        if (options.progress && stream.duration > 0 && pictures % 16 == 0) options.progress(std::clamp(time / 1e7 / stream.duration, 0.0, 1.0));
        return true;
    };

    std::wstring demuxed;
    // On failure, cancelled or not, the writer deletes what it began.
    if (!animelogon::video::Demux(source, onStream, onPacket, &demuxed)) return Fail(why, !problem.empty() ? problem : demuxed);
    if (!haveStream || !pictures) return Fail(why, L"the video has no pictures");
    // A mastering display without its luminance, or with numbers it cannot have, says nothing.
    if (colour.mastering && !mp4copy::MasteringHolds(colour)) colour.mastering = false;
    // What is known of the light from elsewhere, where the file says nothing of it.
    if (options.known && !colour.mastering && options.known->mastering && mp4copy::MasteringHolds(*options.known)) {
        std::copy(&options.known->display[0][0], &options.known->display[0][0] + 6, &colour.display[0][0]);
        colour.white[0] = options.known->white[0];
        colour.white[1] = options.known->white[1];
        colour.maxLuminance = options.known->maxLuminance;
        colour.minLuminance = options.known->minLuminance;
        colour.mastering = true;
    }
    if (options.known && !colour.lightLevel && options.known->lightLevel) {
        colour.lightLevel = true;
        colour.maxCll = options.known->maxCll;
        colour.maxFall = options.known->maxFall;
    }

    std::vector<uint8_t> config;
    if (stream.codec == ipc::kAv1) {
        if (seq.colourDescription) {
            if (seq.transfer == 18) colour.transfer = 18;
            else if (seq.transfer == 16) colour.transfer = 16;
            colour.fullRange = seq.fullRange;
        }
        config = av1::ConfigRecord(seq, seqObu);
    } else {
        colour.fullRange = first.fullRange;
        const uint32_t level = vp9::Level(stream.width, stream.height, stream.frameRate > 0 ? stream.frameRate : 30.0);
        if (!level) {
            if (mp4copy::TooFast(stream.frameRate, mp4copy::kMostPicturesASecond)) result->refusal = Refusal::Rate;
            return Fail(why, L"the video is beyond every VP9 level");
        }
        config = vp9::ConfigRecord(level, colour.fullRange, colour.primaries, colour.transfer, colour.matrix);
    }
    // An AV1 file's size is its sequence header's, as the elevated side checks it.
    const int width = stream.codec == ipc::kAv1 ? (int)seq.maxWidth : (int)stream.width;
    const int height = stream.codec == ipc::kAv1 ? (int)seq.maxHeight : (int)stream.height;
    if (!fits((uint32_t)width, (uint32_t)height)) return Fail(why, problem);
    if (!writer.FinishHdr(config, colour, width, height, why)) {
        if (writer.TimesRepeat()) result->refusal = Refusal::Times;
        return false;
    }
    const auto rate = [&](size_t pictures) { return (double)pictures * 1e7 / (double)writer.Duration(); };
    if (mp4copy::TooFast(rate(writer.Pictures()), mp4copy::kMostPicturesASecond)) {
        DeleteFileW(hdrMp4.c_str());
        // Too many only because of the pictures that had no time of their own: then those are what is wrong with it.
        const bool repeats = !mp4copy::TooFast(rate(writer.Pictures() - moved), mp4copy::kMostPicturesASecond);
        if (repeats) refuse(Refusal::Times, L"too many pictures are shown at the same time");
        else refuse(Refusal::Rate, L"the video has more than " + std::to_wstring(mp4copy::kMostPicturesASecond) + L" pictures a second");
        return Fail(why, problem);
    }
    if (moved) ALOG(L"import: %zu of %zu pictures had the time of the one before, and are shown right after it", moved, writer.Pictures());

    // Read back as the elevated side will read it.
    HANDLE written = CreateFileW(hdrMp4.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (written == INVALID_HANDLE_VALUE) return Fail(why, L"cannot read " + hdrMp4 + L" back");
    const bool checked = mp4copy::CheckHdr(written, &result->facts, why);
    CloseHandle(written);
    if (!checked) return false;

    animelogon::WallpaperInfo &info = result->info;
    info = animelogon::WallpaperInfo{};
    info.kind = animelogon::WallpaperKind::Video;
    info.name = sourceName.substr(0, sourceName.find_last_of(L'.'));
    info.sourceName = sourceName;
    SYSTEMTIME st;
    GetLocalTime(&st);
    info.importedAt = animelogon::Format(L"%04u-%02u-%02uT%02u:%02u:%02u", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    info.width = result->facts.width;
    info.height = result->facts.height;
    Rate(stream.frameRate > 0 ? stream.frameRate : result->facts.pictures / std::max(result->facts.seconds, 1e-3), &info.frameRateNum,
         &info.frameRateDen);
    info.durationMs = (long long)std::llround(result->facts.seconds * 1000.0);
    info.hdr = result->facts.colour.transfer == 18 ? L"hlg" : L"pq";
    info.codec = result->facts.codec == mp4copy::Codec::Av1 ? animelogon::HdrCodec::Av1 : animelogon::HdrCodec::Vp9;
    return true;
}

}  // namespace hdrstage
