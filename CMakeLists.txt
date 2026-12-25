cmake_minimum_required(VERSION 3.24)


# One source tree builds FaifoText (Lite) and FaifoCode (Pro). FaifoCode adds Agent Workspace,
# Atlas, the daemon and remote sessions. Linux and Windows default to the Lite build.
if(APPLE)
    set(faifocode_default_edition "pro")
else()
    set(faifocode_default_edition "lite")
endif()
set(FAIFOCODE_EDITION "${faifocode_default_edition}" CACHE STRING
    "Edition to build: lite (FaifoText editor) or pro (FaifoCode IDE)")
set_property(CACHE FAIFOCODE_EDITION PROPERTY STRINGS lite pro)
if(NOT FAIFOCODE_EDITION MATCHES "^(lite|pro)$")
    message(FATAL_ERROR "FAIFOCODE_EDITION must be lite or pro; got '${FAIFOCODE_EDITION}'")
endif()
message(STATUS "FaifoCode edition: ${FAIFOCODE_EDITION}")

if(FAIFOCODE_EDITION STREQUAL "lite")
    project(FaifoCodeLite LANGUAGES C CXX)
    option(FAIFOCODE_BUILD_TESTS "Build the editor tests" ON)
    option(FAIFOCODE_BUILD_BENCHMARKS "Build the editor benchmarks" OFF)
    # core/ owns the Lite application. FORCE also undoes a Pro configuration of this build tree.
    set(FAIFOCODE_CM_BUILD_APP ON CACHE BOOL "" FORCE)
    set(FAIFOCODE_CM_BUILD_TESTS ${FAIFOCODE_BUILD_TESTS} CACHE BOOL "" FORCE)
    set(FAIFOCODE_CM_BUILD_BENCHMARKS ${FAIFOCODE_BUILD_BENCHMARKS} CACHE BOOL "" FORCE)
    if(FAIFOCODE_BUILD_TESTS)
        enable_testing()
    endif()
    add_subdirectory(core)
    return()
endif()

project(
    FaifoCode
    VERSION 0.3.53
    DESCRIPTION "The full FaifoCode desktop product"
    LANGUAGES C CXX
)

# MSVC options (/utf-8 and friends) for every target of the Pro tree, core/ included.
include(core/cmake/MsvcOptions.cmake)
# The compiler cache launcher, before any target: a target takes it when it is created, and
# core/ (which sets it again for the Lite tree) comes after modules/ and apps/.
include(core/cmake/CompilerCache.cmake)
if(APPLE)
    enable_language(OBJCXX)
endif()

option(FAIFOCODE_BUILD_TESTS "Build FaifoCode proprietary and integration tests" ON)
option(FAIFOCODE_BUILD_DESKTOP "Build the Desktop UI and public CM integration" ON)
option(FAIFOCODE_AUTO_UPGRADE_DAEMON "Replace an older idle daemon when an IPC client connects" ON)
option(FAIFOCODE_BUILD_BENCHMARKS "Build FaifoCode performance benchmarks" OFF)
option(FAIFOCODE_ENABLE_REMOTE_DEMO "Enable Debug-only synthetic remote-control data" OFF)
# The relay (Control API) the daemon talks to: the standalone FaifoCode runtime, which serves
# /v2/... at the root of its own host. Only a Debug build with the remote demo reads
# FAIFOCODE_CONTROL_URL from the environment, so a Release build meant for any other relay must
# name it here. `faifoengine --build-info` and the bundle check report the one compiled in.
include(cmake/FaifoCodeProductionControl.cmake)
faifocode_configure_production_control()
set(faifocode_staging_control_url "https://ketplus-staging.ketviet.vn")
set(FAIFOCODE_CONTROL_URL "${faifocode_staging_control_url}" CACHE STRING
    "Relay (Control API) base URL compiled into the daemon")
if(NOT FAIFOCODE_CONTROL_URL MATCHES "^https://[A-Za-z0-9.-]+(:[0-9]+)?(/[A-Za-z0-9._~-]+)*$" AND
   NOT FAIFOCODE_CONTROL_URL MATCHES
       "^http://(localhost|127\\.0\\.0\\.1)(:[0-9]+)?(/[A-Za-z0-9._~-]+)*$")
    message(FATAL_ERROR
        "FAIFOCODE_CONTROL_URL must be https://host[:port][/path], or http:// on loopback; "
        "got '${FAIFOCODE_CONTROL_URL}'")
endif()
message(STATUS "FaifoCode daemon relay: ${FAIFOCODE_CONTROL_URL}")
if(FAIFOCODE_BUILD_DESKTOP)
    include(cmake/Sparkle.cmake)
endif()
# After the relay and the Sparkle channel: both say whether this is a staging or production build.
include(cmake/FaifoCodeAgentUpdates.cmake)
faifocode_configure_agent_updates("${faifocode_staging_control_url}")

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTOUIC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")

find_package(Qt6 6.11 REQUIRED COMPONENTS
    Concurrent Core Gui Network Sql WebSockets
)
# T-56: lrelease compiles the team translations (modules/remote/translations).
find_package(Qt6 6.11 REQUIRED COMPONENTS LinguistTools)
if(FAIFOCODE_BUILD_DESKTOP)
    find_package(Qt6 6.11 REQUIRED COMPONENTS
        Core5Compat Qml Quick QuickControls2 Svg SvgWidgets WebView Widgets
    )
endif()
find_package(OpenSSL 3.0 REQUIRED COMPONENTS Crypto)
include(GNUInstallDirs)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    # Run a staged installation without the build-host Qt SDK on its search path.
    set(CMAKE_INSTALL_RPATH "$ORIGIN/../${CMAKE_INSTALL_LIBDIR}")
endif()

include(cmake/Warnings.cmake)
include(cmake/OffscreenTests.cmake)
include(cmake/TestLabels.cmake)

set(faifocode_daemon_release_manifest_url
    "https://github.com/ketvietlab/faifocode/releases/download/v${PROJECT_VERSION}/faifoengine-linux-manifest.json")
set(FAIFOCODE_DAEMON_RELEASE_MANIFEST_URL "${faifocode_daemon_release_manifest_url}"
    CACHE STRING "Version-matched GitHub Releases manifest URL; empty disables daemon installation")
if(NOT FAIFOCODE_DAEMON_RELEASE_MANIFEST_URL STREQUAL "" AND
   NOT FAIFOCODE_DAEMON_RELEASE_MANIFEST_URL STREQUAL "${faifocode_daemon_release_manifest_url}")
    message(FATAL_ERROR "Daemon release manifest must use the matching ketvietlab/faifocode GitHub release")
endif()
set(FAIFOCODE_DAEMON_RELEASE_PUBLIC_KEY "" CACHE STRING
    "Pinned Ed25519 public key for FaifoCode Linux release manifests (64 hex digits; empty disables installs)")
if(NOT FAIFOCODE_DAEMON_RELEASE_PUBLIC_KEY STREQUAL "")
    string(LENGTH "${FAIFOCODE_DAEMON_RELEASE_PUBLIC_KEY}" key_length)
    if(NOT key_length EQUAL 64 OR NOT FAIFOCODE_DAEMON_RELEASE_PUBLIC_KEY MATCHES "^[0-9a-f]+$")
        message(FATAL_ERROR "FAIFOCODE_DAEMON_RELEASE_PUBLIC_KEY must be 64 lowercase hex digits or empty")
    endif()
endif()
configure_file(
    cmake/FaifoCodeProductVersion.h.in
    "${CMAKE_CURRENT_BINARY_DIR}/generated/FaifoCodeProductVersion.h"
    @ONLY
)
add_library(faifocode_product_version INTERFACE)
target_include_directories(faifocode_product_version INTERFACE
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}/generated>"
)

# The daemon, faifoctl, the runner and their modules take the product data directory, the
# link checks and the rule for inspecting repositories from core/ (core/ProductData.h,
# core/PathLinks.h, core/GitInspection.h). A build without Desktop does not add core/, so it
# compiles those files under core's target name.
if(NOT FAIFOCODE_BUILD_DESKTOP)
    add_library(faifocode_product_data STATIC
        core/src/core/GitInspection.cpp core/src/core/PathLinks.cpp
        core/src/core/ProductData.cpp)
    target_include_directories(faifocode_product_data PUBLIC
        "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/core/src>")
    target_link_libraries(faifocode_product_data PUBLIC Qt6::Core)
    add_library(FaifoCodeCM::core ALIAS faifocode_product_data)
    # Search for a machine window (ADR 0144) is core's own, Qt Core only.
    add_library(faifocode_headless_workspace_search STATIC
        core/src/core/Document.cpp core/src/core/Document.h core/src/core/WorkspaceFileSystem.h
        core/src/workspace/WorkspaceFileIndex.cpp core/src/workspace/WorkspaceFileIndex.h
        core/src/workspace/WorkspaceSearch.cpp core/src/workspace/WorkspaceSearch.h)
    target_link_libraries(faifocode_headless_workspace_search PUBLIC faifocode_product_data)
    add_library(FaifoCodeCM::workspace_search ALIAS faifocode_headless_workspace_search)
    include(core/cmake/ShellIntegration.cmake)
    # A daemon test joins Source Control's own service to a daemon.
    if(FAIFOCODE_BUILD_TESTS)
        add_library(faifocode_headless_git STATIC
            core/src/git/GitCommand.cpp core/src/git/GitCommand.h
            core/src/git/GitInspectionCommand.cpp core/src/git/GitInspectionCommand.h
            core/src/git/GitParser.cpp core/src/git/GitParser.h
            core/src/git/GitService.cpp core/src/git/GitService.h
            core/src/git/GitServiceMutations.cpp core/src/git/GitTypes.h)
        target_link_libraries(faifocode_headless_git PUBLIC faifocode_product_data)
        add_library(FaifoCodeCM::git ALIAS faifocode_headless_git)
    endif()
endif()

add_subdirectory(modules/tools)
add_subdirectory(modules/store)
add_subdirectory(modules/browser)
add_subdirectory(modules/computer)
add_subdirectory(modules/remote)
add_subdirectory(modules/runner)
add_subdirectory(apps/daemon)
# Runners are Linux nodes (POSIX state directory and process control); nothing of apps/runner is
# built, installed or tested on Windows.
if(NOT WIN32)
    add_subdirectory(apps/runner)
endif()

if(FAIFOCODE_BUILD_DESKTOP)
    set(FAIFOQT_BUILD_QUICK ON CACHE BOOL "Build Két QML components for Pro" FORCE)
    set(FAIFOCODE_CM_BUILD_APP OFF CACHE BOOL "" FORCE)
    set(FAIFOCODE_CM_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(FAIFOCODE_CM_BUILD_BENCHMARKS OFF CACHE BOOL "" FORCE)
    add_subdirectory(core EXCLUDE_FROM_ALL)

    # Private chrome typography (Porto Faifo Sans, then platform fallbacks). Defined before modules/ai
    # so Agent Workspace and the desktop shell resolve one family.
    add_library(faifocode_typography STATIC
        apps/desktop/src/ui/InterfaceFont.cpp
        apps/desktop/src/ui/InterfaceFont.h
        apps/desktop/src/ui/SymbolIcon.cpp
        apps/desktop/src/ui/SymbolIcon.h
    )
    target_link_libraries(faifocode_typography PUBLIC Qt6::Gui Qt6::Svg Qt6::Widgets)
    # Public typography headers consume CM's shared zoom mapping and Két scaling API.
    target_link_libraries(faifocode_typography PUBLIC FaifoCodeCM::ui)
    target_include_directories(faifocode_typography PUBLIC
        "$<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/apps/desktop/src>"
    )
    faifocode_enable_warnings(faifocode_typography)
    # Porto Faifo Sans and Mono from core (core/cmake/BundledFonts.cmake); InterfaceFont loads them.
    faifocode_cm_add_bundled_fonts(faifocode_typography faifocode_ui_fonts)

    add_subdirectory(modules/ai)
    add_subdirectory(modules/atlas)
    add_subdirectory(apps/desktop)
endif()
option(FAIFOCODE_BUILD_SSH_INSTALL_UI_TESTS "Also build Connections installer tests without the desktop" OFF)
if(FAIFOCODE_BUILD_TESTS AND (FAIFOCODE_BUILD_DESKTOP OR FAIFOCODE_BUILD_SSH_INSTALL_UI_TESTS))
    enable_testing()
    add_subdirectory(tests/ssh-install-ui)
endif()
add_subdirectory(packaging)

if(FAIFOCODE_BUILD_BENCHMARKS)
    if(NOT FAIFOCODE_BUILD_DESKTOP)
        message(FATAL_ERROR "Product benchmarks require FAIFOCODE_BUILD_DESKTOP=ON")
    endif()
    add_subdirectory(benchmarks)
endif()

if(FAIFOCODE_BUILD_TESTS)
    enable_testing()
    add_test(NAME faifocode_production_control_tests
        COMMAND "${CMAKE_COMMAND}" -P "${PROJECT_SOURCE_DIR}/tests/packaging/ProductionControlTest.cmake")
    set_tests_properties(faifocode_production_control_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
    add_test(NAME faifocode_daemon_control_build_info_tests
        COMMAND "${CMAKE_COMMAND}" "-DFAIFOCODE_DAEMON=$<TARGET_FILE:faifoengine>"
            "-DFAIFOCODE_CONTROL_URL=${FAIFOCODE_CONTROL_URL}"
            "-DFAIFOCODE_PRODUCTION_RELEASE=${FAIFOCODE_PRODUCTION_RELEASE}"
            "-DFAIFOCODE_AGENT_UPDATES_ENABLED=${FAIFOCODE_AGENT_UPDATES_ENABLED}"
            -P "${PROJECT_SOURCE_DIR}/tests/packaging/DaemonControlBuildInfoTest.cmake")
    set_tests_properties(faifocode_daemon_control_build_info_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
    add_test(NAME faifocode_agent_updates_policy_tests
        COMMAND "${CMAKE_COMMAND}" -P "${PROJECT_SOURCE_DIR}/tests/packaging/AgentUpdatesPolicyTest.cmake")
    add_test(NAME faifocode_msix_version_tests
        COMMAND "${CMAKE_COMMAND}" -P "${PROJECT_SOURCE_DIR}/tests/packaging/MsixVersionTest.cmake")
    faifocode_label_tests(packaging)
    find_package(Qt6 6.11 REQUIRED COMPONENTS Test)
    if(FAIFOCODE_BUILD_DESKTOP)
        add_subdirectory(tests)
    else()
        add_subdirectory(tests/daemon)
    endif()
    add_subdirectory(tests/runner)
endif()

if(NOT APPLE OR NOT FAIFOCODE_BUILD_DESKTOP)
    install(FILES LICENSE THIRD_PARTY_NOTICES.md
        DESTINATION share/licenses/faifocode
        COMPONENT Runtime
    )
    install(DIRECTORY third_party/licenses/
        DESTINATION share/licenses/faifocode
        COMPONENT Runtime
    )
endif()
