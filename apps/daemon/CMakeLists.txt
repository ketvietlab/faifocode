include("${PROJECT_SOURCE_DIR}/cmake/WebRtc.cmake")
include("${CMAKE_CURRENT_SOURCE_DIR}/sources.cmake")
add_library(faifocode_private_lessons STATIC
    src/memory/PrivateLessons.cpp
    src/memory/PrivateLessons.h
    src/memory/PrivateLessonsState.cpp
    src/memory/PrivateLessonsState.h
    src/memory/PrivateLessonRecall.cpp)
target_include_directories(faifocode_private_lessons PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>")
target_link_libraries(faifocode_private_lessons PUBLIC Qt6::Core Qt6::Sql)
faifocode_enable_warnings(faifocode_private_lessons)
add_library(faifocode_optional_context STATIC
    src/prefix_memory/OptionalContextBudget.cpp src/prefix_memory/OptionalContextBudget.h
    src/prefix_memory/OptionalContextJournal.cpp src/prefix_memory/OptionalContextJournal.h)
target_link_libraries(faifocode_optional_context PUBLIC Qt6::Core)
target_include_directories(faifocode_optional_context PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>")
faifocode_enable_warnings(faifocode_optional_context)
add_library(faifocode_daemon_core STATIC ${FAIFOCODE_DAEMON_CORE_SOURCES}
    src/providers/ClaudeCredentials.cpp src/providers/ClaudeCredentials.h
    src/providers/ClaudeAccountUsage.cpp src/providers/ClaudeAccountUsage.h
    src/providers/ClaudeKeychain.cpp)
target_sources(faifocode_daemon_core PRIVATE
    src/teams/TeamRiskPolicy.cpp src/teams/TeamRiskPolicy.h
    src/teams/TeamCoordinatorRiskPolicy.cpp
    src/teams/TeamCompletionPolicy.cpp src/teams/TeamCompletionPolicy.h
    src/teams/TeamRoutingEvidence.cpp src/teams/TeamRoutingEvidence.h
    src/runtime/SessionHostTeamRouting.cpp)
if(APPLE)
    target_sources(faifocode_daemon_core PRIVATE src/service/DaemonApplicationMac.mm)
    target_link_libraries(faifocode_daemon_core PRIVATE "-framework Security" "-framework CoreFoundation" "-framework Foundation" "-framework IOKit" "-framework SystemConfiguration" proc)
elseif(WIN32)
    # Suspend and resume notifications for scheduled runs.
    target_link_libraries(faifocode_daemon_core PRIVATE powrprof)
endif()
target_link_libraries(faifocode_daemon_core PUBLIC
    Qt6::Concurrent
    Qt6::Core
    Qt6::Gui
    Qt6::Network
    Qt6::WebSockets
    Qt6::Sql
    faifocode_private_lessons
    OpenSSL::Crypto
    faifocode_remote
    faifocode_team_language
    faifocode_control_crypto
    faifocode_tool_locations
    faifocode_runner_pairing
    faifocode_browser_tools
    faifocode_computer_tools
    faifocode_product_version
    faifocode_store_updates
    FaifoCodeCM::workspace_search
    LibDataChannel::LibDataChannelStatic
    faifocode_peer_link
    faifocode_daemon_runner_peer
    faifocode_optional_context
)
add_library(faifocode_daemon_runner_peer STATIC
    src/runner/peer/JobPeerSession.h src/runner/peer/JobPeerSessionJob.cpp
    src/runner/peer/JobPeerSessionLink.cpp src/runner/peer/JobPeerSessionOutput.cpp
    src/runner/peer/OutputIntake.cpp src/runner/peer/OutputIntake.h
    src/runner/peer/PeerLog.cpp src/runner/peer/PeerLog.h src/runner/peer/PeerPorts.h
    src/runner/peer/RemotePeerSessions.cpp src/runner/peer/RemotePeerSessions.h
    src/runner/peer/QtJobPeerClock.cpp src/runner/peer/QtJobPeerClock.h)
target_link_libraries(faifocode_daemon_runner_peer PUBLIC Qt6::Core faifocode_runner_protocol)
target_include_directories(faifocode_daemon_runner_peer PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>")
faifocode_enable_warnings(faifocode_daemon_runner_peer)
# Runner snapshot sync on the desktop: keys, preparation and the sender, on abstract ports.
add_library(faifocode_daemon_runner_sync STATIC
    src/runner/sync/PackCache.cpp src/runner/sync/PackCache.h
    src/runner/sync/SnapshotKeys.cpp src/runner/sync/SnapshotKeys.h
    src/runner/sync/SnapshotPreparation.cpp src/runner/sync/SnapshotPreparation.h
    src/runner/sync/SnapshotSender.cpp src/runner/sync/SnapshotSender.h
    src/runner/sync/SnapshotSyncPorts.h
    src/runner/sync/SnapshotWorker.cpp src/runner/sync/SnapshotWorker.h
    src/runner/sync/StoreRetention.cpp src/runner/sync/StoreRetention.h)
target_link_libraries(faifocode_daemon_runner_sync PUBLIC
    Qt6::Core OpenSSL::Crypto faifocode_control_crypto faifocode_control_crypto_primitives
    faifocode_runner_protocol faifocode_runner_snapshot)
target_include_directories(faifocode_daemon_runner_sync PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>")
faifocode_enable_warnings(faifocode_daemon_runner_sync)
# The output spool of remote jobs, on the task output store of faifocode_daemon_core.
add_library(faifocode_daemon_runner_output STATIC
    src/runner/output/TaskOutputSpool.cpp src/runner/output/TaskOutputSpool.h)
target_link_libraries(faifocode_daemon_runner_output
    PUBLIC Qt6::Core Qt6::Sql faifocode_daemon_runner_peer
    PRIVATE faifocode_daemon_core)
faifocode_enable_warnings(faifocode_daemon_runner_output)
target_include_directories(faifocode_daemon_core PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>"
    "$<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/modules/atlas/src>"
)
target_include_directories(faifocode_daemon_core PRIVATE
    "$<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/modules/ai/src>"
)
# CloudControlClient only honours a FAIFOCODE_CONTROL_URL environment variable behind this
# define, so a Debug daemon can reach the loopback Control API. Every other build uses the
# FAIFOCODE_CONTROL_URL cache entry compiled into FaifoCodeProductVersion.h.
target_compile_definitions(faifocode_daemon_core PUBLIC
    $<$<AND:$<BOOL:${FAIFOCODE_ENABLE_REMOTE_DEMO}>,$<CONFIG:Debug>>:FAIFOCODE_REMOTE_DEMO_AVAILABLE=1>
)
# The terminals of a Linux machine window (pty/1); HostShell does nothing elsewhere.
target_sources(faifocode_daemon_core PRIVATE
    src/terminal/HostShell.cpp src/terminal/HostShell.h
    src/terminal/TerminalHistory.cpp src/terminal/TerminalHistory.h
    src/terminal/TerminalHost.cpp src/terminal/TerminalHost.h
    src/terminal/TerminalSession.cpp src/terminal/TerminalSession.h
    src/terminal/TerminalStream.cpp src/terminal/TerminalStream.h)
target_sources(faifocode_daemon_core PRIVATE
    src/teams/TeamReviewPolicy.h src/teams/TeamReviewPolicy.cpp
    src/teams/TeamCoordinatorFindingResolutions.cpp)
faifocode_enable_warnings(faifocode_daemon_core)
# The desktop's peer links to runners: answers runner offers and carries the three channels.
add_library(faifocode_daemon_runner_link STATIC
    src/runner/link/LinkAdapters.cpp src/runner/link/LinkAdapters.h
    src/runner/link/LinkLog.cpp src/runner/link/LinkLog.h src/runner/link/LinkPorts.h
    src/runner/link/OfferCheck.cpp src/runner/link/OfferCheck.h
    src/runner/link/RunnerLinkState.h src/runner/link/RunnerLinks.cpp
    src/runner/link/RunnerLinks.h src/runner/link/RunnerLinksChannels.cpp)
target_link_libraries(faifocode_daemon_runner_link
    PUBLIC Qt6::Core faifocode_daemon_runner_peer faifocode_peer_link faifocode_runner_pairing
    faifocode_runner_protocol
    PRIVATE faifocode_control_crypto_primitives)
target_include_directories(faifocode_daemon_runner_link PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>")
faifocode_enable_warnings(faifocode_daemon_runner_link)
# Remote jobs on the running daemon: the records, peer sessions, runner links, snapshot sender
# and output spool on the real registry, Relay socket and pin store, and the entry of tasks
# started with runs_on.
target_sources(faifocode_daemon_core PRIVATE
    src/runner/remote/CoordinatorRecords.cpp src/runner/remote/CoordinatorRecords.h
    src/runner/remote/RelayCancels.cpp src/runner/remote/RelayCancels.h
    src/runner/remote/RelayMessages.cpp src/runner/remote/RelayMessages.h
    src/runner/remote/RemoteJobs.cpp src/runner/remote/RemoteJobs.h
    src/runner/remote/RemoteJobsLinks.cpp src/runner/remote/RemoteJobsRestore.cpp
    src/runner/remote/RemoteJobsService.cpp src/runner/remote/RemoteJobsService.h
    src/runner/remote/SnapshotPorts.cpp src/runner/remote/SnapshotPorts.h
    src/runner/remote/SnapshotStores.cpp src/runner/remote/SnapshotStores.h
    src/runner/remote/TaskSnapshots.cpp src/runner/remote/TaskSnapshots.h
    src/runner/entry/RemoteJobPort.h src/runner/entry/RemoteLiveTasks.h
    src/runner/entry/RemoteOutput.h
    src/runner/entry/RemoteJobEntry.cpp src/runner/entry/RemoteJobEntry.h
    src/runner/entry/RemoteSpec.cpp src/runner/entry/RemoteSpec.h
    src/runner/entry/RunsOnRequest.cpp src/runner/entry/RunsOnRequest.h)
target_link_libraries(faifocode_daemon_core PUBLIC
    faifocode_daemon_runner_sync faifocode_daemon_runner_link faifocode_daemon_runner_output
    FaifoCodeCM::core)
target_link_libraries(faifocode_daemon_core PRIVATE FaifoCodeCM::shell_integration)
# Supported provider CLI versions (ADR 0015).
set_source_files_properties(src/providers/compat/provider-compatibility.json
    PROPERTIES QT_RESOURCE_ALIAS "provider-compatibility.json")
qt_add_resources(faifocode_daemon_core "faifocode_daemon_compat"
    PREFIX "/faifocode/daemon"
    FILES src/providers/compat/provider-compatibility.json
)
# The Claude pairs a user's install is checked against.
set_source_files_properties(src/providers/claude/claude-pairs.json
    PROPERTIES QT_RESOURCE_ALIAS "claude-pairs.json")
qt_add_resources(faifocode_daemon_core "faifocode_daemon_claude_pairs"
    PREFIX "/faifocode/daemon"
    FILES src/providers/claude/claude-pairs.json
)

set(FAIFOCODE_BUILD_IDENTITY_HEADER "${CMAKE_CURRENT_BINARY_DIR}/generated/FaifoCodeBuildIdentity.h")
add_custom_target(faifocode_build_identity
    COMMAND "${CMAKE_COMMAND}" "-DSOURCE_DIR=${PROJECT_SOURCE_DIR}"
        "-DOUTPUT=${FAIFOCODE_BUILD_IDENTITY_HEADER}"
        -P "${PROJECT_SOURCE_DIR}/cmake/GenerateBuildIdentity.cmake"
    BYPRODUCTS "${FAIFOCODE_BUILD_IDENTITY_HEADER}"
    COMMENT "Recording the daemon's source revision"
    VERBATIM
)
add_executable(faifoengine src/main.cpp)
add_dependencies(faifoengine faifocode_build_identity)
target_include_directories(faifoengine PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_link_libraries(faifoengine PRIVATE faifocode_daemon_core FaifoCodeCM::core)
faifocode_enable_warnings(faifoengine)

if(APPLE OR WIN32 OR CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_subdirectory(src/runtime/executor)
    add_dependencies(faifoengine faifocode_job_executor)
    if(NOT APPLE OR NOT FAIFOCODE_BUILD_DESKTOP)
        install(TARGETS faifocode_job_executor RUNTIME DESTINATION bin COMPONENT Runtime)
    endif()
endif()

# Claude sidecar: FaifoCode's own JavaScript. Node itself is not copied; the daemon
# runs this tree with faifocode-browser's bundled node
# (Contents/Resources/faifocode-browser/bin/node) or a build-host node on PATH.
# Always staged: without it every Claude session fails with "Claude Agent SDK
# sidecar was not found".
#
# FaifoCode does not ship the Claude Agent SDK or Claude Code: users install them
# (docs/decisions/2026-12-25-claude-user-installed-pair.md). ON bundles them into a
# development build, which needs `npm ci` and the network unless
# FAIFOCODE_CLAUDE_SIDECAR_DIR points at a staged tree. Every packaging step refuses
# such a tree (packaging/CheckNoClaude.cmake).
option(FAIFOCODE_BUNDLE_CLAUDE
    "Bundle the Claude Agent SDK and Claude Code into a development build" OFF)
set(FAIFOCODE_CLAUDE_SIDECAR_DIR "" CACHE PATH
    "Prebuilt staged Claude sidecar to copy instead of running package-sidecar.mjs")

set(FAIFOCODE_CLAUDE_SIDECAR_SOURCE
    "${CMAKE_CURRENT_SOURCE_DIR}/providers/claude-sidecar")

if(FAIFOCODE_CLAUDE_SIDECAR_DIR)
    if(NOT FAIFOCODE_BUNDLE_CLAUDE
       AND EXISTS "${FAIFOCODE_CLAUDE_SIDECAR_DIR}/node_modules/@anthropic-ai")
        message(FATAL_ERROR
            "FAIFOCODE_CLAUDE_SIDECAR_DIR holds the Claude Agent SDK, which this build leaves out: "
            "${FAIFOCODE_CLAUDE_SIDECAR_DIR}. Set -DFAIFOCODE_BUNDLE_CLAUDE=ON for a development "
            "build, or clear FAIFOCODE_CLAUDE_SIDECAR_DIR.")
    endif()
    if(NOT EXISTS "${FAIFOCODE_CLAUDE_SIDECAR_DIR}/runtime.json"
       OR NOT EXISTS "${FAIFOCODE_CLAUDE_SIDECAR_DIR}/index.mjs"
       OR NOT EXISTS "${FAIFOCODE_CLAUDE_SIDECAR_DIR}/authentication.mjs"
       OR NOT EXISTS "${FAIFOCODE_CLAUDE_SIDECAR_DIR}/transcript.mjs"
       OR NOT EXISTS "${FAIFOCODE_CLAUDE_SIDECAR_DIR}/input.mjs"
       OR NOT EXISTS "${FAIFOCODE_CLAUDE_SIDECAR_DIR}/tasks.mjs"
       OR NOT EXISTS "${FAIFOCODE_CLAUDE_SIDECAR_DIR}/resume.mjs"
       OR NOT EXISTS "${FAIFOCODE_CLAUDE_SIDECAR_DIR}/session-delete.mjs")
        message(FATAL_ERROR
            "FAIFOCODE_CLAUDE_SIDECAR_DIR is missing runtime.json, index.mjs, transcript.mjs, input.mjs, tasks.mjs, resume.mjs or session-delete.mjs: ${FAIFOCODE_CLAUDE_SIDECAR_DIR}")
    endif()
    set(FAIFOCODE_CLAUDE_SIDECAR_STAGE "${FAIFOCODE_CLAUDE_SIDECAR_DIR}" CACHE INTERNAL
        "Staged Claude Agent SDK sidecar directory")
    set(faifocode_claude_sidecar_stamp "${FAIFOCODE_CLAUDE_SIDECAR_DIR}/runtime.json")
else()
    find_program(FAIFOCODE_NODE_EXECUTABLE node
        HINTS /opt/homebrew/bin /usr/local/bin
        DOC "Build-host Node.js used to run package-sidecar.mjs and package-runtime.mjs")
    if(NOT FAIFOCODE_NODE_EXECUTABLE)
        message(FATAL_ERROR
            "The Claude sidecar needs a build-host node to stage it, or FAIFOCODE_CLAUDE_SIDECAR_DIR "
            "pointing at a tree staged with apps/daemon/providers/claude-sidecar/package-sidecar.mjs")
    endif()
    # One stage and stamp per form, so that changing the option never reuses the other.
    if(FAIFOCODE_BUNDLE_CLAUDE)
        set(faifocode_claude_sidecar_form "bundled")
        set(faifocode_claude_sidecar_flags "")
    else()
        set(faifocode_claude_sidecar_form "own")
        set(faifocode_claude_sidecar_flags "--without-sdk")
    endif()
    set(FAIFOCODE_CLAUDE_SIDECAR_STAGE
        "${CMAKE_CURRENT_BINARY_DIR}/claude-sidecar-${faifocode_claude_sidecar_form}" CACHE INTERNAL
        "Staged Claude Agent SDK sidecar directory")
    set(faifocode_claude_sidecar_stamp
        "${CMAKE_CURRENT_BINARY_DIR}/claude-sidecar-${faifocode_claude_sidecar_form}.stamp")
    add_custom_command(
        OUTPUT "${faifocode_claude_sidecar_stamp}"
            "${FAIFOCODE_CLAUDE_SIDECAR_STAGE}/runtime.json"
        COMMAND "${FAIFOCODE_NODE_EXECUTABLE}"
            "${FAIFOCODE_CLAUDE_SIDECAR_SOURCE}/package-sidecar.mjs"
            --out "${FAIFOCODE_CLAUDE_SIDECAR_STAGE}" ${faifocode_claude_sidecar_flags}
        COMMAND "${CMAKE_COMMAND}" -E touch "${faifocode_claude_sidecar_stamp}"
        DEPENDS
            "${FAIFOCODE_CLAUDE_SIDECAR_SOURCE}/authentication.mjs"
            "${FAIFOCODE_CLAUDE_SIDECAR_SOURCE}/session-usage.mjs"
            "${FAIFOCODE_CLAUDE_SIDECAR_SOURCE}/package-sidecar.mjs"
            "${FAIFOCODE_CLAUDE_SIDECAR_SOURCE}/index.mjs"
            "${FAIFOCODE_CLAUDE_SIDECAR_SOURCE}/transcript.mjs"
            "${FAIFOCODE_CLAUDE_SIDECAR_SOURCE}/input.mjs"
            "${FAIFOCODE_CLAUDE_SIDECAR_SOURCE}/tasks.mjs"
            "${FAIFOCODE_CLAUDE_SIDECAR_SOURCE}/resume.mjs"
            "${FAIFOCODE_CLAUDE_SIDECAR_SOURCE}/review-guard.mjs"
            "${FAIFOCODE_CLAUDE_SIDECAR_SOURCE}/background-policy.mjs"
            "${FAIFOCODE_CLAUDE_SIDECAR_SOURCE}/process-barrier.mjs"
            "${FAIFOCODE_CLAUDE_SIDECAR_SOURCE}/compaction.mjs"
            "${FAIFOCODE_CLAUDE_SIDECAR_SOURCE}/session-delete.mjs"
            "${FAIFOCODE_CLAUDE_SIDECAR_SOURCE}/package.json"
            "${FAIFOCODE_CLAUDE_SIDECAR_SOURCE}/package-lock.json"
        COMMENT "Staging Claude sidecar"
        VERBATIM
    )
endif()
add_custom_target(faifocode_stage_claude_sidecar ALL
    DEPENDS "${faifocode_claude_sidecar_stamp}")
add_dependencies(faifoengine faifocode_stage_claude_sidecar)
# The copy beside faifoengine is made when it links: changing the option must relink it.
target_compile_definitions(faifoengine PRIVATE
    FAIFOCODE_BUNDLE_CLAUDE=$<BOOL:${FAIFOCODE_BUNDLE_CLAUDE}>)

if(APPLE)
    set(faifocode_copy_claude_sidecar
        COMMAND /bin/cp -R "${FAIFOCODE_CLAUDE_SIDECAR_STAGE}"
            "$<TARGET_FILE_DIR:faifoengine>/claude-sidecar")
else()
    set(faifocode_copy_claude_sidecar
        COMMAND "${CMAKE_COMMAND}" -E copy_directory
            "${FAIFOCODE_CLAUDE_SIDECAR_STAGE}"
            "$<TARGET_FILE_DIR:faifoengine>/claude-sidecar")
endif()
add_custom_command(TARGET faifoengine POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E rm -rf
        "$<TARGET_FILE_DIR:faifoengine>/claude-sidecar"
    ${faifocode_copy_claude_sidecar}
    COMMENT "Copying Claude sidecar next to faifoengine"
    VERBATIM
)

if(NOT APPLE OR NOT FAIFOCODE_BUILD_DESKTOP)
    install(TARGETS faifoengine RUNTIME DESTINATION bin COMPONENT Runtime)
    # Replace the folder: an SDK that an earlier install left there must not stay.
    install(CODE "file(REMOVE_RECURSE
        \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/lib/faifocode/claude-sidecar\")"
        COMPONENT Runtime)
    install(DIRECTORY "${FAIFOCODE_CLAUDE_SIDECAR_STAGE}/"
        DESTINATION lib/faifocode/claude-sidecar USE_SOURCE_PERMISSIONS COMPONENT Runtime)
    install(DIRECTORY "${PROJECT_SOURCE_DIR}/assets/agent-skills"
        DESTINATION lib/faifocode COMPONENT Runtime)
endif()

# `faifoctl probe`: connection measurements of a relay endpoint; Qt Core, Network and WebSockets.
add_library(faifocode_relay_probe STATIC
    src/probe/HttpProbe.cpp src/probe/HttpProbe.h
    src/probe/ProbeCommand.cpp src/probe/ProbeCommand.h
    src/probe/ProbeOptions.cpp src/probe/ProbeOptions.h
    src/probe/ProbeRunner.cpp src/probe/ProbeRunner.h
    src/probe/ProbeSample.cpp src/probe/ProbeSample.h
    src/probe/ProbeSummary.cpp src/probe/ProbeSummary.h
    src/probe/WebSocketProbe.cpp src/probe/WebSocketProbe.h)
target_link_libraries(faifocode_relay_probe PUBLIC
    Qt6::Core Qt6::Concurrent Qt6::Network Qt6::WebSockets)
target_include_directories(faifocode_relay_probe PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src/probe>")
faifocode_enable_warnings(faifocode_relay_probe)

add_library(faifocode_qrcodegen STATIC
    "${PROJECT_SOURCE_DIR}/third_party/qrcodegen/qrcodegen.cpp")
target_include_directories(faifocode_qrcodegen SYSTEM PUBLIC
    "${PROJECT_SOURCE_DIR}/third_party/qrcodegen")
set_target_properties(faifocode_qrcodegen PROPERTIES AUTOMOC OFF)

add_executable(faifoctl src/cli/main.cpp src/cli/PairingTerminalQr.cpp)
target_link_libraries(faifoctl PRIVATE
    faifocode_remote faifocode_relay_probe FaifoCodeCM::core faifocode_qrcodegen)
faifocode_enable_warnings(faifoctl)
install(TARGETS faifoctl RUNTIME DESTINATION bin COMPONENT Runtime)

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    include("${PROJECT_SOURCE_DIR}/packaging/linux/RuntimePlugins.cmake")
    # Qt 6.11 adds the default QPA plugins even when their type is excluded.
    qt_generate_deploy_app_script(TARGET faifoengine OUTPUT_SCRIPT faifocode_daemon_deploy
        NO_TRANSLATIONS EXCLUDE_PLUGIN_TYPES platforms platformthemes styles
        EXCLUDE_PLUGINS qxcb qoffscreen ${faifocode_linux_excluded_runtime_plugins})
    install(SCRIPT "${faifocode_daemon_deploy}" COMPONENT Runtime)
    qt_generate_deploy_app_script(TARGET faifoctl OUTPUT_SCRIPT faifocode_ctl_deploy
        NO_TRANSLATIONS EXCLUDE_PLUGIN_TYPES platforms platformthemes styles
        EXCLUDE_PLUGINS qxcb qoffscreen ${faifocode_linux_excluded_runtime_plugins})
    install(SCRIPT "${faifocode_ctl_deploy}" COMPONENT Runtime)
    qt_generate_deploy_app_script(TARGET faifocode_job_executor OUTPUT_SCRIPT faifocode_job_deploy
        NO_TRANSLATIONS EXCLUDE_PLUGIN_TYPES platforms platformthemes styles
        EXCLUDE_PLUGINS qxcb qoffscreen ${faifocode_linux_excluded_runtime_plugins})
    install(SCRIPT "${faifocode_job_deploy}" COMPONENT Runtime)
    install(FILES "${PROJECT_SOURCE_DIR}/packaging/linux/faifoengine.service"
        DESTINATION share/systemd/user COMPONENT Runtime)
    include("${PROJECT_SOURCE_DIR}/packaging/linux/BrowserRuntime.cmake")
endif()
