add_executable(animelogon_tests runner.cpp common_tests.cpp clock_tests.cpp skin_tests.cpp wake_tests.cpp press_tests.cpp data_tests.cpp
                               theme_tests.cpp resolve_tests.cpp motion_tests.cpp)
target_sources(animelogon_tests PRIVATE image_tests.cpp package_tests.cpp look_tests.cpp)
# The sandbox's AppContainer profiles: whose they are, and the sweep of those left behind.
target_sources(animelogon_tests PRIVATE sandbox_tests.cpp)
# What a program takes from its own folder (beside.h), and the digests the build wrote for it.
target_sources(animelogon_tests PRIVATE beside_tests.cpp)
animelogon_digest(animelogon_tests overlay kOverlayDigest)
animelogon_digest(animelogon_tests webview2_loader kWebView2LoaderDigest)
# The graphics device the settings app's previews share, on the card chosen.
target_sources(animelogon_tests PRIVATE previewdevice_tests.cpp)
# Format 2 components: the expression language their markup is written in, and component.alc.
target_sources(animelogon_tests PRIVATE expr_tests.cpp alc_tests.cpp alcrender_tests.cpp alcmotion_tests.cpp)
# Their words in other languages: <strings>, t(), Locale and the settings app's lookups.
target_sources(animelogon_tests PRIVATE alctext_tests.cpp)
# The time in other time zones: Time.at and Time.offset.
target_sources(animelogon_tests PRIVATE zones_tests.cpp)
# Their styles: CSS read, matched, cascaded and computed.
target_sources(animelogon_tests PRIVATE css_tests.cpp)
target_sources(animelogon_tests PRIVATE alchtml_tests.cpp)
# Their own data: the store, its strict form, the Feed's modules and the write path the service takes.
target_sources(animelogon_tests PRIVATE componentdata_tests.cpp)
# The built-in components' own data and scripts, through the same paths as an imported component's.
target_sources(animelogon_tests PRIVATE builtin_data_tests.cpp)
# Their backends: the trimmed Lua, the script's API, the messages, and backend.exe in its sandbox.
target_sources(animelogon_tests PRIVATE backend_tests.cpp)
# Their declared sources, the decoders (xml, rss, ics) and the pictures backends make.
target_sources(animelogon_tests PRIVATE sources_tests.cpp)
target_link_libraries(animelogon_tests PRIVATE animelogon_lua)
add_dependencies(animelogon_tests backend)
# Their network: the list's rules, secrets, the policy, fetch and ws.connect, and fetcher.exe.
target_sources(animelogon_tests PRIVATE network_tests.cpp)
# Their requests to this computer's own addresses, and the process without a container that sends them.
target_sources(animelogon_tests PRIVATE loopback_tests.cpp)
add_dependencies(animelogon_tests fetcher)
# Their frontend scripts: reading the script, the markup's variables, the messages, the script's API,
# and frontend.exe in its sandbox with the screen's side around it.
target_sources(animelogon_tests PRIVATE frontend_tests.cpp)
target_link_libraries(animelogon_tests PRIVATE animelogon_frontend_lua)
add_dependencies(animelogon_tests frontend)
# The tools around their scripts: the failure lines in their logs, the settings app's reading of the
# logs and the last crash, and the parser's development session without its window, with the real
# sandboxes, and its control pipe. The lock screen's reading of the pictures a store names
# (overlay/src/storefeed.cpp) is what the session's canvas reads its own pictures with.
target_sources(animelogon_tests PRIVATE devsession_tests.cpp ${PROJECT_SOURCE_DIR}/app/src/componentlogs.cpp
                                        ${PROJECT_SOURCE_DIR}/parser/src/devhost.cpp
                                        ${PROJECT_SOURCE_DIR}/parser/src/devpipe.cpp
                                        ${PROJECT_SOURCE_DIR}/overlay/src/storefeed.cpp)
target_link_libraries(animelogon_tests PRIVATE crypt32 shell32)
# The theme list the logon screen moves through, and the sign-in picture handed to the agent.
target_sources(animelogon_tests PRIVATE rotation_tests.cpp)
# The wallpaper blur on the graphics card against the same blur on the processor, on WARP.
include(${PROJECT_SOURCE_DIR}/cmake/CompileShader.cmake)
target_sources(animelogon_tests PRIVATE gpublur_tests.cpp ${PROJECT_SOURCE_DIR}/overlay/src/gpublur.cpp)
# The shaders are the overlay's, whose presenter draws the layers of themes in layers_tests.cpp.
include(${PROJECT_SOURCE_DIR}/overlay/shaders/shaders.cmake)
animelogon_overlay_shaders(animelogon_tests)
target_sources(animelogon_tests PRIVATE scenegraph_tests.cpp)
target_sources(animelogon_tests PRIVATE scene_runtime_tests.cpp)
target_sources(animelogon_tests PRIVATE web_tests.cpp websettings_tests.cpp webimport_tests.cpp)
# Web wallpapers on the logon screen (overlay/src/webwalls.h), and the failures they and scenes count.
target_sources(animelogon_tests PRIVATE webwalls_tests.cpp ${PROJECT_SOURCE_DIR}/overlay/src/webwalls.cpp
                                        ${PROJECT_SOURCE_DIR}/overlay/src/wallhealth.cpp)
target_link_libraries(animelogon_tests PRIVATE animelogon_web_host)
add_dependencies(animelogon_tests web)
# HDR video wallpapers: video.exe in its sandbox and the parent's side.
target_sources(animelogon_tests PRIVATE video_tests.cpp)
target_compile_definitions(animelogon_tests PRIVATE "ANIMELOGON_HDR_CLIPS_DIR=L\"${PROJECT_SOURCE_DIR}/tests/media\"")
target_link_libraries(animelogon_tests PRIVATE animelogon_video_host)
add_dependencies(animelogon_tests video)
# Scene textures: the file format, and the encoder the sandboxed renderer runs at import, on WARP.
target_sources(animelogon_tests PRIVATE texture_tests.cpp ${PROJECT_SOURCE_DIR}/scene/src/texencode.cpp)
target_include_directories(animelogon_tests PRIVATE ${PROJECT_SOURCE_DIR}/scene/src)
target_link_libraries(animelogon_tests PRIVATE directxtex)
add_dependencies(animelogon_tests scene)
# The scene importer and renderer that scene.exe runs, here on WARP, compared pixel by pixel.
target_sources(animelogon_tests PRIVATE scene_render_tests.cpp ${PROJECT_SOURCE_DIR}/scene/src/renderer.cpp ${PROJECT_SOURCE_DIR}/scene/src/contract.cpp ${PROJECT_SOURCE_DIR}/scene/src/effects.cpp ${PROJECT_SOURCE_DIR}/scene/src/particles.cpp
                                        ${PROJECT_SOURCE_DIR}/scene/src/import.cpp)
target_link_libraries(animelogon_tests PRIVATE animelogon_lottie)
# A component's animated images: APNG and animated WebP taken apart, Lottie drawn into frames, the
# parts an <image> plays.
target_sources(animelogon_tests PRIVATE alcanimated_tests.cpp)
include(${PROJECT_SOURCE_DIR}/scene/shaders/shaders.cmake)
animelogon_scene_shaders(animelogon_tests)
target_include_directories(animelogon_tests PRIVATE
    ${PROJECT_SOURCE_DIR}/vendor/thorvg/src/common
    ${PROJECT_SOURCE_DIR}/vendor/thorvg/src/renderer
    ${PROJECT_BINARY_DIR}/vendor/thorvg/config)
target_link_libraries(animelogon_tests PRIVATE thorvg d3dcompiler windowscodecs)
# The overlay's plan and its reading of still wallpapers need nothing but animelogon_common.
target_sources(animelogon_tests PRIVATE overlay_tests.cpp ${PROJECT_SOURCE_DIR}/overlay/src/plan.cpp
                                        ${PROJECT_SOURCE_DIR}/overlay/src/picture.cpp)
# The machine readings format 2 components show: their arithmetic, and the readers on this machine.
target_sources(animelogon_tests PRIVATE readings_tests.cpp ${PROJECT_SOURCE_DIR}/overlay/src/readings.cpp
                                        ${PROJECT_SOURCE_DIR}/overlay/src/machinefeed.cpp)
target_link_libraries(animelogon_tests PRIVATE pdh iphlpapi ws2_32)
# Keeping off Windows' shutdown, restart and update screens.
target_sources(animelogon_tests PRIVATE shutdown_tests.cpp ${PROJECT_SOURCE_DIR}/overlay/src/screen.cpp
                                        ${PROJECT_SOURCE_DIR}/overlay/src/winlogonwatch.cpp)
target_link_libraries(animelogon_tests PRIVATE wtsapi32 advapi32)
# The lock screen on several displays: layout changes, the password box's display, the span blur,
# the wake transition across a wall, and no display at all (header-only pieces, screen.cpp, plan.cpp).
target_sources(animelogon_tests PRIVATE display_tests.cpp)
# Giving way to Windows: the watchdog's rule, the launcher's reading of exit codes and of "Switch
# user", a pen or a touch waking the screen, and the parked overlay's planning (header-only).
target_sources(animelogon_tests PRIVATE runtime_tests.cpp)
# The watchdog's way out: the screen taken off without the stuck main thread, the child processes
# ended first, and the launcher watching the process go.
target_sources(animelogon_tests PRIVATE ending_tests.cpp ${PROJECT_SOURCE_DIR}/overlay/src/screenoff.cpp
                                        ${PROJECT_SOURCE_DIR}/overlay/src/endingwatch.cpp)
target_link_libraries(animelogon_tests PRIVATE dwmapi)
# The wallpaper's sound track giving way to other programs' sound, and not to one that only repeats
# it (header-only).
target_sources(animelogon_tests PRIVATE soundyield_tests.cpp)
# A loop crossfading back to its start: the format, settings.ini, and the arithmetic the player and
# the sound share (header-only).
target_sources(animelogon_tests PRIVATE loop_tests.cpp)
# How often a video wallpaper's new frames are drawn under the frame rate cap (header-only).
target_sources(animelogon_tests PRIVATE videocap_tests.cpp)
# The screen's loop turning once for each of the compositor's frames (header-only).
target_sources(animelogon_tests PRIVATE composepace_tests.cpp)
# The picture keeping an even time while it follows a sound track (header-only).
target_sources(animelogon_tests PRIVATE trackfollow_tests.cpp)
# Font files the library keeps: what is shown of one, and the component renderer drawing with one.
target_sources(animelogon_tests PRIVATE font_file_tests.cpp)
# Han characters drawn in the forms of a Chinese, Japanese or Korean language where the lock screen's
# writes none: which language, the fonts DirectWrite picks for them, and components drawn with them.
target_sources(animelogon_tests PRIVATE hanforms_tests.cpp)
# Font files in theme packages: their entries, importing them into the library, exporting them when asked.
target_sources(animelogon_tests PRIVATE package_font_tests.cpp)
# What the logon screen sets for components: the volume, mute and brightness, read back without
# changing anything (overlay/src/systemcontrol.cpp, with the output device the sound would use).
# The logon screen's music as a spectrum reads it, however loud it is turned (audio.cpp, below).
target_sources(animelogon_tests PRIVATE audio_tests.cpp)
target_sources(animelogon_tests PRIVATE systemcontrol_tests.cpp ${PROJECT_SOURCE_DIR}/overlay/src/systemcontrol.cpp
                                        ${PROJECT_SOURCE_DIR}/overlay/src/audio.cpp)
target_link_libraries(animelogon_tests PRIVATE mmdevapi)
# Asking things of what plays from the lock screen: the actions, where a seek lands, and what is shown
# before what plays answers (header-only).
target_sources(animelogon_tests PRIVATE mediaexpect_tests.cpp)
# Which media session is what plays, and the last track held between two tracks (header-only).
target_sources(animelogon_tests PRIVATE mediasessions_tests.cpp)
# A scene's greeting: the format, which plays and how loud, the agent's rule for reaching the
# desktop (app/src/arrival.h, header-only) and the importer's decoding of a sound.
target_sources(animelogon_tests PRIVATE greeting_tests.cpp)
# A theme's own greeting in theme.xml and the sounds a theme package carries for it: the format, the
# entries, the library keeping them, and exporting and importing a theme with them.
target_sources(animelogon_tests PRIVATE greeting_package_tests.cpp)
# Which of the other displays get a still after a wake, what each is cut from, and the blur.
target_sources(animelogon_tests PRIVATE stills_tests.cpp ${PROJECT_SOURCE_DIR}/overlay/src/stills.cpp)
target_include_directories(animelogon_tests PRIVATE ${PROJECT_SOURCE_DIR}/overlay/src)
# The lock screen holding the display on, and covering a password screen nobody used again.
target_sources(animelogon_tests PRIVATE lockstay_tests.cpp)
# The installer taking back an uninstall's deletions at the next restart.
target_sources(animelogon_tests PRIVATE restart_tests.cpp ${PROJECT_SOURCE_DIR}/installer/src/restart.cpp)
target_include_directories(animelogon_tests PRIVATE ${PROJECT_SOURCE_DIR}/installer/src)
# The installer's check that the WebView2 bootstrapper it downloads is Microsoft's, against the
# WebView2 loader Microsoft signed.
target_sources(animelogon_tests PRIVATE webview2_tests.cpp ${PROJECT_SOURCE_DIR}/installer/src/webview2.cpp)
target_link_libraries(animelogon_tests PRIVATE winhttp wintrust crypt32)
target_compile_definitions(animelogon_tests PRIVATE
    "ANIMELOGON_WEBVIEW2_LOADER=\"${PROJECT_SOURCE_DIR}/vendor/webview2/x64/WebView2Loader.dll\"")
# What install.exe carries against the list it was made from (installer/CMakeLists.txt), read out
# of the install.exe this build made, and which architecture a machine gets.
target_sources(animelogon_tests PRIVATE payload_tests.cpp ${PROJECT_SOURCE_DIR}/installer/src/payload.cpp)
target_include_directories(animelogon_tests PRIVATE ${ANIMELOGON_PAYLOAD_INCLUDE})
add_dependencies(animelogon_tests installer)
target_compile_definitions(animelogon_tests PRIVATE "ANIMELOGON_INSTALL_EXE=\"$<TARGET_FILE:installer>\"")
# The bundled wallpaper's video, which player_tests.cpp checks against what install.exe says of it.
target_compile_definitions(animelogon_tests PRIVATE
    "ANIMELOGON_BUNDLED_WALLPAPER=\"${PROJECT_SOURCE_DIR}/res/wallpapers/soft-hills.mp4\"")
target_link_libraries(animelogon_tests PRIVATE animelogon_common)
# The strings, read in Simplified Chinese (common_tests.cpp's main), which the tests expect.
animelogon_locales_rc(test_locales)
target_sources(animelogon_tests PRIVATE ${test_locales})
# The tests run as several processes side by side (ctest --parallel), each with a part of them, the parts
# about as long as each other (runner.cpp); those that must have the machine to themselves (SERIAL_TEST)
# run in a process of their own, which ctest starts only with nothing beside it. Run without arguments,
# the program still runs every test one after another.
set(ANIMELOGON_TEST_PARTS 8 CACHE STRING "Parts the unit tests are run in, side by side, under ctest")
foreach(part RANGE 1 ${ANIMELOGON_TEST_PARTS})
    add_test(NAME animelogon_tests_${part} COMMAND animelogon_tests --part ${part}/${ANIMELOGON_TEST_PARTS})
    list(APPEND test_parts animelogon_tests_${part})
endforeach()
add_test(NAME animelogon_tests_serial COMMAND animelogon_tests --part serial)
set_tests_properties(animelogon_tests_serial PROPERTIES RUN_SERIAL TRUE)
# A part takes a minute or two. A test stuck in a graphics driver or in Media Foundation is ended after
# twenty minutes and counts as a failure, rather than holding a CI runner for hours.
set_tests_properties(${test_parts} animelogon_tests_serial PROPERTIES TIMEOUT 1200)

# The settings app's elevated commands, importer and exporter, run against scratch directories.
target_sources(animelogon_tests PRIVATE config_tests.cpp
    ${PROJECT_SOURCE_DIR}/config/src/commit.cpp
    ${PROJECT_SOURCE_DIR}/config/src/store.cpp
    ${PROJECT_SOURCE_DIR}/config/src/staging.cpp
    ${PROJECT_SOURCE_DIR}/config/src/fonts.cpp
    ${PROJECT_SOURCE_DIR}/config/src/sceneimport.cpp
    ${PROJECT_SOURCE_DIR}/config/src/webimport.cpp
    ${PROJECT_SOURCE_DIR}/config/src/exporter.cpp
    ${PROJECT_SOURCE_DIR}/config/src/transcode.cpp
    ${PROJECT_SOURCE_DIR}/config/src/h264.cpp
    ${PROJECT_SOURCE_DIR}/config/src/mp4copy.cpp ${PROJECT_SOURCE_DIR}/config/src/hdrstream.cpp
    ${PROJECT_SOURCE_DIR}/config/src/transcodeapart.cpp
    ${PROJECT_SOURCE_DIR}/config/src/hdrimport.cpp)
target_include_directories(animelogon_tests PRIVATE ${PROJECT_SOURCE_DIR}/config/src)
# Signed plugins: the manifest, signatures, the plugin archive, and the elevated helper installing one.
target_sources(animelogon_tests PRIVATE plugin_tests.cpp)
# What the elevated helper refuses to be used for: entries that only say they are plugins, staged files
# reached through links, removals while the data directory is not trusted, another account's imports.
target_sources(animelogon_tests PRIVATE elevated_store_tests.cpp)
# A plugin's engine as a child process, against a stand-in that speaks the same wire.
add_executable(animelogon_fake_engine fake_engine.cpp)
target_include_directories(animelogon_fake_engine PRIVATE ${PROJECT_SOURCE_DIR}/common/include)
target_link_libraries(animelogon_fake_engine PRIVATE d3d11 dxgi)
target_sources(animelogon_tests PRIVATE pluginhost_tests.cpp)
# Programs made aside, while Windows takes its time over them.
target_sources(animelogon_tests PRIVATE making_tests.cpp)
add_dependencies(animelogon_tests animelogon_fake_engine)
target_compile_definitions(animelogon_tests PRIVATE "ANIMELOGON_FAKE_ENGINE=L\"$<TARGET_FILE:animelogon_fake_engine>\"")
# A theme's background music: the format, settings.ini, which plays, and the library keeping it.
target_sources(animelogon_tests PRIVATE music_tests.cpp)
# Several music files drawn at random: the format, what is drawn remembered, and one after another.
target_sources(animelogon_tests PRIVATE music_playlist_tests.cpp)
# What a scene from someone else may bring, on both sides of the elevation.
target_sources(animelogon_tests PRIVATE scene_import_tests.cpp)
# The check an H.264 picture passes before it is copied rather than encoded again.
target_sources(animelogon_tests PRIVATE h264_tests.cpp)
# Where the library is: the drives an install may go on, and the stores following the library.
target_sources(animelogon_tests PRIVATE library_tests.cpp)
# Only export_sound_tests.cpp and player_tests.cpp call into Media Foundation, and they check
# first; delay-loading keeps the tests starting on a machine without Media Foundation.
target_link_libraries(animelogon_tests PRIVATE mfplat mfreadwrite mfuuid ole32 delayimp)
target_link_options(animelogon_tests PRIVATE /DELAYLOAD:mfplat.dll /DELAYLOAD:mfreadwrite.dll)

# Exporting a theme with its font files beside the package, with small fonts made in memory.
target_sources(animelogon_tests PRIVATE export_fonts_tests.cpp)
# Theme packages and components written by hand: what is refused of them, and what is made of their names.
target_sources(animelogon_tests PRIVATE formatlimits_tests.cpp ${PROJECT_SOURCE_DIR}/config/src/leftimports.cpp)
# Exporting a video wallpaper with its sound and importing it again, with Media Foundation for
# real on a clip made by the test.
target_sources(animelogon_tests PRIVATE export_sound_tests.cpp ${PROJECT_SOURCE_DIR}/config/src/remux.cpp)

# The overlay's video player decoding clips made by the test, in software on a WARP device and,
# where there is one, on a hardware device with video support.
target_sources(animelogon_tests PRIVATE player_tests.cpp ${PROJECT_SOURCE_DIR}/overlay/src/player.cpp ${PROJECT_SOURCE_DIR}/overlay/src/hdrvideo.cpp)
target_link_libraries(animelogon_tests PRIVATE d3d11)

# The new settings app's library and its messages, and what the icon in the notification area
# offers, against stores in memory.
target_sources(animelogon_tests PRIVATE app_tests.cpp ${PROJECT_SOURCE_DIR}/app/src/json.cpp
                                        ${PROJECT_SOURCE_DIR}/app/src/library.cpp
                                        ${PROJECT_SOURCE_DIR}/app/src/feedcards.cpp
                                        ${PROJECT_SOURCE_DIR}/app/src/traymenu.cpp)
# An author's projects: their folders, the edits to a scene, one undo for all of a project, the eyes found on a
# layer's picture, and building one through the importer and the elevated commands into a sandbox's library.
target_sources(animelogon_tests PRIVATE project_tests.cpp project_publish_tests.cpp sceneedit_tests.cpp eyes_tests.cpp sceneexposed_tests.cpp
                                        ${PROJECT_SOURCE_DIR}/app/src/eyefinder.cpp
                                        ${PROJECT_SOURCE_DIR}/app/src/eyemaker.cpp
                                        ${PROJECT_SOURCE_DIR}/app/src/projectfolder.cpp
                                        ${PROJECT_SOURCE_DIR}/app/src/projectbuild.cpp
                                        ${PROJECT_SOURCE_DIR}/app/src/builtthemes.cpp
                                        ${PROJECT_SOURCE_DIR}/app/src/projects.cpp
                                        ${PROJECT_SOURCE_DIR}/app/src/rigedit.cpp
                                        ${PROJECT_SOURCE_DIR}/app/src/rigpaint.cpp
                                        ${PROJECT_SOURCE_DIR}/app/src/scenedrag.cpp
                                        ${PROJECT_SOURCE_DIR}/app/src/sceneedit.cpp
                                        ${PROJECT_SOURCE_DIR}/app/src/strand.cpp
                                        ${PROJECT_SOURCE_DIR}/app/src/scenestill.cpp)
# Layered Photoshop files from anyone, read, decoded and made a project's scene; their deflate streams.
target_sources(animelogon_tests PRIVATE psd_tests.cpp ${PROJECT_SOURCE_DIR}/app/src/inflate.cpp
                                        ${PROJECT_SOURCE_DIR}/app/src/psdfile.cpp
                                        ${PROJECT_SOURCE_DIR}/app/src/psdproject.cpp)
# The examples the Editor offers, as install.exe carries them.
target_sources(animelogon_tests PRIVATE examples_tests.cpp ${PROJECT_SOURCE_DIR}/app/src/examples.cpp)
target_compile_definitions(animelogon_tests PRIVATE "ANIMELOGON_EXAMPLES_DIR=L\"${PROJECT_SOURCE_DIR}/res/examples\"")
# An author's own presets: their file, from anyone, and the folder they are kept in.
target_sources(animelogon_tests PRIVATE presetstore_tests.cpp ${PROJECT_SOURCE_DIR}/app/src/presetstore.cpp)
# Where a scene's layers are on a display, dragging them, and a project's scene on the settings app's stage.
target_sources(animelogon_tests PRIVATE scenestage_tests.cpp ${PROJECT_SOURCE_DIR}/app/src/livestage.cpp)
# Answers to the settings page's requests made on a thread of their own.
target_sources(animelogon_tests PRIVATE answering_tests.cpp ${PROJECT_SOURCE_DIR}/app/src/answering.cpp)
# The settings app's check for a newer version; with ANIMELOGON_NETWORK_TESTS=1, against GitHub and GitCode.
target_sources(animelogon_tests PRIVATE updates_tests.cpp ${PROJECT_SOURCE_DIR}/app/src/updates.cpp)
# The settings app's preview of a web wallpaper, in the sandbox where the CEF runtime is there.
target_sources(animelogon_tests PRIVATE webpreview_tests.cpp ${PROJECT_SOURCE_DIR}/app/src/webpreview.cpp)
# Finding Wallpaper Engine's video wallpapers, in folders the test lays out as Steam does.
target_sources(animelogon_tests PRIVATE workshop_tests.cpp ${PROJECT_SOURCE_DIR}/app/src/workshop.cpp)
# Reading who made Workshop items from Steam's answers; with ANIMELOGON_NETWORK_TESTS=1, asking Steam.
target_sources(animelogon_tests PRIVATE steam_authors_tests.cpp ${PROJECT_SOURCE_DIR}/app/src/steam_authors.cpp)
# The diagnostics' handling of text, and the zip they are written in.
target_sources(animelogon_tests PRIVATE diagnostics_tests.cpp ${PROJECT_SOURCE_DIR}/app/src/diagnostics_text.cpp)
target_include_directories(animelogon_tests PRIVATE ${PROJECT_SOURCE_DIR}/app/src)

# The settings app's pictures of themes: the wall of displays when spanning, and the components
# alone as a layer, drawn by the logon screen's renderer.
# Pictures from the signed-in person's session on their way to the lock screen, and what the settings
# app lists of what a component coming in can do.
target_sources(animelogon_tests PRIVATE userdata_tests.cpp ${PROJECT_SOURCE_DIR}/app/src/agentpictures.cpp
                                        ${PROJECT_SOURCE_DIR}/app/src/stagedcapabilities.cpp)
target_sources(animelogon_tests PRIVATE framepixels_tests.cpp ${PROJECT_SOURCE_DIR}/app/src/framepixels.cpp)
target_sources(animelogon_tests PRIVATE app_picture_tests.cpp ${PROJECT_SOURCE_DIR}/app/src/parts.cpp ${PROJECT_SOURCE_DIR}/app/src/pictures.cpp
                                        ${PROJECT_SOURCE_DIR}/app/src/livepanels.cpp)
target_link_libraries(animelogon_tests PRIVATE animelogon_render animelogon_scene_host)
# The lock-screen preview's components that take input, on the logon screen's own component layer
# and press router.
target_sources(animelogon_tests PRIVATE lock_session_tests.cpp ${PROJECT_SOURCE_DIR}/app/src/locksession.cpp
                                        ${PROJECT_SOURCE_DIR}/overlay/src/componentlayer.cpp)
# The logon screen's component layer under its budget: when its instances' spectra are known.
target_sources(animelogon_tests PRIVATE componentlayer_tests.cpp)
# How much of the logon screen's frame loop its components may take, and which are hidden when they
# cannot keep up (overlay/src/workbudget.h, header-only).
target_sources(animelogon_tests PRIVATE workbudget_tests.cpp)
# A theme's preview: the cover the Steam Workshop takes, and the clip with the wallpaper's video and
# sound, drawn by the same renderer and encoded on the processor.
target_sources(animelogon_tests PRIVATE themepreview_tests.cpp ${PROJECT_SOURCE_DIR}/app/src/themepreview.cpp)

# Finding an app's files and Workshop downloads in Steam's libraries (workshop.cpp uses it too).
target_sources(animelogon_tests PRIVATE steam_library_tests.cpp ${PROJECT_SOURCE_DIR}/app/src/steam_library.cpp)

# The Steam helper (steam/) run as a child process against a stand-in for Steam's library: a DLL
# named steam_api64.dll that exports the entry points the helper looks up and answers from a JSON
# fixture (steam/PROTOCOL.md). Built only where the helper is (x64), into a folder of its own, so
# that it is never mistaken for Valve's library or copied beside the programs in bin/.
if(TARGET animelogon_steam)
    add_library(fake_steam_api SHARED fake_steam/fake_steam_api.cpp ${PROJECT_SOURCE_DIR}/app/src/json.cpp)
    set_target_properties(fake_steam_api PROPERTIES OUTPUT_NAME steam_api64
                          RUNTIME_OUTPUT_DIRECTORY ${PROJECT_BINARY_DIR}/fake-steam)
    target_include_directories(fake_steam_api PRIVATE ${PROJECT_SOURCE_DIR}/steam/src ${PROJECT_SOURCE_DIR}/app/src)
    target_link_libraries(fake_steam_api PRIVATE animelogon_common)
    target_sources(animelogon_tests PRIVATE steam_tests.cpp)
    add_dependencies(animelogon_tests animelogon_steam fake_steam_api)
    target_compile_definitions(animelogon_tests PRIVATE
        "ANIMELOGON_STEAM_HELPER=\"$<TARGET_FILE:animelogon_steam>\""
        "ANIMELOGON_FAKE_STEAM_DLL=\"$<TARGET_FILE:fake_steam_api>\"")
endif()

# The library's Steam Workshop items (workshop.ini, an item's folder, its state, what an update may
# take away with the theme it replaces) and the settings app's cutting of the Steam helper's output
# into lines. steam/src for the app id the client starts the helper with and the Workshop's age ratings.
target_sources(animelogon_tests PRIVATE steam_workshop_tests.cpp ${PROJECT_SOURCE_DIR}/app/src/steam_workshop.cpp
                                        ${PROJECT_SOURCE_DIR}/app/src/steam_client.cpp
                                        ${PROJECT_SOURCE_DIR}/app/src/workshop_item.cpp
                                        workshop_publish_tests.cpp ${PROJECT_SOURCE_DIR}/app/src/workshop_publish.cpp)
target_compile_definitions(animelogon_tests PRIVATE "ANIMELOGON_STEAM_TAGS=\"${PROJECT_SOURCE_DIR}/steam/tags.json\"")
target_include_directories(animelogon_tests PRIVATE ${PROJECT_SOURCE_DIR}/steam/src)
# The settings app's client of the Steam helper, run against the helper and the stand-in library.
if(TARGET animelogon_steam)
    target_sources(animelogon_tests PRIVATE steam_client_tests.cpp)
endif()

# The audio spectrum: its bands read out of sound the test makes, the format's <spectrum>, and
# drawing it with the logon screen's renderer; and the logon screen listening to the output device,
# where the machine has one.
target_sources(animelogon_tests PRIVATE spectrum_tests.cpp)

# The built-in components written in format 2 drawn against the format 1 ones 1.0 had, with what 1.0
# kept for a placement moved to their keys now.
target_sources(animelogon_tests PRIVATE builtins_tests.cpp)
# The built-in components that show what the person writes on the Component data page: what their
# markup says, and their scripts run in this process.
target_sources(animelogon_tests PRIVATE builtin_feed_tests.cpp)
# The parser program's checks, packing, templates and schema, and the protocol alc speaks with it;
# and alc's own reading of an author's folders.
target_sources(animelogon_tests PRIVATE parser_tests.cpp alccli_tests.cpp)
# The language server (parser lsp): what it reads of the skill's reference, of a component being typed, and its answers.
target_sources(animelogon_tests PRIVATE lsp_tests.cpp)
target_compile_definitions(animelogon_tests PRIVATE "ANIMELOGON_REFERENCE_DIR=L\"${PROJECT_SOURCE_DIR}/skills/animelogon-components/reference\"")
# What the parser warns of in a component that reads and then shows nothing.
target_sources(animelogon_tests PRIVATE slips_tests.cpp)
# The manifest.json packing writes into an .alcomp, which an import checks.
target_sources(animelogon_tests PRIVATE manifest_tests.cpp)
# The place list as it is committed (res/places), searched and asked for the place nearest a point, and
# the values of <place> settings and Feed modules that come from it; and the settings app's answers to
# its page's place search.
target_sources(animelogon_tests PRIVATE places_tests.cpp ${PROJECT_SOURCE_DIR}/app/src/placesearch.cpp)
target_compile_definitions(animelogon_tests PRIVATE "ANIMELOGON_PLACES_FILE=L\"${PROJECT_SOURCE_DIR}/res/places/places.bin\"")
target_link_libraries(animelogon_tests PRIVATE animelogon_checker alc_project)

# What the installer registers so that .altheme files open in AnimeLogon, against a registry in
# memory, and the settings app's reading of its command line.
target_sources(animelogon_tests PRIVATE assoc_tests.cpp ${PROJECT_SOURCE_DIR}/installer/src/assoc.cpp
                                        ${PROJECT_SOURCE_DIR}/app/src/arguments.cpp
                                        ${PROJECT_SOURCE_DIR}/app/src/unelevated.cpp)
# Which scene still the overlay draws with a theme's values next.
target_sources(animelogon_tests PRIVATE ${PROJECT_SOURCE_DIR}/overlay/src/scenestills.cpp)
# The stills of scenes that follow the time of day, drawn over as the scenes come to look otherwise.
target_sources(animelogon_tests PRIVATE momentstills_tests.cpp ${PROJECT_SOURCE_DIR}/overlay/src/momentstills.cpp
                                        ${PROJECT_SOURCE_DIR}/overlay/src/scenes.cpp
                                        ${PROJECT_SOURCE_DIR}/overlay/src/bake.cpp)
# A theme's focal point: the rule every picture of a wallpaper is placed by, the logon screen's
# mapping, the settings app's pictures and the theme page's edit.
target_sources(animelogon_tests PRIVATE focus_tests.cpp)
target_include_directories(animelogon_tests PRIVATE ${PROJECT_SOURCE_DIR}/overlay/src ${PROJECT_SOURCE_DIR}/app/src)
# The colours a new theme's components start with, chosen from its wallpaper, and those that follow
# when a theme's wallpaper is changed.
target_sources(animelogon_tests PRIVATE autocolor_tests.cpp)
# The signed-in person's notifications, calendar and focus on their way to the lock screen.
target_sources(animelogon_tests PRIVATE sessiondata_tests.cpp)
# The signed-in person's default output on its way to the lock screen's sound.
target_sources(animelogon_tests PRIVATE liveoutput_tests.cpp)
# Push channels: the declarations, the JSON pushed and printed, the pipe's messages, the limits, the
# events waiting for listeners, and animelogon.exe push and listen against the service over a pipe.
target_sources(animelogon_tests PRIVATE channels_tests.cpp ${PROJECT_SOURCE_DIR}/app/src/callcli.cpp
                                        ${PROJECT_SOURCE_DIR}/overlay/src/namespaces.cpp)
# A component's <picture> setting: its value, the library's pictures and their reader, the elevated
# helper's --commit-file picture, pictures in theme packages, and the picture drawn.
target_sources(animelogon_tests PRIVATE picture_setting_tests.cpp)
# The settings app's side of it: how many pictures a theme may show, the page's small copy of one, an
# export with or without them as the person answered, and a theme's preview shared without them.
target_sources(animelogon_tests PRIVATE photo_settings_tests.cpp)
# Pictures from data as CSS background images: url({Media.cover}) and the rest, drawn as an <img>'s,
# and refused where a component may not read them or writes one out.
target_sources(animelogon_tests PRIVATE css_picture_tests.cpp)
# The ready-made groups of a format 2 component: text styles, a backdrop, text effects, and extend.
target_sources(animelogon_tests PRIVATE alcgroups_tests.cpp)
# A scene drawn while it is being made: its updates' ring, the renderer on WARP, and both in the sandbox.
target_sources(animelogon_tests PRIVATE scenelive_tests.cpp)
# The effect browser's moving thumbnails, drawn by the sandboxed renderer.
target_sources(animelogon_tests PRIVATE effectthumbs_tests.cpp ${PROJECT_SOURCE_DIR}/app/src/effectthumbs.cpp)
# The settings app's scene preview, in the sandbox, while its values change.
target_sources(animelogon_tests PRIVATE scenepreview_tests.cpp)
target_link_libraries(animelogon_tests PRIVATE animelogon_scene_preview)
# Layers cut out of a theme's wallpaper: the format, the order the person gives them, their shapes in the
# library and in packages, and a stack of layers and components drawn by the logon screen's presenter, the
# settings app's pictures and a theme's cover alike.
target_sources(animelogon_tests PRIVATE layers_tests.cpp ${PROJECT_SOURCE_DIR}/overlay/src/presenter.cpp)
# An HDR display's composition: its values in scRGB at the display's SDR white and back, and HDR sources brought
# within what either kind of display shows (overlay/src/displaylight.h).
target_sources(animelogon_tests PRIVATE displaylight_tests.cpp)
# HDR video wallpapers end to end short of a display: their formats, a clip laid out as hdr.mp4, the elevated
# helper taking one, and their frames drawn by the presenter for either kind of display.
target_sources(animelogon_tests PRIVATE hdr_tests.cpp ${PROJECT_SOURCE_DIR}/config/src/hdrstage.cpp)
# HDR videos brought in by the settings app: their frames seen on an SDR display, staging one, the elevated helper
# adding what this machine made to an entry installed without it, and the theme package round trip.
target_sources(animelogon_tests PRIVATE hdrimport_tests.cpp)
# Highlights in scenes: the `hdr` attribute and format 4, a scene with them drawn in half floats while every other stays
# in eight bits, and their light brought within an SDR output, onto each display and into a still.
target_sources(animelogon_tests PRIVATE scenelight_tests.cpp)
# HDR stills: image.dds, telling HDR pictures from SDR ones, the package form, and the elevated side's checks.
target_sources(animelogon_tests PRIVATE hdrstill_tests.cpp)
target_link_libraries(animelogon_tests PRIVATE dcomp dwmapi dxguid)
# A graphics device that stops working says why (common gpulost.h), the presenter's on a Direct3D 12 device
# removed on purpose; and a machine that stopped is not counted against a scene (overlay/src/stallclock.h).
target_sources(animelogon_tests PRIVATE gpulost_tests.cpp)
target_link_libraries(animelogon_tests PRIVATE d3d12)
# A layer bent by bones: its mesh, weights, pose and sway, and the file that keeps them.
target_sources(animelogon_tests PRIVATE rig_tests.cpp)
# The same in scenes: the format, the rigs checked, and bent layers drawn.
target_sources(animelogon_tests PRIVATE scenerig_tests.cpp)
# What scene.exe holds while it draws imported scenes for long on this machine, when told which.
target_sources(animelogon_tests PRIVATE scenememory_tests.cpp)
# Layers attached to a bone or the mesh of another: read, placed, drawn, and kept by the edits of a project's scene.
target_sources(animelogon_tests PRIVATE sceneattach_tests.cpp)
# Scene format 3's timeline: the main timeline, clips, keys by an input, automatic eases and additive keys, read,
# worked out and drawn; and format 2 scenes drawn alike written back as format 3.
target_sources(animelogon_tests PRIVATE scenetimeline_tests.cpp)
# What a frame of a scene depends on, each by itself: the frame follows it, and is drawn again for nothing else.
target_sources(animelogon_tests PRIVATE scenekey_tests.cpp)
# The keyframe edits of a project's scene: each by itself, undone to the byte, any of them in any order against the scene
# written and read back, and a theme built of keys moving as the project's scene does.
target_sources(animelogon_tests PRIVATE scenekeys_tests.cpp)
# Additive tracks: called, muted, weighed and dragged; and a sway and waves made into keys.
target_sources(animelogon_tests PRIVATE sceneadditive_tests.cpp)
# Values that follow an input along a curve: what they come to, and what is left of one whose setting goes.
target_sources(animelogon_tests PRIVATE sceneresponse_tests.cpp)
# Bone physics: strands against what is known of pendulums, and the tracks made of them, which follow what they are of.
target_sources(animelogon_tests PRIVATE scenephysics_tests.cpp)
target_compile_definitions(animelogon_tests PRIVATE "ANIMELOGON_SCENE_EXAMPLES=L\"${PROJECT_SOURCE_DIR}/skills/animelogon-scenes/examples\"")
# The bones of a project's layer as they are drawn, changed, undone and built, and their painted weights.
target_sources(animelogon_tests PRIVATE rigedit_tests.cpp)
# An area of a picture painted, picked, changed and cut out.
target_sources(animelogon_tests PRIVATE paint_tests.cpp)
