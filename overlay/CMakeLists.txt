# Console programs, started with CREATE_NO_WINDOW on the Winlogon desktop.
include(${PROJECT_SOURCE_DIR}/cmake/CompileShader.cmake)

animelogon_add_executable(overlay
    SOURCES
        src/overlay.cpp
        src/overlaystate.cpp
        src/overlaywatchdog.cpp
        src/overlayinput.cpp
        src/overlayrotation.cpp
        src/overlaymusic.cpp
        src/overlayparked.cpp
        src/overlaylive.cpp
        src/overlaylivewallpapers.cpp
        src/overlaylivecomponents.cpp
        src/overlayliveturn.cpp
        src/overlayliveframe.cpp
        src/presenter.cpp
        src/player.cpp
        src/hdrvideo.cpp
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
        src/momentstills.cpp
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
        src/screenoff.cpp
    DESCRIPTION "AnimeLogon Lock Screen"
    LIBS animelogon_render animelogon_scene_host animelogon_web_host animelogon_video_host animelogon_backend_link animelogon_frontend_link d3d11 dxgi dcomp dwmapi d2d1 dwrite dxguid mf mfplat mfreadwrite mfuuid windowscodecs xaudio2 mmdevapi
         wtsapi32 shcore runtimeobject pdh iphlpapi ws2_32)

include(${CMAKE_CURRENT_SOURCE_DIR}/shaders/shaders.cmake)
animelogon_overlay_shaders(overlay)
# HDR video wallpapers are decoded by video.exe, in video\ beside the overlay.
add_dependencies(overlay video)
# For testing on displays without HDR, such as a virtual machine's: every display is drawn through the HDR
# composition at an SDR white of 80 nits (src/displaylight.h). Never set for a release.
option(ANIMELOGON_TEST_HDR "Build an overlay that takes every display for HDR (testing only)" OFF)
if(ANIMELOGON_TEST_HDR)
    target_compile_definitions(overlay PRIVATE ANIMELOGON_TEST_HDR)
endif()

animelogon_add_executable(launcher
    SOURCES src/launcher.cpp src/livedata.cpp src/winlogonwatch.cpp src/componentdata.cpp src/backendservice.cpp
            src/namespaces.cpp src/clocktext.cpp src/endingwatch.cpp
    DESCRIPTION "AnimeLogon Service"
    LIBS wtsapi32 userenv advapi32 animelogon_backend_link)
# The overlay it starts as the system account, once it is signed (launcher.cpp).
animelogon_digest(launcher overlay kOverlayDigest)
