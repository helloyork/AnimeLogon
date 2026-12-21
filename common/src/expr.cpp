#include "animelogon/exprtree.h"
#include "animelogon/timeformat.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cwchar>
#include <cwctype>
#include <set>

namespace animelogon::expr {

// --- values ---------------------------------------------------------------------------------

Value Value::Boolean(bool b) {
    Value v;
    v.type_ = Type::Boolean;
    v.boolean_ = b;
    return v;
}

Value Value::Number(double n) {
    Value v;
    v.type_ = Type::Number;
    v.number_ = n;
    return v;
}

Value Value::String(std::wstring s) {
    Value v;
    v.type_ = Type::String;
    v.string_ = std::move(s);
    return v;
}

Value Value::Of(std::shared_ptr<const Table> t) {
    Value v;
    if (!t) return v;
    v.type_ = Type::Table;
    v.table_ = std::move(t);
    return v;
}

bool Value::operator==(const Value &other) const {
    if (type_ != other.type_) return false;
    switch (type_) {
        case Type::Nil: return true;
        case Type::Boolean: return boolean_ == other.boolean_;
        case Type::Number: return number_ == other.number_;
        case Type::String: return string_ == other.string_;
        case Type::Table: return table_ == other.table_;
    }
    return false;
}

Value Table::Get(const Value &key) const {
    if (key.type() == Value::Type::Number) {
        const double n = key.number();
        if (n >= 1 && n == std::floor(n) && n <= static_cast<double>(list.size())) return list[static_cast<size_t>(n) - 1];
        return {};
    }
    if (key.type() == Value::Type::String) return Field(key.string());
    return {};
}

Value Table::Field(std::wstring_view name) const {
    const auto it = fields.find(name);
    return it == fields.end() ? Value() : it->second;
}

namespace {

// A number as Lua 5.4 writes a float that holds a whole number as an integer: "3", not "3.0".
std::wstring NumberText(double n) {
    if (std::isnan(n)) return L"nan";
    if (std::isinf(n)) return n > 0 ? L"inf" : L"-inf";
    wchar_t buffer[48];
    if (n == std::floor(n) && std::fabs(n) < 1e15) {
        if (n == 0) return L"0";  // also -0
        swprintf(buffer, 48, L"%.0f", n);
    } else {
        swprintf(buffer, 48, L"%.14g", n);
    }
    return buffer;
}

}  // namespace

bool Equal(const Value &a, const Value &b) {
    if (a.type() != b.type()) return false;
    if (a.type() != Value::Type::Table) return a == b;
    const Table *x = a.table(), *y = b.table();
    if (x == y) return true;
    if (!x || !y || x->list.size() != y->list.size() || x->fields.size() != y->fields.size()) return false;
    for (size_t i = 0; i < x->list.size(); ++i)
        if (!Equal(x->list[i], y->list[i])) return false;
    for (auto i = x->fields.begin(), j = y->fields.begin(); i != x->fields.end(); ++i, ++j)
        if (i->first != j->first || !Equal(i->second, j->second)) return false;
    return true;
}

std::wstring ToText(const Value &value) {
    switch (value.type()) {
        case Value::Type::String: return value.string();
        case Value::Type::Number: return NumberText(value.number());
        case Value::Type::Boolean: return value.boolean() ? L"true" : L"false";
        default: return {};
    }
}

// --- the compiled form (exprtree.h) -----------------------------------------------------------

Expression::Expression() = default;
Expression::~Expression() = default;
Expression::Expression(const Expression &) = default;
Expression &Expression::operator=(const Expression &) = default;
Expression::Expression(Expression &&) noexcept = default;
Expression &Expression::operator=(Expression &&) noexcept = default;

std::vector<std::wstring> Expression::Roots() const {
    std::vector<std::wstring> roots;
    for (const std::wstring &path : paths_) {
        std::wstring root = path.substr(0, path.find(L'.'));
        if (std::find(roots.begin(), roots.end(), root) == roots.end()) roots.push_back(std::move(root));
    }
    return roots;
}

namespace {

struct BuiltinInfo {
    const wchar_t *name;
    Builtin builtin;
    int min, max;  // arguments; max -1: any number
};

const BuiltinInfo kBuiltins[] = {
    {L"math.floor", Builtin::Floor, 1, 1},   {L"math.ceil", Builtin::Ceil, 1, 1},
    {L"math.abs", Builtin::Abs, 1, 1},       {L"math.min", Builtin::Min, 1, -1},
    {L"math.max", Builtin::Max, 1, -1},      {L"math.sqrt", Builtin::Sqrt, 1, 1},
    {L"math.sin", Builtin::Sin, 1, 1},       {L"math.cos", Builtin::Cos, 1, 1},
    {L"math.atan", Builtin::Atan, 1, 2},     {L"round", Builtin::Round, 1, 2},
    {L"clamp", Builtin::Clamp, 3, 3},        {L"lerp", Builtin::Lerp, 3, 3},
    {L"upper", Builtin::Upper, 1, 1},        {L"lower", Builtin::Lower, 1, 1},
    {L"sub", Builtin::Sub, 2, 3},            {L"len", Builtin::Len, 1, 1},
    {L"string.format", Builtin::Format, 1, -1}, {L"tostring", Builtin::ToString, 1, 1},
    {L"tonumber", Builtin::ToNumber, 1, 1},  {L"tween", Builtin::Tween, 1, 2},
    {L"spring", Builtin::Spring, 1, 3},      {L"days", Builtin::Days, 1, 1},
    {L"t", Builtin::Translate, 1, 2},        {L"Time.at", Builtin::TimeAt, 1, 1},
    {L"Time.format", Builtin::TimeFormat, 0, 3},
};

const BuiltinInfo *FindBuiltin(const std::wstring &name) {
    for (const BuiltinInfo &info : kBuiltins)
        if (name == info.name) return &info;
    return nullptr;
}

const wchar_t *const kKeywords[] = {L"and", L"break", L"do", L"else", L"elseif", L"end", L"false", L"for",
                                    L"function", L"goto", L"if", L"in", L"local", L"nil", L"not", L"or",
                                    L"repeat", L"return", L"then", L"true", L"until", L"while"};

bool IsKeyword(std::wstring_view word) {
    for (const wchar_t *k : kKeywords)
        if (word == k) return true;
    return false;
}

bool IsNameStart(wchar_t c) { return (c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z') || c == L'_'; }
bool IsNameChar(wchar_t c) { return IsNameStart(c) || (c >= L'0' && c <= L'9'); }
bool IsDigit(wchar_t c) { return c >= L'0' && c <= L'9'; }
bool IsHex(wchar_t c) { return IsDigit(c) || (c >= L'a' && c <= L'f') || (c >= L'A' && c <= L'F'); }
int HexValue(wchar_t c) { return IsDigit(c) ? c - L'0' : (c | 0x20) - L'a' + 10; }

void AppendCodePoint(std::wstring *out, unsigned long cp) {
    if (cp < 0x10000) {
        out->push_back(static_cast<wchar_t>(cp));
    } else {
        cp -= 0x10000;
        out->push_back(static_cast<wchar_t>(0xD800 + (cp >> 10)));
        out->push_back(static_cast<wchar_t>(0xDC00 + (cp & 0x3FF)));
    }
}

// A Lua numeral at text[*at]: decimal with an optional fraction and exponent, or hexadecimal.
bool ReadNumeral(std::wstring_view text, size_t *at, double *out) {
    size_t i = *at;
    if (i + 1 < text.size() && text[i] == L'0' && (text[i + 1] == L'x' || text[i + 1] == L'X')) {
        i += 2;
        double value = 0;
        const size_t start = i;
        while (i < text.size() && IsHex(text[i])) value = value * 16 + HexValue(text[i++]);
        if (i == start) return false;
        if (i < text.size() && IsNameChar(text[i])) return false;
        *at = i;
        *out = value;
        return true;
    }
    const size_t start = i;
    bool digits = false;
    while (i < text.size() && IsDigit(text[i])) ++i, digits = true;
    if (i < text.size() && text[i] == L'.') {
        ++i;
        while (i < text.size() && IsDigit(text[i])) ++i, digits = true;
    }
    if (!digits) return false;
    if (i < text.size() && (text[i] == L'e' || text[i] == L'E')) {
        ++i;
        if (i < text.size() && (text[i] == L'+' || text[i] == L'-')) ++i;
        const size_t exponent = i;
        while (i < text.size() && IsDigit(text[i])) ++i;
        if (i == exponent) return false;
    }
    if (i < text.size() && IsNameChar(text[i])) return false;
    const std::wstring numeral(text.substr(start, i - start));
    *out = std::wcstod(numeral.c_str(), nullptr);
    *at = i;
    return true;
}

// A string's value as Lua coerces it in arithmetic: a numeral, with spaces around it allowed.
bool StringNumber(const std::wstring &text, double *out) {
    size_t i = 0;
    while (i < text.size() && iswspace(text[i])) ++i;
    bool negative = false;
    if (i < text.size() && (text[i] == L'-' || text[i] == L'+')) negative = text[i++] == L'-';
    double value = 0;
    if (!ReadNumeral(text, &i, &value)) return false;
    while (i < text.size() && iswspace(text[i])) ++i;
    if (i != text.size()) return false;
    *out = negative ? -value : value;
    return true;
}

bool ToNumber(const Value &v, double *out) {
    if (v.type() == Value::Type::Number) {
        *out = v.number();
        return true;
    }
    if (v.type() == Value::Type::String) return StringNumber(v.string(), out);
    return false;
}

// --- reading --------------------------------------------------------------------------------

enum class Tok { End, Number, String, Name, Symbol };

struct Token {
    Tok kind = Tok::End;
    std::wstring text;  // Name, Symbol; String: the value
    double number = 0;
    size_t at = 0;
};

class Parser {
public:
    Parser(std::wstring_view source, Mode mode, std::vector<Node> *nodes) : source_(source), mode_(mode), nodes_(nodes) {}

    bool Run(int *root, std::wstring *error) {
        if (!Advance()) return Failed(error);
        *root = SubExpression(0);
        if (failed_) return Failed(error);
        if (token_.kind != Tok::End) {
            Fail(L"unexpected '" + token_.text + L"'");
            return Failed(error);
        }
        return true;
    }

    bool unknown() const { return unknown_; }  // what failed is a function there is none of

private:
    bool Failed(std::wstring *error) {
        if (error) {
            wchar_t prefix[32];
            swprintf(prefix, 32, L"at character %zu: ", failAt_ + 1);
            *error = prefix + message_;
        }
        return false;
    }

    int Fail(const std::wstring &message) {
        if (!failed_) {
            failed_ = true;
            message_ = message;
            failAt_ = token_.at;
        }
        return -1;
    }

    int Add(Node node) {
        if (nodes_->size() >= kMaxNodes) return Fail(L"the expression is too long");
        // How many nodes there are from this one down to the deepest under it. A run of operators that bind to
        // the left (a + b + c ...) and a run of .name or [key] are read in a loop, so depth_ does not see them,
        // yet each makes the tree one deeper, and working an expression out goes as deep as its tree.
        int height = 1;
        const auto under = [&](int index) {
            if (index >= 0 && static_cast<size_t>(index) < heights_.size()) height = std::max(height, heights_[index] + 1);
        };
        under(node.a);
        under(node.b);
        for (int item : node.items) under(item);
        if (height > kMaxHeight) return Fail(L"the expression is too long a chain: write it as shorter runs, each in parentheses, like (a + b) + (c + d)");
        heights_.push_back(height);
        nodes_->push_back(std::move(node));
        return static_cast<int>(nodes_->size()) - 1;
    }

    // The next token into token_. False after an error.
    bool Advance() {
        size_t i = position_;
        while (i < source_.size() && iswspace(source_[i])) ++i;
        token_ = Token();
        token_.at = i;
        if (i >= source_.size()) {
            position_ = i;
            return true;
        }
        const wchar_t c = source_[i];
        if (IsDigit(c) || (c == L'.' && i + 1 < source_.size() && IsDigit(source_[i + 1]))) {
            token_.kind = Tok::Number;
            if (!ReadNumeral(source_, &i, &token_.number)) {
                Fail(L"a malformed number");
                return false;
            }
            token_.text = std::wstring(source_.substr(token_.at, i - token_.at));
        } else if (c == L'"' || c == L'\'') {
            token_.kind = Tok::String;
            if (!ReadString(&i, &token_.text)) return false;
        } else if (IsNameStart(c)) {
            token_.kind = Tok::Name;
            const size_t start = i;
            while (i < source_.size() && IsNameChar(source_[i])) ++i;
            token_.text = std::wstring(source_.substr(start, i - start));
        } else {
            static const wchar_t *const kTwo[] = {L"//", L"..", L"==", L"~=", L"<=", L">="};
            token_.kind = Tok::Symbol;
            for (const wchar_t *two : kTwo)
                if (source_.substr(i, 2) == two) token_.text = two;
            if (token_.text.empty()) {
                if (!wcschr(L"+-*/%^#<>()[]{}.,=:", c)) {
                    token_.text = std::wstring(1, c);
                    const std::wstring instead = Instead(source_.substr(i));
                    Fail(instead.empty() ? L"unexpected character '" + token_.text + L"'" : instead);
                    return false;
                }
                token_.text = std::wstring(1, c);
            }
            if (source_.substr(i, 3) == L"...") {
                token_.text = L"...";
                Fail(L"'...' is not available in expressions");
                return false;
            }
            i += token_.text.size();
        }
        position_ = i;
        return true;
    }

    // What to write for the operators of JavaScript and C that an expression, being Lua's, spells
    // otherwise; empty for any other character.
    static std::wstring Instead(std::wstring_view rest) {
        static const struct {
            const wchar_t *written, *instead;
        } kOperators[] = {
            {L"!=", L"\"not equal\" is written ~=, not '!=': a ~= b"},
            {L"&&", L"\"and\" is written out, not '&&': a and b"},
            {L"||", L"\"or\" is written out, not '||': a or b"},
            {L"??", L"\"or\" is written out, not '\?\?': a or b"},
            {L"!", L"\"not\" is written out, not '!': not a"},
            {L"?", L"a choice between two values is written with and and or, not '?': condition and a or b"},
            {L"`", L"words are in \"...\" or '...', joined with ..: \"a \" .. b"},
        };
        for (const auto &o : kOperators)
            if (rest.substr(0, wcslen(o.written)) == o.written) return o.instead;
        return {};
    }

    bool ReadString(size_t *at, std::wstring *out) {
        const wchar_t quote = source_[*at];
        size_t i = *at + 1;
        while (true) {
            if (i >= source_.size() || source_[i] == L'\n' || source_[i] == L'\r') {
                Fail(L"a string is not closed");
                return false;
            }
            const wchar_t c = source_[i];
            if (c == quote) {
                *at = i + 1;
                return true;
            }
            if (c != L'\\') {
                out->push_back(c);
                ++i;
                continue;
            }
            if (++i >= source_.size()) continue;  // reported as not closed
            const wchar_t e = source_[i];
            switch (e) {
                case L'n': out->push_back(L'\n'); ++i; break;
                case L't': out->push_back(L'\t'); ++i; break;
                case L'r': out->push_back(L'\r'); ++i; break;
                case L'a': out->push_back(L'\a'); ++i; break;
                case L'b': out->push_back(L'\b'); ++i; break;
                case L'f': out->push_back(L'\f'); ++i; break;
                case L'v': out->push_back(L'\v'); ++i; break;
                case L'\\': case L'"': case L'\'': out->push_back(e); ++i; break;
                case L'z':
                    ++i;
                    while (i < source_.size() && iswspace(source_[i])) ++i;
                    break;
                case L'x': {
                    if (i + 2 >= source_.size() || !IsHex(source_[i + 1]) || !IsHex(source_[i + 2])) {
                        Fail(L"\\x needs two hexadecimal digits");
                        return false;
                    }
                    out->push_back(static_cast<wchar_t>(HexValue(source_[i + 1]) * 16 + HexValue(source_[i + 2])));
                    i += 3;
                    break;
                }
                case L'u': {
                    if (i + 1 >= source_.size() || source_[i + 1] != L'{') {
                        Fail(L"\\u needs {hexadecimal digits}");
                        return false;
                    }
                    i += 2;
                    unsigned long cp = 0;
                    const size_t start = i;
                    while (i < source_.size() && IsHex(source_[i]) && i - start < 6) cp = cp * 16 + HexValue(source_[i++]);
                    if (i == start || i >= source_.size() || source_[i] != L'}' || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) {
                        Fail(L"\\u{...} is not a character");
                        return false;
                    }
                    ++i;
                    AppendCodePoint(out, cp);
                    break;
                }
                default:
                    if (IsDigit(e)) {
                        int value = 0, count = 0;
                        while (count < 3 && i < source_.size() && IsDigit(source_[i])) value = value * 10 + (source_[i++] - L'0'), ++count;
                        if (value > 255) {
                            Fail(L"a decimal escape is above 255");
                            return false;
                        }
                        out->push_back(static_cast<wchar_t>(value));
                        break;
                    }
                    Fail(std::wstring(L"an unknown escape \\") + e);
                    return false;
            }
        }
    }

    bool IsSymbol(const wchar_t *symbol) const { return token_.kind == Tok::Symbol && token_.text == symbol; }
    bool IsWord(const wchar_t *word) const { return token_.kind == Tok::Name && token_.text == word; }

    bool Expect(const wchar_t *symbol) {
        if (!IsSymbol(symbol)) {
            Fail(std::wstring(L"expected '") + symbol + L"'");
            return false;
        }
        return Advance();
    }

    // Lua's operator priorities: left and right binding power.
    struct Priority {
        Op op;
        int left, right;
    };

    bool BinaryOp(Priority *out) const {
        static const struct {
            const wchar_t *text;
            Priority priority;
        } kOps[] = {
            {L"or", {Op::Or, 1, 1}},    {L"and", {Op::And, 2, 2}}, {L"<", {Op::Lt, 3, 3}},    {L">", {Op::Gt, 3, 3}},
            {L"<=", {Op::Le, 3, 3}},    {L">=", {Op::Ge, 3, 3}},   {L"~=", {Op::Ne, 3, 3}},   {L"==", {Op::Eq, 3, 3}},
            {L"..", {Op::Concat, 9, 8}}, {L"+", {Op::Add, 10, 10}}, {L"-", {Op::Sub, 10, 10}}, {L"*", {Op::Mul, 11, 11}},
            {L"/", {Op::Div, 11, 11}},  {L"//", {Op::IDiv, 11, 11}}, {L"%", {Op::Mod, 11, 11}}, {L"^", {Op::Pow, 14, 13}},
        };
        if (token_.kind != Tok::Symbol && token_.kind != Tok::Name) return false;
        for (const auto &op : kOps)
            if (token_.text == op.text) {
                if (token_.kind == Tok::Name && op.text[0] != L'a' && op.text[0] != L'o') continue;
                *out = op.priority;
                return true;
            }
        return false;
    }

    static constexpr int kUnaryPriority = 12;

    int SubExpression(int limit) {
        if (++depth_ > kMaxDepth) return Fail(L"the expression nests too deeply");
        int left;
        if (IsWord(L"not") || IsSymbol(L"-") || IsSymbol(L"#")) {
            Node node;
            node.op = IsWord(L"not") ? Op::Not : IsSymbol(L"-") ? Op::Neg : Op::Len;
            if (!Advance()) return -1;
            node.a = SubExpression(kUnaryPriority);
            if (failed_) return -1;
            left = Add(std::move(node));
        } else {
            left = Simple();
        }
        Priority priority;
        while (!failed_ && BinaryOp(&priority) && priority.left > limit) {
            if (!Advance()) return -1;
            Node node;
            node.op = priority.op;
            node.a = left;
            node.b = SubExpression(priority.right);
            if (failed_) return -1;
            left = Add(std::move(node));
        }
        --depth_;
        return left;
    }

    int Simple() {
        if (failed_) return -1;
        Node node;
        switch (token_.kind) {
            case Tok::Number:
                node.constant = Value::Number(token_.number);
                if (!Advance()) return -1;
                return Add(std::move(node));
            case Tok::String:
                node.constant = Value::String(token_.text);
                if (!Advance()) return -1;
                return Add(std::move(node));
            case Tok::End:
                return Fail(L"an expression is missing");
            default: break;
        }
        if (IsWord(L"nil") || IsWord(L"true") || IsWord(L"false")) {
            if (!IsWord(L"nil")) node.constant = Value::Boolean(IsWord(L"true"));
            if (!Advance()) return -1;
            return Add(std::move(node));
        }
        if (IsSymbol(L"{")) return TableConstructor();
        return Suffixed();
    }

    int TableConstructor() {
        if (!Advance()) return -1;
        Node node;
        node.op = Op::Table;
        while (!failed_ && !IsSymbol(L"}")) {
            std::wstring key;
            // name = value: a field. The next token after the name decides, so look past spaces.
            const size_t after = source_.find_first_not_of(L" \t\r\n", position_);
            const bool assigns = after != std::wstring_view::npos && source_[after] == L'=' && source_.substr(after, 2) != L"==";
            if (token_.kind == Tok::Name && !IsKeyword(token_.text) && assigns) {
                key = token_.text;
                if (!Advance() || !Expect(L"=")) return -1;
            } else if (IsSymbol(L"[")) {
                return Fail(L"a table key in brackets is not available in expressions");
            }
            const int value = SubExpression(0);
            if (failed_) return -1;
            node.items.push_back(value);
            node.keys.push_back(key);
            if (IsSymbol(L",")) {
                if (!Advance()) return -1;
            } else if (!IsSymbol(L"}")) {
                return Fail(L"expected ',' or '}'");
            }
        }
        if (!Expect(L"}")) return -1;
        return Add(std::move(node));
    }

    // The dotted path a node names, when every key on the way is written as a name: a.b.c.
    bool PathOf(int index, std::wstring *out) const {
        const Node &node = (*nodes_)[index];
        if (node.op == Op::Name) {
            *out = node.name;
            return true;
        }
        if (node.op == Op::Index) {
            const Node &key = (*nodes_)[node.b];
            if (key.op != Op::Const || key.constant.type() != Value::Type::String) return false;
            if (!PathOf(node.a, out)) return false;
            *out += L"." + key.constant.string();
            return true;
        }
        return false;
    }

    int Suffixed() {
        int current;
        if (IsSymbol(L"(")) {
            if (!Advance()) return -1;
            current = SubExpression(0);
            if (failed_ || !Expect(L")")) return -1;
        } else if (token_.kind == Tok::Name && !IsKeyword(token_.text)) {
            Node node;
            node.op = Op::Name;
            node.name = token_.text;
            if (!Advance()) return -1;
            current = Add(std::move(node));
        } else {
            return Fail(L"unexpected '" + token_.text + L"'");
        }
        while (!failed_) {
            if (IsSymbol(L".")) {
                if (!Advance()) return -1;
                if (token_.kind != Tok::Name) return Fail(L"expected a name after '.'");
                std::wstring path;
                if (PathOf(current, &path) && path == L"math" && (token_.text == L"pi" || token_.text == L"huge")) {
                    // Constants rather than data.
                    Node constant;
                    constant.constant = Value::Number(token_.text == L"pi" ? 3.14159265358979323846 : HUGE_VAL);
                    if (!Advance()) return -1;
                    current = Add(std::move(constant));
                    continue;
                }
                Node key;
                key.constant = Value::String(token_.text);
                if (!Advance()) return -1;
                Node index;
                index.op = Op::Index;
                index.a = current;
                index.b = Add(std::move(key));
                current = Add(std::move(index));
            } else if (IsSymbol(L"[")) {
                if (!Advance()) return -1;
                Node index;
                index.op = Op::Index;
                index.a = current;
                index.b = SubExpression(0);
                if (failed_ || !Expect(L"]")) return -1;
                current = Add(std::move(index));
            } else if (IsSymbol(L"(")) {
                current = Call(current);
            } else if (IsSymbol(L":")) {
                return Fail(L"method calls (a:b()) are not available; call the function with the value instead");
            } else {
                break;
            }
        }
        return current;
    }

    int Call(int callee) {
        std::wstring path;
        if (!PathOf(callee, &path)) return Fail(L"only a function named directly can be called");
        if (!Advance()) return -1;
        Node node;
        while (!failed_ && !IsSymbol(L")")) {
            node.items.push_back(SubExpression(0));
            if (failed_) return -1;
            if (IsSymbol(L",")) {
                if (!Advance()) return -1;
                if (IsSymbol(L")")) return Fail(L"an argument is missing");
            } else if (!IsSymbol(L")")) {
                return Fail(L"expected ',' or ')'");
            }
        }
        if (!Expect(L")")) return -1;
        // The callee's own nodes stay in the list but nothing reaches them, so they are not counted
        // as data the expression reads.
        if (const BuiltinInfo *info = FindBuiltin(path)) {
            const int count = static_cast<int>(node.items.size());
            if (count < info->min || (info->max >= 0 && count > info->max))
                return Fail(L"wrong number of arguments to " + path);
            node.op = Op::Call;
            node.builtin = info->builtin;
            return Add(std::move(node));
        }
        if (mode_ != Mode::Action) {
            if (!failed_) unknown_ = true;
            return Fail(L"unknown function " + path);
        }
        node.op = Op::UserCall;
        node.name = path;
        return Add(std::move(node));
    }

    std::wstring_view source_;
    Mode mode_;
    std::vector<Node> *nodes_;
    std::vector<int> heights_;  // of each node in nodes_ (Add)
    Token token_;
    size_t position_ = 0;
    int depth_ = 0;
    bool failed_ = false, unknown_ = false;
    std::wstring message_;
    size_t failAt_ = 0;
};

// The nodes reachable from `root`, and which of them a static path extends (a in a.b).
void Walk(const std::vector<Node> &nodes, int index, std::vector<int> *order) {
    if (index < 0) return;
    order->push_back(index);
    const Node &node = nodes[index];
    Walk(nodes, node.a, order);
    Walk(nodes, node.b, order);
    for (int item : node.items) Walk(nodes, item, order);
}

bool StaticPath(const std::vector<Node> &nodes, int index, std::wstring *out) {
    const Node &node = nodes[index];
    if (node.op == Op::Name) {
        *out = node.name;
        return true;
    }
    if (node.op != Op::Index) return false;
    const Node &key = nodes[node.b];
    if (key.op != Op::Const || key.constant.type() != Value::Type::String) return false;
    if (!StaticPath(nodes, node.a, out)) return false;
    *out += L"." + key.constant.string();
    return true;
}

std::vector<std::wstring> CollectPaths(const std::vector<Node> &nodes, int root) {
    std::vector<int> reachable;
    Walk(nodes, root, &reachable);
    std::set<int> extended;
    for (int index : reachable) {
        const Node &node = nodes[index];
        if (node.op == Op::Index && nodes[node.b].op == Op::Const && nodes[node.b].constant.type() == Value::Type::String)
            extended.insert(node.a);
    }
    std::vector<std::wstring> paths;
    for (int index : reachable) {
        if (extended.count(index)) continue;
        std::wstring path;
        if (!StaticPath(nodes, index, &path)) continue;
        if (std::find(paths.begin(), paths.end(), path) == paths.end()) paths.push_back(path);
    }
    return paths;
}

bool ContainsOp(const std::vector<Node> &nodes, int index, Op op, int skip) {
    if (index < 0) return false;
    const Node &node = nodes[index];
    if (index != skip && node.op == op) return true;
    if (ContainsOp(nodes, node.a, op, skip) || ContainsOp(nodes, node.b, op, skip)) return true;
    for (int item : node.items)
        if (ContainsOp(nodes, item, op, skip)) return true;
    return false;
}

// Whether the expression from `index` calls the built-in function `builtin`.
bool ContainsCall(const std::vector<Node> &nodes, int index, Builtin builtin) {
    if (index < 0) return false;
    const Node &node = nodes[index];
    if (node.op == Op::Call && node.builtin == builtin) return true;
    if (ContainsCall(nodes, node.a, builtin) || ContainsCall(nodes, node.b, builtin)) return true;
    for (int item : node.items)
        if (ContainsCall(nodes, item, builtin)) return true;
    return false;
}

// The days from 1970-01-01 to a day of the proleptic Gregorian calendar.
long long DaysFromCivil(long long y, unsigned m, unsigned d) {
    y -= m <= 2;
    const long long era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = (unsigned)(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (long long)doe - 719468;
}

// "YYYY-MM-DD", a day there is, years 1 to 9999.
bool ParseDay(const std::wstring &text, long long *days) {
    if (text.size() != 10 || text[4] != L'-' || text[7] != L'-') return false;
    unsigned v[3] = {0, 0, 0};
    const size_t at[3] = {0, 5, 8}, len[3] = {4, 2, 2};
    for (int k = 0; k < 3; ++k)
        for (size_t i = at[k]; i < at[k] + len[k]; ++i) {
            if (text[i] < L'0' || text[i] > L'9') return false;
            v[k] = v[k] * 10 + (text[i] - L'0');
        }
    static const unsigned kLast[] = {31, 29, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (v[0] < 1 || v[1] < 1 || v[1] > 12 || v[2] < 1 || v[2] > kLast[v[1] - 1]) return false;
    const bool leap = (v[0] % 4 == 0 && v[0] % 100 != 0) || v[0] % 400 == 0;
    if (v[1] == 2 && v[2] == 29 && !leap) return false;
    *days = DaysFromCivil(v[0], v[1], v[2]);
    return true;
}

bool ContainsMotion(const std::vector<Node> &nodes, int index, int skip) {
    if (index < 0) return false;
    const Node &node = nodes[index];
    if (index != skip && node.op == Op::Call && (node.builtin == Builtin::Tween || node.builtin == Builtin::Spring)) return true;
    if (ContainsMotion(nodes, node.a, skip) || ContainsMotion(nodes, node.b, skip)) return true;
    for (int item : node.items)
        if (ContainsMotion(nodes, item, skip)) return true;
    return false;
}

}  // namespace

bool IsName(std::wstring_view name) {
    if (name.empty() || !IsNameStart(name[0])) return false;
    for (wchar_t c : name)
        if (!IsNameChar(c)) return false;
    return !IsKeyword(name);
}

bool Compile(std::wstring_view source, Mode mode, Expression *out, std::wstring *error, bool *unknown) {
    if (source.size() > kMaxSource) {
        if (error) *error = L"the expression is too long";
        return false;
    }
    Expression e;
    e.source_ = std::wstring(source);
    e.mode_ = mode;
    Parser parser(source, mode, &e.nodes_);
    int root = -1;
    if (!parser.Run(&root, error)) {
        if (unknown) *unknown = parser.unknown();
        return false;
    }
    e.root_ = root;
    auto fail = [&](const wchar_t *what) {
        if (error) *error = what;
        return false;
    };
    if (mode == Mode::Action) {
        const Node &top = e.nodes_[root];
        std::wstring path;
        if (top.op == Op::UserCall) {
            e.callee_ = top.name;
            e.args_ = top.items;
        } else if (StaticPath(e.nodes_, root, &path)) {
            e.callee_ = path;  // a function named without arguments: on:press={finish}
        } else {
            return fail(L"an event handler must call a function, e.g. finish(t) or Service.finish(t.id)");
        }
        if (top.op == Op::UserCall ? ContainsOp(e.nodes_, root, Op::UserCall, root) : false)
            return fail(L"an event handler calls one function; its arguments may only use the built-in ones");
        for (int arg : e.args_) {
            for (const std::wstring &p : CollectPaths(e.nodes_, arg))
                if (std::find(e.paths_.begin(), e.paths_.end(), p) == e.paths_.end()) e.paths_.push_back(p);
        }
    } else {
        e.paths_ = CollectPaths(e.nodes_, root);
    }
    // days() counts from today, which it reads from Time: what reads it changes with the day. Time.at()
    // reads the time, somewhere else.
    if (ContainsCall(e.nodes_, root, Builtin::Days) && std::find(e.paths_.begin(), e.paths_.end(), L"Time.day") == e.paths_.end())
        e.paths_.push_back(L"Time.day");
    if (ContainsCall(e.nodes_, root, Builtin::TimeAt) && std::find(e.paths_.begin(), e.paths_.end(), L"Time.at") == e.paths_.end())
        e.paths_.push_back(L"Time.at");
    if (ContainsCall(e.nodes_, root, Builtin::TimeFormat) && std::find(e.paths_.begin(), e.paths_.end(), L"Time.format") == e.paths_.end())
        e.paths_.push_back(L"Time.format");
    // tween() and spring() wrap a whole attribute value.
    const Node &top = e.nodes_[root];
    const bool topMotion = mode == Mode::Value && top.op == Op::Call && (top.builtin == Builtin::Tween || top.builtin == Builtin::Spring);
    if (ContainsMotion(e.nodes_, root, topMotion ? root : -1))
        return fail(L"tween() and spring() must wrap the whole value");
    if (topMotion) {
        auto constant = [&](size_t i, double fallback) {
            if (top.items.size() <= i) return fallback;
            const Node &n = e.nodes_[top.items[i]];
            return n.op == Op::Const && n.constant.type() == Value::Type::Number ? n.constant.number() : fallback;
        };
        if (top.builtin == Builtin::Tween) {
            e.motion_.kind = Motion::Kind::Tween;
            e.motion_.seconds = std::clamp(constant(1, 0.3), 0.0, 10.0);
        } else {
            e.motion_.kind = Motion::Kind::Spring;
            e.motion_.stiffness = std::clamp(constant(1, 0.15), 0.01, 1.0);
            e.motion_.damping = std::clamp(constant(2, 0.8), 0.01, 1.0);
        }
    }
    *out = std::move(e);
    return true;
}

// --- evaluating -----------------------------------------------------------------------------

namespace {

std::wstring MapCase(const std::wstring &text, DWORD flags) {
    if (text.empty()) return text;
    const int size = LCMapStringEx(LOCALE_NAME_INVARIANT, flags, text.c_str(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr, 0);
    if (size <= 0) return text;
    std::wstring out(static_cast<size_t>(size), L'\0');
    LCMapStringEx(LOCALE_NAME_INVARIANT, flags, text.c_str(), static_cast<int>(text.size()), out.data(), size, nullptr, nullptr, 0);
    return out;
}

// Where each character (code point) starts in UTF-16 text.
std::vector<size_t> CharacterStarts(const std::wstring &text) {
    std::vector<size_t> starts;
    for (size_t i = 0; i < text.size(); ++i) {
        starts.push_back(i);
        if (text[i] >= 0xD800 && text[i] <= 0xDBFF && i + 1 < text.size() && text[i + 1] >= 0xDC00 && text[i + 1] <= 0xDFFF) ++i;
    }
    return starts;
}

constexpr size_t kMaxResult = kMaxString;  // characters a string built by an expression may reach

// string.format with the conversions %d %i %x %X %f %F %e %E %g %G %s and %%.
Value Format(const std::vector<Value> &args) {
    if (args.empty() || args[0].type() != Value::Type::String) return {};
    const std::wstring &f = args[0].string();
    std::wstring out;
    size_t next = 1;
    for (size_t i = 0; i < f.size(); ++i) {
        if (f[i] != L'%') {
            out.push_back(f[i]);
            continue;
        }
        if (++i >= f.size()) return {};
        if (f[i] == L'%') {
            out.push_back(L'%');
            continue;
        }
        std::wstring spec = L"%";
        while (i < f.size() && wcschr(L"-+ #0", f[i]) && spec.size() < 6) spec.push_back(f[i++]);
        for (int d = 0; d < 2 && i < f.size() && IsDigit(f[i]); ++d) spec.push_back(f[i++]);
        if (i < f.size() && f[i] == L'.') {
            spec.push_back(f[i++]);
            for (int d = 0; d < 2 && i < f.size() && IsDigit(f[i]); ++d) spec.push_back(f[i++]);
        }
        if (i >= f.size() || next >= args.size()) return {};
        const wchar_t conversion = f[i];
        const Value &arg = args[next++];
        wchar_t buffer[128];
        if (conversion == L's') {
            out += ToText(arg);
        } else if (wcschr(L"dixX", conversion)) {
            double n;
            if (!ToNumber(arg, &n) || n != std::floor(n) || std::fabs(n) > 9.2e18) return {};
            spec += L"ll";
            spec.push_back(conversion == L'i' ? L'd' : conversion);
            swprintf(buffer, 128, spec.c_str(), static_cast<long long>(n));
            out += buffer;
        } else if (wcschr(L"fFeEgG", conversion)) {
            double n;
            if (!ToNumber(arg, &n)) return {};
            spec.push_back(conversion);
            swprintf(buffer, 128, spec.c_str(), n);
            out += buffer;
        } else {
            return {};
        }
        if (out.size() > kMaxResult) return {};
    }
    return Value::String(std::move(out));
}

class Evaluator {
public:
    Evaluator(const std::vector<Node> &nodes, const Scope &scope, Budget *budget, Watch *watch)
        : nodes_(nodes), scope_(scope), budget_(budget), watch_(watch) {}

    // A node's value, used as a value: a table it is may be read whole (Watch).
    Value Eval(int index) {
        Value v = Step(index);
        if (watch_ && v.type() == Value::Type::Table) watch_->Whole(v.table());
        return v;
    }

private:
    // A node's value, before whoever takes it says how.
    Value Step(int index) {
        if (budget_->exhausted || --budget_->steps < 0) {
            budget_->exhausted = true;
            return {};
        }
        const Node &node = nodes_[index];
        switch (node.op) {
            case Op::Const: return node.constant;
            case Op::Name: {
                Value v;
                return scope_.Lookup(node.name, &v) ? v : Value();
            }
            case Op::Index: {
                // Reading one field by its written name is not reading the table whole.
                const Value object = Step(node.a);
                if (object.type() != Value::Type::Table) return {};
                const Node &key = nodes_[node.b];
                if (watch_) {
                    if (key.op == Op::Const && key.constant.type() == Value::Type::String) watch_->Field(object.table(), key.constant.string());
                    else watch_->Whole(object.table());
                }
                return object.table()->Get(Eval(node.b));
            }
            case Op::Table: {
                auto table = std::make_shared<Table>();
                for (size_t i = 0; i < node.items.size(); ++i) {
                    Value v = Eval(node.items[i]);
                    if (node.keys[i].empty()) table->list.push_back(std::move(v));
                    else table->fields[node.keys[i]] = std::move(v);
                }
                return Value::Of(std::move(table));
            }
            case Op::Call: return CallBuiltin(node);
            case Op::UserCall: return {};  // only the top of an action, which Arguments handles
            case Op::Not: return Value::Boolean(!Eval(node.a).truthy());
            case Op::Neg: {
                double n;
                return ToNumber(Eval(node.a), &n) ? Value::Number(-n) : Value();
            }
            case Op::Len: {
                const Value v = Eval(node.a);
                if (v.type() == Value::Type::String) return Value::Number(static_cast<double>(CharacterStarts(v.string()).size()));
                if (v.type() == Value::Type::Table) return Value::Number(static_cast<double>(v.table()->list.size()));
                return {};
            }
            case Op::And: {
                Value left = Eval(node.a);
                return left.truthy() ? Eval(node.b) : left;
            }
            case Op::Or: {
                Value left = Eval(node.a);
                return left.truthy() ? left : Eval(node.b);
            }
            case Op::Eq: return Value::Boolean(Eval(node.a) == Eval(node.b));
            case Op::Ne: return Value::Boolean(Eval(node.a) != Eval(node.b));
            case Op::Lt: case Op::Le: case Op::Gt: case Op::Ge: return Compare(node.op, Eval(node.a), Eval(node.b));
            case Op::Concat: {
                const Value left = Eval(node.a), right = Eval(node.b);
                auto joinable = [](const Value &v) { return v.type() == Value::Type::String || v.type() == Value::Type::Number; };
                if (!joinable(left) || !joinable(right)) return {};
                std::wstring text = ToText(left) + ToText(right);
                if (text.size() > kMaxResult) return {};
                return Value::String(std::move(text));
            }
            default: return Arithmetic(node.op, Eval(node.a), Eval(node.b));
        }
    }

private:
    static Value Compare(Op op, const Value &a, const Value &b) {
        int order;
        if (a.type() == Value::Type::Number && b.type() == Value::Type::Number) {
            if (std::isnan(a.number()) || std::isnan(b.number())) return Value::Boolean(false);
            order = a.number() < b.number() ? -1 : a.number() > b.number() ? 1 : 0;
        } else if (a.type() == Value::Type::String && b.type() == Value::Type::String) {
            order = a.string().compare(b.string());
        } else {
            return {};
        }
        switch (op) {
            case Op::Lt: return Value::Boolean(order < 0);
            case Op::Le: return Value::Boolean(order <= 0);
            case Op::Gt: return Value::Boolean(order > 0);
            default: return Value::Boolean(order >= 0);
        }
    }

    static Value Arithmetic(Op op, const Value &a, const Value &b) {
        double x, y;
        if (!ToNumber(a, &x) || !ToNumber(b, &y)) return {};
        switch (op) {
            case Op::Add: return Value::Number(x + y);
            case Op::Sub: return Value::Number(x - y);
            case Op::Mul: return Value::Number(x * y);
            case Op::Div: return Value::Number(x / y);
            case Op::IDiv: return Value::Number(std::floor(x / y));
            case Op::Mod: {
                if (y == 0) return Value::Number(std::nan(""));
                double m = std::fmod(x, y);
                if (m != 0 && ((m < 0) != (y < 0))) m += y;  // Lua: the result takes the divisor's sign
                return Value::Number(m);
            }
            case Op::Pow: return Value::Number(std::pow(x, y));
            default: return {};
        }
    }

    Value CallBuiltin(const Node &node) {
        std::vector<Value> args;
        args.reserve(node.items.size());
        for (int item : node.items) args.push_back(Eval(item));
        auto number = [&](size_t i, double *out) { return i < args.size() && ToNumber(args[i], out); };
        double x = 0, y = 0, z = 0;
        switch (node.builtin) {
            case Builtin::Floor: return number(0, &x) ? Value::Number(std::floor(x)) : Value();
            case Builtin::Ceil: return number(0, &x) ? Value::Number(std::ceil(x)) : Value();
            case Builtin::Abs: return number(0, &x) ? Value::Number(std::fabs(x)) : Value();
            case Builtin::Sqrt: return number(0, &x) ? Value::Number(std::sqrt(x)) : Value();
            case Builtin::Sin: return number(0, &x) ? Value::Number(std::sin(x)) : Value();
            case Builtin::Cos: return number(0, &x) ? Value::Number(std::cos(x)) : Value();
            case Builtin::Atan:
                if (!number(0, &x)) return {};
                if (args.size() < 2) return Value::Number(std::atan(x));
                return number(1, &y) ? Value::Number(std::atan2(x, y)) : Value();
            case Builtin::Min:
            case Builtin::Max: {
                if (!number(0, &x)) return {};
                for (size_t i = 1; i < args.size(); ++i) {
                    if (!number(i, &y)) return {};
                    x = node.builtin == Builtin::Min ? std::min(x, y) : std::max(x, y);
                }
                return Value::Number(x);
            }
            case Builtin::Round: {
                if (!number(0, &x)) return {};
                double digits = 0;
                if (args.size() > 1 && (!number(1, &digits) || digits != std::floor(digits) || digits < 0 || digits > 10)) return {};
                const double scale = std::pow(10.0, digits);
                return Value::Number(std::round(x * scale) / scale);
            }
            // The days from today, as Time says it is, to a date written YYYY-MM-DD: negative once it
            // is past, nil for anything else or without a Time to read.
            case Builtin::Days: {
                Value time;
                long long to = 0;
                if (args[0].type() != Value::Type::String || !ParseDay(args[0].string(), &to) || !scope_.Lookup(L"Time", &time) || !time.table())
                    return {};
                if (watch_)
                    for (const wchar_t *field : {L"year", L"month", L"day"}) watch_->Field(time.table(), field);
                const Value year = time.table()->Field(L"year"), month = time.table()->Field(L"month"), day = time.table()->Field(L"day");
                if (year.type() != Value::Type::Number || month.type() != Value::Type::Number || day.type() != Value::Type::Number) return {};
                // Converting a double outside an integer's range is undefined: only a calendar date is
                // counted from.
                const auto within = [](double v, double low, double high) { return std::isfinite(v) && v >= low && v <= high; };
                if (!within(year.number(), 1, 9999) || !within(month.number(), 1, 12) || !within(day.number(), 1, 31)) return {};
                const long long today = DaysFromCivil((long long)year.number(), (unsigned)month.number(), (unsigned)day.number());
                return Value::Number((double)(to - today));
            }
            case Builtin::Clamp:
                if (!number(0, &x) || !number(1, &y) || !number(2, &z)) return {};
                return Value::Number(std::min(std::max(x, y), z));
            case Builtin::Lerp:
                if (!number(0, &x) || !number(1, &y) || !number(2, &z)) return {};
                return Value::Number(x + (y - x) * z);
            case Builtin::Upper:
            case Builtin::Lower: {
                const Value &v = args[0];
                if (v.type() != Value::Type::String && v.type() != Value::Type::Number) return {};
                return Value::String(MapCase(ToText(v), node.builtin == Builtin::Upper ? LCMAP_UPPERCASE : LCMAP_LOWERCASE));
            }
            case Builtin::Len: {
                const Value &v = args[0];
                if (v.type() == Value::Type::String) return Value::Number(static_cast<double>(CharacterStarts(v.string()).size()));
                if (v.type() == Value::Type::Table) return Value::Number(static_cast<double>(v.table()->list.size()));
                return {};
            }
            case Builtin::Sub: {
                const Value &v = args[0];
                if (v.type() != Value::Type::String && v.type() != Value::Type::Number) return {};
                const std::wstring text = ToText(v);
                const std::vector<size_t> starts = CharacterStarts(text);
                const double count = static_cast<double>(starts.size());
                double i, j = -1;
                if (!number(1, &i) || (args.size() > 2 && !number(2, &j))) return {};
                // A NaN passes none of the comparisons below and would reach the index as an undefined
                // size_t (0/0 crashed the overlay); infinities have no position either. Lua refuses
                // both ("no integer representation"); here they are nil.
                if (!std::isfinite(i) || !std::isfinite(j)) return {};
                i = std::floor(i), j = std::floor(j);
                if (i < 0) i = std::max(count + i + 1, 1.0);
                else if (i == 0) i = 1;
                if (j < 0) j = count + j + 1;
                else if (j > count) j = count;
                if (i > j) return Value::String(L"");
                const size_t from = starts[static_cast<size_t>(i) - 1];
                const size_t to = static_cast<size_t>(j) < starts.size() ? starts[static_cast<size_t>(j)] : text.size();
                return Value::String(text.substr(from, to - from));
            }
            case Builtin::Format: return Format(args);
            case Builtin::ToString: {
                const Value &v = args[0];
                if (v.nil()) return Value::String(L"nil");
                if (v.type() == Value::Type::Table) return Value::String(L"table");
                return Value::String(ToText(v));
            }
            case Builtin::ToNumber: return number(0, &x) ? Value::Number(x) : Value();
            case Builtin::Tween:
            case Builtin::Spring: return args[0];
            case Builtin::Translate: {
                Value words = scope_.Translate(args[0], args.size() > 1 ? args[1] : Value());
                if (words.type() == Value::Type::String && words.string().size() > kMaxResult) return {};
                return words;
            }
            case Builtin::TimeAt: return scope_.TimeAt(args[0]);
            case Builtin::TimeFormat: {
                args.resize(3);
                // It changes with the seconds only where the pattern writes them.
                if (Value time; watch_ && scope_.Lookup(L"Time", &time) && time.table())
                    watch_->Field(time.table(), args[0].type() == Value::Type::String && timeformat::HasSeconds(args[0].string()) ? L"second" : L"minute");
                return scope_.TimeFormat(args[0], args[1], args[2]);
            }
        }
        return {};
    }

    const std::vector<Node> &nodes_;
    const Scope &scope_;
    Budget *budget_;
    Watch *watch_;
};

}  // namespace

Value Scope::Translate(const Value &key, const Value &) const {
    if (key.type() != Value::Type::String && key.type() != Value::Type::Number) return {};
    return Value::String(ToText(key));
}

Value Scope::TimeAt(const Value &) const { return {}; }
Value Scope::TimeFormat(const Value &, const Value &, const Value &) const { return {}; }

Value Evaluate(const Expression &expression, const Scope &scope, Budget *budget, Watch *watch) {
    if (expression.root_ < 0 || expression.mode_ != Mode::Value) return {};
    Budget local;
    Budget *b = budget ? budget : &local;
    Value v = Evaluator(expression.nodes_, scope, b, watch).Eval(expression.root_);
    return b->exhausted ? Value() : v;
}

bool Arguments(const Expression &expression, const Scope &scope, std::vector<Value> *out, Budget *budget, Watch *watch) {
    out->clear();
    if (expression.root_ < 0 || expression.mode_ != Mode::Action) return false;
    Budget local;
    Budget *b = budget ? budget : &local;
    Evaluator evaluator(expression.nodes_, scope, b, watch);
    for (int arg : expression.args_) out->push_back(evaluator.Eval(arg));
    return !b->exhausted;
}

std::vector<FunctionInfo> Functions() {
    std::vector<FunctionInfo> out;
    for (const BuiltinInfo &info : kBuiltins) out.push_back({info.name, info.min, info.max});
    return out;
}

}  // namespace animelogon::expr
