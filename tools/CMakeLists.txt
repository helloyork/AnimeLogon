# Developer tools; not installed.
add_executable(transcode_cli transcode_cli.cpp ${PROJECT_SOURCE_DIR}/config/src/transcode.cpp
    ${PROJECT_SOURCE_DIR}/config/src/h264.cpp ${PROJECT_SOURCE_DIR}/config/src/mp4copy.cpp)
animelogon_locales_rc(tool_locales)
target_sources(transcode_cli PRIVATE ${tool_locales})
target_link_libraries(transcode_cli PRIVATE animelogon_common mfplat mfreadwrite mfuuid ole32)

# The settings app's importer and exporter without its window, for testing them on a machine.
add_executable(import_cli import_cli.cpp
    ${PROJECT_SOURCE_DIR}/config/src/exporter.cpp
    ${PROJECT_SOURCE_DIR}/config/src/remux.cpp
    ${PROJECT_SOURCE_DIR}/config/src/staging.cpp
    ${PROJECT_SOURCE_DIR}/config/src/fonts.cpp
    ${PROJECT_SOURCE_DIR}/config/src/sceneimport.cpp
    ${PROJECT_SOURCE_DIR}/config/src/store.cpp
    ${PROJECT_SOURCE_DIR}/config/src/transcode.cpp
    ${PROJECT_SOURCE_DIR}/config/src/h264.cpp
    ${PROJECT_SOURCE_DIR}/config/src/mp4copy.cpp
    ${PROJECT_SOURCE_DIR}/config/src/transcodeapart.cpp)
target_link_libraries(import_cli PRIVATE animelogon_common animelogon_render animelogon_scene_host animelogon_lua mfplat mfreadwrite mfuuid ole32)
# The importer's messages come from res/locales.
animelogon_locales_rc(tool_locales)
target_sources(import_cli PRIVATE ${tool_locales})

add_executable(skin_preview skin_preview.cpp ${PROJECT_SOURCE_DIR}/app/src/json.cpp)
target_include_directories(skin_preview PRIVATE ${PROJECT_SOURCE_DIR}/app/src)
# A component's Lottie images are drawn here, for the author, rather than in the sandboxed renderer.
target_link_libraries(skin_preview PRIVATE animelogon_render animelogon_lottie ole32)

# The components' own data through the AnimeLogon service, as the Feed page reads and writes it.
add_executable(feed_cli feed_cli.cpp ${PROJECT_SOURCE_DIR}/app/src/json.cpp ${PROJECT_SOURCE_DIR}/app/src/feeddata.cpp)
target_include_directories(feed_cli PRIVATE ${PROJECT_SOURCE_DIR}/app/src)
target_link_libraries(feed_cli PRIVATE animelogon_common)

# Components and theme packages checked by AnimeLogon's own readers, packages packed, and the
# component attribute reference written (skills/animelogon-components).
# Reads a font file's family as the settings app does (config/src/fonts.cpp).
add_executable(component_check component_check.cpp ${PROJECT_SOURCE_DIR}/config/src/fonts.cpp)
target_include_directories(component_check PRIVATE ${PROJECT_SOURCE_DIR}/config/src)
target_link_libraries(component_check PRIVATE animelogon_common animelogon_render animelogon_lottie animelogon_lua)
# The component skill's examples are what AnimeLogon accepts, and its attribute reference is the one
# the reader gives.
set(component_skill ${PROJECT_SOURCE_DIR}/skills/animelogon-components)
file(GLOB component_examples CONFIGURE_DEPENDS ${component_skill}/examples/*.xml)
add_test(NAME component_examples COMMAND component_check ${component_examples} ${component_skill}/examples/theme)
file(GLOB format2_examples CONFIGURE_DEPENDS ${component_skill}/examples/*/component.alc)
add_test(NAME component_format2_examples COMMAND component_check ${format2_examples})
add_test(NAME component_reference COMMAND component_check --check-reference ${component_skill}/reference/attributes.md)
add_test(NAME component_css_reference COMMAND component_check --check-css-reference ${component_skill}/reference/css.md)
# The built-in components written in format 2 (common/components/*.alc) read with nothing to note.
add_test(NAME component_builtins COMMAND component_check --check-builtins)

# Plugins checked by AnimeLogon's own reader, their file lists written and plugin folders packed
# (skills/animelogon-plugins). The skill's example manifest is one AnimeLogon accepts.
add_executable(plugin_check plugin_check.cpp)
target_link_libraries(plugin_check PRIVATE animelogon_common)
set(plugin_skill ${PROJECT_SOURCE_DIR}/skills/animelogon-plugins)
add_test(NAME plugin_examples COMMAND plugin_check ${plugin_skill}/examples/plugin.xml)

# Scenes checked by AnimeLogon's own reader and shader contract, and the scene attribute reference
# written (skills/animelogon-scenes).
# Sounds are decoded by the importer's own transcoder.
add_executable(scene_check scene_check.cpp ${PROJECT_SOURCE_DIR}/scene/src/contract.cpp ${PROJECT_SOURCE_DIR}/config/src/transcode.cpp
    ${PROJECT_SOURCE_DIR}/config/src/h264.cpp ${PROJECT_SOURCE_DIR}/config/src/mp4copy.cpp)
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
add_executable(scene_preview scene_preview.cpp
    ${PROJECT_SOURCE_DIR}/config/src/staging.cpp
    ${PROJECT_SOURCE_DIR}/config/src/fonts.cpp
    ${PROJECT_SOURCE_DIR}/config/src/sceneimport.cpp
    ${PROJECT_SOURCE_DIR}/config/src/transcode.cpp
    ${PROJECT_SOURCE_DIR}/config/src/h264.cpp
    ${PROJECT_SOURCE_DIR}/config/src/mp4copy.cpp
    ${PROJECT_SOURCE_DIR}/config/src/transcodeapart.cpp)
target_link_libraries(scene_preview PRIVATE animelogon_scene_preview animelogon_render animelogon_lua mfplat mfreadwrite mfuuid ole32)
target_sources(scene_preview PRIVATE ${tool_locales})
target_link_libraries(theme_fixture PRIVATE animelogon_common bcrypt)

# A format 2 component developed without a lock screen: drawn by the overlay's own component layer,
# its backend and frontend scripts and its requests run in the product's sandboxes from beside the
# program (backend.exe, frontend.exe, fetcher.exe), a WebView2 panel beside it (component_dev/main.cpp).
# Not installed, like the other tools here.
set(COMPONENT_DEV_PANEL ${CMAKE_CURRENT_SOURCE_DIR}/component_dev/panel.html)
configure_file(component_dev/panel.rc.in ${CMAKE_CURRENT_BINARY_DIR}/component_dev_panel.rc @ONLY)
set_source_files_properties(${CMAKE_CURRENT_BINARY_DIR}/component_dev_panel.rc PROPERTIES OBJECT_DEPENDS ${COMPONENT_DEV_PANEL})
animelogon_add_executable(component_dev WIN32 LOCALES
    SOURCES component_dev/main.cpp component_dev/devhost.cpp ${CMAKE_CURRENT_BINARY_DIR}/component_dev_panel.rc
        ${PROJECT_SOURCE_DIR}/overlay/src/componentlayer.cpp ${PROJECT_SOURCE_DIR}/overlay/src/storefeed.cpp ${PROJECT_SOURCE_DIR}/app/src/json.cpp
    DESCRIPTION "AnimeLogon Component Development"
    LIBS animelogon_render animelogon_lottie animelogon_frontend_link webview2::loader d3d11 dxgi d2d1 crypt32 ole32 shell32 delayimp)
# A console program, so that what the scripts print shows where it was started, with the windows of
# a windowed one (per-monitor DPI, common controls 6).
set_target_properties(component_dev PROPERTIES WIN32_EXECUTABLE OFF)
target_include_directories(component_dev PRIVATE ${PROJECT_SOURCE_DIR}/overlay/src ${PROJECT_SOURCE_DIR}/app/src)
target_link_options(component_dev PRIVATE /DELAYLOAD:WebView2Loader.dll)
add_dependencies(component_dev backend frontend fetcher component_check)
add_custom_command(TARGET component_dev POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:webview2::loader> $<TARGET_FILE_DIR:component_dev>)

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
    DESCRIPTION "AnimeLogon Setup Preview"
    LIBS mfuuid ole32 oleaut32 shell32 comctl32 d2d1 dwrite dwmapi wbemuuid)
# A console program, though its windows need the manifest of a windowed one (common controls 6).
set_target_properties(setup_preview PROPERTIES WIN32_EXECUTABLE OFF)
# The installer's list of what it installs (installer/CMakeLists.txt).
target_include_directories(setup_preview PRIVATE ${ANIMELOGON_PAYLOAD_INCLUDE})
