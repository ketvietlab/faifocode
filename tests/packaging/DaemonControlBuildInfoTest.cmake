cmake_minimum_required(VERSION 3.24)
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/FaifoCodeProductionControl.cmake")
execute_process(COMMAND "${FAIFOCODE_DAEMON}" --build-info
    RESULT_VARIABLE result OUTPUT_VARIABLE info ERROR_VARIABLE error)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "Daemon build-info failed: ${error}")
endif()
faifocode_verify_control_build_info("${info}" "${FAIFOCODE_CONTROL_URL}"
    "${FAIFOCODE_PRODUCTION_RELEASE}" "${FAIFOCODE_AGENT_UPDATES_ENABLED}")
message(STATUS "Daemon control build-info matches the configured policy")
