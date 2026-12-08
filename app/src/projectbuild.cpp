#include "projectbuild.h"

#include <objbase.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <set>

#include "animelogon/bitmap.h"
#include "animelogon/i18n.h"
#include "animelogon/image.h"
#include "animelogon/log.h"
#include "animelogon/package.h"
#include "animelogon/scenegraph.h"
#include "animelogon/secure.h"
#include "animelogon/text.h"
#include "animelogon/theme.h"
#include "commit.h"
#include "exporter.h"
#include "projects.h"
#include "sceneedit.h"
#include "sceneimport.h"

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
               std::vector<uint8_t> *archive, std::wstring *why) {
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
    return package::WriteToMemory(items, archive, why);
}

// theme.xml of `items` or of a staged package, naming `wallpaper`.
bool NameWallpaper(std::string_view text, const std::wstring &wallpaper, std::string *out, std::wstring *why) {
    theme::Theme t;
    if (!theme::Parse(text, theme::Form::Package, &t, why)) return false;
    t.wallpaper = wallpaper;
    *out = theme::Normalize(t);
    return theme::Parse(*out, theme::Form::Package, &t, why);
}

// A directory of its own for a while.
struct Work {
    std::wstring dir = exporter::NewWorkDir();
    ~Work() {
        if (!dir.empty()) secure::RemoveTree(dir);
    }
};

constexpr const wchar_t *kSceneFile = L"wallpaper.alscene";

}  // namespace

std::unique_ptr<Snapshot> Take(const project::Folder &folder, const project::Moment &moment, Settings settings) {
    auto s = std::make_unique<Snapshot>();
    s->folder = project::Folder::Open(folder.dir());
    if (!s->folder) return nullptr;
    s->info = folder.info();
    s->moment = moment;
    s->settings = std::move(settings);
    s->settings.themeOverrides[s->info.id] = OverridesOf(*moment.edits);
    return s;
}

bool Items(const Snapshot &p, const std::wstring &workDir, bool pictures, const std::atomic<bool> &cancel, std::vector<package::Item> *items,
           std::wstring *error) {
    const ProjectStore store(p.folder->dir(), p.info, p.moment.theme);
    Settings settings = p.settings;
    // The exporter packs the wallpapers a library keeps, which the project's scene is not one of: the
    // theme goes without one, and is given the scene after.
    if (p.moment.animation) settings.themeOverrides[p.info.id].wallpaper = kNoWallpaper;
    if (!exporter::Build(p.info.id, settings, store, workDir, items, error, true, pictures)) return false;
    if (cancel) return false;
    if (!p.moment.animation) return true;
    package::Item scene{ToUtf8(kSceneFile), L"", {}};
    std::wstring why;
    std::string text;
    const std::vector<uint8_t> &xml = items->front().bytes;
    const scenedraft::State shown = sceneedit::Built(*p.moment.animation, [&](const scenegraph::Placed &placed) {
        const auto named = p.moment.animation->scene.pixels.find(placed.source);
        int width = 0, height = 0;
        return named != p.moment.animation->scene.pixels.end() && p.folder->SizeOf(named->second, &width, &height) ? scenegraph::Size{(double)width, (double)height}
                                                                                                                : scenegraph::Size{};
    });
    if (!PackScene(shown, *p.folder, workDir, cancel, &scene.bytes, &why) ||
        !NameWallpaper(std::string_view((const char *)xml.data(), xml.size()), kSceneFile, &text, &why)) {
        if (!cancel) {
            ALOG(L"project: %s is not packed: %s", p.info.id.c_str(), why.c_str());
            *error = i18n::Tr("project.build.failed");
        }
        return false;
    }
    items->front().bytes.assign(text.begin(), text.end());
    items->insert(items->begin() + 1, std::move(scene));
    return true;
}

bool WriteTheme(const Snapshot &p, const std::wstring &path, bool pictures, const std::atomic<bool> &cancel, std::wstring *error) {
    const Work work;
    std::vector<package::Item> items;
    std::wstring why;
    if (work.dir.empty()) return *error = i18n::Tr("error.temp_dir"), false;
    if (!Items(p, work.dir, pictures, cancel, &items, error) || cancel) return false;
    if (package::Write(items, path, &why)) return true;
    ALOG(L"project: %s", why.c_str());
    *error = i18n::Tr("export.error.write", {{L"path", path}});
    return false;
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
    std::vector<uint8_t> archive;
    if (scene != items.end()) {
        archive = std::move(scene->bytes);
        items.erase(scene);
        std::string text;
        std::vector<uint8_t> &xml = items.front().bytes;
        if (!NameWallpaper(std::string_view((const char *)xml.data(), xml.size()), kNoWallpaper, &text, &why)) return failed;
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
    if (!reader.OpenBytes(std::move(archive), &why)) {
        ALOG(L"project: %s", why.c_str());
        return failed;
    }
    const staging::Result staged = staging::SceneWallpaper(reader, dir + L"\\wallpaper", p.info.name, cancel, part(0.4, 1));
    if (!staged.ok) return staged;
    std::vector<uint8_t> xml;
    std::string text;
    if (!secure::ReadFileBytes(dir + L"\\theme.xml", &xml, theme::kMaxBytes) ||
        !NameWallpaper(std::string_view((const char *)xml.data(), xml.size()), kSceneFile, &text, &why) || !DeleteFileW((dir + L"\\theme.xml").c_str()) ||
        !WriteNew(dir + L"\\theme.xml", text)) {
        ALOG(L"project: the staged theme cannot be given its scene: %s", why.c_str());
        return failed;
    }
    return r;
}

Outcome Commit(Library &library, project::Folder &folder, const std::wstring &dir, const Window &window, std::wstring *theme) {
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
    if (library.Entry(info.built)) {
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
    return Outcome::Done;
}

}  // namespace app::projectbuild
