#include "animelogon/pluginhost.h"

#include <d3d11_1.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <new>
#include <system_error>
#include <thread>
#include <vector>

#include "animelogon/childjobs.h"
#include "animelogon/making.h"
#include "animelogon/text.h"

using Microsoft::WRL::ComPtr;

namespace animelogon::plugin {
namespace {

bool Fail(std::wstring *why, const std::wstring &s) {
    if (why) *why = s;
    return false;
}

// An inheritable copy of `h` with `access` (0: the same access), for the engine's command line.
HANDLE Inheritable(HANDLE h, DWORD access) {
    HANDLE copy = nullptr;
    if (!DuplicateHandle(GetCurrentProcess(), h, GetCurrentProcess(), &copy, access, TRUE, access ? 0 : DUPLICATE_SAME_ACCESS))
        return nullptr;
    return copy;
}

std::wstring Quoted(const std::wstring &s) { return L"\"" + s + L"\""; }

// What making the engine's process uses, kept until it is made: the attribute list points at the
// handles and the job beside it here.
struct Birth {
    std::wstring exe, line, package;
    std::vector<HANDLE> handles;  // the engine's inheritable copies, which this side then closes
    HANDLE job = nullptr;         // the engine's State's
    std::vector<BYTE> storage;
    LPPROC_THREAD_ATTRIBUTE_LIST list = nullptr;
    Making making;

    bool Make(PROCESS_INFORMATION *made) {
        STARTUPINFOEXW si{};
        si.StartupInfo.cb = sizeof(si);
        si.lpAttributeList = list;
        // No console: an engine built as a console program would otherwise open a window of its own
        // each time it starts, which in the settings app is every preview frame's engine.
        return CreateProcessW(exe.c_str(), line.data(), nullptr, nullptr, TRUE,
                              EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW | CREATE_SUSPENDED | CREATE_UNICODE_ENVIRONMENT, nullptr,
                              package.empty() ? nullptr : package.c_str(), &si.StartupInfo, made) != FALSE;
    }
    ~Birth() {
        making.End();  // first: it uses the rest
        if (list) DeleteProcThreadAttributeList(list);
        for (HANDLE h : handles)
            if (h) CloseHandle(h);
    }
};

}  // namespace

struct Engine::State {
    HANDLE commandMap = nullptr, statusMap = nullptr, backHandle = nullptr, frontHandle = nullptr, cover2Handle = nullptr, furnitureHandle = nullptr;
    HANDLE process = nullptr, job = nullptr;
    DWORD pid = 0;
    pluginipc::Command *command = nullptr;
    pluginipc::Status *status = nullptr;
    int width = 0, height = 0;
    bool received = false;
    LONG front = 0;  // what the newest frame's front holds (pluginipc.h Status::front), 0 when it was not taken
    unsigned taken = 0;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11Texture2D> back, frontTexture, cover2, backCopy, frontCopy, cover2Copy, furniture;
    ComPtr<IDXGIKeyedMutex> backMutex, frontMutex, cover2Mutex, furnitureMutex;
    // The same for the components under each layer.
    struct Under {
        HANDLE handle = nullptr;
        ComPtr<ID3D11Texture2D> texture;
        ComPtr<IDXGIKeyedMutex> mutex;
    } under[pluginipc::kLayerSlots];
    ComPtr<ID3D11ShaderResourceView> backView, frontView, cover2View;
    std::unique_ptr<Birth> birth;  // until the engine has arrived

    ~State() {
        birth.reset();
        if (command) InterlockedExchange(&command->stop, 1);
        if (process && WaitForSingleObject(process, 0) != WAIT_OBJECT_0) {
            TerminateProcess(process, pluginipc::kExitNotWoken);
            WaitForSingleObject(process, 1000);
        }
        if (job) {
            childjobs::Let(job);
            CloseHandle(job);
        }
        if (process) CloseHandle(process);
        if (command) UnmapViewOfFile(command);
        if (status) UnmapViewOfFile(status);
        for (HANDLE h : {commandMap, statusMap, backHandle, frontHandle, cover2Handle, furnitureHandle})
            if (h) CloseHandle(h);
        for (const Under &u : under)
            if (u.handle) CloseHandle(u.handle);
    }

    bool Texture(ComPtr<ID3D11Texture2D> &t, ComPtr<IDXGIKeyedMutex> &mutex, HANDLE *handle, ComPtr<ID3D11Texture2D> &copy,
                 ComPtr<ID3D11ShaderResourceView> &view) {
        D3D11_TEXTURE2D_DESC d{};
        d.Width = (UINT)width;
        d.Height = (UINT)height;
        d.MipLevels = d.ArraySize = 1;
        d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        d.SampleDesc.Count = 1;
        d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        d.MiscFlags = D3D11_RESOURCE_MISC_SHARED_NTHANDLE | D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX;
        ComPtr<IDXGIResource1> resource;
        if (FAILED(device->CreateTexture2D(&d, nullptr, &t)) || FAILED(t.As(&resource)) || FAILED(t.As(&mutex)) ||
            FAILED(resource->CreateSharedHandle(nullptr, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE, nullptr, handle)))
            return false;
        d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        d.MiscFlags = 0;
        return SUCCEEDED(device->CreateTexture2D(&d, nullptr, &copy)) &&
               SUCCEEDED(device->CreateShaderResourceView(copy.Get(), nullptr, &view));
    }
};

Engine::Engine() = default;
Engine::~Engine() { Drop(); }

bool Engine::Start(ID3D11Device *device, const Launch &l, std::wstring *why) {
    Drop();
    const bool draws = l.mode != pluginipc::Mode::Prepare;
    if (!device && draws) return Fail(why, L"no graphics device");
    if (l.width <= 0 || l.height <= 0 || l.width > 16384 || l.height > 16384) return Fail(why, L"invalid texture size");
    if (l.values.size() > pluginipc::kValuesMax) return Fail(why, L"the values are too long");
    auto s = std::make_unique<State>();
    s->device = device;
    if (device) device->GetImmediateContext(&s->context);
    s->width = l.width;
    s->height = l.height;

    // Prepare mode has no textures: the device only names the adapter to draw the still on, and without
    // one it stays zero, the default one.
    DXGI_ADAPTER_DESC ad{};
    if (device) {
        ComPtr<IDXGIDevice> dxgi;
        ComPtr<IDXGIAdapter> adapter;
        if (FAILED(device->QueryInterface(IID_PPV_ARGS(&dxgi))) || FAILED(dxgi->GetAdapter(&adapter)) || FAILED(adapter->GetDesc(&ad)))
            return Fail(why, L"the graphics adapter cannot be identified");
    }

    s->commandMap = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(pluginipc::Command), nullptr);
    s->statusMap = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(pluginipc::Status), nullptr);
    if (s->commandMap)
        s->command = static_cast<pluginipc::Command *>(MapViewOfFile(s->commandMap, FILE_MAP_WRITE, 0, 0, sizeof(pluginipc::Command)));
    if (s->statusMap)
        s->status = static_cast<pluginipc::Status *>(MapViewOfFile(s->statusMap, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(pluginipc::Status)));
    if (!s->command || !s->status) return Fail(why, Format(L"the shared memory cannot be made (%lu)", GetLastError()));
    new (s->command) pluginipc::Command();
    new (s->status) pluginipc::Status();
    pluginipc::Command &c = *s->command;
    c.mode = (uint32_t)l.mode;
    c.width = (uint32_t)l.width;
    c.height = (uint32_t)l.height;
    c.dpi = l.dpi ? l.dpi : 96;
    c.adapter = ad.AdapterLuid;
    c.fps = l.fps >= 0 && l.fps < 1000 ? l.fps : 60;
    c.quality = l.quality;
    c.audio = l.audio ? 1 : 0;
    if (l.soundDevice.size() < pluginipc::kSoundDeviceMax)
        wmemcpy(c.soundDevice, l.soundDevice.c_str(), l.soundDevice.size() + 1);
    c.insertAfter = l.insertAfter;
    c.advance = l.advance ? 1 : 0;
    c.valuesBytes = (uint32_t)l.values.size();
    memcpy(c.values, l.values.data(), l.values.size());
    c.partCount = (uint32_t)std::min<size_t>(l.parts.size(), pluginipc::kPartSlots);
    for (uint32_t i = 0; i < c.partCount; ++i) c.parts[i] = l.parts[i];
    c.layerCount = std::min(l.layers, pluginipc::kLayerSlots);

    if (draws && (!s->Texture(s->back, s->backMutex, &s->backHandle, s->backCopy, s->backView) ||
                  !s->Texture(s->frontTexture, s->frontMutex, &s->frontHandle, s->frontCopy, s->frontView) ||
                  (pluginipc::CoversOf(c.layerCount) > 1 && !s->Texture(s->cover2, s->cover2Mutex, &s->cover2Handle, s->cover2Copy, s->cover2View))))
        return Fail(why, L"the shared textures cannot be made");
    // Host: the furniture, the components handed to the engine at the wake (Command::furniture). It
    // has no copy of this side's: the engine is the one that reads it.
    ComPtr<ID3D11Texture2D> unusedCopy;
    ComPtr<ID3D11ShaderResourceView> unusedView;
    const bool furnished = l.mode == pluginipc::Mode::Host &&
                           s->Texture(s->furniture, s->furnitureMutex, &s->furnitureHandle, unusedCopy, unusedView);
    for (uint32_t k = 0; furnished && k < c.layerCount; ++k)
        if (l.under >> k & 1) s->Texture(s->under[k].texture, s->under[k].mutex, &s->under[k].handle, unusedCopy, unusedView);

    // The engine gets inheritable copies, the command read-only; this side's own handles never are.
    auto birth = std::make_unique<Birth>();
    std::vector<HANDLE> &handles = birth->handles;
    handles = {Inheritable(s->commandMap, FILE_MAP_READ), Inheritable(s->statusMap, 0)};
    if (draws) {
        handles.push_back(Inheritable(s->backHandle, 0));
        handles.push_back(Inheritable(s->frontHandle, 0));
    }
    // Inherited, but named in the command rather than on the command line, which keeps the same four.
    const size_t onLine = handles.size();
    if (s->cover2Handle) {
        handles.push_back(Inheritable(s->cover2Handle, 0));
        c.cover2 = handles.back() ? (uint64_t)(uintptr_t)handles.back() : 0;
    }
    if (furnished) {
        handles.push_back(Inheritable(s->furnitureHandle, 0));
        c.furniture = handles.back() ? (uint64_t)(uintptr_t)handles.back() : 0;
        for (uint32_t k = 0; k < pluginipc::kLayerSlots; ++k) {
            if (!s->under[k].handle) continue;
            handles.push_back(Inheritable(s->under[k].handle, 0));
            c.under[k] = handles.back() ? (uint64_t)(uintptr_t)handles.back() : 0;
        }
    }
    if (std::find(handles.begin(), handles.end(), nullptr) != handles.end())
        return Fail(why, Format(L"the handles for the engine cannot be made (%lu)", GetLastError()));

    const wchar_t *mode = l.mode == pluginipc::Mode::Prepare ? L"--prepare" : l.mode == pluginipc::Mode::Preview ? L"--preview" : L"--host";
    std::wstring line = Quoted(l.exe) + L" " + mode + Format(L" --contract %u", pluginipc::kContract) + L" --package " + Quoted(l.package);
    if (!l.state.empty()) line += L" --state " + Quoted(l.state);
    if (!l.log.empty()) line += L" --log " + Quoted(l.log);
    if (!l.stillOut.empty()) line += L" --still-out " + Quoted(l.stillOut);
    if (!l.extra.empty()) line += L" " + l.extra;
    line += L" --ipc";
    for (size_t i = 0; i < onLine; ++i) line += Format(L" %llu", (unsigned long long)(uintptr_t)handles[i]);

    SIZE_T bytes = 0;
    InitializeProcThreadAttributeList(nullptr, 2, 0, &bytes);
    birth->storage.resize(bytes);
    auto *list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(birth->storage.data());
    if (!InitializeProcThreadAttributeList(list, 2, 0, &bytes)) return Fail(why, L"the engine's start-up attributes cannot be made");
    birth->list = list;
    // Ended with this side: the job goes when its last handle does, and takes the engine with it. The
    // engine is in it from the moment it is made, so that this side may go even while it is being made.
    s->job = birth->job = CreateJobObjectW(nullptr, nullptr);
    childjobs::Hold(s->job);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit{};
    limit.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_DIE_ON_UNHANDLED_EXCEPTION;
    if (!s->job || !SetInformationJobObject(s->job, JobObjectExtendedLimitInformation, &limit, sizeof(limit)) ||
        !UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, handles.data(), handles.size() * sizeof(HANDLE), nullptr,
                                   nullptr) ||
        !UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_JOB_LIST, &birth->job, sizeof(HANDLE), nullptr, nullptr))
        return Fail(why, Format(L"the engine's job or handle list cannot be made (%lu)", GetLastError()));
    birth->exe = l.exe;
    birth->line = std::move(line);
    birth->package = l.package;
    s->birth = std::move(birth);
    s_ = std::move(s);
    s_->birth->making.Begin([b = s_->birth.get()](PROCESS_INFORMATION *made) { return b->Make(made); }, l.aside);
    return l.aside || Arrive(why) == Arrival::Here;
}

Engine::Arrival Engine::Arrive(std::wstring *why) {
    if (!s_) return Arrival::Failed;
    if (!s_->birth) return Arrival::Here;
    if (s_->birth->making.Pending()) return Arrival::Waiting;
    PROCESS_INFORMATION made{};
    DWORD error = 0;
    const bool there = s_->birth->making.Take(&made, &error);
    const std::wstring exe = s_->birth->exe;
    s_->birth.reset();
    if (!there) {
        s_.reset();
        Fail(why, Format(L"%s cannot be started (%lu)", exe.c_str(), error));
        return Arrival::Failed;
    }
    s_->process = made.hProcess;
    s_->pid = made.dwProcessId;
    const bool runs = ResumeThread(made.hThread) != (DWORD)-1;
    if (!runs) Fail(why, Format(L"the engine could not be let run (%lu)", GetLastError()));
    CloseHandle(made.hThread);
    if (runs) return Arrival::Here;
    s_.reset();
    return Arrival::Failed;
}

// Lets go of the engine. One still being made is left to a thread, which waits for it and ends it.
void Engine::Drop() {
    if (s_ && s_->birth && s_->birth->making.Pending()) {
        try {
            std::thread([s = std::move(s_)]() mutable { s.reset(); }).detach();
        } catch (const std::system_error &) {
            // No thread to be had: it has been waited for here.
        }
    }
    s_.reset();
}

void Engine::Stop(DWORD waitMs) {
    if (!s_) return;
    if (s_->process) {
        InterlockedExchange(&s_->command->stop, 1);
        if (WaitForSingleObject(s_->process, waitMs) != WAIT_OBJECT_0) TerminateProcess(s_->process, pluginipc::kExitNotWoken);
    }
    Drop();
}

void Engine::AskToStop() {
    if (s_ && s_->process) InterlockedExchange(&s_->command->stop, 1);
}

void Engine::ComeBackOver(bool on) {
    if (s_ && s_->process) InterlockedExchange(&s_->command->covering, on ? 1 : 0);
}

void Engine::Kill() {
    if (s_ && s_->process) TerminateProcess(s_->process, pluginipc::kExitDismissed);
    Drop();
}

bool Engine::Started() const { return s_ != nullptr; }

bool Engine::Exited(DWORD *code) const {
    if (!s_ || !s_->process) return false;
    if (WaitForSingleObject(s_->process, 0) != WAIT_OBJECT_0) return false;
    if (code) {
        *code = 0;
        GetExitCodeProcess(s_->process, code);
    }
    return true;
}

DWORD Engine::pid() const { return s_ ? s_->pid : 0; }

bool Engine::Poll() {
    if (!s_ || !s_->backMutex || s_->backMutex->AcquireSync(1, 0) != S_OK) return false;
    s_->context->CopyResource(s_->backCopy.Get(), s_->back.Get());
    // Status::front is written before the back is released, so read now it describes this frame;
    // the front is taken only when it says there is one, or a cover that was asked for, and is then already
    // released to us.
    LONG front = s_->status->front;
    if (front != 1 && (front != 2 || !s_->command->layerCount)) front = 0;
    if (front && s_->frontMutex->AcquireSync(1, 0) == S_OK) {
        s_->context->CopyResource(s_->frontCopy.Get(), s_->frontTexture.Get());
        s_->frontMutex->ReleaseSync(0);
    } else {
        front = 0;
    }
    if (front == 2 && s_->cover2) {
        if (s_->cover2Mutex->AcquireSync(1, 0) == S_OK) {
            s_->context->CopyResource(s_->cover2Copy.Get(), s_->cover2.Get());
            s_->cover2Mutex->ReleaseSync(0);
        } else {
            front = 0;
        }
    }
    s_->backMutex->ReleaseSync(0);
    s_->context->Flush();
    s_->front = front;
    s_->received = true;
    ++s_->taken;
    return true;
}

ID3D11ShaderResourceView *Engine::Back() const { return s_ && s_->received ? s_->backView.Get() : nullptr; }
ID3D11ShaderResourceView *Engine::Front() const { return s_ && s_->received && s_->front == 1 ? s_->frontView.Get() : nullptr; }
ID3D11ShaderResourceView *Engine::Cover(uint32_t n) const {
    return s_ && s_->received && s_->front == 2 ? (n ? s_->cover2View : s_->frontView).Get() : nullptr;
}
int Engine::width() const { return s_ ? s_->width : 0; }
int Engine::height() const { return s_ ? s_->height : 0; }
unsigned Engine::taken() const { return s_ ? s_->taken : 0; }
LONG Engine::state() const { return s_ ? s_->status->state : pluginipc::kFailed; }
LONG Engine::frames() const { return s_ ? s_->status->frames : 0; }
LONG Engine::heartbeat() const { return s_ ? s_->status->heartbeat : 0; }

std::wstring Engine::error() const {
    if (!s_) return {};
    wchar_t copy[sizeof(pluginipc::Status::error) / sizeof(wchar_t)];
    memcpy(copy, (const void *)s_->status->error, sizeof(copy));
    return std::wstring(copy, wcsnlen_s(copy, std::size(copy)));
}

std::string Engine::room() const {
    if (!s_) return {};
    char copy[sizeof(pluginipc::Status::room)];
    memcpy(copy, (const void *)s_->status->room, sizeof(copy));
    std::string room(copy, strnlen_s(copy, sizeof(copy)));
    for (char &ch : room)
        if ((unsigned char)ch < 0x20 || (unsigned char)ch > 0x7e) ch = '?';
    return room;
}

LONG Engine::roomRevision() const { return s_ ? s_->status->roomRevision : 0; }

uint32_t Engine::prepareAgainMs() const { return s_ ? s_->status->prepareAgainMs : 0; }

bool Engine::HostStill(LONG *sequence, LONG *revision, std::string *room) const {
    if (!s_) return false;
    const pluginipc::Status &st = *s_->status;
    // Read between two looks at the sequence, as the engine writes it: odd while it writes, and the
    // same even number before and after for a still whose fields were not changed under the copy.
    const LONG before = st.stillSequence;
    if (before <= 0 || (before & 1)) return false;
    MemoryBarrier();
    const LONG rev = st.stillRevision;
    char copy[sizeof(pluginipc::Status::stillRoom)];
    memcpy(copy, (const void *)st.stillRoom, sizeof(copy));
    MemoryBarrier();
    if (st.stillSequence != before) return false;
    std::string name(copy, strnlen_s(copy, sizeof(copy)));
    for (char &ch : name)
        if ((unsigned char)ch < 0x20 || (unsigned char)ch > 0x7e) ch = '?';
    *sequence = before;
    *revision = rev;
    *room = std::move(name);
    return true;
}

void Engine::Wake(Furniture furniture, void *context) {
    if (!s_) return;
    // The components, on the furniture texture, before the wake that has the engine take them. Key 0
    // is this side's until the engine has taken them once; a texture not given back is passed over.
    const auto hand = [&](const ComPtr<ID3D11Texture2D> &texture, const ComPtr<IDXGIKeyedMutex> &mutex, int under) {
        if (!texture || mutex->AcquireSync(0, 0) != S_OK) return;
        ComPtr<ID3D11RenderTargetView> rtv;
        ComPtr<IDXGISurface> surface;
        if (SUCCEEDED(s_->device->CreateRenderTargetView(texture.Get(), nullptr, &rtv)) && SUCCEEDED(texture.As(&surface))) {
            const float clear[4] = {0, 0, 0, 0};
            s_->context->ClearRenderTargetView(rtv.Get(), clear);
            if (furniture) furniture(surface.Get(), (UINT)s_->width, (UINT)s_->height, under, context);
            s_->context->Flush();
        }
        mutex->ReleaseSync(1);
    };
    for (uint32_t k = 0; k < pluginipc::kLayerSlots; ++k) hand(s_->under[k].texture, s_->under[k].mutex, (int)k);
    hand(s_->furniture, s_->furnitureMutex, -1);
    InterlockedExchange(&s_->command->wake, 1);
}

LONG Engine::furniture() const { return s_ ? s_->status->furniture : -1; }

void Engine::SetSoundLevel(float level) {
    if (!s_ || !s_->command) return;
    const LONG thousandths = (LONG)std::lround(std::clamp(level, 0.0f, 1.0f) * 1000.0f);
    if (s_->command->soundLevel != thousandths) InterlockedExchange(&s_->command->soundLevel, thousandths);
}

void Engine::SetVoiceLevel(float level) {
    if (!s_ || !s_->command) return;
    const LONG thousandths = (LONG)std::lround(std::clamp(level, 0.0f, 1.0f) * 1000.0f);
    if (s_->command->voiceLevel != thousandths) InterlockedExchange(&s_->command->voiceLevel, thousandths);
}

void Engine::SetValues(const std::string &values) {
    if (!s_ || values.size() > pluginipc::kValuesMax) return;
    pluginipc::Command &c = *s_->command;
    InterlockedIncrement(&c.sequence);  // odd: being written
    MemoryBarrier();
    c.valuesBytes = (uint32_t)values.size();
    memcpy(c.values, values.data(), values.size());
    MemoryBarrier();
    InterlockedIncrement(&c.sequence);
}

void Engine::SetPhase(pluginipc::Phase phase, const pluginipc::Rect *mock, uint32_t count) {
    if (!s_) return;
    pluginipc::Command &c = *s_->command;
    count = std::min<uint32_t>(mock ? count : 0, pluginipc::kMockSlots);
    InterlockedIncrement(&c.sequence);  // odd: being written
    MemoryBarrier();
    c.phase = (uint32_t)phase;
    c.mockCount = count;
    for (uint32_t i = 0; i < pluginipc::kMockSlots; ++i) c.mock[i] = i < count ? mock[i] : pluginipc::Rect{};
    MemoryBarrier();
    InterlockedIncrement(&c.sequence);
}

void Engine::Point(int x, int y, bool down) {
    if (!s_) return;
    pluginipc::Command &c = *s_->command;
    InterlockedIncrement(&c.pointerSequence);  // odd: being written
    MemoryBarrier();
    c.pointerX = x;
    c.pointerY = y;
    c.pointerDown = down ? 1 : 0;
    MemoryBarrier();
    InterlockedIncrement(&c.pointerSequence);
}

void Engine::SetParts(const std::vector<pluginipc::Part> &parts) {
    if (!s_) return;
    pluginipc::Command &c = *s_->command;
    const uint32_t count = (uint32_t)std::min<size_t>(parts.size(), pluginipc::kPartSlots);
    InterlockedIncrement(&c.sequence);  // odd: being written
    MemoryBarrier();
    c.partCount = count;
    for (uint32_t i = 0; i < pluginipc::kPartSlots; ++i) c.parts[i] = i < count ? parts[i] : pluginipc::Part{};
    MemoryBarrier();
    InterlockedIncrement(&c.sequence);
}

bool Engine::Drawn(pluginipc::Rect drawn[pluginipc::kPartSlots]) const {
    if (!s_) return false;
    const pluginipc::Status &st = *s_->status;
    pluginipc::Rect copy[pluginipc::kPartSlots];
    const LONG before = st.partsSequence;
    MemoryBarrier();
    memcpy(copy, (const void *)st.drawn, sizeof(copy));
    MemoryBarrier();
    if ((before & 1) || st.partsSequence != before) return false;
    for (pluginipc::Rect &r : copy)
        if (r.w <= 0 || r.h <= 0 || r.w > 65536 || r.h > 65536 || r.x < -65536 || r.x > 65536 || r.y < -65536 || r.y > 65536)
            r = {};
    memcpy(drawn, copy, sizeof(copy));
    return true;
}

std::wstring DescribeExit(DWORD code) {
    switch (code) {
    case pluginipc::kExitNotWoken: return L"0, left without a wake";
    case pluginipc::kExitNoDevice: return L"2, no graphics device";
    case pluginipc::kExitDismissed: return L"3, woken and gone by";
    case pluginipc::kExitBadCall: return L"4, the command line or the shared memory was unusable";
    default: return Format(L"0x%08X, an abnormal end", code);
    }
}

bool LeftAsItMay(DWORD code) { return code == pluginipc::kExitDismissed || code == pluginipc::kExitNotWoken; }

bool MayHaveLeftWithTheScreen(DWORD code, bool woken, bool logonDesktopInFront) {
    return code == pluginipc::kExitNotWoken && !woken && !logonDesktopInFront;
}

}  // namespace animelogon::plugin
