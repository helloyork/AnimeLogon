// The data a component can show besides the clock, and the names it shows it by.
//
// Where each comes from:
//   battery.*  the logon screen reads the battery itself;
//   until.*    a date the component gives (its panel's `until`), counted from today;
//   media.*    what is playing in the signed-in person's session, which only that session can
//              read: its agent reports it, the service checks and keeps it (live.h);
//   system.*   the output device's volume and the built-in screen's brightness, and how busy the
//              machine is, read by the logon screen for format 2 components;
//   network.*, keyboard.*
//              the connection and the keyboard, likewise.
//
// A component names data in three ways: a text's value ("{battery.percent}%"), a bar's value
// ("{media.progress}", a fraction from 0 to 1), and a condition ("media.state=playing"). Nothing
// is computed beyond filling these in.
#pragma once

#include <windows.h>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace animelogon::data {

// Plugged: on mains power and not charging -- full, or held below full by a charge limit.
enum class BatteryState { None, Charging, Discharging, Plugged };

struct Battery {
    BatteryState state = BatteryState::None;  // None: no battery, or it could not be read
    int percent = -1;                         // 0..100, -1 when unknown
    int secondsLeft = -1;                     // while discharging; -1 when unknown
    // On mains power: plugged in, or a machine with no battery at all (which runs on nothing
    // else). False when running on the battery, and when Windows cannot tell.
    bool mains = false;
    // Windows' energy saver (battery saver) is on, plugged in or not.
    bool saver = false;
};

enum class MediaState { None, Playing, Paused };

struct Media {
    MediaState state = MediaState::None;
    std::wstring title, artist, album, app;  // cleaned (CleanText): one line, at most kMaxText
    double position = 0.0, duration = 0.0;  // seconds; a duration of 0 is unknown
    double rate = 1.0;                       // how fast the position moves while playing
    uint64_t at = 0;                         // when `position` was read, as UTC FILETIME ticks
};

// The machine's sound and screen as the logon screen has them.
struct System {
    float volume = -1.0f;      // the output device's level, 0..1; -1 when there is no device
    bool mute = false;
    std::wstring device;       // that device's name, as Windows shows it (CleanText)
    float brightness = -1.0f;  // the built-in screen's, 0..1; -1 when there is none it can set
};

// The lock screen's own wallpaper, as components may change it for as long as the screen is up
// (alc::WallpaperAction).
struct Wallpaper {
    float volume = -1.0f;  // the background music's level, 0..1 of what it is given; -1 when none plays
    bool mute = false;
};

// How busy the machine is, read by the logon screen while a format 2 component reads it
// (readings.h). Every share is 0..1, rounded to hundredths, and -1 while it is not known.
struct Machine {
    float cpu = -1.0f;     // processor time in use over the last second, all processors together
    float memory = -1.0f;  // physical memory in use
    double memoryUsed = -1.0, memoryTotal = -1.0;  // bytes
    float disk = -1.0f;    // the space in use on the drive Windows is on
    double diskFree = -1.0, diskTotal = -1.0;      // bytes
    // The busiest engine of any graphics adapter, as Task Manager counts its GPU column; -1 when
    // Windows keeps no such counts (an adapter without a WDDM 2 driver).
    float gpu = -1.0f;
    uint64_t bootAt = 0;   // when Windows started, as UTC FILETIME ticks; 0 unknown
    bool restart = false;  // Windows waits for a restart to finish installing updates
    // The last kHistory readings of cpu, memory and gpu, one a second, oldest first, kept since the
    // screen came up.
    std::vector<float> cpuHistory, memoryHistory, gpuHistory;
};
constexpr size_t kHistory = 60;

// Whether the machine reaches anything: no network, only the local one, or the internet as
// Windows' network list judges it.
enum class NetworkState { None, Local, Internet };
// What carries the connection the machine would use to reach the internet.
enum class NetworkKind { None, Wifi, Ethernet, Cellular, Other };

struct Network {
    NetworkState state = NetworkState::None;
    NetworkKind kind = NetworkKind::None;
    std::wstring name;     // the Wi-Fi network's name, else the network's as Windows names it (CleanText)
    float signal = -1.0f;  // a Wi-Fi connection's signal quality, 0..1; -1 for anything else
};

// The keyboard as the password box would take it.
struct Keyboard {
    int caps = -1;          // Caps Lock: 1 on, 0 off, -1 not known
    std::wstring language;  // the input language, as a locale name (en-US, zh-CN ...)
};

// A picture from the signed-in person's own session -- the cover of what plays, their account
// picture -- as raw pixels: the agent decoded it as that person (livepicture.h), so nothing on the
// logon screen decodes an image. Premultiplied BGRA rows top to bottom, each colour at most its
// alpha, the longer side at most kMaxPictureSide.
struct Picture {
    int width = 0, height = 0;
    std::shared_ptr<const std::vector<uint8_t>> bgra;  // width * height * 4 bytes; null: no picture
    uint64_t id = 0;  // the pixels' hash (PictureId), which tells one picture from another
    bool has() const { return bgra && width > 0 && height > 0; }
};
constexpr int kMaxPictureSide = 512;
// A hash of a picture's size and pixels: two pictures with the same id are the same picture.
uint64_t PictureId(int width, int height, const uint8_t *bgra, size_t bytes);

// What the signed-in person's own session says of their notifications, calendar and focus, read by
// their agent as that person (sessiondata.h) and shown only on their own lock screen. Each part is
// unknown until the agent reads it: Windows lets apps read notifications and calendars only where
// the person allows it under Settings > Privacy & security.
struct Notification {
    std::wstring app, title, text;  // cleaned (CleanText); any may be empty
    uint64_t at = 0;                // when it arrived, as UTC FILETIME ticks; 0 unknown
};
struct Notifications {
    int count = -1;                     // in the notification centre; -1 not known
    std::vector<Notification> latest;   // the newest first, at most kMaxLatest
};
constexpr size_t kMaxLatest = 5;
// The next event of the person's calendars that has not ended, within the coming week.
struct Calendar {
    bool has = false;                  // false: none, or not known
    std::wstring title, location;      // cleaned
    uint64_t start = 0, end = 0;       // UTC FILETIME ticks; end 0 unknown
    bool allDay = false;
};
// Windows' focus: a focus session running, and Do not disturb (notifications held back).
struct Focus {
    int active = -1;  // 1 a focus session runs, 0 none, -1 not known
    int dnd = -1;     // 1 Do not disturb is on, 0 off, -1 not known
};

struct Snapshot {
    Battery battery;
    Media media;
    System system;
    Wallpaper wallpaper;
    Machine machine;
    Network network;
    Keyboard keyboard;
    // media.cover, the picture of what plays, while something plays and its app gives one.
    Picture cover;
    // user.picture, the signed-in person's account picture, on their own lock screen.
    Picture picture;
    // notifications.*, calendar.*, focus.*: from the signed-in person's session, on their own lock screen.
    Notifications notifications;
    Calendar calendar;
    Focus focus;
};

// The parts of a snapshot, so that what changed can be told from what a component reads.
enum Part : unsigned {
    kBatteryPart = 1u << 0,
    kMediaPart = 1u << 1,
    kSystemPart = 1u << 2,  // volume, mute, device, brightness
    kWallpaperPart = 1u << 3,
    kMachinePart = 1u << 4,  // the machine's counters: processor, memory, drive, graphics, their histories
    kNetworkPart = 1u << 5,
    kKeyboardPart = 1u << 6,
    kCoverPart = 1u << 7,
    kPicturePart = 1u << 8,
    kNotificationsPart = 1u << 9,
    kCalendarPart = 1u << 10,
    kFocusPart = 1u << 11,
    // When Windows started and whether a restart waits (Machine::bootAt, restart), which are read
    // without the counters and change seldom.
    kBootPart = 1u << 12,
};
// Which parts of `a` and `b` differ, as Part bits.
unsigned Differences(const Snapshot &a, const Snapshot &b);

// The battery as Windows reports it now. Energy saver (Battery::saver) is on when Windows' legacy
// battery saver flag says so, or when energy saver as Windows 11 24H2 and later report it does: that
// one Windows only tells as a notification, which the first call starts watching (WatchEnergySaver).
Battery ReadBattery();
// Starts watching energy saver as Windows 11 24H2 and later report it, once for the process: Windows
// answers with the state it is in on a thread of its own shortly after, and again each time it
// changes. A program reading the battery soon after it starts calls this first, so that the first
// read already knows. With a window, Windows' every answer also posts `message` to it, after
// ReadBattery has taken it. Earlier Windows never answer; their battery saver is the legacy flag.
void WatchEnergySaver(HWND tell = nullptr, UINT message = 0);
// What previews show in place of the real thing: a battery at 76% with 3:25 left, a song partway
// through, read at `now` (UTC FILETIME ticks), with a cover, the volume at 60%, the brightness at
// 80%, the wallpaper's music at its full level, a machine a little busy and up for three days, a
// Wi-Fi connection to the internet, Caps Lock off, and an account picture; three notifications, a
// meeting in 25 minutes, and focus and Do not disturb off. The two pictures are drawn here, the same
// in every preview: a cover of soft colour bands and a record, and the outline of a head and
// shoulders.
Snapshot Sample(uint64_t now);
// The picture the component library's card and the theme page's stage show for a <picture> setting
// with none chosen (alc::kSamplePicture): a sky going from blue to a warm horizon over the silhouette
// of a hill, 640 x 480, drawn here, the same each time.
const Picture &SamplePhoto();

struct Date {
    int year = 0, month = 0, day = 0;  // 0: no date
    bool valid() const { return year != 0; }
};
// YYYY-MM-DD, a real day from 1601 to 9999.
bool ParseDate(const std::wstring &text, Date *out);

// --- names ---------------------------------------------------------------------------------

// Text: words for a text ({time}, {media.title}). Fraction: 0..1 for a bar. State: one of a few
// words, only for conditions (battery.state).
enum class Kind { Text, Fraction, State };
// Which source a name belongs to, so the settings app can say what a component shows. Audio has no
// names: it is what a <spectrum> shows, the sound the output device plays (spectrum.h). Machine,
// Network and Keyboard have none either: only format 2 components read them (system.cpu ...,
// network.*, keyboard.*).
enum class Source { Clock, Battery, Media, Until, Audio, Machine, Network, Keyboard };

struct Variable {
    const wchar_t *name;
    Kind kind;
    Source source;
    std::vector<std::wstring> states;  // State: the words it can be
    const wchar_t *label;              // what the settings app calls a text showing it
};

// The variable `name` names, or null.
const Variable *Find(const std::wstring &name);
const std::vector<Variable> &Variables();
const wchar_t *LabelOf(Source source);  // e.g. 电量

// --- conditions ----------------------------------------------------------------------------

// name: it has a value. !name: it has none. name=word, name!=word: a state is, or is not, that
// word. One condition only: no "and", no "or".
struct Condition {
    enum class Op { Has, HasNot, Is, IsNot };
    std::wstring name;
    Op op = Op::Has;
    std::wstring value;  // Is, IsNot
};
// False for anything but that shape over a known name; a state's word must be one it can be.
bool ParseCondition(const std::wstring &text, Condition *out);

// --- filling in ----------------------------------------------------------------------------

// What a text, bar or condition is filled in from, besides the clock.
struct Context {
    const Snapshot *snapshot = nullptr;  // null: no battery, nothing playing
    Date until;                          // the panel's
    uint64_t now = 0;                    // UTC FILETIME ticks, for how far playback has got
    // The language words such as {power.status} and {until.unit} are in, as a locale name
    // (zh-CN, ja-JP ...): the clock's. Chinese, Japanese and English have their own; any other
    // language has English.
    std::wstring locale;
};

// The words for a non-clock Text variable; empty when it has no value. False if `name` is not
// one.
bool Fill(const std::wstring &name, const Context &context, const SYSTEMTIME &local, std::wstring *out);
// A Fraction variable's value, clamped to 0..1. False when it has none.
bool FractionOf(const std::wstring &name, const Context &context, double *out);
// A State variable's word.
std::wstring StateOf(const std::wstring &name, const Context &context, const SYSTEMTIME &local);

// --- text from elsewhere -------------------------------------------------------------------

// The most characters a text from another program keeps.
constexpr size_t kMaxText = 128;
// Text from another program, made fit for the logon screen: control characters, line breaks,
// and the marks that reorder text (bidirectional overrides and isolates) removed; runs of
// spaces made one; trimmed; cut to `max` characters without splitting a surrogate pair.
std::wstring CleanText(const std::wstring &text, size_t max = kMaxText);

}  // namespace animelogon::data
