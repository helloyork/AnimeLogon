#include "steam_authors.h"

#include <windows.h>
#include <winhttp.h>

#include <algorithm>
#include <cstdlib>
#include <mutex>
#include <set>
#include <thread>

#include "animelogon/log.h"
#include "animelogon/text.h"
#include "animelogon/theme.h"

#include "json.h"

#pragma comment(lib, "winhttp.lib")

using namespace animelogon;

namespace app::steam_authors {

namespace {

constexpr wchar_t kApiHost[] = L"api.steampowered.com";
constexpr wchar_t kDetailsPath[] = L"/ISteamRemoteStorage/GetPublishedFileDetails/v1/";
constexpr wchar_t kCommunityHost[] = L"steamcommunity.com";
constexpr size_t kMostBytes = 1024 * 1024;  // far more than either answer is
constexpr size_t kMostItems = 100;          // asked of GetPublishedFileDetails at once
constexpr size_t kAskersAtOnce = 4;         // profiles asked for at the same time

// A 64-bit Steam id as Steam writes one: 17 digits for an individual account.
bool IsSteamId(const std::wstring &text) {
    if (text.size() != 17) return false;
    for (wchar_t c : text)
        if (c < L'0' || c > L'9') return false;
    return true;
}

// Text on one line, its ends trimmed: a name may hold line breaks.
std::wstring OneLine(const std::wstring &text) {
    std::wstring out;
    for (wchar_t c : text) out += (c < 0x20 || c == 0x7F) ? L' ' : c;
    return std::wstring(Trim(out));
}

// The five entities XML has, and numeric ones, in text that is not in a CDATA section.
std::string Unescaped(std::string_view text) {
    std::string out;
    for (size_t i = 0; i < text.size();) {
        if (text[i] != '&') {
            out += text[i++];
            continue;
        }
        const size_t end = text.find(';', i);
        if (end == std::string_view::npos || end - i > 10) {
            out += text[i++];
            continue;
        }
        const std::string_view name = text.substr(i + 1, end - i - 1);
        unsigned long code = 0;
        if (name == "amp") code = '&';
        else if (name == "lt") code = '<';
        else if (name == "gt") code = '>';
        else if (name == "quot") code = '"';
        else if (name == "apos") code = '\'';
        else if (name.size() > 1 && name[0] == '#') {
            const bool hex = name[1] == 'x' || name[1] == 'X';
            const std::string digits(name.substr(hex ? 2 : 1));
            char *stop = nullptr;
            code = digits.empty() ? 0 : std::strtoul(digits.c_str(), &stop, hex ? 16 : 10);
            if (!stop || *stop) code = 0;
        }
        if (code == 0 || code > 0x10FFFF || (code >= 0xD800 && code <= 0xDFFF)) {
            out += text[i++];
            continue;
        }
        // UTF-8 for the code point.
        if (code < 0x80) out += (char)code;
        else if (code < 0x800) out += (char)(0xC0 | (code >> 6)), out += (char)(0x80 | (code & 0x3F));
        else if (code < 0x10000)
            out += (char)(0xE0 | (code >> 12)), out += (char)(0x80 | ((code >> 6) & 0x3F)), out += (char)(0x80 | (code & 0x3F));
        else
            out += (char)(0xF0 | (code >> 18)), out += (char)(0x80 | ((code >> 12) & 0x3F)),
                out += (char)(0x80 | ((code >> 6) & 0x3F)), out += (char)(0x80 | (code & 0x3F));
        i = end + 1;
    }
    return out;
}

// One HTTPS request to `host`: a GET, or a POST of the form `form` when it is given. `body` gets
// the answer when the status is 200. False when it could not be made or answered otherwise in
// `timeout` milliseconds for each step.
bool Ask(HINTERNET session, const wchar_t *host, const std::wstring &path, const std::string *form, DWORD timeout,
         std::string *body, DWORD *status, DWORD *error) {
    *status = 0;
    *error = ERROR_SUCCESS;
    HINTERNET connection = WinHttpConnect(session, host, INTERNET_DEFAULT_HTTPS_PORT, 0);
    HINTERNET request = connection ? WinHttpOpenRequest(connection, form ? L"POST" : L"GET", path.c_str(), nullptr,
                                                        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE)
                                   : nullptr;
    // On the request, not the session, which several threads share.
    bool ok = request != nullptr && WinHttpSetTimeouts(request, (int)timeout, (int)timeout, (int)timeout, (int)timeout);
    if (ok) {
        const wchar_t *headers = form ? L"Content-Type: application/x-www-form-urlencoded" : WINHTTP_NO_ADDITIONAL_HEADERS;
        void *data = form ? (void *)form->data() : WINHTTP_NO_REQUEST_DATA;
        const DWORD length = form ? (DWORD)form->size() : 0;
        ok = WinHttpSendRequest(request, headers, form ? (DWORD)-1L : 0, data, length, length, 0) &&
             WinHttpReceiveResponse(request, nullptr);
    }
    if (ok) {
        DWORD size = sizeof(*status);
        ok = WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                                 status, &size, WINHTTP_NO_HEADER_INDEX);
    }
    if (!ok) *error = GetLastError();
    while (ok && *status == 200) {
        char buffer[16384];
        DWORD got = 0;
        if (!WinHttpReadData(request, buffer, sizeof(buffer), &got)) *error = GetLastError(), ok = false;
        else if (!got) break;
        else if (body->size() + got > kMostBytes) *error = ERROR_FILE_TOO_LARGE, ok = false;
        else body->append(buffer, got);
    }
    if (request) WinHttpCloseHandle(request);
    if (connection) WinHttpCloseHandle(connection);
    return ok && *status == 200;
}

}  // namespace

std::string DetailsForm(const std::vector<std::wstring> &items) {
    std::string form = "itemcount=" + std::to_string(items.size());
    for (size_t i = 0; i < items.size(); ++i)
        form += "&publishedfileids%5B" + std::to_string(i) + "%5D=" + ToUtf8(items[i]);
    return form;
}

std::map<std::wstring, std::wstring> ReadPublishers(std::wstring_view text) {
    std::map<std::wstring, std::wstring> out;
    json::Value v;
    if (!json::Parse(std::wstring(text), &v) || !v.IsObject()) return out;
    for (const json::Value &d : v[L"response"][L"publishedfiledetails"].Items()) {
        // An item Steam does not have, or will not show, answers with another result and no creator.
        if (d[L"result"].Num() != 1) continue;
        const std::wstring item = d[L"publishedfileid"].Str(), creator = d[L"creator"].Str();
        if (theme::IsWorkshopId(item) && IsSteamId(creator)) out[item] = creator;
    }
    return out;
}

std::wstring ReadProfileName(std::string_view xml) {
    constexpr std::string_view open = "<steamID>", close = "</steamID>", cdata = "<![CDATA[", cdataEnd = "]]>";
    const size_t start = xml.find(open);
    if (start == std::string_view::npos) return L"";
    const size_t from = start + open.size(), end = xml.find(close, from);
    if (end == std::string_view::npos) return L"";
    std::string_view inner = xml.substr(from, end - from);
    // Whitespace around the section is the document's layout, not the name.
    while (!inner.empty() && (inner.front() == ' ' || inner.front() == '\n' || inner.front() == '\r' || inner.front() == '\t'))
        inner.remove_prefix(1);
    std::string name;
    if (inner.substr(0, cdata.size()) == cdata) {
        const size_t stop = inner.find(cdataEnd);
        if (stop == std::string_view::npos) return L"";
        name = std::string(inner.substr(cdata.size(), stop - cdata.size()));
    } else {
        name = Unescaped(inner);
    }
    return OneLine(FromUtf8(name));
}

std::map<std::wstring, std::wstring> Names(const std::vector<std::wstring> &given, const std::atomic<bool> &cancel,
                                           unsigned seconds) {
    std::map<std::wstring, std::wstring> names;
    std::vector<std::wstring> items;
    for (const std::wstring &item : given)
        if (theme::IsWorkshopId(item) && std::find(items.begin(), items.end(), item) == items.end()) items.push_back(item);
    if (items.size() > kMostItems) items.resize(kMostItems);
    if (items.empty() || cancel) return names;

    const ULONGLONG start = GetTickCount64(), deadline = start + seconds * 1000ull;
    // What is left of the time, for each step of the next request; none when it is up.
    const auto left = [deadline]() -> DWORD {
        const ULONGLONG now = GetTickCount64();
        return now >= deadline ? 0 : (DWORD)std::min<ULONGLONG>(deadline - now, 0x7FFFFFFF);
    };
    HINTERNET session = WinHttpOpen(L"AnimeLogon", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                                    WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) {
        ALOG(L"import: Steam cannot be asked who made the Workshop items (%lu)", GetLastError());
        return names;
    }

    std::string body;
    DWORD status = 0, error = 0;
    const std::string form = DetailsForm(items);
    if (!Ask(session, kApiHost, kDetailsPath, &form, left(), &body, &status, &error)) {
        ALOG(L"import: %s did not say who made the Workshop items (%lu, %lu, after %llu ms)", kApiHost, status, error,
             GetTickCount64() - start);
        WinHttpCloseHandle(session);
        return names;
    }
    const std::map<std::wstring, std::wstring> publishers = ReadPublishers(FromUtf8(body));

    // Each publisher's profile once, a few at a time, until the time is up.
    std::vector<std::wstring> accounts;
    for (const auto &[item, account] : publishers)
        if (std::find(accounts.begin(), accounts.end(), account) == accounts.end()) accounts.push_back(account);
    std::map<std::wstring, std::wstring> byAccount;
    std::mutex m;
    size_t next = 0;
    const auto asker = [&] {
        for (;;) {
            std::wstring account;
            {
                std::lock_guard<std::mutex> hold(m);
                if (next >= accounts.size() || cancel || !left()) return;
                account = accounts[next++];
            }
            std::string xml;
            DWORD answered = 0, failed = 0;
            const bool ok = Ask(session, kCommunityHost, L"/profiles/" + account + L"/?xml=1", nullptr, left(), &xml, &answered, &failed);
            const std::wstring name = ok ? ReadProfileName(xml) : L"";
            std::lock_guard<std::mutex> hold(m);
            if (!name.empty()) byAccount[account] = name;
            else if (!ok) ALOG(L"import: %s did not give the name of a Workshop author (%lu, %lu)", kCommunityHost, answered, failed);
        }
    };
    {
        std::vector<std::thread> askers;
        // Waited for however this ends, and the session closed after them: one more thread may not have the memory to start.
        const struct Join {
            std::vector<std::thread> &askers;
            HINTERNET session;
            ~Join() {
                for (std::thread &t : askers) t.join();
                WinHttpCloseHandle(session);
            }
        } join{askers, session};
        for (size_t i = 1; i < std::min(kAskersAtOnce, accounts.size()); ++i) askers.emplace_back(asker);
        asker();
    }

    for (const auto &[item, account] : publishers) {
        const auto name = byAccount.find(account);
        if (name != byAccount.end()) names[item] = name->second;
    }
    ALOG(L"import: Steam named the authors of %zu of %zu Workshop item(s) in %llu ms", names.size(), items.size(),
         GetTickCount64() - start);
    return names;
}

}  // namespace app::steam_authors
