// The theme page's preview (RenderPreview, SendPreview), and the frames of the wallpapers that move --
// scenes, plugins' programs, web wallpapers -- as the page asks for them.
#include "host.h"
#include "host_shared.h"

#include <shellscalingapi.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <set>
#include <system_error>
#include <thread>
#include <utility>

#include "animelogon/bitmap.h"
#include "animelogon/blur.h"
#include "animelogon/log.h"
#include "animelogon/paths.h"
#include "animelogon/plugin.h"
#include "animelogon/text.h"
#include "animelogon/theme.h"

#include "framepixels.h"

using Microsoft::WRL::ComPtr;
using namespace animelogon;

namespace app {

namespace {

// Whether `ref` names an installed video wallpaper.
bool IsVideo(const Library &library, const std::wstring &ref) {
    for (const WallpaperInfo &w : library.wallpapers())
        if (w.id == ref && !w.builtIn) return w.kind == WallpaperKind::Video && !SdrVideoPath(w).empty();
    return false;
}

bool IsPlugin(const Library &library, const std::wstring &ref) {
    for (const WallpaperInfo &w : library.wallpapers())
        if (w.id == ref) return w.kind == WallpaperKind::Plugin;
    return false;
}

// The primary display's DPI, scaled to a preview `height` pixels high of it: what a plugin's program
// lays its own drawing out by.
unsigned PreviewDpi(const std::vector<MonitorInfo> &monitors, UINT height) {
    for (const MonitorInfo &m : monitors) {
        const LONG h = m.rect.bottom - m.rect.top;
        UINT x = 96, y = 96;
        if (!m.primary || h <= 0) continue;
        if (FAILED(GetDpiForMonitor(m.handle, MDT_EFFECTIVE_DPI, &x, &y))) y = 96;
        return std::max(24u, (unsigned)std::lround((double)y * height / h));
    }
    return std::max(24u, (unsigned)std::lround(96.0 * height / 1080));
}

// Up to `most` comma-separated whole numbers from `text`, each held within -1 and 10000, as the page
// writes them; how many there were.
int Numbers(const std::wstring &text, int *out, int most) {
    int n = 0;
    const wchar_t *p = text.c_str();
    while (n < most && *p) {
        wchar_t *end = nullptr;
        const long v = wcstol(p, &end, 10);
        if (end == p) break;
        out[n++] = (int)std::clamp<long>(v, -1, 10000);
        p = end;
        if (*p != L',') break;
        ++p;
    }
    return n;
}

// A length in ten-thousandths of `whole` pixels, in pixels.
int Part(int tenThousandths, UINT whole) { return (int)((int64_t)tenThousandths * whole / 10000); }

}  // namespace

void Host::SendPreview(int seq) {
    json::Writer w;
    w.BeginObject().Member(L"type", L"preview").Key(L"rev").Int(previewRev_).Key(L"seq").Int(seq);
    w.Member(L"width", (int)drawnW_).Member(L"height", (int)drawnH_).Member(L"layer", previewLayer_).Member(L"animated", previewAnimated_);
    // Drawn smaller than the page asked, for a live edit (RenderPreview): only this picture is.
    w.Member(L"reduced", drawnW_ < previewW_);
    // The panels left out of the picture, for the page to draw from frames (livepanels.h).
    w.Key(L"moving").BeginArray();
    for (const std::wstring &part : previewMoving_) w.String(part);
    w.EndArray();
    w.Key(L"bounds").BeginArray();
    for (const Bound &b : bounds_) {
        w.BeginObject().Member(L"instance", b.instance).Member(L"key", b.key).Member(L"screen", (int)b.screen);
        w.Member(L"left", (double)b.rect.left).Member(L"top", (double)b.rect.top);
        w.Member(L"right", (double)b.rect.right).Member(L"bottom", (double)b.rect.bottom);
        if (b.holds) {
            w.Key(L"hold").BeginArray();
            for (float x : b.holdX) w.Number(x);
            for (float y : b.holdY) w.Number(y);
            w.EndArray();
            w.Member(L"em", (double)b.em);
            w.Key(L"around").BeginArray();
            for (float v : {b.around.left, b.around.top, b.around.right, b.around.bottom}) w.Number(v);
            w.EndArray();
        }
        // A turned panel: its box as if it were not turned, and how far it is turned about its middle;
        // left, top, right and bottom are then all it covers.
        // A tilted one, the same of it drawn flat, and how that is seen.
        if (b.rotate != 0.0f || b.tilt) {
            w.Key(L"frame").BeginArray().Number(b.frame.left).Number(b.frame.top).Number(b.frame.right).Number(b.frame.bottom).EndArray();
            w.Member(L"rotate", (double)b.rotate);
            WriteTilt(w, b.tilt);
        }
        // Where its reflection is: from where, which way along the edge and out from it, how long and how far
        // out, and how it lies (tilt.h Lie).
        if (b.mirrored) {
            const SkinView::Bound::Mirrored &m = *b.mirrored;
            w.Key(L"mirror").BeginArray();
            for (const double v : {m.from.x, m.from.y, m.along.x, m.along.y, m.outward.x, m.outward.y, m.length, m.across, m.lie.s, m.lie.b, m.lie.c}) w.Number(v);
            w.EndArray();
        }
        w.EndObject();
    }
    w.EndArray();
    // The components' glass, in the picture's pixels: drawn by the page where the picture is a layer
    // over a wallpaper it plays, and over the wallpaper under a component it moves (Canvas.tsx).
    w.Key(L"glass").BeginArray();
    for (const Glass &g : glasses_) WriteGlass(w, g);
    w.EndArray();
    // The components that blend with what is under them, and how (CSS's mix-blend-mode): the page blends one
    // it moves itself.
    w.Key(L"blends").BeginObject();
    std::set<std::wstring> blending;
    for (const Bound &b : bounds_)
        if (b.blend != skin::Blend::Normal && blending.insert(b.instance).second) w.Member(b.instance, skin::CssName(b.blend));
    w.EndObject();
    // What covers the components it draws itself, the glass included (Covers).
    WriteCovers(w, previewCovers_);
    WriteLevels(w, previewDivision_, library_.open().empty() ? theme::Theme{} : library_.Edited(library_.open()));
    // Several only when spanning: the displays, in the picture's pixels.
    w.Key(L"screens").BeginArray();
    for (const Screen &s : screens_) {
        w.BeginObject().Member(L"left", (int)s.rect.left).Member(L"top", (int)s.rect.top);
        w.Member(L"right", (int)s.rect.right).Member(L"bottom", (int)s.rect.bottom).Member(L"components", s.components);
        w.EndObject();
    }
    w.EndArray().EndObject();
    Send(w);
}

// A live edit (a slider or a key still moving something) is drawn no wider than this: a large
// window's picture takes several times as long to draw and encode, and would trail the control.
// The page scales it to the stage; the full size is drawn once the gesture ends.
constexpr UINT kLiveWidth = 1280;

void Host::RenderPreview(bool live) {
    bounds_.clear();
    glasses_.clear();
    previewCovers_.clear();
    previewBytes_.clear();
    previewDivision_ = {};
    screens_.clear();
    previewLayer_ = previewAnimated_ = false;
    drawnW_ = previewW_;
    drawnH_ = previewH_;
    if (live && drawnW_ > kLiveWidth) {
        drawnH_ = std::max(16u, (UINT)std::lround((double)previewH_ * kLiveWidth / previewW_));
        drawnW_ = kLiveWidth;
    }
    previewMoving_.clear();
    if (library_.open().empty() || drawnW_ < 16 || drawnH_ < 16) return;
    theme::Theme t = library_.Edited(library_.open());
    // A video wallpaper plays in the page itself, under the components drawn here.
    scenegraph::Document sceneDoc;
    // So does a scene's or a plugin's, drawn by its own program (SceneFrame).
    previewAnimated_ = ProjectAnimated(library_.open());
    previewDivision_ = Divided(library_.open(), t);
    // So does one that is divided for the components to lie in (StillFrame).
    previewLayer_ = previewDivision_.any() || previewAnimated_ || library_.LoadScene(library_.open(),&sceneDoc) || IsPlugin(library_, t.wallpaper) || IsWeb(library_, t.wallpaper) ||
                    (previewMotion_ && IsVideo(library_, t.wallpaper));
    screens_ = Wall(drawnW_, drawnH_);
    // While the page may move things, the panels that hold a spectrum or move on their own are left
    // out of the picture and the page draws them from frames, as the logon screen draws them
    // (livepanels.h); and over a wallpaper the page plays, those that blend with it; and whatever lies
    // over any of them. Not on a wall of displays, where one component can be drawn on several of them.
    if (screens_.empty() && library_.settings().components) previewMoving_ = live_.Panels(t, previewMotion_, previewLayer_, &previewDivision_);
    Picture p;
    // The stage: a <picture> with none chosen shows the sample picture.
    for (size_t level = 0; level <= previewDivision_.cuts.size(); ++level) {
        previewBytes_.emplace_back();
        bool any = level == 0;
        for (size_t n = 0; n < t.components.size(); ++n) any = any || (t.components[n].visible && previewDivision_.LevelOf(n) == level);
        // Each level has the components the page is told are there (WriteLevels), by the division drawn here.
        if (any && pictures_.Theme(t, drawnW_, drawnH_, previewLayer_ ? Draw::ComponentsOnly : Draw::Everything, &p, &bounds_, &screens_, L"", nullptr,
                                   library_.open(), &previewMoving_, &glasses_, true, previewDivision_.any() ? &level : nullptr,
                                   &previewDivision_))
            previewBytes_.back() = previewLayer_ ? Png(p) : Bmp(p);
    }
    // As large as the stage, whatever this picture is reduced to: the page keeps them from one to the next.
    if (library_.settings().components) previewCovers_ = Covers(library_.open(), t, previewW_, previewH_, true);
    ++previewRev_;
}

std::vector<std::wstring> Host::LivePanelsAsked(const std::wstring &id, const theme::Theme &t, const std::wstring &query) const {
    const bool moving = Param(query, L"moving") == L"1", blending = Param(query, L"blending") == L"1";
    if (!moving && !blending) return {};
    const Division division = Divided(id, t);
    return live_.Panels(t, moving, blending, &division);
}

Division Host::Divided(const std::wstring &id, const theme::Theme &t) const {
    if (!library_.settings().components) return {};
    // With nothing under the lowest layer yet, divided as if there were: one more component under every layer, which
    // the pieces count as their `over` does, then back to the components there are.
    if (addingUnder_ && id == library_.open() && !t.layers.empty() && t.layers.front().over == 0) {
        theme::Theme under = t;
        for (theme::Layer &l : under.layers) ++l.over;
        Division d = DivisionOf(library_, id, under);
        for (Division::Cut &c : d.cuts) c.over = c.over ? c.over - 1 : 0;
        return d;
    }
    return DivisionOf(library_, id, t);
}

std::map<std::wstring, std::wstring> Host::Covers(const std::wstring &themeId, const theme::Theme &t, UINT width, UINT height, bool wall) {
    std::map<std::wstring, std::wstring> covers;
    if (t.layers.empty()) return covers;
    const std::wstring size = Format(L".png?w=%u&h=%u%s&k=", width, height, wall ? L"&wall=1" : L"") + Pictures::CoverKey(t);
    for (const auto &[instance, lowest] : pictures_.Covered(t))
        covers[instance] = L"cover/" + themeId + L"/" + std::to_wstring(lowest) + size;
    return covers;
}

void Host::Edited(bool ok, bool live, int seq) {
    // The page's controls show the state, so it goes before the picture, which takes longer.
    if (!ok || !live) {
        // Only once settings.ini says so: a refused save names the pictures it did before.
        // What a project no longer names is not the library's to lose: the project may take it back.
        if (ok && Save() && (!projects_.open() || library_.open() != projects_.id())) MovePictures();
        SendState();
    }
    if (ok) RenderPreview(live);
    SendPreview(seq);
}

void Host::Shape(const std::wstring &themeId, UINT width, UINT *height) const {
    // The display the theme is on in per-monitor mode, otherwise the main one.
    const MonitorInfo *shown = nullptr;
    for (const MonitorInfo &m : monitors_) {
        if (!shown && m.primary) shown = &m;
        const auto it = library_.settings().screens.find(m.key);
        if (library_.settings().monitorMode == MonitorMode::PerMonitor && it != library_.settings().screens.end() &&
            it->second == themeId) {
            shown = &m;
            break;
        }
    }
    *height = PictureHeight(library_.settings(), monitors_, shown, width);
}

std::wstring Host::SceneKey(const std::wstring &id, UINT *width, UINT *height, bool lock, bool audio, const WallpaperInfo **plugin,
                            std::wstring *family) {
    const std::wstring signature = library_.Edited(id).wallpaper;
    const WallpaperInfo *plugged = nullptr;
    bool web = false;
    for (const WallpaperInfo &w : library_.wallpapers()) {
        if (w.id == signature && w.kind == WallpaperKind::Plugin) plugged = &w;
        if (w.id == signature && w.kind == WallpaperKind::Web) web = true;
    }
    if (plugin) *plugin = plugged;
    // A plugin's program draws at one of a few widths, which the page scales to its own: one that
    // loads its whole room is not started again for every size the window passes through. So do a
    // web wallpaper's page and a scene's renderer.
    if (*width) {
        static constexpr UINT kWidths[] = {640, 960, 1280, 1600, 1920, 2560};
        UINT drawn = kWidths[std::size(kWidths) - 1];
        for (UINT w : kWidths)
            if (w >= *width) { drawn = w; break; }
        // In fours, so that the page's sizes of one shape, a pixel apart in height, come out the same.
        *height = std::max<UINT>(16, 4 * (UINT)std::lround((double)*height * drawn / *width / 4));
        *width = drawn;
    }
    // Only a plugin's program has a sign-in screen to show; it and a web wallpaper's page have sound to
    // play, and one that plays it is a preview of its own.
    lock = lock && plugged;
    audio = audio && (lock || web);
    const std::wstring before = id + (plugged ? L"/plugin/" : web ? L"/web/" : L"/"), after = std::wstring(lock ? L"/lock" : L"") + (audio ? L"/audio" : L"");
    if (family) *family = plugged || web ? before + L"*" + after : std::wstring();
    return before + std::to_wstring(*width) + L"x" + std::to_wstring(*height) + after;
}

void Host::LetGoAside::operator()(scene::Preview *preview) const {
    if (!preview) return;
    // The preview has a graphics device of its own, which nothing else uses once it is let go; its video's
    // Media Foundation objects are free-threaded, let go in the multithreaded apartment.
    try {
        std::thread([preview] {
            const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            delete preview;
            if (SUCCEEDED(com)) CoUninitialize();
        }).detach();
        return;
    } catch (const std::system_error &) {
        // No thread to be had: it is waited for here.
    }
    delete preview;
}

bool Host::SceneFrame(const std::wstring &id, UINT width, UINT height, const std::wstring &query, std::vector<uint8_t> *bytes,
                     std::wstring *bounds, std::wstring *headers, size_t *pictureBytes) {
    if (width < 16 || height < 16 || height > 2400) return false;
    const double time = wcstod(Param(query, L"t").c_str(), nullptr) / 1000;
    if (!std::isfinite(time) || time < 0 || time > 86400) return false;
    const bool motion = Param(query, L"motion") == L"1";
    const bool audio = Param(query, L"audio") == L"1";
    const auto signature=library_.Edited(id).wallpaper;
    const WallpaperInfo *plugged = nullptr;
    const UINT asked = width;
    std::wstring family;
    const auto key = SceneKey(id, &width, &height, Param(query, L"for") == L"lock", audio, &plugged, &family);
    // The open project's, whose picture has become a scene: the one being edited, not one of the library's.
    if (ProjectAnimated(id)) {
        *bounds = L"[]";
        return ProjectFrame(width, height, query, time, motion, bytes, headers, pictureBytes);
    }
    // The page was resized from the size `was` says: a plugin's program or a web wallpaper's page goes on as
    // it is, rather than starting again from nothing at this size, as long as the preview keeps its shape.
    if (const std::wstring was = Param(query, L"was"); !family.empty() && !was.empty() && !scenePreviews_.count(key)) {
        // "width,height", the height 0 where the page left it to the theme's shape.
        wchar_t *end = nullptr;
        const unsigned long w0 = wcstoul(was.c_str(), &end, 10), h0 = *end == L',' ? wcstoul(end + 1, nullptr, 10) : 0;
        UINT wasWidth = w0 ? (UINT)std::min<unsigned long>(w0, 3840) : 960, wasHeight = (UINT)std::min<unsigned long>(h0, 2400);
        if (!wasHeight) Shape(id, wasWidth, &wasHeight);
        const auto it = scenePreviews_.find(SceneKey(id, &wasWidth, &wasHeight, Param(query, L"for") == L"lock", audio));
        if (it != scenePreviews_.end() && it->second.family == family && it->second.width && it->second.height &&
            std::abs((double)it->second.height / it->second.width - (double)height / width) <= 0.01) {
            auto moved = scenePreviews_.extract(it);
            moved.key() = key;
            scenePreviews_.insert(std::move(moved));
        }
    }
    if (!scenePreviews_.count(key) && scenePreviews_.size() >= 2) {
        auto oldest=scenePreviews_.begin();
        for (auto it=scenePreviews_.begin();it!=scenePreviews_.end();++it) if (it->second.used < oldest->second.used) oldest=it;
        scenePreviews_.erase(oldest);
    }
    auto &entry=scenePreviews_[key]; entry.used=GetTickCount64();
    // It draws at the size it was started at; the page scales its frames to its own.
    if (!family.empty()) {
        entry.family = family;
        if (entry.width && entry.height) width = entry.width, height = entry.height;
    }
    std::wstring why;
    *pictureBytes = 0;
    // A picture with layers by themselves; and a plugin's still, where its engine is not to be started (still=1).
    if (const Division d = Divided(id, library_.Edited(id)); d.any() && !d.scene && (!d.plugin || Param(query, L"still") == L"1"))
        return StillFrame(id, width, height, query, &entry, bytes, headers);
    if (plugged)
        return PluginFrame(id, *plugged, width, height, asked, query, audio && EndsWith(key, L"/audio"), &entry, bytes, bounds,
                           headers, pictureBytes);
    for (const WallpaperInfo &w : library_.wallpapers())
        if (w.id == signature && w.kind == WallpaperKind::Web)
            return WebFrame(id, w, width, height, query, audio && EndsWith(key, L"/audio"), &entry, bytes, bounds, headers, pictureBytes);
    *pictureBytes = 0;
    if (entry.signature != signature) {
        if (!library_.stores().Store().LoadWallpaper(signature,&entry.wallpaper,nullptr) || entry.wallpaper.kind != WallpaperKind::Scene) return false;
        entry.plugin.reset();
        entry.preview.reset(new scene::Preview()); entry.signature=signature; entry.sent=false;
        // Its renderer's process is made aside: what the page asks meanwhile is answered, and the page's
        // still stays until the renderer has drawn.
        const ULONGLONG opening = GetTickCount64();
        entry.failed=!entry.preview->Open(entry.wallpaper,width,height,library_.settings().OverridesFor(id).wallpaperValues,&why,false,
                                          library_.settings().render.quality, scene::PiecesFor((int)width, (int)height, scene::kMaxPieces), true);
        if (entry.failed) ALOG(L"preview: scene %s could not start (%s)",signature.c_str(),why.c_str());
        else if (entry.preview->Arriving()) {
            entry.opened = opening;
            ALOG(L"preview: scene %s starts at %ux%u (%llu ms on this thread)", signature.c_str(), width, height, GetTickCount64() - opening);
        }
        scenegraph::Document document;
        entry.hears = library_.LoadScene(id, &document) && scenegraph::ReadsSound(document);
    }
    const auto &wallpaper=entry.wallpaper;
    const bool tooSlow = wallpaper.sceneFps == 0 && library_.settings().render.quality == RenderQuality::Auto;
    if (entry.failed || tooSlow || wallpaper.sceneLegacy || entry.preview->Still()) {
        if (StillFrame(id, width, height, query, &entry, bytes, headers)) return true;
        Picture still; const auto look=library_.Edited(id);
        if (pictures_.Wallpaper(wallpaper.id,look.fit,width,height,&still,id,look.focus,ParamSize(query, L"h", 0, 2400) == 0 ? Wall(width, height) : std::vector<Screen>())) *bytes=Bmp(still);
        *pictureBytes = bytes->size();
        return !bytes->empty();
    }
    return ScenePicture(id, query, time, motion, &entry, bytes, bounds, headers, pictureBytes);
}

bool Host::PluginFrame(const std::wstring &id, const WallpaperInfo &w, UINT width, UINT height, UINT asked, const std::wstring &query,
                       bool audio, SceneEntry *entry, std::vector<uint8_t> *bytes, std::wstring *bounds, std::wstring *headers,
                       size_t *pictureBytes) {
    *pictureBytes = 0;
    // Started again for another version of the plugin, which installs over the same wallpaper, and
    // not at all while it is turned off (settings.h `disabled_plugins`): its still shows then.
    const auto &off = library_.settings().disabledPlugins;
    const bool disabled = std::find(off.begin(), off.end(), w.id) != off.end();
    const std::wstring signature = w.id + L"|" + w.pluginVersion + (disabled ? L"|off" : L"");
    const skin::Values &given = library_.settings().OverridesFor(id).wallpaperValues;
    std::wstring why;
    if (entry->signature != signature) {
        const ULONGLONG used = entry->used;
        const std::wstring family = entry->family;
        *entry = SceneEntry{};
        entry->used = used;
        entry->family = family;
        entry->width = width;
        entry->height = height;
        entry->signature = signature;
        entry->wallpaper = w;
        entry->given = given;
        entry->plugin = std::make_unique<plugin::Preview>();
        if (disabled) {
            why = L"it is turned off";
            entry->failed = true;
        } else if (!library_.LoadPlugin(id, &entry->manifest)) {
            why = L"its plugin.xml cannot be read";
            entry->failed = true;
        } else {
            const std::wstring log = paths::UserDataDir() + L"\\plugin-" + w.id + L"-preview.log";
            entry->failed = !entry->plugin->Open(w, (int)width, (int)height, PreviewDpi(monitors_, height),
                                                 plugin::EngineValues(entry->manifest, given, nullptr, plugin::LibraryFilePath), log,
                                                 audio, &why);
        }
        if (entry->failed) ALOG(L"preview: plugin %s %s could not start (%s)", w.id.c_str(), w.pluginVersion.c_str(), why.c_str());
        else ALOG(L"preview: plugin %s %s draws %ux%u%s", w.id.c_str(), w.pluginVersion.c_str(), width, height, audio ? L" with sound" : L"");
    } else if (!entry->failed && entry->given != given) {
        entry->given = given;
        entry->plugin->SetValues(plugin::EngineValues(entry->manifest, given, nullptr, plugin::LibraryFilePath));
    }
    // Where the theme puts its parts, which the page moves them by; unchanged, nothing is written.
    // One slot per instance, in the order the program reports where it drew them (below).
    const std::vector<pluginipc::Part> slots = plugin::EngineParts(entry->manifest, given, (int)width, (int)height);
    if (!entry->failed) entry->plugin->SetParts(slots);
    // What the page shows: the lock screen, or the sign-in screen with its stand-in controls where the
    // page drew them (pluginipc.h kMock* in order, "x,y,w,h" apart by "_", in ten-thousandths of the
    // frame); and the pointer over it ("x,y,down", x -1 when it is outside).
    const bool credential = Param(query, L"phase") == L"credential";
    const std::wstring mock = credential ? Param(query, L"mock") : std::wstring();
    if (!entry->failed && (credential != entry->credential || mock != entry->mock)) {
        if (credential != entry->credential)
            ALOG(L"preview: plugin %s shows the %s", w.id.c_str(), credential ? L"sign-in screen" : L"lock screen");
        entry->credential = credential;
        entry->mock = mock;
        pluginipc::Rect rects[pluginipc::kMockSlots]{};
        uint32_t count = 0;
        for (size_t at = 0; count < pluginipc::kMockSlots && at < mock.size(); ++count) {
            size_t end = mock.find(L'_', at);
            if (end == std::wstring::npos) end = mock.size();
            int v[4] = {};
            if (Numbers(mock.substr(at, end - at), v, 4) == 4 && v[0] >= 0 && v[1] >= 0 && v[2] > 0 && v[3] > 0)
                rects[count] = {Part(v[0], width), Part(v[1], height), Part(v[2], width), Part(v[3], height)};
            at = end + 1;
        }
        entry->plugin->SetPhase(credential ? pluginipc::Phase::Credential : pluginipc::Phase::Lock, rects, count);
    }
    const std::wstring point = Param(query, L"point");
    if (!entry->failed && !point.empty() && point != entry->point) {
        entry->point = point;
        int v[3] = {-1, -1, 0};
        Numbers(point, v, 3);
        const bool in = v[0] >= 0 && v[1] >= 0;
        entry->plugin->Point(in ? Part(v[0], width) : -1, in ? Part(v[1], height) : -1, v[2] != 0);
    }
    // Its music, when heard, falls silent while another program makes sound, as on the logon screen
    // (previewyield.h, pluginipc.h Command::soundLevel); its voice goes on (Command::voiceLevel).
    if (!entry->failed && audio && library_.settings().audio.musicYields) {
        previewYield_.Want();
        entry->plugin->SetSoundLevel(previewYield_.Level());
    }
    if (!entry->failed && entry->plugin->Failed(&why)) {
        entry->failed = true;
        ALOG(L"preview: plugin %s stopped (%s)", w.id.c_str(), why.c_str());
    }
    // What the logon screen shows when the program cannot draw: the theme's still. On the sign-in
    // screen, the page's sketch alone, as Windows' own screen would show without the program.
    if (entry->failed) {
        if (credential) return false;
        // In its pieces, where components lie between its layers.
        if (StillFrame(id, width, height, query, entry, bytes, headers)) return true;
        Picture still;
        const theme::Theme look = library_.Edited(id);
        if (pictures_.Wallpaper(w.id, look.fit, width, height, &still, id, look.focus)) *bytes = Bmp(still);
        *pictureBytes = bytes->size();
        return !bytes->empty();
    }
    // A frame drawn before the program was told what the page now shows is not shown in its place.
    bool fresh = false;
    const plugin::Layers *f = entry->plugin->Frame(&fresh, &why);
    if (!f || !f->current || f->back.empty()) return false;
    // Where the program drew the theme's parts, in the page's pixels, for it to mark and move them as
    // a scene's layers: the wallpaper's, by the instance in each slot -- a part held more than once
    // has a slot for each, and the page selects and moves them by instance.
    {
        json::Writer b;
        b.BeginArray();
        const double k = f->width > 0 && asked > 0 ? (double)asked / f->width : 1.0;
        for (size_t i = 0; i < slots.size() && i < pluginipc::kPartSlots; ++i) {
            const pluginipc::Rect &r = f->drawn[i];
            if (r.w <= 0 || r.h <= 0) continue;
            const std::wstring instance = FromUtf8(std::string(slots[i].id, strnlen(slots[i].id, sizeof(slots[i].id))));
            b.BeginObject().Member(L"instance", L"wallpaper").Member(L"key", instance).Member(L"screen", 0);
            b.Member(L"left", r.x * k).Member(L"top", r.y * k).Member(L"right", (r.x + r.w) * k).Member(L"bottom", (r.y + r.h) * k);
            b.EndObject();
        }
        b.EndArray();
        *bounds = b.text();
    }
    // The page asks more often than the program draws: a frame already sent is not sent again, and
    // the page asks again shortly (X-Scene-Same, with nothing else).
    if (!fresh && entry->sent) {
        *headers = kSameFrame;
        return true;
    }
    entry->sent = true;
    // Its memory is the program's own until the next call, and is read before this returns.
    if (SharedFrame(id, query, std::shared_ptr<const plugin::Layers>(std::shared_ptr<void>(), f), credential, entry, headers)) {
        *bytes = std::exchange(frameAside_, {}).make();
        return true;
    }
    const UINT fw = (UINT)f->width, fh = (UINT)f->height;
    const auto box = [&](const RECT &r) {
        return Format(L"%.5f,%.5f,%.5f,%.5f", (double)r.left / fw, (double)r.top / fh, (double)r.right / fw, (double)r.bottom / fh);
    };
    if (credential) {
        // The characters over nothing, cut to where they are, for the page to lay over its sketch.
        const RECT r = Visible(f->back.data(), fw, fh);
        *bytes = AlphaBmp(f->back.data(), fw, fh, r);
        *headers = L"X-Scene-Box: " + box(r);
        return true;
    }
    // The characters again, alone, for the page to lay over the components: as dark as the theme's
    // brightness makes the frame under them, and not blurred (presenter.cpp). After the frame in the
    // same response, so that the two are always of one frame.
    std::vector<uint8_t> front;
    RECT r{};
    if (!f->front.empty()) {
        r = Visible(f->front.data(), fw, fh);
        front = AlphaBmp(f->front.data(), fw, fh, r);
        const size_t at = sizeof(BITMAPFILEHEADER) + sizeof(BITMAPV5HEADER);
        if (front.size() > at) ApplyBrightness(front.data() + at, (front.size() - at) / 4, 4, library_.Edited(id).brightness);
    }
    // The frame as a canonical bitmap, its header put before the pixels as they were read back,
    // copied once: at the lock screen preview's size each frame is fifteen megabytes.
    uint8_t header[bitmap::kHeaderBytes];
    if (!bitmap::MakeHeader(f->width, f->height, header)) return false;
    bytes->clear();
    bytes->reserve(sizeof(header) + f->back.size() + front.size());
    bytes->insert(bytes->end(), header, header + sizeof(header));
    bytes->insert(bytes->end(), f->back.begin(), f->back.end());
    *pictureBytes = bytes->size();
    if (!front.empty()) {
        *headers = Format(L"X-Scene-Front: %zu ", bytes->size()) + box(r);
        bytes->insert(bytes->end(), front.begin(), front.end());
    }
    return true;
}

bool Host::WebFrame(const std::wstring &id, const WallpaperInfo &w, UINT width, UINT height, const std::wstring &query, bool audio,
                    SceneEntry *entry, std::vector<uint8_t> *bytes, std::wstring *bounds, std::wstring *headers,
                    size_t *pictureBytes) {
    *pictureBytes = 0;
    *bounds = L"[]";
    // Started again for another version of the wallpaper, which installs over the same id.
    const std::wstring signature = w.id + L"|" + w.sha256;
    const skin::Values &given = library_.settings().OverridesFor(id).wallpaperValues;
    std::wstring why;
    if (entry->signature != signature) {
        const ULONGLONG used = entry->used;
        const std::wstring family = entry->family;
        *entry = SceneEntry{};
        entry->used = used;
        entry->family = family;
        entry->width = width;
        entry->height = height;
        entry->signature = signature;
        entry->wallpaper = w;
        entry->given = given;
        entry->web = std::make_unique<WebPreview>();
        // Laid out as on the main display, at the preview's size; a small preview of a large display,
        // which would be laid out below half a pixel to a CSS pixel and could not start (web::Host::Start),
        // as on a display of half the preview's size in CSS pixels.
        const float scale = std::max(0.5f, (float)PreviewDpi(monitors_, height) / 96.0f);
        if (!library_.LoadWeb(id, &entry->webDocument)) {
            why = L"its settings.xml cannot be read";
            entry->failed = true;
        } else {
            entry->failed = !entry->web->Open(w, entry->webDocument, given, (int)width, (int)height, scale, &why);
        }
        if (entry->failed) ALOG(L"preview: web wallpaper %s could not start (%s)", w.id.c_str(), why.c_str());
        else ALOG(L"preview: web wallpaper %s starts at %ux%u", w.id.c_str(), width, height);
    } else if (!entry->failed && entry->given != given) {
        entry->given = given;
        // Other files than web.exe was handed: it starts again with them, from the next frame asked for.
        if (!entry->web->SetValues(given)) {
            entry->signature.clear();
            *headers = kSameFrame;
            return true;
        }
    }
    // The pointer over the frame, "x,y,down" in ten-thousandths of it, x -1 outside it: what the page
    // passes on of it, which the lock-screen preview does.
    const std::wstring point = Param(query, L"point");
    if (!entry->failed && !point.empty() && point != entry->point) {
        entry->point = point;
        int v[3] = {-1, -1, 0};
        Numbers(point, v, 3);
        const bool in = v[0] >= 0 && v[1] >= 0;
        entry->web->Point(in ? v[0] / 10000.0f : -1.0f, in ? v[1] / 10000.0f : -1.0f, v[2] != 0);
    }
    if (!entry->failed && entry->web->Failed(&why)) {
        entry->failed = true;
        ALOG(L"preview: web wallpaper %s stopped (%s)", w.id.c_str(), why.c_str());
    }
    // Looked at again: a page paused while nobody looked (WM_TIMER) goes on.
    if (!entry->failed) entry->web->SetPaused(false);
    // A page that listens to what plays hears what this computer plays, as the spectra in the
    // previews do and as the logon screen gives it what it hears.
    if (!entry->failed && entry->web->Listens()) {
        float rate = 0.0f;
        if (!live_.Channels(web::kHearingSamples, &heardLeft_, &heardRight_, &rate)) heardLeft_.clear(), heardRight_.clear();
        entry->web->Listen(heardLeft_.data(), heardRight_.data(), heardLeft_.size(), rate);
    }
    // What plays, for its media listeners: in the lock-screen preview (`for=lock`) as the logon
    // screen tells it, while the settings' Media switch is on; not given in the theme page's.
    if (!entry->failed) {
        data::Picture cover;
        bool read = true;
        const bool lock = Param(query, L"for") == L"lock" && library_.settings().media;
        const data::Media media = lock ? previewMedia_.Get(true, &read, &cover) : data::Media{};
        FILETIME utc{};
        GetSystemTimeAsFileTime(&utc);
        entry->web->SetMedia(playing_.Json(lock, media, cover, (uint64_t)utc.dwHighDateTime << 32 | utc.dwLowDateTime));
    }
    // Its sound, when the theme's music is the wallpaper's own: at the theme's music volume under the
    // settings' volumes, whether or not the logon screen's sound is on, which the preview's own switch
    // stands in for. Once the lock-screen preview has been woken (`woke`) it stops, as the logon
    // screen's fades out over the wake and the page ends.
    if (audio) {
        const music::Music m = library_.Music(id);
        AudioSettings heard = library_.settings().audio;
        heard.enabled = true;
        const bool woke = Param(query, L"woke") == L"1";
        float gain = !entry->failed && !woke && m.source == music::Source::Video ? MusicGain(heard, m.volume) : 0.0f;
        // Silent while another program makes sound, as the logon screen's is (previewyield.h).
        if (gain > 0.0f && heard.musicYields) {
            previewYield_.Want();
            gain *= previewYield_.Level();
        }
        if (!entry->web->Hear(gain, &why) && !entry->unheard) {
            entry->unheard = true;
            ALOG(L"preview: web wallpaper %s cannot be heard (%s)", w.id.c_str(), why.c_str());
        }
    }
    // What the logon screen shows when the page cannot draw: the theme's still.
    if (entry->failed) {
        Picture still;
        const theme::Theme look = library_.Edited(id);
        if (pictures_.Wallpaper(w.id, look.fit, width, height, &still, id, look.focus)) *bytes = Bmp(still);
        *pictureBytes = bytes->size();
        return !bytes->empty();
    }
    // Until the page has drawn, and between its frames, the page asks again shortly; the still shows.
    bool fresh = false;
    const auto taken = std::make_shared<plugin::Layers>();
    plugin::Layers &frame = *taken;
    if (!entry->web->Pixels(&frame.back, &frame.width, &frame.height, &fresh, &why) || !fresh) {
        bytes->clear();
        *headers = kSameFrame;
        return true;
    }
    // Where the page takes clicks, for the lock-screen preview to give it those there and wake elsewhere.
    std::wstring regionsHeader;
    const std::vector<float> regions = entry->web->Regions();
    if (!regions.empty()) {
        std::wstring list;
        for (size_t i = 0; i + 3 < regions.size(); i += 4)
            list += (list.empty() ? L"" : L",") + Format(L"[%.5f,%.5f,%.5f,%.5f]", regions[i], regions[i + 1], regions[i + 2], regions[i + 3]);
        regionsHeader = L"X-Web-Regions: [" + list + L"]";
    }
    // Through memory shared with the page, as a plugin's frames go (SharedFrame says why): a frame of a
    // large window's lock-screen preview is some fifteen megabytes, which a resource response and a
    // bitmap's decoding would take several frames' time over.
    if (SharedFrame(id, query, taken, false, entry, headers)) {
        if (!regionsHeader.empty()) *headers += L"\r\n" + regionsHeader;
        return true;
    }
    *bytes = bitmap::Build(frame.width, frame.height, frame.back.data(), frame.back.size());
    *pictureBytes = bytes->size();
    *headers = regionsHeader;
    return true;
}

// Tens of megabytes a second do not go well through a resource response, whose stream WebView2
// reads at a fraction of that rate (a 2560 x 1440 frame and its front took about 70 ms), and a
// bitmap is then decoded again on the page's side. So a plugin's frames, a web wallpaper's and a
// scene's go through memory the page shares, made once for the entry and handed to the page with a
// token; the response only says where in it the frame is, and the page puts the pixels on a canvas as
// they are. It holds the frame's pixels and after them its front's (a plugin's characters) or a scene's pieces, which
// the page lays its components between (media.tsx ScenePiece). The page
// reads it while it handles the response and asks for the next frame only after, and this writes into
// it only while answering one.
// What is put there is made of the frame on a thread of its own (framepixels.h), from which the answer comes: at the
// size of a display it takes some ten milliseconds, sixty times a second, which the window and the components'
// pictures would wait for.
bool Host::SharedFrame(const std::wstring &id, const std::wstring &query, const std::shared_ptr<const plugin::Layers> &f, bool credential, SceneEntry *entry,
                       std::wstring *headers, bool looked) {
    if (entry->unshared || f->width <= 0 || f->height <= 0) return false;
    const theme::Theme t = library_.Edited(id);
    FrameLook look;
    look.brightness = t.brightness;
    look.blur = t.blur;
    if (ParamSize(query, L"h", 0, 2400) == 0) look.wall = Wall((UINT)f->width, (UINT)f->height);
    look.has = looked;
    look.characters = credential;
    // A plugin's picture comes whole, and with it how far each of its layers covers it.
    if (!credential && !f->cover[0].empty()) look.coverings = Divided(id, t).Coverings();
    const size_t wanted = FrameRoom(*f, look);
    // Pieces grow and shrink as what is in them moves: in steps, so that this is seldom.
    if (entry->shared.size < wanted && !SharePixels(wanted, (size_t)f->width * f->height * 4, &entry->shared)) {
        entry->unshared = true;
        return false;
    }
    if (!entry->pace || !entry->pace->Of((UINT)f->width, (UINT)f->height)) entry->pace = std::make_shared<Pace>(L"the wallpaper of " + id);
    frameAside_.pace = entry->pace;
    frameAside_.width = (UINT)f->width, frameAside_.height = (UINT)f->height;
    frameAside_.memory = entry->shared;
    frameAside_.make = [f, look = std::move(look), at = entry->shared.at, token = entry->shared.token] {
        const std::string said = LayFrame(*f, look, token, at);
        return std::vector<uint8_t>(said.begin(), said.end());
    };
    *headers = kSharedFrame;
    return true;
}

bool Host::SharePixels(size_t size, size_t step, SharedBody *out) {
    if (pixelsUnshared_ || !env_ || !view_) return false;
    size = (size + step - 1) / step * step;
    ComPtr<ICoreWebView2Environment12> env;
    ComPtr<ICoreWebView2_17> view;
    SharedBody made;
    made.token = ++sharedTokens_;
    made.size = size;
    const std::wstring said = Format(L"{\"sceneFrames\":%d}", made.token);
    if (FAILED(env_.As(&env)) || FAILED(view_.As(&view)) || FAILED(env->CreateSharedBuffer(size, &made.buffer)) ||
        FAILED(made.buffer->get_Buffer(&made.at)) || !made.at ||
        FAILED(view->PostSharedBufferToScript(made.buffer.Get(), COREWEBVIEW2_SHARED_BUFFER_ACCESS_READ_ONLY, said.c_str()))) {
        pixelsUnshared_ = true;
        ALOG(L"preview: memory cannot be shared with the page -- frames go as bitmaps");
        return false;
    }
    *out = std::move(made);
    return true;
}

bool Host::StillFrame(const std::wstring &id, UINT width, UINT height, const std::wstring &query, SceneEntry *entry, std::vector<uint8_t> *bytes,
                      std::wstring *headers) {
    const theme::Theme t = library_.Edited(id);
    const Division division = Divided(id, t);
    if (!division.any()) return false;
    entry->still = true;
    const std::shared_ptr<const Parts> parts =
        pictures_.PlacedParts(t, id, division, width, height, ParamSize(query, L"h", 0, 2400) == 0 ? Wall(width, height) : std::vector<Screen>());
    if (!parts) return false;
    // The page has it: each change of a component asks for it again.
    if (entry->stillSent == parts && entry->shared.at && Param(query, L"fresh") != L"1") {
        const std::string same = "{\"same\":true}";
        bytes->assign(same.begin(), same.end());
        *headers = kSharedFrame;
        return true;
    }
    const auto given = std::make_shared<plugin::Layers>();
    plugin::Layers &f = *given;
    f.width = (int)width;
    f.height = (int)height;
    f.back = parts->back.bgra;
    for (const Picture &p : parts->pieces) {
        scene::PiecePixels piece;
        // Light alone has no cover to be seen by.
        Picture seen = p;
        for (size_t i = 0; i < seen.bgra.size(); i += 4) seen.bgra[i + 3] = *std::max_element(&seen.bgra[i], &seen.bgra[i] + 4);
        piece.area = Visible(seen.bgra.data(), width, height);
        const size_t row = (size_t)(piece.area.right - piece.area.left) * 4;
        for (LONG y = piece.area.top; y < piece.area.bottom; ++y) {
            const uint8_t *from = &p.bgra[((size_t)y * width + piece.area.left) * 4];
            piece.bgra.insert(piece.bgra.end(), from, from + row);
        }
        f.pieces.push_back(std::move(piece));
    }
    if (!SharedFrame(id, query, given, false, entry, headers, true)) return false;
    entry->stillSent = parts;
    return true;
}

bool Host::SceneInputs(const std::wstring &id, double time, SceneEntry *entry, scene::Inputs *input) {
    // What plays is read anew after a while in which nothing asked; until it is known, the scene goes on
    // with what was known before, and one that has drawn nothing yet waits for it.
    bool known = false;
    data::Snapshot snapshot;
    snapshot.media = previewMedia_.Get(library_.settings().media, &known);
    if (known) entry->media = snapshot.media;
    else if (entry->sent) snapshot.media = entry->media;
    else return false;
    snapshot.battery = data::ReadBattery();
    FILETIME utc{};
    GetSystemTimeAsFileTime(&utc);
    scene::SetData(&input->data, snapshot, ((uint64_t)utc.dwHighDateTime << 32) | utc.dwLowDateTime);
    input->data.time = time;
    const theme::Theme t = library_.Edited(id);
    input->framing = {t.fit, t.focus};
    input->pieces = Divided(id, t).Layers();
    return true;
}

bool Host::ScenePicture(const std::wstring &id, const std::wstring &query, double time, bool motion, SceneEntry *entry,
                        std::vector<uint8_t> *bytes, std::wstring *bounds, std::wstring *headers, size_t *pictureBytes) {
    entry->still = !motion;
    entry->preview->SetValues(library_.settings().OverridesFor(id).wallpaperValues);
    scene::Inputs input;
    if (!SceneInputs(id, time, entry, &input)) {
        *headers = kSameFrame;
        return true;
    }
    // A picture of the whole wall holds what the scene places by the display on its displays.
    if (ParamSize(query, L"h", 0, 2400) == 0) input.framing.displays = WallAreas();
    if (entry->hears && motion) SceneSound(entry, time, false, &input.data);
    std::wstring why;
    bool fresh = false;
    const std::shared_ptr<const plugin::Layers> f = entry->preview->Newest(input, motion, &fresh, &why);
    // Said once it has drawn: a renderer whose process was made but stopped at once says only that it stopped.
    if (entry->opened && f) {
        ALOG(L"preview: scene %s's renderer runs, its first frame %llu ms after it was asked for", entry->wallpaper.id.c_str(),
             GetTickCount64() - entry->opened);
        entry->opened = 0;
    }
    if (!f) {
        if (entry->preview->Failed(&why)) {
            entry->failed = true;
            ALOG(L"preview: scene %s stopped (%s)", entry->wallpaper.id.c_str(), why.c_str());
            return false;
        }
        // Starting: the page asks again shortly, its still showing meanwhile.
        *headers = kSameFrame;
        return true;
    }
    // One sent already is sent again only to a page that asks for a single picture and has it whole.
    if (!fresh && entry->sent && (motion || !f->current)) {
        *headers = kSameFrame;
        return true;
    }
    entry->sent = true;
    // A scene has no parts to drag: its settings are all the user changes.
    *bounds = L"[]";
    if (!SharedFrame(id, query, f, false, entry, headers)) {
        *bytes = WholeBitmap(*f);
        *pictureBytes = bytes->size();
    }
    // A single picture drawn before the change it was asked for after: the next is on its way.
    if (!motion && !f->current) *headers += (headers->empty() ? L"" : L"\r\n") + std::wstring(kMoreFrames);
    return true;
}

}  // namespace app
