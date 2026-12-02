#include "update.h"

#include <windows.h>
#include <winhttp.h>

#include <cstdio>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "animelogon/sha256.h"
#include "animelogon/text.h"

namespace alc {
namespace fs = std::filesystem;

namespace {

constexpr const wchar_t *kHost = L"github.com";
constexpr const wchar_t *kPath = L"/helloyork/AnimeLogon/releases/download/alc-latest/";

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

// GET https://github.com<path>, following GitHub's redirects to where the file is; false with `why`.
bool Download(const std::wstring &path, std::string *body, std::wstring *why) {
    HINTERNET session = WinHttpOpen(L"alc", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    HINTERNET connection = session ? WinHttpConnect(session, kHost, INTERNET_DEFAULT_HTTPS_PORT, 0) : nullptr;
    HINTERNET request = connection ? WinHttpOpenRequest(connection, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER,
                                                        WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE)
                                   : nullptr;
    bool ok = request && WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
              WinHttpReceiveResponse(request, nullptr);
    DWORD status = 0, size = sizeof(status);
    if (ok) WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &size,
                                WINHTTP_NO_HEADER_INDEX);
    if (!ok) *why = animelogon::Format(L"github.com could not be reached (%lu)", GetLastError());
    else if (status != 200) *why = animelogon::Format(L"https://github.com%s answered %lu", path.c_str(), status), ok = false;
    for (DWORD got = 0; ok;) {
        char buffer[16384];
        if (!WinHttpReadData(request, buffer, sizeof(buffer), &got)) {
            *why = L"the download broke off";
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

}  // namespace

std::wstring UpdatedBy(const std::wstring &path) {
    const std::wstring p = Lower(path);
    if (p.find(L"\\node_modules\\") != std::wstring::npos) return L"npm i -g @animelogon/alc@latest";
    if (p.find(L"\\.vscode\\extensions\\") != std::wstring::npos || p.find(L"\\.vscode-insiders\\extensions\\") != std::wstring::npos)
        return L"the AnimeLogon extension for VS Code, which updates with the extension";
    return L"";
}

int SelfUpdate() {
    wchar_t self[MAX_PATH * 2]{};
    GetModuleFileNameW(nullptr, self, ARRAYSIZE(self));
    if (const std::wstring by = UpdatedBy(self); !by.empty()) {
        std::fwprintf(stderr, L"This alc is updated by %s.\n", by.c_str());
        return 1;
    }
    const std::wstring asset = L"alc-" + std::wstring(NativeArch()) + L".exe";
    std::string sums, exe;
    std::wstring why;
    if (!Download(std::wstring(kPath) + L"SHA256SUMS.txt", &sums, &why) || !Download(std::wstring(kPath) + asset, &exe, &why)) {
        std::fwprintf(stderr, L"alc could not be updated: %s\n", why.c_str());
        return 1;
    }
    // The download is the file the release lists, or nothing is replaced.
    const std::wstring hash = animelogon::Sha256Of(exe.data(), exe.size());
    std::istringstream lines(sums);
    bool listed = false;
    for (std::string line; std::getline(lines, line);) {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        const size_t space = line.find(' ');
        if (space == std::string::npos) continue;
        std::string name = line.substr(line.find_first_not_of(" *", space));
        if (animelogon::FromUtf8(name) == asset && Lower(animelogon::FromUtf8(line.substr(0, space))) == hash) listed = true;
    }
    if (!listed) {
        std::fwprintf(stderr, L"alc could not be updated: %s is not the file SHA256SUMS.txt lists\n", asset.c_str());
        return 1;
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
    if (!MoveFileExW(current.c_str(), aside.c_str(), MOVEFILE_REPLACE_EXISTING) || !MoveFileExW(fresh.c_str(), current.c_str(), 0)) {
        std::fwprintf(stderr, L"alc could not be updated: %s could not be replaced (%lu)\n", current.c_str(), GetLastError());
        MoveFileExW(aside.c_str(), current.c_str(), 0);
        return 1;
    }
    std::fwprintf(stdout, L"alc is updated: run alc --version to see which it is now.\n");
    return 0;
}

}  // namespace alc
