#include "animelogon/hanforms.h"

#include <cwctype>
#include <mutex>

namespace animelogon::han {
namespace {

// `tag`'s subtags, lower case, split at '-' or '_'.
std::vector<std::wstring> Subtags(std::wstring_view tag) {
    std::vector<std::wstring> out(1);
    for (wchar_t c : tag) {
        if (c == L'-' || c == L'_') out.emplace_back();
        else out.back() += (wchar_t)std::towlower(c);
    }
    return out;
}

bool Has(const std::vector<std::wstring> &subtags, const wchar_t *wanted) {
    for (size_t i = 1; i < subtags.size(); ++i)
        if (subtags[i] == wanted) return true;
    return false;
}

// A REG_MULTI_SZ's or MUI list's strings: each ends with a NUL, the list with a second one.
std::vector<std::wstring> Strings(const wchar_t *list, size_t length) {
    std::vector<std::wstring> out;
    for (size_t i = 0; i < length && list[i];) {
        const std::wstring one(list + i, wcsnlen(list + i, length - i));
        i += one.size() + 1;
        out.push_back(one);
    }
    return out;
}

struct Chosen {
    std::mutex lock;
    bool known = false;
    std::wstring forms;
};

Chosen &State() {
    static Chosen chosen;
    return chosen;
}

bool IsVariationSelector(char32_t c) { return (c >= 0xFE00 && c <= 0xFE0F) || (c >= 0xE0100 && c <= 0xE01EF); }

}  // namespace

bool WritesHan(std::wstring_view locale) {
    const std::wstring language = Subtags(locale)[0];
    return language == L"zh" || language == L"ja" || language == L"ko";
}

std::wstring FormsOf(std::wstring_view tag) {
    const std::vector<std::wstring> s = Subtags(tag);
    if (s[0] == L"ja") return L"ja-JP";
    if (s[0] == L"ko") return L"ko-KR";
    if (s[0] != L"zh") return {};
    // Traditional Chinese as Hong Kong and Macao write it, as Taiwan does, or Simplified Chinese: by
    // the script where the tag names one, else by the region.
    const bool hongKong = Has(s, L"hk") || Has(s, L"mo");
    if (Has(s, L"hant")) return hongKong ? L"zh-HK" : L"zh-TW";
    if (Has(s, L"hans")) return L"zh-CN";
    if (hongKong) return L"zh-HK";
    return Has(s, L"tw") ? L"zh-TW" : L"zh-CN";
}

std::wstring FirstOf(const std::vector<std::wstring> &languages) {
    for (const std::wstring &language : languages) {
        std::wstring forms = FormsOf(language);
        if (!forms.empty()) return forms;
    }
    return {};
}

std::vector<std::wstring> ProfileLanguages(HKEY user) {
    const wchar_t *key = L"Control Panel\\International\\User Profile";
    DWORD bytes = 0;
    if (RegGetValueW(user, key, L"Languages", RRF_RT_REG_MULTI_SZ, nullptr, nullptr, &bytes) != ERROR_SUCCESS || bytes == 0 ||
        bytes > 64 * 1024)
        return {};
    std::wstring list(bytes / sizeof(wchar_t) + 2, L'\0');
    bytes = (DWORD)(list.size() * sizeof(wchar_t));
    if (RegGetValueW(user, key, L"Languages", RRF_RT_REG_MULTI_SZ, nullptr, list.data(), &bytes) != ERROR_SUCCESS) return {};
    return Strings(list.data(), bytes / sizeof(wchar_t));
}

std::vector<std::wstring> SystemLanguages() {
    ULONG count = 0, length = 0;
    if (!GetSystemPreferredUILanguages(MUI_LANGUAGE_NAME, &count, nullptr, &length) || length == 0) return {};
    std::wstring list(length, L'\0');
    if (!GetSystemPreferredUILanguages(MUI_LANGUAGE_NAME, &count, list.data(), &length)) return {};
    return Strings(list.data(), list.size());
}

std::wstring Language() {
    Chosen &c = State();
    std::lock_guard<std::mutex> hold(c.lock);
    if (!c.known) {
        c.forms = FirstOf(ProfileLanguages(HKEY_CURRENT_USER));
        if (c.forms.empty()) c.forms = kDefault;
        c.known = true;
    }
    return c.forms;
}

void Use(const std::wstring &forms) {
    Chosen &c = State();
    std::lock_guard<std::mutex> hold(c.lock);
    c.forms = FormsOf(forms);
    c.known = !c.forms.empty();
}

std::wstring FormsFor(std::wstring_view locale) { return WritesHan(locale) ? std::wstring() : Language(); }

bool TakesForms(char32_t c) {
    return (c >= 0x2E80 && c <= 0x2FDF) ||    // CJK radicals supplement, Kangxi radicals
           (c >= 0x2FF0 && c <= 0x303F) ||    // ideographic description characters; CJK symbols and punctuation
           (c >= 0x31C0 && c <= 0x31EF) ||    // CJK strokes
           (c >= 0x3400 && c <= 0x4DBF) ||    // CJK unified ideographs extension A
           (c >= 0x4E00 && c <= 0x9FFF) ||    // CJK unified ideographs
           (c >= 0xF900 && c <= 0xFAFF) ||    // CJK compatibility ideographs
           (c >= 0xFE30 && c <= 0xFE4F) ||    // CJK compatibility forms
           (c >= 0xFF01 && c <= 0xFF60) ||    // full-width ASCII and brackets (not the half-width kana and hangul)
           (c >= 0xFFE0 && c <= 0xFFE6) ||    // full-width signs
           (c >= 0x20000 && c <= 0x3FFFF);    // extensions B and on, compatibility ideographs supplement
}

std::vector<std::pair<size_t, size_t>> Runs(std::wstring_view text) {
    std::vector<std::pair<size_t, size_t>> runs;
    bool in = false;
    size_t start = 0;
    for (size_t i = 0; i < text.size();) {
        char32_t c = text[i];
        size_t units = 1;
        if (c >= 0xD800 && c <= 0xDBFF && i + 1 < text.size() && text[i + 1] >= 0xDC00 && text[i + 1] <= 0xDFFF) {
            c = 0x10000 + ((c - 0xD800) << 10) + (text[i + 1] - 0xDC00);
            units = 2;
        }
        const bool takes = TakesForms(c) || (in && IsVariationSelector(c));
        if (takes && !in) start = i, in = true;
        else if (!takes && in) runs.emplace_back(start, i - start), in = false;
        i += units;
    }
    if (in) runs.emplace_back(start, text.size() - start);
    return runs;
}

}  // namespace animelogon::han
