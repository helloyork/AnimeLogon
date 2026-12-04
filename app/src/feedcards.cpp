#include "feedcards.h"

#include <algorithm>
#include <set>

#include "animelogon/alctext.h"

namespace app::feedcards {

using namespace animelogon;

Cards Of(const Library &library, const std::vector<std::wstring> &withData) {
    Cards out;
    std::set<std::wstring> plain;  // loaded, and declaring no Feed module
    auto cardOf = [&](const std::wstring &id) {
        if (plain.count(id)) return false;
        for (const Card &c : out.cards)
            if (c.component == id) return true;
        skin::Skin skin;
        if (!library.LoadSkin(id, &skin) || !skin.format2 || skin.format2->feed.empty()) {
            plain.insert(id);
            return false;
        }
        out.cards.push_back({id, skin.format2});
        return true;
    };
    for (const ThemeEntry &t : library.themes()) {
        std::vector<std::wstring> ids;
        for (const theme::Instance &i : library.Edited(t.id).components)
            if (std::find(ids.begin(), ids.end(), i.ref) == ids.end() && cardOf(i.ref)) ids.push_back(i.ref);
        if (!ids.empty()) out.held.emplace_back(t.id, std::move(ids));
    }
    const size_t inThemes = out.cards.size();
    for (const std::wstring &id : withData) cardOf(id);
    std::sort(out.cards.begin() + inThemes, out.cards.end(), [](const Card &a, const Card &b) {
        return alc::InterfaceText(*a.format2, a.format2->name) < alc::InterfaceText(*b.format2, b.format2->name);
    });
    return out;
}

}  // namespace app::feedcards
