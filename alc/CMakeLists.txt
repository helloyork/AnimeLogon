# alc: the component developer's command line (src/main.cpp). It is not installed with AnimeLogon:
# authors install it with its own install.ps1 and it updates itself (alc update); it hands its work to the
# parser of the AnimeLogon installed on their machine. It has a version of its own (version.txt), and
# links nothing of the formats: only Win32, the JSON writer and reader (app/src/json.cpp), the
# protocol (common/include/animelogon/alcprotocol.h) and the session pipe's client (parser/src/devpipe.cpp).
file(STRINGS ${CMAKE_CURRENT_SOURCE_DIR}/version.txt ALC_VERSION LIMIT_COUNT 1)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/version.txt)
if(NOT ALC_VERSION MATCHES "^([0-9]+)\\.([0-9]+)\\.([0-9]+)(-[0-9A-Za-z.]+)?$")
    message(FATAL_ERROR "alc/version.txt holds no version: ${ALC_VERSION}")
endif()
set(ALC_VERSION_MAJOR ${CMAKE_MATCH_1})
set(ALC_VERSION_MINOR ${CMAKE_MATCH_2})
set(ALC_VERSION_PATCH ${CMAKE_MATCH_3})
set(ALC_ICON ${PROJECT_SOURCE_DIR}/res/animelogon.ico)
configure_file(res/alc.rc.in ${CMAKE_CURRENT_BINARY_DIR}/alc.rc @ONLY)
set_source_files_properties(${CMAKE_CURRENT_BINARY_DIR}/alc.rc PROPERTIES OBJECT_DEPENDS ${ALC_ICON})

# What the tests compile too: the project, its work folder and command lines, the line typed into
# alc dev's console, and who signed an update.
add_library(alc_project STATIC src/project.cpp src/lineedit.cpp src/signer.cpp)
target_include_directories(alc_project PUBLIC src)
target_link_libraries(alc_project PUBLIC wintrust crypt32)

add_executable(alc src/main.cpp src/parserlink.cpp src/update.cpp src/session.cpp src/console.cpp src/devconsole.cpp ${PROJECT_SOURCE_DIR}/parser/src/devpipe.cpp
    ${PROJECT_SOURCE_DIR}/app/src/json.cpp ${CMAKE_CURRENT_BINARY_DIR}/alc.rc
    ${PROJECT_SOURCE_DIR}/res/app.manifest ${PROJECT_SOURCE_DIR}/res/invoker.manifest)
target_include_directories(alc PRIVATE ${PROJECT_SOURCE_DIR}/parser/src ${PROJECT_SOURCE_DIR}/app/src)
target_compile_definitions(alc PRIVATE "ALC_VERSION=L\"${ALC_VERSION}\"")
target_link_libraries(alc PRIVATE alc_project animelogon_common advapi32 version winhttp)
