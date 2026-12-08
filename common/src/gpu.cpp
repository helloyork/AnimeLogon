#include "animelogon/gpu.h"

#include <cwctype>

#include "animelogon/library.h"
#include "animelogon/machine.h"
#include "animelogon/paths.h"
#include "animelogon/settings.h"

using Microsoft::WRL::ComPtr;

namespace animelogon::gpu {
namespace {

constexpr UINT kMicrosoft = 0x1414;  // Windows' software renderer, remote desktop's and the basic display adapters

bool Draws(const DXGI_ADAPTER_DESC1 &d) { return !(d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) && d.VendorId != kMicrosoft; }

bool Hex(wchar_t c) { return (c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f'); }

std::wstring Trimmed(const wchar_t *text) {
    std::wstring s = text;
    while (!s.empty() && iswspace(s.back())) s.pop_back();
    size_t i = 0;
    while (i < s.size() && iswspace(s[i])) ++i;
    return s.substr(i);
}

// The value of `name` (a program's full path) under the key, when it is text.
bool ReadEntry(HKEY key, const std::wstring &name, std::wstring *out) {
    wchar_t buf[512] = L"";
    DWORD bytes = sizeof(buf) - sizeof(wchar_t), type = 0;
    if (RegQueryValueExW(key, name.c_str(), nullptr, &type, reinterpret_cast<BYTE *>(buf), &bytes) != ERROR_SUCCESS ||
        type != REG_SZ)
        return false;
    buf[bytes / sizeof(wchar_t)] = L'\0';
    *out = buf;
    return true;
}

}  // namespace

std::wstring IdOf(const DXGI_ADAPTER_DESC1 &d) {
    wchar_t text[24];
    swprintf_s(text, L"%04x:%04x:%08x", d.VendorId & 0xFFFF, d.DeviceId & 0xFFFF, d.SubSysId);
    return text;
}

bool IsId(std::wstring_view text) {
    if (text.size() != 18 || text[4] != L':' || text[9] != L':') return false;
    for (size_t i = 0; i < text.size(); ++i)
        if (i != 4 && i != 9 && !Hex(text[i])) return false;
    return true;
}

std::vector<Card> Cards() {
    std::vector<Card> out;
    ComPtr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return out;
    ComPtr<IDXGIAdapter1> a;
    for (UINT i = 0; factory->EnumAdapters1(i, &a) != DXGI_ERROR_NOT_FOUND; ++i, a.Reset()) {
        DXGI_ADAPTER_DESC1 d{};
        if (FAILED(a->GetDesc1(&d)) || !Draws(d)) continue;
        const std::wstring id = IdOf(d);
        bool seen = false;
        for (const Card &c : out) seen = seen || c.id == id;
        if (!seen) out.push_back({id, Trimmed(d.Description)});
    }
    return out;
}

namespace {

// The `GpuPreference=` entry of the data, when it has one: entries are `name=value;` one after another.
bool FindPreference(std::wstring_view data, Preference *out) {
    constexpr std::wstring_view kName = L"gpupreference=";
    for (size_t at = 0; at + kName.size() <= data.size(); ++at) {
        if (at && data[at - 1] != L';') continue;
        bool match = true;
        for (size_t k = 0; k < kName.size() && match; ++k) match = towlower(data[at + k]) == kName[k];
        if (!match) continue;
        const std::wstring_view value = data.substr(at + kName.size(), data.find(L';', at) - (at + kName.size()));
        *out = value == L"1" ? Preference::PowerSaving : value == L"2" ? Preference::HighPerformance : Preference::None;
        return true;
    }
    return false;
}

}  // namespace

Preference ParsePreference(std::wstring_view data) {
    Preference p = Preference::None;
    FindPreference(data, &p);
    return p;
}

Preference WindowsPreference(HKEY hive) {
    HKEY key = nullptr;
    if (RegOpenKeyExW(hive, L"Software\\Microsoft\\DirectX\\UserGpuPreferences", 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS)
        return Preference::None;
    // The programs a person would pick there: the lock screen's, and the settings app, which is the
    // one the Start menu shows. Registry value names ignore case, as Windows' paths do. An entry that
    // keeps only other settings (HDR, say) says nothing about the card.
    const std::vector<std::wstring> now{machine::InstallDir(), paths::ModuleDir()}, before{library::Folder()};
    Preference found = Preference::None;
    bool done = false;
    for (const std::vector<std::wstring> &dirs : {now, before}) {
        for (const wchar_t *program : {L"overlay.exe", L"animelogon.exe"}) {
            for (std::wstring dir : dirs) {
                while (!dir.empty() && dir.back() == L'\\') dir.pop_back();
                std::wstring data;
                if (!done && !dir.empty() && ReadEntry(key, dir + L"\\" + program, &data)) done = FindPreference(data, &found);
            }
        }
    }
    RegCloseKey(key);
    return found;
}

const wchar_t *ToString(Preference p) {
    switch (p) {
        case Preference::PowerSaving: return L"power_saving";
        case Preference::HighPerformance: return L"high_performance";
        default: return L"none";
    }
}

bool Parse(std::wstring_view text, Preference *p) {
    for (const Preference v : {Preference::None, Preference::PowerSaving, Preference::HighPerformance})
        if (text == ToString(v)) return *p = v, true;
    return false;
}

bool MainDisplayAdapter(LUID *luid) {
    std::vector<DISPLAYCONFIG_PATH_INFO> paths;
    std::vector<DISPLAYCONFIG_MODE_INFO> modes;
    UINT32 pathCount = 0, modeCount = 0;
    LONG e = ERROR_INSUFFICIENT_BUFFER;
    // The displays may change between the two calls.
    for (int tries = 0; e == ERROR_INSUFFICIENT_BUFFER && tries < 4; ++tries) {
        if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &pathCount, &modeCount) != ERROR_SUCCESS) return false;
        paths.resize(pathCount);
        modes.resize(modeCount);
        e = QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &pathCount, paths.data(), &modeCount, modes.data(), nullptr);
    }
    if (e != ERROR_SUCCESS) return false;
    for (UINT32 i = 0; i < pathCount; ++i) {
        const DISPLAYCONFIG_PATH_SOURCE_INFO &source = paths[i].sourceInfo;
        if (source.modeInfoIdx >= modeCount || modes[source.modeInfoIdx].infoType != DISPLAYCONFIG_MODE_INFO_TYPE_SOURCE) continue;
        // The main display is the one at the desktop's origin.
        const POINTL &at = modes[source.modeInfoIdx].sourceMode.position;
        if (at.x || at.y) continue;
        *luid = source.adapterId;
        return true;
    }
    return false;
}

int ForDisplay(const std::vector<Adapter> &listed, const LUID &display) {
    const std::wstring *id = nullptr, *card = nullptr;
    bool several = false;
    for (const Adapter &a : listed) {
        if (!a.draws) continue;
        several = several || (card && *card != a.id);
        card = &a.id;
        if (a.luid.LowPart == display.LowPart && a.luid.HighPart == display.HighPart) id = &a.id;
    }
    if (!several || !id) return -1;
    for (size_t i = 0; i < listed.size(); ++i)
        if (listed[i].draws && listed[i].id == *id) return (int)i;
    return -1;
}

ComPtr<IDXGIAdapter1> Pick(std::wstring_view choice, Preference preference, std::wstring *why) {
    std::wstring said;
    ComPtr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) {
        if (why) *why = L"no DXGI factory -- Windows' default card";
        return nullptr;
    }
    ComPtr<IDXGIAdapter1> a;
    if (!choice.empty()) {
        for (UINT i = 0; factory->EnumAdapters1(i, &a) != DXGI_ERROR_NOT_FOUND; ++i, a.Reset()) {
            DXGI_ADAPTER_DESC1 d{};
            if (SUCCEEDED(a->GetDesc1(&d)) && Draws(d) && IdOf(d) == choice) {
                if (why) *why = L"render_gpu " + std::wstring(choice) + L" (" + Trimmed(d.Description) + L")";
                return a;
            }
        }
        said = L"render_gpu " + std::wstring(choice) + L" is not in this computer; ";
    }
    if (preference != Preference::None) {
        ComPtr<IDXGIFactory6> six;
        DXGI_ADAPTER_DESC1 d{};
        const DXGI_GPU_PREFERENCE p =
            preference == Preference::HighPerformance ? DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE : DXGI_GPU_PREFERENCE_MINIMUM_POWER;
        if (SUCCEEDED(factory.As(&six)) && SUCCEEDED(six->EnumAdapterByGpuPreference(0, p, IID_PPV_ARGS(&a))) &&
            SUCCEEDED(a->GetDesc1(&d)) && Draws(d)) {
            if (why)
                *why = said + L"Windows' graphics setting for AnimeLogon, " + ToString(preference) + L" (" +
                       Trimmed(d.Description) + L")";
            return a;
        }
        a.Reset();
    }
    LUID display{};
    const bool shown = MainDisplayAdapter(&display);
    if (shown) {
        std::vector<Adapter> listed;
        std::vector<ComPtr<IDXGIAdapter1>> adapters;
        for (UINT i = 0; factory->EnumAdapters1(i, &a) != DXGI_ERROR_NOT_FOUND; ++i, a.Reset()) {
            DXGI_ADAPTER_DESC1 d{};
            if (FAILED(a->GetDesc1(&d))) continue;
            listed.push_back({d.AdapterLuid, IdOf(d), Draws(d)});
            adapters.push_back(a);
        }
        if (const int at = ForDisplay(listed, display); at >= 0) {
            if (why) *why = said + L"the main display's card (" + NameOf(adapters[at].Get()) + L")";
            return adapters[at];
        }
    }
    if (why) {
        wchar_t where[64] = L"no display to go by";
        if (shown) swprintf_s(where, L"the main display is on adapter %08lx:%08lx", (unsigned long)display.HighPart, display.LowPart);
        *why = said + L"Windows' default card (" + NameOf(nullptr) + L"); " + where;
    }
    return nullptr;
}

ComPtr<IDXGIAdapter1> ForThisPerson(std::wstring *why) {
    return Pick(LoadSettings(false).render.gpu, WindowsPreference(HKEY_CURRENT_USER), why);
}

std::wstring NameOf(IDXGIAdapter1 *adapter) {
    ComPtr<IDXGIAdapter1> first;
    if (!adapter) {
        ComPtr<IDXGIFactory1> factory;
        if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))) || FAILED(factory->EnumAdapters1(0, &first))) return {};
        adapter = first.Get();
    }
    DXGI_ADAPTER_DESC1 d{};
    return SUCCEEDED(adapter->GetDesc1(&d)) ? Trimmed(d.Description) : std::wstring();
}

LUID LuidOf(IDXGIAdapter1 *adapter) {
    DXGI_ADAPTER_DESC1 d{};
    if (!adapter || FAILED(adapter->GetDesc1(&d))) return LUID{};
    return d.AdapterLuid;
}

std::wstring BrowserArgument(IDXGIAdapter1 *adapter) {
    const LUID luid = LuidOf(adapter);
    if (!luid.LowPart && !luid.HighPart) return {};
    return L"--use-adapter-luid=" + std::to_wstring(luid.HighPart) + L"," + std::to_wstring(luid.LowPart);
}

}  // namespace animelogon::gpu
