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
