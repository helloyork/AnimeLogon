# animelogon.exe, the settings app: a WebView2 page over the stores. The importer, the exporter
# and the elevated helper's commands are in config/src.

# The page is React with Fluent UI (app/web), bundled by esbuild into index.html, app.css and
# app.js in the build tree, which the program carries as resources. It needs Node.js and npm.
# The packages are installed without running their install scripts: none of them needs one.
# With ANIMELOGON_PAGE_DIR the page another build made there (its app/web) is carried as it is, and
# nothing of npm's runs: a release builds it apart from the job that signs (.github/workflows/release.yml).
set(ANIMELOGON_PAGE_DIR "" CACHE PATH "The app/web directory of a build whose settings page to carry instead of building it")
find_program(NODE_EXECUTABLE node REQUIRED)
set(APP_WEB_SRC ${CMAKE_CURRENT_SOURCE_DIR}/web)
if(ANIMELOGON_PAGE_DIR)
    file(TO_CMAKE_PATH "${ANIMELOGON_PAGE_DIR}" APP_WEB_DIR)
    foreach(file IN ITEMS index.html app.css app.js npm-licenses.txt)
        if(NOT EXISTS "${APP_WEB_DIR}/${file}")
            message(FATAL_ERROR "ANIMELOGON_PAGE_DIR holds no ${file}: ${APP_WEB_DIR}")
        endif()
    endforeach()
    message(STATUS "animelogon.exe carries the settings page in ${APP_WEB_DIR}")
else()
    find_program(NPM_EXECUTABLE NAMES npm.cmd npm REQUIRED)
    set(APP_WEB_DIR ${CMAKE_CURRENT_BINARY_DIR}/web)
endif()
# The page's strings are res/locales/*.json, which it bundles.
# So are the Steam Workshop's tags, steam/tags.json.
file(GLOB_RECURSE app_web_sources CONFIGURE_DEPENDS ${APP_WEB_SRC}/src/*.ts ${APP_WEB_SRC}/src/*.tsx ${APP_WEB_SRC}/src/*.css
     ${PROJECT_SOURCE_DIR}/res/locales/*.json ${PROJECT_SOURCE_DIR}/steam/tags.json)
if(NOT ANIMELOGON_PAGE_DIR)
add_custom_command(OUTPUT ${APP_WEB_SRC}/node_modules/.package-lock.json
    # npm is a .cmd script: called through cmd so that the build step goes on after it.
    COMMAND cmd /c npm ci --ignore-scripts --no-audit --no-fund
    DEPENDS ${APP_WEB_SRC}/package.json ${APP_WEB_SRC}/package-lock.json
    WORKING_DIRECTORY ${APP_WEB_SRC}
    COMMENT "Installing the settings page's packages"
    VERBATIM)
add_custom_command(OUTPUT ${APP_WEB_DIR}/index.html ${APP_WEB_DIR}/app.css ${APP_WEB_DIR}/app.js
                          ${APP_WEB_DIR}/npm-licenses.txt
    COMMAND ${NODE_EXECUTABLE} build.mjs --out ${APP_WEB_DIR}
    DEPENDS ${app_web_sources} ${APP_WEB_SRC}/build.mjs ${APP_WEB_SRC}/index.html
            ${APP_WEB_SRC}/node_modules/.package-lock.json
    WORKING_DIRECTORY ${APP_WEB_SRC}
    COMMENT "Bundling the settings page"
    VERBATIM)
endif()
# The build of the page also writes the licences of the npm packages that went into app.js, which
# install.exe installs as licenses\npm.txt (installer/CMakeLists.txt).
set(ANIMELOGON_NPM_NOTICES ${APP_WEB_DIR}/npm-licenses.txt PARENT_SCOPE)
add_custom_target(app_web DEPENDS ${APP_WEB_DIR}/index.html ${APP_WEB_DIR}/app.css ${APP_WEB_DIR}/app.js)
configure_file(src/web.rc.in ${CMAKE_CURRENT_BINARY_DIR}/web.rc @ONLY)
set_source_files_properties(${CMAKE_CURRENT_BINARY_DIR}/web.rc PROPERTIES
    OBJECT_DEPENDS "${APP_WEB_DIR}/index.html;${APP_WEB_DIR}/app.css;${APP_WEB_DIR}/app.js")

# The examples the Editor offers (src/examples.h), every file of theirs: beside the programs, where the program reads
# them, as install.exe puts them in the install directory (installer/CMakeLists.txt, which goes by this list).
set(example_files
    lake.jpg lake/scene.xml lake/lake.jpg lake/water.png
    aurora.jpg aurora/scene.xml aurora/sky.jpg aurora/stars.png aurora/light.png
    snow.jpg snow/scene.xml snow/forest.jpg snow/mist.jpg snow/behind.png)
set(example_copies "")
foreach(file IN LISTS example_files)
    set(from ${PROJECT_SOURCE_DIR}/res/examples/${file})
    # Said here and by name: the Editor leaves out an example that is not whole, so a release would lose it quietly.
    if(NOT EXISTS ${from})
        message(FATAL_ERROR "A file of the Editor's examples is missing: ${from}")
    endif()
    set(to ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/$<CONFIG>/examples/${file})
    add_custom_command(OUTPUT ${to} COMMAND ${CMAKE_COMMAND} -E copy_if_different ${from} ${to} DEPENDS ${from} VERBATIM)
    list(APPEND example_copies ${to})
endforeach()
add_custom_target(example_files DEPENDS ${example_copies})
set(ANIMELOGON_EXAMPLE_FILES ${example_files} PARENT_SCOPE)

set(config_src ${PROJECT_SOURCE_DIR}/config/src)
animelogon_add_executable(app WIN32 LOCALES
    OUTPUT_NAME animelogon
    SOURCES
        src/main.cpp
        src/agent.cpp
        src/agentbackends.cpp
        src/agentpictures.cpp
        src/agentsession.cpp
        src/answering.cpp
        src/componentlogs.cpp
        src/arguments.cpp
        src/unelevated.cpp
        src/diagnostics.cpp
        src/diagnostics_text.cpp
        src/frame.cpp
        src/framepixels.cpp
        src/greeting.cpp
        src/feedcards.cpp
        src/feeddata.cpp
        src/host.cpp
        src/effectthumbs.cpp
        src/examples.cpp
        src/host_area.cpp
        src/host_content.cpp
        src/host_effects.cpp
        src/host_feed.cpp
        src/host_frames.cpp
        src/host_import.cpp
        src/host_lock.cpp
        src/host_page.cpp
        src/host_presets.cpp
        src/host_preview.cpp
        src/host_project.cpp
        src/host_publish.cpp
        src/host_resource.cpp
        src/host_rig.cpp
        src/host_stage.cpp
        src/host_steam.cpp
        src/host_themes.cpp
        src/library.cpp
        src/livepanels.cpp
        src/livestage.cpp
        src/previewyield.cpp
        src/lockscreen.cpp
        src/locksession.cpp
        ${PROJECT_SOURCE_DIR}/overlay/src/componentlayer.cpp
        ${PROJECT_SOURCE_DIR}/overlay/src/storefeed.cpp
        ${PROJECT_SOURCE_DIR}/overlay/src/machinefeed.cpp
        ${PROJECT_SOURCE_DIR}/overlay/src/readings.cpp
        src/parts.cpp
        src/pictures.cpp
        src/presetstore.cpp
        src/placesearch.cpp
        src/callcli.cpp
        src/eyefinder.cpp
        src/eyemaker.cpp
        src/json.cpp
        src/projectfolder.cpp
        src/projectbuild.cpp
        src/builtthemes.cpp
        src/projects.cpp
        src/inflate.cpp
        src/psdfile.cpp
        src/psdproject.cpp
        src/resources.cpp
        src/rigedit.cpp
        src/rigpaint.cpp
        src/scenedrag.cpp
        src/sceneedit.cpp
        src/strand.cpp
        src/scenestill.cpp
        src/stagedcapabilities.cpp
        src/steam_authors.cpp
        src/steam_client.cpp
        src/steam_library.cpp
        src/steam_workshop.cpp
        src/themepreview.cpp
        src/tray.cpp
        src/updates.cpp
        src/traymenu.cpp
        src/webpreview.cpp
        src/workshop.cpp
        src/workshop_item.cpp
        src/workshop_publish.cpp
        ${CMAKE_CURRENT_BINARY_DIR}/web.rc
        ${config_src}/commit.cpp
        ${config_src}/store.cpp
        ${config_src}/leftimports.cpp
        ${config_src}/staging.cpp
        ${config_src}/sceneimport.cpp
        ${config_src}/webimport.cpp
        ${config_src}/exporter.cpp
        ${config_src}/remux.cpp
        ${config_src}/transcode.cpp
        ${config_src}/h264.cpp
        ${config_src}/mp4copy.cpp ${config_src}/hdrstream.cpp
        ${config_src}/transcodeapart.cpp
        ${config_src}/hdrimport.cpp ${config_src}/hdrstage.cpp
        ${config_src}/devices.cpp
        ${config_src}/fonts.cpp
    DESCRIPTION "AnimeLogon"
    LIBS animelogon_render animelogon_scene_preview animelogon_web_host animelogon_video_host animelogon_lua animelogon_frontend_link webview2::loader mfplat mfreadwrite mfuuid mmdevapi ole32 shell32 shlwapi comdlg32 secur32 advapi32 wtsapi32
         crypt32 dwmapi delayimp windowsapp shcore dxgi pdh iphlpapi ws2_32)
# steam/src for the app id the Steam helper is started with (appid.h) and the Workshop's age ratings (rating.h).
target_include_directories(app PRIVATE src ${config_src} ${PROJECT_SOURCE_DIR}/steam/src)
add_dependencies(app example_files)
# A theme's preview loops a video and its sound, and reads decoded frames, as the logon screen does:
# with the overlay's own header-only pieces of it (looping.h, soundloop.h, nv12.h).
set_source_files_properties(src/themepreview.cpp PROPERTIES INCLUDE_DIRECTORIES ${PROJECT_SOURCE_DIR}/overlay/src)
# The lock-screen preview's components that take input run on the logon screen's own component layer
# and press router (locksession.h), as the parser's development session runs them.
set_source_files_properties(src/locksession.cpp ${PROJECT_SOURCE_DIR}/overlay/src/componentlayer.cpp
                            ${PROJECT_SOURCE_DIR}/overlay/src/storefeed.cpp
                            PROPERTIES INCLUDE_DIRECTORIES ${PROJECT_SOURCE_DIR}/overlay/src)
# The lock-screen preview reads the machine and its network for format 2 components with the logon
# screen's own reader (machinefeed.h), only while its theme's components read them.
set_source_files_properties(src/host.cpp src/host_lock.cpp ${PROJECT_SOURCE_DIR}/overlay/src/machinefeed.cpp
                            ${PROJECT_SOURCE_DIR}/overlay/src/readings.cpp
                            PROPERTIES INCLUDE_DIRECTORIES ${PROJECT_SOURCE_DIR}/overlay/src)
add_dependencies(app app_web)
# A web wallpaper is drawn once on import, by web.exe in its sandbox, for its still (webimport.h).
add_dependencies(app web)
# The agent reads Windows' media controls through C++/WinRT, which needs C++20's <coroutine>:
# under C++17 it falls back to <experimental/coroutine>, which newer MSVC refuses to compile.
set_target_properties(app PROPERTIES CXX_STANDARD 20)
# Windows N has no Media Foundation without the Media Feature Pack, and the elevated helper needs
# no browser: both are loaded only when used, so the app can say what is missing.
target_link_options(app PRIVATE /DELAYLOAD:mfplat.dll /DELAYLOAD:mfreadwrite.dll /DELAYLOAD:WebView2Loader.dll)
animelogon_digest(app webview2_loader kWebView2LoaderDigest)
add_custom_command(TARGET app POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:webview2::loader> $<TARGET_FILE_DIR:app>)
