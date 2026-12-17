# FaifoCode.app was the Lite bundle. Check its identity before CMake copies any Pro files.
set(faifocode_destination "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}/FaifoCode.app")
if(IS_SYMLINK "${faifocode_destination}")
    message(FATAL_ERROR "Choose a physical install destination instead of ${faifocode_destination}.")
endif()
if(EXISTS "${faifocode_destination}")
    execute_process(
        COMMAND /usr/libexec/PlistBuddy -c "Print :CFBundleIdentifier"
            "${faifocode_destination}/Contents/Info.plist"
        RESULT_VARIABLE faifocode_identity_result
        OUTPUT_VARIABLE faifocode_identity
        OUTPUT_STRIP_TRAILING_WHITESPACE
        ERROR_QUIET
    )
    if(faifocode_identity STREQUAL "dev.faifocode.lite")
        message(FATAL_ERROR
            "${faifocode_destination} is the old Lite editor. Install FaifoText and move the old "
            "Lite bundle to a different location before installing FaifoCode here.")
    endif()
    if(NOT faifocode_identity_result EQUAL 0 OR NOT faifocode_identity STREQUAL "dev.faifocode.pro")
        message(FATAL_ERROR "Choose a fresh install directory. ${faifocode_destination} is already occupied.")
    endif()
endif()
unset(faifocode_destination)
unset(faifocode_identity_result)
unset(faifocode_identity)
