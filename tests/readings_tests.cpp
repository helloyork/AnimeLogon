// The arithmetic behind the machine readings: shares, processor time, the GPU column, the network's
// state and kind, and a Wi-Fi network's name.
#include "check.h"

#include "machinefeed.h"
#include "readings.h"

namespace data = animelogon::data;

TEST(ReadingsShareIsRoundedAndClamped) {
    CHECK(readings::Share(1.0, 3.0) == 0.33f);
    CHECK(readings::Share(2.0, 3.0) == 0.67f);
    CHECK(readings::Share(5.0, 4.0) == 1.0f);
    CHECK(readings::Share(0.0, 4.0) == 0.0f);
    CHECK(readings::Share(1.0, 0.0) == -1.0f);
    CHECK(readings::Share(-1.0, 4.0) == -1.0f);
}

TEST(ReadingsProcessorTimeIsWhatWasNotIdle) {
    // Kernel time counts idle time as well: 600 of kernel (400 of it idle) and 200 of user is 800,
    // of which 400 was busy.
    CHECK(readings::CpuShare(1000, 2000, 3000, 1400, 2600, 3200) == 0.5f);
    CHECK(readings::CpuShare(0, 0, 0, 1000, 1000, 0) == 0.0f);  // all idle
    CHECK(readings::CpuShare(0, 0, 0, 0, 500, 500) == 1.0f);    // never idle
    CHECK(readings::CpuShare(5, 5, 5, 5, 5, 5) == -1.0f);        // no time passed
    CHECK(readings::CpuShare(9, 9, 9, 5, 9, 9) == -1.0f);        // went backwards
}

TEST(ReadingsGpuEnginesAreTheirInstancesSummed) {
    CHECK(readings::EngineOf(L"pid_1234_luid_0x00000000_0x0000D1A2_phys_0_eng_3_engtype_3D") ==
          L"luid_0x00000000_0x0000D1A2_phys_0_eng_3");
    CHECK(readings::EngineOf(L"pid_8_luid_0x00000000_0x0000D1A2_phys_0_eng_12_engtype_VideoDecode") ==
          L"luid_0x00000000_0x0000D1A2_phys_0_eng_12");
    CHECK(readings::EngineOf(L"_Total").empty());
    CHECK(readings::EngineOf(L"luid_0x1_engtype_3D").empty());
    // Two processes on the 3D engine add up; the copy engine is busier than neither alone but the
    // 3D engine's sum wins.
    const std::vector<std::pair<std::wstring, double>> samples = {
        {L"pid_1_luid_0x0_0xA_phys_0_eng_0_engtype_3D", 20.0},
        {L"pid_2_luid_0x0_0xA_phys_0_eng_0_engtype_3D", 15.5},
        {L"pid_1_luid_0x0_0xA_phys_0_eng_1_engtype_Copy", 30.0},
        {L"pid_3_luid_0x0_0xB_phys_0_eng_0_engtype_3D", 1.0},
        {L"_Total", 99.0},
    };
    CHECK(readings::BusiestEngine(samples) == 0.36f);
    CHECK(readings::BusiestEngine({{L"pid_1_luid_0x0_0xA_phys_0_eng_0_engtype_3D", 80.0},
                                   {L"pid_2_luid_0x0_0xA_phys_0_eng_0_engtype_3D", 70.0}}) == 1.0f);
    CHECK(readings::BusiestEngine({{L"pid_1_luid_0x0_0xA_phys_0_eng_0_engtype_3D", 0.0}}) == 0.0f);
    CHECK(readings::BusiestEngine({}) == -1.0f);
    CHECK(readings::BusiestEngine({{L"_Total", 50.0}}) == -1.0f);
}

TEST(ReadingsNetworkStateAndKind) {
    CHECK(readings::StateOf(0) == data::NetworkState::None);
    CHECK(readings::StateOf(0x0001 | 0x0002) == data::NetworkState::None);  // no traffic
    CHECK(readings::StateOf(0x0020) == data::NetworkState::Local);
    CHECK(readings::StateOf(0x0100) == data::NetworkState::Local);
    CHECK(readings::StateOf(0x0040 | 0x0200) == data::NetworkState::Internet);
    CHECK(readings::StateOf(0x0400) == data::NetworkState::Internet);
    CHECK(readings::KindOf(71) == data::NetworkKind::Wifi);
    CHECK(readings::KindOf(6) == data::NetworkKind::Ethernet);
    CHECK(readings::KindOf(243) == data::NetworkKind::Cellular && readings::KindOf(244) == data::NetworkKind::Cellular);
    CHECK(readings::KindOf(131) == data::NetworkKind::Other);
    CHECK(readings::KindOf(0) == data::NetworkKind::None);
}

TEST(ReadingsWifiNameFromItsBytes) {
    const unsigned char ascii[] = "Home";
    CHECK(readings::SsidText(ascii, 4) == L"Home");
    const unsigned char utf8[] = {0xE5, 0xAE, 0xB6, 0x20, 0x35, 0x47};  // "家 5G"
    CHECK(readings::SsidText(utf8, sizeof(utf8)) == L"\x5BB6 5G");
    // Control characters and line breaks go, as for any text from elsewhere.
    const unsigned char odd[] = {'A', '\n', 'B', 0x07};
    CHECK(readings::SsidText(odd, sizeof(odd)) == L"AB" || readings::SsidText(odd, sizeof(odd)) == L"A B");
    CHECK(readings::SsidText(nullptr, 3).empty());
    CHECK(readings::SsidText(ascii, 0).empty());
}

TEST(ReadingsFeedReadsThisMachine) {
    MachineFeed feed;
    feed.Want(true, true);
    data::Machine m;
    data::Network n;
    const ULONGLONG start = GetTickCount64();
    while (GetTickCount64() - start < 5000) {
        feed.Read(&m, &n);
        if (m.cpu >= 0.0f) break;
        Sleep(100);
    }
    feed.Stop();
    std::printf("  cpu %.2f memory %.2f (%.1f of %.1f GB) disk %.2f (%.1f GB free of %.1f) gpu %.2f restart %d up %.0f s\n", m.cpu, m.memory,
                m.memoryUsed / (1ull << 30), m.memoryTotal / (1ull << 30), m.disk, m.diskFree / (1ull << 30), m.diskTotal / (1ull << 30), m.gpu,
                (int)m.restart, m.bootAt ? (double)(GetTickCount64() / 1000) : -1.0);
    std::printf("  network state %d kind %d name '%ls' signal %.2f\n", (int)n.state, (int)n.kind, n.name.c_str(), n.signal);
    CHECK(m.cpu >= 0.0f && m.cpu <= 1.0f);
    CHECK(m.memory > 0.0f && m.memory <= 1.0f && m.memoryTotal > 0.0 && m.memoryUsed > 0.0 && m.memoryUsed <= m.memoryTotal);
    CHECK(m.disk >= 0.0f && m.disk <= 1.0f && m.diskTotal > 0.0 && m.diskFree >= 0.0 && m.diskFree <= m.diskTotal);
    CHECK(m.gpu <= 1.0f);
    FILETIME utc{};
    GetSystemTimeAsFileTime(&utc);
    const uint64_t now = (uint64_t)utc.dwHighDateTime << 32 | utc.dwLowDateTime;
    CHECK(m.bootAt > 0 && m.bootAt <= now);
    CHECK(n.signal <= 1.0f);
}
