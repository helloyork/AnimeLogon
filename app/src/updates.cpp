#include "updates.h"

#include <windows.h>
#include <winhttp.h>

#include <algorithm>
#include <cwctype>
#include <mutex>
#include <thread>
#include <vector>

#include "animelogon/log.h"
#include "animelogon/text.h"
#include "base64.h"
#include "json.h"

#pragma comment(lib, "winhttp.lib")

namespace updates {

using animelogon::Format;

const Place kGitHub{L"api.github.com", L"/repos/helloyork/AnimeLogon/releases/latest", nullptr,
                    L"https://github.com/helloyork/AnimeLogon/releases/download/",
                    L"https://github.com/helloyork/AnimeLogon/releases/tag/",
                    L"https://github.com/helloyork/AnimeLogon/releases"};
// GitCode serves the files of the latest release under the tag "latest" too.
const Place kGitCode{L"api.gitcode.com", L"/api/v5/repos/nominaawa/AnimeLogon/releases/latest",
                     L"https://gitcode.com/nominaawa/AnimeLogon/releases/download/latest/SHA256SUMS.txt",
                     L"https://gitcode.com/nominaawa/AnimeLogon/releases/download/",
                     L"https://gitcode.com/nominaawa/AnimeLogon/releases/",
                     L"https://gitcode.com/nominaawa/AnimeLogon/releases"};

namespace {

constexpr const wchar_t *kUserKey = L"Software\\AnimeLogon";
constexpr const wchar_t *kSwitch = L"CheckForUpdates";
constexpr const wchar_t *kNoticeClosed = L"NoticeClosed";
constexpr ULONGLONG kTicksADay = 24ull * 60 * 60 * 10000000;
// A release's answer is a few tens of kilobytes, most of it its notes.
constexpr size_t kMostBytes = 2u << 20;
// SHA256SUMS.txt is a line for each file.
constexpr size_t kMostSumsBytes = 16u << 10;
constexpr DWORD kTimeout = 10000;
// discover.json is a line or two, and the Discover page waits for it.
constexpr size_t kMostDiscoverBytes = 16u << 10;
constexpr DWORD kDiscoverTimeout = 5000;

std::wstring SetupName(const std::wstring &version) { return L"AnimeLogon-" + version + L"-setup.exe"; }

std::wstring Plain(const std::array<int, 3> &v) { return Format(L"%d.%d.%d", v[0], v[1], v[2]); }

const wchar_t *HostOf(const Place &place) { return &place == &kGitCode ? L"gitcode.com" : L"github.com"; }

}  // namespace

bool ParseVersion(std::wstring_view text, bool suffixed, std::array<int, 3> *out) {
    if (!text.empty() && (text[0] == L'v' || text[0] == L'V')) text.remove_prefix(1);
    std::array<int, 3> v{};
    size_t i = 0;
    for (int part = 0; part < 3; ++part) {
        if (part && (i >= text.size() || text[i++] != L'.')) return false;
        const size_t start = i;
        long n = 0;
        while (i < text.size() && text[i] >= L'0' && text[i] <= L'9' && i - start < 6) n = n * 10 + (text[i++] - L'0');
        if (i == start) return false;
        v[part] = (int)n;
    }
    if (i != text.size() && !(suffixed && text[i] == L'-' && i + 1 < text.size())) return false;
    *out = v;
    return true;
}

bool Newer(std::wstring_view released, std::wstring_view own) {
    std::array<int, 3> r{}, o{};
    if (!ParseVersion(released, false, &r)) return false;
    if (!ParseVersion(own, true, &o)) return true;  // a build without a version: anything released is newer
    return r > o;
}

bool ReadRelease(std::wstring_view text, Release *out) {
    json::Value v;
    if (!json::Parse(text, &v) || !v.IsObject()) return false;
    if (v[L"prerelease"].Bool() || v[L"draft"].Bool()) return false;
    std::array<int, 3> numbers{};
    if (!ParseVersion(v[L"tag_name"].Str(), false, &numbers)) return false;
    Release r;
    r.version = Plain(numbers);
    const std::wstring setup = SetupName(r.version);
    for (const json::Value &asset : v[L"assets"].Items())
        if (asset[L"name"].Str() == setup) r.setup = true;
    *out = std::move(r);
    return true;
}

bool ReadSums(std::wstring_view sums, Release *out) {
    constexpr std::wstring_view kBefore = L"AnimeLogon-", kAfter = L"-setup.exe";
    while (!sums.empty()) {
        const size_t end = sums.find_first_of(L"\r\n");
        const std::wstring_view line = sums.substr(0, end);
        sums.remove_prefix(end == std::wstring_view::npos ? sums.size() : end + 1);
        // The name is what follows the last space, or the asterisk of a file read as binary.
        const std::wstring_view name = line.substr(line.find_last_of(L" *") + 1);
        if (name.size() <= kBefore.size() + kAfter.size() || name.substr(0, kBefore.size()) != kBefore ||
            name.substr(name.size() - kAfter.size()) != kAfter)
            continue;
        std::array<int, 3> numbers{};
        if (!ParseVersion(name.substr(kBefore.size(), name.size() - kBefore.size() - kAfter.size()), false, &numbers)) continue;
        out->version = Plain(numbers);
        out->setup = true;
        return true;
    }
    return false;
}

bool MirrorCounts(std::wstring_view github, std::wstring_view mirror) { return !Newer(mirror, github); }

std::wstring DownloadLink(const Place &place, const std::wstring &version) {
    return std::wstring(place.downloadBase) + L"v" + version + L"/" + SetupName(version);
}

std::wstring PageLink(const Place &place, const std::wstring &version) { return std::wstring(place.pageBase) + L"v" + version; }

// --- asking over https -----------------------------------------------------------------------

namespace net {

// Requests over https that another thread can stop: the update check's and the reading of
// discover.json.
struct Requests {
    std::wstring agent;
    std::mutex m;
    bool stopping = false;
    // Requests waiting on the network, which Stop closes to end them: WinHTTP ends a blocked call
    // on a request whose handle is closed. Whoever takes one out of the list closes it.
    std::vector<HINTERNET> requests;

    // GET `url` (https only), waiting at most `timeout` ms for each step and reading at most `most`
    // bytes. With `probe`, only its first byte is asked for and nothing is read: whether it answers
    // is the point. False when it could not be reached, with WinHTTP's `error`.
    bool Get(const std::wstring &url, bool probe, DWORD timeout, size_t most, DWORD *status, std::string *body, DWORD *error) {
        *error = ERROR_SUCCESS;
        URL_COMPONENTS parts{};
        parts.dwStructSize = sizeof(parts);
        wchar_t host[256] = {}, path[2048] = {};
        parts.lpszHostName = host;
        parts.dwHostNameLength = ARRAYSIZE(host);
        parts.lpszUrlPath = path;
        parts.dwUrlPathLength = ARRAYSIZE(path);
        if (!WinHttpCrackUrl(url.c_str(), 0, 0, &parts) || parts.nScheme != INTERNET_SCHEME_HTTPS) {
            *error = ERROR_INVALID_PARAMETER;
            return false;
        }
        HINTERNET session = WinHttpOpen(agent.c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                                        WINHTTP_NO_PROXY_BYPASS, 0);
        if (!session) {
            *error = GetLastError();
            return false;
        }
        WinHttpSetTimeouts(session, (int)timeout, (int)timeout, (int)timeout, (int)timeout);
        HINTERNET connection = WinHttpConnect(session, host, parts.nPort, 0);
        HINTERNET request = connection ? WinHttpOpenRequest(connection, L"GET", path, nullptr, WINHTTP_NO_REFERER,
                                                            WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE)
                                       : nullptr;
        bool ok = request != nullptr;
        if (!ok) *error = GetLastError();
        if (ok) {
            std::lock_guard<std::mutex> hold(m);
            if (stopping) {
                WinHttpCloseHandle(request);
                request = nullptr;
                ok = false;
                *error = ERROR_WINHTTP_OPERATION_CANCELLED;
            } else {
                requests.push_back(request);
            }
        }
        const wchar_t *headers = probe ? L"Range: bytes=0-0" : L"Accept: application/json";
        if (ok && !(WinHttpSendRequest(request, headers, (DWORD)-1L, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
                    WinHttpReceiveResponse(request, nullptr))) {
            *error = GetLastError();
            ok = false;
        }
        if (ok) {
            DWORD size = sizeof(*status);
            ok = WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                     WINHTTP_HEADER_NAME_BY_INDEX, status, &size, WINHTTP_NO_HEADER_INDEX);
            if (!ok) *error = GetLastError();
        }
        while (ok && !probe && *status == 200) {
            char buffer[16384];
            DWORD got = 0;
            if (!WinHttpReadData(request, buffer, sizeof(buffer), &got)) *error = GetLastError(), ok = false;
            else if (!got) break;
            else if (body->size() + got > most) *error = ERROR_FILE_TOO_LARGE, ok = false;
            else body->append(buffer, got);
        }
        if (request) {
            std::lock_guard<std::mutex> hold(m);
            const auto at = std::find(requests.begin(), requests.end(), request);
            if (at != requests.end()) {
                requests.erase(at);
                WinHttpCloseHandle(request);
            }
        }
        if (connection) WinHttpCloseHandle(connection);
        WinHttpCloseHandle(session);
        return ok;
    }

    // Ends every request still waiting, and keeps new ones from starting.
    void Stop() {
        std::lock_guard<std::mutex> hold(m);
        stopping = true;
        for (HINTERNET request : requests) WinHttpCloseHandle(request);
        requests.clear();
    }
};

}  // namespace net

// --- the check -------------------------------------------------------------------------------

struct Check::State : net::Requests {
    Answer answer;
    std::thread thread;

    // The latest release at `place`; false when it did not answer with one.
    bool Ask(const Place &place, Release *release) {
        DWORD status = 0, error = 0;
        std::string body;
        ULONGLONG start = GetTickCount64();
        if (place.sums) {
            if (!Get(place.sums, false, kTimeout, kMostSumsBytes, &status, &body, &error))
                ALOG(L"update: %s could not be reached (%lu, after %llu ms)", place.sums, error, GetTickCount64() - start);
            else if (status != 200)
                ALOG(L"update: %s answered %lu", place.sums, status);
            else if (ReadSums(animelogon::FromUtf8(body), release))
                return true;
            else
                ALOG(L"update: %s names no setup program of a plain version", place.sums);
            body.clear();
            start = GetTickCount64();
        }
        const std::wstring url = std::wstring(L"https://") + place.host + place.path;
        if (!Get(url, false, kTimeout, kMostBytes, &status, &body, &error)) {
            ALOG(L"update: %s could not be reached (%lu, after %llu ms)", place.host, error, GetTickCount64() - start);
            return false;
        }
        if (status != 200) {
            ALOG(L"update: %s answered %lu", place.host, status);
            return false;
        }
        if (!ReadRelease(animelogon::FromUtf8(body), release)) {
            ALOG(L"update: %s answered with no release of a plain version", place.host);
            return false;
        }
        return true;
    }

    // Whether the setup program at `url` sends its first byte.
    bool Answers(const std::wstring &url) {
        DWORD status = 0, error = 0;
        const ULONGLONG start = GetTickCount64();
        const bool reached = Get(url, true, kTimeout, 0, &status, nullptr, &error), ok = reached && (status == 200 || status == 206);
        if (reached) ALOG(L"update: %s %s (%lu, %llu ms)", url.c_str(), ok ? L"answers" : L"does not answer", status, GetTickCount64() - start);
        else ALOG(L"update: %s could not be reached (%lu, after %llu ms)", url.c_str(), error, GetTickCount64() - start);
        return ok;
    }
};

Check::Check(std::wstring own, bool mirrorFirst, HWND window, UINT done) : state_(std::make_shared<State>()) {
    state_->agent = L"AnimeLogon/" + own;
    std::shared_ptr<State> s = state_;
    state_->thread = std::thread([s, own, mirrorFirst, window, done] {
        const Place *order[2] = {mirrorFirst ? &kGitCode : &kGitHub, mirrorFirst ? &kGitHub : &kGitCode};
        Release found[2];
        bool answered[2] = {};
        // Both at once: one that does not answer costs its timeout once, not twice.
        std::thread second([&] { answered[1] = s->Ask(*order[1], &found[1]); });
        answered[0] = s->Ask(*order[0], &found[0]);
        second.join();
        // A mirror ahead of GitHub is not believed (MirrorCounts). When GitHub does not answer, the
        // mirror is all there is.
        const int hub = mirrorFirst ? 1 : 0, mirror = 1 - hub;
        if (answered[hub] && answered[mirror] && !MirrorCounts(found[hub].version, found[mirror].version)) {
            ALOG(L"update: the mirror names %s, later than GitHub's %s; left out", found[mirror].version.c_str(),
                 found[hub].version.c_str());
            answered[mirror] = false;
        }

        Answer a;
        std::wstring newest;
        for (int i = 0; i < 2; ++i)
            if (answered[i] && (newest.empty() || Newer(found[i].version, newest))) newest = found[i].version;
        if (!answered[0] && !answered[1]) {
            a.outcome = Outcome::Failed;
        } else {
            a.place = answered[0] ? order[0] : order[1];
            if (!Newer(newest, own)) {
                a.outcome = Outcome::Current;
                ALOG(L"update: %s is the latest release", own.c_str());
            } else {
                a.outcome = Outcome::Newer;
                a.version = newest;
                // The mirror lags: only a place that has this version, with its setup program, is asked.
                for (int i = 0; i < 2 && a.download.empty(); ++i) {
                    if (!answered[i] || found[i].version != newest || !found[i].setup) continue;
                    const std::wstring link = DownloadLink(*order[i], newest);
                    if (!s->Answers(link)) continue;
                    a.download = link;
                    a.page = PageLink(*order[i], newest);
                    a.host = HostOf(*order[i]);
                    a.place = order[i];
                }
                ALOG(L"update: %s is out%s%s", newest.c_str(), a.host.empty() ? L"; no place sends it just now" : L", from ",
                     a.host.c_str());
            }
        }
        std::lock_guard<std::mutex> hold(s->m);
        if (s->stopping) return;
        s->answer = std::move(a);
        PostMessageW(window, done, 0, 0);
    });
}

Check::~Check() {
    state_->Stop();
    if (state_->thread.joinable()) state_->thread.join();
}

Answer Check::answer() const {
    std::lock_guard<std::mutex> hold(state_->m);
    return state_->answer;
}

bool Enabled() {
    DWORD value = 1, size = sizeof(value);
    if (RegGetValueW(HKEY_CURRENT_USER, kUserKey, kSwitch, RRF_RT_REG_DWORD, nullptr, &value, &size) != ERROR_SUCCESS) return true;
    return value != 0;
}

DWORD SetEnabled(bool on) {
    const DWORD value = on ? 1 : 0;
    return (DWORD)RegSetKeyValueW(HKEY_CURRENT_USER, kUserKey, kSwitch, REG_DWORD, &value, sizeof(value));
}

// --- the Discover page without Steam ---------------------------------------------------------

// raw.gitcode.com serves GitCode's copy, but has refused .json files for a time (403, "no preview
// yet"); the contents API always has the file, but not always an answer for people without an
// account (updates.h). gitcode.com/<owner>/<repo>/raw/... answers with the site's HTML. The mirror's
// default branch is main, as it was created.
const wchar_t *const kDiscoverUrls[3] = {
    L"https://raw.githubusercontent.com/helloyork/AnimeLogon/master/discover.json",
    L"https://raw.gitcode.com/nominaawa/AnimeLogon/raw/main/discover.json",
    L"https://api.gitcode.com/api/v5/repos/nominaawa/AnimeLogon/contents/discover.json?ref=main"};
// The places above as the page names them, and as the log does.
static const wchar_t *const kDiscoverHosts[3] = {L"github.com", L"gitcode.com", L"gitcode.com"};
static const wchar_t *const kDiscoverNames[3] = {L"github.com", L"gitcode.com", L"api.gitcode.com"};

bool IsDiscoverLink(std::wstring_view url) {
    constexpr std::wstring_view kScheme = L"https://";
    if (url.size() <= kScheme.size() || url.size() > 2048 || _wcsnicmp(url.data(), kScheme.data(), kScheme.size()) != 0) return false;
    // Nothing a browser or the shell reads in another way: spaces, quotes, backslashes, controls.
    for (const wchar_t c : url)
        if (c <= L' ' || c > L'~' || c == L'"' || c == L'\\') return false;
    // The host, up to where the path, query or fragment begins: a name, and at most a port. An
    // account ("name@") would let the link read as one host and open another.
    const std::wstring_view rest = url.substr(kScheme.size());
    const std::wstring_view authority = rest.substr(0, rest.find_first_of(L"/?#"));
    const size_t colon = authority.find(L':');
    const std::wstring_view host = authority.substr(0, colon);
    if (host.empty() || host.front() == L'.' || host.front() == L'-' || host.back() == L'.' || host.back() == L'-' ||
        host.find(L'.') == std::wstring_view::npos)
        return false;
    for (const wchar_t c : host)
        if (!iswalnum(c) && c != L'.' && c != L'-') return false;
    if (colon != std::wstring_view::npos) {
        const std::wstring_view port = authority.substr(colon + 1);
        if (port.empty() || port.size() > 5) return false;
        for (const wchar_t c : port)
            if (c < L'0' || c > L'9') return false;
    }
    return true;
}

bool IsStoreLink(std::wstring_view url) {
    constexpr std::wstring_view kStore = L"https://store.steampowered.com";
    if (!IsDiscoverLink(url) || url.size() < kStore.size() || _wcsnicmp(url.data(), kStore.data(), kStore.size()) != 0) return false;
    // The host ends there, with no port.
    return url.size() == kStore.size() || url[kStore.size()] == L'/' || url[kStore.size()] == L'?' || url[kStore.size()] == L'#';
}

namespace {

// One line of discover.json's text: line breaks, tabs and other controls become spaces, runs of
// spaces one, and it is cut at kMostDiscoverLine characters (never inside a character written as a
// pair). Empty when nothing is left.
std::wstring OneLine(std::wstring_view s) {
    std::wstring out;
    for (const wchar_t c : s) {
        const bool space = c < L' ' || c == L' ' || (c >= 0x7F && c <= 0x9F) || c == 0x2028 || c == 0x2029;
        if (space) {
            if (!out.empty() && out.back() != L' ') out += L' ';
        } else {
            out += c;
        }
    }
    if (out.size() > kMostDiscoverLine) {
        size_t n = kMostDiscoverLine;
        if (IS_HIGH_SURROGATE(out[n - 1])) --n;
        out.resize(n);
    }
    while (!out.empty() && out.back() == L' ') out.pop_back();
    return out;
}

// A language tag as the page knows them ("zh-Hans", "en"): letters, digits and hyphens.
bool IsLanguageTag(std::wstring_view tag) {
    if (tag.empty() || tag.size() > 16) return false;
    for (const wchar_t c : tag)
        if (!(c < 0x80 && (iswalnum(c) || c == L'-'))) return false;
    return true;
}

ULONGLONG Ticks(const FILETIME &t) { return (ULONGLONG)t.dwHighDateTime << 32 | t.dwLowDateTime; }

// The title bar's notice. One that cannot be read as it was meant (a link it may not open, no label, a
// moment that is none) is left out whole, rather than shown at a wrong time.
DiscoverContent::Notice ReadNotice(const json::Value &v);

// `text` or `button`: one string for every language (tag ""), or a string for each language tag.
std::vector<std::pair<std::wstring, std::wstring>> ReadLines(const json::Value &v) {
    std::vector<std::pair<std::wstring, std::wstring>> lines;
    if (v.IsString()) {
        std::wstring line = OneLine(v.Str());
        if (!line.empty()) lines.emplace_back(L"", std::move(line));
    } else if (v.IsObject()) {
        for (const auto &[tag, value] : v.Members()) {
            if (lines.size() == 16) break;
            if (!IsLanguageTag(tag) || !value.IsString()) continue;
            std::wstring line = OneLine(value.Str());
            if (!line.empty()) lines.emplace_back(tag, std::move(line));
        }
    }
    return lines;
}

}  // namespace

bool FromGitCodeContents(std::wstring_view answer, std::string *file) {
    json::Value v;
    std::vector<uint8_t> bytes;
    if (!json::Parse(answer, &v) || !v.IsObject() || v[L"type"].Str() != L"file" || v[L"encoding"].Str() != L"base64" ||
        !app::FromBase64(v[L"content"].Str(), &bytes))
        return false;
    file->assign(bytes.begin(), bytes.end());
    return true;
}

bool ReadDiscover(std::wstring_view text, DiscoverContent *content) {
    *content = {};
    if (!text.empty() && text[0] == L'\xFEFF') text.remove_prefix(1);  // a byte order mark, as Notepad writes one
    json::Value v;
    if (!json::Parse(text, &v) || !v.IsObject() || !v[L"format"].IsNumber() || v[L"format"].Num() < 1) return false;
    // A later format may say what this version cannot read: it is shown none of it.
    if (v[L"format"].Num() != 1) return true;
    content->text = ReadLines(v[L"text"]);
    if (IsDiscoverLink(v[L"link"].Str())) {
        content->link = v[L"link"].Str();
        content->button = ReadLines(v[L"button"]);
    }
    content->notice = ReadNotice(v[L"titleBar"]);
    return true;
}

namespace {

DiscoverContent::Notice ReadNotice(const json::Value &v) {
    DiscoverContent::Notice n;
    if (!v.IsObject() || !IsDiscoverLink(v[L"link"].Str())) return n;
    n.text = ReadLines(v[L"text"]);
    if (n.text.empty()) return n;
    n.id = OneLine(v[L"id"].Str());
    if (v[L"closeDays"].IsNumber()) n.closeDays = (int)std::clamp(v[L"closeDays"].Num(), 0.0, (double)kMostCloseDays);
    n.withUpdate = v[L"withUpdate"].Bool();
    n.primary = v[L"primary"].Bool();
    if (!v[L"from"].Str().empty() && !(n.from = ReadMoment(v[L"from"].Str(), false))) return n;
    if (!v[L"until"].Str().empty() && !(n.until = ReadMoment(v[L"until"].Str(), true))) return n;
    n.link = v[L"link"].Str();
    return n;
}

}  // namespace

std::optional<ULONGLONG> ReadMoment(std::wstring_view text, bool dayEnds) {
    // Digits where the shape has a 0, and otherwise the shape's own characters.
    const auto shaped = [&](std::wstring_view shape) {
        if (text.size() != shape.size()) return false;
        for (size_t i = 0; i < shape.size(); ++i)
            if (shape[i] == L'0' ? text[i] < L'0' || text[i] > L'9' : text[i] != shape[i]) return false;
        return true;
    };
    const bool day = shaped(L"0000-00-00");
    if (!day && !shaped(L"0000-00-00T00:00Z")) return {};
    const auto number = [&](size_t at, size_t digits) {
        WORD n = 0;
        for (size_t i = at; i < at + digits; ++i) n = (WORD)(n * 10 + (text[i] - L'0'));
        return n;
    };
    SYSTEMTIME st{};
    st.wYear = number(0, 4), st.wMonth = number(5, 2), st.wDay = number(8, 2);
    if (!day) st.wHour = number(11, 2), st.wMinute = number(14, 2);
    FILETIME ft;
    if (!SystemTimeToFileTime(&st, &ft)) return {};
    if (!day) return Ticks(ft);
    if (dayEnds) {
        const ULONGLONG next = Ticks(ft) + kTicksADay;
        ft = {(DWORD)next, (DWORD)(next >> 32)};
        if (!FileTimeToSystemTime(&ft, &st)) return {};
    }
    SYSTEMTIME utc;
    if (!TzSpecificLocalTimeToSystemTime(nullptr, &st, &utc) || !SystemTimeToFileTime(&utc, &ft)) return {};
    return Ticks(ft);
}

LONGLONG LocalDay(const SYSTEMTIME &local) {
    FILETIME ft{};
    SystemTimeToFileTime(&local, &ft);
    return (LONGLONG)(Ticks(ft) / kTicksADay);
}

bool ShowsNotice(const DiscoverContent::Notice &notice, bool enabled, Outcome outcome, ULONGLONG now, LONGLONG today,
                 const std::optional<Closed> &closed) {
    if (!enabled || notice.link.empty()) return false;
    if ((notice.from && now < *notice.from) || (notice.until && now >= *notice.until)) return false;
    if (!notice.withUpdate && outcome != Outcome::Current && outcome != Outcome::Failed) return false;
    // A clock set back since then does not keep it away.
    return !closed || closed->id != notice.id || today < closed->day || today >= closed->day + notice.closeDays;
}

bool ShowsNotice(const DiscoverContent::Notice &notice, Outcome outcome) {
    std::optional<Closed> closed;
    wchar_t value[kMostDiscoverLine + 32] = L"";
    DWORD size = sizeof(value);
    if (RegGetValueW(HKEY_CURRENT_USER, kUserKey, kNoticeClosed, RRF_RT_REG_SZ, nullptr, value, &size) == ERROR_SUCCESS) {
        wchar_t *end = value;
        const LONGLONG day = _wcstoi64(value, &end, 10);
        if (end != value && *end == L' ') closed = Closed{end + 1, day};
    }
    SYSTEMTIME local;
    GetLocalTime(&local);
    FILETIME now;
    GetSystemTimeAsFileTime(&now);
    return ShowsNotice(notice, Enabled(), outcome, Ticks(now), LocalDay(local), closed);
}

DWORD CloseNotice(const DiscoverContent::Notice &notice) {
    SYSTEMTIME local;
    GetLocalTime(&local);
    const std::wstring value = std::to_wstring(LocalDay(local)) + L" " + notice.id;
    return (DWORD)RegSetKeyValueW(HKEY_CURRENT_USER, kUserKey, kNoticeClosed, REG_SZ, value.c_str(),
                                  (DWORD)((value.size() + 1) * sizeof(wchar_t)));
}

namespace {

// The first `most` bytes of a small file, or false when it cannot be read or is larger.
bool ReadSmallFile(const std::wstring &file, size_t most, std::string *bytes) {
    HANDLE h = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    std::string data(most + 1, '\0');
    DWORD got = 0;
    const bool ok = ReadFile(h, data.data(), (DWORD)data.size(), &got, nullptr) && got <= most;
    CloseHandle(h);
    if (!ok) return false;
    data.resize(got);
    *bytes = std::move(data);
    return true;
}

}  // namespace

struct DiscoverCheck::State : net::Requests {
    DiscoverAnswer answer;
    std::thread thread;
};

DiscoverCheck::DiscoverCheck(std::wstring own, bool mirrorFirst, std::wstring file, HWND window, UINT done)
    : state_(std::make_shared<State>()) {
    state_->agent = L"AnimeLogon/" + own;
    std::shared_ptr<State> s = state_;
    state_->thread = std::thread([s, mirrorFirst, file, window, done] {
        const int order[3] = {mirrorFirst ? 1 : 0, mirrorFirst ? 0 : 1, 2};
        DiscoverAnswer a;
        a.done = true;
        if (!file.empty()) {
            std::string body;
            if (ReadSmallFile(file, kMostDiscoverBytes, &body) && ReadDiscover(animelogon::FromUtf8(body), &a.content)) a.host = L"file";
            else ALOG(L"discover: %s is not a discover.json", file.c_str());
        }
        for (int k = 0; file.empty() && k < 3 && a.host.empty(); ++k) {
            const int i = order[k];
            DWORD status = 0, error = 0;
            std::string body;
            const ULONGLONG start = GetTickCount64();
            // GitCode's API sends the file in base64 inside JSON: a third again as large, and more.
            const size_t most = i == 2 ? 2 * kMostDiscoverBytes : kMostDiscoverBytes;
            if (!s->Get(kDiscoverUrls[i], false, kDiscoverTimeout, most, &status, &body, &error))
                ALOG(L"discover: %s could not be reached (%lu, after %llu ms)", kDiscoverNames[i], error, GetTickCount64() - start);
            else if (status != 200)
                ALOG(L"discover: %s answered %lu", kDiscoverNames[i], status);
            else if (i == 2 && (!FromGitCodeContents(animelogon::FromUtf8(body), &body) || body.size() > kMostDiscoverBytes))
                ALOG(L"discover: %s answered with no file", kDiscoverNames[i]);
            else if (!ReadDiscover(animelogon::FromUtf8(body), &a.content))
                ALOG(L"discover: %s answered with no discover.json", kDiscoverNames[i]);
            else
                a.host = kDiscoverHosts[i];
        }
        if (!a.host.empty())
            ALOG(L"discover: %s says %zu line(s), %s; in the title bar, %s", a.host.c_str(), a.content.text.size(),
                 a.content.link.empty() ? L"no link" : a.content.link.c_str(),
                 a.content.notice.link.empty() ? L"nothing" : a.content.notice.link.c_str());
        std::lock_guard<std::mutex> hold(s->m);
        if (s->stopping) return;
        s->answer = std::move(a);
        PostMessageW(window, done, 0, 0);
    });
}

DiscoverCheck::~DiscoverCheck() {
    state_->Stop();
    if (state_->thread.joinable()) state_->thread.join();
}

DiscoverAnswer DiscoverCheck::answer() const {
    std::lock_guard<std::mutex> hold(state_->m);
    return state_->answer;
}

}  // namespace updates
