include_guard(GLOBAL)

# Exercise the production daemon entry point with a synthetic store shared across
# fixture process restarts. This executable is never installed or bundled.
add_executable(faifocode_fixture_daemon
    "${PROJECT_SOURCE_DIR}/apps/daemon/src/main.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/FileCredentialBackend.cpp")
add_dependencies(faifocode_fixture_daemon faifocode_build_identity)
target_include_directories(faifocode_fixture_daemon PRIVATE
    "${PROJECT_BINARY_DIR}/apps/daemon/generated")
target_link_libraries(faifocode_fixture_daemon PRIVATE faifocode_daemon_core FaifoCodeCM::core)
faifocode_enable_warnings(faifocode_fixture_daemon)
