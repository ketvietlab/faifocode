# How a login shell starts with FaifoCode's scripts, and the scripts themselves. Qt Core only and
# apart from the terminal, because the daemon starts the shells of a Linux machine window with it.
# core/CMakeLists.txt includes this file; so does the root when it builds without core/.
set(shell_integration_core "${CMAKE_CURRENT_LIST_DIR}/..")
add_library(faifocode_shell_integration STATIC
    "${shell_integration_core}/src/terminal/ShellIntegration.cpp"
    "${shell_integration_core}/src/terminal/ShellIntegration.h"
    "${shell_integration_core}/src/terminal/TerminalLaunch.h"
)
qt_add_resources(faifocode_shell_integration "faifocode_shell_integration"
    PREFIX "/shell-integration"
    BASE "${shell_integration_core}/resources/shell-integration"
    FILES
        "${shell_integration_core}/resources/shell-integration/bash/faifocode.bash"
        "${shell_integration_core}/resources/shell-integration/fish/faifocode.fish"
        "${shell_integration_core}/resources/shell-integration/zsh/.zshenv"
        "${shell_integration_core}/resources/shell-integration/zsh/faifocode.zsh"
)
target_link_libraries(faifocode_shell_integration PUBLIC Qt6::Core)
target_include_directories(faifocode_shell_integration PUBLIC
    "$<BUILD_INTERFACE:${shell_integration_core}/src>"
)
faifocode_enable_warnings(faifocode_shell_integration)
add_library(FaifoCodeCM::shell_integration ALIAS faifocode_shell_integration)
