#include "readings.h"

#include <algorithm>
#include <cmath>
#include <map>

namespace readings {

namespace data = animelogon::data;

float Share(double used, double total) {
    if (!(total > 0.0) || used < 0.0) return -1.0f;
    return (float)(std::round(std::clamp(used / total, 0.0, 1.0) * 100.0) / 100.0);
}

float CpuShare(uint64_t idle0, uint64_t kernel0, uint64_t user0, uint64_t idle1, uint64_t kernel1, uint64_t user1) {
    if (idle1 < idle0 || kernel1 < kernel0 || user1 < user0) return -1.0f;
    const double total = (double)(kernel1 - kernel0) + (double)(user1 - user0);
    if (total <= 0.0) return -1.0f;
    return Share(total - (double)(idle1 - idle0), total);
}

std::wstring EngineOf(const std::wstring &instance) {
    const size_t luid = instance.find(L"luid_");
    const size_t type = instance.find(L"_engtype_");
    if (luid == std::wstring::npos || type == std::wstring::npos || type <= luid) return {};
    const std::wstring engine = instance.substr(luid, type - luid);
    if (engine.find(L"_phys_") == std::wstring::npos || engine.find(L"_eng_") == std::wstring::npos) return {};
    return engine;
}

float BusiestEngine(const std::vector<std::pair<std::wstring, double>> &samples) {
    std::map<std::wstring, double> engines;
    for (const auto &[instance, percent] : samples) {
        const std::wstring engine = EngineOf(instance);
        if (engine.empty() || !std::isfinite(percent)) continue;
        engines[engine] += std::max(0.0, percent);
    }
    if (engines.empty()) return -1.0f;
    double busiest = 0.0;
    for (const auto &e : engines) busiest = std::max(busiest, e.second);
    return Share(std::min(busiest, 100.0), 100.0);
}

data::NetworkState StateOf(unsigned connectivity) {
    // NLM_CONNECTIVITY_IPV4_INTERNET, _IPV6_INTERNET; _IPV4_SUBNET, _IPV4_LOCALNETWORK, _IPV6_SUBNET,
    // _IPV6_LOCALNETWORK. "No traffic" alone is no network.
    if (connectivity & (0x0040u | 0x0400u)) return data::NetworkState::Internet;
    if (connectivity & (0x0010u | 0x0020u | 0x0100u | 0x0200u)) return data::NetworkState::Local;
    return data::NetworkState::None;
}

data::NetworkKind KindOf(unsigned long ifType) {
    switch (ifType) {
    case 6: return data::NetworkKind::Ethernet;    // IF_TYPE_ETHERNET_CSMACD
    case 71: return data::NetworkKind::Wifi;       // IF_TYPE_IEEE80211
    case 243:                                      // IF_TYPE_WWANPP
    case 244: return data::NetworkKind::Cellular;  // IF_TYPE_WWANPP2
    case 0: return data::NetworkKind::None;
    default: return data::NetworkKind::Other;
    }
}

std::wstring SsidText(const unsigned char *bytes, size_t length) {
    length = std::min<size_t>(length, 32);
    if (!bytes || length == 0) return {};
    const char *text = reinterpret_cast<const char *>(bytes);
    for (UINT codePage : {(UINT)CP_UTF8, (UINT)CP_ACP}) {
        const DWORD flags = codePage == CP_UTF8 ? MB_ERR_INVALID_CHARS : 0;
        const int n = MultiByteToWideChar(codePage, flags, text, (int)length, nullptr, 0);
        if (n <= 0) continue;
        std::wstring out((size_t)n, L'\0');
        MultiByteToWideChar(codePage, flags, text, (int)length, out.data(), n);
        return data::CleanText(out);
    }
    return {};
}

}  // namespace readings
