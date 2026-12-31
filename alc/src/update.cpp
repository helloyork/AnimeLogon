#include "update.h"

#include <windows.h>
#include <winhttp.h>

#include <cstdio>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string>
#include <vector>

#include "animelogon/beside.h"
#include "animelogon/sha256.h"
#include "animelogon/text.h"
#include "parserlink.h"
#include "signer.h"

namespace alc {
namespace fs = std::filesystem;

namespace {

std::wstring Lower(std::wstring s) {
    for (wchar_t &c : s) c = (wchar_t)towlower(c);
    return s;
}

// The machine's own architecture, even for an x64 alc emulated on ARM64.
const wchar_t *NativeArch() {
    USHORT process = 0, native = 0;
    if (IsWow64Process2(GetCurrentProcess(), &process, &native) && native == IMAGE_FILE_MACHINE_ARM64) return L"arm64";
#if defined(_M_ARM64)
    return L"arm64";
#else
    return L"x64";
#endif
}

std::wstring SelfPath() {
    wchar_t self[MAX_PATH * 2]{};
    GetModuleFileNameW(nullptr, self, ARRAYSIZE(self));
    return self;
}

// GET `url` (https), following redirects (GitHub's to where its files are); false with `why`, and
// `unreachable` set when no answer came at all (rather than an answer other than 200).
bool Download(const std::wstring &url, std::string *body, std::wstring *why, bool *unreachable) {
    URL_COMPONENTS parts{};
    parts.dwStructSize = sizeof(parts);
    wchar_t host[256]{}, path[2048]{};
    parts.lpszHostName = host;
    parts.dwHostNameLength = ARRAYSIZE(host);
    parts.lpszUrlPath = path;
    parts.dwUrlPathLength = ARRAYSIZE(path);
    wchar_t extra[2048]{};
    parts.lpszExtraInfo = extra;
    parts.dwExtraInfoLength = ARRAYSIZE(extra);
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &parts) || parts.nScheme != INTERNET_SCHEME_HTTPS) {
        *why = url + L" is not an https:// address";
        return false;
    }
    const std::wstring object = std::wstring(path) + extra;
    HINTERNET session = WinHttpOpen(L"alc/" ALC_VERSION, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (session) WinHttpSetTimeouts(session, 15000, 15000, 30000, 60000);
    HINTERNET connection = session ? WinHttpConnect(session, host, parts.nPort, 0) : nullptr;
    HINTERNET request = connection ? WinHttpOpenRequest(connection, L"GET", object.c_str(), nullptr, WINHTTP_NO_REFERER,
                                                        WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE)
                                   : nullptr;
    bool ok = request && WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
              WinHttpReceiveResponse(request, nullptr);
    DWORD status = 0, size = sizeof(status);
    if (ok) WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &size,
                                WINHTTP_NO_HEADER_INDEX);
    if (!ok) *why = animelogon::Format(L"%s could not be reached (%lu)", host, GetLastError()), *unreachable = true;
    else if (status != 200) *why = animelogon::Format(L"%s answered %lu", url.c_str(), status), ok = false;
    for (DWORD got = 0; ok;) {
        char buffer[16384];
        if (!WinHttpReadData(request, buffer, sizeof(buffer), &got)) {
            *why = L"the download from " + std::wstring(host) + L" broke off";
            *unreachable = true;
            ok = false;
        } else if (!got) {
            break;
        } else {
            body->append(buffer, got);
            if (body->size() > 64u << 20) *why = L"the download is too large", ok = false;
        }
    }
    if (request) WinHttpCloseHandle(request);
    if (connection) WinHttpCloseHandle(connection);
    if (session) WinHttpCloseHandle(session);
    return ok;
}

// The SHA-256 that SHA256SUMS.txt (`sums`) lists for `name`, lowercase; empty when it lists none.
std::wstring Listed(const std::string &sums, const std::wstring &name) {
    std::istringstream lines(sums);
    for (std::string line; std::getline(lines, line);) {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        const size_t space = line.find(' ');
        if (space == std::string::npos) continue;
        const size_t at = line.find_first_not_of(" *", space);
        if (at != std::string::npos && animelogon::FromUtf8(line.substr(at)) == name) return Lower(animelogon::FromUtf8(line.substr(0, space)));
    }
    return L"";
}

}  // namespace

std::wstring UpdateSource(const std::wstring &given, bool *mirror, std::wstring *why) {
    std::wstring source = given;
    if (source.empty()) {
        wchar_t value[2048]{};
        const DWORD n = GetEnvironmentVariableW(L"ALC_MIRROR", value, ARRAYSIZE(value));
        if (n > 0 && n < ARRAYSIZE(value)) source = value;
    }
    while (!source.empty() && iswspace(source.back())) source.pop_back();
    *mirror = !source.empty();
    if (source.empty()) return kReleaseBase;
    // The files are checked against the source's own list: an address anyone between could change
    // would let them change both.
    if (Lower(source).rfind(L"https://", 0) != 0) {
        *why = L"the mirror " + source + L" is not an https:// address";
        return L"";
    }
    if (source.back() != L'/') source += L'/';
    return source;
}

int Update(const std::wstring &given) {
    bool mirror = false;
    std::wstring why;
    const std::wstring source = UpdateSource(given, &mirror, &why);
    if (source.empty()) {
        std::fwprintf(stderr, L"alc could not be updated: %s\n", why.c_str());
        return 1;
    }
    const std::wstring self = SelfPath();
    const std::wstring asset = L"alc-" + std::wstring(NativeArch()) + L".exe";
    std::fwprintf(stdout, L"Downloading %s from %s ...\n", asset.c_str(), source.c_str());
    std::fflush(stdout);
    std::string sums, exe;
    bool unreachable = false;
    if (!Download(source + L"SHA256SUMS.txt", &sums, &why, &unreachable) || !Download(source + asset, &exe, &why, &unreachable)) {
        std::fwprintf(stderr, L"alc could not be updated: %s\n", why.c_str());
        if (!mirror && unreachable) std::fwprintf(stderr, L"Where GitHub is out of reach, give a mirror of the release alc-latest: alc update --mirror <https://...>, or set ALC_MIRROR.\n");
        return 1;
    }
    // The download is the file the source lists, or nothing is replaced.
    const std::wstring hash = animelogon::Sha256Of(exe.data(), exe.size());
    if (Listed(sums, asset) != hash) {
        std::fwprintf(stderr, L"alc could not be updated: %s is not the file SHA256SUMS.txt lists\n", asset.c_str());
        return 1;
    }
    {
        std::ifstream in(self, std::ios::binary);
        const std::string current((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        if (animelogon::Sha256Of(current.data(), current.size()) == hash) {
            std::fwprintf(stdout, L"alc %s is the newest already.\n", ALC_VERSION);
            return 0;
        }
    }
    // The running program can be renamed but not overwritten: it moves aside, and goes next time.
    const fs::path current = self, aside = fs::path(self).replace_extension(L".exe.old"), fresh = fs::path(self).replace_extension(L".exe.new");
    std::error_code ec;
    fs::remove(aside, ec);
    {
        std::ofstream out(fresh, std::ios::binary | std::ios::trunc);
        out.write(exe.data(), (std::streamsize)exe.size());
        if (!out) {
            std::fwprintf(stderr, L"alc could not be updated: %s could not be written\n", fresh.c_str());
            return 1;
        }
    }
    // A signed alc takes only a file signed under the same name (signer.h): the list above comes
    // from where the file does, and says nothing of who made it. The file is held from the check to
    // the move, so that what was checked is what takes this program's place.
    HANDLE held = CreateFileW(fresh.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    std::wstring ours, oursWhy, theirs, theirsWhy;
    const bool signedNow = animelogon::beside::MayCarrySignature(self);
    if (signedNow && held != INVALID_HANDLE_VALUE) {
        ours = TrustedSigner(self, INVALID_HANDLE_VALUE, &oursWhy);
        theirs = TrustedSigner(fresh.wstring(), held, &theirsWhy);
    }
    if (held == INVALID_HANDLE_VALUE || !UpdateMayReplace(signedNow, ours, oursWhy, theirs, theirsWhy, asset, &why)) {
        if (held == INVALID_HANDLE_VALUE) why = fresh.wstring() + L" could not be read";
        else CloseHandle(held);
        fs::remove(fresh, ec);
        std::fwprintf(stderr, L"alc could not be updated: %s\n", why.c_str());
        return 1;
    }
    // Read before the move: for the path of a running program Windows answers with that program's version.
    const std::wstring now = FileVersion(fresh);
    const bool moved = MoveFileExW(current.c_str(), aside.c_str(), MOVEFILE_REPLACE_EXISTING) && MoveFileExW(fresh.c_str(), current.c_str(), 0);
    const DWORD error = moved ? 0 : GetLastError();
    CloseHandle(held);
    if (!moved) {
        std::fwprintf(stderr, L"alc could not be updated: %s could not be replaced (%lu)\n", current.c_str(), error);
        MoveFileExW(aside.c_str(), current.c_str(), 0);
        fs::remove(fresh, ec);
        return 1;
    }
    std::fwprintf(stdout, L"alc is updated: %s to %s.\n", ALC_VERSION, now.empty() ? L"the newest" : now.c_str());
    return 0;
}

void CleanUpAfterUpdate() {
    std::error_code ec;
    fs::remove(fs::path(SelfPath()).replace_extension(L".exe.old"), ec);
}

}  // namespace alc
