// Reading a format 2 component's Lua script without running it: just enough of Lua's lexical rules
// -- names, strings, long brackets, comments -- to find what the script says in so many words. Used
// for component_check's warnings (variables the markup reads that the script never seems to set,
// methods it calls that <permissions> does not declare), and to refuse a frontend script that sets
// one of the names the markup reads as AnimeLogon's own data.
//
// It reads; it never decides what the script does at run time. Anything a script computes rather
// than writes out is not seen here, and the lock screen treats what is not seen as not there.
#pragma once

#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace animelogon::luascan {

struct Token {
    enum class Kind { Name, Keyword, String, Number, Symbol } kind = Kind::Symbol;
    std::wstring text;  // a string's words, its simple escapes read (\n \t \\ \" \')
    int line = 1;
};

// The script's tokens, comments left out. A script that does not lex (an unclosed string, say) gives
// the tokens up to there: the import refuses it anyway, as it does not compile.
std::vector<Token> Tokens(std::wstring_view source);

// The names the script assigns as globals in so many words: `name = ...` as a statement (not a
// table's field, not after `local`, not a.name or a:name) and `function name(`.
std::set<std::wstring> Globals(std::wstring_view source);
// The names it declares local: `local a, b` and `local function f`.
std::set<std::wstring> Locals(std::wstring_view source);
// Each call of a field of a global table the script writes out, as Root.name: Root.name(...),
// Root.name "x" and Root.name {...}. Not a.b.c(...), not a:name(...), nothing in a comment or a string.
std::set<std::wstring> DottedCalls(std::wstring_view source);
// The fields of the global `root` the script reads in so many words, root.<field>; with `whole` set
// when it uses `root` in any other way (passed on, indexed with [ ], iterated).
std::set<std::wstring> FieldsOf(std::wstring_view source, std::wstring_view root, bool *whole);

}  // namespace animelogon::luascan
