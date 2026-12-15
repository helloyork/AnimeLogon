// What the parser warns of in a component that reads and then shows nothing, or not what was meant
// (parser/src/slips.h); that it warns of nothing else, in the component skill's examples least of all; and
// the fields it takes AnimeLogon's objects to have, held against the reference and what a moment gives.
#include "check.h"

#include <windows.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "animelogon/alcrender.h"
#include "animelogon/data.h"
#include "animelogon/text.h"
#include "checker.h"
#include "lspdocs.h"
#include "slips.h"

using namespace animelogon;
using namespace animelogon::checker;
namespace fs = std::filesystem;

namespace {

// The warnings of a component whose <settings> hold `settings` and whose one panel holds `markup`, each
// "line: message", the markup starting on line 5; an error where it does not read.
std::vector<std::wstring> Said(const std::wstring &settings, const std::wstring &markup) {
    const std::wstring text = L"<meta format=\"2\" name=\"T\" category=\"time\"/>\n<permissions><media allow=\"read cover\" description=\"x\"/></permissions>\n"
                              L"<settings>" + settings + L"</settings>\n<div anchor=\"center\" size=\"8\">\n" + markup + L"\n</div>\n";
    alc::Component c;
    alc::Written written;
    std::wstring why;
    if (!alc::Parse(ToUtf8(text), &c, &why, {}, nullptr, nullptr, &written)) return {L"error: " + why};
    Report r;
    FindSlips(c, written, [](const std::wstring &name) { return name == L"assets/there.png"; }, &r);
    std::vector<std::wstring> out;
    for (const Diagnostic &d : r.items()) out.push_back(std::to_wstring(d.line) + L": " + d.message);
    return out;
}

// Whether there is one warning, on `line`, that holds each of `words`.
bool Warns(const std::wstring &settings, const std::wstring &markup, int line, const std::vector<std::wstring> &words) {
    const std::vector<std::wstring> said = Said(settings, markup);
    bool ok = said.size() == 1 && said[0].compare(0, std::to_wstring(line).size() + 2, std::to_wstring(line) + L": ") == 0;
    for (const std::wstring &w : words) ok = ok && said[0].find(w) != std::wstring::npos;
    if (!ok) {
        std::printf("  %s\n", ToUtf8(markup).c_str());
        for (const std::wstring &s : said) std::printf("    said: %s\n", ToUtf8(s).c_str());
    }
    return ok;
}

bool Quiet(const std::wstring &settings, const std::wstring &markup) {
    const std::vector<std::wstring> said = Said(settings, markup);
    if (!said.empty()) std::printf("  %s\n", ToUtf8(markup).c_str());
    for (const std::wstring &s : said) std::printf("    said: %s\n", ToUtf8(s).c_str());
    return said.empty();
}

const std::wstring kSize = L"<number id=\"size\" label=\"S\" default=\"1\" min=\"0\" max=\"2\" step=\"0.1\"/>";
const std::wstring kOn = L"<toggle id=\"on\" label=\"On\" default=\"false\"/>";
const std::wstring kFont = L"<font id=\"font\" label=\"F\" default=\"\"/>";
const std::wstring kPicture = L"<picture id=\"me\" label=\"M\"/>";

}  // namespace

TEST(SlipsANumberWithoutItsUnitIsWarnedOf) {
    CHECK(Warns(kSize, L"<p>x</p>\n<p style=\"font-size: {Settings.size}; color: #FFF\">x</p>", 6,
                {L"without a unit", L"the whole style=\"...\" is left out", L"font-size: {Settings.size}rem"}));
    CHECK(Warns(kSize, L"<p style=\"rotate: {Time.second * 6}\">x</p>", 5, {L"rotate: {Time.second * 6}deg"}));
    CHECK(Warns(kSize, L"<p style:font-size={Settings.size}>x</p>", 5, {L"font-size is left out", L"style:font-size=\"{Settings.size}rem\""}));
    CHECK(Warns(kSize, L"{@const s = Settings.size * 2}<p style=\"width: {s}\">x</p>", 5, {L"width: {s}rem"}));
    CHECK(Warns(kOn, L"<p style=\"padding: {Settings.on and 5 or 0} 1rem\">x</p>", 5, {L"without a unit"}));
    // Numbers where numbers go, and units wherever they come from.
    CHECK(Quiet(kSize, L"<p style=\"opacity: {Settings.size}; z-index: {Time.hour}; font-weight: {Settings.size * 400}; line-height: {Settings.size}\">x</p>"));
    CHECK(Quiet(kSize, L"<p style=\"margin: 0 {Settings.size}px; width: {Settings.size * 50}%; transform: rotate({Time.second * 6}deg)\">x</p>"));
    CHECK(Quiet(kSize, L"<p style:width={Settings.size .. \"rem\"} style=\"--w: {Settings.size}; width: calc(var(--w) * 1rem)\">x</p>"));
    CHECK(Quiet(kOn, L"<p style=\"margin-left: {Settings.on and 0 or '1rem'}\">x</p>"));
}

TEST(SlipsAValueThatMayBeMissingFromAStyleIsWarnedOf) {
    CHECK(Warns(L"", L"<p style=\"width: {Battery.percent}%; color: #FFF\">x</p>", 5,
                {L"without a battery", L"{Battery.percent or 0}", L"style:width={Battery.percent .. \"%\"}"}));
    CHECK(Warns(L"", L"<p style=\"width: {Media.progress * 100}%\">x</p>", 5, {L"Media.progress has no value (nil) while nothing plays"}));
    CHECK(Warns(L"", L"<p style=\"--level: {Battery.level}\">x</p>", 5, {L"{Battery.level or 0}"}));
    CHECK(Warns(L"", L"{@const p = Battery.percent}<p style=\"width: {p}%\">x</p>", 5, {L"Battery.percent has no value"}));
    CHECK(Warns(kPicture, L"<p style=\"background: url({Settings.me})\">x</p>", 5, {L"while no picture is chosen", L"style:background="}));
    CHECK(Warns(L"", L"<p style=\"left: {Pointer.x * 100}%\">x</p>", 5, {L"while the pointer is elsewhere"}));
    CHECK(Warns(kOn, L"<p style=\"opacity: {Settings.on and 0.5}\">x</p>", 5, {L"can be false", L"{Settings.on and 0.5 or a}"}));
    CHECK(Warns(kOn, L"<p style=\"opacity: {Settings.on}\">x</p>", 5, {L"is true or false"}));
    // Not where something stands in for it, or where it is known to be there.
    for (const wchar_t *markup : {
             L"<p style=\"width: {Battery.percent or 0}%\">x</p>",
             L"<p style=\"width: {(Battery.percent or 0) * 2}%\">x</p>",
             L"<p style=\"width: {Battery.percent and Battery.percent / 2 or 5}%\">x</p>",
             L"<p style:width={Battery.percent .. \"%\"}>x</p>",
             L"<p style={Battery.percent and (\"width: \" .. Battery.percent .. \"%\")}>x</p>",
             L"{#if Battery.percent}<p style=\"width: {Battery.percent}%\">x</p>{/if}",
             L"{#if Battery.percent and Battery.percent < 20}<p style=\"width: {Battery.percent}%\">x</p>{/if}",
             L"{#if Battery.percent > 20}<p style=\"width: {Battery.percent}%\">x</p>{/if}",
             L"{#if not Battery.percent}<p>x</p>{:else}<p style=\"width: {Battery.percent}%\">x</p>{/if}",
             L"{#if Battery.percent == nil}<p>x</p>{:else}<p style=\"width: {Battery.percent}%\">x</p>{/if}",
             L"{#if (Battery.percent or 0) > 0}<p style=\"width: {Battery.percent}%\">x</p>{/if}",
             L"{@const p = Battery.percent}{#if p}<p style=\"width: {Battery.percent}%; height: {p}%\">x</p>{/if}",
             L"{@const has = (Battery.percent or 0) ~= 0}{#if has}<p style=\"width: {Battery.percent}%\">x</p>{/if}",
             L"{#if Pointer}<p style=\"left: {Pointer.x * 100}%\">x</p>{/if}",
             L"{#each {{x = 1}, {x = 2}} as p, i}<p style=\"left: {p.x}rem; top: {i}rem\">x</p>{/each}",
             L"{#each System.cpuHistory as v}<p style=\"height: {v * 100}%\">x</p>{/each}",
         })
        CHECK(Quiet(L"", markup));
    // A condition about something else says nothing of it.
    CHECK(Said(kOn, L"{#if Settings.on}<p style=\"width: {Battery.percent}%\">x</p>{/if}").size() == 1);
    CHECK(Said(L"", L"{#if Battery.percent or Time.hour > 3}<p style=\"width: {Battery.percent}%\">x</p>{/if}").size() == 1);
}

TEST(SlipsAFontsNameWithoutQuotesIsWarnedOf) {
    CHECK(Warns(kFont, L"<p style=\"font-family: {Settings.font}\">x</p>", 5, {L"quotes", L"font-family: '{Settings.font}'"}));
    CHECK(Warns(kFont, L"<p style:font-family={Settings.font ~= \"\" and Settings.font or nil}>x</p>", 5, {L"quotes"}));
    CHECK(Quiet(kFont, L"<p style=\"font-family: '{Settings.font}'\">x</p>"));
    CHECK(Quiet(kFont, L"<p style:font-family={Settings.font ~= \"\" and ('\"' .. Settings.font .. '\"') or nil}>x</p>"));
}

TEST(SlipsAFieldAnObjectDoesNotHaveIsWarnedOf) {
    CHECK(Warns(L"", L"<p>{Time.txt}</p>", 5, {L"Time has no field txt", L"Did you mean Time.text?", L"monthname"}));
    CHECK(Warns(L"", L"{#if Battery.charge}<p>x</p>{/if}", 5, {L"Battery has no field charge", L"It has glyph, level, percent"}));
    CHECK(Warns(L"", L"{@const there = Time.at(\"Asia/Tokyo\")}<p>{there.date}</p>", 5, {L"there has no field date"}));
    CHECK(Warns(L"<place id=\"where\" label=\"W\" default=\"31.23,121.47\"/>", L"<p>{Settings.where.city}</p>", 5, {L"a place has no field city"}));
    CHECK(Quiet(L"<place id=\"where\" label=\"W\" default=\"31.23,121.47\"/>",
                L"<p>{Time.at(Settings.where.tz).text} {Settings.where.name} {Time.text} {Media.title} {Locale.resolved} {Panel.width}</p>"));
    // A name of the component's own is not the object's.
    CHECK(Quiet(L"", L"{#each {{txt = 1}} as t}<p>{t.txt}</p>{/each}"));
}

TEST(SlipsANumberWhoseSliderCannotHoldItsDefaultIsWarnedOf) {
    CHECK(Warns(L"<number id=\"a\" label=\"A\" default=\"0.3\"/>", L"<p>x</p>", 3, {L"has no range", L"min=\"0\" max=\"1\" step=\"0.05\""}));
    CHECK(Warns(L"<number id=\"a\" label=\"A\" default=\"1\" unit=\"percent\"/>", L"<p>x</p>", 3, {L"10000%"}));
    CHECK(Warns(L"<number id=\"a\" label=\"A\" default=\"1\" min=\"0\" max=\"1\"/>", L"<p>x</p>", 3, {L"has only its ends"}));
    CHECK(Warns(L"<number id=\"a\" label=\"A\" default=\"1.5\" min=\"0\" max=\"4\"/>", L"<p>x</p>", 3, {L"steps of 1"}));
    CHECK(Quiet(L"<number id=\"a\" label=\"A\" default=\"3\"/><number id=\"b\" label=\"B\" default=\"0.3\" min=\"0\" max=\"1\" step=\"0.1\"/>"
                L"<number id=\"c\" label=\"C\" default=\"5\" min=\"1\" max=\"12\"/>", L"<p>x</p>"));
}

TEST(SlipsAPictureThatIsNotThereIsWarnedOf) {
    CHECK(Warns(L"", L"<p>x</p>\n<img src=\"assets/gone.png\"/>", 6, {L"assets/gone.png is not in the component's folder"}));
    CHECK(Warns(L"", L"<p style=\"background: url(assets/gone.png)\">x</p>", 5, {L"assets/gone.png"}));
    CHECK(Warns(kOn, L"<img src={Settings.on and \"assets/there.png\" or \"assets/gone.png\"}/>", 5, {L"assets/gone.png"}));
    CHECK(Quiet(L"", L"<img src=\"assets/there.png\"/><img src={\"assets/day\" .. Time.weekday .. \".png\"}/>"));
}

// {@const}s that each name the one before twice: worked out once each, not twice as often with every one.
TEST(SlipsLongChainsOfNamesAreWorkedOutOnce) {
    std::wstring chain = L"{@const a0 = Battery.percent}";
    for (int i = 1; i <= 60; ++i) chain += Format(L"{@const a%d = a%d + a%d}", i, i - 1, i - 1);
    const ULONGLONG began = GetTickCount64();
    CHECK(Warns(L"", chain + L"<p style=\"width: {a60}%\">x</p>", 5, {L"Battery.percent has no value"}));
    CHECK(Quiet(L"", chain + L"{#if a60 > 1 and a59 > 1}<p style=\"width: {a60}%\">x</p>{/if}"));
    CHECK(GetTickCount64() - began < 5000);
}

// The place of a warning in a file component.alc imports is that file's.
TEST(SlipsAreWhereTheyAreWritten) {
    const alc::Imports imports = [](const std::wstring &, std::string *utf8, std::wstring *) {
        *utf8 = "<p>one</p>\n<p>{Time.txt}</p>\n";
        return true;
    };
    alc::Component c;
    alc::Written written;
    std::wstring why;
    CHECK(alc::Parse("<meta format=\"2\" name=\"T\"/>\n<div anchor=\"center\">\n  <import file=\"more.alc\"/>\n  <p>\n{Time.dat}</p>\n</div>\n", &c, &why, imports,
                     nullptr, nullptr, &written));
    Report r;
    FindSlips(c, written, [](const std::wstring &) { return true; }, &r);
    CHECK(r.items().size() == 2);
    if (r.items().size() != 2) return;
    CHECK(r.items()[0].file == L"more.alc" && r.items()[0].line == 2 && r.items()[0].column == 4);
    CHECK(r.items()[1].file == L"component.alc" && r.items()[1].line == 5 && r.items()[1].column == 1);
    CHECK(r.items()[0].severity == Severity::Warning && !r.Refused());
}

// Nothing to warn of in what authors start from: the component skill's examples, and so the templates. (The
// built-in components: ParserBuiltInsReadWithNothingToNote.)
TEST(SlipsTheExamplesHaveNone) {
    size_t checked = 0;
    for (const fs::directory_entry &e : fs::directory_iterator(fs::path(ANIMELOGON_REFERENCE_DIR).parent_path() / L"examples")) {
        if (!e.is_directory() || e.path().filename().wstring().compare(0, 7, L"format2") != 0) continue;
        const Result result = Check(e.path());
        CHECK(result.ok());
        for (const Diagnostic &d : result.report.items()) {
            if (d.severity == Severity::Note) continue;
            std::printf("  %s:%d: %s\n", ToUtf8(e.path().filename().wstring()).c_str(), d.line, ToUtf8(d.message).c_str());
            CHECK(d.severity == Severity::Note);
        }
        ++checked;
    }
    CHECK(checked > 20);
}

// An operator of JavaScript's is refused with what to write for it.
TEST(SlipsOperatorsOfOtherLanguagesSayWhatToWrite) {
    const struct {
        const wchar_t *expression, *says;
    } cases[] = {{L"Time.hour != 3", L"~="},      {L"Time.hour !== 3", L"~="},        {L"Time.hour && 1", L"a and b"}, {L"Time.ampm || 1", L"a or b"},
                 {L"Time.ampm ?? 1", L"a or b"}, {L"!Time.ampm", L"not a"},          {L"Time.hour > 3 ? 1 : 2", L"condition and a or b"}};
    for (const auto &c : cases) {
        expr::Expression e;
        std::wstring why;
        CHECK(!expr::Compile(c.expression, expr::Mode::Value, &e, &why));
        CHECK(why.find(c.says) != std::wstring::npos && why.find(L"unexpected character") == std::wstring::npos);
    }
}

// The fields the checks take the objects to have are those the reference describes and, for the parts a
// script reads as tables, every one a moment full of data gives.
TEST(SlipsKnowTheFieldsTheReferenceAndTheLockScreenHave) {
    const auto bytes = [](const wchar_t *name) {
        std::ifstream in(fs::path(ANIMELOGON_REFERENCE_DIR) / name, std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    };
    const lsp::Docs docs = lsp::ReadDocs(bytes(L"format-2.md"), bytes(L"css.md"));
    for (const std::wstring &object : ObjectNames()) {
        const auto described = docs.fields.find(object);
        if (object == L"Time.at()" || object == L"Locale" || object == L"Service") continue;  // described in tables of their own
        CHECK(described != docs.fields.end());
        if (described == docs.fields.end()) continue;
        std::vector<std::wstring> known = FieldsOf(object), said;
        for (const lsp::FieldDoc &f : described->second)
            if (f.name != L"at" && f.name != L"format") said.push_back(f.name);  // called, not read
        std::sort(known.begin(), known.end());
        std::sort(said.begin(), said.end());
        if (known != said) std::printf("  %s: %zu fields known, %zu described\n", ToUtf8(object).c_str(), known.size(), said.size());
        CHECK(known == said);
    }
    alc::Moment m;
    GetLocalTime(&m.local);
    m.utc = 134070000000000000ull;
    const data::Snapshot sample = data::Sample(m.utc);
    m.data = &sample;
    m.locked = true;
    const expr::Value parts = alc::DataOf(m, alc::DataParts());
    CHECK(parts.table() && parts.table()->fields.size() == alc::DataParts().size());
    if (!parts.table()) return;
    for (const auto &[part, value] : parts.table()->fields) {
        const std::vector<std::wstring> known = FieldsOf(part);
        CHECK(value.table() && !known.empty());
        if (!value.table()) continue;
        for (const auto &[name, field] : value.table()->fields) {
            const bool is = std::find(known.begin(), known.end(), name) != known.end();
            if (!is) std::printf("  %s.%s is not known\n", ToUtf8(part).c_str(), ToUtf8(name).c_str());
            CHECK(is);
        }
    }
}
