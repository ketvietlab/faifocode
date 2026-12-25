cmake_minimum_required(VERSION 3.24)


project(
    FaifoCodeCM
    VERSION 0.3.6
    DESCRIPTION "A fast, lightweight, cross-platform text editor"
    LANGUAGES C CXX
)

option(FAIFOCODE_CM_BUILD_APP "Build the FaifoCode desktop application" ON)
option(FAIFOCODE_CM_BUILD_TESTS "Build FaifoCode tests" ON)
option(FAIFOCODE_CM_BUILD_BENCHMARKS "Build FaifoCode performance benchmarks" OFF)
if(APPLE)
    option(FAIFOCODE_CM_BUILD_TERMINAL_APP
        "Build the standalone FaifoTerm application" ON
    )
else()
    option(FAIFOCODE_CM_BUILD_TERMINAL_APP
        "Build the standalone FaifoTerm application" OFF
    )
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTOUIC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

include(cmake/MsvcOptions.cmake)

find_package(Qt6 6.8 REQUIRED COMPONENTS Core Gui Widgets Core5Compat Svg SvgWidgets Concurrent Sql)

include(cmake/CompilerCache.cmake)
include(cmake/Dependencies.cmake)
include(cmake/BundledFonts.cmake)
include(cmake/Warnings.cmake)
include(cmake/ThemeInput.cmake)

add_library(faifocode_ui STATIC
    src/ui/ChromeGeometry.cpp
    src/ui/ChromeGeometry.h
    src/ui/MessageDialog.cpp
    src/ui/MessageDialog.h
    src/ui/FindReplaceBar.cpp
    src/ui/FindReplaceBar.h
    src/ui/Theme.cpp
    src/ui/Theme.h
    src/ui/theme/ColorScheme.cpp
    src/ui/theme/ColorScheme.h
    src/ui/theme/ColorSchemeTokens.h
    src/ui/theme/ColorSchemeCatalog.cpp
    src/ui/theme/ColorSchemeCatalog.h
    src/ui/theme/ThemeSelection.cpp
    src/ui/theme/ThemeSelection.h
    src/ui/theme/ThemeSchemeController.cpp
    src/ui/theme/ThemeSchemeController.h
    src/ui/theme/ColorSchemeKitAdapter.cpp
    src/ui/theme/ColorSchemeKitAdapter.h
    src/ui/theme/SchemeDocumentSyntax.cpp
    src/ui/theme/SchemeDocumentSyntax.h
    src/ui/InterfaceZoom.h
    src/ui/TypeScale.h
    src/ui/BundledFonts.cpp
    src/ui/BundledFonts.h
    src/ui/EmphasisWeight.cpp
    src/ui/EmphasisWeight.h
    src/ui/BrandLockup.cpp
    src/ui/BrandLockup.h
    src/ui/AboutDialog.cpp
    src/ui/AboutDialog.h
)
target_link_libraries(faifocode_ui PUBLIC Qt6::Widgets PRIVATE Qt6::Concurrent Qt6::Svg PUBLIC FaifoQt::Tokens FaifoQt::Icons FaifoQt::Widgets)
set(faifocode_about_identity "${CMAKE_CURRENT_BINARY_DIR}/generated/AboutSourceIdentity.h")
file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/generated")
add_custom_target(faifocode_about_source_identity
    COMMAND "${CMAKE_COMMAND}" "-DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}"
        "-DOUTPUT=${faifocode_about_identity}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/GenerateSourceIdentity.cmake"
    BYPRODUCTS "${faifocode_about_identity}"
    VERBATIM)
add_dependencies(faifocode_ui faifocode_about_source_identity)
target_include_directories(faifocode_ui PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_include_directories(faifocode_ui PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>"
)
faifocode_enable_warnings(faifocode_ui)
qt_add_resources(faifocode_ui "color_schemes"
    PREFIX "/color-schemes"
    BASE "${CMAKE_CURRENT_SOURCE_DIR}/resources/color-schemes"
    FILES resources/color-schemes/light.ketscheme.json resources/color-schemes/dark.ketscheme.json
          resources/color-schemes/FaifoDesign-LICENSE.txt resources/color-schemes/SOURCE.json
          resources/color-schemes/vscode-dark-2026.ketscheme.json
          resources/color-schemes/vscode-light-2026.ketscheme.json
          resources/color-schemes/darcula.ketscheme.json
          resources/color-schemes/intellij-light.ketscheme.json
          resources/color-schemes/dracula.ketscheme.json
          resources/color-schemes/one-dark-pro.ketscheme.json
          resources/color-schemes/nord.ketscheme.json
          resources/color-schemes/solarized-dark.ketscheme.json
)
add_library(FaifoCodeCM::ui ALIAS faifocode_ui)

add_library(faifocode_vscode_import STATIC
    src/ui/theme/vscode/VsCodeImporter.h
    src/ui/theme/vscode/VsCodeImporter.cpp
    src/ui/theme/vscode/VsCodeImport_p.h
    src/ui/theme/vscode/VsCodeMapping.h
    src/ui/theme/vscode/VsCodeColors.cpp
    src/ui/theme/vscode/VsCodeScopes.cpp
    src/ui/theme/vscode/VsCodePlist.cpp
    src/ui/theme/vscode/VsCodeSession.cpp
)
target_link_libraries(faifocode_vscode_import PUBLIC faifocode_ui PRIVATE faifocode_theme_io)
faifocode_enable_warnings(faifocode_vscode_import)
add_library(FaifoCodeCM::vscode_import ALIAS faifocode_vscode_import)

add_library(faifocode_jetbrains_import STATIC
    src/ui/theme/import/JetBrainsImporter.h
    src/ui/theme/import/JetBrainsImporter.cpp
    src/ui/theme/import/JetBrainsImport_p.h
    src/ui/theme/import/JetBrainsMapping.h
    src/ui/theme/import/JetBrainsCommon.cpp
    src/ui/theme/import/JetBrainsEditor.cpp
    src/ui/theme/import/JetBrainsUi.cpp
)
target_link_libraries(faifocode_jetbrains_import PUBLIC faifocode_ui PRIVATE faifocode_theme_io)
faifocode_enable_warnings(faifocode_jetbrains_import)
add_library(FaifoCodeCM::jetbrains_import ALIAS faifocode_jetbrains_import)


add_library(faifocode_core STATIC
    src/core/Document.cpp
    src/core/Document.h
    src/core/GitInspection.cpp
    src/core/GitInspection.h
    src/core/PathLinks.cpp
    src/core/PathLinks.h
    src/core/WorkspaceFileSystem.h
    src/core/ProductData.cpp
    src/core/ProductData.h
)
target_link_libraries(faifocode_core PUBLIC Qt6::Core)
target_include_directories(faifocode_core PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>"
)
faifocode_enable_warnings(faifocode_core)
add_library(FaifoCodeCM::core ALIAS faifocode_core)

add_library(faifocode_git STATIC
    src/git/GitRevisionContent.cpp
    src/git/GitRevisionContent.h
    src/git/GitCommand.cpp
    src/git/GitCommand.h
    src/git/GitInspectionCommand.cpp
    src/git/GitInspectionCommand.h
    src/git/GitLocation.cpp
    src/git/GitLocation.h
    src/git/GitLocationParser.cpp
    src/git/GitLocationParser.h
    src/git/GitParser.cpp
    src/git/GitParser.h
    src/git/GitService.cpp
    src/git/GitServiceMutations.cpp
    src/git/GitService.h
    src/git/GitTypes.h
)
target_link_libraries(faifocode_git PUBLIC Qt6::Core faifocode_core)
target_include_directories(faifocode_git PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>"
)
faifocode_enable_warnings(faifocode_git)
add_library(FaifoCodeCM::git ALIAS faifocode_git)

# Listing and searching a workspace's files, without widgets: the panels here and Pro's daemon
# (for a machine window) share one implementation.
add_library(faifocode_workspace_search STATIC
    src/workspace/WorkspaceFileIndex.cpp
    src/workspace/WorkspaceFileIndex.h
    src/workspace/WorkspaceSearch.cpp
    src/workspace/WorkspaceSearch.h
)
target_link_libraries(faifocode_workspace_search PUBLIC faifocode_core)
faifocode_enable_warnings(faifocode_workspace_search)
add_library(FaifoCodeCM::workspace_search ALIAS faifocode_workspace_search)

add_library(faifocode_workspace STATIC
    src/workspace/ExplorerPanel.cpp
    src/workspace/ExplorerPanelRows.cpp
    src/workspace/ExplorerPanelEntry.cpp
    src/workspace/ExplorerPanelTransfer.cpp
    src/workspace/ExplorerPanelMachine.cpp
    src/workspace/FileTransfer.cpp
    src/workspace/FileTransfer.h
    src/workspace/ExplorerPanel.h
    src/workspace/FuzzyMatcher.cpp
    src/workspace/FuzzyMatcher.h
    src/workspace/QuickOpenPopup.cpp
    src/workspace/QuickOpenPopup.h
    src/workspace/SearchPanel.cpp
    src/workspace/SearchPanel.h
    src/workspace/WorkspaceFileTreeModel.cpp
    src/workspace/WorkspaceFileTreeModel.h
)
target_link_libraries(faifocode_workspace PUBLIC Qt6::Widgets faifocode_core faifocode_ui
    faifocode_workspace_search)
target_include_directories(faifocode_workspace PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>"
)
faifocode_enable_warnings(faifocode_workspace)
add_library(FaifoCodeCM::workspace ALIAS faifocode_workspace)

include(cmake/ShellIntegration.cmake)

add_library(faifocode_terminal_core STATIC
    src/terminal/PasteGuard.cpp
    src/terminal/PasteGuard.h
    src/terminal/PtyBackend.h
    src/terminal/RunCommand.cpp
    src/terminal/RunCommand.h
    src/terminal/PtyProcess.cpp
    src/terminal/PtyProcess.h
    src/terminal/TerminalCommandBlock.cpp
    src/terminal/TerminalCommandBlock.h
    src/terminal/TerminalCommandLog.cpp
    src/terminal/TerminalCommandLog.h
    src/terminal/TerminalHyperlinks.cpp
    src/terminal/TerminalHyperlinks.h
    src/terminal/TerminalLineMap.cpp
    src/terminal/TerminalLineMap.h
    src/terminal/TerminalLinkFinder.cpp
    src/terminal/TerminalLinkFinder.h
    src/terminal/TerminalLinkPolicy.cpp
    src/terminal/TerminalLinkPolicy.h
    src/terminal/TerminalLinkText.cpp
    src/terminal/TerminalLinkText.h
    src/terminal/TerminalMarks.cpp
    src/terminal/TerminalMarks.h
    src/terminal/TerminalOsc.cpp
    src/terminal/TerminalOsc.h
    src/terminal/TerminalLaunch.h
    src/terminal/TerminalProfile.cpp
    src/terminal/TerminalProfile.h
    src/terminal/TerminalProfileStore.cpp
    src/terminal/TerminalProfileStore.h
    src/terminal/TerminalSession.cpp
    src/terminal/TerminalSession.h
    src/terminal/TerminalSessionCommands.cpp
    src/terminal/TerminalSessionHistory.cpp
    src/terminal/TerminalSessionLinks.cpp
    src/terminal/TerminalSessionLines.cpp
    src/terminal/TerminalSessionMarks.cpp
    src/terminal/TerminalSessionReplay.cpp
    src/terminal/TerminalSessionText.cpp
    src/terminal/TerminalText.h
    src/terminal/notice/CommandNotice.cpp
    src/terminal/notice/CommandNotice.h
    src/terminal/notice/DesktopNotifier.cpp
    src/terminal/notice/DesktopNotifier.h
    src/terminal/TerminalTitle.cpp
    src/terminal/TerminalTitle.h
)
if(WIN32)
    target_sources(faifocode_terminal_core PRIVATE src/terminal/PtyBackendWindows.cpp)
else()
    target_sources(faifocode_terminal_core PRIVATE src/terminal/PtyBackendPosix.cpp)
endif()
target_link_libraries(faifocode_terminal_core PUBLIC
    Qt6::Core faifocode_shell_integration faifocode_vterm)
if(UNIX AND NOT APPLE)
    target_link_libraries(faifocode_terminal_core PRIVATE util)
endif()
target_include_directories(faifocode_terminal_core PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>"
)
faifocode_enable_warnings(faifocode_terminal_core)
add_library(FaifoCodeCM::terminal_core ALIAS faifocode_terminal_core)

add_library(faifocode_terminal_ui STATIC
    src/terminal/TerminalCommandMenu.cpp
    src/terminal/TerminalCommandMenu.h
    src/terminal/TerminalMarkMenus.cpp
    src/terminal/TerminalMarkMenus.h
    src/terminal/PasteQuestion.cpp
    src/terminal/PasteQuestion.h
    src/terminal/PasteSettingsForm.cpp
    src/terminal/PasteSettingsForm.h
    src/terminal/TerminalLinkOpener.cpp
    src/terminal/TerminalLinkOpener.h
    src/terminal/TerminalLinkPointer.cpp
    src/terminal/TerminalLinkPointer.h
    src/terminal/TerminalNotice.cpp
    src/terminal/TerminalNotice.h
    src/terminal/TerminalTab.cpp
    src/terminal/TerminalTab.h
    src/terminal/TerminalTextColors.cpp
    src/terminal/TerminalTextColors.h
    src/terminal/TerminalPanel.cpp
    src/terminal/TerminalPanel.h
    src/terminal/TerminalView.cpp
    src/terminal/TerminalView.h
    src/terminal/TerminalViewCommands.cpp
    src/terminal/TerminalViewContextMenu.cpp
    src/terminal/TerminalViewInput.cpp
    src/terminal/TerminalViewMarks.cpp
    src/terminal/TerminalViewPainting.cpp
    src/terminal/TerminalViewSearch.cpp
    src/terminal/TerminalViewSelection.cpp
    src/terminal/TerminalColorScheme.cpp
    src/terminal/notice/AttentionBadge.cpp
    src/terminal/notice/AttentionBadge.h
    src/terminal/notice/CommandNoticeForm.cpp
    src/terminal/notice/CommandNoticeForm.h
    src/terminal/notice/TerminalAttention.cpp
    src/terminal/notice/TerminalAttention.h
)
target_link_libraries(faifocode_terminal_ui
    PUBLIC Qt6::Widgets faifocode_terminal_core faifocode_ui
)
target_include_directories(faifocode_terminal_ui PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>"
)
faifocode_enable_warnings(faifocode_terminal_ui)
add_library(FaifoCodeCM::terminal_ui ALIAS faifocode_terminal_ui)

# Compatibility target for current consumers. New integrations can choose the
# non-Widgets core or the complete Widgets UI explicitly.
add_library(faifocode_terminal INTERFACE)
target_link_libraries(faifocode_terminal INTERFACE faifocode_terminal_ui)
add_library(FaifoCodeCM::terminal ALIAS faifocode_terminal)

add_library(faifocode_preview STATIC
    src/preview/MarkdownPreviewPane.cpp
    src/preview/MarkdownPreviewPane.h
    src/preview/MarkdownModeController.cpp
    src/preview/MarkdownModeController.h
    src/preview/MermaidDiagramDialog.cpp
    src/preview/MermaidDiagramDialog.h
    src/preview/MermaidLaunch.cpp
    src/preview/MermaidLaunch.h
    src/preview/MermaidRenderer.cpp
    src/preview/MermaidRenderer.h
)
qt_add_resources(faifocode_preview "faifocode_mermaid_themes"
    PREFIX "/faifocode/mermaid"
    BASE "resources/mermaid"
    FILES resources/mermaid/light.json resources/mermaid/dark.json
)
target_link_libraries(faifocode_preview
    PUBLIC Qt6::Widgets Qt6::Svg Qt6::SvgWidgets faifocode_ui
)
target_include_directories(faifocode_preview PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>"
)
faifocode_enable_warnings(faifocode_preview)
add_library(FaifoCodeCM::preview ALIAS faifocode_preview)

# Declarations other files export, for cross-file hover (ADR 0138).
add_library(faifocode_codeindex STATIC
    src/codeindex/DeclarationIndex.cpp
    src/codeindex/DeclarationIndex.h
    src/codeindex/DeclarationStore.cpp
    src/codeindex/DeclarationStore.h
    src/codeindex/ModuleResolver.cpp
    src/codeindex/ModuleResolver.h
)
target_link_libraries(faifocode_codeindex PUBLIC Qt6::Core Qt6::Sql ketplus::syntax)
target_include_directories(faifocode_codeindex PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>"
)
faifocode_enable_warnings(faifocode_codeindex)
add_library(FaifoCodeCM::codeindex ALIAS faifocode_codeindex)

add_library(faifocode_editor STATIC
    src/editor/DefinitionPattern.cpp
    src/editor/DefinitionPattern.h
    src/editor/EditorSettings.cpp
    src/editor/EditorSettings.h
    src/editor/DocumentTab.cpp
    src/editor/DocumentTab.h
    src/editor/EditorSplitPane.cpp
    src/editor/EditorSplitPane.h
    src/editor/EditorViewOptions.cpp
    src/editor/EditorViewOptions.h
    src/editor/EditorWidgetChrome.cpp
    src/editor/EditorWidgetChanges.cpp
    src/editor/EditorWidgetEditing.cpp
    src/editor/IndentationDetection.cpp
    src/editor/LineChanges.cpp
    src/editor/EditorWidget.cpp
    src/editor/EditorColorScheme.cpp
    src/editor/EditorHover.cpp
    src/editor/EditorHover.h
    src/editor/HoverContent.cpp
    src/editor/HoverContent.h
    src/editor/SyntaxRoleAdapter.cpp
    src/editor/SyntaxRoleAdapter.h
    src/editor/EditorFileRefresh.cpp
    src/editor/EditorMarkdown.cpp
    src/editor/EditorWidget.h
    src/editor/LspDefinitionClient.cpp
    src/editor/LspDefinitionClient.h
    src/editor/DocumentFormatControls.cpp
    src/editor/DocumentFormatControls.h
    src/editor/DiskChangePrompt.cpp
    src/editor/DiskChangePrompt.h
    src/editor/TabPaths.cpp
    src/editor/TabPaths.h
    src/editor/SymbolExtractor.cpp
    src/editor/SymbolExtractor.h
    src/editor/SyntaxDefinition.cpp
    src/editor/SyntaxDefinition.h
    src/editor/ImageView.cpp
    src/editor/ImageView.h
    src/editor/MachineImage.cpp
    src/editor/MachineImage.h
)
target_link_libraries(faifocode_editor
    PUBLIC
        Qt6::Widgets
        faifocode_core
        faifocode_preview
        faifocode_scintilla
        faifocode_ui
        ketplus::syntax
    PRIVATE
        faifocode_codeindex
)
target_include_directories(faifocode_editor PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>"
)
faifocode_enable_warnings(faifocode_editor)
add_library(FaifoCodeCM::editor ALIAS faifocode_editor)

add_library(faifocode_index STATIC
    src/index/SymbolIndex.cpp
    src/index/SymbolIndex.h
)
target_link_libraries(faifocode_index PUBLIC Qt6::Core faifocode_editor faifocode_workspace)
target_include_directories(faifocode_index PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>"
)
faifocode_enable_warnings(faifocode_index)
add_library(FaifoCodeCM::index ALIAS faifocode_index)

add_library(faifocode_git_ui STATIC
    src/git/GitChangesPanel.cpp
    src/git/GitChangesPanelActions.cpp
    src/git/GitChangesPanel.h
    src/git/GitDiffHeader.cpp
    src/git/GitDiffHeader.h
    src/git/GitDiffView.cpp
    src/git/GitDiffView.h
)
target_link_libraries(faifocode_git_ui
    PUBLIC Qt6::Widgets faifocode_editor faifocode_git faifocode_ui
)
target_include_directories(faifocode_git_ui PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>"
)
faifocode_enable_warnings(faifocode_git_ui)
add_library(FaifoCodeCM::git_ui ALIAS faifocode_git_ui)

add_library(faifocode_settings_ui STATIC
    src/app/AppearanceSettings.cpp
    src/app/AppearanceSettings.h
    src/app/SettingsDialog.cpp
    src/app/SettingsDialogAppearance.cpp
    src/app/theme/SchemeLibrary.h
    src/app/theme/SchemeLibrary.cpp
    src/app/theme/SchemeLibraryPanel.h
    src/app/theme/SchemeLibraryPanel.cpp
    src/app/theme/SchemeImportDialog.cpp
    src/app/theme/SchemeLibraryActions.cpp
    src/app/theme/SchemePreferences.cpp
    src/app/theme/SchemeQuickPicker.h
    src/app/theme/SchemeQuickPicker.cpp
    src/app/SettingsDialogTypography.cpp
    src/app/PixelSelect.cpp
    src/app/PixelSelect.h
    src/app/SettingsAppearancePreview.cpp
    src/app/SettingsAppearancePreview.h
    src/app/SettingsDialog.h
    src/app/SettingsWorkspace.cpp
    src/app/SettingsWorkspace.h
    src/app/SettingsWorkspaceTerminal.cpp
    src/app/SettingsFontNames.h
)
target_link_libraries(faifocode_settings_ui PUBLIC Qt6::Widgets faifocode_editor faifocode_ui
    PRIVATE faifocode_terminal_ui faifocode_vscode_import faifocode_jetbrains_import)
target_include_directories(faifocode_settings_ui PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>"
)
faifocode_enable_warnings(faifocode_settings_ui)
add_library(FaifoCodeCM::settings_ui ALIAS faifocode_settings_ui)

if(FAIFOCODE_CM_BUILD_APP)
    set(faifocode_platform_sources)
    if(APPLE)
        set(faifocode_macos_icon "${CMAKE_CURRENT_SOURCE_DIR}/assets/icons/FaifoCode.icns")
        set_source_files_properties(
            "${faifocode_macos_icon}"
            PROPERTIES MACOSX_PACKAGE_LOCATION "Resources"
        )
        list(APPEND faifocode_platform_sources "${faifocode_macos_icon}")
    elseif(WIN32)
        list(APPEND faifocode_platform_sources assets/icons/FaifoCode.rc)
    endif()

    # The Lite window, shared by the app and faifocode_lite_window_tests.
    set(faifocode_lite_window_sources
        src/app/MainWindowChrome.cpp
        src/app/MainWindow.cpp
        src/app/MainWindowActions.cpp
        src/app/MainWindowDocuments.cpp
        src/app/MainWindowGit.cpp
        src/app/MainWindow.h
        src/app/MainWindowNavigation.cpp
        src/app/MainWindowPanels.cpp
        src/app/MainWindowSearch.cpp
        src/app/MainWindowSession.cpp
        src/app/MainWindowTabs.cpp
        src/app/MainWindowKeymap.cpp
        src/app/Keymap.cpp
        src/app/Keymap.h
        src/app/FileOpenFilter.cpp
        src/app/FileOpenFilter.h
        src/app/ReviewCapture.cpp
        src/app/ReviewCapture.h
    )
    set(faifocode_lite_window_libraries
        Qt6::Widgets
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
    qt_add_executable(faifocode_cm WIN32 MACOSX_BUNDLE
        ${faifocode_lite_window_sources}
        src/main.cpp
        ${faifocode_platform_sources}
    )
    target_link_libraries(faifocode_cm PRIVATE ${faifocode_lite_window_libraries} faifocode_core)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        # Notifications through the desktop's service. Only this application posts any.
        find_package(Qt6 6.8 REQUIRED COMPONENTS DBus)
        add_library(faifocode_freedesktop_notifier STATIC
            src/app/FreedesktopNotifier.cpp
            src/app/FreedesktopNotifier.h
        )
        target_link_libraries(faifocode_freedesktop_notifier
            PUBLIC FaifoCodeCM::terminal_core
            PRIVATE Qt6::DBus Qt6::Gui
        )
        faifocode_enable_warnings(faifocode_freedesktop_notifier)
        target_link_libraries(faifocode_cm PRIVATE faifocode_freedesktop_notifier)
    endif()
    target_compile_definitions(faifocode_cm PRIVATE
        FAIFOCODE_CM_VERSION="${PROJECT_VERSION}"
    )
    faifocode_enable_warnings(faifocode_cm)

    faifocode_cm_add_bundled_fonts(faifocode_cm faifocode_bundled_fonts)

    qt_add_resources(faifocode_cm "faifocode_brand"
        PREFIX "/brand"
        BASE "${CMAKE_CURRENT_SOURCE_DIR}/assets/brand"
        FILES
            "${CMAKE_CURRENT_SOURCE_DIR}/assets/brand/faifocode-app-icon.png"
            "${CMAKE_CURRENT_SOURCE_DIR}/assets/brand/faifotext-mark-256.png"
    )

    if(APPLE OR WIN32)
        set(faifocode_output_name "FaifoText")
    else()
        set(faifocode_output_name "faifocode")
    endif()

    set_target_properties(faifocode_cm PROPERTIES
        OUTPUT_NAME "${faifocode_output_name}"
        MACOSX_BUNDLE_BUNDLE_NAME "FaifoText"
        MACOSX_BUNDLE_GUI_IDENTIFIER "dev.faifocode.lite"
        MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
        MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
    )

    if(APPLE)
        # The template declares the text types Finder can open with FaifoText.
        set_target_properties(faifocode_cm PROPERTIES
            MACOSX_BUNDLE_ICON_FILE "FaifoCode.icns"
            MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/src/app/Info.plist.in"
        )
    endif()

    install(TARGETS faifocode_cm
        BUNDLE DESTINATION .
        RUNTIME DESTINATION bin
    )

    set(faifocode_app_licenses "share/licenses/faifocode")
    if(APPLE)
        set(faifocode_app_licenses "FaifoText.app/Contents/Resources/licenses")
    endif()
    install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/../LICENSE" THIRD_PARTY_NOTICES.md
        DESTINATION "${faifocode_app_licenses}")
    if(UNIX AND NOT APPLE)
        # The desktop entry and the hicolor icons (assets/icons/generate-app-icons.sh).
        install(FILES assets/linux/faifocode.desktop DESTINATION share/applications)
        install(DIRECTORY assets/linux/hicolor/ DESTINATION share/icons/hicolor)
    endif()
    # THIRD_PARTY_NOTICES.md names these texts by their path in this tree.
    install(DIRECTORY third_party/licenses/
        DESTINATION "${faifocode_app_licenses}/third_party/licenses"
    )
    if(APPLE)
        # Deploy the editor's plugins without pulling optional Qt modules into the bundle.
        include(cmake/InstallMacQtPlugin.cmake)
        set(faifocode_installed_qt_plugins)
        faifocode_install_qt_plugin(FaifoText.app Qt6::QCocoaIntegrationPlugin platforms)
        faifocode_install_qt_plugin(FaifoText.app Qt6::QSQLiteDriverPlugin sqldrivers)
        faifocode_install_qt_plugin(FaifoText.app Qt6::QSvgIconPlugin iconengines)
        faifocode_install_qt_plugin(FaifoText.app Qt6::QGifPlugin imageformats)
        faifocode_install_qt_plugin(FaifoText.app Qt6::QJpegPlugin imageformats)
        faifocode_install_qt_plugin(FaifoText.app Qt6::QSvgPlugin imageformats)
        faifocode_install_qt_plugin(FaifoText.app Qt6::QMacStylePlugin styles)
        qt6_generate_deploy_script(
            TARGET faifocode_cm
            NAME faifocode_text
            OUTPUT_SCRIPT faifocode_text_deploy_script
            CONTENT "
qt6_deploy_runtime_dependencies(
    EXECUTABLE \"FaifoText.app\"
    ADDITIONAL_MODULES ${faifocode_installed_qt_plugins}
    NO_PLUGINS
    NO_TRANSLATIONS
)"
        )
        install(SCRIPT "${faifocode_text_deploy_script}")
    endif()
endif()

if(APPLE AND FAIFOCODE_CM_BUILD_APP AND FAIFOCODE_CM_BUILD_TERMINAL_APP)
    enable_language(OBJCXX)
    set(faifocode_terminal_app_icon "${CMAKE_CURRENT_SOURCE_DIR}/assets/icons/FaifoTerm.icns")
    set(faifocode_terminal_app_dictionary
        "${CMAKE_CURRENT_SOURCE_DIR}/src/terminal_app/scripting/FaifoTerm.sdef"
    )
    set_source_files_properties(
        "${faifocode_terminal_app_icon}"
        "${faifocode_terminal_app_dictionary}"
        PROPERTIES MACOSX_PACKAGE_LOCATION "Resources"
    )

    add_library(faifocode_terminal_app_ui STATIC
        src/terminal_app/LocationPace.cpp
        src/terminal_app/LocationPace.h
        src/terminal_app/PaneActivity.cpp
        src/terminal_app/PaneActivity.h
        src/terminal_app/SecureKeyboardEntry.cpp
        src/terminal_app/SecureKeyboardEntry.h
        src/terminal_app/TabLabel.cpp
        src/terminal_app/TabLabel.h
        src/terminal_app/TabLocations.cpp
        src/terminal_app/TabLocations.h
        src/terminal_app/TerminalAppearance.cpp
        src/terminal_app/TerminalAppearance.h
        src/terminal_app/TerminalApplication.cpp
        src/terminal_app/TerminalApplication.h
        src/terminal_app/TerminalMenus.cpp
        src/terminal_app/TerminalTabClosing.cpp
        src/terminal_app/TerminalWindow.cpp
        src/terminal_app/TerminalWindow.h
        src/terminal_app/WorktreeMenu.cpp
        src/terminal_app/WorktreeMenu.h
        src/terminal_app/groups/SaveGroupDialog.cpp
        src/terminal_app/groups/SaveGroupDialog.h
        src/terminal_app/groups/TerminalWindowLayout.cpp
        src/terminal_app/groups/TerminalWindowLayout.h
        src/terminal_app/groups/TerminalWindowRestore.cpp
        src/terminal_app/groups/TerminalWindows.cpp
        src/terminal_app/groups/TerminalWindows.h
        src/terminal_app/groups/WindowGroupStore.cpp
        src/terminal_app/groups/WindowGroupStore.h
        src/terminal_app/groups/WindowGroupsWindow.cpp
        src/terminal_app/groups/WindowGroupsWindow.h
        src/terminal_app/inspector/ProcessListView.cpp
        src/terminal_app/inspector/ProcessListView.h
        src/terminal_app/inspector/TerminalInspector.cpp
        src/terminal_app/inspector/TerminalInspector.h
        src/terminal_app/inspector/TerminalProcesses.cpp
        src/terminal_app/inspector/TerminalProcesses.h
        src/terminal_app/panes/PaneNotice.cpp
        src/terminal_app/panes/PaneNotice.h
        src/terminal_app/panes/TerminalPaneArea.cpp
        src/terminal_app/panes/TerminalPaneArea.h
        src/terminal_app/panes/TerminalPaneTree.cpp
        src/terminal_app/panes/TerminalPaneTree.h
        src/terminal_app/resume/ResumeFiles.cpp
        src/terminal_app/resume/ResumeFiles.h
        src/terminal_app/resume/ResumeSettings.cpp
        src/terminal_app/resume/ResumeSettings.h
        src/terminal_app/resume/TerminalResume.cpp
        src/terminal_app/resume/TerminalResume.h
        src/terminal_app/settings/ProfileColors.cpp
        src/terminal_app/settings/ProfileColors.h
        src/terminal_app/settings/ProfileForm.cpp
        src/terminal_app/settings/ProfileForm.h
        src/terminal_app/settings/ProfileListView.cpp
        src/terminal_app/settings/ProfileListView.h
        src/terminal_app/settings/ProfilePreview.cpp
        src/terminal_app/settings/ProfilePreview.h
        src/terminal_app/settings/ProfilesWindow.cpp
        src/terminal_app/settings/ProfilesWindow.h
        src/terminal_app/scripting/ScriptingBridge.h
        src/terminal_app/scripting/ScriptingCommands.mm
        src/terminal_app/scripting/ScriptingObjects.h
        src/terminal_app/scripting/ScriptingObjects.mm
        src/terminal_app/scripting/TerminalScripting.cpp
        src/terminal_app/scripting/TerminalScripting.h
    )
    set_source_files_properties(
        src/terminal_app/scripting/ScriptingCommands.mm
        src/terminal_app/scripting/ScriptingObjects.mm
        PROPERTIES COMPILE_OPTIONS "-fobjc-arc"
    )
    # Cocoa finds the scripting classes by name, so the linker has to keep them.
    target_link_options(faifocode_terminal_app_ui INTERFACE "-ObjC")
    target_link_libraries(faifocode_terminal_app_ui
        PUBLIC
            Qt6::Widgets
            FaifoCodeCM::git
            FaifoCodeCM::terminal_ui
            FaifoCodeCM::ui
        PRIVATE
            "-framework AppKit" # Cocoa Scripting
            "-framework Carbon" # EnableSecureEventInput
    )
    faifocode_enable_warnings(faifocode_terminal_app_ui)

    set_source_files_properties(src/terminal_app/MacDesktopNotifier.mm
        PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    qt_add_executable(faifocode_terminal_app MACOSX_BUNDLE
        src/terminal_app/MacDesktopNotifier.h
        src/terminal_app/MacDesktopNotifier.mm
        src/terminal_app/main.cpp
        "${faifocode_terminal_app_icon}"
        "${faifocode_terminal_app_dictionary}"
    )
    target_link_libraries(faifocode_terminal_app
        PRIVATE
            Qt6::Widgets
            faifocode_terminal_app_ui
            faifocode_core
            "-framework Foundation"
            "-framework UserNotifications"
    )
    target_compile_definitions(faifocode_terminal_app PRIVATE
        FAIFOCODE_CM_VERSION="${PROJECT_VERSION}"
    )
    faifocode_enable_warnings(faifocode_terminal_app)

    faifocode_cm_add_bundled_fonts(faifocode_terminal_app faifocode_bundled_fonts)

    # Finder shows the bundle's localized name instead of its ASCII file name (ADR 0029).
    foreach(faifocode_terminal_language IN ITEMS en vi)
        set(faifocode_terminal_strings
            "${CMAKE_CURRENT_SOURCE_DIR}/src/terminal_app/${faifocode_terminal_language}.lproj/InfoPlist.strings"
        )
        target_sources(faifocode_terminal_app PRIVATE "${faifocode_terminal_strings}")
        set_source_files_properties("${faifocode_terminal_strings}" PROPERTIES
            MACOSX_PACKAGE_LOCATION "Resources/${faifocode_terminal_language}.lproj"
        )
    endforeach()

    qt_add_resources(faifocode_terminal_app "faifocode_terminal_brand"
        PREFIX "/brand"
        BASE "${CMAKE_CURRENT_SOURCE_DIR}/assets/brand"
        FILES "${CMAKE_CURRENT_SOURCE_DIR}/assets/brand/faifoterm-icon.png"
    )

    set_target_properties(faifocode_terminal_app PROPERTIES
        OUTPUT_NAME "FaifoTerm"
        MACOSX_BUNDLE_BUNDLE_NAME "FaifoTerm"
        MACOSX_BUNDLE_GUI_IDENTIFIER "dev.faifocode.term"
        MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
        MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
        MACOSX_BUNDLE_ICON_FILE "FaifoTerm.icns"
        MACOSX_BUNDLE_INFO_PLIST
            "${CMAKE_CURRENT_SOURCE_DIR}/src/terminal_app/Info.plist.in"
    )

    install(TARGETS faifocode_terminal_app BUNDLE DESTINATION .)
    # The bundle ships on its own, so it carries the notices and every license text they name.
    # Installed before the bundle is signed below.
    set(faifocode_terminal_licenses "FaifoTerm.app/Contents/Resources/licenses")
    install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/../LICENSE" THIRD_PARTY_NOTICES.md
        DESTINATION "${faifocode_terminal_licenses}"
    )
    install(DIRECTORY third_party/licenses/
        DESTINATION "${faifocode_terminal_licenses}/third_party/licenses"
    )
    qt_generate_deploy_app_script(
        TARGET faifocode_terminal_app
        OUTPUT_SCRIPT faifocode_terminal_deploy_script
        NO_PLUGINS
        NO_TRANSLATIONS
        NO_UNSUPPORTED_PLATFORM_ERROR
    )
    install(SCRIPT "${faifocode_terminal_deploy_script}")
    install(CODE [[
        set(terminal_bundle
            "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}/FaifoTerm.app"
        )
        set(cocoa_plugin
            "${terminal_bundle}/Contents/PlugIns/platforms/libqcocoa.dylib"
        )
        file(MAKE_DIRECTORY "${terminal_bundle}/Contents/PlugIns/platforms")
        file(COPY_FILE "$<TARGET_FILE:Qt6::QCocoaIntegrationPlugin>" "${cocoa_plugin}")
        execute_process(
            COMMAND /usr/bin/codesign --force --sign - "${cocoa_plugin}"
            RESULT_VARIABLE plugin_sign_result
        )
        if(NOT plugin_sign_result EQUAL 0)
            message(FATAL_ERROR "Unable to ad-hoc sign the Cocoa platform plugin")
        endif()
        execute_process(
            COMMAND /usr/bin/codesign --force --sign - "${terminal_bundle}"
            RESULT_VARIABLE bundle_sign_result
        )
        if(NOT bundle_sign_result EQUAL 0)
            message(FATAL_ERROR "Unable to ad-hoc sign FaifoTerm.app")
        endif()
    ]])
endif()

if(FAIFOCODE_CM_BUILD_BENCHMARKS)
    qt_add_executable(faifocode_editor_benchmark benchmarks/EditorBenchmark.cpp)
    target_link_libraries(faifocode_editor_benchmark
        PRIVATE Qt6::Widgets faifocode_editor faifocode_workspace
    )
    faifocode_enable_warnings(faifocode_editor_benchmark)
endif()

if(FAIFOCODE_CM_BUILD_TESTS)
    add_executable(faifocode_generate_builtin_schemes tools/color-schemes/GenerateBuiltinSchemes.cpp)
    target_link_libraries(faifocode_generate_builtin_schemes PRIVATE faifocode_vscode_import faifocode_jetbrains_import)
    faifocode_enable_warnings(faifocode_generate_builtin_schemes)
    enable_testing()
    find_package(Qt6 6.8 REQUIRED COMPONENTS Test)

    function(faifocode_cm_add_test test_name target)
        if(WIN32)
            add_test(
                NAME ${test_name}
                COMMAND ${target} -o "${CMAKE_BINARY_DIR}/${test_name}.txt,txt"
            )
        else()
            add_test(NAME ${test_name} COMMAND ${target} -o -,txt)
        endif()
    endfunction()

    add_executable(faifocode_scheme_rendering_tests tests/SchemeRenderingTest.cpp)
    target_link_libraries(faifocode_scheme_rendering_tests PRIVATE Qt6::Test faifocode_preview)
    faifocode_cm_add_bundled_fonts(faifocode_scheme_rendering_tests faifocode_scheme_rendering_fonts)
    faifocode_enable_warnings(faifocode_scheme_rendering_tests)
    faifocode_cm_add_test(faifocode_scheme_rendering_tests faifocode_scheme_rendering_tests)
    set_tests_properties(faifocode_scheme_rendering_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    add_executable(faifocode_scheme_manager_tests tests/SchemeManagerTest.cpp)
    target_link_libraries(faifocode_scheme_manager_tests PRIVATE Qt6::Test faifocode_ui)
    faifocode_enable_warnings(faifocode_scheme_manager_tests)
    faifocode_cm_add_test(faifocode_scheme_manager_tests faifocode_scheme_manager_tests)
    set_tests_properties(faifocode_scheme_manager_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    add_executable(faifocode_lsp_definition_tests tests/LspDefinitionClientTest.cpp)
    target_link_libraries(faifocode_lsp_definition_tests PRIVATE Qt6::Test faifocode_editor)
    faifocode_enable_warnings(faifocode_lsp_definition_tests)
    faifocode_cm_add_test(faifocode_lsp_definition_tests faifocode_lsp_definition_tests)
    set_tests_properties(faifocode_lsp_definition_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    add_executable(faifocode_image_view_tests tests/ImageViewTest.cpp)
    target_link_libraries(faifocode_image_view_tests PRIVATE Qt6::Test faifocode_editor)
    faifocode_enable_warnings(faifocode_image_view_tests)
    faifocode_cm_add_test(faifocode_image_view_tests faifocode_image_view_tests)
    set_tests_properties(faifocode_image_view_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    add_executable(faifocode_scheme_consumer_tests tests/SchemeConsumerTest.cpp)
    target_link_libraries(faifocode_scheme_consumer_tests PRIVATE Qt6::Test faifocode_editor faifocode_terminal_ui)
    faifocode_cm_add_bundled_fonts(faifocode_scheme_consumer_tests faifocode_scheme_consumer_fonts)
    faifocode_enable_warnings(faifocode_scheme_consumer_tests)
    faifocode_cm_add_test(faifocode_scheme_consumer_tests faifocode_scheme_consumer_tests)
    set_tests_properties(faifocode_scheme_consumer_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    add_executable(faifocode_theme_selection_tests
        tests/ThemeSelectionTest.cpp src/ui/theme/ThemeSelection.cpp)
    target_include_directories(faifocode_theme_selection_tests PRIVATE src)
    target_link_libraries(faifocode_theme_selection_tests PRIVATE Qt6::Test Qt6::Core)
    faifocode_enable_warnings(faifocode_theme_selection_tests)
    faifocode_cm_add_test(faifocode_theme_selection_tests faifocode_theme_selection_tests)
    set_tests_properties(faifocode_theme_selection_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    add_executable(faifocode_color_scheme_tests tests/ColorSchemeTest.cpp)
    target_link_libraries(faifocode_color_scheme_tests PRIVATE Qt6::Test faifocode_ui)
    faifocode_enable_warnings(faifocode_color_scheme_tests)
    faifocode_cm_add_test(faifocode_color_scheme_tests faifocode_color_scheme_tests)
    set_tests_properties(faifocode_color_scheme_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")


    add_executable(faifocode_theme_input_tests tests/ThemeInputTest.cpp)
    target_link_libraries(faifocode_theme_input_tests PRIVATE Qt6::Test faifocode_theme_io faifocode_miniz)
    faifocode_enable_warnings(faifocode_theme_input_tests)
    faifocode_cm_add_test(faifocode_theme_input_tests faifocode_theme_input_tests)
    set_tests_properties(faifocode_theme_input_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    add_executable(faifocode_vscode_import_tests tests/VsCodeImportTest.cpp)
    target_link_libraries(faifocode_vscode_import_tests PRIVATE Qt6::Test faifocode_vscode_import)
    target_include_directories(faifocode_vscode_import_tests SYSTEM PRIVATE "${faifocode_miniz_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/miniz-include")
    target_compile_definitions(faifocode_vscode_import_tests PRIVATE
        VSCODE_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/vscode")
    faifocode_enable_warnings(faifocode_vscode_import_tests)
    faifocode_cm_add_test(faifocode_vscode_import_tests faifocode_vscode_import_tests)
    set_tests_properties(faifocode_vscode_import_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    add_executable(faifocode_jetbrains_import_tests tests/JetBrainsImportTest.cpp)
    target_link_libraries(faifocode_jetbrains_import_tests PRIVATE Qt6::Test faifocode_jetbrains_import)
    target_include_directories(faifocode_jetbrains_import_tests SYSTEM PRIVATE "${faifocode_miniz_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/miniz-include")
    target_compile_definitions(faifocode_jetbrains_import_tests PRIVATE
        JETBRAINS_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/jetbrains")
    faifocode_enable_warnings(faifocode_jetbrains_import_tests)
    faifocode_cm_add_test(faifocode_jetbrains_import_tests faifocode_jetbrains_import_tests)
    set_tests_properties(faifocode_jetbrains_import_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    add_executable(faifocode_builtin_scheme_tests tests/BuiltinSchemeTest.cpp)
    target_link_libraries(faifocode_builtin_scheme_tests PRIVATE Qt6::Test faifocode_ui)
    target_compile_definitions(faifocode_builtin_scheme_tests PRIVATE FAIFOCODE_SOURCE_ROOT="${CMAKE_CURRENT_SOURCE_DIR}/..")
    faifocode_enable_warnings(faifocode_builtin_scheme_tests)
    faifocode_cm_add_test(faifocode_builtin_scheme_tests faifocode_builtin_scheme_tests)
    set_tests_properties(faifocode_builtin_scheme_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")


    add_executable(faifocode_tests tests/DocumentTest.cpp)
    target_link_libraries(faifocode_tests PRIVATE Qt6::Test faifocode_core)
    faifocode_enable_warnings(faifocode_tests)

    faifocode_cm_add_test(faifocode_tests faifocode_tests)


    add_executable(faifocode_editor_file_refresh_tests tests/EditorFileRefreshTest.cpp)
    target_link_libraries(faifocode_editor_file_refresh_tests PRIVATE Qt6::Test FaifoCodeCM::editor)
    faifocode_enable_warnings(faifocode_editor_file_refresh_tests)
    faifocode_cm_add_test(faifocode_editor_file_refresh_tests faifocode_editor_file_refresh_tests)
    set_tests_properties(faifocode_editor_file_refresh_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    add_executable(faifocode_brand_lockup_tests tests/BrandLockupTest.cpp)
    target_link_libraries(faifocode_brand_lockup_tests PRIVATE Qt6::Test faifocode_ui)
    faifocode_cm_add_bundled_fonts(faifocode_brand_lockup_tests faifocode_brand_lockup_fonts)
    qt_add_resources(faifocode_brand_lockup_tests "faifocode_brand_lockup_mark"
        PREFIX "/brand"
        BASE "${CMAKE_CURRENT_SOURCE_DIR}/assets/brand"
        FILES
            "${CMAKE_CURRENT_SOURCE_DIR}/assets/brand/faifocode-logo-dark.svg"
            "${CMAKE_CURRENT_SOURCE_DIR}/assets/brand/faifocode-logo-light.svg"
            "${CMAKE_CURRENT_SOURCE_DIR}/assets/brand/faifotext-mark-256.png"
    )
    faifocode_enable_warnings(faifocode_brand_lockup_tests)
    faifocode_cm_add_test(faifocode_brand_lockup_tests faifocode_brand_lockup_tests)

    add_executable(faifocode_file_open_filter_tests
        tests/FileOpenFilterTest.cpp
        src/app/FileOpenFilter.cpp
        src/app/FileOpenFilter.h
    )
    target_include_directories(faifocode_file_open_filter_tests PRIVATE src)
    target_link_libraries(faifocode_file_open_filter_tests PRIVATE Qt6::Core Qt6::Gui Qt6::Test)
    faifocode_enable_warnings(faifocode_file_open_filter_tests)
    faifocode_cm_add_test(faifocode_file_open_filter_tests faifocode_file_open_filter_tests)
    set_tests_properties(faifocode_brand_lockup_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    add_executable(faifocode_editor_tests tests/EditorWidgetTest.cpp)
    target_link_libraries(faifocode_editor_tests PRIVATE Qt6::Test faifocode_editor)
    faifocode_enable_warnings(faifocode_editor_tests)

    faifocode_cm_add_test(faifocode_editor_tests faifocode_editor_tests)
    set_tests_properties(faifocode_editor_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    add_executable(faifocode_editor_editing_tests tests/EditorEditingTest.cpp)
    target_link_libraries(faifocode_editor_editing_tests PRIVATE Qt6::Test faifocode_editor)
    faifocode_enable_warnings(faifocode_editor_editing_tests)
    faifocode_cm_add_test(faifocode_editor_editing_tests faifocode_editor_editing_tests)
    set_tests_properties(faifocode_editor_editing_tests PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
    )

    add_executable(faifocode_symbol_index_tests tests/SymbolIndexTest.cpp)
    target_link_libraries(faifocode_symbol_index_tests
        PRIVATE Qt6::Test faifocode_index
    )
    faifocode_enable_warnings(faifocode_symbol_index_tests)

    faifocode_cm_add_test(faifocode_symbol_index_tests faifocode_symbol_index_tests)
    set_tests_properties(faifocode_symbol_index_tests PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
    )

    add_executable(faifocode_scheme_library_tests tests/SchemeLibraryTest.cpp)
    target_link_libraries(faifocode_scheme_library_tests PRIVATE Qt6::Test FaifoCodeCM::settings_ui)
    target_compile_definitions(faifocode_scheme_library_tests PRIVATE
        SCHEME_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures")
    faifocode_cm_add_bundled_fonts(faifocode_scheme_library_tests faifocode_bundled_fonts)
    faifocode_enable_warnings(faifocode_scheme_library_tests)
    faifocode_cm_add_test(faifocode_scheme_library_tests faifocode_scheme_library_tests)
    set_tests_properties(faifocode_scheme_library_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    add_executable(faifocode_settings_tests
        tests/SettingsDialogTest.cpp
    )
    target_link_libraries(faifocode_settings_tests
        PRIVATE Qt6::Test FaifoCodeCM::settings_ui
    )
    faifocode_cm_add_bundled_fonts(faifocode_settings_tests faifocode_bundled_fonts)
    faifocode_enable_warnings(faifocode_settings_tests)

    faifocode_cm_add_test(faifocode_settings_tests faifocode_settings_tests)
    set_tests_properties(faifocode_settings_tests PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
    )

    add_executable(faifocode_refactor_wave_1_tests
        tests/RefactorWave1ContractTest.cpp
    )
    target_link_libraries(faifocode_refactor_wave_1_tests
        PRIVATE Qt6::Test FaifoCodeCM::settings_ui FaifoCodeCM::git
    )
    faifocode_enable_warnings(faifocode_refactor_wave_1_tests)

    faifocode_cm_add_test(faifocode_refactor_wave_1_tests faifocode_refactor_wave_1_tests)
    set_tests_properties(faifocode_refactor_wave_1_tests PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
    )

    add_executable(faifocode_workspace_tests tests/ExplorerPanelTest.cpp)
    target_link_libraries(faifocode_workspace_tests PRIVATE Qt6::Test faifocode_workspace)
    faifocode_enable_warnings(faifocode_workspace_tests)

    faifocode_cm_add_test(faifocode_workspace_tests faifocode_workspace_tests)
    set_tests_properties(faifocode_workspace_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    add_executable(faifocode_path_links_tests tests/PathLinksTest.cpp)
    target_link_libraries(faifocode_path_links_tests PRIVATE Qt6::Test faifocode_workspace)
    faifocode_enable_warnings(faifocode_path_links_tests)

    faifocode_cm_add_test(faifocode_path_links_tests faifocode_path_links_tests)
    set_tests_properties(faifocode_path_links_tests PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
    )

    add_executable(faifocode_machine_files_tests tests/MachineFilesTest.cpp)
    target_link_libraries(faifocode_machine_files_tests
        PRIVATE Qt6::Test faifocode_editor faifocode_git_ui faifocode_workspace)
    faifocode_enable_warnings(faifocode_machine_files_tests)

    faifocode_cm_add_test(faifocode_machine_files_tests faifocode_machine_files_tests)
    # Freed memory is overwritten, so that reading a closed tab fails.
    set_tests_properties(faifocode_machine_files_tests PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;MallocScribble=1;MALLOC_PERTURB_=165"
    )

    add_executable(faifocode_navigation_tests tests/NavigationTest.cpp)
    target_link_libraries(faifocode_navigation_tests
        PRIVATE Qt6::Test faifocode_editor faifocode_workspace
    )
    faifocode_enable_warnings(faifocode_navigation_tests)

    faifocode_cm_add_test(faifocode_navigation_tests faifocode_navigation_tests)
    set_tests_properties(faifocode_navigation_tests PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
    )

    add_executable(faifocode_search_view_tests tests/SearchViewTest.cpp)
    target_link_libraries(faifocode_search_view_tests
        PRIVATE Qt6::Test faifocode_editor faifocode_workspace
    )
    faifocode_enable_warnings(faifocode_search_view_tests)

    faifocode_cm_add_test(faifocode_search_view_tests faifocode_search_view_tests)
    set_tests_properties(faifocode_search_view_tests PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
    )

    add_executable(faifocode_run_command_tests tests/RunCommandTest.cpp)
    target_link_libraries(faifocode_run_command_tests PRIVATE Qt6::Test FaifoCodeCM::terminal_ui)
    faifocode_enable_warnings(faifocode_run_command_tests)
    faifocode_cm_add_test(faifocode_run_command_tests faifocode_run_command_tests)
    set_tests_properties(faifocode_run_command_tests PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
    )

    add_executable(faifocode_terminal_profile_tests tests/TerminalProfileTest.cpp)
    target_link_libraries(faifocode_terminal_profile_tests
        PRIVATE Qt6::Test FaifoCodeCM::terminal_core
    )
    faifocode_enable_warnings(faifocode_terminal_profile_tests)
    faifocode_cm_add_test(faifocode_terminal_profile_tests faifocode_terminal_profile_tests)

    add_executable(faifocode_terminal_title_tests tests/TerminalTitleTest.cpp)
    target_link_libraries(faifocode_terminal_title_tests
        PRIVATE Qt6::Test FaifoCodeCM::terminal_core
    )
    faifocode_enable_warnings(faifocode_terminal_title_tests)
    faifocode_cm_add_test(faifocode_terminal_title_tests faifocode_terminal_title_tests)

    add_executable(faifocode_paste_guard_tests tests/PasteGuardTest.cpp)
    target_link_libraries(faifocode_paste_guard_tests PRIVATE Qt6::Test FaifoCodeCM::terminal_ui)
    faifocode_enable_warnings(faifocode_paste_guard_tests)
    faifocode_cm_add_test(faifocode_paste_guard_tests faifocode_paste_guard_tests)
    set_tests_properties(faifocode_paste_guard_tests PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
    )

    add_executable(faifocode_pty_backend_tests tests/PtyBackendTest.cpp)
    target_link_libraries(faifocode_pty_backend_tests
        PRIVATE Qt6::Test FaifoCodeCM::terminal_core
    )
    faifocode_enable_warnings(faifocode_pty_backend_tests)
    faifocode_cm_add_test(faifocode_pty_backend_tests faifocode_pty_backend_tests)

    add_executable(faifocode_terminal_backend_tests tests/TerminalBackendTest.cpp)
    target_link_libraries(faifocode_terminal_backend_tests
        PRIVATE Qt6::Test FaifoCodeCM::terminal_ui
    )
    faifocode_enable_warnings(faifocode_terminal_backend_tests)
    faifocode_cm_add_test(faifocode_terminal_backend_tests faifocode_terminal_backend_tests)
    set_tests_properties(faifocode_terminal_backend_tests PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
    )

    add_executable(faifocode_command_notice_tests tests/CommandNoticeTest.cpp)
    target_link_libraries(faifocode_command_notice_tests
        PRIVATE Qt6::Test FaifoCodeCM::terminal_core
    )
    faifocode_enable_warnings(faifocode_command_notice_tests)
    faifocode_cm_add_test(faifocode_command_notice_tests faifocode_command_notice_tests)

    add_executable(faifocode_terminal_command_blocks_tests tests/TerminalCommandBlocksTest.cpp)
    target_link_libraries(faifocode_terminal_command_blocks_tests
        PRIVATE Qt6::Test FaifoCodeCM::terminal_ui
    )
    faifocode_enable_warnings(faifocode_terminal_command_blocks_tests)
    faifocode_cm_add_test(faifocode_terminal_command_blocks_tests
        faifocode_terminal_command_blocks_tests)
    set_tests_properties(faifocode_terminal_command_blocks_tests PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
    )

    add_executable(faifocode_terminal_bookmarks_tests tests/TerminalBookmarksTest.cpp)
    target_link_libraries(faifocode_terminal_bookmarks_tests
        PRIVATE Qt6::Test FaifoCodeCM::terminal_ui
    )
    faifocode_enable_warnings(faifocode_terminal_bookmarks_tests)
    faifocode_cm_add_test(faifocode_terminal_bookmarks_tests faifocode_terminal_bookmarks_tests)
    set_tests_properties(faifocode_terminal_bookmarks_tests PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
    )

    add_executable(faifocode_terminal_marks_tests tests/TerminalMarksTest.cpp)
    target_link_libraries(faifocode_terminal_marks_tests
        PRIVATE Qt6::Test FaifoCodeCM::terminal_core
    )
    faifocode_enable_warnings(faifocode_terminal_marks_tests)
    faifocode_cm_add_test(faifocode_terminal_marks_tests faifocode_terminal_marks_tests)

    add_executable(faifocode_terminal_links_tests tests/TerminalLinksTest.cpp)
    add_executable(faifocode_terminal_link_pointer_tests tests/TerminalLinkPointerTest.cpp)
    foreach(target faifocode_terminal_links_tests faifocode_terminal_link_pointer_tests)
        target_link_libraries(${target} PRIVATE Qt6::Test FaifoCodeCM::terminal_ui)
        faifocode_enable_warnings(${target})
        faifocode_cm_add_test(${target} ${target})
        set_tests_properties(${target} PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
    endforeach()

    add_executable(faifocode_terminal_saved_text_tests tests/TerminalSavedTextTest.cpp)
    target_link_libraries(faifocode_terminal_saved_text_tests
        PRIVATE Qt6::Test FaifoCodeCM::terminal_core
    )
    faifocode_enable_warnings(faifocode_terminal_saved_text_tests)
    faifocode_cm_add_test(faifocode_terminal_saved_text_tests faifocode_terminal_saved_text_tests)

    if(NOT WIN32)
        add_executable(faifocode_shell_integration_tests tests/ShellIntegrationTest.cpp)
        target_link_libraries(faifocode_shell_integration_tests
            PRIVATE Qt6::Test FaifoCodeCM::terminal_core
        )
        target_compile_definitions(faifocode_shell_integration_tests PRIVATE
            FAIFOCODE_SHELL_SESSIONS="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/shell-sessions"
        )
        faifocode_enable_warnings(faifocode_shell_integration_tests)
        faifocode_cm_add_test(faifocode_shell_integration_tests faifocode_shell_integration_tests)
    endif()

    add_executable(faifocode_terminal_tests tests/PtyProcessTest.cpp)
    target_link_libraries(faifocode_terminal_tests
        PRIVATE Qt6::Test FaifoCodeCM::terminal_ui
    )
    faifocode_enable_warnings(faifocode_terminal_tests)

    faifocode_cm_add_test(faifocode_terminal_tests faifocode_terminal_tests)
    # A resize that never ends must fail the run, not hold it.
    set_tests_properties(faifocode_terminal_tests faifocode_terminal_marks_tests
        PROPERTIES TIMEOUT 180)
    set_tests_properties(faifocode_terminal_tests PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
    )
    if(WIN32)
        # Each test starts real cmd.exe shells whose cold start can take seconds; run in
        # parallel with the rest of the suite they miss their wait windows.
        set_tests_properties(faifocode_pty_backend_tests faifocode_terminal_tests PROPERTIES
            RUN_SERIAL TRUE
        )
    endif()

    add_executable(faifocode_terminal_wide_character_tests tests/TerminalWideCharacterTest.cpp)
    target_link_libraries(faifocode_terminal_wide_character_tests
        PRIVATE Qt6::Test FaifoCodeCM::terminal_ui
    )
    faifocode_enable_warnings(faifocode_terminal_wide_character_tests)
    faifocode_cm_add_test(faifocode_terminal_wide_character_tests
        faifocode_terminal_wide_character_tests)
    set_tests_properties(faifocode_terminal_wide_character_tests PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
    )
    if(WIN32)
        # The offscreen platform does not look for the fonts Windows has. Without any font Qt draws
        # every character as a box, blanks too, and this test compares drawn cells.
        file(TO_CMAKE_PATH "$ENV{SystemRoot}/Fonts" windows_fonts)
        set_property(TEST faifocode_terminal_wide_character_tests APPEND PROPERTY
            ENVIRONMENT "QT_QPA_FONTDIR=${windows_fonts}"
        )
    endif()

    add_executable(faifocode_terminal_text_colors_tests tests/TerminalTextColorsTest.cpp)
    target_link_libraries(faifocode_terminal_text_colors_tests
        PRIVATE Qt6::Test FaifoCodeCM::terminal_ui
    )
    faifocode_enable_warnings(faifocode_terminal_text_colors_tests)
    faifocode_cm_add_test(faifocode_terminal_text_colors_tests faifocode_terminal_text_colors_tests)
    set_tests_properties(faifocode_terminal_text_colors_tests PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
    )
    if(WIN32)
        # Without fonts every character is the same box; see the wide character test above.
        set_property(TEST faifocode_terminal_text_colors_tests APPEND PROPERTY
            ENVIRONMENT "QT_QPA_FONTDIR=${windows_fonts}"
        )
    endif()

    add_executable(faifocode_terminal_bold_text_tests tests/TerminalBoldTextTest.cpp)
    faifocode_cm_add_bundled_fonts(faifocode_terminal_bold_text_tests faifocode_bundled_fonts)
    target_link_libraries(faifocode_terminal_bold_text_tests
        PRIVATE Qt6::Test FaifoCodeCM::terminal_ui
    )
    faifocode_enable_warnings(faifocode_terminal_bold_text_tests)
    faifocode_cm_add_test(faifocode_terminal_bold_text_tests faifocode_terminal_bold_text_tests)
    if(WIN32)
        # Only the real platform thickens and widens letters the way Windows users see them.
        set_tests_properties(faifocode_terminal_bold_text_tests PROPERTIES
            ENVIRONMENT "QT_QPA_PLATFORM=windows"
        )
    else()
        set_tests_properties(faifocode_terminal_bold_text_tests PROPERTIES
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
        )
    endif()

    # A blink repaints one cell, and what surrounds it must stay whole at any screen scale.
    add_executable(faifocode_terminal_cursor_blink_tests tests/TerminalCursorBlinkTest.cpp)
    target_link_libraries(faifocode_terminal_cursor_blink_tests
        PRIVATE Qt6::Test FaifoCodeCM::terminal_ui
    )
    faifocode_enable_warnings(faifocode_terminal_cursor_blink_tests)
    foreach(scale 1 1.25 1.5 2)
        set(test_name faifocode_terminal_cursor_blink_tests_scale_${scale})
        faifocode_cm_add_test(${test_name} faifocode_terminal_cursor_blink_tests)
        set_tests_properties(${test_name} PROPERTIES
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_SCALE_FACTOR=${scale}"
        )
        if(WIN32)
            # Without fonts every character is the same box; see the wide character test above.
            set_property(TEST ${test_name} APPEND PROPERTY
                ENVIRONMENT "QT_QPA_FONTDIR=${windows_fonts}"
            )
        endif()
    endforeach()

    if(APPLE AND TARGET faifocode_terminal_app_ui)
        add_executable(faifocode_terminal_app_tests tests/TerminalAppTest.cpp)
        faifocode_cm_add_bundled_fonts(faifocode_terminal_app_tests faifocode_bundled_fonts)
        target_link_libraries(faifocode_terminal_app_tests
            PRIVATE Qt6::Test faifocode_terminal_app_ui
        )
        faifocode_enable_warnings(faifocode_terminal_app_tests)
        faifocode_cm_add_test(faifocode_terminal_app_tests faifocode_terminal_app_tests)
        add_executable(faifocode_secure_keyboard_entry_tests tests/SecureKeyboardEntryTest.cpp)
        target_link_libraries(faifocode_secure_keyboard_entry_tests
            PRIVATE Qt6::Test faifocode_terminal_app_ui
        )
        faifocode_enable_warnings(faifocode_secure_keyboard_entry_tests)
        faifocode_cm_add_test(faifocode_secure_keyboard_entry_tests
            faifocode_secure_keyboard_entry_tests
        )
        set_tests_properties(faifocode_terminal_app_tests faifocode_secure_keyboard_entry_tests
            PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen;SHELL=/bin/sh"
        )

        add_executable(faifocode_terminal_inspector_tests tests/TerminalInspectorTest.cpp)
        target_link_libraries(faifocode_terminal_inspector_tests
            PRIVATE Qt6::Test faifocode_terminal_app_ui
        )
        faifocode_enable_warnings(faifocode_terminal_inspector_tests)
        faifocode_cm_add_test(faifocode_terminal_inspector_tests
            faifocode_terminal_inspector_tests)
        set_tests_properties(faifocode_terminal_inspector_tests PROPERTIES
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen;SHELL=/bin/sh"
        )

        add_executable(faifocode_terminal_pane_tree_tests tests/TerminalPaneTreeTest.cpp)
        target_link_libraries(faifocode_terminal_pane_tree_tests
            PRIVATE Qt6::Test faifocode_terminal_app_ui
        )
        faifocode_enable_warnings(faifocode_terminal_pane_tree_tests)
        faifocode_cm_add_test(faifocode_terminal_pane_tree_tests
            faifocode_terminal_pane_tree_tests)

        add_executable(faifocode_terminal_pane_area_tests tests/TerminalPaneAreaTest.cpp)
        target_link_libraries(faifocode_terminal_pane_area_tests
            PRIVATE Qt6::Test faifocode_terminal_app_ui
        )
        faifocode_enable_warnings(faifocode_terminal_pane_area_tests)
        faifocode_cm_add_test(faifocode_terminal_pane_area_tests
            faifocode_terminal_pane_area_tests)
        set_tests_properties(faifocode_terminal_pane_area_tests PROPERTIES
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen;SHELL=/bin/sh"
        )

        add_executable(faifocode_terminal_pane_window_tests tests/TerminalPaneWindowTest.cpp)
        target_link_libraries(faifocode_terminal_pane_window_tests
            PRIVATE Qt6::Test faifocode_terminal_app_ui
        )
        faifocode_enable_warnings(faifocode_terminal_pane_window_tests)
        faifocode_cm_add_test(faifocode_terminal_pane_window_tests
            faifocode_terminal_pane_window_tests)
        set_tests_properties(faifocode_terminal_pane_window_tests PROPERTIES
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen;SHELL=/bin/sh"
        )

        add_executable(faifocode_terminal_tab_closing_tests tests/TerminalTabClosingTest.cpp)
        target_link_libraries(faifocode_terminal_tab_closing_tests
            PRIVATE Qt6::Test faifocode_terminal_app_ui
        )
        faifocode_enable_warnings(faifocode_terminal_tab_closing_tests)
        faifocode_cm_add_test(faifocode_terminal_tab_closing_tests
            faifocode_terminal_tab_closing_tests)
        set_tests_properties(faifocode_terminal_tab_closing_tests PROPERTIES
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen;SHELL=/bin/sh"
        )

        add_executable(faifocode_terminal_attention_tests tests/TerminalAttentionTest.cpp)
        target_link_libraries(faifocode_terminal_attention_tests
            PRIVATE Qt6::Test faifocode_terminal_app_ui
        )
        faifocode_enable_warnings(faifocode_terminal_attention_tests)
        faifocode_cm_add_test(faifocode_terminal_attention_tests
            faifocode_terminal_attention_tests)
        set_tests_properties(faifocode_terminal_attention_tests PROPERTIES
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen;SHELL=/bin/sh"
        )

        add_executable(faifocode_terminal_profile_app_tests tests/TerminalProfileAppTest.cpp)
        target_link_libraries(faifocode_terminal_profile_app_tests
            PRIVATE Qt6::Test faifocode_terminal_app_ui
        )
        faifocode_enable_warnings(faifocode_terminal_profile_app_tests)
        faifocode_cm_add_test(faifocode_terminal_profile_app_tests
            faifocode_terminal_profile_app_tests)
        set_tests_properties(faifocode_terminal_profile_app_tests PROPERTIES
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen;SHELL=/bin/sh"
        )

        add_executable(faifocode_terminal_window_layout_tests tests/TerminalWindowLayoutTest.cpp)
        target_link_libraries(faifocode_terminal_window_layout_tests
            PRIVATE Qt6::Test faifocode_terminal_app_ui
        )
        faifocode_enable_warnings(faifocode_terminal_window_layout_tests)
        faifocode_cm_add_test(faifocode_terminal_window_layout_tests
            faifocode_terminal_window_layout_tests)
        set_tests_properties(faifocode_terminal_window_layout_tests PROPERTIES
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen;SHELL=/bin/sh"
        )

        add_executable(faifocode_terminal_window_groups_tests tests/TerminalWindowGroupsTest.cpp)
        target_link_libraries(faifocode_terminal_window_groups_tests
            PRIVATE Qt6::Test faifocode_terminal_app_ui
        )
        faifocode_enable_warnings(faifocode_terminal_window_groups_tests)
        faifocode_cm_add_test(faifocode_terminal_window_groups_tests
            faifocode_terminal_window_groups_tests)
        set_tests_properties(faifocode_terminal_window_groups_tests PROPERTIES
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen;SHELL=/bin/sh"
        )

        add_executable(faifocode_terminal_resume_files_tests tests/TerminalResumeFilesTest.cpp)
        target_link_libraries(faifocode_terminal_resume_files_tests
            PRIVATE Qt6::Test faifocode_terminal_app_ui
        )
        faifocode_enable_warnings(faifocode_terminal_resume_files_tests)
        faifocode_cm_add_test(faifocode_terminal_resume_files_tests
            faifocode_terminal_resume_files_tests)
        set_tests_properties(faifocode_terminal_resume_files_tests PROPERTIES
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
        )

        add_executable(faifocode_terminal_resume_tests tests/TerminalResumeTest.cpp)
        target_link_libraries(faifocode_terminal_resume_tests
            PRIVATE Qt6::Test faifocode_terminal_app_ui
        )
        faifocode_enable_warnings(faifocode_terminal_resume_tests)
        faifocode_cm_add_test(faifocode_terminal_resume_tests
            faifocode_terminal_resume_tests)
        set_tests_properties(faifocode_terminal_resume_tests PROPERTIES
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen;SHELL=/bin/sh"
        )

        # A bundle, because AppleScript reads the dictionary of one.
        add_executable(faifocode_terminal_scripting_tests MACOSX_BUNDLE
            tests/TerminalScriptingTest.mm
            "${faifocode_terminal_app_dictionary}"
        )
        set_source_files_properties(tests/TerminalScriptingTest.mm PROPERTIES
            COMPILE_OPTIONS "-fobjc-arc"
        )
        set_target_properties(faifocode_terminal_scripting_tests PROPERTIES
            MACOSX_BUNDLE_INFO_PLIST
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/TerminalScripting-Info.plist.in"
        )
        target_link_libraries(faifocode_terminal_scripting_tests
            PRIVATE Qt6::Test faifocode_terminal_app_ui
        )
        faifocode_enable_warnings(faifocode_terminal_scripting_tests)
        faifocode_cm_add_test(faifocode_terminal_scripting_tests
            faifocode_terminal_scripting_tests)
        set_tests_properties(faifocode_terminal_scripting_tests PROPERTIES
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen;SHELL=/bin/sh"
        )

        add_executable(faifocode_terminal_tab_label_tests tests/TerminalTabLabelTest.cpp)
        target_link_libraries(faifocode_terminal_tab_label_tests
            PRIVATE Qt6::Test faifocode_terminal_app_ui
        )
        faifocode_enable_warnings(faifocode_terminal_tab_label_tests)
        faifocode_cm_add_test(faifocode_terminal_tab_label_tests
            faifocode_terminal_tab_label_tests)
        set_tests_properties(faifocode_terminal_tab_label_tests PROPERTIES
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
        )

        add_executable(faifocode_terminal_location_app_tests tests/TerminalLocationAppTest.cpp)
        target_link_libraries(faifocode_terminal_location_app_tests
            PRIVATE Qt6::Test faifocode_terminal_app_ui
        )
        faifocode_enable_warnings(faifocode_terminal_location_app_tests)
        faifocode_cm_add_test(faifocode_terminal_location_app_tests
            faifocode_terminal_location_app_tests)
        set_tests_properties(faifocode_terminal_location_app_tests PROPERTIES
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen;SHELL=/bin/sh"
        )
    endif()

    add_executable(faifocode_git_tests tests/GitParserTest.cpp)
    target_link_libraries(faifocode_git_tests PRIVATE Qt6::Test faifocode_git)
    faifocode_enable_warnings(faifocode_git_tests)

    faifocode_cm_add_test(faifocode_git_tests faifocode_git_tests)

    add_executable(faifocode_git_location_tests tests/GitLocationTest.cpp)
    target_link_libraries(faifocode_git_location_tests PRIVATE Qt6::Test faifocode_git)
    faifocode_enable_warnings(faifocode_git_location_tests)
    faifocode_cm_add_test(faifocode_git_location_tests faifocode_git_location_tests)

    # Looking at a repository runs none of its programs; the user's own actions still do.
    add_executable(faifocode_git_inspection_tests tests/GitInspectionTest.cpp)
    target_link_libraries(faifocode_git_inspection_tests
        PRIVATE Qt6::Test faifocode_git faifocode_workspace)
    faifocode_enable_warnings(faifocode_git_inspection_tests)
    faifocode_cm_add_test(faifocode_git_inspection_tests faifocode_git_inspection_tests)

    add_executable(faifocode_git_diff_view_tests
        tests/GitDiffViewTest.cpp
    )
    target_link_libraries(faifocode_git_diff_view_tests
        PRIVATE Qt6::Test FaifoCodeCM::git_ui
    )
    faifocode_cm_add_bundled_fonts(faifocode_git_diff_view_tests faifocode_git_diff_view_fonts)
    faifocode_enable_warnings(faifocode_git_diff_view_tests)

    faifocode_cm_add_test(faifocode_git_diff_view_tests faifocode_git_diff_view_tests)
    set_tests_properties(faifocode_git_diff_view_tests PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
    )

    add_executable(faifocode_git_changes_panel_tests
        tests/GitChangesPanelTest.cpp
    )
    target_link_libraries(faifocode_git_changes_panel_tests
        PRIVATE Qt6::Test FaifoCodeCM::git_ui
    )
    faifocode_enable_warnings(faifocode_git_changes_panel_tests)

    faifocode_cm_add_test(faifocode_git_changes_panel_tests faifocode_git_changes_panel_tests)
    set_tests_properties(faifocode_git_changes_panel_tests PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
    )

    add_executable(faifocode_hover_content_tests tests/HoverContentTest.cpp)
    target_link_libraries(faifocode_hover_content_tests PRIVATE Qt6::Test faifocode_editor)
    faifocode_enable_warnings(faifocode_hover_content_tests)
    faifocode_cm_add_test(faifocode_hover_content_tests faifocode_hover_content_tests)

    add_executable(faifocode_declaration_index_tests tests/DeclarationIndexTest.cpp)
    target_link_libraries(faifocode_declaration_index_tests PRIVATE Qt6::Test faifocode_codeindex)
    target_compile_definitions(faifocode_declaration_index_tests PRIVATE
        DECLARATION_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/declaration-index")
    faifocode_enable_warnings(faifocode_declaration_index_tests)
    faifocode_cm_add_test(faifocode_declaration_index_tests faifocode_declaration_index_tests)

    # Measurements for ADR 0138 on a real tree; run by hand, not by CTest.
    add_executable(faifocode_declaration_index_bench tests/DeclarationIndexBench.cpp)
    target_link_libraries(faifocode_declaration_index_bench PRIVATE Qt6::Concurrent faifocode_codeindex)
    faifocode_enable_warnings(faifocode_declaration_index_bench)

    add_executable(faifocode_editor_hover_tests tests/EditorHoverTest.cpp)
    target_link_libraries(faifocode_editor_hover_tests PRIVATE Qt6::Test faifocode_editor)
    faifocode_enable_warnings(faifocode_editor_hover_tests)
    faifocode_cm_add_test(faifocode_editor_hover_tests faifocode_editor_hover_tests)
    set_tests_properties(faifocode_editor_hover_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    add_executable(faifocode_markdown_modes_tests tests/MarkdownModesTest.cpp)
    target_link_libraries(faifocode_markdown_modes_tests PRIVATE Qt6::Test FaifoCodeCM::editor FaifoCodeCM::git_ui)
    faifocode_enable_warnings(faifocode_markdown_modes_tests)
    faifocode_cm_add_test(faifocode_markdown_modes_tests faifocode_markdown_modes_tests)
    set_tests_properties(faifocode_markdown_modes_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    add_executable(faifocode_mermaid_launch_tests tests/MermaidLaunchTest.cpp)
    target_link_libraries(faifocode_mermaid_launch_tests PRIVATE Qt6::Test faifocode_preview)
    faifocode_enable_warnings(faifocode_mermaid_launch_tests)
    faifocode_cm_add_test(faifocode_mermaid_launch_tests faifocode_mermaid_launch_tests)

    add_executable(faifocode_preview_tests tests/MarkdownPreviewPaneTest.cpp)
    target_link_libraries(faifocode_preview_tests PRIVATE Qt6::Test faifocode_preview)
    faifocode_enable_warnings(faifocode_preview_tests)

    faifocode_cm_add_test(faifocode_preview_tests faifocode_preview_tests)
    set_tests_properties(faifocode_preview_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    if(FAIFOCODE_CM_BUILD_APP)
        add_executable(faifocode_lite_window_tests
            tests/LiteWindowTest.cpp
            ${faifocode_lite_window_sources}
        )
        target_include_directories(faifocode_lite_window_tests PRIVATE src)
        target_link_libraries(faifocode_lite_window_tests
            PRIVATE Qt6::Test ${faifocode_lite_window_libraries}
        )
        faifocode_enable_warnings(faifocode_lite_window_tests)
        faifocode_cm_add_test(faifocode_lite_window_tests faifocode_lite_window_tests)
        set_tests_properties(faifocode_lite_window_tests PROPERTIES
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
        )
        if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
            add_executable(faifocode_freedesktop_notifier_tests
                tests/FreedesktopNotifierTest.cpp)
            target_link_libraries(faifocode_freedesktop_notifier_tests
                PRIVATE Qt6::Test Qt6::DBus Qt6::Gui faifocode_freedesktop_notifier
            )
            faifocode_enable_warnings(faifocode_freedesktop_notifier_tests)
            faifocode_cm_add_test(faifocode_freedesktop_notifier_tests
                faifocode_freedesktop_notifier_tests)
            set_tests_properties(faifocode_freedesktop_notifier_tests PROPERTIES
                ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
            )
        endif()
    endif()
endif()
