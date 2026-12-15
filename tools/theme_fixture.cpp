// Makes an installed theme with an image wallpaper out of any picture, for trying the logon
// screen on a lab machine without the settings app:
//   theme_fixture <picture> <out dir> [options]
// writes, ready to be copied into %ProgramData%\AnimeLogon\ by an administrator:
//   <out>\wallpapers\<id>\wallpaper.ini, image.bmp   the picture as an image wallpaper
//   <out>\themes\<id>\theme.xml                       that wallpaper, the clock, and a second
//                                                      clock instance "corner" styled otherwise
//   <out>\settings-fragment.ini                       "theme = <id>", selecting it
// The picture is decoded and stored exactly as the settings app's import does it
// (image::Normalize, bitmap::Build).
//
// Options, each as theme.xml has it (theme.h):
//   --fit fill|fit|stretch   --focus x,y   --brightness b   --blur b   --name <the theme's name>
//   --component <id>=<built-in component>[;<key>=<value>]...
//   --layer <id>=<name>=<picture>
// The components and layers given make the theme's stack in the order given, the bottom one first, in
// place of the two clocks. A layer's picture is its shape over the whole of the wallpaper (image.h
// DecodeShape: white, or what is not transparent, is the layer), kept as the library keeps it:
//   <out>\files\<sha256>.shape, .ini
// With <out> a sandbox's ProgramData\AnimeLogon (paths.h), lock_picture draws the theme, and
// import_cli export-from packs it.
#include <windows.h>
#include <bcrypt.h>

#include <fcntl.h>
#include <io.h>

#include <cstdio>
#include <map>
#include <string>
#include <vector>

#include "animelogon/bitmap.h"
#include "animelogon/components.h"
#include "animelogon/files.h"
#include "animelogon/image.h"
#include "animelogon/secure.h"
#include "animelogon/text.h"
#include "animelogon/theme.h"
#include "animelogon/wallpaper.h"

using namespace animelogon;

namespace {

bool WriteAll(const std::wstring &path, const void *bytes, size_t size) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    size_t done = 0;
    bool ok = true;
    while (ok && done < size) {
        const DWORD want = (DWORD)(size - done > (1u << 24) ? (1u << 24) : size - done);
        DWORD wrote = 0;
        ok = WriteFile(h, (const uint8_t *)bytes + done, want, &wrote, nullptr) && wrote == want;
        done += wrote;
    }
    CloseHandle(h);
    return ok;
}

std::wstring Sha256(const std::vector<uint8_t> &bytes) {
    uint8_t digest[32] = {};
    if (!BCRYPT_SUCCESS(BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, const_cast<uint8_t *>(bytes.data()),
                                   (ULONG)bytes.size(), digest, sizeof(digest))))
        return {};
    std::wstring hex;
    for (uint8_t b : digest) hex += Format(L"%02x", b);
    return hex;
}

int Fail(const wchar_t *what, const std::wstring &detail = {}) {
    std::fwprintf(stderr, L"theme_fixture: %s%s%s\n", what, detail.empty() ? L"" : L": ", detail.c_str());
    return 1;
}

}  // namespace

int wmain(int argc, wchar_t **argv) {
    _setmode(_fileno(stdout), _O_U8TEXT);
    _setmode(_fileno(stderr), _O_U8TEXT);
    auto usage = [] {
        std::fwprintf(stderr, L"usage: theme_fixture <picture> <out dir> [--fit f] [--focus x,y] [--brightness b] [--blur b] [--name n]\n"
                              L"                     [--component id=component[;key=value]...]... [--layer id=name=picture]...\n");
        return 2;
    };
    if (argc < 3 || argc % 2 == 0) return usage();
    const std::wstring source = argv[1], out = argv[2];

    image::Picture picture;
    std::wstring why;
    if (image::Normalize(source, &picture, &why) != image::Status::Ok) return Fail(L"the picture was refused", why);
    const std::vector<uint8_t> bmp = bitmap::Build(picture.width, picture.height, picture.bgra.data(), picture.bgra.size());
    if (bmp.empty()) return Fail(L"the picture could not be stored");

    WallpaperInfo w;
    w.id = NewWallpaperId();
    w.kind = WallpaperKind::Image;
    const size_t slash = source.find_last_of(L"\\/");
    w.sourceName = slash == std::wstring::npos ? source : source.substr(slash + 1);
    w.name = L"Fixture " + w.sourceName;
    SYSTEMTIME now{};
    GetLocalTime(&now);
    w.importedAt = Format(L"%04u-%02u-%02uT%02u:%02u:%02u", now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute,
                          now.wSecond);
    w.width = picture.width;
    w.height = picture.height;
    w.sha256 = Sha256(bmp);
    const std::wstring infoText = SerializeWallpaperInfo(w);
    WallpaperInfo check;
    if (!ParseWallpaperInfo(infoText, &check, &why)) return Fail(L"wallpaper.ini does not parse", why);

    theme::Theme t;
    t.name = L"Fixture";
    t.author = L"AnimeLogon";
    t.wallpaper = w.id;
    t.fit = Scaling::Fill;
    theme::Instance clock;
    clock.id = L"clock";
    clock.ref = L"clock";
    theme::Instance corner;
    corner.id = L"corner";
    corner.ref = L"clock";
    corner.sets = {{L"p1.anchor", L"bottom-right"}, {L"p1.size", L"6"}, {L"color", L"#FFD27F"}, {L"shade", L"off"}};
    t.components = {clock, corner};
    std::map<std::wstring, std::vector<uint8_t>> shapes;  // by library id
    std::map<std::wstring, files::File> shapeInfo;
    bool own = false;
    for (int i = 3; i + 1 < argc; i += 2) {
        const std::wstring option = argv[i], value = argv[i + 1];
        const size_t eq = value.find(L'=');
        if (option == L"--fit" ? Parse(value, &t.fit)
            : option == L"--focus" ? ParseFocus(value, &t.focus)
            : option == L"--brightness" ? ParseBrightness(value, &t.brightness)
            : option == L"--blur" ? ParseBlur(value, &t.blur)
                                  : option == L"--name") {
            if (option == L"--name") t.name = value;
            continue;
        }
        if ((option != L"--component" && option != L"--layer") || eq == std::wstring::npos) return usage();
        if (!own) t.components.clear();
        own = true;
        if (option == L"--layer") {
            const size_t second = value.find(L'=', eq + 1);
            if (second == std::wstring::npos) return usage();
            theme::Layer l;
            l.id = value.substr(0, eq);
            l.name = value.substr(eq + 1, second - eq - 1);
            l.over = t.components.size();
            std::vector<uint8_t> bytes, file;
            files::Shape shape;
            if (!secure::ReadFileBytes(value.substr(second + 1), &bytes, (size_t)image::kMaxSourceBytes) ||
                image::DecodeShape(bytes.data(), bytes.size(), &file, &l.shape, &shape, &why) != image::Status::Ok)
                return Fail(L"the layer's picture was refused", why);
            files::File f;
            f.kind = files::Kind::Shape;
            f.name = l.name;
            f.width = shape.width;
            f.height = shape.height;
            shapeInfo[l.shape] = f;
            shapes[l.shape] = std::move(file);
            t.layers.push_back(l);
            continue;
        }
        theme::Instance c;
        c.id = value.substr(0, eq);
        std::wstring rest = value.substr(eq + 1);
        c.ref = rest.substr(0, rest.find(L';'));
        for (size_t at = rest.find(L';'); at != std::wstring::npos;) {
            const size_t next = rest.find(L';', at + 1);
            const std::wstring set = rest.substr(at + 1, next == std::wstring::npos ? next : next - at - 1);
            const size_t is = set.find(L'=');
            if (is == std::wstring::npos) return usage();
            c.sets[set.substr(0, is)] = set.substr(is + 1);
            at = next;
        }
        t.components.push_back(std::move(c));
    }
    const std::string themeText = theme::Normalize(t);
    theme::Theme parsed;
    if (!theme::Parse(themeText, theme::Form::Installed, &parsed, &why)) return Fail(L"theme.xml does not parse", why);
    for (const theme::Instance &c : t.components) {
        skin::Skin builtIn;
        if (!BuiltInComponent(c.ref, &builtIn)) return Fail(L"no such built-in component", c.ref);
        for (const auto &[key, value] : c.sets)
            if (!skin::Accepts(builtIn, key, value)) return Fail((c.ref + L" does not take").c_str(), key + L" = " + value);
    }
    const std::wstring themeId = NewThemeId();

    const std::wstring wallpaperDir = out + L"\\wallpapers\\" + w.id, themeDir = out + L"\\themes\\" + themeId;
    for (const std::wstring &dir : {out, out + L"\\wallpapers", wallpaperDir, out + L"\\themes", themeDir})
        if (!CreateDirectoryW(dir.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS)
            return Fail(L"cannot make", dir);
    if (!shapes.empty() && !CreateDirectoryW((out + L"\\files").c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS)
        return Fail(L"cannot make", out + L"\\files");
    for (const auto &[id, bytes] : shapes) {
        const std::string ini = files::Serialize(shapeInfo[id]);
        const std::wstring path = out + L"\\files\\" + id;
        if (!WriteAll(path + L".shape", bytes.data(), bytes.size()) || !WriteAll(path + L".ini", ini.data(), ini.size()))
            return Fail(L"cannot write", path);
    }
    const std::string info = ToUtf8(infoText), fragment = ToUtf8(L"theme = " + themeId + L"\r\n");
    if (!WriteAll(wallpaperDir + L"\\image.bmp", bmp.data(), bmp.size()) ||
        !WriteAll(wallpaperDir + L"\\wallpaper.ini", info.data(), info.size()) ||
        !WriteAll(themeDir + L"\\theme.xml", themeText.data(), themeText.size()) ||
        !WriteAll(out + L"\\settings-fragment.ini", fragment.data(), fragment.size()))
        return Fail(L"cannot write under", out);
    std::wstring stack;
    for (const std::wstring &id : t.Stack()) stack += (stack.empty() ? L"" : L", ") + id;
    std::wprintf(L"wallpaper %s: %dx%d, %zu bytes\ntheme %s: %s\n", w.id.c_str(), w.width, w.height, bmp.size(), themeId.c_str(),
                 stack.c_str());
    return 0;
}
