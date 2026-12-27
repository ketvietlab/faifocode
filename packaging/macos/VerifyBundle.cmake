set(daemon "${FAIFOCODE_APP_BUNDLE}/Contents/Helpers/faifoengine")
if(NOT EXISTS "${daemon}")
    message(FATAL_ERROR "FaifoCode.app does not contain Contents/Helpers/faifoengine")
endif()

execute_process(
    COMMAND "${daemon}" --version
    RESULT_VARIABLE version_result
    OUTPUT_VARIABLE version_output
    ERROR_VARIABLE version_error
    OUTPUT_STRIP_TRAILING_WHITESPACE
)
if(NOT version_result EQUAL 0)
    message(FATAL_ERROR "Bundled daemon is not executable: ${version_error}")
endif()
if(NOT version_output STREQUAL "faifoengine ${FAIFOCODE_PRODUCT_VERSION}")
    message(FATAL_ERROR
        "Desktop/daemon version mismatch: expected ${FAIFOCODE_PRODUCT_VERSION}, got ${version_output}"
    )
endif()

execute_process(
    COMMAND "${daemon}" --check-runtime
    RESULT_VARIABLE runtime_result
    OUTPUT_VARIABLE runtime_output
    ERROR_VARIABLE runtime_error
    OUTPUT_STRIP_TRAILING_WHITESPACE
)
if(NOT runtime_result EQUAL 0)
    message(FATAL_ERROR
        "Bundled daemon cannot load its required Qt plugins: ${runtime_error}"
    )
endif()
if(NOT runtime_output STREQUAL "faifoengine runtime ok")
    message(FATAL_ERROR "Unexpected bundled daemon runtime check: ${runtime_output}")
endif()

# The job executor is a separate helper with its own plugin lookup. It opens its output spool
# with QSQLITE before it writes a receipt, so a missing driver fails every background job.
set(job_executor "${FAIFOCODE_APP_BUNDLE}/Contents/Helpers/faifocode_job_executor")
if(NOT EXISTS "${job_executor}")
    message(FATAL_ERROR "FaifoCode.app does not contain Contents/Helpers/faifocode_job_executor")
endif()
execute_process(
    COMMAND "${job_executor}" --check-runtime
    RESULT_VARIABLE executor_runtime_result
    OUTPUT_VARIABLE executor_runtime_output
    ERROR_VARIABLE executor_runtime_error
    OUTPUT_STRIP_TRAILING_WHITESPACE
)
if(NOT executor_runtime_result EQUAL 0)
    message(FATAL_ERROR
        "Bundled job executor cannot load its required Qt plugins: ${executor_runtime_error}"
    )
endif()
if(NOT executor_runtime_output STREQUAL "faifocode-job-executor runtime ok")
    message(FATAL_ERROR "Unexpected bundled job executor runtime check: ${executor_runtime_output}")
endif()

# A Release daemon cannot be pointed elsewhere at run time, so the relay compiled into the
# bundle must be the one this build was configured for.
if(FAIFOCODE_PRODUCTION_RELEASE OR (DEFINED FAIFOCODE_CONTROL_URL AND NOT FAIFOCODE_CONTROL_URL STREQUAL ""))
    execute_process(
        COMMAND "${daemon}" --build-info
        RESULT_VARIABLE build_info_result
        OUTPUT_VARIABLE build_info
        ERROR_VARIABLE build_info_error
        OUTPUT_STRIP_TRAILING_WHITESPACE
    )
    if(NOT build_info_result EQUAL 0)
        message(FATAL_ERROR "Bundled daemon cannot report its build: ${build_info_error}")
    endif()
    include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/FaifoCodeProductionControl.cmake")
    faifocode_verify_control_build_info("${build_info}" "${FAIFOCODE_CONTROL_URL}"
        "${FAIFOCODE_PRODUCTION_RELEASE}" "${FAIFOCODE_AGENT_UPDATES_ENABLED}")
endif()

execute_process(
    COMMAND /usr/libexec/PlistBuddy -c "Print :CFBundleShortVersionString"
        "${FAIFOCODE_APP_BUNDLE}/Contents/Info.plist"
    RESULT_VARIABLE app_version_result
    OUTPUT_VARIABLE app_version
    OUTPUT_STRIP_TRAILING_WHITESPACE
)
if(NOT app_version_result EQUAL 0 OR
   NOT "${app_version}" STREQUAL "${FAIFOCODE_PRODUCT_VERSION}")
    message(FATAL_ERROR
        "Desktop bundle version mismatch: expected ${FAIFOCODE_PRODUCT_VERSION}, got ${app_version}"
    )
endif()

include("${CMAKE_CURRENT_LIST_DIR}/VerifySparkleBundle.cmake")

file(GLOB_RECURSE bundled_codex LIST_DIRECTORIES false
    "${FAIFOCODE_APP_BUNDLE}/*codex*"
    "${FAIFOCODE_APP_BUNDLE}/*Codex*"
)
if(bundled_codex)
    message(FATAL_ERROR "Codex must remain external and was found in the app bundle: ${bundled_codex}")
endif()

if(EXISTS "${FAIFOCODE_APP_BUNDLE}/Contents/Helpers/claude-sidecar")
    message(FATAL_ERROR
        "Claude sidecar must live in Contents/Resources, not Contents/Helpers")
endif()
# Without the sidecar every Claude session fails with "Claude Agent SDK sidecar
# was not found", so a bundle without a complete one is never shippable.
set(sidecar_required_files index.mjs transcript.mjs input.mjs package.json runtime.json)
if(FAIFOCODE_BUNDLE_CLAUDE)
    list(APPEND sidecar_required_files node_modules/@anthropic-ai/claude-agent-sdk/package.json)
endif()
foreach(sidecar_required IN LISTS sidecar_required_files)
    if(NOT EXISTS "${FAIFOCODE_APP_BUNDLE}/Contents/Resources/claude-sidecar/${sidecar_required}")
        message(FATAL_ERROR
            "FaifoCode.app is missing Contents/Resources/claude-sidecar/${sidecar_required}; "
            "stage it with apps/daemon/providers/claude-sidecar/package-sidecar.mjs")
    endif()
endforeach()
# A build without the option must hold nothing an earlier bundled build left behind.
if(NOT FAIFOCODE_BUNDLE_CLAUDE)
    set(TREE "${FAIFOCODE_APP_BUNDLE}")
    include("${CMAKE_CURRENT_LIST_DIR}/../CheckNoClaude.cmake")
endif()

# Agents are told to read these default skills; a missing one silently drops it.
foreach(agent_skill IN ITEMS ket-atlas enterprise-grade frontend-design faifo-design)
    if(NOT EXISTS "${FAIFOCODE_APP_BUNDLE}/Contents/Resources/agent-skills/${agent_skill}/SKILL.md")
        message(FATAL_ERROR
            "FaifoCode.app is missing Contents/Resources/agent-skills/${agent_skill}/SKILL.md")
    endif()
endforeach()

file(GLOB_RECURSE sidecar_entries LIST_DIRECTORIES true
    "${FAIFOCODE_APP_BUNDLE}/Contents/Resources/claude-sidecar/*")
foreach(sidecar_entry IN LISTS sidecar_entries)
    if(IS_SYMLINK "${sidecar_entry}")
        file(READ_SYMLINK "${sidecar_entry}" sidecar_link)
        if(IS_ABSOLUTE "${sidecar_link}" OR NOT EXISTS "${sidecar_entry}")
            message(FATAL_ERROR "Claude sidecar contains a non-relocatable link: ${sidecar_entry}")
        endif()
    endif()
endforeach()

if(FAIFOCODE_REQUIRE_DEPLOYED_RUNTIME)
    set(required_runtime_paths
        "Contents/Frameworks/QtCore.framework/QtCore"
        "Contents/Frameworks/QtSql.framework/QtSql"
        "Contents/PlugIns/sqldrivers/libqsqlite.dylib"
        "Contents/PlugIns/libqtquickcontrols2plugin.dylib"
        "Contents/Resources/qml/QtQuick/Controls/qmldir"
    )
    foreach(relative_path IN LISTS required_runtime_paths)
        if(NOT EXISTS "${FAIFOCODE_APP_BUNDLE}/${relative_path}")
            message(FATAL_ERROR "FaifoCode.app is missing deployed runtime: ${relative_path}")
        endif()
    endforeach()

    if(IS_SYMLINK "${FAIFOCODE_APP_BUNDLE}/Contents/PlugIns/libqtquickcontrols2plugin.dylib")
        message(FATAL_ERROR "Deployed QML plugin must not point outside FaifoCode.app")
    endif()

    # Qt 6.11 leaves a link to the plugin next to its qmldir; Qt 6.12 removes it
    # and the QML engine finds the plugin under PlugIns. Accept both, but a
    # link that is left must stay inside the bundle.
    set(qml_side_plugin
        "${FAIFOCODE_APP_BUNDLE}/Contents/Resources/qml/QtQuick/Controls/libqtquickcontrols2plugin.dylib")
    if(IS_SYMLINK "${qml_side_plugin}")
        file(READ_SYMLINK "${qml_side_plugin}" qml_side_link)
        if(IS_ABSOLUTE "${qml_side_link}" OR NOT EXISTS "${qml_side_plugin}")
            message(FATAL_ERROR "Deployed QML plugin must not point outside FaifoCode.app")
        endif()
    endif()

    execute_process(
        COMMAND /usr/bin/otool -L
            "${FAIFOCODE_APP_BUNDLE}/Contents/MacOS/FaifoCode"
            "${daemon}"
            "${FAIFOCODE_APP_BUNDLE}/Contents/Helpers/faifocode_job_executor"
            "${FAIFOCODE_APP_BUNDLE}/Contents/PlugIns/libqtquickcontrols2plugin.dylib"
        RESULT_VARIABLE otool_result
        OUTPUT_VARIABLE dependency_output
        ERROR_VARIABLE otool_error
    )
    if(NOT otool_result EQUAL 0)
        message(FATAL_ERROR "Unable to inspect packaged dependencies: ${otool_error}")
    endif()
    if(dependency_output MATCHES "/(opt/homebrew|usr/local)/")
        message(FATAL_ERROR "FaifoCode.app contains build-machine dependencies: ${dependency_output}")
    endif()

    execute_process(
        COMMAND /usr/bin/codesign --verify --deep --strict "${FAIFOCODE_APP_BUNDLE}"
        RESULT_VARIABLE codesign_result
        ERROR_VARIABLE codesign_error
    )
    if(NOT codesign_result EQUAL 0)
        message(FATAL_ERROR "FaifoCode.app has an invalid code signature: ${codesign_error}")
    endif()
    # --deep does not reach Mach-O files under Contents/Resources, and a development
    # build with FAIFOCODE_BUNDLE_CLAUDE ships the native claude CLI and addons there.
    if(EXISTS "${FAIFOCODE_APP_BUNDLE}/Contents/Resources/claude-sidecar")
        file(GLOB_RECURSE sidecar_files LIST_DIRECTORIES false
            "${FAIFOCODE_APP_BUNDLE}/Contents/Resources/claude-sidecar/*")
        foreach(sidecar_file IN LISTS sidecar_files)
            file(READ "${sidecar_file}" sidecar_magic LIMIT 4 HEX)
            if(sidecar_magic MATCHES "^(cffaedfe|cefaedfe|cafebabe|feedfacf|feedface)$")
                execute_process(
                    COMMAND /usr/bin/codesign --verify --strict "${sidecar_file}"
                    RESULT_VARIABLE sidecar_codesign_result
                    ERROR_VARIABLE sidecar_codesign_error
                )
                if(NOT sidecar_codesign_result EQUAL 0)
                    message(FATAL_ERROR
                        "Claude sidecar binary is not signed: ${sidecar_file}: ${sidecar_codesign_error}")
                endif()
            endif()
        endforeach()
    endif()
endif()
