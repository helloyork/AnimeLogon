#include "lineedit.h"

#include <algorithm>
#include <cwctype>

namespace alc {

namespace {

bool High(wchar_t c) { return c >= 0xD800 && c <= 0xDBFF; }
bool Low(wchar_t c) { return c >= 0xDC00 && c <= 0xDFFF; }
bool Space(wchar_t c) { return c == L' ' || c == L'\t'; }

// The wide characters of the Unicode East Asian Width property that a console draws in two columns:
// Hangul Jamo, the CJK blocks with kana and Hangul syllables, compatibility ideographs, vertical and
// small forms, and the full-width forms.
bool Wide(wchar_t c) {
    return (c >= 0x1100 && c <= 0x115F) || (c >= 0x2E80 && c <= 0x303E) || (c >= 0x3041 && c <= 0x33FF) || (c >= 0x3400 && c <= 0x4DBF) ||
           (c >= 0x4E00 && c <= 0x9FFF) || (c >= 0xA000 && c <= 0xA4CF) || (c >= 0xAC00 && c <= 0xD7A3) || (c >= 0xF900 && c <= 0xFAFF) ||
           (c >= 0xFE30 && c <= 0xFE4F) || (c >= 0xFF00 && c <= 0xFF60) || (c >= 0xFFE0 && c <= 0xFFE6);
}

}  // namespace

int Columns(const std::wstring &text) {
    int n = 0;
    for (size_t i = 0; i < text.size(); ++i) {
        const wchar_t c = text[i];
        if (High(c) && i + 1 < text.size() && Low(text[i + 1])) {
            n += 2;
            ++i;
        } else if (c >= 0x20) {
            n += Wide(c) ? 2 : 1;
        }
    }
    return n;
}

void LineEdit::Insert(const std::wstring &s) {
    for (wchar_t c : s)
        if (c >= 0x20 || c == L'\t') {
            text_.insert(cursor_, 1, c == L'\t' ? L' ' : c);
            ++cursor_;
        }
}

void LineEdit::Backspace() {
    if (!cursor_) return;
    const size_t n = cursor_ >= 2 && Low(text_[cursor_ - 1]) && High(text_[cursor_ - 2]) ? 2 : 1;
    text_.erase(cursor_ - n, n);
    cursor_ -= n;
}

void LineEdit::Delete() {
    if (cursor_ >= text_.size()) return;
    const size_t n = cursor_ + 1 < text_.size() && High(text_[cursor_]) && Low(text_[cursor_ + 1]) ? 2 : 1;
    text_.erase(cursor_, n);
}

void LineEdit::Left() {
    if (!cursor_) return;
    cursor_ -= cursor_ >= 2 && Low(text_[cursor_ - 1]) && High(text_[cursor_ - 2]) ? 2 : 1;
}

void LineEdit::Right() {
    if (cursor_ >= text_.size()) return;
    cursor_ += cursor_ + 1 < text_.size() && High(text_[cursor_]) && Low(text_[cursor_ + 1]) ? 2 : 1;
}

void LineEdit::WordLeft() {
    while (cursor_ && Space(text_[cursor_ - 1])) --cursor_;
    while (cursor_ && !Space(text_[cursor_ - 1])) --cursor_;
}

void LineEdit::WordRight() {
    while (cursor_ < text_.size() && Space(text_[cursor_])) ++cursor_;
    while (cursor_ < text_.size() && !Space(text_[cursor_])) ++cursor_;
}

void LineEdit::DeleteWordLeft() {
    const size_t end = cursor_;
    WordLeft();
    text_.erase(cursor_, end - cursor_);
}

void LineEdit::Clear() {
    text_.clear();
    cursor_ = 0;
    at_ = history_.size();
}

void LineEdit::Older() {
    if (!at_) return;
    if (at_ == history_.size()) typing_ = text_;
    text_ = history_[--at_];
    cursor_ = text_.size();
}

void LineEdit::Newer() {
    if (at_ >= history_.size()) return;
    ++at_;
    text_ = at_ == history_.size() ? typing_ : history_[at_];
    cursor_ = text_.size();
}

bool LineEdit::Complete(const std::vector<std::wstring> &words) {
    // Only the command, the first word: the cursor at its end, nothing but spaces before it.
    size_t start = 0;
    while (start < cursor_ && Space(text_[start])) ++start;
    for (size_t i = start; i < cursor_; ++i)
        if (Space(text_[i])) return false;
    if (cursor_ < text_.size() && !Space(text_[cursor_])) return false;
    const std::wstring typed = text_.substr(start, cursor_ - start);
    std::vector<std::wstring> fits;
    for (const std::wstring &w : words)
        if (w.compare(0, typed.size(), typed) == 0) fits.push_back(w);
    if (fits.empty()) return false;
    std::wstring shared = fits[0];
    for (const std::wstring &w : fits) {
        size_t n = 0;
        while (n < shared.size() && n < w.size() && shared[n] == w[n]) ++n;
        shared.resize(n);
    }
    std::wstring with = fits.size() == 1 ? fits[0] + L" " : shared;
    // The space after a whole word is there already when the line goes on.
    if (fits.size() == 1 && cursor_ < text_.size()) with.pop_back();
    if (with == typed) return false;
    text_.replace(start, typed.size(), with);
    cursor_ = start + with.size();
    return true;
}

std::wstring LineEdit::Take() {
    std::wstring line = text_;
    if (line.find_first_not_of(L" \t") != std::wstring::npos && (history_.empty() || history_.back() != line)) history_.push_back(line);
    text_.clear();
    typing_.clear();
    cursor_ = 0;
    at_ = history_.size();
    return line;
}

std::vector<std::wstring> SplitLine(const std::wstring &line, size_t words) {
    std::vector<std::wstring> out;
    size_t i = 0;
    while (i < line.size()) {
        while (i < line.size() && Space(line[i])) ++i;
        if (i >= line.size()) break;
        if (out.size() == words) {
            size_t end = line.size();
            while (end > i && Space(line[end - 1])) --end;
            out.push_back(line.substr(i, end - i));
            break;
        }
        std::wstring word;
        if (line[i] == L'"') {
            const size_t close = line.find(L'"', i + 1);
            word = line.substr(i + 1, close == std::wstring::npos ? std::wstring::npos : close - i - 1);
            i = close == std::wstring::npos ? line.size() : close + 1;
        } else {
            while (i < line.size() && !Space(line[i])) word += line[i++];
        }
        if (!word.empty()) out.push_back(word);
    }
    return out;
}

size_t WordsBeforeRest(const std::wstring &line) {
    const std::vector<std::wstring> head = SplitLine(line, 2);
    const std::wstring command = head.empty() ? L"" : head[0];
    if (command == L"call") return 3;
    if (command == L"secret") return 2;
    if (command == L"feed") {
        const std::vector<std::wstring> verb = SplitLine(line, 3);
        if (verb.size() > 1 && verb[1] == L"set") return 3;
    }
    return SIZE_MAX;
}

}  // namespace alc
