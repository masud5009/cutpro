add_library(cutpro_export STATIC
    export_module.cpp
    presets/export_options.cpp
    presets/export_preset_registry.cpp
    queue/export_queue_store.cpp
    encoders/encoder_support.cpp
    encoders/hw_sw_encoder_selector.cpp
    pipeline/export_session.cpp
    pipeline/file_converter.cpp
    pipeline/video_upscaler.cpp
    pipeline/cover_frame_exporter.cpp
    pipeline/preview_render.cpp
    pipeline/still_image_io.cpp
    pipeline/stock_media_writer.cpp
)
add_library(cutpro::export ALIAS cutpro_export)

target_include_directories(cutpro_export
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_link_libraries(cutpro_export
    PUBLIC
        cutpro::core
        cutpro::media
        cutpro::render
        cutpro::audio
        cutpro::ai
    PRIVATE
        cutpro::ffmpeg
        nlohmann_json::nlohmann_json
)

if(WIN32)
    target_link_libraries(cutpro_export PRIVATE Bcrypt)
endif()

cutpro_set_project_warnings(cutpro_export)
