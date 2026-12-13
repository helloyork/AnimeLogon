#include "examples.h"

#include <windows.h>

#include <algorithm>
#include <map>

#include "animelogon/i18n.h"
#include "animelogon/log.h"
#include "animelogon/paths.h"
#include "animelogon/scenegraph.h"
#include "animelogon/secure.h"
#include "animelogon/text.h"

#include "projectbuild.h"

using namespace animelogon;
namespace sg = animelogon::scenegraph;

namespace app::examples {
namespace {

// Every example there is, in the order the page shows them.
constexpr const wchar_t *kAll[] = {L"lake", L"aurora", L"snow"};
constexpr size_t kMaxCardBytes = 1024 * 1024;

bool Known(const std::wstring &id) {
    return std::any_of(std::begin(kAll), std::end(kAll), [&](const wchar_t *k) { return id == k; });
}
std::string Key(const std::wstring &id) { return "example." + ToUtf8(id); }

// The scene of one, its text and what it says. What it names is pictures and masks, each one file.
bool Read(const std::wstring &folder, std::string *text, sg::Document *d) {
    std::vector<uint8_t> bytes;
    std::wstring why;
    if (!secure::ReadFileBytes(folder + L"\\scene.xml", &bytes, sg::kMaxTextBytes)) why = L"scene.xml cannot be read";
    else if (text->assign(bytes.begin(), bytes.end()); sg::Parse(*text, sg::Mode::Package, d, &why)) {
        for (const sg::Asset &a : d->assets)
            if ((a.kind != sg::AssetKind::Image && a.kind != sg::AssetKind::Mask) || a.files.size() != 1) why = L"an asset is neither a picture nor a mask";
        if (d->assets.empty()) why = L"it has no pictures";
        if (why.empty()) return true;
    }
    ALOG(L"example: %s: %s", folder.c_str(), why.c_str());
    return false;
}

std::wstring FileOf(const std::wstring &folder, const sg::Asset &a) {
    std::wstring path = folder + L"\\" + a.files[0];
    std::replace(path.begin(), path.end(), L'/', L'\\');
    return path;
}

// A grey picture as the mask it is: white lets everything through.
scenedraft::Pixels MaskOf(const scenedraft::Pixels &grey) {
    scenedraft::Pixels m;
    m.format = scenedraft::Format::Mask;
    m.width = grey.width;
    m.height = grey.height;
    m.bytes.resize((size_t)m.width * m.height);
    for (size_t i = 0; i < m.bytes.size(); ++i) m.bytes[i] = grey.bytes[i * 4 + 1];
    return m;
}

}  // namespace

std::wstring Dir() { return paths::ModuleDir() + L"examples"; }

std::vector<Example> Installed(const std::wstring &dir) {
    std::vector<Example> found;
    // None at all is how a program without them is.
    if (GetFileAttributesW(dir.c_str()) == INVALID_FILE_ATTRIBUTES) return found;
    for (const wchar_t *id : kAll) {
        const std::wstring folder = dir + L"\\" + id;
        std::string text;
        sg::Document d;
        if (!Read(folder, &text, &d)) continue;
        const auto missing = std::find_if(d.assets.begin(), d.assets.end(),
                                          [&](const sg::Asset &a) { return GetFileAttributesW(FileOf(folder, a).c_str()) == INVALID_FILE_ATTRIBUTES; });
        if (missing != d.assets.end()) ALOG(L"example: %s is not there", FileOf(folder, *missing).c_str());
        else found.push_back({id, d.author});
    }
    return found;
}

std::wstring Name(const std::wstring &id) { return Known(id) ? i18n::Tr(Key(id)) : std::wstring(); }

std::vector<uint8_t> Card(const std::wstring &dir, const std::wstring &id) {
    std::vector<uint8_t> bytes;
    if (!Known(id) || !secure::ReadFileBytes(dir + L"\\" + id + L".jpg", &bytes, kMaxCardBytes)) bytes.clear();
    return bytes;
}

bool Make(const std::wstring &dir, const std::wstring &id, const std::wstring &name, const sceneedit::Keep &keep, Made *out, std::wstring *why) {
    *out = {};
    const std::wstring folder = dir + L"\\" + id;
    const auto refuse = [&](const char *key) {
        *out = {};
        *why = i18n::Tr(key);
        return false;
    };
    std::string text;
    sg::Document d;
    if (!Known(id)) {
        ALOG(L"example: there is none called %s", id.c_str());
        return refuse("project.refused.example");
    }
    if (!Read(folder, &text, &d)) return refuse("project.refused.example");
    std::map<std::wstring, std::wstring> pixels;
    for (const sg::Asset &a : d.assets) {
        const bool mask = a.kind == sg::AssetKind::Mask;
        const std::wstring file = FileOf(folder, a);
        const scenedraft::PixelsRef read = projectbuild::ReadPicture(file, why);  // says in the log why not
        if (!read) return refuse("project.refused.example");
        if (!mask && out->picture.bgra.empty()) {
            out->picture.width = read->width;
            out->picture.height = read->height;
            out->picture.bgra = read->bytes;
            for (size_t i = 3; i < out->picture.bgra.size(); i += 4) out->picture.bgra[i] = 255;
        }
        const std::wstring kept = keep(mask ? MaskOf(*read) : *read);
        if (kept.empty()) return refuse("project.refused.disk");
        pixels[a.id] = kept;
    }
    if (out->picture.bgra.empty()) {
        ALOG(L"example: %s has no picture", folder.c_str());
        return refuse("project.refused.example");
    }
    out->scene = sceneedit::FromDocument(text, name, std::move(pixels), [&](const std::wstring &node) {
        const std::string key = Key(id) + "." + ToUtf8(node);
        return i18n::Has(key) ? i18n::Tr(key) : std::wstring();
    });
    if (!out->scene) {
        ALOG(L"example: the scene of %s is refused: %s", folder.c_str(), out->scene.why.c_str());
        return refuse("project.refused.example");
    }
    return true;
}

}  // namespace app::examples
