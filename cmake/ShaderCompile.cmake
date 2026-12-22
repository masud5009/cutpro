include_guard(GLOBAL)

# Locate qsb (Qt Shader Baker) from Qt6ShaderTools for Vulkan-style GLSL -> .qsb compilation
if(TARGET Qt6::qsb)
    get_target_property(CUTPRO_QSB_EXECUTABLE Qt6::qsb IMPORTED_LOCATION)
endif()

if(NOT CUTPRO_QSB_EXECUTABLE)
    find_program(CUTPRO_QSB_EXECUTABLE
        NAMES qsb
        HINTS "${CUTPRO_QT_BIN_DIR}"
        REQUIRED
    )
endif()

message(STATUS "CutPro Shader Baker (qsb): ${CUTPRO_QSB_EXECUTABLE}")

# Compiles Vulkan-style GLSL (#version 440) shaders into cross-platform .qsb bundles
# (D3D11/D3D12 HLSL SM 5.0 precompiled DXBC on Windows, SPIR-V, Metal 1.2, GLSL 330/300es)
# without requiring an external Vulkan SDK spirv-opt install.
function(cutpro_add_rhi_shaders target_name resource_name)
    cmake_parse_arguments(ARG "" "PREFIX;BASE" "FILES" ${ARGN})
    if(NOT ARG_PREFIX)
        set(ARG_PREFIX "/cutpro/shaders")
    endif()

    set(_base_args "")
    if(ARG_BASE)
        list(APPEND _base_args BASE "${ARG_BASE}")
    endif()

    qt_add_shaders(${target_name} "${resource_name}"
        PRECOMPILE
        QUIET
        GLSL "300 es,330"
        HLSL 50
        MSL 12
        PREFIX "${ARG_PREFIX}"
        ${_base_args}
        FILES ${ARG_FILES}
    )
endfunction()
