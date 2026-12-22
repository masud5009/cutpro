add_library(cutpro_export STATIC
    export_module.cpp
    presets/export_preset_registry.cpp
    encoders/hw_sw_encoder_selector.cpp
    pipeline/export_session.cpp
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
    PRIVATE
        cutpro::ai
        cutpro::ffmpeg
)

if(WIN32)
    target_link_libraries(cutpro_export PRIVATE Bcrypt)
endif()

cutpro_set_project_warnings(cutpro_export)
