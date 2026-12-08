# The runner's retry delay, shared by its Relay calls and its Relay socket.
add_library(faifocode_runner_backoff STATIC src/run/Backoff.cpp src/run/Backoff.h)
target_link_libraries(faifocode_runner_backoff PUBLIC Qt6::Core)
target_include_directories(faifocode_runner_backoff PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>"
)
faifocode_enable_warnings(faifocode_runner_backoff)

# faifocode-runner: the process on a build node. Identity, registration, pairing, access tokens
# and heartbeat; its keys live in its own state directory, never in an OS credential store.
add_library(faifocode_runner_app STATIC
    src/Environment.h
    src/ExitCode.h
    src/RunnerRules.cpp
    src/RunnerRules.h
    src/SystemEnvironment.cpp
    src/commands/CommandSupport.cpp
    src/commands/CommandSupport.h
    src/commands/Commands.h
    src/commands/ManageCommands.cpp
    src/commands/PairCommand.cpp
    src/commands/RegisterCommand.cpp
    src/flow/PairingFlow.cpp
    src/flow/PairingFlow.h
    src/flow/PendingPins.cpp
    src/flow/PendingPins.h
    src/relay/RelayClient.cpp
    src/relay/RelayClient.h
    src/relay/RelayLeaseCalls.cpp
    src/relay/RelayLeaseCalls.h
    src/run/AccessTokens.cpp
    src/run/AccessTokens.h
    src/state/AcceptedJobsFile.cpp
    src/state/AcceptedJobsFile.h
    src/state/JobJournalFile.cpp
    src/state/JobJournalFile.h
    src/state/PinTrust.cpp
    src/state/PinTrust.h
    src/state/RunnerState.cpp
    src/state/RunnerState.h
    src/state/StateDirectory.cpp
    src/state/StateDirectory.h
)
target_link_libraries(faifocode_runner_app
    PUBLIC Qt6::Core Qt6::Network faifocode_runner_backoff faifocode_runner_pairing
    faifocode_runner_protocol faifocode_runner_delivery faifocode_control_crypto_primitives
    PRIVATE faifocode_product_version OpenSSL::Crypto)
target_include_directories(faifocode_runner_app PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>"
)
# The same Relay selection as the daemon: only a Debug build with the remote demo reads
# FAIFOCODE_CONTROL_URL from the environment.
target_compile_definitions(faifocode_runner_app PRIVATE
    $<$<AND:$<BOOL:${FAIFOCODE_ENABLE_REMOTE_DEMO}>,$<CONFIG:Debug>>:FAIFOCODE_REMOTE_DEMO_AVAILABLE=1>
)
faifocode_enable_warnings(faifocode_runner_app)

# One job on the peer connection, as a state machine over interfaces: no socket, process or
# clock of its own.
add_library(faifocode_runner_session STATIC
    src/session/JobSession.h
    src/session/JobSessionChannel.cpp
    src/session/JobSessionOutput.cpp
    src/session/JobSessionResult.cpp
    src/session/JobSessionSpec.cpp
    src/session/JobSessionStop.cpp
    src/session/OutputBuffer.cpp
    src/session/OutputBuffer.h
    src/session/SessionPorts.h
)
target_link_libraries(faifocode_runner_session PUBLIC Qt6::Core faifocode_runner_protocol)
target_include_directories(faifocode_runner_session PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>"
)
faifocode_enable_warnings(faifocode_runner_session)

# The session's SnapshotReceiver over the state directory: partial packs, mirrors and
# workspaces, with disk and Git work on one worker thread.
add_library(faifocode_runner_snapshot_receiver STATIC
    src/snapshot/ReceiverChunks.cpp
    src/snapshot/ReceiverOffer.cpp
    src/snapshot/ReceiverStore.cpp
    src/snapshot/ReceiverStore.h
    src/snapshot/ReceiverWork.cpp
    src/snapshot/ReceiverWork.h
    src/snapshot/SnapshotStoreReceiver.h
)
target_link_libraries(faifocode_runner_snapshot_receiver
    PUBLIC Qt6::Core faifocode_runner_app faifocode_runner_session faifocode_runner_snapshot
    faifocode_runner_protocol)
faifocode_enable_warnings(faifocode_runner_snapshot_receiver)

# The runner's Relay socket and its peer connection to a desktop: pure logic over the
# interfaces in PeerPorts.h, plus the Qt and WebRTC adapters.
add_library(faifocode_runner_peer STATIC
    src/peer/PeerChannels.cpp
    src/peer/PeerChannels.h
    src/peer/PeerConnector.cpp
    src/peer/PeerConnector.h
    src/peer/PeerLog.cpp
    src/peer/PeerLog.h
    src/peer/PeerPorts.h
    src/peer/PeerSignals.cpp
    src/peer/PeerSignals.h
    src/peer/QtPeerClock.cpp
    src/peer/QtPeerClock.h
    src/peer/QtRelaySocket.cpp
    src/peer/QtRelaySocket.h
    src/peer/RelayLink.cpp
    src/peer/RelayLink.h
    src/peer/RelayWakeups.cpp
    src/peer/RelayWakeups.h
    src/peer/WebRtcTransport.cpp
    src/peer/WebRtcTransport.h
)
target_link_libraries(faifocode_runner_peer
    PUBLIC Qt6::Core Qt6::Network Qt6::WebSockets faifocode_runner_backoff faifocode_runner_pairing
    faifocode_runner_session faifocode_peer_link
    PRIVATE faifocode_control_crypto_primitives)
target_include_directories(faifocode_runner_peer PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>"
)
faifocode_enable_warnings(faifocode_runner_peer)

# Job delivery: acquire, lease, renewal and journal, as a state machine over interfaces like
# the session.
add_library(faifocode_runner_delivery STATIC
    src/delivery/DeliveryAcquire.cpp
    src/delivery/DeliveryLease.cpp
    src/delivery/DeliveryPorts.h
    src/delivery/DeliveryRecords.cpp
    src/delivery/DeliveryRecords.h
    src/delivery/JobDelivery.h
    src/delivery/GuardedAcceptedJobs.h
    src/delivery/JobSessionLink.cpp
    src/delivery/JobSessionLink.h
)
target_link_libraries(faifocode_runner_delivery
    PUBLIC Qt6::Core faifocode_runner_backoff faifocode_runner_session)
target_include_directories(faifocode_runner_delivery PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>"
)
faifocode_enable_warnings(faifocode_runner_delivery)

# Running a job's command under the job executor: launch plan, output, end, readiness and the
# cleanup of what a restart left, over interfaces; the executor's own client is the adapter below.
add_library(faifocode_runner_exec STATIC
    src/exec/ExecLog.cpp
    src/exec/ExecLog.h
    src/exec/ExecPorts.h
    src/exec/ExecutionPlan.cpp
    src/exec/ExecutionPlan.h
    src/exec/ExecutorCommandRunner.cpp
    src/exec/ExecutorCommandRunner.h
    src/exec/ExecutorDirectories.cpp
    src/exec/ExecutorDirectories.h
    src/exec/ExecutorReadiness.cpp
    src/exec/JobTmpDirectories.cpp
    src/exec/JobTmpDirectories.h
    src/exec/LinuxPolicy.cpp
    src/exec/LinuxPolicy.h
    src/exec/Readiness.h
)
target_link_libraries(faifocode_runner_exec PUBLIC Qt6::Core faifocode_runner_session)
target_include_directories(faifocode_runner_exec PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>"
)
faifocode_enable_warnings(faifocode_runner_exec)

if(TARGET faifocode_job_client)
    add_library(faifocode_runner_exec_native STATIC
        src/exec/NativeExecutor.cpp
        src/exec/NativeExecutor.h
    )
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        target_sources(faifocode_runner_exec_native PRIVATE
            src/exec/LinuxSystemHost.cpp
            src/exec/LinuxSystemHost.h
        )
    endif()
    target_link_libraries(faifocode_runner_exec_native PUBLIC faifocode_runner_exec
        PRIVATE faifocode_job_client)
    faifocode_enable_warnings(faifocode_runner_exec_native)
endif()

# `run`: the pieces wired into one event loop, and the command line that starts it.
add_library(faifocode_runner_run STATIC
    src/commands/Cli.cpp
    src/run/ClientRelayPort.cpp
    src/run/ClientRelayPort.h
    src/run/ExecutorCommandHost.cpp
    src/run/ExecutorCommandHost.h
    src/run/RelayQueue.cpp
    src/run/RelayQueue.h
    src/run/RunClocks.cpp
    src/run/RunClocks.h
    src/run/RunIdentity.cpp
    src/run/RunIdentity.h
    src/run/RunJobs.cpp
    src/run/RunJobs.h
    src/run/RunPorts.h
    src/run/RunnerAssembly.cpp
    src/run/RunnerAssembly.h
    src/run/RunnerLoop.cpp
    src/run/RunnerLoop.h
    src/run/RunnerLoopEvents.cpp
    src/run/WorkDirectory.cpp
    src/run/WorkDirectory.h
)
target_link_libraries(faifocode_runner_run
    PUBLIC Qt6::Core faifocode_runner_app faifocode_runner_delivery faifocode_runner_exec
    faifocode_runner_exec_native faifocode_runner_peer faifocode_runner_session
    faifocode_runner_snapshot_receiver
    PRIVATE faifocode_runner_pairing)
faifocode_enable_warnings(faifocode_runner_run)

add_executable(faifocode-runner src/main.cpp)
target_link_libraries(faifocode-runner PRIVATE faifocode_runner_run FaifoCodeCM::core)
faifocode_enable_warnings(faifocode-runner)

# Runners are Linux nodes; the macOS build exists for tests only and ships no runner.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    install(TARGETS faifocode-runner RUNTIME DESTINATION bin COMPONENT Runtime)
    include("${PROJECT_SOURCE_DIR}/packaging/linux/RuntimePlugins.cmake")
    qt_generate_deploy_app_script(TARGET faifocode-runner OUTPUT_SCRIPT faifocode_runner_deploy
        NO_TRANSLATIONS EXCLUDE_PLUGIN_TYPES platforms platformthemes styles
        EXCLUDE_PLUGINS qxcb qoffscreen ${faifocode_linux_excluded_runtime_plugins})
    install(SCRIPT "${faifocode_runner_deploy}" COMPONENT Runtime)

    # The runner package (packaging/linux/runner): the runner, the job executor it starts from
    # its own directory, and their Qt runtime, as the Runner component. Off by default, because
    # a plain `cmake --install` installs every component and the desktop package is one.
    option(FAIFOCODE_LINUX_RUNNER_PACKAGE "Install the Runner component for the runner package" OFF)
    if(FAIFOCODE_LINUX_RUNNER_PACKAGE)
        if(FAIFOCODE_LINUX_DESKTOP_PACKAGE)
            message(FATAL_ERROR "The runner package and the desktop package need separate builds")
        endif()
        if(NOT TARGET faifocode_job_executor)
            message(FATAL_ERROR "The runner package needs the job executor")
        endif()
        install(TARGETS faifocode-runner faifocode_job_executor RUNTIME DESTINATION bin
            COMPONENT Runner EXCLUDE_FROM_ALL)
        list(JOIN faifocode_linux_excluded_runtime_plugins " " faifocode_runner_excluded_plugins)
        # The built files, as qt_generate_deploy_app_script names them: the deploy tool reads
        # their dependencies and copies the libraries and plugins into the install prefix.
        qt_generate_deploy_script(TARGET faifocode-runner NAME faifocode_runner_package
            OUTPUT_SCRIPT faifocode_runner_package_deploy CONTENT "
qt_deploy_runtime_dependencies(
    EXECUTABLE \"$<TARGET_FILE:faifocode-runner>\"
    ADDITIONAL_EXECUTABLES \"$<TARGET_FILE:faifocode_job_executor>\"
    GENERATE_QT_CONF NO_TRANSLATIONS
    EXCLUDE_PLUGIN_TYPES platforms platformthemes styles
    EXCLUDE_PLUGINS qxcb qoffscreen ${faifocode_runner_excluded_plugins})
")
        install(SCRIPT "${faifocode_runner_package_deploy}" COMPONENT Runner EXCLUDE_FROM_ALL)
    endif()
endif()
