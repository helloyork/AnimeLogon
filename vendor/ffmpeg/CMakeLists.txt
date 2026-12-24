# FFmpeg's libraries for video.exe, which decodes HDR video wallpapers (AV1 and VP9) on the graphics
# card: built from FFmpeg's source by build.ps1 and kept here for both architectures (README.md), so
# that a build needs nothing from outside the repository. What links against them gets their headers
# and import libraries; animelogon_ffmpeg_runtime(<target> <folder>) delay-loads the DLLs and copies
# them, with the LGPL's text, beside the target.
string(TOLOWER "${CMAKE_CXX_COMPILER_ARCHITECTURE_ID}" ffmpeg_arch)
if(NOT ffmpeg_arch MATCHES "^(x64|arm64)$")
    message(FATAL_ERROR "No FFmpeg libraries for architecture '${CMAKE_CXX_COMPILER_ARCHITECTURE_ID}'.")
endif()

set(ANIMELOGON_FFMPEG_DIR ${CMAKE_CURRENT_SOURCE_DIR} CACHE INTERNAL "")
set(ANIMELOGON_FFMPEG_ARCH ${ffmpeg_arch} CACHE INTERNAL "")

add_library(ffmpeg_libraries INTERFACE)
target_include_directories(ffmpeg_libraries SYSTEM INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/include)
foreach(name avcodec avformat avutil)
    target_link_libraries(ffmpeg_libraries INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/${ffmpeg_arch}/lib/${name}.lib)
endforeach()
add_library(ffmpeg::libraries ALIAS ffmpeg_libraries)

# The DLLs, as the installer will carry them: <name>-<major>.dll.
file(GLOB ffmpeg_dlls CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/${ffmpeg_arch}/bin/*.dll)
set(ANIMELOGON_FFMPEG_DLLS ${ffmpeg_dlls} CACHE INTERNAL "")

# `target` loads FFmpeg's DLLs when it asks for them (from its own folder, see video/src/main.cpp)
# and finds them, and the LGPL 2.1 they come under, beside it: in `folder`, its RUNTIME_OUTPUT_DIRECTORY.
# They are copied only when they are missing there or older than the ones here, not after every build:
# a release signs the copies and then builds install.exe, which must find them as they were signed.
function(animelogon_ffmpeg_runtime target folder)
    set(copies)
    foreach(file ${ANIMELOGON_FFMPEG_DLLS} ${ANIMELOGON_FFMPEG_DIR}/COPYING.LGPLv2.1)
        get_filename_component(name ${file} NAME)
        if(name MATCHES "\\.dll$")
            target_link_options(${target} PRIVATE /DELAYLOAD:${name})
        endif()
        add_custom_command(OUTPUT ${folder}/${name}
            COMMAND ${CMAKE_COMMAND} -E copy ${file} ${folder}/${name}
            COMMAND ${CMAKE_COMMAND} -E touch ${folder}/${name}
            DEPENDS ${file}
            COMMENT "Copying ${name} beside ${target}"
            VERBATIM)
        list(APPEND copies ${folder}/${name})
    endforeach()
    target_link_libraries(${target} PRIVATE delayimp)
    add_custom_target(${target}_libraries DEPENDS ${copies})
    add_dependencies(${target} ${target}_libraries)
endfunction()
