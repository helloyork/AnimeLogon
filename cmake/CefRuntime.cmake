# The CEF runtime web.exe runs on: libcef.dll and the files Chromium loads beside it.
#
# It is not in the repository (vendor/cef/README.md). With ANIMELOGON_WEB_RUNTIME on, configuring
# takes the CEF minimal distribution for the build's architecture -- from ANIMELOGON_CEF_DOWNLOADS
# when it is already there, otherwise downloaded from CEF's build server -- checks its SHA-256,
# and unpacks the runtime files into the build directory once, and CEF's licence and Chromium's
# credits beside them. animelogon_web_runtime(<target>) then copies the runtime beside the target
# after every build, and install.exe carries it with the notices (installer/CMakeLists.txt).
# Without it web.exe still builds; the tests that start it say they were skipped, and install.exe
# installs no runtime.
option(ANIMELOGON_WEB_RUNTIME "Fetch the CEF runtime web wallpapers run on" OFF)
set(ANIMELOGON_CEF_DOWNLOADS "${PROJECT_BINARY_DIR}/cef-downloads" CACHE PATH
    "Where CEF distributions are downloaded to, or already are")

set(ANIMELOGON_CEF_VERSION "150.0.25+g326fdac+chromium-150.0.7871.290")
# SHA-256 of each architecture's minimal distribution. Empty: not pinned, so not fetched.
set(cef_sha256_x64 "a07d1cc919bf21c7ac7567592c3efc219cc7da30a69ad1903fc1cfed687b0d20")
set(cef_sha256_arm64 "913560760a2e4de6d853325e415d55cdb40d77d0354bf13c78d4f631bcb68480")
set(cef_platform_x64 windows64)
set(cef_platform_arm64 windowsarm64)

# The files web.exe needs, as they lie in the distribution. Of Chromium's languages only the two
# AnimeLogon speaks are kept.
set(ANIMELOGON_CEF_RUNTIME_FILES
    Release/libcef.dll Release/chrome_elf.dll Release/v8_context_snapshot.bin
    Release/libEGL.dll Release/libGLESv2.dll Release/d3dcompiler_47.dll
    Release/dxcompiler.dll Release/dxil.dll
    Release/vk_swiftshader.dll Release/vk_swiftshader_icd.json Release/vulkan-1.dll
    Resources/chrome_100_percent.pak Resources/chrome_200_percent.pak Resources/resources.pak
    Resources/icudtl.dat Resources/locales/en-US.pak Resources/locales/zh-CN.pak)
# The same, named as they lie beside web.exe.
set(ANIMELOGON_CEF_RUNTIME_NAMES)
foreach(f ${ANIMELOGON_CEF_RUNTIME_FILES})
    string(REGEX REPLACE "^(Release|Resources)/" "" to ${f})
    list(APPEND ANIMELOGON_CEF_RUNTIME_NAMES ${to})
endforeach()
# The notices that go with it: CEF's licence and Chromium's third-party credits, which the
# installer puts among the other licences.
set(ANIMELOGON_CEF_NOTICES LICENSE.txt CREDITS.html)
# What an unpacked distribution holds: bump it when the files taken out of it change, so that
# a build directory unpacked before takes them out again.
set(cef_layout 2)

set(ANIMELOGON_CEF_RUNTIME_DIR "")
set(ANIMELOGON_CEF_NOTICES_DIR "")
if(ANIMELOGON_WEB_RUNTIME)
    string(TOLOWER "${CMAKE_CXX_COMPILER_ARCHITECTURE_ID}" arch)
    set(sha ${cef_sha256_${arch}})
    if(NOT sha)
        message(FATAL_ERROR "The CEF runtime for '${arch}' is not pinned in cmake/CefRuntime.cmake.")
    endif()
    set(name "cef_binary_${ANIMELOGON_CEF_VERSION}_${cef_platform_${arch}}_minimal")
    set(archive "${ANIMELOGON_CEF_DOWNLOADS}/${name}.tar.bz2")
    set(unpacked "${PROJECT_BINARY_DIR}/cef-runtime/${arch}")
    set(stamp "${unpacked}/.sha256")
    set(have "")
    if(EXISTS ${stamp})
        file(READ ${stamp} have)
    endif()
    if(NOT have STREQUAL "${sha} ${cef_layout}")
        if(EXISTS ${archive})
            file(SHA256 ${archive} found)
            if(NOT found STREQUAL sha)
                message(FATAL_ERROR "${archive} is not the pinned CEF distribution (SHA-256 ${found}).")
            endif()
        else()
            string(REPLACE "+" "%2B" url "https://cef-builds.spotifycdn.com/${name}.tar.bz2")
            message(STATUS "Downloading ${url}")
            file(DOWNLOAD ${url} ${archive} EXPECTED_HASH SHA256=${sha} SHOW_PROGRESS STATUS status)
            list(GET status 0 code)
            if(NOT code EQUAL 0)
                file(REMOVE ${archive})
                message(FATAL_ERROR "The CEF distribution could not be downloaded: ${status}")
            endif()
        endif()
        file(REMOVE_RECURSE ${unpacked})
        set(patterns)
        foreach(f ${ANIMELOGON_CEF_RUNTIME_FILES} ${ANIMELOGON_CEF_NOTICES})
            list(APPEND patterns "${name}/${f}")
        endforeach()
        file(ARCHIVE_EXTRACT INPUT ${archive} DESTINATION "${unpacked}/archive" PATTERNS ${patterns})
        foreach(f ${ANIMELOGON_CEF_RUNTIME_FILES})
            string(REGEX REPLACE "^(Release|Resources)/" "" to ${f})
            get_filename_component(dir "${unpacked}/files/${to}" DIRECTORY)
            file(MAKE_DIRECTORY ${dir})
            file(RENAME "${unpacked}/archive/${name}/${f}" "${unpacked}/files/${to}")
        endforeach()
        file(MAKE_DIRECTORY "${unpacked}/notices")
        foreach(f ${ANIMELOGON_CEF_NOTICES})
            file(RENAME "${unpacked}/archive/${name}/${f}" "${unpacked}/notices/${f}")
        endforeach()
        file(REMOVE_RECURSE "${unpacked}/archive")
        file(WRITE ${stamp} "${sha} ${cef_layout}")
    endif()
    set(ANIMELOGON_CEF_RUNTIME_DIR "${unpacked}/files")
    set(ANIMELOGON_CEF_NOTICES_DIR "${unpacked}/notices")
endif()

# Copies the runtime beside `target` after it is built. Nothing when the runtime was not fetched.
function(animelogon_web_runtime target)
    if(NOT ANIMELOGON_CEF_RUNTIME_DIR)
        return()
    endif()
    set(commands)
    foreach(f ${ANIMELOGON_CEF_RUNTIME_FILES})
        string(REGEX REPLACE "^(Release|Resources)/" "" to ${f})
        list(APPEND commands COMMAND ${CMAKE_COMMAND} -E copy_if_different
             "${ANIMELOGON_CEF_RUNTIME_DIR}/${to}" "$<TARGET_FILE_DIR:${target}>/${to}")
    endforeach()
    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:${target}>/locales"
        ${commands}
        COMMENT "Copying the CEF runtime beside ${target}")
endfunction()
