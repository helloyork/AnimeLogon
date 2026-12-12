// What a picture depends on, put together as a key: as long as a picture's key stays the same, the picture drawn
// before is the one that would be drawn now. Whatever drawing reads that can change from frame to frame has to go
// in; what is left out freezes on the screen until something else changes.
#pragma once
#include <array>
#include <map>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace animelogon::scene {

class FrameKey {
public:
    // Takes numbers, pointers, texts, and lists and tables of them. What has no fixed length goes in with its length, so
    // that two different lots never read the same. Anything else does not compile: a structure would bring along the
    // bytes between its members, which are whatever they are.
    template <class... T> void Add(const T &...values) { (Put(values), ...); }
    // Empty is nobody's key: what was drawn before counts for nothing.
    bool Empty() const { return bytes_.empty(); }
    void Clear() { bytes_.clear(); }
    bool operator==(const FrameKey &o) const { return bytes_ == o.bytes_; }
    bool operator!=(const FrameKey &o) const { return bytes_ != o.bytes_; }

private:
    std::string bytes_;
    template <class T> static constexpr bool kPlain = std::is_arithmetic_v<T> || std::is_enum_v<T> || std::is_pointer_v<T>;
    template <class T> void Raw(const T *values, size_t n) { bytes_.append(reinterpret_cast<const char *>(values), n * sizeof(T)); }
    template <class T> void Row(const T *values, size_t n) {
        if constexpr (kPlain<T>) Raw(values, n);
        else for (size_t i = 0; i < n; ++i) Put(values[i]);
    }
    template <class T> void Put(const T &value) {
        static_assert(kPlain<T>, "say which members of it go into the key");
        Raw(&value, 1);
    }
    void Put(const std::wstring &text) { Put(text.size()); Raw(text.data(), text.size()); }
    template <class T, size_t N> void Put(const std::array<T, N> &row) { Row(row.data(), N); }
    template <class T> void Put(const std::vector<T> &list) { Put(list.size()); Row(list.data(), list.size()); }
    template <class K, class V> void Put(const std::pair<K, V> &both) { Put(both.first); Put(both.second); }
    template <class K, class V> void Put(const std::map<K, V> &table) { Put(table.size()); for (const auto &entry : table) Put(entry); }
};

}  // namespace animelogon::scene
