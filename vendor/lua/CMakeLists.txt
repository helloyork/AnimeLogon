# Lua 5.4.9, the library alone (see SOURCE.md), compiled as C++: Lua then raises its errors as C++
# exceptions, so the C++ around it unwinds as it should. The io, package (loadlib) and debug
# libraries and linit.c, which opens them all, are not built at all: no script AnimeLogon runs gets
# them, so they are not in the programs either.
set(S ${CMAKE_CURRENT_SOURCE_DIR}/src)
set(lua_sources
    ${S}/lapi.c ${S}/lauxlib.c ${S}/lbaselib.c ${S}/lcode.c ${S}/lcorolib.c ${S}/lctype.c ${S}/ldebug.c
    ${S}/ldo.c ${S}/ldump.c ${S}/lfunc.c ${S}/lgc.c ${S}/llex.c ${S}/lmathlib.c ${S}/lmem.c ${S}/lobject.c
    ${S}/lopcodes.c ${S}/loslib.c ${S}/lparser.c ${S}/lstate.c ${S}/lstring.c ${S}/lstrlib.c ${S}/ltable.c
    ${S}/ltablib.c ${S}/ltm.c ${S}/lundump.c ${S}/lutf8lib.c ${S}/lvm.c ${S}/lzio.c)
set_source_files_properties(${lua_sources} PROPERTIES LANGUAGE CXX)
add_library(lua STATIC ${lua_sources})
target_include_directories(lua PUBLIC ${S})
target_compile_options(lua PRIVATE /TP /W3 /wd4244 /wd4267 /wd4310 /wd4324 /wd4334 /wd4702 /wd4996)
