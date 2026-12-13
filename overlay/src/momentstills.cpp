#include "momentstills.h"

#include <objbase.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <thread>
#include <utility>

#include "animelogon/bitmap.h"
#include "animelogon/log.h"
#include "animelogon/secure.h"
#include "animelogon/text.h"
#include "animelogon/wallpaper.h"
#include "bake.h"
#include "picture.h"
#include "presenter.h"
#include "scenes.h"
#include "scenestills.h"

using namespace animelogon;

namespace momentstills {

Look LookOf(const uint8_t *bgra, int width, int height) {
    Look look;
    if (!bgra || width <= 0 || height <= 0) return look;
    for (int row = 0; row < Look::kRows; ++row) {
        const int top = (int)((int64_t)row * height / Look::kRows), bottom = std::max(top + 1, (int)((int64_t)(row + 1) * height / Look::kRows));
        for (int column = 0; column < Look::kColumns; ++column) {
            const int left = (int)((int64_t)column * width / Look::kColumns), right = std::max(left + 1, (int)((int64_t)(column + 1) * width / Look::kColumns));
            uint64_t sum[3]{};
            for (int y = top; y < std::min(bottom, height); ++y) {
                const uint8_t *p = bgra + ((size_t)y * width + left) * 4;
                for (int x = left; x < std::min(right, width); ++x, p += 4)
                    for (int c = 0; c < 3; ++c) sum[c] += p[c];
            }
            const double n = (double)(bottom - top) * (right - left);
            for (int c = 0; c < 3; ++c) look.cells[((size_t)row * Look::kColumns + column) * 3 + c] = (float)(sum[c] / n);
        }
    }
    return look;
}

float Differ(const Look &a, const Look &b) {
    float most = 0;
    for (size_t i = 0; i < a.cells.size(); ++i) most = std::max(most, std::abs(a.cells[i] - b.cells[i]));
    return most;
}

std::vector<uint8_t> Whole(const std::vector<std::vector<uint8_t>> &parts) {
    if (parts.empty()) return {};
    std::vector<uint8_t> whole = parts.front();
    for (size_t p = 1; p < parts.size(); ++p) {
        const std::vector<uint8_t> &piece = parts[p];
        if (piece.size() != whole.size()) return {};
        for (size_t i = 0; i + 3 < whole.size(); i += 4) {
            const int left = 255 - piece[i + 3];
            for (size_t c = 0; c < 3; ++c) whole[i + c] = (uint8_t)std::min(255, piece[i + c] + (whole[i + c] * left + 127) / 255);
        }
    }
    return whole;
}

std::vector<uint8_t> Smaller(std::vector<uint8_t> bgra, int *width, int *height, int mostWidth, int mostHeight) {
    const int w = *width, h = *height;
    if (w <= 0 || h <= 0 || mostWidth <= 0 || mostHeight <= 0 || (w <= mostWidth && h <= mostHeight)) return bgra;
    const int toW = std::min(w, mostWidth), toH = std::min(h, mostHeight);
    // The pixels one of the new ones stands for, along one side, and how much of each.
    struct Span {
        int from = 0;
        std::vector<float> share;
    };
    const auto spans = [](int from, int to) {
        std::vector<Span> out((size_t)to);
        const double by = (double)from / to;
        for (int i = 0; i < to; ++i) {
            const double low = i * by, high = std::min((double)from, (i + 1) * by);
            Span &s = out[(size_t)i];
            s.from = std::min(from - 1, (int)low);
            for (int p = s.from; p < from && p < high; ++p) s.share.push_back((float)((std::min<double>(high, p + 1) - std::max<double>(low, p)) / (high - low)));
        }
        return out;
    };
    const std::vector<Span> across = spans(w, toW), down = spans(h, toH);
    std::vector<uint8_t> out((size_t)toW * toH * 4);
    std::vector<float> row((size_t)toW * 4);
    for (int y = 0; y < toH; ++y) {
        std::fill(row.begin(), row.end(), 0.5f);
        const Span &v = down[(size_t)y];
        for (size_t k = 0; k < v.share.size(); ++k) {
            const uint8_t *line = bgra.data() + (size_t)(v.from + (int)k) * w * 4;
            for (int x = 0; x < toW; ++x) {
                const Span &u = across[(size_t)x];
                const uint8_t *p = line + (size_t)u.from * 4;
                for (const float share : u.share) {
                    for (int c = 0; c < 4; ++c) row[(size_t)x * 4 + c] += p[c] * share * v.share[k];
                    p += 4;
                }
            }
        }
        for (size_t i = 0; i < row.size(); ++i) out[(size_t)y * toW * 4 + i] = (uint8_t)std::clamp(row[i], 0.0f, 255.0f);
    }
    *width = toW;
    *height = toH;
    return out;
}

}  // namespace momentstills

using namespace momentstills;

namespace {

// How often the scenes are worked out to see whether anything has moved.
constexpr ULONGLONG kLookMs = 5000;
// A renderer that has not drawn the frame by then is not waited for any longer.
constexpr ULONGLONG kSketchMs = 3000;
// How long a still stays before a renderer is started to draw it again.
constexpr ULONGLONG kStartMs = 30 * 60000;
// A scene whose renderer is gone for this long has none: before that, it may only be about to be started.
constexpr ULONGLONG kAloneMs = 60000;

// The moment the file of a still says it is of: its scene's own moment `still` at the local time it was written. What the
// battery was is not known (Kept::sure).
scenegraph::Inputs MomentOf(const parkedplan::Stamp &file, double still) {
    scenegraph::Inputs in = StillNow(still);
    const FILETIME written{(DWORD)file.written, (DWORD)(file.written >> 32)};
    SYSTEMTIME utc{}, local{};
    if (FileTimeToSystemTime(&written, &utc) && SystemTimeToTzSpecificLocalTime(nullptr, &utc, &local)) {
        in.day = (local.wHour * 3600.0 + local.wMinute * 60.0 + local.wSecond) / 86400.0;
        in.month = local.wMonth;
    }
    return in;
}

// How far apart a scene may look at two moments.
double ApartOf(const scenegraph::Document &document, const plan::Wallpaper &w, const scenegraph::Inputs &a, const scenegraph::Inputs &b) {
    double apart = w.follows.scene ? scenegraph::Apart(document, w.values, a, b) : 0;
    // What a shader makes of them is not known: it is looked at, seldom.
    if (w.follows.shaders && (a.day != b.day || a.month != b.month || a.battery != b.battery)) apart = std::max(apart, 1e-6);
    return apart;
}

std::wstring Clock(double day) {
    const int minutes = (int)(day * 24 * 60);
    return Format(L"%02d:%02d", minutes / 60, minutes % 60);
}

}  // namespace

// A still being written, off the main thread, which only reads it once it is `done`.
struct MomentStills::Job {
    std::wstring path;
    plan::Display display;
    bool primary = false;
    scenegraph::Inputs moment;
    std::vector<std::vector<uint8_t>> parts;
    int width = 0, height = 0;
    bool live = false;    // for the screen that is up
    bool always = false;  // write it, however alike the two look
    bool seen = false;    // `look` is the still's that is there
    bool holds = false;   // the presenter was given another since, `given`
    Look look, given;

    bool wrote = false;
    float differ = 0;
    Look now;
    int toW = 0, toH = 0;  // what `parts` are once it is done: for the presenter, if any
    std::wstring why;  // it could not be written
    ULONGLONG ms = 0;
    std::atomic<bool> done{false};

    void Run() {
        const ULONGLONG start = GetTickCount64();
        const plan::Wallpaper &w = display.wallpaper;
        std::vector<std::vector<uint8_t>> frame = std::move(parts);
        parts.clear();
        // As large as the stills of scenes are: the scene's own size, at the display's shape.
        for (std::vector<uint8_t> &part : frame) {
            toW = width, toH = height;
            part = Smaller(std::move(part), &toW, &toH, w.stillWidth, w.stillHeight);
        }
        if (!w.stillParts.empty() && frame.size() != w.stillParts.size()) {
            why = Format(L"it came in %zu of its %zu parts", frame.size(), w.stillParts.size());
            return;
        }
        std::vector<uint8_t> whole = Whole(frame);
        if (whole.empty()) {
            why = L"its pieces are not of one size";
            return;
        }
        now = LookOf(whole.data(), toW, toH);
        if (!seen) {
            picture::Image before;
            std::wstring unread;
            if (picture::ReadImage(path, &before, &unread)) look = LookOf(before.bgra.data(), before.width, before.height), seen = true;
        }
        differ = seen ? Differ(look, now) : 255.0f;
        if (!always && differ < (live ? Look::kAlike : Look::kFar)) {
            if (live || Differ(holds ? given : look, now) < Look::kAlike) return;
            if (w.stillParts.empty()) frame.assign(1, std::move(whole));
            for (size_t i = 3; i < frame.front().size(); i += 4) frame.front()[i] = 255;
            parts = std::move(frame);
            return;
        }
        const auto write = [&](const std::wstring &to, const std::vector<uint8_t> &bitmap) {
            const DWORD e = bitmap.empty() ? ERROR_INVALID_DATA : secure::WriteBytes(to, bitmap.data(), bitmap.size());
            if (e != ERROR_SUCCESS) why = Format(L"it could not be written (%lu)", e);
            return e == ERROR_SUCCESS;
        };
        std::wstring untrusted;
        const std::wstring dir = StillsDir();
        if (!secure::IsTrustedDirectory(dir, &untrusted) && secure::SecureDirectory(dir) != ERROR_SUCCESS) {
            why = L"its directory is not there";
            return;
        }
        if (!write(path, bitmap::Build(toW, toH, whole.data(), whole.size()))) return;
        for (size_t i = 0; i < w.stillParts.size(); ++i)
            if (!write(w.stillParts[i], i ? bitmap::BuildPiece(toW, toH, frame[i].data(), frame[i].size())
                                          : bitmap::Build(toW, toH, frame[i].data(), frame[i].size())))
                return;
        wrote = true;
        look = now;
        seen = true;
        if (primary) bake::Of(display);
        ms = GetTickCount64() - start;
    }
};

MomentStills::MomentStills() = default;
MomentStills::~MomentStills() = default;

void MomentStills::Keep(const plan::Plan &plan) {
    std::map<std::wstring, Kept> next;
    for (const plan::Display &d : plan.displays) {
        const plan::Wallpaper &w = d.wallpaper;
        if (w.source != plan::Source::Scene || w.momentStill.empty()) continue;
        const bool primary = &d == &plan.displays.front();
        const auto [it, added] = next.try_emplace(w.momentStill);
        Kept &k = it->second;
        if (!added) continue;  // the primary is first
        if (const auto was = kept_.find(w.momentStill); was != kept_.end()) k = std::move(was->second);
        k.display = d;
        k.display.components.clear();
        k.display.wallpaper.path = w.momentStill;
        k.primary = primary;
        if (!k.read) {
            std::vector<uint8_t> bytes;
            std::wstring why;
            k.read = secure::ReadFileBytes(w.sceneDir + L"\\scene.xml", &bytes, scenegraph::kMaxTextBytes) &&
                     scenegraph::Parse(std::string_view((const char *)bytes.data(), bytes.size()), scenegraph::Mode::Stored, &k.document, &why);
        }
    }
    kept_ = std::move(next);
    for (auto it = stale_.begin(); it != stale_.end();) {
        const bool wanted = std::any_of(kept_.begin(), kept_.end(), [&](const auto &k) {
            const std::vector<std::wstring> &parts = k.second.display.wallpaper.stillParts;
            return k.first == it->first || (!parts.empty() && parts.front() == it->first);
        });
        it = wanted ? std::next(it) : stale_.erase(it);
    }
}

void MomentStills::Load(Presenter &presenter) const {
    for (const auto &[path, k] : kept_) {
        const plan::Wallpaper &w = k.display.wallpaper;
        if (w.hasStillParts) {
            for (const std::wstring &part : w.stillParts) presenter.RequestImage(part, part);
        } else if (parkedplan::StampOf(path).exists) {
            presenter.RequestImage(path, path, w.coverGain, w.coverOffset);
        }
    }
}

std::set<std::wstring> MomentStills::Stale() const {
    std::set<std::wstring> out;
    for (const auto &[path, file] : stale_)
        if (parkedplan::StampOf(path) == file) out.insert(path);
    return out;
}

bool MomentStills::Finish(Presenter *parked) {
    const std::shared_ptr<Job> job = std::move(job_);
    job_.reset();
    if (!job->why.empty()) ALOG(L"scene: the still of %s as it looks at %s: %s", job->display.wallpaper.id.c_str(), Clock(job->moment.day).c_str(), job->why.c_str());
    if (job->wrote)
        ALOG(L"scene: the still of %s is drawn again as it looks at %s (%.0f of 255 from the one before), %dx%d, in %llu ms", job->display.wallpaper.id.c_str(),
             Clock(job->moment.day).c_str(), job->differ, std::min(job->width, job->display.wallpaper.stillWidth),
             std::min(job->height, job->display.wallpaper.stillHeight), job->ms);
    const auto it = kept_.find(job->path);
    if (it == kept_.end()) return job->wrote;
    Kept &k = it->second;
    k.look = job->look;
    k.seen = job->seen;
    k.looked = job->moment;
    k.sure = true;
    k.behind = !job->live && !job->wrote && job->differ >= Look::kAlike;
    if (parked && !job->parts.empty()) {
        const std::vector<std::wstring> ids = job->display.wallpaper.stillParts.empty() ? std::vector<std::wstring>{job->path} : job->display.wallpaper.stillParts;
        bool all = true;
        for (size_t i = 0; i < ids.size() && all; ++i) all = parked->GiveImage(ids[i], job->parts[i].data(), job->toW, job->toH);
        k.given = all ? job->now : k.look;
        if (all) ALOG(L"scene: the still of %s as it looks at %s is ready for the next lock (%.0f of 255 from the one kept)", job->display.wallpaper.id.c_str(), Clock(job->moment.day).c_str(), job->differ);
    }
    if (job->wrote) {
        k.drawn = job->moment;
        k.file = parkedplan::StampOf(job->path);
        k.wrote = GetTickCount64();
        k.display.wallpaper.hasStillParts = !k.display.wallpaper.stillParts.empty();
    }
    return job->wrote;
}

bool MomentStills::Tick(Scenes &scenes, Presenter *parked, bool allowed) {
    bool wrote = false;
    if (job_) {
        if (!job_->done.load()) return false;
        wrote = Finish(parked);
    }
    if (kept_.empty()) return wrote;
    const ULONGLONG now = GetTickCount64();
    if (!sketching_.empty()) {
        const auto it = kept_.find(sketching_);
        if (it == kept_.end() || !allowed) {
            scenes.DropSketches();
            sketching_.clear();
            return wrote;
        }
        Kept &k = it->second;
        std::vector<std::vector<uint8_t>> parts;
        int width = 0, height = 0;
        switch (scenes.TakeSketch(k.display.wallpaper, k.display.canvas, &parts, &width, &height)) {
        case scene::Host::Sketched::Waiting:
            if (now - sketchAt_ <= kSketchMs) return wrote;
            ALOG(L"scene: the renderer of %s drew no still within %llu seconds", k.display.wallpaper.id.c_str(), kSketchMs / 1000);
            scenes.DropSketches();
            break;
        case scene::Host::Sketched::Here: Write(it->first, k, std::move(parts), width, height, parked); break;
        case scene::Host::Sketched::None: break;
        }
        k.rhythm.Looked(now);
        sketching_.clear();
    } else if (allowed && !job_ && (!lookAt_ || now - lookAt_ >= kLookMs)) {
        lookAt_ = now;
        Consider(scenes, !parked, now);
    }
    return wrote;
}

void MomentStills::Consider(Scenes &scenes, bool live, ULONGLONG now) {
    for (auto &[path, k] : kept_) {
        const parkedplan::Stamp file = parkedplan::StampOf(path);
        // At the desktop the first is drawn by scenestills.h, which need not wait for the scene to be ready here.
        if (!k.read || (!file.exists && !live)) continue;
        if (file.exists && file != k.file) {
            const bool first = !k.file.exists;
            k.file = file;
            k.drawn = k.looked = MomentOf(file, k.document.still);
            k.seen = k.sure = false;
            if (!first) k.wrote = now;
        }
        const plan::Wallpaper &w = k.display.wallpaper;
        const scenegraph::Inputs moment = StillNow(k.document.still);
        const double apart = file.exists ? std::max(ApartOf(k.document, w, k.looked, moment), k.sure ? 0 : 1e-6) : 1;
        if (!k.rhythm.Due(apart, now) && !(live && k.behind)) continue;
        if (scenes.Keeps(w, k.display.canvas)) {
            k.alone = 0;
            // Not while it is still getting ready, or the screen shows the still itself.
            if (!scenes.Sketch(w, k.display.canvas, moment)) continue;
            sketching_ = path;
            sketchAt_ = now;
            sketchOf_ = moment;
            return;
        }
        if (!k.alone) k.alone = now;
        if (!live && now - k.alone >= kAloneMs && apart >= Rhythm::kMuch && (!k.wrote || now - k.wrote >= kStartMs)) {
            stale_[path] = file;
            if (!w.stillParts.empty()) stale_[w.stillParts.front()] = parkedplan::StampOf(w.stillParts.front());
        }
    }
}

void MomentStills::Write(const std::wstring &path, Kept &k, std::vector<std::vector<uint8_t>> parts, int width, int height, const Presenter *parked) {
    auto job = std::make_shared<Job>();
    job->path = path;
    job->display = k.display;
    job->primary = k.primary;
    job->moment = sketchOf_;
    job->parts = std::move(parts);
    job->width = width;
    job->height = height;
    // Something is there now that was not, or the other way round, however small: it is in the still.
    job->always = !k.file.exists || (k.display.wallpaper.follows.scene &&
                                     scenegraph::Apart(k.document, k.display.wallpaper.values, k.drawn, sketchOf_) >= 1);
    job->live = !parked;
    job->seen = k.seen;
    job->look = k.look;
    job->given = k.given;
    const std::vector<std::wstring> &pieces = k.display.wallpaper.stillParts;
    job->holds = parked && parked->Given(pieces.empty() ? path : pieces.front());
    try {
        std::thread([job] {
            // Below the frame thread: this can wait, it cannot.
            SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
            const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            job->Run();
            if (SUCCEEDED(com)) CoUninitialize();
            job->done.store(true);
        }).detach();
    } catch (const std::exception &) {
        ALOG(L"scene: no thread could write the still of %s", k.display.wallpaper.id.c_str());
        return;
    }
    job_ = std::move(job);
}
