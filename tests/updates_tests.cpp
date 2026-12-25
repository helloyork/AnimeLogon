// The settings app's check for a newer version (app/src/updates.h): versions, the two release APIs'
// answers and the links made from them. With ANIMELOGON_NETWORK_TESTS=1 it also asks GitHub and
// GitCode for real, as an older and as the current version.
#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <string>

#include "animelogon/log.h"
#include "animelogon/text.h"
#include "check.h"
#include "updates.h"

TEST(UpdatesCompareReleasedVersionsWithTheProgramsOwn) {
    std::array<int, 3> v{};
    CHECK(updates::ParseVersion(L"v1.2.3", false, &v) && v[0] == 1 && v[1] == 2 && v[2] == 3);
    CHECK(updates::ParseVersion(L"1.10.0", false, &v) && v[1] == 10);
    CHECK(!updates::ParseVersion(L"v1.2", false, &v));
    CHECK(!updates::ParseVersion(L"v1.2.3-beta1", false, &v));  // a pre-release is not offered
    CHECK(updates::ParseVersion(L"1.2.3-rehearsal", true, &v) && v[2] == 3);
    CHECK(!updates::ParseVersion(L"alc-v0.1.0", false, &v));
    CHECK(updates::Newer(L"v1.1.0", L"1.0.0"));
    CHECK(updates::Newer(L"v1.10.0", L"1.9.9"));
    CHECK(!updates::Newer(L"v1.1.0", L"1.1.0"));
    CHECK(!updates::Newer(L"v1.1.0", L"1.1.0-rehearsal"));  // a build of the same version is not older
    CHECK(!updates::Newer(L"v1.0.0", L"1.1.0"));
    CHECK(!updates::Newer(L"v1.2.0-beta1", L"1.1.0"));
}

TEST(UpdatesReadGitHubsAndGitCodesLatestRelease) {
    // GitHub's answer, cut down to what is read.
    updates::Release r;
    CHECK(updates::ReadRelease(LR"({"tag_name": "v1.1.0", "prerelease": false, "draft": false,
        "assets": [{"name": "AnimeLogon-1.1.0-symbols.zip"}, {"name": "AnimeLogon-1.1.0-setup.exe"}]})", &r));
    CHECK(r.version == L"1.1.0" && r.setup);
    // GitCode's: its source archives listed among the files, and no draft member.
    CHECK(updates::ReadRelease(LR"({"tag_name": "v1.0.0", "prerelease": false, "assets": [
        {"name": "v1.0.0.zip", "type": "source"}, {"name": "AnimeLogon-1.0.0-setup.exe", "type": "attach"}]})", &r));
    CHECK(r.version == L"1.0.0" && r.setup);
    // The mirror before its copy of the setup program has arrived.
    CHECK(updates::ReadRelease(LR"({"tag_name": "v1.1.0", "assets": [{"name": "v1.1.0.zip"}]})", &r) && !r.setup);
    CHECK(!updates::ReadRelease(LR"({"tag_name": "v1.2.0", "prerelease": true, "assets": []})", &r));
    CHECK(!updates::ReadRelease(LR"({"tag_name": "alc-v0.2.0", "assets": []})", &r));
    CHECK(!updates::ReadRelease(LR"({"message": "Not Found"})", &r));
    CHECK(!updates::ReadRelease(L"<html>", &r));
    // Its SHA256SUMS.txt, which is read before GitCode's API is asked, as the release workflow writes it.
    CHECK(updates::ReadSums(L"9042179875c5a9e9  AnimeLogon-1.3.0-setup.exe\r\n3264196cd0d61b7d  AnimeLogon-1.3.0-symbols.zip\r\n", &r));
    CHECK(r.version == L"1.3.0" && r.setup);
    CHECK(updates::ReadSums(L"aa  AnimeLogon-1.4.0-symbols.zip\nbb *AnimeLogon-1.4.0-setup.exe", &r) && r.version == L"1.4.0");
    CHECK(!updates::ReadSums(L"aa  AnimeLogon-1.4.0-symbols.zip\n", &r));
    CHECK(!updates::ReadSums(L"aa  AnimeLogon-1.4.0-beta1-setup.exe\n", &r));
    CHECK(!updates::ReadSums(L"aa  alc-x64.exe\nAnimeLogon--setup.exe\n-setup.exe\n", &r));
    CHECK(!updates::ReadSums(L"<!DOCTYPE html>\n<html lang=\"zh\">", &r) && !updates::ReadSums(L"", &r));

    // The mirror counts when it has GitHub's release or an older one, and not when it is ahead.
    CHECK(updates::MirrorCounts(L"1.5.0", L"1.5.0") && updates::MirrorCounts(L"1.5.0", L"1.4.0"));
    CHECK(!updates::MirrorCounts(L"1.5.0", L"1.5.1") && !updates::MirrorCounts(L"1.5.0", L"9.0.0"));

    CHECK(updates::DownloadLink(updates::kGitHub, L"1.1.0") ==
          L"https://github.com/helloyork/AnimeLogon/releases/download/v1.1.0/AnimeLogon-1.1.0-setup.exe");
    CHECK(updates::PageLink(updates::kGitHub, L"1.1.0") == L"https://github.com/helloyork/AnimeLogon/releases/tag/v1.1.0");
    CHECK(updates::DownloadLink(updates::kGitCode, L"1.1.0") ==
          L"https://gitcode.com/nominaawa/AnimeLogon/releases/download/v1.1.0/AnimeLogon-1.1.0-setup.exe");
    CHECK(updates::PageLink(updates::kGitCode, L"1.1.0") == L"https://gitcode.com/nominaawa/AnimeLogon/releases/v1.1.0");
}

TEST(DiscoverOpensOnlyPagesOfSteamsStore) {
    CHECK(updates::IsStoreLink(L"https://store.steampowered.com/app/480/Spacewar/"));
    CHECK(updates::IsStoreLink(L"https://store.steampowered.com/app/480"));
    CHECK(updates::IsStoreLink(L"https://store.steampowered.com/app/480/?l=schinese&utm_source=x#top"));
    CHECK(updates::IsStoreLink(L"HTTPS://Store.SteamPowered.com/app/480/"));
    CHECK(updates::IsStoreLink(L"https://store.steampowered.com"));
    CHECK(updates::IsStoreLink(L"https://store.steampowered.com?l=english"));
    CHECK(!updates::IsStoreLink(L""));
    CHECK(!updates::IsStoreLink(L"http://store.steampowered.com/app/480/"));       // not https
    CHECK(!updates::IsStoreLink(L"https://store.steampowered.com.evil.com/app/"));  // another host
    CHECK(!updates::IsStoreLink(L"https://store.steampowered.com@evil.com/"));      // an account at another host
    CHECK(!updates::IsStoreLink(L"https://user@store.steampowered.com/app/480/"));
    CHECK(!updates::IsStoreLink(L"https://store.steampowered.com:8443/app/480/"));  // a port
    CHECK(!updates::IsStoreLink(L"https://steampowered.com/app/480/"));
    CHECK(!updates::IsStoreLink(L"https://evilstore.steampowered.com/app/480/"));
    CHECK(!updates::IsStoreLink(L"https://steamcommunity.com/app/480/"));
    CHECK(!updates::IsStoreLink(L"steam://store/480"));
    CHECK(!updates::IsStoreLink(L"https://store.steampowered.com/app/480/ x"));     // a space
    CHECK(!updates::IsStoreLink(L"https://store.steampowered.com/app/\"480"));
    CHECK(!updates::IsStoreLink(L"https://store.steampowered.com\\@evil.com/"));
    CHECK(!updates::IsStoreLink(L"https://store.steampowered.com/app/\x00e9"));     // not ASCII
    CHECK(!updates::IsStoreLink(L"https://store.steampowered.com/" + std::wstring(2100, L'a')));
}

TEST(DiscoverOpensOnlyHttpsPagesOfAPlainHost) {
    CHECK(updates::IsDiscoverLink(L"https://store.steampowered.com/app/480/Spacewar/"));
    CHECK(updates::IsDiscoverLink(L"https://www.bilibili.com/video/BV1xx411c7mD?p=2#t=10"));
    CHECK(updates::IsDiscoverLink(L"https://animelogon.com"));
    CHECK(updates::IsDiscoverLink(L"HTTPS://Example.COM:8443/x"));
    CHECK(!updates::IsDiscoverLink(L""));
    CHECK(!updates::IsDiscoverLink(L"https://"));
    CHECK(!updates::IsDiscoverLink(L"http://example.com/"));                 // not https
    CHECK(!updates::IsDiscoverLink(L"file:///C:/Windows/System32/calc.exe"));
    CHECK(!updates::IsDiscoverLink(L"ms-settings:display"));
    CHECK(!updates::IsDiscoverLink(L"steam://store/480"));
    CHECK(!updates::IsDiscoverLink(L"https://store.steampowered.com@evil.com/"));  // an account at another host
    CHECK(!updates::IsDiscoverLink(L"https://user:pass@example.com/"));
    CHECK(!updates::IsDiscoverLink(L"https://localhost/"));                  // no dot: not a public name
    CHECK(!updates::IsDiscoverLink(L"https://.example.com/"));
    CHECK(!updates::IsDiscoverLink(L"https://example.com-/"));
    CHECK(!updates::IsDiscoverLink(L"https://example.com:/"));
    CHECK(!updates::IsDiscoverLink(L"https://example.com:443443/"));
    CHECK(!updates::IsDiscoverLink(L"https://example.com:8a/"));
    CHECK(!updates::IsDiscoverLink(L"https://[::1]/"));
    CHECK(!updates::IsDiscoverLink(L"https://example.com/a b"));             // a space
    CHECK(!updates::IsDiscoverLink(L"https://example.com/\"x"));
    CHECK(!updates::IsDiscoverLink(L"https://example.com\\@evil.com/"));
    CHECK(!updates::IsDiscoverLink(L"https://ex\x00e4mple.com/"));          // not ASCII
    CHECK(!updates::IsDiscoverLink(L"https://example.com/" + std::wstring(2100, L'a')));
}

TEST(DiscoverReadsALineAndALinkFromDiscoverJson) {
    updates::DiscoverContent c;
    const auto line = [&c](const wchar_t *tag) {
        for (const auto &[t, l] : c.text)
            if (t == tag) return l;
        return std::wstring(L"(none)");
    };
    CHECK(updates::ReadDiscover(LR"({"format": 1,
        "text": {"zh-Hans": "壁纸分享由 Steam 提供", "en": "Wallpaper sharing is provided by Steam"},
        "link": "https://store.steampowered.com/app/480/Spacewar/",
        "button": {"zh-Hans": "打开 Steam 商店页面", "en": "Open the Steam store page"}})", &c));
    CHECK(c.text.size() == 2 && line(L"zh-Hans") == L"壁纸分享由 Steam 提供" && line(L"en") == L"Wallpaper sharing is provided by Steam");
    CHECK(c.link == L"https://store.steampowered.com/app/480/Spacewar/" && c.button.size() == 2);
    // One string for every language, under the tag "".
    CHECK(updates::ReadDiscover(LR"({"format": 1, "text": "AnimeLogon 2.0", "link": "https://example.com/", "button": "Read"})", &c));
    CHECK(c.text.size() == 1 && line(L"") == L"AnimeLogon 2.0" && c.button.size() == 1 && c.button[0].second == L"Read");
    // A line, no button.
    CHECK(updates::ReadDiscover(LR"({"format": 1, "text": {"en": "Soon"}})", &c) && line(L"en") == L"Soon" && c.link.empty());
    // A button's label without a link it may open is dropped with it.
    CHECK(updates::ReadDiscover(LR"({"format": 1, "text": "x", "link": "http://example.com/", "button": "Open"})", &c));
    CHECK(c.link.empty() && c.button.empty() && line(L"") == L"x");
    // One line: breaks and runs of spaces become one space, the ends are trimmed; empty lines are none.
    CHECK(updates::ReadDiscover(L"{\"format\": 1, \"text\": {\"en\": \"  a\\n\\tb  \\u2028 c \", \"ja\": \" \\n \"}}", &c));
    CHECK(c.text.size() == 1 && line(L"en") == L"a b c");
    // Cut at the longest a line may be, never inside a pair.
    std::wstring longText = L"{\"format\": 1, \"text\": {\"en\": \"" + std::wstring(updates::kMostDiscoverLine - 1, L'a') + L"\U0001F600\"}}";
    CHECK(updates::ReadDiscover(longText, &c) && line(L"en") == std::wstring(updates::kMostDiscoverLine - 1, L'a'));
    // Members not as described are left out; the rest is read.
    CHECK(updates::ReadDiscover(LR"({"format": 1, "text": {"en": 5, "zh Hans": "x", "ja": "ok"}, "link": 7})", &c));
    CHECK(c.text.size() == 1 && line(L"ja") == L"ok" && c.link.empty());
    CHECK(updates::ReadDiscover(L"\xFEFF{\"format\": 1, \"text\": \"x\"}", &c) && line(L"") == L"x");
    // As the repository has it with nothing to say, and a later format: read, and nothing shown.
    CHECK(updates::ReadDiscover(LR"({"format": 1})", &c) && c.text.empty() && c.link.empty());
    CHECK(updates::ReadDiscover(LR"({"format": 2, "text": "x", "link": "https://example.com/"})", &c) && c.text.empty() && c.link.empty());
    // Not a discover.json: the next place is asked.
    CHECK(!updates::ReadDiscover(LR"({"text": "x"})", &c));
    CHECK(!updates::ReadDiscover(LR"({"format": "1", "text": "x"})", &c));
    CHECK(!updates::ReadDiscover(LR"({"format": 0})", &c));
    CHECK(!updates::ReadDiscover(L"[]", &c));
    CHECK(!updates::ReadDiscover(L"<html><body>Sign in</body></html>", &c));
    CHECK(!updates::ReadDiscover(L"", &c));
    CHECK(std::wstring(updates::kDiscoverUrls[0]) == L"https://raw.githubusercontent.com/helloyork/AnimeLogon/master/discover.json");
    CHECK(std::wstring(updates::kDiscoverUrls[1]) == L"https://raw.gitcode.com/nominaawa/AnimeLogon/raw/main/discover.json");
    CHECK(std::wstring(updates::kDiscoverUrls[2]) ==
          L"https://api.gitcode.com/api/v5/repos/nominaawa/AnimeLogon/contents/discover.json?ref=main");
}

TEST(DiscoverReadsTheTitleBarsNotice) {
    updates::DiscoverContent c;
    const updates::DiscoverContent::Notice &n = c.notice;
    CHECK(updates::ReadDiscover(LR"({"format": 1, "titleBar": {"text": {"en": "Get it", "ja": "J"}, "link": "https://example.com/a"}})", &c));
    CHECK(n.link == L"https://example.com/a" && n.text.size() == 2 && n.id.empty() && c.link.empty());
    CHECK(n.closeDays == 1 && !n.withUpdate && !n.primary && !n.from && !n.until);
    CHECK(updates::ReadDiscover(LR"({"format": 1, "titleBar": {"text": "Get it", "link": "https://example.com/", "id": "sale",
        "closeDays": 7, "withUpdate": true, "primary": true, "from": "2027-03-01T17:00Z", "until": "2027-03-08T17:00Z"}})", &c));
    CHECK(n.id == L"sale" && n.closeDays == 7 && n.withUpdate && n.primary && n.from && n.until);
    CHECK(*n.until - *n.from == 7ull * 24 * 60 * 60 * 10000000);
    // Written but empty, as the repository has them, is as if left out.
    CHECK(updates::ReadDiscover(LR"({"format": 1, "titleBar": {"text": "x", "link": "https://example.com/", "from": "", "until": ""}})", &c));
    CHECK(!n.link.empty() && !n.from && !n.until);
    // Days as no number of days: kept within what there can be.
    CHECK(updates::ReadDiscover(LR"({"format": 1, "titleBar": {"text": "x", "link": "https://example.com/", "closeDays": -3}})", &c) && n.closeDays == 0);
    CHECK(updates::ReadDiscover(LR"({"format": 1, "titleBar": {"text": "x", "link": "https://example.com/", "closeDays": 1e300}})", &c));
    CHECK(n.closeDays == updates::kMostCloseDays);
    // No link, one it may not open, no label, a moment that is none, and a later format: no notice.
    for (const wchar_t *none : {LR"({"format": 1})", LR"({"format": 1, "titleBar": "x"})", LR"({"format": 1, "titleBar": {"text": "x", "link": ""}})",
                                LR"({"format": 1, "titleBar": {"text": "x", "link": "http://example.com/"}})",
                                LR"({"format": 1, "titleBar": {"text": {}, "link": "https://example.com/"}})",
                                LR"({"format": 1, "titleBar": {"text": "x", "link": "https://example.com/", "from": "March"}})",
                                LR"({"format": 1, "titleBar": {"text": "x", "link": "https://example.com/", "until": "2027-02-30"}})",
                                LR"({"format": 2, "titleBar": {"text": "x", "link": "https://example.com/"}})"})
        CHECK(updates::ReadDiscover(none, &c) && n.link.empty());
}

TEST(TheNoticesMomentsAreReadInUtcOrAsDaysHere) {
    constexpr ULONGLONG kHour = 60ull * 60 * 10000000;
    SYSTEMTIME st{};
    st.wYear = 2027, st.wMonth = 3, st.wDay = 1, st.wHour = 17;
    FILETIME ft;
    SystemTimeToFileTime(&st, &ft);
    const ULONGLONG five = (ULONGLONG)ft.dwHighDateTime << 32 | ft.dwLowDateTime;
    CHECK(updates::ReadMoment(L"2027-03-01T17:00Z", false) == five && updates::ReadMoment(L"2027-03-01T17:00Z", true) == five);
    CHECK(updates::ReadMoment(L"2027-03-01T18:30Z", false) == five + kHour * 3 / 2);
    // A day: from its midnight here to the next, which is 23 to 25 hours later.
    const auto begins = updates::ReadMoment(L"2027-12-31", false), ends = updates::ReadMoment(L"2027-12-31", true);
    CHECK(begins && ends && *ends - *begins >= 23 * kHour && *ends - *begins <= 25 * kHour);
    CHECK(ends == updates::ReadMoment(L"2028-01-01", false));
    for (const wchar_t *none : {L"", L"2027-13-01", L"2027-02-29", L"2027-3-1", L"2027-03-01T17:00", L"2027-03-01T25:00Z", L"2027-03-01 17:00Z", L"2027/03/01"})
        CHECK(!updates::ReadMoment(none, false));
}

TEST(TheNoticeShowsWhenItSays) {
    using updates::Outcome;
    updates::DiscoverContent::Notice n;
    const auto shows = [&n](Outcome outcome, ULONGLONG now = 100, LONGLONG today = 50, std::optional<updates::Closed> closed = {}) {
        return updates::ShowsNotice(n, true, outcome, now, today, closed);
    };
    CHECK(!shows(Outcome::Current));  // nothing to say
    n.link = L"https://example.com/", n.id = L"steam";
    CHECK(shows(Outcome::Current) && shows(Outcome::Failed));
    CHECK(!shows(Outcome::Newer) && !shows(Outcome::Checking));  // the newer version goes first, and may yet be found
    CHECK(!updates::ShowsNotice(n, false, Outcome::Current, 100, 50, {}));
    n.withUpdate = true;
    CHECK(shows(Outcome::Newer) && shows(Outcome::Checking));
    // From its beginning to just before its end.
    n.from = 100, n.until = 200;
    CHECK(!shows(Outcome::Current, 99) && shows(Outcome::Current, 100) && shows(Outcome::Current, 199) && !shows(Outcome::Current, 200));
    n.from.reset(), n.until.reset();
    // Closed on day 50: back the next day, or after as many days as it says; another notice shows at once.
    const updates::Closed closed{L"steam", 50};
    CHECK(!shows(Outcome::Current, 100, 50, closed) && shows(Outcome::Current, 100, 51, closed));
    CHECK(shows(Outcome::Current, 100, 49, closed));  // the clock was set back
    n.closeDays = 7;
    CHECK(!shows(Outcome::Current, 100, 56, closed) && shows(Outcome::Current, 100, 57, closed));
    CHECK(shows(Outcome::Current, 100, 50, updates::Closed{L"other", 50}));
    n.closeDays = 0;  // one that cannot be closed shows to those who could close it before
    CHECK(shows(Outcome::Current, 100, 50, closed));
    // Days follow each other over a year's end.
    SYSTEMTIME day{};
    day.wYear = 2026, day.wMonth = 12, day.wDay = 31, day.wHour = 23;
    const LONGLONG last = updates::LocalDay(day);
    day.wYear = 2027, day.wMonth = 1, day.wDay = 1, day.wHour = 0;
    CHECK(updates::LocalDay(day) == last + 1);
}

TEST(DiscoverReadsGitCodesCopyOutOfItsContentsApi) {
    // As GitCode answers, trimmed: {"format": 1, "text": "壁"} in base64, here with a line break in it.
    std::string file;
    CHECK(updates::FromGitCodeContents(LR"({"type": "file", "encoding": "base64", "size": 31, "name": "discover.json",
        "content": "eyJmb3JtYXQiOiAxLCAidGV4\ndCI6ICLlo4EifQ==", "sha": "95de6cb4"})",
                                       &file));
    CHECK(file == "{\"format\": 1, \"text\": \"\xE5\xA3\x81\"}");
    updates::DiscoverContent c;
    CHECK(updates::ReadDiscover(animelogon::FromUtf8(file), &c) && c.text.size() == 1 && c.text[0].second == L"\u58C1");
    // Not the file: a folder, another encoding, nothing in it, or what GitCode says when there is none.
    CHECK(!updates::FromGitCodeContents(LR"([{"type": "file", "encoding": "base64", "content": "e30="}])", &file));
    CHECK(!updates::FromGitCodeContents(LR"({"type": "dir", "encoding": "base64", "content": "e30="})", &file));
    CHECK(!updates::FromGitCodeContents(LR"({"type": "file", "encoding": "utf-8", "content": "{}"})", &file));
    CHECK(!updates::FromGitCodeContents(LR"({"type": "file", "encoding": "base64", "content": ""})", &file));
    CHECK(!updates::FromGitCodeContents(LR"({"message": "404 File Not Found"})", &file));
    CHECK(!updates::FromGitCodeContents(L"<html></html>", &file));
}

namespace {

// Runs one reading of discover.json to its answer (from `file` when one is named, otherwise from the
// network), through a message-only window as the settings window gets the answer.
updates::DiscoverAnswer Discover(bool mirrorFirst, const std::wstring &file) {
    constexpr UINT kDone = WM_APP + 2;
    HWND window = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
    updates::DiscoverAnswer answer;
    {
        updates::DiscoverCheck check(L"0.0.1", mirrorFirst, file, window, kDone);
        const ULONGLONG until = GetTickCount64() + 30000;
        MSG msg;
        while (GetTickCount64() < until) {
            if (PeekMessageW(&msg, window, kDone, kDone, PM_REMOVE)) break;
            Sleep(10);
        }
        answer = check.answer();
    }
    DestroyWindow(window);
    return answer;
}

// Reads discover.json from `text`, written to a file of its own.
updates::DiscoverAnswer DiscoverFrom(const std::string &text) {
    wchar_t temp[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, temp);
    const std::wstring file = std::wstring(temp) + L"animelogon-discover-test-" + std::to_wstring(GetCurrentProcessId()) + L".json";
    HANDLE h = CreateFileW(file.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    DWORD wrote = 0;
    WriteFile(h, text.data(), (DWORD)text.size(), &wrote, nullptr);
    CloseHandle(h);
    const updates::DiscoverAnswer answer = Discover(false, file);
    DeleteFileW(file.c_str());
    return answer;
}

}  // namespace

TEST(DiscoverReadsAFileInsteadWhenOneIsNamed) {
    updates::DiscoverAnswer a = DiscoverFrom(R"({"format": 1, "text": "x", "link": "https://store.steampowered.com/app/480/"})");
    CHECK(a.done && a.host == L"file" && a.content.link == L"https://store.steampowered.com/app/480/" && a.content.text.size() == 1);
    a = DiscoverFrom(R"({"format": 1})");
    CHECK(a.done && a.host == L"file" && a.content.text.empty() && a.content.link.empty());
    // Larger than discover.json can be: not read.
    a = DiscoverFrom(R"({"format": 1, "link": "https://store.steampowered.com/app/480/", "pad": ")" + std::string(17000, 'x') + "\"}");
    CHECK(a.done && a.host.empty() && a.content.link.empty());
}

namespace {

// Runs one check to its answer, through a message-only window as the settings window gets it.
updates::Answer Ask(const wchar_t *own, bool mirrorFirst) {
    constexpr UINT kDone = WM_APP + 1;
    HWND window = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
    updates::Answer answer;
    {
        updates::Check check(own, mirrorFirst, window, kDone);
        const ULONGLONG until = GetTickCount64() + 60000;
        MSG msg;
        while (GetTickCount64() < until) {
            if (PeekMessageW(&msg, window, kDone, kDone, PM_REMOVE)) break;
            Sleep(50);
        }
        answer = check.answer();
    }
    DestroyWindow(window);
    return answer;
}

}  // namespace

TEST(UpdatesAskGitHubAndGitCodeForReal) {
    const char *network = std::getenv("ANIMELOGON_NETWORK_TESTS");
    if (!network || std::string(network) != "1") return;
    // What the checks log goes to a file of this run's, which a failure points to.
    wchar_t temp[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, temp);
    const std::wstring log = std::wstring(temp) + L"animelogon-updates-test-" + std::to_wstring(GetCurrentProcessId()) + L".log";
    animelogon::log::Open(log);
    std::printf("      log: %ls\n", log.c_str());
    // An old version: offered the latest, from the mirror first in Chinese, from GitHub first otherwise.
    const updates::Answer mirror = Ask(L"0.0.1", true);
    CHECK(mirror.outcome == updates::Outcome::Newer && !mirror.version.empty() && !mirror.download.empty());
    std::printf("      mirror first: %ls from %ls, %ls\n", mirror.version.c_str(), mirror.host.c_str(), mirror.download.c_str());
    const updates::Answer github = Ask(L"0.0.1", false);
    CHECK(github.outcome == updates::Outcome::Newer && !github.download.empty());
    std::printf("      GitHub first: %ls from %ls, %ls\n", github.version.c_str(), github.host.c_str(), github.download.c_str());
    // The latest itself: nothing to offer.
    const updates::Answer current = Ask(mirror.version.c_str(), true);
    CHECK(current.outcome == updates::Outcome::Current && current.download.empty());
    // Stopped at once: destroying a check still asking does not wait for the network.
    const ULONGLONG start = GetTickCount64();
    { updates::Check stopped(L"0.0.1", true, nullptr, 0); }
    CHECK(GetTickCount64() - start < 3000);
}

// discover.json as a version without Steam reads it, from GitCode's copy first (as in Chinese) and
// from GitHub first. GitCode's copy is checked to be there; GitHub's master has it only once develop
// has been merged there, and until then the reading goes on to GitCode.
TEST(DiscoverReadsGitHubAndGitCodeForReal) {
    const char *network = std::getenv("ANIMELOGON_NETWORK_TESTS");
    if (!network || std::string(network) != "1") return;
    for (const bool mirrorFirst : {true, false}) {
        const updates::DiscoverAnswer a = Discover(mirrorFirst, L"");
        CHECK(a.done && (mirrorFirst ? a.host == L"gitcode.com" : !a.host.empty()));
        std::printf("      %s first: from %ls, %zu line(s), %ls\n", mirrorFirst ? "mirror" : "GitHub", a.host.c_str(),
                    a.content.text.size(), a.content.link.empty() ? L"no link" : a.content.link.c_str());
    }
}
