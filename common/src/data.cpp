#include "animelogon/data.h"

#include "animelogon/i18n.h"

#include <powrprof.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <mutex>

namespace animelogon::data {
namespace {

// GUID_ENERGY_SAVER_STATUS, which Windows 11 24H2 brought in place of the battery saver's
// GUID_POWER_SAVING_STATUS: 0 off, 1 standard, 2 high savings. Its energy saver does not raise the
// legacy SystemStatusFlag, so it is read here as well.
constexpr GUID kEnergySaverStatus = {0x550e8400, 0xe29b, 0x41d4, {0xa7, 0x16, 0x44, 0x66, 0x55, 0x44, 0x00, 0x00}};
// What Windows last said of it: -1 until it has said anything.
std::atomic<int> g_energySaver{-1};
// The window told of each answer, and with which message.
std::atomic<HWND> g_energySaverWindow{nullptr};
std::atomic<UINT> g_energySaverMessage{0};

ULONG CALLBACK EnergySaverChanged(PVOID, ULONG type, PVOID setting) {
    const auto *s = static_cast<const POWERBROADCAST_SETTING *>(setting);
    if (type == PBT_POWERSETTINGCHANGE && s && s->DataLength >= sizeof(DWORD)) {
        g_energySaver.store((int)*reinterpret_cast<const DWORD *>(s->Data));
        if (const HWND w = g_energySaverWindow.load()) PostMessageW(w, g_energySaverMessage.load(), 0, 0);
    }
    return ERROR_SUCCESS;
}

// Segoe Fluent Icons (Windows 11) and Segoe MDL2 Assets (Windows 10) share these code points.
const wchar_t kBatteryGlyphs[] = {0xE850, 0xE851, 0xE852, 0xE853, 0xE854, 0xE855,
                                  0xE856, 0xE857, 0xE858, 0xE859, 0xE83F};
const wchar_t kChargingGlyphs[] = {0xE85A, 0xE85B, 0xE85C, 0xE85D, 0xE85E, 0xE85F,
                                   0xE860, 0xE861, 0xE862, 0xE83E, 0xEA93};
// Solid play and pause: an outline reads as a button rather than as what is happening.
constexpr wchar_t kPlayGlyph = 0xF5B0, kPauseGlyph = 0xF8AE;

// The previews' pictures (Sample), drawn here pixel by pixel so that they are nobody's artwork.
constexpr int kSampleSide = 256;

struct Rgb {
    double r, g, b;
};

Rgb Mix(const Rgb &a, const Rgb &b, double t) {
    t = std::clamp(t, 0.0, 1.0);
    return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t};
}

// How much of the pixel centred at a signed distance `d` from an edge (negative inside) is inside.
double Inside(double d) { return std::clamp(0.5 - d, 0.0, 1.0); }

Picture MakePicture(const std::vector<uint8_t> &bgra) {
    Picture p;
    p.width = p.height = kSampleSide;
    p.id = PictureId(kSampleSide, kSampleSide, bgra.data(), bgra.size());
    p.bgra = std::make_shared<const std::vector<uint8_t>>(bgra);
    return p;
}

void Put(std::vector<uint8_t> *bgra, int x, int y, const Rgb &c) {
    uint8_t *px = bgra->data() + ((size_t)y * kSampleSide + x) * 4;
    px[0] = (uint8_t)std::lround(std::clamp(c.b, 0.0, 255.0));
    px[1] = (uint8_t)std::lround(std::clamp(c.g, 0.0, 255.0));
    px[2] = (uint8_t)std::lround(std::clamp(c.r, 0.0, 255.0));
    px[3] = 255;
}

// A cover: coral to violet across, softly banded, a record in the middle with a few grooves and a
// light label -- a record whether the cover is shown square or cut to a circle.
const Picture &SampleCover() {
    static const Picture cover = [] {
        std::vector<uint8_t> bgra((size_t)kSampleSide * kSampleSide * 4);
        const Rgb coral{242, 140, 107}, violet{107, 91, 214}, disc{28, 26, 40}, groove{58, 54, 80}, label{250, 236, 214};
        for (int y = 0; y < kSampleSide; ++y)
            for (int x = 0; x < kSampleSide; ++x) {
                const double u = (x + 0.5) / kSampleSide, v = (y + 0.5) / kSampleSide;
                Rgb c = Mix(coral, violet, (u + v) / 2.0);
                c = Mix(c, Rgb{255, 255, 255}, 0.06 * (0.5 + 0.5 * std::sin(v * 18.0)));
                const double r = std::hypot(x + 0.5 - 128.0, y + 0.5 - 128.0);
                c = Mix(c, disc, Inside(r - 92.0));
                for (double g : {50.0, 64.0, 78.0}) c = Mix(c, groove, Inside(std::fabs(r - g) - 0.6) * 0.7);
                c = Mix(c, Mix(label, coral, 0.25 * u), Inside(r - 30.0));
                c = Mix(c, disc, Inside(r - 3.5));
                Put(&bgra, x, y, c);
            }
        return MakePicture(bgra);
    }();
    return cover;
}

// An account picture: the outline of a head and shoulders, light on blue grey.
const Picture &SamplePicture() {
    static const Picture picture = [] {
        std::vector<uint8_t> bgra((size_t)kSampleSide * kSampleSide * 4);
        const Rgb top{127, 167, 181}, bottom{86, 124, 140}, figure{232, 238, 241};
        for (int y = 0; y < kSampleSide; ++y)
            for (int x = 0; x < kSampleSide; ++x) {
                const double px = x + 0.5, py = y + 0.5;
                Rgb c = Mix(top, bottom, py / kSampleSide);
                const double head = std::hypot(px - 128.0, py - 102.0) - 46.0;
                // The shoulders: an ellipse 92 wide and 70 tall about (128, 238), its distance
                // estimated by scaling it to a circle.
                const double ex = (px - 128.0) / 92.0, ey = (py - 238.0) / 70.0;
                const double shoulders = (std::sqrt(ex * ex + ey * ey) - 1.0) * 70.0;
                c = Mix(c, figure, std::max(Inside(head), Inside(shoulders)));
                Put(&bgra, x, y, c);
            }
        return MakePicture(bgra);
    }();
    return picture;
}

}  // namespace

const Picture &SamplePhoto() {
    // A landscape: a sky from a clear blue down to a warm horizon, a pale sun low on the right, and
    // two hills, the far one hazy, the near one dark, their ridges gentle sums of sines.
    static const Picture photo = [] {
        constexpr int kWidth = 640, kHeight = 480;
        std::vector<uint8_t> bgra((size_t)kWidth * kHeight * 4);
        // (`far` and `near` are empty macros of windows.h.)
        const Rgb zenith{74, 128, 196}, horizon{246, 196, 150}, sun{255, 244, 222}, farHill{120, 128, 160}, nearHill{46, 52, 74};
        for (int y = 0; y < kHeight; ++y)
            for (int x = 0; x < kWidth; ++x) {
                const double px = x + 0.5, py = y + 0.5, u = px / kWidth;
                Rgb c = Mix(zenith, horizon, std::pow(py / (kHeight * 0.72), 1.6));
                const double glow = std::hypot(px - 470.0, py - 250.0);
                c = Mix(c, sun, 0.35 * std::exp(-glow / 90.0));
                c = Mix(c, sun, Inside(glow - 26.0));
                const double farRidge = 300.0 - 34.0 * std::sin(u * 5.1 + 0.6) - 16.0 * std::sin(u * 11.3 + 1.9);
                c = Mix(c, Mix(farHill, horizon, 0.25), Inside(farRidge - py));
                const double nearRidge = 372.0 - 52.0 * std::sin(u * 3.3 + 2.4) - 12.0 * std::sin(u * 9.7 + 0.3);
                c = Mix(c, Mix(nearHill, farHill, 0.15 * (1.0 - (py - nearRidge) / kHeight)), Inside(nearRidge - py));
                uint8_t *at = bgra.data() + ((size_t)y * kWidth + x) * 4;
                at[0] = (uint8_t)std::lround(std::clamp(c.b, 0.0, 255.0));
                at[1] = (uint8_t)std::lround(std::clamp(c.g, 0.0, 255.0));
                at[2] = (uint8_t)std::lround(std::clamp(c.r, 0.0, 255.0));
                at[3] = 255;
            }
        Picture p;
        p.width = kWidth;
        p.height = kHeight;
        p.id = PictureId(kWidth, kHeight, bgra.data(), bgra.size());
        p.bgra = std::make_shared<const std::vector<uint8_t>>(std::move(bgra));
        return p;
    }();
    return photo;
}

namespace {

const std::vector<Variable> kVariables = {
    {L"time", Kind::Text, Source::Clock, {}, L"时间"},
    {L"ampm", Kind::Text, Source::Clock, {}, L"上午/下午"},
    {L"date", Kind::Text, Source::Clock, {}, L"日期"},
    {L"date.long", Kind::Text, Source::Clock, {}, L"日期"},
    {L"weekday", Kind::Text, Source::Clock, {}, L"星期"},
    {L"month", Kind::Text, Source::Clock, {}, L"月份"},
    {L"day", Kind::Text, Source::Clock, {}, L"日"},
    {L"year", Kind::Text, Source::Clock, {}, L"年份"},
    {L"battery.percent", Kind::Text, Source::Battery, {}, L"电量"},
    {L"battery.remaining", Kind::Text, Source::Battery, {}, L"剩余时间"},
    // The same time in words: 3 小时 25 分钟, 3 hr 25 min.
    {L"battery.remaining.long", Kind::Text, Source::Battery, {}, L"剩余时间"},
    // 正在充电 or 已接通电源 while plugged in; nothing on the battery or without one.
    {L"battery.status", Kind::Text, Source::Battery, {}, L"充电状态"},
    {L"battery.glyph", Kind::Text, Source::Battery, {}, L"电池图标"},
    {L"battery.level", Kind::Fraction, Source::Battery, {}, L"电量进度条"},
    {L"battery.state", Kind::State, Source::Battery, {L"none", L"charging", L"discharging", L"plugged"}, L""},
    // Where the power comes from: the battery, or mains power (plugged in, or no battery at all);
    // none when Windows cannot tell.
    {L"power.source", Kind::State, Source::Battery, {L"none", L"battery", L"mains"}, L""},
    // The source in words: 交流电源, 电池供电; nothing when Windows cannot tell.
    {L"power.status", Kind::Text, Source::Battery, {}, L"电源状态"},
    {L"media.title", Kind::Text, Source::Media, {}, L"标题"},
    {L"media.artist", Kind::Text, Source::Media, {}, L"艺术家"},
    {L"media.album", Kind::Text, Source::Media, {}, L"专辑"},
    {L"media.app", Kind::Text, Source::Media, {}, L"播放应用"},
    {L"media.position", Kind::Text, Source::Media, {}, L"当前位置"},
    {L"media.duration", Kind::Text, Source::Media, {}, L"总时长"},
    {L"media.glyph", Kind::Text, Source::Media, {}, L"播放状态图标"},
    // 正在播放, 已暂停, or 未在播放 when nothing plays.
    {L"media.status", Kind::Text, Source::Media, {}, L"播放状态"},
    {L"media.progress", Kind::Fraction, Source::Media, {}, L"播放进度"},
    {L"media.state", Kind::State, Source::Media, {L"none", L"playing", L"paused"}, L""},
    {L"until.days", Kind::Text, Source::Until, {}, L"剩余天数"},
    // The words around the number, in the clock's language: 还有 12 天, あと 12 日, 12 days; and
    // on the day itself, 就是今天.
    {L"until.prefix", Kind::Text, Source::Until, {}, L"前缀"},
    {L"until.unit", Kind::Text, Source::Until, {}, L"单位"},
    {L"until.today", Kind::Text, Source::Until, {}, L"当日文字"},
    {L"until.state", Kind::State, Source::Until, {L"none", L"ahead", L"today", L"past"}, L""},
};

bool IsLeap(int y) { return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0; }

int DaysIn(int y, int m) {
    static const int days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    return m == 2 && IsLeap(y) ? 29 : days[m - 1];
}

// Days since 1970-01-01 of a civil date (Howard Hinnant's algorithm).
long long DayNumber(int y, int m, int d) {
    y -= m <= 2;
    const long long era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = (unsigned)(y - era * 400);
    const unsigned doy = (153u * (unsigned)(m + (m > 2 ? -3 : 9)) + 2u) / 5u + (unsigned)d - 1u;
    const unsigned doe = yoe * 365u + yoe / 4u - yoe / 100u + doy;
    return era * 146097 + (long long)doe - 719468;
}

// Days from today to the date: positive ahead, 0 on the day, negative after it.
long long DaysTo(const Date &until, const SYSTEMTIME &local) {
    return DayNumber(until.year, until.month, until.day) - DayNumber(local.wYear, local.wMonth, local.wDay);
}

// h:mm:ss under an hour as m:ss.
std::wstring Clock(double seconds, bool hoursAlways) {
    const long long s = (long long)std::floor(std::max(0.0, seconds));
    const long long h = s / 3600, m = s / 60 % 60, sec = s % 60;
    wchar_t buf[32];
    if (hoursAlways) swprintf_s(buf, L"%lld:%02lld", h, m);  // h:mm
    else if (h) swprintf_s(buf, L"%lld:%02lld:%02lld", h, m, sec);
    else swprintf_s(buf, L"%lld:%02lld", m, sec);
    return buf;
}

// Where playback has got to by `now`.
double PositionNow(const Media &m, uint64_t now) {
    double p = m.position;
    if (m.state == MediaState::Playing && m.at && now > m.at) p += (double)(now - m.at) / 1e7 * m.rate;
    if (m.duration > 0.0) p = std::min(p, m.duration);
    return std::max(0.0, p);
}

int Level(int percent) { return std::clamp((percent + 5) / 10, 0, 10); }

// The languages the logon screen has its own words in, by a locale name such as zh-CN, zh-TW or
// ja-JP; anything else gets English.
enum Language { kHans, kHant, kJapanese, kEnglish };
Language LanguageOf(const std::wstring &locale) {
    auto starts = [&](const wchar_t *prefix) { return _wcsnicmp(locale.c_str(), prefix, wcslen(prefix)) == 0; };
    if (starts(L"zh")) {
        const bool traditional = locale.find(L"Hant") != std::wstring::npos || starts(L"zh-TW") || starts(L"zh-HK") ||
                                 starts(L"zh-MO");
        return traditional ? kHant : kHans;
    }
    return starts(L"ja") ? kJapanese : kEnglish;
}

// Words in the four languages, in Language order.
using Words = const wchar_t *const[4];
const wchar_t *Say(const Words &words, const std::wstring &locale) { return words[LanguageOf(locale)]; }

Words kCharging = {L"正在充电", L"正在充電", L"充電中", L"Charging"};
Words kPluggedIn = {L"已接通电源", L"已接上電源", L"電源に接続", L"Plugged in"};
Words kMains = {L"交流电源", L"交流電源", L"AC 電源", L"AC power"};
Words kOnBattery = {L"电池供电", L"電池供電", L"バッテリー駆動", L"On battery"};
Words kPlaying = {L"正在播放", L"正在播放", L"再生中", L"Playing"};
Words kPaused = {L"已暂停", L"已暫停", L"一時停止中", L"Paused"};
Words kNotPlaying = {L"未在播放", L"未在播放", L"再生していません", L"Not playing"};
Words kUntilPrefix = {L"还有", L"還有", L"あと", L""};
Words kToday = {L"今天", L"今天", L"今日", L"Today"};

// 3 小时 25 分钟, 3 hr 25 min; under an hour, the minutes alone.
std::wstring Duration(int seconds, const std::wstring &locale) {
    const int minutes = std::max(0, seconds) / 60, h = minutes / 60, m = minutes % 60;
    static const wchar_t *const kHours[] = {L"%d 小时", L"%d 小時", L"%d 時間", L"%d hr"};
    static const wchar_t *const kMinutes[] = {L"%d 分钟", L"%d 分鐘", L"%d 分", L"%d min"};
    const Language l = LanguageOf(locale);
    wchar_t hours[32] = L"", mins[32] = L"";
    if (h) swprintf_s(hours, kHours[l], h);
    if (m || !h) swprintf_s(mins, kMinutes[l], m);
    return std::wstring(hours) + (h && (m || !h) ? L" " : L"") + mins;
}

bool IsRemoved(wchar_t c) {
    return c < 0x20 || (c >= 0x7F && c <= 0x9F) || c == 0x061C || c == 0x200E || c == 0x200F ||
           (c >= 0x202A && c <= 0x202E) || (c >= 0x2066 && c <= 0x2069) || c == 0x2028 || c == 0x2029 ||
           c == 0xFEFF || (c >= 0xFFF9 && c <= 0xFFFB);
}

}  // namespace

void WatchEnergySaver(HWND tell, UINT message) {
    if (tell) {
        g_energySaverMessage.store(message);
        g_energySaverWindow.store(tell);
    }
    static std::once_flag once;
    std::call_once(once, [] {
        // For as long as the process lives. Windows calls back with the state it is in now, then
        // with each change; Windows before 11 24H2 accept the setting and never call back.
        static DEVICE_NOTIFY_SUBSCRIBE_PARAMETERS recipient{EnergySaverChanged, nullptr};
        HPOWERNOTIFY handle = nullptr;
        PowerSettingRegisterNotification(&kEnergySaverStatus, DEVICE_NOTIFY_CALLBACK, &recipient, &handle);
    });
}

Battery ReadBattery() {
    WatchEnergySaver();
    Battery b;
    SYSTEM_POWER_STATUS s{};
    if (!GetSystemPowerStatus(&s)) return b;
    // 128: there is no battery, so whatever ACLineStatus says, it runs on mains power.
    b.mains = s.ACLineStatus == 1 || s.BatteryFlag == 128;
    // Either level of Windows 11's energy saver, or the battery saver of earlier Windows.
    b.saver = s.SystemStatusFlag == 1 || g_energySaver.load() > 0;
    if (s.BatteryFlag == 128 || s.BatteryFlag == 255) return b;
    if (s.BatteryLifePercent <= 100) b.percent = s.BatteryLifePercent;
    if (s.BatteryFlag & 8) b.state = BatteryState::Charging;
    else if (s.ACLineStatus == 1) b.state = BatteryState::Plugged;
    else b.state = BatteryState::Discharging;
    if (b.state == BatteryState::Discharging && s.BatteryLifeTime != (DWORD)-1) b.secondsLeft = (int)s.BatteryLifeTime;
    return b;
}

Snapshot Sample(uint64_t now) {
    Snapshot s;
    s.battery = {BatteryState::Discharging, 76, 3 * 3600 + 25 * 60};
    s.media.state = MediaState::Playing;
    // Shown only in the settings app's pictures, so in its language.
    s.media.title = i18n::Tr("sample.title");
    s.media.artist = i18n::Tr("sample.artist");
    s.media.album = i18n::Tr("sample.album");
    s.media.app = i18n::Tr("sample.app");
    s.media.position = 83.0;
    s.media.duration = 214.0;
    s.media.at = now;
    s.system.volume = 0.6f;
    s.system.device = i18n::Tr("sample.device");
    s.system.brightness = 0.8f;
    s.wallpaper.volume = 1.0f;
    s.machine.cpu = 0.23f;
    s.machine.memoryTotal = 16.0 * (1ull << 30);
    s.machine.memoryUsed = 9.3 * (1ull << 30);
    s.machine.memory = 0.58f;
    s.machine.diskTotal = 512.0 * (1ull << 30);
    s.machine.diskFree = 195.0 * (1ull << 30);
    s.machine.disk = 0.62f;
    s.machine.gpu = 0.12f;
    // A minute of readings that wander, the same in every preview.
    for (size_t i = 0; i < kHistory; ++i) {
        const double t = (double)i;
        s.machine.cpuHistory.push_back((float)(std::round((0.23 + 0.14 * std::sin(t * 0.37) + 0.08 * std::sin(t * 1.3 + 1.0)) * 100.0) / 100.0));
        s.machine.memoryHistory.push_back((float)(std::round((0.56 + 0.02 * std::sin(t * 0.11)) * 100.0) / 100.0));
        s.machine.gpuHistory.push_back((float)(std::round(std::max(0.0, 0.12 + 0.1 * std::sin(t * 0.53 + 2.0)) * 100.0) / 100.0));
    }
    // Up for three days, four hours and twelve minutes.
    s.machine.bootAt = now - (uint64_t)((3 * 24 + 4) * 3600 + 12 * 60) * 10000000ull;
    s.network.state = NetworkState::Internet;
    s.network.kind = NetworkKind::Wifi;
    s.network.name = i18n::Tr("sample.network");
    s.network.signal = 0.8f;
    s.keyboard.caps = 0;
    s.keyboard.language = L"en-US";
    s.cover = SampleCover();
    s.picture = SamplePicture();
    s.notifications.count = 3;
    s.notifications.latest = {
        {i18n::Tr("sample.notification.app"), i18n::Tr("sample.notification.title"), i18n::Tr("sample.notification.text"), now - 4 * 60 * 10000000ull},
        {i18n::Tr("sample.notification.app2"), i18n::Tr("sample.notification.title2"), L"", now - 42 * 60 * 10000000ull},
    };
    s.calendar.has = true;
    s.calendar.title = i18n::Tr("sample.calendar.title");
    s.calendar.location = i18n::Tr("sample.calendar.location");
    s.calendar.start = now + 25 * 60 * 10000000ull;
    s.calendar.end = s.calendar.start + 30 * 60 * 10000000ull;
    s.focus.active = 0;
    s.focus.dnd = 0;
    return s;
}

uint64_t PictureId(int width, int height, const uint8_t *bgra, size_t bytes) {
    // FNV-1a over the size and the pixels.
    uint64_t h = 1469598103934665603ull;
    auto mix = [&](uint8_t b) {
        h ^= b;
        h *= 1099511628211ull;
    };
    for (int shift = 0; shift < 32; shift += 8) mix((uint8_t)((uint32_t)width >> shift));
    for (int shift = 0; shift < 32; shift += 8) mix((uint8_t)((uint32_t)height >> shift));
    for (size_t i = 0; bgra && i < bytes; ++i) mix(bgra[i]);
    return h;
}

unsigned Differences(const Snapshot &a, const Snapshot &b) {
    unsigned parts = 0;
    const Battery &x = a.battery, &y = b.battery;
    if (x.state != y.state || x.percent != y.percent || x.secondsLeft != y.secondsLeft || x.mains != y.mains || x.saver != y.saver)
        parts |= kBatteryPart;
    const Media &m = a.media, &n = b.media;
    if (m.state != n.state || m.title != n.title || m.artist != n.artist || m.album != n.album || m.app != n.app ||
        m.position != n.position || m.duration != n.duration || m.rate != n.rate || m.at != n.at)
        parts |= kMediaPart;
    const System &s = a.system, &t = b.system;
    if (s.volume != t.volume || s.mute != t.mute || s.device != t.device || s.brightness != t.brightness) parts |= kSystemPart;
    const Wallpaper &w = a.wallpaper, &v = b.wallpaper;
    if (w.volume != v.volume || w.mute != v.mute) parts |= kWallpaperPart;
    const Machine &c = a.machine, &d = b.machine;
    if (c.cpu != d.cpu || c.memory != d.memory || c.memoryUsed != d.memoryUsed || c.memoryTotal != d.memoryTotal ||
        c.disk != d.disk || c.diskFree != d.diskFree || c.diskTotal != d.diskTotal || c.gpu != d.gpu ||
        c.cpuHistory != d.cpuHistory || c.memoryHistory != d.memoryHistory || c.gpuHistory != d.gpuHistory)
        parts |= kMachinePart;
    if (c.bootAt != d.bootAt || c.restart != d.restart) parts |= kBootPart;
    const Network &e = a.network, &f = b.network;
    if (e.state != f.state || e.kind != f.kind || e.name != f.name || e.signal != f.signal) parts |= kNetworkPart;
    if (a.keyboard.caps != b.keyboard.caps || a.keyboard.language != b.keyboard.language) parts |= kKeyboardPart;
    auto differ = [](const Picture &p, const Picture &q) { return p.has() != q.has() || (p.has() && p.id != q.id); };
    if (differ(a.cover, b.cover)) parts |= kCoverPart;
    if (differ(a.picture, b.picture)) parts |= kPicturePart;
    const Notifications &g = a.notifications, &h = b.notifications;
    bool latest = g.count != h.count || g.latest.size() != h.latest.size();
    for (size_t i = 0; !latest && i < g.latest.size(); ++i)
        latest = g.latest[i].app != h.latest[i].app || g.latest[i].title != h.latest[i].title || g.latest[i].text != h.latest[i].text ||
                 g.latest[i].at != h.latest[i].at;
    if (latest) parts |= kNotificationsPart;
    const Calendar &k = a.calendar, &l = b.calendar;
    if (k.has != l.has || k.title != l.title || k.location != l.location || k.start != l.start || k.end != l.end || k.allDay != l.allDay)
        parts |= kCalendarPart;
    if (a.focus.active != b.focus.active || a.focus.dnd != b.focus.dnd) parts |= kFocusPart;
    return parts;
}

bool ParseDate(const std::wstring &text, Date *out) {
    if (text.size() != 10 || text[4] != L'-' || text[7] != L'-') return false;
    int parts[3] = {0, 0, 0};
    const size_t starts[] = {0, 5, 8}, lengths[] = {4, 2, 2};
    for (int k = 0; k < 3; ++k)
        for (size_t i = starts[k]; i < starts[k] + lengths[k]; ++i) {
            if (text[i] < L'0' || text[i] > L'9') return false;
            parts[k] = parts[k] * 10 + (text[i] - L'0');
        }
    if (parts[0] < 1601 || parts[1] < 1 || parts[1] > 12 || parts[2] < 1 || parts[2] > DaysIn(parts[0], parts[1]))
        return false;
    *out = {parts[0], parts[1], parts[2]};
    return true;
}

const Variable *Find(const std::wstring &name) {
    for (const Variable &v : kVariables)
        if (name == v.name) return &v;
    return nullptr;
}

const std::vector<Variable> &Variables() { return kVariables; }

const wchar_t *LabelOf(Source source) {
    switch (source) {
    case Source::Clock: return L"时间和日期";
    case Source::Battery: return L"电量";
    case Source::Media: return L"正在播放";
    case Source::Until: return L"倒计时";
    case Source::Audio: return L"音频";
    case Source::Machine: return L"系统状态";
    case Source::Network: return L"网络";
    case Source::Keyboard: return L"键盘";
    }
    return L"";
}

bool ParseCondition(const std::wstring &text, Condition *out) {
    Condition c;
    std::wstring name = text;
    const size_t eq = text.find(L'=');
    if (eq != std::wstring::npos) {
        const bool negated = eq > 0 && text[eq - 1] == L'!';
        name = text.substr(0, negated ? eq - 1 : eq);
        c.op = negated ? Condition::Op::IsNot : Condition::Op::Is;
        c.value = text.substr(eq + 1);
    } else if (!text.empty() && text[0] == L'!') {
        name = text.substr(1);
        c.op = Condition::Op::HasNot;
    }
    const Variable *v = Find(name);
    if (!v) return false;
    if (c.op == Condition::Op::Is || c.op == Condition::Op::IsNot) {
        if (v->kind != Kind::State) return false;
        if (std::find(v->states.begin(), v->states.end(), c.value) == v->states.end()) return false;
    }
    c.name = name;
    *out = std::move(c);
    return true;
}

bool Fill(const std::wstring &name, const Context &context, const SYSTEMTIME &local, std::wstring *out) {
    const Variable *v = Find(name);
    if (!v || v->kind != Kind::Text || v->source == Source::Clock) return false;
    out->clear();
    const Snapshot empty;
    const Snapshot &s = context.snapshot ? *context.snapshot : empty;
    const Battery &b = s.battery;
    const Media &m = s.media;
    if (name == L"battery.percent") {
        if (b.state != BatteryState::None && b.percent >= 0) *out = std::to_wstring(b.percent);
    } else if (name == L"battery.remaining") {
        if (b.state == BatteryState::Discharging && b.secondsLeft > 0) *out = Clock(b.secondsLeft, true);
    } else if (name == L"battery.remaining.long") {
        if (b.state == BatteryState::Discharging && b.secondsLeft > 0) *out = Duration(b.secondsLeft, context.locale);
    } else if (name == L"battery.status") {
        if (b.state == BatteryState::Charging) *out = Say(kCharging, context.locale);
        else if (b.state == BatteryState::Plugged) *out = Say(kPluggedIn, context.locale);
    } else if (name == L"power.status") {
        if (b.mains) *out = Say(kMains, context.locale);
        else if (b.state == BatteryState::Discharging) *out = Say(kOnBattery, context.locale);
    } else if (name == L"media.status") {
        *out = Say(m.state == MediaState::Playing  ? kPlaying
                   : m.state == MediaState::Paused ? kPaused
                                                   : kNotPlaying,
                   context.locale);
    } else if (name == L"until.prefix" || name == L"until.unit") {
        const long long days = context.until.valid() ? DaysTo(context.until, local) : 0;
        if (days > 0) {
            static const wchar_t *const kDay[] = {L"天", L"天", L"日", L"day"}, *const kDays[] = {L"天", L"天", L"日", L"days"};
            const Language l = LanguageOf(context.locale);
            *out = name == L"until.prefix" ? Say(kUntilPrefix, context.locale) : days == 1 ? kDay[l] : kDays[l];
        }
    } else if (name == L"until.today") {
        if (context.until.valid() && DaysTo(context.until, local) == 0) *out = Say(kToday, context.locale);
    } else if (name == L"battery.glyph") {
        if (b.state != BatteryState::None && b.percent >= 0) {
            const int level = Level(b.percent);
            *out = std::wstring(1, b.state == BatteryState::Discharging ? kBatteryGlyphs[level] : kChargingGlyphs[level]);
        }
    } else if (m.state == MediaState::None && name.compare(0, 6, L"media.") == 0) {
        // nothing is playing
    } else if (name == L"media.title") *out = m.title;
    else if (name == L"media.artist") *out = m.artist;
    else if (name == L"media.album") *out = m.album;
    else if (name == L"media.app") *out = m.app;
    else if (name == L"media.position") *out = Clock(PositionNow(m, context.now), false);
    else if (name == L"media.duration") {
        if (m.duration > 0.0) *out = Clock(m.duration, false);
    } else if (name == L"media.glyph") *out = std::wstring(1, m.state == MediaState::Playing ? kPlayGlyph : kPauseGlyph);
    else if (name == L"until.days") {
        if (context.until.valid() && DaysTo(context.until, local) > 0) *out = std::to_wstring(DaysTo(context.until, local));
    }
    return true;
}

bool FractionOf(const std::wstring &name, const Context &context, double *out) {
    const Snapshot empty;
    const Snapshot &s = context.snapshot ? *context.snapshot : empty;
    if (name == L"battery.level") {
        if (s.battery.state == BatteryState::None || s.battery.percent < 0) return false;
        *out = s.battery.percent / 100.0;
        return true;
    }
    if (name == L"media.progress") {
        if (s.media.state == MediaState::None || s.media.duration <= 0.0) return false;
        *out = std::clamp(PositionNow(s.media, context.now) / s.media.duration, 0.0, 1.0);
        return true;
    }
    return false;
}

std::wstring StateOf(const std::wstring &name, const Context &context, const SYSTEMTIME &local) {
    const Snapshot empty;
    const Snapshot &s = context.snapshot ? *context.snapshot : empty;
    if (name == L"battery.state") {
        switch (s.battery.state) {
        case BatteryState::Charging: return L"charging";
        case BatteryState::Discharging: return L"discharging";
        case BatteryState::Plugged: return L"plugged";
        case BatteryState::None: break;
        }
        return L"none";
    }
    if (name == L"power.source")
        return s.battery.mains ? L"mains" : s.battery.state == BatteryState::Discharging ? L"battery" : L"none";
    if (name == L"media.state")
        return s.media.state == MediaState::Playing ? L"playing" : s.media.state == MediaState::Paused ? L"paused" : L"none";
    if (name == L"until.state") {
        if (!context.until.valid()) return L"none";
        const long long days = DaysTo(context.until, local);
        return days > 0 ? L"ahead" : days == 0 ? L"today" : L"past";
    }
    return L"";
}

std::wstring CleanText(const std::wstring &text, size_t max) {
    std::wstring out;
    out.reserve(std::min(text.size(), max));
    bool space = false;
    for (size_t i = 0; i < text.size(); ++i) {
        wchar_t c = text[i];
        // A surrogate is kept only as half of a pair.
        if (c >= 0xD800 && c <= 0xDBFF) {
            if (i + 1 < text.size() && text[i + 1] >= 0xDC00 && text[i + 1] <= 0xDFFF) {
                if (space && !out.empty()) out += L' ';
                space = false;
                out += c;
                out += text[++i];
            }
            continue;
        }
        if (c >= 0xDC00 && c <= 0xDFFF) continue;
        if (c == L'\t' || c == L'\n' || c == L'\r' || c == 0x2028 || c == 0x2029 || c == L' ' || c == 0x3000) {
            space = true;
            continue;
        }
        if (IsRemoved(c)) continue;
        if (space && !out.empty()) out += L' ';
        space = false;
        out += c;
    }
    if (out.size() > max) {
        size_t cut = max;
        if (cut > 0 && out[cut - 1] >= 0xD800 && out[cut - 1] <= 0xDBFF) --cut;
        out.resize(cut);
        while (!out.empty() && out.back() == L' ') out.pop_back();
    }
    return out;
}

}  // namespace animelogon::data
