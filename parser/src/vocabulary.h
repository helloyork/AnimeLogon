// The words the language server (lspservice.h) completes and describes with, past the names the
// readers list themselves: what each element of component.alc takes, where it is written, and the
// values each attribute takes; the names a script has, with how each function is called; and how
// the markup's functions are called.
//
// The readers stay the only judge of what is accepted. The tests (tests/lsp_tests.cpp) read every
// element here, with each of its attributes, its example and every value it lists, through
// alc::Parse; they check the markup's functions against expr::Functions both ways; and they run
// every Lua name in the script it is said to be in. What is written here cannot drift from what is
// taken without a test failing.
#pragma once

#include <string>
#include <vector>

namespace animelogon::lsp {

struct AttributeWord {
    std::wstring name;                  // "anchor", "on:click", "bind:value"
    std::wstring about;                 // one sentence
    std::vector<std::wstring> values;   // the words it takes, when it takes one of a few
    bool several = false;               // several of `values`, apart by spaces ("animation shadow")
    bool required = false;
    std::wstring example;               // a value the readers take, as written: "fade", "{Settings.ink}"
    std::wstring sample;                // for the tests, when the element's own sample does not suit it
};

struct ElementWord {
    // Where it is written, as lspsource.h's Section names the place: "" at the top level of the
    // file (where a <div> is a panel), "markup" inside a panel, "settings", "feed", "store", "var",
    // "permissions", "namespace", "fetch", "strings".
    std::wstring section;
    std::wstring name;
    std::wstring about;
    std::vector<AttributeWord> attributes;
    // For the tests: a whole component.alc holding the element, with '@' where its attributes go.
    std::wstring sample;
};

// Every element, in the order a list of them is best read in.
const std::vector<ElementWord> &Elements();
// The element `name` written in `section` (Section's word; "properties" is read as "settings"), or null.
const ElementWord *FindWord(const std::wstring &section, const std::wstring &name);
const AttributeWord *FindAttribute(const ElementWord &element, const std::wstring &name);

// A name a script has: a function, a table of functions or values, or a value.
enum Scripts : unsigned { kInterface = 1, kBackground = 2, kBothScripts = 3 };
struct LuaWord {
    std::wstring name;       // as written: "every", "json.decode", "Store", "string.format"
    std::wstring signature;  // how it is called, "every(seconds, fn)"; empty for what is not called
    std::wstring about;
    unsigned scripts = kBothScripts;
    bool lua = false;        // Lua's own (string.format), not AnimeLogon's
};
const std::vector<LuaWord> &LuaWords();
const LuaWord *FindLua(const std::wstring &name, unsigned script);

// A function the markup calls by name: how, and what it does.
struct FunctionWord {
    std::wstring name;       // "clamp", "math.floor", "Time.at"
    std::wstring signature;  // "clamp(x, lo, hi)"
    std::wstring about;
};
const std::vector<FunctionWord> &MarkupFunctions();
const FunctionWord *FindFunction(const std::wstring &name);

// A signature's parameters, as written between its parentheses: "every(seconds, fn)" gives seconds
// and fn; "string.format(fmt, ...)" gives fmt and "...".
std::vector<std::wstring> Parameters(const std::wstring &signature);

}  // namespace animelogon::lsp
