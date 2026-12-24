add_library(cutpro_audio STATIC
    audio_module.cpp
    miniaudio_impl.cpp
    analysis/audio_file_tools.cpp
    analysis/beat_detector.cpp
    analysis/loudness.cpp
    analysis/sound_sync.cpp
    dsp/biquad_eq.cpp
    dsp/clip_voice_chain.cpp
    dsp/dynamics_processor.cpp
    dsp/fft.cpp
    dsp/level_meter.cpp
    dsp/pitch_shifter.cpp
    dsp/spectral_denoiser.cpp
    dsp/voice_separator.cpp
    dsp/wsola_time_stretcher.cpp
    engine/lock_free_pcm_ring_buffer.cpp
    engine/master_audio_clock.cpp
    engine/audio_prefetch_worker.cpp
    engine/audio_file_player.cpp
    engine/audio_output_device.cpp
    engine/voice_recorder.cpp
    library/sound_library.cpp
    library/synth.cpp
    mixer/audio_clip_decoder.cpp
    mixer/multi_track_mixer.cpp
)
add_library(cutpro::audio ALIAS cutpro_audio)

target_include_directories(cutpro_audio
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(cutpro_audio
    PUBLIC
        cutpro::core
        cutpro::media
    PRIVATE
        cutpro::ffmpeg
        cutpro::miniaudio
)

if(WIN32)
    target_link_libraries(cutpro_audio PRIVATE Bcrypt Ole32)
endif()

cutpro_set_project_warnings(cutpro_audio)
