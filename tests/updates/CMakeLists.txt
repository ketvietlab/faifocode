cmake_minimum_required(VERSION 3.24)

# Also support a small standalone build: no Desktop/daemon or provider runtime is built.
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(FaifoCodeUpdaterPolicyTests LANGUAGES CXX OBJCXX)
    enable_testing()
    set(CMAKE_CXX_STANDARD 20)
    set(CMAKE_AUTOMOC ON)
    find_package(Qt6 REQUIRED COMPONENTS Core Gui)
    if(NOT EXISTS "${FAIFOCODE_SPARKLE_DIR}/Sparkle.framework/Headers/SPUUpdater.h")
        message(FATAL_ERROR "FAIFOCODE_SPARKLE_DIR must name the pinned Sparkle SDK")
    endif()
    set(updater_source "${CMAKE_CURRENT_SOURCE_DIR}/../../apps/desktop/src")
    add_library(faifocode_app_updater STATIC
        "${updater_source}/update/AppUpdater.cpp"
        "${updater_source}/update/AppUpdater.h"
        "${updater_source}/update/SparkleAppUpdater.mm")
    target_include_directories(faifocode_app_updater PUBLIC "${updater_source}")
    target_compile_definitions(faifocode_app_updater PRIVATE FAIFOCODE_HAS_SPARKLE=1)
    target_compile_options(faifocode_app_updater PUBLIC "-F${FAIFOCODE_SPARKLE_DIR}")
    target_link_options(faifocode_app_updater PUBLIC "-F${FAIFOCODE_SPARKLE_DIR}")
    target_link_libraries(faifocode_app_updater PUBLIC Qt6::Core PRIVATE Qt6::Gui
        PUBLIC "-framework Sparkle" "-framework Foundation")
    set_source_files_properties("${updater_source}/update/SparkleAppUpdater.mm"
        PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
endif()

qt_add_executable(faifocode_updater_feed_policy_tests MACOSX_BUNDLE UpdaterFeedPolicyTest.mm)
set_source_files_properties(UpdaterFeedPolicyTest.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
target_link_libraries(faifocode_updater_feed_policy_tests PRIVATE faifocode_app_updater)
set_target_properties(faifocode_updater_feed_policy_tests PROPERTIES
    MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/Info.plist.in"
    BUILD_RPATH "${FAIFOCODE_SPARKLE_DIR}")
add_test(NAME faifocode_updater_feed_policy_tests COMMAND "$<TARGET_FILE:faifocode_updater_feed_policy_tests>")
set_tests_properties(faifocode_updater_feed_policy_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

find_package(Python3 REQUIRED COMPONENTS Interpreter)
add_test(NAME faifocode_updater_architecture_tests
    COMMAND "${Python3_EXECUTABLE}" -I "${CMAKE_CURRENT_SOURCE_DIR}/check_architecture_feed.py"
        "$<TARGET_FILE:faifocode_updater_feed_policy_tests>")
