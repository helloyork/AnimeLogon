// A format 2 component's <picture> setting (alc.h): its value, a picture the library keeps for it
// (files.h); what expressions read it as, with and without its pixels; the library's reader; the
// elevated helper's --commit-file picture; pictures in theme packages, imported and exported; the
// library's tidying; and the picture drawn.
#include "check.h"

#include <windows.h>
#include <d2d1_1.h>
#include <d3d11.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "animelogon/alc.h"
#include "animelogon/alcrender.h"
#include "animelogon/bitmap.h"
#include "animelogon/data.h"
#include "animelogon/files.h"
#include "animelogon/i18n.h"
#include "animelogon/image.h"
#include "animelogon/package.h"
#include "animelogon/paths.h"
#include "animelogon/resolve.h"
#include "animelogon/secure.h"
#include "animelogon/settings.h"
#include "animelogon/sha256.h"
#include "animelogon/skin.h"
#include "animelogon/skinpreview.h"
#include "animelogon/skinview.h"
#include "animelogon/text.h"
#include "animelogon/theme.h"
#include "commit.h"
#include "exporter.h"
#include "scratch.h"
#include "staging.h"
#include "store.h"

using namespace animelogon;

namespace {

std::shared_ptr<const alc::Component> Compile(const std::wstring &body, std::wstring *error = nullptr) {
    auto c = std::make_shared<alc::Component>();
    std::wstring why;
    if (!alc::Parse(ToUtf8(L"<meta format=\"2\" name=\"Photo\" author=\"t\"/>\n" + body), c.get(), &why)) {
        if (error) *error = why;
        return nullptr;
    }
    return c;
}

// A frame with a picture in it: the photo while one is chosen and there, nothing otherwise.
const wchar_t *const kFrame = LR"(<settings>
  <picture id="photo" label="Photo"/>
  <group id="more" label="More">
    <picture id="second" label="Second photo"/>
  </group>
</settings>
<div anchor="center" size="20">
  {#if Settings.photo}<img src={Settings.photo} style="width: 2em; height: 2em; object-fit: cover"/>{/if}
</div>)";

// `w` x `h` premultiplied pixels of one colour.
std::vector<uint8_t> Pixels(int w, int h, uint8_t b, uint8_t g, uint8_t r, uint8_t a) {
    std::vector<uint8_t> out((size_t)w * h * 4);
    for (size_t i = 0; i < out.size(); i += 4) out[i] = b, out[i + 1] = g, out[i + 2] = r, out[i + 3] = a;
    return out;
}

// The file the library keeps for those pixels, and its id.
std::vector<uint8_t> PictureFile(int w, int h, const std::vector<uint8_t> &pixels) {
    return bitmap::BuildPremultiplied(w, h, pixels.data(), pixels.size());
}

data::Picture PictureOf(int w, int h, const std::vector<uint8_t> &pixels) {
    data::Picture p;
    p.width = w;
    p.height = h;
    p.bgra = std::make_shared<const std::vector<uint8_t>>(pixels);
    p.id = data::PictureId(w, h, pixels.data(), pixels.size());
    return p;
}

std::wstring ScratchDir(const wchar_t *what) {
    wchar_t temp[MAX_PATH + 1], longer[32768];
    GetTempPathW(ARRAYSIZE(temp), temp);
    const DWORD n = GetLongPathNameW(temp, longer, ARRAYSIZE(longer));
    std::wstring dir = n && n < ARRAYSIZE(longer) ? longer : temp;
    while (!dir.empty() && dir.back() == L'\\') dir.pop_back();
    dir += std::wstring(L"\\animelogon-picture-") + what + L"-" + RandomHex(6);
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir;
}

std::wstring ImportDir(const std::wstring &scratch) {
    const std::wstring dir = scratch + L"\\AnimeLogon\\import\\" + RandomHex(6);
    paths::CreateDirectories(dir);
    return dir;
}

bool WriteAll(const std::wstring &path, const void *bytes, size_t size) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD wrote = 0;
    const bool ok = WriteFile(h, bytes, (DWORD)size, &wrote, nullptr) && wrote == size;
    CloseHandle(h);
    return ok;
}
bool WriteAll(const std::wstring &path, const std::vector<uint8_t> &bytes) { return WriteAll(path, bytes.data(), bytes.size()); }
bool WriteAll(const std::wstring &path, const std::string &text) { return WriteAll(path, text.data(), text.size()); }

std::vector<uint8_t> ReadAll(const std::wstring &path) {
    std::vector<uint8_t> bytes;
    secure::ReadFileBytes(path, &bytes, 64 * 1024 * 1024);
    return bytes;
}

bool Exists(const std::wstring &path) { return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES; }

std::vector<uint8_t> Bytes(const std::string &text) { return std::vector<uint8_t>(text.begin(), text.end()); }

// Ages a file by years, so that the library's tidying no longer counts it as just written.
void Age(const std::wstring &path) {
    HANDLE h = CreateFileW(path.c_str(), FILE_WRITE_ATTRIBUTES, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    FILETIME old{};
    old.dwHighDateTime = 0x01D00000;
    SetFileTime(h, nullptr, nullptr, &old);
    CloseHandle(h);
}

// A theme placing the built-in clock, its `photo` value `id` (none when empty).
theme::Theme PhotoTheme(const std::wstring &id) {
    theme::Theme t;
    t.name = L"Photos";
    theme::Instance clock{L"clock", L"clock", true, {}};
    if (!id.empty()) clock.sets[L"photo"] = id;
    t.components.push_back(clock);
    return t;
}

std::wstring PackageOf(const std::wstring &dir, const theme::Theme &t, std::vector<package::Item> entries) {
    entries.insert(entries.begin(), {"theme.xml", L"", Bytes(theme::Normalize(t))});
    std::vector<uint8_t> zip;
    std::wstring why;
    if (!package::WriteToMemory(entries, &zip, &why)) return L"";
    const std::wstring path = dir + L"\\" + RandomHex(4) + L".altheme";
    return WriteAll(path, zip) ? path : L"";
}

// A library of its own for the test, in a folder that goes when it ends (paths::UseSandbox).
struct Library {
    std::wstring box;
    Library() {
        box = ScratchDir(L"library");
        paths::UseSandbox(box + L"\\");
        paths::CreateDirectories(files::Dir());
    }
    ~Library() {
        paths::UseSandbox(L"");
        secure::RemoveTree(box);
    }
    // Keeps `pixels` as a picture with its .ini, as the elevated helper writes one; its id.
    std::wstring Keep(int w, int h, const std::vector<uint8_t> &pixels) {
        const std::vector<uint8_t> file = PictureFile(w, h, pixels);
        const std::wstring id = Sha256Of(file.data(), file.size());
        files::File f;
        f.kind = files::Kind::Picture;
        f.name = L"photo.jpg";
        f.width = w;
        f.height = h;
        WriteAll(files::PicturePath(id), file);
        WriteAll(files::InfoPath(id), files::Serialize(f));
        return id;
    }
};

const RegionalFormat kUs{L"en-US", L"h:mm tt", L"dddd, MMMM d, yyyy"};

SYSTEMTIME Noon() {
    SYSTEMTIME t{};
    t.wYear = 2026;
    t.wMonth = 12;
    t.wDay = 2;
    t.wDayOfWeek = 3;
    t.wHour = 12;
    return t;
}

}  // namespace

// <picture> takes id, label, detail and while, never a default; its value is a library id or none;
// expressions read it as "file#<id>" while one is chosen. Data pictures of that form are known as such,
// a fetch may not name a picture, and markup may not write one out.
TEST(APictureSettingTakesALibraryIdOrNothing) {
    std::wstring error;
    const auto c = Compile(kFrame, &error);
    CHECK(c != nullptr);
    if (!c) return std::printf("  %ls\n", error.c_str()), void();
    const alc::Setting *photo = c->FindSetting(L"photo");
    CHECK(photo && photo->kind == alc::SettingKind::Picture && photo->fallback.empty());
    CHECK(c->FindSetting(L"more.second") && c->FindSetting(L"more.second")->kind == alc::SettingKind::Picture);
    CHECK(!Compile(L"<settings><picture id=\"photo\" label=\"Photo\" default=\"\"/></settings><div><p>x</p></div>", &error) &&
          error.find(L"no default") != std::wstring::npos);
    CHECK(!Compile(L"<settings><picture id=\"photo\" label=\"Photo\" max=\"3\"/></settings><div><p>x</p></div>"));
    CHECK(!Compile(L"<settings><picture id=\"photo\"/></settings><div><p>x</p></div>"));  // a label
    CHECK(Compile(L"<settings><toggle id=\"on\" label=\"On\"><picture id=\"photo\" label=\"Photo\" while=\"on\"/></toggle></settings>"
                  L"<div><p>x</p></div>") != nullptr);
    // Not given to a fetch, not written out in markup.
    CHECK(!Compile(L"<settings><picture id=\"photo\" label=\"Photo\"/></settings>"
                   L"<permissions><http url=\"https://example.com/*\" description=\"x\"/></permissions>"
                   L"<fetch id=\"wx\" type=\"json\" url=\"https://example.com/?p={Settings.photo}\"/><div><p>x</p></div>",
                   &error) &&
          error.find(L"picture") != std::wstring::npos);
    const std::wstring id(64, L'a');
    CHECK(!Compile(L"<div><img src=\"file#" + id + L"\"/></div>"));

    CHECK(alc::IsValue(*photo, L"") && alc::IsValue(*photo, id));
    CHECK(!alc::IsValue(*photo, id.substr(1)) && !alc::IsValue(*photo, std::wstring(64, L'A')) && !alc::IsValue(*photo, L"C:\\me.jpg"));
    CHECK(alc::ValueOf(*photo, nullptr).nil());
    const std::wstring empty;
    CHECK(alc::ValueOf(*photo, &empty).nil());
    CHECK(alc::ValueOf(*photo, &id).string() == L"file#" + id);
    const std::wstring bad = L"nonsense";
    CHECK(alc::ValueOf(*photo, &bad).nil());
    // As the settings app's kinds have it.
    const skin::Skin s = skin::FromFormat2(c, L"");
    CHECK(s.Find(L"photo") && s.Find(L"photo")->kind == skin::SettingKind::Picture);
    CHECK(skin::Accepts(s, L"photo", id) && skin::Accepts(s, L"photo", L"") && !skin::Accepts(s, L"photo", L"x"));
    // The ids a placement's settings name, each once, in the order written.
    const expr::Value table = alc::SettingsTable(*c, {{L"photo", id}, {L"more.second", id}});
    CHECK(alc::PicturesOf(*c, table) == std::vector<std::wstring>{id});

    std::wstring name;
    CHECK(alc::IsDataPicture(L"file#" + id, &name) && name == L"file");
    CHECK(alc::IsDataPicture(alc::kSamplePicture, &name) && name == L"file");
    CHECK(!alc::IsDataPicture(L"file#" + id.substr(1)) && !alc::IsDataPicture(L"file#" + std::wstring(64, L'A')) &&
          !alc::IsDataPicture(L"file#0123456789abcdef"));
    CHECK(alc::IsDataPicture(L"picture#0123456789abcdef"));
}

// Settings.<id> is the picture while the moment carries its pixels, nil otherwise, so {#if} and `or`
// behave; the sample stands in for one with none chosen only where the moment shows samples.
TEST(APictureSettingReadsAsItsPictureOnlyWhileItsPixelsAreThere) {
    const auto c = Compile(kFrame);
    CHECK(c != nullptr);
    if (!c) return;
    const std::wstring id(64, L'b');
    const std::wstring value = alc::PictureValue(id);
    std::map<std::wstring, data::Picture> pictures{{value, PictureOf(4, 4, Pixels(4, 4, 0, 0, 255, 255))}};
    auto shown = [&](const std::map<std::wstring, std::wstring> &values, const std::map<std::wstring, data::Picture> *carried, bool samples) {
        const alc::Instance instance(c, values);
        alc::Moment m;
        m.pictures = carried;
        m.samples = samples;
        const skin::Resolved r = instance.Render(m);
        std::vector<std::wstring> out;
        for (const auto &[v, p] : r.pictures) out.push_back(v);
        return out;
    };
    // Chosen and there.
    CHECK(shown({{L"photo", id}}, &pictures, false) == std::vector<std::wstring>{value});
    // Chosen but not there (a file missing): nil, and nothing drawn, samples or not.
    CHECK(shown({{L"photo", id}}, nullptr, false).empty());
    CHECK(shown({{L"photo", std::wstring(64, L'c')}}, &pictures, true).empty());
    // None chosen: nil, or the sample where the moment shows samples and carries it.
    CHECK(shown({}, &pictures, false).empty());
    std::map<std::wstring, data::Picture> withSample = pictures;
    withSample[alc::kSamplePicture] = data::SamplePhoto();
    CHECK(shown({}, &withSample, false).empty());
    CHECK(shown({}, &withSample, true) == std::vector<std::wstring>{alc::kSamplePicture});
    // A bad value is none.
    CHECK(shown({{L"photo", L"C:\\me.jpg"}}, &withSample, false).empty());
    // The instance says what the screen reads for it.
    const alc::Instance chosen(c, {{L"photo", id}});
    CHECK(chosen.pictures() == std::vector<std::wstring>{id} && chosen.unchosen());  // more.second has none
    const alc::Instance both(c, {{L"photo", id}, {L"more.second", id}});
    CHECK(!both.unchosen());
    // The sample is the program's own drawing, the same each time.
    const data::Picture &sample = data::SamplePhoto();
    CHECK(sample.has() && sample.width == 640 && sample.height == 480 && sample.id == data::SamplePhoto().id);
}

// The library's reader takes a picture exactly as kept and nothing else; previews read it through
// skin::Resolve, which shows the sample only where the skin says so.
TEST(TheLibraryReadsAPictureAsItWasKept) {
    files::File f;
    f.kind = files::Kind::Picture;
    f.name = L"me.png";
    f.width = 3;
    f.height = 2;
    files::File back;
    CHECK(files::Parse(files::Serialize(f), &back) && back.kind == files::Kind::Picture && back.width == 3 && back.height == 2 &&
          back.name == L"me.png");
    CHECK(!files::Parse("kind = picture\r\nname = a.png\r\nwidth = 3\r\n", &back));
    CHECK(!files::Parse("kind = picture\r\nname = a.png\r\nwidth = 3\r\nheight = 2049\r\n", &back));
    CHECK(!files::Parse("kind = picture\r\nname = a.png\r\nwidth = 3\r\nheight = 2\r\nformat = png\r\n", &back));

    const std::vector<uint8_t> half = Pixels(8, 6, 10, 20, 30, 128);
    const std::vector<uint8_t> file = PictureFile(8, 6, half);
    int w = 0, h = 0;
    CHECK(files::IsPictureFile(file.data(), file.size(), &w, &h) && w == 8 && h == 6);
    std::vector<uint8_t> over = file;
    over[bitmap::kHeaderBytes] = 200;  // blue above its alpha
    CHECK(!files::IsPictureFile(over.data(), over.size()));
    std::vector<uint8_t> shorter(file.begin(), file.end() - 4);
    CHECK(!files::IsPictureFile(shorter.data(), shorter.size()));
    const std::vector<uint8_t> wide = PictureFile(2049, 1, Pixels(2049, 1, 1, 1, 1, 255));
    CHECK(!wide.empty() && !files::IsPictureFile(wide.data(), wide.size()));

    Library lib;
    const std::wstring id = lib.Keep(8, 6, half);
    data::Picture p;
    std::wstring why;
    CHECK(files::LoadPicture(id, &p, &why) && p.width == 8 && p.height == 6 && *p.bgra == half);
    files::File info;
    CHECK(files::LoadPictureInfo(id, &info) && info.name == L"photo.jpg" && info.width == 8 && info.path == files::PicturePath(id));
    // Not a sound, a font or a page's picture; and a file that no longer matches its .ini is refused.
    CHECK(!files::LoadSound(id, &info) && !files::LoadFont(id, &info) && !files::LoadMedia(id, &info));
    CHECK(!files::LoadPicture(std::wstring(64, L'd'), &p));
    files::File lying = info;
    lying.width = 7;
    WriteAll(files::InfoPath(id), files::Serialize(lying));
    CHECK(!files::LoadPicture(id, &p, &why));
    WriteAll(files::InfoPath(id), files::Serialize(info));
    WriteAll(files::PicturePath(id), over);
    CHECK(!files::LoadPicture(id, &p, &why) && why.find(L"premultiplied") != std::wstring::npos);
    WriteAll(files::PicturePath(id), file);

    // A preview reads it as the lock screen does; an empty one shows the sample only where asked.
    const auto c = Compile(kFrame);
    CHECK(c != nullptr);
    if (!c) return;
    skin::Skin s = skin::FromFormat2(c, L"");
    skin::Resolved r = skin::Resolve(s, {{L"photo", id}});
    CHECK(r.pictures.size() == 1 && r.pictures.count(alc::PictureValue(id)) && *r.pictures[alc::PictureValue(id)].bgra == half);
    CHECK(skin::Resolve(s, {{L"photo", std::wstring(64, L'e')}}).pictures.empty());
    CHECK(skin::Resolve(s, {}).pictures.empty());
    s.samples = true;
    r = skin::Resolve(s, {});
    CHECK(r.pictures.size() == 1 && r.pictures.count(alc::kSamplePicture));
    CHECK(skin::Resolve(s, {{L"photo", std::wstring(64, L'e')}}).pictures.empty());
}

// --commit-file <dir> picture keeps exactly picture.bmp and file.ini, read as hostile: a canonical
// bitmap of premultiplied pixels, each side 1 to 2048, no link; its id is its SHA-256, worked out by
// the helper, and the same picture again writes nothing.
TEST(CommitFilePictureKeepsAPictureOnceAndRefusesTheRest) {
    const std::wstring root = ScratchDir(L"commit"), dir = ImportDir(root);
    scratch::PlainTarget target(root + L"\\store");
    const std::vector<uint8_t> file = PictureFile(16, 9, Pixels(16, 9, 40, 80, 120, 200));
    files::File f;
    f.kind = files::Kind::Picture;
    f.name = L"me.png";
    f.width = 1;  // worked out again from the bitmap
    f.height = 1;
    CHECK(WriteAll(dir + L"\\picture.bmp", file) && WriteAll(dir + L"\\file.ini", files::Serialize(f)));
    std::wstring id;
    CHECK(store::CommitFile(target, dir, L"picture", &id) == commit::kOk);
    CHECK(id == Sha256Of(file.data(), file.size()));
    const std::wstring kept = store::In(target, files::PicturePath(id)), info = store::In(target, files::InfoPath(id));
    CHECK(ReadAll(kept) == file);
    files::File back;
    CHECK(files::Parse(scratch::ReadText(info, files::kMaxInfoBytes), &back) && back.kind == files::Kind::Picture &&
          back.name == L"me.png" && back.width == 16 && back.height == 9);
    // The same picture again writes nothing.
    Age(kept);
    WIN32_FILE_ATTRIBUTE_DATA before{}, after{};
    GetFileAttributesExW(kept.c_str(), GetFileExInfoStandard, &before);
    CHECK(store::CommitFile(target, dir, L"picture", &id) == commit::kOk && id == Sha256Of(file.data(), file.size()));
    GetFileAttributesExW(kept.c_str(), GetFileExInfoStandard, &after);
    CHECK(CompareFileTime(&before.ftLastWriteTime, &after.ftLastWriteTime) == 0);

    // A third file, a second name for the bitmap, a header out of shape, a colour above its alpha, a
    // side over 2048 and a file.ini of another kind are each refused.
    auto refused = [&](const std::vector<uint8_t> &bitmap, const files::File &ini) {
        const std::wstring d = ImportDir(root);
        WriteAll(d + L"\\picture.bmp", bitmap);
        WriteAll(d + L"\\file.ini", files::Serialize(ini));
        return store::CommitFile(target, d, L"picture") == commit::kFailed;
    };
    CHECK(WriteAll(dir + L"\\extra.txt", std::string("x")) && store::CommitFile(target, dir, L"picture") == commit::kFailed);
    DeleteFileW((dir + L"\\extra.txt").c_str());
    const std::wstring other = root + L"\\elsewhere.bmp";
    CHECK(WriteAll(other, file) && CreateHardLinkW((dir + L"\\linked.bmp").c_str(), other.c_str(), nullptr));
    DeleteFileW((dir + L"\\picture.bmp").c_str());
    CHECK(MoveFileW((dir + L"\\linked.bmp").c_str(), (dir + L"\\picture.bmp").c_str()));
    CHECK(store::CommitFile(target, dir, L"picture") == commit::kFailed);
    std::vector<uint8_t> header = file;
    header[28] = 24;  // 24 bits a pixel
    CHECK(refused(header, f));
    std::vector<uint8_t> over = file;
    over[bitmap::kHeaderBytes + 2] = 250;
    CHECK(refused(over, f));
    CHECK(refused(PictureFile(2049, 2, Pixels(2049, 2, 0, 0, 0, 255)), f));
    files::File sound;
    sound.name = L"a.wav";
    sound.seconds = 1;
    CHECK(refused(file, sound));
    // A picture staged as another kind of file, and another kind of file staged as a picture.
    const std::wstring d = ImportDir(root);
    WriteAll(d + L"\\picture.bmp", file);
    WriteAll(d + L"\\file.ini", files::Serialize(f));
    CHECK(store::CommitFile(target, d, L"image") == commit::kFailed && store::CommitFile(target, d, L"font") == commit::kFailed);
    secure::RemoveTree(root);
}

// A picture for a component is a canonical bitmap, which a picture chosen for a web wallpaper's page
// as a .bmp can be byte for byte: the two then share an id, and the library has one .ini for an id.
// Whichever comes second is refused, and the first stays as it was kept.
TEST(APictureAndAPagesBitmapOfTheSameBytesDoNotOverwriteEachOther) {
    const std::wstring root = ScratchDir(L"collide");
    const std::vector<uint8_t> file = PictureFile(8, 8, Pixels(8, 8, 10, 20, 30, 255));
    files::File picture;
    picture.kind = files::Kind::Picture;
    picture.name = L"photo.png";
    picture.width = picture.height = 8;
    files::File media;
    media.kind = files::Kind::Image;
    media.name = L"page.bmp";
    media.format = L"bmp";
    auto stage = [&](bool asPicture) {
        const std::wstring d = ImportDir(root);
        WriteAll(d + (asPicture ? L"\\picture.bmp" : L"\\media.bin"), file);
        WriteAll(d + L"\\file.ini", files::Serialize(asPicture ? picture : media));
        return d;
    };
    for (const bool pictureFirst : {true, false}) {
        scratch::PlainTarget target(root + (pictureFirst ? L"\\picture-first" : L"\\page-first"));
        std::wstring id;
        CHECK(store::CommitFile(target, stage(pictureFirst), pictureFirst ? L"picture" : L"image", &id) == commit::kOk);
        CHECK(id == Sha256Of(file.data(), file.size()));
        CHECK(store::CommitFile(target, stage(!pictureFirst), pictureFirst ? L"image" : L"picture") == commit::kFailed);
        files::File kept;
        CHECK(files::Parse(scratch::ReadText(store::In(target, files::InfoPath(id)), files::kMaxInfoBytes), &kept));
        CHECK(kept.kind == (pictureFirst ? files::Kind::Picture : files::Kind::Image));
        CHECK(Exists(store::In(target, files::PicturePath(id))) == pictureFirst);
        CHECK(Exists(store::In(target, files::MediaPath(id, L"bmp"))) == !pictureFirst);
    }
    // Pictures of other formats never share bytes with one for a component, and are kept as before.
    scratch::PlainTarget target(root + L"\\png");
    std::vector<uint8_t> png;
    std::wstring why;
    const std::vector<uint8_t> pixels = Pixels(8, 8, 10, 20, 30, 255);
    CHECK(image::EncodePremultipliedPng(8, 8, pixels.data(), pixels.size(), &png, &why));
    CHECK(store::CommitFile(target, stage(true), L"picture") == commit::kOk);
    const std::wstring d = ImportDir(root);
    media.format = L"png";
    CHECK(WriteAll(d + L"\\media.bin", png) && WriteAll(d + L"\\file.ini", files::Serialize(media)));
    CHECK(store::CommitFile(target, d, L"image") == commit::kOk);
    secure::RemoveTree(root);
}

// The settings app stages a picture chosen as the person: decoded, upright, its transparency kept,
// at most 2048 pixels on its longer side, as picture.bmp and file.ini under the id the helper then
// keeps it as; a file Windows cannot decode is refused with words for the person, and a HEIF or AVIF
// one says which extension it needs.
TEST(StagingAPictureDecodesItForTheHelper) {
    const std::wstring root = ScratchDir(L"staging");
    scratch::PlainTarget target(root + L"\\store");
    // A PNG 3000 x 1000 with transparency: kept 2048 x 683.
    const std::vector<uint8_t> wide = Pixels(3000, 1000, 50, 60, 70, 128);
    std::vector<uint8_t> png;
    std::wstring why;
    CHECK(image::EncodePremultipliedPng(3000, 1000, wide.data(), wide.size(), &png, &why));
    const std::wstring source = root + L"\\wide.png";
    CHECK(WriteAll(source, png));
    std::wstring dir = ImportDir(root), id;
    image::Status status = image::Status::Failed;
    staging::Result r = staging::Picture(source, dir, &id, L"", &status);
    CHECK(r.ok && status == image::Status::Ok && r.name == L"wide.png");
    const std::vector<uint8_t> staged = ReadAll(dir + L"\\picture.bmp");
    int w = 0, h = 0;
    CHECK(files::IsPictureFile(staged.data(), staged.size(), &w, &h) && w == 2048 && h == 683 && id == Sha256Of(staged.data(), staged.size()));
    files::File info;
    CHECK(files::Parse(scratch::ReadText(dir + L"\\file.ini", files::kMaxInfoBytes), &info) && info.kind == files::Kind::Picture &&
          info.width == 2048 && info.height == 683 && info.name == L"wide.png");
    std::wstring kept;
    CHECK(store::CommitFile(target, dir, L"picture", &kept) == commit::kOk && kept == id);
    // Not a picture: refused, the HEIF and AVIF ones naming what Windows needs.
    for (const wchar_t *name : {L"\\no.png", L"\\no.heic", L"\\no.avif"}) {
        CHECK(WriteAll(root + name, std::string("not a picture at all")));
        r = staging::Picture(root + name, ImportDir(root), &id);
        CHECK(!r.ok && !r.error.empty());
        const std::wstring want = std::wstring(name) == L"\\no.heic"   ? i18n::Tr("picture.error.heif")
                                  : std::wstring(name) == L"\\no.avif" ? i18n::Tr("picture.error.avif")
                                                                       : r.error;
        CHECK(r.error == want);
    }
    CHECK(!staging::Picture(root + L"\\missing.png", ImportDir(root), &id).ok);
    secure::RemoveTree(root);
}

// A picture no theme or settings.ini names is removed by the library's tidying once it is no longer
// new; one a placement's value names is kept.
TEST(TheLibraryKeepsANamedPictureAndRemovesAnUnnamedOne) {
    const std::wstring root = ScratchDir(L"tidy");
    scratch::PlainTarget target(root + L"\\store");
    std::wstring named, unnamed;
    for (std::wstring *id : {&named, &unnamed}) {
        const std::wstring dir = ImportDir(root);
        const std::vector<uint8_t> file = PictureFile(4, 4, Pixels(4, 4, 9, 9, 9, id == &named ? 255 : 128));
        files::File f;
        f.kind = files::Kind::Picture;
        f.name = L"p.png";
        f.width = f.height = 4;
        WriteAll(dir + L"\\picture.bmp", file);
        WriteAll(dir + L"\\file.ini", files::Serialize(f));
        CHECK(store::CommitFile(target, dir, L"picture", id) == commit::kOk);
    }
    CHECK(named != unnamed);
    // Both just written: a commit tidies only what is older than ten minutes.
    CHECK(Exists(store::In(target, files::PicturePath(named))) && Exists(store::In(target, files::PicturePath(unnamed))));
    for (const std::wstring &id : {named, unnamed}) {
        Age(store::In(target, files::PicturePath(id)));
        Age(store::In(target, files::InfoPath(id)));
    }
    CHECK(WriteAll(root + L"\\store\\settings.ini",
                   std::string("theme = default\r\ntheme.0123456789abcdef.clock.photo = ") + ToUtf8(named) + "\r\n"));
    store::RemoveUnnamedFiles(target);
    CHECK(Exists(store::In(target, files::PicturePath(named))) && Exists(store::In(target, files::InfoPath(named))));
    CHECK(!Exists(store::In(target, files::PicturePath(unnamed))) && !Exists(store::In(target, files::InfoPath(unnamed))));
    secure::RemoveTree(root);
}

// A package's pictures go into the library: an opaque one under the id it was exported with, one with
// transparency under the id of what it decodes to, which the theme then names; an entry no value names
// is refused, by the importer and again by the elevated side, which also refuses a folder whose name
// is not its bitmap's SHA-256.
TEST(APackagesPicturesGoIntoTheLibraryUnderTheirDecodedIds) {
    const std::string anyId(64, 'a');
    package::Kind k = package::Kind::Theme;
    std::wstring wid;
    CHECK(package::Classify("pictures/" + anyId + ".png", &k) && k == package::Kind::Picture);
    CHECK(package::IsPictureEntry("pictures/" + anyId + ".png", &wid) && wid == std::wstring(64, L'a'));
    CHECK(!package::Classify("pictures/" + anyId + ".jpg", &k) && !package::Classify("pictures/" + anyId.substr(1) + ".png", &k) &&
          !package::Classify("pictures/" + std::string(64, 'A') + ".png", &k) && !package::Classify("picture/" + anyId + ".png", &k));

    const std::wstring root = ScratchDir(L"package");
    scratch::PlainTarget t(root + L"\\store");
    std::atomic<bool> cancel{false};
    auto png = [](int w, int h, const std::vector<uint8_t> &pixels) {
        std::vector<uint8_t> out;
        std::wstring why;
        image::EncodePremultipliedPng(w, h, pixels.data(), pixels.size(), &out, &why);
        return out;
    };

    // Opaque: the same pixels, the same id.
    const std::vector<uint8_t> opaque = Pixels(32, 24, 30, 90, 200, 255);
    const std::vector<uint8_t> opaqueFile = PictureFile(32, 24, opaque);
    const std::wstring opaqueId = Sha256Of(opaqueFile.data(), opaqueFile.size());
    std::wstring dir = ImportDir(root);
    staging::Result r = staging::Package(PackageOf(root, PhotoTheme(opaqueId), {{"pictures/" + ToUtf8(opaqueId) + ".png", L"", png(32, 24, opaque)}}),
                                         dir, cancel, nullptr);
    CHECK(r.ok);
    CHECK(ReadAll(dir + L"\\pictures\\" + opaqueId + L"\\picture.bmp") == opaqueFile);
    // Shown as the theme's name; numbered when the package carries more than one, in the order the
    // theme's placements name them (the archive holds these two the other way round, by id).
    auto nameOf = [](const std::wstring &folder) {
        const std::vector<uint8_t> ini = ReadAll(folder + L"\\file.ini");
        files::File f;
        return files::Parse(std::string_view((const char *)ini.data(), ini.size()), &f) ? f.name : std::wstring();
    };
    CHECK(nameOf(dir + L"\\pictures\\" + opaqueId) == L"Photos.png");
    {
        const std::vector<uint8_t> other = Pixels(16, 16, 200, 30, 30, 255);
        const std::vector<uint8_t> otherFile = PictureFile(16, 16, other);
        const std::wstring otherId = Sha256Of(otherFile.data(), otherFile.size());
        theme::Theme two = PhotoTheme(opaqueId);
        theme::Instance next{L"clock2", L"clock", true, {}};
        next.sets[L"photo"] = otherId;
        two.components.push_back(next);
        CHECK(otherId < opaqueId);
        const std::wstring both = ImportDir(root);
        CHECK(staging::Package(PackageOf(root, two,
                                         {{"pictures/" + ToUtf8(opaqueId) + ".png", L"", png(32, 24, opaque)},
                                          {"pictures/" + ToUtf8(otherId) + ".png", L"", png(16, 16, other)}}),
                               both, cancel, nullptr)
                  .ok);
        const std::wstring first = nameOf(both + L"\\pictures\\" + opaqueId), second = nameOf(both + L"\\pictures\\" + otherId);
        if (first != L"Photos 1.png" || second != L"Photos 2.png") std::printf("  named \"%ls\" and \"%ls\"\n", first.c_str(), second.c_str());
        CHECK(first == L"Photos 1.png" && second == L"Photos 2.png");
    }
    store::PackageResult pr;
    CHECK(store::CommitPackage(t, dir, &pr) == commit::kOk);
    CHECK(ReadAll(store::In(t, files::PicturePath(opaqueId))) == opaqueFile);
    theme::Theme back;
    std::wstring why;
    CHECK(theme::Parse(scratch::ReadText(store::In(t, ThemeFilePath(pr.themeId)), theme::kMaxBytes), theme::Form::Installed, &back, &why) &&
          back.components.size() == 1 && back.components[0].sets[L"photo"] == opaqueId);

    // With transparency: read back, and the theme names the id it decoded to.
    std::vector<uint8_t> soft = Pixels(20, 20, 0, 0, 0, 0);
    for (size_t i = 0; i < soft.size(); i += 4) {
        const uint8_t a = (uint8_t)((i / 4) % 251);
        soft[i] = a / 3, soft[i + 1] = a / 2, soft[i + 2] = a, soft[i + 3] = a;
    }
    const std::vector<uint8_t> softFile = PictureFile(20, 20, soft);
    const std::wstring softId = Sha256Of(softFile.data(), softFile.size());
    dir = ImportDir(root);
    r = staging::Package(PackageOf(root, PhotoTheme(softId), {{"pictures/" + ToUtf8(softId) + ".png", L"", png(20, 20, soft)}}), dir, cancel,
                         nullptr);
    CHECK(r.ok);
    theme::Theme staged;
    CHECK(theme::Parse(scratch::ReadText(dir + L"\\theme.xml", theme::kMaxBytes), theme::Form::Package, &staged, &why) &&
          staged.components.size() == 1);
    const std::wstring newId = staged.components.empty() ? L"" : staged.components[0].sets[L"photo"];
    CHECK(files::IsFileId(newId) && Exists(dir + L"\\pictures\\" + newId + L"\\picture.bmp"));
    const std::vector<uint8_t> softBack = ReadAll(dir + L"\\pictures\\" + newId + L"\\picture.bmp");
    CHECK(files::IsPictureFile(softBack.data(), softBack.size()) && softBack.size() == softFile.size());
    int worst = 0;
    for (size_t i = bitmap::kHeaderBytes; i < softBack.size() && softBack.size() == softFile.size(); ++i)
        worst = std::max(worst, std::abs((int)softBack[i] - (int)softFile[i]));
    CHECK(worst <= 2);
    CHECK(store::CommitPackage(t, dir, &pr) == commit::kOk);
    CHECK(theme::Parse(scratch::ReadText(store::In(t, ThemeFilePath(pr.themeId)), theme::kMaxBytes), theme::Form::Installed, &back, &why) &&
          back.components.size() == 1 && back.components[0].sets[L"photo"] == newId && Exists(store::In(t, files::PicturePath(newId))));

    // An entry no value names, and one that is no picture, are refused by the importer.
    r = staging::Package(PackageOf(root, PhotoTheme(L""), {{"pictures/" + ToUtf8(opaqueId) + ".png", L"", png(32, 24, opaque)}}),
                         ImportDir(root), cancel, nullptr);
    CHECK(!r.ok);
    r = staging::Package(PackageOf(root, PhotoTheme(opaqueId), {{"pictures/" + ToUtf8(opaqueId) + ".png", L"", Bytes("not a picture")}}),
                         ImportDir(root), cancel, nullptr);
    CHECK(!r.ok);
    // A theme naming a picture its package does not carry imports: the library may have it.
    CHECK(staging::Package(PackageOf(root, PhotoTheme(std::wstring(64, L'f')), {}), ImportDir(root), cancel, nullptr).ok);

    // The elevated side refuses the same, staged by hand.
    auto stage = [&](const theme::Theme &th, const std::wstring &folder, const std::vector<uint8_t> &bitmap) {
        const std::wstring d = ImportDir(root);
        WriteAll(d + L"\\theme.xml", theme::Normalize(th));
        paths::CreateDirectories(d + L"\\pictures\\" + folder);
        files::File f;
        f.kind = files::Kind::Picture;
        f.name = L"p.png";
        f.width = f.height = 1;
        WriteAll(d + L"\\pictures\\" + folder + L"\\picture.bmp", bitmap);
        WriteAll(d + L"\\pictures\\" + folder + L"\\file.ini", files::Serialize(f));
        return d;
    };
    CHECK(store::CommitPackage(t, stage(PhotoTheme(opaqueId), opaqueId, opaqueFile)) == commit::kOk);
    CHECK(store::CommitPackage(t, stage(PhotoTheme(L""), opaqueId, opaqueFile)) == commit::kFailed);
    const std::wstring wrong(64, L'9');
    CHECK(store::CommitPackage(t, stage(PhotoTheme(wrong), wrong, opaqueFile)) == commit::kFailed);
    secure::RemoveTree(root);
}

// A theme is exported with the pictures its <picture> settings name only when asked, each as a PNG
// that reads back to its pixels; otherwise, and for a picture the library no longer has, those
// settings go without a value.
TEST(AThemeIsExportedWithItsPicturesOnlyWhenAsked) {
    struct Store : ThemeStore {
        theme::Theme theme;
        skin::Skin frame;
        std::map<std::wstring, data::Picture> pictures;
        bool LoadTheme(const std::wstring &, theme::Theme *t, std::wstring *) const override { return *t = theme, true; }
        bool LoadWallpaper(const std::wstring &, WallpaperInfo *, std::wstring *) const override { return false; }
        bool LoadComponent(const std::wstring &id, skin::Skin *c, std::wstring *) const override {
            if (id != L"clock") return false;
            *c = frame;
            return true;
        }
        bool LoadPicture(const std::wstring &id, data::Picture *p, std::wstring *why) const override {
            const auto it = pictures.find(id);
            if (it == pictures.end()) return *why = L"not there", false;
            *p = it->second;
            return true;
        }
    } store;
    const auto c = Compile(kFrame);
    CHECK(c != nullptr);
    if (!c) return;
    store.frame = skin::FromFormat2(c, L"");
    const std::vector<uint8_t> pixels = Pixels(6, 4, 1, 2, 3, 255);
    const std::vector<uint8_t> file = PictureFile(6, 4, pixels);
    const std::wstring id = Sha256Of(file.data(), file.size());
    store.pictures[id] = PictureOf(6, 4, pixels);
    store.theme = PhotoTheme(id);
    const std::wstring work = ScratchDir(L"export");
    std::vector<package::Item> items;
    std::wstring error;
    CHECK(exporter::Build(L"1234567890abcdef", Settings{}, store, work, &items, &error));
    CHECK(items.size() == 1 && items[0].name == "theme.xml");
    std::string xml(items[0].bytes.begin(), items[0].bytes.end());
    CHECK(xml.find(ToUtf8(id)) == std::string::npos);
    CHECK(exporter::Build(L"1234567890abcdef", Settings{}, store, work, &items, &error, false, true));
    CHECK(items.size() == 2 && items[1].name == "pictures/" + ToUtf8(id) + ".png");
    xml.assign(items[0].bytes.begin(), items[0].bytes.end());
    CHECK(xml.find(ToUtf8(id)) != std::string::npos);
    if (items.size() == 2) {
        std::vector<uint8_t> decoded;
        std::wstring again, why;
        CHECK(image::DecodeChosenPicture(items[1].bytes.data(), items[1].bytes.size(), &decoded, &again, nullptr, &why) == image::Status::Ok &&
              decoded == file && again == id);
    }
    // One the library no longer has goes without a value.
    store.pictures.clear();
    CHECK(exporter::Build(L"1234567890abcdef", Settings{}, store, work, &items, &error, false, true) && items.size() == 1);
    xml.assign(items[0].bytes.begin(), items[0].bytes.end());
    CHECK(xml.find(ToUtf8(id)) == std::string::npos);
    secure::RemoveTree(work);
}

// A picture chosen for a <picture> setting is drawn where its markup puts it, as the lock screen draws
// the library's; without its pixels the frame shows nothing; the sample shows only where asked.
TEST(APictureSettingIsDrawnThroughSkinPreview) {
    const auto c = Compile(kFrame);
    CHECK(c != nullptr);
    if (!c) return;
    Picture background;
    background.width = 640;
    background.height = 360;
    background.bgra.assign((size_t)640 * 360 * 4, 0);
    for (size_t i = 3; i < background.bgra.size(); i += 4) background.bgra[i] = 255;
    const std::wstring id(64, L'7');
    auto reds = [&](const std::map<std::wstring, std::wstring> &values, std::shared_ptr<const std::map<std::wstring, data::Picture>> pictures,
                    bool samples, int *lit = nullptr) {
        SkinPreview preview;
        preview.SetPictures(std::move(pictures), samples);
        Picture out;
        int n = 0, any = 0;
        if (preview.Render(background, std::make_shared<alc::Instance>(c, values), true, ClockStyle{}, kUs, Noon(), &out))
            for (size_t i = 0; i + 3 < out.bgra.size(); i += 4) {
                n += out.bgra[i + 2] > 200 && out.bgra[i + 1] < 40 && out.bgra[i] < 40;
                any += out.bgra[i] > 20 || out.bgra[i + 1] > 20 || out.bgra[i + 2] > 20;
            }
        if (lit) *lit = any;
        return n;
    };
    auto red = std::make_shared<std::map<std::wstring, data::Picture>>();
    (*red)[alc::PictureValue(id)] = PictureOf(40, 30, Pixels(40, 30, 0, 0, 255, 255));
    const float em = 72.0f;  // a fifth of 360
    const int shown = reds({{L"photo", id}}, red, false);
    CHECK(std::abs((float)shown - 4 * em * em) < 400.0f);  // the whole 2em square, the picture cut to fill it
    int lit = 0;
    CHECK(reds({{L"photo", id}}, nullptr, false, &lit) == 0 && lit == 0);
    CHECK(reds({}, red, false, &lit) == 0 && lit == 0);
    auto sample = std::make_shared<std::map<std::wstring, data::Picture>>(*red);
    (*sample)[alc::kSamplePicture] = data::SamplePhoto();
    CHECK(reds({}, sample, true, &lit) == 0 && lit > 3 * em * em);
}

// Photo frames made on one device that show the same photo draw it from one bitmap between them, as
// the lock screen's views do (SharedPictures): four frames of two photos keep two bitmaps, each frame
// still drawing its own photo; a bitmap goes once nothing holds its pixels.
TEST(PhotoFramesShowingOnePhotoShareOneBitmap) {
    using Microsoft::WRL::ComPtr;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    for (D3D_DRIVER_TYPE type : {D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP})
        if (SUCCEEDED(D3D11CreateDevice(nullptr, type, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION,
                                        device.ReleaseAndGetAddressOf(), nullptr, context.ReleaseAndGetAddressOf())))
            break;
    ComPtr<IDXGIDevice> dxgi;
    ComPtr<ID2D1Factory1> factory;
    ComPtr<ID2D1Device> d2d;
    const D2D1_FACTORY_OPTIONS options{};
    CHECK(device && SUCCEEDED(device.As(&dxgi)) &&
          SUCCEEDED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), &options,
                                      reinterpret_cast<void **>(factory.GetAddressOf()))) &&
          SUCCEEDED(factory->CreateDevice(dxgi.Get(), &d2d)));
    const auto c = Compile(kFrame);
    CHECK(c != nullptr);
    if (!d2d || !c) return;
    const std::wstring redId(64, L'5'), blueId(64, L'4');
    auto pictures = std::make_shared<std::map<std::wstring, data::Picture>>();
    (*pictures)[alc::PictureValue(redId)] = PictureOf(40, 30, Pixels(40, 30, 0, 0, 255, 255));
    (*pictures)[alc::PictureValue(blueId)] = PictureOf(30, 40, Pixels(30, 40, 255, 0, 0, 255));
    auto shared = std::make_shared<SharedPictures>();

    constexpr UINT kW = 640, kH = 360;
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = kW, desc.Height = kH, desc.MipLevels = desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET;
    ComPtr<ID3D11Texture2D> texture, staging;
    ComPtr<IDXGISurface> surface;
    CHECK(SUCCEEDED(device->CreateTexture2D(&desc, nullptr, &texture)) && SUCCEEDED(texture.As(&surface)));
    desc.BindFlags = 0, desc.Usage = D3D11_USAGE_STAGING, desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    CHECK(SUCCEEDED(device->CreateTexture2D(&desc, nullptr, &staging)));
    if (!surface || !staging) return;
    const D2D1_BITMAP_PROPERTIES1 props = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
                                                                  D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE));
    // A frame of photo `id` in a view of its own on the device, drawn over black; its red and blue pixels.
    std::vector<std::unique_ptr<SkinView>> views;
    auto frame = [&](const std::wstring &id, int *red, int *blue) {
        *red = *blue = 0;
        auto view = std::make_unique<SkinView>();
        ComPtr<ID2D1Bitmap1> target;
        if (!view->Init(d2d.Get()) || FAILED(view->context()->CreateBitmapFromDxgiSurface(surface.Get(), &props, &target))) return;
        view->SharePictures(shared);
        view->SetClock([] { return 0.0; });
        view->SetPictures(pictures);
        view->Set(std::make_shared<alc::Instance>(c, std::map<std::wstring, std::wstring>{{L"photo", id}}), ClockStyle{}, kUs);
        view->Tick(Noon());
        ID2D1DeviceContext *dc = view->context();
        dc->SetTarget(target.Get());
        dc->BeginDraw();
        dc->Clear(D2D1::ColorF(0, 0, 0, 1));
        dc->EndDraw();
        dc->SetTarget(nullptr);
        if (!view->Draw(target.Get(), kW, kH, 0)) return;
        context->CopyResource(staging.Get(), texture.Get());
        D3D11_MAPPED_SUBRESOURCE map{};
        if (FAILED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &map))) return;
        for (UINT y = 0; y < kH; ++y) {
            const uint8_t *row = (const uint8_t *)map.pData + (size_t)y * map.RowPitch;
            for (UINT x = 0; x < kW; ++x) {
                const uint8_t *px = row + (size_t)x * 4;
                *red += px[2] > 200 && px[1] < 40 && px[0] < 40;
                *blue += px[0] > 200 && px[1] < 40 && px[2] < 40;
            }
        }
        context->Unmap(staging.Get(), 0);
        views.push_back(std::move(view));
    };
    const float em = 72.0f;  // a fifth of 360: the frame is a 2em square
    int red = 0, blue = 0;
    for (int i = 0; i < 3; ++i) {
        frame(redId, &red, &blue);
        CHECK(std::abs((float)red - 4 * em * em) < 400.0f && blue == 0);
    }
    CHECK(shared->Count() == 1);
    frame(blueId, &red, &blue);
    CHECK(std::abs((float)blue - 4 * em * em) < 400.0f && red == 0);
    CHECK(views.size() == 4 && shared->Count() == 2);
    // Nothing holds those pixels any more: their bitmaps go when the next one is asked for.
    views.clear();
    pictures.reset();
    ComPtr<ID2D1DeviceContext> dc;
    CHECK(SUCCEEDED(d2d->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &dc)));
    const data::Picture green = PictureOf(2, 2, Pixels(2, 2, 0, 255, 0, 255));
    CHECK(dc && shared->Bitmap(dc.Get(), green) != nullptr && shared->Count() == 1);
}

// An <img> given both a width and a height is that size whatever the picture's own proportions, in a
// flex row or column as in a block, as in a browser: a 4:3 frame stays 4:3 with a square or tall
// picture in it.
TEST(AnImageGivenBothSidesKeepsThemInAFlexContainer) {
    Picture background;
    background.width = 640;
    background.height = 360;
    background.bgra.assign((size_t)640 * 360 * 4, 0);
    for (size_t i = 3; i < background.bgra.size(); i += 4) background.bgra[i] = 255;
    const std::wstring id(64, L'6');
    auto red = std::make_shared<std::map<std::wstring, data::Picture>>();
    (*red)[alc::PictureValue(id)] = PictureOf(10, 40, Pixels(10, 40, 0, 0, 255, 255));  // tall, 1:4
    const float em = 72.0f;
    for (const wchar_t *display : {L"block", L"flex; flex-direction: row", L"flex; flex-direction: column"}) {
        const auto c = Compile(std::wstring(L"<settings><picture id=\"photo\" label=\"Photo\"/></settings>\n<div anchor=\"center\" size=\"20\" style=\"display: ") +
                               display + L"\"><img src={Settings.photo} style=\"width: 2em; height: 1.5em; object-fit: fill\"/></div>");
        CHECK(c != nullptr);
        if (!c) continue;
        SkinPreview preview;
        preview.SetPictures(red);
        Picture out;
        int n = 0;
        if (preview.Render(background, std::make_shared<alc::Instance>(c, std::map<std::wstring, std::wstring>{{L"photo", id}}), true,
                           ClockStyle{}, kUs, Noon(), &out))
            for (size_t i = 0; i + 3 < out.bgra.size(); i += 4) n += out.bgra[i + 2] > 200 && out.bgra[i + 1] < 40;
        if (std::abs((float)n - 3 * em * em) >= 400.0f) std::printf("  %ls: %d red pixels\n", display, n);
        CHECK(std::abs((float)n - 3 * em * em) < 400.0f);
    }
}
