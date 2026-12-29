# The digest apps/browser/scripts/source-digest.mjs writes to runtime.json as sourceSha256.
function(faifocode_browser_source_digest app_dir out_var)
    file(GLOB_RECURSE faifocode_digest_files RELATIVE "${app_dir}" LIST_DIRECTORIES false
        "${app_dir}/src/*" "${app_dir}/.claude/skills/faifocode-browser/*")
    list(APPEND faifocode_digest_files package.json package-lock.json)
    list(SORT faifocode_digest_files)
    set(faifocode_digest_manifest "")
    foreach(faifocode_digest_file IN LISTS faifocode_digest_files)
        file(SHA256 "${app_dir}/${faifocode_digest_file}" faifocode_digest_hash)
        string(APPEND faifocode_digest_manifest "${faifocode_digest_file}\n${faifocode_digest_hash}\n")
    endforeach()
    string(SHA256 faifocode_digest "${faifocode_digest_manifest}")
    set(${out_var} "${faifocode_digest}" PARENT_SCOPE)
endfunction()

# Fails unless the staged runtime's sourceSha256 matches app_dir. A runtime staged from another
# commit would ship stale src/ (for example an older origin policy) without any other mismatch
# (#94). This runs at configure time and again before every bundle and install, because sources
# or the runtime can change after configure.
function(faifocode_browser_check_runtime app_dir runtime_dir allow_stale)
    if(NOT EXISTS "${runtime_dir}/runtime.json")
        message(FATAL_ERROR "The browser runtime has no runtime.json: ${runtime_dir}")
    endif()
    file(READ "${runtime_dir}/runtime.json" faifocode_runtime_json)
    string(JSON faifocode_runtime_source ERROR_VARIABLE faifocode_json_error
        GET "${faifocode_runtime_json}" sourceSha256)
    faifocode_browser_source_digest("${app_dir}" faifocode_checkout_source)
    if(faifocode_runtime_source STREQUAL faifocode_checkout_source)
        return()
    endif()
    if(allow_stale)
        message(WARNING "The browser runtime ${runtime_dir} was staged from other sources.")
    else()
        message(FATAL_ERROR
            "The browser runtime ${runtime_dir} was staged from sources "
            "'${faifocode_runtime_source}', not this checkout's '${faifocode_checkout_source}'. "
            "Re-stage it with apps/browser/scripts/package-runtime.mjs, or pass "
            "-DFAIFOCODE_BROWSER_RUNTIME_ALLOW_STALE=ON deliberately.")
    endif()
endfunction()

# Fails unless everything the runtime needs is in runtime_dir: Node.js, the server, the skill and
# package files as app_dir has them, the production dependencies and the licence files. A
# runtime.json with the right digest says what was staged, not what is still there.
function(faifocode_browser_check_runtime_files app_dir runtime_dir)
    set(faifocode_incomplete "The browser runtime ${runtime_dir} is incomplete")
    foreach(faifocode_file bin/node src/mcp.mjs package.json package-lock.json
            .claude/skills/faifocode-browser/SKILL.md THIRD_PARTY_NOTICES.md licenses/Node.js-LICENSE)
        if(NOT EXISTS "${runtime_dir}/${faifocode_file}")
            message(FATAL_ERROR "${faifocode_incomplete}: it has no ${faifocode_file}")
        endif()
    endforeach()

    faifocode_browser_source_digest("${app_dir}" faifocode_checkout_source)
    faifocode_browser_source_digest("${runtime_dir}" faifocode_staged_source)
    if(NOT faifocode_staged_source STREQUAL faifocode_checkout_source)
        message(FATAL_ERROR "${faifocode_incomplete}: its src, skill or package files differ from "
            "${app_dir}")
    endif()

    # Every package npm ci --omit=dev installs on every platform.
    file(READ "${app_dir}/package-lock.json" faifocode_lock_json)
    string(JSON faifocode_count LENGTH "${faifocode_lock_json}" packages)
    math(EXPR faifocode_last "${faifocode_count} - 1")
    foreach(faifocode_index RANGE ${faifocode_last})
        string(JSON faifocode_package MEMBER "${faifocode_lock_json}" packages ${faifocode_index})
        if(faifocode_package STREQUAL "")
            continue()
        endif()
        set(faifocode_skipped FALSE)
        foreach(faifocode_flag dev optional devOptional peer)
            string(JSON faifocode_value ERROR_VARIABLE faifocode_json_error
                GET "${faifocode_lock_json}" packages "${faifocode_package}" ${faifocode_flag})
            if(NOT faifocode_json_error AND faifocode_value)
                set(faifocode_skipped TRUE)
            endif()
        endforeach()
        if(NOT faifocode_skipped AND NOT EXISTS "${runtime_dir}/${faifocode_package}/package.json")
            message(FATAL_ERROR "${faifocode_incomplete}: it has no ${faifocode_package}")
        endif()
    endforeach()

    file(READ "${runtime_dir}/THIRD_PARTY_NOTICES.md" faifocode_notices)
    string(REGEX MATCHALL "licenses/[A-Za-z0-9.@_-]+" faifocode_licences "${faifocode_notices}")
    foreach(faifocode_licence IN LISTS faifocode_licences)
        if(NOT EXISTS "${runtime_dir}/${faifocode_licence}")
            message(FATAL_ERROR "${faifocode_incomplete}: it has no ${faifocode_licence}")
        endif()
    endforeach()
endfunction()

# Fails unless a prebuilt runtime is the faifocode-browser runtime for this platform and the Node.js
# version pinned in apps/browser/runtime/node-runtime.json. platform is "darwin-arm64",
# "win32-x64", ... as package-runtime.mjs writes it.
function(faifocode_browser_check_runtime_manifest app_dir runtime_dir platform)
    if(NOT EXISTS "${runtime_dir}/runtime.json")
        message(FATAL_ERROR "The browser runtime has no runtime.json: ${runtime_dir}")
    endif()
    file(READ "${app_dir}/runtime/node-runtime.json" faifocode_node_pin_json)
    string(JSON faifocode_node_pin_version GET "${faifocode_node_pin_json}" version)
    file(READ "${runtime_dir}/runtime.json" faifocode_runtime_json)
    string(JSON faifocode_runtime_name ERROR_VARIABLE faifocode_json_error
        GET "${faifocode_runtime_json}" name)
    string(JSON faifocode_runtime_node ERROR_VARIABLE faifocode_json_error
        GET "${faifocode_runtime_json}" nodeVersion)
    string(JSON faifocode_runtime_platform ERROR_VARIABLE faifocode_json_error
        GET "${faifocode_runtime_json}" platform)
    if(NOT faifocode_runtime_name STREQUAL "faifocode-browser"
       OR NOT faifocode_runtime_node STREQUAL faifocode_node_pin_version
       OR NOT faifocode_runtime_platform STREQUAL platform)
        message(FATAL_ERROR
            "The browser runtime ${runtime_dir} is '${faifocode_runtime_name}' node "
            "'${faifocode_runtime_node}' platform '${faifocode_runtime_platform}'; this build needs "
            "faifocode-browser node ${faifocode_node_pin_version} ${platform}. "
            "Re-stage it with apps/browser/scripts/package-runtime.mjs.")
    endif()
endfunction()

# Script mode, with -DFAIFOCODE_BROWSER_APP_DIR=<dir>:
#   alone, prints the digest;
#   with -DFAIFOCODE_BROWSER_RUNTIME_DIR=<dir> [-DFAIFOCODE_BROWSER_RUNTIME_ALLOW_STALE=ON], checks it.
if(CMAKE_SCRIPT_MODE_FILE STREQUAL CMAKE_CURRENT_LIST_FILE)
    if(DEFINED FAIFOCODE_BROWSER_RUNTIME_DIR)
        faifocode_browser_check_runtime("${FAIFOCODE_BROWSER_APP_DIR}" "${FAIFOCODE_BROWSER_RUNTIME_DIR}"
            "${FAIFOCODE_BROWSER_RUNTIME_ALLOW_STALE}")
    else()
        faifocode_browser_source_digest("${FAIFOCODE_BROWSER_APP_DIR}" faifocode_digest_result)
        message("${faifocode_digest_result}")
    endif()
endif()
