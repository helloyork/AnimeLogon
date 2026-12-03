// The settings app's check for a newer version (app/src/updates.h): versions, the two release APIs'
// answers and the links made from them. With ANIMELOGON_NETWORK_TESTS=1 it also asks GitHub and
// GitCode for real, as an older and as the current version.
#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <string>

#include "animelogon/log.h"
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

    CHECK(updates::DownloadLink(updates::kGitHub, L"1.1.0") ==
          L"https://github.com/helloyork/AnimeLogon/releases/download/v1.1.0/AnimeLogon-1.1.0-setup.exe");
    CHECK(updates::PageLink(updates::kGitHub, L"1.1.0") == L"https://github.com/helloyork/AnimeLogon/releases/tag/v1.1.0");
    CHECK(updates::DownloadLink(updates::kGitCode, L"1.1.0") ==
          L"https://gitcode.com/nominaawa/AnimeLogon/releases/download/v1.1.0/AnimeLogon-1.1.0-setup.exe");
    CHECK(updates::PageLink(updates::kGitCode, L"1.1.0") == L"https://gitcode.com/nominaawa/AnimeLogon/releases/v1.1.0");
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
    const std::wstring log = std::wstring(temp) + L"animelogon-updates-test.log";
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
