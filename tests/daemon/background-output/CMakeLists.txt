cmake_minimum_required(VERSION 3.24)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(FaifoCodeBackgroundOutputTests LANGUAGES CXX)
    enable_testing()
    find_package(Qt6 6.11 REQUIRED COMPONENTS Core Network Sql Test)
endif()



set(CMAKE_AUTOMOC ON)
set(CMAKE_CXX_STANDARD 20)
set(FAIFOCODE_BACKGROUND_OUTPUT_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../..")
if((APPLE OR CMAKE_SYSTEM_NAME STREQUAL "Linux") AND NOT TARGET faifocode_job_executor)
    add_subdirectory("${FAIFOCODE_BACKGROUND_OUTPUT_ROOT}/apps/daemon/src/runtime/executor" executor)
endif()
add_executable(faifocode_background_output_tests
    ../BackgroundTaskOutputTest.cpp
    "${FAIFOCODE_BACKGROUND_OUTPUT_ROOT}/apps/daemon/src/storage/BackgroundTaskOutput.cpp"
)
target_include_directories(faifocode_background_output_tests PRIVATE
    "${FAIFOCODE_BACKGROUND_OUTPUT_ROOT}/apps/daemon/src"
)
target_link_libraries(faifocode_background_output_tests PRIVATE Qt6::Core Qt6::Sql Qt6::Test)
if(COMMAND faifocode_enable_warnings)
    faifocode_enable_warnings(faifocode_background_output_tests)
endif()
add_test(NAME faifocode_background_output_tests COMMAND faifocode_background_output_tests)

add_executable(faifocode_background_output_gap_tests
    ../BackgroundTaskOutputGapTest.cpp
    "${FAIFOCODE_BACKGROUND_OUTPUT_ROOT}/apps/daemon/src/storage/BackgroundTaskOutput.cpp"
)
target_include_directories(faifocode_background_output_gap_tests PRIVATE
    "${FAIFOCODE_BACKGROUND_OUTPUT_ROOT}/apps/daemon/src"
)
target_link_libraries(faifocode_background_output_gap_tests PRIVATE Qt6::Core Qt6::Sql Qt6::Test)
if(COMMAND faifocode_enable_warnings)
    faifocode_enable_warnings(faifocode_background_output_gap_tests)
endif()
add_test(NAME faifocode_background_output_gap_tests COMMAND faifocode_background_output_gap_tests)

add_executable(faifocode_background_ledger_tests
    ../BackgroundTaskLedgerTest.cpp
    "${FAIFOCODE_BACKGROUND_OUTPUT_ROOT}/apps/daemon/src/storage/BackgroundTaskLedger.cpp"
    "${FAIFOCODE_BACKGROUND_OUTPUT_ROOT}/apps/daemon/src/storage/BackgroundTaskTransitions.cpp"
    "${FAIFOCODE_BACKGROUND_OUTPUT_ROOT}/apps/daemon/src/storage/BackgroundTaskEffects.cpp"
    "${FAIFOCODE_BACKGROUND_OUTPUT_ROOT}/apps/daemon/src/storage/RemoteJobRows.cpp"
    "${FAIFOCODE_BACKGROUND_OUTPUT_ROOT}/apps/daemon/src/runner/jobs/RemoteJobLabels.cpp"
    "${FAIFOCODE_BACKGROUND_OUTPUT_ROOT}/apps/daemon/src/storage/BackgroundTaskDelivery.cpp"
    "${FAIFOCODE_BACKGROUND_OUTPUT_ROOT}/apps/daemon/src/storage/BackgroundTaskWakeQueue.cpp"
    "${FAIFOCODE_BACKGROUND_OUTPUT_ROOT}/apps/daemon/src/storage/BackgroundTaskNotices.cpp"
    "${FAIFOCODE_BACKGROUND_OUTPUT_ROOT}/apps/daemon/src/storage/BackgroundTaskQuota.cpp"
    "${FAIFOCODE_BACKGROUND_OUTPUT_ROOT}/apps/daemon/src/storage/BackgroundTaskList.cpp"
    "${FAIFOCODE_BACKGROUND_OUTPUT_ROOT}/apps/daemon/src/storage/BackgroundTaskFingerprint.cpp"
    "${FAIFOCODE_BACKGROUND_OUTPUT_ROOT}/apps/daemon/src/storage/BackgroundTaskRetention.cpp"
    "${FAIFOCODE_BACKGROUND_OUTPUT_ROOT}/apps/daemon/src/storage/BackgroundTaskExecutors.cpp"
    "${FAIFOCODE_BACKGROUND_OUTPUT_ROOT}/apps/daemon/src/storage/BackgroundTaskChildren.cpp"
    "${FAIFOCODE_BACKGROUND_OUTPUT_ROOT}/apps/daemon/src/storage/BackgroundTaskAgentLinks.cpp"
)
target_include_directories(faifocode_background_ledger_tests PRIVATE
    "${FAIFOCODE_BACKGROUND_OUTPUT_ROOT}/apps/daemon/src"
)
target_link_libraries(faifocode_background_ledger_tests PRIVATE Qt6::Core Qt6::Sql Qt6::Test)
if(COMMAND faifocode_enable_warnings)
    faifocode_enable_warnings(faifocode_background_ledger_tests)
endif()
add_test(NAME faifocode_background_ledger_tests COMMAND faifocode_background_ledger_tests)

add_executable(faifocode_managed_task_spec_tests
    ../ManagedTaskSpecTest.cpp
    "${FAIFOCODE_BACKGROUND_OUTPUT_ROOT}/apps/daemon/src/storage/BackgroundTaskFingerprint.cpp"
    "${FAIFOCODE_BACKGROUND_OUTPUT_ROOT}/apps/daemon/src/runtime/ManagedTaskSpec.cpp"
    "${FAIFOCODE_BACKGROUND_OUTPUT_ROOT}/apps/daemon/src/runner/entry/RunsOnRequest.cpp"
    "${FAIFOCODE_BACKGROUND_OUTPUT_ROOT}/apps/daemon/src/runner/jobs/RemoteJobLabels.cpp")
target_include_directories(faifocode_managed_task_spec_tests PRIVATE
    "${FAIFOCODE_BACKGROUND_OUTPUT_ROOT}/apps/daemon/src")
target_link_libraries(faifocode_managed_task_spec_tests PRIVATE Qt6::Core Qt6::Sql Qt6::Test)
add_test(NAME faifocode_managed_task_spec_tests COMMAND faifocode_managed_task_spec_tests)

if(APPLE)
    add_executable(faifocode_native_job_workload ../NativeJobWorkload.cpp)
    add_executable(faifocode_native_job_executor_tests
        ../NativeJobExecutorTest.cpp
        "${FAIFOCODE_BACKGROUND_OUTPUT_ROOT}/apps/daemon/src/runtime/executor/NativeJobControlAddress.cpp"
        "${FAIFOCODE_BACKGROUND_OUTPUT_ROOT}/apps/daemon/src/runtime/executor/NativeJobLease.cpp"
        "${FAIFOCODE_BACKGROUND_OUTPUT_ROOT}/apps/daemon/src/runtime/executor/NativeProcessIdentity.cpp"
        "${FAIFOCODE_BACKGROUND_OUTPUT_ROOT}/apps/daemon/src/runtime/executor/NativeJobClient.cpp"
        "${FAIFOCODE_BACKGROUND_OUTPUT_ROOT}/apps/daemon/src/runtime/executor/NativeJobRecovery.cpp"
    )
    target_include_directories(faifocode_native_job_executor_tests PRIVATE
        "${FAIFOCODE_BACKGROUND_OUTPUT_ROOT}/apps/daemon/src")
    target_link_libraries(faifocode_native_job_executor_tests PRIVATE Qt6::Core Qt6::Network Qt6::Test proc)
    target_compile_definitions(faifocode_native_job_executor_tests PRIVATE
        FAIFOCODE_JOB_EXECUTOR_PATH="$<TARGET_FILE:faifocode_job_executor>"
        FAIFOCODE_JOB_WORKLOAD_PATH="$<TARGET_FILE:faifocode_native_job_workload>")
    add_dependencies(faifocode_native_job_executor_tests faifocode_job_executor faifocode_native_job_workload)
    add_test(NAME faifocode_native_job_executor_tests COMMAND faifocode_native_job_executor_tests)
    add_executable(faifocode_managed_task_runtime_tests
        ../ManagedTaskRuntimeTest.cpp
        "${FAIFOCODE_BACKGROUND_OUTPUT_ROOT}/apps/daemon/src/runtime/executor/NativeJobControlAddress.cpp"
        "${FAIFOCODE_BACKGROUND_OUTPUT_ROOT}/apps/daemon/src/runtime/executor/NativeJobLease.cpp"
        "${FAIFOCODE_BACKGROUND_OUTPUT_ROOT}/apps/daemon/src/runtime/ManagedTaskRuntime.cpp"
        "${FAIFOCODE_BACKGROUND_OUTPUT_ROOT}/apps/daemon/src/runtime/ManagedTaskGitHub.cpp"
        "${FAIFOCODE_BACKGROUND_OUTPUT_ROOT}/apps/daemon/src/runtime/ManagedTaskProcesses.cpp"
        "${FAIFOCODE_BACKGROUND_OUTPUT_ROOT}/apps/daemon/src/runtime/ManagedTaskOutput.cpp"
        "${FAIFOCODE_BACKGROUND_OUTPUT_ROOT}/apps/daemon/src/runtime/executor/NativeJobClient.cpp"
        "${FAIFOCODE_BACKGROUND_OUTPUT_ROOT}/apps/daemon/src/runtime/executor/NativeJobRecovery.cpp"
        "${FAIFOCODE_BACKGROUND_OUTPUT_ROOT}/apps/daemon/src/runtime/executor/NativeProcessIdentity.cpp"
        "${FAIFOCODE_BACKGROUND_OUTPUT_ROOT}/apps/daemon/src/storage/BackgroundTaskLedger.cpp"
        "${FAIFOCODE_BACKGROUND_OUTPUT_ROOT}/apps/daemon/src/storage/BackgroundTaskTransitions.cpp"
        "${FAIFOCODE_BACKGROUND_OUTPUT_ROOT}/apps/daemon/src/storage/BackgroundTaskEffects.cpp"
        "${FAIFOCODE_BACKGROUND_OUTPUT_ROOT}/apps/daemon/src/storage/RemoteJobRows.cpp"
        "${FAIFOCODE_BACKGROUND_OUTPUT_ROOT}/apps/daemon/src/runner/jobs/RemoteJobLabels.cpp"
        "${FAIFOCODE_BACKGROUND_OUTPUT_ROOT}/apps/daemon/src/storage/BackgroundTaskDelivery.cpp"
        "${FAIFOCODE_BACKGROUND_OUTPUT_ROOT}/apps/daemon/src/storage/BackgroundTaskWakeQueue.cpp"
        "${FAIFOCODE_BACKGROUND_OUTPUT_ROOT}/apps/daemon/src/storage/BackgroundTaskNotices.cpp"
        "${FAIFOCODE_BACKGROUND_OUTPUT_ROOT}/apps/daemon/src/storage/BackgroundTaskFingerprint.cpp"
    "${FAIFOCODE_BACKGROUND_OUTPUT_ROOT}/apps/daemon/src/storage/BackgroundTaskRetention.cpp"
    "${FAIFOCODE_BACKGROUND_OUTPUT_ROOT}/apps/daemon/src/storage/BackgroundTaskExecutors.cpp"
        "${FAIFOCODE_BACKGROUND_OUTPUT_ROOT}/apps/daemon/src/storage/BackgroundTaskChildren.cpp"
        "${FAIFOCODE_BACKGROUND_OUTPUT_ROOT}/apps/daemon/src/storage/BackgroundTaskAgentLinks.cpp"
        "${FAIFOCODE_BACKGROUND_OUTPUT_ROOT}/apps/daemon/src/storage/BackgroundTaskQuota.cpp"
        "${FAIFOCODE_BACKGROUND_OUTPUT_ROOT}/apps/daemon/src/storage/BackgroundTaskList.cpp"
        "${FAIFOCODE_BACKGROUND_OUTPUT_ROOT}/apps/daemon/src/storage/BackgroundTaskOutput.cpp"
        "${FAIFOCODE_BACKGROUND_OUTPUT_ROOT}/core/src/core/PathLinks.cpp")
    target_include_directories(faifocode_managed_task_runtime_tests PRIVATE
        "${FAIFOCODE_BACKGROUND_OUTPUT_ROOT}/apps/daemon/src"
        "${FAIFOCODE_BACKGROUND_OUTPUT_ROOT}/core/src")
    target_link_libraries(faifocode_managed_task_runtime_tests PRIVATE Qt6::Core Qt6::Network Qt6::Sql Qt6::Test proc)
    target_compile_definitions(faifocode_managed_task_runtime_tests PRIVATE
        FAIFOCODE_JOB_EXECUTOR_PATH="$<TARGET_FILE:faifocode_job_executor>")
    add_dependencies(faifocode_managed_task_runtime_tests faifocode_job_executor)
    add_test(NAME faifocode_managed_task_runtime_tests COMMAND faifocode_managed_task_runtime_tests)
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT TARGET faifocode_linux_job_executor_tests)
    get_target_property(faifocode_ledger_fixture_sources faifocode_background_ledger_tests SOURCES)
    list(REMOVE_ITEM faifocode_ledger_fixture_sources ../BackgroundTaskLedgerTest.cpp)
    add_executable(faifocode_linux_job_executor_tests
        ../LinuxJobExecutorTest.cpp
        ${faifocode_ledger_fixture_sources}
        "${FAIFOCODE_BACKGROUND_OUTPUT_ROOT}/apps/daemon/src/storage/BackgroundTaskOutput.cpp"
        "${FAIFOCODE_BACKGROUND_OUTPUT_ROOT}/apps/daemon/src/runtime/ManagedTaskRuntime.cpp"
        "${FAIFOCODE_BACKGROUND_OUTPUT_ROOT}/apps/daemon/src/runtime/ManagedTaskGitHub.cpp"
        "${FAIFOCODE_BACKGROUND_OUTPUT_ROOT}/apps/daemon/src/runtime/ManagedTaskProcesses.cpp"
        "${FAIFOCODE_BACKGROUND_OUTPUT_ROOT}/apps/daemon/src/runtime/ManagedTaskOutput.cpp"
        "${FAIFOCODE_BACKGROUND_OUTPUT_ROOT}/apps/daemon/src/runtime/executor/NativeJobClient.cpp"
        "${FAIFOCODE_BACKGROUND_OUTPUT_ROOT}/apps/daemon/src/runtime/executor/NativeJobRecovery.cpp"
        "${FAIFOCODE_BACKGROUND_OUTPUT_ROOT}/apps/daemon/src/runtime/executor/NativeJobControlAddress.cpp"
        "${FAIFOCODE_BACKGROUND_OUTPUT_ROOT}/apps/daemon/src/runtime/executor/NativeJobLease.cpp"
        "${FAIFOCODE_BACKGROUND_OUTPUT_ROOT}/apps/daemon/src/runtime/executor/NativeProcessIdentity.cpp"
        "${FAIFOCODE_BACKGROUND_OUTPUT_ROOT}/apps/daemon/src/runtime/executor/LinuxJobContainment.cpp"
        "${FAIFOCODE_BACKGROUND_OUTPUT_ROOT}/core/src/core/PathLinks.cpp")
    target_include_directories(faifocode_linux_job_executor_tests PRIVATE
        "${FAIFOCODE_BACKGROUND_OUTPUT_ROOT}/apps/daemon/src"
        "${FAIFOCODE_BACKGROUND_OUTPUT_ROOT}/core/src")
    target_link_libraries(faifocode_linux_job_executor_tests PRIVATE
        Qt6::Core Qt6::Network Qt6::Sql Qt6::Test)
    target_compile_definitions(faifocode_linux_job_executor_tests PRIVATE
        FAIFOCODE_JOB_EXECUTOR_PATH="$<TARGET_FILE:faifocode_job_executor>")
    add_dependencies(faifocode_linux_job_executor_tests faifocode_job_executor)
    add_test(NAME faifocode_linux_job_executor_tests COMMAND faifocode_linux_job_executor_tests)
endif()


# Windows: the executor, its job objects and the runtime, inside the FaifoCode build.
if(WIN32 AND TARGET faifocode_daemon_core AND TARGET faifocode_job_client)
    set(faifocode_executor_sources
        "${FAIFOCODE_BACKGROUND_OUTPUT_ROOT}/apps/daemon/src/runtime/executor")
    add_executable(faifocode_native_job_windows_fixture
        ../NativeJobWindowsFixture.cpp
        "${faifocode_executor_sources}/NativeJobSupervisor.cpp"
        "${faifocode_executor_sources}/NativeJobExecution.cpp"
        "${faifocode_executor_sources}/NativeJobLaunchGateWindows.cpp"
        "${faifocode_executor_sources}/NativeJobSupervisionWindows.cpp"
        "${faifocode_executor_sources}/NativeJobCommandWindows.cpp"
        "${FAIFOCODE_BACKGROUND_OUTPUT_ROOT}/apps/daemon/src/providers/WindowsScriptLaunch.cpp")
    target_link_libraries(faifocode_native_job_windows_fixture PRIVATE
        faifocode_job_client faifocode_tool_locations)
    add_executable(faifocode_native_job_windows_tests ../NativeJobWindowsTest.cpp)
    target_link_libraries(faifocode_native_job_windows_tests PRIVATE faifocode_daemon_core Qt6::Test)
    target_compile_definitions(faifocode_native_job_windows_tests PRIVATE
        FAIFOCODE_JOB_EXECUTOR_PATH="$<TARGET_FILE:faifocode_job_executor>"
        FAIFOCODE_JOB_FIXTURE_PATH="$<TARGET_FILE:faifocode_native_job_windows_fixture>")
    add_dependencies(faifocode_native_job_windows_tests
        faifocode_job_executor faifocode_native_job_windows_fixture)
    add_test(NAME faifocode_native_job_windows_tests COMMAND faifocode_native_job_windows_tests)

    add_executable(faifocode_managed_task_runtime_tests ../ManagedTaskRuntimeTest.cpp)
    target_link_libraries(faifocode_managed_task_runtime_tests PRIVATE
        faifocode_daemon_core faifocode_job_client Qt6::Test)
    target_compile_definitions(faifocode_managed_task_runtime_tests PRIVATE
        FAIFOCODE_JOB_EXECUTOR_PATH="$<TARGET_FILE:faifocode_job_executor>")
    add_dependencies(faifocode_managed_task_runtime_tests
        faifocode_job_executor faifocode_task_command_fixture)
    add_test(NAME faifocode_managed_task_runtime_tests COMMAND faifocode_managed_task_runtime_tests)
endif()

# Area label inside the FaifoCode build (cmake/TestLabels.cmake); a standalone build has none.
if(COMMAND faifocode_label_tests)
    faifocode_label_tests(daemon)
endif()
