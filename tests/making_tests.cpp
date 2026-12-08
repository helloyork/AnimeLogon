// Making a process without waiting for it (making.h), and a sandboxed child, a plugin's engine and their
// parents while Windows takes its time over one.
#include "check.h"

#include <windows.h>
#include <d3d11.h>
#include <tlhelp32.h>
#include <wrl/client.h>

#include <atomic>
#include <filesystem>
#include <memory>
#include <string>

#include "animelogon/making.h"
#include "animelogon/pluginhost.h"
#include "animelogon/sandbox.h"
#include "animelogon/text.h"
#include "heldfile.h"

using Microsoft::WRL::ComPtr;
using namespace animelogon;

namespace {

// A copy of the stand-in engine under a name of its own, so that its processes can be told from any
// other test's, gone with the object.
struct Copy {
    std::wstring dir, name, path;
    Copy() {
        wchar_t temp[MAX_PATH]{};
        GetTempPathW(MAX_PATH, temp);
        static int serial = 0;
        name = Format(L"al-held-%lu-%d.exe", GetCurrentProcessId(), ++serial);
        dir = std::wstring(temp) + name + L".d";
        path = dir + L"\\" + name;
        std::filesystem::create_directories(dir);
        CopyFileW(ANIMELOGON_FAKE_ENGINE, path.c_str(), FALSE);
    }
    ~Copy() {
        std::error_code ignored;
        for (int i = 0; i < 50 && std::filesystem::exists(dir, ignored); ++i, Sleep(50)) std::filesystem::remove_all(dir, ignored);
    }
    int Processes() const {
        int n = 0;
        const HANDLE all = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        PROCESSENTRY32W e{};
        e.dwSize = sizeof(e);
        for (BOOL more = Process32FirstW(all, &e); more; more = Process32NextW(all, &e)) n += name == e.szExeFile;
        CloseHandle(all);
        return n;
    }
    // Whether none is left within `ms`.
    bool Gone(DWORD ms) const {
        for (const ULONGLONG until = GetTickCount64() + ms; GetTickCount64() < until; Sleep(20))
            if (!Processes()) return true;
        return !Processes();
    }
};

ComPtr<ID3D11Device> Device() {
    ComPtr<ID3D11Device> device;
    D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &device,
                      nullptr, nullptr);
    return device;
}

plugin::Launch Engine(const Copy &copy) {
    plugin::Launch l;
    l.exe = copy.path;
    l.package = copy.dir;
    l.width = 64;
    l.height = 32;
    l.extra = L"--behave frames";
    l.aside = true;
    return l;
}

bool Suspended(const std::wstring &program, PROCESS_INFORMATION *made) {
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    return CreateProcessW(program.c_str(), nullptr, nullptr, nullptr, FALSE, CREATE_SUSPENDED | CREATE_NO_WINDOW, nullptr, nullptr, &si, made) !=
           FALSE;
}

}  // namespace

TEST(MakingAProcessAsideDoesNotWaitForIt) {
    const Copy copy;
    HANDLE go = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    std::atomic<DWORD> madeOn{0};
    auto make = [&](PROCESS_INFORMATION *made) {
        madeOn = GetCurrentThreadId();
        WaitForSingleObject(go, 10000);
        return Suspended(copy.path, made);
    };
    {
        Making m;
        CHECK(!m.Pending());
        m.Begin(make, true);
        CHECK(m.Pending() && !copy.Processes());
        SetEvent(go);
        PROCESS_INFORMATION made{};
        DWORD error = 99;
        CHECK(m.Take(&made, &error) && made.hProcess && made.hThread && !m.Pending());
        CHECK(madeOn != GetCurrentThreadId());
        // Handed over once, and from then on the taker's: it does not go with the Making.
        PROCESS_INFORMATION again{};
        CHECK(!m.Take(&again, &error));
        m.End();
        CHECK(WaitForSingleObject(made.hProcess, 0) == WAIT_TIMEOUT);
        TerminateProcess(made.hProcess, 0);
        CloseHandle(made.hProcess);
        CloseHandle(made.hThread);
    }
    CHECK(copy.Gone(5000));
    // One nobody takes is ended.
    {
        Making m;
        m.Begin(make, true);
    }
    CHECK(copy.Gone(5000));
    // Not aside: made by the time Begin returns, on this thread.
    {
        Making m;
        m.Begin(make, false);
        CHECK(!m.Pending() && madeOn == GetCurrentThreadId() && copy.Processes() == 1);
    }
    CHECK(copy.Gone(5000));
    // One that cannot be made says why.
    {
        Making m;
        m.Begin([](PROCESS_INFORMATION *made) { return Suspended(L"C:\\no such program.exe", made); }, true);
        PROCESS_INFORMATION made{};
        DWORD error = 0;
        CHECK(!m.Take(&made, &error) && error == ERROR_FILE_NOT_FOUND);
    }
    CloseHandle(go);
}

// The lock screen's plugin while Windows holds its program: the screen goes on, and the engine runs
// once it is there.
TEST(PluginEngineMadeAsideArrivesWhenWindowsLetsItGo) {
    const ComPtr<ID3D11Device> device = Device();
    const Copy copy;
    HeldFile held(copy.path);
    CHECK(device && held.held());
    plugin::Engine e;
    std::wstring why;
    const ULONGLONG before = GetTickCount64();
    CHECK(e.Start(device.Get(), Engine(copy), &why));
    CHECK(GetTickCount64() - before < 2000);
    CHECK(held.Wanted(5000));
    CHECK(e.Started() && e.Arrive(&why) == plugin::Engine::Arrival::Waiting);
    // Nothing of it is there, and nothing of it has failed.
    CHECK(!e.pid() && !e.Exited() && e.state() != pluginipc::kFailed && !e.Poll() && !e.Back());
    e.SetSoundLevel(0.5f);
    held.Release();
    plugin::Engine::Arrival arrival = plugin::Engine::Arrival::Waiting;
    for (int i = 0; i < 1000 && arrival == plugin::Engine::Arrival::Waiting; ++i, Sleep(10)) arrival = e.Arrive(&why);
    CHECK(arrival == plugin::Engine::Arrival::Here && e.pid() && why.empty());
    CHECK(e.Arrive(&why) == plugin::Engine::Arrival::Here);
    for (int i = 0; i < 1500 && e.taken() < 2; ++i, Sleep(10)) e.Poll();
    CHECK(e.taken() >= 2 && e.Back());
    e.Stop(2000);
    CHECK(!e.Started() && copy.Gone(5000));
}

// Woken or gone before its engine was made, the screen does not wait for it, and the engine never runs.
TEST(PluginEngineStoppedWhileItIsMadeNeverRuns) {
    const ComPtr<ID3D11Device> device = Device();
    const Copy copy;
    for (int way = 0; way < 3; ++way) {
        HeldFile held(copy.path);
        CHECK(device && held.held());
        auto e = std::make_unique<plugin::Engine>();
        std::wstring why;
        CHECK(e->Start(device.Get(), Engine(copy), &why));
        CHECK(held.Wanted(5000));
        const ULONGLONG before = GetTickCount64();
        if (way == 0) e->Stop(1000);
        if (way == 1) e->Kill();
        if (way == 2) e.reset();
        CHECK(GetTickCount64() - before < 900);
        CHECK(!e || (!e->Started() && e->Arrive(&why) == plugin::Engine::Arrival::Failed));
        held.Release();
        // The file can go only once the process made of it has.
        Sleep(200);
        CHECK(copy.Gone(5000));
    }
}

TEST(PluginEngineMadeAsideSaysWhyItCannotBe) {
    const ComPtr<ID3D11Device> device = Device();
    const Copy copy;
    plugin::Launch l = Engine(copy);
    l.exe = copy.dir + L"\\missing.exe";
    plugin::Engine e;
    std::wstring why;
    CHECK(device && e.Start(device.Get(), l, &why));
    plugin::Engine::Arrival arrival = plugin::Engine::Arrival::Waiting;
    for (int i = 0; i < 1000 && arrival == plugin::Engine::Arrival::Waiting; ++i, Sleep(10)) arrival = e.Arrive(&why);
    CHECK(arrival == plugin::Engine::Arrival::Failed && !e.Started());
    CHECK(why.find(L"missing.exe") != std::wstring::npos && why.find(L"(2)") != std::wstring::npos);
}

// A sandboxed child held by Windows does not hold the next one: the components' programs start while
// web.exe is still being made.
TEST(SandboxChildMadeAsideDoesNotHoldAnother) {
    const Copy slow, quick;
    SECURITY_ATTRIBUTES inheritable{sizeof(inheritable), nullptr, TRUE};
    HANDLE given = CreateEventW(&inheritable, TRUE, FALSE, nullptr);
    sandbox::Options o;
    o.inherit = {given};
    o.profile = L"AnimeLogon.SandboxTest";
    // Outside a container, so that the child may read its program where the test put it.
    o.container = false;
    HeldFile held(slow.path);
    CHECK(held.held());
    sandbox::Process first, second;
    std::wstring why;
    o.program = slow.path;
    o.aside = true;
    CHECK(first.Start(o, &why) && first.Arriving());
    CHECK(held.Wanted(5000));
    CHECK(first.Arrive(&why) == sandbox::Process::Arrival::Waiting && !first.Running() && !first.process());
    o.program = quick.path;
    o.aside = false;
    const ULONGLONG before = GetTickCount64();
    CHECK(second.Start(o, &why) && !second.Arriving() && second.process());
    CHECK(GetTickCount64() - before < 5000);
    second.End(2000);
    held.Release();
    sandbox::Process::Arrival arrival = sandbox::Process::Arrival::Waiting;
    for (int i = 0; i < 1000 && arrival == sandbox::Process::Arrival::Waiting; ++i, Sleep(10)) arrival = first.Arrive(&why);
    CHECK(arrival == sandbox::Process::Arrival::Here && first.process() && first.id() && !first.Arriving());
    // In its job, though nobody put it there once it was made.
    BOOL inJob = FALSE;
    CHECK(IsProcessInJob(first.process(), nullptr, &inJob) && inJob);
    first.End(2000);
    CHECK(slow.Gone(5000) && quick.Gone(5000));
    CloseHandle(given);
}

// While Windows starts, what makes containers may not answer yet: that is asked again until it does, and
// nothing else is.
TEST(SandboxAsksAgainOnlyWhileNobodyAnswers) {
    const HRESULT nobody = HRESULT_FROM_WIN32(EPT_S_NOT_REGISTERED);
    int calls = 0;
    const ULONGLONG later = GetTickCount64() + 20000;
    CHECK(sandbox::OnceAnswered([&] { return ++calls < 4 ? nobody : S_OK; }, later) == S_OK && calls == 4);
    calls = 0;
    CHECK(sandbox::OnceAnswered([&] { return ++calls, E_ACCESSDENIED; }, later) == E_ACCESSDENIED && calls == 1);
    // Long after Windows has started it is an answer like any other.
    calls = 0;
    CHECK(sandbox::OnceAnswered([&] { return ++calls, nobody; }, 0) == nobody && calls == 1);
    // And nobody goes on asking for a child that is no longer wanted.
    calls = 0;
    std::atomic<bool> unwanted{false};
    CHECK(sandbox::OnceAnswered([&] { unwanted = ++calls == 2; return nobody; }, later, &unwanted) == nobody && calls == 2);
    CHECK(GetTickCount64() < later);
}
