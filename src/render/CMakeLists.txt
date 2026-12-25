add_library(cutpro_render STATIC
    rhi_info.cpp
    rhi/rhi_context.cpp
    rhi/texture_pool.cpp
    rhi/readback_helper.cpp
    graph/render_graph_compiler.cpp
    passes/compositor.cpp
    passes/video_upscaler_gpu.cpp
    passes/cube_lut_cache.cpp
    passes/luma_matte_cache.cpp
    passes/mask_rasterizer.cpp
    passes/text_rasterizer.cpp
    passes/font_registry.cpp
    passes/sticker_cache.cpp
    scopes/scope_analyzer.cpp
    stock/stock_renderer.cpp
    stock/library_preview.cpp
)
add_library(cutpro::render ALIAS cutpro_render)

target_include_directories(cutpro_render
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_link_libraries(cutpro_render
    PUBLIC
        cutpro::core
        cutpro::media
        Qt6::Core
        Qt6::Gui
        Qt6::GuiPrivate
)

if(WIN32)
    target_sources(cutpro_render PRIVATE rhi/gpu_memory_dxgi.cpp)
    target_link_libraries(cutpro_render PRIVATE dxgi)
else()
    target_sources(cutpro_render PRIVATE rhi/gpu_memory_generic.cpp)
endif()

cutpro_add_rhi_shaders(cutpro_render "cutpro_render_shaders"
    PREFIX "/cutpro/shaders"
    BASE "shaders"
    FILES
        shaders/compositor.vert
        shaders/nv12_layer.frag
        shaders/rgba_layer.frag
        shaders/filter_layer.frag
        shaders/transition.frag
        shaders/transition_advanced.frag
        shaders/color_grade.frag
        shaders/blend_layer.frag
        shaders/blur_backdrop.frag
        shaders/chroma_key.frag
        shaders/motion_blur.frag
        shaders/optical_flow_blend.frag
        shaders/video_cleanup.frag
        shaders/beauty_retouch.frag
        shaders/relight.frag
        shaders/video_upscale.frag
        shaders/video_fx_stylize.frag
        shaders/video_fx_overlays.frag
        shaders/stock/stock_quad.vert
        shaders/stock/stock_nature.frag
        shaders/stock/stock_abstract.frag
        shaders/stock/stock_light.frag
        shaders/stock/stock_texture.frag
)

cutpro_set_project_warnings(cutpro_render)
