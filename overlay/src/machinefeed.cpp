// winsock2 before windows.h (machinefeed.h): iphlpapi needs its types.
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>

#include "machinefeed.h"

#include <netlistmgr.h>
#include <pdh.h>
#include <pdhmsg.h>
#include <wlanapi.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "animelogon/log.h"
#include "readings.h"

using Microsoft::WRL::ComPtr;
namespace data = animelogon::data;

namespace {

constexpr DWORD kTickMs = 1000;
constexpr ULONGLONG kDriveMs = 30000, kRestartMs = 30000, kNetworkMs = 2000;

uint64_t Ticks(const FILETIME &f) { return (uint64_t)f.dwHighDateTime << 32 | f.dwLowDateTime; }

uint64_t UtcNow() {
    FILETIME utc{};
    GetSystemTimeAsFileTime(&utc);
    return Ticks(utc);
}

// When Windows started, to the second, so that reading it again gives the same value.
uint64_t BootAt() {
    const uint64_t up = GetTickCount64() / 1000 * 10000000ull;
    const uint64_t now = UtcNow() / 10000000ull * 10000000ull;
    return now > up ? now - up : 0;
}

// Processor time in use since the last call (GetSystemTimes); -1 the first time.
class Cpu {
public:
    float Read() {
        FILETIME idle{}, kernel{}, user{};
        if (!GetSystemTimes(&idle, &kernel, &user)) return -1.0f;
        const uint64_t i = Ticks(idle), k = Ticks(kernel), u = Ticks(user);
        const float share = primed_ ? readings::CpuShare(idle_, kernel_, user_, i, k, u) : -1.0f;
        idle_ = i, kernel_ = k, user_ = u;
        primed_ = true;
        return share;
    }

private:
    uint64_t idle_ = 0, kernel_ = 0, user_ = 0;
    bool primed_ = false;
};

// The graphics adapters' engines from Windows' "GPU Engine" counters. Adapters without a WDDM 2
// driver keep no such counters: the counter then cannot be added and the GPU stays unknown.
class Gpu {
public:
    Gpu() {
        if (PdhOpenQueryW(nullptr, 0, &query_) != ERROR_SUCCESS) return;
        if (PdhAddEnglishCounterW(query_, L"\\GPU Engine(*)\\Utilization Percentage", 0, &counter_) != ERROR_SUCCESS) {
            ALOG(L"machine: Windows keeps no GPU engine counters here -- the GPU is not shown");
            return;
        }
        ok_ = PdhCollectQueryData(query_) == ERROR_SUCCESS;
    }
    ~Gpu() {
        if (query_) PdhCloseQuery(query_);
    }

    float Read() {
        if (!ok_ || PdhCollectQueryData(query_) != ERROR_SUCCESS) return -1.0f;
        DWORD bytes = 0, count = 0;
        PDH_STATUS s = PdhGetFormattedCounterArrayW(counter_, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100, &bytes, &count, nullptr);
        if (s != (PDH_STATUS)PDH_MORE_DATA || !bytes) return count == 0 && s == ERROR_SUCCESS ? 0.0f : -1.0f;
        buffer_.resize(bytes);
        auto *items = reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W *>(buffer_.data());
        if (PdhGetFormattedCounterArrayW(counter_, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100, &bytes, &count, items) != ERROR_SUCCESS) return -1.0f;
        std::vector<std::pair<std::wstring, double>> samples;
        samples.reserve(count);
        for (DWORD i = 0; i < count; ++i)
            if (items[i].szName && (items[i].FmtValue.CStatus == PDH_CSTATUS_VALID_DATA || items[i].FmtValue.CStatus == PDH_CSTATUS_NEW_DATA))
                samples.emplace_back(items[i].szName, items[i].FmtValue.doubleValue);
        return readings::BusiestEngine(samples);
    }

private:
    PDH_HQUERY query_ = nullptr;
    PDH_HCOUNTER counter_ = nullptr;
    bool ok_ = false;
    std::vector<BYTE> buffer_;
};

void ReadMemory(data::Machine *m) {
    MEMORYSTATUSEX s{sizeof(s)};
    if (!GlobalMemoryStatusEx(&s) || !s.ullTotalPhys) return;
    m->memoryTotal = (double)s.ullTotalPhys;
    m->memoryUsed = (double)(s.ullTotalPhys - s.ullAvailPhys);
    m->memory = readings::Share(m->memoryUsed, m->memoryTotal);
}

// The drive Windows is on.
void ReadDrive(data::Machine *m) {
    wchar_t windows[MAX_PATH] = L"";
    const UINT n = GetWindowsDirectoryW(windows, ARRAYSIZE(windows));
    if (n < 3 || n >= ARRAYSIZE(windows)) return;
    windows[3] = L'\0';  // "C:\"
    ULARGE_INTEGER available{}, total{}, free{};
    if (!GetDiskFreeSpaceExW(windows, &available, &total, &free) || !total.QuadPart) return;
    m->diskTotal = (double)total.QuadPart;
    m->diskFree = (double)free.QuadPart;
    m->disk = readings::Share(m->diskTotal - m->diskFree, m->diskTotal);
}

bool KeyExists(const wchar_t *path) {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0, KEY_READ | KEY_WOW64_64KEY, &key) != ERROR_SUCCESS) return false;
    RegCloseKey(key);
    return true;
}

// Windows Update and the servicing stack each leave a key while a restart is needed to finish what
// they installed.
bool RestartPending() {
    return KeyExists(L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\WindowsUpdate\\Auto Update\\RebootRequired") ||
           KeyExists(L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Component Based Servicing\\RebootPending");
}

// The WLAN service, loaded from System32 when there is a Wi-Fi connection to ask about: a machine
// without the service (or without wlanapi.dll) simply has no signal and no Wi-Fi name from it.
class Wlan {
public:
    ~Wlan() {
        if (handle_ && close_) close_(handle_, nullptr);
        if (dll_) FreeLibrary(dll_);
    }

    // The Wi-Fi network the adapter `adapter` is connected to: its name and signal quality (0..1).
    bool Query(const GUID &adapter, std::wstring *name, float *signal) {
        if (!Open()) return false;
        DWORD size = 0;
        WLAN_CONNECTION_ATTRIBUTES *a = nullptr;
        const DWORD e = query_(handle_, &adapter, wlan_intf_opcode_current_connection, nullptr, &size, reinterpret_cast<PVOID *>(&a), nullptr);
        if (e != ERROR_SUCCESS || !a) {
            if (e != said_) ALOG(L"machine: the Wi-Fi connection could not be read (%lu) -- no Wi-Fi name or signal", e);
            said_ = e;
            return false;
        }
        said_ = ERROR_SUCCESS;
        const bool connected = a->isState == wlan_interface_state_connected;
        if (connected) {
            const DOT11_SSID &ssid = a->wlanAssociationAttributes.dot11Ssid;
            *name = readings::SsidText(ssid.ucSSID, ssid.uSSIDLength);
            *signal = (float)std::clamp((int)a->wlanAssociationAttributes.wlanSignalQuality, 0, 100) / 100.0f;
        }
        free_(a);
        return connected;
    }

private:
    using OpenFn = DWORD(WINAPI *)(DWORD, PVOID, PDWORD, PHANDLE);
    using CloseFn = DWORD(WINAPI *)(HANDLE, PVOID);
    using QueryFn = DWORD(WINAPI *)(HANDLE, const GUID *, WLAN_INTF_OPCODE, PVOID, PDWORD, PVOID *, PWLAN_OPCODE_VALUE_TYPE);
    using FreeFn = VOID(WINAPI *)(PVOID);

    bool Open() {
        if (handle_) return true;
        if (tried_) return false;
        tried_ = true;
        dll_ = LoadLibraryExW(L"wlanapi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!dll_) return false;
        auto open = reinterpret_cast<OpenFn>(GetProcAddress(dll_, "WlanOpenHandle"));
        close_ = reinterpret_cast<CloseFn>(GetProcAddress(dll_, "WlanCloseHandle"));
        query_ = reinterpret_cast<QueryFn>(GetProcAddress(dll_, "WlanQueryInterface"));
        free_ = reinterpret_cast<FreeFn>(GetProcAddress(dll_, "WlanFreeMemory"));
        if (!open || !close_ || !query_ || !free_) return false;
        DWORD version = 0;
        HANDLE h = nullptr;
        const DWORD e = open(2, nullptr, &version, &h);
        if (e != ERROR_SUCCESS) {
            ALOG(L"machine: the WLAN service could not be opened (%lu) -- no Wi-Fi name or signal", e);
            return false;
        }
        handle_ = h;
        return true;
    }

    HMODULE dll_ = nullptr;
    HANDLE handle_ = nullptr;
    bool tried_ = false;
    DWORD said_ = ERROR_SUCCESS;
    CloseFn close_ = nullptr;
    QueryFn query_ = nullptr;
    FreeFn free_ = nullptr;
};

// The adapter Windows would reach the internet through: the interface its routes pick for a public
// address (only the routing table is consulted; nothing is sent), as its interface type and GUID.
bool RouteAdapter(unsigned long *type, GUID *guid, const GUID *fallback) {
    DWORD index = 0;
    sockaddr_in v4{};
    v4.sin_family = AF_INET;
    v4.sin_addr.s_addr = htonl(0x01010101);  // 1.1.1.1
    sockaddr_in6 v6{};
    v6.sin6_family = AF_INET6;
    const unsigned char publicV6[16] = {0x26, 0x06, 0x47, 0x00, 0x47, 0x00, 0, 0, 0, 0, 0, 0, 0, 0, 0x11, 0x11};
    memcpy(&v6.sin6_addr, publicV6, sizeof(publicV6));
    const bool routed = GetBestInterfaceEx(reinterpret_cast<sockaddr *>(&v4), &index) == NO_ERROR ||
                        GetBestInterfaceEx(reinterpret_cast<sockaddr *>(&v6), &index) == NO_ERROR;
    if (!routed && !fallback) return false;
    ULONG bytes = 16 * 1024;
    std::vector<BYTE> buffer;
    ULONG e = ERROR_BUFFER_OVERFLOW;
    for (int tries = 0; tries < 3 && e == ERROR_BUFFER_OVERFLOW; ++tries) {
        buffer.resize(bytes);
        e = GetAdaptersAddresses(AF_UNSPEC, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER | GAA_FLAG_SKIP_UNICAST,
                                 nullptr, reinterpret_cast<IP_ADAPTER_ADDRESSES *>(buffer.data()), &bytes);
    }
    if (e != NO_ERROR) return false;
    for (auto *a = reinterpret_cast<IP_ADAPTER_ADDRESSES *>(buffer.data()); a; a = a->Next) {
        GUID g{};
        wchar_t text[64] = L"";
        if (!a->AdapterName || MultiByteToWideChar(CP_ACP, 0, a->AdapterName, -1, text, ARRAYSIZE(text)) <= 0 ||
            FAILED(CLSIDFromString(text, &g)))
            continue;
        const bool picked = routed ? (a->IfIndex == index || a->Ipv6IfIndex == index) : IsEqualGUID(g, *fallback);
        if (!picked) continue;
        *type = a->IfType;
        *guid = g;
        return true;
    }
    return false;
}

std::wstring BstrText(BSTR b) {
    std::wstring s = b ? std::wstring(b, SysStringLen(b)) : std::wstring();
    SysFreeString(b);
    return s;
}

// What the network list says: whether the machine reaches anything, and for each connected adapter
// the name of its network. Needs COM on the calling thread.
data::Network ReadNetwork(INetworkListManager *list, Wlan *wlan) {
    data::Network n;
    NLM_CONNECTIVITY connectivity = NLM_CONNECTIVITY_DISCONNECTED;
    if (!list || FAILED(list->GetConnectivity(&connectivity))) return n;
    n.state = readings::StateOf((unsigned)connectivity);
    if (n.state == data::NetworkState::None) return n;
    // Every connected adapter with its network's name; the first is used when no route picks one.
    std::vector<std::pair<GUID, std::wstring>> connected;
    ComPtr<IEnumNetworkConnections> each;
    if (SUCCEEDED(list->GetNetworkConnections(&each)) && each) {
        ComPtr<INetworkConnection> c;
        ULONG got = 0;
        while (connected.size() < 16 && each->Next(1, &c, &got) == S_OK && got) {
            VARIANT_BOOL on = VARIANT_FALSE;
            GUID adapter{};
            ComPtr<INetwork> network;
            BSTR name = nullptr;
            if (SUCCEEDED(c->get_IsConnected(&on)) && on && SUCCEEDED(c->GetAdapterId(&adapter)) && SUCCEEDED(c->GetNetwork(&network)) &&
                network && SUCCEEDED(network->GetName(&name)))
                connected.emplace_back(adapter, data::CleanText(BstrText(name)));
            c.Reset();
        }
    }
    unsigned long type = 0;
    GUID adapter{};
    if (!RouteAdapter(&type, &adapter, connected.empty() ? nullptr : &connected.front().first)) return n;
    n.kind = readings::KindOf(type);
    for (const auto &[id, name] : connected)
        if (IsEqualGUID(id, adapter)) n.name = name;
    if (n.kind == data::NetworkKind::Wifi && wlan) {
        std::wstring ssid;
        float signal = -1.0f;
        if (wlan->Query(adapter, &ssid, &signal)) {
            if (!ssid.empty()) n.name = ssid;
            n.signal = std::round(signal * 100.0f) / 100.0f;
        }
    }
    return n;
}

bool SameMachine(const data::Machine &a, const data::Machine &b) {
    data::Snapshot x, y;
    x.machine = a, y.machine = b;
    return data::Differences(x, y) == 0;
}

bool SameNetwork(const data::Network &a, const data::Network &b) {
    return a.state == b.state && a.kind == b.kind && a.name == b.name && a.signal == b.signal;
}

}  // namespace

void MachineFeed::Want(bool machine, bool network, bool boot) {
    if (machine) wantMachine_ = true;
    if (network) wantNetwork_ = true;
    if (boot) wantBoot_ = true;
    if (!thread_.joinable()) {
        wake_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        stop_ = false;
        thread_ = std::thread([this] { Run(); });
    } else if (wake_) {
        SetEvent(wake_);
    }
}

void MachineFeed::Stop() {
    if (!thread_.joinable()) return;
    stop_ = true;
    if (wake_) SetEvent(wake_);
    thread_.join();
    if (wake_) CloseHandle(wake_);
    wake_ = nullptr;
    networkRead_ = false;
}

bool MachineFeed::Read(data::Machine *machine, data::Network *network) {
    std::lock_guard<std::mutex> hold(lock_);
    *machine = machine_;
    *network = network_;
    const bool changed = changed_;
    changed_ = false;
    return changed;
}

void MachineFeed::Run() {
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    Cpu cpu;
    std::unique_ptr<Gpu> gpu;
    ComPtr<INetworkListManager> list;
    Wlan wlan;
    data::Machine m;
    m.bootAt = BootAt();
    ULONGLONG driveAt = 0, networkAt = 0, restartAt = 0;
    bool machineStarted = false, networkStarted = false, bootStarted = false;
    DWORD wait = 0;
    while (!stop_) {
        WaitForSingleObject(wake_, wait);
        if (stop_) break;
        const ULONGLONG now = GetTickCount64();
        data::Machine nextMachine;
        data::Network nextNetwork;
        bool readMachine = false, readNetwork = false;
        // When Windows started (read once, above) and whether a restart waits: without the counters,
        // for a component that reads System.restart or System.uptime alone.
        if (wantMachine_ || wantBoot_) {
            if (!bootStarted && !wantMachine_) ALOG(L"machine: reading when Windows started and whether a restart waits, for components");
            bootStarted = true;
            if (!restartAt || now - restartAt >= kRestartMs) {
                restartAt = now;
                m.restart = RestartPending();
            }
            nextMachine = m;
            readMachine = true;
        }
        if (wantMachine_) {
            if (!machineStarted) {
                machineStarted = true;
                gpu = std::make_unique<Gpu>();
                ALOG(L"machine: reading the processor, memory, drive and GPU for components");
            }
            m.cpu = cpu.Read();
            m.gpu = gpu ? gpu->Read() : -1.0f;
            ReadMemory(&m);
            // A second's readings join the histories; one not known leaves them as they are.
            auto keep = [](std::vector<float> *history, float v) {
                if (v < 0.0f) return;
                history->push_back(v);
                if (history->size() > data::kHistory) history->erase(history->begin());
            };
            keep(&m.cpuHistory, m.cpu);
            keep(&m.memoryHistory, m.memory);
            keep(&m.gpuHistory, m.gpu);
            if (!driveAt || now - driveAt >= kDriveMs) {
                driveAt = now;
                ReadDrive(&m);
            }
            nextMachine = m;
            readMachine = true;
        }
        if (wantNetwork_ && (!networkAt || now - networkAt >= kNetworkMs)) {
            networkAt = now;
            if (!networkStarted) {
                networkStarted = true;
                if (FAILED(CoCreateInstance(CLSID_NetworkListManager, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&list))))
                    ALOG(L"machine: the network list could not be opened -- no network shown");
                else
                    ALOG(L"machine: reading the network for components");
            }
            nextNetwork = ReadNetwork(list.Get(), &wlan);
            readNetwork = true;
        }
        {
            std::lock_guard<std::mutex> hold(lock_);
            if (readMachine && !SameMachine(nextMachine, machine_)) machine_ = nextMachine, changed_ = true;
            if (readNetwork && !SameNetwork(nextNetwork, network_)) network_ = nextNetwork, changed_ = true;
        }
        if (readNetwork) networkRead_ = true;
        // The first processor reading needs a second one to compare with: soon after starting. With
        // neither the counters nor the network wanted, the restart's half minute is all there is to wait for.
        wait = machineStarted && m.cpu < 0.0f ? 250 : ((wantMachine_ || wantNetwork_) ? kTickMs : (DWORD)kRestartMs);
    }
    list.Reset();
    if (SUCCEEDED(com)) CoUninitialize();
}
