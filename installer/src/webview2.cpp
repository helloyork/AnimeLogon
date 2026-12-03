#include "webview2.h"

#include <windows.h>
#include <softpub.h>
#include <wincrypt.h>
#include <winhttp.h>
#include <wintrust.h>

#include <string>
#include <vector>

#include "animelogon/log.h"
#include "animelogon/secure.h"
#include "animelogon/text.h"

namespace webview2 {

namespace {

using animelogon::Format;

// The bootstrapper is about 2 MB; anything much larger at its link is not it.
constexpr size_t kMostBytes = 32u << 20;

// GET https://<kBootstrapperHost><kBootstrapperPath>, following Microsoft's redirects to the file
// (WinHTTP follows them, never from https to http). Through the machine's proxy settings, which
// WinHTTP finds itself.
bool Download(std::vector<uint8_t> *body, std::wstring *why) {
    struct Handle {
        HINTERNET h = nullptr;
        ~Handle() {
            if (h) WinHttpCloseHandle(h);
        }
    } session, connection, request;
    session.h = WinHttpOpen(L"AnimeLogon-Setup", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                            WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session.h) {
        *why = Format(L"WinHTTP could not start (%lu)", GetLastError());
        return false;
    }
    // Resolving, connecting and sending; then each wait for more of the answer.
    WinHttpSetTimeouts(session.h, 15000, 15000, 30000, 60000);
    connection.h = WinHttpConnect(session.h, kBootstrapperHost, INTERNET_DEFAULT_HTTPS_PORT, 0);
    request.h = connection.h ? WinHttpOpenRequest(connection.h, L"GET", kBootstrapperPath, nullptr, WINHTTP_NO_REFERER,
                                                  WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE)
                             : nullptr;
    if (!request.h || !WinHttpSendRequest(request.h, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(request.h, nullptr)) {
        *why = Format(L"%s could not be reached (%lu)", kBootstrapperHost, GetLastError());
        return false;
    }
    DWORD status = 0, size = sizeof(status);
    WinHttpQueryHeaders(request.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                        &status, &size, WINHTTP_NO_HEADER_INDEX);
    if (status != 200) {
        *why = Format(L"the download answered %lu", status);
        return false;
    }
    for (;;) {
        uint8_t buffer[16384];
        DWORD got = 0;
        if (!WinHttpReadData(request.h, buffer, sizeof(buffer), &got)) {
            *why = Format(L"the download broke off (%lu)", GetLastError());
            return false;
        }
        if (!got) break;
        if (body->size() + got > kMostBytes) {
            *why = L"the download is larger than the bootstrapper can be";
            return false;
        }
        body->insert(body->end(), buffer, buffer + got);
    }
    if (body->empty()) {
        *why = L"the download was empty";
        return false;
    }
    return true;
}

}  // namespace

bool SignedByMicrosoft(const std::wstring &file, HANDLE handle, std::wstring *why) {
    WINTRUST_FILE_INFO info{};
    info.cbStruct = sizeof(info);
    info.pcwszFilePath = file.c_str();
    info.hFile = handle;
    WINTRUST_DATA data{};
    data.cbStruct = sizeof(data);
    data.dwUIChoice = WTD_UI_NONE;
    // Revocation is not asked about: it would need the network again, and the chain must end at
    // Microsoft's own root besides.
    data.fdwRevocationChecks = WTD_REVOKE_NONE;
    data.dwUnionChoice = WTD_CHOICE_FILE;
    data.pFile = &info;
    data.dwStateAction = WTD_STATEACTION_VERIFY;
    GUID action = WINTRUST_ACTION_GENERIC_VERIFY_V2;
    const LONG trust = WinVerifyTrust(static_cast<HWND>(INVALID_HANDLE_VALUE), &action, &data);
    bool ok = trust == ERROR_SUCCESS;
    if (!ok) *why = Format(L"its signature is not one Windows trusts (0x%08lx)", (unsigned long)trust);
    if (ok) {
        // The chain the signature was checked against: it must end at one of Microsoft's roots,
        // "Microsoft Root Certificate Authority 2011" (an application root) included.
        CRYPT_PROVIDER_DATA *provider = WTHelperProvDataFromStateData(data.hWVTStateData);
        CRYPT_PROVIDER_SGNR *signer = provider ? WTHelperGetProvSignerFromChain(provider, 0, FALSE, 0) : nullptr;
        CRYPT_PROVIDER_CERT *leaf = signer ? WTHelperGetProvCertFromChain(signer, 0) : nullptr;
        if (!signer || !signer->pChainContext || !leaf || !leaf->pCert) {
            *why = L"its signer could not be read";
            ok = false;
        } else {
            CERT_CHAIN_POLICY_PARA para{};
            para.cbSize = sizeof(para);
            para.dwFlags = MICROSOFT_ROOT_CERT_CHAIN_POLICY_CHECK_APPLICATION_ROOT_FLAG;
            CERT_CHAIN_POLICY_STATUS status{};
            status.cbSize = sizeof(status);
            if (!CertVerifyCertificateChainPolicy(CERT_CHAIN_POLICY_MICROSOFT_ROOT, signer->pChainContext, &para, &status) ||
                status.dwError != ERROR_SUCCESS) {
                *why = Format(L"its signature does not lead to a Microsoft root (0x%08lx)", (unsigned long)status.dwError);
                ok = false;
            }
            // Microsoft's roots also issue certificates under other names (drivers Microsoft signs for
            // their makers, for one); the bootstrapper's is Microsoft Corporation's own.
            wchar_t name[256] = {};
            CertGetNameStringW(leaf->pCert, CERT_NAME_SIMPLE_DISPLAY_TYPE, 0, nullptr, name, ARRAYSIZE(name));
            if (ok && wcscmp(name, L"Microsoft Corporation") != 0) {
                *why = Format(L"it is signed by %s, not Microsoft Corporation", name);
                ok = false;
            }
        }
    }
    data.dwStateAction = WTD_STATEACTION_CLOSE;
    WinVerifyTrust(static_cast<HWND>(INVALID_HANDLE_VALUE), &action, &data);
    return ok;
}

DWORD Install(const std::wstring &dir, DWORD timeoutMs, std::wstring *why) {
    std::vector<uint8_t> bytes;
    if (!Download(&bytes, why)) return ERROR_WINHTTP_CANNOT_CONNECT;
    ALOG(L"webview2: downloaded the bootstrapper (%zu bytes)", bytes.size());

    // Somewhere only administrators can write, so that nothing unelevated can change the file
    // between the check and the start; the handle held from the check to the start keeps writers out too.
    DWORD e = animelogon::secure::SecureDirectory(dir);
    if (e != ERROR_SUCCESS) {
        *why = Format(L"%s could not be made (%lu)", dir.c_str(), e);
        return e;
    }
    const std::wstring file = dir + L"\\MicrosoftEdgeWebview2Setup.exe";
    e = animelogon::secure::WriteBytes(file, bytes.data(), bytes.size(), animelogon::secure::kPrivateFileSddl);
    if (e != ERROR_SUCCESS) {
        *why = Format(L"the bootstrapper could not be written (%lu)", e);
        animelogon::secure::RemoveTree(dir);
        return e;
    }
    HANDLE held = animelogon::secure::OpenPlainFile(file, why);
    if (held == INVALID_HANDLE_VALUE || !held) {
        animelogon::secure::RemoveTree(dir);
        return ERROR_ACCESS_DENIED;
    }
    if (!SignedByMicrosoft(file, held, why)) {
        CloseHandle(held);
        animelogon::secure::RemoveTree(dir);
        return static_cast<DWORD>(TRUST_E_NOSIGNATURE);
    }

    // Quiet, for the whole machine (it runs elevated), and kept updated by Edge's updater.
    std::wstring line = L"\"" + file + L"\" /silent /install";
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(file.c_str(), line.data(), nullptr, nullptr, FALSE, 0, nullptr, dir.c_str(), &si, &pi)) {
        e = GetLastError();
        CloseHandle(held);
        animelogon::secure::RemoveTree(dir);
        *why = Format(L"the bootstrapper could not be started (%lu)", e);
        return e;
    }
    CloseHandle(held);
    CloseHandle(pi.hThread);
    const DWORD waited = WaitForSingleObject(pi.hProcess, timeoutMs);
    DWORD code = 0;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    if (waited != WAIT_OBJECT_0) {
        // Left to finish on its own; the file stays until it has.
        *why = Format(L"the bootstrapper was still running after %lu s", timeoutMs / 1000);
        return WAIT_TIMEOUT;
    }
    animelogon::secure::RemoveTree(dir);
    if (code != 0) {
        *why = Format(L"the bootstrapper ended with 0x%08lx", (unsigned long)code);
        return code;
    }
    return ERROR_SUCCESS;
}

}  // namespace webview2
