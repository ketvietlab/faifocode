qt_add_executable(faifocode_repository_metadata_benchmark RepositoryMetadataBenchmark.cpp)
target_link_libraries(faifocode_repository_metadata_benchmark PRIVATE faifocode_desktop_support)
faifocode_enable_warnings(faifocode_repository_metadata_benchmark)

qt_add_executable(faifocode_editor_benchmark EditorBenchmark.cpp)
target_link_libraries(faifocode_editor_benchmark PRIVATE
    Qt6::Widgets
    FaifoCodeCM::editor
)
faifocode_enable_warnings(faifocode_editor_benchmark)

# The terminal alone (core/), offscreen: benchmarks/run-terminal.sh.
qt_add_executable(faifocode_terminal_benchmark TerminalBenchmark.cpp)
target_link_libraries(faifocode_terminal_benchmark PRIVATE
    Qt6::Widgets
    FaifoCodeCM::terminal_ui
)
faifocode_cm_add_bundled_fonts(faifocode_terminal_benchmark faifocode_bundled_fonts)
faifocode_enable_warnings(faifocode_terminal_benchmark)

qt_add_executable(faifocode_agent_benchmark AgentWorkspaceBenchmark.cpp)
target_link_libraries(faifocode_agent_benchmark PRIVATE
    Qt6::Quick
    Qt6::Widgets
    faifocode_ai
    FaifoCodeCM::ui
)
faifocode_enable_warnings(faifocode_agent_benchmark)

qt_add_executable(faifocode_agent_idle_benchmark AgentIdleBenchmark.cpp AgentTranscriptFixture.cpp)
target_link_libraries(faifocode_agent_idle_benchmark PRIVATE
    Qt6::Quick Qt6::Widgets faifocode_ai FaifoCodeCM::ui
)
# The mock's screenshots, for --transcript captures.
target_compile_definitions(faifocode_agent_idle_benchmark PRIVATE
    FAIFOCODE_MOCK_ASSETS="${PROJECT_SOURCE_DIR}/mockups/qt/assets")
faifocode_enable_warnings(faifocode_agent_idle_benchmark)
if(APPLE)
    set_target_properties(faifocode_agent_idle_benchmark PROPERTIES
        MACOSX_BUNDLE TRUE
        MACOSX_BUNDLE_GUI_IDENTIFIER dev.faifocode.benchmark.idle
        MACOSX_BUNDLE_BUNDLE_NAME "FaifoCode Idle Benchmark"
    )
endif()

qt_add_executable(faifocode_daemon_restore_benchmark DaemonRestoreBenchmark.cpp)
target_link_libraries(faifocode_daemon_restore_benchmark PRIVATE
    Qt6::Core
    faifocode_ai
    faifocode_daemon_core
)
faifocode_enable_warnings(faifocode_daemon_restore_benchmark)

qt_add_executable(faifocode_conversation_switch_benchmark ConversationSwitchBenchmark.cpp)
target_link_libraries(faifocode_conversation_switch_benchmark PRIVATE
    Qt6::Gui faifocode_ai faifocode_daemon_core
)
faifocode_enable_warnings(faifocode_conversation_switch_benchmark)

qt_add_executable(faifocode_conversation_return_benchmark ConversationReturnBenchmark.cpp)
target_include_directories(faifocode_conversation_return_benchmark PRIVATE
    ${PROJECT_SOURCE_DIR}/apps/daemon/src
)
target_link_libraries(faifocode_conversation_return_benchmark PRIVATE
    Qt6::Quick
    Qt6::Widgets
    faifocode_ai
    faifocode_daemon_core
    FaifoCodeCM::ui
)
faifocode_enable_warnings(faifocode_conversation_return_benchmark)


# Needs a private daemon journal to replay, so it is never part of a default
# build: enable it explicitly when measuring transcript scroll behaviour.
option(FAIFOCODE_BUILD_TRANSCRIPT_SCROLL_BENCH
       "Build the transcript scroll benchmark (requires a local daemon journal to run)" OFF)
if(FAIFOCODE_BUILD_TRANSCRIPT_SCROLL_BENCH)
    qt_add_executable(faifocode_transcript_scroll_benchmark TranscriptScrollBenchmark.cpp)
    target_include_directories(faifocode_transcript_scroll_benchmark PRIVATE
        ${PROJECT_SOURCE_DIR}/apps/daemon/src
    )
    target_link_libraries(faifocode_transcript_scroll_benchmark PRIVATE
        Qt6::Quick
        Qt6::Widgets
        faifocode_ai
        faifocode_daemon_core
        FaifoCodeCM::ui
    )
    faifocode_enable_warnings(faifocode_transcript_scroll_benchmark)

    # Synthetic journal for the benchmark above, so it can run without a real one.
    qt_add_executable(faifocode_synthetic_transcript_journal SyntheticTranscriptJournal.cpp)
    target_include_directories(faifocode_synthetic_transcript_journal PRIVATE
        ${PROJECT_SOURCE_DIR}/apps/daemon/src
    )
    target_link_libraries(faifocode_synthetic_transcript_journal PRIVATE faifocode_daemon_core)
    faifocode_enable_warnings(faifocode_synthetic_transcript_journal)
endif()

# Large-install scale: the sidebar offscreen, and a journal for the real app.
qt_add_executable(faifocode_sidebar_scale_benchmark SidebarScaleBenchmark.cpp)
target_link_libraries(faifocode_sidebar_scale_benchmark PRIVATE faifocode_desktop_shell)
faifocode_enable_warnings(faifocode_sidebar_scale_benchmark)

# Thousands of conversations over many repositories, for sidebar and restore scale.
qt_add_executable(faifocode_large_workspace_journal LargeWorkspaceJournal.cpp)
target_include_directories(faifocode_large_workspace_journal PRIVATE
    ${PROJECT_SOURCE_DIR}/apps/daemon/src
)
target_link_libraries(faifocode_large_workspace_journal PRIVATE faifocode_daemon_core)
faifocode_enable_warnings(faifocode_large_workspace_journal)
