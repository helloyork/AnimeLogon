#include "pluginstills.h"

#include <algorithm>
#include <cstring>
#include <vector>

#include "animelogon/bitmap.h"
#include "animelogon/log.h"
#include "animelogon/paths.h"
#include "animelogon/plugin.h"
#include "animelogon/resolve.h"
#include "animelogon/secure.h"
#include "animelogon/settings.h"
#include "animelogon/text.h"
#include "animelogon/theme.h"
#include "animelogon/wallpaper.h"
#include "scenestills.h"

using namespace animelogon;

namespace {

uint32_t U32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
uint16_t U16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }

// The pixels of the still the engine wrote: a 32-bit top-down BMP of exactly width x height, as the
// contract asks. Only what that takes is read from its header; the bitmap is made canonical after.
const uint8_t *StillPixels(const std::vector<uint8_t> &b, int width, int height) {
    if (b.size() < 54 || b[0] != 'B' || b[1] != 'M') return nullptr;
    const uint32_t offset = U32(&b[10]), header = U32(&b[14]);
    if (header < 40 || offset < 14 + (uint64_t)header || offset > b.size()) return nullptr;
    if ((int32_t)U32(&b[18]) != width || (int32_t)U32(&b[22]) != -height || U16(&b[26]) != 1 || U16(&b[28]) != 32 ||
        U32(&b[30]) != BI_RGB)
        return nullptr;
    if (offset + (uint64_t)width * height * 4 > b.size()) return nullptr;
    return b.data() + offset;
}

// The entries of a directory, without links: names and whether each is a directory.
std::vector<std::pair<std::wstring, bool>> Entries(const std::wstring &dir) {
    std::vector<std::pair<std::wstring, bool>> out;
    WIN32_FIND_DATAW f{};
    const HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &f);
    if (h == INVALID_HANDLE_VALUE) return out;
    do {
        const std::wstring name = f.cFileName;
        if (name == L"." || name == L"..") continue;
        if (f.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) continue;
        out.emplace_back(name, (f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0);
    } while (FindNextFileW(h, &f));
    FindClose(h);
    return out;
}

bool ThemeInstalled(const std::wstring &id) {
    if (id == kDefaultTheme) return true;
    theme::Theme t;
    std::wstring why;
    return IsThemeId(id) && DiskStore().LoadTheme(id, &t, &why);
}

bool PluginInstalled(const std::wstring &id) {
    WallpaperInfo w;
    std::wstring why;
    return IsWallpaperId(id) && DiskStore().LoadWallpaper(id, &w, &why) && w.kind == WallpaperKind::Plugin;
}

}  // namespace

bool StorePluginStill(const std::wstring &theme, const std::wstring &pluginId, const std::wstring &version,
                      const skin::Values &values, const std::wstring &out, int width, int height, LONG revision,
                      const std::string &room, size_t layers, std::wstring *path, std::wstring *why) {
    std::wstring reason;
    if (revision < 0) {
        if (why) *why = L"the engine gave no revision";
        return false;
    }
    const auto read = [&](const std::wstring &from, std::vector<uint8_t> *bytes) -> const uint8_t * {
        if (!bitmap::FitsLimits(width, height) || !secure::IsTrusted(from, &reason) ||
            !secure::ReadFileBytes(from, bytes, bitmap::kHeaderBytes + 1024 + (size_t)width * height * 4))
            return nullptr;
        return StillPixels(*bytes, width, height);
    };
    std::vector<uint8_t> bytes;
    const uint8_t *pixels = read(out, &bytes);
    if (!pixels) {
        if (why) *why = L"its still is missing, not administrators-only or not a " + Format(L"%dx%d", width, height) + L" bitmap";
        return false;
    }
    const std::vector<uint8_t> still = bitmap::Build(width, height, pixels, (size_t)width * height * 4);
    const std::wstring at = PluginStillPath(theme, pluginId, version, revision, values);
    const std::vector<std::wstring> coversAt = PluginStillCovers(at, layers);
    std::vector<std::vector<uint8_t>> covers;
    for (size_t n = 0; n < coversAt.size(); ++n) {
        std::vector<uint8_t> coverBytes;
        const uint8_t *of = read(out + pluginipc::kCoverSuffixes[n], &coverBytes);
        if (of) covers.push_back(bitmap::BuildPiece(width, height, of, (size_t)width * height * 4));
        if (of && !covers.back().empty()) continue;
        ALOG(L"plugin: %s's still came without how far its layers cover it (%s)", pluginId.c_str(), reason.empty() ? L"no such picture" : reason.c_str());
        covers.clear();
        break;
    }
    const std::wstring dir = StillsDir();
    DWORD e = still.empty() || at.empty() ? ERROR_INVALID_DATA : ERROR_SUCCESS;
    if (e == ERROR_SUCCESS) e = secure::IsTrustedDirectory(dir, &reason) ? ERROR_SUCCESS : secure::SecureDirectory(dir);
    // The cover first, and none of an earlier still: whoever finds the still finds what belongs to it.
    if (e == ERROR_SUCCESS)
        for (const std::wstring &c : coversAt) DeleteFileW(c.c_str());
    for (size_t n = 0; n < covers.size() && e == ERROR_SUCCESS; ++n) e = secure::WriteBytes(coversAt[n], covers[n].data(), covers[n].size());
    if (e == ERROR_SUCCESS) e = secure::WriteBytes(at, still.data(), still.size());
    if (e == ERROR_SUCCESS) {
        const std::string text = plugin::SerializeRoom({revision, room});
        e = secure::WriteBytes(plugin::RoomPath(pluginId, theme), text.data(), text.size());
    }
    if (e != ERROR_SUCCESS) {
        if (why) *why = Format(L"it could not be written (%lu)", e);
        return false;
    }
    KeepOnlyStill(at, coversAt);
    if (path) *path = at;
    return true;
}

PluginStills::~PluginStills() { engine_.Kill(); }

void PluginStills::Shown(const plan::Plan &plan) {
    for (const plan::Display &d : plan.displays)
        if (d.wallpaper.source == plan::Source::Plugin) due_[d.themeId] = d.wallpaper;
}

unsigned PluginStills::WaitFor(const plan::Wallpaper &w) {
    const std::wstring key = w.pluginDir + L"|" + w.pluginVersion;
    const auto known = waits_.find(key);
    if (known != waits_.end()) return known->second;
    // Only the timing is wanted here; Start verifies the whole plugin before its engine runs.
    unsigned ms = 0;
    const std::wstring path = w.pluginDir + L"\\" + plugin::kManifestName;
    std::vector<uint8_t> bytes;
    std::wstring why;
    plugin::Manifest m;
    if (secure::IsTrusted(path, &why) && secure::ReadFileBytes(path, &bytes, 1024 * 1024) &&
        plugin::ParseManifest(std::string_view((const char *)bytes.data(), bytes.size()), &m, &why))
        ms = m.prepareAfterDesktopMs;
    return waits_[key] = ms;
}

void PluginStills::Prune() {
    pruned_ = true;
    const std::wstring root = plugin::StatesDir();
    std::wstring why;
    // A development overlay is not elevated and cannot change the real store.
    if (!secure::IsTrustedDirectory(root, &why)) return;
    for (const auto &[id, dir] : Entries(root)) {
        const std::wstring at = root + L"\\" + id;
        if (!dir || !PluginInstalled(id)) {
            const DWORD e = dir ? secure::RemoveTree(at) : (DeleteFileW(at.c_str()) ? ERROR_SUCCESS : GetLastError());
            ALOG(L"plugin: deleted what an engine kept for %s, which is not installed (%lu)", id.c_str(), e);
            continue;
        }
        // A file here is a room record of the earlier layout, which the library's stills\ keeps now.
        for (const auto &[name, sub] : Entries(at)) {
            if (sub && ThemeInstalled(name)) continue;
            if (sub) secure::RemoveTree(at + L"\\" + name);
            else DeleteFileW((at + L"\\" + name).c_str());
            ALOG(L"plugin: deleted %s's %s, which no installed theme uses", id.c_str(), name.c_str());
        }
    }
    // The room records of themes or plugins no longer installed: <theme id>-<plugin id>.room.
    const std::wstring stills = StillsDir();
    const size_t ext = wcslen(plugin::kRoomExtension);
    for (const auto &[name, sub] : Entries(stills)) {
        if (sub || name.size() <= ext || !EqualsNoCase(std::wstring_view(name).substr(name.size() - ext), plugin::kRoomExtension)) continue;
        const std::wstring stem = name.substr(0, name.size() - ext);
        const size_t dash = stem.find(L'-');
        if (dash != std::wstring::npos && ThemeInstalled(stem.substr(0, dash)) && PluginInstalled(stem.substr(dash + 1))) continue;
        DeleteFileW((stills + L"\\" + name).c_str());
        ALOG(L"plugin: deleted the room record %s, whose theme or plugin is not installed", name.c_str());
    }
}

bool PluginStills::Want(const plan::Plan &plan, ID3D11Device *device, bool busy) {
    if (job_) return true;
    if (busy) return false;
    if (!pruned_) Prune();
    const ULONGLONG now = GetTickCount64();
    // A plugin turned off in the settings app's list of plugins runs nothing, and its themes keep the
    // stills they have; turned on again, it carries on from there.
    const std::vector<std::wstring> off = animelogon::LoadSettings(false).disabledPlugins;
    const auto disabled = [&](const std::wstring &id) { return std::find(off.begin(), off.end(), id) != off.end(); };
    // A theme that was shown moves on once the desktop has been in use long enough.
    for (auto it = due_.begin(); it != due_.end(); ++it) {
        if (!deskSince_ || now - deskSince_ < WaitFor(it->second) || disabled(it->second.id)) continue;
        // With the values the theme has now, not those it was shown with: a still drawn with those
        // would only be drawn again.
        Job job{it->first, it->second, true};
        for (const plan::Display &d : plan.displays)
            if (d.themeId == job.theme && d.wallpaper.source == plan::Source::Plugin) job.wallpaper = d.wallpaper;
        due_.erase(it);
        return Start(job, device);
    }
    // A theme whose still for its room, values and version is not there yet, or is without how far the plugin's layers
    // cover it where a component has come to lie under one: an engine on the lock screen writes that only when one does.
    for (const plan::Display &d : plan.displays) {
        const plan::Wallpaper &w = d.wallpaper;
        if (w.source != plan::Source::Plugin || w.ownStill.empty() || failed_.count(w.ownStill) || disabled(w.id) ||
            (w.path == w.ownStill && (!w.Covering() || w.hasStillCover)))
            continue;
        // Settings being tried out: the background keeps what it shows until they have been left alone.
        if (!pace_.Due(w.ownStill, now)) return true;
        return Start({d.themeId, w, false}, device);
    }
    // A theme whose engine asked for its room drawn again, once that is due. One the plan does not
    // show now keeps its turn for when it is shown again.
    for (const plan::Display &d : plan.displays) {
        const plan::Wallpaper &w = d.wallpaper;
        const auto it = again_.find(d.themeId);
        if (w.source != plan::Source::Plugin || it == again_.end() || now < it->second || !deskSince_ || disabled(w.id))
            continue;
        return Start({d.themeId, w, false, true}, device);
    }
    return false;
}

bool PluginStills::Start(const Job &job, ID3D11Device *device) {
    const plan::Wallpaper &w = job.wallpaper;
    plugin::Manifest m;
    std::wstring why;
    job_ = job;  // so that Fail knows what failed
    again_.erase(job.theme);  // what this run writes says when, if ever, it is drawn again
    if (!plugin::CheckInstalled(w.pluginDir, &m, &why)) {
        Fail(L"it cannot be started: " + why);
        return false;
    }
    if (m.id != w.id || m.version != w.pluginVersion) {
        Fail(L"it changed under the theme, now " + m.id + L" " + m.version);
        return false;
    }
    if (!bitmap::FitsLimits(m.width, m.height)) {
        Fail(Format(L"its size %dx%d is not one a still may have", m.width, m.height));
        return false;
    }
    plugin::Launch l;
    l.exe = plugin::LocalPath(w.pluginDir, m.engine);
    l.package = w.pluginDir;
    l.state = plugin::StateDir(w.id, job.theme);
    l.log = paths::LogPath((L"plugin-" + w.id + L".log").c_str());
    l.mode = pluginipc::Mode::Prepare;
    l.width = m.width;
    l.height = m.height;
    l.values = plugin::EngineValues(m, w.values, nullptr, plugin::LibraryFilePath);
    l.parts = plugin::EngineParts(m, w.values, l.width, l.height);
    l.advance = job.advance;
    l.layers = (uint32_t)m.layers.size();
    l.stillOut = out_ = l.state + L"\\still.bmp";
    if (!paths::CreateDirectories(l.state)) {
        Fail(Format(L"its state directory cannot be made (%lu)", GetLastError()));
        return false;
    }
    DeleteOut();
    if (!engine_.Start(device, l, &why)) {
        Fail(why);
        return false;
    }
    startedAt_ = GetTickCount64();
    ALOG(L"plugin: %s prepares theme %s's next screen (%s, engine %lu)", w.id.c_str(), job.theme.c_str(),
         job.advance ? L"another room" : job.again ? L"the room queued, again as it asked" : L"the room queued",
         engine_.pid());
    return true;
}

bool PluginStills::Tick(bool atDesktop) {
    const ULONGLONG now = GetTickCount64();
    if (!atDesktop) deskSince_ = 0;
    else if (!deskSince_) deskSince_ = now;
    if (!job_ || !engine_.Started()) return false;
    if (!atDesktop) {
        engine_.Kill();
        ALOG(L"plugin: %s's still for theme %s waits for the desktop", job_->wallpaper.id.c_str(), job_->theme.c_str());
        if (job_->advance) due_.emplace(job_->theme, job_->wallpaper);
        if (job_->again) again_[job_->theme] = now;  // due again at the next desktop
        job_.reset();
        return false;
    }
    DWORD code = 0;
    if (!engine_.Exited(&code)) {
        if (now - startedAt_ > kGiveUpMs) Fail(Format(L"no still in %llu s", kGiveUpMs / 1000));
        return false;
    }
    return Finish(code);
}

bool PluginStills::Finish(DWORD code) {
    const Job job = *job_;
    const plan::Wallpaper &w = job.wallpaper;
    if (code != 0 || engine_.state() != pluginipc::kPrepared) {
        const std::wstring error = engine_.error();
        Fail(L"the engine exited, " + plugin::DescribeExit(code) + (error.empty() ? L"" : L": " + error));
        return false;
    }
    const LONG revision = engine_.roomRevision();
    const std::string room = engine_.room();
    std::wstring why, path;
    // The size asked for: Start checked it is one a still may have.
    if (!StorePluginStill(job.theme, w.id, w.pluginVersion, w.values, out_, engine_.width(), engine_.height(), revision,
                          room, (size_t)w.pluginLayers, &path, &why)) {
        Fail(why);
        return false;
    }
    DeleteOut();
    // An engine that gives its stills no cover is not asked for one over and over.
    for (const std::wstring &cover : PluginStillCovers(path, w.Covering() ? (size_t)w.pluginLayers : 0))
        if (GetFileAttributesW(cover.c_str()) == INVALID_FILE_ATTRIBUTES) failed_.insert(path);
    ALOG(L"plugin: %s queued room %S (revision %ld) for theme %s's next screen; its still is %s, in %llu ms", w.id.c_str(),
         room.c_str(), revision, job.theme.c_str(), path.substr(path.find_last_of(L'\\') + 1).c_str(),
         GetTickCount64() - startedAt_);
    if (const uint32_t again = engine_.prepareAgainMs()) {
        const uint32_t ms = (std::max)(again, pluginipc::kPrepareAgainMinMs);
        again_[job.theme] = GetTickCount64() + ms;
        ALOG(L"plugin: %s draws theme %s's room again in %u s", w.id.c_str(), job.theme.c_str(), ms / 1000);
    }
    engine_.Stop(0);
    job_.reset();
    return true;
}

void PluginStills::DeleteOut() {
    if (out_.empty()) return;
    DeleteFileW(out_.c_str());
    for (const wchar_t *suffix : pluginipc::kCoverSuffixes) DeleteFileW((out_ + suffix).c_str());
}

void PluginStills::Fail(const std::wstring &why) {
    engine_.Kill();
    DeleteOut();
    if (job_) {
        // Not tried again for these values and room until the overlay starts afresh; an advance is
        // given up for this screen, and drawing again until the engine next asks for it.
        if (!job_->advance && !job_->again) failed_.insert(job_->wallpaper.ownStill);
        ALOG(L"plugin: %s could not prepare theme %s's next screen (%s) -- the still it has stands in", job_->wallpaper.id.c_str(),
             job_->theme.c_str(), why.c_str());
    }
    job_.reset();
}
