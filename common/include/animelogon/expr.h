// The expressions a format 2 component writes in its markup: `{battery.percent .. "%"}`,
// `rotate={time.second * 6}`, `{#if session.state == "locked"}`. The syntax is the expression part
// of Lua 5.4, so the markup and the component's scripts read the same way. They are evaluated by
// this code alone, never by a script engine: an expression has no assignment, no loop, defines no
// function, and may call only the fixed functions listed below. A step budget bounds how long one
// evaluation may run, so a component cannot stall the logon screen.
//
// Values are nil, a boolean, a number, a string or a table (lists and records, as Lua's). Unlike
// Lua, reading a field of nil and doing arithmetic with nil give nil instead of an error, so a
// component can write `{w.temp .. "°"}` and simply draw nothing while `w` has no value.
//
// The functions an expression may call:
//   math.floor math.ceil math.abs math.min math.max math.sqrt math.sin math.cos math.atan
//   math.pi math.huge (constants), round(x[, digits]), clamp(x, low, high), lerp(a, b, t),
//   upper(s), lower(s), sub(s, i[, j]), len(s), string.format(f, ...), tostring(v), tonumber(v),
//   tween(x[, seconds]), spring(x[, stiffness[, damping]]), days(date), t(key[, args]),
//   Time.at(zone).
// tween and spring evaluate to x; the renderer eases toward each new value of the attribute they
// are written in (Expression::motion).
#pragma once

#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace animelogon::expr {

struct Table;

class Value {
public:
    enum class Type { Nil, Boolean, Number, String, Table };

    Value() = default;
    static Value Boolean(bool b);
    static Value Number(double n);
    static Value String(std::wstring s);
    static Value Of(std::shared_ptr<const Table> t);

    Type type() const { return type_; }
    bool nil() const { return type_ == Type::Nil; }
    // Lua's truth: everything but nil and false.
    bool truthy() const { return type_ != Type::Nil && !(type_ == Type::Boolean && !boolean_); }
    bool boolean() const { return boolean_; }
    double number() const { return number_; }
    const std::wstring &string() const { return string_; }
    const Table *table() const { return table_.get(); }
    const std::shared_ptr<const Table> &shared() const { return table_; }

    // Lua's raw equality: same type and value; tables by identity.
    bool operator==(const Value &other) const;
    bool operator!=(const Value &other) const { return !(*this == other); }

private:
    Type type_ = Type::Nil;
    bool boolean_ = false;
    double number_ = 0.0;
    std::wstring string_;
    std::shared_ptr<const Table> table_;
};

// A Lua table as components see one: a list (indices 1..n) and named fields. Other keys do not
// occur in data a component reads.
struct Table {
    std::vector<Value> list;
    std::map<std::wstring, Value, std::less<>> fields;

    // t[key]: a positive whole number reads the list, a string the fields; anything else is nil.
    Value Get(const Value &key) const;
    Value Field(std::wstring_view name) const;
};

// Whether two values hold the same: like ==, but tables by what they hold rather than by identity.
bool Equal(const Value &a, const Value &b);

// How text shows a value: strings as they are, numbers as Lua 5.4 writes them (a whole number
// without a fraction), true and false; nil and tables as nothing.
std::wstring ToText(const Value &value);

// Where an expression's names come from. A name is first one the expression is evaluated inside
// ({#each} items, {@const} names), then data or settings, as the caller arranges.
class Scope {
public:
    virtual ~Scope() = default;
    // The value of the root name `name`; false when there is no such name, which evaluates to nil.
    virtual bool Lookup(std::wstring_view name, Value *out) const = 0;
    // What t(key, args) gives: the component's words for `key` in the language it is shown in, its
    // placeholders filled from `args` (alctext.h). Without a component to ask, the key as text; nil
    // for a key that is neither text nor a number.
    virtual Value Translate(const Value &key, const Value &args) const;
    // What Time.at(zone) gives: the time in a time zone (zones.h At); nil where there is no moment to
    // ask, as without a component.
    virtual Value TimeAt(const Value &zone) const;
    // What Time.format(pattern, language, zone) gives: the date and time written by a pattern (timeformat.h),
    // each of the three nil where it is not given; nil where there is no moment to ask.
    virtual Value TimeFormat(const Value &pattern, const Value &language, const Value &zone) const;
};

enum class Mode {
    Value,   // a value: only the fixed functions may be called
    Action,  // an event handler: one call of any name, e.g. finish(t) or service.finish(t.id),
             // whose arguments are values; it runs when the event happens
};

// How an attribute eases toward new values, from tween() or spring() around the whole expression.
struct Motion {
    enum class Kind { None, Tween, Spring } kind = Kind::None;
    double seconds = 0.3;                    // Tween
    double stiffness = 0.15, damping = 0.8;  // Spring
};

// Steps one evaluation may take before it gives up with nil.
constexpr int kDefaultSteps = 10000;

struct Budget {
    int steps = kDefaultSteps;
    bool exhausted = false;
};

struct Node;
class Watch;

class Expression {
public:
    Expression();
    ~Expression();
    Expression(const Expression &);
    Expression &operator=(const Expression &);
    Expression(Expression &&) noexcept;
    Expression &operator=(Expression &&) noexcept;

    const std::wstring &source() const { return source_; }
    // The data each evaluation may read, as dotted paths from root names: "battery.percent",
    // "settings.where.id", "store.weather" (a path stops where a key is computed). Locals
    // ({#each}, {@const}) are included under their own names; the caller maps them.
    const std::vector<std::wstring> &paths() const { return paths_; }
    // The root names among paths(), each once.
    std::vector<std::wstring> Roots() const;
    const Motion &motion() const { return motion_; }
    // Action: the name called, e.g. "service.finish" or "finish".
    const std::wstring &callee() const { return callee_; }
    // Action: its arguments, as nodes (Arguments evaluates them).
    const std::vector<int> &args() const { return args_; }
    Mode mode() const { return mode_; }
    // The compiled form (exprtree.h), and where in it a value's expression starts.
    const std::vector<Node> &nodes() const { return nodes_; }
    int root() const { return root_; }

private:
    friend bool Compile(std::wstring_view, Mode, Expression *, std::wstring *, bool *);
    friend Value Evaluate(const Expression &, const Scope &, Budget *, Watch *);
    friend bool Arguments(const Expression &, const Scope &, std::vector<Value> *, Budget *, Watch *);

    std::wstring source_;
    Mode mode_ = Mode::Value;
    std::vector<Node> nodes_;
    int root_ = -1;
    std::vector<int> args_;  // Action: the argument nodes
    std::wstring callee_;
    std::vector<std::wstring> paths_;
    Motion motion_;
};

// The most characters a string an expression makes may hold -- by .., string.format or t() (the
// scope's Translate) -- the result being nil where it would be longer.
constexpr size_t kMaxString = 4096;

// Limits on one expression's text and shape.
constexpr size_t kMaxSource = 4096;  // characters
constexpr size_t kMaxNodes = 1024;
constexpr int kMaxDepth = 64;        // nesting
constexpr int kMaxHeight = 256;      // operations one under another, however written: a + b + c ... is one for each +

// The functions an expression may call by name (math.floor, round, t, Time.at ...), each with the
// fewest and most arguments it takes (most -1: any number). For an editor: the parser's language
// server completes and describes them.
struct FunctionInfo {
    std::wstring name;
    int min = 0, max = 0;
};
std::vector<FunctionInfo> Functions();

// Reads `source` as one expression. On failure `error` says what, at which character, and `unknown`
// whether it is a function this version does not know.
bool Compile(std::wstring_view source, Mode mode, Expression *out, std::wstring *error, bool *unknown = nullptr);

// Told what an evaluation reads of the tables it reaches, so that the caller learns what the value
// depended on (alc::Instance::Render). A field read by a name written in the expression (t.name,
// t["name"]) is that field; a table used in any other way -- as a value, through a computed key, by
// # or a function, compared, passed on to a name -- may be read whole.
class Watch {
public:
    virtual ~Watch() = default;
    virtual void Field(const Table *table, std::wstring_view name) = 0;
    virtual void Whole(const Table *table) = 0;
};

// Value mode: the expression's value; nil when it has none or the budget ran out. `watch`, if given,
// is told what it reads.
Value Evaluate(const Expression &expression, const Scope &scope, Budget *budget = nullptr, Watch *watch = nullptr);

// Action mode: the arguments of the call, evaluated now. False when the budget ran out.
bool Arguments(const Expression &expression, const Scope &scope, std::vector<Value> *out, Budget *budget = nullptr,
               Watch *watch = nullptr);

// Whether `name` is a name an expression may use for a local ({#each ... as name}), that is a Lua
// name and not one of its keywords.
bool IsName(std::wstring_view name);

}  // namespace animelogon::expr
