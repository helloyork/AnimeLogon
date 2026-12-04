# Web wallpapers: web.exe, which draws one with the Chromium Embedded Framework inside the sandbox,
# and the parent's side that the overlay and the settings app start it with.
add_library(animelogon_web_host STATIC src/host.cpp)
target_include_directories(animelogon_web_host PUBLIC include PRIVATE src)
target_link_libraries(animelogon_web_host PUBLIC animelogon_common d3d11 dxgi)

# shim.js as a C++ string (content.cpp). Written through a copy so that the build only redoes what
# includes it when the script changed.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/shim.js)
file(READ ${CMAKE_CURRENT_SOURCE_DIR}/src/shim.js web_shim)
file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/shim.inc.new "constexpr char kShim[] = R\"shim(${web_shim})shim\";\n")
configure_file(${CMAKE_CURRENT_BINARY_DIR}/shim.inc.new ${CMAKE_CURRENT_BINARY_DIR}/shim.inc COPYONLY)

animelogon_add_executable(web WIN32 SOURCES src/main.cpp src/content.cpp src/pipes.cpp
    DESCRIPTION "AnimeLogon Web Wallpaper Renderer"
    LIBS cef::wrapper d3d11 dxgi bcrypt delayimp)
target_include_directories(web PRIVATE src ${CMAKE_CURRENT_BINARY_DIR})
target_compile_features(web PRIVATE cxx_std_20)
# CEF's headers leave parameters unnamed-but-unused everywhere.
target_compile_options(web PRIVATE /wd4100)
# libcef.dll loads when web.exe asks for it, after its pipes are renamed (pipes.h); Chromium's main
# thread wants an 8 MiB stack.
target_link_options(web PRIVATE /DELAYLOAD:libcef.dll /STACK:0x800000)
# Installed in its own folder with the CEF runtime beside it: <AnimeLogon>\web\web.exe.
set_target_properties(web PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${PROJECT_BINARY_DIR}/bin/$<CONFIG>/web)
animelogon_web_runtime(web)
