#include "animelogon/alcrender.h"

#include <algorithm>
#include <cmath>
#include <cwchar>

#include <functional>
#include <optional>
#include <utility>
#include <vector>

#include "animelogon/bitmap.h"
#include "animelogon/secure.h"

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

Value TimeTable(const Moment &m) {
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
    Put(time, L"date", words(L"{date}"));
    Put(time, L"long", words(L"{date.long}"));
    Put(time, L"dayname", words(L"{weekday}"));
    Put(time, L"monthname", words(L"{month}"));
    // The clock's language as a locale name (zh-CN, ja-JP, en-US), for words a component brings in
    // several languages of its own.
    Put(time, L"language", Value::String(m.format.locale));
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
    if (name == L"picture") {
        // One the component's backend made: the screen loaded the pictures its store names.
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
    Roots(const Moment &m, const Component &c, const Value &settings, const std::vector<std::pair<std::wstring, std::wstring>> &views) {
        roots_[L"Time"] = TimeTable(m);
        roots_[L"Battery"] = BatteryTable(m);
        roots_[L"Power"] = PowerTable(m);
        roots_[L"Media"] = MediaTable(m);
        roots_[L"Session"] = SessionTable(m);
        roots_[L"Settings"] = settings;
        // The store block holds what the person fills in on the Feed page, by module id, the
        // component's own data and what its <fetch>es fetched; the markup reads them as Feed, Store
        // and each fetch's id. A fetch made once per setting keeps one entry for each; the placement
        // reads its own.
        Value feed, store, results, status;
        const Value block = m.store && m.store->table() ? StoreView(*m.store, views) : TableOf({});
        SplitStore(c, block, &feed, &store);
        roots_[L"Feed"] = feed;
        roots_[L"Store"] = store;
        // What each <fetch> fetched, by its id, and how fetching went (Fetch.<id>).
        FetchView(c, block, &results, &status);
        for (const Source &src : c.sources) roots_[src.id] = results.table() ? results.table()->Field(src.id) : Value();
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
        if (it == roots_.end()) return false;
        *out = it->second;
        return true;
    }

private:
    std::map<std::wstring, Value, std::less<>> roots_;
    const expr::Table *script_ = nullptr;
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
    Renderer(const Component &c, const std::map<const Node *, int> &ids, const Instance::Placements &placements,
             const Moment &moment, std::map<std::wstring, std::wstring> *authored = nullptr)
        : c_(c), ids_(ids), placements_(placements), moment_(moment), authored_(authored) {
        budget_.steps = kRenderSteps;
    }

    skin::Resolved Run(const expr::Scope &roots) {
        Walk(c_.markup, roots, [&](const Node &n, const expr::Scope &scope) {
            if (n.kind == Node::Kind::Element && n.name == L"panel") Panel(n, scope);
        });
        return std::move(out_);
    }

private:
    using Visit = std::function<void(const Node &, const expr::Scope &)>;

    bool Spent() const { return budget_.exhausted; }

    // The element as it is known from one evaluation to the next: where it is written, and for
    // each {#each} around it which time round.
    std::wstring Key(const Node &n) const {
        const auto it = ids_.find(&n);
        std::wstring key = L"e" + std::to_wstring(it == ids_.end() ? 0 : it->second);
        for (size_t i : rounds_) key += L"/" + std::to_wstring(i);
        return key;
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
    // `motions`), its transitions, and with `children` the <animate>s among its children.
    void Live(const Node &n, const expr::Scope &scope, const std::vector<skin::Motion> &motions, const std::wstring &element,
              skin::Live *live, bool children = true) {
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
        if (children) Walk(n.children, scope, [&](const Node &child, const expr::Scope &s) { Animate(child, s, element, live); });
    }

    // An <animate> among an element's children, for that element.
    void Animate(const Node &n, const expr::Scope &scope, const std::wstring &element, skin::Live *live) {
        if (n.kind != Node::Kind::Element || n.name != L"animate" || live->animations.size() >= 16) return;
        skin::Animation a;
        if (skin::ReadAnimation(element, Attributes(n, scope), &a)) live->animations.push_back(std::move(a));
    }

    Value Eval(int index, const expr::Scope &scope) {
        if (index < 0 || (size_t)index >= c_.expressions.size() || Spent()) return {};
        return expr::Evaluate(c_.expressions[index], scope, &budget_);
    }

    // The elements and words of `nodes`, blocks opened: the branch of an {#if} that holds, an
    // {#each}'s body once for each item, and {@const}s as names for the nodes after them.
    void Walk(const std::vector<Node> &nodes, const expr::Scope &parent, const Visit &visit) {
        Frame frame(&parent);
        for (const Node &n : nodes) {
            if (Spent()) return;
            switch (n.kind) {
            case Node::Kind::Element:
            case Node::Kind::Text: visit(n, frame); break;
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
                for (size_t i = 0; i < t->list.size() && i < kMaxRepeats && !Spent(); ++i) {
                    Frame item(&frame);
                    item.Set(n.item, t->list[i]);
                    if (!n.index.empty()) item.Set(n.index, Value::Number((double)(i + 1)));
                    rounds_.push_back(i + 1);
                    Walk(n.children, item, visit);
                    rounds_.pop_back();
                }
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

    // An element's attributes, evaluated; those that ease toward new values (tween, spring) are
    // added to `motions`, under `prefix` and their name.
    skin::Evaluated Attributes(const Node &n, const expr::Scope &scope, const wchar_t *skip = nullptr,
                               std::vector<skin::Motion> *motions = nullptr, const std::wstring &prefix = {}) {
        skin::Evaluated out;
        for (const Attribute &a : n.attributes) {
            if (skip && a.name == skip) continue;
            std::wstring v;
            if (Text(a, scope, &v)) out.emplace_back(a.name, std::move(v));
            if (motions && a.kind == Attribute::Kind::Expression && a.expression >= 0 &&
                (size_t)a.expression < c_.expressions.size())
                if (const auto m = MotionOf(c_.expressions[a.expression].motion(), prefix + a.name)) motions->push_back(*m);
        }
        return out;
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

    void Panel(const Node &n, const expr::Scope &scope) {
        if (out_.panels.size() >= kMaxPanels) return;
        skin::Panel panel;
        std::vector<skin::Motion> motions;
        skin::Evaluated attributes = Attributes(n, scope, L"extend", &motions);
        // The ready-made groups it is drawn with (alc.h), in the order named. How it comes in is
        // its own enter, enter-delay and enter-duration, as the person set them for <animation/>.
        std::vector<const Instance::ReadyMade *> extend;
        if (const Attribute *x = n.Find(L"extend"))
            for (size_t i = 0; i < x->literal.size();) {
                while (i < x->literal.size() && iswspace(x->literal[i])) ++i;
                size_t end = i;
                while (end < x->literal.size() && !iswspace(x->literal[end])) ++end;
                if (const auto it = placements_.presets.find(x->literal.substr(i, end - i)); end > i && it != placements_.presets.end())
                    extend.push_back(&it->second);
                i = end;
            }
        // The text effects every text of it takes (<texteffects/>), unless the text writes its own.
        const skin::Evaluated *lettering = nullptr;
        for (const Instance::ReadyMade *made : extend)
            if (made->preset == Preset::TextEffects) lettering = &made->attributes;
        for (const Instance::ReadyMade *made : extend)
            if (made->preset == Preset::Animation)
                for (const auto &[name, value] : made->attributes) {
                    const auto same = std::find_if(attributes.begin(), attributes.end(), [&](const auto &a) { return a.first == name; });
                    if (same != attributes.end()) same->second = value;
                    else attributes.emplace_back(name, value);
                }
        // Where the user put it and how large they made it win over what the markup says.
        if (const auto at = placements_.index.find(&n); at != placements_.index.end()) {
            const size_t place = at->second;
            panel.part = (int)place + 1;
            const std::wstring pk = L"p" + std::to_wstring(place + 1) + L".";
            if (authored_)
                for (const auto &[name, value] : attributes)
                    if (IsPlacement(c_, pk + name)) authored_->emplace(pk + name, value);
            if (place < placements_.values.size())
                for (const auto &[name, value] : placements_.values[place]) {
                    const auto same = std::find_if(attributes.begin(), attributes.end(), [&](const auto &a) { return a.first == name; });
                    if (same != attributes.end()) same->second = value;
                    else attributes.emplace_back(name, value);
                }
        }
        skin::ReadPanel(attributes, &panel);
        // What it holds reads its box, in em, as panel.width and panel.height (0 where its lines
        // say how large it is).
        Frame inside(&scope);
        expr::Table box;
        Put(box, L"width", Value::Number(panel.width));
        Put(box, L"height", Value::Number(panel.height));
        inside.Set(L"Panel", TableOf(std::move(box)));
        // Inline elements written straight in the panel, one after another, share a line; in a
        // free panel each is a line of its own, placed by its x and y.
        skin::Line *open = nullptr;
        lettering_ = lettering;
        Walk(n.children, inside, [&](const Node &child, const expr::Scope &s) {
            if (child.kind != Node::Kind::Element) return;
            if (child.name == L"line") {
                open = nullptr;
                if (panel.lines.size() >= kMaxLines) return;
                skin::Line line;
                std::vector<skin::Motion> own;
                skin::ReadLine(Attributes(child, s, nullptr, &own), &line);
                Live(child, s, own, L"line", &line.live, false);
                Walk(child.children, s, [&](const Node &item, const expr::Scope &is) {
                    if (item.kind == Node::Kind::Element && item.name == L"animate") Animate(item, is, L"line", &line.live);
                    else Inline(item, is, &line);
                });
                panel.lines.push_back(std::move(line));
            } else if (child.name == L"shadow") {
                open = nullptr;
                if (panel.shadows.size() >= skin::kMaxShadows) return;
                skin::Shadow shadow;
                skin::ReadShadow(Attributes(child, s), &shadow);
                panel.shadows.push_back(shadow);
            } else if (child.name == L"backdrop") {
                open = nullptr;
                skin::ReadBackdrop(Attributes(child, s, nullptr, &motions, L"backdrop."), &panel);
            } else if (child.name == L"animate") {
                Animate(child, s, L"panel", &panel.live);
            } else if (child.name == L"sound") {
                Sound(child, s);
            } else if (panel.free) {
                if (panel.lines.size() >= kMaxLines) return;
                skin::Line line;
                line.gap = 0.0f;
                if (child.name == L"button") {
                    // A line of its own, placed by the button's x and y, holding what it holds.
                    std::vector<skin::Motion> own;
                    skin::ReadLine(Attributes(child, s, nullptr, &own), &line);
                    Live(child, s, own, L"line", &line.live, false);
                    line.button = (int)out_.buttons.size();
                    Inline(child, s, &line);
                    if (line.button >= (int)out_.buttons.size()) line.button = -1;  // too many buttons
                    if (!line.texts.empty()) panel.lines.push_back(std::move(line));
                    return;
                }
                Inline(child, s, &line);
                if (line.texts.empty()) return;
                // The line only carries the element, which says where it goes; the element's way
                // in and out is the line's, as the line comes and goes with it.
                skin::Live &item = line.texts.back().live;
                line.wraps = true;
                line.live.key = item.key + L"/line";
                line.live.in = item.in;
                line.live.out = item.out;
                item.in = item.out = {};
                panel.lines.push_back(std::move(line));
            } else {
                if (!open) {
                    if (panel.lines.size() >= kMaxLines) return;
                    panel.lines.emplace_back();
                    open = &panel.lines.back();
                }
                Inline(child, s, open);
            }
        });
        lettering_ = nullptr;
        // Its shadows, backdrop and reflection from the ready-made groups it names, after those its
        // markup writes: shadows add up in the order named, while a backdrop or a reflection named
        // takes the place of one written.
        for (const Instance::ReadyMade *made : extend) {
            if (made->preset == Preset::Shadow && panel.shadows.size() < skin::kMaxShadows) {
                skin::Shadow shadow;
                skin::ReadShadow(made->attributes, &shadow);
                panel.shadows.push_back(shadow);
            } else if (made->preset == Preset::Backdrop) {
                skin::ReadBackdrop(made->attributes, &panel);
            } else if (made->preset == Preset::Reflection) {
                skin::Reflection r;
                for (const auto &[name, value] : made->attributes) skin::SetReflection(&r, name, value);
                panel.reflection = r;
            }
        }
        // Its own <animate>s were read with its children above.
        Live(n, scope, motions, L"panel", &panel.live, false);
        // A panel with nothing to say is not drawn at all.
        const bool says = std::any_of(panel.lines.begin(), panel.lines.end(), [](const skin::Line &l) { return !l.texts.empty(); });
        if (says) out_.panels.push_back(std::move(panel));
    }

    // The words of a <text>: its words and expressions, blocks opened.
    void Content(const std::vector<Node> &nodes, const expr::Scope &scope, std::wstring *out) {
        Walk(nodes, scope, [&](const Node &n, const expr::Scope &s) {
            if (n.kind != Node::Kind::Text) return;
            for (size_t i = 0; i < n.texts.size() && out->size() < kMaxWords; ++i) {
                *out += n.texts[i];
                if (i < n.expressions.size()) *out += expr::ToText(Eval(n.expressions[i], s));
            }
        });
        if (out->size() > kMaxWords) {
            size_t cut = kMaxWords;
            if (cut && (*out)[cut - 1] >= 0xD800 && (*out)[cut - 1] <= 0xDBFF) --cut;  // not half a pair
            out->resize(cut);
        }
    }

    // A text whose words are one number in tween() or spring(), `{tween(battery.percent, 1)}`:
    // the number eases toward each new value, written with as many decimals as the value has.
    void Counting(const Node &n, const expr::Scope &scope, skin::Text *t, std::vector<skin::Motion> *motions) {
        const Node *words = nullptr;
        for (const Node &child : n.children) {
            if (child.kind == Node::Kind::Element && child.name == L"animate") continue;
            if (child.kind != Node::Kind::Text || words) return;
            words = &child;
        }
        if (!words || words->expressions.size() != 1 || words->texts.size() != 2 || !words->texts[0].empty() ||
            !words->texts[1].empty())
            return;
        const int index = words->expressions[0];
        if (index < 0 || (size_t)index >= c_.expressions.size()) return;
        const auto m = MotionOf(c_.expressions[index].motion(), L"#");
        const Value v = Eval(index, scope);
        if (!m || v.type() != Value::Type::Number || !std::isfinite(v.number()) || std::fabs(v.number()) > 1e12) return;
        t->counts = true;
        t->number = v.number();
        const size_t dot = t->value.find(L'.');
        t->decimals = dot == std::wstring::npos ? 0 : (int)std::min<size_t>(6, t->value.size() - dot - 1);
        motions->push_back(*m);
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

    // What a <button>'s on:press, on:longpress, on:wheel-up and on:wheel-down call -- a built-in
    // method (its action), a function of the backend (Service.name) or of the frontend script --
    // with their arguments as they are now (skin::Call).
    void Calls(const Node &n, const expr::Scope &scope, skin::Button *button) {
        for (const Directive &d : n.directives) {
            if (d.kind != Directive::Kind::On || d.value.kind != Attribute::Kind::Expression || d.value.expression < 0 ||
                (size_t)d.value.expression >= c_.expressions.size())
                continue;
            const expr::Expression &e = c_.expressions[d.value.expression];
            // A built-in method is the lock screen's action it stands for, its arguments as they are
            // now (alc::MethodAction); one that cannot be carried out with them does nothing.
            if (IsMethod(e.callee())) {
                std::wstring *action = d.value.name == L"press"        ? &button->action
                                       : d.value.name == L"longpress"  ? &button->longpress
                                       : d.value.name == L"wheel-up"   ? &button->wheelUp
                                       : d.value.name == L"wheel-down" ? &button->wheelDown
                                                                       : nullptr;
                std::vector<Value> args;
                if (action && expr::Arguments(e, scope, &args, &budget_) && !MethodAction(e.callee(), args, c_.pages, action)) action->clear();
                continue;
            }
            const bool service = e.callee().compare(0, 8, L"Service.") == 0;
            if (!service && !c_.frontend) continue;
            skin::Call *call = d.value.name == L"press"        ? &button->callPress
                               : d.value.name == L"longpress"  ? &button->callLongpress
                               : d.value.name == L"wheel-up"   ? &button->callWheelUp
                               : d.value.name == L"wheel-down" ? &button->callWheelDown
                                                               : nullptr;
            if (!call) continue;
            call->function = service ? e.callee().substr(8) : e.callee();
            call->script = !service;
            if (!expr::Arguments(e, scope, &call->args, &budget_)) call->function.clear();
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

    void Inline(const Node &n, const expr::Scope &scope, skin::Line *line) {
        if (n.kind != Node::Kind::Element) return;
        if (n.name == L"sound") return Sound(n, scope);
        if (n.name == L"button") {
            // What it holds is drawn in the line, each element marked as part of it; buttons do
            // not hold buttons.
            if (!buttons_.empty()) return;
            const bool counted = out_.buttons.size() < kMaxButtons;
            ButtonScope b;
            if (counted) {
                skin::Button button;
                button.key = Key(n);
                for (const Attribute &a : n.attributes) {
                    if (a.kind != Attribute::Kind::Literal) continue;
                    if (a.name == L"action") button.action = a.literal;
                    else if (a.name == L"longpress") button.longpress = a.literal;
                    else if (a.name == L"wheel-up") button.wheelUp = a.literal;
                    else if (a.name == L"wheel-down") button.wheelDown = a.literal;
                    else if (a.name == L"sound") button.sound = a.literal;
                }
                Calls(n, scope, &button);
                b.index = (int)out_.buttons.size();
                b.hovered = !moment_.hovered.empty() && moment_.hovered == button.key;
                b.pressed = !moment_.pressed.empty() && moment_.pressed == button.key;
                b.pending = std::find(moment_.pending.begin(), moment_.pending.end(), button.key) != moment_.pending.end();
                b.hover = States(n, Directive::Kind::Hover, scope, &b.changes);
                b.press = States(n, Directive::Kind::Pressed, scope, &b.changes);
                b.wait = States(n, Directive::Kind::Pending, scope, &b.changes);
                out_.buttons.push_back(std::move(button));
            }
            buttons_.push_back(std::move(b));
            Walk(n.children, scope, [&](const Node &item, const expr::Scope &s) { Inline(item, s, line); });
            buttons_.pop_back();
            return;
        }
        const bool text = n.name == L"text", slider = n.name == L"slider", bar = n.name == L"bar" || slider;
        const bool spectrum = n.name == L"spectrum", image = n.name == L"image", chart = n.name == L"chart";
        const bool shape = n.name == L"shape" || chart;
        if ((!text && !bar && !spectrum && !image && !shape) || line->texts.size() >= kMaxItems) return;
        skin::Text t;
        std::vector<skin::Motion> motions;
        skin::Evaluated attributes = Attributes(n, scope, bar && !slider ? L"value" : chart ? L"values" : nullptr, &motions);
        if (chart) Series(n, scope, &attributes);
        if (text && lettering_)
            for (const auto &[name, value] : *lettering_)
                if (std::none_of(attributes.begin(), attributes.end(), [&](const auto &a) { return a.first == name; }))
                    attributes.emplace_back(name, value);
        if (slider) {
            Slider(n, scope, &attributes, &motions, &t);
        } else if (!buttons_.empty() && buttons_.back().index >= 0) {
            // In a button: while it is hovered or held down, what its hover: and pressed: say, then
            // the element's own; each such attribute eases there and back.
            const ButtonScope &b = buttons_.back();
            std::vector<std::wstring> changes = b.changes;
            const skin::Evaluated hover = States(n, Directive::Kind::Hover, scope, &changes);
            const skin::Evaluated press = States(n, Directive::Kind::Pressed, scope, &changes);
            const skin::Evaluated wait = States(n, Directive::Kind::Pending, scope, &changes);
            if (b.hovered) Override(attributes, b.hover), Override(attributes, hover);
            if (b.pressed) Override(attributes, b.press), Override(attributes, press);
            if (b.pending) Override(attributes, b.wait), Override(attributes, wait);
            for (const std::wstring &name : changes)
                if (std::none_of(motions.begin(), motions.end(), [&](const skin::Motion &m) { return m.attribute == name; })) {
                    skin::Motion m;
                    m.attribute = name;
                    m.seconds = kStateSeconds;
                    motions.push_back(std::move(m));
                }
            t.button = b.index;
        }
        skin::ReadText(n.name, attributes, &t);
        // An image whose src is a picture from data shows it as it would an asset; one the data does
        // not have now shows nothing, as a missing asset does.
        if (image)
            for (const auto &[name, value] : attributes)
                if (name == L"src" && IsDataPicture(value)) {
                    const data::Picture *p = PictureFor(value, moment_);
                    t.value = p ? value : L"";
                    if (p) out_.pictures[value] = *p;
                }
        t.literal = true;
        size_t count = 1;
        for (const skin::Text &other : line->texts)
            count += other.bar == bar && other.spectrum == spectrum && other.image == image && other.shape == shape;
        t.name = (spectrum ? L"a" : bar ? L"r" : image ? L"i" : shape ? L"s" : L"t") + std::to_wstring(count);
        if (text) {
            Content(n.children, scope, &t.value);
            Counting(n, scope, &t, &motions);
        }
        if (bar && !slider) {
            t.fraction = -1.0f;
            if (const Attribute *a = n.Find(L"value")) {
                std::wstring v;
                double f = 0.0;
                if (Text(*a, scope, &v) && !v.empty()) {
                    wchar_t *end = nullptr;
                    f = std::wcstod(v.c_str(), &end);
                    if (end == v.c_str() + v.size() && std::isfinite(f)) t.fraction = (float)std::clamp(f, 0.0, 1.0);
                }
                if (a->kind == Attribute::Kind::Expression && a->expression >= 0 && (size_t)a->expression < c_.expressions.size())
                    if (const auto m = MotionOf(c_.expressions[a->expression].motion(), L"value")) motions.push_back(*m);
            }
        }
        Live(n, scope, motions, n.name, &t.live);
        line->texts.push_back(std::move(t));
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
        if (!moment_.hovered.empty() && moment_.hovered == button.key) Override(*attributes, hover);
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
    std::vector<ButtonScope> buttons_;
    // The text effects of the panel being read (<texteffects/>), for each of its texts; null for none.
    const skin::Evaluated *lettering_ = nullptr;
    std::vector<size_t> rounds_;  // for each {#each} the walk is in, which time round (from 1)
    expr::Budget budget_;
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
            if (path == L"Time" || starts(path, L"Time.second")) r.seconds = true;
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
            if (path == L"System") r.system = r.machine = true;
            for (const wchar_t *name : {L"System.volume", L"System.mute", L"System.device", L"System.brightness"})
                if (starts(path, name)) r.system = true;
            for (const wchar_t *name : {L"System.cpu", L"System.memory", L"System.memoryUsed", L"System.memoryTotal",
                                        L"System.disk", L"System.diskFree", L"System.diskTotal", L"System.gpu",
                                        L"System.uptime", L"System.restart", L"System.cpuHistory",
                                        L"System.memoryHistory", L"System.gpuHistory"})
                if (starts(path, name)) r.machine = true;
            if (starts(path, L"Network")) r.network = true;
            if (starts(path, L"Keyboard")) r.keyboard = true;
            if (starts(path, L"Store") || starts(path, L"Feed") || starts(path, L"Fetch") || starts(path, L"Secret") ||
                FindSource(c, path.substr(0, path.find(L'.'))))
                r.store = true;
            if (starts(path, L"Service")) r.service = true;
            if (starts(path, L"Notifications")) r.notifications = true;
            if (starts(path, L"Calendar")) r.calendar = true;
            if (starts(path, L"Focus")) r.focus = true;
        }
    std::function<void(const std::vector<Node> &)> scan = [&](const std::vector<Node> &nodes) {
        for (const Node &n : nodes) {
            if (n.kind == Node::Kind::Element && n.name == L"spectrum") r.audio = true;
            if (n.kind == Node::Kind::Element && n.name == L"slider")
                for (const Directive &d : n.directives)
                    if (d.kind == Directive::Kind::Bind && d.value.expression >= 0 && (size_t)d.value.expression < c.expressions.size()) {
                        const auto &paths = c.expressions[d.value.expression].paths();
                        auto binds = [&](const wchar_t *path) { return std::find(paths.begin(), paths.end(), path) != paths.end(); };
                        if (binds(L"Media.progress")) r.controlsMedia = true;
                        if (binds(L"System.volume") || binds(L"System.brightness")) r.system = true;
                    }
            if (n.kind == Node::Kind::Element && n.name == L"button") {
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
    for (const Group &g : component_->groups) {
        if (g.preset == Preset::None) continue;
        ReadyMade &made = placements_.presets[g.id];
        made.preset = g.preset;
        for (const Setting &s : component_->settings)
            if (s.group == g.id) made.attributes.emplace_back(PresetAttribute(g.preset, s.name), EffectiveText(*component_, values, s));
    }
    // The entries of its sources this placement reads, for sources fetched once per setting.
    views_ = SourceKeys(component_->sources, settings_);
    reads_ = ReadsOf(*component_);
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

skin::Resolved Instance::Render(const Moment &moment) const {
    const Roots roots(moment, *component_, settings_, views_);
    return Renderer(*component_, ids_, placements_, moment).Run(roots);
}

std::map<std::wstring, std::wstring> Instance::Authored(const Moment &moment) const {
    const Roots roots(moment, *component_, settings_, views_);
    std::map<std::wstring, std::wstring> out;
    Renderer(*component_, ids_, placements_, moment, &out).Run(roots);
    return out;
}

}  // namespace animelogon::alc
