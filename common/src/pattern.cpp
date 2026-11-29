#include "animelogon/pattern.h"

#include <algorithm>
#include <memory>
#include <utility>

namespace animelogon::pattern {
namespace {

using Range = Pattern::Range;
using State = Pattern::State;

// The text as code points: a pattern and what it is matched against are both read this way, so a
// character outside the Basic Multilingual Plane is one character, as with RegExp's u flag. A lone
// surrogate stands for itself.
std::u32string CodePoints(std::wstring_view text) {
    std::u32string out;
    out.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i) {
        const wchar_t c = text[i];
        if (c >= 0xD800 && c <= 0xDBFF && i + 1 < text.size() && text[i + 1] >= 0xDC00 && text[i + 1] <= 0xDFFF) {
            out.push_back(0x10000 + ((char32_t)(c - 0xD800) << 10) + (char32_t)(text[i + 1] - 0xDC00));
            ++i;
        } else {
            out.push_back((char32_t)c);
        }
    }
    return out;
}

const std::vector<Range> &Digits() {
    static const std::vector<Range> r = {{U'0', U'9'}};
    return r;
}
const std::vector<Range> &WordCharacters() {
    static const std::vector<Range> r = {{U'0', U'9'}, {U'A', U'Z'}, {U'_', U'_'}, {U'a', U'z'}};
    return r;
}
// What JavaScript's \s takes.
const std::vector<Range> &Spaces() {
    static const std::vector<Range> r = {{0x09, 0x0D},     {0x20, 0x20},     {0xA0, 0xA0},     {0x1680, 0x1680},
                                         {0x2000, 0x200A}, {0x2028, 0x2029}, {0x202F, 0x202F}, {0x205F, 0x205F},
                                         {0x3000, 0x3000}, {0xFEFF, 0xFEFF}};
    return r;
}

// Sorted, with overlapping and touching ranges joined.
std::vector<Range> Joined(std::vector<Range> ranges) {
    std::sort(ranges.begin(), ranges.end(), [](const Range &a, const Range &b) { return a.lo < b.lo; });
    std::vector<Range> out;
    for (const Range &r : ranges) {
        if (!out.empty() && r.lo <= out.back().hi + 1) out.back().hi = std::max(out.back().hi, r.hi);
        else out.push_back(r);
    }
    return out;
}

struct Node {
    enum class Kind { Set, Empty, Concat, Alt, Repeat } kind = Kind::Empty;
    std::vector<Range> ranges;
    bool negated = false;
    std::vector<std::unique_ptr<Node>> children;
    int min = 0, max = 0;  // Repeat: -1 for no most
};

class Parser {
public:
    explicit Parser(std::u32string text) : s_(std::move(text)) {}

    std::unique_ptr<Node> Run(std::wstring *why) {
        size_t end = s_.size();
        if (pos_ < end && s_[pos_] == U'^') ++pos_;
        // A $ at the very end, unless it is escaped.
        if (end > pos_ && s_[end - 1] == U'$') {
            size_t backslashes = 0;
            for (size_t i = end - 1; i > pos_ && s_[i - 1] == U'\\'; --i) ++backslashes;
            if (backslashes % 2 == 0) s_.erase(--end);
        }
        std::unique_ptr<Node> n = Alternatives(0);
        if (n && pos_ != s_.size()) Fail(s_[pos_] == U')' ? L"a ) has no ( before it" : L"the pattern is not written as expected");
        if (!error_.empty()) {
            if (why) *why = error_;
            return nullptr;
        }
        return n;
    }

private:
    bool Fail(const std::wstring &what) {
        if (error_.empty()) error_ = what;
        return false;
    }
    bool At(char32_t c) const { return pos_ < s_.size() && s_[pos_] == c; }

    std::unique_ptr<Node> Alternatives(int depth) {
        if (depth > 32) {
            Fail(L"the pattern nests too deeply");
            return nullptr;
        }
        auto first = Sequence(depth);
        if (!first) return nullptr;
        if (!At(U'|')) return first;
        auto alt = std::make_unique<Node>();
        alt->kind = Node::Kind::Alt;
        alt->children.push_back(std::move(first));
        while (At(U'|')) {
            ++pos_;
            auto next = Sequence(depth);
            if (!next) return nullptr;
            alt->children.push_back(std::move(next));
        }
        return alt;
    }

    std::unique_ptr<Node> Sequence(int depth) {
        auto seq = std::make_unique<Node>();
        seq->kind = Node::Kind::Concat;
        while (pos_ < s_.size() && !At(U'|') && !At(U')')) {
            auto atom = Atom(depth);
            if (!atom) return nullptr;
            auto repeated = Quantified(std::move(atom));
            if (!repeated) return nullptr;
            seq->children.push_back(std::move(repeated));
        }
        if (seq->children.size() == 1) return std::move(seq->children[0]);
        if (seq->children.empty()) seq->kind = Node::Kind::Empty;
        return seq;
    }

    bool Number(int *out) {
        if (pos_ >= s_.size() || s_[pos_] < U'0' || s_[pos_] > U'9') return false;
        int v = 0;
        while (pos_ < s_.size() && s_[pos_] >= U'0' && s_[pos_] <= U'9') {
            v = v * 10 + (int)(s_[pos_++] - U'0');
            if (v > 100) return false;
        }
        *out = v;
        return true;
    }

    std::unique_ptr<Node> Quantified(std::unique_ptr<Node> atom) {
        int min = 1, max = 1;
        if (At(U'*')) min = 0, max = -1, ++pos_;
        else if (At(U'+')) min = 1, max = -1, ++pos_;
        else if (At(U'?')) min = 0, max = 1, ++pos_;
        else if (At(U'{')) {
            ++pos_;
            if (!Number(&min)) return Fail(L"a repeat {n,m} counts from 0 to 100"), nullptr;
            max = min;
            if (At(U',')) {
                ++pos_;
                max = -1;
                if (!At(U'}') && (!Number(&max) || max < min)) return Fail(L"a repeat {n,m} counts from 0 to 100, m no less than n"), nullptr;
            }
            if (!At(U'}')) return Fail(L"a repeat {n,m} is not closed"), nullptr;
            ++pos_;
        } else {
            return atom;
        }
        if (At(U'?')) ++pos_;  // lazy: the same, for a match of the whole text
        if (At(U'*') || At(U'+') || At(U'?') || At(U'{')) return Fail(L"a repeat is repeated"), nullptr;
        if (atom->kind == Node::Kind::Empty) return Fail(L"a repeat has nothing before it"), nullptr;
        auto r = std::make_unique<Node>();
        r->kind = Node::Kind::Repeat;
        r->min = min;
        r->max = max;
        r->children.push_back(std::move(atom));
        return r;
    }

    std::unique_ptr<Node> SetOf(std::vector<Range> ranges, bool negated = false) {
        auto n = std::make_unique<Node>();
        n->kind = Node::Kind::Set;
        n->ranges = Joined(std::move(ranges));
        n->negated = negated;
        return n;
    }

    // After a backslash: a class (\d), or the character it stands for. `inClass`: inside [...].
    bool Escape(std::vector<Range> *ranges, bool *negated, bool inClass) {
        if (pos_ >= s_.size()) return Fail(L"the pattern ends with a backslash");
        const char32_t c = s_[pos_++];
        *negated = false;
        switch (c) {
        case U'd': *ranges = Digits(); return true;
        case U'w': *ranges = WordCharacters(); return true;
        case U's': *ranges = Spaces(); return true;
        case U'D': case U'W': case U'S':
            if (inClass) return Fail(L"\\D, \\W and \\S are not taken inside [ ]");
            *ranges = c == U'D' ? Digits() : c == U'W' ? WordCharacters() : Spaces();
            *negated = true;
            return true;
        case U'n': *ranges = {{U'\n', U'\n'}}; return true;
        case U't': *ranges = {{U'\t', U'\t'}}; return true;
        case U'r': *ranges = {{U'\r', U'\r'}}; return true;
        case U'f': *ranges = {{U'\f', U'\f'}}; return true;
        case U'v': *ranges = {{U'\v', U'\v'}}; return true;
        default: break;
        }
        static const std::u32string kSyntax = U"^$\\.*+?()[]{}|/-";
        if (kSyntax.find(c) == std::u32string::npos) return Fail(L"\\" + std::wstring(1, (wchar_t)c) + L" is not an escape a pattern takes");
        *ranges = {{c, c}};
        return true;
    }

    std::unique_ptr<Node> Class() {
        ++pos_;  // [
        bool negated = false;
        if (At(U'^')) negated = true, ++pos_;
        std::vector<Range> ranges;
        while (true) {
            if (pos_ >= s_.size()) return Fail(L"a [ is not closed"), nullptr;
            if (At(U']')) {
                ++pos_;
                break;
            }
            // One end of a range, or a class such as \d.
            std::vector<Range> lo;
            bool neg = false;
            if (At(U'\\')) {
                ++pos_;
                if (!Escape(&lo, &neg, true)) return nullptr;
            } else {
                if (At(U'[')) return Fail(L"a [ inside [ ] is escaped: \\["), nullptr;
                lo = {{s_[pos_], s_[pos_]}};
                ++pos_;
            }
            if (At(U'-') && pos_ + 1 < s_.size() && s_[pos_ + 1] != U']') {
                ++pos_;
                std::vector<Range> hi;
                if (At(U'\\')) {
                    ++pos_;
                    if (!Escape(&hi, &neg, true)) return nullptr;
                } else {
                    hi = {{s_[pos_], s_[pos_]}};
                    ++pos_;
                }
                if (lo.size() != 1 || hi.size() != 1 || lo[0].lo != lo[0].hi || hi[0].lo != hi[0].hi)
                    return Fail(L"a range in [ ] runs from one character to another"), nullptr;
                if (lo[0].lo > hi[0].lo) return Fail(L"a range in [ ] runs from a lower character to a higher one"), nullptr;
                ranges.push_back({lo[0].lo, hi[0].lo});
            } else {
                ranges.insert(ranges.end(), lo.begin(), lo.end());
            }
        }
        return SetOf(std::move(ranges), negated);
    }

    std::unique_ptr<Node> Atom(int depth) {
        const char32_t c = s_[pos_];
        switch (c) {
        case U'(': {
            ++pos_;
            if (At(U'?')) {
                if (pos_ + 1 < s_.size() && s_[pos_ + 1] == U':') pos_ += 2;
                else return Fail(L"a group is written ( ) or (?: )"), nullptr;
            }
            auto inner = Alternatives(depth + 1);
            if (!inner) return nullptr;
            if (!At(U')')) return Fail(L"a ( is not closed"), nullptr;
            ++pos_;
            return inner;
        }
        case U'[': return Class();
        case U'.': ++pos_; return SetOf({{0, 0x10FFFF}});
        case U'\\': {
            ++pos_;
            std::vector<Range> ranges;
            bool negated = false;
            if (!Escape(&ranges, &negated, false)) return nullptr;
            return SetOf(std::move(ranges), negated);
        }
        case U'*': case U'+': case U'?': case U'{': return Fail(L"a repeat has nothing before it"), nullptr;
        case U'}': case U']': return Fail(L"a } or ] stands for itself only escaped: \\} \\]"), nullptr;
        case U'^': case U'$': return Fail(L"^ and $ are taken only at the start and the end"), nullptr;
        default: ++pos_; return SetOf({{c, c}});
        }
    }

    std::u32string s_;
    size_t pos_ = 0;
    std::wstring error_;
};

// Thompson's construction: each node becomes states with ends left open, joined as it goes.
class Builder {
public:
    explicit Builder(std::vector<State> *states) : states_(states) {}

    struct Fragment {
        int start = -1;
        std::vector<std::pair<int, bool>> ends;  // states whose next (false) or other (true) is open
    };

    bool Build(const Node &n, Fragment *out) {
        switch (n.kind) {
        case Node::Kind::Set: {
            const int s = Add(State::Kind::Set);
            if (s < 0) return false;
            (*states_)[s].ranges = n.ranges;
            (*states_)[s].negated = n.negated;
            *out = {s, {{s, false}}};
            return true;
        }
        case Node::Kind::Empty: {
            const int s = Add(State::Kind::Split);
            if (s < 0) return false;
            *out = {s, {{s, false}}};
            return true;
        }
        case Node::Kind::Concat: {
            Fragment all;
            for (const auto &c : n.children) {
                Fragment f;
                if (!Build(*c, &f)) return false;
                if (all.start < 0) all = std::move(f);
                else {
                    Patch(all.ends, f.start);
                    all.ends = std::move(f.ends);
                }
            }
            *out = std::move(all);
            return true;
        }
        case Node::Kind::Alt: {
            // A chain of splits, each taking one branch or going on to the next split.
            Fragment all;
            int lastSplit = -1;
            for (size_t i = 0; i < n.children.size(); ++i) {
                Fragment f;
                if (!Build(*n.children[i], &f)) return false;
                all.ends.insert(all.ends.end(), f.ends.begin(), f.ends.end());
                if (i + 1 == n.children.size()) {
                    if (lastSplit < 0) all.start = f.start;
                    else (*states_)[lastSplit].other = f.start;
                    break;
                }
                const int s = Add(State::Kind::Split);
                if (s < 0) return false;
                (*states_)[s].next = f.start;
                if (lastSplit < 0) all.start = s;
                else (*states_)[lastSplit].other = s;
                lastSplit = s;
            }
            *out = std::move(all);
            return true;
        }
        case Node::Kind::Repeat: {
            const Node &x = *n.children[0];
            Fragment all;
            auto append = [&](Fragment f) {
                if (all.start < 0) all = std::move(f);
                else {
                    Patch(all.ends, f.start);
                    all.ends = std::move(f.ends);
                }
            };
            for (int i = 0; i < n.min; ++i) {
                Fragment f;
                if (!Build(x, &f)) return false;
                append(std::move(f));
            }
            if (n.max < 0) {
                // Any number more: a split that takes one more and comes back, or leaves.
                Fragment body;
                if (!Build(x, &body)) return false;
                const int s = Add(State::Kind::Split);
                if (s < 0) return false;
                (*states_)[s].next = body.start;
                Patch(body.ends, s);
                append({s, {{s, true}}});
            } else {
                // Up to max - min more, each optional, nested so that the later ones follow.
                std::vector<std::pair<int, bool>> leave;
                for (int i = n.min; i < n.max; ++i) {
                    Fragment body;
                    if (!Build(x, &body)) return false;
                    const int s = Add(State::Kind::Split);
                    if (s < 0) return false;
                    (*states_)[s].next = body.start;
                    leave.push_back({s, true});
                    append({s, std::move(body.ends)});
                }
                all.ends.insert(all.ends.end(), leave.begin(), leave.end());
            }
            if (all.start < 0) return Build(Node(), out);  // {0}: nothing
            *out = std::move(all);
            return true;
        }
        }
        return false;
    }

    void Patch(const std::vector<std::pair<int, bool>> &ends, int to) {
        for (const auto &[s, other] : ends) ((other ? (*states_)[s].other : (*states_)[s].next)) = to;
    }

    int Add(State::Kind kind) {
        if (states_->size() >= kMaxStates) return -1;
        State s;
        s.kind = kind;
        states_->push_back(std::move(s));
        return (int)states_->size() - 1;
    }

private:
    std::vector<State> *states_;
};

bool InSet(const State &s, char32_t c) {
    bool in = false;
    for (const Range &r : s.ranges) {
        if (c < r.lo) break;
        if (c <= r.hi) {
            in = true;
            break;
        }
    }
    return in != s.negated;
}

}  // namespace

bool Pattern::Compile(std::wstring_view text, std::wstring *why) {
    states_.clear();
    start_ = -1;
    if (text.size() > kMaxPattern) {
        if (why) *why = L"a pattern has at most 200 characters";
        return false;
    }
    Parser parser(CodePoints(text));
    const std::unique_ptr<Node> root = parser.Run(why);
    if (!root) return false;
    std::vector<State> states;
    Builder builder(&states);
    Builder::Fragment f;
    if (!builder.Build(*root, &f)) {
        if (why) *why = L"the pattern is too large: write its repeats with fewer copies";
        return false;
    }
    const int match = builder.Add(State::Kind::Match);
    if (match < 0) {
        if (why) *why = L"the pattern is too large: write its repeats with fewer copies";
        return false;
    }
    builder.Patch(f.ends, match);
    states_ = std::move(states);
    start_ = f.start;
    return true;
}

bool Pattern::Matches(std::wstring_view text) const {
    if (start_ < 0) return false;
    const std::u32string s = CodePoints(text);
    std::vector<unsigned> mark(states_.size(), 0);
    unsigned generation = 0;
    std::vector<int> current, next, stack;
    // The states `from` leads to without taking a character, those that take one listed in `into`.
    auto add = [&](std::vector<int> *into, int from) {
        stack.assign(1, from);
        while (!stack.empty()) {
            const int at = stack.back();
            stack.pop_back();
            if (at < 0 || mark[at] == generation) continue;
            mark[at] = generation;
            const State &st = states_[at];
            if (st.kind == State::Kind::Split) {
                stack.push_back(st.other);
                stack.push_back(st.next);
            } else {
                into->push_back(at);
            }
        }
    };
    ++generation;
    add(&current, start_);
    for (char32_t c : s) {
        ++generation;
        next.clear();
        for (int at : current) {
            const State &st = states_[at];
            if (st.kind == State::Kind::Set && InSet(st, c)) add(&next, st.next);
        }
        current.swap(next);
        if (current.empty()) return false;
    }
    for (int at : current)
        if (states_[at].kind == State::Kind::Match) return true;
    return false;
}

}  // namespace animelogon::pattern
