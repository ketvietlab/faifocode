# Where external developer tools (node, npm, Git, npm-installed CLIs under Node version
# managers) live and how npm-installed CLIs are started, including Windows' npm `.cmd` shims. Shared by modules/ai and modules/atlas
# (modules/browser has its own node probes for now). Also the linked-worktree removal checks
# the desktop and the daemon share (LinkedWorktreeRemoval, with GitCommand, FolderMounts and FolderProcesses). Qt Core only.
add_library(faifocode_tool_locations STATIC
    src/FolderMounts.cpp
    src/FolderMounts.h
    src/FolderProcesses.cpp
    src/FolderProcesses.h
    src/GitCommand.cpp
    src/GitCommand.h
    src/LinkedWorktreeRemoval.cpp
    src/LinkedWorktreeRemoval.h
    src/ToolLocations.cpp
    src/ToolLocations.h
)
target_link_libraries(faifocode_tool_locations PUBLIC Qt6::Core)
target_include_directories(faifocode_tool_locations PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>"
)
faifocode_enable_warnings(faifocode_tool_locations)
