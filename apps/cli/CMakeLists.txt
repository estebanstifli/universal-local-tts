# The CLI is a pure client: it links the IPC client and audio playback, never the engine.
add_executable(utts main.cpp)
target_link_libraries(utts PRIVATE utts_ipc utts_audio_out utts_mp3 utts_build_flags)
