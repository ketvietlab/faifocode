# The real faifocode-runner against the desktop daemon's real remote job parts, over a fake Relay
# and real WebRTC on this machine. Linux with job containment, a Debug build with
# FAIFOCODE_ENABLE_REMOTE_DEMO=ON, and FAIFOCODE_RUN_RUNNER_DESKTOP_E2E=1; it skips otherwise.
# Label runner_desktop_e2e; not part of the fast set.
qt_add_executable(faifocode_runner_desktop_e2e_tests
    DesktopEnd.cpp DesktopEnd.h
    RunnerDesktopRig.cpp RunnerDesktopRig.h
    RunnerDesktopTest.cpp
    RunnerProcess.cpp RunnerProcess.h
    SkippableJobClock.cpp SkippableJobClock.h
    "${PROJECT_SOURCE_DIR}/tests/daemon/cloud-privacy/MemoryCredentials.cpp")
faifocode_enable_warnings(faifocode_runner_desktop_e2e_tests)
target_include_directories(faifocode_runner_desktop_e2e_tests PRIVATE
    "${PROJECT_SOURCE_DIR}/tests/daemon")
target_link_libraries(faifocode_runner_desktop_e2e_tests PRIVATE
    Qt6::Test faifocode_daemon_core faifocode_runner_fake_relay faifocode_runner_exec_native)
target_compile_definitions(faifocode_runner_desktop_e2e_tests PRIVATE
    FAIFOCODE_RUNNER_PATH="$<TARGET_FILE:faifocode-runner>"
    FAIFOCODE_JOB_EXECUTOR_PATH="$<TARGET_FILE:faifocode_job_executor>"
    FAIFOCODE_E2E_ROOT="${CMAKE_CURRENT_BINARY_DIR}/e2e"
    FAIFOCODE_PRODUCT_VERSION="${PROJECT_VERSION}")
add_dependencies(faifocode_runner_desktop_e2e_tests faifocode-runner faifocode_job_executor)
add_test(NAME faifocode_runner_desktop_e2e_tests COMMAND faifocode_runner_desktop_e2e_tests)
set_tests_properties(faifocode_runner_desktop_e2e_tests PROPERTIES
    LABELS runner_desktop_e2e TIMEOUT 300 RUN_SERIAL TRUE)
