# Checks a Windows install tree the way a user's machine would meet it:
#   cmake -DSTAGE=<install prefix> [-DFAIFOCODE_VERSION=x.y.z] -P packaging/windows/VerifyStagedTree.cmake
# -DALLOW_BUNDLED_CLAUDE=ON accepts a development tree built with FAIFOCODE_BUNDLE_CLAUDE.
# Every program starts with PATH reduced to the Windows directories, so a Qt, OpenSSL or Visual
# Studio folder that happens to be on this machine's PATH cannot hide a missing DLL.
if(NOT STAGE OR NOT IS_DIRECTORY "${STAGE}")
    message(FATAL_ERROR "Pass -DSTAGE=<install prefix>")
endif()
# Programs below run from other working directories: use an absolute path.
get_filename_component(STAGE "${STAGE}" ABSOLUTE)

foreach(required
        bin/faifoengine.exe bin/faifoctl.exe bin/faifocode_job_executor.exe bin/Qt6Core.dll bin/libcrypto-3-x64.dll
        bin/vcruntime140.dll bin/msvcp140.dll plugins/sqldrivers/qsqlite.dll
        share/licenses/faifocode/LICENSE share/licenses/faifocode/THIRD_PARTY_NOTICES.md
        lib/faifocode/claude-sidecar/index.mjs lib/faifocode/claude-sidecar/package.json
        lib/faifocode/claude-sidecar/runtime.json)
    if(NOT EXISTS "${STAGE}/${required}")
        message(FATAL_ERROR "Missing from the staged tree: ${required}")
    endif()
endforeach()
if(NOT ALLOW_BUNDLED_CLAUDE)
    set(TREE "${STAGE}")
    include("${CMAKE_CURRENT_LIST_DIR}/../CheckNoClaude.cmake")
endif()
# Every license text the shipped files need, by name (docs/licensing.md, "Required distribution
# files"): an unrelated extra file must not make up for a missing one.
foreach(license_text OpenSSL-Apache-2.0.txt Qt-LGPL-3.0.txt GPL-3.0.txt
        Qt-Third-Party-Notices.txt Scintilla.txt Lexilla.txt KetPlus-Syntax-MPL-2.0.txt
        tree-sitter-MIT.txt tree-sitter-typescript-MIT.txt tree-sitter-javascript-MIT.txt
        libvterm-MIT.txt Porto-Faifo-OFL-1.1.txt FaifoQt-MPL-2.0.txt Faifo-Design-LICENSE.txt
        FaifoQt-Icons-OFL-1.1.txt
        Nayuki-QR-Code-generator-MIT.txt)
    if(NOT EXISTS "${STAGE}/share/licenses/faifocode/${license_text}")
        message(FATAL_ERROR "Missing license text in the staged tree: ${license_text}")
    endif()
endforeach()
# The Pro desktop carries the browser runtime (lib\faifocode\faifocode-browser) unless the package was
# configured without it. Its Node.js and npm licenses must be named in share\licenses.
set(browser_runtime "${STAGE}/lib/faifocode/faifocode-browser")
if(EXISTS "${STAGE}/bin/FaifoCode.exe" AND NOT EXISTS "${browser_runtime}")
    # A desktop package without the runtime lacks the agent browser tools: only a deliberate
    # -DALLOW_NO_BROWSER_RUNTIME=ON (a package configured with FAIFOCODE_BUNDLE_BROWSER_RUNTIME=OFF)
    # accepts that.
    if(NOT ALLOW_NO_BROWSER_RUNTIME)
        message(FATAL_ERROR
            "The staged desktop has no browser runtime (lib/faifocode/faifocode-browser). Pass "
            "-DALLOW_NO_BROWSER_RUNTIME=ON only for a package built without it.")
    endif()
    message(STATUS "No browser runtime in the staged tree (allowed)")
elseif(EXISTS "${browser_runtime}")
    foreach(required bin/node.exe runtime.json src/mcp.mjs src/cli.mjs
            node_modules/playwright-core/package.json THIRD_PARTY_NOTICES.md)
        if(NOT EXISTS "${browser_runtime}/${required}")
            message(FATAL_ERROR "Missing from the browser runtime: ${required}")
        endif()
    endforeach()
    foreach(required Node.js-LICENSE THIRD_PARTY_NOTICES.md)
        if(NOT EXISTS "${STAGE}/share/licenses/faifocode/browser-runtime/${required}")
            message(FATAL_ERROR "Missing browser runtime license file: ${required}")
        endif()
    endforeach()
    file(GLOB playwright_licenses
        "${STAGE}/share/licenses/faifocode/browser-runtime/playwright-core@*")
    if(NOT playwright_licenses)
        message(FATAL_ERROR "Missing the playwright-core license text in browser-runtime")
    endif()
endif()
if(EXISTS "${STAGE}/bin/vc_redist.x64.exe")
    message(FATAL_ERROR "vc_redist.x64.exe must not be staged; the runtime DLLs are app-local")
endif()

set(ENV{PATH} "$ENV{SystemRoot}\\System32;$ENV{SystemRoot}")
execute_process(COMMAND "${STAGE}/bin/faifoengine.exe" --build-info
    OUTPUT_VARIABLE build_info RESULT_VARIABLE result)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "faifoengine --build-info failed (${result}); a DLL is probably missing")
endif()
string(JSON product_version GET "${build_info}" product_version)
if(FAIFOCODE_VERSION AND NOT product_version STREQUAL FAIFOCODE_VERSION)
    message(FATAL_ERROR "Daemon reports ${product_version}, expected ${FAIFOCODE_VERSION}")
endif()
execute_process(COMMAND "${STAGE}/bin/faifoengine.exe" --check-runtime RESULT_VARIABLE result
    OUTPUT_QUIET)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "faifoengine --check-runtime failed (${result}): a Qt plugin is missing")
endif()
execute_process(COMMAND "${STAGE}/bin/faifocode_job_executor.exe" --check-runtime
    RESULT_VARIABLE result OUTPUT_QUIET)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "faifocode_job_executor --check-runtime failed (${result})")
endif()
execute_process(COMMAND "${STAGE}/bin/faifoctl.exe" --help RESULT_VARIABLE result OUTPUT_QUIET)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "faifoctl --help failed (${result})")
endif()
if(EXISTS "${browser_runtime}/runtime.json")
    # The bundled node.exe must start the entry FaifoCode launches (src/mcp.mjs) and answer an MCP
    # initialize request; stdin ending then stops the server.
    set(initialize_request "$ENV{TEMP}/faifocode-verify-initialize.json")
    file(WRITE "${initialize_request}"
        "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{\"protocolVersion\":\"2025-06-18\",\"capabilities\":{},\"clientInfo\":{\"name\":\"verify\",\"version\":\"0\"}}}\n")
    execute_process(COMMAND "${browser_runtime}/bin/node.exe" src/mcp.mjs
        WORKING_DIRECTORY "${browser_runtime}"
        INPUT_FILE "${initialize_request}"
        OUTPUT_VARIABLE mcp_reply RESULT_VARIABLE result ERROR_VARIABLE node_error TIMEOUT 60)
    file(REMOVE "${initialize_request}")
    if(NOT mcp_reply MATCHES "\"serverInfo\"")
        message(FATAL_ERROR
            "The bundled browser runtime did not answer initialize (${result}): ${node_error}")
    endif()
    message(STATUS "Browser runtime answered initialize")
endif()
if(EXISTS "${STAGE}/bin/FaifoCode.exe")
    # A GUI program has no console output to read: started without a display (offscreen) it must
    # still be running after a few seconds, so a missing DLL or plugin shows as an early exit.
    set(ENV{QT_QPA_PLATFORM} offscreen)
    set(ENV{FAIFOCODE_DISABLE_DAEMON_AUTOSTART} 1)
    execute_process(COMMAND "${STAGE}/bin/FaifoCode.exe" RESULT_VARIABLE result
        OUTPUT_QUIET ERROR_VARIABLE gui_error TIMEOUT 8)
    if(NOT result MATCHES "timeout")
        message(FATAL_ERROR "FaifoCode.exe did not stay up offscreen (${result}): ${gui_error}")
    endif()
    message(STATUS "FaifoCode.exe stayed up offscreen")
endif()
message(STATUS "Staged tree OK: daemon ${product_version}")
