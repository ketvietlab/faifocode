# Stops a release path whose package has no SBOM, an unknown component or a missing license text.
#   cmake -DSTAGE=<install prefix or .app> -DPYTHON=<python3> -P packaging/CheckComponentSbom.cmake
# CPack runs it on its own staging folder before it writes a package (CPACK_PRE_BUILD_SCRIPTS).
if(CPACK_TEMPORARY_DIRECTORY)
    set(PYTHON "${CPACK_FAIFOCODE_PYTHON}")
    set(script_dir "${CPACK_FAIFOCODE_PACKAGING_DIR}")
    file(GLOB_RECURSE licenses "${CPACK_TEMPORARY_DIRECTORY}/*/THIRD_PARTY_NOTICES.md")
    set(STAGE "")
    foreach(path IN LISTS licenses)
        # One pattern per if(): OR evaluates both and the second clears CMAKE_MATCH_1.
        if(path MATCHES "^(.*\\.app)/Contents/Resources/licenses/[^/]+$")
            set(STAGE "${CMAKE_MATCH_1}")
        elseif(path MATCHES "^(.*)/share/licenses/faifocode/[^/]+$")
            set(STAGE "${CMAKE_MATCH_1}")
        endif()
    endforeach()
else()
    set(script_dir "${CMAKE_CURRENT_LIST_DIR}")
endif()
if(NOT STAGE OR NOT PYTHON)
    message(FATAL_ERROR "The component SBOM check needs the staged package and Python 3")
endif()
execute_process(COMMAND "${PYTHON}" "${script_dir}/component_sbom.py" check --stage "${STAGE}"
    RESULT_VARIABLE result)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "The package failed the component SBOM check")
endif()
