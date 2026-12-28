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

if(APPLE)
    # The extension itself: an adapter between the system's speech and the service, which it
    # reaches through the client SDK. It has no main() of its own: the system's NSExtensionMain
    # starts it. scripts/package-macos.sh puts it in the application as a bundle
    # (Contents/PlugIns/UniversalTTSVoices.appex) and signs it with its sandbox.
    add_executable(utts_voices_extension src/extension.mm)
    set_target_properties(utts_voices_extension PROPERTIES OUTPUT_NAME UniversalTTSVoices)
    target_compile_options(utts_voices_extension PRIVATE -fobjc-arc -fapplication-extension)
    target_link_options(utts_voices_extension PRIVATE -fapplication-extension "LINKER:-e,_NSExtensionMain")
    target_link_libraries(utts_voices_extension PRIVATE utts_macvoices_request utts_client_static utts_ipc utts_build_flags
        "-framework Foundation" "-framework AVFAudio" "-framework AudioToolbox")
endif()
