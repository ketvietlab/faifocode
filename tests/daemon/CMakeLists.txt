include("${CMAKE_CURRENT_LIST_DIR}/credential-store/FixtureDaemon.cmake")

# Tests whose provider fixtures are `#!/usr/bin/env python3` scripts launched by path
# (FakeCodex.h, FakeClaude.h, FakeCursor.h, FakeCopilot*.h, FakeAntigravity.h,
# FakeGrok.h). Windows
# cannot execute those directly, so there each fixture is an .exe copy of
# faifocode_script_launcher that runs "<fixture>.py" with the Python interpreter (ScriptFixture.h). The label lets ctest select them.
if(WIN32)
    find_package(Python3 COMPONENTS Interpreter)
    if(Python3_Interpreter_FOUND)
        qt_add_executable(faifocode_script_launcher ScriptLauncher.cpp)
        target_compile_definitions(faifocode_script_launcher PRIVATE
            UNICODE _UNICODE FAIFOCODE_SCRIPT_INTERPRETER="${Python3_EXECUTABLE}")
        set_target_properties(faifocode_script_launcher PROPERTIES WIN32_EXECUTABLE FALSE)
        # Every test that writes a fixture needs the path (ScriptFixture.h), also those outside
        # faifocode_add_daemon_test.
        add_compile_definitions(FAIFOCODE_SCRIPT_LAUNCHER="$<TARGET_FILE:faifocode_script_launcher>")
    endif()
    # The command that managed process jobs run in place of /bin/sh, sleep and printf (TaskCommands.h).
    qt_add_executable(faifocode_task_command_fixture TaskCommandFixture.cpp)
    set_target_properties(faifocode_task_command_fixture PROPERTIES WIN32_EXECUTABLE FALSE)
    add_compile_definitions(FAIFOCODE_TASK_COMMAND="$<TARGET_FILE:faifocode_task_command_fixture>")
endif()
set(FAIFOCODE_WINDOWS_SCRIPT_FIXTURE_TESTS
    faifocode_context_harness_tests
    faifocode_idle_compaction_tests
    faifocode_read_marker_tests
    faifocode_leader_context_budget_tests
    faifocode_worktree_setup_host_tests
    faifocode_worktree_setup_team_tests
    faifocode_provider_deletion_tests
    faifocode_daemon_worktree_context_tests
    faifocode_daemon_context_relay_tests
    faifocode_acp_worktree_switch_tests
    faifocode_daemon_worktree_activity_tests
    faifocode_daemon_claude_worktree_tests
    faifocode_claude_pair_tests
    faifocode_daemon_lifecycle_tests
    faifocode_turn_acceptance_tests
    faifocode_daemon_claude_adapter_tests
    faifocode_computer_tool_launch_tests
    faifocode_computer_provider_integration_tests
    faifocode_daemon_cursor_adapter_tests
    faifocode_provider_skill_policy_tests
    faifocode_daemon_session_fork_tests
    faifocode_agent_messaging_tests
    faifocode_agent_urgent_delivery_tests
    faifocode_team_routing_tools_tests
    faifocode_team_finding_routing_tests
    faifocode_team_task_tests
    faifocode_team_task_git_tests
    faifocode_team_agent_tools_tests
    faifocode_team_flow_tests
    faifocode_team_title_tests
    faifocode_team_reply_tests
    faifocode_team_review_tests
    faifocode_team_lane_tests
    faifocode_team_budget_tests
    faifocode_team_merge_tests
    faifocode_team_done_tests
    faifocode_team_storage_tests
    faifocode_team_deletion_tests
    faifocode_team_refresh_worktrees_tests
    faifocode_worktree_removal_host_tests
    faifocode_work_report_tests
    faifocode_awaiting_reply_tests
    faifocode_turn_review_tests
    faifocode_provider_compatibility_tests
    faifocode_daemon_schedule_host_tests
    faifocode_claude_credentials_tests
    faifocode_daemon_upgrade_tests
    faifocode_daemon_store_update_hold_tests
    faifocode_async_question_lifetime_tests
    faifocode_session_host_reply_lifetime_tests
    faifocode_relay_attachment_host_tests
    faifocode_session_preparation_host_tests
    faifocode_relay_preparation_host_tests
    faifocode_codex_session_isolation_tests
    faifocode_headless_daemon_tests
    faifocode_managed_task_host_tests
    faifocode_managed_task_continue_tests
    faifocode_managed_task_fork_tests
    faifocode_managed_task_ipc_tests
    faifocode_approval_question_tests
    faifocode_codex_approvals_tests
    faifocode_managed_task_origin_host_tests
    faifocode_managed_task_remote_host_tests
    faifocode_managed_task_remote_jobs_tests
    faifocode_browser_provider_integration_tests
    faifocode_browser_tab_host_tests
    faifocode_daemon_copilot_adapter_tests
    faifocode_daemon_grok_adapter_tests
    faifocode_daemon_antigravity_adapter_tests
    faifocode_daemon_copilot_tools_tests
    faifocode_codex_executable_update_tests
    faifocode_team_protocol_tests
    faifocode_team_leader_checkout_tests
    faifocode_daemon_retired_provider_tests
    faifocode_team_provider_switch_tests
    faifocode_team_agent_tasks_tests
    faifocode_team_review_place_tests
    faifocode_team_decision_tests
    faifocode_team_context_reset_tests
    faifocode_manual_compaction_tests
    faifocode_team_language_tests
    faifocode_team_repository_tests
    faifocode_team_branch_name_tests
    faifocode_team_attribution_tests
    faifocode_team_remote_tests
    faifocode_team_remote_cloud_tests
    faifocode_tag_catalog_tests
    faifocode_desktop_daemon_client_tests
    faifocode_desktop_transcript_window_tests
    faifocode_conversation_attention_daemon_tests
    faifocode_desktop_session_discovery_tests
    faifocode_provider_transcript_tests
    faifocode_team_transcript_contract_tests)

function(faifocode_add_daemon_test target source)
    qt_add_executable(${target} ${source})
    faifocode_enable_warnings(${target})
    target_link_libraries(${target} PRIVATE Qt6::Test faifocode_daemon_core)
    add_test(NAME ${target} COMMAND ${target})
    if(WIN32 AND target IN_LIST FAIFOCODE_WINDOWS_SCRIPT_FIXTURE_TESTS)
        set_tests_properties(${target} PROPERTIES LABELS "windows-script-fixture")
        if(TARGET faifocode_script_launcher)
            add_dependencies(${target} faifocode_script_launcher)
        else()
            set_tests_properties(${target} PROPERTIES DISABLED TRUE)
        endif()
    endif()
    set_tests_properties(${target} PROPERTIES ENVIRONMENT
        "FAIFOCODE_DISABLE_DAEMON_AUTOSTART=1;FAIFOCODE_BROWSER_TOOLS_CONFIG=${CMAKE_CURRENT_BINARY_DIR}/${target}-browser-tools.json;FAIFOCODE_COMPUTER_TOOLS_CONFIG=${CMAKE_CURRENT_BINARY_DIR}/${target}-computer-tools.json;FAIFOCODE_COMPUTER_DIR=${CMAKE_CURRENT_BINARY_DIR}/${target}-computer")
endfunction()

if(UNIX)
    qt_add_executable(faifocode_private_lessons_tests PrivateLessonsTest.cpp)
    target_link_libraries(faifocode_private_lessons_tests PRIVATE Qt6::Test faifocode_private_lessons)
    faifocode_enable_warnings(faifocode_private_lessons_tests)
    add_test(NAME faifocode_private_lessons_tests COMMAND faifocode_private_lessons_tests)
endif()

faifocode_add_daemon_test(faifocode_sidebar_repository_junction_tests
    SidebarRepositoryJunctionTest.cpp)
target_include_directories(faifocode_sidebar_repository_junction_tests PRIVATE
    "${PROJECT_SOURCE_DIR}/core/tests")

qt_add_executable(faifocode_daemon_client_upgrade_policy_tests DaemonClientUpgradePolicyTest.cpp)
target_link_libraries(faifocode_daemon_client_upgrade_policy_tests PRIVATE Qt6::Test faifocode_remote)
target_compile_definitions(faifocode_daemon_client_upgrade_policy_tests PRIVATE
    FAIFOCODE_EXPECT_AUTO_UPGRADE=$<BOOL:${FAIFOCODE_AUTO_UPGRADE_DAEMON}>)
faifocode_enable_warnings(faifocode_daemon_client_upgrade_policy_tests)
add_test(NAME faifocode_daemon_client_upgrade_policy_tests
    COMMAND faifocode_daemon_client_upgrade_policy_tests)

qt_add_executable(faifocode_daemon_client_reconnect_tests DaemonClientReconnectTest.cpp)
target_link_libraries(faifocode_daemon_client_reconnect_tests PRIVATE Qt6::Test faifocode_remote)
faifocode_enable_warnings(faifocode_daemon_client_reconnect_tests)
add_test(NAME faifocode_daemon_client_reconnect_tests COMMAND faifocode_daemon_client_reconnect_tests)
set_tests_properties(faifocode_daemon_client_reconnect_tests PROPERTIES TIMEOUT 120)

qt_add_executable(faifocode_machine_backend_tests MachineBackendTest.cpp)
target_link_libraries(faifocode_machine_backend_tests PRIVATE Qt6::Test faifocode_remote)
faifocode_enable_warnings(faifocode_machine_backend_tests)
add_test(NAME faifocode_machine_backend_tests COMMAND faifocode_machine_backend_tests)

qt_add_executable(faifocode_attachment_quote_tests AttachmentQuoteTest.cpp)
target_link_libraries(faifocode_attachment_quote_tests PRIVATE Qt6::Test faifocode_remote)
faifocode_enable_warnings(faifocode_attachment_quote_tests)
add_test(NAME faifocode_attachment_quote_tests COMMAND faifocode_attachment_quote_tests)

faifocode_add_daemon_test(faifocode_headless_daemon_tests HeadlessDaemonTest.cpp)
target_compile_definitions(faifocode_headless_daemon_tests PRIVATE
    FAIFOCODE_TEST_DAEMON="$<TARGET_FILE:faifocode_fixture_daemon>" FAIFOCODE_TEST_CTL="$<TARGET_FILE:faifoctl>")
add_dependencies(faifocode_headless_daemon_tests faifocode_fixture_daemon faifoctl)
if(UNIX)
    find_package(Python3 COMPONENTS Interpreter)
    if(Python3_Interpreter_FOUND)
        add_test(NAME faifocode_pairing_terminal_qr_tests
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_LIST_DIR}/PairingTerminalQrTest.py"
                "$<TARGET_FILE:faifoctl>")
    endif()
endif()
if(WIN32)
    # The Python test above needs a Unix pseudo-terminal; this one reads a console screen buffer.
    qt_add_executable(faifocode_pairing_terminal_qr_tests PairingTerminalQrWindowsTest.cpp
        "${PROJECT_SOURCE_DIR}/apps/daemon/src/cli/PairingTerminalQr.cpp")
    target_include_directories(faifocode_pairing_terminal_qr_tests PRIVATE
        "${PROJECT_SOURCE_DIR}/apps/daemon/src/cli")
    target_link_libraries(faifocode_pairing_terminal_qr_tests PRIVATE
        Qt6::Test faifocode_qrcodegen)
    faifocode_enable_warnings(faifocode_pairing_terminal_qr_tests)
    add_test(NAME faifocode_pairing_terminal_qr_tests
        COMMAND faifocode_pairing_terminal_qr_tests)
endif()
faifocode_add_daemon_test(faifocode_device_authorization_tests DeviceAuthorizationTest.cpp)
faifocode_add_daemon_test(faifocode_owner_workspace_files_tests OwnerWorkspaceFilesTest.cpp)
target_include_directories(faifocode_owner_workspace_files_tests PRIVATE "${PROJECT_SOURCE_DIR}/core/tests")
faifocode_add_daemon_test(faifocode_owner_workspace_watch_tests OwnerWorkspaceWatchTest.cpp)
target_include_directories(faifocode_owner_workspace_watch_tests PRIVATE "${PROJECT_SOURCE_DIR}/core/tests")
faifocode_add_daemon_test(faifocode_owner_atlas_bundles_tests OwnerAtlasBundlesTest.cpp)
target_include_directories(faifocode_owner_atlas_bundles_tests PRIVATE "${PROJECT_SOURCE_DIR}/core/tests")
faifocode_add_daemon_test(faifocode_owner_workspace_search_tests OwnerWorkspaceSearchTest.cpp)
target_include_directories(faifocode_owner_workspace_search_tests PRIVATE "${PROJECT_SOURCE_DIR}/core/tests")
faifocode_add_daemon_test(faifocode_owner_git_actions_tests OwnerGitActionsTest.cpp)
faifocode_add_daemon_test(faifocode_owner_workspace_git_queue_tests OwnerWorkspaceGitQueueTest.cpp)
faifocode_add_daemon_test(faifocode_owner_worktree_lookup_tests OwnerWorktreeLookupTest.cpp)
faifocode_add_daemon_test(faifocode_unread_git_commands_tests UnreadGitCommandsTest.cpp)
target_link_libraries(faifocode_unread_git_commands_tests PRIVATE faifocode_remote)
faifocode_add_daemon_test(faifocode_late_file_changes_tests LateFileChangesTest.cpp)
target_link_libraries(faifocode_late_file_changes_tests PRIVATE faifocode_remote)
faifocode_add_daemon_test(faifocode_sent_clock_tests SentClockTest.cpp)
target_link_libraries(faifocode_sent_clock_tests PRIVATE faifocode_remote)
# Its `git` fixture is a shell script.
if(NOT WIN32)
    faifocode_add_daemon_test(faifocode_machine_git_refresh_tests MachineGitRefreshTest.cpp)
    target_link_libraries(faifocode_machine_git_refresh_tests PRIVATE
        faifocode_remote FaifoCodeCM::git)
endif()
# The terminals of a Linux machine window (pty/1); the second one starts real shells.
faifocode_add_daemon_test(faifocode_terminal_history_tests TerminalHistoryTest.cpp)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    faifocode_add_daemon_test(faifocode_machine_terminal_tests MachineTerminalTest.cpp)
endif()
faifocode_add_daemon_test(faifocode_atlas_access_tests AtlasAccessTest.cpp)
target_sources(faifocode_device_authorization_tests PRIVATE cloud-privacy/MemoryCredentials.cpp)
target_sources(faifocode_atlas_access_tests PRIVATE cloud-privacy/MemoryCredentials.cpp)
faifocode_add_daemon_test(faifocode_remote_control_client_tests RemoteControlClientTest.cpp)
target_sources(faifocode_remote_control_client_tests PRIVATE cloud-privacy/MemoryCredentials.cpp)
target_link_libraries(faifocode_remote_control_client_tests PRIVATE faifocode_remote_control)
faifocode_add_daemon_test(faifocode_remote_stalled_transport_tests RemoteStalledTransportTest.cpp)
target_sources(faifocode_remote_stalled_transport_tests PRIVATE cloud-privacy/MemoryCredentials.cpp)
target_link_libraries(faifocode_remote_stalled_transport_tests PRIVATE faifocode_remote_control)
faifocode_add_daemon_test(faifocode_remote_event_feed_tests RelayEventFeedTest.cpp)
faifocode_add_daemon_test(faifocode_remote_event_stream_tests RelayEventStreamTest.cpp)
target_link_libraries(faifocode_remote_event_stream_tests PRIVATE faifocode_remote_control)
target_sources(faifocode_remote_event_feed_tests PRIVATE cloud-privacy/MemoryCredentials.cpp)
target_link_libraries(faifocode_remote_event_feed_tests PRIVATE faifocode_remote_control)
faifocode_add_daemon_test(faifocode_remote_control_projection_tests RemoteControlProjectionTest.cpp)
target_sources(faifocode_remote_control_projection_tests PRIVATE cloud-privacy/MemoryCredentials.cpp)
target_link_libraries(faifocode_remote_control_projection_tests PRIVATE faifocode_remote_control)
faifocode_add_daemon_test(faifocode_remote_relay_backend_tests RemoteRelayBackendTest.cpp)
target_sources(faifocode_remote_relay_backend_tests PRIVATE cloud-privacy/MemoryCredentials.cpp)
target_link_libraries(faifocode_remote_relay_backend_tests PRIVATE faifocode_remote_control)

# ADR 0124 release trust and installer state machine; no provider traffic.
qt_add_executable(faifocode_daemon_release_tests DaemonReleaseTest.cpp)
target_link_libraries(faifocode_daemon_release_tests PRIVATE Qt6::Test faifocode_remote_ssh)
faifocode_enable_warnings(faifocode_daemon_release_tests)
add_test(NAME faifocode_daemon_release_tests COMMAND faifocode_daemon_release_tests)
include(${CMAKE_CURRENT_SOURCE_DIR}/SshInstallTransactionTest.cmake)

qt_add_executable(faifocode_remote_ssh_tunnel_tests SshTunnelTest.cpp)
faifocode_enable_warnings(faifocode_remote_ssh_tunnel_tests)
target_link_libraries(faifocode_remote_ssh_tunnel_tests PRIVATE Qt6::Test faifocode_remote_ssh)
add_test(NAME faifocode_remote_ssh_tunnel_tests COMMAND faifocode_remote_ssh_tunnel_tests)

qt_add_executable(faifocode_remote_known_hosts_tests KnownHostsFileTest.cpp)
faifocode_enable_warnings(faifocode_remote_known_hosts_tests)
target_link_libraries(faifocode_remote_known_hosts_tests PRIVATE Qt6::Test faifocode_remote_ssh)
add_test(NAME faifocode_remote_known_hosts_tests COMMAND faifocode_remote_known_hosts_tests)

qt_add_executable(faifocode_remote_ssh_backend_tests SshMachineBackendTest.cpp)
faifocode_enable_warnings(faifocode_remote_ssh_backend_tests)
target_link_libraries(faifocode_remote_ssh_backend_tests PRIVATE Qt6::Test faifocode_remote_ssh_backend)
add_test(NAME faifocode_remote_ssh_backend_tests COMMAND faifocode_remote_ssh_backend_tests)

# ADR 0119 over SSH with a real faifoengine behind a loopback sshd and FakeCodex.
qt_add_executable(faifocode_remote_ssh_daemon_integration_tests SshDaemonIntegrationTest.cpp)
faifocode_enable_warnings(faifocode_remote_ssh_daemon_integration_tests)
target_link_libraries(faifocode_remote_ssh_daemon_integration_tests PRIVATE
    Qt6::Test faifocode_remote_ssh_backend)
target_compile_definitions(faifocode_remote_ssh_daemon_integration_tests PRIVATE
    FAIFOCODE_TEST_DAEMON="$<TARGET_FILE:faifocode_fixture_daemon>")
add_dependencies(faifocode_remote_ssh_daemon_integration_tests faifocode_fixture_daemon)
add_test(NAME faifocode_remote_ssh_daemon_integration_tests
    COMMAND faifocode_remote_ssh_daemon_integration_tests)

# A test that dies under ctest leaves no sshd or daemon holding its output.
if(NOT WIN32)
    qt_add_executable(faifocode_ssh_fixture_tests SshFixtureTest.cpp)
    faifocode_enable_warnings(faifocode_ssh_fixture_tests)
    target_include_directories(faifocode_ssh_fixture_tests PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/tests)
    target_link_libraries(faifocode_ssh_fixture_tests PRIVATE Qt6::Test faifocode_remote_ssh)
    target_compile_definitions(faifocode_ssh_fixture_tests PRIVATE
        FAIFOCODE_TEST_CTEST="${CMAKE_CTEST_COMMAND}"
        FAIFOCODE_TEST_DAEMON="$<TARGET_FILE:faifocode_fixture_daemon>")
    add_dependencies(faifocode_ssh_fixture_tests faifocode_fixture_daemon)
    add_test(NAME faifocode_ssh_fixture_tests COMMAND faifocode_ssh_fixture_tests)
endif()

faifocode_add_daemon_test(faifocode_atlas_live_runtime_tests AtlasLiveRuntimeTest.cpp)
faifocode_add_daemon_test(faifocode_atlas_live_tunnel_tests AtlasLiveTunnelTest.cpp)
faifocode_add_daemon_test(faifocode_provider_catalog_cache_tests ProviderCatalogCacheTest.cpp)
faifocode_add_daemon_test(faifocode_pull_request_facts_tests PullRequestFactsTest.cpp)
faifocode_add_daemon_test(faifocode_copilot_cli_tests CopilotCliTest.cpp)
target_compile_definitions(faifocode_copilot_cli_tests PRIVATE
    FAIFOCODE_TEST_DAEMON="$<TARGET_FILE:faifocode_fixture_daemon>")
add_dependencies(faifocode_copilot_cli_tests faifocode_fixture_daemon)
faifocode_add_daemon_test(faifocode_daemon_protocol_tests DaemonProtocolTest.cpp)
if(APPLE)
    # Each event delivery drains an autorelease pool; QCoreApplication on macOS never does.
    faifocode_add_daemon_test(faifocode_daemon_autorelease_pool_tests DaemonAutoreleasePoolTest.cpp)
    target_sources(faifocode_daemon_autorelease_pool_tests PRIVATE
        AutoreleaseProbe.mm AutoreleaseProbe.h)
    target_link_libraries(faifocode_daemon_autorelease_pool_tests PRIVATE "-framework Foundation")
endif()
faifocode_add_daemon_test(faifocode_schedule_rule_tests ScheduleRuleTest.cpp)
faifocode_add_daemon_test(faifocode_schedule_protocol_tests ScheduleProtocolTest.cpp)
faifocode_add_daemon_test(faifocode_schedule_runner_tests ScheduleRunnerTest.cpp)
faifocode_add_daemon_test(faifocode_schedule_wake_tests ScheduleWakeTest.cpp)
faifocode_add_daemon_test(faifocode_daemon_media_preview_tests McpMediaPreviewTest.cpp)
faifocode_add_daemon_test(faifocode_context_harness_tests ContextHarnessTest.cpp)
faifocode_add_daemon_test(faifocode_provider_deletion_tests ProviderDeletionTest.cpp)
if(UNIX)
    faifocode_add_daemon_test(faifocode_repository_facts_tests RepositoryFactsTest.cpp)
endif()

faifocode_add_daemon_test(faifocode_daemon_worktree_context_tests DaemonWorktreeContextTest.cpp)
target_include_directories(faifocode_daemon_worktree_context_tests PRIVATE
    "${PROJECT_SOURCE_DIR}/core/tests")
faifocode_add_daemon_test(faifocode_acp_worktree_switch_tests AcpWorktreeSwitchTest.cpp)
faifocode_add_daemon_test(faifocode_daemon_worktree_activity_tests DaemonWorktreeActivityTest.cpp)
faifocode_add_daemon_test(faifocode_daemon_claude_worktree_tests ClaudeWorktreeTest.cpp)
faifocode_add_daemon_test(faifocode_daemon_context_relay_tests WorktreeContextRelayTest.cpp)
# Link in-memory credential symbols before the static core; never use the OS key store.
target_sources(faifocode_daemon_context_relay_tests PRIVATE cloud-privacy/MemoryCredentials.cpp)
faifocode_add_daemon_test(faifocode_cloud_trust_lifecycle_tests cloud-privacy/CloudTrustLifecycleTest.cpp)
target_sources(faifocode_cloud_trust_lifecycle_tests PRIVATE cloud-privacy/MemoryCredentials.cpp)
faifocode_add_daemon_test(faifocode_sender_key_cache_tests cloud-privacy/SenderKeyCacheTest.cpp)
target_sources(faifocode_sender_key_cache_tests PRIVATE cloud-privacy/MemoryCredentials.cpp)
faifocode_add_daemon_test(faifocode_daemon_cloud_privacy_tests cloud-privacy/CloudPrivacyTest.cpp)
target_sources(faifocode_daemon_cloud_privacy_tests PRIVATE cloud-privacy/MemoryCredentials.cpp)
faifocode_add_daemon_test(faifocode_readable_names_tests cloud-privacy/ReadableNamesTest.cpp)
target_sources(faifocode_readable_names_tests PRIVATE cloud-privacy/MemoryCredentials.cpp)
faifocode_add_daemon_test(faifocode_heartbeat_worktree_catalog_tests cloud-privacy/HeartbeatWorktreeCatalogTest.cpp)
target_sources(faifocode_heartbeat_worktree_catalog_tests PRIVATE cloud-privacy/MemoryCredentials.cpp)
faifocode_add_daemon_test(faifocode_worktree_catalog_upload_tests cloud-privacy/WorktreeCatalogUploadTest.cpp)
target_sources(faifocode_worktree_catalog_upload_tests PRIVATE
    WorktreeCatalogReader.h cloud-privacy/MemoryCredentials.cpp)
faifocode_add_daemon_test(faifocode_worktree_catalog_key_tests cloud-privacy/WorktreeCatalogKeyTest.cpp)
target_sources(faifocode_worktree_catalog_key_tests PRIVATE
    WorktreeCatalogReader.h cloud-privacy/MemoryCredentials.cpp)
faifocode_add_daemon_test(faifocode_daemon_stalled_transport_tests cloud-privacy/StalledTransportTest.cpp)
target_sources(faifocode_daemon_stalled_transport_tests PRIVATE cloud-privacy/MemoryCredentials.cpp)
faifocode_add_daemon_test(faifocode_daemon_relay_reachability_tests cloud-privacy/RelayReachabilityTest.cpp)
target_sources(faifocode_daemon_relay_reachability_tests PRIVATE cloud-privacy/MemoryCredentials.cpp)
# A process without a TLS backend, and what the real engine does with its own at startup.
faifocode_add_daemon_test(faifocode_daemon_secure_transport_tests cloud-privacy/SecureTransportTest.cpp)
target_sources(faifocode_daemon_secure_transport_tests PRIVATE cloud-privacy/MemoryCredentials.cpp)
add_dependencies(faifocode_daemon_secure_transport_tests faifoengine)
target_compile_definitions(faifocode_daemon_secure_transport_tests PRIVATE
    FAIFOENGINE_TEST_EXECUTABLE="$<TARGET_FILE:faifoengine>")
faifocode_add_daemon_test(faifocode_daemon_forward_only_upload_tests cloud-privacy/ForwardOnlyUploadTest.cpp)
target_sources(faifocode_daemon_forward_only_upload_tests PRIVATE cloud-privacy/MemoryCredentials.cpp)
faifocode_add_daemon_test(faifocode_daemon_unchanged_heartbeat_tests cloud-privacy/UnchangedHeartbeatTest.cpp)
target_sources(faifocode_daemon_unchanged_heartbeat_tests PRIVATE cloud-privacy/MemoryCredentials.cpp)
faifocode_add_daemon_test(faifocode_daemon_session_adapter_heartbeat_tests
    cloud-privacy/SessionAdapterHeartbeatTest.cpp)
target_sources(faifocode_daemon_session_adapter_heartbeat_tests PRIVATE cloud-privacy/MemoryCredentials.cpp)

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(heartbeat_snapshot_symbol _ZNK7faifocode6daemon18CloudControlClient17worktreeSnapshotsEv)
    add_executable(faifocode_heartbeat_worktree_catalog_benchmark EXCLUDE_FROM_ALL
        ../../benchmarks/HeartbeatWorktreeCatalogBenchmark.cpp
        ../../benchmarks/HeartbeatCatalogCallTiming.cpp
        cloud-privacy/MemoryCredentials.cpp)
    target_include_directories(faifocode_heartbeat_worktree_catalog_benchmark PRIVATE
        cloud-privacy)
    target_link_libraries(faifocode_heartbeat_worktree_catalog_benchmark PRIVATE faifocode_daemon_core)
    target_compile_definitions(faifocode_heartbeat_worktree_catalog_benchmark PRIVATE
        FAIFOCODE_SNAPSHOT_SYMBOL="${heartbeat_snapshot_symbol}")
    target_link_options(faifocode_heartbeat_worktree_catalog_benchmark PRIVATE
        "LINKER:--wrap=${heartbeat_snapshot_symbol}")
    faifocode_enable_warnings(faifocode_heartbeat_worktree_catalog_benchmark)
endif()

faifocode_add_daemon_test(faifocode_runner_relay_tests RunnerRelayTest.cpp)
target_sources(faifocode_runner_relay_tests PRIVATE cloud-privacy/MemoryCredentials.cpp)
faifocode_add_daemon_test(faifocode_runner_pairing_daemon_tests RunnerPairingDaemonTest.cpp)
target_sources(faifocode_runner_pairing_daemon_tests PRIVATE cloud-privacy/MemoryCredentials.cpp)
faifocode_add_daemon_test(faifocode_remote_job_relay_tests RemoteJobRelayTest.cpp)
target_sources(faifocode_remote_job_relay_tests PRIVATE cloud-privacy/MemoryCredentials.cpp)
faifocode_add_daemon_test(faifocode_remote_job_record_tests RemoteJobRecordTest.cpp)
faifocode_add_daemon_test(faifocode_remote_job_flow_tests RemoteJobFlowTest.cpp)
faifocode_add_daemon_test(faifocode_remote_job_store_tests RemoteJobStoreTest.cpp)
faifocode_add_daemon_test(faifocode_remote_job_adapters_tests RemoteJobAdaptersTest.cpp)
target_sources(faifocode_remote_job_adapters_tests PRIVATE cloud-privacy/MemoryCredentials.cpp)
faifocode_add_daemon_test(faifocode_remote_job_specs_tests RemoteJobSpecsTest.cpp)
faifocode_add_daemon_test(faifocode_remote_job_ledger_tests RemoteJobLedgerTest.cpp)
faifocode_add_daemon_test(faifocode_remote_job_steps_tests RemoteJobStepsTest.cpp)
faifocode_add_daemon_test(faifocode_remote_jobs_wiring_tests RemoteJobsWiringTest.cpp)
faifocode_add_daemon_test(faifocode_remote_jobs_restore_tests RemoteJobsRestoreTest.cpp)
faifocode_add_daemon_test(faifocode_remote_jobs_submit_tests RemoteJobsSubmitTest.cpp)
faifocode_add_daemon_test(faifocode_remote_jobs_relay_socket_tests RemoteJobsRelaySocketTest.cpp)
target_sources(faifocode_remote_jobs_relay_socket_tests PRIVATE cloud-privacy/MemoryCredentials.cpp)
faifocode_add_daemon_test(faifocode_remote_jobs_service_tests RemoteJobsServiceTest.cpp)
target_sources(faifocode_remote_jobs_service_tests PRIVATE cloud-privacy/MemoryCredentials.cpp)
# Real remote job parts against a Relay and a runner the test plays.
faifocode_add_daemon_test(faifocode_remote_jobs_end_to_end_tests RemoteJobsEndToEndTest.cpp)
faifocode_add_daemon_test(faifocode_remote_jobs_stop_tests RemoteJobsStopTest.cpp)
faifocode_add_daemon_test(faifocode_remote_jobs_snapshot_tests RemoteJobsSnapshotTest.cpp)
faifocode_add_daemon_test(faifocode_remote_job_entry_tests RemoteJobEntryTest.cpp)
foreach(suite end_to_end stop snapshot)
    set(target faifocode_remote_jobs_${suite}_tests)
    target_sources(${target} PRIVATE RemoteJobsRunnerEnd.cpp RemoteJobsRunnerEnd.h)
    target_link_libraries(${target} PRIVATE
        faifocode_runner_pairing faifocode_control_crypto_primitives)
endforeach()
qt_add_executable(faifocode_peer_output_tests PeerOutputTest.cpp)
faifocode_enable_warnings(faifocode_peer_output_tests)
target_link_libraries(faifocode_peer_output_tests PRIVATE Qt6::Test faifocode_daemon_runner_peer)
add_test(NAME faifocode_peer_output_tests COMMAND faifocode_peer_output_tests)
# The Runner suite runs against the runner's own job session, which Windows does not build.
set(FAIFOCODE_PEER_SESSION_SUITES Link Job Output)
if(NOT WIN32)
    list(APPEND FAIFOCODE_PEER_SESSION_SUITES Runner)
endif()
foreach(suite IN LISTS FAIFOCODE_PEER_SESSION_SUITES)
    string(TOLOWER ${suite} name)
    set(target faifocode_peer_session_${name}_tests)
    qt_add_executable(${target}
        PeerSession${suite}Test.cpp PeerSessionFakes.cpp PeerSessionFakes.h)
    faifocode_enable_warnings(${target})
    target_link_libraries(${target} PRIVATE Qt6::Test faifocode_daemon_runner_peer)
    add_test(NAME ${target} COMMAND ${target})
endforeach()
# Against the runner's real job session.
if(NOT WIN32)
    target_link_libraries(faifocode_peer_session_runner_tests PRIVATE faifocode_runner_session)
endif()
function(faifocode_add_runner_sync_test target source)
    qt_add_executable(${target} ${source})
    faifocode_enable_warnings(${target})
    target_link_libraries(${target} PRIVATE Qt6::Test faifocode_daemon_runner_sync)
    target_include_directories(${target} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME ${target} COMMAND ${target})
endfunction()
faifocode_add_runner_sync_test(faifocode_snapshot_keys_tests SnapshotKeysTest.cpp)
faifocode_add_runner_sync_test(faifocode_snapshot_preparation_tests SnapshotPreparationTest.cpp)
faifocode_add_runner_sync_test(faifocode_snapshot_retention_tests SnapshotRetentionTest.cpp)
faifocode_add_runner_sync_test(faifocode_snapshot_sender_tests SnapshotSenderTest.cpp)
faifocode_add_runner_sync_test(faifocode_snapshot_sync_integration_tests SnapshotSyncIntegrationTest.cpp)
target_sources(faifocode_snapshot_keys_tests PRIVATE cloud-privacy/MemoryCredentials.cpp)
qt_add_executable(faifocode_job_peer_clock_tests JobPeerClockTest.cpp)
faifocode_enable_warnings(faifocode_job_peer_clock_tests)
target_link_libraries(faifocode_job_peer_clock_tests PRIVATE Qt6::Test faifocode_daemon_runner_peer)
add_test(NAME faifocode_job_peer_clock_tests COMMAND faifocode_job_peer_clock_tests)
faifocode_add_daemon_test(faifocode_remote_output_spool_tests RemoteOutputSpoolTest.cpp)
target_link_libraries(faifocode_remote_output_spool_tests PRIVATE faifocode_daemon_runner_output)
# Signed builds may run PCRE2 without JIT; cloud projection must stay linear there too.
set_tests_properties(faifocode_daemon_cloud_privacy_tests PROPERTIES ENVIRONMENT
    "FAIFOCODE_DISABLE_DAEMON_AUTOSTART=1;FAIFOCODE_BROWSER_TOOLS_CONFIG=${CMAKE_CURRENT_BINARY_DIR}/faifocode_daemon_cloud_privacy_tests-browser-tools.json;FAIFOCODE_COMPUTER_TOOLS_CONFIG=${CMAKE_CURRENT_BINARY_DIR}/faifocode_daemon_cloud_privacy_tests-computer-tools.json;FAIFOCODE_COMPUTER_DIR=${CMAKE_CURRENT_BINARY_DIR}/faifocode_daemon_cloud_privacy_tests-computer;QT_ENABLE_REGEXP_JIT=0")
faifocode_add_daemon_test(faifocode_daemon_activity_groups_tests DaemonActivityGroupsTest.cpp)
faifocode_add_daemon_test(faifocode_daemon_transcript_window_tests DaemonTranscriptWindowTest.cpp)
faifocode_add_daemon_test(faifocode_daemon_workspace_files_tests DaemonWorkspaceFilesTest.cpp)
target_include_directories(faifocode_daemon_workspace_files_tests PRIVATE "${PROJECT_SOURCE_DIR}/core/tests")
faifocode_add_daemon_test(faifocode_daemon_workspace_file_names_tests DaemonWorkspaceFileNamesTest.cpp)
target_include_directories(faifocode_daemon_workspace_file_names_tests PRIVATE "${PROJECT_SOURCE_DIR}/core/tests")
faifocode_add_daemon_test(faifocode_daemon_workspace_subfolder_tests DaemonWorkspaceSubfolderTest.cpp)
faifocode_add_daemon_test(faifocode_daemon_lifecycle_tests DaemonLifecycleTest.cpp)
faifocode_add_daemon_test(faifocode_turn_acceptance_tests TurnAcceptanceTest.cpp)
faifocode_add_daemon_test(faifocode_session_host_reply_lifetime_tests SessionHostReplyLifetimeTest.cpp)
if(APPLE OR WIN32 OR CMAKE_SYSTEM_NAME STREQUAL "Linux")
    faifocode_add_daemon_test(faifocode_managed_task_host_tests ManagedTaskHostTest.cpp)
    faifocode_add_daemon_test(faifocode_managed_task_continue_tests ManagedTaskContinueTest.cpp)
    faifocode_add_daemon_test(faifocode_managed_task_fork_tests ManagedTaskForkTest.cpp)
    faifocode_add_daemon_test(faifocode_managed_task_ipc_tests ManagedTaskIpcTest.cpp)
    faifocode_add_daemon_test(faifocode_approval_question_tests ApprovalQuestionTest.cpp)
    faifocode_add_daemon_test(faifocode_codex_approvals_tests CodexApprovalsTest.cpp)
    add_dependencies(faifocode_approval_question_tests faifocode_job_executor)
    faifocode_add_daemon_test(faifocode_managed_task_origin_host_tests ManagedTaskOriginHostTest.cpp)
    add_dependencies(faifocode_managed_task_host_tests faifocode_job_executor)
    add_dependencies(faifocode_managed_task_ipc_tests faifocode_job_executor faifoengine)
    target_compile_definitions(faifocode_managed_task_ipc_tests PRIVATE
        FAIFOENGINE_TEST_EXECUTABLE="$<TARGET_FILE:faifoengine>")
    add_dependencies(faifocode_managed_task_origin_host_tests faifocode_job_executor)
    faifocode_add_daemon_test(faifocode_managed_task_remote_host_tests ManagedTaskRemoteHostTest.cpp)
    add_dependencies(faifocode_managed_task_remote_host_tests faifocode_job_executor)
    # The session host joined to real remote jobs, a Relay and a runner the test plays.
    faifocode_add_daemon_test(faifocode_managed_task_remote_jobs_tests ManagedTaskRemoteJobsTest.cpp)
    target_sources(faifocode_managed_task_remote_jobs_tests PRIVATE
        ManagedTaskRemoteJoined.h RemoteJobsRunnerEnd.cpp RemoteJobsRunnerEnd.h)
    target_link_libraries(faifocode_managed_task_remote_jobs_tests PRIVATE
        faifocode_runner_pairing faifocode_control_crypto_primitives)
    add_dependencies(faifocode_managed_task_remote_jobs_tests faifocode_job_executor)
    if(TARGET faifocode_task_command_fixture)
        foreach(suite IN ITEMS host fork ipc remote_host remote_jobs)
            add_dependencies(faifocode_managed_task_${suite}_tests faifocode_task_command_fixture)
        endforeach()
    endif()
endif()
# On-demand worktree setup: the plan and its script, then the host with real processes here
# and a Runner the test plays, and a team whose worktrees are set up by themselves. Windows runs
# what reads and refuses a setup; the cases that run one need /bin/sh.
faifocode_add_daemon_test(faifocode_worktree_setup_plan_tests WorktreeSetupPlanTest.cpp)
target_sources(faifocode_worktree_setup_plan_tests PRIVATE WorktreeSetupFixture.h)
faifocode_add_daemon_test(faifocode_worktree_setup_host_tests WorktreeSetupHostTest.cpp)
target_sources(faifocode_worktree_setup_host_tests PRIVATE
    WorktreeSetupFixture.h ManagedTaskRemoteJoined.h RemoteJobsRunnerEnd.cpp
    RemoteJobsRunnerEnd.h)
target_link_libraries(faifocode_worktree_setup_host_tests PRIVATE
    faifocode_runner_pairing faifocode_control_crypto_primitives)
add_dependencies(faifocode_worktree_setup_host_tests faifocode_job_executor)
faifocode_add_daemon_test(faifocode_worktree_setup_team_tests WorktreeSetupTeamTest.cpp)
target_sources(faifocode_worktree_setup_team_tests PRIVATE WorktreeSetupFixture.h)
add_dependencies(faifocode_worktree_setup_team_tests faifocode_job_executor)
if(WIN32)
    # The MCP server against a pipe that reports its reply before the request's write.
    faifocode_add_daemon_test(faifocode_agent_mcp_pipe_tests AgentMcpPipeTest.cpp)
    add_dependencies(faifocode_agent_mcp_pipe_tests faifoengine)
    target_compile_definitions(faifocode_agent_mcp_pipe_tests PRIVATE
        FAIFOENGINE_TEST_EXECUTABLE="$<TARGET_FILE:faifoengine>")
    faifocode_add_daemon_test(faifocode_engine_error_mode_tests EngineErrorModeTest.cpp)
    add_dependencies(faifocode_engine_error_mode_tests faifoengine)
    target_compile_definitions(faifocode_engine_error_mode_tests PRIVATE
        FAIFOENGINE_TEST_EXECUTABLE="$<TARGET_FILE:faifoengine>")
endif()
if(NOT WIN32)
    # The containment probe's bounded wait for an emptied boundary; no cgroup needed.
    faifocode_add_daemon_test(faifocode_linux_probe_wait_tests LinuxProbeWaitTest.cpp)
endif()
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    faifocode_add_daemon_test(faifocode_linux_isolation_diagnostics_tests LinuxIsolationDiagnosticsTest.cpp)
    target_sources(faifocode_linux_isolation_diagnostics_tests PRIVATE
        ../../apps/daemon/src/runtime/executor/LinuxJobIsolation.cpp)
    # Test-only syscall interception: no real namespaces/mounts/children are created.
    foreach(call getuid getgid unshare open open64 write close mount fork)
        target_link_options(faifocode_linux_isolation_diagnostics_tests PRIVATE "-Wl,--wrap=${call}")
    endforeach()
    faifocode_add_daemon_test(faifocode_linux_job_executor_tests LinuxJobExecutorTest.cpp)
    faifocode_add_daemon_test(faifocode_local_job_support_tests LocalJobSupportTest.cpp)
    target_compile_definitions(faifocode_linux_job_executor_tests PRIVATE
        FAIFOCODE_JOB_EXECUTOR_PATH="$<TARGET_FILE:faifocode_job_executor>")
    add_dependencies(faifocode_linux_job_executor_tests faifocode_job_executor)
endif()
if(FAIFOCODE_BUILD_DESKTOP)
faifocode_add_daemon_test(faifocode_desktop_start_retention_tests DesktopStartRetentionTest.cpp)
target_link_libraries(faifocode_desktop_start_retention_tests PRIVATE faifocode_ai)

    faifocode_add_daemon_test(faifocode_browser_provider_integration_tests BrowserProviderIntegrationTest.cpp)
    target_link_libraries(faifocode_browser_provider_integration_tests PRIVATE faifocode_ai)
endif()
faifocode_add_daemon_test(faifocode_browser_tab_host_tests BrowserTabHostTest.cpp)
faifocode_add_daemon_test(faifocode_provider_skill_policy_tests ProviderSkillPolicyTest.cpp)
# Give only this executable a synthetic installed skill directory.
set_target_properties(faifocode_provider_skill_policy_tests PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/provider-skill-policy")
foreach(skill IN ITEMS enterprise-grade frontend-design faifo-design ket-atlas faifocode-tool-guides)
    file(GENERATE
        OUTPUT "$<TARGET_FILE_DIR:faifocode_provider_skill_policy_tests>/agent-skills/${skill}/SKILL.md"
        CONTENT "Synthetic bundled skill fixture.\n")
endforeach()
faifocode_add_daemon_test(faifocode_daemon_claude_adapter_tests ClaudeAdapterTest.cpp)
# The pair a user installs: folder states, commands, and what the adapter does with them.
faifocode_add_daemon_test(faifocode_claude_pair_tests ClaudePairTest.cpp)
if(FAIFOCODE_BUILD_DESKTOP)
    # What FaifoEngine reports, read by the desktop's own setup card.
    target_link_libraries(faifocode_claude_pair_tests PRIVATE faifocode_ai)
    target_compile_definitions(faifocode_claude_pair_tests PRIVATE FAIFOCODE_PAIR_CARD)
endif()
if(WIN32)
    # Stop through the real sidecar and Job Objects; only the SDK and the CLI are stand-ins.
    faifocode_add_daemon_test(faifocode_claude_stop_windows_tests ClaudeStopWindowsTest.cpp)
    target_compile_definitions(faifocode_claude_stop_windows_tests PRIVATE
        FAIFOCODE_SIDECAR_SOURCE="${PROJECT_SOURCE_DIR}/apps/daemon/providers/claude-sidecar")
endif()
faifocode_add_daemon_test(faifocode_computer_tool_launch_tests ComputerToolLaunchTest.cpp)
qt_add_executable(faifocode_tool_locations_tests ToolLocationsTest.cpp)
faifocode_enable_warnings(faifocode_tool_locations_tests)
target_link_libraries(faifocode_tool_locations_tests PRIVATE Qt6::Test faifocode_tool_locations)
add_test(NAME faifocode_tool_locations_tests COMMAND faifocode_tool_locations_tests)
faifocode_add_daemon_test(faifocode_computer_provider_integration_tests ComputerProviderIntegrationTest.cpp)
faifocode_add_daemon_test(faifocode_provider_handoff_tests ProviderHandoffTest.cpp)
faifocode_add_daemon_test(faifocode_untrusted_text_tests UntrustedTextTest.cpp)
faifocode_add_daemon_test(faifocode_daemon_copilot_adapter_tests CopilotAdapterTest.cpp)
faifocode_add_daemon_test(faifocode_daemon_grok_adapter_tests GrokAdapterTest.cpp)
faifocode_add_daemon_test(faifocode_daemon_antigravity_adapter_tests AntigravityAdapterTest.cpp)
faifocode_add_daemon_test(faifocode_daemon_copilot_tools_tests CopilotToolsTest.cpp)
faifocode_add_daemon_test(faifocode_copilot_catalog_tests CopilotCatalogTest.cpp)
faifocode_add_daemon_test(faifocode_daemon_acp_adapter_tests AcpAdapterTest.cpp)
faifocode_add_daemon_test(faifocode_codex_session_isolation_tests CodexSessionIsolationTest.cpp)
faifocode_add_daemon_test(faifocode_codex_executable_update_tests CodexExecutableUpdateTest.cpp)
faifocode_add_daemon_test(faifocode_codex_offline_refresh_tests CodexOfflineRefreshTest.cpp)
target_compile_definitions(faifocode_codex_offline_refresh_tests PRIVATE
    FAIFOCODE_CODEX_OFFLINE_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/../providers/codex/adapter-offline-fixture.py")
faifocode_add_daemon_test(faifocode_codex_bounded_refresh_tests CodexBoundedRefreshTest.cpp)
target_compile_definitions(faifocode_codex_bounded_refresh_tests PRIVATE
    FAIFOCODE_CODEX_LIVE_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/../providers/codex/adapter-live-fixture.py")
faifocode_add_daemon_test(faifocode_cursor_bounded_refresh_tests CursorBoundedRefreshTest.cpp)
target_compile_definitions(faifocode_cursor_bounded_refresh_tests PRIVATE
    FAIFOCODE_CODEX_LIVE_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/../providers/codex/adapter-live-fixture.py"
    FAIFOCODE_CURSOR_LIVE_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/../providers/cursor/adapter-bounded-fixture.py")
faifocode_add_daemon_test(faifocode_copilot_bounded_refresh_tests CopilotBoundedRefreshTest.cpp)
target_compile_definitions(faifocode_copilot_bounded_refresh_tests PRIVATE
    FAIFOCODE_CODEX_LIVE_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/../providers/codex/adapter-live-fixture.py"
    FAIFOCODE_ACP_LIVE_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/../providers/cursor/adapter-bounded-fixture.py")
faifocode_add_daemon_test(faifocode_daemon_cursor_adapter_tests CursorAdapterTest.cpp)
faifocode_add_daemon_test(faifocode_cursor_grok_tests CursorGrokTest.cpp)
faifocode_add_daemon_test(faifocode_cursor_catalog_bounds_tests CursorCatalogBoundsTest.cpp)
faifocode_add_daemon_test(faifocode_daemon_session_fork_tests SessionForkTest.cpp)
faifocode_add_daemon_test(faifocode_agent_messaging_tests AgentMessagingTest.cpp)
find_package(Git QUIET)
if(Git_FOUND AND Python3_Interpreter_FOUND)
    add_test(NAME faifocode_repository_prefix_fixture_tests
        COMMAND "${Python3_EXECUTABLE}" -B -E
            "${CMAKE_CURRENT_LIST_DIR}/fixtures/repository-prefix-memory/test_fixtures.py")
    add_test(NAME faifocode_repository_prefix_treatment_tests
        COMMAND "${Python3_EXECUTABLE}" -B -E
            "${CMAKE_CURRENT_LIST_DIR}/fixtures/repository-prefix-memory/test_treatments.py")
endif()
qt_add_executable(faifocode_optional_context_budget_tests OptionalContextBudgetTest.cpp)
target_link_libraries(faifocode_optional_context_budget_tests PRIVATE
    faifocode_optional_context Qt6::Test)
add_test(NAME faifocode_optional_context_budget_tests COMMAND faifocode_optional_context_budget_tests)
qt_add_executable(faifocode_optional_context_journal_tests OptionalContextJournalTest.cpp)
target_link_libraries(faifocode_optional_context_journal_tests PRIVATE
    faifocode_optional_context Qt6::Test)
add_test(NAME faifocode_optional_context_journal_tests COMMAND faifocode_optional_context_journal_tests)
add_subdirectory(agent-background-tools)
add_subdirectory(acp-isolation)
faifocode_add_daemon_test(faifocode_agent_urgent_delivery_tests AgentUrgentDeliveryTest.cpp)
faifocode_add_daemon_test(faifocode_team_store_tests TeamStoreTest.cpp)
faifocode_add_daemon_test(faifocode_team_risk_policy_tests TeamRiskPolicyTest.cpp)
faifocode_add_daemon_test(faifocode_team_routing_tools_tests TeamRoutingToolsTest.cpp)
faifocode_add_daemon_test(faifocode_team_review_policy_tests TeamReviewPolicyTest.cpp)
faifocode_add_daemon_test(faifocode_team_finding_resolution_tests TeamFindingResolutionTest.cpp)
# T-13: the one question for the severities of a verdict without a readable block.
faifocode_add_daemon_test(faifocode_team_severities_tests TeamSeveritiesTest.cpp)
faifocode_add_daemon_test(faifocode_team_finding_routing_tests TeamFindingRoutingTest.cpp)
faifocode_add_daemon_test(faifocode_team_protocol_tests TeamProtocolTest.cpp)
if(WIN32)
    # The SDD archive row's git and gh. Plain Win32, so a copy runs from any folder.
    add_executable(faifocode_sdd_tool_fixture SddToolFixture.cpp)
    add_dependencies(faifocode_team_protocol_tests faifocode_sdd_tool_fixture)
    target_compile_definitions(faifocode_team_protocol_tests
        PRIVATE FAIFOCODE_SDD_TOOL_FIXTURE="$<TARGET_FILE:faifocode_sdd_tool_fixture>")
endif()
faifocode_add_daemon_test(faifocode_team_leader_checkout_tests TeamLeaderCheckoutTest.cpp)
add_dependencies(faifocode_team_leader_checkout_tests faifocode_job_executor)
# T-2: team.provider.set through the provider handoff, against the fake providers.
faifocode_add_daemon_test(faifocode_team_provider_switch_tests TeamProviderSwitchTest.cpp)
# T-49: retired providers, against the fixture the phone apps share.
faifocode_add_daemon_test(faifocode_daemon_retired_provider_tests RetiredProviderTest.cpp)
target_compile_definitions(faifocode_daemon_retired_provider_tests
    PRIVATE FAIFOCODE_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
faifocode_add_daemon_test(faifocode_team_task_tests TeamTaskTest.cpp)
faifocode_add_daemon_test(faifocode_team_task_git_tests TeamTaskGitTest.cpp)
# Which of a repository's own programs the daemon's checks may run.
faifocode_add_daemon_test(faifocode_git_inspection_callers_tests GitInspectionCallersTest.cpp)
target_include_directories(faifocode_git_inspection_callers_tests
    PRIVATE "${PROJECT_SOURCE_DIR}/core/tests")
faifocode_add_daemon_test(faifocode_team_task_steps_tests TeamTaskStepsTest.cpp)
faifocode_add_daemon_test(faifocode_team_agent_tools_tests TeamAgentToolsTest.cpp)
# T-36: team_tasks rows, history pages and whole entries for agents.
faifocode_add_daemon_test(faifocode_team_agent_tasks_tests TeamAgentTasksTest.cpp)
faifocode_add_daemon_test(faifocode_team_flow_tests TeamFlowTest.cpp)
faifocode_add_daemon_test(faifocode_team_goal_tests TeamGoalTest.cpp)
faifocode_add_daemon_test(faifocode_team_schedule_start_tests TeamScheduleStartTest.cpp)
faifocode_add_daemon_test(faifocode_team_title_tests TeamTitleTest.cpp)
faifocode_add_daemon_test(faifocode_team_reply_tests TeamReplyTest.cpp)
faifocode_add_daemon_test(faifocode_team_stall_tests TeamStallTest.cpp)
faifocode_add_daemon_test(faifocode_team_workplaces_tests TeamWorkplacesTest.cpp)
# ADR 0140: a task's own folders, and what goes or stays after its merge.
faifocode_add_daemon_test(faifocode_task_place_tests TaskPlaceTest.cpp)
faifocode_add_daemon_test(faifocode_team_task_places_tests TeamTaskPlacesTest.cpp)
faifocode_add_daemon_test(faifocode_team_task_places_host_tests TeamTaskPlacesHostTest.cpp)
faifocode_add_daemon_test(faifocode_team_wait_tests TeamWaitTest.cpp)
faifocode_add_daemon_test(faifocode_team_digest_actor_tests TeamDigestActorTest.cpp)
# ADR 2026-12-30: how long what can wait is held for the leader.
faifocode_add_daemon_test(faifocode_team_leader_updates_tests TeamLeaderUpdatesTest.cpp)
# ADR 2026-12-21: the host's share of a leader's context, part by part.
faifocode_add_daemon_test(faifocode_leader_context_budget_tests LeaderContextBudgetTest.cpp)
faifocode_add_daemon_test(faifocode_team_review_tests TeamReviewTest.cpp)
target_include_directories(faifocode_team_review_tests PRIVATE "${PROJECT_SOURCE_DIR}/core/tests")
faifocode_add_daemon_test(faifocode_team_review_place_tests TeamReviewPlaceTest.cpp)
faifocode_add_daemon_test(faifocode_team_verdict_tests TeamVerdictTest.cpp)
faifocode_add_daemon_test(faifocode_team_reviewers_tests TeamReviewersTest.cpp)
faifocode_add_daemon_test(faifocode_team_lane_tests TeamLaneTest.cpp)
faifocode_add_daemon_test(faifocode_team_payload_tests TeamPayloadTest.cpp)
faifocode_add_daemon_test(faifocode_team_decision_tests TeamDecisionTest.cpp)
# ADR 0114, open point 2: the global automatic-turn budget and each team's own.
faifocode_add_daemon_test(faifocode_team_budget_tests TeamBudgetTest.cpp)
# T-1: a fresh native context for turns a team starts, and the briefing it begins with.
faifocode_add_daemon_test(faifocode_team_context_reset_tests TeamContextResetTest.cpp)
faifocode_add_daemon_test(faifocode_team_leader_handover_tests TeamLeaderHandoverTest.cpp)
faifocode_add_daemon_test(faifocode_team_refresh_handover_tests TeamRefreshHandoverTest.cpp)
target_compile_definitions(faifocode_team_refresh_handover_tests PRIVATE
    FAIFOCODE_TEAM_HANDOVER_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/team-refresh-handover-v1.json")
add_dependencies(faifocode_team_refresh_handover_tests faifocode_job_executor)
faifocode_add_daemon_test(faifocode_team_handover_limit_tests TeamHandoverLimitTest.cpp)
target_compile_definitions(faifocode_team_context_reset_tests PRIVATE
    FAIFOCODE_TEST_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/fixtures")
# ADR 0139: a resting conversation or leader compacts before its prompt cache expires.
faifocode_add_daemon_test(faifocode_idle_compaction_tests IdleCompactionTest.cpp)
# T-23: a read conversation stays read past the daemon's own bookkeeping events, and only those.
faifocode_add_daemon_test(faifocode_read_marker_tests ReadMarkerTest.cpp)
# ADR 2026-12-21-manual-compaction: /compact, for each provider and against the automatic ones.
faifocode_add_daemon_test(faifocode_manual_compaction_tests ManualCompactionTest.cpp)
# ADR 2026-12-30: a conversation outside a team hands over to a new context.
faifocode_add_daemon_test(faifocode_session_handover_tests SessionHandoverTest.cpp)
# T-56: a team's language, its Updates, decisions and digests in it.
faifocode_add_daemon_test(faifocode_team_language_tests TeamLanguageTest.cpp)
faifocode_add_daemon_test(faifocode_team_merge_tests TeamMergeTest.cpp)
# ADR 0134: which changes of a team keep a Ready task's acceptance, and the stored record.
faifocode_add_daemon_test(faifocode_team_acceptance_tests TeamAcceptanceTest.cpp)
faifocode_add_daemon_test(faifocode_team_completion_read_tests TeamCompletionReadTest.cpp)
faifocode_add_daemon_test(faifocode_team_acceptance_record_tests TeamAcceptanceRecordTest.cpp)
target_compile_definitions(faifocode_team_acceptance_record_tests PRIVATE
    FAIFOCODE_DAEMON_SOURCE_DIR="${PROJECT_SOURCE_DIR}/apps/daemon/src"
    FAIFOCODE_TEAM_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/fixtures")
# ADR 0118: done by a merged pull request or by the leader.
faifocode_add_daemon_test(faifocode_team_done_tests TeamDoneTest.cpp)
# ADR 0118: which pull request is a task's, and the check before its merge is offered.
faifocode_add_daemon_test(faifocode_team_pull_request_match_tests TeamPullRequestMatchTest.cpp)
faifocode_add_daemon_test(faifocode_team_pull_request_origins_tests TeamPullRequestOriginsTest.cpp)
# How many gh processes a check of every team opens, and that a batched read says what a single one does.
faifocode_add_daemon_test(faifocode_team_pull_request_round_tests TeamPullRequestRoundTest.cpp)
faifocode_add_daemon_test(faifocode_team_pull_request_reads_tests TeamPullRequestReadsTest.cpp)
faifocode_add_daemon_test(faifocode_team_github_failures_tests TeamGitHubFailuresTest.cpp)
# Planning by the leader's pull request; its merge ends planning.
faifocode_add_daemon_test(faifocode_team_planning_pull_request_tests TeamPlanningPullRequestTest.cpp)
faifocode_add_daemon_test(faifocode_team_plan_review_tests TeamPlanReviewTest.cpp)
faifocode_add_daemon_test(faifocode_team_sdd_artifacts_tests TeamSddArtifactsTest.cpp)
target_compile_definitions(faifocode_team_sdd_artifacts_tests PRIVATE
    FAIFOCODE_SDD_CONTRACT="${PROJECT_SOURCE_DIR}/tasks/team-sdd/artifacts.md")
faifocode_add_daemon_test(faifocode_team_spec_kit_tests TeamSpecKitTest.cpp)
target_compile_definitions(faifocode_team_spec_kit_tests PRIVATE
    FAIFOCODE_SPEC_KIT_SOURCE="${PROJECT_SOURCE_DIR}")
# ADR 2026-12-28: a team refresh closes a round and renews developers' and reviewers' contexts.
faifocode_add_daemon_test(faifocode_team_refresh_tests TeamRefreshTest.cpp)
faifocode_add_daemon_test(faifocode_team_refresh_remote_tests TeamRefreshRemoteTest.cpp)
target_compile_definitions(faifocode_team_refresh_remote_tests PRIVATE
    FAIFOCODE_TEST_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/fixtures")
# ADR 0114 §10: the disk warning and the removal of a done task's worktree.
faifocode_add_daemon_test(faifocode_team_deletion_tests TeamDeletionTest.cpp)
faifocode_add_daemon_test(faifocode_team_refresh_worktrees_tests TeamRefreshWorktreesTest.cpp)
target_compile_definitions(faifocode_team_refresh_worktrees_tests PRIVATE
    FAIFOCODE_TEST_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/fixtures")
faifocode_add_daemon_test(faifocode_team_storage_tests TeamStorageTest.cpp)
target_include_directories(faifocode_team_storage_tests PRIVATE "${PROJECT_SOURCE_DIR}/core/tests")
# ADR 0140: the removal of a worktree against live provider processes and jobs.
faifocode_add_daemon_test(faifocode_worktree_removal_host_tests WorktreeRemovalHostTest.cpp)
add_dependencies(faifocode_worktree_removal_host_tests faifocode_job_executor)
if(TARGET faifocode_task_command_fixture)
    add_dependencies(faifocode_worktree_removal_host_tests faifocode_task_command_fixture)
endif()
# T-90 (ADR 0123): the team's repository changes; a task works in a repository of its own.
faifocode_add_daemon_test(faifocode_team_repository_tests TeamRepositoryTest.cpp)
faifocode_add_daemon_test(faifocode_team_branch_name_tests TeamBranchNameTest.cpp)
# T-38: tracked changes only, allowed paths, and a head only from the task's own branch.
faifocode_add_daemon_test(faifocode_team_attribution_tests TeamAttributionTest.cpp)
# ADR 0116: team commands from paired phones, checked against the contract's fixture.
faifocode_add_daemon_test(faifocode_team_remote_tests TeamRemoteTest.cpp)
target_compile_definitions(faifocode_team_remote_tests PRIVATE
    FAIFOCODE_TEST_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/fixtures")
faifocode_add_daemon_test(faifocode_team_remote_cloud_tests TeamRemoteCloudTest.cpp)
target_sources(faifocode_team_remote_cloud_tests PRIVATE cloud-privacy/MemoryCredentials.cpp)
target_compile_definitions(faifocode_team_remote_cloud_tests PRIVATE
    FAIFOCODE_TEST_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/fixtures")
faifocode_add_daemon_test(faifocode_work_report_tests WorkReportTest.cpp)
faifocode_add_daemon_test(faifocode_awaiting_reply_tests AwaitingReplyTest.cpp)
faifocode_add_daemon_test(faifocode_tag_catalog_tests TagCatalogTest.cpp)
faifocode_add_daemon_test(faifocode_turn_review_tests TurnReviewTest.cpp)
faifocode_add_daemon_test(faifocode_provider_compatibility_tests ProviderCompatibilityTest.cpp)
faifocode_add_daemon_test(faifocode_agent_updater_tests AgentUpdaterTest.cpp)
target_include_directories(faifocode_agent_updater_tests PRIVATE "${PROJECT_SOURCE_DIR}/core/tests")
faifocode_add_daemon_test(faifocode_provider_readiness_tests ProviderReadinessTest.cpp)
faifocode_add_daemon_test(faifocode_provider_response_id_tests ProviderResponseIdTest.cpp)
faifocode_add_daemon_test(faifocode_provider_version_probe_tests ProviderVersionProbeTest.cpp)
faifocode_add_daemon_test(faifocode_windows_script_launch_tests WindowsScriptLaunchTest.cpp)
faifocode_add_daemon_test(faifocode_cursor_invocation_tests CursorInvocationTest.cpp)
faifocode_add_daemon_test(faifocode_windows_platform_tests WindowsPlatformTest.cpp)
faifocode_add_daemon_test(faifocode_provider_framing_tests ProviderFramingTest.cpp)
faifocode_add_daemon_test(faifocode_provider_malformed_frame_tests ProviderMalformedFrameTest.cpp)
faifocode_add_daemon_test(faifocode_provider_stop_while_starting_tests ProviderStopWhileStartingTest.cpp)
faifocode_add_daemon_test(faifocode_provider_stderr_flood_tests ProviderStderrFloodTest.cpp)
faifocode_add_daemon_test(faifocode_provider_line_reader_tests ProviderLineReaderTest.cpp)
faifocode_add_daemon_test(faifocode_credential_batch_tests cloud-privacy/CredentialBatchTest.cpp)
faifocode_add_daemon_test(faifocode_daemon_credential_store_tests CredentialStoreTest.cpp)
set(CREDENTIAL_STORAGE_LIBRARY faifocode_control_crypto)
# faifocode_control_crypto_primitives alone, then against CloudCrypto's existing API.
qt_add_executable(faifocode_control_crypto_primitives_tests ControlCryptoPrimitivesTest.cpp)
faifocode_enable_warnings(faifocode_control_crypto_primitives_tests)
target_link_libraries(faifocode_control_crypto_primitives_tests PRIVATE
    Qt6::Test faifocode_control_crypto_primitives)
add_test(NAME faifocode_control_crypto_primitives_tests COMMAND faifocode_control_crypto_primitives_tests)
qt_add_executable(faifocode_openssl_provider_tests OpenSslProviderTest.cpp)
faifocode_enable_warnings(faifocode_openssl_provider_tests)
target_link_libraries(faifocode_openssl_provider_tests PRIVATE
    Qt6::Test faifocode_control_crypto_primitives)
add_test(NAME faifocode_openssl_provider_tests COMMAND faifocode_openssl_provider_tests)
qt_add_executable(faifocode_control_crypto_parity_tests ControlCryptoParityTest.cpp
    cloud-privacy/MemoryCredentials.cpp)
faifocode_enable_warnings(faifocode_control_crypto_parity_tests)
target_link_libraries(faifocode_control_crypto_parity_tests PRIVATE Qt6::Test faifocode_control_crypto)
add_test(NAME faifocode_control_crypto_parity_tests COMMAND faifocode_control_crypto_parity_tests)
# Reads the vectors that every client of the sealed worktree catalogue shares, and writes them.
qt_add_executable(faifocode_worktree_catalog_fixture_tests WorktreeCatalogFixtureTest.cpp
    WorktreeCatalogReader.h cloud-privacy/MemoryCredentials.cpp)
faifocode_enable_warnings(faifocode_worktree_catalog_fixture_tests)
target_compile_definitions(faifocode_worktree_catalog_fixture_tests PRIVATE
    FAIFOCODE_WORKTREE_CATALOG_FIXTURE="${PROJECT_SOURCE_DIR}/tests/fixtures/worktree-catalog/v1.json")
target_link_libraries(faifocode_worktree_catalog_fixture_tests PRIVATE
    Qt6::Test faifocode_control_crypto)
add_test(NAME faifocode_worktree_catalog_fixture_tests
    COMMAND faifocode_worktree_catalog_fixture_tests)
# The shared JSON of team refresh: its sealed metadata is checked against the code that seals.
qt_add_executable(faifocode_team_refresh_fixture_tests TeamRefreshFixtureTest.cpp
    RepeatableRandom.h cloud-privacy/MemoryCredentials.cpp)
faifocode_enable_warnings(faifocode_team_refresh_fixture_tests)
target_compile_definitions(faifocode_team_refresh_fixture_tests PRIVATE
    FAIFOCODE_TEAM_REFRESH_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/team-refresh-v1.json")
target_link_libraries(faifocode_team_refresh_fixture_tests PRIVATE
    Qt6::Test faifocode_control_crypto)
add_test(NAME faifocode_team_refresh_fixture_tests
    COMMAND faifocode_team_refresh_fixture_tests)
include(credential-store/NativeTests.cmake)
faifocode_add_daemon_test(faifocode_daemon_path_id_cache_tests PathIdCacheTest.cpp)
faifocode_add_daemon_test(faifocode_daemon_worktree_revision_cache_tests WorktreeRevisionCacheTest.cpp)
faifocode_add_daemon_test(faifocode_daemon_journal_space_tests JournalSpaceTest.cpp)
faifocode_add_daemon_test(faifocode_daemon_journal_startup_tests JournalStartupTest.cpp)
faifocode_add_daemon_test(faifocode_daemon_journal_migration_recovery_tests
    JournalMigrationRecoveryTest.cpp)
if(WIN32)
    # It migrates the same 60k-row journal 13 times and reads it back after each. In a Debug
    # build the SQLite driver of Qt's debug libraries is unoptimised (about 3.4x slower than
    # Release: 228 s against 38 s), so the default 240 s CTest limit and 300 s QtTest function
    # limit are too short there. The migration itself is not slower on NTFS.
    set_tests_properties(faifocode_daemon_journal_migration_recovery_tests PROPERTIES TIMEOUT 900
        ENVIRONMENT_MODIFICATION "QTEST_FUNCTION_TIMEOUT=set:900000")
endif()
faifocode_add_daemon_test(faifocode_daemon_schedule_storage_tests ScheduleStorageTest.cpp)
faifocode_add_daemon_test(faifocode_agent_schedule_tests AgentScheduleTest.cpp)
faifocode_add_daemon_test(faifocode_daemon_schedule_host_tests ScheduleHostTest.cpp)
# Reads SQLite's own statement counters through the driver's handle; needs the same SQLite.
find_package(SQLite3)
if(TARGET SQLite::SQLite3)
    faifocode_add_daemon_test(faifocode_daemon_journal_query_audit_tests JournalQueryAuditTest.cpp)
    target_link_libraries(faifocode_daemon_journal_query_audit_tests PRIVATE SQLite::SQLite3)
endif()
faifocode_add_daemon_test(faifocode_daemon_machine_challenge_tests MachineChallengeTest.cpp)
target_sources(faifocode_daemon_machine_challenge_tests PRIVATE cloud-privacy/MemoryCredentials.cpp)
target_compile_definitions(faifocode_daemon_machine_challenge_tests PRIVATE
    FAIFOCODE_CHALLENGE_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/daemon-challenge-v2.json")
faifocode_add_daemon_test(faifocode_daemon_usage_retention_tests JournalUsageRetentionTest.cpp)
if(WIN32) # Passes in about 6 minutes there (SQLite commits are slow on NTFS).
    set_tests_properties(faifocode_daemon_usage_retention_tests PROPERTIES TIMEOUT 900)
endif()
faifocode_add_daemon_test(faifocode_daemon_garbage_collection_tests JournalGarbageCollectionTest.cpp)
faifocode_add_daemon_test(faifocode_daemon_task_snapshot_tests JournalTaskSnapshotTest.cpp)
faifocode_add_daemon_test(faifocode_daemon_journal_checkpoint_tests JournalCheckpointTest.cpp)
if(TARGET SQLite::SQLite3) # Its measurement tells the steps of a pass apart with it.
    target_link_libraries(faifocode_daemon_journal_checkpoint_tests PRIVATE SQLite::SQLite3)
    target_compile_definitions(faifocode_daemon_journal_checkpoint_tests PRIVATE
        FAIFOCODE_TEST_SQLITE_TRACE)
endif()
faifocode_add_daemon_test(faifocode_daemon_metadata_retention_tests JournalMetadataRetentionTest.cpp)
faifocode_add_daemon_test(faifocode_daemon_cloud_cache_retention_tests JournalCloudCacheRetentionTest.cpp)
faifocode_add_daemon_test(faifocode_daemon_attachment_retention_tests StagedAttachmentRetentionTest.cpp)
faifocode_add_daemon_test(faifocode_daemon_ack_retention_tests JournalAcknowledgementRetentionTest.cpp)
faifocode_add_daemon_test(faifocode_daemon_retention_policy_tests JournalRetentionPolicyTest.cpp)
faifocode_add_daemon_test(faifocode_daemon_size_policy_tests JournalSizePolicyTest.cpp)
faifocode_add_daemon_test(faifocode_daemon_storage_jobs_tests JournalStorageJobsTest.cpp)
faifocode_add_daemon_test(faifocode_daemon_detail_compactor_tests ReplayDetailCompactorTest.cpp)
target_include_directories(faifocode_daemon_detail_compactor_tests PRIVATE
    "${PROJECT_SOURCE_DIR}/modules/ai/src")
faifocode_add_daemon_test(faifocode_claude_account_usage_tests ClaudeAccountUsageTest.cpp)
faifocode_add_daemon_test(faifocode_claude_credentials_tests ClaudeCredentialsTest.cpp)
target_link_libraries(faifocode_claude_credentials_tests PRIVATE faifocode_remote)
faifocode_add_daemon_test(faifocode_claude_key_privacy_tests ClaudeKeyPrivacyTest.cpp)
target_sources(faifocode_claude_key_privacy_tests PRIVATE cloud-privacy/MemoryCredentials.cpp)
target_link_libraries(faifocode_claude_key_privacy_tests PRIVATE faifocode_remote)
target_compile_definitions(faifocode_claude_key_privacy_tests PRIVATE
    FAIFOCODE_SIDECAR_SOURCE="${PROJECT_SOURCE_DIR}/apps/daemon/providers/claude-sidecar")
faifocode_add_daemon_test(faifocode_daemon_relay_wakeups_tests RelayWakeupsTest.cpp)
faifocode_add_daemon_test(faifocode_daemon_browser_sign_in_tests BrowserSignInTest.cpp)
faifocode_add_daemon_test(faifocode_daemon_upgrade_tests DaemonUpgradeTest.cpp)
faifocode_add_daemon_test(faifocode_daemon_store_update_hold_tests StoreUpdateHoldTest.cpp)
faifocode_add_daemon_test(faifocode_daemon_store_update_idle_tests StoreUpdateIdleTest.cpp)
target_include_directories(faifocode_daemon_store_update_idle_tests
    PRIVATE "${PROJECT_SOURCE_DIR}/tests")

if(FAIFOCODE_BUILD_DESKTOP)
faifocode_add_daemon_test(faifocode_desktop_activity_groups_tests DesktopActivityGroupsTest.cpp)
target_include_directories(faifocode_desktop_activity_groups_tests PRIVATE "${PROJECT_SOURCE_DIR}/tests")
target_link_libraries(faifocode_desktop_activity_groups_tests PRIVATE faifocode_ai)

faifocode_add_daemon_test(faifocode_desktop_daemon_client_tests DesktopDaemonClientTest.cpp)
target_link_libraries(faifocode_desktop_daemon_client_tests PRIVATE faifocode_ai)
add_dependencies(faifocode_desktop_daemon_client_tests faifoengine)

faifocode_add_daemon_test(faifocode_desktop_transcript_window_tests DesktopTranscriptWindowTest.cpp)
target_link_libraries(faifocode_desktop_transcript_window_tests PRIVATE faifocode_ai)

faifocode_add_daemon_test(faifocode_desktop_transcript_internal_steps_tests DesktopTranscriptInternalStepsTest.cpp)
target_link_libraries(faifocode_desktop_transcript_internal_steps_tests PRIVATE faifocode_ai)

faifocode_add_daemon_test(faifocode_conversation_attention_daemon_tests ConversationAttentionDaemonTest.cpp)
target_link_libraries(faifocode_conversation_attention_daemon_tests PRIVATE faifocode_ai)

faifocode_add_daemon_test(faifocode_desktop_default_provider_tests DesktopDefaultProviderTest.cpp)
target_link_libraries(faifocode_desktop_default_provider_tests PRIVATE faifocode_ai)

faifocode_add_daemon_test(faifocode_desktop_team_agent_tests DesktopTeamAgentTest.cpp)
target_link_libraries(faifocode_desktop_team_agent_tests PRIVATE faifocode_ai)

faifocode_add_daemon_test(faifocode_desktop_transcript_large_event_fetch_tests DesktopTranscriptLargeEventFetchTest.cpp)
target_link_libraries(faifocode_desktop_transcript_large_event_fetch_tests PRIVATE faifocode_ai)

faifocode_add_daemon_test(faifocode_desktop_transcript_navigation_tests DesktopTranscriptNavigationTest.cpp)
target_link_libraries(faifocode_desktop_transcript_navigation_tests PRIVATE faifocode_ai)
faifocode_add_daemon_test(faifocode_desktop_session_discovery_tests DesktopSessionDiscoveryTest.cpp)
target_sources(faifocode_desktop_session_discovery_tests PRIVATE cloud-privacy/MemoryCredentials.cpp)
target_link_libraries(faifocode_desktop_session_discovery_tests PRIVATE faifocode_ai)

faifocode_add_daemon_test(faifocode_desktop_transcript_catchup_tests DesktopTranscriptCatchupTest.cpp)
target_link_libraries(faifocode_desktop_transcript_catchup_tests PRIVATE faifocode_ai)
endif()

find_program(FAIFOCODE_SIDECAR_TEST_NODE node)
if(FAIFOCODE_SIDECAR_TEST_NODE)
    target_compile_definitions(faifocode_turn_acceptance_tests PRIVATE
        FAIFOCODE_TEST_NODE="${FAIFOCODE_SIDECAR_TEST_NODE}"
        FAIFOCODE_TEST_CLAUDE_TRANSCRIPT="${PROJECT_SOURCE_DIR}/apps/daemon/providers/claude-sidecar/transcript.mjs")
    set(FAIFOCODE_SIDECAR_DAEMON_TESTS "${PROJECT_SOURCE_DIR}/apps/daemon/providers/claude-sidecar/test")
    set(FAIFOCODE_SIDECAR_TESTS "${CMAKE_CURRENT_SOURCE_DIR}/claude-sidecar")
    set(FAIFOCODE_SIDECAR_PORTABLE_FILES
        "${FAIFOCODE_SIDECAR_DAEMON_TESTS}/authentication.test.mjs"
        "${FAIFOCODE_SIDECAR_DAEMON_TESTS}/input.test.mjs"
        "${FAIFOCODE_SIDECAR_DAEMON_TESTS}/process-barrier.test.mjs"
        "${FAIFOCODE_SIDECAR_DAEMON_TESTS}/session-delete.test.mjs"
        "${FAIFOCODE_SIDECAR_TESTS}/session-usage.test.mjs"
        "${FAIFOCODE_SIDECAR_TESTS}/activity.test.mjs"
        "${FAIFOCODE_SIDECAR_TESTS}/managed-transport.test.mjs"
        "${FAIFOCODE_SIDECAR_TESTS}/stop-process-tree.test.mjs"
        "${FAIFOCODE_SIDECAR_TESTS}/user-pair.test.mjs"
        "${FAIFOCODE_SIDECAR_TESTS}/background-sdk-offline.test.mjs")
    # These hang or fail on Windows under `node --test` (they spawn POSIX helpers and assume
    # POSIX paths and shells), so there they form a separate, disabled test.
    set(FAIFOCODE_SIDECAR_POSIX_FILES
        "${FAIFOCODE_SIDECAR_TESTS}/transcript.test.mjs"
        "${FAIFOCODE_SIDECAR_TESTS}/permissions.test.mjs"
        "${FAIFOCODE_SIDECAR_TESTS}/agent-tools.test.mjs"
        "${FAIFOCODE_SIDECAR_TESTS}/usage.test.mjs"
        "${FAIFOCODE_SIDECAR_TESTS}/compact-window.test.mjs"
        "${FAIFOCODE_SIDECAR_TESTS}/idle-compaction.test.mjs"
        "${FAIFOCODE_SIDECAR_TESTS}/steer.test.mjs"
        "${FAIFOCODE_SIDECAR_TESTS}/fork.test.mjs"
        "${FAIFOCODE_SIDECAR_TESTS}/background-tasks.test.mjs"
        "${FAIFOCODE_SIDECAR_TESTS}/managed-background.test.mjs"
        "${FAIFOCODE_SIDECAR_TESTS}/model-catalog.test.mjs"
        "${FAIFOCODE_SIDECAR_TESTS}/real-claude-trap.test.mjs"
        "${FAIFOCODE_SIDECAR_DAEMON_TESTS}/browser.test.mjs"
        "${FAIFOCODE_SIDECAR_DAEMON_TESTS}/review-guard.test.mjs"
        "${FAIFOCODE_SIDECAR_DAEMON_TESTS}/review-profile.test.mjs")
    if(WIN32)
        add_test(NAME faifocode_claude_sidecar_tests COMMAND "${FAIFOCODE_SIDECAR_TEST_NODE}" --test
            ${FAIFOCODE_SIDECAR_PORTABLE_FILES})
        add_test(NAME faifocode_claude_sidecar_posix_tests COMMAND "${FAIFOCODE_SIDECAR_TEST_NODE}" --test
            ${FAIFOCODE_SIDECAR_POSIX_FILES})
        set_tests_properties(faifocode_claude_sidecar_tests PROPERTIES LABELS "windows-script-fixture")
        set_tests_properties(faifocode_claude_sidecar_posix_tests PROPERTIES DISABLED TRUE
            LABELS "windows-script-fixture")
    else()
        add_test(NAME faifocode_claude_sidecar_tests COMMAND "${FAIFOCODE_SIDECAR_TEST_NODE}" --test
            ${FAIFOCODE_SIDECAR_PORTABLE_FILES} ${FAIFOCODE_SIDECAR_POSIX_FILES})
    endif()
    add_test(NAME faifocode_codex_contract_tests COMMAND "${FAIFOCODE_SIDECAR_TEST_NODE}" --test
        "${CMAKE_CURRENT_SOURCE_DIR}/../providers/codex/contract.test.mjs")
    add_test(NAME faifocode_copilot_contract_tests COMMAND "${FAIFOCODE_SIDECAR_TEST_NODE}" --test
        "${CMAKE_CURRENT_SOURCE_DIR}/../providers/copilot/contract.test.mjs")
    add_test(NAME faifocode_antigravity_contract_tests COMMAND "${FAIFOCODE_SIDECAR_TEST_NODE}" --test
        "${CMAKE_CURRENT_SOURCE_DIR}/../providers/antigravity/contract.test.mjs")
endif()
if(FAIFOCODE_BUILD_DESKTOP)
    faifocode_add_daemon_test(faifocode_provider_transcript_tests ProviderTranscriptTest.cpp)
    target_link_libraries(faifocode_provider_transcript_tests PRIVATE faifocode_ai)
    faifocode_add_daemon_test(faifocode_provider_setup_guide_tests ProviderSetupGuideTest.cpp)
    target_link_libraries(faifocode_provider_setup_guide_tests PRIVATE faifocode_ai)
endif()

qt_add_executable(faifocode_atlas_tunnel_fixture AtlasTunnelFixture.cpp)
target_link_libraries(faifocode_atlas_tunnel_fixture PRIVATE faifocode_daemon_core)
faifocode_enable_warnings(faifocode_atlas_tunnel_fixture)
faifocode_add_daemon_test(faifocode_codex_items_tests CodexItemsTest.cpp)

faifocode_add_daemon_test(faifocode_daemon_peer_transport_tests PeerTransportTest.cpp)
target_sources(faifocode_daemon_peer_transport_tests PRIVATE cloud-privacy/MemoryCredentials.cpp)
set_tests_properties(faifocode_daemon_peer_transport_tests PROPERTIES TIMEOUT 45)
faifocode_add_daemon_test(faifocode_daemon_relay_peer_link_tests RelayPeerLinkTest.cpp)
faifocode_add_daemon_test(faifocode_daemon_peer_delivery_tests PeerDeliveryTest.cpp)
faifocode_add_daemon_test(faifocode_daemon_peer_latency_tests PeerLatencyTest.cpp)
faifocode_add_daemon_test(faifocode_daemon_push_signal_tests PushSignalsTest.cpp)
# faifocode_peer_link alone, without the session host: offerer against answerer over loopback.
qt_add_executable(faifocode_peer_link_tests PeerLinkTest.cpp)
faifocode_enable_warnings(faifocode_peer_link_tests)
target_link_libraries(faifocode_peer_link_tests
    PRIVATE Qt6::Test Qt6::Network faifocode_peer_link OpenSSL::Crypto)
# libdatachannel's logger, to hold its threads where a test needs them.
target_include_directories(faifocode_peer_link_tests SYSTEM
    PRIVATE $<TARGET_PROPERTY:plog,INTERFACE_INCLUDE_DIRECTORIES>)
add_test(NAME faifocode_peer_link_tests COMMAND faifocode_peer_link_tests)
set_tests_properties(faifocode_peer_link_tests PROPERTIES TIMEOUT 90)
qt_add_executable(faifocode_peer_link_ice_failure_tests PeerLinkIceFailureTest.cpp)
faifocode_enable_warnings(faifocode_peer_link_ice_failure_tests)
target_link_libraries(faifocode_peer_link_ice_failure_tests
    PRIVATE Qt6::Test Qt6::Network faifocode_peer_link)
add_test(NAME faifocode_peer_link_ice_failure_tests COMMAND faifocode_peer_link_ice_failure_tests)
set_tests_properties(faifocode_peer_link_ice_failure_tests PROPERTIES TIMEOUT 120)
# usrsctp, which carries those data channels, alone: its timers are fired by hand, so it gets a
# process where nothing else has started it.
qt_add_executable(faifocode_sctp_retransmission_tests SctpRetransmissionTest.cpp)
faifocode_enable_warnings(faifocode_sctp_retransmission_tests)
target_link_libraries(faifocode_sctp_retransmission_tests PRIVATE Qt6::Test usrsctp)
add_test(NAME faifocode_sctp_retransmission_tests COMMAND faifocode_sctp_retransmission_tests)
set_tests_properties(faifocode_sctp_retransmission_tests PROPERTIES TIMEOUT 90)
# The desktop's runner peer links: fakes for every port, then the runner's connector against
# them over real links on this machine.
# The runner's connector lives in apps/runner, which Windows does not build, so these run on
# Linux and macOS only.
if(NOT WIN32)
    qt_add_executable(faifocode_daemon_runner_link_tests
        runner-link/RunnerLinkTest.cpp runner-link/RunnerLinkTest.h
        runner-link/RunnerLinkOfferTest.cpp runner-link/RunnerLinkLifecycleTest.cpp
        runner-link/RunnerLinkChannelsTest.cpp runner-link/RunnerLinkLoopbackTest.cpp)
    faifocode_enable_warnings(faifocode_daemon_runner_link_tests)
    target_link_libraries(faifocode_daemon_runner_link_tests PRIVATE
        Qt6::Test faifocode_daemon_runner_link faifocode_runner_peer faifocode_runner_pairing
        faifocode_control_crypto_primitives)
    add_test(NAME faifocode_daemon_runner_link_tests COMMAND faifocode_daemon_runner_link_tests)
    set_tests_properties(faifocode_daemon_runner_link_tests PROPERTIES TIMEOUT 180)
endif()

# `faifoctl probe` on loopback servers; needs neither the daemon core nor any real endpoint.
qt_add_executable(faifocode_relay_probe_tests RelayProbeTest.cpp)
faifocode_enable_warnings(faifocode_relay_probe_tests)
target_link_libraries(faifocode_relay_probe_tests PRIVATE
    Qt6::Test faifocode_relay_probe OpenSSL::Crypto)
if(APPLE)
    # Its HTTP/2 server speaks TLS with OpenSSL: Secure Transport cannot select h2 as a server.
    find_package(OpenSSL 3.0 REQUIRED COMPONENTS SSL)
    target_link_libraries(faifocode_relay_probe_tests PRIVATE OpenSSL::SSL)
endif()
add_test(NAME faifocode_relay_probe_tests COMMAND faifocode_relay_probe_tests)
set_tests_properties(faifocode_relay_probe_tests PROPERTIES TIMEOUT 120)

faifocode_add_daemon_test(faifocode_async_question_lifetime_tests AsyncQuestionLifetimeTest.cpp)

faifocode_tests_offscreen()
faifocode_label_tests(daemon)
# #468: the daemon's team texts, read by the desktop's transcript blocks.
faifocode_add_daemon_test(faifocode_team_transcript_contract_tests TeamTranscriptContractTest.cpp)
target_sources(faifocode_team_transcript_contract_tests PRIVATE
    ${CMAKE_SOURCE_DIR}/modules/ai/src/agent/TeamTranscriptBlocks.cpp)
target_include_directories(faifocode_team_transcript_contract_tests PRIVATE
    ${CMAKE_SOURCE_DIR}/modules/ai/src)

faifocode_add_daemon_test(faifocode_relay_attachment_host_tests RelayAttachmentHostTest.cpp)
target_sources(faifocode_relay_attachment_host_tests PRIVATE cloud-privacy/MemoryCredentials.cpp)

faifocode_add_daemon_test(faifocode_session_preparation_store_tests SessionPreparationStoreTest.cpp)
faifocode_add_daemon_test(faifocode_session_preparation_host_tests SessionPreparationHostTest.cpp)
faifocode_add_daemon_test(faifocode_relay_preparation_host_tests RelayPreparationHostTest.cpp)
target_sources(faifocode_relay_preparation_host_tests PRIVATE cloud-privacy/MemoryCredentials.cpp)
add_subdirectory(background-output)
