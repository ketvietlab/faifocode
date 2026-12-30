set(faifocode_pairing_qr_source src/remote/PairingQrCode.cpp)
set(faifocode_title_bar_source src/ui/MacTitleBarStub.cpp)
if(APPLE)
    set(faifocode_pairing_qr_source src/remote/PairingQrCode.mm)
    set(faifocode_title_bar_source src/ui/MacTitleBar.mm)
    set_source_files_properties(src/ui/MacTitleBar.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
endif()

add_library(faifocode_desktop_support STATIC
    src/machine/MachineAttachmentPanel.cpp
    src/machine/MachineAttachmentPanel.h
    src/machine/MachineApprovalCard.cpp
    src/machine/MachineApprovalCard.h
    src/machine/MachineApprovalCards.cpp
    src/machine/MachineApprovalCards.h
    src/machine/MachineCatalog.cpp
    src/machine/MachineCatalog.h
    src/machine/MachineComposition.cpp
    src/machine/MachineComposition.h
    src/machine/MachineConversationActions.cpp
    src/machine/MachineConversationActions.h
    src/machine/MachineConversationSession.cpp
    src/machine/MachineConversationSession.h
    src/machine/MachineRichTranscript.cpp
    src/machine/MachineRichTranscript.h
    src/machine/MachineSelection.cpp
    src/machine/MachineSelection.h
    src/machine/MachineSidebar.cpp
    src/machine/MachineSidebar.h
    src/machine/MachineTranscript.cpp
    src/machine/MachineTranscript.h
    src/machine/MachineWorkspaceView.cpp
    src/machine/MachineWorkspacePreparation.cpp
    src/machine/MachineWorkspaceToast.cpp
    src/machine/MachineWorkspaceView.h
    src/remote/PairingQrCode.h
    ${faifocode_pairing_qr_source}
    ${faifocode_title_bar_source}
    src/ui/MacTitleBar.h
    src/ui/TitleBand.cpp
    src/ui/TitleBand.h
    src/ui/AppMenu.cpp
    src/ui/AppMenu.h
    src/ui/CaptionButtons.cpp
    src/ui/CaptionButtons.h
    src/ui/OneBandHeader.cpp
    src/ui/OneBandHeader.h
    src/ui/ShownDialogs.cpp
    src/ui/ShownDialogs.h
    src/ui/WindowFrameLayout.cpp
    src/ui/WindowFrameLayout.h
    src/ui/WindowsTitleBar.cpp
    src/ui/WindowsTitleBar.h
    src/remote/RemoteControlView.cpp
    src/remote/RemoteControlView.h
    src/remote/AccountEntitlements.h
    src/remote/LinuxConnectDialog.cpp
    src/remote/LinuxConnectDialog.h
    src/remote/LinuxMachineModel.cpp
    src/remote/LinuxMachineModel.h
    src/remote/LinuxMachineRow.cpp
    src/remote/LinuxMachineRow.h
    src/remote/LinuxMachines.cpp
    src/remote/LinuxMachines.h
    src/remote/LinuxMachinesSection.cpp
    src/remote/LinuxMachinesSection.h
    src/remote/LinuxRelayMachines.cpp
    src/remote/LinuxRelayMachines.h
    src/remote/LinuxSshInstall.cpp
    src/remote/LinuxDaemonInstallCard.cpp
    src/remote/LinuxDaemonInstallCard.h
    src/remote/LinuxSshMachines.cpp
    src/remote/LinuxSshMachines.h
    src/remote/RemoteActivitySection.cpp
    src/remote/RemoteActivitySection.h
    src/remote/RemoteConnectionsIntro.cpp
    src/remote/RemoteConnectionsIntro.h
    src/app/RepositoryMetadataStore.cpp
    src/app/RepositoryMetadataStore.h
    src/app/DesktopSession.h
    src/app/RepositoryRouter.cpp
    src/app/RepositoryRouter.h
    src/app/SpotlightDialog.cpp
    src/app/SpotlightDialog.h
    src/app/PullRequestsPane.cpp
    src/app/PullRequestsPane.h
    src/app/WorkspacePullRequestFeed.cpp
    src/app/WorkspacePullRequestFeed.h
    src/app/WaitingBadge.cpp
    src/app/WaitingBadge.h
    src/app/MainWindowAttention.cpp
    src/attention/AttentionBoard.cpp
    src/attention/AttentionBoard.h
    src/attention/AttentionCounts.h
    src/attention/AttentionMemory.cpp
    src/attention/AttentionMemory.h
    src/attention/AttentionModel.cpp
    src/attention/AttentionModel.h
    src/attention/AttentionActions.cpp
    src/attention/AttentionCard.cpp
    src/attention/AttentionCard.h
    src/attention/AttentionPage.cpp
    src/attention/AttentionSections.cpp
    src/attention/AttentionPage.h
    src/attention/AttentionPullRequests.cpp
    src/attention/AttentionQuestions.cpp
    src/attention/AttentionPullRequests.h
    src/attention/AttentionRow.cpp
    src/attention/AttentionRow.h
    src/workspace/ActivityBar.cpp
    src/workspace/AttentionBell.cpp
    src/workspace/ConnectionsButton.cpp
    src/workspace/ActivityBarAppearance.cpp
    src/workspace/ActivityBarReveal.cpp
    src/workspace/SidebarChrome.cpp
    src/workspace/SidebarChrome.h
    src/workspace/SidebarControls.cpp
    src/workspace/SidebarControls.h
    src/workspace/ActivityBar.h
    src/workspace/AttentionBell.h
    src/workspace/ConnectionsButton.h
    src/workspace/SymbolIcons.h
    src/workspace/SidebarRepositoryListFilter.cpp
    src/workspace/SidebarFilterText.h
    src/workspace/SidebarRepositoryList.cpp
    src/workspace/SidebarRepositoryNames.cpp
    src/workspace/SidebarRepositoryNames.h
    src/workspace/SidebarRepositoryList.h
    src/workspace/SidebarRepositoryListDetail.h
    src/workspace/SidebarRepositoryListLayout.cpp
    src/workspace/SidebarRepositoryListGroups.cpp
    src/workspace/SidebarRepositoryListReveal.cpp
    src/workspace/SidebarRepositoryListRows.cpp
    src/workspace/SidebarRepositoryListSelection.cpp
    src/workspace/SidebarRepositoryListChildren.cpp
    src/workspace/SidebarRepositoryListMembers.cpp
    src/workspace/SidebarStatusMarks.cpp
    src/workspace/SidebarStatusMarks.h
    src/workspace/SidebarFoldRow.cpp
    src/workspace/SidebarMachineHeader.cpp
    src/workspace/SidebarMachineHeader.h
    src/workspace/SidebarMachineSettings.cpp
    src/workspace/SidebarMachineSettings.h
    src/workspace/SidebarSection.h
    src/workspace/SidebarSections.cpp
    src/workspace/SidebarSections.h
    src/workspace/SidebarFoldRow.h
    src/workspace/SidebarRepositoryListTeams.cpp
    src/workspace/SidebarRepositoryListOrder.cpp
    src/workspace/SidebarRepositoryOrder.cpp
    src/workspace/SidebarRepositoryOrder.h
    src/workspace/SidebarRepositoryPins.cpp
    src/workspace/SidebarRepositoryPins.h
    src/workspace/SidebarPinMark.cpp
    src/workspace/SidebarPinMark.h
    src/teams/TeamDirectory.cpp
    src/teams/TeamDirectoryDecisions.cpp
    src/teams/TeamDirectory.h
    src/schedules/ComposerSchedule.cpp
    src/schedules/ComposerSchedule.h
    src/schedules/ScheduleClient.cpp
    src/schedules/ScheduleClient.h
    src/schedules/ScheduleRules.cpp
    src/schedules/ScheduleRules.h
    src/schedules/ScheduleEditor.cpp
    src/schedules/ScheduleEditor.h
    src/schedules/ScheduleWindow.cpp
    src/schedules/ScheduleWindow.h
    src/schedules/ScheduleWindowView.cpp
    src/schedules/ScheduleWindows.cpp
    src/schedules/ScheduleWindows.h
    src/teams/TeamDeleteWorktrees.cpp
    src/teams/TeamDeleteWorktrees.h
    src/teams/TeamMenus.cpp
    src/teams/TeamSettingsMenu.cpp
    src/teams/TeamSettingsMenu.h
    src/teams/TeamSharedRules.cpp
    src/teams/TeamSharedRules.h
    src/teams/TeamMenus.h
    src/teams/TeamModels.h
    src/teams/SidebarAgentChange.cpp
    src/teams/SidebarAgentChange.h
    src/teams/SidebarAgentChangeDialog.cpp
    src/teams/SidebarAgentChangeDialog.h
    src/teams/SidebarBulkActions.cpp
    src/teams/SidebarBulkActions.h
    src/teams/NewTeamForm.cpp
    src/teams/NewTeamForm.h
    src/teams/TeamAgentDialog.cpp
    src/teams/TeamAgentRules.cpp
    src/teams/TeamAgentRules.h
    src/teams/TeamProviderDialog.cpp
    src/teams/TeamProviderDialog.h
    src/teams/TeamAgentDialog.h
    src/teams/TeamDeveloperRows.cpp
    src/teams/TeamDeveloperRows.h
    src/teams/TeamDialogs.cpp
    src/teams/TeamGoal.h
    src/teams/TeamGoal.cpp
    src/teams/TeamDialogs.h
    src/teams/TeamEnterpriseNotice.cpp
    src/teams/TeamEnterpriseNotice.h
    src/teams/TeamPage.cpp
    src/teams/TeamPagePlanning.cpp
    src/teams/TeamPagePlanDocument.cpp
    src/teams/TeamPagePlanPullRequest.cpp
    src/teams/TeamPagePlanningCard.cpp
    src/teams/TeamPlanningDependencyAdvice.cpp
    src/teams/TeamPagePlanningRead.cpp
    src/teams/TeamPlanningHistory.cpp
    src/teams/TeamPlanningRecovery.cpp
    src/teams/TeamPlanningHistory.h
    src/teams/TeamPlanningParts.cpp
    src/teams/TeamPlanningParts.h
    src/teams/TeamPlanningText.cpp
    src/teams/TeamPlanningText.h
    src/teams/TeamPlanningWorkflow.cpp
    src/teams/TeamPlanningWorkflow.h
    src/teams/TeamPage.h
    src/teams/TeamPageParts.cpp
    src/teams/TeamPageParts.h
    src/teams/TeamPageSections.cpp
    src/teams/TeamDecisionView.cpp
    src/teams/TeamDecisionView.h
    src/teams/TeamPageDecisionTrail.cpp
    src/teams/TeamPageDecisions.cpp
    src/teams/TeamPageTasks.cpp
    src/teams/TeamPageCleanup.cpp
    src/teams/TeamPageStorage.cpp
    src/teams/TeamPageRefresh.cpp
    src/teams/TeamWorktreeDialog.cpp
    src/teams/TeamWorktreeRemoveAll.cpp
    src/teams/TeamWorktreeDialog.h
    src/teams/TeamCommands.cpp
    src/teams/TeamTaskDialog.cpp
    src/teams/TeamTaskSteps.cpp
    src/teams/TeamTaskSteps.h
    src/teams/TeamTaskDialog.h
    src/teams/TeamTaskDialogActions.cpp
    src/teams/TeamTaskEditDialog.cpp
    src/teams/TeamTaskForms.h
    src/teams/TeamTaskStateDialogs.cpp
    src/teams/TeamTaskStepRemoval.cpp
    src/teams/TeamRepositorySettings.cpp
    src/teams/TeamRefreshDialog.cpp
    src/teams/TeamRefreshDialogs.h
    src/teams/TeamRefreshDraft.cpp
    src/teams/TeamRefreshDraft.h
    src/teams/TeamRoundsDialog.cpp
    src/teams/TeamRepositorySettings.h
    src/teams/TeamReviewSettings.cpp
    src/teams/TeamReviewSettings.h
    src/teams/TeamAgentLabel.cpp
    src/teams/TeamAgentLabel.h
    src/teams/TeamContextLimits.cpp
    src/teams/TeamContextLimits.h
    src/teams/TeamContextLimitField.cpp
    src/teams/TeamContextLimitField.h
    src/teams/TeamContextSettings.cpp
    src/teams/TeamContextSettings.h
    src/teams/TeamDialogBody.cpp
    src/teams/TeamDialogBody.h
    src/teams/TeamFieldGrid.cpp
    src/teams/TeamFieldGrid.h
    src/teams/TeamKeyboardToolTip.cpp
    src/teams/TeamKeyboardToolTip.h
    src/teams/TeamMembersFields.cpp
    src/teams/TeamMembersFields.h
    src/teams/TeamLeaderHoldField.cpp
    src/teams/TeamLeaderHoldField.h
    src/teams/TeamLeaderUpdates.cpp
    src/teams/TeamLeaderUpdates.h
    src/teams/TeamTurnBudget.cpp
    src/teams/TeamTurnBudget.h
)
target_link_libraries(faifocode_desktop_support PUBLIC
    Qt6::Network
    Qt6::Sql
    Qt6::Svg
    Qt6::Widgets
    faifocode_ai
    faifocode_remote
    faifocode_remote_control
    faifocode_team_language
    faifocode_remote_ssh_backend
    faifocode_tool_locations
    faifocode_typography
    FaifoCodeCM::git
    FaifoCodeCM::ui
    FaifoCodeCM::workspace
)
if(APPLE)
    target_link_libraries(faifocode_desktop_support PUBLIC "-framework CoreImage" "-framework AppKit")
endif()
if(UNIX)
    # Used by the app on Linux only; built on macOS too so its tests run there.
    target_sources(faifocode_desktop_support PRIVATE src/app/AppInstance.cpp src/app/AppInstance.h)
endif()
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    find_package(Qt6 6.11 REQUIRED COMPONENTS DBus GuiPrivate)
    target_sources(faifocode_desktop_support PRIVATE
        src/app/EmbeddedWindowInput.cpp src/app/EmbeddedWindowInput.h
        src/app/LinuxDisplay.cpp src/app/LinuxDisplay.h
        src/app/LinuxFileDialogs.cpp src/app/LinuxFileDialogs.h
        src/app/LinuxLauncherBadge.cpp src/app/LinuxLauncherBadge.h
        src/ui/LinuxButtonSettings.cpp src/ui/LinuxButtonSettings.h
        src/ui/LinuxMoveResize.cpp src/ui/LinuxMoveResize.h
        src/ui/LinuxTitleBar.cpp src/ui/LinuxTitleBar.h)
    # libxcb asks the X11 window manager what it can do. Qt's X11 plugin loads it as well; the
    # development package is listed in docs/development.md.
    find_library(FAIFOCODE_XCB_LIBRARY xcb REQUIRED)
    find_path(FAIFOCODE_XCB_INCLUDE_DIR xcb/xcb.h REQUIRED)
    target_include_directories(faifocode_desktop_support PRIVATE "${FAIFOCODE_XCB_INCLUDE_DIR}")
    target_link_libraries(faifocode_desktop_support PUBLIC Qt6::DBus
        PRIVATE Qt6::GuiPrivate "${FAIFOCODE_XCB_LIBRARY}")
endif()
target_include_directories(faifocode_desktop_support PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>"
)
target_compile_definitions(faifocode_desktop_support PUBLIC
    $<$<AND:$<BOOL:${FAIFOCODE_ENABLE_REMOTE_DEMO}>,$<CONFIG:Debug>>:FAIFOCODE_REMOTE_DEMO_AVAILABLE=1>
)
faifocode_enable_warnings(faifocode_desktop_support)
if(NOT APPLE)
    target_link_libraries(faifocode_desktop_support PRIVATE faifocode_qrcodegen)
endif()
# Connections before sign-in shows the Qt mock's captures, kept in one place for both.
qt_add_resources(faifocode_desktop_support "faifocode_connections_intro"
    PREFIX "/connections"
    BASE "${PROJECT_SOURCE_DIR}/mockups/qt/assets/connections"
    FILES
        "${PROJECT_SOURCE_DIR}/mockups/qt/assets/connections/desktop-question-dark.png"
        "${PROJECT_SOURCE_DIR}/mockups/qt/assets/connections/desktop-question-light.png"
        "${PROJECT_SOURCE_DIR}/mockups/qt/assets/connections/mobile-question-dark.png"
        "${PROJECT_SOURCE_DIR}/mockups/qt/assets/connections/mobile-question-light.png"
)

# ADR 0019: the process-wide in-app updater. Without a configured feed, or off macOS, it is a
# disabled implementation that never contacts a server; on Windows it also says whether the
# Microsoft Store or the user installs new versions.
add_library(faifocode_app_updater STATIC
    src/update/AppUpdater.cpp
    src/update/AppUpdater.h
)
target_link_libraries(faifocode_app_updater
    PUBLIC Qt6::Core faifocode_store_updates PRIVATE Qt6::Gui)
target_sources(faifocode_app_updater PRIVATE
    src/update/StoreAppUpdater.cpp
    src/update/StoreAppUpdater.h
)
if(WIN32)
    target_sources(faifocode_app_updater PRIVATE src/update/WindowsAppUpdater.cpp)
endif()
target_include_directories(faifocode_app_updater PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>"
)
if(FAIFOCODE_UPDATES_ENABLED)
    target_sources(faifocode_app_updater PRIVATE src/update/SparkleAppUpdater.mm)
    set_source_files_properties(src/update/SparkleAppUpdater.mm
        PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    target_compile_definitions(faifocode_app_updater PRIVATE FAIFOCODE_HAS_SPARKLE=1)
    target_link_libraries(faifocode_app_updater PUBLIC faifocode_sparkle "-framework Foundation")
endif()
faifocode_enable_warnings(faifocode_app_updater)

add_library(faifocode_desktop_shell STATIC
    src/app/ArchivedSettingsPage.cpp
    src/app/ArchivedSettingsPage.h
    src/app/AgentWorktreeCreator.cpp
    src/app/AgentWorktreeCreator.h
    src/app/AtlasBuilderTab.cpp
    src/app/AtlasBuilderTab.h
    src/app/AtlasConversationPanel.cpp
    src/app/AtlasConversationPanel.h
    src/app/ExecutionWorktreeDialog.cpp
    src/app/ExecutionWorktreeDialog.h
    src/app/WorktreeSetupDialog.cpp
    src/app/WorktreeSetupDialog.h
    src/app/WorktreeSetupForm.h
    src/app/WorktreeSetupHeld.cpp
    src/app/WorktreeSetupHeld.h
    src/app/WorktreeSetupText.cpp
    src/app/WorktreeSetupText.h
    src/app/AgentWorktreeDialog.cpp
    src/app/AgentWorktreeDialog.h
    src/app/MainWindowAppearance.cpp
    src/app/MainWindow.cpp
    src/app/MainWindow.h
    src/app/MainWindowActions.cpp
    src/app/SupportPage.cpp
    src/app/SupportPage.h
    src/app/MainWindowStorage.cpp
    src/app/MainWindowAccount.cpp
    src/app/MainWindowCompact.cpp
    src/app/MainWindowConversationViews.cpp
    src/app/ConversationViewLayout.cpp
    src/app/ConversationViewLayout.h
    src/app/MainWindowChrome.cpp
    src/app/MainWindowAgent.cpp
    src/app/MainWindowConversationActions.cpp
    src/app/MainWindowBulkActions.cpp
    src/app/ConversationMenu.cpp
    src/app/MainWindowTeams.cpp
    src/app/MainWindowPlanning.cpp
    src/app/MainWindowSchedules.cpp
    src/app/MainWindowTranscriptLinks.cpp
    src/app/TranscriptFileType.cpp
    src/app/TranscriptFileType.h
    src/app/MainWindowAtlas.cpp
    src/app/MainWindowAtlasResults.cpp
    src/app/MainWindowMachineAtlas.cpp
    src/app/MainWindowDefinition.cpp
    src/app/MainWindowDocuments.cpp
    src/app/MainWindowLayout.cpp
    src/app/MainWindowNavigation.cpp
    src/app/MainWindowPanels.cpp
    src/app/MainWindowTerminalSend.cpp
    src/app/MainWindowDetailActions.cpp
    src/app/TabScrollButtons.cpp
    src/app/MainWindowWorkReport.cpp
    src/app/MainWindowBrowserTabs.cpp
    src/browser/BrowserPageView.cpp
    src/browser/BrowserPageWidgets.cpp
    src/browser/BrowserTabs.cpp
    src/app/MainWindowPullRequests.cpp
    src/app/DesktopWindow.cpp
    src/app/DesktopWindow.h
    src/app/MachineWindows.cpp
    src/app/RelayMachines.cpp
    src/app/MainWindowSidebarRequests.cpp
    src/app/SidebarSelection.cpp
    src/app/WindowFrame.cpp
    src/app/WindowFrame.h
    src/app/WorkbenchHost.h
    src/app/MachineFileSystem.cpp
    src/app/MachineAtlasResults.cpp
    src/app/MachineTerminals.cpp
    src/app/MachineWatch.cpp
    src/app/MachineSearch.cpp
    src/app/MachineSearchMatcher.cpp
    src/app/MainWindowMachineSearch.cpp
    src/app/MainWindowMachine.cpp
    src/app/MainWindowMachineDiff.cpp
    src/app/MainWindowMachineWindow.cpp
    src/app/MainWindowMachineWorktrees.cpp
    src/app/MainWindowMachineFiles.cpp
    src/app/MainWindowMachineTerminal.cpp
    src/app/MainWindowMachineLinks.cpp
    src/app/MachineTranscriptLink.cpp
    src/app/MachineTranscriptLink.h
    src/app/MainWindowMachineWatch.cpp
    src/app/MainWindowRemote.cpp
    src/app/MainWindowSidebar.cpp
    src/app/MainWindowRepositoryRemoval.cpp
    src/app/MainWindowSearch.cpp
    src/app/MainWindowWorkspace.cpp
    src/app/MainWindowWorktrees.cpp
    src/app/SettingsAccountPage.cpp
    src/app/SettingsAccountPage.h
    src/app/SettingsBrowserPage.cpp
    src/app/SettingsBrowserPage.h
    src/app/SettingsClaudeAnalytics.cpp
    src/app/SettingsClaudeAnalytics.h
    src/app/SettingsClaudeCredentials.cpp
    src/app/SettingsClaudeCredentials.h
    src/app/SettingsComputerPage.cpp
    src/app/SettingsComputerPage.h
    src/app/SettingsIdleCompaction.cpp
    src/app/SettingsIdleCompaction.h
    src/app/SettingsStoragePage.cpp
    src/app/SettingsStorageOverview.cpp
    src/app/SettingsStoragePage.h
    src/app/SettingsLeaderUpdates.cpp
    src/app/SettingsLeaderUpdates.h
    src/app/SettingsTeamsPage.cpp
    src/app/SettingsTeamsPage.h
    src/runners/RunnerDialogText.cpp
    src/runners/RunnerDialogText.h
    src/runners/RunnerListModel.cpp
    src/runners/RunnerListModel.h
    src/runners/RunnerMessages.cpp
    src/runners/RunnerMessages.h
    src/runners/RunnerPairingDialog.cpp
    src/runners/RunnerPairingDialog.h
    src/runners/RunnerPairingModel.cpp
    src/runners/RunnerPairingModel.h
    src/runners/RunnerRowWidget.cpp
    src/runners/RunnerRowWidget.h
    src/runners/RunnersDaemonLink.cpp
    src/runners/RunnersDaemonLink.h
    src/runners/RunnersRequester.h
    src/runners/SettingsRunnersPage.cpp
    src/runners/SettingsRunnersPage.h
    src/app/AgentInstallPanel.cpp
    src/app/AgentInstallPanel.h
    src/app/CommandBlock.cpp
    src/app/CommandBlock.h
    src/app/ProviderSetupCard.cpp
    src/app/ProviderSetupCard.h
    src/app/SettingsProvidersPage.cpp
    src/app/SettingsProvidersPage.h
    src/app/SettingsUpdatesPage.cpp
    src/app/SettingsUpdatesPage.h
    src/update/StoreUpdateHost.cpp
    src/update/StoreUpdateHost.h
    src/app/AgentConversationWidth.cpp
    src/app/AgentConversationWidth.h
    src/app/SettingsRows.cpp
    src/app/SettingsRows.h
    src/app/SettingsWorkspacePage.cpp
    src/app/SettingsWorkspacePage.h
)
target_link_libraries(faifocode_desktop_shell PUBLIC
    Qt6::Concurrent
    Qt6::Network
    Qt6::Widgets
    faifocode_ai
    faifocode_tool_locations
    faifocode_app_updater
    faifocode_computer_tools
    faifocode_atlas
    faifocode_remote_terminal
    faifocode_desktop_support
    FaifoCodeCM::core
    FaifoCodeCM::editor
    FaifoCodeCM::git
    FaifoCodeCM::git_ui
    FaifoCodeCM::index
    FaifoCodeCM::preview
    FaifoCodeCM::settings_ui
    FaifoCodeCM::terminal
    FaifoCodeCM::ui
    FaifoCodeCM::workspace
)
target_include_directories(faifocode_desktop_shell PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>"
)
faifocode_enable_warnings(faifocode_desktop_shell)

set(faifocode_platform_sources)
if(APPLE)
    set(faifocode_macos_icon "${PROJECT_SOURCE_DIR}/assets/icons/FaifoCode.icns")
    set_source_files_properties(
        "${faifocode_macos_icon}"
        PROPERTIES MACOSX_PACKAGE_LOCATION "Resources"
    )
    list(APPEND faifocode_platform_sources "${faifocode_macos_icon}")
elseif(WIN32)
    list(APPEND faifocode_platform_sources "${PROJECT_SOURCE_DIR}/assets/icons/FaifoCode.rc"
        "${PROJECT_SOURCE_DIR}/packaging/windows/FaifoCode.manifest")
endif()

qt_add_executable(faifocode_pro WIN32 MACOSX_BUNDLE
    src/main.cpp
    src/app/QaSettingsIsolation.cpp
    ${faifocode_platform_sources}
)
target_link_libraries(faifocode_pro PRIVATE faifocode_desktop_shell faifocode_product_version
    FaifoCodeCM::core)
faifocode_enable_warnings(faifocode_pro)

# On the shell library, so its tests draw the same logo as the app.
qt_add_resources(faifocode_desktop_shell "faifocode_brand"
    PREFIX "/brand"
    BASE "${PROJECT_SOURCE_DIR}/assets/brand"
    FILES "${PROJECT_SOURCE_DIR}/assets/brand/faifocode-app-icon.png"
)
qt_add_resources(faifocode_desktop_shell "faifocode_logo"
    PREFIX "/brand"
    BASE "${PROJECT_SOURCE_DIR}/core/assets/brand"
    FILES
        "${PROJECT_SOURCE_DIR}/core/assets/brand/faifocode-logo-dark.svg"
        "${PROJECT_SOURCE_DIR}/core/assets/brand/faifocode-logo-light.svg"
)

# Finder and Explorer show the bundle name; Linux keeps a lowercase name without spaces.
if(APPLE OR WIN32)
    set(faifocode_pro_output_name "FaifoCode")
else()
    set(faifocode_pro_output_name "faifocode-pro")
endif()

set_target_properties(faifocode_pro PROPERTIES
    OUTPUT_NAME "${faifocode_pro_output_name}"
    MACOSX_BUNDLE_BUNDLE_NAME "FaifoCode"
    MACOSX_BUNDLE_GUI_IDENTIFIER "dev.faifocode.pro"
    MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
    MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
)

if(APPLE)
    # Release staging installs only the Runtime component, so the guard must belong to it.
    install(SCRIPT "${PROJECT_SOURCE_DIR}/packaging/macos/CheckFaifoCodeInstallDestination.cmake"
        COMPONENT Runtime
    )
    set_target_properties(faifocode_pro PROPERTIES MACOSX_BUNDLE_ICON_FILE "FaifoCode.icns")

    # Sparkle reads its feed and public key from Info.plist. Automatic checks start on (users
    # turn them off in Settings → Updates), so Sparkle never asks on the second launch.
    set(FAIFOCODE_UPDATE_PLIST_KEYS "")
    if(FAIFOCODE_UPDATES_ENABLED)
        string(CONCAT FAIFOCODE_UPDATE_PLIST_KEYS
            "\t<key>SUFeedURL</key>\n\t<string>${FAIFOCODE_UPDATE_FEED_URL}</string>\n"
            "\t<key>SUPublicEDKey</key>\n\t<string>${FAIFOCODE_UPDATE_PUBLIC_ED_KEY}</string>\n"
            "\t<key>SUEnableAutomaticChecks</key>\n\t<true/>\n"
            "\t<key>SUVerifyUpdateBeforeExtraction</key>\n\t<true/>\n")
    endif()
    configure_file("${PROJECT_SOURCE_DIR}/packaging/macos/Info.plist.in"
        "${CMAKE_CURRENT_BINARY_DIR}/Info.plist.in" @ONLY)
    set_target_properties(faifocode_pro PROPERTIES
        MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_BINARY_DIR}/Info.plist.in"
        INSTALL_RPATH "@executable_path/../Frameworks"
    )

    # The QML files live in faifocode_ai's resource collection rather than in a
    # qt_add_qml_module() owned by the executable. Recording them here gives
    # Qt's deploy scanner both rebuild dependencies and the import roots needed
    # to package the runtime modules used by Agent Workspace.
    file(GLOB faifocode_packaged_qml CONFIGURE_DEPENDS
        "${PROJECT_SOURCE_DIR}/modules/ai/src/agent/qml/*.qml"
    )
    set_property(TARGET faifocode_pro PROPERTY QT_QML_MODULE_QML_FILES
        "${faifocode_packaged_qml}"
    )

    # Keep the per-user daemon inside the application bundle. This gives the
    # user one movable application and ensures Desktop always launches the
    # helper from the same product version before falling back to development
    # installations on PATH.
    #
    # ADR 0009: JavaScript trees must not live in Contents/Helpers (codesign
    # treats every file there as nested code). The Claude sidecar is JS +
    # node_modules in Resources; Node is reused from faifocode-browser. It is
    # installed after install(TARGETS faifocode_pro), below.
    add_custom_target(faifocode_bundle_daemon ALL
        COMMAND "${CMAKE_COMMAND}" -E make_directory
            "$<TARGET_BUNDLE_DIR:faifocode_pro>/Contents/Helpers"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            "$<TARGET_FILE:faifoengine>"
            "$<TARGET_BUNDLE_DIR:faifocode_pro>/Contents/Helpers/$<TARGET_FILE_NAME:faifoengine>"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            "$<TARGET_FILE:faifocode_job_executor>"
            "$<TARGET_BUNDLE_DIR:faifocode_pro>/Contents/Helpers/$<TARGET_FILE_NAME:faifocode_job_executor>"
        COMMAND "${CMAKE_COMMAND}" -E rm -rf
            "$<TARGET_BUNDLE_DIR:faifocode_pro>/Contents/Resources/claude-sidecar"
        COMMAND /bin/cp -R "${FAIFOCODE_CLAUDE_SIDECAR_STAGE}"
            "$<TARGET_BUNDLE_DIR:faifocode_pro>/Contents/Resources/claude-sidecar"
        COMMAND "${CMAKE_COMMAND}" -E rm -rf
            "$<TARGET_BUNDLE_DIR:faifocode_pro>/Contents/Resources/agent-skills"
        COMMAND "${CMAKE_COMMAND}" -E copy_directory
            "${PROJECT_SOURCE_DIR}/assets/agent-skills"
            "$<TARGET_BUNDLE_DIR:faifocode_pro>/Contents/Resources/agent-skills"
        DEPENDS faifocode_pro faifoengine faifocode_job_executor faifocode_stage_claude_sidecar
        VERBATIM
    )
    # ADR 0030: FaifoComputer is a separately signed app nested in Contents/Helpers so TCC
    # attributes Screen Recording and Accessibility to it. TCC keys grants to the signature's
    # designated requirement: an ad-hoc identity resets them on every rebuild.
    option(FAIFOCODE_BUNDLE_COMPUTER_AGENT
        "Build FaifoComputer.app (Swift) into FaifoCode.app/Contents/Helpers" ON)
    set(FAIFOCODE_COMPUTER_SIGN_IDENTITY "-" CACHE STRING
        "codesign identity for FaifoComputer.app; '-' signs ad hoc")
    if(FAIFOCODE_BUNDLE_COMPUTER_AGENT)
        add_custom_target(faifocode_bundle_computer_agent ALL
            COMMAND "${PROJECT_SOURCE_DIR}/apps/computer/scripts/build-app.sh"
                --identity "${FAIFOCODE_COMPUTER_SIGN_IDENTITY}"
                --out "$<TARGET_BUNDLE_DIR:faifocode_pro>/Contents/Helpers"
                --scratch "${CMAKE_CURRENT_BINARY_DIR}/computer-swift"
            DEPENDS faifocode_pro
            USES_TERMINAL
            VERBATIM
        )
        # ditto keeps the nested app's own signature.
        install(CODE "
            set(computer_destination \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/FaifoCode.app/Contents/Helpers/FaifoComputer.app\")
            file(REMOVE_RECURSE \"\${computer_destination}\")
            execute_process(
                COMMAND /usr/bin/ditto \"$<TARGET_BUNDLE_DIR:faifocode_pro>/Contents/Helpers/FaifoComputer.app\" \"\${computer_destination}\"
                RESULT_VARIABLE computer_copy_result)
            if(NOT computer_copy_result EQUAL 0)
                message(FATAL_ERROR \"Unable to embed FaifoComputer.app\")
            endif()"
            COMPONENT Runtime
        )
    endif()
    # ADR 0009: the browser.v0 runtime (pinned Node + apps/browser production
    # dependencies + skill) lives in Contents/Resources/faifocode-browser. It is
    # not in Contents/Helpers because codesign treats every file there as nested
    # code and refuses the JavaScript tree. Staging
    # needs a build-host node (>= 22) and network for the pinned, sha256-checked
    # Node archive and npm packages, unless FAIFOCODE_BROWSER_RUNTIME_DIR points at
    # an already staged runtime (CI) or FAIFOCODE_NODE_CACHE holds the archive.
    if(CMAKE_BUILD_TYPE STREQUAL "Release")
        set(faifocode_bundle_browser_runtime_default ON)
    else()
        set(faifocode_bundle_browser_runtime_default OFF)
    endif()
    option(FAIFOCODE_BUNDLE_BROWSER_RUNTIME
        "Bundle the browser.v0 runtime in FaifoCode.app/Contents/Resources/faifocode-browser"
        ${faifocode_bundle_browser_runtime_default})
    set(FAIFOCODE_BROWSER_RUNTIME_DIR "" CACHE PATH
        "Prebuilt staged browser runtime to bundle instead of running package-runtime.mjs")
    set(FAIFOCODE_NODE_CACHE "" CACHE PATH
        "Directory holding the pinned Node.js archive for package-runtime.mjs")

    if(FAIFOCODE_BUNDLE_BROWSER_RUNTIME)
        set(faifocode_browser_app_dir "${PROJECT_SOURCE_DIR}/apps/browser")
        message(STATUS
            "FAIFOCODE_BUNDLE_BROWSER_RUNTIME=ON: staging the browser runtime needs a build-host "
            "node >= 22 and network (nodejs.org, npm registry), unless FAIFOCODE_BROWSER_RUNTIME_DIR "
            "points at a staged runtime or FAIFOCODE_NODE_CACHE holds the pinned Node archive "
            "(npm packages still need network). Pass -DFAIFOCODE_BUNDLE_BROWSER_RUNTIME=OFF to skip.")
        if(CMAKE_OSX_ARCHITECTURES)
            set(faifocode_browser_runtime_arch "${CMAKE_OSX_ARCHITECTURES}")
        else()
            set(faifocode_browser_runtime_arch "${CMAKE_SYSTEM_PROCESSOR}")
        endif()
        if(faifocode_browser_runtime_arch MATCHES "^(x86_64|AMD64)$")
            set(faifocode_browser_runtime_arch x64)
        elseif(faifocode_browser_runtime_arch MATCHES "^(arm64|aarch64)$")
            set(faifocode_browser_runtime_arch arm64)
        endif()
        set(faifocode_browser_runtime_platform "darwin-${faifocode_browser_runtime_arch}")
        include("${PROJECT_SOURCE_DIR}/cmake/FaifoCodeBrowserRuntime.cmake")
        if(FAIFOCODE_BROWSER_RUNTIME_DIR)
            if(NOT EXISTS "${FAIFOCODE_BROWSER_RUNTIME_DIR}/runtime.json")
                message(FATAL_ERROR
                    "FAIFOCODE_BROWSER_RUNTIME_DIR has no runtime.json: ${FAIFOCODE_BROWSER_RUNTIME_DIR}")
            endif()
            faifocode_browser_check_runtime_manifest("${faifocode_browser_app_dir}"
                "${FAIFOCODE_BROWSER_RUNTIME_DIR}" "${faifocode_browser_runtime_platform}")
            option(FAIFOCODE_BROWSER_RUNTIME_ALLOW_STALE
                "Bundle a prebuilt browser runtime whose sources differ from this checkout" OFF)
            faifocode_browser_check_runtime("${faifocode_browser_app_dir}"
                "${FAIFOCODE_BROWSER_RUNTIME_DIR}" "${FAIFOCODE_BROWSER_RUNTIME_ALLOW_STALE}")
            set(faifocode_browser_runtime_stage "${FAIFOCODE_BROWSER_RUNTIME_DIR}")
            set(faifocode_browser_runtime_stamp "${FAIFOCODE_BROWSER_RUNTIME_DIR}/runtime.json")
        else()
            find_program(FAIFOCODE_NODE_EXECUTABLE node
                HINTS /opt/homebrew/bin /usr/local/bin
                DOC "Build-host Node.js used only to run package-runtime.mjs")
            if(NOT FAIFOCODE_NODE_EXECUTABLE)
                message(FATAL_ERROR
                    "FAIFOCODE_BUNDLE_BROWSER_RUNTIME needs a build-host node or FAIFOCODE_BROWSER_RUNTIME_DIR")
            endif()
            set(faifocode_browser_runtime_stage "${CMAKE_BINARY_DIR}/browser-runtime/faifocode-browser")
            set(faifocode_browser_runtime_stamp "${CMAKE_BINARY_DIR}/browser-runtime/staged.stamp")
            file(GLOB_RECURSE faifocode_browser_runtime_inputs CONFIGURE_DEPENDS
                "${faifocode_browser_app_dir}/src/*"
                "${faifocode_browser_app_dir}/.claude/skills/faifocode-browser/*"
            )
            set(faifocode_node_cache_argument)
            if(FAIFOCODE_NODE_CACHE)
                set(faifocode_node_cache_argument --node-cache "${FAIFOCODE_NODE_CACHE}")
            endif()
            add_custom_command(
                # runtime.json is an output too, so a deleted or partial stage dir is
                # re-staged even when the stamp survives.
                OUTPUT "${faifocode_browser_runtime_stamp}" "${faifocode_browser_runtime_stage}/runtime.json"
                COMMAND "${FAIFOCODE_NODE_EXECUTABLE}"
                    "${faifocode_browser_app_dir}/scripts/package-runtime.mjs"
                    --out "${faifocode_browser_runtime_stage}" ${faifocode_node_cache_argument}
                COMMAND "${CMAKE_COMMAND}" -E touch "${faifocode_browser_runtime_stamp}"
                DEPENDS
                    "${faifocode_browser_app_dir}/scripts/package-runtime.mjs"
                    "${faifocode_browser_app_dir}/scripts/runtime-smoke.mjs"
                    "${faifocode_browser_app_dir}/runtime/node-runtime.json"
                    "${faifocode_browser_app_dir}/package.json"
                    "${faifocode_browser_app_dir}/package-lock.json"
                    ${faifocode_browser_runtime_inputs}
                COMMENT "Staging bundled browser runtime"
                VERBATIM
            )
        endif()

        # Sources or the runtime can change after configure: check again before every bundle
        # and install (#94). A custom target always runs.
        set(faifocode_browser_runtime_check
            "${CMAKE_COMMAND}" "-DFAIFOCODE_BROWSER_APP_DIR=${faifocode_browser_app_dir}"
            "-DFAIFOCODE_BROWSER_RUNTIME_DIR=${faifocode_browser_runtime_stage}"
            "-DFAIFOCODE_BROWSER_RUNTIME_ALLOW_STALE=${FAIFOCODE_BROWSER_RUNTIME_ALLOW_STALE}"
            -P "${PROJECT_SOURCE_DIR}/cmake/FaifoCodeBrowserRuntime.cmake")
        add_custom_target(faifocode_check_browser_runtime
            COMMAND ${faifocode_browser_runtime_check}
            DEPENDS "${faifocode_browser_runtime_stamp}"
            COMMENT "Checking the browser runtime against this checkout"
            VERBATIM
        )
        set(faifocode_browser_runtime_bundle_dir
            "$<TARGET_BUNDLE_DIR:faifocode_pro>/Contents/Resources/faifocode-browser")
        add_custom_target(faifocode_bundle_browser_runtime ALL
            COMMAND "${CMAKE_COMMAND}" -E rm -rf "${faifocode_browser_runtime_bundle_dir}"
            # cp -R keeps the executable bit of bin/node and never follows links.
            COMMAND /bin/cp -R "${faifocode_browser_runtime_stage}" "${faifocode_browser_runtime_bundle_dir}"
            DEPENDS faifocode_pro faifocode_bundle_daemon faifocode_check_browser_runtime
                "${faifocode_browser_runtime_stamp}"
            COMMENT "Copying browser runtime into FaifoCode.app"
            VERBATIM
        )
    endif()
endif()

install(TARGETS faifocode_pro
    BUNDLE DESTINATION . COMPONENT Runtime
    RUNTIME DESTINATION bin
    COMPONENT Runtime
)
if(UNIX AND NOT APPLE)
    # The desktop entry and the hicolor icons (assets/icons/generate-app-icons.sh).
    install(FILES "${PROJECT_SOURCE_DIR}/packaging/linux/faifocode-pro.desktop"
        DESTINATION share/applications COMPONENT Runtime)
    install(DIRECTORY "${PROJECT_SOURCE_DIR}/packaging/linux/hicolor/"
        DESTINATION share/icons/hicolor COMPONENT Runtime)
    include("${PROJECT_SOURCE_DIR}/packaging/linux/DesktopRuntime.cmake")
elseif(WIN32)
    # The Agent Workspace and Atlas QML live in resource collections, which windeployqt cannot
    # see: hand them to the QML import scanner so the Windows install deploys QtQuick.Controls,
    # Layouts, Effects and QtWebView (packaging/windows/WindowsDeploy.cmake), as Linux does.
    file(GLOB faifocode_windows_qml CONFIGURE_DEPENDS
        "${PROJECT_SOURCE_DIR}/modules/ai/src/agent/qml/*.qml")
    list(APPEND faifocode_windows_qml "${PROJECT_SOURCE_DIR}/packaging/linux/RuntimeImports.qml")
    set_property(TARGET faifocode_pro PROPERTY QT_QML_MODULE_QML_FILES "${faifocode_windows_qml}")
    set_property(TARGET faifocode_pro PROPERTY QT_QML_IMPORT_SCANNER_EXTRA_ROOT_PATHS
        "${PROJECT_SOURCE_DIR}/modules/ai/src/agent/qml")
endif()

if(APPLE AND FAIFOCODE_BUNDLE_BROWSER_RUNTIME)
    # After install(TARGETS faifocode_pro): the bundle it copies embeds the runtime of its last build,
    # which can predate the staged one. The staged runtime is checked, replaces the installed one
    # (no files of the older one remain), and what was installed is checked again (#94).
    set(faifocode_installed_browser_runtime
        "\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/FaifoCode.app/Contents/Resources/faifocode-browser")
    foreach(faifocode_browser_runtime_phase IN ITEMS staged installed)
        if(faifocode_browser_runtime_phase STREQUAL "staged")
            set(faifocode_checked_runtime "${faifocode_browser_runtime_stage}")
        else()
            set(faifocode_checked_runtime "${faifocode_installed_browser_runtime}")
        endif()
        set(faifocode_browser_runtime_check_${faifocode_browser_runtime_phase} "
            execute_process(
                COMMAND \"${CMAKE_COMMAND}\"
                    \"-DFAIFOCODE_BROWSER_APP_DIR=${faifocode_browser_app_dir}\"
                    \"-DFAIFOCODE_BROWSER_RUNTIME_DIR=${faifocode_checked_runtime}\"
                    \"-DFAIFOCODE_BROWSER_RUNTIME_ALLOW_STALE=${FAIFOCODE_BROWSER_RUNTIME_ALLOW_STALE}\"
                    -P \"${PROJECT_SOURCE_DIR}/cmake/FaifoCodeBrowserRuntime.cmake\"
                RESULT_VARIABLE faifocode_check_result)
            if(NOT faifocode_check_result EQUAL 0)
                message(FATAL_ERROR
                    \"The ${faifocode_browser_runtime_phase} browser runtime does not match this checkout\")
            endif()")
    endforeach()
    install(CODE "${faifocode_browser_runtime_check_staged}
        file(REMOVE_RECURSE \"${faifocode_installed_browser_runtime}\")"
        COMPONENT Runtime
    )
    install(DIRECTORY "${faifocode_browser_runtime_stage}/"
        DESTINATION "FaifoCode.app/Contents/Resources/faifocode-browser"
        USE_SOURCE_PERMISSIONS
        COMPONENT Runtime
    )
    install(CODE "${faifocode_browser_runtime_check_installed}" COMPONENT Runtime)
endif()

if(APPLE)
    # After install(TARGETS faifocode_pro) for the same reason: the bundle embeds the Claude sidecar and
    # the bundled agent skills of its last
    # build. Installed before it, a tree changed since was overwritten file by file with the
    # older one, and files the new one no longer has remained. Each now replaces the installed
    # copy (#124). Desktop and the daemon find the skills at ../Resources/agent-skills.
    install(CODE "file(REMOVE_RECURSE
        \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/FaifoCode.app/Contents/Resources/claude-sidecar\"
        \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/FaifoCode.app/Contents/Resources/agent-skills\")"
        COMPONENT Runtime
    )
    install(DIRECTORY "${FAIFOCODE_CLAUDE_SIDECAR_STAGE}/"
        DESTINATION "FaifoCode.app/Contents/Resources/claude-sidecar"
        USE_SOURCE_PERMISSIONS
        COMPONENT Runtime
    )
    install(DIRECTORY "${PROJECT_SOURCE_DIR}/assets/agent-skills"
        DESTINATION "FaifoCode.app/Contents/Resources"
        COMPONENT Runtime
    )
endif()

if(APPLE)
    install(TARGETS faifoengine faifocode_job_executor
        RUNTIME DESTINATION "FaifoCode.app/Contents/Helpers"
        COMPONENT Runtime
    )
    if(FAIFOCODE_UPDATES_ENABLED)
        # ditto keeps the framework's symlinks and the signatures of its nested Autoupdate and
        # Updater.app. It must be in place before the Qt deploy script below runs.
        install(CODE "
            set(sparkle_destination \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/FaifoCode.app/Contents/Frameworks/Sparkle.framework\")
            file(REMOVE_RECURSE \"\${sparkle_destination}\")
            execute_process(
                COMMAND /usr/bin/ditto \"${FAIFOCODE_SPARKLE_FRAMEWORK}\" \"\${sparkle_destination}\"
                RESULT_VARIABLE sparkle_copy_result)
            if(NOT sparkle_copy_result EQUAL 0)
                message(FATAL_ERROR \"Unable to embed Sparkle.framework\")
            endif()"
            COMPONENT Runtime
        )
    endif()
    install(FILES "${PROJECT_SOURCE_DIR}/LICENSE" "${PROJECT_SOURCE_DIR}/THIRD_PARTY_NOTICES.md"
        DESTINATION "FaifoCode.app/Contents/Resources/licenses"
        COMPONENT Runtime
    )
    install(DIRECTORY "${PROJECT_SOURCE_DIR}/third_party/licenses/"
        DESTINATION "FaifoCode.app/Contents/Resources/licenses"
        COMPONENT Runtime
    )

    # macdeployqt otherwise copies every plugin associated with a linked Qt
    # framework. Homebrew's Qt build includes optional PDF and virtual-keyboard
    # plugins whose frameworks are not installed, so deploy only the runtime
    # plugins FaifoCode actually uses and pass them back to macdeployqt for rpath
    # rewriting and signing.
    include("${PROJECT_SOURCE_DIR}/core/cmake/InstallMacQtPlugin.cmake")
    set(faifocode_installed_qt_plugins)
    faifocode_install_qt_plugin(FaifoCode.app Qt6::QCocoaIntegrationPlugin platforms)
    faifocode_install_qt_plugin(FaifoCode.app Qt6::QSQLiteDriverPlugin sqldrivers)
    faifocode_install_qt_plugin(FaifoCode.app Qt6::QSvgIconPlugin iconengines)
    faifocode_install_qt_plugin(FaifoCode.app Qt6::QGifPlugin imageformats)
    faifocode_install_qt_plugin(FaifoCode.app Qt6::QJpegPlugin imageformats)
    faifocode_install_qt_plugin(FaifoCode.app Qt6::QSvgPlugin imageformats)
    faifocode_install_qt_plugin(FaifoCode.app Qt6::QAppleNetworkInformationPlugin networkinformation)
    faifocode_install_qt_plugin(FaifoCode.app Qt6::QSecureTransportBackendPlugin tls)
    faifocode_install_qt_plugin(FaifoCode.app Qt6::QMacStylePlugin styles)
    faifocode_install_qt_plugin(FaifoCode.app Qt6::QDarwinWebViewPlugin webview)
    # Quoted one by one: the bundle name has a space.
    set(faifocode_installed_qt_plugin_arguments "")
    foreach(faifocode_plugin IN LISTS faifocode_installed_qt_plugins)
        string(APPEND faifocode_installed_qt_plugin_arguments " \"${faifocode_plugin}\"")
    endforeach()

    set_property(TARGET faifocode_pro PROPERTY QT_QML_IMPORT_SCANNER_EXTRA_ROOT_PATHS
        "${PROJECT_SOURCE_DIR}/modules/ai/src/agent/qml"
    )
    include("${PROJECT_SOURCE_DIR}/cmake/ComponentSbom.cmake")
    faifocode_component_sbom_script(faifocode_sbom_script PRODUCT desktop)
    # What the bundle's Qt libraries are cut down to; a build that names no architecture
    # compiles for the machine it runs on.
    set(faifocode_bundle_architectures "${CMAKE_OSX_ARCHITECTURES}")
    if(NOT faifocode_bundle_architectures)
        set(faifocode_bundle_architectures "${CMAKE_HOST_SYSTEM_PROCESSOR}")
    endif()
    # Use an explicit deploy script so Homebrew's symlinked QML plugins can be
    # materialized before macdeployqt inspects and rewrites their dependencies.
    # Copying those symlinks verbatim would leave a package tied to /opt/homebrew.
    qt6_generate_deploy_script(
        TARGET faifocode_pro
        NAME faifocode_qml_app
        OUTPUT_SCRIPT faifocode_qt_deploy_script
        CONTENT "
qt6_deploy_qml_imports(TARGET faifocode_pro PLUGINS_FOUND plugins_found)
set(FAIFOCODE_QML_IMPORTS_FILE
    \"${CMAKE_CURRENT_BINARY_DIR}/.qt/qml_imports/faifocode_pro_build.cmake\")
set(FAIFOCODE_BUNDLE_PLUGIN_DIR
    \"\${QT_DEPLOY_PREFIX}/FaifoCode.app/Contents/PlugIns\")
include(\"${PROJECT_SOURCE_DIR}/packaging/macos/MaterializeQmlPlugins.cmake\")
qt6_deploy_runtime_dependencies(
    EXECUTABLE \"FaifoCode.app\"
    ADDITIONAL_MODULES \${plugins_found} ${faifocode_installed_qt_plugin_arguments}
    NO_PLUGINS
    NO_TRANSLATIONS
    DEPLOY_TOOL_OPTIONS
        \"-executable=FaifoCode.app/Contents/Helpers/faifoengine\"
        \"-executable=FaifoCode.app/Contents/Helpers/faifocode_job_executor\"
)
set(FAIFOCODE_APP_BUNDLE \"\${QT_DEPLOY_PREFIX}/FaifoCode.app\")
set(FAIFOCODE_BUNDLE_ARCHITECTURES \"${faifocode_bundle_architectures}\")
include(\"${PROJECT_SOURCE_DIR}/packaging/macos/ThinQtBundle.cmake\")
set(SBOM_STAGE \"\${FAIFOCODE_APP_BUNDLE}\")
include(\"${faifocode_sbom_script}\")
set(FAIFOCODE_BUNDLE_CHANGED TRUE)
include(\"${PROJECT_SOURCE_DIR}/packaging/macos/SignDeployedFrameworks.cmake\")"
    )
    install(SCRIPT "${faifocode_qt_deploy_script}" COMPONENT Runtime)

    configure_file(
        "${PROJECT_SOURCE_DIR}/packaging/macos/VerifyInstalledBundle.cmake.in"
        "${CMAKE_CURRENT_BINARY_DIR}/VerifyInstalledBundle.cmake"
        @ONLY
    )
    install(SCRIPT "${CMAKE_CURRENT_BINARY_DIR}/VerifyInstalledBundle.cmake"
        COMPONENT Runtime
    )
endif()
