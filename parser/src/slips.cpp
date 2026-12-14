#include "slips.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <sstream>

#include "animelogon/css.h"
#include "animelogon/exprtree.h"
#include "animelogon/text.h"
#include "animelogon/timeformat.h"

namespace animelogon::checker {
namespace {

using expr::Builtin;
using expr::Op;
using expr::Value;

// --- AnimeLogon's objects ------------------------------------------------------------------------

enum class Type { Number, Text, Switch, List, Picture };

// One field of an object: what it is, the words it takes where they are a few ("none playing paused"),
// and, for one that may have no value, when it has none -- as it reads after "has no value".
struct FieldSpec {
    const wchar_t *object, *name;
    Type type;
    const wchar_t *words;
    const wchar_t *when;
};

constexpr const wchar_t *kNoBattery = L"without a battery";
constexpr const wchar_t *kNothingPlays = L"while nothing plays";
constexpr const wchar_t *kNoDevice = L"without an output device";
constexpr const wchar_t *kNoReading = L"until it is first measured";
constexpr const wchar_t *kNoMusic = L"without background music";
constexpr const wchar_t *kNotLocked = L"on the sign-in screen at startup";
constexpr const wchar_t *kNoEvent = L"without an event in the next week";

const FieldSpec kFields[] = {
    {L"Time", L"hour", Type::Number, nullptr, nullptr},
    {L"Time", L"minute", Type::Number, nullptr, nullptr},
    {L"Time", L"second", Type::Number, nullptr, nullptr},
    {L"Time", L"year", Type::Number, nullptr, nullptr},
    {L"Time", L"month", Type::Number, nullptr, nullptr},
    {L"Time", L"day", Type::Number, nullptr, nullptr},
    {L"Time", L"weekday", Type::Number, nullptr, nullptr},
    {L"Time", L"text", Type::Text, nullptr, nullptr},
    {L"Time", L"ampm", Type::Text, nullptr, L"on a 24-hour clock"},
    {L"Time", L"date", Type::Text, nullptr, nullptr},
    {L"Time", L"long", Type::Text, nullptr, nullptr},
    {L"Time", L"dayname", Type::Text, nullptr, nullptr},
    {L"Time", L"monthname", Type::Text, nullptr, nullptr},
    {L"Time", L"language", Type::Text, nullptr, nullptr},
    {L"Time", L"offset", Type::Number, nullptr, nullptr},
    {L"Time.at()", L"hour", Type::Number, nullptr, nullptr},
    {L"Time.at()", L"minute", Type::Number, nullptr, nullptr},
    {L"Time.at()", L"second", Type::Number, nullptr, nullptr},
    {L"Time.at()", L"text", Type::Text, nullptr, nullptr},
    {L"Time.at()", L"ampm", Type::Text, nullptr, L"on a 24-hour clock"},
    {L"Time.at()", L"dayname", Type::Text, nullptr, nullptr},
    {L"Time.at()", L"offset", Type::Number, nullptr, nullptr},
    {L"Time.at()", L"day", Type::Number, nullptr, nullptr},
    {L"Battery", L"percent", Type::Number, nullptr, kNoBattery},
    {L"Battery", L"level", Type::Number, nullptr, kNoBattery},
    {L"Battery", L"secondsLeft", Type::Number, nullptr, L"while the computer is plugged in"},
    {L"Battery", L"saver", Type::Switch, nullptr, nullptr},
    {L"Battery", L"state", Type::Text, L"none charging discharging plugged", nullptr},
    {L"Battery", L"remaining", Type::Text, nullptr, L"while the computer is plugged in"},
    {L"Battery", L"remainingLong", Type::Text, nullptr, L"while the computer is plugged in"},
    {L"Battery", L"status", Type::Text, nullptr, L"while the computer runs on its battery"},
    {L"Battery", L"glyph", Type::Text, nullptr, kNoBattery},
    {L"Power", L"source", Type::Text, L"none battery mains", nullptr},
    {L"Power", L"status", Type::Text, nullptr, L"where Windows cannot tell"},
    {L"Media", L"state", Type::Text, L"none playing paused", nullptr},
    {L"Media", L"title", Type::Text, nullptr, kNothingPlays},
    {L"Media", L"artist", Type::Text, nullptr, kNothingPlays},
    {L"Media", L"album", Type::Text, nullptr, kNothingPlays},
    {L"Media", L"app", Type::Text, nullptr, kNothingPlays},
    {L"Media", L"position", Type::Number, nullptr, kNothingPlays},
    {L"Media", L"duration", Type::Number, nullptr, kNothingPlays},
    {L"Media", L"progress", Type::Number, nullptr, kNothingPlays},
    {L"Media", L"positionText", Type::Text, nullptr, kNothingPlays},
    {L"Media", L"durationText", Type::Text, nullptr, kNothingPlays},
    {L"Media", L"glyph", Type::Text, nullptr, kNothingPlays},
    {L"Media", L"status", Type::Text, nullptr, nullptr},
    {L"Media", L"cover", Type::Picture, nullptr, L"while nothing with a cover plays"},
    {L"Session", L"state", Type::Text, L"locked startup", nullptr},
    {L"Session", L"user", Type::Text, nullptr, kNotLocked},
    {L"User", L"picture", Type::Picture, nullptr, kNotLocked},
    {L"System", L"volume", Type::Number, nullptr, kNoDevice},
    {L"System", L"mute", Type::Switch, nullptr, kNoDevice},
    {L"System", L"device", Type::Text, nullptr, kNoDevice},
    {L"System", L"brightness", Type::Number, nullptr, L"without a built-in screen"},
    {L"System", L"cpu", Type::Number, nullptr, kNoReading},
    {L"System", L"memory", Type::Number, nullptr, kNoReading},
    {L"System", L"memoryUsed", Type::Number, nullptr, kNoReading},
    {L"System", L"memoryTotal", Type::Number, nullptr, kNoReading},
    {L"System", L"disk", Type::Number, nullptr, kNoReading},
    {L"System", L"diskFree", Type::Number, nullptr, kNoReading},
    {L"System", L"diskTotal", Type::Number, nullptr, kNoReading},
    {L"System", L"gpu", Type::Number, nullptr, kNoReading},
    {L"System", L"uptime", Type::Number, nullptr, kNoReading},
    {L"System", L"restart", Type::Switch, nullptr, kNoReading},
    {L"System", L"cpuHistory", Type::List, nullptr, kNoReading},
    {L"System", L"memoryHistory", Type::List, nullptr, kNoReading},
    {L"System", L"gpuHistory", Type::List, nullptr, kNoReading},
    {L"Network", L"state", Type::Text, L"none local internet", nullptr},
    {L"Network", L"kind", Type::Text, L"none wifi ethernet cellular other", nullptr},
    {L"Network", L"name", Type::Text, nullptr, L"without a network"},
    {L"Network", L"signal", Type::Number, nullptr, L"without Wi-Fi"},
    {L"Keyboard", L"caps", Type::Switch, nullptr, kNoReading},
    {L"Keyboard", L"language", Type::Text, nullptr, kNoReading},
    {L"Wallpaper", L"volume", Type::Number, nullptr, kNoMusic},
    {L"Wallpaper", L"mute", Type::Switch, nullptr, kNoMusic},
    {L"Component", L"page", Type::Number, nullptr, nullptr},
    {L"Component", L"pages", Type::Number, nullptr, nullptr},
    {L"Service", L"ready", Type::Switch, nullptr, nullptr},
    {L"Panel", L"width", Type::Number, nullptr, nullptr},
    {L"Panel", L"height", Type::Number, nullptr, nullptr},
    {L"Panel", L"tilted", Type::Switch, nullptr, nullptr},
    {L"Pointer", L"x", Type::Number, nullptr, nullptr},
    {L"Pointer", L"y", Type::Number, nullptr, nullptr},
    {L"Notifications", L"count", Type::Number, nullptr, kNotLocked},
    {L"Notifications", L"latest", Type::List, nullptr, kNotLocked},
    {L"Calendar", L"title", Type::Text, nullptr, kNoEvent},
    {L"Calendar", L"location", Type::Text, nullptr, kNoEvent},
    {L"Calendar", L"allDay", Type::Switch, nullptr, kNoEvent},
    {L"Calendar", L"minutes", Type::Number, nullptr, kNoEvent},
    {L"Calendar", L"ongoing", Type::Switch, nullptr, kNoEvent},
    {L"Calendar", L"time", Type::Text, nullptr, kNoEvent},
    {L"Calendar", L"dayname", Type::Text, nullptr, kNoEvent},
    {L"Calendar", L"today", Type::Switch, nullptr, kNoEvent},
    {L"Focus", L"active", Type::Switch, nullptr, kNotLocked},
    {L"Focus", L"doNotDisturb", Type::Switch, nullptr, kNotLocked},
    {L"Locale", L"language", Type::Text, nullptr, nullptr},
    {L"Locale", L"resolved", Type::Text, nullptr, L"without <meta lang>"},
    {L"Locale", L"region", Type::Text, nullptr, L"for a language without a region"},
    {L"Locale", L"hour12", Type::Switch, nullptr, nullptr},
    {L"Locale", L"firstWeekday", Type::Number, nullptr, nullptr},
    {L"Locale", L"units", Type::Text, L"metric us", nullptr},
};

// --- what an expression may give -------------------------------------------------------------------

// Whether an expression may be nil: never, as far as the component says; nobody can tell (a table a
// script or a fetch fills); or yes, in the ordinary course of things.
enum class Nil { Never, Unknown, Can };

struct TableShape;

struct Shape {
    Nil nil = Nil::Never;
    // What has no value, and when ("Battery.percent", "without a battery"), for the warning.
    std::wstring what, when;
    bool unknown = false;  // it may be anything
    bool number = false;   // any number
    bool text = false;     // any words
    bool font = false;     // a font family the person picked: one of Windows', or an imported file's
    std::vector<Value> constants;  // the values written out that it may be
    std::shared_ptr<const TableShape> table;
};

struct TableShape {
    std::wstring object;  // the object it is, whose fields are all there are; empty for any other table
    std::map<std::wstring, Shape> fields;
    bool open = false;  // it may have other fields
    std::shared_ptr<const Shape> item;  // what its list holds, when it has one
};

constexpr size_t kMaxConstants = 32;

Shape Unknown() {
    Shape s;
    s.unknown = true;
    s.nil = Nil::Unknown;
    return s;
}

Shape NumberShape() {
    Shape s;
    s.number = true;
    return s;
}

Shape TextShape() {
    Shape s;
    s.text = true;
    return s;
}

Shape Constant(Value v) {
    Shape s;
    if (v.nil()) s.nil = Nil::Can;
    else s.constants.push_back(std::move(v));
    return s;
}

Shape SwitchShape() {
    Shape s;
    s.constants = {Value::Boolean(true), Value::Boolean(false)};
    return s;
}

void AddConstant(Shape *s, const Value &v) {
    if (std::find(s->constants.begin(), s->constants.end(), v) != s->constants.end()) return;
    if (s->constants.size() < kMaxConstants) s->constants.push_back(v);
    else if (v.type() == Value::Type::Number) s->number = true;
    else s->text = true;
}

// How nil `s` is, taken from `from` where that is more.
void TakeNil(Shape *s, const Shape &from) {
    if ((int)from.nil <= (int)s->nil) return;
    s->nil = from.nil;
    s->what = from.what;
    s->when = from.when;
}

Shape Either(Shape a, const Shape &b) {
    TakeNil(&a, b);
    a.unknown = a.unknown || b.unknown;
    a.number = a.number || b.number;
    a.text = a.text || b.text;
    a.font = a.font || b.font;
    for (const Value &v : b.constants) AddConstant(&a, v);
    if (!a.table) a.table = b.table;
    else if (b.table && b.table != a.table) {
        // Two tables: what either has, its fields nil where only one has them.
        auto both = std::make_shared<TableShape>(*a.table);
        both->object.clear();
        both->open = both->open || b.table->open;
        for (auto &[name, field] : both->fields)
            if (!b.table->fields.count(name)) field.nil = Nil::Can;
        for (const auto &[name, field] : b.table->fields) {
            const auto it = both->fields.find(name);
            if (it != both->fields.end()) it->second = Either(it->second, field);
            else (both->fields[name] = field).nil = Nil::Can;
        }
        if (!both->item) both->item = b.table->item;
        else if (b.table->item) both->item = std::make_shared<Shape>(Either(*both->item, *b.table->item));
        a.table = std::move(both);
    }
    return a;
}

bool IsFalse(const Value &v) { return v.type() == Value::Type::Boolean && !v.boolean(); }

// What is left of `s` when it holds, and when it does not.
Shape Truthy(Shape s) {
    s.nil = Nil::Never;
    s.constants.erase(std::remove_if(s.constants.begin(), s.constants.end(), IsFalse), s.constants.end());
    return s;
}
Shape Falsy(const Shape &s) {
    Shape out;
    TakeNil(&out, s);
    if (std::any_of(s.constants.begin(), s.constants.end(), IsFalse)) out.constants.push_back(Value::Boolean(false));
    return out;
}

Shape ObjectShape(const std::wstring &object) {
    auto t = std::make_shared<TableShape>();
    t->object = object;
    for (const FieldSpec &f : kFields) {
        if (object != f.object) continue;
        Shape s;
        switch (f.type) {
            case Type::Number: s.number = true; break;
            case Type::Switch: s = SwitchShape(); break;
            case Type::List: {
                auto list = std::make_shared<TableShape>();
                list->item = std::make_shared<Shape>(object == L"System" ? NumberShape() : Unknown());
                s.table = std::move(list);
                break;
            }
            default:
                if (f.words) {
                    std::wistringstream words(f.words);
                    for (std::wstring word; words >> word;) s.constants.push_back(Value::String(word));
                } else {
                    s.text = true;
                }
        }
        if (f.when) {
            s.nil = Nil::Can;
            s.what = object + L"." + f.name;
            s.when = f.when;
        }
        t->fields[f.name] = std::move(s);
    }
    Shape out;
    out.table = std::move(t);
    return out;
}

// A place, in Settings or the Feed: its time zone and names are those of the nearest place listed.
Shape PlaceShape() {
    auto t = std::make_shared<TableShape>();
    t->object = L"a place";
    t->fields[L"lat"] = t->fields[L"lon"] = NumberShape();
    t->fields[L"id"] = TextShape();
    for (const wchar_t *name : {L"tz", L"name", L"names"}) t->fields[name] = Unknown();
    Shape s;
    s.table = std::move(t);
    return s;
}

Shape SettingShape(const alc::Setting &s) {
    const std::wstring what = L"Settings." + s.id;
    switch (s.kind) {
        case alc::SettingKind::Number: return NumberShape();
        case alc::SettingKind::Toggle: return SwitchShape();
        case alc::SettingKind::Choice: {
            Shape out;
            for (const alc::Option &o : s.options) AddConstant(&out, Value::String(o.value));
            if (!s.from.empty()) {
                out.text = true;
                if (s.options.empty()) out.nil = Nil::Can, out.what = what, out.when = L"while none is chosen";
            }
            return out;
        }
        case alc::SettingKind::Color: return Constant(Value::String(L"#FFFFFF"));
        case alc::SettingKind::Date: return Constant(Value::String(L"2030-01-01"));
        case alc::SettingKind::Font: {
            Shape out;
            out.font = true;
            return out;
        }
        case alc::SettingKind::Place: return PlaceShape();
        case alc::SettingKind::Picture: {
            Shape out = TextShape();
            out.nil = Nil::Can;
            out.what = what;
            out.when = L"while no picture is chosen";
            return out;
        }
        default: return TextShape();
    }
}

Shape EntryShape(const alc::Entry &e, const std::wstring &what) {
    Shape s;
    switch (e.kind) {
        case alc::Entry::Kind::Number: s.number = true; break;
        case alc::Entry::Kind::Text: s.text = true; break;
        case alc::Entry::Kind::Toggle: s = SwitchShape(); break;
        default: {
            auto t = std::make_shared<TableShape>();
            t->open = true;
            t->item = std::make_shared<Shape>(Unknown());
            s.table = std::move(t);
            return s;  // a list is empty rather than nil
        }
    }
    if (e.fallback.nil()) s.nil = Nil::Can, s.what = what, s.when = L"until it is first set";
    return s;
}

Shape ModuleShape(const alc::FeedModule &m) {
    Shape s;
    switch (m.kind) {
        case alc::ModuleKind::Number: s.number = true; break;
        case alc::ModuleKind::Toggle: s = SwitchShape(); break;
        case alc::ModuleKind::Choice:
            for (const alc::Option &o : m.options) AddConstant(&s, Value::String(o.value));
            break;
        case alc::ModuleKind::Place: s = PlaceShape(); break;
        case alc::ModuleKind::List: {
            auto t = std::make_shared<TableShape>();
            t->open = true;
            t->item = std::make_shared<Shape>(Unknown());
            s.table = std::move(t);
            break;
        }
        default: s.text = true;
    }
    s.nil = Nil::Can;
    s.what = L"Feed." + m.id;
    s.when = L"until it is filled in";
    return s;
}

// --- the checks --------------------------------------------------------------------------------------

// A name of the markup's own: a {@const}, worked out from its expression where it is read, or an {#each}'s
// item or position, whose shape is known as the block is entered.
struct Local {
    std::wstring name;
    std::wstring key;    // its own, whatever other names are the same
    int expression = -1;  // {@const}
    Shape shape;          // otherwise
};

// The paths known to have a value where an expression stands ("Battery.percent", "item#3.title").
using Facts = std::set<std::wstring>;

class Slips {
public:
    Slips(const alc::Component &c, const alc::Written &written, const std::function<bool(const std::wstring &)> &has, Report *r)
        : c_(c), written_(written), has_(has), r_(r) {
        auto settings = std::make_shared<TableShape>();
        std::map<std::wstring, std::shared_ptr<TableShape>> groups;
        for (const alc::Group &g : c.groups) groups[g.id] = std::make_shared<TableShape>();
        for (const alc::Setting &s : c.settings) {
            if (s.group.empty()) settings->fields[s.name] = SettingShape(s);
            else if (const auto g = groups.find(s.group); g != groups.end()) g->second->fields[s.name] = SettingShape(s);
        }
        for (const auto &[id, g] : groups) settings->fields[id].table = g;
        roots_[L"Settings"].table = std::move(settings);
        auto feed = std::make_shared<TableShape>(), store = std::make_shared<TableShape>(), fetch = std::make_shared<TableShape>(),
             secret = std::make_shared<TableShape>();
        for (const alc::FeedModule &m : c.feed) {
            if (m.kind == alc::ModuleKind::Note) continue;
            if (m.kind != alc::ModuleKind::Secret) feed->fields[m.id] = ModuleShape(m);
            else (secret->fields[m.id] = ModuleShape(m)).what = L"Secret." + m.id;
        }
        for (const alc::Entry &e : c.store) store->fields[e.id] = EntryShape(e, L"Store." + e.id);
        for (const alc::Source &src : c.sources) {
            auto status = std::make_shared<TableShape>();
            status->object = L"Fetch." + src.id;
            const auto add = [&](const wchar_t *name, Shape s, const wchar_t *when) {
                s.nil = Nil::Can, s.what = L"Fetch." + src.id + L"." + name, s.when = when;
                status->fields[name] = std::move(s);
            };
            add(L"updated", NumberShape(), L"until it is first fetched");
            add(L"checked", NumberShape(), L"until it is first fetched");
            add(L"error", TextShape(), L"while fetching works");
            fetch->fields[src.id].table = std::move(status);
            if (src.variable) {
                Shape s = Unknown();
                s.nil = Nil::Can, s.what = src.id, s.when = L"until it is first fetched";
                roots_[src.id] = std::move(s);
            }
        }
        // A key neither <feed> nor <store> declares is warned of with the rest of the component's data.
        feed->open = store->open = true;
        roots_[L"Feed"].table = std::move(feed);
        roots_[L"Store"].table = std::move(store);
        roots_[L"Fetch"].table = std::move(fetch);
        roots_[L"Secret"].table = std::move(secret);
        for (const alc::Entry &e : c.vars) roots_[e.id] = EntryShape(e, e.id);
        for (const FieldSpec &f : kFields)
            if (!roots_.count(f.object)) roots_[f.object] = ObjectShape(f.object);
        Shape &pointer = roots_[L"Pointer"];
        pointer.nil = Nil::Can, pointer.what = L"Pointer", pointer.when = L"while the pointer is elsewhere";
    }

    void Run() {
        Numbers();
        Walk(c_.markup, {});
        Pictures();
    }

private:
    // --- where ---------------------------------------------------------------------------------------

    void Warn(const alc::WrittenAt &at, const std::wstring &message) {
        r_->AddAt(Severity::Warning, at.file.empty() ? L"component.alc" : at.file, at.line, at.column, message);
    }
    alc::WrittenAt PlaceOf(int expression) const {
        return expression >= 0 && (size_t)expression < written_.expressions.size() ? written_.expressions[expression] : alc::WrittenAt{};
    }

    // --- <number>s -----------------------------------------------------------------------------------

    // A <number> written without a step has a slider that moves by 1, and one without a range goes from 0 to
    // 100: no use for a share or a size, whose default then is not even on it.
    void Numbers() {
        for (const alc::Setting &s : c_.settings) {
            const auto it = written_.numbers.find(s.id);
            if (s.kind != alc::SettingKind::Number || it == written_.numbers.end()) continue;
            const alc::Written::Number &n = it->second;
            const std::wstring tag = L"<number id=\"" + s.name + L"\">";
            const double value = std::wcstod(s.fallback.c_str(), nullptr);
            const auto between = [](double from, double to) {
                const double steps = to - from;
                return std::fabs(steps - std::round(steps)) > 1e-9;
            };
            const bool shares = s.unit == L"percent";
            if (!n.min && !n.max && !n.step) {
                if (shares)
                    Warn(n.at, tag + L" has no range, so its slider goes from 0 to 100, which unit=\"percent\" shows as 10000%: write min=\"0\" "
                                     L"max=\"1\" step=\"0.01\"");
                else if (s.follows.empty() && between(0, value))
                    Warn(n.at, tag + L" has no range, so its slider goes from 0 to 100 in steps of 1 and cannot be put back to its default, " +
                                   s.fallback + L": write min, max and step, such as " + RangeFor(value));
            } else if (!n.step) {
                if (s.max - s.min <= 1)
                    Warn(n.at, tag + Format(L" goes from %g to %g in steps of 1, as it has no step: its slider has only its ends. Write a smaller "
                                            L"step, such as step=\"%g\"",
                                            s.min, s.max, (s.max - s.min) >= 0.5 ? 0.05 : 0.01));
                else if (s.follows.empty() && between(s.min, value))
                    Warn(n.at, tag + L" goes in steps of 1, as it has no step, and cannot be put back to its default, " + s.fallback +
                                   L": write a smaller step, such as step=\"0.05\"");
            }
        }
    }

    static std::wstring RangeFor(double value) {
        if (value > 0 && value < 1) return L"min=\"0\" max=\"1\" step=\"0.05\"";
        double top = 10;
        while (top < value * 2 && top < 1000) top *= 10;
        return Format(L"min=\"0\" max=\"%g\" step=\"%g\"", top, top / 100);
    }

    // --- pictures ------------------------------------------------------------------------------------

    void Named(const std::wstring &asset, const alc::WrittenAt &at) {
        if (!alc::IsImagePath(asset) || has_(asset) || !said_.insert(Format(L"%s:%d ", at.file.c_str(), at.line) + asset).second) return;
        Warn(at, asset + L" is not in the component's folder: nothing is drawn for it. The name is the file's own, in lowercase: put the "
                         L"picture in assets\\");
    }
    alc::WrittenAt LineOf(int line) const {
        return line > 0 && (size_t)line <= written_.lines.size() ? written_.lines[line - 1] : alc::WrittenAt{};
    }
    void Named(const std::vector<css::Declaration> &declarations) {
        for (const css::Declaration &d : declarations)
            for (const std::wstring &address : css::Urls(d.value)) Named(address, LineOf(d.line));
    }

    // The pictures of the component's own named outright: by an attribute, by words of an expression, by a
    // url() in a style.
    void Pictures() {
        Pictures(c_.markup);
        for (size_t i = 0; i < c_.expressions.size(); ++i)
            for (const expr::Node &n : c_.expressions[i].nodes())
                if (n.op == Op::Const && n.constant.type() == Value::Type::String) Named(n.constant.string(), PlaceOf((int)i));
        for (const css::Rule &rule : c_.sheet.rules) Named(rule.declarations);
        for (const css::Keyframes &k : c_.sheet.keyframes)
            for (const css::Keyframe &f : k.frames) Named(f.declarations);
    }
    void Pictures(const std::vector<alc::Node> &nodes) {
        for (const alc::Node &n : nodes) {
            for (const alc::Attribute &a : n.attributes) {
                if (a.kind != alc::Attribute::Kind::Literal) continue;
                if (a.name == L"src") Named(a.literal, LineOf(n.line));
                if (a.name == L"style")
                    for (const std::wstring &address : css::Urls(a.literal)) Named(address, LineOf(n.line));
            }
            Pictures(n.children);
            for (const auto &b : n.branches) Pictures(b);
            Pictures(n.otherwise);
        }
    }

    // --- walking the markup ----------------------------------------------------------------------------

    void Walk(const std::vector<alc::Node> &nodes, Facts facts) {
        const size_t mark = locals_.size();
        for (const alc::Node &n : nodes) {
            switch (n.kind) {
                case alc::Node::Kind::Element: Element(n, facts); break;
                case alc::Node::Kind::Text:
                    for (int e : n.expressions) Visit(e, facts);
                    break;
                case alc::Node::Kind::If: {
                    Facts rest = facts;
                    for (size_t i = 0; i < n.conditions.size() && i < n.branches.size(); ++i) {
                        Visit(n.conditions[i], rest);
                        Facts in = rest;
                        Learn(n.conditions[i], Want::Truthy, &in);
                        Walk(n.branches[i], std::move(in));
                        Learn(n.conditions[i], Want::Falsy, &rest);
                    }
                    Walk(n.otherwise, std::move(rest));
                    break;
                }
                case alc::Node::Kind::Each: {
                    const Shape list = Visit(n.expression, facts);
                    const size_t before = locals_.size();
                    Local item;
                    item.name = n.item;
                    item.key = n.item + L"#" + std::to_wstring(++made_);
                    item.shape = list.table && list.table->item ? *list.table->item : Unknown();
                    if (item.shape.nil == Nil::Can) item.shape.nil = Nil::Unknown;
                    locals_.push_back(std::move(item));
                    if (!n.index.empty()) locals_.push_back(Local{n.index, n.index + L"#" + std::to_wstring(++made_), -1, NumberShape()});
                    Facts in = facts;
                    Learn(n.expression, Want::Value, &in);  // what it goes round is there
                    Walk(n.children, std::move(in));
                    locals_.resize(before);
                    Walk(n.otherwise, facts);
                    break;
                }
                case alc::Node::Kind::Key:
                    Visit(n.expression, facts);
                    Walk(n.children, facts);
                    break;
                case alc::Node::Kind::Const:
                    Visit(n.expression, facts);
                    locals_.push_back(Local{n.item, n.item + L"#" + std::to_wstring(++made_), n.expression, {}});
                    break;
            }
        }
        locals_.resize(mark);
    }

    void Element(const alc::Node &n, const Facts &facts) {
        for (const alc::Attribute &a : n.attributes) {
            if (a.name == L"style" && a.kind == alc::Attribute::Kind::Template) {
                Style(a, facts);
                continue;
            }
            Each(a, [&](int e) { Visit(e, facts); });
        }
        for (const alc::Directive &d : n.directives) {
            if (!d.hasValue) continue;
            std::vector<Shape> shapes;
            Each(d.value, [&](int e) { shapes.push_back(Visit(e, facts)); });
            if (d.kind != alc::Directive::Kind::Style || d.value.kind == alc::Attribute::Kind::Literal) continue;
            std::wstring value;
            if (d.value.kind == alc::Attribute::Kind::Expression) {
                value = css::kPlaceholder;
            } else {
                for (size_t i = 0; i < d.value.texts.size(); ++i) {
                    value += d.value.texts[i];
                    if (i < d.value.expressions.size()) value += css::kPlaceholder;
                }
            }
            std::vector<int> expressions = d.value.expressions;
            if (d.value.kind == alc::Attribute::Kind::Expression) expressions = {d.value.expression};
            Declaration(d.value.name, value, expressions, shapes, false);
        }
        Walk(n.children, facts);
    }

    template <class F>
    static void Each(const alc::Attribute &a, const F &visit) {
        if (a.kind == alc::Attribute::Kind::Expression) visit(a.expression);
        else if (a.kind == alc::Attribute::Kind::Template)
            for (int e : a.expressions) visit(e);
    }

    // --- styles ------------------------------------------------------------------------------------------

    // A style="..." with expressions in it. One that has no value, or is true or false, loses the whole
    // attribute, whatever it is in; and so does a declaration that does not read.
    void Style(const alc::Attribute &a, const Facts &facts) {
        std::wstring text;
        std::vector<Shape> shapes;
        for (size_t i = 0; i < a.texts.size(); ++i) {
            text += a.texts[i];
            if (i >= a.expressions.size()) continue;
            text += css::kPlaceholder;
            shapes.push_back(Visit(a.expressions[i], facts));
        }
        std::vector<css::Declaration> declarations;
        css::Error error;
        if (!css::ParseDeclarations(text, 1, &declarations, &error)) return;
        size_t at = 0;
        for (const css::Declaration &d : declarations) {
            const size_t count = (size_t)std::count(d.value.begin(), d.value.end(), css::kPlaceholder);
            if (at + count > shapes.size()) return;
            const std::vector<int> expressions(a.expressions.begin() + at, a.expressions.begin() + at + count);
            const std::vector<Shape> here(shapes.begin() + at, shapes.begin() + at + count);
            at += count;
            bool missing = false;
            for (size_t i = 0; i < count; ++i) missing = Missing(d.property, d.value, expressions[i], here[i]) || missing;
            if (!missing) Declaration(d.property, d.value, expressions, here, true);
        }
    }

    const std::wstring &Source(int expression) const { return c_.expressions[expression].source(); }
    // An expression as a warning quotes it: cut short where it is long.
    std::wstring Quoted(int expression) const {
        std::wstring s(Trim(Source(expression)));
        if (s.size() > 60) s = s.substr(0, 57) + L"...";
        return L"{" + s + L"}";
    }

    bool Missing(const std::wstring &property, const std::wstring &value, int expression, const Shape &s) {
        const std::wstring source(Trim(Source(expression)));
        const bool table = s.table && !s.unknown && !s.number && !s.text && !s.font && s.constants.empty();
        if (table) {
            Warn(PlaceOf(expression), Quoted(expression) + L" is a table, not a value, and then " + kWhole + L". Write one of its fields" +
                                          Fields(*s.table));
            return true;
        }
        if (s.nil != Nil::Can) return false;
        std::wstring said = Quoted(expression);
        if (!s.what.empty() && s.what != source) said += L": " + s.what;
        said += s.when.empty() ? L" can have no value (nil)" : L" has no value (nil) " + s.when;
        said += L", and then " + std::wstring(kWhole) + L". ";
        // A value in its place, where one can be told: words may be anything.
        const bool number = s.number || (!s.constants.empty() && s.constants[0].type() == Value::Type::Number);
        const std::wstring instead = number                                                       ? L"0"
                                     : value.size() != 1                                          ? L""
                                     : css::IsValue(property, L"#FFFFFF")                         ? L"\"#FFFFFF\""
                                     : css::IsValue(property, L"none")                            ? L"\"none\""
                                                                                                  : L"";
        const std::wstring shown = source.size() <= 40 ? source : L"...";
        const bool custom = property.compare(0, 2, L"--") == 0;
        if (!instead.empty() || custom) said += L"Give it a value for then: {" + shown + L" or " + (instead.empty() ? L"\"...\"" : instead) + L"}";
        // Apart, it loses only its own declaration: what .. joins to nil is nil.
        if (!custom) {
            std::wstring apart = L"...";
            if (std::count(value.begin(), value.end(), css::kPlaceholder) == 1 && value.find(L'"') == std::wstring::npos) {
                const size_t at = value.find(css::kPlaceholder);
                const bool path = source.find_first_of(L" ()") == std::wstring::npos;
                apart = path || value.size() == 1 ? shown : L"(" + shown + L")";
                if (at > 0) apart = L"\"" + value.substr(0, at) + L"\" .. " + apart;
                if (at + 1 < value.size()) apart += L" .. \"" + value.substr(at + 1) + L"\"";
            }
            said += (instead.empty() ? L"Write it apart" : L", or write it apart") + std::wstring(L", so that only ") + property +
                    L" is left out: style:" + property + L"={" + apart + L"}";
        }
        Warn(PlaceOf(expression), said);
        return true;
    }

    // What a value that does not read costs in a style="...".
    static constexpr const wchar_t *kWhole = L"the whole style=\"...\" is left out, its other declarations too";

    static std::wstring Fields(const TableShape &t) {
        std::wstring list;
        for (const auto &[name, field] : t.fields) list += (list.empty() ? L": " : L", ") + name;
        return list;
    }

    // A value an expression may give, as words, and which of its kinds it is.
    struct Sample {
        enum Kind { AnyNumber, Number, Words, Switch, Font, kKinds } kind;
        std::wstring text;
    };
    // The name an imported font file goes by: the SHA-256 of its bytes, which may begin with a digit.
    static constexpr const wchar_t *kFontFile = L"0f3a5c7e9b1d2f4a6c8e0b1d3f5a7c9e1b2d4f6a8c0e1b3d5f7a9c1e2b4d6f8a";

    // `property: value`, its expressions standing as kPlaceholder: whether each kind of value they may give
    // is one it takes, with some value of the others'. `whole` when one it does not take loses a whole
    // style="...", rather than this declaration alone (style:property).
    void Declaration(const std::wstring &property, const std::wstring &value, const std::vector<int> &expressions, const std::vector<Shape> &shapes,
                     bool whole) {
        if (expressions.empty() || property.compare(0, 2, L"--") == 0) return;
        std::vector<std::vector<Sample>> samples;
        size_t product = 1;
        for (const Shape &s : shapes) {
            if (s.unknown || s.text || s.table) return;  // it may be anything the declaration takes
            std::vector<Sample> list;
            // Never 0, which is a length without a unit.
            if (s.number)
                for (const wchar_t *n : {L"1", L"0.5", L"45", L"400"}) list.push_back({Sample::AnyNumber, n});
            for (const Value &v : s.constants) {
                const bool zero = v.type() == Value::Type::Number && v.number() == 0;
                list.push_back({v.type() == Value::Type::Boolean           ? Sample::Switch
                                : v.type() == Value::Type::Number && !zero ? Sample::Number
                                                                           : Sample::Words,
                                expr::ToText(v)});
            }
            if (s.font) list.push_back({Sample::Font, kFontFile});
            if (list.empty()) return;
            product *= list.size();
            if (product > 4096) return;
            samples.push_back(std::move(list));
        }
        std::vector<std::vector<bool>> has(samples.size(), std::vector<bool>(Sample::kKinds)), holds = has;
        for (size_t i = 0; i < samples.size(); ++i)
            for (const Sample &s : samples[i]) has[i][s.kind] = true;
        std::wstring why;
        const auto fill = [&](const std::vector<size_t> &pick, const std::wstring &after = L"", size_t which = 0) {
            std::wstring out;
            size_t k = 0;
            for (wchar_t c : value) {
                if (c != css::kPlaceholder) {
                    out += c;
                    continue;
                }
                out += samples[k][pick[k]].text;
                if (k++ == which) out += after;
            }
            return out;
        };
        std::vector<size_t> pick(samples.size());
        bool any = false;
        for (size_t n = 0; n < product; ++n) {
            size_t rest = n;
            for (size_t i = 0; i < samples.size(); ++i) pick[i] = rest % samples[i].size(), rest /= samples[i].size();
            std::wstring said;
            if (!css::IsValue(property, fill(pick), &said)) {
                if (why.empty()) why = said;
                continue;
            }
            any = true;
            for (size_t i = 0; i < samples.size(); ++i) holds[i][samples[i][pick[i]].kind] = true;
        }
        const std::wstring lost = L", and then " + (whole ? std::wstring(kWhole) : property + L" is left out");
        std::wstring written;  // the declaration, as written
        size_t k = 0;
        for (wchar_t c : value) {
            if (c == css::kPlaceholder) written += Quoted(expressions[k++]);
            else written += c;
        }
        for (size_t i = 0; i < samples.size(); ++i) {
            const alc::WrittenAt at = PlaceOf(expressions[i]);
            for (const Sample::Kind kind : {Sample::AnyNumber, Sample::Number}) {
                if (!has[i][kind] || holds[i][kind]) continue;
                // Whether a unit after it makes it one the property takes.
                std::wstring unit;
                for (const wchar_t *u : {L"rem", L"deg", L"s", L"%"}) {
                    for (size_t n = 0; n < product && unit.empty(); ++n) {
                        size_t rest = n;
                        for (size_t j = 0; j < samples.size(); ++j) pick[j] = rest % samples[j].size(), rest /= samples[j].size();
                        if (samples[i][pick[i]].kind == kind && css::IsValue(property, fill(pick, u, i))) unit = u;
                    }
                    if (!unit.empty()) break;
                }
                if (unit.empty()) continue;
                const std::wstring about = unit == L"rem" ? L" (rem is the panel's size; em, px, % and vh are units too)"
                                           : unit == L"deg" ? L" (degrees)"
                                           : unit == L"s"   ? L" (seconds)"
                                                            : L"";
                std::wstring mended;
                if (value.size() == 1 && kind == Sample::AnyNumber)
                    mended = whole ? property + L": " + Quoted(expressions[i]) + unit : L"style:" + property + L"=\"" + Quoted(expressions[i]) + unit + L"\"";
                else
                    mended = unit + (kind == Sample::AnyNumber ? L" after " + Quoted(expressions[i]) : L" after the number in quotes, such as \"1" + unit + L"\"");
                Warn(at, (whole ? property + L": " + written : L"style:" + property + L"={" + std::wstring(Trim(Source(expressions[i]))) + L"}") +
                             L" gives a number without a unit, which " + property + L" does not take" + lost + L". Write the unit: " + mended + about);
                return;
            }
            if (has[i][Sample::Switch] && !holds[i][Sample::Switch]) {
                // `x and 0.5` is false while x is; a switch by itself is either.
                const bool either = std::count_if(shapes[i].constants.begin(), shapes[i].constants.end(),
                                                  [](const Value &v) { return v.type() == Value::Type::Boolean; }) > 1;
                const std::wstring source(Trim(Source(expressions[i])));
                const std::wstring shown = source.size() <= 40 ? source : L"...";
                Warn(at, Quoted(expressions[i]) + (either ? L" is true or false" : L" can be false") + L", which " + property + L" does not take" +
                             lost + (either ? L". Choose a value for each: {" + shown + L" and a or b}" : L". Give it a value for then: {" + shown + L" or a}"));
                return;
            }
            if (has[i][Sample::Font] && !holds[i][Sample::Font] && Takes(property, value, samples, i, L"Arial")) {
                Warn(at, property + L": " + written + L" needs quotes around the font's name: an imported font file goes by a name that may begin "
                                                      L"with a digit, which CSS takes only in quotes" +
                             lost + L". Write " +
                             (whole ? property + L": '" + Quoted(expressions[i]) + L"' (or \" where the attribute is written in ')"
                                    : L"style:" + property + L"={'\"' .. " + std::wstring(Trim(Source(expressions[i]))) + L" .. '\"'}"));
                return;
            }
        }
        if (any) return;
        Warn(PlaceOf(expressions[0]), property + L": " + written + L" is never a value " + property + L" takes" + (why.empty() ? L"" : L" (" + why + L")") + lost);
    }

    // Whether the declaration reads with `words` for expression `which`, and some value of the others'.
    static bool Takes(const std::wstring &property, const std::wstring &value, const std::vector<std::vector<Sample>> &samples, size_t which,
                      const std::wstring &words) {
        size_t product = 1;
        for (const auto &s : samples) product *= s.size();
        for (size_t n = 0; n < product; ++n) {
            std::wstring out;
            size_t k = 0, rest = n;
            for (wchar_t c : value) {
                if (c != css::kPlaceholder) {
                    out += c;
                    continue;
                }
                out += k == which ? words : samples[k][rest % samples[k].size()].text;
                rest /= samples[k++].size();
            }
            if (css::IsValue(property, out)) return true;
        }
        return false;
    }

    // --- expressions ---------------------------------------------------------------------------------------

    // What the expression gives where it is written, with a word about each field in it that is not there.
    Shape Visit(int index, const Facts &facts) {
        if (index < 0 || (size_t)index >= c_.expressions.size()) return Unknown();
        const expr::Expression &e = c_.expressions[index];
        visiting_ = index;
        Shape s = Unknown();
        if (e.mode() == expr::Mode::Action) {
            for (int arg : e.args()) Infer(e, arg, locals_.size(), facts);
        } else {
            s = Infer(e, e.root(), locals_.size(), facts);
        }
        visiting_ = -1;
        return s;
    }

    const Local *FindLocal(const std::wstring &name, size_t seen, size_t *place) const {
        for (size_t i = seen; i-- > 0;)
            if (locals_[i].name == name) {
                *place = i;
                return &locals_[i];
            }
        return nullptr;
    }

    // The path a node names, its root by the key of the local it is: one path, one fact. A {@const} that is
    // itself a path is that path.
    bool PathOf(const expr::Expression &e, int index, size_t seen, std::wstring *out) const {
        const expr::Node &n = e.nodes()[index];
        if (n.op == Op::Name) {
            size_t place = 0;
            const Local *local = FindLocal(n.name, seen, &place);
            if (!local) {
                *out = n.name;
                return true;
            }
            if (local->expression >= 0) {
                const expr::Expression &value = c_.expressions[local->expression];
                if (PathOf(value, value.root(), place, out)) return true;
            }
            *out = local->key;
            return true;
        }
        if (n.op != Op::Index) return false;
        const expr::Node &key = e.nodes()[n.b];
        if (key.op != Op::Const || key.constant.type() != Value::Type::String || !PathOf(e, n.a, seen, out)) return false;
        *out += L"." + key.constant.string();
        return true;
    }

    // The nodes' words, for a warning: a path as the author wrote it.
    static std::wstring Words(const expr::Expression &e, int index) {
        const expr::Node &n = e.nodes()[index];
        if (n.op == Op::Name) return n.name;
        if (n.op == Op::Index && e.nodes()[n.b].op == Op::Const) return Words(e, n.a) + L"." + expr::ToText(e.nodes()[n.b].constant);
        if (n.op == Op::Call && n.builtin == Builtin::TimeAt) return L"Time.at(...)";
        return L"it";
    }

    // `seen`: how many of locals_ the expression sees, those written before it.
    Shape Infer(const expr::Expression &e, int index, size_t seen, const Facts &facts) {
        if (index < 0 || ++depth_ > 400) return Unknown();
        Shape s = Inferred(e, index, seen, facts);
        --depth_;
        if (s.nil != Nil::Never) {
            std::wstring path;
            if (PathOf(e, index, seen, &path) && facts.count(path)) s.nil = Nil::Never;
        }
        return s;
    }

    Shape Inferred(const expr::Expression &e, int index, size_t seen, const Facts &facts) {
        const expr::Node &n = e.nodes()[index];
        const auto infer = [&](int i) { return Infer(e, i, seen, facts); };
        switch (n.op) {
            case Op::Const: return Constant(n.constant);
            case Op::Name: {
                size_t place = 0;
                if (const Local *local = FindLocal(n.name, seen, &place)) {
                    if (local->expression < 0) return local->shape;
                    // Once for each set of facts: {@const}s that name one another several times over would
                    // otherwise be worked out twice as often with each step.
                    const std::pair<std::wstring, Facts> known(local->key, facts);
                    if (const auto it = inferred_.find(known); it != inferred_.end()) return it->second;
                    const int visiting = visiting_;
                    visiting_ = -1;  // what is wrong in it is said where it is written
                    const expr::Expression &value = c_.expressions[local->expression];
                    Shape s = Infer(value, value.root(), place, facts);
                    visiting_ = visiting;
                    inferred_[known] = s;
                    return s;
                }
                const auto root = roots_.find(n.name);
                return root != roots_.end() ? root->second : Unknown();
            }
            case Op::Index: return Field(e, n, seen, facts);
            case Op::UserCall: return Unknown();
            case Op::Table: {
                auto t = std::make_shared<TableShape>();
                for (size_t i = 0; i < n.items.size(); ++i) {
                    Shape item = infer(n.items[i]);
                    if (!n.keys[i].empty()) t->fields[n.keys[i]] = std::move(item);
                    else t->item = std::make_shared<Shape>(t->item ? Either(*t->item, item) : std::move(item));
                }
                Shape s;
                s.table = std::move(t);
                return s;
            }
            case Op::Not: infer(n.a); return SwitchShape();
            case Op::Eq: case Op::Ne: infer(n.a), infer(n.b); return SwitchShape();
            case Op::Lt: case Op::Le: case Op::Gt: case Op::Ge: {
                Shape s = SwitchShape();
                TakeNil(&s, infer(n.a));
                TakeNil(&s, infer(n.b));
                return s;
            }
            case Op::And: {
                const Shape left = infer(n.a);
                Facts in = facts;
                learned_.clear();
                Learn(e, n.a, seen, Want::Truthy, &in);
                const Shape right = Infer(e, n.b, seen, in);
                return Either(Falsy(left), right);
            }
            case Op::Or: {
                const Shape left = infer(n.a);
                Facts in = facts;
                learned_.clear();
                Learn(e, n.a, seen, Want::Falsy, &in);
                const Shape right = Infer(e, n.b, seen, in);
                return MayFail(left) ? Either(Truthy(left), right) : left;
            }
            case Op::Concat: return Joined(infer(n.a), infer(n.b));
            case Op::Neg: case Op::Len: {
                const Shape of = infer(n.a);
                Shape s = NumberShape();
                if (n.op == Op::Neg && of.constants.size() == 1 && Only(of) && of.constants[0].type() == Value::Type::Number)
                    s = Constant(Value::Number(-of.constants[0].number()));
                TakeNil(&s, of);
                return s;
            }
            case Op::Call: return Called(e, n, seen, facts);
            default: {  // arithmetic
                Shape s = NumberShape();
                TakeNil(&s, infer(n.a));
                TakeNil(&s, infer(n.b));
                return s;
            }
        }
    }

    // Whether `s` is only its constants, and whether it may be nil or false.
    static bool Only(const Shape &s) { return !s.unknown && !s.number && !s.text && !s.font && !s.table; }
    static bool MayFail(const Shape &s) { return s.nil != Nil::Never || std::any_of(s.constants.begin(), s.constants.end(), IsFalse); }

    static Shape Joined(const Shape &a, const Shape &b) {
        Shape s;
        TakeNil(&s, a);
        TakeNil(&s, b);
        // True, false and tables are not joined to words: it is nil.
        for (const Shape *part : {&a, &b})
            if (!part->unknown && (part->table || std::any_of(part->constants.begin(), part->constants.end(),
                                                              [](const Value &v) { return v.type() == Value::Type::Boolean; })))
                s.nil = Nil::Can;
        if (Only(a) && Only(b) && a.constants.size() * b.constants.size() <= kMaxConstants) {
            for (const Value &x : a.constants)
                for (const Value &y : b.constants)
                    if (x.type() != Value::Type::Boolean && y.type() != Value::Type::Boolean)
                        AddConstant(&s, Value::String(expr::ToText(x) + expr::ToText(y)));
        } else {
            s.text = true;
        }
        return s;
    }

    Shape Called(const expr::Expression &e, const expr::Node &n, size_t seen, const Facts &facts) {
        std::vector<Shape> args;
        for (int item : n.items) args.push_back(Infer(e, item, seen, facts));
        Shape s;
        switch (n.builtin) {
            case Builtin::Tween: case Builtin::Spring: return args.empty() ? Unknown() : args[0];
            case Builtin::TimeAt:
                s = roots_[L"Time.at()"];
                s.nil = Nil::Unknown;  // nil for a zone Windows does not know
                return s;
            case Builtin::TimeFormat:
                // Letters that are no field are shown as they are: seldom what was meant.
                if (!n.items.empty() && e.nodes()[n.items[0]].op == Op::Const && e.nodes()[n.items[0]].constant.type() == Value::Type::String)
                    for (const std::wstring &run : timeformat::Unknown(e.nodes()[n.items[0]].constant.string()))
                        if (said_.insert(std::to_wstring(visiting_) + L" format " + run).second)
                            Warn(PlaceOf(visiting_), L"Time.format does not know " + run + L" and shows it as it is written: the fields are yyyy yy MMMM MMM MM M dd d EEEE EEE HH H hh h mm m ss s a, "
                                L"and words go in single quotes");
                s = TextShape();
                s.nil = Nil::Unknown;  // nil without a date in the clock settings, or for a zone Windows does not know
                return s;
            case Builtin::ToString: return TextShape();
            case Builtin::Translate: s = TextShape(); break;
            case Builtin::Upper: case Builtin::Lower: case Builtin::Sub: s = TextShape(); break;
            case Builtin::Format: {
                // %s shows nil as nothing; the numbers' conversions give nil for it.
                s = TextShape();
                const std::wstring format = !args.empty() && args[0].constants.size() == 1 ? expr::ToText(args[0].constants[0]) : L"";
                size_t next = 1;
                for (size_t i = 0; i + 1 < format.size(); ++i) {
                    if (format[i] != L'%') continue;
                    if (format[++i] == L'%') continue;
                    while (i < format.size() && !iswalpha(format[i])) ++i;
                    if (next < args.size() && i < format.size() && format[i] != L's') TakeNil(&s, args[next]);
                    ++next;
                }
                return s;
            }
            case Builtin::ToNumber:
                s = NumberShape();
                if (!args.empty() && (args[0].text || args[0].unknown || !args[0].constants.empty())) s.nil = Nil::Unknown;
                break;
            case Builtin::Days: s = NumberShape(); if (!args.empty() && args[0].text) s.nil = Nil::Unknown; break;
            default: s = NumberShape(); break;
        }
        for (const Shape &a : args) TakeNil(&s, a);
        return s;
    }

    // object.field, or object[key].
    Shape Field(const expr::Expression &e, const expr::Node &n, size_t seen, const Facts &facts) {
        const Shape object = Infer(e, n.a, seen, facts);
        const expr::Node &key = e.nodes()[n.b];
        if (key.op != Op::Const || key.constant.type() != Value::Type::String) {
            Infer(e, n.b, seen, facts);
            if (!object.table || !object.table->item) return Unknown();
            Shape s = *object.table->item;
            if (s.nil == Nil::Never) s.nil = Nil::Unknown;  // past the end of the list
            return s;
        }
        const std::wstring &name = key.constant.string();
        Shape s;
        if (object.unknown || !object.table) {
            s = Unknown();
        } else if (const auto f = object.table->fields.find(name); f != object.table->fields.end()) {
            s = f->second;
        } else if (!object.table->object.empty()) {
            if (visiting_ >= 0 && !(object.table->object == L"Time" && name == L"at")) NoField(e, n, *object.table, name);
            s = Unknown();
        } else {
            s = Unknown();
            if (!object.table->open && !object.table->item) s.nil = Nil::Can;
        }
        // A field of nothing is nil, for the same reason.
        if (object.nil == Nil::Can) {
            s.nil = Nil::Can;
            s.what = object.what, s.when = object.when;
        }
        return s;
    }

    void NoField(const expr::Expression &e, const expr::Node &n, const TableShape &t, const std::wstring &name) {
        const std::wstring path = Words(e, n.a) + L"." + name;
        if (!said_.insert(std::to_wstring(visiting_) + L" " + path).second) return;
        std::wstring near_;
        size_t best = 3;
        for (const auto &[field, shape] : t.fields) {
            std::wstring x = field, y = name;
            for (wchar_t &c : x) c = (wchar_t)towlower(c);
            for (wchar_t &c : y) c = (wchar_t)towlower(c);
            const size_t d = WordDistance(x, y);
            if (d < best && d < name.size()) best = d, near_ = field;
        }
        std::wstring said = path + L": " + (t.object == L"a place" ? std::wstring(L"a place") : Words(e, n.a)) + L" has no field " + name +
                            L", so this is always empty (nil). ";
        if (!near_.empty()) said += L"Did you mean " + Words(e, n.a) + L"." + near_ + L"? It has";
        else said += L"It has";
        Warn(PlaceOf(visiting_), said + Fields(t).substr(1));
    }

    // --- what a condition says -----------------------------------------------------------------------------

    enum class Want { Truthy, Falsy, Value };  // it holds; it does not; it has a value, true or not

    void Learn(int index, Want want, Facts *out) {
        if (index < 0 || (size_t)index >= c_.expressions.size()) return;
        const expr::Expression &e = c_.expressions[index];
        learned_.clear();
        Learn(e, e.root(), locals_.size(), want, out);
    }

    // Adds to `out` the paths that have a value when node `index` is as `want` says.
    void Learn(const expr::Expression &e, int index, size_t seen, Want want, Facts *out) {
        const expr::Node &n = e.nodes()[index];
        const auto learn = [&](int i, Want w) { Learn(e, i, seen, w, out); };
        switch (n.op) {
            case Op::Name: case Op::Index: {
                size_t place = 0;
                if (const Local *local = n.op == Op::Name ? FindLocal(n.name, seen, &place) : nullptr;
                    local && local->expression >= 0 && learned_.emplace(local->key, want).second) {
                    const expr::Expression &value = c_.expressions[local->expression];
                    Learn(value, value.root(), place, want, out);
                }
                if (want == Want::Falsy) return;
                std::wstring path;
                if (PathOf(e, index, seen, &path)) out->insert(path);
                if (n.op == Op::Index) learn(n.a, Want::Value);
                return;
            }
            case Op::Not:
                if (want != Want::Value) learn(n.a, want == Want::Truthy ? Want::Falsy : Want::Truthy);
                return;
            case Op::And:
                if (want == Want::Truthy) learn(n.a, want), learn(n.b, want);
                return;
            case Op::Or:
                if (want == Want::Falsy) learn(n.a, want), learn(n.b, want);
                return;
            case Op::Eq: case Op::Ne: case Op::Lt: case Op::Le: case Op::Gt: case Op::Ge: Compared(e, n, seen, want, out); return;
            case Op::Const: case Op::Table: case Op::UserCall: return;
            case Op::Call:
                if (want == Want::Falsy) return;
                if (n.builtin == Builtin::Tween || n.builtin == Builtin::Spring) return learn(n.items[0], want);
                if (n.builtin == Builtin::ToString || n.builtin == Builtin::Format || n.builtin == Builtin::Translate) return;
                for (int item : n.items) learn(item, Want::Value);
                return;
            default:  // arithmetic, .. and #: nil when any of it is
                if (want == Want::Falsy) return;
                learn(n.a, Want::Value);
                if (n.b >= 0) learn(n.b, Want::Value);
                return;
        }
    }

    void Compared(const expr::Expression &e, const expr::Node &n, size_t seen, Want want, Facts *out) {
        const bool order = n.op != Op::Eq && n.op != Op::Ne;
        const bool holds = want == Want::Truthy;
        for (const auto &[one, other] : {std::pair(n.a, n.b), std::pair(n.b, n.a)}) {
            const expr::Node &x = e.nodes()[one], &y = e.nodes()[other];
            const bool constant = y.op == Op::Const;
            // `x > 1` has a value only when x has; `x == 1` holds only when x has, `x ~= nil` too.
            if (order) {
                if (want != Want::Falsy) Learn(e, one, seen, Want::Value, out);
            } else if (want != Want::Value) {
                const bool same = (n.op == Op::Eq) == holds;  // the two are the same
                if (constant && (same ? !y.constant.nil() : y.constant.nil())) Learn(e, one, seen, Want::Value, out);
            }
            // `(x or 0) > 0` and `(x or "") ~= ""`: where what stands in for x would not do, it is x.
            if (want == Want::Value || !constant || x.op != Op::Or || e.nodes()[x.b].op != Op::Const) continue;
            const Value &instead = e.nodes()[x.b].constant;
            std::optional<bool> would;
            if (!order) {
                would = (instead == y.constant) == (n.op == Op::Eq);
            } else if (instead.type() == Value::Type::Number && y.constant.type() == Value::Type::Number) {
                double a = instead.number(), b = y.constant.number();
                if (one != n.a) std::swap(a, b);
                would = n.op == Op::Lt ? a < b : n.op == Op::Le ? a <= b : n.op == Op::Gt ? a > b : a >= b;
            }
            if (would && *would != holds) Learn(e, x.a, seen, Want::Truthy, out);
        }
    }

    const alc::Component &c_;
    const alc::Written &written_;
    const std::function<bool(const std::wstring &)> &has_;
    Report *r_;
    std::map<std::wstring, Shape> roots_;
    std::vector<Local> locals_;
    std::map<std::pair<std::wstring, Facts>, Shape> inferred_;  // {@const}s worked out, by their keys and the facts
    std::set<std::pair<std::wstring, Want>> learned_;           // those gone through for one condition
    int made_ = 0;       // locals so far
    int visiting_ = -1;  // the expression whose missing fields are warned of, while there is one
    int depth_ = 0;
    std::set<std::wstring> said_;
};

}  // namespace

size_t WordDistance(const std::wstring &a, const std::wstring &b) {
    std::vector<size_t> row(b.size() + 1);
    for (size_t j = 0; j <= b.size(); ++j) row[j] = j;
    for (size_t i = 1; i <= a.size(); ++i) {
        size_t diagonal = row[0];
        row[0] = i;
        for (size_t j = 1; j <= b.size(); ++j) {
            const size_t above = row[j];
            row[j] = std::min({row[j] + 1, row[j - 1] + 1, diagonal + (a[i - 1] == b[j - 1] ? 0 : 1)});
            diagonal = above;
        }
    }
    return row[b.size()];
}

void FindSlips(const alc::Component &c, const alc::Written &written, const std::function<bool(const std::wstring &)> &has, Report *r) {
    Slips(c, written, has, r).Run();
}

std::vector<std::wstring> ObjectNames() {
    std::vector<std::wstring> names;
    for (const FieldSpec &f : kFields)
        if (std::find(names.begin(), names.end(), f.object) == names.end()) names.push_back(f.object);
    return names;
}

std::vector<std::wstring> FieldsOf(const std::wstring &object) {
    std::vector<std::wstring> names;
    for (const FieldSpec &f : kFields)
        if (object == f.object) names.push_back(f.name);
    return names;
}

}  // namespace animelogon::checker
