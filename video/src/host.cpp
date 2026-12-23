#include "animelogon/videohost.h"

#include <d3d11_1.h>
#include <dxgi1_2.h>
#include <sddl.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cwchar>
#include <optional>
#include <system_error>
#include <thread>

#include "animelogon/log.h"
#include "animelogon/paths.h"
#include "animelogon/pipepatience.h"
#include "animelogon/sandbox.h"
#include "animelogon/text.h"

using Microsoft::WRL::ComPtr;

namespace animelogon::video {
namespace {

bool Fail(std::wstring *why, const std::wstring &s) {
    if (why) *why = s;
    return false;
}

bool Finite(float v) { return std::isfinite(v); }

// The child's word on its stream, copied out of the shared memory once, before any of it is looked at: the
// child could still be writing what it should not. The decoder's name ends, and holds nothing that would
// start a line of its own in a log.
ipc::Stream Copied(const ipc::Stream &shared) {
    ipc::Stream s = shared;
    const std::wstring name = ChildText(s.decoder, std::size(s.decoder) - 1);
    wmemset(s.decoder, 0, std::size(s.decoder));
    wmemcpy(s.decoder, name.c_str(), name.size());
    return s;
}

// The shared memory, the child and what it is handed, for Host and Demux alike.
struct Child {
    sandbox::Process process;
    HANDLE commandMap = nullptr, statusMap = nullptr, file = nullptr;
    HANDLE readOnly = nullptr;  // the command as the child is handed it, until the child has been made
    ipc::Command *command = nullptr;
    const ipc::Status *status = nullptr;

    ~Child() {
        if (command) InterlockedExchange(&command->stop, 1);
        // First: a child still being made is waited for, and inherits what is closed below.
        process.End(1000);
        if (command) UnmapViewOfFile(command);
        if (status) UnmapViewOfFile(status);
        for (HANDLE h : {commandMap, statusMap, file, readOnly})
            if (h) CloseHandle(h);
    }

    // Makes the memory, lets `fill` write the command, and starts video.exe beside this program with the
    // command to read only, the status to write, the video to read only and `extra` (the demuxing pipe).
    // `aside`: the child is made on a thread of its own (sandbox.h), and whoever takes it from
    // process.Arrive calls Made then.
    bool Start(HANDLE video, HANDLE extra, const std::function<void(ipc::Command &)> &fill, unsigned long long memory, std::wstring *why,
               bool aside = false) {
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
        // No child inherits the command to write: the one made here gets a copy it may only read.
        SetHandleInformation(commandMap, HANDLE_FLAG_INHERIT, 0);
        *command = ipc::Command{};
        fill(*command);
        DuplicateHandle(GetCurrentProcess(), commandMap, GetCurrentProcess(), &readOnly, FILE_MAP_READ, TRUE, 0);
        DuplicateHandle(GetCurrentProcess(), video, GetCurrentProcess(), &file, FILE_GENERIC_READ, TRUE, 0);
        if (!readOnly || !file) return Fail(why, L"cannot hand the video to the decoder");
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
        o.aside = aside;
        const bool started = process.Start(o, why);
        // One made aside inherits them only when it is made: until then they stay as they are.
        if (!process.Arriving()) Made();
        return started;
    }

    // The child has been made, or will not be: it has its own copies of what it was handed. The parent keeps
    // the file's for as long as the child runs, so that nobody can write it in between (OpenPlainFile keeps
    // writers out while a handle is open).
    void Made() {
        if (readOnly) CloseHandle(readOnly);
        readOnly = nullptr;
        // They were for this child alone: no process the parent makes later inherits them.
        for (HANDLE h : {statusMap, file})
            if (h) SetHandleInformation(h, HANDLE_FLAG_INHERIT, 0);
    }

    // What the child said went wrong, fit for a log: FFmpeg's messages quote what the file holds.
    std::wstring Error() const { return ChildText(status->error, std::size(status->error)); }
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
    if (s.duration > ipc::kMaxSeconds) return Fail(why, L"the stream is longer than a day");
    if (s.mastering) {
        for (const auto &p : s.display)
            if (!Finite(p[0]) || !Finite(p[1])) return Fail(why, L"the mastering display is not a number");
        if (!Finite(s.white[0]) || !Finite(s.white[1]) || !Finite(s.minLuminance) || !Finite(s.maxLuminance))
            return Fail(why, L"the mastering display is not a number");
    }
    if (wmemchr(s.decoder, L'\0', std::size(s.decoder)) == nullptr) return Fail(why, L"the decoder's name has no end");
    return true;
}

ipc::Frame Believed(const ipc::Frame &said, int64_t number, uint32_t leastLoop) {
    ipc::Frame f;
    f.number = number;
    f.seconds = std::isfinite(said.seconds) ? std::clamp(said.seconds, 0.0, ipc::kMaxSeconds) : 0.0;
    // Every time round hands over a frame at least, so there were no more of them before this frame than frames.
    const uint32_t most = (uint32_t)std::clamp<int64_t>(number, 0, UINT32_MAX);
    f.loop = std::clamp(said.loop, std::min<uint32_t>(leastLoop, most), most);
    f.milliseconds = std::isfinite(said.milliseconds) && said.milliseconds > 0 ? said.milliseconds : 0.0f;
    return f;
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
    uint32_t loop = 0;  // the time round the last of them was of, as believed (Believed)
    int held = -1;      // the texture acquired and not yet released
    // Once stopped: how the child ended (STILL_ACTIVE: it had to be ended) and the most it held.
    bool stopped = false;
    DWORD exitCode = STILL_ACTIVE;
    unsigned long long peak = 0;
    unsigned long long memory = 0;  // the child's job limit
    ULONGLONG asked = 0;            // when a child made aside was asked for

    ~State() {
        if (held >= 0) mutex[held]->ReleaseSync(0);
        for (HANDLE h : shared)
            if (h) CloseHandle(h);
    }
    // video.exe runs from here on. How long one made aside took to be there is said with it: while Windows
    // starts it can be seconds, which a log of a logon screen that showed something else is read for.
    void Runs() {
        if (asked)
            ALOG(L"video: AppContainer child %lu, no capabilities, private desktop, job limit %llu MiB, made aside in %llu ms", child.process.id(),
                 memory >> 20, GetTickCount64() - asked);
        else
            ALOG(L"video: AppContainer child %lu, no capabilities, private desktop, job limit %llu MiB", child.process.id(), memory >> 20);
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
Host::~Host() { Abandon(); }

// Whoever ends a child that is still being made waits until Windows has made it (sandbox.h Process::End), which
// while Windows starts can be seconds. That wait is a thread's of its own here: it ends the child without it
// having run, and then lets go of what the child was to be handed.
bool Host::Abandon() {
    if (!s_ || !s_->child.process.Arriving()) return false;
    // Nothing of the card's is let go of on that thread.
    s_->device.Reset();
    try {
        std::thread([s = std::move(s_)]() mutable { s.reset(); }).detach();
    } catch (const std::system_error &) {
        // No thread to be had: it has been waited for here.
    }
    s_.reset();
    return true;
}

unsigned long long MemoryFor(uint32_t width, uint32_t height) {
    const unsigned long long pixels = (unsigned long long)std::min(width, ipc::kMaxSide) * std::min(height, ipc::kMaxSide);
    return std::max(512ull << 20, (256ull << 20) + pixels * 64);
}

bool Host::Start(ID3D11Device *device, const Options &options, std::wstring *why) {
    if (!Abandon()) s_.reset();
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
    s->memory = options.memory;
    if (options.aside) s->asked = GetTickCount64();
    if (!s->child.Start(options.file, nullptr, fill, options.memory, why, options.aside)) return false;
    if (!s->child.process.Arriving()) s->Runs();
    s_ = std::move(s);
    return true;
}

bool Host::Arriving() const { return s_ && s_->child.process.Arriving(); }

Host::Step Host::Open(std::wstring *why) {
    if (!s_) return Fail(why, L"not started"), Step::Failed;
    State &s = *s_;
    if (s.opened) return Step::Opened;
    if (s.failed) return Step::Failed;
    if (s.child.process.Arriving()) {
        // Made aside: nothing of it runs before it has been taken here.
        const sandbox::Process::Arrival arrival = s.child.process.Arrive(why);
        if (arrival == sandbox::Process::Arrival::Waiting) return Step::Waiting;
        s.child.Made();
        if (arrival == sandbox::Process::Arrival::Failed) {
            s.failed = true;
            return Step::Failed;
        }
        s.Runs();
    }
    const LONG state = s.child.status->state;
    if (state == ipc::kFailedState || (state == ipc::kStarting && s.ChildEnded())) {
        s.failed = true;
        // The exit code is the reason when the child ended before saying anything.
        Fail(why, s.ChildEnded() ? ExitMeaning(s.Code()) + (Error().empty() ? L"" : L": " + Error()) : Error());
        return Step::Failed;
    }
    if (state == ipc::kStarting) return Step::Waiting;
    s.stream = Copied(s.child.status->stream);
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
    // Copied once, then held to what a frame can be: the child may write its slot at any time, whatever it says.
    const ipc::Frame said = s.child.status->slot[i];
    const ipc::Frame believed = Believed(said, s.taken - 1, s.loop);
    s.loop = believed.loop;
    if (frame) *frame = believed;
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

void Host::SetMost(double framesASecond) {
    if (s_) s_->child.command->most = framesASecond;
}

bool Host::Ended() const { return s_ && s_->child.status->state == ipc::kEnded; }

DWORD Host::ExitCode() const { return s_ ? s_->Code() : STILL_ACTIVE; }

std::wstring Host::Error() const { return s_ ? s_->child.Error() : std::wstring(); }

DWORD Host::ProcessId() const { return s_ ? s_->child.process.id() : 0; }

unsigned long long Host::PeakMemory() const { return !s_ ? 0 : s_->stopped ? s_->peak : s_->child.process.PeakMemory(); }

void Host::Stop(DWORD ms) {
    if (!s_ || s_->stopped || Abandon()) return;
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
    std::wstring failure;
    bool streamGiven = false, ended = false;
    // The child reads the headers and each packet in milliseconds; one that hands back nothing for two minutes
    // while it runs is stuck in the file.
    std::optional<Patience> patience(std::in_place, read, 120000);
    bool givenUp = false;  // the read that found nothing was one given up, not one the child's end cut short
    auto readAll = [&](void *to, size_t size) {
        auto *p = static_cast<uint8_t *>(to);
        while (size) {
            DWORD got = 0;
            patience->Waits(true);
            const BOOL came = ReadFile(read, p, (DWORD)std::min<size_t>(size, 1u << 20), &got, nullptr);
            const DWORD error = came ? ERROR_SUCCESS : GetLastError();
            patience->Waits(false);
            if (!came || !got) {
                givenUp = error == ERROR_OPERATION_ABORTED;
                return false;
            }
            p += got;
            size -= got;
        }
        return true;
    };
    std::vector<uint8_t> data;
    // Every record counts, the empty ones too: the configuration, the packets and the end.
    for (uint64_t records = 0;; ++records) {
        ipc::Packet p;
        if (!readAll(&p, sizeof(p))) break;
        if (p.bytes > ipc::kMaxPacketBytes || (p.flags & ~(ipc::kPacketKey | ipc::kPacketConfig | ipc::kPacketEnd))) {
            failure = L"the decoder handed back a packet that cannot be one";
            break;
        }
        if (records > (uint64_t)ipc::kMaxPackets + 1) {
            failure = L"the decoder handed back more packets than a video may have";
            break;
        }
        data.resize(p.bytes);
        if (p.bytes && !readAll(data.data(), data.size())) break;
        if (!streamGiven) {
            // The child wrote the stream before its first packet.
            if (child.status->state < ipc::kOpened || !(p.flags & ipc::kPacketConfig)) {
                failure = L"the decoder handed back packets before it said what the stream is";
                break;
            }
            const ipc::Stream stream = Copied(child.status->stream);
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
    patience.reset();  // before the pipe goes: nothing looks at it any more
    CloseHandle(read);
    if (givenUp) {
        // One that said nothing for so long will not leave by itself either: it is ended now.
        failure = L"the decoder stopped handing back packets";
        child.process.End(0);
    } else if (child.process.process()) {
        WaitForSingleObject(child.process.process(), ended ? 5000 : 1000);
    }
    const DWORD code = child.process.ExitCode();
    if (!failure.empty()) return Fail(why, failure);
    if (!ended || code != ipc::kDone) {
        const std::wstring said = child.Error();
        return Fail(why, L"video.exe " + ExitMeaning(code) + (said.empty() ? L"" : L": " + said));
    }
    return true;
}

}  // namespace animelogon::video
