// The theme page's command that makes a theme's preview -- its cover picture and its clip
// (themepreview.h) -- into a folder the person picks. Host's members for it, apart from host.cpp.
#include "host.h"

#include <shlobj.h>
#include <shobjidl.h>
#include <knownfolders.h>

#include "animelogon/i18n.h"
#include "animelogon/log.h"
#include "animelogon/resolve.h"

using Microsoft::WRL::ComPtr;
using namespace animelogon;

namespace app {

namespace {

// A folder the person picks, starting where they last picked one for a preview (else their Videos
// folder); empty when they pick none.
std::wstring PickFolder(HWND owner, const std::wstring &title) {
    // Its own memory of where it was last, apart from the program's other file dialogs.
    static constexpr GUID kClient = {0x5f1d0c62, 0x8f3a, 0x4c0e, {0x9b, 0x1e, 0x2d, 0x6a, 0x41, 0x7c, 0x93, 0x05}};
    ComPtr<IFileOpenDialog> dialog;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) return L"";
    FILEOPENDIALOGOPTIONS options = 0;
    dialog->GetOptions(&options);
    dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST | FOS_NOCHANGEDIR);
    dialog->SetClientGuid(kClient);
    dialog->SetTitle(title.c_str());
    ComPtr<IShellItem> videos;
    if (SUCCEEDED(SHGetKnownFolderItem(FOLDERID_Videos, KF_FLAG_DEFAULT, nullptr, IID_PPV_ARGS(&videos))))
        dialog->SetDefaultFolder(videos.Get());
    ComPtr<IShellItem> picked;
    wchar_t *path = nullptr;
    if (FAILED(dialog->Show(owner)) || FAILED(dialog->GetResult(&picked)) ||
        FAILED(picked->GetDisplayName(SIGDN_FILESYSPATH, &path)) || !path)
        return L"";
    std::wstring folder = path;
    CoTaskMemFree(path);
    return folder;
}

}  // namespace

std::wstring Host::PreviewLabel() const { return i18n::Tr("busy.previewing", {{L"name", previewName_}}); }

void Host::ExportPreview(const std::wstring &id) {
    if (RefuseWhileBusy()) return;
    const ThemeEntry *e = library_.Entry(id);
    if (!e) return;
    // The page offers it for neither; asked anyway, it says why.
    switch (themepreview::RefusalFor(library_.settings(), id, DiskStore())) {
    case themepreview::Refusal::Scene: Problem(i18n::Tr("preview.error.scene")); return;
    case themepreview::Refusal::Plugin: Problem(i18n::Tr("preview.error.plugin")); return;
    case themepreview::Refusal::Missing: Problem(i18n::Tr("export.error.theme")); return;
    case themepreview::Refusal::None: break;
    }
    const std::wstring name = e->builtIn ? i18n::Label(e->name) : e->name;
    const std::wstring folder = PickFolder(hwnd_, i18n::Tr("preview.pick_folder"));
    if (folder.empty() || RefuseWhileBusy()) return;
    themepreview::NamesIn(folder, name, &previewCover_, &previewClip_);
    previewName_ = name;
    previewFolder_ = folder;
    previewMade_ = themepreview::Made{};
    previewPermille_ = 0;
    exportCancel_ = false;
    exporting_ = true;
    previewing_ = true;
    Busy(PreviewLabel(), 0);
    ALOG(L"preview: %s to %s and %s", id.c_str(), previewCover_.c_str(), previewClip_.c_str());
    // The theme as it is now: the settings are copied, and the stores are only read.
    previewer_ = std::thread([this, id, settings = library_.settings(), cover = previewCover_, clip = previewClip_] {
        themepreview::Made made = themepreview::MakeApart(settings, id, cover, clip, exportCancel_, [this](double f) {
            const int permille = (int)(f * 1000);
            // The bar moves by whole percents.
            if (permille / 10 != previewPermille_.exchange(permille) / 10) PostMessageW(hwnd_, kPreviewProgress, 0, 0);
        });
        previewMade_ = std::move(made);
        PostMessageW(hwnd_, kPreviewDone, 0, 0);
    });
}

void Host::FinishPreview() {
    if (previewer_.joinable()) previewer_.join();
    exporting_ = false;
    previewing_ = false;
    Busy(L"", 0);
    const themepreview::Made &made = previewMade_;
    if (made.cancelled || (exportCancel_.load() && !made.ok)) {
        ALOG(L"preview: cancelled");
        Toast(i18n::Tr("msg.preview_cancelled"));
    } else if (made.ok) {
        ALOG(L"preview: written, a %.2f s clip%s, encoded on the %s", made.seconds, made.sound ? L" with sound" : L"",
             made.hardware ? L"graphics card" : L"processor");
        Toast(i18n::Tr("msg.preview_exported", {{L"path", previewFolder_}}));
    } else {
        Problem(made.error.empty() ? i18n::Tr("preview.error.failed") : made.error);
    }
}

}  // namespace app
