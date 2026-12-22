# Run by the msix target (packaging/windows/Msix.cmake): stage the install tree, add the manifest
# and logos, pack. Nothing is copied from the build tree by hand.
foreach(variable BUILD_DIR STAGE MANIFEST ASSETS MAKEAPPX OUTPUT)
    if(NOT ${variable})
        message(FATAL_ERROR "MsixPack.cmake needs -D${variable}=")
    endif()
endforeach()

file(REMOVE_RECURSE "${STAGE}")
execute_process(
    COMMAND "${CMAKE_COMMAND}" --install "${BUILD_DIR}" --prefix "${STAGE}" --component Runtime
    RESULT_VARIABLE install_result)
if(NOT install_result EQUAL 0)
    message(FATAL_ERROR "cmake --install into the MSIX staging folder failed")
endif()
foreach(required bin/FaifoCode.exe bin/faifoengine.exe bin/faifoctl.exe
        bin/faifocode_job_executor.exe)
    if(NOT EXISTS "${STAGE}/${required}")
        message(FATAL_ERROR "The MSIX staging folder lacks ${required}")
    endif()
endforeach()

file(COPY_FILE "${MANIFEST}" "${STAGE}/AppxManifest.xml")
file(COPY "${ASSETS}/" DESTINATION "${STAGE}/Assets")

file(REMOVE "${OUTPUT}")
execute_process(
    COMMAND "${MAKEAPPX}" pack /o /d "${STAGE}" /p "${OUTPUT}"
    RESULT_VARIABLE pack_result)
if(NOT pack_result EQUAL 0)
    message(FATAL_ERROR "makeappx pack failed")
endif()
message(STATUS "MSIX package: ${OUTPUT}")
