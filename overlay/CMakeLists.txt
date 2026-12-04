# Console programs, started with CREATE_NO_WINDOW on the Winlogon desktop.
include(${PROJECT_SOURCE_DIR}/cmake/CompileShader.cmake)

animelogon_add_executable(overlay
    SOURCES
        src/overlay.cpp
        src/presenter.cpp
        src/player.cpp
        src/audio.cpp
        src/screen.cpp
        src/keyhook.cpp
        src/plan.cpp
        src/picture.cpp
        src/bake.cpp
        src/componentlayer.cpp
        src/clocktext.cpp
        src/lockgpu.cpp
        src/datafeed.cpp
        src/scenes.cpp
        src/wallhealth.cpp
        src/webwalls.cpp
        src/webstills.cpp
        src/plugins.cpp
        src/scenestills.cpp
        src/pluginstills.cpp
        src/staticcover.cpp
        src/stills.cpp
        src/otherdisplays.cpp
        src/gpublur.cpp
        src/systemcontrol.cpp
        src/mediacontrol.cpp
        src/machinefeed.cpp
        src/readings.cpp
        src/storefeed.cpp
        src/servicecalls.cpp
    DESCRIPTION "AnimeLogon Lock Screen"
    LIBS animelogon_render animelogon_scene_host animelogon_web_host animelogon_backend_link animelogon_frontend_link d3d11 dxgi dcomp dwmapi d2d1 dwrite dxguid mf mfplat mfreadwrite mfuuid windowscodecs xaudio2 mmdevapi
         wtsapi32 shcore runtimeobject pdh iphlpapi ws2_32)

animelogon_compile_shader(overlay ${CMAKE_CURRENT_SOURCE_DIR}/shaders/video.hlsl
    VS vs_5_0 g_vs video_vs.h)
animelogon_compile_shader(overlay ${CMAKE_CURRENT_SOURCE_DIR}/shaders/video.hlsl
    PS ps_5_0 g_ps video_ps.h)
# The wallpaper blur's passes (src/gpublur.h).
animelogon_compile_shader(overlay ${CMAKE_CURRENT_SOURCE_DIR}/shaders/blur.hlsl VS vs_5_0 g_blur_vs blur_vs.h)
animelogon_compile_shader(overlay ${CMAKE_CURRENT_SOURCE_DIR}/shaders/blur.hlsl Box ps_5_0 g_blur_box blur_box.h)
animelogon_compile_shader(overlay ${CMAKE_CURRENT_SOURCE_DIR}/shaders/blur.hlsl Gauss ps_5_0 g_blur_gauss blur_gauss.h)
animelogon_compile_shader(overlay ${CMAKE_CURRENT_SOURCE_DIR}/shaders/blur.hlsl Up ps_5_0 g_blur_up blur_up.h)

animelogon_add_executable(launcher
    SOURCES src/launcher.cpp src/livedata.cpp src/winlogonwatch.cpp src/componentdata.cpp src/backendservice.cpp
            src/namespaces.cpp src/clocktext.cpp
    DESCRIPTION "AnimeLogon Service"
    LIBS wtsapi32 userenv advapi32 animelogon_backend_link)
