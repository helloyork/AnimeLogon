// Draws a skin over a still image, for judging its look without a lock screen:
// skin_preview <background> <out.png> [--skin skin.xml|component.alc] [--startup] [--locale ll-CC]
//              [--time HH:MM[:SS]] [--date YYYY-MM-DD]
//              [--hours auto|12|24] [--ampm on|off] [--date-style weekday|long|none] [--language ll-CC]
//              [--component clock|battery|media|countdown|spectrum] [--data sample|paused|charging|plugged|mains|idle]
//              [--media "title|artist|position|duration|album"] [--audio <sound.wav>|silence [--at seconds]]
//              [--pick [white|dark-words|neutral]] [--light 0.18] [--busy 6] [--motion seconds] [--store store.json]
//              [--vars vars.json] [--user name] [--cover none|<image>] [--battery percent] [--with key=value ...]
//              [--picture setting=<image> ...] [--sample-pictures] [setting=value ...] [p1.l1.t1.weight=300 ...]
// Without --skin or --component it draws the built-in clock. A built-in component also takes the keys
// AnimeLogon 1.0 kept its values under (components.h, Migrated). A component.alc (format 2) is drawn as
// on a lock screen, or with --startup as on the start-up screen nobody is signed in to. --locale
// stands in for the regional
// format. Without --data there is no battery and nothing playing; with mains, a machine without a
// battery, on mains power, playing nothing; with idle, the sample battery and nothing playing; with
// charging and plugged, a battery on mains power, charging or full. --media says what is playing
// instead of the sample: its title, artist, how far in and how long it is, in seconds, and its
// album (the last four may be left out), playing unless --data paused. Spectra show a made-up sound
// unless --audio gives a WAV file (PCM or float, any rate) and where in it, or silence. --pick
// chooses the component's colours, shadow and shade from the background as a new theme made from it
// as a wallpaper does (autocolor.h), the background filling the display, and says what it measured
// and chose (a component given with --skin has no switches it can see; give a built-in with
// --component, and switches as on or off): by AnimeLogon's own rules (white), or one of the others
// it was weighed against -- dark words over a light picture, or neutral shadows instead of tinted
// ones -- with --light and --busy moving the thresholds. Values given on the command line win over
// the chosen ones. An animated image shows its poster (the frame that covers the most) unless
// --motion says how many seconds into the clock to draw what moves; a format 2 component's Lottie
// animations are drawn into frames here, as its import draws them. --store gives a component.alc
// its store, as a JSON object (an array is a list, an object a table), as the Feed page and its
// backend would have filled it; --pick measures the component with it too. --vars gives a
// component.alc's markup the variables of its interface script, as a JSON object of them by name, as
// the script would have left them: this tool runs no scripts, so without it they are all nil, as in
// the app's previews. --user names the account a component.alc reads as Session.user on a lock screen
// (none otherwise, as in the app's previews); --cover none takes the sample's cover
// away, as from an app that gives none, and --cover with an image file shows that as the cover; --battery sets the battery's charge, in percent, as of
// --data (the sample's, discharging, without it). --with changes one part of the data, the sample's
// without --data, to draw a state it does not show: battery.state, .percent, .mains, .saver;
// system.volume, .mute, .device, .brightness; machine.cpu, .memory, .gpu, .disk, .memoryUsed,
// .memoryTotal, .restart; network.state (none, local, internet), .kind (none, wifi, ethernet,
// cellular, other), .name, .signal; keyboard.caps (1, 0, -1), .language; notifications.count,
// .latest (how many of the newest to keep), and the newest one's .app, .title, .text and .at (minutes
// ago); calendar.has, .title, .location, .start and .end (minutes from now), .allDay; focus.active,
// .dnd; user.picture=none. --picture gives a component.alc's <picture> setting an image file, decoded
// here as the settings app decodes a picture chosen for one (files.h: its first frame, upright, its
// transparency kept, its longer side at most 2048), drawn as the lock screen draws the library's;
// without it the setting has none, as on a lock screen. --sample-pictures draws a <picture> with none
// chosen with the sample picture, as the component library and the theme page's stage do.
#include <windows.h>

#include <fcntl.h>
#include <io.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

#include "animelogon/alcrender.h"
#include "animelogon/autocolor.h"
#include "animelogon/clock.h"
#include "animelogon/componentimages.h"
#include "animelogon/components.h"
#include "animelogon/data.h"
#include "animelogon/image.h"
#include "animelogon/lottiebake.h"
#include "animelogon/skin.h"
#include "animelogon/skinpreview.h"
#include "animelogon/spectrum.h"
#include "animelogon/componentdata.h"
#include "animelogon/text.h"
#include "storejson.h"

using namespace animelogon;

namespace {

// The spectrum of a WAV file `seconds` in: 16-bit PCM or 32-bit float, mixed to one channel.
bool ReadSound(const wchar_t *path, double seconds, spectrum::Frame *out) {
    std::ifstream in(path, std::ios::binary);
    const std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (bytes.size() < 12 || bytes.compare(0, 4, "RIFF") || bytes.compare(8, 4, "WAVE")) return false;
    auto u16 = [&](size_t at) { return (unsigned)(unsigned char)bytes[at] | (unsigned)(unsigned char)bytes[at + 1] << 8; };
    auto u32 = [&](size_t at) { return u16(at) | u16(at + 2) << 16; };
    unsigned format = 0, channels = 0, rate = 0, bits = 0;
    size_t data = 0, length = 0;
    for (size_t at = 12; at + 8 <= bytes.size();) {
        const size_t size = u32(at + 4);
        if (!bytes.compare(at, 4, "fmt ") && size >= 16) {
            format = u16(at + 8);
            channels = u16(at + 10);
            rate = u32(at + 12);
            bits = u16(at + 22);
            if (format == 0xFFFE && size >= 40) format = u16(at + 32);  // WAVE_FORMAT_EXTENSIBLE: its sub-format
        } else if (!bytes.compare(at, 4, "data")) {
            data = at + 8;
            length = std::min(size, bytes.size() - data);
        }
        at += 8 + size + (size & 1);
    }
    const bool pcm = format == 1 && bits == 16, real = format == 3 && bits == 32;
    if (!data || !channels || !rate || (!pcm && !real)) return false;
    const size_t frameBytes = channels * bits / 8, frames = length / frameBytes;
    const size_t want = spectrum::Analyzer::SizeFor((float)rate);
    const size_t end = std::min(frames, (size_t)(seconds * rate) + want), begin = end > want ? end - want : 0;
    std::vector<float> mono;
    for (size_t f = begin; f < end; ++f) {
        float sum = 0.0f;
        for (unsigned c = 0; c < channels; ++c) {
            const size_t at = data + f * frameBytes + c * bits / 8;
            if (pcm) sum += (float)(int16_t)u16(at) / 32768.0f;
            else {
                float v = 0.0f;
                std::memcpy(&v, bytes.data() + at, 4);
                sum += v;
            }
        }
        mono.push_back(sum / (float)channels);
    }
    spectrum::Analyzer analyzer;
    analyzer.Run(mono.data(), mono.size(), (float)rate, seconds, out);
    return true;
}

// One part of the data changed from what --data gave (--with key=value), for drawing a state the
// sample does not show. Times are in minutes from `now` (UTC FILETIME ticks), the moment a preview's
// markup counts from: calendar.start=-5 began five minutes ago, notifications.at=90 arrived an hour
// and a half ago. False for a key it does not know or a value it cannot read.
bool Override(data::Snapshot *s, const std::wstring &key, const std::wstring &value, uint64_t now) {
    const double number = std::wcstod(value.c_str(), nullptr);
    const bool yes = value == L"1" || value == L"true" || value == L"on";
    const uint64_t minute = 600000000ull;
    auto minutesFrom = [&](double minutes) { return (uint64_t)((double)now + minutes * (double)minute); };
    auto first = [&]() -> data::Notification & {
        if (s->notifications.latest.empty()) s->notifications.latest.emplace_back();
        return s->notifications.latest.front();
    };
    if (key == L"battery.state") {
        if (value == L"none") s->battery.state = data::BatteryState::None;
        else if (value == L"charging") s->battery.state = data::BatteryState::Charging;
        else if (value == L"discharging") s->battery.state = data::BatteryState::Discharging;
        else if (value == L"plugged") s->battery.state = data::BatteryState::Plugged;
        else return false;
    } else if (key == L"battery.percent") s->battery.percent = (int)number;
    else if (key == L"battery.mains") s->battery.mains = yes;
    else if (key == L"battery.saver") s->battery.saver = yes;
    else if (key == L"system.volume") s->system.volume = (float)number;
    else if (key == L"system.mute") s->system.mute = yes;
    else if (key == L"system.device") s->system.device = value;
    else if (key == L"system.brightness") s->system.brightness = (float)number;
    else if (key == L"machine.cpu") s->machine.cpu = (float)number;
    else if (key == L"machine.memory") s->machine.memory = (float)number;
    else if (key == L"machine.gpu") s->machine.gpu = (float)number;
    else if (key == L"machine.disk") s->machine.disk = (float)number;
    else if (key == L"machine.memoryUsed") s->machine.memoryUsed = number;
    else if (key == L"machine.memoryTotal") s->machine.memoryTotal = number;
    else if (key == L"machine.restart") s->machine.restart = yes;
    else if (key == L"network.state") {
        if (value == L"none") s->network.state = data::NetworkState::None;
        else if (value == L"local") s->network.state = data::NetworkState::Local;
        else if (value == L"internet") s->network.state = data::NetworkState::Internet;
        else return false;
    } else if (key == L"network.kind") {
        if (value == L"none") s->network.kind = data::NetworkKind::None;
        else if (value == L"wifi") s->network.kind = data::NetworkKind::Wifi;
        else if (value == L"ethernet") s->network.kind = data::NetworkKind::Ethernet;
        else if (value == L"cellular") s->network.kind = data::NetworkKind::Cellular;
        else if (value == L"other") s->network.kind = data::NetworkKind::Other;
        else return false;
    } else if (key == L"network.name") s->network.name = value;
    else if (key == L"network.signal") s->network.signal = (float)number;
    else if (key == L"keyboard.caps") s->keyboard.caps = (int)number;
    else if (key == L"keyboard.language") s->keyboard.language = value;
    else if (key == L"notifications.count") s->notifications.count = (int)number;
    // How many of the newest it keeps (no more than the sample has).
    else if (key == L"notifications.latest")
        s->notifications.latest.resize(std::min(s->notifications.latest.size(), (size_t)std::max(0.0, number)));
    else if (key == L"notifications.app") first().app = value;
    else if (key == L"notifications.title") first().title = value;
    else if (key == L"notifications.text") first().text = value;
    else if (key == L"notifications.at") first().at = minutesFrom(-number);
    else if (key == L"calendar.has") s->calendar.has = yes;
    else if (key == L"calendar.title") s->calendar.title = value;
    else if (key == L"calendar.location") s->calendar.location = value;
    else if (key == L"calendar.start") s->calendar.start = minutesFrom(number);
    else if (key == L"calendar.end") s->calendar.end = minutesFrom(number);
    else if (key == L"calendar.allDay") s->calendar.allDay = yes;
    else if (key == L"focus.active") s->focus.active = (int)number;
    else if (key == L"focus.dnd") s->focus.dnd = (int)number;
    else if (key == L"user.picture" && value == L"none") s->picture = {};
    else return false;
    return true;
}

}  // namespace

int wmain(int argc, wchar_t **argv) {
    _setmode(_fileno(stdout), _O_U8TEXT);
    _setmode(_fileno(stderr), _O_U8TEXT);
    if (argc < 3) {
        std::fwprintf(stderr, L"usage: skin_preview <background> <out.png> [--skin skin.xml] [--locale ll-CC] "
                              L"[--time HH:MM] [--date YYYY-MM-DD] [--hours auto|12|24] [--ampm on|off] "
                              L"[--date-style weekday|long|none] [--language ll-CC] [setting=value ...] "
                              L"[element.attribute=value ...]\n");
        return 2;
    }
    SYSTEMTIME now{};
    GetLocalTime(&now);
    skin::Skin s;
    std::wstring builtIn = kClockComponent;  // the built-in component drawn, if one is
    BuiltInComponent(builtIn, &s);
    skin::Values values;
    bool locked = true;
    std::wstring folder;  // a component.alc's, where its assets\ are
    wchar_t user[LOCALE_NAME_MAX_LENGTH] = L"en-US";
    GetUserDefaultLocaleName(user, ARRAYSIZE(user));
    std::wstring locale = user;
    ClockStyle style;
    bool withData = false;
    data::Snapshot snapshot;
    std::wstring media;
    bool withMedia = false;
    std::wstring sound;
    double soundAt = 30.0;
    double motion = 0.0;
    bool moving = false;
    bool pick = false;
    autocolor::Rules rules;
    std::shared_ptr<expr::Value> store;
    expr::Value variables;  // the interface script's, with --vars
    std::wstring account;  // Session.user, with --user
    bool noCover = false;
    std::wstring coverFile;  // --cover <image>: the cover, in place of the sample's
    int charge = -1;  // --battery
    std::vector<std::pair<std::wstring, std::wstring>> changes;  // --with
    std::vector<std::pair<std::wstring, std::wstring>> chosenFiles;  // --picture: setting, image file
    bool samplePictures = false;                                     // --sample-pictures
    for (int i = 3; i < argc; ++i) {
        const std::wstring arg = argv[i];
        const bool more = i + 1 < argc;
        if (arg == L"--time" && more) {
            now.wSecond = 0;
            swscanf_s(argv[++i], L"%hu:%hu:%hu", &now.wHour, &now.wMinute, &now.wSecond);
        } else if (arg == L"--date" && more) {
            swscanf_s(argv[++i], L"%hu-%hu-%hu", &now.wYear, &now.wMonth, &now.wDay);
            FILETIME ft;  // recomputes the weekday
            SystemTimeToFileTime(&now, &ft);
            FileTimeToSystemTime(&ft, &now);
        } else if (arg == L"--locale" && more) {
            locale = argv[++i];
        } else if (arg == L"--hours" && more) {
            Parse(argv[++i], &style.hours);
        } else if (arg == L"--ampm" && more) {
            style.ampm = std::wstring(argv[++i]) != L"off";
        } else if (arg == L"--date-style" && more) {
            Parse(argv[++i], &style.date);
        } else if (arg == L"--language" && more) {
            style.locale = argv[++i];
        } else if (arg == L"--startup") {
            locked = false;
        } else if (arg == L"--user" && more) {
            account = argv[++i];
        } else if (arg == L"--battery" && more) {
            charge = std::clamp(_wtoi(argv[++i]), 0, 100);
        } else if (arg == L"--cover" && more) {
            coverFile = argv[++i];
            noCover = coverFile == L"none";
            if (noCover) coverFile.clear();
        } else if (arg == L"--picture" && more) {
            const std::wstring given = argv[++i];
            const size_t eq = given.find(L'=');
            if (eq == std::wstring::npos || eq == 0) {
                std::fwprintf(stderr, L"--picture %s: not <setting>=<image file>\n", given.c_str());
                return 2;
            }
            chosenFiles.emplace_back(given.substr(0, eq), given.substr(eq + 1));
        } else if (arg == L"--sample-pictures") {
            samplePictures = true;
        } else if (arg == L"--store" && more) {
            std::ifstream in(argv[++i], std::ios::binary);
            const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            json::Value j;
            store = std::make_shared<expr::Value>();
            std::wstring why;
            if (!json::Parse(FromUtf8(text), &j) || !j.IsObject() || !app::StoreValueOf(j, store.get()) ||
                !componentdata::IsValue(*store, &why) || componentdata::Serialize(*store).empty()) {
                std::fwprintf(stderr, L"%s: not a store: a JSON object of values within the limits %s\n", argv[i], why.c_str());
                return 2;
            }
        } else if (arg == L"--vars" && more) {
            std::ifstream in(argv[++i], std::ios::binary);
            const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            json::Value j;
            if (!json::Parse(FromUtf8(text), &j) || !j.IsObject() || !app::StoreValueOf(j, &variables)) {
                std::fwprintf(stderr, L"%s: not the variables of a script: a JSON object of them by name\n", argv[i]);
                return 2;
            }
        } else if (arg == L"--skin" && more) {
            std::ifstream in(argv[++i], std::ios::binary);
            const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            std::wstring error;
            const std::wstring path = argv[i];
            if (path.size() > 4 && _wcsicmp(path.c_str() + path.size() - 4, L".alc") == 0) {
                auto c = std::make_shared<alc::Component>();
                const size_t cut = path.find_last_of(L"\\/");
                if (!alc::Parse(text, c.get(), &error, alc::ImportsFrom(cut == std::wstring::npos ? L"." : path.substr(0, cut), false))) {
                    std::fwprintf(stderr, L"%s: %s\n", argv[i], error.c_str());
                    return 1;
                }
                s = skin::Skin{};
                s.name = c->name;
                s.format2 = std::move(c);
                const size_t slash = path.find_last_of(L"\\/");
                folder = slash == std::wstring::npos ? L"." : path.substr(0, slash);
            } else if (!skin::Parse(text, &s, &error)) {
                std::fwprintf(stderr, L"%s: %s\n", argv[i], error.c_str());
                return 1;
            }
            builtIn.clear();
        } else if (arg == L"--component" && more) {
            if (!BuiltInComponent(argv[++i], &s)) {
                std::fwprintf(stderr, L"no built-in component %s\n", argv[i]);
                return 2;
            }
            builtIn = argv[i];
        } else if (arg == L"--data" && more) {
            FILETIME ft;
            GetSystemTimeAsFileTime(&ft);
            snapshot = data::Sample((uint64_t)ft.dwHighDateTime << 32 | ft.dwLowDateTime);
            const std::wstring kind = argv[++i];
            if (kind == L"paused") snapshot.media.state = data::MediaState::Paused;
            if (kind == L"charging") snapshot.battery = {data::BatteryState::Charging, 42, -1, true};
            if (kind == L"plugged") snapshot.battery = {data::BatteryState::Plugged, 100, -1, true};
            if (kind == L"mains") snapshot = {{data::BatteryState::None, -1, -1, true}, {}};
            if (kind == L"idle") snapshot.media = {};
            withData = true;
        } else if (arg == L"--media" && more) {
            media = argv[++i];
            withMedia = true;
        } else if (arg == L"--with" && more) {
            const std::wstring change = argv[++i];
            const size_t eq = change.find(L'=');
            if (eq == std::wstring::npos) {
                std::fwprintf(stderr, L"--with %s: not key=value\n", change.c_str());
                return 2;
            }
            changes.emplace_back(change.substr(0, eq), change.substr(eq + 1));
        } else if (arg == L"--audio" && more) {
            sound = argv[++i];
        } else if (arg == L"--at" && more) {
            soundAt = std::wcstod(argv[++i], nullptr);
        } else if (arg == L"--motion" && more) {
            motion = std::wcstod(argv[++i], nullptr);
            moving = true;
        } else if (arg == L"--pick") {
            pick = true;
            const std::wstring kind = more && argv[i + 1][0] != L'-' && !wcschr(argv[i + 1], L'=') ? argv[++i] : L"white";
            rules.darkWords = kind == L"dark-words";
            rules.tinted = kind != L"neutral";
        } else if (arg == L"--light" && more) {
            rules.light = (float)std::wcstod(argv[++i], nullptr);
        } else if (arg == L"--busy" && more) {
            rules.busy = (float)std::wcstod(argv[++i], nullptr);
        } else if (arg.find(L'=') != std::wstring::npos) {
            const size_t eq = arg.find(L'=');
            values[arg.substr(0, eq)] = arg.substr(eq + 1);
        } else {
            std::fwprintf(stderr, L"unknown argument %s\n", arg.c_str());
            return 2;
        }
    }
    // What is playing, given on the command line: the sample's battery and app, this title and artist,
    // playing at this position. Applied after --data so the order of the two does not matter.
    if (withMedia) {
        if (!withData) {
            FILETIME ft;
            GetSystemTimeAsFileTime(&ft);
            snapshot = data::Sample((uint64_t)ft.dwHighDateTime << 32 | ft.dwLowDateTime);
            withData = true;
        }
        std::wstring parts[5];
        size_t start = 0;
        for (int k = 0; k < 5; ++k) {
            const size_t bar = media.find(L'|', start);
            parts[k] = media.substr(start, bar == std::wstring::npos ? std::wstring::npos : bar - start);
            if (bar == std::wstring::npos) break;
            start = bar + 1;
        }
        // Playing, unless --data paused said it is paused.
        if (snapshot.media.state != data::MediaState::Paused) snapshot.media.state = data::MediaState::Playing;
        snapshot.media.title = parts[0];
        snapshot.media.artist = parts[1];
        snapshot.media.album = parts[4];
        snapshot.media.position = parts[2].empty() ? 0.0 : std::wcstod(parts[2].c_str(), nullptr);
        snapshot.media.duration = parts[3].empty() ? 0.0 : std::wcstod(parts[3].c_str(), nullptr);
    }
    if (charge >= 0) {
        if (!withData) {
            FILETIME ft;
            GetSystemTimeAsFileTime(&ft);
            snapshot = data::Sample((uint64_t)ft.dwHighDateTime << 32 | ft.dwLowDateTime);
            withData = true;
        }
        snapshot.battery.percent = charge;
    }
    if (noCover) snapshot.cover = {};
    if (!coverFile.empty()) {
        // A picture of the person's own for the cover, as large as covers come (read with COM, as
        // the background is below).
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        Picture cover;
        if (!LoadPicture(coverFile, (UINT)data::kMaxPictureSide, &cover) || !cover.width) {
            fwprintf(stderr, L"cannot read the cover %ls\n", coverFile.c_str());
            return 1;
        }
        snapshot.cover.width = (int)cover.width;
        snapshot.cover.height = (int)cover.height;
        snapshot.cover.bgra = std::make_shared<const std::vector<uint8_t>>(std::move(cover.bgra));
        snapshot.cover.id = data::PictureId(snapshot.cover.width, snapshot.cover.height, snapshot.cover.bgra->data(),
                                            snapshot.cover.bgra->size());
    }
    if (!changes.empty()) {
        FILETIME ft;
        GetSystemTimeAsFileTime(&ft);
        const uint64_t at = (uint64_t)ft.dwHighDateTime << 32 | ft.dwLowDateTime;
        if (!withData) {
            snapshot = data::Sample(at);
            withData = true;
        }
        for (const auto &[key, value] : changes)
            if (!Override(&snapshot, key, value, at)) {
                std::fwprintf(stderr, L"--with %s=%s: not a part of the data it can set\n", key.c_str(), value.c_str());
                return 2;
            }
    }
    // The pictures chosen for <picture> settings, decoded here as the settings app decodes a picture
    // chosen (files.h): each setting takes the id the library would keep it under, and the drawing its
    // pixels under that id, as the lock screen reads them from the library.
    auto chosen = std::make_shared<std::map<std::wstring, data::Picture>>();
    for (const auto &[setting, file] : chosenFiles) {
        std::vector<uint8_t> bytes, kept;
        std::wstring id, why;
        image::Picture p;
        std::ifstream in(file, std::ios::binary);
        bytes.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        if (bytes.empty() || image::DecodeChosenPicture(bytes.data(), bytes.size(), &kept, &id, &p, &why) != image::Status::Ok) {
            std::fwprintf(stderr, L"--picture %s=%s: not a picture Windows decodes %s\n", setting.c_str(), file.c_str(), why.c_str());
            return 1;
        }
        data::Picture picture;
        picture.width = p.width;
        picture.height = p.height;
        picture.id = data::PictureId(p.width, p.height, p.bgra.data(), p.bgra.size());
        picture.bgra = std::make_shared<const std::vector<uint8_t>>(std::move(p.bgra));
        (*chosen)[alc::PictureValue(id)] = std::move(picture);
        values[setting] = id;
    }
    if (samplePictures) (*chosen)[alc::kSamplePicture] = data::SamplePhoto();
    for (const auto &[id, value] : values) {
        const skin::Setting *setting = s.Find(id);
        if (s.format2 ? !skin::Accepts(s, id, value)
                      : setting ? !skin::IsValue(*setting, value) : !skin::IsAdjustmentValue(id, value))
            std::fwprintf(stderr, L"%s=%s is not a value of this skin; using the default\n", id.c_str(), value.c_str());
    }

    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    Picture background, out;
    if (!LoadPicture(argv[1], 0, &background)) {
        std::fwprintf(stderr, L"cannot read %s\n", argv[1]);
        return 1;
    }
    spectrum::Frame audio;  // silence unless read
    if (!sound.empty() && sound != L"silence" && !ReadSound(sound.c_str(), soundAt, &audio)) {
        std::fwprintf(stderr, L"cannot read %s as 16-bit PCM or 32-bit float WAV\n", sound.c_str());
        return 1;
    }
    SkinPreview preview;
    if (moving) preview.SetMotion(motion);
    preview.SetUser(account);
    preview.SetScript(variables);
    preview.SetPictures(chosen, samplePictures);
    // A Lottie animation drawn here, for the author, as the import draws it in the sandboxed renderer.
    const LottieBaker lottie = [](const std::vector<uint8_t> &json, int side, Animation *into, std::wstring *why) {
        scene::LottieFrames f;
        if (!scene::DrawLottie(json, side, &f, why)) return false;
        into->frames = std::move(f.frames);
        into->delays = std::move(f.delays);
        into->segments = std::move(f.segments);
        return true;
    };
    if (!builtIn.empty()) values = Migrated(builtIn, values);
    // What --pick measures is the component drawn as the settings app's previews draw it, which find a
    // component's store by its folder: --store is that store, so that a component showing what is
    // written on the Component data page is measured with it.
    if (store) skin::UsePreviewStores([store](const std::wstring &) { return std::shared_ptr<const expr::Value>(store); });
    if (pick) {
        autocolor::Shape shape;
        shape.canvasW = (int)background.width, shape.canvasH = (int)background.height;
        shape.display = {0, 0, (LONG)background.width, (LONG)background.height};
        std::vector<autocolor::Region> under;
        const skin::Values chosen = autocolor::ForComponent(preview, s, values, {background}, shape, Scaling::Fill, {}, rules, &under);
        for (size_t p = 0; p < under.size(); ++p)
            if (under[p].measured)
                std::wprintf(L"p%zu: level %.3f detail %.2f Lab %.1f %.1f %.1f\n", p + 1, under[p].level, under[p].detail, under[p].L,
                             under[p].a, under[p].b);
        for (const auto &[key, value] : chosen) {
            std::wprintf(L"chosen %s=%s\n", key.c_str(), value.c_str());
            values.emplace(key, value);
        }
    }
    const bool drawn =
        s.format2 ? preview.Render(background, std::make_shared<alc::Instance>(s.format2, values, SourceImages(folder, lottie)), locked, style,
                                   StandardFormat(locale), now, &out, nullptr, false, withData ? &snapshot : nullptr,
                                   sound.empty() ? nullptr : &audio, store.get())
                  : preview.Render(background, skin::Resolve(s, values), style, StandardFormat(locale), now, &out,
                                   nullptr, false, withData ? &snapshot : nullptr, sound.empty() ? nullptr : &audio);
    if (!drawn) {
        std::fwprintf(stderr, L"the skin could not be drawn\n");
        return 1;
    }
    if (!SavePicture(argv[2], out)) {
        std::fwprintf(stderr, L"cannot write %s\n", argv[2]);
        return 1;
    }
    std::wprintf(L"%s: %ux%u, %s, %s\n", argv[2], out.width, out.height, s.name.c_str(), locale.c_str());
    return 0;
}
