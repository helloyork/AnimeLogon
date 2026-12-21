add_library(animelogon_scene_host STATIC src/host.cpp src/live.cpp src/liveupdates.cpp src/pluginhost.cpp src/pluginpreview.cpp)
# Lottie animations drawn by ThorVG: scene layers, and a component's Lottie images drawn into frames
# (in scene.exe for the settings app's import; in authors' tools directly).
add_library(animelogon_lottie STATIC src/lottie.cpp src/lottiebake.cpp)
target_include_directories(animelogon_lottie PUBLIC include PRIVATE src
    ${PROJECT_SOURCE_DIR}/vendor/thorvg/src/common
    ${PROJECT_SOURCE_DIR}/vendor/thorvg/src/renderer
    ${PROJECT_BINARY_DIR}/vendor/thorvg/config)
target_link_libraries(animelogon_lottie PUBLIC animelogon_common thorvg)
target_include_directories(animelogon_scene_host PUBLIC include PRIVATE src)
target_link_libraries(animelogon_scene_host PUBLIC animelogon_common d3d11 dxgi dxguid userenv)
add_library(animelogon_scene_preview STATIC src/preview.cpp ${PROJECT_SOURCE_DIR}/overlay/src/player.cpp ${PROJECT_SOURCE_DIR}/overlay/src/hdrvideo.cpp)
target_include_directories(animelogon_scene_preview PUBLIC include PRIVATE ${PROJECT_SOURCE_DIR}/overlay/src)
target_link_libraries(animelogon_scene_preview PUBLIC animelogon_scene_host animelogon_video_host mf mfplat mfreadwrite mfuuid)
include(${PROJECT_SOURCE_DIR}/cmake/CompileShader.cmake)
animelogon_compile_shader(animelogon_scene_preview ${PROJECT_SOURCE_DIR}/overlay/shaders/video.hlsl VS vs_5_0 g_preview_vs preview_video_vs.h ${PROJECT_SOURCE_DIR}/overlay/shaders/hdr.hlsli)
animelogon_compile_shader(animelogon_scene_preview ${PROJECT_SOURCE_DIR}/overlay/shaders/video.hlsl PS ps_5_0 g_preview_ps preview_video_ps.h ${PROJECT_SOURCE_DIR}/overlay/shaders/hdr.hlsli)
animelogon_add_executable(scene SOURCES src/main.cpp src/childside.cpp src/liveupdates.cpp src/renderer.cpp src/contract.cpp src/effects.cpp src/particles.cpp src/import.cpp src/texencode.cpp
    DESCRIPTION "AnimeLogon Scene Renderer"
    LIBS d3d11 dxgi dxguid d3dcompiler winmm animelogon_lottie thorvg directxtex windowscodecs ole32)
include(shaders/shaders.cmake)
animelogon_scene_shaders(scene)
configure_file(src/licenses.rc.in ${CMAKE_CURRENT_BINARY_DIR}/licenses.rc @ONLY)
target_sources(scene PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/licenses.rc)
target_include_directories(scene PRIVATE include src
    ${PROJECT_SOURCE_DIR}/vendor/thorvg/src/common
    ${PROJECT_SOURCE_DIR}/vendor/thorvg/src/renderer
    ${PROJECT_BINARY_DIR}/vendor/thorvg/config)
