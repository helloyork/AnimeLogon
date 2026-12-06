// Reading a component on past what the reader refuses, so that a check says more than the first thing
// wrong. The reader (alc::Parse) stops at its first refusal. Here the part of the text that refusal is
// about is set aside: an attribute, an expression or a block's delimiters, an end tag, a rule of the
// style sheet, or else the element. It is written over with spaces, its line breaks kept, so every other
// place stays where it was, and the text is read again. The reader itself is unchanged: each reading is
// a whole one, of text the import could have been given.
//
// A refusal that only echoes something set aside before (a required attribute now missing, a name that
// only a part set aside declared) is told apart, so the same mistake is not reported twice.
#pragma once

#include <map>
#include <set>
#include <string>
#include <vector>

namespace animelogon::checker {

class Recovery {
public:
    // Sets aside in `text`, the file `file` of the component ("component.alc", "feed.alc"), what a
    // refusal at `line` and `column` (from 1; 0 when not known) saying `message` is about. False when
    // nothing there is left to set aside.
    bool SetAside(const std::wstring &file, std::wstring *text, int line, int column, const std::wstring &message);
    // Whether such a refusal only echoes what was set aside before.
    bool Echoes(const std::wstring &file, const std::wstring &text, int line, int column, const std::wstring &message) const;
    // Whether anything was set aside.
    bool any() const { return any_; }

private:
    struct Tag {
        size_t start = 0, end = 0;          // the start tag
        std::set<std::wstring> attributes;  // the attributes set aside from it
    };
    std::map<std::wstring, std::vector<Tag>> tags_;  // by file
    std::set<std::wstring> names_;                   // the ids and names declared in what was set aside
    std::set<std::wstring> elements_;                // declarations set aside whole ("meta", "media", "script")
    bool any_ = false;
};

}  // namespace animelogon::checker
