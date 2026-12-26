# SPDX-License-Identifier: MPL-2.0
# Stops a packaging step whose tree holds the Claude Agent SDK, Claude Code, a vendor ACP
# adapter or anything npm installed for them. FaifoCode does not ship them: users install
# Claude (docs/decisions/2026-12-25-claude-user-installed-pair.md).
#   cmake -DTREE=<install prefix or .app> -P packaging/CheckNoClaude.cmake
# CPack runs it on its own staging folder before it writes a package (CPACK_PRE_BUILD_SCRIPTS).
if(CPACK_TEMPORARY_DIRECTORY)
    set(TREE "${CPACK_TEMPORARY_DIRECTORY}")
endif()
if(NOT TREE OR NOT IS_DIRECTORY "${TREE}")
    message(FATAL_ERROR "The Claude content check needs -DTREE=<install prefix or .app>")
endif()

file(GLOB_RECURSE claude_check_entries LIST_DIRECTORIES true RELATIVE "${TREE}" "${TREE}/*")
set(claude_check_found "")
foreach(entry IN LISTS claude_check_entries)
    # The first path of each thing is enough: not every file under it.
    if("/${entry}" MATCHES "/claude-sidecar/node_modules$"
            OR "/${entry}" MATCHES "/node_modules/@anthropic-ai$"
            OR "/${entry}" MATCHES "/(claude-agent-sdk|claude-agent-acp|claude-code-acp)[^/]*$"
            OR "/${entry}" MATCHES "/node_modules/(@[^/]+/)?claude-code[^/]*$"
            OR ("/${entry}" MATCHES "/claude(\\.exe)?$" AND NOT IS_DIRECTORY "${TREE}/${entry}"))
        list(APPEND claude_check_found "${entry}")
    endif()
endforeach()
if(claude_check_found)
    list(LENGTH claude_check_found claude_check_count)
    list(SUBLIST claude_check_found 0 8 claude_check_shown)
    list(JOIN claude_check_shown "\n  " claude_check_shown)
    message(FATAL_ERROR
        "This tree holds Claude, which FaifoCode does not ship (${claude_check_count} entries in "
        "${TREE}):\n  ${claude_check_shown}\n"
        "Configure with -DFAIFOCODE_BUNDLE_CLAUDE=OFF (the default), rebuild and install into an "
        "empty prefix.")
endif()
