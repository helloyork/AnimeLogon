# ThorVG 1.1.4

Source: https://github.com/thorvg/thorvg/releases/tag/v1.1.4
License: MIT; see LICENSE and the notices in each source file.

Only the CPU renderer, Lottie loader and embedded PNG/JPEG loaders are built.
Expressions, fonts, media, disk IO and GPU backends are disabled. No JavaScript
engine is included. x64 does not require AVX; ARM64 uses its standard NEON.

Local change: the four global new/delete replacements at the end of
src/renderer/tvgInitializer.cpp were removed, retaining the C++ runtime's
allocation and failure semantics. The upstream source list is explicit in CMake.

Local change, to be dropped when 1.2.0 is taken: the fixes for GHSA-mm64-4gxf-p8vp, which
upstream has only on its main branch (commit b7db2eb5df, "lottie: ++robustness"). Its two
changes to src/modules/lottie/tvgLottieBuilder.cpp are taken as they are (a precomposition's
children that are not layers are passed over; a star with an infinite number of points or a
roundness above 1000 % is not built). In src/modules/lottie/tvgLottieModel.h,
LottieStroke::dashValue keeps a stroke's first 254 dash entries in place of upstream's wider
counters, as the loops over them here count in uint8_t.
