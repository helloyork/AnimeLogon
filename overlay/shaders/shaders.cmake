# The shaders the overlay's presenter and blur draw with (src/presenter.cpp, src/gpublur.cpp), compiled for
# a target that has those sources. Include cmake/CompileShader.cmake first.
function(animelogon_overlay_shaders target)
    set(video ${CMAKE_CURRENT_FUNCTION_LIST_DIR}/video.hlsl)
    set(hdr ${CMAKE_CURRENT_FUNCTION_LIST_DIR}/hdr.hlsli)
    animelogon_compile_shader(${target} ${video} VS vs_5_0 g_vs video_vs.h ${hdr})
    animelogon_compile_shader(${target} ${video} PS ps_5_0 g_ps video_ps.h ${hdr})
    # A layer cut out of the wallpaper: the wallpaper through its shape, sharp and for the blur.
    animelogon_compile_shader(${target} ${video} ThroughShape ps_5_0 g_throughshape video_throughshape.h ${hdr})
    animelogon_compile_shader(${target} ${video} WithShape ps_5_0 g_withshape video_withshape.h ${hdr})
    # The wallpaper through a layer of a plugin's cover, and that cover for the blur.
    animelogon_compile_shader(${target} ${video} ThroughCover ps_5_0 g_throughcover video_throughcover.h ${hdr})
    animelogon_compile_shader(${target} ${video} Cover ps_5_0 g_cover video_cover.h ${hdr})
    # What lies under the layers of a picture that are there by themselves.
    animelogon_compile_shader(${target} ${video} Under ps_5_0 g_under video_under.h ${hdr})
    # An HDR display's last pass: the composition into scRGB at its SDR white (src/displaylight.h).
    animelogon_compile_shader(${target} ${CMAKE_CURRENT_FUNCTION_LIST_DIR}/light.hlsl ToScRgb ps_5_0 g_light light_toscrgb.h ${hdr})
    # An HDR still brought onto a display, in its composition (src/presenter.cpp).
    animelogon_compile_shader(${target} ${CMAKE_CURRENT_FUNCTION_LIST_DIR}/light.hlsl FromPqStill ps_5_0 g_pqstill light_pqstill.h ${hdr})
    # The wallpaper blur's passes (src/gpublur.h), and the same with a layer's shape.
    set(blur ${CMAKE_CURRENT_FUNCTION_LIST_DIR}/blur.hlsl)
    animelogon_compile_shader(${target} ${blur} VS vs_5_0 g_blur_vs blur_vs.h)
    foreach(entry IN ITEMS Box Gauss Up BoxShape GaussShape UpShape UpCover UpPiece)
        string(TOLOWER ${entry} lower)
        animelogon_compile_shader(${target} ${blur} ${entry} ps_5_0 g_blur_${lower} blur_${lower}.h)
    endforeach()
endfunction()
