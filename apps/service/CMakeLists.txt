add_executable(utts-service main.cpp)
target_link_libraries(utts-service PRIVATE
    utts_engine_audiocpp utts_core utts_api utts_ipc_server utts_rest utts_build_flags)
add_dependencies(utts-service utts_engine_runtime utts_catalog)
if(APPLE)
    # The engine library is looked for next to the program, where the build stages it, and in
    # the Frameworks folder of the application bundle, where scripts/package-macos.sh puts it.
    set_target_properties(utts-service PROPERTIES
        BUILD_WITH_INSTALL_RPATH ON INSTALL_RPATH "@executable_path;@executable_path/../Frameworks")
elseif(UNIX)
    # The engine library is looked for next to the program, where the build stages it and where
    # a package installs it, and not in the folder it was built in.
    set_target_properties(utts-service PROPERTIES BUILD_WITH_INSTALL_RPATH ON INSTALL_RPATH "$ORIGIN")
endif()
