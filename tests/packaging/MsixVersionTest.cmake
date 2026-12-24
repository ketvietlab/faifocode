cmake_minimum_required(VERSION 3.24)
# The Store package version and the manifest check of packaging/windows/MsixVersion.cmake.
set(source "${CMAKE_CURRENT_LIST_DIR}/../..")
include("${source}/packaging/windows/MsixVersion.cmake")

if(DEFINED MANIFEST)
    faifocode_check_msix_manifest_version("${MANIFEST}")
    return()
endif()

# An update must wait for a running FaifoCode, without raising the oldest Windows supported.
file(READ "${source}/packaging/windows/msix/AppxManifest.xml.in" template)
foreach(required IN ITEMS "<uap17:UpdateWhileInUse>defer</uap17:UpdateWhileInUse>"
        "IgnorableNamespaces=\"uap uap5 uap17 " "MinVersion=\"10.0.19041.0\"")
    string(FIND "${template}" "${required}" found)
    if(found EQUAL -1)
        message(FATAL_ERROR "the package manifest lacks ${required}")
    endif()
endforeach()

set(scratch "${CMAKE_CURRENT_BINARY_DIR}/msix-version-test")
file(REMOVE_RECURSE "${scratch}")

# The real manifest template, filled in with a version, then checked in a child process.
function(check_manifest version expected)
    set(FAIFOCODE_MSIX_VERSION "${version}")
    set(manifest "${scratch}/${version}/AppxManifest.xml")
    configure_file("${source}/packaging/windows/msix/AppxManifest.xml.in" "${manifest}" @ONLY)
    execute_process(
        COMMAND "${CMAKE_COMMAND}" "-DMANIFEST=${manifest}" -P "${CMAKE_CURRENT_FUNCTION_LIST_FILE}"
        RESULT_VARIABLE result OUTPUT_QUIET ERROR_QUIET)
    if(expected STREQUAL "accepted" AND NOT result EQUAL 0)
        message(FATAL_ERROR "manifest version ${version} was refused")
    elseif(expected STREQUAL "refused" AND result EQUAL 0)
        message(FATAL_ERROR "manifest version ${version} was accepted")
    endif()
endfunction()

# Project releases in order: each package version must be accepted and above the one before.
set(previous "0.0.0.0")
foreach(case IN ITEMS "0.3.16=1.3.16.0" "0.3.17=1.3.17.0" "0.4.0=1.4.0.0" "0.10.0=1.10.0.0"
        "1.0.0=2.0.0.0" "1.0.1=2.0.1.0" "2.0.0=3.0.0.0")
    string(REGEX MATCH "^([0-9]+)\\.([0-9]+)\\.([0-9]+)=(.*)$" matched "${case}")
    set(expected "${CMAKE_MATCH_4}")
    faifocode_msix_version("${CMAKE_MATCH_1}" "${CMAKE_MATCH_2}" "${CMAKE_MATCH_3}" version)
    if(NOT version STREQUAL expected)
        message(FATAL_ERROR "${case}: got ${version}")
    endif()
    if(NOT version VERSION_GREATER previous)
        message(FATAL_ERROR "${version} does not rise above ${previous}")
    endif()
    set(previous "${version}")
    check_manifest("${version}" accepted)
endforeach()

# What the Store refuses: a first part of 0 (the version the package had), a last part other
# than 0, a part above 65535, and anything that is not four integers.
foreach(version IN ITEMS 0.3.16.0 1.3.16.1 1.65536.0.0 65536.0.0.0 1.3.16)
    check_manifest("${version}" refused)
endforeach()
file(REMOVE_RECURSE "${scratch}")
