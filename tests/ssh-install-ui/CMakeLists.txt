# Focused offscreen Connections proof without the full editor's WebView/compat modules.
# Uses the same kit revision as core/cmake/Dependencies.cmake, and the actual production files.
find_package(Qt6 6.11 REQUIRED COMPONENTS Widgets Svg SvgWidgets Test)
# Desktop builds reuse the already configured kit; only headless builds fetch it.
if(NOT TARGET FaifoQt::Widgets)
    include(FetchContent)
    set(FAIFOQT_BUILD_QUICK OFF CACHE BOOL "" FORCE)
    set(FAIFOQT_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(FAIFOQT_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(FAIFOQT_INSTALL OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(faifoqt
        GIT_REPOSITORY https://github.com/ketvietlab/faifo-qt.git
        GIT_TAG 052579e013d67f0419091385c7365a3eb9fa1e00)
    FetchContent_MakeAvailable(faifoqt)
endif()
qt_add_executable(faifocode_ssh_install_ui_tests
    SshInstallUiTest.cpp
    ../../apps/desktop/src/remote/LinuxConnectDialog.cpp
    ../../apps/desktop/src/remote/LinuxDaemonInstallCard.cpp
    ../../apps/desktop/src/remote/LinuxMachineRow.cpp
    ../../apps/desktop/src/remote/LinuxMachineModel.cpp
    ../../apps/desktop/src/remote/LinuxSshMachines.cpp
    ../../apps/desktop/src/remote/LinuxSshInstall.cpp)
target_include_directories(faifocode_ssh_install_ui_tests PRIVATE
    ../../apps/desktop/src ../daemon)
target_link_libraries(faifocode_ssh_install_ui_tests PRIVATE Qt6::Test Qt6::Widgets
    FaifoQt::Widgets faifocode_remote_ssh_backend faifocode_remote_control)
target_compile_definitions(faifocode_ssh_install_ui_tests PRIVATE
    FAIFOCODE_TEST_CTL="$<TARGET_FILE:ketplusctl>")
add_dependencies(faifocode_ssh_install_ui_tests ketplusctl)
faifocode_enable_warnings(faifocode_ssh_install_ui_tests)
add_test(NAME faifocode_ssh_install_ui_tests COMMAND faifocode_ssh_install_ui_tests)
set_tests_properties(faifocode_ssh_install_ui_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
faifocode_label_tests(desktop)
