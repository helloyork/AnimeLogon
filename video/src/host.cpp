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

// The shared memory, the child and what it is handed, for Host and Demux alike.
struct Child {
    sandbox::Process process;
    HANDLE commandMap = nullptr, statusMap = nullptr, file = nullptr;
    ipc::Command *command = nullptr;
    const ipc::Status *status = nullptr;

    ~Child() {
        if (command) InterlockedExchange(&command->stop, 1);
        process.End(1000);
        if (command) UnmapViewOfFile(command);
        if (status) UnmapViewOfFile(status);
        for (HANDLE h : {commandMap, statusMap, file})
            if (h) CloseHandle(h);
    }

    // Makes the memory, lets `fill` write the command, and starts video.exe beside this program with the
    // command to read only, the status to write, the video to read only and `extra` (the demuxing pipe).
    bool Start(HANDLE video, HANDLE extra, const std::function<void(ipc::Command &)> &fill, unsigned long long memory, std::wstring *why) {
        PSECURITY_DESCRIPTOR sd = nullptr;
        if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sandbox::SharedSddl().c_str(), SDDL_REVISION_1, &sd, nullptr))
            return Fail(why, L"cannot protect the video decoder's memory");
        SECURITY_ATTRIBUTES sa{sizeof(sa), sd, TRUE};
        commandMap = CreateFileMappingW(INVALID_HANDLE_VALUE, &sa, PAGE_READWRITE, 0, sizeof(ipc::Command), nullptr);
        statusMap = CreateFileMappingW(INVALID_HANDLE_VALUE, &sa, PAGE_READWRITE, 0, sizeof(ipc::Status), nullptr);
        LocalFree(sd);
        if (commandMap) command = static_cast<ipc::Command *>(MapViewOfFile(commandMap, FILE_MAP_WRITE, 0, 0, sizeof(ipc::Command)));
        if (statusMap) status = static_cast<const ipc::Status *>(MapViewOfFile(statusMap, FILE_MAP_READ, 0, 0, sizeof(ipc::Status)));
        if (!command || !status) return Fail(why, L"cannot make the video decoder's memory");
        *command = ipc::Command{};
        fill(*command);
        HANDLE readOnly = nullptr;
        DuplicateHandle(GetCurrentProcess(), commandMap, GetCurrentProcess(), &readOnly, FILE_MAP_READ, TRUE, 0);
        DuplicateHandle(GetCurrentProcess(), video, GetCurrentProcess(), &file, FILE_GENERIC_READ, TRUE, 0);
        if (!readOnly || !file) {
            if (readOnly) CloseHandle(readOnly);
            return Fail(why, L"cannot hand the video to the decoder");
        }
        std::vector<HANDLE> handles{readOnly, statusMap, file};
        if (extra) handles.push_back(extra);
        sandbox::Options o;
        o.program = paths::ModuleDir() + L"video\\video.exe";
        for (HANDLE h : handles) o.arguments += (o.arguments.empty() ? L"" : L" ") + std::to_wstring(reinterpret_cast<uintptr_t>(h));
        o.inherit = handles;
        o.memory = memory;
        o.profile = L"AnimeLogon.Video";
        o.displayName = L"AnimeLogon Video";
        o.description = L"Isolated video decoder";
        o.stationPrefix = L"AnimeLogonVideo";
        o.desktopPrefix = L"Decoder";
        const bool started = process.Start(o, why);
        // The child has its own copies now; the parent keeps the file's for as long as the child runs, so
        // that nobody can write it in between (OpenPlainFile keeps writers out while a handle is open).
        CloseHandle(readOnly);
        return started;
    }

    std::wstring Error() const {
        wchar_t text[std::size(ipc::Status{}.error)];
        memcpy(text, status->error, sizeof(text));
        text[std::size(text) - 1] = 0;
        return text;
    }
};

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
    Child child;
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
        for (HANDLE h : shared)
            if (h) CloseHandle(h);
    }
    bool ChildEnded() const { return stopped || child.process.ExitCode() != STILL_ACTIVE; }
    DWORD Code() const { return stopped ? exitCode : child.process.ExitCode(); }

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
            ok = ok && DuplicateHandle(GetCurrentProcess(), shared[i], child.process.process(), &theirs, 0, FALSE, DUPLICATE_SAME_ACCESS);
            if (ok) child.command->textures[i] = reinterpret_cast<uintptr_t>(theirs);
            if (!ok) Fail(why, L"cannot make the shared video textures (" + std::to_wstring(stream.width) + L"x" + std::to_wstring(stream.height) + L" P010)");
        }
        LocalFree(sd);
        if (ok) InterlockedExchange(&child.command->texturesReady, 1);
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
    const auto fill = [&](ipc::Command &c) {
        c.adapter = ad.AdapterLuid;
        c.flags = options.loop ? ipc::kLoop : 0;
        c.from = options.from;
        c.to = options.to;
    };
    if (!s->child.Start(options.file, nullptr, fill, options.memory, why)) return false;
    ALOG(L"video: AppContainer child %lu, no capabilities, private desktop, job limit %llu MiB", s->child.process.id(), options.memory >> 20);
    s_ = std::move(s);
    return true;
}

Host::Step Host::Open(std::wstring *why) {
    if (!s_) return Fail(why, L"not started"), Step::Failed;
    State &s = *s_;
    if (s.opened) return Step::Opened;
    if (s.failed) return Step::Failed;
    const LONG state = s.child.status->state;
    if (state == ipc::kFailedState || (state == ipc::kStarting && s.ChildEnded())) {
        s.failed = true;
        // The exit code is the reason when the child ended before saying anything.
        Fail(why, s.ChildEnded() ? ExitMeaning(s.Code()) + (Error().empty() ? L"" : L": " + Error()) : Error());
        return Step::Failed;
    }
    if (state == ipc::kStarting) return Step::Waiting;
    // Copied before it is looked at: the child could still be writing what it should not.
    s.stream = s.child.status->stream;
    s.stream.decoder[std::size(s.stream.decoder) - 1] = 0;
    if (!Acceptable(s.stream, why) || !s.HandOver(why)) {
        s.failed = true;
        InterlockedExchange(&s.child.command->stop, 1);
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
    if (frame) *frame = s.child.status->slot[i];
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

void Host::SetRange(double from, double to) {
    if (!s_) return;
    s_->child.command->from = from;
    s_->child.command->to = to;
}

bool Host::Ended() const { return s_ && s_->child.status->state == ipc::kEnded; }

DWORD Host::ExitCode() const { return s_ ? s_->Code() : STILL_ACTIVE; }

std::wstring Host::Error() const { return s_ ? s_->child.Error() : std::wstring(); }

DWORD Host::ProcessId() const { return s_ ? s_->child.process.id() : 0; }

unsigned long long Host::PeakMemory() const { return !s_ ? 0 : s_->stopped ? s_->peak : s_->child.process.PeakMemory(); }

void Host::Stop(DWORD ms) {
    if (!s_ || s_->stopped) return;
    State &s = *s_;
    if (s.held >= 0) Release();
    InterlockedExchange(&s.child.command->stop, 1);
    if (s.child.process.process()) WaitForSingleObject(s.child.process.process(), ms);
    s.exitCode = s.child.process.ExitCode();
    s.peak = s.child.process.PeakMemory();
    s.child.process.End(0);
    s.stopped = true;
}

bool Demux(HANDLE file, const std::function<bool(const ipc::Stream &)> &onStream,
           const std::function<bool(const ipc::Packet &, const uint8_t *data)> &onPacket, std::wstring *why) {
    if (!file || file == INVALID_HANDLE_VALUE) return Fail(why, L"no video");
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE read = nullptr, write = nullptr;
    if (!CreatePipe(&read, &write, &sa, 1 << 20)) return Fail(why, L"cannot make the pipe for the packets");
    // Only the child's end is inherited.
    SetHandleInformation(read, HANDLE_FLAG_INHERIT, 0);
    Child child;
    const bool started = child.Start(file, write, [](ipc::Command &c) { c.flags = ipc::kDemux; }, 512ull << 20, why);
    // The child holds its own copy now: once it ends, reading finds the pipe's end.
    CloseHandle(write);
    if (!started) {
        CloseHandle(read);
        return false;
    }
    auto readAll = [&](void *to, size_t size) {
        auto *p = static_cast<uint8_t *>(to);
        while (size) {
            DWORD got = 0;
            if (!ReadFile(read, p, (DWORD)std::min<size_t>(size, 1u << 20), &got, nullptr) || !got) return false;
            p += got;
            size -= got;
        }
        return true;
    };
    std::wstring failure;
    bool streamGiven = false, ended = false;
    std::vector<uint8_t> data;
    for (;;) {
        ipc::Packet p;
        if (!readAll(&p, sizeof(p))) break;
        if (p.bytes > ipc::kMaxPacketBytes || (p.flags & ~(ipc::kPacketKey | ipc::kPacketConfig | ipc::kPacketEnd))) {
            failure = L"the decoder handed back a packet that cannot be one";
            break;
        }
        data.resize(p.bytes);
        if (p.bytes && !readAll(data.data(), data.size())) break;
        if (!streamGiven) {
            // The child wrote the stream before its first packet; copied before it is looked at.
            if (child.status->state < ipc::kOpened || !(p.flags & ipc::kPacketConfig)) {
                failure = L"the decoder handed back packets before it said what the stream is";
                break;
            }
            ipc::Stream stream = child.status->stream;
            stream.decoder[std::size(stream.decoder) - 1] = 0;
            streamGiven = true;
            if (!onStream(stream)) {
                failure = L"stopped";
                break;
            }
        }
        if (p.flags & ipc::kPacketEnd) {
            ended = true;
            break;
        }
        if (!onPacket(p, data.data())) {
            failure = L"stopped";
            break;
        }
    }
    CloseHandle(read);
    if (child.process.process()) WaitForSingleObject(child.process.process(), ended ? 5000 : 1000);
    const DWORD code = child.process.ExitCode();
    if (!failure.empty()) return Fail(why, failure);
    if (!ended || code != ipc::kDone) {
        const std::wstring said = child.Error();
        return Fail(why, L"video.exe " + ExitMeaning(code) + (said.empty() ? L"" : L": " + said));
    }
    return true;
}

}  // namespace animelogon::video
