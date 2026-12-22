cmake_minimum_required(VERSION 3.25)

project(CutPro
    VERSION 0.1.0
    DESCRIPTION "CutPro Desktop Video Editor"
    LANGUAGES C CXX
)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(CUTPRO_BUILD_TESTS "Build CutPro GoogleTest unit and integration tests" ON)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")

include(CompilerWarnings)
include(Dependencies)
include(ShaderCompile)

if(CUTPRO_BUILD_TESTS)
    enable_testing()
endif()

# Engine modules (strictly no QtQuick / QtQml / QtWidgets)
add_subdirectory(src/core)
add_subdirectory(src/media)
add_subdirectory(src/render)
add_subdirectory(src/audio)
add_subdirectory(src/ai)
add_subdirectory(src/export)

# Desktop UI shell
add_subdirectory(src/app)

# Configure-time architecture boundary verification
cutpro_verify_layering(cutpro_core   FORBID_QT_AND_FFMPEG FORBID_UI_QT)
cutpro_verify_layering(cutpro_media  FORBID_QT FORBID_UI_QT)
cutpro_verify_layering(cutpro_render FORBID_UI_QT)
cutpro_verify_layering(cutpro_audio  FORBID_QT FORBID_UI_QT)
cutpro_verify_layering(cutpro_ai     FORBID_QT FORBID_UI_QT)
cutpro_verify_layering(cutpro_export FORBID_UI_QT)

if(CUTPRO_BUILD_TESTS)
    add_subdirectory(tests)
endif()

install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/assets"
    DESTINATION .
)
