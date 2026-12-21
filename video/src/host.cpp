#include "animelogon/videohost.h"

#include <d3d11_1.h>
#include <dxgi1_2.h>
#include <sddl.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cwchar>

#include "animelogon/log.h"
#include "animelogon/paths.h"
#include "animelogon/sandbox.h"

using Microsoft::WRL::ComPtr;

namespace animelogon::video {
namespace {

bool Fail(std::wstring *why, const std::wstring &s) {
    if (why) *why = s;
    return false;
}

bool Finite(float v) { return std::isfinite(v); }

}  // namespace

bool Acceptable(const ipc::Stream &s, std::wstring *why) {
    if (s.codec != ipc::kAv1 && s.codec != ipc::kVp9) return Fail(why, L"the stream is neither AV1 nor VP9");
    if (s.bitDepth != 10) return Fail(why, L"the stream is not of 10 bits");
    if (s.hardware != 1) return Fail(why, L"the stream is not decoded by the graphics card");
    if (s.width < 2 || s.height < 2 || s.width > ipc::kMaxSide || s.height > ipc::kMaxSide || (s.width | s.height) & 1)
        return Fail(why, L"the frame size is not an even one up to " + std::to_wstring(ipc::kMaxSide) + L" each way");
    if (!std::isfinite(s.frameRate) || s.frameRate < 0 || !std::isfinite(s.duration) || s.duration < 0)
        return Fail(why, L"the frame rate or duration is not a number");
    if (s.mastering) {
        for (const auto &p : s.display)
            if (!Finite(p[0]) || !Finite(p[1])) return Fail(why, L"the mastering display is not a number");
        if (!Finite(s.white[0]) || !Finite(s.white[1]) || !Finite(s.minLuminance) || !Finite(s.maxLuminance))
            return Fail(why, L"the mastering display is not a number");
    }
    if (wmemchr(s.decoder, L'\0', std::size(s.decoder)) == nullptr) return Fail(why, L"the decoder's name has no end");
    return true;
}

std::wstring ExitMeaning(DWORD code) {
    switch (code) {
    case ipc::kDone: return L"stopped";
    case ipc::kBadArguments: return L"bad arguments";
    case ipc::kBadCommand: return L"a command of another version";
    case ipc::kNoMapping: return L"the shared memory could not be mapped";
    case ipc::kFailed: return L"failed";
    case ipc::kNotSandboxed: return L"refused to run outside its sandbox";
    case ipc::kNoFfmpeg: return L"FFmpeg's libraries are missing beside it";
    case ipc::kNoHardware: return L"the graphics card does not decode this video";
    case ipc::kUnsupported: return L"not an AV1 or VP9 video of 10 bits";
    case STILL_ACTIVE: return L"running";
    default: {
        wchar_t text[48];
        swprintf_s(text, L"ended with 0x%08lX", code);
        return text;
    }
    }
}

struct Host::State {
    sandbox::Process child;
    HANDLE commandMap = nullptr, statusMap = nullptr, file = nullptr;
    ipc::Command *command = nullptr;
    const ipc::Status *status = nullptr;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11Texture2D> texture[2];
    ComPtr<IDXGIKeyedMutex> mutex[2];
    HANDLE shared[2]{};
    ipc::Stream stream;
    bool opened = false, failed = false;
    LONG64 taken = 0;   // frames acquired so far
    int held = -1;      // the texture acquired and not yet released
    // Once stopped: how the child ended (STILL_ACTIVE: it had to be ended) and the most it held.
    bool stopped = false;
    DWORD exitCode = STILL_ACTIVE;
    unsigned long long peak = 0;

    ~State() {
        if (held >= 0) mutex[held]->ReleaseSync(0);
        if (command) InterlockedExchange(&command->stop, 1);
        child.End(1000);
        if (command) UnmapViewOfFile(command);
        if (status) UnmapViewOfFile(status);
        for (HANDLE h : {commandMap, statusMap, file, shared[0], shared[1]})
            if (h) CloseHandle(h);
    }
    bool ChildEnded() const { return stopped || child.ExitCode() != STILL_ACTIVE; }
    DWORD Code() const { return stopped ? exitCode : child.ExitCode(); }

    // Step 2 of the exchange: the textures, in the child's process too.
    bool HandOver(std::wstring *why) {
        PSECURITY_DESCRIPTOR sd = nullptr;
        if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sandbox::SharedSddl().c_str(), SDDL_REVISION_1, &sd, nullptr))
            return Fail(why, L"cannot protect the video textures");
        SECURITY_ATTRIBUTES sa{sizeof(sa), sd, FALSE};
        D3D11_TEXTURE2D_DESC d{};
        d.Width = stream.width;
        d.Height = stream.height;
        d.MipLevels = d.ArraySize = 1;
        d.Format = DXGI_FORMAT_P010;
        d.SampleDesc.Count = 1;
        d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        d.MiscFlags = D3D11_RESOURCE_MISC_SHARED_NTHANDLE | D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX;
        bool ok = true;
        for (int i = 0; i < 2 && ok; ++i) {
            ComPtr<IDXGIResource1> resource;
            const HRESULT hr = device->CreateTexture2D(&d, nullptr, &texture[i]);
            ok = SUCCEEDED(hr) && SUCCEEDED(texture[i].As(&resource)) &&
                 SUCCEEDED(resource->CreateSharedHandle(&sa, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE, nullptr, &shared[i])) &&
                 SUCCEEDED(texture[i].As(&mutex[i]));
            HANDLE theirs = nullptr;
            ok = ok && DuplicateHandle(GetCurrentProcess(), shared[i], child.process(), &theirs, 0, FALSE, DUPLICATE_SAME_ACCESS);
            if (ok) command->textures[i] = reinterpret_cast<uintptr_t>(theirs);
            if (!ok) Fail(why, L"cannot make the shared video textures (" + std::to_wstring(stream.width) + L"x" + std::to_wstring(stream.height) + L" P010)");
        }
        LocalFree(sd);
        if (ok) InterlockedExchange(&command->texturesReady, 1);
        return ok;
    }
};

Host::Host() = default;
Host::~Host() = default;

bool Host::Start(ID3D11Device *device, const Options &options, std::wstring *why) {
    s_.reset();
    if (!device || !options.file || options.file == INVALID_HANDLE_VALUE) return Fail(why, L"no device or no video");
    auto s = std::make_unique<State>();
    s->device = device;
    ComPtr<IDXGIDevice> dxgi;
    ComPtr<IDXGIAdapter> adapter;
    DXGI_ADAPTER_DESC ad{};
    if (FAILED(device->QueryInterface(IID_PPV_ARGS(&dxgi))) || FAILED(dxgi->GetAdapter(&adapter)) || FAILED(adapter->GetDesc(&ad)))
        return Fail(why, L"cannot identify the video adapter");
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sandbox::SharedSddl().c_str(), SDDL_REVISION_1, &sd, nullptr))
        return Fail(why, L"cannot protect the video decoder's memory");
    SECURITY_ATTRIBUTES sa{sizeof(sa), sd, TRUE};
    s->commandMap = CreateFileMappingW(INVALID_HANDLE_VALUE, &sa, PAGE_READWRITE, 0, sizeof(ipc::Command), nullptr);
    s->statusMap = CreateFileMappingW(INVALID_HANDLE_VALUE, &sa, PAGE_READWRITE, 0, sizeof(ipc::Status), nullptr);
    LocalFree(sd);
    if (s->commandMap) s->command = static_cast<ipc::Command *>(MapViewOfFile(s->commandMap, FILE_MAP_WRITE, 0, 0, sizeof(ipc::Command)));
    if (s->statusMap) s->status = static_cast<const ipc::Status *>(MapViewOfFile(s->statusMap, FILE_MAP_READ, 0, 0, sizeof(ipc::Status)));
    if (!s->command || !s->status) return Fail(why, L"cannot make the video decoder's memory");
    *s->command = ipc::Command{};
    s->command->adapter = ad.AdapterLuid;
    s->command->flags = options.loop ? ipc::kLoop : 0;
    // What the child is given: the command to read only, the status to write, the video to read only.
    HANDLE command = nullptr, file = nullptr;
    DuplicateHandle(GetCurrentProcess(), s->commandMap, GetCurrentProcess(), &command, FILE_MAP_READ, TRUE, 0);
    DuplicateHandle(GetCurrentProcess(), options.file, GetCurrentProcess(), &file, FILE_GENERIC_READ, TRUE, 0);
    s->file = file;
    std::vector<HANDLE> handles{command, s->statusMap, file};
    if (!command || !file) {
        if (command) CloseHandle(command);
        return Fail(why, L"cannot hand the video to the decoder");
    }
    sandbox::Options o;
    o.program = paths::ModuleDir() + L"video\\video.exe";
    for (HANDLE h : handles) o.arguments += (o.arguments.empty() ? L"" : L" ") + std::to_wstring(reinterpret_cast<uintptr_t>(h));
    o.inherit = handles;
    o.memory = options.memory;
    o.profile = L"AnimeLogon.Video";
    o.displayName = L"AnimeLogon Video";
    o.description = L"Isolated video decoder";
    o.stationPrefix = L"AnimeLogonVideo";
    o.desktopPrefix = L"Decoder";
    const bool started = s->child.Start(o, why);
    // The child has its own copies now; the parent keeps the file's for as long as the child runs, so
    // that nobody can write it in between (OpenPlainFile keeps writers out while a handle is open).
    CloseHandle(command);
    if (!started) return false;
    ALOG(L"video: AppContainer child %lu, no capabilities, private desktop, job limit %llu MiB", s->child.id(), options.memory >> 20);
    s_ = std::move(s);
    return true;
}

Host::Step Host::Open(std::wstring *why) {
    if (!s_) return Fail(why, L"not started"), Step::Failed;
    State &s = *s_;
    if (s.opened) return Step::Opened;
    if (s.failed) return Step::Failed;
    const LONG state = s.status->state;
    if (state == ipc::kFailedState || (state == ipc::kStarting && s.ChildEnded())) {
        s.failed = true;
        // The exit code is the reason when the child ended before saying anything.
        Fail(why, s.ChildEnded() ? ExitMeaning(s.Code()) + (Error().empty() ? L"" : L": " + Error()) : Error());
        return Step::Failed;
    }
    if (state == ipc::kStarting) return Step::Waiting;
    // Copied before it is looked at: the child could still be writing what it should not.
    s.stream = s.status->stream;
    s.stream.decoder[std::size(s.stream.decoder) - 1] = 0;
    if (!Acceptable(s.stream, why) || !s.HandOver(why)) {
        s.failed = true;
        InterlockedExchange(&s.command->stop, 1);
        return Step::Failed;
    }
    s.opened = true;
    return Step::Opened;
}

const ipc::Stream &Host::Stream() const {
    static const ipc::Stream none;
    return s_ ? s_->stream : none;
}

bool Host::Acquire(DWORD ms, ID3D11Texture2D **texture, ipc::Frame *frame) {
    if (!s_ || !s_->opened || s_->held >= 0) return false;
    State &s = *s_;
    const int i = (int)(s.taken % 2);
    const ULONGLONG until = GetTickCount64() + ms;
    for (;;) {
        // A frame the child released before it ended is still there to take.
        const HRESULT hr = s.mutex[i]->AcquireSync(1, 0);
        if (hr == S_OK) break;
        if (hr != static_cast<HRESULT>(WAIT_TIMEOUT) || s.ChildEnded() || GetTickCount64() >= until) return false;
        Sleep(1);
    }
    s.held = i;
    ++s.taken;
    if (frame) *frame = s.status->slot[i];
    if (texture) {
        *texture = s.texture[i].Get();
        (*texture)->AddRef();
    }
    return true;
}

void Host::Release() {
    if (!s_ || s_->held < 0) return;
    s_->mutex[s_->held]->ReleaseSync(0);
    s_->held = -1;
}

bool Host::Ended() const { return s_ && s_->status->state == ipc::kEnded; }

DWORD Host::ExitCode() const { return s_ ? s_->Code() : STILL_ACTIVE; }

std::wstring Host::Error() const {
    if (!s_) return {};
    wchar_t text[std::size(ipc::Status{}.error)];
    memcpy(text, s_->status->error, sizeof(text));
    text[std::size(text) - 1] = 0;
    return text;
}

DWORD Host::ProcessId() const { return s_ ? s_->child.id() : 0; }

unsigned long long Host::PeakMemory() const { return !s_ ? 0 : s_->stopped ? s_->peak : s_->child.PeakMemory(); }

void Host::Stop(DWORD ms) {
    if (!s_ || s_->stopped) return;
    State &s = *s_;
    if (s.held >= 0) Release();
    InterlockedExchange(&s.command->stop, 1);
    if (s.child.process()) WaitForSingleObject(s.child.process(), ms);
    s.exitCode = s.child.ExitCode();
    s.peak = s.child.PeakMemory();
    s.child.End(0);
    s.stopped = true;
}

}  // namespace animelogon::video
