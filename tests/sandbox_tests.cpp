// The sandbox's AppContainer profiles: which names say which process made them, and the sweep that
// deletes those whose maker no longer runs while keeping the rest.
#include "check.h"

#include <windows.h>
#include <userenv.h>

#include <string>

#include "animelogon/sandbox.h"

using animelogon::sandbox::MakerOf;
using animelogon::sandbox::SweepLeftovers;

namespace {

// A process id no process has now: an even number (Windows hands out multiples of four) not found.
DWORD UnusedProcessId() {
    for (DWORD pid = 0xFFFFFF00; pid > 0xFFFF0000; pid -= 4) {
        HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (p) {
            CloseHandle(p);
            continue;
        }
        if (GetLastError() == ERROR_INVALID_PARAMETER) return pid;
    }
    return 0;
}

// Whether a profile of this name is there: making it again says it already exists.
bool Exists(const std::wstring &name) {
    PSID sid = nullptr;
    const HRESULT made = CreateAppContainerProfile(name.c_str(), L"AnimeLogon test", L"AnimeLogon test", nullptr, 0, &sid);
    if (sid) FreeSid(sid);
    if (SUCCEEDED(made)) {
        DeleteAppContainerProfile(name.c_str());
        return false;
    }
    return made == HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS);
}

bool Make(const std::wstring &name) {
    PSID sid = nullptr;
    const HRESULT made = CreateAppContainerProfile(name.c_str(), L"AnimeLogon test", L"AnimeLogon test", nullptr, 0, &sid);
    if (sid) FreeSid(sid);
    return SUCCEEDED(made);
}

}  // namespace

TEST(SandboxProfileNamesSayWhichProcessMadeThem) {
    CHECK(MakerOf(L"AnimeLogon.Backend.1234.5") == 1234);
    CHECK(MakerOf(L"animelogon.frontend.8.1") == 8);
    CHECK(MakerOf(L"ANIMELOGON.Web.4294967295.12") == 4294967295u);
    // A kind made of several parts still ends in the process id and the serial.
    CHECK(MakerOf(L"AnimeLogon.Sandbox.Test.40.2") == 40);
    // Not AnimeLogon's, or not its form: never anybody's to sweep.
    CHECK(MakerOf(L"Microsoft.Backend.1234.5") == 0);
    CHECK(MakerOf(L"AnimeLogonX.Backend.1234.5") == 0);
    CHECK(MakerOf(L"AnimeLogon.1234.5") == 0);
    CHECK(MakerOf(L"AnimeLogon..1234.5") == 0);
    CHECK(MakerOf(L"AnimeLogon.Backend.1234") == 0);
    CHECK(MakerOf(L"AnimeLogon.Backend.12a4.5") == 0);
    CHECK(MakerOf(L"AnimeLogon.Backend.1234.") == 0);
    CHECK(MakerOf(L"AnimeLogon.Backend.0.5") == 0);
    CHECK(MakerOf(L"AnimeLogon.Backend.4294967296.5") == 0);
    CHECK(MakerOf(L"AnimeLogon.Backend.99999999999.5") == 0);
    CHECK(MakerOf(L"") == 0);
}

TEST(SandboxSweepDeletesOnlyProfilesWhoseMakerHasGone) {
    const DWORD gone = UnusedProcessId();
    CHECK(gone != 0);
    const std::wstring left = L"AnimeLogon.SweepTest." + std::to_wstring(gone) + L".1";
    const std::wstring mine = L"AnimeLogon.SweepTest." + std::to_wstring(GetCurrentProcessId()) + L".1";
    const std::wstring others = L"AnimeLogonSweepTest.Other." + std::to_wstring(gone) + L".1";
    CHECK(Make(left));
    CHECK(Make(mine));
    CHECK(Make(others));
    CHECK(SweepLeftovers() >= 1);
    CHECK(!Exists(left));
    CHECK(Exists(mine));
    CHECK(Exists(others));
    DeleteAppContainerProfile(mine.c_str());
    DeleteAppContainerProfile(others.c_str());
}
