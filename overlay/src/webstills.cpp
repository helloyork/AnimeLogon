#include "webstills.h"

#include <algorithm>
#include <thread>

#include "animelogon/i18n.h"
#include "animelogon/library.h"
#include "animelogon/log.h"
#include "animelogon/secure.h"
#include "animelogon/text.h"
#include "animelogon/wallpaper.h"
#include "animelogon/websettings.h"
#include "scenestills.h"

using namespace animelogon;

WebStills::WebStills() = default;
WebStills::~WebStills() { host_.reset(); }

void WebStills::Stop() {
    // Chromium is given up to two seconds to close the page; the overlay does not wait for it.
    if (host_) std::thread([h = std::move(host_)]() mutable { h.reset(); }).detach();
    sight_ = web::Sight();
    latest_.clear();
}

bool WebStills::Want(const plan::Plan &plan, ID3D11Device *device) {
    const plan::Wallpaper *w = nullptr;
    RECT canvas{};
    for (const plan::Display &d : plan.displays) {
        const plan::Wallpaper &dw = d.wallpaper;
        if (dw.source == plan::Source::Web && !dw.ownStill.empty() && dw.path != dw.ownStill && !failed_.count(dw.ownStill)) {
            w = &dw;
            canvas = d.canvas;
            break;
        }
    }
    if (!w) {
        // The values changed again while it was drawn, or the theme is no longer shown.
        Stop();
        return false;
    }
    if (host_ && path_ == w->ownStill) return true;
    Stop();
    // Settings being tried out: the background keeps what it shows until they have been left alone.
    if (device && !pace_.Due(w->ownStill, GetTickCount64())) return true;
    path_ = w->ownStill;
    id_ = w->id;
    // Without a device now, the bake goes ahead with still.bmp; the still is drawn next time.
    if (!device) return false;
    if (w->sceneWidth <= 0 || w->sceneHeight <= 0) {
        Fail(L"its still.bmp has no size");
        return false;
    }
    std::wstring why;
    std::vector<uint8_t> bytes;
    websettings::Document doc;
    if (!secure::ReadFileBytes(w->webSettings, &bytes, websettings::kMaxBytes) ||
        !websettings::Parse(std::string_view((const char *)bytes.data(), bytes.size()), &doc, &why)) {
        Fail(why.empty() ? L"settings.xml cannot be read" : why);
        return false;
    }
    // At still.bmp's size, laid out as the import laid it out: as on a display of the system's scaling
    // at the canvas's size.
    const int canvasW = std::max(1, (int)(canvas.right - canvas.left));
    const double fit = std::min(1.0, (double)w->sceneWidth / canvasW);
    web::Options o;
    o.pak = w->webPak;
    o.page = ToUtf8(w->webEntry);
    o.properties = websettings::Properties(doc, w->values, web::PageFileUrl);
    o.files = web::PageFiles(doc, w->values);
    o.scratch = library::Dir() + L"\\web-runs";
    CreateDirectoryW(o.scratch.c_str(), nullptr);
    o.width = w->sceneWidth;
    o.height = w->sceneHeight;
    o.scale = std::clamp((float)(std::max(1u, GetDpiForSystem()) / 96.0 * fit), 0.5f, 4.0f);
    const i18n::Lang lang = i18n::Preferred();
    o.locale = lang == i18n::Lang::ZhHans || lang == i18n::Lang::ZhHant ? web::kChinese : web::kEnglish;
    o.language = web::PageLanguage(lang);
    auto host = std::make_unique<web::Host>();
    if (!host->Start(device, o, &why)) {
        Fail(L"web.exe could not start: " + why);
        return false;
    }
    host_ = std::move(host);
    started_ = GetTickCount64();
    return true;
}

bool WebStills::Tick(bool allowed) {
    if (!host_) return false;
    if (!allowed) {
        Stop();
        ALOG(L"web: the still of %s with its theme's values waits for the desktop", id_.c_str());
        return false;
    }
    const ULONGLONG now = GetTickCount64();
    std::wstring why;
    // Chromium's first start on a machine takes a while to answer.
    if (host_->Failed(&why, 5000) != web::Failure::None) {
        Fail(why);
        return false;
    }
    host_->Poll();
    // A frame with something on it is kept; one of a single colour only until one has come.
    std::vector<uint8_t> bmp;
    const web::Sight::Saw saw = sight_.Look(*host_, now, &bmp, web::Sight::kStillLookMs);
    if (saw == web::Sight::Saw::Content || (saw == web::Sight::Saw::OneColour && !sight_.content())) latest_ = std::move(bmp);
    // Its first frame with something on it once it has loaded, as the import's still is.
    const bool settled = sight_.content() || sight_.Steady(now);
    if (!settled && now - started_ < kGiveUpMs) return false;
    if (latest_.empty()) {
        const std::wstring said = host_->Said();
        Fail(L"the page drew nothing in fifteen seconds" + (said.empty() ? std::wstring() : L" (" + said + L")"));
        return false;
    }
    const std::wstring dir = StillsDir();
    DWORD e = secure::IsTrustedDirectory(dir, &why) ? ERROR_SUCCESS : secure::SecureDirectory(dir);
    if (e == ERROR_SUCCESS) e = secure::WriteBytes(path_, latest_.data(), latest_.size());
    if (e != ERROR_SUCCESS) {
        Fail(Format(L"it could not be written (%lu)", e));
        return false;
    }
    // A theme keeps one still: the one for its values now.
    const std::wstring name = path_.substr(path_.find_last_of(L'\\') + 1);
    KeepOnlyStill(path_);
    ALOG(L"web: %s drawn with its theme's values as %s in %llu ms%s", id_.c_str(), name.c_str(), now - started_,
         settled ? L"" : L" (the last frame it drew)");
    Stop();
    return true;
}

void WebStills::Fail(const std::wstring &why) {
    Stop();
    failed_.insert(path_);
    ALOG(L"web: the still of %s with its theme's values could not be drawn (%s); its own still.bmp stands in", id_.c_str(),
         why.c_str());
}
