#include "projectbuild.h"

#include <objbase.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <set>

#include "animelogon/bitmap.h"
#include "animelogon/files.h"
#include "animelogon/i18n.h"
#include "animelogon/image.h"
#include "animelogon/log.h"
#include "animelogon/package.h"
#include "animelogon/paths.h"
#include "animelogon/scenegraph.h"
#include "animelogon/secure.h"
#include "animelogon/text.h"
#include "animelogon/theme.h"
#include "builtthemes.h"
#include "commit.h"
#include "exporter.h"
#include "projects.h"
#include "sceneedit.h"
#include "sceneimport.h"
#include "scenestill.h"
#include "scratch.h"
#include "steam_workshop.h"
#include "store.h"

using namespace animelogon;
using Microsoft::WRL::ComPtr;
using scenedraft::Pixels;
using scenedraft::PixelsRef;

namespace app::projectbuild {
namespace {

bool WriteNew(const std::wstring &path, const std::string &text) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD wrote = 0;
    const bool ok = WriteFile(h, text.data(), (DWORD)text.size(), &wrote, nullptr) && wrote == text.size();
    return CloseHandle(h) && ok;
}

// A PNG of just these pixels: a picture's colours as they are, not weighted by its alpha, and a mask in
// greys. The file only goes as far as the importer, so it is written fast rather than small.
bool WritePng(const Pixels &p, const std::wstring &path) {
    const bool mask = p.format == scenedraft::Format::Mask;
    const WICPixelFormatGUID wanted = mask ? GUID_WICPixelFormat8bppGray : GUID_WICPixelFormat32bppBGRA;
    WICPixelFormatGUID format = wanted;
    ComPtr<IWICImagingFactory> wic;
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapEncoder> encoder;
    ComPtr<IWICBitmapFrameEncode> frame;
    ComPtr<IPropertyBag2> options;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) || FAILED(wic->CreateStream(&stream)) ||
        FAILED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE)) || FAILED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder)) ||
        FAILED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache)) || FAILED(encoder->CreateNewFrame(&frame, &options)))
        return false;
    PROPBAG2 filter{};
    filter.pstrName = const_cast<LPOLESTR>(L"FilterOption");
    VARIANT up{};
    up.vt = VT_UI1;
    up.bVal = WICPngFilterUp;
    if (options) options->Write(1, &filter, &up);
    const UINT row = (UINT)p.width * scenedraft::BytesPerPixel(p.format);
    if (FAILED(frame->Initialize(options.Get())) || FAILED(frame->SetSize((UINT)p.width, (UINT)p.height)) || FAILED(frame->SetPixelFormat(&format)) ||
        format != wanted)
        return false;
    for (int y = 0; y < p.height; y += 256) {
        const UINT rows = (UINT)std::min(256, p.height - y);
        if (FAILED(frame->WritePixels(rows, row, rows * row, const_cast<BYTE *>(p.bytes.data() + (size_t)y * row)))) return false;
    }
    return SUCCEEDED(frame->Commit()) && SUCCEEDED(encoder->Commit());
}

}  // namespace

PixelsRef ReadPicture(const std::wstring &file, std::wstring *why) {
    std::vector<uint8_t> bytes;
    image::Picture picture;
    std::wstring reason;
    if (!secure::ReadFileBytes(file, &bytes, (size_t)image::kMaxSourceBytes) ||
        image::DecodeImage(bytes.data(), bytes.size(), scenedraft::kMaxSide, &picture, &reason) != image::Status::Ok) {
        ALOG(L"project: %s %s", file.c_str(), reason.empty() ? L"cannot be read" : reason.c_str());
        *why = i18n::Tr("project.refused.picture");
        return nullptr;
    }
    auto p = std::make_shared<Pixels>();
    p->width = picture.width;
    p->height = picture.height;
    p->bytes = std::move(picture.bgra);
    // Decoded weighted by the alpha, which a project's are not. Weighted again they are what they were.
    for (size_t i = 0; i < p->bytes.size(); i += 4) {
        const unsigned a = p->bytes[i + 3];
        if (a == 255 || a == 0) continue;
        for (size_t c = i; c < i + 3; ++c) p->bytes[c] = (uint8_t)std::min(255u, (p->bytes[c] * 255u + a / 2) / a);
    }
    return p;
}

PixelsRef ReadWallpaper(const WallpaperInfo &w) {
    std::vector<uint8_t> bytes;
    int width = 0, height = 0;
    constexpr size_t kMost = bitmap::kHeaderBytes + (size_t)bitmap::kMaxLongSide * bitmap::kMaxShortSide * 4;
    if (w.kind != WallpaperKind::Image || w.imagePath.empty() || !secure::ReadFileBytes(w.imagePath, &bytes, kMost) ||
        !bitmap::ReadSize(bytes.data(), bytes.size(), bytes.size(), &width, &height))
        return nullptr;
    auto p = std::make_shared<Pixels>();
    p->width = width;
    p->height = height;
    p->bytes.assign(bytes.begin() + bitmap::kHeaderBytes, bytes.end());
    // A picture wallpaper is drawn opaque whatever its fourth byte says.
    for (size_t i = 3; i < p->bytes.size(); i += 4) p->bytes[i] = 255;
    return scenedraft::Valid(*p) ? p : nullptr;
}

namespace {

// The scene as the archive an author would pack: scene.xml, and each picture and mask as the PNG it names.
bool PackScene(const scenedraft::State &state, const project::Folder &folder, const std::wstring &workDir, const std::atomic<bool> &cancel,
               const std::wstring &archive, std::wstring *why) {
    scenegraph::Document d;
    if (!scenegraph::Parse(state.document, scenegraph::Mode::Package, &d, why)) return false;
    std::vector<package::Item> items{{"scene.xml", L"", {state.document.begin(), state.document.end()}}};
    for (const scenegraph::Asset &a : d.assets) {
        if (cancel) return false;
        const auto name = state.pixels.find(a.id);
        const PixelsRef p = name == state.pixels.end() ? nullptr : folder.Get(name->second);
        const auto is = [&](scenegraph::AssetKind kind, scenedraft::Format format) { return a.kind == kind && p && p->format == format; };
        // What bends a layer is kept as the file it is.
        if (is(scenegraph::AssetKind::Rig, scenedraft::Format::Rig)) {
            items.push_back({ToUtf8(a.files.front()), L"", p->bytes});
            continue;
        }
        if (!is(scenegraph::AssetKind::Image, scenedraft::Format::Color) && !is(scenegraph::AssetKind::Mask, scenedraft::Format::Mask)) {
            *why = a.id + L" has no pixels";
            return false;
        }
        const std::wstring file = workDir + L"\\scene-" + a.id + L".png";
        if (!WritePng(*p, file)) {
            *why = L"cannot write " + file;
            return false;
        }
        items.push_back({ToUtf8(a.files.front()), file, {}});
    }
    return package::Write(items, archive, why);
}

// theme.xml of `items` or of a staged package, naming `wallpaper` and having `layers`.
bool NameWallpaper(std::string_view text, const std::wstring &wallpaper, const std::vector<theme::Layer> &layers, std::string *out, std::wstring *why) {
    theme::Theme t;
    if (!theme::Parse(text, theme::Form::Package, &t, why)) return false;
    t.wallpaper = wallpaper;
    t.layers = layers;
    *out = theme::Normalize(t);
    return theme::Parse(*out, theme::Form::Package, &t, why);
}

// The layers of the project's scene that are seen, where `t`, the theme it is built as, has them among its
// components.
std::vector<theme::Layer> LayersIn(const theme::Theme &t, const theme::Theme &project, const project::Moment &moment) {
    std::set<std::wstring> hidden;
    for (const sceneedit::Top &l : LayersOf(moment))
        if (l.hidden) hidden.insert(l.id);
    std::vector<theme::Layer> layers;
    size_t over = 0;
    for (const std::wstring &item : project.Stack())
        if (t.Find(item)) {
            ++over;
        } else if (const theme::Layer *l = project.FindLayer(item); l && !hidden.count(item)) {
            layers.push_back(*l);
            layers.back().over = over;
        }
    return layers;
}

// No more than a theme has with files of their own: the lowest that have no component between them become one,
// which goes by the upper one's name. Each entry is the ids of the layers one has in it. False when there are
// still more.
bool Fewer(std::vector<theme::Layer> *layers, std::vector<std::wstring> *begins) {
    begins->clear();
    for (const theme::Layer &l : *layers) begins->push_back(l.id);
    for (size_t i = 1; layers->size() > theme::kMaxLayers && i < layers->size();) {
        if ((*layers)[i].over != (*layers)[i - 1].over) {
            ++i;
            continue;
        }
        layers->erase(layers->begin() + (ptrdiff_t)i - 1);
        begins->erase(begins->begin() + (ptrdiff_t)i);
    }
    return layers->size() <= theme::kMaxLayers;
}

constexpr int kPictureSide = 4096, kLeastSide = 1920;

// How large a picture that stands for the scene is: as fine as the finest of its pictures.
void PictureSize(const scenegraph::Document &d, const scenedraft::State &state, const project::Folder &folder, int *width, int *height) {
    int side = kLeastSide;
    for (const scenegraph::Asset &a : d.assets) {
        const auto named = state.pixels.find(a.id);
        int w = 0, h = 0;
        if (a.kind == scenegraph::AssetKind::Image && named != state.pixels.end() && folder.SizeOf(named->second, &w, &h)) side = std::max({side, w, h});
    }
    const double scale = std::min({std::min(side, kPictureSide) / (double)std::max(d.width, d.height), (double)bitmap::kMaxShortSide / std::min(d.width, d.height)});
    *width = std::max(1, (int)std::lround(d.width * scale));
    *height = std::max(1, (int)std::lround(d.height * scale));
}

// The picture that stands for the scene and each of its layers by itself, as items; `layers` are given their files.
bool PackPicture(const scenegraph::Document &d, const scenedraft::State &state, const project::Folder &folder, const std::wstring &workDir,
                 const std::atomic<bool> &cancel, std::vector<theme::Layer> *layers, const std::vector<std::wstring> &begins,
                 std::vector<package::Item> *items, std::wstring *why) {
    int width = 0, height = 0;
    PictureSize(d, state, folder, &width, &height);
    const scenedraft::Source pixels = [&folder](const std::wstring &name) { return folder.Get(name); };
    scenestill::Still whole, parts;
    if (!scenestill::Draw(state, pixels, width, height, {}, {}, cancel, &whole, why)) return false;
    if (!begins.empty() && !scenestill::Draw(state, pixels, width, height, {}, begins, cancel, &parts, why)) return false;
    Pixels picture;
    picture.width = width;
    picture.height = height;
    picture.bytes = std::move(whole.back);
    const std::wstring file = workDir + L"\\picture.png";
    if (picture.bytes.size() != (size_t)width * height * 4 || !WritePng(picture, file)) {
        *why = L"cannot write " + file;
        return false;
    }
    items->push_back({"wallpaper.png", file, {}});
    for (size_t i = 0; i < parts.pieces.size(); ++i) {
        const scene::PiecePixels &p = parts.pieces[i];
        std::vector<uint8_t> all((size_t)width * height * 4, 0);
        const size_t row = (size_t)(p.area.right - p.area.left) * 4;
        for (LONG y = p.area.top; y < p.area.bottom; ++y)
            std::copy_n(p.bgra.data() + row * (size_t)(y - p.area.top), row, all.data() + ((size_t)y * width + p.area.left) * 4);
        package::Item item{"layers/" + ToUtf8((*layers)[i].id) + ".png", L"", {}};
        if (!image::EncodeShapePng(files::OwnLayer(width, height, all), &item.bytes, why)) return false;
        (*layers)[i].shape = FromUtf8(item.name);
        (*layers)[i].own = true;
        items->push_back(std::move(item));
    }
    return true;
}

// A directory of its own for a while.
struct Work {
    std::wstring dir = exporter::NewWorkDir();
    ~Work() {
        if (!dir.empty()) secure::RemoveTree(dir);
    }
};

constexpr const wchar_t *kSceneFile = L"wallpaper.alscene";

// A project's store that gives nothing whose files are links: what is packed goes to other people, and a folder that came
// from somebody else could have the package take in any file of the author's. Links of the folder itself, or above it,
// are the author's own; files that are only elsewhere for now, as OneDrive's, are no links.
class OwnStore : public ProjectStore {
public:
    OwnStore(const std::wstring &dir, const project::Info &info, const project::Moment &moment) : ProjectStore(dir, info, moment), dir_(dir) {}
    bool LoadWallpaper(const std::wstring &id, WallpaperInfo *info, std::wstring *why) const override {
        return DiskStore().LoadWallpaper(id, info, why) || (IsWallpaperId(id) && Own(L"wallpapers\\" + id) && ProjectStore::LoadWallpaper(id, info, why));
    }
    bool LoadComponent(const std::wstring &id, skin::Skin *component, std::wstring *why) const override {
        return DiskStore().LoadComponent(id, component, why) || (IsWallpaperId(id) && Own(L"components\\" + id) && ProjectStore::LoadComponent(id, component, why));
    }
    bool LoadSound(const std::wstring &id, files::File *file, std::wstring *why) const override {
        return DiskStore().LoadSound(id, file, why) || (OwnFiles(id) && ProjectStore::LoadSound(id, file, why));
    }
    bool LoadFont(const std::wstring &id, files::File *file, std::wstring *why) const override {
        return DiskStore().LoadFont(id, file, why) || (OwnFiles(id) && ProjectStore::LoadFont(id, file, why));
    }
    bool LoadPicture(const std::wstring &id, data::Picture *picture, std::wstring *why) const override {
        return DiskStore().LoadPicture(id, picture, why) || (OwnFiles(id) && ProjectStore::LoadPicture(id, picture, why));
    }
    bool LoadShape(const std::wstring &id, files::File *file, std::wstring *why) const override {
        return DiskStore().LoadShape(id, file, why) || (OwnFiles(id) && ProjectStore::LoadShape(id, file, why));
    }
    // The first link met, by its path in the project's folder; empty while there was none.
    const std::wstring &Link() const { return link_; }

private:
    // `path`, in the folder, and all that is in it. What is not there is no link: loading it says so.
    bool Own(const std::wstring &path) const {
        for (size_t end = path.find(L'\\'); end != std::wstring::npos; end = path.find(L'\\', end + 1))
            if (!Plain(path.substr(0, end), nullptr)) return false;
        return Tree(path);
    }
    // The file of the project with this id, whatever its kind, and what is said of it.
    bool OwnFiles(const std::wstring &id) const {
        if (!files::IsFileId(id) || !Plain(L"files", nullptr)) return false;
        for (const std::wstring &name : Names(L"files\\" + id + L".*"))
            if (!Plain(L"files\\" + name, nullptr)) return false;
        return true;
    }
    bool Tree(const std::wstring &path) const {
        bool folder = false;
        if (!Plain(path, &folder)) return false;
        if (folder)
            for (const std::wstring &name : Names(path + L"\\*"))
                if (!Tree(path + L"\\" + name)) return false;
        return true;
    }
    std::vector<std::wstring> Names(const std::wstring &pattern) const {
        std::vector<std::wstring> names;
        WIN32_FIND_DATAW d;
        const HANDLE h = FindFirstFileW((dir_ + L"\\" + pattern).c_str(), &d);
        if (h == INVALID_HANDLE_VALUE) return names;
        do {
            if (wcscmp(d.cFileName, L".") && wcscmp(d.cFileName, L"..")) names.push_back(d.cFileName);
        } while (FindNextFileW(h, &d));
        FindClose(h);
        return names;
    }
    // Looked at without following it, which would already ask another computer for a file a link names there.
    bool Plain(const std::wstring &path, bool *folder) const {
        const std::wstring full = dir_ + L"\\" + path;
        WIN32_FIND_DATAW d;
        const HANDLE found = FindFirstFileW(full.c_str(), &d);
        if (found == INVALID_HANDLE_VALUE) return true;
        FindClose(found);
        bool link = (d.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) && IsReparseTagNameSurrogate(d.dwReserved0);
        if (!(d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
            // Nor is a second name of a file that has another, which may be anywhere on the drive.
            const HANDLE h = CreateFileW(full.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
            BY_HANDLE_FILE_INFORMATION i{};
            if (h != INVALID_HANDLE_VALUE) {
                link = link || (GetFileInformationByHandle(h, &i) && i.nNumberOfLinks > 1);
                CloseHandle(h);
            }
        } else if (folder) {
            *folder = true;
        }
        if (link) link_ = path;
        return !link;
    }

    std::wstring dir_;
    mutable std::wstring link_;
};

// The project's scene without what is hidden in it.
scenedraft::State Shown(const project::Folder &folder, const project::Animation &animation) {
    return sceneedit::Built(animation, [&](const scenegraph::Placed &placed) {
        const auto named = animation.scene.pixels.find(placed.source);
        int width = 0, height = 0;
        return named != animation.scene.pixels.end() && folder.SizeOf(named->second, &width, &height) ? scenegraph::Size{(double)width, (double)height}
                                                                                                      : scenegraph::Size{};
    });
}

}  // namespace

std::unique_ptr<Snapshot> Take(const project::Folder &folder, const project::Moment &moment, Settings settings) {
    auto s = std::make_unique<Snapshot>();
    // A link that came to be there meanwhile is said when what it stands for is packed (OwnStore).
    s->folder = project::Folder::OpenAsItIs(folder.dir());
    if (!s->folder) return nullptr;
    s->info = folder.info();
    s->moment = moment;
    s->settings = std::move(settings);
    s->settings.themeOverrides[s->info.id] = OverridesOf(*moment.edits);
    return s;
}

bool Items(const Snapshot &p, const std::wstring &workDir, bool pictures, const std::atomic<bool> &cancel, std::vector<package::Item> *items,
           std::wstring *error) {
    const OwnStore store(p.folder->dir(), p.info, p.moment);
    Settings settings = p.settings;
    // The exporter packs the wallpapers a library keeps, which the project's scene is not one of: the
    // theme goes without one, and is given the scene after.
    if (p.moment.animation) settings.themeOverrides[p.info.id].wallpaper = kNoWallpaper;
    const bool packed = exporter::Build(p.info.id, settings, store, workDir, items, error, true, pictures);
    // The exporter may do without what it does not get, and nothing is to be missing from a theme without a word.
    if (!store.Link().empty()) {
        ALOG(L"project: %s is a link in %s", store.Link().c_str(), p.folder->dir().c_str());
        *error = i18n::Tr("project.refused.link", {{L"name", store.Link()}});
        return false;
    }
    if (!packed) return false;
    if (cancel) return false;
    if (!p.moment.animation) return true;
    std::wstring why;
    const scenedraft::State shown = Shown(*p.folder, *p.moment.animation);
    const std::vector<uint8_t> &xml = items->front().bytes;
    const std::string_view built((const char *)xml.data(), xml.size());
    theme::Theme t, project;
    std::vector<package::Item> made;
    std::string text;
    const auto pack = [&] {
        scenegraph::Document d;
        if (!theme::Parse(built, theme::Form::Package, &t, &why) || !store.LoadTheme(p.info.id, &project, &why) ||
            !scenegraph::Parse(shown.document, scenegraph::Mode::Package, &d, &why))
            return false;
        std::vector<theme::Layer> layers = LayersIn(t, theme::Edited(project, p.settings.OverridesFor(p.info.id)), p.moment), own = layers;
        std::vector<std::wstring> begins;
        if (scenestill::IsPicture(d) && Fewer(&own, &begins)) {
            if (PackPicture(d, shown, *p.folder, workDir, cancel, &own, begins, &made, &why)) return NameWallpaper(built, L"wallpaper.png", own, &text, &why);
            if (cancel) return false;
            // It is a scene all the same.
            ALOG(L"project: no picture stands for the scene of %s: %s", p.info.id.c_str(), why.c_str());
            made.clear();
        }
        made.push_back({ToUtf8(kSceneFile), workDir + L"\\" + kSceneFile, {}});
        return PackScene(shown, *p.folder, workDir, cancel, made.front().file, &why) && NameWallpaper(built, kSceneFile, layers, &text, &why);
    };
    if (!pack()) {
        if (!cancel) {
            ALOG(L"project: %s is not packed: %s", p.info.id.c_str(), why.c_str());
            *error = i18n::Tr("project.build.failed");
        }
        return false;
    }
    items->front().bytes.assign(text.begin(), text.end());
    items->insert(items->begin() + 1, std::make_move_iterator(made.begin()), std::make_move_iterator(made.end()));
    return true;
}

bool WriteTheme(const Snapshot &p, const std::wstring &path, bool pictures, const std::atomic<bool> &cancel, std::wstring *error) {
    const Work work;
    std::vector<package::Item> items;
    std::wstring why;
    if (work.dir.empty()) return *error = i18n::Tr("error.temp_dir"), false;
    if (!Items(p, work.dir, pictures, cancel, &items, error) || cancel) return false;
    // Beside where it goes, and read back before it takes the place of what is there: a file nobody can bring in is no theme.
    const std::wstring made = path + L"." + RandomHex(4) + L".tmp";
    const auto failed = [&](const std::wstring &said) {
        ALOG(L"project: %s", said.c_str());
        DeleteFileW(made.c_str());
        *error = cancel ? L"" : i18n::Tr("export.error.write", {{L"path", path}});
        return false;
    };
    if (!package::Write(items, made, &why)) return failed(why);
    items.clear();
    const std::wstring import = staging::NewImportDir();
    if (import.empty()) return failed(L"there is no folder to read the package back in");
    const staging::Result read = staging::Readable(made, import, cancel);
    secure::RemoveTree(import);
    if (cancel || !read.ok) {
        failed(L"the package does not read as one: " + read.error);
        if (!cancel) *error = read.error.empty() ? i18n::Tr("project.build.failed") : read.error;
        return false;
    }
    return MoveFileExW(made.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING) || failed(L"the package cannot be put in its place: " + std::to_wstring(GetLastError()));
}

scenedraft::State BuiltScene(const project::Folder &folder, const project::Animation &animation) { return Shown(folder, animation); }

AsScene BuiltAsScene(const project::Folder &folder, const project::Moment &moment) {
    if (!moment.animation) return AsScene::No;
    scenegraph::Document d;
    theme::Theme t;
    std::wstring why;
    if (!scenegraph::Parse(Shown(folder, *moment.animation).document, scenegraph::Mode::Package, &d, &why) ||
        !ProjectStore(folder.dir(), folder.info(), moment).LoadTheme(folder.info().id, &t, &why))
        return AsScene::Other;
    if (scenegraph::Moves(d) || scenegraph::ReadsSound(d)) return AsScene::Moves;
    t = theme::Edited(t, OverridesOf(*moment.edits));
    std::vector<theme::Layer> layers = LayersIn(t, t, moment);
    std::vector<std::wstring> begins;
    return scenestill::IsPicture(d) && Fewer(&layers, &begins) ? AsScene::No : AsScene::Other;
}

std::wstring DataIn(const std::wstring &root) { return root + L"\\ProgramData\\AnimeLogon"; }

Packed Pack(const Snapshot &p, const std::wstring &dir, bool pictures, const std::atomic<bool> &cancel) {
    Packed packed, failed;
    failed.error = i18n::Tr("error.temp_dir");
    const std::wstring parts = dir + L"\\parts";
    struct Import {
        std::wstring dir;
        ~Import() {
            if (!dir.empty()) secure::RemoveTree(dir);
        }
    } import;
    packed.root = dir + L"\\library";
    packed.package = dir + L"\\theme.altheme";
    secure::RemoveTree(dir);
    if (!CreateDirectoryW(dir.c_str(), nullptr) || !CreateDirectoryW(parts.c_str(), nullptr) || !paths::CreateDirectories(DataIn(packed.root)) ||
        (import.dir = staging::NewImportDir()).empty())
        return failed;
    std::vector<package::Item> items;
    std::wstring why;
    failed.error.clear();
    if (!Items(p, parts, pictures, cancel, &items, &failed.error) || cancel) return failed;
    // No picture could be drawn of a scene one could have stood for, either.
    if (!staging::kTakesScenes && std::any_of(items.begin(), items.end(), [](const package::Item &i) { return i.name == ToUtf8(kSceneFile); })) {
        failed.error = i18n::Tr("project.publish.scene");
        return failed;
    }
    packed.ownComponents = steam_workshop::CarriesOwnComponents(items);
    if (!package::Write(items, packed.package, &why)) {
        ALOG(L"project: %s", why.c_str());
        failed.error = i18n::Tr("export.error.write", {{L"path", packed.package}});
        return failed;
    }
    items.clear();
    secure::RemoveTree(parts);
    const staging::Result staged = staging::Package(packed.package, import.dir, cancel, {});
    if (cancel) return failed;
    store::PackageResult result;
    if (!staged.ok || store::CommitPackage(scratch::PlainTarget(DataIn(packed.root)), import.dir, &result) != commit::kOk) {
        ALOG(L"project: the theme of %s cannot be imported: %s", p.info.id.c_str(), staged.error.c_str());
        failed.error = staged.ok || staged.error.empty() ? i18n::Tr("project.build.failed") : staged.error;
        return failed;
    }
    packed.theme = result.themeId;
    packed.ok = true;
    return packed;
}

staging::Result Stage(const Snapshot &p, const std::wstring &dir, const std::atomic<bool> &cancel, const staging::Progress &progress) {
    const Work work;
    staging::Result failed;
    std::vector<package::Item> items;
    std::wstring why;
    if (work.dir.empty()) {
        failed.error = i18n::Tr("error.temp_dir");
        return failed;
    }
    if (!Items(p, work.dir, true, cancel, &items, &failed.error)) return failed;
    if (progress) progress(0.2);
    failed.error = i18n::Tr("project.build.failed");
    auto part = [&](double from, double to) {
        return [&progress, from, to](double f) {
            if (progress) progress(from + (to - from) * f);
        };
    };
    // A scene goes in by the same door as an author's, and the rest of the package without it.
    const auto scene = std::find_if(items.begin(), items.end(), [](const package::Item &i) { return i.name == ToUtf8(kSceneFile); });
    std::wstring archive;
    std::vector<theme::Layer> layers;
    if (scene != items.end()) {
        archive = scene->file;
        items.erase(scene);
        std::string text;
        std::vector<uint8_t> &xml = items.front().bytes;
        const std::string_view built((const char *)xml.data(), xml.size());
        theme::Theme t;
        if (!theme::Parse(built, theme::Form::Package, &t, &why) || !NameWallpaper(built, kNoWallpaper, {}, &text, &why)) return failed;
        layers = t.layers;
        xml.assign(text.begin(), text.end());
    }
    const std::wstring file = work.dir + L"\\project.altheme";
    if (!package::Write(items, file, &why)) {
        ALOG(L"project: %s", why.c_str());
        return failed;
    }
    items.clear();
    staging::Result r = staging::Package(file, dir, cancel, part(0.2, archive.empty() ? 1 : 0.4));
    if (!r.ok || archive.empty()) return r;
    package::Reader reader;
    if (!reader.Open(archive, &why)) {
        ALOG(L"project: %s", why.c_str());
        return failed;
    }
    const staging::Result staged = staging::SceneWallpaper(reader, dir + L"\\wallpaper", p.info.name, cancel, part(0.4, 1));
    if (!staged.ok) return staged;
    std::vector<uint8_t> xml;
    std::string text;
    if (!secure::ReadFileBytes(dir + L"\\theme.xml", &xml, theme::kMaxBytes) ||
        !NameWallpaper(std::string_view((const char *)xml.data(), xml.size()), kSceneFile, layers, &text, &why) || !DeleteFileW((dir + L"\\theme.xml").c_str()) ||
        !WriteNew(dir + L"\\theme.xml", text)) {
        ALOG(L"project: the staged theme cannot be given its scene: %s", why.c_str());
        return failed;
    }
    return r;
}

std::wstring FromAnotherFolder(const std::wstring &dir) {
    project::Info info;
    theme::Theme t;
    if (!project::ReadInfo(dir, &info) || info.built.empty()) return {};
    const builtthemes::Record record = builtthemes::Load();
    return record.Has(info.id, info.built) && !record.BuiltIn(info.id, info.built, builtthemes::RealFolder(dir)) && LoadTheme(info.built, &t, nullptr)
               ? info.built
               : std::wstring();
}

Outcome Commit(Library &library, project::Folder &folder, const std::wstring &dir, const Window &window, std::wstring *theme, std::wstring *replaced) {
    std::set<std::wstring> before;
    for (const ThemeEntry &e : library.themes()) before.insert(e.id);
    const int code = window.elevated(L"--commit-package " + commit::Quote(dir));
    if (code != commit::kOk) return code == commit::kDeclined ? Outcome::Declined : Outcome::Failed;
    // What other windows saved while the prompt was up is read before anything is changed.
    library.Reload();
    std::wstring made;
    size_t alike = 0;
    for (const ThemeEntry &e : library.themes())
        if (!before.count(e.id) && e.name == folder.info().name) made = e.id, ++alike;
    // Another window may have imported a theme of the same name meanwhile. Taking that one for the project's
    // would remove it at the next building, so neither is taken: both stay in the library for the person.
    if (alike != 1) {
        ALOG(L"project: %zu new themes are called %s -- none is taken for the one built", alike, folder.info().name.c_str());
        return Outcome::Failed;
    }
    // A theme, and what no other theme uses of what it does.
    auto removal = [&library](const std::wstring &id) {
        std::vector<std::wstring> wallpapers, components;
        library.OnlyUsedBy(id, &wallpapers, &components);
        std::wstring args = L"--remove-theme " + id;
        for (const std::wstring &w : wallpapers) args += L" --remove-wallpaper " + w;
        for (const std::wstring &c : components) args += L" --remove-component " + c;
        return args;
    };
    project::Info info = folder.info();
    // What the folder says of themes built before is somebody else's word when the folder came from them.
    const builtthemes::Record record = builtthemes::Load();
    const std::wstring here = builtthemes::RealFolder(folder.dir());
    const auto unknown = [&](const std::wstring &id) {
        return !record.BuiltIn(info.id, id, here) && !(id == window.replaces && record.Has(info.id, id));
    };
    if (!info.built.empty() && unknown(info.built)) {
        ALOG(L"project: theme %s was not built from %s here -- it is left alone", info.built.c_str(), info.id.c_str());
        info.built.clear();
    }
    info.old.erase(std::remove_if(info.old.begin(), info.old.end(), unknown), info.old.end());
    const std::wstring previous = info.built;
    if (!previous.empty() && library.Entry(previous)) {
        const std::wstring was = SerializeSettings(library.settings());
        library.Move(info.built, made);
        if (SerializeSettings(library.settings()) != was && !window.save()) {
            // Where the save was refused the settings are back as they were already.
            library.Move(made, info.built);
            window.elevated(removal(made));
            library.Reload();
            return Outcome::NotSaved;
        }
        info.old.push_back(info.built);
    }
    info.built = made;
    if (theme) *theme = made;
    if (replaced) *replaced = previous;
    std::vector<std::wstring> items;
    for (const auto &[item, published] : steam_workshop::LoadRecords(steam_workshop::RecordsPath()).published)
        if (published.kind == steam_workshop::Kind::Theme && published.id == previous) items.push_back(item);
    // Where this fails the theme stays in the library when the project is built again.
    builtthemes::Change([&](builtthemes::Record *r) {
        if (!previous.empty() && previous == window.replaces) r->Moved(info.id, previous, items, here);
        r->Add(info.id, made, here);
    });
    folder.Change(info);
    ALOG(L"project: %s is theme %s", info.id.c_str(), made.c_str());
    // The one before, and any an earlier building could not remove.
    std::vector<std::wstring> kept;
    for (const std::wstring &old : info.old) {
        if (!library.Entry(old)) continue;
        if (window.elevated(removal(old)) != commit::kOk) kept.push_back(old);
        library.Reload();
    }
    info.old = kept;
    folder.Change(info);
    // Those that went now, and any that went meanwhile some other way. Asked of the disk: what another window built
    // since is not in the library as it was last read here.
    builtthemes::Change([](builtthemes::Record *r) { r->Prune(ThemeExists); });
    return Outcome::Done;
}

}  // namespace app::projectbuild
