# Streaming PCM playback on the default output device (miniaudio), used by the CLI and the
# desktop reader, and recording from the default microphone, used by the reader to add a voice.
# The service itself never plays or records audio.
add_library(utts_audio_out STATIC src/player.cpp src/recorder.cpp)
target_include_directories(utts_audio_out PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(utts_audio_out
    PUBLIC utts_common
    PRIVATE utts_miniaudio utts_build_flags Threads::Threads)
