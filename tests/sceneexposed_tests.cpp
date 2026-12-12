// What a scene leaves to whoever uses its theme, its exposed properties: how the format reads and writes their words in
// other languages and their conditions, how many there may be, and the Editor's edits of them (app/src/sceneedit.h
// PutSetting and the rest): groups, order, places, conditions, and that the theme built has exactly the settings the
// panel lists as used, in its order, groups, words and conditions.
#include "check.h"

#include <set>

#include "animelogon/scenegraph.h"
#include "animelogon/text.h"
#include "json.h"
#include "sceneedit.h"

using namespace animelogon;
using app::sceneedit::MomentRef;
namespace edit = app::sceneedit;
namespace sg = animelogon::scenegraph;

namespace {

std::string Scene(const std::string &settings, const std::string &body = "<fill color=\"#102030\"/>") {
    return "<scene format=\"3\" name=\"t\" width=\"1920\" height=\"1080\">" + settings + body + "</scene>";
}
bool Reads(const std::string &text, sg::Document *d = nullptr, std::wstring *why = nullptr) {
    sg::Document own;
    std::wstring w;
    const bool ok = sg::Parse(text, sg::Mode::Package, d ? d : &own, &w);
    if (why) *why = w;
    return ok;
}

std::wstring Pixels(int n) { return Format(L"%064x", n); }
MomentRef Start() { return edit::FromPicture(L"Sea", Pixels(1), 3840, 2160).moment; }
sg::Document Read(const MomentRef &m) {
    sg::Document d;
    std::wstring why;
    if (!m || !sg::Parse(m->scene.document, sg::Mode::Package, &d, &why)) {
        std::printf("  does not read: %ls\n", why.c_str());
        CHECK(false);
    }
    return d;
}
edit::Result Do(const MomentRef &m, const std::wstring &text) {
    json::Value v;
    CHECK(json::Parse(text, &v));
    static int made = 5000;
    return edit::Apply(*m, v, {[](const scenedraft::Pixels &) { return Pixels(++made); }, nullptr, {}});
}
MomentRef Done(const MomentRef &m, const std::wstring &text) {
    const edit::Result r = Do(m, text);
    if (!r) std::printf("  refused: %ls: %ls\n", text.c_str(), r.why.c_str());
    CHECK(r);
    return r ? r.moment : m;
}
// A new setting's id.
std::wstring Made(MomentRef *m, const std::wstring &text) {
    const edit::Result r = Do(*m, text);
    CHECK(r && r.made.size() == 1);
    if (!r) return L"";
    *m = r.moment;
    return r.made[0];
}
json::Value Page(const MomentRef &m) {
    json::Writer w;
    w.BeginObject();
    edit::Write(w, *m, [](const std::wstring &, int *, int *) { return false; });
    w.EndObject();
    json::Value v;
    CHECK(json::Parse(w.text(), &v));
    return v;
}
std::wstring Ids(const sg::Document &d) {
    std::wstring s;
    for (const sg::Setting &st : d.settings) s += (s.empty() ? L"" : L" ") + st.base.id + (st.group.empty() ? L"" : L"@" + st.group);
    return s;
}

}  // namespace

// <tr lang label [detail]/> in a setting, a group and an option: read, kept as written, and asked for by language.
TEST(SceneSettingsHaveWordsInOtherLanguages) {
    const std::string settings =
        "<settings><group label=\"天气\"><tr lang=\"en\" label=\"Weather\"/><tr lang=\"ja\" label=\"天気\"/>"
        "<toggle id=\"petals\" label=\"花瓣\" default=\"on\"><tr lang=\"en\" label=\"Petals\" detail=\"Falling\"/></toggle>"
        "<number id=\"amount\" label=\"花瓣数量\" min=\"2\" max=\"40\" default=\"12\" when=\"$petals\"><tr lang=\"zh-Hant\" label=\"花瓣數量\"/></number>"
        "</group><choice id=\"time\" label=\"时段\" default=\"day\"><option value=\"day\" label=\"白天\"><tr lang=\"en\" label=\"Day\"/></option>"
        "<option value=\"night\" label=\"夜晚\"/></choice></settings>";
    sg::Document d;
    std::wstring why;
    CHECK(Reads(Scene(settings), &d, &why));
    if (d.settings.size() != 3) { CHECK(false); return; }
    const sg::Setting &petals = d.settings[0], &amount = d.settings[1], &time = d.settings[2];
    CHECK(sg::LabelIn(petals, L"en") == L"Petals" && sg::DetailIn(petals, L"en") == L"Falling" && sg::LabelIn(petals, L"ja") == L"花瓣");
    CHECK(sg::GroupIn(petals, L"en") == L"Weather" && sg::GroupIn(amount, L"ja") == L"天気" && sg::GroupIn(amount, L"zh-Hant") == L"天气");
    CHECK(sg::LabelIn(amount, L"zh-Hant") == L"花瓣數量" && sg::LabelIn(amount, L"en") == L"花瓣数量");
    CHECK(sg::OptionIn(time, time.base.options[0], L"en") == L"Day" && sg::OptionIn(time, time.base.options[1], L"en") == L"夜晚");
    CHECK(time.group.empty() && sg::GroupIn(time, L"en").empty());
    // Written back as read.
    sg::Document again;
    CHECK(Reads(sg::Write(d), &again) && sg::Write(again) == sg::Write(d) && sg::Write(d).find("lang=\"en\" label=\"Weather\"") != std::string::npos);
    // Shown only while the switch is on, and only while what that is under is shown.
    CHECK(sg::Shown(d, {}, amount) && !sg::Shown(d, {{L"petals", L"off"}}, amount));

    // What a <tr> may not be.
    for (const char *bad : {
             "<settings><toggle id=\"a\" label=\"a\" default=\"on\"><tr lang=\"fr\" label=\"A\"/></toggle></settings>",
             "<settings><toggle id=\"a\" label=\"a\" default=\"on\"><tr lang=\"en\"/></toggle></settings>",
             "<settings><toggle id=\"a\" label=\"a\" default=\"on\"><tr lang=\"en\" label=\"A\"/><tr lang=\"en\" label=\"B\"/></toggle></settings>",
             "<settings><toggle id=\"a\" label=\"a\" default=\"on\"><tr lang=\"en\" label=\"A\" colour=\"red\"/></toggle></settings>",
             "<settings><group label=\"g\"><tr lang=\"en\" label=\"G\" detail=\"no\"/><toggle id=\"a\" label=\"a\" default=\"on\"/></group></settings>",
             "<settings><tr lang=\"en\" label=\"A\"/></settings>",
             "<settings><choice id=\"c\" label=\"c\" default=\"x\"><option value=\"x\" label=\"x\"><option value=\"y\" label=\"y\"/></option></choice></settings>",
             "<settings><toggle id=\"a\" label=\"a\" default=\"on\"><tr lang=\"en\" label=\"0123456789012345678901234567890123456789X\"/></toggle></settings>"})
        CHECK(!Reads(Scene(bad)));
}

// 64 settings, not 65; and settings shown under each other, however far round, are refused.
TEST(SceneSettingsLimitsAndConditions) {
    std::string many;
    for (size_t i = 0; i < sg::kMaxSettings; ++i) many += "<toggle id=\"s" + std::to_string(i) + "\" label=\"s\" default=\"on\"/>";
    CHECK(sg::kMaxSettings == 64 && Reads(Scene("<settings>" + many + "</settings>")));
    CHECK(!Reads(Scene("<settings>" + many + "<toggle id=\"one-more\" label=\"s\" default=\"on\"/></settings>")));
    const std::string round =
        "<settings><toggle id=\"a\" label=\"a\" default=\"on\" when=\"$c\"/><toggle id=\"b\" label=\"b\" default=\"on\" when=\"$a\"/>"
        "<toggle id=\"c\" label=\"c\" default=\"on\" when=\"!$b\"/></settings>";
    std::wstring why;
    CHECK(!Reads(Scene(round), nullptr, &why) && why.find(L"depend on each other") != std::wstring::npos);
    // A choice's condition, one way and the other.
    const std::string choice =
        "<settings><choice id=\"t\" label=\"t\" default=\"day\"><option value=\"day\" label=\"d\"/><option value=\"night\" label=\"n\"/></choice>"
        "<color id=\"sky\" label=\"s\" default=\"#000000\" when=\"$t=night\"/><color id=\"sun\" label=\"s\" default=\"#FFFFFF\" when=\"$t!=night\"/></settings>";
    sg::Document d;
    CHECK(Reads(Scene(choice), &d));
    CHECK(!sg::Shown(d, {}, d.settings[1]) && sg::Shown(d, {}, d.settings[2]));
    CHECK(sg::Shown(d, {{L"t", L"night"}}, d.settings[1]) && !sg::Shown(d, {{L"t", L"night"}}, d.settings[2]));
}

// The Editor's settings: made of any kind without a place, in their groups and order, with words by language and a
// condition; each place added and taken away; and what the page is told of them.
TEST(SceneEditExposedProperties) {
    MomentRef m = Done(Start(), LR"({"do":"effectAdd","id":"layer-1","type":"glow"})");
    const std::wstring petals = Made(&m, LR"({"do":"setting","kind":"toggle","label":"Petals","default":"on"})");
    const std::wstring amount = Made(&m, LR"({"do":"setting","kind":"number","label":"Amount","min":0,"max":1,"default":0.5})");
    const std::wstring time = Made(&m, LR"({"do":"setting","kind":"choice","label":"Time","options":[{"value":"day","label":"Day"},{"value":"night","label":"Night","words":{"en":"Night","ja":"夜"}}],"default":"night"})");
    const std::wstring glow = Made(&m, LR"({"do":"setting","kind":"color","label":"Glow","default":"#FFAA00"})");
    sg::Document d = Read(m);
    // Kept while nothing takes them, in the order made.
    CHECK(Ids(d) == petals + L" " + amount + L" " + time + L" " + glow);
    CHECK(d.settings[2].base.kind == skin::SettingKind::Choice && d.settings[2].base.fallback == L"night" && sg::OptionIn(d.settings[2], d.settings[2].base.options[1], L"ja") == L"夜");
    // Refused: no label, a default out of range, a kind it is not, a condition on itself or on nothing, one too many.
    for (const std::wstring &bad : std::vector<std::wstring>{LR"({"do":"setting","kind":"toggle","label":" ","default":"on"})",
                                    LR"({"do":"setting","kind":"number","label":"a","min":0,"max":1,"default":3})",
                                    LR"({"do":"setting","kind":"text","label":"a","default":"x"})",
                                    L"{\"do\":\"setting\",\"id\":\"" + petals + LR"(","kind":"number"})",
                                    L"{\"do\":\"setting\",\"id\":\"" + petals + L"\",\"when\":\"$" + petals + L"\"}",
                                    L"{\"do\":\"setting\",\"id\":\"" + petals + LR"(","when":"$nobody"})",
                                    L"{\"do\":\"setting\",\"id\":\"" + petals + LR"(","words":{"fr":"Pétales"}})"}) {
        const edit::Result r = Do(m, bad);
        CHECK(!r && !r.why.empty() && r.why.find(L"project.") == std::wstring::npos);
    }

    // Groups: made, a setting moved in and out, renamed, moved, taken away.
    m = Done(m, LR"({"do":"settingGroup","label":"","to":"Weather","words":{"en":"Weather","zh-Hant":"天氣"}})");
    m = Done(m, LR"({"do":"settingGroup","label":"","to":"Figure"})");
    CHECK(!Do(m, LR"({"do":"settingGroup","label":"Figure","to":"Weather"})"));
    m = Done(m, L"{\"do\":\"settingMove\",\"id\":\"" + amount + LR"(","group":"Weather","at":0})");
    m = Done(m, L"{\"do\":\"settingMove\",\"id\":\"" + petals + LR"(","group":"Weather","at":0})");
    m = Done(m, L"{\"do\":\"settingMove\",\"id\":\"" + glow + LR"(","group":"Figure","at":-1})");
    d = Read(m);
    CHECK(Ids(d) == time + L" " + petals + L"@Weather " + amount + L"@Weather " + glow + L"@Figure");
    CHECK(sg::GroupIn(d.settings[1], L"zh-Hant") == L"天氣");
    m = Done(m, LR"({"do":"settingGroupMove","label":"Figure","at":0})");
    m = Done(m, LR"({"do":"settingGroup","label":"Figure","to":"People"})");
    CHECK(Ids(Read(m)) == time + L" " + glow + L"@People " + petals + L"@Weather " + amount + L"@Weather");
    // Moved within its group; then to the top, which is before every group.
    m = Done(m, L"{\"do\":\"settingMove\",\"id\":\"" + amount + LR"(","group":"Weather","at":0})");
    CHECK(Ids(Read(m)) == time + L" " + glow + L"@People " + amount + L"@Weather " + petals + L"@Weather");
    MomentRef out = Done(m, L"{\"do\":\"settingMove\",\"id\":\"" + petals + LR"(","group":"","at":-1})");
    CHECK(Ids(Read(out)) == time + L" " + petals + L" " + glow + L"@People " + amount + L"@Weather");
    out = Done(m, LR"({"do":"settingGroupRemove","label":"People"})");
    CHECK(Ids(Read(out)) == time + L" " + glow + L" " + amount + L"@Weather " + petals + L"@Weather");

    // Words and a condition; a word left empty goes.
    m = Done(m, L"{\"do\":\"setting\",\"id\":\"" + amount + LR"(","words":{"en":"Amount of petals","ja":"花びらの量"},"when":"$)" + petals + L"\"}");
    m = Done(m, L"{\"do\":\"setting\",\"id\":\"" + amount + LR"(","words":{"en":"Amount of petals","ja":""}})");
    d = Read(m);
    const sg::Setting *a = d.FindSetting(amount);
    CHECK(a && sg::LabelIn(*a, L"en") == L"Amount of petals" && sg::LabelIn(*a, L"ja") == L"Amount" && a->when == L"$" + petals);
    CHECK(!Do(m, L"{\"do\":\"setting\",\"id\":\"" + petals + L"\",\"when\":\"$" + amount + L"\"}"));  // a number is no condition
    CHECK(!Do(m, L"{\"do\":\"setting\",\"id\":\"" + petals + L"\",\"when\":\"!$" + petals + L"\"}"));

    // Places: one setting in two places; a layer shown by a switch, an effect by a choice.
    m = Done(m, L"{\"do\":\"settingPlace\",\"id\":\"" + amount + LR"(","on":"layer-1","name":"opacity"})");
    m = Done(m, L"{\"do\":\"settingPlace\",\"id\":\"" + amount + LR"(","on":"glow-1","name":"threshold"})");
    m = Done(m, L"{\"do\":\"settingPlace\",\"id\":\"" + glow + LR"(","on":"glow-1","name":"color"})");
    m = Done(m, L"{\"do\":\"settingPlace\",\"id\":\"" + petals + LR"(","on":"layer-1","show":"off"})");
    m = Done(m, L"{\"do\":\"settingPlace\",\"id\":\"" + time + LR"(","on":"glow-1","show":"night"})");
    CHECK(!Do(m, L"{\"do\":\"settingPlace\",\"id\":\"" + time + LR"(","on":"glow-1","show":"noon"})"));
    CHECK(!Do(m, L"{\"do\":\"settingPlace\",\"id\":\"" + petals + LR"(","on":"layer-1","name":"id"})"));
    d = Read(m);
    CHECK(*d.nodes[0].Find(L"opacity") == L"$" + amount && *d.nodes[0].Find(L"when") == L"!$" + petals);
    CHECK(d.nodes[0].effects[0].params == (sg::Attributes{{L"threshold", L"$" + amount}, {L"color", L"$" + glow}}) && d.nodes[0].effects[0].when == L"$" + time + L"=night");
    const json::Value page = Page(m);
    const json::Value &list = page[L"settings"];
    CHECK(list.size() == 4 && page[L"settingGroups"].size() == 2 && page[L"settingGroups"][1][L"label"].Str() == L"Weather" &&
          page[L"settingGroups"][1][L"words"][L"en"].Str() == L"Weather");
    for (const json::Value &s : list.Items()) {
        CHECK(s[L"used"].Bool());
        if (s[L"id"].Str() == amount) {
            CHECK(s[L"places"].size() == 2 && s[L"places"][0][L"on"].Str() == L"layer-1" && s[L"places"][0][L"how"].Str() == L"value" &&
                  s[L"places"][1][L"on"].Str() == L"glow-1" && s[L"places"][1][L"name"].Str() == L"threshold" && s[L"words"][L"en"].Str() == L"Amount of petals" &&
                  s[L"group"].Str() == L"Weather" && s[L"when"].Str() == L"$" + petals && s[L"min"].Num() == 0 && s[L"max"].Num() == 1);
        } else if (s[L"id"].Str() == petals) {
            CHECK(s[L"kind"].Str() == L"toggle" && s[L"places"].size() == 1 && s[L"places"][0][L"how"].Str() == L"show" && s[L"places"][0][L"show"].Str() == L"off");
        } else if (s[L"id"].Str() == time) {
            CHECK(s[L"options"].size() == 2 && s[L"options"][1][L"words"][L"ja"].Str() == L"夜" && s[L"places"][0][L"show"].Str() == L"night");
        }
    }

    // A place taken away has the value it had at the default; the setting stays for the other, then goes with `drop`.
    MomentRef less = Done(m, L"{\"do\":\"settingUnplace\",\"id\":\"" + amount + LR"(","on":"layer-1","name":"opacity","drop":true})");
    d = Read(less);
    CHECK(*d.nodes[0].Find(L"opacity") == L"0.5" && d.FindSetting(amount));
    less = Done(less, L"{\"do\":\"settingUnplace\",\"id\":\"" + amount + LR"(","on":"glow-1","name":"threshold","drop":true})");
    CHECK(!Read(less).FindSetting(amount) && Read(less).FindSetting(petals));
    // A layer shown by a setting taken away is shown as at the default: on, so hidden while off.
    less = Done(m, L"{\"do\":\"settingRemove\",\"id\":\"" + petals + L"\"}");
    d = Read(less);
    CHECK(!d.nodes[0].Find(L"when") && d.nodes[0].Find(L"hidden") && *d.nodes[0].Find(L"hidden") == L"true" && d.FindSetting(amount)->when.empty());
    less = Done(m, L"{\"do\":\"settingRemove\",\"id\":\"" + time + L"\"}");
    CHECK(Read(less).nodes[0].effects[0].when.empty() && !Read(less).nodes[0].effects[0].hidden);
    // A drive by a number: unplaced, the value comes to what it was at the default.
    MomentRef driven = Done(m, L"{\"do\":\"motionAdd\",\"id\":\"layer-1\",\"motion\":{\"kind\":\"drive\",\"property\":\"glow-1.strength\",\"by\":\"$" + amount + LR"(","from":0,"to":2}})");
    driven = Done(driven, L"{\"do\":\"settingUnplace\",\"id\":\"" + amount + LR"(","on":"layer-1","name":"glow-1.strength"})");
    d = Read(driven);
    CHECK(d.nodes[0].motions.empty() && d.nodes[0].effects[0].params.size() == 3 && *[&] {
        for (const auto &[k, v] : d.nodes[0].effects[0].params)
            if (k == L"strength") return &v;
        static const std::wstring none;
        return &none;
    }() == L"1");
}

// The theme built has the settings the panel lists as used, as they are listed: their order, groups, words and
// conditions; one nothing takes, and a group left empty, are not in it.
TEST(SceneBuiltHasTheExposedProperties) {
    const sg::OwnSize own = [](const sg::Placed &) { return sg::Size{640, 360}; };
    MomentRef m = Done(Start(), LR"({"do":"effectAdd","id":"layer-1","type":"glow"})");
    const std::wstring petals = Made(&m, LR"({"do":"setting","kind":"toggle","label":"Petals","default":"on"})");
    const std::wstring amount = Made(&m, LR"({"do":"setting","kind":"number","label":"Amount","min":0,"max":1,"default":0.5})");
    const std::wstring lone = Made(&m, LR"({"do":"setting","kind":"color","label":"Nothing","default":"#000000"})");
    const std::wstring under = Made(&m, LR"({"do":"setting","kind":"toggle","label":"Under","default":"off"})");
    m = Done(m, LR"({"do":"settingGroup","label":"","to":"Weather","words":{"en":"Weather"}})");
    m = Done(m, LR"({"do":"settingGroup","label":"","to":"Empty"})");
    m = Done(m, L"{\"do\":\"settingMove\",\"id\":\"" + petals + LR"(","group":"Weather","at":-1})");
    m = Done(m, L"{\"do\":\"settingMove\",\"id\":\"" + amount + LR"(","group":"Weather","at":-1})");
    m = Done(m, L"{\"do\":\"setting\",\"id\":\"" + amount + LR"(","words":{"en":"Amount"},"when":"$)" + petals + L"\"}");
    // Shown under a setting nothing takes: that one is in the theme too, as it shows and hides this one.
    m = Done(m, L"{\"do\":\"setting\",\"id\":\"" + petals + L"\",\"when\":\"$" + under + L"\"}");
    m = Done(m, L"{\"do\":\"settingPlace\",\"id\":\"" + amount + LR"(","on":"glow-1","name":"threshold"})");

    // The panel's list: which are used.
    const json::Value page = Page(m);
    std::wstring listed;
    for (const json::Value &s : page[L"settings"].Items())
        if (s[L"used"].Bool()) listed += (listed.empty() ? L"" : L" ") + s[L"id"].Str() + (s[L"group"].Str().empty() ? L"" : L"@" + s[L"group"].Str());
    CHECK(listed == under + L" " + petals + L"@Weather " + amount + L"@Weather");
    // The theme's.
    const sg::Document built = [&] {
        sg::Document d;
        CHECK(sg::Parse(edit::Built(*m, own).document, sg::Mode::Package, &d, nullptr));
        return d;
    }();
    CHECK(Ids(built) == listed && !built.FindSetting(lone));
    const sg::Document project = Read(m);
    for (const sg::Setting &s : built.settings) {
        const sg::Setting *p = project.FindSetting(s.base.id);
        CHECK(p && p->when == s.when && p->base.label == s.base.label && sg::LabelIn(s, L"en") == sg::LabelIn(*p, L"en") &&
              sg::GroupIn(s, L"en") == sg::GroupIn(*p, L"en") && p->base.fallback == s.base.fallback);
    }
    CHECK(sg::Write(built).find("Empty") == std::string::npos && sg::Write(built).find("Nothing") == std::string::npos);
    // Nothing left to drop: the scene as it is.
    const MomentRef tidy = Done(m, L"{\"do\":\"settingRemove\",\"id\":\"" + lone + L"\"}");
    const MomentRef bare = Done(tidy, LR"({"do":"settingGroupRemove","label":"Empty"})");
    CHECK(edit::Built(*bare, own) == bare->scene);
}
