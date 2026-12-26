# Streaming PCM playback on the default output device (miniaudio). Used by the CLI and the
# desktop reader; the service itself never plays audio.
add_library(utts_audio_out STATIC src/player.cpp)
target_include_directories(utts_audio_out PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(utts_audio_out
    PUBLIC utts_common
    PRIVATE utts_miniaudio utts_build_flags Threads::Threads)
