#include "presetstore.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cwchar>
#include <initializer_list>
#include <map>
#include <set>
#include <tuple>

#include "animelogon/image.h"
#include "animelogon/log.h"
#include "animelogon/paths.h"
#include "animelogon/scenegraph.h"
#include "animelogon/secure.h"
#include "animelogon/sha256.h"
#include "animelogon/text.h"
#include "base64.h"
#include "projectfolder.h"

using namespace animelogon;

namespace app::presets {

namespace sg = animelogon::scenegraph;
using animelogon::xml::Element;

namespace {

constexpr const wchar_t *kWords[] = {L"effect", L"particles", L"sway", L"physics", L"camera"};
// The whole of a picture as it is, with what a PNG adds to it; and that in base64, the longest value of a file.
constexpr size_t kMaxPng = (size_t)kMaxPictureSide * kMaxPictureSide * 4 + 64 * 1024;
constexpr size_t kMaxValue = (kMaxPng + 2) / 3 * 4;

template <class List, class Goes>
void Drop(List *list, const Goes &goes) {
    list->erase(std::remove_if(list->begin(), list->end(), goes), list->end());
}

bool IsMotion(const Element &e) { return e.name == L"keys" || e.name == L"wave" || e.name == L"wander" || e.name == L"drive"; }

bool IsName(const std::wstring &s) {
    return !s.empty() && s.size() <= kMaxName && Trim(s) == s && std::none_of(s.begin(), s.end(), [](wchar_t c) { return c < 32 || c == 127; });
}

// The name as it may be kept: no line breaks, nothing at its ends, no longer than one may be.
std::wstring Cleaned(std::wstring_view text, size_t most = kMaxName) {
    std::wstring s(Trim(text));
    for (wchar_t &c : s)
        if (c < 32 || c == 127) c = L' ';
    if (s.size() > most) {
        s.resize(most);
        if (IS_HIGH_SURROGATE(s.back())) s.pop_back();
    }
    return std::wstring(Trim(s));
}

// --- what a preset of a kind has ---

const std::vector<sg::AttributeInfo> &Table() {
    static const std::vector<sg::AttributeInfo> table = sg::AttributeTable();
    return table;
}
// Whether the scene format gives `element` a value of that name, other than one that names a picture or a layer.
const sg::AttributeInfo *InTable(const std::wstring &element, const std::wstring &name) {
    for (const sg::AttributeInfo &a : Table())
        if (a.element == element && a.name == name && a.type != L"asset" && a.type != L"assets" && a.type != L"attach") return &a;
    return nullptr;
}
bool Takes(const Preset &p, const std::wstring &name) {
    switch (p.kind) {
    case Kind::Effect: {
        if (InTable(L"effect", name)) return true;
        // A point of the picture is of that picture, as a mask is.
        const sg::AttributeInfo *a = InTable(L"effect " + p.type, name);
        return a && a->type != L"pair";
    }
    case Kind::Particles: return InTable(L"particles", name) || name == L"opacity" || name == L"blend";
    // Where in its swing a strand is, and how it differs from the others, are that strand's.
    case Kind::Sway: return InTable(L"sway", name) && name != L"phase" && name != L"seed";
    case Kind::Physics: return name == L"elasticity" || name == L"damping" || name == L"gravity" || name == L"direction" || name == L"inertia";
    case Kind::Camera: return false;
    }
    return false;
}

bool Number(const std::wstring &s, double *n) {
    if (s.empty() || s.size() > 32 || !(iswdigit(s[0]) || s[0] == L'-' || s[0] == L'.')) return false;
    wchar_t *end = nullptr;
    *n = wcstod(s.c_str(), &end);
    return end == s.c_str() + s.size() && std::isfinite(*n);
}

// --- checking ---

// What the layer and the effect are called in the scene a preset is tried in; a file whose tracks are called so is
// refused, and this program writes none.
constexpr const wchar_t *kNode = L"the-preset", *kFx = L"its-effect";

// `e` without the name a person gave it, its property led by `before` unless it is a track's weight.
Element Tried(Element e, const std::wstring &before) {
    Drop(&e.attributes, [](const auto &a) { return a.first == L"name"; });
    for (auto &[k, v] : e.attributes)
        if (k == L"property" && v.find(L'.') == std::wstring::npos) v = before + v;
    return e;
}

// The preset as a scene that holds nothing else. It is drawn nowhere: what matters is whether the scene format takes it.
Element SceneOf(const Preset &p) {
    Element scene{L"scene", {{L"format", L"3"}, {L"name", L"preset"}}, {}, 0};
    if (p.kind == Kind::Camera) {
        scene.attributes.emplace_back(L"width", p.width);
        scene.attributes.emplace_back(L"height", p.height);
    }
    if (!p.length.empty()) scene.attributes.emplace_back(L"length", p.length);
    Element assets{L"assets", {}, {}, 0};
    std::wstring worn;
    for (size_t i = 0; i < p.pictures.size(); ++i) {
        const std::wstring id = L"picture-" + std::to_wstring(i);
        assets.children.push_back({L"image", {{L"id", id}, {L"file", L"pictures/" + id + L".png"}}, {}, 0});
        worn += (worn.empty() ? L"" : L" ") + id;
    }
    if (p.kind == Kind::Sway) {
        assets.children.push_back({L"image", {{L"id", L"picture"}, {L"file", L"pictures/picture.png"}}, {}, 0});
        assets.children.push_back({L"rig", {{L"id", L"rig"}, {L"file", L"rigs/rig.rig"}}, {}, 0});
    }
    if (!assets.children.empty()) scene.children.push_back(std::move(assets));
    if (!p.clips.empty()) {
        Element clips{L"clips", {}, {}, 0};
        for (const Element &c : p.clips) clips.children.push_back(Tried(c, L""));
        scene.children.push_back(std::move(clips));
    }
    const auto move = [&](Element *by, const std::wstring &before) {
        for (const Element &m : p.motions) by->children.push_back(Tried(m, before));
    };
    Element node{L"fill", {{L"id", kNode}}, {}, 0};
    if (p.kind == Kind::Effect) {
        Element fx{L"effect", {{L"type", p.type}, {L"id", kFx}}, {}, 0};
        fx.attributes.insert(fx.attributes.end(), p.values.begin(), p.values.end());
        node.children.push_back(std::move(fx));
        move(&node, std::wstring(kFx) + L".");
    } else if (p.kind == Kind::Particles) {
        node.name = L"particles";
        node.attributes.insert(node.attributes.end(), p.values.begin(), p.values.end());
        if (!worn.empty()) node.attributes.emplace_back(L"source", worn);
        node.children = p.lives;
        move(&node, L"");
    } else if (p.kind == Kind::Sway) {
        node.name = L"layer";
        node.attributes.emplace_back(L"source", L"picture");
        node.attributes.emplace_back(L"rig", L"rig");
        Element bone{L"bone", {{L"id", L"bone"}}, {{L"sway", p.values, {}, 0}}, 0};
        move(&bone, L"sway.");
        node.children.push_back(std::move(bone));
    } else if (p.kind == Kind::Camera) {
        Element camera{L"camera", {}, {}, 0};
        move(&camera, L"");
        scene.children.push_back(std::move(camera));
    }
    scene.children.push_back(std::move(node));
    return scene;
}

// Whether a preset is one: it has what its kind has, and the scene format takes it.
bool Holds(const Preset &p, std::wstring *why) {
    const auto fail = [&](const std::wstring &what) {
        *why = what;
        return false;
    };
    for (const auto &[name, value] : p.values)
        if (!Takes(p, name)) return fail(L"a preset of this kind does not take " + name);
    if (p.kind == Kind::Physics) {
        std::map<std::wstring, double> n;
        for (const auto &[name, value] : p.values)
            if (!Number(value, &n[name])) return fail(name + L": invalid value \"" + value.substr(0, 40) + L"\"");
        if (n.size() != 5) return fail(L"physics has elasticity, damping, gravity, direction and inertia");
        return project::BonePhysics::Fits({n[L"elasticity"], n[L"damping"], n[L"gravity"], n[L"direction"], n[L"inertia"]}) ||
               fail(L"a value of the physics is out of its range");
    }
    if (p.kind == Kind::Camera && p.motions.empty()) return fail(L"a camera preset holds motions");
    std::set<std::wstring> followed;
    bool timed = false;
    for (const Element &m : p.motions) {
        const std::wstring *property = m.Find(L"property"), *clip = m.Find(L"clip");
        if (!property) return fail(L"a motion needs a property");
        // The layer it is tried on has values of its own too, which are none of a preset's. A track's weight the format checks.
        if (p.kind != Kind::Camera && property->find(L'.') == std::wstring::npos && !Takes(p, *property))
            return fail(L"a preset of this kind does not move " + *property);
        if (m.name != L"keys") continue;
        if (m.Find(L"add") && !m.Find(L"id")) return fail(L"additive keys need an id");
        if (clip) followed.insert(*clip);
        timed = timed || (!clip && !m.Find(L"by") && !m.Find(L"duration"));
    }
    if (timed == p.length.empty()) return fail(timed ? L"keys on the main timeline need its length" : L"a length goes with keys on the main timeline");
    for (const Element &c : p.clips)
        if (const std::wstring *id = c.Find(L"id"); !id || !followed.count(*id)) return fail(L"a clip no keys follow");
    for (const std::vector<Element> *list : {&p.clips, &p.motions})
        for (const Element &e : *list)
            if (const std::wstring *name = e.Find(L"name"); name && !(IsName(*name) && (e.name == L"clip" || e.Find(L"add")))) return fail(L"invalid name");
    sg::Document d;
    if (sg::Parse(xml::Write(SceneOf(p)), sg::Mode::Package, &d, why)) return true;
    // The line is of the scene made here, not of the file.
    if (why->rfind(L"line ", 0) == 0)
        if (const size_t end = why->find(L": "); end != std::wstring::npos) why->erase(0, end + 2);
    return false;
}

// --- reading ---

bool ReadPng(const std::wstring &text, Picture *picture, std::wstring *why) {
    image::Picture pixels;
    *why = L"is not a PNG";
    if (!FromBase64(text, &picture->png) || picture->png.size() > kMaxPng ||
        image::DecodeStraightPng(picture->png.data(), picture->png.size(), kMaxPictureSide, &pixels, why) != image::Status::Ok)
        return false;
    picture->width = pixels.width;
    picture->height = pixels.height;
    picture->pixels = project::NameOf({scenedraft::Format::Color, pixels.width, pixels.height, std::move(pixels.bgra)});
    return true;
}

bool ReadPreset(const Element &e, Preset *out, Refusal *refusal) {
    Preset p;
    const auto fail = [&](const std::wstring &why) {
        *refusal = {Refused::Unknown, p.name, why};
        return false;
    };
    if (e.name != L"preset") return fail(L"unknown element " + e.name);
    const std::wstring *name = e.Find(L"name"), *kind = e.Find(L"kind");
    if (!name || !IsName(*name)) return fail(L"a preset needs a name");
    p.name = *name;
    if (!kind || !KindOf(*kind, &p.kind)) return fail(L"unknown kind of preset" + (kind ? L" " + kind->substr(0, 40) : std::wstring()));
    for (const auto &[k, v] : e.attributes) {
        if (k == L"name" || k == L"kind") continue;
        if (k == L"type" && p.kind == Kind::Effect) p.type = v;
        else if (k == L"as" && p.kind == Kind::Effect) p.as = v;
        else if (k == L"length" && p.kind != Kind::Physics) p.length = v;
        else if (k == L"width" && p.kind == Kind::Camera) p.width = v;
        else if (k == L"height" && p.kind == Kind::Camera) p.height = v;
        else return fail(L"a preset of this kind does not take " + k);
        if (v.empty()) return fail(L"invalid " + k);
    }
    const auto types = sg::EffectTypes();
    if (p.kind == Kind::Effect && std::find(types.begin(), types.end(), p.type) == types.end()) return fail(L"unknown effect " + p.type.substr(0, 40));
    if (p.as.size() > 20 || std::any_of(p.as.begin(), p.as.end(), [](wchar_t c) { return c < L'a' || c > L'z'; })) return fail(L"invalid as");
    if (p.kind == Kind::Camera && (p.width.empty() || p.height.empty())) return fail(L"a camera preset needs the width and the height of its stage");
    bool values = false;
    for (const Element &c : e.children) {
        if (c.name == L"values") {
            if (values || !c.children.empty()) return fail(L"a preset has one <values>, with nothing in it");
            values = true;
            p.values = c.attributes;
        } else if (c.name == L"clip" && p.kind != Kind::Physics) {
            if (p.clips.size() == sg::kMaxClips) return fail(L"too many clips");
            p.clips.push_back(c);
        } else if (IsMotion(c) && p.kind != Kind::Physics) {
            if (p.motions.size() == sg::kMaxMotionsPerNode) return fail(L"too many motions");
            p.motions.push_back(c);
        } else if (c.name == L"over-life" && p.kind == Kind::Particles) {
            if (p.lives.size() == 3) return fail(L"too many over-life curves");
            p.lives.push_back(c);
        } else if (c.name == L"picture" && p.kind == Kind::Particles) {
            const std::wstring *png = c.Find(L"png");
            if (!png || c.attributes.size() != 1 || !c.children.empty()) return fail(L"a picture has a png");
            if (p.pictures.size() == sg::kMaxParticleSources) return fail(L"too many pictures");
            Picture picture;
            std::wstring why;
            if (!ReadPng(*png, &picture, &why)) {
                *refusal = {Refused::BadPicture, p.name, why};
                return false;
            }
            p.pictures.push_back(std::move(picture));
        } else {
            return fail(L"a preset of this kind cannot hold " + c.name);
        }
    }
    std::wstring why;
    if (!Holds(p, &why)) return fail(why);
    *out = std::move(p);
    return true;
}

// The head of a file, which every version writes alike: <presets format="N" sha256="64 digits">.
constexpr char kHead[] = "<presets format=\"";
constexpr char kHash[] = "\" sha256=\"";
constexpr size_t kDigits = 64;

Element ElementOf(const Preset &p) {
    Element e{L"preset", {{L"kind", Word(p.kind)}, {L"name", p.name}}, {}, 0};
    for (const auto &[name, value] : {std::pair{L"type", &p.type}, {L"as", &p.as}, {L"length", &p.length}, {L"width", &p.width}, {L"height", &p.height}})
        if (!value->empty()) e.attributes.emplace_back(name, *value);
    if (!p.values.empty()) e.children.push_back({L"values", p.values, {}, 0});
    for (const std::vector<Element> *list : {&p.clips, &p.lives, &p.motions}) e.children.insert(e.children.end(), list->begin(), list->end());
    for (const Picture &picture : p.pictures) e.children.push_back({L"picture", {{L"png", ToBase64(picture.png)}}, {}, 0});
    return e;
}

// What a preset says but for its name: whether two are the same.
std::string BodyOf(const Preset &p) {
    Element e = ElementOf(p);
    Drop(&e.attributes, [](const auto &a) { return a.first == L"name"; });
    return xml::Write(e);
}

}  // namespace

const wchar_t *Word(Kind kind) { return kWords[(size_t)kind]; }
bool KindOf(const std::wstring &word, Kind *kind) {
    for (size_t i = 0; i < std::size(kWords); ++i)
        if (word == kWords[i]) return *kind = (Kind)i, true;
    return false;
}

std::wstring DigestOf(const std::string &text, size_t at) {
    std::string rest = text;
    rest.erase(std::min(at, rest.size()), kDigits);
    return Sha256Of(rest.data(), rest.size());
}

std::string Write(const std::vector<Preset> &presets) {
    Element root{L"presets", {}, {}, 0};
    for (const Preset &p : presets) root.children.push_back(ElementOf(p));
    const std::string body = xml::Write(root), plain = "<presets>";
    const size_t from = body.find(plain);
    if (from == std::string::npos) return {};  // none
    const std::string head = kHead + std::to_string(kFormat) + kHash;
    std::string text = head + std::string(kDigits, '0') + "\">" + body.substr(from + plain.size());
    const std::wstring digest = DigestOf(text, head.size());
    for (size_t i = 0; i < std::min(digest.size(), kDigits); ++i) text[head.size() + i] = (char)digest[i];
    return text;
}

bool Read(const uint8_t *bytes, size_t size, std::vector<Preset> *presets, Refusal *why) {
    presets->clear();
    const auto fail = [&](Refused what, const std::wstring &detail = L"") {
        *why = {what, L"", detail};
        return false;
    };
    if (size > kMaxFileBytes) return fail(Refused::TooLarge);
    const std::string text(reinterpret_cast<const char *>(bytes), size);
    if (text.compare(0, sizeof(kHead) - 1, kHead) != 0) return fail(Refused::NotPresets);
    size_t at = sizeof(kHead) - 1;
    long format = 0;
    for (size_t n = 0; at < text.size() && text[at] >= '0' && text[at] <= '9'; ++at) {
        if (++n > 6) return fail(Refused::Damaged);
        format = format * 10 + (text[at] - '0');
    }
    if (text.compare(at, sizeof(kHash) - 1, kHash) != 0) return fail(Refused::Damaged);
    at += sizeof(kHash) - 1;
    if (text.size() < at + kDigits + 2) return fail(Refused::Damaged);
    const std::wstring digest = DigestOf(text, at);
    if (digest.size() != kDigits || !std::equal(digest.begin(), digest.end(), text.begin() + at)) return fail(Refused::Damaged);
    // Only now, as a changed byte could have made the number another.
    if (format > kFormat) return fail(Refused::Newer);
    if (format < 1) return fail(Refused::Unknown, L"unknown format");
    Element root;
    std::wstring error;
    xml::Limits limits;
    limits.bytes = kMaxFileBytes;
    limits.depth = 4;
    limits.elements = 100000;
    limits.attributes = 64;
    limits.value = kMaxValue;
    if (!xml::Parse(text, &root, &error, limits)) return fail(Refused::Unknown, error);
    if (root.name != L"presets" || root.attributes.size() != 2 || root.children.empty()) return fail(Refused::Unknown, L"expected presets");
    if (root.children.size() > kMaxInFile) return fail(Refused::TooMany);
    std::vector<Preset> read(root.children.size());
    for (size_t i = 0; i < read.size(); ++i) {
        if (!ReadPreset(root.children[i], &read[i], why)) return false;
        root.children[i] = {};  // a large file is not held twice
    }
    *presets = std::move(read);
    *why = {};
    return true;
}

bool Encode(const scenedraft::Pixels &pixels, Picture *picture) {
    if (pixels.format != scenedraft::Format::Color || !scenedraft::Valid(pixels) || std::max(pixels.width, pixels.height) > kMaxPictureSide) return false;
    picture->width = pixels.width;
    picture->height = pixels.height;
    picture->pixels = project::NameOf(pixels);
    return image::EncodeStraightPng(pixels.width, pixels.height, pixels.bytes.data(), pixels.bytes.size(), &picture->png, nullptr);
}

scenedraft::PixelsRef Decode(const Picture &picture) {
    image::Picture out;
    if (image::DecodeStraightPng(picture.png.data(), picture.png.size(), kMaxPictureSide, &out, nullptr) != image::Status::Ok) return nullptr;
    auto p = std::make_shared<scenedraft::Pixels>();
    p->width = out.width;
    p->height = out.height;
    p->bytes = std::move(out.bgra);
    return p;
}

// --- the page ---

namespace {

// An element's attributes as members, and the keys in it.
void WriteElement(json::Writer &w, const Element &e) {
    for (const auto &[name, value] : e.attributes) w.Member(name, value);
    if (e.children.empty()) return;
    w.Key(L"keys").BeginArray();
    for (const Element &k : e.children) {
        w.BeginObject();
        for (const auto &[name, value] : k.attributes) w.Member(name, value);
        w.EndObject();
    }
    w.EndArray();
}

// An object's strings as attributes, the `first` names before the others, so that the same preset gives the same file.
std::vector<std::pair<std::wstring, std::wstring>> Attributes(const json::Value &v, std::initializer_list<const wchar_t *> first) {
    std::vector<std::pair<std::wstring, std::wstring>> out;
    for (const wchar_t *name : first)
        if (v[name].IsString()) out.emplace_back(name, v[name].Str());
    for (const auto &[name, value] : v.Members())
        if (value.IsString() && std::none_of(first.begin(), first.end(), [&, &name = name](const wchar_t *f) { return name == f; })) out.emplace_back(name, value.Str());
    return out;
}

Element WithKeys(const std::wstring &name, const json::Value &v) {
    Element e{name, Attributes(v, {L"property"}), {}, 0};
    Drop(&e.attributes, [](const auto &a) { return a.first == L"kind"; });
    for (const json::Value &k : v[L"keys"].Items()) e.children.push_back({L"key", Attributes(k, {L"at", L"value", L"ease"}), {}, 0});
    return e;
}

}  // namespace

void WriteJson(json::Writer &w, const Preset &p) {
    w.Member(L"kind", Word(p.kind)).Member(L"name", p.name);
    for (const auto &[name, value] : {std::pair{L"type", &p.type}, {L"as", &p.as}, {L"length", &p.length}, {L"width", &p.width}, {L"height", &p.height}})
        if (!value->empty()) w.Member(name, *value);
    w.Key(L"values").BeginObject();
    for (const auto &[name, value] : p.values) w.Member(name, value);
    w.EndObject();
    w.Key(L"clips").BeginArray();
    for (const Element &e : p.clips) {
        w.BeginObject();
        WriteElement(w, e);
        w.EndObject();
    }
    w.EndArray();
    w.Key(L"motions").BeginArray();
    for (const Element &e : p.motions) {
        w.BeginObject().Member(L"kind", e.name);
        WriteElement(w, e);
        w.EndObject();
    }
    w.EndArray();
    w.Key(L"life").BeginArray();
    for (const Element &e : p.lives) {
        w.BeginObject();
        WriteElement(w, e);
        w.EndObject();
    }
    w.EndArray();
    w.Key(L"pictures").BeginArray();
    for (const Picture &i : p.pictures) w.BeginObject().Member(L"width", i.width).Member(L"height", i.height).Member(L"pixels", i.pixels).EndObject();
    w.EndArray();
}

Preset FromJson(const json::Value &v) {
    Preset p;
    KindOf(v[L"kind"].Str(), &p.kind);
    p.name = Cleaned(v[L"name"].Str());
    p.type = v[L"type"].Str();
    p.as = v[L"as"].Str();
    p.length = v[L"length"].Str();
    p.width = v[L"width"].Str();
    p.height = v[L"height"].Str();
    p.values = Attributes(v[L"values"], {});
    for (const json::Value &c : v[L"clips"].Items()) p.clips.push_back({L"clip", Attributes(c, {L"id", L"name"}), {}, 0});
    for (const json::Value &m : v[L"motions"].Items()) p.motions.push_back(WithKeys(m[L"kind"].Str(), m));
    for (const json::Value &l : v[L"life"].Items()) p.lives.push_back(WithKeys(L"over-life", l));
    return p;
}

// --- the store ---

namespace {

constexpr size_t kIdBytes = 8;  // a file's name is twice as many hex digits
constexpr size_t kExtensionSize = std::size(kExtension) - 1;
constexpr wchar_t kDeleted[] = L"\\deleted";
constexpr uint64_t kDay = 24ull * 3600 * 10000000;  // of a FILETIME

bool IsId(std::wstring_view id) {
    return id.size() == kIdBytes * 2 && std::all_of(id.begin(), id.end(), [](wchar_t c) { return (c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f'); });
}
std::wstring PathOf(const std::wstring &dir, const std::wstring &id) { return dir + L"\\" + id + kExtension; }
uint64_t Wide(const FILETIME &t) { return (uint64_t)t.dwHighDateTime << 32 | t.dwLowDateTime; }
FILETIME Now() {
    FILETIME t{};
    GetSystemTimeAsFileTime(&t);
    return t;
}

std::vector<Entry> ScanFolder(const std::wstring &dir, const std::vector<Entry> &before) {
    std::vector<Entry> out;
    WIN32_FIND_DATAW f{};
    HANDLE find = FindFirstFileW((dir + L"\\*" + kExtension).c_str(), &f);
    if (find == INVALID_HANDLE_VALUE) return out;
    do {
        const std::wstring name = f.cFileName;
        if ((f.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) || name.size() != kIdBytes * 2 + kExtensionSize) continue;
        Entry e;
        e.id = name.substr(0, kIdBytes * 2);
        if (!IsId(e.id)) continue;
        if (out.size() == kMaxKept * 2) break;
        e.size = (uint64_t)f.nFileSizeHigh << 32 | f.nFileSizeLow;
        e.time = Wide(f.ftLastWriteTime);
        const auto was = std::find_if(before.begin(), before.end(), [&](const Entry &o) { return o.id == e.id; });
        if (was != before.end() && was->size == e.size && was->time == e.time) {
            out.push_back(*was);
            continue;
        }
        std::vector<uint8_t> bytes;
        std::vector<Preset> presets;
        if (!secure::ReadFileBytes(PathOf(dir, e.id), &bytes, kMaxFileBytes)) {
            // Moved or deleted since it was listed.
            if (GetFileAttributesW(PathOf(dir, e.id).c_str()) == INVALID_FILE_ATTRIBUTES) continue;
            e.why.why = e.size > kMaxFileBytes ? Refused::TooLarge : Refused::Unreadable;
        } else if (Read(bytes.data(), bytes.size(), &presets, &e.why)) {
            if (presets.size() == 1) e.preset = std::make_shared<const Preset>(std::move(presets[0]));
            else e.why = {Refused::Unknown, L"", L"a file of the store holds one preset"};
        }
        if (!e.preset) ALOG(L"presets: %s stays as it is, it cannot be read (%d %s)", name.c_str(), (int)e.why.why, e.why.detail.c_str());
        out.push_back(std::move(e));
    } while (FindNextFileW(find, &f));
    FindClose(find);
    std::sort(out.begin(), out.end(), [](const Entry &a, const Entry &b) { return a.id < b.id; });
    return out;
}

bool Same(const std::vector<Entry> &a, const std::vector<Entry> &b) {
    return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](const Entry &x, const Entry &y) { return x.id == y.id && x.size == y.size && x.time == y.time; });
}

// Deletes the files of ours in `folder` last written more than `days` ago.
void DeleteOld(const std::wstring &folder, const wchar_t *pattern, uint64_t days) {
    WIN32_FIND_DATAW f{};
    HANDLE find = FindFirstFileW((folder + pattern).c_str(), &f);
    if (find == INVALID_HANDLE_VALUE) return;
    do {
        if (f.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) continue;
        const std::wstring_view name = f.cFileName;
        if (IsId(name.substr(0, std::min(name.size(), kIdBytes * 2))) && Wide(f.ftLastWriteTime) + days * kDay < Wide(Now())) DeleteFileW((folder + L"\\" + f.cFileName).c_str());
    } while (FindNextFileW(find, &f));
    FindClose(find);
}

// Puts `text` in the file's place whole, or leaves that as it was. No two that write use the same file meanwhile.
bool Replace(const std::wstring &path, const std::string &text) {
    const std::wstring fresh = path + L"." + RandomHex(4) + L".new";
    HANDLE h = CreateFileW(fresh.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    DWORD error = GetLastError(), wrote = 0;
    if (h != INVALID_HANDLE_VALUE) {
        // On the disk before it has the name: a rename may reach the disk ahead of what the file holds.
        const bool ok = WriteFile(h, text.data(), (DWORD)text.size(), &wrote, nullptr) && wrote == text.size() && FlushFileBuffers(h);
        error = GetLastError();
        CloseHandle(h);
        // Whoever is reading the old one just now is done in moments.
        for (int attempt = 0; ok && attempt < 20; ++attempt) {
            if (MoveFileExW(fresh.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return true;
            error = GetLastError();
            Sleep(10);
        }
        DeleteFileW(fresh.c_str());
    }
    ALOG(L"presets: %s cannot be written (%lu)", path.c_str(), error);
    return false;
}

bool Refuse(Refusal *why, Refused what) {
    *why = {what, L"", L""};
    return false;
}

}  // namespace

Contents Scan(const std::wstring &dir, const Contents &before) { return {ScanFolder(dir, before.kept), ScanFolder(dir + kDeleted, before.deleted)}; }

void Tidy(const std::wstring &dir) {
    DeleteOld(dir, L"\\*.new", 1);
    DeleteOld(dir + kDeleted, L"\\*.alpreset", kDeletedDays);
}

bool Store::Refresh() {
    Contents found = Scan(dir_, now_);
    const bool same = Same(found.kept, now_.kept) && Same(found.deleted, now_.deleted);
    now_ = std::move(found);
    return !same;
}

std::shared_ptr<const Preset> Store::Find(const std::wstring &id) const {
    for (const Entry &e : now_.kept)
        if (e.id == id) return e.preset;
    return nullptr;
}

bool Store::Add(std::vector<Preset> presets, bool unlessThere, std::vector<std::wstring> *added, Refusal *why) {
    added->clear();
    Refresh();
    std::set<std::string> there;
    std::set<std::pair<Kind, std::wstring>> names;
    for (const Entry &e : now_.kept) {
        if (!e.preset) continue;
        if (unlessThere) there.insert(BodyOf(*e.preset));
        names.emplace(e.preset->kind, e.preset->name);
    }
    if (unlessThere) Drop(&presets, [&](const Preset &p) { return !there.insert(BodyOf(p)).second; });
    if (now_.kept.size() + presets.size() > kMaxKept) return Refuse(why, Refused::TooMany);
    if (!presets.empty() && !paths::CreateDirectories(dir_)) return Refuse(why, Refused::Disk);
    bool ok = true;
    for (Preset &p : presets) {
        const std::wstring asked = p.name;
        for (int n = 2; !names.emplace(p.kind, p.name).second; ++n) {
            const std::wstring number = L" " + std::to_wstring(n);
            p.name = Cleaned(asked, kMaxName - number.size()) + number;
        }
        const std::string text = Write({p});
        // What is kept can be read again: whoever made it, it goes through the same reader as a file from anyone.
        std::vector<Preset> back;
        const std::wstring id = RandomHex(kIdBytes);
        ok = Read(reinterpret_cast<const uint8_t *>(text.data()), text.size(), &back, why) && (Replace(PathOf(dir_, id), text) || Refuse(why, Refused::Disk));
        if (!ok) break;
        added->push_back(id);
    }
    if (!ok) {
        for (const std::wstring &id : *added) DeleteFileW(PathOf(dir_, id).c_str());
        added->clear();
    }
    Refresh();
    return ok;
}

bool Store::Rename(const std::wstring &id, const std::wstring &name, Refusal *why) {
    Refresh();
    const auto preset = Find(id);
    if (!preset) return Refuse(why, Refused::Gone);
    Preset p = *preset;
    p.name = Cleaned(name);
    if (p.name.empty() || p.name == preset->name) return true;
    if (!Replace(PathOf(dir_, id), Write({p}))) return Refuse(why, Refused::Disk);
    Refresh();
    return true;
}

bool Store::Delete(const std::wstring &id, Refusal *why) {
    const std::wstring to = PathOf(dir_ + kDeleted, id);
    const bool ok = IsId(id) && paths::CreateDirectories(dir_ + kDeleted) && MoveFileExW(PathOf(dir_, id).c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
    if (ok) {
        // It can be had back for kDeletedDays from now.
        HANDLE h = CreateFileW(to.c_str(), FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            const FILETIME now = Now();
            SetFileTime(h, nullptr, nullptr, &now);
            CloseHandle(h);
        }
    }
    Refresh();
    return ok || Refuse(why, Refused::Gone);
}

bool Store::Restore(const std::wstring &id, Refusal *why) {
    const bool ok = IsId(id) && MoveFileExW(PathOf(dir_ + kDeleted, id).c_str(), PathOf(dir_, id).c_str(), MOVEFILE_WRITE_THROUGH);
    Refresh();
    return ok || Refuse(why, Refused::Gone);
}

}  // namespace app::presets
