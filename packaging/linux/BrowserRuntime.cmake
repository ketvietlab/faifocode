# SPDX-License-Identifier: MPL-2.0
# The browser.v0 runtime of the Linux packages, installed in lib/faifocode/faifocode-browser,
# where FaifoEngine and FaifoCode find it (ADR 0022). apps/daemon includes this file, so the
# headless package and the desktop package stage and install it in one place. Staging needs a
# build-host node and network (nodejs.org, npm registry). No browser is bundled.
if(CMAKE_BUILD_TYPE STREQUAL "Release" AND NOT FAIFOCODE_BUILD_DESKTOP
   AND NOT FAIFOCODE_LINUX_RUNNER_PACKAGE)
    set(faifocode_linux_browser_default ON)
else()
    set(faifocode_linux_browser_default OFF)
endif()
option(FAIFOCODE_BUNDLE_BROWSER_RUNTIME
    "Bundle the browser.v0 runtime in lib/faifocode/faifocode-browser"
    ${faifocode_linux_browser_default})
# The desktop package always carries it.
if(NOT FAIFOCODE_BUNDLE_BROWSER_RUNTIME AND NOT FAIFOCODE_LINUX_DESKTOP_PACKAGE)
    return()
endif()

find_program(faifocode_linux_node NAMES node)
if(NOT faifocode_linux_node)
    message(FATAL_ERROR
        "Staging the browser runtime needs a build-host node >= 22. "
        "Pass -DFAIFOCODE_BUNDLE_BROWSER_RUNTIME=OFF to leave the runtime out.")
endif()
set(faifocode_linux_browser_app "${PROJECT_SOURCE_DIR}/apps/browser")
set(faifocode_linux_browser_stage "${CMAKE_BINARY_DIR}/linux-browser-runtime")
file(GLOB_RECURSE faifocode_linux_browser_sources CONFIGURE_DEPENDS
    "${faifocode_linux_browser_app}/src/*"
    "${faifocode_linux_browser_app}/scripts/*"
    "${faifocode_linux_browser_app}/.claude/skills/faifocode-browser/*")
add_custom_command(OUTPUT "${faifocode_linux_browser_stage}/runtime.json"
    COMMAND "${faifocode_linux_node}" "${faifocode_linux_browser_app}/scripts/package-runtime.mjs"
        --out "${faifocode_linux_browser_stage}"
    DEPENDS ${faifocode_linux_browser_sources}
        "${faifocode_linux_browser_app}/package.json"
        "${faifocode_linux_browser_app}/package-lock.json"
        "${faifocode_linux_browser_app}/runtime/node-runtime.json"
    COMMENT "Staging bundled browser runtime"
    VERBATIM)
add_custom_target(faifocode_bundle_browser_runtime ALL
    DEPENDS "${faifocode_linux_browser_stage}/runtime.json")

if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64)$")
    set(faifocode_linux_browser_platform linux-x64)
else()
    set(faifocode_linux_browser_platform linux-arm64)
endif()
# Stop an install with a missing or stale runtime, and leave none of an earlier one behind.
install(CODE "
include(\"${PROJECT_SOURCE_DIR}/cmake/FaifoCodeBrowserRuntime.cmake\")
faifocode_browser_check_runtime(\"${faifocode_linux_browser_app}\" \"${faifocode_linux_browser_stage}\" FALSE)
faifocode_browser_check_runtime_manifest(\"${faifocode_linux_browser_app}\"
    \"${faifocode_linux_browser_stage}\" \"${faifocode_linux_browser_platform}\")
if(NOT EXISTS \"${faifocode_linux_browser_stage}/bin/node\")
    message(FATAL_ERROR \"The browser runtime has no bin/node: ${faifocode_linux_browser_stage}\")
endif()
file(REMOVE_RECURSE \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/lib/faifocode/faifocode-browser\")
" COMPONENT Runtime)
install(DIRECTORY "${faifocode_linux_browser_stage}/"
    DESTINATION lib/faifocode/faifocode-browser USE_SOURCE_PERMISSIONS COMPONENT Runtime)
