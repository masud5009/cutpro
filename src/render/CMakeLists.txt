add_library(cutpro_render STATIC
    rhi_info.cpp
    rhi/rhi_context.cpp
    rhi/texture_pool.cpp
    rhi/readback_helper.cpp
    graph/render_graph_compiler.cpp
    passes/compositor.cpp
    passes/text_rasterizer.cpp
    passes/sticker_cache.cpp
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

cutpro_add_rhi_shaders(cutpro_render "cutpro_render_shaders"
    PREFIX "/cutpro/shaders"
    BASE "shaders"
    FILES
        shaders/compositor.vert
        shaders/nv12_layer.frag
        shaders/rgba_layer.frag
        shaders/filter_layer.frag
        shaders/transition.frag
)

cutpro_set_project_warnings(cutpro_render)
