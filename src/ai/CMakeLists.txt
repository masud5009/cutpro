add_library(cutpro_ai STATIC
    ai_module.cpp
    runtime/ephemeral_model_manager.cpp
    runtime/onnx_session_factory.cpp
    captions/audio_extractor_16k.cpp
    captions/word_level_aligner.cpp
    captions/whisper_cpp_backend.cpp
    captions/whisper_transcriber.cpp
    segmentation/alpha_matte_cache.cpp
    segmentation/matting_backend.cpp
    segmentation/video_background_remover.cpp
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
        ZLIB::ZLIB
)

cutpro_set_project_warnings(cutpro_ai)
