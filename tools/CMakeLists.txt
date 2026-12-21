# Developer tools; not installed.
add_executable(transcode_cli transcode_cli.cpp ${PROJECT_SOURCE_DIR}/config/src/transcode.cpp
    ${PROJECT_SOURCE_DIR}/config/src/h264.cpp ${PROJECT_SOURCE_DIR}/config/src/mp4copy.cpp ${PROJECT_SOURCE_DIR}/config/src/hdrstream.cpp)
animelogon_locales_rc(tool_locales)
target_sources(transcode_cli PRIVATE ${tool_locales})
target_link_libraries(transcode_cli PRIVATE animelogon_common mfplat mfreadwrite mfuuid ole32)

# The settings app's importer (config/src/staging.cpp) and what it stages with, for the tools that
# stage a file as the settings app does. A theme package's web wallpaper is staged as the settings
# app stages it, drawn once by web.exe; the importer's messages come from res/locales.
set(staging_sources
    ${PROJECT_SOURCE_DIR}/config/src/staging.cpp
    ${PROJECT_SOURCE_DIR}/config/src/fonts.cpp
    ${PROJECT_SOURCE_DIR}/config/src/sceneimport.cpp
    ${PROJECT_SOURCE_DIR}/config/src/transcode.cpp
    ${PROJECT_SOURCE_DIR}/config/src/h264.cpp
    ${PROJECT_SOURCE_DIR}/config/src/mp4copy.cpp ${PROJECT_SOURCE_DIR}/config/src/hdrstream.cpp
    ${PROJECT_SOURCE_DIR}/config/src/transcodeapart.cpp
    ${PROJECT_SOURCE_DIR}/config/src/hdrimport.cpp ${PROJECT_SOURCE_DIR}/config/src/hdrstage.cpp
    ${PROJECT_SOURCE_DIR}/config/src/webimport.cpp
    ${PROJECT_SOURCE_DIR}/app/src/json.cpp)
set(staging_libraries animelogon_common animelogon_render animelogon_scene_host animelogon_lua animelogon_web_host
    animelogon_video_host mfplat mfreadwrite mfuuid ole32 d3d11 dxgi)

# The settings app's importer and exporter without its window, for testing them on a machine.
add_executable(import_cli import_cli.cpp
    ${PROJECT_SOURCE_DIR}/config/src/exporter.cpp
    ${PROJECT_SOURCE_DIR}/config/src/remux.cpp
    ${PROJECT_SOURCE_DIR}/config/src/store.cpp
    ${staging_sources} ${tool_locales})
target_include_directories(import_cli PRIVATE ${PROJECT_SOURCE_DIR}/app/src)
target_link_libraries(import_cli PRIVATE ${staging_libraries})

# A theme drawn as the logon screen draws it, by the overlay's own presenter, and by the settings app's
# pictures beside it.
include(${PROJECT_SOURCE_DIR}/cmake/CompileShader.cmake)
include(${PROJECT_SOURCE_DIR}/overlay/shaders/shaders.cmake)
add_executable(lock_picture lock_picture.cpp
    ${PROJECT_SOURCE_DIR}/overlay/src/presenter.cpp
    ${PROJECT_SOURCE_DIR}/overlay/src/gpublur.cpp
    ${PROJECT_SOURCE_DIR}/overlay/src/picture.cpp
    ${PROJECT_SOURCE_DIR}/overlay/src/plan.cpp
    ${PROJECT_SOURCE_DIR}/overlay/src/player.cpp
    ${PROJECT_SOURCE_DIR}/overlay/src/hdrvideo.cpp
    ${PROJECT_SOURCE_DIR}/overlay/src/scenes.cpp
    ${PROJECT_SOURCE_DIR}/overlay/src/scenestills.cpp
    ${PROJECT_SOURCE_DIR}/overlay/src/wallhealth.cpp
    ${PROJECT_SOURCE_DIR}/overlay/src/componentlayer.cpp
    ${PROJECT_SOURCE_DIR}/overlay/src/storefeed.cpp
    ${PROJECT_SOURCE_DIR}/app/src/parts.cpp
    ${PROJECT_SOURCE_DIR}/app/src/pictures.cpp
    ${PROJECT_SOURCE_DIR}/app/src/scenestill.cpp
    ${PROJECT_SOURCE_DIR}/app/src/library.cpp
    ${PROJECT_SOURCE_DIR}/app/src/feedcards.cpp
    ${PROJECT_SOURCE_DIR}/app/src/json.cpp
    ${tool_locales})
animelogon_overlay_shaders(lock_picture)
target_include_directories(lock_picture PRIVATE ${PROJECT_SOURCE_DIR}/overlay/src ${PROJECT_SOURCE_DIR}/app/src)
target_link_libraries(lock_picture PRIVATE animelogon_render animelogon_scene_host animelogon_video_host d3d11 dxgi dcomp dwmapi d2d1 dwrite dxguid mfplat mfreadwrite
    mfuuid ole32)

add_executable(skin_preview skin_preview.cpp ${PROJECT_SOURCE_DIR}/app/src/json.cpp)
target_include_directories(skin_preview PRIVATE ${PROJECT_SOURCE_DIR}/app/src)
# A component's Lottie images are drawn here, for the author, rather than in the sandboxed renderer.
target_link_libraries(skin_preview PRIVATE animelogon_render animelogon_lottie ole32)

# Signs plugins as AnimeLogon's maintainer (animelogon/plugin.h Vouched). Run by the maintainer only;
# not installed.
add_executable(plugin_sign plugin_sign.cpp)
target_link_libraries(plugin_sign PRIVATE animelogon_common bcrypt)

# A picture bent by bones (animelogon/rig.h), drawn on the processor; also times it and fuzzes its reader.
add_executable(rig_preview rig_preview.cpp)
target_link_libraries(rig_preview PRIVATE animelogon_common ole32)

# The Editor's eye finder on a picture file, for measuring it against lines placed by hand.
add_executable(eye_finder eye_finder.cpp ${PROJECT_SOURCE_DIR}/app/src/eyefinder.cpp)
target_include_directories(eye_finder PRIVATE ${PROJECT_SOURCE_DIR}/app/src)
target_link_libraries(eye_finder PRIVATE animelogon_common ole32)

# The eyes it makes to close, of a picture file and their lines.
add_executable(eye_maker eye_maker.cpp ${PROJECT_SOURCE_DIR}/app/src/eyemaker.cpp ${PROJECT_SOURCE_DIR}/app/src/eyefinder.cpp)
target_include_directories(eye_maker PRIVATE ${PROJECT_SOURCE_DIR}/app/src)
target_link_libraries(eye_maker PRIVATE animelogon_common ole32)

# An area of a picture painted, picked and cut out (animelogon/paint.h) as a text says, written as PNG.
add_executable(paint_preview paint_preview.cpp)
target_link_libraries(paint_preview PRIVATE animelogon_common ole32)

# The components' own data through the AnimeLogon service, as the Feed page reads and writes it.
add_executable(feed_cli feed_cli.cpp ${PROJECT_SOURCE_DIR}/app/src/json.cpp ${PROJECT_SOURCE_DIR}/app/src/feeddata.cpp)
target_include_directories(feed_cli PRIVATE ${PROJECT_SOURCE_DIR}/app/src)
target_link_libraries(feed_cli PRIVATE animelogon_common)

# The component skill's examples are what AnimeLogon accepts, its references are the ones the readers
# give, and the built-in components written in format 2 (common/components/*.alc) read with nothing
# to note: each checked by the parser (parser/), which is built whether or not the tests are.
set(component_skill ${PROJECT_SOURCE_DIR}/skills/animelogon-components)
file(GLOB component_examples CONFIGURE_DEPENDS ${component_skill}/examples/*.xml)
add_test(NAME component_examples COMMAND parser check ${component_examples} ${component_skill}/examples/theme)
file(GLOB format2_examples CONFIGURE_DEPENDS LIST_DIRECTORIES true ${component_skill}/examples/format2-*)
add_test(NAME component_format2_examples COMMAND parser check ${format2_examples})
add_test(NAME component_reference COMMAND parser reference --check ${component_skill}/reference/attributes.md)
add_test(NAME component_css_reference COMMAND parser reference --css --check ${component_skill}/reference/css.md)
add_test(NAME component_builtins COMMAND parser builtin --check)

# A whole plugin manifest is one AnimeLogon accepts, checked by the parser, which checks, lists and
# packs plugins as it does components.
add_test(NAME plugin_examples COMMAND parser check ${PROJECT_SOURCE_DIR}/tests/plugin/plugin.xml)

# Scenes checked by AnimeLogon's own reader and shader contract, and the scene attribute reference
# written (skills/animelogon-scenes).
# Sounds are decoded by the importer's own transcoder.
add_executable(scene_check scene_check.cpp ${PROJECT_SOURCE_DIR}/scene/src/contract.cpp ${PROJECT_SOURCE_DIR}/config/src/transcode.cpp
    ${PROJECT_SOURCE_DIR}/config/src/h264.cpp ${PROJECT_SOURCE_DIR}/config/src/mp4copy.cpp ${PROJECT_SOURCE_DIR}/config/src/hdrstream.cpp)
target_include_directories(scene_check PRIVATE ${PROJECT_SOURCE_DIR}/scene/src ${PROJECT_SOURCE_DIR}/config/src)
target_link_libraries(scene_check PRIVATE animelogon_common d3dcompiler mfplat mfreadwrite mfuuid ole32 delayimp)
target_sources(scene_check PRIVATE ${tool_locales})
# Loaded only when a scene has a sound, so the tool still starts where Media Foundation is missing
# (Windows N, some CI machines); the decoder checks for it first.
target_link_options(scene_check PRIVATE /DELAYLOAD:mfplat.dll /DELAYLOAD:mfreadwrite.dll)
# The scene skill's examples are what AnimeLogon accepts, and its attribute reference is the one the
# reader gives.
set(scene_skill ${PROJECT_SOURCE_DIR}/skills/animelogon-scenes)
file(GLOB scene_example_entries CONFIGURE_DEPENDS LIST_DIRECTORIES true ${scene_skill}/examples/*)
set(scene_examples)
foreach(entry IN LISTS scene_example_entries)
    if(IS_DIRECTORY ${entry})
        list(APPEND scene_examples ${entry})
    endif()
endforeach()
add_test(NAME scene_examples COMMAND scene_check ${scene_examples})
add_test(NAME scene_reference COMMAND scene_check --check-reference ${scene_skill}/reference/attributes.md)

add_executable(theme_fixture theme_fixture.cpp)
# What a sandbox started from the signed-in person's token can reach: run on a test machine while that
# person's computer is locked (the network process for components' backends depends on it).
add_executable(backend_probe backend_probe.cpp)
target_link_libraries(backend_probe PRIVATE animelogon_common ws2_32 winhttp iphlpapi wtsapi32)
# The network process as the agent drives it, for a test machine and the developer's own (see the file).
add_executable(network_probe network_probe.cpp)
target_link_libraries(network_probe PRIVATE animelogon_backend_link)
add_dependencies(network_probe fetcher backend)
add_executable(scene_preview scene_preview.cpp scene_live.cpp
    ${PROJECT_SOURCE_DIR}/config/src/staging.cpp
    ${PROJECT_SOURCE_DIR}/config/src/fonts.cpp
    ${PROJECT_SOURCE_DIR}/config/src/sceneimport.cpp
    ${PROJECT_SOURCE_DIR}/config/src/transcode.cpp
    ${PROJECT_SOURCE_DIR}/config/src/h264.cpp
    ${PROJECT_SOURCE_DIR}/config/src/mp4copy.cpp ${PROJECT_SOURCE_DIR}/config/src/hdrstream.cpp
    ${PROJECT_SOURCE_DIR}/config/src/transcodeapart.cpp
    ${PROJECT_SOURCE_DIR}/config/src/hdrimport.cpp ${PROJECT_SOURCE_DIR}/config/src/hdrstage.cpp
    ${PROJECT_SOURCE_DIR}/config/src/webimport.cpp
    ${PROJECT_SOURCE_DIR}/app/src/json.cpp)
target_include_directories(scene_preview PRIVATE ${PROJECT_SOURCE_DIR}/app/src)
target_link_libraries(scene_preview PRIVATE animelogon_scene_preview animelogon_render animelogon_lua animelogon_web_host animelogon_video_host mfplat mfreadwrite
                      mfuuid ole32 d3d11 dxgi winmm windowscodecs)
target_sources(scene_preview PRIVATE ${tool_locales})
target_link_libraries(theme_fixture PRIVATE animelogon_common bcrypt)

# Pictures of every page of the installer's and uninstaller's wizards, without installing.
animelogon_add_executable(setup_preview WIN32 LOCALES
    SOURCES setup_preview.cpp
        ${PROJECT_SOURCE_DIR}/installer/src/ui.cpp
        ${PROJECT_SOURCE_DIR}/installer/src/wizards.cpp
        ${PROJECT_SOURCE_DIR}/installer/src/engine.cpp
        ${PROJECT_SOURCE_DIR}/installer/src/drives.cpp
        ${PROJECT_SOURCE_DIR}/installer/src/payload.cpp
        ${PROJECT_SOURCE_DIR}/installer/src/restart.cpp
        ${PROJECT_SOURCE_DIR}/installer/src/assoc.cpp
        ${PROJECT_SOURCE_DIR}/installer/src/webview2.cpp
    DESCRIPTION "AnimeLogon Setup Preview"
    LIBS mfuuid ole32 oleaut32 shell32 comctl32 d2d1 dwrite dwmapi wbemuuid winhttp wintrust crypt32)
# A console program, though its windows need the manifest of a windowed one (common controls 6).
set_target_properties(setup_preview PROPERTIES WIN32_EXECUTABLE OFF)
# The installer's list of what it installs (installer/CMakeLists.txt).
target_include_directories(setup_preview PRIVATE ${ANIMELOGON_PAYLOAD_INCLUDE})

# video.exe's parent on this machine: the sandboxed HDR video decoder started, frames taken and timed,
# the first one written as a PNG.
add_executable(video_probe video_probe.cpp)
target_include_directories(video_probe PRIVATE ${PROJECT_SOURCE_DIR}/tests)
target_link_libraries(video_probe PRIVATE animelogon_video_host ole32 windowscodecs)
add_dependencies(video_probe video)

# Makes a staged HDR video wallpaper from an AV1 or VP9 file (hdr_stage.cpp), until the settings app imports them.
add_executable(hdr_stage hdr_stage.cpp ${PROJECT_SOURCE_DIR}/config/src/hdrstage.cpp ${PROJECT_SOURCE_DIR}/config/src/transcode.cpp
    ${PROJECT_SOURCE_DIR}/config/src/h264.cpp ${PROJECT_SOURCE_DIR}/config/src/mp4copy.cpp ${PROJECT_SOURCE_DIR}/config/src/hdrstream.cpp ${tool_locales})
target_include_directories(hdr_stage PRIVATE ${PROJECT_SOURCE_DIR}/tests)
target_link_libraries(hdr_stage PRIVATE animelogon_common animelogon_video_host d3d11 mfplat mfreadwrite mfuuid ole32)
add_dependencies(hdr_stage video)
