#include "storefeed.h"

#include "animelogon/componentdata.h"
#include "animelogon/log.h"

namespace {

constexpr ULONGLONG kPollMs = 500;

}  // namespace

bool StoreFeed::Poll(std::map<std::wstring, animelogon::expr::Value> *changed, bool now) {
    using namespace animelogon;
    changed->clear();
    const ULONGLONG tick = GetTickCount64();
    if (!now && polledAt_ && tick - polledAt_ < kPollMs) return false;
    polledAt_ = tick;
    for (const std::wstring &component : wanted_) {
        // Its secrets file: only which are filled in leaves here.
        const std::wstring secretFile = componentdata::SecretPath(component);
        WIN32_FILE_ATTRIBUTE_DATA sa{};
        Seen nextSecret;
        nextSecret.there = GetFileAttributesExW(secretFile.c_str(), GetFileExInfoStandard, &sa) != FALSE;
        if (nextSecret.there) {
            nextSecret.written = sa.ftLastWriteTime;
            nextSecret.size = ((ULONGLONG)sa.nFileSizeHigh << 32) | sa.nFileSizeLow;
        }
        Seen &secretSeen = secretsSeen_[component];
        if (!secretSeen.given || secretSeen.there != nextSecret.there ||
            (nextSecret.there && (CompareFileTime(&secretSeen.written, &nextSecret.written) != 0 || secretSeen.size != nextSecret.size))) {
            nextSecret.given = true;
            secretSeen = nextSecret;
            secrets_[component] = componentdata::FilledSecrets(component);
        }
        const std::wstring file = componentdata::StorePath(component);
        WIN32_FILE_ATTRIBUTE_DATA a{};
        Seen next;
        next.there = GetFileAttributesExW(file.c_str(), GetFileExInfoStandard, &a) != FALSE;
        if (next.there) {
            next.written = a.ftLastWriteTime;
            next.size = ((ULONGLONG)a.nFileSizeHigh << 32) | a.nFileSizeLow;
        }
        Seen &seen = seen_[component];
        if (seen.given && seen.there == next.there &&
            (!next.there || (CompareFileTime(&seen.written, &next.written) == 0 && seen.size == next.size)))
            continue;
        expr::Value block;
        std::wstring why;
        if (!componentdata::ReadBlock(file, &block, &why)) {
            ALOG(L"components: the data of %s cannot be shown -- %s", component.c_str(), why.c_str());
            block = componentdata::EmptyBlock();
        }
        next.given = true;
        seen = next;
        (*changed)[component] = std::move(block);
    }
    return !changed->empty();
}

bool StoreFeed::Secrets(std::map<std::wstring, std::vector<std::wstring>> *changed) {
    *changed = std::move(secrets_);
    secrets_.clear();
    return !changed->empty();
}

std::shared_ptr<const StorePictures::Map> StorePictures::For(const std::wstring &component, const animelogon::expr::Value &block) {
    using namespace animelogon;
    std::set<uint64_t> named;
    componentdata::PicturesIn(block, &named);
    std::shared_ptr<const Map> &kept = kept_[component];
    if (named.empty()) {
        kept.reset();
        return nullptr;
    }
    // Fewer than a component may keep, read again only when the names changed.
    if (kept && kept->size() <= named.size()) {
        bool same = kept->size() == named.size();
        for (uint64_t id : named) same = same && kept->count(alc::DataPictureValue(L"picture", id));
        if (same) return kept;
    }
    auto next = std::make_shared<Map>();
    for (uint64_t id : named) {
        if (next->size() >= componentdata::kMaxPictures) break;
        const std::wstring value = alc::DataPictureValue(L"picture", id);
        if (kept) {
            const auto it = kept->find(value);
            if (it != kept->end()) {
                (*next)[value] = it->second;
                continue;
            }
        }
        data::Picture p;
        std::wstring why;
        if (loader_ ? loader_(component, id, &p, &why) : componentdata::LoadPicture(component, id, &p, &why)) (*next)[value] = std::move(p);
        else ALOG(L"components: a picture of %s cannot be shown -- %s", component.c_str(), why.c_str());
    }
    kept = next;
    return kept;
}
