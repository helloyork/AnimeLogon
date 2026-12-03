// The settings app's side of a component's <picture> setting: how many different pictures a theme may
// show, the small copy the page's row shows, a theme exported with or without its pictures as the
// person answered, and the preview of a theme shared without them (app/src/library.h, pictures.h,
// config/src/exporter.h, app/src/themepreview.h).
#include "check.h"

#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <atomic>
#include <cstdio>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "animelogon/alc.h"
#include "animelogon/bitmap.h"
#include "animelogon/components.h"
#include "animelogon/data.h"
#include "animelogon/files.h"
#include "animelogon/package.h"
#include "animelogon/paths.h"
#include "animelogon/resolve.h"
#include "animelogon/secure.h"
#include "animelogon/settings.h"
#include "animelogon/sha256.h"
#include "animelogon/skin.h"
#include "animelogon/text.h"
#include "animelogon/theme.h"
#include "animelogon/wallpaper.h"

#include "commit.h"
#include "exporter.h"
#include "library.h"
#include "pictures.h"
#include "scratch.h"
#include "store.h"
#include "themepreview.h"

using Microsoft::WRL::ComPtr;
using namespace animelogon;

namespace {

const std::wstring kTheme = L"7a7a7a7a7a7a7a7a", kFrameRef = L"0f0f0f0f0f0f0f0f", kImage = L"1111111111111111";

// A frame with two pictures in it, the second in a group, the first filling a square in the middle.
const wchar_t *const kFrame = LR"(<meta format="2" name="Frame" author="t"/>
<settings>
  <picture id="photo" label="Photo"/>
  <group id="more" label="More">
    <picture id="second" label="Second photo"/>
  </group>
  <text id="caption" label="Caption" default="hello"/>
</settings>
<div anchor="center" size="20">
  {#if Settings.photo}<img src={Settings.photo} style="width: 2em; height: 2em; object-fit: cover"/>{/if}
</div>)";

skin::Skin Frame() {
    auto c = std::make_shared<alc::Component>();
    std::wstring why;
    if (!alc::Parse(ToUtf8(kFrame), c.get(), &why)) std::printf("  the frame does not parse: %ls\n", why.c_str());
    return skin::FromFormat2(std::move(c), L"");
}

// A library id for the test's n-th picture: 64 hex digits.
std::wstring PictureId(int n) {
    wchar_t hex[17];
    swprintf_s(hex, L"%016x", n + 1);
    return std::wstring(48, L'e') + hex;
}

// `w` x `h` premultiplied pixels of one colour.
std::vector<uint8_t> Pixels(int w, int h, uint8_t b, uint8_t g, uint8_t r, uint8_t a) {
    std::vector<uint8_t> out((size_t)w * h * 4);
    for (size_t i = 0; i < out.size(); i += 4) out[i] = b, out[i + 1] = g, out[i + 2] = r, out[i + 3] = a;
    return out;
}

data::Picture PictureOf(int w, int h, const std::vector<uint8_t> &pixels) {
    data::Picture p;
    p.width = w;
    p.height = h;
    p.bgra = std::make_shared<const std::vector<uint8_t>>(pixels);
    p.id = data::PictureId(w, h, pixels.data(), pixels.size());
    return p;
}

std::wstring Temp(const std::wstring &name) {
    wchar_t temp[MAX_PATH] = L"";
    GetTempPathW(MAX_PATH, temp);
    return std::wstring(temp) + L"animelogon-photo-" + std::to_wstring(GetCurrentProcessId()) + L"-" + name;
}

bool Write(const std::wstring &path, const std::vector<uint8_t> &bytes) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD wrote = 0;
    const bool ok = WriteFile(h, bytes.data(), (DWORD)bytes.size(), &wrote, nullptr) && wrote == bytes.size();
    CloseHandle(h);
    return ok;
}

// One theme placing frames, on a grey picture wallpaper; the library's pictures by id. The frame is an
// imported component, or stands in for the built-in clock where it is to be exported: an imported one
// goes into the archive from its folder, which this one has none of.
class PhotoStore : public ThemeStore {
public:
    PhotoStore() { theme.name = L"P"; }
    theme::Theme theme;
    skin::Skin frame = Frame();
    std::wstring image;  // the wallpaper's image.bmp
    std::map<std::wstring, data::Picture> pictures;

    bool LoadTheme(const std::wstring &id, theme::Theme *t, std::wstring *) const override {
        if (id != kTheme) return false;
        *t = theme;
        return true;
    }
    bool LoadWallpaper(const std::wstring &id, WallpaperInfo *info, std::wstring *) const override {
        if (id != kImage) return false;
        WallpaperInfo w;
        w.id = id;
        w.kind = WallpaperKind::Image;
        w.imagePath = image;
        w.width = 1920;
        w.height = 1080;
        *info = w;
        return true;
    }
    bool LoadComponent(const std::wstring &id, skin::Skin *s, std::wstring *) const override {
        if (id != kFrameRef && id != kClockComponent) return false;
        *s = frame;
        return true;
    }
    bool LoadPicture(const std::wstring &id, data::Picture *p, std::wstring *why) const override {
        const auto it = pictures.find(id);
        if (it == pictures.end()) {
            if (why) *why = L"not in the library";
            return false;
        }
        *p = it->second;
        return true;
    }
};

// The settings app's view of the same, the library's pictures known by id only.
class Stores : public app::Stores {
public:
    PhotoStore store;
    std::wstring settings = L"theme = " + kTheme + L"\r\n";
    std::map<std::wstring, files::File> pictures;

    const ThemeStore &Store() const override { return store; }
    std::vector<ThemeEntry> Themes() const override { return {{kDefaultTheme, L"Default", L"AnimeLogon", true}, {kTheme, L"P", L"", false}}; }
    std::vector<WallpaperInfo> Wallpapers() const override { return {}; }
    std::vector<ComponentEntry> Components() const override { return {{kFrameRef, L"Frame", L"t", false}}; }
    Settings ReadSettings() const override { return ParseSettings(settings); }
    bool WriteSettings(const std::wstring &) const override { return true; }
    bool LoadPicture(const std::wstring &id, files::File *out) const override {
        const auto it = pictures.find(id);
        if (it == pictures.end()) return false;
        *out = it->second;
        return true;
    }
};

theme::Instance Placed(const std::wstring &id, const std::wstring &photo, const std::wstring &second = L"", bool visible = true) {
    theme::Instance i{id, kFrameRef, visible, {}};
    if (!photo.empty()) i.sets[L"photo"] = photo;
    if (!second.empty()) i.sets[L"more.second"] = second;
    return i;
}

// The value the theme as shown gives `key` of instance `instance`, or "(none)" when it gives none.
std::wstring ShownValue(const Settings &settings, const PhotoStore &store, const std::wstring &instance, const std::wstring &key) {
    const theme::Theme shown = theme::Edited(store.theme, settings.OverridesFor(kTheme));
    const theme::Instance *i = shown.Find(instance);
    if (!i) return L"(no instance)";
    const auto it = i->sets.find(key);
    return it == i->sets.end() ? L"(none)" : it->second;
}

// A JPEG's pixel at (x, y) as B G R.
bool JpegPixel(const std::wstring &path, UINT x, UINT y, uint8_t bgr[3]) {
    ComPtr<IWICImagingFactory> wic;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICFormatConverter> converter;
    UINT w = 0, h = 0;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) ||
        FAILED(wic->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnLoad, &decoder)) ||
        FAILED(decoder->GetFrame(0, &frame)) || FAILED(frame->GetSize(&w, &h)) || x >= w || y >= h ||
        FAILED(wic->CreateFormatConverter(&converter)) ||
        FAILED(converter->Initialize(frame.Get(), GUID_WICPixelFormat24bppBGR, WICBitmapDitherTypeNone, nullptr, 0.0,
                                     WICBitmapPaletteTypeCustom)))
        return false;
    const WICRect one{(INT)x, (INT)y, 1, 1};
    return SUCCEEDED(converter->CopyPixels(&one, 3, 3, bgr));
}

}  // namespace

// A theme shows at most 16 different pictures, as many as a theme package carries: the same picture in
// several places counts once, a hidden instance's count too, and the value a new picture is chosen
// for does not count against it -- choosing again where a picture is already chosen is never refused.
TEST(PhotoPicturesOfAThemeCountOnceEachAndASeventeenthIsRefused) {
    Stores stores;
    // Eight frames with two pictures each: sixteen different ones, the last frame hidden.
    for (int n = 0; n < 8; ++n)
        stores.store.theme.components.push_back(
            Placed(L"f" + std::to_wstring(n), PictureId(2 * n), PictureId(2 * n + 1), n != 7));
    // A ninth frame repeats the first picture and chooses none for its second.
    stores.store.theme.components.push_back(Placed(L"f8", PictureId(0)));
    stores.store.theme.components.push_back(Placed(L"f9", L""));
    app::Library library(stores);
    CHECK(library.Open(kTheme));
    const std::vector<std::wstring> named = library.PicturesOf(kTheme);
    CHECK(named.size() == package::kMaxPictures && named.front() == PictureId(0) && named.back() == PictureId(15));
    // A seventeenth different one is refused where none is chosen, and where the picture chosen is also
    // shown elsewhere (f8's is f0's).
    const std::wstring another = PictureId(40);
    CHECK(!library.RoomForPicture(L"f9", L"photo", another));
    CHECK(!library.RoomForPicture(L"f8", L"photo", another));
    CHECK(!library.RoomForPicture(L"f8", L"more.second", another));
    // In place of one shown only there, it is not: the theme still shows sixteen.
    CHECK(library.RoomForPicture(L"f1", L"photo", another));
    CHECK(library.RoomForPicture(L"f7", L"more.second", another));  // the hidden frame's own
    // One the theme already shows may be chosen anywhere.
    CHECK(library.RoomForPicture(L"f9", L"photo", PictureId(5)));
    // Fifteen leave room for one more.
    CHECK(library.SetValue(L"f1", L"photo", L""));
    CHECK(library.PicturesOf(kTheme).size() == 15 && library.RoomForPicture(L"f9", L"photo", another));
    // The person's values count as the theme's do: a picture chosen in place of the removed one fills it.
    CHECK(library.SetValue(L"f9", L"photo", another));
    CHECK(library.PicturesOf(kTheme).size() == 16 && !library.RoomForPicture(L"f9", L"more.second", PictureId(41)));
    // An export carries only those the library has.
    CHECK(library.PicturesKept(kTheme) == 0);
    files::File f;
    f.kind = files::Kind::Picture;
    stores.pictures[PictureId(0)] = f;
    stores.pictures[another] = f;
    stores.pictures[PictureId(99)] = f;  // kept, but no value names it
    CHECK(library.PicturesKept(kTheme) == 2);
}

// The theme shared without its pictures: every <picture> value of its components empty -- the theme's
// own and the person's, a hidden instance's too -- and nothing else changed; the same once written to
// settings.ini and read back, as a preview made in a process of its own reads them.
TEST(PhotoAThemeSharedWithoutItsPicturesNamesNone) {
    PhotoStore store;
    store.theme.components = {Placed(L"a", PictureId(1), PictureId(2)), Placed(L"b", L"", L"", false), Placed(L"c", L"")};
    Settings settings = ParseSettings(L"theme = " + kTheme + L"\r\n");
    settings.themeOverrides[kTheme].instances[L"b"].values[L"photo"] = PictureId(3);
    settings.themeOverrides[kTheme].instances[L"a"].values[L"caption"] = L"mine";
    const Settings without = app::WithoutPictures(settings, kTheme, store);
    for (const Settings &s : {without, ParseSettings(SerializeSettings(without))}) {
        CHECK(ShownValue(s, store, L"a", L"photo") == L"" && ShownValue(s, store, L"a", L"more.second") == L"");
        CHECK(ShownValue(s, store, L"b", L"photo") == L"");
        CHECK(ShownValue(s, store, L"c", L"photo") == L"(none)");  // none to begin with: left alone
        CHECK(ShownValue(s, store, L"a", L"caption") == L"mine");
    }
    // The settings it was given are as they were, and another theme is untouched.
    CHECK(ShownValue(settings, store, L"a", L"photo") == PictureId(1));
    CHECK(app::WithoutPictures(settings, L"6b6b6b6b6b6b6b6b", store).themeOverrides.size() == settings.themeOverrides.size());
}

// What the person answers reaches the archive: with the pictures, each the library has goes in as
// pictures/<id>.png and the values keep naming them; without, none goes in and no value names one. A
// cancel before the archive is written leaves none.
TEST(PhotoAnExportCarriesThePicturesOnlyWhenThePersonSaysSo) {
    PhotoStore store;
    const std::vector<uint8_t> pixels = Pixels(6, 4, 10, 20, 200, 255);
    const std::vector<uint8_t> file = bitmap::BuildPremultiplied(6, 4, pixels.data(), pixels.size());
    const std::wstring id = Sha256Of(file.data(), file.size());
    store.pictures[id] = PictureOf(6, 4, pixels);
    store.theme.components = {Placed(L"a", id)};
    store.theme.components[0].ref = kClockComponent;
    const Settings settings = ParseSettings(L"theme = " + kTheme + L"\r\n");
    const std::wstring path = Temp(L"export.altheme");
    const std::atomic<bool> go{false}, stop{true};
    auto entries = [&](bool pictures, std::string *xml) {
        std::vector<std::string> names;
        std::wstring error, why;
        DeleteFileW(path.c_str());
        if (!exporter::Export(kTheme, settings, store, path, &error, pictures, go)) {
            std::printf("  export failed: %ls\n", error.c_str());
            return names;
        }
        package::Reader reader;
        if (!reader.Open(path, &why)) return names;
        for (const package::Entry &e : reader.Entries()) names.push_back(e.name);
        std::vector<uint8_t> bytes;
        if (xml && reader.Read(reader.Theme(), 1 << 20, &bytes, &why)) xml->assign(bytes.begin(), bytes.end());
        return names;
    };
    std::string xml;
    CHECK(entries(true, &xml) == std::vector<std::string>({"theme.xml", "pictures/" + ToUtf8(id) + ".png"}));
    CHECK(xml.find(ToUtf8(id)) != std::string::npos);
    CHECK(entries(false, &xml) == std::vector<std::string>({"theme.xml"}));
    CHECK(xml.find(ToUtf8(id)) == std::string::npos);
    DeleteFileW(path.c_str());
    std::wstring error;
    CHECK(!exporter::Export(kTheme, settings, store, path, &error, true, stop) && error.empty());
    CHECK(GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES);
}

// The Workshop's preview of a theme is drawn with its pictures, which the library has, unless it is
// shared without them: then it is drawn from the theme with those values empty, and shows none.
TEST(PhotoAPreviewOfAThemeSharedWithoutItsPicturesShowsNone) {
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    PhotoStore store;
    store.image = Temp(L"grey.bmp");
    const std::vector<uint8_t> grey = Pixels(1920, 1080, 128, 128, 128, 255);
    CHECK(Write(store.image, bitmap::Build(1920, 1080, grey.data(), grey.size())));
    const std::wstring id = PictureId(7);
    store.pictures[id] = PictureOf(40, 30, Pixels(40, 30, 0, 0, 255, 255));  // red
    store.theme.wallpaper = kImage;
    store.theme.components = {Placed(L"a", id)};
    const Settings settings = ParseSettings(L"theme = " + kTheme + L"\r\n");
    const std::wstring path = Temp(L"cover.jpg");
    // The middle of the screen, where the frame's square is.
    uint8_t bgr[3] = {};
    CHECK(app::themepreview::Cover(settings, kTheme, store, path).ok && JpegPixel(path, 960, 540, bgr));
    std::printf("  with the picture: %d %d %d\n", bgr[0], bgr[1], bgr[2]);
    CHECK(bgr[2] > 200 && bgr[1] < 60 && bgr[0] < 60);
    CHECK(app::themepreview::Cover(app::WithoutPictures(settings, kTheme, store), kTheme, store, path).ok &&
          JpegPixel(path, 960, 540, bgr));
    std::printf("  without it: %d %d %d\n", bgr[0], bgr[1], bgr[2]);
    CHECK(bgr[2] < 160 && bgr[2] > 96 && bgr[1] > 96 && bgr[0] > 96);
    DeleteFileW(path.c_str());
    DeleteFileW(store.image.c_str());
    if (SUCCEEDED(co)) CoUninitialize();
}

// The row's small copy: the longer side at most the size asked for, never enlarged, each pixel the
// mean of those it stands for, transparency kept.
TEST(PhotoAThumbnailIsSmallAndAveraged) {
    // 2048 x 1024 of red and blue columns, alternately, a quarter of it transparent at the bottom right.
    std::vector<uint8_t> pixels((size_t)2048 * 1024 * 4);
    for (int y = 0; y < 1024; ++y)
        for (int x = 0; x < 2048; ++x) {
            uint8_t *p = &pixels[((size_t)y * 2048 + x) * 4];
            const bool clear = x >= 1024 && y >= 512;
            p[0] = clear ? 0 : x % 2 ? 255 : 0, p[1] = 0, p[2] = clear ? 0 : x % 2 ? 0 : 255, p[3] = clear ? 0 : 255;
        }
    Picture thumb;
    CHECK(app::Thumbnail(PictureOf(2048, 1024, pixels), 256, &thumb) && thumb.width == 256 && thumb.height == 128);
    if (thumb.bgra.size() != (size_t)256 * 128 * 4) return;
    const uint8_t *mixed = &thumb.bgra[(10 * 256 + 10) * 4], *clear = &thumb.bgra[(100 * 256 + 200) * 4];
    CHECK(mixed[0] == 128 && mixed[1] == 0 && mixed[2] == 128 && mixed[3] == 255);
    CHECK(clear[0] == 0 && clear[1] == 0 && clear[2] == 0 && clear[3] == 0);
    // One smaller than asked for is not enlarged; a tall one keeps its shape.
    CHECK(app::Thumbnail(PictureOf(40, 30, Pixels(40, 30, 1, 2, 3, 255)), 256, &thumb) && thumb.width == 40 && thumb.height == 30 &&
          thumb.bgra == Pixels(40, 30, 1, 2, 3, 255));
    CHECK(app::Thumbnail(PictureOf(30, 1000, Pixels(30, 1000, 1, 2, 3, 255)), 256, &thumb) && thumb.width == 8 && thumb.height == 256);
    CHECK(!app::Thumbnail(data::Picture{}, 256, &thumb));
}

// Which library files the themes and settings.ini name, as an edit is compared around (D249): a theme's
// own values and the person's, a hidden instance's, what settings.ini holds for a wallpaper, greeting
// sounds and music; the value an edit empties is no longer among them.
TEST(PhotoTheLibraryKnowsEveryFileAThemeOrSettingsNames) {
    Stores stores;
    stores.store.theme.components = {Placed(L"a", PictureId(1)), Placed(L"b", L"", PictureId(2), false)};
    Settings s = ParseSettings(stores.settings);
    ThemeOverrides &o = s.themeOverrides[kTheme];
    o.instances[L"a"].values[L"more.second"] = PictureId(3);
    o.wallpaperValues[L"page"] = PictureId(4);
    o.greetingSounds = std::vector<std::wstring>{PictureId(5)};
    o.music = PictureId(6);
    stores.settings = SerializeSettings(s);
    app::Library library(stores);
    CHECK(library.Open(kTheme));
    std::set<std::wstring> named = library.NamedFiles();
    for (int n = 1; n <= 6; ++n) CHECK(named.count(PictureId(n)) == 1);
    CHECK(named.size() == 6);
    CHECK(library.SetValue(L"a", L"photo", L""));
    named = library.NamedFiles();
    CHECK(!named.count(PictureId(1)) && named.size() == 5);
}

// An edit after which nothing names a picture the library keeps for a <picture> setting lets go of it
// (D249), and only of such a one: not one another instance still shows, not a file of another kind.
// The bin keeps it as the library did, and once undoing names it again stages it as the elevated
// helper takes it, which puts it back under the same id with the same name and size.
TEST(PhotoAPictureNothingNamesGoesAndUndoingBringsItBack) {
    std::wstring box = Temp(L"bin");
    CreateDirectoryW(box.c_str(), nullptr);
    // Its long name: the helper's reader refuses a path that resolves to another spelling of it.
    wchar_t longer[32768];
    const DWORD n = GetLongPathNameW(box.c_str(), longer, ARRAYSIZE(longer));
    if (n && n < ARRAYSIZE(longer)) box = longer;
    paths::UseSandbox(box + L"\\");
    paths::CreateDirectories(files::Dir());
    // Kept in the library on disk as the helper writes one.
    auto keep = [](uint8_t blue) {
        const std::vector<uint8_t> pixels = Pixels(6, 4, blue, 20, 30, 255);
        const std::vector<uint8_t> bitmap = bitmap::BuildPremultiplied(6, 4, pixels.data(), pixels.size());
        const std::wstring id = Sha256Of(bitmap.data(), bitmap.size());
        files::File f;
        f.kind = files::Kind::Picture;
        f.name = L"me.jpg";
        f.width = 6;
        f.height = 4;
        const std::string ini = files::Serialize(f);
        Write(files::PicturePath(id), bitmap);
        Write(files::InfoPath(id), std::vector<uint8_t>(ini.begin(), ini.end()));
        return id;
    };
    const std::wstring mine = keep(10);
    Stores stores;
    stores.store.theme.components = {Placed(L"a", mine), Placed(L"b", PictureId(1)), Placed(L"c", PictureId(1))};
    files::File picture;
    picture.kind = files::Kind::Picture;
    stores.pictures[mine] = picture;
    stores.pictures[PictureId(1)] = picture;
    auto isPicture = [&stores](const std::wstring &id) { return stores.pictures.count(id) > 0; };
    app::Library library(stores);
    CHECK(library.Open(kTheme));
    app::PictureBin bin;

    // b's picture is c's too: emptying b lets go of nothing.
    std::set<std::wstring> before = library.NamedFiles();
    CHECK(library.SetValue(L"b", L"photo", L""));
    std::set<std::wstring> after = library.NamedFiles();
    app::PictureMoves moves = app::PicturesMoved(before, after, isPicture, bin);
    CHECK(moves.remove.empty() && moves.restore.empty());
    // a's is shown nowhere else: it goes, read into the bin first.
    before = after;
    CHECK(library.SetValue(L"a", L"photo", L""));
    after = library.NamedFiles();
    moves = app::PicturesMoved(before, after, isPicture, bin);
    CHECK(moves.remove == std::vector<std::wstring>{mine} && moves.restore.empty());
    CHECK(bin.Keep(mine) && bin.Has(mine));
    // A file no longer named that the library keeps as something else is not one to remove.
    CHECK(app::PicturesMoved({mine, PictureId(7)}, {}, isPicture, bin).remove == std::vector<std::wstring>{mine});

    // Removed (as --remove-file does), then the edit undone: it is named again and the bin has it.
    stores.pictures.erase(mine);
    DeleteFileW(files::PicturePath(mine).c_str());
    DeleteFileW(files::InfoPath(mine).c_str());
    before = after;
    CHECK(library.Undo());
    after = library.NamedFiles();
    moves = app::PicturesMoved(before, after, isPicture, bin);
    CHECK(moves.restore == std::vector<std::wstring>{mine} && moves.remove.empty());
    // Staged as --commit-file <dir> picture takes it, it goes back under the same id, name and size.
    const std::wstring dir = box + L"\\AnimeLogon\\import\\0123456789ab";
    CHECK(paths::CreateDirectories(dir) && bin.Stage(mine, dir));
    scratch::PlainTarget target(box + L"\\store");
    std::wstring id;
    CHECK(store::CommitFile(target, dir, L"picture", &id) == commit::kOk && id == mine);
    files::File back;
    CHECK(files::Parse(scratch::ReadText(store::In(target, files::InfoPath(mine)), files::kMaxInfoBytes), &back) &&
          back.kind == files::Kind::Picture && back.name == L"me.jpg" && back.width == 6 && back.height == 4);
    // Once one is back an undo does not restore it again.
    stores.pictures[mine] = picture;
    CHECK(app::PicturesMoved({}, {mine}, isPicture, bin).restore.empty());

    // A bin keeps the last kMaxKept, and nothing whose bytes are not what its id says or that is gone.
    bin.Drop(mine);
    CHECK(!bin.Has(mine) && !bin.Stage(mine, box + L"\\AnimeLogon\\import\\0123456789ac"));
    std::vector<std::wstring> ids;
    for (size_t k = 0; k <= app::PictureBin::kMaxKept; ++k) ids.push_back(keep((uint8_t)(40 + k)));
    for (const std::wstring &k : ids) CHECK(bin.Keep(k));
    CHECK(!bin.Has(ids.front()) && bin.Has(ids[1]) && bin.Has(ids.back()));
    CHECK(MoveFileW(files::PicturePath(ids[1]).c_str(), files::PicturePath(PictureId(8)).c_str()) &&
          MoveFileW(files::InfoPath(ids[1]).c_str(), files::InfoPath(PictureId(8)).c_str()));
    CHECK(!bin.Keep(PictureId(8)) && !bin.Keep(PictureId(9)));
    paths::UseSandbox(L"");
    secure::RemoveTree(box);
}
