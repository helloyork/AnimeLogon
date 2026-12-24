// Layers cut out of a theme's wallpaper (layers.h): <layer> in theme.xml; the stack of layers and
// components in the order the person gives it, and where an item of it may be moved; the shapes the
// library keeps, the elevated helper's --commit-file shape and the library's tidying; layers in theme
// packages; and a stack drawn by the logon screen's presenter, the settings app's pictures and a theme's
// cover alike.
#include "check.h"

#include <windows.h>
#include <d3d11.h>
#include <objbase.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <string>
#include <thread>
#include <vector>

#include "animelogon/bitmap.h"
#include "animelogon/files.h"
#include "animelogon/hdrstill.h"
#include "animelogon/image.h"
#include "animelogon/layers.h"
#include "animelogon/package.h"
#include "animelogon/paths.h"
#include "animelogon/resolve.h"
#include "animelogon/secure.h"
#include "animelogon/settings.h"
#include "animelogon/sha256.h"
#include "animelogon/text.h"
#include "animelogon/plugin.h"
#include "animelogon/theme.h"
#include "animelogon/wallpaper.h"
#include "commit.h"
#include "displaylight.h"
#include "exporter.h"
#include "library.h"
#include "offscreen.h"
#include "pictures.h"
#include "plan.h"
#include "scenestills.h"
#include "scratch.h"
#include "staging.h"
#include "store.h"
#include "themepreview.h"
#include "wall.h"

using namespace animelogon;

namespace {

using Ids = std::vector<std::wstring>;

const std::string kShape(64, 'a'), kOther(64, 'b');

std::string Xml(const std::string &body, const char *format = "3", const char *wallpaper = "3f2a9c0d11e4b7a8") {
    return std::string("<theme format=\"") + format + "\" name=\"t\"><wallpaper ref=\"" + wallpaper + "\" fit=\"fill\"/>" + body + "</theme>";
}
std::string Layer(const std::string &id, const std::string &shape = kShape) {
    return "<layer id=\"" + id + "\" name=\"The " + id + "\" shape=\"" + shape + "\"/>";
}
std::string Clock(const std::string &id) { return "<component id=\"" + id + "\" ref=\"clock\"/>"; }

theme::Theme Parsed(const std::string &xml, theme::Form form = theme::Form::Installed) {
    theme::Theme t;
    std::wstring why;
    if (!theme::Parse(xml, form, &t, &why)) std::printf("  %s\n", ToUtf8(why).c_str());
    return t;
}
bool Parses(const std::string &xml, theme::Form form = theme::Form::Installed) {
    theme::Theme t;
    return theme::Parse(xml, form, &t, nullptr);
}

std::wstring ScratchDir(const wchar_t *what) {
    wchar_t temp[MAX_PATH + 1], longer[32768];
    GetTempPathW(ARRAYSIZE(temp), temp);
    const DWORD n = GetLongPathNameW(temp, longer, ARRAYSIZE(longer));
    std::wstring dir = n && n < ARRAYSIZE(longer) ? longer : temp;
    while (!dir.empty() && dir.back() == L'\\') dir.pop_back();
    dir += std::wstring(L"\\animelogon-layers-") + what + L"-" + RandomHex(6);
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir;
}

std::wstring ImportDir(const std::wstring &scratch) {
    const std::wstring dir = scratch + L"\\AnimeLogon\\import\\" + RandomHex(6);
    paths::CreateDirectories(dir);
    return dir;
}

bool Write(const std::wstring &path, const std::vector<uint8_t> &bytes) { return scratch::WriteFileBytes(path, bytes.data(), bytes.size()); }
bool Write(const std::wstring &path, const std::string &text) { return scratch::WriteFileBytes(path, text.data(), text.size()); }
bool Exists(const std::wstring &path) { return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES; }

// Ages a file by years, so that the library's tidying no longer counts it as just written.
void Age(const std::wstring &path) {
    HANDLE h = CreateFileW(path.c_str(), FILE_WRITE_ATTRIBUTES, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    FILETIME old{};
    old.dwHighDateTime = 0x01D00000;
    SetFileTime(h, nullptr, nullptr, &old);
    CloseHandle(h);
}

// A disc with a soft edge, its middle and radius as fractions of the width and the height.
files::Shape Disc(int w, int h, double cx, double cy, double radius, double soft) {
    files::Shape s;
    s.width = w;
    s.height = h;
    s.pixels.resize((size_t)w * h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const double d = std::hypot((x + 0.5) / w - cx, ((y + 0.5) / h - cy) * h / w);
            s.pixels[(size_t)y * w + x] = (uint8_t)std::lround(255 * std::clamp((radius - d) / soft + 0.5, 0.0, 1.0));
        }
    return s;
}

files::File Info(const files::Shape &s) {
    files::File f;
    f.kind = files::Kind::Shape;
    f.name = L"shape.png";
    f.width = s.width;
    f.height = s.height;
    return f;
}

// Stages a shape for --commit-file; the directory.
std::wstring Stage(const std::wstring &root, const std::vector<uint8_t> &bytes, const files::File &info) {
    const std::wstring dir = ImportDir(root);
    Write(dir + L"\\shape.bin", bytes);
    Write(dir + L"\\file.ini", files::Serialize(info));
    return dir;
}

// Two wallpapers' worth of pixels that change smoothly, so that a picture scaled by one filter and by
// another are much alike.
image::Picture Smooth(int w, int h) {
    image::Picture p;
    p.width = w;
    p.height = h;
    p.bgra.resize((size_t)w * h * 4);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            uint8_t *c = &p.bgra[((size_t)y * w + x) * 4];
            const double u = (double)x / w, v = (double)y / h;
            c[0] = (uint8_t)(60 + 150 * u);
            c[1] = (uint8_t)(90 + 60 * std::sin(6.0 * v));
            c[2] = (uint8_t)(200 - 140 * v);
            c[3] = 255;
        }
    return p;
}

// Stores of their own for a test, in a sandbox (paths::UseSandbox) that goes when it ends, as the
// installed ones are laid out.
struct Sandbox {
    std::wstring box = ScratchDir(L"box");
    Sandbox() {
        paths::UseSandbox(box);
        paths::CreateDirectories(files::Dir());
        paths::CreateDirectories(WallpapersDir());
        paths::CreateDirectories(ThemesDir());
    }
    ~Sandbox() {
        paths::UseSandbox(L"");
        secure::RemoveTree(box);
    }
    // Each keeps one and says its id.
    std::string Shape(const files::Shape &s) {
        const std::vector<uint8_t> bytes = files::BuildShape(s);
        const std::wstring id = Sha256Of(bytes.data(), bytes.size());
        Write(files::ShapePath(id), bytes);
        Write(files::InfoPath(id), files::Serialize(Info(s)));
        return ToUtf8(id);
    }
    std::string Wallpaper(const image::Picture &p) {
        const std::vector<uint8_t> bmp = bitmap::Build(p.width, p.height, p.bgra.data(), p.bgra.size());
        WallpaperInfo w;
        w.id = NewWallpaperId();
        w.kind = WallpaperKind::Image;
        w.name = w.sourceName = L"w.png";
        w.importedAt = L"2026-12-07T12:00:00";
        w.width = p.width;
        w.height = p.height;
        w.sha256 = Sha256Of(bmp.data(), bmp.size());
        paths::CreateDirectories(WallpaperDir(w.id));
        Write(WallpaperImagePath(w.id), bmp);
        Write(WallpaperInfoPath(w.id), ToUtf8(SerializeWallpaperInfo(w)));
        return ToUtf8(w.id);
    }
    std::wstring Theme(const theme::Theme &t) {
        const std::wstring id = NewThemeId();
        paths::CreateDirectories(ThemeDir(id));
        Write(ThemeFilePath(id), theme::Normalize(t));
        return id;
    }
};

MonitorInfo Monitor(int index, RECT rect) {
    MonitorInfo m;
    m.key = L"000000000000000" + std::to_wstring(index);
    m.rect = rect;
    m.primary = index == 1;
    return m;
}

// The displays as the logon screen draws them, each in its place.
Picture Locked(const Settings &s, const std::vector<MonitorInfo> &monitors, size_t layers) {
    const plan::Plan plan = plan::Build(s, monitors, DiskStore());
    CHECK(plan.displays.front().wallpaper.layers.size() == layers);
    offscreen::Screen screen;
    std::wstring why;
    Picture wall;
    const RECT bounds = VirtualBounds(monitors);
    wall.width = (UINT)(bounds.right - bounds.left);
    wall.height = (UINT)(bounds.bottom - bounds.top);
    wall.bgra.assign((size_t)wall.width * wall.height * 4, 0);
    if (!screen.Open(plan, s, app::UserFormat(), &why)) {
        std::printf("  %s\n", ToUtf8(why).c_str());
        CHECK(false);
        return wall;
    }
    for (size_t i = 0; i < plan.displays.size(); ++i) {
        const RECT &r = plan.displays[i].rect;
        Picture one;
        CHECK(screen.Draw(i, (UINT)(r.right - r.left), (UINT)(r.bottom - r.top), &one));
        for (UINT y = 0; y < one.height; ++y)
            memcpy(&wall.bgra[(((size_t)r.top - bounds.top + y) * wall.width + r.left - bounds.left) * 4], &one.bgra[(size_t)y * one.width * 4],
                   (size_t)one.width * 4);
    }
    return wall;
}

int Apart(const Picture &a, const Picture &b) {
    if (a.bgra.size() != b.bgra.size() || a.bgra.empty()) return 1000;
    int worst = 0;
    for (size_t i = 0; i < a.bgra.size(); ++i)
        if (i % 4 != 3) worst = std::max(worst, std::abs((int)a.bgra[i] - (int)b.bgra[i]));
    return worst;
}

// What ThemeAside draws, on a thread of its own as the library's pictures are drawn; nothing if it cannot.
Picture DrawnAside(app::Pictures &pictures, const theme::Theme &t, UINT width, UINT height, app::Draw draw, const std::vector<app::Screen> &wall,
                   const std::wstring &id) {
    const std::function<bool(Picture *)> drawing = pictures.ThemeAside(t, width, height, draw, wall, id, {});
    Picture aside;
    std::thread([&] {
        const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        if (!drawing || !drawing(&aside)) aside = {};
        if (SUCCEEDED(co)) CoUninitialize();
    }).join();
    return aside;
}

// The same pictures, to the byte.
bool Same(const Picture &a, const Picture &b) { return a.width == b.width && a.height == b.height && a.bgra == b.bgra && !a.bgra.empty(); }

// A component with large coloured areas and one with glass, no words in either.
theme::Instance Ring(const wchar_t *id, const wchar_t *anchor) {
    return {id, L"spectrum_ring", true, {{L"p1.anchor", anchor}, {L"p1.size", L"20"}, {L"center.content", L"circle"}}};
}

}  // namespace

TEST(LayersStandAmongTheComponentsOfAThemeXml) {
    const std::string xml = Xml(Layer("sky") + Clock("a") + Layer("hills", kOther) + Layer("girl") + Clock("b") + Layer("top"));
    const theme::Theme t = Parsed(xml);
    CHECK(t.layers.size() == 4 && t.components.size() == 2);
    CHECK(t.layers[0].over == 0 && t.layers[1].over == 1 && t.layers[2].over == 1 && t.layers[3].over == 2);
    CHECK(t.layers[1].id == L"hills" && t.layers[1].name == L"The hills" && ToUtf8(t.layers[1].shape) == kOther);
    CHECK(t.Stack() == (Ids{L"sky", L"a", L"hills", L"girl", L"b", L"top"}));
    // Written as it was read, and read again as it is written.
    const std::string normal = theme::Normalize(t);
    CHECK(normal.find("format=\"3\"") != std::string::npos);
    CHECK(Parsed(normal).Stack() == t.Stack() && theme::Normalize(Parsed(normal)) == normal);

    // Without layers a theme says the format it always said, and nothing of layers.
    for (const auto &[body, format] : {std::pair{Clock("a"), "1"}, std::pair{std::string("<music ref=\"none\"/>"), "2"}}) {
        const std::string plain = theme::Normalize(Parsed(Xml(body, "2")));
        CHECK(plain.find(std::string("format=\"") + format + "\"") != std::string::npos && plain.find("layer") == std::string::npos);
    }

    // Format 3 alone; at most 8; an id of its own among both; a name and a shape.
    CHECK(!Parses(Xml(Layer("a"), "1")) && !Parses(Xml(Layer("a"), "2")) && Parses(Xml(Layer("a"))));
    std::string many;
    for (int n = 0; n < 8; ++n) many += Layer("l" + std::to_string(n));
    CHECK(Parses(Xml(many)) && !Parses(Xml(many + Layer("ninth"))));
    CHECK(!Parses(Xml(Layer("a") + Layer("a"))) && !Parses(Xml(Layer("a") + Clock("a"))) && !Parses(Xml(Clock("a") + Layer("a"))));
    CHECK(!Parses(Xml(Layer("A"))) && !Parses(Xml(Layer("fit"))));
    CHECK(!Parses(Xml("<layer id=\"a\" shape=\"" + kShape + "\"/>")) && !Parses(Xml("<layer id=\"a\" name=\"\" shape=\"" + kShape + "\"/>")));
    CHECK(!Parses(Xml("<layer id=\"a\" name=\"" + std::string(41, 'n') + "\" shape=\"" + kShape + "\"/>")));
    CHECK(!Parses(Xml("<layer id=\"a\" name=\"n\" shape=\"\"/>")) && !Parses(Xml("<layer id=\"a\" name=\"n\" shape=\"" + kShape + "\" x=\"1\"/>")));
    // 64 components besides the layers.
    std::string full = many;
    for (int n = 0; n < 64; ++n) full += Clock("c" + std::to_string(n));
    CHECK(Parses(Xml(full)) && !Parses(Xml(full + Clock("more"))));

    // Installed, a shape is a library file; in a package, a file of it.
    const std::string packed = "<theme format=\"3\" name=\"t\"><wallpaper ref=\"wallpaper.png\" fit=\"fill\"/>";
    CHECK(Parses(packed + Layer("a", "layers/girl.png") + "</theme>", theme::Form::Package));
    for (const char *bad : {"layers/Girl.png", "layers/girl.jpg", "layers/../a.png", "layers/con.png", "girl.png", "layers/.png"})
        CHECK(!Parses(packed + Layer("a", bad) + "</theme>", theme::Form::Package));
    CHECK(!Parses(packed + Layer("a") + "</theme>", theme::Form::Package) && !Parses(Xml(Layer("a", "layers/girl.png"))));

    // A theme of a later format is for a newer AnimeLogon.
    theme::Theme later;
    bool newer = false;
    CHECK(!theme::Parse(Xml(Clock("a"), "6"), theme::Form::Installed, &later, nullptr, &newer) && newer);
}

TEST(ThePersonsOrderMovesLayersPastComponentsButNotPastEachOther) {
    // From the bottom: a, hills, b, girl, c.
    const theme::Theme t = Parsed(Xml(Clock("a") + Layer("hills") + Clock("b") + Layer("girl") + Clock("c")));
    auto stack = [&](const Ids &order) {
        ThemeOverrides o;
        o.order = order;
        return theme::Edited(t, o).Stack();
    };
    CHECK(theme::Edited(t, {}).Stack() == (Ids{L"a", L"hills", L"b", L"girl", L"c"}));
    // All of them named: as they are named.
    CHECK(stack({L"hills", L"a", L"b", L"c", L"girl"}) == (Ids{L"hills", L"a", L"b", L"c", L"girl"}));
    // The layers named the other way round take each other's places.
    CHECK(stack({L"a", L"girl", L"b", L"hills", L"c"}) == (Ids{L"a", L"hills", L"b", L"girl", L"c"}));
    CHECK(stack({L"girl", L"c", L"hills", L"a", L"b"}) == (Ids{L"hills", L"c", L"girl", L"a", L"b"}));
    // An order from before layers, or written by a version without them, names components alone: each
    // layer goes directly over the topmost of those the theme has under it.
    CHECK(stack({L"b", L"a", L"c"}) == (Ids{L"b", L"a", L"hills", L"girl", L"c"}));
    CHECK(stack({L"c", L"b", L"a"}) == (Ids{L"c", L"b", L"a", L"hills", L"girl"}));
    CHECK(stack({L"a", L"c", L"b"}) == (Ids{L"a", L"hills", L"c", L"b", L"girl"}));
    // None of them named: at the bottom. The components not named go over everything, as ever.
    CHECK(stack({L"c"}) == (Ids{L"hills", L"girl", L"c", L"a", L"b"}));
    // One layer named, and the other's place would be over it: still in their own order.
    CHECK(stack({L"girl", L"c", L"a", L"b"}) == (Ids{L"hills", L"c", L"a", L"girl", L"b"}));
    CHECK(stack({L"gone", L"a", L"hills", L"b", L"girl", L"c"}) == (Ids{L"a", L"hills", L"b", L"girl", L"c"}));

    // What the person adds goes over everything, and may then be put anywhere; not under a layer's id.
    ThemeOverrides o;
    o.instances[L"added"].ref = L"clock";
    CHECK(theme::Edited(t, o).Stack() == (Ids{L"a", L"hills", L"b", L"girl", L"c", L"added"}));
    o.order = Ids{L"added", L"a", L"b", L"c"};
    CHECK(theme::Edited(t, o).Stack() == (Ids{L"added", L"a", L"hills", L"b", L"girl", L"c"}));
    ThemeOverrides taken;
    taken.instances[L"girl"].ref = L"clock";
    std::vector<std::wstring> problems;
    CHECK(theme::Edited(t, taken, &problems).components.size() == 3 && problems.size() == 1);

    // Another wallpaper has none of the layers, whatever the order says of them; its own has them again.
    o.order = Ids{L"girl", L"c", L"hills", L"a", L"b", L"added"};
    o.wallpaper = L"0000000000000001";
    CHECK(theme::Edited(t, o).layers.empty() && theme::Edited(t, o).Stack() == (Ids{L"c", L"a", L"b", L"added"}));
    o.wallpaper = t.wallpaper;
    CHECK(theme::Edited(t, o).Stack() == (Ids{L"hills", L"c", L"girl", L"a", L"b", L"added"}));

    // In settings.ini: 64 components and 64 layers of a scene.
    const std::wstring key = L"theme.0123456789abcdef.order = ";
    std::wstring list;
    for (int n = 0; n < 128; ++n) list += (n ? L"," : L"") + (L"i" + std::to_wstring(n));
    problems.clear();
    Settings s = ParseSettings(L"theme = default\r\n" + key + list + L"\r\n", &problems);
    CHECK(problems.empty() && s.OverridesFor(L"0123456789abcdef").order->size() == 128);
    s = ParseSettings(L"theme = default\r\n" + key + list + L",more\r\n", &problems);
    CHECK(problems.size() == 1 && !s.OverridesFor(L"0123456789abcdef").order);
}

TEST(AnItemOfTheStackIsMovedOnlyWhereItMayGo) {
    const theme::Theme t = Parsed(Xml(Clock("a") + Layer("hills") + Clock("b") + Clock("c") + Layer("girl") + Clock("d")));
    size_t low = 0, high = 0;
    // A component anywhere: under the lowest layer, between them, over the topmost.
    for (const wchar_t *id : {L"a", L"b", L"c", L"d"}) CHECK(theme::MoveRange(t, id, &low, &high) && low == 0 && high == 5);
    // A layer up to its neighbour, which it does not pass.
    CHECK(theme::MoveRange(t, L"hills", &low, &high) && low == 0 && high == 3);
    CHECK(theme::MoveRange(t, L"girl", &low, &high) && low == 2 && high == 5);
    CHECK(!theme::MoveRange(t, L"nobody", &low, &high) && theme::Moved(t, L"nobody", 0).empty());
    CHECK(theme::Moved(t, L"hills", 5) == (Ids{L"a", L"b", L"c", L"hills", L"girl", L"d"}));
    CHECK(theme::Moved(t, L"girl", 0) == (Ids{L"a", L"hills", L"girl", L"b", L"c", L"d"}));
    CHECK(theme::Moved(t, L"a", 5) == (Ids{L"hills", L"b", L"c", L"girl", L"d", L"a"}));
    CHECK(theme::Moved(t, L"d", 0) == (Ids{L"d", L"a", L"hills", L"b", L"c", L"girl"}));

    // However an item is moved, the order it gives is the stack the logon screen then draws, and moving
    // on from there works the same; three layers, two of them together.
    const theme::Theme own = Parsed(Xml(Layer("x") + Clock("a") + Clock("b") + Layer("y") + Layer("z") + Clock("c")));
    ThemeOverrides o;
    unsigned seed = 7;
    for (int n = 0; n < 2000; ++n) {
        const theme::Theme now = theme::Edited(own, o);
        seed = seed * 1103515245u + 12345u;
        const Ids before = now.Stack();
        const std::wstring id = before[(seed >> 16) % before.size()];
        const size_t to = (seed >> 8) % 8;
        const Ids moved = theme::Moved(now, id, to);
        CHECK(theme::MoveRange(now, id, &low, &high));
        CHECK((size_t)(std::find(moved.begin(), moved.end(), id) - moved.begin()) == std::clamp(to, low, high));
        o.order = moved;
        const Ids after = theme::Edited(own, o).Stack();
        if (after != moved) {
            CHECK(after == moved);
            break;
        }
    }
}

TEST(ALayersShapeIsKeptDecodedAndReadExactly) {
    const files::Shape disc = Disc(40, 30, 0.4, 0.3, 0.2, 0.1);
    const std::vector<uint8_t> file = files::BuildShape(disc);
    CHECK(file.size() == files::kShapeHeaderBytes + 1200 && files::BuildShape(disc) == file);
    int w = 0, h = 0;
    CHECK(files::IsShapeFile(file.data(), file.size(), &w, &h) && w == 40 && h == 30);
    files::Shape wrong = disc;
    wrong.width = 41;
    CHECK(files::BuildShape(wrong).empty());

    // A PNG of it decodes to the same shape, byte for byte.
    std::vector<uint8_t> png, back;
    std::wstring id, why;
    files::Shape decoded;
    CHECK(image::EncodeShapePng(disc, &png, &why));
    CHECK(image::DecodeShape(png.data(), png.size(), &back, &id, &decoded, &why) == image::Status::Ok && back == file);
    CHECK(id == Sha256Of(file.data(), file.size()) && decoded.pixels == disc.pixels);
    // So does every level of grey; a cut-out with transparency gives its alpha, whatever its colours.
    files::Shape levels{256, 1, {}};
    for (int v = 0; v < 256; ++v) levels.pixels.push_back((uint8_t)v);
    CHECK(image::EncodeShapePng(levels, &png, &why) &&
          image::DecodeShape(png.data(), png.size(), &back, &id, &decoded, &why) == image::Status::Ok && decoded.pixels == levels.pixels);
    const std::vector<uint8_t> cut{0, 0, 128, 128, 10, 20, 30, 255, 0, 0, 0, 0, 64, 0, 0, 64};
    CHECK(image::EncodePremultipliedPng(4, 1, cut.data(), cut.size(), &png, &why) &&
          image::DecodeShape(png.data(), png.size(), &back, &id, &decoded, &why) == image::Status::Ok);
    CHECK(decoded.pixels == (std::vector<uint8_t>{128, 255, 0, 64}));

    const Sandbox box;
    const std::wstring path = files::ShapePath(L"f" + std::wstring(63, L'0')), info = files::InfoPath(L"f" + std::wstring(63, L'0'));
    const std::wstring name = L"f" + std::wstring(63, L'0');
    files::File f;
    files::Shape read;
    auto keep = [&](const std::vector<uint8_t> &bytes, const files::File &ini) {
        DeleteFileW(path.c_str());
        return Write(path, bytes) && Write(info, files::Serialize(ini));
    };
    CHECK(keep(file, Info(disc)) && files::LoadShapeInfo(name, &f, &why) && f.path == path && f.width == 40 && f.kind == files::Kind::Shape);
    CHECK(files::ReadShape(path, &read, &why) && read.pixels == disc.pixels);
    // Too short, too long, another size than its .ini's, sides out of range or that overflow, no header.
    auto refused = [&](std::vector<uint8_t> bytes, const files::File &ini) {
        return keep(bytes, ini) && !files::LoadShapeInfo(name, &f, &why) && !why.empty();
    };
    std::vector<uint8_t> bytes = file;
    bytes.pop_back();
    CHECK(refused(bytes, Info(disc)) && !files::ReadShape(path, &read, &why));
    bytes = file;
    bytes.push_back(0);
    CHECK(refused(bytes, Info(disc)) && !files::ReadShape(path, &read, &why));
    files::File other = Info(disc);
    other.width = 30, other.height = 40;
    CHECK(refused(file, other));
    for (const std::pair<uint32_t, uint32_t> size : {std::pair<uint32_t, uint32_t>{0, 30}, {4097, 1}, {0xFFFFFFFF, 0xFFFFFFFF}, {0x80000000, 2}}) {
        bytes = file;
        for (int k = 0; k < 4; ++k) bytes[8 + k] = (uint8_t)(size.first >> (8 * k)), bytes[12 + k] = (uint8_t)(size.second >> (8 * k));
        CHECK(!files::IsShapeFile(bytes.data(), bytes.size()) && refused(bytes, Info(disc)) && !files::ReadShape(path, &read, &why));
    }
    CHECK(refused({}, Info(disc)) && refused({'A', 'L'}, Info(disc)) && refused(std::vector<uint8_t>(file.size(), 0), Info(disc)));
    files::File picture = Info(disc);
    picture.kind = files::Kind::Picture;
    CHECK(refused(file, picture));
    // A second name for a file elsewhere, and a link.
    const std::wstring elsewhere = box.box + L"\\elsewhere.bin";
    CHECK(keep(file, Info(disc)) && Write(elsewhere, file) && DeleteFileW(path.c_str()));
    CHECK(CreateHardLinkW(path.c_str(), elsewhere.c_str(), nullptr) && !files::LoadShapeInfo(name, &f, &why) && !files::ReadShape(path, &read, &why));
    DeleteFileW(path.c_str());
    if (CreateSymbolicLinkW(path.c_str(), elsewhere.c_str(), SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE))
        CHECK(!files::LoadShapeInfo(name, &f, &why) && !files::ReadShape(path, &read, &why));
}

TEST(CommitFileShapeKeepsAShapeOnceAndRefusesTheRest) {
    const std::wstring root = ScratchDir(L"commit");
    scratch::PlainTarget target(root + L"\\store");
    const files::Shape disc = Disc(32, 18, 0.5, 0.3, 0.2, 0.1);
    const std::vector<uint8_t> file = files::BuildShape(disc);
    files::File claims = Info(disc);
    claims.width = claims.height = 7;  // worked out again from the shape
    std::wstring id;
    CHECK(store::CommitFile(target, Stage(root, file, claims), L"shape", &id) == commit::kOk && id == Sha256Of(file.data(), file.size()));
    files::File back;
    CHECK(files::Parse(scratch::ReadText(store::In(target, files::InfoPath(id)), files::kMaxInfoBytes), &back) &&
          back.kind == files::Kind::Shape && back.width == 32 && back.height == 18);
    CHECK(Exists(store::In(target, files::ShapePath(id))));
    CHECK(store::CommitFile(target, Stage(root, file, claims), L"shape", &id) == commit::kOk);
    std::vector<commit::Command> commands;
    CHECK(commit::Parse({L"--commit-file", ImportDir(root), L"shape"}, &commands) == commit::kOk && commands.size() == 1);
    CHECK(commit::Parse({L"--commit-file", ImportDir(root), L"mask"}, &commands) == commit::kBadArgs);

    auto refused = [&](const std::wstring &dir, const wchar_t *kind = L"shape") { return store::CommitFile(target, dir, kind) == commit::kFailed; };
    std::vector<uint8_t> bytes = file;
    bytes.pop_back();
    CHECK(refused(Stage(root, bytes, claims)));
    bytes = file;
    bytes.resize(bytes.size() + 4096);
    CHECK(refused(Stage(root, bytes, claims)));
    bytes = file;
    bytes[9] = 0xFF;  // 65312 wide
    CHECK(refused(Stage(root, bytes, claims)));
    bytes.assign((size_t)files::kMaxShapeFileBytes + 1, 0);
    std::copy(file.begin(), file.begin() + 16, bytes.begin());
    CHECK(refused(Stage(root, bytes, claims)));
    files::File picture = claims;
    picture.kind = files::Kind::Picture;
    CHECK(refused(Stage(root, file, picture)) && refused(Stage(root, file, claims), L"picture") && refused(Stage(root, file, claims), L"image"));
    std::wstring dir = Stage(root, file, claims);
    Write(dir + L"\\extra.txt", std::string("x"));
    CHECK(refused(dir));
    // A second name for a file elsewhere.
    dir = Stage(root, file, claims);
    DeleteFileW((dir + L"\\shape.bin").c_str());
    Write(root + L"\\elsewhere.bin", file);
    CHECK(CreateHardLinkW((dir + L"\\shape.bin").c_str(), (root + L"\\elsewhere.bin").c_str(), nullptr) && refused(dir));
    secure::RemoveTree(root);
}

// A theme package with layers, through the importer, the elevated helper and the exporter, against a
// scratch copy of the stores.
namespace {

struct Packages {
    std::wstring root = ScratchDir(L"package");
    scratch::PlainTarget target{root + L"\\store"};
    const files::Shape hills = Disc(64, 36, 0.5, 0.6, 0.3, 0.05), girl = Disc(48, 27, 0.3, 0.2, 0.15, 0.1);
    ~Packages() { secure::RemoveTree(root); }

    std::vector<uint8_t> Png(const files::Shape &s) {
        std::vector<uint8_t> png;
        std::wstring why;
        CHECK(image::EncodeShapePng(s, &png, &why));
        return png;
    }
    std::vector<uint8_t> WallpaperPng() {
        const image::Picture p = Smooth(64, 36);
        std::vector<uint8_t> png;
        std::wstring why;
        CHECK(image::EncodePng(p.width, p.height, p.bgra.data(), p.bgra.size(), &png, &why));
        return png;
    }
    // hills under girl, one shape between them twice, and three components among them.
    std::string ThemeXml(const std::string &more = "") {
        return Xml(Clock("a") + Layer("hills", "layers/far-hills.png") + Clock("b") + Layer("girl", "layers/girl.png") +
                       Layer("haze", "layers/far-hills.png") + Clock("c") + more,
                   "3", "wallpaper.png");
    }
    std::vector<uint8_t> Pack(const std::string &xml, std::vector<package::Item> more) {
        more.insert(more.begin(), {{"theme.xml", L"", {xml.begin(), xml.end()}}, {"wallpaper.png", L"", WallpaperPng()}});
        std::vector<uint8_t> zip;
        std::wstring why;
        if (!package::WriteToMemory(more, &zip, &why)) std::printf("  %s\n", ToUtf8(why).c_str());
        return zip;
    }
    // Stages the package; the import directory.
    staging::Result Stage(const std::vector<uint8_t> &zip, std::wstring *dir) {
        const std::wstring file = root + L"\\" + RandomHex(4) + L".altheme";
        Write(file, zip);
        *dir = ImportDir(root);
        const std::atomic<bool> cancel{false};
        return staging::Package(file, *dir, cancel, nullptr);
    }
    std::wstring Import(const std::vector<uint8_t> &zip) {
        std::wstring dir;
        const staging::Result r = Stage(zip, &dir);
        if (!r.ok) std::printf("  %s\n", ToUtf8(r.error).c_str());
        store::PackageResult installed;
        CHECK(r.ok && store::CommitPackage(target, dir, &installed) == commit::kOk);
        return installed.themeId;
    }
    std::vector<uint8_t> Export(const std::wstring &id, const Settings &s = {}) {
        std::vector<package::Item> items;
        std::vector<uint8_t> zip;
        std::wstring error;
        const bool ok = exporter::Build(id, s, scratch::ScratchStore(target), root, &items, &error) && package::WriteToMemory(items, &zip, &error);
        if (!ok) std::printf("  %s\n", ToUtf8(error).c_str());
        CHECK(ok);
        return zip;
    }
    // What a package says: its theme, and how many shapes it carries.
    theme::Theme Read(const std::vector<uint8_t> &zip, size_t *shapes) {
        package::Reader reader;
        std::wstring why;
        std::vector<uint8_t> xml;
        theme::Theme t;
        CHECK(reader.OpenBytes(zip, &why) && reader.Read(reader.Theme(), package::kMaxXmlBytes, &xml, &why) &&
              theme::Parse(std::string_view((const char *)xml.data(), xml.size()), theme::Form::Package, &t, &why));
        *shapes = reader.Layers().size();
        return t;
    }
    std::vector<std::wstring> Kept() {
        std::vector<std::wstring> ids;
        for (const files::Shape *s : {&hills, &girl}) {
            const std::vector<uint8_t> file = files::BuildShape(*s);
            ids.push_back(Sha256Of(file.data(), file.size()));
        }
        return ids;
    }
};

}  // namespace

TEST(AThemePackageCarriesItsLayersAndEachShapeOnce) {
    Packages p;
    const std::vector<uint8_t> zip =
        p.Pack(p.ThemeXml(), {{"layers/far-hills.png", L"", p.Png(p.hills)}, {"layers/girl.png", L"", p.Png(p.girl)}});
    const std::wstring id = p.Import(zip);
    const std::vector<std::wstring> kept = p.Kept();
    theme::Theme t;
    std::wstring why;
    CHECK(scratch::ScratchStore(p.target).LoadTheme(id, &t, &why));
    CHECK(t.Stack() == (Ids{L"a", L"hills", L"b", L"girl", L"haze", L"c"}) && t.layers.size() == 3);
    CHECK(t.layers[0].shape == kept[0] && t.layers[1].shape == kept[1] && t.layers[2].shape == kept[0] && t.layers[1].name == L"The girl");
    for (const std::wstring &shape : kept) CHECK(Exists(store::In(p.target, files::ShapePath(shape))));

    // Exported it names its layers, with two shapes; imported into empty stores and exported again, it is
    // the same package.
    const std::vector<uint8_t> first = p.Export(id);
    size_t shapes = 0;
    const theme::Theme packed = p.Read(first, &shapes);
    CHECK(shapes == 2 && packed.Stack() == t.Stack() && packed.layers[0].name == L"The hills" && packed.layers[0].shape == packed.layers[2].shape);
    Packages empty;
    CHECK(empty.Export(empty.Import(first)) == first);

    // Rearranged by the person, it is exported as they have it.
    Settings s;
    s.themeOverrides[id].order = Ids{L"hills", L"a", L"b", L"c", L"girl", L"haze"};
    CHECK(p.Read(p.Export(id, s), &shapes).Stack() == *s.themeOverrides[id].order && shapes == 2);
    // With another wallpaper of theirs in place of the theme's, it has no layers, and no shapes: a package
    // every version since format 1 reads.
    const image::Picture other = Smooth(80, 45);
    const std::vector<uint8_t> bmp = bitmap::Build(other.width, other.height, other.bgra.data(), other.bgra.size());
    const std::wstring mine = L"00000000000000aa", dir = store::In(p.target, WallpaperDir(mine));
    WallpaperInfo w;
    w.kind = WallpaperKind::Image;
    w.name = w.sourceName = L"mine.png";
    w.importedAt = L"2026-12-07T12:00:00";
    w.width = other.width;
    w.height = other.height;
    w.sha256 = Sha256Of(bmp.data(), bmp.size());
    CHECK(paths::CreateDirectories(dir) && Write(dir + L"\\image.bmp", bmp) && Write(dir + L"\\wallpaper.ini", ToUtf8(SerializeWallpaperInfo(w))));
    s.themeOverrides[id].wallpaper = mine;
    const theme::Theme without = p.Read(p.Export(id, s), &shapes);
    CHECK(shapes == 0 && without.layers.empty() && without.Stack() == (Ids{L"a", L"b", L"c"}));
    CHECK(theme::Normalize(without).find("format=\"1\"") != std::string::npos);
    // The built-in wallpaper likewise.
    s.themeOverrides[id].wallpaper = L"default";
    CHECK(p.Read(p.Export(id, s), &shapes).layers.empty() && shapes == 0);
    // A theme made of a picture has none.
    const std::wstring picture = p.root + L"\\mine.png";
    CHECK(Write(picture, p.WallpaperPng()));
    const std::wstring imported = ImportDir(p.root);
    const std::atomic<bool> cancel{false};
    store::PackageResult made;
    CHECK(staging::Media(picture, imported, cancel, nullptr).ok && store::CommitPackage(p.target, imported, &made) == commit::kOk);
    CHECK(p.Read(p.Export(made.themeId), &shapes).layers.empty() && shapes == 0);

    // A shape the library has lost: the theme goes without that layer.
    DeleteFileW(store::In(p.target, files::ShapePath(kept[1])).c_str());
    CHECK(p.Read(p.Export(id), &shapes).Stack() == (Ids{L"a", L"hills", L"b", L"haze", L"c"}) && shapes == 1);
}

TEST(AThemePackageAndItsLayersMustAgree) {
    Packages p;
    std::wstring dir;
    const package::Item hills{"layers/far-hills.png", L"", p.Png(p.hills)}, girl{"layers/girl.png", L"", p.Png(p.girl)};
    const std::string notPicture = "not a picture";
    // A shape missing, one nothing names, and one that is no picture.
    staging::Result r = p.Stage(p.Pack(p.ThemeXml(), {hills}), &dir);
    CHECK(!r.ok && r.error.find(L"layers/girl.png") != std::wstring::npos);
    r = p.Stage(p.Pack(p.ThemeXml(), {hills, girl, {"layers/more.png", L"", p.Png(p.girl)}}), &dir);
    CHECK(!r.ok && r.error.find(L"layers/more.png") != std::wstring::npos);
    r = p.Stage(p.Pack(p.ThemeXml(), {hills, {"layers/girl.png", L"", {notPicture.begin(), notPicture.end()}}}), &dir);
    CHECK(!r.ok && r.error.find(L"layers/girl.png") != std::wstring::npos);
    // More shapes than a theme has layers.
    std::vector<package::Item> nine{{"theme.xml", L"", {'<', 't', '/', '>'}}};
    for (int n = 0; n < 9; ++n) nine.push_back({"layers/" + std::to_string(n) + ".png", L"", {1}});
    std::vector<uint8_t> zip;
    std::wstring why;
    CHECK(!package::WriteToMemory(nine, &zip, &why) && why.find(L"layers") != std::wstring::npos);

    // The elevated side checks the staging again: a shape of the wrong length, one too many, one missing.
    auto refusedAfter = [&](const std::function<void(const std::wstring &)> &change) {
        const staging::Result staged = p.Stage(p.Pack(p.ThemeXml(), {hills, girl}), &dir);
        change(dir);
        return staged.ok && store::CommitPackage(p.target, dir) == commit::kFailed && !Exists(store::In(p.target, files::ShapePath(p.Kept()[0])));
    };
    CHECK(refusedAfter([](const std::wstring &d) { Write(d + L"\\layers\\girl\\shape.bin", std::string("ALSHAPE\1")); }));
    CHECK(refusedAfter([](const std::wstring &d) { CreateDirectoryW((d + L"\\layers\\more").c_str(), nullptr); }));
    CHECK(refusedAfter([](const std::wstring &d) { secure::RemoveTree(d + L"\\layers\\girl"); }));
    // A failure later on takes the shapes out again.
    p.target.FailWritesOf(L"theme.xml");
    CHECK(refusedAfter([](const std::wstring &) {}));
}

// A package of a format newer than this program reads says so, whatever else in it is new: an entry of a
// name there is none of yet, more entries, another compression.
TEST(AThemePackageOfANewerFormatIsToldFromADamagedOne) {
    Packages p;
    std::wstring dir;
    const package::Item hills{"layers/far-hills.png", L"", p.Png(p.hills)}, girl{"layers/girl.png", L"", p.Png(p.girl)};
    // An entry's name in its local header and in the directory, not where theme.xml names it.
    auto changed = [](std::vector<uint8_t> zip, const std::string &from, const std::string &to) {
        size_t times = 0;
        for (const auto &[signature, name] : {std::pair<std::string, size_t>{"PK\x03\x04", 30}, {"PK\x01\x02", 46}})
            for (size_t at = 0; at + name + from.size() <= zip.size(); ++at)
                if (std::equal(signature.begin(), signature.end(), zip.begin() + (ptrdiff_t)at) &&
                    std::equal(from.begin(), from.end(), zip.begin() + (ptrdiff_t)(at + name))) {
                    std::copy(to.begin(), to.end(), zip.begin() + (ptrdiff_t)(at + name));
                    ++times;
                }
        CHECK(times == 2);
        return zip;
    };
    const std::wstring newer = i18n::Tr("package.error.newer"), invalid = i18n::Tr("package.error.invalid"),
                       compressed = i18n::Tr("package.error.compressed");
    std::string xml = p.ThemeXml();
    const std::vector<uint8_t> now = p.Pack(xml, {hills, girl});
    const size_t at = xml.find("format=\"3\"");
    CHECK(at != std::string::npos);
    xml.replace(at, 10, "format=\"6\" depth=\"new\"");
    const std::vector<uint8_t> next = p.Pack(xml, {hills, girl});
    CHECK(p.Stage(now, &dir).ok && p.Stage(next, &dir).error == newer);
    for (const char *name : {"depths/girl.png", "layers/girl.exr", "layers/GIRL.png", "theme.xmlx/l.png"}) {
        const std::string entry = std::string(name).substr(0, 15);
        CHECK(p.Stage(changed(now, "layers/girl.png", entry), &dir).error == invalid);
        CHECK(p.Stage(changed(next, "layers/girl.png", entry), &dir).error == newer);
    }
    // A compressed entry: the method in its directory record.
    auto packed = [](std::vector<uint8_t> zip) {
        const std::string name = "layers/girl.png";
        const auto last = std::find_end(zip.begin(), zip.end(), name.begin(), name.end());
        *(last - 46 + 10) = 8;
        return zip;
    };
    CHECK(p.Stage(packed(now), &dir).error == compressed && p.Stage(packed(next), &dir).error == newer);
    // Cut short, or its theme.xml damaged: no package at all.
    std::vector<uint8_t> broken = changed(next, "layers/girl.png", "depths/girl.png");
    const std::string format = "format=\"6\"";
    *std::search(broken.begin(), broken.end(), format.begin(), format.end()) = 'F';
    CHECK(p.Stage(broken, &dir).error == invalid);
    broken = next;
    broken.resize(broken.size() - 10);
    CHECK(p.Stage(broken, &dir).error == invalid);
}

TEST(AShapeGoesWithTheLastThemeThatNamesIt) {
    Packages p;
    const std::vector<uint8_t> zip =
        p.Pack(p.ThemeXml(), {{"layers/far-hills.png", L"", p.Png(p.hills)}, {"layers/girl.png", L"", p.Png(p.girl)}});
    const std::wstring first = p.Import(zip), second = p.Import(zip);
    const std::vector<std::wstring> kept = p.Kept();
    for (const std::wstring &id : kept) {
        Age(store::In(p.target, files::ShapePath(id)));
        Age(store::In(p.target, files::InfoPath(id)));
    }
    auto there = [&] {
        return Exists(store::In(p.target, files::ShapePath(kept[0]))) && Exists(store::In(p.target, files::ShapePath(kept[1]))) &&
               Exists(store::In(p.target, files::InfoPath(kept[0])));
    };
    CHECK(there() && store::RemoveTheme(p.target, first) == commit::kOk && there());
    CHECK(store::RemoveTheme(p.target, second) == commit::kOk);
    for (const std::wstring &id : kept)
        CHECK(!Exists(store::In(p.target, files::ShapePath(id))) && !Exists(store::In(p.target, files::InfoPath(id))));
}

TEST(OnlyLayersThatCoverSomethingReachTheLockScreen) {
    Sandbox box;
    const std::string shape = box.Shape(Disc(64, 36, 0.5, 0.3, 0.2, 0.1)), wallpaper = box.Wallpaper(Smooth(64, 36));
    auto resolved = [&](const std::string &body, std::vector<std::wstring> *problems, const std::string &ref) {
        Settings s;
        s.theme = box.Theme(Parsed(Xml(body, "3", ref.c_str())));
        return ResolveTheme(s, L"", problems);
    };
    std::vector<std::wstring> problems;
    ResolvedTheme r = resolved(Layer("x", shape) + Clock("a") + Layer("y", shape) + Clock("b") + Layer("z", shape), &problems, wallpaper);
    CHECK(problems.empty() && r.components.size() == 2 && r.layers.size() == 2);
    CHECK(r.layers[0].id == L"y" && r.layers[0].over == 1 && r.layers[1].id == L"z" && r.layers[1].over == 2);
    CHECK(r.layers[0].shape == files::ShapePath(FromUtf8(shape)));
    // Over nothing that is shown.
    r = resolved("<component id=\"a\" ref=\"clock\" visible=\"false\"/>" + Layer("y", shape) + Clock("b"), &problems, wallpaper);
    CHECK(problems.empty() && r.layers.empty());
    // Its shape not there: the stack without it, said once.
    r = resolved(Clock("a") + Layer("y", kShape) + Clock("b") + Layer("z", shape), &problems, wallpaper);
    CHECK(problems.size() == 1 && r.layers.size() == 1 && r.layers[0].id == L"z" && r.layers[0].over == 2);
    // The built-in wallpaper, none, and the default one in place of one that is not there.
    problems.clear();
    CHECK(resolved(Clock("a") + Layer("y", shape), &problems, "default").layers.empty() && problems.empty());
    CHECK(resolved(Clock("a") + Layer("y", shape), &problems, "none").layers.empty() && problems.empty());
    CHECK(resolved(Clock("a") + Layer("y", shape), &problems, "dddddddddddddddd").layers.empty());
    WallpaperInfo plugin;
    plugin.kind = WallpaperKind::Plugin;
    CHECK(!TakesLayers(plugin));
    plugin.pluginLayers = {L"people"};
    CHECK(TakesLayers(plugin));

    // The steps a stack is drawn in.
    using layers::Steps;
    CHECK(Steps(3, {}, {}).size() == 1 && Steps(3, {0}, {true}).size() == 1 && Steps(3, {2}, {false}).size() == 1);
    const std::vector<layers::Step> steps = Steps(3, {1, 1, 3}, {true, false, true});
    CHECK(steps.size() == 3 && steps[0].last == 1 && steps[0].layer == 0 && steps[1].first == 1 && steps[1].last == 3 && steps[1].layer == 2 &&
          steps[2].first == 3 && steps[2].last == 3 && steps[2].layer == layers::kNone);
}

// A layer over one component is s*W + (1-s)*(the component over W), wherever the wallpaper lies: in every
// fit, around a focal point, darkened, blurred, and across two displays.
TEST(ALayerIsTheWallpaperAgainThroughItsShape) {
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    {
        Sandbox box;
        const files::Shape disc = Disc(160, 120, 0.62, 0.5, 0.2, 0.06);
        theme::Theme t = Parsed(Xml(Layer("girl", box.Shape(disc)), "3", box.Wallpaper(Smooth(320, 240)).c_str()));
        t.components = {Ring(L"ring", L"center")};
        t.layers[0].over = 1;
        const std::vector<MonitorInfo> one{Monitor(1, {0, 0, 640, 360})}, tall{Monitor(1, {0, 0, 270, 480})},
            two{Monitor(1, {0, 0, 400, 300}), Monitor(2, {400, 0, 800, 300})};
        struct Case {
            const std::vector<MonitorInfo> *monitors;
            Scaling fit;
            Focus focus;
            float brightness, blur;
        };
        for (const Case &c : {Case{&one, Scaling::Fill, {}, 1, 0}, Case{&one, Scaling::Fit, {}, 1, 0}, Case{&one, Scaling::Stretch, {}, 0.5f, 0},
                              Case{&one, Scaling::Fill, {0.2f, 0.9f}, 1, 0}, Case{&tall, Scaling::Fill, {0.4f, 0.5f}, 1, 0},
                              Case{&one, Scaling::Fill, {}, 0.8f, 2.0f}, Case{&tall, Scaling::Fit, {}, 1, 3.0f}, Case{&two, Scaling::Fill, {}, 1, 0},
                              Case{&two, Scaling::Fill, {}, 1, 2.0f}}) {
            t.fit = c.fit;
            t.focus = c.focus;
            t.brightness = c.brightness;
            t.blur = c.blur;
            theme::Theme uncovered = t, bare = t;
            uncovered.layers.clear();
            bare.layers.clear();
            bare.components.clear();
            Settings s;
            s.componentDisplays = ComponentDisplays::All;
            if (c.monitors->size() > 1) s.monitorMode = MonitorMode::Span;
            s.theme = box.Theme(t);
            const Picture covered = Locked(s, *c.monitors, 1);
            s.theme = box.Theme(uncovered);
            Picture expected = Locked(s, *c.monitors, 0);
            s.theme = box.Theme(bare);
            const Picture wallpaper = Locked(s, *c.monitors, 0);
            CHECK(Apart(covered, expected) > 40 && Apart(covered, wallpaper) > 40);  // it covers part of the ring
            // The shape where the logon screen's own arithmetic has the picture, not whole pixels.
            const double W = expected.width, H = expected.height, sx = W / 320, sy = H / 240;
            const double k = c.fit == Scaling::Fill ? std::max(sx, sy) : std::min(sx, sy);
            const double pw = c.fit == Scaling::Stretch ? W : 320 * k, ph = c.fit == Scaling::Stretch ? H : 240 * k;
            auto offset = [&](double canvas, double length, double focus) {
                return length > canvas ? std::clamp(canvas / 2 - focus * length, canvas - length, 0.0) : (canvas - length) / 2;
            };
            std::vector<uint8_t> placed =
                layers::Place(disc, offset(W, pw, c.fit == Scaling::Fill ? c.focus.x : 0.5), offset(H, ph, c.fit == Scaling::Fill ? c.focus.y : 0.5), pw, ph,
                              (int)W, (int)H);
            if (c.blur > 0) {
                std::vector<uint8_t> grey(placed.size() * 4);
                for (size_t i = 0; i < placed.size(); ++i) grey[i * 4] = placed[i];
                const std::vector<app::Screen> wall = app::Wall(s, *c.monitors, expected.width, expected.height);
                app::BlurWallpaper(grey.data(), expected.width, expected.height, c.blur, wall);
                for (size_t i = 0; i < placed.size(); ++i) placed[i] = grey[i * 4];
            }
            layers::Cover(expected.bgra.data(), wallpaper.bgra.data(), placed.data(), placed.size());
            const int apart = Apart(covered, expected);
            if (apart > 2) std::printf("  fit %d, focus %g,%g, blur %g, %zu display(s): %d apart\n", (int)c.fit, c.focus.x, c.focus.y, c.blur, c.monitors->size(), apart);
            CHECK(apart <= 2);
        }
    }
    if (SUCCEEDED(co)) CoUninitialize();
}

// A plugin's own front layer (plugins.h) goes over its blurred wallpaper where it has something, and leaves
// the rest as it was.
TEST(APluginsFrontLayerGoesOverItsBlurredWallpaper) {
    using Microsoft::WRL::ComPtr;
    Sandbox box;
    const std::wstring still = WallpaperImagePath(FromUtf8(box.Wallpaper(Smooth(64, 64))));
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    CHECK(SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION,
                                      &device, nullptr, &context)));
    if (!device) return;
    auto texture = [&](const std::vector<uint32_t> &pixels, UINT bind) {
        D3D11_TEXTURE2D_DESC d{};
        d.Width = d.Height = 64;
        d.MipLevels = d.ArraySize = 1;
        d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        d.SampleDesc.Count = 1;
        d.BindFlags = bind;
        const D3D11_SUBRESOURCE_DATA data{pixels.data(), 64 * 4, 0};
        ComPtr<ID3D11Texture2D> t;
        CHECK(SUCCEEDED(device->CreateTexture2D(&d, &data, &t)));
        return t;
    };
    // The plugin's frame grey all over; its front layer red in the left half, nothing in the right.
    std::vector<uint32_t> grey(64 * 64, 0xFF808080), half(64 * 64, 0);
    for (size_t i = 0; i < half.size(); ++i)
        if (i % 64 < 32) half[i] = 0xFFFF0000;
    ComPtr<ID3D11ShaderResourceView> frame, front;
    CHECK(SUCCEEDED(device->CreateShaderResourceView(texture(grey, D3D11_BIND_SHADER_RESOURCE).Get(), nullptr, &frame)) &&
          SUCCEEDED(device->CreateShaderResourceView(texture(half, D3D11_BIND_SHADER_RESOURCE).Get(), nullptr, &front)));
    for (const float blur : {0.0f, 5.0f}) {
        Presenter presenter;
        CHECK(presenter.UseDevice(device.Get()));
        Presenter::Target t;
        t.rect = t.canvas = {0, 0, 64, 64};
        t.wallpaper.source = plan::Source::Plugin;
        t.wallpaper.path = still;
        t.wallpaper.blur = blur;
        presenter.SetTargets({t});
        CHECK(presenter.LoadImageNow(still, still));
        Presenter::Picture p;
        p.kind = Presenter::Picture::Kind::Scene;
        p.scene = frame.Get();
        p.sceneW = p.sceneH = 64;
        p.sceneMix = 1.0f;
        p.front = front.Get();
        const ComPtr<ID3D11Texture2D> to = texture(grey, D3D11_BIND_RENDER_TARGET);
        CHECK(presenter.Draw(0, p, 0.0f, to.Get()));
        D3D11_TEXTURE2D_DESC d{};
        to->GetDesc(&d);
        d.BindFlags = 0;
        d.Usage = D3D11_USAGE_STAGING;
        d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Texture2D> staging;
        D3D11_MAPPED_SUBRESOURCE map{};
        CHECK(SUCCEEDED(device->CreateTexture2D(&d, nullptr, &staging)));
        context->CopyResource(staging.Get(), to.Get());
        CHECK(SUCCEEDED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &map)));
        const uint32_t *row = (const uint32_t *)((const uint8_t *)map.pData + 32 * map.RowPitch);
        const uint32_t left = row[8] & 0xFFFFFF, right = row[56] & 0xFFFFFF;
        if (left != 0xFF0000 || right != 0x808080) std::printf("  blur %g: %06x, %06x\n", blur, left, right);
        CHECK(left == 0xFF0000 && right == 0x808080);
        context->Unmap(staging.Get(), 0);
    }
}

// The picture a theme leaves lies over the one that takes its place and fades out: whole at first, then as
// far as Cover says, then gone -- and only on the displays that changed.
TEST(APictureThatGivesWayFadesOutOverTheNewOne) {
    using Microsoft::WRL::ComPtr;
    Sandbox box;
    const std::wstring still = WallpaperImagePath(FromUtf8(box.Wallpaper(Smooth(64, 32))));
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    CHECK(SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION,
                                      &device, nullptr, &context)));
    if (!device) return;
    const auto texture = [&](uint32_t colour, UINT bind) {
        const std::vector<uint32_t> pixels(64 * 32, colour);
        D3D11_TEXTURE2D_DESC d{};
        d.Width = 64;
        d.Height = 32;
        d.MipLevels = d.ArraySize = 1;
        d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        d.SampleDesc.Count = 1;
        d.BindFlags = bind;
        const D3D11_SUBRESOURCE_DATA data{pixels.data(), 64 * 4, 0};
        ComPtr<ID3D11Texture2D> t;
        CHECK(SUCCEEDED(device->CreateTexture2D(&d, &data, &t)));
        return t;
    };
    const auto picture = [&](uint32_t colour, ComPtr<ID3D11ShaderResourceView> *view) {
        CHECK(SUCCEEDED(device->CreateShaderResourceView(texture(colour, D3D11_BIND_SHADER_RESOURCE).Get(), nullptr, view->ReleaseAndGetAddressOf())));
        Presenter::Picture p;
        p.kind = Presenter::Picture::Kind::Scene;
        p.scene = view->Get();
        p.sceneW = 64;
        p.sceneH = 32;
        p.sceneMix = 1.0f;
        return p;
    };
    Presenter presenter;
    CHECK(presenter.UseDevice(device.Get()));
    Presenter::Target t;
    t.rect = t.canvas = {0, 0, 64, 32};
    t.wallpaper.source = plan::Source::Web;
    t.wallpaper.path = still;
    Presenter::Target beside = t;
    beside.rect = beside.canvas = {64, 0, 128, 32};
    presenter.SetTargets({t, beside});
    CHECK(presenter.LoadImageNow(still, still));
    const auto drawn = [&](size_t i, const Presenter::Picture &p) -> uint32_t {
        const ComPtr<ID3D11Texture2D> to = texture(0, D3D11_BIND_RENDER_TARGET);
        CHECK(presenter.Draw(i, p, 0.0f, to.Get()));
        D3D11_TEXTURE2D_DESC d{};
        to->GetDesc(&d);
        d.BindFlags = 0;
        d.Usage = D3D11_USAGE_STAGING;
        d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Texture2D> staging;
        D3D11_MAPPED_SUBRESOURCE map{};
        CHECK(SUCCEEDED(device->CreateTexture2D(&d, nullptr, &staging)));
        context->CopyResource(staging.Get(), to.Get());
        CHECK(SUCCEEDED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &map)));
        const uint32_t at = ((const uint32_t *)((const uint8_t *)map.pData + 16 * map.RowPitch))[40] & 0xFFFFFF;
        context->Unmap(staging.Get(), 0);
        return at;
    };
    ComPtr<ID3D11ShaderResourceView> redView, blueView;
    const Presenter::Picture red = picture(0xFFFF0000, &redView), blue = picture(0xFF0000FF, &blueView);
    CHECK(drawn(0, red) == 0xFF0000 && !presenter.Covered());
    CHECK(presenter.Hold({0}, {red, red}) && presenter.Covered());
    presenter.SetTargets({t, beside});
    CHECK(drawn(0, blue) == 0xFF0000 && drawn(1, blue) == 0x0000FF);
    presenter.Cover(0.5f);
    const uint32_t half = drawn(0, blue);
    if (std::abs((int)(half >> 16) - 128) > 1 || std::abs((int)(half & 0xFF) - 128) > 1) std::printf("  half way: %06x\n", half);
    CHECK(std::abs((int)(half >> 16) - 128) <= 1 && std::abs((int)(half & 0xFF) - 128) <= 1 && !(half & 0xFF00));
    presenter.Cover(0.0f);
    CHECK(!presenter.Covered() && drawn(0, blue) == 0x0000FF);
}

// hills under girl and three components, one under both, one between them with glass, one on top: the same
// picture from the logon screen and from the settings app, whole or as the components alone laid over the
// wallpaper, and as the theme's cover; and the same again when the person's order swaps the layers. None of the
// components shows the time or the date: along the edge of a shape that changes every day the two may be a level
// further apart on some days.
TEST(AStackIsDrawnAlikeEverywhere) {
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    {
        Sandbox box;
        theme::Theme t = Parsed(Xml(Layer("hills", box.Shape(Disc(192, 108, 0.35, 0.5, 0.15, 0.04))) +
                                        Layer("girl", box.Shape(Disc(256, 144, 0.6, 0.45, 0.12, 0.08))),
                                    "3", box.Wallpaper(Smooth(960, 540)).c_str()));
        t.components = {Ring(L"low", L"center"),
                        {L"middle", L"volume", true, {{L"p1.anchor", L"center"}, {L"p1.size", L"12"}, {L"p1.offset-x", L"4"}}},
                        {L"high", L"spectrum_ring", true, {{L"p1.anchor", L"right"}, {L"p1.size", L"14"}, {L"center.content", L"circle"}, {L"p1.offset-x", L"12"}}}};
        t.layers[0].over = 1;
        t.layers[1].over = 2;
        const std::vector<MonitorInfo> one{Monitor(1, {0, 0, 960, 540})};
        for (const float blur : {0.0f, 1.5f}) {
            t.blur = blur;
            Settings s;
            s.theme = box.Theme(t);
            const Picture locked = Locked(s, one, 2);
            Write(paths::SettingsPath(), ToUtf8(SerializeSettings(s)));
            app::Library library(app::DiskStores());
            app::Pictures pictures(library);
            const theme::Theme shown = library.Edited(s.theme);
            Picture whole, under, over;
            CHECK(pictures.Theme(shown, 960, 540, app::Draw::Everything, &whole, nullptr, nullptr, L"", nullptr, s.theme));
            CHECK(pictures.Theme(shown, 960, 540, app::Draw::WallpaperOnly, &under, nullptr, nullptr, L"", nullptr, s.theme));
            // Drawn on another thread, as the library draws its pictures, it is the same picture.
            CHECK(Same(DrawnAside(pictures, shown, 960, 540, app::Draw::Everything, {}, s.theme), whole));
            CHECK(Same(DrawnAside(pictures, shown, 960, 540, app::Draw::WallpaperOnly, {}, s.theme), under));
            // The layers show in it: without them it is another picture.
            theme::Theme bare = shown;
            bare.layers.clear();
            Picture without;
            CHECK(pictures.Theme(bare, 960, 540, app::Draw::Everything, &without, nullptr, nullptr, L"", nullptr, s.theme) && Apart(without, whole) > 40);
            // The two draw it to within two levels; three where it is blurred, as the graphics card and the
            // processor blur the wallpaper and the shapes to within a level or two (gpublur_tests.cpp), and
            // the glass over them makes colours more vivid, and that difference with them.
            const int apart = Apart(locked, whole);
            if (apart > 2) std::printf("  blur %g: the logon screen and the settings app are %d apart\n", blur, apart);
            CHECK(apart <= (blur > 0.0f ? 3 : 2));

            // The components alone, which the page lays over the wallpaper it plays: what the layers cover is
            // cut out.
            theme::Theme flat = shown;
            flat.components[1] = Ring(L"middle", L"right");
            CHECK(pictures.Theme(flat, 960, 540, app::Draw::Everything, &whole, nullptr, nullptr, L"", nullptr, s.theme));
            CHECK(pictures.Theme(flat, 960, 540, app::Draw::ComponentsOnly, &over, nullptr, nullptr, L"", nullptr, s.theme));
            for (size_t i = 0; i < over.bgra.size(); ++i)
                if (i % 4 != 3) under.bgra[i] = (uint8_t)std::min(255, over.bgra[i] + (under.bgra[i] * (255 - over.bgra[i | 3]) + 127) / 255);
            CHECK(Apart(under, whole) <= 2);
            // A component the page draws itself, whole and alone, and covers with what it is given for it: the
            // same as with the layers cut out of it here. The lowest has both layers over it, the highest none.
            CHECK(pictures.Covered(flat) == (std::map<std::wstring, size_t>{{L"low", 0}, {L"middle", 1}}));
            for (const auto &[instance, lowest] : pictures.Covered(flat)) {
                theme::Theme alone = flat;
                for (theme::Instance &i : alone.components) i.visible = i.id == instance;
                Picture cut, cover;
                CHECK(pictures.Theme(alone, 960, 540, app::Draw::ComponentsOnly, &cut) && pictures.Cover(flat, lowest, 960, 540, {}, &cover));
                alone.layers.clear();
                CHECK(pictures.Theme(alone, 960, 540, app::Draw::ComponentsOnly, &over) && Apart(over, cut) > 40);
                for (size_t i = 0; i < over.bgra.size(); ++i) over.bgra[i] = (uint8_t)((over.bgra[i] * cover.bgra[i | 3] + 127) / 255);
                CHECK(Apart(over, cut) <= 1);
            }
            // Another place or look of the wallpaper is another cover; another order, or a component changed, is not.
            theme::Theme other = flat;
            std::swap(other.components[0], other.components[2]);
            CHECK(app::Pictures::CoverKey(other) == app::Pictures::CoverKey(flat));
            other.focus.x = 0.25f;
            CHECK(app::Pictures::CoverKey(other) != app::Pictures::CoverKey(flat));
            // None for a hidden component, nor once the layers' wallpaper is gone.
            other = flat;
            other.components[0].visible = false;
            CHECK(pictures.Covered(other).size() == 1);
            other.wallpaper = L"default";
            CHECK(pictures.Covered(other).empty());

            // Swapped by the person's order: nothing changes.
            s.themeOverrides[s.theme].order = Ids{L"low", L"girl", L"middle", L"hills", L"high"};
            CHECK(Apart(Locked(s, one, 2), locked) == 0);
            // But a layer moved past a component does.
            s.themeOverrides[s.theme].order = Ids{L"low", L"hills", L"girl", L"middle", L"high"};
            CHECK(Apart(Locked(s, one, 2), locked) > 10);
        }

        // The cover the Workshop shows has the layers too.
        Settings s;
        t.blur = 0.0f;
        const std::wstring with = box.Theme(t);
        t.layers.clear();
        const std::wstring bare = box.Theme(t);
        Picture a, b;
        CHECK(app::themepreview::Cover(s, with, DiskStore(), box.box + L"\\with.jpg").ok && LoadPicture(box.box + L"\\with.jpg", 0, &a));
        CHECK(app::themepreview::Cover(s, bare, DiskStore(), box.box + L"\\bare.jpg").ok && LoadPicture(box.box + L"\\bare.jpg", 0, &b));
        CHECK(Apart(a, b) > 40);
    }
    if (SUCCEEDED(co)) CoUninitialize();
}

// The displays as an HDR display shows them (Presenter::DrawLit), scRGB at an SDR white of `white` nits brought
// back into eight bits at the same white; and the brightest value read, in scRGB.
static Picture LockedLit(const Settings &s, const std::vector<MonitorInfo> &monitors, float white, float *brightest) {
    const plan::Plan plan = plan::Build(s, monitors, DiskStore());
    offscreen::Screen screen;
    std::wstring why;
    Picture wall;
    const RECT bounds = VirtualBounds(monitors);
    wall.width = (UINT)(bounds.right - bounds.left);
    wall.height = (UINT)(bounds.bottom - bounds.top);
    wall.bgra.assign((size_t)wall.width * wall.height * 4, 0);
    *brightest = 0.0f;
    if (!screen.Open(plan, s, app::UserFormat(), &why)) {
        std::printf("  %s\n", ToUtf8(why).c_str());
        CHECK(false);
        return wall;
    }
    for (size_t i = 0; i < plan.displays.size(); ++i) {
        const RECT &r = plan.displays[i].rect;
        const UINT w = (UINT)(r.right - r.left), h = (UINT)(r.bottom - r.top);
        std::vector<float> lit;
        CHECK(screen.DrawLit(i, w, h, white, &lit));
        if (lit.size() != (size_t)w * h * 4) continue;
        for (UINT y = 0; y < h; ++y)
            for (UINT x = 0; x < w; ++x) {
                const float *rgba = &lit[((size_t)y * w + x) * 4];
                uint8_t *bgra = &wall.bgra[(((size_t)r.top - bounds.top + y) * wall.width + r.left - bounds.left + x) * 4];
                for (int c = 0; c < 3; ++c) {
                    *brightest = std::max(*brightest, rgba[c]);
                    const float v = displaylight::FromScRgb(rgba[c], white);
                    bgra[2 - c] = (uint8_t)std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f);
                }
                bgra[3] = 255;
            }
    }
    return wall;
}

TEST(AThemeLooksTheSameThroughTheHdrComposition) {
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    {
        Sandbox box;
        // Layers, coloured areas, glass, words: what the logon screen draws, through the composition of half floats.
        theme::Theme t = Parsed(Xml(Layer("hills", box.Shape(Disc(192, 108, 0.35, 0.5, 0.15, 0.04))) +
                                        Layer("girl", box.Shape(Disc(256, 144, 0.6, 0.45, 0.12, 0.08))),
                                    "3", box.Wallpaper(Smooth(960, 540)).c_str()));
        t.components = {Ring(L"low", L"center"),
                        {L"middle", L"volume", true, {{L"p1.anchor", L"center"}, {L"p1.size", L"12"}, {L"p1.offset-x", L"4"}}},
                        {L"time", L"clock", true, {{L"p1.anchor", L"left"}}}};
        t.layers[0].over = 1;
        t.layers[1].over = 2;
        const std::vector<MonitorInfo> one{Monitor(1, {0, 0, 960, 540})};
        for (const float blur : {0.0f, 1.5f}) {
            t.blur = blur;
            Settings s;
            s.theme = box.Theme(t);
            // In the same minute, for the clock.
            SYSTEMTIME now{};
            GetLocalTime(&now);
            if (now.wSecond >= 50) Sleep((61 - now.wSecond) * 1000);
            const Picture sdr = Locked(s, one, 2);
            for (const float white : {80.0f, 200.0f, 480.0f}) {
                float brightest = 0.0f;
                const Picture back = LockedLit(s, one, white, &brightest);
                // The eight-bit picture, but for rounding: the composition keeps more than eight bits between the steps
                // it is drawn in, where each of the eight-bit picture's rounds. Almost all of it is within a level; where
                // a few steps lie over each other (glass over layers over a component) up to three apart.
                size_t over = 0, values = 0;
                for (size_t k = 0; k < sdr.bgra.size() && k < back.bgra.size(); ++k)
                    if (k % 4 != 3) ++values, over += std::abs((int)sdr.bgra[k] - (int)back.bgra[k]) > 1;
                const int apart = Apart(sdr, back);
                if (apart > 1) std::printf("  blur %g, white %g: %d levels apart at most, %zu of %zu values more than one\n", blur, white, apart, over, values);
                CHECK(apart <= 3);
                CHECK(over * 1000 <= values);
                // SDR content reaches SDR white and no further: scRGB's white / 80.
                CHECK(brightest <= white / 80.0f * 1.001f);
            }
        }
    }
    if (SUCCEEDED(co)) CoUninitialize();
}

// An HDR still keeps its light on a display in HDR: the scRGB of its nits, past SDR white, whatever the display's SDR
// white; an SDR display shows its SDR picture.
TEST(AnHdrStillKeepsItsLightOnADisplayInHdr) {
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    {
        Sandbox box;
        const int w = 64, h = 32;
        // 40 nits on the left, 320 on the right.
        std::vector<float> rgba((size_t)w * h * 4);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x)
                for (int c = 0; c < 4; ++c) rgba[((size_t)y * w + x) * 4 + c] = c == 3 ? 1.0f : x < w / 2 ? 0.5f : 4.0f;
        const std::vector<uint8_t> dds = hdrstill::Build(w, h, rgba.data(), rgba.size());
        WallpaperInfo info;
        info.id = NewWallpaperId();
        info.kind = WallpaperKind::Image;
        info.name = info.sourceName = L"night.jxr";
        info.importedAt = L"2026-12-21T12:00:00";
        info.width = w;
        info.height = h;
        info.hdr = L"pq";
        info.hdrPeak = hdrstill::Peak(dds.data(), dds.size());
        info.sha256 = Sha256Of(dds.data(), dds.size());
        const std::vector<uint8_t> sdr = hdrstill::ToSdr(dds.data(), dds.size(), info.hdrPeak);
        paths::CreateDirectories(WallpaperDir(info.id));
        Write(WallpaperHdrImagePath(info.id), dds);
        Write(WallpaperStillPath(info.id), bitmap::Build(w, h, sdr.data(), sdr.size()));
        Write(WallpaperInfoPath(info.id), ToUtf8(SerializeWallpaperInfo(info)));
        Settings s;
        s.theme = box.Theme(Parsed(Xml("", "3", ToUtf8(info.id).c_str())));
        const std::vector<MonitorInfo> one{Monitor(1, {0, 0, w, h})};
        // On an SDR display, its SDR picture.
        Picture expected;
        expected.width = w;
        expected.height = h;
        expected.bgra = sdr;
        CHECK(Apart(Locked(s, one, 0), expected) <= 1);

        const plan::Plan plan = plan::Build(s, one, DiskStore());
        CHECK(plan.displays.size() == 1 && plan.displays[0].wallpaper.hdrPath == WallpaperHdrImagePath(info.id) &&
              plan.displays[0].wallpaper.path == WallpaperStillPath(info.id));
        offscreen::Screen screen;
        std::wstring why;
        CHECK(screen.Open(plan, s, app::UserFormat(), &why));
        for (const float white : {80.0f, 200.0f, 480.0f}) {
            std::vector<float> lit;
            // The first asks for the still, which is read aside; until then its SDR picture shows.
            CHECK(screen.DrawLit(0, w, h, white, &lit));
            for (int i = 0; i < 5000 && screen.presenter().ImageStatus(WallpaperHdrImagePath(info.id)) == Presenter::ImageState::Reading; ++i) Sleep(1);
            CHECK(screen.DrawLit(0, w, h, white, &lit) && lit.size() == (size_t)w * h * 4);
            if (lit.size() != (size_t)w * h * 4) continue;
            for (const auto &[x, nits] : {std::pair<int, float>{8, 40.0f}, std::pair<int, float>{56, 320.0f}})
                for (int c = 0; c < 3; ++c) {
                    const float got = lit[((size_t)(h / 2) * w + x) * 4 + c];
                    if (std::fabs(got - nits / 80.0f) > nits / 80.0f * 0.02f) std::printf("  white %g: %g nits came out as %g nits\n", white, nits, got * 80.0f);
                    CHECK(std::fabs(got - nits / 80.0f) <= nits / 80.0f * 0.02f);
                }
        }
    }
    if (SUCCEEDED(co)) CoUninitialize();
}

// A scene's frames are pictures of the display, on which it lies as the theme's fit and focal point say: its
// layers cover the components where the same wallpaper's do, still or moving, sharp or blurred.
TEST(LayersLieOverASceneAsOverItsPicture) {
    using Microsoft::WRL::ComPtr;
    Sandbox box;
    theme::Theme t;
    t.name = L"t";
    t.wallpaper = FromUtf8(box.Wallpaper(Smooth(1200, 500)));
    t.focus = {0.3f, 0.5f};
    t.components.push_back(Ring(L"ring", L"center"));
    t.layers.push_back({L"girl", L"girl", FromUtf8(box.Shape(Disc(1200, 500, 0.35, 0.45, 0.06, 0.004))), 1});
    const std::vector<MonitorInfo> monitors{Monitor(1, {0, 0, 600, 600})};
    for (const float blur : {0.0f, 1.0f})
        for (const Scaling fit : {Scaling::Fill, Scaling::Fit, Scaling::Stretch}) {
            t.blur = blur;
            t.fit = fit;
            Settings s;
            s.theme = box.Theme(t);
            const Picture still = Locked(s, monitors, 1);
            theme::Theme bare = t;
            bare.components.clear();
            bare.layers.clear();
            bare.blur = 0;
            Settings alone;
            alone.theme = box.Theme(bare);
            Picture frame = Locked(alone, monitors, 0);
            bare.components = t.components;
            bare.blur = blur;
            alone.theme = box.Theme(bare);
            const Picture uncovered = Locked(alone, monitors, 0);

            offscreen::Screen screen;
            std::wstring why;
            Picture live;
            CHECK(screen.Open(plan::Build(s, monitors, DiskStore()), s, app::UserFormat(), &why));
            D3D11_TEXTURE2D_DESC d{};
            d.Width = d.Height = 600;
            d.MipLevels = d.ArraySize = 1;
            d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
            d.SampleDesc.Count = 1;
            d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            const D3D11_SUBRESOURCE_DATA pixels{frame.bgra.data(), 2400, 0};
            ComPtr<ID3D11Texture2D> texture;
            ComPtr<ID3D11ShaderResourceView> view;
            CHECK(SUCCEEDED(screen.presenter().device()->CreateTexture2D(&d, &pixels, &texture)) &&
                  SUCCEEDED(screen.presenter().device()->CreateShaderResourceView(texture.Get(), nullptr, &view)));
            Presenter::Picture p;
            p.kind = Presenter::Picture::Kind::Scene;
            p.scene = view.Get();
            p.sceneW = p.sceneH = 600;
            p.sceneFramed = true;
            p.sceneMix = 1;
            screen.Show(0, p);
            CHECK(screen.Draw(0, 600, 600, &live));
            if (Apart(still, live) > 3 || Apart(still, uncovered) < 40) std::printf("  blur %g, fit %d: %d apart, %d covered\n", blur, (int)fit, Apart(still, live), Apart(still, uncovered));
            CHECK(Apart(still, live) <= 3 && Apart(still, uncovered) >= 40);
        }
}

TEST(ASceneSLayersAreNamedWithoutShapes) {
    const auto node = [](const std::string &id) { return "<layer id=\"" + id + "\" name=\"The " + id + "\"/>"; };
    const theme::Theme t = Parsed(Xml(Clock("a") + node("layer-2") + Clock("b") + node("particles-1")));
    CHECK(t.layers.size() == 2 && t.layers[0].OfScene() && t.layers[1].over == 2 && t.Stack() == (Ids{L"a", L"layer-2", L"b", L"particles-1"}));
    const std::string normal = theme::Normalize(t);
    CHECK(normal.find("format=\"3\"") != std::string::npos && normal.find("shape") == std::string::npos && theme::Normalize(Parsed(normal)) == normal);
    // One kind in a theme; up to 64 of a scene's.
    CHECK(!Parses(Xml(node("x") + Layer("y"))) && !Parses(Xml(Layer("y") + node("x"))));
    std::string many, own = Layer("a");
    for (int n = 0; n < 64; ++n) many += node("layer-" + std::to_string(n));
    CHECK(Parses(Xml(many)) && !Parses(Xml(many + node("more"))));
    own.insert(own.size() - 2, " own=\"true\"");
    CHECK(Parsed(Xml(own)).layers[0].own && theme::Normalize(Parsed(Xml(own))).find("own=\"true\"") != std::string::npos);
    CHECK(!Parses(Xml(own + Layer("b"))) && !Parses(Xml("<layer id=\"a\" name=\"n\" own=\"true\"/>")));
    // They name no file, whichever form the theme is in.
    theme::Theme packed = t;
    CHECK(theme::ToPackage(&packed, L"wallpaper.alscene", {{L"clock", L"components/clock.xml"}}, nullptr) && packed.layers[0].shape.empty());
    // The person's order may hold as many as that beside the components.
    std::wstring order;
    for (int n = 0; n < 128; ++n) order += (n ? L",x" : L"x") + std::to_wstring(n);
    const std::wstring key = L"theme = default\ntheme.default.order = ";
    CHECK(ParseSettings(key + order).OverridesFor(L"default").order->size() == 128 && !ParseSettings(key + order + L",y").OverridesFor(L"default").order);
}

TEST(ASceneIsDividedWhereComponentsLie) {
    using layers::Divided;
    CHECK(Divided({}).empty() && Divided({0, 0}).empty());
    CHECK(Divided({0, 1, 1, 2, 2}) == (std::vector<size_t>{1, 3}));
    // Of more than four depths the topmost.
    CHECK(Divided({1, 2, 3, 4, 5, 6}) == (std::vector<size_t>{2, 3, 4, 5}) && Divided({1, 2, 3}, 2) == (std::vector<size_t>{1, 2}));
}

namespace {

// Premultiplied light and cover, as the pieces of a scene are, and as a layer by itself is kept.
image::Picture Soft(int w, int h, double cx, double cy, double radius, const int (&bgr)[3], bool light = false) {
    const files::Shape disc = Disc(w, h, cx, cy, radius, 0.05);
    image::Picture p;
    p.width = w;
    p.height = h;
    for (const uint8_t a : disc.pixels) {
        for (const int c : bgr) p.bgra.push_back((uint8_t)std::lround(c * a / 255.0));
        p.bgra.push_back(light ? 0 : a);
    }
    return p;
}
image::Picture Laid(image::Picture under, const image::Picture &over) {
    for (size_t i = 0; i < under.bgra.size(); i += 4)
        for (int c = 0; c < 4; ++c)
            under.bgra[i + c] = (uint8_t)std::min(255L, std::lround(over.bgra[i + c] + under.bgra[i + c] * (255 - over.bgra[i + 3]) / 255.0));
    return under;
}
bool ViewOf(ID3D11Device *device, const image::Picture &p, ID3D11ShaderResourceView **view) {
    const CD3D11_TEXTURE2D_DESC d(DXGI_FORMAT_B8G8R8A8_UNORM, (UINT)p.width, (UINT)p.height, 1, 1);
    const D3D11_SUBRESOURCE_DATA data{p.bgra.data(), (UINT)p.width * 4, 0};
    Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
    return SUCCEEDED(device->CreateTexture2D(&d, &data, &texture)) && SUCCEEDED(device->CreateShaderResourceView(texture.Get(), nullptr, view));
}
// `over` with no more light than takes what is under it to white, as a scene's pieces are given.
image::Picture Limited(image::Picture over, const image::Picture &under) {
    for (size_t i = 0; i < over.bgra.size(); ++i)
        if (i % 4 < 3) over.bgra[i] = (uint8_t)std::min<long>(over.bgra[i], 255 - std::lround(under.bgra[i] * (255 - over.bgra[i / 4 * 4 + 3]) / 255.0));
    return over;
}
std::string Scene(Sandbox &box, const image::Picture &still, const std::string &body) {
    const std::vector<uint8_t> bmp = bitmap::Build(still.width, still.height, still.bgra.data(), still.bgra.size());
    WallpaperInfo w;
    w.id = NewWallpaperId();
    w.kind = WallpaperKind::Scene;
    w.name = w.sourceName = L"s.alscene";
    w.importedAt = L"2026-12-08T12:00:00";
    w.width = still.width;
    w.height = still.height;
    w.sha256 = Sha256Of(bmp.data(), bmp.size());
    paths::CreateDirectories(WallpaperDir(w.id));
    Write(WallpaperDir(w.id) + L"\\scene.xml", "<scene format=\"2\" name=\"s\" width=\"320\" height=\"240\">" + body + "</scene>");
    Write(WallpaperDir(w.id) + L"\\still.bmp", bmp);
    Write(WallpaperInfoPath(w.id), ToUtf8(SerializeWallpaperInfo(w)));
    WallpaperInfo read;
    std::wstring why;
    if (!LoadWallpaper(w.id, &read, &why)) std::printf("  %s\n", ToUtf8(why).c_str());
    (void)box;
    return ToUtf8(w.id);
}

}  // namespace

TEST(ASceneSLayersAreFoundInItsOrder) {
    Sandbox box;
    const std::string scene = Scene(box, Smooth(32, 24), "<fill id=\"sky\" color=\"#204060\"/><fill id=\"her\" color=\"#204060\"/>"
                                                         "<group id=\"front\"><fill id=\"inside\" color=\"#204060\"/></group><fill id=\"top\" color=\"#204060\"/>");
    std::vector<std::wstring> problems;
    const auto resolved = [&](const std::string &body, const std::string &ref) {
        Settings s;
        s.theme = box.Theme(Parsed(Xml(body, "3", ref.c_str())));
        problems.clear();
        return ResolveTheme(s, L"", &problems);
    };
    const auto names = [](const ResolvedTheme &r) {
        std::wstring all;
        for (const ResolvedLayer &l : r.layers) all += l.id + std::to_wstring(l.over) + (l.shape.empty() && l.own.empty() ? L" " : L"? ");
        return all;
    };
    const auto node = [](const std::string &id) { return "<layer id=\"" + id + "\" name=\"n\"/>"; };
    const std::string hidden = "<component id=\"h\" ref=\"clock\" visible=\"false\"/>";
    CHECK(names(resolved(Clock("a") + node("her") + node("front") + Clock("b") + node("top"), scene)) == L"her1 top2 " && problems.empty());
    // One with nothing between it and the next below it goes with that one, and a hidden component keeps its place.
    CHECK(names(resolved(node("her") + Clock("a") + node("front") + hidden + node("top"), scene)) == L"front1 top1 " && problems.empty());
    // The lowest of the scene, one in a group, one it does not have, and one out of its order: each passed over, said once.
    for (const char *id : {"sky", "inside", "nobody"}) CHECK(names(resolved(Clock("a") + node(id) + node("top"), scene)) == L"top1 " && problems.size() == 1);
    CHECK(names(resolved(Clock("a") + node("top") + Clock("b") + node("her"), scene)) == L"top1 " && problems.size() == 1);
    // On another wallpaper there are none.
    CHECK(names(resolved(Clock("a") + node("her"), box.Wallpaper(Smooth(32, 24)))).empty());
    // The still is wanted in pieces once the still itself is there, which it is for a scene without values of its own.
    Settings s;
    s.theme = box.Theme(Parsed(Xml(Clock("a") + node("her") + Clock("b") + node("top"), "3", scene.c_str())));
    const std::vector<MonitorInfo> one{Monitor(1, {0, 0, 64, 48})};
    plan::Plan p = plan::Build(s, one, DiskStore());
    const plan::Wallpaper &w = p.displays[0].wallpaper;
    StillKind kind = StillKind::Own;
    CHECK(w.DividedScene() && w.Pieces() == (Ids{L"her", L"top"}) && w.stillParts.size() == 3 && !w.hasStillParts);
    CHECK(StillToDraw(p, {}, &kind) == &w && kind == StillKind::Parts && !StillToDraw(p, {}) && !StillToDraw(p, {w.stillParts[0]}, &kind));
    paths::CreateDirectories(StillsDir());
    const image::Picture picture = Smooth(32, 24);
    const std::vector<std::wstring> files = w.stillParts;
    for (const std::wstring &f : files) {
        CHECK(!plan::Build(s, one, DiskStore()).displays[0].wallpaper.hasStillParts);
        Write(f, bitmap::BuildPiece(32, 24, picture.bgra.data(), picture.bgra.size()));
    }
    const plan::Plan there = plan::Build(s, one, DiskStore());
    CHECK(there.displays[0].wallpaper.hasStillParts && !StillToDraw(there, {}, &kind) && StillToDraw(there, {}, &kind, {files[0]}) && kind == StillKind::Parts);
    // They stay beside the still they were drawn with, and go with it.
    KeepOnlyStill(files[0], files);
    CHECK(plan::Build(s, one, DiskStore()).displays[0].wallpaper.hasStillParts);
    KeepOnlyStill(SceneStillPath(s.theme, FromUtf8(scene), {{L"x", L"1"}}));
    CHECK(!plan::Build(s, one, DiskStore()).displays[0].wallpaper.hasStillParts);
}

// A ring under a figure, another between her and light with a second figure, as layers by themselves over the
// picture they were built as and as a scene's pieces: what is under each piece, then the components, then the
// piece. Where no component is, the picture is the whole one.
// The layers of a plugin's picture (plugin.h <layers>) are no part of its theme's file: they stand over every
// component until the person puts one among them, or under every one in a theme that had switched off what they
// replace, so that each theme looks as it did before the plugin had them.
TEST(APluginsLayersStandOverTheComponentsUntilOneIsMoved) {
    theme::Theme t = Parsed(Xml(Clock("a") + Clock("b")));
    const std::string written = theme::Normalize(t);
    theme::TakePluginLayers(&t, {L"people", L"desks"}, 0, L"high-character");
    CHECK(t.layers.size() == 2 && t.layers[0].plugins && t.layers[0].OfScene() && theme::Normalize(t) == written);
    const auto stack = [&](const ThemeOverrides &o) { return theme::Edited(t, o).Stack(); };
    ThemeOverrides o;
    CHECK(stack(o) == (Ids{L"a", L"b", L"people", L"desks"}));
    // One the person added before, and an order from before that names no layer: under them too, as on the screen then.
    o.instances[L"c"].ref = L"clock";
    CHECK(stack(o) == (Ids{L"a", L"b", L"c", L"people", L"desks"}));
    o.order = Ids{L"b", L"c", L"a"};
    CHECK(stack(o) == (Ids{L"b", L"c", L"a", L"people", L"desks"}));
    o.order = Ids{L"b"};
    CHECK(stack(o) == (Ids{L"b", L"a", L"c", L"people", L"desks"}));
    for (const wchar_t *was : {L"on", L"off"}) {
        o.wallpaperValues[L"high-character"] = was;
        o.order = Ids{L"b", L"c", L"a"};
        CHECK(stack(o) == (*(was + 1) == L'n' ? Ids{L"b", L"c", L"a", L"people", L"desks"} : Ids{L"people", L"desks", L"b", L"c", L"a"}));
        // Once an order names them it alone counts; one it does not name lies over the one before it.
        o.order = Ids{L"b", L"people", L"c", L"desks", L"a"};
        CHECK(stack(o) == *o.order);
        o.order = Ids{L"b", L"people", L"c", L"a"};
        CHECK(stack(o) == (Ids{L"b", L"people", L"desks", L"c", L"a"}));
        o.order = Ids{L"b", L"desks", L"c", L"a"};
        CHECK(stack(o) == (Ids{L"people", L"b", L"desks", L"c", L"a"}));
    }
    // Another wallpaper has none of them, and neither has a theme with an instance of that name.
    o.wallpaper = L"default";
    CHECK(theme::Edited(t, o).layers.empty());
    theme::Theme named = Parsed(Xml(Clock("desks")));
    theme::TakePluginLayers(&named, {L"people", L"desks"}, 0, L"");
    CHECK(named.layers.size() == 1 && theme::Edited(named, {}).Stack() == (Ids{L"desks", L"people"}));
    // A wall that starts behind the components, with the people and the desks before them; and one that an update
    // brought goes under everything, as nothing of it was ever before a component.
    theme::TakePluginLayers(&t, {L"wall", L"people", L"desks"}, 1, L"high-character");
    ThemeOverrides w;
    CHECK(stack(w) == (Ids{L"wall", L"a", L"b", L"people", L"desks"}));
    w.order = Ids{L"b", L"a"};
    CHECK(stack(w) == (Ids{L"wall", L"b", L"a", L"people", L"desks"}));
    w.wallpaperValues[L"high-character"] = L"off";
    CHECK(stack(w) == (Ids{L"wall", L"people", L"desks", L"b", L"a"}));
    w.order = Ids{L"b", L"people", L"a", L"desks"};
    CHECK(stack(w) == (Ids{L"wall", L"b", L"people", L"a", L"desks"}));
    w.order = Ids{L"b", L"wall", L"a", L"people", L"desks"};
    CHECK(stack(w) == *w.order);
}

// A plugin's picture and how far each of its layers covers it draw what the same picture does with layers cut
// out of it: from its still, from its frames, and from one fading in over the other. Blurred, it is the blurred
// picture wherever no component is. With `below` layers more under them, which cover all of it, it is the same.
TEST(ComponentsLieBetweenTheLayersOfAPluginsPicture) {
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    for (const int below : {0, 2, 3, 5}) {
        Sandbox box;
        const int W = 320, H = 240;
        const image::Picture whole = Smooth(W, H);
        // Two discs that overlap, the second in front, each where it covers; and as a plugin says it: the two
        // together, then the one in front.
        const files::Shape people = Disc(W, H, 0.45, 0.5, 0.16, 0.03), desks = Disc(W, H, 0.58, 0.56, 0.14, 0.03);
        const size_t pictures = pluginipc::CoversOf(2 + below);
        std::vector<image::Picture> covers(pictures, whole);
        for (size_t i = 0; i < people.pixels.size(); ++i) {
            const double p = people.pixels[i] / 255.0, d = desks.pixels[i] / 255.0;
            const uint8_t both = (uint8_t)std::lround(255 * (1 - (1 - p) * (1 - d)));
            // The channels in the layers' order: R, G, B and A, and those of a second picture after the fourth.
            for (int c = 0; c < (int)pictures * 4; ++c)
                covers[c / 4].bgra[i * 4 + std::array<size_t, 4>{2, 1, 0, 3}[c % 4]] = c < below ? 255 : c == below ? both : c == below + 1 ? desks.pixels[i] : 0;
        }
        const std::vector<uint8_t> bmp = bitmap::Build(W, H, whole.bgra.data(), whole.bgra.size());
        WallpaperInfo w;
        w.id = NewWallpaperId();
        w.kind = WallpaperKind::Plugin;
        w.name = L"p";
        w.importedAt = L"2026-12-12T12:00:00";
        w.width = W, w.height = H;
        w.pluginVersion = L"1.0";
        w.pluginContract = 1;
        const std::string hash(64, '0');
        std::string lower;
        for (int l = 0; l < below; ++l) lower += "<layer id=\"under" + std::to_string(l) + "\" label=\"Under\" behind=\"yes\"/>";
        const std::string xml =
            "<plugin id=\"" + ToUtf8(w.id) + "\" version=\"1.0\" contract=\"1\"><name lang=\"en\" text=\"P\"/>"
            "<scene width=\"320\" height=\"240\" still=\"still.png\" thumb=\"still.png\"/>"
            "<engine arch=\"" + ToUtf8(plugin::Architecture()) + "\" exe=\"engine/engine.exe\"/>"
            "<layers>" + lower + "<layer id=\"people\" label=\"People\"/><layer id=\"desks\" label=\"Desks\"/></layers>"
            "<files><file path=\"engine/engine.exe\" bytes=\"1\" sha256=\"" + hash + "\"/>"
            "<file path=\"still.png\" bytes=\"1\" sha256=\"" + hash + "\"/></files></plugin>";
        w.sha256 = Sha256Of(xml.data(), xml.size());
        paths::CreateDirectories(WallpaperDir(w.id));
        Write(WallpaperDir(w.id) + L"\\plugin.xml", xml);
        Write(WallpaperDir(w.id) + L"\\still.bmp", bmp);
        Write(WallpaperInfoPath(w.id), ToUtf8(SerializeWallpaperInfo(w)));

        theme::Theme ofPlugin = Parsed(Xml("", "3", ToUtf8(w.id).c_str()));
        ofPlugin.components = {Ring(L"low", L"center"), Ring(L"middle", L"center"), Ring(L"high", L"bottom")};
        ofPlugin.components[1].sets[L"p1.offset-x"] = L"14";
        theme::Theme cut = ofPlugin;
        cut.wallpaper = FromUtf8(box.Wallpaper(whole));
        cut.layers = {{L"people", L"people", FromUtf8(box.Shape(people)), 1}, {L"desks", L"desks", FromUtf8(box.Shape(desks)), 2}};
        const std::vector<MonitorInfo> one{Monitor(1, {0, 0, 640, 480})}, wide{Monitor(1, {0, 0, 640, 360})},
            two{Monitor(1, {0, 0, 400, 300}), Monitor(2, {400, 0, 800, 300})};
        struct Case {
            const std::vector<MonitorInfo> *monitors;
            Scaling fit;
            float brightness, blur;
        };
        for (const Case &c : {Case{&one, Scaling::Fill, 1, 0}, Case{&one, Scaling::Fill, 0.6f, 0}, Case{&wide, Scaling::Fit, 1, 0},
                              Case{&two, Scaling::Fill, 1, 0}, Case{&one, Scaling::Fill, 0.8f, 1.0f}, Case{&two, Scaling::Fill, 1, 2.0f}}) {
            const auto settings = [&](theme::Theme t, const std::vector<std::wstring> &order) {
                t.fit = c.fit, t.brightness = c.brightness, t.blur = c.blur;
                Settings s;
                s.componentDisplays = ComponentDisplays::All;
                if (c.monitors->size() > 1) s.monitorMode = MonitorMode::Span;
                s.theme = box.Theme(t);
                if (!order.empty()) s.themeOverrides[s.theme].order = order;
                return s;
            };
            const Picture expected = Locked(settings(cut, {}), *c.monitors, 2);
            theme::Theme plain = cut, bare = cut;
            plain.layers.clear();
            bare.layers.clear(), bare.components.clear();
            const Picture uncovered = Locked(settings(plain, {}), *c.monitors, 0), alone = Locked(settings(bare, {}), *c.monitors, 0);
            const Settings s = settings(ofPlugin, {L"low", L"people", L"middle", L"desks", L"high"});
            const std::wstring still = PluginStillPath(s.theme, w.id, L"1.0", 0, {});
            // `live`: how far a frame of the same picture has come in over the still, below 0 without one.
            const auto drawn = [&](bool covered, float live) {
                paths::CreateDirectories(StillsDir());
                Write(still, bmp);
                const std::vector<std::wstring> files = PluginStillCovers(still, 2 + below);
                CHECK(files.size() == pictures);
                for (size_t n = 0; n < files.size(); ++n)
                    if (covered) Write(files[n], bitmap::BuildPiece(W, H, covers[n].bgra.data(), covers[n].bgra.size()));
                    else if (n + 1 == files.size()) DeleteFileW(files[n].c_str());  // one missing is as good as none
                const plan::Plan plan = plan::Build(s, *c.monitors, DiskStore());
                const plan::Wallpaper &shown = plan.displays.front().wallpaper;
                CHECK(shown.Covering() && shown.layers.size() == 2 && shown.layers[0].channel == below && shown.layers[1].channel == below + 1 &&
                      shown.hasStillCover == covered && shown.pluginLayers == 2 + below);
                offscreen::Screen screen;
                std::wstring why;
                CHECK(screen.Open(plan, s, app::UserFormat(), &why));
                Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> frame, over[pluginipc::kCovers];
                Presenter::Picture p;
                p.kind = Presenter::Picture::Kind::Scene;
                p.covered = std::max(live, 0.0f);
                if (live > 0) {
                    CHECK(ViewOf(screen.presenter().device(), whole, &frame));
                    for (size_t n = 0; n < pictures; ++n) {
                        CHECK(ViewOf(screen.presenter().device(), covers[n], &over[n]));
                        p.cover[n] = over[n].Get();
                    }
                    p.scene = frame.Get();
                    p.sceneW = W, p.sceneH = H, p.sceneMix = live;
                }
                Picture wall;
                const RECT bounds = VirtualBounds(*c.monitors);
                wall.width = (UINT)bounds.right, wall.height = (UINT)bounds.bottom;
                wall.bgra.assign((size_t)wall.width * wall.height * 4, 255);
                for (size_t i = 0; i < plan.displays.size(); ++i) {
                    const RECT &r = plan.displays[i].rect;
                    screen.Show(i, p);
                    Picture part;
                    CHECK(screen.Draw(i, (UINT)(r.right - r.left), (UINT)(r.bottom - r.top), &part));
                    for (UINT y = 0; y < part.height; ++y)
                        memcpy(&wall.bgra[(((size_t)r.top + y) * wall.width + r.left) * 4], &part.bgra[(size_t)y * part.width * 4], (size_t)part.width * 4);
                }
                return wall;
            };
            const Picture got = drawn(true, -1.0f);
            int beside = 0;
            for (size_t i = 0; i < got.bgra.size(); i += 4)
                if (memcmp(&uncovered.bgra[i], &alone.bgra[i], 3) == 0)
                    for (int k = 0; k < 3; ++k) beside = std::max(beside, std::abs(got.bgra[i + k] - alone.bgra[i + k]));
            const int off = Apart(got, expected), faded = Apart(drawn(true, 0.5f), got), live = Apart(drawn(true, 1.0f), got), without = Apart(drawn(false, 1.0f), got);
            std::printf("    %d below, %ux%u on %zu, fit %d, brightness %g, blur %g: %d from layers cut out, %d beside the rings; live %d, fading in %d, over a still without a cover %d; covered %d\n",
                        below, got.width, got.height, c.monitors->size(), (int)c.fit, c.brightness, c.blur, off, beside, live, faded, without, Apart(got, uncovered));
            // Each layer laid over is rounded to what the display takes.
            CHECK(beside <= 2 && live <= 1 && faded <= 2 && without <= 1 && Apart(got, uncovered) > 40);
            if (c.blur == 0) CHECK(off <= 2);
            // Without its cover nothing that a layer may have to cover shows before the frames, the one over all does.
            const Picture waiting = drawn(false, 0.0f);
            theme::Theme top = plain;
            top.components = {ofPlugin.components[2]};
            CHECK(Apart(waiting, Locked(settings(top, {}), *c.monitors, 0)) <= 1);
        }
        // Every component over the layers, and one under them hidden: its picture is not asked what they cover.
        Settings s;
        s.theme = box.Theme(ofPlugin);
        CHECK(plan::Build(s, one, DiskStore()).displays[0].wallpaper.layers.size() == 1);  // a layer with a component right under it
        s.themeOverrides[s.theme].order = Ids{L"people", L"desks", L"low", L"middle", L"high"};
        CHECK(!plan::Build(s, one, DiskStore()).displays[0].wallpaper.Covering());
    }
    if (SUCCEEDED(co)) CoUninitialize();
}

TEST(ComponentsLieBetweenTheLayersOfAScene) {
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    {
        Sandbox box;
        const image::Picture sky = Smooth(320, 240), her = Soft(320, 240, 0.42, 0.5, 0.16, {40, 60, 230}), upToHer = Laid(sky, her),
                             top = Limited(Laid(Soft(320, 240, 0.6, 0.4, 0.14, {120, 90, 30}, true), Soft(320, 240, 0.62, 0.66, 0.08, {20, 200, 60})), upToHer),
                             whole = Laid(upToHer, top);
        const std::string scene = Scene(box, whole, "<fill id=\"sky\" color=\"#204060\"/><fill id=\"her\" color=\"#204060\"/><fill id=\"top\" color=\"#204060\"/>");
        theme::Theme bare = Parsed(Xml("", "3", box.Wallpaper(whole).c_str()));
        const theme::Instance low = Ring(L"low", L"center"), high = Ring(L"high", L"center-right");
        const auto own = [&](const image::Picture &p) { return FromUtf8(box.Shape(files::OwnLayer(p.width, p.height, p.bgra))); };
        theme::Theme still = bare;
        still.components = {low, high};
        still.layers = {{L"her", L"her", own(her), 1, true}, {L"top", L"top", own(top), 2, true}};
        theme::Theme moving = still;
        moving.wallpaper = FromUtf8(scene);
        for (theme::Layer &l : moving.layers) l.shape.clear(), l.own = false;

        const std::vector<MonitorInfo> one{Monitor(1, {0, 0, 640, 480})}, tiny{Monitor(1, {0, 0, 320, 240})}, wide{Monitor(1, {0, 0, 640, 360})},
            two{Monitor(1, {0, 0, 400, 300}), Monitor(2, {400, 0, 800, 300})};
        struct Case {
            const std::vector<MonitorInfo> *monitors;
            Scaling fit;
            float brightness, blur;
        };
        for (const Case &c : {Case{&tiny, Scaling::Fill, 1, 0}, Case{&one, Scaling::Fill, 1, 0}, Case{&one, Scaling::Fill, 0.6f, 0}, Case{&wide, Scaling::Fit, 1, 0},
                              Case{&wide, Scaling::Fill, 1, 0}, Case{&two, Scaling::Fill, 1, 0}, Case{&tiny, Scaling::Fill, 1, 1.5f},
                              Case{&one, Scaling::Fill, 0.8f, 2.0f}, Case{&two, Scaling::Fill, 1, 2.0f}}) {
            const auto shown = [&](theme::Theme t, size_t layers, bool parts = false, float live = -1.0f) {
                t.fit = c.fit;
                t.brightness = c.brightness;
                t.blur = c.blur;
                Settings s;
                s.componentDisplays = ComponentDisplays::All;
                if (c.monitors->size() > 1) s.monitorMode = MonitorMode::Span;
                s.theme = box.Theme(t);
                if (parts) {
                    const std::vector<std::wstring> files = SceneStillParts(s.theme, t.wallpaper, {}, {L"her", L"top"});
                    CHECK(files.size() == 3);
                    paths::CreateDirectories(StillsDir());
                    size_t i = 0;
                    for (const image::Picture *p : {&sky, &her, &top}) Write(files[i++], bitmap::BuildPiece(320, 240, p->bgra.data(), p->bgra.size()));
                }
                if (live < 0) return Locked(s, *c.monitors, layers);
                offscreen::Screen screen;
                std::wstring why;
                CHECK(screen.Open(plan::Build(s, *c.monitors, DiskStore()), s, app::UserFormat(), &why));
                Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> views[3];
                Presenter::Picture p;
                p.kind = Presenter::Picture::Kind::Scene;
                p.covered = live > 0 ? 1.0f : 0.0f;
                if (live > 0) {
                    const image::Picture *pieces[]{&sky, &her, &top};
                    for (int i = 0; i < 3; ++i) CHECK(ViewOf(screen.presenter().device(), *pieces[i], &views[i]));
                    p.scene = views[0].Get();
                    p.sceneW = 320, p.sceneH = 240, p.sceneFramed = true, p.sceneMix = live;
                    for (int i = 1; i < 3; ++i) p.pieces.push_back({views[i].Get(), {0, 0, 320, 240}});
                }
                screen.Show(0, p);
                Picture out;
                CHECK(screen.Draw(0, 320, 240, &out));
                return out;
            };
            // Where the rings are, and there: each thing laid over the last.
            const Picture all = shown(bare, 0);
            theme::Theme first = bare, rings = bare;
            rings.components = {low, high};
            const Picture untouched = shown(rings, 0);
            // The pixels neither ring nor what it casts is in: the same on black and on white, each as it was.
            const auto flat = [](uint8_t v) {
                image::Picture p = Smooth(320, 240);
                std::fill(p.bgra.begin(), p.bgra.end(), v);
                return p;
            };
            std::vector<Picture> on;
            for (const uint8_t v : {(uint8_t)0, (uint8_t)255})
                for (const bool ringed : {false, true}) {
                    theme::Theme plain = ringed ? rings : bare;
                    plain.wallpaper = FromUtf8(box.Wallpaper(flat(v)));
                    on.push_back(shown(plain, 0));
                }
            for (const bool scene2 : {false, true}) {
                const Picture got = shown(scene2 ? moving : still, 2, scene2);
                int beside = 0, between = 0;
                for (size_t i = 0; i < got.bgra.size(); i += 4) {
                    if (memcmp(&on[0].bgra[i], &on[1].bgra[i], 3) != 0 || memcmp(&on[2].bgra[i], &on[3].bgra[i], 3) != 0) continue;
                    for (int k = 0; k < 3; ++k) beside = std::max(beside, std::abs(got.bgra[i + k] - all.bgra[i + k]));
                }
                if (c.monitors == &tiny && c.blur == 0) {
                    // At one pixel for one it can be put together here: the sky with the lower ring, she over it, then
                    // that as a wallpaper with the upper one, and the rest.
                    first.wallpaper = FromUtf8(box.Wallpaper(sky));
                    first.components = {low};
                    Picture step = shown(first, 0);
                    layers::LayOver(step.bgra.data(), her.bgra.data(), step.bgra.size() / 4);
                    image::Picture next;
                    next.width = 320, next.height = 240, next.bgra = step.bgra;
                    first.wallpaper = FromUtf8(box.Wallpaper(next));
                    first.components = {high};
                    step = shown(first, 0);
                    layers::LayOver(step.bgra.data(), top.bgra.data(), step.bgra.size() / 4);
                    between = Apart(got, step);
                }
                std::printf("    %ux%u on %zu, fit %d, brightness %g, blur %g, %s: %d beside the rings, %d between; rings %d\n", got.width, got.height, c.monitors->size(),
                            (int)c.fit, c.brightness, c.blur, scene2 ? "a scene's still" : "a picture", beside, between, Apart(got, untouched));
                // Beside the rings the three parts, the sky and two layers, stand for one picture. Each is placed, and blurred, by
                // itself and may be rounded by 1: without a graphics card that adds up to 3 in one of these cases.
                CHECK(beside <= 3 && between <= 2 && Apart(got, untouched) > 40);
                // The settings app's picture of it: the logon screen's where a pixel is a pixel, as the two enlarge a
                // picture differently, and everywhere the whole picture where no ring is.
                const auto drawn = [&](theme::Theme t, bool parts) {
                    t.fit = c.fit, t.brightness = c.brightness, t.blur = c.blur;
                    Settings s;
                    s.componentDisplays = ComponentDisplays::All;
                    if (c.monitors->size() > 1) s.monitorMode = MonitorMode::Span;
                    s.theme = box.Theme(t);
                    if (parts) {
                        size_t i = 0;
                        const image::Picture *of[]{&sky, &her, &top};
                        for (const std::wstring &f : SceneStillParts(s.theme, t.wallpaper, {}, {L"her", L"top"})) Write(f, bitmap::BuildPiece(320, 240, of[i]->bgra.data(), of[i]->bgra.size())), ++i;
                    }
                    Write(paths::SettingsPath(), ToUtf8(SerializeSettings(s)));
                    app::Library library(app::DiskStores());
                    app::Pictures pictures(library);
                    const RECT bounds = VirtualBounds(*c.monitors);
                    const std::vector<app::Screen> wall = app::Wall(s, *c.monitors, (UINT)bounds.right, (UINT)bounds.bottom);
                    // Drawn on another thread first, as the library draws its pictures, the wallpaper in parts placed
                    // there too: the same picture.
                    const Picture aside = DrawnAside(pictures, library.Edited(s.theme), (UINT)bounds.right, (UINT)bounds.bottom, app::Draw::Everything, wall, s.theme);
                    Picture p;
                    CHECK(pictures.Theme(library.Edited(s.theme), (UINT)bounds.right, (UINT)bounds.bottom, app::Draw::Everything, &p, nullptr, wall.empty() ? nullptr : &wall, L"", nullptr, s.theme));
                    CHECK(Same(aside, p));
                    return p;
                };
                const Picture app = drawn(scene2 ? moving : still, scene2), plain = drawn(bare, false);
                int beyond = 0;
                for (size_t i = 0; i < app.bgra.size(); i += 4) {
                    if (memcmp(&on[0].bgra[i], &on[1].bgra[i], 3) != 0 || memcmp(&on[2].bgra[i], &on[3].bgra[i], 3) != 0) continue;
                    for (int k = 0; k < 3; ++k) beyond = std::max(beyond, std::abs(app.bgra[i + k] - plain.bgra[i + k]));
                }
                const int same = c.monitors == &tiny ? Apart(app, got) : 0;
                std::printf("      the settings app's: %d beside the rings, %d from the logon screen's\n", beyond, same);
                CHECK(app.width == got.width && beyond <= 2 && same <= (c.blur > 0 ? 3 : 2) && Apart(app, plain) > 40);
                if (!scene2 || c.monitors != &tiny) continue;
                // The live scene, here showing what the still does: in its place, fading in over the still in
                // pieces, and where there is only the whole still.
                for (const auto &[parts, mix] : {std::pair{true, 1.0f}, {true, 0.5f}, {false, 1.0f}}) {
                    const int off = Apart(shown(moving, 2, parts, mix), got);
                    std::printf("      live at %g%s: %d\n", mix, parts ? "" : " without the still in pieces", off);
                    CHECK(off <= 2);
                }
                // Until it is there, over the whole still, no component lies where a layer may have to cover it.
                CHECK(Apart(shown(moving, 2, false, 0.0f), all) <= 2);
            }
        }
        // The cover the Workshop shows has a picture's layers between its components too.
        Picture a, b, plain;
        for (const auto &[t, to] : {std::pair{&still, &a}, {&bare, &plain}}) CHECK(app::themepreview::Cover({}, box.Theme(*t), DiskStore(), box.box + L"\\cover.jpg").ok && LoadPicture(box.box + L"\\cover.jpg", 0, to));
        bare.components = {low, high};
        CHECK(app::themepreview::Cover({}, box.Theme(bare), DiskStore(), box.box + L"\\cover.jpg").ok && LoadPicture(box.box + L"\\cover.jpg", 0, &b));
        CHECK(Apart(a, b) > 40 && Apart(a, plain) > 40);
    }
    if (SUCCEEDED(co)) CoUninitialize();
}

// The library's cards of themes whose components lie between a scene's layers. Until its scene has been drawn in its
// parts, a card shows no component where a layer may have to cover it; from then on it stays as it is, however many
// others are drawn, as every card is drawn again at each minute.
TEST(LibraryCardsNeverShowAComponentOverTheLayerThatCoversIt) {
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    {
        Sandbox box;
        const std::string nodes = "<fill id=\"sky\" color=\"#204060\"/><fill id=\"her\" color=\"#C04040\" width=\"160\"/>";
        const theme::Instance low = Ring(L"low", L"center"), high = Ring(L"high", L"center-right");
        struct Card {
            std::wstring theme, bare, top;
        };
        std::vector<Card> cards;
        for (int n = 0; n < 7; ++n) {
            theme::Theme t = Parsed(Xml("", "3", Scene(box, Smooth(320, 180), nodes).c_str()));
            Card c;
            c.bare = box.Theme(t);
            t.components = {high};
            c.top = box.Theme(t);
            t.components = {low, high};
            t.layers = {{L"her", L"her", L"", 1}};
            c.theme = box.Theme(t);
            cards.push_back(c);
        }
        app::Library library(app::DiskStores());
        app::Pictures pictures(library);
        const auto card = [&](const std::wstring &id, UINT width = 480) { return DrawnAside(pictures, library.Edited(id), width, width * 9 / 16, app::Draw::Everything, {}, id); };
        bool drawn = true;
        std::vector<Picture> first;
        for (const Card &c : cards) {
            // The one over every layer is there from the start, the other is not.
            const Picture waiting = card(c.theme);
            CHECK(Same(waiting, card(c.top)) && !Same(waiting, card(c.bare)));
            pictures.Wait();
            drawn = drawn && pictures.Drawn() == std::vector<std::wstring>{c.theme};
            first.push_back(card(c.theme));
            CHECK(!drawn || Apart(first.back(), waiting) > 40);
        }
        // Where no renderer runs, nothing more is to be seen.
        if (drawn)
            for (size_t n = 0; n < cards.size(); ++n) CHECK(Same(card(cards[n].theme), first[n]));
        else std::printf("  no scene was drawn here\n");
        pictures.Wait();
        CHECK(pictures.Drawn().empty());
    }
    if (SUCCEEDED(co)) CoUninitialize();
}
