// The expressions of format 2 components: Lua's expression syntax, evaluated by our own code.
#include <algorithm>
#include <cmath>
#include <map>
#include <memory>

#include "animelogon/expr.h"
#include "check.h"

using namespace animelogon::expr;

namespace {

// A scope of fixed names.
class MapScope : public Scope {
public:
    std::map<std::wstring, Value, std::less<>> names;
    bool Lookup(std::wstring_view name, Value *out) const override {
        const auto it = names.find(name);
        if (it == names.end()) return false;
        *out = it->second;
        return true;
    }
};

Value Run(const std::wstring &source, const Scope &scope) {
    Expression e;
    std::wstring error;
    if (!Compile(source, Mode::Value, &e, &error)) return Value::String(L"<error " + error + L">");
    return Evaluate(e, scope);
}

Value Run(const std::wstring &source) { return Run(source, MapScope()); }

std::wstring Text(const std::wstring &source, const Scope &scope) { return ToText(Run(source, scope)); }
std::wstring Text(const std::wstring &source) { return ToText(Run(source)); }

bool Fails(const std::wstring &source, Mode mode = Mode::Value) {
    Expression e;
    std::wstring error;
    return !Compile(source, mode, &e, &error) && !error.empty();
}

std::shared_ptr<Table> Record(std::initializer_list<std::pair<const std::wstring, Value>> fields) {
    auto t = std::make_shared<Table>();
    for (const auto &f : fields) t->fields[f.first] = f.second;
    return t;
}

}  // namespace

TEST(expr_arithmetic_follows_lua) {
    CHECK(Text(L"1 + 2 * 3") == L"7");
    CHECK(Text(L"(1 + 2) * 3") == L"9");
    CHECK(Text(L"7 / 2") == L"3.5");
    CHECK(Text(L"7 // 2") == L"3");
    CHECK(Text(L"-7 // 2") == L"-4");
    CHECK(Text(L"7 % 3") == L"1");
    CHECK(Text(L"-7 % 3") == L"2");  // the divisor's sign, as in Lua
    CHECK(Text(L"7 % -3") == L"-2");
    CHECK(Text(L"2 ^ 3 ^ 2") == L"512");  // right associative
    CHECK(Text(L"-2 ^ 2") == L"-4");      // ^ binds tighter than unary minus
    CHECK(Text(L"0x1F") == L"31");
    CHECK(Text(L"1.5e2") == L"150");
    CHECK(Text(L".5") == L"0.5");
    CHECK(Text(L"\"10\" + 1") == L"11");  // numeric strings convert, as in Lua
    CHECK(Text(L"1 / 3") == L"0.33333333333333");
}

TEST(expr_strings_and_concatenation) {
    CHECK(Text(L"'a' .. 'b' .. 'c'") == L"abc");
    CHECK(Text(L"\"a\" .. 1 + 2") == L"a3");  // .. is below +
    CHECK(Text(L"1 .. 2") == L"12");
    CHECK(Text(L"\"\\u{E73A}\"") == std::wstring(1, static_cast<wchar_t>(0xE73A)));
    CHECK(Text(L"\"\\u{1F600}\"").size() == 2);  // a surrogate pair
    CHECK(Text(L"'tab\\there'") == L"tab\there");
    CHECK(Text(L"'\\65\\x42'") == L"AB");
    CHECK(Text(L"#'héllo'") == L"5");
    CHECK(Text(L"len('\\u{1F600}x')") == L"2");  // characters, not UTF-16 units
}

TEST(expr_logic_and_comparison) {
    CHECK(Text(L"1 < 2") == L"true");
    CHECK(Text(L"'a' < 'b'") == L"true");
    CHECK(Text(L"1 == 1.0") == L"true");
    CHECK(Text(L"1 == '1'") == L"false");  // no conversion in equality
    CHECK(Text(L"1 ~= 2") == L"true");
    CHECK(Text(L"nil or 'x'") == L"x");
    CHECK(Text(L"false and error") == L"false");  // short-circuits: `error` is never read
    CHECK(Text(L"0 and 'zero is true'") == L"zero is true");
    CHECK(Text(L"not nil") == L"true");
    CHECK(Text(L"1 > 2 and 'a' or 'b'") == L"b");
    CHECK(Run(L"1 < 'x'").nil());  // incomparable: nil instead of an error
}

TEST(expr_nil_flows_through) {
    MapScope scope;
    scope.names[L"w"] = Value();
    CHECK(Run(L"w.temp .. '°'", scope).nil());
    CHECK(Run(L"w.temp + 1", scope).nil());
    CHECK(Run(L"-missing", scope).nil());
    CHECK(Run(L"missing[1]", scope).nil());
    CHECK(Text(L"w and math.floor(w.temp) .. '°' or '--'", scope) == L"--");
    CHECK(Run(L"nil == nil").truthy());
}

TEST(expr_reads_names_and_tables) {
    MapScope scope;
    auto list = std::make_shared<Table>();
    list->list = {Value(), Value::String(L"second")};
    list->list[0] =Value::Of(Record({{L"title", Value::String(L"first")}, {L"done", Value::Boolean(true)}}));
    scope.names[L"store"] = Value::Of(Record({{L"tasks", Value::Of(list)}}));
    scope.names[L"battery"] = Value::Of(Record({{L"percent", Value::Number(76)}}));
    CHECK(Text(L"battery.percent .. '%'", scope) == L"76%");
    CHECK(Text(L"store.tasks[1].title", scope) == L"first");
    CHECK(Text(L"store.tasks[2]", scope) == L"second");
    CHECK(Text(L"#store.tasks", scope) == L"2");
    CHECK(Run(L"store.tasks[3]", scope).nil());
    CHECK(Text(L"store.tasks[1].done and 'x' or 'o'", scope) == L"x");
    CHECK(Text(L"store['tasks'][1]['title']", scope) == L"first");
    CHECK(Run(L"{ duration = 0.3, 'a' }").table()->Field(L"duration").number() == 0.3);
    CHECK(Run(L"{ duration = 0.3, 'a' }").table()->list.size() == 1);
}

TEST(expr_builtins) {
    CHECK(Text(L"math.floor(3.7)") == L"3");
    CHECK(Text(L"math.ceil(3.2)") == L"4");
    CHECK(Text(L"math.max(1, 5, 3)") == L"5");
    CHECK(Text(L"math.min(4, 2)") == L"2");
    CHECK(Text(L"math.floor(math.pi * 100)") == L"314");
    CHECK(Text(L"round(2.5)") == L"3");
    CHECK(Text(L"round(1.23456, 2)") == L"1.23");
    CHECK(Text(L"clamp(12, 0, 10)") == L"10");
    CHECK(Text(L"lerp(0, 10, 0.25)") == L"2.5");
    CHECK(Text(L"upper('abc')") == L"ABC");
    CHECK(Text(L"lower('ÀB')") == L"àb");
    CHECK(Text(L"sub('hello', 2, 4)") == L"ell");
    CHECK(Text(L"sub('hello', -3)") == L"llo");
    CHECK(Text(L"sub('hello', 4, 2)") == L"");
    CHECK(Text(L"string.format('%02d:%02d', 7, 5)") == L"07:05");
    CHECK(Text(L"string.format('%.1f%%', 76.26)") == L"76.3%");
    CHECK(Text(L"string.format('%s=%x', 'n', 255)") == L"n=ff");
    CHECK(Run(L"string.format('%d', 1.5)").nil());  // not a whole number
    CHECK(Run(L"string.format('%d')").nil());       // an argument missing
    CHECK(Text(L"tostring(nil)") == L"nil");
    CHECK(Text(L"tonumber('42') + 1") == L"43");
    CHECK(Run(L"tonumber('x')").nil());
}

// A position that is no number at all (0/0, or an infinity) gives nil rather than an index read
// out of the text: 0/0 used to crash the overlay that evaluated it.
TEST(expr_sub_refuses_positions_that_are_not_finite) {
    CHECK(Run(L"sub('abcdef', 0/0)").nil());
    CHECK(Run(L"sub('abcdef', 1, 0/0)").nil());
    CHECK(Run(L"sub('abcdef', 0/0, 0/0)").nil());
    CHECK(Run(L"sub('abcdef', 1/0)").nil());
    CHECK(Run(L"sub('abcdef', -1/0)").nil());
    CHECK(Run(L"sub('abcdef', 2, 1/0)").nil());
    CHECK(Run(L"sub('abcdef', 2, -1/0)").nil());
    CHECK(Text(L"sub('abcdef', 2, 1e300)") == L"bcdef");  // finite, however large, still clamps
    CHECK(Text(L"sub('abcdef', -1e300)") == L"abcdef");
    CHECK(Text(L"sub('abcdef', 1e300)") == L"");
}

// days() counts from Time's date only when it is a calendar date.
TEST(expr_days_reads_only_a_calendar_date) {
    MapScope scope;
    scope.names[L"Time"] = Value::Of(Record({{L"year", Value::Number(2026)}, {L"month", Value::Number(12)}, {L"day", Value::Number(2)}}));
    CHECK(Text(L"days('2026-12-12')", scope) == L"10");
    scope.names[L"Time"] = Value::Of(Record({{L"year", Value::Number(std::nan(""))}, {L"month", Value::Number(12)}, {L"day", Value::Number(2)}}));
    CHECK(Run(L"days('2026-12-12')", scope).nil());
    scope.names[L"Time"] = Value::Of(Record({{L"year", Value::Number(1e300)}, {L"month", Value::Number(12)}, {L"day", Value::Number(2)}}));
    CHECK(Run(L"days('2026-12-12')", scope).nil());
    scope.names[L"Time"] = Value::Of(Record({{L"year", Value::Number(2026)}, {L"month", Value::Number(-1)}, {L"day", Value::Number(2)}}));
    CHECK(Run(L"days('2026-12-12')", scope).nil());
}

TEST(expr_paths_name_what_is_read) {
    Expression e;
    std::wstring error;
    CHECK(Compile(L"store.weather[settings.where.id .. '/' .. settings.units].temp + battery.percent", Mode::Value, &e, &error));
    const auto &p = e.paths();
    auto has = [&](const wchar_t *path) { return std::find(p.begin(), p.end(), path) != p.end(); };
    CHECK(has(L"store.weather"));  // stops where the key is computed
    CHECK(has(L"settings.where.id"));
    CHECK(has(L"settings.units"));
    CHECK(has(L"battery.percent"));
    CHECK(!has(L"store"));
    CHECK(p.size() == 4);
    const auto roots = e.Roots();
    CHECK(roots.size() == 3);
    CHECK(Compile(L"math.floor(time.second * 6)", Mode::Value, &e, &error));
    CHECK(e.paths().size() == 1 && e.paths()[0] == L"time.second");  // the function's name is not data
}

TEST(expr_actions_call_one_function) {
    Expression e;
    std::wstring error;
    CHECK(Compile(L"service.finish(t.id, i + 1)", Mode::Action, &e, &error));
    CHECK(e.callee() == L"service.finish");
    MapScope scope;
    scope.names[L"t"] = Value::Of(Record({{L"id", Value::String(L"a7")}}));
    scope.names[L"i"] = Value::Number(2);
    std::vector<Value> args;
    CHECK(Arguments(e, scope, &args));
    CHECK(args.size() == 2 && args[0].string() == L"a7" && args[1].number() == 3);
    CHECK(Compile(L"finish", Mode::Action, &e, &error));
    CHECK(e.callee() == L"finish");
    CHECK(Arguments(e, scope, &args) && args.empty());
    CHECK(Fails(L"1 + 2", Mode::Action));
    CHECK(Fails(L"a(b(1))", Mode::Action));  // one call; arguments use built-ins only
    CHECK(Compile(L"toggle(round(x))", Mode::Action, &e, &error));
    CHECK(Fails(L"finish(t)"));  // not in a value
}

TEST(expr_motion_wraps_the_whole_value) {
    Expression e;
    std::wstring error;
    CHECK(Compile(L"tween(battery.level * 360, 0.5)", Mode::Value, &e, &error));
    CHECK(e.motion().kind == Motion::Kind::Tween && e.motion().seconds == 0.5);
    MapScope scope;
    scope.names[L"battery"] = Value::Of(Record({{L"level", Value::Number(0.5)}}));
    CHECK(Evaluate(e, scope).number() == 180);
    CHECK(Compile(L"spring(x)", Mode::Value, &e, &error));
    CHECK(e.motion().kind == Motion::Kind::Spring);
    CHECK(Fails(L"1 + tween(x)"));
    CHECK(Compile(L"x + 1", Mode::Value, &e, &error) && e.motion().kind == Motion::Kind::None);
}

TEST(expr_rejects_what_lua_expressions_cannot_be) {
    CHECK(Fails(L""));
    CHECK(Fails(L"1 +"));
    CHECK(Fails(L"a b"));
    CHECK(Fails(L"'open"));
    CHECK(Fails(L"x:upper()"));
    CHECK(Fails(L"os.execute('x')"));  // only the fixed functions
    CHECK(Fails(L"(f)(1)"));
    CHECK(Fails(L"a = 1"));
    CHECK(Fails(L"1 & 2"));
    CHECK(Fails(L"..."));
    CHECK(Fails(L"math.floor()"));  // wrong number of arguments
    CHECK(Fails(L"3x"));
    CHECK(Fails(L"'\\q'"));
    std::wstring deep(200, L'(');
    deep += L"1";
    deep += std::wstring(200, L')');
    CHECK(Fails(deep));
    Expression e;
    std::wstring error;
    CHECK(!Compile(L"1 + + ", Mode::Value, &e, &error));
    CHECK(error.find(L"at character") == 0);
}

// A run of operators or of .name is read in a loop but makes a tree as deep as it is long, and an expression is
// worked out as deep as its tree: the run stops at kMaxHeight, and writing it as shorter runs, each in parentheses,
// lets it go on. Parentheses around its beginning alone do not: the rest still stands on top of them.
TEST(expr_bounds_how_deep_a_tree_goes) {
    const auto run = [](const std::wstring &first, const std::wstring &more, int times) {
        std::wstring source = first;
        for (int i = 0; i < times; ++i) source += more;
        return source;
    };
    MapScope scope;
    scope.names[L"x"] = Value::Number(1);
    CHECK(Run(run(L"x", L" + 1", kMaxHeight - 1), scope).number() == kMaxHeight);
    Expression e;
    std::wstring error;
    CHECK(!Compile(run(L"x", L" + 1", kMaxHeight), Mode::Value, &e, &error) && error.find(L"chain") != std::wstring::npos);
    CHECK(Fails(run(L"x", L"+1", 500)) && Fails(run(L"x", L" and x", 400)) && Fails(run(L"x", L".y", 400)) && Fails(run(L"x", L"[1]", 400)));
    const std::wstring half = L"(" + run(L"x", L" + 1", kMaxHeight - 2) + L")";
    CHECK(Run(half + L" + " + half, scope).number() == 2 * (kMaxHeight - 1));
    CHECK(!Compile(L"(" + run(L"x", L" + 1", 200) + L")" + run(L"", L" + 1", 100), Mode::Value, &e, &error) && error.find(L"parentheses") != std::wstring::npos);
}

TEST(expr_budget_bounds_an_evaluation) {
    std::wstring source = L"1";
    for (int i = 0; i < 200; ++i) source += L" + 1";
    Expression e;
    std::wstring error;
    CHECK(Compile(source, Mode::Value, &e, &error));
    CHECK(Evaluate(e, MapScope()).number() == 201);
    Budget small;
    small.steps = 50;
    CHECK(Evaluate(e, MapScope(), &small).nil());
    CHECK(small.exhausted);
}

TEST(expr_names) {
    CHECK(IsName(L"tasks"));
    CHECK(IsName(L"_i2"));
    CHECK(!IsName(L"end"));
    CHECK(!IsName(L"2x"));
    CHECK(!IsName(L"a-b"));
    CHECK(!IsName(L""));
    CHECK(ToText(Value::Number(-0.0)) == L"0");
    CHECK(ToText(Value::Number(1e20)) == L"1e+20");
    CHECK(ToText(Value()) == L"");
}
