// The compiled form of an expression (expr.h): a tree of nodes, each naming its operands by their place in
// Expression::nodes(). For expr.cpp, which makes and evaluates it, and for what works out what an
// expression may give without evaluating it (the parser's checks, slips.h). Nodes nothing reaches from
// Expression::root() -- or, for an event handler, from Expression::args() -- mean nothing.
#pragma once

#include <string>
#include <vector>

#include "animelogon/expr.h"

namespace animelogon::expr {

enum class Op : unsigned char {
    Const, Name, Index, Call, UserCall, Table,
    Neg, Not, Len,
    Add, Sub, Mul, Div, IDiv, Mod, Pow, Concat,
    Eq, Ne, Lt, Le, Gt, Ge, And, Or,
};

enum class Builtin {
    Floor, Ceil, Abs, Min, Max, Sqrt, Sin, Cos, Atan, Round, Clamp, Lerp,
    Upper, Lower, Sub, Len, Format, ToString, ToNumber, Tween, Spring, Days, Translate, TimeAt, TimeFormat,
};

struct Node {
    Op op = Op::Const;
    int a = -1, b = -1;               // operands; Index: object and key
    Value constant;                   // Const
    std::wstring name;                // Name; UserCall: the callee
    std::vector<int> items;           // Call, UserCall: arguments; Table: values
    std::vector<std::wstring> keys;   // Table: a field's name, or empty for the next list item
    Builtin builtin = Builtin::Floor;  // Call
};

}  // namespace animelogon::expr
