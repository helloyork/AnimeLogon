# Yoga 3.2.2 (https://github.com/facebook/yoga, tag v3.2.2), the yoga/ directory alone, MIT: the
# flexbox layout format 2 components' boxes are laid out with (render/src/boxlayout.cpp). Yoga is
# written in C++20; the rest of AnimeLogon builds as C++17, so it is a library of its own.
file(GLOB_RECURSE yoga_sources CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/yoga/*.cpp)
add_library(yoga STATIC ${yoga_sources})
set_target_properties(yoga PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
target_include_directories(yoga PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_options(yoga PRIVATE /W3)
