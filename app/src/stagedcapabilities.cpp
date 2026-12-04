#include "stagedcapabilities.h"

#include <windows.h>

#include <algorithm>

#include "animelogon/alctext.h"
#include "animelogon/secure.h"
#include "animelogon/text.h"

namespace app {

using namespace animelogon;

namespace {

// The component.alc files staged under `dir`: its own, or a package's components'.
std::vector<std::pair<std::wstring, std::wstring>> StagedComponents(const std::wstring &dir) {
    std::vector<std::pair<std::wstring, std::wstring>> out;  // the file, and its folder's name
    const std::wstring own = dir + L"\\component.alc";
    if (GetFileAttributesW(own.c_str()) != INVALID_FILE_ATTRIBUTES) out.emplace_back(own, L"");
    WIN32_FIND_DATAW found{};
    HANDLE h = FindFirstFileW((dir + L"\\components\\*").c_str(), &found);
    if (h == INVALID_HANDLE_VALUE) return out;
    do {
        const std::wstring name = found.cFileName;
        if (!(found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || name == L"." || name == L"..") continue;
        const std::wstring file = dir + L"\\components\\" + name + L"\\component.alc";
        if (GetFileAttributesW(file.c_str()) != INVALID_FILE_ATTRIBUTES) out.emplace_back(file, name);
    } while (FindNextFileW(h, &found));
    FindClose(h);
    return out;
}

bool Same(const std::vector<alc::Capability> &a, const std::vector<alc::Capability> &b) {
    return std::equal(a.begin(), a.end(), b.begin(), b.end(),
                      [](const alc::Capability &x, const alc::Capability &y) { return x.id == y.id && x.details == y.details; });
}

}  // namespace

std::vector<ComponentCapabilities> StagedCapabilities(const std::vector<std::wstring> &dirs) {
    std::vector<ComponentCapabilities> out;
    for (const std::wstring &dir : dirs)
        for (const auto &[file, folder] : StagedComponents(dir)) {
            std::vector<uint8_t> bytes;
            alc::Component c;
            std::wstring why;
            // Staged by this program a moment ago from what it checked; read again all the same.
            if (!secure::ReadFileBytes(file, &bytes, alc::kMaxBytes) ||
                !alc::Parse(std::string_view((const char *)bytes.data(), bytes.size()), &c, &why,
                            alc::ImportsFrom(file.substr(0, file.find_last_of(L"\\/")), false)))
                continue;
            const auto said = [&c](const std::wstring &text) { return alc::InterfaceText(c, text); };
            ComponentCapabilities one{c.name.empty() ? folder : said(c.name), said(c.description), alc::CapabilitiesOf(c, said)};
            if (one.capabilities.empty()) continue;
            const bool listed = std::any_of(out.begin(), out.end(), [&](const ComponentCapabilities &o) {
                return o.name == one.name && Same(o.capabilities, one.capabilities);
            });
            if (!listed) out.push_back(std::move(one));
        }
    return out;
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
