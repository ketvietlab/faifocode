# The official Qt SDK for macOS is universal, so macdeployqt copies both slices into a bundle
# whose own programs have one. Cut what came from Qt down to the architecture being packaged.
# Run it before the bundle is signed and before anything records what the files contain.
# FAIFOCODE_BUNDLE_ARCHITECTURES keeps the bundle universal when it names more than one.
# cmake -P starts with no policies, and CMake 3 reads IN_LIST only under this one.
cmake_policy(SET CMP0057 NEW)
if(NOT DEFINED FAIFOCODE_APP_BUNDLE OR NOT IS_DIRECTORY "${FAIFOCODE_APP_BUNDLE}")
    message(FATAL_ERROR "FaifoCode app bundle is unavailable for thinning")
endif()
list(LENGTH FAIFOCODE_BUNDLE_ARCHITECTURES architecture_count)
if(architecture_count EQUAL 1)
    file(GLOB_RECURSE bundle_files
        "${FAIFOCODE_APP_BUNDLE}/Contents/Frameworks/Qt*"
        "${FAIFOCODE_APP_BUNDLE}/Contents/PlugIns/*.dylib"
        "${FAIFOCODE_APP_BUNDLE}/Contents/Resources/qml/*.dylib"
    )
    set(thinned 0)
    foreach(binary IN LISTS bundle_files)
        if(IS_SYMLINK "${binary}")
            continue()
        endif()
        # Fails for the plists and resources a framework also holds.
        execute_process(
            COMMAND /usr/bin/lipo -archs "${binary}"
            RESULT_VARIABLE lipo_result
            OUTPUT_VARIABLE present
            OUTPUT_STRIP_TRAILING_WHITESPACE
            ERROR_QUIET
        )
        if(NOT lipo_result EQUAL 0)
            continue()
        endif()
        separate_arguments(present)
        if(NOT FAIFOCODE_BUNDLE_ARCHITECTURES IN_LIST present)
            message(FATAL_ERROR "${binary} has no ${FAIFOCODE_BUNDLE_ARCHITECTURES} code: ${present}")
        endif()
        if(present STREQUAL FAIFOCODE_BUNDLE_ARCHITECTURES)
            continue()
        endif()
        execute_process(
            COMMAND /usr/bin/lipo "${binary}" -thin "${FAIFOCODE_BUNDLE_ARCHITECTURES}" -output "${binary}"
            RESULT_VARIABLE lipo_result
            ERROR_VARIABLE lipo_error
        )
        if(NOT lipo_result EQUAL 0)
            message(FATAL_ERROR "Unable to thin ${binary}: ${lipo_error}")
        endif()
        math(EXPR thinned "${thinned} + 1")
    endforeach()
    message(STATUS "Thinned ${thinned} files to ${FAIFOCODE_BUNDLE_ARCHITECTURES}")
endif()
