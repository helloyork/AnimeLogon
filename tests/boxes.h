// Reading back what a format 2 component drew: each panel's top-level <div> and the boxes it holds
// (skin::Box), as words and by element.
#pragma once

#include <cwctype>
#include <functional>
#include <string>
#include <vector>

#include "animelogon/skin.h"

namespace boxes {

using animelogon::skin::Box;
using animelogon::skin::Resolved;

// The first box in `b` (itself included) that `match` takes.
inline const Box *Find(const Box &b, const std::function<bool(const Box &)> &match) {
    if (match(b)) return &b;
    for (const Box &c : b.children)
        if (const Box *found = Find(c, match)) return found;
    return nullptr;
}

// Every element box of `tag` (all of them for an empty tag) in the panels, in the order written.
inline std::vector<const Box *> All(const Resolved &r, const std::wstring &tag = L"") {
    std::vector<const Box *> out;
    std::function<void(const Box &)> walk = [&](const Box &b) {
        if (b.kind == Box::Kind::Element && (tag.empty() || b.tag == tag)) out.push_back(&b);
        for (const Box &c : b.children) walk(c);
    };
    for (const auto &p : r.panels)
        if (p.root) walk(*p.root);
    return out;
}

// The first element box of `tag` in panel `panel`, or nullptr.
inline const Box *First(const Resolved &r, const std::wstring &tag, size_t panel = 0) {
    if (panel >= r.panels.size() || !r.panels[panel].root) return nullptr;
    return Find(*r.panels[panel].root, [&](const Box &b) { return b.kind == Box::Kind::Element && b.tag == tag; });
}

// White space run together into single spaces, none at either end.
inline std::wstring Collapsed(const std::wstring &s) {
    std::wstring out;
    bool space = false;
    for (wchar_t c : s) {
        if (std::iswspace(c)) {
            space = !out.empty();
            continue;
        }
        if (space) out += L' ';
        space = false;
        out += c;
    }
    return out;
}

// The words a box holds, all of them, as written.
inline std::wstring Raw(const Box &b) {
    std::wstring out = b.kind == Box::Kind::Text ? b.text : L"";
    for (const Box &c : b.children) out += Raw(c);
    return out;
}

// The words a box holds, white space collapsed.
inline std::wstring TextOf(const Box &b) { return Collapsed(Raw(b)); }

inline bool Inline(const Box &b) {
    using animelogon::css::Display;
    return b.kind != Box::Kind::Element || b.style.display == Display::Inline || b.style.display == Display::InlineBlock ||
           b.style.display == Display::InlineFlex;
}

// The words of each row, panel by panel: "a b|c" for two rows, "||" between panels. A row is a block
// (a <p>, a <div>) with words in it outside any block it holds; the blocks it holds are rows of their
// own, after it.
inline std::wstring Words(const Resolved &r) {
    std::wstring out;
    std::vector<std::wstring> rows;
    std::function<void(const Box &)> block = [&](const Box &b) {
        std::wstring own;
        std::vector<const Box *> inner;
        std::function<void(const Box &)> flow = [&](const Box &c) {
            if (c.kind == Box::Kind::Text) own += c.text;
            else if (c.kind == Box::Kind::Break) own += L' ';
            else if (Inline(c)) {
                for (const Box &d : c.children) flow(d);
            } else inner.push_back(&c);
        };
        for (const Box &c : b.children) flow(c);
        if (!Collapsed(own).empty()) rows.push_back(Collapsed(own));
        for (const Box *c : inner) block(*c);
    };
    for (size_t i = 0; i < r.panels.size(); ++i) {
        if (i) out += L"||";
        rows.clear();
        if (r.panels[i].root) block(*r.panels[i].root);
        for (size_t k = 0; k < rows.size(); ++k) out += (k ? L"|" : L"") + rows[k];
    }
    return out;
}

}  // namespace boxes
