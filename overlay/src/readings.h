// The arithmetic behind the machine's readings (machinefeed.h), apart from Windows so that it can be
// tested: processor time from two readings, how Task Manager's GPU column adds up Windows'
// per-engine counters, what the network list's connectivity and an adapter's type mean for
// components, a Wi-Fi network's name from its bytes, and a share as components see it.
#pragma once

#include <windows.h>

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "animelogon/data.h"

namespace readings {

// A share as components see it: used / total, clamped to 0..1 and rounded to hundredths; -1 when
// `total` is not more than 0 or `used` is negative.
float Share(double used, double total);

// Processor time in use between two readings of GetSystemTimes, given as ticks: idle, kernel (which
// counts idle as well) and user. -1 when no time passed.
float CpuShare(uint64_t idle0, uint64_t kernel0, uint64_t user0, uint64_t idle1, uint64_t kernel1, uint64_t user1);

// The engine a "GPU Engine" counter instance belongs to: from
// "pid_1234_luid_0x00000000_0x0000D1A2_phys_0_eng_3_engtype_3D", "luid_0x00000000_0x0000D1A2_phys_0_eng_3";
// empty for any other shape.
std::wstring EngineOf(const std::wstring &instance);
// The busiest engine's share, 0..1 rounded to hundredths, from each instance's utilization in
// percent: an engine's instances (one per process using it) are summed, and the largest sum is
// taken, at most 100%. -1 when no instance names an engine.
float BusiestEngine(const std::vector<std::pair<std::wstring, double>> &samples);

// INetworkListManager::GetConnectivity's NLM_CONNECTIVITY bits as a state: the internet over IPv4
// or IPv6, else a local network or subnet, else none.
animelogon::data::NetworkState StateOf(unsigned connectivity);
// An adapter's interface type (IF_TYPE_*) as what carries the connection.
animelogon::data::NetworkKind KindOf(unsigned long ifType);
// A Wi-Fi network's name from its SSID bytes (at most 32): UTF-8 when they are, else the system's
// code page; cleaned for the screen (data::CleanText).
std::wstring SsidText(const unsigned char *bytes, size_t length);

}  // namespace readings
