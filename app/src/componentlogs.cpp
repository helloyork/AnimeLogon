#include "componentlogs.h"

#include <windows.h>

#include <algorithm>

#include "animelogon/alc.h"
#include "animelogon/components.h"
#include "animelogon/fronthost.h"
#include "animelogon/paths.h"
#include "animelogon/secure.h"
#include "animelogon/sha256.h"
#include "animelogon/text.h"

namespace app::componentlogs {
namespace {

using animelogon::backend::LoggedFailure;

// The last `most` bytes of `file`, from the start of a line when the file is longer. False when it is
// not there; `unreadable` when it is but cannot be read. Shared with the writer, which appends to it
// and turns it over while it is open here.
bool ReadEnd(const std::wstring &file, size_t most, std::string *out, bool *unreadable, bool *cut) {
    out->clear();
    HANDLE h = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        const DWORD e = GetLastError();
        if (e != ERROR_FILE_NOT_FOUND && e != ERROR_PATH_NOT_FOUND) *unreadable = true;
        return false;
    }
    LARGE_INTEGER size{};
    bool ok = GetFileSizeEx(h, &size) != FALSE;
    const uint64_t length = ok ? (uint64_t)size.QuadPart : 0;
    // One byte before where the room starts, to tell whether a line starts there.
    const uint64_t from = length > most ? length - most - 1 : 0;
    LARGE_INTEGER at{};
    at.QuadPart = (LONGLONG)from;
    ok = ok && SetFilePointerEx(h, at, nullptr, FILE_BEGIN);
    if (ok) {
        out->resize((size_t)(length - from));
        DWORD got = 0;
        ok = out->empty() || ReadFile(h, out->data(), (DWORD)out->size(), &got, nullptr);
        out->resize(ok ? got : 0);
    }
    CloseHandle(h);
    if (!ok) {
        *unreadable = true;
        return false;
    }
    if (length > most) {
        // From the first line that starts within the room: the byte before it ends a line.
        const size_t nl = out->find('\n');
        out->erase(0, nl == std::string::npos ? out->size() : nl + 1);
        *cut = true;
    }
    return true;
}

// A health file's count for `id`, disabled only while it is of the scripts as they are now (`hash`).
Health HealthOf(const std::wstring &file, const std::wstring &id, const std::wstring &hash) {
    animelogon::backend::Health health(file, true);
    health.Load();
    Health h;
    std::wstring counted;
    h.strikes = health.Strikes(id, &counted);
    h.disabled = h.strikes >= animelogon::backend::Health::kStrikes && !hash.empty() && counted == hash;
    return h;
}

}  // namespace

const wchar_t *NameOf(Side side) {
    switch (side) {
        case Side::Locked: return L"locked";
        case Side::Startup: return L"startup";
        default: return L"frontend";
    }
}

std::vector<std::wstring> LastLines(std::string_view text, size_t most, bool *trimmed) {
    std::vector<std::string_view> lines;
    size_t start = 0;
    while (start < text.size()) {
        size_t end = text.find('\n', start);
        const size_t next = end == std::string_view::npos ? text.size() : end + 1;
        if (end == std::string_view::npos) end = text.size();
        size_t stop = end;
        if (stop > start && text[stop - 1] == '\r') --stop;
        lines.push_back(text.substr(start, stop - start));
        start = next;
    }
    if (trimmed) *trimmed = lines.size() > most;
    const size_t first = lines.size() > most ? lines.size() - most : 0;
    std::vector<std::wstring> out;
    out.reserve(lines.size() - first);
    for (size_t i = first; i < lines.size(); ++i) out.push_back(animelogon::FromUtf8(lines[i]));
    return out;
}

bool LastFailure(const std::vector<std::wstring> &lines, LoggedFailure *out) {
    for (auto it = lines.rbegin(); it != lines.rend(); ++it)
        if (animelogon::backend::ReadFailureLine(*it, out)) return true;
    return false;
}

std::string ReadLogBytes(const std::wstring &file, size_t most, bool *unreadable, bool *cut) {
    bool bad = false, short_ = false;
    std::string now, before;
    ReadEnd(file, most, &now, &bad, &short_);
    // The rest of the room from the one before, which ends where this one began.
    if (!short_ && now.size() < most && ReadEnd(file + L".old", most - now.size(), &before, &bad, &short_)) {
        if (!before.empty() && before.back() != '\n') before += "\r\n";
        now = before + now;
    }
    if (unreadable) *unreadable = bad;
    if (cut) *cut = short_;
    return now;
}

Report Read(const std::wstring &id) {
    namespace paths = animelogon::paths;
    Report r;
    if (!animelogon::IsComponentId(id) || animelogon::IsBuiltInComponent(id)) return r;
    const std::wstring dir = animelogon::ComponentDir(id);
    std::vector<uint8_t> source;
    animelogon::alc::Component c;
    std::wstring why;
    if (!animelogon::secure::ReadFileBytes(dir + L"\\component.alc", &source, animelogon::alc::kMaxBytes) ||
        !animelogon::alc::Parse(std::string_view((const char *)source.data(), source.size()), &c, &why, animelogon::alc::ImportsFrom(dir, false)))
        return r;
    const bool hasBackend = c.backend.has_value(), hasFrontend = c.frontend.has_value();
    const auto add = [&](Side side, const std::wstring &path) {
        Log log;
        log.side = side;
        log.path = path;
        bool cut = false;
        const std::string bytes = ReadLogBytes(path, kMaxRead, &log.unreadable, &cut);
        bool more = false;
        // Every line read, for the last crash, which may be older than the lines shown.
        const std::vector<std::wstring> all = LastLines(bytes, (size_t)-1, nullptr);
        LoggedFailure f;
        if (LastFailure(all, &f) && (!r.crashed || f.when > r.crash.when)) {
            r.crashed = true;
            r.crashSide = side;
            r.crash = std::move(f);
        }
        more = all.size() > kMaxLines;
        log.lines.assign(more ? all.end() - kMaxLines : all.begin(), all.end());
        log.trimmed = more || cut;
        r.logs.push_back(std::move(log));
    };
    if (hasBackend) {
        add(Side::Locked, paths::UserDataDir() + L"\\backends\\" + id + L".log");
        add(Side::Startup, paths::LogDir() + L"\\backends\\" + id + L".log");
    }
    if (hasFrontend) add(Side::Frontend, paths::LogDir() + L"\\frontends\\" + id + L".log");

    // The service counts a backend's crashes against its component.alc, the lock screen a frontend's
    // against its script and modules (fronthost.h ReadScript).
    if (hasBackend)
        r.backend = HealthOf(paths::DataDir() + L"\\backend-health.ini", id, animelogon::Sha256Of(source.data(), source.size()).substr(0, 16));
    if (hasFrontend) r.frontend = HealthOf(paths::DataDir() + L"\\frontend-health.ini", id, animelogon::front::ReadScript(c, dir, false).hash);
    return r;
}

}  // namespace app::componentlogs
