#include "check.h"
#include <cmath>
#include <cstdio>
#include "animelogon/scenegraph.h"
#include "animelogon/text.h"
using namespace animelogon;
namespace sg = animelogon::scenegraph;
namespace {
std::string Scene(const std::string &body, const std::string &head = "") {
    return "<scene format=\"2\" name=\"test\" width=\"1920\" height=\"1080\"" + head + ">" + body + "</scene>";
}
const std::string kAssets =
    "<assets><image id=\"sky\" file=\"images/sky.png\"/><image id=\"hero\" file=\"images/Hero.PNG\"/>"
    "<mask id=\"hair\" file=\"masks/hair.png\"/><frames id=\"blink\"><frame file=\"e0.png\"/><frame file=\"e1.png\"/>"
    "<frame file=\"e2.png\"/></frames><shader id=\"fx\" kind=\"effect\" file=\"fx.hlsl\"/>"
    "<shader id=\"rays\" kind=\"layer\" file=\"rays.hlsl\"/><lottie id=\"birds\" file=\"birds.json\"/></assets>";
bool Parses(const std::string &body, std::wstring *why = nullptr) {
    sg::Document d; std::wstring w;
    const bool ok = sg::Parse(Scene(body), sg::Mode::Package, &d, &w);
    if (why) *why = w;
    return ok;
}
bool Near(float a, double b) { return std::abs(a - b) < 1e-3; }
const sg::Placed *Find(const std::vector<sg::Placed> &nodes, const wchar_t *id) {
    for (const auto &p : nodes) {
        if (p.node->id == id) return &p;
        if (const auto *c = Find(p.children, id)) return c;
    }
    return nullptr;
}
}  // namespace

TEST(SceneGraphReadsTheProposalSample) {
    const std::string text = R"(<scene format="2" name="樱花庭院" author="Nomen" width="1920" height="1080" still="2.5">
  <settings>
    <group label="天气">
      <toggle id="petals" label="飘落樱花" default="on"/>
      <number id="amount" label="樱花量" min="5" max="120" step="1" default="40" when="$petals"/>
    </group>
    <group label="人物">
      <image id="hero" label="人物图片" default="hero"/>
      <number id="sway" label="头发摆动" min="0" max="1" step="0.05" default="0.5"/>
    </group>
    <color id="lantern" label="灯笼颜色" default="#FFB86B"/>
  </settings>
  <assets>
    <image id="sky" file="images/sky.png"/>
    <image id="garden" file="images/garden.png"/>
    <image id="hero" file="images/hero.png"/>
    <image id="petal" file="images/petal.png"/>
    <mask id="hair" file="masks/hair.png"/>
    <mask id="chest" file="masks/chest.png"/>
    <mask id="lantern" file="masks/lantern.png"/>
    <frames id="blink"><frame file="images/eyes-0.png"/><frame file="images/eyes-1.png"/><frame file="images/eyes-2.png"/></frames>
    <image id="night" file="images/night-tint.png"/>
  </assets>
  <camera>
    <wander property="x" amplitude="12" period="40"/>
    <drive property="scale" by="wake" from="1" to="1.04"/>
  </camera>
  <layer id="sky" source="sky" full="true" depth="0.05">
    <effect id="clouds" type="pan" speed-x="0.004"/>
  </layer>
  <layer id="garden" source="garden" full="true" depth="0.3"/>
  <group id="girl" depth="0.6" x="1180" y="1080" anchor="bottom" height="980">
    <layer id="body" source="$hero">
      <effect type="bend" mask="hair" strength="$sway" period="3.2" root="top"/>
      <effect type="breathe" mask="chest" amount="0.008" period="4.5" pivot="0.5 0.9"/>
    </layer>
    <layer id="eyes" source="blink" x="236" y="214" fps="24" repeat="bounce" gap="2.5-6"/>
  </group>
  <layer id="lantern-glow" source="garden" full="true" depth="0.3" blend="add" opacity="0.6">
    <effect id="glow" type="glow" mask="lantern" color="$lantern" strength="0.8"/>
    <drive property="glow.strength" by="audio.bass" from="0.6" to="1.2"/>
  </layer>
  <layer id="night" source="night" full="true" blend="multiply" when="clock.period=night"/>
  <particles id="petals" preset="petals" when="$petals" rate="$amount" source="petal" emit="top" wind="0.2" seed="7" depth="0.8"/>
</scene>)";
    sg::Document d; std::wstring why;
    const bool parsed = sg::Parse(text, sg::Mode::Package, &d, &why);
    CHECK(parsed);
    if (!parsed) { std::fwprintf(stderr, L"    %s\n", why.c_str()); return; }
    CHECK(d.name == L"樱花庭院" && d.width == 1920 && d.still == 2.5);
    CHECK(d.settings.size() == 5);
    if (d.settings.size() != 5) return;
    CHECK(d.settings[1].group == L"天气" && d.settings[1].when == L"$petals" && d.settings[2].image);
    CHECK(d.assets.size() == 9 && d.nodes.size() == 6 && d.camera.size() == 2 && sg::Moves(d));

    // In the library every file has a name derived from its asset id, and nothing else is accepted.
    sg::Document stored;
    const bool storedOk = sg::Stored(d, &stored, &why);
    CHECK(storedOk);
    if (!storedOk) { std::fwprintf(stderr, L"    %s\n", why.c_str()); return; }
    CHECK(stored.mode == sg::Mode::Stored && stored.assets[0].files[0] == L"textures/sky.tex");
    CHECK(stored.FindAsset(L"blink")->files[2] == L"textures/blink-2.tex");
    sg::Document again;
    CHECK(sg::Parse(sg::Write(stored), sg::Mode::Stored, &again, &why));
    CHECK(!sg::Parse(sg::Write(d), sg::Mode::Stored, &again, &why));
    CHECK(sg::StoredNames(d).size() == 11);

    // Settings: the petal amount shows only while petals are on; the hero picture can be any library image.
    sg::Values values;
    CHECK(sg::Shown(d, values, *d.FindSetting(L"amount")));
    values[L"petals"] = L"off";
    CHECK(!sg::Shown(d, values, *d.FindSetting(L"amount")));
    CHECK(sg::Accepts(d, L"hero", L"0123456789abcdef") && !sg::Accepts(d, L"hero", L"../x") && !sg::Accepts(d, L"amount", L"500"));

    sg::Inputs in; in.time = 1; in.day = 0.5;
    values = {{L"hero", L"0123456789abcdef"}};
    const sg::Frame f = sg::Evaluate(d, values, in);
    CHECK(Find(f.nodes, L"night") == nullptr && Find(f.nodes, L"petals") != nullptr);
    // The chosen picture comes to the renderer as a file of its own; the node keeps the default's box.
    CHECK(Find(f.nodes, L"body")->source == L"hero" && sg::ChosenName(L"hero") == L"chosen/hero.bmp");
    CHECK(Near(Find(f.nodes, L"lantern-glow")->effects[0].values.at(L"strength")[0], 0.6));
    in.day = 0.9; in.audio[1] = in.audioSmoothed[0][1] = 1;
    const sg::Frame g = sg::Evaluate(d, {}, in);
    CHECK(Find(g.nodes, L"night") != nullptr && Find(g.nodes, L"body")->source == L"hero");
    CHECK(Near(Find(g.nodes, L"lantern-glow")->effects[0].values.at(L"strength")[0], 1.2));
}

TEST(SceneDrivesFollowTheSoundAsSmoothlyAsTheySay) {
    const auto opacity = [](const std::string &smoothing, const std::string &by = "audio.bass") {
        sg::Document d;
        std::wstring why;
        if (!sg::Parse(Scene(kAssets + "<layer id=\"l\" source=\"sky\"><drive property=\"opacity\" by=\"" + by + "\" from=\"0\" to=\"1\"" + smoothing + "/></layer>"), sg::Mode::Package, &d, &why)) return -1.0f;
        sg::Inputs in;
        in.audio = {0, 0.7, 0, 0};
        in.audioSmoothed = {{{0, 0.5, 0, 0}, {0, 0.1, 0, 0}}};
        in.wake = 0.25;
        return Find(sg::Evaluate(d, {}, in).nodes, L"l")->opacity;
    };
    CHECK(opacity(" smoothing=\"0\"") == 0.7f);  // as it is heard
    CHECK(Near(opacity(" smoothing=\"0.25\""), 0.6) && Near(opacity(" smoothing=\"0.5\""), 0.5) && Near(opacity(" smoothing=\"0.75\""), 0.3) && Near(opacity(" smoothing=\"1\""), 0.1));
    CHECK(opacity("") == opacity(" smoothing=\"0.5\""));
    CHECK(opacity(" smoothing=\"1.1\"") == -1 && opacity(" smoothing=\"-0.1\"") == -1 && opacity(" smoothing=\"soft\"") == -1);
    CHECK(Near(opacity("", "wake"), 0.25) && opacity(" smoothing=\"0.5\"", "wake") == -1);  // the sound alone is smoothed
}

TEST(SceneGraphRejectsWhatItDoesNotKnow) {
    std::wstring why;
    CHECK(Parses(kAssets + "<layer source=\"sky\"/>", &why));
    CHECK(!Parses(kAssets + "<layer source=\"sky\"/><script/>"));
    CHECK(!Parses(kAssets + "<layer source=\"sky\" onload=\"x\"/>"));
    CHECK(!Parses(kAssets + "<layer source=\"missing\"/>"));
    CHECK(!Parses(kAssets + "<layer source=\"hair\"/>"));                 // a mask is not a picture to draw
    CHECK(!Parses(kAssets + "<layer source=\"fx\"/>"));                   // an effect shader is not a layer
    CHECK(!Parses(kAssets));                                              // nothing to draw
    CHECK(!Parses(kAssets + "<layer source=\"sky\" opacity=\"2\"/>"));
    CHECK(!Parses(kAssets + "<layer source=\"sky\" opacity=\"nan\"/>"));
    CHECK(!Parses(kAssets + "<layer source=\"sky\" anchor=\"middle\"/>"));
    CHECK(!Parses(kAssets + "<layer id=\"a\" source=\"sky\"/><layer id=\"a\" source=\"sky\"/>"));
    for (const char *file : {"../x.png", "C:/x.png", "/x.png", "a\\\\x.png", ".x.png", "con.png", "x.gif", "a/b/c/d/e.png"})
        CHECK(!Parses(std::string("<assets><image id=\"x\" file=\"") + file + "\"/></assets><layer source=\"x\"/>"));
    CHECK(!Parses("<assets><video id=\"a\" file=\"a.mp4\"/><video id=\"b\" file=\"b.mp4\"/></assets><layer source=\"a\"/>"));
    sg::Document d;
    CHECK(!sg::Parse("<scene format=\"1\" name=\"x\"/>", sg::Mode::Package, &d, &why) && why.find(L"format 3") != std::wstring::npos);
    CHECK(!sg::Parse("<scene format=\"5\" name=\"x\"/>", sg::Mode::Package, &d, &why) && why.find(L"newer") != std::wstring::npos);
}

TEST(SceneGraphKeepsItsLimits) {
    std::string many = kAssets;
    for (int i = 0; i < 64; ++i) many += "<layer source=\"sky\"/>";
    CHECK(Parses(many));
    CHECK(!Parses(many + "<layer source=\"sky\"/>"));
    std::string nest = "<layer source=\"sky\"/>";
    for (int i = 0; i < 4; ++i) nest = "<group>" + nest + "</group>";
    CHECK(Parses(kAssets + nest));
    CHECK(!Parses(kAssets + "<group>" + nest + "</group>"));
    std::string effects;
    for (int i = 0; i < 8; ++i) effects += "<effect type=\"blur\"/>";
    CHECK(Parses(kAssets + "<layer source=\"sky\">" + effects + "</layer>"));
    CHECK(!Parses(kAssets + "<layer source=\"sky\">" + effects + "<effect type=\"blur\"/></layer>"));
    CHECK(Parses(kAssets + "<particles max=\"20000\"/>"));
    CHECK(!Parses(kAssets + "<particles max=\"15000\"/><particles max=\"6000\"/>"));
    // As many attributes as an element has at once, which are more than the 32 of other files.
    CHECK(Parses(kAssets + R"(<particles id="p" x="1" y="2" width="90" height="80" anchor="center" fit="cover" pivot="0.5 0.5" rotation="1" scale="1.1"
        scale-x="1" scale-y="1" opacity="0.9" blend="add" depth="0.8" preset="snow" rate="20" lifetime="4" emit="top" speed="80" angle="90"
        spread="30" gravity="30" wind="0.2" drag="0.5" spin="40" size="10" size-end="4" opacity-end="0.5" color="#FFFFFF" color-end="#FFEEDD" fade="0.2"
        seed="7" max="500" fps="24" sway="3" size-random="0.4 1.6" speed-random="1.5 0.5" opacity-random="0 1" rotation-random="-30 30"/>)"));
}

// Particles take ranges, two numbers within what each allows, and a distance with its focus.
// Every blend mode by its name, as a node's and as a setting's, and `mix` on every effect.
TEST(SceneGraphReadsBlendModesAndAnEffectsMix) {
    const std::pair<const char *, sg::Blend> modes[]{
        {"normal", sg::Blend::Normal}, {"add", sg::Blend::Add}, {"screen", sg::Blend::Screen}, {"multiply", sg::Blend::Multiply},
        {"darken", sg::Blend::Darken}, {"color-burn", sg::Blend::ColorBurn}, {"linear-burn", sg::Blend::LinearBurn}, {"lighten", sg::Blend::Lighten},
        {"color-dodge", sg::Blend::ColorDodge}, {"overlay", sg::Blend::Overlay}, {"soft-light", sg::Blend::SoftLight}, {"hard-light", sg::Blend::HardLight},
        {"vivid-light", sg::Blend::VividLight}, {"linear-light", sg::Blend::LinearLight}, {"difference", sg::Blend::Difference},
        {"exclusion", sg::Blend::Exclusion}, {"hue", sg::Blend::Hue}, {"saturation", sg::Blend::Saturation}, {"color", sg::Blend::Color},
        {"luminosity", sg::Blend::Luminosity}};
    sg::Document d;
    std::wstring why;
    for (const auto &[name, blend] : modes) {
        CHECK(sg::Parse(Scene("<fill color=\"#102030\" blend=\"" + std::string(name) + "\"/>"), sg::Mode::Package, &d, &why));
        CHECK(sg::Evaluate(d, {}, {}).nodes[0].blend == blend && sg::Mixes(blend) == (blend > sg::Blend::Multiply));
    }
    CHECK(!sg::Parse(Scene("<fill color=\"#102030\" blend=\"dissolve\"/>"), sg::Mode::Package, &d, &why));
    for (const sg::AttributeInfo &a : sg::AttributeTable())
        if (a.element == L"node" && a.name == L"blend") CHECK(a.words.size() == std::size(modes));
    CHECK(sg::Parse(Scene("<settings><choice id=\"how\" label=\"H\" default=\"overlay\"><option value=\"overlay\" label=\"O\"/><option value=\"hue\" label=\"U\"/>"
                          "</choice></settings><fill color=\"#102030\" blend=\"$how\"/>"), sg::Mode::Package, &d, &why));
    CHECK(sg::Evaluate(d, {{L"how", L"hue"}}, {}).nodes[0].blend == sg::Blend::Hue && sg::Evaluate(d, {}, {}).nodes[0].blend == sg::Blend::Overlay);

    const std::string shader = "<assets><shader id=\"s\" kind=\"effect\" file=\"s.hlsl\"/></assets>";
    std::vector<std::string> kinds{"source=\"s\""};
    for (const std::wstring &type : sg::EffectTypes()) kinds.push_back("type=\"" + ToUtf8(type) + "\"");
    const auto effects = [&](const std::string &inside, double time = 0) {
        d = {};
        if (!sg::Parse(Scene(shader + "<fill color=\"#102030\">" + inside + "</fill>"), sg::Mode::Package, &d, &why)) {
            std::wprintf(L"    %s\n", why.c_str());
            CHECK(false);
            return std::vector<float>{};
        }
        sg::Inputs data;
        data.time = time;
        std::vector<float> out;
        const sg::Frame f = sg::Evaluate(d, {}, data);
        for (const auto &e : f.nodes[0].effects) out.push_back(e.mix);
        return out;
    };
    for (const std::string &kind : kinds) {
        CHECK(effects("<effect " + kind + "/>") == std::vector<float>{1});
        CHECK(effects("<effect " + kind + " mix=\"0.25\"/><effect type=\"grade\"/>") == (std::vector<float>{.25f, 1}));
        // One that shows nothing is not there, unless a motion can bring it in.
        CHECK(effects("<effect " + kind + " mix=\"0\"/><effect type=\"grade\"/>") == std::vector<float>{1});
        const std::string moved = "<effect id=\"e\" " + kind + " mix=\"0\"/><keys property=\"e.mix\" duration=\"4\"><key at=\"0\" value=\"0\"/><key at=\"4\" value=\"1\"/></keys>";
        CHECK(effects(moved) == std::vector<float>{0} && effects(moved, 1) == std::vector<float>{.25f});
    }
    // Keys shape it as they shape any value: up and back between two of the same, through handles or in a clip.
    const std::string bulge = "<key at=\"0\" value=\"0.2\" ease=\"bezier\" handles=\"0.3333 0.4 0.6667 0.4\"/><key at=\"2\" value=\"0.2\"/></keys>";
    const std::vector<float> up = effects("<effect id=\"e\" type=\"blur\"/><keys property=\"e.mix\" duration=\"2\">" + bulge, 1);
    CHECK(up.size() == 1 && Near(up[0], .5));
    const std::string clip = "<clips><clip id=\"c\" length=\"2\"/></clips>";
    CHECK(sg::Parse("<scene format=\"3\" name=\"t\" width=\"1920\" height=\"1080\" length=\"8\">" + clip + "<fill color=\"#102030\"><effect id=\"e\" type=\"blur\" mix=\"0\"/>"
                    "<keys property=\"e.mix\" clip=\"c\">" + bulge + "</fill></scene>", sg::Mode::Package, &d, &why));
    for (const double time : {1., 3., 5.}) {
        sg::Inputs in;
        in.time = time;
        const sg::Frame f = sg::Evaluate(d, {}, in);
        CHECK(f.nodes[0].effects.size() == 1 && Near(f.nodes[0].effects[0].mix, .5));
    }
    // It stays between none and all, however far a motion takes it.
    CHECK(effects("<effect id=\"e\" type=\"blur\"/><wave property=\"e.mix\" amplitude=\"1\" period=\"4\"/>", 1) == std::vector<float>{1});
    for (const char *wrong : {"mix=\"1.5\"", "mix=\"-0.1\"", "mix=\"half\""})
        CHECK(!sg::Parse(Scene("<fill color=\"#102030\"><effect type=\"blur\" " + std::string(wrong) + "/></fill>"), sg::Mode::Package, &d, &why));
}

TEST(SceneGraphReadsParticleRangesAndDistances) {
    CHECK(Parses(kAssets + "<particles size-random=\"0.4 1.6\" speed-random=\"1.5 0.5\" opacity-random=\"0 1\" rotation-random=\"-30 30\" "
                           "spin-random=\"0 2\" distance=\"0 1\" focus=\"0.5\" defocus=\"0.8\"/>"));
    for (const char *bad : {"size-random=\"1\"", "size-random=\"0.5 11\"", "opacity-random=\"0.5 1.5\"", "rotation-random=\"0 400\"",
                            "distance=\"-0.1 0.5\"", "distance=\"0 1 2\"", "focus=\"2\"", "defocus=\"-1\"", "depth-range=\"0 1\""})
        CHECK(!Parses(kAssets + "<particles " + bad + "/>"));
    // Unwritten, they are what particles always had; a preset leaves them so.
    sg::Document d;
    std::wstring why;
    CHECK(sg::Parse(Scene(kAssets + "<particles preset=\"petals\"/>"), sg::Mode::Package, &d, &why));
    const sg::Frame f = sg::Evaluate(d, {}, {});
    if (f.nodes.size() != 1) { CHECK(false); return; }
    const auto &t = f.nodes[0].text;
    CHECK(t.at(L"size-random") == L"0.7 1.3" && t.at(L"speed-random") == L"0.8 1.2" && t.at(L"opacity-random") == L"1 1" &&
          t.at(L"rotation-random") == L"0 360" && t.at(L"spin-random") == L"0.5 1.5" && t.at(L"distance") == L"0 0");
    // The focus can move, as a camera's does; the ranges are each particle's from its birth and cannot.
    CHECK(Parses(kAssets + "<particles><wave property=\"focus\" amplitude=\"0.2\" period=\"8\"/></particles>"));
    CHECK(!Parses(kAssets + "<particles><wave property=\"distance\" amplitude=\"0.2\" period=\"8\"/></particles>"));
}

// Curves over a particle's life, birth on a mask, eddies and whirls, and several pictures.
TEST(SceneGraphReadsParticleCurvesMasksWhirlsAndPictures) {
    const std::string life = "<over-life property=\"size\"><key at=\"0\" value=\"0\"/><key at=\"0.2\" value=\"1.5\" ease=\"auto\"/><key at=\"1\" value=\"0.5\"/></over-life>"
                             "<over-life property=\"opacity\"><key at=\"0.5\" value=\"1\" ease=\"bezier\" bezier=\"0.3 0 0.7 1\"/><key at=\"1\" value=\"0\"/></over-life>"
                             "<over-life property=\"color\"><key at=\"0\" value=\"#FFFFFF\"/><key at=\"1\" value=\"#FF8040\"/></over-life>";
    std::wstring why;
    CHECK(Parses(kAssets + "<particles emit=\"mask\" emit-mask=\"hair\" source=\"sky hero blink\" turbulence=\"30\" turbulence-scale=\"120\" "
                           "turbulence-speed=\"0.3\" vortex=\"-45\" vortex-center=\"0.5 1.2\" vortex-radius=\"500\">" + life + "</particles>", &why));
    // Nine pictures are too many.
    std::string assets = "<assets>", nine;
    for (int i = 0; i < 9; ++i) {
        assets += "<image id=\"p" + std::to_string(i) + "\" file=\"p" + std::to_string(i) + ".png\"/>";
        nine += (i ? " p" : "p") + std::to_string(i);
    }
    CHECK(Parses(assets + "</assets><particles source=\"" + nine.substr(3) + "\"/>") && !Parses(assets + "</assets><particles source=\"" + nine + "\"/>"));
    // The eddies' strength can move; the whirl, like a spin, is how long each particle has turned, and cannot.
    CHECK(Parses(kAssets + "<particles turbulence=\"10\"><wave property=\"turbulence\" amplitude=\"5\" period=\"8\"/></particles>"));
    CHECK(!Parses(kAssets + "<particles vortex=\"10\"><wave property=\"vortex\" amplitude=\"5\" period=\"8\"/></particles>"));
    for (const char *bad : {
             // A mask to be born on, and only with emit="mask"; a mask, not a picture.
             "<particles emit=\"mask\"/>", "<particles emit-mask=\"hair\"/>", "<particles emit=\"mask\" emit-mask=\"sky\"/>",
             // Pictures particles wear: one to eight, each once, none a mask.
             "<particles source=\"sky sky\"/>", "<particles source=\"sky hair\"/>", "<particles source=\"sky hero nothing\"/>",
             // A curve for each of size, opacity and colour at most, not beside its older -end; keys in order from 0 to 1.
             "<particles><over-life property=\"size\"><key at=\"0\" value=\"1\"/></over-life><over-life property=\"size\"><key at=\"0\" value=\"2\"/></over-life></particles>",
             "<particles size-end=\"3\"><over-life property=\"size\"><key at=\"0\" value=\"1\"/></over-life></particles>",
             "<particles color-end=\"#000000\"><over-life property=\"color\"><key at=\"0\" value=\"#FFFFFF\"/></over-life></particles>",
             "<particles><over-life property=\"spin\"><key at=\"0\" value=\"1\"/></over-life></particles>",
             "<particles><over-life property=\"size\"></over-life></particles>",
             "<particles><over-life property=\"size\"><key at=\"1.5\" value=\"1\"/></over-life></particles>",
             "<particles><over-life property=\"size\"><key at=\"0.5\" value=\"1\"/><key at=\"0.4\" value=\"1\"/></over-life></particles>",
             "<particles><over-life property=\"size\"><key at=\"0\" value=\"200\"/></over-life></particles>",
             "<particles><over-life property=\"opacity\"><key at=\"0\" value=\"2\"/></over-life></particles>",
             "<particles><over-life property=\"color\"><key at=\"0\" value=\"1\"/></over-life></particles>",
             "<particles><over-life property=\"size\" clip=\"x\"><key at=\"0\" value=\"1\"/></over-life></particles>",
             "<particles><over-life property=\"size\"><key at=\"0\" value=\"1\" ease=\"wobbly\"/></over-life></particles>",
             "<layer source=\"sky\"><over-life property=\"size\"><key at=\"0\" value=\"1\"/></over-life></layer>",
             "<particles turbulence=\"-1\"/>", "<particles turbulence-scale=\"0\"/>", "<particles vortex-center=\"3 0\"/>", "<particles vortex-radius=\"0\"/>"})
        CHECK(!Parses(kAssets + bad));
    std::string many = "<particles><over-life property=\"size\">";
    for (int i = 0; i <= (int)sg::kMaxLifeKeys; ++i) many += "<key at=\"" + std::to_string(i / 40.0) + "\" value=\"1\"/>";
    CHECK(!Parses(kAssets + many + "</over-life></particles>"));
    // A setting can choose between masks to be born on, and between sets of pictures.
    const std::string choices = "<settings><choice id=\"kind\" label=\"k\" default=\"sky hero\"><option value=\"sky hero\" label=\"a\"/>"
                                "<option value=\"blink\" label=\"b\"/></choice><choice id=\"from\" label=\"f\" default=\"mask\"><option value=\"mask\" label=\"a\"/>"
                                "<option value=\"top\" label=\"b\"/></choice><number id=\"n\" label=\"n\" min=\"0\" max=\"2\" default=\"1\"/></settings>";
    CHECK(Parses(choices + kAssets + "<particles source=\"$kind\" emit=\"$from\" emit-mask=\"hair\"/>"));
    CHECK(!Parses(choices + kAssets + "<particles source=\"$kind\" emit=\"$from\"/>"));

    // Worked out at evenly spaced places from birth to end: held before the first key and after the last, eased between.
    sg::Document d;
    // A key's value can be a setting's.
    CHECK(sg::Parse(Scene(choices + kAssets + "<particles><over-life property=\"size\"><key at=\"0\" value=\"$n\"/></over-life></particles>"),
                    sg::Mode::Package, &d, &why));
    CHECK(Near(sg::Evaluate(d, {{L"n", L"2"}}, {}).nodes[0].life.at(L"size")[40][0], 2));
    CHECK(sg::Parse(Scene(choices + kAssets + "<particles id=\"p\" source=\"$kind\" size=\"10\">" + life + "</particles>"), sg::Mode::Package, &d, &why));
    const sg::Frame f = sg::Evaluate(d, {{L"kind", L"blink"}}, {});
    const sg::Placed *p = Find(f.nodes, L"p");
    if (!p || p->life.size() != 3) { CHECK(false); return; }
    CHECK(p->sources == std::vector<std::wstring>{L"blink"} && p->source == L"blink");
    CHECK(sg::Evaluate(d, {}, {}).nodes[0].sources == (std::vector<std::wstring>{L"sky", L"hero"}));
    const auto &size = p->life.at(L"size"), &opacity = p->life.at(L"opacity"), &color = p->life.at(L"color");
    CHECK(size.size() == sg::kLifeSamples && Near(size[0][0], 0) && Near(size[sg::kLifeSamples - 1][0], 0.5));
    // Automatic between 0.2 and 1: from 1.5 down to 0.5, never past either.
    bool between = true;
    for (size_t i = 13; i < sg::kLifeSamples; ++i) between = between && size[i][0] <= 1.5f + 1e-4f && size[i][0] >= 0.5f - 1e-4f;
    CHECK(between && size[20][0] < size[13][0] && size[40][0] > 0.5f);
    // Held at the first key until it.
    CHECK(Near(opacity[0][0], 1) && Near(opacity[31][0], 1) && Near(opacity[63][0], 0) && opacity[48][0] > 0.2f && opacity[48][0] < 0.8f);
    // Colours each way: blue goes from 1 to a quarter.
    CHECK(Near(color[0][2], 1) && Near(color[63][2], 64 / 255.0) && Near(color[63][0], 1) && Near(color[63][3], 1));
}

TEST(SceneGraphChecksBindingsAndMotions) {
    const std::string settings =
        "<settings><number id=\"n\" label=\"n\" min=\"0\" max=\"1\" default=\"0.5\"/><number id=\"big\" label=\"b\" min=\"0\" max=\"9\" default=\"1\"/>"
        "<toggle id=\"t\" label=\"t\" default=\"on\" on=\"1\" off=\"0\"/><choice id=\"outfit\" label=\"o\" default=\"sky\">"
        "<option value=\"sky\" label=\"a\"/><option value=\"hero\" label=\"b\"/></choice>"
        "<choice id=\"bad\" label=\"x\" default=\"sky\"><option value=\"sky\" label=\"a\"/><option value=\"nope\" label=\"b\"/></choice>"
        "<image id=\"pic\" label=\"p\" default=\"sky\"/></settings>";
    const std::string head = settings + kAssets;
    CHECK(Parses(head + "<layer source=\"sky\" opacity=\"$n\"/>"));
    CHECK(Parses(head + "<layer source=\"sky\" opacity=\"$t\"/>"));
    CHECK(!Parses(head + "<layer source=\"sky\" opacity=\"$big\"/>"));         // 0-9 does not fit 0-1
    CHECK(Parses(head + "<layer source=\"$outfit\"/>"));                       // a choice between pictures
    CHECK(!Parses(head + "<layer source=\"$bad\"/>"));
    CHECK(Parses(head + "<layer source=\"$pic\"/>"));
    CHECK(!Parses(head + "<layer source=\"sky\" opacity=\"$pic\"/>"));
    CHECK(Parses(head + "<layer source=\"sky\" when=\"$t\"/><layer source=\"sky\" when=\"$outfit=hero\"/>"));
    CHECK(!Parses(head + "<layer source=\"sky\" when=\"$outfit=other\"/>"));
    CHECK(!Parses(head + "<layer source=\"sky\" when=\"$n\"/>"));
    CHECK(Parses(head + "<layer source=\"sky\" when=\"media.state=playing\"/><layer source=\"sky\" when=\"!battery.level\"/>"));
    CHECK(!Parses(head + "<layer source=\"sky\" when=\"media.state=loud\"/>"));
    CHECK(!Parses(head + "<layer source=\"sky\" when=\"weather\"/>"));
    // Motions aim at animated properties of the same node, and only one keys or drive sets a property.
    CHECK(Parses(head + "<layer source=\"sky\"><keys property=\"x\" duration=\"2\"><key at=\"0\" value=\"0\"/><key at=\"2\" value=\"10\"/></keys>"
                        "<wave property=\"x\" amplitude=\"3\" period=\"2\"/></layer>"));
    CHECK(!Parses(head + "<layer source=\"sky\"><keys property=\"anchor\" duration=\"2\"><key at=\"0\" value=\"0\"/></keys></layer>"));
    CHECK(!Parses(head + "<layer source=\"sky\"><keys property=\"x\" duration=\"2\"><key at=\"1\" value=\"0\"/><key at=\"0.5\" value=\"1\"/></keys></layer>"));
    CHECK(!Parses(head + "<layer source=\"sky\"><keys property=\"x\" duration=\"2\"><key at=\"3\" value=\"0\"/></keys></layer>"));
    CHECK(!Parses(head + "<layer source=\"sky\"><drive property=\"x\" by=\"wake\" from=\"0\" to=\"1\"/><drive property=\"x\" by=\"wake\" from=\"0\" to=\"1\"/></layer>"));
    CHECK(!Parses(head + "<layer source=\"sky\"><drive property=\"x\" by=\"media.state\" from=\"0\" to=\"1\"/></layer>"));
    CHECK(Parses(head + "<layer source=\"sky\"><effect id=\"g\" type=\"glow\"/><drive property=\"g.strength\" by=\"$big\" from=\"0\" to=\"4\"/></layer>"));
    CHECK(!Parses(head + "<layer source=\"sky\"><effect id=\"g\" type=\"glow\"/><drive property=\"g.root\" by=\"wake\" from=\"0\" to=\"1\"/></layer>"));
    CHECK(!Parses(head + "<layer source=\"sky\"><effect type=\"bend\" spin=\"1\"/></layer>"));
    CHECK(!Parses(head + "<layer source=\"sky\"><effect type=\"bend\" mask=\"sky\"/></layer>"));
    CHECK(Parses(head + "<layer source=\"sky\"><effect id=\"c\" source=\"fx\"><param slot=\"3\" value=\"$n\"/></effect>"
                        "<wave property=\"c.3\" amplitude=\"1\" period=\"1\"/></layer>"));
    CHECK(!Parses("<settings><toggle id=\"a\" label=\"a\" default=\"on\" when=\"$a\"/></settings>" + kAssets + "<layer source=\"sky\"/>"));
    CHECK(!Parses("<settings><font id=\"f\" label=\"f\" default=\"\"/></settings>" + kAssets + "<layer source=\"sky\"/>"));
}

TEST(SceneGraphMotionsAreFunctionsOfTime) {
    const std::string text = Scene(kAssets +
        "<settings><toggle id=\"show\" label=\"s\" default=\"on\"/></settings>"
        "<camera><wander property=\"x\" amplitude=\"10\" period=\"5\"/></camera>"
        "<layer id=\"k\" source=\"sky\"><keys property=\"x\" duration=\"4\" repeat=\"bounce\" delay=\"1\">"
        "<key at=\"0\" value=\"0\"/><key at=\"4\" value=\"100\"/></keys><wave property=\"y\" amplitude=\"2\" period=\"4\"/></layer>"
        "<layer id=\"once\" source=\"sky\"><keys property=\"opacity\" duration=\"2\" repeat=\"once\"><key at=\"0\" value=\"0\" ease=\"smooth\"/>"
        "<key at=\"2\" value=\"1\"/></keys></layer>"
        "<fill id=\"c\" color=\"#000000\"><drive property=\"color\" by=\"wake\" from=\"#000000\" to=\"#FF8000\"/></fill>"
        "<layer id=\"hidden\" source=\"sky\" when=\"$show\"/>"
        "<layer id=\"eyes\" source=\"blink\" fps=\"10\" repeat=\"bounce\" gap=\"2-4\"/>");
    sg::Document d; std::wstring why;
    const bool parsed = sg::Parse(text, sg::Mode::Package, &d, &why);
    CHECK(parsed);
    if (!parsed) { std::fwprintf(stderr, L"    %s\n", why.c_str()); return; }
    sg::Inputs in;
    in.time = 3;  // two seconds past the delay: halfway up; the wave three quarters through its period
    sg::Frame f = sg::Evaluate(d, {}, in);
    CHECK(Near(Find(f.nodes, L"k")->x, 50));
    CHECK(Near(Find(f.nodes, L"k")->y, -2));
    in.time = 7;  // six seconds past the delay: on the way back, halfway down
    f = sg::Evaluate(d, {}, in);
    CHECK(Near(Find(f.nodes, L"k")->x, 50));
    in.time = 2;  // the wave half through its period: back at zero; the one-off fade at its end
    f = sg::Evaluate(d, {}, in);
    CHECK(Near(Find(f.nodes, L"k")->y, 0) && Near(Find(f.nodes, L"once")->opacity, 1));
    in.time = 1;  // a quarter: the wave at its top; the smooth fade halfway
    f = sg::Evaluate(d, {}, in);
    CHECK(Near(Find(f.nodes, L"k")->y, 2) && Near(Find(f.nodes, L"once")->opacity, 0.5));
    in.wake = 0.5;
    f = sg::Evaluate(d, {}, in);
    const auto c = Find(f.nodes, L"c")->values.at(L"color");
    CHECK(Near(c[0], 0.5) && Near(c[1], 0.25098) && Near(c[2], 0));
    CHECK(Find(sg::Evaluate(d, {{L"show", L"off"}}, in).nodes, L"hidden") == nullptr);

    // The same moment always gives the same frame; the camera wanders within its amplitude.
    for (double t : {0.0, 12.5, 3600.25}) {
        in.time = t;
        const sg::Frame a = sg::Evaluate(d, {}, in), b = sg::Evaluate(d, {}, in);
        CHECK(a.cameraX == b.cameraX && std::abs(a.cameraX) <= 10.0f && Find(a.nodes, L"eyes")->frame == Find(b.nodes, L"eyes")->frame);
    }
}

TEST(SceneGraphGapsRestBetweenRunsForTheirRange) {
    // A 0.5 s run with 2-4 s rests: sample finely and measure the rests between runs.
    double last = -1, restStart = -1;
    int runs = 0;
    bool inRun = false, good = true;
    for (int i = 0; i <= 200000; ++i) {
        const double t = i * 0.001;
        const bool playing = sg::Local(t, 0.5, sg::Repeat::Once, 0, 2, 4, 1234) > 0;
        if (playing && !inRun) {
            if (restStart >= 0) { const double rest = t - restStart; good = good && rest >= 2 - 0.01 && rest <= 4 + 0.01; }
            ++runs; inRun = true;
        } else if (!playing && inRun) { restStart = t; inRun = false; }
        last = t;
    }
    CHECK(good && runs > 50 && runs < 100 && last > 199);
    // Bounce goes there and back; without a gap a loop wraps around.
    CHECK(std::abs(sg::Local(1.5, 1, sg::Repeat::Bounce, 0, 0, 0, 0) - 0.5) < 1e-9);
    CHECK(std::abs(sg::Local(2.25, 1, sg::Repeat::Loop, 0, 0, 0, 0) - 0.25) < 1e-9);
    CHECK(sg::Local(5, 1, sg::Repeat::Once, 0, 0, 0, 0) == 1);
}

TEST(SceneGraphBakesTheUsersValuesAsDefaults) {
    const std::string text = Scene("<settings><color id=\"tint\" label=\"t\" default=\"#FF0000\"/><image id=\"pic\" label=\"p\" default=\"sky\"/></settings>" +
                                   kAssets + "<layer source=\"$pic\"><effect id=\"t\" type=\"tint\" color=\"$tint\"/></layer>");
    sg::Document d, baked; std::wstring why;
    const bool parsed = sg::Parse(text, sg::Mode::Package, &d, &why);
    CHECK(parsed);
    if (!parsed) { std::fwprintf(stderr, L"    %s\n", why.c_str()); return; }
    const sg::Values values{{L"tint", L"#00FF00"}, {L"pic", L"0123456789abcdef"}};
    const bool bakedOk = sg::Bake(d, values, &baked, &why);
    CHECK(bakedOk);
    if (!bakedOk) return;
    CHECK(sg::ValueOf(baked, {}, L"tint") == L"#00FF00" && sg::ValueOf(baked, {}, L"pic") == L"sky");
    sg::Inputs in;
    const auto a = sg::Evaluate(d, {{L"tint", L"#00FF00"}}, in).nodes[0].effects[0].values.at(L"color");
    const auto b = sg::Evaluate(baked, {}, in).nodes[0].effects[0].values.at(L"color");
    CHECK(a == b && Near(b[1], 1));
    // Writing and reading back changes nothing.
    sg::Document again;
    CHECK(sg::Parse(sg::Write(baked), sg::Mode::Package, &again, &why) && sg::Write(again) == sg::Write(baked));
}

TEST(SceneGraphKnowsWhenNothingMoves) {
    sg::Document d; std::wstring why;
    CHECK(sg::Parse(Scene(kAssets + "<layer source=\"sky\"><effect type=\"tint\"/></layer>"), sg::Mode::Package, &d, &why));
    CHECK(!sg::Moves(d));
    CHECK(sg::Parse(Scene(kAssets + "<layer source=\"sky\"><effect type=\"pan\" speed-x=\"0.1\"/></layer>"), sg::Mode::Package, &d, &why));
    CHECK(sg::Moves(d));
    CHECK(sg::Parse(Scene(kAssets + "<layer source=\"birds\"/>"), sg::Mode::Package, &d, &why));
    CHECK(sg::Moves(d));
    CHECK(sg::EffectTypes().size() == 18);
    // The sound is listened to only for a scene that follows it, or has a shader that could.
    CHECK(sg::ReadsSound(d));  // kAssets has a shader
    const std::string sky = "<assets><image id=\"sky\" file=\"sky.png\"/></assets>";
    CHECK(sg::Parse(Scene(sky + "<layer source=\"sky\"><drive property=\"opacity\" by=\"audio.bass\" from=\"0.5\" to=\"1\"/></layer>"),
                    sg::Mode::Package, &d, &why));
    CHECK(sg::ReadsSound(d));
    CHECK(sg::Parse(Scene(sky + "<layer source=\"sky\" when=\"!audio.level\"/>"), sg::Mode::Package, &d, &why));
    CHECK(sg::ReadsSound(d));
    CHECK(sg::Parse(Scene(sky + "<camera><drive property=\"scale\" by=\"wake\" from=\"1\" to=\"1.1\"/></camera><layer source=\"sky\"/>"),
                    sg::Mode::Package, &d, &why));
    CHECK(!sg::ReadsSound(d));
}

TEST(SceneGraphKnowsWhatFollowsTheMoment) {
    sg::Document d; std::wstring why;
    const std::string sky = "<assets><image id=\"sky\" file=\"sky.png\"/></assets>";
    const auto follows = [&](const std::string &body) {
        const bool read = sg::Parse(Scene(sky + body), sg::Mode::Package, &d, &why);
        if (!read) std::wprintf(L"  %s\n", why.c_str());
        CHECK(read);
        return (bool)sg::FollowsMoment(d);
    };
    CHECK(follows("<layer source=\"sky\"><drive property=\"opacity\" by=\"clock.day\" from=\"0.5\" to=\"1\"/></layer>"));
    CHECK(follows("<layer source=\"sky\" when=\"clock.period=night\"/>") && follows("<layer source=\"sky\" when=\"!battery.level\"/>"));
    CHECK(follows("<camera><drive property=\"scale\" by=\"battery.level\" from=\"1\" to=\"1.1\"/></camera><layer source=\"sky\"/>"));
    CHECK(follows("<layer source=\"sky\"><effect type=\"tint\" when=\"power.source=battery\"/></layer>"));
    CHECK(follows("<layer source=\"sky\" when=\"date.season=winter\"/>"));
    CHECK(follows("<group><layer source=\"sky\"><drive property=\"x\" by=\"clock.day\" from=\"0\" to=\"1\"/></layer></group>"));
    // What moves with the scene's own time, the sound, the wake or what plays is as its author left it in a still.
    CHECK(!follows("<layer source=\"sky\"><effect type=\"pan\" speed-x=\"0.1\"/><drive property=\"opacity\" by=\"audio.bass\" from=\"0.5\" to=\"1\"/></layer>"));
    CHECK(!follows("<camera><drive property=\"scale\" by=\"wake\" from=\"1\" to=\"1.1\"/></camera><layer source=\"sky\" when=\"media.state=playing\"/>"));
    // A shader that names one of them, outside a comment.
    CHECK(sg::Parse(Scene("<assets><shader id=\"air\" kind=\"layer\" file=\"shaders/air.hlsl\"/></assets><layer source=\"air\"/>"), sg::Mode::Package, &d, &why));
    std::wstring asked;
    const auto with = [&](const std::string &source) {
        return sg::FollowsMoment(d, [&](const std::wstring &file) { asked = file; return source; });
    };
    CHECK(!sg::FollowsMoment(d) && with("return tint * day;").shaders && !with("return tint * day;").scene && asked == d.assets.front().files.front());
    CHECK(with("float x = lerp(0, 1, battery);").shaders && with("month").shaders && !with("").shaders);
    CHECK(!with("// by day and by night\nfloat daylight = 1; /* the month */ float today, day2, _day;").shaders && with("/* day */ day").shaders);
    CHECK(!with("// day").shaders && !with("/* day").shaders);
}

TEST(SceneGraphSaysHowFarApartTwoMomentsAre) {
    sg::Document d; std::wstring why;
    const std::string sky = "<assets><image id=\"sky\" file=\"sky.png\"/></assets>";
    const auto apart = [&](const std::string &body, double from, double to, const sg::Values &values = {}) {
        CHECK(sg::Parse(Scene(sky + body), sg::Mode::Package, &d, &why));
        sg::Inputs a = sg::StillInputs(d), b = a;
        a.day = from, b.day = to;
        return sg::Apart(d, values, a, b);
    };
    const std::string fades = "<layer source=\"sky\"><drive property=\"opacity\" by=\"clock.day\" from=\"0\" to=\"1\"/></layer>";
    CHECK(apart(fades, .3, .3) == 0 && Near((float)apart(fades, .25, .5), .25));
    // There and then not: as far apart as can be, and in a layer that is never shown not at all.
    const std::string night = "<layer source=\"sky\" when=\"clock.period=night\"/>";
    CHECK(apart(night, 0, .5) == 1 && apart(night, .5, .51) == 0);
    CHECK(apart("<group when=\"media.state=playing\">" + fades + "</group>", 0, 1) == 0);
    CHECK(apart("<layer source=\"sky\"/>", 0, 1) == 0);
    // The still of a library or a project: the author's moment at noon.
    CHECK(sg::Parse(Scene(sky + "<layer source=\"sky\"/>"), sg::Mode::Package, &d, &why));
    d.still = 2.5;
    const sg::Inputs still = sg::StillInputs(d);
    CHECK(still.time == 2.5 && still.day == .5 && still.wake == 0 && still.battery == sg::Inputs{}.battery && still.month == sg::Inputs{}.month);
}

TEST(SceneGraphEnvelopesAreBoundedAndExact) {
    const sg::Files files{{L"scene.xml", {'<', '/'}}, {L"textures/sky.tex", {1, 2, 3}}, {L"poster.bmp", {}}};
    const auto packed = sg::Pack(files);
    sg::Files back;
    std::wstring why;
    CHECK(!packed.empty() && sg::Unpack(packed.data(), packed.size(), &back, &why) && back.size() == 3 &&
          back[1].name == L"textures/sky.tex" && back[1].bytes == files[1].bytes);
    // Trailing bytes, a cut-off envelope, repeated names and names that climb out are refused.
    auto longer = packed; longer.push_back(0);
    CHECK(!sg::Unpack(longer.data(), longer.size(), &back, &why));
    CHECK(!sg::Unpack(packed.data(), packed.size() - 1, &back, &why));
    CHECK(sg::Pack({{L"a.png", {}}, {L"a.png", {}}}).empty());
    CHECK(sg::Pack({{L"../a.png", {}}}).empty() && sg::Pack({{L"c:/a.png", {}}}).empty() && sg::Pack({{L"aux.png", {}}}).empty());
}

TEST(SceneGraphKnowsTheFirstFormatAndTheLibraryFiles) {
    CHECK(sg::FormatOf("<scene format=\"1\" name=\"old\"><base shader=\"s.hlsl\"/></scene>") == 1);
    CHECK(sg::FormatOf(Scene("<fill/>")) == 2 && sg::FormatOf("<theme/>") == 0 && sg::FormatOf("not xml") == 0);
    // A scene exported from the library carries its textures as they are.
    sg::Document d;
    std::wstring why;
    CHECK(Parses("<assets><image id=\"sky\" file=\"textures/sky.tex\"/><mask id=\"m\" file=\"textures/m.tex\"/></assets><fill/>", &why));
    if (!why.empty()) std::wprintf(L"    %s\n", why.c_str());
    CHECK(sg::Parse(Scene("<assets><image id=\"sky\" file=\"textures/sky.tex\"/><video id=\"clip\" file=\"video.mp4\"/>"
                          "<lottie id=\"birds\" file=\"lottie/birds.json\"/><shader id=\"rays\" kind=\"layer\" file=\"shaders/rays.hlsl\"/></assets><fill/>"),
                    sg::Mode::Stored, &d, &why));
    if (!why.empty()) std::wprintf(L"    %s\n", why.c_str());
    const std::vector<std::wstring> files{L"textures/sky.tex", L"textures/clip.tex", L"video.mp4", L"lottie/birds.json",
                                          L"shaders/rays.hlsl", L"shaders/rays.dxbc"};
    CHECK(sg::LibraryFiles(d) == files);
}

// How large each picture can appear on a 4K screen, where a unit of a 1920 x 1080 stage is two
// pixels: from the boxes above it and the highest each can be scaled, or 0 where that has no bound.
TEST(SceneGraphReckonsHowLargeEachPictureCanAppear) {
    const std::map<std::wstring, sg::Size> sizes{{L"a.png", {4000, 2160}}, {L"b.png", {1000, 500}}, {L"c.png", {500, 250}},
                                                 {L"f0.png", {100, 100}}, {L"f1.png", {200, 200}}};
    auto most = [&](const std::string &body, const std::wstring &file, std::vector<sg::Size> screens = {{3840, 2160}}) {
        sg::Document d; std::wstring why;
        const std::string assets = "<assets><image id=\"a\" file=\"a.png\"/><image id=\"b\" file=\"b.png\"/><image id=\"c\" file=\"c.png\"/>"
                                   "<frames id=\"f\"><frame file=\"f0.png\"/><frame file=\"f1.png\"/></frames></assets>";
        const size_t settings = body.find("</settings>");
        const std::string text = settings == std::string::npos ? assets + body : body.substr(0, settings + 11) + assets + body.substr(settings + 11);
        if (!sg::Parse(Scene(text), sg::Mode::Package, &d, &why)) { std::fwprintf(stderr, L"    %s\n", why.c_str()); return -1.0; }
        const auto all = sg::MostScreenPixels(d, [&](const std::wstring &f) {
            const auto it = sizes.find(f);
            return it == sizes.end() ? sg::Size{} : it->second;
        }, screens);
        const auto it = all.find(file);
        return it == all.end() ? -1.0 : it->second;
    };
    auto about = [](double a, double b) {
        const bool ok = std::abs(a - b) < 1e-6;
        if (!ok) std::printf("    got %g want %g\n", a, b);
        return ok;
    };
    // At its own size a picture's pixel is a unit; at 540 points high the 2160-pixel picture is a quarter.
    CHECK(about(most("<layer source=\"b\"/>", L"b.png"), 2));
    CHECK(about(most("<layer source=\"a\" height=\"540\"/>", L"a.png"), .5));
    CHECK(about(most("<layer source=\"a\" height=\"540\"/>", L"b.png"), 0));  // shown by no node
    // A larger screen, scale, breathing and the camera's zoom reach it as far as they can go.
    CHECK(about(most("<layer source=\"a\" height=\"540\"/>", L"a.png", {{3840, 2160}, {7680, 2160}}), 1));
    CHECK(about(most("<layer source=\"a\" height=\"540\" scale=\"1.5\" scale-x=\"2\"/>", L"a.png"), 1.5));
    CHECK(about(most("<layer source=\"a\" height=\"540\"><wave property=\"scale\" amplitude=\"0.02\" period=\"4\"/></layer>", L"a.png"), .51));
    CHECK(about(most("<camera><drive property=\"scale\" by=\"wake\" from=\"1\" to=\"1.08\"/></camera>"
                    "<layer source=\"a\" height=\"540\" depth=\"0.4\"/>", L"a.png"), .5 * 1.032));
    CHECK(about(most("<camera><drive property=\"scale\" by=\"wake\" from=\"1\" to=\"1.08\"/></camera>"
                    "<layer source=\"a\" height=\"540\" space=\"screen\"/>", L"a.png"), .5));
    // A bezier key may overshoot: between 1 and 2 with control points at 1.5 it reaches 2.5.
    CHECK(about(most("<layer source=\"b\"><keys property=\"scale\" duration=\"2\"><key at=\"0\" value=\"1\" ease=\"bezier\" "
                    "bezier=\"0.3 1.5 0.7 1.5\"/><key at=\"2\" value=\"2\"/></keys></layer>", L"b.png"), 5));
    // A scale a setting chooses reaches the setting's highest.
    CHECK(about(most("<settings><number id=\"k\" label=\"K\" min=\"0.5\" max=\"3\" step=\"0.1\" default=\"1\"/></settings>"
                    "<layer source=\"b\" scale=\"$k\"/>", L"b.png"), 6));
    // A group with a size scales its content into it; a frame sequence's box is its first frame's.
    CHECK(about(most("<group height=\"540\"><layer source=\"a\"/><layer source=\"b\" x=\"100\"/></group>", L"a.png"), .5));
    CHECK(about(most("<group><layer source=\"f\" width=\"50\"/></group>", L"f0.png"), 1));
    CHECK(about(most("<group><layer source=\"f\" width=\"50\"/></group>", L"f1.png"), .5));
    // A picture the user can replace keeps its default's box, so its group still has a fixed size.
    CHECK(about(most("<settings><image id=\"look\" label=\"L\" default=\"a\"/></settings>"
                    "<group height=\"540\"><layer source=\"$look\"/><layer source=\"b\"/></group>", L"b.png"), .5));
    // A choice of pictures: each by its own box.
    CHECK(about(most("<settings><choice id=\"pick\" label=\"P\" default=\"b\"><option value=\"b\" label=\"B\"/><option value=\"c\" label=\"C\"/>"
                    "</choice></settings><layer source=\"$pick\" width=\"250\"/>", L"c.png"), 1));
    CHECK(about(most("<settings><choice id=\"pick\" label=\"P\" default=\"b\"><option value=\"b\" label=\"B\"/><option value=\"c\" label=\"C\"/>"
                    "</choice></settings><layer source=\"$pick\" width=\"250\"/>", L"b.png"), .5));
    // What has no bound: particles, a size that moves or follows a setting, a sized group whose
    // content can change, a condition on the space, and a picture whose size is not known.
    CHECK(about(most("<particles source=\"b\"/>", L"b.png"), 0));
    CHECK(about(most("<layer source=\"b\" width=\"300\"><wave property=\"width\" amplitude=\"10\" period=\"3\"/></layer>", L"b.png"), 0));
    CHECK(about(most("<settings><number id=\"w\" label=\"W\" min=\"10\" max=\"900\" step=\"1\" default=\"300\"/></settings>"
                    "<layer source=\"b\" width=\"$w\"/>", L"b.png"), 0));
    CHECK(about(most("<group height=\"540\"><layer source=\"a\"/><layer source=\"b\" when=\"clock.period=night\"/></group>", L"a.png"), 0));
    CHECK(about(most("<group><layer source=\"a\" height=\"540\"/><layer source=\"b\" when=\"clock.period=night\"/></group>", L"a.png"), .5));
    sg::Document d; std::wstring why;
    CHECK(sg::Parse(Scene("<assets><image id=\"x\" file=\"x.png\"/></assets><layer source=\"x\"/>"), sg::Mode::Package, &d, &why));
    CHECK(sg::MostScreenPixels(d, [](const std::wstring &) { return sg::Size{}; }, {{3840, 2160}}).at(L"x.png") == 0);
}
