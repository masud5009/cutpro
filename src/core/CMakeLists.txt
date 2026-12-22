add_library(cutpro_core STATIC
    version.cpp
    time/rational.cpp
    time/rational_time.cpp
    math/cubic_bezier.cpp
    math/curve_spline.cpp
    math/text_animation_evaluator.cpp
    math/viewport_gizmo_mapper.cpp
    model/time_remap.cpp
    model/speed_ramp_preset_catalog.cpp
    model/project.cpp
    model/background_removal.cpp
    model/transition_catalog.cpp
    model/filter_preset_catalog.cpp
    model/keyframe_ops.cpp
    timeline/link_group.cpp
    timeline/timeline_ops.cpp
    timeline/trim_tools.cpp
    timeline/snap_index.cpp
    timeline/sequence_snapshot.cpp
    timeline/transition_handle_validator.cpp
    commands/command_stack.cpp
    commands/project_commands.cpp
    commands/timeline_commands.cpp
    commands/trim_commands.cpp
    commands/keyframe_commands.cpp
    commands/template_commands.cpp
    commands/caption_commands.cpp
    commands/matting_commands.cpp
    serialization/project_serializer.cpp
    serialization/template_serializer.cpp
    serialization/subtitle_io.cpp
    jobs/memory_budget_manager.cpp
    jobs/scrub_coalescer.cpp
)
add_library(cutpro::core ALIAS cutpro_core)

target_include_directories(cutpro_core
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_link_libraries(cutpro_core
    PRIVATE
        nlohmann_json::nlohmann_json
)

cutpro_set_project_warnings(cutpro_core)
