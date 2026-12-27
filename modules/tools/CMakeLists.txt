# Where external developer tools (node, npm, Git, npm-installed CLIs under Node version
# managers) live and how npm-installed CLIs are started, including Windows' npm `.cmd` shims. Shared by modules/ai and modules/atlas
# (modules/browser has its own node probes for now). Also the linked-worktree removal checks
# the desktop and the daemon share (LinkedWorktreeRemoval, with GitCommand, FolderMounts and
# FolderProcesses), the copy of a Git index that snapshots stage into (GitIndexCopy), the environment for child processes started on worker threads
# (ProcessEnvironment), a clock that counts sleep (SleepClock), and how text a person decides on is written so that nothing in it is hidden
# (VisibleText). Qt Core only.
add_library(faifocode_tool_locations STATIC
    src/FolderMounts.cpp
    src/FolderMounts.h
    src/FolderProcesses.cpp
    src/FolderProcesses.h
    src/GitCommand.cpp
    src/GitCommand.h
    src/GitIndexCopy.cpp
    src/GitIndexCopy.h
    src/LinkedWorktreeRemoval.cpp
    src/LinkedWorktreeRemoval.h
    src/ProcessEnvironment.cpp
    src/ProcessEnvironment.h
    src/RetiredProviders.h
    src/SleepClock.cpp
    src/SleepClock.h
    src/ToolLocations.cpp
    src/ToolLocations.h
    src/VisibleText.cpp
    src/VisibleText.h
)
target_link_libraries(faifocode_tool_locations PUBLIC Qt6::Core FaifoCodeCM::core)
if(APPLE)
    # The autorelease pool in ProcessEnvironment.cpp.
    target_link_libraries(faifocode_tool_locations PRIVATE objc)
endif()
target_include_directories(faifocode_tool_locations PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>"
)
faifocode_enable_warnings(faifocode_tool_locations)
