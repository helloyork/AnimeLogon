// Values that follow an input along a curve: a <drive>, which is a straight line, and <keys by>. What they come to at the
// sound, data and settings is held to a table the Editor's page is held to as well; and they go as the setting they
// follow does, leaving what they come to at its default (app/src/sceneedit.h RemoveSetting, UnplaceSetting).
#include "check.h"

#include <cmath>
#include <cstdlib>
#include <random>

#include "animelogon/scenegraph.h"
#include "animelogon/text.h"
#include "json.h"
#include "responsevalues.h"
#include "sceneedit.h"

using namespace animelogon;
using app::sceneedit::Moment;
using app::sceneedit::MomentRef;
namespace edit = app::sceneedit;
namespace sg = animelogon::scenegraph;

namespace {

sg::Document Read(const std::string &text) {
    sg::Document d;
    std::wstring why;
    if (!sg::Parse(text, sg::Mode::Package, &d, &why)) {
        std::printf("  does not read: %ls\n%s\n", why.c_str(), text.c_str());
        CHECK(false);
    }
    return d;
}
// A picture with a glow and a bone, and settings before it.
MomentRef Of(const std::string &motions, const std::string &settings = "", const std::string &bone = "") {
    auto m = std::make_shared<Moment>();
    m->scene.document = sg::Write(Read("<scene format=\"3\" name=\"Sea\" width=\"1920\" height=\"1080\"><settings>" + settings +
                                       "<number id=\"other\" label=\"Other\" min=\"0\" max=\"1\" default=\"0.5\"/></settings>"
                                       "<assets><image id=\"image-1\" file=\"pictures/image-1.png\"/><rig id=\"rig-1\" file=\"rigs/rig-1.rig\"/></assets>"
                                       "<layer id=\"layer-1\" source=\"image-1\" x=\"300\" y=\"100\" width=\"400\" height=\"800\" opacity=\"$other\" rig=\"rig-1\">"
                                       "<effect id=\"glow-1\" type=\"glow\" strength=\"0.9\"/>" + motions + "<bone id=\"hair-1\">" + bone + "</bone></layer></scene>"));
    m->scene.pixels = {{L"image-1", Format(L"%064x", 1)}, {L"rig-1", Format(L"%064x", 2)}};
    return m;
}
edit::Result Do(const MomentRef &m, const std::wstring &text) {
    json::Value v;
    CHECK(json::Parse(text, &v));
    return edit::Apply(*m, v, {[](const scenedraft::Pixels &) { return Format(L"%064x", 9); }, nullptr, {}, {}});
}
std::string Done(const MomentRef &m, const std::wstring &text) {
    const edit::Result r = Do(m, text);
    if (!r) std::printf("  refused: %ls: %ls\n", text.c_str(), r.why.c_str());
    CHECK(r);
    if (r) Read(r.moment->scene.document);
    return r ? r.moment->scene.document : "";
}
bool Has(const std::string &document, const std::string &text) {
    if (document.find(text) != std::string::npos) return true;
    std::printf("  no %s in:\n%s\n", text.c_str(), document.c_str());
    return false;
}

}  // namespace

// What the Editor's page draws of such a curve (app/web/src/editor/response.ts) is held to the same table as this,
// responsevalues.h: scenes by chance, what the page is told of each, and what the value comes to at points of its input.
// Run with ANIMELOGON_RESPONSE_VALUES naming a file to write the table anew.
TEST(SceneResponseValuesAreThoseOfTheTable) {
    std::mt19937 random(20261213);
    const auto below = [&](int n) { return (int)(random() % (unsigned)n); };
    const auto part = [&] { return below(1001) / 1000.0; };
    const char *file = std::getenv("ANIMELOGON_RESPONSE_VALUES");
    std::string table;
    size_t checked = 0, entry = 0;
    for (; entry < std::size(kResponseValues); ++entry) {
        struct Input { const char *by; double low, high; };
        constexpr Input kInputs[] = {{"audio.bass", 0, 1}, {"clock.day", 0, 1}, {"date.month", 1, 12}, {"battery.level", 0, 1}, {"$much", -20, 60}};
        const Input &of = kInputs[entry % std::size(kInputs)];
        const double span = of.high - of.low;
        std::string motion;
        if (entry % 3 == 0) {
            const double from = part() * 300, to = part() * 300, a = of.low + span * part() * 0.4, b = of.high - span * part() * 0.4;
            const int range = below(3);
            motion = ToUtf8(Format(L"<drive property=\"x\" by=\"%hs\" from=\"%.2f\" to=\"%.2f\"", of.by, from, to));
            if (range) motion += ToUtf8(range == 1 ? Format(L" range=\"%.3f %.3f\"", a, b) : Format(L" range=\"%.3f %.3f\"", b, a));
            motion += "/>";
        } else {
            motion = ToUtf8(Format(L"<keys property=\"x\" by=\"%hs\">", of.by));
            const int n = 1 + below(6);
            for (int k = 0; k < n; ++k) {
                // Some of them reach past either end of the input.
                const double at = of.low - span * 0.1 + span * 1.2 * (k + part() * 0.8) / n, value = part() * 300;
                motion += ToUtf8(Format(L"<key at=\"%.4f\" value=\"%.2f\"", at, value));
                constexpr const wchar_t *kEases[] = {L"", L" ease=\"smooth\"", L" ease=\"auto\"", L" ease=\"step\"", L" ease=\"in\"", L" ease=\"out\""};
                const double x1 = part(), y1 = part(), x2 = part(), y2 = part();
                const int ease = below(8);
                motion += ToUtf8(ease < 6   ? std::wstring(kEases[ease])
                                 : ease < 7 ? Format(L" ease=\"bezier\" bezier=\"%.2f %.2f %.2f %.2f\"", x1, y1, x2, y2)
                                            : Format(L" ease=\"bezier\" handles=\"%.2f %.2f %.2f %.2f\"", x1, y1 * 200 - 100, x2, y2 * 200 - 100));
                motion += "/>";
            }
            motion += "</keys>";
        }
        const MomentRef m = Of(motion, "<number id=\"much\" label=\"Much\" min=\"-20\" max=\"60\" default=\"4\"/>");
        const sg::Document d = Read(m->scene.document);
        json::Writer w;
        w.BeginObject().Key(L"scene").BeginObject();
        edit::Write(w, *m, {});
        w.EndObject().Key(L"values").BeginArray();
        std::vector<double> came;
        for (int i = 0; i < 24; ++i) {
            const double at = of.low + (span == 11 ? i % 12 : std::round(span * i / 23 * 1e4) / 1e4);
            sg::Inputs in;
            sg::Values values;
            if (of.by[0] == '$') values[FromUtf8(of.by + 1)] = Format(L"%.4f", at);
            else sg::SetInputNumber(&in, FromUtf8(of.by), at);
            came.push_back(sg::EvaluateAll(d, values, in).nodes[0].x);
            w.BeginArray().Number(std::round(at * 1e4) / 1e4).Number(std::round(came.back() * 1e4) / 1e4).EndArray();
        }
        w.EndArray().EndObject();
        const std::wstring &text = w.text();
        table += (table.empty() ? "" : "\n") + std::string("    R\"(") + ToUtf8(text) + ")\",";
        if (file) continue;
        const std::wstring kept = FromUtf8(kResponseValues[entry]);
        json::Value was;
        const size_t cut = text.find(L"\"values\":[[");
        // The scene to the letter, and its values but for how a processor rounds.
        CHECK(json::Parse(kept, &was) && kept.compare(0, cut, text, 0, cut) == 0);
        size_t at = 0;
        for (const json::Value &pair : was[L"values"].Items()) {
            CHECK(at < came.size() && std::abs(pair[(size_t)1].Num() - came[at]) < 1e-3);
            ++at, ++checked;
        }
    }
    if (file) {
        if (FILE *f = nullptr; !fopen_s(&f, file, "wb")) {
            fwrite(table.data(), 1, table.size(), f);
            fclose(f);
        }
        return;
    }
    std::printf("  %zu values of %zu scenes\n", checked, entry);
    CHECK(checked == entry * 24);
}

// A setting deleted, or taken off a value, leaves the value as the curve by it has it at the default.
TEST(SceneCurvesOfASettingGoWithIt) {
    const std::string much = "<number id=\"much\" label=\"Much\" min=\"0\" max=\"10\" default=\"4\"/>";
    const std::string curve = "by=\"$much\"><key at=\"0\" value=\"1\"/><key at=\"2\" value=\"2\" ease=\"step\"/><key at=\"6\" value=\"0\"/></keys>";
    const std::wstring remove = LR"({"do":"settingRemove","id":"much"})";
    const auto unplace = [](const wchar_t *on, const wchar_t *name) { return Format(LR"({"do":"settingUnplace","id":"much","on":"%s","name":"%s","drop":true})", on, name); };

    // An effect's value, by keys and by a drive over a range of its own, either way round.
    const MomentRef keys = Of("<keys property=\"glow-1.strength\" " + curve, much);
    for (const std::wstring &e : {remove, unplace(L"glow-1", L"strength")}) {
        const std::string d = Done(keys, e);
        CHECK(Has(d, "strength=\"2\"") && d.find("$much") == std::string::npos && d.find("<keys") == std::string::npos && d.find("id=\"much\"") == std::string::npos);
    }
    const MomentRef drive = Of("<drive property=\"glow-1.strength\" by=\"$much\" from=\"1\" to=\"2\" range=\"3 5\"/>", much);
    const MomentRef back = Of("<drive property=\"glow-1.strength\" by=\"$much\" from=\"1\" to=\"2\" range=\"8 0\"/>", much);
    const MomentRef past = Of("<drive property=\"glow-1.strength\" by=\"$much\" from=\"1\" to=\"2\" range=\"0 2\"/>", much);
    for (const std::wstring &e : {remove, unplace(L"glow-1", L"strength")}) CHECK(Has(Done(drive, e), "strength=\"1.5\"") && Has(Done(back, e), "strength=\"1.5\"") && Has(Done(past, e), "strength=\"2\""));

    // With handles, the cubic between the two keys.
    const MomentRef bent = Of("<keys property=\"glow-1.strength\" by=\"$much\"><key at=\"0\" value=\"0\" ease=\"bezier\" handles=\"0.5 1 0.5 -1\"/><key at=\"8\" value=\"2\"/></keys>", much);
    CHECK(Has(Done(bent, remove), "strength=\"1\""));

    // A layer's own, a bone's, and the weight of an additive track.
    CHECK(Has(Done(Of("<keys property=\"x\" " + curve, much), remove), " x=\"2\""));
    const MomentRef bone = Of("", much, "<keys property=\"rotation\" " + curve);
    CHECK(Has(Done(bone, remove), "rotation=\"2\"") && Has(Done(bone, unplace(L"layer-1/hair-1", L"rotation")), "rotation=\"2\""));
    const std::string weight = "by=\"$much\"><key at=\"0\" value=\"0\"/><key at=\"10\" value=\"1\"/></keys>";
    const MomentRef weighed = Of("<keys property=\"x\" add=\"true\" id=\"track-1\"><key at=\"0\" value=\"5\"/></keys><keys property=\"track-1.weight\" " + weight, much);
    CHECK(Has(Done(weighed, remove), "weight=\"0.4\""));

    // An additive track along it goes on adding what it did.
    const MomentRef added = Of("<keys property=\"x\" add=\"true\" id=\"track-1\" weight=\"0.5\" " + curve, much);
    for (const std::wstring &e : {remove, unplace(L"layer-1", L"x")}) {
        const std::string d = Done(added, e);
        CHECK(Has(d, "<key at=\"0\" value=\"2\"/>") && Has(d, "weight=\"0.5\"") && d.find("$much") == std::string::npos);
        CHECK(sg::EvaluateAll(Read(d), {}, {}).nodes[0].x == 301);
    }
}
