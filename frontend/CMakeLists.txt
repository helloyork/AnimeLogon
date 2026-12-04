# Format 2 components' frontend scripts (<script lang="lua">), run beside the lock screen.
#
# animelogon_frontend_link: what the overlay needs around them -- the messages (frontwire.cpp) and
#   the processes of one screen (fronthost.cpp). No Lua: the overlay never runs a script.
# animelogon_frontend_lua: a placement's script with the frontend's API (frontruntime.cpp), on the
#   trimmed Lua the backend uses (animelogon_lua).
add_library(animelogon_frontend_link STATIC src/frontwire.cpp src/fronthost.cpp)
target_include_directories(animelogon_frontend_link PUBLIC include)
target_link_libraries(animelogon_frontend_link PUBLIC animelogon_common animelogon_backend_link)

add_library(animelogon_frontend_lua STATIC src/frontruntime.cpp)
target_include_directories(animelogon_frontend_lua PUBLIC include)
target_link_libraries(animelogon_frontend_lua PUBLIC animelogon_frontend_link animelogon_lua)

animelogon_add_executable(frontend SOURCES src/main.cpp
    DESCRIPTION "AnimeLogon Component Frontend"
    LIBS animelogon_frontend_lua)
configure_file(src/licenses.rc.in ${CMAKE_CURRENT_BINARY_DIR}/licenses.rc @ONLY)
target_sources(frontend PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/licenses.rc)
