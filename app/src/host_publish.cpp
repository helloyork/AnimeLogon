// What the person published to the Steam Workshop, in the Steam edition only: the list of it, publishing
// a theme, component or project of theirs or updating the item it became, changing what Steam says about an item, and deleting
// one. These are Host's members for the Editor's list and the page's publish dialog. The dialog is opened from here
// once the theme may be published; its preview picture is drawn in a child process while the person
// fills it in (themepreview.h). Then the item's folder is made on `publisher_` (workshop_publish.h) and
// given to the helper, which uploads it (steam/PROTOCOL.md `publish`). It counts as an export: one
// export or import at a time, with the busy bar up until Steam has answered.
//
// A project is published as the theme it is built as, which nothing but the item's folder and a library made
// for the purpose get (projectbuild::Pack): packed before its preview picture is drawn, from what was packed.
// Which item it is is kept in its folder once Steam has taken an upload, and before that, as a theme's is, in
// workshop.ini.
#include "host.h"

#include <algorithm>
#include <ctime>

#include "animelogon/alctext.h"
#include "animelogon/bitmap.h"
#include "animelogon/components.h"
#include "animelogon/i18n.h"
#include "animelogon/log.h"
#include "animelogon/resolve.h"
#include "animelogon/secure.h"
#include "animelogon/theme.h"
#include "animelogon/wallpaper.h"

#include "builtthemes.h"
#include "exporter.h"
#include "importable.h"
#include "scratch.h"

using namespace animelogon;

namespace app {

namespace {

// Steam lists what an account published 50 items at a time; no author is expected to have more.
constexpr int kMostPages = 20;

const char *RefusalKey(steam_workshop::Kind kind, steam_workshop::Refusal refusal) {
    const bool component = kind == steam_workshop::Kind::Component;
    switch (refusal) {
    case steam_workshop::Refusal::BuiltIn: return component ? "publish.refused.built_in_component" : "publish.refused.built_in";
    case steam_workshop::Refusal::Plugin: return component ? "publish.refused.plugin_component" : "publish.refused.plugin";
    case steam_workshop::Refusal::Scene: return "publish.refused.scene";
    case steam_workshop::Refusal::Subscribed: return component ? "publish.refused.subscribed_component" : "publish.refused.subscribed";
    case steam_workshop::Refusal::Credited: return "publish.refused.credited";
    case steam_workshop::Refusal::Brought: return "publish.refused.brought";
    case steam_workshop::Refusal::OldFormat: return "publish.refused.old_format";
    case steam_workshop::Refusal::None: break;
    }
    return "";
}

// Why the helper says an upload failed, for the person: what is known to happen in words, anything
// else by Steam's own name for it.
std::wstring WhyNot(const json::Value &answer) {
    const std::wstring error = answer[L"error"].Str(), message = answer[L"message"].Str();
    static constexpr struct { const wchar_t *name; const char *key; } kKnown[] = {
        {L"not_running", "steam.state.not_running"},
        {L"not_owned", "steam.state.not_owned"},
        {L"helper_failed", "steam.state.helper_failed"},
        {L"helper_exited", "steam.state.helper_exited"},
        {L"InsufficientPrivilege", "publish.error.privilege"},
        {L"Banned", "publish.error.privilege"},
        {L"FileNotFound", "publish.error.gone"},
        {L"LimitExceeded", "publish.error.limit"},
    };
    const std::wstring &name = error == L"steam_error" ? message : error;
    for (const auto &k : kKnown)
        if (name == k.name) return i18n::Tr(k.key);
    return message.empty() ? error : message;
}

std::vector<std::wstring> TagsOf(const json::Value &item) {
    std::vector<std::wstring> tags;
    for (const json::Value &t : item[L"tags"].Items())
        if (t.IsString()) tags.push_back(t.Str());
    return tags;
}

// What an item of Steam's list is, by its tags. One whose first upload failed has none yet: it is what it
// was to be made from.
steam_workshop::Kind KindOf(const json::Value &item, const steam_workshop::Records &records) {
    steam_workshop::Kind kind = steam_workshop::Kind::Theme;
    if (workshop_item::KindOf(TagsOf(item), &kind)) return kind;
    const auto known = records.published.find(item[L"id"].Str());
    return known == records.published.end() ? steam_workshop::Kind::Theme : known->second.kind;
}

void Strings(json::Writer &w, const wchar_t *key, const json::Value &list) {
    w.Key(key).BeginArray();
    for (const json::Value &v : list.Items())
        if (v.IsString()) w.String(v.Str());
    w.EndArray();
}

// Where a picture of something over nothing has anything in it.
RECT Covered(const Picture &p) {
    RECT box{(LONG)p.width, (LONG)p.height, 0, 0};
    for (LONG y = 0; y < (LONG)p.height; ++y)
        for (LONG x = 0; x < (LONG)p.width; ++x)
            if (p.bgra[((size_t)y * p.width + x) * 4 + 3]) {
                box.left = std::min(box.left, x);
                box.right = std::max(box.right, x + 1);
                box.top = std::min(box.top, y);
                box.bottom = y + 1;
            }
    return box;
}

// The fields of a `publish` request that Steam shows; without `descriptors` the item keeps those it has.
void PutDetails(json::Writer &w, const std::wstring &title, const std::wstring &description, const std::wstring &visibility,
                const std::vector<std::wstring> &tags, const std::vector<std::wstring> *descriptors) {
    w.Member(L"title", title).Member(L"description", description).Member(L"visibility", visibility);
    w.Key(L"tags").BeginArray();
    for (const std::wstring &t : tags) w.String(t);
    w.EndArray();
    if (!descriptors) return;
    w.Key(L"descriptors").BeginArray();
    for (const std::wstring &d : *descriptors) w.String(d);
    w.EndArray();
}

}  // namespace

const ComponentEntry *Host::Component(const std::wstring &id) const {
    const std::vector<ComponentEntry> &all = library_.components();
    const auto it = std::find_if(all.begin(), all.end(), [&id](const ComponentEntry &c) { return c.id == id; });
    return it == all.end() ? nullptr : &*it;
}

steam_workshop::Refusal Host::PublishRefusal(steam_workshop::Kind kind, const std::wstring &id) const {
    const steam_workshop::Records records = steam_workshop::LoadRecords(steam_workshop::RecordsPath());
    if (kind == steam_workshop::Kind::Component) {
        const ComponentEntry *c = Component(id);
        if (!c) return steam_workshop::Refusal::BuiltIn;
        return steam_workshop::RefusalFor({id, c->builtIn, !c->builtIn && library_.CameWithPlugin(id), !library_.BroughtBy(id).empty(), !!c->format2}, records);
    }
    const ThemeEntry *e = library_.Entry(id);
    if (!e) return steam_workshop::Refusal::BuiltIn;
    steam_workshop::ThemeSource source;
    source.id = id;
    source.builtIn = e->builtIn;
    source.plugin = !library_.PluginOf(id).empty();
    if (!source.builtIn) {
        source.scene = id == projects_.id() ? projectbuild::BuiltAsScene(*projects_.folder(), projects_.now()) != projectbuild::AsScene::No
                                            : themepreview::RefusalFor(library_.settings(), id, DiskStore()) == themepreview::Refusal::Scene;
        source.workshop = library_.Own(id).credit.workshop;
    }
    return steam_workshop::RefusalFor(source, records);
}

bool Host::StartDialog(steam_workshop::Kind kind, const std::wstring &id, const std::wstring &name) {
    ClosePublish();
    publishDir_ = exporter::NewWorkDir();
    if (publishDir_.empty()) return Problem(i18n::Tr("error.temp_dir")), false;
    publishKind_ = kind;
    publishId_ = id;
    publishName_ = name;
    return true;
}

void Host::OpenPublish(steam_workshop::Kind kind, const std::wstring &id, const std::wstring &item) {
    const bool component = kind == steam_workshop::Kind::Component;
    const ThemeEntry *e = component ? nullptr : library_.Entry(id);
    const ComponentEntry *c = component ? Component(id) : nullptr;
    if ((!e && !c) || RefuseWhileBusy()) return;
    if (const steam_workshop::Refusal refusal = PublishRefusal(kind, id); refusal != steam_workshop::Refusal::None)
        return Problem(i18n::Tr(RefusalKey(kind, refusal)));
    if (!StartDialog(kind, id, e ? e->name : alc::InterfaceText(*c->format2, c->name))) return;
    const steam_workshop::Records records = steam_workshop::LoadRecords(steam_workshop::RecordsPath());
    const auto known = records.published.find(item);
    const bool named = known != records.published.end() && known->second.kind == kind && known->second.id == id;
    json::Writer w;
    w.BeginObject().Member(L"type", L"steamPublishDraft").Member(L"kind", workshop_item::NameOf(kind)).Member(L"source", id);
    w.Member(L"name", publishName_).Member(L"pictures", component ? 0 : (int)library_.PicturesKept(id));
    w.Member(L"description", c ? alc::InterfaceText(*c->format2, c->format2->description) : L"");
    w.Member(L"item", named ? item : records.ItemOf(kind, id)).EndObject();
    Send(w);
    std::wstring error;
    if (ownPreviewFrom_.first == id && !ownPreviewFrom_.second.empty() && TakePreview(ownPreviewFrom_.second, &error)) SendPreviewPicture();
    AskPublished();
}

void Host::OpenPublishProject() {
    if (!steam_ || !projects_.open() || RefuseWhileBusy()) return;
    if (!projects_.Save()) return Problem(i18n::Tr("project.refused.disk"));
    const project::Info info = projects_.folder()->info();
    if (const steam_workshop::Refusal refusal = PublishRefusal(steam_workshop::Kind::Theme, info.id); refusal != steam_workshop::Refusal::None)
        return Problem(i18n::Tr(refusal != steam_workshop::Refusal::Scene ? RefusalKey(steam_workshop::Kind::Theme, refusal)
                                : projectbuild::BuiltAsScene(*projects_.folder(), projects_.now()) == projectbuild::AsScene::Moves ? "project.publish.moves"
                                                                                                                                  : "project.publish.scene"));
    if (!StartDialog(steam_workshop::Kind::Theme, info.id, info.name)) return;
    publishProject_ = projects_.folder()->dir();
    publishTaken_ = projectbuild::Take(*projects_.folder(), projects_.now(), library_.settings());
    if (!publishTaken_) return ClosePublish(), Problem(i18n::Tr("project.refused.none"));
    const workshop_publish::ProjectItem own =
        workshop_publish::ItemOfProject(info, builtthemes::RealFolder(publishProject_), steam_workshop::LoadRecords(steam_workshop::RecordsPath()), builtthemes::Load());
    json::Writer w;
    w.BeginObject().Member(L"type", L"steamPublishDraft").Member(L"kind", workshop_item::NameOf(publishKind_)).Member(L"source", info.id);
    w.Member(L"name", publishName_).Member(L"pictures", (int)library_.PicturesKept(info.id)).Member(L"description", L"");
    w.Member(L"item", own.item).Member(L"copied", own.copied).EndObject();
    Send(w);
    std::wstring error;
    if (ownPreviewFrom_.first == info.id && !ownPreviewFrom_.second.empty() && TakePreview(ownPreviewFrom_.second, &error)) SendPreviewPicture();
    AskPublished();
}

void Host::OpenDetails(const std::wstring &item) {
    const json::Value *own = OwnItem(item);
    if (!own || RefuseWhileBusy() || !StartDialog(KindOf(*own, steam_workshop::LoadRecords(steam_workshop::RecordsPath())), L"", (*own)[L"title"].Str()))
        return;
    json::Writer w;
    w.BeginObject().Member(L"type", L"steamPublishDraft").Member(L"kind", workshop_item::NameOf(publishKind_)).Member(L"source", L"");
    w.Member(L"name", publishName_).Member(L"pictures", 0).Member(L"description", L"").Member(L"item", item).EndObject();
    Send(w);
    std::wstring error;
    if (ownPreviewFrom_.first.empty() && !ownPreviewFrom_.second.empty() && TakePreview(ownPreviewFrom_.second, &error)) SendPreviewPicture();
    AskPublished();
}

void Host::ClosePublish() {
    // What is being uploaded is let go of once Steam has answered (EndPublish).
    if (publishing_ || publishDir_.empty()) return;
    if (coverer_.joinable()) {
        coverCancel_ = true;
        coverer_.join();
    }
    secure::RemoveTree(publishDir_);
    publishDir_.clear();
    publishId_.clear();
    covers_[0] = covers_[1] = Cover::None;
    ownPreview_.clear();
    publishProject_.clear();
    publishTaken_.reset();
    packed_[0] = packed_[1] = {};
}

void Host::AskPublished() {
    ownComing_.clear();
    ownPage_ = 1;
    SteamAsk({L"published", ++ownSeq_}, [](json::Writer &w) { w.Member(L"page", 1); });
}

void Host::PublishedAnswered(const SteamRequest &r, const json::Value &v) {
    if (r.seq != ownSeq_) return;
    const bool ok = v[L"ok"].Bool();
    if (ok) {
        for (const json::Value &item : v[L"items"].Items())
            if (steam::IsItemId(item[L"id"].Str())) ownComing_.push_back(item);
        if (v[L"next"].IsNumber() && ownPage_ < kMostPages) {
            const int page = ++ownPage_;
            SteamAsk({L"published", r.seq}, [page](json::Writer &w) { w.Member(L"page", page); });
            return;
        }
        ownItems_.swap(ownComing_);
    }
    ownComing_.clear();
    const steam_workshop::Records records = steam_workshop::LoadRecords(steam_workshop::RecordsPath());
    const builtthemes::Record built = builtthemes::Load();
    std::vector<std::pair<std::wstring, project::Info>> projects;
    for (const std::wstring &dir : Projects::Known())
        if (project::Info info; project::ReadInfo(dir, &info)) projects.emplace_back(dir, info);
    json::Writer w;
    w.BeginObject().Member(L"type", L"steamOwn").Member(L"ok", ok);
    w.Member(L"error", v[L"error"].Str()).Member(L"message", v[L"message"].Str()).Key(L"items").BeginArray();
    if (ok)
        for (const json::Value &item : ownItems_) {
            w.BeginObject().Member(L"id", item[L"id"].Str()).Member(L"title", item[L"title"].Str());
            w.Member(L"description", item[L"description"].Str()).Member(L"visibility", item[L"visibility"].Str());
            w.Member(L"rating", item[L"rating"].Str()).Member(L"preview", item[L"preview"].Str());
            Strings(w, L"tags", item[L"tags"]);
            Strings(w, L"descriptors", item[L"descriptors"]);
            w.Member(L"subscriptions", item[L"subscriptions"].Num()).Member(L"votesUp", item[L"votesUp"].Num());
            w.Member(L"timeUpdated", item[L"timeUpdated"].Num());
            // The theme or component it was made from, when that is in this library.
            const steam_workshop::Kind kind = KindOf(item, records);
            const auto made = records.published.find(item[L"id"].Str());
            const bool here = made != records.published.end() && made->second.kind == kind && made->second.id != projects_.id() &&
                              (kind == steam_workshop::Kind::Component ? Component(made->second.id) != nullptr : library_.Entry(made->second.id) != nullptr);
            w.Member(L"kind", workshop_item::NameOf(kind)).Member(L"source", here ? made->second.id : std::wstring());
            // The project it was published from, in the folder it was in then: not one that only says so, or has its id.
            const auto from = std::find_if(projects.begin(), projects.end(), [&](const auto &p) {
                const auto of = built.items.find(item[L"id"].Str());
                return kind == steam_workshop::Kind::Theme && made != records.published.end() && of != built.items.end() &&
                       of->second.project == p.second.id && builtthemes::SameFolder(of->second.folder, builtthemes::RealFolder(p.first));
            });
            w.Member(L"project", from == projects.end() ? std::wstring() : from->first).EndObject();
        }
    w.EndArray().Key(L"components").BeginArray();
    for (const ComponentEntry &c : library_.components())
        if (PublishRefusal(steam_workshop::Kind::Component, c.id) == steam_workshop::Refusal::None) w.String(c.id);
    w.EndArray().EndObject();
    Send(w);
}

const json::Value *Host::OwnItem(const std::wstring &item) const {
    const auto it = std::find_if(ownItems_.begin(), ownItems_.end(), [&item](const json::Value &i) { return i[L"id"].Str() == item; });
    return it == ownItems_.end() ? nullptr : &*it;
}

void Host::DeletePublished(const std::wstring &item) {
    if (!OwnItem(item)) return;
    // One that is being uploaded to is not deleted under the upload.
    if (RefuseWhileBusy()) return DeleteAnswered(item, json::Value());
    ALOG(L"publish: deleting item %s", item.c_str());
    SteamAsk({L"delete", 0, item}, [&item](json::Writer &w) { w.Member(L"itemId", item); });
}

void Host::DeleteAnswered(const std::wstring &item, const json::Value &v) {
    // Gone already, from its page in Steam: what was wanted.
    const bool gone = v[L"ok"].Bool() || v[L"message"].Str() == L"FileNotFound";
    if (gone) {
        steam_workshop::Records records = steam_workshop::LoadRecords(steam_workshop::RecordsPath());
        if (records.published.erase(item) && !steam_workshop::SaveRecords(steam_workshop::RecordsPath(), records))
            ALOG(L"publish: %s could not be written", steam_workshop::RecordsPath().c_str());
    }
    ALOG(L"publish: item %s %s %s", item.c_str(), gone ? L"deleted" : L"not deleted:", v[L"message"].Str().c_str());
    json::Writer w;
    // Without an answer Steam was not asked, and the person has been told why.
    w.BeginObject().Member(L"type", L"steamDeleted").Member(L"itemId", item).Member(L"ok", gone).Member(L"why", gone || v.IsNull() ? L"" : WhyNot(v)).EndObject();
    Send(w);
}

std::wstring Host::CoverPath(bool pictures) const {
    return publishDir_.empty() ? L"" : publishDir_ + (pictures ? L"\\cover-1.jpg" : L"\\cover-0.jpg");
}

std::wstring Host::PackedPath(bool pictures) const { return publishDir_ + (pictures ? L"\\packed-1" : L"\\packed-0"); }

void Host::MakeCover(bool pictures) {
    if (publishId_.empty() || publishing_) return;
    if (covers_[pictures] == Cover::Made) return SendCover(pictures, L"");
    if (publishKind_ == steam_workshop::Kind::Component) {
        ++coverSeq_;
        covers_[pictures] = DrawComponentCover(publishId_, CoverPath(pictures)) ? Cover::Made : Cover::None;
        return SendCover(pictures, covers_[pictures] == Cover::Made ? L"" : i18n::Tr("preview.error.failed"));
    }
    if (covers_[pictures] == Cover::Drawing) return;
    covers_[pictures] = Cover::Wanted;
    // One at a time: the other is drawn after it (CoverDone).
    if (coverer_.joinable()) return;
    covers_[pictures] = Cover::Drawing;
    coverCancel_ = false;
    coverer_ = std::thread([this, pictures, id = publishId_, path = CoverPath(pictures), settings = library_.settings(), seq = ++coverSeq_,
                            project = publishTaken_.get(), dir = PackedPath(pictures)] {
        themepreview::Made made;
        if (project) {
            const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            projectbuild::Packed &packed = packed_[pictures];
            if (!packed.ok) packed = projectbuild::Pack(*project, dir, pictures, coverCancel_);
            if (SUCCEEDED(co)) CoUninitialize();
            if (packed.ok) made = themepreview::MakeApart(settings, packed.theme, path, L"", coverCancel_, {}, L"", packed.root);
            else made.error = packed.error;
        } else {
            made = themepreview::MakeApart(pictures ? settings : WithoutPictures(settings, id, DiskStore()), id, path, L"", coverCancel_, {});
        }
        coverError_ = made.ok ? std::wstring() : made.error.empty() ? i18n::Tr("preview.error.failed") : made.error;
        PostMessageW(hwnd_, kCoverDone, pictures ? 1 : 0, seq);
    });
}

bool Host::DrawComponentCover(const std::wstring &id, const std::wstring &path) {
    const ComponentEntry *c = Component(id);
    if (!c) return false;
    // What its author gave it, in its own proportions.
    if (!c->preview.empty() && themepreview::FitCover(alc::ImageFile(ComponentDir(id), c->preview), path)) return true;
    // Drawn for the display on which what it shows fills most of the square: its sizes follow the
    // display's, so it is drawn at the size it is shown, not made larger after.
    constexpr LONG kSide = (LONG)themepreview::kSide, kRoom = kSide * 4 / 5;
    constexpr UINT kMostHigh = 3240;
    Picture drawn;
    RECT box{};
    UINT high = kSide;
    for (int pass = 0; pass < 2; ++pass) {
        if (!pictures_.Component(id, high * 16 / 9, high, &drawn)) return false;
        box = Covered(drawn);
        if (IsRectEmpty(&box)) return false;
        if (pass) break;
        const double scale = std::min((double)kRoom / (box.right - box.left), (double)kRoom / (box.bottom - box.top));
        high = (UINT)std::clamp(high * scale, 64.0, (double)kMostHigh);
    }
    Picture cover;
    if (!pictures_.Wallpaper(kDefaultWallpaper, Scaling::Fill, kSide, kSide, &cover)) return false;
    const LONG width = std::min(box.right - box.left, kSide), height = std::min(box.bottom - box.top, kSide);
    const LONG left = (kSide - width) / 2, top = (kSide - height) / 2;
    for (LONG y = 0; y < height; ++y) {
        const uint8_t *from = drawn.bgra.data() + ((size_t)(box.top + y) * drawn.width + box.left) * 4;
        uint8_t *to = cover.bgra.data() + ((size_t)(top + y) * kSide + left) * 4;
        for (LONG x = 0; x < width * 4; ++x) to[x] = (uint8_t)std::min(255, from[x] + to[x] * (255 - from[x | 3]) / 255);
    }
    for (size_t i = 3; i < cover.bgra.size(); i += 4) cover.bgra[i] = 255;
    const std::vector<uint8_t> bmp = bitmap::Build(kSide, kSide, cover.bgra.data(), cover.bgra.size());
    const std::wstring whole = path + L".bmp";
    const bool made = !bmp.empty() && scratch::WriteFileBytes(whole, bmp.data(), bmp.size()) && themepreview::FitCover(whole, path);
    DeleteFileW(whole.c_str());
    return made;
}

void Host::CoverDone(bool pictures, int seq) {
    // One whose dialog was closed was joined then.
    if (seq != coverSeq_ || !coverer_.joinable() || publishId_.empty()) return;
    coverer_.join();
    covers_[pictures] = coverError_.empty() ? Cover::Made : Cover::None;
    SendCover(pictures, coverError_);
    if (covers_[!pictures] == Cover::Wanted) MakeCover(!pictures);
}

void Host::SendCover(bool pictures, const std::wstring &error) {
    json::Writer w;
    w.BeginObject().Member(L"type", L"steamPublishCover").Member(L"source", publishId_).Member(L"pictures", pictures);
    w.Member(L"rev", coverSeq_).Member(L"error", error).EndObject();
    Send(w);
}

void Host::PickPreview() {
    if (publishDir_.empty() || publishing_) return;
    const std::wstring source = PickPicture(hwnd_);
    if (source.empty()) return;
    std::wstring error;
    if (!TakePreview(source, &error)) return Problem(error);
    ownPreviewFrom_ = {publishId_, source};
    SendPreviewPicture();
}

bool Host::TakePreview(const std::wstring &source, std::wstring *error) {
    // Steam takes a JPEG, a PNG or a GIF under a megabyte, by what the file is, not by its name.
    constexpr size_t kMostBytes = 64 * 1024 * 1024;
    std::vector<uint8_t> bytes;
    Picture picture;
    const bool read = secure::ReadFileBytes(source, &bytes, kMostBytes) && bytes.size() > 8 && LoadPicture(source, 0, &picture);
    const bool jpeg = read && bytes[0] == 0xFF && bytes[1] == 0xD8, png = read && !memcmp(bytes.data(), "\x89PNG", 4),
               gif = read && !memcmp(bytes.data(), "GIF8", 4);
    if (!jpeg && !png && !gif) return *error = i18n::Tr("publish.preview.unreadable"), false;
    if (!ownPreview_.empty()) DeleteFileW(ownPreview_.c_str());
    ownPreview_.clear();
    const bool fits = bytes.size() < themepreview::kCoverBytes;
    // Made smaller, an animation would be a still.
    if (gif && !fits) return *error = i18n::Tr("publish.preview.gif_too_large"), false;
    const std::wstring path = publishDir_ + (fits && png ? L"\\own.png" : gif ? L"\\own.gif" : L"\\own.jpg");
    if (fits ? !scratch::WriteFileBytes(path, bytes.data(), bytes.size()) : !themepreview::FitCover(source, path))
        return *error = i18n::Tr("export.error.write", {{L"path", path}}), false;
    ownPreview_ = path;
    ++ownPreviewRev_;
    return true;
}

void Host::SendPreviewPicture() {
    json::Writer w;
    w.BeginObject().Member(L"type", L"steamPublishPicture").Member(L"source", publishId_).Member(L"rev", ownPreviewRev_).EndObject();
    Send(w);
}

void Host::Publish(const json::Value &m) {
    const std::wstring id = m[L"source"].Str();
    if (publishDir_.empty() || id != publishId_ || publishing_) return;
    workshop_publish::Form form;
    const bool component = publishKind_ == steam_workshop::Kind::Component;
    // Without a theme or component, an item's details: it keeps its files.
    const bool details = id.empty(),
               whole = details ? workshop_publish::ParseDetails(m, &form, publishKind_) : workshop_publish::ParseForm(m, &form, publishKind_);
    if (form.pictures && (component || !library_.PicturesKept(id))) form.pictures = false;
    // An update is of an item Steam listed as this account's, and an item stays what it is.
    const json::Value *own = OwnItem(form.item);
    if (own && KindOf(*own, steam_workshop::LoadRecords(steam_workshop::RecordsPath())) != publishKind_) own = nullptr;
    // The page asks for none of these; what it sends is checked all the same.
    const std::wstring cover = form.preview == workshop_publish::Preview::Drawn ? covers_[form.pictures] == Cover::Made ? CoverPath(form.pictures) : L""
                               : form.preview == workshop_publish::Preview::Own ? ownPreview_
                                                                                : L"";
    if (!whole || (!own && !form.item.empty()) || (cover.empty() && form.preview != workshop_publish::Preview::Kept)) return PublishFailed(i18n::Tr("publish.error.form"));
    if (const steam_workshop::Refusal refusal = details ? steam_workshop::Refusal::None : PublishRefusal(publishKind_, id);
        refusal != steam_workshop::Refusal::None)
        return PublishFailed(i18n::Tr(RefusalKey(publishKind_, refusal)));
    // Something opened meanwhile from outside the window (a double click on a package) may be coming in.
    if (importing_ || exporting_ || !pendingPlugins_.empty() || !pendingComponent_.dir.empty())
        return PublishFailed(i18n::Tr(exporting_ ? "msg.export_busy" : "msg.import_busy"));
    publishForm_ = form;
    publishItem_ = form.item;
    publishMade_ = {};
    publishing_ = exporting_ = true;
    uploading_ = details;
    exportCancel_ = false;
    if (details) {
        Busy(i18n::Tr("busy.updating_item", {{L"name", publishName_}}), -1, false);
        ALOG(L"publish: the details of item %s", form.item.c_str());
        const std::vector<std::wstring> tags = TagsOf(*own);
        const steam_workshop::Rated rated = steam_workshop::RatingFor(form.sexual, form.violence);
        SteamAsk({L"publish", 0, form.item}, [&](json::Writer &w) {
            w.Member(L"itemId", form.item);
            if (!cover.empty()) w.Member(L"preview", cover);
            PutDetails(w, form.title, form.description, form.visibility, workshop_publish::Retagged(tags, form),
                       form.rated ? &rated.descriptors : nullptr);
        });
        return;
    }
    Busy(i18n::Tr("busy.packing", {{L"name", publishName_}}), -1);
    // What is being drawn is not waited for; a project packed for it already is not packed again.
    std::thread coverer;
    if (publishTaken_) {
        coverCancel_ = true;
        coverer.swap(coverer_);
    }
    ALOG(L"publish: %s as %s%s", id.c_str(), form.item.empty() ? L"a new item" : form.item.c_str(), form.pictures ? L", with its pictures" : L"");
    // The theme as it is now: the settings are copied, and the stores are only read.
    publisher_ = std::thread([this, id, form, settings = library_.settings(), cover, dir = publishDir_, project = publishTaken_.get(),
                              packedDir = PackedPath(form.pictures), coverer = std::move(coverer)]() mutable {
        if (coverer.joinable()) coverer.join();
        const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        if (project) {
            projectbuild::Packed &packed = packed_[form.pictures];
            if (!packed.ok) packed = projectbuild::Pack(*project, packedDir, form.pictures, exportCancel_);
            if (packed.ok && !exportCancel_) publishMade_ = workshop_publish::MakeProjectFolder(packed, form, settings, cover, dir);
            else publishMade_.error = packed.error;
        } else publishMade_ = form.kind == steam_workshop::Kind::Component
                           ? workshop_publish::MakeComponentFolder(id, form, DiskStore(), cover, dir)
                           : workshop_publish::MakeFolder(id, form, settings, DiskStore(), cover, dir, exportCancel_);
        if (SUCCEEDED(co)) CoUninitialize();
        PostMessageW(hwnd_, kPublishPacked, 0, 0);
    });
}

void Host::PublishPacked() {
    if (publisher_.joinable()) publisher_.join();
    publishTaken_.reset();
    if (!publishing_) return;
    if (exportCancel_) {
        ALOG(L"publish: cancelled");
        EndPublish();
        Toast(i18n::Tr("msg.publish_cancelled"));
        return;
    }
    const workshop_publish::Made &made = publishMade_;
    if (!made.ok) return PublishFailed(made.error.empty() ? i18n::Tr("export.error.failed") : made.error);
    // Steam has no way to take an upload back once it has begun, so the bar offers none.
    uploading_ = true;
    Busy(i18n::Tr("busy.uploading", {{L"name", publishName_}}), -1, false);
    SteamAsk({L"publish", 0, publishForm_.item}, [this, &made](json::Writer &w) {
        if (!publishForm_.item.empty()) w.Member(L"itemId", publishForm_.item);
        w.Member(L"folder", made.folder);
        // Not given, the item keeps the one it has.
        if (!made.item.preview.empty()) w.Member(L"preview", made.folder + L"\\" + made.item.preview);
        PutDetails(w, made.item.title, made.item.description, publishForm_.visibility, made.item.tags, &made.item.descriptors);
        w.Member(L"changeNote", publishForm_.changeNote);
    });
}

void Host::PublishItem(const std::wstring &item) {
    if (!steam::IsItemId(item)) return;
    publishItem_ = item;
    // An item whose details were changed stays that of the theme or component it was.
    if (publishId_.empty()) return;
    std::wstring id = publishId_;
    const std::wstring folder = publishProject_.empty() ? std::wstring() : builtthemes::RealFolder(publishProject_);
    if (project::Info info; !publishProject_.empty() && project::ReadInfo(publishProject_, &info) && library_.Entry(info.built) &&
        builtthemes::Load().BuiltIn(publishId_, info.built, folder))
        id = info.built;
    steam_workshop::Records records = steam_workshop::LoadRecords(steam_workshop::RecordsPath());
    records.published[item] = {id, (long long)std::time(nullptr), publishKind_};
    if (!steam_workshop::SaveRecords(steam_workshop::RecordsPath(), records))
        ALOG(L"publish: %s could not be written", steam_workshop::RecordsPath().c_str());
    // It is the project's from now on, wherever that was before; or no project's, published as another theme of the library.
    builtthemes::Change([&](builtthemes::Record *r) {
        const auto was = r->items.find(item);
        if (!publishProject_.empty()) r->Publish(publishId_, item, folder);
        else if (was != r->items.end() && !r->Has(was->second.project, id)) r->items.erase(was);
    });
}

void Host::ProjectPublished(const std::wstring &item) {
    std::unique_ptr<project::Folder> closed;
    project::Folder *folder = projects_.id() == publishId_ ? projects_.folder() : nullptr;
    if (!folder) {
        closed = project::Folder::Open(publishProject_);
        folder = closed.get();
    }
    bool kept = folder && folder->writable() && folder->info().id == publishId_;
    if (kept) {
        project::Info info = folder->info();
        info.item = item;
        info.itemOf = info.id;
        kept = folder->Change(info);
    }
    if (!kept) ALOG(L"publish: %s does not say it is item %s", publishProject_.c_str(), item.c_str());
}

void Host::PublishProgress(const json::Value &v) {
    if (!uploading_) return;
    // The item is there from its first progress on: kept now, so that whatever happens to the upload,
    // publishing again goes on with this item rather than making another.
    if (const std::wstring item = v[L"itemId"].Str(); item != publishItem_) PublishItem(item);
    const double done = v[L"done"].Num(), total = v[L"total"].Num();
    const bool counted = v[L"stage"].Str() == L"uploadingContent" && total > 0;
    Busy(i18n::Tr(publishId_.empty() ? "busy.updating_item" : "busy.uploading", {{L"name", publishName_}}), counted ? (int)(std::clamp(done / total, 0.0, 1.0) * 100) : -1, false);
}

void Host::PublishAnswered(const json::Value &v) {
    if (!publishing_) return;
    if (const std::wstring item = v[L"itemId"].Str(); !item.empty() && (v[L"ok"].Bool() || v[L"created"].Bool())) PublishItem(item);
    if (!v[L"ok"].Bool()) {
        ALOG(L"publish: failed: %s %s", v[L"error"].Str().c_str(), v[L"message"].Str().c_str());
        return PublishFailed(WhyNot(v));
    }
    ALOG(L"publish: %s is item %s", publishId_.empty() ? L"changed" : publishId_.c_str(), publishItem_.c_str());
    json::Writer w;
    w.BeginObject().Member(L"type", L"steamPublished").Member(L"kind", workshop_item::NameOf(publishKind_)).Member(L"source", publishId_).Member(L"name", publishForm_.title).Member(L"ok", true);
    w.Member(L"itemId", publishItem_).Member(L"updated", !v[L"created"].Bool());
    w.Member(L"needsLegalAgreement", v[L"needsLegalAgreement"].Bool()).EndObject();
    publishedLast_ = publishItem_;
    ownPreviewFrom_ = {};
    if (!publishProject_.empty()) ProjectPublished(publishItem_);
    EndPublish();
    Send(w);
}

void Host::PublishFailed(const std::wstring &why) {
    json::Writer w;
    w.BeginObject().Member(L"type", L"steamPublished").Member(L"kind", workshop_item::NameOf(publishKind_)).Member(L"source", publishId_).Member(L"name", publishName_).Member(L"ok", false);
    w.Member(L"project", !publishProject_.empty());
    w.Member(L"itemId", publishItem_).Member(L"why", why).EndObject();
    EndPublish();
    Send(w);
}

void Host::EndPublish() {
    if (publishing_) {
        publishing_ = exporting_ = uploading_ = false;
        Busy(L"", 0);
    }
    publishItem_.clear();
    ClosePublish();
}

void Host::StopPublish() {
    coverCancel_ = true;
    if (coverer_.joinable()) coverer_.join();
    if (publisher_.joinable()) {
        exportCancel_ = true;
        publisher_.join();
    }
    publishTaken_.reset();
    if (!publishDir_.empty()) secure::RemoveTree(publishDir_);
}

}  // namespace app
