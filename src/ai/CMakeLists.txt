add_library(cutpro_ai STATIC
    ai_module.cpp
)
add_library(cutpro::ai ALIAS cutpro_ai)

target_include_directories(cutpro_ai
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_link_libraries(cutpro_ai
    PUBLIC
        cutpro::core
        cutpro::media
)

cutpro_set_project_warnings(cutpro_ai)
