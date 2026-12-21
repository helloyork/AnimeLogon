// The stores in a plain directory, for the tests and the developer tools: what store::Disk()
// and DiskStore() do, without administrators, ACLs or trust checks. The settings app uses
// these only in a sandbox (paths.h), on the sandbox's own copy.
#pragma once

#include <windows.h>

#include <cwchar>
#include <memory>
#include <string>
#include <vector>

#include "animelogon/alc.h"
#include "animelogon/components.h"
#include "animelogon/resolve.h"
#include "animelogon/secure.h"
#include "animelogon/skin.h"
#include "animelogon/text.h"
#include "animelogon/theme.h"
#include "animelogon/wallpaper.h"

#include "store.h"

namespace scratch {

inline bool WriteFileBytes(const std::wstring &path, const void *bytes, size_t size) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    const auto *p = static_cast<const uint8_t *>(bytes);
    bool ok = true;
    for (size_t done = 0; ok && done < size;) {
        const DWORD want = (DWORD)(size - done > (1u << 24) ? (1u << 24) : size - done);
        DWORD wrote = 0;
        ok = WriteFile(h, p + done, want, &wrote, nullptr) && wrote == want;
        done += wrote;
    }
    return CloseHandle(h) && ok;
}

inline std::string ReadText(const std::wstring &path, size_t limit) {
    std::vector<uint8_t> bytes;
    animelogon::secure::ReadFileBytes(path, &bytes, limit);
    return std::string(bytes.begin(), bytes.end());
}

// Writes as store::Disk() does, into a directory of its own.
class PlainTarget : public store::Target {
public:
    explicit PlainTarget(std::wstring root) : root_(std::move(root)) { CreateDirectoryW(root_.c_str(), nullptr); }
    std::wstring Root() const override { return root_; }
    bool Ready(std::wstring *) const override { return true; }
    bool Trusted(const std::wstring &file, std::wstring *why) const override {
        const DWORD a = GetFileAttributesW(file.c_str());
        if (a == INVALID_FILE_ATTRIBUTES || (a & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY))) {
            if (why) *why = L"is not a plain file";
            return false;
        }
        return true;
    }
    DWORD MakeDirectory(const std::wstring &dir) const override {
        return CreateDirectoryW(dir.c_str(), nullptr) || GetLastError() == ERROR_ALREADY_EXISTS ? ERROR_SUCCESS
                                                                                                : GetLastError();
    }
    DWORD WriteBytes(const std::wstring &file, const void *bytes, size_t size) const override {
        if (failOn_ && file.size() >= wcslen(failOn_) &&
            file.compare(file.size() - wcslen(failOn_), wcslen(failOn_), failOn_) == 0)
            return ERROR_DISK_FULL;
        return WriteFileBytes(file, bytes, size) ? ERROR_SUCCESS : ERROR_WRITE_FAULT;
    }
    DWORD CopyInto(HANDLE source, const std::wstring &file) const override {
        std::vector<uint8_t> bytes;
        if (!animelogon::secure::ReadHandleBytes(source, &bytes, (size_t)1 << 30)) return ERROR_READ_FAULT;
        return WriteBytes(file, bytes.data(), bytes.size());
    }
    DWORD RemoveTree(const std::wstring &dir) const override { return animelogon::secure::RemoveTree(dir); }
    // settings.ini beside the stores, as the tests and the developer tools lay them out.
    bool ReadSettings(animelogon::Settings *out) const override {
        const std::string text = ReadText(root_ + L"\\settings.ini", animelogon::kMaxSettingsBytes);
        std::vector<std::wstring> problems;
        *out = animelogon::ParseSettings(animelogon::FromUtf8(text), &problems);
        return text.empty() || problems.empty() ||
               (problems.size() == 1 && problems.front().find(L"no valid theme") != std::wstring::npos);
    }

    // Makes every write of a file whose name ends so fail, to see a command undo itself.
    void FailWritesOf(const wchar_t *suffix) { failOn_ = suffix; }

private:
    std::wstring root_;
    const wchar_t *failOn_ = nullptr;
};

// Reads the stores under a target's root as the overlay and the settings app read the real
// ones, without the trust checks.
class ScratchStore : public animelogon::ThemeStore {
public:
    explicit ScratchStore(const store::Target &t) : t_(t) {}
    bool LoadTheme(const std::wstring &id, animelogon::theme::Theme *out, std::wstring *why) const override {
        using namespace animelogon;
        if (id == kDefaultTheme) return *out = theme::Default(), true;
        return theme::Parse(ReadText(store::In(t_, ThemeFilePath(id)), theme::kMaxBytes), theme::Form::Installed, out, why);
    }
    bool LoadWallpaper(const std::wstring &id, animelogon::WallpaperInfo *info, std::wstring *why) const override {
        using namespace animelogon;
        if (!ParseWallpaperInfo(FromUtf8(ReadText(store::In(t_, WallpaperInfoPath(id)), 64 * 1024)), info, why))
            return false;
        info->id = id;
        if (info->kind == WallpaperKind::Scene) {
            info->scenePath = store::In(t_,WallpaperDir(id))+L"\\scene.xml";
            info->imagePath = store::In(t_,WallpaperDir(id))+L"\\still.bmp";
            if (info->sceneVideo) info->videoPath = store::In(t_,WallpaperVideoPath(id));
        } else if (info->kind == WallpaperKind::Web) {
            info->imagePath = store::In(t_, WallpaperStillPath(id));
            info->webPakPath = store::In(t_, WallpaperWebPakPath(id));
            info->webSettingsPath = store::In(t_, WallpaperWebSettingsPath(id));
        } else if (info->kind == WallpaperKind::Image && !info->hdr.empty()) {
            info->hdrPath = store::In(t_, WallpaperHdrImagePath(id));
            info->imagePath = store::In(t_, WallpaperStillPath(id));
        } else if (info->kind == WallpaperKind::Image) info->imagePath = store::In(t_, WallpaperImagePath(id));
        else if (HdrVideoOf(*info) != HdrTransfer::None) {
            // An HDR video: its hdr.mp4, and this machine's SDR copy and still where they are there.
            info->hdrVideoPath = store::In(t_, WallpaperHdrVideoPath(id));
            const std::wstring fallback = store::In(t_, WallpaperFallbackPath(id)), still = store::In(t_, WallpaperStillPath(id));
            if (GetFileAttributesW(fallback.c_str()) != INVALID_FILE_ATTRIBUTES) info->fallbackPath = fallback;
            if (GetFileAttributesW(still.c_str()) != INVALID_FILE_ATTRIBUTES) info->stillPath = info->imagePath = still;
        }
        else info->videoPath = store::In(t_, WallpaperVideoPath(id));
        if ((info->kind == WallpaperKind::Video || info->sceneVideo) && info->hasAudio) info->audioPath = store::In(t_, WallpaperAudioPath(id));
        return true;
    }
    bool LoadComponent(const std::wstring &id, animelogon::skin::Skin *out, std::wstring *why) const override {
        using namespace animelogon;
        if (BuiltInComponent(id, out)) return true;
        const std::wstring alcPath = store::In(t_, ComponentAlcPath(id));
        if (GetFileAttributesW(alcPath.c_str()) != INVALID_FILE_ATTRIBUTES) {
            auto parsed = std::make_shared<alc::Component>();
            std::wstring reason;
            if (!alc::Parse(ReadText(alcPath, alc::kMaxBytes), parsed.get(), &reason)) return why && (*why = reason, false);
            *out = skin::FromFormat2(std::move(parsed), store::In(t_, ComponentDir(id)));
            return true;
        }
        return skin::Parse(ReadText(store::In(t_, ComponentFilePath(id)), 64 * 1024), out, why);
    }
    bool LoadSound(const std::wstring &id, animelogon::files::File *out, std::wstring *why) const override {
        using namespace animelogon;
        if (!files::IsFileId(id) || GetFileAttributesW(store::In(t_, files::SoundPath(id)).c_str()) == INVALID_FILE_ATTRIBUTES)
            return why && (*why = L"not in the library", false);
        if (!files::Parse(ReadText(store::In(t_, files::InfoPath(id)), files::kMaxInfoBytes), out, why)) return false;
        out->id = id;
        out->path = store::In(t_, files::SoundPath(id));
        return true;
    }
    bool LoadShape(const std::wstring &id, animelogon::files::File *out, std::wstring *why) const override {
        using namespace animelogon;
        files::Shape shape;
        if (!files::IsFileId(id) || !files::Parse(ReadText(store::In(t_, files::InfoPath(id)), files::kMaxInfoBytes), out, why) ||
            out->kind != files::Kind::Shape || !files::ReadShape(store::In(t_, files::ShapePath(id)), &shape, why, false))
            return false;
        out->id = id;
        out->path = store::In(t_, files::ShapePath(id));
        out->own = shape.own;
        return true;
    }

private:
    const store::Target &t_;
};

}  // namespace scratch
