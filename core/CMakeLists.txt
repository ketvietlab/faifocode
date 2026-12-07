cmake_minimum_required(VERSION 3.24)

project(
    KetPlusCM
    VERSION 0.3.6
    DESCRIPTION "A fast, lightweight, cross-platform text editor"
    LANGUAGES C CXX
)

option(KETPLUS_CM_BUILD_APP "Build the KetPlus CM desktop application" ON)
option(KETPLUS_CM_BUILD_TESTS "Build KetPlus CM tests" ON)
option(KETPLUS_CM_BUILD_BENCHMARKS "Build KetPlus CM performance benchmarks" OFF)
if(APPLE)
    option(KETPLUS_CM_BUILD_TERMINAL_APP
        "Build the standalone FaifoTerm application" ON
    )
else()
    option(KETPLUS_CM_BUILD_TERMINAL_APP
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

add_library(ketplus_ui STATIC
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
    src/ui/BrandLockup.cpp
    src/ui/BrandLockup.h
    src/ui/AboutDialog.cpp
    src/ui/AboutDialog.h
)
target_link_libraries(ketplus_ui PUBLIC Qt6::Widgets PRIVATE Qt6::Concurrent PUBLIC FaifoQt::Tokens FaifoQt::Icons FaifoQt::Widgets)
set(ketplus_about_identity "${CMAKE_CURRENT_BINARY_DIR}/generated/AboutSourceIdentity.h")
file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/generated")
add_custom_target(ketplus_about_source_identity
    COMMAND "${CMAKE_COMMAND}" "-DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}"
        "-DOUTPUT=${ketplus_about_identity}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/GenerateSourceIdentity.cmake"
    BYPRODUCTS "${ketplus_about_identity}"
    VERBATIM)
add_dependencies(ketplus_ui ketplus_about_source_identity)
target_include_directories(ketplus_ui PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_include_directories(ketplus_ui PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>"
)
ketplus_enable_warnings(ketplus_ui)
qt_add_resources(ketplus_ui "color_schemes"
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
add_library(KetPlusCM::ui ALIAS ketplus_ui)

add_library(ketplus_vscode_import STATIC
    src/ui/theme/vscode/VsCodeImporter.h
    src/ui/theme/vscode/VsCodeImporter.cpp
    src/ui/theme/vscode/VsCodeImport_p.h
    src/ui/theme/vscode/VsCodeMapping.h
    src/ui/theme/vscode/VsCodeColors.cpp
    src/ui/theme/vscode/VsCodeScopes.cpp
    src/ui/theme/vscode/VsCodePlist.cpp
    src/ui/theme/vscode/VsCodeSession.cpp
)
target_link_libraries(ketplus_vscode_import PUBLIC ketplus_ui PRIVATE ketplus_theme_io)
ketplus_enable_warnings(ketplus_vscode_import)
add_library(KetPlusCM::vscode_import ALIAS ketplus_vscode_import)

add_library(ketplus_jetbrains_import STATIC
    src/ui/theme/import/JetBrainsImporter.h
    src/ui/theme/import/JetBrainsImporter.cpp
    src/ui/theme/import/JetBrainsImport_p.h
    src/ui/theme/import/JetBrainsMapping.h
    src/ui/theme/import/JetBrainsCommon.cpp
    src/ui/theme/import/JetBrainsEditor.cpp
    src/ui/theme/import/JetBrainsUi.cpp
)
target_link_libraries(ketplus_jetbrains_import PUBLIC ketplus_ui PRIVATE ketplus_theme_io)
ketplus_enable_warnings(ketplus_jetbrains_import)
add_library(KetPlusCM::jetbrains_import ALIAS ketplus_jetbrains_import)


add_library(ketplus_core STATIC
    src/core/Document.cpp
    src/core/Document.h
)
target_link_libraries(ketplus_core PUBLIC Qt6::Core)
target_include_directories(ketplus_core PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>"
)
ketplus_enable_warnings(ketplus_core)
add_library(KetPlusCM::core ALIAS ketplus_core)

add_library(ketplus_git STATIC
    src/git/GitRevisionContent.cpp
    src/git/GitRevisionContent.h
    src/git/GitParser.cpp
    src/git/GitParser.h
    src/git/GitService.cpp
    src/git/GitServiceMutations.cpp
    src/git/GitService.h
    src/git/GitTypes.h
)
target_link_libraries(ketplus_git PUBLIC Qt6::Core)
target_include_directories(ketplus_git PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>"
)
ketplus_enable_warnings(ketplus_git)
add_library(KetPlusCM::git ALIAS ketplus_git)

add_library(ketplus_workspace STATIC
    src/workspace/ExplorerPanel.cpp
    src/workspace/ExplorerPanelRows.cpp
    src/workspace/ExplorerPanelEntry.cpp
    src/workspace/ExplorerPanelTransfer.cpp
    src/workspace/FileTransfer.cpp
    src/workspace/FileTransfer.h
    src/workspace/ExplorerPanel.h
    src/workspace/FuzzyMatcher.cpp
    src/workspace/FuzzyMatcher.h
    src/workspace/QuickOpenPopup.cpp
    src/workspace/QuickOpenPopup.h
    src/workspace/SearchPanel.cpp
    src/workspace/SearchPanel.h
    src/workspace/WorkspaceFileIndex.cpp
    src/workspace/WorkspaceFileIndex.h
    src/workspace/WorkspaceSearch.cpp
    src/workspace/WorkspaceSearch.h
)
target_link_libraries(ketplus_workspace PUBLIC Qt6::Widgets ketplus_core ketplus_ui)
target_include_directories(ketplus_workspace PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>"
)
ketplus_enable_warnings(ketplus_workspace)
add_library(KetPlusCM::workspace ALIAS ketplus_workspace)

add_library(ketplus_terminal_core STATIC
    src/terminal/PtyBackend.h
    src/terminal/RunCommand.cpp
    src/terminal/RunCommand.h
    src/terminal/PtyProcess.cpp
    src/terminal/PtyProcess.h
    src/terminal/TerminalSession.cpp
    src/terminal/TerminalSession.h
)
if(WIN32)
    target_sources(ketplus_terminal_core PRIVATE src/terminal/PtyBackendWindows.cpp)
else()
    target_sources(ketplus_terminal_core PRIVATE src/terminal/PtyBackendPosix.cpp)
endif()
target_link_libraries(ketplus_terminal_core PUBLIC Qt6::Core ketplus_vterm)
if(UNIX AND NOT APPLE)
    target_link_libraries(ketplus_terminal_core PRIVATE util)
endif()
target_include_directories(ketplus_terminal_core PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>"
)
ketplus_enable_warnings(ketplus_terminal_core)
add_library(KetPlusCM::terminal_core ALIAS ketplus_terminal_core)

add_library(ketplus_terminal_ui STATIC
    src/terminal/TerminalTab.cpp
    src/terminal/TerminalTab.h
    src/terminal/TerminalPanel.cpp
    src/terminal/TerminalPanel.h
    src/terminal/TerminalView.cpp
    src/terminal/TerminalColorScheme.cpp
    src/terminal/TerminalView.h
)
target_link_libraries(ketplus_terminal_ui
    PUBLIC Qt6::Widgets ketplus_terminal_core ketplus_ui
)
target_include_directories(ketplus_terminal_ui PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>"
)
ketplus_enable_warnings(ketplus_terminal_ui)
add_library(KetPlusCM::terminal_ui ALIAS ketplus_terminal_ui)

# Compatibility target for current consumers. New integrations can choose the
# non-Widgets core or the complete Widgets UI explicitly.
add_library(ketplus_terminal INTERFACE)
target_link_libraries(ketplus_terminal INTERFACE ketplus_terminal_ui)
add_library(KetPlusCM::terminal ALIAS ketplus_terminal)

add_library(ketplus_preview STATIC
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
qt_add_resources(ketplus_preview "ketplus_mermaid_themes"
    PREFIX "/ketplus/mermaid"
    BASE "resources/mermaid"
    FILES resources/mermaid/light.json resources/mermaid/dark.json
)
target_link_libraries(ketplus_preview
    PUBLIC Qt6::Widgets Qt6::Svg Qt6::SvgWidgets ketplus_ui
)
target_include_directories(ketplus_preview PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>"
)
ketplus_enable_warnings(ketplus_preview)
add_library(KetPlusCM::preview ALIAS ketplus_preview)

# Declarations other files export, for cross-file hover (ADR 0138).
add_library(ketplus_codeindex STATIC
    src/codeindex/DeclarationIndex.cpp
    src/codeindex/DeclarationIndex.h
    src/codeindex/DeclarationStore.cpp
    src/codeindex/DeclarationStore.h
    src/codeindex/ModuleResolver.cpp
    src/codeindex/ModuleResolver.h
)
target_link_libraries(ketplus_codeindex PUBLIC Qt6::Core Qt6::Sql ketplus::syntax)
target_include_directories(ketplus_codeindex PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>"
)
ketplus_enable_warnings(ketplus_codeindex)
add_library(KetPlusCM::codeindex ALIAS ketplus_codeindex)

add_library(ketplus_editor STATIC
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
)
target_link_libraries(ketplus_editor
    PUBLIC
        Qt6::Widgets
        ketplus_core
        ketplus_preview
        ketplus_scintilla
        ketplus_ui
        ketplus::syntax
    PRIVATE
        ketplus_codeindex
)
target_include_directories(ketplus_editor PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>"
)
ketplus_enable_warnings(ketplus_editor)
add_library(KetPlusCM::editor ALIAS ketplus_editor)

add_library(ketplus_index STATIC
    src/index/SymbolIndex.cpp
    src/index/SymbolIndex.h
)
target_link_libraries(ketplus_index PUBLIC Qt6::Core ketplus_editor ketplus_workspace)
target_include_directories(ketplus_index PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>"
)
ketplus_enable_warnings(ketplus_index)
add_library(KetPlusCM::index ALIAS ketplus_index)

add_library(ketplus_git_ui STATIC
    src/git/GitChangesPanel.cpp
    src/git/GitChangesPanelActions.cpp
    src/git/GitChangesPanel.h
    src/git/GitDiffView.cpp
    src/git/GitDiffView.h
)
target_link_libraries(ketplus_git_ui
    PUBLIC Qt6::Widgets ketplus_editor ketplus_git ketplus_ui
)
target_include_directories(ketplus_git_ui PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>"
)
ketplus_enable_warnings(ketplus_git_ui)
add_library(KetPlusCM::git_ui ALIAS ketplus_git_ui)

add_library(ketplus_settings_ui STATIC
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
    src/app/SettingsFontNames.h
)
target_link_libraries(ketplus_settings_ui PUBLIC Qt6::Widgets ketplus_editor ketplus_ui
    PRIVATE ketplus_vscode_import ketplus_jetbrains_import)
target_include_directories(ketplus_settings_ui PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>"
)
ketplus_enable_warnings(ketplus_settings_ui)
add_library(KetPlusCM::settings_ui ALIAS ketplus_settings_ui)

if(KETPLUS_CM_BUILD_APP)
    set(ketplus_platform_sources)
    if(APPLE)
        set(ketplus_macos_icon "${CMAKE_CURRENT_SOURCE_DIR}/assets/icons/KetPlus.icns")
        set_source_files_properties(
            "${ketplus_macos_icon}"
            PROPERTIES MACOSX_PACKAGE_LOCATION "Resources"
        )
        list(APPEND ketplus_platform_sources "${ketplus_macos_icon}")
    elseif(WIN32)
        list(APPEND ketplus_platform_sources assets/icons/KetPlus.rc)
    endif()

    # The Lite window, shared by the app and ketplus_lite_window_tests.
    set(ketplus_lite_window_sources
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
        src/app/ReviewCapture.cpp
        src/app/ReviewCapture.h
    )
    set(ketplus_lite_window_libraries
        Qt6::Widgets
        KetPlusCM::core
        KetPlusCM::editor
        KetPlusCM::git
        KetPlusCM::git_ui
        KetPlusCM::index
        KetPlusCM::preview
        KetPlusCM::settings_ui
        KetPlusCM::terminal
        KetPlusCM::ui
        KetPlusCM::workspace
    )
    qt_add_executable(ketplus_cm WIN32 MACOSX_BUNDLE
        ${ketplus_lite_window_sources}
        src/main.cpp
        ${ketplus_platform_sources}
    )
    target_link_libraries(ketplus_cm PRIVATE ${ketplus_lite_window_libraries})
    target_compile_definitions(ketplus_cm PRIVATE
        KETPLUS_CM_VERSION="${PROJECT_VERSION}"
    )
    ketplus_enable_warnings(ketplus_cm)

    ketplus_cm_add_bundled_fonts(ketplus_cm ketplus_bundled_fonts)

    qt_add_resources(ketplus_cm "ketplus_brand"
        PREFIX "/brand"
        BASE "${CMAKE_CURRENT_SOURCE_DIR}/assets/brand"
        FILES
            "${CMAKE_CURRENT_SOURCE_DIR}/assets/brand/ketplus-app-icon.png"
            "${CMAKE_CURRENT_SOURCE_DIR}/assets/brand/ketplus-mark-256.png"
    )

    if(APPLE)
        set(ketplus_output_name "KetPlus CM")
    elseif(WIN32)
        set(ketplus_output_name "KetPlusCM")
    else()
        set(ketplus_output_name "ketplus-cm")
    endif()

    set_target_properties(ketplus_cm PROPERTIES
        OUTPUT_NAME "${ketplus_output_name}"
        MACOSX_BUNDLE_BUNDLE_NAME "FaifoCode"
        MACOSX_BUNDLE_GUI_IDENTIFIER "com.ketsuite.ketplus.cm"
        MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
        MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
    )

    if(APPLE)
        set_target_properties(ketplus_cm PROPERTIES MACOSX_BUNDLE_ICON_FILE "KetPlus.icns")
    endif()

    install(TARGETS ketplus_cm
        BUNDLE DESTINATION .
        RUNTIME DESTINATION bin
    )

    set(ketplus_app_licenses "share/licenses/ketplus-cm")
    if(APPLE)
        set(ketplus_app_licenses "KetPlus CM.app/Contents/Resources/licenses")
    endif()
    install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/../LICENSE" THIRD_PARTY_NOTICES.md
        DESTINATION "${ketplus_app_licenses}")
    if(UNIX AND NOT APPLE)
        # The desktop entry and the hicolor icons (assets/icons/generate-app-icons.sh).
        install(FILES assets/linux/ketplus.desktop DESTINATION share/applications)
        install(DIRECTORY assets/linux/hicolor/ DESTINATION share/icons/hicolor)
    endif()
    # THIRD_PARTY_NOTICES.md names these texts by their path in this tree.
    install(DIRECTORY third_party/licenses/
        DESTINATION "${ketplus_app_licenses}/third_party/licenses"
    )
endif()

if(APPLE AND KETPLUS_CM_BUILD_APP AND KETPLUS_CM_BUILD_TERMINAL_APP)
    set(ketplus_terminal_app_icon "${CMAKE_CURRENT_SOURCE_DIR}/assets/icons/KetPlusTerminal.icns")
    set_source_files_properties(
        "${ketplus_terminal_app_icon}"
        PROPERTIES MACOSX_PACKAGE_LOCATION "Resources"
    )

    add_library(ketplus_terminal_app_ui STATIC
        src/terminal_app/TerminalWindow.cpp
        src/terminal_app/TerminalWindow.h
    )
    target_link_libraries(ketplus_terminal_app_ui
        PUBLIC
            Qt6::Widgets
            KetPlusCM::terminal_ui
            KetPlusCM::ui
    )
    ketplus_enable_warnings(ketplus_terminal_app_ui)

    qt_add_executable(ketplus_terminal_app MACOSX_BUNDLE
        src/terminal_app/TerminalApplication.cpp
        src/terminal_app/TerminalApplication.h
        src/terminal_app/main.cpp
        "${ketplus_terminal_app_icon}"
    )
    target_link_libraries(ketplus_terminal_app
        PRIVATE
            Qt6::Widgets
            ketplus_terminal_app_ui
    )
    target_compile_definitions(ketplus_terminal_app PRIVATE
        KETPLUS_CM_VERSION="${PROJECT_VERSION}"
    )
    ketplus_enable_warnings(ketplus_terminal_app)

    ketplus_cm_add_bundled_fonts(ketplus_terminal_app ketplus_bundled_fonts)

    # Finder shows the bundle's localized name instead of its ASCII file name (ADR 0029).
    foreach(ketplus_terminal_language IN ITEMS en vi)
        set(ketplus_terminal_strings
            "${CMAKE_CURRENT_SOURCE_DIR}/src/terminal_app/${ketplus_terminal_language}.lproj/InfoPlist.strings"
        )
        target_sources(ketplus_terminal_app PRIVATE "${ketplus_terminal_strings}")
        set_source_files_properties("${ketplus_terminal_strings}" PROPERTIES
            MACOSX_PACKAGE_LOCATION "Resources/${ketplus_terminal_language}.lproj"
        )
    endforeach()

    qt_add_resources(ketplus_terminal_app "ketplus_terminal_brand"
        PREFIX "/brand"
        BASE "${CMAKE_CURRENT_SOURCE_DIR}/assets/brand"
        FILES "${CMAKE_CURRENT_SOURCE_DIR}/assets/brand/ketplus-terminal-icon.png"
    )

    set_target_properties(ketplus_terminal_app PROPERTIES
        OUTPUT_NAME "KetPlus Terminal"
        MACOSX_BUNDLE_BUNDLE_NAME "FaifoTerm"
        MACOSX_BUNDLE_GUI_IDENTIFIER "com.ketsuite.ketplus.terminal"
        MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
        MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
        MACOSX_BUNDLE_ICON_FILE "KetPlusTerminal.icns"
        MACOSX_BUNDLE_INFO_PLIST
            "${CMAKE_CURRENT_SOURCE_DIR}/src/terminal_app/Info.plist.in"
    )

    install(TARGETS ketplus_terminal_app BUNDLE DESTINATION .)
    # The bundle ships on its own, so it carries the notices and every license text they name.
    # Installed before the bundle is signed below.
    set(ketplus_terminal_licenses "KetPlus Terminal.app/Contents/Resources/licenses")
    install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/../LICENSE" THIRD_PARTY_NOTICES.md
        DESTINATION "${ketplus_terminal_licenses}"
    )
    install(DIRECTORY third_party/licenses/
        DESTINATION "${ketplus_terminal_licenses}/third_party/licenses"
    )
    qt_generate_deploy_app_script(
        TARGET ketplus_terminal_app
        OUTPUT_SCRIPT ketplus_terminal_deploy_script
        NO_PLUGINS
        NO_TRANSLATIONS
        NO_UNSUPPORTED_PLATFORM_ERROR
    )
    install(SCRIPT "${ketplus_terminal_deploy_script}")
    install(CODE [[
        set(terminal_bundle
            "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}/KetPlus Terminal.app"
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
            message(FATAL_ERROR "Unable to ad-hoc sign KetPlus Terminal.app")
        endif()
    ]])
endif()

if(KETPLUS_CM_BUILD_BENCHMARKS)
    qt_add_executable(ketplus_editor_benchmark benchmarks/EditorBenchmark.cpp)
    target_link_libraries(ketplus_editor_benchmark
        PRIVATE Qt6::Widgets ketplus_editor ketplus_workspace
    )
    ketplus_enable_warnings(ketplus_editor_benchmark)
endif()

if(KETPLUS_CM_BUILD_TESTS)
    add_executable(ketplus_generate_builtin_schemes tools/color-schemes/GenerateBuiltinSchemes.cpp)
    target_link_libraries(ketplus_generate_builtin_schemes PRIVATE ketplus_vscode_import ketplus_jetbrains_import)
    ketplus_enable_warnings(ketplus_generate_builtin_schemes)
    enable_testing()
    find_package(Qt6 6.8 REQUIRED COMPONENTS Test)

    function(ketplus_cm_add_test test_name target)
        if(WIN32)
            add_test(
                NAME ${test_name}
                COMMAND ${target} -o "${CMAKE_BINARY_DIR}/${test_name}.txt,txt"
            )
        else()
            add_test(NAME ${test_name} COMMAND ${target} -o -,txt)
        endif()
    endfunction()

    add_executable(ketplus_scheme_rendering_tests tests/SchemeRenderingTest.cpp)
    target_link_libraries(ketplus_scheme_rendering_tests PRIVATE Qt6::Test ketplus_preview)
    ketplus_enable_warnings(ketplus_scheme_rendering_tests)
    ketplus_cm_add_test(ketplus_scheme_rendering_tests ketplus_scheme_rendering_tests)
    set_tests_properties(ketplus_scheme_rendering_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    add_executable(ketplus_scheme_manager_tests tests/SchemeManagerTest.cpp)
    target_link_libraries(ketplus_scheme_manager_tests PRIVATE Qt6::Test ketplus_ui)
    ketplus_enable_warnings(ketplus_scheme_manager_tests)
    ketplus_cm_add_test(ketplus_scheme_manager_tests ketplus_scheme_manager_tests)
    set_tests_properties(ketplus_scheme_manager_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    add_executable(ketplus_scheme_consumer_tests tests/SchemeConsumerTest.cpp)
    target_link_libraries(ketplus_scheme_consumer_tests PRIVATE Qt6::Test ketplus_editor ketplus_terminal_ui)
    ketplus_enable_warnings(ketplus_scheme_consumer_tests)
    ketplus_cm_add_test(ketplus_scheme_consumer_tests ketplus_scheme_consumer_tests)
    set_tests_properties(ketplus_scheme_consumer_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    add_executable(ketplus_theme_selection_tests
        tests/ThemeSelectionTest.cpp src/ui/theme/ThemeSelection.cpp)
    target_include_directories(ketplus_theme_selection_tests PRIVATE src)
    target_link_libraries(ketplus_theme_selection_tests PRIVATE Qt6::Test Qt6::Core)
    ketplus_enable_warnings(ketplus_theme_selection_tests)
    ketplus_cm_add_test(ketplus_theme_selection_tests ketplus_theme_selection_tests)
    set_tests_properties(ketplus_theme_selection_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    add_executable(ketplus_color_scheme_tests tests/ColorSchemeTest.cpp)
    target_link_libraries(ketplus_color_scheme_tests PRIVATE Qt6::Test ketplus_ui)
    ketplus_enable_warnings(ketplus_color_scheme_tests)
    ketplus_cm_add_test(ketplus_color_scheme_tests ketplus_color_scheme_tests)
    set_tests_properties(ketplus_color_scheme_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")


    add_executable(ketplus_theme_input_tests tests/ThemeInputTest.cpp)
    target_link_libraries(ketplus_theme_input_tests PRIVATE Qt6::Test ketplus_theme_io ketplus_miniz)
    ketplus_enable_warnings(ketplus_theme_input_tests)
    ketplus_cm_add_test(ketplus_theme_input_tests ketplus_theme_input_tests)
    set_tests_properties(ketplus_theme_input_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    add_executable(ketplus_vscode_import_tests tests/VsCodeImportTest.cpp)
    target_link_libraries(ketplus_vscode_import_tests PRIVATE Qt6::Test ketplus_vscode_import)
    target_include_directories(ketplus_vscode_import_tests SYSTEM PRIVATE "${ketplus_miniz_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/miniz-include")
    target_compile_definitions(ketplus_vscode_import_tests PRIVATE
        VSCODE_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/vscode")
    ketplus_enable_warnings(ketplus_vscode_import_tests)
    ketplus_cm_add_test(ketplus_vscode_import_tests ketplus_vscode_import_tests)
    set_tests_properties(ketplus_vscode_import_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    add_executable(ketplus_jetbrains_import_tests tests/JetBrainsImportTest.cpp)
    target_link_libraries(ketplus_jetbrains_import_tests PRIVATE Qt6::Test ketplus_jetbrains_import)
    target_include_directories(ketplus_jetbrains_import_tests SYSTEM PRIVATE "${ketplus_miniz_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/miniz-include")
    target_compile_definitions(ketplus_jetbrains_import_tests PRIVATE
        JETBRAINS_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/jetbrains")
    ketplus_enable_warnings(ketplus_jetbrains_import_tests)
    ketplus_cm_add_test(ketplus_jetbrains_import_tests ketplus_jetbrains_import_tests)
    set_tests_properties(ketplus_jetbrains_import_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    add_executable(ketplus_builtin_scheme_tests tests/BuiltinSchemeTest.cpp)
    target_link_libraries(ketplus_builtin_scheme_tests PRIVATE Qt6::Test ketplus_ui)
    target_compile_definitions(ketplus_builtin_scheme_tests PRIVATE KETPLUS_SOURCE_ROOT="${CMAKE_CURRENT_SOURCE_DIR}/..")
    ketplus_enable_warnings(ketplus_builtin_scheme_tests)
    ketplus_cm_add_test(ketplus_builtin_scheme_tests ketplus_builtin_scheme_tests)
    set_tests_properties(ketplus_builtin_scheme_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")


    add_executable(ketplus_tests tests/DocumentTest.cpp)
    target_link_libraries(ketplus_tests PRIVATE Qt6::Test ketplus_core)
    ketplus_enable_warnings(ketplus_tests)

    ketplus_cm_add_test(ketplus_tests ketplus_tests)

    add_executable(ketplus_editor_file_refresh_tests tests/EditorFileRefreshTest.cpp)
    target_link_libraries(ketplus_editor_file_refresh_tests PRIVATE Qt6::Test KetPlusCM::editor)
    ketplus_enable_warnings(ketplus_editor_file_refresh_tests)
    ketplus_cm_add_test(ketplus_editor_file_refresh_tests ketplus_editor_file_refresh_tests)
    set_tests_properties(ketplus_editor_file_refresh_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    add_executable(ketplus_brand_lockup_tests tests/BrandLockupTest.cpp)
    target_link_libraries(ketplus_brand_lockup_tests PRIVATE Qt6::Test ketplus_ui)
    ketplus_cm_add_bundled_fonts(ketplus_brand_lockup_tests ketplus_brand_lockup_fonts)
    qt_add_resources(ketplus_brand_lockup_tests "ketplus_brand_lockup_mark"
        PREFIX "/brand"
        BASE "${CMAKE_CURRENT_SOURCE_DIR}/assets/brand"
        FILES "${CMAKE_CURRENT_SOURCE_DIR}/assets/brand/ketplus-mark-256.png"
    )
    ketplus_enable_warnings(ketplus_brand_lockup_tests)
    ketplus_cm_add_test(ketplus_brand_lockup_tests ketplus_brand_lockup_tests)
    set_tests_properties(ketplus_brand_lockup_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    add_executable(ketplus_editor_tests tests/EditorWidgetTest.cpp)
    target_link_libraries(ketplus_editor_tests PRIVATE Qt6::Test ketplus_editor)
    ketplus_enable_warnings(ketplus_editor_tests)

    ketplus_cm_add_test(ketplus_editor_tests ketplus_editor_tests)
    set_tests_properties(ketplus_editor_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    add_executable(ketplus_editor_editing_tests tests/EditorEditingTest.cpp)
    target_link_libraries(ketplus_editor_editing_tests PRIVATE Qt6::Test ketplus_editor)
    ketplus_enable_warnings(ketplus_editor_editing_tests)
    ketplus_cm_add_test(ketplus_editor_editing_tests ketplus_editor_editing_tests)
    set_tests_properties(ketplus_editor_editing_tests PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
    )

    add_executable(ketplus_symbol_index_tests tests/SymbolIndexTest.cpp)
    target_link_libraries(ketplus_symbol_index_tests
        PRIVATE Qt6::Test ketplus_index
    )
    ketplus_enable_warnings(ketplus_symbol_index_tests)

    ketplus_cm_add_test(ketplus_symbol_index_tests ketplus_symbol_index_tests)
    set_tests_properties(ketplus_symbol_index_tests PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
    )

    add_executable(ketplus_scheme_library_tests tests/SchemeLibraryTest.cpp)
    target_link_libraries(ketplus_scheme_library_tests PRIVATE Qt6::Test KetPlusCM::settings_ui)
    target_compile_definitions(ketplus_scheme_library_tests PRIVATE
        SCHEME_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures")
    ketplus_cm_add_bundled_fonts(ketplus_scheme_library_tests ketplus_bundled_fonts)
    ketplus_enable_warnings(ketplus_scheme_library_tests)
    ketplus_cm_add_test(ketplus_scheme_library_tests ketplus_scheme_library_tests)
    set_tests_properties(ketplus_scheme_library_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    add_executable(ketplus_settings_tests
        tests/SettingsDialogTest.cpp
    )
    target_link_libraries(ketplus_settings_tests
        PRIVATE Qt6::Test KetPlusCM::settings_ui
    )
    ketplus_cm_add_bundled_fonts(ketplus_settings_tests ketplus_bundled_fonts)
    ketplus_enable_warnings(ketplus_settings_tests)

    ketplus_cm_add_test(ketplus_settings_tests ketplus_settings_tests)
    set_tests_properties(ketplus_settings_tests PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
    )

    add_executable(ketplus_refactor_wave_1_tests
        tests/RefactorWave1ContractTest.cpp
    )
    target_link_libraries(ketplus_refactor_wave_1_tests
        PRIVATE Qt6::Test KetPlusCM::settings_ui KetPlusCM::git
    )
    ketplus_enable_warnings(ketplus_refactor_wave_1_tests)

    ketplus_cm_add_test(ketplus_refactor_wave_1_tests ketplus_refactor_wave_1_tests)
    set_tests_properties(ketplus_refactor_wave_1_tests PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
    )

    add_executable(ketplus_workspace_tests tests/ExplorerPanelTest.cpp)
    target_link_libraries(ketplus_workspace_tests PRIVATE Qt6::Test ketplus_workspace)
    ketplus_enable_warnings(ketplus_workspace_tests)

    ketplus_cm_add_test(ketplus_workspace_tests ketplus_workspace_tests)
    set_tests_properties(ketplus_workspace_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    add_executable(ketplus_navigation_tests tests/NavigationTest.cpp)
    target_link_libraries(ketplus_navigation_tests
        PRIVATE Qt6::Test ketplus_editor ketplus_workspace
    )
    ketplus_enable_warnings(ketplus_navigation_tests)

    ketplus_cm_add_test(ketplus_navigation_tests ketplus_navigation_tests)
    set_tests_properties(ketplus_navigation_tests PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
    )

    add_executable(ketplus_search_view_tests tests/SearchViewTest.cpp)
    target_link_libraries(ketplus_search_view_tests
        PRIVATE Qt6::Test ketplus_editor ketplus_workspace
    )
    ketplus_enable_warnings(ketplus_search_view_tests)

    ketplus_cm_add_test(ketplus_search_view_tests ketplus_search_view_tests)
    set_tests_properties(ketplus_search_view_tests PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
    )

    add_executable(ketplus_run_command_tests tests/RunCommandTest.cpp)
    target_link_libraries(ketplus_run_command_tests PRIVATE Qt6::Test KetPlusCM::terminal_ui)
    ketplus_enable_warnings(ketplus_run_command_tests)
    ketplus_cm_add_test(ketplus_run_command_tests ketplus_run_command_tests)
    set_tests_properties(ketplus_run_command_tests PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
    )

    add_executable(ketplus_pty_backend_tests tests/PtyBackendTest.cpp)
    target_link_libraries(ketplus_pty_backend_tests
        PRIVATE Qt6::Test KetPlusCM::terminal_core
    )
    ketplus_enable_warnings(ketplus_pty_backend_tests)
    ketplus_cm_add_test(ketplus_pty_backend_tests ketplus_pty_backend_tests)

    add_executable(ketplus_terminal_tests tests/PtyProcessTest.cpp)
    target_link_libraries(ketplus_terminal_tests
        PRIVATE Qt6::Test KetPlusCM::terminal_ui
    )
    ketplus_enable_warnings(ketplus_terminal_tests)

    ketplus_cm_add_test(ketplus_terminal_tests ketplus_terminal_tests)
    set_tests_properties(ketplus_terminal_tests PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
    )
    if(WIN32)
        # Each test starts real cmd.exe shells whose cold start can take seconds; run in
        # parallel with the rest of the suite they miss their wait windows.
        set_tests_properties(ketplus_pty_backend_tests ketplus_terminal_tests PROPERTIES
            RUN_SERIAL TRUE
        )
    endif()

    if(APPLE AND TARGET ketplus_terminal_app_ui)
        add_executable(ketplus_terminal_app_tests tests/TerminalAppTest.cpp)
        ketplus_cm_add_bundled_fonts(ketplus_terminal_app_tests ketplus_bundled_fonts)
        target_link_libraries(ketplus_terminal_app_tests
            PRIVATE Qt6::Test ketplus_terminal_app_ui
        )
        ketplus_enable_warnings(ketplus_terminal_app_tests)
        ketplus_cm_add_test(ketplus_terminal_app_tests ketplus_terminal_app_tests)
        set_tests_properties(ketplus_terminal_app_tests PROPERTIES
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen;SHELL=/bin/sh"
        )
    endif()

    add_executable(ketplus_git_tests tests/GitParserTest.cpp)
    target_link_libraries(ketplus_git_tests PRIVATE Qt6::Test ketplus_git)
    ketplus_enable_warnings(ketplus_git_tests)

    ketplus_cm_add_test(ketplus_git_tests ketplus_git_tests)

    add_executable(ketplus_git_diff_view_tests
        tests/GitDiffViewTest.cpp
    )
    target_link_libraries(ketplus_git_diff_view_tests
        PRIVATE Qt6::Test KetPlusCM::git_ui
    )
    ketplus_enable_warnings(ketplus_git_diff_view_tests)

    ketplus_cm_add_test(ketplus_git_diff_view_tests ketplus_git_diff_view_tests)
    set_tests_properties(ketplus_git_diff_view_tests PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
    )

    add_executable(ketplus_git_changes_panel_tests
        tests/GitChangesPanelTest.cpp
    )
    target_link_libraries(ketplus_git_changes_panel_tests
        PRIVATE Qt6::Test KetPlusCM::git_ui
    )
    ketplus_enable_warnings(ketplus_git_changes_panel_tests)

    ketplus_cm_add_test(ketplus_git_changes_panel_tests ketplus_git_changes_panel_tests)
    set_tests_properties(ketplus_git_changes_panel_tests PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
    )

    add_executable(ketplus_hover_content_tests tests/HoverContentTest.cpp)
    target_link_libraries(ketplus_hover_content_tests PRIVATE Qt6::Test ketplus_editor)
    ketplus_enable_warnings(ketplus_hover_content_tests)
    ketplus_cm_add_test(ketplus_hover_content_tests ketplus_hover_content_tests)

    add_executable(ketplus_declaration_index_tests tests/DeclarationIndexTest.cpp)
    target_link_libraries(ketplus_declaration_index_tests PRIVATE Qt6::Test ketplus_codeindex)
    target_compile_definitions(ketplus_declaration_index_tests PRIVATE
        DECLARATION_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/declaration-index")
    ketplus_enable_warnings(ketplus_declaration_index_tests)
    ketplus_cm_add_test(ketplus_declaration_index_tests ketplus_declaration_index_tests)

    # Measurements for ADR 0138 on a real tree; run by hand, not by CTest.
    add_executable(ketplus_declaration_index_bench tests/DeclarationIndexBench.cpp)
    target_link_libraries(ketplus_declaration_index_bench PRIVATE Qt6::Concurrent ketplus_codeindex)
    ketplus_enable_warnings(ketplus_declaration_index_bench)

    add_executable(ketplus_editor_hover_tests tests/EditorHoverTest.cpp)
    target_link_libraries(ketplus_editor_hover_tests PRIVATE Qt6::Test ketplus_editor)
    ketplus_enable_warnings(ketplus_editor_hover_tests)
    ketplus_cm_add_test(ketplus_editor_hover_tests ketplus_editor_hover_tests)
    set_tests_properties(ketplus_editor_hover_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    add_executable(ketplus_markdown_modes_tests tests/MarkdownModesTest.cpp)
    target_link_libraries(ketplus_markdown_modes_tests PRIVATE Qt6::Test KetPlusCM::editor KetPlusCM::git_ui)
    ketplus_enable_warnings(ketplus_markdown_modes_tests)
    ketplus_cm_add_test(ketplus_markdown_modes_tests ketplus_markdown_modes_tests)
    set_tests_properties(ketplus_markdown_modes_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    add_executable(ketplus_mermaid_launch_tests tests/MermaidLaunchTest.cpp)
    target_link_libraries(ketplus_mermaid_launch_tests PRIVATE Qt6::Test ketplus_preview)
    ketplus_enable_warnings(ketplus_mermaid_launch_tests)
    ketplus_cm_add_test(ketplus_mermaid_launch_tests ketplus_mermaid_launch_tests)

    add_executable(ketplus_preview_tests tests/MarkdownPreviewPaneTest.cpp)
    target_link_libraries(ketplus_preview_tests PRIVATE Qt6::Test ketplus_preview)
    ketplus_enable_warnings(ketplus_preview_tests)

    ketplus_cm_add_test(ketplus_preview_tests ketplus_preview_tests)
    set_tests_properties(ketplus_preview_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    if(KETPLUS_CM_BUILD_APP)
        add_executable(ketplus_lite_window_tests
            tests/LiteWindowTest.cpp
            ${ketplus_lite_window_sources}
        )
        target_include_directories(ketplus_lite_window_tests PRIVATE src)
        target_link_libraries(ketplus_lite_window_tests
            PRIVATE Qt6::Test ${ketplus_lite_window_libraries}
        )
        ketplus_enable_warnings(ketplus_lite_window_tests)
        ketplus_cm_add_test(ketplus_lite_window_tests ketplus_lite_window_tests)
        set_tests_properties(ketplus_lite_window_tests PROPERTIES
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
        )
    endif()
endif()
