# Microsoft Store updates of the Windows package (ADR 2026-12-08), shared by the desktop and
# FaifoEngine: asking the Store, the helper that reopens FaifoCode after an install, and the
# user's update choices. Only the *Windows.cpp files call Windows; the rest builds everywhere,
# so the flows that use this library are tested on every platform with a fake Store.
add_library(faifocode_store_updates STATIC
    src/RelaunchScript.cpp
    src/RelaunchScript.h
    src/Relauncher.h
    src/StoreDeadline.h
    src/StoreUpdates.cpp
    src/StoreUpdates.h
    src/UpdatePreferences.cpp
    src/UpdatePreferences.h
)
target_link_libraries(faifocode_store_updates PUBLIC Qt6::Core)
if(WIN32)
    target_sources(faifocode_store_updates PRIVATE
        src/RelauncherWindows.cpp
        src/StoreUpdatesWindows.cpp
    )
    # The Store's WinRT API through C++/WinRT, whose headers ship with the Windows SDK.
    target_link_libraries(faifocode_store_updates PRIVATE windowsapp shell32)
endif()
target_include_directories(faifocode_store_updates PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>"
)
faifocode_enable_warnings(faifocode_store_updates)
