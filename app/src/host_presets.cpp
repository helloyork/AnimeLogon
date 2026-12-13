// The author's own presets in the Editor (presetstore.h): Host's members that list them for the page, keep one the
// page has put together, and take them in and out of files.
//
// From the page:
//   presetList {}                  they are read the first time, beside the window's thread; then what is new in the folder
//   presetSave {preset, layer}     keeps `preset` (presets::FromJson); with `layer`, with the pictures those particles wear
//   presetRename {id, name}, presetDelete {id}, presetRestore {id}
//   presetPictures {id}            the pixels of one's pictures, for a layer to wear
//   presetExport {ids, file}       to a file the person picks; only a sandbox's page names one itself
//   presetImport {file} or {bytes, name}   from a file the person picks, or one dropped on the window, in base64
// Each but the first is answered by presetAnswer {op, seq, ok, why, ids, there}: `ids` are those kept, `there` how many of
// a file were there already; `why` a sentence for the person, empty when they picked nothing. To the page besides:
//   presets {list, deleted, unread}   all there are: those that can be used, those deleted that can be had back, and the
//                                  files that could not be read, each with why
//   presetPictures {id, seq, pictures}   each {width, height, bytes}: blue, green, red and alpha, not weighted by it
#include "host.h"

#include <algorithm>

#include "animelogon/i18n.h"
#include "animelogon/log.h"
#include "animelogon/paths.h"
#include "animelogon/secure.h"
#include "animelogon/text.h"
#include "animelogon/xml.h"
#include "base64.h"
#include "sceneedit.h"
#include "scratch.h"

using namespace animelogon;

namespace app {
namespace {

std::wstring Sentence(const presets::Refusal &why) {
    using presets::Refused;
    const auto with = [&](const char *key) { return i18n::Tr(key, {{L"name", why.name}, {L"detail", why.detail}}); };
    switch (why.why) {
    case Refused::None: return {};
    case Refused::Unreadable: return i18n::Tr("preset.refused.unreadable");
    case Refused::NotPresets: return i18n::Tr("preset.refused.other");
    case Refused::Damaged: return i18n::Tr("preset.refused.damaged");
    case Refused::Newer: return i18n::Tr("preset.refused.newer");
    case Refused::TooLarge: return i18n::Tr("preset.refused.large", {{L"n", std::to_wstring(presets::kMaxFileBytes / 1024 / 1024)}});
    case Refused::Unknown: return why.name.empty() ? with("preset.refused.unknown") : with("preset.refused.unknown_in");
    case Refused::BadPicture: return with("preset.refused.picture");
    case Refused::TooMany: return i18n::Tr("preset.refused.many", {{L"n", std::to_wstring(presets::kMaxKept)}});
    case Refused::Disk: return i18n::Tr("preset.refused.disk");
    case Refused::Gone: return i18n::Tr("preset.refused.gone");
    }
    return {};
}

// What the particles layer `layer` of a project's scene wears, by the names of its pixels.
std::vector<std::wstring> WornBy(const scenedraft::State &scene, const std::wstring &layer) {
    std::vector<std::wstring> out;
    scenegraph::Document d;
    if (!scenegraph::Parse(scene.document, scenegraph::Mode::Package, &d, nullptr)) return out;
    const std::function<void(const xml::Element &)> look = [&](const xml::Element &e) {
        const std::wstring *id = e.Find(L"id"), *source = e.Find(L"source");
        if (e.name == L"particles" && id && *id == layer && source)
            for (size_t at = 0; at < source->size();) {
                const size_t end = std::min(source->find(L' ', at), source->size());
                const auto pixels = scene.pixels.find(source->substr(at, end - at));
                if (pixels != scene.pixels.end()) out.push_back(pixels->second);
                at = end + 1;
            }
        for (const xml::Element &c : e.children) look(c);
    };
    look(d.xml);
    return out;
}

}  // namespace

void Host::OnPresetMessage(const std::wstring &op, const json::Value &m) {
    if (op == L"presetList") {
        if (presetsRead_) {
            presets_.Refresh();
            return SendPresets();
        }
        if (presetReading_) return;
        presetReading_ = std::make_unique<Messaging>(hwnd_, kPresetsRead);
        presetReading_->Run(1, [into = presetsFound_, dir = presets_.dir()] {
            const ULONGLONG began = GetTickCount64();
            presets::Tidy(dir);
            *into = presets::Scan(dir);
            ALOG(L"presets: %zu read in %llu ms", into->kept.size(), GetTickCount64() - began);
            return std::wstring();
        });
        return;
    }
    const int seq = (int)m[L"seq"].Num();
    const std::wstring id = m[L"id"].Str();
    if (op == L"presetPictures") {
        json::Writer w;
        w.BeginObject().Member(L"type", L"presetPictures").Member(L"id", id).Member(L"seq", seq).Key(L"pictures").BeginArray();
        if (const auto preset = presets_.Find(id))
            for (const presets::Picture &picture : preset->pictures)
                if (const scenedraft::PixelsRef p = presets::Decode(picture))
                    w.BeginObject().Member(L"width", p->width).Member(L"height", p->height).Member(L"bytes", ToBase64(p->bytes)).EndObject();
        w.EndArray().EndObject();
        return Send(w);
    }
    // What is changed before the first reading has ended finds the folder itself.
    presets::Refusal why;
    std::vector<std::wstring> ids;
    size_t there = 0;
    bool ok = false;
    if (op == L"presetSave") {
        presets::Preset preset = presets::FromJson(m[L"preset"]);
        ok = true;
        if (const std::wstring layer = m[L"layer"].Str(); !layer.empty() && projects_.open() && projects_.now().animation)
            for (const std::wstring &name : WornBy(projects_.now().animation->scene, layer)) {
                const scenedraft::PixelsRef pixels = projects_.folder()->Get(name);
                presets::Picture picture;
                // As large as particles wear them; those of a theme from elsewhere may be larger.
                ok = ok && pixels && presets::Encode(sceneedit::Worn(*pixels), &picture);
                preset.pictures.push_back(std::move(picture));
            }
        if (!ok) why.why = presets::Refused::BadPicture, why.name = preset.name;
        ok = ok && presets_.Add({std::move(preset)}, false, &ids, &why);
    } else if (op == L"presetRename") {
        ok = presets_.Rename(id, m[L"name"].Str(), &why);
    } else if (op == L"presetDelete") {
        ok = presets_.Delete(id, &why);
    } else if (op == L"presetRestore") {
        ok = presets_.Restore(id, &why);
    } else if (op == L"presetExport") {
        ok = ExportPresets(m, &why);
    } else if (op == L"presetImport") {
        ok = ImportPresets(m, &ids, &there, &why);
    } else {
        ALOG(L"presets: the page asked for what there is not: %s", op.c_str());
        return;
    }
    const std::wstring sentence = Sentence(why);
    if (!ok && !sentence.empty()) ALOG(L"presets: %s refused: %d %s %s", op.c_str(), (int)why.why, why.name.c_str(), why.detail.c_str());
    if (op != L"presetExport") SendPresets();
    json::Writer w;
    w.BeginObject().Member(L"type", L"presetAnswer").Member(L"op", op).Member(L"seq", seq).Member(L"ok", ok).Member(L"why", sentence).Member(L"there", (int)there);
    w.Key(L"ids").BeginArray();
    for (const std::wstring &one : ids) w.String(one);
    w.EndArray().EndObject();
    Send(w);
}

bool Host::ExportPresets(const json::Value &m, presets::Refusal *why) {
    std::vector<presets::Preset> list;
    presets_.Refresh();
    for (const json::Value &id : m[L"ids"].Items())
        if (const auto preset = presets_.Find(id.Str())) list.push_back(*preset);
    if (list.empty()) return why->why = presets::Refused::Gone, false;
    std::wstring path = !paths::Sandbox().empty() && paths::IsPlainAbsolute(m[L"file"].Str()) ? m[L"file"].Str() : std::wstring();
    if (path.empty()) path = PickPresets(hwnd_, true, list.size() == 1 ? list[0].name : i18n::Tr("preset.file_name"));
    if (path.empty()) return false;
    // It is read before it is written: no file leaves here that another Editor would refuse.
    const std::string text = presets::Write(list);
    std::vector<presets::Preset> back;
    if (!presets::Read(reinterpret_cast<const uint8_t *>(text.data()), text.size(), &back, why)) return false;
    if (scratch::WriteFileBytes(path, text.data(), text.size())) return true;
    ALOG(L"presets: %s cannot be written (%lu)", path.c_str(), GetLastError());
    return why->why = presets::Refused::Disk, false;
}

bool Host::ImportPresets(const json::Value &m, std::vector<std::wstring> *ids, size_t *there, presets::Refusal *why) {
    std::vector<uint8_t> bytes;
    if (m[L"bytes"].IsString()) {
        // Dropped on the window. An empty file has no base64, and is none of ours.
        FromBase64(m[L"bytes"].Str(), &bytes);
    } else {
        std::wstring path = !paths::Sandbox().empty() && paths::IsPlainAbsolute(m[L"file"].Str()) ? m[L"file"].Str() : std::wstring();
        if (path.empty()) path = PickPresets(hwnd_, false, L"");
        if (path.empty()) return false;
        WIN32_FILE_ATTRIBUTE_DATA file{};
        const bool known = GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &file) != FALSE;
        if (known && (file.nFileSizeHigh || file.nFileSizeLow > presets::kMaxFileBytes)) return why->why = presets::Refused::TooLarge, false;
        if (!secure::ReadFileBytes(path, &bytes, presets::kMaxFileBytes)) return why->why = presets::Refused::Unreadable, false;
    }
    const HCURSOR was = SetCursor(LoadCursorW(nullptr, IDC_WAIT));
    std::vector<presets::Preset> list;
    bool ok = presets::Read(bytes.data(), bytes.size(), &list, why);
    const size_t count = list.size();
    ok = ok && presets_.Add(std::move(list), true, ids, why);
    if (ok) *there = count - ids->size();
    SetCursor(was);
    return ok;
}

void Host::PresetsRead() {
    if (!presetReading_ || presetReading_->Take().empty()) return;
    presetsRead_ = true;
    presets_.Take(std::move(*presetsFound_));
    *presetsFound_ = {};
    SendPresets();
}

void Host::SendPresets() {
    json::Writer w;
    w.BeginObject().Member(L"type", L"presets").Key(L"list").BeginArray();
    for (const presets::Entry &e : presets_.now().kept) {
        if (!e.preset) continue;
        w.BeginObject().Member(L"id", e.id);
        presets::WriteJson(w, *e.preset);
        w.EndObject();
    }
    w.EndArray().Key(L"deleted").BeginArray();
    // The last deleted first.
    std::vector<const presets::Entry *> deleted;
    for (const presets::Entry &e : presets_.now().deleted)
        if (e.preset) deleted.push_back(&e);
    std::stable_sort(deleted.begin(), deleted.end(), [](const presets::Entry *a, const presets::Entry *b) { return a->time > b->time; });
    for (const presets::Entry *e : deleted)
        w.BeginObject().Member(L"id", e->id).Member(L"kind", presets::Word(e->preset->kind)).Member(L"name", e->preset->name).Member(L"as", e->preset->type).EndObject();
    w.EndArray().Key(L"unread").BeginArray();
    for (const presets::Entry &e : presets_.now().kept)
        if (!e.preset) w.BeginObject().Member(L"id", e.id).Member(L"why", Sentence(e.why)).EndObject();
    w.EndArray().EndObject();
    Send(w);
}

}  // namespace app
