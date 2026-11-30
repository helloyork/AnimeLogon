# Format 2 components' backends.
#
# animelogon_backend_link: what the service, the agent and the overlay need around a backend -- the
#   messages (wire.cpp), reading a component's script from the library and keeping backend.exe
#   processes (host.cpp), the network process's policy (policy.cpp makes it, netpolicy.cpp reads and
#   applies it) and the agent's side of the network process (netclient.cpp). No Lua: the programs
#   that link it never run a script.
# animelogon_lua: Lua with what a component's script may use (luaenv.cpp, luajson.cpp) and the
#   backend's API (runtime.cpp). The settings app and component_check use it only to check that a
#   script compiles; backend.exe runs scripts with it, and the frontend sandbox will too.
add_library(animelogon_backend_link STATIC src/wire.cpp src/names.cpp src/host.cpp src/link.cpp
    src/policy.cpp src/netpolicy.cpp src/netclient.cpp)
target_include_directories(animelogon_backend_link PUBLIC include)
target_link_libraries(animelogon_backend_link PUBLIC animelogon_common)

add_library(animelogon_lua STATIC src/luaenv.cpp src/luajson.cpp src/luadecode.cpp src/runtime.cpp src/sources.cpp src/scriptcheck.cpp)
target_include_directories(animelogon_lua PUBLIC include)
target_link_libraries(animelogon_lua PUBLIC animelogon_backend_link lua)

animelogon_add_executable(backend SOURCES src/main.cpp
    DESCRIPTION "AnimeLogon Component Backend"
    LIBS animelogon_lua)
configure_file(src/licenses.rc.in ${CMAKE_CURRENT_BINARY_DIR}/licenses.rc @ONLY)
target_sources(backend PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/licenses.rc)

# The network process: the only one that sends components' requests, sandboxed with the network
# capabilities. It carries the Public Suffix List, to check every list it is given again.
animelogon_add_executable(fetcher SOURCES src/fetcher.cpp
    DESCRIPTION "AnimeLogon Component Network"
    LIBS animelogon_backend_link winhttp)
configure_file(src/fetcherlicenses.rc.in ${CMAKE_CURRENT_BINARY_DIR}/fetcherlicenses.rc @ONLY)
target_sources(fetcher PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/fetcherlicenses.rc)
