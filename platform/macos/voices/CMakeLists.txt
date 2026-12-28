# The voices of the service as voices of macOS: a speech synthesis provider extension, which
# the system loads to speak with them (VoiceOver, Spoken Content, the say command, and every
# application that uses the system's speech).
#
# What it makes of the markup the system hands over is in a library of its own, which has
# nothing of macOS in it and is tested on every platform.
add_library(utts_macvoices_request STATIC src/speech_request.cpp)
target_include_directories(utts_macvoices_request PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_include_directories(utts_macvoices_request PRIVATE "${CMAKE_SOURCE_DIR}/platform/markup")
target_link_libraries(utts_macvoices_request PRIVATE utts_build_flags)
