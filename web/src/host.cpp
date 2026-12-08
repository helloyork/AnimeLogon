#include "animelogon/webhost.h"

#include <d3d11_1.h>
#include <dxgi1_2.h>
#include <sddl.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <new>
#include <system_error>
#include <thread>

#include "animelogon/bitmap.h"
#include "animelogon/files.h"
#include "animelogon/image.h"
#include "animelogon/library.h"
#include "animelogon/log.h"
#include "animelogon/machine.h"
#include "animelogon/paths.h"
#include "animelogon/sandbox.h"
#include "animelogon/secure.h"
#include "animelogon/text.h"
#include "animelogon/webpak.h"
#include "protocol.h"

using Microsoft::WRL::ComPtr;

namespace animelogon::web {
static_assert(kPointerMove == ipc::kMove && kPointerDown == ipc::kDown && kPointerUp == ipc::kUp &&
              kPointerLeave == ipc::kLeave && kPointerWheel == ipc::kWheel && kMaxFps == ipc::kMaxFps &&
              kSpectrumBands == ipc::kSpectrumBands);
namespace {

bool Fail(std::wstring *why, const std::wstring &what) {
    if (why) *why = what;
    return false;
}

std::wstring Hex(DWORD code) { return Format(L"0x%08X", code); }

}  // namespace

const char *PageLanguage(i18n::Lang lang) {
    switch (lang) {
    case i18n::Lang::ZhHans: return "zh-chs";
    case i18n::Lang::ZhHant: return "zh-cht";
    case i18n::Lang::Ja: return "ja-jp";
    default: return "en-us";
    }
}

// A lock screen that gets here shows a wallpaper from the library, so the drive's folder has been
// checked (library::Verify, through secure::IsTrusted); what is in it, only administrators can change.
std::wstring Program() { return ProgramFor(paths::ModuleDir(), machine::InstallDir(), library::Folder()); }

std::wstring ProgramFor(const std::wstring &own, const std::wstring &installDir, const std::wstring &folder) {
    const bool installed = !installDir.empty() && EqualsNoCase(own, installDir + L"\\");
    return (installed && !folder.empty() ? folder + L"\\" : own) + L"web\\web.exe";
}

PageStorage::PageStorage(std::wstring path, bool machine) : path_(std::move(path)), machine_(machine) {}
PageStorage::~PageStorage() { Flush(); }

std::string PageStorage::Load() const {
    std::vector<uint8_t> bytes;
    std::wstring why;
    // The overlay's own file is read only as an administrator left it.
    if (path_.empty() || (machine_ && GetFileAttributesW(path_.c_str()) != INVALID_FILE_ATTRIBUTES && !secure::IsTrusted(path_, &why)) ||
        !secure::ReadFileBytes(path_, &bytes, kMaxStorage)) {
        if (!why.empty()) ALOG(L"web: %s is not used (%s)", path_.c_str(), why.c_str());
        return "{}";
    }
    return bytes.empty() ? "{}" : std::string(bytes.begin(), bytes.end());
}

void PageStorage::Tend(Host &host, unsigned long long now) {
    std::string json;
    if (host.Stored(&json)) {
        pending_ = std::move(json);
        dirty_ = true;
    }
    // Written at most every two seconds, however often the page stores: a page that stores what it
    // shows every frame writes to the disk no more for it.
    if (dirty_ && (!writtenAt_ || now - writtenAt_ >= 2000)) {
        writtenAt_ = now ? now : 1;
        Flush();
    }
}

void PageStorage::Flush() {
    if (!dirty_ || path_.empty()) return;
    dirty_ = false;
    const std::wstring dir = path_.substr(0, path_.find_last_of(L'\\'));
    DWORD e = ERROR_SUCCESS;
    std::wstring why;
    if (machine_) {
        e = secure::IsTrustedDirectory(dir, &why) ? ERROR_SUCCESS : secure::SecureDirectory(dir);
        if (e == ERROR_SUCCESS) e = secure::WriteBytes(path_, pending_.data(), pending_.size());
    } else {
        // The account's own: through a file beside it, renamed over it, so that what is read is
        // always one whole write.
        std::error_code ignored;
        std::filesystem::create_directories(dir, ignored);
        const std::wstring temporary = path_ + L".new";
        const HANDLE h = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE) {
            e = GetLastError();
        } else {
            DWORD wrote = 0;
            if (!WriteFile(h, pending_.data(), (DWORD)pending_.size(), &wrote, nullptr) || wrote != pending_.size())
                e = GetLastError() ? GetLastError() : ERROR_WRITE_FAULT;
            CloseHandle(h);
            if (e == ERROR_SUCCESS && !MoveFileExW(temporary.c_str(), path_.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
                e = GetLastError();
            if (e != ERROR_SUCCESS) DeleteFileW(temporary.c_str());
        }
    }
    if (e != ERROR_SUCCESS) ALOG(L"web: what the page stores could not be written to %s (%lu)", path_.c_str(), e);
}

Files PageFiles(const websettings::Document &document, const websettings::Values &values) {
    Files out;
    for (const websettings::Setting &s : document.settings) {
        if (s.kind != websettings::Kind::File || out.size() >= ipc::kMaxFiles) continue;
        files::File f;
        const std::wstring id = websettings::ValueOf(s, values);
        if (id.empty() || !files::LoadForPage(id, &f)) continue;
        const std::string name = ToUtf8(files::PageName(f));
        if (std::none_of(out.begin(), out.end(), [&](const auto &x) { return x.first == name; })) out.push_back({name, f.path});
    }
    return out;
}

std::wstring PageFileUrl(const std::wstring &fileId) {
    files::File f;
    return files::LoadForPage(fileId, &f) ? L"animelogon-files/" + files::PageName(f) : std::wstring();
}

// Removes a run's directory. The processes that wrote in it have been ended, but on a busy machine they
// may take seconds to go and to let go of their files: a thread then goes on trying.
static void RemoveRun(const std::wstring &run) {
    std::error_code held;
    std::filesystem::remove_all(run, held);
    if (!held) return;
    try {
        std::thread([run] {
            for (int i = 0; i < 120; ++i) {
                Sleep(250);
                std::error_code still;
                std::filesystem::remove_all(run, still);
                if (!still) return;
            }
        }).detach();
    } catch (const std::system_error &) {
        // No thread to be had: whoever sweeps the directory the runs are in finds it.
    }
}

struct Host::State {
    HANDLE map = nullptr, pak = nullptr;
    HANDLE shared[ipc::kTextures]{};
    std::vector<HANDLE> files;  // the library's files the page is given
    ipc::Block *block = nullptr;
    sandbox::Process child;
    std::wstring run;  // the run's own directory
    int width = 0, height = 0;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11Texture2D> texture[ipc::kTextures], copy;
    ComPtr<ID3D11Texture2D> staging;  // where Pixels reads a frame back, made once for the run's size
    ComPtr<IDXGIKeyedMutex> mutex[ipc::kTextures];
    ComPtr<ID3D11ShaderResourceView> view;
    LONG64 taken = 0;  // the sequence of the last frame taken
    LONG frames = 0;
    LONG beat = 0;
    ULONGLONG beatAt = 0;
    unsigned long long audioRead = 0;  // sound frames taken from the ring
    LONG storageTaken = 0;  // storageSequence when the page's localStorage was last taken
    std::string media;      // what plays, as last given
    ULONGLONG pausedAt = 0;  // when the page was paused; 0 while it is not
    bool frozen = false;     // web.exe's processes are suspended (Tend)
    bool unfreezable = false;  // suspending them failed once: the run is left as it is
    std::wstring limits;       // what its job holds it to, for the log

    // web.exe runs from here on.
    void Arrived() {
        ALOG(L"web: AppContainer child %lu, no capabilities, private desktop, %s", child.id(), limits.c_str());
        // Paused while it was being made: it is given the time to say so to the page all the same.
        if (pausedAt) pausedAt = std::max<ULONGLONG>(GetTickCount64(), 1);
    }

    // Resumes web.exe's processes, and starts the heartbeat's watch afresh.
    void Thaw() {
        if (!frozen) return;
        frozen = false;
        child.Suspend(false);
        beat = block->heartbeat;
        beatAt = GetTickCount64();
    }

    ~State() {
        Thaw();
        if (block) InterlockedExchange(&block->stop, 1);
        // Time to close the page and shut Chromium down; then the job ends whatever is left.
        child.End(2000);
        if (block) UnmapViewOfFile(block);
        for (HANDLE h : {map, pak, shared[0], shared[1]})
            if (h) CloseHandle(h);
        for (HANDLE h : files) CloseHandle(h);
        if (!run.empty()) RemoveRun(run);
    }

    template <typename F>
    void Locked(volatile LONG *sequence, F write) {
        InterlockedIncrement(sequence);
        write();
        InterlockedIncrement(sequence);
    }
};

Host::Host() = default;
Host::~Host() = default;

void Host::Stop() {
    if (!s_) return;
    // The page is closed first, and what it stores as it closes (shim.js sends it on pagehide) kept.
    s_->Thaw();
    InterlockedExchange(&s_->block->stop, 1);
    s_->child.End(2000);
    closingStored_ = Stored(&closingStorage_);
    s_.reset();
}

bool Host::Start(ID3D11Device *device, const Options &o, std::wstring *why) {
    Stop();
    if (!device || o.width <= 0 || o.height <= 0 || o.width > 16384 || o.height > 16384 || !std::isfinite(o.scale) || o.scale < .5f ||
        o.scale > 4)
        return Fail(why, L"invalid web wallpaper canvas");
    if (!webpak::IsPath(o.page) || o.page.size() >= ipc::kMaxEntryBytes) return Fail(why, L"the web wallpaper's page is no path");
    if (o.properties.size() > ipc::kMaxProperties) return Fail(why, L"the web wallpaper's properties are too long");
    if (o.scratch.empty()) return Fail(why, L"no directory for the web wallpaper to write in");
    if (o.files.size() > ipc::kMaxFiles) return Fail(why, L"the web wallpaper is given too many files");
    static_assert(ipc::kMaxStorage == kMaxStorage, "webhost.h and protocol.h agree on the storage's size");
    // Too much to give back is given as nothing: the page starts with an empty localStorage.
    const std::string &storage = o.storage.size() <= ipc::kMaxStorage ? o.storage : std::string("{}");
    auto s = std::make_unique<State>();
    s->device = device;
    device->GetImmediateContext(&s->context);
    s->width = o.width;
    s->height = o.height;
    // The library's files for the page, each open for reading only, which web.exe inherits.
    std::vector<uint64_t> sizes;
    for (const auto &[name, path] : o.files) {
        SECURITY_ATTRIBUTES inheritable{sizeof(inheritable), nullptr, TRUE};
        LARGE_INTEGER size{};
        HANDLE h = name.empty() || name.size() >= ipc::kMaxFileName
                       ? INVALID_HANDLE_VALUE
                       : CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, &inheritable, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE) return Fail(why, L"a file for the page cannot be opened: " + path);
        s->files.push_back(h);
        if (!GetFileSizeEx(h, &size)) return Fail(why, L"a file for the page cannot be read: " + path);
        sizes.push_back((uint64_t)size.QuadPart);
    }

    PSECURITY_DESCRIPTOR sd = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sandbox::SharedSddl().c_str(), SDDL_REVISION_1, &sd, nullptr))
        return Fail(why, L"cannot protect what web.exe shares");
    SECURITY_ATTRIBUTES sa{sizeof(sa), sd, TRUE};
    // The pack, checked here as well: a pack that is no pack, or lacks its page, never starts web.exe.
    SECURITY_ATTRIBUTES inherit{sizeof(inherit), nullptr, TRUE};
    s->pak = CreateFileW(o.pak.c_str(), GENERIC_READ, FILE_SHARE_READ, &inherit, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (s->pak == INVALID_HANDLE_VALUE) s->pak = nullptr;
    webpak::Index index;
    bool ok = s->pak && webpak::ReadIndex(s->pak, &index, why);
    if (ok && !webpak::Find(index, o.page)) ok = Fail(why, L"web.pak has no " + FromUtf8(o.page));
    if (!ok) {
        LocalFree(sd);
        return why && !why->empty() ? false : Fail(why, L"web.pak cannot be opened");
    }

    s->map = CreateFileMappingW(INVALID_HANDLE_VALUE, &sa, PAGE_READWRITE, 0, (DWORD)sizeof(ipc::Block), nullptr);
    if (s->map) s->block = static_cast<ipc::Block *>(MapViewOfFile(s->map, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(ipc::Block)));
    ComPtr<IDXGIDevice> dxgi;
    ComPtr<IDXGIAdapter> adapter;
    DXGI_ADAPTER_DESC ad{};
    ok = s->block && SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&dxgi))) && SUCCEEDED(dxgi->GetAdapter(&adapter)) &&
         SUCCEEDED(adapter->GetDesc(&ad));
    for (UINT i = 0; ok && i < ipc::kTextures; ++i) {
        D3D11_TEXTURE2D_DESC d{};
        d.Width = o.width;
        d.Height = o.height;
        d.MipLevels = d.ArraySize = 1;
        d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        d.SampleDesc.Count = 1;
        d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        d.MiscFlags = D3D11_RESOURCE_MISC_SHARED_NTHANDLE | D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX;
        ComPtr<IDXGIResource1> resource;
        ok = SUCCEEDED(device->CreateTexture2D(&d, nullptr, &s->texture[i])) && SUCCEEDED(s->texture[i].As(&resource)) &&
             SUCCEEDED(resource->CreateSharedHandle(&sa, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE, nullptr, &s->shared[i])) &&
             SUCCEEDED(s->texture[i].As(&s->mutex[i]));
    }
    if (ok) {
        D3D11_TEXTURE2D_DESC d{};
        s->texture[0]->GetDesc(&d);
        d.MiscFlags = 0;
        ok = SUCCEEDED(device->CreateTexture2D(&d, nullptr, &s->copy)) &&
             SUCCEEDED(device->CreateShaderResourceView(s->copy.Get(), nullptr, &s->view));
    }
    LocalFree(sd);
    if (!ok) return Fail(why, L"cannot create what web.exe shares");

    // Made in place, too large to build on the stack and copy; default-initialised, so that the
    // storage area, which the mapping gives zeroed, is touched only as far as it is written.
    ipc::Block &b = *new (s->block) ipc::Block;
    b.width = (uint32_t)o.width;
    b.height = (uint32_t)o.height;
    b.scale = o.scale;
    b.adapter = ad.AdapterLuid;
    b.flags = o.ignoreGpuBlocklist ? ipc::kIgnoreGpuBlocklist : 0;
    b.fps = std::clamp(o.fps, 1, ipc::kMaxFps);
    strncpy_s(b.entry, o.page.c_str(), _TRUNCATE);
    strncpy_s(b.locale, o.locale == kChinese ? kChinese : kEnglish, _TRUNCATE);
    const char *language = "en-us";
    for (const char *known : {"zh-chs", "zh-cht", "ja-jp"})
        if (o.language == known) language = known;
    strncpy_s(b.language, language, _TRUNCATE);
    b.fileCount = (uint32_t)s->files.size();
    for (size_t i = 0; i < s->files.size(); ++i) {
        b.files[i].handle = (uint64_t)(uintptr_t)s->files[i];
        b.files[i].size = sizes[i];
        strncpy_s(b.files[i].name, o.files[i].first.c_str(), _TRUNCATE);
    }
    b.propertiesBytes = (uint32_t)o.properties.size();
    memcpy(b.properties, o.properties.data(), o.properties.size());
    b.propertiesSequence = 2;
    b.storageBytes = (uint32_t)storage.size();
    memcpy(b.storage, storage.data(), storage.size());

    // The run's own directory, the only place the container may write. The serial tells runs started
    // within one tick apart.
    static std::atomic<unsigned> serial{0};
    s->run = o.scratch + Format(L"\\web-%lu-%llu-%u", GetCurrentProcessId(), GetTickCount64(), ++serial);
    std::error_code made;
    std::filesystem::create_directories(s->run, made);
    if (made) return Fail(why, L"the web wallpaper's directory cannot be made: " + s->run);

    sandbox::Options so;
    so.program = o.program.empty() ? Program() : o.program;
    so.arguments = Format(L"--al-block=%llu --al-textures=%llu,%llu --al-pak=%llu --al-cache=\"%s\"", (unsigned long long)(uintptr_t)s->map,
                          (unsigned long long)(uintptr_t)s->shared[0], (unsigned long long)(uintptr_t)s->shared[1],
                          (unsigned long long)(uintptr_t)s->pak, s->run.c_str());
    so.inherit = {s->map, s->shared[0], s->shared[1], s->pak};
    so.inherit.insert(so.inherit.end(), s->files.begin(), s->files.end());
    so.memory = o.memory;
    so.memoryForWholeJob = true;
    so.processes = std::max(1, o.processes);
    so.cpuPercent = std::clamp(o.cpuPercent, 0, 100);
    so.writable = {s->run};
    so.profile = L"AnimeLogon.Web";
    so.displayName = L"AnimeLogon Web Wallpaper";
    so.description = L"Isolated web wallpaper renderer";
    so.stationPrefix = L"AnimeLogonWeb";
    so.desktopPrefix = L"Web";
    so.aside = o.aside;
    s->limits = Format(L"up to %d processes, %llu MiB and %d%% of the processor", so.processes, so.memory >> 20,
                       so.cpuPercent ? so.cpuPercent : 100);
    if (!s->child.Start(so, why)) return false;
    s_ = std::move(s);
    if (!o.aside) s_->Arrived();
    return true;
}

Host::Arrival Host::Arrive(std::wstring *why) {
    if (!s_) return Arrival::Failed;
    if (!s_->child.Arriving()) return s_->child.process() ? Arrival::Here : Arrival::Failed;
    switch (s_->child.Arrive(why)) {
    case sandbox::Process::Arrival::Waiting: return Arrival::Waiting;
    case sandbox::Process::Arrival::Failed: return Arrival::Failed;
    default: break;
    }
    s_->Arrived();
    return Arrival::Here;
}

bool Host::Poll() {
    if (!s_) return false;
    bool held[ipc::kTextures]{};
    int newest = -1;
    for (UINT i = 0; i < ipc::kTextures; ++i) {
        held[i] = s_->mutex[i]->AcquireSync(1, 0) == S_OK;
        if (held[i] && s_->block->textureSequence[i] > s_->taken &&
            (newest < 0 || s_->block->textureSequence[i] > s_->block->textureSequence[newest]))
            newest = (int)i;
    }
    if (newest >= 0) {
        s_->context->CopyResource(s_->copy.Get(), s_->texture[newest].Get());
        s_->context->Flush();
        s_->taken = s_->block->textureSequence[newest];
        ++s_->frames;
    }
    for (UINT i = 0; i < ipc::kTextures; ++i)
        if (held[i]) s_->mutex[i]->ReleaseSync(0);
    return newest >= 0;
}

ID3D11ShaderResourceView *Host::View() const { return s_ && s_->frames ? s_->view.Get() : nullptr; }
ID3D11Texture2D *Host::Texture() const { return s_ && s_->frames ? s_->copy.Get() : nullptr; }
LONG Host::Frames() const { return s_ ? s_->frames : 0; }
bool Host::Drawing() const { return s_ && s_->block->state == ipc::kDrawing; }
bool Host::SoftwareFrames() const { return s_ && s_->block->softwareFrames > 0; }
int Host::width() const { return s_ ? s_->width : 0; }
int Host::height() const { return s_ ? s_->height : 0; }

bool Host::Pixels(std::vector<uint8_t> *bgra, std::wstring *why) const {
    if (!s_ || !s_->frames) return Fail(why, L"no web wallpaper frame");
    // One texture to read frames back through for the whole run: a frame the size of a large display
    // is some fifteen megabytes, too much to allocate again for each one a preview shows.
    if (!s_->staging) {
        D3D11_TEXTURE2D_DESC d{};
        s_->copy->GetDesc(&d);
        d.BindFlags = 0;
        d.MiscFlags = 0;
        d.Usage = D3D11_USAGE_STAGING;
        d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (FAILED(s_->device->CreateTexture2D(&d, nullptr, &s_->staging))) return Fail(why, L"no texture to read the frame back");
    }
    s_->context->CopyResource(s_->staging.Get(), s_->copy.Get());
    D3D11_MAPPED_SUBRESOURCE m{};
    if (FAILED(s_->context->Map(s_->staging.Get(), 0, D3D11_MAP_READ, 0, &m))) return Fail(why, L"the frame cannot be read back");
    const size_t row = (size_t)s_->width * 4;
    bgra->resize(row * s_->height);
    for (int y = 0; y < s_->height; ++y) memcpy(bgra->data() + (size_t)y * row, (uint8_t *)m.pData + (size_t)y * m.RowPitch, row);
    s_->context->Unmap(s_->staging.Get(), 0);
    // The page is opaque: what Chromium leaves in the alpha channel is not the picture's.
    for (size_t i = 3; i < bgra->size(); i += 4) (*bgra)[i] = 255;
    return true;
}

std::vector<uint8_t> Host::Bitmap(std::wstring *why) const {
    std::vector<uint8_t> pixels;
    if (!Pixels(&pixels, why)) return {};
    return bitmap::Build(s_->width, s_->height, pixels.data(), pixels.size());
}

std::wstring Host::Said() const {
    if (!s_) return {};
    const ipc::Block &b = *s_->block;
    return std::wstring(b.error, wcsnlen_s(b.error, std::size(b.error)));
}

Failure Host::Failed(std::wstring *why, unsigned heartbeatMs) {
    if (!s_) {
        Fail(why, L"web.exe is not running");
        return Failure::Exited;
    }
    if (s_->child.Arriving()) return Failure::None;
    const ipc::Block &b = *s_->block;
    auto said = [&](const std::wstring &fallback) {
        const std::wstring error(b.error, wcsnlen_s(b.error, std::size(b.error)));
        return error.empty() ? fallback : error;
    };
    const sandbox::JobEvents events = s_->child.Events();
    if (!s_->child.Running()) {
        Fail(why, said(L"web.exe ended (" + Hex(s_->child.ExitCode()) + L")"));
        return Failure::Exited;
    }
    if (b.state == ipc::kFailed) {
        Fail(why, said(L"web.exe could not show the page"));
        return Failure::Refused;
    }
    if (events.crashed) {
        Fail(why, L"one of web.exe's processes crashed (" + Hex(events.crashCode) + L")");
        return Failure::Crashed;
    }
    if (events.memoryLimit || events.processLimit) {
        Fail(why, events.memoryLimit ? L"web.exe reached its memory limit" : L"web.exe reached its process limit");
        return Failure::Limit;
    }
    if (b.gone) {
        Fail(why, said(L"the page's process ended"));
        return Failure::Gone;
    }
    if (b.unresponsive) {
        Fail(why, L"the page stopped answering");
        return Failure::Unresponsive;
    }
    const ULONGLONG now = GetTickCount64();
    // Frozen, it cannot beat; the watch starts afresh as it is resumed.
    if (s_->frozen) return Failure::None;
    if (b.heartbeat != s_->beat) {
        s_->beat = b.heartbeat;
        s_->beatAt = now;
    } else if (s_->beat && now - s_->beatAt > heartbeatMs) {
        Fail(why, L"web.exe stopped answering");
        return Failure::Stopped;
    }
    return Failure::None;
}

void Host::SetPaused(bool paused) {
    if (!s_) return;
    if (!paused) s_->Thaw();
    InterlockedExchange(&s_->block->paused, paused ? 1 : 0);
    s_->pausedAt = paused ? std::max<ULONGLONG>(GetTickCount64(), 1) : 0;
}

void Host::Tend(unsigned long long now) {
    // Half a second for web.exe to tell the page it is paused and stop drawing before it stops.
    constexpr ULONGLONG kFreezeAfterMs = 500;
    if (!s_ || !s_->pausedAt || s_->frozen || s_->unfreezable || s_->child.Arriving() || now - s_->pausedAt < kFreezeAfterMs) return;
    if (s_->child.Suspend(true)) {
        s_->frozen = true;
        return;
    }
    // Some of its processes could not be: those that were go on again, and it is not tried again.
    s_->child.Suspend(false);
    s_->unfreezable = true;
    ALOG(L"web: the paused page's processes could not be suspended; it is left paused");
}

bool Host::Frozen() const { return s_ && s_->frozen; }

bool Host::Loaded() const {
    if (!s_) return false;
    const LONG64 loaded = s_->block->loadedSequence;
    return loaded > 0 && s_->taken >= loaded;
}

void Host::SetFps(int fps) {
    if (s_) InterlockedExchange(&s_->block->fps, std::clamp(fps, 1, ipc::kMaxFps));
}

void Host::Pointer(uint32_t kind, float x, float y, float delta) {
    if (!s_ || !std::isfinite(x) || !std::isfinite(y)) return;
    ipc::Block &b = *s_->block;
    ipc::Pointer &p = b.pointer[b.pointerWritten % ipc::kMaxPointer];
    p.kind = kind;
    p.x = x;
    p.y = y;
    p.delta = std::isfinite(delta) ? delta : 0;
    InterlockedIncrement(&b.pointerWritten);
}

void Host::Spectrum(const float *levels) {
    if (!s_ || !levels) return;
    s_->Locked(&s_->block->spectrumSequence, [&] { std::copy(levels, levels + ipc::kSpectrumBands, s_->block->spectrum); });
}

void Host::SetProperties(const std::string &json) {
    if (!s_ || json.size() > ipc::kMaxProperties) return;
    s_->Locked(&s_->block->propertiesSequence, [&] {
        s_->block->propertiesBytes = (uint32_t)json.size();
        memcpy(s_->block->properties, json.data(), json.size());
    });
}

void Host::SetMedia(const std::string &json) {
    if (!s_ || json.size() > ipc::kMaxMedia || json == s_->media) return;
    s_->media = json;
    s_->Locked(&s_->block->mediaSequence, [&] {
        s_->block->mediaBytes = (uint32_t)json.size();
        memcpy(s_->block->media, json.data(), json.size());
    });
}

namespace {

template <typename... Args>
std::string Printed(const char *format, Args... args) {
    char text[64];
    snprintf(text, sizeof(text), format, args...);
    return text;
}

// `text` as a JSON string, quotes and all.
std::string JsonString(const std::wstring &text) {
    std::string out = "\"";
    for (const char c : ToUtf8(text)) {
        if (c == '"' || c == '\\') out += '\\', out += c;
        else if ((unsigned char)c < 0x20) out += Printed("\\u%04x", (unsigned)(unsigned char)c);
        else out += c;
    }
    return out + "\"";
}

std::string Base64(const std::vector<uint8_t> &bytes) {
    static const char kDigits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((bytes.size() + 2) / 3 * 4);
    for (size_t i = 0; i < bytes.size(); i += 3) {
        const uint32_t n = (uint32_t)bytes[i] << 16 | (i + 1 < bytes.size() ? (uint32_t)bytes[i + 1] << 8 : 0) |
                           (i + 2 < bytes.size() ? bytes[i + 2] : 0);
        out += kDigits[n >> 18 & 63];
        out += kDigits[n >> 12 & 63];
        out += i + 1 < bytes.size() ? kDigits[n >> 6 & 63] : '=';
        out += i + 2 < bytes.size() ? kDigits[n & 63] : '=';
    }
    return out;
}

std::string ColourHex(double r, double g, double b) {
    auto c = [](double v) { return (unsigned)std::lround(std::clamp(v, 0.0, 255.0)); };
    return Printed("\"#%02x%02x%02x\"", c(r), c(g), c(b));
}

}  // namespace

std::string Playing::Json(bool enabled, const data::Media &media, const data::Picture &cover, unsigned long long now) {
    if (!enabled) return R"({"enabled":false})";
    const int state = media.state == data::MediaState::Playing ? 1 : media.state == data::MediaState::Paused ? 2 : 0;
    // Where it has got to now: on from where it was read, at its rate, while it plays.
    double position = media.position;
    if (state == 1 && media.at && now > media.at) position += (double)(now - media.at) / 1e7 * media.rate;
    if (media.duration > 0) position = std::min(position, media.duration);
    std::string out = "{\"enabled\":true,\"state\":" + std::to_string(state);
    out += ",\"title\":" + JsonString(media.title) + ",\"artist\":" + JsonString(media.artist);
    out += ",\"albumTitle\":" + JsonString(media.album) + ",\"albumArtist\":" + JsonString(media.artist);
    out += ",\"subTitle\":\"\",\"genres\":\"\",\"contentType\":\"music\"";
    out += Printed(",\"position\":%.3f,\"duration\":%.3f", std::max(0.0, position), std::max(0.0, media.duration));
    // The cover, made again only when it changes: a PNG at most 256 pixels a side, and its average
    // colour with a darker, a lighter and one to write over it.
    const uint64_t id = cover.has() ? cover.id : 0;
    if (id != coverId_ || (id && thumbnail_.empty())) {
        coverId_ = id;
        thumbnail_.clear();
        if (cover.has() && cover.bgra->size() >= (size_t)cover.width * cover.height * 4) {
            const int side = std::max(cover.width, cover.height);
            const double shrink = side > 256 ? 256.0 / side : 1.0;
            const int w = std::max(1, (int)std::lround(cover.width * shrink)), h = std::max(1, (int)std::lround(cover.height * shrink));
            std::vector<uint8_t> shrunk((size_t)w * h * 4);
            double sum[3] = {0, 0, 0};
            for (int y = 0; y < h; ++y)
                for (int x = 0; x < w; ++x) {
                    const uint8_t *from = cover.bgra->data() + ((size_t)std::min(cover.height - 1, (int)(y / shrink)) * cover.width +
                                                                std::min(cover.width - 1, (int)(x / shrink))) * 4;
                    std::copy(from, from + 4, shrunk.data() + ((size_t)y * w + x) * 4);
                    for (int k = 0; k < 3; ++k) sum[k] += from[k];
                }
            std::vector<uint8_t> png;
            std::wstring why;
            if (image::EncodePng(w, h, shrunk.data(), shrunk.size(), &png, &why)) {
                const double n = (double)w * h, b = sum[0] / n, g = sum[1] / n, r = sum[2] / n;
                const bool light = 0.2126 * r + 0.7152 * g + 0.0722 * b > 140;
                thumbnail_ = ",\"thumbnail\":\"data:image/png;base64," + Base64(png) + "\"";
                thumbnail_ += ",\"primaryColor\":" + ColourHex(r, g, b) + ",\"secondaryColor\":" + ColourHex(r * .6, g * .6, b * .6);
                thumbnail_ += ",\"tertiaryColor\":" + ColourHex(r + (255 - r) * .4, g + (255 - g) * .4, b + (255 - b) * .4);
                thumbnail_ += ",\"textColor\":" + std::string(light ? "\"#000000\"" : "\"#ffffff\"");
                thumbnail_ += ",\"highContrastColor\":" + std::string(light ? "\"#000000\"" : "\"#ffffff\"");
            }
        }
    }
    out += thumbnail_.empty() ? ",\"thumbnail\":\"\"" : thumbnail_;
    return out + "}";
}

bool Host::Stored(std::string *json) {
    if (!s_) {
        if (!closingStored_) return false;
        closingStored_ = false;
        *json = std::move(closingStorage_);
        return true;
    }
    const ipc::Block &b = *s_->block;
    for (int attempt = 0; attempt < 4; ++attempt) {
        const LONG before = b.storageSequence;
        // Nothing new since the last call (or what web.exe wrote before it started: the parent's own).
        if (before == s_->storageTaken || before == 0) return false;
        if (before & 1) continue;
        MemoryBarrier();
        const uint32_t n = std::min<uint32_t>(b.storageBytes, ipc::kMaxStorage);
        json->assign(b.storage, n);
        MemoryBarrier();
        if (b.storageSequence == before) {
            s_->storageTaken = before;
            return true;
        }
    }
    return false;
}

size_t TakeSound(const float *ring, size_t ringFrames, long long written, unsigned long long *read, float *out, size_t frames) {
    if (!ringFrames) return 0;
    // Counted without sign from here on, so that no index can come out below the ring.
    const unsigned long long now = written < 0 ? 0 : (unsigned long long)written;
    if (now < *read) {
        // The count went back: nothing between, and reading goes on from where it says it is.
        *read = now;
        return 0;
    }
    // Sound the ring has already overwritten is lost; what is left starts at the oldest kept.
    if (now - *read > ringFrames) *read = now - ringFrames;
    const size_t n = (size_t)std::min<unsigned long long>(now - *read, frames);
    for (size_t i = 0; i < n; ++i) {
        const float *from = ring + (size_t)((*read + i) % ringFrames) * 2;
        out[i * 2] = from[0];
        out[i * 2 + 1] = from[1];
    }
    *read += n;
    return n;
}

size_t Host::Audio(float *out, size_t frames) {
    if (!s_) return 0;
    static_assert(ipc::kRingChannels == 2, "TakeSound reads stereo frames");
    // Read once: web.exe may change it at any time.
    const LONG64 written = s_->block->audioWritten;
    return TakeSound(s_->block->audio, ipc::kRingFrames, written, &s_->audioRead, out, frames);
}

void Host::Discard() {
    if (!s_) return;
    const LONG64 written = s_->block->audioWritten;
    s_->audioRead = written < 0 ? 0 : (unsigned long long)written;
}

int Host::Rate() const { return s_ ? s_->block->audioRate : 0; }
bool Host::Listens() const { return s_ && s_->block->listens; }

namespace {

struct Weight {
    int bin;       // of a 2048-point transform at 48 kHz
    float weight;  // for an amplitude of 1
};
const std::vector<Weight> kHeard[kSpectrumBands / 2] = {
#include "hearing.inc"
};

}  // namespace

void Hearing::Levels(const float *samples, size_t count, float rate, float *levels) {
    constexpr size_t n = kHearingSamples;
    re_.assign(n, 0.0f);
    im_.assign(n, 0.0f);
    const size_t take = std::min(count, n);
    for (size_t i = 0; i < take; ++i) re_[n - take + i] = samples[count - take + i];
    spectrum::Transform(re_, im_);
    // A full-scale sine's bin reads 1. A device at another rate than 48 kHz has its bins elsewhere:
    // each weight goes to the bin nearest its frequency.
    const float amplitude = 2.0f / (float)n, rebin = rate > 0.0f ? 48000.0f / rate : 1.0f;
    for (size_t b = 0; b < kSpectrumBands / 2; ++b) {
        float level = 0.0f;
        for (const Weight &w : kHeard[b]) {
            const size_t k = (size_t)std::lround((float)w.bin * rebin);
            if (k == 0 || k > n / 2) continue;
            level = std::max(level, w.weight * std::sqrt(re_[k] * re_[k] + im_[k] * im_[k]) * amplitude);
        }
        levels[b] = level;
    }
}

bool Hearing::Hear(const float *left, const float *right, size_t count, float rate, unsigned long long now, float *levels) {
    if (given_ && now - givenAt_ < 31) return false;
    given_ = true;
    givenAt_ = now;
    Levels(left, count, rate, levels);
    Levels(right, count, rate, levels + kSpectrumBands / 2);
    return true;
}

bool HasContent(const std::vector<uint8_t> &bmp, int width, int height) {
    if (width <= 0 || height <= 0 || bmp.size() < bitmap::kHeaderBytes + (size_t)width * height * 4) return false;
    const uint8_t *px = bmp.data() + bitmap::kHeaderBytes;
    const uint8_t *first = px;
    for (int y = 0; y < 36; ++y)
        for (int x = 0; x < 64; ++x) {
            const uint8_t *p = px + ((size_t)((y * 2 + 1) * height / 72) * width + (size_t)((x * 2 + 1) * width / 128)) * 4;
            for (int c = 0; c < 3; ++c)
                if (std::abs(p[c] - first[c]) > 8) return true;
        }
    return false;
}

Sight::Saw Sight::Look(const Host &host, unsigned long long now, std::vector<uint8_t> *bitmap, unsigned long long everyMs) {
    const long frames = host.Frames();
    if (frames <= 0) return Saw::Nothing;
    if (!first_) first_ = now;
    if (!host.Loaded() && now - first_ < kLoadMs) return Saw::Nothing;
    if (frames == lookedFrames_ || now - looked_ < everyMs) return Saw::Nothing;
    looked_ = now;
    lookedFrames_ = frames;
    std::wstring ignored;
    std::vector<uint8_t> bmp = host.Bitmap(&ignored);
    if (bmp.empty()) return Saw::Nothing;
    Saw saw = Saw::Content;
    if (HasContent(bmp, host.width(), host.height())) {
        if (!content_) content_ = now;
    } else {
        saw = Saw::OneColour;
        uint32_t c = 0;
        memcpy(&c, bmp.data() + bitmap::kHeaderBytes, 3);
        if (!seen_ || c != colour_) colour_ = c, steady_ = now;
        seen_ = true;
    }
    if (bitmap) *bitmap = std::move(bmp);
    return saw;
}

bool Sight::Steady(unsigned long long now) const { return !content_ && seen_ && now - steady_ >= kSteadyMs; }

std::vector<Region> Host::Regions() const {
    std::vector<Region> out;
    if (!s_) return out;
    const ipc::Block &b = *s_->block;
    for (int attempt = 0; attempt < 4; ++attempt) {
        const LONG before = b.regionsSequence;
        if (before & 1) continue;
        MemoryBarrier();
        const uint32_t n = std::min<uint32_t>(b.regionCount, ipc::kMaxRegions);
        out.clear();
        for (uint32_t i = 0; i < n; ++i) {
            const ipc::Region &r = const_cast<const ipc::Region &>(b.regions[i]);
            out.push_back({r.x, r.y, r.width, r.height});
        }
        MemoryBarrier();
        if (b.regionsSequence == before) return out;
    }
    return {};
}

}  // namespace animelogon::web
