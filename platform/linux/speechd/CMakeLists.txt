# sd_utts: the output module that makes the service's voices Speech Dispatcher voices, and with
# that the voices of Orca, of Firefox's speech and of spd-say.
#
# The protocol is in a library of its own, which has nothing of Linux in it and is tested on
# every platform; the program is built where Speech Dispatcher exists.
add_library(utts_speechd_module STATIC src/module.cpp src/ssml.cpp)
target_include_directories(utts_speechd_module PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_include_directories(utts_speechd_module PRIVATE "${CMAKE_SOURCE_DIR}/platform/markup")
find_package(Threads REQUIRED)
target_link_libraries(utts_speechd_module PUBLIC Threads::Threads PRIVATE utts_build_flags)

if(UNIX AND NOT APPLE)
    add_executable(sd_utts src/main.cpp)
    target_link_libraries(sd_utts PRIVATE utts_speechd_module utts_client_static utts_build_flags)
endif()
