# The Chromium Embedded Framework's C++ wrapper and headers, for web.exe (web wallpapers).
# libcef.dll itself is not in the repository: cmake/CefRuntime.cmake fetches the runtime when a build
# asks for it. What links against it needs only the import library, which is made here from
# libcef.def for the build's own architecture, so x64 and ARM64 build from the same files.
string(TOLOWER "${CMAKE_CXX_COMPILER_ARCHITECTURE_ID}" cef_arch)
if(NOT cef_arch MATCHES "^(x64|arm64)$")
    message(FATAL_ERROR "No CEF import library for architecture '${CMAKE_CXX_COMPILER_ARCHITECTURE_ID}'.")
endif()

# lib.exe sits beside the compiler.
get_filename_component(cef_tools ${CMAKE_CXX_COMPILER} DIRECTORY)
find_program(CEF_LIB_TOOL lib.exe HINTS ${cef_tools} REQUIRED NO_DEFAULT_PATH)
set(cef_implib ${CMAKE_CURRENT_BINARY_DIR}/libcef.lib)
add_custom_command(OUTPUT ${cef_implib}
    COMMAND ${CEF_LIB_TOOL} /nologo /def:${CMAKE_CURRENT_SOURCE_DIR}/libcef.def /machine:${cef_arch} /out:${cef_implib}
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/libcef.def
    COMMENT "Making the libcef.dll import library (${cef_arch})")
add_custom_target(cef_implib DEPENDS ${cef_implib})

file(GLOB_RECURSE cef_wrapper_sources CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/libcef_dll/*.cc)
add_library(cef_wrapper STATIC ${cef_wrapper_sources})
target_include_directories(cef_wrapper PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(cef_wrapper PRIVATE WRAPPING_CEF_SHARED NTDDI_VERSION=NTDDI_WIN10_FE)
target_compile_features(cef_wrapper PUBLIC cxx_std_20)
# Third-party code: built as its authors build it, warnings theirs.
target_compile_options(cef_wrapper PRIVATE /W0 /wd4996)
add_dependencies(cef_wrapper cef_implib)
target_link_libraries(cef_wrapper PUBLIC ${cef_implib})
add_library(cef::wrapper ALIAS cef_wrapper)
