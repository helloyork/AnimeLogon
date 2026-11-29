// The diagnostics' handling of text (app/src/diagnostics.h): the person taken out of it, the end of
// a log kept, the lock screen's ends found; and the zip they are written in.
#include "check.h"

#include <string>
#include <vector>

#include "animelogon/package.h"

#include "diagnostics.h"

using namespace app::diagnostics;
using animelogon::package::Item;

namespace {

Person Someone() {
    Person p;
    p.profiles = {L"C:\\Users\\kana", L"C:/Users/kana", L"C:\\\\Users\\\\kana", L"C:\\Users\\KANA~1"};
    p.names = {L"kana", L"Kana Aoi"};
    return p;
}

std::vector<uint8_t> Bytes(const std::string &s) { return {s.begin(), s.end()}; }

uint32_t U32(const std::vector<uint8_t> &b, size_t at) {
    return (uint32_t)b[at] | (uint32_t)b[at + 1] << 8 | (uint32_t)b[at + 2] << 16 | (uint32_t)b[at + 3] << 24;
}

}  // namespace

TEST(DiagnosticsRewritePathsInsideTheProfile) {
    const Person p = Someone();
    CHECK(Scrub(L"open C:\\Users\\kana\\AppData\\Local\\AnimeLogon\\app.log", p) == L"open %USERPROFILE%\\AppData\\Local\\AnimeLogon\\app.log");
    // Any case, any spelling a path takes.
    CHECK(Scrub(L"c:\\users\\KANA\\x", p) == L"%USERPROFILE%\\x");
    CHECK(Scrub(L"\"C:/Users/kana/Videos/a.mp4\"", p) == L"\"%USERPROFILE%/Videos/a.mp4\"");
    CHECK(Scrub(L"{\"dir\":\"C:\\\\Users\\\\kana\\\\Desktop\"}", p) == L"{\"dir\":\"%USERPROFILE%\\\\Desktop\"}");
    CHECK(Scrub(L"C:\\Users\\KANA~1\\AppData", p) == L"%USERPROFILE%\\AppData");
    CHECK(Scrub(L"C:\\Users\\kana", p) == L"%USERPROFILE%");
    // Another account's folder is not this one's, though its name starts the same way: the name in
    // it still goes when it stands as a word.
    CHECK(Scrub(L"C:\\Users\\kana2\\x", p) == L"C:\\Users\\kana2\\x");
    CHECK(Scrub(L"C:\\Users\\kana.WORK\\x", p) == L"C:\\Users\\%USERNAME%.WORK\\x");
}

TEST(DiagnosticsRewriteTheAccountsNamesStandingAlone) {
    const Person p = Someone();
    CHECK(Scrub(L"signed in as kana on KANA-PC", p) == L"signed in as %USERNAME% on %USERNAME%-PC");
    CHECK(Scrub(L"name: Kana Aoi.", p) == L"name: %USERNAME%.");
    // Inside a longer word it is another word.
    CHECK(Scrub(L"kanagawa akana kana_1", p) == L"kanagawa akana %USERNAME%_1");
    CHECK(Scrub(L"D:\\tmp\\kana\\x", p) == L"D:\\tmp\\%USERNAME%\\x");
    CHECK(Scrub(L"nothing here", p) == L"nothing here");
    CHECK(Scrub(L"", p).empty());
    CHECK(ScrubUtf8("C:\\Users\\kana\\\xe5\xa3\x81\xe7\xba\xb8", p) == "%USERPROFILE%\\\xe5\xa3\x81\xe7\xba\xb8");
}

TEST(DiagnosticsKeepTheEndOfALogFromALine) {
    CHECK(Tail("a\r\nb\r\n", 100) == "a\r\nb\r\n");
    // The last 9 bytes start with the end of line 2, which goes too: 14 bytes before line 3.
    const std::string log = "line1\r\nline2\r\nline3\r\n";
    CHECK(Tail(log, 9) == "(14 bytes before this line are not included)\r\nline3\r\n");
    // Bytes already skipped when the file was read count too, and the first line read is a part.
    CHECK(Tail("ne2\r\nline3\r\n", 100, 9) == "(14 bytes before this line are not included)\r\nline3\r\n");
    CHECK(Tail("no line end", 4) == "(11 bytes before this line are not included)\r\n");
    CHECK(Tail("", 4).empty());
}

TEST(DiagnosticsFindHowTheLockScreenEnded) {
    const std::string log =
        "2026-11-28 10:00:00.000 [1] launcher: overlay pid 5 on WinSta0\\Winlogon in session 1\r\n"
        "2026-11-28 10:01:00.000 [1] launcher: overlay exited (3, 0x00000003) after 60000 ms -- dismissed\r\n"
        "2026-11-28 10:02:00.000 [1] launcher: overlay exited (0, 0x00000000) after 100 ms -- not dismissed\r\n"
        "2026-11-28 10:03:00.000 [1] launcher: overlay exited (3221225477, 0xC0000005) after 5 ms -- crashed\n";
    const std::vector<std::string> all = Exits(log, 10);
    CHECK(all.size() == 3);
    CHECK(all.size() == 3 && all[0].find("0x00000003") != std::string::npos && all[2].find("0xC0000005") != std::string::npos);
    CHECK(all.size() == 3 && all[0].back() != '\r');
    const std::vector<std::string> last = Exits(log, 2);
    CHECK(last.size() == 2 && last[0].find("0x00000000") != std::string::npos);
    CHECK(Exits("", 5).empty());
}

TEST(DiagnosticsArchiveTakesAnyPlainName) {
    std::vector<uint8_t> zip;
    std::wstring why;
    const std::vector<Item> items = {{"summary.txt", L"", Bytes("hello")}, {"logs/machine/overlay.log", L"", Bytes("x")},
                                     {"settings.ini", L"", Bytes("")}};
    CHECK(animelogon::package::WriteLooseToMemory(items, &zip, &why));
    // Stored, in the order given: summary.txt first, at offset 0.
    CHECK(zip.size() > 30 && U32(zip, 0) == 0x04034b50 && std::string(zip.begin() + 30, zip.begin() + 41) == "summary.txt");
    CHECK(std::string(zip.begin() + 41, zip.begin() + 46) == "hello");
    // A theme package's writer would refuse these names.
    CHECK(!animelogon::package::WriteToMemory(items, &zip, &why));

    const auto refused = [](const char *name) {
        std::vector<uint8_t> out;
        std::wstring w;
        return !animelogon::package::WriteLooseToMemory({{name, L"", Bytes("x")}}, &out, &w) && out.empty();
    };
    CHECK(refused("../x.txt"));
    CHECK(refused("/x.txt"));
    CHECK(refused("C:/x.txt"));
    CHECK(refused("logs\\x.txt"));
    CHECK(refused("logs/"));
    CHECK(!animelogon::package::WriteLooseToMemory({{"a.txt", L"", Bytes("1")}, {"A.TXT", L"", Bytes("2")}}, &zip, &why));
}
