// What the person published to the Steam Workshop, in the Steam edition only: the list of it, publishing
// a theme of theirs or updating the item it became, changing what Steam says about an item, and deleting
// one. These are Host's members for the Editor's list and the page's publish dialog. The dialog is opened from here
// once the theme may be published; its preview picture is drawn in a child process while the person
// fills it in (themepreview.h). Then the item's folder is made on `publisher_` (workshop_publish.h) and
// given to the helper, which uploads it (steam/PROTOCOL.md `publish`). It counts as an export: one
// export or import at a time, with the busy bar up until Steam has answered.
#include "host.h"

#include <algorithm>
#include <ctime>

#include "animelogon/i18n.h"
#include "animelogon/log.h"
#include "animelogon/resolve.h"
#include "animelogon/secure.h"
#include "animelogon/theme.h"
#include "animelogon/wallpaper.h"

#include "exporter.h"
#include "importable.h"
#include "scratch.h"

using namespace animelogon;

namespace app {

namespace {

// Steam lists what an account published 50 items at a time; no author is expected to have more.
constexpr int kMostPages = 20;

const char *RefusalKey(steam_workshop::Refusal refusal) {
    switch (refusal) {
    case steam_workshop::Refusal::BuiltIn: return "publish.refused.built_in";
    case steam_workshop::Refusal::Plugin: return "publish.refused.plugin";
    case steam_workshop::Refusal::Scene: return "publish.refused.scene";
    case steam_workshop::Refusal::Subscribed: return "publish.refused.subscribed";
    case steam_workshop::Refusal::Credited: return "publish.refused.credited";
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

void Strings(json::Writer &w, const wchar_t *key, const json::Value &list) {
    w.Key(key).BeginArray();
    for (const json::Value &v : list.Items())
        if (v.IsString()) w.String(v.Str());
    w.EndArray();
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

steam_workshop::Refusal Host::PublishRefusal(const std::wstring &id) const {
    const ThemeEntry *e = library_.Entry(id);
    if (!e) return steam_workshop::Refusal::BuiltIn;
    steam_workshop::ThemeSource source;
    source.id = id;
    source.builtIn = e->builtIn;
    source.plugin = !library_.PluginOf(id).empty();
    if (!source.builtIn) {
        source.scene = themepreview::RefusalFor(library_.settings(), id, DiskStore()) == themepreview::Refusal::Scene;
        source.workshop = library_.Own(id).credit.workshop;
    }
    return steam_workshop::RefusalFor(source, steam_workshop::LoadRecords(steam_workshop::RecordsPath()));
}

bool Host::StartDialog(const std::wstring &theme, const std::wstring &name) {
    ClosePublish();
    publishDir_ = exporter::NewWorkDir();
    if (publishDir_.empty()) return Problem(i18n::Tr("error.temp_dir")), false;
    publishTheme_ = theme;
    publishName_ = name;
    return true;
}

void Host::OpenPublish(const std::wstring &id, const std::wstring &item) {
    const ThemeEntry *e = library_.Entry(id);
    if (!e || RefuseWhileBusy()) return;
    if (const steam_workshop::Refusal refusal = PublishRefusal(id); refusal != steam_workshop::Refusal::None)
        return Problem(i18n::Tr(RefusalKey(refusal)));
    if (!StartDialog(id, e->name)) return;
    const steam_workshop::Records records = steam_workshop::LoadRecords(steam_workshop::RecordsPath());
    const auto known = records.published.find(item);
    const bool named = known != records.published.end() && known->second.kind == steam_workshop::Kind::Theme && known->second.id == id;
    json::Writer w;
    w.BeginObject().Member(L"type", L"steamPublishDraft").Member(L"theme", id).Member(L"name", e->name);
    w.Member(L"pictures", (int)library_.PicturesKept(id));
    w.Member(L"item", named ? item : records.ItemOf(steam_workshop::Kind::Theme, id)).EndObject();
    Send(w);
    std::wstring error;
    if (ownPreviewFrom_.first == id && !ownPreviewFrom_.second.empty() && TakePreview(ownPreviewFrom_.second, &error)) SendPreviewPicture();
    AskPublished();
}

void Host::OpenDetails(const std::wstring &item) {
    const json::Value *own = OwnItem(item);
    if (!own || RefuseWhileBusy() || !StartDialog(L"", (*own)[L"title"].Str())) return;
    json::Writer w;
    w.BeginObject().Member(L"type", L"steamPublishDraft").Member(L"theme", L"").Member(L"name", publishName_);
    w.Member(L"pictures", 0).Member(L"item", item).EndObject();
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
    publishTheme_.clear();
    covers_[0] = covers_[1] = Cover::None;
    ownPreview_.clear();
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
        for (const json::Value &item : v[L"items"].Items()) {
            std::vector<std::wstring> tags;
            for (const json::Value &t : item[L"tags"].Items()) tags.push_back(t.Str());
            // An item stays what it is: a component's does not become a theme's.
            steam_workshop::Kind kind = steam_workshop::Kind::Theme;
            if (workshop_item::KindOf(tags, &kind) && kind != steam_workshop::Kind::Theme) continue;
            if (steam::IsItemId(item[L"id"].Str())) ownComing_.push_back(item);
        }
        if (v[L"next"].IsNumber() && ownPage_ < kMostPages) {
            const int page = ++ownPage_;
            SteamAsk({L"published", r.seq}, [page](json::Writer &w) { w.Member(L"page", page); });
            return;
        }
        ownItems_.swap(ownComing_);
    }
    ownComing_.clear();
    const steam_workshop::Records records = steam_workshop::LoadRecords(steam_workshop::RecordsPath());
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
            // The theme it was made from, when that is in this library.
            const auto made = records.published.find(item[L"id"].Str());
            const bool here = made != records.published.end() && made->second.kind == steam_workshop::Kind::Theme && library_.Entry(made->second.id);
            w.Member(L"theme", here ? made->second.id : std::wstring()).EndObject();
        }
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

void Host::MakeCover(bool pictures) {
    if (publishTheme_.empty() || publishing_) return;
    if (covers_[pictures] == Cover::Made) return SendCover(pictures, L"");
    if (covers_[pictures] == Cover::Drawing) return;
    covers_[pictures] = Cover::Wanted;
    // One at a time: the other is drawn after it (CoverDone).
    if (coverer_.joinable()) return;
    covers_[pictures] = Cover::Drawing;
    coverCancel_ = false;
    coverer_ = std::thread([this, pictures, id = publishTheme_, path = CoverPath(pictures), settings = library_.settings(), seq = ++coverSeq_] {
        const themepreview::Made made = themepreview::MakeApart(pictures ? settings : WithoutPictures(settings, id, DiskStore()), id, path, L"",
                                                                coverCancel_, {});
        coverError_ = made.ok ? std::wstring() : made.error.empty() ? i18n::Tr("preview.error.failed") : made.error;
        PostMessageW(hwnd_, kCoverDone, pictures ? 1 : 0, seq);
    });
}

void Host::CoverDone(bool pictures, int seq) {
    // One whose dialog was closed was joined then.
    if (seq != coverSeq_ || !coverer_.joinable() || publishTheme_.empty()) return;
    coverer_.join();
    covers_[pictures] = coverError_.empty() ? Cover::Made : Cover::None;
    SendCover(pictures, coverError_);
    if (covers_[!pictures] == Cover::Wanted) MakeCover(!pictures);
}

void Host::SendCover(bool pictures, const std::wstring &error) {
    json::Writer w;
    w.BeginObject().Member(L"type", L"steamPublishCover").Member(L"theme", publishTheme_).Member(L"pictures", pictures);
    w.Member(L"rev", coverSeq_).Member(L"error", error).EndObject();
    Send(w);
}

void Host::PickPreview() {
    if (publishDir_.empty() || publishing_) return;
    const std::wstring source = PickPicture(hwnd_);
    if (source.empty()) return;
    std::wstring error;
    if (!TakePreview(source, &error)) return Problem(error);
    ownPreviewFrom_ = {publishTheme_, source};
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
    w.BeginObject().Member(L"type", L"steamPublishPicture").Member(L"theme", publishTheme_).Member(L"rev", ownPreviewRev_).EndObject();
    Send(w);
}

void Host::Publish(const json::Value &m) {
    const std::wstring id = m[L"theme"].Str();
    if (publishDir_.empty() || id != publishTheme_ || publishing_) return;
    workshop_publish::Form form;
    // Without a theme, an item's details: it keeps its files.
    const bool details = id.empty(), whole = details ? workshop_publish::ParseDetails(m, &form) : workshop_publish::ParseForm(m, &form);
    if (form.pictures && !library_.PicturesKept(id)) form.pictures = false;
    // An update is of an item Steam listed as this account's.
    const json::Value *own = OwnItem(form.item);
    // The page asks for none of these; what it sends is checked all the same.
    const std::wstring cover = form.preview == workshop_publish::Preview::Drawn ? covers_[form.pictures] == Cover::Made ? CoverPath(form.pictures) : L""
                               : form.preview == workshop_publish::Preview::Own ? ownPreview_
                                                                                : L"";
    if (!whole || (!own && !form.item.empty()) || (cover.empty() && form.preview != workshop_publish::Preview::Kept)) return PublishFailed(i18n::Tr("publish.error.form"));
    if (!details && PublishRefusal(id) != steam_workshop::Refusal::None) return PublishFailed(i18n::Tr(RefusalKey(PublishRefusal(id))));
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
        std::vector<std::wstring> tags;
        for (const json::Value &t : (*own)[L"tags"].Items()) tags.push_back(t.Str());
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
    ALOG(L"publish: %s as %s%s", id.c_str(), form.item.empty() ? L"a new item" : form.item.c_str(), form.pictures ? L", with its pictures" : L"");
    // The theme as it is now: the settings are copied, and the stores are only read.
    publisher_ = std::thread([this, id, form, settings = library_.settings(), cover, dir = publishDir_] {
        const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        publishMade_ = workshop_publish::MakeFolder(id, form, settings, DiskStore(), cover, dir, exportCancel_);
        if (SUCCEEDED(co)) CoUninitialize();
        PostMessageW(hwnd_, kPublishPacked, 0, 0);
    });
}

void Host::PublishPacked() {
    if (publisher_.joinable()) publisher_.join();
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
    // An item whose details were changed stays the theme's it was.
    if (publishTheme_.empty()) return;
    steam_workshop::Records records = steam_workshop::LoadRecords(steam_workshop::RecordsPath());
    records.published[item] = {publishTheme_, (long long)std::time(nullptr), steam_workshop::Kind::Theme};
    if (!steam_workshop::SaveRecords(steam_workshop::RecordsPath(), records))
        ALOG(L"publish: %s could not be written", steam_workshop::RecordsPath().c_str());
}

void Host::PublishProgress(const json::Value &v) {
    if (!uploading_) return;
    // The item is there from its first progress on: kept now, so that whatever happens to the upload,
    // publishing again goes on with this item rather than making another.
    if (const std::wstring item = v[L"itemId"].Str(); item != publishItem_) PublishItem(item);
    const double done = v[L"done"].Num(), total = v[L"total"].Num();
    const bool counted = v[L"stage"].Str() == L"uploadingContent" && total > 0;
    Busy(i18n::Tr(publishTheme_.empty() ? "busy.updating_item" : "busy.uploading", {{L"name", publishName_}}), counted ? (int)(std::clamp(done / total, 0.0, 1.0) * 100) : -1, false);
}

void Host::PublishAnswered(const json::Value &v) {
    if (!publishing_) return;
    if (const std::wstring item = v[L"itemId"].Str(); !item.empty() && (v[L"ok"].Bool() || v[L"created"].Bool())) PublishItem(item);
    if (!v[L"ok"].Bool()) {
        ALOG(L"publish: failed: %s %s", v[L"error"].Str().c_str(), v[L"message"].Str().c_str());
        return PublishFailed(WhyNot(v));
    }
    ALOG(L"publish: %s is item %s", publishTheme_.empty() ? L"changed" : publishTheme_.c_str(), publishItem_.c_str());
    json::Writer w;
    w.BeginObject().Member(L"type", L"steamPublished").Member(L"theme", publishTheme_).Member(L"name", publishForm_.title).Member(L"ok", true);
    w.Member(L"itemId", publishItem_).Member(L"updated", !v[L"created"].Bool());
    w.Member(L"needsLegalAgreement", v[L"needsLegalAgreement"].Bool()).EndObject();
    publishedLast_ = publishItem_;
    ownPreviewFrom_ = {};
    EndPublish();
    Send(w);
}

void Host::PublishFailed(const std::wstring &why) {
    json::Writer w;
    w.BeginObject().Member(L"type", L"steamPublished").Member(L"theme", publishTheme_).Member(L"name", publishName_).Member(L"ok", false);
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
    if (!publishDir_.empty()) secure::RemoveTree(publishDir_);
}

}  // namespace app
