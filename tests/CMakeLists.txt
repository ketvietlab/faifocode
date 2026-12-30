include("${CMAKE_CURRENT_LIST_DIR}/daemon/credential-store/FixtureDaemon.cmake")

# Provider fixtures written as Python scripts run on Windows through faifocode_script_launcher
# (daemon/ScriptFixture.h). Tests outside tests/daemon need the launcher path too; the launcher
# target itself is defined in tests/daemon.
if(WIN32)
    find_package(Python3 COMPONENTS Interpreter)
    if(Python3_Interpreter_FOUND)
        add_compile_definitions(FAIFOCODE_SCRIPT_LAUNCHER="$<TARGET_FILE:faifocode_script_launcher>")
    else()
        add_compile_definitions(FAIFOCODE_SCRIPT_LAUNCHER="") # no interpreter: those tests are disabled
    endif()
    # Built by tests/daemon (TaskCommands.h).
    add_compile_definitions(FAIFOCODE_TASK_COMMAND="$<TARGET_FILE:faifocode_task_command_fixture>")
endif()

find_package(Python3 COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
    add_test(NAME faifocode_package_without_claude_tests
        COMMAND "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/tests/packaging/test_check_no_claude.py")
    set_tests_properties(faifocode_package_without_claude_tests PROPERTIES LABELS packaging)
endif()

if(APPLE)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    add_test(NAME faifocode_macos_install_destination_tests
        COMMAND "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/tests/packaging/test_macos_install_destination.py")
    set_tests_properties(faifocode_macos_install_destination_tests PROPERTIES
        ENVIRONMENT "FAIFOCODE_TEST_CMAKE=${CMAKE_COMMAND}"
        LABELS packaging)
    add_test(NAME faifocode_macos_thin_qt_bundle_tests
        COMMAND "${Python3_EXECUTABLE}" -I "${PROJECT_SOURCE_DIR}/tests/packaging/test_thin_qt_bundle.py")
    set_tests_properties(faifocode_macos_thin_qt_bundle_tests PROPERTIES
        ENVIRONMENT "FAIFOCODE_TEST_CMAKE=${CMAKE_COMMAND}"
        LABELS packaging)
    add_test(NAME faifocode_macos_signing_cli_tests
        COMMAND "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/tests/packaging/test_signing_cli.py")
    add_test(NAME faifocode_macos_update_build_policy_tests
        COMMAND "${Python3_EXECUTABLE}" -I "${PROJECT_SOURCE_DIR}/tests/packaging/test_macos_update_build_policy.py")
    set_tests_properties(faifocode_macos_update_build_policy_tests PROPERTIES
        ENVIRONMENT "FAIFOCODE_TEST_CMAKE=${CMAKE_COMMAND}"
        LABELS packaging)
endif()

if(APPLE AND FAIFOCODE_UPDATES_ENABLED)
    add_subdirectory(updates)
endif()

function(faifocode_add_gui_test target)
    qt_add_executable(${target} ${ARGN})
    faifocode_enable_warnings(${target})
    add_test(NAME ${target} COMMAND ${target})
    set_tests_properties(${target} PROPERTIES ENVIRONMENT
        "QT_QPA_PLATFORM=offscreen;FAIFOCODE_DISABLE_DAEMON_AUTOSTART=1;FAIFOCODE_BROWSER_TOOLS_CONFIG=${CMAKE_CURRENT_BINARY_DIR}/${target}-browser-tools.json;FAIFOCODE_COMPUTER_TOOLS_CONFIG=${CMAKE_CURRENT_BINARY_DIR}/${target}-computer-tools.json;FAIFOCODE_COMPUTER_DIR=${CMAKE_CURRENT_BINARY_DIR}/${target}-computer")
endfunction()

faifocode_add_gui_test(faifocode_qa_settings_isolation_tests
    QaSettingsIsolationTest.cpp
    "${PROJECT_SOURCE_DIR}/apps/desktop/src/app/QaSettingsIsolation.cpp")
target_link_libraries(faifocode_qa_settings_isolation_tests PRIVATE Qt6::Test faifocode_app_updater)
if(APPLE)
    # Interpose the CFPreferences call made inside QtCore from a test-only dylib.
    add_library(faifocode_qa_native_settings_probe SHARED QaNativeSettingsProbe.cpp)
    target_link_libraries(faifocode_qa_native_settings_probe PRIVATE "-framework CoreFoundation")
    faifocode_enable_warnings(faifocode_qa_native_settings_probe)
    target_link_libraries(faifocode_qa_settings_isolation_tests PRIVATE faifocode_qa_native_settings_probe)
endif()

faifocode_add_gui_test(faifocode_store_app_updater_tests StoreAppUpdaterTest.cpp)
target_link_libraries(faifocode_store_app_updater_tests PRIVATE Qt6::Test faifocode_app_updater)

faifocode_add_gui_test(faifocode_codex_browser_tools_tests CodexBrowserToolsTest.cpp)
target_link_libraries(faifocode_codex_browser_tools_tests PRIVATE Qt6::Test faifocode_browser_tools)

faifocode_add_gui_test(faifocode_bundled_browser_runtime_tests BundledBrowserRuntimeTest.cpp)
target_link_libraries(faifocode_bundled_browser_runtime_tests PRIVATE Qt6::Test faifocode_browser_tools FaifoCodeCM::core)

faifocode_add_gui_test(faifocode_spotlight_tests SpotlightTest.cpp)
if(UNIX)
    faifocode_add_gui_test(faifocode_app_instance_tests AppInstanceTest.cpp)
    target_link_libraries(faifocode_app_instance_tests PRIVATE Qt6::Test faifocode_desktop_support)
endif()
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    faifocode_add_gui_test(faifocode_linux_desktop_services_tests LinuxDesktopServicesTest.cpp)
    target_link_libraries(faifocode_linux_desktop_services_tests PRIVATE Qt6::Test
        faifocode_desktop_support)
    faifocode_add_gui_test(faifocode_embedded_window_input_tests EmbeddedWindowInputTest.cpp)
    target_link_libraries(faifocode_embedded_window_input_tests PRIVATE Qt6::Test Qt6::Quick
        faifocode_desktop_support)
    faifocode_add_gui_test(faifocode_linux_title_bar_tests LinuxTitleBarTest.cpp)
    target_link_libraries(faifocode_linux_title_bar_tests PRIVATE Qt6::Test Qt6::Quick
        faifocode_desktop_shell)
endif()
# Send to Agent from a terminal (#606), with a scripted provider: no quota.
faifocode_add_gui_test(faifocode_terminal_attachment_tests TerminalAttachmentTest.cpp)
target_link_libraries(faifocode_terminal_attachment_tests PRIVATE Qt6::Test faifocode_ai FaifoCodeCM::terminal_core)
faifocode_add_gui_test(faifocode_terminal_send_tests TerminalSendTest.cpp)
target_link_libraries(faifocode_terminal_send_tests PRIVATE Qt6::Test Qt6::Quick faifocode_desktop_shell)
# The same in the window of a Linux machine whose connection is lost, with a stand-in daemon.
faifocode_add_gui_test(faifocode_machine_terminal_send_tests MachineTerminalSendTest.cpp)
target_link_libraries(faifocode_machine_terminal_send_tests PRIVATE Qt6::Test faifocode_desktop_shell)
# The pages of an agent's browser as tabs (browser_tab.view/1), with a stand-in daemon.
faifocode_add_gui_test(faifocode_browser_tabs_tests BrowserTabsTest.cpp)
target_link_libraries(faifocode_browser_tabs_tests PRIVATE Qt6::Test faifocode_desktop_shell)

# The whole path: a real daemon, a fake provider with the real browser worker, a local page and the
# window. It skips without Node.js or `npm ci` in apps/browser.
find_program(FAIFOCODE_PATH_TEST_NODE node)
set(faifocode_path_definitions
    FAIFOCODE_TEST_DAEMON="$<TARGET_FILE:faifocode_fixture_daemon>"
    FAIFOCODE_TEST_NODE="${FAIFOCODE_PATH_TEST_NODE}"
    FAIFOCODE_TEST_BROWSER_APP="${PROJECT_SOURCE_DIR}/apps/browser")
faifocode_add_gui_test(faifocode_browser_tabs_path_tests BrowserTabsEndToEndTest.cpp)
target_link_libraries(faifocode_browser_tabs_path_tests PRIVATE Qt6::Test Qt6::Quick
                      faifocode_desktop_shell)
target_compile_definitions(faifocode_browser_tabs_path_tests PRIVATE ${faifocode_path_definitions})
add_dependencies(faifocode_browser_tabs_path_tests faifocode_fixture_daemon)
set_tests_properties(faifocode_browser_tabs_path_tests PROPERTIES TIMEOUT 600)
# Its measurements (docs/testing.md). Built only on request, and never run by ctest.
qt_add_executable(faifocode_browser_tabs_benchmark EXCLUDE_FROM_ALL BrowserTabsBenchmark.cpp)
faifocode_enable_warnings(faifocode_browser_tabs_benchmark)
target_link_libraries(faifocode_browser_tabs_benchmark PRIVATE Qt6::Test faifocode_desktop_shell)
target_compile_definitions(faifocode_browser_tabs_benchmark PRIVATE ${faifocode_path_definitions})
add_dependencies(faifocode_browser_tabs_benchmark faifocode_fixture_daemon)

faifocode_add_gui_test(faifocode_repository_metadata_tests RepositoryMetadataTest.cpp)
target_link_libraries(faifocode_repository_metadata_tests PRIVATE Qt6::Test faifocode_desktop_support)

faifocode_add_gui_test(faifocode_conversation_worktree_tests ConversationWorktreeStoreTest.cpp)
target_link_libraries(faifocode_conversation_worktree_tests PRIVATE Qt6::Test faifocode_ai)
target_link_libraries(faifocode_spotlight_tests PRIVATE
    Qt6::Test
    faifocode_desktop_support
)


faifocode_add_gui_test(faifocode_atlas_tests AtlasTest.cpp)
target_link_libraries(faifocode_atlas_tests PRIVATE Qt6::Test faifocode_atlas)

faifocode_add_gui_test(faifocode_managed_atlas_viewers_tests ManagedAtlasViewersTest.cpp)
target_link_libraries(faifocode_managed_atlas_viewers_tests PRIVATE Qt6::Test faifocode_atlas)

faifocode_add_gui_test(faifocode_atlas_workspace_tests AtlasWorkspaceTest.cpp)
target_link_libraries(faifocode_atlas_workspace_tests PRIVATE
    Qt6::Test
    faifocode_desktop_shell
)

faifocode_add_gui_test(faifocode_window_surfaces_tests WindowSurfacesTest.cpp)
target_link_libraries(faifocode_window_surfaces_tests PRIVATE Qt6::Test faifocode_desktop_shell)

faifocode_add_gui_test(faifocode_git_listings_tests GitListingsTest.cpp)
target_link_libraries(faifocode_git_listings_tests PRIVATE Qt6::Test faifocode_ai faifocode_atlas)
target_include_directories(faifocode_git_listings_tests
    PRIVATE "${PROJECT_SOURCE_DIR}/core/tests")

faifocode_add_gui_test(faifocode_desktop_window_tests DesktopWindowTest.cpp)
target_link_libraries(faifocode_desktop_window_tests PRIVATE Qt6::Test faifocode_desktop_shell)
target_compile_definitions(faifocode_desktop_window_tests PRIVATE
    FAIFOCODE_DESKTOP_SOURCE_DIR="${PROJECT_SOURCE_DIR}/apps/desktop/src")
if(APPLE)
    target_sources(faifocode_desktop_window_tests PRIVATE NativeMenuProbe.mm NativeMenuProbe.h)
    set_source_files_properties(NativeMenuProbe.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    target_link_libraries(faifocode_desktop_window_tests PRIVATE "-framework AppKit")
endif()
faifocode_add_gui_test(faifocode_conversation_views_tests ConversationViewsTest.cpp)
target_link_libraries(faifocode_conversation_views_tests PRIVATE Qt6::Test faifocode_desktop_shell)
faifocode_add_gui_test(faifocode_desktop_zoom_tests DesktopZoomTest.cpp)
target_link_libraries(faifocode_desktop_zoom_tests PRIVATE Qt6::Test faifocode_desktop_shell)
faifocode_add_gui_test(faifocode_window_chrome_tests WindowChromeTest.cpp)
target_link_libraries(faifocode_window_chrome_tests PRIVATE Qt6::Test faifocode_desktop_shell)
faifocode_add_gui_test(faifocode_windows_title_bar_tests WindowsTitleBarTest.cpp)
target_link_libraries(faifocode_windows_title_bar_tests PRIVATE Qt6::Test faifocode_desktop_shell)
faifocode_add_gui_test(faifocode_one_band_header_tests OneBandHeaderTest.cpp)
target_link_libraries(faifocode_one_band_header_tests PRIVATE Qt6::Test faifocode_desktop_shell)
faifocode_add_gui_test(faifocode_window_frame_layout_tests WindowFrameLayoutTest.cpp)
target_link_libraries(faifocode_window_frame_layout_tests PRIVATE Qt6::Test
    faifocode_desktop_support)
if(WIN32)
    # Window messages need the Windows platform plugin; -platform outranks the offscreen
    # override.
    add_test(NAME faifocode_windows_title_bar_native_tests
        COMMAND faifocode_windows_title_bar_tests -platform windows
            queuedFrameMessagesAreHandledWithoutAResult frameGivesWayToControlsAndFullScreen)
    get_test_property(faifocode_windows_title_bar_tests ENVIRONMENT native_environment)
    set_tests_properties(faifocode_windows_title_bar_native_tests
        PROPERTIES ENVIRONMENT "${native_environment}")
endif()
faifocode_add_gui_test(faifocode_settings_storage_page_tests SettingsStoragePageTest.cpp)
target_link_libraries(faifocode_settings_storage_page_tests PRIVATE Qt6::Test faifocode_desktop_shell)
faifocode_add_gui_test(faifocode_settings_teams_page_tests SettingsTeamsPageTest.cpp)
target_link_libraries(faifocode_settings_teams_page_tests PRIVATE Qt6::Test faifocode_desktop_shell)
# ADR 2026-12-30: "Leader updates" in Settings and in a team's menu.
faifocode_add_gui_test(faifocode_team_leader_updates_dialog_tests TeamLeaderUpdatesDialogTest.cpp)
target_link_libraries(faifocode_team_leader_updates_dialog_tests PRIVATE Qt6::Test
                      faifocode_desktop_shell)
faifocode_add_gui_test(faifocode_runner_settings_model_tests RunnerSettingsModelTest.cpp)
target_link_libraries(faifocode_runner_settings_model_tests PRIVATE Qt6::Test faifocode_desktop_shell)
faifocode_add_gui_test(faifocode_settings_runners_page_tests SettingsRunnersPageTest.cpp)
target_link_libraries(faifocode_settings_runners_page_tests PRIVATE Qt6::Test faifocode_desktop_shell)
faifocode_add_gui_test(faifocode_settings_computer_page_tests SettingsComputerPageTest.cpp)
target_link_libraries(faifocode_settings_computer_page_tests PRIVATE Qt6::Test faifocode_desktop_shell)

faifocode_add_gui_test(faifocode_interface_font_tests InterfaceFontTest.cpp)
target_link_libraries(faifocode_interface_font_tests PRIVATE
    Qt6::Test
    faifocode_ai
    faifocode_typography
)

faifocode_add_gui_test(faifocode_background_task_transport_tests AgentBackgroundTaskTransportTest.cpp)
target_link_libraries(faifocode_background_task_transport_tests PRIVATE Qt6::Test faifocode_ai)

if(APPLE OR WIN32 OR CMAKE_SYSTEM_NAME STREQUAL "Linux")
    faifocode_add_gui_test(faifocode_managed_background_e2e_tests ManagedBackgroundEndToEndTest.cpp)
    target_link_libraries(faifocode_managed_background_e2e_tests PRIVATE
        Qt6::Test faifocode_ai faifocode_daemon_core)
    add_dependencies(faifocode_managed_background_e2e_tests faifocode_job_executor)
endif()

faifocode_add_gui_test(faifocode_agent_tests
    AgentWorkspaceHistoryTest.cpp
    TranscriptInteractionTest.cpp
    TranscriptFileStepsTest.cpp
    TranscriptAgentNoteTest.cpp
    TranscriptInternalStepsTest.cpp
    TranscriptTeamBlockTest.cpp
    TranscriptWorkReportTest.cpp
    TranscriptDecisionTest.cpp
    TranscriptProviderErrorTest.cpp
    AgentProviderSetupTest.cpp
    TranscriptTrimmedDetailTest.cpp
    AgentWorkspaceInteractionTest.cpp
    AgentBackgroundTaskUiTest.cpp
    AgentUsageCostDetailsTest.cpp
    AgentWorkspaceAtlasResultTest.cpp
    AgentWorkspaceRenderingTest.cpp
    AgentWorkspaceMotionTest.cpp
    AgentCompactWindowTest.cpp
    AgentWorkspaceScrollTest.cpp
    AgentWorkspaceSessionTest.cpp
    AgentWorkspaceMissingWorktreeTest.cpp
    AgentConversationForkMenuTest.cpp
    AgentTeamHeaderTest.cpp
    AgentWorkspaceViewTest.cpp
    AgentWorkspaceViewTest.h
    TranscriptPhase5Test.cpp
)
target_link_libraries(faifocode_agent_tests PRIVATE
    Qt6::Quick
    Qt6::Test
    faifocode_ai
    FaifoCodeCM::ui
)

faifocode_add_gui_test(faifocode_agent_shell_tests AgentWorkspaceShellTest.cpp)
target_link_libraries(faifocode_agent_shell_tests PRIVATE
    Qt6::Test
    faifocode_desktop_shell
)
target_compile_definitions(faifocode_agent_shell_tests PRIVATE
    FAIFOCODE_TEST_DAEMON="$<TARGET_FILE:faifocode_fixture_daemon>")
add_dependencies(faifocode_agent_shell_tests faifocode_fixture_daemon)

faifocode_add_gui_test(faifocode_scheme_chat_tests SchemeChatTest.cpp)
target_link_libraries(faifocode_scheme_chat_tests PRIVATE Qt6::Test Qt6::Quick faifocode_ai FaifoCodeCM::ui)
faifocode_cm_add_bundled_fonts(faifocode_scheme_chat_tests faifocode_scheme_chat_fonts)

faifocode_add_gui_test(faifocode_agent_streaming_tests AgentWorkspaceStreamingTest.cpp)
target_link_libraries(faifocode_agent_streaming_tests PRIVATE Qt6::Test faifocode_ai)

faifocode_add_gui_test(faifocode_transcript_window_budget_tests AgentTranscriptWindowBudgetTest.cpp)
target_link_libraries(faifocode_transcript_window_budget_tests PRIVATE Qt6::Test faifocode_ai)

faifocode_add_gui_test(faifocode_transcript_row_measurement_tests TranscriptRowMeasurementTest.cpp)
target_link_libraries(faifocode_transcript_row_measurement_tests PRIVATE Qt6::Test faifocode_ai)

faifocode_add_gui_test(faifocode_transcript_row_geometry_tests TranscriptRowGeometryTest.cpp)
faifocode_add_gui_test(faifocode_transcript_window_model_tests TranscriptWindowModelTest.cpp)
target_link_libraries(faifocode_transcript_row_geometry_tests PRIVATE Qt6::Test faifocode_ai)
target_link_libraries(faifocode_transcript_window_model_tests PRIVATE Qt6::Test Qt6::Gui faifocode_ai)

faifocode_add_gui_test(faifocode_transcript_activity_groups_tests TranscriptActivityGroupsTest.cpp)
target_link_libraries(faifocode_transcript_activity_groups_tests PRIVATE Qt6::Test faifocode_ai)

faifocode_add_gui_test(faifocode_transcript_safety_tests TranscriptSafetyTest.cpp)
target_link_libraries(faifocode_transcript_safety_tests PRIVATE Qt6::Test Qt6::Network Qt6::Quick faifocode_ai)

faifocode_add_gui_test(faifocode_qml_view_loader_tests QmlViewLoaderTest.cpp)
target_link_libraries(faifocode_qml_view_loader_tests PRIVATE Qt6::Test Qt6::Quick faifocode_ai)

faifocode_add_gui_test(faifocode_symbol_icon_tests SymbolIconTest.cpp)
target_link_libraries(faifocode_symbol_icon_tests PRIVATE Qt6::Test faifocode_ai)

faifocode_add_gui_test(faifocode_agent_viewport_tests AgentTranscriptViewportTest.cpp)
target_link_libraries(faifocode_agent_viewport_tests PRIVATE Qt6::Test faifocode_ai)

faifocode_add_gui_test(faifocode_claude_credentials_settings_tests ClaudeCredentialsSettingsTest.cpp)
target_link_libraries(faifocode_claude_credentials_settings_tests PRIVATE Qt6::Test faifocode_desktop_shell)

# Attached text files, from the Agent Workspace to a fake provider.
faifocode_add_gui_test(faifocode_attachment_send_tests AttachmentSendTest.cpp)
target_link_libraries(faifocode_attachment_send_tests PRIVATE Qt6::Test faifocode_ai)

faifocode_add_gui_test(faifocode_working_line_tests WorkingLineTest.cpp)
target_link_libraries(faifocode_working_line_tests PRIVATE Qt6::Test faifocode_desktop_shell)

faifocode_add_gui_test(faifocode_conversation_menu_tests ConversationMenuTest.cpp)
target_link_libraries(faifocode_conversation_menu_tests PRIVATE Qt6::Test faifocode_desktop_shell)

# What Attention lists, the app's one list over windows and machines, and its page.
foreach(attention_test IN ITEMS model board page)
    string(SUBSTRING "${attention_test}" 0 1 attention_initial)
    string(TOUPPER "${attention_initial}" attention_initial)
    string(SUBSTRING "${attention_test}" 1 -1 attention_rest)
    set(attention_target "faifocode_attention_${attention_test}_tests")
    faifocode_add_gui_test(${attention_target}
        attention/Attention${attention_initial}${attention_rest}Test.cpp)
    target_link_libraries(${attention_target} PRIVATE Qt6::Test faifocode_desktop_shell)
endforeach()
# The Engine's GitHub reads together with the desktop that follows them.
faifocode_add_gui_test(faifocode_attention_pull_request_reads_tests
    attention/AttentionPullRequestReadsTest.cpp)
target_link_libraries(faifocode_attention_pull_request_reads_tests PRIVATE
    Qt6::Test faifocode_desktop_shell faifocode_daemon_core)

faifocode_add_gui_test(faifocode_sidebar_teams_tests SidebarTeamsTest.cpp)
target_link_libraries(faifocode_sidebar_teams_tests PRIVATE Qt6::Test faifocode_desktop_shell)
faifocode_add_gui_test(faifocode_sidebar_sections_tests SidebarSectionsTest.cpp)
target_link_libraries(faifocode_sidebar_sections_tests PRIVATE Qt6::Test faifocode_desktop_shell)
faifocode_add_gui_test(faifocode_sidebar_members_tests SidebarMembersTest.cpp)
target_link_libraries(faifocode_sidebar_members_tests PRIVATE Qt6::Test faifocode_desktop_shell)
# Several conversations and teams selected together, and Archive and Delete on all of them.
faifocode_add_gui_test(faifocode_sidebar_multi_select_tests SidebarMultiSelectTest.cpp)
target_link_libraries(faifocode_sidebar_multi_select_tests PRIVATE Qt6::Test
    faifocode_desktop_shell)
# ADR 0143: agents' conversations nested under the conversation that started them.
faifocode_add_gui_test(faifocode_sidebar_agent_children_tests SidebarAgentChildrenTest.cpp)
target_link_libraries(faifocode_sidebar_agent_children_tests PRIVATE Qt6::Test faifocode_desktop_shell)
# Stable repository order across conversation/team updates, pins and conversation grouping.
faifocode_add_gui_test(faifocode_sidebar_filter_tests SidebarFilterTest.cpp)
target_link_libraries(faifocode_sidebar_filter_tests PRIVATE Qt6::Test faifocode_desktop_shell)
faifocode_add_gui_test(faifocode_sidebar_repository_order_tests SidebarRepositoryOrderTest.cpp)
target_link_libraries(faifocode_sidebar_repository_order_tests PRIVATE Qt6::Test
                      faifocode_desktop_shell)
target_include_directories(faifocode_sidebar_repository_order_tests PRIVATE
    "${PROJECT_SOURCE_DIR}/core/tests")
# Repositories moved by dragging or from their menu.
faifocode_add_gui_test(faifocode_sidebar_repository_move_tests SidebarRepositoryMoveTest.cpp)
target_link_libraries(faifocode_sidebar_repository_move_tests PRIVATE Qt6::Test
                      faifocode_desktop_shell)
faifocode_add_gui_test(faifocode_sidebar_scale_tests SidebarScaleTest.cpp)
target_link_libraries(faifocode_sidebar_scale_tests PRIVATE Qt6::Test faifocode_desktop_shell)

faifocode_add_gui_test(faifocode_team_dialogs_tests TeamDialogsTest.cpp)
target_link_libraries(faifocode_team_dialogs_tests PRIVATE Qt6::Test faifocode_desktop_shell)
faifocode_add_gui_test(faifocode_team_provider_dialog_tests TeamProviderDialogTest.cpp)
target_link_libraries(faifocode_team_provider_dialog_tests PRIVATE Qt6::Test faifocode_desktop_shell)
faifocode_add_gui_test(faifocode_sidebar_agent_change_tests SidebarAgentChangeTest.cpp)
target_link_libraries(faifocode_sidebar_agent_change_tests PRIVATE Qt6::Test faifocode_desktop_shell)
faifocode_add_gui_test(faifocode_team_sidebar_window_tests TeamSidebarWindowTest.cpp)
target_link_libraries(faifocode_team_sidebar_window_tests PRIVATE Qt6::Test faifocode_desktop_shell)
faifocode_add_gui_test(faifocode_copilot_presentation_tests CopilotPresentationTest.cpp)
target_link_libraries(faifocode_copilot_presentation_tests PRIVATE
    Qt6::Test Qt6::Quick faifocode_ai faifocode_desktop_shell)
faifocode_add_gui_test(faifocode_team_page_tests TeamPageTest.cpp)
faifocode_add_gui_test(faifocode_team_decision_view_tests TeamDecisionViewTest.cpp)
target_link_libraries(faifocode_team_decision_view_tests PRIVATE Qt6::Test faifocode_desktop_shell)
faifocode_add_gui_test(faifocode_team_goal_form_tests TeamGoalFormTest.cpp)
target_link_libraries(faifocode_team_goal_form_tests PRIVATE Qt6::Test faifocode_desktop_shell)
faifocode_add_gui_test(faifocode_team_commands_tests TeamCommandsTest.cpp)
target_link_libraries(faifocode_team_page_tests PRIVATE Qt6::Test faifocode_desktop_shell)
target_link_libraries(faifocode_team_commands_tests PRIVATE Qt6::Test faifocode_desktop_shell)
# T-63: the planning card, the board's round filter and Planning history, from the engine's
# shared fixture.
faifocode_add_gui_test(faifocode_team_planning_view_tests TeamPagePlanningViewTest.cpp)
target_link_libraries(faifocode_team_planning_view_tests PRIVATE Qt6::Test faifocode_desktop_shell)
target_compile_definitions(faifocode_team_planning_view_tests
    PRIVATE FAIFOCODE_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
# T-6: the team page and the task dialog build only what a team change touched.
faifocode_add_gui_test(faifocode_team_page_refresh_tests TeamPageRefreshTest.cpp)
target_link_libraries(faifocode_team_page_refresh_tests PRIVATE Qt6::Test faifocode_desktop_shell)
# T-56: the team page in its team's language, checked against the Vietnamese catalog.
faifocode_add_gui_test(faifocode_team_page_language_tests TeamPageLanguageTest.cpp)
target_link_libraries(faifocode_team_page_language_tests PRIVATE Qt6::Test faifocode_desktop_shell)
target_compile_definitions(faifocode_team_page_language_tests PRIVATE
    FAIFOCODE_TEAM_TS="${PROJECT_SOURCE_DIR}/modules/remote/translations/faifocode_teams_vi.ts")
# Historical catalogs remain complete; new English UI text needs no Vietnamese translation.
# Needs a Python 3 interpreter; without one the test is not registered.
if(NOT TARGET Python3::Interpreter)
    find_package(Python3 COMPONENTS Interpreter)
endif()
if(TARGET Python3::Interpreter)
    add_test(NAME faifocode_team_translation_catalog_tests
        COMMAND Python3::Interpreter
            "${PROJECT_SOURCE_DIR}/modules/remote/translations/update_team_translations.py"
            --check-preserved "$<TARGET_FILE:Qt6::lupdate>" "${PROJECT_SOURCE_DIR}"
            "${PROJECT_SOURCE_DIR}/modules/remote/translations/faifocode_teams_vi.ts")
else()
    message(STATUS "faifocode_team_translation_catalog_tests: no Python 3 interpreter, not registered")
endif()
# ADR 0114 §10: the disk warning and the removal of a done task's worktree.
faifocode_add_gui_test(faifocode_team_storage_page_tests TeamStoragePageTest.cpp)
target_link_libraries(faifocode_team_storage_page_tests PRIVATE Qt6::Test faifocode_desktop_shell)
faifocode_add_gui_test(faifocode_team_review_settings_tests TeamReviewSettingsTest.cpp)
target_link_libraries(faifocode_team_review_settings_tests PRIVATE Qt6::Test faifocode_desktop_shell)
# ADR 0114: each role's context limit, in the team's Context… settings.
faifocode_add_gui_test(faifocode_team_context_settings_tests TeamContextSettingsTest.cpp)
target_link_libraries(faifocode_team_context_settings_tests PRIVATE Qt6::Test
                      faifocode_desktop_shell)
target_compile_definitions(faifocode_team_context_settings_tests PRIVATE
    FAIFOCODE_TEST_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/daemon/fixtures")
faifocode_add_gui_test(faifocode_team_refresh_dialog_tests TeamRefreshDialogTest.cpp)
target_link_libraries(faifocode_team_refresh_dialog_tests PRIVATE Qt6::Test
                      faifocode_desktop_shell)
# The parts of New team's form: its columns, fields and members table.
faifocode_add_gui_test(faifocode_team_form_fields_tests TeamFormFieldsTest.cpp)
target_link_libraries(faifocode_team_form_fields_tests PRIVATE Qt6::Test faifocode_desktop_shell)
# New team's whole form: its columns, keyboard order and the context limits it sends.
# T-67: the agent each role starts on, from the fixture the phone apps share.
faifocode_add_gui_test(faifocode_team_agent_rules_tests TeamAgentRulesTest.cpp)
target_link_libraries(faifocode_team_agent_rules_tests PRIVATE Qt6::Test faifocode_desktop_shell)
target_compile_definitions(faifocode_team_agent_rules_tests
    PRIVATE FAIFOCODE_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
faifocode_add_gui_test(faifocode_new_team_form_tests NewTeamFormTest.cpp)
target_link_libraries(faifocode_new_team_form_tests PRIVATE Qt6::Test faifocode_desktop_shell)
target_compile_definitions(faifocode_new_team_form_tests
    PRIVATE FAIFOCODE_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
# Both dialogs against a real faifoengine process with fake providers.
faifocode_add_gui_test(faifocode_team_context_engine_tests TeamContextEngineTest.cpp)
target_link_libraries(faifocode_team_context_engine_tests PRIVATE
    Qt6::Test faifocode_desktop_shell faifocode_daemon_core)
target_compile_definitions(faifocode_team_context_engine_tests PRIVATE
    FAIFOCODE_TEST_DAEMON="$<TARGET_FILE:faifocode_fixture_daemon>")
add_dependencies(faifocode_team_context_engine_tests faifocode_fixture_daemon)
# T-90 (ADR 0123): the team's Repository settings.
faifocode_add_gui_test(faifocode_team_repository_settings_tests TeamRepositorySettingsTest.cpp)
target_link_libraries(faifocode_team_repository_settings_tests PRIVATE Qt6::Test
                      faifocode_desktop_shell)

# The Help menu's way to report a problem or AI content.
faifocode_add_gui_test(faifocode_support_page_tests SupportPageTest.cpp)
target_link_libraries(faifocode_support_page_tests PRIVATE Qt6::Test faifocode_desktop_shell)

faifocode_add_gui_test(faifocode_settings_integration_tests MainWindowSettingsTest.cpp)
target_link_libraries(faifocode_settings_integration_tests PRIVATE
    Qt6::Test
    faifocode_desktop_shell
)

# T-41: the self-install card and Type in Terminal, which never presses Return.
faifocode_add_gui_test(faifocode_agent_install_tests AgentInstallTest.cpp)
target_link_libraries(faifocode_agent_install_tests PRIVATE
    Qt6::Quick
    Qt6::Test
    faifocode_desktop_shell
)

faifocode_add_gui_test(faifocode_editor_features_tests MainWindowEditorFeaturesTest.cpp)
faifocode_add_gui_test(faifocode_transcript_file_opening_tests TranscriptFileOpeningTest.cpp)
target_link_libraries(faifocode_transcript_file_opening_tests PRIVATE
    Qt6::Test faifocode_desktop_shell)
target_compile_definitions(faifocode_transcript_file_opening_tests PRIVATE
    FAIFOCODE_TEST_DAEMON="$<TARGET_FILE:faifocode_fixture_daemon>"
    "$<$<TARGET_EXISTS:faifocode_script_launcher>:FAIFOCODE_SCRIPT_LAUNCHER=\"$<TARGET_FILE:faifocode_script_launcher>\">")
add_dependencies(faifocode_transcript_file_opening_tests faifocode_fixture_daemon)
target_link_libraries(faifocode_editor_features_tests PRIVATE
    Qt6::Test
    faifocode_desktop_shell
)

faifocode_add_gui_test(faifocode_rate_limits_tests CodexRateLimitsTest.cpp)
target_link_libraries(faifocode_rate_limits_tests PRIVATE Qt6::Test faifocode_ai)

faifocode_add_gui_test(faifocode_chat_markdown_tests ChatMarkdownTest.cpp)
target_link_libraries(faifocode_chat_markdown_tests PRIVATE Qt6::Test faifocode_ai)

faifocode_add_gui_test(faifocode_chat_mermaid_tests ChatMermaidTest.cpp)
target_link_libraries(faifocode_chat_mermaid_tests PRIVATE
    Qt6::Test
    faifocode_ai
    FaifoCodeCM::preview
)

faifocode_add_gui_test(faifocode_workspace_tests ExplorerPanelTest.cpp)
target_link_libraries(faifocode_workspace_tests PRIVATE
    Qt6::Test
    faifocode_desktop_support
    FaifoCodeCM::workspace
)

faifocode_add_gui_test(faifocode_path_links_tests "${PROJECT_SOURCE_DIR}/core/tests/PathLinksTest.cpp")
target_link_libraries(faifocode_path_links_tests PRIVATE Qt6::Test FaifoCodeCM::workspace)

faifocode_add_gui_test(faifocode_conversation_attention_tests ConversationAttentionTest.cpp)
target_link_libraries(faifocode_conversation_attention_tests PRIVATE
    Qt6::Test faifocode_ai faifocode_desktop_support
)

# The portable pairing QR, built here on macOS too, where the app draws with CoreImage instead.
faifocode_add_gui_test(faifocode_pairing_qr_code_tests PairingQrCodeTest.cpp
    "${PROJECT_SOURCE_DIR}/apps/desktop/src/remote/PairingQrCode.cpp")
target_include_directories(faifocode_pairing_qr_code_tests PRIVATE
    "${PROJECT_SOURCE_DIR}/apps/desktop/src")
target_link_libraries(faifocode_pairing_qr_code_tests PRIVATE
    Qt6::Test Qt6::Gui faifocode_qrcodegen)

faifocode_add_gui_test(faifocode_remote_workspace_tests RemoteControlViewTest.cpp)
target_include_directories(faifocode_remote_workspace_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(faifocode_remote_workspace_tests PRIVATE
    Qt6::Test
    faifocode_desktop_support
)

faifocode_add_gui_test(faifocode_machine_composition_tests MachineCompositionTest.cpp
    FakeMachineBackend.h MachineHosts.h)
target_link_libraries(faifocode_machine_composition_tests PRIVATE
    Qt6::Test
    faifocode_desktop_support
)

faifocode_add_gui_test(faifocode_approval_card_tests ApprovalCardTest.cpp
    FakeMachineBackend.h MachineHosts.h)
target_link_libraries(faifocode_approval_card_tests PRIVATE
    Qt6::Quick
    Qt6::Test
    faifocode_ai
    faifocode_desktop_support
)

faifocode_add_gui_test(faifocode_machine_attachment_tests MachineAttachmentPanelTest.cpp)
target_link_libraries(faifocode_machine_attachment_tests PRIVATE Qt6::Test faifocode_desktop_support)

faifocode_add_gui_test(faifocode_machine_toast_tests MachineWorkspaceToastTest.cpp)
target_link_libraries(faifocode_machine_toast_tests PRIVATE Qt6::Test faifocode_desktop_support)

faifocode_add_gui_test(faifocode_machine_conversation_tests MachineConversationTest.cpp
    FakeMachineBackend.h MachineHosts.h)
target_link_libraries(faifocode_machine_conversation_tests PRIVATE
    Qt6::Test
    faifocode_desktop_support
)
faifocode_add_gui_test(faifocode_machine_preparation_tests MachinePreparationTest.cpp
    FakeMachineBackend.h MachineHosts.h)
target_link_libraries(faifocode_machine_preparation_tests PRIVATE
    Qt6::Test faifocode_desktop_support)

faifocode_add_gui_test(faifocode_machine_paging_tests MachineTranscriptPagingTest.cpp
    FakeMachineBackend.h MachineHosts.h)
target_link_libraries(faifocode_machine_paging_tests PRIVATE
    Qt6::Test
    faifocode_desktop_support
)

# faifocode_pro#598: remote transcripts through This Mac's rich renderer.
faifocode_add_gui_test(faifocode_machine_rich_transcript_tests MachineRichTranscriptTest.cpp
    FakeMachineBackend.h MachineHosts.h MachineTranscriptRows.h)
target_link_libraries(faifocode_machine_rich_transcript_tests PRIVATE
    Qt6::Test
    faifocode_desktop_support
)

faifocode_add_gui_test(faifocode_machine_queued_actions_tests MachineQueuedActionsTest.cpp
    FakeMachineBackend.h MachineHosts.h)
target_link_libraries(faifocode_machine_queued_actions_tests PRIVATE
    Qt6::Test
    faifocode_desktop_support
)

# specs/003: the app's window with several stand-in machines.
faifocode_add_gui_test(faifocode_machine_sidebar_window_tests MachineSidebarWindowTest.cpp
    daemon/FakeSshLink.h)
target_include_directories(faifocode_machine_sidebar_window_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR})
# Records the test's own disk access through Qt's file engine.
find_package(Qt6 QUIET OPTIONAL_COMPONENTS CorePrivate)
target_link_libraries(faifocode_machine_sidebar_window_tests PRIVATE
    Qt6::CorePrivate
    Qt6::Test
    faifocode_desktop_shell
)

# specs/003 as a whole: one window over three real engines with a stand-in provider.
faifocode_add_gui_test(faifocode_one_window_end_to_end_tests OneWindowEndToEndTest.cpp
    daemon/FakeSshLink.h)
target_include_directories(faifocode_one_window_end_to_end_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/daemon)
target_link_libraries(faifocode_one_window_end_to_end_tests PRIVATE
    Qt6::Test
    faifocode_desktop_shell
    faifocode_remote_ssh_backend
)
target_compile_definitions(faifocode_one_window_end_to_end_tests PRIVATE
    FAIFOCODE_TEST_DAEMON="$<TARGET_FILE:faifocode_fixture_daemon>")
add_dependencies(faifocode_one_window_end_to_end_tests faifocode_fixture_daemon)

# Its measurements (docs/testing.md). Built only on request, and never run by ctest.
qt_add_executable(faifocode_one_window_benchmark EXCLUDE_FROM_ALL OneWindowBenchmark.cpp
    daemon/FakeSshLink.h)
faifocode_enable_warnings(faifocode_one_window_benchmark)
target_include_directories(faifocode_one_window_benchmark PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(faifocode_one_window_benchmark PRIVATE Qt6::Test faifocode_desktop_shell)

faifocode_add_gui_test(faifocode_relay_machines_window_tests RelayMachinesWindowTest.cpp
    FakeMachineBackend.h daemon/FakeSshLink.h)
target_include_directories(faifocode_relay_machines_window_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(faifocode_relay_machines_window_tests PRIVATE
    Qt6::Test
    faifocode_desktop_shell
)

faifocode_add_gui_test(faifocode_machine_window_tests MachineWindowTest.cpp FakeMachineBackend.h)
target_include_directories(faifocode_machine_window_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(faifocode_machine_window_tests PRIVATE
    Qt6::Test
    faifocode_desktop_shell
)

# ADR 0144: files read again on activation. Freed memory is overwritten, so that reading a tab or
# window that closed meanwhile fails instead of finding its old bytes.
faifocode_add_gui_test(faifocode_machine_activation_tests MachineActivationTest.cpp)
target_include_directories(faifocode_machine_activation_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(faifocode_machine_activation_tests PRIVATE
    Qt6::Test
    faifocode_desktop_shell
)
set_property(TEST faifocode_machine_activation_tests APPEND PROPERTY
    ENVIRONMENT "MallocScribble=1" "MALLOC_PERTURB_=165")

# docs/git.md: a diff a machine's window waits for while its connection is lost.
faifocode_add_gui_test(faifocode_machine_diff_tests MachineDiffTest.cpp)
target_include_directories(faifocode_machine_diff_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(faifocode_machine_diff_tests PRIVATE
    Qt6::Test
    faifocode_desktop_shell
)

# ADR 0144: another machine's images and links, with a different file at the same path here.
faifocode_add_gui_test(faifocode_machine_images_tests MachineImagesTest.cpp)
target_link_libraries(faifocode_machine_images_tests PRIVATE
    Qt6::Test
    faifocode_desktop_shell
)

# The window's side of fs.watch against a fake daemon that does not answer, or gets too much.
faifocode_add_gui_test(faifocode_machine_watch_client_tests MachineWatchTest.cpp)
target_link_libraries(faifocode_machine_watch_client_tests PRIVATE
    Qt6::Test
    faifocode_desktop_shell
)

# A terminal of another machine against a fake daemon: open, input, reconnect, end.
faifocode_add_gui_test(faifocode_daemon_pty_backend_tests DaemonPtyBackendTest.cpp)
target_link_libraries(faifocode_daemon_pty_backend_tests PRIVATE
    Qt6::Test
    faifocode_remote_terminal
)

# A machine's Atlas bundles: the copy viewers read, the list and the browser viewer.
faifocode_add_gui_test(faifocode_machine_atlas_tests MachineAtlasTest.cpp)
target_link_libraries(faifocode_machine_atlas_tests PRIVATE
    Qt6::Test
    faifocode_desktop_shell
    faifocode_atlas
)

faifocode_add_gui_test(faifocode_machine_atlas_card_tests MachineAtlasCardTest.cpp)
target_include_directories(faifocode_machine_atlas_card_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(faifocode_machine_atlas_card_tests PRIVATE
    Qt6::Test
    faifocode_desktop_shell
)

faifocode_add_gui_test(faifocode_machine_file_system_tests MachineFileSystemTest.cpp)
target_link_libraries(faifocode_machine_file_system_tests PRIVATE
    Qt6::Test
    faifocode_desktop_shell
)

faifocode_add_gui_test(faifocode_machine_search_matcher_tests MachineSearchMatcherTest.cpp)
target_link_libraries(faifocode_machine_search_matcher_tests PRIVATE
    Qt6::Test
    faifocode_desktop_shell
)

# The check of macOS file change reports that the end-to-end test makes first.
faifocode_add_gui_test(faifocode_file_event_health_tests FileEventHealthTest.cpp FileEventHealth.h)
target_link_libraries(faifocode_file_event_health_tests PRIVATE Qt6::Test)

# #419 end to end: the window over a real daemon behind a loopback sshd, and over the
# loopback relay (tests/daemon/SyntheticRelay.h). Needs sshd for the SSH case.
faifocode_add_gui_test(faifocode_machine_end_to_end_tests MachineEndToEndTest.cpp)
target_include_directories(faifocode_machine_end_to_end_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/daemon)
# The Relay case keeps credentials in memory, never in the login keychain.
target_sources(faifocode_machine_end_to_end_tests PRIVATE daemon/cloud-privacy/MemoryCredentials.cpp)
target_link_libraries(faifocode_machine_end_to_end_tests PRIVATE
    Qt6::Test
    faifocode_desktop_shell
    faifocode_remote_ssh_backend
    faifocode_remote_control
)
target_compile_definitions(faifocode_machine_end_to_end_tests PRIVATE
    FAIFOCODE_TEST_DAEMON="$<TARGET_FILE:faifocode_fixture_daemon>")
add_dependencies(faifocode_machine_end_to_end_tests faifocode_fixture_daemon)

# Images from the composer to the same loopback daemon, and to a fake older one.
faifocode_add_gui_test(faifocode_machine_image_send_tests MachineImageSendTest.cpp
    FakeMachineBackend.h)
target_include_directories(faifocode_machine_image_send_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/daemon)
target_link_libraries(faifocode_machine_image_send_tests PRIVATE
    Qt6::Test
    faifocode_ai
    faifocode_remote_ssh_backend
)
target_compile_definitions(faifocode_machine_image_send_tests PRIVATE
    FAIFOCODE_TEST_DAEMON="$<TARGET_FILE:faifocode_fixture_daemon>")
add_dependencies(faifocode_machine_image_send_tests faifocode_fixture_daemon)

# ADR 0110: Check again on a provider setup guide, over a fake daemon.
faifocode_add_gui_test(faifocode_provider_recheck_tests ProviderRecheckTest.cpp)
target_include_directories(faifocode_provider_recheck_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/daemon)
target_link_libraries(faifocode_provider_recheck_tests PRIVATE
    Qt6::Quick
    Qt6::Test
    faifocode_ai
    faifocode_remote_ssh_backend
    FaifoCodeCM::ui
)

# Claude installed while the app runs: the model list and the team dialogs over a fake daemon.
faifocode_add_gui_test(faifocode_team_models_tests TeamModelsTest.cpp)
target_include_directories(faifocode_team_models_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/daemon)
target_link_libraries(faifocode_team_models_tests PRIVATE
    Qt6::Test
    faifocode_desktop_shell
    faifocode_remote_ssh_backend
)

# ADR 0144: Schedules and Pull requests of a machine window, over the same loopback sshd.
faifocode_add_gui_test(faifocode_machine_services_end_to_end_tests MachineServicesEndToEndTest.cpp)
target_include_directories(faifocode_machine_services_end_to_end_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/daemon)
target_link_libraries(faifocode_machine_services_end_to_end_tests PRIVATE
    Qt6::Test
    faifocode_desktop_shell
    faifocode_remote_ssh_backend
)
target_compile_definitions(faifocode_machine_services_end_to_end_tests PRIVATE
    FAIFOCODE_TEST_DAEMON="$<TARGET_FILE:faifocode_fixture_daemon>")
add_dependencies(faifocode_machine_services_end_to_end_tests faifocode_fixture_daemon)

# A real shell of a real faifoengine in the machine's window: Linux only, elsewhere the refusal.
faifocode_add_gui_test(faifocode_machine_terminal_end_to_end_tests MachineTerminalEndToEndTest.cpp)
target_include_directories(faifocode_machine_terminal_end_to_end_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/daemon)
target_link_libraries(faifocode_machine_terminal_end_to_end_tests PRIVATE
    Qt6::Test
    faifocode_desktop_shell
    faifocode_remote_ssh_backend
)
target_compile_definitions(faifocode_machine_terminal_end_to_end_tests PRIVATE
    FAIFOCODE_TEST_DAEMON="$<TARGET_FILE:faifocode_fixture_daemon>")
add_dependencies(faifocode_machine_terminal_end_to_end_tests faifocode_fixture_daemon)

# The Atlases of a machine window, over the same loopback sshd.
faifocode_add_gui_test(faifocode_machine_atlas_end_to_end_tests MachineAtlasEndToEndTest.cpp)
target_include_directories(faifocode_machine_atlas_end_to_end_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/daemon)
target_link_libraries(faifocode_machine_atlas_end_to_end_tests PRIVATE
    Qt6::Test
    faifocode_desktop_shell
    faifocode_atlas
    faifocode_remote_ssh_backend
)
target_compile_definitions(faifocode_machine_atlas_end_to_end_tests PRIVATE
    FAIFOCODE_TEST_DAEMON="$<TARGET_FILE:faifocode_fixture_daemon>")
add_dependencies(faifocode_machine_atlas_end_to_end_tests faifocode_fixture_daemon)

faifocode_add_gui_test(faifocode_linux_machines_tests LinuxMachinesSectionTest.cpp)
target_include_directories(faifocode_linux_machines_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(faifocode_linux_machines_tests PRIVATE
    Qt6::Test
    faifocode_desktop_support
)

# Connections' SSH route against SshMachineBackend with a fake daemon behind a fake link.
faifocode_add_gui_test(faifocode_linux_ssh_machines_tests LinuxSshMachinesTest.cpp)
target_include_directories(faifocode_linux_ssh_machines_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(faifocode_linux_ssh_machines_tests PRIVATE
    Qt6::Test
    faifocode_desktop_support
)

# Connections' Relay route against fake Relay links: state, entitlement, presence, pending.
faifocode_add_gui_test(faifocode_linux_relay_machines_tests LinuxRelayMachinesTest.cpp)
target_link_libraries(faifocode_linux_relay_machines_tests PRIVATE
    Qt6::Test
    faifocode_desktop_support
)

# The daemon's rule arithmetic beside the window's: both must name the same next run.
faifocode_add_gui_test(faifocode_schedule_client_tests ScheduleClientTest.cpp
    "${PROJECT_SOURCE_DIR}/apps/daemon/src/schedule/ScheduleRule.cpp")
target_include_directories(faifocode_schedule_client_tests PRIVATE
    "${PROJECT_SOURCE_DIR}/apps/daemon/src")
faifocode_add_gui_test(faifocode_composer_schedule_tests ComposerScheduleTest.cpp)
target_link_libraries(faifocode_composer_schedule_tests PRIVATE Qt6::Test Qt6::Quick faifocode_desktop_support)
target_link_libraries(faifocode_schedule_client_tests PRIVATE Qt6::Test faifocode_desktop_support)

faifocode_add_gui_test(faifocode_schedule_window_tests ScheduleWindowTest.cpp)
target_link_libraries(faifocode_schedule_window_tests PRIVATE Qt6::Test faifocode_desktop_support)

add_subdirectory(daemon)

# The GUI tests above that write script fixtures need the launcher too when only they are built.
if(TARGET faifocode_script_launcher)
    foreach(target IN ITEMS
            faifocode_agent_shell_tests
            faifocode_agent_tests
            faifocode_browser_tabs_path_tests
            faifocode_conversation_attention_tests
            faifocode_machine_end_to_end_tests
            faifocode_managed_background_e2e_tests
            faifocode_rate_limits_tests
            faifocode_transcript_file_opening_tests
            faifocode_working_line_tests
            faifocode_attachment_send_tests)
        if(TARGET ${target})
            add_dependencies(${target} faifocode_script_launcher)
        endif()
    endforeach()
endif()

if(TARGET faifocode_task_command_fixture)
    add_dependencies(faifocode_managed_background_e2e_tests faifocode_task_command_fixture)
endif()

# Its provider is a script fixture: like those in tests/daemon, it cannot run without the launcher.
if(WIN32 AND NOT TARGET faifocode_script_launcher)
    set_tests_properties(faifocode_managed_background_e2e_tests PROPERTIES DISABLED TRUE)
endif()

if(APPLE)
    add_test(
        NAME faifocode_macos_bundle_layout_tests
        COMMAND "${CMAKE_COMMAND}"
            "-DFAIFOCODE_APP_BUNDLE=$<TARGET_BUNDLE_DIR:faifocode_pro>"
            "-DFAIFOCODE_PRODUCT_VERSION=${PROJECT_VERSION}"
            "-DFAIFOCODE_CONTROL_URL=${FAIFOCODE_CONTROL_URL}"
            "-DFAIFOCODE_PRODUCTION_RELEASE=${FAIFOCODE_PRODUCTION_RELEASE}"
            "-DFAIFOCODE_AGENT_UPDATES_ENABLED=${FAIFOCODE_AGENT_UPDATES_ENABLED}"
            "-DFAIFOCODE_BUNDLE_CLAUDE=${FAIFOCODE_BUNDLE_CLAUDE}"
            -P "${PROJECT_SOURCE_DIR}/packaging/macos/VerifyBundle.cmake"
    )
endif()

faifocode_add_gui_test(faifocode_execution_worktree_ui_tests ExecutionWorktreeDialogTest.cpp)
target_link_libraries(faifocode_execution_worktree_ui_tests PRIVATE Qt6::Test faifocode_desktop_shell)
faifocode_add_gui_test(faifocode_worktree_setup_dialog_tests WorktreeSetupDialogTest.cpp)
target_link_libraries(faifocode_worktree_setup_dialog_tests PRIVATE Qt6::Test faifocode_desktop_shell)

faifocode_add_gui_test(faifocode_desktop_document_modes_tests DesktopDocumentModesTest.cpp)
target_link_libraries(faifocode_desktop_document_modes_tests PRIVATE Qt6::Test faifocode_desktop_shell)

faifocode_add_gui_test(faifocode_worktree_picker_tests WorktreePickerTest.cpp)
target_link_libraries(faifocode_worktree_picker_tests PRIVATE Qt6::Test faifocode_desktop_shell)

faifocode_add_gui_test(faifocode_activity_group_loader_tests ActivityGroupLoaderTest.cpp)
target_link_libraries(faifocode_activity_group_loader_tests PRIVATE Qt6::Test faifocode_ai)

faifocode_tests_offscreen()
faifocode_label_tests(desktop)
