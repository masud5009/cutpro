# Core pure-C++20 unit tests (ZERO Qt, ZERO FFmpeg)
add_executable(cutpro_core_tests
    core/core_smoke_test.cpp
    core/time_test.cpp
    core/math_and_curves_test.cpp
    core/model_and_animation_test.cpp
    core/command_stack_test.cpp
    core/serialization_test.cpp
    core/timeline_ops_test.cpp
    core/snap_and_snapshot_test.cpp
    core/jobs_test.cpp
    core/text_sticker_and_gizmo_test.cpp
    core/transitions_and_filters_test.cpp
    core/speed_reverse_and_freeze_test.cpp
    core/templates_test.cpp
    core/subtitle_and_captions_test.cpp
    core/background_removal_test.cpp
    core/trim_tools_test.cpp
    core/keyframe_editor_test.cpp
    core/speed_ramp_test.cpp
)

target_link_libraries(cutpro_core_tests
    PRIVATE
        cutpro::core
        nlohmann_json::nlohmann_json
        GTest::gtest_main
)

cutpro_set_project_warnings(cutpro_core_tests)
cutpro_verify_layering(cutpro_core_tests FORBID_QT_AND_FFMPEG FORBID_UI_QT)

add_test(NAME cutpro_core_tests COMMAND cutpro_core_tests)

# Media + Render LGPL & media pipeline verification tests
add_executable(cutpro_media_tests
    media/ffmpeg_license_guard_test.cpp
    media/media_pipeline_test.cpp
    media/proxy_workflow_test.cpp
)

target_include_directories(cutpro_media_tests
    PRIVATE
        "${CMAKE_SOURCE_DIR}/src/media"
)

target_link_libraries(cutpro_media_tests
    PRIVATE
        cutpro::media
        cutpro::render
        cutpro::ffmpeg
        GTest::gtest_main
)

cutpro_set_project_warnings(cutpro_media_tests)
cutpro_verify_layering(cutpro_media_tests FORBID_UI_QT)

add_test(NAME cutpro_media_tests COMMAND cutpro_media_tests)

if(WIN32)
    set_tests_properties(cutpro_media_tests PROPERTIES
        ENVIRONMENT_MODIFICATION
            "PATH=path_list_prepend:${CUTPRO_QT_BIN_DIR};PATH=path_list_prepend:$<TARGET_FILE_DIR:cutpro_media_tests>"
    )
endif()

# Headless GPU RHI compositor tests (Qt6::Gui / QRhi ONLY — ZERO QtQuick/QtQml/QtWidgets)
add_executable(cutpro_render_tests
    render/render_compositor_test.cpp
    render/text_and_sticker_render_test.cpp
    render/transitions_and_filters_render_test.cpp
)

target_link_libraries(cutpro_render_tests
    PRIVATE
        cutpro::render
        cutpro::core
        cutpro::media
        GTest::gtest_main
)

cutpro_set_project_warnings(cutpro_render_tests)
cutpro_verify_layering(cutpro_render_tests FORBID_UI_QT)

add_test(NAME cutpro_render_tests COMMAND cutpro_render_tests)

if(WIN32)
    set_tests_properties(cutpro_render_tests PROPERTIES
        ENVIRONMENT_MODIFICATION
            "PATH=path_list_prepend:${CUTPRO_QT_BIN_DIR};PATH=path_list_prepend:$<TARGET_FILE_DIR:cutpro_render_tests>"
    )
endif()

# Qt-free Real-Time Audio Engine, RingBuffer, MasterClock & MultiTrackMixer tests
add_executable(cutpro_audio_tests
    audio/audio_engine_test.cpp
)

target_link_libraries(cutpro_audio_tests
    PRIVATE
        cutpro::audio
        cutpro::core
        cutpro::media
        cutpro::ffmpeg
        GTest::gtest_main
)

cutpro_set_project_warnings(cutpro_audio_tests)
cutpro_verify_layering(cutpro_audio_tests FORBID_QT FORBID_UI_QT)

add_test(NAME cutpro_audio_tests COMMAND cutpro_audio_tests)

if(WIN32)
    set_tests_properties(cutpro_audio_tests PROPERTIES
        ENVIRONMENT_MODIFICATION
            "PATH=path_list_prepend:$<TARGET_FILE_DIR:cutpro_audio_tests>"
    )
endif()

# Qt-free AI Auto Captions (`whisper.cpp`), Background Removal (`ONNX Runtime`) & EphemeralModelManager tests
add_executable(cutpro_ai_tests
    ai/whisper_captions_test.cpp
    ai/background_removal_ai_test.cpp
)

target_include_directories(cutpro_ai_tests
    PRIVATE
        "${CMAKE_SOURCE_DIR}/src/media"
)

target_link_libraries(cutpro_ai_tests
    PRIVATE
        cutpro::ai
        cutpro::audio
        cutpro::media
        cutpro::core
        cutpro::ffmpeg
        GTest::gtest_main
)

cutpro_set_project_warnings(cutpro_ai_tests)
cutpro_verify_layering(cutpro_ai_tests FORBID_QT FORBID_UI_QT)
cutpro_deploy_onnxruntime_dlls(cutpro_ai_tests)

add_test(NAME cutpro_ai_tests COMMAND cutpro_ai_tests)

if(WIN32)
    set_tests_properties(cutpro_ai_tests PROPERTIES
        ENVIRONMENT_MODIFICATION
            "PATH=path_list_prepend:$<TARGET_FILE_DIR:cutpro_ai_tests>"
    )
endif()

# Headless Export Pipeline & Presets tests (ZERO QtQuick/QtQml/QtWidgets)
add_executable(cutpro_export_tests
    export/export_pipeline_test.cpp
)

target_include_directories(cutpro_export_tests
    PRIVATE
        "${CMAKE_SOURCE_DIR}/src/media"
)

target_link_libraries(cutpro_export_tests
    PRIVATE
        cutpro::export
        cutpro::ai
        cutpro::render
        cutpro::audio
        cutpro::media
        cutpro::core
        cutpro::ffmpeg
        GTest::gtest_main
)

cutpro_set_project_warnings(cutpro_export_tests)
cutpro_verify_layering(cutpro_export_tests FORBID_UI_QT)
cutpro_deploy_onnxruntime_dlls(cutpro_export_tests)

add_test(NAME cutpro_export_tests COMMAND cutpro_export_tests)

if(WIN32)
    set_tests_properties(cutpro_export_tests PROPERTIES
        ENVIRONMENT_MODIFICATION
            "PATH=path_list_prepend:${CUTPRO_QT_BIN_DIR};PATH=path_list_prepend:$<TARGET_FILE_DIR:cutpro_export_tests>"
    )
endif()

# Headless MVP Desktop Controllers & ViewModels workflow tests (`cutpro_app_logic`)
add_executable(cutpro_app_tests
    app/app_mvp_workflow_test.cpp
)

target_include_directories(cutpro_app_tests
    PRIVATE
        "${CMAKE_SOURCE_DIR}/src/media"
)

target_link_libraries(cutpro_app_tests
    PRIVATE
        cutpro::app_logic
        cutpro::ffmpeg
        GTest::gtest
)

cutpro_set_project_warnings(cutpro_app_tests)
cutpro_deploy_onnxruntime_dlls(cutpro_app_tests)

add_test(NAME cutpro_app_tests COMMAND cutpro_app_tests)

if(WIN32)
    set_tests_properties(cutpro_app_tests PROPERTIES
        ENVIRONMENT_MODIFICATION
            "PATH=path_list_prepend:${CUTPRO_QT_BIN_DIR};PATH=path_list_prepend:$<TARGET_FILE_DIR:cutpro_app_tests>"
    )
endif()
