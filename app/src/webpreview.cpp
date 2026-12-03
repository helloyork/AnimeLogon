#include "webpreview.h"

#include <windows.h>
#include <dxgi.h>

#include <algorithm>
#include <thread>

#include "animelogon/i18n.h"
#include "animelogon/log.h"
#include "animelogon/secure.h"
#include "animelogon/text.h"
#include "staging.h"

using Microsoft::WRL::ComPtr;
using namespace animelogon;
namespace ws = animelogon::websettings;

namespace app {

namespace {

// How long web.exe's main thread may stay silent: Chromium's first start on a machine takes a while.
constexpr unsigned kHeartbeatMs = 5000;
// How long the page has to draw its first frame before the preview shows the still instead.
constexpr unsigned long long kFirstFrameMs = 20000;

}  // namespace

WebPreview::~WebPreview() { Close(); }

bool WebPreview::Open(const WallpaperInfo &wallpaper, const ws::Document &document, const ws::Values &values, int width,
                      int height, float scale, std::wstring *why) {
    Close();
    if (wallpaper.kind != WallpaperKind::Web || wallpaper.webPakPath.empty()) return *why = L"not a web wallpaper", false;
    // A device of its own, as the import's trial has: Windows' software device cannot share textures
    // with the sandbox.
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
                                 D3D11_SDK_VERSION, &device_, nullptr, nullptr)))
        return *why = L"no graphics device", false;
    ComPtr<IDXGIDevice> dxgi;
    ComPtr<IDXGIAdapter> adapter;
    DXGI_ADAPTER_DESC description{};
    if (FAILED(device_.As(&dxgi)) || FAILED(dxgi->GetAdapter(&adapter)) || FAILED(adapter->GetDesc(&description)) ||
        (description.VendorId == 0x1414 && description.DeviceId == 0x8c)) {
        device_.Reset();
        return *why = L"only the Basic Render Driver", false;
    }
    // The run's own directory, on the install drive where there is room for it there, as the import's.
    scratch_ = staging::NewImportDir(true);
    if (scratch_.empty()) {
        device_.Reset();
        return *why = L"no directory to run in", false;
    }
    web::Options options;
    options.pak = wallpaper.webPakPath;
    options.page = ToUtf8(wallpaper.webEntry);
    options.properties = ws::Properties(document, values, web::PageFileUrl);
    options.files = web::PageFiles(document, values);
    options.scratch = scratch_;
    options.width = width;
    options.height = height;
    options.scale = scale;
    options.fps = kFps;
    const i18n::Lang lang = i18n::Current();
    options.locale = lang == i18n::Lang::ZhHans || lang == i18n::Lang::ZhHant ? web::kChinese : web::kEnglish;
    host_ = std::make_unique<web::Host>();
    if (!host_->Start(device_.Get(), options, why)) {
        Close();
        return false;
    }
    document_ = document;
    values_ = values;
    files_ = options.files;
    width_ = width;
    height_ = height;
    scale_ = scale;
    started_ = GetTickCount64();
    sent_ = -1;
    down_ = inside_ = failed_ = false;
    return true;
}

void WebPreview::Close() {
    if (!host_ && scratch_.empty()) return;
    // Ending web.exe waits for its processes; the window does not.
    std::thread([host = std::move(host_), device = std::move(device_), scratch = std::move(scratch_)]() mutable {
        if (host) host->Stop();
        host.reset();
        device.Reset();
        if (!scratch.empty()) secure::RemoveTree(scratch);
    }).detach();
    host_.reset();
    device_.Reset();
    scratch_.clear();
}

bool WebPreview::SetValues(const ws::Values &values) {
    if (!host_ || values == values_) return true;
    if (web::PageFiles(document_, values) != files_) return false;
    // Only the properties whose value changed, as Wallpaper Engine gives a page a change.
    ws::Document changed;
    for (const ws::Setting &s : document_.settings)
        if (s.kind != ws::Kind::Note && ws::ValueOf(s, values) != ws::ValueOf(s, values_)) changed.settings.push_back(s);
    values_ = values;
    if (!changed.settings.empty()) host_->SetProperties(ws::Properties(changed, values, web::PageFileUrl));
    return true;
}

void WebPreview::Point(float x, float y, bool down) {
    if (!host_ || failed_) return;
    if (x < 0 || y < 0 || x > 1 || y > 1) {
        if (down_) host_->Pointer(web::kPointerUp, -1, -1);
        if (inside_) host_->Pointer(web::kPointerLeave, 0, 0);
        inside_ = down_ = false;
        return;
    }
    const float cx = x * width_ / scale_, cy = y * height_ / scale_;
    inside_ = true;
    host_->Pointer(web::kPointerMove, cx, cy);
    if (down != down_) host_->Pointer(down ? web::kPointerDown : web::kPointerUp, cx, cy);
    down_ = down;
}

bool WebPreview::Frame(std::vector<uint8_t> *bitmap, bool *fresh, std::wstring *why) {
    *fresh = false;
    if (!host_ || failed_) return false;
    host_->Poll();
    const LONG frames = host_->Frames();
    if (frames <= 0) return false;
    if (frames == sent_) return true;
    std::vector<uint8_t> bmp = host_->Bitmap(why);
    if (bmp.empty()) return false;
    *bitmap = std::move(bmp);
    sent_ = frames;
    *fresh = true;
    return true;
}

bool WebPreview::Failed(std::wstring *why) {
    if (failed_) return *why = why_, true;
    if (!host_) return *why = L"web.exe is not running", true;
    std::wstring said;
    if (host_->Failed(&said, kHeartbeatMs) != web::Failure::None) {
        failed_ = true;
    } else if (!host_->Drawing() && GetTickCount64() - started_ > kFirstFrameMs) {
        failed_ = true;
        said = L"the page drew nothing in time";
    }
    if (failed_) why_ = *why = said;
    return failed_;
}

std::vector<float> WebPreview::Regions() const {
    std::vector<float> out;
    if (!host_ || width_ <= 0 || height_ <= 0) return out;
    for (const web::Region &r : host_->Regions()) {
        out.push_back(r.x * scale_ / width_);
        out.push_back(r.y * scale_ / height_);
        out.push_back((r.x + r.width) * scale_ / width_);
        out.push_back((r.y + r.height) * scale_ / height_);
    }
    return out;
}

}  // namespace app
