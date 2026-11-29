// The patterns a component may put on a text it asks the person for (a Feed module's `pattern`):
// a small part of the regular expressions JavaScript writes, matched against the whole text.
//
//   abc           the characters themselves; \. \( \\ and any other punctuation escaped by a backslash
//   .             any one character
//   [a-z0-9_]     one of a set, by ranges; [^...] one not in it
//   \d \w \s      a digit, a letter, digit or _, a space; \D \W \S the opposite; \n \t
//   ( ) (?: )     a group
//   a|b           either
//   * + ?         repeated any number of times, at least once, at most once
//   {n} {n,} {n,m} n times, at least n, from n to m times (to 100)
//
// ^ at the start and $ at the end are taken and change nothing: a pattern always matches the
// whole text. A quantifier may be followed by ? (lazy), which changes nothing either. The same
// pattern means the same in a browser's RegExp with the u flag, wrapped as ^(?:pattern)$.
//
// Matching takes time in proportion to the text's length times the pattern's size, whatever both
// are: the service checks every text written to a component's data with it, so no pattern may make
// it work for long.
#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace animelogon::pattern {

constexpr size_t kMaxPattern = 200;  // characters of a pattern
constexpr size_t kMaxStates = 2000;  // what a pattern compiles into, repeats spelled out

class Pattern {
public:
    // The pattern `text`, or false with `why` saying what is wrong with it.
    bool Compile(std::wstring_view text, std::wstring *why);
    // Whether the whole of `text` matches. A pattern that never compiled matches nothing.
    bool Matches(std::wstring_view text) const;

    struct Range {
        char32_t lo, hi;
    };
    struct State {
        enum class Kind { Set, Split, Match } kind = Kind::Match;
        std::vector<Range> ranges;  // Set: the characters it takes, sorted
        bool negated = false;       // Set: all but those
        int next = -1, other = -1;  // Set and Split: where it goes; Split: either
    };

private:
    std::vector<State> states_;
    int start_ = -1;
};

}  // namespace animelogon::pattern
