# macOS only: what stands between the sandboxed voice extension and the service. See main.cpp.
add_executable(utts-voices-relay main.cpp)
target_link_libraries(utts-voices-relay PRIVATE utts_ipc utts_build_flags)
