# Run by the msix target (packaging/windows/Msix.cmake): stage the install tree, check it, add the
# manifest, logos and resources.pri, pack. Nothing is copied from the build tree by hand.
foreach(variable BUILD_DIR STAGE MANIFEST ASSETS PRICONFIG MAKEAPPX MAKEPRI OUTPUT
        FAIFOCODE_VERSION)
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
if(NOT EXISTS "${STAGE}/bin/FaifoCode.exe")
    message(FATAL_ERROR "The MSIX staging folder lacks bin/FaifoCode.exe")
endif()
# The same check the unzipped ZIP gets: programs, DLLs, plugins and license texts are all there
# and start without anything from this machine's PATH.
execute_process(
    COMMAND "${CMAKE_COMMAND}" "-DSTAGE=${STAGE}" "-DFAIFOCODE_VERSION=${FAIFOCODE_VERSION}"
        "-DALLOW_NO_BROWSER_RUNTIME=${ALLOW_NO_BROWSER_RUNTIME}"
        -P "${CMAKE_CURRENT_LIST_DIR}/VerifyStagedTree.cmake"
    RESULT_VARIABLE verify_result)
if(NOT verify_result EQUAL 0)
    message(FATAL_ERROR "The MSIX staging folder failed VerifyStagedTree.cmake")
endif()
execute_process(
    COMMAND "${CMAKE_COMMAND}" "-DSTAGE=${STAGE}" "-DPYTHON=${PYTHON}"
        -P "${CMAKE_CURRENT_LIST_DIR}/../CheckComponentSbom.cmake"
    RESULT_VARIABLE sbom_result)
if(NOT sbom_result EQUAL 0)
    message(FATAL_ERROR "The MSIX staging folder failed CheckComponentSbom.cmake")
endif()

file(COPY_FILE "${MANIFEST}" "${STAGE}/AppxManifest.xml")
include("${CMAKE_CURRENT_LIST_DIR}/MsixVersion.cmake")
faifocode_check_msix_manifest_version("${STAGE}/AppxManifest.xml")
file(COPY "${ASSETS}/" DESTINATION "${STAGE}/Assets" FILES_MATCHING PATTERN "*.png")

# The manifest names each logo without qualifiers (Assets\Square44x44Logo.png); Windows finds the
# variant for the screen through resources.pri. The index is built from a folder holding only the
# manifest and the logos: over the whole package makepri would read folder names in the program's
# files as resource qualifiers.
set(pri_root "${STAGE}/../pri")
file(REMOVE_RECURSE "${pri_root}")
file(MAKE_DIRECTORY "${pri_root}")
file(COPY_FILE "${MANIFEST}" "${pri_root}/AppxManifest.xml")
file(COPY "${STAGE}/Assets" DESTINATION "${pri_root}")
execute_process(
    COMMAND "${MAKEPRI}" new /o /pr "${pri_root}" /cf "${PRICONFIG}"
        /mn "${pri_root}/AppxManifest.xml" /of "${STAGE}/resources.pri"
    RESULT_VARIABLE pri_result)
if(NOT pri_result EQUAL 0 OR NOT EXISTS "${STAGE}/resources.pri")
    message(FATAL_ERROR "makepri could not build resources.pri")
endif()
file(REMOVE_RECURSE "${pri_root}")

file(REMOVE "${OUTPUT}")
execute_process(
    COMMAND "${MAKEAPPX}" pack /o /d "${STAGE}" /p "${OUTPUT}"
    RESULT_VARIABLE pack_result)
if(NOT pack_result EQUAL 0)
    message(FATAL_ERROR "makeappx pack failed")
endif()
message(STATUS "MSIX package: ${OUTPUT}")
