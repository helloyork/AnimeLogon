#include "animelogon/lottiebake.h"

#include <algorithm>
#include <cmath>
#include <set>

#include "animelogon/bitmap.h"
#include "animelogon/text.h"
#include "lottie.h"

namespace animelogon::scene {
namespace {
bool Fail(std::wstring *why, const std::wstring &s) {
    if (why) *why = s;
    return false;
}
}  // namespace

LottiePlan PlanLottie(double duration, double fps, double w, double h, int side) {
    LottiePlan plan;
    if (!(duration > 0.0) || !(fps > 0.0) || !(w > 0.0) || !(h > 0.0) || side < 1) return plan;
    auto count = [&](double rate) { return (size_t)std::max(1.0, std::ceil(duration * rate - 1e-6)); };
    plan.rate = std::min(fps, 60.0);
    if (count(plan.rate) > alc::kMaxFrames) plan.rate = std::max(10.0, std::min(plan.rate, (double)alc::kMaxFrames / duration));
    plan.frames = std::min(count(plan.rate), alc::kMaxFrames);
    const double longer = std::max(w, h);
    plan.width = std::max(1, (int)std::lround(w / longer * side));
    plan.height = std::max(1, (int)std::lround(h / longer * side));
    auto pixels = [&] { return (double)plan.frames * plan.width * plan.height; };
    // Past the budget, fewer frames a second before smaller frames, down to 30 a second.
    if (pixels() > (double)alc::kMaxAnimatedPixels && plan.rate > 30.0) {
        plan.rate = 30.0;
        plan.frames = std::min(count(plan.rate), alc::kMaxFrames);
    }
    if (pixels() > (double)alc::kMaxAnimatedPixels) {
        const double scale = std::sqrt((double)alc::kMaxAnimatedPixels / pixels());
        plan.width = std::max(1, (int)std::floor(plan.width * scale));
        plan.height = std::max(1, (int)std::floor(plan.height * scale));
    }
    return plan;
}

bool DrawLottie(const std::vector<uint8_t> &json, int side, LottieFrames *out, std::wstring *why) {
    *out = LottieFrames();
    if (json.empty() || json.size() > scenegraph::kMaxLottieBytes) return Fail(why, L"the Lottie file is empty or too large");
    Lottie lottie;
    if (!lottie.Open(json, why)) return false;
    const double duration = lottie.Duration(), fps = lottie.FrameRate();
    const LottiePlan plan = PlanLottie(duration, fps, lottie.Width(), lottie.Height(), std::clamp(side, 1, alc::kMaxImageSide));
    if (!plan.frames || plan.width > alc::kMaxImageSide || plan.height > alc::kMaxImageSide) return Fail(why, L"the Lottie animation cannot be drawn");
    LottieFrames f;
    for (size_t i = 0; i < plan.frames; ++i) {
        // The middle of the animation's own frame that shows i frames in, so rounding never picks the one before.
        const double own = std::floor((double)i * fps / plan.rate + 1e-6);
        bool changed = false;
        if (!lottie.Draw({}, (own + 0.5) / fps, plan.width, plan.height, &changed, why)) return false;
        image::Picture p;
        p.width = plan.width;
        p.height = plan.height;
        const uint8_t *pixels = lottie.Pixels();
        p.bgra.assign(pixels, pixels + (size_t)plan.width * plan.height * 4);
        f.frames.push_back(std::move(p));
    }
    if (f.frames.size() > 1) {
        // Each frame from where it starts to where the next does, in whole milliseconds that add up
        // to the frames' length (the animation's, to the next frame; less where frames are left out).
        const double total = (double)f.frames.size() / plan.rate * 1000.0;
        auto start = [&](size_t i) { return i >= f.frames.size() ? std::lround(total) : std::lround((double)i * 1000.0 / plan.rate); };
        for (size_t i = 0; i < f.frames.size(); ++i) f.delays.push_back((int)std::clamp(start(i + 1) - start(i), 10L, 60000L));
    }
    std::set<std::wstring> names;
    for (const Lottie::Marker &m : lottie.Markers()) {
        std::wstring name = FromUtf8(m.name);
        const size_t first = name.find_first_not_of(L' '), last = name.find_last_not_of(L' ');
        name = first == std::wstring::npos ? L"" : name.substr(first, last - first + 1);
        if (!alc::IsSegmentName(name) || names.count(name) || f.segments.size() >= alc::kMaxSegments || !(m.from < duration)) continue;
        alc::Segment s;
        s.name = name;
        const size_t end = f.frames.size() - 1;
        s.first = std::min(end, (size_t)std::max(0.0, std::floor(m.from * plan.rate + 1e-6)));
        s.last = std::min(end, std::max(s.first, (size_t)std::max(0.0, std::ceil(m.to * plan.rate - 1e-6) - 1.0)));
        names.insert(name);
        f.segments.push_back(std::move(s));
    }
    *out = std::move(f);
    return true;
}

bool DrawLottieFiles(const scenegraph::Files &in, int side, scenegraph::Files *out, std::wstring *why) {
    const scenegraph::File *json = scenegraph::Find(in, L"lottie.json");
    if (!json || in.size() != 1) return Fail(why, L"expected one Lottie file");
    LottieFrames f;
    if (!DrawLottie(json->bytes, side, &f, why)) return false;
    scenegraph::Files files;
    for (size_t i = 0; i < f.frames.size(); ++i) {
        const image::Picture &p = f.frames[i];
        std::vector<uint8_t> bmp = bitmap::BuildPremultiplied(p.width, p.height, p.bgra.data(), p.bgra.size());
        if (bmp.empty()) return Fail(why, L"a Lottie frame cannot be kept");
        files.push_back({L"frames/" + std::to_wstring(i) + L".bmp", std::move(bmp)});
    }
    if (!f.delays.empty()) {
        const std::string text = alc::WriteDelays(f.delays);
        files.push_back({L"frames.txt", {text.begin(), text.end()}});
    }
    if (!f.segments.empty()) {
        const std::string text = alc::WriteSegments(f.segments);
        files.push_back({L"segments.txt", {text.begin(), text.end()}});
    }
    *out = std::move(files);
    return true;
}

}  // namespace animelogon::scene
