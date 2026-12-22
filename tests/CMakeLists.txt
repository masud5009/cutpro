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
        cutpro::render
        cutpro::audio
        cutpro::media
        cutpro::core
        cutpro::ffmpeg
        GTest::gtest_main
)

cutpro_set_project_warnings(cutpro_export_tests)
cutpro_verify_layering(cutpro_export_tests FORBID_UI_QT)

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

add_test(NAME cutpro_app_tests COMMAND cutpro_app_tests)

if(WIN32)
    set_tests_properties(cutpro_app_tests PROPERTIES
        ENVIRONMENT_MODIFICATION
            "PATH=path_list_prepend:${CUTPRO_QT_BIN_DIR};PATH=path_list_prepend:$<TARGET_FILE_DIR:cutpro_app_tests>"
    )
endif()
