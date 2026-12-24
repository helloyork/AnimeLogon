# "install" is a reserved CMake target name, hence OUTPUT_NAME. Media Foundation is loaded
# at run time (engine.cpp), so that Windows N gets a message instead of a loader error.
set(installer_ui src/ui.cpp src/wizards.cpp src/engine.cpp src/drives.cpp src/payload.cpp src/restart.cpp src/assoc.cpp src/webview2.cpp)
set(installer_libs mfuuid ole32 oleaut32 shell32 comctl32 d2d1 dwrite dwmapi wbemuuid winhttp wintrust crypt32)

# --- What install.exe installs ------------------------------------------------------------------
# Every installed file is named here and nowhere else. The list makes both the resources install.exe
# carries, of type PAYLOAD (payload.rc), and the table the installer and the uninstaller go by
# (payload_files.inc, read by src/payload.cpp): which resource is which file, where it goes and
# which processor it is for. A release is then one download.
#
# The programs: these targets' files, under their own names, for this build's architecture and,
# when ANIMELOGON_ARM64_PAYLOAD_DIR names an ARM64 build's bin directory, the same names from there.
# parser is what alc, the component developer's command line, hands its work to (parser/).
set(payload_programs overlay launcher app scene backend fetcher frontend parser webview2::loader uninstaller)
# The documents and the data beside the programs, the same for every architecture: the name in the
# install directory, then the source. places.bin is the place list (common/include/animelogon/places.h).
set(payload_documents
    "LICENSE.txt"                    "${PROJECT_SOURCE_DIR}/LICENSE"
    "places.bin"                     "${PROJECT_SOURCE_DIR}/res/places/places.bin"
    "licenses/GeoNames.txt"          "${PROJECT_SOURCE_DIR}/res/places/NOTICE.txt"
    "licenses/Examples.txt"          "${PROJECT_SOURCE_DIR}/res/examples/NOTICE.txt"
    "licenses/WebView2.txt"          "${PROJECT_SOURCE_DIR}/vendor/webview2/LICENSE"
    "licenses/WebView2-NOTICE.txt"   "${PROJECT_SOURCE_DIR}/vendor/webview2/NOTICE"
    "licenses/ThorVG.txt"            "${PROJECT_SOURCE_DIR}/vendor/thorvg/LICENSE"
    "licenses/RapidJSON.txt"         "${PROJECT_SOURCE_DIR}/vendor/thorvg/src/modules/lottie/rapidjson/LICENSE"
    "licenses/DirectXTex.txt"        "${PROJECT_SOURCE_DIR}/vendor/directxtex/LICENSE"
    "licenses/Lua.txt"               "${PROJECT_SOURCE_DIR}/vendor/lua/LICENSE"
    "licenses/Yoga.txt"              "${PROJECT_SOURCE_DIR}/vendor/yoga/LICENSE"
    "licenses/liquid-glass.txt"      "${PROJECT_SOURCE_DIR}/render/shaders/liquid-glass.LICENSE.txt"
    "licenses/PublicSuffixList.txt"  "${PROJECT_SOURCE_DIR}/vendor/psl/LICENSE"
    # FFmpeg's libraries beside video.exe come under the LGPL 2.1 (vendor/ffmpeg/README.md).
    "licenses/FFmpeg.txt"            "${PROJECT_SOURCE_DIR}/vendor/ffmpeg/COPYING.LGPLv2.1"
    # The npm packages bundled into the settings app's page (app/web/build.mjs writes it).
    "licenses/npm.txt"               "${ANIMELOGON_NPM_NOTICES}")
# The examples the Editor offers (app/CMakeLists.txt has the list).
foreach(file IN LISTS ANIMELOGON_EXAMPLE_FILES)
    list(APPEND payload_documents "examples/${file}" "${PROJECT_SOURCE_DIR}/res/examples/${file}")
endforeach()
# The wallpapers, the same for every architecture: a name, then the source. Not placed in the
# install directory: install.exe writes the bundled wallpaper's video (kBundledWallpaper in
# common/include/animelogon/wallpaper.h) into the wallpaper store.
set(payload_wallpapers
    "soft-hills.mp4"                 "${PROJECT_SOURCE_DIR}/res/wallpapers/soft-hills.mp4")

# IMAGE_FILE_MACHINE_* of this build's programs and of the other build's.
if(CMAKE_CXX_COMPILER_ARCHITECTURE_ID STREQUAL "x64")
    set(payload_machine 0x8664)
elseif(CMAKE_CXX_COMPILER_ARCHITECTURE_ID STREQUAL "ARM64")
    set(payload_machine 0xAA64)
else()
    message(FATAL_ERROR "No installer for architecture '${CMAKE_CXX_COMPILER_ARCHITECTURE_ID}'.")
endif()
set(payload_arm64_dir "")
if(ANIMELOGON_ARM64_PAYLOAD_DIR)
    if(NOT payload_machine STREQUAL "0x8664")
        message(FATAL_ERROR "ANIMELOGON_ARM64_PAYLOAD_DIR is for x64 builds: an ARM64 install.exe carries its own programs.")
    endif()
    file(TO_CMAKE_PATH "${ANIMELOGON_ARM64_PAYLOAD_DIR}" payload_arm64_dir)
    message(STATUS "install.exe carries the ARM64 programs in ${payload_arm64_dir} as well")
endif()

# --- Packing -----------------------------------------------------------------------------------
# install.exe carries its files packed: compressed with LZMS by payload_packer, a program of this
# build run while building, and unpacked as they are installed (payload.cpp). Only the bundled
# wallpaper's video goes in as it is, being compressed already. An ARM64 build made on an x64
# machine cannot run its own packer: its install.exe carries its files as they are, and no web
# wallpaper runtime (below), which would make it some 450 MB. The x64 build that a release is
# packs the ARM64 files as well.
string(TOUPPER "${CMAKE_HOST_SYSTEM_PROCESSOR}" payload_host)
set(payload_can_pack ON)
if(payload_machine STREQUAL "0xAA64" AND NOT payload_host STREQUAL "ARM64")
    set(payload_can_pack OFF)
endif()
if(payload_can_pack)
    add_executable(payload_packer src/packer.cpp)
endif()

# --- The web wallpaper runtime ------------------------------------------------------------------
# web.exe and the CEF runtime beside it, installed into web\ (web/CMakeLists.txt): about 355 MB for
# each architecture, some 135 MB packed. And the notices that go with it among the licences.
# Carried when this build fetched the runtime (cmake/CefRuntime.cmake) and can pack it.
set(payload_web_machines "")
if(ANIMELOGON_CEF_RUNTIME_DIR AND NOT payload_can_pack)
    message(STATUS "install.exe carries no web wallpaper runtime: this machine cannot run an ARM64 packer")
elseif(ANIMELOGON_CEF_RUNTIME_DIR)
    set(payload_web_machines ${payload_machine})
    if(payload_arm64_dir)
        # Both or neither: a release must not install web wallpapers on one kind of PC only.
        if(NOT EXISTS "${payload_arm64_dir}/web/web.exe" OR NOT EXISTS "${payload_arm64_dir}/web/libcef.dll")
            message(FATAL_ERROR "${payload_arm64_dir}/web holds no web wallpaper runtime: build ARM64 with -DANIMELOGON_WEB_RUNTIME=ON as well.")
        endif()
        list(APPEND payload_web_machines 0xAA64)
    endif()
    list(APPEND payload_documents
        "licenses/CEF.txt"               "${ANIMELOGON_CEF_NOTICES_DIR}/LICENSE.txt"
        "licenses/CREDITS.html"          "${ANIMELOGON_CEF_NOTICES_DIR}/CREDITS.html")
endif()

set(payload_rc_text "// Generated by installer/CMakeLists.txt: what install.exe installs.\n")
set(payload_table "// Generated by installer/CMakeLists.txt: {resource id, installed name, kind, machine, packed}.\n")
set(payload_id 0)
set(payload_packed_outputs "")
set(payload_arm64_files "")
# One file install.exe carries: its name as installed, its kind, the machine it is for (0: any) and
# where the build finds it; `key` names its packed copy (a name without generator expressions).
function(payload_add name kind machine source key)
    math(EXPR id "${payload_id} + 1")
    string(REGEX REPLACE "[^A-Za-z0-9._-]" "_" key "${key}")
    set(packed false)
    if(payload_can_pack AND NOT kind STREQUAL "Wallpaper")
        set(to "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>/packed-${machine}-${key}.lzms")
        add_custom_command(OUTPUT "${to}"
            COMMAND payload_packer "${source}" "${to}"
            DEPENDS "${source}" payload_packer
            COMMENT "Packing ${key} (${machine})"
            VERBATIM)
        set(payload_packed_outputs ${payload_packed_outputs} "${to}" PARENT_SCOPE)
        set(source "${to}")
        set(packed true)
    endif()
    string(REPLACE "/" "\\\\" cxx_name "${name}")
    set(payload_id ${id} PARENT_SCOPE)
    set(payload_rc_text "${payload_rc_text}${id} PAYLOAD \"${source}\"\n" PARENT_SCOPE)
    set(payload_table "${payload_table}{${id}, L\"${cxx_name}\", Kind::${kind}, ${machine}, ${packed}},\n" PARENT_SCOPE)
endfunction()

# The programs of this build, then the ARM64 build's.
foreach(target IN LISTS payload_programs)
    payload_add("$<TARGET_FILE_NAME:${target}>" Program ${payload_machine} "$<TARGET_FILE:${target}>" ${target})
endforeach()
if(payload_arm64_dir)
    foreach(target IN LISTS payload_programs)
        set(arm64_file "${payload_arm64_dir}/$<TARGET_FILE_NAME:${target}>")
        list(APPEND payload_arm64_files "${arm64_file}")
        payload_add("$<TARGET_FILE_NAME:${target}>" Program 0xAA64 "${arm64_file}" ${target})
    endforeach()
endif()
# video.exe and FFmpeg's libraries beside it, in video\ (video/CMakeLists.txt), which decode HDR video
# wallpapers: programs like the rest, the same names for each machine. The libraries are taken from beside
# this build's video.exe, where they are copied, so that what a release signs there is what is carried.
set(payload_video_names "")
foreach(dll IN LISTS ANIMELOGON_FFMPEG_DLLS)
    get_filename_component(name ${dll} NAME)
    list(APPEND payload_video_names ${name})
endforeach()
payload_add("video/$<TARGET_FILE_NAME:video>" Program ${payload_machine} "$<TARGET_FILE:video>" video)
foreach(name IN LISTS payload_video_names)
    payload_add("video/${name}" Program ${payload_machine} "$<TARGET_FILE_DIR:video>/${name}" ${name})
endforeach()
if(payload_arm64_dir)
    foreach(name IN ITEMS video.exe ${payload_video_names})
        list(APPEND payload_arm64_files "${payload_arm64_dir}/video/${name}")
        payload_add("video/${name}" Program 0xAA64 "${payload_arm64_dir}/video/${name}" ${name})
    endforeach()
endif()
# The runtime of each machine: web.exe, then the CEF files.
foreach(machine IN LISTS payload_web_machines)
    if(machine STREQUAL payload_machine)
        set(web_exe "$<TARGET_FILE:web>")
        set(web_from "${ANIMELOGON_CEF_RUNTIME_DIR}")
    else()
        set(web_exe "${payload_arm64_dir}/web/web.exe")
        set(web_from "${payload_arm64_dir}/web")
        list(APPEND payload_arm64_files "${web_exe}" "${web_from}/libcef.dll")
    endif()
    payload_add("web/web.exe" Runtime ${machine} "${web_exe}" web.exe)
    foreach(name IN LISTS ANIMELOGON_CEF_RUNTIME_NAMES)
        string(REPLACE "/" "-" flat "${name}")
        payload_add("web/${name}" Runtime ${machine} "${web_from}/${name}" ${flat})
    endforeach()
endforeach()
# The documents, then the wallpapers: pairs of a name and its source.
foreach(payload_kind IN ITEMS Document Wallpaper)
    if(payload_kind STREQUAL "Document")
        set(payload_pairs "${payload_documents}")
    else()
        set(payload_pairs "${payload_wallpapers}")
    endif()
    list(LENGTH payload_pairs payload_pair_values)
    math(EXPR payload_last "${payload_pair_values} - 1")
    foreach(at RANGE 0 ${payload_last} 2)
        math(EXPR source_at "${at} + 1")
        list(GET payload_pairs ${at} name)
        list(GET payload_pairs ${source_at} source)
        if(NOT source)
            message(FATAL_ERROR "No source for ${name}.")
        endif()
        string(REPLACE "/" "-" flat "${name}")
        payload_add("${name}" ${payload_kind} 0 "${source}" ${flat})
    endforeach()
endforeach()

# The resource script per configuration, since the programs' paths are; the table is the same in all.
set(payload_rc ${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>/payload.rc)
file(GENERATE OUTPUT ${payload_rc} CONTENT "${payload_rc_text}")
file(GENERATE OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/payload_files.inc CONTENT "${payload_table}")
# For every target that compiles src/payload.cpp (the tests and tools too).
set(ANIMELOGON_PAYLOAD_INCLUDE ${CMAKE_CURRENT_BINARY_DIR} PARENT_SCOPE)

animelogon_add_executable(installer ADMIN WIN32 LOCALES
    OUTPUT_NAME install
    SOURCES src/install.cpp ${installer_ui} ${payload_rc}
    DESCRIPTION "AnimeLogon Setup"
    LIBS ${installer_libs})
# The resource compiler reads the programs and the packed files, which a target of their own makes
# from them; they must be built first.
set(payload_targets overlay launcher app scene backend fetcher frontend parser uninstaller video)
if(payload_web_machines)
    list(APPEND payload_targets web)
endif()
add_dependencies(installer ${payload_targets})
# The same programs without install.exe, and the list of them, one path a line, with the ARM64
# build's when install.exe carries those: a release signs them between building the two
# (.github/workflows/release.yml). Only what this project compiles is listed. WebView2's loader has
# Microsoft's signature already, and the CEF runtime's files stay as its makers ship them.
add_custom_target(installed_programs)
add_dependencies(installed_programs ${payload_targets})
set(payload_own "")
foreach(target IN LISTS payload_targets)
    string(APPEND payload_own "$<TARGET_FILE:${target}>\n")
    if(payload_arm64_dir AND target STREQUAL "web")
        string(APPEND payload_own "${payload_arm64_dir}/web/$<TARGET_FILE_NAME:web>\n")
    elseif(payload_arm64_dir AND target STREQUAL "video")
        string(APPEND payload_own "${payload_arm64_dir}/video/$<TARGET_FILE_NAME:video>\n")
    elseif(payload_arm64_dir)
        string(APPEND payload_own "${payload_arm64_dir}/$<TARGET_FILE_NAME:${target}>\n")
    endif()
endforeach()
# FFmpeg's libraries are built from source for this project (vendor/ffmpeg/build.ps1) and signed with its programs.
foreach(name IN LISTS payload_video_names)
    string(APPEND payload_own "$<TARGET_FILE_DIR:video>/${name}\n")
    if(payload_arm64_dir)
        string(APPEND payload_own "${payload_arm64_dir}/video/${name}\n")
    endif()
endforeach()
file(GENERATE OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>/installed_programs.txt CONTENT "${payload_own}")
if(payload_packed_outputs)
    add_custom_target(payload_packed DEPENDS ${payload_packed_outputs})
    add_dependencies(payload_packed ${payload_targets})
    add_dependencies(installer payload_packed)
endif()
if(payload_arm64_files)
    # Before anything else in the target (Visual Studio runs PRE_BUILD before the resource compiler).
    string(JOIN "|" payload_arm64_list ${payload_arm64_files})
    add_custom_command(TARGET installer PRE_BUILD
        COMMAND ${CMAKE_COMMAND} -DMACHINE=AA64 "-DFILES=${payload_arm64_list}" -P ${PROJECT_SOURCE_DIR}/cmake/PeMachine.cmake
        COMMENT "Checking the ARM64 programs install.exe carries"
        VERBATIM)
endif()

animelogon_add_executable(uninstaller ADMIN WIN32 LOCALES
    OUTPUT_NAME uninstall
    SOURCES src/uninstall.cpp ${installer_ui}
    DESCRIPTION "AnimeLogon Uninstall"
    LIBS ${installer_libs})

foreach(target installer uninstaller)
    target_include_directories(${target} PRIVATE ${CMAKE_CURRENT_BINARY_DIR})
    # Both run elevated, install.exe from wherever it was downloaded to, where anyone could have put a
    # file beside it. What they import comes from System32 only, as every program's does
    # (cmake/AnimeLogon.cmake); what they load later is limited the same way at start-up
    # (SetDefaultDllDirectories in install.cpp and uninstall.cpp).
endforeach()
