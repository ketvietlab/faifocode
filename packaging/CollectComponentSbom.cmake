# Included at install time by the script of cmake/ComponentSbom.cmake. It never stops an install.
execute_process(
    COMMAND "${CMAKE_COMMAND}" "-DSTAGE=${SBOM_STAGE}" "-DQT_SBOM_DIR=${SBOM_QT_SBOM_DIR}"
        -P "${CMAKE_CURRENT_LIST_DIR}/QtNotices.cmake"
    RESULT_VARIABLE sbom_result)
if(NOT sbom_result EQUAL 0)
    message(WARNING "Qt-Third-Party-Notices.txt was not written; this tree cannot be released")
endif()
set(sbom_arguments "")
foreach(origin IN LISTS SBOM_ORIGINS)
    list(APPEND sbom_arguments --origin "${origin}")
endforeach()
set(sbom_result "Python 3 was not found when the build was configured")
if(SBOM_PYTHON)
    execute_process(
        COMMAND "${SBOM_PYTHON}" "${CMAKE_CURRENT_LIST_DIR}/component_sbom.py" collect
            --stage "${SBOM_STAGE}" --product "${SBOM_PRODUCT}" --version "${SBOM_VERSION}"
            ${sbom_arguments}
        RESULT_VARIABLE sbom_result)
endif()
if(NOT sbom_result EQUAL 0)
    message(WARNING "No component SBOM (${sbom_result}); this tree cannot be released")
endif()
