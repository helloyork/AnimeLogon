#include "animelogon/plugin.h"

#include <windows.h>
#include <bcrypt.h>
#include <tlhelp32.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <cwchar>
#include <set>

#include "animelogon/beside.h"
#include "animelogon/files.h"
#include "animelogon/paths.h"
#include "animelogon/secure.h"
#include "animelogon/sha256.h"
#include "animelogon/text.h"
#include "animelogon/theme.h"
#include "animelogon/wallpaper.h"
#include "animelogon/xml.h"

namespace animelogon::plugin {
namespace {

bool Fail(std::wstring *why, const std::wstring &what) {
    if (why) *why = what;
    return false;
}

bool IsLowerHex(std::wstring_view s, size_t n) {
    if (s.size() != n) return false;
    for (wchar_t c : s)
        if (!((c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f'))) return false;
    return true;
}

bool IsLanguage(const std::wstring &lang) { return lang == L"zh-Hans" || lang == L"zh-Hant" || lang == L"en" || lang == L"ja"; }

// Printable text of 1..limit characters on one line.
bool IsLabel(const std::wstring &text, size_t limit) {
    if (text.empty() || text.size() > limit) return false;
    for (wchar_t c : text)
        if (c < 0x20 || c == 0x7F) return false;
    return true;
}

// A whole decimal number, nothing before or after it.
bool ParseNumber(const std::wstring &text, double *out) {
    if (text.empty() || text.size() > 32) return false;
    wchar_t *end = nullptr;
    const double v = std::wcstod(text.c_str(), &end);
    if (!end || *end || !(v == v) || v > 1e12 || v < -1e12) return false;
    *out = v;
    return true;
}

// #RRGGBB, or #RRGGBBAA with the opacity last: what the theme page's colour field writes.
bool IsColour(const std::wstring &text) {
    if ((text.size() != 7 && text.size() != 9) || text[0] != L'#') return false;
    return std::all_of(text.begin() + 1, text.end(),
                       [](wchar_t c) { return (c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f') || (c >= L'A' && c <= L'F'); });
}

bool ParsePositive(const std::wstring &text, long long limit, long long *out) {
    long long n = 0;
    if (!ParseInt(text, &n) || n < 0 || n > limit) return false;
    *out = n;
    return true;
}

// A file name in the archive as plugin.xml may list it: what the plugin archive admits (package.h),
// without "..", a leading or trailing '/', or a backslash, and not plugin.xml or plugin.sig.
bool IsFilePath(const std::wstring &path) {
    if (path.empty() || path.size() > 64 || path == kManifestName || path == kSignatureName) return false;
    for (wchar_t c : path)
        if (c <= 32 || c > 126 || c == L'\\') return false;
    if (path.front() == L'/' || path.back() == L'/') return false;
    for (size_t start = 0;;) {
        const size_t end = path.find(L'/', start);
        const std::wstring part = path.substr(start, end == std::wstring::npos ? std::wstring::npos : end - start);
        if (part.empty() || part == L"." || part == L"..") return false;
        if (end == std::wstring::npos) break;
        start = end + 1;
    }
    return true;
}

// A part's id: an instance's shape (theme.h IsInstanceId), and not one of a scene's layer keys
// (p1 to p8), which the same values may hold.
bool IsPartId(std::wstring_view id) {
    if (id.empty() || id.size() > 16 || id[0] < L'a' || id[0] > L'z') return false;
    for (wchar_t c : id)
        if (!((c >= L'a' && c <= L'z') || (c >= L'0' && c <= L'9') || c == L'-')) return false;
    return !(id.size() == 2 && id[0] == L'p' && id[1] >= L'1' && id[1] <= L'8');
}

bool SameNoCase(const std::string &a, const std::string &b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (tolower((unsigned char)a[i]) != tolower((unsigned char)b[i])) return false;
    return true;
}

class ManifestReader {
public:
    explicit ManifestReader(Manifest *m) : m_(*m) {}

    bool Read(const xml::Element &root) {
        if (root.name != L"plugin") return Fail(root, L"the root element must be <plugin>");
        const std::wstring *id = nullptr, *version = nullptr, *contract = nullptr;
        for (const auto &[name, value] : root.attributes) {
            if (name == L"id") id = &value;
            else if (name == L"version") version = &value;
            else if (name == L"contract") contract = &value;
            // The number of the key an earlier plugin was signed with. Plugins are no longer signed,
            // and whatever it says is ignored, so that those plugins still install.
            else if (name == L"key") continue;
            else if (name == L"arch") return Fail(root, L"arch belongs on each <engine>, not on <plugin>");
            else return Fail(root, L"unknown attribute " + name);
        }
        long long n = 0;
        if (!id || !IsLowerHex(*id, 16)) return Fail(root, L"id must be 16 lowercase hex digits");
        if (!version || !IsVersion(*version)) return Fail(root, L"version must be up to four dotted numbers");
        if (!contract || !ParsePositive(*contract, 1000000, &n) || !n) return Fail(root, L"contract must be a positive number");
        m_.contract = (int)n;
        m_.id = *id, m_.version = *version;

        std::set<std::wstring> once;
        const xml::Element *settings = nullptr, *migrate = nullptr;
        for (const xml::Element &e : root.children) {
            if (e.name != L"name" && e.name != L"engine" && e.name != L"part" && !once.insert(e.name).second)
                return Fail(e, L"<" + e.name + L"> may appear once");
            if (e.name == L"name") {
                if (!Name(e)) return false;
            } else if (e.name == L"author") {
                const std::wstring *text = e.Find(L"text");
                if (e.attributes.size() != 1 || !text || !e.children.empty()) return Fail(e, L"<author> has only text");
                if (!IsLabel(*text, kMaxName)) return Fail(e, L"an author is 1 to 64 printable characters");
                m_.author = *text;
            } else if (e.name == L"scene") {
                if (!Scene(e)) return false;
            } else if (e.name == L"engine") {
                const std::wstring *exe = e.Find(L"exe"), *arch = e.Find(L"arch");
                if (e.attributes.size() != 2 || !exe || !arch || !e.children.empty()) return Fail(e, L"<engine> has arch and exe");
                if (*arch != L"x64" && *arch != L"arm64") return Fail(e, L"an engine's arch is x64 or arm64");
                if (!m_.engines.emplace(*arch, ToUtf8(*exe)).second) return Fail(e, L"one <engine> for each architecture");
            } else if (e.name == L"timing") {
                const std::wstring *ms = e.Find(L"prepare_after_desktop_ms");
                if (e.attributes.size() != 1 || !ms || !e.children.empty() || !ParsePositive(*ms, 3600000, &n))
                    return Fail(e, L"<timing> has only prepare_after_desktop_ms, 0 to 3600000");
                m_.prepareAfterDesktopMs = (unsigned)n;
            } else if (e.name == L"settings") {
                settings = &e;
            } else if (e.name == L"migrate") {
                migrate = &e;
            } else if (e.name == L"part") {
                if (!PartOf(e)) return false;
            } else if (e.name == L"layers") {
                if (!Layers(e)) return false;
            } else if (e.name == L"files") {
                if (!Files(e)) return false;
            } else {
                return Fail(e, L"unknown element <" + e.name + L">");
            }
        }
        if (m_.names.empty()) return Fail(root, L"a plugin needs a <name>");
        if (!once.count(L"scene") || m_.engines.empty() || !once.count(L"files"))
            return Fail(root, L"a plugin needs <scene>, <engine> and <files>");
        if (!m_.Find(m_.still) || !m_.Find(m_.thumb)) return Fail(root, L"the still and thumbnail must be listed files");
        std::set<std::string> programs;
        for (const auto &[arch, exe] : m_.engines) {
            if (exe.compare(0, 7, "engine/") != 0 || exe.size() < 12 || !SameNoCase(exe.substr(exe.size() - 4), ".exe") ||
                !m_.Find(exe))
                return Fail(root, L"each engine must be a listed .exe under engine/");
            if (!programs.insert(exe).second) return Fail(root, L"each architecture's engine is a program of its own");
        }
        // The one this build starts; none, and the plugin is refused (CheckArchive, CheckInstalled).
        const auto mine = m_.engines.find(Architecture());
        if (mine != m_.engines.end()) m_.engine = mine->second;
        if (settings && !Settings(*settings)) return false;
        if (migrate && !Migrate(*migrate)) return false;
        if (!m_.layersReplace.empty() && m_.FindSetting(m_.layersReplace))
            return Fail(root, L"the setting the layers replace is still one of the plugin's");
        return true;
    }

    const std::wstring &error() const { return error_; }

private:
    bool Fail(const xml::Element &e, const std::wstring &what) {
        if (error_.empty()) error_ = Format(L"line %d: %s", e.line, what.c_str());
        return false;
    }
    bool FailText(const std::wstring &what) {
        if (error_.empty()) error_ = what;
        return false;
    }

    bool Name(const xml::Element &e) {
        const std::wstring *lang = e.Find(L"lang"), *text = e.Find(L"text");
        if (e.attributes.size() != 2 || !lang || !text || !e.children.empty()) return Fail(e, L"<name> has only lang and text");
        if (!IsLanguage(*lang)) return Fail(e, L"unknown language " + *lang);
        if (!IsLabel(*text, kMaxName)) return Fail(e, L"a name is 1 to 64 printable characters");
        if (!m_.names.emplace(*lang, *text).second) return Fail(e, L"a second name in " + *lang);
        return true;
    }

    bool Scene(const xml::Element &e) {
        const std::wstring *width = e.Find(L"width"), *height = e.Find(L"height"), *still = e.Find(L"still"), *thumb = e.Find(L"thumb");
        const std::wstring *cover = e.Find(L"cover");
        long long w = 0, h = 0;
        if (e.attributes.size() != (cover ? 5u : 4u) || !width || !height || !still || !thumb || !e.children.empty())
            return Fail(e, L"<scene> has width, height, still, thumb and, if it likes, cover");
        if (cover) {
            const size_t space = cover->find(L' ');
            double gain = 0, offset = 0;
            if (space == std::wstring::npos || !ParseNumber(cover->substr(0, space), &gain) ||
                !ParseNumber(cover->substr(space + 1), &offset) || !(gain > 0 && gain <= 1) || offset < -64 || offset > 64)
                return Fail(e, L"cover is a gain above 0 to 1 and an offset from -64 to 64");
            m_.coverGain = (float)gain, m_.coverOffset = (float)offset;
        }
        if (!ParsePositive(*width, 16384, &w) || !ParsePositive(*height, 16384, &h) || !w || !h)
            return Fail(e, L"width and height must be 1 to 16384");
        m_.width = (int)w, m_.height = (int)h;
        m_.still = ToUtf8(*still), m_.thumb = ToUtf8(*thumb);
        return true;
    }

    bool Files(const xml::Element &list) {
        if (!list.attributes.empty()) return Fail(list, L"<files> takes no attributes");
        for (const xml::Element &e : list.children) {
            const std::wstring *path = e.Find(L"path"), *bytes = e.Find(L"bytes"), *sha = e.Find(L"sha256");
            long long n = 0;
            if (e.name != L"file" || e.attributes.size() != 3 || !path || !bytes || !sha || !e.children.empty())
                return Fail(e, L"<files> holds <file path bytes sha256/>");
            if (!IsFilePath(*path)) return Fail(e, L"not a file name a plugin may use: " + *path);
            if (!ParsePositive(*bytes, package::kMaxPluginFileBytes, &n)) return Fail(e, L"bad size for " + *path);
            if (!IsLowerHex(*sha, 64)) return Fail(e, L"bad sha256 for " + *path);
            File f{ToUtf8(*path), (uint64_t)n, *sha};
            for (const File &o : m_.files)
                if (SameNoCase(o.path, f.path)) return Fail(e, *path + L" is listed twice");
            m_.files.push_back(std::move(f));
            if (m_.files.size() > package::kMaxPluginEntries - 2) return Fail(e, L"too many files");
        }
        return true;
    }

    // <tr lang label [detail]/> into `texts`.
    bool Translation(const xml::Element &e, std::map<std::wstring, Text> *texts, bool detailAllowed) {
        Text t;
        std::wstring lang;
        for (const auto &[name, value] : e.attributes) {
            if (name == L"lang") lang = value;
            else if (name == L"label") t.label = value;
            else if (name == L"detail" && detailAllowed) t.detail = value;
            else return Fail(e, L"unknown attribute " + name);
        }
        if (!IsLanguage(lang)) return Fail(e, L"unknown language " + lang);
        if (!IsLabel(t.label, kMaxLabel)) return Fail(e, L"a label is 1 to 48 printable characters");
        if (!t.detail.empty() && !IsLabel(t.detail, kMaxDetail)) return Fail(e, L"a detail is up to 120 printable characters");
        if (!e.children.empty()) return Fail(e, L"<tr> holds nothing");
        if (!texts->emplace(lang, t).second) return Fail(e, L"a second <tr> in " + lang);
        return true;
    }

    bool Settings(const xml::Element &list) {
        if (!list.attributes.empty()) return Fail(list, L"<settings> takes no attributes");
        for (const xml::Element &e : list.children) {
            if (e.name == L"group") {
                const std::wstring *label = e.Find(L"label"), *menu = e.Find(L"menu");
                if (e.attributes.size() != 1u + (menu ? 1u : 0u) || !label || !IsLabel(*label, kMaxLabel))
                    return Fail(e, L"a group has a label, and menu if it is a page of its own");
                if (menu && *menu != L"yes" && *menu != L"no") return Fail(e, L"menu is yes or no");
                std::map<std::wstring, Text> texts;
                for (const xml::Element &c : e.children)
                    if (c.name == L"tr" && !Translation(c, &texts, false)) return false;
                std::map<std::wstring, std::wstring> labels;
                for (const auto &[lang, t] : texts) labels[lang] = t.label;
                for (const xml::Element &c : e.children) {
                    if (c.name == L"tr") continue;
                    if (c.name == L"group") return Fail(c, L"groups do not nest");
                    if (!Setting(c, *label, labels)) return false;
                    m_.settings.back().menu = menu && *menu == L"yes";
                }
            } else if (!Setting(e, L"", {})) {
                return false;
            }
        }
        for (const plugin::Setting &s : m_.settings)
            if (!s.when.empty() && !When(s)) return false;
        return true;
    }

    // A setting of the plugin's, or with `part` one of that part's own (each instance has it apart):
    // a toggle, number or choice there, without `when` or a picture, and a choice may be `unique`. A
    // colour is a setting of the plugin's only.
    bool Setting(const xml::Element &e, const std::wstring &group, const std::map<std::wstring, std::wstring> &groupTexts,
                 plugin::Part *part = nullptr) {
        plugin::Setting s;
        s.group = group;
        s.groupTexts = groupTexts;
        skin::Setting &b = s.base;
        if (e.name == L"toggle") b.kind = skin::SettingKind::Toggle;
        else if (e.name == L"number") b.kind = skin::SettingKind::Number;
        else if (e.name == L"choice") b.kind = skin::SettingKind::Choice;
        else if (e.name == L"color") b.kind = skin::SettingKind::Color;
        else if (e.name == L"file") b.kind = skin::SettingKind::Text;
        else return Fail(e, L"unknown setting <" + e.name + L">");
        if (part && (e.name == L"file" || e.name == L"color")) return Fail(e, L"part " + part->id + L" holds toggles, numbers and choices");
        const std::wstring *def = nullptr, *min = nullptr, *max = nullptr, *step = nullptr, *kind = nullptr, *image = nullptr;
        for (const auto &[name, value] : e.attributes) {
            if (name == L"id") b.id = value;
            else if (name == L"label") b.label = value;
            else if (name == L"detail") b.detail = value;
            else if (name == L"when" && !part) s.when = value;
            else if (name == L"unique" && part && e.name == L"choice") {
                if (value != L"yes" && value != L"no") return Fail(e, L"unique is yes or no");
                s.unique = value == L"yes";
            }
            else if (name == L"default" && e.name != L"file") def = &value;
            else if (name == L"min" && e.name == L"number") min = &value;
            else if (name == L"max" && e.name == L"number") max = &value;
            else if (name == L"step" && e.name == L"number") step = &value;
            else if (name == L"kind" && e.name == L"file") kind = &value;
            else if (name == L"image" && e.name == L"toggle" && !part) image = &value;
            else return Fail(e, L"unknown attribute " + name);
        }
        if (!skin::IsSettingId(b.id)) return Fail(e, L"a setting id is 1 to 32 of a-z, 0-9 and '-'");
        if (part ? part->FindSetting(b.id) != nullptr : m_.FindSetting(b.id) != nullptr) return Fail(e, L"setting " + b.id + L" is repeated");
        // `part` names an instance's own part key (`<instance>.part`); the placement keys are AnimeLogon's.
        if (part && (b.id == L"part" || std::any_of(std::begin(kPlacementKeys), std::end(kPlacementKeys), [&](const wchar_t *k) { return b.id == k; })))
            return Fail(e, L"part " + part->id + L": " + b.id + L" names where the part goes, not a setting");
        if (!IsLabel(b.label, kMaxLabel)) return Fail(e, L"setting " + b.id + L" needs a label of up to 48 characters");
        if (!b.detail.empty() && !IsLabel(b.detail, kMaxDetail)) return Fail(e, L"setting " + b.id + L" has a bad detail");
        if (image) {
            s.image = ToUtf8(*image);
            const size_t dot = s.image.find_last_of('.');
            const std::string ext = dot == std::string::npos ? "" : s.image.substr(dot);
            if (!(SameNoCase(ext, ".png") || SameNoCase(ext, ".jpg") || SameNoCase(ext, ".jpeg")) || !m_.Find(s.image))
                return Fail(e, L"setting " + b.id + L"'s image must be a listed PNG or JPEG file");
        }
        for (const xml::Element &c : e.children) {
            if (c.name == L"tr") {
                if (!Translation(c, &s.texts, true)) return false;
            } else if (c.name == L"option" && e.name == L"choice") {
                if (!Option(c, &s)) return false;
            } else {
                return Fail(c, L"unexpected <" + c.name + L"> in setting " + b.id);
            }
        }
        if (e.name == L"toggle") {
            b.options = {{L"on", L"on"}, {L"off", L"off"}};
            if (!def || (*def != L"on" && *def != L"off")) return Fail(e, L"a toggle's default is on or off");
        } else if (e.name == L"number") {
            double d = 0;
            if (!min || !max || !ParseNumber(*min, &b.min) || !ParseNumber(*max, &b.max) || b.min >= b.max ||
                (step && (!ParseNumber(*step, &b.step) || b.step <= 0)))
                return Fail(e, L"a number needs min < max and a positive step");
            if (!def || !ParseNumber(*def, &d) || d < b.min || d > b.max) return Fail(e, L"a number's default lies within min and max");
        } else if (e.name == L"choice") {
            if (b.options.empty()) return Fail(e, L"a choice needs options");
            if (!def || std::none_of(b.options.begin(), b.options.end(), [&](const skin::Option &o) { return o.value == *def; }))
                return Fail(e, L"a choice's default is one of its options");
        } else if (e.name == L"color") {
            if (!def || !IsColour(*def)) return Fail(e, L"a color's default is #RRGGBB or #RRGGBBAA");
        } else {
            if (!kind || (*kind != L"audio" && *kind != L"font")) return Fail(e, L"a file's kind is audio or font");
            s.file = *kind;
        }
        if (def) b.fallback = *def;
        std::vector<plugin::Setting> &into = part ? part->settings : m_.settings;
        into.push_back(std::move(s));
        if (into.size() > kMaxSettings) return Fail(e, L"too many settings");
        return true;
    }

    bool Option(const xml::Element &e, plugin::Setting *s) {
        const std::wstring *value = nullptr, *label = nullptr;
        bool shared = false;
        std::map<std::wstring, Text> texts;
        for (const auto &[name, v] : e.attributes) {
            if (name == L"value") value = &v;
            else if (name == L"label") label = &v;
            else if (name == L"shared" && s->unique) {
                // Its choice's `unique` is read before its options.
                if (v != L"yes" && v != L"no") return Fail(e, L"shared is yes or no");
                shared = v == L"yes";
            } else if (name == L"shared") return Fail(e, L"shared is for an option of a part's unique choice");
            else return Fail(e, L"unknown attribute " + name);
        }
        if (!value || !IsLabel(*value, 64) || !label || !IsLabel(*label, kMaxLabel)) return Fail(e, L"an option has a value and a label");
        for (const skin::Option &o : s->base.options)
            if (o.value == *value) return Fail(e, L"option " + *value + L" is repeated");
        for (const xml::Element &c : e.children)
            if (c.name != L"tr" || !Translation(c, &texts, false)) return error_.empty() ? Fail(c, L"an option holds only <tr>") : false;
        if (s->base.options.size() >= skin::kMaxOptions) return Fail(e, L"too many options");
        s->base.options.push_back({*value, *label});
        if (shared) s->shared.insert(*value);
        for (const auto &[lang, t] : texts) s->options[lang][*value] = t.label;
        return true;
    }

    // "$id", "!$id", "$id=value" or "!$id=value", naming another toggle or choice.
    bool When(const plugin::Setting &s) {
        std::wstring w = s.when;
        const bool negated = !w.empty() && w[0] == L'!';
        if (negated) w.erase(0, 1);
        if (w.size() < 2 || w[0] != L'$') return FailText(L"setting " + s.base.id + L": when is $id, !$id, $id=value or !$id=value");
        const size_t eq = w.find(L'=');
        const std::wstring id = w.substr(1, eq == std::wstring::npos ? std::wstring::npos : eq - 1);
        const plugin::Setting *other = m_.FindSetting(id);
        if (!other || other == &s || (other->base.kind != skin::SettingKind::Toggle && other->base.kind != skin::SettingKind::Choice) ||
            !other->file.empty())
            return FailText(L"setting " + s.base.id + L": when must name another toggle or choice");
        if (eq != std::wstring::npos) {
            const std::wstring value = w.substr(eq + 1);
            if (std::none_of(other->base.options.begin(), other->base.options.end(),
                                        [&](const skin::Option &o) { return o.value == value; }))
                return FailText(L"setting " + s.base.id + L": when compares with a value of " + id);
        }
        return true;
    }

    bool PartOf(const xml::Element &e) {
        plugin::Part p;
        const std::wstring *page = nullptr, *aspect = nullptr, *max = nullptr;
        for (const auto &[name, value] : e.attributes) {
            if (name == L"id") p.id = value;
            else if (name == L"page") page = &value;
            else if (name == L"label") p.label = value;
            else if (name == L"aspect") aspect = &value;
            else if (name == L"max") max = &value;
            else return Fail(e, L"unknown attribute " + name + L" on <part>");
        }
        if (!IsPartId(p.id)) return Fail(e, L"a part id is 1 to 16 of a-z, 0-9 and '-', starting with a letter, and not p1 to p8");
        if (m_.FindPart(p.id)) return Fail(e, L"part " + p.id + L" is repeated");
        if (!page || (*page != L"lock" && *page != L"sign-in")) return Fail(e, L"part " + p.id + L"'s page is lock or sign-in");
        p.page = *page == L"lock" ? Page::Lock : Page::Credential;
        if (!AllowsParts(p.page)) return Fail(e, L"part " + p.id + L": parts can only be on the sign-in page in contract 1");
        if (!IsLabel(p.label, kMaxLabel)) return Fail(e, L"part " + p.id + L" needs a label of up to 48 characters");
        if (!aspect || !ParseNumber(*aspect, &p.aspect) || p.aspect < 0.05 || p.aspect > 20)
            return Fail(e, L"part " + p.id + L"'s aspect is its width over its height, 0.05 to 20");
        long long n = 1;
        if (max && (!ParsePositive(*max, (long long)kMaxParts, &n) || n < 1))
            return Fail(e, L"part " + p.id + L"'s max is 1 to " + std::to_wstring(kMaxParts));
        p.max = (size_t)n;
        std::map<std::wstring, Text> texts;
        for (const xml::Element &c : e.children) {
            if (c.name == L"tr") {
                if (!Translation(c, &texts, false)) return false;
            } else if (c.name == L"toggle" || c.name == L"number" || c.name == L"choice" || c.name == L"file") {
                if (!Setting(c, L"", {}, &p)) return false;
            } else {
                return Fail(c, L"a part holds <tr>, <toggle>, <number> and <choice>");
            }
        }
        for (const auto &[lang, t] : texts) p.labels[lang] = t.label;
        // Its instances together with the other parts' fit the engine's slots.
        size_t slots = p.max;
        for (const plugin::Part &o : m_.parts) slots += o.max;
        if (slots > kMaxParts) return Fail(e, L"the parts may hold at most " + std::to_wstring(kMaxParts) + L" instances together");
        m_.parts.push_back(std::move(p));
        return true;
    }

    bool Layers(const xml::Element &list) {
        for (const auto &[name, value] : list.attributes) {
            if (name != L"replaces") return Fail(list, L"unknown attribute " + name + L" on <layers>");
            if (!skin::IsSettingId(value)) return Fail(list, L"replaces is the id of a setting of an earlier version");
            m_.layersReplace = value;
        }
        for (const xml::Element &e : list.children) {
            if (e.name != L"layer") return Fail(e, L"<layers> holds <layer>");
            Layer l;
            for (const auto &[name, value] : e.attributes) {
                if (name == L"id") l.id = value;
                else if (name == L"label") l.label = value;
                else if (name != L"behind") return Fail(e, L"unknown attribute " + name + L" on <layer>");
                else if (value != L"yes" && value != L"no") return Fail(e, L"behind is \"yes\" or \"no\"");
                else l.behind = value == L"yes";
            }
            if (!theme::IsInstanceId(l.id)) return Fail(e, L"a layer id is 1 to 16 of a-z, 0-9 and '-', starting with a letter");
            if (std::any_of(m_.layers.begin(), m_.layers.end(), [&](const Layer &o) { return o.id == l.id; }))
                return Fail(e, L"layer " + l.id + L" is repeated");
            if (!IsLabel(l.label, kMaxLabel)) return Fail(e, L"layer " + l.id + L" needs a label of up to 48 characters");
            if (l.behind && !m_.layers.empty() && !m_.layers.back().behind)
                return Fail(e, L"layer " + l.id + L" starts behind the components, but the layer below it does not");
            std::map<std::wstring, Text> texts;
            for (const xml::Element &c : e.children)
                if (c.name != L"tr") return Fail(c, L"a layer holds <tr>");
                else if (!Translation(c, &texts, false)) return false;
            for (const auto &[lang, t] : texts) l.labels[lang] = t.label;
            m_.layers.push_back(std::move(l));
        }
        if (m_.layers.empty() || m_.layers.size() > kMaxLayers) return Fail(list, L"<layers> holds 1 to " + std::to_wstring(kMaxLayers) + L" layers");
        return true;
    }

    bool Migrate(const xml::Element &list) {
        if (!list.attributes.empty()) return Fail(list, L"<migrate> takes no attributes");
        for (const xml::Element &e : list.children) {
            const std::wstring *from = e.Find(L"from"), *to = e.Find(L"to");
            if (e.name != L"key" || e.attributes.size() != 2 || !from || !to || !e.children.empty())
                return Fail(e, L"<migrate> holds <key from to/>");
            if (!skin::IsSettingId(*from) || !m_.FindSetting(*to)) return Fail(e, L"a migrated key ends at a setting of this version");
            m_.migrate.emplace_back(*from, *to);
        }
        return true;
    }

    Manifest &m_;
    std::wstring error_;
};

bool HashFile(const std::wstring &path, uint64_t *bytes, std::wstring *sha, std::wstring *why) {
    HANDLE h = secure::OpenPlainFile(path, why);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size{};
    Sha256 hash;
    const bool ok = GetFileSizeEx(h, &size) && hash.UpdateFromHandle(h);
    CloseHandle(h);
    if (!ok) {
        *why = L"could not be read";
        return false;
    }
    *bytes = (uint64_t)size.QuadPart;
    *sha = hash.Finish();
    return !sha->empty();
}

struct Provider {
    BCRYPT_ALG_HANDLE h = nullptr;
    explicit Provider(const wchar_t *id) {
        if (BCryptOpenAlgorithmProvider(&h, id, nullptr, 0) != 0) h = nullptr;
    }
    ~Provider() {
        if (h) BCryptCloseAlgorithmProvider(h, 0);
    }
};

bool IsHex64(const std::wstring &s) {
    if (s.size() != 64) return false;
    for (wchar_t c : s)
        if (!((c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f'))) return false;
    return true;
}

bool CheckOpened(Checked *c, std::wstring *why, const Trust &trust) {
    const package::Reader &r = *c->reader;
    const package::Entry *xml = r.Find("plugin.xml"), *sig = r.Find("plugin.sig");
    if (!xml) return Fail(why, L"has no plugin.xml");
    std::wstring reason;
    if (!r.Read(*xml, package::kMaxPluginManifestBytes, &c->xml, &reason)) return Fail(why, L"plugin.xml " + reason);
    if (sig && !r.Read(*sig, package::kPluginSignatureBytes, &c->signature, &reason)) return Fail(why, L"plugin.sig " + reason);
    Manifest &m = c->manifest;
    if (!ParseManifest(std::string_view((const char *)c->xml.data(), c->xml.size()), &m, &reason))
        return Fail(why, L"plugin.xml " + reason);
    if (m.contract != kContract)
        return Fail(why, Format(L"is made for contract %d, and this AnimeLogon speaks contract %d", m.contract, kContract));
    c->sha256 = Sha256Of(c->xml.data(), c->xml.size());
    c->vouched = Vouched(c->xml, c->sha256, c->signature, trust);
    if (m.engine.empty()) {
        std::wstring made;
        for (const auto &[arch, exe] : m.engines) made += (made.empty() ? L"" : L" and ") + arch;
        return Fail(why, Format(L"is made for %s, and this AnimeLogon runs as %s", made.c_str(), Architecture()));
    }
    size_t files = 0;
    std::vector<uint8_t> bytes;
    for (const package::Entry &e : r.Entries()) {
        if (e.kind != package::Kind::PluginFile) continue;
        ++files;
        const File *f = m.Find(e.name);
        const std::wstring who = FromUtf8(e.name);
        if (!f || f->path != e.name) return Fail(why, who + L" is not listed in plugin.xml");
        if (f->bytes != e.size) return Fail(why, who + L" is not the size plugin.xml says");
        if (!r.Read(e, package::kMaxPluginFileBytes, &bytes, &reason)) return Fail(why, who + L" " + reason);
        if (Sha256Of(bytes.data(), bytes.size()) != f->sha256) return Fail(why, who + L" does not hash to what plugin.xml says");
    }
    if (files != m.files.size()) return Fail(why, L"is missing a file plugin.xml lists");
    return true;
}

}  // namespace

const wchar_t *Architecture() {
#if defined(_M_ARM64)
    return L"arm64";
#else
    return L"x64";
#endif
}

const File *Manifest::Find(std::string_view path) const {
    for (const File &f : files)
        if (f.path == path) return &f;
    return nullptr;
}

const Setting *Manifest::FindSetting(std::wstring_view settingId) const {
    for (const Setting &s : settings)
        if (s.base.id == settingId) return &s;
    return nullptr;
}

const Part *Manifest::FindPart(std::wstring_view partId) const {
    for (const Part &p : parts)
        if (p.id == partId) return &p;
    return nullptr;
}

bool AllowsParts(Page page) { return page == Page::Credential; }

const wchar_t *const kAnchors[9] = {L"top-left",    L"top",    L"top-right",    L"left", L"center",
                                    L"right",       L"bottom-left", L"bottom", L"bottom-right"};

namespace {

// An instance's id: a part's id, or one with "-<n>" after it.
bool IsInstanceShape(std::wstring_view id) {
    if (id.empty() || id.size() > 20 || id[0] < L'a' || id[0] > L'z') return false;
    for (wchar_t c : id)
        if (!((c >= L'a' && c <= L'z') || (c >= L'0' && c <= L'9') || c == L'-')) return false;
    return !(id.size() == 2 && id[0] == L'p' && id[1] >= L'1' && id[1] <= L'8');
}

bool IsPlacementKey(std::wstring_view what) {
    return std::any_of(std::begin(kPlacementKeys), std::end(kPlacementKeys), [&](const wchar_t *k) { return what == k; });
}

bool AcceptsPlacementValue(std::wstring_view what, const std::wstring &value) {
    if (what == L"anchor") return std::any_of(std::begin(kAnchors), std::end(kAnchors), [&](const wchar_t *a) { return value == a; });
    double v = 0;
    if (!ParseNumber(value, &v)) return false;
    return what == L"size" ? v >= kPartSizeMin && v <= kPartSizeMax : v >= -kPartOffsetLimit && v <= kPartOffsetLimit;
}

}  // namespace

const Setting *Part::FindSetting(std::wstring_view settingId) const {
    for (const Setting &s : settings)
        if (s.base.id == settingId) return &s;
    return nullptr;
}

bool IsPartKey(std::wstring_view key, std::wstring *instance, std::wstring *what) {
    const size_t dot = key.find(L'.');
    if (dot == std::wstring_view::npos || key.find(L'.', dot + 1) != std::wstring_view::npos) return false;
    const std::wstring_view id = key.substr(0, dot), name = key.substr(dot + 1);
    if (!IsInstanceShape(id) || !skin::IsSettingId(std::wstring(name))) return false;
    if (instance) *instance = std::wstring(id);
    if (what) *what = std::wstring(name);
    return true;
}

const Part *KindOf(const Manifest &m, std::wstring_view instance, size_t *kind) {
    for (size_t i = 0; i < m.parts.size(); ++i)
        if (m.parts[i].id == instance) {
            if (kind) *kind = i;
            return &m.parts[i];
        }
    // <part id>-<n>: a number without leading zeros, 2 to the part's max.
    for (size_t i = 0; i < m.parts.size(); ++i) {
        const Part &p = m.parts[i];
        if (instance.size() < p.id.size() + 2 || instance.compare(0, p.id.size(), p.id) != 0 || instance[p.id.size()] != L'-') continue;
        const std::wstring_view digits = instance.substr(p.id.size() + 1);
        if (digits.size() > 2 || digits[0] == L'0' ||
            std::any_of(digits.begin(), digits.end(), [](wchar_t c) { return c < L'0' || c > L'9'; }))
            continue;
        const size_t n = (size_t)std::stoi(std::wstring(digits));
        if (n < 2 || n > p.max) continue;
        if (kind) *kind = i;
        return &p;
    }
    return nullptr;
}

bool AcceptsPartValue(const Manifest &m, const std::wstring &key, const std::wstring &value) {
    std::wstring instance, what;
    if (!IsPartKey(key, &instance, &what)) return false;
    const Part *p = KindOf(m, instance, nullptr);
    if (!p) return false;
    // Only an instance the person added says which part it is; the first of a part always is.
    if (what == L"part") return instance != p->id && value == p->id;
    if (IsPlacementKey(what)) return AcceptsPlacementValue(what, value);
    const Setting *s = p->FindSetting(what);
    return s && Accepts(*s, value);
}

std::vector<Instance> Instances(const Manifest &m, const std::map<std::wstring, std::wstring> &theme) {
    std::vector<Instance> out;
    for (size_t k = 0; k < m.parts.size(); ++k) {
        const Part &p = m.parts[k];
        std::vector<std::wstring> ids{p.id};
        for (size_t n = 2; n <= p.max; ++n) {
            const std::wstring id = p.id + L"-" + std::to_wstring(n);
            const auto it = theme.find(id + L".part");
            if (it != theme.end() && it->second == p.id) ids.push_back(id);
        }
        const size_t first = out.size();
        for (const std::wstring &id : ids) {
            Instance in;
            in.id = id;
            in.part = &p;
            in.kind = k;
            in.added = id != p.id;
            for (const Setting &s : p.settings) {
                const auto it = theme.find(id + L"." + s.base.id);
                std::wstring v = it != theme.end() && Accepts(s, it->second) ? it->second : L"";
                if (s.unique) {
                    // Held by an instance of this part before this one; a shared option never is.
                    const auto taken = [&](const std::wstring &x) {
                        if (s.shared.count(x)) return false;
                        for (size_t j = first; j < out.size(); ++j)
                            if (out[j].values.at(s.base.id) == x) return true;
                        return false;
                    };
                    if (v.empty() || taken(v)) {
                        v.clear();
                        if (!taken(s.base.fallback)) v = s.base.fallback;
                        for (size_t o = 0; v.empty() && o < s.base.options.size(); ++o)
                            if (!taken(s.base.options[o].value)) v = s.base.options[o].value;
                        if (v.empty()) v = s.base.fallback;
                    }
                } else if (v.empty()) {
                    v = s.base.fallback;
                }
                in.values[s.base.id] = v;
            }
            out.push_back(std::move(in));
        }
    }
    return out;
}

bool NextInstance(const Manifest &m, const std::map<std::wstring, std::wstring> &theme, const std::wstring &partId, std::wstring *instance,
                  std::map<std::wstring, std::wstring> *values) {
    size_t kind = 0;
    const Part *p = m.FindPart(partId);
    if (!p || !KindOf(m, partId, &kind)) return false;
    std::vector<Instance> all = Instances(m, theme);
    std::vector<const Instance *> mine;
    for (const Instance &in : all)
        if (in.kind == kind) mine.push_back(&in);
    if (mine.size() >= p->max) return false;
    std::wstring id;
    for (size_t n = 2; n <= p->max && id.empty(); ++n) {
        const std::wstring candidate = p->id + L"-" + std::to_wstring(n);
        if (std::none_of(mine.begin(), mine.end(), [&](const Instance *in) { return in->id == candidate; })) id = candidate;
    }
    if (id.empty()) return false;
    std::map<std::wstring, std::wstring> start;
    for (const Setting &s : p->settings) {
        if (!s.unique) continue;
        std::wstring free;
        for (const skin::Option &o : s.base.options)
            if (free.empty() && (s.shared.count(o.value) ||
                                 std::none_of(mine.begin(), mine.end(), [&](const Instance *in) { return in->values.at(s.base.id) == o.value; })))
                free = o.value;
        if (free.empty()) return false;
        start[s.base.id] = free;
    }
    if (instance) *instance = id;
    if (values) *values = start;
    return true;
}

std::wstring LabelOf(const Part &p, std::wstring_view language) {
    const auto it = p.labels.find(std::wstring(language));
    return it != p.labels.end() && !it->second.empty() ? it->second : p.label;
}

std::wstring LabelOf(const Layer &l, std::wstring_view language) {
    const auto it = l.labels.find(std::wstring(language));
    return it != l.labels.end() && !it->second.empty() ? it->second : l.label;
}

namespace {

// An instance's placement as the theme gives it: false unless all four keys are there and taken.
struct Place {
    int col = 1, row = 1;
    double ox = 0, oy = 0, size = 0;
};
bool PlaceOf(const std::map<std::wstring, std::wstring> &theme, const std::wstring &instance, Place *out) {
    std::wstring v[4];
    for (size_t i = 0; i < 4; ++i) {
        const auto it = theme.find(instance + L"." + kPlacementKeys[i]);
        if (it == theme.end() || !AcceptsPlacementValue(kPlacementKeys[i], it->second)) return false;
        v[i] = it->second;
    }
    const auto at = std::find_if(std::begin(kAnchors), std::end(kAnchors), [&](const wchar_t *a) { return v[0] == a; });
    const int index = (int)(at - std::begin(kAnchors));
    out->col = index % 3, out->row = index / 3;
    ParseNumber(v[1], &out->ox);
    ParseNumber(v[2], &out->oy);
    ParseNumber(v[3], &out->size);
    return true;
}

// Moves a box's near edge, at `lo`, `size` long, so that at least a quarter of it stays on a display
// `limit` long: the rule a component's panel keeps (render/src/skinview.cpp PanelShift), but for one
// thing -- a box at least as long as the display is not centred on it. The theme page keeps the same
// (app/web/src/editor/geometry.ts edgeRange, Geometry.part).
double Kept(double lo, double size, double limit) { return std::clamp(lo, -0.75 * size, limit - 0.25 * size); }

}  // namespace

bool Placed(const Manifest &m, const std::map<std::wstring, std::wstring> &theme, const std::wstring &instance) {
    Place place;
    return KindOf(m, instance) && PlaceOf(theme, instance, &place);
}

bool BoxOf(const Manifest &m, const std::map<std::wstring, std::wstring> &theme, const std::wstring &instance, int width, int height,
           pluginipc::Rect *box) {
    Place place;
    const Part *p = KindOf(m, instance);
    if (!p || width <= 0 || height <= 0 || !PlaceOf(theme, instance, &place)) return false;
    const double W = width, H = height, h = place.size / 100 * H, w = h * p->aspect;
    // The point of the display it is anchored to, and the same point of its box, apart by the offsets.
    const double ax = place.col * W / 2, ay = place.row * H / 2;
    const double left = Kept(ax + place.ox / 100 * W - place.col * w / 2, w, W);
    const double top = Kept(ay + place.oy / 100 * H - place.row * h / 2, h, H);
    box->x = (int32_t)std::lround(left);
    box->y = (int32_t)std::lround(top);
    box->w = std::max<int32_t>(1, (int32_t)std::lround(w));
    box->h = std::max<int32_t>(1, (int32_t)std::lround(h));
    return true;
}

std::vector<pluginipc::Part> EngineParts(const Manifest &m, const std::map<std::wstring, std::wstring> &theme, int width, int height) {
    std::vector<pluginipc::Part> out;
    for (const Instance &in : Instances(m, theme)) {
        if (out.size() >= pluginipc::kPartSlots) break;
        pluginipc::Part slot;
        const std::string id = ToUtf8(in.id);  // a-z, 0-9 and '-', at most 20
        memcpy(slot.id, id.data(), std::min(id.size(), sizeof(slot.id) - 1));
        slot.kind = (uint32_t)in.kind;
        slot.page = (uint32_t)in.part->page;
        if (BoxOf(m, theme, in.id, width, height, &slot.box)) slot.flags |= pluginipc::kPartPlaced;
        out.push_back(slot);
    }
    return out;
}

std::wstring Manifest::Name(std::wstring_view language) const {
    for (const auto &[lang, name] : names)
        if (lang == language) return name;
    const auto hans = names.find(L"zh-Hans");
    if (hans != names.end()) return hans->second;
    return names.empty() ? std::wstring() : names.begin()->second;
}

bool ParseManifest(std::string_view utf8, Manifest *out, std::wstring *why) {
    xml::Limits limits;
    limits.bytes = package::kMaxPluginManifestBytes;
    limits.depth = 6;  // plugin > settings > group > choice > option > tr
    limits.elements = 4096;
    limits.attributes = 16;
    xml::Element root;
    std::wstring error;
    if (!xml::Parse(utf8, &root, &error, limits)) return Fail(why, error);
    Manifest m;
    ManifestReader reader(&m);
    if (!reader.Read(root)) return Fail(why, reader.error());
    *out = std::move(m);
    return true;
}

bool IsVersion(std::wstring_view version) {
    size_t parts = 0, digits = 0;
    for (size_t i = 0; i <= version.size(); ++i) {
        if (i == version.size() || version[i] == L'.') {
            if (!digits || ++parts > 4) return false;
            digits = 0;
        } else if (version[i] >= L'0' && version[i] <= L'9') {
            if (++digits > 9) return false;
        } else {
            return false;
        }
    }
    return true;
}

int CompareVersions(std::wstring_view a, std::wstring_view b) {
    auto next = [](std::wstring_view &s) {
        long long n = 0;
        size_t i = 0;
        for (; i < s.size() && s[i] != L'.'; ++i) n = n * 10 + (s[i] - L'0');
        s.remove_prefix(i < s.size() ? i + 1 : i);
        return n;
    };
    while (!a.empty() || !b.empty()) {
        const long long x = next(a), y = next(b);
        if (x != y) return x < y ? -1 : 1;
    }
    return 0;
}

bool Accepts(const Setting &s, const std::wstring &value) {
    if (!s.file.empty()) return value.empty() || files::IsFileId(value);
    switch (s.base.kind) {
    case skin::SettingKind::Toggle:
    case skin::SettingKind::Choice:
        return std::any_of(s.base.options.begin(), s.base.options.end(), [&](const skin::Option &o) { return o.value == value; });
    case skin::SettingKind::Number: {
        double v = 0;
        return ParseNumber(value, &v) && v >= s.base.min && v <= s.base.max;
    }
    case skin::SettingKind::Color:
        return IsColour(value);
    default:
        return false;
    }
}

std::map<std::wstring, std::wstring> Migrated(const Manifest &m, const std::map<std::wstring, std::wstring> &theme) {
    std::map<std::wstring, std::wstring> values = theme;
    for (const auto &[from, to] : m.migrate) {
        const auto old = values.find(from);
        if (old == values.end()) continue;
        if (!values.count(to)) values[to] = old->second;
        values.erase(old);
    }
    return values;
}

std::wstring ValueOf(const Manifest &m, const std::map<std::wstring, std::wstring> &theme, const std::wstring &settingId) {
    const Setting *s = m.FindSetting(settingId);
    if (!s) return L"";
    const std::map<std::wstring, std::wstring> values = Migrated(m, theme);
    const auto it = values.find(settingId);
    return it != values.end() && Accepts(*s, it->second) ? it->second : s->base.fallback;
}

bool Shown(const Manifest &m, const std::map<std::wstring, std::wstring> &theme, const Setting &s) {
    // Along the settings each names in turn: a setting another hides hides those that follow it. As
    // many steps as there are settings, so names that go round in a ring end.
    const Setting *at = &s;
    for (size_t step = 0; at && !at->when.empty() && step <= m.settings.size(); ++step) {
        std::wstring w = at->when;
        const bool negated = w[0] == L'!';
        if (negated) w.erase(0, 1);
        if (w.size() < 2 || w[0] != L'$') return true;
        const size_t eq = w.find(L'=');
        const std::wstring id = w.substr(1, eq == std::wstring::npos ? std::wstring::npos : eq - 1);
        const std::wstring value = ValueOf(m, theme, id);
        // As a scene reads its own (scenegraph.h): "$id" holds while that value is "on".
        const bool holds = eq == std::wstring::npos ? value == L"on" : value == w.substr(eq + 1);
        if (negated == holds) return false;
        at = m.FindSetting(id);
    }
    return true;
}

bool IsSound(const Setting &s) {
    if (s.file == L"audio") return true;
    if (s.base.kind != skin::SettingKind::Number) return false;
    constexpr std::wstring_view kVolume = L"volume", kEnd = L"-volume";
    const std::wstring_view id = s.base.id;
    return id == kVolume || (id.size() > kEnd.size() && id.substr(id.size() - kEnd.size()) == kEnd);
}

Text TextOf(const Setting &s, std::wstring_view language) {
    Text t{s.base.label, s.base.detail};
    const auto it = s.texts.find(std::wstring(language));
    if (it == s.texts.end()) return t;
    if (!it->second.label.empty()) t.label = it->second.label;
    if (!it->second.detail.empty()) t.detail = it->second.detail;
    return t;
}

std::wstring GroupOf(const Setting &s, std::wstring_view language) {
    const auto it = s.groupTexts.find(std::wstring(language));
    return it != s.groupTexts.end() && !it->second.empty() ? it->second : s.group;
}

std::wstring OptionOf(const Setting &s, const skin::Option &o, std::wstring_view language) {
    const auto lang = s.options.find(std::wstring(language));
    if (lang == s.options.end()) return o.label;
    const auto it = lang->second.find(o.value);
    return it != lang->second.end() && !it->second.empty() ? it->second : o.label;
}

std::wstring LibraryFilePath(const Setting &s, const std::wstring &fileId, void *) {
    files::File f;
    const bool there = s.file == L"audio" ? files::LoadSound(fileId, &f) : s.file == L"font" && files::LoadFont(fileId, &f);
    return there ? f.path : L"";
}

std::string EngineValues(const Manifest &m, const std::map<std::wstring, std::wstring> &theme, std::vector<std::wstring> *dropped,
                         FilePath path, void *context) {
    std::map<std::wstring, std::wstring> values = Migrated(m, theme);
    std::string text;
    for (const Setting &s : m.settings) {
        std::wstring value = s.base.fallback;
        const auto it = values.find(s.base.id);
        if (it != values.end()) {
            if (Accepts(s, it->second)) value = it->second;
            else if (dropped) dropped->push_back(s.base.id);
            values.erase(it);
        }
        if (!s.file.empty()) {
            // The plugin's own file, unless the theme names one of the library's that is there.
            const std::wstring where = value.empty() || !path ? L"" : path(s, value, context);
            if (where.empty()) {
                if (!value.empty() && dropped) dropped->push_back(s.base.id);
                continue;
            }
            value = where;
        }
        text += ToUtf8(s.base.id) + "=" + ToUtf8(value) + "\n";
    }
    // Each part instance's own settings, as `<instance>.<setting id>`. Where the parts go is not a
    // setting: it reaches the engine as its parts (EngineParts).
    for (const Instance &in : Instances(m, theme))
        for (const Setting &s : in.part->settings)
            text += ToUtf8(in.id) + "." + ToUtf8(s.base.id) + "=" + ToUtf8(in.values.at(s.base.id)) + "\n";
    if (dropped)
        for (const auto &[id, value] : values)
            if (id != m.layersReplace && !AcceptsPartValue(m, id, value)) dropped->push_back(id);
    return text;
}

const Trust &Maintainer() {
    // The maintainer's public keys, and the plugins released before plugins were signed again. A key
    // that is lost or exposed is taken out here, and a new one put in; a plugin found wanting goes
    // into the withdrawn list, after which no build that lists it installs or starts it.
    static const Trust trust{
        {
            // Made 2026-12-20; SHA-256 of x then y: 86c7a949bdcee7f0d6a121cb4a9e2536db42742847416825f641e4aaf2632a73.
            {{0x1b, 0x42, 0x30, 0x42, 0xf2, 0x9c, 0xa4, 0xe8, 0x33, 0x94, 0x37, 0x81, 0xf9, 0x0e, 0xa2, 0x9c,
              0x02, 0x39, 0x57, 0x97, 0x8c, 0x90, 0x4b, 0x6f, 0x79, 0x8a, 0x85, 0xbf, 0x6d, 0x69, 0x62, 0xb3},
             {0x5f, 0x36, 0xad, 0x25, 0x55, 0xb2, 0x6a, 0x41, 0x93, 0x5e, 0x50, 0x25, 0xc7, 0xe7, 0x04, 0xb9,
              0x14, 0x87, 0x31, 0xb0, 0x85, 0x29, 0x92, 0xe1, 0x70, 0x6a, 0xfb, 0x81, 0xc6, 0x6b, 0x98, 0x79}},
        },
        // plugin.xml of each plugin released unsigned, from 2026-12-02 to 2026-12-19, by SHA-256.
        {
            L"0ab21c052a471b000938d14fc25bb9a7bd160c61bc4f02e82e1a247b5ac98ef8",  // 14850d6f71945310 2.0.0
            L"416be7d5f6f77b03c388955b375dbca11767e9db2f93261a02b37cfb7d9ccbae",  // babef41b6293319d 2.0.0
            L"a82da1dc81dfd8bcb365dc9ead5d216e3ea78a85d1ad0715aa01e677e048d1b9",  // babef41b6293319d 2.1.0
            L"b6dba193471730a717272726ea6674b1ce25a964e673067cd76183524129eb15",  // babef41b6293319d 2.1.1
            L"a4695b0add908b00dc785cc2a1f838696f2493a8366bb3d0a61451a6b9336097",  // babef41b6293319d 2.1.2
            L"ea6adca858d70a2a693a49d73fbc78d7d3f04ddabc98babdfa593cdbccc224f2",  // babef41b6293319d 2.2.0
            L"934e03ef9da34fc9ad80221287b4b9baf7c6cb4f9888bf0ee6b504e349c2cbbb",  // babef41b6293319d 2.2.1
        },
        {},  // withdrawn
    };
    return trust;
}

bool Signs(const Key &key, const void *message, size_t size, const uint8_t *signature, size_t signatureBytes) {
    if (signatureBytes != 64 || size > 0xFFFFFFFFu) return false;
    uint8_t digest[32];
    {
        Provider sha(BCRYPT_SHA256_ALGORITHM);
        if (!sha.h || BCryptHash(sha.h, nullptr, 0, (PUCHAR)message, (ULONG)size, digest, sizeof(digest)) != 0) return false;
    }
    Provider ecdsa(BCRYPT_ECDSA_P256_ALGORITHM);
    if (!ecdsa.h) return false;
    uint8_t blob[sizeof(BCRYPT_ECCKEY_BLOB) + 64];
    auto *header = reinterpret_cast<BCRYPT_ECCKEY_BLOB *>(blob);
    header->dwMagic = BCRYPT_ECDSA_PUBLIC_P256_MAGIC;
    header->cbKey = 32;
    memcpy(blob + sizeof(BCRYPT_ECCKEY_BLOB), key.x, 32);
    memcpy(blob + sizeof(BCRYPT_ECCKEY_BLOB) + 32, key.y, 32);
    BCRYPT_KEY_HANDLE handle = nullptr;
    if (BCryptImportKeyPair(ecdsa.h, nullptr, BCRYPT_ECCPUBLIC_BLOB, &handle, blob, sizeof(blob), 0) != 0) return false;
    const NTSTATUS status = BCryptVerifySignature(handle, nullptr, digest, sizeof(digest), (PUCHAR)signature, 64, 0);
    BCryptDestroyKey(handle);
    return status == 0;
}

bool Vouched(const std::vector<uint8_t> &xml, const std::wstring &sha256, const std::vector<uint8_t> &signature, const Trust &trust) {
    // The hash is taken here again rather than believed: callers pass what they computed, and a
    // mistake there must not let a plugin through.
    const std::wstring sha = Sha256Of(xml.data(), xml.size());
    if (!IsHex64(sha) || sha != sha256) return false;
    if (std::find(trust.withdrawn.begin(), trust.withdrawn.end(), sha) != trust.withdrawn.end()) return false;
    if (std::find(trust.known.begin(), trust.known.end(), sha) != trust.known.end()) return true;
    for (const Key &k : trust.keys)
        if (Signs(k, xml.data(), xml.size(), signature.data(), signature.size())) return true;
    return false;
}

bool OnlyVouched() {
    static const bool only = [] {
        wchar_t self[MAX_PATH * 2];
        const DWORD n = GetModuleFileNameW(nullptr, self, ARRAYSIZE(self));
        // A program that cannot say where it is holds itself to the stricter rule.
        if (n == 0 || n >= ARRAYSIZE(self)) return true;
        return beside::MayCarrySignature(self);
    }();
    return only;
}

bool CheckArchive(const std::wstring &path, Checked *out, std::wstring *why, const Trust &trust) {
    Checked c;
    c.reader = std::make_unique<package::Reader>();
    std::wstring reason;
    if (!c.reader->OpenPlugin(path, &reason)) return Fail(why, reason);
    if (!CheckOpened(&c, why, trust)) return false;
    *out = std::move(c);
    return true;
}

bool CheckArchiveBytes(std::vector<uint8_t> bytes, Checked *out, std::wstring *why, const Trust &trust) {
    Checked c;
    c.reader = std::make_unique<package::Reader>();
    std::wstring reason;
    if (!c.reader->OpenPluginBytes(std::move(bytes), &reason)) return Fail(why, reason);
    if (!CheckOpened(&c, why, trust)) return false;
    *out = std::move(c);
    return true;
}

bool CheckArchiveHandle(HANDLE file, Checked *out, std::wstring *why, const Trust &trust) {
    Checked c;
    c.reader = std::make_unique<package::Reader>();
    std::wstring reason;
    if (!c.reader->OpenPluginHandle(file, &reason)) return Fail(why, reason);
    if (!CheckOpened(&c, why, trust)) return false;
    *out = std::move(c);
    return true;
}

std::wstring LocalPath(const std::wstring &dir, std::string_view path) {
    std::wstring out = dir + L"\\";
    for (char c : path) out += c == '/' ? L'\\' : (wchar_t)(unsigned char)c;
    return out;
}

bool CheckInstalled(const std::wstring &dir, Manifest *out, std::wstring *why, const Trust &trust, bool onlyVouched) {
    std::vector<uint8_t> xml, ini;
    std::wstring reason;
    const std::wstring xmlPath = dir + L"\\" + kManifestName, iniPath = dir + L"\\wallpaper.ini";
    // What the elevated helper recorded when it installed the plugin: the SHA-256 of the plugin.xml it
    // wrote, which pins every file that plugin.xml lists.
    WallpaperInfo installed;
    if (!secure::IsTrusted(iniPath, &reason)) return Fail(why, L"wallpaper.ini " + reason);
    if (!secure::ReadFileBytes(iniPath, &ini, 64 * 1024)) return Fail(why, L"wallpaper.ini could not be read");
    std::string_view iniText((const char *)ini.data(), ini.size());
    if (iniText.size() >= 3 && iniText.substr(0, 3) == "\xEF\xBB\xBF") iniText.remove_prefix(3);
    if (!ParseWallpaperInfo(FromUtf8(iniText), &installed, &reason)) return Fail(why, L"wallpaper.ini " + reason);
    if (installed.kind != WallpaperKind::Plugin || installed.sha256.empty())
        return Fail(why, L"has no record of what was installed; install it again");
    if (!secure::IsTrusted(xmlPath, &reason)) return Fail(why, L"plugin.xml " + reason);
    if (!secure::ReadFileBytes(xmlPath, &xml, package::kMaxPluginManifestBytes)) return Fail(why, L"plugin.xml could not be read");
    if (Sha256Of(xml.data(), xml.size()) != installed.sha256) return Fail(why, L"plugin.xml is not the one that was installed");
    // Withdrawn plugins are not started by any build; one the maintainer does not vouch for, not by
    // a build that carries a signature.
    if (std::find(trust.withdrawn.begin(), trust.withdrawn.end(), installed.sha256) != trust.withdrawn.end())
        return Fail(why, L"has been withdrawn");
    if (onlyVouched) {
        std::vector<uint8_t> sig;
        const std::wstring sigPath = dir + L"\\" + kSignatureName;
        if (GetFileAttributesW(sigPath.c_str()) != INVALID_FILE_ATTRIBUTES) {
            if (!secure::IsTrusted(sigPath, &reason)) return Fail(why, L"plugin.sig " + reason);
            if (!secure::ReadFileBytes(sigPath, &sig, package::kPluginSignatureBytes)) return Fail(why, L"plugin.sig could not be read");
        }
        if (!Vouched(xml, installed.sha256, sig, trust)) return Fail(why, kNotVouched);
    }
    Manifest m;
    if (!ParseManifest(std::string_view((const char *)xml.data(), xml.size()), &m, &reason)) return Fail(why, L"plugin.xml " + reason);
    if (m.version != installed.pluginVersion) return Fail(why, L"plugin.xml and wallpaper.ini disagree");
    if (m.contract != kContract) return Fail(why, Format(L"is made for contract %d", m.contract));
    if (m.engine.empty()) return Fail(why, std::wstring(L"has no engine for ") + Architecture());
    for (const File &f : m.files) {
        if (f.path.compare(0, 7, "engine/") != 0) continue;
        const std::wstring path = LocalPath(dir, f.path);
        uint64_t bytes = 0;
        std::wstring sha;
        if (!secure::IsTrusted(path, &reason)) return Fail(why, FromUtf8(f.path) + L" " + reason);
        if (!HashFile(path, &bytes, &sha, &reason)) return Fail(why, FromUtf8(f.path) + L" " + reason);
        if (bytes != f.bytes || sha != f.sha256) return Fail(why, FromUtf8(f.path) + L" is not the file that was installed");
    }
    *out = std::move(m);
    return true;
}

bool EndProcessesIn(const std::wstring &dir, DWORD waitMs, int *ended) {
    if (ended) *ended = 0;
    if (dir.empty()) return true;
    const std::wstring prefix = dir + L"\\";
    // A program a plugin started runs as SYSTEM, whose processes an elevated administrator opens to
    // end only with this privilege; SYSTEM itself needs none. Turned on only while this runs, and put
    // back as it was when it returns: nothing else the elevated helper or the uninstaller does is done
    // with it.
    struct Debugging {
        HANDLE token = nullptr;
        TOKEN_PRIVILEGES before{};  // what was changed, as it was: nothing when it was on already
        Debugging() {
            if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &token)) {
                token = nullptr;
                return;
            }
            TOKEN_PRIVILEGES tp{};
            tp.PrivilegeCount = 1;
            tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
            DWORD size = 0;
            if (!LookupPrivilegeValueW(nullptr, SE_DEBUG_NAME, &tp.Privileges[0].Luid) ||
                !AdjustTokenPrivileges(token, FALSE, &tp, sizeof(before), &before, &size))
                before.PrivilegeCount = 0;
        }
        ~Debugging() {
            if (token && before.PrivilegeCount) AdjustTokenPrivileges(token, FALSE, &before, 0, nullptr, nullptr);
            if (token) CloseHandle(token);
        }
    } debugging;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return false;
    std::vector<HANDLE> ending;
    bool ok = true;
    PROCESSENTRY32W e{};
    e.dwSize = sizeof(e);
    for (BOOL more = Process32FirstW(snap, &e); more; more = Process32NextW(snap, &e)) {
        if (e.th32ProcessID == 0 || e.th32ProcessID == GetCurrentProcessId()) continue;
        HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, e.th32ProcessID);
        if (!h) continue;
        wchar_t image[MAX_PATH * 2];
        DWORD n = ARRAYSIZE(image);
        const bool inside = QueryFullProcessImageNameW(h, 0, image, &n) && n > prefix.size() &&
                            EqualsNoCase(std::wstring_view(image, prefix.size()), prefix);
        CloseHandle(h);
        if (!inside) continue;
        h = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, e.th32ProcessID);
        if (!h || !TerminateProcess(h, 1)) {
            ok = false;
            if (h) CloseHandle(h);
            continue;
        }
        ending.push_back(h);
    }
    CloseHandle(snap);
    const ULONGLONG until = GetTickCount64() + waitMs;
    for (HANDLE h : ending) {
        const ULONGLONG now = GetTickCount64();
        if (WaitForSingleObject(h, now < until ? (DWORD)(until - now) : 0) != WAIT_OBJECT_0) ok = false;
        else if (ended) ++*ended;
        CloseHandle(h);
    }
    return ok;
}

std::wstring RunsPath() { return paths::DataDir() + L"\\plugin-runs.ini"; }

namespace {

bool IsHow(std::wstring_view how) {
    for (const wchar_t *word : {L"ended", L"exited", L"failed", L"stalled", L"handover", L"unresponsive", L"refused"})
        if (how == word) return true;
    return false;
}

// One line of printable text, at most `limit` characters.
std::wstring Line(std::wstring_view text, size_t limit) {
    std::wstring out;
    for (wchar_t c : text) {
        if (out.size() >= limit) break;
        out += c < 0x20 || c == 0x7F ? L' ' : c;
    }
    return out;
}

bool IsWhen(std::wstring_view when) {
    // 2026-11-28T09:30:00
    if (when.size() != 19) return false;
    for (size_t i = 0; i < when.size(); ++i) {
        const wchar_t c = when[i];
        const bool sep = i == 4 || i == 7 ? c == L'-' : i == 10 ? c == L'T' : i == 13 || i == 16 ? c == L':' : c >= L'0' && c <= L'9';
        if (!sep) return false;
    }
    return true;
}

}  // namespace

std::wstring SerializeRuns(const std::map<std::wstring, Run> &runs) {
    std::wstring out;
    size_t n = 0;
    for (const auto &[id, r] : runs) {
        if (++n > kMaxRuns) break;
        out += id + L" = " + r.version + L"," + r.when + L"," + r.how + L"," + std::to_wstring(r.failures) + L"," +
               Line(r.what, 240) + L"\r\n";
    }
    return out;
}

std::map<std::wstring, Run> ParseRuns(std::string_view utf8) {
    std::map<std::wstring, Run> runs;
    const std::wstring text = FromUtf8(utf8);
    size_t start = 0;
    while (start < text.size() && runs.size() < kMaxRuns) {
        size_t end = text.find(L'\n', start);
        if (end == std::wstring::npos) end = text.size();
        const std::wstring_view line = Trim(std::wstring_view(text).substr(start, end - start));
        start = end + 1;
        const size_t eq = line.find(L'=');
        if (eq == std::wstring_view::npos) continue;
        const std::wstring id(Trim(line.substr(0, eq)));
        std::wstring_view rest = Trim(line.substr(eq + 1));
        std::wstring_view fields[4];
        bool whole = true;
        for (std::wstring_view &f : fields) {
            const size_t comma = rest.find(L',');
            if (comma == std::wstring_view::npos) {
                whole = false;
                break;
            }
            f = rest.substr(0, comma);
            rest.remove_prefix(comma + 1);
        }
        long long failures = 0;
        if (!whole || !IsLowerHex(id, 16) || !IsVersion(fields[0]) || !IsWhen(fields[1]) || !IsHow(fields[2]) ||
            !ParseInt(fields[3], &failures) || failures < 0 || failures > 3)
            continue;
        runs[id] = {std::wstring(fields[0]), std::wstring(fields[1]), std::wstring(fields[2]), (int)failures, Line(rest, 240)};
    }
    return runs;
}

std::map<std::wstring, Run> ReadRuns() {
    std::wstring why;
    std::vector<uint8_t> bytes;
    if (!secure::IsTrusted(RunsPath(), &why) || !secure::ReadFileBytes(RunsPath(), &bytes, 64 * 1024)) return {};
    return ParseRuns(std::string_view((const char *)bytes.data(), bytes.size()));
}

bool RecordRun(const std::wstring &id, Run run) {
    std::wstring why;
    if (!IsLowerHex(id, 16) || !IsHow(run.how) || !secure::IsTrustedDirectory(paths::DataDir(), &why)) return false;
    std::map<std::wstring, Run> runs = ReadRuns();
    for (auto it = runs.begin(); it != runs.end();)
        it = GetFileAttributesW(WallpaperDir(it->first).c_str()) == INVALID_FILE_ATTRIBUTES ? runs.erase(it) : std::next(it);
    SYSTEMTIME st;
    GetLocalTime(&st);
    run.when = Format(L"%04u-%02u-%02uT%02u:%02u:%02u", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    run.failures = std::clamp(run.failures, 0, kMaxFailures);
    run.what = Line(run.what, 240);
    runs[id] = std::move(run);
    const std::string text = ToUtf8(SerializeRuns(runs));
    return secure::WriteBytes(RunsPath(), text.data(), text.size()) == ERROR_SUCCESS;
}

std::wstring HealthPath() { return paths::DataDir() + L"\\plugin-health.ini"; }

std::string SerializeHealth(const Health &h) {
    return ToUtf8(h.id + L"=" + h.version + L"," + std::to_wstring(std::clamp(h.failures, 0, kMaxFailures)) + L"\n");
}

bool ParseHealth(std::string_view utf8, Health *out) {
    const std::wstring text = FromUtf8(utf8);
    const std::wstring_view line = Trim(text);
    const size_t eq = line.find(L'=');
    if (eq == std::wstring_view::npos) return false;
    const size_t comma = line.find(L',', eq);
    if (comma == std::wstring_view::npos) return false;
    Health h;
    h.id = std::wstring(line.substr(0, eq));
    h.version = std::wstring(line.substr(eq + 1, comma - eq - 1));
    long long n = 0;
    if (!IsLowerHex(h.id, 16) || !IsVersion(h.version) || !ParseInt(line.substr(comma + 1), &n) || n < 0 || n > kMaxFailures)
        return false;
    h.failures = (int)n;
    *out = std::move(h);
    return true;
}

std::wstring StatesDir() { return paths::DataDir() + L"\\plugins"; }

std::wstring StateDir(const std::wstring &pluginId, const std::wstring &themeId) {
    return StatesDir() + L"\\" + pluginId + L"\\" + themeId;
}

std::wstring RoomPath(const std::wstring &pluginId, const std::wstring &themeId) {
    return StillsDir() + L"\\" + themeId + L"-" + pluginId + kRoomExtension;
}

std::string SerializeRoom(const Room &room) {
    return "revision=" + std::to_string(room.revision) + "\r\nroom=" + room.name + "\r\n";
}

bool ParseRoom(std::string_view text, Room *out) {
    Room r;
    bool haveRevision = false;
    size_t start = 0;
    while (start < text.size()) {
        size_t end = text.find('\n', start);
        if (end == std::string_view::npos) end = text.size();
        std::string_view line = text.substr(start, end - start);
        start = end + 1;
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        if (line.empty()) continue;
        const size_t eq = line.find('=');
        if (eq == std::string_view::npos) return false;
        const std::string_view key = line.substr(0, eq), value = line.substr(eq + 1);
        if (key == "revision") {
            if (haveRevision || value.empty() || value.size() > 10) return false;
            long long n = 0;
            for (char c : value) {
                if (c < '0' || c > '9') return false;
                n = n * 10 + (c - '0');
            }
            if (n > 0x7FFFFFFF) return false;
            r.revision = (long)n;
            haveRevision = true;
        } else if (key == "room") {
            if (value.size() > 63) return false;
            for (char c : value)
                if ((unsigned char)c < 0x20 || (unsigned char)c > 0x7E) return false;
            r.name = std::string(value);
        }
    }
    if (!haveRevision) return false;
    *out = std::move(r);
    return true;
}

bool ReadRoom(const std::wstring &pluginId, const std::wstring &themeId, Room *out) {
    if (!IsLowerHex(pluginId, 16) || !::animelogon::IsThemeId(themeId)) return false;
    const std::wstring path = RoomPath(pluginId, themeId);
    std::wstring why;
    std::vector<uint8_t> bytes;
    if (!secure::IsTrusted(path, &why) || !secure::ReadFileBytes(path, &bytes, 1024)) return false;
    return ParseRoom(std::string_view((const char *)bytes.data(), bytes.size()), out);
}

}  // namespace animelogon::plugin
