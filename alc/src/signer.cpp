#include "signer.h"

#include <softpub.h>
#include <wincrypt.h>
#include <wintrust.h>

namespace alc {

std::wstring TrustedSigner(const std::wstring &path, HANDLE file, std::wstring *why) {
    WINTRUST_FILE_INFO info{};
    info.cbStruct = sizeof(info);
    info.pcwszFilePath = path.c_str();
    info.hFile = file == INVALID_HANDLE_VALUE ? nullptr : file;
    WINTRUST_DATA data{};
    data.cbStruct = sizeof(data);
    data.dwUIChoice = WTD_UI_NONE;
    // Revocation is not asked about: where GitHub is out of reach and a mirror is used, the
    // certificate authority's lists often are too, and the certificates last a few days.
    data.fdwRevocationChecks = WTD_REVOKE_NONE;
    data.dwUnionChoice = WTD_CHOICE_FILE;
    data.pFile = &info;
    data.dwStateAction = WTD_STATEACTION_VERIFY;
    GUID action = WINTRUST_ACTION_GENERIC_VERIFY_V2;
    const LONG trust = WinVerifyTrust(static_cast<HWND>(INVALID_HANDLE_VALUE), &action, &data);
    std::wstring name;
    if (trust != ERROR_SUCCESS) {
        wchar_t code[16]{};
        swprintf_s(code, L"0x%08lx", (unsigned long)trust);
        *why = trust == TRUST_E_NOSIGNATURE ? L"it carries no signature" : std::wstring(L"its signature is not one Windows trusts (") + code + L")";
    } else {
        CRYPT_PROVIDER_DATA *provider = WTHelperProvDataFromStateData(data.hWVTStateData);
        CRYPT_PROVIDER_SGNR *signer = provider ? WTHelperGetProvSignerFromChain(provider, 0, FALSE, 0) : nullptr;
        CRYPT_PROVIDER_CERT *leaf = signer ? WTHelperGetProvCertFromChain(signer, 0) : nullptr;
        wchar_t text[512]{};
        if (leaf && leaf->pCert) CertGetNameStringW(leaf->pCert, CERT_NAME_SIMPLE_DISPLAY_TYPE, 0, nullptr, text, ARRAYSIZE(text));
        name = text;
        if (name.empty()) *why = L"its signer could not be read";
    }
    data.dwStateAction = WTD_STATEACTION_CLOSE;
    WinVerifyTrust(static_cast<HWND>(INVALID_HANDLE_VALUE), &action, &data);
    return name;
}

bool UpdateMayReplace(bool signedNow, const std::wstring &ours, const std::wstring &oursWhy, const std::wstring &theirs,
                      const std::wstring &theirsWhy, const std::wstring &asset, std::wstring *why) {
    if (!signedNow) return true;
    // A signed alc whose own signer cannot be told (a rehearsal's test certificate) has no name to
    // hold the download to, and takes none.
    if (ours.empty()) {
        *why = L"this alc is signed, but " + oursWhy + L", so it cannot tell whether " + asset + L" is from the same publisher";
        return false;
    }
    if (theirs.empty()) {
        *why = asset + L" is not signed as this alc is: " + theirsWhy;
        return false;
    }
    if (theirs != ours) {
        *why = asset + L" is signed by " + theirs + L", not by " + ours + L" as this alc is";
        return false;
    }
    return true;
}

}  // namespace alc
