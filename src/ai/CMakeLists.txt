add_library(cutpro_ai STATIC
    ai_module.cpp
    runtime/app_data_path.cpp
    runtime/ephemeral_model_manager.cpp
    runtime/onnx_session_factory.cpp
    captions/audio_extractor_16k.cpp
    captions/word_level_aligner.cpp
    captions/whisper_cpp_backend.cpp
    captions/whisper_transcriber.cpp
    speech/speech_audio.cpp
    speech/narration.cpp
    translation/sentence_piece_model.cpp
    translation/marian_translator.cpp
    imaging/picture.cpp
    imaging/inpaint.cpp
    imaging/retouch.cpp
    imaging/cutout.cpp
    imaging/image_models.cpp
    imaging/image_generator.cpp
    imaging/image_pipeline.cpp
    segmentation/alpha_matte_cache.cpp
    segmentation/matting_backend.cpp
    segmentation/video_background_remover.cpp
    removal/object_removal_cache.cpp
    removal/video_object_remover.cpp
    tracking/motion_tracker.cpp
    analysis/scene_detector.cpp
    analysis/video_stabilizer.cpp
    analysis/face_tracker.cpp
    analysis/smart_video_analyzer.cpp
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
        cutpro::audio
    PRIVATE
        cutpro::ffmpeg
        cutpro::whisper
        cutpro::onnxruntime
        nlohmann_json::nlohmann_json
        ZLIB::ZLIB
)

# Text-to-speech uses the voices that come with the operating system
if(WIN32)
    target_sources(cutpro_ai PRIVATE speech/system_speech_synthesizer_winrt.cpp imaging/system_finders_winrt.cpp)
    target_link_libraries(cutpro_ai PRIVATE windowsapp)
else()
    target_sources(cutpro_ai PRIVATE speech/system_speech_synthesizer_none.cpp imaging/system_finders_none.cpp)
endif()

cutpro_set_project_warnings(cutpro_ai)
