#include "animelogon/alcrender.h"

#include <algorithm>
#include <deque>
#include <cmath>
#include <cwchar>

#include <functional>
#include <optional>
#include <utility>
#include <vector>

#include "alcgroups.h"
#include "animelogon/alcplaces.h"
#include "animelogon/alctext.h"
#include "animelogon/bitmap.h"
#include "animelogon/files.h"
#include "animelogon/secure.h"
#include "animelogon/timeformat.h"
#include "animelogon/zones.h"

namespace animelogon::alc {
namespace {

using expr::Value;

Value Words(std::wstring words) { return words.empty() ? Value() : Value::String(std::move(words)); }

void Put(expr::Table &t, const wchar_t *name, Value v) {
    if (!v.nil()) t.fields[name] = std::move(v);
}

Value TableOf(expr::Table t) { return Value::Of(std::make_shared<const expr::Table>(std::move(t))); }

// 1 for Monday to 7 for Sunday (Sakamoto's method), from the date alone.
int Weekday(int y, int m, int d) {
    static const int offsets[] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
    if (m < 1 || m > 12) return 0;
    if (m < 3) --y;
    const int sunday0 = (y + y / 4 - y / 100 + y / 400 + offsets[m - 1] + d) % 7;
    return sunday0 == 0 ? 7 : sunday0;
}

// The locale whose standard formats a language's dates take: the clock's own for the four AnimeLogon speaks.
std::wstring StandardLocale(const std::wstring &language) {
    std::wstring tag = language;
    for (wchar_t &c : tag) c = (wchar_t)towlower(c);
    if (tag == L"en") return L"en-US";
    if (tag == L"ja") return L"ja-JP";
    if (tag == L"zh" || tag == L"zh-hans") return L"zh-CN";
    if (tag == L"zh-hant") return L"zh-TW";
    return language;
}

// `instant` is the moment the clock's time is (zones::MomentOf).
Value TimeTable(const Moment &m, uint64_t instant) {
    const SYSTEMTIME &t = m.local;
    expr::Table time;
    Put(time, L"hour", Value::Number(t.wHour));
    Put(time, L"minute", Value::Number(t.wMinute));
    Put(time, L"second", Value::Number(t.wSecond));
    Put(time, L"year", Value::Number(t.wYear));
    Put(time, L"month", Value::Number(t.wMonth));
    Put(time, L"day", Value::Number(t.wDay));
    if (const int w = Weekday(t.wYear, t.wMonth, t.wDay)) Put(time, L"weekday", Value::Number(w));
    auto words = [&](const wchar_t *name) { return Words(FillText(name, m.format, m.style, t)); };
    Put(time, L"text", words(L"{time}"));
    Put(time, L"ampm", words(L"{ampm}"));
    Put(time, L"date", m.date.empty() ? words(L"{date}") : Words(timeformat::Format(m.date, m.format.locale, t)));
    Put(time, L"long", words(L"{date.long}"));
    Put(time, L"dayname", words(L"{weekday}"));
    Put(time, L"monthname", words(L"{month}"));
    // The clock's language as a locale name (zh-CN, ja-JP, en-US), for words a component brings in
    // several languages of its own.
    Put(time, L"language", Value::String(m.format.locale));
    // This computer's offset from UTC, in minutes. Time.at(zone) is a function (Roots::TimeAt).
    Put(time, L"offset", Value::Number(zones::OffsetOf(t, instant)));
    return TableOf(std::move(time));
}

data::Context ContextOf(const Moment &m) { return data::Context{m.data, data::Date{}, m.utc, m.format.locale}; }

Value Filled(const wchar_t *name, const Moment &m) {
    std::wstring out;
    data::Fill(name, ContextOf(m), m.local, &out);
    return Words(std::move(out));
}

Value Fraction(const wchar_t *name, const Moment &m) {
    double f = 0.0;
    return data::FractionOf(name, ContextOf(m), &f) ? Value::Number(f) : Value();
}

Value State(const wchar_t *name, const Moment &m) { return Words(data::StateOf(name, ContextOf(m), m.local)); }

Value BatteryTable(const Moment &m) {
    expr::Table battery;
    if (m.data) {
        const data::Battery &b = m.data->battery;
        if (b.percent >= 0) {
            Put(battery, L"percent", Value::Number(b.percent));
            Put(battery, L"level", Value::Number(b.percent / 100.0));
        }
        if (b.secondsLeft >= 0) Put(battery, L"secondsLeft", Value::Number(b.secondsLeft));
        Put(battery, L"saver", Value::Boolean(b.saver));
    }
    Put(battery, L"state", State(L"battery.state", m));
    Put(battery, L"remaining", Filled(L"battery.remaining", m));
    Put(battery, L"remainingLong", Filled(L"battery.remaining.long", m));
    Put(battery, L"status", Filled(L"battery.status", m));
    Put(battery, L"glyph", Filled(L"battery.glyph", m));
    return TableOf(std::move(battery));
}

Value PowerTable(const Moment &m) {
    expr::Table power;
    Put(power, L"source", State(L"power.source", m));
    Put(power, L"status", Filled(L"power.status", m));
    return TableOf(std::move(power));
}

Value MediaTable(const Moment &m) {
    expr::Table media;
    Put(media, L"state", State(L"media.state", m));
    if (m.data && m.data->media.state != data::MediaState::None) {
        const data::Media &d = m.data->media;
        Put(media, L"title", Words(d.title));
        Put(media, L"artist", Words(d.artist));
        Put(media, L"album", Words(d.album));
        Put(media, L"app", Words(d.app));
        // Where playback has got to by now, as format 1's {media.position} counts it.
        double position = d.position;
        if (d.state == data::MediaState::Playing && d.at && m.utc > d.at) position += (double)(m.utc - d.at) / 1e7 * d.rate;
        if (d.duration > 0.0) position = std::min(position, d.duration);
        Put(media, L"position", Value::Number(std::floor(std::max(0.0, position))));
        if (d.duration > 0.0) Put(media, L"duration", Value::Number(std::floor(d.duration)));
    }
    Put(media, L"progress", Fraction(L"media.progress", m));
    Put(media, L"positionText", Filled(L"media.position", m));
    Put(media, L"durationText", Filled(L"media.duration", m));
    Put(media, L"glyph", Filled(L"media.glyph", m));
    Put(media, L"status", Filled(L"media.status", m));
    // The cover belongs to what plays: none while nothing does.
    if (m.data && m.data->media.state != data::MediaState::None && m.data->cover.has())
        Put(media, L"cover", Value::String(DataPictureValue(L"media.cover", m.data->cover.id)));
    return TableOf(std::move(media));
}

// user.picture: the person's own, on their own lock screen.
Value UserTable(const Moment &m) {
    expr::Table user;
    if (m.locked && m.data && m.data->picture.has())
        Put(user, L"picture", Value::String(DataPictureValue(L"user.picture", m.data->picture.id)));
    return TableOf(std::move(user));
}

// notifications.*: the person's own, on their own lock screen.
Value NotificationsTable(const Moment &m) {
    expr::Table notifications;
    if (m.locked && m.data && m.data->notifications.count >= 0) {
        const data::Notifications &n = m.data->notifications;
        Put(notifications, L"count", Value::Number(n.count));
        expr::Table latest;
        for (const data::Notification &x : n.latest) {
            expr::Table item;
            Put(item, L"app", Words(x.app));
            Put(item, L"title", Words(x.title));
            Put(item, L"text", Words(x.text));
            if (x.at && m.utc >= x.at) Put(item, L"minutesAgo", Value::Number(std::floor((double)(m.utc - x.at) / 6e8)));
            latest.list.push_back(TableOf(std::move(item)));
        }
        Put(notifications, L"latest", TableOf(std::move(latest)));
    }
    return TableOf(std::move(notifications));
}

// The local time of a moment given as UTC FILETIME ticks.
bool LocalOf(uint64_t utc, SYSTEMTIME *out) {
    FILETIME ft{(DWORD)(utc & 0xFFFFFFFFu), (DWORD)(utc >> 32)};
    SYSTEMTIME u{};
    return FileTimeToSystemTime(&ft, &u) && SystemTimeToTzSpecificLocalTime(nullptr, &u, out);
}

// calendar.*: the person's next event, on their own lock screen.
Value CalendarTable(const Moment &m) {
    expr::Table calendar;
    if (m.locked && m.data && m.data->calendar.has) {
        const data::Calendar &c = m.data->calendar;
        Put(calendar, L"title", Words(c.title));
        Put(calendar, L"location", Words(c.location));
        Put(calendar, L"allDay", Value::Boolean(c.allDay));
        // Whole minutes until it starts, counted up so that "in 1 minute" lasts until it does.
        Put(calendar, L"minutes", Value::Number(c.start > m.utc ? std::ceil((double)(c.start - m.utc) / 6e8) : 0.0));
        Put(calendar, L"ongoing", Value::Boolean(c.start <= m.utc));
        SYSTEMTIME local{};
        if (LocalOf(c.start, &local)) {
            if (!c.allDay) Put(calendar, L"time", Words(FillText(L"{time}", m.format, m.style, local)));
            Put(calendar, L"dayname", Words(FillText(L"{weekday}", m.format, m.style, local)));
            Put(calendar, L"today", Value::Boolean(local.wYear == m.local.wYear && local.wMonth == m.local.wMonth && local.wDay == m.local.wDay));
        }
    }
    return TableOf(std::move(calendar));
}

// focus.*: Windows' focus and Do not disturb, on the person's own lock screen.
Value FocusTable(const Moment &m) {
    expr::Table focus;
    if (m.locked && m.data) {
        if (m.data->focus.active >= 0) Put(focus, L"active", Value::Boolean(m.data->focus.active != 0));
        if (m.data->focus.dnd >= 0) Put(focus, L"doNotDisturb", Value::Boolean(m.data->focus.dnd != 0));
    }
    return TableOf(std::move(focus));
}

// The picture an image's src names when it is one from data, as the moment has it: the cover while
// something plays, the account picture while locked; null for anything else, and for a value whose
// id is not the picture's now.
const data::Picture *PictureFor(const std::wstring &value, const Moment &m) {
    std::wstring name;
    if (!IsDataPicture(value, &name)) return nullptr;
    if (name == L"picture" || name == L"file") {
        // One the component's backend made, or one the person chose for a <picture> setting: the
        // screen loaded the pictures its store names and those its settings name.
        if (!m.pictures) return nullptr;
        const auto it = m.pictures->find(value);
        return it != m.pictures->end() && it->second.has() ? &it->second : nullptr;
    }
    if (!m.data) return nullptr;
    const bool cover = name == L"media.cover";
    if (cover && m.data->media.state == data::MediaState::None) return nullptr;
    if (!cover && !m.locked) return nullptr;
    const data::Picture &p = cover ? m.data->cover : m.data->picture;
    return p.has() && DataPictureValue(name, p.id) == value ? &p : nullptr;
}

// `settings` (a table as SettingsTable makes it) with each <picture> setting as the moment shows it:
// its "file#..." value while the moment carries that picture's pixels, kSamplePicture for one with
// none chosen where the moment shows samples and carries the sample's, nil otherwise. The same table
// when nothing changes.
Value WithPictures(const Component &c, const Value &settings, const Moment &m) {
    const expr::Table *top = settings.table();
    if (!top) return settings;
    auto carried = [&](const std::wstring &value) {
        if (!m.pictures) return false;
        const auto it = m.pictures->find(value);
        return it != m.pictures->end() && it->second.has();
    };
    std::shared_ptr<expr::Table> out;                                // made once a value changes
    std::map<std::wstring, std::shared_ptr<expr::Table>> groups;    // likewise, each group's table
    for (const Setting &s : c.settings) {
        if (s.kind != SettingKind::Picture) continue;
        const expr::Table *in = s.group.empty() ? top : top->Field(s.group).table();
        if (!in) continue;
        const Value v = in->Field(s.name);
        Value shown;
        if (v.type() == Value::Type::String && carried(v.string())) shown = v;
        else if (v.nil() && m.samples && carried(kSamplePicture)) shown = Value::String(kSamplePicture);
        if (shown.nil() && v.nil()) continue;
        if (shown.type() == Value::Type::String && v.type() == Value::Type::String && shown.string() == v.string()) continue;
        if (!out) out = std::make_shared<expr::Table>(*top);
        if (s.group.empty()) {
            out->fields[s.name] = shown;
        } else {
            std::shared_ptr<expr::Table> &g = groups[s.group];
            if (!g) g = std::make_shared<expr::Table>(*in);
            g->fields[s.name] = shown;
        }
    }
    if (!out) return settings;
    for (auto &[id, g] : groups) out->fields[id] = Value::Of(std::move(g));
    return Value::Of(std::move(out));
}

// System's fields by where they come from: the sound and the screen (Reads::system), and the
// machine's counters (Reads::machine). restart and uptime come from when Windows started and the
// update keys, read without the counters (Reads::restart, Reads::uptime).
const wchar_t *const kSystemFields[] = {L"volume", L"mute", L"device", L"brightness"};
const wchar_t *const kMachineFields[] = {L"cpu",      L"memory", L"memoryUsed", L"memoryTotal",   L"disk",      L"diskFree",
                                         L"diskTotal", L"gpu",    L"cpuHistory", L"memoryHistory", L"gpuHistory"};

Value SystemTable(const Moment &m) {
    expr::Table system;
    if (m.data) {
        const data::System &s = m.data->system;
        if (s.volume >= 0.0f) {
            Put(system, L"volume", Value::Number(std::round(std::clamp(s.volume, 0.0f, 1.0f) * 100.0f) / 100.0));
            Put(system, L"mute", Value::Boolean(s.mute));
            Put(system, L"device", Words(s.device));
        }
        if (s.brightness >= 0.0f)
            Put(system, L"brightness", Value::Number(std::round(std::clamp(s.brightness, 0.0f, 1.0f) * 100.0f) / 100.0));
        const data::Machine &k = m.data->machine;
        auto share = [&](const wchar_t *name, float v) {
            if (v >= 0.0f) Put(system, name, Value::Number(std::round(std::clamp(v, 0.0f, 1.0f) * 100.0f) / 100.0));
        };
        auto bytes = [&](const wchar_t *name, double v) {
            if (v >= 0.0) Put(system, name, Value::Number(std::floor(v)));
        };
        share(L"cpu", k.cpu);
        share(L"memory", k.memory);
        bytes(L"memoryUsed", k.memoryUsed);
        bytes(L"memoryTotal", k.memoryTotal);
        share(L"disk", k.disk);
        bytes(L"diskFree", k.diskFree);
        bytes(L"diskTotal", k.diskTotal);
        share(L"gpu", k.gpu);
        auto history = [&](const wchar_t *name, const std::vector<float> &values) {
            if (values.empty()) return;
            expr::Table list;
            for (float v : values) list.list.push_back(Value::Number(std::round(std::clamp(v, 0.0f, 1.0f) * 100.0f) / 100.0));
            Put(system, name, TableOf(std::move(list)));
        };
        history(L"cpuHistory", k.cpuHistory);
        history(L"memoryHistory", k.memoryHistory);
        history(L"gpuHistory", k.gpuHistory);
        // Whole seconds since Windows started, as of this evaluation.
        if (k.bootAt && m.utc >= k.bootAt) Put(system, L"uptime", Value::Number(std::floor((double)(m.utc - k.bootAt) / 1e7)));
        if (k.bootAt) Put(system, L"restart", Value::Boolean(k.restart));
    }
    return TableOf(std::move(system));
}

Value NetworkTable(const Moment &m) {
    expr::Table network;
    const data::Network n = m.data ? m.data->network : data::Network{};
    static const wchar_t *const kStates[] = {L"none", L"local", L"internet"};
    static const wchar_t *const kKinds[] = {L"none", L"wifi", L"ethernet", L"cellular", L"other"};
    Put(network, L"state", Value::String(kStates[(int)n.state]));
    Put(network, L"kind", Value::String(kKinds[(int)n.kind]));
    if (n.state != data::NetworkState::None) {
        Put(network, L"name", Words(n.name));
        if (n.signal >= 0.0f) Put(network, L"signal", Value::Number(std::round(std::clamp(n.signal, 0.0f, 1.0f) * 100.0f) / 100.0));
    }
    return TableOf(std::move(network));
}

Value KeyboardTable(const Moment &m) {
    expr::Table keyboard;
    if (m.data) {
        const data::Keyboard &k = m.data->keyboard;
        if (k.caps >= 0) Put(keyboard, L"caps", Value::Boolean(k.caps != 0));
        Put(keyboard, L"language", Words(k.language));
    }
    return TableOf(std::move(keyboard));
}

Value WallpaperTable(const Moment &m) {
    expr::Table wallpaper;
    if (m.data) {
        const data::Wallpaper &w = m.data->wallpaper;
        if (w.volume >= 0.0f) {
            Put(wallpaper, L"volume", Value::Number(std::round(std::clamp(w.volume, 0.0f, 1.0f) * 100.0f) / 100.0));
            Put(wallpaper, L"mute", Value::Boolean(w.mute));
        }
    }
    return TableOf(std::move(wallpaper));
}

Value SessionTable(const Moment &m) {
    expr::Table session;
    Put(session, L"state", Value::String(m.locked ? L"locked" : L"startup"));
    if (m.locked) Put(session, L"user", Words(m.user));
    return TableOf(std::move(session));
}

// The root names, as one moment gives them: AnimeLogon's objects under their reserved names
// (alc::IsReserved), and the frontend script's variables.
class Roots : public expr::Scope {
public:
    Roots(const Moment &m, const Component &c, const Value &settings, const std::vector<std::pair<std::wstring, std::wstring>> &views)
        : moment_(m), component_(c), order_(TableOrder(c, m.format.locale)), instant_(zones::MomentOf(m.local, m.utc)) {
        roots_[L"Time"] = TimeTable(m, instant_);
        roots_[L"Battery"] = BatteryTable(m);
        roots_[L"Power"] = PowerTable(m);
        roots_[L"Media"] = MediaTable(m);
        roots_[L"Session"] = SessionTable(m);
        // A place, in Settings or the Feed, named in the lock screen's language (alcplaces.h); a
        // picture there only while the moment carries its pixels.
        roots_[L"Settings"] = WithPictures(c, NamedPlaces(c, settings, m.format.locale), m);
        // The store block holds what the person fills in on the Feed page, by module id, the
        // component's own data and what its <fetch>es fetched; the markup reads them as Feed, Store
        // and, for each <fetch> written in <var>, the variable it is. A fetch made once per setting
        // keeps one entry for each; the placement reads its own.
        Value feed, store, results, status;
        const Value block = m.store && m.store->table() ? StoreView(*m.store, views) : TableOf({});
        SplitStore(c, block, &feed, &store);
        roots_[L"Feed"] = NamedFeedPlaces(c, feed, m.format.locale);
        roots_[L"Store"] = store;
        // What each <fetch> in <var> fetched, as its variable, and how each went (Fetch.<id>).
        FetchView(c, block, &results, &status);
        for (const Source &src : c.sources)
            if (src.variable) roots_[src.id] = results.table() ? results.table()->Field(src.id) : Value();
        roots_[L"Fetch"] = status;
        // The secrets filled in, never their values: each reads as "<secret id>".
        expr::Table secret;
        if (m.secrets)
            for (const std::wstring &id : *m.secrets)
                if (const FeedModule *module = FindModule(c.feed, id); module && module->kind == ModuleKind::Secret)
                    secret.fields[id] = Value::String(L"<secret " + id + L">");
        roots_[L"Secret"] = TableOf(std::move(secret));
        roots_[L"System"] = SystemTable(m);
        roots_[L"Network"] = NetworkTable(m);
        roots_[L"Keyboard"] = KeyboardTable(m);
        roots_[L"Wallpaper"] = WallpaperTable(m);
        roots_[L"User"] = UserTable(m);
        roots_[L"Notifications"] = NotificationsTable(m);
        roots_[L"Calendar"] = CalendarTable(m);
        roots_[L"Focus"] = FocusTable(m);
        expr::Table service;
        service.fields[L"ready"] = Value::Boolean(m.ready);
        roots_[L"Service"] = TableOf(std::move(service));
        expr::Table component;
        Put(component, L"page", Value::Number(std::clamp(m.page, 1, std::max(1, c.pages))));
        Put(component, L"pages", Value::Number(std::max(1, c.pages)));
        roots_[L"Component"] = TableOf(std::move(component));
        script_ = m.script ? m.script->table() : nullptr;
    }

    bool Lookup(std::wstring_view name, Value *out) const override {
        // The frontend script's variables first; they never share a name with a root.
        if (script_) {
            const auto v = script_->fields.find(name);
            if (v != script_->fields.end()) {
                *out = v->second;
                return true;
            }
        }
        const auto it = roots_.find(name);
        if (it != roots_.end()) {
            *out = it->second;
            return true;
        }
        if (name != L"Locale") return false;
        // The lock screen's language, the clock's, and what the component's words resolve to in it,
        // worked out the first time an expression reads it (it asks Windows for the regional ways).
        if (locale_.nil()) locale_ = LocaleValue(LocaleOf(moment_.format, moment_.style), &component_);
        *out = locale_;
        return true;
    }

    // t(): the component's words in the clock's language, down the tables TableOrder gave for it.
    Value Translate(const Value &key, const Value &args) const override { return alc::Translate(component_, order_, key, args); }

    // Time.at(zone): the time in a time zone at this moment, its words as Time's. One table for each
    // zone an evaluation asks for, kept while it lasts, so that the same zone is the same table and
    // the Tracker knows each as Time's (Zoned).
    Value TimeAt(const Value &zone) const override {
        if (zone.type() != Value::Type::String) return {};
        const auto it = zoned_.find(zone.string());
        if (it != zoned_.end()) return it->second;
        if (zoned_.size() >= kMaxZones) return {};
        Value v = zones::At(zone, instant_, moment_.local, moment_.format, moment_.style);
        zoned_.emplace(zone.string(), v);
        return v;
    }
    // Time.format(pattern, language, zone): without a pattern the date as Time.date is written, without
    // a language in the clock's, without a zone here. Nil for a zone Windows does not know, and where the clock
    // settings show no date.
    Value TimeFormat(const Value &pattern, const Value &language, const Value &zone) const override {
        auto given = [](const Value &v) { return v.type() == Value::Type::String ? v.string() : std::wstring(); };
        SYSTEMTIME t = moment_.local;
        if (!zone.nil() && (zone.type() != Value::Type::String || !zones::TimeIn(zone.string(), instant_, &t, nullptr))) return {};
        const std::wstring tongue = given(language).substr(0, LOCALE_NAME_MAX_LENGTH - 1), words = given(pattern).empty() ? moment_.date : given(pattern);
        if (!words.empty()) return Words(timeformat::Format(words, tongue.empty() ? moment_.format.locale : tongue, t));
        return Words(FillText(L"{date}", FormatFor(moment_.format, StandardLocale(tongue)), moment_.style, t));
    }
    // Whether Time.date changes with the seconds: a date pattern of the component's own that writes them.
    bool DateHasSeconds() const { return timeformat::HasSeconds(moment_.date); }
    // Whether `t` is a table Time.at gave in this evaluation.
    bool Zoned(const expr::Table *t) const {
        for (const auto &[name, v] : zoned_)
            if (v.table() == t) return true;
        return false;
    }

    // A root's table as this moment gives it; null for a name that is not one.
    const expr::Table *Table(std::wstring_view name) const {
        const auto it = roots_.find(name);
        return it == roots_.end() ? nullptr : it->second.table();
    }

private:
    // The zones one evaluation may ask the time in; past them Time.at gives nil.
    static constexpr size_t kMaxZones = 64;

    const Moment &moment_;
    const Component &component_;
    std::vector<int> order_;
    uint64_t instant_;  // the moment the clock's time is (zones::MomentOf)
    mutable std::map<std::wstring, Value, std::less<>> zoned_;
    mutable Value locale_;
    std::map<std::wstring, Value, std::less<>> roots_;
    const expr::Table *script_ = nullptr;
};

// What one evaluation reads of the clock and the data (Instance::Render's `read`): the fields its
// expressions read of the roots that hold them (expr::Watch), and the pictures from data it shows.
// The roots' tables are new for each evaluation, so a table is known as a root by its address.
class Tracker : public expr::Watch {
public:
    explicit Tracker(const Roots &roots) : rootsOf_(roots) {
        for (const wchar_t *name : {L"Time", L"Battery", L"Power", L"Media", L"System", L"Network", L"Keyboard", L"User",
                                    L"Notifications", L"Calendar", L"Focus"})
            if (const expr::Table *t = roots.Table(name)) roots_.emplace_back(t, name);
    }

    void Field(const expr::Table *table, std::wstring_view name) override {
        if (const wchar_t *root = RootOf(table)) Note(root, name, false);
    }
    void Whole(const expr::Table *table) override {
        if (const wchar_t *root = RootOf(table)) Note(root, {}, true);
    }
    // An element shows the picture from data named `name` (IsDataPicture): what plays, or the
    // signed-in person's own.
    void Picture(const std::wstring &name) {
        if (name == L"media.cover") read_.media = read_.cover = true;
        else if (name == L"user.picture") read_.picture = true;
    }
    const Reads &read() const { return read_; }

private:
    // The root a table is, by its address; a zone's time (Time.at) is Time's.
    const wchar_t *RootOf(const expr::Table *table) const {
        for (const auto &[t, name] : roots_)
            if (t == table) return name;
        return rootsOf_.Zoned(table) ? L"Time" : nullptr;
    }

    void Note(std::wstring_view root, std::wstring_view field, bool whole) {
        auto among = [&](const auto &names) {
            return whole || std::any_of(std::begin(names), std::end(names), [&](const wchar_t *n) { return field == n; });
        };
        Reads &r = read_;
        if (root == L"Time") {
            // The rest of Time changes with the minute, which always evaluates it again.
            if (whole || field == L"second" || (field == L"date" && rootsOf_.DateHasSeconds())) r.seconds = true;
        } else if (root == L"Battery" || root == L"Power") {
            r.battery = true;
        } else if (root == L"Media") {
            r.media = true;
            if (whole || field == L"position" || field == L"progress" || field == L"positionText") r.playback = true;
            if (whole || field == L"cover") r.cover = true;
        } else if (root == L"System") {
            if (among(kSystemFields)) r.system = true;
            if (among(kMachineFields)) r.machine = true;
            if (whole || field == L"restart") r.restart = true;
            if (whole || field == L"uptime") r.uptime = true;
        } else if (root == L"Network") {
            r.network = true;
        } else if (root == L"Keyboard") {
            r.keyboard = true;
        } else if (root == L"User") {
            r.picture = true;
        } else if (root == L"Notifications") {
            r.notifications = true;
        } else if (root == L"Calendar") {
            r.calendar = true;
        } else if (root == L"Focus") {
            r.focus = true;
        }
    }

    const Roots &rootsOf_;
    std::vector<std::pair<const expr::Table *, const wchar_t *>> roots_;
    Reads read_;
};

// Names a block gives: an {#each}'s item and position, and the {@const}s of one list of nodes.
class Frame : public expr::Scope {
public:
    explicit Frame(const expr::Scope *parent) : parent_(parent) {}

    void Set(const std::wstring &name, Value value) {
        for (auto &n : names_)
            if (n.first == name) {
                n.second = std::move(value);
                return;
            }
        names_.emplace_back(name, std::move(value));
    }

    bool Lookup(std::wstring_view name, Value *out) const override {
        for (auto it = names_.rbegin(); it != names_.rend(); ++it)
            if (it->first == name) {
                *out = it->second;
                return true;
            }
        return parent_ && parent_->Lookup(name, out);
    }

    Value Translate(const Value &key, const Value &args) const override {
        return parent_ ? parent_->Translate(key, args) : expr::Scope::Translate(key, args);
    }
    Value TimeAt(const Value &zone) const override { return parent_ ? parent_->TimeAt(zone) : expr::Scope::TimeAt(zone); }
    Value TimeFormat(const Value &pattern, const Value &language, const Value &zone) const override {
        return parent_ ? parent_->TimeFormat(pattern, language, zone) : expr::Scope::TimeFormat(pattern, language, zone);
    }

private:
    const expr::Scope *parent_;
    std::vector<std::pair<std::wstring, Value>> names_;
};

// Each element of a component's markup numbered once, in the order it is written, so that the
// same element is known again from one evaluation to the next.
std::map<const Node *, int> NumberElements(const std::vector<Node> &markup) {
    std::map<const Node *, int> ids;
    std::function<void(const std::vector<Node> &)> walk = [&](const std::vector<Node> &nodes) {
        for (const Node &n : nodes) {
            if (n.kind == Node::Kind::Element) ids.emplace(&n, (int)ids.size() + 1);
            walk(n.children);
            for (const auto &b : n.branches) walk(b);
            walk(n.otherwise);
        }
    };
    walk(markup);
    return ids;
}

class Renderer {
public:
    // `tracker`, if given, is told what the evaluation reads (Instance::Render's `read`).
    Renderer(const Component &c, const std::map<const Node *, int> &ids, const Instance::Placements &placements,
             const Moment &moment, std::map<std::wstring, std::wstring> *authored = nullptr, Tracker *tracker = nullptr)
        : c_(c), ids_(ids), placements_(placements), moment_(moment), authored_(authored), tracker_(tracker) {
        budget_.steps = kRenderSteps;
    }

    skin::Resolved Run(const expr::Scope &roots) {
        for (const css::Rule &r : c_.sheet.rules)
            for (const auto &selector : r.selectors) pseudos_ = pseudos_ || css::PseudoOf(*selector) != css::Pseudo::None;
        Walk(c_.markup, roots, [&](const Node &n, const expr::Scope &scope) {
            if (n.kind != Node::Kind::Element) return;
            if (n.name == L"div") BoxPanel(n, scope);
        });
        return std::move(out_);
    }

private:
    using Visit = std::function<void(const Node &, const expr::Scope &)>;

    bool Spent() const { return budget_.exhausted; }

    // Takes one step of the evaluation's budget, as an expression's step does; false once it has run
    // out. Each time an {#each} goes round and each element or words the walk reaches costs one, so
    // that a body with nothing to evaluate in it is bounded too, and loops inside loops cannot
    // multiply past the budget.
    bool Step() {
        if (budget_.exhausted || --budget_.steps < 0) {
            budget_.exhausted = true;
            return false;
        }
        return true;
    }

    // The element as it is known from one evaluation to the next: where it is written, and for
    // each {#each} around it which time round, for each {#key} its value.
    std::wstring Key(const Node &n) const {
        const auto it = ids_.find(&n);
        std::wstring key = L"e" + std::to_wstring(it == ids_.end() ? 0 : it->second);
        for (const std::wstring &round : rounds_) key += round;
        return key;
    }

    // A {#key}'s value as part of a key: a hash of its type and what it holds (a table by what it
    // holds, as it is made anew each evaluation), so that a long value keeps keys short.
    static std::wstring KeyOf(const Value &v) {
        uint64_t h = 1469598103934665603ull;  // FNV-1a
        auto mix = [&](const std::wstring &s) {
            for (wchar_t c : s) {
                h ^= (uint64_t)c;
                h *= 1099511628211ull;
            }
            h ^= 0xFFFF;
            h *= 1099511628211ull;
        };
        std::function<void(const Value &, int)> add = [&](const Value &x, int depth) {
            mix(std::to_wstring((int)x.type()));
            if (x.type() != Value::Type::Table) {
                mix(expr::ToText(x));
                return;
            }
            if (depth > 8) return;
            for (const Value &item : x.table()->list) add(item, depth + 1);
            for (const auto &[name, field] : x.table()->fields) {
                mix(name);
                add(field, depth + 1);
            }
        };
        add(v, 0);
        wchar_t text[17];
        swprintf(text, 17, L"%016llx", (unsigned long long)h);
        return text;
    }

    // Whether the pointer is over the element known by `key` (Moment::hovered).
    bool Hovered(const std::wstring &key) const {
        return std::find(moment_.hovered.begin(), moment_.hovered.end(), key) != moment_.hovered.end();
    }

    // What Pointer reads inside the panel that will be the next one drawn: { x, y } as shares of its
    // box while the pointer is over the placement (Moment::pointer), nil otherwise.
    Value PointerHere() const {
        const size_t at = out_.panels.size();
        if (at >= moment_.pointer.size()) return Value();
        expr::Table t;
        Put(t, L"x", Value::Number(moment_.pointer[at].first));
        Put(t, L"y", Value::Number(moment_.pointer[at].second));
        return TableOf(std::move(t));
    }

    // Whether an element has pointer events of its own, and whether one of them takes presses.
    static bool PointerEvents(const Node &n, bool *presses) {
        bool any = false;
        *presses = false;
        for (const Directive &d : n.directives) {
            if (d.kind != Directive::Kind::On) continue;
            const std::wstring &name = d.value.name;
            if (name == L"pointerdown" || name == L"pointerup") any = *presses = true;
            else if (name == L"pointerenter" || name == L"pointerleave") any = true;
        }
        return any;
    }

    // A transition's seconds, from {{ duration = s, delay = s }}.
    void Timing(const Directive &d, const expr::Scope &scope, skin::Transition *t) {
        if (!d.hasValue || d.value.kind != Attribute::Kind::Expression) return;
        const Value v = Eval(d.value.expression, scope);
        const expr::Table *table = v.table();
        if (!table) return;
        auto seconds = [&](const wchar_t *name, float *out) {
            const auto f = table->fields.find(name);
            if (f != table->fields.end() && f->second.type() == Value::Type::Number && std::isfinite(f->second.number()))
                *out = (float)std::clamp(f->second.number(), 0.0, 60.0);
        };
        seconds(L"duration", &t->duration);
        seconds(L"delay", &t->delay);
    }

    // What a format 2 element carries besides its look: its key, the attributes that ease (from
    // `motions`), and its ways in and out.
    void Live(const Node &n, const expr::Scope &scope, const std::vector<skin::Motion> &motions, skin::Live *live) {
        live->key = Key(n);
        live->motions = motions;
        for (const Directive &d : n.directives) {
            if (d.kind != Directive::Kind::Transition && d.kind != Directive::Kind::In && d.kind != Directive::Kind::Out) continue;
            skin::Transition t;
            t.kind = d.value.name == L"rise" ? skin::Enter::Rise : d.value.name == L"zoom" ? skin::Enter::Zoom : skin::Enter::Fade;
            Timing(d, scope, &t);
            if (d.kind != Directive::Kind::Out) live->in = t;
            if (d.kind != Directive::Kind::In) live->out = t;
        }
    }

    Value Eval(int index, const expr::Scope &scope) {
        if (index < 0 || (size_t)index >= c_.expressions.size() || Spent()) return {};
        return expr::Evaluate(c_.expressions[index], scope, &budget_, tracker_);
    }

    // The elements and words of `nodes`, blocks opened: the branch of an {#if} that holds, an
    // {#each}'s body once for each item, and {@const}s as names for the nodes after them.
    void Walk(const std::vector<Node> &nodes, const expr::Scope &parent, const Visit &visit) {
        Frame frame(&parent);
        for (const Node &n : nodes) {
            if (Spent()) return;
            switch (n.kind) {
            case Node::Kind::Element:
            case Node::Kind::Text:
                if (!Step()) return;
                visit(n, frame);
                break;
            case Node::Kind::Const: frame.Set(n.item, Eval(n.expression, frame)); break;
            case Node::Kind::If: {
                bool taken = false;
                for (size_t i = 0; i < n.conditions.size() && i < n.branches.size(); ++i)
                    if (Eval(n.conditions[i], frame).truthy()) {
                        Walk(n.branches[i], frame, visit);
                        taken = true;
                        break;
                    }
                if (!taken) Walk(n.otherwise, frame, visit);
                break;
            }
            case Node::Kind::Each: {
                const Value list = Eval(n.expression, frame);
                const expr::Table *t = list.table();
                if (!t || t->list.empty()) {
                    Walk(n.otherwise, frame, visit);
                    break;
                }
                for (size_t i = 0; i < t->list.size() && i < kMaxRepeats && Step(); ++i) {
                    Frame item(&frame);
                    item.Set(n.item, t->list[i]);
                    if (!n.index.empty()) item.Set(n.index, Value::Number((double)(i + 1)));
                    rounds_.push_back(L"/" + std::to_wstring(i + 1));
                    Walk(n.children, item, visit);
                    rounds_.pop_back();
                }
                break;
            }
            case Node::Kind::Key: {
                // What it holds is known by the value too: another value, other elements.
                rounds_.push_back(L"#" + KeyOf(Eval(n.expression, frame)));
                Walk(n.children, frame, visit);
                rounds_.pop_back();
                break;
            }
            }
        }
    }

    // An attribute's value as text; false when it has none (nil), so the default holds.
    bool Text(const Attribute &a, const expr::Scope &scope, std::wstring *out) {
        switch (a.kind) {
        case Attribute::Kind::Literal: *out = a.literal; return true;
        case Attribute::Kind::Expression: {
            const Value v = Eval(a.expression, scope);
            if (v.nil() || v.table()) return false;
            *out = expr::ToText(v);
            return true;
        }
        case Attribute::Kind::Template:
            out->clear();
            for (size_t i = 0; i < a.texts.size(); ++i) {
                *out += a.texts[i];
                if (i < a.expressions.size()) *out += expr::ToText(Eval(a.expressions[i], scope));
            }
            return true;
        }
        return false;
    }
    // Text(), and the words each expression in it gave, into `values` (for Given).
    bool Text(const Attribute &a, const expr::Scope &scope, std::wstring *out, std::vector<std::wstring> *values) {
        if (a.kind != Attribute::Kind::Template) {
            if (!Text(a, scope, out)) return false;
            if (a.kind == Attribute::Kind::Expression) values->push_back(*out);
            return true;
        }
        out->clear();
        for (size_t i = 0; i < a.texts.size(); ++i) {
            *out += a.texts[i];
            if (i >= a.expressions.size()) continue;
            values->push_back(expr::ToText(Eval(a.expressions[i], scope)));
            *out += values->back();
        }
        return true;
    }

    // The pictures from data that the words `words` of one expression give a style: the words
    // themselves when they are one (url({Media.cover})), and those the url() they write name. As an
    // <img>'s src, which picture it is is read from the data, whatever the expression was made of;
    // the evaluation carries its pixels while the data has them, and a url() may then name it
    // (css::Sources::pictures). Only an expression's words count: a picture from data written out
    // in the markup is never drawn.
    void Given(const std::wstring &words) {
        if (words.find(L'#') == std::wstring::npos) return;
        auto give = [&](const std::wstring &value) {
            std::wstring which;
            if (!IsDataPicture(value, &which)) return;
            if (tracker_) tracker_->Picture(which);
            given_.insert(value);
            if (const data::Picture *p = PictureFor(value, moment_)) out_.pictures[value] = *p;
        };
        give(words);
        if (words.find(L'(') != std::wstring::npos)
            for (const std::wstring &address : css::Urls(words)) give(address);
    }

    static std::optional<skin::Motion> MotionOf(const expr::Motion &m, const std::wstring &attribute) {
        if (m.kind == expr::Motion::Kind::None) return std::nullopt;
        skin::Motion out;
        out.attribute = attribute;
        out.spring = m.kind == expr::Motion::Kind::Spring;
        out.seconds = (float)std::clamp(m.seconds, 0.0, 60.0);
        out.stiffness = (float)std::clamp(m.stiffness, 0.001, 1.0);
        out.damping = (float)std::clamp(m.damping, 0.0, 1.0);
        return out;
    }

    // The attributes `n`'s hover: or pressed: give (`kind`), evaluated; `names` gets every
    // attribute they change, whatever its value.
    skin::Evaluated States(const Node &n, Directive::Kind kind, const expr::Scope &scope, std::vector<std::wstring> *names) {
        skin::Evaluated out;
        for (const Directive &d : n.directives) {
            if (d.kind != kind || !d.hasValue) continue;
            names->push_back(d.value.name);
            std::wstring v;
            if (Text(d.value, scope, &v)) out.emplace_back(d.value.name, std::move(v));
        }
        return out;
    }

    static void Override(skin::Evaluated &attributes, const skin::Evaluated &with) {
        for (const auto &[name, value] : with) {
            const auto same = std::find_if(attributes.begin(), attributes.end(), [&](const auto &a) { return a.first == name; });
            if (same != attributes.end()) same->second = value;
            else attributes.emplace_back(name, value);
        }
    }

    // What a <button>'s on:press, on:longpress, on:wheel-up and on:wheel-down call, and an element's
    // pointer events (on:pointerdown, -up, -enter, -leave) -- a built-in method (its action), a
    // function of the backend (Service.name) or of the frontend script -- with their arguments as
    // they are now (skin::Call).
    void Calls(const Node &n, const expr::Scope &scope, skin::Button *button) {
        for (const Directive &d : n.directives) {
            if (d.kind != Directive::Kind::On || d.value.kind != Attribute::Kind::Expression || d.value.expression < 0 ||
                (size_t)d.value.expression >= c_.expressions.size())
                continue;
            const expr::Expression &e = c_.expressions[d.value.expression];
            // A built-in method is the lock screen's action it stands for, its arguments as they are
            // now (alc::MethodAction); one that cannot be carried out with them does nothing.
            if (IsMethod(e.callee())) {
                std::wstring *action = (d.value.name == L"press" || d.value.name == L"click") ? &button->action
                                       : d.value.name == L"longpress"    ? &button->longpress
                                       : d.value.name == L"wheel-up"     ? &button->wheelUp
                                       : d.value.name == L"wheel-down"   ? &button->wheelDown
                                       : d.value.name == L"pointerdown"  ? &button->pointerDown
                                       : d.value.name == L"pointerup"    ? &button->pointerUp
                                       : d.value.name == L"pointerenter" ? &button->pointerEnter
                                       : d.value.name == L"pointerleave" ? &button->pointerLeave
                                                                         : nullptr;
                std::vector<Value> args;
                if (action && expr::Arguments(e, scope, &args, &budget_, tracker_) && !MethodAction(e.callee(), args, c_.pages, action))
                    action->clear();
                continue;
            }
            const bool service = e.callee().compare(0, 8, L"Service.") == 0;
            if (!service && !c_.frontend) continue;
            skin::Call *call = (d.value.name == L"press" || d.value.name == L"click") ? &button->callPress
                               : d.value.name == L"longpress"    ? &button->callLongpress
                               : d.value.name == L"wheel-up"     ? &button->callWheelUp
                               : d.value.name == L"wheel-down"   ? &button->callWheelDown
                               : d.value.name == L"pointerdown"  ? &button->callPointerDown
                               : d.value.name == L"pointerup"    ? &button->callPointerUp
                               : d.value.name == L"pointerenter" ? &button->callPointerEnter
                               : d.value.name == L"pointerleave" ? &button->callPointerLeave
                                                                 : nullptr;
            if (!call) continue;
            call->function = service ? e.callee().substr(8) : e.callee();
            call->script = !service;
            if (!expr::Arguments(e, scope, &call->args, &budget_, tracker_)) call->function.clear();
        }
    }

    // A <sound> the walk reaches: it is in the component this time (skin::Sound).
    void Sound(const Node &n, const expr::Scope &scope) {
        if (out_.sounds.size() >= skin::kMaxSounds) return;
        skin::Sound sound;
        sound.key = Key(n);
        for (const Attribute &a : n.attributes) {
            if (a.name == L"src" && a.kind == Attribute::Kind::Literal) {
                sound.asset = a.literal;
            } else if (a.name == L"volume") {
                std::wstring v;
                if (!Text(a, scope, &v)) continue;
                const double volume = std::wcstod(v.c_str(), nullptr);
                if (std::isfinite(volume)) sound.volume = (float)std::clamp(volume, 0.0, 1.0);
            }
        }
        if (IsSoundPath(sound.asset)) out_.sounds.push_back(std::move(sound));
    }

    // A <chart>'s values as the words skin::ParseSeries reads: a list from an expression (its
    // numbers, "-" for anything else, the newest skin::kMaxSeries kept), or words as written.
    void Series(const Node &n, const expr::Scope &scope, skin::Evaluated *attributes) {
        const Attribute *a = n.Find(L"values");
        if (!a) return;
        std::wstring words;
        if (a->kind == Attribute::Kind::Expression) {
            const Value v = Eval(a->expression, scope);
            if (const expr::Table *list = v.table()) {
                const size_t from = list->list.size() > skin::kMaxSeries ? list->list.size() - skin::kMaxSeries : 0;
                for (size_t i = from; i < list->list.size(); ++i) {
                    const Value &item = list->list[i];
                    const bool number = item.type() == Value::Type::Number && std::isfinite(item.number()) && std::fabs(item.number()) <= 1e9;
                    if (!words.empty()) words += L' ';
                    words += number ? expr::ToText(Value::Number(std::round(item.number() * 1e4) / 1e4)) : L"-";
                }
            } else if (!Text(*a, scope, &words)) {
                return;
            }
        } else if (!Text(*a, scope, &words)) {
            return;
        }
        if (!words.empty()) attributes->emplace_back(L"values", std::move(words));
    }

    // A <slider>: a button of its own that sets the value it binds (alc::IsBindable), drawn as a bar
    // filled to that value -- empty while the value is not known. Its hover: and pressed: change its
    // own attributes, easing there and back.
    void Slider(const Node &n, const expr::Scope &scope, skin::Evaluated *attributes, std::vector<skin::Motion> *motions,
                skin::Text *t) {
        t->fraction = 0.0f;
        const Directive *bind = nullptr;
        for (const Directive &d : n.directives)
            if (d.kind == Directive::Kind::Bind && d.value.name == L"value") bind = &d;
        if (!bind || bind->value.expression < 0 || (size_t)bind->value.expression >= c_.expressions.size()) return;
        const Value v = Eval(bind->value.expression, scope);
        if (v.type() == Value::Type::Number && std::isfinite(v.number())) t->fraction = (float)std::clamp(v.number(), 0.0, 1.0);
        if (out_.buttons.size() >= kMaxButtons) return;
        skin::Button button;
        button.key = Key(n);
        for (wchar_t c : c_.expressions[bind->value.expression].source())
            if (c != L' ' && c != L'\t' && c != L'\r' && c != L'\n') button.binds += c;
        // A value AnimeLogon sets, or a variable of the frontend script (alc::ScriptBind).
        const bool variable = std::find(c_.variables.begin(), c_.variables.end(), button.binds) != c_.variables.end();
        if (!IsBindable(button.binds) && !variable) return;
        // What the screen sets for it: system.volume for System.volume (press.h adds .set:N).
        if (!variable) button.binds = BoundAction(button.binds);
        for (const auto &[name, value] : *attributes)
            if (name == L"step" && skin::IsAttributeValue(L"slider", name, value)) button.step = (float)std::wcstod(value.c_str(), nullptr);
        std::vector<std::wstring> changes;
        const skin::Evaluated hover = States(n, Directive::Kind::Hover, scope, &changes);
        const skin::Evaluated press = States(n, Directive::Kind::Pressed, scope, &changes);
        if (Hovered(button.key)) Override(*attributes, hover);
        if (!moment_.pressed.empty() && moment_.pressed == button.key) Override(*attributes, press);
        for (const std::wstring &name : changes)
            if (std::none_of(motions->begin(), motions->end(), [&](const skin::Motion &m) { return m.attribute == name; })) {
                skin::Motion m;
                m.attribute = name;
                m.seconds = kStateSeconds;
                motions->push_back(std::move(m));
            }
        t->button = (int)out_.buttons.size();
        out_.buttons.push_back(std::move(button));
    }

    // --- markup written with HTML elements and CSS -------------------------------------------

    // An element of a panel as the walk found it, evaluated: what selectors see of it, its own
    // declarations, and what it shows, before its style is computed (Compute). Words and line
    // breaks between elements are Mades too.
    struct Made {
        const Node *node = nullptr;
        skin::Box::Kind kind = skin::Box::Kind::Element;
        std::wstring tag, id, words;
        std::vector<std::wstring> classes;
        std::vector<css::Declaration> presentation, own;  // SVG presentation attributes; style="..." and style:
        skin::Evaluated attributes;                       // the rest of its attributes, evaluated
        skin::Live live;
        int button = -1;
        bool pointer = false;  // the element's own pointer events are `button`'s (skin::Box::pointer)
        bool hover = false, active = false, pending = false;
        std::optional<skin::Text> item;
        float fraction = -1.0f;
        bool counts = false;
        double number = 0.0;
        int decimals = 0;
        // Of the ready-made groups it extends: the text effects, the backdrop, whether it has a text style,
        // and its glows (a panel's are the panel's, skin::Panel::glows).
        const Instance::ReadyMade *effects = nullptr, *backdrop = nullptr;
        bool styled = false;
        std::vector<const Instance::ReadyMade *> glows;
        std::vector<Made> children;
    };
    using Extended = std::vector<const Instance::ReadyMade *>;

    // The ready-made groups `n` is drawn with: those its extend names, and those of its extend:id={...} whose
    // condition holds. False when one is a text style that is switched off: the element is then left out.
    bool Extends(const Node &n, const expr::Scope &scope, Extended *out) {
        auto add = [&](const std::wstring &id) {
            const auto it = placements_.presets.find(id);
            if (it == placements_.presets.end()) return true;
            out->push_back(&it->second);
            return !it->second.hidden;
        };
        if (const Attribute *x = n.Find(L"extend"))
            for (size_t i = 0; i < x->literal.size();) {
                while (i < x->literal.size() && iswspace(x->literal[i])) ++i;
                size_t end = i;
                while (end < x->literal.size() && !iswspace(x->literal[end])) ++end;
                if (end > i && !add(x->literal.substr(i, end - i))) return false;
                i = end;
            }
        for (const Directive &d : n.directives) {
            if (d.kind != Directive::Kind::Extend) continue;
            const bool holds = d.value.kind == Attribute::Kind::Literal ? d.value.literal == L"true" : Eval(d.value.expression, scope).truthy();
            if (holds && !add(d.value.name)) return false;
        }
        return true;
    }

    // An element laid out as words of its line unless CSS says otherwise.
    static bool IsInlineTag(const std::wstring &tag) {
        return tag == L"span" || tag == L"b" || tag == L"strong" || tag == L"i" || tag == L"em" || tag == L"s" || tag == L"small";
    }
    static constexpr size_t kMaxBoxes = 2048;  // elements and words of one evaluation

    static bool IsPresentation(const std::wstring &name) {
        static const wchar_t *const kNames[] = {L"fill",           L"stroke",          L"stroke-width",    L"stroke-opacity",
                                                L"fill-opacity",   L"opacity",         L"stroke-dasharray", L"stroke-dashoffset",
                                                L"stroke-linecap", L"stroke-linejoin", L"visibility",      L"color"};
        for (const wchar_t *n : kNames)
            if (name == n) return true;
        return false;
    }

    // A <spectrum> and a <chart> take only attributes of their own, some named as SVG's are (a
    // spectrum's stroke is its line's width, a chart's stroke-width and fill-opacity its line's and its
    // fill's): those are theirs to read, not CSS.
    static bool OwnAttributes(const std::wstring &tag) { return tag == L"spectrum" || tag == L"chart"; }

    // A value put into one declaration holds no ';', '{' or '}': words from the data never become
    // declarations of their own.
    static bool OneValue(const std::wstring &v) { return v.find_first_of(L";{}") == std::wstring::npos; }

    // A style="..." attribute's declarations, its expressions filled in; none when it does not read.
    void Declarations(const Attribute &a, const Node &n, const expr::Scope &scope, std::vector<css::Declaration> *out) {
        std::wstring text;
        std::vector<std::wstring> values;  // what each expression gave, for the pictures from data among them
        if (a.kind == Attribute::Kind::Literal) {
            text = a.literal;
        } else if (a.kind == Attribute::Kind::Expression) {
            if (!Text(a, scope, &text)) return;
            values.push_back(text);
        } else {
            for (size_t i = 0; i < a.texts.size(); ++i) {
                text += a.texts[i];
                if (i >= a.expressions.size()) continue;
                const Value v = Eval(a.expressions[i], scope);
                if (v.nil() || v.table()) return;  // a value missing leaves the whole style as if it were not written
                const std::wstring words = expr::ToText(v);
                if (!OneValue(words)) return;
                text += words;
                values.push_back(words);
            }
        }
        // The pictures from data its expressions gave are known before it is read, so that its url()
        // may name them.
        for (const std::wstring &words : values) Given(words);
        std::vector<css::Declaration> read;
        css::Error error;
        if (css::ParseDeclarations(text, n.line, &read, &error, &given_)) out->insert(out->end(), read.begin(), read.end());
    }

    // The element `n`, which extends `extended`, evaluated into `out`, and all it holds.
    void Element(const Node &n, const expr::Scope &scope, const Extended &extended, bool panel, Made *out) {
        out->node = &n;
        out->tag = n.name;
        for (wchar_t &c : out->tag) c = (wchar_t)towlower(c);
        // What the ready-made groups give it is below anything the sheet or its own style say.
        bool boxed = false;
        for (const Instance::ReadyMade *made : extended) {
            out->presentation.insert(out->presentation.end(), made->css.begin(), made->css.end());
            boxed = boxed || made->cutsShort || ((made->preset == Preset::Backdrop || made->preset == Preset::Glow) && !panel);
            if (made->preset == Preset::TextStyle) out->styled = true;
            else if (made->preset == Preset::TextEffects) out->effects = made;
            else if (made->preset == Preset::Backdrop) out->backdrop = made;
            else if (made->preset == Preset::Glow && !panel && out->glows.size() < skin::kMaxGlows) out->glows.push_back(made);
        }
        if (boxed && IsInlineTag(out->tag)) out->presentation.push_back({L"display", L"inline-block", n.line, false});
        if (out->backdrop && !panel) out->presentation.push_back({L"position", L"relative", n.line, false});
        std::vector<skin::Motion> motions;
        for (const Attribute &a : n.attributes) {
            if (a.name == L"class") {
                std::wstring v;
                if (!Text(a, scope, &v)) continue;
                for (size_t i = 0; i < v.size();) {
                    while (i < v.size() && iswspace(v[i])) ++i;
                    size_t end = i;
                    while (end < v.size() && !iswspace(v[end])) ++end;
                    if (end > i) out->classes.push_back(v.substr(i, end - i));
                    i = end;
                }
            } else if (a.name == L"id") {
                out->id = a.literal;
            } else if (a.name == L"style") {
                Declarations(a, n, scope, &out->own);
            } else if ((IsPresentation(a.name) && !OwnAttributes(out->tag)) || (out->tag == L"svg" && (a.name == L"width" || a.name == L"height"))) {
                std::wstring v;
                if (!Text(a, scope, &v) || !OneValue(v)) continue;
                // An SVG's width and height are pixels, as written in its attributes.
                if (a.name == L"width" || a.name == L"height") v += L"px";
                out->presentation.push_back(css::Declaration{a.name, v, n.line, false});
            } else {
                std::wstring v;
                if (Text(a, scope, &v)) out->attributes.emplace_back(a.name, std::move(v));
                if (a.kind == Attribute::Kind::Expression && a.expression >= 0 && (size_t)a.expression < c_.expressions.size())
                    if (const auto m = MotionOf(c_.expressions[a.expression].motion(), a.name)) motions.push_back(*m);
            }
        }
        for (const Directive &d : n.directives) {
            if (d.kind == Directive::Kind::Class) {
                if (d.value.kind == Attribute::Kind::Literal ? d.value.literal == L"true" : Eval(d.value.expression, scope).truthy())
                    out->classes.push_back(d.value.name);
            } else if (d.kind == Directive::Kind::Style) {
                std::wstring v;
                std::vector<std::wstring> values;
                if (Text(d.value, scope, &v, &values) && OneValue(v)) {
                    for (const std::wstring &words : values) Given(words);
                    out->own.push_back(css::Declaration{d.value.name, v, n.line, false});
                }
            }
        }
        Live(n, scope, motions, &out->live);

        // What it shows and what it does.
        if (out->tag == L"img" || out->tag == L"spectrum" || out->tag == L"chart") {
            skin::Evaluated attributes = out->attributes;
            if (out->tag == L"chart") Series(n, scope, &attributes);
            skin::Text t;
            skin::ReadText(out->tag == L"img" ? L"image" : out->tag, attributes, &t);
            t.literal = true;
            if (out->tag == L"img")
                for (const auto &[name, value] : attributes)
                    if (std::wstring which; name == L"src" && IsDataPicture(value, &which)) {
                        // Which picture it shows is read from the data, whatever its src was made of.
                        if (tracker_) tracker_->Picture(which);
                        const data::Picture *p = PictureFor(value, moment_);
                        t.value = p ? value : L"";
                        if (p) out_.pictures[value] = *p;
                    }
            out->item = std::move(t);
        }
        // An element other than a <button> with pointer events of its own: one of the screen's
        // buttons (Resolved::buttons) that is its box alone, pressed only when it has
        // on:pointerdown or on:pointerup. The markup never puts one inside a <button>.
        bool presses = false;
        if (out->tag != L"button" && PointerEvents(n, &presses) && buttons_.empty() && out_.buttons.size() < kMaxButtons) {
            skin::Button made;
            made.key = Key(n);
            made.presses = presses;
            Calls(n, scope, &made);
            out->button = (int)out_.buttons.size();
            out->pointer = true;
            out->hover = Hovered(made.key);
            out->active = !moment_.pressed.empty() && moment_.pressed == made.key;
            out_.buttons.push_back(std::move(made));
        }
        bool button = false;
        if (out->tag == L"button" && buttons_.empty()) {
            ButtonScope b;
            if (out_.buttons.size() < kMaxButtons) {
                skin::Button made;
                made.key = Key(n);
                if (const Attribute *s = n.Find(L"sound"); s && s->kind == Attribute::Kind::Literal) made.sound = s->literal;
                Calls(n, scope, &made);
                b.index = (int)out_.buttons.size();
                b.hovered = Hovered(made.key);
                b.pressed = !moment_.pressed.empty() && moment_.pressed == made.key;
                b.pending = std::find(moment_.pending.begin(), moment_.pending.end(), made.key) != moment_.pending.end();
                out_.buttons.push_back(std::move(made));
            }
            buttons_.push_back(std::move(b));
            button = true;
        }
        if (out->tag == L"input") {
            skin::Evaluated attributes = out->attributes;
            std::vector<skin::Motion> none;
            skin::Text t;
            Slider(n, scope, &attributes, &none, &t);
            out->fraction = t.fraction;
            out->button = t.button;
            if (out->button >= 0) {
                const std::wstring &key = out_.buttons[out->button].key;
                out->hover = Hovered(key);
                out->active = !moment_.pressed.empty() && moment_.pressed == key;
            }
        }
        if (!buttons_.empty()) {
            const ButtonScope &b = buttons_.back();
            out->hover = out->hover || b.hovered;
            out->active = out->active || b.pressed;
            out->pending = b.pending;
            if (out->button < 0) out->button = b.index;
        }

        Walk(n.children, scope, [&](const Node &child, const expr::Scope &s) {
            if (++boxes_ > kMaxBoxes) return;
            if (child.kind == Node::Kind::Text) {
                Made words;
                words.kind = skin::Box::Kind::Text;
                for (size_t i = 0; i < child.texts.size() && words.words.size() < kMaxWords; ++i) {
                    words.words += child.texts[i];
                    if (i < child.expressions.size()) words.words += expr::ToText(Eval(child.expressions[i], s));
                }
                // All the words of one evaluation are laid out with each drawing: past kMaxAllWords
                // characters the rest are left out.
                words.words.resize(std::min(words.words.size(), kMaxAllWords - std::min(words_, kMaxAllWords)));
                words_ += words.words.size();
                // Words that are one number in tween() or spring() count their way to each new value.
                if (child.expressions.size() == 1 && child.texts.size() == 2 && child.texts[0].empty() && child.texts[1].empty()) {
                    const int index = child.expressions[0];
                    if (index >= 0 && (size_t)index < c_.expressions.size())
                        if (const auto m = MotionOf(c_.expressions[index].motion(), L"#")) {
                            const Value v = Eval(index, s);
                            if (v.type() == Value::Type::Number && std::isfinite(v.number()) && std::fabs(v.number()) <= 1e12) {
                                words.counts = true;
                                words.number = v.number();
                                const size_t dot = words.words.find(L'.');
                                words.decimals = dot == std::wstring::npos ? 0 : (int)std::min<size_t>(6, words.words.size() - dot - 1);
                                out->live.motions.push_back(*m);
                            }
                        }
                }
                out->children.push_back(std::move(words));
                return;
            }
            if (child.kind != Node::Kind::Element) return;
            if (child.name == L"sound") return Sound(child, s);
            if (child.name == L"br") {
                Made br;
                br.kind = skin::Box::Kind::Break;
                out->children.push_back(std::move(br));
                return;
            }
            Extended extended;
            if (!Extends(child, s, &extended)) return;
            Made made;
            Element(child, s, extended, false, &made);
            out->children.push_back(std::move(made));
        });
        if (button) buttons_.pop_back();
    }

    // :hover and :active hold for a pressable element, what it holds and what holds it.
    static void MarkStates(Made &m) {
        for (Made &c : m.children) {
            MarkStates(c);
            m.hover = m.hover || c.hover;
            m.active = m.active || c.active;
        }
    }

    // The animations `style` names (animation-name) whose @keyframes the sheet has, each keyframe's
    // declarations applied to the element's own style.
    void Animations(const css::Style &style, const css::Style *parent, skin::Box *out) {
        for (const css::Animation &a : style.Animations()) {
            const css::Keyframes *k = c_.sheet.FindKeyframes(a.name);
            if (!k || out->animations.size() >= 8) continue;
            skin::BoxAnimation made;
            made.animation = a;
            for (const css::Keyframe &frame : k->frames)
                for (float offset : frame.offsets) {
                    // Each keyframe made, and each declaration applied to it, takes its steps
                    // (css::StyleBudget); past them the animation has the keyframes made so far.
                    if (!style_.Take(css::kKeyframeSteps)) break;
                    skin::BoxKeyframe f;
                    f.offset = offset;
                    f.timing = frame.timing.value_or(a.timing);
                    f.style = style;
                    for (const css::Declaration &d : frame.declarations) {
                        if (!style_.Take(css::kDeclarationSteps)) break;
                        if (css::Apply(&f.style, d, parent ? *parent : css::InitialStyle(), nullptr, &given_) &&
                            std::find(made.properties.begin(), made.properties.end(), d.property) == made.properties.end())
                            made.properties.push_back(d.property);
                    }
                    made.frames.push_back(std::move(f));
                }
            std::stable_sort(made.frames.begin(), made.frames.end(), [](const skin::BoxKeyframe &x, const skin::BoxKeyframe &y) { return x.offset < y.offset; });
            // A keyframe the sheet leaves out at either end is the element's own style.
            if (made.frames.empty() || made.frames.front().offset > 0.0f) made.frames.insert(made.frames.begin(), skin::BoxKeyframe{0.0f, a.timing, style});
            if (made.frames.back().offset < 1.0f) made.frames.push_back(skin::BoxKeyframe{1.0f, a.timing, style});
            out->animations.push_back(std::move(made));
        }
    }

    css::Element ElementOf(const Made &m, const css::Element *parent, size_t index, size_t count) const {
        css::Element e;
        e.tag = m.tag;
        e.id = m.id;
        e.classes = m.classes;
        e.parent = parent;
        e.index = index;
        e.count = count;
        e.hover = m.hover;
        e.active = m.active;
        if (m.pending) e.states.push_back(L"pending");
        return e;
    }

    // An SVG's drawing, from what the <svg> holds: its shapes, styled as CSS styles any element
    // (fill and stroke inherited down from the <svg>), and the gradients of its <defs>.
    void Drawing(const Made &svg, const css::Element &element, const css::Style &style, skin::Svg *out) {
        for (const auto &[name, value] : svg.attributes)
            if (name == L"viewBox") {
                std::vector<float> v;
                if (skin::ParseNumbers(value, &v, 4) && v.size() == 4 && v[2] > 0 && v[3] > 0) std::copy(v.begin(), v.end(), out->viewBox);
            }
        auto number = [](const skin::Evaluated &attributes, const wchar_t *name, float fallback, float whole = 0.0f) {
            for (const auto &[n, v] : attributes) {
                if (n != name) continue;
                const bool percent = !v.empty() && v.back() == L'%';
                wchar_t *end = nullptr;
                const double d = std::wcstod(v.c_str(), &end);
                if (end == v.c_str() || !std::isfinite(d)) return fallback;
                return percent ? (float)(d / 100.0 * (whole ? whole : 1.0)) : (float)d;
            }
            return fallback;
        };
        std::function<void(const std::vector<Made> &, const css::Element &, const css::Style &, std::vector<skin::SvgShape> *)> shapes =
            [&](const std::vector<Made> &made, const css::Element &parent, const css::Style &inherited, std::vector<skin::SvgShape> *into) {
                size_t count = 0, index = 0;
                for (const Made &m : made) count += m.kind == skin::Box::Kind::Element;
                for (const Made &m : made) {
                    if (m.kind != skin::Box::Kind::Element) continue;
                    const css::Element e = ElementOf(m, &parent, ++index, count);
                    if (m.tag == L"defs") {
                        for (const Made &g : m.children) {
                            if (g.kind != skin::Box::Kind::Element || (g.tag != L"lineargradient" && g.tag != L"radialgradient")) continue;
                            skin::SvgGradient gradient;
                            gradient.radial = g.tag == L"radialgradient";
                            gradient.id = g.id;
                            for (const auto &[n, v] : g.attributes)
                                if (n == L"gradientUnits") gradient.userSpace = v == L"userSpaceOnUse";
                            gradient.x1 = number(g.attributes, L"x1", 0), gradient.y1 = number(g.attributes, L"y1", 0);
                            gradient.x2 = number(g.attributes, L"x2", 1), gradient.y2 = number(g.attributes, L"y2", 0);
                            gradient.cx = number(g.attributes, L"cx", 0.5f), gradient.cy = number(g.attributes, L"cy", 0.5f);
                            gradient.r = number(g.attributes, L"r", 0.5f);
                            gradient.fx = number(g.attributes, L"fx", gradient.cx), gradient.fy = number(g.attributes, L"fy", gradient.cy);
                            for (const Made &stop : g.children) {
                                if (stop.kind != skin::Box::Kind::Element || stop.tag != L"stop") continue;
                                css::Color color = css::Color::Rgba(0, 0, 0);
                                float opacity = 1.0f;
                                for (const auto &[n, v] : stop.attributes) {
                                    if (n == L"stop-color") {
                                        css::Style probe = css::InitialStyle();
                                        if (css::Apply(&probe, css::Declaration{L"color", v, 0, false}, style)) color = probe.color;
                                    } else if (n == L"stop-opacity") {
                                        css::Style probe = css::InitialStyle();
                                        if (css::Apply(&probe, css::Declaration{L"opacity", v, 0, false}, style)) opacity = probe.opacity;
                                    }
                                }
                                color.a *= opacity;
                                if (gradient.stops.size() < 16) gradient.stops.emplace_back(std::clamp(number(stop.attributes, L"offset", 0.0f), 0.0f, 1.0f), color);
                            }
                            if (!gradient.id.empty()) out->gradients.push_back(std::move(gradient));
                        }
                        continue;
                    }
                    skin::SvgShape s;
                    css::Sources sources{&c_.sheet, m.presentation, m.own, &style_, &given_};
                    s.style = css::Compute(e, css::Pseudo::None, sources, &inherited, false, 0);
                    for (const auto &[n, v] : m.attributes) {
                        if (n == L"transform") skin::ParseSvgTransform(v, s.transform);
                        else if (n == L"d") s.d = v;
                        else if (n == L"points") skin::ParseNumbers(v, &s.points);
                    }
                    s.pathLength = number(m.attributes, L"pathLength", 0.0f);
                    using K = skin::SvgShape::Kind;
                    if (m.tag == L"g") s.kind = K::Group;
                    else if (m.tag == L"path") s.kind = K::Path;
                    else if (m.tag == L"circle") s.kind = K::Circle, s.a[0] = number(m.attributes, L"cx", 0), s.a[1] = number(m.attributes, L"cy", 0), s.a[2] = number(m.attributes, L"r", 0);
                    else if (m.tag == L"ellipse") s.kind = K::Ellipse, s.a[0] = number(m.attributes, L"cx", 0), s.a[1] = number(m.attributes, L"cy", 0), s.a[2] = number(m.attributes, L"rx", 0), s.a[3] = number(m.attributes, L"ry", 0);
                    else if (m.tag == L"rect") {
                        s.kind = K::Rect;
                        s.a[0] = number(m.attributes, L"x", 0), s.a[1] = number(m.attributes, L"y", 0);
                        s.a[2] = number(m.attributes, L"width", 0), s.a[3] = number(m.attributes, L"height", 0);
                        s.a[4] = number(m.attributes, L"rx", -1), s.a[5] = number(m.attributes, L"ry", -1);
                        if (s.a[4] < 0) s.a[4] = std::max(s.a[5], 0.0f);
                        if (s.a[5] < 0) s.a[5] = s.a[4];
                    } else if (m.tag == L"line") s.kind = K::Line, s.a[0] = number(m.attributes, L"x1", 0), s.a[1] = number(m.attributes, L"y1", 0), s.a[2] = number(m.attributes, L"x2", 0), s.a[3] = number(m.attributes, L"y2", 0);
                    else if (m.tag == L"polyline") s.kind = K::Polyline;
                    else if (m.tag == L"polygon") s.kind = K::Polygon;
                    else continue;
                    if (s.kind == K::Group) shapes(m.children, e, s.style, &s.children);
                    if (s.style.display != css::Display::None) into->push_back(std::move(s));
                }
            };
        shapes(svg.children, element, style, &out->shapes);
    }

    // Whether words are written straight in `m`, or in inline elements of it that have no text style.
    static bool HoldsWords(const Made &m) {
        return std::any_of(m.children.begin(), m.children.end(), [](const Made &c) {
            if (c.kind == skin::Box::Kind::Text) return std::any_of(c.words.begin(), c.words.end(), [](wchar_t w) { return !iswspace(w); });
            return c.kind == skin::Box::Kind::Element && IsInlineTag(c.tag) && !c.styled && HoldsWords(c);
        });
    }

    // A box of a ready-made backdrop, for the element whose boxes are `out`.
    void Backdrop(const skin::Box &part, const std::wstring &key, const BackdropBoxes &made, skin::Box *out) {
        skin::Box box = part;
        box.live.key = key + box.tag;
        box.style.visibility = out->style.visibility;
        if (made.itself) {
            std::copy(&out->style.radius[0][0], &out->style.radius[0][0] + 8, &box.style.radius[0][0]);
            box.style.backgroundClip = out->style.backgroundClip;
            for (int side = 0; side < 4; ++side)
                if (made.bordered && box.style.borderStyle[side] != css::BorderStyle::None && out->style.borderStyle[side] != css::BorderStyle::None)
                    box.style.borderWidth[side] = out->style.borderWidth[side];
        }
        if (made.pictured && !box.children.empty()) {
            // The picture chosen, while the screen has it; the sample in the library where none is.
            skin::Box &image = box.children.front();
            const std::wstring value = !made.picture.empty() ? made.picture : moment_.samples ? std::wstring(kSamplePicture) : L"";
            if (const data::Picture *p = value.empty() ? nullptr : PictureFor(value, moment_)) {
                image.live.key = box.live.key + L"/img";
                image.style.visibility = box.style.visibility;
                image.item->value = value;
                out_.pictures[value] = *p;
            } else {
                box.children.clear();
            }
        }
        out->children.push_back(std::move(box));
    }

    // The style of `m` and all it holds, computed down the tree, into `out`.
    // `previous` is the element before it among its parent's (for the sibling combinators), and stays
    // where it is while this one is computed; `self`, if given, gets what this one matches as.
    void Compute(const Made &m, const css::Element *parent, const css::Style *parentStyle, size_t index, size_t count, bool top, int column,
                 skin::Box *out, const css::Element *previous = nullptr, css::Element *self = nullptr) {
        css::Element e = ElementOf(m, parent, index, count);
        e.previous = previous;
        if (self) *self = e;
        css::Sources sources{&c_.sheet, m.presentation, m.own, &style_, &given_};
        // A gradient for the words is one text's or all the words': a text is an element with a text style, or
        // without one around them, the element that holds the words. The first has its colour from the text
        // style, and one its CSS gives is an exception to it; the second has no other.
        const Inking outer = inking_;
        if (m.effects) inking_ = {m.effects->letters ? m.effects : nullptr, false};
        const bool text = inking_.effects && (m.styled || (!inking_.inText && HoldsWords(m)));
        if (text) inking_.inText = true, sources.ink = m.styled ? css::Sources::Ink::Unless : css::Sources::Ink::Over;
        if (inking_.effects && (inking_.effects->across ? inking_.effects == m.effects : text)) out->letters = inking_.effects->letters;
        out->kind = skin::Box::Kind::Element;
        out->tag = m.tag;
        out->style = css::Compute(e, css::Pseudo::None, sources, parentStyle, top, column);
        sources.ink = css::Sources::Ink::None;  // ::before and ::after take what it has
        out->item = m.item;
        out->fraction = m.fraction;
        out->live = m.live;
        out->button = m.button;
        out->pointer = m.pointer;
        for (const Instance::ReadyMade *g : m.glows) {
            skin::Glow glow;
            skin::ReadGlow(g->attributes, &glow);
            if (glow.strength > 0.0f) out->glows.push_back(glow);
        }
        Animations(out->style, parentStyle, out);
        if (m.tag == L"svg") {
            auto svg = std::make_shared<skin::Svg>();
            Drawing(m, e, out->style, svg.get());
            out->svg = std::move(svg);
            inking_ = outer;
            return;
        }
        // A backdrop's boxes are nothing the sheet's selectors see. A panel's own (BackdropBoxes::panels) is none.
        const BackdropBoxes *backdrop = m.backdrop ? m.backdrop->backdrop.get() : nullptr;
        if (top && backdrop && backdrop->panels) backdrop = nullptr;
        if (backdrop)
            for (const skin::Box &part : backdrop->behind) Backdrop(part, m.live.key, *backdrop, out);
        // ::before and ::after are boxes of their own words, first and last in the element.
        auto pseudo = [&](css::Pseudo which) {
            if (!pseudos_) return;
            const css::Style s = css::Compute(e, which, sources, &out->style, false, column);
            if (!s.hasContent || s.display == css::Display::None) return;
            skin::Box box;
            box.tag = which == css::Pseudo::Before ? L"::before" : L"::after";
            box.style = s;
            box.live.key = m.live.key + box.tag;
            skin::Box words;
            words.kind = skin::Box::Kind::Text;
            words.style = s;
            words.text = s.content.substr(0, kMaxAllWords - std::min(words_, kMaxAllWords));  // as the markup's words
            words_ += words.text.size();
            box.children.push_back(std::move(words));
            out->children.push_back(std::move(box));
        };
        pseudo(css::Pseudo::Before);
        size_t elements = 0, k = 0;
        for (const Made &c : m.children) elements += c.kind == skin::Box::Kind::Element;
        // Each element child as selectors see it, kept for those after it (+ and ~).
        std::deque<css::Element> siblings;
        for (const Made &c : m.children) {
            skin::Box child;
            if (c.kind == skin::Box::Kind::Element) {
                const css::Element *before = siblings.empty() ? nullptr : &siblings.back();
                siblings.emplace_back();
                Compute(c, &e, &out->style, ++k, elements, false, column, &child, before, &siblings.back());
                if (child.style.display == css::Display::None) continue;
            } else {
                child.kind = c.kind;
                child.style = out->style;
                child.text = c.words;
                child.counts = c.counts;
                child.number = c.number;
                child.decimals = c.decimals;
            }
            out->children.push_back(std::move(child));
        }
        pseudo(css::Pseudo::After);
        if (backdrop)
            for (const skin::Box &part : backdrop->sheen) Backdrop(part, m.live.key, *backdrop, out);
        inking_ = outer;
    }

    // A top-level <div> of markup written with HTML elements: a panel, its boxes and all they hold.
    void BoxPanel(const Node &n, const expr::Scope &scope) {
        if (out_.panels.size() >= kMaxPanels) return;
        Extended extend;
        if (!Extends(n, scope, &extend)) return;
        skin::Panel panel;
        static const wchar_t *const kPlacing[] = {L"anchor", L"size",  L"margin",      L"offset-x",      L"offset-y",
                                                  L"rotate", L"rotate-x", L"rotate-y", L"perspective", L"plane",
                                                  L"reflection-plane", L"delay", L"pin", L"enter",
                                                  L"enter-delay", L"enter-duration"};
        skin::Evaluated attributes;
        for (const Attribute &a : n.attributes) {
            if (std::none_of(std::begin(kPlacing), std::end(kPlacing), [&](const wchar_t *p) { return a.name == p; })) continue;
            std::wstring v;
            if (Text(a, scope, &v)) attributes.emplace_back(a.name, std::move(v));
        }
        for (const Instance::ReadyMade *made : extend)
            if (made->preset == Preset::Animation)
                for (const auto &[name, value] : made->attributes) Override(attributes, {{name, value}});
        // Where the person put it and how large they made it win over what the markup says; a
        // panel they may resize freely takes the width and height they gave it.
        float width = 0.0f, height = 0.0f;
        if (const Attribute *r = n.Find(L"resize"); r && r->kind == Attribute::Kind::Literal && r->literal == L"free")
            for (const Attribute &a : n.attributes) {
                std::wstring v;
                if ((a.name == L"width" || a.name == L"height") && Text(a, scope, &v)) {
                    attributes.emplace_back(a.name, v);
                    (a.name == L"width" ? width : height) = std::max(0.0f, (float)std::wcstod(v.c_str(), nullptr));
                }
            }
        // As large as the markup makes it, before that.
        skin::Panel own;
        skin::ReadPanel(attributes, &own);
        const float ownWidth = width;
        if (const auto at = placements_.index.find(&n); at != placements_.index.end()) {
            const size_t place = at->second;
            panel.part = (int)place + 1;
            const std::wstring pk = L"p" + std::to_wstring(place + 1) + L".";
            if (authored_)
                for (const auto &[name, value] : attributes)
                    if (IsPlacement(c_, pk + name)) authored_->emplace(pk + name, value);
            if (place < placements_.values.size())
                for (const auto &[name, value] : placements_.values[place]) {
                    if (name == L"width") width = (float)std::wcstod(value.c_str(), nullptr);
                    else if (name == L"height") height = (float)std::wcstod(value.c_str(), nullptr);
                    else Override(attributes, {{name, value}});
                }
        }
        skin::ReadPanel(attributes, &panel);
        if (own.size > 0.0f) panel.grown = panel.size / own.size;
        if (ownWidth > 0.0f && width > 0.0f) panel.grown *= width / ownWidth;
        panel.grown = std::max(1.0f, panel.grown);
        Frame inside(&scope);
        expr::Table box;
        Put(box, L"width", Value::Number(width));
        Put(box, L"height", Value::Number(height));
        Put(box, L"tilted", Value::Boolean(panel.Tilted()));
        inside.Set(L"Panel", TableOf(std::move(box)));
        inside.Set(L"Pointer", PointerHere());

        Made root;
        Element(n, inside, extend, true, &root);
        MarkStates(root);
        auto top = std::make_shared<skin::Box>();
        Compute(root, nullptr, nullptr, 1, 1, true, panel.anchor % 3, top.get());
        if (width > 0.0f) top->style.width = css::Length::Rem(width);
        if (height > 0.0f) top->style.height = css::Length::Rem(height);
        // The top-level <div>'s mix-blend-mode lays the whole panel over the wallpaper.
        panel.blend = static_cast<skin::Blend>(top->style.blend);
        panel.root = std::move(top);
        for (const Instance::ReadyMade *made : extend) {
            if (made->preset == Preset::Shadow && panel.shadows.size() < skin::kMaxShadows) {
                skin::Shadow shadow;
                skin::ReadShadow(made->attributes, &shadow);
                panel.shadows.push_back(shadow);
            } else if (made->preset == Preset::Backdrop && made->backdrop && made->backdrop->panels) {
                skin::ReadBackdrop(made->attributes, &panel);
            } else if (made->preset == Preset::Glow && panel.glows.size() < skin::kMaxGlows) {
                skin::Glow glow;
                skin::ReadGlow(made->attributes, &glow);
                if (glow.strength > 0.0f) panel.glows.push_back(glow);
            } else if (made->preset == Preset::Reflection) {
                skin::Reflection r;
                for (const auto &[name, value] : made->attributes) skin::SetReflection(&r, name, value);
                r.lie = panel.reflection.lie;  // the panel's own, not its group's
                panel.reflection = r;
            }
        }
        panel.live = root.live;
        panel.live.motions.clear();
        out_.panels.push_back(std::move(panel));
    }

    // A <button> the walk is in: its place in out_.buttons (-1 past kMaxButtons), whether it is
    // hovered or held down, what its hover: and pressed: give the elements it holds, and every
    // attribute they change.
    struct ButtonScope {
        int index = -1;
        bool hovered = false, pressed = false, pending = false;
        skin::Evaluated hover, press, wait;
        std::vector<std::wstring> changes;
    };
    // How long an attribute a state changes takes to ease there and back.
    static constexpr float kStateSeconds = 0.15f;

    const Component &c_;
    const std::map<const Node *, int> &ids_;
    const Instance::Placements &placements_;
    const Moment &moment_;
    std::map<std::wstring, std::wstring> *authored_;
    Tracker *tracker_;
    std::vector<ButtonScope> buttons_;
    // Where Compute is: in what the text effects with a gradient that apply there (null for none), and in a
    // text of theirs.
    struct Inking {
        const Instance::ReadyMade *effects = nullptr;
        bool inText = false;
    };
    Inking inking_;
    // For each block the walk is in that tells its elements apart, what it adds to their keys: an
    // {#each}'s time round ("/1" for the first), a {#key}'s value ("#" and its hash).
    std::vector<std::wstring> rounds_;
    size_t boxes_ = 0;            // elements and words made, against kMaxBoxes
    size_t words_ = 0;            // characters of words made, against kMaxAllWords
    bool pseudos_ = false;        // the sheet has ::before or ::after rules
    expr::Budget budget_;
    css::StyleBudget style_;  // what styling the elements may take (css::StyleBudget)
    // The pictures from data the expressions of styles gave (Given): what a url() may name besides
    // the assets (css::Sources::pictures).
    std::set<std::wstring> given_;
    skin::Resolved out_;
};

}  // namespace

// What the markup reads, from the paths of its expressions.
Reads ReadsOf(const Component &c) {
    Reads r;
    auto starts = [](const std::wstring &path, const wchar_t *prefix) {
        const size_t n = wcslen(prefix);
        return path.compare(0, n, prefix) == 0 && (path.size() == n || path[n] == L'.');
    };
    for (const expr::Expression &e : c.expressions)
        for (const std::wstring &path : e.paths()) {
            if (path == L"Time" || starts(path, L"Time.second") || starts(path, L"Time.format")) r.seconds = true;
            if (starts(path, L"Battery") || starts(path, L"Power")) r.battery = true;
            if (starts(path, L"Media")) {
                r.media = true;
                if (path == L"Media" || starts(path, L"Media.position") || starts(path, L"Media.progress") ||
                    starts(path, L"Media.positionText"))
                    r.playback = true;
                if (path == L"Media" || starts(path, L"Media.cover")) r.cover = true;
            }
            if (starts(path, L"User")) r.picture = true;
            if (starts(path, L"Session")) r.session = true;
            if (path == L"System") r.system = r.machine = r.restart = r.uptime = true;
            for (const wchar_t *name : kSystemFields)
                if (starts(path, (L"System." + std::wstring(name)).c_str())) r.system = true;
            for (const wchar_t *name : kMachineFields)
                if (starts(path, (L"System." + std::wstring(name)).c_str())) r.machine = true;
            if (starts(path, L"System.restart")) r.restart = true;
            if (starts(path, L"System.uptime")) r.uptime = true;
            if (starts(path, L"Network")) r.network = true;
            if (starts(path, L"Keyboard")) r.keyboard = true;
            if (starts(path, L"Store") || starts(path, L"Feed") || starts(path, L"Fetch") || starts(path, L"Secret") ||
                FindSource(c, path.substr(0, path.find(L'.'))))
                r.store = true;
            if (starts(path, L"Service")) r.service = true;
            if (starts(path, L"Notifications")) r.notifications = true;
            if (starts(path, L"Calendar")) r.calendar = true;
            if (starts(path, L"Focus")) r.focus = true;
            if (starts(path, L"Pointer")) r.pointer = true;
        }
    std::function<void(const std::vector<Node> &)> scan = [&](const std::vector<Node> &nodes) {
        for (const Node &n : nodes) {
            if (n.kind == Node::Kind::Element && n.name == L"spectrum") r.audio = true;
            if (n.kind == Node::Kind::Element && (n.name == L"slider" || n.name == L"input"))
                for (const Directive &d : n.directives)
                    if (d.kind == Directive::Kind::Bind && d.value.expression >= 0 && (size_t)d.value.expression < c.expressions.size()) {
                        const auto &paths = c.expressions[d.value.expression].paths();
                        auto binds = [&](const wchar_t *path) { return std::find(paths.begin(), paths.end(), path) != paths.end(); };
                        if (binds(L"Media.progress")) r.controlsMedia = true;
                        if (binds(L"System.volume") || binds(L"System.brightness")) r.system = true;
                    }
            // A button's handlers, and any element's pointer events.
            if (n.kind == Node::Kind::Element) {
                for (const Directive &d : n.directives) {
                    if (d.kind != Directive::Kind::On || d.value.expression < 0 || (size_t)d.value.expression >= c.expressions.size()) continue;
                    const std::wstring &callee = c.expressions[d.value.expression].callee();
                    // A button that calls the backend shows its pending: while the call is out.
                    if (callee.compare(0, 8, L"Service.") == 0) r.service = true;
                    if (callee.compare(0, 7, L"System.") == 0) r.system = true;
                    if (callee.compare(0, 6, L"Media.") == 0) r.controlsMedia = true;
                }
            }
            scan(n.children);
            for (const auto &b : n.branches) scan(b);
            scan(n.otherwise);
        }
    };
    scan(c.markup);
    for (const KeyTake &k : c.keys) {
        if (ParseSystemAction(k.action, nullptr)) r.system = true;
        if (ParseMediaAction(k.action, nullptr)) r.controlsMedia = true;
    }
    // What <permissions> declares: the frontend script may act on the machine or on what plays, and
    // the signed-in person's own data is read only where it is declared (and gathered only then).
    const Permissions &p = c.permissions;
    if (p.volume || p.brightness) r.system = true;
    for (const std::wstring &word : p.media)
        if (word != L"read" && word != L"cover") r.controlsMedia = true;
    r.media = r.media && (p.Media(L"read") || p.Media(L"cover"));
    if (p.Media(L"read")) r.media = true;
    r.cover = p.Media(L"cover");
    r.picture = p.picture;
    r.notifications = p.notifications;
    r.calendar = p.calendar;
    r.focus = p.focus;
    r.script = !c.variables.empty();
    if (r.controlsMedia) r.media = true;
    return r;
}

expr::Value DataOf(const Moment &m, const std::vector<std::wstring> &parts) {
    expr::Table t;
    for (const std::wstring &part : parts) {
        if (part == L"Battery") t.fields[part] = BatteryTable(m);
        else if (part == L"Power") t.fields[part] = PowerTable(m);
        else if (part == L"Media") t.fields[part] = MediaTable(m);
        else if (part == L"System") t.fields[part] = SystemTable(m);
        else if (part == L"Network") t.fields[part] = NetworkTable(m);
        else if (part == L"Keyboard") t.fields[part] = KeyboardTable(m);
        else if (part == L"Wallpaper") t.fields[part] = WallpaperTable(m);
        else if (part == L"User") t.fields[part] = UserTable(m);
    }
    return TableOf(std::move(t));
}

namespace {

class Folder : public Images {
public:
    explicit Folder(std::wstring dir) : dir_(std::move(dir)) {}

    bool Load(const std::wstring &asset, int *width, int *height, std::vector<uint8_t> *bgra) const override {
        return Read(ImageFile(dir_, asset), width, height, bgra);
    }

    std::vector<int> Delays(const std::wstring &asset) const override {
        const std::wstring path = DelaysFile(dir_, asset);
        std::vector<uint8_t> bytes;
        std::vector<int> delays;
        std::wstring why;
        if (path.empty() || GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES || !secure::IsTrusted(path, &why) ||
            !secure::ReadFileBytes(path, &bytes, kMaxDelaysBytes) ||
            !ParseDelays(std::string_view((const char *)bytes.data(), bytes.size()), &delays))
            return {};
        return delays;
    }

    std::vector<Segment> Segments(const std::wstring &asset) const override {
        const std::wstring path = SegmentsFile(dir_, asset);
        std::vector<uint8_t> bytes;
        std::vector<Segment> segments;
        std::wstring why;
        // Parts only of the frames there are; the frames' count is read again for it.
        const size_t frames = Delays(asset).size();
        if (path.empty() || frames < 2 || GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES ||
            !secure::IsTrusted(path, &why) || !secure::ReadFileBytes(path, &bytes, kMaxSegmentsBytes) ||
            !ParseSegments(std::string_view((const char *)bytes.data(), bytes.size()), frames, &segments))
            return {};
        return segments;
    }

    bool LoadFrame(const std::wstring &asset, size_t index, int *width, int *height, std::vector<uint8_t> *bgra) const override {
        return Read(FrameFile(dir_, asset, index), width, height, bgra);
    }

    std::wstring SoundPath(const std::wstring &asset) const override { return SoundFile(dir_, asset); }

private:
    // A canonical bitmap of a component's image in its folder, administrators' alone.
    static bool Read(const std::wstring &path, int *width, int *height, std::vector<uint8_t> *bgra) {
        std::vector<uint8_t> bytes;
        std::wstring why;
        int w = 0, h = 0;
        const size_t most = bitmap::kHeaderBytes + (size_t)kMaxImageSide * kMaxImageSide * 4;
        if (path.empty() || !secure::IsTrusted(path, &why) || !secure::ReadFileBytes(path, &bytes, most) ||
            !bitmap::ReadSize(bytes.data(), bytes.size(), bytes.size(), &w, &h) || w > kMaxImageSide || h > kMaxImageSide)
            return false;
        bgra->assign(bytes.begin() + bitmap::kHeaderBytes, bytes.end());
        // Held to premultiplied whatever the file says, so no colour outshines its alpha.
        for (size_t at = 0; at + 3 < bgra->size(); at += 4)
            for (int c = 0; c < 3; ++c) (*bgra)[at + c] = std::min((*bgra)[at + c], (*bgra)[at + 3]);
        *width = w;
        *height = h;
        return true;
    }

private:
    std::wstring dir_;
};

}  // namespace

std::shared_ptr<const Images> FolderImages(const std::wstring &componentDir) {
    return std::make_shared<Folder>(componentDir);
}

Instance::Instance(std::shared_ptr<const Component> component, const std::map<std::wstring, std::wstring> &values,
                   std::shared_ptr<const Images> images)
    : component_(std::move(component)), images_(std::move(images)) {
    settings_ = SettingsTable(*component_, values);
    pictures_ = PicturesOf(*component_, settings_);
    for (const Group &g : component_->groups) {
        if (g.preset == Preset::None) continue;
        ReadyMade &made = placements_.presets[g.id];
        made.preset = g.preset;
        made.attributes = ReadyMadeValues(*component_, values, g);
        const bool on = ReadyMadeOn(*component_, values, g);
        if (g.preset == Preset::TextStyle) {
            made.hidden = g.shows && !on;
            made.css = TextStyleCss(made.attributes);
            made.cutsShort = CutsShort(made.css);
        } else if (g.preset == Preset::TextEffects) {
            made.css = TextEffectsCss(made.attributes);
            made.letters = TextEffectsGradient(made.attributes, &made.across);
        } else if (g.preset == Preset::Blend) {
            for (const auto &[name, value] : made.attributes)
                if (name == L"mode" && value != L"normal") made.css.push_back({L"mix-blend-mode", value, 0, false});
        } else if (g.preset == Preset::DateTime) {
            std::wstring format, pattern;
            for (const auto &[name, value] : made.attributes) (name == L"format" ? format : name == L"pattern" ? pattern : language_) = value;
            date_ = format == L"custom" ? pattern : format == L"auto" ? L"" : format;
            if (language_ == L"auto") language_.clear();
        } else if (g.preset == Preset::Backdrop && on) {
            double edge = 0.0625;
            if (const Setting *width = component_->FindSetting(g.id + L".outline_width")) edge = std::wcstod(width->fallback.c_str(), nullptr);
            for (const Group::Fixed &f : g.fixed)
                if (f.field == L"outline_width" && f.follows.empty()) edge = std::wcstod(f.value.c_str(), nullptr);
            made.backdrop = std::make_shared<const BackdropBoxes>(MakeBackdrop(made.attributes, g.filled, edge > 0 ? edge : 0.0625));
        }
    }
    // A backdrop's picture is missed only where the backdrop is filled with one.
    for (const Setting &s : component_->settings) {
        if (s.kind != SettingKind::Picture || files::IsFileId(EffectiveText(*component_, values, s))) continue;
        const auto made = placements_.presets.find(s.group);
        const bool fill = made != placements_.presets.end() && made->second.preset == Preset::Backdrop && s.name == L"picture";
        if (!fill || (made->second.backdrop && made->second.backdrop->pictured)) unchosen_ = true;
    }
    // The entries of its sources this placement reads, for sources fetched once per setting.
    views_ = SourceKeys(component_->sources, settings_);
    reads_ = ReadsOf(*component_);
    if (timeformat::HasSeconds(date_)) reads_.seconds = true;
    ids_ = NumberElements(component_->markup);
    const std::vector<const Node *> panels = PanelNodes(component_->markup);
    for (size_t i = 0; i < panels.size(); ++i) placements_.index.emplace(panels[i], i);
    placements_.values.resize(panels.size());
    for (const auto &[key, value] : values) {
        size_t place = 0;
        std::wstring attribute;
        if (IsPlacement(*component_, key, &place, &attribute) && place < panels.size() &&
            skin::IsAttributeValue(L"panel", attribute, value))
            placements_.values[place].emplace_back(attribute, value);
    }
}

const Moment &Instance::Own(const Moment &moment, Moment *own) const {
    if (date_.empty() && language_.empty()) return moment;
    *own = moment;
    own->date = date_;
    // Another language's words and dates, the time still as the clock settings write it, 12- or 24-hour.
    own->format = FormatFor(moment.format, StandardLocale(language_));
    own->format.shortTime = moment.format.shortTime;
    return *own;
}

skin::Resolved Instance::Render(const Moment &given, Reads *read) const {
    Moment own;
    const Moment &moment = Own(given, &own);
    const Roots roots(moment, *component_, settings_, views_);
    Tracker tracker(roots);
    skin::Resolved out = Renderer(*component_, ids_, placements_, moment, nullptr, read ? &tracker : nullptr).Run(roots);
    if (!language_.empty()) out.language = moment.format.locale;
    if (!read) return out;
    // What it read of the clock and the data; the rest as its source says.
    const Reads &seen = tracker.read();
    Reads r = reads_;
    r.seconds = seen.seconds;
    r.playback = seen.playback;
    r.battery = seen.battery;
    r.media = seen.media;
    r.cover = seen.cover;
    r.picture = seen.picture;
    r.system = seen.system;
    r.machine = seen.machine;
    r.restart = seen.restart;
    r.uptime = seen.uptime;
    r.network = seen.network;
    r.keyboard = seen.keyboard;
    r.notifications = seen.notifications;
    r.calendar = seen.calendar;
    r.focus = seen.focus;
    *read = r;
    return out;
}

std::map<std::wstring, std::wstring> Instance::Authored(const Moment &given) const {
    Moment own;
    const Moment &moment = Own(given, &own);
    const Roots roots(moment, *component_, settings_, views_);
    std::map<std::wstring, std::wstring> out;
    Renderer(*component_, ids_, placements_, moment, &out).Run(roots);
    return out;
}

}  // namespace animelogon::alc
