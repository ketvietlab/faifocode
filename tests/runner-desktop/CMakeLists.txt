# The real faifocode-runner against the desktop daemon's real remote job parts, over a fake Relay
# and real WebRTC on this machine: plain jobs, and on-demand worktree setup. Linux with job
# containment, a Debug build with FAIFOCODE_ENABLE_REMOTE_DEMO=ON, and
# FAIFOCODE_RUN_RUNNER_DESKTOP_E2E=1; they skip otherwise.
# Label runner_desktop_e2e; not part of the fast set.
function(faifocode_add_runner_desktop_test name source)
    qt_add_executable(${name}
        DesktopEnd.cpp DesktopEnd.h
        RunnerDesktopRig.cpp RunnerDesktopRig.h
        ${source}
        RunnerProcess.cpp RunnerProcess.h
        SkippableJobClock.cpp SkippableJobClock.h
        "${PROJECT_SOURCE_DIR}/tests/daemon/cloud-privacy/MemoryCredentials.cpp")
    faifocode_enable_warnings(${name})
    target_include_directories(${name} PRIVATE "${PROJECT_SOURCE_DIR}/tests/daemon")
    target_link_libraries(${name} PRIVATE
        Qt6::Test faifocode_daemon_core faifocode_runner_fake_relay faifocode_runner_exec_native)
    target_compile_definitions(${name} PRIVATE
        FAIFOCODE_RUNNER_PATH="$<TARGET_FILE:faifocode-runner>"
        FAIFOCODE_JOB_EXECUTOR_PATH="$<TARGET_FILE:faifocode_job_executor>"
        FAIFOCODE_E2E_ROOT="${CMAKE_CURRENT_BINARY_DIR}/e2e"
        FAIFOCODE_PRODUCT_VERSION="${PROJECT_VERSION}")
    add_dependencies(${name} faifocode-runner faifocode_job_executor)
    add_test(NAME ${name} COMMAND ${name})
    set_tests_properties(${name} PROPERTIES
        LABELS runner_desktop_e2e TIMEOUT 300 RUN_SERIAL TRUE)
endfunction()

faifocode_add_runner_desktop_test(faifocode_runner_desktop_e2e_tests RunnerDesktopTest.cpp)
faifocode_add_runner_desktop_test(faifocode_runner_setup_e2e_tests RunnerSetupTest.cpp)
