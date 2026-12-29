# SPDX-License-Identifier: MPL-2.0
option(FAIFOCODE_LINUX_DESKTOP_PACKAGE "Stage the complete Linux Pro desktop runtime" OFF)
if(NOT FAIFOCODE_LINUX_DESKTOP_PACKAGE)
    return()
endif()
if(NOT FAIFOCODE_PRODUCTION_RELEASE OR FAIFOCODE_ENABLE_REMOTE_DEMO)
    message(FATAL_ERROR "Linux desktop packages require production control with remote demo disabled")
endif()

find_package(Python3 REQUIRED COMPONENTS Interpreter)
include("${PROJECT_SOURCE_DIR}/packaging/linux/RuntimePlugins.cmake")
# The browser runtime is staged and installed by BrowserRuntime.cmake, from apps/daemon.
add_dependencies(faifocode_pro faifocode_bundle_browser_runtime)
install(PROGRAMS "${PROJECT_SOURCE_DIR}/packaging/linux/run-desktop.sh"
    DESTINATION . RENAME faifocode-pro COMPONENT Runtime)

# Agent/Atlas QML lives in resource collections, rather than an executable-owned module.
file(GLOB faifocode_linux_qml CONFIGURE_DEPENDS
    "${PROJECT_SOURCE_DIR}/modules/ai/src/agent/qml/*.qml")
list(APPEND faifocode_linux_qml "${PROJECT_SOURCE_DIR}/packaging/linux/RuntimeImports.qml")
set_property(TARGET faifocode_pro PROPERTY QT_QML_MODULE_QML_FILES "${faifocode_linux_qml}")
set_property(TARGET faifocode_pro PROPERTY QT_QML_IMPORT_SCANNER_EXTRA_ROOT_PATHS
    "${PROJECT_SOURCE_DIR}/modules/ai/src/agent/qml")

get_filename_component(faifocode_linux_qt_prefix "${Qt6_DIR}/../../.." ABSOLUTE)
if(NOT EXISTS "${faifocode_linux_qt_prefix}/libexec/QtWebEngineProcess" OR
   NOT EXISTS "${faifocode_linux_qt_prefix}/resources/qtwebengine_resources.pak")
    message(FATAL_ERROR "The Qt SDK must include the Linux Qt WebEngine runtime")
endif()
install(PROGRAMS "${faifocode_linux_qt_prefix}/libexec/QtWebEngineProcess"
    DESTINATION libexec COMPONENT Runtime)
install(DIRECTORY "${faifocode_linux_qt_prefix}/resources/"
    DESTINATION resources COMPONENT Runtime)
install(DIRECTORY "${faifocode_linux_qt_prefix}/translations/qtwebengine_locales"
    DESTINATION translations COMPONENT Runtime)
qt6_generate_deploy_script(TARGET faifocode_pro NAME faifocode_linux_desktop
    OUTPUT_SCRIPT faifocode_linux_deploy_script CONTENT "
qt6_deploy_qml_imports(TARGET faifocode_pro PLUGINS_FOUND plugins_found)
qt6_deploy_runtime_dependencies(
    EXECUTABLE \"$<TARGET_FILE:faifocode_pro>\"
    ADDITIONAL_EXECUTABLES \"${faifocode_linux_qt_prefix}/libexec/QtWebEngineProcess\"
        \"$<TARGET_FILE:faifoengine>\" \"$<TARGET_FILE:faifoctl>\"
    ADDITIONAL_MODULES \${plugins_found}
    INCLUDE_PLUGIN_TYPES platforms webview imageformats iconengines sqldrivers tls
    INCLUDE_PLUGINS qoffscreen qwayland qxcb qsqlite
    EXCLUDE_PLUGINS ${faifocode_linux_excluded_runtime_plugins}
    GENERATE_QT_CONF NO_TRANSLATIONS)
file(WRITE \"\${QT_DEPLOY_PREFIX}/bin/qt.conf\"
    \"[Paths]\\nPrefix=..\\nLibraries=lib\\nLibraryExecutables=libexec\\nPlugins=plugins\\nQmlImports=qml\\nData=.\\nTranslations=translations\\n\")
file(COPY_FILE \"\${QT_DEPLOY_PREFIX}/bin/qt.conf\"
    \"\${QT_DEPLOY_PREFIX}/libexec/qt.conf\")
")
install(SCRIPT "${faifocode_linux_deploy_script}" COMPONENT Runtime)

set(FAIFOCODE_LINUX_PACKAGE_OUTPUT_DIR "${CMAKE_BINARY_DIR}/linux-packages" CACHE PATH
    "New directory in which to create the Linux engineering artifacts")
add_custom_target(faifocode_linux_packages
    COMMAND "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/packaging/linux/build-packages.py"
        --build-dir "${CMAKE_BINARY_DIR}" --out "${FAIFOCODE_LINUX_PACKAGE_OUTPUT_DIR}"
        --version "${PROJECT_VERSION}" --architecture "${CMAKE_SYSTEM_PROCESSOR}"
        --expected-control-url "${FAIFOCODE_CONTROL_URL}" --qt-version "${Qt6_VERSION}"
    # Every target the Runtime component installs, or `cmake --install` finds it missing.
    DEPENDS faifocode_pro faifoengine faifoctl faifocode-runner faifocode_bundle_browser_runtime
    USES_TERMINAL VERBATIM)
