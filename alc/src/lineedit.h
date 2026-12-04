// The line typed into alc dev's console, without the console: the text, where the cursor is, the
// lines typed before, and how each key changes them. console.cpp reads the keys and draws the line;
// this part is what the tests can reach.
#pragma once

#include <string>
#include <vector>

namespace alc {

// How many console columns `text` takes: two for the wide characters of East Asian scripts and for
// characters outside the Basic Multilingual Plane (written as a surrogate pair), one for the rest.
int Columns(const std::wstring &text);

class LineEdit {
public:
    const std::wstring &text() const { return text_; }
    size_t cursor() const { return cursor_; }

    void Insert(const std::wstring &s);
    void Backspace();  // the character before the cursor
    void Delete();     // the character at the cursor
    void Left();
    void Right();
    void Home() { cursor_ = 0; }
    void End() { cursor_ = text_.size(); }
    void WordLeft();   // to the start of the word before the cursor
    void WordRight();  // past the end of the word after the cursor
    void DeleteWordLeft();  // Ctrl+Backspace: from the start of the word before the cursor to it
    void Clear();      // Escape: the line emptied
    // The lines typed before, newest last. Older and Newer step through them; what was being typed is
    // kept and comes back past the newest.
    void Older();
    void Newer();
    // Completes the word before the cursor (the line's first word only) from `words`: the whole word
    // when one fits, the part they share when several do. True when the line changed.
    bool Complete(const std::vector<std::wstring> &words);
    // The line as typed, kept among the lines typed before unless empty or the same as the last; the
    // line is emptied.
    std::wstring Take();

private:
    std::wstring text_;
    size_t cursor_ = 0;
    std::vector<std::wstring> history_;
    size_t at_ = 0;        // the line of history_ shown; history_.size() for the one being typed
    std::wstring typing_;  // what was being typed before Older
};

// alc dev's console takes the commands alc takes for a running session, typed without "alc". A line
// is split into words at spaces, a word in double quotes keeping its spaces; but past the first
// `words` words the rest of the line is one argument as typed, so that JSON and text need no quoting
// (feed set weather {"temp": 3}). Empty words are not kept; the rest, trimmed, only when not empty.
std::vector<std::wstring> SplitLine(const std::wstring &line, size_t words = SIZE_MAX);

// How many words a console line for `command` (its first word) has before the rest that is taken as
// typed: feed set <key> then JSON, call <namespace> <action> then text, secret <module> then the
// value. SIZE_MAX for a command whose every argument is a word.
size_t WordsBeforeRest(const std::wstring &line);

}  // namespace alc
