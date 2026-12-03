// Han characters in the forms of a Chinese, Japanese or Korean language (hanforms.h): which language,
// the runs of text that take its forms, the fonts DirectWrite then picks for them as the component
// renderer lays words out (HanForms), and components drawn on an English lock screen as on a Chinese one.
#include <windows.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "animelogon/alc.h"
#include "animelogon/hanforms.h"
#include "animelogon/skin.h"
#include "animelogon/skinpreview.h"
#include "animelogon/skinview.h"
#include "animelogon/text.h"
#include "check.h"

using namespace animelogon;
using Microsoft::WRL::ComPtr;

namespace {

// The process's forms as a test sets them, back to the user's when it is done.
struct Forms {
    explicit Forms(const wchar_t *forms) { han::Use(forms); }
    ~Forms() { han::Use(L""); }
};

using Runs = std::vector<std::pair<size_t, size_t>>;

// Notes the family of the font each glyph run is drawn in, for each character of the text it draws.
class Families : public IDWriteTextRenderer {
public:
    Families(IDWriteFontCollection *fonts, size_t length) : fonts_(fonts), families(length) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void **out) override {
        if (id == __uuidof(IUnknown) || id == __uuidof(IDWritePixelSnapping) || id == __uuidof(IDWriteTextRenderer)) {
            *out = static_cast<IDWriteTextRenderer *>(this);
            AddRef();
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs_; }
    ULONG STDMETHODCALLTYPE Release() override { return --refs_; }  // on the stack
    HRESULT STDMETHODCALLTYPE IsPixelSnappingDisabled(void *, BOOL *disabled) override {
        *disabled = TRUE;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetCurrentTransform(void *, DWRITE_MATRIX *m) override {
        *m = {1, 0, 0, 1, 0, 0};
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetPixelsPerDip(void *, FLOAT *ppd) override {
        *ppd = 1.0f;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DrawGlyphRun(void *, FLOAT, FLOAT, DWRITE_MEASURING_MODE, const DWRITE_GLYPH_RUN *run,
                                           const DWRITE_GLYPH_RUN_DESCRIPTION *description, IUnknown *) override {
        ComPtr<IDWriteFont> font;
        ComPtr<IDWriteFontFamily> family;
        ComPtr<IDWriteLocalizedStrings> names;
        UINT32 index = 0, length = 0;
        BOOL exists = FALSE;
        std::wstring name = L"?";
        if (SUCCEEDED(fonts_->GetFontFromFontFace(run->fontFace, &font)) && SUCCEEDED(font->GetFontFamily(&family)) &&
            SUCCEEDED(family->GetFamilyNames(&names))) {
            if (FAILED(names->FindLocaleName(L"en-us", &index, &exists)) || !exists) index = 0;
            if (SUCCEEDED(names->GetStringLength(index, &length))) {
                name.assign(length + 1, L'\0');
                names->GetString(index, name.data(), length + 1);
                name.resize(length);
            }
        }
        for (UINT32 i = 0; i < description->stringLength; ++i)
            if (description->textPosition + i < families.size()) families[description->textPosition + i] = name;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DrawUnderline(void *, FLOAT, FLOAT, const DWRITE_UNDERLINE *, IUnknown *) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE DrawStrikethrough(void *, FLOAT, FLOAT, const DWRITE_STRIKETHROUGH *, IUnknown *) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE DrawInlineObject(void *, FLOAT, FLOAT, IDWriteInlineObject *, BOOL, BOOL, IUnknown *) override { return S_OK; }

private:
    IDWriteFontCollection *fonts_;
    ULONG refs_ = 1;

public:
    std::vector<std::wstring> families;
};

ComPtr<IDWriteFactory> Write() {
    ComPtr<IDWriteFactory> write;
    DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown **>(write.GetAddressOf()));
    return write;
}

bool Installed(const wchar_t *family) {
    const ComPtr<IDWriteFactory> write = Write();
    ComPtr<IDWriteFontCollection> fonts;
    UINT32 index = 0;
    BOOL exists = FALSE;
    return write && SUCCEEDED(write->GetSystemFontCollection(&fonts)) && SUCCEEDED(fonts->FindFamilyName(family, &index, &exists)) &&
           exists;
}

// The family DirectWrite draws each character of `text` in, laid out in Segoe UI (which has no Han
// characters, as the fonts components are drawn in by default have none) in `locale`, with HanForms
// giving the Han characters `forms`, as the component renderer lays its words out.
std::vector<std::wstring> FamiliesOf(const std::wstring &text, const wchar_t *locale, const std::wstring &forms) {
    const ComPtr<IDWriteFactory> write = Write();
    ComPtr<IDWriteFontCollection> fonts;
    ComPtr<IDWriteTextFormat> format;
    ComPtr<IDWriteTextLayout> layout;
    if (!write || FAILED(write->GetSystemFontCollection(&fonts)) ||
        FAILED(write->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                                       DWRITE_FONT_STRETCH_NORMAL, 32.0f, locale, &format)) ||
        FAILED(write->CreateTextLayout(text.c_str(), (UINT32)text.size(), format.Get(), 10000.0f, 1000.0f, &layout)))
        return {};
    HanForms(layout.Get(), text, forms);
    Families families(fonts.Get(), text.size());
    if (FAILED(layout->Draw(nullptr, &families, 0.0f, 0.0f))) return {};
    return families.families;
}

bool Has(const std::wstring &family, const wchar_t *part) { return family.find(part) != std::wstring::npos; }
// Families of the fonts Windows draws Han characters with in Simplified Chinese, and in Japanese.
bool SimplifiedChinese(const std::wstring &f) {
    return Has(f, L"YaHei") || f == L"DengXian" || f == L"SimSun" || f == L"NSimSun" || f == L"SimHei";
}
bool Japanese(const std::wstring &f) {
    return Has(f, L"Yu Gothic") || Has(f, L"Meiryo") || Has(f, L"MS Gothic") || Has(f, L"MS UI Gothic") ||
           Has(f, L"MS PGothic") || Has(f, L"Yu Mincho") || Has(f, L"MS Mincho");
}

SYSTEMTIME Friday() {
    SYSTEMTIME t{};
    t.wYear = 2026;
    t.wMonth = 11;
    t.wDay = 27;
    t.wDayOfWeek = 5;
    t.wHour = 21;
    t.wMinute = 5;
    return t;
}

Picture Black() {
    Picture background;
    background.width = 640;
    background.height = 360;
    background.bgra.assign((size_t)640 * 360 * 4, 0);
    return background;
}

// The words `words` drawn by a format 2 component, and by a format 1 one, on a lock screen whose
// language is `locale`.
std::vector<uint8_t> Format2(const std::wstring &words, const wchar_t *locale) {
    auto c = std::make_shared<alc::Component>();
    std::wstring error;
    const std::wstring text = L"<meta format=\"2\" name=\"Words\"/>\n<div anchor=\"center\" size=\"8\"><p>" + words + L"</p></div>";
    if (!alc::Parse(ToUtf8(text), c.get(), &error)) {
        std::printf("  %ls\n", error.c_str());
        return {};
    }
    Picture out;
    SkinPreview preview;
    if (!preview.Render(Black(), std::make_shared<alc::Instance>(c, std::map<std::wstring, std::wstring>{}), true, ClockStyle{},
                        StandardFormat(locale), Friday(), &out))
        return {};
    return out.bgra;
}

std::vector<uint8_t> Format1(const std::wstring &words, const wchar_t *locale) {
    const std::wstring text = L"<component format=\"1\" name=\"Words\"><panel anchor=\"center\" size=\"8\" margin=\"7\"><line>"
                              L"<text value=\"" + words + L"\"/></line></panel></component>";
    skin::Skin s;
    std::wstring error;
    if (!skin::Parse(ToUtf8(text), &s, &error)) {
        std::printf("  %ls\n", error.c_str());
        return {};
    }
    Picture out;
    SkinPreview preview;
    if (!preview.Render(Black(), skin::Resolve(s, {}), ClockStyle{}, StandardFormat(locale), Friday(), &out)) return {};
    return out.bgra;
}

}  // namespace

// The forms are those of the first Chinese, Japanese or Korean language a person lists, as DirectWrite
// knows them; text laid out in one of those languages keeps its own.
TEST(han_forms_are_the_first_chinese_japanese_or_korean_language_listed) {
    CHECK(han::WritesHan(L"zh-CN") && han::WritesHan(L"zh-TW") && han::WritesHan(L"ja-JP") && han::WritesHan(L"ko-KR"));
    CHECK(han::WritesHan(L"zh-Hant-HK") && han::WritesHan(L"ja"));
    CHECK(!han::WritesHan(L"en-US") && !han::WritesHan(L"fr-FR") && !han::WritesHan(L"") && !han::WritesHan(L"zu-ZA"));
    CHECK(han::FormsOf(L"zh-Hans-CN") == L"zh-CN" && han::FormsOf(L"zh-CN") == L"zh-CN" && han::FormsOf(L"zh-SG") == L"zh-CN");
    CHECK(han::FormsOf(L"zh") == L"zh-CN" && han::FormsOf(L"zh-Hans-HK") == L"zh-CN");
    CHECK(han::FormsOf(L"zh-Hant-TW") == L"zh-TW" && han::FormsOf(L"zh-TW") == L"zh-TW" && han::FormsOf(L"zh-Hant") == L"zh-TW");
    CHECK(han::FormsOf(L"zh-HK") == L"zh-HK" && han::FormsOf(L"zh-Hant-MO") == L"zh-HK" && han::FormsOf(L"zh_HK") == L"zh-HK");
    CHECK(han::FormsOf(L"ja") == L"ja-JP" && han::FormsOf(L"ja-JP") == L"ja-JP" && han::FormsOf(L"KO-kr") == L"ko-KR");
    CHECK(han::FormsOf(L"en-US").empty() && han::FormsOf(L"zhx").empty() && han::FormsOf(L"").empty());
    CHECK(han::FirstOf({L"en-US", L"ja", L"zh-Hans-CN"}) == L"ja-JP");
    CHECK(han::FirstOf({L"en-GB", L"zh-Hant-TW"}) == L"zh-TW");
    CHECK(han::FirstOf({L"en-GB", L"fr-FR"}).empty() && han::FirstOf({}).empty());
    {
        Forms forms(L"zh-Hant-TW");
        CHECK(han::Language() == L"zh-TW" && han::FormsFor(L"en-US") == L"zh-TW" && han::FormsFor(L"fr-FR") == L"zh-TW");
        CHECK(han::FormsFor(L"zh-CN").empty() && han::FormsFor(L"ja-JP").empty() && han::FormsFor(L"ko-KR").empty());
    }
    // Without its own, a process takes the first in its user's list, or Simplified Chinese.
    const std::wstring own = han::FirstOf(han::ProfileLanguages(HKEY_CURRENT_USER));
    CHECK(han::Language() == (own.empty() ? std::wstring(han::kDefault) : own));
    han::Use(L"fr-FR");  // not one of them: back to the user's
    CHECK(han::Language() == (own.empty() ? std::wstring(han::kDefault) : own));
    for (const std::wstring &language : han::SystemLanguages()) CHECK(!language.empty());
}

// The Han characters and the CJK punctuation and full-width forms among them are what take the forms;
// kana, hangul, Latin letters, digits and the punctuation Latin text shares are not.
TEST(han_forms_are_taken_by_han_characters_and_their_punctuation) {
    CHECK(han::Runs(L"Buy 牛奶，ok") == (Runs{{4, 3}}));
    CHECK(han::Runs(L"门a终") == (Runs{{0, 1}, {2, 1}}));
    CHECK(han::Runs(L"「最终」的门。") == (Runs{{0, 7}}));
    CHECK(han::Runs(L"（１２）￥") == (Runs{{0, 5}}));
    CHECK(han::Runs(L"\U00020000x\U0002A6D6") == (Runs{{0, 2}, {3, 2}}));                       // extensions B and C
    // Variation selectors: one after a Han character is in its run, one alone is not.
    CHECK(han::Runs(L"葛\U000E0100a") == (Runs{{0, 3}}) && han::Runs(L"\U0000FE00门") == (Runs{{1, 1}}));
    CHECK(han::Runs(L"かなカナ漢字") == (Runs{{4, 2}}) && han::Runs(L"한국어 漢字") == (Runs{{4, 2}}));
    CHECK(han::Runs(L"ｶﾅﾞ").empty() && han::Runs(L"ㄅㄆ").empty());
    CHECK(han::Runs(L"Hello, 2026 … — “” · °C").empty() && han::Runs(L"").empty());
    CHECK(han::Runs(L"\xD840").empty() && han::Runs(L"\xD840" L"门") == (Runs{{1, 1}}));  // half a pair is not one
}

// Laid out in English, Han characters fall back to a Chinese font, not the Japanese ones Windows tries
// first for a language that writes none; laid out in Japanese they keep a Japanese one. The Latin
// letters and digits beside them are drawn in the font they were.
TEST(han_characters_laid_out_in_english_fall_back_to_a_chinese_font) {
    const std::wstring text = L"门终骨直，Han 2026";
    const size_t han = 5;  // 门终骨直，
    const std::vector<std::wstring> before = FamiliesOf(text, L"en-US", L""), zh = FamiliesOf(text, L"en-US", L"zh-CN");
    CHECK(before.size() == text.size() && zh.size() == text.size());
    if (before.size() != text.size() || zh.size() != text.size()) return;
    // Why this is needed: DirectWrite's own pick for them in English.
    std::printf("  en-US by itself: %ls; with zh-CN forms: %ls\n", before[0].c_str(), zh[0].c_str());
    const bool chinese = Installed(L"Microsoft YaHei UI") || Installed(L"Microsoft YaHei");
    for (size_t i = 0; i < han; ++i) CHECK(!Japanese(zh[i]) && (SimplifiedChinese(zh[i]) || !chinese));
    for (size_t i = han; i < text.size(); ++i) CHECK(zh[i] == before[i]);
    // As in a Chinese layout.
    const std::vector<std::wstring> inChinese = FamiliesOf(text, L"zh-CN", han::FormsFor(L"zh-CN"));
    CHECK(inChinese.size() == text.size());
    for (size_t i = 0; i < han && i < inChinese.size(); ++i) CHECK(inChinese[i] == zh[i]);
    // A Japanese layout is not given other forms, and keeps Japanese fonts for what they have: 终 is
    // written only in Simplified Chinese, and a Japanese font has no glyph for it (nor a Korean one
    // for it or for 门), so DirectWrite takes it from the next font of that language's fallback.
    const bool japanese = Installed(L"Yu Gothic UI") || Installed(L"Meiryo UI") || Installed(L"Yu Gothic");
    const std::vector<std::wstring> ja = FamiliesOf(text, L"ja-JP", han::FormsFor(L"ja-JP"));
    CHECK(han::FormsFor(L"ja-JP").empty() && ja.size() == text.size());
    if (ja.size() != text.size()) return;
    for (size_t i : {0, 2, 3, 4}) CHECK(Japanese(ja[i]) || !japanese);  // 门骨直，
    // A person whose first such language is Japanese, or Traditional Chinese, or Korean, gets its forms.
    const std::vector<std::wstring> enJa = FamiliesOf(text, L"en-US", L"ja-JP"), enTw = FamiliesOf(text, L"en-US", L"zh-TW"),
                                     enKo = FamiliesOf(text, L"en-US", L"ko-KR"), ko = FamiliesOf(text, L"ko-KR", L"");
    CHECK(enJa.size() == text.size() && enTw.size() == text.size() && enKo.size() == text.size() && ko.size() == text.size());
    if (enJa.size() != text.size() || enTw.size() != text.size() || enKo.size() != text.size() || ko.size() != text.size()) return;
    for (size_t i = 0; i < han; ++i) {
        CHECK(enJa[i] == ja[i] && enKo[i] == ko[i]);
        CHECK(Has(enTw[i], L"JhengHei") || !Installed(L"Microsoft JhengHei UI"));
    }
    for (size_t i : {2, 3, 4}) CHECK(Has(enKo[i], L"Malgun") || !Installed(L"Malgun Gothic"));  // 骨直，
}

// Words with Han characters in them, a person's note or a title, are drawn on a lock screen in English
// exactly as on one in Simplified Chinese when that is the person's language, and as on one in Japanese
// when Japanese is; a Japanese lock screen draws them as it did. Format 2 and format 1 alike.
TEST(han_characters_on_an_english_lock_screen_are_drawn_as_on_a_chinese_one) {
    const std::wstring words = L"门终骨直，「最终」的门。";
    for (auto draw : {&Format2, &Format1}) {
        Forms forms(L"zh-CN");
        const std::vector<uint8_t> en = draw(words, L"en-US"), zh = draw(words, L"zh-CN"), ja = draw(words, L"ja-JP"),
                                   fr = draw(words, L"fr-FR");
        CHECK(!en.empty() && en == zh && fr == zh);
        CHECK(!ja.empty() && ja != zh);  // Japanese forms are other glyphs: the comparison can fail
        han::Use(L"ja-JP");
        CHECK(draw(words, L"en-US") == ja && draw(words, L"zh-CN") == zh);
    }
}
