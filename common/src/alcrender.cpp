#include "animelogon/alcrender.h"

#include <algorithm>
#include <cmath>
#include <cwchar>

#include "animelogon/bitmap.h"
#include "animelogon/secure.h"
#include <functional>
#include <utility>
#include <vector>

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
        if (b.secondsLeft >= 0) Put(battery, L"seconds_left", Value::Number(b.secondsLeft));
        Put(battery, L"saver", Value::Boolean(b.saver));
    }
    Put(battery, L"state", State(L"battery.state", m));
    Put(battery, L"remaining", Filled(L"battery.remaining", m));
    Put(battery, L"remaining_long", Filled(L"battery.remaining.long", m));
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
    Put(media, L"position_text", Filled(L"media.position", m));
    Put(media, L"duration_text", Filled(L"media.duration", m));
    Put(media, L"glyph", Filled(L"media.glyph", m));
    Put(media, L"status", Filled(L"media.status", m));
    return TableOf(std::move(media));
}

Value SessionTable(const Moment &m) {
    expr::Table session;
    Put(session, L"state", Value::String(m.locked ? L"locked" : L"startup"));
    if (m.locked) Put(session, L"user", Words(m.user));
    return TableOf(std::move(session));
}

// The root names, as one moment gives them.
class Roots : public expr::Scope {
public:
    Roots(const Moment &m, const Value &settings) {
        roots_[L"time"] = TimeTable(m);
        roots_[L"battery"] = BatteryTable(m);
        roots_[L"power"] = PowerTable(m);
        roots_[L"media"] = MediaTable(m);
        roots_[L"session"] = SessionTable(m);
        roots_[L"settings"] = settings;
        roots_[L"store"] = TableOf({});
        roots_[L"public"] = TableOf({});
        roots_[L"system"] = TableOf({});
        expr::Table service;
        service.fields[L"ready"] = Value::Boolean(false);
        roots_[L"service"] = TableOf(std::move(service));
    }

    bool Lookup(std::wstring_view name, Value *out) const override {
        const auto it = roots_.find(name);
        if (it == roots_.end()) return false;
        *out = it->second;
        return true;
    }

private:
    std::map<std::wstring, Value, std::less<>> roots_;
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

class Renderer {
public:
    explicit Renderer(const Component &c) : c_(c) { budget_.steps = kRenderSteps; }

    skin::Resolved Run(const expr::Scope &roots) {
        Walk(c_.markup, roots, [&](const Node &n, const expr::Scope &scope) {
            if (n.kind == Node::Kind::Element && n.name == L"panel") Panel(n, scope);
        });
        return std::move(out_);
    }

private:
    using Visit = std::function<void(const Node &, const expr::Scope &)>;

    bool Spent() const { return budget_.exhausted; }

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
                    Walk(n.children, item, visit);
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

    skin::Evaluated Attributes(const Node &n, const expr::Scope &scope, const wchar_t *skip = nullptr) {
        skin::Evaluated out;
        for (const Attribute &a : n.attributes) {
            if (skip && a.name == skip) continue;
            std::wstring v;
            if (Text(a, scope, &v)) out.emplace_back(a.name, std::move(v));
        }
        return out;
    }

    void Panel(const Node &n, const expr::Scope &scope) {
        if (out_.panels.size() >= kMaxPanels) return;
        skin::Panel panel;
        skin::ReadPanel(Attributes(n, scope), &panel);
        // Inline elements written straight in the panel, one after another, share a line.
        skin::Line *open = nullptr;
        Walk(n.children, scope, [&](const Node &child, const expr::Scope &s) {
            if (child.kind != Node::Kind::Element) return;
            if (child.name == L"line") {
                open = nullptr;
                if (panel.lines.size() >= kMaxLines) return;
                skin::Line line;
                skin::ReadLine(Attributes(child, s), &line);
                Walk(child.children, s, [&](const Node &item, const expr::Scope &is) { Inline(item, is, &line); });
                panel.lines.push_back(std::move(line));
            } else if (child.name == L"shadow") {
                open = nullptr;
                if (panel.shadows.size() >= skin::kMaxShadows) return;
                skin::Shadow shadow;
                skin::ReadShadow(Attributes(child, s), &shadow);
                panel.shadows.push_back(shadow);
            } else if (child.name == L"backdrop") {
                open = nullptr;
                skin::ReadBackdrop(Attributes(child, s), &panel);
            } else {
                if (!open) {
                    if (panel.lines.size() >= kMaxLines) return;
                    panel.lines.emplace_back();
                    open = &panel.lines.back();
                }
                Inline(child, s, open);
            }
        });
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

    void Inline(const Node &n, const expr::Scope &scope, skin::Line *line) {
        if (n.kind != Node::Kind::Element) return;
        if (n.name == L"button") {
            // Pressing comes later; what a button shows is drawn in the line meanwhile.
            Walk(n.children, scope, [&](const Node &item, const expr::Scope &s) { Inline(item, s, line); });
            return;
        }
        const bool text = n.name == L"text", bar = n.name == L"bar", spectrum = n.name == L"spectrum";
        const bool image = n.name == L"image", shape = n.name == L"shape";
        if ((!text && !bar && !spectrum && !image && !shape) || line->texts.size() >= kMaxItems) return;
        skin::Text t;
        skin::ReadText(n.name, Attributes(n, scope, bar ? L"value" : nullptr), &t);
        t.literal = true;
        size_t count = 1;
        for (const skin::Text &other : line->texts)
            count += other.bar == bar && other.spectrum == spectrum && other.image == image && other.shape == shape;
        t.name = (spectrum ? L"a" : bar ? L"r" : image ? L"i" : shape ? L"s" : L"t") + std::to_wstring(count);
        if (text) Content(n.children, scope, &t.value);
        if (bar) {
            t.fraction = -1.0f;
            if (const Attribute *a = n.Find(L"value")) {
                std::wstring v;
                double f = 0.0;
                if (Text(*a, scope, &v) && !v.empty()) {
                    wchar_t *end = nullptr;
                    f = std::wcstod(v.c_str(), &end);
                    if (end == v.c_str() + v.size() && std::isfinite(f)) t.fraction = (float)std::clamp(f, 0.0, 1.0);
                }
            }
        }
        line->texts.push_back(std::move(t));
    }

    const Component &c_;
    expr::Budget budget_;
    skin::Resolved out_;
};

// What the markup reads, from the paths of its expressions.
Reads ReadsOf(const Component &c) {
    Reads r;
    auto starts = [](const std::wstring &path, const wchar_t *prefix) {
        const size_t n = wcslen(prefix);
        return path.compare(0, n, prefix) == 0 && (path.size() == n || path[n] == L'.');
    };
    for (const expr::Expression &e : c.expressions)
        for (const std::wstring &path : e.paths()) {
            if (path == L"time" || starts(path, L"time.second")) r.seconds = true;
            if (starts(path, L"battery") || starts(path, L"power")) r.battery = true;
            if (starts(path, L"media")) {
                r.media = true;
                if (path == L"media" || starts(path, L"media.position") || starts(path, L"media.progress") ||
                    starts(path, L"media.position_text"))
                    r.playback = true;
            }
            if (starts(path, L"session")) r.session = true;
        }
    std::function<void(const std::vector<Node> &)> scan = [&](const std::vector<Node> &nodes) {
        for (const Node &n : nodes) {
            if (n.kind == Node::Kind::Element && n.name == L"spectrum") r.audio = true;
            scan(n.children);
            for (const auto &b : n.branches) scan(b);
            scan(n.otherwise);
        }
    };
    scan(c.markup);
    return r;
}

}  // namespace

namespace {

class Folder : public Images {
public:
    explicit Folder(std::wstring dir) : dir_(std::move(dir)) {}

    bool Load(const std::wstring &asset, int *width, int *height, std::vector<uint8_t> *bgra) const override {
        const std::wstring path = ImageFile(dir_, asset);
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
    expr::Table settings;
    for (const Setting &s : component_->settings) {
        const auto it = values.find(s.id);
        settings.fields[s.id] = ValueOf(s, it == values.end() ? nullptr : &it->second);
    }
    settings_ = TableOf(std::move(settings));
    reads_ = ReadsOf(*component_);
}

skin::Resolved Instance::Render(const Moment &moment) const {
    const Roots roots(moment, settings_);
    return Renderer(*component_).Run(roots);
}

}  // namespace animelogon::alc
