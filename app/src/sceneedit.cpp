#include "sceneedit.h"

#include <algorithm>
#include <cmath>
#include <cwchar>
#include <set>

#include "animelogon/i18n.h"
#include "animelogon/log.h"
#include "animelogon/scenegraph.h"
#include "animelogon/scenestage.h"
#include "animelogon/secure.h"
#include "animelogon/text.h"
#include "animelogon/xml.h"

#include "base64.h"

using namespace animelogon;
namespace sg = animelogon::scenegraph;
using xml::Element;

namespace app::sceneedit {
namespace {

// The stage's shorter side, in points.
constexpr double kStageSide = 1080;
// The longest side of a picture particles wear: they are small, and there are many.
constexpr int kMaxWorn = 256;
// What the ids of layers cut out of a picture begin with ("cut-1"), which names them (DefaultName).
constexpr const wchar_t *kCut = L"cut";
// What an area of a particles layer's is called when it is where they are born: "<layer>#emit" (sceneedit.h AreaId).
constexpr const wchar_t *kEmitArea = L"#emit";

bool IsLayer(const Element &e) { return e.name == L"layer" || e.name == L"fill" || e.name == L"particles" || e.name == L"group"; }
bool IsMotion(const Element &e) { return e.name == L"keys" || e.name == L"wave" || e.name == L"wander" || e.name == L"drive"; }
bool IsEffect(const Element &e) { return e.name == L"effect"; }

std::wstring Get(const Element &e, const wchar_t *name) {
    const std::wstring *v = e.Find(name);
    return v ? *v : std::wstring();
}
void Put(Element *e, const std::wstring &name, const std::optional<std::wstring> &value) {
    auto &list = e->attributes;
    const auto it = std::find_if(list.begin(), list.end(), [&](const auto &a) { return a.first == name; });
    if (!value) {
        if (it != list.end()) list.erase(it);
    } else if (it != list.end()) {
        it->second = *value;
    } else {
        list.emplace_back(name, *value);
    }
}

// The assets an element names: its source (particles may wear several, apart by spaces), its mask, the mask
// particles are born on, and its rig.
std::vector<std::wstring> Named(const Element &e) {
    std::vector<std::wstring> out;
    const std::wstring source = Get(e, L"source");
    if (e.name != L"particles") out.push_back(source);
    else
        for (size_t i = 0; i < source.size();) {
            const size_t end = std::min(source.find(L' ', i), source.size());
            if (end > i) out.push_back(source.substr(i, end - i));
            i = end + 1;
        }
    for (const wchar_t *name : {L"mask", L"emit-mask", L"rig"}) out.push_back(Get(e, name));
    out.erase(std::remove(out.begin(), out.end(), std::wstring()), out.end());
    return out;
}
// What particles wear, as the format writes it.
std::wstring Joined(const std::vector<std::wstring> &words) {
    std::wstring s;
    for (const auto &w : words) s += (s.empty() ? L"" : L" ") + w;
    return s;
}

using scenedrag::Text;
bool Number(const std::wstring &s, double *out) {
    wchar_t *end = nullptr;
    *out = wcstod(s.c_str(), &end);
    return !s.empty() && end == s.c_str() + s.size() && std::isfinite(*out);
}

// `fn` for every element under `e`, `e` too.
template <class E, class F> void Each(E &e, const F &fn) {
    fn(e);
    for (auto &c : e.children) Each(c, fn);
}

Result Refuse(const char *key) { return {nullptr, i18n::Tr(key), {}}; }
Result Refuse(const char *key, size_t n) { return {nullptr, i18n::Tr(key, {{L"n", std::to_wstring(n)}}), {}}; }

// A scene being edited: the document's elements, which an edit changes as it likes, and what makes a
// moment of them again (Done).
class Scene {
public:
    explicit Scene(const Moment &m) : chosen(m.chosen), clicks(m.clicks), names_(m.names), pixels_(m.scene.pixels) {
        sg::Document d;
        std::wstring why;
        ok_ = sg::Parse(m.scene.document, sg::Mode::Package, &d, &why);
        if (ok_) root = std::move(d.xml);
        else ALOG(L"project: the scene does not read: %s", why.c_str());
    }
    explicit Scene(Element made) : root(std::move(made)), ok_(true) {}

    Element root;
    std::vector<std::wstring> made;
    project::Chosen chosen;
    project::Clicks clicks;

    struct At {
        Element *parent = nullptr;
        size_t index = 0;
        Element *operator->() const { return &parent->children[index]; }
        Element &operator*() const { return parent->children[index]; }
        explicit operator bool() const { return parent != nullptr; }
    };
    At Layer(const std::wstring &id) { return Find(&root, id, IsLayer); }
    At Effect(const std::wstring &id) { return Find(&root, id, IsEffect); }
    // Where layers go: the scene itself for an empty id, else a group; null for anything else.
    Element *Parent(const std::wstring &id) {
        if (id.empty()) return &root;
        const At at = Layer(id);
        return at && at->name == L"group" ? &*at : nullptr;
    }
    // What a document says of a bone, "<layer>/<bone>"; made when `make` and it says nothing yet.
    Element *Bone(const std::wstring &id, bool make) {
        const size_t slash = id.find(L'/');
        const At at = slash == std::wstring::npos ? At{} : Layer(id.substr(0, slash));
        if (!at || !at->Find(L"rig")) return nullptr;
        const std::wstring bone = id.substr(slash + 1);
        for (Element &c : at->children)
            if (c.name == L"bone" && Get(c, L"id") == bone) return &c;
        if (!make) return nullptr;
        at->children.push_back({L"bone", {{L"id", bone}}, {}, 0});
        return &at->children.back();
    }
    // The element a motion goes in: the camera for an empty id, made when `make`.
    Element *Mover(const std::wstring &id, bool make) {
        if (id.find(L'/') != std::wstring::npos) return Bone(id, make);
        if (!id.empty()) {
            const At at = Layer(id);
            return at ? &*at : nullptr;
        }
        for (Element &c : root.children)
            if (c.name == L"camera") return &c;
        if (!make) return nullptr;
        root.children.push_back({L"camera", {}, {}, 0});
        return &root.children.back();
    }

    // An id nothing in the scene has: `stem` and the number after the highest in use.
    std::wstring NewId(const std::wstring &stem) const {
        long long most = 0;
        Each(root, [&](const Element &e) {
            const std::wstring id = Get(e, L"id");
            long long n = 0;
            if (id.size() > stem.size() + 1 && id.compare(0, stem.size(), stem) == 0 && id[stem.size()] == L'-' &&
                ParseInt(std::wstring_view(id).substr(stem.size() + 1), &n))
                most = std::max(most, n);
        });
        return stem + L"-" + std::to_wstring(most + 1);
    }

    // `stem` begins the name of its file, which nobody sees; the number is its id's.
    std::wstring AddAsset(const wchar_t *kind, const wchar_t *folder, const std::wstring &pixels, std::wstring stem = L"") {
        Element *assets = nullptr;
        for (Element &c : root.children)
            if (c.name == L"assets") assets = &c;
        if (!assets) assets = &*root.children.insert(root.children.begin(), Element{L"assets", {}, {}, 0});
        const std::wstring id = NewId(kind);
        stem = stem.empty() ? id : stem + id.substr(id.rfind(L'-'));
        assets->children.push_back({kind, {{L"id", id}, {L"file", std::wstring(folder) + L"/" + stem + (kind == std::wstring(L"rig") ? L".rig" : L".png")}}, {}, 0});
        pixels_[id] = pixels;
        return id;
    }
    bool HasAsset(const std::wstring &id) const { return pixels_.count(id) > 0; }
    // How many elements name an asset.
    int Uses(const std::wstring &asset) const {
        int n = 0;
        Each(root, [&](const Element &e) {
            for (const auto &named : Named(e)) n += named == asset;
        });
        return n;
    }
    void SetPixels(const std::wstring &asset, const std::wstring &pixels) {
        pixels_[asset] = pixels;
        // No longer the ready-made shape its file was called after.
        for (Element &c : root.children)
            for (Element &a : c.children)
                if (a.name == L"mask" && Get(a, L"id") == asset) Put(&a, L"file", L"masks/" + asset + L".png");
    }
    // Whether it is an asset of that kind: "image", "mask", "rig".
    bool IsAsset(const std::wstring &id, const wchar_t *kind) const {
        for (const Element &c : root.children)
            for (const Element &a : c.children)
                if (c.name == L"assets" && a.name == kind && Get(a, L"id") == id) return true;
        return false;
    }
    // The image that has just these pixels, or empty.
    std::wstring ImageOf(const std::wstring &pixels) const {
        for (const auto &[id, name] : pixels_)
            if (name == pixels && IsAsset(id, L"image")) return id;
        return {};
    }
    Element *Settings(bool make) {
        for (Element &c : root.children)
            if (c.name == L"settings") return &c;
        if (!make) return nullptr;
        return &*root.children.insert(root.children.begin(), Element{L"settings", {}, {}, 0});
    }
    void Name(const std::wstring &id, const std::wstring &name) {
        if (name.empty()) names_.erase(id);
        else names_[id] = name;
    }
    void ForgetNames(const std::wstring &before) {
        for (auto it = names_.begin(); it != names_.end();) it = it->first.compare(0, before.size(), before) == 0 ? names_.erase(it) : std::next(it);
    }
    std::wstring NameOf(const std::wstring &id) const {
        const auto it = names_.find(id);
        return it == names_.end() ? std::wstring() : it->second;
    }

    static void Insert(Element *parent, int at, Element e) {
        int seen = 0;
        size_t i = 0, after = parent->children.size();
        for (; i < parent->children.size(); ++i)
            if (IsLayer(parent->children[i])) {
                if (at >= 0 && seen++ == at) break;
                after = i + 1;
            }
        parent->children.insert(parent->children.begin() + (i < parent->children.size() ? i : after), std::move(e));
    }

    Result Broken() const { return Refuse("project.refused.unreadable"); }
    bool ok() const { return ok_; }

    Result Done() {
        DropUnused();
        if (Result over = Over(); !over.why.empty()) return over;
        auto m = std::make_shared<Moment>();
        m->scene.document = xml::Write(root);
        if (m->scene.document.size() > sg::kMaxTextBytes) return Refuse("project.refused.size");
        sg::Document d;
        std::wstring why;
        if (!sg::Parse(m->scene.document, sg::Mode::Package, &d, &why)) {
            ALOG(L"project: refused: %s", why.c_str());
            const auto says = [&](const wchar_t *words) { return why.find(words) != std::wstring::npos; };
            return Refuse(says(L"only one keys or drive") ? "project.refused.moved" : says(L"unsuitable kind or range") ? "project.refused.setting_use" : "project.refused.value");
        }
        m->scene.pixels = std::move(pixels_);
        // A layer or an effect that has gone takes its name with it, and a rig those of its chains.
        std::set<std::wstring> layers;
        Each(root, [&](const Element &e) {
            if (IsLayer(e) || IsEffect(e)) layers.insert(Get(e, L"id"));
        });
        for (const auto &[id, name] : names_)
            if (layers.count(id) || m->scene.pixels.count(id.substr(0, id.find(L'/')))) m->names[id] = name;
        if (layers.count(chosen.layer)) m->chosen = chosen;
        if (layers.count(clicks.on)) m->clicks = clicks;
        return {std::move(m), L"", std::move(made)};
    }

private:
    template <class Is> static At Find(Element *in, const std::wstring &id, const Is &is) {
        if (id.empty()) return {};
        for (size_t i = 0; i < in->children.size(); ++i) {
            if (is(in->children[i]) && Get(in->children[i], L"id") == id) return {in, i};
            if (IsLayer(in->children[i]))
                if (const At at = Find(&in->children[i], id, is)) return at;
        }
        return {};
    }

    // Takes out the pictures, masks and rigs nothing names any more, and bones nothing is said of.
    void DropUnused() {
        Each(root, [](Element &e) {
            auto &list = e.children;
            list.erase(std::remove_if(list.begin(), list.end(), [](const Element &c) { return c.name == L"bone" && c.children.empty() && c.attributes.size() < 2; }), list.end());
        });
        std::set<std::wstring> used;
        Each(root, [&](const Element &e) {
            for (const auto &named : Named(e)) used.insert(named);
        });
        for (size_t i = 0; i < root.children.size(); ++i) {
            if (root.children[i].name != L"assets") continue;
            auto &list = root.children[i].children;
            list.erase(std::remove_if(list.begin(), list.end(), [&](const Element &a) { return !used.count(Get(a, L"id")); }), list.end());
            if (list.empty()) root.children.erase(root.children.begin() + i);
            break;
        }
        for (auto it = pixels_.begin(); it != pixels_.end();) it = used.count(it->first) ? std::next(it) : pixels_.erase(it);
        // So with the settings nothing takes its value from.
        std::set<std::wstring> taken;
        for (const Element &c : root.children)
            if (c.name != L"settings")
                Each(c, [&](const Element &e) {
                    for (const auto &[name, value] : e.attributes)
                        // A condition names one as `$id`, `!$id` or `$id=word`.
                        if (const size_t at = value.compare(0, 2, L"!$") == 0 ? 2 : 1; value.size() >= at && value[at - 1] == L'$')
                            taken.insert(value.substr(at, value.find(L'=', at) - at));
                });
        if (Element *settings = Settings(false)) {
            auto &list = settings->children;
            list.erase(std::remove_if(list.begin(), list.end(), [&](const Element &e) { return !taken.count(Get(e, L"id")); }), list.end());
            if (list.empty()) root.children.erase(root.children.begin() + (settings - root.children.data()));
        }
    }

    // What there is too much of, or too little, which the reader says only in words for an author.
    Result Over() const {
        size_t layers = 0, effects = 0, emitters = 0, deepest = 0;
        double particles = 0;
        Result over;
        auto refuse = [&](const char *key, size_t n) {
            if (over.why.empty()) over = Refuse(key, n);
        };
        const std::function<void(const Element &, size_t)> walk = [&](const Element &in, size_t depth) {
            size_t own = 0, motions = 0;
            for (const Element &c : in.children) {
                own += IsEffect(c);
                motions += IsMotion(c);
                if (c.name == L"keys" && c.children.size() > sg::kMaxKeys) refuse("project.refused.keys", sg::kMaxKeys);
                if (!IsLayer(c)) continue;
                ++layers;
                if (c.name == L"particles") {
                    ++emitters;
                    double most = 0;
                    particles += Number(Get(c, L"max"), &most) ? most : 2000;
                }
                if (c.name == L"group") deepest = std::max(deepest, depth + 1);
                walk(c, depth + 1);
            }
            effects += own;
            if (own > sg::kMaxEffectsPerNode) refuse("project.refused.layer_effects", sg::kMaxEffectsPerNode);
            if (motions > sg::kMaxMotionsPerNode) refuse("project.refused.motions", sg::kMaxMotionsPerNode);
        };
        walk(root, 0);
        if (!layers) refuse("project.refused.last", 0);
        if (layers > sg::kMaxNodes) refuse("project.refused.layers", sg::kMaxNodes);
        if (deepest > sg::kMaxNesting) refuse("project.refused.nesting", sg::kMaxNesting);
        if (effects > sg::kMaxEffects) refuse("project.refused.effects", sg::kMaxEffects);
        if (emitters > sg::kMaxEmitters) refuse("project.refused.emitters", sg::kMaxEmitters);
        if (particles > (double)sg::kMaxParticles) refuse("project.refused.particles", sg::kMaxParticles);
        size_t pictures = 0, rigs = 0;
        for (const Element &c : root.children)
            for (const Element &a : c.children)
                if (c.name == L"assets") ++(a.name == L"rig" ? rigs : pictures);
        if (rigs > sg::kMaxRigs) refuse("project.refused.rigs", sg::kMaxRigs);
        if (pictures > sg::kMaxImages) refuse("project.refused.pictures", sg::kMaxImages);
        return over;
    }

    std::map<std::wstring, std::wstring> names_, pixels_;
    bool ok_ = false;
};

// Adds a layer and answers with it.
Result AddLayer(Scene &s, Element e, const Place &place) {
    Element *parent = s.Parent(place.parent);
    if (!parent) return Refuse("project.refused.gone");
    const std::wstring id = Get(e, L"id");
    Scene::Insert(parent, place.at, std::move(e));
    s.made.push_back(id);
    return s.Done();
}

// Whether a layer's box is the box it is in: one that fills it, or a fill or particles without a size.
bool TakesBox(const Element &e) {
    if (Get(e, L"full") == L"true") return true;
    return (e.name == L"fill" || e.name == L"particles") && (!e.Find(L"width") || !e.Find(L"height"));
}
// Whether layers are drawn the same in a group without a size as outside it. Such a group's box is what
// holds its layers: only layers that all have boxes of their own, or that all take the box they are in
// and lie just over it, are unchanged by it. What is placed by the screen is so only at the top level.
bool SameInGroup(const std::vector<const Element *> &layers) {
    size_t taking = 0;
    for (const Element *e : layers) {
        if (Get(*e, L"space") == L"screen") return false;
        if (!TakesBox(*e)) continue;
        ++taking;
        for (const wchar_t *name : {L"x", L"y", L"width", L"height", L"anchor"})
            if (Get(*e, L"full") != L"true" && e->Find(name)) return false;
    }
    return taking == 0 || taking == layers.size();
}

void Change(Element *e, const Values &values) {
    for (const auto &[name, value] : values) Put(e, name, value);
}
// Ids are the scene's to give, and what an effect is stays.
bool Fixed(const Values &values, bool effect) {
    return std::any_of(values.begin(), values.end(), [effect](const auto &v) {
        return v.first == L"id" || (effect && (v.first == L"type" || v.first == L"source"));
    });
}

// Puts what `to` has of the places, sizes and turns of the layers `concerned` into the document, where `was`,
// the document as it is read, has something else.
bool PutPlaces(Scene &s, const sg::Document &to, const sg::Document &was, const std::function<bool(const sg::Node &)> &concerned);

Element MotionElement(const Motion &m) {
    Element e{m.kind, m.attributes, {}, 0};
    for (const auto &key : m.keys) e.children.push_back({L"key", key, {}, 0});
    return e;
}
Scene::At MotionAt(Element *in, int at) {
    for (size_t i = 0; in && i < in->children.size(); ++i)
        if (IsMotion(in->children[i]) && at-- == 0) return {in, i};
    return {};
}

// The name of a layer the person has not named: what it is, and its number. A picture's part cut out of it
// (CutOut) is its foreground; those after the first have their number.
std::wstring DefaultName(const std::wstring &id, const std::wstring &kind) {
    const size_t dash = id.rfind(L'-');
    long long n = 0;
    if (dash == std::wstring::npos || !ParseInt(std::wstring_view(id).substr(dash + 1), &n)) return id;
    const std::wstring stem = id.substr(0, dash);
    if (stem == kCut && kind == L"layer") return n > 1 ? i18n::Tr("project.layer.cut") + L" " + std::to_wstring(n) : i18n::Tr("project.layer.cut");
    if (stem != kind) return id;
    return i18n::Tr("project.layer." + ToUtf8(kind), {{L"n", std::to_wstring(n)}});
}

}  // namespace

Result FromPicture(const std::wstring &name, const std::wstring &pixels, int width, int height, const std::vector<Cut> &cuts) {
    if (width <= 0 || height <= 0 || pixels.empty()) return Refuse("project.refused.value");
    const double unit = std::min(kStageSide / std::min(width, height), 16384.0 / std::max(width, height));
    auto side = [unit](int v) { return std::to_wstring(std::clamp((int)std::lround(v * unit), 16, 16384)); };
    std::wstring called(Trim(name.substr(0, 64)));
    if (called.empty()) called = i18n::Tr("project.unnamed");
    Scene s(Element{L"scene", {{L"format", std::to_wstring(sg::kFormat)}, {L"name", called}, {L"width", side(width)}, {L"height", side(height)}}, {}, 0});
    const std::wstring image = s.AddAsset(L"image", L"pictures", pixels);
    for (const Cut &c : cuts) {
        const std::wstring source = c.picture.empty() ? image : s.AddAsset(L"image", L"pictures", c.picture);
        const bool usable = !c.id.empty() && c.id.back() != L'-' && !s.Layer(c.id);
        const std::wstring id = usable ? c.id : s.NewId(L"layer");
        Element e{L"layer", {{L"id", id}, {L"source", source}, {L"full", L"true"}}, {}, 0};
        if (!c.mask.empty()) Put(&e, L"mask", s.AddAsset(L"mask", L"masks", c.mask));
        s.Name(id, c.name);
        Scene::Insert(&s.root, -1, std::move(e));
    }
    return AddLayer(s, {L"layer", {{L"id", s.NewId(L"layer")}, {L"source", image}, {L"full", L"true"}}, {}, 0}, {L"", 0});
}
Result FromPicture(const std::wstring &name, const std::wstring &pixels, int width, int height) { return FromPicture(name, pixels, width, height, {}); }

Result FromLayers(const std::wstring &name, const std::wstring &background, int width, int height, const std::vector<Brought> &layers) {
    const Result made = FromPicture(name, background, width, height);
    if (!made) return made;
    Scene s(*made.moment);
    if (!s.ok()) return s.Broken();
    double stageWidth = 0, stageHeight = 0;
    Number(Get(s.root, L"width"), &stageWidth);
    Number(Get(s.root, L"height"), &stageHeight);
    const double across = stageWidth / width, down = stageHeight / height;
    // Layers are made with their own groups' ids taken, so their numbers rise from the bottom up.
    const std::function<bool(Element *, const std::vector<Brought> &, size_t)> add = [&](Element *parent, const std::vector<Brought> &list, size_t depth) {
        for (const Brought &b : list) {
            if (depth > sg::kMaxNesting) return false;
            Element e{b.group ? L"group" : L"layer", {{L"id", s.NewId(b.group ? L"group" : L"layer")}}, {}, 0};
            if (!b.group) {
                if (b.pixels.empty() || !(b.width > 0 && b.height > 0)) return false;
                Put(&e, L"source", s.AddAsset(L"image", L"pictures", b.pixels));
                Put(&e, L"x", Text(b.x * across));
                Put(&e, L"y", Text(b.y * down));
                Put(&e, L"width", Text(std::max(b.width * across, 0.0001)));
                Put(&e, L"height", Text(std::max(b.height * down, 0.0001)));
            }
            if (b.opacity < 1) Put(&e, L"opacity", Text(std::clamp(b.opacity, 0.0, 1.0)));
            if (!b.blend.empty()) Put(&e, L"blend", b.blend);
            if (b.hidden) Put(&e, L"hidden", L"true");
            std::wstring called(Trim(b.name));
            for (wchar_t &c : called)
                if (c < 32 || c == 127) c = L' ';
            called = std::wstring(Trim(called.substr(0, 64)));
            if (!called.empty() && IS_HIGH_SURROGATE(called.back())) called.pop_back();
            s.Name(Get(e, L"id"), called);
            Scene::Insert(parent, -1, std::move(e));
            if (b.group) {
                Element *group = &parent->children.back();
                for (size_t i = parent->children.size(); i-- > 0;)
                    if (IsLayer(parent->children[i])) {
                        group = &parent->children[i];
                        break;
                    }
                if (!add(group, b.children, depth + 1)) return false;
            }
        }
        return true;
    };
    if (!add(&s.root, layers, 0)) return Refuse("project.refused.value");
    return s.Done();
}

std::vector<Top> Tops(const Moment &m) {
    std::vector<Top> tops;
    const Scene s(m);
    std::map<std::wstring, int> alike;
    for (const Element &e : s.root.children)
        if (IsLayer(e)) {
            const std::wstring id = Get(e, L"id"), preset = e.name == L"particles" ? Get(e, L"preset") : L"";
            std::wstring name = s.NameOf(id);
            // Particles are called what falls, and the later ones alike numbered, as the page does (scenewords.ts).
            if (const std::string key = "particles." + ToUtf8(preset); name.empty() && !preset.empty() && i18n::Has(key)) {
                name = i18n::Tr(key);
                if (const int n = ++alike[preset]; n > 1) name += L" " + std::to_wstring(n);
            }
            tops.push_back({id, name.empty() ? DefaultName(id, e.name) : name, e.Find(L"hidden") != nullptr});
        }
    return tops;
}

Result GiveIds(const Moment &m, const std::set<std::wstring> &taken) {
    Scene s(m);
    if (!s.ok()) return s.Broken();
    for (Element &e : s.root.children) {
        const std::wstring old = Get(e, L"id");
        if (!IsLayer(e) || !taken.count(old)) continue;
        std::wstring id = s.NewId(e.name);
        for (int n = 1; taken.count(id) || s.Layer(id); ++n) id = e.name + L"-" + std::to_wstring(n);
        Put(&e, L"id", id);
        s.Name(id, s.NameOf(old));
        s.Name(old, L"");
    }
    return s.Done();
}

Result AddPicture(const Moment &m, const std::wstring &pixels, const Place &place) {
    Scene s(m);
    if (!s.ok()) return s.Broken();
    const std::wstring image = s.AddAsset(L"image", L"pictures", pixels);
    // In the middle, as large as it can be without being cut.
    return AddLayer(s, {L"layer", {{L"id", s.NewId(L"layer")}, {L"source", image}, {L"full", L"true"}, {L"fit", L"contain"}}, {}, 0}, place);
}

Result AddFill(const Moment &m, const std::wstring &color, const Place &place) {
    Scene s(m);
    if (!s.ok()) return s.Broken();
    return AddLayer(s, {L"fill", {{L"id", s.NewId(L"fill")}, {L"color", color.empty() ? L"#000000" : color}}, {}, 0}, place);
}

Result AddGroup(const Moment &m, const Place &place) {
    Scene s(m);
    if (!s.ok()) return s.Broken();
    return AddLayer(s, {L"group", {{L"id", s.NewId(L"group")}}, {}, 0}, place);
}

Result AddParticles(const Moment &m, const std::wstring &preset, const Place &place) {
    Scene s(m);
    if (!s.ok()) return s.Broken();
    return AddLayer(s, {L"particles", {{L"id", s.NewId(L"particles")}, {L"preset", preset}}, {}, 0}, place);
}

Result Remove(const Moment &m, const std::vector<std::wstring> &ids) {
    Scene s(m);
    if (!s.ok()) return s.Broken();
    if (ids.empty()) return Refuse("project.refused.gone");
    for (const std::wstring &id : ids) {
        // One in a group removed before it has gone with that group.
        if (const Scene::At at = s.Layer(id)) at.parent->children.erase(at.parent->children.begin() + at.index);
        else if (Scene fresh(m); !fresh.Layer(id)) return Refuse("project.refused.gone");
    }
    return s.Done();
}

Result Duplicate(const Moment &m, const std::wstring &id) {
    Scene s(m);
    if (!s.ok()) return s.Broken();
    const Scene::At at = s.Layer(id);
    if (!at) return Refuse("project.refused.gone");
    Element *parent = at.parent;
    const size_t next = at.index + 1;
    parent->children.insert(parent->children.begin() + next, Element(*at));
    // Each layer and effect of the copy gets an id of its own, in place, so that the next one sees it; an
    // effect's motions name it by its id.
    const std::function<void(Element *)> fresh = [&](Element *e) {
        const std::wstring old = Get(*e, L"id"), given = s.NewId(e->name);
        Put(e, L"id", given);
        s.Name(given, s.NameOf(old));
        for (Element &c : e->children)
            if (IsEffect(c)) {
                const std::wstring was = Get(c, L"id"), now = s.NewId(was.substr(0, was.rfind(L'-')));
                Put(&c, L"id", now);
                s.Name(now, s.NameOf(was));
                for (Element &motion : e->children)
                    if (const std::wstring p = Get(motion, L"property"); IsMotion(motion) && p.compare(0, was.size() + 1, was + L".") == 0)
                        Put(&motion, L"property", now + p.substr(was.size()));
            }
        for (Element &c : e->children)
            if (IsLayer(c)) fresh(&c);
    };
    fresh(&parent->children[next]);
    s.made.push_back(Get(parent->children[next], L"id"));
    return s.Done();
}

Result Move(const Moment &m, const std::vector<std::wstring> &ids, const Place &place, const scenedrag::Canvas &canvas) {
    Scene s(m);
    if (!s.ok()) return s.Broken();
    const std::set<std::wstring> moving(ids.begin(), ids.end());
    if (moving.empty()) return Refuse("project.refused.gone");
    for (const std::wstring &id : moving) {
        const Scene::At at = s.Layer(id);
        if (!at) return Refuse("project.refused.gone");
        bool inside = id == place.parent;
        if (!place.parent.empty()) Each(*at, [&](const Element &e) { inside = inside || (IsLayer(e) && Get(e, L"id") == place.parent); });
        if (inside) return Refuse("project.refused.into_itself");
    }
    // The layer they go under: the first at `at` or over it that stays.
    std::wstring under;
    {
        const Element *parent = s.Parent(place.parent);
        if (!parent) return Refuse("project.refused.gone");
        int seen = 0;
        for (const Element &c : parent->children)
            if (IsLayer(c) && seen++ >= place.at && place.at >= 0 && !moving.count(Get(c, L"id")) && under.empty()) under = Get(c, L"id");
    }
    // Out of wherever they are, from the bottom up; what is in a group that moves goes with it.
    std::vector<Element> taken;
    const std::function<void(Element *)> take = [&](Element *in) {
        for (size_t i = 0; i < in->children.size();) {
            Element &c = in->children[i];
            if (IsLayer(c) && moving.count(Get(c, L"id"))) {
                taken.push_back(std::move(c));
                in->children.erase(in->children.begin() + i);
                continue;
            }
            if (c.name == L"group") take(&c);
            ++i;
        }
    };
    take(&s.root);
    for (Element &e : taken) {
        Element *parent = s.Parent(place.parent);
        if (const Scene::At at = s.Layer(under)) at.parent->children.insert(at.parent->children.begin() + at.index, std::move(e));
        else Scene::Insert(parent, -1, std::move(e));
    }
    Result done = s.Done();
    if (!done || !(canvas.width > 0)) return done;
    sg::Document before, now;
    if (!sg::Parse(m.scene.document, sg::Mode::Package, &before, nullptr) || !sg::Parse(done.moment->scene.document, sg::Mode::Package, &now, nullptr)) return s.Broken();
    sg::Document carried = now;
    switch (scenedrag::Carry(&carried, before, canvas, ids)) {
    case scenedrag::Refusal::None: break;
    case scenedrag::Refusal::Around: return Refuse("project.refused.group_fills");
    case scenedrag::Refusal::Shape: return Refuse("project.refused.move_shape");
    default: return Refuse("project.refused.value");
    }
    Scene placed(*done.moment);
    if (!placed.ok() || !PutPlaces(placed, carried, now, [](const sg::Node &) { return true; })) return placed.Broken();
    return placed.Done();
}

Result Group(const Moment &m, const std::vector<std::wstring> &ids) {
    Scene s(m);
    if (!s.ok()) return s.Broken();
    const std::set<std::wstring> in(ids.begin(), ids.end());
    const Scene::At first = in.empty() ? Scene::At{} : s.Layer(*in.begin());
    if (!first) return Refuse("project.refused.gone");
    Element *parent = first.parent;
    std::vector<const Element *> layers;
    size_t top = 0;
    for (size_t i = 0; i < parent->children.size(); ++i)
        if (IsLayer(parent->children[i]) && in.count(Get(parent->children[i], L"id"))) {
            layers.push_back(&parent->children[i]);
            top = i;
        }
    // The camera moves a group as one, by the group's depth.
    const std::wstring *depth = layers.empty() ? nullptr : layers.front()->Find(L"depth");
    const bool alike = std::all_of(layers.begin(), layers.end(), [&](const Element *e) { return Get(*e, L"depth") == (depth ? *depth : L""); });
    if (layers.size() != in.size() || !alike || !SameInGroup(layers)) return Refuse("project.refused.group_mixed");
    Element group{L"group", {{L"id", s.NewId(L"group")}}, {}, 0};
    if (depth) Put(&group, L"depth", *depth);
    for (const Element *e : layers) group.children.push_back(*e);
    s.made.push_back(Get(group, L"id"));
    parent->children.insert(parent->children.begin() + top + 1, std::move(group));
    for (size_t i = top + 1; i-- > 0;)
        if (IsLayer(parent->children[i]) && in.count(Get(parent->children[i], L"id"))) parent->children.erase(parent->children.begin() + i);
    return s.Done();
}

Result Ungroup(const Moment &m, const std::wstring &id) {
    Scene s(m);
    if (!s.ok()) return s.Broken();
    const Scene::At at = s.Layer(id);
    if (!at || at->name != L"group") return Refuse("project.refused.gone");
    const Element group = *at;
    std::vector<Element> layers;
    std::vector<const Element *> in;
    bool plain = true;
    for (const Element &c : group.children) {
        if (IsLayer(c)) layers.push_back(c);
        else plain = false;  // an effect or a motion of the group's own
    }
    for (const Element &c : layers) in.push_back(&c);
    double x = 0, y = 0;
    for (const auto &[name, value] : group.attributes) {
        if (name == L"x") plain = plain && Number(value, &x);
        else if (name == L"y") plain = plain && Number(value, &y);
        else if (name != L"id" && name != L"depth") plain = false;
    }
    if (!plain || !SameInGroup(in)) return Refuse("project.refused.ungroup");
    for (Element &c : layers) {
        if (at.parent == &s.root) Put(&c, L"depth", group.Find(L"depth") ? std::optional(*group.Find(L"depth")) : std::nullopt);
        if (x == 0 && y == 0) continue;
        // Where the group was is where its layers are measured from.
        double cx = 0, cy = 0;
        bool movable = !TakesBox(c) && (!c.Find(L"x") || Number(Get(c, L"x"), &cx)) && (!c.Find(L"y") || Number(Get(c, L"y"), &cy));
        // Keys and drive set a place rather than add to it.
        for (const Element &motion : c.children)
            if ((motion.name == L"keys" || motion.name == L"drive") && (Get(motion, L"property") == L"x" || Get(motion, L"property") == L"y")) movable = false;
        if (!movable) return Refuse("project.refused.ungroup");
        if (x != 0) Put(&c, L"x", Text(cx + x));
        if (y != 0) Put(&c, L"y", Text(cy + y));
    }
    for (const Element &c : layers) s.made.push_back(Get(c, L"id"));
    auto &list = at.parent->children;
    list.erase(list.begin() + at.index);
    list.insert(list.begin() + at.index, layers.begin(), layers.end());
    return s.Done();
}

Result Set(const Moment &m, const std::wstring &id, const Values &values, const scenedrag::Canvas &canvas) {
    Scene s(m);
    if (!s.ok()) return s.Broken();
    const Scene::At at = s.Layer(id);
    if (!at) return Refuse("project.refused.gone");
    if (Fixed(values, false)) return Refuse("project.refused.value");
    const bool room = std::any_of(values.begin(), values.end(), [](const auto &v) {
        return v.first == L"x" || v.first == L"y" || v.first == L"width" || v.first == L"height" || v.first == L"anchor" || v.first == L"full" || v.first == L"fit";
    });
    const bool inGroup = at.parent != &s.root;
    // Placed by the screen instead of the stage or the other way round, it stays where it is on the canvas, with
    // the x and y that say so the other way: in percent of the screen's height or in stage points.
    const auto has = [&](const wchar_t *name) { return std::any_of(values.begin(), values.end(), [&](const auto &v) { return v.first == name; }); };
    const bool respaced = has(L"space") && !has(L"x") && !has(L"y") && !inGroup;
    Change(&*at, values);
    Result done = s.Done();
    if (!done || !(canvas.width > 0) || !(respaced || (room && inGroup))) return done;
    sg::Document before, now;
    if (!sg::Parse(m.scene.document, sg::Mode::Package, &before, nullptr) || !sg::Parse(done.moment->scene.document, sg::Mode::Package, &now, nullptr)) return s.Broken();
    sg::Document kept = now;
    switch (respaced ? scenedrag::Respace(&kept, before, canvas, id) : scenedrag::Keep(&kept, before, canvas, id)) {
    case scenedrag::Refusal::None: break;
    case scenedrag::Refusal::Around: return Refuse("project.refused.group_fills");
    default: return Refuse("project.refused.value");
    }
    Scene placed(*done.moment);
    if (!placed.ok()) return placed.Broken();
    const std::function<bool(const sg::Node &)> round = [&](const sg::Node &n) { return n.id == id || std::any_of(n.children.begin(), n.children.end(), round); };
    if (!PutPlaces(placed, kept, now, round)) return Refuse("project.refused.gone");
    return placed.Done();
}

Result Rename(const Moment &m, const std::wstring &id, const std::wstring &name) {
    Scene s(m);
    if (!s.ok()) return s.Broken();
    const std::wstring called(Trim(name));
    const bool writable = called.size() <= 64 && std::none_of(called.begin(), called.end(), [](wchar_t c) { return c < 32 || c == 127; });
    if (!writable || (id.empty() && called.empty())) return Refuse("project.refused.name");
    if (id.empty()) {
        Put(&s.root, L"name", called);
    } else {
        // A chain of bones is "<rig>/<chain>".
        const size_t slash = id.find(L'/');
        if (slash == std::wstring::npos ? !s.Layer(id) && !s.Effect(id) : !s.IsAsset(id.substr(0, slash), L"rig")) return Refuse("project.refused.gone");
        s.Name(id, called);
    }
    return s.Done();
}

Result AddEffect(const Moment &m, const std::wstring &id, const std::wstring &type, int at, const Values &values, const std::wstring &as) {
    Scene s(m);
    if (!s.ok()) return s.Broken();
    const Scene::At layer = s.Layer(id);
    if (!layer) return Refuse("project.refused.gone");
    const auto types = sg::EffectTypes();
    if (std::find(types.begin(), types.end(), type) == types.end() || Fixed(values, true)) return Refuse("project.refused.value");
    if (as.size() > 20 || std::any_of(as.begin(), as.end(), [](wchar_t c) { return c < L'a' || c > L'z'; })) return Refuse("project.refused.value");
    Element e{L"effect", {{L"id", s.NewId(as.empty() ? type : as)}, {L"type", type}}, {}, 0};
    Change(&e, values);
    s.made.push_back(Get(e, L"id"));
    // Among the effects; the others of a layer's children have no order with them.
    auto &list = layer->children;
    size_t to = 0;
    int seen = 0;
    for (size_t i = 0; i < list.size(); ++i)
        if (IsEffect(list[i])) {
            if (at >= 0 && seen++ == at) break;
            to = i + 1;
        }
    list.insert(list.begin() + to, std::move(e));
    return s.Done();
}

Result RemoveEffect(const Moment &m, const std::wstring &effect) {
    Scene s(m);
    if (!s.ok()) return s.Broken();
    const Scene::At at = s.Effect(effect);
    if (!at) return Refuse("project.refused.gone");
    auto &list = at.parent->children;
    list.erase(list.begin() + at.index);
    list.erase(std::remove_if(list.begin(), list.end(), [&](const Element &e) {
                   return IsMotion(e) && Get(e, L"property").compare(0, effect.size() + 1, effect + L".") == 0;
               }), list.end());
    return s.Done();
}

Result MoveEffect(const Moment &m, const std::wstring &effect, int at) {
    Scene s(m);
    if (!s.ok()) return s.Broken();
    const Scene::At from = s.Effect(effect);
    if (!from) return Refuse("project.refused.gone");
    auto &list = from.parent->children;
    std::vector<size_t> slots;
    for (size_t i = 0; i < list.size(); ++i)
        if (IsEffect(list[i])) slots.push_back(i);
    std::vector<Element> order;
    size_t was = 0;
    for (size_t i = 0; i < slots.size(); ++i) {
        if (slots[i] == from.index) was = i;
        order.push_back(list[slots[i]]);
    }
    const size_t to = at < 0 ? slots.size() - 1 : std::min<size_t>((size_t)at, slots.size() - 1);
    Element moved = order[was];
    order.erase(order.begin() + was);
    order.insert(order.begin() + to, std::move(moved));
    for (size_t i = 0; i < slots.size(); ++i) list[slots[i]] = std::move(order[i]);
    return s.Done();
}

Result SetEffect(const Moment &m, const std::wstring &effect, const Values &values) {
    Scene s(m);
    if (!s.ok()) return s.Broken();
    const Scene::At at = s.Effect(effect);
    if (!at) return Refuse("project.refused.gone");
    if (Fixed(values, true)) return Refuse("project.refused.value");
    Change(&*at, values);
    return s.Done();
}

Result AddMotion(const Moment &m, const std::wstring &id, const Motion &motion) {
    Scene s(m);
    if (!s.ok()) return s.Broken();
    Element e = MotionElement(motion);
    if (!IsMotion(e)) return Refuse("project.refused.value");
    Element *in = s.Mover(id, true);
    if (!in) return Refuse("project.refused.gone");
    in->children.push_back(std::move(e));
    return s.Done();
}

Result SetMotion(const Moment &m, const std::wstring &id, int at, const Motion &motion) {
    Scene s(m);
    if (!s.ok()) return s.Broken();
    Element e = MotionElement(motion);
    const Scene::At old = at < 0 ? Scene::At{} : MotionAt(s.Mover(id, false), at);
    if (!old) return Refuse("project.refused.gone");
    if (!IsMotion(e)) return Refuse("project.refused.value");
    *old = std::move(e);
    return s.Done();
}

Result RemoveMotion(const Moment &m, const std::wstring &id, int at) {
    Scene s(m);
    if (!s.ok()) return s.Broken();
    const Scene::At old = at < 0 ? Scene::At{} : MotionAt(s.Mover(id, false), at);
    if (!old) return Refuse("project.refused.gone");
    old.parent->children.erase(old.parent->children.begin() + old.index);
    // A camera that does not move is not written.
    auto &list = s.root.children;
    list.erase(std::remove_if(list.begin(), list.end(), [](const Element &e) { return e.name == L"camera" && e.children.empty(); }), list.end());
    return s.Done();
}

Result SetBone(const Moment &m, const std::wstring &id, const Values &values) {
    Scene s(m);
    if (!s.ok()) return s.Broken();
    Element *bone = s.Bone(id, true);
    if (!bone) return Refuse("project.refused.gone");
    for (const auto &[name, value] : values) {
        if (name == L"id") return Refuse("project.refused.value");
        const bool whole = name == L"sway", part = name.compare(0, 5, L"sway.") == 0;
        auto &list = bone->children;
        const auto is = [](const Element &c) { return c.name == L"sway"; };
        if (whole && !value) {
            list.erase(std::remove_if(list.begin(), list.end(), [&](const Element &c) {
                           return is(c) || (IsMotion(c) && Get(c, L"property").compare(0, 5, L"sway.") == 0);
                       }), list.end());
            continue;
        }
        auto sway = std::find_if(list.begin(), list.end(), is);
        if ((whole || part) && sway == list.end()) sway = list.insert(list.begin(), Element{L"sway", {}, {}, 0});
        if (!whole) Put(part ? &*sway : bone, part ? name.substr(5) : name, value);
    }
    return s.Done();
}

Result Bend(const Moment &m, const std::wstring &layer, const std::wstring &rig, const rigedit::Made &made) {
    Scene s(m);
    if (!s.ok()) return s.Broken();
    Scene::At at = s.Layer(layer);
    if (!at || at->name != L"layer") return Refuse("project.refused.gone");
    const std::wstring was = Get(*at, L"rig");
    size_t users = 0;
    Each(s.root, [&](const Element &e) { users += !was.empty() && Get(e, L"rig") == was; });

    // What moves a bone stays with it, under the id it has now, and goes with it.
    std::vector<Element> bones;
    for (const Element &c : at->children) {
        if (c.name != L"bone") continue;
        const auto now = std::find_if(made.bones.begin(), made.bones.end(), [&](const auto &b) { return b.first == Get(c, L"id"); });
        if (!made.rig || now == made.bones.end()) continue;
        bones.push_back(c);
        Put(&bones.back(), L"id", now->second);
    }
    for (const auto &[id, sway] : made.sways) {
        auto bone = std::find_if(bones.begin(), bones.end(), [&, of = id](const Element &e) { return Get(e, L"id") == of; });
        if (bone == bones.end()) bone = bones.insert(bones.end(), Element{L"bone", {{L"id", id}}, {}, 0});
        bone->children.insert(bone->children.begin(), Element{L"sway", sway, {}, 0});
    }
    // The names of the chains, by the rig they are in.
    std::vector<std::pair<std::wstring, std::wstring>> names;
    for (const auto &[old, now] : made.chains) names.emplace_back(now, s.NameOf(was + L"/" + old));
    if (users == 1) s.ForgetNames(was + L"/");
    // A layer that had its rig together with a copy of it gets one of its own.
    const std::wstring asset = !made.rig ? std::wstring() : users == 1 ? was : s.AddAsset(L"rig", L"rigs", rig);
    if (!asset.empty()) {
        s.SetPixels(asset, rig);
        for (const auto &[chain, name] : names) s.Name(asset + L"/" + chain, name);
    }
    // Found again: an asset may have moved the layers along.
    at = s.Layer(layer);
    Put(&*at, L"rig", asset.empty() ? std::nullopt : std::optional(asset));
    auto &list = at->children;
    list.erase(std::remove_if(list.begin(), list.end(), [](const Element &c) { return c.name == L"bone"; }), list.end());
    list.insert(list.end(), bones.begin(), bones.end());
    s.made = made.drawn;
    return s.Done();
}

namespace {
// What an area is of, and the attribute that holds its mask: a layer's or an effect's `mask`; or, for "<layer>#emit"
// (kEmitArea), the `emit-mask` particles are born on. Null when there is no such thing.
Scene::At AreaHolder(Scene &s, const std::wstring &on, std::wstring *attribute) {
    const size_t emit = on.size() > wcslen(kEmitArea) ? on.rfind(kEmitArea) : std::wstring::npos;
    if (emit != std::wstring::npos && emit + wcslen(kEmitArea) == on.size()) {
        *attribute = L"emit-mask";
        const Scene::At at = s.Layer(on.substr(0, emit));
        return at && at->name == L"particles" ? at : Scene::At{};
    }
    *attribute = L"mask";
    const Scene::At layer = s.Layer(on);
    return layer ? layer : s.Effect(on);
}
// Puts a mask where an area keeps it; particles born on one are born on it, and without it at the top again.
void PutArea(Element *e, const std::wstring &attribute, const std::optional<std::wstring> &mask) {
    Put(e, attribute, mask);
    if (attribute == L"emit-mask") Put(e, L"emit", mask ? std::optional<std::wstring>(L"mask") : std::nullopt);
}
}  // namespace

Result AddMask(const Moment &m, const std::wstring &id, const std::wstring &pixels, const std::wstring &area) {
    Scene s(m);
    if (!s.ok()) return s.Broken();
    std::wstring attribute;
    if (!AreaHolder(s, id, &attribute)) return Refuse("project.refused.gone");
    const std::wstring mask = s.AddAsset(L"mask", L"masks", pixels, area);
    // Found after the asset is in: that may have moved the layers along.
    PutArea(&*AreaHolder(s, id, &attribute), attribute, mask);
    s.made.push_back(mask);
    return s.Done();
}

scenedraft::Pixels AreaOf(const std::wstring &area, int width, int height, int edge) {
    scenedraft::Pixels p;
    p.format = scenedraft::Format::Mask;
    if (width < 1 || height < 1 || width > scenedraft::kMaxSide || height > scenedraft::kMaxSide) return p;
    // From 0 to 1 over a fifth of the picture, without a corner at either end.
    const double from = std::clamp(edge, 0, 100) / 100.0;
    const auto soft = [](double v) {
        const double t = std::clamp(v / 0.2, 0.0, 1.0);
        return t * t * (3 - 2 * t);
    };
    std::function<double(double, double)> at;
    if (area == L"whole") at = [](double, double) { return 1.0; };
    else if (area == L"lower") at = [&](double, double v) { return soft(v - from); };
    else if (area == L"upper") at = [&](double, double v) { return soft(from - v); };
    else if (area == L"left") at = [&](double u, double) { return soft(from - u); };
    else if (area == L"right") at = [&](double u, double) { return soft(u - from); };
    else if (area == L"middle") at = [&](double u, double v) { return soft(0.42 - std::hypot(u - 0.5, v - 0.5)); };
    else return p;
    p.width = width;
    p.height = height;
    p.bytes.resize((size_t)width * height);
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x) p.bytes[(size_t)y * width + x] = (uint8_t)std::lround(255 * at((x + 0.5) / width, (y + 0.5) / height));
    return p;
}

std::wstring AreaPixels(const Moment &m, const AreaId &id, std::wstring *mask, bool *shared) {
    if (mask) mask->clear();
    if (shared) *shared = false;
    if (id.chosen) return m.chosen.layer == id.on ? m.chosen.pixels : std::wstring();
    Scene s(m);
    if (!s.ok()) return {};
    std::wstring attribute;
    const Scene::At at = AreaHolder(s, id.on, &attribute);
    const std::wstring asset = at ? Get(*at, attribute.c_str()) : std::wstring();
    const auto named = m.scene.pixels.find(asset);
    if (asset.empty() || named == m.scene.pixels.end()) return {};
    if (mask) *mask = asset;
    if (shared) *shared = s.Uses(asset) > 1;
    return named->second;
}

bool PictureUnder(const Moment &m, const AreaId &id, std::wstring *layer, std::wstring *pixels) {
    Scene s(m);
    if (!s.ok()) return false;
    std::wstring attribute;
    const Scene::At at = s.Layer(id.on), effect = at || id.chosen ? Scene::At{} : s.Effect(id.on);
    // Particles are no picture: the area they are born on lies over their box.
    const Scene::At born = at || effect || id.chosen ? Scene::At{} : AreaHolder(s, id.on, &attribute);
    if (born) {
        *layer = Get(*born, L"id");
        pixels->clear();
        return true;
    }
    if (!at && !effect) return false;
    const Element &e = at ? *at : *effect.parent;
    *layer = Get(e, L"id");
    const auto named = e.name == L"layer" ? m.scene.pixels.find(Get(e, L"source")) : m.scene.pixels.end();
    *pixels = named == m.scene.pixels.end() ? std::wstring() : named->second;
    return !id.chosen || !pixels->empty();
}

Result SetArea(const Moment &m, const AreaId &id, const std::wstring &pixels, const project::Clicks &clicks) {
    std::wstring layer, picture, mask;
    bool shared = false;
    if (!PictureUnder(m, id, &layer, &picture)) return Refuse("project.refused.gone");
    const std::wstring was = AreaPixels(m, id, &mask, &shared);
    Scene s(m);
    // What changed nothing is no step to undo either: how the area was picked stays as it is, too.
    if (pixels != was) {
        s.clicks = clicks;
        s.clicks.after = clicks.on.empty() ? std::wstring() : pixels;
    }
    if (id.chosen) {
        s.chosen = pixels.empty() ? project::Chosen{} : project::Chosen{id.on, pixels};
    } else if (!mask.empty() && !shared && !pixels.empty()) {
        s.SetPixels(mask, pixels);
    } else {
        const std::wstring own = pixels.empty() ? std::wstring() : s.AddAsset(L"mask", L"masks", pixels);
        // Found after the asset is in: that may have moved the layers along.
        std::wstring attribute;
        PutArea(&*AreaHolder(s, id.on, &attribute), attribute, own.empty() ? std::nullopt : std::optional(own));
    }
    return s.Done();
}

Result CutOut(const Moment &m, const CutPart &cut, const scenedrag::Canvas &canvas) {
    Scene s(m);
    if (!s.ok()) return s.Broken();
    if (const Scene::At at = s.Layer(cut.layer); !at || at->name != L"layer") return Refuse("project.refused.gone");
    if (cut.width < 1 || cut.height < 1 || cut.part.left < -cut.width || cut.part.top < -cut.height || cut.part.right > 2 * cut.width || cut.part.bottom > 2 * cut.height ||
        cut.part.right <= cut.part.left || cut.part.bottom <= cut.part.top)
        return Refuse("project.refused.value");
    const std::wstring front = s.AddAsset(L"image", L"pictures", cut.front);
    if (!cut.behind.empty()) {
        // Another layer may show the same picture: that one stays whole.
        const std::wstring was = Get(*s.Layer(cut.layer), L"source");
        if (s.Uses(was) > 1) {
            const std::wstring own = s.AddAsset(L"image", L"pictures", cut.behind);
            Put(&*s.Layer(cut.layer), L"source", own);
        } else {
            s.SetPixels(was, cut.behind);
        }
    }
    // It is drawn as the layer is. What moves that one, and its effects, stay with it: they are the background's,
    // nearly always.
    const Scene::At at = s.Layer(cut.layer);
    Element e{L"layer", at->attributes, {}, 0};
    for (const wchar_t *name : {L"mask", L"rig", L"hidden", L"full", L"fit"}) Put(&e, name, std::nullopt);
    // Not named: it is called the foreground in whatever language the Editor is in (DefaultName), as a bone is.
    const std::wstring id = s.NewId(kCut);
    Put(&e, L"id", id);
    Put(&e, L"source", front);
    at.parent->children.insert(at.parent->children.begin() + at.index + 1, std::move(e));
    s.made.push_back(id);
    s.chosen = {};
    s.clicks = {};
    const Result done = s.Done();
    if (!done) return done;
    sg::Document now, before;
    if (!sg::Parse(done.moment->scene.document, sg::Mode::Package, &now, nullptr) || !sg::Parse(m.scene.document, sg::Mode::Package, &before, nullptr)) return s.Broken();
    sg::Document placed = now;
    const double w = cut.width, h = cut.height;
    if (scenedrag::Cover(&placed, before, canvas, id, cut.layer, {cut.part.left / w, cut.part.top / h}, {cut.part.right / w, cut.part.bottom / h}) != scenedrag::Refusal::None)
        return Refuse("project.refused.value");
    Scene last(*done.moment);
    if (!last.ok() || !PutPlaces(last, placed, now, [](const sg::Node &) { return true; })) return last.Broken();
    last.made = done.made;
    return last.Done();
}

Result Wear(const Moment &m, const std::wstring &id, const std::wstring &pixels, bool add) {
    Scene s(m);
    if (!s.ok()) return s.Broken();
    const Scene::At at = s.Layer(id);
    if (!at || at->name != L"particles") return Refuse("project.refused.gone");
    std::vector<std::wstring> worn = add ? Named(Element{L"particles", {{L"source", Get(*at, L"source")}}, {}, 0}) : std::vector<std::wstring>{};
    if (worn.size() >= sg::kMaxParticleSources) return Refuse("project.refused.worn", sg::kMaxParticleSources);
    std::wstring image = s.ImageOf(pixels);
    if (image.empty()) image = s.AddAsset(L"image", L"pictures", pixels);
    // One they wear already is not worn twice.
    if (std::find(worn.begin(), worn.end(), image) == worn.end()) worn.push_back(image);
    // Found after the asset is in: that may have moved the layers along.
    Put(&*s.Layer(id), L"source", Joined(worn));
    return s.Done();
}

scenedraft::Pixels Worn(const scenedraft::Pixels &p) {
    const int longer = std::max(p.width, p.height);
    if (p.format != scenedraft::Format::Color || longer <= kMaxWorn) return p;
    const int w = std::max(1, p.width * kMaxWorn / longer), h = std::max(1, p.height * kMaxWorn / longer);
    scenedraft::Pixels out{scenedraft::Format::Color, w, h, std::vector<uint8_t>((size_t)w * h * 4)};
    // Each pixel is the average of those it covers, the colours weighted by their alpha so that what is clear adds none.
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const int x0 = (int)((int64_t)x * p.width / w), x1 = std::max(x0 + 1, (int)((int64_t)(x + 1) * p.width / w));
            const int y0 = (int)((int64_t)y * p.height / h), y1 = std::max(y0 + 1, (int)((int64_t)(y + 1) * p.height / h));
            double sum[4] = {}, n = 0;
            for (int v = y0; v < y1; ++v)
                for (int u = x0; u < x1; ++u) {
                    const uint8_t *q = &p.bytes[((size_t)v * p.width + u) * 4];
                    for (int c = 0; c < 3; ++c) sum[c] += q[c] * (double)q[3];
                    sum[3] += q[3];
                    ++n;
                }
            uint8_t *o = &out.bytes[((size_t)y * w + x) * 4];
            for (int c = 0; c < 3; ++c) o[c] = sum[3] > 0 ? (uint8_t)std::lround(sum[c] / sum[3]) : 0;
            o[3] = (uint8_t)std::lround(sum[3] / n);
        }
    return out;
}

Result SetLife(const Moment &m, const std::wstring &id, const std::wstring &property, const std::vector<std::vector<std::pair<std::wstring, std::wstring>>> &keys) {
    Scene s(m);
    if (!s.ok()) return s.Broken();
    const Scene::At at = s.Layer(id);
    if (!at || at->name != L"particles") return Refuse("project.refused.gone");
    if (property != L"size" && property != L"opacity" && property != L"color") return Refuse("project.refused.value");
    if (keys.size() > sg::kMaxLifeKeys) return Refuse("project.refused.keys", sg::kMaxLifeKeys);
    auto &list = at->children;
    const auto curve = std::find_if(list.begin(), list.end(), [&](const Element &c) { return c.name == L"over-life" && Get(c, L"property") == property; });
    // In place of the one there was, or after the effects and before what moves the layer.
    size_t place = curve != list.end() ? curve - list.begin() : list.size();
    if (curve != list.end()) list.erase(curve);
    else
        for (size_t i = 0; i < list.size(); ++i)
            if (IsMotion(list[i])) { place = i; break; }
    if (!keys.empty()) {
        Element e{L"over-life", {{L"property", property}}, {}, 0};
        for (const auto &k : keys) e.children.push_back({L"key", k, {}, 0});
        list.insert(list.begin() + place, std::move(e));
    }
    // A curve takes the place of the older value at the end of a life.
    Put(&*at, property + L"-end", std::nullopt);
    return s.Done();
}

Result PutSetting(const Moment &m, const Setting &setting) {
    Scene s(m);
    if (!s.ok()) return s.Broken();
    const std::wstring label(Trim(setting.label));
    if (label.empty() || label.size() > 64 || std::any_of(label.begin(), label.end(), [](wchar_t c) { return c < 32 || c == 127; })) return Refuse("project.refused.name");
    if (!setting.color) {
        double v = 0;
        if (!(setting.min < setting.max)) return Refuse("project.refused.setting_range");
        if (!Number(setting.fallback, &v) || v < setting.min || v > setting.max) return Refuse("project.refused.setting_default");
    }
    Element *settings = s.Settings(true);
    const auto find = [&](const std::wstring &id) {
        return std::find_if(settings->children.begin(), settings->children.end(), [&](const Element &e) { return Get(e, L"id") == id; });
    };
    std::wstring id = setting.id;
    Element e{setting.color ? L"color" : L"number", {}, {}, 0};
    if (id.empty()) {
        // By chance, so that one taken away does not give its id, and what a person set for it, to the next.
        do id = L"setting-" + RandomHex(4);
        while (find(id) != settings->children.end());
    } else if (const auto at = find(id); at == settings->children.end()) {
        return Refuse("project.refused.gone");
    } else if (at->name != e.name) {
        return Refuse("project.refused.value");
    }
    e.attributes = {{L"id", id}, {L"label", label}};
    if (!setting.color) {
        Put(&e, L"min", Text(setting.min));
        Put(&e, L"max", Text(setting.max));
        Put(&e, L"step", Text(setting.step > 0 ? setting.step : (setting.max - setting.min) / 100));
    }
    Put(&e, L"default", setting.fallback);
    if (const auto at = find(id); at != settings->children.end()) *at = std::move(e);
    else settings->children.push_back(std::move(e));
    if (setting.on.find(L'/') != std::wstring::npos) {
        Element *bone = s.Bone(setting.on, true);
        const bool sway = setting.name.compare(0, 5, L"sway.") == 0;
        const auto of = [&](Element &e) { return e.name == L"sway"; };
        if (sway && bone) {
            const auto at = std::find_if(bone->children.begin(), bone->children.end(), of);
            bone = at == bone->children.end() ? nullptr : &*at;
        }
        if (!bone) return Refuse("project.refused.gone");
        Put(bone, sway ? setting.name.substr(5) : setting.name, L"$" + id);
    } else if (!setting.on.empty()) {
        const Scene::At layer = s.Layer(setting.on), at = layer ? layer : s.Effect(setting.on);
        if (!at) return Refuse("project.refused.gone");
        if (Fixed({{setting.name, std::nullopt}}, !layer)) return Refuse("project.refused.value");
        Put(&*at, setting.name, L"$" + id);
    }
    s.made.push_back(id);
    return s.Done();
}

Result RemoveSetting(const Moment &m, const std::wstring &id) {
    Scene s(m);
    sg::Document d;
    if (!s.ok() || !sg::Parse(m.scene.document, sg::Mode::Package, &d, nullptr)) return s.Broken();
    const sg::Setting *setting = d.FindSetting(id);
    if (!setting) return Refuse("project.refused.gone");
    const std::wstring by = L"$" + id, &value = setting->base.fallback;
    for (Element &c : s.root.children) {
        if (c.name == L"settings") continue;
        // What it drives takes the value it comes to at the default.
        Each(c, [&](Element &e) {
            for (size_t i = 0; i < e.children.size();) {
                const Element &motion = e.children[i];
                if (motion.name != L"drive" || Get(motion, L"by") != by) {
                    ++i;
                    continue;
                }
                double v = 0, from = 0, to = 0;
                const std::wstring property = Get(motion, L"property");
                std::wstring comes = Get(motion, L"from");
                if (Number(value, &v) && Number(comes, &from) && Number(Get(motion, L"to"), &to) && setting->base.max > setting->base.min)
                    comes = Text(from + (to - from) * (v - setting->base.min) / (setting->base.max - setting->base.min));
                const size_t dot = property.find(L'.');
                e.children.erase(e.children.begin() + i);
                if (dot == std::wstring::npos) Put(&e, property, comes);
                else if (e.name == L"bone") {
                    for (Element &sway : e.children)
                        if (sway.name == property.substr(0, dot)) Put(&sway, property.substr(dot + 1), comes);
                } else
                    for (Element &fx : e.children)
                        if (IsEffect(fx) && Get(fx, L"id") == property.substr(0, dot)) Put(&fx, property.substr(dot + 1), comes);
            }
        });
        Each(c, [&](Element &e) {
            for (auto &[name, written] : e.attributes)
                if (written == by) written = value;
        });
    }
    // Nothing takes it any more: it goes with what is not used.
    return s.Done();
}

scenedraft::State Built(const Moment &m, const sg::OwnSize &own) {
    Scene s(m);
    sg::Document d;
    if (!s.ok() || !sg::Parse(m.scene.document, sg::Mode::Package, &d, nullptr)) return m.scene;
    bool any = false;
    Each(s.root, [&](const Element &e) { any = any || ((IsLayer(e) || IsEffect(e)) && e.Find(L"hidden")); });
    if (!any) return m.scene;

    const sg::Frame rest = sg::AtRest(d);
    const std::vector<sg::Place> places = sg::Places(rest, own, sg::StageOn(d, d.width, d.height, {}));
    // The last thing chance moves: what is before it keeps its number.
    size_t numbered = 0;
    {
        size_t n = 0;
        const std::function<void(const Element &)> walk = [&](const Element &e) {
            ++n;
            for (const Element &c : e.children) {
                // A bone's motions are drawn by its layer's number.
                const bool bone = c.name == L"bone";
                for (const Element *motion = bone ? c.children.data() : &c, *end = motion + (bone ? c.children.size() : 1); motion != end; ++motion)
                    if (motion->name == L"wander" || (motion->name == L"keys" && motion->Find(L"gap"))) numbered = n;
                if (IsLayer(c)) walk(c);
            }
        };
        for (const Element &c : s.root.children)
            if (IsLayer(c)) walk(c);
    }
    const Element nothing{L"fill", {{L"opacity", L"0"}}, {}, 0};
    // As large as what it stands for, whatever that is in: a group for a group, with the same in it, as that is as
    // large as what it holds; a picture's own size written; a fill and particles have the size of what they are in.
    const std::function<Element(const Element &)> standFor = [&](const Element &c) {
        Element stand = c.name == L"group" ? Element{L"group", {}, {}, 0} : nothing;
        const std::wstring id = Get(c, L"id");
        for (const wchar_t *name : {L"id", L"x", L"y", L"width", L"height", L"anchor", L"full", L"fit", L"when"})
            if (const std::wstring *v = c.Find(name)) Put(&stand, name, *v);
        for (const Element &in : c.children)
            if (IsLayer(in)) stand.children.push_back(standFor(in));
        const auto at = std::find_if(places.begin(), places.end(), [&](const sg::Place &p) { return p.placed->node->id == id; });
        if (c.name != L"layer" || Get(c, L"full") == L"true" || at == places.end()) return stand;
        const auto written = [&](const wchar_t *k) {
            const auto it = at->placed->text.find(k);
            const std::vector<float> v = it == at->placed->text.end() ? std::vector<float>() : sg::Components(it->second);
            return v.empty() ? 0.0 : (double)v[0];
        };
        // As its group reckons it (scenegraph::Extent).
        const double width = written(L"width"), height = written(L"height");
        const sg::Size box = sg::BoxOf(*at->placed, width, height, at->ground.box, own);
        if (width <= 0) Put(&stand, L"width", Text(box.w));
        if (height <= 0) Put(&stand, L"height", Text(box.h));
        return stand;
    };
    size_t number = 0;
    const bool over = std::count_if(s.root.children.begin(), s.root.children.end(), [](const Element &c) { return IsLayer(c) && !c.Find(L"hidden"); }) > 0;
    const auto layers = [](const Element &e) {
        size_t n = 0;
        Each(e, [&](const Element &c) { n += IsLayer(c); });
        return n;
    };
    const std::function<void(Element *, bool)> clean = [&](Element *in, bool group) {
        // A hidden effect goes, with what moves it.
        std::set<std::wstring> gone;
        for (const Element &c : in->children)
            if (IsEffect(c) && c.Find(L"hidden")) gone.insert(Get(c, L"id"));
        auto &list = in->children;
        list.erase(std::remove_if(list.begin(), list.end(), [&](const Element &c) {
            const std::wstring property = Get(c, L"property");
            return IsEffect(c) ? c.Find(L"hidden") != nullptr : IsMotion(c) && property.find(L'.') != std::wstring::npos && gone.count(property.substr(0, property.find(L'.')));
        }), list.end());
        for (size_t i = 0; i < in->children.size();) {
            Element &c = in->children[i];
            if (!IsLayer(c)) {
                ++i;
                continue;
            }
            const size_t held = layers(c);
            if (!c.Find(L"hidden")) {
                ++number;
                clean(&c, true);
                ++i;
                continue;
            }
            number += held;
            const bool room = group && Get(c, L"full") != L"true", counts = number < numbered;
            const bool ground = !group && std::none_of(in->children.begin(), in->children.begin() + i, IsLayer);
            if (!room && !counts && !(ground && over)) {
                in->children.erase(in->children.begin() + i);
                continue;
            }
            c = standFor(c);
            ++i;
        }
    };
    clean(&s.root, false);
    // A scene is something, even with everything in it hidden.
    if (std::none_of(s.root.children.begin(), s.root.children.end(), IsLayer)) s.root.children.push_back(nothing);
    const Result done = s.Done();
    if (done) return done.moment->scene;
    ALOG(L"project: the scene is built with what is hidden in it: %s", done.why.c_str());
    return m.scene;
}

Result Replace(const Moment &m, const std::wstring &asset, const std::wstring &pixels) {
    Scene s(m);
    if (!s.ok()) return s.Broken();
    if (!s.HasAsset(asset)) return Refuse("project.refused.gone");
    if (s.IsAsset(asset, L"rig")) return Refuse("project.refused.value");
    s.SetPixels(asset, pixels);
    return s.Done();
}

Result RemoveAsset(const Moment &m, const std::wstring &asset) {
    Scene s(m);
    if (!s.ok()) return s.Broken();
    if (!s.HasAsset(asset)) return Refuse("project.refused.gone");
    Each(s.root, [&](Element &e) {
        auto &list = e.children;
        list.erase(std::remove_if(list.begin(), list.end(), [&](const Element &c) { return c.name == L"layer" && Get(c, L"source") == asset; }), list.end());
        // Particles that wear it wear the others, or go back to their own shape; those born on it are born at the top.
        if (e.name == L"particles") {
            std::vector<std::wstring> worn = Named(Element{L"particles", {{L"source", Get(e, L"source")}}, {}, 0});
            worn.erase(std::remove(worn.begin(), worn.end(), asset), worn.end());
            Put(&e, L"source", worn.empty() ? std::nullopt : std::optional(Joined(worn)));
            if (Get(e, L"emit-mask") == asset) {
                Put(&e, L"emit-mask", std::nullopt);
                Put(&e, L"emit", std::nullopt);
            }
        } else if (Get(e, L"source") == asset) Put(&e, L"source", std::nullopt);
        if (Get(e, L"mask") == asset) Put(&e, L"mask", std::nullopt);
        if (Get(e, L"rig") == asset) {
            Put(&e, L"rig", std::nullopt);
            list.erase(std::remove_if(list.begin(), list.end(), [](const Element &c) { return c.name == L"bone"; }), list.end());
        }
    });
    return s.Done();
}

Result Drag(const Moment &m, const Moment &before, const scenedrag::Canvas &canvas, const scenedrag::Drag &drag) {
    Scene s(m);
    sg::Document d;
    if (!s.ok() || !sg::Parse(before.scene.document, sg::Mode::Package, &d, nullptr)) return s.Broken();
    switch (scenedrag::Make(&d, canvas, drag)) {
    case scenedrag::Refusal::None: break;
    case scenedrag::Refusal::Gone: return Refuse("project.refused.gone");
    case scenedrag::Refusal::Fills: return Refuse("project.refused.fills");
    case scenedrag::Refusal::Around: return Refuse("project.refused.group_fills");
    case scenedrag::Refusal::Shape:
    case scenedrag::Refusal::Not: return Refuse("project.refused.value");
    }
    // Everything a drag can set, of the layers dragged and the groups round them, as it is in the scene
    // dragged: what an earlier step of the same gesture set there and this one does not goes back with it.
    const std::function<bool(const sg::Node &)> concerned = [&](const sg::Node &n) {
        return std::find(drag.ids.begin(), drag.ids.end(), n.id) != drag.ids.end() || std::any_of(n.children.begin(), n.children.end(), concerned);
    };
    sg::Document was;
    sg::Parse(m.scene.document, sg::Mode::Package, &was, nullptr);
    if (!PutPlaces(s, d, was, concerned)) return Refuse("project.refused.gone");
    return s.Done();
}

namespace {

bool PutPlaces(Scene &s, const sg::Document &to, const sg::Document &was, const std::function<bool(const sg::Node &)> &concerned) {
    const std::function<const sg::Node *(const std::vector<sg::Node> &, const std::wstring &)> find = [&](const std::vector<sg::Node> &in, const std::wstring &id) {
        for (const sg::Node &n : in) {
            if (n.id == id) return &n;
            if (const sg::Node *c = find(n.children, id)) return c;
        }
        return (const sg::Node *)nullptr;
    };
    const std::function<bool(const std::vector<sg::Node> &)> put = [&](const std::vector<sg::Node> &nodes) {
        for (const sg::Node &n : nodes) {
            if (!concerned(n)) continue;
            const sg::Node *there = find(was.nodes, n.id);
            const Scene::At at = s.Layer(n.id);
            if (!there || !at) return false;
            for (const wchar_t *name : {L"x", L"y", L"width", L"height", L"rotation", L"scale", L"scale-x", L"scale-y", L"full", L"fit"}) {
                const std::wstring *to = n.Find(name), *from = there->Find(name);
                if ((to ? *to : L"") != (from ? *from : L"")) Put(&*at, name, to ? std::optional(*to) : std::nullopt);
            }
            for (size_t i = 0; i < n.motions.size() && i < there->motions.size(); ++i) {
                const sg::Motion &to = n.motions[i], &from = there->motions[i];
                const Scene::At motion = MotionAt(&*at, (int)i);
                if (!motion || to.property != from.property || to.kind != from.kind || to.keys.size() != from.keys.size()) continue;
                if (to.kind == sg::MotionKind::Drive) {
                    Put(&*motion, L"from", to.from);
                    Put(&*motion, L"to", to.to);
                }
                for (size_t k = 0; k < to.keys.size() && k < motion->children.size(); ++k) Put(&motion->children[k], L"value", to.keys[k].value);
            }
            if (!put(n.children)) return false;
        }
        return true;
    };
    return put(to.nodes);
}

}  // namespace

// --- the page ------------------------------------------------------------------------------------

namespace {

// A value as the page sends it: words, a number or a switch.
std::optional<std::wstring> ValueOf(const json::Value &v) {
    if (v.IsNumber()) return Text(v.Num());
    if (v.IsBool()) return std::wstring(v.Bool() ? L"true" : L"false");
    if (v.IsString()) return v.Str();
    return std::nullopt;
}
Values ValuesOf(const json::Value &v) {
    Values out;
    for (const auto &[name, value] : v.Members()) out.emplace_back(name, ValueOf(value));
    return out;
}
std::vector<std::pair<std::wstring, std::wstring>> Written(const json::Value &v) {
    std::vector<std::pair<std::wstring, std::wstring>> out;
    for (const auto &[name, value] : v.Members())
        if (const auto text = ValueOf(value)) out.emplace_back(name, *text);
    return out;
}
Motion MotionOf(const json::Value &v) {
    Motion m;
    m.kind = v[L"kind"].Str();
    m.attributes = Written(v);
    m.attributes.erase(std::remove_if(m.attributes.begin(), m.attributes.end(), [](const auto &a) { return a.first == L"kind"; }), m.attributes.end());
    for (const json::Value &k : v[L"keys"].Items()) m.keys.push_back(Written(k));
    return m;
}
std::vector<std::wstring> Ids(const json::Value &v) {
    std::vector<std::wstring> out;
    for (const json::Value &id : v.Items()) out.push_back(id.Str());
    return out;
}
int IndexOf(const json::Value &v) { return v.IsNumber() && v.Num() >= 0 && v.Num() < 1e6 ? (int)v.Num() : -1; }
int EdgeOf(const json::Value &v) { return v[L"edge"].IsNumber() ? (int)std::clamp(v[L"edge"].Num(), 0.0, 100.0) : kAreaEdge; }
// A mask that lets the same through everywhere, or with an `area` in that shape.
std::wstring Flat(const json::Value &v, const Keep &keep) {
    if (const std::wstring area = v[L"area"].Str(); !area.empty()) {
        const scenedraft::Pixels shape = AreaOf(area, (int)std::clamp(v[L"width"].Num(), 0.0, 1e5), (int)std::clamp(v[L"height"].Num(), 0.0, 1e5), EdgeOf(v));
        return scenedraft::Valid(shape) ? keep(shape) : std::wstring();
    }
    scenedraft::Pixels p;
    p.format = scenedraft::Format::Mask;
    p.width = (int)std::clamp(v[L"width"].Num(), 1.0, (double)scenedraft::kMaxSide);
    p.height = (int)std::clamp(v[L"height"].Num(), 1.0, (double)scenedraft::kMaxSide);
    p.bytes.assign((size_t)p.width * p.height, (uint8_t)std::clamp(v[L"fill"].Num(255), 0.0, 255.0));
    return keep(p);
}

// A small picture the page has drawn: blue, green, red and alpha, the colours as they are, not weighted by
// the alpha, which is how a project keeps pictures. Empty when it is none, with the reason.
std::wstring Worn(const json::Value &v, const Keep &keep, const char **why) {
    scenedraft::Pixels p;
    *why = "project.refused.picture";
    const double width = v[L"width"].Num(), height = v[L"height"].Num();
    if (!(width >= 1 && height >= 1 && width <= kMaxWorn && height <= kMaxWorn) || !FromBase64(v[L"bytes"].Str(), &p.bytes)) return {};
    p.width = (int)width;
    p.height = (int)height;
    if (p.bytes.size() != (size_t)p.width * p.height * 4 || !scenedraft::Valid(p)) return {};
    *why = "project.refused.disk";
    return keep(p);
}

// Where the pointer is, which the page says in fractions of the picture.
sg::Point PointOf(const json::Value &v, const scenedrag::Canvas &canvas) {
    if (v.size() != 2 || !v[(size_t)0].IsNumber() || !v[(size_t)1].IsNumber()) return {std::nan(""), std::nan("")};
    return {v[(size_t)0].Num() * canvas.width, v[(size_t)1].Num() * canvas.height};
}

void WriteMotions(json::Writer &w, const Element &in) {
    w.Key(L"motions").BeginArray();
    for (const Element &e : in.children) {
        if (!IsMotion(e)) continue;
        w.BeginObject().Member(L"kind", e.name);
        for (const auto &[name, value] : e.attributes) w.Member(name, value);
        if (e.name == L"keys") {
            w.Key(L"keys").BeginArray();
            for (const Element &k : e.children) {
                w.BeginObject();
                for (const auto &[name, value] : k.attributes) w.Member(name, value);
                w.EndObject();
            }
            w.EndArray();
        }
        w.EndObject();
    }
    w.EndArray();
}

void WriteLayers(json::Writer &w, const Element &in, const Moment &m) {
    w.Key(L"layers").BeginArray();
    for (const Element &e : in.children) {
        if (!IsLayer(e)) continue;
        const std::wstring id = Get(e, L"id");
        const auto named = m.names.find(id);
        w.BeginObject().Member(L"id", id).Member(L"kind", e.name);
        w.Member(L"name", named == m.names.end() ? DefaultName(id, e.name) : named->second).Member(L"named", named != m.names.end());
        w.Key(L"attributes").BeginObject();
        for (const auto &[name, value] : e.attributes)
            if (name != L"id") w.Member(name, value);
        w.EndObject();
        w.Member(L"mask", Get(e, L"mask"));
        w.Key(L"effects").BeginArray();
        for (const Element &fx : e.children) {
            if (!IsEffect(fx)) continue;
            const auto called = m.names.find(Get(fx, L"id"));
            w.BeginObject().Member(L"id", Get(fx, L"id")).Member(L"type", Get(fx, L"type")).Member(L"mask", Get(fx, L"mask"));
            w.Member(L"name", called == m.names.end() ? std::wstring() : called->second);
            w.Key(L"params").BeginObject();
            for (const auto &[name, value] : fx.attributes)
                if (name != L"id" && name != L"type" && name != L"mask") w.Member(name, value);
            w.EndObject().EndObject();
        }
        w.EndArray();
        WriteMotions(w, e);
        // Particles' curves over their lives, each as its keys' attributes.
        if (e.name == L"particles") {
            w.Key(L"life").BeginObject();
            for (const Element &c : e.children) {
                if (c.name != L"over-life") continue;
                w.Key(Get(c, L"property")).BeginArray();
                for (const Element &k : c.children) {
                    w.BeginObject();
                    for (const auto &[name, value] : k.attributes) w.Member(name, value);
                    w.EndObject();
                }
                w.EndArray();
            }
            w.EndObject();
        }
        if (e.Find(L"rig")) {
            w.Key(L"bones").BeginArray();
            for (const Element &b : e.children) {
                if (b.name != L"bone") continue;
                bool sways = false;
                w.BeginObject().Member(L"id", Get(b, L"id")).Key(L"values").BeginObject();
                for (const auto &[name, value] : b.attributes)
                    if (name != L"id") w.Member(name, value);
                for (const Element &c : b.children) {
                    if (c.name != L"sway") continue;
                    sways = true;
                    for (const auto &[name, value] : c.attributes) w.Member(L"sway." + name, value);
                }
                w.EndObject().Member(L"sways", sways);
                WriteMotions(w, b);
                w.EndObject();
            }
            w.EndArray();
        }
        if (e.name == L"group") WriteLayers(w, e, m);
        w.EndObject();
    }
    w.EndArray();
}

// A step for a control over `low` to `high`: 1, 2 or 5 of some power of ten, a hundred or so to the range.
double StepOf(const sg::AttributeInfo &a) {
    if (a.type == L"integer" || a.high - a.low >= 1e4) return 1;
    if (a.high <= a.low) return 0;
    const double raw = (a.high - a.low) / 100, ten = std::pow(10, std::floor(std::log10(raw) + 1e-9));
    const double n = raw / ten;
    return ten * (n < 1.5 ? 1 : n < 3.5 ? 2 : n < 7.5 ? 5 : 10);
}

void WriteTable(json::Writer &w, const std::vector<sg::AttributeInfo> &table, const std::wstring &element) {
    w.BeginArray();
    for (const sg::AttributeInfo &a : table) {
        if (a.element != element) continue;
        w.BeginObject().Member(L"name", a.name).Member(L"type", a.type);
        if (a.high > a.low) w.Member(L"min", a.low).Member(L"max", a.high).Member(L"step", StepOf(a));
        if (!a.words.empty()) {
            w.Key(L"words").BeginArray();
            for (const std::wstring &word : a.words) w.String(word);
            w.EndArray();
        }
        w.Member(L"default", a.fallback).Member(L"moves", a.animated).EndObject();
    }
    w.EndArray();
}

}  // namespace

// add {kind: fill|group|particles, parent, at} with {color} or {preset}; remove {ids}; duplicate {id}; move {ids, parent, at}, either with
// {over} in place of {parent, at}: directly over that item of the theme's stack, "" for the background; group {ids}; ungroup {id}; set {id, values}; rename {id, name};
// effectAdd {id, type, at, values}; effectRemove {effect}; effectMove {effect, at}; effectSet {effect,
// values}; motionAdd {id, motion}; motionSet {id, at, motion}; motionRemove {id, at}; maskAdd {id, width,
// height, fill} or with {area, edge} in place of {fill} (AreaOf); maskFill {asset, width, height, fill}; assetRemove
// {asset}; wear {id, width, height, bytes}: base64, see Worn; setting {id, kind: number|color, label, min, max,
// step, default, on, name}, a new one without an `id`; settingRemove {id}; drag {ids, from, to, free}; size
// {id, handle, from, to, keep, middle, free}; turn {id, from, to, step, free}. In `values` null puts a value
// back to what it is unwritten. A motion is {kind, property, ...its attributes, keys: [{at, value, ease}]};
// without an `id` it is the camera's, and a name is the scene's; with "<layer>/<bone>" it is a bone's, as is boneSet's
// {id, values}. The last three are the pointer's: from where
// it was pressed to where it is, each [x, y] in fractions of the picture (scenedrag::Drag has the rest).
Result Apply(const Moment &m, const json::Value &v, const With &with) {
    const std::wstring what = v[L"do"].Str(), id = v[L"id"].Str(), effect = v[L"effect"].Str(), asset = v[L"asset"].Str();
    const int at = IndexOf(v[L"at"]);
    const Place place = with.at ? Place{L"", *with.at} : Place{v[L"parent"].Str(), at};
    if (what == L"add") {
        const std::wstring kind = v[L"kind"].Str();
        if (kind == L"fill") return AddFill(m, v[L"color"].Str(), place);
        if (kind == L"group") return AddGroup(m, place);
        if (kind == L"particles") return AddParticles(m, v[L"preset"].Str(), place);
    }
    if (what == L"remove") return Remove(m, Ids(v[L"ids"]));
    if (what == L"duplicate") return Duplicate(m, id);
    if (what == L"move") return Move(m, Ids(v[L"ids"]), place, with.canvas);
    if (what == L"group") return Group(m, Ids(v[L"ids"]));
    if (what == L"ungroup") return Ungroup(m, id);
    if (what == L"set") return Set(m, id, ValuesOf(v[L"values"]), with.canvas);
    if (what == L"rename") return Rename(m, id, v[L"name"].Str());
    if (what == L"effectAdd") return AddEffect(m, id, v[L"type"].Str(), at, ValuesOf(v[L"values"]), v[L"as"].Str());
    if (what == L"effectRemove") return RemoveEffect(m, effect);
    if (what == L"effectMove") return MoveEffect(m, effect, at);
    if (what == L"effectSet") return SetEffect(m, effect, ValuesOf(v[L"values"]));
    if (what == L"boneSet") return SetBone(m, id, ValuesOf(v[L"values"]));
    if (what == L"motionAdd") return AddMotion(m, id, MotionOf(v[L"motion"]));
    if (what == L"motionSet") return SetMotion(m, id, at, MotionOf(v[L"motion"]));
    if (what == L"motionRemove") return RemoveMotion(m, id, at);
    if (what == L"maskAdd" || what == L"maskFill") {
        const bool add = what == L"maskAdd";
        // Only a mask is filled: a picture has other pixels.
        if (!add && asset.compare(0, 5, L"mask-") != 0) return Refuse("project.refused.gone");
        const std::wstring pixels = Flat(v, with.keep);
        if (pixels.empty()) return Refuse("project.refused.disk");
        // The name of its file says which shape it has (Write).
        const std::wstring area = v[L"area"].Str();
        return add ? AddMask(m, id, pixels, area.empty() ? area : area + L"-" + std::to_wstring(EdgeOf(v))) : Replace(m, asset, pixels);
    }
    if (what == L"wear") {
        const char *why = nullptr;
        const std::wstring pixels = Worn(v, with.keep, &why);
        return pixels.empty() ? Refuse(why) : Wear(m, id, pixels, v[L"add"].Bool());
    }
    if (what == L"lifeSet") {
        std::vector<std::vector<std::pair<std::wstring, std::wstring>>> keys;
        for (const json::Value &k : v[L"keys"].Items()) keys.push_back(Written(k));
        return SetLife(m, id, v[L"property"].Str(), keys);
    }
    if (what == L"setting") {
        Setting s{id, v[L"kind"].Str() == L"color", v[L"label"].Str(), v[L"min"].Num(), v[L"max"].Num(), v[L"step"].Num(), {}, v[L"on"].Str(), v[L"name"].Str()};
        s.fallback = ValueOf(v[L"default"]).value_or(L"");
        return PutSetting(m, s);
    }
    if (what == L"settingRemove") return RemoveSetting(m, id);
    if (what == L"assetRemove") return RemoveAsset(m, asset);
    if (what == L"drag" || what == L"size" || what == L"turn") {
        scenedrag::Drag drag;
        drag.kind = what == L"drag" ? scenedrag::Kind::Move : what == L"size" ? scenedrag::Kind::Size : scenedrag::Kind::Turn;
        drag.ids = what == L"drag" ? Ids(v[L"ids"]) : std::vector<std::wstring>{id};
        drag.from = PointOf(v[L"from"], with.canvas);
        drag.to = PointOf(v[L"to"], with.canvas);
        drag.handle = v[L"handle"].Str();
        drag.keep = v[L"keep"].Bool();
        drag.middle = v[L"middle"].Bool();
        drag.step = std::clamp(v[L"step"].Num(), 0.0, 360.0);
        drag.free = v[L"free"].Bool();
        return Drag(m, with.before ? *with.before : m, with.canvas, drag);
    }
    ALOG(L"project: the page asked for an edit there is not: %s", what.c_str());
    return Refuse("project.refused.value");
}

void Write(json::Writer &w, const Moment &m, const SizeOf &size) {
    sg::Document d;
    if (!sg::Parse(m.scene.document, sg::Mode::Package, &d, nullptr)) return;
    w.Member(L"name", d.name).Member(L"width", d.width).Member(L"height", d.height);
    WriteLayers(w, d.xml, m);
    w.Key(L"camera").BeginObject();
    const auto camera = std::find_if(d.xml.children.begin(), d.xml.children.end(), [](const Element &e) { return e.name == L"camera"; });
    WriteMotions(w, camera == d.xml.children.end() ? Element{} : *camera);
    w.EndObject();
    w.Key(L"assets").BeginArray();
    for (const sg::Asset &a : d.assets) {
        const auto pixels = m.scene.pixels.find(a.id);
        int width = 0, height = 0;
        if (pixels != m.scene.pixels.end() && size) size(pixels->second, &width, &height);
        w.BeginObject().Member(L"id", a.id).Member(L"kind", a.kind == sg::AssetKind::Mask ? L"mask" : a.kind == sg::AssetKind::Rig ? L"rig" : L"image");
        w.Member(L"pixels", pixels == m.scene.pixels.end() ? std::wstring() : pixels->second).Member(L"width", width).Member(L"height", height);
        if (a.kind == sg::AssetKind::Mask) {
            // masks/<area>-<edge>-<n>.png, or masks/mask-<n>.png.
            const std::wstring file = a.files.front().substr(a.files.front().rfind(L'/') + 1), stem = file.substr(0, file.rfind(L'-'));
            const size_t dash = stem.find(L'-');
            long long edge = 0;
            const bool shaped = dash != std::wstring::npos && ParseInt(std::wstring_view(stem).substr(dash + 1), &edge);
            w.Member(L"area", shaped ? stem.substr(0, dash) : std::wstring()).Member(L"edge", (int)edge);
        }
        w.EndObject();
    }
    w.EndArray();
    w.Key(L"chosen");
    if (m.chosen.pixels.empty()) w.Null();
    else w.BeginObject().Member(L"layer", m.chosen.layer).Member(L"pixels", m.chosen.pixels).EndObject();
    w.Key(L"clicks");
    if (m.clicks.on.empty()) {
        w.Null();
    } else {
        w.BeginObject().Member(L"on", m.clicks.on).Member(L"chosen", m.clicks.chosen).Key(L"at").BeginArray();
        for (const project::Clicks::Click &c : m.clicks.clicks) w.BeginObject().Member(L"x", c.x).Member(L"y", c.y).Member(L"inside", c.inside).EndObject();
        w.EndArray().EndObject();
    }
    w.Key(L"settings").BeginArray();
    for (const sg::Setting &s : d.settings) {
        const bool number = s.base.kind == skin::SettingKind::Number;
        if (!number && s.base.kind != skin::SettingKind::Color) continue;
        w.BeginObject().Member(L"id", s.base.id).Member(L"kind", number ? L"number" : L"color").Member(L"label", s.base.label).Member(L"default", s.base.fallback);
        if (number) w.Member(L"min", s.base.min).Member(L"max", s.base.max).Member(L"step", s.base.step);
        w.EndObject();
    }
    w.EndArray();
}

void WriteCatalog(json::Writer &w) {
    const auto table = sg::AttributeTable();
    w.Key(L"layers").BeginObject();
    for (const wchar_t *element : {L"node", L"layer", L"fill", L"particles", L"bone", L"sway"}) {
        w.Key(element);
        WriteTable(w, table, element);
    }
    w.EndObject();
    w.Key(L"effects").BeginArray();
    for (const std::wstring &type : sg::EffectTypes()) {
        sg::Effect e;
        e.type = type;
        w.BeginObject().Member(L"type", type).Member(L"moves", sg::EffectMoves(e)).Key(L"params");
        WriteTable(w, table, L"effect " + type);
        w.EndObject();
    }
    w.EndArray();
    w.Key(L"presets").BeginObject();
    std::wstring open;
    for (const auto &[preset, name, value] : sg::PresetValues()) {
        if (preset != open) {
            if (!open.empty()) w.EndObject();
            w.Key(preset).BeginObject();
            open = preset;
        }
        w.Member(name, value);
    }
    if (!open.empty()) w.EndObject();
    w.EndObject();
    w.Key(L"data").BeginArray();
    for (const sg::DataInfo &d : sg::DataNames()) {
        w.BeginObject().Member(L"name", d.name).Key(L"words").BeginArray();
        for (const std::wstring &word : d.words) w.String(word);
        w.EndArray().EndObject();
    }
    w.EndArray();
    w.Key(L"most").BeginObject();
    w.Member(L"layers", (int)sg::kMaxNodes).Member(L"nesting", (int)sg::kMaxNesting).Member(L"layerEffects", (int)sg::kMaxEffectsPerNode);
    w.Member(L"effects", (int)sg::kMaxEffects).Member(L"particleLayers", (int)sg::kMaxEmitters).Member(L"pictures", (int)sg::kMaxImages);
    w.Member(L"motions", (int)sg::kMaxMotionsPerNode).Member(L"keys", (int)sg::kMaxKeys);
    w.Member(L"worn", (int)sg::kMaxParticleSources).Member(L"lifeKeys", (int)sg::kMaxLifeKeys).EndObject();
}

}  // namespace app::sceneedit
