cmake_minimum_required(VERSION 3.25)

project(AnimeLogon VERSION 1.5.0 LANGUAGES CXX RC)

if(NOT MSVC)
    message(FATAL_ERROR "AnimeLogon builds with MSVC.")
endif()

set(ANIMELOGON_BUILD 0 CACHE STRING "Build number in the version resource; CI passes its run number")
set(ANIMELOGON_VERSION_SUFFIX "" CACHE STRING "Pre-release suffix, for example -beta1")
# One setup program for both architectures: an x64 build pointed at an ARM64 Release build's
# bin directory carries that build's programs too, and installs whichever the machine needs.
set(ANIMELOGON_ARM64_PAYLOAD_DIR "" CACHE PATH
    "bin directory of an ARM64 Release build whose programs install.exe also carries (x64 builds only)")

set(ANIMELOGON_VERSION "${PROJECT_VERSION}${ANIMELOGON_VERSION_SUFFIX}")
set(ANIMELOGON_DISPLAY_NAME "AnimeLogon")
set(ANIMELOGON_COMPANY "Nomen (helloyork)")
set(ANIMELOGON_COPYRIGHT "© 2026 Nomen (helloyork)")

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Static CRT: these programs run on the logon screen, or before anything is installed.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
# PDBs for release builds too, so crash offsets can be symbolized.
set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT ProgramDatabase)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${PROJECT_BINARY_DIR}/bin)

add_compile_options("$<$<COMPILE_LANGUAGE:CXX>:/utf-8;/W4;/permissive-;/Zc:__cplusplus>")
# MSBuild runs separate targets at once but compiles the files of one target one after another, so
# a large target (the CEF wrapper, the tests) would hold the build to a single core. /MP has the
# compiler take a target's files in parallel; it also serializes the shared PDB writes (/FS).
add_compile_options("$<$<COMPILE_LANGUAGE:CXX>:/MP>")
# Control Flow Guard: Windows ends a program whose call through a pointer would go where no function starts.
add_compile_options("$<$<COMPILE_LANGUAGE:CXX>:/guard:cf>")
add_link_options(/guard:cf)
add_compile_definitions(UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS
                        WINVER=0x0A00 _WIN32_WINNT=0x0A00)
# Execution levels come from res/*.manifest, so the linker must not add its own.
add_link_options(/MANIFESTUAC:NO "$<$<CONFIG:Release>:/DEBUG;/OPT:REF;/OPT:ICF>")

configure_file(res/version.h.in ${PROJECT_BINARY_DIR}/include/animelogon/version.h @ONLY)

add_subdirectory(vendor/webview2)
add_subdirectory(vendor/thorvg)
add_subdirectory(vendor/directxtex)
add_subdirectory(vendor/lua)
add_subdirectory(vendor/yoga)
add_subdirectory(vendor/cef)
add_subdirectory(vendor/ffmpeg)

include(cmake/AnimeLogon.cmake)
include(cmake/CefRuntime.cmake)

add_subdirectory(common)
add_subdirectory(backend)
add_subdirectory(frontend)
add_subdirectory(scene)
add_subdirectory(web)
add_subdirectory(video)
add_subdirectory(render)
add_subdirectory(overlay)
add_subdirectory(app)
add_subdirectory(parser)
add_subdirectory(alc)
add_subdirectory(steam)
add_subdirectory(installer)

include(CTest)
if(BUILD_TESTING)
    add_subdirectory(tests)
    add_subdirectory(tools)
endif()
