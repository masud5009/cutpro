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
    core/transition_suite_test.cpp
    core/speed_reverse_and_freeze_test.cpp
    core/templates_test.cpp
    core/library_suite_test.cpp
    core/subtitle_and_captions_test.cpp
    core/caption_suite_test.cpp
    core/image_suite_test.cpp
    core/text_design_test.cpp
    core/background_removal_test.cpp
    core/trim_tools_test.cpp
    core/keyframe_editor_test.cpp
    core/speed_ramp_test.cpp
    core/color_grade_test.cpp
    core/color_match_test.cpp
    core/color_preset_test.cpp
    core/log_color_space_test.cpp
    core/nest_adj_blend_test.cpp
    core/masks_and_tracking_test.cpp
    core/audio_mixer_core_test.cpp
    core/audio_ops_test.cpp
    core/canvas_clipboard_group_cover_test.cpp
    core/vfx_and_stabilization_core_test.cpp
    core/video_fx_catalog_test.cpp
    core/clip_animation_and_3d_test.cpp
    core/editing_tools_test.cpp
    core/smart_video_core_test.cpp
    core/low_memory_test.cpp
    core/source_edit_test.cpp
    core/media_library_test.cpp
    core/timeline_interchange_test.cpp
    core/object_removal_core_test.cpp
    core/video_beauty_core_test.cpp
    core/relight_core_test.cpp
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
    media/low_memory_media_test.cpp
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
    render/caption_render_test.cpp
    render/text_design_render_test.cpp
    render/transitions_and_filters_render_test.cpp
    render/transition_suite_render_test.cpp
    render/color_grade_and_scopes_test.cpp
    render/log_color_render_test.cpp
    render/nest_adj_blend_render_test.cpp
    render/masks_render_test.cpp
    render/flip_and_canvas_bg_render_test.cpp
    render/vfx_render_test.cpp
    render/smart_video_render_test.cpp
    render/beauty_render_test.cpp
    render/relight_render_test.cpp
    render/video_fx_render_test.cpp
    render/clip_animation_3d_render_test.cpp
    render/stock_render_test.cpp
    render/library_preview_test.cpp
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
    audio/audio_suite_test.cpp
    audio/sound_sync_test.cpp
    audio/shuttle_test.cpp
    audio/pro_audio_dsp_test.cpp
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
    ai/app_data_path_test.cpp
    ai/image_engines_test.cpp
    ai/speech_and_translation_test.cpp
    ai/whisper_captions_test.cpp
    ai/background_removal_ai_test.cpp
    ai/motion_tracker_test.cpp
    ai/scene_and_stabilizer_ai_test.cpp
    ai/smart_video_ai_test.cpp
    ai/video_object_remover_test.cpp
    ai/face_tracker_test.cpp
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
    export/export_suite_test.cpp
    export/export_queue_store_test.cpp
    export/still_image_test.cpp
    export/stock_media_test.cpp
    export/preview_render_test.cpp
    export/video_upscaler_test.cpp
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
    app/image_studio_test.cpp
    app/export_studio_test.cpp
    app/export_queue_app_test.cpp
    app/color_match_app_test.cpp
    app/color_preset_app_test.cpp
    app/log_color_app_test.cpp
    app/editing_studio_test.cpp
    app/video_tools_test.cpp
    app/low_memory_app_test.cpp
    app/source_monitor_app_test.cpp
    app/project_files_app_test.cpp
    app/timeline_exchange_app_test.cpp
    app/object_removal_app_test.cpp
    app/video_beauty_app_test.cpp
    app/relight_app_test.cpp
    app/upscale_app_test.cpp
    app/hardening_and_recovery_test.cpp
    app/release_metadata_test.cpp
    app/timeline_playhead_drag_test.cpp
    app/timeline_resize_test.cpp
    app/popout_preview_test.cpp
    app/project_safety_test.cpp
    app/home_screen_test.cpp
)

target_compile_definitions(cutpro_app_tests
    PRIVATE
        CUTPRO_QML_IMPORT_DIR="${CMAKE_BINARY_DIR}/src/app"
        CUTPRO_TIMELINE_PANEL_QML="${CMAKE_SOURCE_DIR}/src/app/qml/TimelinePanel.qml"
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

# Standalone repeatable stress & leak soak executable (Step 5.1; NOT added to quick ctest).
# Run manually: cutpro_stress_soak.exe --short (1 min) | --long (60 min) | --csv out.csv
add_executable(cutpro_stress_soak
    "${CMAKE_SOURCE_DIR}/tools/stress_soak/main.cpp"
)

target_include_directories(cutpro_stress_soak
    PRIVATE
        "${CMAKE_SOURCE_DIR}/src/app"
        "${CMAKE_SOURCE_DIR}/src/media"
)

target_link_libraries(cutpro_stress_soak
    PRIVATE
        cutpro::app_logic
        cutpro::ffmpeg
        psapi
)

cutpro_set_project_warnings(cutpro_stress_soak)
cutpro_deploy_onnxruntime_dlls(cutpro_stress_soak)
