# Lua 5.4.9

Source: https://www.lua.org/ftp/lua-5.4.9.tar.gz
SHA-256 of the tarball: 2335b6c582a52654f94612bf10d2f4672805d05329aa6568b1d8cd9e5c6fb8e6
License: MIT; see LICENSE (the notice at the end of src/lua.h).

src/ is the tarball's src/ unchanged, without lua.c, luac.c and the Makefile: the stand-alone
interpreter and compiler are not built. Of the rest, linit.c, liolib.c, loadlib.c and ldblib.c are
kept as they came but not built (CMakeLists.txt). The library is compiled as C++, so Lua raises its
errors as C++ exceptions instead of with longjmp.

The library is the same for every script AnimeLogon runs; what a component's script may use is
chosen when a state is made (backend/src/luaenv.cpp): no io, no os but time, date and clock, no
debug, no package or loadlib, no string.dump, no bytecode.
