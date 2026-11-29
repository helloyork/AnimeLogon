# Code shared by every program: paths, logs, settings, themes and their stores, and machine state.
add_library(animelogon_common STATIC
    src/alc.cpp
    src/alcrender.cpp
    src/audiocapture.cpp
    src/background.cpp
    src/bitmap.cpp
    src/blur.cpp
    src/clock.cpp
    src/components.cpp
    src/data.cpp
    src/draw.cpp
    src/expr.cpp
    src/files.cpp
    src/greeting.cpp
    src/music.cpp
    src/i18n.cpp
    src/image.cpp
    src/instance.cpp
    src/library.cpp
    src/live.cpp
    src/livepicture.cpp
    src/capabilities.cpp
    src/lockrestore.cpp
    src/log.cpp
    src/machine.cpp
    src/monitors.cpp
    src/others.cpp
    src/package.cpp
    src/paths.cpp
    src/plugin.cpp
    src/resolve.cpp
    src/rotation.cpp
    src/scenegraph.cpp
    src/texture.cpp
    src/secure.cpp
    src/settings.cpp
    src/sha256.cpp
    src/shown.cpp
    src/signin.cpp
    src/skin.cpp
    src/spectrum.cpp
    src/text.cpp
    src/theme.cpp
    src/wallpaper.cpp
    src/xml.cpp)
target_include_directories(animelogon_common PUBLIC include ${PROJECT_BINARY_DIR}/include)
target_link_libraries(animelogon_common PUBLIC advapi32 bcrypt ole32 oleaut32 shell32 taskschd user32 windowscodecs)
