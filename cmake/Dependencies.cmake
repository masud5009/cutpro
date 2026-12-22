include_guard(GLOBAL)

# Enforce dynamic linking of vcpkg dependencies so LGPLv2.1+ FFmpeg DLLs remain dynamically replaceable
if(DEFINED VCPKG_TARGET_TRIPLET AND VCPKG_TARGET_TRIPLET MATCHES "static")
    message(FATAL_ERROR
        "Static vcpkg triplet '${VCPKG_TARGET_TRIPLET}' is forbidden by CutPro licensing rules. "
        "FFmpeg must be linked dynamically as shared libraries (.dll/.so/.dylib) under LGPLv2.1+.")
endif()

# 1. Pure C++20 Serialization (MIT)
find_package(nlohmann_json CONFIG REQUIRED)

# 2. FFmpeg LGPL Shared Libraries
find_package(FFMPEG REQUIRED)

if(NOT TARGET cutpro::ffmpeg)
    add_library(cutpro_ffmpeg_interface INTERFACE)
    target_include_directories(cutpro_ffmpeg_interface SYSTEM INTERFACE ${FFMPEG_INCLUDE_DIRS})
    target_link_directories(cutpro_ffmpeg_interface INTERFACE ${FFMPEG_LIBRARY_DIRS})
    target_link_libraries(cutpro_ffmpeg_interface INTERFACE ${FFMPEG_LIBRARIES})
    add_library(cutpro::ffmpeg ALIAS cutpro_ffmpeg_interface)
endif()

# 2b. miniaudio Low-Latency Audio Device I/O (MIT-0 / Unlicense, header-only)
find_path(MINIAUDIO_INCLUDE_DIRS "miniaudio.h" REQUIRED)
if(NOT TARGET cutpro::miniaudio)
    add_library(cutpro_miniaudio_interface INTERFACE)
    target_include_directories(cutpro_miniaudio_interface SYSTEM INTERFACE "${MINIAUDIO_INCLUDE_DIRS}")
    add_library(cutpro::miniaudio ALIAS cutpro_miniaudio_interface)
endif()

# 2c. whisper.cpp + GGML On-Device Speech-to-Text Engine (MIT, dynamic DLLs)
find_package(whisper CONFIG REQUIRED)
if(NOT TARGET cutpro::whisper)
    add_library(cutpro_whisper_interface INTERFACE)
    get_target_property(_whisper_inc_dirs whisper INTERFACE_INCLUDE_DIRECTORIES)
    if(_whisper_inc_dirs)
        target_include_directories(cutpro_whisper_interface SYSTEM INTERFACE ${_whisper_inc_dirs})
    endif()
    target_link_libraries(cutpro_whisper_interface INTERFACE whisper)
    add_library(cutpro::whisper ALIAS cutpro_whisper_interface)
endif()

# 2d. zlib Compression (Zlib license, already built via vcpkg `ffmpeg[zlib]`)
find_package(ZLIB REQUIRED)

# 2e. ONNX Runtime + DirectML On-Device AI Inference Runtime (MIT, dynamic DLLs)
include(OnnxRuntimeDirectML)

# 3. External Qt 6.7+ (prefer Qt 6.8 LTS) — LGPLv3 modules ONLY
# Note: Qt6::GuiPrivate (exposing <rhi/qrhi.h>) is exported automatically by the Gui component.
find_package(Qt6 6.7 REQUIRED COMPONENTS
    Core
    Gui
    Qml
    Quick
    QuickControls2
    ShaderTools
)

qt_standard_project_setup(REQUIRES 6.7)
if(COMMAND qt_policy)
    qt_policy(SET QTP0004 NEW)
endif()

# Keep global AUTOMOC/AUTOUIC/AUTORCC disabled so pure C++20 engine libraries never run Qt's moc;
# UI targets under src/app opt into AUTOMOC explicitly.
set(CMAKE_AUTOMOC OFF)
set(CMAKE_AUTOUIC OFF)
set(CMAKE_AUTORCC OFF)

# Locate windeployqt for local Windows runtime deployment
get_target_property(_cutpro_qmake_Or_core_loc Qt6::Core LOCATION)
get_filename_component(CUTPRO_QT_BIN_DIR "${_cutpro_qmake_Or_core_loc}" DIRECTORY)
if(WIN32)
    find_program(CUTPRO_WINDEPLOYQT_EXECUTABLE
        NAMES windeployqt6 windeployqt
        HINTS "${CUTPRO_QT_BIN_DIR}"
        NO_DEFAULT_PATH
    )
endif()

# 4. Headless Unit Testing (BSD-3-Clause)
if(CUTPRO_BUILD_TESTS)
    find_package(GTest CONFIG REQUIRED)
endif()

# Helper to verify engine targets never pull forbidden dependencies
function(cutpro_verify_layering target_name)
    cmake_parse_arguments(ARG "FORBID_QT_AND_FFMPEG;FORBID_QT;FORBID_UI_QT" "" "" ${ARGN})

    get_target_property(_link_libs ${target_name} LINK_LIBRARIES)
    get_target_property(_iface_libs ${target_name} INTERFACE_LINK_LIBRARIES)
    set(_all_libs "")
    if(_link_libs)
        list(APPEND _all_libs ${_link_libs})
    endif()
    if(_iface_libs)
        list(APPEND _all_libs ${_iface_libs})
    endif()
    string(JOIN ";" _joined_libs ${_all_libs})

    if(ARG_FORBID_QT_AND_FFMPEG)
        if(_joined_libs MATCHES "(Qt6::|Qt::|cutpro::ffmpeg|cutpro_ffmpeg|avcodec|avformat|avutil|swscale|swresample)")
            message(FATAL_ERROR
                "Architecture violation on '${target_name}': pure C++20 target links Qt or FFmpeg (${_joined_libs}).")
        endif()
    endif()

    if(ARG_FORBID_QT)
        if(_joined_libs MATCHES "(Qt6::|Qt::)")
            message(FATAL_ERROR
                "Architecture violation on '${target_name}': Qt-free engine target links Qt (${_joined_libs}).")
        endif()
    endif()

    if(ARG_FORBID_UI_QT)
        if(_joined_libs MATCHES "(Qt6::Quick|Qt6::Qml|Qt6::Widgets|Qt6::Charts|Qt6::DataVisualization)")
            message(FATAL_ERROR
                "Architecture violation on '${target_name}': engine library links UI/GPL Qt module (${_joined_libs}).")
        endif()
    endif()
endfunction()
