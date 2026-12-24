if(NOT DEFINED FAIFOCODE_APP_BUNDLE OR NOT IS_DIRECTORY "${FAIFOCODE_APP_BUNDLE}")
    message(FATAL_ERROR "FaifoCode app bundle is unavailable for signing")
endif()

# macdeployqt signs the frameworks the main executable links, but a framework
# only Contents/Helpers/faifoengine needs (QtWebSockets) is copied and has
# its install names rewritten without being signed again. macOS then kills the
# daemon on launch. Re-sign whatever it left invalid, then the app, whose seal
# records the nested signatures. FAIFOCODE_BUNDLE_CHANGED: files were added since macdeployqt signed.
file(GLOB deployed_frameworks LIST_DIRECTORIES true
    "${FAIFOCODE_APP_BUNDLE}/Contents/Frameworks/*.framework"
    "${FAIFOCODE_APP_BUNDLE}/Contents/Frameworks/*.dylib"
)
set(resigned FALSE)
foreach(framework IN LISTS deployed_frameworks)
    execute_process(
        COMMAND /usr/bin/codesign --verify --strict "${framework}"
        RESULT_VARIABLE verify_result
        OUTPUT_QUIET
        ERROR_QUIET
    )
    if(verify_result EQUAL 0)
        continue()
    endif()
    execute_process(
        COMMAND /usr/bin/codesign --force --sign - "${framework}"
        RESULT_VARIABLE sign_result
        ERROR_VARIABLE sign_error
    )
    if(NOT sign_result EQUAL 0)
        message(FATAL_ERROR "Unable to sign ${framework}: ${sign_error}")
    endif()
    message(STATUS "Re-signed ${framework}")
    set(resigned TRUE)
endforeach()

if(resigned OR FAIFOCODE_BUNDLE_CHANGED)
    execute_process(
        COMMAND /usr/bin/codesign --force --sign - "${FAIFOCODE_APP_BUNDLE}"
        RESULT_VARIABLE sign_result
        ERROR_VARIABLE sign_error
    )
    if(NOT sign_result EQUAL 0)
        message(FATAL_ERROR "Unable to sign ${FAIFOCODE_APP_BUNDLE}: ${sign_error}")
    endif()
endif()
