// The part of luaenv.h that needs no Lua: what require's module names may be. The service and the
// agent read a component's lib\ folder by it without carrying Lua themselves.
#include "animelogon/luaenv.h"

namespace animelogon::luaenv {

std::string ModulePath(std::string_view name) {
    if (name.empty() || name.size() > kMaxModuleName) return {};
    for (char c : name)
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_')) return {};
    return "lib/" + std::string(name) + ".lua";
}

}  // namespace animelogon::luaenv
