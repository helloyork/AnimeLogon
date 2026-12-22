#include "sceneedit.h"

#include <algorithm>
#include <cmath>
#include <cwchar>
#include <future>
#include <mutex>
#include <set>
#include <sstream>
#include <tuple>

#include "animelogon/i18n.h"
#include "animelogon/log.h"
#include "animelogon/scenegraph.h"
#include "animelogon/scenestage.h"
#include "animelogon/secure.h"
#include "animelogon/sha256.h"
#include "animelogon/text.h"
#include "animelogon/xml.h"

#include "base64.h"
#include "eyemaker.h"
#include "strand.h"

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
// And those of the closing eyes ("eyes-1", "eyeball-1"; PutEyes): their group and its layers.
constexpr const wchar_t *kEyes = L"eyes", *kEyeParts[4] = {L"eyeball", L"iris", L"eyelid", L"lashes"};
// What ends the ids of the effects the closing eyes have from their layer, after the id each has there (FollowEyes).
constexpr const wchar_t *kFollows = L"-eyes";
// What gives their group its layer's box ("bounds-1"; Frame).
constexpr const wchar_t *kBounds = L"bounds";
// What an area of a particles layer's is called when it is where they are born: "<layer>#emit" (sceneedit.h AreaId).
constexpr const wchar_t *kEmitArea = L"#emit";
// What a track of keys that adds has its weight moved as: "<its id>.weight".
constexpr const wchar_t *kWeight = L".weight";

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
Result Refuse(const char *key, const std::wstring &n) { return {nullptr, i18n::Tr(key, {{L"n", n}}), {}}; }

// The setting a value or a condition names: "$id", "!$id", "$id=word" or "$id!=word"; empty for any other.
std::wstring SettingNamed(const std::wstring &value) {
    const size_t at = value.compare(0, 2, L"!$") == 0 ? 2 : !value.empty() && value[0] == L'$' ? 1 : 0;
    if (!at) return {};
    const size_t end = value.find_first_of(L"=!", at);
    return value.substr(at, end == std::wstring::npos ? std::wstring::npos : end - at);
}
bool IsSettingElement(const Element &e) { return e.name != L"group" && e.name != L"tr"; }
// The settings of a <settings>, in their order, those in its groups too.
template <class E> std::vector<E *> SettingsIn(E &settings) {
    std::vector<E *> out;
    for (auto &c : settings.children) {
        if (c.name == L"group") {
            for (auto &in : c.children)
                if (IsSettingElement(in)) out.push_back(&in);
        } else if (IsSettingElement(c)) {
            out.push_back(&c);
        }
    }
    return out;
}
// What takes the value of each setting, or is shown by it: the ids of those something outside <settings> names,
// and of those a setting named so is shown under, however far round.
std::set<std::wstring> SettingsTaken(const Element &root) {
    std::set<std::wstring> taken;
    const Element *settings = nullptr;
    for (const Element &c : root.children) {
        if (c.name == L"settings") {
            settings = &c;
            continue;
        }
        Each(c, [&](const Element &e) {
            for (const auto &[name, value] : e.attributes)
                if (const std::wstring named = SettingNamed(value); !named.empty()) taken.insert(named);
        });
    }
    for (bool more = settings != nullptr; more;) {
        more = false;
        for (const Element *e : SettingsIn(*settings))
            if (const std::wstring *when = e->Find(L"when"); when && taken.count(Get(*e, L"id")))
                more = taken.insert(SettingNamed(*when)).second || more;
    }
    return taken;
}
// Takes out the settings nothing takes (SettingsTaken), and the groups that are left with none.
void DropUnusedSettings(Element &root) {
    const auto at = std::find_if(root.children.begin(), root.children.end(), [](const Element &c) { return c.name == L"settings"; });
    if (at == root.children.end()) return;
    const std::set<std::wstring> taken = SettingsTaken(root);
    const auto unused = [&](const Element &e) { return IsSettingElement(e) && !taken.count(Get(e, L"id")); };
    auto &list = at->children;
    for (Element &c : list)
        if (c.name == L"group") c.children.erase(std::remove_if(c.children.begin(), c.children.end(), unused), c.children.end());
    list.erase(std::remove_if(list.begin(), list.end(), [&](const Element &c) {
        return unused(c) || (c.name == L"group" && std::none_of(c.children.begin(), c.children.end(), IsSettingElement));
    }), list.end());
    if (list.empty()) root.children.erase(at);
}

// A scene being edited: the document's elements, which an edit changes as it likes, and what makes a
// moment of them again (Done).
class Scene {
public:
    explicit Scene(const Moment &m) : chosen(m.chosen), clicks(m.clicks), meshes(m.meshes), eyes(m.eyes), lids(m.lids), muted(m.muted), physics(m.physics), names_(m.names), pixels_(m.scene.pixels) {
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
    std::map<std::wstring, project::MeshSetup> meshes;  // by rig; one of a rig that has gone goes with it (Done)
    std::map<std::wstring, std::vector<project::Eye>> eyes;  // by layer; a layer's go with it (Done)
    std::map<std::wstring, project::EyeParts> lids;             // by layer too; and with the group they are (Done)
    std::set<std::wstring> muted;                               // additive tracks; one that has gone goes (Done)
    std::map<std::wstring, project::BonePhysics> physics;       // by the bone; one of a layer without bones goes (Done)
    bool dropSettings = false;  // Done takes out the settings nothing takes, and groups with none in them (Built)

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
    // What a document says of a bone, "<layer>/<bone>", or of a shape of its rig, "<layer>/shape:<shape>"; made when
    // `make` and it says nothing yet.
    Element *Bone(const std::wstring &id, bool make) {
        const size_t slash = id.find(L'/');
        const At at = slash == std::wstring::npos ? At{} : Layer(id.substr(0, slash));
        if (!at || !at->Find(L"rig")) return nullptr;
        const bool shape = id.compare(slash + 1, kShape.size(), kShape) == 0;
        const std::wstring element = shape ? L"shape" : L"bone", bone = id.substr(slash + 1 + (shape ? kShape.size() : 0));
        for (Element &c : at->children)
            if (c.name == element && Get(c, L"id") == bone) return &c;
        if (!make) return nullptr;
        at->children.push_back({element, {{L"id", bone}}, {}, 0});
        return &at->children.back();
    }
    // How a shape of a layer's rig is named after the layer, and after the rig among the person's names.
    static constexpr std::wstring_view kShape = L"shape:";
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

    // The scene's <clips>, made when `make` before its layers; null without one.
    Element *Clips(bool make) {
        for (Element &c : root.children)
            if (c.name == L"clips") return &c;
        if (!make) return nullptr;
        const auto at = std::find_if(root.children.begin(), root.children.end(), [](const Element &e) { return e.name != L"settings" && e.name != L"assets"; });
        return &*root.children.insert(at, Element{L"clips", {}, {}, 0});
    }
    Element *Clip(const std::wstring &id) {
        if (Element *clips = Clips(false))
            for (Element &c : clips->children)
                if (Get(c, L"id") == id) return &c;
        return nullptr;
    }

    // An additive track by its id alone, wherever it is; null without one.
    Element *Adding(const std::wstring &id) {
        Element *found = nullptr;
        if (!id.empty())
            Each(root, [&](Element &e) {
                if (!found && e.name == L"keys" && Get(e, L"add") == L"true" && Get(e, L"id") == id) found = &e;
            });
        return found;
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
    std::wstring PixelsOf(const std::wstring &asset) const {
        const auto it = pixels_.find(asset);
        return it == pixels_.end() ? std::wstring() : it->second;
    }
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
    // An image a package keeps as it is, uncompressed.
    void Exact(const std::wstring &image) {
        for (Element &c : root.children)
            for (Element &a : c.children)
                if (c.name == L"assets" && a.name == L"image" && Get(a, L"id") == image) Put(&a, L"exact", L"true");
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
        // A scene that says `hdr` anywhere is format 4 and any other 3, as scenegraph::Write writes it.
        const std::wstring format = std::to_wstring(sg::SaysHdr(root) ? sg::kHighlightFormat : sg::kFormat);
        for (auto &[name, value] : root.attributes)
            if (name == L"format") value = format;
        m->scene.document = xml::Write(root);
        if (m->scene.document.size() > sg::kMaxTextBytes) return Refuse("project.refused.size");
        sg::Document d;
        std::wstring why;
        if (!sg::Parse(m->scene.document, sg::Mode::Package, &d, &why)) {
            ALOG(L"project: refused: %s", why.c_str());
            const auto says = [&](const wchar_t *words) { return why.find(words) != std::wstring::npos; };
            if (says(L"attach: at most")) return Refuse("project.refused.attach_deep", sg::kMaxAttached);
            return Refuse(says(L"attach: it would move with")  ? "project.refused.attach_circle"
                          : says(L"attach: in a group")        ? "project.refused.attach_group"
                          : says(L"attach:")                   ? "project.refused.gone"
                          : says(L"only one keys or drive")    ? "project.refused.moved"
                          : says(L"unsuitable kind or range") ? "project.refused.setting_use"
                          : says(L"depend on each other")     ? "project.refused.setting_circle"
                                                              : "project.refused.value");
        }
        m->scene.pixels = std::move(pixels_);
        // A layer, an effect, a clip or an additive track that has gone takes its name with it, and a rig those of its chains.
        std::set<std::wstring> layers;
        Each(root, [&](const Element &e) {
            if (IsLayer(e) || IsEffect(e) || e.name == L"clip" || (e.name == L"keys" && e.Find(L"id"))) layers.insert(Get(e, L"id"));
        });
        for (const std::wstring &track : muted)
            if (layers.count(track)) m->muted.insert(track);
        for (const auto &[id, name] : names_)
            if (layers.count(id) || m->scene.pixels.count(id.substr(0, id.find(L'/')))) m->names[id] = name;
        if (layers.count(chosen.layer)) m->chosen = chosen;
        if (layers.count(clicks.on)) m->clicks = clicks;
        for (const auto &[rig, mesh] : meshes)
            if (!mesh.Plain() && m->scene.pixels.count(rig) && IsAsset(rig, L"rig")) m->meshes[rig] = mesh;
        for (const auto &[layer, list] : eyes)
            if (!list.empty() && layers.count(layer)) m->eyes[layer] = list;
        for (const auto &[layer, parts] : lids)
            if (layers.count(layer) && (parts.whole() || layers.count(parts.group))) m->lids[layer] = parts;
        for (const auto &[bone, strand] : physics)
            if (const At of = Layer(bone.substr(0, bone.find(L'/'))); of && of->Find(L"rig")) m->physics[bone] = strand;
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

    // Takes out the pictures, masks and rigs nothing names any more, and bones and shapes nothing is said of.
    void DropUnused() {
        Each(root, [](Element &e) {
            auto &list = e.children;
            list.erase(std::remove_if(list.begin(), list.end(), [](const Element &c) {
                return (c.name == L"bone" || c.name == L"shape") && c.children.empty() && c.attributes.size() < 2;
            }), list.end());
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
        if (dropSettings) DropUnusedSettings(root);
    }

    // What there is too much of, or too little, which the reader says only in words for an author.
    Result Over() const {
        size_t layers = 0, effects = 0, emitters = 0, deepest = 0;
        double particles = 0;
        Result over;
        auto refuse = [&](const char *key, size_t n) {
            if (over.why.empty()) over = Refuse(key, n);
        };
        // Keys: so many on a track, and in the whole scene; motions: so many on one layer, bone or the camera.
        size_t keys = 0;
        Each(root, [&](const Element &in) {
            size_t motions = 0;
            for (const Element &c : in.children) {
                motions += IsMotion(c);
                if (c.name != L"keys") continue;
                keys += c.children.size();
                if (c.children.size() > sg::kMaxKeys) refuse("project.refused.keys", sg::kMaxKeys);
            }
            if (motions > sg::kMaxMotionsPerNode) refuse("project.refused.motions", sg::kMaxMotionsPerNode);
        });
        if (keys > sg::kMaxAllKeys) refuse("project.refused.all_keys", sg::kMaxAllKeys);
        for (const Element &c : root.children)
            if (c.name == L"clips" && c.children.size() > sg::kMaxClips) refuse("project.refused.clips", sg::kMaxClips);
        const std::function<void(const Element &, size_t)> walk = [&](const Element &in, size_t depth) {
            size_t own = 0;
            for (const Element &c : in.children) {
                own += IsEffect(c);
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
    size_t taking = 0, placed = 0;
    for (const Element *e : layers) {
        // What is attached to a layer is where that is, and takes no room.
        if (e->Find(L"attach")) continue;
        ++placed;
        if (Get(*e, L"space") == L"screen") return false;
        if (!TakesBox(*e)) continue;
        ++taking;
        for (const wchar_t *name : {L"x", L"y", L"width", L"height", L"anchor"})
            if (Get(*e, L"full") != L"true" && e->Find(name)) return false;
    }
    return taking == 0 || taking == placed;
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

// What a layer is attached to: "layer" or "layer/bone", and the first of these.
std::wstring HostOf(const Element &e) {
    const std::wstring to = Get(e, L"attach");
    return to.substr(0, to.find(L'/'));
}
// Why a place cannot be kept.
Result Refuse(scenedrag::Refusal why) {
    switch (why) {
    case scenedrag::Refusal::Around: return Refuse("project.refused.group_fills");
    case scenedrag::Refusal::Shape: return Refuse("project.refused.move_shape");
    case scenedrag::Refusal::Gone: return Refuse("project.refused.gone");
    default: return Refuse("project.refused.value");
    }
}

// Puts what `to` has of the places, sizes and turns of the layers `concerned` into the document, where `was`,
// the document as it is read, has something else.
bool PutPlaces(Scene &s, const sg::Document &to, const sg::Document &was, const std::function<bool(const sg::Node &)> &concerned);

// `done`, which came of `before` with the layers `ids` moved to other groups or attached to something else, with the places
// in which they are where they were. Without a canvas to reckon on, they keep the numbers they had.
Result Carried(const Result &done, const Moment &before, const scenedrag::Canvas &canvas, const std::vector<std::wstring> &ids, bool close) {
    if (!done || !(canvas.width > 0)) return done;
    Scene placed(*done.moment);
    sg::Document was, now;
    if (!placed.ok() || !sg::Parse(before.scene.document, sg::Mode::Package, &was, nullptr) || !sg::Parse(done.moment->scene.document, sg::Mode::Package, &now, nullptr))
        return placed.Broken();
    sg::Document carried = now;
    if (const scenedrag::Refusal why = scenedrag::Carry(&carried, was, canvas, ids, close); why != scenedrag::Refusal::None) return Refuse(why);
    if (!PutPlaces(placed, carried, now, [](const sg::Node &) { return true; })) return placed.Broken();
    placed.made = done.made;
    return placed.Done();
}
// The scene with every layer that `goes` attached to nothing, where it is with everything at rest; `m` itself when there is
// none.
Result Loosen(const Moment &m, const std::function<bool(const Element &)> &goes, const scenedrag::Canvas &canvas) {
    Scene s(m);
    if (!s.ok()) return s.Broken();
    std::vector<std::wstring> ids;
    Each(s.root, [&](Element &e) {
        if (!IsLayer(e) || !e.Find(L"attach") || !goes(e)) return;
        Put(&e, L"attach", std::nullopt);
        ids.push_back(Get(e, L"id"));
    });
    if (ids.empty()) return {std::make_shared<Moment>(m), L"", {}};
    return Carried(s.Done(), m, canvas, ids, true);
}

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

// Takes away those of the clips that nothing is in any more.
void DropClips(Scene &s, std::set<std::wstring> ids) {
    Each(s.root, [&](const Element &e) { if (IsMotion(e)) ids.erase(Get(e, L"clip")); });
    if (Element *clips = ids.empty() ? nullptr : s.Clips(false)) {
        auto &list = clips->children;
        list.erase(std::remove_if(list.begin(), list.end(), [&](const Element &c) { return ids.count(Get(c, L"id")) > 0; }), list.end());
        if (list.empty()) s.root.children.erase(s.root.children.begin() + (clips - s.root.children.data()));
    }
}

// The name of a layer the person has not named: what it is, and its number. A picture's part cut out of it
// (CutOut) is its foreground; those after the first have their number.
std::wstring DefaultName(const std::wstring &id, const std::wstring &kind) {
    const size_t dash = id.rfind(L'-');
    long long n = 0;
    if (dash == std::wstring::npos || !ParseInt(std::wstring_view(id).substr(dash + 1), &n)) return id;
    const std::wstring stem = id.substr(0, dash);
    if (stem == kCut && kind == L"layer") return n > 1 ? i18n::Tr("project.layer.cut") + L" " + std::to_wstring(n) : i18n::Tr("project.layer.cut");
    for (const wchar_t *part : {kEyes, kEyeParts[0], kEyeParts[1], kEyeParts[2], kEyeParts[3], kBounds})
        if (stem == part) return n > 1 ? i18n::Tr("project.layer." + ToUtf8(stem)) + L" " + std::to_wstring(n) : i18n::Tr("project.layer." + ToUtf8(stem));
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

Result FromDocument(const std::string &document, const std::wstring &name, std::map<std::wstring, std::wstring> pixels,
                    const std::function<std::wstring(const std::wstring &id)> &called) {
    Moment m;
    m.scene.document = document;
    m.scene.pixels = std::move(pixels);
    Scene s(m);
    if (!s.ok()) return s.Broken();
    std::wstring title(Trim(name.substr(0, 64)));
    if (title.empty()) title = i18n::Tr("project.unnamed");
    Put(&s.root, L"name", title);
    Put(&s.root, L"author", std::nullopt);
    for (Element &assets : s.root.children) {
        if (assets.name != L"assets") continue;
        for (Element &a : assets.children) {
            const std::wstring id = Get(a, L"id");
            if (!s.HasAsset(id)) return s.Broken();
            // Kept as pixels, they are no longer the files they came in: called as the Editor calls its own.
            Put(&a, L"file", (a.name == L"mask" ? L"masks/" : L"pictures/") + id + L".png");
        }
    }
    Each(s.root, [&](const Element &e) {
        if (!IsLayer(e) && !IsEffect(e)) return;
        const std::wstring id = Get(e, L"id");
        if (const std::wstring words = id.empty() ? std::wstring() : called(id); !words.empty()) s.Name(id, words);
    });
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
        Each(s.root, [&](Element &to) {
            if (IsLayer(to) && HostOf(to) == old) Put(&to, L"attach", id + Get(to, L"attach").substr(old.size()));
        });
        s.Name(id, s.NameOf(old));
        s.Name(old, L"");
        if (const auto eyes = s.eyes.find(old); eyes != s.eyes.end()) {
            s.eyes[id] = eyes->second;
            s.eyes.erase(old);
        }
        if (const auto parts = s.lids.find(old); parts != s.lids.end()) {
            s.lids[id] = parts->second;
            s.lids.erase(old);
        }
        for (auto &[layer, parts] : s.lids)
            if (parts.group == old) parts.group = id;
        std::map<std::wstring, project::BonePhysics> strands;
        for (auto &[bone, strand] : s.physics) strands[bone.compare(0, old.size() + 1, old + L"/") == 0 ? id + bone.substr(old.size()) : bone] = std::move(strand);
        s.physics = std::move(strands);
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

Result Remove(const Moment &m, const std::vector<std::wstring> &given, const scenedrag::Canvas &canvas) {
    // The closing eyes go with the layer they are made of, and with them the clips nothing else is in.
    const std::vector<std::wstring> ids = WithEyes(m, given);
    std::set<std::wstring> blinks;
    {
        Scene s(m);
        for (const auto &[layer, parts] : m.lids)
            if (const Scene::At at = std::find(ids.begin(), ids.end(), parts.group) != ids.end() ? s.Layer(parts.group) : Scene::At{})
                Each(*at, [&](const Element &e) { if (IsMotion(e) && e.Find(L"clip")) blinks.insert(Get(e, L"clip")); });
    }
    std::set<std::wstring> going;
    {
        Scene s(m);
        for (const std::wstring &id : ids)
            if (const Scene::At at = s.Layer(id)) Each(*at, [&](const Element &e) { if (IsLayer(e)) going.insert(Get(e, L"id")); });
    }
    const Result loose = Loosen(m, [&](const Element &e) { return going.count(HostOf(e)) && !going.count(Get(e, L"id")); }, canvas);
    if (!loose) return loose;
    Scene s(*loose.moment);
    if (!s.ok()) return s.Broken();
    if (ids.empty()) return Refuse("project.refused.gone");
    for (const std::wstring &id : ids) {
        // One in a group removed before it has gone with that group.
        if (const Scene::At at = s.Layer(id)) at.parent->children.erase(at.parent->children.begin() + at.index);
        else if (Scene fresh(m); !fresh.Layer(id)) return Refuse("project.refused.gone");
    }
    DropClips(s, std::move(blinks));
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
    std::map<std::wstring, std::wstring> copies, tracked;
    const std::function<void(Element *)> fresh = [&](Element *e) {
        const std::wstring old = Get(*e, L"id"), given = copies[old] = s.NewId(e->name);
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
        // And so do its additive tracks and those of its bones, which are called and muted by it.
        const auto tracks = [&](Element *in) {
            for (Element &c : in->children) {
                const std::wstring was = Get(c, L"id");
                if (c.name != L"keys" || was.empty()) continue;
                const std::wstring now = tracked[was] = s.NewId(L"track");
                Put(&c, L"id", now);
                s.Name(now, s.NameOf(was));
                if (s.muted.count(was)) s.muted.insert(now);
                for (Element &motion : in->children)
                    if (IsMotion(motion) && Get(motion, L"property") == was + kWeight) Put(&motion, L"property", now + kWeight);
            }
        };
        tracks(e);
        for (Element &c : e->children)
            if (c.name == L"bone" || c.name == L"shape") tracks(&c);
        for (Element &c : e->children)
            if (IsLayer(c)) fresh(&c);
    };
    fresh(&parent->children[next]);
    // A copy attached to a layer that was copied with it goes with that copy.
    Each(parent->children[next], [&](Element &e) {
        const std::wstring on = HostOf(e);
        if (const auto copy = copies.find(on); IsLayer(e) && copy != copies.end()) Put(&e, L"attach", copy->second + Get(e, L"attach").substr(on.size()));
    });
    // Its chains have the physics of those they are copies of, with the copies of what came of it.
    for (const auto &[bone, strand] : m.physics) {
        const size_t slash = bone.find(L'/');
        const auto copy = copies.find(bone.substr(0, slash));
        if (copy == copies.end()) continue;
        project::BonePhysics &its = s.physics[copy->second + bone.substr(slash)] = strand;
        for (std::wstring &track : its.tracks)
            if (const auto now = tracked.find(track); now != tracked.end()) track = now->second;
    }
    s.made.push_back(Get(parent->children[next], L"id"));
    return s.Done();
}

Result Move(const Moment &m, const std::vector<std::wstring> &given, const Place &place, const scenedrag::Canvas &canvas) {
    const std::vector<std::wstring> ids = WithEyes(m, given);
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
    return Carried(s.Done(), m, canvas, ids, false);
}

Result Group(const Moment &m, const std::vector<std::wstring> &given) {
    const std::vector<std::wstring> ids = WithEyes(m, given);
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
    // The camera moves a group as one, by the group's depth; what is attached to a layer, by that one's.
    const auto placed = std::find_if(layers.begin(), layers.end(), [](const Element *e) { return !e->Find(L"attach"); });
    const std::wstring *depth = placed == layers.end() ? nullptr : (*placed)->Find(L"depth");
    const bool alike = std::all_of(layers.begin(), layers.end(), [&](const Element *e) { return e->Find(L"attach") || Get(*e, L"depth") == (depth ? *depth : L""); });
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
        if (c.Find(L"attach")) continue;  // where that has it, group or none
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

Result Set(const Moment &given, const std::wstring &id, const Values &values, const scenedrag::Canvas &canvas) {
    const auto sets = [&](const wchar_t *name) { return std::find_if(values.begin(), values.end(), [&](const auto &v) { return v.first == name; }); };
    // Without its rig there is nothing to be attached to.
    const bool straight = sets(L"rig") != values.end() && !sets(L"rig")->second;
    const Result loose = straight ? Loosen(given, [&](const Element &e) { return HostOf(e) == id; }, canvas) : Result{};
    if (straight && !loose) return loose;
    const Moment &m = straight ? *loose.moment : given;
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
    if (const auto attach = sets(L"attach"); attach != values.end()) {
        // Whether there is such a bone the document alone does not say.
        if (const Scene::At host = attach->second ? s.Layer(HostOf(*at)) : Scene::At{}; host && attach->second->find(L'/') != std::wstring::npos && canvas.rig) {
            const auto rig = canvas.rig(Get(*host, L"rig"));
            const std::wstring bone = attach->second->substr(attach->second->find(L'/') + 1);
            if (rig && std::none_of(rig->bones.begin(), rig->bones.end(), [&](const auto &b) { return b.id == bone; })) return Refuse("project.refused.gone");
        }
        return Carried(s.Done(), m, canvas, {id}, !attach->second);
    }
    bool holds = false;  // something is attached to it, in the units of its box
    Each(s.root, [&](const Element &e) { holds = holds || (IsLayer(e) && HostOf(e) == id); });
    Result done = s.Done();
    if (!done || !(canvas.width > 0) || !(respaced || (room && (inGroup || holds)))) return done;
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
    const std::function<bool(const sg::Node &)> round = [&](const sg::Node &n) { return holds || n.id == id || std::any_of(n.children.begin(), n.children.end(), round); };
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
        // A chain of bones is "<rig>/<chain>", a bone of one "<rig>/bone:<bone>".
        const size_t slash = id.find(L'/');
        if (slash == std::wstring::npos ? !s.Layer(id) && !s.Effect(id) && !s.Clip(id) && !s.Adding(id) : !s.IsAsset(id.substr(0, slash), L"rig")) return Refuse("project.refused.gone");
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

// --- keyframes ---------------------------------------------------------------------------------

namespace {

bool Additive(const Element &e) { return Get(e, L"add") == L"true"; }
bool IsTrack(const Element &e, const Track &t) {
    return e.name == L"keys" && Get(e, L"property") == t.property && (t.add.empty() ? !Additive(e) : Additive(e) && Get(e, L"id") == t.add);
}
Element *TrackIn(Element *holder, const Track &t) {
    if (holder)
        for (Element &c : holder->children)
            if (IsTrack(c, t)) return &c;
    return nullptr;
}
double AtOf(const Element &key) {
    double at = 0;
    return Number(Get(key, L"at"), &at) ? at : 0;
}
// The key of a track nearest `at`, within kKeyApart of it; -1 for none.
int KeyNear(const Element &track, double at) {
    int best = -1;
    double nearest = kKeyApart * (1 + 1e-9);
    for (size_t i = 0; i < track.children.size(); ++i)
        if (const double off = std::abs(AtOf(track.children[i]) - at); off <= nearest) {
            nearest = off;
            best = (int)i;
        }
    return best;
}
// Every track in the scene, as `pick` says.
std::vector<Element *> TracksWhere(Scene &s, const std::function<bool(const Element &)> &pick) {
    std::vector<Element *> out;
    Each(s.root, [&](Element &e) {
        if (e.name == L"keys" && pick(e)) out.push_back(&e);
    });
    return out;
}

// What a track's keys lie along: from `low` to `high` seconds, or along an input (`input`), whose values usually
// run from `low` to `high`.
struct Span {
    double low = 0, high = 0;
    bool input = false;
};
Span InputSpan(Scene &s, const std::wstring &by) {
    Span span{0, 1, true};  // the time of day, waking, the sound, the battery, how far media has played
    if (by == L"date.month") span = {1, 12, true};
    else if (!by.empty() && by[0] == L'$')
        if (Element *settings = s.Settings(false))
            Each(*settings, [&](const Element &e) {
                double low = 0, high = 1;
                if (e.name != L"number" || Get(e, L"id") != by.substr(1)) return;
                if (e.Find(L"min")) Number(Get(e, L"min"), &low);
                if (e.Find(L"max")) Number(Get(e, L"max"), &high);
                if (low < high) span = {low, high, true};
            });
    return span;
}
Span SpanOf(Scene &s, const Element &track) {
    if (const std::wstring *by = track.Find(L"by")) return InputSpan(s, *by);
    double length = sg::kDefaultLength, v = 0;
    if (const std::wstring *clip = track.Find(L"clip")) {
        const Element *c = s.Clip(*clip);
        if (c && c->Find(L"by")) return InputSpan(s, Get(*c, L"by"));
        if (c && Number(Get(*c, L"length"), &v)) length = v;
    } else if (Number(Get(track, L"duration"), &v)) {
        length = v;
    } else if (Number(Get(s.root, L"length"), &v)) {
        length = v;
    }
    return {0, length, false};
}
Result Outside(const Span &span) { return Refuse("project.refused.key_time", Text(span.high)); }
bool Within(const Element &track, const Span &span) {
    return span.input || std::all_of(track.children.begin(), track.children.end(), [&](const Element &k) {
        const double at = AtOf(k);
        return at >= -1e-9 && at <= span.high + 1e-9;
    });
}
std::wstring Word(const std::string &text) { return Sha256Of(text.data(), text.size()).substr(0, 16); }
// The tracks as they are, in a word, whatever they are called and however much there is of them; empty once one has gone.
std::wstring MadeNow(Scene &s, const std::vector<std::wstring> &tracks) {
    std::string text;
    for (const std::wstring &id : tracks) {
        const Element *track = s.Adding(id);
        if (!track) return {};
        Element keys = *track;
        Put(&keys, L"id", std::nullopt);
        Put(&keys, L"weight", std::nullopt);
        text += xml::Write(keys);
    }
    return Word(text);
}
// Keys are apart, as written with their times rounded (scenedrag::Text), when at least this far.
constexpr double kWrittenApart = kKeyApart * 0.85;
// A track's keys moved from lying along `from` to lying along `to`, spread over it as they were. False where two of
// them would come too near.
bool Spread(Element *track, const Span &from, const Span &to) {
    const double f = from.high > from.low ? (to.high - to.low) / (from.high - from.low) : 1;
    for (Element &k : track->children) Put(&k, L"at", Text(to.low + (AtOf(k) - from.low) * f));
    for (size_t i = 1; i < track->children.size(); ++i)
        if (AtOf(track->children[i]) - AtOf(track->children[i - 1]) < kWrittenApart) return false;
    return true;
}
// The keys of tracks that follow something else now: spread over it with `fit`, or where they were if they fit there.
Result Refit(Scene &s, const std::vector<Element *> &tracks, const std::vector<Span> &was, bool fit) {
    for (size_t i = 0; i < tracks.size(); ++i) {
        const Span now = SpanOf(s, *tracks[i]);
        if (fit) {
            if (!Spread(tracks[i], was[i], now)) return Refuse("project.refused.keys_near");
        } else if (!Within(*tracks[i], now)) return Outside(now);
    }
    return {};
}

// How the curve runs on from a key; nothing for an empty `ease`.
void SetEase(Element *key, const std::wstring &ease, const std::wstring &bezier, const std::wstring &handles = {}) {
    if (ease.empty()) return;
    Put(key, L"ease", ease == L"linear" ? std::nullopt : std::optional(ease));
    // Its control points in one form or the other: those given, else those it has, else CSS's "ease".
    std::optional<std::wstring> parts, amounts;
    if (ease == L"bezier") {
        if (!handles.empty()) amounts = handles;
        else if (!bezier.empty()) parts = bezier;
        else if (key->Find(L"handles")) amounts = Get(*key, L"handles");
        else parts = key->Find(L"bezier") ? Get(*key, L"bezier") : L"0.25 0.1 0.25 1";
    }
    Put(key, L"bezier", parts);
    Put(key, L"handles", amounts);
}
// A key's `handles`, where it has them.
std::optional<std::array<double, 4>> HandlesOf(const Element &key) {
    const std::wstring *text = key.Find(L"handles");
    if (!text) return std::nullopt;
    std::array<double, 4> out{};
    std::wistringstream words(*text);
    for (double &n : out) {
        std::wstring word;
        if (!(words >> word) || !Number(word, &n)) return std::nullopt;
    }
    return out;
}
// To five places: two of the four are parts of the way to the next key.
std::wstring HandlesText(const std::array<double, 4> &h) {
    std::wstring out;
    for (const double n : h) {
        std::wstring s = Format(L"%.5f", n);
        s.erase(s.find_last_not_of(L'0') + 1);
        if (s.back() == L'.') s.pop_back();
        out += (out.empty() ? L"" : L" ") + (s == L"-0" ? L"0" : s);
    }
    return out;
}

// Takes a track from what holds it, and with an additive one what moves its weight.
void Drop(Element *holder, const Element *track) {
    const std::wstring weight = Additive(*track) && track->Find(L"id") ? Get(*track, L"id") + L".weight" : L"";
    auto &list = holder->children;
    list.erase(list.begin() + (track - list.data()));
    if (!weight.empty())
        list.erase(std::remove_if(list.begin(), list.end(), [&](const Element &c) { return IsMotion(c) && Get(c, L"property") == weight; }), list.end());
}
// A camera that does not move is not written.
void DropStillCamera(Scene &s) {
    auto &list = s.root.children;
    list.erase(std::remove_if(list.begin(), list.end(), [](const Element &e) { return e.name == L"camera" && e.children.empty(); }), list.end());
}

// The lowest and highest a property's numbers may be, from the reader's tables: what keys of it may hold, and an
// additive track as much below nothing as above. Unbounded where the tables do not bound it: a place, a shader's numbers.
struct Bounds {
    double low = -1e300, high = 1e300;
};
Bounds BoundsOf(Scene &s, const Track &t) {
    static const std::vector<sg::AttributeInfo> table = sg::AttributeTable();
    Bounds b;
    const auto from = [&](const std::wstring &element, const std::wstring &name) {
        for (const sg::AttributeInfo &a : table)
            if (a.element == element && a.name == name && a.high > a.low) {
                b = {a.low, a.high};
                return true;
            }
        return false;
    };
    Element *holder = s.Mover(t.on, false);
    const size_t dot = t.property.find(L'.');
    const std::wstring owner = dot == std::wstring::npos ? L"" : t.property.substr(0, dot), name = t.property.substr(dot + 1);
    const bool weight = holder && name == L"weight" && std::any_of(holder->children.begin(), holder->children.end(), [&](const Element &c) {
        return c.name == L"keys" && Additive(c) && Get(c, L"id") == owner;
    });
    if (!holder) return b;
    if (weight) b = {0, 1};
    else if (t.on.empty()) { if (t.property == L"scale") b = {0.1, 10}; }
    else if (holder->name == L"shape") from(L"shape", t.property);
    else if (t.on.find(L'/') != std::wstring::npos) from(owner.empty() ? L"bone" : owner, owner.empty() ? t.property : name);
    else if (!owner.empty()) {
        for (const Element &c : holder->children)
            if (IsEffect(c) && Get(c, L"id") == owner && c.Find(L"type")) from(L"effect " + Get(c, L"type"), name) || from(L"effect", name);
    } else if (!from(holder->name, t.property)) {
        from(L"node", t.property);
    }
    if (!t.add.empty() && b.high - b.low < 1e299) b = {-(b.high - b.low), b.high - b.low};
    return b;
}
// The numbers of a value moved by `by`, kept within `bounds`; a colour, a setting and words stay as they are.
std::wstring Shifted(const std::wstring &value, double by, const Bounds &bounds) {
    if (by == 0 || value.empty() || value[0] == L'$' || value[0] == L'#') return value;
    std::wstring out;
    size_t at = 0;
    while (at < value.size()) {
        const size_t end = std::min(value.find(L' ', at), value.size());
        double v = 0;
        if (!Number(value.substr(at, end - at), &v)) return value;
        out += (out.empty() ? L"" : L" ") + Text(std::clamp(v + by, bounds.low, bounds.high));
        at = value.find_first_not_of(L' ', end);
        if (at == std::wstring::npos) break;
    }
    return out.empty() ? value : out;
}
// What a property is written as where its holder says so: an attribute, an effect's parameter, a shader's or a
// Lottie animation's numbers; empty where it is not written.
std::wstring WrittenOf(const Element &holder, const std::wstring &property) {
    const size_t dot = property.find(L'.');
    if (dot == std::wstring::npos) return Get(holder, property.c_str());
    const std::wstring owner = property.substr(0, dot), name = property.substr(dot + 1);
    for (const Element &c : holder.children) {
        if (owner == L"param" && c.name == L"param" && Get(c, L"slot") == name) return Get(c, L"value");
        if (owner == L"slot" && c.name == L"slot" && Get(c, L"id") == name) return Get(c, L"value");
        if (IsEffect(c) && Get(c, L"id") == owner) return Get(c, name.c_str());
        if (owner == L"sway" && c.name == L"sway") return Get(c, name.c_str());
    }
    return {};
}
// How many numbers a property has: those it is written with, or one.
size_t WidthOf(const Element &holder, const std::wstring &property) {
    const std::wstring written = WrittenOf(holder, property);
    if (written.empty() || written[0] == L'$' || written[0] == L'#') return 1;
    return std::max<size_t>(1, std::min<size_t>(4, sg::Components(written).size()));
}
std::wstring Numbers(const std::vector<double> &v) {
    std::wstring out;
    for (const double n : v) out += (out.empty() ? L"" : L" ") + Text(n);
    return out;
}

// Where a property of a layer, a bone or the camera is in a frame: its `width` numbers, or none when it is not there.
const sg::Placed *PlacedOf(const std::vector<sg::Placed> &nodes, const std::wstring &id) {
    for (const sg::Placed &p : nodes) {
        if (p.node->id == id) return &p;
        if (const sg::Placed *c = PlacedOf(p.children, id)) return c;
    }
    return nullptr;
}
std::vector<double> Probe(const sg::Frame &f, const std::wstring &on, const std::wstring &property, size_t width) {
    if (on.empty()) {
        if (property == L"x") return {f.cameraX};
        if (property == L"y") return {f.cameraY};
        if (property == L"scale") return {f.cameraScale};
        if (property == L"rotation") return {f.cameraRotation};
        return {};
    }
    const size_t slash = on.find(L'/');
    const sg::Placed *p = PlacedOf(f.nodes, on.substr(0, slash));
    if (!p) return {};
    if (slash != std::wstring::npos) {
        for (const sg::PlacedBone &b : p->bones) {
            if (b.bone->id != on.substr(slash + 1)) continue;
            const std::map<std::wstring, double> pose{{L"rotation", b.pose.rotation}, {L"x", b.pose.x}, {L"y", b.pose.y}, {L"scale-x", b.pose.scaleX},
                                                      {L"scale-y", b.pose.scaleY}, {L"sway.strength", b.sway.strength}, {L"sway.period", b.sway.period},
                                                      {L"sway.lag", b.sway.lag}, {L"sway.irregularity", b.sway.irregularity},
                                                      {L"sway.lean", b.sway.lean}, {L"sway.phase", b.sway.phase}};
            const auto it = pose.find(property);
            if (it != pose.end() && (property.compare(0, 5, L"sway.") != 0 || b.sways)) return {it->second};
        }
        return {};
    }
    const auto numbers = [&](const std::array<float, 4> &v) { return std::vector<double>(v.begin(), v.begin() + std::min<size_t>(width, 4)); };
    const size_t dot = property.find(L'.');
    if (dot != std::wstring::npos && property.compare(0, dot, L"param") != 0 && property.compare(0, dot, L"slot") != 0) {
        for (const sg::PlacedEffect &e : p->effects)
            if (e.effect->id == property.substr(0, dot))
                if (const auto it = e.values.find(property.substr(dot + 1)); it != e.values.end()) return numbers(it->second);
        return {};
    }
    const auto it = p->values.find(property);
    return it == p->values.end() ? std::vector<double>{} : numbers(it->second);
}

}  // namespace

Result SetKey(const Moment &m, const Track &t, const KeyAt &key) {
    Scene s(m);
    if (!s.ok()) return s.Broken();
    if (!std::isfinite(key.at)) return Refuse("project.refused.value");
    Element *holder = s.Mover(t.on, t.add.empty());
    Element *track = TrackIn(holder, t);
    if (!holder || (!track && !t.add.empty())) return Refuse("project.refused.gone");
    if (!track) {
        // Keys and a drive cannot both set it.
        for (const Element &c : holder->children)
            if (c.name == L"drive" && Get(c, L"property") == t.property) return Refuse("project.refused.moved");
        holder->children.push_back({L"keys", {{L"property", t.property}}, {}, 0});
        track = &holder->children.back();
    }
    const Span span = SpanOf(s, *track);
    double at = key.at;
    if (!span.input) {
        if (at < -kKeyApart || at > span.high + kKeyApart) return Outside(span);
        at = std::clamp(at, 0.0, span.high);
    }
    auto &keys = track->children;
    Element *k = nullptr;
    if (const int found = KeyNear(*track, at); found >= 0) {
        k = &keys[found];
        if (key.value) Put(k, L"value", *key.value);
    } else {
        if (!key.value) return Refuse("project.refused.gone");
        size_t i = 0;
        while (i < keys.size() && AtOf(keys[i]) < at) ++i;
        Element made{L"key", {{L"at", Text(at)}, {L"value", *key.value}}, {}, 0};
        // It runs on as the key before it does, or as the one after it where it is the first.
        if (const Element *like = i > 0 ? &keys[i - 1] : i < keys.size() ? &keys[i] : nullptr)
            for (const wchar_t *name : {L"ease", L"bezier", L"handles"})
                if (const std::wstring *v = like->Find(name)) Put(&made, name, *v);
        // Put into a stretch with handles, it cuts them in two, each part keeping the shape the curve has there.
        if (const auto handles = i > 0 && i < keys.size() ? HandlesOf(keys[i - 1]) : std::nullopt) {
            const double from = AtOf(keys[i - 1]), to = AtOf(keys[i]);
            const auto value = [&](const Element &k) {
                std::wstring text = Get(k, L"value");
                sg::Document d;
                if (!text.empty() && text[0] == L'$' && sg::Parse(m.scene.document, sg::Mode::Package, &d, nullptr)) text = sg::ValueOf(d, {}, text.substr(1));
                double v = 0;
                Number(text, &v);
                return v;
            };
            const sg::HandleHalves halves = sg::CutHandles(*handles, value(keys[i]) - value(keys[i - 1]), (at - from) / (to - from));
            Put(&keys[i - 1], L"handles", HandlesText(halves.before));
            Put(&made, L"handles", HandlesText(halves.after));
        }
        k = &*keys.insert(keys.begin() + i, std::move(made));
    }
    SetEase(k, key.ease, key.bezier, key.handles);
    return s.Done();
}

Result RemoveKeys(const Moment &m, const Track &t, const std::vector<double> &at) {
    Scene s(m);
    if (!s.ok()) return s.Broken();
    Element *holder = s.Mover(t.on, false), *track = TrackIn(holder, t);
    if (!track || at.empty()) return Refuse("project.refused.gone");
    std::set<size_t> going;
    for (const double a : at) {
        const int i = std::isfinite(a) ? KeyNear(*track, a) : -1;
        if (i < 0) return Refuse("project.refused.gone");
        going.insert((size_t)i);
    }
    for (auto i = going.rbegin(); i != going.rend(); ++i) track->children.erase(track->children.begin() + *i);
    if (track->children.empty()) Drop(holder, track);
    DropStillCamera(s);
    return s.Done();
}

Result MoveKeys(const Moment &m, const Moment &before, const std::vector<Keys> &keys, const Shift &shift) {
    Scene s(m), from(before);
    if (!s.ok() || !from.ok()) return s.Broken();
    for (const double v : {shift.by, shift.scale, shift.pivot, shift.value})
        if (!std::isfinite(v)) return Refuse("project.refused.value");
    if (keys.empty() || !(shift.scale > 0)) return Refuse("project.refused.value");
    // Each track as it was when the gesture began, which of its keys move, and where it is now.
    struct Job {
        Track track;
        Element *to;
        std::vector<Element> was;
        std::vector<bool> moved;
        Span span;
        std::vector<double> at;  // of the keys that move, in order
    };
    std::vector<Job> jobs;
    for (const Keys &k : keys) {
        const Element *was = TrackIn(from.Mover(k.track.on, false), k.track);
        Element *to = TrackIn(s.Mover(k.track.on, false), k.track);
        if (!was || !to || k.at.empty()) return Refuse("project.refused.gone");
        auto job = std::find_if(jobs.begin(), jobs.end(), [&](const Job &j) { return j.to == to; });
        if (job == jobs.end()) job = jobs.insert(jobs.end(), Job{k.track, to, was->children, std::vector<bool>(was->children.size()), SpanOf(s, *to), {}});
        for (const double a : k.at) {
            const int i = std::isfinite(a) ? KeyNear(*was, a) : -1;
            if (i < 0) return Refuse("project.refused.gone");
            job->moved[(size_t)i] = true;
        }
    }
    // Held back as a wall holds a drag: scaled no closer than kKeyApart, and no farther than keeps each track's keys
    // within its run, about the moment asked where that can be...
    const double pivot = shift.pivot;
    double least = 0, most = std::numeric_limits<double>::infinity();
    for (Job &j : jobs) {
        for (size_t i = 0; i < j.was.size(); ++i)
            if (j.moved[i]) j.at.push_back(AtOf(j.was[i]));
        for (size_t i = 1; i < j.at.size(); ++i)
            if (j.at[i] > j.at[i - 1]) least = std::max(least, kKeyApart / (j.at[i] - j.at[i - 1]));
        if (j.span.input) continue;
        if (j.at.back() > j.at.front()) most = std::min(most, j.span.high / (j.at.back() - j.at.front()));
        const double before = j.at.front() < pivot ? pivot / (pivot - j.at.front()) : -1,
                     after = j.at.back() > pivot ? (j.span.high - pivot) / (j.at.back() - pivot) : -1;
        for (const double bound : {before, after})
            if (bound > 0) most = std::min(most, bound);
    }
    const double scale = std::clamp(shift.scale, std::min(least, most), most);
    // ...and shifted no farther than keeps each within it.
    double low = -std::numeric_limits<double>::infinity(), high = -low;
    for (const Job &j : jobs)
        if (!j.span.input) {
            low = std::max(low, -(pivot + (j.at.front() - pivot) * scale));
            high = std::min(high, j.span.high - (pivot + (j.at.back() - pivot) * scale));
        }
    const double by = low <= high ? std::clamp(shift.by, low, high) : shift.by;
    for (Job &j : jobs) {
        const Bounds bounds = BoundsOf(s, j.track);
        std::vector<Element> out;
        std::vector<double> landed;
        for (size_t i = 0; i < j.was.size(); ++i) {
            if (!j.moved[i]) continue;
            Element k = j.was[i];
            double at = pivot + (AtOf(k) - pivot) * scale + by;
            if (!j.span.input) at = std::clamp(at, 0.0, j.span.high);
            Put(&k, L"at", Text(at));
            Put(&k, L"value", Shifted(Get(k, L"value"), shift.value, bounds));
            landed.push_back(AtOf(k));
            out.push_back(std::move(k));
        }
        // A key that stays where one moved to gives way to it.
        for (size_t i = 0; i < j.was.size(); ++i)
            if (!j.moved[i] && std::none_of(landed.begin(), landed.end(), [&](double a) { return std::abs(a - AtOf(j.was[i])) < kKeyApart; })) out.push_back(j.was[i]);
        std::stable_sort(out.begin(), out.end(), [](const Element &a, const Element &b) { return AtOf(a) < AtOf(b); });
        // Two pressed together against an end are one.
        for (size_t i = 1; i < out.size();)
            if (AtOf(out[i]) - AtOf(out[i - 1]) < kWrittenApart) out.erase(out.begin() + i - 1);
            else ++i;
        j.to->children = std::move(out);
    }
    return s.Done();
}

Result EaseKeys(const Moment &m, const std::vector<Keys> &keys, const std::wstring &ease, const std::wstring &bezier, const std::wstring &handles) {
    Scene s(m);
    if (!s.ok()) return s.Broken();
    if (ease.empty() || keys.empty()) return Refuse("project.refused.value");
    for (const Keys &k : keys) {
        Element *track = TrackIn(s.Mover(k.track.on, false), k.track);
        if (!track || k.at.empty()) return Refuse("project.refused.gone");
        for (const double a : k.at) {
            const int i = std::isfinite(a) ? KeyNear(*track, a) : -1;
            if (i < 0) return Refuse("project.refused.gone");
            SetEase(&track->children[(size_t)i], ease, bezier, handles);
        }
    }
    return s.Done();
}

Result PutInClip(const Moment &m, const Track &t, const std::wstring &clip, bool fit) {
    Scene s(m);
    if (!s.ok()) return s.Broken();
    Element *track = TrackIn(s.Mover(t.on, false), t);
    if (!track || (!clip.empty() && !s.Clip(clip))) return Refuse("project.refused.gone");
    const Span was = SpanOf(s, *track);
    for (const wchar_t *name : {L"duration", L"repeat", L"delay", L"gap", L"clip", L"by", L"smoothing"}) Put(track, name, std::nullopt);
    if (!clip.empty()) Put(track, L"clip", clip);
    if (Result refused = Refit(s, {track}, {was}, fit); !refused.why.empty()) return refused;
    return s.Done();
}

Result AddTrack(const Moment &m, const Track &on, const std::wstring &weight, const std::vector<KeyAt> &keys, const std::wstring &clip, const std::wstring &name) {
    Scene s(m);
    if (!s.ok()) return s.Broken();
    if (!clip.empty() && !s.Clip(clip)) return Refuse("project.refused.gone");
    const std::wstring id = s.NewId(L"track");
    Element *holder = s.Mover(on.on, true);
    if (!holder || on.property.empty()) return Refuse("project.refused.gone");
    Element e{L"keys", {{L"property", on.property}, {L"add", L"true"}, {L"id", id}}, {}, 0};
    if (!weight.empty()) Put(&e, L"weight", weight);
    if (!clip.empty()) Put(&e, L"clip", clip);
    const size_t width = WidthOf(*holder, on.property);
    holder->children.push_back(std::move(e));
    Element *track = &holder->children.back();
    const Span span = SpanOf(s, *track);
    std::vector<KeyAt> given = keys;
    // One that adds nothing, where the track starts.
    if (given.empty()) given.push_back({span.input ? span.low : 0, Numbers(std::vector<double>(width, 0)), L"", L"", L""});
    std::stable_sort(given.begin(), given.end(), [](const KeyAt &a, const KeyAt &b) { return a.at < b.at; });
    for (const KeyAt &k : given) {
        if (!std::isfinite(k.at) || !k.value) return Refuse("project.refused.value");
        if (!span.input && (k.at < -kKeyApart || k.at > span.high + kKeyApart)) return Outside(span);
        const double at = span.input ? k.at : std::clamp(k.at, 0.0, span.high);
        if (!track->children.empty() && at - AtOf(track->children.back()) < kKeyApart) return Refuse("project.refused.value");
        track->children.push_back({L"key", {{L"at", Text(at)}, {L"value", *k.value}}, {}, 0});
        SetEase(&track->children.back(), k.ease, k.bezier, k.handles);
    }
    s.Name(id, name);
    s.made.push_back(id);
    return s.Done();
}

Result MuteTracks(const Moment &m, const std::vector<std::wstring> &tracks, bool muted) {
    Scene s(m);
    if (!s.ok()) return s.Broken();
    if (tracks.empty()) return Refuse("project.refused.gone");
    for (const std::wstring &id : tracks) {
        if (!s.Adding(id)) return Refuse("project.refused.gone");
        if (muted) s.muted.insert(id);
        else s.muted.erase(id);
    }
    return s.Done();
}

namespace {

bool ByChance(const Element &motion) { return motion.name == L"wander" || (motion.name == L"keys" && motion.Find(L"gap")); }

// Takes from `holder` the motions that `goes` and what moves the weights of them. One with a motion by chance of the same
// property after it stands there adding nothing instead: the chance of that one comes from how many are before it
// (scenegraph.cpp Apply).
void Still(Element *holder, const std::function<bool(const Element &)> &goes) {
    auto &list = holder->children;
    std::set<std::wstring> weights;
    std::vector<size_t> gone;
    for (size_t i = 0; i < list.size(); ++i) {
        Element &c = list[i];
        if (!IsMotion(c) || !goes(c)) continue;
        const std::wstring property = Get(c, L"property"), id = Get(c, L"id");
        if (!id.empty()) weights.insert(id + kWeight);
        bool counts = false;
        for (size_t j = i + 1; j < list.size(); ++j) counts = counts || (IsMotion(list[j]) && Get(list[j], L"property") == property && ByChance(list[j]) && !goes(list[j]));
        if (!counts) {
            gone.push_back(i);
            continue;
        }
        const size_t width = c.children.empty() ? 1 : std::max<size_t>(1, sg::Components(Get(c.children[0], L"value")).size());
        c = Element{L"keys", {{L"property", property}, {L"add", L"true"}, {L"id", id.empty() ? L"rest-" + std::to_wstring(i) : id}, {L"weight", L"0"}},
                    {{L"key", {{L"at", L"0"}, {L"value", Numbers(std::vector<double>(width, 0))}}, {}, 0}}, 0};
    }
    for (auto i = gone.rbegin(); i != gone.rend(); ++i) list.erase(list.begin() + *i);
    list.erase(std::remove_if(list.begin(), list.end(), [&](const Element &c) { return IsMotion(c) && weights.count(Get(c, L"property")); }), list.end());
}

// Whether an additive track is one of `tracks`, or one the closing eyes have from the layer they are made of (FollowEyes).
bool IsOf(const std::set<std::wstring> &tracks, const std::wstring &id) {
    const std::wstring_view end = kFollows;
    return tracks.count(id) || (id.size() > end.size() && id.compare(id.size() - end.size(), end.size(), end) == 0 && tracks.count(id.substr(0, id.size() - end.size())));
}

// The scene as it is drawn with `muted` adding nothing, and where one of `solo` is, nothing else moving what that moves.
void Sound(Element *root, const std::set<std::wstring> &muted, const std::set<std::wstring> &solo) {
    const std::function<void(Element &)> walk = [&](Element &e) {
        std::set<std::wstring> alone;
        for (const Element &c : e.children)
            if (c.name == L"keys" && c.Find(L"id") && IsOf(solo, Get(c, L"id"))) alone.insert(Get(c, L"property"));
        Still(&e, [&](const Element &c) {
            const std::wstring id = Get(c, L"id");
            const bool adds = c.name == L"keys" && !id.empty();
            return adds && IsOf(solo, id) ? false : alone.count(Get(c, L"property")) > 0 || (adds && IsOf(muted, id));
        });
        for (Element &c : e.children) walk(c);
        // The sway of a layer's chains turns the bones that hang from them as well.
        if (!IsLayer(e)) return;
        const bool turns = std::any_of(e.children.begin(), e.children.end(), [&](const Element &b) {
            return b.name == L"bone" && std::any_of(b.children.begin(), b.children.end(), [&](const Element &c) {
                return c.name == L"keys" && Get(c, L"property") == L"rotation" && c.Find(L"id") && IsOf(solo, Get(c, L"id"));
            });
        });
        for (Element &b : e.children)
            if (turns && b.name == L"bone")
                b.children.erase(std::remove_if(b.children.begin(), b.children.end(), [](const Element &c) {
                    return c.name == L"sway" || (IsMotion(c) && Get(c, L"property").compare(0, 5, L"sway.") == 0);
                }), b.children.end());
    };
    walk(*root);
}

}  // namespace

scenedraft::StateRef Drawn(const MomentRef &m, const std::set<std::wstring> &solo) {
    const scenedraft::StateRef whole = project::SceneOf(m);
    if (!m || (m->muted.empty() && solo.empty())) return whole;
    sg::Document d;
    if (!sg::Parse(m->scene.document, sg::Mode::Package, &d, nullptr)) return whole;
    Sound(&d.xml, m->muted, solo);
    auto drawn = std::make_shared<scenedraft::State>(m->scene);
    drawn->document = xml::Write(d.xml);
    return sg::Parse(drawn->document, sg::Mode::Package, &d, nullptr) ? drawn : whole;
}

Result SetTrack(const Moment &m, const Track &t, const Values &values) {
    Scene s(m);
    if (!s.ok()) return s.Broken();
    Element *track = TrackIn(s.Mover(t.on, false), t);
    if (!track) return Refuse("project.refused.gone");
    for (const auto &[name, value] : values)
        if (name != L"weight" && name != L"smoothing") return Refuse("project.refused.value");
    Change(track, values);
    return s.Done();
}

Result RemoveTrack(const Moment &m, const Track &t) {
    Scene s(m);
    if (!s.ok()) return s.Broken();
    Element *holder = s.Mover(t.on, false), *track = TrackIn(holder, t);
    if (!track) return Refuse("project.refused.gone");
    Drop(holder, track);
    DropStillCamera(s);
    return s.Done();
}

Result AddClip(const Moment &m, const Values &values) {
    Scene s(m);
    if (!s.ok()) return s.Broken();
    if (Fixed(values, false)) return Refuse("project.refused.value");
    Element clip{L"clip", {{L"id", s.NewId(L"clip")}}, {}, 0};
    Change(&clip, values);
    if (!clip.Find(L"length") && !clip.Find(L"by")) Put(&clip, L"length", L"1");
    s.made.push_back(Get(clip, L"id"));
    s.Clips(true)->children.push_back(std::move(clip));
    return s.Done();
}

Result SetClip(const Moment &m, const std::wstring &id, const Values &values, bool fit) {
    Scene s(m);
    if (!s.ok()) return s.Broken();
    Element *clip = s.Clip(id);
    if (!clip) return Refuse("project.refused.gone");
    if (Fixed(values, false)) return Refuse("project.refused.value");
    const std::vector<Element *> tracks = TracksWhere(s, [&](const Element &e) { return Get(e, L"clip") == id; });
    std::vector<Span> was;
    for (const Element *t : tracks) was.push_back(SpanOf(s, *t));
    // Along an input it has no time of its own, and the other way round.
    const auto sets = [&](const wchar_t *name) { return std::any_of(values.begin(), values.end(), [&](const auto &v) { return v.first == name && v.second; }); };
    if (sets(L"by"))
        for (const wchar_t *name : {L"length", L"repeat", L"delay", L"gap", L"seed"}) Put(clip, name, std::nullopt);
    if (sets(L"length"))
        for (const wchar_t *name : {L"by", L"smoothing"}) Put(clip, name, std::nullopt);
    Change(clip, values);
    if (Result refused = Refit(s, tracks, was, fit); !refused.why.empty()) return refused;
    return s.Done();
}

Result RemoveClip(const Moment &m, const std::wstring &id, bool fit) {
    Scene s(m);
    if (!s.ok()) return s.Broken();
    if (!s.Clip(id)) return Refuse("project.refused.gone");
    const std::vector<Element *> tracks = TracksWhere(s, [&](const Element &e) { return Get(e, L"clip") == id; });
    std::vector<Span> was;
    for (Element *t : tracks) {
        was.push_back(SpanOf(s, *t));
        Put(t, L"clip", std::nullopt);
    }
    // Before the clip goes, while the tracks are where they were found.
    if (Result refused = Refit(s, tracks, was, fit); !refused.why.empty()) return refused;
    Element *clips = s.Clips(false);
    auto &list = clips->children;
    list.erase(std::remove_if(list.begin(), list.end(), [&](const Element &c) { return Get(c, L"id") == id; }), list.end());
    if (list.empty()) s.root.children.erase(s.root.children.begin() + (clips - s.root.children.data()));
    return s.Done();
}

Result SetLength(const Moment &m, double length, bool fit) {
    Scene s(m);
    if (!s.ok()) return s.Broken();
    if (!std::isfinite(length)) return Refuse("project.refused.value");
    // Those bone physics made are for this length, and are made anew for another (PhysicsKept): until then they are spread.
    std::set<std::wstring> made;
    std::vector<project::BonePhysics *> same;
    for (auto &[bone, strand] : s.physics) {
        made.insert(strand.tracks.begin(), strand.tracks.end());
        if (MadeNow(s, strand.tracks) == strand.made) same.push_back(&strand);
    }
    const auto follows = [](const Element &e) { return !e.Find(L"duration") && !e.Find(L"clip") && !e.Find(L"by"); };
    for (Element *t : TracksWhere(s, [&](const Element &e) { return follows(e) && made.count(Get(e, L"id")); }))
        if (!Spread(t, SpanOf(s, *t), {0, length, false})) t->children.resize(1);
    for (project::BonePhysics *strand : same) strand->made = MadeNow(s, strand->tracks);
    const std::vector<Element *> tracks = TracksWhere(s, [&](const Element &e) { return follows(e) && !made.count(Get(e, L"id")); });
    std::vector<Span> was;
    for (const Element *t : tracks) was.push_back(SpanOf(s, *t));
    Put(&s.root, L"length", Text(length));
    if (Result refused = Refit(s, tracks, was, fit); !refused.why.empty()) return refused;
    return s.Done();
}

Result SetStill(const Moment &m, double still) {
    Scene s(m);
    if (!s.ok()) return s.Broken();
    if (!std::isfinite(still) || still < 0 || still > 3600) return Refuse("project.refused.value");
    Put(&s.root, L"still", Text(still));
    return s.Done();
}

namespace {

// What a stretch with `handles` has gone of its `change` at the part `u` of its way (scenegraph::Key).
double HandlesAt(const std::array<double, 4> &h, double change, double u) {
    double s = u;
    for (int k = 0; k < 12; ++k) {
        const double r = 1 - s, x = 3 * r * r * s * h[0] + 3 * r * s * s * h[2] + s * s * s - u;
        const double d = 3 * r * r * h[0] + 6 * r * s * (h[2] - h[0]) + 3 * s * s * (1 - h[2]);
        if (std::abs(x) < 1e-10) break;
        s = std::clamp(s - x / std::max(d, 1e-3), 0.0, 1.0);
    }
    const double r = 1 - s;
    return 3 * r * r * s * h[1] + 3 * r * s * s * (change + h[3]) + s * s * s * change;
}

// A track's curve through what moved a property, over a run of `length` seconds that comes round: as few keys as keep it
// within `within` of `value` at each of the moments a run is looked at, with handles that give the curve the slope
// `value` has at each key, so that it goes on through every key, and through the end into the start, as that does. The
// first key is at the start and the last at the end. `step` is how far to each side the slope is taken.
struct Curve {
    std::vector<double> at, value, slope;
    std::vector<std::array<double, 4>> handles;  // of each key but the last
};
class Fitting {
public:
    Fitting(std::function<double(double)> value, double length, double step) : f_(std::move(value)), length_(length), step_(step) {
        n_ = std::clamp<size_t>((size_t)std::ceil(length * 60), 48, 7200);
        for (size_t i = 0; i <= n_; ++i) {
            // Where a key can be written: scenedrag::Text has four places.
            at_.push_back(i == n_ ? length : std::round(length * i / n_ * 1e4) / 1e4);
            value_.push_back(std::round(f_(at_.back()) * 1e4) / 1e4);
            slope_.push_back((f_(at_.back() + step) - f_(at_.back() - step)) / (2 * step));
        }
        value_[n_] = value_[0], slope_[n_] = slope_[0];
    }
    // The same of one known at evenly spaced moments of the run, the last one step before its end, with the slope there.
    // Between two keys its curve is the cubic those slopes make, with nothing about it to look for: quick enough to be
    // made anew while a slider is dragged, for a third more keys.
    Fitting(const std::vector<double> &value, const std::vector<double> &slope, double length) : length_(length), step_(0), cubic_(true), n_(value.size()) {
        for (size_t i = 0; i <= n_; ++i) {
            const size_t of = i == n_ ? 0 : i;
            const double at = length * i / n_;
            at_.push_back(i == n_ ? length : std::round(at * 1e4) / 1e4);
            value_.push_back(std::round((value[of] + (i == n_ ? 0 : slope[of] * (at_.back() - at))) * 1e4) / 1e4);
            slope_.push_back(slope[of]);
        }
    }
    double Size() const {
        const auto [low, high] = std::minmax_element(value_.begin(), value_.end());
        return *high - *low;
    }
    // Empty when it would take more than `most` keys.
    std::optional<Curve> Within(double within, size_t most) const {
        const auto keys = Greedy(within, most);
        if (!keys) return std::nullopt;
        // Reaching as far as they can, the last stretch is left with whatever remains: as many keys, the error spread
        // evenly over all of them, are closer.
        std::vector<size_t> best = *keys;
        double low = 0, high = within;
        for (int i = 0; i < 8; ++i) {
            const double middle = (low + high) / 2;
            if (const auto closer = Greedy(middle, keys->size())) best = *closer, high = middle;
            else low = middle;
        }
        Curve c;
        for (size_t i = 0; i < best.size(); ++i) {
            c.at.push_back(at_[best[i]]);
            c.value.push_back(value_[best[i]]);
            c.slope.push_back(slope_[best[i]]);
            if (i + 1 < best.size()) c.handles.push_back(Best(best[i], best[i + 1]).first);
        }
        return c;
    }

private:
    std::optional<std::vector<size_t>> Greedy(double within, size_t most) const {
        std::vector<size_t> keys{0};
        while (keys.back() < n_) {
            if (keys.size() >= most) return std::nullopt;
            const size_t a = keys.back();
            // The farthest it reaches: twice as far while that will do, then between.
            size_t good = a + 1, reach = 2;
            while (a + reach < n_ && Best(a, a + reach).second <= within) good = a + reach, reach *= 2;
            size_t bad = std::min(a + reach, n_);
            if (bad == n_ && Best(a, n_).second <= within) good = n_, bad = n_ + 1;
            while (bad - good > 1) {
                const size_t middle = (good + bad) / 2;
                (Best(a, middle).second <= within ? good : bad) = middle;
            }
            keys.push_back(good);
        }
        return keys;
    }
    // The handles between two of the moments and how far the curve is out at most: each along the slope at its key, and
    // how long they are by least squares.
    std::pair<std::array<double, 4>, double> Best(size_t a, size_t b) const {
        const double dt = at_[b] - at_[a], change = value_[b] - value_[a];
        const size_t points = std::min<size_t>(b - a - 1, 24);
        const auto handles = [&](double x1, double x2) { return std::array<double, 4>{x1, slope_[a] * dt * x1, x2, slope_[b] * dt * (x2 - 1)}; };
        if (cubic_) {
            const double in = slope_[a] * dt, out = slope_[b] * dt;
            double worst = 0;
            for (size_t i = 0; i < points; ++i) {
                const size_t at = a + (b - a) * (i + 1) / (points + 1);
                const double u = (at_[at] - at_[a]) / dt, r = 1 - u;
                worst = std::max(worst, std::abs(r * r * u * in - r * u * u * out + u * u * (3 - 2 * u) * change - (value_[at] - value_[a])));
            }
            return {handles(1.0 / 3, 2.0 / 3), worst};
        }
        std::array<double, 24> off{}, along{}, across{};
        // How far out at each of the points, the two lengths being these.
        const auto measure = [&](double x1, double x2, std::array<double, 24> *out) {
            const std::array<double, 4> h = handles(x1, x2);
            double worst = 0;
            for (size_t i = 0; i < points; ++i) {
                const size_t at = a + (b - a) * (i + 1) / (points + 1);
                const double y = HandlesAt(h, change, (at_[at] - at_[a]) / dt);
                (*out)[i] = y - (value_[at] - value_[a]);
                worst = std::max(worst, std::abs((*out)[i]));
            }
            return worst;
        };
        double x1 = 1.0 / 3, x2 = 2.0 / 3, best = measure(x1, x2, &off), bx1 = x1, bx2 = x2;
        for (int round = 0; round < 6 && points > 1; ++round) {
            constexpr double kStep = 1e-4;
            measure(x1 + kStep, x2, &along), measure(x1, x2 + kStep, &across);
            double aa = 1e-12, ab = 0, bb = 1e-12, ra = 0, rb = 0;
            for (size_t i = 0; i < points; ++i) {
                const double p = (along[i] - off[i]) / kStep, q = (across[i] - off[i]) / kStep;
                aa += p * p, ab += p * q, bb += q * q, ra += p * off[i], rb += q * off[i];
            }
            const double det = aa * bb - ab * ab;
            if (!(det > 1e-18 * aa * bb)) break;
            x1 = std::clamp(x1 - (ra * bb - rb * ab) / det, 0.05, 0.95);
            x2 = std::clamp(x2 - (rb * aa - ra * ab) / det, 0.05, 0.95);
            const double worst = measure(x1, x2, &off);
            if (worst < best) best = worst, bx1 = x1, bx2 = x2;
            else if (worst > best * 0.999) break;
        }
        return {handles(bx1, bx2), best};
    }

    std::function<double(double)> f_;
    double length_, step_;
    bool cubic_ = false;
    size_t n_ = 0;
    std::vector<double> at_, value_, slope_;
};

// The track of a curve: its keys' values `rest` higher.
Element KeysOf(const std::wstring &property, const Curve &curve, double rest, const Bounds &bounds) {
    Element keys{L"keys", {{L"property", property}}, {}, 0};
    for (size_t i = 0; i < curve.at.size(); ++i) {
        Element key{L"key", {{L"at", Text(curve.at[i])}, {L"value", Text(std::clamp(rest + curve.value[i], bounds.low, bounds.high))}}, {}, 0};
        const bool last = i + 1 == curve.at.size();
        // Where the curve goes on from the last key nothing is drawn; it says what it would be, as the first does.
        SetEase(&key, L"bezier", L"", HandlesText(curve.handles[last ? 0 : i]));
        if (last) SetEase(&key, L"auto", L"");
        keys.children.push_back(std::move(key));
    }
    return keys;
}

// The clip for tracks made of what came round every `length` seconds: one called `name` that does, or a new one.
std::wstring RoundClip(Scene &s, double length, const std::wstring &name) {
    if (Element *clips = s.Clips(false))
        for (const Element &c : clips->children) {
            double v = 0;
            const bool plain = std::none_of(c.attributes.begin(), c.attributes.end(), [](const auto &a) { return a.first != L"id" && a.first != L"length"; });
            if (plain && Number(Get(c, L"length"), &v) && Text(v) == Text(length) && s.NameOf(Get(c, L"id")) == name) return Get(c, L"id");
        }
    const std::wstring id = s.NewId(L"clip");
    s.Clips(true)->children.push_back({L"clip", {{L"id", id}, {L"length", Text(length)}}, {}, 0});
    s.Name(id, name);
    return id;
}

// The node of a layer, and what moves it, one of its bones or the camera, as the reader has it.
const sg::Node *NodeOf(const std::vector<sg::Node> &nodes, const std::wstring &id) {
    for (const sg::Node &n : nodes)
        if (n.id == id) return &n;
        else if (const sg::Node *c = NodeOf(n.children, id)) return c;
    return nullptr;
}

// How far from each bone, in points of the scene, the farthest of what goes with it is, when a unit of the rig is `across`
// and `down` points.
std::vector<double> ReachOf(const rig::Rig &rig, double across, double down) {
    std::vector<double> reach(rig.bones.size(), 1);
    for (size_t v = 0; v < rig.mesh.vertices.size() && v < rig.bindings.size(); ++v)
        for (size_t k = 0; k < rig.bindings[v].bone.size(); ++k) {
            if (rig.bindings[v].weight[k] < 8) continue;
            for (int b = rig.bindings[v].bone[k]; b >= 0 && b < (int)rig.bones.size(); b = rig.bones[b].parent)
                reach[b] = std::max(reach[b], std::hypot((rig.mesh.vertices[v].x - rig.bones[b].headX) * across, (rig.mesh.vertices[v].y - rig.bones[b].headY) * down));
        }
    return reach;
}

// The sway of the chain that begins at a bone made keys of the rotation of every bone it turns.
Result BakeSway(const Moment &m, const std::wstring &on, const Baking &how, const scenedrag::Canvas &canvas) {
    Scene s(m);
    sg::Document d;
    if (!s.ok() || !sg::Parse(m.scene.document, sg::Mode::Package, &d, nullptr)) return s.Broken();
    const size_t slash = on.find(L'/');
    const std::wstring layer = on.substr(0, slash), first = slash == std::wstring::npos ? L"" : on.substr(slash + 1);
    Element *bone = s.Bone(on, false);
    const sg::Node *node = NodeOf(d.nodes, layer);
    const std::wstring *asset = node ? node->Find(L"rig") : nullptr;
    const std::shared_ptr<const rig::Rig> rig = asset && canvas.rig ? canvas.rig(*asset) : nullptr;
    if (!bone || !rig) return Refuse("project.refused.bake");
    const auto root = std::find_if(rig->bones.begin(), rig->bones.end(), [&](const rig::BoundBone &b) { return b.id == first; });
    const auto sway = std::find_if(bone->children.begin(), bone->children.end(), [](const Element &c) { return c.name == L"sway"; });
    // One whose own numbers move, or are whoever uses the theme's to set, is another at every moment.
    if (root == rig->bones.end() || sway == bone->children.end() ||
        std::any_of(sway->attributes.begin(), sway->attributes.end(), [](const auto &a) { return !SettingNamed(a.second).empty(); }) ||
        std::any_of(bone->children.begin(), bone->children.end(), [](const Element &c) { return IsMotion(c) && Get(c, L"property").compare(0, 5, L"sway.") == 0; }))
        return Refuse("project.refused.bake");
    const sg::Frame all = sg::EvaluateAll(d, {}, {});
    const sg::Placed *placed = PlacedOf(all.nodes, layer);
    const auto held = placed ? std::find_if(placed->bones.begin(), placed->bones.end(), [&](const sg::PlacedBone &b) { return b.bone->id == first; }) : std::vector<sg::PlacedBone>::const_iterator{};
    if (!placed || held == placed->bones.end() || !held->sways) return Refuse("project.refused.bake");
    rig::Sway moves = held->sway;
    if (!how.clip) moves.period = d.length / std::max(1.0, std::round(d.length / moves.period));
    const double length = how.clip ? std::round(moves.period * 1e4) / 1e4 : d.length;
    const int at = (int)(root - rig->bones.begin());
    const auto turned = [&](double t) {
        std::vector<rig::BonePose> pose(rig->bones.size());
        rig::AddSway(rig->bones, at, moves, t, &pose);
        return pose;
    };

    // The bones it turns, and how far from each what goes with it reaches.
    const sg::Frame still = sg::AtRest(d);
    const sg::Size box = [&] {
        for (const sg::Place &p : sg::Places(still, canvas.own, sg::StageOn(d, d.width, d.height, {})))
            if (p.placed->node->id == layer) return sg::Size{std::hypot(p.map.a, p.map.b) * p.box.w, std::hypot(p.map.c, p.map.d) * p.box.h};
        return sg::Size{(double)d.width, (double)d.height};
    }();
    std::vector<int> turns;
    std::vector<bool> under(rig->bones.size());
    for (int b = at; b < (int)rig->bones.size(); ++b)
        if (b == at || (rig->bones[b].parent >= 0 && under[rig->bones[b].parent])) under[b] = true, turns.push_back(b);
    const std::vector<double> reach = ReachOf(*rig, box.w / std::max(1, rig->mesh.width), box.h / std::max(1, rig->mesh.height));

    std::vector<Fitting> fits;
    for (const int b : turns) fits.emplace_back([&, b](double t) { return turned(t)[b].rotation; }, length, 1e-4);
    // As near as the mesh stays with its bones where they are, tried on the mesh itself: every vertex, all through the run.
    std::vector<Curve> curves;
    const auto out = [&] {
        double most = 0;
        std::vector<rig::Place> was(rig->mesh.vertices.size()), now(was.size());
        const size_t moments = std::clamp<size_t>((size_t)(length * 24), 96, 960);
        for (size_t i = 0; i < moments; ++i) {
            const double t = length * (i + 0.5) / moments;
            std::vector<rig::BonePose> pose = turned(t);
            rig::Deform(*rig, rig::Solve(*rig, pose), was.data());
            for (size_t n = 0; n < turns.size(); ++n) {
                const Curve &c = curves[n];
                const size_t k = std::min<size_t>(std::upper_bound(c.at.begin(), c.at.end(), t) - c.at.begin(), c.at.size() - 1) - 1;
                pose[turns[n]].rotation = c.value[k] + HandlesAt(c.handles[k], c.value[k + 1] - c.value[k], (t - c.at[k]) / (c.at[k + 1] - c.at[k]));
            }
            rig::Deform(*rig, rig::Solve(*rig, pose), now.data());
            for (size_t v = 0; v < was.size(); ++v) most = std::max(most, std::hypot((double)(now[v].x - was[v].x) * box.w, (double)(now[v].y - was[v].y) * box.h));
        }
        return most;
    };
    double part = 1, off = 0;
    for (int round = 0; round < 6; ++round) {
        curves.clear();
        for (size_t n = 0; n < turns.size(); ++n) {
            const auto curve = fits[n].Within(std::max(1e-4, part * kBakedWithin / reach[turns[n]] * 180 / 3.14159265358979323846), sg::kMaxKeys);
            if (!curve) return Refuse("project.refused.keys", sg::kMaxKeys);
            curves.push_back(*curve);
        }
        off = out();
        if (off <= kBakedWithin) break;
        part *= std::clamp(0.9 * kBakedWithin / off, 0.2, 0.9);
    }

    bone->children.erase(bone->children.begin() + (sway - bone->children.begin()));
    const std::wstring clip = how.clip ? RoundClip(s, length, how.name) : L"";
    const bool adds = how.add.value_or(true);
    size_t keys = 0;
    for (size_t n = 0; n < turns.size(); ++n) {
        Element *holder = s.Bone(layer + L"/" + rig->bones[turns[n]].id, true);
        double rest = 0;
        if (!adds) {
            for (const Element &c : holder->children)
                if ((c.name == L"keys" && !Additive(c) && Get(c, L"property") == L"rotation") || (c.name == L"drive" && Get(c, L"property") == L"rotation")) return Refuse("project.refused.moved");
            const std::wstring written = Get(*holder, L"rotation");
            Number(!written.empty() && written[0] == L'$' ? sg::ValueOf(d, {}, written.substr(1)) : written, &rest);
        }
        const Track track{layer + L"/" + rig->bones[turns[n]].id, L"rotation", adds ? s.NewId(L"track") : L""};
        Element made = KeysOf(L"rotation", curves[n], rest, BoundsOf(s, track));
        if (adds) {
            Put(&made, L"add", L"true");
            Put(&made, L"id", track.add);
            s.Name(track.add, how.name);
            s.made.push_back(track.add);
        }
        if (!clip.empty()) Put(&made, L"clip", clip);
        keys += made.children.size();
        holder = s.Bone(track.on, true);
        holder->children.push_back(std::move(made));
    }
    ALOG(L"project: the sway of %s is %zu keys on %zu bones, at most %.3f points out", on.c_str(), keys, turns.size(), off);
    return s.Done();
}

}  // namespace

Result Bake(const Moment &m, const std::wstring &on, const std::wstring &property, const Baking &how, const scenedrag::Canvas &canvas) {
    if (property == L"sway") return BakeSway(m, on, how, canvas);
    Scene s(m);
    sg::Document d;
    if (!s.ok() || !sg::Parse(m.scene.document, sg::Mode::Package, &d, nullptr)) return s.Broken();
    Element *holder = s.Mover(on, false);
    if (!holder) return Refuse("project.refused.gone");
    std::vector<size_t> waves;
    std::optional<size_t> drive;
    bool sets = false;
    for (size_t i = 0; i < holder->children.size(); ++i) {
        const Element &c = holder->children[i];
        if (!IsMotion(c) || Get(c, L"property") != property) continue;
        if (c.name == L"wave" || c.name == L"wander") waves.push_back(i);
        else if (c.name == L"drive") drive = i;
        else if (!Additive(c)) sets = true;
    }
    if (waves.empty() && !drive) return Refuse("project.refused.bake");
    // What whoever uses the theme sets would be set no more.
    for (const size_t i : waves)
        for (const auto &[name, value] : holder->children[i].attributes)
            if (!SettingNamed(value).empty()) return Refuse("project.refused.bake");

    // A drive: the same line, as keys along its input.
    if (drive && waves.empty()) {
        const std::vector<sg::Motion> *motions = &d.camera;
        if (!on.empty()) {
            const sg::Node *n = NodeOf(d.nodes, on.substr(0, on.find(L'/')));
            if (!n) return s.Broken();
            motions = &n->motions;
            if (const size_t slash = on.find(L'/'); slash != std::wstring::npos)
                for (const sg::Bone &b : n->bones)
                    if (b.id == on.substr(slash + 1)) motions = &b.motions;
        }
        const auto read = std::find_if(motions->begin(), motions->end(), [&](const sg::Motion &x) { return x.kind == sg::MotionKind::Drive && x.property == property; });
        if (read == motions->end()) return s.Broken();
        double a = read->inLow, b = read->inHigh;
        std::wstring va = read->from, vb = read->to;
        if (a > b) {
            std::swap(a, b);
            std::swap(va, vb);
        }
        Element keys{L"keys", {{L"property", property}, {L"by", read->by}}, {}, 0};
        if (const std::wstring *smoothing = holder->children[*drive].Find(L"smoothing")) Put(&keys, L"smoothing", *smoothing);
        keys.children = {{L"key", {{L"at", Text(a)}, {L"value", va}}, {}, 0}, {L"key", {{L"at", Text(b)}, {L"value", vb}}, {}, 0}};
        // In its place, so that what comes after it keeps the chance it is moved by (scenegraph.cpp Apply).
        holder->children[*drive] = std::move(keys);
        return s.Done();
    }

    sets = sets || drive;
    if (sets && how.add && !*how.add) return Refuse("project.refused.moved");
    const bool adds = how.add.value_or(sets);
    const auto number = [](const std::wstring &text) {
        double v = 0;
        Number(text, &v);
        return v;
    };
    // In a clip of their own they come round as they did; one by chance never does, nor waves that differ.
    const double period = std::max(0.05, number(Get(holder->children[waves.front()], L"period")));
    const bool round = how.clip && std::all_of(waves.begin(), waves.end(), [&](size_t i) {
        return holder->children[i].name == L"wave" && std::max(0.05, number(Get(holder->children[i], L"period"))) == period;
    });
    const double length = round ? period : d.length;
    double fade = 0;
    // The scene twice, each drawing everything whatever its condition says: once with the waves and wanders, each
    // wave made to come round a whole number of times in what the keys follow, once with them still in their places.
    Scene with(m), still(m);
    for (Scene *copy : {&with, &still})
        for (Element &c : copy->root.children)
            if (c.name != L"settings")
                Each(c, [](Element &e) {
                    Put(&e, L"hidden", std::nullopt);
                    Put(&e, L"when", std::nullopt);
                });
    Element *moving = with.Mover(on, false), *resting = still.Mover(on, false);
    for (const size_t i : waves) {
        Element &w = moving->children[i];
        const double its = std::max(0.05, number(Get(w, L"period")));
        if (w.name == L"wave") Put(&w, L"period", Text(length / std::max(1.0, std::round(length / its))));
        else fade = std::max(fade, std::min(length / 3, its));
        Put(&resting->children[i], L"amplitude", L"0");
    }
    sg::Document a, b;
    if (!sg::Parse(xml::Write(with.root), sg::Mode::Package, &a, nullptr) || !sg::Parse(xml::Write(still.root), sg::Mode::Package, &b, nullptr)) return s.Broken();
    const size_t width = WidthOf(*holder, property);
    const auto at = [&](const sg::Document &scene, double t) {
        sg::Inputs in;
        in.time = t;
        return Probe(sg::EvaluateAll(scene, {}, in), on, property, width);
    };
    // Where nothing sets the property and they do not add, the keys do: what it is written as, and what the waves add.
    const std::vector<double> rest = adds ? std::vector<double>(width, 0) : Probe(sg::AtRest(b), on, property, width);
    if (rest.size() != width || at(a, 0).size() != width || at(b, 0).size() != width) return Refuse("project.refused.bake");
    const auto added = [&](double t) {
        const std::vector<double> x = at(a, t), y = at(b, t);
        return x.empty() || y.empty() ? 0 : x[0] - y[0];  // they move the first of its numbers
    };
    const auto value = [&](double t) {
        if (fade <= 0) return added(t);
        // A wander fades at the end into how it began, so that it comes round smoothly.
        t -= std::floor(t / length) * length;
        const double v = added(t), u = std::max(0.0, (t - (length - fade)) / fade), w = u * u * (3 - 2 * u);
        return u > 0 ? v + w * (added(t - length) - v) : v;
    };
    const Track track{on, property, adds ? s.NewId(L"track") : L""};
    // The evaluator's numbers are singles: their slope is taken over a time in which they are told apart.
    const Fitting fit(value, length, 1.0 / 240);
    const auto curve = fit.Within(std::max(1e-4, fit.Size() * kBakedPart), sg::kMaxKeys);
    if (!curve) return Refuse("project.refused.keys", sg::kMaxKeys);
    const Bounds bounds = BoundsOf(s, track);
    Element keys = KeysOf(property, *curve, rest[0], bounds);
    if (width > 1) {
        // Handles are for one number.
        for (Element &k : keys.children) {
            std::vector<double> v = rest;
            v[0] = number(Get(k, L"value"));
            Put(&k, L"value", Numbers(v));
            SetEase(&k, L"auto", L"");
        }
    }
    if (adds) {
        Put(&keys, L"add", L"true");
        Put(&keys, L"id", track.add);
        s.Name(track.add, how.name);
        s.made.push_back(track.add);
    }
    // In the first one's place, so that what comes after the waves keeps the chance it is moved by.
    auto &list = holder->children;
    list[waves.front()] = std::move(keys);
    for (size_t i = waves.size(); i-- > 1;) list.erase(list.begin() + waves[i]);
    if (round) {
        const std::wstring clip = RoundClip(s, length, how.name);
        // Found again: the clips may have moved the layers along.
        Put(TrackIn(s.Mover(on, false), track), L"clip", clip);
    }
    return s.Done();
}

// --- bone physics ---

namespace {

// How many points of the stage stand for a metre, as parts of its shorter side: what says how slowly a strand of some
// length swings.
constexpr double kMetre = 0.35;
// How far the tracks made may be from what was worked out, in points of the scene where the farthest of what goes with
// the bone is. Twice as far, and so on to the last, where they would be too many keys otherwise.
constexpr double kPhysicsWithin[] = {0.5, 1, 2, 4, 8};
constexpr double kDegree = 3.14159265358979323846 / 180;

// The bones of the chain that begins at a bone, from it on: "hair-1", "hair-2" ..., each hung from the one before it.
std::vector<int> ChainFrom(const rig::Rig &rig, const std::wstring &first) {
    const auto find = [&](const std::wstring &id) {
        const auto at = std::find_if(rig.bones.begin(), rig.bones.end(), [&](const rig::BoundBone &b) { return b.id == id; });
        return at == rig.bones.end() ? -1 : (int)(at - rig.bones.begin());
    };
    std::vector<int> chain;
    if (const int root = find(first); root >= 0) chain.push_back(root);
    const size_t dash = first.rfind(L'-');
    long long n = 0;
    if (chain.empty() || dash == std::wstring::npos || !ParseInt(std::wstring_view(first).substr(dash + 1), &n)) return chain;
    for (int next; chain.size() < strand::kMostParts && (next = find(first.substr(0, dash + 1) + std::to_wstring(++n))) >= 0 && rig.bones[next].parent == chain.back();) chain.push_back(next);
    return chain;
}

// A chain with physics and all of the scene that has a part in how it is carried: its layer with the bones it hangs from
// and what moves them, the groups that is in, and whatever any of them is attached to, with the same of those. The chain's
// own bones have only their keys there: its sway and its waves are what the author has it do in the wind, and stay as they
// are over what is worked out here. Nothing has the camera, which moves the view and not what is seen, what is muted, or
// what is moved by chance, which no moment of the timeline has a place for.
struct Carry {
    std::wstring layer;
    std::shared_ptr<const rig::Rig> rig;
    std::vector<int> chain;
    std::string scene;
    std::vector<std::pair<std::wstring, std::wstring>> loose, left;  // project::BonePhysics
    std::wstring from;
};
// How long the main timeline is.
double LengthOf(Scene &s) {
    double length = 0;
    return Number(Get(s.root, L"length"), &length) ? length : sg::kDefaultLength;
}
// Whether what takes `period` seconds comes round with a timeline of `length`: its end is then as its start.
bool ComesRound(double period, double length) {
    const double times = period > 0 ? length / period : 0;
    return times > 0.999 && std::abs(times - std::round(times)) < 1e-3;
}

std::optional<Carry> CarriedBy(Scene &s, const std::wstring &on, const project::BonePhysics &physics, const scenedrag::Canvas &canvas) {
    Carry c;
    const size_t slash = on.find(L'/');
    c.layer = on.substr(0, slash);
    const auto rigOf = [&](const Element &layer) -> std::shared_ptr<const rig::Rig> {
        const std::wstring asset = Get(layer, L"rig");
        if (asset.empty() || !canvas.rig) return nullptr;
        return canvas.rig(asset);
    };
    const Scene::At at = slash == std::wstring::npos ? Scene::At{} : s.Layer(c.layer);
    if (at) c.rig = rigOf(*at);
    if (c.rig) c.chain = ChainFrom(*c.rig, on.substr(slash + 1));
    if (c.chain.empty()) return std::nullopt;
    const double length = LengthOf(s);

    // The layers that have a part, and the bones of each that do: all of them where something lies on its mesh.
    struct Part {
        std::set<std::wstring> bones;
        bool mesh = false;
    };
    std::map<std::wstring, std::pair<const Element *, std::wstring>> all;  // and the group each is in
    const std::function<void(const Element &, const std::wstring &)> walk = [&](const Element &in, const std::wstring &parent) {
        for (const Element &e : in.children)
            if (IsLayer(e)) {
                all[Get(e, L"id")] = {&e, parent};
                walk(e, Get(e, L"id"));
            }
    };
    walk(s.root, L"");
    std::map<std::wstring, Part> parts;
    const auto over = [](const rig::Rig &rig, int bone, std::set<std::wstring> *to) {
        for (; bone >= 0; bone = rig.bones[bone].parent) to->insert(rig.bones[bone].id);
    };
    over(*c.rig, c.rig->bones[c.chain.front()].parent, &parts[c.layer].bones);
    for (std::vector<std::wstring> next{c.layer}; !next.empty();) {
        const auto held = all.find(next.back());
        next.pop_back();
        if (held == all.end()) continue;
        const auto &[e, group] = held->second;
        if (!group.empty() && parts.try_emplace(group).second) next.push_back(group);
        const std::wstring host = HostOf(*e), to = Get(*e, L"attach");
        const auto carrier = all.find(host);
        if (host.empty() || carrier == all.end()) continue;
        const auto [part, fresh] = parts.try_emplace(host);
        const std::shared_ptr<const rig::Rig> rig = rigOf(*carrier->second.first);
        if (to.size() == host.size()) part->second.mesh = true;
        else if (rig)
            for (size_t b = 0; b < rig->bones.size(); ++b)
                if (rig->bones[b].id == to.substr(host.size() + 1)) over(*rig, (int)b, &part->second.bones);
        if (fresh) next.push_back(host);
    }

    // That much of the scene. What is in a group that is as large as what it holds is there as it is written.
    std::set<std::wstring> own;
    for (const int b : c.chain) own.insert(c.rig->bones[b].id);
    const std::set<std::wstring> made(physics.tracks.begin(), physics.tracks.end());
    const auto isOf = [](const std::set<std::wstring> &tracks, const std::wstring &property) {
        const size_t dot = property.rfind(L'.');
        return dot != std::wstring::npos && property.substr(dot) == kWeight && tracks.count(property.substr(0, dot)) > 0;
    };
    const auto moves = [&](const Element &from, Element *to, const std::function<bool(const std::wstring &)> &takes) {
        std::set<std::wstring> tracks;
        for (const Element &m : from.children)
            if (IsMotion(m) && takes(Get(m, L"property")) && !made.count(Get(m, L"id"))) {
                to->children.push_back(m);
                tracks.insert(Get(m, L"id"));
            }
        for (const Element &m : from.children)
            if (IsMotion(m) && isOf(tracks, Get(m, L"property"))) to->children.push_back(m);
    };
    static const std::set<std::wstring> kPlaced{L"id",  L"source", L"x",     L"y",       L"width",   L"height", L"anchor", L"space", L"full",
                                                L"fit", L"pivot",  L"scale", L"scale-x", L"scale-y", L"depth",  L"attach", L"rig",   L"rotation"};
    static const std::set<std::wstring> kMoved{L"x", L"y", L"width", L"height", L"rotation", L"scale", L"scale-x", L"scale-y"};
    std::set<std::wstring> assets;
    const std::function<void(const Element &, Element *, bool)> build = [&](const Element &in, Element *out, bool whole) {
        for (const Element &e : in.children) {
            if (!IsLayer(e)) continue;
            const std::wstring id = Get(e, L"id");
            const auto part = parts.find(id);
            const bool has = part != parts.end();
            if (!has && (!whole || e.Find(L"attach"))) continue;
            Element to{e.name, {}, {}, 0};
            for (const auto &a : e.attributes)
                if (kPlaced.count(a.first) && !(a.first == L"source" && e.name == L"particles") && (has || a.first != L"rig")) to.attributes.push_back(a);
            for (const std::wstring &asset : Named(to)) assets.insert(asset);
            if (has) {
                moves(e, &to, [](const std::wstring &p) { return kMoved.count(p) > 0; });
                for (const Element &b : e.children) {
                    const std::wstring bone = Get(b, L"id");
                    const bool its = b.name == L"bone" && id == c.layer && own.count(bone) > 0;
                    // One with nothing to say is as good as not there.
                    if (b.attributes.size() < 2 && b.children.empty()) continue;
                    if (!(b.name == L"bone" && (its || part->second.mesh || part->second.bones.count(bone))) && !(b.name == L"shape" && part->second.mesh)) continue;
                    if (!its) {
                        to.children.push_back(b);
                        continue;
                    }
                    Element kept{b.name, b.attributes, {}, 0};
                    const bool root = bone == c.rig->bones[c.chain.front()].id;
                    moves(b, &kept, [&](const std::wstring &p) { return p == L"rotation" || (root && (p == L"x" || p == L"y")); });
                    kept.children.erase(std::remove_if(kept.children.begin(), kept.children.end(), [](const Element &m) {
                        return (m.name == L"wave" || m.name == L"wander") && Get(m, L"property") == L"rotation";
                    }), kept.children.end());
                    if (kept.attributes.size() > 1 || !kept.children.empty()) to.children.push_back(std::move(kept));
                }
            }
            if (e.name == L"group") build(e, &to, !has || !e.Find(L"width") || !e.Find(L"height"));
            out->children.push_back(std::move(to));
        }
    };
    Element scene{L"scene", {}, {}, 0};
    for (const wchar_t *name : {L"format", L"name", L"width", L"height", L"length"})
        if (const std::wstring *v = s.root.Find(name)) Put(&scene, name, *v);
    build(s.root, &scene, false);
    Sound(&scene, s.muted, {});

    // What of it does not come round, or has no place in time at all.
    const auto clip = [&](const Element &m) -> const Element * {
        const std::wstring *id = m.Find(L"clip");
        return id ? s.Clip(*id) : nullptr;
    };
    const auto number = [](const std::wstring &text) {
        double v = 0;
        return Number(text, &v) ? v : 0;
    };
    const auto chance = [&](const Element &m) {
        const Element *time = m.name == L"keys" ? (clip(m) ? clip(m) : &m) : nullptr;
        return time && !time->Find(L"by") && (time->Find(L"gap") || Get(*time, L"repeat") == L"once");
    };
    std::set<std::wstring> clips;
    const auto look = [&](Element *holder, const std::wstring &id) {
        const auto say = [&](std::vector<std::pair<std::wstring, std::wstring>> *to, const std::wstring &property) {
            const std::pair<std::wstring, std::wstring> of{id, property};
            if (std::find(to->begin(), to->end(), of) == to->end()) to->push_back(of);
        };
        for (const Element &m : holder->children) {
            if (m.name == L"sway" && !ComesRound(std::max(0.1, number(m.Find(L"period") ? Get(m, L"period") : L"6")), length)) say(&c.loose, L"sway");
            if (!IsMotion(m)) continue;
            const std::wstring property = Get(m, L"property");
            const Element &time = clip(m) ? *clip(m) : m;
            const wchar_t *runs = time.name == L"clip" ? L"length" : L"duration";
            if (m.name == L"drive" || time.Find(L"by") || chance(m)) say(&c.left, property);
            else if (m.name == L"wander" || (m.name == L"wave" && !ComesRound(std::max(0.05, number(Get(m, L"period"))), length))) say(&c.loose, property);
            else if (m.name == L"keys" && time.Find(runs)) {
                const double run = number(Get(time, runs)) * (Get(time, L"repeat") == L"bounce" ? 2 : 1);
                if (time.Find(L"delay") || !ComesRound(run, length)) say(&c.loose, property);
            }
        }
        Still(holder, chance);
        for (const Element &m : holder->children)
            if (m.Find(L"clip")) clips.insert(Get(m, L"clip"));
    };
    const std::function<void(Element *)> lookAt = [&](Element *in) {
        for (Element &e : in->children) {
            if (!IsLayer(e)) continue;
            look(&e, Get(e, L"id"));
            for (Element &b : e.children)
                if (b.name == L"bone" || b.name == L"shape") look(&b, Get(e, L"id") + L"/" + (b.name == L"shape" ? std::wstring(Scene::kShape) : L"") + Get(b, L"id"));
            lookAt(&e);
        }
    };
    lookAt(&scene);

    // And what that names.
    bool settings = false;
    Each(scene, [&](const Element &e) {
        for (const auto &[name, value] : e.attributes) settings = settings || !SettingNamed(value).empty();
    });
    std::vector<Element> named;
    std::string words;
    for (const Element &e : s.root.children) {
        if (e.name == L"settings" && settings) named.push_back(e);
        if (e.name != L"assets" && e.name != L"clips") continue;
        Element some{e.name, {}, {}, 0};
        for (const Element &a : e.children)
            if ((e.name == L"assets" ? assets : clips).count(Get(a, L"id"))) some.children.push_back(a);
        if (e.name == L"assets")
            for (const Element &a : some.children)
                if (a.name != L"rig") words += ToUtf8(s.PixelsOf(Get(a, L"id"))) + " ";
        if (!some.children.empty()) named.push_back(std::move(some));
    }
    scene.children.insert(scene.children.begin(), named.begin(), named.end());
    c.scene = xml::Write(scene);

    // Of a rig only where its bones are counts here, and not its mesh: that is made anew for a picture that has changed.
    for (const auto &[id, part] : parts) {
        const auto layer = all.find(id);
        const std::shared_ptr<const rig::Rig> rig = layer == all.end() ? nullptr : rigOf(*layer->second.first);
        if (!rig) continue;
        words += ToUtf8(id) + " " + std::to_string(rig->mesh.width) + " " + std::to_string(rig->mesh.height);
        for (const rig::BoundBone &b : rig->bones)
            if (part.mesh || part.bones.count(b.id) || (id == c.layer && own.count(b.id)))
                for (const int v : {(int)b.parent, (int)b.headX, (int)b.headY, (int)b.tailX, (int)b.tailY}) words += " " + std::to_string(v);
        words += "\n";
    }
    for (const auto &[id, property] : c.left) words += ToUtf8(id + L":" + property) + " ";
    for (const double v : {physics.stiffness, physics.air, physics.gravity, physics.inertia, physics.wind}) words += std::to_string(std::llround(v * 100)) + " ";
    c.from = Word(c.scene + words);
    return c;
}

// What the chain does over the main timeline, and how many points of the stage one of its rig's units is, across and down.
struct Swung {
    strand::Swing swing;
    double across = 1, down = 1;
    double turns = 1;  // -1 on a layer that is mirrored, whose bones turn the other way as seen
};
std::optional<Swung> SwingOf(const Carry &c, const project::BonePhysics &physics, const scenedrag::Canvas &canvas) {
    sg::Document d;
    std::wstring why;
    if (!sg::Parse(c.scene, sg::Mode::Package, &d, &why)) {
        ALOG(L"project: what carries a chain does not read: %s", why.c_str());
        return std::nullopt;
    }
    sg::Rigs rigs;
    for (const sg::Asset &a : d.assets)
        if (a.kind == sg::AssetKind::Rig)
            if (auto rig = canvas.rig(a.id)) rigs[a.id] = std::move(rig);
    // Asked for by several threads, below.
    std::mutex asking;
    const sg::OwnSize own = [&](const sg::Placed &p) {
        const std::lock_guard lock(asking);
        return canvas.own ? canvas.own(p) : sg::Size{};
    };
    const sg::Stage stage = sg::StageOn(d, d.width, d.height, {});
    const rig::Rig &rig = *c.rig;
    const auto &chain = c.chain;

    // Where the chain's root is, how far what it hangs from is turned, and how each of its joints is.
    struct At {
        double x = 0, y = 0, turn = 0;
        sg::Affine box;  // the rig's places onto the stage
        std::vector<double> joints;
    };
    const auto look = [&](const sg::Frame &frame, double t, At *out, std::vector<rig::BoneMotion> *moved = nullptr) {
        for (const sg::Place &p : sg::Places(frame, own, stage)) {
            if (p.placed->node->id != c.layer) continue;
            const std::vector<rig::BonePose> pose = sg::PoseOf(*p.placed, rig, t);
            std::vector<rig::BoneMotion> motions = rig::Solve(rig, pose);
            out->box = p.map * sg::Affine::Scale(p.box.w, p.box.h);
            const rig::BoundBone &root = rig.bones[chain.front()];
            const rig::Place at = rig::Moved(rig.mesh, motions[chain.front()], root.headX, root.headY);
            const sg::Point on = out->box({at.x, at.y});
            out->x = on.x;
            out->y = on.y;
            const double mirrored = out->box.a * out->box.d - out->box.b * out->box.c < 0 ? -1 : 1;
            double turned = 0;
            for (int b = root.parent; b >= 0; b = rig.bones[b].parent) turned += pose[b].rotation;
            out->turn = std::atan2(p.map.b, p.map.a) + mirrored * turned * kDegree;
            out->joints.clear();
            for (const int b : chain) out->joints.push_back(mirrored * pose[b].rotation * kDegree);
            if (moved) *moved = std::move(motions);
            return true;
        }
        return false;
    };
    At rest;
    std::vector<rig::BoneMotion> motions;
    if (!look(sg::RestOn(d, {}, sg::Attachments(rigs), own, stage), 0, &rest, &motions) || rest.box.Flat()) return std::nullopt;
    strand::Strand strand;
    sg::Point before{rest.x, rest.y};
    for (size_t i = 0; i < chain.size(); ++i) {
        const rig::BoundBone &b = rig.bones[chain[i]];
        const bool last = i + 1 == chain.size();
        const rig::BoundBone &next = rig.bones[chain[last ? i : i + 1]];
        const rig::Place at = last ? rig::Moved(rig.mesh, motions[chain[i]], b.tailX, b.tailY) : rig::Moved(rig.mesh, motions[chain[i + 1]], next.headX, next.headY);
        const sg::Point end = rest.box({at.x, at.y});
        strand.length.push_back(std::max(0.01, std::sqrt((end.x - before.x) * (end.x - before.x) + (end.y - before.y) * (end.y - before.y))));
        strand.angle.push_back(std::atan2(end.y - before.y, end.x - before.x));
        before = end;
    }

    // Sixty times a second is more than anything here moves; for an hour, ten.
    const size_t moments = std::clamp<size_t>((size_t)std::ceil(d.length * 60), 48, 36000);
    strand::Run run;
    run.length = d.length;
    run.own.resize(chain.size());
    // Where something does not come round, the run begins as what goes on after its end would, and goes over into how it
    // really begins: that is as smooth at the seam as everything else.
    const size_t fading = c.loose.empty() ? 0 : std::min(moments / 3, (size_t)std::ceil(moments * 3 / d.length));
    // Each moment is worked out by itself, so a few threads share them.
    std::vector<At> seen(moments + fading);
    const auto band = [&](size_t first, size_t last) {
        const sg::Attachments attachments(rigs);
        for (size_t i = first; i < last; ++i) {
            sg::Inputs in;
            in.time = d.length * i / moments;
            if (!look(sg::FrameOn(d, {}, in, attachments, own, stage, true), in.time, &seen[i])) return false;
        }
        return true;
    };
    const size_t bands = std::clamp<size_t>(seen.size() / 200, 1, 6);
    std::vector<std::future<bool>> others;
    for (size_t b = 1; b < bands; ++b) others.push_back(std::async(std::launch::async, band, seen.size() * b / bands, seen.size() * (b + 1) / bands));
    bool all = band(0, seen.size() / bands);
    for (std::future<bool> &other : others) all = other.get() && all;
    if (!all) return std::nullopt;
    double turned = rest.turn;
    for (size_t i = 0; i < moments + fading; ++i) {
        const At &now = seen[i];
        // Never more than half a turn from one moment to the next.
        turned += std::remainder(now.turn - turned, 360 * kDegree);
        const size_t j = i < moments ? i : i - moments;
        const double u = fading ? std::min(1.0, (double)j / fading) : 1, w = u * u * u * (10 + u * (6 * u - 15));
        const auto put = [&](std::vector<double> *to, double v) {
            if (i < moments) to->push_back(v);
            else (*to)[j] = v + ((*to)[j] - v) * w;
        };
        put(&run.x, now.x);
        put(&run.y, now.y);
        put(&run.turn, turned - rest.turn);
        for (size_t p = 0; p < chain.size(); ++p) put(&run.own[p], now.joints[p] - rest.joints[p]);
    }
    const strand::Nature nature{physics.stiffness, physics.air, physics.gravity, physics.inertia, physics.wind};
    const double metre = std::min(d.width, d.height) * kMetre;
    // The wind goes over the picture: what hangs a hand farther is reached by a gust a little later.
    run.gust = -(0.45 * rest.x + 0.2 * rest.y) / metre;
    Swung out;
    out.swing = strand::Follow(strand::Made(strand, nature, metre), run, 2);
    out.across = std::hypot(rest.box.a, rest.box.b) / std::max(1, (int)rig.mesh.width);
    out.down = std::hypot(rest.box.c, rest.box.d) / std::max(1, (int)rig.mesh.height);
    out.turns = rest.box.a * rest.box.d - rest.box.b * rest.box.c < 0 ? -1 : 1;
    return out;
}

// Works out the physics of a chain and puts the tracks of it into the scene, in place of those it had, which keep their
// names and how much there is of them. Null, or why not.
const char *Simulate(Scene &s, const std::wstring &on, project::BonePhysics *physics, const std::wstring &name, const scenedrag::Canvas &canvas, const Carry *known = nullptr) {
    std::optional<Carry> found;
    if (!known) {
        found = CarriedBy(s, on, *physics, canvas);
        known = found ? &*found : nullptr;
    }
    if (!known) return "project.refused.gone";
    const Carry &c = *known;
    const auto swung = SwingOf(c, *physics, canvas);
    if (!swung) return "project.refused.physics";
    const std::vector<double> reach = ReachOf(*c.rig, swung->across, swung->down);
    std::vector<Fitting> fits;
    const double degrees = swung->turns / kDegree;
    const double length = LengthOf(s);
    for (size_t i = 0; i < c.chain.size(); ++i) {
        std::vector<double> turn = swung->swing.turn[i], speed = swung->swing.speed[i];
        for (double &v : turn) v *= degrees;
        for (double &v : speed) v *= degrees;
        fits.emplace_back(turn, speed, length);
    }
    const auto its = [&](const std::wstring &id) { return !id.empty() && std::find(physics->tracks.begin(), physics->tracks.end(), id) != physics->tracks.end(); };
    size_t others = 0;
    Each(s.root, [&](const Element &e) {
        if (e.name == L"keys" && !its(Get(e, L"id"))) others += e.children.size();
    });
    std::vector<Curve> curves;
    for (const double within : kPhysicsWithin) {
        curves.clear();
        size_t keys = 0;
        for (size_t i = 0; i < fits.size(); ++i) {
            const auto curve = fits[i].Within(std::max(1e-3, within / reach[c.chain[i]] / kDegree), sg::kMaxKeys);
            if (!curve) break;
            keys += curve->at.size();
            curves.push_back(*curve);
        }
        if (curves.size() == fits.size() && others + keys <= sg::kMaxAllKeys) break;
        curves.clear();
    }
    if (curves.empty()) return "project.refused.physics_keys";

    // A track for a bone the chain has got since is called and weighed as the others are.
    std::vector<std::wstring> tracks;
    std::wstring called = name;
    std::optional<std::wstring> weighs;
    for (const std::wstring &id : physics->tracks) {
        const Element *track = s.Adding(id);
        if (!track) continue;
        if (!s.NameOf(id).empty()) called = s.NameOf(id);
        if (const std::wstring *weight = track->Find(L"weight")) weighs = *weight;
    }
    for (size_t i = 0; i < c.chain.size(); ++i) {
        const std::wstring bone = c.layer + L"/" + c.rig->bones[c.chain[i]].id;
        Element *holder = s.Bone(bone, true);
        if (!holder) return "project.refused.gone";
        auto track = std::find_if(holder->children.begin(), holder->children.end(),
                                  [&](const Element &e) { return e.name == L"keys" && Get(e, L"property") == L"rotation" && its(Get(e, L"id")); });
        Element made{L"keys", {{L"property", L"rotation"}, {L"add", L"true"}, {L"id", L""}}, {}, 0};
        if (track != holder->children.end()) {
            Put(&made, L"id", Get(*track, L"id"));
            if (const std::wstring *weight = track->Find(L"weight")) Put(&made, L"weight", *weight);
        } else {
            Put(&made, L"id", s.NewId(L"track"));
            Put(&made, L"weight", weighs);
            s.Name(Get(made, L"id"), called);
            track = holder->children.insert(holder->children.end(), Element{});
        }
        tracks.push_back(Get(made, L"id"));
        made.children = KeysOf(L"rotation", curves[i], 0, {-36000, 36000}).children;
        *track = std::move(made);
    }
    // Those of bones the chain no longer has.
    Each(s.root, [&](Element &holder) {
        for (size_t i = 0; i < holder.children.size();) {
            const std::wstring id = holder.children[i].name == L"keys" ? Get(holder.children[i], L"id") : L"";
            if (its(id) && std::find(tracks.begin(), tracks.end(), id) == tracks.end()) {
                Drop(&holder, &holder.children[i]);
                i = 0;
            } else {
                ++i;
            }
        }
    });
    physics->tracks = std::move(tracks);
    physics->from = c.from;
    physics->loose = c.loose;
    physics->left = c.left;
    physics->old = false;
    physics->made = MadeNow(s, physics->tracks);
    return nullptr;
}

// Takes the tracks of a chain's physics out of the scene.
void DropTracks(Scene &s, const std::vector<std::wstring> &tracks) {
    for (const std::wstring &id : tracks)
        Each(s.root, [&](Element &holder) {
            for (size_t i = 0; i < holder.children.size(); ++i)
                if (holder.children[i].name == L"keys" && Get(holder.children[i], L"id") == id) return Drop(&holder, &holder.children[i]);
        });
}

}  // namespace

Result PhysicsValues(const Values &values, project::BonePhysics *of) {
    project::BonePhysics &physics = *of;
    const project::BonePhysics plain;
    for (const auto &[what, value] : values) {
        double v = 0;
        if (value && !Number(*value, &v)) return Refuse("project.refused.value");
        v = std::round(v * 100) / 100;
        if (what == L"stiffness") physics.stiffness = value ? v : plain.stiffness;
        else if (what == L"air") physics.air = value ? v : plain.air;
        else if (what == L"gravity") physics.gravity = value ? v : plain.gravity;
        else if (what == L"inertia") physics.inertia = value ? v : plain.inertia;
        else if (what == L"wind") physics.wind = value ? v : plain.wind;
        else return Refuse("project.refused.value");
    }
    if (!project::BonePhysics::Fits(physics)) return Refuse("project.refused.value");
    return {};
}

Result SetPhysics(const Moment &m, const std::wstring &bone, const Values &values, const std::wstring &name, const scenedrag::Canvas &canvas) {
    Scene s(m);
    if (!s.ok()) return s.Broken();
    project::BonePhysics physics;
    if (const auto was = s.physics.find(bone); was != s.physics.end()) physics = was->second;
    if (Result set = PhysicsValues(values, &physics); !set.why.empty()) return set;
    if (const char *why = Simulate(s, bone, &physics, name, canvas)) return Refuse(why);
    s.made = physics.tracks;
    s.physics[bone] = std::move(physics);
    return s.Done();
}

Result RemovePhysics(const Moment &m, const std::wstring &bone, bool keep) {
    Scene s(m);
    if (!s.ok()) return s.Broken();
    const auto was = s.physics.find(bone);
    if (was == s.physics.end()) return Refuse("project.refused.gone");
    if (!keep) DropTracks(s, was->second.tracks);
    s.physics.erase(was);
    return s.Done();
}

MomentRef PhysicsKept(const MomentRef &m, const scenedrag::Canvas &canvas) {
    if (!m || m->physics.empty() || !canvas.rig) return m;
    Scene s(*m);
    if (!s.ok()) return m;
    // A chain that hangs from another after that one: by their bones' order in the rig, and what is left by going over
    // them again, for a layer attached to another.
    bool any = false, again = true;
    const size_t rounds = s.physics.size() + 1;
    for (size_t round = 0; again && round < rounds; ++round) {
        again = false;
        std::vector<std::pair<int, std::wstring>> order;
        for (const auto &[bone, physics] : s.physics) {
            const size_t slash = bone.find(L'/');
            const Scene::At layer = s.Layer(bone.substr(0, slash));
            const std::shared_ptr<const rig::Rig> rig = layer ? canvas.rig(Get(*layer, L"rig")) : nullptr;
            const std::vector<int> chain = rig ? ChainFrom(*rig, bone.substr(slash + 1)) : std::vector<int>{};
            order.emplace_back(chain.empty() ? -1 : chain.front(), bone);
        }
        std::sort(order.begin(), order.end());
        for (const auto &[at, bone] : order) {
            project::BonePhysics &physics = s.physics[bone];
            const auto carried = CarriedBy(s, bone, physics, canvas);
            if (!carried) {
                // The chain has gone, and what moved it with it.
                DropTracks(s, physics.tracks);
                s.physics.erase(bone);
                any = true;
                continue;
            }
            const bool old = carried->from != physics.from;
            if (!old && !physics.old) continue;
            // Tracks the person has changed by hand are theirs, until they ask for others.
            if (old && MadeNow(s, physics.tracks) == physics.made && !Simulate(s, bone, &physics, L"", canvas, &*carried)) {
                any = again = true;
            } else if (physics.old != old) {
                physics.old = old;
                any = true;
            }
        }
    }
    if (!any) return m;
    const Result done = s.Done();
    if (done) return done.moment;
    ALOG(L"project: bone physics stays as it was: %s", done.why.c_str());
    auto same = std::make_shared<Moment>(*m);
    for (auto &[bone, physics] : same->physics) physics.old = true;
    return same;
}

// --- loops ---

namespace {

// A track that goes round: how long a run is, and whether it rests between two of them, at its first key's value.
struct Loop {
    double length = 0;
    bool rests = false;
    bool operator==(const Loop &o) const { return length == o.length && rests == o.rests; }
};
// None for one that is played once, there and back, or along an input.
std::optional<Loop> LoopOf(Scene &s, const Element &track) {
    const Span span = SpanOf(s, track);
    if (span.input) return std::nullopt;
    const std::wstring *clip = track.Find(L"clip");
    const Element *run = clip ? s.Clip(*clip) : track.Find(L"duration") ? &track : nullptr;
    if (!run) return clip ? std::nullopt : std::optional(Loop{span.high, false});
    const std::wstring repeat = Get(*run, L"repeat"), gap = Get(*run, L"gap");
    double most = 0;
    const bool rests = !gap.empty() && Number(gap.substr(gap.find(L'-', 1) == std::wstring::npos ? 0 : gap.find(L'-', 1) + 1), &most) && most > 0;
    if (repeat == L"bounce" || (repeat == L"once" && !rests)) return std::nullopt;
    return Loop{span.high, rests};
}
bool SameValue(const std::wstring &a, const std::wstring &b) {
    if (a == b) return true;
    if (a.empty() || b.empty() || a[0] == L'$' || b[0] == L'$' || a[0] == L'#' || b[0] == L'#') return false;
    const std::vector<float> x = sg::Components(a), y = sg::Components(b);
    if (x.size() != y.size()) return false;
    for (size_t i = 0; i < x.size(); ++i)
        if (std::abs(x[i] - y[i]) > 1e-6) return false;
    return true;
}
std::wstring ValueAt(const Element &key) { return Get(key, L"value"); }
bool EndsAt(const Element &track, const Loop &loop) {
    return track.children.size() > 1 && std::abs(AtOf(track.children.back()) - loop.length) <= kKeyApart;
}
bool Closed(const Element &track, const Loop &loop) {
    return EndsAt(track, loop) && SameValue(ValueAt(track.children.front()), ValueAt(track.children.back()));
}

// The slope an automatic ease has at a key between two others (scenegraph.cpp Slope), given the time and the change of
// value before it and after it.
double AutoSlope(double before, double up, double after, double on) {
    const double a = up / before, b = on / after;
    if (a * b <= 0) return 0;
    const double most = 3 * std::min(std::abs(a), std::abs(b));
    return std::clamp((up + on) / (before + after), -most, most);
}
// The control points the first stretch of a closed track (`out`) and the last one (`in`) have where they are automatic
// (`autoOut`, `autoIn`), for the curve to go through the end of the run without a corner: as an automatic ease goes
// through a key, or where the other of the two has handles, as steep as those. None where it is flat there, as "auto" is
// by itself: where the run rests, the first key is not at its start, there is nothing between the two ends, or the values
// are not one number each.
struct Seam {
    std::optional<std::wstring> out, in;
};
Seam SeamOf(const Element &track, const Loop &loop, bool autoOut, bool autoIn) {
    const auto &keys = track.children;
    const size_t n = keys.size();
    if (!(autoOut || autoIn) || loop.rests || n < 3 || !Closed(track, loop) || AtOf(keys.front()) > kKeyApart) return {};
    std::vector<double> at(n), v(n);
    for (size_t i = 0; i < n; ++i) {
        at[i] = AtOf(keys[i]);
        if (!Number(ValueAt(keys[i]), &v[i]) || (i && at[i] <= at[i - 1])) return {};
    }
    const double first = at[1] - at[0], last = at[n - 1] - at[n - 2];
    double through = 0;
    if (autoOut && autoIn) {
        through = AutoSlope(last, v[n - 1] - v[n - 2], first, v[1] - v[0]);
    } else if (const auto h = HandlesOf(autoOut ? keys[n - 2] : keys[0])) {
        const double across = autoOut ? (1 - (*h)[2]) * last : (*h)[0] * first, rise = autoOut ? -(*h)[3] : (*h)[1];
        through = across > 1e-6 ? rise / across : 0;
    }
    if (std::abs(through) * std::max(first, last) < 1e-9) return {};
    const auto slope = [&](size_t i) { return AutoSlope(at[i] - at[i - 1], v[i] - v[i - 1], at[i + 1] - at[i], v[i + 1] - v[i]); };
    Seam seam;
    if (autoOut) seam.out = HandlesText({1 / 3.0, through * first / 3, 2 / 3.0, -slope(1) * first / 3});
    if (autoIn) seam.in = HandlesText({1 / 3.0, slope(n - 2) * last / 3, 2 / 3.0, -through * last / 3});
    return seam;
}
// Which of those two stretches of a track are written so, the first and the last.
std::array<bool, 2> Seamed(const Element &track, const std::optional<Loop> &loop) {
    if (!loop || track.children.size() < 3) return {};
    const std::wstring out = Get(track.children.front(), L"handles"), in = Get(track.children[track.children.size() - 2], L"handles");
    if (out.empty() && in.empty()) return {};
    if (const Seam both = SeamOf(track, *loop, true, true); both.out && out == *both.out && in == *both.in) return {true, true};
    if (const Seam s = SeamOf(track, *loop, true, false); s.out && out == *s.out) return {true, false};
    if (const Seam s = SeamOf(track, *loop, false, true); s.in && in == *s.in) return {false, true};
    return {};
}

bool SameKeys(const std::vector<Element> &a, const std::vector<Element> &b) {
    return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](const Element &x, const Element &y) { return x.attributes == y.attributes; });
}

// The tracks of a scene, each by what holds it and what it moves.
using TrackMap = std::map<std::tuple<std::wstring, std::wstring, std::wstring>, Element *>;
TrackMap TracksByName(Scene &s) {
    TrackMap out;
    const std::function<void(Element &, const std::wstring &)> walk = [&](Element &in, const std::wstring &on) {
        for (Element &c : in.children) {
            if (c.name == L"keys") out[{on, Get(c, L"property"), Additive(c) ? Get(c, L"id") : L""}] = &c;
            else if (c.name == L"camera") walk(c, L"");
            else if (c.name == L"bone" || c.name == L"shape") walk(c, on + L"/" + c.name + L":" + Get(c, L"id"));
            else if (IsLayer(c)) walk(c, Get(c, L"id"));
        }
    };
    walk(s.root, L"");
    return out;
}
MomentRef WithDocument(const Moment &m, std::string document) {
    auto out = std::make_shared<Moment>(m);
    out->scene.document = std::move(document);
    return out;
}

}  // namespace

MomentRef LoopsOpened(const MomentRef &m) {
    // Nothing is parsed for a scene without any.
    if (!m || m->scene.document.find(" handles=\"") == std::string::npos) return m;
    Scene s(*m);
    if (!s.ok()) return m;
    bool opened = false;
    for (const auto &[name, track] : TracksByName(s)) {
        const std::array<bool, 2> made = Seamed(*track, LoopOf(s, *track));
        for (size_t side = 0; side < 2; ++side)
            if (made[side]) SetEase(&track->children[side ? track->children.size() - 2 : 0], L"auto", L"");
        opened |= made[0] || made[1];
    }
    return opened ? WithDocument(*m, xml::Write(s.root)) : m;
}

MomentRef LoopsKept(const MomentRef &edited, const MomentRef &now, const MomentRef &from) {
    if (!edited || edited == now || edited->scene.document.find("<keys") == std::string::npos) return edited;
    const MomentRef opened = LoopsOpened(now), base = from == now ? opened : LoopsOpened(from);
    if (edited->scene.document == opened->scene.document) return now->scene.document == edited->scene.document ? edited : WithDocument(*edited, now->scene.document);
    Scene s(*edited), written(*now), plain(*opened), start(*base);
    if (!s.ok() || !written.ok() || !plain.ok() || !start.ok()) return edited;
    const TrackMap tracks = TracksByName(s), writtens = TracksByName(written), plains = TracksByName(plain), starts = TracksByName(start);
    const auto find = [](const TrackMap &in, const TrackMap::key_type &name) {
        const auto it = in.find(name);
        return it == in.end() ? nullptr : it->second;
    };
    bool changed = false;
    for (const auto &[name, track] : tracks) {
        const std::optional<Loop> loop = LoopOf(s, *track);
        auto &keys = track->children;
        if (const Element *same = find(plains, name); same && loop == LoopOf(plain, *same) && SameKeys(keys, same->children)) {
            // Not changed: as it is written.
            if (const Element *as = find(writtens, name); as && !SameKeys(keys, as->children)) {
                keys = as->children;
                changed = true;
            }
            continue;
        }
        if (!loop || keys.empty()) continue;
        const Element *was = find(starts, name);
        const std::optional<Loop> wasLoop = was ? LoopOf(start, *was) : std::nullopt;
        const bool closed = wasLoop && Closed(*was, *wasLoop), sameRun = wasLoop && *loop == *wasLoop;
        if (keys.size() < 2 && (!closed || sameRun)) continue;
        // A run made longer takes its end along; one made shorter is sent with the key at its end taken away.
        if (closed && loop->length > wasLoop->length && SameKeys(keys, was->children)) {
            Put(&keys.back(), L"at", Text(loop->length));
            changed = true;
        }
        if (!EndsAt(*track, *loop)) {
            const bool alone = closed && sameRun && keys.size() + 1 == was->children.size() && SameKeys(keys, {was->children.begin(), was->children.end() - 1});
            const bool fresh = !was || was->children.size() < 2;
            if (!(closed && !alone) && !(fresh && !SameValue(ValueAt(keys.front()), ValueAt(keys.back())))) continue;
            Element end{L"key", {{L"at", Text(loop->length)}, {L"value", ValueAt(keys.front())}, {L"ease", L"auto"}}, {}, 0};
            keys.push_back(std::move(end));
            changed = true;
        } else if (!Closed(*track, *loop)) {
            if (!closed) continue;
            // The two ends are one moment: the one that was set says what both are, the first where both were.
            const std::wstring value = ValueAt(was->children.front());
            if (SameValue(ValueAt(keys.front()), value) && !SameValue(ValueAt(keys.back()), value)) Put(&keys.front(), L"value", ValueAt(keys.back()));
            else Put(&keys.back(), L"value", ValueAt(keys.front()));
            changed = true;
        }
        // Where the stretches at the end are automatic, the curve goes through it.
        Element &out = keys.front(), &in = keys[keys.size() - 2];
        const Seam seam = SeamOf(*track, *loop, Get(out, L"ease") == L"auto", Get(in, L"ease") == L"auto");
        if (seam.out) SetEase(&out, L"bezier", L"", *seam.out);
        if (seam.in) SetEase(&in, L"bezier", L"", *seam.in);
        changed = changed || seam.out || seam.in;
    }
    if (!changed) return edited;
    const Result kept = s.Done();
    return kept ? kept.moment : edited;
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

Result Bend(const Moment &before, const std::wstring &layer, const std::wstring &rig, const rigedit::Made &made, const scenedrag::Canvas &canvas) {
    // What was attached to a bone that goes, or to the mesh when that does, is so no longer.
    const auto renamed = [&](const std::wstring &bone) { return std::find_if(made.bones.begin(), made.bones.end(), [&](const auto &b) { return b.first == bone; }); };
    const auto boneOf = [](const Element &e) {
        const std::wstring to = Get(e, L"attach"), host = HostOf(e);
        return to.size() > host.size() ? to.substr(host.size() + 1) : std::wstring();
    };
    const Result loose = Loosen(before, [&](const Element &e) {
        return HostOf(e) == layer && (!made.rig || (!boneOf(e).empty() && renamed(boneOf(e)) == made.bones.end()));
    }, canvas);
    if (!loose) return loose;
    const Moment &m = *loose.moment;
    Scene s(m);
    if (!s.ok()) return s.Broken();
    Scene::At at = s.Layer(layer);
    if (!at || at->name != L"layer") return Refuse("project.refused.gone");
    Each(s.root, [&](Element &e) {
        if (const std::wstring bone = IsLayer(e) && HostOf(e) == layer ? boneOf(e) : L""; !bone.empty()) Put(&e, L"attach", layer + L"/" + renamed(bone)->second);
    });
    const std::wstring was = Get(*at, L"rig");
    size_t users = 0;
    Each(s.root, [&](const Element &e) { users += !was.empty() && Get(e, L"rig") == was; });

    // The physics whose tracks are as they were made.
    std::set<std::wstring> untouched;
    for (const auto &[of, strand] : s.physics)
        if (MadeNow(s, strand.tracks) == strand.made) untouched.insert(of);
    // What moves a bone stays with it, under the id it has now, and goes with it.
    std::vector<Element> bones;
    for (const Element &c : at->children) {
        if (c.name != L"bone") continue;
        const auto now = std::find_if(made.bones.begin(), made.bones.end(), [&](const auto &b) { return b.first == Get(c, L"id"); });
        if (!made.rig || now == made.bones.end()) continue;
        bones.push_back(c);
        Put(&bones.back(), L"id", now->second);
    }
    // A chain goes on swaying as it did when its first bone, which said how, is taken out.
    for (const auto &[gone, now] : made.swayed) {
        const auto from = std::find_if(at->children.begin(), at->children.end(), [&, id = gone](const Element &e) { return e.name == L"bone" && Get(e, L"id") == id; });
        if (from == at->children.end()) continue;
        auto to = std::find_if(bones.begin(), bones.end(), [&, id = now](const Element &e) { return Get(e, L"id") == id; });
        if (to == bones.end()) to = bones.insert(bones.end(), Element{L"bone", {{L"id", now}}, {}, 0});
        const auto is = [](const Element &c) { return c.name == L"sway"; };
        if (std::any_of(to->children.begin(), to->children.end(), is)) continue;
        size_t first = 0;
        for (const Element &c : from->children)
            if (is(c) || (IsMotion(c) && Get(c, L"property").compare(0, 5, L"sway.") == 0)) to->children.insert(to->children.begin() + first++, c);
    }
    // The physics of its chains goes with their first bones too.
    std::map<std::wstring, project::BonePhysics> strands;
    std::set<std::wstring> kept;
    for (auto &[of, strand] : s.physics) {
        const std::wstring bone = of.compare(0, layer.size() + 1, layer + L"/") == 0 ? of.substr(layer.size() + 1) : L"";
        const auto now = std::find_if(made.bones.begin(), made.bones.end(), [&](const auto &b) { return b.first == bone; });
        const auto next = std::find_if(made.swayed.begin(), made.swayed.end(), [&](const auto &b) { return b.first == bone; });
        const std::wstring to = bone.empty() ? of : now != made.bones.end() ? layer + L"/" + now->second : next != made.swayed.end() ? layer + L"/" + next->second : L"";
        if (to.empty()) continue;
        if (!bone.empty() && untouched.count(of)) kept.insert(to);
        strands[to] = std::move(strand);
    }
    s.physics = std::move(strands);
    // What weighs a shape stays while the rig still has it: a shape moves points of the mesh it was made over.
    for (const Element &c : at->children)
        if (c.name == L"shape" && made.rig &&
            std::any_of(made.rig->shapes.begin(), made.rig->shapes.end(), [&](const animelogon::rig::Shape &kept) { return kept.id == Get(c, L"id"); }))
            bones.push_back(c);
    for (const auto &[id, sway] : made.sways) {
        auto bone = std::find_if(bones.begin(), bones.end(), [&, of = id](const Element &e) { return e.name == L"bone" && Get(e, L"id") == of; });
        if (bone == bones.end()) bone = bones.insert(bones.end(), Element{L"bone", {{L"id", id}}, {}, 0});
        bone->children.insert(bone->children.begin(), Element{L"sway", sway, {}, 0});
    }
    // The names of the chains and the bones, by the rig they are in, and of the shapes it still has or has made.
    std::vector<std::pair<std::wstring, std::wstring>> names;
    for (const auto &[old, now] : made.chains) names.emplace_back(now, s.NameOf(was + L"/" + old));
    for (const auto &[old, now] : made.bones) names.emplace_back(L"bone:" + now, s.NameOf(was + L"/bone:" + old));
    if (made.rig)
        for (const animelogon::rig::Shape &shape : made.rig->shapes) {
            const std::wstring id = std::wstring(Scene::kShape) + shape.id;
            const auto given = std::find_if(made.named.begin(), made.named.end(), [&](const auto &n) { return n.first == shape.id; });
            names.emplace_back(id, given != made.named.end() ? given->second : s.NameOf(was + L"/" + id));
        }
    if (users == 1) s.ForgetNames(was + L"/");
    // A layer that had its rig together with a copy of it gets one of its own.
    const std::wstring asset = !made.rig ? std::wstring() : users == 1 ? was : s.AddAsset(L"rig", L"rigs", rig);
    if (!asset.empty()) {
        s.SetPixels(asset, rig);
        for (const auto &[chain, name] : names) s.Name(asset + L"/" + chain, name);
        // And how its mesh was made, which made the one it has.
        if (const auto setup = s.meshes.find(was); asset != was && setup != s.meshes.end()) s.meshes[asset] = setup->second;
    }
    // Found again: an asset may have moved the layers along.
    at = s.Layer(layer);
    Put(&*at, L"rig", asset.empty() ? std::nullopt : std::optional(asset));
    auto &list = at->children;
    list.erase(std::remove_if(list.begin(), list.end(), [](const Element &c) { return c.name == L"bone" || c.name == L"shape"; }), list.end());
    list.insert(list.end(), bones.begin(), bones.end());
    // A track that went with its bone is not one the person changed: the rest are still as they were made.
    for (const std::wstring &bone : kept) {
        project::BonePhysics &strand = s.physics[bone];
        strand.tracks.erase(std::remove_if(strand.tracks.begin(), strand.tracks.end(), [&](const std::wstring &id) { return !s.Adding(id); }), strand.tracks.end());
        strand.made = MadeNow(s, strand.tracks);
    }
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
    if (!id.mesh.empty()) {
        const project::MeshSetup setup = MeshOf(m, id.on);
        return id.mesh == L"finer" ? setup.finer : id.mesh == L"still" ? setup.still : std::wstring();
    }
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
    const bool own = id.chosen || !id.mesh.empty();  // what only a layer has
    std::wstring attribute;
    const Scene::At at = s.Layer(id.on), effect = at || own ? Scene::At{} : s.Effect(id.on);
    // Particles are no picture: the area they are born on lies over their box.
    const Scene::At born = at || effect || own ? Scene::At{} : AreaHolder(s, id.on, &attribute);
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
    // A mesh is a rig's: without bones there is none to make.
    if (!id.mesh.empty() && (Get(e, L"rig").empty() || (id.mesh != L"finer" && id.mesh != L"still"))) return false;
    return !own || !pixels->empty();
}

project::MeshSetup MeshOf(const Moment &m, const std::wstring &layer) {
    Scene s(m);
    const Scene::At at = s.ok() ? s.Layer(layer) : Scene::At{};
    const auto setup = at ? m.meshes.find(Get(*at, L"rig")) : m.meshes.end();
    return setup == m.meshes.end() ? project::MeshSetup{} : setup->second;
}

Result SetMesh(const Moment &m, const std::wstring &layer, const Values &values) {
    Scene s(m);
    if (!s.ok()) return s.Broken();
    const Scene::At at = s.Layer(layer);
    const std::wstring rig = at ? Get(*at, L"rig") : std::wstring();
    if (rig.empty()) return Refuse("project.refused.gone");
    project::MeshSetup &setup = s.meshes[rig];
    for (const auto &[name, value] : values) {
        if (name == L"locked") {
            if (value && *value != L"true" && *value != L"false") return Refuse("project.refused.value");
            setup.locked = value && *value == L"true";
            continue;
        }
        double v = 0;
        if (value && !Number(*value, &v)) return Refuse("project.refused.value");
        // To what a state keeps of them (projectfolder.cpp), so that one read back is the one written.
        if (name == L"detail") setup.detail = value ? std::clamp(std::round(v * 100) / 100, project::MeshSetup::kLeastDetail, project::MeshSetup::kMostDetail) : 1;
        else if (name == L"margin") setup.margin = value ? std::clamp(std::round(v * 10000) / 10000, 0.0, project::MeshSetup::kMostMargin) : 0;
        else return Refuse("project.refused.value");
    }
    return s.Done();
}

Result SetEyes(const Moment &m, const std::wstring &layer, std::vector<project::Eye> eyes) {
    Scene s(m);
    if (!s.ok()) return s.Broken();
    const Scene::At at = s.Layer(layer);
    if (!at || at->name != L"layer" || Get(*at, L"source").empty()) return Refuse("project.refused.gone");
    if (eyes.size() > project::kMostEyes) return Refuse("project.refused.value");
    // To what a state keeps of them (projectfolder.cpp), so that one read back is the one written; on the picture.
    const auto keep = [](double &v) { v = std::round(std::clamp(v, 0.0, 1.0) / project::Eye::kUnit) * project::Eye::kUnit; };
    for (project::Eye &eye : eyes) {
        for (double &v : eye.box) keep(v);
        for (auto *points : {&eye.upper, &eye.lash, &eye.lower})
            for (project::Eye::Point &p : *points) keep(p.x), keep(p.y);
        for (project::Eye::Point &p : eye.corners) keep(p.x), keep(p.y);
        if (eye.iris)
            for (project::Eye::Point *p : {&eye.iris->middle, &eye.iris->side, &eye.iris->under}) keep(p->x), keep(p->y);
    }
    std::stable_sort(eyes.begin(), eyes.end(), [](const project::Eye &a, const project::Eye &b) { return a.corners[0].x < b.corners[0].x; });
    if (eyes.empty()) s.eyes.erase(layer);
    else s.eyes[layer] = std::move(eyes);
    return s.Done();
}

std::vector<project::Eye> EyesOf(const Moment &m, const std::wstring &layer) {
    const auto it = m.eyes.find(layer);
    return it == m.eyes.end() ? std::vector<project::Eye>{} : it->second;
}

std::wstring EyesOfNow(const Moment &m, const std::wstring &layer, bool gaze) {
    std::wstring of, pixels;
    const auto eyes = m.eyes.find(layer);
    if (eyes == m.eyes.end() || !PictureUnder(m, {layer}, &of, &pixels)) return {};
    std::wstring text = pixels;
    const auto add = [&](const project::Eye::Point &p) { text += Format(L" %lld %lld", std::llround(p.x / project::Eye::kUnit), std::llround(p.y / project::Eye::kUnit)); };
    for (const project::Eye &eye : eyes->second) {
        for (const project::Eye::Point &p : eye.corners) add(p);
        for (const auto *line : {&eye.upper, &eye.lash, &eye.lower})
            for (const project::Eye::Point &p : *line) add(p);
        if (gaze && eye.iris) add(eye.iris->middle), add(eye.iris->side), add(eye.iris->under);
    }
    return Sha256Of(text.data(), text.size() * sizeof(wchar_t)).substr(0, 16);
}

std::vector<std::wstring> WithEyes(const Moment &m, const std::vector<std::wstring> &ids) {
    std::vector<std::wstring> all = ids;
    if (m.lids.empty()) return all;
    Scene s(m);
    for (const std::wstring &id : ids) {
        const auto parts = m.lids.find(id);
        if (parts == m.lids.end() || parts->second.whole() || std::find(all.begin(), all.end(), parts->second.group) != all.end()) continue;
        const Scene::At layer = s.Layer(id), group = s.Layer(parts->second.group);
        if (layer && group && layer.parent == group.parent) all.push_back(parts->second.group);
    }
    return all;
}

namespace {

// A blink: the weight of a closing shape over a clip's time, shut quickly and opened less so; and two one after the other.
Element Blink(const std::wstring &clip, bool twice) {
    Element e{L"keys", {{L"property", L"weight"}, {L"clip", clip}}, {}, 0};
    const auto key = [&](const wchar_t *at, const wchar_t *value, const wchar_t *ease) {
        Element k{L"key", {{L"at", at}, {L"value", value}}, {}, 0};
        if (ease) k.attributes.emplace_back(L"ease", ease);
        e.children.push_back(std::move(k));
    };
    key(L"0", L"0", L"smooth"), key(L"0.12", L"1", nullptr), key(L"0.18", L"1", L"smooth"), key(L"0.36", L"0", twice ? L"smooth" : nullptr);
    if (twice) key(L"0.5", L"1", nullptr), key(L"0.56", L"1", L"smooth"), key(L"0.76", L"0", nullptr);
    return e;
}

// How eyes look about by themselves: they rest on one thing for a second or three, drifting a little, and go on to the
// next at once. The weights of eyemaker::kLookAcross and kLookUp, 0.5 looking as the picture does, over a clip that begins
// and ends there; and over a shorter one, which adds to it, how the eyes are never quite at rest. The two come round at
// times of their own, so that it is never twice the same.
constexpr const wchar_t *kGazeLength = L"15", *kGazeMoreLength = L"5.2";
Element Gaze(const std::wstring &clip, bool across, const std::wstring &more) {
    struct Look {
        double at, across, up;  // from when on, and where to
    };
    static constexpr Look kLooks[] = {{1.3, 0.69, 0.53}, {3.1, 0.62, 0.45}, {4.6, 0.33, 0.47}, {7.2, 0.4, 0.6}, {8.5, 0.5, 0.5}, {10.4, 0.28, 0.4}, {12.1, 0.36, 0.44}, {13.6, 0.5, 0.5}};
    static constexpr Look kMore[] = {{0.7, 0.035, -0.02}, {1.6, -0.03, 0.03}, {2.9, 0.02, 0.035}, {3.5, -0.035, -0.03}, {4.5, 0, 0}};
    const bool adds = !more.empty();
    Element e{L"keys", {{L"property", L"weight"}}, {}, 0};
    if (adds) e.attributes.insert(e.attributes.end(), {{L"add", L"true"}, {L"id", more}});
    e.attributes.emplace_back(L"clip", clip);
    const auto key = [&](double at, double value, bool leaves) {
        Element k{L"key", {{L"at", Text(at)}, {L"value", Text(value)}}, {}, 0};
        if (leaves) k.attributes.emplace_back(L"ease", L"smooth");
        e.children.push_back(std::move(k));
    };
    double now = adds ? 0 : 0.5;
    key(0, now, false);
    const auto go = [&](const Look &look) {
        const double to = across ? look.across : look.up, rest = adds ? 0 : 0.5;
        // Towards the middle a little while it rests. A longer way takes longer, as it does an eye.
        const double drifted = std::round((now + (rest - now) * 0.06) * 1000) / 1000;
        key(look.at, drifted, true);
        key(std::round((look.at + (adds ? 0.05 : 0.06 + 0.1 * std::abs(look.across - 0.5))) * 1000) / 1000, to, false);
        now = to;
    };
    if (adds) for (const Look &l : kMore) go(l);
    else for (const Look &l : kLooks) go(l);
    return e;
}

}  // namespace

namespace {

// The layers of a group with numbers of their own, and how far across and down they reach: its box, where it has no size.
sg::Size ReachOf(const Element &group) {
    sg::Size most;
    for (const Element &c : group.children) {
        double x = 0, y = 0, w = 0, h = 0;
        if (!IsLayer(c) || !Number(Get(c, L"width"), &w) || !Number(Get(c, L"height"), &h)) continue;
        Number(Get(c, L"x"), &x), Number(Get(c, L"y"), &y);
        most = {std::max(most.w, x + w), std::max(most.h, y + h)};
    }
    return most;
}

// Effects work on the box of what they are on, so the eyes' group has that of their layer while it has some of that one's:
// by a fill as large, which shows nothing. Without it the group is as large as the eyes reach.
void Frame(Scene &s, Element *group, const project::EyeParts &parts, bool whole) {
    auto &list = group->children;
    const auto is = [](const Element &c) { return c.name == L"fill" && Get(c, L"id").compare(0, wcslen(kBounds), kBounds) == 0; };
    const auto there = std::find_if(list.begin(), list.end(), is);
    if ((there != list.end()) == whole || parts.width <= 0) return;
    const sg::Size before = ReachOf(*group);
    if (!whole) {
        list.erase(there);
    } else {
        const auto first = std::find_if(list.begin(), list.end(), IsLayer);
        list.insert(first, Element{L"fill", {{L"id", s.NewId(kBounds)}, {L"width", Text(parts.width)}, {L"height", Text(parts.height)}, {L"color", L"#00000000"}, {L"opacity", L"0"}}, {}, 0});
    }
    // One made another size since has that size for what was in it.
    const sg::Size now = ReachOf(*group);
    double w = 0, h = 0;
    if (before.w > 0 && before.h > 0 && Number(Get(*group, L"width"), &w) && Number(Get(*group, L"height"), &h)) {
        Put(group, L"width", Text(w * now.w / before.w));
        Put(group, L"height", Text(h * now.h / before.h));
    }
}

}  // namespace

Result PutEyes(const Moment &m, const Moment &was, const EyesMade &made, const scenedrag::Canvas &canvas) {
    Scene s(m), old(was);
    if (!s.ok() || !old.ok()) return s.Broken();
    if (const Scene::At at = s.Layer(made.layer); !at || at->name != L"layer" || Get(*at, L"rig").empty()) return Refuse("project.refused.gone");
    const auto before = was.lids.find(made.layer);
    const bool again = before != was.lids.end();
    const project::EyeParts then = again ? before->second : project::EyeParts{};
    project::EyeParts parts = then;

    // What moves each eye's shape, as it is now: of the lashes, which has the same as the skin unless the person said
    // otherwise, or of the layer itself. Each shape of the scene made anew gets it.
    const auto weighs = [&](const std::wstring &layer, const std::wstring &shape) -> std::optional<Element> {
        const Element *e = layer.empty() ? nullptr : old.Bone(layer + L"/" + std::wstring(Scene::kShape) + shape, false);
        return e ? std::optional(*e) : std::nullopt;
    };
    const bool other = again && then.whole() != made.whole;
    const bool gaze = !made.whole && !made.iris.empty();
    // The clips the iris's tracks are in, which go with it.
    std::set<std::wstring> looked;
    if (again && !gaze && !then.iris.empty())
        if (const Scene::At iris = s.Layer(then.iris))
            Each(*iris, [&](const Element &e) { if (IsMotion(e) && e.Find(L"clip")) looked.insert(Get(e, L"clip")); });
    std::wstring blink, twice;
    const auto closing = [&](Element *layer, size_t eye) {
        const std::wstring &id = made.shapes[eye];
        auto &list = layer->children;
        const auto mine = std::find_if(list.begin(), list.end(), [&](const Element &c) { return c.name == L"shape" && Get(c, L"id") == id; });
        if (again && !other && (int)eye < then.count) return;  // as it is, if only with nothing said of it
        Element e{L"shape", {{L"id", id}}, {}, 0};
        if (other && (int)eye < then.count) {
            const std::wstring called = made.whole ? std::wstring(eye ? L"right" : L"left") : eye ? L"blink-right" : L"blink-left";
            if (const auto moved = weighs(made.whole ? then.lashes : made.layer, called)) {
                e = *moved;
                Put(&e, L"id", id);
                // An additive track is known by its id, which nothing else has.
                std::map<std::wstring, std::wstring> tracks;
                for (Element &c : e.children)
                    if (const std::wstring track = IsMotion(c) ? Get(c, L"id") : L""; !track.empty()) {
                        long long n = 0;
                        ParseInt(std::wstring_view(s.NewId(L"track")).substr(6), &n);
                        tracks[track] = L"track-" + std::to_wstring(n + (long long)tracks.size());
                        s.Name(tracks[track], old.NameOf(track));
                    }
                for (Element &c : e.children) {
                    if (const auto now = tracks.find(Get(c, L"id")); now != tracks.end()) Put(&c, L"id", now->second);
                    const std::wstring property = Get(c, L"property");
                    if (const auto now = tracks.find(property.substr(0, property.find(L'.'))); now != tracks.end()) Put(&c, L"property", now->second + property.substr(property.find(L'.')));
                }
            }
        } else if (!blink.empty()) {
            e.children.push_back(Blink(blink, false));
            if (!twice.empty()) {
                Element add = Blink(twice, true);
                const std::wstring track = s.NewId(L"track");
                add.attributes.insert(add.attributes.begin() + 1, {{L"add", L"true"}, {L"id", track}});
                e.children.push_back(std::move(add));
                s.Name(track, i18n::Tr("eyes.clip_twice"));
            }
        }
        if (mine != list.end()) *mine = std::move(e);
        else list.push_back(std::move(e));
    };
    // The first eyes, and one more than there were, blink: in a clip of their own, or the one the others do in.
    if (again && !other) {
        if (const auto first = weighs(then.whole() ? made.layer : then.lashes, then.whole() ? L"blink-left" : L"left"))
            for (const Element &c : first->children)
                if (IsMotion(c) && c.Find(L"clip") && s.Clip(Get(c, L"clip"))) (c.Find(L"add") ? twice : blink) = Get(c, L"clip");
    } else if (!again) {
        const auto clip = [&](const char *name, const wchar_t *length, const wchar_t *delay, const wchar_t *gap) {
            const std::wstring id = s.NewId(L"clip");
            s.Clips(true)->children.push_back({L"clip", {{L"id", id}, {L"length", length}, {L"delay", delay}, {L"gap", gap}}, {}, 0});
            s.Name(id, i18n::Tr(name));
            return id;
        };
        blink = clip("eyes.clip", L"0.36", L"2", L"2-6");
        twice = clip("eyes.clip_twice", L"0.76", L"11", L"14-30");
    }

    // Called what they are, unless the person has a name for them.
    const auto call = [&](const std::wstring &rig, size_t eye) {
        const std::wstring of = rig + L"/" + std::wstring(Scene::kShape) + made.shapes[eye];
        if (s.NameOf(of).empty()) s.Name(of, i18n::Tr(made.shapes.size() < 2 ? "eyes.shape" : eye ? "eyes.shape_right" : "eyes.shape_left"));
    };

    if (made.whole) {
        if (again && !then.whole())
            if (const Scene::At group = s.Layer(then.group)) group.parent->children.erase(group.parent->children.begin() + group.index);
        parts.group = parts.eye = parts.iris = parts.skin = parts.lashes = L"";
        for (size_t i = 0; i < made.shapes.size(); ++i) closing(&*s.Layer(made.layer), i);
        const std::wstring rig = Get(*s.Layer(made.layer), L"rig");
        if (!made.finer.empty()) s.meshes[rig].finer = made.finer;
        for (size_t i = 0; i < made.shapes.size(); ++i) call(rig, i);
        s.made.push_back(made.layer);
    } else {
        const bool fresh = parts.whole() || !s.Layer(parts.group);
        if (fresh) {
            const Scene::At at = s.Layer(made.layer);
            Element group{L"group", {{L"id", s.NewId(kEyes)}, {L"attach", made.layer}}, {}, 0};
            // Hidden and seen through as the layer is.
            for (const wchar_t *name : {L"opacity", L"hidden", L"when"})
                if (const std::wstring *value = at->Find(name)) Put(&group, name, *value);
            parts.group = Get(group, L"id");
            std::wstring *const ids[4] = {&parts.eye, &parts.iris, &parts.skin, &parts.lashes};
            for (int i = 0; i < 4; ++i) {
                if (ids[i] == &parts.iris) continue;
                *ids[i] = s.NewId(kEyeParts[i]);
                group.children.push_back({L"layer", {{L"id", *ids[i]}}, {}, 0});
            }
            at.parent->children.insert(at.parent->children.begin() + at.index + 1, std::move(group));
            parts.iris = L"";
        }
        if (!gaze && !parts.iris.empty()) {
            if (const Scene::At iris = s.Layer(parts.iris)) iris.parent->children.erase(iris.parent->children.begin() + iris.index);
            parts.iris = L"";
        }
        // Over the eye and under the skin, which covers it wherever the lids are.
        if (gaze && parts.iris.empty()) {
            parts.iris = s.NewId(kEyeParts[1]);
            Element iris{L"layer", {{L"id", parts.iris}}, {}, 0};
            const auto add = [&](const wchar_t *shape, const Element *moved, const Element *more) {
                Element e{L"shape", {{L"id", shape}, {L"weight", moved ? L"0.5" : L"1"}}, {}, 0};
                for (const Element *track : {moved, more})
                    if (track) e.children.push_back(*track);
                iris.children.push_back(std::move(e));
            };
            const auto clip = [&](const char *name, const wchar_t *length, const wchar_t *delay, const wchar_t *gap) {
                const std::wstring id = s.NewId(L"clip");
                s.Clips(true)->children.push_back({L"clip", {{L"id", id}, {L"length", length}, {L"delay", delay}, {L"gap", gap}}, {}, 0});
                s.Name(id, i18n::Tr(name));
                return id;
            };
            const std::wstring about = clip("eyes.clip_gaze", kGazeLength, L"0.5", L"0.5-3"), more = clip("eyes.clip_gaze_more", kGazeMoreLength, L"1.7", L"0.3-1.6");
            const std::wstring track = s.NewId(L"track");
            long long n = 0;
            ParseInt(std::wstring_view(track).substr(6), &n);
            const std::wstring second = L"track-" + std::to_wstring(n + 1);
            for (const std::wstring &added : {track, second}) s.Name(added, i18n::Tr("eyes.clip_gaze_more"));
            const Element across = Gaze(about, true, L""), up = Gaze(about, false, L""), moreAcross = Gaze(more, true, track), moreUp = Gaze(more, false, second);
            add(eyemaker::kLookAcross, &across, &moreAcross), add(eyemaker::kLookUp, &up, &moreUp), add(eyemaker::kLookMiddle, nullptr, nullptr);
            const Scene::At skin = s.Layer(parts.skin), eye = s.Layer(parts.eye);
            Element *group = &*s.Layer(parts.group);
            const auto first = std::find_if(group->children.begin(), group->children.end(), IsLayer);
            if (skin) skin.parent->children.insert(skin.parent->children.begin() + skin.index, std::move(iris));
            else if (eye) eye.parent->children.insert(eye.parent->children.begin() + eye.index + 1, std::move(iris));
            else group->children.insert(first, std::move(iris));
        }
        // Placed in the units of the layer's box, as that is now.
        sg::Document now;
        if (!sg::Parse(m.scene.document, sg::Mode::Package, &now, nullptr)) return s.Broken();
        const sg::Size box = scenedrag::Box(now, canvas, made.layer);
        if (box.w <= 0 || box.h <= 0) return Refuse("project.refused.value");
        {
            Element *group = &*s.Layer(parts.group);
            for (const wchar_t *name : {L"x", L"y", L"width", L"height"}) Put(group, name, std::nullopt);
            Frame(s, group, parts, false);
        }
        // In ten-thousandths, as a state keeps them, so that a project opened again has the same.
        parts.width = std::round(box.w * 10000) / 10000, parts.height = std::round(box.h * 10000) / 10000;
        const std::wstring *const pictures[4] = {&made.eye, &made.iris, &made.skin, &made.lashes}, *const rigs[4] = {nullptr, &made.irisRig, &made.skinRig, &made.lashesRig};
        const std::wstring *const ids[4] = {&parts.eye, &parts.iris, &parts.skin, &parts.lashes};
        for (int i = 0; i < 4; ++i) {
            // One the person has taken out stays out.
            if (ids[i]->empty() || !s.Layer(*ids[i])) continue;
            const auto keep = [&](const wchar_t *attribute, const wchar_t *kind, const wchar_t *folder, const std::wstring &pixels) {
                const std::wstring asset = Get(*s.Layer(*ids[i]), attribute);
                if (!asset.empty() && s.Uses(asset) == 1) return s.SetPixels(asset, pixels), asset;
                const std::wstring own = s.AddAsset(kind, folder, pixels);
                Put(&*s.Layer(*ids[i]), attribute, own);
                return own;
            };
            // Small, and nearly all soft edges that have to come out over the layer's picture as if nothing were there:
            // compressed, they would stand out from it in blocks.
            s.Exact(keep(L"source", L"image", L"pictures", *pictures[i]));
            Change(&*s.Layer(*ids[i]), {{L"x", Text(box.w * made.part[0])}, {L"y", Text(box.h * made.part[1])},
                                        {L"width", Text(box.w * (made.part[2] - made.part[0]))}, {L"height", Text(box.h * (made.part[3] - made.part[1]))}});
            if (!rigs[i]) continue;
            const std::wstring rig = keep(L"rig", L"rig", L"rigs", *rigs[i]);
            // Its points lie along the lids: it is never made anew but with the eyes.
            s.meshes[rig].locked = true;
            if (ids[i] == &parts.iris) {
                for (const auto &[shape, name] : {std::pair{eyemaker::kLookAcross, "eyes.look_across"}, std::pair{eyemaker::kLookUp, "eyes.look_up"}, std::pair{eyemaker::kLookMiddle, "eyes.look_middle"}})
                    if (const std::wstring of = rig + L"/" + std::wstring(Scene::kShape) + shape; s.NameOf(of).empty()) s.Name(of, i18n::Tr(name));
                continue;
            }
            auto &list = s.Layer(*ids[i])->children;
            list.erase(std::remove_if(list.begin(), list.end(), [&](const Element &c) {
                return c.name == L"shape" && (Get(c, L"id") == L"left" || Get(c, L"id") == L"right") && std::find(made.shapes.begin(), made.shapes.end(), Get(c, L"id")) == made.shapes.end();
            }), list.end());
            for (size_t eye = 0; eye < made.shapes.size(); ++eye) {
                closing(&*s.Layer(*ids[i]), eye);
                call(rig, eye);
            }
        }
        s.made.push_back(parts.group);
    }
    DropClips(s, looked);
    if (!made.irises.empty()) {
        std::vector<project::Eye> &eyes = s.eyes[made.layer];
        for (size_t i = 0; i < eyes.size() && i < made.irises.size(); ++i)
            if (!eyes[i].iris) eyes[i].iris = made.irises[i];
    }
    parts.count = (int)made.shapes.size();
    parts.style = made.style;
    parts.style.gaze = gaze;
    Moment lines = m;
    lines.eyes = s.eyes;
    parts.from = EyesOfNow(lines, made.layer, gaze);
    parts.repair = made.repair, parts.repairX = made.repairX, parts.repairY = made.repairY;
    s.lids[made.layer] = parts;
    return s.Done();
}

Result FollowEyes(const Moment &m, const Moment &was, const Reaching &reaches) {
    const Result same{std::make_shared<Moment>(m), L"", {}};
    if (std::all_of(m.lids.begin(), m.lids.end(), [](const auto &l) { return l.second.whole(); })) return same;
    Scene s(m), old(was);
    if (!s.ok()) return s.Broken();
    bool changed = false;
    for (const auto &[layer, parts] : m.lids) {
        const Scene::At of = parts.whole() ? Scene::At{} : s.Layer(layer), group = of ? s.Layer(parts.group) : Scene::At{};
        if (!group) continue;
        const Element from = *of;
        Element to = *group;
        const auto motions = [](const Element &e, const auto &is) {
            std::vector<Element> out;
            for (const Element &c : e.children)
                if (IsMotion(c) && is(Get(c, L"property"))) out.push_back(c);
            return out;
        };
        const auto follow = [](std::vector<Element> list) {
            for (Element &c : list)
                if (const std::wstring id = Get(c, L"id"); !id.empty()) Put(&c, L"id", id + kFollows);
            return list;
        };
        const auto text = [](const std::vector<Element> &list) {
            std::string out;
            for (const Element &e : list) out += xml::Write(e);
            return out;
        };
        // Seen as the layer is, once that changes: until then the person may have the eyes otherwise.
        const Scene::At before = old.ok() && was.lids.count(layer) ? old.Layer(layer) : Scene::At{};
        if (before)
            for (const wchar_t *name : {L"opacity", L"hidden", L"when"})
                if (Get(*before, name) != Get(from, name)) Put(&to, name, from.Find(name) ? std::optional(*from.Find(name)) : std::nullopt);
        const auto fades = [](const std::wstring &property) { return property == L"opacity"; };
        if (const auto now = motions(from, fades); before ? text(now) != text(motions(*before, fades)) : !now.empty()) {
            auto &list = to.children;
            list.erase(std::remove_if(list.begin(), list.end(), [&](const Element &c) { return IsMotion(c) && fades(Get(c, L"property")); }), list.end());
            const auto own = follow(now);
            list.insert(list.end(), own.begin(), own.end());
        }
        // Its effects, in their order, before any of the group's own. What spreads light past the outline is the layer's alone.
        std::array<double, 4> part{1, 1, 0, 0};
        if (const auto eyes = m.eyes.find(layer); eyes != m.eyes.end())
            for (const project::Eye &eye : eyes->second) {
                const double w = eye.corners[1].x - eye.corners[0].x;
                const auto take = [&](const project::Eye::Point &p) {
                    part = {std::min(part[0], p.x - 0.2 * w), std::min(part[1], p.y - 0.2 * w), std::max(part[2], p.x + 0.2 * w), std::max(part[3], p.y + 0.2 * w)};
                };
                for (const project::Eye::Point &p : eye.corners) take(p);
                for (const auto *line : {&eye.upper, &eye.lash, &eye.lower})
                    for (const project::Eye::Point &p : *line) take(p);
            }
        std::vector<Element> effects, moves;
        for (const Element &e : from.children) {
            if (!IsEffect(e)) continue;
            const std::wstring type = Get(e, L"type"), id = Get(e, L"id"), mask = Get(e, L"mask");
            if (id.empty() || Get(e, L"hidden") == L"true" || type == L"glow" || type == L"rays" || type == L"blur") continue;
            if (const auto pixels = m.scene.pixels.find(mask); !mask.empty() && pixels != m.scene.pixels.end() && !reaches(pixels->second, part)) continue;
            effects.push_back(e);
            Put(&effects.back(), L"id", id + kFollows);
            for (Element c : follow(motions(from, [&](const std::wstring &property) { return property.compare(0, id.size() + 1, id + L".") == 0; }))) {
                Put(&c, L"property", id + kFollows + Get(c, L"property").substr(id.size()));
                moves.push_back(std::move(c));
            }
        }
        const auto followed = [](const std::wstring &id) { const std::wstring_view end = kFollows; return id.size() > end.size() && id.compare(id.size() - end.size(), end.size(), end) == 0; };
        std::vector<Element> rest;
        for (const Element &c : to.children) {
            const std::wstring property = Get(c, L"property");
            if (IsEffect(c) ? !followed(Get(c, L"id")) : !IsMotion(c) || !followed(property.substr(0, property.find(L'.')))) rest.push_back(c);
        }
        const auto layers = std::find_if(rest.begin(), rest.end(), [](const Element &c) { return IsLayer(c) || IsEffect(c) || IsMotion(c); });
        rest.insert(rest.insert(layers, effects.begin(), effects.end()) + effects.size(), moves.begin(), moves.end());
        to.children = std::move(rest);
        Frame(s, &to, parts, !effects.empty());
        if (xml::Write(to) == xml::Write(*group)) continue;
        *group = std::move(to);
        changed = true;
    }
    return changed ? s.Done() : same;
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
    } else if (!id.mesh.empty()) {
        project::MeshSetup &setup = s.meshes[Get(*s.Layer(id.on), L"rig")];
        (id.mesh == L"finer" ? setup.finer : setup.still) = pixels;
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
    if (keys.size() > sg::kMaxLifeKeys) return Refuse("project.refused.life_keys", sg::kMaxLifeKeys);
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

namespace {

// A label a person gives: printable, on one line, as long as the settings app shows; empty when it is not one.
std::wstring LabelGiven(const std::wstring &given) {
    const std::wstring label(Trim(given));
    if (label.empty() || label.size() > skin::kMaxLabel || std::any_of(label.begin(), label.end(), [](wchar_t c) { return c < 32 || c == 127; })) return {};
    return label;
}
// The value of an option as a condition can name it: a-z, 0-9 and '-'.
bool OptionValue(const std::wstring &v) {
    return !v.empty() && v.size() <= 32 && std::all_of(v.begin(), v.end(), [](wchar_t c) { return (c >= L'a' && c <= L'z') || (c >= L'0' && c <= L'9') || c == L'-'; });
}
// Puts `words`, the label by language, as the <tr> at the head of `e` in place of those there were; the detail
// one had for a language stays with it. False when one is not a language or not a label.
bool PutWords(Element *e, const std::map<std::wstring, std::wstring> &words) {
    std::map<std::wstring, std::wstring> details;
    for (const Element &c : e->children)
        if (c.name == L"tr" && c.Find(L"detail")) details[Get(c, L"lang")] = Get(c, L"detail");
    std::vector<Element> trs;
    for (const wchar_t *lang : {L"zh-Hans", L"zh-Hant", L"en", L"ja"}) {
        const auto it = words.find(lang);
        if (it == words.end() || Trim(it->second).empty()) continue;
        const std::wstring label = LabelGiven(it->second);
        if (label.empty()) return false;
        Element tr{L"tr", {{L"lang", lang}, {L"label", label}}, {}, 0};
        if (const auto d = details.find(lang); d != details.end()) Put(&tr, L"detail", d->second);
        trs.push_back(std::move(tr));
    }
    for (const auto &[lang, label] : words)
        if (!sg::IsLanguage(lang)) return false;
    auto &list = e->children;
    list.erase(std::remove_if(list.begin(), list.end(), [](const Element &c) { return c.name == L"tr"; }), list.end());
    list.insert(list.begin(), trs.begin(), trs.end());
    return true;
}
std::map<std::wstring, std::wstring> WordsOf(const Element &e) {
    std::map<std::wstring, std::wstring> out;
    for (const Element &c : e.children)
        if (c.name == L"tr") out[Get(c, L"lang")] = Get(c, L"label");
    return out;
}

// The settings of a scene being edited, and its groups.
struct SettingList {
    Element *settings = nullptr;
    Element *Find(const std::wstring &id) const {
        if (settings)
            for (Element *e : SettingsIn(*settings))
                if (Get(*e, L"id") == id) return e;
        return nullptr;
    }
    Element *Group(const std::wstring &label) const {
        if (settings)
            for (Element &c : settings->children)
                if (c.name == L"group" && Get(c, L"label") == label) return &c;
        return nullptr;
    }
    // Where a setting goes in `into` (the <settings> or a group) to be the `at`th of its settings, -1 for after
    // the last; at the top, those come before every group.
    size_t Slot(Element *into, int at) const {
        size_t seen = 0, after = std::string::npos;
        for (size_t i = 0; i < into->children.size(); ++i) {
            const Element &c = into->children[i];
            if (into == settings && c.name == L"group") {
                if (after == std::string::npos) after = i;
                break;
            }
            if (!IsSettingElement(c)) continue;
            if (at >= 0 && (int)seen == at) return i;
            ++seen;
            after = i + 1;
        }
        if (after != std::string::npos) return after;
        // None yet: after its words, or at the end.
        size_t i = 0;
        while (i < into->children.size() && into->children[i].name == L"tr") ++i;
        return into == settings ? std::min(i, into->children.size()) : into->children.size();
    }
    // Takes a setting out of where it is.
    Element Take(const std::wstring &id) {
        for (Element *in : {settings}) {
            for (size_t i = 0; i < in->children.size(); ++i) {
                Element &c = in->children[i];
                if (c.name == L"group") {
                    for (size_t j = 0; j < c.children.size(); ++j)
                        if (IsSettingElement(c.children[j]) && Get(c.children[j], L"id") == id) {
                            Element e = std::move(c.children[j]);
                            c.children.erase(c.children.begin() + j);
                            return e;
                        }
                } else if (IsSettingElement(c) && Get(c, L"id") == id) {
                    Element e = std::move(c);
                    in->children.erase(in->children.begin() + i);
                    return e;
                }
            }
        }
        return {};
    }
};

// What "$id" stands for at a setting's default: a switch's value for on or off, else the default itself.
std::wstring LiteralAtDefault(const sg::Setting &s) {
    if (s.base.kind == skin::SettingKind::Toggle && s.base.options.size() == 2) return s.base.fallback == L"on" ? s.base.options[0].value : s.base.options[1].value;
    return s.base.fallback;
}
// Whether a condition holds while the setting it names has `value`.
bool HoldsAt(const std::wstring &when, const std::wstring &value) {
    const bool negate = when.compare(0, 1, L"!") == 0 && when.compare(0, 2, L"!=") != 0;
    const size_t ne = when.find(L"!="), eq = when.find(L'=');
    bool holds = value == L"on";
    if (ne != std::wstring::npos) holds = value != when.substr(ne + 2);
    else if (eq != std::wstring::npos) holds = value == when.substr(eq + 1);
    return negate ? !holds : holds;
}

}  // namespace

Result PutSetting(const Moment &m, const Setting &setting) {
    Scene s(m);
    if (!s.ok()) return s.Broken();
    SettingList list{s.Settings(true)};
    std::wstring id = setting.id;
    if (id.empty()) {
        const std::wstring &kind = setting.kind;
        if (kind != L"number" && kind != L"color" && kind != L"toggle" && kind != L"choice") return Refuse("project.refused.value");
        if (SettingsIn(*list.settings).size() >= sg::kMaxSettings) return Refuse("project.refused.settings_many", sg::kMaxSettings);
        // By chance, so that one taken away does not give its id, and what a person set for it, to the next.
        do id = L"setting-" + RandomHex(4);
        while (list.Find(id));
        Element *into = setting.group.empty() ? list.settings : list.Group(setting.group);
        if (!into) return Refuse("project.refused.gone");
        into->children.insert(into->children.begin() + list.Slot(into, -1), Element{kind, {{L"id", id}}, {}, 0});
    }
    Element *e = list.Find(id);
    if (!e) return Refuse("project.refused.gone");
    if (!setting.kind.empty() && setting.kind != e->name) return Refuse("project.refused.value");
    const std::wstring kind = e->name;
    if (setting.label) {
        const std::wstring label = LabelGiven(*setting.label);
        if (label.empty()) return Refuse("project.refused.setting_name");
        Put(e, L"label", label);
    }
    if (!e->Find(L"label")) return Refuse("project.refused.setting_name");
    if (setting.words && !PutWords(e, *setting.words)) return Refuse("project.refused.setting_name");
    if (kind == L"number") {
        if (setting.min) Put(e, L"min", Text(*setting.min));
        if (setting.max) Put(e, L"max", Text(*setting.max));
        double low = 0, high = 0, v = 0;
        if (!Number(Get(*e, L"min"), &low) || !Number(Get(*e, L"max"), &high) || !(low < high)) return Refuse("project.refused.setting_range");
        if (setting.step || !e->Find(L"step")) Put(e, L"step", Text(setting.step && *setting.step > 0 ? *setting.step : (high - low) / 100));
        if (setting.fallback) Put(e, L"default", *setting.fallback);
        if (!Number(Get(*e, L"default"), &v) || v < low || v > high) return Refuse("project.refused.setting_default");
    } else if (kind == L"choice" && setting.options) {
        if (setting.options->empty() || setting.options->size() > skin::kMaxOptions) return Refuse("project.refused.value");
        std::vector<Element> options;
        std::set<std::wstring> values;
        for (const SettingOption &o : *setting.options) {
            const std::wstring label = LabelGiven(o.label);
            if (label.empty()) return Refuse("project.refused.setting_name");
            if (!OptionValue(o.value) || !values.insert(o.value).second) return Refuse("project.refused.value");
            Element option{L"option", {{L"value", o.value}, {L"label", label}}, {}, 0};
            if (!PutWords(&option, o.words)) return Refuse("project.refused.setting_name");
            options.push_back(std::move(option));
        }
        auto &children = e->children;
        children.erase(std::remove_if(children.begin(), children.end(), [](const Element &c) { return c.name == L"option"; }), children.end());
        children.insert(children.end(), options.begin(), options.end());
        // A default that is no longer one of them is the first.
        if (!values.count(setting.fallback.value_or(Get(*e, L"default")))) Put(e, L"default", setting.options->front().value);
    }
    if (kind != L"number" && setting.fallback) {
        const std::wstring &v = *setting.fallback;
        if (kind == L"toggle" && v != L"on" && v != L"off") return Refuse("project.refused.setting_default");
        if (kind == L"choice" && std::none_of(e->children.begin(), e->children.end(), [&](const Element &o) { return o.name == L"option" && Get(o, L"value") == v; }))
            return Refuse("project.refused.setting_default");
        Put(e, L"default", v);
    }
    if (!e->Find(L"default")) {
        if (kind != L"toggle") return Refuse("project.refused.setting_default");
        Put(e, L"default", L"on");
    }
    if (kind == L"choice" && std::none_of(e->children.begin(), e->children.end(), [](const Element &o) { return o.name == L"option"; })) return Refuse("project.refused.value");
    if (setting.when) {
        const std::wstring named = SettingNamed(*setting.when);
        if (!setting.when->empty() && (named.empty() || named == id || !list.Find(named))) return Refuse("project.refused.value");
        Put(e, L"when", setting.when->empty() ? std::nullopt : setting.when);
    }
    // Attributes in the order the format lists them.
    std::vector<std::pair<std::wstring, std::wstring>> ordered;
    for (const wchar_t *name : {L"id", L"label", L"detail", L"min", L"max", L"step", L"on", L"off", L"default", L"when"})
        if (const std::wstring *v = e->Find(name)) ordered.emplace_back(name, *v);
    e->attributes = std::move(ordered);
    if (!setting.on.empty() || !setting.name.empty()) {
        const Result done = s.Done();
        if (!done) return done;
        const Result placed = PlaceSetting(*done.moment, id, setting.on, setting.name, L"");
        return placed ? Result{placed.moment, L"", {id}} : placed;
    }
    s.made.push_back(id);
    return s.Done();
}

namespace {

// What a motion that follows a number setting, a <drive> or <keys>, comes to where the setting is at its default: what the
// value it moves is once the setting is gone.
std::wstring ComesTo(const sg::Document &d, const Element &motion, const sg::Setting &setting) {
    double v = setting.base.min;
    Number(setting.base.fallback, &v);
    if (motion.name == L"drive") {
        double from = 0, to = 0, low = setting.base.min, high = setting.base.max;
        const std::wstring first = Get(motion, L"from");
        if (const std::wstring *range = motion.Find(L"range")) {
            std::wistringstream words(*range);
            std::wstring a, b;
            if (!(words >> a >> b) || !Number(a, &low) || !Number(b, &high)) return first;
        }
        if (!Number(first, &from) || !Number(Get(motion, L"to"), &to) || low == high) return first;
        return Text(from + (to - from) * std::clamp((v - low) / (high - low), 0.0, 1.0));
    }
    // As scenegraph.h has them, in the order of its Ease.
    static const std::wstring kEases[] = {L"linear", L"smooth", L"in", L"out", L"step", L"bezier", L"auto"};
    sg::Motion keys;
    for (const Element &k : motion.children) {
        sg::Key key;
        key.at = AtOf(k);
        key.value = Get(k, L"value");
        const auto ease = std::find(std::begin(kEases), std::end(kEases), Get(k, L"ease"));
        key.ease = ease == std::end(kEases) ? sg::Ease::Linear : (sg::Ease)(ease - std::begin(kEases));
        key.handles = HandlesOf(k);
        std::wistringstream words(Get(k, L"bezier"));
        for (float &n : key.bezier) {
            std::wstring word;
            double part = 0;
            if (words >> word && Number(word, &part)) n = (float)part;
        }
        keys.keys.push_back(std::move(key));
    }
    if (keys.keys.empty()) return {};
    const std::wstring &first = keys.keys.front().value;
    const std::array<float, 4> comes = sg::KeysValue(d, {}, keys, v, first.rfind(L"#", 0) == 0 ? 4 : 1);
    if (first.rfind(L"#", 0) != 0) return Text(comes[0]);
    const auto byte = [](float c) { return (int)std::lround(std::clamp(c, 0.f, 1.f) * 255); };
    return byte(comes[3]) == 255 ? Format(L"#%02X%02X%02X", byte(comes[0]), byte(comes[1]), byte(comes[2]))
                                 : Format(L"#%02X%02X%02X%02X", byte(comes[0]), byte(comes[1]), byte(comes[2]), byte(comes[3]));
}
bool Follows(const Element &motion, const std::wstring &by) { return (motion.name == L"drive" || motion.name == L"keys") && Get(motion, L"by") == by; }
// An additive track that followed a setting goes on adding what it did at the default: a key of that, on the main timeline.
void Settle(Element *track, const std::wstring &comes) {
    Put(track, L"by", std::nullopt);
    track->children = {{L"key", {{L"at", L"0"}, {L"value", comes}}, {}, 0}};
}

}  // namespace

Result RemoveSetting(const Moment &m, const std::wstring &id) {
    Scene s(m);
    sg::Document d;
    if (!s.ok() || !sg::Parse(m.scene.document, sg::Mode::Package, &d, nullptr)) return s.Broken();
    const sg::Setting *setting = d.FindSetting(id);
    if (!setting) return Refuse("project.refused.gone");
    const std::wstring by = L"$" + id, &value = setting->base.fallback, literal = LiteralAtDefault(*setting);
    for (Element &c : s.root.children) {
        if (c.name == L"settings") {
            // Those shown under it are shown always.
            for (Element *e : SettingsIn(c))
                if (SettingNamed(Get(*e, L"when")) == id) Put(e, L"when", std::nullopt);
            continue;
        }
        // What it drives takes the value it comes to at the default.
        Each(c, [&](Element &e) {
            for (size_t i = 0; i < e.children.size();) {
                Element &motion = e.children[i];
                if (!Follows(motion, by)) {
                    ++i;
                    continue;
                }
                const std::wstring property = Get(motion, L"property"), comes = ComesTo(d, motion, *setting);
                if (Additive(motion)) {
                    Settle(&motion, comes);
                    ++i;
                    continue;
                }
                const size_t dot = property.find(L'.');
                e.children.erase(e.children.begin() + i);
                const auto adds = std::find_if(e.children.begin(), e.children.end(), [&](const Element &k) {
                    return k.name == L"keys" && k.Find(L"id") && Get(k, L"id") + kWeight == property;
                });
                if (adds != e.children.end()) Put(&*adds, L"weight", comes);
                else if (dot == std::wstring::npos) Put(&e, property, comes);
                else if (e.name == L"bone") {
                    for (Element &sway : e.children)
                        if (sway.name == property.substr(0, dot)) Put(&sway, property.substr(dot + 1), comes);
                } else
                    for (Element &fx : e.children)
                        if (IsEffect(fx) && Get(fx, L"id") == property.substr(0, dot)) Put(&fx, property.substr(dot + 1), comes);
            }
        });
        Each(c, [&](Element &e) {
            // What it showed or hid is as it was at the default: shown, or hidden as the eye hides it.
            if (const std::wstring *when = e.Find(L"when"); when && (IsLayer(e) || IsEffect(e)) && SettingNamed(*when) == id) {
                const bool holds = HoldsAt(*when, value);
                Put(&e, L"when", std::nullopt);
                if (!holds) Put(&e, L"hidden", L"true");
            }
            for (auto &[name, written] : e.attributes)
                if (written == by) written = literal;
        });
    }
    SettingList list{s.Settings(true)};
    list.Take(id);
    return s.Done();
}

Result MoveSetting(const Moment &m, const std::wstring &id, const std::wstring &group, int at) {
    Scene s(m);
    if (!s.ok()) return s.Broken();
    SettingList list{s.Settings(false)};
    if (!list.Find(id) || (!group.empty() && !list.Group(group))) return Refuse("project.refused.gone");
    Element e = list.Take(id);
    Element *into = group.empty() ? list.settings : list.Group(group);
    into->children.insert(into->children.begin() + list.Slot(into, at), std::move(e));
    return s.Done();
}

Result PutSettingGroup(const Moment &m, const std::wstring &label, const std::wstring &to,
                       const std::optional<std::map<std::wstring, std::wstring>> &words) {
    Scene s(m);
    if (!s.ok()) return s.Broken();
    SettingList list{s.Settings(true)};
    const std::wstring name = to.empty() ? label : LabelGiven(to);
    if (name.empty()) return Refuse("project.refused.setting_name");
    if (name != label && list.Group(name)) return Refuse("project.refused.group_taken");
    Element *group = nullptr;
    if (label.empty()) {
        list.settings->children.push_back({L"group", {{L"label", name}}, {}, 0});
        group = &list.settings->children.back();
    } else {
        group = list.Group(label);
        if (!group) return Refuse("project.refused.gone");
        Put(group, L"label", name);
    }
    if (words && !PutWords(group, *words)) return Refuse("project.refused.setting_name");
    return s.Done();
}

Result RemoveSettingGroup(const Moment &m, const std::wstring &label) {
    Scene s(m);
    if (!s.ok()) return s.Broken();
    SettingList list{s.Settings(false)};
    Element *group = list.Group(label);
    if (!group) return Refuse("project.refused.gone");
    std::vector<Element> held;
    for (Element &c : group->children)
        if (IsSettingElement(c)) held.push_back(std::move(c));
    list.settings->children.erase(list.settings->children.begin() + (group - list.settings->children.data()));
    list.settings->children.insert(list.settings->children.begin() + list.Slot(list.settings, -1), held.begin(), held.end());
    return s.Done();
}

Result MoveSettingGroup(const Moment &m, const std::wstring &label, int at) {
    Scene s(m);
    if (!s.ok()) return s.Broken();
    SettingList list{s.Settings(false)};
    Element *group = list.Group(label);
    if (!group) return Refuse("project.refused.gone");
    auto &children = list.settings->children;
    Element taken = std::move(*group);
    children.erase(children.begin() + (group - children.data()));
    int seen = 0;
    size_t i = 0;
    for (; i < children.size(); ++i)
        if (children[i].name == L"group" && at >= 0 && seen++ == at) break;
    children.insert(children.begin() + i, std::move(taken));
    return s.Done();
}

namespace {
// The element and attribute a setting's value is put in for property `name` of `on`: a layer's, an effect's, a
// bone's, a bone's sway's ("sway.<name>"), or an additive track's weight, also the camera's. Null when there is none such.
Element *PlaceIn(Scene &s, const std::wstring &on, const std::wstring &name, bool make, std::wstring *attribute) {
    *attribute = name;
    // An additive track's weight, "<track>.weight".
    if (const size_t dot = name.rfind(L'.'); dot != std::wstring::npos && name.substr(dot) == kWeight)
        if (Element *holder = s.Mover(on, false))
            for (Element &c : holder->children)
                if (c.name == L"keys" && Additive(c) && Get(c, L"id") == name.substr(0, dot)) {
                    *attribute = L"weight";
                    return &c;
                }
    if (on.find(L'/') != std::wstring::npos) {
        Element *bone = s.Bone(on, make);
        if (bone && name.compare(0, 5, L"sway.") == 0) {
            *attribute = name.substr(5);
            const auto at = std::find_if(bone->children.begin(), bone->children.end(), [](const Element &e) { return e.name == L"sway"; });
            return at == bone->children.end() ? nullptr : &*at;
        }
        return bone;
    }
    const Scene::At layer = s.Layer(on), at = layer ? layer : s.Effect(on);
    return at ? &*at : nullptr;
}
}  // namespace

Result PlaceSetting(const Moment &m, const std::wstring &id, const std::wstring &on, const std::wstring &name, const std::wstring &show) {
    Scene s(m);
    if (!s.ok()) return s.Broken();
    SettingList list{s.Settings(false)};
    const Element *setting = list.Find(id);
    if (!setting) return Refuse("project.refused.gone");
    if (!name.empty()) {
        std::wstring attribute;
        Element *at = PlaceIn(s, on, name, true, &attribute);
        if (!at) return Refuse("project.refused.gone");
        if (Fixed({{attribute, std::nullopt}}, IsEffect(*at)) || attribute == L"when" || attribute == L"hidden") return Refuse("project.refused.value");
        Put(at, attribute, L"$" + id);
    } else {
        // Shown only while the switch is on or off, or the choice has that option.
        const Scene::At layer = s.Layer(on), at = layer ? layer : s.Effect(on);
        if (!at) return Refuse("project.refused.gone");
        std::wstring when;
        if (setting->name == L"toggle" && (show == L"on" || show == L"off")) when = (show == L"on" ? L"$" : L"!$") + id;
        else if (setting->name == L"choice" &&
                 std::any_of(setting->children.begin(), setting->children.end(), [&](const Element &o) { return o.name == L"option" && Get(o, L"value") == show; }))
            when = L"$" + id + L"=" + show;
        else return Refuse("project.refused.value");
        Put(&*at, L"when", when);
    }
    s.made.push_back(id);
    return s.Done();
}

Result UnplaceSetting(const Moment &m, const std::wstring &id, const std::wstring &on, const std::wstring &name, bool drop) {
    Scene s(m);
    sg::Document d;
    if (!s.ok() || !sg::Parse(m.scene.document, sg::Mode::Package, &d, nullptr)) return s.Broken();
    const sg::Setting *setting = d.FindSetting(id);
    if (!setting) return Refuse("project.refused.gone");
    const std::wstring by = L"$" + id;
    bool found = false;
    if (name.empty()) {
        const Scene::At layer = s.Layer(on), at = layer ? layer : s.Effect(on);
        if (at && SettingNamed(Get(*at, L"when")) == id) Put(&*at, L"when", std::nullopt), found = true;
    } else {
        std::wstring attribute;
        if (Element *at = PlaceIn(s, on, name, false, &attribute); at && Get(*at, attribute.c_str()) == by) Put(at, attribute, LiteralAtDefault(*setting)), found = true;
        // What follows it on that property takes the value it comes to at the default.
        const std::wstring property = on.find(L'/') == std::wstring::npos && s.Effect(on) ? on + L"." + name : name;
        const Scene::At effect = s.Effect(on);
        Element *mover = effect ? effect.parent : s.Mover(on, false);
        for (size_t i = 0; mover && i < mover->children.size(); ++i) {
            Element &motion = mover->children[i];
            if (!Follows(motion, by) || Get(motion, L"property") != property) continue;
            const std::wstring comes = ComesTo(d, motion, *setting);
            if (Additive(motion)) {
                Settle(&motion, comes);
                found = true;
                break;
            }
            mover->children.erase(mover->children.begin() + i);
            // An effect's parameter is the effect's ("<effect>.<name>" on its layer); anything else is where it is put.
            std::wstring attr;
            Element *at = nullptr;
            if (const size_t dot = name.find(L'.'); dot != std::wstring::npos && on.find(L'/') == std::wstring::npos)
                if (const Scene::At fx = s.Effect(name.substr(0, dot))) at = &*fx, attr = name.substr(dot + 1);
            if (!at) at = PlaceIn(s, on, name, false, &attr);
            if (at) Put(at, attr, comes);
            found = true;
            break;
        }
    }
    if (!found) return Refuse("project.refused.gone");
    if (drop && !SettingsTaken(s.root).count(id)) {
        SettingList list{s.Settings(false)};
        list.Take(id);
    }
    return s.Done();
}

scenedraft::State Built(const Moment &m, const sg::OwnSize &own) {
    if (!m.muted.empty()) {
        Moment heard = m;
        heard.scene = *Drawn(std::make_shared<Moment>(m), {});
        heard.muted.clear();
        return Built(heard, own);
    }
    Scene s(m);
    sg::Document d;
    if (!s.ok() || !sg::Parse(m.scene.document, sg::Mode::Package, &d, nullptr)) return m.scene;
    bool any = false;
    Each(s.root, [&](const Element &e) { any = any || ((IsLayer(e) || IsEffect(e)) && e.Find(L"hidden")); });
    s.dropSettings = true;
    if (!any) {
        // Only the settings nothing takes go, if there are any.
        Element tidy = s.root;
        DropUnusedSettings(tidy);
        if (xml::Write(tidy) == xml::Write(s.root)) return m.scene;
        const Result done = s.Done();
        return done ? done.moment->scene : m.scene;
    }

    // What something that is seen is attached to stays, with its bones and what moves it, and is not drawn; and so does what
    // that is in or attached to.
    std::set<std::wstring> carries;
    {
        std::map<std::wstring, std::pair<const Element *, std::wstring>> all;  // each layer, and the group it is in
        std::vector<std::wstring> seen;
        const std::function<void(const Element &, const std::wstring &, bool)> walk = [&](const Element &in, const std::wstring &parent, bool hidden) {
            for (const Element &c : in.children) {
                if (!IsLayer(c)) continue;
                const std::wstring id = Get(c, L"id");
                all[id] = {&c, parent};
                const bool gone = hidden || c.Find(L"hidden");
                if (!gone) seen.push_back(id);
                walk(c, id, gone);
            }
        };
        walk(s.root, L"", false);
        const std::function<void(const std::wstring &)> on = [&](const std::wstring &id) {
            for (std::wstring at = id; !at.empty(); at = all.at(at).second)
                if (const std::wstring host = HostOf(*all.at(at).first); !host.empty() && all.count(host) && carries.insert(host).second) on(host);
        };
        for (const std::wstring &id : seen) on(id);
    }
    const std::function<bool(const Element &)> carrying = [&](const Element &e) {
        return IsLayer(e) && (carries.count(Get(e, L"id")) > 0 || std::any_of(e.children.begin(), e.children.end(), carrying));
    };
    const sg::Frame rest = sg::AtRest(d);
    const std::vector<sg::Place> places = sg::Places(rest, own, sg::StageOn(d, d.width, d.height, {}));
    // The last thing chance moves: what is before it keeps its number.
    size_t numbered = 0;
    {
        size_t n = 0;
        const std::function<void(const Element &)> walk = [&](const Element &e) {
            ++n;
            for (const Element &c : e.children) {
                // A bone's motions, and a shape's, are drawn by its layer's number.
                const bool bone = c.name == L"bone" || c.name == L"shape";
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
        // One that is attached to a layer takes no room where it is, as one that fills it does not.
        if (c.Find(L"attach")) {
            for (const wchar_t *name : {L"x", L"y", L"width", L"height", L"anchor", L"fit"}) Put(&stand, name, std::nullopt);
            Put(&stand, L"full", L"true");
            return stand;
        }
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
    // One that carries something (`carries`): itself where it is, with all that moves it and nothing to be seen of it.
    const std::function<Element(const Element &)> carrier = [&](const Element &c) {
        Element e{c.name, c.attributes, {}, 0};
        for (const wchar_t *name : {L"hidden", L"mask", L"blend"}) Put(&e, name, std::nullopt);
        Put(&e, L"opacity", L"0");
        // Its effects go with what moves them, and what moves its opacity with the weights of that.
        std::set<std::wstring> gone;
        for (const Element &in : c.children)
            if (IsEffect(in) || (IsMotion(in) && Get(in, L"property") == L"opacity" && in.Find(L"id"))) gone.insert(Get(in, L"id"));
        for (const Element &in : c.children) {
            const std::wstring property = IsMotion(in) ? Get(in, L"property") : L"";
            if (IsLayer(in)) e.children.push_back(carrying(in) ? carrier(in) : standFor(in));
            else if (!IsEffect(in) && property != L"opacity" && (property.find(L'.') == std::wstring::npos || !gone.count(property.substr(0, property.find(L'.')))))
                e.children.push_back(in);
        }
        return e;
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
            if (carrying(c)) {
                c = carrier(c);
                ++i;
                continue;
            }
            const bool room = group && Get(c, L"full") != L"true" && !c.Find(L"attach"), counts = number < numbered;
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

Result Replace(const Moment &m, const std::wstring &asset, const std::wstring &pixels, const scenedrag::Canvas &canvas, sg::Size size) {
    Scene s(m);
    if (!s.ok()) return s.Broken();
    if (!s.HasAsset(asset)) return Refuse("project.refused.gone");
    if (s.IsAsset(asset, L"rig")) return Refuse("project.refused.value");
    s.SetPixels(asset, pixels);
    const Result done = s.Done();
    if (!done || !(canvas.width > 0) || !(size.w > 0 && size.h > 0)) return done;
    sg::Document before, now;
    if (!sg::Parse(m.scene.document, sg::Mode::Package, &before, nullptr) || !sg::Parse(done.moment->scene.document, sg::Mode::Package, &now, nullptr)) return s.Broken();
    scenedrag::Canvas after = canvas;
    after.own = [&](const sg::Placed &p) { return p.source == asset ? size : canvas.own ? canvas.own(p) : sg::Size{}; };
    sg::Document kept = now;
    if (const scenedrag::Refusal why = scenedrag::Follow(&kept, before, after, canvas.own); why != scenedrag::Refusal::None) return Refuse(why);
    Scene placed(*done.moment);
    if (!placed.ok() || !PutPlaces(placed, kept, now, [](const sg::Node &) { return true; })) return placed.Broken();
    return placed.Done();
}

Result RemoveAsset(const Moment &m, const std::wstring &asset, const scenedrag::Canvas &canvas) {
    std::set<std::wstring> going;
    {
        const Scene s(m);
        Each(s.root, [&](const Element &e) {
            if (e.name == L"layer" && (Get(e, L"source") == asset || Get(e, L"rig") == asset)) going.insert(Get(e, L"id"));
        });
    }
    const Result loose = Loosen(m, [&](const Element &e) { return going.count(HostOf(e)) > 0; }, canvas);
    if (!loose) return loose;
    Scene s(*loose.moment);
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
            list.erase(std::remove_if(list.begin(), list.end(), [](const Element &c) { return c.name == L"bone" || c.name == L"shape"; }), list.end());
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
    // What is attached is in the units of what it is attached to.
    const std::function<bool(const sg::Node &)> concerned = [&](const sg::Node &n) {
        return n.Find(L"attach") || std::find(drag.ids.begin(), drag.ids.end(), n.id) != drag.ids.end() || std::any_of(n.children.begin(), n.children.end(), concerned);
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
                if (!motion || to.property != from.property || to.kind != from.kind) continue;
                // A key made where the drag set the property at a moment (scenedrag::Drag::at): the one at a time the
                // keys there were did not have.
                if (to.keys.size() == from.keys.size() + 1 && to.keys.size() == motion->children.size() + 1) {
                    size_t made = 0;
                    while (made < from.keys.size() && std::abs(to.keys[made].at - from.keys[made].at) < 1e-9) ++made;
                    Element key{L"key", {{L"at", Text(to.keys[made].at)}, {L"value", to.keys[made].value}}, {}, 0};
                    const auto &handles = to.keys[made].handles;
                    SetEase(&key, handles ? L"bezier" : L"auto", L"", handles ? HandlesText(*handles) : L"");
                    motion->children.insert(motion->children.begin() + made, std::move(key));
                }
                // Where an earlier step of the gesture made one, it can have made the one that closes the loop with it
                // (LoopsKept), which stays; any other that this step does not make goes back.
                if (to.keys.size() < from.keys.size() && from.keys.size() == motion->children.size()) {
                    const std::optional<Loop> loop = LoopOf(s, *motion);
                    const bool closes = to.keys.size() > 1 && loop && Closed(*motion, *loop) && std::abs(to.keys.back().at - loop->length) > kKeyApart;
                    auto &keys = motion->children;
                    const auto last = keys.end() - (closes ? 1 : 0);
                    if ((size_t)(last - keys.begin()) > to.keys.size())
                        keys.erase(std::remove_if(keys.begin(), last, [&](const Element &k) {
                            return std::none_of(to.keys.begin(), to.keys.end(), [&](const sg::Key &t) { return std::abs(t.at - AtOf(k)) < 1e-9; });
                        }), last);
                } else if (to.keys.size() != from.keys.size() && to.keys.size() != motion->children.size()) {
                    continue;
                }
                if (to.amplitude != from.amplitude) Put(&*motion, L"amplitude", to.amplitude);
                if (to.kind == sg::MotionKind::Drive) {
                    Put(&*motion, L"from", to.from);
                    Put(&*motion, L"to", to.to);
                }
                for (size_t k = 0; k < to.keys.size() && k < motion->children.size(); ++k) {
                    Put(&motion->children[k], L"value", to.keys[k].value);
                    if (const auto &handles = to.keys[k].handles; handles && handles != HandlesOf(motion->children[k])) Put(&motion->children[k], L"handles", HandlesText(*handles));
                }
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
// {lang: label, ...}
std::map<std::wstring, std::wstring> WordsOf(const json::Value &v) {
    std::map<std::wstring, std::wstring> out;
    for (const auto &[lang, label] : v.Members()) out[lang] = label.Str();
    return out;
}
// A setting as the page sends it (Apply): what it leaves out stays as it is.
Setting SettingOf(const json::Value &v) {
    Setting s;
    s.id = v[L"id"].Str();
    s.kind = v[L"kind"].Str();
    if (v[L"label"].IsString()) s.label = v[L"label"].Str();
    s.fallback = ValueOf(v[L"default"]);
    for (const auto &[name, to] : {std::pair{L"min", &s.min}, std::pair{L"max", &s.max}, std::pair{L"step", &s.step}})
        if (v[name].IsNumber()) *to = v[name].Num();
    if (v[L"words"].IsObject()) s.words = WordsOf(v[L"words"]);
    if (v[L"options"].IsArray()) {
        s.options.emplace();
        for (const json::Value &o : v[L"options"].Items()) s.options->push_back({o[L"value"].Str(), o[L"label"].Str(), WordsOf(o[L"words"])});
    }
    // Null or empty for always shown; left out, as it is.
    if (v.Members().find(L"when") != v.Members().end()) s.when = v[L"when"].Str();
    s.group = v[L"group"].Str();
    s.on = v[L"on"].Str();
    s.name = v[L"name"].Str();
    return s;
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
double NumberOr(const json::Value &v, double otherwise) { return v.IsNumber() ? v.Num() : otherwise; }
// A track as the page names it: {id, property, track}, `track` the id of an additive one.
Track TrackOf(const json::Value &v) { return {v[L"id"].Str(), v[L"property"].Str(), v[L"track"].Str()}; }
KeyAt KeyOf(const json::Value &v) { return {NumberOr(v[L"at"], std::nan("")), ValueOf(v[L"value"]), v[L"ease"].Str(), v[L"bezier"].Str(), v[L"handles"].Str()}; }
// Where keys are: a number, or several.
std::vector<double> Ats(const json::Value &v) {
    if (v.IsNumber()) return {v.Num()};
    std::vector<double> out;
    for (const json::Value &a : v.Items()) out.push_back(NumberOr(a, std::nan("")));
    return out;
}
std::vector<Keys> KeysOf(const json::Value &v) {
    std::vector<Keys> out;
    for (const json::Value &k : v.Items()) out.push_back({TrackOf(k), Ats(k[L"at"])});
    return out;
}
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
            // What weighs a shape, as a bone "shape:<id>".
            for (const Element &b : e.children) {
                if (b.name != L"shape") continue;
                w.BeginObject().Member(L"id", std::wstring(Scene::kShape) + Get(b, L"id")).Key(L"values").BeginObject();
                for (const auto &[name, value] : b.attributes)
                    if (name != L"id") w.Member(name, value);
                w.EndObject().Member(L"sways", false);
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
    const auto write = [&](const sg::AttributeInfo &a) {
        w.BeginObject().Member(L"name", a.name).Member(L"type", a.type);
        if (a.high > a.low) w.Member(L"min", a.low).Member(L"max", a.high).Member(L"step", StepOf(a));
        if (!a.words.empty()) {
            w.Key(L"words").BeginArray();
            for (const std::wstring &word : a.words) w.String(word);
            w.EndArray();
        }
        w.Member(L"default", a.fallback).Member(L"moves", a.animated).EndObject();
    };
    for (const sg::AttributeInfo &a : table) if (a.element == element) write(a);
    if (!element.compare(0, 7, L"effect ")) {  // and what every effect takes, after its own
        for (const sg::AttributeInfo &a : table) if (a.element == L"effect") write(a);
    }
    w.EndArray();
}

// Where a setting is used: `on` (a layer, an effect, "<layer>/<bone>", "" for the camera, a clip's id) takes its value
// as `name` ("value"), follows it with a motion on property `name` ("drive"), or is shown while it is `show` ("show":
// "on", "off", an option's value, or one after "!" for any but that); a clip follows it ("clip").
struct Use {
    std::wstring setting, on, name, how, show;
};
void UsesOf(const Element &e, const std::wstring &on, const std::wstring &prefix, std::vector<Use> *out) {
    for (const auto &[name, value] : e.attributes) {
        const std::wstring named = SettingNamed(value);
        if (named.empty()) continue;
        if (name == L"when") {
            const size_t ne = value.find(L"!="), eq = value.find(L'=');
            const std::wstring show = ne != std::wstring::npos ? L"!" + value.substr(ne + 2) : eq != std::wstring::npos ? value.substr(eq + 1) : value[0] == L'!' ? L"off" : L"on";
            out->push_back({named, on, L"", L"show", show});
        } else if (e.name == L"keys" && name == L"weight") {
            out->push_back({named, on, Get(e, L"id") + kWeight, L"value", L""});
        } else if (IsMotion(e)) {
            out->push_back({named, on, Get(e, L"property"), L"drive", L""});
        } else if (e.name == L"clip") {
            out->push_back({named, Get(e, L"id"), L"", L"clip", L""});
        } else {
            out->push_back({named, on, prefix + name, L"value", L""});
        }
    }
}
void UsesUnder(const Element &e, const std::wstring &layer, std::vector<Use> *out) {
    for (const Element &c : e.children) {
        if (c.name == L"settings" || c.name == L"assets") continue;
        if (IsLayer(c)) {
            UsesOf(c, Get(c, L"id"), L"", out);
            UsesUnder(c, Get(c, L"id"), out);
        } else if (IsEffect(c)) {
            UsesOf(c, Get(c, L"id"), L"", out);
        } else if (IsMotion(c)) {
            UsesOf(c, layer, L"", out);
        } else if (c.name == L"bone" || c.name == L"shape") {
            const std::wstring on = layer + L"/" + Get(c, L"id");
            UsesOf(c, on, L"", out);
            for (const Element &in : c.children) UsesOf(in, on, IsMotion(in) ? L"" : in.name + L".", out);
        } else if (c.name == L"camera" || c.name == L"clips") {
            for (const Element &in : c.children) UsesOf(in, L"", L"", out);
        }
    }
}
const wchar_t *KindOf(const sg::Setting &s) {
    if (s.image) return L"image";
    switch (s.base.kind) {
    case skin::SettingKind::Number: return L"number";
    case skin::SettingKind::Color: return L"color";
    case skin::SettingKind::Colors: return L"colors";
    case skin::SettingKind::Toggle: return L"toggle";
    default: return L"choice";
    }
}
void WriteWords(json::Writer &w, const sg::Translations &words) {
    w.Key(L"words").BeginObject();
    for (const auto &[lang, said] : words) w.Member(lang, said.label);
    w.EndObject();
}
// `settings`, in the order the settings app shows them, each with its words, group, condition, range, options, the
// places that use it and whether the theme built keeps it (`used`); and `settingGroups`, every group in its order.
void WriteSettings(json::Writer &w, const sg::Document &d) {
    std::vector<Use> uses;
    UsesUnder(d.xml, L"", &uses);
    const std::set<std::wstring> taken = SettingsTaken(d.xml);
    w.Key(L"settings").BeginArray();
    for (const sg::Setting &s : d.settings) {
        w.BeginObject().Member(L"id", s.base.id).Member(L"kind", KindOf(s)).Member(L"label", s.base.label).Member(L"default", s.base.fallback);
        WriteWords(w, s.words);
        w.Member(L"group", s.group).Member(L"when", s.when).Member(L"used", taken.count(s.base.id) > 0);
        if (s.base.kind == skin::SettingKind::Number && !s.image) w.Member(L"min", s.base.min).Member(L"max", s.base.max).Member(L"step", s.base.step);
        if (s.base.kind == skin::SettingKind::Choice && !s.image) {
            w.Key(L"options").BeginArray();
            for (const skin::Option &o : s.base.options) {
                w.BeginObject().Member(L"value", o.value).Member(L"label", o.label);
                const auto it = s.optionWords.find(o.value);
                WriteWords(w, it == s.optionWords.end() ? sg::Translations{} : it->second);
                w.EndObject();
            }
            w.EndArray();
        }
        w.Key(L"places").BeginArray();
        for (const Use &u : uses)
            if (u.setting == s.base.id) w.BeginObject().Member(L"on", u.on).Member(L"name", u.name).Member(L"how", u.how).Member(L"show", u.show).EndObject();
        w.EndArray().EndObject();
    }
    w.EndArray().Key(L"settingGroups").BeginArray();
    for (const Element &c : d.xml.children)
        if (c.name == L"settings")
            for (const Element &g : c.children)
                if (g.name == L"group") {
                    w.BeginObject().Member(L"label", Get(g, L"label")).Key(L"words").BeginObject();
                    for (const auto &[lang, label] : WordsOf(g)) w.Member(lang, label);
                    w.EndObject().EndObject();
                }
    w.EndArray();
}

}  // namespace

void WriteEye(json::Writer &w, const project::Eye &eye) {
    const auto point = [&](const project::Eye::Point &p) { w.BeginArray().Number(p.x).Number(p.y).EndArray(); };
    w.BeginObject().Key(L"box").BeginArray();
    for (double v : eye.box) w.Number(v);
    w.EndArray().Key(L"corners").BeginArray();
    for (const project::Eye::Point &p : eye.corners) point(p);
    w.EndArray();
    for (const auto &[name, points] : {std::pair{L"upper", &eye.upper}, std::pair{L"lash", &eye.lash}, std::pair{L"lower", &eye.lower}}) {
        w.Key(name).BeginArray();
        for (const project::Eye::Point &p : *points) point(p);
        w.EndArray();
    }
    if (eye.iris) {
        w.Key(L"iris").BeginArray();
        for (const project::Eye::Point &p : {eye.iris->middle, eye.iris->side, eye.iris->under}) point(p);
        w.EndArray();
    }
    w.EndObject();
}

bool EyesFrom(const json::Value &v, std::vector<project::Eye> *out) {
    out->clear();
    if (!v.IsArray() || v.size() > project::kMostEyes) return false;
    const auto number = [](const json::Value &n, double *to) {
        *to = n.Num(std::nan(""));
        return n.IsNumber() && std::isfinite(*to);
    };
    const auto point = [&](const json::Value &p, project::Eye::Point *to) { return p.size() == 2 && number(p[0], &to->x) && number(p[1], &to->y); };
    for (const json::Value &e : v.Items()) {
        project::Eye eye;
        bool ok = e[L"box"].size() == 4 && e[L"corners"].size() == 2;
        for (size_t i = 0; ok && i < 4; ++i) ok = number(e[L"box"][i], &eye.box[i]);
        for (size_t i = 0; ok && i < 2; ++i) ok = point(e[L"corners"][i], &eye.corners[i]);
        for (const auto &[name, points] : {std::pair{L"upper", &eye.upper}, std::pair{L"lash", &eye.lash}, std::pair{L"lower", &eye.lower}}) {
            ok = ok && e[name].size() == (size_t)project::Eye::kPoints;
            for (size_t i = 0; ok && i < points->size(); ++i) ok = point(e[name][i], &(*points)[i]);
        }
        if (const json::Value &iris = e[L"iris"]; !iris.IsNull()) {
            project::Eye::Iris &to = eye.iris.emplace();
            ok = ok && iris.size() == 3 && point(iris[0], &to.middle) && point(iris[1], &to.side) && point(iris[2], &to.under);
        }
        if (!ok) return false;
        out->push_back(eye);
    }
    return true;
}

// add {kind: fill|group|particles, parent, at} with {color} or {preset}; remove {ids}; duplicate {id}; move {ids, parent, at}, either with
// {over} in place of {parent, at}: directly over that item of the theme's stack, "" for the background; group {ids}; ungroup {id}; set {id, values}; rename {id, name};
// effectAdd {id, type, at, values}; effectRemove {effect}; effectMove {effect, at}; effectSet {effect,
// values}; motionAdd {id, motion}; motionSet {id, at, motion}; motionRemove {id, at}; maskAdd {id, width,
// height, fill} or with {area, edge} in place of {fill} (AreaOf); maskFill {asset, width, height, fill}; assetRemove
// {asset}; wear {id, width, height, bytes}: base64, see Worn; setting {id, kind: number|color|toggle|choice, label,
// words: {lang: label}, min, max, step, default, options: [{value, label, words}], when, group, on, name}, a new one
// without an `id`, and what an existing one leaves out stays; settingRemove {id}; settingMove {id, group, at};
// settingGroup {label, to, words}; settingGroupRemove {label}; settingGroupMove {label, at}; settingPlace {id, on,
// name, show}; settingUnplace {id, on, name, drop}; drag {ids, from, to, free}; size
// {id, handle, from, to, keep, middle, free}; turn {id, from, to, step, free}. In `values` null puts a value
// back to what it is unwritten. A motion is {kind, property, ...its attributes, keys: [{at, value, ease}]};
// without an `id` it is the camera's, and a name is the scene's; with "<layer>/<bone>" it is a bone's, as is boneSet's
// {id, values}. The last three are the pointer's: from where
// it was pressed to where it is, each [x, y] in fractions of the picture (scenedrag::Drag has the rest).
//
// Keyframes. A track is {id, property, track}: `id` its layer's, "<layer>/<bone>" or "" for the camera, `track` an
// additive one's own id. keySet {...track, at, value, ease, bezier, handles}; keyRemove {...track, at: one or several};
// keysMove {keys: [{...track, at: [...]}], shift, scale, pivot, value}, reckoned from the scene when the gesture began
// as a drag is; keysEase {keys, ease, bezier, handles}; trackClip {...track, clip, fit}; trackAdd {id, property, weight, clip,
// keys: [{at, value, ease}]}; trackSet {...track, values: {weight, smoothing}}; trackRemove {...track}; clipAdd {values};
// clipSet {clip, values, fit}; clipRemove {clip, fit}; sceneLength {length, fit}; sceneStill {still}; bake {id, property}. rename takes a
// clip's id too.
//
// eyesSet {id, eyes}: a layer's eyes, as WriteEye writes them.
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
    if (what == L"remove") return Remove(m, Ids(v[L"ids"]), with.canvas);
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
    if (what == L"physicsSet") return SetPhysics(m, id, ValuesOf(v[L"values"]), v[L"name"].Str(), with.canvas);
    if (what == L"physicsRemove") return RemovePhysics(m, id, v[L"keep"].Bool());
    if (what == L"meshSet") return SetMesh(m, id, ValuesOf(v[L"values"]));
    if (what == L"eyesSet") {
        std::vector<project::Eye> eyes;
        if (!EyesFrom(v[L"eyes"], &eyes)) return Refuse("project.refused.value");
        return SetEyes(m, id, std::move(eyes));
    }
    if (what == L"motionAdd") return AddMotion(m, id, MotionOf(v[L"motion"]));
    if (what == L"motionSet") return SetMotion(m, id, at, MotionOf(v[L"motion"]));
    if (what == L"motionRemove") return RemoveMotion(m, id, at);
    if (what == L"keySet") return SetKey(m, TrackOf(v), KeyOf(v));
    if (what == L"keyRemove") return RemoveKeys(m, TrackOf(v), Ats(v[L"at"]));
    if (what == L"keysMove")
        return MoveKeys(m, with.before ? *with.before : m, KeysOf(v[L"keys"]),
                        {NumberOr(v[L"shift"], 0), NumberOr(v[L"scale"], 1), NumberOr(v[L"pivot"], 0), NumberOr(v[L"value"], 0)});
    if (what == L"keysEase") return EaseKeys(m, KeysOf(v[L"keys"]), v[L"ease"].Str(), v[L"bezier"].Str(), v[L"handles"].Str());
    if (what == L"trackClip") return PutInClip(m, TrackOf(v), v[L"clip"].Str(), v[L"fit"].Bool());
    if (what == L"trackAdd") {
        std::vector<KeyAt> keys;
        for (const json::Value &k : v[L"keys"].Items()) keys.push_back(KeyOf(k));
        return AddTrack(m, {id, v[L"property"].Str(), L""}, ValueOf(v[L"weight"]).value_or(L""), keys, v[L"clip"].Str(), v[L"name"].Str());
    }
    if (what == L"trackMute") return MuteTracks(m, Ids(v[L"tracks"]), v[L"muted"].Bool());
    if (what == L"trackSet") return SetTrack(m, TrackOf(v), ValuesOf(v[L"values"]));
    if (what == L"trackRemove") return RemoveTrack(m, TrackOf(v));
    if (what == L"clipAdd") return AddClip(m, ValuesOf(v[L"values"]));
    if (what == L"clipSet") return SetClip(m, v[L"clip"].Str(), ValuesOf(v[L"values"]), v[L"fit"].Bool());
    if (what == L"clipRemove") return RemoveClip(m, v[L"clip"].Str(), v[L"fit"].Bool());
    if (what == L"sceneLength") return SetLength(m, NumberOr(v[L"length"], std::nan("")), v[L"fit"].Bool());
    if (what == L"sceneStill") return SetStill(m, NumberOr(v[L"still"], std::nan("")));
    if (what == L"bake") {
        Baking how{std::nullopt, v[L"clip"].Bool(), v[L"name"].Str()};
        if (v[L"add"].IsBool()) how.add = v[L"add"].Bool();
        return Bake(m, id, v[L"property"].Str(), how, with.canvas);
    }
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
    if (what == L"setting") return PutSetting(m, SettingOf(v));
    if (what == L"settingRemove") return RemoveSetting(m, id);
    if (what == L"settingMove") return MoveSetting(m, id, v[L"group"].Str(), at);
    if (what == L"settingGroup") return PutSettingGroup(m, v[L"label"].Str(), v[L"to"].Str(), v[L"words"].IsObject() ? std::optional(WordsOf(v[L"words"])) : std::nullopt);
    if (what == L"settingGroupRemove") return RemoveSettingGroup(m, v[L"label"].Str());
    if (what == L"settingGroupMove") return MoveSettingGroup(m, v[L"label"].Str(), at);
    if (what == L"settingPlace") return PlaceSetting(m, id, v[L"on"].Str(), v[L"name"].Str(), v[L"show"].Str());
    if (what == L"settingUnplace") return UnplaceSetting(m, id, v[L"on"].Str(), v[L"name"].Str(), v[L"drop"].Bool());
    if (what == L"assetRemove") return RemoveAsset(m, asset, with.canvas);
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
        if (v[L"at"].IsNumber()) drag.at = std::max(0.0, v[L"at"].Num());
        if (const json::Value &along = v[L"along"]; along[L"at"].IsNumber()) {
            drag.by = along[L"by"].Str();
            drag.byAt = along[L"at"].Num();
        }
        for (const json::Value &onto : v[L"onto"].Items()) drag.onto.push_back({onto[L"id"].Str(), onto[L"property"].Str(), onto[L"track"].Str(), NumberOr(onto[L"weight"], 1)});
        return Drag(m, with.before ? *with.before : m, with.canvas, drag);
    }
    ALOG(L"project: the page asked for an edit there is not: %s", what.c_str());
    return Refuse("project.refused.value");
}

void Write(json::Writer &w, const Moment &m, const SizeOf &size) {
    sg::Document d;
    if (!sg::Parse(m.scene.document, sg::Mode::Package, &d, nullptr)) return;
    w.Member(L"name", d.name).Member(L"width", d.width).Member(L"height", d.height).Member(L"length", d.length).Member(L"still", d.still);
    w.Key(L"clips").BeginArray();
    for (const Element &e : d.xml.children)
        for (const Element &c : e.children) {
            if (e.name != L"clips") continue;
            const std::wstring clip = Get(c, L"id");
            const auto named = m.names.find(clip);
            w.BeginObject().Member(L"id", clip).Member(L"name", named == m.names.end() ? std::wstring() : named->second);
            for (const auto &[name, value] : c.attributes)
                if (name != L"id") w.Member(name, value);
            w.EndObject();
        }
    w.EndArray();
    // Of the additive tracks, those the person has named or muted.
    w.Key(L"tracks").BeginObject();
    std::set<std::wstring> told{L""};
    Each(d.xml, [&](const Element &e) {
        const std::wstring track = e.name == L"keys" ? Get(e, L"id") : L"";
        const auto named = m.names.find(track);
        if ((named == m.names.end() && !m.muted.count(track)) || !told.insert(track).second) return;
        w.Key(track).BeginObject().Member(L"name", named == m.names.end() ? std::wstring() : named->second).Member(L"muted", m.muted.count(track) > 0).EndObject();
    });
    w.EndObject();
    w.Key(L"physics").BeginObject();
    if (!m.physics.empty()) {
        Scene s(m);
        for (const auto &[bone, p] : m.physics) {
            w.Key(bone).BeginObject().Member(L"stiffness", p.stiffness).Member(L"air", p.air).Member(L"gravity", p.gravity);
            w.Member(L"inertia", p.inertia).Member(L"wind", p.wind).Member(L"old", p.old).Member(L"changed", MadeNow(s, p.tracks) != p.made);
            w.Key(L"tracks").BeginArray();
            for (const std::wstring &id : p.tracks) w.String(id);
            w.EndArray();
            for (const auto &[name, list] : {std::pair{L"loose", &p.loose}, std::pair{L"left", &p.left}}) {
                w.Key(name).BeginArray();
                for (const auto &[on, property] : *list) w.BeginObject().Member(L"id", on).Member(L"property", property).EndObject();
                w.EndArray();
            }
            w.EndObject();
        }
    }
    w.EndObject();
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
        if (a.kind == sg::AssetKind::Rig) {
            // How its mesh is made, and how far the effects of a layer it bends push that layer's picture out first, in
            // parts of the layer's height (rigedit::MarginOf).
            const auto setup = m.meshes.find(a.id);
            const project::MeshSetup mesh = setup == m.meshes.end() ? project::MeshSetup{} : setup->second;
            double effects = 0;
            const std::function<void(const std::vector<sg::Node> &)> walk = [&](const std::vector<sg::Node> &nodes) {
                for (const sg::Node &n : nodes) {
                    if (const std::wstring *rig = n.Find(L"rig"); rig && *rig == a.id) effects = std::max(effects, rigedit::MarginOf(d, n));
                    walk(n.children);
                }
            };
            walk(d.nodes);
            w.Key(L"mesh").BeginObject().Member(L"detail", mesh.detail).Member(L"margin", mesh.margin).Member(L"finer", mesh.finer).Member(L"still", mesh.still);
            w.Member(L"locked", mesh.locked);
            w.Member(L"effects", effects).EndObject();
        }
        w.EndObject();
    }
    w.EndArray();
    w.Key(L"eyes").BeginObject();
    for (const auto &[layer, eyes] : m.eyes) {
        w.Key(layer).BeginArray();
        for (const project::Eye &eye : eyes) WriteEye(w, eye);
        w.EndArray();
    }
    w.EndObject();
    // What closes them: the layers, or shapes of the layer's own rig; `old` once the picture or a line is another.
    w.Key(L"lids").BeginObject();
    for (const auto &[layer, parts] : m.lids) {
        w.Key(layer).BeginObject().Member(L"whole", parts.whole()).Member(L"group", parts.group).Member(L"old", parts.from != EyesOfNow(m, layer, parts.style.gaze));
        w.Member(L"closed", parts.style.closed).Member(L"thickness", parts.style.thickness).Member(L"curve", parts.style.curve).Member(L"strands", parts.style.strands);
        w.Member(L"gaze", parts.style.gaze).Member(L"reach", parts.style.reach);
        w.Member(L"repaired", !parts.repair.empty()).EndObject();
    }
    w.EndObject();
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
    WriteSettings(w, d);
}

void WriteCatalog(json::Writer &w) {
    const auto table = sg::AttributeTable();
    w.Key(L"layers").BeginObject();
    for (const wchar_t *element : {L"node", L"layer", L"fill", L"particles", L"bone", L"sway", L"shape"}) {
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
    w.Member(L"motions", (int)sg::kMaxMotionsPerNode).Member(L"keys", (int)sg::kMaxKeys).Member(L"allKeys", (int)sg::kMaxAllKeys);
    w.Member(L"clips", (int)sg::kMaxClips).Member(L"worn", (int)sg::kMaxParticleSources).Member(L"lifeKeys", (int)sg::kMaxLifeKeys).EndObject();
}

}  // namespace app::sceneedit
