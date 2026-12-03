// The installer's check on Microsoft's WebView2 bootstrapper before it runs it (installer/src/webview2.h),
// against files on this machine: the WebView2 loader Microsoft signed, the same bytes changed, and a
// program of this build, which nobody signed.
#include <windows.h>

#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "animelogon/text.h"
#include "check.h"
#include "webview2.h"

namespace {

std::wstring TestFolder(const wchar_t *name) {
    wchar_t temp[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, temp);
    std::wstring dir = std::wstring(temp) + L"animelogon-tests-" + name + L"-" + std::to_wstring(GetCurrentProcessId());
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir;
}

std::vector<char> Bytes(const std::wstring &file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

void Put(const std::wstring &file, const std::vector<char> &bytes) {
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
}

}  // namespace

TEST(OnlyAProgramMicrosoftSignedPassesForTheWebView2Bootstrapper) {
    const std::wstring loader = animelogon::FromUtf8(ANIMELOGON_WEBVIEW2_LOADER);
    std::wstring why;
    CHECK(webview2::SignedByMicrosoft(loader, nullptr, &why));

    // One byte changed in the middle: the signature no longer matches.
    const std::wstring dir = TestFolder(L"webview2");
    std::vector<char> bytes = Bytes(loader);
    CHECK(bytes.size() > 4096);
    bytes[bytes.size() / 2] ^= 0x5a;
    const std::wstring changed = dir + L"\\changed.dll";
    Put(changed, bytes);
    why.clear();
    CHECK(!webview2::SignedByMicrosoft(changed, nullptr, &why) && !why.empty());

    // This test program: built here, signed by nobody.
    wchar_t self[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    why.clear();
    CHECK(!webview2::SignedByMicrosoft(self, nullptr, &why) && !why.empty());

    DeleteFileW(changed.c_str());
    RemoveDirectoryW(dir.c_str());
}
