// What the language server (lsp.cpp) reads of the text an author is typing, without the readers: a
// component.alc may not read as a whole while it is being written, so it is scanned leniently here
// into elements, their attributes and where each is; and the place the cursor is at is told apart
// (a tag's name, an attribute, an expression, the style sheet, a script). The readers stay the only
// judge of what is accepted (checker.h); this part only finds its way round the text, to complete,
// describe and jump.
//
// Offsets are into the text as UTF-16 code units, which are also what the protocol's characters count.
#pragma once

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace animelogon::lsp {

// A place as the protocol gives it: line and character from 0, the character in UTF-16 code units.
struct Position {
    int line = 0, character = 0;
};

size_t OffsetOf(const std::wstring &text, Position p);
Position PositionOf(const std::wstring &text, size_t offset);

struct Attribute {
    std::wstring name, value;
    size_t nameStart = 0, valueStart = 0, valueEnd = 0;  // valueStart == valueEnd when it has none
    bool braced = false;                                 // name={...}: the value is the expression's text
};

struct Element {
    std::wstring name;
    std::vector<Attribute> attributes;
    size_t start = 0;     // its '<'
    size_t nameEnd = 0;   // past its name
    size_t openEnd = 0;   // past the '>' of its start tag (or where the tag broke off)
    size_t end = 0;       // past its end tag, or where it stopped for want of one
    bool selfClosed = false;
    bool tagComplete = false;  // its start tag ends with '>'
    bool ended = false;        // by its own end tag, "/>", or as an element that holds nothing (<br>, <img>...)
    std::vector<std::unique_ptr<Element>> children;
    Element *parent = nullptr;

    const Attribute *Find(const std::wstring &attribute) const;
    std::wstring Get(const std::wstring &attribute) const;
};

// The whole text as elements: the root has none of its own (its name is empty) and holds the top
// level. What is in <style> and <script> is not read as elements. A tag left open is closed where an
// enclosing one closes, or at the end.
std::unique_ptr<Element> Scan(const std::wstring &text);

// The innermost element whose extent holds `offset`; the root when none does.
const Element *ElementAt(const Element &root, size_t offset);

// Where `e`'s content ends: at its end tag, or the end of the text for the root.
size_t ContentEnd(const std::wstring &text, const Element &e);
// The {...} written directly in `e`'s content, not in its children's nor in a comment, each as the
// offsets of its two braces.
std::vector<std::pair<size_t, size_t>> Groups(const std::wstring &text, const Element &e);

// The declaration an element is in: "settings", "feed", "store", "var", "permissions", "properties",
// "namespace", "strings", "meta", "fetch" or "signal"; "markup" in a panel; "" at the top level.
std::wstring Section(const Element *e);

enum class Where {
    Text,            // between elements, in no expression
    TagName,         // the name after '<' (or after "</")
    AttributeName,   // in a start tag, where an attribute's name goes
    AttributeValue,  // in a quoted attribute value, outside braces
    Expression,      // in {...}, in the markup or in an attribute
    Style,           // in the style sheet or a style="..." value, where a property's name goes
    StyleValue,      // after a property's ':'
    Script,          // in a <script>
    Comment,
};

struct Context {
    Where where = Where::Text;
    const Element *element = nullptr;  // the element whose tag or content it is in
    std::wstring tag;                  // TagName: what is typed of it; AttributeName/Value: the tag's element
    bool closing = false;              // TagName after "</"
    std::wstring attribute;            // AttributeValue, Expression in an attribute, Style in style="..."
    std::wstring word;                 // what is typed of the word at the cursor, up to it
    size_t wordStart = 0;
    std::vector<std::wstring> chain;   // Expression and Script: the names before the word ("Settings", "date")
    std::wstring property;             // StyleValue: the property
    bool service = false;              // Script: the background script (context="service")
    size_t start = 0;                  // Expression and Script: where its text starts (past the '{')
};

Context ContextAt(const std::wstring &text, const Element &root, size_t offset);

// The call whose arguments `offset` is in, reading from `from` (Context::start): the name called as
// written ("clamp", "json.decode", "Secret.token:read") and the argument the place is at, from 0.
// Strings, and in Lua comments and long brackets, are passed over; a function being written
// (function name(...) in Lua) is not a call. Empty `callee` when it is in none.
struct Call {
    std::wstring callee;
    int argument = 0;
};
Call CallAt(const std::wstring &text, size_t from, size_t offset, bool lua);

// The functions a script of the component writes out (function name(a, b)), with their parameters
// as written: those of the background script (`service`) or of the interface script.
struct ScriptFunction {
    std::wstring name;        // "Service.setTasks", "onRefresh"
    std::wstring signature;   // "Service.setTasks(text, caller)"
    size_t at = 0;            // where its name is in the whole text
};
std::vector<ScriptFunction> ScriptFunctions(const std::wstring &text, const Element &root, bool service);
// The text of the script of that kind, empty when there is none.
std::wstring ScriptText(const std::wstring &text, const Element &root, bool service);

// The word (letters, digits, '_', '-') round `offset`, and the dotted names before it: for hover and
// definition. `start` and `end` bound the word.
struct Word {
    std::wstring text;
    size_t start = 0, end = 0;
    std::vector<std::wstring> chain;
};
Word WordAt(const std::wstring &text, size_t offset);

// What component.alc declares that expressions read by name.
struct Declared {
    std::wstring kind;   // the element: "slider", "toggle", "group", "text"... ; for a store or feed module its type
    std::wstring id;     // its id
    std::wstring label;  // its label, when it has one
    std::wstring path;   // how it is read: "Settings.date.color", "Feed.city", "Store.items"
    const Element *element = nullptr;
};
std::vector<Declared> Declarations(const Element &root);
// The same through the files component.alc imports: `imported` gives the elements a file named by an
// <import file> holds (its scanned root), or null when it is not there.
using ImportedRoot = std::function<const Element *(const std::wstring &file)>;
std::vector<Declared> Declarations(const Element &root, const ImportedRoot &imported);

// Where a name the component declares is read: each place an expression or a script writes its path
// ("Settings.date.color", "Feed.city", "Store.items", with anything after it), and, with `extend`, each
// panel's extend="..." that names it (a ready-made group at the top of the settings). Each extent is the
// part of the path the declaration names: "color" in Settings.date.color, "date" for the group date.
// In an .alc file only the code is read: what is in {braces} in the markup and in attributes, and the
// scripts; Lua's strings and comments are passed over.
struct Mention {
    size_t start = 0, end = 0;
};
std::vector<Mention> Mentions(const std::wstring &text, const Element &root, const std::wstring &path, bool extend);
// The same in a Lua file of the component (lib/util.lua): all of it is code.
std::vector<Mention> LuaMentions(const std::wstring &text, const std::wstring &path);

// The indentation an .alc file is formatted with: each element's start and end tags one step in from
// the element holding them (and one more inside each block, {#if}...{/if}), and its text one step in
// from them. Only the white space at the start of a line changes, and not on lines that start inside a
// script, the style sheet, a comment, an attribute's value or an expression. Nothing changes in a file
// with an element left open, or where white space is kept as written (white-space: pre and the like).
struct Indent {
    size_t start = 0, end = 0;  // the white space at the start of a line
    std::wstring with;
};
std::vector<Indent> Indentation(const std::wstring &text, const Element &root, int tabSize, bool spaces);

// The class names the style sheet's rules name (".clock" gives "clock"), each with where it is.
std::vector<std::pair<std::wstring, size_t>> StyleClasses(const std::wstring &text, const Element &root);

}  // namespace animelogon::lsp
