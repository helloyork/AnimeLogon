#include "projectfolder.h"

#include <compressapi.h>

#include <algorithm>
#include <condition_variable>
#include <cstring>
#include <optional>
#include <system_error>
#include <thread>

#include "animelogon/i18n.h"
#include "animelogon/log.h"
#include "animelogon/paths.h"
#include "animelogon/secure.h"
#include "animelogon/sha256.h"
#include "animelogon/text.h"
#include "animelogon/theme.h"
#include "animelogon/wallpaper.h"

#include "steam_client.h"

using namespace animelogon;
using scenedraft::Pixels;
using scenedraft::PixelsRef;

namespace app::project {
namespace {

constexpr size_t kMaxInfoBytes = 64 * 1024;
// The first line of a state, followed by the hash of everything after that line.
constexpr std::string_view kStateHead = "AnimeLogon project 1 ";

bool IsHex(std::wstring_view s, size_t length) {
    return s.size() == length && std::all_of(s.begin(), s.end(), [](wchar_t c) { return (c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f'); });
}
bool IsPixelsName(std::wstring_view s) { return IsHex(s, 64); }
// An id as a line of a state has it: nothing that would end it.
bool IsWord(std::wstring_view s) {
    return !s.empty() && s.size() <= 256 && std::none_of(s.begin(), s.end(), [](wchar_t c) { return c <= 32 || c == 127; });
}
bool IsLine(std::wstring_view s) {
    return s.size() <= 512 && std::none_of(s.begin(), s.end(), [](wchar_t c) { return c < 32 || c == 127; });
}
// "<detail in hundredths> <margin in ten-thousandths> <finer> <still>", the masks' pixels or "-" for none, and " locked"
// after them when it is (Serialize).
bool MeshOf(std::wstring_view text, MeshSetup *out) {
    std::wstring_view part[4];
    for (int i = 0; i < 4; ++i) {
        const size_t space = i < 3 ? text.find(L' ') : std::min(text.find(L' '), text.size());
        if (space == std::wstring_view::npos) return false;
        part[i] = text.substr(0, space);
        text.remove_prefix(std::min(text.size(), space + 1));
    }
    if (!text.empty() && text != L"locked") return false;
    out->locked = !text.empty();
    long long detail = 0, margin = 0;
    if (!ParseInt(part[0], &detail) || !ParseInt(part[1], &margin)) return false;
    out->detail = detail / 100.0;
    out->margin = margin / 10000.0;
    if (!(out->detail >= MeshSetup::kLeastDetail && out->detail <= MeshSetup::kMostDetail && out->margin >= 0 && out->margin <= MeshSetup::kMostMargin)) return false;
    for (int i = 2; i < 4; ++i) {
        std::wstring &mask = i == 2 ? out->finer : out->still;
        if (part[i] == L"-") mask.clear();
        else if (IsPixelsName(part[i])) mask = part[i];
        else return false;
    }
    return true;
}

// An eye's places as a state line has them: its box, its corners, then the points of its upper line, its lash line and
// its lower lid, and where it has one its iris's middle, side and under, x before y, each in whole hundred-thousandths of
// the picture (Eye::kUnit), from 0 to 100000.
constexpr int kEyeNumbers = 4 + 2 * (2 + 3 * Eye::kPoints), kIrisNumbers = 6;
template <class F> void EachNumberOf(Eye &eye, const F &f) {
    for (double &v : eye.box) f(v);
    for (Eye::Point &p : eye.corners) f(p.x), f(p.y);
    for (auto *points : {&eye.upper, &eye.lash, &eye.lower})
        for (Eye::Point &p : *points) f(p.x), f(p.y);
    if (eye.iris)
        for (Eye::Point *p : {&eye.iris->middle, &eye.iris->side, &eye.iris->under}) f(p->x), f(p->y);
}
std::string EyeText(Eye eye) {
    std::string out;
    EachNumberOf(eye, [&](double v) { out += (out.empty() ? "" : " ") + std::to_string(std::llround(v / Eye::kUnit)); });
    return out;
}
bool EyeOf(std::wstring_view text, Eye *out) {
    int read = 0;
    bool ok = true;
    const bool iris = std::count(text.begin(), text.end(), L' ') + 1 == kEyeNumbers + kIrisNumbers;
    if (iris) out->iris.emplace();
    EachNumberOf(*out, [&](double &v) {
        const size_t space = std::min(text.find(L' '), text.size());
        long long n = 0;
        ok = ok && ParseInt(text.substr(0, space), &n) && n >= 0 && n <= std::llround(1 / Eye::kUnit);
        v = n * Eye::kUnit;
        text.remove_prefix(std::min(text.size(), space + 1));
        ++read;
    });
    return ok && read == kEyeNumbers + (iris ? kIrisNumbers : 0) && text.empty();
}

// "<group> <eye> <skin> <lashes> <made from> <eyes> <closed> <thickness> <curve> <strands> <repair> <x> <y> <width> <height>", "-" for an empty
// word, the style's numbers in whole hundredths; then the box's two, in ten-thousandths. Where the eyes look about,
// " <iris> <reach>" after that.
std::string PartsText(const EyeParts &p) {
    const auto word = [](const std::wstring &s) { return (s.empty() ? std::string("-") : ToUtf8(s)) + " "; };
    const auto number = [](double v) { return std::to_string(std::llround(v * 100)) + " "; };
    return word(p.group) + word(p.eye) + word(p.skin) + word(p.lashes) + word(p.from) + std::to_string(p.count) + " " + number(p.style.closed) + number(p.style.thickness) +
           number(p.style.curve) + (p.style.strands ? "1 " : "0 ") + word(p.repair) + std::to_string(p.repairX) + " " + std::to_string(p.repairY) + " " + std::to_string(std::llround(p.width * 10000)) + " " +
           std::to_string(std::llround(p.height * 10000)) + (p.style.gaze ? " " + word(p.iris) + std::to_string(std::llround(p.style.reach * 100)) : "");
}
bool PartsOf(std::wstring_view text, EyeParts *out) {
    std::vector<std::wstring> words;
    while (!text.empty()) {
        const size_t space = std::min(text.find(L' '), text.size());
        words.emplace_back(text.substr(0, space));
        text.remove_prefix(std::min(text.size(), space + 1));
    }
    const bool gaze = words.size() == 17;
    if (words.size() != 15 && !gaze) return false;
    std::wstring *const named[] = {&out->group, &out->eye, &out->skin, &out->lashes, &out->from};
    for (size_t i = 0; i < std::size(named); ++i) {
        if (!IsWord(words[i])) return false;
        *named[i] = words[i] == L"-" ? L"" : words[i];
    }
    long long n[10] = {};
    const size_t at[10] = {5, 6, 7, 8, 9, 11, 12, 13, 14, 16};
    if (gaze && !IsWord(words[15])) return false;
    for (size_t i = 0; i < (gaze ? 10u : 9u); ++i)
        if (!ParseInt(words[at[i]], &n[i]) || std::abs(n[i]) > 10000000000) return false;
    out->count = (int)n[0];
    out->style = {n[1] / 100.0, n[2] / 100.0, n[3] / 100.0, n[4] != 0, gaze, gaze ? n[9] / 100.0 : 1};
    out->iris = !gaze || words[15] == L"-" ? L"" : words[15];
    out->repairX = (int)n[5], out->repairY = (int)n[6];
    out->width = n[7] / 10000.0, out->height = n[8] / 10000.0;
    out->repair = words[10] == L"-" ? L"" : words[10];
    return out->count >= 0 && out->count <= (int)kMostEyes && EyeStyle::Fits(out->style) && (out->repair.empty() || IsPixelsName(out->repair));
}

// "<stiffness> <air> <gravity> <inertia> <wind> <old> <made from> <made> <tracks> <loose> <left>": the numbers in whole
// hundredths; the tracks' ids apart by commas, the last two as "<holder>:<property>" each, and "-" for an empty one.
std::string PhysicsText(const BonePhysics &p) {
    const auto number = [](double v) { return std::to_string(std::llround(v)) + " "; };
    const auto word = [](const std::wstring &s) { return s.empty() ? std::string("-") : ToUtf8(s); };
    const auto list = [&](const auto &of, const auto &text) {
        std::wstring all;
        for (const auto &v : of) all += (all.empty() ? L"" : L",") + text(v);
        return " " + word(all);
    };
    const auto pair = [](const std::pair<std::wstring, std::wstring> &v) { return v.first + L":" + v.second; };
    return number(p.stiffness * 100) + number(p.air * 100) + number(p.gravity * 100) + number(p.inertia * 100) + number(p.wind * 100) + (p.old ? "1 " : "0 ") + word(p.from) + " " +
           word(p.made) + list(p.tracks, [](const std::wstring &id) { return id; }) + list(p.loose, pair) + list(p.left, pair);
}
// `before`: written when a chain was a spring, whose numbers mean nothing to a strand in air. It hangs as a new one does,
// and its tracks are made anew with the next edit.
bool PhysicsOf(std::wstring_view text, bool before, BonePhysics *out) {
    const auto cut = [](std::wstring_view s, wchar_t at) {
        std::vector<std::wstring> parts;
        while (!s.empty()) {
            const size_t end = std::min(s.find(at), s.size());
            parts.emplace_back(s.substr(0, end));
            s.remove_prefix(std::min(s.size(), end + 1));
        }
        return parts;
    };
    std::vector<std::wstring> words = cut(text, L' ');
    if (words.size() != 11 || !std::all_of(words.begin(), words.end(), [](const std::wstring &w) { return !w.empty(); })) return false;
    long long n[6] = {};
    for (size_t i = 0; i < 6; ++i)
        if (!ParseInt(words[i], &n[i]) || std::abs(n[i]) > 1000) return false;
    for (size_t i = 6; i < words.size(); ++i)
        if (words[i] == L"-") words[i].clear();
    *out = {n[0] / 100.0, n[1] / 100.0, n[2] / 100.0, n[3] / 100.0, n[4] / 100.0, cut(words[8], L','), words[6], words[7], n[5] != 0, {}, {}};
    if (before) {
        const BonePhysics plain;
        out->stiffness = plain.stiffness, out->air = plain.air, out->gravity = plain.gravity, out->inertia = plain.inertia, out->wind = plain.wind;
        out->from.clear();
    }
    for (size_t i = 9; i < 11; ++i)
        for (const std::wstring &pair : cut(words[i], L',')) {
            const size_t colon = pair.find(L':');
            if (colon == std::wstring::npos) return false;
            (i == 9 ? out->loose : out->left).emplace_back(pair.substr(0, colon), pair.substr(colon + 1));
        }
    return BonePhysics::Fits(*out);
}

// The next line of `text`, without its end; false when there is none.
bool NextLine(std::string_view *text, std::string_view *line) {
    const size_t end = text->find('\n');
    if (end == std::string_view::npos) return false;
    *line = text->substr(0, end);
    text->remove_prefix(end + 1);
    return true;
}

bool Read(const std::wstring &path, std::vector<uint8_t> *bytes, size_t limit) {
    bytes->clear();
    // The writer may rename another over it meanwhile: what was opened is still read whole.
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                           FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    const bool ok = secure::ReadHandleBytes(h, bytes, limit);
    CloseHandle(h);
    return ok;
}

// --- links in a project's folder ---
// The folder may come from somebody else, with links in it to anywhere on this computer. The folder itself, and what is
// above it, are where the person keeps it, and may be links; nothing in it is written or deleted through one. It holds
// files, and folders of files (Held); what is in those was made here a moment ago (CopyFolder) or goes as it is met
// (secure::RemoveTree, which removes a link and not what it leads to).

// Whether what `h` is open on, not followed, is a symbolic link or a junction. A file only kept in a cloud for now, which
// is a reparse point too, is none.
bool IsLink(HANDLE h) {
    FILE_ATTRIBUTE_TAG_INFO tag{};
    return GetFileInformationByHandleEx(h, FileAttributeTagInfo, &tag, sizeof(tag)) && (tag.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) &&
           IsReparseTagNameSurrogate(tag.ReparseTag);
}

bool IsLink(const std::wstring &path) {
    const HANDLE h = CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                                 FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    const bool link = IsLink(h);
    CloseHandle(h);
    return link;
}

// The first link among what the program has in a project's folder, however deep, by its path there; empty for none.
// Anything else in the folder is the person's. A folder is listed once, whatever number of files is in it.
std::wstring LinkIn(const std::wstring &dir) {
    for (const wchar_t *name : {L"project.ini", L"project.ini.new", L"state", L"state.new", L"lock", L"picture.png", L"picture.png.new", L"new"})
        if (IsLink(dir + L"\\" + name)) return name;
    std::vector<std::wstring> folders{L"pixels", L"files", L"wallpapers", L"components"};
    for (const std::wstring &name : folders)
        if (IsLink(dir + L"\\" + name)) return name;
    while (!folders.empty()) {
        const std::wstring at = std::move(folders.back());
        folders.pop_back();
        WIN32_FIND_DATAW found{};
        const HANDLE h = FindFirstFileExW((dir + L"\\" + at + L"\\*").c_str(), FindExInfoBasic, &found, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
        if (h == INVALID_HANDLE_VALUE) continue;
        std::wstring link;
        do {
            if (!wcscmp(found.cFileName, L".") || !wcscmp(found.cFileName, L"..")) continue;
            const std::wstring path = at + L"\\" + found.cFileName;
            if ((found.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) && IsReparseTagNameSurrogate(found.dwReserved0)) link = path;
            else if (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) folders.push_back(path);
        } while (link.empty() && FindNextFileW(h, &found));
        FindClose(h);
        if (!link.empty()) return link;
    }
    return L"";
}

// One of the folders in a project's folder, for as long as something in it is written or deleted: false when it is a link,
// or not there. While this lasts nobody can put a link in its place either, as nobody can rename it or take it away.
class Held {
public:
    Held(const std::wstring &dir, const wchar_t *name, bool make) {
        const std::wstring path = dir + name;
        Open(path);
        // Made only where nothing has the name, not even a link that leads nowhere.
        if (h_ == INVALID_HANDLE_VALUE && make && GetLastError() == ERROR_FILE_NOT_FOUND && CreateDirectoryW(path.c_str(), nullptr)) Open(path);
        if (h_ == INVALID_HANDLE_VALUE) return;
        BY_HANDLE_FILE_INFORMATION i{};
        ok_ = GetFileInformationByHandle(h_, &i) && (i.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && !IsLink(h_);
        if (!ok_) ALOG(L"project: %s is a link, or no folder: nothing in it is touched", path.c_str());
    }
    ~Held() {
        if (h_ != INVALID_HANDLE_VALUE) CloseHandle(h_);
    }
    Held(const Held &) = delete;
    Held &operator=(const Held &) = delete;
    explicit operator bool() const { return ok_; }

private:
    void Open(const std::wstring &path) {
        // Shared for renaming only with somebody who is already at it.
        for (const DWORD share : {FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE}) {
            h_ = CreateFileW(path.c_str(), FILE_LIST_DIRECTORY | FILE_READ_ATTRIBUTES, share, nullptr, OPEN_EXISTING,
                             FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
            if (h_ != INVALID_HANDLE_VALUE || GetLastError() != ERROR_SHARING_VIOLATION) break;
        }
    }
    HANDLE h_ = INVALID_HANDLE_VALUE;
    bool ok_ = false;
};

// Makes room for a new file: what has the name goes, a link and not what it leads to, one name of a file with others and
// not the file.
bool Clear(const std::wstring &path) {
    return DeleteFileW(path.c_str()) || GetLastError() == ERROR_FILE_NOT_FOUND || GetLastError() == ERROR_PATH_NOT_FOUND;
}

// Puts `bytes` in place of what `path` holds, all of it or none. They are written into a file made here and nowhere else,
// and the rename takes the place of what has the name, a link itself too. A folder of the project that `path` is in is Held.
bool Replace(const std::wstring &path, const void *bytes, size_t size) {
    const std::wstring fresh = path + L".new";
    HANDLE h = INVALID_HANDLE_VALUE;
    // One left there may be held by another program for a moment, as anything just written is.
    for (int attempt = 0; attempt < 10; ++attempt) {
        if (attempt) Sleep(10);
        if (!Clear(fresh)) continue;
        // Nobody takes it away or renames it until it is whole; it can be read meanwhile.
        h = CreateFileW(fresh.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (h != INVALID_HANDLE_VALUE) break;
        const DWORD e = GetLastError();
        if (e != ERROR_ACCESS_DENIED && e != ERROR_SHARING_VIOLATION && e != ERROR_FILE_EXISTS) break;
    }
    if (h == INVALID_HANDLE_VALUE) {
        ALOG(L"project: %s cannot be written (%lu)", fresh.c_str(), GetLastError());
        return false;
    }
    const auto *p = static_cast<const uint8_t *>(bytes);
    bool ok = true;
    for (size_t done = 0; ok && done < size;) {
        const DWORD want = (DWORD)std::min<size_t>(size - done, 1u << 24);
        DWORD wrote = 0;
        ok = WriteFile(h, p + done, want, &wrote, nullptr) && wrote == want;
        done += wrote;
    }
    // On the disk before it has the name: a rename may reach the disk ahead of what the file holds.
    ok = ok && FlushFileBuffers(h);
    DWORD error = ok ? ERROR_SUCCESS : GetLastError();
    CloseHandle(h);
    // Whoever is reading the old one just now is done in moments.
    for (int attempt = 0; ok; ++attempt) {
        if (MoveFileExW(fresh.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return true;
        error = GetLastError();
        if ((error != ERROR_ACCESS_DENIED && error != ERROR_SHARING_VIOLATION) || attempt == 50) ok = false;
        else Sleep(10);
    }
    DeleteFileW(fresh.c_str());
    ALOG(L"project: %s cannot be written (%lu)", path.c_str(), error);
    return false;
}

bool ReadState(const std::wstring &dir, Moment *out) {
    std::vector<uint8_t> bytes;
    // On a drive that cannot rename over a file in one go, the new one may be there alone.
    for (const wchar_t *file : {L"\\state", L"\\state.new"})
        if (Read(dir + file, &bytes, kMaxStateBytes) && Parse(std::string_view((const char *)bytes.data(), bytes.size()), out)) return true;
    return false;
}

// The lock file's two bytes: whoever writes the project holds the first alone; everyone who has it open
// shares the second, which whoever removes something from it needs alone.
constexpr DWORD kWriter = 0, kOpen = 1;
bool LockByte(HANDLE h, DWORD which, DWORD flags) {
    OVERLAPPED at{};
    at.Offset = which;
    return LockFileEx(h, flags, 0, 1, 0, &at) != 0;
}
void UnlockByte(HANDLE h, DWORD which) {
    OVERLAPPED at{};
    at.Offset = which;
    UnlockFileEx(h, 0, 1, 0, &at);
}
// What is in a folder, files and folders alike; `pattern` as Windows takes one.
std::vector<std::wstring> In(const std::wstring &dir, const std::wstring &pattern = L"*") {
    std::vector<std::wstring> names;
    WIN32_FIND_DATAW found{};
    HANDLE h = FindFirstFileW((dir + L"\\" + pattern).c_str(), &found);
    if (h == INVALID_HANDLE_VALUE) return names;
    do
        if (wcscmp(found.cFileName, L".") && wcscmp(found.cFileName, L"..")) names.push_back(found.cFileName);
    while (FindNextFileW(h, &found));
    FindClose(h);
    return names;
}
bool IsNew(const std::wstring &name) { return name.size() > 4 && name.compare(name.size() - 4, 4, L".new") == 0; }

// A folder of the library, with everything in it, as one that is not there yet, so that all it is written into is made
// here. Links are not followed: the library has none.
bool CopyFolder(const std::wstring &from, const std::wstring &to) {
    if (!CreateDirectoryW(to.c_str(), nullptr)) return false;
    for (const std::wstring &name : In(from)) {
        const std::wstring source = from + L"\\" + name, target = to + L"\\" + name;
        const DWORD a = GetFileAttributesW(source.c_str());
        if (a == INVALID_FILE_ATTRIBUTES || (a & FILE_ATTRIBUTE_REPARSE_POINT)) return false;
        if (!((a & FILE_ATTRIBUTE_DIRECTORY) ? CopyFolder(source, target) : CopyFileW(source.c_str(), target.c_str(), TRUE) != 0)) return false;
    }
    return true;
}

// --- pixels\ ---------------------------------------------------------------------------------

struct Head {
    char magic[4];       // "ALPX"
    uint32_t version;    // 1
    uint32_t format;     // 0 colour, 1 mask, 2 a rig's file
    uint32_t width, height;
    uint32_t method;     // how the bytes after this are kept: 0 as they are, 1 XPRESS
};
static_assert(sizeof(Head) == 24);
uint32_t NumberOf(scenedraft::Format format) { return format == scenedraft::Format::Mask ? 1 : format == scenedraft::Format::Rig ? 2 : 0; }

bool HeadOf(const uint8_t *bytes, size_t size, Head *out) {
    if (size < sizeof(Head)) return false;
    std::memcpy(out, bytes, sizeof(Head));
    const uint32_t most = out->format == 2 ? (uint32_t)scenedraft::kMaxRigBytes : (uint32_t)scenedraft::kMaxSide;
    return !std::memcmp(out->magic, "ALPX", 4) && out->version == 1 && out->format <= 2 && out->method <= 1 && out->width > 0 && out->height > 0 &&
           out->width <= most && out->height <= (out->format == 2 ? 1 : most);
}

// The Compression API, from cabinet.dll in System32, loaded the first time pixels are written or read.
struct Cabinet {
    decltype(&::CreateCompressor) createCompressor = nullptr;
    decltype(&::Compress) compress = nullptr;
    decltype(&::CloseCompressor) closeCompressor = nullptr;
    decltype(&::CreateDecompressor) createDecompressor = nullptr;
    decltype(&::Decompress) decompress = nullptr;
    decltype(&::CloseDecompressor) closeDecompressor = nullptr;
    bool ready = false;
    Cabinet() {
        const HMODULE m = LoadLibraryExW(L"cabinet.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!m) return;
        auto get = [m](auto *f, const char *name) {
            *f = reinterpret_cast<std::remove_pointer_t<decltype(f)>>(GetProcAddress(m, name));
            return *f != nullptr;
        };
        ready = get(&createCompressor, "CreateCompressor") && get(&compress, "Compress") && get(&closeCompressor, "CloseCompressor") &&
                get(&createDecompressor, "CreateDecompressor") && get(&decompress, "Decompress") && get(&closeDecompressor, "CloseDecompressor");
    }
};
const Cabinet &Compression() {
    static const Cabinet cabinet;
    return cabinet;
}

}  // namespace

// --- what the files hold -----------------------------------------------------------------------

std::shared_ptr<const std::string> Text(std::string text) { return std::make_shared<const std::string>(std::move(text)); }

// The first line and the hash; a line for each picture, mask and name, and for the area chosen; how long each text is; an empty
// line; then the texts, one after another.
std::string Serialize(const Moment &m) {
    std::string rest;
    if (m.animation) {
        for (const auto &[id, name] : m.animation->scene.pixels) rest += "pixels " + ToUtf8(id) + " " + ToUtf8(name) + "\n";
        for (const auto &[id, name] : m.animation->names) rest += "name " + ToUtf8(id) + " " + ToUtf8(name) + "\n";
        if (const Chosen &c = m.animation->chosen; !c.pixels.empty()) rest += "chosen " + ToUtf8(c.layer) + " " + ToUtf8(c.pixels) + "\n";
        // In whole hundredths and ten-thousandths, which is all they are set to (sceneedit SetMesh).
        for (const auto &[id, mesh] : m.animation->meshes)
            rest += "mesh " + ToUtf8(id) + " " + std::to_string(std::llround(mesh.detail * 100)) + " " + std::to_string(std::llround(mesh.margin * 10000)) + " " +
                    (mesh.finer.empty() ? std::string("-") : ToUtf8(mesh.finer)) + " " + (mesh.still.empty() ? std::string("-") : ToUtf8(mesh.still)) +
                    (mesh.locked ? " locked\n" : "\n");
        for (const auto &[layer, eyes] : m.animation->eyes)
            for (const Eye &eye : eyes) rest += "eye " + ToUtf8(layer) + " " + EyeText(eye) + "\n";
        for (const auto &[layer, parts] : m.animation->lids) rest += "lids " + ToUtf8(layer) + " " + PartsText(parts) + "\n";
        for (const std::wstring &track : m.animation->muted) rest += "muted " + ToUtf8(track) + " track\n";
        for (const auto &[bone, physics] : m.animation->physics) rest += "strand " + ToUtf8(bone) + " " + PhysicsText(physics) + "\n";
    }
    rest += "text theme " + std::to_string(m.theme->size()) + "\ntext edits " + std::to_string(m.edits->size()) + "\n";
    if (m.animation) rest += "text scene " + std::to_string(m.animation->scene.document.size()) + "\n";
    rest += "\n" + *m.theme + *m.edits;
    if (m.animation) rest += m.animation->scene.document;
    return std::string(kStateHead) + ToUtf8(Sha256Of(rest.data(), rest.size())) + "\n" + rest;
}

bool Parse(std::string_view text, Moment *out) {
    std::string_view line;
    if (!NextLine(&text, &line) || line.substr(0, kStateHead.size()) != kStateHead) return false;
    const std::wstring hash = Sha256Of(text.data(), text.size());
    if (hash.empty() || ToUtf8(hash) != line.substr(kStateHead.size())) return false;
    Animation a;
    std::vector<std::pair<std::wstring, size_t>> lengths;
    for (;;) {
        if (!NextLine(&text, &line)) return false;
        if (line.empty()) break;
        const size_t x = line.find(' '), y = x == std::string_view::npos ? x : line.find(' ', x + 1);
        if (y == std::string_view::npos) return false;
        const std::string_view what = line.substr(0, x);
        const std::wstring id = FromUtf8(line.substr(x + 1, y - x - 1)), value = FromUtf8(line.substr(y + 1));
        long long n = 0;
        if (!IsWord(id)) return false;
        if (what == "pixels" && IsPixelsName(value)) a.scene.pixels[id] = value;
        else if (what == "name" && IsLine(value)) a.names[id] = value;
        else if (what == "chosen" && IsPixelsName(value)) a.chosen = {id, value};
        else if (what == "mesh" && MeshOf(value, &a.meshes[id])) continue;
        else if (Eye eye; what == "eye" && a.eyes[id].size() < kMostEyes && EyeOf(value, &eye)) a.eyes[id].push_back(eye);
        else if (what == "lids" && PartsOf(value, &a.lids[id])) continue;
        else if (what == "muted" && value == L"track") a.muted.insert(id);
        else if ((what == "strand" || what == "physics") && PhysicsOf(value, what == "physics", &a.physics[id])) continue;
        else if (what == "text" && ParseInt(value, &n) && n >= 0 && n <= (long long)text.size()) lengths.emplace_back(id, (size_t)n);
        else return false;
    }
    Moment m;
    bool scene = false;
    for (const auto &[what, length] : lengths) {
        if (length > text.size()) return false;
        const std::string_view part = text.substr(0, length);
        text.remove_prefix(length);
        if (what == L"theme") m.theme = Text(std::string(part));
        else if (what == L"edits") m.edits = Text(std::string(part));
        else if (what == L"scene") a.scene.document = std::string(part), scene = true;
        else return false;
    }
    if (!text.empty() || !m.theme || !m.edits) return false;
    if (scene) m.animation = std::make_shared<const Animation>(std::move(a));
    *out = std::move(m);
    return true;
}

std::wstring CleanName(std::wstring_view text) {
    std::wstring name;
    for (const wchar_t c : text) {
        const bool turns = c == 0x61C || c == 0x200E || c == 0x200F || (c >= 0x202A && c <= 0x202E) || (c >= 0x2066 && c <= 0x2069);
        if (!turns) name += c < 32 || (c >= 127 && c < 160) || c == 0x2028 || c == 0x2029 ? L' ' : c;
    }
    name = std::wstring(Trim(name)).substr(0, theme::kMaxLabel);
    if (!name.empty() && IS_HIGH_SURROGATE(name.back())) name.pop_back();
    return std::wstring(Trim(name));
}

std::string SerializeInfo(const Info &info) {
    std::wstring old;
    for (const std::wstring &id : info.old) old += (old.empty() ? L"" : L" ") + id;
    std::wstring text = L"format = " + std::to_wstring(kFormat) + L"\r\nid = " + info.id + L"\r\nname = " + info.name + L"\r\nbuilt = " + info.built + L"\r\n";
    if (!old.empty()) text += L"old = " + old + L"\r\n";
    if (!info.item.empty()) text += L"item = " + info.item + L"\r\nitem-of = " + info.itemOf + L"\r\n";
    return ToUtf8(text);
}

bool ParseInfo(std::string_view text, Info *out) {
    Info info;
    long long format = 0;
    while (!text.empty()) {
        std::string_view line;
        if (!NextLine(&text, &line)) line = text, text = {};
        const std::wstring wide = FromUtf8(line);
        const size_t eq = wide.find(L'=');
        if (eq == std::wstring::npos) continue;
        const std::wstring key(Trim(std::wstring_view(wide).substr(0, eq))), value(Trim(std::wstring_view(wide).substr(eq + 1)));
        if (key == L"format") ParseInt(value, &format);
        else if (key == L"id") info.id = value;
        else if (key == L"name") info.name = CleanName(value);
        else if (key == L"built" && IsHex(value, 16)) info.built = value;
        else if (key == L"item" && steam::IsItemId(value)) info.item = value;
        else if (key == L"item-of" && IsHex(value, 16)) info.itemOf = value;
        else if (key == L"old")
            for (size_t at = 0; at < value.size(); at += 17)
                if (const std::wstring id = value.substr(at, 16); IsHex(id, 16)) info.old.push_back(id);
    }
    if (format != kFormat || !IsHex(info.id, 16)) return false;
    if (info.name.empty()) info.name = i18n::Tr("project.unnamed");
    *out = std::move(info);
    return true;
}

bool ReadInfo(const std::wstring &dir, Info *out) {
    std::vector<uint8_t> bytes;
    return Read(dir + L"\\project.ini", &bytes, kMaxInfoBytes) && ParseInfo(std::string_view((const char *)bytes.data(), bytes.size()), out);
}

std::set<std::wstring> Named(const Moment &m) {
    std::set<std::wstring> ids;
    for (const auto &text : {m.theme, m.edits}) {
        size_t start = 0;
        for (size_t i = 0; i <= text->size(); ++i) {
            const char c = i < text->size() ? (*text)[i] : ' ';
            if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f')) continue;
            // A word of nothing but hex digits, of one of the two lengths.
            if (i - start == 16 || i - start == 64) ids.insert(FromUtf8(std::string_view(*text).substr(start, i - start)));
            start = i + 1;
        }
    }
    return ids;
}

std::wstring NameOf(const Pixels &p) {
    if (!scenedraft::Valid(p)) return L"";
    const uint32_t head[3] = {NumberOf(p.format), (uint32_t)p.width, (uint32_t)p.height};
    Sha256 hash;
    hash.Update(head, sizeof(head));
    hash.Update(p.bytes.data(), p.bytes.size());
    return hash.Finish();
}

std::vector<uint8_t> Pack(const Pixels &p) {
    if (!scenedraft::Valid(p)) return {};
    Head head{{'A', 'L', 'P', 'X'}, 1, NumberOf(p.format), (uint32_t)p.width, (uint32_t)p.height, 1};
    // Room for what is worth keeping compressed: a tenth saved. More than that does not fit, and fails.
    std::vector<uint8_t> file(sizeof(Head) + p.bytes.size() / 10 * 9 + 1024);
    const Cabinet &c = Compression();
    COMPRESSOR_HANDLE h = nullptr;
    SIZE_T made = 0;
    if (c.ready && c.createCompressor(COMPRESS_ALGORITHM_XPRESS, nullptr, &h)) {
        if (!c.compress(h, p.bytes.data(), p.bytes.size(), file.data() + sizeof(Head), file.size() - sizeof(Head), &made)) made = 0;
        c.closeCompressor(h);
    }
    if (made) {
        file.resize(sizeof(Head) + made);
    } else {
        head.method = 0;
        file.resize(sizeof(Head) + p.bytes.size());
        std::memcpy(file.data() + sizeof(Head), p.bytes.data(), p.bytes.size());
    }
    std::memcpy(file.data(), &head, sizeof(Head));
    return file;
}

bool Unpack(const std::vector<uint8_t> &file, const std::wstring &name, Pixels *out) {
    Head head;
    if (!HeadOf(file.data(), file.size(), &head)) return false;
    Pixels p;
    p.format = head.format == 2 ? scenedraft::Format::Rig : head.format ? scenedraft::Format::Mask : scenedraft::Format::Color;
    p.width = (int)head.width;
    p.height = (int)head.height;
    const size_t size = (size_t)p.width * p.height * scenedraft::BytesPerPixel(p.format), kept = file.size() - sizeof(Head);
    if (head.method == 0) {
        if (kept != size) return false;
        p.bytes.assign(file.begin() + sizeof(Head), file.end());
    } else {
        const Cabinet &c = Compression();
        DECOMPRESSOR_HANDLE h = nullptr;
        if (!c.ready || !c.createDecompressor(COMPRESS_ALGORITHM_XPRESS, nullptr, &h)) return false;
        p.bytes.resize(size);
        SIZE_T made = 0;
        const bool ok = c.decompress(h, file.data() + sizeof(Head), kept, p.bytes.data(), size, &made) && made == size;
        c.closeDecompressor(h);
        if (!ok) return false;
    }
    if (NameOf(p) != name) return false;
    *out = std::move(p);
    return true;
}

// --- a project's folder ---------------------------------------------------------------------------

// The thread that writes states aside, and the state it is to write next.
struct Folder::Aside {
    std::mutex m;
    std::condition_variable cv;
    std::optional<std::pair<Moment, std::function<void()>>> next;
    bool busy = false, stop = false;
    std::thread thread;
};

Folder::~Folder() {
    // What was asked to be written is written first.
    if (aside_) {
        {
            std::lock_guard<std::mutex> hold(aside_->m);
            aside_->stop = true;
        }
        aside_->cv.notify_all();
        if (aside_->thread.joinable()) aside_->thread.join();
    }
    // Closing the file lets go of both locks.
    if (lock_ != INVALID_HANDLE_VALUE) CloseHandle(lock_);
}

bool Folder::Take(const std::wstring &dir) {
    dir_ = dir;
    lock_ = CreateFileW((dir + L"\\lock").c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                        OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    // Nothing is written into it, but another file's bytes are not to be locked, nor one made elsewhere.
    BY_HANDLE_FILE_INFORMATION i{};
    if (lock_ != INVALID_HANDLE_VALUE && (IsLink(lock_) || !GetFileInformationByHandle(lock_, &i) || i.nNumberOfLinks > 1)) {
        ALOG(L"project: %s\\lock is a link", dir.c_str());
        linked_ = true;
        return false;
    }
    // Waits while another window removes something, which takes moments.
    if (lock_ == INVALID_HANDLE_VALUE || !LockByte(lock_, kOpen, 0)) return false;
    writable_ = LockByte(lock_, kWriter, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY);
    return true;
}

std::unique_ptr<Folder> Folder::Open(const std::wstring &dir, std::wstring *link) {
    if (link) link->clear();
    Info info;
    // Of a folder that is no project nothing more is looked at. Before anything is made in it, the lock among it.
    const bool named = IsLink(dir + L"\\project.ini");
    if (!named && !ReadInfo(dir, &info)) return nullptr;
    if (const std::wstring found = named ? L"project.ini" : LinkIn(dir); !found.empty()) {
        ALOG(L"project: %s is not opened: %s in it is a link", dir.c_str(), found.c_str());
        if (link) *link = found;
        return nullptr;
    }
    return OpenAsItIs(dir, link);
}

std::unique_ptr<Folder> Folder::OpenAsItIs(const std::wstring &dir, std::wstring *link) {
    std::unique_ptr<Folder> f(new Folder);
    // What it says is read once it is held, so that nothing it names is removed meanwhile.
    if (!ReadInfo(dir, &f->info_)) return nullptr;
    if (!f->Take(dir)) {
        if (link && f->linked_) *link = L"lock";
        return nullptr;
    }
    if (!ReadInfo(dir, &f->info_) || !ReadState(dir, &f->state_)) return nullptr;
    f->infoWritten_ = f->stateWritten_ = true;
    return f;
}

std::unique_ptr<Folder> Folder::New(const std::wstring &dir) {
    if (!paths::CreateDirectories(dir) || !In(dir).empty()) {
        ALOG(L"project: %s is not a folder to make one in", dir.c_str());
        return nullptr;
    }
    std::unique_ptr<Folder> f(new Folder);
    return f->Take(dir) && f->writable_ ? std::move(f) : nullptr;
}

void Folder::Discard(std::unique_ptr<Folder> f) {
    if (!f) return;
    const std::wstring dir = f->dir_;
    f.reset();
    for (const wchar_t *name : {L"\\project.ini", L"\\project.ini.new", L"\\state", L"\\state.new", L"\\picture.png", L"\\picture.png.new", L"\\lock"}) DeleteFileW((dir + name).c_str());
    for (const wchar_t *name : {L"\\new", L"\\pixels", L"\\files", L"\\wallpapers", L"\\components"}) secure::RemoveTree(dir + name);
    RemoveDirectoryW(dir.c_str());
}

bool Folder::Change(const Info &info) {
    if (!writable_) return false;
    if (infoWritten_ && info == info_) return true;
    const std::string text = SerializeInfo(info);
    if (!Replace(dir_ + L"\\project.ini", text.data(), text.size())) return false;
    info_ = info;
    infoWritten_ = true;
    return true;
}

bool Folder::WritePicture(const std::vector<uint8_t> &png) { return writable_ && !png.empty() && Replace(dir_ + L"\\picture.png", png.data(), png.size()); }

std::wstring Folder::Staging() const {
    const std::wstring dir = dir_ + L"\\new";
    return writable_ && CreateDirectoryW(dir.c_str(), nullptr) ? dir : L"";
}

bool Folder::TakeStaged(const std::wstring &id) {
    const Held from(dir_, L"\\new", false), to(dir_, L"\\wallpapers", true);
    return writable_ && from && to && MoveFileExW((dir_ + L"\\new\\wallpaper").c_str(), (dir_ + L"\\wallpapers\\" + id).c_str(), MOVEFILE_WRITE_THROUGH);
}

const Moment &Folder::state() const {
    Settle();
    return state_;
}

bool Folder::Write(const Moment &moment) {
    Settle();
    return WriteNow(moment);
}

void Folder::WriteAside(const Moment &moment, std::function<void()> failed) {
    if (!aside_) {
        aside_ = std::make_unique<Aside>();
        try {
            aside_->thread = std::thread([this] { Writing(); });
        } catch (const std::system_error &) {
            // Written here, then, as Write writes it.
        }
    }
    if (!aside_->thread.joinable()) {
        if (!WriteNow(moment) && failed) failed();
        return;
    }
    {
        std::lock_guard<std::mutex> hold(aside_->m);
        aside_->next.emplace(moment, std::move(failed));
    }
    aside_->cv.notify_all();
}

void Folder::Writing() {
    std::unique_lock<std::mutex> hold(aside_->m);
    for (;;) {
        aside_->cv.wait(hold, [this] { return aside_->stop || aside_->next.has_value(); });
        // Stopped only once nothing waits to be written.
        if (!aside_->next) break;
        auto [moment, failed] = std::move(*aside_->next);
        aside_->next.reset();
        aside_->busy = true;
        hold.unlock();
        if (!WriteNow(moment) && failed) failed();
        moment = {};
        failed = nullptr;
        hold.lock();
        aside_->busy = false;
        aside_->cv.notify_all();
    }
}

void Folder::Settle() const {
    if (!aside_) return;
    std::unique_lock<std::mutex> hold(aside_->m);
    aside_->cv.wait(hold, [this] { return !aside_->busy && !aside_->next; });
}

bool Folder::WriteNow(const Moment &moment) {
    if (!writable_) return false;
    if (stateWritten_ && state_ == moment) return true;
    const std::string text = Serialize(moment);
    if (text.size() > kMaxStateBytes || !Replace(dir_ + L"\\state", text.data(), text.size())) return false;
    state_ = moment;
    stateWritten_ = true;
    return true;
}

bool Folder::Gather(const Moment &moment, const std::wstring &library) {
    if (!writable_) return false;
    bool all = true;
    for (const std::wstring &id : Named(moment)) {
        // The wallpaper AnimeLogon comes with is wherever AnimeLogon is.
        if (id == kBundledWallpaper || gathered_.count(id)) continue;
        bool there = false, ok = true;
        if (id.size() == 64) {
            there = GetFileAttributesW((dir_ + L"\\files\\" + id + L".ini").c_str()) != INVALID_FILE_ATTRIBUTES;
            // The file, then what is said of it: only the two together are one.
            std::vector<std::wstring> names = there ? std::vector<std::wstring>() : In(library + L"\\files", id + L".*");
            std::optional<Held> held;
            if (!names.empty()) ok = (bool)held.emplace(dir_, L"\\files", true);
            std::stable_partition(names.begin(), names.end(), [&](const std::wstring &n) { return n != id + L".ini"; });
            for (const std::wstring &name : names) {
                const std::wstring to = dir_ + L"\\files\\" + name;
                ok = ok && Clear(to + L".new") && CopyFileW((library + L"\\files\\" + name).c_str(), (to + L".new").c_str(), TRUE) &&
                     MoveFileExW((to + L".new").c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
                there = ok;
            }
        } else {
            for (const wchar_t *kind : {L"\\wallpapers", L"\\components"}) {
                const std::wstring from = library + kind + L"\\" + id, to = dir_ + kind + L"\\" + id;
                if (there || GetFileAttributesW(to.c_str()) != INVALID_FILE_ATTRIBUTES) {
                    there = true;
                    continue;
                }
                if (GetFileAttributesW(from.c_str()) == INVALID_FILE_ATTRIBUTES) continue;
                const Held held(dir_, kind, true);
                if (held) secure::RemoveTree(to + L".new");
                ok = there = held && CopyFolder(from, to + L".new") && MoveFileExW((to + L".new").c_str(), to.c_str(), MOVEFILE_WRITE_THROUGH);
            }
        }
        if (there) gathered_.insert(id);
        if (!ok) ALOG(L"project: %s could not be copied from the library (%lu)", id.c_str(), GetLastError());
        all = all && ok;
    }
    return all;
}

std::wstring Folder::Put(const Pixels &pixels) {
    const std::wstring name = NameOf(pixels);
    if (!writable_ || name.empty()) return L"";
    // One thread writes a name at a time, and whoever puts the same meanwhile finds it there after: each would write
    // the same file beside it, and take the other's away.
    const struct Turn {
        Folder &f;
        const std::wstring &name;
        Turn(Folder &folder, const std::wstring &n) : f(folder), name(n) {
            std::unique_lock<std::mutex> hold(f.mutex_);
            f.put_.wait(hold, [this] { return !f.putting_.count(name); });
            f.putting_.insert(name);
        }
        ~Turn() {
            {
                std::lock_guard<std::mutex> hold(f.mutex_);
                f.putting_.erase(name);
            }
            f.put_.notify_all();
        }
    } turn(*this, name);
    // Written whole under this name, or not there.
    if (GetFileAttributesW(PixelsPath(name).c_str()) == INVALID_FILE_ATTRIBUTES) {
        const std::vector<uint8_t> file = Pack(pixels);
        const Held held(dir_, L"\\pixels", !file.empty());
        if (file.empty() || !held || !Replace(PixelsPath(name), file.data(), file.size())) return L"";
    }
    // Its sizes known here: the file just written is not opened again to read them (HeadFor), which took the
    // window a few milliseconds after each stroke of the bones' brush while the disk still had it.
    std::lock_guard<std::mutex> hold(mutex_);
    heads_[name] = {NumberOf(pixels.format), (uint32_t)pixels.width, (uint32_t)pixels.height};
    return name;
}

PixelsRef Folder::Get(const std::wstring &name) const {
    if (!IsPixelsName(name)) return nullptr;
    {
        std::lock_guard<std::mutex> hold(mutex_);
        if (const auto it = loaded_.find(name); it != loaded_.end())
            if (PixelsRef there = it->second.lock()) return there;
    }
    // Read and unpacked without the lock: a renderer made on another thread reads its pictures here, and
    // the window thread, asking for one already kept, does not wait for those.
    std::vector<uint8_t> file;
    auto p = std::make_shared<Pixels>();
    constexpr size_t kMost = (size_t)scenedraft::kMaxSide * scenedraft::kMaxSide * 4 + 4096;
    if (!Read(PixelsPath(name), &file, kMost) || !Unpack(file, name, p.get())) {
        ALOG(L"project: %s is missing or damaged", PixelsPath(name).c_str());
        return nullptr;
    }
    std::lock_guard<std::mutex> hold(mutex_);
    // Read meanwhile by another thread too: the one kept is given, so that both hold the same.
    if (const auto it = loaded_.find(name); it != loaded_.end())
        if (PixelsRef there = it->second.lock()) return there;
    for (auto it = loaded_.begin(); it != loaded_.end();) it = it->second.expired() ? loaded_.erase(it) : std::next(it);
    loaded_[name] = p;
    return p;
}

static bool ReadHead(const std::wstring &path, Head *head) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    uint8_t bytes[sizeof(Head)];
    DWORD got = 0;
    const bool ok = ReadFile(h, bytes, sizeof(bytes), &got, nullptr) && HeadOf(bytes, got, head);
    CloseHandle(h);
    return ok;
}

bool Folder::HeadFor(const std::wstring &name, uint32_t *format, int *width, int *height) const {
    if (!IsPixelsName(name)) return false;
    {
        std::lock_guard<std::mutex> hold(mutex_);
        if (const auto it = heads_.find(name); it != heads_.end()) {
            *format = it->second[0];
            *width = (int)it->second[1];
            *height = (int)it->second[2];
            return true;
        }
    }
    // Read without the lock, as Get reads; one not there is looked for again next time.
    Head head{};
    if (!ReadHead(PixelsPath(name), &head)) return false;
    std::lock_guard<std::mutex> hold(mutex_);
    heads_[name] = {head.format, head.width, head.height};
    *format = head.format;
    *width = (int)head.width;
    *height = (int)head.height;
    return true;
}

bool Folder::SizeOf(const std::wstring &name, int *width, int *height) const {
    uint32_t format = 0;
    return HeadFor(name, &format, width, height);
}

uint64_t Folder::VideoBytes(const std::wstring &name) const {
    uint32_t format = 0;
    int width = 0, height = 0;
    if (!HeadFor(name, &format, &width, &height) || format == NumberOf(scenedraft::Format::Rig)) return 0;
    const bool mask = format == NumberOf(scenedraft::Format::Mask);
    return scenedraft::VideoBytes(width, height, mask ? scenedraft::Format::Mask : scenedraft::Format::Color);
}

void Folder::Tidy() {
    Settle();
    if (!writable_ || !stateWritten_) return;
    UnlockByte(lock_, kOpen);
    if (LockByte(lock_, kOpen, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY)) {
        std::set<std::wstring> named = Named(state_);
        if (state_.animation) {
            for (const auto &[id, name] : state_.animation->scene.pixels) named.insert(name);
            named.insert(state_.animation->chosen.pixels);
            for (const auto &[id, mesh] : state_.animation->meshes) named.insert({mesh.finer, mesh.still});
            for (const auto &[id, parts] : state_.animation->lids) named.insert(parts.repair);
        }
        // Only what has a name of the project's making: anything else in the folder is the person's.
        for (const wchar_t *kind : {L"\\pixels", L"\\files", L"\\wallpapers", L"\\components"}) {
            const Held held(dir_, kind, false);
            if (!held) continue;
            for (const std::wstring &name : In(dir_ + kind)) {
                const std::wstring id = name.substr(0, name.find(L'.')), path = dir_ + kind + L"\\" + name;
                if ((!IsHex(id, 64) && !IsHex(id, 16)) || (named.count(id) && !IsNew(name))) continue;
                if (GetFileAttributesW(path.c_str()) & FILE_ATTRIBUTE_DIRECTORY) secure::RemoveTree(path);
                else DeleteFileW(path.c_str());
            }
        }
        for (const wchar_t *name : {L"\\state.new", L"\\project.ini.new", L"\\picture.png.new"}) DeleteFileW((dir_ + name).c_str());
        gathered_.clear();
        {
            std::lock_guard<std::mutex> hold(mutex_);
            heads_.clear();
        }
        UnlockByte(lock_, kOpen);
    }
    LockByte(lock_, kOpen, 0);
}

}  // namespace app::project
