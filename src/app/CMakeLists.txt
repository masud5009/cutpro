set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

# Testable C++ Controllers, ViewModels, and QQuickRhiItem Viewport library
# (shared by `cutpro_app` and headless `cutpro_app_tests`)
add_library(cutpro_app_logic STATIC
    app_workspace.h
    app_workspace.cpp
    controllers/background_removal_controller.h
    controllers/background_removal_controller.cpp
    controllers/caption_controller.h
    controllers/caption_controller.cpp
    controllers/export_controller.h
    controllers/export_controller.cpp
    controllers/playback_controller.h
    controllers/playback_controller.cpp
    controllers/project_controller.h
    controllers/project_controller.cpp
    controllers/template_controller.h
    controllers/template_controller.cpp
    controllers/timeline_controller.h
    controllers/timeline_controller.cpp
    viewmodels/inspector_model.h
    viewmodels/inspector_model.cpp
    viewmodels/keyframe_graph_model.h
    viewmodels/keyframe_graph_model.cpp
    viewmodels/media_bin_model.h
    viewmodels/media_bin_model.cpp
    viewmodels/timeline_track_model.h
    viewmodels/timeline_track_model.cpp
    viewport/video_viewport_item.h
    viewport/video_viewport_item.cpp
)

add_library(cutpro::app_logic ALIAS cutpro_app_logic)

target_include_directories(cutpro_app_logic
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(cutpro_app_logic
    PUBLIC
        cutpro::core
        cutpro::media
        cutpro::render
        cutpro::audio
        cutpro::ai
        cutpro::export
        Qt6::Core
        Qt6::Gui
        Qt6::GuiPrivate
        Qt6::Qml
        Qt6::Quick
        Qt6::QuickControls2
)

cutpro_set_project_warnings(cutpro_app_logic)

# Desktop Studio Executable
qt_add_executable(cutpro_app WIN32
    main.cpp
)

qt_add_qml_module(cutpro_app
    URI CutPro.App
    VERSION 1.0
    SOURCES
        qml_registrations.h
    QML_FILES
        qml/Main.qml
        qml/TopBar.qml
        qml/MediaBinPanel.qml
        qml/ViewportPanel.qml
        qml/InspectorPanel.qml
        qml/KeyframeGraphPanel.qml
        qml/TimelinePanel.qml
        qml/ExportDialog.qml
        qml/SaveTemplateDialog.qml
)

target_link_libraries(cutpro_app
    PRIVATE
        cutpro::app_logic
)

cutpro_set_project_warnings(cutpro_app)
cutpro_deploy_onnxruntime_dlls(cutpro_app)

add_custom_command(TARGET cutpro_app POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E copy_directory
        "${CMAKE_SOURCE_DIR}/assets"
        "$<TARGET_FILE_DIR:cutpro_app>/assets"
    COMMENT "Copying built-in stickers and starter .cptpl templates alongside cutpro_app"
    VERBATIM
)

if(WIN32 AND CUTPRO_WINDEPLOYQT_EXECUTABLE)
    add_custom_command(TARGET cutpro_app POST_BUILD
        COMMAND "${CUTPRO_WINDEPLOYQT_EXECUTABLE}"
            --no-translations
            --no-compiler-runtime
            --qmldir "${CMAKE_CURRENT_SOURCE_DIR}/qml"
            "$<TARGET_FILE:cutpro_app>"
        COMMENT "Deploying Qt 6 LGPLv3 runtime DLLs and QML plugins for cutpro_app"
        VERBATIM
    )
endif()
