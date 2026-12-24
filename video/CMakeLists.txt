# HDR video wallpapers: video.exe, which decodes an AV1 or VP9 video of 10 bits with FFmpeg on the
# graphics card inside the sandbox, and the parent's side that starts it and takes its frames.
add_library(animelogon_video_host STATIC src/host.cpp src/preview.cpp)
target_include_directories(animelogon_video_host PUBLIC include)
target_link_libraries(animelogon_video_host PUBLIC animelogon_common d3d11 dxgi)

animelogon_add_executable(video SOURCES src/main.cpp
    DESCRIPTION "AnimeLogon Video Decoder"
    LIBS ffmpeg::libraries d3d11 dxgi dxguid)
target_include_directories(video PRIVATE include)
# In a folder of its own, with FFmpeg's libraries beside it: <AnimeLogon>\video\video.exe.
set(video_folder ${PROJECT_BINARY_DIR}/bin/$<CONFIG>/video)
set_target_properties(video PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${video_folder})
animelogon_ffmpeg_runtime(video ${video_folder})
