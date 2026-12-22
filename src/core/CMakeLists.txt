add_library(cutpro_core STATIC
    version.cpp
    time/rational.cpp
    time/rational_time.cpp
    math/cubic_bezier.cpp
    math/curve_spline.cpp
    model/time_remap.cpp
    model/project.cpp
    timeline/link_group.cpp
    timeline/timeline_ops.cpp
    timeline/snap_index.cpp
    timeline/sequence_snapshot.cpp
    commands/command_stack.cpp
    commands/project_commands.cpp
    commands/timeline_commands.cpp
    serialization/project_serializer.cpp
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
