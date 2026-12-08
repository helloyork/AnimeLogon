// Font files the library keeps (files.h): what is shown of one, and the component renderer drawing
// with one that a font setting names by its id.
#include <windows.h>

#include <string>
#include <vector>

#include "animelogon/files.h"
#include "animelogon/paths.h"
#include "animelogon/secure.h"
#include "animelogon/sha256.h"
#include "animelogon/skin.h"
#include "animelogon/skinpreview.h"
#include "animelogon/text.h"
#include "check.h"
#include "format1_builtins.h"

using namespace animelogon;

namespace {

std::vector<uint8_t> WindowsFont(const wchar_t *name) {
    wchar_t windows[MAX_PATH]{};
    GetWindowsDirectoryW(windows, MAX_PATH);
    std::vector<uint8_t> bytes;
    secure::ReadFileBytes(std::wstring(windows) + L"\\Fonts\\" + name, &bytes, (size_t)files::kMaxFontBytes);
    return bytes;
}

bool Write(const std::wstring &path, const void *bytes, size_t size) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    DWORD n = 0;
    const bool ok = h != INVALID_HANDLE_VALUE && WriteFile(h, bytes, (DWORD)size, &n, nullptr) && n == size;
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    return ok;
}

}  // namespace

// What the settings app shows of a font file reads back as it was written, and a font's .ini is
// refused without its family or format, or with a format no font file has.
TEST(AFontFilesInfoReadsBack) {
    files::File f;
    f.kind = files::Kind::Font;
    f.name = L"PingFang SC.ttf";
    f.family = L"PingFang SC";
    f.format = L"ttc";
    files::File back;
    CHECK(files::Parse(files::Serialize(f), &back) && back.kind == files::Kind::Font && back.name == f.name &&
          back.family == f.family && back.format == L"ttc");
    CHECK(!files::Parse("kind = font\r\nname = a.ttf\r\nformat = ttf\r\n", &back));
    CHECK(!files::Parse("kind = font\r\nname = a.ttf\r\nfamily = A\r\n", &back));
    CHECK(!files::Parse("kind = font\r\nname = a.ttf\r\nfamily = A\r\nformat = woff\r\n", &back));
    CHECK(!files::Parse("kind = font\r\nname = a.ttf\r\nfamily = A/B\r\nformat = ttf\r\n", &back));
    // A sound's .ini is still a sound's.
    CHECK(files::Parse("kind = audio\r\nname = a.wav\r\nseconds = 2\r\n", &back) && back.kind == files::Kind::Audio);
    const uint8_t ttf[] = {0, 1, 0, 0}, otf[] = {'O', 'T', 'T', 'O'}, ttc[] = {'t', 't', 'c', 'f'}, woff[] = {'w', 'O', 'F', 'F'};
    CHECK(files::FontFormat(ttf, 4) == L"ttf" && files::FontFormat(otf, 4) == L"otf" && files::FontFormat(ttc, 4) == L"ttc");
    CHECK(files::FontFormat(woff, 4).empty() && files::FontFormat(ttf, 3).empty());
}

// A font setting that names a font file the library keeps draws its text in that font, exactly as
// the same font installed for all users would; one that names a file the library does not have draws
// it in the default font.
TEST(TheRendererDrawsWithAFontFileTheLibraryKeeps) {
    const std::vector<uint8_t> font = WindowsFont(L"wingding.ttf");
    CHECK(!font.empty());
    if (font.empty()) return;
    wchar_t temp[MAX_PATH]{};
    GetTempPathW(MAX_PATH, temp);
    const std::wstring box = std::wstring(temp) + L"font-file-" + RandomHex(6);
    paths::UseSandbox(box + L"\\");
    struct Leave {
        std::wstring box;
        ~Leave() {
            paths::UseSandbox(L"");
            secure::RemoveTree(box);
        }
    } leave{box};

    const std::wstring id = Sha256Of(font.data(), font.size());
    files::File f;
    f.kind = files::Kind::Font;
    f.name = L"wingding.ttf";
    f.family = L"Wingdings";
    f.format = L"ttf";
    const std::string info = files::Serialize(f);
    CHECK(paths::CreateDirectories(files::Dir()));
    CHECK(Write(files::FontPath(id, L"ttf"), font.data(), font.size()) && Write(files::InfoPath(id), info.data(), info.size()));
    files::File loaded;
    CHECK(files::LoadFont(id, &loaded) && loaded.family == L"Wingdings" && loaded.path == files::FontPath(id, L"ttf"));
    CHECK(!files::LoadSound(id, &loaded));
    const std::vector<files::File> all = files::Fonts();
    CHECK(all.size() == 1 && all[0].id == id);

    const RegionalFormat us{L"en-US", L"h:mm tt", L"dddd, MMMM d, yyyy"};
    SYSTEMTIME now{};
    now.wYear = 2026;
    now.wMonth = 11;
    now.wDay = 28;
    now.wDayOfWeek = 6;
    now.wHour = 21;
    now.wMinute = 5;
    auto draw = [&](const std::wstring &family) {
        Picture background;
        background.width = 640;
        background.height = 360;
        background.bgra.assign((size_t)640 * 360 * 4, 0);
        Picture out;
        SkinPreview preview;
        if (!preview.Render(background, skin::Resolve(Format1Clock(), {{L"font", family}}), ClockStyle{}, us, now, &out))
            return std::vector<uint8_t>();
        return out.bgra;
    };
    const std::vector<uint8_t> installed = draw(L"Wingdings"), file = draw(id), plain = draw(L""),
                               missing = draw(std::wstring(64, L'a'));
    CHECK(!installed.empty() && installed == file);
    CHECK(!plain.empty() && plain != installed);
    CHECK(missing == plain);

    // A view that drew without the file, which was not there yet, draws with it once told to look again.
    {
        Picture background, out;
        background.width = 640;
        background.height = 360;
        background.bgra.assign((size_t)640 * 360 * 4, 0);
        SkinPreview kept;
        auto again = [&] {
            CHECK(kept.Render(background, skin::Resolve(Format1Clock(), {{L"font", id}}), ClockStyle{}, us, now, &out));
            return out.bgra;
        };
        const std::wstring path = files::FontPath(id, L"ttf"), away = path + L".away";
        CHECK(MoveFileW(path.c_str(), away.c_str()));
        CHECK(again() == plain);
        CHECK(MoveFileW(away.c_str(), path.c_str()));
        kept.ForgetFonts();
        CHECK(again() == file);
    }

    // A view that has drawn with the file does not keep it from being removed (store::RemoveFile, in
    // the elevated helper, while the settings app still shows a preview).
    {
        Picture background, out;
        background.width = 320;
        background.height = 180;
        background.bgra.assign((size_t)320 * 180 * 4, 0);
        SkinPreview held;
        CHECK(held.Render(background, skin::Resolve(Format1Clock(), {{L"font", id}}), ClockStyle{}, us, now, &out));
        CHECK(DeleteFileW(files::FontPath(id, L"ttf").c_str()));
        CHECK(DeleteFileW(files::InfoPath(id).c_str()));
        CHECK(!files::LoadFont(id, &loaded) && files::Fonts().empty());
    }
}
