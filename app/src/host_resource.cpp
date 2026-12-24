// What the page fetches from its own origin (OnResource): its files, and the pictures, frames and data
// drawn for it, answered at once, later from a thread of their own, or through memory shared with the page.
#include "host.h"
#include "host_shared.h"

#include <shlwapi.h>
#include <wrl.h>

#include <algorithm>
#include <cstring>
#include <optional>
#include <utility>

#include "animelogon/alc.h"
#include "animelogon/alcrender.h"
#include "animelogon/bitmap.h"
#include "animelogon/blur.h"
#include "animelogon/components.h"
#include "animelogon/files.h"
#include "animelogon/i18n.h"
#include "animelogon/log.h"
#include "animelogon/paths.h"
#include "animelogon/plugin.h"
#include "animelogon/secure.h"
#include "animelogon/text.h"
#include "animelogon/theme.h"
#include "animelogon/version.h"

#include "bodystream.h"
#include "examples.h"
#include "framepixels.h"
#include "placesearch.h"
#include "resources.h"

using Microsoft::WRL::ComPtr;
using namespace animelogon;

namespace app {

namespace {

// The program's icon at `px` pixels as a PNG, for the page's title bar: the icon file's own
// drawing for that size (res/animelogon.ico redraws the small ones), with its transparency.
std::vector<uint8_t> IconPng(int px) {
    HICON icon = (HICON)LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(ANIMELOGON_ICON_ID), IMAGE_ICON, px, px, 0);
    if (!icon) return {};
    ICONINFO info{};
    std::vector<uint8_t> png;
    if (GetIconInfo(icon, &info) && info.hbmColor) {
        Picture p;
        p.width = p.height = px;
        p.bgra.resize((size_t)px * px * 4);
        BITMAPINFO bi{};
        bi.bmiHeader = {sizeof(BITMAPINFOHEADER), px, -px, 1, 32, BI_RGB};
        HDC dc = GetDC(nullptr);
        const int rows = GetDIBits(dc, info.hbmColor, 0, px, p.bgra.data(), &bi, DIB_RGB_COLORS);
        ReleaseDC(nullptr, dc);
        if (rows == px) {
            for (size_t i = 0; i < p.bgra.size(); i += 4)
                for (int c = 0; c < 3; ++c) p.bgra[i + c] = (uint8_t)(p.bgra[i + c] * p.bgra[i + 3] / 255);
            png = Png(p);
        }
    }
    if (info.hbmColor) DeleteObject(info.hbmColor);
    if (info.hbmMask) DeleteObject(info.hbmMask);
    DestroyIcon(icon);
    return png;
}

// What a picture of one component over nothing is to be laid over the page's wallpaper with, as a header
// (X-Part-Blend: CSS's mix-blend-mode), where that is not as any picture is.
std::wstring BlendHeader(skin::Blend blend) {
    return blend == skin::Blend::Normal ? L"" : std::wstring(L"\r\nX-Part-Blend: ") + skin::CssName(blend);
}

// A picture's glass as a header for the page (X-Part-Glass): the picture's size and the glass, as JSON,
// and what covers the glass that is under a layer.
std::wstring GlassHeader(const std::vector<Glass> &glasses, UINT width, UINT height, const std::map<std::wstring, std::wstring> &covers = {}) {
    if (glasses.empty()) return L"";
    json::Writer w;
    w.BeginObject().Member(L"width", (int)width).Member(L"height", (int)height);
    WriteCovers(w, covers);
    w.Key(L"glass").BeginArray();
    for (const Glass &g : glasses) WriteGlass(w, g);
    w.EndArray().EndObject();
    return w.text();
}

// The header a request for a picture carries when the page takes a large body through shared memory
// (Host::ShareMemory), and how large a body goes so: below it, a response's body passes quickly enough.
constexpr const wchar_t *kShareBodyHeader = L"X-Share-Body";
constexpr size_t kSharedBodyBytes = 1u << 20;
// A body made here and copied into that memory is copied here when it is smaller than this, about a millisecond's
// copy, and handed to the page at once; a larger one on a thread of its own, handed over once this thread is free.
constexpr size_t kCopiedHereBytes = 4u << 20;

}  // namespace

void Host::OnResource(ICoreWebView2WebResourceRequestedEventArgs *args) {
    ComPtr<ICoreWebView2WebResourceRequest> request;
    LPWSTR raw = nullptr;
    if (FAILED(args->get_Request(&request)) || FAILED(request->get_Uri(&raw)) || !raw) return;
    std::wstring uri = raw;
    CoTaskMemFree(raw);
    if (uri.compare(0, wcslen(kOrigin), kOrigin) != 0) return;
    std::wstring path = uri.substr(wcslen(kOrigin)), query;
    const size_t q = path.find(L'?');
    if (q != std::wstring::npos) {
        query = path.substr(q + 1);
        path.resize(q);
    }

    // The page asks for a large picture to come through shared memory (ShareBody) with this header.
    const auto shareable = [&request] {
        ComPtr<ICoreWebView2HttpRequestHeaders> asked;
        BOOL there = FALSE;
        return SUCCEEDED(request->get_Headers(&asked)) && SUCCEEDED(asked->Contains(kShareBodyHeader, &there)) && there;
    };
    std::vector<uint8_t> body;
    std::wstring streamed;  // a file sent as it is read, rather than read into `body` first
    std::function<std::vector<uint8_t>()> later;  // makes the body on a thread of its own instead (AnswerLater)
    size_t laterBytes = 0;                         // and how large it will be, when that is known
    std::function<std::vector<uint8_t>()> drawLater;  // a picture of a theme to be drawn aside (DrawLater)
    std::wstring drawKey;                             // and which picture it is
    const Picture *bmp = nullptr;                  // a picture to go as a BMP file, made once it is known how (below)
    std::wstring type;
    std::wstring sceneBounds;
    std::wstring sceneHeaders;  // a plugin's frame's own (PluginFrame)
    std::wstring partBox;  // X-Part-Box: where a lone panel is, in fractions of the picture
    std::wstring glassHeader;  // X-Part-Glass: the glass of a picture of components over nothing (GlassHeader)
    std::wstring liveHeaders;  // a live component's (lock/<theme>/live/...)
    bool liveSame = false;     // and it is as it was last sent: 204
    Picture p;
    if (WebFile(path, &body, &type)) {
        // One of the page's own files. The page itself goes out in the language chosen, so that
        // its first paint is in it (app/web/src/i18n.ts reads data-lang).
        if (type.rfind(L"text/html", 0) == 0) {
            std::string html(body.begin(), body.end());
            const std::string from = "<html lang=\"zh-CN\">";
            const size_t at = html.find(from);
            if (at != std::string::npos) {
                const i18n::Lang lang = i18n::Current();
                html.replace(at, from.size(), "<html lang=\"" + ToUtf8(i18n::Locale(lang)) + "\" data-lang=\"" + ToUtf8(i18n::Tag(lang)) + "\">");
                body.assign(html.begin(), html.end());
            }
        }
    } else if (path.rfind(L"scene/",0) == 0 && EndsWith(path,L".bmp") && !IsIconic(hwnd_)) {
        const auto id=path.substr(6,path.size()-10);
        if (library_.Entry(id)) {
            const UINT width=ParamSize(query,L"w",960,3840); UINT height=ParamSize(query,L"h",0,2400);
            const bool shaped = height == 0;
            if (shaped) Shape(id,width,&height);
            int frameW = 0, frameH = 0;
            size_t picture = 0;
            if (SceneFrame(id, width, height, query, &body, &sceneBounds, &sceneHeaders, &picture) && picture <= body.size() &&
                bitmap::ReadSize(body.data(), picture, picture, &frameW, &frameH)) {
                // At the theme's brightness and blur, as the logon screen draws the scene, each display
                // of a wall on its own; the frame's own size is the one its header gives.
                const theme::Theme t = library_.Edited(id);
                uint8_t *pixels = body.data() + bitmap::kHeaderBytes;
                ApplyBrightness(pixels, (size_t)frameW * frameH, 4, t.brightness);
                BlurWallpaper(pixels, (UINT)frameW, (UINT)frameH, t.blur,
                              shaped ? Wall((UINT)frameW, (UINT)frameH) : std::vector<Screen>());
            }
        }
        type = sceneHeaders.rfind(kSharedFrame, 0) == 0 ? L"application/json" : L"image/bmp";
    } else if (path == L"places" || path == L"places/near") {
        // A <place> control's search as the person types, and the place typed coordinates are at
        // (placesearch.h), named in the interface language.
        std::string text;
        if (PlacesAnswer(places::List::Installed(), path, query, i18n::Tag(i18n::Current()), &text)) body.assign(text.begin(), text.end());
        type = L"application/json";
    } else if (path == L"preview") {
        // preview?r=&level=: of the components on that level, where the wallpaper is divided.
        if (const size_t level = (size_t)wcstoul(Param(query, L"level").c_str(), nullptr, 10); level < previewBytes_.size()) body = previewBytes_[level];
        type = previewLayer_ ? L"image/png" : L"image/bmp";
    } else if (path == L"snapshot") {
        // Handed over once: the page keeps what it fetched, and the memory goes with it.
        body.swap(snapshot_);
        snapshot_.clear();
        type = L"image/png";
    } else if (path.rfind(L"lift/", 0) == 0) {
        // A component lifted out of the open theme's picture, so that a drag on the page can move
        // its pixels at once (app/web/src/preview.ts):
        //   lift/without/<instance>  the picture as the stage shows it, without that component
        //   lift/only/<instance>     the component alone over nothing
        //   lift/below/<instance>    the picture with only the components drawn under it
        //   lift/above/<instance>    the components drawn over it, alone over nothing
        // The page lays them over each other -- the component between the two last where others are
        // drawn over it -- until the drag ends and the picture is drawn again.
        const std::wstring rest = path.substr(5);
        const size_t slash = rest.find(L'/');
        const std::wstring what = slash == std::wstring::npos ? L"" : rest.substr(0, slash);
        const std::wstring id = slash == std::wstring::npos ? L"" : rest.substr(slash + 1);
        const bool alone = what == L"only" || what == L"above";
        const bool layer = alone || previewLayer_;
        const bool known = what == L"without" || what == L"only" || what == L"below" || what == L"above";
        if (known && !library_.open().empty() && previewW_ >= 16 && previewH_ >= 16) {
            theme::Theme t = library_.Edited(library_.open());
            size_t at = t.components.size();
            for (size_t n = 0; n < t.components.size(); ++n)
                if (t.components[n].id == id && t.components[n].visible) at = n;
            for (size_t n = 0; n < t.components.size(); ++n) {
                const bool kept = what == L"only" ? n == at : what == L"without" ? n != at : what == L"below" ? n < at : n > at;
                if (!kept) t.components[n].visible = false;
            }
            const std::vector<Screen> wall = Wall(previewW_, previewH_);
            // Where the wallpaper is divided, of those on its level: the others stay as they are.
            const Division division = Divided(library_.open(), t);
            const size_t level = division.LevelOf(at);
            // The component itself whole: the page covers it where it moves to (cover/, below).
            if (what == L"only" && !division.any()) t.layers.clear();
            // As the stage shows it: without the panels the page draws moving (RenderPreview).
            if (at < t.components.size() &&
                pictures_.Theme(t, previewW_, previewH_, layer ? Draw::ComponentsOnly : Draw::Everything, &p, nullptr, &wall,
                                L"", nullptr, library_.open(), what == L"only" ? nullptr : &previewMoving_, nullptr, true, division.any() ? &level : nullptr)) {
                if (layer) body = Png(p);
                else bmp = &p;
            }
        }
        type = layer ? L"image/png" : L"image/bmp";
    } else if (path.rfind(L"component/", 0) == 0) {
        // The component library's pictures of a component:
        //   component/<id>.bmp?w=       it alone with its samples on a display w wide (16:9), cut to
        //                               what it draws, its transparency kept
        //   component/<id>/layer.png?w=&h=  it alone over nothing where it places itself on a display
        //                               that size: the theme page's stage, before it is added
        //   component/<id>/preview.bmp  the picture its author gave (<meta preview>)
        const std::wstring rest = path.substr(10);
        const size_t slash = rest.find(L'/');
        const std::wstring id = slash == std::wstring::npos ? (EndsWith(rest, L".bmp") ? rest.substr(0, rest.size() - 4) : L"")
                                                            : rest.substr(0, slash);
        const std::wstring what = slash == std::wstring::npos ? L"" : rest.substr(slash + 1);
        const auto entry = std::find_if(library_.components().begin(), library_.components().end(),
                                        [&](const ComponentEntry &c) { return c.id == id; });
        type = L"image/bmp";
        if (entry == library_.components().end()) {
        } else if (what == L"preview.bmp") {
            const std::wstring file = entry->preview.empty() ? L"" : alc::ImageFile(ComponentDir(id), entry->preview);
            std::wstring why;
            if (!file.empty() && secure::IsTrusted(file, &why)) streamed = file;
        } else if (what == L"layer.png") {
            const UINT w = ParamSize(query, L"w", 960, 3840), h = ParamSize(query, L"h", 540, 3840);
            if (pictures_.Component(id, w, h, &p)) body = Png(p);
            type = L"image/png";
        } else if (what.empty()) {
            const UINT w = ParamSize(query, L"w", 1280, 2560), h = std::max(1u, w * 9 / 16);
            if (pictures_.Component(id, w, h, &p)) {
                RECT box = Visible(p.bgra.data(), w, h);
                // A little room round what it draws, so that a shadow or a glow is not cut.
                const LONG pad = (LONG)(h / 60);
                if (!IsRectEmpty(&box)) box = {std::max(0L, box.left - pad), std::max(0L, box.top - pad),
                                               std::min((LONG)w, box.right + pad), std::min((LONG)h, box.bottom + pad)};
                body = AlphaBmp(p.bgra.data(), w, h, box);
            }
        }
    } else if (path.rfind(L"thumb/", 0) == 0 && EndsWith(path, L".bmp")) {
        const std::wstring id = path.substr(6, path.size() - 10);
        if (library_.Entry(id)) {
            const UINT w = ParamSize(query, L"w", 384, 1920);
            UINT h = 0;
            Shape(id, w, &h);
            const std::vector<Screen> wall = Wall(w, h);
            const theme::Theme t = library_.Edited(id);
            // With moving=1 or blending=1, without the panels the page draws from frames over it
            // (moving/<theme>.json).
            std::vector<std::wstring> unseen;
            if (wall.empty() && library_.settings().components) unseen = LivePanelsAsked(id, t, query);
            const Draw draw = library_.settings().components ? Draw::Everything : Draw::WallpaperOnly;
            // Drawn on a thread of its own (DrawLater); the same picture asked for again meanwhile, as it is at each new
            // minute, or with the theme changed again, is drawn once, as it is then.
            if (std::function<bool(Picture *)> drawing = pictures_.ThemeAside(t, w, h, draw, wall, id, unseen)) {
                drawLater = [drawing = std::move(drawing)] {
                    Picture drawn;
                    return drawing(&drawn) ? Bmp(drawn) : std::vector<uint8_t>();
                };
                drawKey = path + L"?w=" + std::to_wstring(w) + (unseen.empty() ? L"" : L"&moving=" + Param(query, L"moving") + L"&blending=" + Param(query, L"blending"));
            } else if (pictures_.Theme(t, w, h, draw, &p, nullptr, &wall, L"", nullptr, id, &unseen)) {
                bmp = &p;
            }
        }
        type = L"image/bmp";
    } else if (path.rfind(L"layer/", 0) == 0 && EndsWith(path, L".png")) {
        // A theme's components alone, to lay over its video wallpaper playing in the page.
        const std::wstring id = path.substr(6, path.size() - 10);
        if (library_.Entry(id) && library_.settings().components) {
            const UINT w = ParamSize(query, L"w", 960, 3840);
            UINT h = ParamSize(query, L"h", 0, 3840);
            const bool shaped = h == 0;
            if (shaped) Shape(id, w, &h);
            const std::vector<Screen> wall = shaped ? Wall(w, h) : std::vector<Screen>();
            const theme::Theme t = library_.Edited(id);
            // With moving=1 or blending=1, as thumb/ leaves them out.
            std::vector<std::wstring> unseen;
            if (wall.empty()) unseen = LivePanelsAsked(id, t, query);
            std::vector<Glass> glasses;
            // With level=, those alone with so many of a divided wallpaper's pieces under them.
            const std::wstring said = Param(query, L"level");
            const size_t level = (size_t)wcstoul(said.c_str(), nullptr, 10);
            const Division levels = Divided(id, t);
            if (pictures_.Theme(t, w, h, Draw::ComponentsOnly, &p, nullptr, &wall, L"", nullptr, id, &unseen, &glasses, false, said.empty() ? nullptr : &level,
                                &levels)) {
                body = Png(p);
                glassHeader = GlassHeader(glasses, w, h, glasses.empty() ? std::map<std::wstring, std::wstring>() : Covers(id, t, w, h, shaped));
            }
        }
        type = L"image/png";
    } else if (path.rfind(L"fx/", 0) == 0 && EndsWith(path, L".jpg")) {
        // fx/<key>.jpg: a moving thumbnail of the effect browser, once it is drawn (host_effects.cpp).
        if (const auto kept = effectThumbs_ ? effectThumbs_->Kept(path.substr(3, path.size() - 7)) : nullptr) body = *kept;
        type = L"image/jpeg";
    } else if (path.rfind(L"pixels/", 0) == 0 && EndsWith(path, L".png")) {
        // pixels/<name>.png: a picture or a mask of the open project's scene, small, for the list of layers.
        body = ProjectThumb(path.substr(7, path.size() - 11));
        type = L"image/png";
    } else if (path.rfind(L"pixels/", 0) == 0 && projects_.open()) {
        // pixels/<name>: the same as it is, four bytes a pixel, B G R A, or one.
        if (const scenedraft::PixelsRef pixels = projects_.folder()->Get(path.substr(7))) body = pixels->bytes;
        type = L"application/octet-stream";
    } else if (path == L"area.bin") {
        body = AreaBytes(query);
        type = L"application/octet-stream";
    } else if (path.rfind(L"recent/", 0) == 0 && EndsWith(path, L".png")) {
        // The picture a project of the Editor's list keeps of itself: recent/<its place in the list last
        // sent>.png (host_project.cpp projectRecent).
        const size_t n = (size_t)wcstoul(path.c_str() + 7, nullptr, 10);
        if (n < recent_.size() && !secure::ReadFileBytes(recent_[n] + kProjectPicture, &body, 8 * 1024 * 1024)) body.clear();
        type = L"image/png";
    } else if (path.rfind(L"example/", 0) == 0 && EndsWith(path, L".jpg")) {
        // example/<id>.jpg: the small picture of an installed example (examples.h), and nothing else of its folder.
        body = examples::Card(examples::Dir(), path.substr(8, path.size() - 12));
        type = L"image/jpeg";
    } else if (path.rfind(L"cover/", 0) == 0 && EndsWith(path, L".png")) {
        // What the layers over a component leave to be seen of it, for the page to cover a component it
        // draws itself: cover/<theme>/<the lowest layer>.png?w=&h=, as Covers names it (`wall`: the
        // displays the theme spans lie on it as on the stage; `k` is for the page alone).
        const size_t slash = path.find(L'/', 6);
        const std::wstring id = slash == std::wstring::npos ? L"" : path.substr(6, slash - 6);
        if (library_.Entry(id)) {
            const UINT w = ParamSize(query, L"w", 960, 3840), h = ParamSize(query, L"h", 540, 3840);
            const std::vector<Screen> wall = Param(query, L"wall") == L"1" ? Wall(w, h) : std::vector<Screen>();
            if (pictures_.Cover(library_.Edited(id), (size_t)_wtoi(path.c_str() + slash + 1), w, h, wall, &p)) body = Png(p);
        }
        type = L"image/png";
    } else if (path.rfind(L"shape/", 0) == 0 && EndsWith(path, L".png")) {
        // The shape of one of a theme's layers, as Library::WriteOpen names it: shape/<theme>/<layer>/
        // <the start of its shape's id>.png?h=<pixels>, white with the shape as its alpha.
        const size_t a = path.find(L'/', 6), b = a == std::wstring::npos ? a : path.find(L'/', a + 1);
        const std::wstring id = a == std::wstring::npos ? L"" : path.substr(6, a - 6);
        if (b != std::wstring::npos && library_.Entry(id)) {
            const theme::Theme t = library_.Edited(id);
            const theme::Layer *l = t.FindLayer(path.substr(a + 1, b - a - 1));
            if (l && pictures_.LayerShape(l->shape, ParamSize(query, L"h", 96, 1080), &p)) body = Png(p);
        }
        type = L"image/png";
    } else if (path.rfind(L"greeting/", 0) == 0 && EndsWith(path, L".wav")) {
        // One of a theme's greeting sounds, for the page to play: greeting/<theme>/<ref>.wav, only
        // those the theme's greeting plays or its scene offers, read from the library.
        const size_t slash = path.find(L'/', 9);
        const std::wstring id = slash == std::wstring::npos ? L"" : path.substr(9, slash - 9);
        const std::wstring ref = slash == std::wstring::npos ? L"" : path.substr(slash + 1, path.size() - slash - 5);
        if (library_.Entry(id) && IsGreetingSoundRef(ref)) {
            const greeting::Greeting g = library_.Greeting(id);
            std::wstring wav;
            for (const auto *list : {&g.sounds, &g.offered})
                for (const greeting::Sound &s : *list)
                    if (s.ref == ref) wav = s.path;
            std::wstring why;
            if (!wav.empty() && secure::IsTrusted(wav, &why)) secure::ReadFileBytes(wav, &body, 64ull * 1024 * 1024);
        }
        type = L"audio/wav";
    } else if (path.rfind(L"music/", 0) == 0 && EndsWith(path, L".wav")) {
        // A theme's background music as it plays now, for the page to listen to: music/<theme>.wav, its
        // file `m` names when that is one of its files, else its first or its wallpaper's sound track. It
        // may last minutes, so it goes out as it is read.
        const std::wstring id = path.substr(6, path.size() - 10);
        if (library_.Entry(id)) {
            const music::Music m = library_.Music(id);
            const music::Track *named = m.Find(Param(query, L"m"));
            const std::wstring wav = m.source == music::Source::Video ? m.path
                                     : named                          ? named->path
                                     : m.tracks.empty()               ? std::wstring()
                                                                      : m.tracks.front().path;
            std::wstring why;
            if (!wav.empty() && secure::IsTrusted(wav, &why)) streamed = wav;
        }
        type = L"audio/wav";
    } else if (path.rfind(L"plugin-image/", 0) == 0) {
        // A plugin setting's picture (plugin.h <toggle image>), for the theme page's tiles:
        // plugin-image/<theme>/<setting>, only a picture the theme's installed plugin lists for it.
        const size_t slash = path.find(L'/', 13);
        const std::wstring theme = slash == std::wstring::npos ? L"" : path.substr(13, slash - 13);
        const std::wstring id = slash == std::wstring::npos ? L"" : path.substr(slash + 1);
        plugin::Manifest m;
        WallpaperInfo info;
        const plugin::Setting *s = nullptr;
        if (library_.Entry(theme) && library_.LoadPlugin(theme, &m, &info)) s = m.FindSetting(id);
        if (s && !s->image.empty() && m.Find(s->image)) {
            std::wstring file = info.pluginPath.substr(0, info.pluginPath.find_last_of(L'\\') + 1) + FromUtf8(s->image);
            for (wchar_t &c : file)
                if (c == L'/') c = L'\\';
            std::wstring why;
            if (secure::IsTrusted(file, &why)) streamed = file;
        }
        type = s && EndsWith(FromUtf8(s->image), L".png") ? L"image/png" : L"image/jpeg";
    } else if (path.rfind(L"font/", 0) == 0) {
        // A font file the library keeps, for the page to show its family in: font/<id>.
        files::File f;
        if (library_.stores().LoadFont(path.substr(5), &f)) streamed = f.path;
        type = f.format == L"otf" ? L"font/otf" : f.format == L"ttc" ? L"font/collection" : L"font/ttf";
    } else if (path.rfind(L"photo/", 0) == 0 && EndsWith(path, L".png")) {
        // A picture the library keeps for a component's <picture> setting, small, for that setting's row
        // on the page: photo/<id>.png. The page asks for it by URL rather than finding it in the state it
        // is sent, which goes out whole after every edit: the row loads its picture once, when it shows
        // it, and the messages stay the size they were. The page never reads the library itself.
        body = PictureThumbnail(path.substr(6, path.size() - 10));
        type = L"image/png";
    } else if (path == L"publish/cover-0.jpg" || path == L"publish/cover-1.jpg") {
        // The preview picture a theme is to be published with (host_publish.cpp).
        const bool pictures = path == L"publish/cover-1.jpg";
        if (covers_[pictures] == Cover::Made) streamed = CoverPath(pictures);
        type = L"image/jpeg";
    } else if (path == L"publish/own") {
        streamed = ownPreview_;
        type = EndsWith(ownPreview_, L".gif") ? L"image/gif" : EndsWith(ownPreview_, L".png") ? L"image/png" : L"image/jpeg";
    } else if (path.rfind(L"workshop/", 0) == 0) {
        // The preview picture among the files of a Workshop item the page was last shown.
        const auto it = std::find_if(steamShown_.begin(), steamShown_.end(), [&](const SteamShown &s) { return s.item.id == path.substr(9); });
        if (it != steamShown_.end()) streamed = it->folder.preview;
        type = EndsWith(streamed, L".gif") ? L"image/gif" : EndsWith(streamed, L".png") ? L"image/png" : L"image/jpeg";
    } else if (path.rfind(L"wallpaper/", 0) == 0 && EndsWith(path, L".bmp")) {
        const std::wstring ref = path.substr(10, path.size() - 14);
        if (IsWallpaperRef(ref) && pictures_.Wallpaper(ref, Scaling::Fill, 256, 144, &p)) body = Bmp(p);
        type = L"image/bmp";
    } else if (path.rfind(L"lock/", 0) == 0 && EndsWith(path, L"/entrance.json")) {
        // How each panel of a theme's visible components comes in, for the lock-screen preview
        // to play with one picture per panel (below): the same values the logon screen reads.
        // `ready` is false until what is playing, and what the components read of the machine,
        // have been read, and the pictures would not yet show them: the page asks again. A panel of
        // a component that shows what is playing, or reads the machine, its network or the keyboard,
        // is `live`: the page draws it again every second, as the logon screen moves its progress
        // bar, follows a song starting, changing or stopping, and reads the rest again. A panel of
        // a component that takes input (locksession.h) `takes` it: once in, the page shows that
        // component live instead (lock/<theme>/live/<instance>.bmp, below), and sends it the pointer
        // and keys -- unless the settings say components take no input.
        const std::wstring id = path.substr(5, path.size() - 5 - 14);
        bool machine = false, network = false, boot = false;
        Division division;
        json::Writer w;
        w.BeginObject().Key(L"parts").BeginArray();
        if (library_.Entry(id) && library_.settings().components) {
            const theme::Theme t = library_.Edited(id);
            // With the clock settings, as the pictures of its panels are drawn (Pictures::Theme).
            const RegionalFormat format = UserFormat();
            // What covers each, as large as its pictures (below).
            const UINT width = ParamSize(query, L"w", 960, 3840);
            UINT height = ParamSize(query, L"h", 0, 3840);
            const bool shaped = height == 0;
            if (shaped) Shape(id, width, &height);
            const std::map<std::wstring, std::wstring> covers = Covers(id, t, width, height, shaped);
            division = Divided(id, t);
            for (const theme::Instance &i : t.components) {
                skin::Skin skin;
                if (!i.visible || !library_.LoadSkin(i.ref, &skin)) continue;
                const auto cover = covers.find(i.id);
                skin::Values values;
                for (const auto &[key, value] : i.sets)
                    if (skin::Accepts(skin, key, value)) values[key] = value;
                const skin::Resolved r = skin::Resolve(skin, values, library_.settings().clock, format);
                const std::vector<data::Source> sources = skin::SourcesOf(skin);
                auto reads = [&](data::Source s) { return std::find(sources.begin(), sources.end(), s) != sources.end(); };
                const bool live = reads(data::Source::Media) || reads(data::Source::Machine) || reads(data::Source::Network) ||
                                  reads(data::Source::Keyboard);
                const bool takes = skin.format2 && TakesInput(*skin.format2);
                if (skin.format2) {
                    // What LockData reads of the machine for it.
                    const alc::Reads of = alc::Instance(skin.format2, values).reads();
                    machine = machine || of.machine;
                    network = network || of.network;
                    boot = boot || of.restart || of.uptime;
                }
                for (size_t k = 0; k < r.panels.size(); ++k) {
                    const skin::Panel &panel = r.panels[k];
                    // A panel that holds a spectrum, or moves on its own, the page draws from frames
                    // (moving/..., below), rather than from one picture.
                    const bool audio = skin::Listens(panel), moving = skin::MovesOnItsOwn(panel);
                    const wchar_t *how = panel.enter == skin::Enter::Rise   ? L"rise"
                                         : panel.enter == skin::Enter::Zoom ? L"zoom"
                                         : panel.enter == skin::Enter::None ? L"none"
                                                                        : L"fade";
                    w.BeginObject().Member(L"part", i.id + L".p" + std::to_wstring(k + 1)).Member(L"enter", how);
                    // Its entrance waits for the person's delay, then for its own (SkinView's Arrived).
                    w.Member(L"delay", (double)(panel.delay + panel.enterDelay)).Member(L"duration", (double)panel.enterDuration);
                    w.Member(L"size", (double)panel.size).Member(L"live", live).Member(L"audio", audio).Member(L"moving", moving);
                    w.Member(L"instance", i.id).Member(L"takes", takes);
                    if (cover != covers.end()) w.Member(L"cover", cover->second);
                    // How many of a divided wallpaper's `pieces` lie under it.
                    w.Member(L"level", (int)division.LevelOf((size_t)(&i - t.components.data())));
                    w.EndObject();
                }
            }
        }
        LockReads(machine, network, boot);
        bool ready = false;
        LockData(&ready);
        w.EndArray().Member(L"ready", ready).Member(L"pieces", (int)division.cuts.size()).EndObject();
        const std::string text = ToUtf8(w.text());
        body.assign(text.begin(), text.end());
        type = L"application/json";
    } else if (path.rfind(L"lock/", 0) == 0 && path.find(L"/part/") != std::wstring::npos && EndsWith(path, L".png")) {
        // One panel of one component, alone over nothing: lock/<theme>/part/<instance>.<panel>.png.
        const size_t at = path.find(L"/part/");
        const std::wstring id = path.substr(5, at - 5), part = path.substr(at + 6, path.size() - at - 6 - 4);
        if (library_.Entry(id) && library_.settings().components) {
            const UINT w = ParamSize(query, L"w", 960, 3840);
            UINT h = ParamSize(query, L"h", 0, 3840);
            const bool shaped = h == 0;
            if (shaped) Shape(id, w, &h);
            const std::vector<Screen> wall = shaped ? Wall(w, h) : std::vector<Screen>();
            std::vector<Bound> placed;
            std::vector<Glass> glasses;
            const LockMoment now{LockData(nullptr), AccountName()};
            if (pictures_.Theme(library_.Edited(id), w, h, Draw::ComponentsOnly, &p, &placed, &wall, part, &now, L"", nullptr, &glasses)) {
                // Encoded on a thread of its own: a picture of the whole display, though it is mostly
                // transparent, took 20 ms and more to encode.
                later = [drawn = std::move(p)] { return Png(drawn); };
                glassHeader = GlassHeader(glasses, w, h);
                if (!placed.empty()) liveHeaders = BlendHeader(placed.front().blend);
                for (const Bound &b : placed)
                    if (b.holds) {
                        wchar_t box[96];
                        swprintf_s(box, L"%.5f,%.5f,%.5f,%.5f", b.rect.left / w, b.rect.top / h, b.rect.right / w,
                                   b.rect.bottom / h);
                        partBox = box;
                        break;
                    }
            }
        }
        type = L"image/png";
    } else if (path.rfind(L"lock/", 0) == 0 && path.find(L"/live/") != std::wstring::npos && EndsWith(path, L".bmp")) {
        // A component of the lock-screen preview that takes input, as it is this moment, cut to what it
        // touches: lock/<theme>/live/<instance>.bmp, X-Part-Box saying where. 204 when it is as last
        // sent. X-Live-Moving: it moves on its own, worth asking again soon. What a button held long
        // enough did comes with it: X-Live-Wake.
        const size_t at = path.find(L"/live/");
        const std::wstring id = path.substr(5, at - 5), instance = path.substr(at + 6, path.size() - at - 6 - 4);
        if (LockSession *session = !IsIconic(hwnd_) ? LockFor(id, query) : nullptr) {
            const LockSession::Answer a = session->Tick();
            if (a.wake) liveHeaders += L"\r\nX-Live-Wake: 1";
            RECT where{};
            bool same = false, moving = false;
            int rate = kFpsDisplay;
            std::vector<SkinView::Glass> glass;
            skin::Blend blend = skin::Blend::Normal;
            if (session->Frame(instance, &p, &where, &same, &moving, &rate, &glass, &blend)) {
                liveHeaders += BlendHeader(blend);
                liveHeaders += moving ? L"\r\nX-Live-Moving: 1" : L"\r\nX-Live-Moving: 0";
                // A step of its cap while it moves; the page asks again sooner after an input.
                if (moving) liveHeaders += L"\r\nX-Live-Next: " + std::to_wstring(rate > 0 ? std::max(1, 1000 / rate) : 0);
                liveSame = same;
                if (!same) {
                    body = AlphaBmp(p.bgra.data(), p.width, p.height, RECT{0, 0, (LONG)p.width, (LONG)p.height});
                    const double w = session->width(), h = session->height();
                    partBox = Format(L"%.5f,%.5f,%.5f,%.5f", where.left / w, where.top / h, where.right / w, where.bottom / h);
                    std::vector<Glass> glasses;
                    for (const SkinView::Glass &g : glass)
                        glasses.push_back({instance, g.area.rect, g.area.radiusX, g.area.radiusY, g.opacity, 0, g.filter, g.rotate, g.tilt, g.lens});
                    glassHeader = GlassHeader(glasses, session->width(), session->height());
                }
            }
        }
        type = L"image/bmp";
    } else if (path.rfind(L"moving/", 0) == 0 && EndsWith(path, L".json")) {
        // The panels of a theme the page draws from frames over a picture that leaves them out: with
        // moving=1 those that move, with blending=1 those that blend with the wallpaper, for one the page
        // plays (moving/<theme>.json, the pictures asked for with the same), and with either those over
        // them: {"panels": ["<instance>.p<n>"]}, from the bottom up.
        // None on a wall of displays, nor where components are not shown. `covers`: what covers those that
        // have a layer over them (Covers); `pieces` and `levels`: where they lie in a divided wallpaper (WriteLevels).
        const std::wstring id = path.substr(7, path.size() - 7 - 5);
        json::Writer w;
        std::map<std::wstring, std::wstring> covers;
        Division division;
        theme::Theme t;
        w.BeginObject().Key(L"panels").BeginArray();
        if (library_.Entry(id) && library_.settings().components) {
            const UINT width = ParamSize(query, L"w", 384, 3840);
            UINT height = 0;
            Shape(id, width, &height);
            t = library_.Edited(id);
            division = Divided(id, t);
            if (Wall(width, height).empty()) {
                const std::vector<std::wstring> panels = LivePanelsAsked(id, t, query);
                for (const std::wstring &part : panels) w.String(part);
                if (!panels.empty()) covers = Covers(id, t, width, height, false);
            }
        }
        w.EndArray();
        WriteCovers(w, covers);
        WriteLevels(w, division, t);
        w.EndObject();
        const std::string text = ToUtf8(w.text());
        body.assign(text.begin(), text.end());
        type = L"application/json";
    } else if (path.rfind(L"moving/", 0) == 0 && EndsWith(path, L".bmp")) {
        // One panel that moves -- a spectrum, or something moving on its own -- as it is this moment
        // (livepanels.h), cut to what it can touch: moving/<theme>/<instance>.p<n>.bmp, X-Part-Box
        // saying where the picture goes. The theme page asks for it, the lock-screen preview (`lock=1`,
        // with this computer's data and person) and the library's picture of the current theme
        // (`library=1`). X-Live-Next: in how many milliseconds the next frame is worth asking for. 204
        // when it is as last sent, unless `fresh=1` (a page's first frame of it), and while the window
        // is minimized, when it is not drawn at all. X-Part-Glass: its glass, which the page draws under it.
        // X-Part-Blend: what it is laid over the wallpaper with, also with a 204.
        // X-Part-Patch: "left,top,right,bottom" in the frame's pixels, when the picture is only the part
        // of the frame that changed since the last one sent, to be put there over it.
        // With `shared=1` its pixels go through memory the page keeps, `memory` being the one it has (0: none
        // yet), and X-Part-Shared says "token,width,height": rows of straight R G B A (PanelLater).
        const size_t slash = path.find(L'/', 7);
        const std::wstring part = slash == std::wstring::npos ? L"" : path.substr(slash + 1, path.size() - slash - 1 - 4);
        const size_t dot = part.rfind(L".p");
        if (IsIconic(hwnd_)) {
            liveHeaders = L"\r\nX-Live-Next: 1000";
            liveSame = true;
        } else if (slash != std::wstring::npos && dot != std::wstring::npos) {
            const std::wstring id = path.substr(7, slash - 7), instance = part.substr(0, dot);
            const size_t panel = (size_t)_wtoi(part.c_str() + dot + 2);
            if (library_.Entry(id) && library_.settings().components) {
                const UINT w = ParamSize(query, L"w", 384, 3840);
                UINT h = ParamSize(query, L"h", 0, 3840);
                if (!h) Shape(id, w, &h);
                const bool lock = Param(query, L"lock") == L"1", library = Param(query, L"library") == L"1";
                std::optional<LockMoment> moment;
                if (lock) {
                    if (!liveLockAt_ || GetTickCount64() - liveLockAt_ >= (ULONGLONG)kLiveIdleMs) {
                        liveLockData_ = LockData(nullptr);
                        liveLockAt_ = GetTickCount64();
                    }
                    moment = LockMoment{liveLockData_, AccountName()};
                }
                const std::wstring stream = lock ? L"lock" : library ? L"library" : L"stage";
                if (h >= 16) {
                    PanelAsk ask;
                    ask.draw = live_.Ask(stream, library_.Edited(id), instance, panel, w, h, moment ? &*moment : nullptr, !lock && !library,
                                         Param(query, L"fresh") == L"1");
                    ask.instance = instance;
                    ask.key = stream + L"/" + part;
                    ask.width = w, ask.height = h;
                    ask.shared = Param(query, L"shared") == L"1";
                    ask.body = shareable();
                    ask.token = _wtoi(Param(query, L"memory").c_str());
                    if (ask.draw) return PanelLater(args, std::move(ask));
                }
            }
        }
        type = L"image/bmp";
    } else if (path == L"icon") {
        body = IconPng((int)ParamSize(query, L"px", 16, 256));
        type = L"image/png";
    } else if (path == L"account") {
        // The person's account picture, for the lock-screen preview's sketch of the sign-in screen.
        const std::wstring file = AccountPicture();
        if (!file.empty() && secure::ReadFileBytes(file, &body, 8 * 1024 * 1024))
            type = EndsWith(file, L".png") || EndsWith(file, L".PNG") ? L"image/png" : L"image/jpeg";
        else
            body.clear();
    } else if (path.rfind(L"lock/", 0) == 0 && (EndsWith(path, L"/still.bmp") || EndsWith(path, L"/full.bmp"))) {
        // The lock-screen preview: the wallpaper first, then the components over it.
        const bool full = EndsWith(path, L"/full.bmp");
        const std::wstring id = path.substr(5, path.size() - 5 - (full ? 9 : 10));
        if (library_.Entry(id)) {
            // As the theme's display (or wall of displays) shows it, or as one display of another
            // shape would.
            const UINT w = ParamSize(query, L"w", 1920, 3840);
            UINT h = ParamSize(query, L"h", 0, 3840);
            const bool shaped = h == 0;
            if (shaped) Shape(id, w, &h);
            const std::vector<Screen> wall = shaped ? Wall(w, h) : std::vector<Screen>();
            const theme::Theme t = library_.Edited(id);
            const LockMoment now{LockData(nullptr), AccountName()};
            const Draw draw = full && library_.settings().components ? Draw::Everything : Draw::WallpaperOnly;
            // The wallpaper alone, which the preview opens with, is placed, darkened and blurred on a
            // thread of its own: a picture of the whole display held the window for 20 to 60 ms.
            if (std::function<bool(Picture *)> place = draw == Draw::WallpaperOnly ? pictures_.WallpaperAside(t, w, h, wall, id) : nullptr) {
                later = [place = std::move(place)] {
                    Picture placed;
                    return place(&placed) ? Bmp(placed) : std::vector<uint8_t>();
                };
                laterBytes = bitmap::kHeaderBytes + (size_t)w * h * 4;
            } else if (pictures_.Theme(t, w, h, draw, &p, nullptr, &wall, L"", &now, id)) {
                bmp = &p;
            }
        }
        type = L"image/bmp";
    }

    Heading heading;
    heading.type = type;
    heading.more = L"\r\nCache-Control: no-store" +
        (sceneBounds.empty() ? L"" : L"\r\nX-Scene-Bounds: "+sceneBounds) +
        (sceneHeaders.empty() ? L"" : L"\r\n" + sceneHeaders) +
        (partBox.empty() ? L"" : L"\r\nX-Part-Box: " + partBox) +
        (glassHeader.empty() ? L"" : L"\r\nX-Part-Glass: " + glassHeader) + liveHeaders;
    heading.shared = shareable();
    if (frameAside_.make) return FrameLater(args, heading, std::exchange(frameAside_, {}));
    if (later) return AnswerLater(args, heading, std::move(later), laterBytes);
    if (drawLater) return DrawLater(args, heading, std::move(drawLater), drawKey);
    if (bmp) {
        // Written straight into memory shared with the page where it goes so, and handed over at once: no copy of it
        // is made after it is drawn.
        SharedBody shared;
        const size_t bytes = BmpBytes(*bmp);
        if (heading.shared && bytes >= kSharedBodyBytes && ShareMemory(bytes, &shared)) {
            BmpInto(*bmp, shared.at);
            if (const ComPtr<ICoreWebView2WebResourceResponse> response = SharedResponse(heading, shared)) args->put_Response(response.Get());
            return HandOver(shared);
        }
        body = Bmp(*bmp);
    }
    if (!body.empty()) return Answer(args, heading, std::make_shared<const std::vector<uint8_t>>(std::move(body)));
    const std::wstring headers = L"Content-Type: " + type + heading.more;
    ComPtr<IStream> stream;
    ComPtr<ICoreWebView2WebResourceResponse> response;
    if (!streamed.empty())
        SHCreateStreamOnFileEx(streamed.c_str(), STGM_READ | STGM_SHARE_DENY_NONE, FILE_ATTRIBUTE_NORMAL, FALSE, nullptr, &stream);
    if (stream) env_->CreateWebResourceResponse(stream.Get(), 200, L"OK", headers.c_str(), &response);
    else if (sceneHeaders == kSameFrame || liveSame) env_->CreateWebResourceResponse(nullptr, 204, L"No Content", headers.c_str(), &response);
    else env_->CreateWebResourceResponse(nullptr, 404, L"Not Found", L"", &response);
    if (response) args->put_Response(response.Get());
}

void Host::Answer(ICoreWebView2WebResourceRequestedEventArgs *args, const Heading &heading, std::shared_ptr<const std::vector<uint8_t>> body) {
    if (!env_) return;
    ComPtr<ICoreWebView2WebResourceResponse> response;
    SharedBody shared;
    if (!body || body->empty()) {
        env_->CreateWebResourceResponse(nullptr, 404, L"Not Found", L"", &response);
    } else if (heading.shared && body->size() >= kSharedBodyBytes && body->size() < kCopiedHereBytes && ShareMemory(body->size(), &shared)) {
        std::memcpy(shared.at, body->data(), body->size());
        response = SharedResponse(heading, shared);
        HandOver(shared);
    } else if (heading.shared && body->size() >= kSharedBodyBytes && ShareMemory(body->size(), &shared)) {
        // Copied into the memory on a thread of its own, which goes to the page once it is full: the page waits
        // for it, whichever of the two comes first. The body is let go of there too.
        response = SharedResponse(heading, shared);
        if (!copier_) copier_ = std::make_unique<Answering>(hwnd_, kCopied);
        const uint64_t id = ++copies_;
        copying_[id] = shared;
        copier_->Run(id, [at = shared.at, body = std::move(body)]() mutable {
            std::memcpy(at, body->data(), body->size());
            body.reset();
            return std::vector<uint8_t>();
        });
    } else {
        const std::wstring headers = L"Content-Type: " + heading.type + heading.more;
        env_->CreateWebResourceResponse(Microsoft::WRL::Make<BodyStream>(std::move(body)).Get(), 200, L"OK", headers.c_str(), &response);
    }
    if (response) args->put_Response(response.Get());
}

// A body of several megabytes given as a response's body held the window's thread while WebView2 passed it
// on to the page, in its own handling of the response on this thread (whatever thread reads the stream):
// some 30 to 60 ms for a picture of the display. Through memory shared with the page it takes a copy, made
// on another thread. The page asks for it (native.ts fetchBody), takes the memory by the token the response
// names, which may come before or after the response, and lets go of it once it has made its own copy; this
// side lets go of it once it is handed over.
bool Host::ShareMemory(size_t size, SharedBody *out) {
    if (bodiesUnshared_ || !env_ || !view_) return false;
    ComPtr<ICoreWebView2Environment12> env;
    BYTE *at = nullptr;
    if (FAILED(env_.As(&env)) || FAILED(env->CreateSharedBuffer(size, &out->buffer)) || FAILED(out->buffer->get_Buffer(&at)) || !at) {
        *out = {};
        bodiesUnshared_ = true;
        ALOG(L"page: memory cannot be shared with the page -- large pictures go as responses' bodies");
        return false;
    }
    out->at = at;
    out->size = size;
    out->token = ++sharedTokens_;
    return true;
}

ComPtr<ICoreWebView2WebResourceResponse> Host::SharedResponse(const Heading &heading, const SharedBody &body) {
    // The body is in the memory numbered `token`; the response says so, and what it is.
    ComPtr<ICoreWebView2WebResourceResponse> response;
    const std::string said = std::to_string(body.token);
    const std::wstring headers = L"Content-Type: text/plain" + heading.more + Format(L"\r\nX-Shared-Body: %d %zu", body.token, body.size) +
                                 L"\r\nX-Shared-Type: " + heading.type;
    env_->CreateWebResourceResponse(Microsoft::WRL::Make<BodyStream>(std::make_shared<const std::vector<uint8_t>>(said.begin(), said.end())).Get(),
                                    200, L"OK", headers.c_str(), &response);
    return response;
}

void Host::HandOver(const SharedBody &body) {
    ComPtr<ICoreWebView2_17> view;
    const std::wstring said = Format(L"{\"body\":%d}", body.token);
    if (!view_ || FAILED(view_.As(&view)) ||
        FAILED(view->PostSharedBufferToScript(body.buffer.Get(), COREWEBVIEW2_SHARED_BUFFER_ACCESS_READ_ONLY, said.c_str()))) {
        // The page gives up waiting for it, and shows the picture by its address then.
        bodiesUnshared_ = true;
        ALOG(L"page: memory cannot be handed to the page -- large pictures go as responses' bodies");
    }
}

void Host::Copied() {
    if (!copier_) return;
    for (const auto &[id, done] : copier_->Take()) {
        const auto it = copying_.find(id);
        if (it == copying_.end()) continue;
        HandOver(it->second);
        copying_.erase(it);
    }
}

void Host::AnswerLater(ICoreWebView2WebResourceRequestedEventArgs *args, const Heading &heading,
                       std::function<std::vector<uint8_t>()> make, size_t bytes) {
    Waiting w;
    w.args = args;
    w.heading = heading;
    if (FAILED(args->GetDeferral(&w.deferral))) {
        // Answered here, as it was before there was a thread for it.
        return Answer(args, heading, std::make_shared<const std::vector<uint8_t>>(make()));
    }
    // The thread that makes the body writes it into memory shared with the page, made here beforehand, when it is
    // of the size said; one of another size is answered as any other.
    if (heading.shared && bytes >= kSharedBodyBytes && ShareMemory(bytes, &w.shared)) {
        w.written = std::make_shared<bool>(false);
        make = [make = std::move(make), at = w.shared.at, bytes, written = w.written] {
            std::vector<uint8_t> body = make();
            if (body.size() != bytes) return body;
            std::memcpy(at, body.data(), bytes);
            *written = true;
            return std::vector<uint8_t>();
        };
    }
    if (!answering_) answering_ = std::make_unique<Answering>(hwnd_, kAnswered);
    const uint64_t id = ++asked_;
    waiting_[id] = std::move(w);
    answering_->Run(id, std::move(make));
}

void Host::FrameLater(ICoreWebView2WebResourceRequestedEventArgs *args, const Heading &heading, FrameAside frame) {
    Waiting w;
    w.args = args;
    w.heading = heading;
    w.frame = std::move(frame.memory);
    if (FAILED(args->GetDeferral(&w.deferral))) return Answer(args, heading, std::make_shared<const std::vector<uint8_t>>(frame.make()));
    if (!framing_) framing_ = std::make_unique<Answering>(hwnd_, kFramed);
    const uint64_t id = ++asked_;
    const auto took = std::make_shared<double>(0);
    w.then = [pace = frame.pace, took, asked = Pace::Now(), width = frame.width, height = frame.height] { pace->Frame(width, height, asked, *took); };
    waiting_[id] = std::move(w);
    framing_->Run(id, [make = std::move(frame.make), took] {
        const double from = Pace::Now();
        std::vector<uint8_t> said = make();
        *took = Pace::Now() - from;
        return said;
    });
}

// A panel that moves may be as large as the display, sixty times a second: as a response's body each of its frames
// held the window's thread for some 40 to 100 ms, and the wallpaper's frames with it. It is drawn on a thread of its
// own and goes through memory shared with the page, which keeps it, as a wallpaper's frames do (SharedFrame); the
// response says where the frame goes and what it is, and the page puts it on a canvas before it asks for the next.
void Host::PanelLater(ICoreWebView2WebResourceRequestedEventArgs *args, PanelAsk ask) {
    struct Made {
        LivePanels::Drawn drawn;
        UINT width = 0, height = 0;   // of what is sent: the whole panel, or the part that changed
        bool written = false;         // into the memory
        std::vector<uint8_t> pixels;  // what is sent, as the memory takes it or as a bitmap, when it is not
        double took = 0;
    };
    const auto made = std::make_shared<Made>();
    PanelMemory &kept = panelMemory_[ask.key];
    kept.used = GetTickCount64();
    // The page has none, or another: it was opened again, or its process ended.
    if (ask.shared && kept.memory.token != ask.token) kept.memory = {};
    if (!kept.pace) kept.pace = std::make_shared<Pace>(L"panel " + ask.key);
    const SharedBody memory = kept.memory;
    const double asked = Pace::Now();
    const bool shared = ask.shared && !pixelsUnshared_;
    std::function<void()> draw = [made, draw = std::move(ask.draw), at = memory.at, size = memory.size, shared] {
        const double from = Pace::Now();
        made->drawn = draw();
        const LivePanels::Drawn &d = made->drawn;
        if (!d.drawn || d.same) return;
        const Picture &whole = *d.picture;
        const RECT part = IsRectEmpty(&d.patch) ? RECT{0, 0, (LONG)whole.width, (LONG)whole.height} : d.patch;
        made->width = (UINT)(part.right - part.left);
        made->height = (UINT)(part.bottom - part.top);
        if (!shared) {
            made->pixels = AlphaBmp(whole.bgra.data(), whole.width, whole.height, part);
            made->took = Pace::Now() - from;
            return;
        }
        const size_t bytes = (size_t)made->width * made->height * 4;
        if (!bytes) return;  // nothing of it shows: sent as a bitmap of nothing
        made->written = at && bytes <= size;
        // The memory is made by the window's thread, which copies this one frame into it.
        if (!made->written) made->pixels.resize(bytes);
        Straight(whole.bgra.data(), whole.width, part, made->written ? at : made->pixels.data(), 1.0f, false);
        made->took = Pace::Now() - from;
    };
    ComPtr<ICoreWebView2Deferral> deferral;
    // Without one it cannot be answered later: the page asks again.
    if (FAILED(args->GetDeferral(&deferral))) return;
    ComPtr<ICoreWebView2WebResourceRequestedEventArgs> request = args;
    auto answer = [this, request, deferral, made, memory, key = ask.key, instance = ask.instance, width = ask.width, height = ask.height, shared, body = ask.body,
                   pace = kept.pace, asked] {
        const LivePanels::Drawn &d = made->drawn;
        ComPtr<ICoreWebView2WebResourceResponse> response;
        Heading heading;
        heading.type = L"image/bmp";
        heading.shared = body;
        heading.more = L"\r\nCache-Control: no-store\r\nX-Live-Next: " +
                       std::to_wstring(d.rate > 0 ? Pace::Next(asked, Pace::Now(), d.rate) : d.next) + BlendHeader(d.blend);
        if (!env_) {
        } else if (!d.drawn) {
            env_->CreateWebResourceResponse(nullptr, 404, L"Not Found", L"", &response);
        } else if (d.same) {
            env_->CreateWebResourceResponse(nullptr, 204, L"No Content", (L"Content-Type: " + heading.type + heading.more).c_str(), &response);
        } else {
            // Only the part that changed, where it goes in the frame given last.
            if (!IsRectEmpty(&d.patch)) heading.more += Format(L"\r\nX-Part-Patch: %ld,%ld,%ld,%ld", d.patch.left, d.patch.top, d.patch.right, d.patch.bottom);
            heading.more += Format(L"\r\nX-Part-Box: %.5f,%.5f,%.5f,%.5f", (double)d.where.left / width, (double)d.where.top / height,
                                   (double)d.where.right / width, (double)d.where.bottom / height);
            std::vector<Glass> glasses;
            for (const SkinView::Glass &g : d.glasses)
                glasses.push_back({instance, g.area.rect, g.area.radiusX, g.area.radiusY, g.opacity, 0, g.filter, g.rotate, g.tilt, g.lens});
            if (const std::wstring glass = GlassHeader(glasses, width, height); !glass.empty()) heading.more += L"\r\nX-Part-Glass: " + glass;
            SharedBody in = memory;
            if (shared && !made->written && !made->pixels.empty()) {
                // A panel's reach changes a little as it moves: in steps, so that this is seldom.
                if (SharePixels(made->pixels.size() + made->pixels.size() / 8, 64 * 1024, &in)) {
                    std::memcpy(in.at, made->pixels.data(), made->pixels.size());
                    panelMemory_[key].memory = in;
                    made->written = true;
                } else {
                    // As a bitmap then, this one and those after it, which no longer find memory to be had.
                    made->drawn.drawn = false;
                }
            }
            if (made->written) {
                heading.type = L"text/plain";
                heading.more += Format(L"\r\nX-Part-Shared: %d,%u,%u", in.token, made->width, made->height);
                made->pixels.assign(1, '1');
                heading.shared = false;
            }
            if (made->drawn.drawn) {
                if (made->pixels.empty()) made->pixels = AlphaBmp(nullptr, 0, 0, RECT{});
                Answer(request.Get(), heading, std::make_shared<const std::vector<uint8_t>>(std::move(made->pixels)));
            } else {
                env_->CreateWebResourceResponse(nullptr, 503, L"Not Shared", L"", &response);
            }
        }
        if (response) request->put_Response(response.Get());
        deferral->Complete();
        if (d.drawn && !d.same) pace->Frame(made->width, made->height, asked, made->took);
    };
    const uint64_t id = ++asked_;
    drawnThen_[id] = std::move(answer);
    Panels().Run(id, [draw = std::move(draw)] {
        draw();
        return std::vector<uint8_t>();
    });
}

Answering &Host::Panels() {
    if (!paneling_) paneling_ = std::make_unique<Answering>(hwnd_, kPaneled);
    return *paneling_;
}

void Host::DrawLater(ICoreWebView2WebResourceRequestedEventArgs *args, const Heading &heading, std::function<std::vector<uint8_t>()> make,
                     const std::wstring &key) {
    Waiting w;
    w.args = args;
    w.heading = heading;
    if (FAILED(args->GetDeferral(&w.deferral))) return Answer(args, heading, std::make_shared<const std::vector<uint8_t>>(make()));
    // One body may answer several requests: it is shared with the page for each (Answer) once it is made.
    if (!drawing_) drawing_ = std::make_unique<Answering>(hwnd_, kDrawn, kDrawingThreads);
    const uint64_t id = ++asked_;
    waiting_[id] = std::move(w);
    drawing_->Run(id, std::move(make), key);
}

void Host::Answered(Answering *from) {
    if (!from) return;
    for (auto &[id, body] : from->Take()) {
        if (const auto then = drawnThen_.find(id); then != drawnThen_.end()) {
            const std::function<void()> next = std::move(then->second);
            drawnThen_.erase(then);
            next();
            continue;
        }
        const auto it = waiting_.find(id);
        if (it == waiting_.end()) continue;
        Waiting w = std::move(it->second);
        waiting_.erase(it);
        if (w.written && *w.written && env_) {
            if (const ComPtr<ICoreWebView2WebResourceResponse> response = SharedResponse(w.heading, w.shared)) w.args->put_Response(response.Get());
            HandOver(w.shared);
        } else {
            Answer(w.args.Get(), w.heading, body);
        }
        w.deferral->Complete();
        if (w.then) w.then();
    }
}

}  // namespace app
