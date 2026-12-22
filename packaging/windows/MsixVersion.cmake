# The package version of the Microsoft Store package (packaging/windows/Msix.cmake).
# The Store requires four integers from 0 to 65535 where the first is not 0 and the last is 0:
# https://learn.microsoft.com/en-us/windows/apps/publish/publish-your-app/msix/app-package-requirements#package-version-numbering

# <project major + 1>.<minor>.<patch>.0, so that 0.x releases are accepted and the number still
# rises when the project reaches 1.0.0. The app itself keeps showing the project version.
function(faifocode_msix_version major minor patch output)
    math(EXPR first "${major} + 1")
    set(${output} "${first}.${minor}.${patch}.0" PARENT_SCOPE)
endfunction()

# Stops the build unless the Identity of an AppxManifest.xml has a version the Store accepts.
function(faifocode_check_msix_manifest_version manifest)
    file(READ "${manifest}" content)
    if(NOT content MATCHES "<Identity[^>]*[ \t\r\n]Version=\"([^\"]*)\"")
        message(FATAL_ERROR "${manifest} has no Identity Version")
    endif()
    set(version "${CMAKE_MATCH_1}")
    if(NOT version MATCHES "^([0-9]+)\\.([0-9]+)\\.([0-9]+)\\.([0-9]+)$")
        message(FATAL_ERROR "Package version ${version} is not four integers")
    endif()
    set(first "${CMAKE_MATCH_1}")
    set(parts "${first}" "${CMAKE_MATCH_2}" "${CMAKE_MATCH_3}")
    set(last "${CMAKE_MATCH_4}")
    if(first EQUAL 0 OR NOT last EQUAL 0)
        message(FATAL_ERROR
            "Package version ${version}: the Store needs a first part above 0 and a last part of 0")
    endif()
    foreach(part IN LISTS parts)
        if(part GREATER 65535)
            message(FATAL_ERROR "Package version ${version}: no part may exceed 65535")
        endif()
    endforeach()
    message(STATUS "MSIX package version: ${version}")
endfunction()
