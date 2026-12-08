# The browser.v0 runtime for the Windows desktop (ADR 0009): the pinned node.exe, the apps/browser
# production dependencies and the skill, installed in lib\faifocode\faifocode-browser where
# findBundledBrowserRuntime looks beside bin\FaifoCodePro.exe. No browser is bundled: the runtime uses
# the installed Microsoft Edge or Google Chrome, or downloads Chrome for Testing on first need,
# and reports BROWSER_UNAVAILABLE with the reason when neither works.
# Included from WindowsDeploy.cmake for the Pro desktop only.
if(NOT TARGET faifocode_pro)
    return()
endif()

if(CMAKE_BUILD_TYPE STREQUAL "Release")
    set(faifocode_windows_browser_default ON)
else()
    set(faifocode_windows_browser_default OFF)
endif()
option(FAIFOCODE_BUNDLE_BROWSER_RUNTIME
    "Install the browser.v0 runtime in lib/faifocode/faifocode-browser"
    ${faifocode_windows_browser_default})
if(NOT FAIFOCODE_BUNDLE_BROWSER_RUNTIME)
    return()
endif()
set(FAIFOCODE_BROWSER_RUNTIME_DIR "" CACHE PATH
    "Prebuilt staged browser runtime to install instead of running package-runtime.mjs")
set(FAIFOCODE_NODE_CACHE "" CACHE PATH
    "Directory holding the pinned Node.js archive for package-runtime.mjs")

set(faifocode_browser_app "${PROJECT_SOURCE_DIR}/apps/browser")
include("${PROJECT_SOURCE_DIR}/cmake/FaifoCodeBrowserRuntime.cmake")
if(FAIFOCODE_BROWSER_RUNTIME_DIR)
    set(faifocode_browser_stage "${FAIFOCODE_BROWSER_RUNTIME_DIR}")
    faifocode_browser_check_runtime_manifest("${faifocode_browser_app}" "${faifocode_browser_stage}"
        win32-x64)
    faifocode_browser_check_runtime("${faifocode_browser_app}" "${faifocode_browser_stage}" FALSE)
else()
    find_program(FAIFOCODE_NODE_EXECUTABLE node
        DOC "Build-host Node.js (>= 22) used only to run package-runtime.mjs")
    if(NOT FAIFOCODE_NODE_EXECUTABLE)
        message(FATAL_ERROR
            "The Windows desktop package bundles the browser runtime: put node (>= 22) on PATH, set "
            "FAIFOCODE_BROWSER_RUNTIME_DIR to a staged runtime, or pass "
            "-DFAIFOCODE_BUNDLE_BROWSER_RUNTIME=OFF.")
    endif()
    set(faifocode_browser_stage "${CMAKE_BINARY_DIR}/browser-runtime/faifocode-browser")
    file(GLOB_RECURSE faifocode_browser_inputs CONFIGURE_DEPENDS
        "${faifocode_browser_app}/src/*" "${faifocode_browser_app}/.claude/skills/faifocode-browser/*")
    set(faifocode_browser_cache_argument)
    if(FAIFOCODE_NODE_CACHE)
        set(faifocode_browser_cache_argument --node-cache "${FAIFOCODE_NODE_CACHE}")
    endif()
    add_custom_command(OUTPUT "${faifocode_browser_stage}/runtime.json"
        COMMAND "${FAIFOCODE_NODE_EXECUTABLE}" "${faifocode_browser_app}/scripts/package-runtime.mjs"
            --out "${faifocode_browser_stage}" ${faifocode_browser_cache_argument}
        DEPENDS "${faifocode_browser_app}/scripts/package-runtime.mjs"
            "${faifocode_browser_app}/scripts/runtime-smoke.mjs"
            "${faifocode_browser_app}/runtime/node-runtime.json"
            "${faifocode_browser_app}/package.json" "${faifocode_browser_app}/package-lock.json"
            ${faifocode_browser_inputs}
        COMMENT "Staging the bundled browser runtime"
        VERBATIM)
    add_custom_target(faifocode_bundle_browser_runtime ALL
        DEPENDS "${faifocode_browser_stage}/runtime.json")
    add_dependencies(faifocode_pro faifocode_bundle_browser_runtime)
endif()

# A runtime staged from other sources would ship a stale src/: check again at install time.
install(CODE "
    execute_process(COMMAND \"${CMAKE_COMMAND}\"
        \"-DFAIFOCODE_BROWSER_APP_DIR=${faifocode_browser_app}\"
        \"-DFAIFOCODE_BROWSER_RUNTIME_DIR=${faifocode_browser_stage}\"
        -P \"${PROJECT_SOURCE_DIR}/cmake/FaifoCodeBrowserRuntime.cmake\"
        RESULT_VARIABLE faifocode_browser_check_result)
    if(NOT faifocode_browser_check_result EQUAL 0)
        message(FATAL_ERROR \"The staged browser runtime does not match this checkout\")
    endif()
" COMPONENT Runtime)
install(DIRECTORY "${faifocode_browser_stage}/"
    DESTINATION lib/faifocode/faifocode-browser COMPONENT Runtime)

# The runtime's own notices also sit with the other license texts, where the audit looks.
install(DIRECTORY "${faifocode_browser_stage}/licenses/"
    DESTINATION share/licenses/faifocode/browser-runtime COMPONENT Runtime)
install(FILES "${faifocode_browser_stage}/THIRD_PARTY_NOTICES.md"
    DESTINATION share/licenses/faifocode/browser-runtime COMPONENT Runtime)
