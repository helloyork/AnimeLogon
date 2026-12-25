# ThorVG 1.1.4, CPU engine with memory-only Lottie and embedded PNG/JPEG.
set(THORVG_VERSION 1.1.4)
set(THORVG_NEON_SUPPORT OFF)
if(CMAKE_CXX_COMPILER_ARCHITECTURE_ID MATCHES "^ARM64")
    set(THORVG_NEON_SUPPORT ON)
endif()
configure_file(config.h.in ${CMAKE_CURRENT_BINARY_DIR}/config/config.h)
set(S ${CMAKE_CURRENT_SOURCE_DIR}/src)
set(THORVG_SOURCES
    ${S}/common/tvgArray.cpp
    ${S}/common/tvgCompressor.cpp
    ${S}/common/tvgMath.cpp
    ${S}/common/tvgStr.cpp

    ${S}/renderer/tvgAccessor.cpp
    ${S}/renderer/tvgAnimation.cpp
    ${S}/renderer/tvgCanvas.cpp
    ${S}/renderer/tvgFill.cpp
    ${S}/renderer/tvgInitializer.cpp
    ${S}/renderer/tvgLoaderMgr.cpp
    ${S}/renderer/tvgPaint.cpp
    ${S}/renderer/tvgPicture.cpp
    ${S}/renderer/tvgRender.cpp
    ${S}/renderer/tvgSaver.cpp
    ${S}/renderer/tvgScene.cpp
    ${S}/renderer/tvgShape.cpp
    ${S}/renderer/tvgTaskScheduler.cpp
    ${S}/renderer/tvgText.cpp

    ${S}/renderer/cpu_engine/tvgSwBlendOp.cpp
    ${S}/renderer/cpu_engine/tvgSwFill.cpp
    ${S}/renderer/cpu_engine/tvgSwImage.cpp
    ${S}/renderer/cpu_engine/tvgSwMemPool.cpp
    ${S}/renderer/cpu_engine/tvgSwPostEffect.cpp
    ${S}/renderer/cpu_engine/tvgSwRaster.cpp
    ${S}/renderer/cpu_engine/tvgSwRasterCore.cpp
    ${S}/renderer/cpu_engine/tvgSwRenderer.cpp
    ${S}/renderer/cpu_engine/tvgSwRle.cpp
    ${S}/renderer/cpu_engine/tvgSwShape.cpp
    ${S}/renderer/cpu_engine/tvgSwStroke.cpp
    ${S}/renderer/cpu_engine/tvgSwUtil.cpp

    ${S}/modules/raw/tvgRawLoader.cpp

    ${S}/modules/lottie/tvgLottieAnimation.cpp
    ${S}/modules/lottie/tvgLottieBuilder.cpp
    ${S}/modules/lottie/tvgLottieExpressions.cpp
    ${S}/modules/lottie/tvgLottieInterpolator.cpp
    ${S}/modules/lottie/tvgLottieLoader.cpp
    ${S}/modules/lottie/tvgLottieModel.cpp
    ${S}/modules/lottie/tvgLottieModifier.cpp
    ${S}/modules/lottie/tvgLottieParserHandler.cpp
    ${S}/modules/lottie/tvgLottieParser.cpp
    ${S}/modules/lottie/tvgLottieProperty.cpp

    ${S}/modules/png/static/tvgLodePng.cpp
    ${S}/modules/png/static/tvgLodePngUtil.cpp
    ${S}/modules/png/static/tvgPngLoader.cpp

    ${S}/modules/jpg/static/tvgJpgd.cpp
    ${S}/modules/jpg/static/tvgJpgLoader.cpp
)
# The vector code is one file, built only where the processor is sure to have what it uses: NEON on
# ARM64. x64 keeps the plain code, so no AVX2 is needed.
if(THORVG_NEON_SUPPORT)
    list(APPEND THORVG_SOURCES ${S}/renderer/cpu_engine/tvgSwRasterSimd.cpp)
endif()
add_library(thorvg STATIC ${THORVG_SOURCES})
target_include_directories(thorvg PUBLIC inc src/modules/lottie
    PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/config ${S}/common ${S}/renderer
    ${S}/renderer/cpu_engine ${S}/modules/raw ${S}/modules/png/static
    ${S}/modules/jpg/static)
target_compile_definitions(thorvg PUBLIC TVG_STATIC)
target_compile_options(thorvg PRIVATE /wd4100 /wd4244 /wd4267 /wd4456 /wd4457 /wd4458
    /wd4701 /wd4702 /wd4703 /wd4334 /wd4996)
