// Tracks of keys laid over what sets a property, as the Editor edits them (app/src/sceneedit.h): called, muted, heard
// alone, changed by a drag on the stage; their weights taking a setting's value; kept through copies, undo and the
// project's file. And what moves without keys made into keys: how near they stay, on a mesh point by point.
#include "check.h"

#include <cmath>
#include <cstdlib>
#include <functional>
#include <random>
#include <set>

#include "additivevalues.h"
#include "animelogon/rig.h"
#include "animelogon/scenegraph.h"
#include "animelogon/scenehost.h"
#include "animelogon/scenestage.h"
#include "animelogon/text.h"
#include "json.h"
#include "project_box.h"
#include "sceneedit.h"

using namespace animelogon;
using app::sceneedit::Moment;
using app::sceneedit::MomentRef;
namespace edit = app::sceneedit;
namespace sg = animelogon::scenegraph;

namespace {

std::wstring Pixels(int n) { return Format(L"%064x", n); }
sg::Document Read(const std::string &text) {
    sg::Document d;
    std::wstring why;
    if (!sg::Parse(text, sg::Mode::Package, &d, &why)) {
        std::printf("  does not read: %ls\n%s\n", why.c_str(), text.c_str());
        CHECK(false);
    }
    return d;
}
sg::Document Read(const MomentRef &m) { return Read(m->scene.document); }
MomentRef Of(const std::string &body, const std::string &settings = "") {
    auto m = std::make_shared<Moment>();
    m->scene.document = sg::Write(Read("<scene format=\"3\" name=\"Sea\" width=\"1920\" height=\"1080\">" + settings +
                                       "<assets><image id=\"image-1\" file=\"pictures/image-1.png\"/><rig id=\"rig-1\" file=\"rigs/rig-1.rig\"/></assets>" + body + "</scene>"));
    m->scene.pixels = {{L"image-1", Pixels(1)}, {L"rig-1", Pixels(2)}};
    return m;
}
const std::string kLayer = "<layer id=\"layer-1\" source=\"image-1\" x=\"300\" y=\"100\" width=\"400\" height=\"800\" rig=\"rig-1\"", kPlain = kLayer + "/>";

// A strand of five bones down the layer, and beside it one that hangs from its second.
std::shared_ptr<const rig::Rig> Strand() {
    static const std::shared_ptr<const rig::Rig> strand = [] {
        const scenedraft::Pixels p{scenedraft::Format::Color, 100, 200, std::vector<uint8_t>(100 * 200 * 4, 255)};
        std::vector<rig::Bone> bones;
        for (int i = 0; i < 5; ++i) bones.push_back({L"hair-" + std::to_wstring(i + 1), i - 1, .5, .05 + .18 * i, .5, .05 + .18 * (i + 1)});
        bones.push_back({L"bow-1", 1, .55, .4, .9, .55});
        rig::MeshOptions options;
        options.spacing = 1.0 / 24;
        rig::Mesh mesh;
        auto r = std::make_shared<rig::Rig>();
        std::wstring why;
        CHECK(rig::BuildMesh(p, nullptr, &bones, options, &mesh, &why) && rig::Bind(mesh, bones, r.get(), &why));
        return r;
    }();
    return strand;
}
app::scenedrag::Canvas Canvas() {
    app::scenedrag::Canvas c;
    c.width = 1920, c.height = 1080;
    c.own = [](const sg::Placed &) { return sg::Size{100, 200}; };
    c.rig = [](const std::wstring &) { return Strand(); };
    return c;
}

edit::Result Do(const Moment &m, const std::wstring &text, const MomentRef &before = nullptr) {
    json::Value v;
    CHECK(json::Parse(text, &v));
    return edit::Apply(m, v, {[](const scenedraft::Pixels &) { return Pixels(9); }, before, Canvas(), {}});
}
MomentRef Done(const MomentRef &m, const std::wstring &text, const MomentRef &before = nullptr, std::vector<std::wstring> *made = nullptr) {
    const edit::Result r = Do(*m, text, before);
    if (!r) std::printf("  refused: %ls: %ls\n", text.c_str(), r.why.c_str());
    CHECK(r);
    if (made) *made = r.made;
    return r ? r.moment : m;
}
void Refused(const MomentRef &m, const std::wstring &text) {
    const edit::Result r = Do(*m, text);
    if (r) std::printf("  not refused: %ls\n", text.c_str());
    CHECK(!r && !r.why.empty() && r.why.find(L"project.") == std::wstring::npos);
}
bool Has(const MomentRef &m, const std::string &text) { return m->scene.document.find(text) != std::string::npos; }

const sg::Placed *Find(const std::vector<sg::Placed> &nodes, const std::wstring &id) {
    for (const sg::Placed &p : nodes) {
        if (p.node->id == id) return &p;
        if (const sg::Placed *c = Find(p.children, id)) return c;
    }
    return nullptr;
}
sg::Frame At(const sg::Document &d, double time) {
    sg::Inputs in;
    in.time = time;
    return sg::EvaluateAll(d, {}, in);
}
// A value of a layer, of a bone ("<layer>/<bone>") or with an empty `on` of the camera.
double Of(const sg::Document &d, const std::wstring &on, const std::wstring &property, double time) {
    const sg::Frame f = At(d, time);
    if (on.empty()) return property == L"x" ? f.cameraX : property == L"y" ? f.cameraY : property == L"scale" ? f.cameraScale : f.cameraRotation;
    const size_t slash = on.find(L'/');
    const sg::Placed *p = Find(f.nodes, on.substr(0, slash));
    if (!p) return -1e9;
    if (slash != std::wstring::npos) {
        for (const sg::PlacedBone &b : p->bones)
            if (b.bone->id == on.substr(slash + 1)) return property == L"rotation" ? b.pose.rotation : property == L"x" ? b.pose.x : b.pose.y;
        return 0;
    }
    if (const size_t dot = property.find(L'.'); dot != std::wstring::npos) {
        for (const sg::PlacedEffect &e : p->effects)
            if (e.effect->id == property.substr(0, dot)) return e.values.at(property.substr(dot + 1))[0];
        return -1e9;
    }
    return p->values.at(property)[0];
}
std::string Saved(const MomentRef &m) {
    app::project::Moment whole;
    whole.theme = app::project::Text("t"), whole.edits = app::project::Text("e"), whole.animation = m;
    return app::project::Serialize(whole);
}

// How far apart the layer `on` of two scenes is drawn, in points of the scene, at the worst of its mesh's points in `n`
// moments of `seconds`.
double Apart(const sg::Document &a, const sg::Document &b, const rig::Rig &rig, const std::wstring &on, double seconds, int n, const sg::OwnSize &own) {
    double width = 0, height = 0, most = 0;
    const sg::Frame rest = sg::AtRest(a);
    for (const sg::Place &p : sg::Places(rest, own, sg::StageOn(a, a.width, a.height, {})))
        if (p.placed->node->id == on) width = p.box.w, height = p.box.h;
    std::vector<rig::Place> x(rig.mesh.vertices.size()), y(x.size());
    for (int i = 0; i < n; ++i) {
        const double t = seconds * i / n;
        const sg::Frame f = At(a, t), g = At(b, t);
        sg::Bent(*Find(f.nodes, on), rig, t, x.data());
        sg::Bent(*Find(g.nodes, on), rig, t, y.data());
        for (size_t v = 0; v < x.size(); ++v) most = std::max(most, std::hypot((x[v].x - y[v].x) * width, (x[v].y - y[v].y) * height));
    }
    return most;
}

}  // namespace

// A track is called and muted by its id, which is in the project and not in the scene; both go with it, and a copy of the
// layer has its own. One muted adds nothing on the stage nor in the theme, and leaves chance as it was.
TEST(SceneAdditiveTracksAreCalledAndMuted) {
    MomentRef m = Of(kPlain);
    m = Done(m, LR"({"do":"trackAdd","id":"layer-1","property":"x","keys":[{"at":0,"value":"40"}],"name":"Shake"})");
    m = Done(m, LR"({"do":"trackAdd","id":"layer-1/hair-1","property":"rotation","keys":[{"at":0,"value":"15"}]})");
    m = Done(m, LR"({"do":"motionAdd","id":"layer-1","motion":{"kind":"wander","property":"x","amplitude":"30","period":"2"}})");
    m = Done(m, LR"({"do":"rename","id":"track-2","name":"Wind"})");
    CHECK(m->names.at(L"track-1") == L"Shake" && m->names.at(L"track-2") == L"Wind" && !Has(m, "Shake"));
    Refused(m, LR"({"do":"rename","id":"track-9","name":"Wind"})");
    Refused(m, LR"({"do":"trackMute","tracks":["track-9"],"muted":true})");
    CHECK(edit::Drawn(m, {}).get() == &m->scene && Saved(m).find("muted") == std::string::npos);

    const std::string before = m->scene.document;
    const sg::Document loud = Read(m);
    m = Done(m, LR"({"do":"trackMute","tracks":["track-1","track-2"],"muted":true})");
    CHECK(m->muted == (std::set<std::wstring>{L"track-1", L"track-2"}) && m->scene.document == before);
    const sg::Document quiet = Read(edit::Drawn(m, {})->document), built = Read(edit::Built(*m, Canvas().own).document);
    for (double t = 0; t < 9; t += 0.37) {
        CHECK(std::abs(Of(quiet, L"layer-1", L"x", t) + 40 - Of(loud, L"layer-1", L"x", t)) < 1e-3);
        CHECK(Of(quiet, L"layer-1/hair-1", L"rotation", t) == 0 && Of(loud, L"layer-1/hair-1", L"rotation", t) == 15);
        CHECK(Of(built, L"layer-1", L"x", t) == Of(quiet, L"layer-1", L"x", t) && Of(built, L"layer-1/hair-1", L"rotation", t) == 0);
    }
    // Kept in the project's file, and read again.
    app::project::Moment read;
    CHECK(app::project::Parse(Saved(m), &read) && read.animation->muted == m->muted && read.animation->names == m->names && *read.animation == *m);

    // Its weight's keys go unheard with it; alone, it is over the value as written.
    MomentRef k = Done(m, LR"({"do":"keySet","id":"layer-1","property":"track-1.weight","at":0,"value":"0.5"})");
    k = Done(k, LR"({"do":"keySet","id":"layer-1","property":"x","at":0,"value":"700"})");
    k = Done(k, LR"({"do":"trackAdd","id":"layer-1","property":"x","keys":[{"at":0,"value":"1"}]})");
    CHECK(edit::Drawn(k, {})->document.find("track-1.weight") == std::string::npos);
    const sg::Document alone = Read(edit::Drawn(k, {L"track-1"})->document);
    for (const double t : {0.0, 1.3, 7.7}) CHECK(std::abs(Of(alone, L"layer-1", L"x", t) - 320) < 1e-3);
    // A bone's rotation alone is without the sway of any chain of the layer, whose other values go on.
    const MomentRef s = Done(k, LR"({"do":"boneSet","id":"layer-1/hair-2","values":{"sway":"","sway.strength":"20"}})");
    CHECK(Has(s, "<sway") && edit::Drawn(s, {L"track-2"})->document.find("<sway") == std::string::npos && edit::Drawn(s, {L"track-1"})->document.find("<sway") != std::string::npos);

    // A copy of the layer has tracks of its own, called and muted alike, with their weights' keys.
    const MomentRef copy = Done(k, LR"({"do":"duplicate","id":"layer-1"})");
    CHECK(copy->names.size() == 4 && copy->muted.size() == 4);
    CHECK(Has(copy, "property=\"track-4.weight\"") && Has(copy, "property=\"track-1.weight\"") && copy->names.at(L"track-4") == L"Shake");
    const MomentRef apart = Done(copy, LR"({"do":"trackMute","tracks":["track-4"],"muted":false})");
    CHECK(apart->muted.count(L"track-1") && !apart->muted.count(L"track-4"));

    // Gone with it.
    const MomentRef less = Done(k, LR"({"do":"trackRemove","id":"layer-1","property":"x","track":"track-1"})");
    CHECK(!less->names.count(L"track-1") && !less->muted.count(L"track-1") && less->muted.count(L"track-2") && !Has(less, "track-1"));
}

// A track's weight takes the value of what whoever uses the theme sets, is let go of again, and says where it is taken;
// the camera's as well. What is exposed goes from the theme with the muted track that alone takes it.
TEST(SceneAdditiveWeightsTakeSettings) {
    MomentRef m = Done(Of(kPlain), LR"({"do":"trackAdd","id":"layer-1/hair-1","property":"rotation","keys":[{"at":0,"value":"15"}]})");
    m = Done(m, LR"({"do":"trackAdd","property":"x","keys":[{"at":0,"value":"15"}]})");
    const std::vector<std::pair<std::wstring, std::wstring>> all{{L"layer-1/hair-1", L"track-1"}, {L"", L"track-2"}};
    for (const auto &[on, track] : all) {
        const std::wstring at = L"\"on\":\"" + on + L"\",\"name\":\"" + track + L".weight\"";
        std::vector<std::wstring> made;
        const MomentRef set = Done(m, L"{\"do\":\"setting\",\"kind\":\"number\",\"label\":\"Wind\",\"min\":0,\"max\":1,\"default\":\"0.4\"," + at + L"}", nullptr, &made);
        CHECK(made.size() == 1);
        if (made.size() != 1) return;
        CHECK(Has(set, "weight=\"$" + ToUtf8(made[0]) + "\""));
        json::Writer w;
        w.BeginObject();
        edit::Write(w, *set, {});
        w.EndObject();
        CHECK(w.text().find(at + L",\"how\":\"value\"") != std::wstring::npos);
        const std::wstring id = L"\"id\":\"" + made[0] + L"\",";
        const MomentRef off = Done(set, L"{\"do\":\"settingUnplace\"," + id + at + L",\"drop\":true}");
        CHECK(Has(off, "weight=\"0.4\"") && !Has(off, "<number"));
        const std::wstring remove = L"{\"do\":\"settingRemove\"," + id + L"\"group\":\"\"}";
        CHECK(Has(Done(set, remove), "weight=\"0.4\""));
        const MomentRef quiet = Done(set, L"{\"do\":\"trackMute\",\"tracks\":[\"" + track + L"\"],\"muted\":true}");
        CHECK(edit::Built(*set, Canvas().own).document.find("<settings>") != std::string::npos && edit::Built(*quiet, Canvas().own).document.find("<settings>") == std::string::npos);
        // Driven by it instead, it comes back to what the drive gives at the default.
        const MomentRef driven = Done(set, L"{\"do\":\"motionAdd\",\"id\":\"" + on + L"\",\"motion\":{\"kind\":\"drive\",\"property\":\"" + track + L".weight\",\"by\":\"$" + made[0] +
                                               L"\",\"from\":\"1\",\"to\":\"0\"}}");
        CHECK(Has(Done(driven, remove), "weight=\"0.6\""));
    }
}

// A drag puts what it changes into the additive track it is told to, as much more as that weighs less, and nowhere else;
// at a moment into a key there, else into all its keys.
TEST(SceneDragsGoIntoAnAdditiveTrack) {
    MomentRef m = Of(kPlain);
    m = Done(m, LR"({"do":"trackAdd","id":"layer-1","property":"x","weight":0.5,"keys":[{"at":0,"value":"0"},{"at":4,"value":"10"}]})");
    m = Done(m, LR"({"do":"trackAdd","id":"layer-1","property":"y","keys":[{"at":0,"value":"5"}]})");
    const sg::Document was = Read(m);
    // A fifth of the width and a tenth of the height: 384 and 108 points.
    const std::wstring drag = LR"({"do":"drag","ids":["layer-1"],"from":[0.2,0.3],"to":[0.4,0.4],"onto":[{"id":"layer-1","property":"x","track":"track-1","weight":0.5}])";
    const sg::Document at = Read(Done(m, drag + L",\"at\":2}")), all = Read(Done(m, drag + L"}"));
    CHECK(std::abs(Of(at, L"layer-1", L"x", 2) - Of(was, L"layer-1", L"x", 2) - 384) < 1e-2 && std::abs(Of(at, L"layer-1", L"x", 0) - Of(was, L"layer-1", L"x", 0)) < 1e-3);
    CHECK(at.nodes[0].motions[0].keys.size() == 3 && *at.nodes[0].Find(L"x") == L"300" && *at.nodes[0].Find(L"y") == L"208");
    for (const double t : {0.0, 2.2, 11.0}) CHECK(std::abs(Of(all, L"layer-1", L"x", t) - Of(was, L"layer-1", L"x", t) - 384) < 1e-2);
    // Turned a quarter round: into the track of its rotation, the shorter way.
    MomentRef r = Done(m, LR"({"do":"set","id":"layer-1","values":{"rotation":"175"}})");
    r = Done(r, LR"({"do":"trackAdd","id":"layer-1","property":"rotation","weight":0.5,"keys":[{"at":0,"value":"0"}]})");
    const sg::Document turned = Read(Done(r, LR"({"do":"turn","id":"layer-1","from":[0.5,0.46296296],"to":[0.26041667,0.8],"step":15,"onto":[{"id":"layer-1","property":"rotation","track":"track-3","weight":0.5}]})"));
    const double now = Of(turned, L"layer-1", L"rotation", 0);
    if (*turned.nodes[0].Find(L"rotation") != L"175" || std::abs(now - 270) > 1e-2) std::printf("  turned to %g\n", now);
    CHECK(*turned.nodes[0].Find(L"rotation") == L"175" && std::abs(now - 270) < 1e-2);
    // Without weight there is nothing to put it into.
    Refused(m, LR"({"do":"drag","ids":["layer-1"],"from":[0.2,0.3],"to":[0.4,0.4],"onto":[{"id":"layer-1","property":"x","track":"track-1","weight":0}]})");
    Refused(m, LR"({"do":"drag","ids":["layer-1"],"from":[0.2,0.3],"to":[0.4,0.4],"onto":[{"id":"layer-1","property":"x","track":"track-7","weight":1}]})");
    // A drag without one leaves them as they are.
    const sg::Document plain = Read(Done(m, LR"({"do":"drag","ids":["layer-1"],"from":[0.2,0.3],"to":[0.4,0.4]})"));
    CHECK(*plain.nodes[0].Find(L"x") == L"684" && plain.nodes[0].motions[0].keys[1].value == L"10");
}

// A drag of several steps, each reckoned from the scene before the first: every step counts where the first one makes a
// key, and with it the one that closes a loop; and one that ends where it began leaves no key. The same for a track that
// sets the value and for one that is added.
TEST(SceneDragsMakeTheirKeyOverManySteps) {
    const std::vector<std::pair<std::wstring, std::wstring>> tracks = {
        {LR"({"do":"trackAdd","id":"layer-1","property":"x","weight":0.5,"keys":[{"at":2,"value":"0"}]})", LR"(,"onto":[{"id":"layer-1","property":"x","track":"track-1","weight":0.5}])"},
        {LR"({"do":"motionAdd","id":"layer-1","motion":{"kind":"keys","property":"x","keys":[{"at":2,"value":"300"}]}})", L""}};
    for (const auto &[add, onto] : tracks)
        for (const bool loops : {false, true})
            for (const double at : {1.0, 5.0}) {
                const MomentRef m = Done(Of(kPlain), add);
                const double was = Of(Read(m), L"layer-1", L"x", at);
                MomentRef now = m;
                // A tenth, a quarter, two fifths of the width, the last one twice as at the end of a drag, and back.
                for (const double part : {0.1, 0.25, 0.4, 0.4, 0.0}) {
                    const std::wstring drag = Format(L"{\"do\":\"drag\",\"ids\":[\"layer-1\"],\"from\":[0.2,0.3],\"to\":[%g,0.3],\"at\":%g", 0.2 + part, at) + onto + L"}";
                    const edit::Result r = Do(*(loops ? edit::LoopsOpened(now) : now), drag, loops ? edit::LoopsOpened(m) : m);
                    CHECK(!!r);
                    if (!r) break;
                    now = loops ? edit::LoopsKept(r.moment, now, now) : r.moment;
                    const double moved = Of(Read(now), L"layer-1", L"x", at) - was;
                    if (std::abs(moved - part * 1920) > 1e-2) std::printf("  %s, loops %d, at %g: moved %g of %g\n", onto.empty() ? "set" : "added", loops, at, moved, part * 1920);
                    CHECK(std::abs(moved - part * 1920) < 1e-2);
                }
            }
}

// The sway of a strand made into keys: every point of the mesh stays within a quarter of a point of the scene, through the
// loop's end too, with a few keys for each swing; in a clip as long as the sway or fitted to the main timeline; added to
// what turns the bones or turning them.
TEST(SceneSwaysAreMadeKeys) {
    const std::shared_ptr<const rig::Rig> rig = Strand();
    const std::pair<double, std::string> sways[] = {{10, "strength=\"14\" period=\"10\" swings=\"3\" lag=\"0.35\" irregularity=\"0.35\" phase=\"0.13\" seed=\"1\""},
                                                    {5, "strength=\"30\" period=\"5\" irregularity=\"0.8\" lean=\"6\""},
                                                    {7.3, "strength=\"4\" period=\"7.3\" swings=\"1\" irregularity=\"0\""}};
    for (const auto &[period, sway] : sways) {
        MomentRef m = Of(kLayer + "><bone id=\"hair-1\" rotation=\"3\"><sway " + sway + "/></bone><bone id=\"bow-1\" rotation=\"-8\"/></layer>");
        m = Done(m, LR"({"do":"trackAdd","id":"layer-1/hair-2","property":"rotation","keys":[{"at":0,"value":"0"},{"at":5,"value":"12"}]})");
        const sg::Document was = Read(m);
        for (const bool add : {true, false})
            for (const bool clip : {true, false}) {
                const MomentRef keyed = Done(m, Format(L"{\"do\":\"bake\",\"id\":\"layer-1/hair-1\",\"property\":\"sway\",\"add\":%s,\"clip\":%s,\"name\":\"Sway\"}", add ? L"true" : L"false",
                                                       clip ? L"true" : L"false"));
                CHECK(!Has(keyed, "<sway") && Has(keyed, "<clips>") == clip);
                const sg::Document now = Read(keyed);
                sg::Document fitted = was;
                if (!clip)
                    for (auto &[name, value] : fitted.nodes[0].bones[0].sway)
                        if (name == L"period") value = Format(L"%.12g", 12 / std::round(12 / period));
                // Two runs and what is between them, at moments no key is at.
                const double off = Apart(fitted, now, *rig, L"layer-1", (clip ? period : 12) * 2.1, 997, Canvas().own);
                size_t keys = 0, tracks = 0;
                for (const sg::Bone &b : now.nodes[0].bones)
                    for (const sg::Motion &k : b.motions)
                        if (k.id != L"track-1") {
                            keys += k.keys.size(), ++tracks;
                            CHECK(k.add == add && k.keys.front().at == 0 && k.keys.back().value == k.keys.front().value);
                            CHECK((k.clip.empty() ? now.length : now.FindClip(k.clip)->length) == k.keys.back().at);
                            CHECK(add == (keyed->names.count(k.id) == 1));
                        }
                std::printf("  %s, %s, %s: %zu keys on %zu bones, at most %.3f points off\n", sway.c_str(), add ? "added" : "set", clip ? "in a clip" : "on the main timeline", keys, tracks, off);
                CHECK(tracks == 6 && off < edit::kBakedWithin * 1.1 && keys < 6 * 24);
            }
        // Keys that turn one of its bones are in the way of keys that would.
        const MomentRef held = Done(m, LR"({"do":"keySet","id":"layer-1/hair-3","property":"rotation","at":0,"value":"1"})");
        Refused(held, LR"({"do":"bake","id":"layer-1/hair-1","property":"sway","add":false})");
        CHECK(Do(*held, LR"({"do":"bake","id":"layer-1/hair-1","property":"sway","add":true})"));
    }
    // What is another sway at every moment is not made keys, nor one there is not.
    const MomentRef m = Of(kLayer + "><bone id=\"hair-1\"><sway strength=\"14\"/></bone></layer>");
    Refused(Done(m, LR"({"do":"motionAdd","id":"layer-1/hair-1","motion":{"kind":"drive","property":"sway.strength","by":"audio.bass","from":"0","to":"9"}})"),
            LR"({"do":"bake","id":"layer-1/hair-1","property":"sway"})");
    Refused(Done(m, LR"({"do":"setting","kind":"number","label":"Wind","min":0,"max":30,"default":"4","on":"layer-1/hair-1","name":"sway.strength"})"),
            LR"({"do":"bake","id":"layer-1/hair-1","property":"sway"})");
    Refused(m, LR"({"do":"bake","id":"layer-1/hair-2","property":"sway"})");
    Refused(m, LR"({"do":"bake","id":"layer-1","property":"sway"})");
    // Two that come round together share a clip.
    MomentRef two = Of(kLayer + "><bone id=\"hair-1\"><sway strength=\"14\" period=\"5\"/></bone><bone id=\"bow-1\"><sway strength=\"9\" period=\"5\"/></bone></layer>");
    for (const wchar_t *bone : {L"hair-1", L"bow-1"}) two = Done(two, Format(L"{\"do\":\"bake\",\"id\":\"layer-1/%s\",\"property\":\"sway\",\"clip\":true,\"name\":\"Sway\"}", bone));
    CHECK(Read(two).clips.size() == 1 && two->names.at(L"clip-1") == L"Sway");
}

// Waves made into keys, set or added, in a clip of their own or on the main timeline; a wander always on that, coming
// round smoothly; what takes a setting's value is left.
TEST(SceneWavesAreMadeKeysWhereAsked) {
    const MomentRef m = Of(kLayer + "><wave property=\"x\" amplitude=\"50\" period=\"3.7\" phase=\"0.2\"/><wander property=\"y\" amplitude=\"40\" period=\"2\"/></layer>");
    const sg::Document was = Read(m);
    for (const bool add : {true, false}) {
        const MomentRef keyed = Done(m, Format(L"{\"do\":\"bake\",\"id\":\"layer-1\",\"property\":\"x\",\"clip\":true,\"add\":%s}", add ? L"true" : L"false"));
        const sg::Document now = Read(keyed);
        CHECK(now.clips.size() == 1 && now.clips[0].length == 3.7 && now.nodes[0].motions[0].add == add);
        double off = 0;
        for (double t = 0; t < 9; t += 0.011) off = std::max(off, std::abs(Of(now, L"layer-1", L"x", t) - Of(was, L"layer-1", L"x", t)));
        std::printf("  a wave of 50: %zu keys, at most %.3f off\n", now.nodes[0].motions[0].keys.size(), off);
        CHECK(off < 100 * edit::kBakedPart * 1.1 && now.nodes[0].motions[0].keys.size() <= 5);
    }
    const sg::Document wander = Read(Done(m, LR"({"do":"bake","id":"layer-1","property":"y","clip":true,"add":true})"));
    CHECK(wander.clips.empty() && wander.nodes[0].motions.back().add);
    double off = 0;
    for (double t = 0; t < 9.9; t += 0.011) off = std::max(off, std::abs(Of(wander, L"layer-1", L"y", t) - Of(was, L"layer-1", L"y", t)));
    const auto slope = [&](double t) { return (Of(wander, L"layer-1", L"y", t + 0.01) - Of(wander, L"layer-1", L"y", t)) / 0.01; };
    std::printf("  a wander of 40: %zu keys, at most %.3f off; %.2f points a second before the end and %.2f after it\n", wander.nodes[0].motions.back().keys.size(), off, slope(11.985), slope(12.005));
    CHECK(off < 80 * edit::kBakedPart * 1.1 && std::abs(slope(11.985) - slope(12.005)) < 4);
    Refused(Done(m, LR"({"do":"keySet","id":"layer-1","property":"x","at":0,"value":"1"})"), LR"({"do":"bake","id":"layer-1","property":"x","add":false})");
}

// Each of these edits undone and done again to the byte.
TEST(SceneAdditiveEditsAreUndoneToTheByte) {
    const projectbox::Box box;
    projectbox::Page page;
    CHECK(page.New(box.file, L"Harbour") && page.Animate());
    std::vector<std::string> states{page.Now()};
    for (const wchar_t *e : {LR"({"do":"trackAdd","id":"layer-1","property":"rotation","keys":[{"at":0,"value":"0"},{"at":6,"value":"10"}],"name":"Sway"})", LR"({"do":"rename","id":"track-1","name":"Wind"})",
                             LR"({"do":"trackMute","tracks":["track-1"],"muted":true})", LR"({"do":"trackMute","tracks":["track-1"],"muted":false})",
                             LR"({"do":"setting","kind":"number","label":"Wind","min":0,"max":1,"default":"0.4","on":"layer-1","name":"track-1.weight"})",
                             LR"({"do":"trackSet","id":"layer-1","property":"rotation","track":"track-1","values":{"weight":0.5}})",
                             LR"({"do":"keySet","id":"layer-1","property":"track-1.weight","at":2,"value":"0.25"})",
                             LR"({"do":"trackMute","tracks":["track-1"],"muted":true})", LR"({"do":"duplicate","id":"layer-1"})",
                             LR"({"do":"motionAdd","id":"layer-1","motion":{"kind":"wave","property":"y","amplitude":10,"period":3}})",
                             LR"({"do":"bake","id":"layer-1","property":"y","add":true,"clip":true,"name":"Wave"})",
                             LR"({"do":"trackRemove","id":"layer-1","property":"rotation","track":"track-1"})", LR"({"do":"remove","ids":["layer-2"]})"}) {
        const bool ok = page.Edit(e, (int)states.size());
        if (!ok) std::printf("  refused: %ls: %ls\n", e, page.why.c_str());
        CHECK(ok && page.Now() != states.back());
        states.push_back(page.Now());
        app::project::Moment read;
        CHECK(app::project::Parse(states.back(), &read) && app::project::Serialize(read) == states.back());
    }
    for (size_t i = states.size() - 1; i-- > 0;) CHECK(page.Undo() && page.Now() == states[i]);
    for (size_t i = 1; i < states.size(); ++i) CHECK(page.Redo() && page.Now() == states[i]);
}

// What the Editor's page works out for itself of values with everything that moves them mixed (app/web/src/editor/sheet.ts
// resultAt) is held to the same table as this, additivevalues.h: scenes by chance, what the page is told of each, and
// what its values come to. Run with ANIMELOGON_ADDITIVE_VALUES naming a file to write the table anew.
TEST(SceneAdditiveValuesAreThoseOfTheTable) {
    std::mt19937 random(20261212);
    const auto below = [&](int n) { return (int)(random() % (unsigned)n); };
    const auto part = [&] { return below(1001) / 1000.0; };
    struct Value {
        std::wstring on, property;
        double size;
    };
    const std::vector<Value> values{{L"layer-1", L"x", 300}, {L"layer-1", L"opacity", 0.3}, {L"layer-1", L"glow-1.strength", 0.5}, {L"layer-1/hair-1", L"rotation", 40}, {L"", L"x", 80}};
    const char *file = std::getenv("ANIMELOGON_ADDITIVE_VALUES");
    std::string table;
    size_t checked = 0, entry = 0;
    for (; entry < std::size(kAdditiveValues); ++entry) {
        MomentRef m = Of(kLayer + " opacity=\"0.6\"><effect id=\"glow-1\" type=\"glow\" strength=\"0.9\"/><bone id=\"hair-1\" rotation=\"5\"/></layer>",
                         "<settings><number id=\"part\" label=\"Part\" min=\"0\" max=\"1\" default=\"0.35\"/></settings>");
        const double length = 1 + part() * 3, delay = part();
        m = Done(m, Format(L"{\"do\":\"clipAdd\",\"values\":{\"length\":%.2f,\"delay\":%.1f%s}}", length, delay, entry % 2 ? L",\"repeat\":\"bounce\",\"gap\":\"0.5-2\"" : L""));
        for (int i = 0; i < 14; ++i) {
            const Value &v = values[below((int)values.size())];
            const std::wstring of = L"\"id\":\"" + v.on + L"\",\"property\":\"" + v.property + L"\"";
            const auto keys = [&](bool add) {
                std::wstring s;
                const int n = 2 + below(3);
                for (int k = 0; k < n; ++k) {
                    constexpr const wchar_t *kEases[] = {L"linear", L"smooth", L"auto", L"step", L"auto"};
                    const double at = (k + part() * 0.8) / n, amount = v.size * (add ? 2 * part() - 1 : part());
                    s += (k ? L"," : L"") + Format(L"{\"at\":\"%.2f\",\"value\":\"%.3f\",\"ease\":\"%s\"}", at, amount, kEases[below(5)]);
                }
                return s;
            };
            const auto motion = [&](const wchar_t *kind, const std::wstring &property, double size) {
                const double amplitude = size * part(), period = 0.5 + 4 * part(), phase = part();
                return Format(L"{\"do\":\"motionAdd\",\"id\":\"%s\",\"motion\":{\"kind\":\"%s\",\"property\":\"%s\",\"amplitude\":\"%.3f\",\"period\":\"%.2f\"%s}}", v.on.c_str(), kind, property.c_str(),
                              amplitude, period, wcscmp(kind, L"wave") ? L"" : Format(L",\"phase\":\"%.2f\"", phase).c_str());
            };
            std::wstring e;
            const int what = below(7), one = below(3), two = below(2);
            const double weight = part();
            if (what < 3) {
                e = L"{\"do\":\"trackAdd\"," + of + L",\"keys\":[" + keys(true) + L"]" + (one == 0 ? Format(L",\"weight\":%.2f", weight) : one == 1 ? L",\"weight\":\"$part\"" : L"") +
                    (two ? L",\"clip\":\"clip-1\"}" : L"}");
                // Numbers, as a track added takes its keys' times.
                for (size_t at = 0; (at = e.find(L"\"at\":\"", at)) != std::wstring::npos;) {
                    e.erase(at + 5, 1);
                    e.erase(e.find(L'"', at + 5), 1);
                }
            } else if (what == 3) {
                e = L"{\"do\":\"motionAdd\",\"id\":\"" + v.on + L"\",\"motion\":{\"kind\":\"keys\",\"property\":\"" + v.property + L"\"" +
                    (one == 0 ? L",\"duration\":\"1.4\",\"gap\":\"0.2-1\"" : one == 1 ? L",\"clip\":\"clip-1\"" : L"") + L",\"keys\":[" + keys(false) + L"]}}";
            } else if (what < 6) {
                e = motion(what == 4 ? L"wave" : L"wander", v.property, v.size * 0.3);
            } else {
                // The weight of one of them moved as well.
                const size_t slash = v.on.find(L'/');
                const sg::Document d = Read(m);
                const std::vector<sg::Motion> &motions = v.on.empty() ? d.camera : slash == std::wstring::npos ? d.nodes[0].motions : d.nodes[0].bones[0].motions;
                std::wstring track;
                for (const sg::Motion &k : motions)
                    if (k.add) track = k.id;
                if (!track.empty()) e = motion(one ? L"wave" : L"wander", track + L".weight", 1);
            }
            if (e.empty()) continue;
            // Keys twice over a value are refused, and left out.
            if (const edit::Result r = Do(*m, e)) m = r.moment;
        }
        const sg::Document d = Read(m);
        json::Writer w;
        w.BeginObject().Key(L"scene").BeginObject();
        edit::Write(w, *m, {});
        w.EndObject().Key(L"values").BeginArray();
        std::vector<double> came;
        for (const Value &v : values) {
            w.BeginObject().Member(L"on", v.on).Member(L"property", v.property).Key(L"at").BeginArray();
            for (int i = 0; i < 24; ++i) {
                came.push_back(Of(d, v.on, v.property, i * 1.37));
                w.BeginArray().Number(i * 137 / 100.0).Number(std::round(came.back() * 1e4) / 1e4).EndArray();
            }
            w.EndArray().EndObject();
        }
        w.EndArray().EndObject();
        const std::wstring &text = w.text();
        table += (table.empty() ? "" : "\n") + std::string("    R\"(") + ToUtf8(text) + ")\",";
        if (file) continue;
        const std::wstring kept = FromUtf8(kAdditiveValues[entry]);
        json::Value was;
        const size_t cut = text.find(L"\"values\":[{\"on\"");
        // The scene to the letter, and its values but for how a processor rounds.
        CHECK(json::Parse(kept, &was) && kept.compare(0, cut, text, 0, cut) == 0);
        size_t at = 0;
        for (const json::Value &v : was[L"values"].Items())
            for (const json::Value &pair : v[L"at"].Items()) {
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
    CHECK(checked == entry * values.size() * 24);
}
