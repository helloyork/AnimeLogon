#include "stagedcapabilities.h"

#include <windows.h>

#include <algorithm>
#include <optional>
#include <set>

#include "animelogon/alctext.h"
#include "animelogon/components.h"
#include "animelogon/log.h"
#include "animelogon/secure.h"
#include "animelogon/text.h"

namespace app {

using namespace animelogon;

namespace {

bool NotThere(DWORD e) { return e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND; }

// The component.alc files staged under `dir`: its own, or a package's components', each folder under
// components\ being one (a format 1 component is a file there, which can do nothing listed). False when
// that cannot be told.
bool StagedComponents(const std::wstring &dir, std::vector<std::pair<std::wstring, std::wstring>> *out) {  // the file, and its folder's name
    const std::wstring own = dir + L"\\component.alc";
    if (GetFileAttributesW(own.c_str()) != INVALID_FILE_ATTRIBUTES) out->emplace_back(own, L"");
    else if (!NotThere(GetLastError())) return false;
    WIN32_FIND_DATAW found{};
    HANDLE h = FindFirstFileW((dir + L"\\components\\*").c_str(), &found);
    if (h == INVALID_HANDLE_VALUE) return NotThere(GetLastError());
    do {
        const std::wstring name = found.cFileName;
        if (!(found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || name == L"." || name == L"..") continue;
        // Listed whether it is there or not: one that is not cannot be read below.
        out->emplace_back(dir + L"\\components\\" + name + L"\\component.alc", name);
    } while (FindNextFileW(h, &found));
    const DWORD ended = GetLastError();
    FindClose(h);
    return ended == ERROR_NO_MORE_FILES;
}

bool Same(const std::vector<alc::Capability> &a, const std::vector<alc::Capability> &b) {
    return std::equal(a.begin(), a.end(), b.begin(), b.end(),
                      [](const alc::Capability &x, const alc::Capability &y) { return x.id == y.id && x.details == y.details; });
}

}  // namespace

bool StagedCapabilities(const std::wstring &dir, std::vector<ComponentCapabilities> *list,
                        const std::function<bool(const std::wstring &folder)> &known) {
    std::vector<std::pair<std::wstring, std::wstring>> staged;
    if (!StagedComponents(dir, &staged)) {
        ALOG(L"import: the components staged in %s cannot be listed (%lu)", dir.c_str(), GetLastError());
        return false;
    }
    std::vector<ComponentCapabilities> out = *list;
    for (const auto &[file, folder] : staged) {
        std::vector<uint8_t> bytes;
        alc::Component c;
        std::wstring why;
        // Staged by this program a moment ago from what it checked; read again all the same.
        if (!secure::ReadFileBytes(file, &bytes, alc::kMaxBytes)) why = L"cannot be read";
        else if (alc::Parse(std::string_view((const char *)bytes.data(), bytes.size()), &c, &why,
                            alc::ImportsFrom(file.substr(0, file.find_last_of(L"\\/")), false)))
            why.clear();
        else if (why.empty()) why = L"does not read as a component";
        if (!why.empty()) {
            ALOG(L"import: what %s can do cannot be told: %s", file.c_str(), why.c_str());
            return false;
        }
        const auto said = [&c](const std::wstring &text) { return alc::InterfaceText(c, text); };
        ComponentCapabilities one{c.name.empty() ? folder : said(c.name), said(c.description), alc::CapabilitiesOf(c, said)};
        if (one.capabilities.empty() || (known && known(file.substr(0, file.find_last_of(L'\\'))))) continue;
        const bool listed = std::any_of(out.begin(), out.end(), [&](const ComponentCapabilities &o) {
            return o.name == one.name && Same(o.capabilities, one.capabilities);
        });
        if (!listed) out.push_back(std::move(one));
    }
    *list = std::move(out);
    return true;
}

bool BuildCapabilities(const std::wstring &dir, std::vector<ComponentCapabilities> *list, const std::atomic<bool> &cancel) {
    std::optional<std::set<std::string>> library;  // the key of each component the library has, once one is asked about
    std::vector<ComponentCapabilities> out = *list;
    const bool told = StagedCapabilities(dir, &out, [&](const std::wstring &folder) {
        if (cancel) return false;
        if (!library) {
            library.emplace();
            for (const ComponentEntry &e : ListComponents()) {
                if (cancel) return false;
                if (!e.builtIn && e.format2) library->insert(Format2KeyOf(ComponentDir(e.id)));
            }
            library->erase("");  // one that cannot be read
        }
        return library->count(Format2KeyOf(folder)) != 0;
    });
    if (!told || cancel) return false;
    *list = std::move(out);
    return true;
}

void WriteCapabilities(json::Writer &w, const std::wstring &what, int count, const std::vector<ComponentCapabilities> &list) {
    w.BeginObject().Member(L"type", L"capabilities").Member(L"what", what).Member(L"count", count);
    w.Key(L"components").BeginArray();
    for (const ComponentCapabilities &c : list) {
        w.BeginObject().Member(L"name", c.name).Member(L"description", c.description).Key(L"items").BeginArray();
        for (const alc::Capability &cap : c.capabilities) {
            w.BeginObject().Member(L"id", FromUtf8(cap.id)).Key(L"details").BeginArray();
            for (const std::wstring &d : cap.details) w.String(d);
            w.EndArray().EndObject();
        }
        w.EndArray().EndObject();
    }
    w.EndArray().EndObject();
}

}  // namespace app
