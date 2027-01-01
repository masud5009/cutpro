set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

# Testable C++ Controllers, ViewModels, and QQuickRhiItem Viewport library
# (shared by `cutpro_app` and headless `cutpro_app_tests`)
add_library(cutpro_app_logic STATIC
    app_workspace.h
    app_workspace.cpp
    controllers/audio_mixer_controller.h
    controllers/audio_mixer_controller.cpp
    controllers/audio_studio_controller.h
    controllers/audio_studio_controller.cpp
    controllers/background_removal_controller.h
    controllers/background_removal_controller.cpp
    controllers/caption_controller.h
    controllers/caption_controller.cpp
    controllers/clip_tools_controller.h
    controllers/clip_tools_controller.cpp
    controllers/color_match_controller.h
    controllers/color_match_controller.cpp
    controllers/color_preset_controller.h
    controllers/color_preset_controller.cpp
    controllers/convert_controller.h
    controllers/convert_controller.cpp
    controllers/upscale_controller.h
    controllers/upscale_controller.cpp
    controllers/export_options_model.h
    controllers/export_options_model.cpp
    controllers/export_controller.h
    controllers/export_controller.cpp
    controllers/export_queue_controller.h
    controllers/export_queue_controller.cpp
    controllers/favorites_controller.h
    controllers/favorites_controller.cpp
    controllers/font_controller.h
    controllers/font_controller.cpp
    controllers/image_studio_controller.h
    controllers/image_studio_controller.cpp
    controllers/library_controller.h
    controllers/library_controller.cpp
    controllers/library_previews.h
    controllers/library_previews.cpp
    controllers/marker_controller.h
    controllers/marker_controller.cpp
    controllers/mask_controller.h
    controllers/mask_controller.cpp
    controllers/multicam_controller.h
    controllers/multicam_controller.cpp
    controllers/source_controller.h
    controllers/source_controller.cpp
    controllers/performance_controller.h
    controllers/performance_controller.cpp
    controllers/playback_controller.h
    controllers/playback_controller.cpp
    controllers/preview_render_controller.h
    controllers/preview_render_controller.cpp
    controllers/preview_window_controller.h
    controllers/preview_window_controller.cpp
    controllers/project_controller.h
    controllers/project_controller.cpp
    controllers/project_files_controller.h
    controllers/project_files_controller.cpp
    controllers/filmstrip_provider.h
    controllers/filmstrip_provider.cpp
    controllers/recent_projects_controller.h
    controllers/recent_projects_controller.cpp
    controllers/scopes_controller.h
    controllers/scopes_controller.cpp
    controllers/share_controller.h
    controllers/share_controller.cpp
    controllers/shortcut_controller.h
    controllers/shortcut_controller.cpp
    controllers/speech_controller.h
    controllers/speech_controller.cpp
    controllers/template_controller.h
    controllers/template_controller.cpp
    controllers/text_preset_controller.h
    controllers/text_preset_controller.cpp
    controllers/timeline_controller.h
    controllers/timeline_controller.cpp
    controllers/timeline_exchange_controller.h
    controllers/timeline_exchange_controller.cpp
    controllers/transition_preset_controller.h
    controllers/transition_preset_controller.cpp
    controllers/vfx_controller.h
    controllers/vfx_controller.cpp
    controllers/video_tools_controller.h
    controllers/video_tools_controller.cpp
    support/json_settings_file.h
    support/json_settings_file.cpp
    viewmodels/inspector_model.h
    viewmodels/inspector_model.cpp
    viewmodels/keyframe_graph_model.h
    viewmodels/keyframe_graph_model.cpp
    viewmodels/media_bin_model.h
    viewmodels/media_bin_model.cpp
    viewmodels/media_browser_model.h
    viewmodels/media_browser_model.cpp
    viewmodels/timeline_clip_model.h
    viewmodels/timeline_clip_model.cpp
    viewmodels/timeline_track_model.h
    viewmodels/timeline_track_model.cpp
    viewport/video_viewport_item.h
    viewport/video_viewport_item.cpp
    platform/system_share.h
)

if(WIN32)
    # The share window of Windows, through the C++/WinRT headers of the Windows SDK
    target_sources(cutpro_app_logic PRIVATE platform/system_share_win.cpp)
    target_link_libraries(cutpro_app_logic PRIVATE windowsapp)
else()
    target_sources(cutpro_app_logic PRIVATE platform/system_share_generic.cpp)
endif()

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
    branding.qrc
)
if(WIN32)
    target_sources(cutpro_app PRIVATE cutpro.rc)
endif()
set_target_properties(cutpro_app PROPERTIES OUTPUT_NAME "CutPro")

set_source_files_properties(qml/theme/Theme.qml
    PROPERTIES
        QT_QML_SINGLETON_TYPE TRUE
)

qt_add_qml_module(cutpro_app
    URI CutPro.App
    VERSION 1.0
    SOURCES
        qml_registrations.h
    QML_FILES
        qml/theme/Theme.qml
        qml/components/FavoriteButton.qml
        qml/components/StudioBadge.qml
        qml/components/StudioButton.qml
        qml/components/StudioChips.qml
        qml/components/StudioComboBox.qml
        qml/components/StudioDialog.qml
        qml/components/StudioIcon.qml
        qml/components/StudioIconButton.qml
        qml/components/StudioMenuItem.qml
        qml/components/StudioScrollBar.qml
        qml/components/StudioSectionCard.qml
        qml/components/StudioSegmentedControl.qml
        qml/components/StudioSlider.qml
        qml/components/StudioTextField.qml
        qml/components/StudioToggle.qml
        qml/inspector/InspectorAnimTab.qml
        qml/inspector/InspectorAudioTab.qml
        qml/inspector/InspectorBasicTab.qml
        qml/inspector/InspectorColorMatch.qml
        qml/inspector/InspectorColorPresets.qml
        qml/inspector/InspectorColorTab.qml
        qml/inspector/InspectorCleanupCard.qml
        qml/inspector/InspectorBeautyCard.qml
        qml/inspector/InspectorRelightCard.qml
        qml/inspector/InspectorObjectRemovalCard.qml
        qml/inspector/InspectorFollowCard.qml
        qml/inspector/InspectorFxTab.qml
        qml/inspector/InspectorReframeCard.qml
        qml/MarkObjectOverlay.qml
        qml/inspector/InspectorMaskTab.qml
        qml/inspector/InspectorSpeedTab.qml
        qml/inspector/InspectorTextTab.qml
        qml/inspector/TextFontPicker.qml
        qml/inspector/InspectorTransitionView.qml
        qml/Main.qml
        qml/HomeScreen.qml
        qml/TopBar.qml
        qml/CacheDashboard.qml
        qml/MediaBinPanel.qml
        qml/MediaLibraryView.qml
        qml/MissingFilesDialog.qml
        qml/CollectProjectDialog.qml
        qml/BackupDraftDialog.qml
        qml/AudioBrowser.qml
        qml/LibraryPreview.qml
        qml/LibraryStatus.qml
        qml/StockBrowser.qml
        qml/TemplateBrowser.qml
        qml/CaptionsPanel.qml
        qml/CaptionCueList.qml
        qml/CaptionTimeField.qml
        qml/CaptionTranscript.qml
        qml/TextPresetBrowser.qml
        qml/ImagePanel.qml
        qml/ImageColorRow.qml
        qml/ImageDesigns.qml
        qml/ImageDesignPreview.qml
        qml/ImageGenerator.qml
        qml/ViewportPanel.qml
        qml/PopoutPreviewWindow.qml
        qml/ScopesPanel.qml
        qml/InspectorPanel.qml
        qml/KeyframeGraphPanel.qml
        qml/AudioMixerPanel.qml
        qml/TimelinePanel.qml
        qml/TimelineMarkers.qml
        qml/TimelineRenderBar.qml
        qml/MulticamView.qml
        qml/SourceMonitorBar.qml
        qml/SourceMonitorHeader.qml
        qml/MulticamDialog.qml
        qml/ReplaceClipDialog.qml
        qml/PasteAttributesDialog.qml
        qml/ShortcutsDialog.qml
        qml/ExportDialog.qml
        qml/ExportQueueDialog.qml
        qml/ExportTimelineDialog.qml
        qml/ImportTimelineDialog.qml
        qml/ExportOptionsPanel.qml
        qml/ExportShareCard.qml
        qml/ConvertDialog.qml
        qml/UpscaleDialog.qml
        qml/SequenceSettingsDialog.qml
        qml/SaveTemplateDialog.qml
        qml/AboutDialog.qml
)

target_link_libraries(cutpro_app
    PRIVATE
        cutpro::app_logic
)

cutpro_set_project_warnings(cutpro_app)
if(MSVC)
    # Qt's own headers trigger "unreachable code" inside the C++ that Qt generates from QML. The
    # hand-written code of the app is in `cutpro_app_logic`, which keeps this warning.
    target_compile_options(cutpro_app PRIVATE /wd4702)
endif()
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

# Install CutPro.exe + dynamic LGPL/MIT runtime DLLs (for CMake install, CPack portable ZIP, and Inno Setup)
install(TARGETS cutpro_app
    RUNTIME DESTINATION .
)

if(WIN32)
    # Non-Debug MSVC CRT runtime DLLs (Debug CRTs are not redistributable).
    if(NOT CMAKE_BUILD_TYPE STREQUAL "Debug")
        set(CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS_SKIP TRUE)
        set(CMAKE_INSTALL_DEBUG_LIBRARIES FALSE)
        include(InstallRequiredSystemLibraries)
        if(CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS)
            install(PROGRAMS ${CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS} DESTINATION .)
        endif()
    endif()

    # Deploy vcpkg runtime DLLs (FFmpeg LGPL, whisper, ggml, libvpl, libz), excluding test/build tools.
    if(CMAKE_BUILD_TYPE STREQUAL "Debug")
        set(_cutpro_vcpkg_bin_dir "${CMAKE_BINARY_DIR}/vcpkg_installed/${VCPKG_TARGET_TRIPLET}/debug/bin")
    else()
        set(_cutpro_vcpkg_bin_dir "${CMAKE_BINARY_DIR}/vcpkg_installed/${VCPKG_TARGET_TRIPLET}/bin")
    endif()

    install(CODE "
        set(_cutpro_dest \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}\")
        file(GLOB _cutpro_vcpkg_dlls \"${_cutpro_vcpkg_bin_dir}/*.dll\")
        foreach(_dll IN LISTS _cutpro_vcpkg_dlls)
            get_filename_component(_dll_name \"\${_dll}\" NAME)
            if(NOT _dll_name MATCHES \"^(gtest|gmock|pkgconf)\")
                file(INSTALL DESTINATION \"\${_cutpro_dest}\" TYPE SHARED_LIBRARY FILES \"\${_dll}\")
            endif()
        endforeach()
    ")

    if(CUTPRO_WINDEPLOYQT_EXECUTABLE)
        if(CMAKE_BUILD_TYPE STREQUAL "Debug")
            set(_cutpro_windeployqt_mode "--debug")
        else()
            set(_cutpro_windeployqt_mode "--release")
        endif()
        install(CODE "
            set(_cutpro_dest \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}\")
            set(_cutpro_exe \"\${_cutpro_dest}/CutPro.exe\")
            execute_process(
                COMMAND \"${CUTPRO_WINDEPLOYQT_EXECUTABLE}\"
                    ${_cutpro_windeployqt_mode}
                    --no-translations
                    --no-compiler-runtime
                    --qmldir \"${CMAKE_CURRENT_SOURCE_DIR}/qml\"
                    \"\${_cutpro_exe}\"
                RESULT_VARIABLE _cutpro_wdq_rc
            )
            if(NOT _cutpro_wdq_rc EQUAL 0)
                message(FATAL_ERROR \"windeployqt failed with exit code \${_cutpro_wdq_rc} for \${_cutpro_exe}\")
            endif()
        ")
    endif()
endif()
