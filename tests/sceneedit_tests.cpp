// The edits to a project's scene (app/src/sceneedit.h): what each does, what each refuses, and that
// whatever is done in whatever order leaves a scene the importer reads.
#include "check.h"

#include <array>
#include <cmath>
#include <functional>
#include <random>
#include <set>

#include "animelogon/i18n.h"
#include "animelogon/paint.h"
#include "animelogon/scenegraph.h"
#include "animelogon/scenestage.h"
#include "animelogon/text.h"
#include "json.h"
#include "project_box.h"
#include "sceneedit.h"

using namespace animelogon;
using app::sceneedit::Moment;
using app::sceneedit::MomentRef;
namespace edit = app::sceneedit;
namespace project = app::project;
namespace sd = animelogon::scenedraft;
namespace sg = animelogon::scenegraph;

namespace {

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

edit::Result Do(const Moment &m, const std::wstring &text) {
    json::Value v;
    CHECK(json::Parse(text, &v));
    static int made = 1000;
    return edit::Apply(m, v, {[](const scenedraft::Pixels &) { return Pixels(++made); }, nullptr, {}});
}
MomentRef Done(const MomentRef &m, const std::wstring &text) {
    const edit::Result r = Do(*m, text);
    if (!r) std::printf("  refused: %ls: %ls\n", text.c_str(), r.why.c_str());
    CHECK(r);
    return r ? r.moment : m;
}
bool Refused(const MomentRef &m, const std::wstring &text) {
    const edit::Result r = Do(*m, text);
    return !r && !r.why.empty() && r.why.find(L"project.") == std::wstring::npos;
}
std::wstring Order(const std::vector<sg::Node> &nodes) {
    std::wstring s;
    for (const sg::Node &n : nodes) {
        s += (s.empty() ? L"" : L" ") + n.id;
        if (n.kind == sg::NodeKind::Group) s += L"(" + Order(n.children) + L")";
    }
    return s;
}
std::wstring Order(const MomentRef &m) { return Order(Read(m).nodes); }

// Every picture and mask has pixels, every one is used, and nothing else has any.
bool Whole(const Moment &m) {
    sg::Document d;
    if (!sg::Parse(m.scene.document, sg::Mode::Package, &d, nullptr) || sg::Write(d) != m.scene.document) return false;
    std::set<std::wstring> used, there;
    const std::function<void(const sg::Node &)> walk = [&](const sg::Node &n) {
        for (const wchar_t *name : {L"source", L"mask", L"emit-mask"})
            if (const std::wstring *v = n.Find(name))
                for (size_t i = 0; i < v->size();) {
                    // Particles may wear several pictures, apart by spaces.
                    const size_t end = std::min(v->find(L' ', i), v->size());
                    used.insert(v->substr(i, end - i));
                    i = end + 1;
                }
        for (const sg::Effect &e : n.effects)
            if (!e.mask.empty()) used.insert(e.mask);
        for (const sg::Node &c : n.children) walk(c);
    };
    for (const sg::Node &n : d.nodes) walk(n);
    for (const sg::Asset &a : d.assets) there.insert(a.id);
    std::set<std::wstring> pixels;
    for (const auto &[id, name] : m.scene.pixels) pixels.insert(id);
    return used == there && there == pixels;
}

}  // namespace

TEST(SceneEditFromAPicture) {
    const MomentRef m = Start();
    const sg::Document d = Read(m);
    CHECK(d.name == L"Sea" && d.width == 1920 && d.height == 1080);
    CHECK(d.nodes.size() == 1 && d.nodes[0].id == L"layer-1" && *d.nodes[0].Find(L"full") == L"true" && *d.nodes[0].Find(L"source") == L"image-1");
    CHECK(m->scene.pixels == (std::map<std::wstring, std::wstring>{{L"image-1", Pixels(1)}}));
    // A stage of the picture's own shape, however it lies, and of any size the format takes.
    const sg::Document tall = Read(edit::FromPicture(L"", Pixels(1), 1000, 3000).moment), strip = Read(edit::FromPicture(L"x", Pixels(1), 7680, 1).moment);
    CHECK(tall.width == 1080 && tall.height == 3240 && !tall.name.empty());
    CHECK(strip.width == 16384 && strip.height == 16);
}

TEST(SceneEditLayers) {
    MomentRef m = Start();
    m = Done(m, LR"({"do":"add","kind":"fill","color":"#102030","at":0})");
    m = Done(m, LR"({"do":"add","kind":"particles","preset":"petals"})");
    m = Done(m, LR"({"do":"add","kind":"group"})");
    CHECK(Order(m) == L"fill-1 layer-1 particles-1 group-1()");
    m = Done(m, LR"({"do":"move","ids":["particles-1"],"parent":"group-1"})");
    CHECK(Order(m) == L"fill-1 layer-1 group-1(particles-1)");
    // Over what is under the place asked for, wherever they come from, in the order they are drawn in.
    m = Done(m, LR"({"do":"move","ids":["particles-1","fill-1"],"at":2})");
    CHECK(Order(m) == L"layer-1 fill-1 particles-1 group-1()");
    m = Done(m, LR"({"do":"move","ids":["fill-1","layer-1"],"at":3})");
    CHECK(Order(m) == L"particles-1 layer-1 fill-1 group-1()");
    CHECK(Refused(m, LR"({"do":"move","ids":["group-1"],"parent":"group-1"})"));
    CHECK(Refused(m, LR"({"do":"move","ids":["fill-1"],"parent":"layer-1"})"));
    m = Done(m, LR"({"do":"set","id":"fill-1","values":{"opacity":0.25,"blend":"screen","x":12.50001}})");
    const sg::Document d = Read(m);
    CHECK(*d.nodes[2].Find(L"opacity") == L"0.25" && *d.nodes[2].Find(L"blend") == L"screen" && *d.nodes[2].Find(L"x") == L"12.5");
    m = Done(m, LR"({"do":"set","id":"fill-1","values":{"opacity":null}})");
    CHECK(!Read(m).nodes[2].Find(L"opacity"));
    CHECK(Refused(m, LR"({"do":"set","id":"fill-1","values":{"opacity":2}})") && Refused(m, LR"({"do":"set","id":"fill-1","values":{"id":"me"}})"));
    CHECK(Refused(m, LR"({"do":"set","id":"nobody","values":{"opacity":1}})") && Refused(m, LR"({"do":"dance"})") && Refused(m, L"{}"));
    // Names are the person's, in any language; the ids stay.
    m = Done(m, L"{\"do\":\"rename\",\"id\":\"layer-1\",\"name\":\" 头发 \"}");
    CHECK(m->names.at(L"layer-1") == L"头发" && Order(m) == L"particles-1 layer-1 fill-1 group-1()");
    m = Done(m, LR"({"do":"rename","name":"Harbour"})");
    CHECK(Read(m).name == L"Harbour" && Refused(m, LR"({"do":"rename","name":" "})"));
    m = Done(m, LR"({"do":"remove","ids":["particles-1","fill-1","group-1"]})");
    CHECK(Order(m) == L"layer-1" && Refused(m, LR"({"do":"remove","ids":["layer-1"]})") && Refused(m, LR"({"do":"remove","ids":["fill-1"]})"));
}

TEST(SceneEditGroups) {
    MomentRef m = Start();
    m = Done(m, LR"({"do":"add","kind":"particles","preset":"snow"})");
    m = Done(m, LR"({"do":"add","kind":"fill","color":"#FFFFFF"})");
    m = Done(m, LR"({"do":"set","id":"fill-1","values":{"width":200,"height":100,"x":40,"y":50}})");
    m = Done(m, LR"({"do":"duplicate","id":"fill-1"})");
    CHECK(Order(m) == L"layer-1 particles-1 fill-1 fill-2");
    // What fills the stage with what does; what has a size of its own with what has.
    CHECK(Refused(m, LR"({"do":"group","ids":["layer-1","fill-1"]})"));
    m = Done(m, LR"({"do":"group","ids":["particles-1","layer-1"]})");
    m = Done(m, LR"({"do":"group","ids":["fill-2","fill-1"]})");
    CHECK(Order(m) == L"group-1(layer-1 particles-1) group-2(fill-1 fill-2)");
    // A group put somewhere leaves its layers where they are seen.
    m = Done(m, LR"({"do":"set","id":"group-2","values":{"x":10,"depth":0.5}})");
    const MomentRef apart = Done(m, LR"({"do":"ungroup","id":"group-2"})");
    const sg::Document d = Read(apart);
    CHECK(Order(apart) == L"group-1(layer-1 particles-1) fill-1 fill-2" && *d.nodes[1].Find(L"x") == L"50" && *d.nodes[1].Find(L"y") == L"50");
    CHECK(*d.nodes[1].Find(L"depth") == L"0.5");
    CHECK(Refused(Done(m, LR"({"do":"set","id":"group-2","values":{"rotation":10}})"), LR"({"do":"ungroup","id":"group-2"})"));
    CHECK(Refused(Done(m, LR"({"do":"effectAdd","id":"group-2","type":"glow"})"), LR"({"do":"ungroup","id":"group-2"})"));
}

TEST(SceneEditEffectsMotionsAndMasks) {
    MomentRef m = Start();
    m = Done(m, LR"({"do":"effectAdd","id":"layer-1","type":"bend","values":{"strength":0.2}})");
    m = Done(m, LR"({"do":"effectAdd","id":"layer-1","type":"glow"})");
    m = Done(m, LR"({"do":"effectAdd","id":"layer-1","type":"bend","at":1})");
    auto effects = [&] {
        std::wstring s;
        const sg::Document d = Read(m);
        for (const sg::Effect &e : d.nodes[0].effects) s += e.id + L" ";
        return s;
    };
    CHECK(effects() == L"bend-1 bend-2 glow-1 ");
    m = Done(m, LR"({"do":"effectMove","effect":"glow-1","at":0})");
    CHECK(effects() == L"glow-1 bend-1 bend-2 ");
    m = Done(m, LR"({"do":"effectSet","effect":"bend-1","values":{"root":"bottom","strength":null}})");
    CHECK(Read(m).nodes[0].effects[1].params == (sg::Attributes{{L"root", L"bottom"}}));
    CHECK(Refused(m, LR"({"do":"effectSet","effect":"bend-1","values":{"radius":1}})") && Refused(m, LR"({"do":"effectSet","effect":"bend-1","values":{"type":"glow"}})"));
    CHECK(Refused(m, LR"({"do":"effectAdd","id":"layer-1","type":"sparkle"})"));
    // A horizon is a line, and may be out of the layer. What lays out the ripples is not moved, but can be a setting.
    // How much of one shows is set, moved and set by whoever uses the theme as its own values are.
    const MomentRef part = Done(m, LR"({"do":"effectSet","effect":"glow-1","values":{"mix":0.4}})");
    CHECK(Refused(m, LR"({"do":"effectSet","effect":"glow-1","values":{"mix":1.2}})"));
    const auto glow = [](const MomentRef &moment) {
        const sg::Document d = Read(moment);
        for (const sg::Effect &e : d.nodes[0].effects) if (e.id == L"glow-1") return e.params;
        return sg::Attributes{};
    };
    CHECK(glow(part) == (sg::Attributes{{L"mix", L"0.4"}}));
    const MomentRef bound = Done(part, LR"({"do":"setting","kind":"number","label":"Glow","min":0,"max":1,"step":0.1,"default":0.4,"on":"glow-1","name":"mix"})");
    CHECK(Read(bound).settings.size() == 1 && glow(bound) == (sg::Attributes{{L"mix", L"$" + Read(bound).settings[0].base.id}}));
    const MomentRef moved = Done(part, LR"({"do":"motionAdd","id":"layer-1","motion":{"kind":"wave","property":"glow-1.mix","amplitude":0.2,"period":3}})");
    CHECK(Read(moved).nodes[0].motions.size() == Read(part).nodes[0].motions.size() + 1);
    const MomentRef water = Done(m, LR"({"do":"effectAdd","id":"layer-1","type":"water","values":{"horizon":"0.58 0.6"}})");
    CHECK(Read(Done(water, LR"({"do":"effectSet","effect":"water-1","values":{"horizon":"-0.2 1.4"}})")).nodes[0].effects.back().params == (sg::Attributes{{L"horizon", L"-0.2 1.4"}}));
    CHECK(Refused(water, LR"({"do":"effectSet","effect":"water-1","values":{"horizon":"0.5 2.5"}})"));
    CHECK(Done(water, LR"({"do":"motionAdd","id":"layer-1","motion":{"kind":"wave","property":"water-1.glints","amplitude":0.1,"period":4}})"));
    CHECK(Refused(water, LR"({"do":"motionAdd","id":"layer-1","motion":{"kind":"wave","property":"water-1.speed","amplitude":0.1,"period":4}})"));

    m = Done(m, LR"({"do":"motionAdd","id":"layer-1","motion":{"kind":"wave","property":"bend-1.strength","amplitude":0.1,"period":4}})");
    m = Done(m, LR"({"do":"motionAdd","id":"layer-1","motion":{"kind":"keys","property":"opacity","duration":2,"keys":[{"at":0,"value":0},{"at":2,"value":1,"ease":"smooth"}]}})");
    m = Done(m, LR"({"do":"motionAdd","motion":{"kind":"drive","property":"scale","by":"wake","from":1,"to":1.1}})");
    CHECK(Read(m).nodes[0].motions.size() == 2 && Read(m).nodes[0].motions[1].keys.size() == 2 && Read(m).camera.size() == 1);
    CHECK(Refused(m, LR"({"do":"motionAdd","id":"layer-1","motion":{"kind":"drive","property":"opacity","by":"wake","from":1,"to":0}})"));
    CHECK(Refused(m, LR"({"do":"motionSet","id":"layer-1","at":2,"motion":{"kind":"wave","property":"x","amplitude":1,"period":4}})"));
    m = Done(m, LR"({"do":"motionSet","id":"layer-1","at":1,"motion":{"kind":"wander","property":"x","amplitude":9,"period":4}})");
    CHECK(Read(m).nodes[0].motions[1].kind == sg::MotionKind::Wander);
    m = Done(m, LR"({"do":"motionRemove","at":0})");
    CHECK(Read(m).camera.empty() && m->scene.document.find("camera") == std::string::npos);

    // A copy has effects of its own, and its motions move those; its pictures are the same.
    m = Done(m, LR"({"do":"maskAdd","id":"bend-1","width":8,"height":8,"fill":0})");
    CHECK(Read(m).nodes[0].effects[1].mask == L"mask-1" && m->scene.pixels.size() == 2);
    const MomentRef two = Done(m, LR"({"do":"duplicate","id":"layer-1"})");
    const sg::Node copy = Read(two).nodes[1];
    CHECK(copy.id == L"layer-2" && copy.effects[1].id == L"bend-3" && copy.motions[0].property == L"bend-3.strength" && copy.effects[1].mask == L"mask-1");
    CHECK(two->scene.pixels == m->scene.pixels);
    // A mask goes with the last it was over, a picture with the last layer that showed it, and an effect
    // takes what moved it.
    const MomentRef one = Done(two, LR"({"do":"effectRemove","effect":"bend-1"})");
    CHECK(one->scene.pixels.size() == 2 && Read(one).nodes[0].motions.size() == 1);
    CHECK(Done(one, LR"({"do":"effectRemove","effect":"bend-3"})")->scene.pixels.size() == 1);
    CHECK(Done(two, LR"({"do":"assetRemove","asset":"mask-1"})")->scene.pixels.size() == 1);
    CHECK(Refused(two, LR"({"do":"assetRemove","asset":"image-1"})"));  // no layer would stay
    const MomentRef filled = Done(two, LR"({"do":"maskFill","asset":"mask-1","width":8,"height":8,"fill":9})");
    CHECK(filled->scene.document == two->scene.document && filled->scene.pixels != two->scene.pixels);
    CHECK(Refused(two, LR"({"do":"maskFill","asset":"image-1","width":8,"height":8})"));
    const edit::Result more = edit::AddPicture(*two, Pixels(7), {});
    CHECK(more && more.made == std::vector<std::wstring>{L"layer-3"} && more.moment->scene.pixels.at(L"image-2") == Pixels(7) && Whole(*more.moment));
}

TEST(SceneEditSaysWhichLimitIsReached) {
    auto until = [](MomentRef m, const std::wstring &text, size_t most) {
        size_t n = 0;
        std::wstring why;
        for (; n <= most; ++n) {
            const edit::Result r = Do(*m, text);
            if (!r) {
                why = r.why;
                break;
            }
            m = r.moment;
        }
        CHECK(n == most && why.find(std::to_wstring(0)) != 0 && !why.empty());
        return why;
    };
    std::set<std::wstring> reasons;
    reasons.insert(until(Start(), LR"({"do":"add","kind":"fill"})", sg::kMaxNodes - 1));
    reasons.insert(until(Start(), LR"({"do":"add","kind":"particles","preset":"rain"})", sg::kMaxEmitters));
    reasons.insert(until(Start(), LR"({"do":"effectAdd","id":"layer-1","type":"blur"})", sg::kMaxEffectsPerNode));
    reasons.insert(until(Start(), LR"({"do":"motionAdd","id":"layer-1","motion":{"kind":"wave","property":"x","amplitude":1,"period":1}})", sg::kMaxMotionsPerNode));
    MomentRef deep = Start();
    for (size_t i = 0; i < sg::kMaxNesting; ++i) deep = Done(deep, LR"({"do":"add","kind":"group","parent":")" + (i ? L"group-" + std::to_wstring(i) : L"") + LR"("})");
    const edit::Result deeper = Do(*deep, LR"({"do":"add","kind":"group","parent":"group-4"})");
    CHECK(!deeper && deeper.why.find(L"4") != std::wstring::npos);
    reasons.insert(deeper.why);
    // Each its own reason.
    CHECK(reasons.size() == 5);
}

TEST(SceneEditWritesWhatThePageNeeds) {
    MomentRef m = Start();
    m = Done(m, LR"({"do":"effectAdd","id":"layer-1","type":"bend","values":{"strength":0.2}})");
    m = Done(m, LR"({"do":"maskAdd","id":"bend-1","width":8,"height":4})");
    m = Done(m, LR"({"do":"motionAdd","id":"layer-1","motion":{"kind":"keys","property":"opacity","duration":2,"keys":[{"at":0,"value":0},{"at":2,"value":1}]}})");
    m = Done(m, LR"({"do":"add","kind":"particles","preset":"petals"})");
    m = Done(m, LR"({"do":"rename","id":"particles-1","name":"Petals"})");
    json::Writer w;
    w.BeginObject();
    edit::Write(w, *m, [](const std::wstring &, int *width, int *height) { return *width = 8, *height = 4, true; });
    w.EndObject();
    if (const char *print = std::getenv("ANIMELOGON_PRINT"); print && *print) std::printf("%s\n", ToUtf8(w.text()).c_str());
    json::Value v;
    CHECK(json::Parse(w.text(), &v));
    const json::Value &layers = v[L"layers"];
    CHECK(layers.size() == 2 && layers[0][L"id"].Str() == L"layer-1" && layers[0][L"kind"].Str() == L"layer" && layers[1][L"name"].Str() == L"Petals");
    CHECK(!layers[0][L"named"].Bool() && layers[1][L"named"].Bool() && layers[0][L"attributes"][L"full"].Str() == L"true");
    CHECK(layers[0][L"effects"][0][L"params"][L"strength"].Str() == L"0.2" && layers[0][L"effects"][0][L"mask"].Str() == L"mask-1");
    CHECK(layers[0][L"motions"][0][L"keys"][1][L"value"].Str() == L"1" && v[L"assets"].size() == 2 && v[L"assets"][1][L"height"].Num() == 4);

    json::Writer c;
    c.BeginObject();
    edit::WriteCatalog(c);
    c.EndObject();
    CHECK(json::Parse(c.text(), &v));
    CHECK(v[L"effects"].size() == sg::EffectTypes().size() && v[L"presets"][L"petals"][L"sway"].Str() == L"45");
    const json::Value &strength = v[L"effects"][0][L"params"][0];
    CHECK(v[L"effects"][0][L"type"].Str() == L"bend" && v[L"effects"][0][L"moves"].Bool() && strength[L"name"].Str() == L"strength");
    CHECK(strength[L"type"].Str() == L"number" && strength[L"min"].Num() == 0 && strength[L"max"].Num() == 1 && strength[L"step"].Num() == 0.01);
    CHECK(strength[L"default"].Str() == L"0.5" && strength[L"moves"].Bool() && v[L"effects"][0][L"params"][2][L"words"].size() == 4);
    // How much of it shows, last in every effect's.
    for (size_t i = 0; i < v[L"effects"].size(); ++i) {
        const json::Value &params = v[L"effects"][i][L"params"];
        const json::Value &mix = params[params.size() - 1];
        CHECK(mix[L"name"].Str() == L"mix" && mix[L"min"].Num() == 0 && mix[L"max"].Num() == 1 && mix[L"step"].Num() == 0.01 && mix[L"default"].Str() == L"1" && mix[L"moves"].Bool());
    }
    // Every attribute says what it is, and every default is one it takes.
    size_t n = 0;
    for (const sg::AttributeInfo &a : sg::AttributeTable()) {
        ++n;
        CHECK(!a.type.empty() && (a.type == L"enum") == !a.words.empty());
        double d = 0;
        if ((a.type == L"number" || a.type == L"integer") && !a.fallback.empty()) CHECK((d = wcstod(a.fallback.c_str(), nullptr)) >= a.low && d <= a.high);
        if (a.type == L"enum" && !a.fallback.empty()) CHECK(std::find(a.words.begin(), a.words.end(), a.fallback) != a.words.end());
    }
    CHECK(n > 80);
}

// What whoever uses the theme sets: made and taken by a property in one edit, its id its own for good.
TEST(SceneEditSettings) {
    MomentRef m = Start();
    m = Done(m, LR"({"do":"effectAdd","id":"layer-1","type":"bend","values":{"strength":0.2}})");
    const std::wstring wind = LR"({"do":"setting","kind":"number","label":"Wind","min":0,"max":0.8,"step":0.1,"default":0.4,"on":"bend-1","name":"strength"})";
    edit::Result made = Do(*m, wind);
    CHECK(made && made.made.size() == 1);
    const std::wstring id = made.made[0];
    const MomentRef with = made.moment;
    sg::Document d = Read(with);
    CHECK(d.settings.size() == 1 && d.settings[0].base.label == L"Wind" && d.settings[0].base.max == 0.8 && d.settings[0].base.fallback == L"0.4");
    CHECK(d.nodes[0].effects[0].params == (sg::Attributes{{L"strength", L"$" + id}}));
    json::Writer w;
    w.BeginObject();
    edit::Write(w, *with, [](const std::wstring &, int *, int *) { return false; });
    w.EndObject();
    json::Value v;
    CHECK(json::Parse(w.text(), &v) && v[L"settings"].size() == 1 && v[L"settings"][0][L"id"].Str() == id && v[L"settings"][0][L"kind"].Str() == L"number" && v[L"settings"][0][L"max"].Num() == 0.8);

    // Another name and range: the same setting, which the property still takes.
    const std::wstring by = L"\"id\":\"" + id + L"\"";
    d = Read(Done(with, L"{\"do\":\"setting\"," + by + LR"(,"kind":"number","label":"Strength","min":0.1,"max":1,"step":0.1,"default":0.5})"));
    CHECK(d.settings.size() == 1 && d.settings[0].base.id == id && d.settings[0].base.label == L"Strength" && d.nodes[0].effects[0].params[0].second == L"$" + id);
    // Taken away: its default where it was. One made after it is another.
    m = Done(with, L"{\"do\":\"settingRemove\"," + by + L"}");
    d = Read(m);
    CHECK(d.settings.empty() && d.nodes[0].effects[0].params == (sg::Attributes{{L"strength", L"0.4"}}));
    made = Do(*m, wind);
    CHECK(made && made.made[0] != id);
    // One that drives a motion leaves what the motion came to.
    m = Done(with, LR"({"do":"motionAdd","id":"layer-1","motion":{"kind":"drive","property":"opacity","by":"$)" + id + LR"(","from":0.5,"to":1}})");
    d = Read(Done(m, L"{\"do\":\"settingRemove\"," + by + L"}"));
    CHECK(d.nodes[0].motions.empty() && *d.nodes[0].Find(L"opacity") == L"0.75");
    // Without a property that takes it, it stays in the project, to be used again; the theme built leaves it out.
    const MomentRef unused = Done(with, LR"({"do":"effectRemove","effect":"bend-1"})");
    sg::Document built;
    CHECK(Read(unused).settings.size() == 1 && sg::Parse(edit::Built(*unused, [](const sg::Placed &) { return sg::Size{640, 360}; }).document, sg::Mode::Package, &built, nullptr) && built.settings.empty());

    // A colour.
    m = Done(Start(), LR"({"do":"add","kind":"fill","color":"#102030"})");
    d = Read(Done(m, LR"({"do":"setting","kind":"color","label":"Sky","default":"#405060","on":"fill-1","name":"color"})"));
    CHECK(d.settings.size() == 1 && d.settings[0].base.kind == skin::SettingKind::Color && d.settings[0].base.fallback == L"#405060");

    // Refused, with a reason that says which.
    std::set<std::wstring> reasons;
    for (const wchar_t *bad : {
             LR"("kind":"number","label":"a","min":0,"max":1,"default":2,"on":"fill-1","name":"opacity")",
             LR"("kind":"number","label":"a","min":1,"max":1,"default":1,"on":"fill-1","name":"opacity")",
             LR"("kind":"color","label":"a","default":"#405060","on":"fill-1","name":"opacity")",
             LR"("kind":"number","label":" ","min":0,"max":1,"default":1,"on":"fill-1","name":"opacity")"}) {
        const edit::Result r = Do(*m, std::wstring(L"{\"do\":\"setting\",") + bad + L"}");
        CHECK(!r && !r.why.empty() && r.why.find(L"project.") == std::wstring::npos);
        reasons.insert(r.why);
    }
    CHECK(reasons.size() == 4);
    CHECK(Refused(m, LR"({"do":"setting","kind":"number","label":"a","min":0,"max":9,"default":1,"on":"fill-1","name":"opacity"})"));
    CHECK(Refused(m, LR"({"do":"setting","kind":"number","label":"a","min":0,"max":1,"default":1,"on":"fill-1","name":"id"})"));
    CHECK(Refused(m, LR"({"do":"setting","id":"nobody","kind":"number","label":"a","min":0,"max":1,"default":1})") && Refused(m, LR"({"do":"settingRemove","id":"nobody"})"));
}

// An effect is known by what it was added as, and by the name it is given.
TEST(SceneEditNamesEffects) {
    MomentRef m = Done(Start(), LR"({"do":"effectAdd","id":"layer-1","type":"wave","as":"water"})");
    m = Done(m, LR"({"do":"rename","id":"water-1","name":"Sea"})");
    CHECK(Read(m).nodes[0].effects[0].id == L"water-1" && m->names.at(L"water-1") == L"Sea");
    const MomentRef two = Done(m, LR"({"do":"duplicate","id":"layer-1"})");
    CHECK(Read(two).nodes[1].effects[0].id == L"water-2" && two->names.at(L"water-2") == L"Sea");
    CHECK(Done(m, LR"({"do":"effectRemove","effect":"water-1"})")->names.empty() && Done(m, LR"({"do":"rename","id":"water-1","name":""})")->names.empty());
    CHECK(Refused(m, LR"({"do":"effectAdd","id":"layer-1","type":"wave","as":"a b"})"));
}

// The ready-made areas: soft, of the size asked for, and known until they are painted over.
TEST(SceneEditAreas) {
    const auto at = [](const wchar_t *area, double u, double v) {
        const scenedraft::Pixels p = edit::AreaOf(area, 200, 100);
        CHECK(scenedraft::Valid(p) && p.format == scenedraft::Format::Mask);
        return (int)p.bytes[(size_t)(v * 99) * 200 + (size_t)(u * 199)];
    };
    CHECK(at(L"whole", 0, 0) == 255 && at(L"lower", .5, .9) == 255 && at(L"lower", .5, .1) == 0 && at(L"upper", .5, .1) == 255 && at(L"upper", .5, .9) == 0);
    CHECK(at(L"left", .1, .5) == 255 && at(L"left", .9, .5) == 0 && at(L"right", .9, .5) == 255 && at(L"middle", .5, .5) == 255 && at(L"middle", 0, 0) == 0);
    // Nothing beyond its edge, which is soft, wherever that is.
    CHECK(at(L"lower", .5, .49) == 0 && std::abs(at(L"lower", .5, .6) - 128) < 12 && std::abs(at(L"right", .6, .5) - 128) < 12 && std::abs(at(L"left", .4, .5) - 128) < 12);
    const scenedraft::Pixels low = edit::AreaOf(L"lower", 10, 100, 70);
    CHECK(low.bytes[69 * 10] == 0 && std::abs(low.bytes[80 * 10] - 128) < 12 && low.bytes[91 * 10] == 255);
    CHECK(!scenedraft::Valid(edit::AreaOf(L"cloud", 200, 100)) && !scenedraft::Valid(edit::AreaOf(L"whole", 0, 100)));

    const auto area = [](const MomentRef &m) {
        json::Writer w;
        w.BeginObject();
        edit::Write(w, *m, [](const std::wstring &, int *, int *) { return false; });
        w.EndObject();
        json::Value v;
        CHECK(json::Parse(w.text(), &v));
        const json::Value &assets = v[L"assets"];
        return assets.size() == 2 ? assets[1][L"area"].Str() : std::wstring(L"?");
    };
    MomentRef m = Done(Start(), LR"({"do":"effectAdd","id":"layer-1","type":"wave"})");
    m = Done(m, LR"({"do":"maskAdd","id":"wave-1","width":64,"height":36,"area":"lower"})");
    CHECK(area(m) == L"lower");
    // Another shape in the place of the first, which goes.
    m = Done(m, LR"({"do":"maskAdd","id":"wave-1","width":64,"height":36,"area":"left"})");
    m = Done(m, LR"({"do":"maskAdd","id":"wave-1","width":64,"height":36,"area":"left","edge":30})");
    CHECK(area(m) == L"left" && Read(m).assets[1].files[0].find(L"masks/left-30-") == 0 && Whole(*m) && area(edit::Replace(*m, Read(m).nodes[0].effects[0].mask, Pixels(77)).moment).empty());
    CHECK(Refused(m, LR"({"do":"maskAdd","id":"wave-1","width":64,"height":36,"area":"cloud"})"));
}

namespace {
// The pixels of an area, and their names, as the page's project has them.
std::wstring AreaName(const projectbox::Page &page, const edit::AreaId &id, std::wstring *mask = nullptr) {
    return edit::AreaPixels(*page.projects.now().animation, id, mask);
}
bool Stroke(projectbox::Page &page, const edit::AreaId &id, int gesture, double x, double y, bool erase = false) {
    std::wstring mask;
    page.projects.Gesture(gesture);
    const auto pixels = page.projects.BeginStroke(page.library, id, 320, 180, erase, &mask, &page.why);
    if (!pixels || mask.empty() != id.chosen) return false;
    paint::Brush brush;
    brush.radius = 12;
    brush.erase = erase;
    const paint::Point way[] = {{x, y}, {x + 20, y + 6}};
    {
        paint::Stroke s(pixels.get(), brush);
        s.Add(way, 2);
        s.End();
    }
    return page.projects.EndStroke() && page.projects.Save();
}
}  // namespace

TEST(AreasArePaintedWhereThereWasNone) {
    const projectbox::Box box;
    projectbox::Page page;
    CHECK(page.New(box.file, L"Harbour") && page.Animate() && page.Edit(LR"({"do":"effectAdd","id":"layer-1","type":"wave"})"));
    const std::wstring effect = page.made.empty() ? L"" : page.made[0];
    const std::string start = page.Now();
    std::wstring mask;
    // Painting begins from nothing, erasing from all of it; both are one step with the mask they need.
    for (const bool erase : {false, true}) {
        CHECK(Stroke(page, {effect}, erase ? 2 : 1, 100, 100, erase));
        const sd::PixelsRef p = page.projects.folder()->Get(AreaName(page, {effect}, &mask));
        CHECK(p && p->width == 320 && (p->bytes[0] == 255) == erase && (p->bytes[100 * 320 + 105] == 0) == erase && !mask.empty());
        CHECK(page.Undo() && page.Now() == start && AreaName(page, {effect}).empty());
    }
    // A mask two have becomes the own one of what is painted.
    CHECK(Stroke(page, {effect}, 3, 100, 100) && page.Edit(LR"({"do":"set","id":"layer-1","values":{"mask":")" + mask + LR"("}})"));
    const std::wstring both = AreaName(page, {effect});
    CHECK(AreaName(page, {L"layer-1"}) == both && Stroke(page, {effect}, 4, 200, 60));
    CHECK(AreaName(page, {L"layer-1"}) == both && AreaName(page, {effect}) != both);
    // And with none at all an effect is everywhere again.
    CHECK(page.projects.SetArea(page.library, {effect}, nullptr, {}, &page.why) && AreaName(page, {effect}).empty() && AreaName(page, {L"layer-1"}) == both);
}

TEST(WhatIsChosenStaysUntilItIsCutOut) {
    const projectbox::Box box;
    projectbox::Page page;
    CHECK(page.New(box.file, L"Harbour") && page.Animate());
    const edit::AreaId id{L"layer-1", true};
    CHECK(Stroke(page, id, 1, 100, 100) && Stroke(page, id, 2, 200, 60));
    const std::wstring chosen = AreaName(page, id), dir = page.projects.folder()->dir();
    CHECK(!chosen.empty() && AreaName(page, {L"layer-1"}).empty());
    // Through a project closed and opened again.
    page.Close();
    CHECK(page.Open(dir) && AreaName(page, id) == chosen && page.projects.folder()->Get(chosen));
    const std::string before = page.Now();
    // Clicks go on from each other until the area is another.
    project::Clicks clicks;
    clicks.on = L"layer-1";
    clicks.chosen = true;
    clicks.clicks.push_back({.5, .5, true});
    sd::Pixels all{sd::Format::Mask, 320, 180, std::vector<uint8_t>(320 * 180, 255)};
    page.projects.Gesture(3);
    CHECK(page.projects.SetArea(page.library, id, &all, clicks, &page.why));
    // The same once more is no step, and forgets no click.
    page.projects.Gesture(5);
    CHECK(page.projects.SetArea(page.library, id, &all, {}, &page.why));
    CHECK(page.projects.now().animation->clicks.after == AreaName(page, id) && page.Edit(LR"({"do":"add","kind":"fill"})"));
    CHECK(page.projects.now().animation->clicks.clicks.size() == 1 && Stroke(page, id, 4, 60, 60, true));
    CHECK(page.projects.now().animation->clicks.on.empty() && page.Undo() && page.projects.now().animation->clicks.clicks.size() == 1);
    CHECK(page.Undo() && page.Undo() && page.Now() == before && page.projects.now().animation->clicks.on.empty());
    // Cut out: one step, with the picture behind filled, which brings the area back when it is undone.
    const std::wstring picture = page.projects.now().animation->scene.pixels.at(L"image-1");
    paint::CutOut out;
    CHECK(paint::Cut(*page.projects.folder()->Get(picture), *page.projects.folder()->Get(chosen), {}, &out));
    edit::CutPart cut{L"layer-1", page.projects.folder()->Put(out.layer), page.projects.folder()->Put(out.behind), out.area, 640, 360};
    const app::scenedrag::Canvas canvas{1920, 1080, {}, [](const sg::Placed &) { return sg::Size{640, 360}; }};
    for (int i = 1; i <= 2; ++i) {
        page.projects.Gesture(10 + i);
        CHECK(page.projects.CutOut(page.library, cut, canvas, &page.made, &page.why) && page.projects.Save() && page.made.size() == 1);
        const project::Animation &now = *page.projects.now().animation;
        const std::wstring layer = page.made.empty() ? L"" : page.made[0];
        // Not named by the person: called the foreground in the language the Editor is in, as it is read.
        const std::vector<edit::Top> tops = edit::Tops(now);
        const auto top = std::find_if(tops.begin(), tops.end(), [&](const edit::Top &t) { return t.id == layer; });
        CHECK(now.chosen.pixels.empty() && now.scene.pixels.at(L"image-1") == cut.behind && !now.names.count(layer) && top != tops.end() &&
              top->name == (i == 1 ? i18n::Tr("project.layer.cut") : i18n::Tr("project.layer.cut") + L" 2"));
    }
    CHECK(page.Undo() && page.Undo() && page.Now() == before && AreaName(page, id) == chosen);
}

// Five hundred strokes are five hundred steps; all taken back, every byte is as it was.
TEST(ManyStrokesAreTakenBack) {
    const projectbox::Box box;
    projectbox::Page page;
    CHECK(page.New(box.file, L"Harbour") && page.Animate());
    const edit::AreaId id{L"layer-1", true};
    CHECK(Stroke(page, id, 1, 100, 100));
    const std::string start = page.Now();
    const std::vector<uint8_t> first = page.projects.folder()->Get(AreaName(page, id))->bytes;
    int painted = 0;
    for (int i = 0; i < 500; ++i) painted += Stroke(page, id, i + 2, 10 + i * 37 % 290, 10 + i * 23 % 160, i % 3 == 2);
    CHECK(painted == 500);
    int steps = 0;
    while (page.Now() != start && page.projects.Undo(page.library)) ++steps;
    CHECK(steps > 450 && steps <= 500 && page.Now() == start && page.projects.folder()->Get(AreaName(page, id))->bytes == first);
}

TEST(SceneEditWear) {
    MomentRef m = Done(Start(), LR"({"do":"add","kind":"particles","preset":"petals"})");
    m = Done(m, LR"({"do":"add","kind":"particles","preset":"snow"})");
    // The same pixels have the same name.
    const auto wear = [&](const Moment &on, const wchar_t *id, int width, int height, const wchar_t *bytes) {
        json::Value v;
        CHECK(json::Parse(Format(LR"({"do":"wear","id":"%ls","width":%d,"height":%d,"bytes":"%ls"})", id, width, height, bytes), &v));
        return edit::Apply(on, v, {[](const scenedraft::Pixels &p) { return Pixels(100 + p.bytes[0]); }, nullptr, {}});
    };
    const edit::Result one = wear(*m, L"particles-1", 2, 1, L"AQIDBAUGBwg=");
    CHECK(one && *Read(one.moment).nodes[1].Find(L"source") == L"image-2");
    const edit::Result both = wear(*one.moment, L"particles-2", 2, 1, L"AQIDBAUGBwg=");
    CHECK(both && *Read(both.moment).nodes[2].Find(L"source") == L"image-2" && Read(both.moment).assets.size() == 2 && Whole(*both.moment));
    // Another picture on one: the other keeps its own.
    const edit::Result other = wear(*both.moment, L"particles-1", 1, 1, L"CQIDBA==");
    CHECK(other && Read(other.moment).assets.size() == 3 && Whole(*other.moment));
    // A picture of another length, too large a one, none, and what does not wear any.
    CHECK(!wear(*m, L"particles-1", 1, 1, L"AQIDBAUGBwg=") && !wear(*m, L"particles-1", 2, 2, L"AQIDBAUGBwg=") && !wear(*m, L"particles-1", 2, 1, L"AQIDBAUG"));
    CHECK(!wear(*m, L"particles-1", 257, 1, L"AQIDBAUGBwg=") && !wear(*m, L"particles-1", 2, 1, L"") && !wear(*m, L"particles-1", 2, 1, L"?") && !wear(*m, L"layer-1", 2, 1, L"AQIDBAUGBwg="));
}

// Particles wear one more picture each time, at most eight and none twice; one taken away leaves the others, or a soft
// dot. Their curves over their lives take the place of the -end values; where they are born is an area of their own.
TEST(SceneEditParticlesWearSeveralFollowCurvesAndAreBornOnAMask) {
    MomentRef m = Done(Start(), LR"({"do":"add","kind":"particles","preset":"petals"})");
    const auto wear = [&](const MomentRef &on, int n) {
        json::Value v;
        CHECK(json::Parse(Format(LR"({"do":"wear","id":"particles-1","width":1,"height":1,"bytes":"%ls","add":true})", n ? L"AQIDBA==" : L"CQIDBA=="), &v));
        return edit::Apply(*on, v, {[](const scenedraft::Pixels &p) { return Pixels(200 + p.bytes[0]); }, nullptr, {}});
    };
    const edit::Result one = wear(m, 0), two = one ? wear(one.moment, 1) : edit::Result{}, again = two ? wear(two.moment, 1) : edit::Result{};
    CHECK(two && *Read(two.moment).nodes[1].Find(L"source") == L"image-2 image-3" && Whole(*two.moment));
    CHECK(again && *Read(again.moment).nodes[1].Find(L"source") == L"image-2 image-3");
    MomentRef worn = two.moment;
    worn = Done(worn, LR"({"do":"assetRemove","asset":"image-2"})");
    CHECK(*Read(worn).nodes[1].Find(L"source") == L"image-3" && Whole(*worn));
    // Nine are too many.
    MomentRef many = m;
    // One pixel each, its blue 0 to 7.
    for (const wchar_t *bytes : {L"AAIDBA==", L"AQIDBA==", L"AgIDBA==", L"AwIDBA==", L"BAIDBA==", L"BQIDBA==", L"BgIDBA==", L"BwIDBA=="}) {
        json::Value v;
        CHECK(json::Parse(Format(LR"({"do":"wear","id":"particles-1","width":1,"height":1,"bytes":"%ls","add":true})", bytes), &v));
        const edit::Result r = edit::Apply(*many, v, {[](const scenedraft::Pixels &p) { return Pixels(300 + p.bytes[0]); }, nullptr, {}});
        CHECK(r);
        if (r) many = r.moment;
    }
    CHECK(Refused(many, LR"({"do":"wear","id":"particles-1","width":1,"height":1,"bytes":"CAIDBA==","add":true})"));

    // A curve, and the value at the end it takes the place of.
    m = Done(m, LR"({"do":"set","id":"particles-1","values":{"size-end":4}})");
    m = Done(m, LR"({"do":"lifeSet","id":"particles-1","property":"size","keys":[{"at":"0","value":"0.5"},{"at":"1","value":"2","ease":"auto"}]})");
    sg::Document d = Read(m);
    CHECK(d.nodes[1].lives.size() == 1 && d.nodes[1].lives[0].keys.size() == 2 && !d.nodes[1].Find(L"size-end"));
    CHECK(Refused(m, LR"({"do":"lifeSet","id":"particles-1","property":"size","keys":[{"at":"0.5","value":"1"},{"at":"0.2","value":"1"}]})"));
    CHECK(Refused(m, LR"({"do":"lifeSet","id":"particles-1","property":"speed","keys":[{"at":"0","value":"1"}]})"));
    m = Done(m, LR"({"do":"lifeSet","id":"particles-1","property":"color","keys":[{"at":"0","value":"#FFFFFF"},{"at":"1","value":"#FF8000"}]})");
    m = Done(m, LR"({"do":"lifeSet","id":"particles-1","property":"size","keys":[]})");
    d = Read(m);
    CHECK(d.nodes[1].lives.size() == 1 && d.nodes[1].lives[0].property == L"color");

    // Born on a mask of their own: made whole, painted, then the edge again.
    m = Done(m, LR"({"do":"maskAdd","id":"particles-1#emit","width":8,"height":4})");
    d = Read(m);
    CHECK(*d.nodes[1].Find(L"emit") == L"mask" && d.nodes[1].Find(L"emit-mask") && !d.nodes[1].Find(L"mask") && Whole(*m));
    std::wstring layer, picture;
    CHECK(edit::PictureUnder(*m, {L"particles-1#emit", false}, &layer, &picture) && layer == L"particles-1" && picture.empty());
    CHECK(!edit::AreaPixels(*m, {L"particles-1#emit", false}).empty() && edit::AreaPixels(*m, {L"particles-1", false}).empty());
    const edit::Result painted = edit::SetArea(*m, {L"particles-1#emit", false}, Pixels(77));
    CHECK(painted && edit::AreaPixels(*painted.moment, {L"particles-1#emit", false}) == Pixels(77));
    const edit::Result none = edit::SetArea(*painted.moment, {L"particles-1#emit", false}, L"");
    CHECK(none && !Read(none.moment).nodes[1].Find(L"emit") && !Read(none.moment).nodes[1].Find(L"emit-mask") && Whole(*none.moment));
    // What is not particles has no such area.
    CHECK(!edit::PictureUnder(*m, {L"layer-1#emit", false}, &layer, &picture));
    // A picture made small enough to wear.
    sd::Pixels large;
    large.format = sd::Format::Color;
    large.width = 1000;
    large.height = 500;
    large.bytes.assign(1000 * 500 * 4, 200);
    const sd::Pixels shrunk = edit::Worn(large);
    CHECK(shrunk.width == 256 && shrunk.height == 128 && shrunk.bytes.size() == 256 * 128 * 4 && shrunk.bytes[0] == 200);
}

namespace {

// Where everything is that is drawn, by its id, at rest and at a moment.
std::map<std::wstring, std::array<sg::Point, 4>> Drawn(const std::string &text, const sg::OwnSize &own, double time) {
    sg::Document d;
    CHECK(sg::Parse(text, sg::Mode::Package, &d, nullptr));
    sg::Inputs in;
    in.time = time;
    const sg::Frame f = time < 0 ? sg::AtRest(d) : sg::EvaluateAll(d, {}, in);
    std::map<std::wstring, std::array<sg::Point, 4>> out;
    for (const sg::Place &p : sg::Places(f, own, sg::StageOn(d, 1920, 1080, {})))
        if (!p.hidden && p.placed->node->kind != sg::NodeKind::Group) out[p.placed->node->id] = p.Corners();
    return out;
}
double Apart(const std::map<std::wstring, std::array<sg::Point, 4>> &a, const std::map<std::wstring, std::array<sg::Point, 4>> &b) {
    if (a.size() != b.size()) return 1e9;
    double most = 0;
    for (const auto &[id, corners] : a) {
        const auto it = b.find(id);
        if (it == b.end()) return 1e9;
        for (int i = 0; i < 4; ++i) most = std::max(most, std::hypot(corners[i].x - it->second[i].x, corners[i].y - it->second[i].y));
    }
    return most;
}

}  // namespace

// Placed by the screen instead of the stage, and back, a layer stays where it is on the canvas: its x and y are
// written again, in percent of the screen's height from its anchor's corner, and in stage points.
TEST(SceneLayerStaysWherePlacedByTheScreen) {
    const sg::OwnSize own = [](const sg::Placed &) { return sg::Size{640, 360}; };
    MomentRef m = Done(Start(), LR"({"do":"add","kind":"fill","color":"#FFFFFF"})");
    m = Done(m, LR"({"do":"set","id":"fill-1","values":{"x":1500,"y":200,"width":200,"height":100,"anchor":"top-right","rotation":10}})");
    const auto space = [&](const MomentRef &on, const wchar_t *to) {
        json::Value v;
        CHECK(json::Parse(Format(LR"({"do":"set","id":"fill-1","values":{"space":"%ls"}})", to), &v));
        const edit::Result r = edit::Apply(*on, v, {[](const scenedraft::Pixels &) { return Pixels(7); }, nullptr, {1920, 1080, {}, own}});
        CHECK(r);
        return r ? r.moment : on;
    };
    const MomentRef screen = space(m, L"screen"), back = space(screen, L"stage");
    const auto x = [](const MomentRef &at) { return std::stod(*Read(at).nodes[1].Find(L"x")); };
    CHECK(*Read(screen).nodes[1].Find(L"space") == L"screen" && std::abs(x(screen) - x(m)) > 100);
    CHECK(Apart(Drawn(m->scene.document, own, -1), Drawn(screen->scene.document, own, -1)) < 0.05);
    CHECK(Apart(Drawn(m->scene.document, own, -1), Drawn(back->scene.document, own, -1)) < 0.05 && std::abs(x(back) - 1500) < 0.01);
}

// A hidden layer is not drawn and everything else stays where it is, in the project and in what is built,
// which has nothing of the hidden left in it.
TEST(SceneHiddenLayersAndEffects) {
    const sg::OwnSize own = [](const sg::Placed &) { return sg::Size{640, 360}; };
    MomentRef m = Start();
    for (const wchar_t *e : {
             LR"({"do":"add","kind":"group"})", LR"({"do":"set","id":"group-1","values":{"x":700,"y":500,"rotation":20}})",
             LR"({"do":"add","kind":"fill","color":"#FF0000","parent":"group-1"})", LR"({"do":"set","id":"fill-1","values":{"x":0,"y":0,"width":100,"height":80}})",
             LR"({"do":"add","kind":"fill","color":"#00FF00","parent":"group-1"})", LR"({"do":"set","id":"fill-2","values":{"x":300,"y":200,"width":200,"height":100,"when":"clock.day"}})",
             LR"({"do":"motionAdd","id":"fill-1","motion":{"kind":"wander","property":"rotation","amplitude":20,"period":3}})",
             LR"({"do":"effectAdd","id":"layer-1","type":"wave"})", LR"({"do":"maskAdd","id":"wave-1","width":8,"height":4})",
             LR"({"do":"motionAdd","id":"layer-1","motion":{"kind":"wave","property":"wave-1.amplitude","amplitude":0.1,"period":3}})",
             LR"({"do":"effectAdd","id":"layer-1","type":"glow"})"})
        m = Done(m, e);
    CHECK(Refused(m, LR"({"do":"set","id":"fill-2","values":{"hidden":"false"}})") && edit::Built(*m, own) == m->scene);
    const auto when = [](const MomentRef &at) { return *Read(at).nodes[1].children[1].Find(L"when"); };
    const std::wstring condition = when(m);
    const MomentRef hidden = Done(m, LR"({"do":"set","id":"fill-2","values":{"hidden":true}})");
    CHECK(when(hidden) == condition && Done(hidden, LR"({"do":"set","id":"fill-2","values":{"hidden":null}})")->scene == m->scene);
    for (const double time : {-1.0, 4.2}) {
        auto whole = Drawn(m->scene.document, own, time);
        CHECK(whole.erase(L"fill-2") == 1);
        CHECK(Apart(whole, Drawn(hidden->scene.document, own, time)) < 1e-6);
        const std::string built = edit::Built(*hidden, own).document;
        CHECK(built.find("hidden") == std::string::npos && built.find("#00FF00") == std::string::npos && Apart(whole, Drawn(built, own, time)) < 1e-3);
    }
    // An effect goes with its mask and what moves it, and leaves the ones beside it.
    const MomentRef still = Done(m, LR"({"do":"effectSet","effect":"wave-1","values":{"hidden":true}})");
    const scenedraft::State built = edit::Built(*still, own);
    sg::Document d;
    CHECK(sg::Parse(built.document, sg::Mode::Package, &d, nullptr) && d.nodes[0].effects.size() == 1 && d.nodes[0].effects[0].type == L"glow" && d.nodes[0].motions.empty());
    CHECK(built.pixels.size() == 1 && d.assets.size() == 1 && m->scene.pixels.size() == 2);
    sg::Inputs in;
    in.time = 1;
    d = Read(still);
    CHECK(sg::Evaluate(d, {}, in).nodes[0].effects.size() == 1);
    // In groups as deep as they may be.
    MomentRef deep = Done(Start(), LR"({"do":"add","kind":"fill","color":"#00FF00"})");
    deep = Done(deep, LR"({"do":"set","id":"fill-1","values":{"x":10,"y":10,"width":100,"height":80}})");
    std::wstring inner = L"fill-1";
    for (size_t i = 1; i <= sg::kMaxNesting; ++i) {
        deep = Done(deep, L"{\"do\":\"group\",\"ids\":[\"" + inner + L"\"]}");
        inner = L"group-" + std::to_wstring(i);
    }
    deep = Done(deep, LR"({"do":"set","id":"fill-1","values":{"hidden":true}})");
    CHECK(edit::Built(*deep, own).document.find("hidden") == std::string::npos);
    // All of it hidden is still a scene.
    MomentRef none = Done(m, LR"({"do":"set","id":"layer-1","values":{"hidden":true}})");
    none = Done(none, LR"({"do":"set","id":"group-1","values":{"hidden":true}})");
    const scenedraft::State empty = edit::Built(*none, own);
    CHECK(empty.pixels.empty() && Drawn(empty.document, own, 1).empty());
}

// Anything in any order. Each edit comes out a scene that reads, with just the pixels it names, or is
// refused with a reason; what went in is never touched; and the project takes a whole run back to the
// first moment and forward to the last.
TEST(SceneEditStandsAnyEdits) {
    std::mt19937 random(20261207);
    auto below = [&](int n) { return n > 0 ? (int)(random() % (unsigned)n) : 0; };
    // The edits are one run of a project's page, thirty to a gesture, so that undoing reaches the first.
    const projectbox::Box box;
    projectbox::Page page;
    CHECK(page.New(box.file, L"Harbour") && page.Animate() && page.library.Open(page.projects.id()));
    const std::wstring dir = page.projects.folder()->dir();
    page.Close();
    CHECK(page.Open(dir));
    MomentRef m = page.projects.now().animation;
    const std::string start = page.Now();
    const std::vector<sg::AttributeInfo> table = sg::AttributeTable();
    const std::vector<std::wstring> types = sg::EffectTypes();
    const wchar_t *const presets[] = {L"rain", L"snow", L"petals", L"fireflies", L"stars", L"dust"};
    // A value an attribute takes, now and then one it does not.
    auto value = [&](const sg::AttributeInfo &a) -> std::wstring {
        if (!below(12)) return L"\"nonsense\"";
        if (!below(6)) return L"null";
        if (a.type == L"enum") return L"\"" + a.words[below((int)a.words.size())] + L"\"";
        if (a.type == L"bool") return below(2) ? L"true" : L"false";
        if (a.type == L"color") return Format(L"\"#%06X\"", below(0x1000000));
        if (a.type == L"colors") return L"\"#000000 0%, #FFFFFF 100%\"";
        if (a.type == L"pair") return Format(L"\"%.2f %.2f\"", below(101) / 100.0, below(101) / 100.0);
        if (a.type == L"range") return L"\"2-5\"";
        if (a.type == L"asset") return below(3) ? L"null" : Format(L"\"%s-%d\"", a.name == L"mask" ? L"mask" : L"image", 1 + below(6));
        const double low = std::max(a.low, -500.0), high = std::min(a.high, 2000.0), v = low + (high - low) * below(1001) / 1000;
        return Format(L"%.3f", a.type == L"integer" ? std::floor(v) : v);
    };
    std::vector<std::string> steps;  // the file each step would have written, the one it began with
    int stepped = 0;
    size_t done = 0, refused = 0;
    constexpr size_t kEdits = 5400, kTogether = 30;
    std::map<std::wstring, size_t> kinds;
    for (int i = 0; done < kEdits && i < 50000; ++i) {
        const sg::Document d = Read(m);
        std::vector<const sg::Node *> layers;
        std::vector<std::pair<const sg::Node *, const sg::Effect *>> effects;
        const std::function<void(const std::vector<sg::Node> &)> walk = [&](const std::vector<sg::Node> &nodes) {
            for (const sg::Node &n : nodes) {
                layers.push_back(&n);
                for (const sg::Effect &e : n.effects) effects.emplace_back(&n, &e);
                walk(n.children);
            }
        };
        walk(d.nodes);
        const sg::Node &layer = *layers[below((int)layers.size())];
        auto id = [&] { return L"\"" + layers[below((int)layers.size())]->id + L"\""; };
        auto parent = [&] { return below(2) ? std::wstring(L"\"\"") : id(); };
        auto pick = [&](const std::wstring &element) -> const sg::AttributeInfo & {
            for (;;)
                if (const auto &a = table[below((int)table.size())]; a.element == element || a.element == (element.rfind(L"effect ", 0) == 0 ? L"effect" : L"node")) return a;
        };
        const wchar_t *kind = layer.kind == sg::NodeKind::Layer ? L"layer" : layer.kind == sg::NodeKind::Fill ? L"fill" : layer.kind == sg::NodeKind::Particles ? L"particles" : L"node";
        auto motion = [&]() -> std::wstring {
            std::wstring property = L"opacity";
            if (!effects.empty() && below(2)) {
                const auto &[n, e] = effects[below((int)effects.size())];
                property = e->id + L"." + pick(L"effect " + e->type).name;
            } else {
                property = pick(kind).name;
            }
            switch (below(4)) {
            case 0: return LR"({"kind":"wave","property":")" + property + Format(LR"(","amplitude":0.1,"period":%d})", 1 + below(9));
            case 1: return LR"({"kind":"wander","property":")" + property + LR"(","amplitude":0.1,"period":3})";
            case 2: return LR"({"kind":"drive","property":")" + property + LR"(","by":"audio.bass","from":0.1,"to":0.2})";
            default: return LR"({"kind":"keys","property":")" + property + LR"(","duration":3,"keys":[{"at":0,"value":0.1},{"at":3,"value":0.2}]})";
            }
        };
        std::wstring e;
        const int at = below(6) - 1;
        // Fewer removals than additions, so that the limits are met as well.
        switch (below(24)) {
        case 0: e = L"{\"do\":\"add\",\"kind\":\"fill\",\"color\":\"#123456\",\"parent\":" + parent() + Format(L",\"at\":%d}", at); break;
        case 1: e = L"{\"do\":\"add\",\"kind\":\"group\",\"parent\":" + parent() + L"}"; break;
        case 2: e = Format(L"{\"do\":\"add\",\"kind\":\"particles\",\"preset\":\"%s\",\"parent\":", presets[below(6)]) + parent() + L"}"; break;
        case 3: case 4: e = L"picture"; break;
        case 5: e = L"{\"do\":\"remove\",\"ids\":[" + id() + L"," + id() + L"]}"; break;
        case 6: e = L"{\"do\":\"duplicate\",\"id\":" + id() + L"}"; break;
        case 7: case 8: e = L"{\"do\":\"move\",\"ids\":[" + id() + L"," + id() + L"],\"parent\":" + parent() + Format(L",\"at\":%d}", at); break;
        case 9: e = L"{\"do\":\"group\",\"ids\":[" + id() + L"," + id() + L"]}"; break;
        case 10: e = L"{\"do\":\"ungroup\",\"id\":" + id() + L"}"; break;
        case 11: case 12: case 13: {
            if (!below(5)) {
                e = L"{\"do\":\"set\",\"id\":\"" + layer.id + (below(2) ? L"\",\"values\":{\"hidden\":true}}" : L"\",\"values\":{\"hidden\":null}}");
                break;
            }
            const sg::AttributeInfo &a = pick(kind);
            e = L"{\"do\":\"set\",\"id\":\"" + layer.id + L"\",\"values\":{\"" + a.name + L"\":" + value(a) + L"}}";
            break;
        }
        case 14: e = L"{\"do\":\"rename\",\"id\":" + id() + Format(L",\"name\":\"n%d\"}", below(100)); break;
        case 15: case 16: e = L"{\"do\":\"effectAdd\",\"id\":" + id() + L",\"type\":\"" + types[below((int)types.size())] + Format(L"\",\"at\":%d}", at); break;
        case 17: if (!effects.empty()) e = L"{\"do\":\"effectRemove\",\"effect\":\"" + effects[below((int)effects.size())].second->id + L"\"}"; break;
        case 18: if (!effects.empty()) e = L"{\"do\":\"effectMove\",\"effect\":\"" + effects[below((int)effects.size())].second->id + Format(L"\",\"at\":%d}", at); break;
        case 19: if (!effects.empty()) {
            const sg::Effect &fx = *effects[below((int)effects.size())].second;
            const sg::AttributeInfo &a = pick(L"effect " + fx.type);
            e = L"{\"do\":\"effectSet\",\"effect\":\"" + fx.id + L"\",\"values\":{\"" + a.name + L"\":" + value(a) + L"}}";
        } break;
        case 20: e = L"{\"do\":\"motionAdd\",\"id\":\"" + (below(8) ? layer.id : std::wstring()) + L"\",\"motion\":" + motion() + L"}"; break;
        case 21: e = L"{\"do\":\"motionSet\",\"id\":\"" + layer.id + L"\",\"at\":0,\"motion\":" + motion() + L"}"; break;
        case 22: e = L"{\"do\":\"motionRemove\",\"id\":\"" + (below(8) ? layer.id : std::wstring()) + L"\",\"at\":0}"; break;
        default:
            if (below(5)) e = L"{\"do\":\"maskAdd\",\"id\":" + (effects.empty() || below(2) ? id() : L"\"" + effects[below((int)effects.size())].second->id + L"\"") + L",\"width\":4,\"height\":4}";
            else if (!d.assets.empty()) e = L"{\"do\":\"assetRemove\",\"asset\":\"" + d.assets[below((int)d.assets.size())].id + L"\"}";
        }
        if (e.empty()) continue;
        const std::string before = m->scene.document;
        const int gesture = (int)(done / kTogether) + 1;
        page.projects.Gesture(gesture);
        page.made.clear();
        page.why.clear();
        json::Value v;
        scenedraft::Pixels p;
        p.width = p.height = 2;
        p.bytes.assign(16, (uint8_t)i);
        const std::string was = page.Now();
        const bool ok = e == L"picture" ? page.projects.Picture(page.library, p, {below(2) ? L"" : layer.id, at}, L"", &page.made, &page.why)
                                        : json::Parse(L"[" + e + L"]", &v) && page.projects.Edit(page.library, v.Items(), &page.made, &page.why);
        CHECK(m->scene.document == before);
        if (ok) {
            ++done;
            const size_t from = e.find(L":\"") + 2;
            ++kinds[e == L"picture" ? e : e.substr(from, e.find(L'"', from) - from)];
            m = page.projects.now().animation;
            if (!Whole(*m)) {
                std::printf("  not whole after %ls\n", e.c_str());
                CHECK(false);
                return;
            }
            // What is built of it shows the same, with nothing hidden in it.
            if (done % 20 == 0) {
                const sg::OwnSize own = [](const sg::Placed &p) { return p.source.empty() ? sg::Size{} : sg::Size{640, 360}; };
                const scenedraft::State built = edit::Built(*m, own);
                Moment as = *m;
                as.scene = built;
                const double apart = std::max(Apart(Drawn(m->scene.document, own, -1), Drawn(built.document, own, -1)), Apart(Drawn(m->scene.document, own, 7.3), Drawn(built.document, own, 7.3)));
                if (built.document.find(" hidden=") != std::string::npos || !Whole(as) || apart > 0.05) {
                    std::printf("  built differs by %g after %ls\n%s\n%s\n", apart, e.c_str(), m->scene.document.c_str(), built.document.c_str());
                    CHECK(false);
                    return;
                }
            }
            // The first of a gesture that changes anything is the step.
            if (gesture != stepped && page.Now() != was) {
                steps.push_back(was);
                stepped = gesture;
            }
        } else {
            ++refused;
            CHECK(!page.why.empty() && page.why.find(L"project.") == std::wstring::npos && page.Now() == was);
        }
    }
    CHECK(done == kEdits && refused > 100 && kinds.size() >= 17);
    const std::string last = page.Now();
    CHECK(steps.size() > 150);
    for (size_t i = steps.size(); i-- > 0;) CHECK(page.projects.Undo(page.library) && page.Now() == steps[i]);
    CHECK(!page.projects.CanUndo() && page.Now() == start);
    for (size_t i = 1; i < steps.size(); ++i) CHECK(page.projects.Redo(page.library) && page.Now() == steps[i]);
    CHECK(page.projects.Redo(page.library) && page.Now() == last && !page.projects.CanRedo());
    // And what is on disk in the end is the last.
    CHECK(page.projects.Save() && app::project::Serialize(app::project::Folder::Open(dir)->state()) == last);
    std::printf("  %zu edits done, %zu refused, %zu bytes in the end\n", done, refused, m->scene.document.size());
}
