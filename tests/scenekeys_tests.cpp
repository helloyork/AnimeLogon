// The keyframe edits of a project's scene (app/src/sceneedit.h): keys set, taken away, moved, eased; tracks put in
// clips, added to what sets a property, weighed and taken away; clips; the main timeline's length; what moves without
// keys made keys. Each undone and done again to the byte; any of them in any order leaving a scene whose frames are
// those of the scene written and read back, and of what is built of it; and a theme built of keys moving as the
// project's scene does.
#include "check.h"

#include <array>
#include <cmath>
#include <functional>
#include <random>
#include <set>

#include "animelogon/scenegraph.h"
#include "animelogon/scenehost.h"
#include "animelogon/text.h"
#include "clipruns.h"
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
std::string Narrow(const wchar_t *format, double a, size_t b) { return ToUtf8(Format(format, a, b)); }
MomentRef Start() { return edit::FromPicture(L"Sea", Pixels(1), 3840, 2160).moment; }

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

edit::Result Do(const Moment &m, const std::wstring &text, const MomentRef &before = nullptr) {
    json::Value v;
    CHECK(json::Parse(text, &v));
    static int made = 1000;
    return edit::Apply(m, v, {[](const scenedraft::Pixels &) { return Pixels(++made); }, before, {}});
}
MomentRef Done(const MomentRef &m, const std::wstring &text, const MomentRef &before = nullptr) {
    const edit::Result r = Do(*m, text, before);
    if (!r) std::printf("  refused: %ls: %ls\n", text.c_str(), r.why.c_str());
    CHECK(r);
    return r ? r.moment : m;
}
// Refused, saying why in words for the person; the words, for a look at what they say.
std::wstring Refused(const MomentRef &m, const std::wstring &text, const MomentRef &before = nullptr) {
    const edit::Result r = Do(*m, text, before);
    if (r) std::printf("  not refused: %ls\n", text.c_str());
    CHECK(!r && !r.why.empty() && r.why.find(L"project.") == std::wstring::npos);
    return r.why;
}

// The motions of a layer, a bone ("<layer>/<bone>") or with an empty id the camera.
const std::vector<sg::Motion> *MotionsOf(const sg::Document &d, const std::wstring &on) {
    if (on.empty()) return &d.camera;
    const size_t slash = on.find(L'/');
    const std::function<const sg::Node *(const std::vector<sg::Node> &)> find = [&](const std::vector<sg::Node> &nodes) -> const sg::Node * {
        for (const sg::Node &n : nodes) {
            if (n.id == on.substr(0, slash)) return &n;
            if (const sg::Node *c = find(n.children)) return c;
        }
        return nullptr;
    };
    const sg::Node *n = find(d.nodes);
    if (!n) return nullptr;
    if (slash == std::wstring::npos) return &n->motions;
    for (const sg::Bone &b : n->bones)
        if (b.id == on.substr(slash + 1)) return &b.motions;
    return nullptr;
}
// A track as the reader has it, or null.
const sg::Motion *TrackOf(const sg::Document &d, const std::wstring &on, const std::wstring &property, const std::wstring &add = L"") {
    const std::vector<sg::Motion> *motions = MotionsOf(d, on);
    if (motions)
        for (const sg::Motion &m : *motions)
            if (m.kind == sg::MotionKind::Keys && m.property == property && (add.empty() ? !m.add : m.add && m.id == add)) return &m;
    return nullptr;
}
// Where a track's keys are, and their values, as "at=value ...".
std::wstring KeysText(const sg::Document &d, const std::wstring &on, const std::wstring &property, const std::wstring &add = L"") {
    const sg::Motion *m = TrackOf(d, on, property, add);
    if (!m) return L"none";
    std::wstring s;
    for (const sg::Key &k : m->keys) s += (s.empty() ? L"" : L" ") + Format(L"%g=", k.at) + k.value;
    return s;
}
std::wstring KeysText(const MomentRef &m, const std::wstring &on, const std::wstring &property, const std::wstring &add = L"") {
    return KeysText(Read(m), on, property, add);
}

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
double XOf(const sg::Document &d, const wchar_t *id, double time) {
    const sg::Frame f = At(d, time);
    const sg::Placed *p = Find(f.nodes, id);
    return p ? p->x : -1e9;
}
double OpacityOf(const sg::Document &d, const wchar_t *id, double time) {
    const sg::Frame f = At(d, time);
    const sg::Placed *p = Find(f.nodes, id);
    return p ? p->opacity : -1e9;
}

// Two frames alike to the bit: every node's place, values, effects and bones, and the camera.
bool Alike(const sg::Placed &a, const sg::Placed &b, std::wstring *where) {
    *where = a.node->id;
    if (a.node->id != b.node->id || a.source != b.source || a.mask != b.mask || a.rig != b.rig || a.shown != b.shown || a.frame != b.frame) return false;
    const std::array<float, 11> x{a.x, a.y, a.width, a.height, a.pivotX, a.pivotY, a.rotation, a.scaleX, a.scaleY, a.opacity, a.depth},
        y{b.x, b.y, b.width, b.height, b.pivotX, b.pivotY, b.rotation, b.scaleX, b.scaleY, b.opacity, b.depth};
    if (x != y || a.anchor != b.anchor || a.space != b.space || a.blend != b.blend || a.fit != b.fit || a.full != b.full || a.localTime != b.localTime) return false;
    if (a.values != b.values || a.text != b.text || a.effects.size() != b.effects.size() || a.bones.size() != b.bones.size() || a.children.size() != b.children.size())
        return false;
    for (size_t i = 0; i < a.effects.size(); ++i)
        if (a.effects[i].effect->id != b.effects[i].effect->id || a.effects[i].values != b.effects[i].values || a.effects[i].mask != b.effects[i].mask) return false;
    for (size_t i = 0; i < a.bones.size(); ++i) {
        const sg::PlacedBone &p = a.bones[i], &q = b.bones[i];
        const std::array<double, 12> u{p.pose.rotation, p.pose.x, p.pose.y, p.pose.scaleX, p.pose.scaleY, p.sway.strength, p.sway.period, (double)p.sway.swings, p.sway.lag,
                                       p.sway.irregularity, p.sway.lean, p.sway.phase},
            v{q.pose.rotation, q.pose.x, q.pose.y, q.pose.scaleX, q.pose.scaleY, q.sway.strength, q.sway.period, (double)q.sway.swings, q.sway.lag,
              q.sway.irregularity, q.sway.lean, q.sway.phase};
        if (p.bone->id != q.bone->id || p.sways != q.sways || u != v || p.sway.seed != q.sway.seed) return false;
    }
    for (size_t i = 0; i < a.children.size(); ++i)
        if (!Alike(a.children[i], b.children[i], where)) return false;
    return true;
}
bool Alike(const sg::Frame &a, const sg::Frame &b, std::wstring *where) {
    *where = L"camera";
    if (a.cameraX != b.cameraX || a.cameraY != b.cameraY || a.cameraScale != b.cameraScale || a.cameraRotation != b.cameraRotation) return false;
    *where = L"nodes";
    if (a.nodes.size() != b.nodes.size()) return false;
    for (size_t i = 0; i < a.nodes.size(); ++i)
        if (!Alike(a.nodes[i], b.nodes[i], where)) return false;
    return true;
}
constexpr double kMoments[] = {0, 0.37, 1.5, 3.0001, 4.25, 7.9, 11.99, 13.3, 40.1};
// Two scenes move alike at every one of kMoments, saying where they do not.
bool MoveAlike(const sg::Document &a, const sg::Document &b, const char *what) {
    for (const double t : kMoments) {
        std::wstring where;
        if (!Alike(At(a, t), At(b, t), &where)) {
            std::printf("  %s: not alike at %g s, in %ls\n", what, t, where.c_str());
            return false;
        }
    }
    return true;
}

// A scene with a bone, for keys of a bone: the rig itself is not read in an edit.
MomentRef WithBones() {
    auto m = std::make_shared<Moment>();
    m->scene.document = sg::Write(Read("<scene format=\"3\" name=\"Sea\" width=\"1920\" height=\"1080\"><assets><image id=\"image-1\" file=\"pictures/image-1.png\"/>"
                                       "<rig id=\"rig-1\" file=\"rigs/rig-1.rig\"/></assets><layer id=\"layer-1\" source=\"image-1\" full=\"true\" rig=\"rig-1\"/></scene>"));
    m->scene.pixels = {{L"image-1", Pixels(1)}, {L"rig-1", Pixels(2)}};
    return m;
}

}  // namespace

// A key is set where there is none, and changed where there is one; the first makes the track that sets the property
// on the main timeline, and the last taken away takes it. Keys go where a layer, an effect, a bone or the camera is moved.
TEST(SceneKeysAreSetAndTakenAway) {
    MomentRef m = Start();
    m = Done(m, LR"({"do":"keySet","id":"layer-1","property":"x","at":2,"value":"100"})");
    CHECK(KeysText(m, L"layer-1", L"x") == L"2=100");
    const sg::Document first = Read(m);
    const sg::Motion *x = TrackOf(first, L"layer-1", L"x");
    CHECK(x && x->duration == 0 && x->clip.empty() && x->by.empty());
    m = Done(m, LR"({"do":"keySet","id":"layer-1","property":"x","at":0,"value":20,"ease":"auto"})");
    m = Done(m, LR"({"do":"keySet","id":"layer-1","property":"x","at":6.0004,"value":"60"})");
    CHECK(KeysText(m, L"layer-1", L"x") == L"0=20 2=100 6.0004=60");
    // One near a key is that key; its value or how it runs on changed alone.
    m = Done(m, LR"({"do":"keySet","id":"layer-1","property":"x","at":6.0009,"value":"65"})");
    m = Done(m, LR"({"do":"keySet","id":"layer-1","property":"x","at":2,"ease":"step"})");
    const sg::Document changed = Read(m);
    const sg::Motion *again = TrackOf(changed, L"layer-1", L"x");
    CHECK(KeysText(m, L"layer-1", L"x") == L"0=20 2=100 6.0004=65");
    // A key added runs on as the one before it, the first as the one after it.
    CHECK(again && again->keys[0].ease == sg::Ease::Auto && again->keys[1].ease == sg::Ease::Step && again->keys[2].ease == sg::Ease::Linear);
    m = Done(m, LR"({"do":"keySet","id":"layer-1","property":"x","at":3,"value":"80"})");
    CHECK(TrackOf(Read(m), L"layer-1", L"x")->keys[2].ease == sg::Ease::Step);
    // As the reader works it out: the keys on the main timeline, looping.
    const sg::Document d = Read(m);
    CHECK(std::abs(XOf(d, L"layer-1", 0) - 20) < 1e-3 && std::abs(XOf(d, L"layer-1", 2.5) - 100) < 1e-3 && std::abs(XOf(d, L"layer-1", 14.5) - 100) < 1e-3);
    // Past the end of the main timeline; a new key with no value; a property a drive sets; nothing there.
    CHECK(Refused(m, LR"({"do":"keySet","id":"layer-1","property":"x","at":12.5,"value":"1"})").find(L"12") != std::wstring::npos);
    Refused(m, LR"({"do":"keySet","id":"layer-1","property":"x","at":5})");
    const MomentRef driven = Done(m, LR"({"do":"motionAdd","id":"layer-1","motion":{"kind":"drive","property":"opacity","by":"wake","from":0,"to":1}})");
    Refused(driven, LR"({"do":"keySet","id":"layer-1","property":"opacity","at":1,"value":"0.5"})");
    Refused(m, LR"({"do":"keySet","id":"nobody","property":"x","at":1,"value":"1"})");
    Refused(m, LR"({"do":"keySet","id":"layer-1","property":"x","at":1,"value":"1","track":"track-9"})");
    Refused(m, LR"({"do":"keySet","id":"layer-1","property":"source","at":1,"value":"image-1"})");
    Refused(m, LR"({"do":"keySet","id":"layer-1","property":"opacity","at":1,"value":"2"})");

    // Taken away, several at once; the last takes the track.
    m = Done(m, LR"({"do":"keyRemove","id":"layer-1","property":"x","at":[0,3.0004]})");
    CHECK(KeysText(m, L"layer-1", L"x") == L"2=100 6.0004=65");
    Refused(m, LR"({"do":"keyRemove","id":"layer-1","property":"x","at":4})");
    m = Done(m, LR"({"do":"keyRemove","id":"layer-1","property":"x","at":[2,6]})");
    CHECK(KeysText(m, L"layer-1", L"x") == L"none" && m->scene.document == Start()->scene.document);

    // An effect's parameter, the camera, a bone.
    m = Done(m, LR"({"do":"effectAdd","id":"layer-1","type":"glow"})");
    m = Done(m, LR"({"do":"keySet","id":"layer-1","property":"glow-1.strength","at":1,"value":"0.8"})");
    m = Done(m, LR"({"do":"keySet","property":"scale","at":4,"value":"1.1"})");
    CHECK(KeysText(m, L"layer-1", L"glow-1.strength") == L"1=0.8" && KeysText(m, L"", L"scale") == L"4=1.1");
    m = Done(m, LR"({"do":"keyRemove","property":"scale","at":4})");
    CHECK(m->scene.document.find("camera") == std::string::npos);
    MomentRef bent = Done(WithBones(), LR"({"do":"keySet","id":"layer-1/red-1","property":"rotation","at":1,"value":"30"})");
    CHECK(KeysText(bent, L"layer-1/red-1", L"rotation") == L"1=30");
    bent = Done(bent, LR"({"do":"keyRemove","id":"layer-1/red-1","property":"rotation","at":1})");
    CHECK(bent->scene.document == WithBones()->scene.document);
}

// Keys of several tracks moved as one drag moves them: from where they were when it began, shifted, scaled about a
// moment, their values shifted within what the property takes; held back at the ends and where they would meet; a key
// moved onto one that stays takes its place.
TEST(SceneKeysMoveTogether) {
    MomentRef m = Start();
    for (const wchar_t *e : {LR"({"do":"keySet","id":"layer-1","property":"x","at":1,"value":"10"})", LR"({"do":"keySet","id":"layer-1","property":"x","at":2,"value":"20"})",
                             LR"({"do":"keySet","id":"layer-1","property":"x","at":4,"value":"40"})", LR"({"do":"keySet","id":"layer-1","property":"x","at":8,"value":"80"})",
                             LR"({"do":"keySet","id":"layer-1","property":"opacity","at":2,"value":"0.2"})",
                             LR"({"do":"keySet","id":"layer-1","property":"opacity","at":5,"value":"0.9"})"})
        m = Done(m, e);
    const MomentRef began = m;
    const std::wstring both = LR"("keys":[{"id":"layer-1","property":"x","at":[1,2]},{"id":"layer-1","property":"opacity","at":[2]}])";
    // A drag's steps, each from where they were when it began.
    m = Done(m, L"{\"do\":\"keysMove\"," + both + L",\"shift\":0.5}", began);
    m = Done(m, L"{\"do\":\"keysMove\"," + both + L",\"shift\":1}", began);
    CHECK(KeysText(m, L"layer-1", L"x") == L"2=10 3=20 4=40 8=80" && KeysText(m, L"layer-1", L"opacity") == L"3=0.2 5=0.9");
    // Onto a key that stays: it takes its place; back again, that one is there again.
    MomentRef onto = Done(m, L"{\"do\":\"keysMove\"," + both + L",\"shift\":3}", began);
    CHECK(KeysText(onto, L"layer-1", L"x") == L"4=10 5=20 8=80" && KeysText(onto, L"layer-1", L"opacity") == L"5=0.2");
    onto = Done(onto, L"{\"do\":\"keysMove\"," + both + L",\"shift\":0}", began);
    CHECK(onto->scene.document == began->scene.document);
    // The start holds them back, and so does the end, for every track alike.
    CHECK(KeysText(Done(m, L"{\"do\":\"keysMove\"," + both + L",\"shift\":-5}", began), L"layer-1", L"x") == L"0=10 1=20 4=40 8=80");
    const std::wstring late = LR"("keys":[{"id":"layer-1","property":"x","at":[4,8]},{"id":"layer-1","property":"opacity","at":[2]}])";
    CHECK(KeysText(Done(m, L"{\"do\":\"keysMove\"," + late + L",\"shift\":10}", began), L"layer-1", L"x") == L"1=10 2=20 8=40 12=80");
    // Scaled about a moment, no farther than the timeline holds and no nearer than kKeyApart.
    const std::wstring xs = LR"("keys":[{"id":"layer-1","property":"x","at":[2,4,8]}])";
    CHECK(KeysText(Done(m, L"{\"do\":\"keysMove\"," + xs + L",\"scale\":0.5,\"pivot\":2}", began), L"layer-1", L"x") == L"1=10 2=20 3=40 5=80");
    CHECK(KeysText(Done(m, L"{\"do\":\"keysMove\"," + xs + L",\"scale\":5,\"pivot\":2}", began), L"layer-1", L"x") == L"1=10 2=20 5.3333=40 12=80");
    CHECK(KeysText(Done(m, L"{\"do\":\"keysMove\"," + xs + L",\"scale\":1e-9,\"pivot\":2}", began), L"layer-1", L"x") == L"1=10 2=20 2.001=40 2.003=80");
    // Values, within what the property takes, and only those that are numbers.
    const MomentRef up = Done(m, L"{\"do\":\"keysMove\"," + both + L",\"value\":0.95}", began);
    CHECK(KeysText(up, L"layer-1", L"x") == L"1=10.95 2=20.95 4=40 8=80" && KeysText(up, L"layer-1", L"opacity") == L"2=1 5=0.9");
    // What is not there, and what is no move.
    Refused(m, LR"({"do":"keysMove","keys":[{"id":"layer-1","property":"x","at":[3]}],"shift":1})", began);
    Refused(m, LR"({"do":"keysMove","keys":[{"id":"layer-1","property":"y","at":[1]}],"shift":1})", began);
    Refused(m, LR"({"do":"keysMove","keys":[{"id":"layer-1","property":"x","at":[1]}],"scale":0})", began);
    Refused(m, LR"({"do":"keysMove","keys":[],"shift":1})", began);
}

// How the curve runs from keys, set for several at once.
TEST(SceneKeysAreEased) {
    MomentRef m = Start();
    for (const wchar_t *e : {LR"({"do":"keySet","id":"layer-1","property":"x","at":0,"value":"0"})", LR"({"do":"keySet","id":"layer-1","property":"x","at":4,"value":"40"})",
                             LR"({"do":"keySet","id":"layer-1","property":"y","at":4,"value":"40"})"})
        m = Done(m, e);
    m = Done(m, LR"({"do":"keysEase","keys":[{"id":"layer-1","property":"x","at":[0,4]},{"id":"layer-1","property":"y","at":4}],"ease":"auto"})");
    sg::Document d = Read(m);
    CHECK(TrackOf(d, L"layer-1", L"x")->keys[0].ease == sg::Ease::Auto && TrackOf(d, L"layer-1", L"y")->keys[0].ease == sg::Ease::Auto);
    m = Done(m, LR"({"do":"keysEase","keys":[{"id":"layer-1","property":"x","at":[0]}],"ease":"bezier"})");
    d = Read(m);
    CHECK(TrackOf(d, L"layer-1", L"x")->keys[0].ease == sg::Ease::Bezier && TrackOf(d, L"layer-1", L"x")->keys[0].bezier[3] == 1.f);
    m = Done(m, LR"({"do":"keysEase","keys":[{"id":"layer-1","property":"x","at":[0]}],"ease":"bezier","bezier":"0.4 0 0.6 1"})");
    CHECK(TrackOf(Read(m), L"layer-1", L"x")->keys[0].bezier[0] == 0.4f);
    m = Done(m, LR"({"do":"keysEase","keys":[{"id":"layer-1","property":"x","at":[0,4]},{"id":"layer-1","property":"y","at":4}],"ease":"linear"})");
    CHECK(m->scene.document.find("ease") == std::string::npos && m->scene.document.find("bezier") == std::string::npos);
    // Control points as amounts take the place of the others, and stay where nothing else is asked for.
    m = Done(m, LR"({"do":"keySet","id":"layer-1","property":"x","at":0,"ease":"bezier","bezier":"0.4 0 0.6 1"})");
    m = Done(m, LR"({"do":"keySet","id":"layer-1","property":"x","at":0,"ease":"bezier","handles":"0.3 80 0.7 60"})");
    CHECK(m->scene.document.find("handles=\"0.3 80 0.7 60\"") != std::string::npos && m->scene.document.find("bezier=\"") == std::string::npos);
    m = Done(m, LR"({"do":"keysEase","keys":[{"id":"layer-1","property":"x","at":[0]}],"ease":"bezier"})");
    m = Done(m, LR"({"do":"keySet","id":"layer-1","property":"x","at":0,"value":"40"})");
    d = Read(m);
    CHECK((*TrackOf(d, L"layer-1", L"x")->keys[0].handles)[1] == 80 && std::abs(XOf(d, L"layer-1", 2) - (40 + 3 * (80 + 60) / 8.0)) < 1e-3);
    // Keys moved in time and value keep them.
    m = Done(m, LR"({"do":"keysMove","keys":[{"id":"layer-1","property":"x","at":[0,4]}],"shift":1,"scale":1.5,"value":7})", m);
    d = Read(m);
    CHECK(TrackOf(d, L"layer-1", L"x")->keys[0].value == L"47" && (*TrackOf(d, L"layer-1", L"x")->keys[0].handles)[3] == 60);
    // A key put between them cuts them in two, the curve as it was; one with an ease of its own goes on as that says.
    const double was[] = {XOf(d, L"layer-1", 1.5), XOf(d, L"layer-1", 2.2), XOf(d, L"layer-1", 4), XOf(d, L"layer-1", 6)};
    const std::wstring put = Format(L"{\"do\":\"keySet\",\"id\":\"layer-1\",\"property\":\"x\",\"at\":3,\"value\":\"%.4f\"", XOf(d, L"layer-1", 3));
    const sg::Document cut = Read(Done(m, put + L"}")), turned = Read(Done(m, put + L",\"ease\":\"step\"}"));
    CHECK(TrackOf(cut, L"layer-1", L"x")->keys.size() == 3 && TrackOf(cut, L"layer-1", L"x")->keys[1].handles);
    CHECK(std::abs(XOf(cut, L"layer-1", 1.5) - was[0]) < 2e-2 && std::abs(XOf(cut, L"layer-1", 2.2) - was[1]) < 2e-2 &&
          std::abs(XOf(cut, L"layer-1", 4) - was[2]) < 2e-2 && std::abs(XOf(cut, L"layer-1", 6) - was[3]) < 2e-2);
    CHECK(std::abs(XOf(turned, L"layer-1", 2.2) - was[1]) < 2e-2 && std::abs(XOf(turned, L"layer-1", 6) - XOf(turned, L"layer-1", 3)) < 1e-6);
    Refused(m, LR"({"do":"keySet","id":"layer-1","property":"x","at":1,"ease":"bezier","handles":"0.3 80 1.7 60"})");
    m = Done(m, LR"({"do":"keysEase","keys":[{"id":"layer-1","property":"x","at":[1]}],"ease":"smooth"})");
    CHECK(m->scene.document.find("handles") == std::string::npos);
    m = Done(m, LR"({"do":"keysMove","keys":[{"id":"layer-1","property":"x","at":[1]}],"shift":-1})", m);
    Refused(m, LR"({"do":"keysEase","keys":[{"id":"layer-1","property":"x","at":[0]}],"ease":"wobbly"})");
    Refused(m, LR"({"do":"keysEase","keys":[{"id":"layer-1","property":"x","at":[2]}],"ease":"auto"})");
}

// A loop that comes round to where it began is kept so by what is edited, and goes through its end without a corner; one
// that does not, and one nobody edits, stay as they are. What an edit leaves is worked out the same at every step of a
// drag.
TEST(SceneLoopsAreKeptSmooth) {
    const auto keyed = [](const MomentRef &m, const std::wstring &text, MomentRef before = nullptr, const MomentRef &last = nullptr) {
        const MomentRef now = last ? last : m, open = edit::LoopsOpened(now);
        const edit::Result r = Do(*open, text, before ? edit::LoopsOpened(before) : open);
        if (!r) std::printf("  refused: %ls\n", r.why.c_str());
        CHECK(r);
        const MomentRef kept = r ? edit::LoopsKept(r.moment, now, before ? before : now) : now;
        // What the edit wrote for the end is read back as automatic, and written the same again.
        const MomentRef again = edit::LoopsOpened(kept);
        CHECK(edit::LoopsKept(again, kept, kept)->scene.document == kept->scene.document);
        return kept;
    };
    const auto set = [](const wchar_t *property, double at, const wchar_t *value) {
        return Format(L"{\"do\":\"keySet\",\"id\":\"layer-1\",\"property\":\"%ls\",\"at\":%g,\"value\":\"%ls\",\"ease\":\"auto\"}", property, at, value);
    };
    const auto x = [](const MomentRef &m, double t) { return XOf(Read(m), L"layer-1", t); };
    // How fast x goes just before the end of the main timeline and just after it.
    const auto corner = [&](const MomentRef &m) {
        const double e = 1e-3;
        return std::abs((x(m, 12 + e) - x(m, 12)) / e - (x(m, 12 - 1e-6) - x(m, 12 - e)) / e);
    };
    MomentRef m = keyed(Start(), set(L"x", 0, L"0"));
    CHECK(KeysText(m, L"layer-1", L"x") == L"0=0");
    // The second key brings the one at the end.
    m = keyed(m, set(L"x", 4, L"100"));
    CHECK(KeysText(m, L"layer-1", L"x") == L"0=0 4=100 12=0");
    m = keyed(m, set(L"x", 8, L"-100"));
    CHECK(KeysText(m, L"layer-1", L"x") == L"0=0 4=100 8=-100 12=0" && m->scene.document.find("handles=") != std::string::npos);
    CHECK(corner(m) < 0.2 && x(m, 12.5) > 8);
    // The numbers the page draws it by (app/web/test/alltracks.test.mjs).
    CHECK(m->scene.document.find("handles=\"0.33333 33.33333 0.66667 0\"") != std::string::npos && m->scene.document.find("handles=\"0.33333 0 0.66667 -33.33333\"") != std::string::npos);
    // Without it, the curve stands still there.
    CHECK(std::abs(x(edit::LoopsOpened(m), 12.1) - x(edit::LoopsOpened(m), 12)) < 0.5);
    const MomentRef loop = m;
    // Either end set sets the other.
    m = keyed(m, set(L"x", 0, L"20"));
    CHECK(KeysText(m, L"layer-1", L"x") == L"0=20 4=100 8=-100 12=20" && corner(m) < 0.2);
    m = keyed(m, set(L"x", 12, L"-30"));
    CHECK(KeysText(m, L"layer-1", L"x") == L"0=-30 4=100 8=-100 12=-30" && corner(m) < 0.2);
    // And moved through a drag's steps, each from where the keys were when it began, back to what it was at last.
    for (const double by : {5.0, 12.5, 12.5, 0.0}) {
        const std::wstring up = Format(L"{\"do\":\"keysMove\",\"keys\":[{\"id\":\"layer-1\",\"property\":\"x\",\"at\":[12]}],\"shift\":0,\"value\":%g}", by);
        m = keyed(loop, up, loop, m);
        CHECK(KeysText(m, L"layer-1", L"x") == Format(L"0=%g 4=100 8=-100 12=%g", by, by));
    }
    CHECK(m->scene.document == loop->scene.document);
    // The key at the end dragged away is there still, however often the drag says so.
    for (int i = 0; i < 2; ++i) {
        m = keyed(loop, LR"({"do":"keysMove","keys":[{"id":"layer-1","property":"x","at":[12]}],"shift":-2})", loop, m);
        CHECK(KeysText(m, L"layer-1", L"x") == L"0=0 4=100 8=-100 10=0 12=0");
    }
    // Taken away alone it stays away, and the track is open from then on.
    m = keyed(loop, LR"({"do":"keyRemove","id":"layer-1","property":"x","at":12})");
    CHECK(KeysText(m, L"layer-1", L"x") == L"0=0 4=100 8=-100" && m->scene.document.find("handles=") == std::string::npos);
    m = keyed(m, set(L"x", 8, L"-50"));
    CHECK(KeysText(m, L"layer-1", L"x") == L"0=0 4=100 8=-50");
    // A key at the end with a value of its own, as a turn all the way round has, is left so.
    m = keyed(keyed(Start(), set(L"rotation", 0, L"0")), set(L"rotation", 12, L"360"));
    m = keyed(m, set(L"rotation", 6, L"90"));
    CHECK(KeysText(m, L"layer-1", L"rotation") == L"0=0 6=90 12=360");
    // A longer timeline takes the end along.
    m = keyed(loop, LR"({"do":"sceneLength","length":20})");
    CHECK(KeysText(m, L"layer-1", L"x") == L"0=0 4=100 8=-100 20=0");
    // So does a shorter one, the key at the end taken away with it.
    {
        edit::Result r = Do(*edit::LoopsOpened(loop), LR"({"do":"keyRemove","id":"layer-1","property":"x","at":12})");
        r = Do(*r.moment, LR"({"do":"sceneLength","length":9})");
        CHECK(r && KeysText(edit::LoopsKept(r.moment, loop, loop), L"layer-1", L"x") == L"0=0 4=100 8=-100 9=0");
    }
    // A handle of the last stretch: the first one goes on as steep as it comes in.
    m = keyed(loop, LR"({"do":"keySet","id":"layer-1","property":"x","at":8,"ease":"bezier","handles":"0.3 -40 0.7 -60"})");
    CHECK(corner(m) < 0.3 && std::abs((x(m, 12.001) - x(m, 12)) / 1e-3 - 50) < 0.5);
    // Another track is not touched by an edit that is not its own, nor is one whose ends only happen to meet.
    MomentRef old = Start();
    for (const auto &[at, value] : {std::pair{0., L"0"}, {4., L"100"}, {8., L"-100"}, {12., L"0"}}) old = Done(old, set(L"x", at, value));
    CHECK(edit::LoopsOpened(old) == old && edit::LoopsKept(old, old, old) == old);
    m = keyed(old, set(L"y", 3, L"5"));
    CHECK(KeysText(m, L"layer-1", L"y") == L"3=5" && m->scene.document.find("handles=") == std::string::npos);
    // In a clip that loops too; not in one played once, nor one that is played there and back.
    for (const auto &[repeat, kept] : {std::pair{L"loop", L"0=0 0.5=10 2=0"}, {L"once", L"0=0 0.5=10"}, {L"bounce", L"0=0 0.5=10"}}) {
        m = keyed(Start(), Format(LR"({"do":"clipAdd","values":{"length":2,"repeat":"%ls"}})", repeat));
        m = keyed(m, set(L"x", 0, L"0"));
        m = keyed(m, LR"({"do":"trackClip","id":"layer-1","property":"x","clip":"clip-1"})");
        m = keyed(m, set(L"x", 0.5, L"10"));
        CHECK(KeysText(m, L"layer-1", L"x") == kept);
    }
    // A colour comes round as well; its curve has no handles.
    m = Done(Start(), LR"({"do":"add","kind":"fill","color":"#FF0000"})");
    const auto color = [](double at, const wchar_t *c) { return Format(LR"({"do":"keySet","id":"fill-1","property":"color","at":%g,"value":"%ls","ease":"auto"})", at, c); };
    m = keyed(keyed(keyed(m, color(0, L"#FF0000")), color(3, L"#00FF00")), color(6, L"#0000FF"));
    CHECK(KeysText(m, L"fill-1", L"color") == L"0=#FF0000 3=#00FF00 6=#0000FF 12=#FF0000" && m->scene.document.find("handles=") == std::string::npos);
}

// Clips: added, set, taken away; tracks put in them and back, their keys where they were or spread over the new run;
// the main timeline's length. A clip has a name of the person's.
// A layer dragged on the stage with the playhead's moment (automatic keying): the key there changes, or one is made
// there from what its keys come to then, and the others stay; dragged without it, all its keys move together. In a clip,
// at the clip's own time.
TEST(SceneKeysAreSetByADragAtAMoment) {
    const app::scenedrag::Canvas canvas{3840, 2160, {}, [](const sg::Placed &) { return sg::Size{3840, 2160}; }};
    const auto dragged = [&](const MomentRef &on, const std::wstring &at, const MomentRef &before = nullptr, double to = 0.6) {
        json::Value v;
        CHECK(json::Parse(Format(LR"({"do":"drag","ids":["fill-1"],"from":[0.5,0.5],"to":[%g,0.5],"free":true)", to) + at + L"}", &v));
        const edit::Result r = edit::Apply(*on, v, {[](const scenedraft::Pixels &) { return Pixels(7); }, before, canvas});
        if (!r) std::printf("  refused: %ls\n", r.why.c_str());
        CHECK(r);
        return r ? r.moment : on;
    };
    // The keys of fill-1's x as they are, each time and value within a thousandth of what is expected.
    const auto keys = [&](const MomentRef &on, std::vector<std::array<double, 2>> want) {
        const sg::Document d = Read(on);
        const sg::Motion *x = TrackOf(d, L"fill-1", L"x");
        bool same = x && x->keys.size() == want.size();
        for (size_t i = 0; same && i < want.size(); ++i) same = std::abs(x->keys[i].at - want[i][0]) < 1e-3 && std::abs(std::stod(x->keys[i].value) - want[i][1]) < 1e-3;
        if (!same) std::printf("  keys: %ls\n", KeysText(on, L"fill-1", L"x").c_str());
        return same;
    };
    MomentRef m = Done(Start(), LR"({"do":"add","kind":"fill","color":"#FF0000"})");
    m = Done(m, LR"({"do":"set","id":"fill-1","values":{"x":100,"y":100,"width":400,"height":300}})");
    m = Done(m, LR"({"do":"keySet","id":"fill-1","property":"x","at":0,"value":"100","ease":"linear"})");
    m = Done(m, LR"({"do":"keySet","id":"fill-1","property":"x","at":4,"value":"500","ease":"linear"})");
    // All of them, by how far the drag goes.
    const sg::Document moved = Read(dragged(m, L""));
    const sg::Motion *whole = TrackOf(moved, L"fill-1", L"x");
    CHECK(whole && whole->keys.size() == 2);
    const double by = whole ? std::stod(whole->keys[0].value) - 100 : 0;
    CHECK(by > 1 && keys(dragged(m, L""), {{0, 100 + by}, {4, 500 + by}}));
    // One made at 2 s, where the keys come to 300, eased automatically; the one at 4 s changed alone.
    CHECK(keys(dragged(m, L",\"at\":2"), {{0, 100}, {2, 300 + by}, {4, 500}}));
    const sg::Document one = Read(dragged(m, L",\"at\":2"));
    const sg::Motion *made = TrackOf(one, L"fill-1", L"x");
    CHECK(made && made->keys.size() == 3 && made->keys[1].ease == sg::Ease::Auto);
    CHECK(keys(dragged(m, L",\"at\":4"), {{0, 100}, {4, 500 + by}}));
    // Into a stretch with handles, the key made cuts them in two, also where the step before made it already; moved
    // together, the keys keep them.
    {
        const MomentRef bulging = Done(m, LR"({"do":"keySet","id":"fill-1","property":"x","at":0,"ease":"bezier","handles":"0.3333 80 0.6667 80"})");
        const std::wstring at = L",\"at\":2";
        const MomentRef once = dragged(bulging, at, bulging), twice = dragged(once, at, bulging);
        CHECK(keys(once, {{0, 100}, {2, 360 + by}, {4, 500}}) && once->scene.document == twice->scene.document);
        const sg::Document cut = Read(once);
        const sg::Motion *x = TrackOf(cut, L"fill-1", L"x");
        CHECK(x && x->keys[0].handles && x->keys[1].handles && std::abs((*x->keys[0].handles)[1] - 40) < 0.1 && std::abs((*x->keys[1].handles)[3] - 40) < 0.1);
        CHECK(dragged(bulging, L"")->scene.document.find("handles=\"0.3333 80 0.6667 80\"") != std::string::npos);
    }
    // Sizes grow in proportion, and how far the handles of their keys reach with them.
    {
        MomentRef wide = Done(m, LR"({"do":"keySet","id":"fill-1","property":"width","at":0,"value":"400","ease":"bezier","handles":"0.3 100 0.7 -50"})");
        wide = Done(wide, LR"({"do":"keySet","id":"fill-1","property":"width","at":4,"value":"400","ease":"linear"})");
        json::Value v;
        CHECK(json::Parse(LR"({"do":"size","id":"fill-1","handle":"e","from":[0.5,0.5],"to":[0.6,0.5],"free":true})", &v));
        const edit::Result r = edit::Apply(*wide, v, {[](const scenedraft::Pixels &) { return Pixels(7); }, wide, canvas});
        CHECK(r);
        const sg::Document d = Read(r.moment);
        const sg::Motion *w = TrackOf(d, L"fill-1", L"width");
        const double grown = w ? std::stod(w->keys[0].value) / 400 : 0;
        CHECK(grown > 1.1 && w->keys[0].handles && std::abs((*w->keys[0].handles)[1] - 100 * grown) < 0.01 && std::abs((*w->keys[0].handles)[3] + 50 * grown) < 0.01 &&
              (*w->keys[0].handles)[0] == 0.3);
    }
    // In a clip of 2 s that loops, its keys spread from the 12 s of the main timeline to 0 and 2/3 s: 7 s into the scene
    // is 1 s into the clip, past the last key, where the value is 500.
    m = Done(m, LR"({"do":"clipAdd","values":{"length":2}})");
    m = Done(m, LR"({"do":"trackClip","id":"fill-1","property":"x","clip":"clip-1","fit":true})");
    CHECK(keys(dragged(m, L",\"at\":7"), {{0, 100}, {2 / 3., 500}, {1, 500 + by}}));
    // The steps of one gesture, as a drag on the stage makes them: each from the scene it began with.
    CHECK(keys(dragged(dragged(m, L",\"at\":7", m), L",\"at\":7", m, 0.55), {{0, 100}, {2 / 3., 500}, {1, 500 + by / 2}}));
}

// With a clip that follows an input open on the timeline, the keys along it are set where that is held on the stage, and
// those of the other tracks where the scene's time is.
TEST(SceneKeysAlongAnInputAreSetWhereItIsHeld) {
    const app::scenedrag::Canvas canvas{3840, 2160, {}, [](const sg::Placed &) { return sg::Size{3840, 2160}; }};
    const auto dragged = [&](const MomentRef &on, const std::wstring &more) {
        json::Value v;
        CHECK(json::Parse(LR"({"do":"drag","ids":["fill-1"],"from":[0.5,0.5],"to":[0.6,0.6],"free":true,"at":2)" + more + L"}", &v));
        const edit::Result r = edit::Apply(*on, v, {[](const scenedraft::Pixels &) { return Pixels(7); }, nullptr, canvas});
        CHECK(r);
        return Read(r ? r.moment : on);
    };
    MomentRef m = Done(Start(), LR"({"do":"add","kind":"fill","color":"#FF0000"})");
    for (const wchar_t *e : {LR"({"do":"set","id":"fill-1","values":{"x":100,"y":100,"width":400,"height":300}})", LR"({"do":"clipAdd","values":{"by":"clock.day"}})",
                             LR"({"do":"keySet","id":"fill-1","property":"x","at":0,"value":"100","ease":"linear"})", LR"({"do":"trackClip","id":"fill-1","property":"x","clip":"clip-1"})",
                             LR"({"do":"keySet","id":"fill-1","property":"x","at":1,"value":"500","ease":"linear"})", LR"({"do":"keySet","id":"fill-1","property":"y","at":0,"value":"100","ease":"linear"})"})
        m = Done(m, e);
    const auto counts = [](const sg::Document &d) {
        const sg::Motion *x = TrackOf(d, L"fill-1", L"x"), *y = TrackOf(d, L"fill-1", L"y");
        return std::pair<size_t, size_t>(x ? x->keys.size() : 0, y ? y->keys.size() : 0);
    };
    const sg::Document held = dragged(m, LR"(,"along":{"by":"clock.day","at":0.25})");
    const sg::Motion *x = TrackOf(held, L"fill-1", L"x"), *y = TrackOf(held, L"fill-1", L"y");
    CHECK(counts(held) == (std::pair<size_t, size_t>(3, 2)) && std::abs(x->keys[1].at - 0.25) < 1e-6 && std::abs(y->keys[1].at - 2) < 1e-6);
    CHECK(std::stod(x->keys[1].value) > 201 && std::stod(x->keys[0].value) == 100 && std::stod(x->keys[2].value) == 500);
    // Nothing held, or another input: all the keys along it move together.
    CHECK(counts(dragged(m, L"")) == (std::pair<size_t, size_t>(2, 2)) && counts(dragged(m, LR"(,"along":{"by":"wake","at":0.25})")) == (std::pair<size_t, size_t>(2, 2)));
}

// A stretch shaped by handles keeps its shape as its track goes into a clip and out of it, as the clip grows, follows the
// time of day and is taken away, and where a key is put in it on the clip's own time or by a drag while that is held.
TEST(SceneHandlesKeepTheirShapeThroughClips) {
    MomentRef m = Done(Start(), LR"({"do":"add","kind":"fill","color":"#FF0000"})");
    for (const wchar_t *e : {LR"({"do":"set","id":"fill-1","values":{"x":100,"y":100,"width":400,"height":300}})",
                             LR"({"do":"keySet","id":"fill-1","property":"x","at":0,"value":"100","ease":"bezier","handles":"0.2 80 0.7 -40"})", LR"({"do":"keySet","id":"fill-1","property":"x","at":6,"value":"100"})"})
        m = Done(m, e);
    // The value at parts of the way between its first key and its last, which are to be at `first` and `last`.
    const auto same = [&](const MomentRef &on, double first, double last) {
        const sg::Document d = Read(on), was = Read(m);
        const sg::Motion *x = TrackOf(d, L"fill-1", L"x"), *before = TrackOf(was, L"fill-1", L"x");
        bool ok = x && x->keys.size() >= 2 && std::abs(x->keys.front().at - first) < 1e-4 && std::abs(x->keys.back().at - last) < 1e-4;
        for (int i = 0; ok && i <= 50; ++i)
            ok = std::abs(sg::KeysValue(d, {}, *x, first + (last - first) * i / 50, 1)[0] - sg::KeysValue(was, {}, *before, 6 * i / 50.0, 1)[0]) < 0.01;
        if (!ok) std::printf("  keys: %ls\n", KeysText(on, L"fill-1", L"x").c_str());
        return ok;
    };
    // It leaves its value and comes back between keys of the same one.
    CHECK(std::abs(sg::KeysValue(Read(m), {}, *TrackOf(Read(m), L"fill-1", L"x"), 2, 1)[0] - 100) > 5);
    const MomentRef clips = Done(m, LR"({"do":"clipAdd","values":{"length":8}})");
    CHECK(same(Done(clips, LR"({"do":"trackClip","id":"fill-1","property":"x","clip":"clip-1"})"), 0, 6));
    const MomentRef in = Done(clips, LR"({"do":"trackClip","id":"fill-1","property":"x","clip":"clip-1","fit":true})");
    CHECK(same(in, 0, 4));
    CHECK(same(Done(in, LR"({"do":"keysMove","keys":[{"id":"fill-1","property":"x","at":[0,4]}],"shift":1,"scale":0.5,"pivot":0})"), 1, 3));
    const MomentRef longer = Done(in, LR"({"do":"clipSet","clip":"clip-1","values":{"length":20},"fit":true})");
    CHECK(same(longer, 0, 10) && same(Done(longer, LR"({"do":"clipRemove","clip":"clip-1","fit":true})"), 0, 6));
    const MomentRef day = Done(in, LR"({"do":"clipSet","clip":"clip-1","values":{"by":"clock.day"},"fit":true})");
    CHECK(same(day, 0, 0.5));
    for (const double at : {0.05, 0.2, 0.41}) {
        const sg::Document d = Read(day);
        const double value = sg::KeysValue(d, {}, *TrackOf(d, L"fill-1", L"x"), at, 1)[0];
        const MomentRef cut = Done(day, Format(LR"({"do":"keySet","id":"fill-1","property":"x","at":%g,"value":"%.5f"})", at, value));
        CHECK(same(cut, 0, 0.5) && TrackOf(Read(cut), L"fill-1", L"x")->keys.size() == 3);
    }
    // Dragged on the stage by next to nothing, with the time of day held.
    const app::scenedrag::Canvas canvas{3840, 2160, {}, [](const sg::Placed &) { return sg::Size{3840, 2160}; }};
    json::Value v;
    CHECK(json::Parse(LR"({"do":"drag","ids":["fill-1"],"from":[0.5,0.5],"to":[0.5000001,0.5],"free":true,"at":2,"along":{"by":"clock.day","at":0.2}})", &v));
    const edit::Result r = edit::Apply(*day, v, {[](const scenedraft::Pixels &) { return Pixels(7); }, nullptr, canvas});
    CHECK(r && same(r.moment, 0, 0.5) && TrackOf(Read(r.moment), L"fill-1", L"x")->keys.size() == 3);
}

// How much of an effect shows is keyed as any value is: through handles, in a clip, cut by a key put between, and moved
// up no farther than all of it.
TEST(SceneMixIsKeyedLikeAnyValue) {
    MomentRef m = Done(Start(), LR"({"do":"add","kind":"fill","color":"#FF0000"})");
    for (const wchar_t *e : {LR"({"do":"effectAdd","id":"fill-1","type":"glow"})", LR"({"do":"clipAdd","values":{"length":4}})",
                             LR"({"do":"keySet","id":"fill-1","property":"glow-1.mix","at":0,"value":"0.2","ease":"bezier","handles":"0.3333 0.4 0.6667 0.4"})",
                             LR"({"do":"keySet","id":"fill-1","property":"glow-1.mix","at":4,"value":"0.2"})", LR"({"do":"trackClip","id":"fill-1","property":"glow-1.mix","clip":"clip-1"})"})
        m = Done(m, e);
    const auto shown = [](const MomentRef &on, double at) {
        const sg::Document d = Read(on);
        const sg::Motion *t = TrackOf(d, L"fill-1", L"glow-1.mix");
        return t ? sg::KeysValue(d, {}, *t, at, 1)[0] : -1.;
    };
    CHECK(TrackOf(Read(m), L"fill-1", L"glow-1.mix")->clip == L"clip-1" && std::abs(shown(m, 2) - 0.5) < 1e-3);
    const MomentRef cut = Done(m, Format(LR"({"do":"keySet","id":"fill-1","property":"glow-1.mix","at":1,"value":"%.6f"})", shown(m, 1)));
    CHECK(TrackOf(Read(cut), L"fill-1", L"glow-1.mix")->keys.size() == 3);
    for (int i = 0; i <= 40; ++i) CHECK(std::abs(shown(cut, i / 10.0) - shown(m, i / 10.0)) < 1e-3);
    const MomentRef up = Done(m, LR"({"do":"keysMove","keys":[{"id":"fill-1","property":"glow-1.mix","at":[0]}],"value":3})");
    CHECK(KeysText(up, L"fill-1", L"glow-1.mix") == L"0=1 4=0.2");
}

// The runs of clips are where clipruns.h says they are, which the timeline draws them by.
TEST(SceneClipsRunWhenTheTimelineSaysTheyDo) {
    json::Value table;
    CHECK(json::Parse(FromUtf8(kClipRuns), &table) && table.size() > 0);
    for (size_t i = 0; i < table.size(); ++i) {
        const json::Value &c = table[i];
        std::string clip = "<clip";
        for (const wchar_t *name : {L"id", L"length", L"repeat", L"delay", L"gap", L"seed"})
            if (!c[name].Str().empty()) clip += " " + ToUtf8(name) + "=\"" + ToUtf8(c[name].Str()) + "\"";
        const sg::Document d = Read(R"(<?xml version="1.0" encoding="utf-8"?><scene format="3" name="Runs" width="100" height="100" length="12"><clips>)" + clip +
                                    R"(/></clips><assets><image id="a" file="a.png"/></assets><layer id="l" source="a"><keys property="x" clip=")" + ToUtf8(c[L"id"].Str()) +
                                    R"("><key at="0" value="0"/></keys></layer></scene>)");
        if (d.nodes.empty()) continue;
        const double length = std::stod(c[L"length"].Str());
        const bool bounce = c[L"repeat"].Str() == L"bounce", rests = !c[L"gap"].Str().empty();
        size_t wrong = 0;
        for (double t = 0.0005; t < 60; t += 0.0071) {
            double start = -1;
            for (size_t n = 0; n < c[L"starts"].size(); ++n)
                if (c[L"starts"][n].Num() <= t) start = c[L"starts"][n].Num();
            const double u = start < 0 ? 0 : t - start;
            double want = bounce && u > length ? std::max(0.0, 2 * length - u) : u;
            if (want > length) want = rests ? 0 : length;
            double along = -1;
            // The table's moments are to a millionth.
            if (!sg::KeysAlong(d, L"l", d.nodes[0].motions, 0, t, &along) || std::abs(along - want) > 2e-6) ++wrong;
        }
        if (wrong) std::printf("  %ls: elsewhere at %zu moments\n", c[L"id"].Str().c_str(), wrong);
        CHECK(!wrong);
    }
}

// An input read and set by its name, as the stage holds one for a clip that follows it.
TEST(SceneInputsAreSetByName) {
    sg::Inputs in;
    for (const wchar_t *name : {L"clock.day", L"wake", L"battery.level", L"media.progress", L"audio.level", L"audio.bass", L"audio.mid", L"audio.treble"}) {
        sg::SetInputNumber(&in, name, 0.375);
        bool known = false;
        CHECK(sg::InputNumber(in, name, &known) == 0.375 && known);
    }
    sg::SetInputNumber(&in, L"date.month", 4);
    CHECK(sg::InputNumber(in, L"date.month") == 4);
    sg::SetInputNumber(&in, L"no.such", 1);
    bool known = true;
    sg::InputNumber(in, L"no.such", &known);
    CHECK(!known);
}

TEST(SceneTracksFollowClipsAndTheMainTimeline) {
    MomentRef m = Start();
    for (const wchar_t *e : {LR"({"do":"keySet","id":"layer-1","property":"x","at":0,"value":"0"})", LR"({"do":"keySet","id":"layer-1","property":"x","at":0.3,"value":"30"})",
                             LR"({"do":"keySet","id":"layer-1","property":"opacity","at":0,"value":"1"})",
                             LR"({"do":"keySet","id":"layer-1","property":"opacity","at":12,"value":"0"})"})
        m = Done(m, e);
    const edit::Result added = Do(*m, LR"({"do":"clipAdd","values":{"length":0.3,"repeat":"once","gap":"2-4"}})");
    CHECK(added && added.made == std::vector<std::wstring>{L"clip-1"});
    m = added.moment;
    m = Done(m, LR"({"do":"rename","id":"clip-1","name":"眨眼"})");
    CHECK(m->names.at(L"clip-1") == L"眨眼");
    // Into the clip as they are; the opacity's last key is past its end, unless spread over it.
    m = Done(m, LR"({"do":"trackClip","id":"layer-1","property":"x","clip":"clip-1"})");
    CHECK(TrackOf(Read(m), L"layer-1", L"x")->clip == L"clip-1" && KeysText(m, L"layer-1", L"x") == L"0=0 0.3=30");
    CHECK(Refused(m, LR"({"do":"trackClip","id":"layer-1","property":"opacity","clip":"clip-1"})").find(L"0.3") != std::wstring::npos);
    m = Done(m, LR"({"do":"trackClip","id":"layer-1","property":"opacity","clip":"clip-1","fit":true})");
    CHECK(KeysText(m, L"layer-1", L"opacity") == L"0=1 0.3=0");
    // Both rest and run together, as the clip says.
    const sg::Document d = Read(m);
    for (const double t : {0.1, 2.2, 3.15, 5.07, 9.3})
        CHECK(std::abs(XOf(d, L"layer-1", t) / 30 - (1 - OpacityOf(d, L"layer-1", t))) < 1e-4);
    // Longer, it spreads them when asked; following the time of day, too.
    CHECK(KeysText(Done(m, LR"({"do":"clipSet","clip":"clip-1","values":{"length":0.6},"fit":true})"), L"layer-1", L"x") == L"0=0 0.6=30");
    CHECK(KeysText(Done(m, LR"({"do":"clipSet","clip":"clip-1","values":{"length":0.6}})"), L"layer-1", L"x") == L"0=0 0.3=30");
    Refused(m, LR"({"do":"clipSet","clip":"clip-1","values":{"length":0.2}})");
    const MomentRef day = Done(m, LR"({"do":"clipSet","clip":"clip-1","values":{"by":"clock.day"},"fit":true})");
    const sg::Document dd = Read(day);
    CHECK(dd.clips[0].by == L"clock.day" && dd.clips[0].length == 0 && dd.clips[0].gapMax == 0 && KeysText(dd, L"layer-1", L"x") == L"0=0 1=30");
    Refused(m, LR"({"do":"clipSet","clip":"clip-1","values":{"id":"me"}})");
    Refused(m, LR"({"do":"clipSet","clip":"clip-2","values":{"length":1}})");
    // Taken away, its tracks are on the main timeline again; and the clips with it.
    const MomentRef gone = Done(m, LR"({"do":"clipRemove","clip":"clip-1"})");
    CHECK(gone->scene.document.find("clip") == std::string::npos && KeysText(gone, L"layer-1", L"x") == L"0=0 0.3=30" && !gone->names.count(L"clip-1"));
    CHECK(KeysText(Done(m, LR"({"do":"clipRemove","clip":"clip-1","fit":true})"), L"layer-1", L"x") == L"0=0 12=30");
    // Back on the main timeline from the clip, and a track of its own going there.
    CHECK(TrackOf(Read(Done(m, LR"({"do":"trackClip","id":"layer-1","property":"x","clip":""})")), L"layer-1", L"x")->clip.empty());
    const MomentRef own = Done(Start(), LR"({"do":"motionAdd","id":"layer-1","motion":{"kind":"keys","property":"y","duration":2,"repeat":"bounce","keys":[{"at":0,"value":0},{"at":2,"value":5}]}})");
    const sg::Document mainly = Read(Done(own, LR"({"do":"trackClip","id":"layer-1","property":"y","clip":"","fit":true})"));
    const sg::Motion *main = TrackOf(mainly, L"layer-1", L"y");
    CHECK(main && main->duration == 0 && main->repeat == sg::Repeat::Loop && main->keys[1].at == 12);

    // The main timeline's length, its keys where they are or spread over it.
    m = Done(Start(), LR"({"do":"keySet","id":"layer-1","property":"x","at":6,"value":"1"})");
    m = Done(m, LR"({"do":"keySet","id":"layer-1","property":"x","at":12,"value":"2"})");
    CHECK(Refused(m, LR"({"do":"sceneLength","length":8})").find(L"8") != std::wstring::npos);
    const MomentRef longer = Done(m, LR"({"do":"sceneLength","length":20})");
    CHECK(Read(longer).length == 20 && KeysText(longer, L"layer-1", L"x") == L"6=1 12=2");
    CHECK(KeysText(Done(m, LR"({"do":"sceneLength","length":8,"fit":true})"), L"layer-1", L"x") == L"4=1 8=2");
    Refused(m, LR"({"do":"sceneLength","length":0.01})");
    Refused(m, LR"({"do":"sceneLength"})");
    // The moment of the still picture.
    CHECK(Read(Done(m, LR"({"do":"sceneStill","still":3.5})")).still == 3.5);
    Refused(m, LR"({"do":"sceneStill","still":-1})");
    Refused(m, LR"({"do":"sceneStill"})");

    // What the page is told of it.
    json::Writer w;
    w.BeginObject();
    edit::Write(w, *added.moment, [](const std::wstring &, int *width, int *height) { return *width = 8, *height = 4, true; });
    w.EndObject();
    json::Value v;
    CHECK(json::Parse(w.text(), &v) && v[L"length"].Num() == 12 && v[L"still"].Num() == 0 && v[L"clips"].size() == 1);
    CHECK(v[L"clips"][0][L"id"].Str() == L"clip-1" && v[L"clips"][0][L"length"].Str() == L"0.3" && v[L"clips"][0][L"gap"].Str() == L"2-4" && v[L"clips"][0][L"name"].Str().empty());
}

// Additive tracks: added with nothing to add, or with keys; weighed, by a number or by keys of their weight; taken
// away with what moves their weight. What adds can take away as much as the property's whole range.
TEST(SceneAdditiveTracks) {
    MomentRef m = Start();
    const edit::Result added = Do(*m, LR"({"do":"trackAdd","id":"layer-1","property":"opacity","weight":0.5,"keys":[{"at":0,"value":"0"},{"at":3,"value":"-0.8","ease":"auto"},{"at":6,"value":"0"}]})");
    CHECK(added && added.made == std::vector<std::wstring>{L"track-1"});
    m = added.moment;
    CHECK(KeysText(m, L"layer-1", L"opacity", L"track-1") == L"0=0 3=-0.8 6=0" && TrackOf(Read(m), L"layer-1", L"opacity", L"track-1")->weight == L"0.5");
    CHECK(std::abs(OpacityOf(Read(m), L"layer-1", 3) - 0.6) < 1e-4);
    // One with nothing in it yet; a key of it set as any other.
    const edit::Result empty = Do(*m, LR"({"do":"trackAdd","id":"layer-1","property":"x"})");
    CHECK(empty && empty.made == std::vector<std::wstring>{L"track-2"} && KeysText(empty.moment, L"layer-1", L"x", L"track-2") == L"0=0");
    m = Done(empty.moment, LR"({"do":"keySet","id":"layer-1","property":"x","track":"track-2","at":2,"value":"15"})");
    CHECK(KeysText(m, L"layer-1", L"x", L"track-2") == L"0=0 2=15");
    // Its weight, written and moved by keys of its own.
    m = Done(m, LR"({"do":"trackSet","id":"layer-1","property":"opacity","track":"track-1","values":{"weight":0.25}})");
    CHECK(TrackOf(Read(m), L"layer-1", L"opacity", L"track-1")->weight == L"0.25");
    Refused(m, LR"({"do":"trackSet","id":"layer-1","property":"opacity","track":"track-1","values":{"weight":2}})");
    Refused(m, LR"({"do":"trackSet","id":"layer-1","property":"opacity","track":"track-1","values":{"add":"false"}})");
    m = Done(m, LR"({"do":"keySet","id":"layer-1","property":"track-1.weight","at":1,"value":"1"})");
    CHECK(KeysText(m, L"layer-1", L"track-1.weight") == L"1=1");
    // Not of a colour, nor added to a weight.
    Refused(m, LR"({"do":"trackAdd","id":"layer-1","property":"track-1.weight"})");
    const MomentRef fill = Done(Start(), LR"({"do":"add","kind":"fill","color":"#102030"})");
    Refused(fill, LR"({"do":"trackAdd","id":"fill-1","property":"color"})");
    // Its last key taken, it goes, and what moved its weight with it; or taken away at once.
    MomentRef less = Done(m, LR"({"do":"keyRemove","id":"layer-1","property":"opacity","track":"track-1","at":[0,3,6]})");
    CHECK(KeysText(less, L"layer-1", L"opacity", L"track-1") == L"none" && KeysText(less, L"layer-1", L"track-1.weight") == L"none");
    less = Done(m, LR"({"do":"trackRemove","id":"layer-1","property":"opacity","track":"track-1"})");
    CHECK(KeysText(less, L"layer-1", L"opacity", L"track-1") == L"none" && KeysText(less, L"layer-1", L"track-1.weight") == L"none");
    less = Done(less, LR"({"do":"trackRemove","id":"layer-1","property":"x","track":"track-2"})");
    CHECK(less->scene.document == Start()->scene.document);
    Refused(less, LR"({"do":"trackRemove","id":"layer-1","property":"x","track":"track-2"})");
    // An additive key may lie below nothing by as much as the property's range, and no more.
    Refused(Start(), LR"({"do":"trackAdd","id":"layer-1","property":"opacity","keys":[{"at":0,"value":"-1.5"}]})");
    sg::Document d;
    CHECK(sg::Parse("<scene format=\"3\" name=\"t\"><fill color=\"#000000\"><keys property=\"opacity\" add=\"true\"><key at=\"0\" value=\"-1\"/></keys></fill></scene>",
                    sg::Mode::Package, &d, nullptr));
    CHECK(!sg::Parse("<scene format=\"3\" name=\"t\"><fill color=\"#000000\"><keys property=\"opacity\"><key at=\"0\" value=\"-1\"/></keys></fill></scene>",
                     sg::Mode::Package, &d, nullptr));
}

// What moves a property without keys made keys in one step, moving it as it moved: a drive as keys along its input; waves
// and wanders as keys over the main timeline that come round at its end, setting the property or added to what does.
TEST(SceneMotionsAreMadeKeys) {
    // A wave that fits the main timeline three times over, made keys that set x.
    MomentRef m = Done(Start(), LR"({"do":"set","id":"layer-1","values":{"x":100}})");
    m = Done(m, LR"({"do":"motionAdd","id":"layer-1","motion":{"kind":"wave","property":"x","amplitude":30,"period":4,"phase":0.1}})");
    const sg::Document waved = Read(m);
    MomentRef baked = Done(m, LR"({"do":"bake","id":"layer-1","property":"x"})");
    sg::Document d = Read(baked);
    const sg::Motion *x = TrackOf(d, L"layer-1", L"x");
    CHECK(x && !x->add && d.nodes[0].motions.size() == 1 && x->keys.size() >= 5 && x->keys.size() < 20 && x->keys.front().at == 0 && x->keys.back().at == 12);
    double worst = 0;
    for (double t = 0; t < 24; t += 0.01) worst = std::max(worst, std::abs(XOf(d, L"layer-1", t) - XOf(waved, L"layer-1", t)));
    CHECK(worst < 0.5);
    std::printf("  a wave of 30 made %zu keys, at most %.3f off\n", x ? x->keys.size() : 0, worst);
    // Over keys that set it, the wave is added; the keys stay as they were.
    MomentRef keyed = Done(m, LR"({"do":"keySet","id":"layer-1","property":"x","at":0,"value":"100","ease":"auto"})");
    keyed = Done(keyed, LR"({"do":"keySet","id":"layer-1","property":"x","at":6,"value":"300"})");
    keyed = Done(keyed, LR"({"do":"keySet","id":"layer-1","property":"x","at":12,"value":"100"})");
    const sg::Document both = Read(keyed);
    const edit::Result over = Do(*keyed, LR"({"do":"bake","id":"layer-1","property":"x"})");
    CHECK(over && over.made.size() == 1);
    d = Read(over.moment);
    CHECK(KeysText(d, L"layer-1", L"x") == KeysText(both, L"layer-1", L"x") && TrackOf(d, L"layer-1", L"x", over.made[0]));
    worst = 0;
    for (double t = 0; t < 12; t += 0.01) worst = std::max(worst, std::abs(XOf(d, L"layer-1", t) - XOf(both, L"layer-1", t)));
    CHECK(worst < 0.5);
    // A wave that does not fit is made to, a whole number of times; a wander comes round to how it began. Both end where
    // they began.
    m = Done(Start(), LR"({"do":"motionAdd","id":"layer-1","motion":{"kind":"wander","property":"y","amplitude":8,"period":2}})");
    m = Done(m, LR"({"do":"motionAdd","id":"layer-1","motion":{"kind":"wave","property":"rotation","amplitude":5,"period":5}})");
    m = Done(m, LR"({"do":"motionAdd","id":"layer-1","motion":{"kind":"wander","property":"rotation","amplitude":8,"period":2}})");
    const sg::Document wandered = Read(m);
    baked = Done(m, LR"({"do":"bake","id":"layer-1","property":"rotation"})");
    d = Read(baked);
    const sg::Motion *turn = TrackOf(d, L"layer-1", L"rotation");
    CHECK(turn && d.nodes[0].motions.size() == 2 && d.nodes[0].motions[1].property == L"rotation" && turn->keys.front().value == turn->keys.back().value);
    // The wander of another property is as it was.
    const auto yOf = [](const sg::Document &doc, double t) {
        const sg::Frame f = At(doc, t);
        return Find(f.nodes, L"layer-1")->y;
    };
    const auto turnOf = [](const sg::Document &doc, double t) {
        const sg::Frame f = At(doc, t);
        return Find(f.nodes, L"layer-1")->rotation;
    };
    for (const double t : {0.5, 3.3, 9.1}) CHECK(yOf(d, t) == yOf(wandered, t));
    // Before the fade, as the wander was with a wave of 6 s.
    MomentRef six = Done(m, LR"({"do":"motionSet","id":"layer-1","at":1,"motion":{"kind":"wave","property":"rotation","amplitude":5,"period":6}})");
    worst = 0;
    for (double t = 0; t < 9.9; t += 0.01) worst = std::max(worst, (double)std::abs(turnOf(d, t) - turnOf(Read(six), t)));
    CHECK(worst < 0.15);
    // A drive: the same line, as keys along its input.
    m = Done(Start(), LR"({"do":"motionAdd","id":"layer-1","motion":{"kind":"drive","property":"opacity","by":"audio.bass","from":0.2,"to":0.9,"range":"0.1 0.6","smoothing":0.3}})");
    baked = Done(m, LR"({"do":"bake","id":"layer-1","property":"opacity"})");
    const sg::Document curved = Read(baked);
    const sg::Motion *curve = TrackOf(curved, L"layer-1", L"opacity");
    CHECK(curve && curve->by == L"audio.bass" && curve->smoothing == 0.3 && KeysText(baked, L"layer-1", L"opacity") == L"0.1=0.2 0.6=0.9");
    for (const double bass : {0.0, 0.2, 0.35, 0.7}) {
        sg::Inputs in;
        in.audioSmoothed[0] = in.audioSmoothed[1] = in.audio = {bass, bass, bass, bass};
        const sg::Document was = Read(m), now = Read(baked);
        const sg::Frame fa = sg::Evaluate(was, {}, in), fb = sg::Evaluate(now, {}, in);
        const double a = Find(fa.nodes, L"layer-1")->opacity, b = Find(fb.nodes, L"layer-1")->opacity;
        CHECK(std::abs(a - b) < 1e-5);
    }
    // Nothing to make keys of.
    Refused(Start(), LR"({"do":"bake","id":"layer-1","property":"x"})");
    Refused(baked, LR"({"do":"bake","id":"layer-1","property":"opacity"})");
}

// A wander's path and a run's rests come from what they move, the property and how many motions of it come first,
// not from where they are among all motions or all layers: adding or taking away a motion of another property, or
// another layer, leaves them to the bit; taking away a later motion of the same property leaves an earlier one too.
TEST(SceneRandomMotionsKeepTheirPathsWhateverIsAddedBesideThem) {
    const auto scene = [](const std::string &before, const std::string &layer, const std::string &camera) {
        return Read("<scene format=\"3\" name=\"t\" width=\"1920\" height=\"1080\">" + before + "<fill id=\"fill-1\" color=\"#102030\" x=\"100\" y=\"100\" "
                    "width=\"300\" height=\"200\">" + layer + "</fill><camera>" + camera + "</camera></scene>");
    };
    const std::string wander = "<wander property=\"x\" amplitude=\"40\" period=\"1.7\"/>",
                      rests = "<keys property=\"opacity\" duration=\"0.5\" gap=\"1-3\"><key at=\"0\" value=\"1\"/><key at=\"0.5\" value=\"0.2\"/></keys>",
                      zoom = "<wander property=\"scale\" amplitude=\"0.1\" period=\"3\"/>";
    const sg::Document alone = scene("", wander + rests, zoom);
    const std::vector<sg::Document> beside{
        scene("", "<wave property=\"y\" amplitude=\"5\" period=\"2\"/><wander property=\"rotation\" amplitude=\"4\" period=\"1\"/>" + wander +
                      "<keys property=\"y\" duration=\"2\" gap=\"0.5-4\"><key at=\"0\" value=\"0\"/><key at=\"2\" value=\"9\"/></keys>" + rests,
              "<wander property=\"x\" amplitude=\"9\" period=\"2\"/>" + zoom),
        scene("<fill id=\"fill-0\" color=\"#000000\"><wander property=\"x\" amplitude=\"3\" period=\"1\"/></fill>", wander + rests, zoom),
        scene("", wander + rests + "<wander property=\"x\" amplitude=\"7\" period=\"0.8\"/>", zoom + "<wander property=\"scale\" amplitude=\"0.2\" period=\"5\"/>"),
    };
    const auto own = [](const sg::Document &d, double t) {
        const sg::Frame f = At(d, t);
        const sg::Placed *p = Find(f.nodes, L"fill-1");
        return std::array<float, 2>{p->x, p->opacity};
    };
    int moved = 0;
    for (double t = 0; t < 30; t += 0.037) {
        const auto a = own(alone, t);
        moved += a[0] != own(alone, 0)[0];
        CHECK(own(beside[0], t) == a && own(beside[1], t) == a);
        CHECK(At(beside[0], t).cameraScale == At(alone, t).cameraScale && At(beside[1], t).cameraScale == At(alone, t).cameraScale);
    }
    CHECK(moved > 700);
    // Taking the later wander of x away leaves the earlier one's path.
    sg::Document fewer = beside[2];
    fewer.nodes[0].motions.pop_back();
    fewer.camera.pop_back();
    for (double t = 0; t < 30; t += 0.037) CHECK(own(fewer, t) == own(alone, t) && At(fewer, t).cameraScale == At(alone, t).cameraScale);
}

// Each limit with its own reason: keys on a track, keys in the scene, motions of a bone and of the camera, clips.
TEST(SceneKeysKeepTheirLimits) {
    std::set<std::wstring> reasons;
    // A track full.
    std::string keys;
    for (size_t i = 0; i < sg::kMaxKeys; ++i) keys += Narrow(L"<key at=\"%.2f\" value=\"%zu\"/>", i * 0.04, i);
    auto full = std::make_shared<Moment>(*Start());
    full->scene.document = sg::Write(Read(
        "<scene format=\"3\" name=\"Sea\" width=\"1920\" height=\"1080\"><assets><image id=\"image-1\" file=\"pictures/image-1.png\"/></assets>"
        "<layer id=\"layer-1\" source=\"image-1\" full=\"true\"><keys property=\"x\">" + keys + "</keys></layer></scene>"));
    reasons.insert(Refused(full, LR"({"do":"keySet","id":"layer-1","property":"x","at":11.5,"value":"1"})"));
    CHECK(Done(full, LR"({"do":"keySet","id":"layer-1","property":"x","at":0.04,"value":"7"})"));
    // The scene full: 32 tracks of 256 keys, on layers of their own.
    std::string body;
    for (int n = 1; n <= 32; ++n) body += "<fill id=\"fill-" + std::to_string(n) + "\" color=\"#000000\"><keys property=\"x\">" + keys + "</keys></fill>";
    auto all = std::make_shared<Moment>(*Start());
    all->scene.document = sg::Write(Read("<scene format=\"3\" name=\"Sea\" width=\"1920\" height=\"1080\"><assets><image id=\"image-1\" file=\"pictures/image-1.png\"/></assets>"
                                         "<layer id=\"layer-1\" source=\"image-1\" full=\"true\"/>" + body + "</scene>"));
    reasons.insert(Refused(all, LR"({"do":"keySet","id":"layer-1","property":"y","at":1,"value":"1"})"));
    reasons.insert(Refused(all, LR"({"do":"trackAdd","id":"layer-1","property":"y"})"));
    // Motions of a bone and of the camera, as of a layer.
    MomentRef bone = WithBones(), camera = Start();
    for (size_t i = 0; i < sg::kMaxMotionsPerNode; ++i) {
        bone = Done(bone, LR"({"do":"trackAdd","id":"layer-1/red-1","property":"rotation"})");
        camera = Done(camera, LR"({"do":"trackAdd","property":"x"})");
    }
    const std::wstring motions = Refused(bone, LR"({"do":"trackAdd","id":"layer-1/red-1","property":"rotation"})");
    reasons.insert(motions);
    CHECK(Refused(camera, LR"({"do":"trackAdd","property":"x"})") == motions);
    // Clips.
    MomentRef clips = Start();
    for (size_t i = 0; i < sg::kMaxClips; ++i) clips = Done(clips, LR"({"do":"clipAdd","values":{"length":1}})");
    reasons.insert(Refused(clips, LR"({"do":"clipAdd","values":{"length":1}})"));
    for (const std::wstring &r : reasons) std::printf("  %s\n", ToUtf8(r).c_str());
    CHECK(reasons.size() == 4);
}

// Every keyframe edit, one step each and a drag of several steps one step too, undone to the byte and done again.
TEST(SceneKeyEditsAreUndoneToTheByte) {
    const projectbox::Box box;
    projectbox::Page page;
    CHECK(page.New(box.file, L"Harbour") && page.Animate());
    std::vector<std::string> states{page.Now()}, scenes{page.projects.now().animation->scene.document};
    int gesture = 0;
    const auto step = [&](const std::wstring &edits) {
        const bool ok = page.Edit(edits, ++gesture);
        if (!ok) std::printf("  refused: %ls: %ls\n", edits.c_str(), page.why.c_str());
        CHECK(ok);
        states.push_back(page.Now());
        scenes.push_back(page.projects.now().animation->scene.document);
    };
    step(LR"({"do":"effectAdd","id":"layer-1","type":"bend"})");
    step(LR"({"do":"keySet","id":"layer-1","property":"x","at":0,"value":"0"},{"do":"keySet","id":"layer-1","property":"x","at":3,"value":"50","ease":"auto"})");
    step(LR"({"do":"keySet","id":"layer-1","property":"bend-1.strength","at":1,"value":"0.4"})");
    step(LR"({"do":"keySet","id":"layer-1","property":"x","at":3,"value":"60"})");
    // A drag of three steps.
    ++gesture;
    for (const wchar_t *shift : {L"0.2", L"0.7", L"1.1"}) {
        CHECK(page.Edit(LR"({"do":"keysMove","keys":[{"id":"layer-1","property":"x","at":[3]},{"id":"layer-1","property":"bend-1.strength","at":[1]}],"shift":)" +
                            std::wstring(shift) + L"}",
                        gesture));
    }
    states.push_back(page.Now());
    scenes.push_back(page.projects.now().animation->scene.document);
    CHECK(KeysText(Read(scenes.back()), L"layer-1", L"x") == L"0=0 4.1=60");
    step(LR"({"do":"keysEase","keys":[{"id":"layer-1","property":"x","at":[0,4.1]}],"ease":"smooth"})");
    step(LR"({"do":"clipAdd","values":{"length":3,"gap":"1-3"}})");
    step(LR"({"do":"trackClip","id":"layer-1","property":"bend-1.strength","clip":"clip-1"})");
    step(LR"({"do":"clipSet","clip":"clip-1","values":{"length":4.5},"fit":true})");
    step(LR"({"do":"trackAdd","id":"layer-1","property":"rotation","keys":[{"at":0,"value":"0"},{"at":6,"value":"10"}]})");
    step(LR"({"do":"trackSet","id":"layer-1","property":"rotation","track":"track-1","values":{"weight":0.5}})");
    step(LR"({"do":"motionAdd","id":"layer-1","motion":{"kind":"wander","property":"y","amplitude":10,"period":3}})");
    step(LR"({"do":"bake","id":"layer-1","property":"y"})");
    step(LR"({"do":"sceneLength","length":16,"fit":true})");
    step(LR"({"do":"keyRemove","id":"layer-1","property":"x","at":[0]})");
    step(LR"({"do":"trackRemove","id":"layer-1","property":"rotation","track":"track-1"})");
    step(LR"({"do":"clipRemove","clip":"clip-1","fit":true})");
    const std::string last = states.back();
    for (size_t i = states.size() - 1; i-- > 0;) {
        CHECK(page.Undo() && page.Now() == states[i] && page.projects.now().animation->scene.document == scenes[i]);
    }
    for (size_t i = 1; i < states.size(); ++i) CHECK(page.Redo() && page.Now() == states[i] && page.projects.now().animation->scene.document == scenes[i]);
    CHECK(!page.projects.CanRedo() && page.Now() == last);
}

// Keyframe edits, and others among them, in any order. Each comes out a scene that reads, whose frames at moments are those
// of the scene written and read back, and of the project saved and opened again, and of what is built of it; or it is
// refused with a reason and nothing changes. Keys of a track stay apart. The project takes the whole run back.
TEST(SceneKeyEditsInAnyOrder) {
    std::mt19937 random(20261211);
    auto below = [&](int n) { return n > 0 ? (int)(random() % (unsigned)n) : 0; };
    const projectbox::Box box;
    projectbox::Page page;
    CHECK(page.New(box.file, L"Harbour") && page.Animate());
    const std::wstring dir = page.projects.folder()->dir();
    for (const wchar_t *e : {LR"({"do":"effectAdd","id":"layer-1","type":"glow"})", LR"({"do":"add","kind":"fill","color":"#203040"})",
                             LR"({"do":"set","id":"fill-1","values":{"x":100,"y":100,"width":300,"height":200}})", LR"({"do":"add","kind":"particles","preset":"petals"})"})
        CHECK(page.Edit(e));
    const std::string start = page.Now();
    const std::vector<sg::AttributeInfo> table = sg::AttributeTable();
    std::vector<std::string> steps;
    int gesture = 1000;
    size_t done = 0, refused = 0;
    std::map<std::wstring, size_t> kinds;
    const sg::OwnSize own = [](const sg::Placed &p) { return p.source.empty() ? sg::Size{} : sg::Size{640, 360}; };
    for (int i = 0; done < 1500 && i < 20000; ++i) {
        const MomentRef m = page.projects.now().animation;
        const sg::Document d = Read(m);
        // A holder: a layer, an effect's layer or the camera; a property of it a motion can move.
        std::vector<const sg::Node *> nodes;
        const std::function<void(const std::vector<sg::Node> &)> walk = [&](const std::vector<sg::Node> &list) {
            for (const sg::Node &n : list) {
                nodes.push_back(&n);
                walk(n.children);
            }
        };
        walk(d.nodes);
        const sg::Node *node = below(8) ? nodes[below((int)nodes.size())] : nullptr;
        const std::wstring on = node ? node->id : L"";
        std::wstring property, low = L"0", high = L"1";
        bool color = false;
        if (!node) {
            const wchar_t *camera[] = {L"x", L"y", L"scale", L"rotation"};
            property = camera[below(4)];
            low = property == L"scale" ? L"0.5" : L"-50";
            high = property == L"scale" ? L"2" : L"50";
        } else {
            const std::wstring kind = node->kind == sg::NodeKind::Layer ? L"layer" : node->kind == sg::NodeKind::Fill ? L"fill" : node->kind == sg::NodeKind::Particles ? L"particles" : L"node";
            std::vector<std::pair<std::wstring, const sg::AttributeInfo *>> moving;
            for (const sg::AttributeInfo &a : table)
                if (a.animated && (a.element == L"node" || a.element == kind) && (a.type == L"number" || a.type == L"color")) moving.push_back({a.name, &a});
            for (const sg::Effect &e : node->effects)
                if (!e.id.empty())
                    for (const sg::AttributeInfo &a : table)
                        if (a.animated && (a.element == L"effect " + e.type || a.element == L"effect") && a.type == L"number") moving.push_back({e.id + L"." + a.name, &a});
            const auto &[name, info] = moving[below((int)moving.size())];
            property = name;
            color = info->type == L"color";
            low = Format(L"%g", std::max(info->low, -500.0));
            high = Format(L"%g", std::min(info->high, 2000.0));
        }
        const auto number = [&](bool add) {
            const double lo = _wtof(low.c_str()), hi = _wtof(high.c_str());
            const double v = add ? (hi - lo) * (below(2001) - 1000) / 1000.0 : lo + (hi - lo) * below(1001) / 1000.0;
            return Format(L"\"%.3f\"", v);
        };
        const auto value = [&](bool add) { return color ? Format(L"\"#%06X\"", below(0x1000000)) : number(add); };
        // A track there is, now and then; its keys, some of them.
        std::vector<const sg::Motion *> tracks;
        if (const std::vector<sg::Motion> *motions = MotionsOf(d, on))
            for (const sg::Motion &mo : *motions)
                if (mo.kind == sg::MotionKind::Keys) tracks.push_back(&mo);
        const sg::Motion *track = !tracks.empty() && below(4) ? tracks[below((int)tracks.size())] : nullptr;
        if (track) {
            property = track->property;
            color = !track->keys[0].value.empty() && track->keys[0].value[0] == L'#';
        }
        const std::wstring add = track && track->add ? track->id : L"";
        const std::wstring head = L"\"id\":\"" + on + L"\",\"property\":\"" + property + L"\"" + (add.empty() ? L"" : L",\"track\":\"" + add + L"\"");
        const double length = track && track->duration > 0 ? track->duration : track && !track->clip.empty() && d.FindClip(track->clip) ? d.FindClip(track->clip)->length : d.length;
        const auto time = [&] { return below(10) ? Format(L"%.4f", length * below(1001) / 1000) : Format(L"%.4f", length + 1); };
        const auto ats = [&] {
            std::wstring s;
            if (track)
                for (const sg::Key &k : track->keys)
                    if (below(3) == 0 || s.empty()) s += (s.empty() ? L"" : L",") + Format(L"%.4f", k.at);
            return L"[" + (s.empty() ? std::wstring(L"0") : s) + L"]";
        };
        const std::wstring clip = d.clips.empty() || below(4) == 0 ? L"" : d.clips[below((int)d.clips.size())].id;
        const wchar_t *eases[] = {L"linear", L"smooth", L"in", L"out", L"step", L"auto", L"bezier"};
        std::wstring e;
        bool drag = false;
        // How a key goes on, now and then through handles of some height, which a colour's refuse.
        const auto ease = [&] {
            const std::wstring said = Format(L",\"ease\":\"%s\"", eases[below(7)]);
            return said.find(L"bezier") == std::wstring::npos || below(2) ? said : said + Format(L",\"handles\":\"%.2f %d %.2f %d\"", below(101) / 100.0, below(81) - 40, below(101) / 100.0, below(81) - 40);
        };
        switch (below(24)) {
        case 0: case 1: case 2: case 3: case 4:
            e = L"{\"do\":\"keySet\"," + head + L",\"at\":" + time() + L",\"value\":" + value(!add.empty()) + (below(2) ? ease() : std::wstring()) + L"}";
            break;
        case 5: case 6: e = L"{\"do\":\"keyRemove\"," + head + L",\"at\":" + ats() + L"}"; break;
        case 7: case 8: {
            std::wstring keys = L"{" + head + L",\"at\":" + ats() + L"}";
            if (tracks.size() > 1 && below(2)) {
                const sg::Motion *other = tracks[below((int)tracks.size())];
                std::wstring at;
                for (const sg::Key &k : other->keys) at += (at.empty() ? L"" : L",") + Format(L"%.4f", k.at);
                keys += L",{\"id\":\"" + on + L"\",\"property\":\"" + other->property + L"\"" + (other->add ? L",\"track\":\"" + other->id + L"\"" : L"") + L",\"at\":[" + at + L"]}";
            }
            e = L"{\"do\":\"keysMove\",\"keys\":[" + keys + L"]" + Format(L",\"shift\":%.3f,\"scale\":%.3f,\"pivot\":%.3f,\"value\":%.3f}", (below(2001) - 1000) / 200.0,
                                                                            below(3) ? 1.0 : 0.05 + below(300) / 100.0, below(1200) / 100.0, below(3) ? 0.0 : (below(201) - 100) / 10.0);
            drag = below(2) == 0;
            break;
        }
        case 9: e = L"{\"do\":\"keysEase\",\"keys\":[{" + head + L",\"at\":" + ats() + L"}]" + ease() + L"}"; break;
        case 10: e = L"{\"do\":\"trackClip\"," + head + L",\"clip\":\"" + clip + L"\"" + (below(2) ? L",\"fit\":true}" : L"}"); break;
        case 11:
            e = L"{\"do\":\"trackAdd\",\"id\":\"" + on + L"\",\"property\":\"" + property + L"\"" + (below(2) ? Format(L",\"weight\":%.2f", below(101) / 100.0) : L"") +
                (below(2) ? L",\"keys\":[{\"at\":0,\"value\":" + value(true) + L"},{\"at\":" + time() + L",\"value\":" + value(true) + L"}]" : L"") +
                (clip.empty() ? L"" : L",\"clip\":\"" + clip + L"\"") + L"}";
            break;
        case 12: e = L"{\"do\":\"trackSet\"," + head + Format(L",\"values\":{\"weight\":%.2f}}", below(120) / 100.0); break;
        case 13: e = L"{\"do\":\"trackRemove\"," + head + L"}"; break;
        case 14:
            e = below(4) ? Format(L"{\"do\":\"clipAdd\",\"values\":{\"length\":%.2f%s}}", 0.1 + below(500) / 100.0, below(2) ? L",\"repeat\":\"bounce\",\"gap\":\"1-3\"" : L"")
                         : std::wstring(L"{\"do\":\"clipAdd\",\"values\":{\"by\":\"clock.day\"}}");
            break;
        case 15:
            if (!clip.empty())
                e = Format(L"{\"do\":\"clipSet\",\"clip\":\"%s\",\"values\":", clip.c_str()) +
                    (below(4) ? Format(L"{\"length\":%.2f,\"delay\":%.1f}", 0.1 + below(800) / 100.0, below(20) / 10.0) : std::wstring(L"{\"by\":\"wake\"}")) + (below(2) ? L",\"fit\":true}" : L"}");
            break;
        case 16: if (!clip.empty()) e = L"{\"do\":\"clipRemove\",\"clip\":\"" + clip + L"\"" + (below(2) ? L",\"fit\":true}" : L"}"); break;
        case 17: e = Format(L"{\"do\":\"sceneLength\",\"length\":%.2f%s}", 1 + below(3000) / 100.0, below(2) ? L",\"fit\":true" : L""); break;
        case 18:
            if (!color) e = L"{\"do\":\"motionAdd\",\"id\":\"" + on + L"\",\"motion\":{\"kind\":\"" + (below(2) ? L"wave" : L"wander") + L"\",\"property\":\"" + property + Format(L"\",\"amplitude\":%.2f,\"period\":%.1f}}", 0.05 + below(100) / 100.0, 0.5 + below(80) / 10.0);
            break;
        case 19:
            e = L"{\"do\":\"bake\",\"id\":\"" + on + L"\",\"property\":\"" + property + L"\"" + (below(2) ? L",\"clip\":true" : L"") +
                (below(3) ? std::wstring(L",\"add\":true,\"name\":\"Wave\"}") : below(2) ? std::wstring(L",\"add\":false}") : std::wstring(L"}"));
            break;
        case 22: case 23: e = L"{\"do\":\"trackMute\",\"tracks\":[\"" + (add.empty() ? std::wstring(L"track-1") : add) + L"\"],\"muted\":" + (below(3) ? L"true}" : L"false}"); break;
        case 20: e = L"{\"do\":\"rename\",\"id\":\"" + (clip.empty() ? std::wstring(L"layer-1") : clip) + Format(L"\",\"name\":\"n%d\"}", below(100)); break;
        default:
            e = below(2) ? std::wstring(L"{\"do\":\"add\",\"kind\":\"fill\",\"color\":\"#405060\"}") : L"{\"do\":\"effectAdd\",\"id\":\"" + (on.empty() ? L"layer-1" : on) + L"\",\"type\":\"bend\"}";
        }
        if (e.empty()) continue;
        const std::string was = page.Now(), before = m->scene.document;
        bool ok = page.Edit(e, ++gesture), changed = ok && page.Now() != was;
        // A drag goes on: other steps of the same gesture, each from where it began. One that changed anything is a step
        // to undo, even where it ends as it began.
        if (ok && drag)
            for (int more = 0; more < 3 && ok; ++more) {
                std::wstring again = e;
                const size_t shift = again.find(L"\"shift\":");
                again.replace(shift, again.find(L',', shift) - shift, Format(L"\"shift\":%.3f", (below(2001) - 1000) / 200.0));
                ok = page.Edit(again, gesture);
                changed = changed || page.Now() != was;
                CHECK(ok);
            }
        CHECK(m->scene.document == before);
        if (!ok) {
            ++refused;
            CHECK(!page.why.empty() && page.why.find(L"project.") == std::wstring::npos && page.Now() == was);
            continue;
        }
        ++done;
        const size_t from = e.find(L":\"") + 2;
        ++kinds[e.substr(from, e.find(L'"', from) - from)];
        if (changed) steps.push_back(was);
        const MomentRef now = page.projects.now().animation;
        const sg::Document read = Read(now);
        // Written as the reader writes it, and read back, it moves alike.
        if (sg::Write(read) != now->scene.document || !MoveAlike(read, Read(sg::Write(read)), "written and read back")) {
            std::printf("  after %ls\n", e.c_str());
            CHECK(false);
            return;
        }
        // Keys of a track stay apart.
        const std::function<bool(const std::vector<sg::Motion> &)> apart = [](const std::vector<sg::Motion> &motions) {
            for (const sg::Motion &mo : motions)
                for (size_t k = 1; k < mo.keys.size(); ++k)
                    if (mo.keys[k].at - mo.keys[k - 1].at < edit::kKeyApart * 0.85) return false;
            return true;
        };
        bool keysApart = apart(read.camera);
        const std::function<void(const std::vector<sg::Node> &)> each = [&](const std::vector<sg::Node> &list) {
            for (const sg::Node &n : list) {
                keysApart = keysApart && apart(n.motions);
                each(n.children);
            }
        };
        each(read.nodes);
        if (!keysApart) {
            std::printf("  keys too near after %ls\n%s\n", e.c_str(), now->scene.document.c_str());
            CHECK(false);
            return;
        }
        // Saved and opened again, and built, it moves alike too.
        if (done % 50 == 0) {
            CHECK(page.projects.Save());
            const auto folder = app::project::Folder::Open(dir);
            CHECK(folder && folder->state().animation && MoveAlike(read, Read(folder->state().animation->scene.document), "saved and opened again"));
            CHECK(MoveAlike(Read(edit::Drawn(now, {})->document), Read(edit::Built(*now, own).document), "built"));
        }
    }
    std::printf("  %zu edits done, %zu refused, %zu bytes in the end:", done, refused, page.projects.now().animation->scene.document.size());
    for (const auto &[kind, n] : kinds) std::printf(" %ls %zu", kind.c_str(), n);
    std::printf("\n");
    CHECK(done == 1500 && refused > 100 && kinds.size() >= 15 && kinds[L"keysMove"] > 50 && kinds[L"bake"] > 5);
    // As far back as a project keeps its steps, and forward again.
    const std::string last = page.Now();
    const size_t kept = std::min<size_t>(steps.size(), 1000), first = steps.size() - kept;
    for (size_t i = steps.size(); i-- > first;) CHECK(page.projects.Undo(page.library) && page.Now() == steps[i]);
    CHECK(kept < 1000 || !page.projects.CanUndo());
    for (size_t i = first + 1; i < steps.size(); ++i) CHECK(page.projects.Redo(page.library) && page.Now() == steps[i]);
    CHECK(page.projects.Redo(page.library) && page.Now() == last && !page.projects.CanRedo());
    CHECK(steps.size() > 1000 && page.Now() != start);
}

// A theme built from a project with keys, clips, additive tracks and keys made of a wave: its scene, as the library
// keeps it, moves at every moment as the project's scene does on the Editor's stage.
TEST(ThemeBuiltFromKeysMovesAsTheStage) {
    Microsoft::WRL::ComPtr<ID3D11Device> device;
    Microsoft::WRL::ComPtr<IDXGIDevice> dxgi;
    Microsoft::WRL::ComPtr<IDXGIAdapter> adapter;
    DXGI_ADAPTER_DESC card{};
    if (!scene::Device(&device, nullptr) || FAILED(device.As(&dxgi)) || FAILED(dxgi->GetAdapter(&adapter)) || FAILED(adapter->GetDesc(&card)) ||
        (card.VendorId == 0x1414 && card.DeviceId == 0x8c)) {
        std::printf("  skipped: the importer needs a graphics card\n");
        return;
    }
    const projectbox::Box box;
    projectbox::Page page;
    CHECK(page.New(box.file, L"Harbour") && page.Animate());
    CHECK(page.Edit(LR"({"do":"effectAdd","id":"layer-1","type":"glow"},{"do":"add","kind":"fill","color":"#FF8040"},)"
                    LR"({"do":"set","id":"fill-1","values":{"x":200,"y":100,"width":300,"height":200}})"));
    CHECK(page.Edit(LR"({"do":"keySet","id":"fill-1","property":"x","at":0,"value":"200","ease":"auto"},{"do":"keySet","id":"fill-1","property":"x","at":5,"value":"900"},)"
                    LR"({"do":"keySet","id":"fill-1","property":"x","at":12,"value":"200"},{"do":"keySet","id":"layer-1","property":"glow-1.strength","at":0,"value":"0.1"},)"
                    LR"({"do":"keySet","id":"layer-1","property":"glow-1.strength","at":3,"value":"0.9","ease":"step"})"));
    CHECK(page.Edit(LR"({"do":"clipAdd","values":{"length":0.6,"repeat":"once","gap":"0.5-1.5"}},{"do":"keySet","id":"fill-1","property":"opacity","at":0,"value":"1"},)"
                    LR"({"do":"keySet","id":"fill-1","property":"opacity","at":0.3,"value":"0.2"},{"do":"keySet","id":"fill-1","property":"opacity","at":0.6,"value":"1"},)"
                    LR"({"do":"trackClip","id":"fill-1","property":"opacity","clip":"clip-1"})"));
    CHECK(page.Edit(LR"({"do":"trackAdd","id":"fill-1","property":"rotation","weight":0.7,"keys":[{"at":0,"value":"0"},{"at":0.3,"value":"12","ease":"auto"},{"at":0.6,"value":"0"}],"clip":"clip-1"},)"
                    LR"({"do":"motionAdd","id":"fill-1","motion":{"kind":"wave","property":"y","amplitude":40,"period":3}},{"do":"bake","id":"fill-1","property":"y"},)"
                    LR"({"do":"sceneLength","length":10,"fit":true})"));
    const sg::Document project = Read(page.projects.now().animation);
    CHECK(project.length == 10 && project.clips.size() == 1 && TrackOf(project, L"fill-1", L"y"));
    std::wstring built;
    CHECK(page.Build(&built) == app::projectbuild::Outcome::Done);
    sg::Document kept;
    CHECK(page.library.LoadScene(built, &kept) && kept.mode == sg::Mode::Stored);
    for (double t = 0; t < 25; t += 0.0625) {
        std::wstring where;
        if (!Alike(At(project, t), At(kept, t), &where)) {
            std::printf("  not alike at %g s, in %ls\n", t, where.c_str());
            CHECK(false);
            break;
        }
    }
    // And it does move.
    std::wstring where;
    CHECK(!Alike(At(kept, 1), At(kept, 4), &where));
}
