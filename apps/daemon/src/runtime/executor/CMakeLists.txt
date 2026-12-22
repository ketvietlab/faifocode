add_executable(faifocode_job_executor
    NativeJobControlAddress.cpp
    NativeJobExecutorMain.cpp
    NativeJobSupervisor.cpp
    NativeJobExecution.cpp
    NativeJobLease.cpp
    ../../storage/BackgroundTaskOutput.cpp
)
target_include_directories(faifocode_job_executor PRIVATE ../..)
target_link_libraries(faifocode_job_executor PRIVATE Qt6::Core Qt6::Network Qt6::Sql)
if(WIN32)
    target_sources(faifocode_job_executor PRIVATE
        NativeJobWindows.cpp
        NativeProcessIdentityWindows.cpp
        NativeJobLaunchGateWindows.cpp
        NativeJobSupervisionWindows.cpp
        NativeJobCommandWindows.cpp
        ../../providers/WindowsScriptLaunch.cpp
    )
    target_link_libraries(faifocode_job_executor PRIVATE faifocode_tool_locations advapi32)
else()
    target_sources(faifocode_job_executor PRIVATE
        NativeJobLaunchGate.cpp
        LinuxJobContainment.cpp
        LinuxJobIsolation.cpp
        LinuxJobSupervision.cpp
        NativeProcessIdentity.cpp
    )
endif()
if(APPLE)
    target_sources(faifocode_job_executor PRIVATE ../../service/DaemonApplicationMac.mm)
    target_link_libraries(faifocode_job_executor PRIVATE proc "-framework Foundation")
endif()
if(COMMAND faifocode_enable_warnings)
    faifocode_enable_warnings(faifocode_job_executor)
endif()

# The client side of the executor, for processes other than the daemon that start and stop jobs
# through it. The daemon builds these sources itself.
add_library(faifocode_job_client STATIC
    NativeJobClient.cpp
    NativeJobRecovery.cpp
    NativeJobLease.cpp
    NativeJobControlAddress.cpp
    ../../storage/BackgroundTaskOutput.cpp
)
if(WIN32)
    target_sources(faifocode_job_client PRIVATE
        NativeJobWindows.cpp
        NativeProcessIdentityWindows.cpp
        ../../platform/ProcessTree.cpp
    )
    target_link_libraries(faifocode_job_client PUBLIC advapi32)
else()
    target_sources(faifocode_job_client PRIVATE
        LinuxJobContainment.cpp
        NativeProcessIdentity.cpp
    )
endif()
target_include_directories(faifocode_job_client PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/../..>"
)
target_link_libraries(faifocode_job_client PUBLIC Qt6::Core Qt6::Network Qt6::Sql)
if(APPLE)
    target_link_libraries(faifocode_job_client PUBLIC proc)
endif()
if(COMMAND faifocode_enable_warnings)
    faifocode_enable_warnings(faifocode_job_client)
endif()
