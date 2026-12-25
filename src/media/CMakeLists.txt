add_library(cutpro_media STATIC
    ffmpeg_info.cpp
    probe/media_prober.cpp
    decode/frame_shrink.cpp
    decode/video_decoder.cpp
    decode/decoder_pool.cpp
    cache/frame_cache.cpp
    cache/thumbnail_cache.cpp
    cache/waveform_peak_builder.cpp
    proxy/proxy_disk_cache.cpp
    proxy/proxy_generator.cpp
    proxy/media_source_resolver.cpp
    analysis/auto_color_analyzer.cpp
    analysis/color_match_analyzer.cpp
)
add_library(cutpro::media ALIAS cutpro_media)

target_include_directories(cutpro_media
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_link_libraries(cutpro_media
    PUBLIC
        cutpro::core
    PRIVATE
        cutpro::ffmpeg
)

cutpro_set_project_warnings(cutpro_media)
